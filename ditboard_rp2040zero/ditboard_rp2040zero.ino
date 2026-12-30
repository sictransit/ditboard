/*
 * DitBoard: a Morse USB keyboard and keying coach for the Waveshare RP2040-Zero.
 * The as-built circuit is documented in ditboard_rp2040zero_schematic.png.
 *
 * Core 1 owns key timing, decoding, speed/quality tracking and the NeoPixel.
 * Core 0 owns USB, Serial and OLED output. A bounded queue passes copied snapshots
 * between them; the timing core never waits for output capacity.
 *
 * Timing uses microseconds from micros(). Unsigned differences handle elapsed
 * intervals across wrap; signed time comparisons assume spans shorter than 2^31 us.
 * A dit is the estimated unit duration. Reference ticks are one dit: marks are
 * 1 or 3 ticks, gaps are 1, 3 or 7 ticks, so successive edges have odd spacing.
 *
 * The sketch folder must match this filename. Arduino IDE-generated prototypes can
 * precede custom types, so free-function signatures use primitive types where needed.
 */

#define SCREENSHOT_DUMP

#include <Arduino.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <Adafruit_NeoPixel.h>
#include <Keyboard.h>
#include <tusb.h>
#include <string>
#include <atomic>
#include <pico/util/queue.h>
#include "command_table.h"
#include "morse_table.h"
#include "output_types.h"

bool core1_separate_stack = true;  // retain an 8 KB stack on each core

// ---- state shared between the cores (all atomic) ----
std::atomic<bool> outputReady{false};
std::atomic<unsigned int> outputDropped{0};   // core 1 counts drops, core 0 reports them
std::atomic<unsigned int> keyboardState{0};
std::atomic<bool> ctrlMode{false};
std::atomic<bool> practiceDebugEnabled{false};
std::atomic<uint8_t> ctrlModifiers{0};        // bit 0 = left Ctrl, bit 1 = right Ctrl
std::atomic<int> speedDeltaWpm{0};            // core 0 requests, core 1 applies in paddle mode
std::atomic<unsigned int> practiceState{0};   // odd = active; changes on entry and exit

// SH1106 128x64, I2C, "F" = full frame buffer in RAM (1 KB). Uses the hardware I2C
// object Wire (I2C0); its pins are set in setup() before the display is started.
// (An SSD1306 module needs a different constructor.)
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0);

// ---- pins and fixed settings ----
const int KEY       = 14;    // GP14: jack tip, key (or dit paddle) to GND, internal pull-up (LOW = pressed)
const int KEY_RING  = 13;    // GP13: jack ring (dah paddle) to GND, internal pull-up
const int BUZZER    = 15;    // GP15: tone() output into the base of the buzzer transistor
const int PIXEL_PIN = 16;    // GP16: the onboard WS2812 RGB LED = quality indicator
const int OLED_SDA  = 4;     // GP4 = I2C0 SDA
const int OLED_SCL  = 5;     // GP5 = I2C0 SCL
const int KEY_DOWN_PIN = 12; // GP12: accepted key-down output (HIGH = down); -1 disables it
const int DIT_TRAIN_PIN = 11; // GP11: dit-train reference (HIGH = key should be down); -1 disables it
const uint16_t DEFAULT_TONE_HZ = 600;
const unsigned int MIN_TONE_UNITS = 2, MAX_TONE_UNITS = 30;
const unsigned long DEBOUNCE_US = 3000;       // lockout after an accepted edge (see loop1())
const uint8_t* const KEYBOARD_LAYOUT = KeyboardLayout_sv_SE; // match the host; use KeyboardLayout_en_US for US
const char* const FIRMWARE_VERSION = "1.2.5";

Adafruit_NeoPixel pixel(1, PIXEL_PIN, NEO_RGB + NEO_KHZ800);

// Scope marker for accepted/generated marks, independent of command acknowledgement tones.
// An external LED with a series resistor can use the same output.
void setKeyDownOutput(bool down) {
  if (KEY_DOWN_PIN >= 0) {
    digitalWrite(KEY_DOWN_PIN, down ? HIGH : LOW);
  }
}

// ---- key input and paddle state (core 1 only) ----
bool lastKeyLevel = HIGH;        // last accepted key level, HIGH = key up
unsigned long lastEdgeUs = 0;    // time of the last accepted edge (us)
bool paddleMode = false, inputModeLocked = false, ringSeenOpen = false;
bool ringCandidate = HIGH, ringStable = HIGH;
unsigned long ringChangedUs = 0;
bool ditCandidate = HIGH, ditStable = HIGH;
unsigned long ditChangedUs = 0;
unsigned int paddleMemory = 0;
bool paddleDah = false, lastPaddleDah = true, automaticPaddleGap = false;
bool paddleQueuedForGap = false;

// ---- decoder state (core 1 only) ----
float ditUs = 80000;             // estimated dit length (us), starts at 15 WPM
char morseSymbol[16];            // dots/dashes of the character being keyed
int symbolLength = 0;            // elements in morseSymbol[]; extras beyond 15 are dropped
bool pendingWordSpace = false;       // a character was just decoded: a word space may follow
bool awaitingCommandSelector = false; // waiting for a command selector until a word gap
bool enteringTone = false, toneHasDigits = false, toneInvalid = false;
unsigned int toneUnits = 0;
uint16_t toneHz = DEFAULT_TONE_HZ; // core 1 only
int commandAckPhase = 0;         // 0 = idle, 1 = tone, 2 = intra-character gap
unsigned long commandAckStartUs = 0, commandAckDitUs = 0;
const char* commandAckPattern = nullptr;
int commandAckElement = 0;

// ---- online/offline keyboard state (core 1 only) ----
unsigned int keyboardEpoch = 0;    // odd = online, even = offline
int consecutiveOfflineVs = 0;
const unsigned long OFFLINE_BLINK_US = 1000000;
unsigned long offlineBlinkT = 0;
bool offlineBlueOn = true;

// ---- callsign practice (core 1 only) ----
unsigned int practiceSession = 0;
uint32_t practiceRandom = 0;
char practiceTarget[PRACTICE_CALL_CAPACITY], practiceAttempt[PRACTICE_CALL_CAPACITY];
int practiceLength = 0;
bool practiceOverflow = false, practiceFinished = false;
float practiceDitSum = 0, practiceDahSum = 0;
int practiceDitCount = 0, practiceDahCount = 0;
float symbolDitSum = 0, symbolDahSum = 0;
int symbolDitCount = 0, symbolDahCount = 0;
PracticeMark practiceMarks[PRACTICE_MARK_CAPACITY], symbolMarks[PRACTICE_MARK_CAPACITY];
int practiceMarkCount = 0, symbolMarkCount = 0;
bool practiceMarksTruncated = false, symbolMarksTruncated = false;
unsigned long practiceMarkGapUs = 0;
int practicePlaybackPhase = 0; // 0 = idle, 1 = tone, 2 = gap, 3 = initial delay
bool practicePlaybackWholeTarget = false;
unsigned long practicePlaybackStartUs = 0, practicePlaybackDitUs = 0;
int practicePlaybackChar = 0, practicePlaybackElement = 0;
const char* practicePlaybackPattern = nullptr;

// ---- confidence-based speed tracking (core 1 only) ----
const int SPEED_WINDOW = 8, SPEED_INLIERS = 7, SPEED_CONFIRM = 3;
const float SPEED_MIN_DIT = 25000.0f, SPEED_MAX_DIT = 400000.0f;
const float SPEED_TOLERANCE = 0.15f, SPEED_CANDIDATE_TOLERANCE = 0.10f;
const float SPEED_GAIN = 0.20f, SPEED_MAX_STEP = 0.03f;
unsigned long speedMarks[SPEED_WINDOW];
int speedHead = 0, speedCount = 0, speedConfirm = 0, speedSinceConfirm = 0;
float speedCandidate = 80000.0f;
SpeedTrace speedTrace[SPEED_TRACE_CAPACITY];
int speedTraceHead = 0, speedTraceCount = 0;
unsigned int speedTraceOmitted = 0;
float speedFitUs = 0;
int speedFitInliers = 0, speedFitDits = 0, speedFitDahs = 0;

void recordSpeedTrace(unsigned long mark, SpeedTraceStatus status) {
  if (!(practiceSession & 1u) ||
      !practiceDebugEnabled.load(std::memory_order_acquire)) {
    return;
  }
  speedTrace[speedTraceHead] = {
      (uint32_t)mark, speedFitUs, speedCandidate, ditUs,
      (uint8_t)speedCount, (uint8_t)speedFitInliers, (uint8_t)speedFitDits,
      (uint8_t)speedFitDahs, (uint8_t)speedConfirm, (uint8_t)speedSinceConfirm, status
  };
  speedTraceHead = (speedTraceHead + 1) % SPEED_TRACE_CAPACITY;
  if (speedTraceCount < SPEED_TRACE_CAPACITY) {
    speedTraceCount++;
  } else {
    speedTraceOmitted++;
  }
}

void resetSpeedEvidence() {
  speedHead = speedCount = speedConfirm = speedSinceConfirm = 0;
}

// Classify against a trial dit, not the decoder's current estimate. The midpoint
// between an ideal dit and dah is two dits; normalize either mark to one dit.
bool speedMarkIsDah(unsigned long markUs, float trialDitUs) {
  return markUs > 2 * trialDitUs;
}

float normalizedSpeedMark(unsigned long markUs, float trialDitUs) {
  return (float)markUs / (speedMarkIsDah(markUs, trialDitUs) ? 3 : 1);
}

// Fit a full window independently of ditUs. Each mark proposes both a dit and
// a dah interpretation. First center each plausible proposal using a wider
// tolerance, then count inliers at the normal tolerance. Mixed dits and dahs
// are required to distinguish a slow dit from a faster dah.
//
// The fit with the most inliers wins; total relative error breaks ties. On
// success candidate receives the mean normalized inlier length. On failure it
// is unchanged. adaptSpeed() calls this only after filling speedMarks[].
bool fitSpeedWindow(float& candidate) {
  int bestCount = 0;
  float bestError = 1e9f;
  int diagnosticCount = -1;
  float diagnosticError = 1e9f, diagnosticUs = 0;
  int diagnosticDits = 0, diagnosticDahs = 0;
  speedFitUs = 0;
  speedFitInliers = speedFitDits = speedFitDahs = 0;
  for (int i = 0; i < SPEED_WINDOW; i++) {
    for (int ticks = 1; ticks <= 3; ticks += 2) {
      float trialDitUs = (float)speedMarks[i] / ticks;
      if (trialDitUs < SPEED_MIN_DIT || trialDitUs > SPEED_MAX_DIT) {
        continue;
      }

      // A mark at one edge of the tolerance band may not fit the other edge.
      float normalizedSum = 0;
      int normalizedCount = 0;
      for (int j = 0; j < SPEED_WINDOW; j++) {
        float normalized = normalizedSpeedMark(speedMarks[j], trialDitUs);
        if (fabsf(normalized - trialDitUs) <= 2 * SPEED_TOLERANCE * trialDitUs) {
          normalizedSum += normalized;
          normalizedCount++;
        }
      }
      // The mark that proposed the trial always contributes to this average.
      trialDitUs = normalizedSum / normalizedCount;
      if (trialDitUs < SPEED_MIN_DIT || trialDitUs > SPEED_MAX_DIT) {
        continue;
      }

      int inliers = 0, dits = 0, dahs = 0;
      float inlierSum = 0, error = 0;
      for (int j = 0; j < SPEED_WINDOW; j++) {
        bool dah = speedMarkIsDah(speedMarks[j], trialDitUs);
        float normalized = (float)speedMarks[j] / (dah ? 3 : 1);
        float residual = fabsf(normalized - trialDitUs) / trialDitUs;
        if (residual <= SPEED_TOLERANCE) {
          inliers++;
          if (dah) {
            dahs++;
          } else {
            dits++;
          }
          inlierSum += normalized;
          error += residual;
        }
      }
      if (inliers > diagnosticCount || (inliers == diagnosticCount && error < diagnosticError)) {
        diagnosticCount = inliers;
        diagnosticError = error;
        diagnosticUs = trialDitUs;
        diagnosticDits = dits;
        diagnosticDahs = dahs;
      }
      if (inliers < SPEED_INLIERS || dits < 2 || dahs < 2) {
        continue;
      }
      if (inliers > bestCount || (inliers == bestCount && error < bestError)) {
        bestCount = inliers;
        bestError = error;
        candidate = inlierSum / inliers;
        speedFitUs = candidate;
        speedFitInliers = inliers;
        speedFitDits = dits;
        speedFitDahs = dahs;
      }
    }
  }
  if (!bestCount && diagnosticCount >= 0) {
    speedFitUs = diagnosticUs;
    speedFitInliers = diagnosticCount;
    speedFitDits = diagnosticDits;
    speedFitDahs = diagnosticDahs;
  }
  return bestCount > 0;
}

// A window without enough dits or dahs cannot confirm a fit, but it can
// preserve existing evidence when its marks still agree with that candidate.
bool speedWindowMatchesCandidate() {
  int inliers = 0;
  for (int i = 0; i < SPEED_WINDOW; i++) {
    float normalized = normalizedSpeedMark(speedMarks[i], speedCandidate);
    if (fabsf(normalized - speedCandidate) <= SPEED_TOLERANCE * speedCandidate) {
      inliers++;
    }
  }
  return inliers >= SPEED_INLIERS;
}

// A changed candidate starts confirmation over; overlapping windows may update
// the fit but cannot count as another confirmation until a full window is fresh.
bool confirmSpeedCandidate(float candidate) {
  if (!speedConfirm ||
      fabsf(candidate - speedCandidate) > SPEED_CANDIDATE_TOLERANCE * speedCandidate) {
    speedConfirm = 1;
    speedSinceConfirm = 0;
    speedCandidate = candidate;
  } else if (speedConfirm < SPEED_CONFIRM && speedSinceConfirm >= SPEED_WINDOW) {
    // Each confirmation needs a fresh window, not the same seven reused marks.
    speedConfirm++;
    speedSinceConfirm = 0;
    speedCandidate = candidate;
  }
  return speedConfirm >= SPEED_CONFIRM;
}

void updateTrustedSpeed(unsigned long markUs, float candidate) {
  float normalized = normalizedSpeedMark(markUs, candidate);
  if (fabsf(normalized - candidate) > SPEED_TOLERANCE * candidate) {
    return;
  }
  speedCandidate = candidate;

  float step = constrain(SPEED_GAIN * (candidate - ditUs),
                         -SPEED_MAX_STEP * ditUs, SPEED_MAX_STEP * ditUs);
  ditUs = constrain(ditUs + step, SPEED_MIN_DIT, SPEED_MAX_DIT);
}

// Keep raw straight-key marks in a rolling window. Only a confirmed fit whose
// newest mark is an inlier can move the trusted dit length.
void adaptSpeed(unsigned long mark) {
  speedMarks[speedHead] = mark;
  speedHead = (speedHead + 1) % SPEED_WINDOW;
  if (speedCount < SPEED_WINDOW) {
    speedCount++;
  }
  if (speedCount < SPEED_WINDOW) {
    speedFitUs = 0;
    speedFitInliers = speedFitDits = speedFitDahs = 0;
    recordSpeedTrace(mark, SPEED_FILLING);
    return;
  }
  if (speedSinceConfirm < SPEED_WINDOW) {
    speedSinceConfirm++;
  }

  float candidate = ditUs;
  if (!fitSpeedWindow(candidate)) {
    if (!speedConfirm || !speedWindowMatchesCandidate()) {
      bool hadConfidence = speedConfirm != 0;
      speedConfirm = speedSinceConfirm = 0;
      recordSpeedTrace(mark, hadConfidence ? SPEED_NO_FIT_RESET : SPEED_NO_FIT);
    } else {
      recordSpeedTrace(mark, SPEED_NO_FIT_RETAINED);
    }
    return;
  }
  bool candidateChanged = speedConfirm &&
      fabsf(candidate - speedCandidate) > SPEED_CANDIDATE_TOLERANCE * speedCandidate;
  if (!confirmSpeedCandidate(candidate)) {
    recordSpeedTrace(mark, candidateChanged ? SPEED_CANDIDATE_RESTART : SPEED_CONFIRMING);
    return;
  }
  bool markInlier = fabsf(normalizedSpeedMark(mark, candidate) - candidate) <=
                    SPEED_TOLERANCE * candidate;
  updateTrustedSpeed(mark, candidate);
  recordSpeedTrace(mark, markInlier ? SPEED_UPDATED : SPEED_MARK_OUTLIER);
}

// ---- keying quality: the dit-train reference ----
// Picture a reference wave with a period of 2 dits. Key-down should happen when it
// goes negative, key-up when it goes positive: a dit ends half a period later (1 tick),
// a dah 1.5 periods later (3 ticks). Gaps are 1, 3 or 7 ticks, so two successive edges
// are always an odd number of ticks apart, and key-down edges land on even ticks,
// key-up edges on odd ticks.
//
// The first key-down and each key-down after a word gap lock the phase. Other
// key edges do not move the reference; accepted speed changes affect newly
// scheduled half-periods only. Quality measures alignment with this running wave.
//
// Online, the NeoPixel blinks in beat with this reference: lit while the wave is negative
// (when the key should be down), dark while it is positive. Its colour shows the
// keying quality. It switches off PAUSE_DITS dits after you stop keying.
// Offline, the same LED instead blinks blue independently of reference/quality state.
const float Q_GOOD = 0.10f;        // smoothed phase error (in dits) at or below: green / Q 100 %
const float Q_BAD  = 0.40f;        // at or above: red / Q 0 %
const float PAUSE_DITS = 10;       // idle: reference stops, online pixel off, next key-down relocks
bool anchorDown = false;           // true for a key-down edge, false for a key-up edge
bool haveAnchor = false;           // the reference has been locked at least once
bool referenceActive = false;      // reference running; drives the LED only online
float phaseError = Q_GOOD;         // smoothed |phase error| in dits (EMA 0.8/0.2)
bool pixelOn = false;              // what the pixel currently shows (avoids redundant show())

// 0 = good keying, 1 = bad: supplied error mapped onto the Q_GOOD..Q_BAD range.
float qualityT(float error) {      // 0 = good, 1 = bad
  return constrain((error - Q_GOOD) / (Q_BAD - Q_GOOD), 0.0f, 1.0f);
}

void pixelOff() {
  pixel.clear();
  pixel.show();
  pixelOn = false;
}

// Online colour is a straight green->red blend (middle = dim olive/yellow).
// Brightness is capped in setup1() with setBrightness(40).
bool pixelBlue = false;
bool pixelPractice = false;
// Practice result flash: 0 = none, 1 = green (success), 2 = red (failure).
const unsigned long PRACTICE_FLASH_US = 600000;
int practiceFlash = 0;
int pixelFlash = 0;
unsigned long practiceFlashStartUs = 0;

void pixelShow(bool blue, bool practice) {
  if (practice) {
    if (practiceFlash == 1) {
      pixel.setPixelColor(0, pixel.Color(0, 255, 0));
    } else {
      pixel.setPixelColor(0, pixel.Color(255, 0, 0));
    }
  } else if (!blue) {
    float t = qualityT(phaseError);
    pixel.setPixelColor(0, pixel.Color((uint8_t)(255 * t), (uint8_t)(255 * (1 - t)), 0));
  } else {
    pixel.setPixelColor(0, pixel.Color(0, 0, 255));
  }
  pixel.show();
  pixelOn = true;
  pixelBlue = blue;
  pixelPractice = practice;
  pixelFlash = practice ? practiceFlash : 0;
}

bool referenceWaveActive = false, referenceWaveHigh = false;
bool referenceOutputHigh = false;
unsigned long referenceNextUs = 0;
unsigned long referencePeriodUs = 80000;

bool keyboardOnline(unsigned int epoch) {
  return (epoch & 1u) != 0;
}

bool practiceActive(unsigned int session) {
  return (session & 1u) != 0;
}

// Preserve the scheduled edge, even when speed changes. Skip missed transitions
// arithmetically rather than delaying key polling to replay them.
void advanceReference(unsigned long now, unsigned long& next, bool& high,
                      unsigned long& period, float unitUs) {
  if ((long)(now - next) < 0) {
    return;
  }
  period = (unsigned long)ceilf(unitUs);
  unsigned long steps = (now - next) / period + 1;
  if (steps & 1) {
    high = !high;
  }
  next += steps * period;
}

void updateReferenceOutput(unsigned long now) {
  if (!referenceActive) {
    referenceWaveActive = referenceWaveHigh = false;
  } else if (!referenceWaveActive) {
    referenceWaveActive = referenceWaveHigh = true;
    referencePeriodUs = (unsigned long)ceilf(ditUs);
    referenceNextUs = now + referencePeriodUs;
  } else {
    advanceReference(now, referenceNextUs, referenceWaveHigh, referencePeriodUs, ditUs);
  }
  if (referenceWaveHigh != referenceOutputHigh) {
    if (DIT_TRAIN_PIN >= 0) {
      digitalWrite(DIT_TRAIN_PIN, referenceWaveHigh ? HIGH : LOW);
    }
    referenceOutputHigh = referenceWaveHigh;
  }
}

// Avoid redundant show() calls: the library can wait for the latch interval and
// masks core 1 interrupts while feeding PIO. Actual timing depends on the library.
void updatePixel(unsigned long now, bool force) {
  updateReferenceOutput(now);
  bool practice = practiceActive(practiceSession);
  bool blue = !practice && (awaitingCommandSelector || enteringTone || !keyboardOnline(keyboardEpoch));
  bool on;
  if (practice && practiceFlash && now - practiceFlashStartUs >= PRACTICE_FLASH_US) {
    practiceFlash = 0;
  }
  if (practice) {
    on = practiceFlash != 0;
  } else if (keyboardOnline(keyboardEpoch)) {
    on = referenceWaveHigh;
  } else {
    unsigned long elapsed = now - offlineBlinkT;
    unsigned long steps = elapsed / OFFLINE_BLINK_US;
    if (steps) {
      offlineBlinkT += steps * OFFLINE_BLINK_US;
      if (steps & 1) {
        offlineBlueOn = !offlineBlueOn;
      }
    }
    on = offlineBlueOn;
  }
  on = on || (!practice && (awaitingCommandSelector || enteringTone));
  if (!on) {
    if (pixelOn) {
      pixelOff();
    }
  } else if (!pixelOn || pixelBlue != blue || pixelPractice != practice ||
             (practice && pixelFlash != practiceFlash) || (force && !blue)) {
    pixelShow(blue, practice);
  }
}

void setKeyboardOnline(bool online) {
  consecutiveOfflineVs = 0;
  awaitingCommandSelector = false;
  enteringTone = false;
  if (online) {
    inputModeLocked = true;
  }
  if (online == keyboardOnline(keyboardEpoch)) {
    return;
  }
  // Publish mode changes independently of the bounded output queue. An epoch also
  // invalidates old events when offline -> online happens before core 0 catches up.
  keyboardEpoch++;
  keyboardState.store(keyboardEpoch, std::memory_order_release);
  if (!online) {
    offlineBlinkT = micros();
    offlineBlueOn = true;
  }
  ctrlModifiers.store(0, std::memory_order_release);
  updatePixel(micros(), true);
}

// ---- edge history for the trace (Edge is defined in output_types.h) ----
Edge edges[EDGE_N];
int edgeHead = 0, edgeCount = 0;   // next write slot / number of valid records

// Record the key edge and the running reference without changing its phase.
void pushEdge(unsigned long t) {
  updateReferenceOutput(t);
  edges[edgeHead] = { t, referenceNextUs, ditUs, anchorDown,
                      referenceWaveHigh, referencePeriodUs };
  edgeHead = (edgeHead + 1) % EDGE_N;
  if (edgeCount < EDGE_N) {
    edgeCount++;
  }
}

// Index into edges[] of the i-th stored edge, 0 = oldest. Returns an int, not an
// Edge: the Arduino IDE puts function prototypes above the struct definition.
int edgeIdx(int i) {
  return (edgeHead + EDGE_N - edgeCount + i) % EDGE_N;
}

// ---- bounded core 1 -> core 0 output (OutputEvent is defined in output_types.h) ----
queue_t outputQueue;
unsigned int reportedOutputDropped = 0; // core 0 only
unsigned int usbEpoch = 0;         // core 0's last observed keyboard session
unsigned int displayResetEpoch = 0; // most recent offline transition observed by core 0
unsigned int displayPracticeState = 0;
float displayDitUs = 80000.0f, displayPhaseErrorDits = Q_GOOD;
Edge displayEdges[EDGE_N];
int displayEdgeCount = 0;

bool postEvent(OutputEvent& event) {
  if (queue_try_add(&outputQueue, &event)) {
    return true;
  }
  // Single writer: load/store avoids a read-modify-write on Cortex-M0+.
  outputDropped.store(outputDropped.load(std::memory_order_relaxed) + 1,
                      std::memory_order_release);
  return false;
}

bool postOutput(const char* text, bool command, bool trace, bool usb) {
  OutputEvent event{};
  snprintf(event.text, sizeof event.text, "%s", text);
  event.command = command;
  event.trace = trace;
  event.usb = usb && keyboardOnline(keyboardEpoch);
  event.keyboardEpoch = keyboardEpoch;
  event.ditUs = ditUs;
  event.phaseErrorDits = phaseError;
  event.t = micros();
  if (trace) {
    event.edgeCount = edgeCount;
    for (int i = 0; i < edgeCount; i++) {
      event.edges[i] = edges[edgeIdx(i)];
    }
  }
  return postEvent(event);
}

void resetPracticeAttempt() {
  practiceFlash = 0;
  practiceAttempt[0] = 0;
  practiceLength = 0;
  practiceOverflow = practiceFinished = false;
  practiceDitSum = practiceDahSum = 0;
  practiceDitCount = practiceDahCount = 0;
  practiceMarkCount = 0;
  practiceMarksTruncated = false;
}

uint32_t nextPracticeRandom() {
  practiceRandom ^= practiceRandom << 13;
  practiceRandom ^= practiceRandom >> 17;
  practiceRandom ^= practiceRandom << 5;
  return practiceRandom;
}

bool postPractice(const char* feedback, bool diagnostics) {
  OutputEvent event{};
  event.practice = true;
  event.practiceFinished = practiceFinished;
  event.practiceOverflow = practiceOverflow;
  event.practiceSession = practiceSession;
  event.keyboardEpoch = keyboardEpoch;
  snprintf(event.practiceTarget, sizeof event.practiceTarget, "%s", practiceTarget);
  snprintf(event.practiceAttempt, sizeof event.practiceAttempt, "%s", practiceAttempt);
  snprintf(event.practiceFeedback, sizeof event.practiceFeedback, "%s", feedback);
  diagnostics = diagnostics && practiceDebugEnabled.load(std::memory_order_acquire);
  if (diagnostics) {
    event.practiceDiagnostics = true;
    event.practicePaddle = paddleMode;
    event.practiceDitSum = practiceDitSum;
    event.practiceDahSum = practiceDahSum;
    event.practiceDitCount = practiceDitCount;
    event.practiceDahCount = practiceDahCount;
    event.practiceMarkCount = practiceMarkCount;
    event.practiceMarksTruncated = practiceMarksTruncated;
    for (int i = 0; i < practiceMarkCount; i++) {
      event.practiceMarks[i] = practiceMarks[i];
    }
    event.speedTraceCount = speedTraceCount;
    event.speedTraceOmitted = speedTraceOmitted;
    for (int i = 0; i < speedTraceCount; i++) {
      int index = (speedTraceHead + SPEED_TRACE_CAPACITY - speedTraceCount + i) %
                  SPEED_TRACE_CAPACITY;
      event.speedTrace[i] = speedTrace[index];
    }
  }
  bool posted = postEvent(event);
  if (posted && diagnostics) {
    speedTraceHead = speedTraceCount = 0;
    speedTraceOmitted = 0;
  }
  return posted;
}

const char* practicePatternFor(char c) {
  for (const auto& entry : MORSE) {
    if (entry.text[0] == c && entry.text[1] == '\0') {
      return entry.pattern;
    }
  }
  return nullptr;
}

void stopPracticePlayback() {
  if (practicePlaybackPhase == 1) {
    noTone(BUZZER);
  }
  practicePlaybackPhase = 0;
  practicePlaybackPattern = nullptr;
}

void startPracticePlayback(bool wholeTarget, char correctedChar) {
  stopPracticePlayback();
  resetPracticeAttempt();
  postPractice("LISTENING", false);
  practicePlaybackWholeTarget = wholeTarget;
  practicePlaybackChar = practicePlaybackElement = 0;
  practicePlaybackPattern = practicePatternFor(wholeTarget ? practiceTarget[0] : correctedChar);
  if (!practicePlaybackPattern) {
    postPractice("PLAYBACK ERROR", false);
    return;
  }
  if (commandAckPhase == 1) {
    noTone(BUZZER);
  }
  commandAckPhase = 0;
  commandAckPattern = nullptr;
  practicePlaybackDitUs = (unsigned long)ditUs;
  practicePlaybackStartUs = micros();
  practicePlaybackPhase = wholeTarget ? 3 : 1;
  if (!wholeTarget) {
    tone(BUZZER, toneHz);
  }
}

void servicePracticePlayback(unsigned long nowUs) {
  if (!practicePlaybackPhase) {
    return;
  }
  unsigned long duration = practicePlaybackDitUs;
  if (practicePlaybackPhase == 3) {
    duration *= 7;
  } else if (practicePlaybackPhase == 1 && practicePlaybackPattern[practicePlaybackElement] == '-') {
    duration *= 3;
  } else if (practicePlaybackPhase == 2 && practicePlaybackElement == 0) {
    duration *= 3;
  }
  if (nowUs - practicePlaybackStartUs < duration) {
    return;
  }
  practicePlaybackStartUs = nowUs;
  if (practicePlaybackPhase == 2 || practicePlaybackPhase == 3) {
    practicePlaybackPhase = 1;
    tone(BUZZER, toneHz);
    return;
  }
  noTone(BUZZER);
  practicePlaybackElement++;
  if (!practicePlaybackPattern[practicePlaybackElement]) {
    practicePlaybackChar++;
    if (!practicePlaybackWholeTarget || !practiceTarget[practicePlaybackChar]) {
      practicePlaybackPhase = 0;
      practicePlaybackPattern = nullptr;
      postPractice("SEND CALL", false);
      return;
    }
    practicePlaybackPattern = practicePatternFor(practiceTarget[practicePlaybackChar]);
    if (!practicePlaybackPattern) {
      practicePlaybackPhase = 0;
      postPractice("PLAYBACK ERROR", false);
      return;
    }
    practicePlaybackElement = 0;
  }
  practicePlaybackPhase = 2;
}

void startPractice() {
  stopPracticePlayback();
  if (!practiceActive(practiceSession)) {
    speedTraceHead = speedTraceCount = 0;
    speedTraceOmitted = practiceDebugEnabled.load(std::memory_order_acquire) ?
                        (unsigned int)speedCount : 0;
    practiceSession++;
    practiceState.store(practiceSession, std::memory_order_release);
    consecutiveOfflineVs = 0;
  }
  if (!practiceRandom) {
    practiceRandom = (uint32_t)micros() | 1u;
  }
  const char* prefixes[] = {"SM", "K", "G", "DL", "VK", "JA", "F", "I", "EA", "PA",
                            "ON", "OH", "LA", "OZ", "SP", "VE", "ZL", "PY", "4X", "9A"};
  const char* prefix = prefixes[nextPracticeRandom() % (sizeof prefixes / sizeof prefixes[0])];
  int digit = nextPracticeRandom() % 10;
  char a = 'A' + nextPracticeRandom() % 26;
  char b = 'A' + nextPracticeRandom() % 26;
  char c = 'A' + nextPracticeRandom() % 26;
  snprintf(practiceTarget, sizeof practiceTarget, "%s%d%c%c%c", prefix, digit, a, b, c);
  if (nextPracticeRandom() % 10 == 0) {
    unsigned int suffix = nextPracticeRandom() % 3;
    char suffixChar = suffix == 0 ? 'P' : suffix == 1 ? 'M' : '0' + nextPracticeRandom() % 10;
    size_t length = strlen(practiceTarget);
    snprintf(practiceTarget + length, sizeof practiceTarget - length, "/%c", suffixChar);
  }
  resetPracticeAttempt();
  postPractice("SEND CALL", false);
}

void finishPracticeAttempt(unsigned long nowUs) {
  practiceFinished = true;
  const char* feedback = "CHECK COPY";
  char measuredFeedback[PRACTICE_FEEDBACK_CAPACITY];
  if (!practiceOverflow && !strcmp(practiceAttempt, practiceTarget)) {
    feedback = "COPY OK";
    if (!paddleMode && practiceDitCount > 0 && practiceDahCount > 0 && practiceDitSum > 0) {
      float ratio = (practiceDahSum / practiceDahCount) / (practiceDitSum / practiceDitCount);
      if (practiceDitCount >= 4 && practiceDahCount >= 2) {
        if (ratio < 2.65f) {
          feedback = "AVG DAHS SHORT";
        } else if (ratio > 3.5f) {
          feedback = "AVG DAHS LONG";
        }
      }
      if (ratio >= 99.95f) {
        snprintf(measuredFeedback, sizeof measuredFeedback, "%s >99:1", feedback);
      } else {
        unsigned int tenths = (unsigned int)(ratio * 10 + 0.5f);
        snprintf(measuredFeedback, sizeof measuredFeedback, "%s %u.%u:1",
                 feedback, tenths / 10, tenths % 10);
      }
      feedback = measuredFeedback;
    }
  }
  practiceFlash = strcmp(feedback, "CHECK COPY") ? 1 : 2;
  practiceFlashStartUs = nowUs;
  updatePixel(practiceFlashStartUs, true);
  postPractice(feedback, true);
}

bool addPracticeSymbol(const char* text) {
  if (practiceFinished) {
    resetPracticeAttempt();
  }
  bool callsignCharacter = text[0] && !text[1] &&
                           ((text[0] >= 'A' && text[0] <= 'Z') ||
                            (text[0] >= '0' && text[0] <= '9') || text[0] == '/');
  char decoded = callsignCharacter ? text[0] : '?';
  if (practiceLength < (int)strlen(practiceTarget) && decoded != practiceTarget[practiceLength]) {
    startPracticePlayback(false, practiceTarget[practiceLength]);
    return true;
  }
  if (practiceLength < (int)sizeof practiceAttempt - 1) {
    practiceAttempt[practiceLength++] = decoded;
    practiceAttempt[practiceLength] = 0;
  } else {
    practiceOverflow = true;
  }
  practiceDitSum += symbolDitSum;
  practiceDahSum += symbolDahSum;
  practiceDitCount += symbolDitCount;
  practiceDahCount += symbolDahCount;
  for (int i = 0; i < symbolMarkCount; i++) {
    if (practiceMarkCount < PRACTICE_MARK_CAPACITY) {
      practiceMarks[practiceMarkCount++] = symbolMarks[i];
    } else {
      practiceMarksTruncated = true;
    }
  }
  practiceMarksTruncated |= symbolMarksTruncated;
  postPractice(practiceOverflow ? "TOO LONG" : "SENDING", false);
  return false;
}

// The nearest matching-polarity transition is the previous edge when the wave
// already has this level, otherwise the next edge. Use its actual scheduled period.
void scoreEdge(unsigned long t) {
  updateReferenceOutput(t);
  unsigned long tick = referenceNextUs;
  if (anchorDown == referenceWaveHigh) {
    tick -= referencePeriodUs;
  }
  float e = (float)(long)(t - tick) / referencePeriodUs;
  e = constrain(e, -1.0f, 1.0f);
  phaseError = 0.8f * phaseError + 0.2f * fabsf(e);
  pushEdge(t);
  updatePixel(t, keyboardOnline(keyboardEpoch));
}

// ---- display ----
// 128x64 SH1106, full buffer. Layout (pages are 8 px tall):
//   y  0..12   status row
//   y 13..38   two text rows           (status + text cover pages 0..4)
//   y 40..63   trace = pages 5..7      (redrawn after each decoded character)
// Drawing only fills the buffer and marks pages dirty. serviceDisplay() sends ONE
// page per call on core 0; I2C never blocks core 1's key polling.
// Invariant: the text area (pages 0..4) and the trace (pages 5..7) never share a
// page, so redrawing one never forces a resend of the other (TRACE_Y is a multiple of 8).
#define DISPLAY_FONT u8g2_font_7x13_tf
const int CHAR_W = 7, ROW_H = 13;  // font cell; change together with DISPLAY_FONT
const int COLS = 128 / CHAR_W;     // 18 characters per text row
const int STATUS_H = ROW_H;
const int ROWS = 2;                // text rows below the status row
const int TRACE_Y = 40;            // first pixel row of the trace area (a multiple of 8)

char lines[ROWS][COLS + 1];        // text shown on the OLED (+1 for the terminating 0)
int curLine = 0, col = 0;          // cursor: current text row and column
uint8_t dirty = 0;                 // bit n set = page n needs sending

// Blank the OLED after a minute without anything to show to prevent burn-in.
const unsigned long DISPLAY_BLANK_MS = 60UL * 1000UL;
unsigned long lastDisplayActivityMs = 0;
bool displayBlanked = false;

void wakeDisplay() {
  lastDisplayActivityMs = millis();
  if (displayBlanked) {
    u8g2.setPowerSave(0);
    displayBlanked = false;
  }
}

// Mark every 8-pixel page that touches pixel rows y0..y1 as dirty.
void markPages(int y0, int y1) {
  wakeDisplay();                   // anything drawn wakes a blanked display
  for (int p = y0 / 8; p <= y1 / 8 && p < 8; p++) {
    dirty |= (1 << p);
  }
}

void markRows(int firstRow, int lastRow) {          // 0-based text rows
  markPages(STATUS_H + firstRow * ROW_H, STATUS_H + (lastRow + 1) * ROW_H - 1);
}

// Send the lowest dirty page (128 bytes, ~3 ms at 400 kHz). updateDisplayArea() takes
// tile coordinates: x tile 0, y tile p, 16 tiles wide, 1 tile high.
void serviceDisplay() {            // send one dirty page
  if (!dirty) {
    return;
  }
  int p = 0;
  while (!(dirty & (1 << p))) {
    p++;
  }
  dirty &= ~(1 << p);
  u8g2.updateDisplayArea(0, p, 16, 1);
}

// Status row uses core 0's copied speed/quality snapshot, not live core 1 state.
// WPM = 1,200,000 / displayDitUs; Q is 100 % at Q_GOOD and 0 % at Q_BAD.
void drawStatus() {
  char buf[26];
  int q = (int)(100 * (1.0f - qualityT(displayPhaseErrorDits)) + 0.5f);
  snprintf(buf, sizeof buf, "%s %2dWPM Q %3d%%", keyboardOnline(usbEpoch) ? "CW" : "OFF",
           (int)(1200000.0 / displayDitUs + 0.5), q);
  u8g2.setDrawColor(0); u8g2.drawBox(0, 0, 128, STATUS_H); u8g2.setDrawColor(1);
  u8g2.drawStr(0, 0, buf);
  markPages(0, STATUS_H - 1);
}

// Redraw text row i (0-based).
void drawRow(int i) {
  int y = STATUS_H + i * ROW_H;
  u8g2.setDrawColor(0); u8g2.drawBox(0, y, 128, ROW_H); u8g2.setDrawColor(1);
  u8g2.drawStr(0, y, lines[i]);
}

// Move to the next text row; when the bottom is reached, scroll everything up.
void newLine(bool &scrolled) {
  if (curLine < ROWS - 1) {
    curLine++;
  } else {
    memmove(lines[0], lines[1], (ROWS - 1) * (COLS + 1));
    scrolled = true;
  }
  lines[curLine][0] = 0;
  col = 0;
}

// Idle screen is shown at boot and after going offline, until the next output.
bool idleScreen = false;
void renderTrace(unsigned long tEnd);

void drawIdle() {
  memset(lines, 0, sizeof lines);
  curLine = col = 0;
  displayEdgeCount = 0;
  char ver[COLS + 1];
  snprintf(ver, sizeof ver, "v%s", FIRMWARE_VERSION);
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_10x20_tf);
  u8g2.drawStr(0, 0, "DITBOARD");
  u8g2.setFont(u8g2_font_6x10_tf);
  u8g2.drawStr(86, 10, ver);
  u8g2.drawStr(0, 24, "(c) SM5SYO / Mike");
  u8g2.drawStr(0, 38, "VVV/<SK> kbd ON/OFF");
  u8g2.drawStr(0, 50, "<CMD> P = practice");
  u8g2.setFont(DISPLAY_FONT);
  markPages(0, 63);
  idleScreen = true;
}

void drawPracticeChar(int x, int y, char character) {
  char text[] = {character, 0};
  u8g2.drawStr(x, y, text);
  if (character == '0') {
    u8g2.drawBox(x + 4, y + 6, 2, 3);
  }
}

void drawPractice(const char* target, const char* attempt, const char* feedback,
                  bool finished, bool overflow) {
  const int attemptY = 22;
  int targetLength = strlen(target), attemptLength = strlen(attempt);
  int slotWidth = targetLength > 6 ? 13 : 17;
  int visibleSlots = targetLength > 6 ? 9 : 7;
  idleScreen = false;
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_10x20_tf);
  for (int i = 0; i < targetLength; i++) {
    drawPracticeChar(i * slotWidth, 0, target[i]);
  }
  // The attempt uses the same font and slots, directly below the target character.
  for (int i = 0; i < visibleSlots && (i < attemptLength || (finished && i < targetLength)); i++) {
    int x = i * slotWidth;
    bool missing = i >= attemptLength;
    bool mismatch = missing || i >= targetLength || attempt[i] != target[i];
    if (mismatch) {
      int boxX = x > 1 ? x - 2 : 0;
      u8g2.drawBox(boxX, attemptY, x + 12 - boxX, 20);
      u8g2.setDrawColor(0);
    }
    drawPracticeChar(x, attemptY, missing ? '-' : attempt[i]);
    u8g2.setDrawColor(1);
  }
  if (overflow || attemptLength > visibleSlots) {
    u8g2.drawStr(118, attemptY, "+");
  }
  u8g2.setFont(u8g2_font_6x10_tf);
  // The prompts "SEND CALL" and "SENDING" are implied by the target and attempt rows.
  if (overflow && !strcmp(feedback, "CHECK COPY")) {
    u8g2.drawStr(0, 44, "TOO LONG");
  } else if (strcmp(feedback, "CHECK COPY") && strcmp(feedback, "SEND CALL") &&
             strcmp(feedback, "SENDING")) {
    u8g2.drawStr(0, 44, feedback);
  }
  u8g2.drawStr(0, 54, "? <BT> <SK>");
  u8g2.setFont(DISPLAY_FONT);
  markPages(0, 63);
}

void leaveIdle() {
  if (!idleScreen) {
    return;
  }
  idleScreen = false;
  u8g2.setDrawColor(0); u8g2.drawBox(0, 0, 128, 64); u8g2.setDrawColor(1);
  for (int i = 0; i < ROWS; i++) {
    drawRow(i);
  }
  drawStatus();
  renderTrace(micros());
  markPages(0, 63);
}

// Append text to the on-screen lines. '\n' starts a new row, '\b' deletes the previous
// character on the CURRENT row only (it does not jump back a row). Only the rows that
// changed are redrawn (all of them if the text scrolled).
void showText(const char* s) {
  leaveIdle();
  bool scrolled = false;
  int from = curLine;
  for (; *s; s++) {
    char c = *s;
    if (c == '\n') {
      newLine(scrolled);
    } else if (c == '\b') {
      if (col > 0) {
        lines[curLine][--col] = 0;
      }
    } else {
      if (col >= COLS) {
        newLine(scrolled);
      }
      lines[curLine][col++] = c;
      lines[curLine][col] = 0;
    }
  }
  if (scrolled) {
    for (int i = 0; i < ROWS; i++) {
      drawRow(i);
    }
    markRows(0, ROWS - 1);
  } else {
    for (int i = from; i <= curLine; i++) {
      drawRow(i);
    }
    markRows(from, curLine);
  }
}

// ---- trace: the key and dit-train reference over the last ~21 dits ----
// Solid key bars sit above a separate, unfilled reference square wave.
// A correctly aligned dit spans one low pulse; a dah spans low-high-low.
const int PX_PER_DIT = 6;          // horizontal scale: 128 px = ~21 dits at any speed
const int KEY_Y = 41, KEY_H = 11;
const int REF_Y = 55, REF_H = 8;

// Draw the trace into the frame buffer (and mark its pages dirty). The picture is a
// window of 128 px ending at time tEnd. For every pixel column the corresponding time
// is looked up in the edge history:
//   - reference wave: advance the latest edge's scheduled wave;
//     segments older than PAUSE_DITS are blank
//   - key bars: the key is down if the latest edge before T was a down edge
// ri/ki only move forward because T increases with x.
void renderTrace(unsigned long tEnd) {            // tEnd = right edge of the picture
  u8g2.setDrawColor(0);
  u8g2.drawBox(0, TRACE_Y, 128, 64 - TRACE_Y);
  u8g2.setDrawColor(1);
  u8g2.drawHLine(0, KEY_Y + KEY_H, 128);

  if (displayEdgeCount > 0) {
    float pxDur = displayDitUs / PX_PER_DIT;        // us per pixel
    unsigned long tStart = tEnd - (unsigned long)(128 * pxDur);
    int ri = -1, ki = -1;                         // current reference segment / key edge
    bool previousReferenceValid = false, previousReferenceHigh = false;
    for (int x = 0; x < 128; x++) {
      unsigned long T = tStart + (unsigned long)(x * pxDur);
      while (ri + 1 < displayEdgeCount && (long)(T - displayEdges[ri + 1].t) >= 0) {
        ri++;
      }
      while (ki + 1 < displayEdgeCount && (long)(T - displayEdges[ki + 1].t) >= 0) {
        ki++;
      }

      bool keyDown = ki >= 0 && displayEdges[ki].down;
      if (keyDown) {
        u8g2.drawVLine(x, KEY_Y, KEY_H);
      }
      bool referenceValid = false, referenceHigh = false;
      if (ri >= 0) {
        const Edge& r = displayEdges[ri];
        float dt = (float)(long)(T - r.t);
        if (dt <= PAUSE_DITS * r.ditUs) {
          unsigned long next = r.referenceNextUs;
          bool high = r.referenceHigh;
          unsigned long period = r.referencePeriodUs;
          advanceReference(T, next, high, period, r.ditUs);
          referenceValid = true;
          referenceHigh = high;
        }
      }
      if (referenceValid) {
        if ((previousReferenceValid && referenceHigh != previousReferenceHigh) ||
            (!previousReferenceValid && referenceHigh && x > 0)) {
          u8g2.drawVLine(x, REF_Y, REF_H);
        } else {
          // The internal high state cues key-down, so draw it at the low level.
          u8g2.drawVLine(x, referenceHigh ? REF_Y + REF_H - 1 : REF_Y, 1);
        }
      }
      previousReferenceValid = referenceValid;
      previousReferenceHigh = referenceHigh;
    }
  }
  markPages(TRACE_Y, 63);
}

// Local feedback only: command labels must not be typed into the host application.
void emit(const char* s) { Serial.print(s); showText(s); }

// ---- USB keyboard: one press/release report per pass, no Keyboard.write() delays ----
const int USB_KEY_N = 32;
uint8_t usbKeys[USB_KEY_N];
int usbKeyHead = 0, usbKeyCount = 0;
bool usbKeyDown = false;
uint8_t usbKeyPressed = 0;
uint8_t usbModifierState = 0;
std::string helpText;
size_t helpPosition = 0;
unsigned int helpEpoch = 0;

void syncKeyboardState() {
  unsigned int epoch = keyboardState.load(std::memory_order_acquire);
  if (epoch == usbEpoch) {
    return;
  }
  usbKeyHead = usbKeyCount = 0;
  helpPosition = helpText.size();
  unsigned int previousEpoch = usbEpoch;
  usbEpoch = epoch;
  Serial.println(keyboardOnline(epoch) ? "\nKeyboard ONLINE" : "\nKeyboard OFFLINE");
  if (keyboardOnline(epoch)) {
    if (epoch - previousEpoch > 1) {
      displayResetEpoch = epoch - 1;
      drawIdle();
    }
    leaveIdle();
    drawStatus();
  } else {
    displayResetEpoch = epoch;
    drawIdle();
  }
}

void queueKey(uint8_t key) {
  if (!keyboardOnline(usbEpoch) || keyboardState.load(std::memory_order_acquire) != usbEpoch) {
    return;
  }
  if (!tud_mounted()) {
    Serial.println("\nUSB keyboard: not connected; key dropped");
    return;
  }
  if (usbKeyCount == USB_KEY_N) {
    Serial.println("\nUSB keyboard: queue full; key dropped");
    return;
  }
  usbKeys[(usbKeyHead + usbKeyCount) % USB_KEY_N] = key;
  usbKeyCount++;
}

bool updateUsbModifiers(uint8_t desired) {
  const uint8_t masks[] = {1, 2};
  const uint8_t keys[] = {KEY_LEFT_CTRL, KEY_RIGHT_CTRL};
  const char* names[] = {"left", "right"};
  for (int i = 0; i < 2; i++) {
    if ((usbModifierState & masks[i]) && !(desired & masks[i])) {
      Keyboard.release(keys[i]);
      usbModifierState &= static_cast<uint8_t>(~masks[i]);
      return true;
    }
  }
  for (int i = 0; i < 2; i++) {
    if ((desired & masks[i]) && !(usbModifierState & masks[i])) {
      if (Keyboard.press(keys[i])) {
        usbModifierState |= masks[i];
      } else {
        Serial.print("\nUSB keyboard: ");
        Serial.print(names[i]);
        Serial.println(" Ctrl press failed");
      }
      return true;
    }
  }
  return false;
}

void typeText(const char* s, bool usb) {
  emit(s);
  if (!usb) {
    return;
  }
  bool letter = s[0] >= 'A' && s[0] <= 'Z' && s[1] == '\0';
  for (; *s; s++) {
    uint8_t key = (uint8_t)*s;
    if (letter) {
      key = key - 'A' + 'a';
    } else if (key == '\n') {
      key = KEY_RETURN;
    } else if (key == '\b') {
      key = KEY_BACKSPACE;
    }
    queueKey(key);
  }
}

void serviceKeyboard() {
  syncKeyboardState();
  if (!tud_mounted()) {
    if (usbKeyCount || usbKeyDown || usbModifierState) {
      Serial.println("\nUSB keyboard: disconnected; pending keys dropped");
      usbKeyHead = usbKeyCount = 0;
      Keyboard.releaseAll();             // clear local pressed state; cross-core events are separate
      usbKeyDown = false;
      usbKeyPressed = 0;
      usbModifierState = 0;
    }
    return;
  }
  // Preflight readiness so the core's HIDReady() does not wait for the host.
  if (!tud_hid_ready()) {
    return;
  }
  bool controlMode = ctrlMode.load(std::memory_order_acquire);
  uint8_t desired = controlMode && keyboardOnline(usbEpoch) &&
                    keyboardState.load(std::memory_order_acquire) == usbEpoch
                        ? ctrlModifiers.load(std::memory_order_acquire)
                        : 0;
  if (usbKeyDown) {
    if (controlMode) {
      Keyboard.release(usbKeyPressed);
    } else {
      Keyboard.releaseAll();
      usbModifierState = 0;
    }
    usbKeyDown = false;
    usbKeyPressed = 0;
    return;
  }
  if (!controlMode && usbModifierState) {
    Keyboard.releaseAll();
    usbModifierState = 0;
    return;
  }
  if (controlMode && updateUsbModifiers(desired)) {
    return;
  }
  if (keyboardOnline(usbEpoch) && usbKeyCount &&
      keyboardState.load(std::memory_order_acquire) == usbEpoch) {
    usbKeyPressed = usbKeys[usbKeyHead];
    if (Keyboard.press(usbKeyPressed)) {
      usbKeyDown = true;
    } else {
      usbKeyPressed = 0;
      Serial.println("\nUSB keyboard: unsupported key dropped");
    }
    usbKeyHead = (usbKeyHead + 1) % USB_KEY_N;
    usbKeyCount--;
  }
}

void sendKey(uint8_t key, const char* label, bool usb) {
  emit(label);
  if (usb) {
    queueKey(key);
  }
}

void sendHelp(bool usb) {
  if (helpText.empty()) {
    helpText = "\nDitBoard ";
    helpText += FIRMWARE_VERSION;
    helpText += "\nAuthor: Mike / SM5SYO\nHardware target: Waveshare RP2040-Zero (RP2040)\n"
                "Morse (character: code):\n";
    for (const auto& entry : MORSE) {
      if (!strcmp(entry.text, "\n")) {
        helpText += "Newline (BT)";
      } else if (!strcmp(entry.text, "\b")) {
        helpText += "Backspace (error)";
      } else {
        helpText += entry.text;
      }
      helpText += ": ";
      helpText += entry.pattern;
      helpText += "\n";
    }
    helpText += "Commands: <CMD> (-.-.-) followed by:\n";
    for (size_t i = 0; i < sizeof COMMANDS / sizeof COMMANDS[0]; i++) {
      helpText += COMMANDS[i].selector;
      helpText += ' ';
      for (const auto& entry : MORSE) {
        if (entry.text[0] == COMMANDS[i].selector && entry.text[1] == '\0') {
          helpText += entry.pattern;
          break;
        }
      }
      helpText += ' ';
      helpText += COMMANDS[i].help;
      helpText += '\n';
    }
    helpText += "VVV (...- ...- ...-) Online; <SK> (...-.-) Offline\n";
  }
  emit("<HELP>");
  Serial.print(helpText.c_str());
  if (usb && tud_mounted()) {
    helpPosition = 0;
    helpEpoch = usbEpoch;
  }
}

void serviceHelp() {
  if (helpPosition >= helpText.size()) {
    return;
  }
  if (!keyboardOnline(usbEpoch) || helpEpoch != usbEpoch ||
      keyboardState.load(std::memory_order_acquire) != usbEpoch || !tud_mounted()) {
    helpPosition = helpText.size();
    return;
  }
  // Leave room for one complete decoded output event if the user interrupts help.
  if (usbKeyCount < USB_KEY_N - (int)sizeof(OutputEvent::text)) {
    char c = helpText[helpPosition++];
    queueKey(c == '\n' ? KEY_RETURN : (uint8_t)c);
  }
}

// ---- commands (arrow keys etc.) ----
// Keyed as <CMD> (-.-.-) followed by one character. Send a USB key only when eligible,
// and keep the readable name on Serial/OLED. Unknown commands send no USB key.
// Note: out[0] of the decoded item is used, so prosigns such as "<AR>" map to "<?>".
bool gamingMode = false;  // core 0 only; applies to output events in queue order

int commandIndex(char selector) {
  for (size_t i = 0; i < sizeof COMMANDS / sizeof COMMANDS[0]; i++) {
    if (COMMANDS[i].selector == selector) {
      return i;
    }
  }
  return -1;
}

void sendCommand(char c, bool usb) {
  int index = commandIndex(c);
  if (index < 0) {
    emit("<?>");
    return;
  }
  const Command& command = COMMANDS[index];
  switch (command.action) {
    case COMMAND_KEY:
      sendKey(command.key, command.label, usb);
      break;
    case COMMAND_CTRL_MODE: {
      bool enabled = !ctrlMode.load(std::memory_order_acquire);
      ctrlMode.store(enabled, std::memory_order_release);
      usbKeyHead = usbKeyCount = 0;
      helpPosition = helpText.size();
      emit(enabled ? "<CTRL MODE>" : "<TEXT MODE>");
      break;
    }
    case COMMAND_FASTER:
    case COMMAND_SLOWER:
      speedDeltaWpm.fetch_add(command.action == COMMAND_FASTER ? 5 : -5,
                              std::memory_order_acq_rel);
      emit(command.label);
      break;
    case COMMAND_GAME_MODE:
      gamingMode = !gamingMode;
      emit(gamingMode ? "<GAME MODE>" : "<GAME OFF>");
      break;
    case COMMAND_HELP:
      sendHelp(usb && !ctrlMode.load(std::memory_order_acquire));
      break;
    case COMMAND_PRACTICE:
      // Practice is started on core 1 in publishDecodedSymbol().
      break;
    case COMMAND_TONE:
      // Frequency entry is handled on core 1 in publishDecodedSymbol().
      break;
  }
}

void startCommandAck(bool recognized) {
  commandAckPattern = recognized ? ".-." : "..--..";
  commandAckElement = 0;
  commandAckPhase = 1;
  commandAckStartUs = micros();
  // Playback runs at 1.5 times the estimated keying speed.
  commandAckDitUs = (unsigned long)(ditUs / 1.5f);
  tone(BUZZER, toneHz);
}

void serviceCommandAck(unsigned long nowUs) {
  if (!commandAckPhase) {
    return;
  }
  unsigned long duration = commandAckDitUs;
  if (commandAckPhase == 1 && commandAckPattern[commandAckElement] == '-') {
    duration *= 3;
  }
  if (nowUs - commandAckStartUs < duration) {
    return;
  }
  commandAckStartUs = nowUs;
  if (commandAckPhase == 1) {
    noTone(BUZZER);
    commandAckElement++;
    if (!commandAckPattern[commandAckElement]) {
      commandAckPattern = nullptr;
      commandAckPhase = 0;
    } else {
      commandAckPhase = 2;
    }
  } else {
    tone(BUZZER, toneHz);
    commandAckPhase = 1;
  }
}

bool isPrintableAscii(const char* text) {
  for (const char* p = text; *p; p++) {
    if (*p < ' ' || *p > '~') {
      return false;
    }
  }
  return *text != 0;
}

bool handleOfflineActivation(const char* text) {
  if (keyboardOnline(keyboardEpoch)) {
    return false;
  }
  if (!strcmp(text, "V")) {
    consecutiveOfflineVs++;
  } else {
    consecutiveOfflineVs = 0;
  }
  if (consecutiveOfflineVs == 3) {
    setKeyboardOnline(true);
    return true;
  }
  return false;
}

void finishToneCommand(bool acknowledge) {
  bool valid = !toneInvalid && (!toneHasDigits || toneUnits >= MIN_TONE_UNITS);
  enteringTone = false;
  if (valid) {
    toneHz = toneHasDigits ? toneUnits * 100 : DEFAULT_TONE_HZ;
  }
  if (!acknowledge) {
    tone(BUZZER, toneHz);
  }
  if (postOutput(valid ? "<TONE>" : "<?>", false, true, false)) {
    if (acknowledge) {
      startCommandAck(valid);
    }
  }
}

void publishDecodedSymbol(const char* text, bool printable, bool recognized) {
  bool special = false;
  if (enteringTone) {
    if (text[0] >= '0' && text[0] <= '9' && text[1] == '\0') {
      unsigned int digit = text[0] - '0';
      toneHasDigits = true;
      if (toneUnits > (MAX_TONE_UNITS - digit) / 10) {
        toneInvalid = true;
      } else {
        toneUnits = toneUnits * 10 + digit;
      }
      pendingWordSpace = false;
      return;
    }
    finishToneCommand(true);
  }
  if (!strcmp(text, "<SK>")) {
    if (practiceActive(practiceSession)) {
      stopPracticePlayback();
      practiceSession++;
      practiceState.store(practiceSession, std::memory_order_release);
    }
    setKeyboardOnline(false);
    special = true;
    postOutput(text, false, true, false);
    edgeHead = edgeCount = 0;
  } else if (!practiceActive(practiceSession) && handleOfflineActivation(text)) {
    special = true;
    postOutput(text, false, true, false);
  } else if (practiceActive(practiceSession) && !strcmp(text, "\n")) {
    awaitingCommandSelector = false;
    startPractice();
    special = true;
  } else {
    if (!strcmp(text, "<CMD>")) {
      awaitingCommandSelector = true;
      special = true;
      if (!practiceActive(practiceSession)) {
        postOutput("", true, true, false);
      }
    } else if (awaitingCommandSelector) {
      awaitingCommandSelector = false;
      special = true;
      if (practiceActive(practiceSession)) {
        postPractice("USE BT OR SK", false);
        startCommandAck(false);
      } else if (!strcmp(text, "P")) {
        if (keyboardOnline(keyboardEpoch)) {
          postOutput("<OFF>", false, true, false);
          startCommandAck(false);
        } else {
          startPractice();
          startCommandAck(true);
        }
      } else if (!strcmp(text, "F")) {
        enteringTone = true;
        toneHasDigits = toneInvalid = false;
        toneUnits = 0;
      } else if (postOutput(text, true, true, true)) {
        startCommandAck(commandIndex(text[0]) >= 0);
      }
    } else if (practiceActive(practiceSession)) {
      if (recognized && !strcmp(text, "?")) {
        startPracticePlayback(true, '\0');
        special = true;
      } else {
        special = addPracticeSymbol(text);
      }
    } else {
      postOutput(text, false, true, true);
    }
  }
  pendingWordSpace = !special && (printable || practiceActive(practiceSession));
}

// Decode one completed Morse pattern and publish its output snapshot.
void flushChar() {
  morseSymbol[symbolLength] = 0;
  const char* text = awaitingCommandSelector ? "<?>" : "?";
  bool recognized = false;
  for (const auto& entry : MORSE) {
    if (!strcmp(entry.pattern, morseSymbol)) {
      text = entry.text;
      recognized = true;
      break;
    }
  }
  publishDecodedSymbol(text, isPrintableAscii(text), recognized);
  symbolLength = 0;
  symbolDitSum = symbolDahSum = 0;
  symbolDitCount = symbolDahCount = 0;
  symbolMarkCount = 0;
  symbolMarksTruncated = false;
}

void setup() {
  queue_init(&outputQueue, sizeof(OutputEvent), OUTPUT_N);
  Serial.begin(115200);
  Keyboard.begin(KEYBOARD_LAYOUT);
  Serial.println("Keyboard OFFLINE; key VVV to enable");

  Wire.setSDA(OLED_SDA);                  // I2C pins must be chosen before the first use of Wire
  Wire.setSCL(OLED_SCL);
  u8g2.begin();
  u8g2.setBusClock(400000);               // I2C fast mode (a page = ~3 ms). Many SH1106 modules also
                                          // accept 1000000 (~1 ms per page): try it if yours does.
  u8g2.setFont(DISPLAY_FONT);
  u8g2.setFontPosTop();                   // y coordinate of drawStr() = top of the glyphs
  u8g2.clearBuffer();
  u8g2.sendBuffer();
  drawIdle();
  while (dirty) {
    serviceDisplay();
  }
  outputReady.store(true, std::memory_order_release);
}

void reportDroppedOutput() {
  unsigned int dropped = outputDropped.load(std::memory_order_acquire);
  if (dropped == reportedOutputDropped) {
    return;
  }
  Serial.print("\nOutput queue full; dropped events: ");
  Serial.println(dropped - reportedOutputDropped);
  reportedOutputDropped = dropped;
  showText("<OVF>");
}

void processOutputText(const char* text, bool command, bool usb, unsigned int eventEpoch,
                       float eventDitUs, float eventPhaseErrorDits) {
  displayDitUs = eventDitUs;
  displayPhaseErrorDits = eventPhaseErrorDits;
  bool usbEligible = usb && keyboardOnline(usbEpoch) &&
                     eventEpoch == usbEpoch &&
                     keyboardState.load(std::memory_order_acquire) == usbEpoch;
  if (text[0] || command) {
    helpPosition = helpText.size();
  }
  if (command) {
    if (text[0]) {
      sendCommand(text[0], usbEligible);
    }
  } else if (text[0] && !(gamingMode && !strcmp(text, " "))) {
    if (ctrlMode.load(std::memory_order_acquire)) {
      emit(text);
    } else {
      typeText(text, usbEligible);
    }
  }
  leaveIdle();
  drawStatus();
}

// With SCREENSHOT_DUMP defined, sending 'S' prints the frame buffer as hex.
#ifdef SCREENSHOT_DUMP
void printScreenshot() {
  const uint8_t* buf = u8g2.getBufferPtr();
  Serial.println("\nSCREEN");
  for (int p = 0; p < 8; p++) {
    for (int x = 0; x < 128; x++) {
      Serial.printf("%02x", buf[p * 128 + x]);
    }
    Serial.println();
  }
  Serial.println("END");
}
#endif

void serviceSerialCommands() {
  while (Serial.available()) {
    int input = Serial.read();
    if (input == 'D') {
      bool enabled = !practiceDebugEnabled.load(std::memory_order_relaxed);
      practiceDebugEnabled.store(enabled, std::memory_order_release);
      if (enabled) {
        speedTraceHead = speedTraceCount = 0;
        speedTraceOmitted = (unsigned int)speedCount;
        practiceMarksTruncated = practiceDitCount + practiceDahCount > 0 ||
                                 symbolMarkCount > 0;
        symbolMarkCount = 0;
        symbolMarksTruncated = false;
      } else {
        speedTraceHead = speedTraceCount = 0;
        speedTraceOmitted = 0;
        practiceMarkCount = 0;
        practiceMarksTruncated = false;
        symbolMarkCount = 0;
        symbolMarksTruncated = false;
      }
      Serial.println(enabled ? "Practice debug ON" : "Practice debug OFF");
    }
#ifdef SCREENSHOT_DUMP
    else if (input == 'S') {
      printScreenshot();
    }
#endif
  }
}

void printPracticeDiagnostics(const OutputEvent& event) {
  if (event.practicePaddle) {
    Serial.print("\nPractice timing: paddle marks are not measured");
    return;
  }
  char line[160];
  unsigned long ditAverage = event.practiceDitCount ?
      (unsigned long)(event.practiceDitSum / event.practiceDitCount) : 0;
  unsigned long dahAverage = event.practiceDahCount ?
      (unsigned long)(event.practiceDahSum / event.practiceDahCount) : 0;
  snprintf(line, sizeof line, "\nPractice timing: dits=%d avg_us=%lu dahs=%d avg_us=%lu",
           event.practiceDitCount, ditAverage, event.practiceDahCount, dahAverage);
  Serial.print(line);
  if (event.practiceDitCount && event.practiceDahCount && event.practiceDitSum > 0) {
    float ratio = (event.practiceDahSum / event.practiceDahCount) /
                  (event.practiceDitSum / event.practiceDitCount);
    unsigned long ratioMilli = (unsigned long)(ratio * 1000);
    snprintf(line, sizeof line, " ratio~%lu.%03lu", ratioMilli / 1000, ratioMilli % 1000);
    Serial.print(line);
  } else {
    Serial.print(" ratio=n/a");
  }
  for (int i = 0; i < event.practiceMarkCount; i++) {
    const PracticeMark& mark = event.practiceMarks[i];
    bool dah = mark.durationUs > 2 * mark.ditUs;
    unsigned long wpmTenths = (unsigned long)(12000000.0f / mark.ditUs);
    snprintf(line, sizeof line,
             "\n  %d: %s mark_us=%lu gap_before_us=%lu dit_est_us=%lu threshold_us=%lu wpm~%lu.%lu",
             i + 1, dah ? "dah" : "dit", (unsigned long)mark.durationUs,
             (unsigned long)mark.gapBeforeUs,
             (unsigned long)mark.ditUs, (unsigned long)(2 * mark.ditUs),
             wpmTenths / 10, wpmTenths % 10);
    Serial.print(line);
  }
  if (event.practiceMarksTruncated) {
    Serial.print("\n  Further marks omitted; averages include all marks");
  }
  snprintf(line, sizeof line, "\nSpeed tracking: marks=%d omitted=%u", event.speedTraceCount,
           event.speedTraceOmitted);
  Serial.print(line);
  for (int i = 0; i < event.speedTraceCount; i++) {
    const SpeedTrace& trace = event.speedTrace[i];
    const char* status = "unknown";
    switch (trace.status) {
      case SPEED_FILLING: status = "filling"; break;
      case SPEED_NO_FIT: status = "no_fit"; break;
      case SPEED_NO_FIT_RETAINED: status = "no_fit_confidence_retained"; break;
      case SPEED_NO_FIT_RESET: status = "no_fit_confidence_reset"; break;
      case SPEED_CONFIRMING: status = "confirming"; break;
      case SPEED_CANDIDATE_RESTART: status = "candidate_changed"; break;
      case SPEED_UPDATED: status = "accepted"; break;
      case SPEED_MARK_OUTLIER: status = "new_mark_outlier"; break;
    }
    snprintf(line, sizeof line,
             "\n  %d: mark_us=%lu window=%u fit_us=%lu inliers=%u dits=%u dahs=%u"
             " candidate_us=%lu confirmations=%u fresh=%u trusted_us=%lu %s",
             i + 1, (unsigned long)trace.markUs, (unsigned int)trace.windowCount,
             (unsigned long)trace.fitUs, (unsigned int)trace.inliers,
             (unsigned int)trace.dits, (unsigned int)trace.dahs,
             (unsigned long)trace.candidateUs, (unsigned int)trace.confirmations,
             (unsigned int)trace.freshMarks, (unsigned long)trace.trustedUs, status);
    Serial.print(line);
  }
}

void loop() {
  serviceSerialCommands();
  syncKeyboardState();
  unsigned int currentPractice = practiceState.load(std::memory_order_acquire);
  if (currentPractice != displayPracticeState) {
    if (practiceActive(displayPracticeState) && !practiceActive(currentPractice) &&
        !keyboardOnline(usbEpoch)) {
      drawIdle();
    }
    displayPracticeState = currentPractice;
  }
  reportDroppedOutput();
  OutputEvent event;
  if (!displayBlanked && millis() - lastDisplayActivityMs >= DISPLAY_BLANK_MS) {
    u8g2.setPowerSave(1);
    displayBlanked = true;
  }
  if (queue_try_remove(&outputQueue, &event)) {
    if (event.practice) {
      if (event.practiceSession == practiceState.load(std::memory_order_acquire) &&
          practiceActive(event.practiceSession)) {
        drawPractice(event.practiceTarget, event.practiceAttempt, event.practiceFeedback,
                     event.practiceFinished, event.practiceOverflow);
        Serial.print("\nPractice: ");
        Serial.print(event.practiceTarget);
        Serial.print(" / ");
        Serial.print(event.practiceAttempt);
        Serial.print(" / ");
        Serial.print(event.practiceFeedback);
        if (event.practiceDiagnostics) {
          printPracticeDiagnostics(event);
        }
      }
    } else {
      processOutputText(event.text, event.command, event.usb, event.keyboardEpoch,
                        event.ditUs, event.phaseErrorDits);
      if (event.trace) {
        displayEdgeCount = event.edgeCount;
        for (int i = 0; i < event.edgeCount; i++) {
          displayEdges[i] = event.edges[i];
        }
        renderTrace(event.t);
      }
      // Older queued output and the shutdown event must not restore cleared history.
      bool beforeReset = (int32_t)(event.keyboardEpoch - displayResetEpoch) < 0;
      bool shutdown = !strcmp(event.text, "<SK>");
      if (beforeReset || (shutdown && event.keyboardEpoch == displayResetEpoch) ||
          (!keyboardOnline(usbEpoch) &&
           (event.keyboardEpoch != usbEpoch || shutdown))) {
        drawIdle();
        if (keyboardOnline(usbEpoch)) {
          leaveIdle();
        }
      }
    }
  }
  serviceKeyboard();
  serviceHelp();
  serviceDisplay();
}

void setup1() {
  while (!outputReady.load(std::memory_order_acquire)) {
    tight_loop_contents();
  }
  pinMode(KEY, INPUT_PULLUP);
  pinMode(KEY_RING, INPUT_PULLUP);
  pinMode(BUZZER, OUTPUT);
  setKeyDownOutput(false);
  if (KEY_DOWN_PIN >= 0) {
    pinMode(KEY_DOWN_PIN, OUTPUT);
  }
  if (DIT_TRAIN_PIN >= 0) {
    digitalWrite(DIT_TRAIN_PIN, LOW);
    pinMode(DIT_TRAIN_PIN, OUTPUT);
  }
  pixel.begin();
  pixel.setBrightness(40);
  pixelOff();
  lastEdgeUs = micros();
  offlineBlinkT = lastEdgeUs;
  updatePixel(lastEdgeUs, true);
}

void updateCtrlModifiers(bool straightKeyDown) {
  uint8_t modifier = 0;
  if (ctrlMode.load(std::memory_order_acquire) &&
      keyboardOnline(keyboardEpoch) &&
      keyboardState.load(std::memory_order_acquire) == keyboardEpoch) {
    if (paddleMode) {
      modifier = (ditStable == LOW ? 1 : 0) | (ringStable == LOW ? 2 : 0);
    } else if (straightKeyDown) {
      modifier = 1;
    }
  }
  if (modifier != ctrlModifiers.load(std::memory_order_relaxed)) {
    ctrlModifiers.store(modifier, std::memory_order_release);
  }
}

// Handle an accepted straight-key down edge or the start of a generated paddle
// mark. gapUs is the time since the preceding release (or startup). The caller
// updates lastKeyLevel and lastEdgeUs after this function returns.
void handleKeyPress(unsigned long nowUs, unsigned long gapUs) {
  if (practiceActive(practiceSession) && !paddleMode &&
      practiceDebugEnabled.load(std::memory_order_acquire)) {
    practiceMarkGapUs = gapUs;
  }
  // Signal the edge before feedback or scoring; a new mark interrupts playback.
  setKeyDownOutput(true);
  commandAckPhase = 0;
  commandAckPattern = nullptr;
  stopPracticePlayback();
  if (enteringTone && symbolLength == 0 && gapUs > 5 * ditUs) {
    finishToneCommand(false);
  } else {
    tone(BUZZER, toneHz);
  }
  updateCtrlModifiers(true);
  anchorDown = true;

  bool wordGap = gapUs > 5 * ditUs;
  if (wordGap) {
    consecutiveOfflineVs = 0;
    if (symbolLength == 0) {
      awaitingCommandSelector = false;
    }
  }
  if (!haveAnchor) {
    resetSpeedEvidence();
  }
  if (!haveAnchor || wordGap) {
    if (!haveAnchor || gapUs > PAUSE_DITS * ditUs) {
      edgeCount = 0;
    }
    haveAnchor = true;
    referenceActive = true;
    referenceWaveActive = false;
  } else if (!(paddleMode && automaticPaddleGap)) {
    // Operator-timed gaps are scored; automatic paddle gaps are not.
    scoreEdge(nowUs);
    return;
  }
  // Record a new anchor or an automatic paddle edge without scoring it.
  pushEdge(nowUs);
  updatePixel(nowUs, keyboardOnline(keyboardEpoch));
}

// Complete a mark using the pre-adaptation dit length. Paddle marks are
// generated and therefore recorded but not scored or used for speed fitting.
void handleKeyRelease(unsigned long nowUs, unsigned long markUs) {
  setKeyDownOutput(false);
  noTone(BUZZER);
  updateCtrlModifiers(false);
  anchorDown = false;
  bool dah = paddleMode ? paddleDah : markUs > 2 * ditUs;
  if (practiceActive(practiceSession) && !paddleMode) {
    if (practiceDebugEnabled.load(std::memory_order_acquire)) {
      if (symbolMarkCount < PRACTICE_MARK_CAPACITY) {
        symbolMarks[symbolMarkCount++] = {
            (uint32_t)markUs, (uint32_t)practiceMarkGapUs, ditUs
        };
      } else {
        symbolMarksTruncated = true;
      }
    }
    if (dah) {
      symbolDahSum += markUs;
      symbolDahCount++;
    } else {
      symbolDitSum += markUs;
      symbolDitCount++;
    }
  }
  if (paddleMode) {
    pushEdge(nowUs);
    updatePixel(nowUs, keyboardOnline(keyboardEpoch));
  } else {
    scoreEdge(nowUs);
  }
  if (symbolLength < 15) {
    morseSymbol[symbolLength++] = dah ? '-' : '.';
  }
  if (!paddleMode) {
    adaptSpeed(markUs);
  }
}

void syncCtrlModifiers() {
  updateCtrlModifiers(lastKeyLevel == LOW);
}

// While the key is up, finish a character before considering its word space.
// The else-if defers the space to the next poll if both thresholds have passed.
void processKeyUpTimeouts(unsigned long nowUs, unsigned long gapUs) {
  serviceCommandAck(nowUs);
  servicePracticePlayback(nowUs);
  if (symbolLength > 0 && gapUs > 2.5 * ditUs) {
    flushChar();
  } else if (pendingWordSpace && gapUs > 5 * ditUs) {
    if (practiceActive(practiceSession)) {
      finishPracticeAttempt(nowUs);
    } else {
      postOutput(" ", false, false, true);
    }
    pendingWordSpace = false;
  }
  if (awaitingCommandSelector && symbolLength == 0 && gapUs > 5 * ditUs) {
    awaitingCommandSelector = false;
  }
  if (enteringTone && symbolLength == 0 && gapUs > 5 * ditUs) {
    finishToneCommand(true);
  }
  if (gapUs > 5 * ditUs) {
    consecutiveOfflineVs = 0;
  }
  if (referenceActive && gapUs > PAUSE_DITS * ditUs) {
    referenceActive = false;
    updatePixel(nowUs, false);
    phaseError = Q_GOOD;
  }
}

void updatePaddleInput(unsigned long nowUs, bool level, bool& candidate,
                       bool& stable, unsigned long& changedUs, unsigned int memoryBit) {
  if (level != candidate) {
    candidate = level;
    changedUs = nowUs;
  }
  if (stable != candidate && nowUs - changedUs >= DEBOUNCE_US) {
    stable = candidate;
    if (stable == LOW) {
      paddleMemory |= memoryBit;
    }
  }
}

void updatePaddleInputs(unsigned long nowUs, bool tip, bool ring) {
  updatePaddleInput(nowUs, tip, ditCandidate, ditStable, ditChangedUs, 1);
  updatePaddleInput(nowUs, ring, ringCandidate, ringStable, ringChangedUs, 2);
}

// Generate one- or three-dit marks from debounced contacts and remembered
// presses. A squeeze alternates elements; a queued element makes the intervening
// gap automatic, whereas a later press leaves its spacing to the operator.
void servicePaddles(unsigned long nowUs) {
  unsigned long elapsedUs = nowUs - lastEdgeUs;
  unsigned int requested = paddleMemory | (ditStable == LOW ? 1 : 0) |
                           (ringStable == LOW ? 2 : 0);
  if (lastKeyLevel == LOW) {
    if (elapsedUs >= (unsigned long)((paddleDah ? 3 : 1) * ditUs)) {
      handleKeyRelease(nowUs, elapsedUs);
      lastKeyLevel = HIGH;
      lastEdgeUs = nowUs;
      paddleQueuedForGap = requested != 0;
    } else {
      updatePixel(nowUs, false);
    }
    return;
  }

  if (requested && elapsedUs < (unsigned long)ditUs) {
    paddleQueuedForGap = true;
  }
  if (requested && elapsedUs >= (unsigned long)ditUs) {
    paddleDah = requested == 3 ? !lastPaddleDah : requested == 2;
    lastPaddleDah = paddleDah;
    paddleMemory &= ~(paddleDah ? 2u : 1u);
    automaticPaddleGap = paddleQueuedForGap && elapsedUs < 2 * ditUs;
    paddleQueuedForGap = false;
    handleKeyPress(nowUs, elapsedUs);
    lastKeyLevel = LOW;
    lastEdgeUs = nowUs;
    return;
  }
  processKeyUpTimeouts(nowUs, elapsedUs);
  updatePixel(nowUs, false);
}

void applySpeedRequest() {
  int delta = speedDeltaWpm.exchange(0, std::memory_order_acq_rel);
  if (!delta) {
    return;
  }
  if (!paddleMode) {
    return;
  }
  float wpm = constrain(roundf(1200000.0f / ditUs) + delta, 3.0f, 48.0f);
  ditUs = constrain(1200000.0f / wpm, SPEED_MIN_DIT, SPEED_MAX_DIT);
}

void loop1() {
  applySpeedRequest();
  bool keyLevel = digitalRead(KEY);
  bool ringLevel = digitalRead(KEY_RING);
  unsigned long nowUs = micros();
  updatePaddleInputs(nowUs, keyLevel, ringLevel);
  if (!inputModeLocked && !paddleMode) {
    if (ringStable == HIGH && ringLevel == HIGH) {
      ringSeenOpen = true;
    } else if (ringSeenOpen && ringStable == LOW && lastKeyLevel == HIGH) {
      paddleMode = true;
      inputModeLocked = true;
      paddleMemory = (ditStable == LOW ? 1 : 0) | 2;
      resetSpeedEvidence();
    }
  }
  syncCtrlModifiers();
  if (paddleMode) {
    servicePaddles(nowUs);
    return;
  }
  unsigned long elapsedUs = nowUs - lastEdgeUs;
  if (keyLevel != lastKeyLevel && elapsedUs > DEBOUNCE_US) {
    if (keyLevel == LOW) {
      handleKeyPress(nowUs, elapsedUs);
    } else {
      handleKeyRelease(nowUs, elapsedUs);
    }
    lastKeyLevel = keyLevel;
    lastEdgeUs = nowUs;
    return;
  }

  if (lastKeyLevel == HIGH) {
    processKeyUpTimeouts(nowUs, elapsedUs);
  }
  updatePixel(nowUs, false);
}
