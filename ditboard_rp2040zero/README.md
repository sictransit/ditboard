# DitBoard (CW HID)

**A straight-key or paddle Morse USB keyboard with a "dit train" keying coach.**

DitBoard is a Morse key connected to a **Waveshare RP2040-Zero**. It gives instant feedback
(sidetone and a light), decodes what you key, and tells you **how well** you key by comparing your
timing with a steady reference beat, the *dit train*. The RP2040's native USB types decoded text and
sends navigation/editing keys as a USB keyboard ("HID"), while Serial and the OLED retain local feedback.
It **starts offline**, with a slow blue blink and no USB keystrokes. Key `VVV` in one word to go online;
key the prosign `<SK>` (`...-.-`) to go offline again.

This document describes the hardware, firmware, limitations and troubleshooting. The schematic and
firmware are in this folder:

- `ditboard_rp2040zero.ino`: the Arduino firmware entry point
- `morse_table.h`: the ordered Morse-pattern lookup table used by the firmware and help legend
- `output_types.h`: the `Edge` and `OutputEvent` types passed from core 1 to core 0
- `ditboard_rp2040zero_schematic.png`: the circuit diagram

The PNG schematic is the authoritative **as-built hardware reference**. Component references and
as-built values below follow that drawing.

---

## 1. For AI assistants and quick readers

If you are asked to modify this project, these are the facts that matter:

| Topic | Fact |
|---|---|
| Time unit | microseconds from `micros()`; `dit` is the estimated dit length in **µs**; WPM = 1,200,000 / dit |
| Core idea | a reference square wave (period = 2 dits) re-locks at each word. Down edges belong on even ticks, up edges on odd ticks. Quality = smoothed phase error against it |
| Control flow | core 1 polls the key in `loop1()` and owns decoding, sidetone and NeoPixel; core 0 owns USB, Serial and OLED in `loop()` |
| Cross-core rule | an 8-event SDK queue carries copied snapshots; an atomic keyboard session token gates HID independently of queue capacity. Never access another core's mutable decoder state or wait for queue space |
| Display rule | drawing only fills the buffer and sets `dirty` bits; core 0 sends **one 8-px page per pass**, independently of the key |
| Speed tracking | 7 of 8 raw marks must fit a common 1:3 dit/dah ratio; three confirmations need fresh windows; trusted dit changes by at most 3% per accepted mark |
| Layout invariant | text pages (0..4) and trace pages (5..7) never share a page (`TRACE_Y` = 40, a multiple of 8) |
| History | `edges[]` ring buffer (32 records) feeds the trace; cleared when a new phrase locks |
| Arduino IDE trap | generated prototypes can precede custom type declarations; keep free-function signatures primitive or provide correctly placed declarations. `edgeIdx()` returns `int` for that reason |
| Order matters | `scoreEdge()` must run **before** `dit` is adapted; the sidetone is switched **before** any slow work |
| Key input | tip = straight key or dit; ring = dah; paddle mode is detected during startup and fixed until power-off |
| USB HID | Pico SDK USB stack; Swedish keyboard layout by default; queued press/release reports, serviced without `Keyboard.write()` delays |
| Alternate input | `<CMD>` then `C` toggles between normal text output and held Ctrl output: straight key holds left Ctrl; paddle contacts directly hold their matching Ctrl keys |
| Keyboard safety gate | boot offline; `VVV` in one word enables HID, `<SK>` disables it; outside practice, the offline LED blinks blue, 1 second on / 1 second off |
| Not implemented | Wi-Fi/Bluetooth |

Do not call anything slow (I²C, `delay()`, long loops) on the key-edge path.

---

## 2. What it does

- **Sidetone:** 600 Hz by default on a magnetic buzzer while the key is down, adjustable by command. GP12 exposes accepted key-down
  status for an oscilloscope; an external LED with a series resistor is optional.
- **Reference output:** GP11 exposes the dit-train wave for an oscilloscope. HIGH is the reference
  key-down half; LOW is key-up or inactive. It works offline and online and stops after ten idle dits.
- **Decoder:** dots and dashes → characters, printed on Serial (115200 baud) and on the OLED; typed over USB only online.
  Decoded letters remain uppercase locally, but USB sends the corresponding unshifted letter key. Host Caps Lock
  and modifiers determine the resulting case; using Shift on a separate keyboard depends on the host.
- **Offline/online:** startup is offline. Three consecutive decoded `V` characters (`...-` each) in one word
  activate USB output. Another character or a word gap (over five estimated dits) resets a partial activation.
  `<SK>` (`...-.-`) takes it offline, even during command mode. The activation/deactivation signals remain
  visible locally but are never typed, and their trailing word spaces are suppressed. Ordinary `V`s type normally online.
  Sidetone, local decoding, speed tracking, quality scoring and the OLED trace remain available offline.
- **Speed tracking:** the dit length follows sustained, consistent mixed dit/dah keying, shown as WPM.
  Erratic tapping and isolated malformed marks do not directly pull the speed estimate around. In paddle
  mode the speed starts at the dit length in effect when paddles are detected (normally 15 WPM)
  and can be adjusted with `<CMD> Q` / `<CMD> S`.
- **Paddles:** holding the tip or ring contact repeats dits or dahs; squeezing both alternates them.
  A brief opposite-paddle press during an element is remembered for the next available element.
- **Keying coach:**
  - online, the board's **RGB LED (a WS2812 "NeoPixel" on GP16) blinks in the beat of the dit train**;
    its colour goes green → red with your phase error. Offline, it instead blinks blue, one second on / one second off,
  - after each character a **trace** on the OLED shows your key above a dit-train square wave,
  - the status row shows **WPM** and **Q %** (quality).
- **Callsign practice:** offline, key `<CMD> P` to generate a callsign-like exercise and receive
  copy and straight-key timing feedback. See [Callsign practice](#callsign-practice).
- **Command mode:** send `<CMD>` (`-.-.-`), followed by a selector:

  | Selector | Morse | Action |
  |---|---|---|
  | `U` / `D` | `..-` / `-..` | Up / down |
  | `L` / `R` | `.-..` / `.-.` | Left / right |
  | `H` / `E` | `....` / `.` | Home / end |
  | `X` | `-..-` | Delete |
  | `T` / `N` | `-` / `-.` | Tab / enter |
  | `C` | `-.-.` | Toggle Ctrl mode: straight-key down/up holds/releases left Ctrl; paddle contacts directly hold/release left/right Ctrl, including both when squeezed. Paddle decoding continues locally. Repeat to return to text mode. |
  | `Q` / `S` | `--.-` / `...` | Raise / lower paddle speed by 5 WPM (3-48 WPM; paddle mode only). |
  | `F` | `..-.` | Set sidetone: `F` resets to 600 Hz; append digits in the same word for 100 Hz units, e.g. `F12` sets 1200 Hz. |
  | `G` | `--.` | Toggle gaming mode, omitting automatic word spaces from USB, Serial and OLED. Starts off; persists across online/offline transitions until toggled again or restarted. Other keys and commands are unchanged. |
  | `P` | `.--.` | Start callsign practice offline; online, show `<OFF>` and sound `?`. |
  | `?` | `..--..` | Show `<HELP>` and print the firmware version, author, hardware target and Morse/command legend on Serial; also type it over USB when online, connected and in text mode. |

  Navigation and editing commands send USB keys only online; labels such as `<UP>` appear only on Serial/OLED.
  The help target is configured, not a detected board revision; its legend follows `MORSE` table order:
  letters, digits, punctuation, then prosigns and controls.

  For `F`, send any digits with normal character spacing and finish with a word gap (over five dits).
  Valid values are 2-30 units (200-3000 Hz); other values leave the pitch unchanged and
  show `<?>`. A non-digit also ends entry and is processed normally. The setting applies to sidetone,
  acknowledgements and practice playback, works online or offline, and resets on restart.

  Outside practice, the RGB LED stays steady blue while waiting for and decoding the selector or frequency, even offline.
  An accepted command sounds Morse `R` (`.-.`) at 1.5 times the current keying speed. An unknown selector
  shows `<?>` locally, sounds `?` (`..--..`) and sends no USB key. Starting to key again interrupts either
  confirmation.

  The selector must start within five estimated dits of `<CMD>`'s final key release. A timeout is silent
  and sends no word space or USB key; the next character is decoded normally. Switching offline/online
  also clears command mode.
- **Special Morse entries:** `-...-` (BT) = newline, eight dits = backspace (removes a character on the
  current display row only). Online, newline and backspace also send Enter and Backspace to the host;
  prosigns `<AR> <KN> <AS>` are shown and typed as literal text. `<SK>` is the offline control, not literal USB text.

### The display (128×64 OLED, SH1106)

At boot and when `<SK>` takes the keyboard offline, the OLED shows DitBoard, the firmware version,
attribution, the `VVV`/`<SK>` controls, and the practice command. Entering idle clears the displayed text and trace history;
the next decoded output switches to the normal layout below with fresh text and keying history.

After one minute without a display update, the OLED blanks itself to prevent burn-in and wakes automatically
the next time anything is drawn.

The status row begins with `OFF` while offline and `CW` while online. WPM and Q remain local feedback in both modes.

```
+--------------------------+
| CW 15WPM Q  87%          |  status row     (y 0..12)
| CQ CQ DE SM5SYO          |  text row 1     (18 columns, y 13..25)
| PSE K                    |  text row 2     (y 26..38)
| ####  ############       |  key bars       (y 41..51)
| ------------------------ |  key baseline   (y 52)
|     +-+   +-+   +--      |  reference high (y 55)
| |   | |   | |   |        |
| +---+ +---+ +---+        |  reference low  (y 62)
+--------------------------+
```

Status and decoded text use a larger 7x13 font. The idle screen retains its smaller font so all controls
remain visible. Two decoded-text rows leave room for the metronome's separate key and reference lanes.
After each decoded character the trace shows about 21 dits (6 px per dit at any speed). Solid bars show when
the key was down. The unfilled reference square wave falls when the key should go down and rises when it
should go up, with vertical edges joining the levels. A correctly aligned dit spans one low pulse; a dah spans
low-high-low. This display polarity does not change the active-high GP11 reference output.
Early, late, short or long key bars stand out against those reference edges. The reference
wave is blank before its first recorded edge and after a pause.

---

### Callsign practice

With the keyboard **offline**, send `<CMD>` (`-.-.-`), then `P` (`.--.`) within the usual command
window. The OLED shows a generated callsign-like target. Send it as one word and pause for more
than five estimated dits to finish the attempt. Each decoded character appears in the same large type
directly below its target character. Zeros have a centered dot to distinguish them from `O`.
Inverted characters indicate extra characters; after the
attempt finishes, inverted `-` marks missing characters. A `+` indicates additional decoded
characters beyond the display or attempt buffer. The compact `? <BT> <SK>` reminder shows
the available controls. The RGB LED flashes green for a correct copy and red for `CHECK COPY` when an attempt
finishes. The display also shows:

- `TOO LONG` if the attempt exceeds the buffer;
- `AVG DAHS SHORT` or `AVG DAHS LONG` for a correct straight-key attempt whose average dah-to-dit
  ratio is below 2.65 or above 3.5, respectively; or
- `COPY OK` for a correct attempt without that timing indication. This does not guarantee perfect timing.

For a correct straight-key attempt containing at least one dit and one dah, the result also shows
the average dah-to-dit ratio, rounded to one decimal (for example, `COPY OK 3.0:1`).
The ideal ratio is 3:1. Ratios above the display range are shown as `>99:1`.
Paddle attempts do not show a ratio.

Serial continues to report `CHECK COPY` when the decoded attempt does not match.
Detailed practice diagnostics are off by default. Send `D` in the Serial monitor to toggle them
on or off; the firmware confirms the new state. This command works in either keyboard or practice
mode, but only practice attempts produce diagnostic reports. With diagnostics enabled, each
completed attempt reports dit and dah counts and average durations in
microseconds, their approximate ratio, and each recorded mark's duration, classification,
preceding key-up-to-key-down gap, pre-classification dit estimate, threshold and approximate WPM.
A mark is a dah when its duration is greater than the threshold. Measurements cover accepted
characters in the attempt; an automatic correction clears them. The diagnostic records up to 64
marks and reports truncation; averages still include every mark. Paddle attempts report that timing
is not measured. Diagnostics use the existing bounded output queue, so an overflow can lose an
attempt's report.

#### Reading the debug report

All durations are in microseconds (`1,000 µs = 1 ms`).

- `dits` / `dahs` and `avg_us` give the mark counts and average durations for the current attempt.
  `ratio` is average dah divided by average dit; ideal Morse timing is about 3:1.
- Each numbered timing mark has its key-down duration (`mark_us`), the key-up-to-key-down pause
  before it (`gap_before_us`), and the dit estimate used to classify it (`dit_est_us`). A duration
  over `threshold_us` (twice that estimate) is classified as a dah. `wpm` is calculated from that
  dit estimate. The estimate is captured before processing the mark, so it can differ from the
  updated speed shown in the tracker trace.
- `Speed tracking: marks=... omitted=...` summarizes the tracker decisions shown. The trace is
  limited to 64 rows; `omitted` counts marks not represented in those rows, including marks already
  in the rolling window when tracing starts. Those marks can still affect the tracker.
- Each speed row describes the new `mark_us` and the rolling `window` (up to eight marks).
  `fit_us` is the dit length of the selected fit; on a `no_fit` result it is the closest rejected
  trial, chosen by inlier count and then error. `inliers` is how many marks match that trial, and
  `dits` / `dahs` count how those inliers were interpreted. A valid fit needs at least seven
  inliers, including at least two dits and two dahs.
- `candidate_us` is the candidate being confirmed, `confirmations` is progress toward the required
  three fits, and `fresh` counts new marks since the last confirmation. `trusted_us` is the current
  dit estimate after handling this mark. Decision labels mean: `filling` (window not full),
  `confirming` (collecting confirmations), `candidate_changed` (candidate changed enough to restart
  confirmation), `accepted` (the current mark supported a trusted-speed update), and
  `new_mark_outlier` (a fit was confirmed but this mark was too far from it to update speed).
  `no_fit_confidence_retained` means the window did not form a new fit but still agrees with the
  existing candidate; `no_fit_confidence_reset` means it disagreed and cleared confirmations;
  plain `no_fit` means there was no fit and no confidence to reset.

The speed trace covers straight-key marks fed to the tracker while debug is enabled, including
commands and corrected attempts. Gaps do not feed the speed tracker. Turning debug on or entering
practice can leave earlier marks in its rolling window; their count is reported as omitted.

Timing feedback requires at least four dits and two dahs and compares the attempt's measured mean
mark lengths; it is not the phase-based Q score. It is an indication, not a diagnosis of individual
marks. Paddle-generated marks are not judged. The decoder still uses the current speed estimate, so
an unfamiliar initial speed can result in incorrect decoding.

If a decoded character differs from the target at that position, the buzzer immediately plays the
correct character at the current keying speed and clears the attempt and its timing measurements.
Start again from the beginning of the same target. An extra character after the target has no
corresponding correction and is reported as `CHECK COPY` when the attempt finishes.

Send `?` (`..--..`) to hear the current target through the buzzer at the current keying speed,
after a pause of seven dits from when `?` is decoded. This clears the attempt and its timing
measurements, but keeps the target. Keying again interrupts either playback and starts a fresh
attempt. Send the same target again to retry, or use `<BT>` (`-...-`) to
discard the attempt and generate the next target. Outside practice, `<BT>` retains its normal newline
behavior. `<SK>` exits to the offline idle screen. USB typing stays disabled throughout practice and
`VVV` is treated as an attempt, not an activation sequence. Other commands are unavailable during
practice; set paddle speed before entering. A gap over five dits ends an attempt, including a partial
one, and backspace is not an edit operation in this mode.

Targets combine a prefix (`SM`, `K`, `G`, `DL`, `VK`, `JA`, `F`, `I`, `EA`, `PA`, `ON`, `OH`,
`LA`, `OZ`, `SP`, `VE`, `ZL`, `PY`, `4X`, or `9A`), a digit, and three random letters. About
one in ten targets also has a `/P`, `/M`, or `/` plus a random digit suffix. They are practice
examples, not validated or guaranteed unassigned callsigns. No callsign list, progress, or settings
are saved. Practice snapshots use the existing bounded output queue; if it overflows, the normal
`<OVF>`/Serial warning applies and a display update can be lost.

---

## 3. Hardware overview

![Schematic](ditboard_rp2040zero_schematic.png)

| Block | What | Notes |
|---|---|---|
| U1 | Waveshare RP2040-Zero | dual-core RP2040, 264 kB RAM, 2 MB flash, USB-C, WS2812 RGB LED on GP16; CPU clock follows the selected board-menu setting |
| U2 | OLED, 128×64, SH1106, I²C | powered from the 3V3 pad |
| J1 | 3.5 mm stereo jack | tip = key / dit, ring = dah, sleeve = GND |
| BZ1 | KY-006 magnetic buzzer | coil measured 15.2 Ω, rated 1.5-15 V |
| Q1, R1, R2, R3, D1 | buzzer driver | see §6 |
| R4, R5, C3, C4 | jack input protection | see §5 |
| C1, C2, C5 | decoupling | see §7 |

### Pin reference

| Function | RP2040-Zero pad | Notes |
|---|---|---|
| Key / dit paddle (jack tip) | GP14 | internal pull-up, LOW = closed |
| Dah paddle (jack ring) | GP13 | internal pull-up, LOW = closed |
| Buzzer drive | GP15 | `tone()` square wave into the transistor base |
| OLED SDA / SCL | GP4 / GP5 | I²C0, the Arduino-Pico default pair |
| Quality indicator | GP16 | the onboard WS2812; no wiring |
| Accepted key-down output | GP12 (TP1) | `KEY_DOWN_PIN`: HIGH = down, LOW = up; optional external LED with series resistor |
| Dit-train reference output | GP11 (TP2) | `DIT_TRAIN_PIN`: HIGH = reference down, LOW = up or inactive; scope ground to GND |
| 3.3 V | 3V3 pad | OLED supply |
| 5 V | 5V pad | buzzer supply (USB 5 V) |

### Parts list

| Ref | Value | Role |
|---|---|---|
| R1 | 1 kΩ | base resistor of Q1 |
| R2 | 100 kΩ | base pull-down of Q1 |
| R3 | 68 Ω, ½ W | buzzer current / volume |
| R4, R5 | 330 Ω | series protection of the tip and ring inputs |
| C1 | 10 µF | bulk on the 3.3 V rail near the board |
| C2 | 47 µF | bulk on the 5 V rail near the buzzer |
| C3, C4 | 10 nF | filter on the tip and ring inputs |
| C5 | 100 nF | decoupling at the OLED supply |
| Q1 | BC337 | NPN switch for the buzzer |
| D1 | 1N4148 | flyback diode across the buzzer coil |

---

## 4. The stereo jack: key and paddles on the same socket

| Plug in the jack | Tip | Ring | Sleeve |
|---|---|---|---|
| **Mono plug**, classic straight key | key | shorted to sleeve by the plug body (ring reads LOW) | GND |
| **Stereo plug**, paddles | dit paddle | dah paddle | common (GND) |

- Each input goes to its GPIO through 330 Ω (R4/R5), with 10 nF (C3/C4) to GND. Both inputs use
  internal pull-ups; the key or paddle connects the contact to the sleeve (GND) when closed.
- Connect the key or paddles before powering the board. Do not insert or change plugs while powered:
  inserting a mono plug after an open ring has been observed can look like a dah-paddle press.
- A mono plug grounds the ring continuously. To detect paddles, the firmware must first see the ring
  open, then see it close: send the first three dits of the startup `V` on the tip and its dah on the ring.
  Before that first dah the tip is read as a straight key, so tap those initial dits individually.
  If the dah paddle is held at power-up, release it before sending the startup sequence.
- The first ring closure selects paddles; otherwise the first successful `VVV` locks in straight-key
  mode. The selection persists through `<SK>` and subsequent activations. Power off before changing
  key type. Paddle speed starts at the detected dit length and can be adjusted with `<CMD> Q` / `<CMD> S`.

---

## 5. Jack input protection

**R4 + C3 and R5 + C4** (330 Ω in series, 10 nF to GND on each jack input) protect the pins from static
through a handled cable and filter RF pick-up from a nearby transmitter. With the internal pull-up
(tens of kΩ), 10 nF gives a time constant of a few hundred microseconds. This is small relative to
a dit, but is not zero and can affect the observed edge timing. Debouncing is done in software (§9.2).

---

## 6. The buzzer stage

The buzzer is magnetic, with a coil measuring 15.2 Ω. Q1 switches the coil from GP15; see the schematic
for the circuit.

| Part | Value | Why |
|---|---|---|
| Q1 | BC337 | NPN low-side switch |
| R1 | 1 kΩ | base current of about (3.3 V - 0.75 V) / 1 kΩ = 2.5 mA, within the pin's default 4 mA |
| R2 | 100 kΩ | keeps Q1 off while the GPIO floats during reset and boot |
| D1 | 1N4148 | absorbs the coil's voltage spike when Q1 turns off |
| R3 | 68 Ω as built, ½ W | sets the volume and limits the coil current |

- **Why 5 V:** the buzzer is rated 1.5-15 V, so 5 V is well inside its range, and taking the supply from the 5 V
  pad keeps the coil's current pulses off the small 3.3 V regulator that feeds the RP2040 and the OLED. The 5 V
  comes straight from USB, so the board must be powered over USB.
- **Currents (estimates, 5 V, saturated transistor, Vce about 0.2-0.3 V):** with R3 = 68 Ω the coil gets roughly
  57 mA at full voltage, and about half that on average at 600 Hz. R3 dissipates up to about 0.25 W
  while the transistor is on; the fitted part is rated ½ W.
- **Idle level of GP15 must be LOW.** A HIGH level would energise the coil continuously. R2 covers reset and boot;
  during normal running `noTone()` should leave the pin LOW. Measure GP15 with a meter when the key is up; if it
  is not 0 V, add `digitalWrite(BUZZER, LOW)` after `noTone()` in the sketch.

---

## 7. Supply and decoupling

- **C5 (100 nF) at the OLED** and **C1 (10 µF) on the 3.3 V rail** supply fast current spikes and
  cover slower swings, respectively.
- **C2 (47 µF)** on the 5 V rail near the buzzer smooths its current pulses.
- The RGB LED is on the board and needs no external supply wiring.

---

## 8. Software setup

1. Arduino IDE with the Arduino-Pico core by Earle F. Philhower, III (add the board index URL
   `https://github.com/earlephilhower/arduino-pico/releases/download/global/package_rp2040_index.json` under
   *Preferences > Additional boards manager URLs*, then install **Raspberry Pi Pico/RP2040/RP2350**).
2. Board: **Waveshare RP2040 Zero**.
3. **Tools > USB Stack > Pico SDK**. The core's built-in **Keyboard** library is used; do not select
   Adafruit TinyUSB or No USB.
4. Libraries: **U8g2** and **Adafruit NeoPixel**.
5. First upload: hold **BOOT** while plugging in the USB-C cable. Use a data cable; a charge-only cable makes the
   board power up but never show up.
6. Serial monitor at 115200 for the text stream (the baud rate is not used by native USB).
7. Match the host keyboard layout to `KEYBOARD_LAYOUT` in the sketch. It defaults to
   `KeyboardLayout_sv_SE` (Swedish); for a US host layout, change it to `KeyboardLayout_en_US` and
   upload the sketch again. The setting affects USB output, not Serial or OLED text. Open a blank text
   editor and focus it before going online: decoded input goes to the focused application, including Enter
   and editing commands.
8. The LED initially blinks blue. Key `VVV` without word gaps to enable USB keystrokes; key `<SK>` (`...-.-`) to disable them.

USB output uses a 32-key queue on core 0 and sends at most one press or release report per loop pass, only when
the endpoint is ready. The USB keyboard interface still enumerates at startup; offline mode gates keystrokes,
not device enumeration. Releases are serviced even while the Morse key is down.
The help text is fed into this queue incrementally. A later decoded input interrupts the remaining help text
(already queued keys still finish); going offline or disconnecting discards pending help and queued keys.
Every offline/online transition invalidates queued USB keys and events from older keyboard sessions.
Offline events and the mode-control signals cannot become USB input after activation. A USB key already
pressed is released as soon as the endpoint is ready, including while offline.
Keys are dropped if USB is unmounted when core 0 processes the output event; pending USB keys are
cleared when core 0 observes a disconnect. The separate cross-core event queue is not cleared by
disconnects, so an eligible event still waiting there can be typed after reconnection if its online session
has not changed. A USB disconnect alone does not change mode; restarting the board always returns offline.
Queue overflow and dropped keys are reported on Serial; Serial/OLED decoding continues independently.

The sketch folder must be named like the file: `ditboard_rp2040zero\ditboard_rp2040zero.ino`. Do not keep another
`.ino` file in the same folder: the IDE builds every `.ino` in a folder together, and duplicate definitions give
"redefinition" errors.

---

## 9. How the firmware works

### 9.1 Architecture

```
 key (GP14) ---> Core 1: setup1() / loop1()
                 key polling and microsecond timestamps
                 sidetone, optional LED, NeoPixel
                 decoding, phase quality, trusted speed
                 character/word timeouts, VVV/SK mode controls
                            |
                 bounded queue: copied output events
                 text/command + WPM/Q + edge snapshot + session/USB eligibility
                            |
                 Core 0: setup() / loop()
                 Serial and session-gated USB keyboard output
                 OLED text/status/trace rendering
                 one display page per pass
```

Each core owns its mutable state and peripherals. Core 0 initializes the output queue and display, then
publishes an atomic ready flag before core 1 starts key polling. `core1_separate_stack = true` retains
an 8 KB stack on each core. The SDK queue copies events under its short internal lock; neither core
holds that lock during peripheral operations. Core 1 uses `queue_try_add()`, never a blocking enqueue.

The queue holds eight output events. If core 0 falls behind, core 1 keeps timing and decoding; dropped
events are counted atomically, reported on Serial, and marked `<OVF>` on the OLED (not typed over USB).
Trace rendering uses the event's captured timestamp and copied edges, not the decoder's newer state.
Core 1 also publishes an atomic session token on each offline/online transition (odd = online, even = offline).
Core 0 drops pending USB keys on token changes and only sends eligible events from the current online session.
This keeps shutdown effective even if its display event is dropped, and prevents stale output from an earlier
online session leaking through a rapid offline/online cycle.
Globals, the Morse table, queue storage and core stacks are initialized at start-up.

### 9.2 Debounce

After an accepted edge, further changes are ignored until more than `DEBOUNCE_US` (3 ms) has elapsed.
Outside that lockout, a change is accepted and timestamped when polled, without an additional settling delay.
A level change during the lockout is accepted later only if the new level is still present; a short pulse
can be missed. Contact bounce lasting longer than the lockout can produce stray edges. If you see stray
`E` or `I` characters, raise the constant to about 5 ms before adding hardware.

#### Scope outputs

TP1 (GP12) provides a 3.3 V logic output: HIGH for an accepted
straight-key mark or a generated paddle mark, LOW for key-up. It works online and offline and stays
LOW during command acknowledgement tones. The output latch is set LOW before enabling the pin as
an output at startup; before firmware initialization the pad is not driven. Set `KEY_DOWN_PIN` to `-1`
to disable it, or choose another unused GPIO if GP12 is occupied in your build.

The marker switches at the start of `handleKeyPress()` / `handleKeyRelease()`, before
`tone()` / `noTone()`, phase scoring, speed adaptation or NeoPixel updates. It follows the firmware's
accepted/generated state, not raw contact bounce. The recorded edge timestamp is sampled earlier
in the polling pass, so this is a physical acceptance marker, not an exact reproduction of `micros()`.

For a four-channel capture, use:

| Channel | Probe point | What to compare |
|---|---|---|
| CH1 | GP14, MCU side of R4/C3 | filtered key input; falling edge = contact closed |
| CH2 | TP1 (GP12) | accepted key state; rising edge = key-down |
| CH3 | GP16 | WS2812 data bursts at 800 kbit/s, not a simple LED-on waveform |
| CH4 | GP15, MCU side of R3 | buzzer drive (600 Hz by default); includes command acknowledgement tones |

Use high-impedance x10 probes and connect all probe grounds only to board GND / jack sleeve.
Check earth-referenced scope and USB grounding first; do not connect a transmitter keying voltage
to these GPIOs. Compare GP14 falling/rising edges with TP1 (GP12) rising/falling edges, respectively,
and measure delay and jitter across repeated presses and releases, both online and offline.
In paddle mode TP1 (GP12) shows generated marks, not paddle-contact duration.
To inspect the input filter separately, move CH3 from GP16 to the jack tip before R4.
GP16 bursts include colour refreshes, so burst occurrence alone does not indicate a light transition;
use WS2812 decoding or an optical sensor to measure actual LED behaviour.

### 9.3 Decoding

- For a straight key, a mark longer than 2 dits is a dah, otherwise a dit (midpoint of 1 and 3).
  Paddles instead generate marks of one or three dits, separated by at least one dit.
- Dots and dashes accumulate in `morseSymbol[]` (max 15 elements; extras are dropped silently). The truncated
  15-element pattern has no entry in the current Morse table, so an overlong character decodes as `?`.
- **Character end:** gap longer than 2.5 dits → look up the pattern in the Morse table (unknown → `?`).
- **Word end:** gap longer than 5 dits → emit a space (midpoint of 3 and 7), except in gaming mode.
  Practice still uses the gap to finish an attempt.
- **Speed:** starts at 80 ms (15 WPM), with a trusted dit length clamped to 25-400 ms (48-3 WPM).
  **Only straight-key marks** feed the estimate; see the confidence rules below. Paddle speed does not
  adapt automatically; adjust it with `<CMD> Q` / `<CMD> S`.
- After `<CMD>` the next decoded non-`<CMD>` item normally selects a command; only its first character is used,
  so other prosigns map to `<?>`. `<SK>` always takes the keyboard offline instead. Another `<CMD>` rearms
  command mode. A gap longer than five estimated dits after `<CMD>`'s final release cancels it if no
  selector has started, even when the next polling pass accepts a key-down edge. Once started within
  that window, the selector can finish normally. Command mode suppresses word spaces, including on
  expiry; an offline/online mode transition also clears it.

#### Confidence-based speed adaptation

The last eight raw mark lengths are fitted independently of the decoder's current dit/dah classification.
Each mark supplies a trial dit length, either directly (dit) or divided by three (dah). Trials are first centred
using normalized marks within 30%, so the trial can lie between the dit and dah clusters rather than at one
cluster's edge. The final acceptance tolerance remains 15%. At least seven normalized
marks must match a trial within 15%, with at least two matching dits and two matching dahs.
The fit with most matches wins, breaking ties by lowest total relative error; its mean normalized
inlier duration becomes the candidate. A candidate must remain within 10% across three
confirmations, with eight fresh marks between confirmations: acquisition needs at least 24 marks.

Once confirmed, each new matching mark moves the trusted dit 20% towards the candidate, capped
at a 3% change in dit length per update. A window lacking enough mixed marks cannot confirm or update
speed, but retains existing confirmation if at least seven marks match the candidate. An outlier does
not update speed; inconsistent windows discard confidence without changing the trusted speed.
The quality score does not gate adaptation, so a genuine speed change can still be acquired even when
it initially scores poorly.

Speed evidence and the trusted speed persist across idle gaps, so acquisition can continue over
multiple short transmissions. Gaps never supply speed samples. After a long pause, existing evidence
can initially influence the estimate; inconsistent new marks discard confidence. Repeated single-length
marks are ambiguous (slow dits or faster dahs) and cannot establish a new speed.

### 9.4 The dit train (keying quality)

The idea: imagine a sine wave whose period is two dits. The key should go **down** when the wave goes negative
and **up** when it goes positive again. A dit lasts half a period; a dah one and a half periods.

Count ideal timing in *ticks* (one tick = one dit). Successive expected edges are an odd number of ticks apart:

```
tick:        0   1   2   3   4   5   6   7
reference:   #   .   #   .   #   .   #   .      # = "negative": key SHOULD be down
key  "A":    #   .   #   #   #   .
             dit gap dah-------
edges:       D0  U1  D2          U5              D = down edge, U = up edge
```

In ideal timing, marks are 1 or 3 ticks and gaps are 1, 3 or 7 ticks (all odd), so expected down edges
fall on even ticks and expected up edges on odd ticks.

**Scoring an edge** (`scoreEdge`):

1. expected time = nearest matching-polarity transition of the actual running reference
   (a rising transition for key-down, falling for key-up)
2. phase error `e` = (actual − expected) / scheduled half-period, clipped to ±1 dit (+ = late)
3. quality `qErr` = running average of |e| (0.8 old + 0.2 new)

The reference does not chase key edges within a word. It locks to the first key-down and re-locks
on the first key-down after a gap longer than five dits, the same threshold used for word spaces.
That edge and the word gap are not scored; the smoothed quality carries over to the next word.
Accepted speed changes affect only newly scheduled half-periods; the next scheduled transition is
never moved for a speed change. GP11, the online RGB LED, quality scoring and OLED reference
snapshots use this same clock.

Drifting ahead or behind lowers Q until timing aligns again or the next word resets the phase. Q measures
phase alignment, not whether an element or gap had the right number of dits: errors of a whole reference
period (two dits) are indistinguishable. Speed acquisition is independent of Q, and may initially score poorly.

In paddle mode, generated marks and automatic one-dit gaps are not scored as operator errors.
Generated edges do not re-anchor the reference except after a word gap; manually timed gaps within a word
are still scored, so Q can fall for uneven spacing even though generated mark lengths are ideal.

After a pause longer than `PAUSE_DITS` (10 dits), the reference stops and quality resets as before.

**Quality display:** `qErr` ≤ 0.10 dit is "good" (green, Q 100 %), ≥ 0.40 dit is "bad" (red, Q 0 %), linear in
between.

### 9.5 The RGB LED

Offline outside practice, the LED blinks **blue for one second, then off for one second**, independent of
keying, quality and reference timeouts. It does not show quality colours until `VVV` activates the keyboard.
`<SK>` immediately restarts the offline blink with blue on.

During callsign practice, the LED stays off except when an attempt finishes: it flashes **green** for
0.6 s if the copy matches the target (including the average-dah timing warnings) or **red** for `CHECK COPY`,
then turns off; decoding the first character of a new attempt, `<BT>`, or `?` cancels the flash. Practice
takes precedence over the offline blink and the command-selector colour.

Online, while the reference is running, the LED is lit while the wave is "negative" (the key should be down)
and dark while it is "positive": a blink at the dit rate, locked to your own keying. Its colour is the quality
colour. Ten dits after the last key-up the reference stops and quality resets; the LED then stays off online,
but continues its independent blue blink offline outside practice.

NeoPixel output runs on core 1. The installed library uses RP2040 PIO and briefly masks that core's
interrupts while feeding it; `show()` can also wait for the LED's latch interval. Calls are avoided unless
the on/off state changes or the colour needs refreshing. These costs are library-dependent and unmeasured.
The brightness is capped at 40 of 255. The tested board uses `NEO_RGB` byte order.
If another board has red and green swapped, change `NEO_RGB` to `NEO_GRB`.

TP2 (GP11) outputs the same reference independently of the RGB LED and online state. It goes HIGH on the
reference's key-down half, LOW on the key-up half, and remains LOW before the first key-down and after
the reference stops. Scope it against TP1 (GP12) to compare the reference with accepted keying. Its transitions
are polled on core 1, not hardware-timed; timing jitter and the overhead have not been measured on hardware.

### 9.6 The OLED

The display is driven in **full-buffer** mode, but sent in pieces:

- Drawing functions only change the RAM buffer and mark 8-pixel *pages* dirty.
- `serviceDisplay()` sends the lowest dirty page (128 bytes, roughly 3 ms at 400 kHz) and is called **once per
  core 0 loop pass**, even while the key is down. Core 1 continues polling independently.
- The text area (pages 0..4) and the trace (pages 5..7) never share a page.
- To prevent OLED burn-in, the display is powered off (`setPowerSave(1)`) after `DISPLAY_BLANK_MS` (1 minute) with
  nothing drawn. Every draw marks pages dirty through `markPages()`, which wakes it, so blanking never changes
  behaviour or hides new output.

Trace rendering (`renderTrace`) walks the 128 pixel columns left to right. Each column maps to a time (6 px per
dit, window ending when the character was flushed). The reference wave advances the stored segment that
applies at that time, using its scheduled transition, level, half-period and dit estimate;
the key bars use the stored real edge times. Segments take effect at the accepted key edge, never retroactively.
Mark-release records are captured before speed adaptation; the trace does not record every subsequent
live-reference speed update between edges.

---

## 10. Tunable constants

| Constant | Default | Effect |
|---|---|---|
| `DEFAULT_TONE_HZ` | 600 | initial and reset sidetone pitch |
| `DEBOUNCE_US` | 3000 | straight-key edge lockout / paddle contact stability time; raise for bouncy keys |
| `Q_GOOD` / `Q_BAD` | 0.10 / 0.40 | phase error (dits) mapped to green / red |
| `PAUSE_DITS` | 10 | idle time after which the reference stops and re-locks |
| `dit` start value | 80000 µs | initial speed assumption (15 WPM) |
| `dit` clamp | 25-400 ms | speed range 48-3 WPM |
| `SPEED_WINDOW` / `SPEED_INLIERS` | 8 / 7 | recent marks / minimum matching marks, including two dits and two dahs |
| `SPEED_CONFIRM` | 3 | confirmations, separated by a fresh window of marks |
| `SPEED_TOLERANCE` / `SPEED_CANDIDATE_TOLERANCE` | 0.15 / 0.10 | mark-fit / candidate consistency tolerance |
| `SPEED_GAIN` / `SPEED_MAX_STEP` | 0.20 / 0.03 | candidate smoothing / maximum dit change per matching mark |
| `OUTPUT_N` | 8 | copied output events queued between cores |
| `OFFLINE_BLINK_US` | 1000000 | each on/off interval of the offline blue blink |
| thresholds in code | 2 / 2.5 / 5 dits | dit-dah, end of character, end of word |
| `PX_PER_DIT` | 6 | trace time scale |
| `ROWS`, `TRACE_Y`, `KEY_Y/H`, `REF_Y/H` | 2, 40, 41/11, 55/8 | display geometry (keep `TRACE_Y` a multiple of 8) |
| `DISPLAY_BLANK_MS` | 60000 | OLED is powered off after this long with nothing drawn; any draw wakes it |
| `setBrightness` | 40 | RGB LED brightness (0-255) |
| `KEY_DOWN_PIN` | 12 | accepted key-down scope output; `-1` disables it |
| `DIT_TRAIN_PIN` | 11 | dit-train reference scope output; `-1` disables it |
| `DISPLAY_FONT`, `CHAR_W`, `ROW_H` | 7x13, 7, 13 | text and status geometry; change together |
| `STATUS_H` | `ROW_H` (13) | status row height |

---

## 11. Known limitations and things to know

- **Paddle speed:** starts at the detected dit length and changes only by command. Initial startup dits
  are read as straight-key marks until the first ring closure.
- **Timing jitter:** USB and I2C run on the other core and do not directly stall key polling. Core 1 still
  has local processing costs (speed fitting, feedback and short queue copies), and both cores share memory/flash
  resources. Interrupt capture could further reduce timestamp jitter; actual timing needs hardware measurement.
- **Library costs:** the installed `tone()`/`noTone()` implementation allocates/frees tone state and claims/releases
  PIO resources when starting/stopping. NeoPixel output can wait for its latch interval. Core 1 is not a
  hard-real-time loop, and host mocks do not exercise these library costs.
- **No hardware floating point:** the RP2040 does float maths in software. Speed fitting on core 1 and
  trace rendering on core 0 both use floating-point calculations; their runtime has not been measured.
- **Start-up assumption:** 15 WPM until the estimate adapts; the first characters at very different speeds can be
  misclassified.
- **Speed ambiguity:** acquiring a new speed requires sustained mixed dit/dah marks. Repeated single-length
  marks cannot disambiguate speed. Random input that genuinely mimics consistent Morse timing is indistinguishable
  from intentional keying; confidence rules reduce false acquisition, not eliminate that fundamental ambiguity.
- **Unusual spacing** (e.g. Farnsworth) can show up as phase error within a word; gaps over five dits
  re-lock the phase instead.
- **USB keyboard:** Swedish layout by default; a mismatched host layout can change punctuation. Input is sent to
  whichever application has focus while online. Host behavior may vary across systems and applications.
- **Safety gate, not authentication:** `VVV` is a public activation sequence, not a password. Input that decodes
  as three Vs can activate it. Check Serial/OLED decoding if activation fails at an unfamiliar speed.
- **Overflow:** elements beyond the first 15 are dropped silently; the resulting pattern decodes as `?`.
- **Output backlog:** the eight-event cross-core queue can overflow if output is stalled. Timing continues,
  but lost text/commands cannot be recovered; check the Serial warning and OLED `<OVF>` marker.
- `micros()` wraps after ~71 minutes. Unsigned subtraction handles normal elapsed intervals across a wrap;
  signed reference/trace comparisons assume the compared times are less than about 35.8 minutes apart.
- **Display speed:** the I²C clock is 400 kHz (about 3 ms per page). Many SH1106 modules accept 1 MHz (about 1 ms):
  try `u8g2.setBusClock(1000000)` and see whether the display stays clean.
- **Prototypes:** see the Arduino IDE note in §1.
- **Power:** the board must be powered over USB (the buzzer takes the 5 V pad).

### Troubleshooting

| Symptom | Check |
|---|---|
| Board never appears for upload | charge-only USB cable; hold BOOT while plugging in |
| No USB keyboard output | key VVV in one word to go online; select Pico SDK USB stack, use a data cable, focus a text editor |
| LED keeps blinking blue after VVV | check Serial/OLED shows three Vs, with no intervening character or word gap |
| Wrong punctuation over USB | match the host layout to `KEYBOARD_LAYOUT` in the sketch |
| Display blank or garbled | if idle for a minute, it is only blanked and wakes on the next output; otherwise SDA/SCL wires, SH1106 vs SSD1306 constructor, that `Wire.setSDA/SCL` run before `u8g2.begin()` |
| Display shifted by two pixels | wrong controller type (SSD1306 module) |
| Stray `E` / `I` characters | raise `DEBOUNCE_US` to ~5000 |
| No sidetone | transistor pinout, buzzer polarity and diode direction, 5 V wire, R3/R2 values |
| Buzzer always on or warm | GP15 not idling LOW (see §6), Q1 pinout wrong |
| RGB LED red and green swapped | change `NEO_RGB` to `NEO_GRB` for that board |
| RGB LED too bright or hidden | brightness constant and LED visibility |
| First characters wrong at the start | speed estimate has not adapted yet (starts at 15 WPM) |
| Speed does not follow repeated dits/dahs | send mixed marks consistently; acquisition needs at least 24 marks |
| `<OVF>` appears on the OLED | output core fell behind; some text/commands were dropped |

### Host regression tests

GitHub Actions runs the host firmware and OLED-dump tests on pull requests and pushes to `main`.
It also compiles the sketch for the Waveshare RP2040 Zero using the Pico SDK USB stack. The workflow
pins its Arduino CLI, board core and library versions in `.github/workflows/ci.yml`.

Run `powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tests\run-tests.ps1` from the sketch folder.
The execution policy override applies only to that process. The runner uses Visual Studio C++ build tools
or an available `cl.exe`/`g++.exe`, compiles the actual sketch against test-only peripheral/queue mocks,
and removes its temporary build files.

Tests cover fresh speed confirmations, bounded updates, long holds, random tapping, 3-48 WPM changes,
and acquisition from three normally spaced `PARIS` words at 13 WPM from the 15 WPM startup speed.
They also cover startup synchronization, core ownership, delayed/overflowing snapshots and USB
text/command routing, paddle startup detection, held and squeezed contacts, element memory, fixed speed,
spacing scores, word-gap phase re-locking, command expiry at word gaps, in-progress selectors, rearming and timer wrap,
boot-offline behavior, VVV reset rules, SK precedence, exact blue blink intervals,
pending-key release and session invalidation during queue overflow or rapid reactivation.
Callsign-practice tests cover offline entry, retries, timing feedback, `VVV` isolation and exit.
Reference tests reproduce the scope's short-pulse sequence, check steady half-periods across timer wrap,
and verify that GP11, the online RGB LED and OLED reference snapshots agree.
Mocks do not validate physical timing, SDK queue contention or host USB enumeration.

### OLED screenshots

Add `#define SCREENSHOT_DUMP` at the top of the sketch (it is off by default). Sending `S` over Serial
then prints the frame buffer as hex, and `python tools/oled_dump.py COM5 screen.png 4` (needs `pyserial`)
saves it as a pixel-exact PNG scaled 4×. A dump saved to a file can be converted with `-` as the port
and the file on stdin. The dump pauses core 0's normal output processing while it is sent, so capture
when not keying. Rebuild without the define for normal use.

---

## 12. Next steps

- **Interrupt-driven edge timestamps** if measured local polling jitter needs further improvement.
- **Tuning on the real hardware:** `Q_GOOD`, `Q_BAD`, `DEBOUNCE_US`, and the readability of the compact
  trace.
- **Optional:** markers at each real edge showing how early or late it was; a metronome-style audible beat;
  persistent settings.

---

## 13. Files

| File | Contents |
|---|---|
| `ditboard_rp2040zero.ino` | firmware: decoder/speed/feedback on core 1; queued USB/Serial/display output on core 0 |
| `command_table.h` | command selectors, key mappings and help metadata |
| `morse_table.h` | Morse patterns and their decoded text |
| `output_types.h` | edge history and output event types shared between cores |
| `tests\firmware_tests.cpp` / `tests\run-tests.ps1` | host regressions and Windows C++ test runner |
| `ditboard_rp2040zero_schematic.png` | as-built circuit diagram and parts list |
| `README.md` | this document |
