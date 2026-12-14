// Host tests for the client's watchdog start, startWatchdog() in the client sketch: once the
// watchdog runs, the Notecard library kicks it before and right after each of its requests,
// answered or not, so that a request the Notecard answers late does not leave the rest of the
// pass of loop() without a kick. See README.md.
#include <chrono>
#include <cstdio>
#include <vector>

#include <Arduino.h>

// The sketch as it is built for the Opta (mbed), with the watchdog.
#define ARDUINO_OPTA 1
#define TANKALARM_WATCHDOG_AVAILABLE 1

#include <notecard_kick_common.inc>  // WATCHDOG_TIMEOUT_SECONDS, from TankAlarm_Common.h

static const unsigned long WATCHDOG_MS = WATCHDOG_TIMEOUT_SECONDS * 1000UL;

// ---- The watchdog, as mbed's behaves on the Opta ----
// It restarts the client once WATCHDOG_MS pass with no kick (the test keeps the longest time
// without one). mbed's kick() does not ask whether the watchdog was started: on the Opta a kick
// before the start refreshes a handle that only the start fills in, so the test counts those.
struct Watchdog {
  bool startAnswers = true;  // what start() answers
  bool running = false;
  uint32_t timeoutMs = 0;
  unsigned long lastKick = 0;
  unsigned long longestGap = 0;
  int kicks = 0;
  int kicksBeforeStart = 0;
  std::vector<unsigned long> kickTimes;
};
static Watchdog gWatchdog;

class MbedWatchdogHelper {
 public:
  bool start(uint32_t timeoutMs) {
    if (!gWatchdog.startAnswers) return false;
    gWatchdog.running = true;
    gWatchdog.timeoutMs = timeoutMs;
    gWatchdog.lastKick = hostMillis;
    return true;
  }
  void kick() {
    if (!gWatchdog.running) {
      ++gWatchdog.kicksBeforeStart;
      return;
    }
    ++gWatchdog.kicks;
    gWatchdog.kickTimes.push_back(hostMillis);
    gWatchdog.lastKick = hostMillis;
  }
};
static MbedWatchdogHelper mbedWatchdog;

// Time passes in the client.
static void pass(unsigned long ms) {
  hostMillis += ms;
  if (gWatchdog.running && hostMillis - gWatchdog.lastKick > gWatchdog.longestGap) {
    gWatchdog.longestGap = hostMillis - gWatchdog.lastKick;
  }
}

namespace rtos {
namespace ThisThread {
static void sleep_for(std::chrono::milliseconds ms) { pass(static_cast<unsigned long>(ms.count())); }
}  // namespace ThisThread
}  // namespace rtos

// ---- The Notecard library, as far as the kick goes ----
// note-c (in note-arduino 1.8.5: _noteTransactionShouldLock() in n_request.c) calls the Notecard
// lock hook before a transaction's first I/O and the unlock hook as its last step, on every path
// out of it: an answer, an error answer, no answer after its six tries, a command that wants no
// answer. NoteReset() and note-c's own hook setters lock and unlock as well.
typedef void (*mutexFn)(void);
class Notecard {
 public:
  void setFnNoteMutex(mutexFn lockFn, mutexFn unlockFn) {
    lock = lockFn;
    unlock = unlockFn;
    ++sets;
  }
  mutexFn lock = nullptr;
  mutexFn unlock = nullptr;
  int sets = 0;
};

#include <notecard_kick_lifted.inc>

// One request to the Notecard (any of the sketch's or the Common library's) that takes ms from
// its start to its end.
static void request(unsigned long ms) {
  if (notecard.lock) notecard.lock();
  pass(ms);
  if (notecard.unlock) notecard.unlock();
}

static int gChecks = 0;
static int gFailures = 0;
static const char *gCase = "";

#define CHECK(cond)                                                                  \
  do {                                                                               \
    ++gChecks;                                                                       \
    if (!(cond)) {                                                                   \
      ++gFailures;                                                                   \
      std::printf("%s:%d: [%s] CHECK failed: %s\n", __FILE__, __LINE__, gCase, #cond); \
    }                                                                                \
  } while (0)

#define CHECK_EQ(a, b)                                                                     \
  do {                                                                                     \
    ++gChecks;                                                                             \
    const unsigned long checkA = static_cast<unsigned long>(a);                            \
    const unsigned long checkB = static_cast<unsigned long>(b);                            \
    if (checkA != checkB) {                                                                \
      ++gFailures;                                                                         \
      std::printf("%s:%d: [%s] CHECK_EQ failed: %s is %lu, %s is %lu\n", __FILE__, __LINE__, \
                  gCase, #a, checkA, #b, checkB);                                          \
    }                                                                                      \
  } while (0)

static void reset(const char *name) {
  gCase = name;
  gWatchdog = Watchdog();
  notecard = Notecard();
  Serial.printed.clear();
  hostMillis = 1000;
}

// setup() makes its first requests before the watchdog starts (initializeNotecard() and others):
// they kick nothing. The start sets the kick as the Notecard library's lock and unlock, and from
// then on a request kicks at both of its ends.
static void testNoKickBeforeTheStart() {
  reset("no kick before the start");
  request(2000);
  CHECK_EQ(notecard.sets, 0);
  CHECK_EQ(gWatchdog.kicksBeforeStart, 0);
  startWatchdog();
  CHECK(gWatchdog.running);
  CHECK_EQ(gWatchdog.timeoutMs, WATCHDOG_MS);
  CHECK(Serial.printed == "Mbed Watchdog enabled: 30 seconds\n");
  CHECK_EQ(notecard.sets, 1);
  CHECK(notecard.lock == dfuKickWatchdog);
  CHECK(notecard.unlock == dfuKickWatchdog);
  CHECK_EQ(gWatchdog.kicks, 0);
  request(500);
  CHECK_EQ(gWatchdog.kicks, 2);
  CHECK_EQ(gWatchdog.kicksBeforeStart, 0);
}

// A start that fails sets no kick: the watchdog does not run, and a kick would refresh a handle
// that the start did not fill in.
static void testFailedStartSetsNoKick() {
  reset("failed start");
  gWatchdog.startAnswers = false;
  startWatchdog();
  CHECK(!gWatchdog.running);
  CHECK(Serial.printed == "Warning: Watchdog initialization failed\n");
  CHECK_EQ(notecard.sets, 0);
  request(500);
  CHECK_EQ(gWatchdog.kicksBeforeStart, 0);
  CHECK_EQ(gWatchdog.kicks, 0);
}

// A request answered after 29 s is kicked at its start and right at its end.
static void testRequestKickedAtBothEnds() {
  reset("kicked at both ends");
  startWatchdog();
  pass(4000);
  const unsigned long start = hostMillis;
  request(29000);
  CHECK_EQ(gWatchdog.kicks, 2);
  CHECK_EQ(gWatchdog.kickTimes.size(), 2);
  if (gWatchdog.kickTimes.size() == 2) {
    CHECK_EQ(gWatchdog.kickTimes[0], start);
    CHECK_EQ(gWatchdog.kickTimes[1], start + 29000);
  }
  CHECK_EQ(gWatchdog.longestGap, 29000);
}

// A pass of loop() kicks at its start. Near its end a note goes out, kicked right before its
// request as publishNote() does, and the Notecard answers after 29 s (the library waits up to
// 30 s a try). The pass then sleeps for its power state's time in safeSleep(), whose first kick
// comes after the first piece of the sleep (at most 15 s), and the next pass kicks at its start.
// Kicked only before the request, the watchdog would go 29 s plus that piece without a kick:
// 34 s in ECO, 44 s in LOW_POWER and CRITICAL_HIBERNATE.
static void lateAnswerThenSleep(const char *name, unsigned long sleepMs) {
  reset(name);
  startWatchdog();
  dfuKickWatchdog();  // loop()'s kick at the start of the pass
  pass(300);
  dfuKickWatchdog();  // publishNote()'s kick right before its request
  request(29000);
  safeSleep(sleepMs);
  dfuKickWatchdog();  // the next pass's kick
  CHECK_EQ(gWatchdog.longestGap, 29000);
  CHECK(gWatchdog.longestGap < WATCHDOG_MS);
  CHECK_EQ(gWatchdog.kicksBeforeStart, 0);
}

static void testLateAnswerThenSleep() {
  lateAnswerThenSleep("late answer, NORMAL", POWER_NORMAL_SLEEP_MS);
  lateAnswerThenSleep("late answer, ECO", POWER_ECO_SLEEP_MS);
  lateAnswerThenSleep("late answer, LOW_POWER", POWER_LOW_SLEEP_MS);
  lateAnswerThenSleep("late answer, CRITICAL_HIBERNATE", POWER_CRITICAL_SLEEP_MS);
}

// Most requests have no kick of their own right before them. One that comes 10 s into the pass
// (after its sensor reads) and is answered after 25 s: kicked only at the pass's start, the
// watchdog would go 35 s without a kick.
static void testRequestAfterOtherWork() {
  reset("request after other work");
  startWatchdog();
  dfuKickWatchdog();
  pass(10000);
  request(25000);
  safeSleep(POWER_ECO_SLEEP_MS);
  dfuKickWatchdog();
  CHECK_EQ(gWatchdog.longestGap, 25000);
}

// Two requests in a row, each answered after 20 s (a health check's, then a poll's).
static void testTwoSlowRequestsInARow() {
  reset("two slow requests");
  startWatchdog();
  dfuKickWatchdog();
  request(20000);
  request(20000);
  safeSleep(POWER_LOW_SLEEP_MS);
  dfuKickWatchdog();
  CHECK_EQ(gWatchdog.longestGap, 20000);
}

// A Notecard that does not answer at all: note-c tries six times inside the one call (189 s in
// all, measured with note-c 1.8.5 and a Notecard that never answers), and no kick reaches the
// watchdog there, so it restarts the client during the call, as it did before. Kicked as the
// call starts, the watchdog has its whole 30 seconds before then.
static void testNoAnswerStillRestarts() {
  reset("no answer");
  startWatchdog();
  dfuKickWatchdog();
  pass(10000);
  const unsigned long start = hostMillis;
  request(189384);
  CHECK(gWatchdog.longestGap >= WATCHDOG_MS);
  CHECK_EQ(gWatchdog.kicks, 3);
  if (gWatchdog.kickTimes.size() == 3) CHECK_EQ(gWatchdog.kickTimes[1], start);
}

// safeSleep() kicks after each piece of a long sleep, 15 s at most.
static void testSafeSleepKicksEachPiece() {
  reset("safeSleep pieces");
  startWatchdog();
  dfuKickWatchdog();
  safeSleep(POWER_CRITICAL_SLEEP_MS);
  CHECK_EQ(gWatchdog.longestGap, WATCHDOG_MS / 2);
  CHECK_EQ(gWatchdog.kicks, 1 + POWER_CRITICAL_SLEEP_MS / (WATCHDOG_MS / 2));
}

int main() {
  testNoKickBeforeTheStart();
  testFailedStartSetsNoKick();
  testRequestKickedAtBothEnds();
  testLateAnswerThenSleep();
  testRequestAfterOtherWork();
  testTwoSlowRequestsInARow();
  testNoAnswerStillRestarts();
  testSafeSleepKicksEachPiece();
  std::printf("notecard_kick: %d checks, %d failed\n", gChecks, gFailures);
  return gFailures ? 1 : 0;
}
