// Types passed from core 1 (timing/decoding) to core 0 (USB, Serial, OLED).
// Kept in a header so they precede every Arduino IDE-generated prototype.
#pragma once

// ---- edge history for the trace: where the key really went vs. the reference ----
// One record per accepted edge; reference values are captured before mark-speed
// adaptation. The trace advances the scheduled wave from these snapshots, not
// every live-reference update.
struct Edge {
  unsigned long t;                 // accepted edge's polling timestamp (us)
  unsigned long referenceNextUs;   // already scheduled transition, unaffected by this edge
  float ditUs;                     // dit estimate recorded at this edge, before adaptation
  bool down;                       // true = key-down edge
  bool referenceHigh;              // reference level at t
  unsigned long referencePeriodUs; // scheduled half-period, retained across speed updates
};
const int EDGE_N = 32;             // more than the ~21 edges in the 21-dit trace window
const int PRACTICE_CALL_CAPACITY = 10; // eight-character target plus one extra character and terminator
const int PRACTICE_MARK_CAPACITY = 64;
const int PRACTICE_FEEDBACK_CAPACITY = 22;

struct PracticeMark {
  uint32_t durationUs;
  uint32_t gapBeforeUs;
  float ditUs;                     // decoder estimate before this mark was classified
};

enum SpeedTraceStatus : uint8_t {
  SPEED_FILLING, SPEED_NO_FIT, SPEED_NO_FIT_RETAINED, SPEED_NO_FIT_RESET,
  SPEED_CONFIRMING, SPEED_CANDIDATE_RESTART, SPEED_UPDATED, SPEED_MARK_OUTLIER
};

struct SpeedTrace {
  uint32_t markUs;
  float fitUs, candidateUs, trustedUs;
  uint8_t windowCount, inliers, dits, dahs, confirmations, freshMarks;
  SpeedTraceStatus status;
};
const int SPEED_TRACE_CAPACITY = 64;

// ---- bounded core 1 -> core 0 output, including immutable trace snapshots ----
struct OutputEvent {
  char text[8];
  bool command;
  bool trace;
  bool usb;                        // eligible when decoded; offline/control events never qualify
  bool practice;
  bool practiceFinished, practiceOverflow;
  unsigned int practiceSession;
  char practiceTarget[PRACTICE_CALL_CAPACITY], practiceAttempt[PRACTICE_CALL_CAPACITY], practiceFeedback[PRACTICE_FEEDBACK_CAPACITY];
  bool practiceDiagnostics, practicePaddle, practiceMarksTruncated;
  float practiceDitSum, practiceDahSum;
  int practiceDitCount, practiceDahCount, practiceMarkCount;
  PracticeMark practiceMarks[PRACTICE_MARK_CAPACITY];
  int speedTraceCount;
  unsigned int speedTraceOmitted;
  SpeedTrace speedTrace[SPEED_TRACE_CAPACITY];
  unsigned int keyboardEpoch;
  float ditUs, phaseErrorDits;
  unsigned long t;
  int edgeCount;
  Edge edges[EDGE_N];
};
const int OUTPUT_N = 8;            // queue capacity in events
