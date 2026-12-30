#include <atomic>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

thread_local int testCore = 0;
unsigned long testTime = 100000;
unsigned long testMicrosStep = 0;
bool testKey = true, testRing = false, mounted = true, hidReady = true, sounding = false;
int soundingHz = 0;
int displayTransfers = 0;
int displayHorizontalLines = 0;
int displayClears = 0;
std::vector<std::pair<int, int>> displayVerticalLines;
std::vector<std::pair<int, std::string>> displayText;
struct DisplayTextDraw {
  int x, y, font, color;
  std::string text;
};
std::vector<DisplayTextDraw> displayTextDraws;
struct DisplayBoxDraw {
  int x, y, width, height, color;
};
std::vector<DisplayBoxDraw> displayBoxDraws;
int pixelRgb = 0;
std::string serialText;
std::deque<char> serialInput;
std::vector<int> reports;
std::vector<int> heldKeys;
bool keyOutput = false;
bool referenceOutput = false;
int referenceWrites = 0;
std::vector<std::pair<unsigned long, bool>> referenceTransitions;
std::vector<char> timingOutput;

#define HIGH true
#define LOW false
#define INPUT_PULLUP 2
#define OUTPUT 1
#define U8G2_R0 0
#define NEO_RGB 0
#define NEO_KHZ800 0
#define u8g2_font_6x10_tf 0
#define u8g2_font_7x13_tf 1
#define u8g2_font_10x20_tf 2
#define KEY_UP_ARROW 0xDA
#define KEY_DOWN_ARROW 0xD9
#define KEY_LEFT_ARROW 0xD8
#define KEY_RIGHT_ARROW 0xD7
#define KEY_HOME 0xD2
#define KEY_END 0xD5
#define KEY_DELETE 0xD4
#define KEY_TAB 0xB3
#define KEY_RETURN 0xB0
#define KEY_BACKSPACE 0xB2
#define KEY_LEFT_CTRL 0x80
#define KEY_RIGHT_CTRL 0x84

template<class T> T constrain(T value, T low, T high) {
  return value < low ? low : value > high ? high : value;
}
unsigned long micros() {
  unsigned long now = testTime;
  testTime += testMicrosStep;
  return now;
}
unsigned long millis() { return testTime / 1000; }
bool oledPowerSave = false;
bool digitalRead(int pin) { assert(testCore == 1); return pin == 13 ? testRing : testKey; }
void pinMode(int, int) { assert(testCore == 1); }
void digitalWrite(int pin, int value) {
  assert(testCore == 1);
  if (pin == 11) {
    referenceOutput = value;
    referenceWrites++;
    referenceTransitions.emplace_back(testTime, value);
    return;
  }
  assert(pin == 12);
  keyOutput = value;
  timingOutput.push_back(value ? 'K' : 'k');
}
void tone(int, int frequency) {
  assert(testCore == 1);
  sounding = true;
  soundingHz = frequency;
  timingOutput.push_back('T');
}
void noTone(int) {
  assert(testCore == 1);
  sounding = false;
  timingOutput.push_back('t');
}
void tight_loop_contents() { std::this_thread::yield(); }

struct {
  void begin(int) { assert(testCore == 0); }
  void print(const char* text) { assert(testCore == 0); serialText += text; }
  void println(const char* text) { print(text); serialText += '\n'; }
  void println(unsigned int value) { print(std::to_string(value).c_str()); serialText += '\n'; }
  void println() { assert(testCore == 0); serialText += '\n'; }
  int available() { return static_cast<int>(serialInput.size()); }
  int read() {
    char value = serialInput.front();
    serialInput.pop_front();
    return value;
  }
  void printf(const char* format, unsigned int value) {
    char text[8];
    snprintf(text, sizeof text, format, value);
    print(text);
  }
} Serial;
struct {
  void setSDA(int) { assert(testCore == 0); }
  void setSCL(int) { assert(testCore == 0); }
} Wire;
struct U8G2_SH1106_128X64_NONAME_F_HW_I2C {
  uint8_t buffer[1024] = {};
  int color = 1, font = u8g2_font_6x10_tf;
  explicit U8G2_SH1106_128X64_NONAME_F_HW_I2C(int) {}
  void begin() { assert(testCore == 0); }
  void setBusClock(int) { assert(testCore == 0); }
  void setFont(int value) { assert(testCore == 0); font = value; }
  void setFontPosTop() { assert(testCore == 0); }
  void clearBuffer() { assert(testCore == 0); memset(buffer, 0, sizeof buffer); displayClears++; }
  void sendBuffer() { assert(testCore == 0); displayTransfers++; }
  void setDrawColor(int value) { assert(testCore == 0); color = value; }
  void pixel(int x, int y) {
    assert(testCore == 0 && x >= 0 && x < 128 && y >= 0 && y < 64);
    uint8_t mask = 1 << (y % 8);
    if (color) {
      buffer[(y / 8) * 128 + x] |= mask;
    } else {
      buffer[(y / 8) * 128 + x] &= ~mask;
    }
  }
  void drawBox(int x, int y, int w, int h) {
    displayBoxDraws.push_back({x, y, w, h, color});
    for (int dx = 0; dx < w; dx++) {
      for (int dy = 0; dy < h; dy++) {
        pixel(x + dx, y + dy);
      }
    }
  }
  void drawStr(int x, int y, const char* text) {
    assert(testCore == 0);
    displayText.emplace_back(y, text);
    displayTextDraws.push_back({x, y, font, color, text});
  }
  void drawHLine(int x, int y, int w) {
    displayHorizontalLines++;
    for (int dx = 0; dx < w; dx++) {
      pixel(x + dx, y);
    }
  }
  void drawVLine(int x, int y, int h) {
    assert(testCore == 0);
    displayVerticalLines.emplace_back(x, y);
    for (int dy = 0; dy < h; dy++) {
      pixel(x, y + dy);
    }
  }
  void setPowerSave(int on) { assert(testCore == 0); oledPowerSave = on; }
  void updateDisplayArea(int, int, int, int) { assert(testCore == 0); displayTransfers++; }
  uint8_t* getBufferPtr() { assert(testCore == 0); return buffer; }
};
struct Adafruit_NeoPixel {
  Adafruit_NeoPixel(int, int, int) {}
  void begin() { assert(testCore == 1); }
  void setBrightness(int) { assert(testCore == 1); }
  void clear() { assert(testCore == 1); pixelRgb = 0; }
  void show() { assert(testCore == 1); timingOutput.push_back('P'); }
  int Color(int red, int green, int blue) {
    assert(testCore == 1);
    return (red << 16) | (green << 8) | blue;
  }
  void setPixelColor(int, int color) { assert(testCore == 1); pixelRgb = color; }
};
bool tud_mounted() { assert(testCore == 0); return mounted; }
bool tud_hid_ready() { assert(testCore == 0); return hidReady; }
const uint8_t KeyboardLayout_sv_SE[] = {0};
const uint8_t KeyboardLayout_en_US[] = {0};
const uint8_t* initializedLayout = nullptr;
struct {
  void begin(const uint8_t* layout = KeyboardLayout_en_US) {
    assert(testCore == 0);
    initializedLayout = layout;
  }
  int press(uint8_t key) {
    assert(testCore == 0 && mounted && hidReady);
    reports.push_back(key);
    if (std::find(heldKeys.begin(), heldKeys.end(), key) == heldKeys.end()) {
      heldKeys.push_back(key);
    }
    hidReady = false;
    return 1;
  }
  void release(uint8_t key) {
    assert(testCore == 0 && mounted && hidReady);
    reports.push_back(-key);
    auto it = std::find(heldKeys.begin(), heldKeys.end(), key);
    if (it != heldKeys.end()) {
      heldKeys.erase(it);
    }
    hidReady = false;
  }
  void releaseAll() {
    assert(testCore == 0 && (!mounted || hidReady));
    reports.push_back(0);
    heldKeys.clear();
    hidReady = false;
  }
} Keyboard;

struct queue_t {
  std::mutex mutex;
  size_t elementSize = 0, capacity = 0;
  std::deque<std::vector<uint8_t>> items;
};
void queue_init(queue_t* queue, size_t size, size_t count) {
  queue->elementSize = size;
  queue->capacity = count;
  queue->items.clear();
}
bool queue_try_add(queue_t* queue, const void* element) {
  std::lock_guard<std::mutex> lock(queue->mutex);
  if (queue->items.size() == queue->capacity) {
    return false;
  }
  const auto* bytes = static_cast<const uint8_t*>(element);
  queue->items.emplace_back(bytes, bytes + queue->elementSize);
  return true;
}
bool queue_try_remove(queue_t* queue, void* element) {
  std::lock_guard<std::mutex> lock(queue->mutex);
  if (queue->items.empty()) {
    return false;
  }
  memcpy(element, queue->items.front().data(), queue->elementSize);
  queue->items.pop_front();
  return true;
}

#include "firmware-under-test.inc"

void resetFixture() {
  testCore = 0;
  testTime = 100000;
  testMicrosStep = 0;
  testKey = HIGH;
  testRing = LOW;
  mounted = hidReady = true;
  serialText.clear();
  serialInput.clear();
  reports.clear();
  displayVerticalLines.clear();
  heldKeys.clear();
  queue_init(&outputQueue, sizeof(OutputEvent), OUTPUT_N);
  outputDropped.store(0);
  keyboardState.store(0);
  practiceDebugEnabled.store(false);
  practiceState.store(0);
  practiceSession = displayPracticeState = 0;
  speedTraceHead = speedTraceCount = 0;
  speedTraceOmitted = 0;
  practiceRandom = 0;
  resetPracticeAttempt();
  symbolDitSum = symbolDahSum = 0;
  symbolDitCount = symbolDahCount = 0;
  symbolMarkCount = 0;
  symbolMarksTruncated = false;
  usbEpoch = 0;
  displayResetEpoch = 0;
  reportedOutputDropped = 0;
  usbKeyHead = usbKeyCount = 0;
  usbKeyDown = false;
  usbKeyPressed = 0;
  usbModifierState = 0;
  ctrlMode.store(false);
  ctrlModifiers.store(0);
  gamingMode = false;
  helpPosition = helpText.size();
  helpEpoch = 0;
  displayEdgeCount = 0;
  idleScreen = false;
  displayDitUs = 80000;
  displayPhaseErrorDits = Q_GOOD;
  memset(lines, 0, sizeof lines);
  curLine = col = 0;
  dirty = 0;
  testCore = 1;
  lastKeyLevel = HIGH;
  lastEdgeUs = testTime;
  ditUs = 80000;
  paddleMode = inputModeLocked = ringSeenOpen = false;
  ringCandidate = ringStable = ditCandidate = ditStable = HIGH;
  ringChangedUs = ditChangedUs = 0;
  paddleMemory = 0;
  paddleDah = automaticPaddleGap = false;
  paddleQueuedForGap = false;
  lastPaddleDah = true;
  symbolLength = 0;
  pendingWordSpace = awaitingCommandSelector = false;
  enteringTone = toneHasDigits = toneInvalid = false;
  toneUnits = 0;
  toneHz = DEFAULT_TONE_HZ;
  commandAckPhase = 0;
  commandAckPattern = nullptr;
  commandAckElement = 0;
  practicePlaybackPhase = 0;
  practicePlaybackPattern = nullptr;
  sounding = false;
  keyOutput = false;
  referenceOutput = false;
  referenceWrites = 0;
  referenceTransitions.clear();
  referenceWaveActive = referenceWaveHigh = referenceOutputHigh = false;
  referencePeriodUs = 80000;
  timingOutput.clear();
  consecutiveOfflineVs = 0;
  keyboardEpoch = 0;
  offlineBlinkT = testTime;
  offlineBlueOn = true;
  pixelOn = false;
  pixelBlue = pixelPractice = false;
  pixelRgb = 0;
  haveAnchor = referenceActive = false;
  phaseError = Q_GOOD;
  edgeCount = edgeHead = 0;
  resetSpeedEvidence();
}

void feedSpeed(float target, int count, bool jitter = false) {
  for (int i = 0; i < count; i++) {
    float previous = ditUs;
    float factor = jitter ? 1.0f + (i % 5 - 2) * 0.025f : 1.0f;
    adaptSpeed((unsigned long)(target * (i % 2 ? 3 : 1) * factor));
    assert(fabsf(ditUs - previous) <= previous * 0.03001f);
    assert(ditUs >= 25000 && ditUs <= 400000);
  }
}

void decode(const char* pattern) {
  testCore = 1;
  strcpy(morseSymbol, pattern);
  symbolLength = (int)strlen(pattern);
  flushChar();
}

void drainOutput() {
  testCore = 0;
  while (!outputQueue.items.empty() || usbKeyCount || usbKeyDown || helpPosition < helpText.size()) {
    hidReady = true;
    loop();
  }
}

void sendSerialCommand(char command) {
  testCore = 0;
  serialInput.push_back(command);
  serialInput.push_back('\r');
  serialInput.push_back('\n');
  loop();
}

void resetOnlineFixture() {
  resetFixture();
  decode("...-");
  decode("...-");
  decode("...-");
  drainOutput();
  assert((keyboardEpoch & 1) && reports.empty());
  serialText.clear();
  memset(lines, 0, sizeof lines);
  curLine = col = 0;
  testCore = 1;
}

void keyCharacter(const char* pattern, unsigned long unit) {
  testCore = 1;
  for (const char* p = pattern; *p; p++) {
    testTime += unit;
    testKey = LOW;
    loop1();
    assert(sounding);
    testTime += unit * (*p == '-' ? 3 : 1);
    testKey = HIGH;
    loop1();
    assert(!sounding);
  }
  testTime += 3 * unit;
  loop1();
}

void testMetronomeDisplay() {
  resetFixture();
  testCore = 0;
  displayText.clear();
  showText("A\nB");
  assert(curLine == 1 && std::string(lines[1]) == "B");
  assert(dirty == 0x1e);
  for (int i = 0; i < ROWS; i++) {
    assert(displayText[i].first == STATUS_H + i * ROW_H);
  }
  dirty = 0;
  showText("\nC");
  assert(std::string(lines[0]) == "B" && std::string(lines[1]) == "C");
  assert(dirty == 0x1e);
  showText("123456789012345678");
  assert(std::string(lines[0]) == "C12345678901234567" && std::string(lines[1]) == "8");
  showText("\b");
  assert(lines[1][0] == 0);
  dirty = 0;
  drawStatus();
  assert(dirty == 0x03 && u8g2.font == u8g2_font_7x13_tf);
  assert(displayText.back().second.size() * CHAR_W <= 128);
  drawIdle();
  assert(u8g2.font == u8g2_font_7x13_tf && displayText.back().first == 50);

  auto lit = [](int x, int y) {
    return (u8g2.buffer[(y / 8) * 128 + x] & (1 << (y % 8))) != 0;
  };
  displayDitUs = 60000;
  displayEdgeCount = 1;
  for (bool down : {false, true}) {
    for (bool high : {false, true}) {
      displayEdges[0] = {1000000, 1060000, 60000, down, high, 60000};
      dirty = 0;
      renderTrace(1031000);
      assert(dirty == 0xe0);
      assert(lit(127, KEY_Y) == down);
      assert(lit(127, REF_Y) == !high);
      assert(lit(127, REF_Y + REF_H - 1) == high);
      assert(!lit(127, REF_Y + REF_H / 2));
    }
  }
  displayEdges[0] = {1000000, 1060000, 60000, true, true, 60000};
  renderTrace(1011000);
  for (int y = REF_Y; y < REF_Y + REF_H; y++) {
    assert(lit(127, y));
    assert(!lit(126, y));
  }
  renderTrace(1000000 + (unsigned long)(PAUSE_DITS * 60000) + 11000);
  assert(lit(127, KEY_Y));
  for (int y = REF_Y; y < REF_Y + REF_H; y++) {
    assert(!lit(127, y));
  }
  renderTrace(2280000); // First sample is the initial key-down cue, drawn low.
  for (int x : {1, 5, 13, 17}) {
    assert(!lit(x, REF_Y) && !lit(x, REF_Y + REF_H / 2));
    assert(lit(x, REF_Y + REF_H - 1));
  }
  for (int x : {7, 11}) {
    assert(lit(x, REF_Y) && !lit(x, REF_Y + REF_H / 2));
    assert(!lit(x, REF_Y + REF_H - 1));
  }
  for (int x : {6, 12, 18}) {
    for (int y = REF_Y; y < REF_Y + REF_H; y++) {
      assert(lit(x, y));
    }
  }
  displayEdgeCount = 0;
  renderTrace(2280000);
  for (int x = 0; x < 128; x++) {
    for (int y = REF_Y; y < REF_Y + REF_H; y++) {
      assert(!lit(x, y));
    }
  }
}

void testSpeed() {
  for (unsigned long dot : {40000UL, 72000UL}) {
    resetFixture();
    for (int i = 0; i < 160; i++) {
      adaptSpeed(i % 4 == 3 ? (dot == 72000 ? 258000 : 3 * dot) : dot);
    }
    float expected = dot == 72000 ? (3 * 72000 + 258000.0f / 3) / 4 : dot;
    assert(fabsf(ditUs - expected) < 100);
  }

  resetFixture();
  feedSpeed(120000, 23);
  assert(ditUs == 80000); // three confirmations must use fresh windows
  feedSpeed(120000, 1);
  assert(ditUs > 80000);
  feedSpeed(120000, 120);
  assert(fabsf(ditUs - 120000) < 100);

  resetFixture();
  feedSpeed(92000, 8);
  assert(speedConfirm == 1);
  for (int i = 0; i < 12; i++) {
    adaptSpeed(92000);
  }
  assert(speedConfirm > 0 && ditUs == 80000);
  for (int i = 0; i < 8; i++) {
    adaptSpeed(120000);
  }
  assert(speedConfirm == 0 && ditUs == 80000);

  for (float target : {60000.0f, 200000.0f, 25000.0f, 400000.0f}) {
    resetFixture();
    phaseError = 1; // a genuine speed change must not be gated by poor quality
    feedSpeed(target, 160);
    assert(fabsf(ditUs - target) / target < 0.01f);
  }
  resetFixture();
  feedSpeed(60000, 160, true);
  assert(fabsf(ditUs - 60000) / 60000 < 0.025f);

  resetFixture();
  feedSpeed(120000, 30);
  float beforeOutlier = ditUs;
  adaptSpeed(1000000);
  assert(ditUs == beforeOutlier);

  resetFixture();
  feedSpeed(80000, 32);
  adaptSpeed(1000000);
  assert(ditUs == 80000);
  for (int i = 0; i < 100; i++) {
    adaptSpeed(5000);
  }
  assert(ditUs == 80000);
  for (int i = 0; i < 100; i++) {
    adaptSpeed(1000000);
  }
  assert(ditUs == 80000); // ambiguous single-length marks cannot set a new speed

  for (uint32_t seed = 1; seed <= 6; seed++) {
    resetFixture();
    uint32_t random = seed;
    for (int i = 0; i < 5000; i++) {
      random = random * 1664525u + 1013904223u;
      adaptSpeed(4000 + random % 1200000);
    }
    assert(fabsf(ditUs - 80000) / 80000 < 0.05f);
  }

  resetFixture();
  feedSpeed(60000, 9);
  testTime += 5000000;
  testKey = LOW;
  haveAnchor = true;
  loop1();
  assert(speedCount == SPEED_WINDOW && speedConfirm == 1 && ditUs == 80000);
  testTime += 60000;
  testKey = HIGH;
  loop1();
  feedSpeed(60000, 13);
  assert(ditUs == 80000);
  testTime += 5000000;
  testKey = LOW;
  loop1();
  testTime += 60000;
  testKey = HIGH;
  loop1();
  assert(ditUs < 80000);

  resetFixture();
  feedSpeed(60000, 100);
  float beforePause = ditUs;
  testTime += 5000000;
  testKey = LOW;
  haveAnchor = true;
  loop1();
  testTime += 90000;
  testKey = HIGH;
  loop1();
  assert(ditUs == beforePause);
  feedSpeed(90000, 100);
  assert(fabsf(ditUs - 90000) / 90000 < 0.01f);

  resetFixture();
  for (int i = 0; i < 80; i++) {
    keyCharacter(".-", 400000);
  }
  assert(fabsf(ditUs - 400000) / 400000 < 0.025f);
}

void testParisSpeedAcquisition() {
  resetFixture();
  const unsigned long unit = 92308; // 13 WPM, rounded to microseconds
  const char* letters[] = {".--.", ".-", ".-.", "..", "..."};
  testTime += unit;
  for (int word = 0; word < 3; word++) {
    for (const char* pattern : letters) {
      for (const char* element = pattern; *element; element++) {
        testCore = 1;
        testKey = LOW;
        loop1();
        testTime += (*element == '-' ? 3 : 1) * unit;
        testKey = HIGH;
        loop1();
        if (element[1]) {
          testTime += unit;
        }
      }
      testTime += 3 * unit;
      loop1();
      drainOutput();
    }
    if (word < 2) {
      testCore = 1;
      testTime += 3 * unit;
      loop1();
      testTime += unit;
    }
  }
  assert(serialText == "PARIS PARIS PARIS");
  assert(!paddleMode);
  testCore = 0;
  displayText.clear();
  drawStatus();
  assert(displayText.back().first == 0);
  assert(displayText.back().second.find("OFF 13WPM") == 0);
}

void testDisplayBlanking() {
  resetOnlineFixture();
  testCore = 0;
  markPages(0, 7);
  loop();
  assert(!oledPowerSave && !displayBlanked);
  testTime += (DISPLAY_BLANK_MS - 1) * 1000;
  loop();
  assert(!oledPowerSave);
  testTime += 2000;
  loop();
  assert(oledPowerSave && displayBlanked);
  loop();
  assert(oledPowerSave);
  markPages(0, 0);
  assert(!oledPowerSave && !displayBlanked);
}

void testCoreIsolationAndSnapshots() {
  resetOnlineFixture();
  int transfers = displayTransfers;
  for (int i = 0; i < 20; i++) {
    keyCharacter(".-", 80000);
  }
  assert(displayTransfers == transfers && serialText.empty() && reports.empty());
  assert(outputDropped.load() == 12 && outputQueue.items.size() == OUTPUT_N);
  assert(ditUs == 80000 && symbolLength == 0);
  unsigned long latestKeyTime = lastEdgeUs;
  drainOutput();
  assert(serialText.find("dropped events: 12") != std::string::npos);
  int presses = 0;
  for (int key : reports) {
    if (key) {
      assert(key == 'a');
      presses++;
    }
  }
  assert(presses == OUTPUT_N);
  assert(displayEdgeCount == EDGE_N && displayEdges[EDGE_N - 1].t < latestKeyTime);
  for (int i = 1; i < displayEdgeCount; i++) {
    assert(displayEdges[i - 1].t < displayEdges[i].t);
  }

  resetOnlineFixture();
  edges[0] = {123456, 203456, 80000, true, true, 80000};
  edgeCount = 1;
  edgeHead = 1;
  postOutput("A", false, true, true);
  edges[0].t = 999999;
  ditUs = 120000;
  phaseError = 1;
  testTime += 2000000;
  drainOutput();
  assert(displayEdges[0].t == 123456 && displayDitUs == 80000 && displayPhaseErrorDits == Q_GOOD);
}

void testUsbRouting() {
  for (const auto& entry : MORSE) {
    if (entry.text[0] >= 'A' && entry.text[0] <= 'Z' && entry.text[1] == '\0') {
      resetOnlineFixture();
      decode(entry.pattern);
      drainOutput();
      assert(serialText == entry.text);
      assert((reports == std::vector<int>{entry.text[0] - 'A' + 'a', 0}));
    }
  }

  resetOnlineFixture();
  decode(".----");
  decode("..--..");
  drainOutput();
  assert(serialText == "1?");
  assert((reports == std::vector<int>{'1', 0, '?', 0}));

  const char* patterns[] = {"..-", "-..", ".-..", ".-.", "....", ".", "-..-", "-", "-."};
  const int keys[] = {KEY_UP_ARROW, KEY_DOWN_ARROW, KEY_LEFT_ARROW, KEY_RIGHT_ARROW,
                     KEY_HOME, KEY_END, KEY_DELETE, KEY_TAB, KEY_RETURN};
  for (int i = 0; i < 9; i++) {
    resetOnlineFixture();
    decode("-.-.-");
    decode(patterns[i]);
    assert(reports.empty());
    drainOutput();
    assert((reports == std::vector<int>{keys[i], 0}));
    assert(sounding && commandAckPhase == 1);
    assert(!pendingWordSpace && !awaitingCommandSelector);
  }
  resetOnlineFixture();
  decode("-.-.-");
  decode(".-");
  drainOutput();
  assert(reports.empty() && serialText == "<?>");
  assert(sounding && commandAckPattern && std::string(commandAckPattern) == "..--.." &&
         commandAckDitUs == 53333);
  testCore = 1;
  timingOutput.clear();
  while (commandAckPhase) {
    unsigned long duration = commandAckDitUs;
    if (commandAckPhase == 1 && commandAckPattern[commandAckElement] == '-') {
      duration *= 3;
    }
    testTime += duration;
    serviceCommandAck(testTime);
  }
  assert((timingOutput == std::vector<char>{
    't', 'T', 't', 'T', 't', 'T', 't', 'T', 't', 'T', 't'
  }));

  resetOnlineFixture();
  decode(".-");
  postOutput(" ", false, false, true);
  decode("-...-");
  decode("........");
  decode(".-.-.");
  drainOutput();
  assert((reports == std::vector<int>{'a',0,' ',0,KEY_RETURN,0,KEY_BACKSPACE,0,
                                     '<',0,'A',0,'R',0,'>',0}));

  resetOnlineFixture();
  decode("-.--.");
  drainOutput();
  assert(serialText == "<KN>");
  assert((reports == std::vector<int>{'<',0,'K',0,'N',0,'>',0}));

  const char* controlPatterns[] = {"-...-", "........"};
  const int controlKeys[] = {KEY_RETURN, KEY_BACKSPACE};
  for (int i = 0; i < 2; i++) {
    resetOnlineFixture();
    decode(controlPatterns[i]);
    assert(!pendingWordSpace);
    testTime += (unsigned long)(6 * ditUs);
    loop1();
    drainOutput();
    assert((reports == std::vector<int>{controlKeys[i], 0}));
  }

  resetOnlineFixture();
  decode(".-");
  assert(pendingWordSpace);
  testTime += (unsigned long)(6 * ditUs);
  loop1();
  drainOutput();
  assert((reports == std::vector<int>{'a', 0, ' ', 0}));

  resetOnlineFixture();
  decode(".-");
  testCore = 0;
  hidReady = false;
  loop();
  assert(reports.empty() && usbKeyCount == 1);
  hidReady = true;
  loop();
  assert(usbKeyDown);
  mounted = false;
  loop();
  assert(!usbKeyDown && usbKeyCount == 0);
  mounted = hidReady = true;
  loop();
  assert((reports == std::vector<int>{'a',0}));
}

void testGamingMode() {
  resetOnlineFixture();
  decode(".-");
  testTime += (unsigned long)(6 * ditUs);
  loop1();
  decode("-.-.-");
  decode("--.");
  decode("-...");
  testTime += (unsigned long)(6 * ditUs);
  loop1();
  drainOutput();
  assert(gamingMode && std::string(commandAckPattern) == ".-.");
  assert(serialText == "A <GAME MODE>B");
  assert((reports == std::vector<int>{'a', 0, ' ', 0, 'b', 0}));

  decode("-...-");
  decode("-.-.-");
  decode("..-");
  drainOutput();
  assert((reports == std::vector<int>{'a', 0, ' ', 0, 'b', 0, KEY_RETURN, 0,
                                      KEY_UP_ARROW, 0}));

  decode("-.-.-");
  decode("--.");
  decode("-.-.");
  testTime += (unsigned long)(6 * ditUs);
  loop1();
  drainOutput();
  assert(!gamingMode && serialText.find("<GAME OFF>C ") != std::string::npos);
  assert((reports == std::vector<int>{'a', 0, ' ', 0, 'b', 0, KEY_RETURN, 0,
                                      KEY_UP_ARROW, 0, 'c', 0, ' ', 0}));

  resetFixture();
  decode("-.-.-");
  decode("--.");
  drainOutput();
  assert(gamingMode && reports.empty());
  decode("-.-.-");
  decode(".--.");
  drainOutput();
  strcpy(practiceTarget, "A");
  decode(".-");
  testTime += (unsigned long)(6 * ditUs);
  loop1();
  drainOutput();
  assert(practiceFinished && std::string(practiceAttempt) == "A");
  decode("...-.-");
  decode("...-");
  decode("...-");
  decode("...-");
  drainOutput();
  assert(gamingMode && (keyboardEpoch & 1));
  decode(".");
  testTime += (unsigned long)(6 * ditUs);
  loop1();
  drainOutput();
  assert((reports == std::vector<int>{'e', 0}));
}

void testHelpCommand() {
  resetOnlineFixture();
  decode("-.-.-");
  decode("..--..");
  drainOutput();
  assert(serialText == "<HELP>" + helpText);
  assert(helpText.find(std::string("DitBoard ") + FIRMWARE_VERSION +
                       "\nAuthor: Mike / SM5SYO\n") != std::string::npos);
  assert(helpText.find("Waveshare RP2040-Zero (RP2040)") != std::string::npos);
  size_t legendPosition = helpText.find("Morse (character: code):\n");
  for (const auto& entry : MORSE) {
    std::string label = entry.text;
    if (label == "\n") {
      label = "Newline (BT)";
    } else if (label == "\b") {
      label = "Backspace (error)";
    }
    auto next = helpText.find("\n" + label + ": " + entry.pattern + "\n", legendPosition);
    assert(next != std::string::npos);
    legendPosition = next + 1;
  }
  assert(helpText.find("\nA: .-\nB: -...\n") != std::string::npos);
  assert(helpText.find("\nZ: --..\n0: -----\n1: .----\n") != std::string::npos);
  assert(helpText.find("\n<AR>: .-.-.\n<SK>: ...-.-\n") != std::string::npos);
  const char* commands[] = {"U ..- Up", "D -.. Down", "L .-.. Left", "R .-. Right",
                            "H .... Home", "E . End", "X -..- Delete", "T - Tab",
                            "N -. Enter", "C -.-. Toggle CTRL mode",
                            "Q --.- Paddle +5 WPM", "S ... Paddle -5 WPM",
                            "F ..-. Sidetone: F resets to 600 Hz; F2-F30 sets 200-3000 Hz",
                            "G --. Toggle gaming mode", "? ..--.. Help"};
  for (const char* command : commands) {
    assert(helpText.find(std::string(command) + "\n") != std::string::npos);
  }
  assert(helpText.find("VVV (...- ...- ...-) Online; <SK> (...-.-) Offline") != std::string::npos);
  assert(reports.size() == helpText.size() * 2);
  for (size_t i = 0; i < helpText.size(); i++) {
    assert(reports[i * 2] == (helpText[i] == '\n' ? KEY_RETURN : (uint8_t)helpText[i]));
    assert(reports[i * 2 + 1] == 0);
  }

  resetOnlineFixture();
  decode("-.-.-");
  decode("......");
  drainOutput();
  assert(serialText == "<?>" && reports.empty());

  resetFixture();
  decode("-.-.-");
  decode("..--..");
  drainOutput();
  assert(serialText == "<HELP>" + helpText && reports.empty());
  assert(sounding && commandAckPhase == 1);

  resetOnlineFixture();
  decode("-.-.-");
  decode("..--..");
  testCore = 0;
  hidReady = false;
  for (int i = 0; i < 100; i++) {
    loop();
  }
  assert(usbKeyCount == USB_KEY_N - (int)sizeof(OutputEvent::text) && helpPosition < helpText.size());
  assert(serialText.find("queue full") == std::string::npos);
  mounted = false;
  loop();
  assert(helpPosition == helpText.size() && usbKeyCount == 0);
  mounted = hidReady = true;
  drainOutput();
  assert((reports == std::vector<int>{0}));

  resetOnlineFixture();
  decode("-.-.-");
  decode("..--..");
  testCore = 0;
  hidReady = false;
  for (int i = 0; i < 100; i++) {
    loop();
  }
  decode(".-.-.");
  testCore = 0;
  loop();
  assert(helpPosition == helpText.size());
  assert(serialText.find("queue full") == std::string::npos);
  drainOutput();
  assert((std::vector<int>(reports.end() - 8, reports.end()) ==
          std::vector<int>{'<', 0, 'A', 0, 'R', 0, '>', 0}));

  resetOnlineFixture();
  decode("-.-.-");
  decode("..--..");
  testCore = 0;
  loop();
  loop();
  decode("-.-.-");
  testCore = 0;
  loop();
  assert(helpPosition == helpText.size() && awaitingCommandSelector);
  drainOutput();

  resetOnlineFixture();
  decode("-.-.-");
  decode("..--..");
  testCore = 0;
  loop();
  loop();
  assert(helpPosition < helpText.size());
  decode("...-.-");
  drainOutput();
  assert(helpPosition == helpText.size() && !(keyboardEpoch & 1));

  resetOnlineFixture();
  decode("-.-.-");
  decode("..--..");
  testCore = 0;
  loop();
  loop();
  decode(".-");
  drainOutput();
  assert(helpPosition == helpText.size());
  assert(reports[reports.size() - 2] == 'a');
}

void testCommandFeedback() {
  resetOnlineFixture();
  const unsigned long unit = (unsigned long)ditUs;
  keyCharacter("-.-.-", unit);
  assert(awaitingCommandSelector && pixelRgb == 255 && !sounding);
  testTime += unit;
  loop1();
  assert(awaitingCommandSelector && pixelRgb == 255);
  keyCharacter(".", unit); // E: End
  assert(!awaitingCommandSelector && pixelRgb != 255 && sounding);
  const unsigned long ackUnit = 53333;
  assert(commandAckDitUs == ackUnit && std::string(commandAckPattern) == ".-.");
  timingOutput.clear();
  testTime += ackUnit - 1;
  serviceCommandAck(testTime);
  assert(sounding);
  testTime++;
  serviceCommandAck(testTime);
  assert(!sounding);
  testTime += ackUnit;
  serviceCommandAck(testTime);
  assert(sounding);
  testTime += 3 * ackUnit;
  serviceCommandAck(testTime);
  assert(!sounding);
  testTime += ackUnit;
  serviceCommandAck(testTime);
  assert(sounding);
  testTime += ackUnit;
  serviceCommandAck(testTime);
  assert(!sounding && commandAckPhase == 0);
  assert((timingOutput == std::vector<char>{'t', 'T', 't', 'T', 't'}));

  resetOnlineFixture();
  keyCharacter("-.-.-", unit);
  testTime = lastEdgeUs + (unsigned long)(5 * ditUs) + 1;
  loop1();
  assert(!awaitingCommandSelector && pixelRgb != 255 && !sounding);

  resetFixture();
  const unsigned long offlineUnit = 40000;
  ditUs = offlineUnit;
  testTime += OFFLINE_BLINK_US;
  loop1();
  assert(pixelRgb == 0);
  keyCharacter("-.-.-", offlineUnit);
  assert(awaitingCommandSelector && pixelRgb == 255 && !sounding);
  testTime = lastEdgeUs + (unsigned long)(5 * ditUs) + 1;
  loop1();
  assert(!awaitingCommandSelector && pixelRgb == 0 && !sounding);

  resetOnlineFixture();
  keyCharacter("-.-.-", unit);
  keyCharacter(".", unit);
  testTime += DEBOUNCE_US + 1;
  testKey = LOW;
  loop1();
  assert(sounding && commandAckPhase == 0);
  testTime += 2 * unit;
  loop1();
  assert(sounding);
  testKey = HIGH;
  loop1();
  assert(!sounding);

  resetOnlineFixture();
  testTime = lastEdgeUs = ~0UL - unit / 2;
  decode("-.-.-");
  decode(".");
  assert(sounding);
  testTime += unit;
  loop1();
  assert(!sounding && commandAckPhase == 2);
}

void testCommandTimeout() {
  for (float unit : {25000.0f, 80000.0f, 400000.0f}) {
    resetOnlineFixture();
    ditUs = unit;
    decode("-.-.-");
    testTime = lastEdgeUs + (unsigned long)(5 * ditUs);
    loop1();
    assert(awaitingCommandSelector && !pendingWordSpace);
    testTime++;
    loop1();
    assert(!awaitingCommandSelector && !pendingWordSpace);
    decode(".");
    drainOutput();
    assert(serialText == "E" && (reports == std::vector<int>{'e', 0}));
  }

  resetOnlineFixture();
  decode("-.-.-");
  testTime += (unsigned long)(6 * ditUs);
  testKey = LOW;
  loop1(); // expiry must also work if the next pass is the selector's first edge
  assert(!awaitingCommandSelector && sounding);
  testTime += (unsigned long)ditUs;
  testKey = HIGH;
  loop1();
  testTime += (unsigned long)(3 * ditUs);
  loop1();
  drainOutput();
  assert(serialText == "E" && (reports == std::vector<int>{'e', 0}));

  resetOnlineFixture();
  decode("-.-.-");
  testTime += (unsigned long)(4 * ditUs);
  keyCharacter("..-", (unsigned long)ditUs); // starts at five dits, finishes much later
  drainOutput();
  assert(serialText == "<UP>" && (reports == std::vector<int>{KEY_UP_ARROW, 0}));

  resetOnlineFixture();
  keyCharacter("-.-.-", 80000);
  keyCharacter("-.-.-", 80000); // another CMD rearms the window from its final release
  assert(awaitingCommandSelector);
  testTime = lastEdgeUs + (unsigned long)(5 * ditUs);
  loop1();
  assert(awaitingCommandSelector);
  testTime++;
  loop1();
  assert(!awaitingCommandSelector);
  drainOutput();
  assert(serialText.empty() && reports.empty()); // expiry adds no word space or USB key

  resetFixture();
  testTime = ~0UL - 200000;
  lastEdgeUs = testTime;
  decode("-.-.-");
  testTime += (unsigned long)(5 * ditUs); // unsigned micros() wrap
  loop1();
  assert(awaitingCommandSelector);
  testTime++;
  loop1();
  assert(!awaitingCommandSelector && !(keyboardEpoch & 1));
  decode("..-");
  drainOutput();
  assert(serialText == "U" && reports.empty());

  resetFixture();
  decode("-.-.-");
  setKeyboardOnline(true);
  assert(!awaitingCommandSelector);
  decode(".");
  drainOutput();
  assert(serialText.find("<END>") == std::string::npos);
  assert((reports == std::vector<int>{'e', 0}));
}

void testOfflineControls() {
  resetFixture();
  keyCharacter("...-", 80000);
  keyCharacter("...-", 80000);
  keyCharacter("...-", 80000);
  assert(keyboardEpoch & 1);
  drainOutput();
  assert(reports.empty());
  keyCharacter(".-", 80000);
  drainOutput();
  assert((reports == std::vector<int>{'a',0}));
  keyCharacter("...-.-", 80000);
  drainOutput();
  assert(!(keyboardEpoch & 1) && pixelRgb == 255);
  assert((reports == std::vector<int>{'a',0}));

  resetFixture();
  decode(".-");
  decode("-...-");
  decode("........");
  decode("-.-.-");
  decode("..-");
  drainOutput();
  assert(!(keyboardEpoch & 1) && reports.empty() && usbKeyCount == 0);
  assert(serialText.find("A\n\b<UP>") != std::string::npos);

  resetFixture();
  decode("...-");
  decode("...-");
  assert(!(keyboardEpoch & 1) && consecutiveOfflineVs == 2);
  testTime += (unsigned long)(6 * ditUs);
  testCore = 1;
  loop1();
  decode("...-");
  assert(!(keyboardEpoch & 1) && consecutiveOfflineVs == 1);
  decode(".-");
  assert(consecutiveOfflineVs == 0);
  decode("...-");
  decode("...-");
  decode("...-");
  assert((keyboardEpoch & 1) && !pendingWordSpace && !awaitingCommandSelector);
  // Drain old offline events only after activation: none may leak into USB.
  drainOutput();
  assert(reports.empty() && usbKeyCount == 0);
  testCore = 1;
  testTime += (unsigned long)(6 * ditUs);
  loop1();
  drainOutput();
  assert(reports.empty()); // no leading word space from the activation signal
  decode("...-");
  decode("...-");
  decode("...-");
  drainOutput();
  assert((reports == std::vector<int>{'v',0,'v',0,'v',0}));

  decode("-.-.-");
  decode("...-.-"); // SK takes precedence even when command mode is pending
  decode(".-");
  drainOutput();
  assert(!(keyboardEpoch & 1) && !awaitingCommandSelector);
  assert((reports == std::vector<int>{'v',0,'v',0,'v',0}));
  assert(serialText.find("<SK>A") != std::string::npos);

  resetFixture();
  decode("...-");
  decode("...-");
  testCore = 1;
  testTime += (unsigned long)(6 * ditUs);
  testKey = LOW;
  loop1(); // a word gap also resets the prefix if no key-up pass observed it
  assert(consecutiveOfflineVs == 0 && sounding);
}

void testOfflineBlink() {
  resetFixture();
  updatePixel(testTime, true);
  assert(pixelRgb == 255);
  testTime = offlineBlinkT + 999999;
  loop1();
  assert(pixelRgb == 255);
  testTime++;
  loop1();
  assert(pixelRgb == 0);
  testTime += 1000000;
  loop1();
  assert(pixelRgb == 255);

  resetFixture();
  testTime = ~0UL - 500000;
  lastEdgeUs = offlineBlinkT = testTime;
  updatePixel(testTime, true);
  testTime += 999999; // crosses the unsigned micros() wrap
  loop1();
  assert(pixelRgb == 255);
  testTime++;
  loop1();
  assert(pixelRgb == 0);
  testTime += 1000000;
  loop1();
  assert(pixelRgb == 255);

  // Keying/poor quality cannot replace the blue indicator while offline.
  phaseError = 1;
  referenceActive = true;
  anchorDown = true;
  updatePixel(testTime, true);
  assert(pixelRgb == 255);
  decode("...-");
  decode("...-");
  decode("...-");
  assert(pixelRgb == 0xFF0000);
  decode("...-.-");
  assert(pixelRgb == 255);
  testTime += 11000000; // still blinks after the reference's idle timeout
  loop1();
  assert(!referenceActive && pixelRgb == 0);
  testTime += 1000000;
  loop1();
  assert(pixelRgb == 255);
}

void testOfflineBacklog() {
  resetOnlineFixture();
  testCore = 0;
  queueKey('X');
  serviceKeyboard();
  assert(usbKeyDown);
  queueKey('Y');
  testCore = 1;
  for (int i = 0; i < OUTPUT_N; i++) {
    postOutput("A", false, false, true);
  }
  decode("...-.-"); // shutdown must work even if its output event is dropped
  assert(!(keyboardState.load() & 1));
  testCore = 0;
  hidReady = false;
  loop();
  assert(idleScreen);
  assert(usbKeyCount == 0 && usbKeyDown);
  assert((reports == std::vector<int>{'X'}));
  hidReady = true;
  loop();
  assert((reports == std::vector<int>{'X',0}));
  drainOutput();
  assert(idleScreen);
  assert((reports == std::vector<int>{'X',0}));

  resetOnlineFixture();
  testCore = 0;
  showText("OLD");
  displayEdgeCount = 1;
  queueKey('Y');
  testCore = 1;
  for (int i = 0; i < OUTPUT_N; i++) {
    postOutput("A", false, false, true);
  }
  decode("...-.-");
  decode("...-");
  decode("...-");
  decode("...-");
  assert(keyboardEpoch == 3 && outputDropped.load() == 4);
  drainOutput(); // core 0 sees online both times, but the session changed
  assert(reports.empty() && usbKeyCount == 0);
  assert(lines[0][0] == 0 && curLine == 0 && col == 0 && displayEdgeCount == 0);
  decode("-...");
  drainOutput();
  assert((reports == std::vector<int>{'b',0}));

  resetOnlineFixture();
  testCore = 0;
  showText("OLD");
  testCore = 1;
  decode("...-.-");
  decode("...-");
  decode("...-");
  decode("...-");
  drainOutput();
  assert(!idleScreen && std::string(lines[0]) == "VVV");
}

void testOfflineIdleScreen() {
  resetOnlineFixture();
  decode(".-");
  decode("...-.-");
  testCore = 0;
  displayText.clear();
  displayTextDraws.clear();
  int clears = displayClears;
  memset(u8g2.buffer, 0xff, sizeof u8g2.buffer);
  loop();
  assert(idleScreen && displayClears > clears);
  assert(u8g2.buffer[0] == 0 && u8g2.buffer[1023] == 0 && dirty == 0xfe);
  assert(serialText.find("A") != std::string::npos);
  loop();
  assert(idleScreen && serialText.find("<SK>") != std::string::npos);
  assert(lines[0][0] == 0 && lines[1][0] == 0);
  assert(curLine == 0 && col == 0 && displayEdgeCount == 0);
  assert(displayTextDraws.size() >= 5);
  size_t first = displayTextDraws.size() - 5;
  assert(displayTextDraws[first].text == "DITBOARD" &&
         displayTextDraws[first].font == u8g2_font_10x20_tf &&
         displayTextDraws[first].x == 0 && displayTextDraws[first].y == 0);
  assert(displayTextDraws[first + 1].text == std::string("v") + FIRMWARE_VERSION &&
         displayTextDraws[first + 1].font == u8g2_font_6x10_tf &&
         displayTextDraws[first + 1].x >= 80 &&
         displayTextDraws[first + 1].x + displayTextDraws[first + 1].text.size() * 6 <= 128 &&
         displayTextDraws[first + 1].y == 10);
  assert(displayTextDraws[first + 2].text == "(c) SM5SYO / Mike");
  assert(displayTextDraws[first + 3].text == "VVV/<SK> kbd ON/OFF");
  assert(displayTextDraws[first + 4].text == "<CMD> P = practice");
  assert(u8g2.font == DISPLAY_FONT);

  decode("-...");
  drainOutput();
  assert(!idleScreen && serialText.find("<SK>B") != std::string::npos);

  decode("...-.-");
  drainOutput();
  assert(idleScreen);

  resetOnlineFixture();
  keyCharacter(".-", 80000);
  drainOutput();
  assert(std::string(lines[0]) == "A" && displayEdgeCount > 0);
  keyCharacter("...-.-", 80000);
  assert(edgeCount == 0);
  drainOutput();
  assert(idleScreen && lines[0][0] == 0 && displayEdgeCount == 0);
  testCore = 0;
  leaveIdle();
  assert(!idleScreen && lines[0][0] == 0 && displayEdgeCount == 0);
  for (int x = 0; x < 128; x++) {
    for (int y = REF_Y; y < REF_Y + REF_H; y++) {
      assert(!(u8g2.buffer[(y / 8) * 128 + x] & (1 << (y % 8))));
    }
  }
  unsigned long newStart = testTime;
  keyCharacter("-...", 80000);
  drainOutput();
  assert(std::string(lines[0]) == "B" && displayEdgeCount > 0);
  for (int i = 0; i < displayEdgeCount; i++) {
    assert((long)(displayEdges[i].t - newStart) > 0);
  }
}

void testPaddleSpeedCommands() {
  resetOnlineFixture();
  paddleMode = true;
  ditUs = 80000;
  decode("-.-.-");
  decode("--.-");
  drainOutput();
  assert(serialText == "<FASTER>");
  applySpeedRequest();
  assert(fabsf(ditUs - 60000) < 1);
  decode("-.-.-");
  decode("...");
  decode("-.-.-");
  decode("...");
  drainOutput();
  applySpeedRequest();
  assert(fabsf(ditUs - 120000) < 1);

  resetOnlineFixture();
  decode("-.-.-");
  decode("--.-");
  drainOutput();
  applySpeedRequest();
  assert(fabsf(ditUs - 80000) < 1);
}

void testToneCommands() {
  resetOnlineFixture();
  const unsigned long unit = 80000;
  keyCharacter("-.-.-", unit);
  keyCharacter("..-.", unit);
  assert(enteringTone && !sounding && toneHz == 600);
  keyCharacter(".----", unit);
  keyCharacter("..---", unit);
  assert(enteringTone && toneHz == 600 && reports.empty());
  testTime = lastEdgeUs + (unsigned long)(5 * ditUs) + 1;
  loop1();
  assert(!enteringTone && toneHz == 1200 && soundingHz == 1200);
  drainOutput();
  assert(serialText == "<TONE>" && reports.empty());

  testCore = 1;
  startPracticePlayback(false, 'A');
  assert(soundingHz == 1200);
  stopPracticePlayback();
  setKeyboardOnline(false);
  setKeyboardOnline(true);
  assert(toneHz == 1200);
  handleKeyPress(testTime, 0);
  assert(soundingHz == 1200);
  noTone(BUZZER);
  decode("-.-.-");
  decode("..-.");
  testTime = lastEdgeUs + (unsigned long)(5 * ditUs) + 1;
  loop1();
  assert(toneHz == 600 && soundingHz == 600);

  struct ToneCase {
    const char* first;
    const char* second;
    const char* third;
    int expectedHz;
    bool valid;
  };
  const ToneCase cases[] = {
    {"-----", nullptr, nullptr, 1200, false}, // 0
    {".----", nullptr, nullptr, 1200, false}, // 1
    {"..---", nullptr, nullptr, 200, true},   // 2
    {"...--", "-----", nullptr, 3000, true},  // 30
    {"...--", ".----", nullptr, 1200, false}, // 31
    {"...--", "-----", "-----", 1200, false}, // 300
    {"-----", "-----", "..---", 200, true},   // 002
  };
  for (const auto& test : cases) {
    resetOnlineFixture();
    toneHz = 1200;
    decode("-.-.-");
    decode("..-.");
    decode(test.first);
    if (test.second) {
      decode(test.second);
    }
    if (test.third) {
      decode(test.third);
    }
    testTime = lastEdgeUs + (unsigned long)(5 * ditUs) + 1;
    loop1();
    drainOutput();
    assert(toneHz == test.expectedHz && reports.empty());
    assert(serialText == (test.valid ? "<TONE>" : "<?>"));
    assert(std::string(commandAckPattern) == (test.valid ? ".-." : "..--.."));
  }

  resetOnlineFixture();
  decode("-.-.-");
  decode("..-.");
  decode("..---");
  decode(".-"); // non-digit terminates entry and remains normal text
  drainOutput();
  assert(toneHz == 200 && serialText == "<TONE>A");
  assert((reports == std::vector<int>{'a', 0}));

  resetFixture();
  decode("-.-.-");
  decode("..-.");
  decode("..---");
  testTime += (unsigned long)(6 * ditUs);
  testKey = LOW;
  loop1(); // a new key-down may be the first poll after the gap
  assert(!enteringTone && toneHz == 200 && soundingHz == 200);
  drainOutput();
  assert(serialText == "<TONE>" && reports.empty());

  resetOnlineFixture();
  toneHz = 1200;
  decode("-.-.-");
  decode("..-.");
  drainOutput();
  testCore = 1;
  for (int i = 0; i < OUTPUT_N; i++) {
    postOutput("A", false, false, false);
  }
  testTime += (unsigned long)(6 * ditUs);
  testKey = LOW;
  timingOutput.clear();
  loop1();
  assert(timingOutput.size() >= 2 && timingOutput[0] == 'K' && timingOutput[1] == 'T');
  assert(toneHz == 600 && soundingHz == 600 && outputDropped.load() == 1);
}

void testCtrlMode() {
  resetOnlineFixture();
  decode("-.-.-");
  decode("-.-.");
  drainOutput();
  assert(ctrlMode.load());
  assert(serialText == "<CTRL MODE>");
  assert(reports.empty());

  decode(".-");
  drainOutput();
  assert(reports.empty());

  decode("-.-.-");
  decode("..-");
  drainOutput();
  assert((reports == std::vector<int>{KEY_UP_ARROW, -KEY_UP_ARROW}));

  decode("-.-.-");
  decode("..--..");
  drainOutput();
  assert((reports == std::vector<int>{KEY_UP_ARROW, -KEY_UP_ARROW}));
  assert(serialText.find("<HELP>" + helpText) != std::string::npos);

  decode("-.-.-");
  decode("-.-.");
  drainOutput();
  assert(!ctrlMode.load());
  decode(".-");
  drainOutput();
  assert((reports == std::vector<int>{KEY_UP_ARROW, -KEY_UP_ARROW, 'a', 0}));

  resetOnlineFixture();
  lastKeyLevel = LOW;
  lastEdgeUs = testTime;
  testKey = LOW;
  decode("-.-.-");
  decode("-.-.");
  drainOutput();
  assert(ctrlMode.load());
  testCore = 1;
  loop1();
  assert(ctrlModifiers.load() == 1);
  testCore = 0;
  loop();
  assert((reports == std::vector<int>{KEY_LEFT_CTRL}));
  testCore = 1;
  testTime += DEBOUNCE_US + 1;
  testKey = HIGH;
  loop1();
  assert(ctrlModifiers.load() == 0);
  testCore = 0;
  hidReady = true;
  loop();
  assert((reports == std::vector<int>{KEY_LEFT_CTRL, -KEY_LEFT_CTRL}));

  resetOnlineFixture();
  ctrlMode.store(true);
  handleKeyPress(testTime, 80000);
  testCore = 0;
  loop();
  assert((reports == std::vector<int>{KEY_LEFT_CTRL}));
  testCore = 1;
  decode("-.-.-");
  decode("-.-.");
  drainOutput();
  assert(!ctrlMode.load());
  assert((reports == std::vector<int>{KEY_LEFT_CTRL, 0}));

  resetOnlineFixture();
  ctrlMode.store(true);
  handleKeyPress(testTime, 80000);
  assert(ctrlModifiers.load() == 1);
  testCore = 0;
  loop();
  assert((reports == std::vector<int>{KEY_LEFT_CTRL}));
  hidReady = true;
  loop();
  assert((reports == std::vector<int>{KEY_LEFT_CTRL}));
  testCore = 1;
  handleKeyRelease(testTime + 80000, 80000);
  assert(ctrlModifiers.load() == 0);
  testCore = 0;
  hidReady = true;
  loop();
  assert((reports == std::vector<int>{KEY_LEFT_CTRL, -KEY_LEFT_CTRL}));

  resetOnlineFixture();
  ctrlMode.store(true);
  handleKeyPress(testTime, 80000);
  testCore = 0;
  loop();
  assert((heldKeys == std::vector<int>{KEY_LEFT_CTRL}));
  testCore = 1;
  decode("-.-.-");
  decode("..-");
  drainOutput();
  assert((reports == std::vector<int>{KEY_LEFT_CTRL, KEY_UP_ARROW, -KEY_UP_ARROW}));
  assert((heldKeys == std::vector<int>{KEY_LEFT_CTRL}));
  testCore = 1;
  handleKeyRelease(testTime + 80000, 80000);
  testCore = 0;
  hidReady = true;
  loop();
  assert(heldKeys.empty());

  resetOnlineFixture();
  ctrlMode.store(true);
  paddleMode = true;
  inputModeLocked = true;
  testKey = HIGH;
  testRing = HIGH;
  loop1();

  testKey = LOW;
  loop1();
  testTime += DEBOUNCE_US;
  loop1();
  assert(ctrlModifiers.load() == 1);
  testCore = 0;
  loop();
  assert((reports == std::vector<int>{KEY_LEFT_CTRL}));

  testCore = 1;
  testTime += 4 * (unsigned long)ditUs;
  loop1();
  assert(ctrlModifiers.load() == 1);
  testTime += (unsigned long)ditUs;
  loop1();
  assert(ctrlModifiers.load() == 1);
  testCore = 0;
  hidReady = true;
  loop();
  assert((reports == std::vector<int>{KEY_LEFT_CTRL}));

  testCore = 1;
  testRing = LOW;
  loop1();
  testTime += DEBOUNCE_US;
  loop1();
  assert(ctrlModifiers.load() == 3);
  testCore = 0;
  hidReady = true;
  loop();
  assert((reports == std::vector<int>{KEY_LEFT_CTRL, KEY_RIGHT_CTRL}));
  assert((heldKeys == std::vector<int>{KEY_LEFT_CTRL, KEY_RIGHT_CTRL}));

  testCore = 1;
  testKey = HIGH;
  loop1();
  testTime += DEBOUNCE_US;
  loop1();
  assert(ctrlModifiers.load() == 2);
  testCore = 0;
  hidReady = true;
  loop();
  assert((reports == std::vector<int>{KEY_LEFT_CTRL, KEY_RIGHT_CTRL, -KEY_LEFT_CTRL}));
  assert((heldKeys == std::vector<int>{KEY_RIGHT_CTRL}));

  testCore = 1;
  testRing = HIGH;
  loop1();
  testTime += DEBOUNCE_US;
  loop1();
  assert(ctrlModifiers.load() == 0);
  testCore = 0;
  hidReady = true;
  loop();
  assert((reports == std::vector<int>{KEY_LEFT_CTRL, KEY_RIGHT_CTRL, -KEY_LEFT_CTRL,
                                      -KEY_RIGHT_CTRL}));
  assert(heldKeys.empty());

  resetOnlineFixture();
  ctrlMode.store(true);
  paddleMode = true;
  inputModeLocked = true;
  testKey = HIGH;
  testRing = HIGH;
  loop1();
  testRing = LOW;
  loop1();
  testTime += DEBOUNCE_US;
  loop1();
  assert(ctrlModifiers.load() == 2);
  testCore = 0;
  loop();
  assert((reports == std::vector<int>{KEY_RIGHT_CTRL}));
  testCore = 1;
  setKeyboardOnline(false);
  assert(ctrlModifiers.load() == 0);
  testCore = 0;
  hidReady = true;
  loop();
  assert((reports == std::vector<int>{KEY_RIGHT_CTRL, -KEY_RIGHT_CTRL}));
}

void paddleInputs(bool tip, bool ring) {
  testKey = tip;
  testRing = ring;
  loop1();
  testTime += DEBOUNCE_US;
  loop1();
}

void startPaddles() {
  resetFixture();
  testRing = HIGH;
  loop1();
  testTime += 80000;
  paddleInputs(HIGH, LOW);
  assert(paddleMode && inputModeLocked && sounding && paddleDah);
}

void paddleCharacter(const char* pattern) {
  for (const char* p = pattern; *p; p++) {
    paddleInputs(*p == '-' ? HIGH : LOW, *p == '-' ? LOW : HIGH);
    assert(sounding && paddleDah == (*p == '-'));
    unsigned long start = lastEdgeUs;
    paddleInputs(HIGH, HIGH);
    testTime = start + (*p == '-' ? 3 : 1) * 80000;
    loop1();
    assert(!sounding);
    if (p[1]) {
      testTime += 80000;
      loop1();
    }
  }
  testTime += 3 * 80000;
  loop1();
}

void testPaddles() {
  startPaddles();
  unsigned long start = lastEdgeUs;
  paddleInputs(HIGH, HIGH);
  testTime = start + 3 * 80000 - 1;
  loop1();
  assert(sounding);
  testTime++;
  loop1();
  assert(!sounding && symbolLength == 1 && morseSymbol[0] == '-');
  assert(ditUs == 80000 && phaseError == Q_GOOD);

  testTime += 4 * 80000;
  paddleInputs(LOW, HIGH);
  assert(sounding && !paddleDah && phaseError > Q_GOOD);
  float spacingError = phaseError;
  start = lastEdgeUs;
  paddleInputs(HIGH, HIGH);
  testTime = start + 80000;
  loop1();
  assert(!sounding && phaseError == spacingError);

  startPaddles();
  paddleInputs(HIGH, HIGH);
  testTime = lastEdgeUs + 3 * 80000;
  loop1();
  testTime += 120000;
  paddleInputs(LOW, HIGH);
  assert(sounding && phaseError > Q_GOOD);

  // A held paddle repeats, with exact one-dit gaps and a fixed speed.
  startPaddles();
  start = lastEdgeUs;
  testTime = start + 3 * 80000;
  loop1();
  assert(!sounding);
  testTime += 80000;
  loop1();
  assert(sounding && paddleDah);
  testTime += 3 * 80000;
  loop1();
  assert(!sounding && symbolLength == 2 && morseSymbol[1] == '-');
  assert(ditUs == 80000);
  paddleInputs(HIGH, HIGH);
  testTime += 3 * 80000;
  loop1();
  assert(!sounding && symbolLength == 0);

  // Squeezed paddles alternate, and a briefly pressed opposite paddle is remembered.
  startPaddles();
  paddleInputs(LOW, LOW);
  testTime = lastEdgeUs + 3 * 80000;
  loop1();
  testTime += 80000;
  loop1();
  assert(sounding && !paddleDah);
  testTime += 80000;
  loop1();
  testTime += 80000;
  loop1();
  assert(sounding && paddleDah);
  paddleInputs(HIGH, HIGH);
  testTime = lastEdgeUs + 3 * 80000;
  loop1();
  testTime += 80000;
  loop1();
  assert(!sounding);

  startPaddles();
  paddleInputs(LOW, LOW);
  paddleInputs(HIGH, LOW);
  testTime = lastEdgeUs + 3 * 80000;
  loop1();
  testTime += 80000;
  loop1();
  assert(sounding && !paddleDah);

  // A mono ring grounded throughout startup never triggers paddle detection.
  resetFixture();
  keyCharacter("...-", 80000);
  keyCharacter("...-", 80000);
  keyCharacter("...-", 80000);
  assert(!paddleMode && inputModeLocked && (keyboardEpoch & 1));
  testRing = HIGH;
  loop1();
  paddleInputs(HIGH, LOW);
  assert(!paddleMode);

  // The first three startup dits use the tip; the ring's first dah selects paddles.
  resetFixture();
  testRing = HIGH;
  loop1();
  for (int i = 0; i < 3; i++) {
    testTime += 80000;
    testKey = LOW;
    loop1();
    testTime += 80000;
    testKey = HIGH;
    loop1();
  }
  testTime += 80000;
  paddleInputs(HIGH, LOW);
  assert(paddleMode && sounding && paddleDah);
  start = lastEdgeUs;
  paddleInputs(HIGH, HIGH);
  testTime = start + 3 * 80000;
  loop1();
  testTime += 3 * 80000;
  loop1();
  assert(consecutiveOfflineVs == 1);
  paddleCharacter("...-");
  paddleCharacter("...-");
  assert((keyboardEpoch & 1) && ditUs == 80000);
  drainOutput();
  assert(reports.empty());
  testCore = 1;
  paddleCharacter(".-");
  drainOutput();
  assert((reports == std::vector<int>{'a', 0}));
  testCore = 1;
  setKeyboardOnline(false);
  assert(paddleMode && inputModeLocked);

  // Both independent contacts are debounced and a held dit repeats.
  startPaddles();
  paddleInputs(HIGH, HIGH);
  testTime = lastEdgeUs + 3 * 80000;
  loop1();
  testTime += 80000;
  paddleInputs(LOW, HIGH);
  assert(sounding && !paddleDah);
  testTime = lastEdgeUs + 80000;
  loop1();
  testTime += 80000;
  loop1();
  assert(sounding && !paddleDah);

  // A transient ring closure cannot select paddles.
  resetFixture();
  testRing = HIGH;
  loop1();
  testRing = LOW;
  loop1();
  testTime += DEBOUNCE_US - 1;
  testRing = HIGH;
  loop1();
  testTime += DEBOUNCE_US;
  loop1();
  assert(!paddleMode);

  // Generated mark and gap timing use unsigned elapsed time across micros() wrap.
  startPaddles();
  testTime = ~0UL - 100000;
  lastEdgeUs = testTime;
  testTime += 3 * 80000;
  loop1();
  assert(!sounding);
  testTime += 80000;
  loop1();
  assert(sounding && paddleDah);
}

void testKeyDownOutput() {
  for (bool online : {false, true}) {
    resetFixture();
    if (online) {
      keyboardEpoch = 1;
      keyboardState.store(1);
    }
    testTime += 80000;
    testKey = LOW;
    loop1();
    assert(keyOutput && sounding);
    assert(timingOutput.size() >= 3 && timingOutput[0] == 'K' &&
           timingOutput[1] == 'T' && timingOutput[2] == 'P');

    timingOutput.clear();
    testTime += DEBOUNCE_US - 1;
    testKey = HIGH;
    loop1();
    assert(keyOutput && sounding);
    assert(std::find(timingOutput.begin(), timingOutput.end(), 'k') == timingOutput.end());
    testKey = LOW;
    loop1();
    timingOutput.clear();
    testTime = lastEdgeUs + 80000;
    testKey = HIGH;
    loop1();
    assert(!keyOutput && !sounding);
    assert(timingOutput.size() >= 2 && timingOutput[0] == 'k' && timingOutput[1] == 't');

    timingOutput.clear();
    startCommandAck(true);
    while (commandAckPhase) {
      unsigned long duration = commandAckDitUs;
      if (commandAckPhase == 1 && commandAckPattern[commandAckElement] == '-') {
        duration *= 3;
      }
      testTime += duration;
      serviceCommandAck(testTime);
    }
    assert(!keyOutput && !sounding && commandAckPhase == 0);
    assert((timingOutput == std::vector<char>{'T', 't', 'T', 't', 'T', 't'}));
  }

  startPaddles();
  assert(keyOutput && sounding);
  unsigned long start = lastEdgeUs;
  paddleInputs(HIGH, HIGH);
  assert(keyOutput); // Releasing the paddle does not truncate the generated mark.
  timingOutput.clear();
  testTime = start + 3 * 80000;
  loop1();
  assert(!keyOutput && !sounding);
  assert(timingOutput.size() >= 2 && timingOutput[0] == 'k' && timingOutput[1] == 't');
  timingOutput.clear();
  paddleInputs(LOW, HIGH);
  testTime = lastEdgeUs + 80000;
  loop1();
  assert(keyOutput && sounding && !paddleDah);
  assert(timingOutput.size() >= 2 && timingOutput[0] == 'K' && timingOutput[1] == 'T');
}

void testReferenceOutput() {
  for (bool online : {false, true}) {
    resetFixture();
    if (online) {
      keyboardEpoch = 1;
      keyboardState.store(1);
    }
    testTime += 80000;
    testKey = LOW;
    loop1();
    assert(referenceActive && referenceOutput && referenceWrites == 1);
    unsigned long anchor = testTime;
    testTime = anchor + 79999;
    loop1();
    assert(referenceOutput && referenceWrites == 1);
    testTime++;
    loop1();
    assert(!referenceOutput && referenceWrites == 2);
    testTime = anchor + 160000;
    loop1();
    assert(referenceOutput && referenceWrites == 3);

    testKey = HIGH;
    testTime += 1;
    loop1();
    testTime = lastEdgeUs + (unsigned long)(PAUSE_DITS * ditUs) + 1;
    loop1();
    assert(!referenceActive && !referenceOutput);
  }

  resetFixture();
  referenceActive = true;
  anchorDown = true;
  ditUs = 80000.5f;
  updatePixel(testTime, false);
  assert(referenceOutput);
  updatePixel(testTime + 80000, false);
  assert(referenceOutput);
  updatePixel(testTime + 80001, false);
  assert(!referenceOutput);
  ditUs = 40000;
  updatePixel(testTime + 80001, false);
  assert(!referenceOutput);
  updatePixel(testTime + 160002, false);
  assert(referenceOutput);
  updatePixel(testTime + 200002, false);
  assert(!referenceOutput);
  referenceActive = false;
  updatePixel(testTime + 200002, false);
  assert(!referenceOutput);

  resetFixture();
  referenceActive = true;
  anchorDown = true;
  testTime = ~0UL - 40000;
  updatePixel(testTime, false);
  assert(referenceOutput);
  updatePixel(testTime + 80000, false);
  assert(!referenceOutput);

  startPaddles();
  assert(referenceOutput && referenceActive);
  unsigned long start = lastEdgeUs;
  paddleInputs(HIGH, HIGH);
  testTime = start + 80000;
  loop1();
  assert(!referenceOutput && sounding);
  testTime = start + 160000;
  loop1();
  assert(referenceOutput && sounding);
  testTime = start + 240000;
  loop1();
  assert(!referenceOutput && !sounding);
}

void testReferencePhaseContinuity() {
  for (bool online : {false, true}) {
    for (unsigned long start : {1000000UL, ~0UL - 100000UL}) {
      resetFixture();
      keyboardEpoch = online ? 1 : 0;
      keyboardState.store(keyboardEpoch);
      auto poll = [&](unsigned long elapsed, bool key) {
        testTime = start + elapsed;
        testKey = key;
        loop1();
        assert(referenceOutput == referenceWaveHigh);
        if (online) {
          assert(pixelOn == referenceOutput);
        }
      };
      poll(0, LOW);
      poll(144000, HIGH);
      poll(176000, HIGH);
      poll(256000, HIGH);
      assert(!referenceOutput);
      poll(270000, LOW);
      assert(!referenceOutput && referenceNextUs == start + 320000);
      poll(276000, LOW);
      assert(!referenceOutput);
      poll(319999, LOW);
      assert(!referenceOutput);
      poll(320000, LOW);
      assert(referenceOutput);
      poll(399999, LOW);
      assert(referenceOutput);
      poll(400000, LOW);
      assert(!referenceOutput);

      // Reconstruct the same future wave from the immutable OLED snapshot.
      const Edge& edge = edges[edgeIdx(edgeCount - 1)];
      unsigned long next = edge.referenceNextUs;
      bool high = edge.referenceHigh;
      unsigned long period = edge.referencePeriodUs;
      advanceReference(start + 276000, next, high, period, edge.ditUs);
      assert(!high);
      advanceReference(start + 320000, next, high, period, edge.ditUs);
      assert(high);
      advanceReference(start + 400000, next, high, period, edge.ditUs);
      assert(!high);

      displayEdgeCount = edgeCount;
      for (int i = 0; i < edgeCount; i++) {
        displayEdges[i] = edges[edgeIdx(i)];
      }
      displayDitUs = ditUs;
      testCore = 0;
      auto referenceLowAtRight = [&](unsigned long elapsed) {
        displayVerticalLines.clear();
        renderTrace(start + elapsed + (unsigned long)(ditUs / PX_PER_DIT));
        return std::find(displayVerticalLines.begin(), displayVerticalLines.end(),
                         std::make_pair(127, REF_Y + REF_H - 1)) != displayVerticalLines.end();
      };
      assert(!referenceLowAtRight(272000));
      assert(referenceLowAtRight(350000));
    }
  }

  resetOnlineFixture();
  unsigned long start = 1000000;
  for (unsigned long elapsed = 0; elapsed <= 750000; elapsed += 1000) {
    testTime = start + elapsed;
    testKey = !((elapsed < 144000) || (elapsed >= 270000 && elapsed < 326000) ||
                (elapsed >= 388000 && elapsed < 444000));
    loop1();
    assert(pixelOn == referenceOutput);
  }
  assert(referenceTransitions.size() >= 8);
  for (size_t i = 1; i < referenceTransitions.size(); i++) {
    unsigned long width = referenceTransitions[i].first - referenceTransitions[i - 1].first;
    assert(width == 80000);
  }

  testTime = lastEdgeUs + (unsigned long)(PAUSE_DITS * ditUs) + 1;
  loop1();
  assert(!referenceActive && !referenceWaveHigh);
  testTime += 80000;
  testKey = LOW;
  loop1();
  assert(referenceWaveHigh && referenceNextUs == testTime + 80000);
}

void testWordGapRelock() {
  const unsigned long unit = 80000;
  for (bool online : {false, true}) {
    for (unsigned long start : {1000000UL, ~0UL - 100000UL}) {
      for (unsigned long gap : {5 * unit, 5 * unit + 1, 7 * unit + unit / 4}) {
        resetFixture();
        keyboardEpoch = online ? 1 : 0;
        keyboardState.store(keyboardEpoch);
        testTime = start;
        testKey = LOW;
        loop1();
        testTime = start + unit;
        testKey = HIGH;
        loop1();
        testTime = start + 5 * unit;
        loop1(); // Finish the character before the next key-down.
        phaseError = 0.3f;
        int priorSpeedCount = speedCount;
        assert(edgeCount == 2);

        testTime = start + unit + gap;
        testKey = LOW;
        loop1();
        assert(edgeCount == 3 && speedCount == priorSpeedCount);
        if (gap > 5 * unit) {
          assert(fabsf(phaseError - 0.3f) < 0.00001f);
          assert(referenceWaveHigh && referenceNextUs == testTime + unit);
          const Edge& edge = edges[edgeIdx(edgeCount - 1)];
          assert(edge.t == testTime && edge.referenceNextUs == testTime + unit);
          testTime += unit;
          testKey = HIGH;
          loop1();
          assert(fabsf(phaseError - 0.24f) < 0.00001f);
        } else {
          assert(fabsf(phaseError - 0.24f) < 0.00001f);
        }
      }
    }
  }

  startPaddles();
  unsigned long start = lastEdgeUs;
  paddleInputs(HIGH, HIGH);
  testTime = start + 3 * unit;
  loop1();
  phaseError = 0.3f;
  testTime = lastEdgeUs + 7 * unit - DEBOUNCE_US;
  paddleInputs(LOW, HIGH);
  assert(sounding && referenceWaveHigh && referenceNextUs == testTime + unit);
  assert(fabsf(phaseError - 0.3f) < 0.00001f && edgeCount == 3);
}

void testReferenceQuality() {
  for (unsigned long start : {1000000UL, ~0UL - 100000UL}) {
    for (bool down : {false, true}) {
      for (long offset : {-32000L, -8000L, 0L, 8000L, 32000L}) {
        resetOnlineFixture();
        testTime = start;
        referenceActive = true;
        updatePixel(testTime, false);
        anchorDown = down;
        testTime = start + (down ? 160000 : 80000) + offset;
        scoreEdge(testTime);
        float expectedError = 0.8f * Q_GOOD + 0.2f * fabsf((float)offset / 80000);
        assert(fabsf(phaseError - expectedError) < 0.00001f);
        assert((referenceNextUs - start) % 80000 == 0);
        assert(pixelOn == referenceOutput);
      }
    }
  }

  for (bool good : {false, true}) {
    resetOnlineFixture();
    referenceActive = true;
    updatePixel(testTime, false);
    testTime += 160000;
    phaseError = good ? Q_GOOD : Q_BAD;
    anchorDown = good; // Rising edge matches key-down, not key-up.
    scoreEdge(testTime);
    assert(pixelOn && pixelRgb == (good ? 0x00ff00 : 0xff0000));
    postOutput("A", false, false, false);
    drainOutput();
    assert(displayPhaseErrorDits == phaseError);
    assert(qualityT(displayPhaseErrorDits) == (good ? 0 : 1));
    assert(std::find_if(displayText.begin(), displayText.end(), [&](const auto& text) {
      return text.first == 0 &&
             text.second.find(good ? "Q 100%" : "Q   0%") != std::string::npos;
    }) != displayText.end());
  }

  resetOnlineFixture();
  referenceActive = true;
  updatePixel(testTime, false);
  unsigned long scheduled = referenceNextUs;
  ditUs = 40000;
  testTime = scheduled - 8000;
  anchorDown = false;
  scoreEdge(testTime);
  assert(referenceNextUs == scheduled && referencePeriodUs == 80000);
  assert(fabsf(phaseError - Q_GOOD) < 0.00001f);
  testTime = scheduled;
  scoreEdge(testTime);
  assert(referenceNextUs == scheduled + 40000 && referencePeriodUs == 40000);
  assert(fabsf(phaseError - 0.8f * Q_GOOD) < 0.00001f);
}

void testRepeatedVAcquisition() {
  resetOnlineFixture();
  auto pollFor = [&](unsigned long duration, bool key) {
    for (unsigned long elapsed = 0; elapsed < duration; elapsed += 1000) {
      testCore = 1;
      testKey = key;
      testTime += 1000;
      loop1();
      testCore = 0;
      hidReady = true;
      loop();
    }
  };
  for (int v = 0; v < 40; v++) {
    for (int mark = 0; mark < 4; mark++) {
      pollFor(mark == 3 ? 258000 : 72000, LOW);
      pollFor(mark == 3 ? 216000 : 72000, HIGH);
    }
  }
  assert(!paddleMode && speedConfirm == SPEED_CONFIRM);
  assert(fabsf(ditUs - 75500) < 100);
  assert(fabsf(displayDitUs - ditUs) < 100);
  assert(outputDropped.load() == 0);
}

void practiceCharacter(const char* pattern, unsigned long dahUs) {
  testCore = 1;
  for (const char* p = pattern; *p; p++) {
    testTime += 80000;
    testKey = LOW;
    loop1();
    testTime += *p == '-' ? dahUs : 80000;
    testKey = HIGH;
    loop1();
  }
  testTime += 240000;
  loop1();
  drainOutput();
}

void testPracticePlayback() {
  resetFixture();
  decode("-.-.-");
  decode(".--.");
  strcpy(practiceTarget, "S1A");
  decode("...");
  practiceDitCount = 3;
  practiceDitSum = 240000;

  keyCharacter("..--..", 80000);
  assert(practicePlaybackPhase == 3 && !sounding);
  assert(std::string(practiceTarget) == "S1A" && practiceLength == 0);
  assert(!pendingWordSpace && !practiceFinished && practiceAttempt[0] == '\0');
  assert(practiceDitCount == 0 && practiceDitSum == 0);
  assert(!keyOutput);
  drainOutput();
  assert(serialText.find("S1A /  / LISTENING") != std::string::npos && reports.empty());
  testCore = 1;

  testTime += 7 * 80000 - 1;
  loop1();
  assert(practicePlaybackPhase == 3 && !sounding && !keyOutput);
  testTime++;
  loop1();
  assert(practicePlaybackPhase == 1 && sounding && !keyOutput);

  // S1A: marks and intervening gaps in dits, beginning with a sounding mark.
  const int durations[] = {1, 1, 1, 1, 1, 3, 1, 1, 3, 1, 3, 1, 3, 1, 3, 3, 1, 1, 3};
  for (size_t i = 0; i < sizeof durations / sizeof durations[0]; i++) {
    bool wasSounding = sounding;
    unsigned long duration = durations[i] * 80000;
    testTime += duration - 1;
    loop1();
    assert(sounding == wasSounding && !keyOutput);
    testTime++;
    loop1();
    assert(sounding != wasSounding && !keyOutput);
  }
  assert(!practicePlaybackPhase && !sounding);
  assert(practiceAttempt[0] == '\0' && !practiceFinished);
  drainOutput();
  assert(reports.empty());

  // The target can be attempted from the beginning after playback.
  decode("...");
  decode(".----");
  decode(".-");
  testCore = 1;
  testTime += (unsigned long)(6 * ditUs);
  processKeyUpTimeouts(testTime, (unsigned long)(6 * ditUs));
  assert(practiceFinished && std::string(practiceAttempt) == "S1A");
  ditUs = 100000;
  decode("..--..");
  assert(!practiceFinished && practiceAttempt[0] == '\0');
  assert(std::string(practiceTarget) == "S1A" && practicePlaybackPhase == 3);
  ditUs = 40000;
  testTime += 7 * 100000 - 1;
  loop1();
  assert(practicePlaybackPhase == 3 && !sounding);
  testTime++;
  loop1();
  assert(practicePlaybackPhase == 1 && sounding);

  resetFixture();
  decode("-.-.-");
  decode(".--.");
  strcpy(practiceTarget, "E1A");
  decode("..--..");
  assert(practicePlaybackPhase == 3 && !sounding);
  assert(practiceLength == 0 && std::string(practiceTarget) == "E1A");
  testTime += DEBOUNCE_US + 1;
  testKey = LOW;
  loop1();
  assert(!practicePlaybackPhase && sounding && keyOutput);
  testTime += 80000;
  testKey = HIGH;
  loop1();
  assert(!sounding && !keyOutput);
  testTime += 240000;
  loop1();
  assert(std::string(practiceAttempt) == "E");

  decode("..--..");
  assert(practicePlaybackPhase == 3);
  testTime += 7 * 80000;
  loop1();
  assert(practicePlaybackPhase == 1 && sounding);
  testTime += 80000;
  loop1();
  assert(practicePlaybackPhase == 2 && !sounding);
  testTime += DEBOUNCE_US + 1;
  testKey = LOW;
  loop1();
  assert(!practicePlaybackPhase && sounding && keyOutput);
  testTime += 80000;
  testKey = HIGH;
  loop1();
  assert(!sounding && !keyOutput);

  resetFixture();
  decode("-.-.-");
  decode(".--.");
  decode("..--..");
  assert(practicePlaybackPhase == 3);
  decode("...-.-");
  assert(!practicePlaybackPhase && !sounding && !practiceActive(practiceSession));

  resetFixture();
  paddleMode = inputModeLocked = true;
  testRing = HIGH;
  decode("-.-.-");
  decode(".--.");
  strcpy(practiceTarget, "E1A");
  testTime += 80000;
  paddleCharacter("..--..");
  assert(practicePlaybackPhase == 3 && !sounding);
  paddleInputs(LOW, HIGH);
  assert(!practicePlaybackPhase && sounding && keyOutput);
  unsigned long markStart = lastEdgeUs;
  paddleInputs(HIGH, HIGH);
  testTime = markStart + 80000;
  loop1();
  assert(!sounding && !keyOutput);
  testTime += 240000;
  loop1();
  assert(std::string(practiceAttempt) == "E");
}

void testPracticeCorrection() {
  resetFixture();
  decode("-.-.-");
  decode(".--.");
  strcpy(practiceTarget, "S1A");
  keyCharacter(".", 80000);
  assert(practicePlaybackPhase == 1 && sounding && !keyOutput);
  assert(std::string(practicePlaybackPattern) == "...");
  assert(practiceLength == 0 && !practiceFinished && !pendingWordSpace);
  assert(practiceDitCount == 0 && practiceDahCount == 0);

  for (int i = 0; i < 5; i++) {
    bool wasSounding = sounding;
    testTime += 80000 - 1;
    loop1();
    assert(sounding == wasSounding && !keyOutput);
    testTime++;
    loop1();
    assert(sounding != wasSounding && !keyOutput);
  }
  assert(!practicePlaybackPhase && !practiceFinished);
  testTime += 6 * 80000;
  loop1();
  assert(!practiceFinished && practiceLength == 0);
  keyCharacter("...", 80000);
  assert(std::string(practiceAttempt) == "S");
  keyCharacter(".-", 80000);
  assert(practicePlaybackPhase == 1 && sounding && !keyOutput);
  assert(std::string(practicePlaybackPattern) == ".----");
  assert(practiceLength == 0 && practiceDitCount == 0 && practiceDahCount == 0);

  testTime += DEBOUNCE_US + 1;
  testKey = LOW;
  loop1();
  assert(!practicePlaybackPhase && sounding && keyOutput);
  testTime += 80000;
  testKey = HIGH;
  loop1();
  testTime += 240000;
  loop1();
  assert(practicePlaybackPhase == 1 && std::string(practicePlaybackPattern) == "...");

  resetFixture();
  decode("-.-.-");
  decode(".--.");
  strcpy(practiceTarget, "S1A");
  decode("......");
  assert(practicePlaybackPhase == 1 && std::string(practicePlaybackPattern) == "...");
  assert(practiceLength == 0 && !pendingWordSpace);

  resetFixture();
  paddleMode = inputModeLocked = true;
  testRing = HIGH;
  decode("-.-.-");
  decode(".--.");
  strcpy(practiceTarget, "S1A");
  testTime += 80000;
  paddleCharacter(".");
  assert(practicePlaybackPhase == 1 && sounding && !keyOutput);
  assert(std::string(practicePlaybackPattern) == "..." && practiceLength == 0);
  paddleInputs(LOW, HIGH);
  assert(!practicePlaybackPhase && sounding && keyOutput);
  paddleInputs(HIGH, HIGH);
  testTime = lastEdgeUs + 80000;
  loop1();
  assert(!sounding && !keyOutput);

  resetFixture();
  decode("-.-.-");
  decode(".--.");
  strcpy(practiceTarget, "SM5ABC");
  strcpy(practiceTarget, "S");
  decode("...");
  decode(".-");
  decode("...");
  assert(!practicePlaybackPhase && std::string(practiceAttempt) == "SAS");
  testTime += 6 * 80000;
  processKeyUpTimeouts(testTime, 6 * 80000);
  drainOutput();
  assert(practiceFinished && serialText.find("CHECK COPY") != std::string::npos);
  assert(pixelRgb == 0xff0000 && reports.empty());
}

void testPracticeTargetPrefixes() {
  resetFixture();
  practiceRandom = 1;
  std::vector<std::string> seen;
  int suffixCount = 0;
  bool seenP = false, seenM = false, seenDigit = false;
  for (int i = 0; i < 2048; i++) {
    startPractice();
    std::string target = practiceTarget;
    size_t slash = target.find('/');
    size_t baseLength = slash == std::string::npos ? target.size() : slash;
    assert(baseLength >= 5 && baseLength <= 6);
    size_t digit = baseLength - 4;
    assert(target[digit] >= '0' && target[digit] <= '9');
    for (size_t j = digit + 1; j < baseLength; j++) {
      assert(target[j] >= 'A' && target[j] <= 'Z');
    }
    if (slash != std::string::npos) {
      suffixCount++;
      assert(target.size() == slash + 2);
      char suffix = target[slash + 1];
      seenP |= suffix == 'P';
      seenM |= suffix == 'M';
      seenDigit |= suffix >= '0' && suffix <= '9';
      assert(suffix == 'P' || suffix == 'M' || (suffix >= '0' && suffix <= '9'));
    }
    for (char c : target) {
      assert(practicePatternFor(c));
    }
    std::string prefix = target.substr(0, digit);
    if (std::find(seen.begin(), seen.end(), prefix) == seen.end()) {
      seen.push_back(prefix);
    }
    OutputEvent event{};
    assert(queue_try_remove(&outputQueue, &event));
    assert(std::string(event.practiceTarget) == target);
  }
  for (const char* prefix : {"SM", "K", "G", "DL", "VK", "JA", "F", "I", "EA", "PA",
                             "ON", "OH", "LA", "OZ", "SP", "VE", "ZL", "PY", "4X", "9A"}) {
    assert(std::find(seen.begin(), seen.end(), prefix) != seen.end());
  }
  assert(seen.size() == 20);
  assert(suffixCount > 102 && suffixCount < 307 && seenP && seenM && seenDigit);
}

void testPracticeExtendedCallsign() {
  resetFixture();
  decode("-.-.-");
  decode(".--.");
  drainOutput();
  strcpy(practiceTarget, "4X7ABC/P");
  for (const char* c = practiceTarget; *c; c++) {
    decode(practicePatternFor(*c));
    drainOutput();
    assert(!practicePlaybackPhase);
  }
  assert(std::string(practiceAttempt) == "4X7ABC/P" && practiceLength == 8);
  testCore = 1;
  testTime += 6 * 80000;
  processKeyUpTimeouts(testTime, 6 * 80000);
  drainOutput();
  assert(practiceFinished && serialText.find("4X7ABC/P / 4X7ABC/P / COPY OK") != std::string::npos);
  assert(reports.empty());

  testCore = 1;
  decode("..--..");
  bool playedSlash = false;
  for (int i = 0; i < 100 && practicePlaybackPhase; i++) {
    if (practicePlaybackPattern && std::string(practicePlaybackPattern) == "-..-.") {
      playedSlash = true;
    }
    testTime += 7 * 80000;
    servicePracticePlayback(testTime);
  }
  assert(playedSlash && !practicePlaybackPhase && !sounding && !keyOutput);

  for (const char* c = practiceTarget; *c; c++) {
    decode(practicePatternFor(*c));
    drainOutput();
  }
  decode("-..-");
  drainOutput();
  assert(std::string(practiceAttempt) == "4X7ABC/PX" && !practiceOverflow);
  decode(".");
  drainOutput();
  assert(practiceOverflow && practiceLength == 9);
  testCore = 1;
  testTime += 6 * 80000;
  processKeyUpTimeouts(testTime, 6 * 80000);
  drainOutput();
  assert(practiceFinished && pixelRgb == 0xff0000);

  for (const char* c = "4X7ABC"; *c; c++) {
    decode(practicePatternFor(*c));
    drainOutput();
  }
  decode("--");
  assert(practicePlaybackPhase == 1 && std::string(practicePlaybackPattern) == "-..-.");
  assert(practiceLength == 0 && !pendingWordSpace);
}

void testPracticeDiagnostics() {
  resetFixture();
  decode("-.-.-");
  decode(".--.");
  drainOutput();
  sendSerialCommand('D');
  assert(practiceDebugEnabled.load() &&
         serialText.find("Practice debug ON") != std::string::npos);
  strcpy(practiceTarget, "E");
  practiceCharacter(".", 240000);
  testCore = 1;
  testTime = lastEdgeUs + (unsigned long)(6 * ditUs);
  loop1();
  assert(practiceFinished);
  resetPracticeAttempt();
  ditUs = 60000;
  drainOutput();
  assert(serialText.find("Practice timing: dits=1 avg_us=80000 dahs=0 avg_us=0 ratio=n/a") !=
         std::string::npos);
  assert(serialText.find("1: dit mark_us=80000 gap_before_us=80000 dit_est_us=80000 threshold_us=160000 wpm~15.0") !=
         std::string::npos);

  resetFixture();
  decode("-.-.-");
  decode(".--.");
  drainOutput();
  sendSerialCommand('D');
  strcpy(practiceTarget, "E");
  for (int i = 0; i < PRACTICE_MARK_CAPACITY + 1; i++) {
    practiceCharacter(".", 240000);
  }
  testCore = 1;
  testTime = lastEdgeUs + (unsigned long)(6 * ditUs);
  loop1();
  drainOutput();
  assert(serialText.find("Practice timing: dits=65 avg_us=80000 dahs=0 avg_us=0 ratio=n/a") !=
         std::string::npos);
  assert(serialText.find("Further marks omitted; averages include all marks") != std::string::npos);

  resetFixture();
  decode("-.-.-");
  decode(".--.");
  drainOutput();
  sendSerialCommand('D');
  strcpy(practiceTarget, "E");
  practiceCharacter(".", 240000);
  testTime += 5000000;
  practiceCharacter("-", 240000);
  testCore = 1;
  testTime = lastEdgeUs + (unsigned long)(6 * ditUs);
  loop1();
  drainOutput();
  assert(serialText.find("2: dah mark_us=240000 gap_before_us=5320000") != std::string::npos);
}

void testPracticeDebugToggle() {
  resetFixture();
  assert(!practiceDebugEnabled.load());
  sendSerialCommand('D');
  assert(practiceDebugEnabled.load());
  assert(serialText.find("Practice debug ON") != std::string::npos);
  decode("...");
  drainOutput();
  assert(serialText.find("Practice timing:") == std::string::npos);
  assert(serialText.find("Speed tracking:") == std::string::npos);

  sendSerialCommand('D');
  assert(!practiceDebugEnabled.load());
  assert(serialText.find("Practice debug OFF") != std::string::npos);
  decode("-.-.-");
  decode(".--.");
  drainOutput();
  strcpy(practiceTarget, "E");
  practiceCharacter(".", 240000);
  testCore = 1;
  testTime = lastEdgeUs + (unsigned long)(6 * ditUs);
  loop1();
  drainOutput();
  assert(serialText.find("Practice timing:") == std::string::npos);
  assert(serialText.find("Speed tracking:") == std::string::npos);
}

void testPracticeSpeedTrace() {
  resetFixture();
  startPractice();
  drainOutput();
  sendSerialCommand('D');
  assert(practiceDebugEnabled.load());
  testCore = 1;
  feedSpeed(60000, 23);
  assert(speedTraceCount == 23 && speedConfirm == 2 && ditUs == 80000);
  assert(postPractice("TRACE", true));
  assert(speedTraceCount == 0);
  feedSpeed(60000, 1);
  assert(speedConfirm == 3 && ditUs < 80000);
  drainOutput();
  assert(serialText.find("Speed tracking: marks=23 omitted=0") != std::string::npos);
  assert(serialText.find("window=8 fit_us=60000 inliers=8 dits=4 dahs=4 candidate_us=60000 confirmations=2") !=
         std::string::npos);
  assert(serialText.find("trusted_us=80000 confirming") != std::string::npos);
  testCore = 1;
  assert(postPractice("TRACE", true));
  drainOutput();
  assert(serialText.find("confirmations=3 fresh=0 trusted_us=77600 accepted") != std::string::npos);

  resetFixture();
  startPractice();
  drainOutput();
  sendSerialCommand('D');
  testCore = 1;
  for (int i = 0; i < 8; i++) {
    adaptSpeed(80000);
  }
  assert(speedTrace[(speedTraceHead + SPEED_TRACE_CAPACITY - 1) % SPEED_TRACE_CAPACITY].status ==
         SPEED_NO_FIT);
  assert(postPractice("TRACE", true));
  drainOutput();
  assert(serialText.find("window=8 fit_us=80000 inliers=8 dits=8 dahs=0") != std::string::npos);
  assert(serialText.find("no_fit") != std::string::npos);

  resetFixture();
  startPractice();
  drainOutput();
  sendSerialCommand('D');
  testCore = 1;
  feedSpeed(60000, 8);
  for (int i = 0; i < 8; i++) {
    adaptSpeed(120000);
  }
  bool confidenceReset = false;
  for (int i = 0; i < speedTraceCount; i++) {
    confidenceReset |= speedTrace[i].status == SPEED_NO_FIT_RESET;
  }
  assert(confidenceReset && speedConfirm == 0);

  resetFixture();
  startPractice();
  drainOutput();
  sendSerialCommand('D');
  keyCharacter("-...-", 80000);
  assert(speedTraceCount == 5);
  drainOutput();
  testCore = 1;
  assert(postPractice("TRACE", true));
  drainOutput();
  assert(serialText.find("Speed tracking: marks=5 omitted=0") != std::string::npos);

  resetFixture();
  startPractice();
  drainOutput();
  sendSerialCommand('D');
  testCore = 1;
  feedSpeed(60000, SPEED_TRACE_CAPACITY + 1);
  assert(postPractice("TRACE", true));
  drainOutput();
  assert(serialText.find("Speed tracking: marks=64 omitted=1") != std::string::npos);
}

void testCallsignPractice() {
  resetFixture();
  decode("-.-.-");
  decode(".--.");
  drainOutput();
  sendSerialCommand('D');
  assert(practiceDebugEnabled.load());
  assert((practiceSession & 1) && !(keyboardEpoch & 1));
  assert(strlen(practiceTarget) >= 5 && strlen(practiceTarget) <= 8);
  assert(serialText.find("SEND CALL") != std::string::npos);
  assert(reports.empty());

  strcpy(practiceTarget, "S1A");
  practiceCharacter("...", 192000);
  practiceCharacter(".----", 192000);
  practiceCharacter(".-", 192000);
  testCore = 1;
  testTime = lastEdgeUs + (unsigned long)(6 * ditUs);
  loop1();
  drainOutput();
  assert(practiceFinished && std::string(practiceAttempt) == "S1A");
  assert(serialText.find("DAHS SHORT") != std::string::npos);
  assert(serialText.find("Practice timing: dits=5 avg_us=80000 dahs=5 avg_us=192000 ratio~2.400") !=
         std::string::npos);
  assert(serialText.find("1: dit mark_us=80000 gap_before_us=80000 dit_est_us=80000 threshold_us=160000 wpm~15.0") !=
         std::string::npos);
  assert(serialText.find("5: dah mark_us=192000 gap_before_us=80000 dit_est_us=80000 threshold_us=160000 wpm~15.0") !=
         std::string::npos);
  assert(pixelRgb == 0x00ff00);
  testCore = 1;
  testTime += PRACTICE_FLASH_US + 1;
  loop1();
  assert(pixelRgb == 0 && !pixelOn);
  assert(reports.empty());

  serialText.clear();
  practiceCharacter("...", 240000);
  practiceCharacter(".----", 240000);
  practiceCharacter(".-", 240000);
  testCore = 1;
  testTime = lastEdgeUs + (unsigned long)(6 * ditUs);
  loop1();
  drainOutput();
  assert(serialText.find("COPY OK") != std::string::npos);
  assert(serialText.find("Practice timing: dits=5 avg_us=80000 dahs=5 avg_us=240000 ratio~3.000") !=
         std::string::npos);

  serialText.clear();
  practiceCharacter("...", 304000);
  practiceCharacter(".----", 304000);
  practiceCharacter(".-", 304000);
  testCore = 1;
  testTime = lastEdgeUs + (unsigned long)(6 * ditUs);
  loop1();
  drainOutput();
  assert(serialText.find("AVG DAHS LONG") != std::string::npos);

  strcpy(practiceTarget, "VVV");
  practiceCharacter("...-", 240000);
  practiceCharacter("...-", 240000);
  practiceCharacter("...-", 240000);
  testCore = 1;
  testTime = lastEdgeUs + (unsigned long)(6 * ditUs);
  loop1();
  drainOutput();
  assert(!(keyboardEpoch & 1) && std::string(practiceAttempt) == "VVV");
  assert(serialText.find("COPY OK") != std::string::npos && reports.empty());
  assert(pixelRgb == 0x00ff00);

  strcpy(practiceTarget, "S1A");
  serialText.clear();
  decode("-...-");
  drainOutput();
  assert((practiceSession & 1) && practiceLength == 0 && !practiceFinished);
  assert(std::string(practiceTarget) != "S1A" && serialText.find("SEND CALL") != std::string::npos);
  assert(!pendingWordSpace && reports.empty());
  assert(std::find(displayText.begin(), displayText.end(),
                   std::make_pair(54, std::string("? <BT> <SK>"))) != displayText.end());

  strcpy(practiceTarget, "S1A");
  decode("...");
  assert(std::string(practiceAttempt) == "S" && pendingWordSpace);
  decode("-...-");
  drainOutput();
  assert(std::string(practiceTarget) != "S1A" && practiceLength == 0 && !practiceFinished);
  assert(practiceDitCount == 0 && practiceDahCount == 0 && !pendingWordSpace && reports.empty());
  testTime += (unsigned long)(6 * ditUs);
  processKeyUpTimeouts(testTime, (unsigned long)(6 * ditUs));
  assert(!practiceFinished);

  strcpy(practiceTarget, "S1A");
  decode("-.-.-");
  decode(".--.");
  drainOutput();
  assert(std::string(practiceTarget) == "S1A");
  assert(serialText.find("USE BT OR SK") != std::string::npos);

  decode("-.-.-");
  assert(awaitingCommandSelector);
  decode("-...-");
  drainOutput();
  assert(std::string(practiceTarget) != "S1A" && !awaitingCommandSelector && reports.empty());

  strcpy(practiceTarget, "S1A");
  strcpy(practiceAttempt, "S1A");
  practiceDitCount = 4;
  practiceDahCount = 2;
  practiceDitSum = 320000;
  practiceDahSum = 384000;
  paddleMode = true;
  serialText.clear();
  testCore = 1;
  finishPracticeAttempt(testTime);
  drainOutput();
  assert(serialText.find("COPY OK") != std::string::npos);
  assert(serialText.find("DAHS SHORT") == std::string::npos);
  assert(serialText.find("Practice timing: paddle marks are not measured") != std::string::npos);
  paddleMode = false;
  decode("...-.-");
  drainOutput();
  assert(!(practiceSession & 1) && idleScreen && !(keyboardEpoch & 1));
  decode("...-");
  decode("...-");
  decode("...-");
  drainOutput();
  assert(keyboardEpoch & 1);

  resetOnlineFixture();
  decode("-.-.-");
  decode(".--.");
  drainOutput();
  assert(!(practiceSession & 1) && (keyboardEpoch & 1));
  assert(serialText.find("<OFF>") != std::string::npos && reports.empty());

  resetFixture();
  decode("-.-.-");
  decode(".--.");
  decode("...-.-");
  drainOutput();
  assert(idleScreen && serialText.find("SEND CALL") == std::string::npos);
}

void testPracticePixel() {
  resetFixture();
  updatePixel(testTime, true);
  assert(pixelRgb == 255 && pixelOn);
  decode("-.-.-");
  decode(".--.");
  assert(practiceActive(practiceSession));
  loop1();
  assert(pixelRgb == 0 && !pixelOn);

  testTime += 2 * OFFLINE_BLINK_US;
  loop1();
  assert(pixelRgb == 0 && !pixelOn);

  lastEdgeUs = testTime;
  decode("-.-.-");
  assert(awaitingCommandSelector);
  loop1();
  assert(pixelRgb == 0 && !pixelOn);
  decode("...");
  loop1();
  assert(pixelRgb == 0 && !pixelOn);

  strcpy(practiceTarget, "S");
  strcpy(practiceAttempt, "S");
  pixelFlash = 1;
  finishPracticeAttempt(testTime);
  assert(pixelRgb == 0x00ff00);

  testTime += PRACTICE_FLASH_US;
  loop1();
  assert(pixelRgb == 0 && !pixelOn);

  strcpy(practiceAttempt, "E");
  finishPracticeAttempt(testTime);
  assert(pixelRgb == 0xff0000);
  lastEdgeUs = testTime;
  decode(".");
  loop1();
  assert(pixelRgb == 0 && !pixelOn);

  decode("...-.-");
  loop1();
  assert(!practiceActive(practiceSession) && pixelRgb == 255);
}

void testPracticePixelTiming() {
  for (bool paddle : {false, true}) {
    for (bool correct : {false, true}) {
      resetFixture();
      decode("-.-.-");
      decode(".--.");
      testRing = HIGH;
      ringCandidate = ringStable = HIGH;
      paddleMode = paddle;
      inputModeLocked = true;
      strcpy(practiceTarget, "S");
      strcpy(practiceAttempt, correct ? "S" : "E");
      pendingWordSpace = true;
      referenceActive = true;
      unsigned long start = correct ? 1000000UL : ~0UL - PRACTICE_FLASH_US / 2;
      lastEdgeUs = start - (unsigned long)(11 * ditUs);
      testTime = start;
      testMicrosStep = 1;
      loop1();
      testMicrosStep = 0;
      assert(practiceFinished && pixelRgb == (correct ? 0x00ff00 : 0xff0000));
      testTime = start + PRACTICE_FLASH_US - 1;
      loop1();
      assert(pixelRgb == (correct ? 0x00ff00 : 0xff0000));
      testTime++;
      loop1();
      assert(pixelRgb == 0 && !pixelOn);
    }
  }
}

void testPracticeRatio() {
  resetFixture();
  startPractice();
  drainOutput();
  strcpy(practiceTarget, "S1A");
  strcpy(practiceAttempt, "S1A");
  practiceDitCount = 4;
  practiceDahCount = 2;
  practiceDitSum = 320000;
  struct RatioCase {
    float dahSum;
    const char* feedback;
  };
  for (const auto& test : {
           RatioCase{384000, "AVG DAHS SHORT 2.4:1"},
           RatioCase{480000, "COPY OK 3.0:1"},
           RatioCase{608000, "AVG DAHS LONG 3.8:1"},
           RatioCase{16000000, "AVG DAHS LONG >99:1"}}) {
    practiceDahSum = test.dahSum;
    serialText.clear();
    displayTextDraws.clear();
    testCore = 1;
    finishPracticeAttempt(testTime);
    practiceDahSum = 0; // The queued result must own its measured ratio.
    drainOutput();
    assert(serialText.find(test.feedback) != std::string::npos);
    assert(std::find_if(displayTextDraws.begin(), displayTextDraws.end(),
                        [&](const DisplayTextDraw& draw) {
      return draw.x == 0 && draw.y == 44 && draw.text == test.feedback &&
             draw.x + 6 * (int)draw.text.size() <= 128;
    }) != displayTextDraws.end());
    assert(pixelRgb == 0x00ff00);
  }

  practiceDitCount = practiceDahCount = 1;
  practiceDitSum = 80000;
  practiceDahSum = 200000;
  serialText.clear();
  testCore = 1;
  finishPracticeAttempt(testTime);
  drainOutput();
  assert(serialText.find("COPY OK 2.5:1") != std::string::npos);

  for (int scenario = 0; scenario < 3; scenario++) {
    paddleMode = scenario == 0;
    practiceDahCount = scenario == 1 ? 0 : 1;
    strcpy(practiceAttempt, scenario == 2 ? "S1" : "S1A");
    serialText.clear();
    testCore = 1;
    finishPracticeAttempt(testTime);
    drainOutput();
    assert(serialText.find(scenario == 2 ? "CHECK COPY" : "COPY OK") != std::string::npos);
    assert(serialText.find(":1") == std::string::npos);
  }
}

void testPracticeDisplay() {
  resetFixture();
  testCore = 0;
  auto hasDraw = [](int x, int y, int font, int color, const char* text) {
    return std::find_if(displayTextDraws.begin(), displayTextDraws.end(),
                        [&](const DisplayTextDraw& draw) {
      return draw.x == x && draw.y == y && draw.font == font &&
             draw.color == color && draw.text == text;
    }) != displayTextDraws.end();
  };
  auto checkBounds = [] {
    for (const auto& draw : displayTextDraws) {
      int width = draw.font == u8g2_font_10x20_tf ? 10 : 6;
      int height = draw.font == u8g2_font_10x20_tf ? 20 : 10;
      assert(draw.x >= 0 && draw.x + width * (int)draw.text.size() <= 128);
      assert(draw.y >= 0 && draw.y + height <= 64);
    }
  };

  auto hasBox = [](int x, int y, int width, int height, int color) {
    return std::find_if(displayBoxDraws.begin(), displayBoxDraws.end(),
                        [&](const DisplayBoxDraw& draw) {
      return draw.x == x && draw.y == y && draw.width == width &&
             draw.height == height && draw.color == color;
    }) != displayBoxDraws.end();
  };

  displayTextDraws.clear();
  displayBoxDraws.clear();
  drawPractice("4X0OBC", "4X0O0C", "CHECK COPY", true, false);
  assert(hasDraw(34, 0, u8g2_font_10x20_tf, 1, "0"));
  assert(hasDraw(51, 0, u8g2_font_10x20_tf, 1, "O"));
  assert(hasDraw(34, 22, u8g2_font_10x20_tf, 1, "0"));
  assert(hasDraw(68, 22, u8g2_font_10x20_tf, 0, "0"));
  assert(hasBox(38, 6, 2, 3, 1));
  assert(hasBox(38, 28, 2, 3, 1));
  assert(hasBox(72, 28, 2, 3, 0));
  assert(hasBox(66, 22, 14, 20, 1));
  checkBounds();

  displayBoxDraws.clear();
  drawPractice("4X0ABC/P", "4X0ABC/P00", "CHECK COPY", true, true);
  assert(hasBox(30, 6, 2, 3, 1));
  assert(hasBox(30, 28, 2, 3, 1));
  assert(hasBox(108, 28, 2, 3, 0));

  displayTextDraws.clear();
  drawPractice("SM5ABC", "SX", "SENDING", false, false);
  assert(hasDraw(0, 0, u8g2_font_10x20_tf, 1, "S"));
  assert(hasDraw(85, 0, u8g2_font_10x20_tf, 1, "C"));
  assert(hasDraw(0, 22, u8g2_font_10x20_tf, 1, "S"));
  assert(hasDraw(17, 22, u8g2_font_10x20_tf, 0, "X"));
  assert(!hasDraw(34, 22, u8g2_font_10x20_tf, 0, "-"));
  assert(!hasDraw(0, 44, u8g2_font_6x10_tf, 1, "SENDING"));
  assert(hasDraw(0, 54, u8g2_font_6x10_tf, 1, "? <BT> <SK>"));
  assert(u8g2.font == u8g2_font_7x13_tf && u8g2.color == 1 && dirty == 0xff);
  checkBounds();

  displayTextDraws.clear();
  drawPractice("SM5ABC", "SX", "SEND CALL", false, false);
  assert(!hasDraw(0, 44, u8g2_font_6x10_tf, 1, "SEND CALL"));

  displayTextDraws.clear();
  drawPractice("SM5ABC", "SX", "CHECK COPY", true, false);
  assert(hasDraw(34, 22, u8g2_font_10x20_tf, 0, "-"));
  assert(hasDraw(85, 22, u8g2_font_10x20_tf, 0, "-"));
  assert(!hasDraw(0, 44, u8g2_font_6x10_tf, 1, "CHECK COPY"));
  checkBounds();

  displayTextDraws.clear();
  drawPractice("K1ABC", "K1ABC?X", "CHECK COPY", true, true);
  assert(hasDraw(68, 22, u8g2_font_10x20_tf, 1, "C"));
  assert(hasDraw(85, 22, u8g2_font_10x20_tf, 0, "?"));
  assert(hasDraw(102, 22, u8g2_font_10x20_tf, 0, "X"));
  assert(hasDraw(118, 22, u8g2_font_10x20_tf, 1, "+"));
  assert(hasDraw(0, 44, u8g2_font_6x10_tf, 1, "TOO LONG"));
  checkBounds();

  displayTextDraws.clear();
  drawPractice("SM5ABC", "SM5ABC", "AVG DAHS SHORT", true, false);
  assert(hasDraw(85, 22, u8g2_font_10x20_tf, 1, "C"));
  assert(hasDraw(0, 44, u8g2_font_6x10_tf, 1, "AVG DAHS SHORT"));
  checkBounds();

  displayTextDraws.clear();
  drawPractice("SM5ABC", "S?5ABC", "CHECK COPY", true, false);
  assert(hasDraw(17, 22, u8g2_font_10x20_tf, 0, "?"));
  checkBounds();

  displayTextDraws.clear();
  drawPractice("4X7ABC/P", "4X7ABC/PX", "CHECK COPY", true, false);
  assert(hasDraw(78, 0, u8g2_font_10x20_tf, 1, "/"));
  assert(hasDraw(91, 0, u8g2_font_10x20_tf, 1, "P"));
  assert(hasDraw(78, 22, u8g2_font_10x20_tf, 1, "/"));
  assert(hasDraw(91, 22, u8g2_font_10x20_tf, 1, "P"));
  assert(hasDraw(104, 22, u8g2_font_10x20_tf, 0, "X"));
  checkBounds();

  displayTextDraws.clear();
  drawPractice("SM5ABC", "SM5ABCXYZ", "CHECK COPY", true, false);
  assert(hasDraw(102, 22, u8g2_font_10x20_tf, 0, "X"));
  assert(hasDraw(118, 22, u8g2_font_10x20_tf, 1, "+"));
  checkBounds();

  resetFixture();
  decode("-.-.-");
  decode(".--.");
  drainOutput();
  strcpy(practiceTarget, "SM5ABC");
  strcpy(practiceAttempt, "SM5ABCX");
  practiceLength = 7;
  practiceOverflow = true;
  testCore = 1;
  finishPracticeAttempt(testTime);
  practiceOverflow = false;
  displayTextDraws.clear();
  serialText.clear();
  drainOutput();
  assert(hasDraw(118, 22, u8g2_font_10x20_tf, 1, "+"));
  assert(hasDraw(0, 44, u8g2_font_6x10_tf, 1, "TOO LONG"));
  assert(serialText.find("CHECK COPY") != std::string::npos);
  checkBounds();

  strcpy(practiceAttempt, "SM");
  practiceLength = 2;
  testCore = 1;
  finishPracticeAttempt(testTime);
  practiceFinished = false;
  displayTextDraws.clear();
  drainOutput();
  assert(hasDraw(34, 22, u8g2_font_10x20_tf, 0, "-"));
}

int main() {
  outputReady.store(false);
  std::thread timingSetup([] { testCore = 1; setup1(); });
  setup();
  timingSetup.join();
  assert(outputReady.load());
  assert(initializedLayout == KEYBOARD_LAYOUT);
  assert(keyboardEpoch == 0 && reports.empty() && pixelRgb == 255);
  assert(!keyOutput);
  assert(idleScreen && displayHorizontalLines == 0);
  assert(displayText.size() == 5 && displayText[0].second == "DITBOARD");
  assert(displayText[2].second == "(c) SM5SYO / Mike");
  displayText.clear();
  processOutputText("A", false, false, 0, 80000, Q_GOOD);
  assert(!idleScreen && displayHorizontalLines >= 1);
  assert(std::find_if(displayText.begin(), displayText.end(), [](const auto& text) {
    return text.first == 0 && text.second.find("OFF") == 0 && text.second.find("WPM") != std::string::npos;
  }) != displayText.end());
  assert(std::string(lines[0]) == "A");
  resetFixture();
  testCore = 0;
  drawIdle();
  displayText.clear();
  outputDropped.store(1);
  reportDroppedOutput();
  assert(!idleScreen && std::string(lines[0]) == "<OVF>");
  assert(std::find_if(displayText.begin(), displayText.end(), [](const auto& text) {
    return text.first == 0 && text.second.find("OFF") == 0;
  }) != displayText.end());
#ifdef SCREENSHOT_DUMP
  serialText.clear();
  u8g2.buffer[0] = 0xa5;
  u8g2.buffer[1023] = 0x7f;
  serialInput.push_back('S');
  serviceSerialCommands();
  assert(serialText.substr(0, 9) == "\nSCREEN\na");
  assert(serialText.substr(serialText.size() - 7) == "7f\nEND\n");
  assert(serialText.size() == 1 + 7 + 8 * 257 + 4);
#endif
  testKeyDownOutput();
  testReferenceOutput();
  testReferencePhaseContinuity();
  testWordGapRelock();
  testReferenceQuality();
  testRepeatedVAcquisition();
  testPracticePlayback();
  testPracticeCorrection();
  testPracticeTargetPrefixes();
  testPracticeExtendedCallsign();
  testPracticeDiagnostics();
  testPracticeDebugToggle();
  testPracticeSpeedTrace();
  testCallsignPractice();
  testPracticePixel();
  testPracticePixelTiming();
  testPracticeRatio();
  testPracticeDisplay();
  testMetronomeDisplay();
  testSpeed();
  testParisSpeedAcquisition();
  testCoreIsolationAndSnapshots();
  testUsbRouting();
  testGamingMode();
  testHelpCommand();
  testCommandFeedback();
  testCommandTimeout();
  testOfflineControls();
  testOfflineBlink();
  testOfflineBacklog();
  testOfflineIdleScreen();
  testDisplayBlanking();
  testCtrlMode();
  testPaddleSpeedCommands();  testToneCommands();  testPaddles();
  std::cout << "PASS: speed confidence/outliers/random tapping/3-48 WPM changes, "
               "core isolation, snapshots, reference phase continuity, USB routing, command timeout, "
               "offline controls/blink/backlog, paddles\n";
}
