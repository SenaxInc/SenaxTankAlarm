// Host tests for TankAlarm-112025-Common/src/TankAlarm_PanelDay.h.
//
// Build and run: make -C tests/host/panel_day test ARDUINOJSON_DIR=/path/to/ArduinoJson/src
//
// The days the tests feed are made by dayOf(): a poll a minute, a battery at 12.8 V at night and
// 13.6 V by day, and a panel that follows the profile given. The figures for whole days on the
// server (829 minutes of sun on a clear summer day, 266 for a panel that drops out from 10:30 to
// 16:30, 638 under heavy overcast) are those of the day simulation in the proposal.

#include <fcntl.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <map>
#include <string>
#include <vector>

#include <ArduinoJson.h>

// The JSON documents that the header makes, and those of these tests, take their memory from a
// heap that can be made to run out, as on a board whose memory is used up: after heapLeft(n), n
// more allocations work and the next ones fail. Giving a block back, and making one smaller,
// always work.
struct TestHeap : ArduinoJson::Allocator {
  long left = -1;          // allocations that still work; -1: every one does
  long failing = -1;       // once those are used up: this many fail, then all work again; -1: all fail
  unsigned long made = 0;  // allocations that worked
  std::map<uintptr_t, size_t> sizes;  // of the blocks given out, by address

  bool take() {
    if (left != 0) {
      if (left > 0) {
        --left;
      }
      ++made;
      return true;
    }
    if (failing > 0 && --failing == 0) {
      left = -1;
    }
    return false;
  }
  void *allocate(size_t n) override {
    if (!take()) {
      return nullptr;
    }
    void *p = malloc(n);
    if (p != nullptr) {
      sizes[(uintptr_t)p] = n;
    }
    return p;
  }
  void deallocate(void *p) override {
    sizes.erase((uintptr_t)p);
    free(p);
  }
  void *reallocate(void *p, size_t n) override {
    const uintptr_t key = (uintptr_t)p;
    const std::map<uintptr_t, size_t>::const_iterator held = sizes.find(key);
    const size_t was = held != sizes.end() ? held->second : 0;
    if (n > was && !take()) {
      return nullptr;
    }
    void *q = realloc(p, n);
    if (q != nullptr || n == 0) {
      sizes.erase(key);
    }
    if (q != nullptr) {
      sizes[(uintptr_t)q] = n;
    }
    return q;
  }
};
static TestHeap gHeap;

class TestJsonDocument : public ArduinoJson::JsonDocument {
 public:
  TestJsonDocument() : ArduinoJson::JsonDocument(&gHeap) {}
};
#define JsonDocument TestJsonDocument

// After `works` more allocations the heap is used up (-1: never). It then stays so, or with
// `fails` given, that many allocations fail and it has memory again.
static void heapLeft(long works, long fails = -1) {
  gHeap.left = works;
  gHeap.failing = fails;
}

#include "TankAlarm_PanelDay.h"

using namespace panelday;

static unsigned long gChecks = 0;
static unsigned long gFailures = 0;

#define CHECK(cond)                                                    \
  do {                                                                 \
    ++gChecks;                                                         \
    if (!(cond)) {                                                     \
      ++gFailures;                                                     \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
    }                                                                  \
  } while (0)

#define CHECK_TEXT(got, want)                                                          \
  do {                                                                                 \
    ++gChecks;                                                                         \
    if (strcmp((got), (want)) != 0) {                                                  \
      ++gFailures;                                                                     \
      printf("FAIL %s:%d:\n  got  \"%s\"\n  want \"%s\"\n", __FILE__, __LINE__, (got), (want)); \
    }                                                                                  \
  } while (0)

static bool near(double a, double b, double eps) { return fabs(a - b) <= eps; }

static const uint32_t kMinuteMs = 60000UL;
static const uint32_t kHourSec = 3600UL;
static const uint32_t kDaySec = 86400UL;

// The client's settings with the panel's label alone, as the server had them before the battery's.
static Settings labelOnly(uint16_t labelW) {
  Settings s;
  memset(&s, 0, sizeof(s));
  s.labelW = labelW;
  return s;
}

// ---------------------------------------------------------------------------------------------
// Feeding polls
// ---------------------------------------------------------------------------------------------

static Sample sampleOf(float batteryV, float panelV, float chargeA) {
  Sample s;
  s.batteryVolts = batteryV;
  s.panelVolts = panelV;
  s.chargeAmps = chargeA;
  return s;
}

static const Sample kNight = {12.8f, 0.0f, 0.03f};
static const Sample kSun = {13.6f, 18.5f, 2.4f};
static const Sample kDead = {12.6f, 0.2f, 0.0f};

// A clock and a watch, with the events the polls gave.
struct Rig {
  Watch watch;
  uint32_t nowMs;
  unsigned dark;
  unsigned stillDark;
  unsigned back;
  Change last;  // the last change with an event

  explicit Rig(uint32_t startMs = 1000UL) : nowMs(startMs), dark(0), stillDark(0), back(0) {
    memset(&last, 0, sizeof(last));
  }

  Change poll(const Sample &s) {
    const Change change = watch.addPoll(nowMs, s);
    if (change.event == EVENT_DARK) ++dark;
    if (change.event == EVENT_STILL_DARK) ++stillDark;
    if (change.event == EVENT_BACK) ++back;
    if (change.event != EVENT_NONE) last = change;
    return change;
  }

  // The first poll after a start, which stands for no time.
  void start(const Sample &s) { poll(s); }

  // `minutes` polls a minute apart, each standing for the minute before it.
  void run(const Sample &s, uint32_t minutes) {
    for (uint32_t i = 0; i < minutes; ++i) {
      nowMs += kMinuteMs;
      poll(s);
    }
  }

  // One poll, `ms` after the one before.
  Change after(uint32_t ms, const Sample &s) {
    nowMs += ms;
    return poll(s);
  }

  // `polls` polls, each `ms` after the one before.
  void every(uint32_t ms, const Sample &s, uint32_t polls) {
    for (uint32_t i = 0; i < polls; ++i) {
      after(ms, s);
    }
  }

  unsigned events() const { return dark + stillDark + back; }
};

// What the panel does over a day, by the minute of it (0 is the daily report, at night).
typedef Sample (*Profile)(uint32_t minute);

// Night until 7 hours in, sun for 10 hours, night again: 600 minutes of sun.
static Sample healthyDay(uint32_t minute) { return minute >= 420 && minute < 1020 ? kSun : kNight; }
static Sample deadDay(uint32_t) { return kDead; }
// The panel's connection opens from 3.5 hours into the sun for 6 hours: 240 minutes of sun.
static Sample droppingDay(uint32_t minute) {
  if (minute >= 630 && minute < 990) return kDead;
  return healthyDay(minute);
}

static void runDay(Rig &rig, Profile profile) {
  for (uint32_t minute = 0; minute < 1440; ++minute) {
    rig.nowMs += kMinuteMs;
    rig.poll(profile(minute));
  }
}

// ---------------------------------------------------------------------------------------------
// The sun test
// ---------------------------------------------------------------------------------------------

static void testSunTest() {
  // The margin.
  CHECK(sunOn(13.6f, 12.6f, 0.0f));
  CHECK(!sunOn(13.59f, 12.6f, 0.0f));
  CHECK(sunOn(18.5f, 13.6f, 0.0f));
  // The current.
  CHECK(sunOn(0.0f, 12.6f, 0.2f));
  CHECK(!sunOn(0.0f, 12.6f, 0.19f));
  // An MPPT charging from a hot panel holds it close to the battery: 14.0 V against 13.5 V, 4 A.
  CHECK(sunOn(14.0f, 13.5f, 4.0f));
  CHECK(!sunOn(14.0f, 13.5f, 0.05f));
  // Night, as the bench captured it.
  CHECK(!sunOn(0.0f, 12.23f, 0.03f));
  // A panel with half its cells stays under the battery, in the cold too.
  CHECK(!sunOn(10.4f, 12.6f, 0.0f));
  CHECK(!sunOn(12.35f, 11.6f, 0.0f));
  // A 24 V system.
  CHECK(sunOn(36.0f, 26.4f, 0.0f));
  CHECK(!sunOn(27.0f, 26.4f, 0.0f));
  // A reading that is not a number was not taken, and shows no sun: the other one decides.
  CHECK(!sunOn(NAN, 12.6f, 0.0f));
  CHECK(!sunOn(18.0f, NAN, 0.0f));
  CHECK(!sunOn(0.0f, 12.6f, NAN));
  CHECK(sunOn(NAN, 12.6f, 0.2f));   // without a panel voltage: by the current
  CHECK(!sunOn(NAN, 12.6f, 0.19f));
  CHECK(sunOn(13.6f, 12.6f, NAN));  // without a current: by the voltage
  CHECK(!sunOn(13.59f, 12.6f, NAN));
  CHECK(!sunOn(NAN, 12.6f, NAN));
  CHECK(sunOn(18.0f, NAN, 0.2f));   // without a battery voltage there is no margin to pass
  // An infinite one is no reading either, whichever way it points.
  CHECK(!sunOn(INFINITY, 12.6f, 0.0f));
  CHECK(!sunOn(-INFINITY, 12.6f, 0.0f));
  CHECK(!sunOn(0.0f, 12.6f, INFINITY));
  CHECK(!sunOn(18.0f, -INFINITY, 0.0f));
  CHECK(!sunOn(18.0f, INFINITY, 0.0f));
  CHECK(sunOn(INFINITY, 12.6f, 0.2f));
  CHECK(sunOn(13.6f, 12.6f, -INFINITY));
}

// ---------------------------------------------------------------------------------------------
// The watch: time
// ---------------------------------------------------------------------------------------------

static void testFirstPollStandsForNoTime() {
  Rig rig(5000000UL);
  rig.start(kSun);
  CHECK(rig.watch.today().seenSec == 0);
  CHECK(rig.watch.today().sunSec == 0);
  // ... but its readings count.
  CHECK(near(rig.watch.today().panelMaxV, 18.5, 1e-4));
  CHECK(near(rig.watch.today().bestW, 13.6 * 2.4, 1e-3));
  rig.run(kSun, 1);
  CHECK(rig.watch.today().seenSec == 60);
  CHECK(rig.watch.today().sunSec == 60);
  // Whenever it comes: also a minute after the client started, when the time since its start is
  // one that a poll could stand for.
  Rig early(60000UL);
  early.start(kSun);
  CHECK(early.watch.today().seenSec == 0);
  CHECK(early.watch.today().sunSec == 0);
  CHECK(early.watch.darkSec() == 0);
  early.run(kSun, 1);
  CHECK(early.watch.today().seenSec == 60);
}

static void testEmptyDay() {
  // A day with nothing in it: no time, and no reading either.
  Day day;
  memset(&day, 0, sizeof(day));
  CHECK(empty(day));
  day.seenSec = 1;
  CHECK(!empty(day));
  day.seenSec = 0;
  day.sunSec = 1;
  CHECK(!empty(day));
  day.sunSec = 0;
  day.panelMaxV = 0.1f;
  CHECK(!empty(day));
  day.panelMaxV = 0.0f;
  day.bestW = 0.1f;
  CHECK(!empty(day));
  day.bestW = 0.0f;
  CHECK(empty(day));
  // A watch starts with one. Its first poll stands for no time and leaves its readings in the
  // day: from then on the day is under way, which the client goes by while its charger is not
  // polled, and for a flash copy that reads only after a daily report (finishPanelDay(),
  // panelDayReady()).
  Rig rig;
  CHECK(empty(rig.watch.today()));
  rig.start(kSun);
  CHECK(rig.watch.today().seenSec == 0 && rig.watch.today().sunSec == 0);
  CHECK(!empty(rig.watch.today()));
  // The day's end leaves the next one with nothing in it.
  rig.run(kSun, 5);
  CHECK(!empty(rig.watch.today()));
  rig.watch.finishDay(rig.nowMs);
  CHECK(empty(rig.watch.today()));
}

static void testStepCap() {
  // A poll stands for the time since the poll before it, up to 15 minutes ...
  Rig rig;
  rig.start(kNight);
  rig.after(STEP_CAP_MS, kNight);
  CHECK(rig.watch.today().seenSec == 900);
  CHECK(rig.watch.darkSec() == 900);
  // ... and for no time when it comes later than that: the link was down, and what the panel did
  // meanwhile is not known. Its readings count, as those of the first poll after a start do, and
  // the sun it shows counts as a second of sun (testSunAtPollsThatStandForNoTime()).
  rig.after(STEP_CAP_MS + 1, kSun);
  CHECK(rig.watch.today().seenSec == 900);
  CHECK(rig.watch.today().sunSec == 1);
  CHECK(rig.watch.darkSec() == 900);
  CHECK(near(rig.watch.today().panelMaxV, 18.5, 1e-4));
  CHECK(near(rig.watch.today().bestW, 13.6 * 2.4, 1e-3));
  // The poll after it stands for its own minute again.
  rig.run(kSun, 1);
  CHECK(rig.watch.today().seenSec == 960);
  CHECK(rig.watch.today().sunSec == 61);
  // Two hours without a poll are no different.
  rig.after(2UL * 3600000UL, kSun);
  CHECK(rig.watch.today().seenSec == 960);
  CHECK(rig.watch.today().sunSec == 62);
  CHECK(rig.events() == 0);

  // With a poll every hour, a poll stands for up to three and a half. Polls come a little more
  // than an hour apart, so one that failed between two leaves them a little more than two hours
  // apart, and two that failed a little more than three: both still count whole.
  Rig hourly;
  hourly.watch.setPollInterval(3600000UL);
  hourly.start(kNight);
  hourly.after(3600000UL, kNight);
  CHECK(hourly.watch.today().seenSec == 3600);
  hourly.after(2UL * 3600000UL + 250UL, kNight);  // one poll failed
  CHECK(hourly.watch.today().seenSec == 3 * 3600);
  hourly.after(3UL * 3600000UL + 500UL, kNight);  // two polls failed
  CHECK(hourly.watch.today().seenSec == 6 * 3600);
  hourly.after(12600000UL, kNight);               // three and a half hours to the millisecond
  CHECK(hourly.watch.today().seenSec == 6 * 3600 + 12600);
  hourly.after(12600001UL, kNight);               // a millisecond more
  CHECK(hourly.watch.today().seenSec == 6 * 3600 + 12600);
  hourly.after(4UL * 3600000UL + 750UL, kNight);  // three polls failed
  CHECK(hourly.watch.today().seenSec == 6 * 3600 + 12600);
  hourly.after(5UL * 3600000UL, kNight);
  CHECK(hourly.watch.today().seenSec == 6 * 3600 + 12600);
  CHECK(hourly.watch.darkSec() == 6 * 3600 + 12600);
  // After a gap the polls count again, from whole seconds: the 750 ms that were left over before
  // it went with the time that is not known. Three steps with 250 ms over leave 750 ms, which is
  // no second yet (with the old 750 ms it would be one), and the fourth makes it.
  hourly.after(3600250UL, kNight);
  CHECK(hourly.watch.today().seenSec == 7 * 3600 + 12600);
  hourly.after(3600250UL, kNight);
  hourly.after(3600250UL, kNight);
  CHECK(hourly.watch.today().seenSec == 9 * 3600 + 12600);
  hourly.after(3600250UL, kNight);
  CHECK(hourly.watch.today().seenSec == 10 * 3600 + 12600 + 1);

  // A short interval leaves the 15 minutes where they are.
  Rig quick;
  quick.watch.setPollInterval(10000UL);
  quick.start(kNight);
  quick.after(STEP_CAP_MS, kNight);
  CHECK(quick.watch.today().seenSec == 900);
  quick.after(STEP_CAP_MS + 1, kNight);
  CHECK(quick.watch.today().seenSec == 900);
  // So does one of 4 minutes, of which three and a half are 14 minutes.
  Rig four;
  four.watch.setPollInterval(240000UL);
  four.start(kNight);
  four.after(900000UL, kNight);
  CHECK(four.watch.today().seenSec == 900);
  four.after(900001UL, kNight);
  CHECK(four.watch.today().seenSec == 900);
  // At 5 minutes it is 17.5 minutes: the time between the polls of a client in
  // CRITICAL_HIBERNATE, whose polls come 907 seconds apart when two between them failed.
  Rig five;
  five.watch.setPollInterval(300000UL);
  five.start(kNight);
  five.after(907500UL, kNight);
  CHECK(five.watch.today().seenSec == 907);
  five.after(1050000UL, kNight);
  CHECK(five.watch.today().seenSec == 907 + 1050);
  five.after(1050001UL, kNight);
  CHECK(five.watch.today().seenSec == 907 + 1050);
  five.after(1207500UL, kNight);                  // three failed
  CHECK(five.watch.today().seenSec == 907 + 1050);
  // Half a millisecond of it is dropped: 300,001 ms gives 1,050,003.
  Rig odd;
  odd.watch.setPollInterval(300001UL);
  odd.start(kNight);
  odd.after(1050003UL, kNight);
  CHECK(odd.watch.today().seenSec == 1050);
  odd.after(1050004UL, kNight);
  CHECK(odd.watch.today().seenSec == 1050);
  // The interval can be made longer and shorter again.
  odd.watch.setPollInterval(3600000UL);
  odd.after(12600000UL, kNight);
  CHECK(odd.watch.today().seenSec == 1050 + 12600);
  odd.watch.setPollInterval(60000UL);
  odd.after(900001UL, kNight);
  CHECK(odd.watch.today().seenSec == 1050 + 12600);
  odd.after(900000UL, kNight);
  CHECK(odd.watch.today().seenSec == 1050 + 12600 + 900);
  // A client says how far apart its polls come before every poll, also when that has not
  // changed (notePanelPoll()). That is no stop, and nothing starts over with it: what is left
  // over of a second is kept, the time without steady sun adds up to the alarm, and a run of
  // sun runs on to steady sun.
  Rig asClient;
  asClient.start(kNight);
  for (int poll = 0; poll < 4; ++poll) {
    asClient.watch.setPollInterval(kMinuteMs);
    asClient.after(60500UL, kNight);
  }
  CHECK(asClient.watch.today().seenSec == 242);  // four times 60.5 s
  for (int poll = 0; poll < 26 * 60; ++poll) {
    asClient.watch.setPollInterval(kMinuteMs);
    asClient.after(kMinuteMs, kDead);
  }
  CHECK(asClient.dark == 1 && asClient.watch.alert() && asClient.watch.darkSec() == 242 + 26 * kHourSec);
  for (int poll = 0; poll < 10; ++poll) {
    asClient.watch.setPollInterval(kMinuteMs);
    asClient.after(kMinuteMs, kSun);
  }
  CHECK(asClient.back == 0 && asClient.watch.alert());
  asClient.watch.setPollInterval(kMinuteMs);
  asClient.after(kMinuteMs, kSun);  // ten minutes after the run's first poll
  CHECK(asClient.back == 1 && !asClient.watch.alert());
  // What the client says can also be another spacing than at the poll before, with no stop: it
  // names the spacing of its power state, or how far apart its last tries at a poll came where
  // that is more (panelPollSpacingMs()), and both change while the polls go on. Nothing starts
  // over with that either. Here the battery recovers as the sun
  // comes back: the run's first two polls are the last of those that came 5 minutes apart, the
  // polls after them come a minute apart, and the sun is steady 10 minutes after the run's first
  // poll: the 5 minutes that the run had before the change count, and so does the half second
  // that was left over then.
  Rig shifts;
  shifts.start(kNight);
  for (int poll = 0; poll < 26 * 12; ++poll) {
    shifts.watch.setPollInterval(300000UL);
    shifts.after(300000UL, kDead);
  }
  CHECK(shifts.dark == 1 && shifts.watch.alert() && shifts.watch.darkSec() == 26 * kHourSec);
  shifts.watch.setPollInterval(300000UL);
  shifts.after(300500UL, kSun);  // the run's first poll: 300 s, and half a second left over
  shifts.watch.setPollInterval(300000UL);
  shifts.after(300000UL, kSun);  // 5 minutes of the run
  shifts.watch.setPollInterval(kMinuteMs);
  shifts.after(60500UL, kSun);   // 61 s, with what was left over: 6 minutes and a second
  for (int poll = 0; poll < 3; ++poll) {
    shifts.watch.setPollInterval(kMinuteMs);
    shifts.after(kMinuteMs, kSun);
  }
  CHECK(shifts.back == 0 && shifts.watch.alert());  // 9 minutes and a second of the run
  shifts.watch.setPollInterval(kMinuteMs);
  shifts.after(kMinuteMs, kSun);
  CHECK(shifts.back == 1 && !shifts.watch.alert());
  CHECK(shifts.last.darkSec == 26 * kHourSec + 300 + 300 + 61 + 4 * 60);
  // The other way, into the slower state: polls a minute apart, then one 5 minutes later, which
  // makes steady sun with the 6 minutes that the run had before the change.
  Rig slows;
  slows.start(kNight);
  for (int poll = 0; poll < 26 * 60; ++poll) {
    slows.watch.setPollInterval(kMinuteMs);
    slows.after(kMinuteMs, kDead);
  }
  CHECK(slows.dark == 1 && slows.watch.alert());
  for (int poll = 0; poll < 7; ++poll) {
    slows.watch.setPollInterval(kMinuteMs);
    slows.after(kMinuteMs, kSun);  // the run's first poll, and 6 minutes of it
  }
  CHECK(slows.back == 0 && slows.watch.alert());
  slows.watch.setPollInterval(300000UL);
  slows.after(300000UL, kSun);     // 11 minutes
  CHECK(slows.back == 1 && !slows.watch.alert());
  CHECK(slows.last.darkSec == 26 * kHourSec + 7 * 60 + 300);
  // What is left over of a second goes into the slower state too: half a second before the
  // change, and a poll 300.5 s after it.
  Rig carries;
  carries.start(kNight);
  carries.watch.setPollInterval(kMinuteMs);
  carries.after(60500UL, kNight);
  CHECK(carries.watch.today().seenSec == 60);
  carries.watch.setPollInterval(300000UL);
  carries.after(300500UL, kNight);
  CHECK(carries.watch.today().seenSec == 60 + 301);

  // A huge interval does not wrap: the longest step there is counts whole.
  Rig huge;
  huge.watch.setPollInterval(0xFFFFFFFFUL);
  huge.start(kNight);
  huge.after(3600000UL, kNight);
  CHECK(huge.watch.today().seenSec == 3600);
  huge.after(0xFFFFFFFFUL, kNight);
  CHECK(huge.watch.today().seenSec == 3600 + 4294967);
  Rig half;
  half.watch.setPollInterval(0x80000000UL);  // three and a half times this is more than 2^32
  half.start(kNight);
  half.nowMs += 3600000UL;
  half.poll(kNight);
  CHECK(half.watch.today().seenSec == 3600);
  // With such a cap a step of nearly 2^32 ms and what was left over do not wrap.
  half.nowMs += 999UL;
  half.poll(kNight);
  half.nowMs += 0xFFFFFFFFUL;
  half.poll(kNight);
  CHECK(half.watch.today().seenSec == 3600 + 4294968);
  // Under that, three and a half times the interval is not cut short by 32 bits on the way to
  // it: 2^30 ms gives 3.5 x 2^30 ms.
  Rig quarter;
  quarter.watch.setPollInterval(0x40000000UL);
  quarter.start(kNight);
  quarter.after(0xE0000000UL, kNight);
  CHECK(quarter.watch.today().seenSec == 3758096);
  quarter.after(0xE0000001UL, kNight);
  CHECK(quarter.watch.today().seenSec == 3758096);
}

static void testMillisWrap() {
  Rig rig(0xFFFFFFFFUL - 90000UL);
  rig.start(kSun);
  rig.run(kSun, 5);  // millis() wraps during these
  CHECK(rig.nowMs < 1000000UL);
  CHECK(rig.watch.today().seenSec == 300);
  CHECK(rig.watch.today().sunSec == 300);
}

// A run of sun begun 5 minutes before an outage of 2^32 ms and 5 minutes more, with no daily
// report in it (a client in CRITICAL_HIBERNATE sends none): millis() wraps in that time, so the
// next good poll comes 5 minutes after the last one by the clock. The tries in the outage let
// the last poll go (Watch::tried()), so that poll is the first after a gap: it stands for no
// time, and does not carry on the run of sun, which one poll with sun would otherwise have made
// steady sun, ending the alarm. The tries are polls that failed, which the client tells of
// (way 0), or polls that the watch passes over for want of a reading (way 1), which addPoll()
// takes for tries itself.
static void testTriesAcrossTheWrap() {
  for (int way = 0; way < 2; ++way) {
    Rig rig;
    rig.start(kNight);
    for (int poll = 0; poll < 26 * 12; ++poll) {
      rig.watch.setPollInterval(300000UL);
      rig.after(300000UL, kDead);
    }
    CHECK(rig.dark == 1 && rig.watch.alert());
    rig.after(300000UL, kSun);  // a run of sun begins ...
    rig.after(300000UL, kSun);  // ... and has 5 of its 10 minutes
    CHECK(rig.back == 0);
    const Day before = rig.watch.today();
    const uint32_t darkBefore = rig.watch.darkSec();
    const uint32_t lastMs = rig.nowMs;
    uint32_t tries = 0;
    for (uint64_t t = 300000ULL; t < 0x100000000ULL + 300000ULL; t += 300000ULL) {
      rig.nowMs = lastMs + (uint32_t)t;
      if (way == 0) {
        rig.watch.tried(rig.nowMs);
      } else {
        rig.poll(sampleOf(NAN, NAN, NAN));
      }
      ++tries;
    }
    CHECK(tries == 14317);
    CHECK(rig.events() == 1 && rig.watch.today().seenSec == before.seenSec);
    rig.nowMs = lastMs + 300000UL;  // 2^32 ms and 5 minutes after the last good poll
    rig.poll(kSun);
    CHECK(rig.back == 0 && rig.watch.alert());
    CHECK(rig.watch.today().seenSec == before.seenSec);     // it stands for no time ...
    CHECK(rig.watch.today().sunSec == before.sunSec + 1);   // ... and its sun is a second
    CHECK(rig.watch.darkSec() == darkBefore);
    // The run that it begins is steady sun 10 minutes later.
    rig.after(300000UL, kSun);
    CHECK(rig.back == 0);
    rig.after(300000UL, kSun);
    CHECK(rig.back == 1 && !rig.watch.alert());
    CHECK(rig.last.darkSec == darkBefore + 600);
  }
}

static bool sameState(const State &a, const State &b);  // below, with the flash copy's tests

// A try lets the last poll that counted go only once that poll is further back than
// WRAP_GUARD_MS, and than a poll may stand for, and it keeps everything else.
static void testTriedLetsGoOnlyPastTheGuard() {
  // Exactly WRAP_GUARD_MS after it, half of 2^32 ms, the poll is kept: the poll 2^32 ms and 5
  // minutes after it, which the clock makes 5 minutes, stands for those 5 minutes. A millisecond
  // later it is let go, and that poll stands for none. A try within what a poll may stand for
  // changes nothing.
  CHECK(WRAP_GUARD_MS == 0x80000000UL);
  for (uint32_t past = 0; past < 2; ++past) {
    Rig rig;
    rig.start(kNight);
    rig.watch.setPollInterval(300000UL);
    rig.after(300000UL, kNight);
    CHECK(rig.watch.today().seenSec == 300);
    const uint32_t lastMs = rig.nowMs;
    rig.watch.tried(lastMs + 300000UL);
    rig.watch.tried(lastMs + 0x80000000UL + past);
    rig.nowMs = lastMs + 300000UL;
    rig.poll(kNight);
    CHECK(rig.watch.today().seenSec == (past == 0 ? 600U : 300U));
  }
  // Nor does a try past what a poll may stand for as it comes, short of WRAP_GUARD_MS: the next
  // poll is judged by what a poll may stand for at that poll, which the client may have set
  // further by then (setPollInterval()). Polls set to a minute, which may stand for 15 minutes,
  // tries every minute for 20 minutes, and the poll after them told an hour: it stands for the
  // 20 minutes.
  {
    Rig rig;
    rig.start(kNight);
    rig.watch.setPollInterval(kMinuteMs);
    rig.after(kMinuteMs, kNight);
    const uint32_t lastMs = rig.nowMs;
    for (uint32_t minute = 1; minute < 20; ++minute) {
      rig.watch.tried(lastMs + minute * kMinuteMs);
    }
    rig.watch.setPollInterval(3600000UL);
    rig.after(20 * kMinuteMs, kNight);
    CHECK(rig.watch.today().seenSec == 60 + 20 * 60);
  }
  // Where a poll may stand for longer than WRAP_GUARD_MS (an interval that the client cannot
  // have), a try lets the last poll go only past that as well.
  {
    Rig rig;
    rig.watch.setPollInterval(0x40000000UL);  // a poll may stand for 0xE0000000 ms
    rig.start(kNight);
    const uint32_t firstMs = rig.nowMs;
    rig.watch.tried(firstMs + WRAP_GUARD_MS + 1UL);
    rig.watch.tried(firstMs + 0xE0000000UL);
    rig.nowMs = firstMs + 0xE0000000UL;
    rig.poll(kNight);
    CHECK(rig.watch.today().seenSec == 3758096);  // the whole of it, as in testStepCap()
    const uint32_t lastMs = rig.nowMs;
    rig.watch.tried(lastMs + 0xE0000001UL);
    rig.nowMs = lastMs + 300000UL;  // 2^32 ms and 5 minutes after it
    rig.poll(kNight);
    CHECK(rig.watch.today().seenSec == 3758096);
  }
  // What a try keeps, as pollsStopped() does: the day's figures, the time without steady sun,
  // the alarm, and the event that is owed. The poll after it then counts as after a gap, with
  // its readings and a second of sun.
  {
    Rig rig;
    rig.start(kNight);
    for (int poll = 0; poll < 26 * 12; ++poll) {
      rig.watch.setPollInterval(300000UL);
      rig.after(300000UL, kDead);
    }
    rig.after(300000UL, kSun);
    CHECK(rig.dark == 1 && rig.watch.alert() && rig.watch.owed().event == EVENT_DARK);
    const State before = rig.watch.state();
    rig.watch.tried(rig.nowMs + WRAP_GUARD_MS + 1UL);
    CHECK(sameState(before, rig.watch.state()));
    rig.nowMs += 300000UL;
    rig.poll(kSun);
    CHECK(rig.watch.today().seenSec == before.day.seenSec && rig.watch.today().sunSec == before.day.sunSec + 1);
    CHECK(rig.watch.darkSec() == before.darkSec && rig.watch.alert() && rig.watch.owed().event == EVENT_DARK);
  }
}

static void testRemainderIsCarried() {
  // Polls 60.4 s apart for a day: 1430 of them cover 86372 s. Rounding each to a whole second
  // would lose 9.5 minutes of it.
  Rig rig;
  rig.start(kNight);
  for (int i = 0; i < 1430; ++i) {
    rig.nowMs += 60400UL;
    rig.poll(kNight);
  }
  CHECK(rig.watch.today().seenSec == 86372);
  // 59.6 s apart: nothing is gained either.
  Rig fast;
  fast.start(kNight);
  for (int i = 0; i < 1000; ++i) {
    fast.nowMs += 59600UL;
    fast.poll(kNight);
  }
  CHECK(fast.watch.today().seenSec == 59600);
}

static void testBadSamplesArePassedOver() {
  Rig rig;
  rig.start(kNight);
  rig.run(kNight, 10);
  // A sample whose battery voltage is not a number is as a poll that failed: the next one
  // stands for its time. So is one with neither a panel voltage nor a charge current.
  rig.nowMs += kMinuteMs;
  const Change skipped = rig.watch.addPoll(rig.nowMs, sampleOf(NAN, 18.0f, 1.0f));
  CHECK(skipped.event == EVENT_NONE);
  CHECK(rig.watch.today().seenSec == 600);
  rig.nowMs += kMinuteMs;
  rig.watch.addPoll(rig.nowMs, sampleOf(INFINITY, 18.0f, 1.0f));
  rig.nowMs += kMinuteMs;
  rig.watch.addPoll(rig.nowMs, sampleOf(12.8f, NAN, NAN));
  rig.nowMs += kMinuteMs;
  rig.watch.addPoll(rig.nowMs, sampleOf(12.8f, INFINITY, -INFINITY));
  CHECK(rig.watch.today().seenSec == 600);
  CHECK(rig.watch.today().sunSec == 0);
  rig.run(kNight, 1);
  CHECK(rig.watch.today().seenSec == 600 + 300);
  // ... and none of them left its voltage or its power in the day's figures (the night's
  // 0.03 A makes 0.38 W).
  CHECK(near(rig.watch.today().panelMaxV, 0.0, 1e-6));
  CHECK(near(rig.watch.today().bestW, 12.8 * 0.03, 1e-4));
  // Nor does one of them drop what was left over of a second at the poll before it: polls that
  // come 60.5 s apart, with a sample of each kind passed over between two of them.
  Rig half;
  half.start(kNight);
  half.after(60500UL, kNight);
  CHECK(half.watch.today().seenSec == 60);  // and half a second left over
  half.after(60500UL, sampleOf(NAN, 18.0f, 1.0f));
  half.after(60500UL, sampleOf(12.8f, NAN, NAN));
  half.after(60500UL, kNight);
  CHECK(half.watch.today().seenSec == 60 + 182);  // 181.5 s, and the half second
  // And none of them ends a gap. After an hour without polls, one that is passed over and a
  // good one a minute later: the good one is the first after the gap all the same. It stands
  // for no time, and a run of sun starts over with it (ten minutes were nine before the hour).
  Rig late;
  late.start(kNight);
  late.run(kDead, 26 * 60);
  CHECK(late.dark == 1);
  late.watch.said();
  late.run(kSun, 10);
  CHECK(late.back == 0);
  late.after(60 * kMinuteMs, sampleOf(12.8f, NAN, NAN));
  const uint32_t seenBefore = late.watch.today().seenSec;
  late.after(kMinuteMs, kSun);
  CHECK(late.watch.today().seenSec == seenBefore && late.back == 0);
  late.run(kSun, 9);
  CHECK(late.back == 0);
  late.run(kSun, 1);
  CHECK(late.back == 1);

  // Readings below zero count as zero.
  Rig negative;
  negative.start(sampleOf(12.8f, 0.0f, 0.0f));
  negative.nowMs += kMinuteMs;
  negative.poll(sampleOf(12.8f, -0.4f, -0.2f));
  CHECK(near(negative.watch.today().panelMaxV, 0.0, 1e-6));
  CHECK(near(negative.watch.today().bestW, 0.0, 1e-6));
  CHECK(negative.watch.today().sunSec == 0);
  // Two of them do not make a power.
  negative.nowMs += kMinuteMs;
  negative.poll(sampleOf(-12.8f, 0.0f, -2.0f));
  CHECK(near(negative.watch.today().bestW, 0.0, 1e-6));
  negative.nowMs += kMinuteMs;
  negative.poll(sampleOf(-12.8f, 0.0f, 2.0f));
  CHECK(near(negative.watch.today().bestW, 0.0, 1e-6));
  // A panel voltage that was not taken is not one of 0 V, which a battery reading below zero
  // would have under it by the margin.
  Rig below;
  below.start(sampleOf(-12.8f, NAN, 0.0f));
  below.run(sampleOf(-12.8f, NAN, 0.0f), 2);
  CHECK(below.watch.today().seenSec == 120);
  CHECK(below.watch.today().sunSec == 0);
}

// A poll that succeeded may lack its panel voltage or its charge current: the solar reader does
// not take one that is out of range, and leaves an earlier poll's in its place. The watch is
// given what the poll read, and the other as not a number.
static void testReadingsNotTaken() {
  // The panel's fuse opens in the sun, and from then on the reader takes no panel voltage: it
  // keeps the 18.5 V of the last poll in the sun. Given that for a reading, the watch sees sun
  // for good, and says nothing.
  Rig kept;
  kept.start(kSun);
  kept.run(kSun, 60);
  kept.run(sampleOf(12.6f, 18.5f, 0.0f), 30 * 60);
  CHECK(kept.dark == 0);
  CHECK(kept.watch.today().sunSec == (60 + 30 * 60) * 60);
  // Given what the polls read, it sees none: their time is covered, without sun, and the alarm
  // comes after 26 hours of them, with no voltage to name.
  Rig rig;
  rig.start(kSun);
  rig.run(kSun, 60);
  const Sample noVolts = sampleOf(12.6f, NAN, 0.0f);
  rig.run(noVolts, 26 * 60 - 1);
  CHECK(rig.dark == 0);
  CHECK(rig.watch.today().seenSec == (60 + 26 * 60 - 1) * 60);
  CHECK(rig.watch.today().sunSec == 3600);
  CHECK(rig.watch.darkSec() == (26 * 60 - 1) * 60);
  rig.run(noVolts, 1);
  CHECK(rig.dark == 1);
  CHECK(rig.last.event == EVENT_DARK);
  CHECK(rig.last.darkSec == 26 * kHourSec);
  CHECK(rig.last.panelMaxV == 0.0f);
  CHECK(rig.last.sunSec == 0);
  // The day's highest voltage is that of the polls that read one.
  CHECK(near(rig.watch.today().panelMaxV, 18.5, 1e-4));
  // Without a panel voltage a poll shows sun by its current: ten minutes of it are steady sun.
  const Sample ampsOnly = sampleOf(13.4f, NAN, 2.0f);
  rig.run(ampsOnly, 10);
  CHECK(rig.back == 0);
  rig.run(ampsOnly, 1);
  CHECK(rig.back == 1);
  CHECK(rig.last.darkSec == 26 * kHourSec + 660);
  CHECK(rig.watch.darkSec() == 0);

  // What the day's figures take: the power of a poll that read its current, the voltage of one
  // that read its voltage, and nothing of a reading that was not taken.
  Rig figures;
  figures.start(sampleOf(12.8f, NAN, 0.0f));
  figures.run(sampleOf(13.0f, NAN, 3.0f), 1);  // 39 W, and no voltage
  CHECK(near(figures.watch.today().bestW, 39.0, 1e-3));
  CHECK(figures.watch.today().panelMaxV == 0.0f);
  CHECK(figures.watch.today().sunSec == 60);
  figures.run(sampleOf(13.0f, 17.5f, NAN), 1);  // a voltage with the margin, and no current
  CHECK(near(figures.watch.today().panelMaxV, 17.5, 1e-4));
  CHECK(near(figures.watch.today().bestW, 39.0, 1e-3));
  CHECK(figures.watch.today().sunSec == 120);
  figures.run(sampleOf(13.0f, 13.5f, NAN), 1);  // ... and one without the margin: no sun
  CHECK(figures.watch.today().sunSec == 120);
  CHECK(figures.watch.today().seenSec == 180);
  // An infinite reading is not taken either.
  figures.run(sampleOf(13.0f, INFINITY, 0.1f), 1);
  figures.run(sampleOf(13.0f, 12.0f, INFINITY), 1);
  figures.run(sampleOf(13.0f, -INFINITY, 0.1f), 1);
  figures.run(sampleOf(13.0f, 12.0f, -INFINITY), 1);
  CHECK(figures.watch.today().sunSec == 120);
  CHECK(figures.watch.today().seenSec == 420);
  CHECK(near(figures.watch.today().panelMaxV, 17.5, 1e-4));
  CHECK(near(figures.watch.today().bestW, 39.0, 1e-3));
  CHECK(figures.events() == 0);

  // The highest voltage that the alarm names is of the polls that read one.
  Rig window;
  window.start(kNight);
  window.run(noVolts, 13 * 60);
  window.run(sampleOf(12.6f, 6.0f, 0.0f), 1);
  window.run(noVolts, 13 * 60 - 1);
  CHECK(window.dark == 1);
  CHECK(near(window.last.panelMaxV, 6.0, 1e-4));

  // In a run of sun, a poll that lacks its voltage goes on with the run when its current shows
  // sun ...
  Rig run;
  run.start(kNight);
  run.run(kDead, 26 * 60);
  CHECK(run.dark == 1);
  run.run(kSun, 5);
  run.run(ampsOnly, 1);
  run.run(kSun, 4);
  CHECK(run.back == 0);
  run.run(kSun, 1);
  CHECK(run.back == 1);
  CHECK(run.last.darkSec == 26 * kHourSec + 660);
  // ... and breaks it when it does not: it is a poll without sun then.
  Rig broken;
  broken.start(kNight);
  broken.run(kDead, 26 * 60);
  broken.run(kSun, 9);
  broken.run(sampleOf(13.4f, NAN, 0.1f), 1);
  broken.run(kSun, 10);
  CHECK(broken.back == 0);
  broken.run(kSun, 1);
  CHECK(broken.back == 1);
  CHECK(broken.last.darkSec == 26 * kHourSec + 21 * 60);
}

// ---------------------------------------------------------------------------------------------
// The watch: the day's figures
// ---------------------------------------------------------------------------------------------

static void testDayFigures() {
  Rig rig;
  rig.start(kNight);
  runDay(rig, healthyDay);
  const Day &day = rig.watch.today();
  CHECK(day.seenSec == kDaySec);
  CHECK(day.sunSec == 600 * 60);
  CHECK(near(day.panelMaxV, 18.5, 1e-4));
  CHECK(near(day.bestW, 13.6 * 2.4, 1e-3));
  CHECK(rig.events() == 0);

  // The best power is the best of any poll, and the highest voltage likewise: they need not be
  // of the same poll.
  rig.nowMs += kMinuteMs;
  rig.poll(sampleOf(13.2f, 15.1f, 4.1f));  // bulk charge: 54.1 W at a low panel voltage
  rig.nowMs += kMinuteMs;
  rig.poll(sampleOf(14.4f, 21.2f, 0.1f));  // full battery: the panel near its open voltage
  CHECK(near(rig.watch.today().bestW, 13.2 * 4.1, 1e-3));
  CHECK(near(rig.watch.today().panelMaxV, 21.2, 1e-4));

  // The day ends at the daily report, and the next one starts from nothing.
  const Day done = rig.watch.finishDay(rig.nowMs);
  CHECK(done.seenSec == kDaySec + 120);
  CHECK(done.sunSec == 600 * 60 + 120);
  CHECK(near(done.panelMaxV, 21.2, 1e-4));
  CHECK(rig.watch.today().seenSec == 0);
  CHECK(rig.watch.today().sunSec == 0);
  CHECK(rig.watch.today().panelMaxV == 0.0f);
  CHECK(rig.watch.today().bestW == 0.0f);
  rig.run(kNight, 3);
  CHECK(rig.watch.today().seenSec == 180);
}

static void testDayCountsEverySunPoll() {
  // The day's minutes of sun count each poll with sun, also those in runs too short to be steady.
  Rig rig;
  rig.start(kNight);
  for (int i = 0; i < 20; ++i) {
    rig.run(kSun, 3);
    rig.run(kNight, 3);
  }
  CHECK(rig.watch.today().sunSec == 20 * 180);
  CHECK(rig.watch.today().seenSec == 20 * 360);
}

// ---------------------------------------------------------------------------------------------
// The watch: the time without sun
// ---------------------------------------------------------------------------------------------

static void testHealthyDaysNeverAlert() {
  Rig rig;
  rig.start(kNight);
  for (int day = 0; day < 40; ++day) {
    runDay(rig, healthyDay);
    rig.watch.finishDay(rig.nowMs);
  }
  CHECK(rig.events() == 0);
  CHECK(!rig.watch.alert());
  // 7 hours of night at the end of the day's sun, by the profile: the dark time is that.
  CHECK(rig.watch.darkSec() == 420 * 60);
}

static void testLongNightsAndShortDays() {
  // A 16 hour night with 8 hours of sun, then a day with 20 minutes of it: the longest stretch
  // without steady sun is under 26 hours (16 h, then 23 h 40 min is 39 h 40 min... no: the 20
  // minutes are steady sun, and restart the count).
  Rig rig;
  rig.start(kNight);
  rig.run(kSun, 480);
  rig.run(kNight, 960);   // 16 h
  rig.run(kSun, 20);      // steady 10 minutes after its first poll
  CHECK(rig.watch.darkSec() == 0);
  rig.run(kNight, 1420);  // 23 h 40 min
  rig.run(kSun, 480);
  CHECK(rig.events() == 0);
  // 25 h 59 min without steady sun, the last 10 of them with sun that is not steady yet, and
  // then it is: nothing.
  rig.run(kNight, 25 * 60 + 49);
  rig.run(kSun, 10);
  CHECK(rig.watch.darkSec() == 25 * kHourSec + 59 * 60);
  rig.run(kSun, 1);
  CHECK(rig.events() == 0);
  CHECK(rig.watch.darkSec() == 0);
}

static void testDarkAlertAndRepeats() {
  Rig rig;
  rig.start(kNight);
  runDay(rig, healthyDay);  // ends with 7 hours of night
  CHECK(rig.watch.darkSec() == 7 * kHourSec);
  // The panel dies in the night. 19 hours later, less a minute, nothing has been said.
  rig.run(kDead, 19 * 60 - 1);
  CHECK(rig.events() == 0);
  CHECK(!rig.watch.alert());
  // At 26 hours: the alarm, once.
  const Change dark = rig.poll(kDead);  // same time: stands for none
  CHECK(dark.event == EVENT_NONE);
  rig.run(kDead, 1);
  CHECK(rig.dark == 1);
  CHECK(rig.last.event == EVENT_DARK);
  CHECK(rig.last.darkSec == 26 * kHourSec);
  CHECK(near(rig.last.panelMaxV, 0.2, 1e-4));
  CHECK(rig.last.sunSec == 0);
  CHECK(rig.watch.alert());
  // Again 24 hours later, and 24 after that, each once.
  rig.run(kDead, 24 * 60 - 1);
  CHECK(rig.dark == 1 && rig.stillDark == 0);
  rig.run(kDead, 1);
  CHECK(rig.stillDark == 1);
  CHECK(rig.last.event == EVENT_STILL_DARK);
  CHECK(rig.last.darkSec == 50 * kHourSec);
  rig.run(kDead, 24 * 60);
  CHECK(rig.stillDark == 2);
  CHECK(rig.last.darkSec == 74 * kHourSec);
  // The fuse is replaced. The first poll with sun and the nine after it say nothing yet; the
  // poll ten minutes after the first does.
  rig.run(kSun, 10);
  CHECK(rig.back == 0);
  CHECK(rig.watch.alert());
  rig.run(kSun, 1);
  CHECK(rig.back == 1);
  CHECK(rig.last.event == EVENT_BACK);
  CHECK(rig.last.darkSec == 74 * kHourSec + 660);
  CHECK(!rig.watch.alert());
  CHECK(rig.watch.darkSec() == 0);
  // Nothing of the alarm is left, and the flash copy written now reads back.
  CHECK(rig.watch.state().sinceAlertSec == 0 && rig.watch.state().windowSunSec == 0 &&
        rig.watch.state().windowMaxV == 0.0f);
  {
    JsonDocument doc;
    writeState(rig.watch, doc.to<JsonObject>());
    Watch read;
    CHECK(readState(doc.as<JsonObjectConst>(), &read));
  }
  // And it is over: healthy days say nothing more.
  runDay(rig, healthyDay);
  runDay(rig, healthyDay);
  CHECK(rig.dark == 1 && rig.stillDark == 2 && rig.back == 1);
}

static void testStrayReadingsDoNotHideADeadPanel() {
  // A dead panel, with one poll in sixty that reads as sun: the alarm still comes at 26 hours,
  // and says how much of that there was.
  Rig rig;
  rig.start(kNight);
  runDay(rig, healthyDay);
  for (int hour = 0; hour < 19; ++hour) {
    rig.run(kDead, 59);
    if (hour < 18) {
      rig.run(kSun, 1);
    } else {
      rig.run(kDead, 1);
    }
  }
  CHECK(rig.dark == 1);
  CHECK(rig.back == 0);
  CHECK(rig.last.darkSec == 26 * kHourSec);
  // The count starts two hours into the dark, which here is the 7 hours of night: all 18 count.
  CHECK(rig.last.sunSec == 18 * 60);
  CHECK(near(rig.last.panelMaxV, 18.5, 1e-4));
  // The day after has no such readings, and the repeat says so: its figures are its own.
  rig.run(kDead, 24 * 60);
  CHECK(rig.stillDark == 1);
  CHECK(rig.last.sunSec == 0);
  CHECK(near(rig.last.panelMaxV, 0.2, 1e-4));
}

static void testNothingIsSaidDuringARunOfSun() {
  // 25 h 58 min without sun, then the sun comes up: the 26 hours pass during the run, which
  // turns steady. Nothing is said.
  Rig rig;
  rig.start(kNight);
  rig.run(kDead, 25 * 60 + 58);
  rig.run(kSun, 10);
  CHECK(rig.events() == 0);
  CHECK(rig.watch.darkSec() == 26 * kHourSec + 8 * 60);
  rig.run(kSun, 1);
  CHECK(rig.events() == 0);
  CHECK(rig.watch.darkSec() == 0);

  // The same, but the run breaks off after 5 minutes: the next poll without sun says it.
  Rig broken;
  broken.start(kNight);
  broken.run(kDead, 25 * 60 + 58);
  broken.run(kSun, 5);
  CHECK(broken.events() == 0);
  CHECK(broken.watch.darkSec() == 26 * kHourSec + 180);
  broken.run(kDead, 1);
  CHECK(broken.dark == 1);
  CHECK(broken.last.darkSec == 26 * kHourSec + 240);
  CHECK(broken.last.sunSec == 300);

  // A repeat waits for the run to end as well.
  broken.run(kDead, 24 * 60 - 3);
  CHECK(broken.stillDark == 0);
  broken.run(kSun, 4);
  CHECK(broken.stillDark == 0);
  broken.run(kDead, 1);
  CHECK(broken.stillDark == 1);
  // ... and the one after comes 24 hours after it, not 24 hours after it was due.
  broken.run(kDead, 24 * 60 - 1);
  CHECK(broken.stillDark == 1);
  broken.run(kDead, 1);
  CHECK(broken.stillDark == 2);
}

static void testOneReadingIsNotSteadySun() {
  // The alarm is on, and the RS-485 link goes down for two hours. The first poll after it reads
  // sun. It stands for no time, and a run of sun begins with it, at nothing: the alarm stays on.
  // The sun it shows is a second of sun, for the day and for what the next alarm says.
  Rig rig;
  rig.start(kNight);
  rig.run(kDead, 26 * 60);
  CHECK(rig.dark == 1);
  rig.after(2UL * 3600000UL, kSun);
  CHECK(rig.back == 0);
  CHECK(rig.watch.alert());
  CHECK(rig.watch.today().sunSec == 1);
  CHECK(rig.watch.darkSec() == 26 * kHourSec);
  // A minute later there is sun still, and then none.
  rig.run(kSun, 1);
  CHECK(rig.watch.today().sunSec == 61);
  CHECK(rig.watch.darkSec() == 26 * kHourSec + 60);
  rig.run(kDead, 1);
  CHECK(rig.back == 0 && rig.watch.alert());
  // The repeat comes 24 hours of polls after the alarm, of which 2 minutes are behind it, and
  // says how much sun there was.
  rig.run(kDead, 24 * 60 - 2 - 1);
  CHECK(rig.stillDark == 0);
  rig.run(kDead, 1);
  CHECK(rig.stillDark == 1);
  CHECK(rig.last.sunSec == 61);
  CHECK(near(rig.last.panelMaxV, 18.5, 1e-4));
  CHECK(rig.back == 0);

  // Before an alarm such a reading does not start the 26 hours over either, and adds nothing to
  // them. The alarm tells of the voltage it read, and of the sun it saw: a second of it, which
  // the note gives as a minute (testSunAtPollsThatStandForNoTime()).
  Rig quiet;
  quiet.start(kNight);
  quiet.run(kDead, 20 * 60);
  quiet.after(2UL * 3600000UL, kSun);
  CHECK(quiet.watch.darkSec() == 20 * kHourSec);
  quiet.run(kDead, 6 * 60 - 1);
  CHECK(quiet.dark == 0);
  quiet.run(kDead, 1);
  CHECK(quiet.dark == 1);
  CHECK(quiet.last.darkSec == 26 * kHourSec);
  CHECK(quiet.last.sunSec == 1);
  CHECK(near(quiet.last.panelMaxV, 18.5, 1e-4));

  // In CRITICAL_HIBERNATE the polls come up to 10 minutes apart. One poll with sun between two
  // without is not steady sun, though it stands for 10 minutes. Two in a row are, at the second.
  Rig slow;
  slow.start(kNight);
  slow.every(10 * kMinuteMs, kDead, 26 * 6);
  CHECK(slow.dark == 1);
  slow.after(10 * kMinuteMs, kSun);
  CHECK(slow.back == 0);
  slow.after(10 * kMinuteMs, kDead);
  CHECK(slow.back == 0 && slow.watch.alert());
  slow.after(10 * kMinuteMs, kSun);
  CHECK(slow.back == 0);
  slow.after(10 * kMinuteMs, kSun);
  CHECK(slow.back == 1);
  CHECK(slow.last.darkSec == 26 * kHourSec + 4 * 600);
  // With polls 5 minutes apart it is the third poll, 10 minutes after the first.
  Rig five;
  five.start(kNight);
  five.every(5 * kMinuteMs, kDead, 26 * 12);
  CHECK(five.dark == 1);
  five.every(5 * kMinuteMs, kSun, 2);
  CHECK(five.back == 0);
  five.after(5 * kMinuteMs, kSun);
  CHECK(five.back == 1);
  // With a poll an hour, a poll stands for the hour: the second poll with sun is steady sun,
  // and one alone is not.
  Rig hourly;
  hourly.watch.setPollInterval(3600000UL);
  hourly.start(kNight);
  hourly.every(3600000UL, kDead, 26);
  CHECK(hourly.dark == 1);
  hourly.after(3600000UL, kSun);
  hourly.after(3600000UL, kDead);
  hourly.after(3600000UL, kSun);
  CHECK(hourly.back == 0);
  hourly.after(3600000UL, kSun);
  CHECK(hourly.back == 1);

  // Polls as far apart as a poll may stand for are next to each other still ...
  Rig edge;
  edge.start(kNight);
  edge.run(kDead, 26 * 60);
  edge.after(STEP_CAP_MS, kSun);
  CHECK(edge.back == 0);
  edge.after(STEP_CAP_MS, kSun);
  CHECK(edge.back == 1);
  // ... and a millisecond more is a gap, which starts the run over: it is steady 10 minutes of
  // polls after the gap's poll.
  Rig over;
  over.start(kNight);
  over.run(kDead, 26 * 60);
  over.after(STEP_CAP_MS, kSun);
  over.after(STEP_CAP_MS + 1, kSun);
  CHECK(over.back == 0);
  over.run(kSun, 9);
  CHECK(over.back == 0);
  over.run(kSun, 1);
  CHECK(over.back == 1);
  // The time without sun, as "sun again" tells it, has the 15 minutes of the first of these
  // polls and the 10 minutes of the run, and nothing for the gap.
  CHECK(over.last.darkSec == 26 * kHourSec + 900 + 600);
  // So nine minutes of sun on each side of an outage are not ten minutes of it.
  Rig split;
  split.start(kNight);
  split.run(kDead, 26 * 60);
  split.run(kSun, 10);
  split.after(20 * kMinuteMs, kSun);
  split.run(kSun, 9);
  CHECK(split.back == 0);
  split.run(kSun, 1);
  CHECK(split.back == 1);

  // A reading that is not a number is passed over, as a poll that failed is, and does not break
  // a run: the poll after it stands for the two minutes since the poll before it.
  Rig odd;
  odd.start(kNight);
  odd.run(kDead, 26 * 60);
  odd.run(kSun, 5);
  odd.after(kMinuteMs, sampleOf(NAN, 18.5f, 2.4f));
  odd.run(kSun, 4);
  CHECK(odd.back == 0);
  odd.run(kSun, 1);
  CHECK(odd.back == 1);
  CHECK(odd.last.darkSec == 26 * kHourSec + 660);
  // A client passes on no poll without the battery's voltage (the solar reader gives none). The
  // one that it does pass on and the watch passes over has that voltage and neither reading: it
  // does not break a run either.
  Rig neither;
  neither.start(kNight);
  neither.run(kDead, 26 * 60);
  neither.run(kSun, 5);
  neither.after(kMinuteMs, sampleOf(13.6f, NAN, NAN));
  neither.run(kSun, 4);
  CHECK(neither.back == 0);
  neither.run(kSun, 1);
  CHECK(neither.back == 1);
  CHECK(neither.last.darkSec == 26 * kHourSec + 660);
}

static void testWindowVoltage() {
  // Dusk on the last good day is not what the dead panel reads: the highest voltage is taken
  // from two hours into the dark.
  Rig rig;
  rig.start(kNight);
  rig.run(kSun, 600);
  rig.run(sampleOf(13.2f, 13.9f, 0.05f), 30);  // dusk: under the margin, so no sun
  rig.run(sampleOf(12.9f, 6.0f, 0.0f), 89);
  CHECK(rig.watch.darkSec() == 119 * 60);
  CHECK(rig.watch.state().windowMaxV == 0.0f);
  rig.run(sampleOf(12.9f, 6.0f, 0.0f), 1);     // two hours in: this one counts
  CHECK(near(rig.watch.state().windowMaxV, 6.0, 1e-4));
  // From here on the panel has lost half its cells: 10.4 V at noon.
  rig.run(kNight, 12 * 60);
  rig.run(sampleOf(12.6f, 10.4f, 0.0f), 6 * 60);
  rig.run(kNight, 6 * 60 - 1);
  CHECK(rig.dark == 0);
  rig.run(kNight, 1);
  CHECK(rig.dark == 1);
  CHECK(near(rig.last.panelMaxV, 10.4, 1e-4));
  CHECK(rig.last.sunSec == 0);
  // The next day the panel reads nothing at all: the repeat says so, not the 10.4 V of the day
  // before.
  rig.run(kDead, 24 * 60);
  CHECK(rig.stillDark == 1);
  CHECK(near(rig.last.panelMaxV, 0.2, 1e-4));
}

// Sun at a poll that stands for time from before two hours into the time without steady sun and
// from after: only the time after counts toward the alarm's bursts, as the time before is the last
// light of the day (the header's top comment). A poll from 1 h 10 min to 2 h 10 min is 10 minutes
// of sun, not 60 (the review of 2026-12-13). Polls an hour apart, as a client whose polls are set
// to an hour takes them (setPollInterval()).
static void testSunAcrossTheSettleMark() {
  struct Case {
    uint32_t firstMin;  // minutes from the start to the poll before the sunny one
    uint32_t sunSec;    // the sun that the sunny poll, 60 minutes on, adds to the alarm's day
  };
  const Case kCases[] = {
      {70, 10 * 60},   // from 1 h 10 min to 2 h 10 min: the 10 minutes after the mark
      {119, 59 * 60},  // from 1 h 59 min: 59 minutes
      {60, 1},         // ends at the mark: it counts, with a second (a minute in the text)
      {59, 0},         // ends a minute before it: none
      {120, 60 * 60},  // from the mark on: all of it
      {130, 60 * 60},
  };
  for (const Case &c : kCases) {
    Rig rig;
    rig.watch.setPollInterval(60 * kMinuteMs);
    rig.start(kDead);
    rig.after(c.firstMin * kMinuteMs, kDead);
    rig.after(60 * kMinuteMs, kSun);  // one poll with sun: a run that is never steady
    CHECK(rig.watch.darkSec() == (c.firstMin + 60) * 60);
    CHECK(rig.watch.state().windowSunSec == c.sunSec);
    if (rig.watch.state().windowSunSec != c.sunSec) {
      printf("  from %u min: %u s of sun in the alarm's day, want %u\n", (unsigned)c.firstMin,
             (unsigned)rig.watch.state().windowSunSec, (unsigned)c.sunSec);
    }
    // The poll's voltage counts where the poll is at the mark or after it.
    CHECK((rig.watch.state().windowMaxV > 0.0f) == (c.firstMin + 60 >= 120));
    // The alarm, 26 hours in, tells of that sun in bursts and no more.
    while (rig.dark == 0) rig.after(60 * kMinuteMs, kDead);
    CHECK(rig.last.sunSec == c.sunSec && rig.last.darkSec >= DARK_ALERT_SEC);
  }
  // With the alarm on, all of the time counts, as before.
  Rig on;
  on.watch.setPollInterval(60 * kMinuteMs);
  on.start(kDead);
  while (on.dark == 0) on.after(60 * kMinuteMs, kDead);
  on.after(60 * kMinuteMs, kSun);
  CHECK(on.watch.state().windowSunSec == 60 * 60);
}

static void testOutagesAreNotCounted() {
  // 20 hours without sun, the RS-485 link down for 10 (no polls), and 5 h 59 min more: the
  // watch has seen 20 h + 5 h 59 min, which is a minute short of 26 hours. The first poll after
  // the outage stands for no time.
  Rig rig;
  rig.start(kNight);
  rig.run(kDead, 20 * 60);
  rig.nowMs += 10UL * 3600000UL;
  rig.poll(kDead);
  CHECK(rig.watch.darkSec() == 20 * kHourSec);
  CHECK(rig.watch.today().seenSec == 20 * kHourSec);
  rig.run(kDead, 5 * 60 + 59);
  CHECK(rig.events() == 0);
  CHECK(rig.watch.darkSec() == 26 * kHourSec - 60);
  rig.run(kDead, 1);
  CHECK(rig.dark == 1);
  CHECK(rig.last.darkSec == 26 * kHourSec);
}

// A link that brings a poll now and then covers no time: polls that come further apart than a
// poll may stand for each stand for none. (Each used to stand for the longest step, 15 minutes.
// Polls 16 minutes apart then covered 22.5 hours of a day, all of them without steady sun, as
// each such poll starts a run of sun over: a healthy panel got the alarm, and the server judged
// a day that nobody had watched.)
static void testPollsFarApart() {
  // A healthy panel, of whose polls the link brings one in sixteen.
  Rig rig;
  rig.start(kNight);
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) {
    unsigned withSun = 0;
    for (uint32_t minute = 16; minute <= 1440; minute += 16) {
      const Sample s = healthyDay(minute - 1);
      withSun += sunOn(s.panelVolts, s.batteryVolts, s.chargeAmps) ? 1U : 0U;
      rig.after(16 * kMinuteMs, s);
    }
    CHECK(withSun == 37);  // of 90 polls
    CHECK(rig.events() == 0);
    CHECK(!rig.watch.alert());
    CHECK(rig.watch.darkSec() == 0);
    // The day has the readings and no time, and the server does not judge it.
    CHECK(rig.watch.today().seenSec == 0 && rig.watch.today().sunSec == 0);
    CHECK(near(rig.watch.today().panelMaxV, 18.5, 1e-4));
    CHECK(near(rig.watch.today().bestW, 13.6 * 2.4, 1e-3));
    JsonDocument report;
    writeDay(rig.watch.today(), rig.watch.alert(), rig.watch.darkSec(), report.to<JsonObject>());
    rig.watch.finishDay(rig.nowMs);
    DayMark mark;
    uint16_t darkHours = 0xFFFF;
    CHECK(readDay(report.as<JsonObjectConst>(), 1796371200UL + (uint32_t)day * 86400UL, &mark, &darkHours));
    CHECK(mark.seenMin == 0 && mark.sunMin == 0 && mark.maxVTenths == 185 && darkHours == 0);
    CHECK(!judged(mark) && !darkDay(mark));
    uint16_t changes = 0xFFFF;
    CHECK(panel.addDay(mark, darkHours, &changes) && changes == 0);
    CHECK(panel.status() == STATUS_OK);
  }
  // A dead panel on such a link gives no alarm either: nobody watched it. (The solar reader has
  // an alarm of its own for a link that fails, SOLAR_ALERT_COMM_FAILURE.)
  Rig dead;
  dead.start(kNight);
  dead.every(16 * kMinuteMs, kDead, 3 * 90);
  CHECK(dead.events() == 0);
  CHECK(dead.watch.darkSec() == 0 && dead.watch.today().seenSec == 0);

  // Polls 12 minutes apart are within what a poll stands for: each covers its 12 minutes. The
  // days of a healthy panel are whole, with their sun, and nothing is said.
  Rig twelve;
  twelve.start(kNight);
  for (int day = 0; day < 3; ++day) {
    for (uint32_t minute = 12; minute <= 1440; minute += 12) {
      twelve.after(12 * kMinuteMs, healthyDay(minute - 1));
    }
    CHECK(twelve.watch.today().seenSec == kDaySec);
    CHECK(twelve.watch.today().sunSec == 600 * 60);
    twelve.watch.finishDay(twelve.nowMs);
  }
  CHECK(twelve.events() == 0);
  CHECK(twelve.watch.darkSec() == 7 * kHourSec);  // the night at the end of the day
  // And the alarm of a panel that then dies comes when polls have covered 26 hours without sun:
  // 19 more, which are 95 such polls.
  twelve.every(12 * kMinuteMs, kDead, 94);
  CHECK(twelve.events() == 0);
  twelve.after(12 * kMinuteMs, kDead);
  CHECK(twelve.dark == 1);
  CHECK(twelve.last.darkSec == 26 * kHourSec);
}

// Polls that failed between two that succeeded. The steps are those of the client's loop, which
// come a little further apart than the polls are due and never to the millisecond.
static void testPollsThatFailBetween() {
  // CRITICAL_HIBERNATE: a pass of the loop, and a poll, every 5 minutes. Two of every three polls
  // fail, so the good ones come 907.5 s apart: more than the 15 minutes, and within three and a
  // half times the 5 minutes. A dead panel has its alarm when those polls have covered 26 hours,
  // which is at the 104th after the first (the first poll of all stands for no time).
  Rig dead;
  dead.watch.setPollInterval(300000UL);
  dead.start(kDead);
  dead.every(907500UL, kDead, 103);
  CHECK(dead.events() == 0);
  CHECK(dead.watch.darkSec() == 93472);
  CHECK(dead.watch.today().seenSec == 93472);
  dead.after(907500UL, kDead);
  CHECK(dead.dark == 1 && dead.events() == 1);
  CHECK(dead.last.darkSec == 94380);
  // A healthy panel on that link, of whose polls two in a row succeed and two fail: the runs of
  // sun go on over both steps, so the sun is steady every day, and nothing is said. The days are
  // whole, with their ten hours of sun.
  Rig healthy;
  healthy.watch.setPollInterval(300000UL);
  healthy.start(kNight);
  uint64_t t = 0;
  uint32_t polls = 0;
  while (t < 3ULL * 86400000ULL) {
    const uint32_t step = polls % 2U == 0 ? 300200UL : 907600UL;
    t += step;
    healthy.after(step, healthyDay((uint32_t)((t / 60000ULL) % 1440ULL)));
    ++polls;
  }
  CHECK(polls > 420 && healthy.events() == 0 && !healthy.watch.alert());
  CHECK(healthy.watch.today().seenSec == (uint32_t)(t / 1000ULL));
  CHECK(healthy.watch.today().sunSec > 3UL * 36000UL - 3UL * 908UL &&
        healthy.watch.today().sunSec < 3UL * 36000UL + 3UL * 908UL);
  CHECK(healthy.watch.darkSec() < 8 * kHourSec);  // the night since the last steady sun

  // A poll an hour, of which every other one fails: 7200.5 s apart. The dead panel's alarm
  // comes at the 13th such poll after the first, which is the first with 26 hours behind it.
  Rig hourlyDead;
  hourlyDead.watch.setPollInterval(3600000UL);
  hourlyDead.start(kDead);
  hourlyDead.every(7200500UL, kDead, 12);
  CHECK(hourlyDead.events() == 0 && hourlyDead.watch.darkSec() == 86406);
  hourlyDead.after(7200500UL, kDead);
  CHECK(hourlyDead.dark == 1 && hourlyDead.last.darkSec == 93606);
  // And the healthy panel shows steady sun at its second poll with sun each day.
  Rig hourlySun;
  hourlySun.watch.setPollInterval(3600000UL);
  hourlySun.start(kNight);
  t = 0;
  uint32_t longestDark = 0;
  while (t < 5ULL * 86400000ULL) {
    t += 7200500ULL;
    hourlySun.after(7200500UL, healthyDay((uint32_t)((t / 60000ULL) % 1440ULL)));
    if (hourlySun.watch.darkSec() > longestDark) longestDark = hourlySun.watch.darkSec();
  }
  CHECK(hourlySun.events() == 0 && !hourlySun.watch.alert());
  CHECK(longestDark > 14 * kHourSec && longestDark < 20 * kHourSec);
  CHECK(hourlySun.watch.today().seenSec == (uint32_t)(t / 1000ULL));

  // A poll every 10 minutes. With one that failed between them, two polls with sun are one run
  // of sun, 20 minutes long: the alarm ends at the second.
  Rig ten;
  ten.watch.setPollInterval(600000UL);
  ten.start(kNight);
  ten.every(600200UL, kDead, 155);
  CHECK(ten.dark == 0);
  ten.after(600200UL, kDead);
  CHECK(ten.dark == 1);
  ten.after(600200UL, kSun);
  CHECK(ten.back == 0);
  ten.after(1200001UL, kSun);
  CHECK(ten.back == 1);
  CHECK(ten.last.darkSec == 156UL * 600UL + 31UL + 600UL + 1200UL);
  // With three that failed between them the second begins a run of its own: 35 minutes and a
  // millisecond are a gap there.
  Rig tenGap;
  tenGap.watch.setPollInterval(600000UL);
  tenGap.start(kNight);
  tenGap.every(600200UL, kDead, 156);
  CHECK(tenGap.dark == 1);
  tenGap.after(600200UL, kSun);
  tenGap.after(2100001UL, kSun);
  CHECK(tenGap.back == 0);
  CHECK(tenGap.watch.darkSec() == 156UL * 600UL + 31UL + 600UL);
  tenGap.after(600200UL, kSun);
  CHECK(tenGap.back == 1);
  // 35 minutes to the millisecond are none.
  Rig tenEdge;
  tenEdge.watch.setPollInterval(600000UL);
  tenEdge.start(kNight);
  tenEdge.every(600200UL, kDead, 156);
  tenEdge.after(600200UL, kSun);
  tenEdge.after(2100000UL, kSun);
  CHECK(tenEdge.back == 1);

  // A poll after a gap stands for no time, and still says what the time before it came to. The
  // 26 hours pass during a run of sun, in which nothing is said; then the link is down for three
  // hours, and the first poll after it shows no sun: that poll is the alarm, with the hours as
  // they were before the gap and the sun of the run that broke off.
  Rig said;
  said.start(kNight);
  said.run(kDead, 26 * 60 - 5);
  said.run(kSun, 9);
  CHECK(said.events() == 0 && said.watch.darkSec() == 26 * kHourSec + 240);
  said.after(3UL * 3600000UL, kDead);
  CHECK(said.dark == 1 && said.events() == 1);
  CHECK(said.last.darkSec == 26 * kHourSec + 240);
  CHECK(said.last.sunSec == 540);
  CHECK(near(said.last.panelMaxV, 18.5, 1e-4));
  CHECK(said.watch.today().seenSec == 26 * kHourSec + 240);
  // So does a repeat: 24 hours after the alarm less a minute, then a gap, then a poll.
  said.run(kDead, 24 * 60 - 1);
  CHECK(said.stillDark == 0);
  said.after(3UL * 3600000UL, kDead);
  CHECK(said.stillDark == 0);  // the gap's poll stands for no time: a minute is still missing
  said.run(kDead, 1);
  CHECK(said.stillDark == 1 && said.last.darkSec == 50 * kHourSec + 240);
}

static void testFinishDayKeepsTheDarkTime() {
  Rig rig;
  rig.start(kDead);
  rig.run(kDead, 20 * 60 - 30);
  rig.run(sampleOf(12.6f, 10.4f, 0.0f), 30);
  const Day day = rig.watch.finishDay(rig.nowMs);
  CHECK(day.seenSec == 20 * kHourSec);
  CHECK(day.sunSec == 0);
  // The day's highest panel voltage is that of any poll, with sun or without.
  CHECK(near(day.panelMaxV, 10.4, 1e-4));
  CHECK(day.bestW == 0.0f);
  CHECK(rig.watch.darkSec() == 20 * kHourSec);
  rig.run(kDead, 6 * 60);
  CHECK(rig.dark == 1);
  CHECK(rig.watch.today().seenSec == 6 * kHourSec);
}

// A run of sun starts over with the day (the review's sixth round): steady sun is ten minutes of
// sun within one day. The server leaves a day with fewer minutes of sun to the client's alarm
// (noSteadySun()), which is right only if such a day had no steady sun in it.
static void testRunOfSunEndsWithTheDay() {
  // Six minutes of sun before the daily report and six after it: twelve in a row, and no steady
  // sun, as neither day has ten.
  Rig rig;
  rig.start(kDead);
  rig.run(kDead, 60);
  rig.run(kSun, 6);
  CHECK(rig.watch.darkSec() == 66 * 60);
  const Day first = rig.watch.finishDay(rig.nowMs);
  CHECK(first.sunSec == 6 * 60 && first.seenSec == 66 * 60);
  rig.run(kSun, 6);
  CHECK(rig.watch.darkSec() == 72 * 60);
  CHECK(rig.watch.today().sunSec == 6 * 60);
  // The day's first poll with sun starts the run, and ten minutes after it the sun is steady:
  // the day then has eleven minutes of sun.
  rig.run(kSun, 4);
  CHECK(rig.watch.darkSec() == 76 * 60);
  rig.run(kSun, 1);
  CHECK(rig.watch.darkSec() == 0);
  CHECK(rig.watch.today().sunSec == 11 * 60);
  // Steady sun that goes on over a report has to show again in the new day: the time without it
  // counts from the report until then.
  rig.watch.finishDay(rig.nowMs);
  rig.run(kSun, 10);
  CHECK(rig.watch.darkSec() == 10 * 60 && rig.events() == 0);
  rig.run(kSun, 1);
  CHECK(rig.watch.darkSec() == 0);

  // The alarm is on, and the sun comes back four minutes before a report: that is told ten
  // minutes after the first poll with sun of the new day.
  Rig back;
  back.start(kDead);
  back.run(kDead, 26 * 60);
  CHECK(back.dark == 1);
  back.run(kSun, 4);
  back.watch.finishDay(back.nowMs);
  back.run(kSun, 10);
  CHECK(back.back == 0 && back.watch.alert());
  back.run(kSun, 1);
  CHECK(back.back == 1 && !back.watch.alert());
  CHECK(back.last.darkSec == (26UL * 60UL + 15UL) * 60UL);

  // By chance: bursts of sun of one to fifteen minutes, polls that come late, and days of three
  // minutes to an hour, so that many runs lie across a day's end. Where the sun turns steady,
  // the day has its ten minutes of sun. And a day that ends with fewer had no steady sun: the
  // time without it grew by all the time that the day's polls covered.
  uint32_t seed = 20261205UL;
  unsigned shortDays = 0;
  unsigned steadyDays = 0;
  unsigned across = 0;
  for (int round = 0; round < 300; ++round) {
    seed = seed * 1664525UL + 1013904223UL;
    Rig r((seed >> 8) % 100000UL);
    r.start(kDead);
    r.run(kDead, 30);
    r.watch.finishDay(r.nowMs);
    bool sun = false;
    uint32_t left = 0;
    for (int day = 0; day < 40; ++day) {
      const uint32_t darkBefore = r.watch.darkSec();
      bool turnedSteady = false;
      seed = seed * 1664525UL + 1013904223UL;
      const uint32_t polls = 3 + (seed >> 8) % 58;
      for (uint32_t i = 0; i < polls; ++i) {
        if (left == 0) {
          sun = !sun;
          seed = seed * 1664525UL + 1013904223UL;
          left = 1 + (seed >> 8) % 15;
        }
        --left;
        seed = seed * 1664525UL + 1013904223UL;
        const uint32_t chance = (seed >> 8) % 1000;
        // Now and then a poll comes 16 to 26 minutes after the one before, which is a gap.
        const uint32_t stepMs = chance < 40 ? 960000UL + chance * 15000UL : kMinuteMs + chance;
        const uint32_t before = r.watch.darkSec();
        r.after(stepMs, sun ? kSun : kDead);
        if (before > 0 && r.watch.darkSec() == 0) {
          turnedSteady = true;
          CHECK(r.watch.today().sunSec >= SUN_BACK_SEC);
        }
      }
      const uint32_t darkAfter = r.watch.darkSec();
      const Day d = r.watch.finishDay(r.nowMs);
      // The day as the server has it, were it one that polls covered whole.
      DayMark mark;
      memset(&mark, 0, sizeof(mark));
      mark.seenMin = 1440;
      mark.sunMin = (uint16_t)minutesOf(d.sunSec);
      if (d.sunSec < SUN_BACK_SEC) {
        ++shortDays;
        CHECK(!turnedSteady);
        CHECK(darkAfter == darkBefore + d.seenSec);
        // (The report's minutes are rounded: 570 seconds and more read as ten minutes.)
        CHECK(noSteadySun(mark) == (d.sunSec < 570));
      } else {
        CHECK(!noSteadySun(mark));
        if (turnedSteady) {
          ++steadyDays;
        }
      }
      if (sun && left > 0) {
        ++across;
      }
    }
  }
  CHECK(shortDays > 3000 && steadyDays > 300 && across > 1500);
}

// A reading of two watches that were given the same polls: the same, or both not a number.
static bool sameReadingOfPolls(float a, float b) { return (isnan(a) && isnan(b)) || a == b; }

// What two watches keep in their state besides their days: the time without steady sun, the
// time since the alarm, the alarm's figures so far, whether the alarm is on, and the event that is
// owed, with a return's readings (the other events have none). (Their runs of sun are held by the
// events they give.)
static bool sameBesidesTheDay(const Watch &a, const Watch &b) {
  const State &x = a.state();
  const State &y = b.state();
  return x.darkSec == y.darkSec && x.sinceAlertSec == y.sinceAlertSec && x.windowSunSec == y.windowSunSec &&
         x.windowMaxV == y.windowMaxV && x.alert == y.alert && x.owed.event == y.owed.event &&
         x.owed.darkSec == y.owed.darkSec && x.owed.panelMaxV == y.owed.panelMaxV && x.owed.sunSec == y.owed.sunSec &&
         (x.owed.event != EVENT_BACK ||
          (sameReadingOfPolls(x.owed.back.batteryVolts, y.owed.back.batteryVolts) &&
           sameReadingOfPolls(x.owed.back.panelVolts, y.owed.back.panelVolts) &&
           sameReadingOfPolls(x.owed.back.chargeAmps, y.owed.back.chargeAmps)));
}

// A day begins at the daily report that ends the day before (the review's twelfth round): the
// first poll after that report stands in the new day only for the time since it. The time from
// the last poll before the report to the report is in neither day, and the time without steady
// sun counts all of it.
// (Before, the first poll after a report gave the new day the whole of its time: with polls an
// hour apart and a report at 06:59, a poll with sun at 07:00 gave a day of one minute an hour of
// sun.)
static void testDayBeginsAtItsReport() {
  // The review's case: polls an hour apart at "06:00" and "07:00", the report at "06:59".
  {
    Rig rig;
    rig.watch.setPollInterval(3600000UL);
    rig.start(kNight);
    rig.after(3600000UL, kSun);  // 06:00, the hour before it with sun
    const Day ended = rig.watch.finishDay(rig.nowMs + 59UL * kMinuteMs);
    CHECK(ended.seenSec == 3600 && ended.sunSec == 3600);
    CHECK(empty(rig.watch.today()));
    CHECK(rig.watch.darkSec() == 3600);
    rig.after(3600000UL, kSun);  // 07:00
    CHECK(rig.watch.today().seenSec == 60);
    CHECK(rig.watch.today().sunSec == 60);
    // Its readings are the new day's.
    CHECK(near(rig.watch.today().panelMaxV, 18.5, 1e-4));
    CHECK(near(rig.watch.today().bestW, 13.6 * 2.4, 1e-3));
    // The time without steady sun takes its whole hour, as before: a run of sun starts over with
    // the day, so this poll begins one.
    CHECK(rig.watch.darkSec() == 7200);
    // The next poll stands for its own hour in the day, and makes the sun steady.
    rig.after(3600000UL, kSun);
    CHECK(rig.watch.today().seenSec == 3660 && rig.watch.today().sunSec == 3660);
    CHECK(rig.watch.darkSec() == 0);
    // Without sun at 07:00 the day has the minute, without sun.
    Rig dark;
    dark.watch.setPollInterval(3600000UL);
    dark.start(kNight);
    dark.after(3600000UL, kSun);
    dark.watch.finishDay(dark.nowMs + 59UL * kMinuteMs);
    dark.after(3600000UL, kDead);
    CHECK(dark.watch.today().seenSec == 60 && dark.watch.today().sunSec == 0);
    CHECK(dark.watch.darkSec() == 7200);
  }

  // A report at the time of the last poll: the next poll's time is all the new day's.
  {
    Rig rig;
    rig.start(kNight);
    rig.run(kNight, 3);
    rig.watch.finishDay(rig.nowMs);
    rig.run(kSun, 1);
    CHECK(rig.watch.today().seenSec == 60 && rig.watch.today().sunSec == 60);
  }
  // A report at the very time of the next poll: none of it. That poll's sun is then before the
  // day has covered any time, and is not counted (Watch::addPoll()); its readings are.
  {
    Rig rig;
    rig.start(kNight);
    rig.run(kNight, 3);
    rig.watch.finishDay(rig.nowMs + kMinuteMs);
    rig.run(kSun, 1);
    CHECK(rig.watch.today().seenSec == 0 && rig.watch.today().sunSec == 0);
    CHECK(near(rig.watch.today().panelMaxV, 18.5, 1e-4));
    CHECK(rig.watch.darkSec() == 4 * 60);
    rig.run(kSun, 1);
    CHECK(rig.watch.today().seenSec == 60 && rig.watch.today().sunSec == 60);
  }
  // A report a second before the next poll: that second.
  {
    Rig rig;
    rig.start(kNight);
    rig.run(kNight, 3);
    rig.watch.finishDay(rig.nowMs + kMinuteMs - 1000UL);
    rig.run(kSun, 1);
    CHECK(rig.watch.today().seenSec == 1 && rig.watch.today().sunSec == 1);
  }
  // A report whose time is not between the poll before and the poll after changes nothing: one
  // that is after the poll, and one before the poll before. (The client gives the watch a poll
  // after a report that came after the poll's reading only where its flash copy reads late, just
  // after restore(), when that poll stands for no time whatever the report.)
  for (int way = 0; way < 2; ++way) {
    Rig rig;
    rig.start(kNight);
    rig.run(kNight, 3);
    rig.watch.finishDay(way == 0 ? rig.nowMs + 2 * kMinuteMs : rig.nowMs - 30000UL);
    rig.run(kSun, 1);
    CHECK(rig.watch.today().seenSec == 60 && rig.watch.today().sunSec == 60);
  }
  // The poll after the report comes after a gap: it stands for no time, in either sense, and the
  // poll after it for its own minute.
  {
    Rig rig;
    rig.start(kNight);
    rig.run(kNight, 3);
    rig.watch.finishDay(rig.nowMs + 30000UL);
    rig.after(STEP_CAP_MS + 1, kSun);
    CHECK(rig.watch.today().seenSec == 0 && rig.watch.today().sunSec == 0);
    CHECK(rig.watch.darkSec() == 3 * 60);
    rig.run(kSun, 1);
    CHECK(rig.watch.today().seenSec == 60 && rig.watch.today().sunSec == 60);
  }
  // Two reports between two polls: the day begins at the later one, and the day between them
  // holds nothing.
  {
    Rig rig;
    rig.start(kNight);
    rig.run(kNight, 3);
    rig.watch.finishDay(rig.nowMs + 10000UL);
    const Day between = rig.watch.finishDay(rig.nowMs + 40000UL);
    CHECK(empty(between));
    rig.run(kNight, 1);
    CHECK(rig.watch.today().seenSec == 20);
    CHECK(rig.watch.darkSec() == 4 * 60);
  }
  // A poll that is passed over between the report and the next poll (it has no battery
  // voltage) leaves the report where it is: the poll after it stands in the day for the time
  // since the report.
  {
    Rig rig;
    rig.start(kNight);
    rig.run(kNight, 3);
    rig.watch.finishDay(rig.nowMs + 20000UL);
    rig.after(kMinuteMs, sampleOf(NAN, 18.5f, 2.4f));
    CHECK(empty(rig.watch.today()));
    rig.after(kMinuteMs, kSun);
    CHECK(rig.watch.today().seenSec == 100 && rig.watch.today().sunSec == 100);
    CHECK(rig.watch.darkSec() == 5 * 60);
  }
  // After a restart (restore()) or a stop of the polls (pollsStopped()) the first poll stands for
  // no time whatever the report: and the poll after it for its own minute, all of it the day's.
  for (int way = 0; way < 2; ++way) {
    Rig rig;
    rig.start(kNight);
    rig.run(kNight, 3);
    rig.watch.finishDay(rig.nowMs + 20000UL);
    if (way == 0) {
      const State kept = rig.watch.state();
      rig.watch.restore(kept);
    } else {
      rig.watch.pollsStopped();
    }
    rig.run(kSun, 1);
    CHECK(rig.watch.today().seenSec == 0);
    rig.run(kSun, 1);
    CHECK(rig.watch.today().seenSec == 60 && rig.watch.today().sunSec == 60);
  }
  // A report begins the day once: the poll after it is the first after the report, and no later
  // one is. A client that sends no report for 49.7 days (2^32 ms, after which millis() comes round
  // to the report's time again) counts the poll that comes round to it whole.
  {
    Rig rig;
    rig.start(kNight);
    rig.run(kNight, 3);
    rig.watch.finishDay(rig.nowMs + 20000UL);
    rig.run(kNight, 1);
    CHECK(rig.watch.today().seenSec == 40);
    // 71,583 polls a minute apart: the last of them is the first after the report's time comes
    // round (71,583.12 minutes after the poll before the report).
    rig.run(kNight, 71583UL);
    CHECK(rig.watch.today().seenSec == 40UL + 71583UL * 60UL);
  }
  // Parts of a second: with polls 61.5 seconds apart the watch counts 61 and 62 seconds in turn,
  // carrying the half second over. A report 0.7 seconds after a poll that left half a second
  // over: a whole second ends before the report, so the new day has 61 of the next poll's 62.
  {
    Rig rig;
    rig.start(kNight);
    rig.after(61500UL, kNight);
    CHECK(rig.watch.today().seenSec == 61);
    rig.watch.finishDay(rig.nowMs + 700UL);
    rig.after(61500UL, kNight);
    CHECK(rig.watch.today().seenSec == 61);
    CHECK(rig.watch.darkSec() == 123);
    rig.after(61500UL, kNight);
    CHECK(rig.watch.today().seenSec == 122);
    // A report 0.3 seconds after it: no whole second ends before the report, and the day has
    // all 62.
    Rig other;
    other.start(kNight);
    other.after(61500UL, kNight);
    other.watch.finishDay(other.nowMs + 300UL);
    other.after(61500UL, kNight);
    CHECK(other.watch.today().seenSec == 62);
  }

  // Reports at half past the hour with polls on the hour, day after day: each day after the first
  // has 23.5 hours of polls, the half hour from its last poll to its report being in neither, and
  // the server judges it. All else is the same as with reports at the polls: the time without
  // steady sun, the alarm and its repeats, and their figures.
  {
    Rig rig;
    rig.watch.setPollInterval(3600000UL);
    Rig atPolls;
    atPolls.watch.setPollInterval(3600000UL);
    rig.start(kDead);
    atPolls.start(kDead);
    for (int day = 0; day < 5; ++day) {
      for (int hour = 0; hour < 24; ++hour) {
        rig.after(3600000UL, kDead);
        atPolls.after(3600000UL, kDead);
        CHECK(sameBesidesTheDay(rig.watch, atPolls.watch));
      }
      const Day d = rig.watch.finishDay(rig.nowMs + 1800000UL);
      const Day p = atPolls.watch.finishDay(atPolls.nowMs);
      CHECK(p.seenSec == 24 * kHourSec);
      CHECK(d.seenSec == (day == 0 ? 24 * kHourSec : 24 * kHourSec - 1800));
      CHECK(rig.watch.darkSec() == atPolls.watch.darkSec());
      CHECK(rig.dark == atPolls.dark && rig.stillDark == atPolls.stillDark);
      DayMark mark;
      memset(&mark, 0, sizeof(mark));
      mark.seenMin = (uint16_t)minutesOf(d.seenSec);
      CHECK(judged(mark));
    }
    CHECK(rig.dark == 1 && rig.stillDark == 3);  // at 26 hours, then at 50, 74 and 98
    // The sun comes back: both owe the return, with what its poll read (the panel's voltage,
    // which it did not read, is not a number in both).
    for (int hour = 0; hour < 3; ++hour) {
      rig.after(3600000UL, sampleOf(13.4f, NAN, 2.0f));
      atPolls.after(3600000UL, sampleOf(13.4f, NAN, 2.0f));
      CHECK(sameBesidesTheDay(rig.watch, atPolls.watch));
    }
    CHECK(rig.back == 1 && atPolls.back == 1 && rig.watch.owed().event == EVENT_BACK &&
          isnan(rig.watch.owed().back.panelVolts) && rig.watch.owed().back.chargeAmps == 2.0f);
  }

  // By chance: two watches given the same polls, whole seconds apart, and their reports at the
  // last poll or up to a minute after it. What they keep besides their days is the same in both
  // (sameBesidesTheDay()), and so are the events they give. The day of the watch whose report
  // came later than its last poll lacks the seconds from that poll to the report, with sun when
  // the poll after showed it, and only those: unless the poll after came after a gap, which
  // stands for no time in either.
  uint32_t seed = 20261207UL;
  unsigned split = 0;
  unsigned gaps = 0;
  for (int round = 0; round < 50; ++round) {
    seed = seed * 1664525UL + 1013904223UL;
    Rig a((seed >> 8) % 100000UL * 1000UL);
    Rig b(a.nowMs);
    a.start(kDead);
    b.start(kDead);
    bool sun = false;
    uint32_t left = 0;
    uint32_t reportSec = 0;  // how long after its last poll b's report came
    for (int day = 0; day < 30; ++day) {
      seed = seed * 1664525UL + 1013904223UL;
      const uint32_t polls = 20 + (seed >> 8) % 400;
      for (uint32_t i = 0; i < polls; ++i) {
        if (left == 0) {
          sun = !sun;
          seed = seed * 1664525UL + 1013904223UL;
          left = 1 + (seed >> 8) % 90;
        }
        --left;
        seed = seed * 1664525UL + 1013904223UL;
        const uint32_t chance = (seed >> 8) % 1000;
        const uint32_t stepSec = chance < 15 ? 901 + chance * 60 : 60 + chance % 200;
        const Day aBefore = a.watch.today();
        const Day bBefore = b.watch.today();
        a.after(stepSec * 1000UL, sun ? kSun : kDead);
        b.after(stepSec * 1000UL, sun ? kSun : kDead);
        CHECK(sameBesidesTheDay(a.watch, b.watch) && a.events() == b.events());
        if (i == 0) {
          const bool gap = stepSec > 900;
          const uint32_t lacks = gap ? 0 : reportSec;
          CHECK(a.watch.today().seenSec - aBefore.seenSec == (gap ? 0 : stepSec));
          CHECK(b.watch.today().seenSec - bBefore.seenSec == (gap ? 0 : stepSec - lacks));
          CHECK(a.watch.today().sunSec - b.watch.today().sunSec == (sun ? lacks : 0));
          if (lacks > 0) ++split;
          if (gap) ++gaps;
        } else {
          CHECK(a.watch.today().seenSec - aBefore.seenSec == b.watch.today().seenSec - bBefore.seenSec);
        }
      }
      seed = seed * 1664525UL + 1013904223UL;
      reportSec = (seed >> 8) % 60;  // before the next poll, which comes a minute or more after
      const Day da = a.watch.finishDay(a.nowMs);
      const Day db = b.watch.finishDay(b.nowMs + reportSec * 1000UL);
      CHECK(db.seenSec <= da.seenSec && db.sunSec <= da.sunSec);
      CHECK(db.sunSec <= db.seenSec);
    }
  }
  CHECK(split > 1300 && gaps > 10);
}

static void testCountersDoNotWrap() {
  State s;
  memset(&s, 0, sizeof(s));
  s.day.seenSec = 0xFFFFFFF0UL;
  s.day.sunSec = 0xFFFFFFF0UL;
  s.darkSec = 0xFFFFFFF0UL;
  s.sinceAlertSec = 100;
  s.alert = true;
  Rig rig;
  rig.watch.restore(s);
  rig.start(kDead);
  rig.run(kDead, 2);
  CHECK(rig.watch.today().seenSec == 0xFFFFFFFFUL);
  CHECK(rig.watch.today().sunSec == 0xFFFFFFF0UL);
  CHECK(rig.watch.darkSec() == 0xFFFFFFFFUL);
  rig.run(kSun, 11);
  CHECK(rig.back == 1);
  CHECK(rig.last.darkSec == 0xFFFFFFFFUL);
  CHECK(rig.watch.today().sunSec == 0xFFFFFFFFUL);
}

// ---------------------------------------------------------------------------------------------
// The watch: its flash copy
// ---------------------------------------------------------------------------------------------

// Two readings of a poll, the one as the flash copy gives it back: both not a number (not taken),
// or both numbers to within the copy's two decimals.
static bool sameReading(float a, float b) {
  return (isnan(a) && isnan(b)) || (!isnan(a) && !isnan(b) && near(a, b, 0.006));
}

// The return's readings count for EVENT_BACK only: the other events have none.
static bool sameChange(const Change &a, const Change &b) {
  return a.event == b.event && a.darkSec == b.darkSec && near(a.panelMaxV, b.panelMaxV, 0.006) &&
         a.voltsRead == b.voltsRead && a.sunSec == b.sunSec &&
         (a.event != EVENT_BACK ||
          (sameReading(a.back.batteryVolts, b.back.batteryVolts) && sameReading(a.back.panelVolts, b.back.panelVolts) &&
           sameReading(a.back.chargeAmps, b.back.chargeAmps)));
}

// The half hours, with the watt-seconds as the flash copy keeps them: whole.
static bool sameSlots(const Slots &a, const Slots &b) {
  if (a.hand != b.hand || a.nowSeenSec != b.nowSeenSec || a.nowSunSec != b.nowSunSec ||
      !near(a.nowWattSec, b.nowWattSec, 0.51)) {
    return false;
  }
  for (uint8_t i = 0; i < SLOTS; ++i) {
    if (a.seenSec[i] != b.seenSec[i] || a.sunSec[i] != b.sunSec[i] || !near(a.wattSec[i], b.wattSec[i], 0.51)) {
      return false;
    }
  }
  return true;
}

static bool sameState(const State &a, const State &b) {
  return a.day.seenSec == b.day.seenSec && a.day.sunSec == b.day.sunSec &&
         near(a.day.panelMaxV, b.day.panelMaxV, 0.006) && near(a.day.bestW, b.day.bestW, 0.006) &&
         a.day.useSec == b.day.useSec && near(a.day.useWattSec, b.day.useWattSec, 0.51) &&
         a.darkSec == b.darkSec && a.sinceAlertSec == b.sinceAlertSec && a.windowSunSec == b.windowSunSec &&
         near(a.windowMaxV, b.windowMaxV, 0.006) && a.windowVoltsRead == b.windowVoltsRead && a.alert == b.alert &&
         sameChange(a.owed, b.owed) && sameSlots(a.slots, b.slots);
}

static bool nothingOwed(const Watch &watch) {
  const Change &owed = watch.owed();
  return owed.event == EVENT_NONE && owed.darkSec == 0 && owed.panelMaxV == 0.0f && !owed.voltsRead &&
         owed.sunSec == 0;
}

static void testStateRoundTrip() {
  // A watch in the middle of an alarm, with every member in use.
  Rig rig;
  rig.start(kNight);
  runDay(rig, healthyDay);
  rig.watch.finishDay(rig.nowMs);
  rig.run(kDead, 19 * 60);
  CHECK(rig.dark == 1);
  rig.run(sampleOf(12.4f, 10.37f, 0.0f), 30);
  rig.run(kSun, 2);
  rig.run(sampleOf(12.4f, 14.2f, 4.321f), 1);  // charge without the margin: sun by the current
  rig.run(kDead, 1);
  const State before = rig.watch.state();
  CHECK(before.alert);
  CHECK(before.sinceAlertSec == 34 * 60);
  CHECK(before.windowSunSec == 180);
  CHECK(near(before.windowMaxV, 18.5, 1e-4));
  CHECK(near(before.day.bestW, 12.4 * 4.321, 1e-3));

  JsonDocument doc;
  writeState(rig.watch, doc.to<JsonObject>());
  char text[STATE_JSON_MAX + 1];
  const size_t length = serializeJson(doc, text, sizeof(text));
  CHECK(length > 0 && length <= STATE_JSON_MAX);

  JsonDocument parsed;
  CHECK(deserializeJson(parsed, text) == DeserializationError::Ok);
  Rig restored;
  CHECK(readState(parsed.as<JsonObjectConst>(), &restored.watch));
  CHECK(sameState(restored.watch.state(), before));

  // After a restart the first poll stands for no time, whatever millis() says, ...
  restored.nowMs = 123456789UL;
  restored.start(kDead);
  CHECK(restored.watch.state().darkSec == before.darkSec);
  // ... the repeat comes when it was due, ...
  restored.run(kDead, 24 * 60 - 34 - 1);
  CHECK(restored.stillDark == 0);
  restored.run(kDead, 1);
  CHECK(restored.stillDark == 1);
  // ... and steady sun has to show again in full: a run of sun does not carry over, also when
  // the copy is read into a watch that has one.
  Rig mid;
  mid.start(kNight);
  mid.run(kDead, 27 * 60);
  mid.run(kSun, 9);
  JsonDocument midDoc;
  writeState(mid.watch, midDoc.to<JsonObject>());
  CHECK(readState(midDoc.as<JsonObjectConst>(), &mid.watch));
  const uint32_t darkBefore = mid.watch.darkSec();
  // The first poll after it stands for no time, whenever it comes.
  mid.nowMs += 10 * kMinuteMs;
  mid.poll(kSun);
  CHECK(mid.watch.darkSec() == darkBefore);
  mid.run(kSun, 9);
  CHECK(mid.back == 0);
  mid.run(kSun, 1);
  CHECK(mid.back == 1);
}

static bool sameSample(const Sample &a, const Sample &b) {
  return sameReading(a.batteryVolts, b.batteryVolts) && sameReading(a.panelVolts, b.panelVolts) &&
         sameReading(a.chargeAmps, b.chargeAmps);
}

// A watch whose alarm came, then the sun's return at `returning`, the poll that makes the sun
// steady (ten minutes of polls with sun before it).
static void returnAt(Rig &rig, const Sample &returning) {
  rig.start(kNight);
  rig.run(kDead, 27 * 60);
  CHECK(rig.dark == 1);
  rig.run(kSun, 10);
  CHECK(rig.back == 0);
  rig.run(returning, 1);
  CHECK(rig.back == 1 && rig.last.event == EVENT_BACK);
}

// The sun's return keeps what the poll that brought it back read (the review's fourteenth
// round): its note gives those readings however late it is made, at a poll that may have no sun,
// and after a restart through the flash copy (readingsToTell()). An alarm gives what the poll of
// now read.
static void testReturnReadings() {
  const Sample returning = sampleOf(13.71f, 18.64f, 2.53f);
  Rig rig;
  returnAt(rig, returning);
  CHECK(sameSample(rig.last.back, returning));
  CHECK(sameChange(rig.watch.owed(), rig.last));
  // The note is not made yet; polls in the dark come.
  rig.run(kDead, 3);
  CHECK(rig.watch.owed().event == EVENT_BACK && sameSample(rig.watch.owed().back, returning));
  CHECK(sameSample(readingsToTell(rig.watch.owedNow(), kDead), returning));
  // ... also at a poll with sun that read other figures.
  CHECK(sameSample(readingsToTell(rig.watch.owedNow(), kSun), returning));
  // An alarm has no readings of its own, and gives the poll's of now: it tells of the time until
  // now. So does a repeat.
  Rig dark;
  dark.start(kNight);
  dark.run(kDead, 26 * 60);
  CHECK(dark.dark == 1 && dark.last.event == EVENT_DARK);
  CHECK(isnan(dark.last.back.batteryVolts) && isnan(dark.last.back.panelVolts) && isnan(dark.last.back.chargeAmps));
  CHECK(sameSample(readingsToTell(dark.watch.owedNow(), kDead), kDead));
  dark.run(kDead, 24 * 60);
  CHECK(dark.stillDark == 1 && dark.last.event == EVENT_STILL_DARK);
  CHECK(sameSample(readingsToTell(dark.last, sampleOf(12.1f, NAN, 0.0f)), sampleOf(12.1f, NAN, 0.0f)));
  // The sun's return that comes at once has the same readings as the poll it is made at.
  CHECK(sameSample(readingsToTell(rig.last, returning), returning));
  // A reading that the return's poll did not take stays out of its note, whatever the poll of
  // now read.
  for (int without = 0; without < 2; ++without) {
    const Sample lacking = without == 0 ? sampleOf(13.2f, NAN, 3.0f) : sampleOf(13.2f, 18.4f, NAN);
    Rig partial;
    returnAt(partial, lacking);
    partial.run(kDead, 1);
    const Sample told = readingsToTell(partial.watch.owedNow(), kDead);
    CHECK(sameSample(told, lacking));
    CHECK(isnan(without == 0 ? told.panelVolts : told.chargeAmps));
  }

  // The flash copy keeps them with the return, to two decimals.
  JsonDocument doc;
  writeState(rig.watch, doc.to<JsonObject>());
  char textBuf[STATE_JSON_MAX + 1];
  serializeJson(doc, textBuf, sizeof(textBuf));
  CHECK(strstr(textBuf, ",\"ev\":3,\"evD\":97860,\"evS\":0,\"evB\":13.71,\"evA\":18.64,\"evI\":2.53}") != nullptr);
  Watch read;
  CHECK(readState(doc.as<JsonObjectConst>(), &read));
  CHECK(sameChange(read.owed(), rig.watch.owed()));
  CHECK(sameSample(readingsToTell(read.owedNow(), kDead), returning));
  // A reading that the poll did not take is not in the copy, and comes back as not a number.
  Rig noPanel;
  returnAt(noPanel, sampleOf(13.2f, NAN, 3.0f));
  JsonDocument noPanelDoc;
  writeState(noPanel.watch, noPanelDoc.to<JsonObject>());
  CHECK(!noPanelDoc["evB"].isNull() && noPanelDoc["evA"].isNull() && !noPanelDoc["evI"].isNull());
  Watch noPanelRead;
  CHECK(readState(noPanelDoc.as<JsonObjectConst>(), &noPanelRead));
  CHECK(sameChange(noPanelRead.owed(), noPanel.watch.owed()) && isnan(noPanelRead.owed().back.panelVolts));
  // The copy of an alarm has none: an alarm has no readings of its own.
  JsonDocument darkDoc;
  writeState(dark.watch, darkDoc.to<JsonObject>());
  CHECK(darkDoc["ev"].as<int>() == EVENT_DARK && darkDoc["evB"].isNull() && darkDoc["evA"].isNull() &&
        darkDoc["evI"].isNull());
  // ... and one that has them anyway is read without them.
  darkDoc["evB"] = 13.2;
  Watch darkRead;
  CHECK(readState(darkDoc.as<JsonObjectConst>(), &darkRead));
  CHECK(darkRead.owed().event == EVENT_DARK && isnan(darkRead.owed().back.batteryVolts));

  // A copy of the version before keeps no readings: the return is owed all the same, and its note
  // gives the battery's of the poll of now, and neither of the other two.
  JsonDocument older;
  CHECK(deserializeJson(older, textBuf) == DeserializationError::Ok);
  older.remove("evB");
  older.remove("evA");
  older.remove("evI");
  Watch olderRead;
  CHECK(readState(older.as<JsonObjectConst>(), &olderRead));
  CHECK(olderRead.owed().event == EVENT_BACK && olderRead.owed().darkSec == rig.watch.owed().darkSec);
  CHECK(isnan(olderRead.owed().back.batteryVolts) && isnan(olderRead.owed().back.panelVolts) &&
        isnan(olderRead.owed().back.chargeAmps));
  const Sample olderTold = readingsToTell(olderRead.owedNow(), kSun);
  CHECK(olderTold.batteryVolts == kSun.batteryVolts && isnan(olderTold.panelVolts) && isnan(olderTold.chargeAmps));
  // A JSON null is no reading either.
  JsonDocument nulls;
  CHECK(deserializeJson(nulls, textBuf) == DeserializationError::Ok);
  nulls["evA"] = nullptr;
  Watch nullsRead;
  CHECK(readState(nulls.as<JsonObjectConst>(), &nullsRead));
  CHECK(nullsRead.owed().event == EVENT_BACK && isnan(nullsRead.owed().back.panelVolts) &&
        sameReading(nullsRead.owed().back.batteryVolts, 13.71f));

  // One that is no reading makes the copy one that this version does not read, and leaves the
  // watch as it was.
  const char *const kKeys[] = {"evB", "evA", "evI"};
  for (size_t k = 0; k < 3; ++k) {
    for (int bad = 0; bad < 5; ++bad) {
      JsonDocument damaged;
      CHECK(deserializeJson(damaged, textBuf) == DeserializationError::Ok);
      switch (bad) {
        case 0: damaged[kKeys[k]] = -0.01; break;
        case 1: damaged[kKeys[k]] = 200.01; break;
        case 2: damaged[kKeys[k]] = "13.2"; break;
        case 3: damaged[kKeys[k]] = true; break;
        default: damaged[kKeys[k]].to<JsonArray>().add(13.2); break;
      }
      Watch untouched;
      CHECK(!readState(damaged.as<JsonObjectConst>(), &untouched));
      CHECK(nothingOwed(untouched) && untouched.darkSec() == 0);
    }
    // The edges are readings.
    JsonDocument edges;
    CHECK(deserializeJson(edges, textBuf) == DeserializationError::Ok);
    edges[kKeys[k]] = 0;
    Watch edgeRead;
    CHECK(readState(edges.as<JsonObjectConst>(), &edgeRead));
    edges[kKeys[k]] = 200;
    CHECK(readState(edges.as<JsonObjectConst>(), &edgeRead));
  }
  // Readings beyond what the copy takes are written at its edges, so that it always reads back.
  State wild;
  memset(&wild, 0, sizeof(wild));
  wild.owed.event = EVENT_BACK;
  wild.owed.darkSec = 30 * kHourSec;
  wild.owed.back = sampleOf(250.0f, -1.0f, 1000.0f);
  Watch wildWatch;
  wildWatch.restore(wild);
  JsonDocument wildDoc;
  writeState(wildWatch, wildDoc.to<JsonObject>());
  CHECK(near(wildDoc["evB"].as<double>(), 200.0, 1e-9) && near(wildDoc["evA"].as<double>(), 0.0, 1e-9) &&
        near(wildDoc["evI"].as<double>(), 200.0, 1e-9));
  Watch wildRead;
  CHECK(readState(wildDoc.as<JsonObjectConst>(), &wildRead));
}

static void testStateRejects() {
  Rig rig;
  rig.start(kNight);
  rig.run(kDead, 27 * 60);
  rig.run(kSun, 3);
  rig.run(kDead, 1);
  // The alarm is on and told: a copy that owes nothing, so that each member below is refused by
  // its own check and not by one of the event that is owed.
  CHECK(rig.watch.alert());
  rig.watch.said();
  JsonDocument good;
  writeState(rig.watch, good.to<JsonObject>());
  CHECK(good["ev"].isNull() && good["al"].as<int>() == 1);
  Watch fresh;
  CHECK(readState(good.as<JsonObjectConst>(), &fresh));

  // Each of these changes one member to something the watch cannot have written.
  struct Bad {
    const char *key;
    const char *json;
  };
  const Bad kBad[] = {
      {"ver", "2"},      {"ver", "0"},       {"ver", "\"1\""},  {"ver", "null"},    {"seen", "-1"},
      {"seen", "1.5"},
      {"seen", "\"x\""}, {"seen", "4294967296"}, {"sun", "null"}, {"sun", "999999999"}, {"vMax", "-0.1"},
      {"vMax", "200.5"}, {"vMax", "\"12\""}, {"wMax", "-1"},      {"wMax", "20001"},  {"dark", "-5"},
      {"dark", "true"},  {"al", "2"},        {"al", "-1"},        {"al", "\"1\""},    {"rep", "null"},
      {"rep", "999999999"}, {"dV", "1e9"},   {"dV", "\"0.3\""},   {"dV", "true"},     {"dV", "-0.1"},
      {"dSun", "-1"},       {"dSun", "999999999"},
  };
  for (size_t i = 0; i < sizeof(kBad) / sizeof(kBad[0]); ++i) {
    JsonDocument doc;
    doc.set(good);
    JsonDocument value;
    CHECK(deserializeJson(value, kBad[i].json) == DeserializationError::Ok);
    doc[kBad[i].key] = value;
    Watch watch;
    const bool taken = readState(doc.as<JsonObjectConst>(), &watch);
    CHECK(!taken);
    if (taken) {
      printf("  taken: %s = %s\n", kBad[i].key, kBad[i].json);
    }
    CHECK(watch.state().darkSec == 0 && !watch.alert());
  }
  // A member missing.
  const char *const kKeys[] = {"ver", "seen", "sun", "vMax", "wMax", "dark", "al", "rep", "dSun"};
  for (size_t i = 0; i < sizeof(kKeys) / sizeof(kKeys[0]); ++i) {
    JsonDocument doc;
    doc.set(good);
    doc.remove(kKeys[i]);
    Watch watch;
    CHECK(!readState(doc.as<JsonObjectConst>(), &watch));
  }
  // ... but for the highest voltage of an alarm's time, which is there only where a poll of it
  // read the panel's voltage (here the telling has just ended that time, and the copy has none):
  // without it, or null, none was.
  CHECK(good["dV"].isNull());
  for (int form = 0; form < 3; ++form) {
    JsonDocument doc;
    doc.set(good);
    if (form == 1) {
      doc["dV"] = nullptr;
    } else if (form == 2) {
      doc["dV"] = 0.3;
    }
    Watch watch;
    CHECK(readState(doc.as<JsonObjectConst>(), &watch));
    CHECK(watch.state().windowVoltsRead == (form == 2));
    CHECK(near(watch.state().windowMaxV, form == 2 ? 0.3 : 0.0, 1e-6));
    CHECK(watch.state().darkSec == good["dark"].as<uint32_t>());
  }
  // Not an object at all.
  JsonDocument empty;
  Watch watch;
  CHECK(!readState(empty.as<JsonObjectConst>(), &watch));
  // A rejected copy leaves the watch as it was.
  Rig kept;
  kept.start(kNight);
  kept.run(kDead, 90);
  JsonDocument bad;
  bad.set(good);
  bad["ver"] = 9;
  CHECK(!readState(bad.as<JsonObjectConst>(), &kept.watch));
  CHECK(kept.watch.darkSec() == 90 * 60);

  // The event that is still to be told: here the alarm, after 26 hours with 3 minutes of sun.
  Rig owing;
  owing.start(kNight);
  owing.run(kDead, 25 * 60);
  owing.run(kSun, 3);
  owing.run(kDead, 57);
  CHECK(owing.dark == 1 && owing.watch.owed().sunSec == 180 && owing.watch.owed().darkSec == 26 * kHourSec);
  JsonDocument owes;
  writeState(owing.watch, owes.to<JsonObject>());
  Watch owingRead;
  CHECK(readState(owes.as<JsonObjectConst>(), &owingRead));
  CHECK(sameChange(owingRead.owed(), owing.last));
  // One member changed to what the watch cannot have written. An event that is none of the
  // three, the sun's return while the alarm is on, the alarm while it is off, more sun than time.
  const Bad kBadOwed[] = {
      {"ev", "0"},       {"ev", "4"},      {"ev", "-1"},      {"ev", "\"1\""},  {"ev", "1.5"},
      {"ev", "true"},    {"ev", "3"},      {"al", "0"},       {"evD", "-1"},     {"evD", "null"},
      {"evD", "\"x\""}, {"evD", "4294967296"}, {"evD", "179"}, {"evV", "-0.1"}, {"evV", "200.5"},
      {"evV", "true"},   {"evV", "\"1\""}, {"evS", "-1"},     {"evS", "null"},   {"evS", "93601"},
  };
  for (size_t i = 0; i < sizeof(kBadOwed) / sizeof(kBadOwed[0]); ++i) {
    JsonDocument doc;
    doc.set(owes);
    JsonDocument value;
    CHECK(deserializeJson(value, kBadOwed[i].json) == DeserializationError::Ok);
    doc[kBadOwed[i].key] = value;
    Watch watch;
    const bool taken = readState(doc.as<JsonObjectConst>(), &watch);
    CHECK(!taken);
    if (taken) {
      printf("  taken: %s = %s\n", kBadOwed[i].key, kBadOwed[i].json);
    }
    CHECK(watch.state().darkSec == 0 && !watch.alert() && nothingOwed(watch));
  }
  // The time without sun, with no sun in it: the copy is refused for that member alone, and not
  // because it would hold more sun than time.
  const char *const kBadDark[] = {"-1", "null", "\"x\"", "4294967296", "1.5", "true"};
  for (size_t i = 0; i <= sizeof(kBadDark) / sizeof(kBadDark[0]); ++i) {
    JsonDocument doc;
    doc.set(owes);
    doc["evS"] = 0;
    Watch taken;
    CHECK(readState(doc.as<JsonObjectConst>(), &taken));
    CHECK(taken.owed().event == EVENT_DARK && taken.owed().sunSec == 0);
    if (i < sizeof(kBadDark) / sizeof(kBadDark[0])) {
      JsonDocument value;
      CHECK(deserializeJson(value, kBadDark[i]) == DeserializationError::Ok);
      doc["evD"] = value;
    } else {
      doc.remove("evD");
    }
    Watch watch;
    const bool wasTaken = readState(doc.as<JsonObjectConst>(), &watch);
    CHECK(!wasTaken);
    if (wasTaken) {
      printf("  taken: evD = %s, with evS 0\n", i < sizeof(kBadDark) / sizeof(kBadDark[0]) ? kBadDark[i] : "(missing)");
    }
    CHECK(nothingOwed(watch) && !watch.alert());
  }
  // What the watch can have written is taken: the repeat in the alarm's place, and figures at
  // their limits.
  struct Fine {
    const char *key;
    const char *json;
    Event event;
  };
  const Fine kFine[] = {
      {"ev", "2", EVENT_STILL_DARK}, {"evD", "180", EVENT_DARK}, {"evS", "93600", EVENT_DARK},
      {"evV", "0", EVENT_DARK},      {"evV", "200", EVENT_DARK}, {"ev", "null", EVENT_NONE},
  };
  for (size_t i = 0; i < sizeof(kFine) / sizeof(kFine[0]); ++i) {
    JsonDocument doc;
    doc.set(owes);
    JsonDocument value;
    CHECK(deserializeJson(value, kFine[i].json) == DeserializationError::Ok);
    doc[kFine[i].key] = value;
    Watch watch;
    CHECK(readState(doc.as<JsonObjectConst>(), &watch));
    CHECK(watch.owed().event == kFine[i].event);
    CHECK(watch.alert());
  }
  // One of the two members that go with "ev" missing: not taken. "evV", the alarm's highest
  // voltage, is there only where a poll of its time read the panel's: without it (or null) the
  // alarm is owed without one. "ev" itself missing: a copy that owes nothing, whatever else it
  // holds.
  const char *const kOwedKeys[] = {"evD", "evS"};
  for (size_t i = 0; i < sizeof(kOwedKeys) / sizeof(kOwedKeys[0]); ++i) {
    JsonDocument doc;
    doc.set(owes);
    doc.remove(kOwedKeys[i]);
    Watch watch;
    CHECK(!readState(doc.as<JsonObjectConst>(), &watch));
  }
  CHECK(owingRead.owed().voltsRead && !owes["evV"].isNull());
  for (int asNull = 0; asNull < 2; ++asNull) {
    JsonDocument doc;
    doc.set(owes);
    if (asNull) {
      doc["evV"] = nullptr;
    } else {
      doc.remove("evV");
    }
    Watch watch;
    CHECK(readState(doc.as<JsonObjectConst>(), &watch));
    CHECK(watch.owed().event == EVENT_DARK && !watch.owed().voltsRead && watch.owed().panelMaxV == 0.0f);
    CHECK(watch.owed().darkSec == owing.last.darkSec && watch.owed().sunSec == owing.last.sunSec);
  }
  {
    JsonDocument doc;
    doc.set(owes);
    doc.remove("ev");
    Watch watch;
    CHECK(readState(doc.as<JsonObjectConst>(), &watch));
    CHECK(nothingOwed(watch));
    CHECK(watch.alert() && watch.darkSec() == 26 * kHourSec);
  }
  // The sun's return is owed with the alarm off: a copy that has it with the alarm on, or the
  // alarm or its repeat with the alarm off, is not taken.
  owing.run(kSun, 11);
  CHECK(owing.back == 1 && owing.watch.owed().event == EVENT_BACK && !owing.watch.alert());
  JsonDocument owesBack;
  writeState(owing.watch, owesBack.to<JsonObject>());
  CHECK(readState(owesBack.as<JsonObjectConst>(), &owingRead));
  CHECK(sameChange(owingRead.owed(), owing.last));
  const Bad kBadBack[] = {{"al", "1"}, {"ev", "1"}, {"ev", "2"}};
  for (size_t i = 0; i < sizeof(kBadBack) / sizeof(kBadBack[0]); ++i) {
    JsonDocument doc;
    doc.set(owesBack);
    JsonDocument value;
    CHECK(deserializeJson(value, kBadBack[i].json) == DeserializationError::Ok);
    doc[kBadBack[i].key] = value;
    Watch watch;
    CHECK(!readState(doc.as<JsonObjectConst>(), &watch));
    CHECK(nothingOwed(watch));
  }
}

// ---------------------------------------------------------------------------------------------
// The watch: the event that is still to be told
// ---------------------------------------------------------------------------------------------

static void testOwedEvent() {
  // A dead panel with a stray reading an hour, as in testStrayReadingsDoNotHideADeadPanel().
  Rig rig;
  rig.start(kNight);
  CHECK(nothingOwed(rig.watch));
  runDay(rig, healthyDay);
  for (int hour = 0; hour < 19; ++hour) {
    CHECK(nothingOwed(rig.watch));
    rig.run(kDead, 59);
    rig.run(hour < 18 ? kSun : kDead, 1);
  }
  CHECK(rig.dark == 1);
  // The alarm is owed from the poll that gave it ...
  CHECK(rig.watch.owed().event == EVENT_DARK);
  CHECK(rig.watch.owed().darkSec == 26 * kHourSec);
  CHECK(rig.watch.owed().sunSec == 18 * 60);
  CHECK(near(rig.watch.owed().panelMaxV, 18.5, 1e-4));
  CHECK(sameChange(rig.watch.owed(), rig.last));
  // ... over the polls after it, which add nothing to it, ...
  rig.run(kDead, 45);
  CHECK(rig.events() == 1);
  CHECK(sameChange(rig.watch.owed(), rig.last));
  CHECK(rig.watch.owed().darkSec == 26 * kHourSec);
  // ... and over a restart: the flash copy has it, as "ev" and the three members that go with it.
  JsonDocument doc;
  writeState(rig.watch, doc.to<JsonObject>());
  CHECK(doc["ev"].as<int>() == 1 && doc["evD"].as<uint32_t>() == 26 * kHourSec &&
        doc["evS"].as<uint32_t>() == 18 * 60);
  CHECK(near(doc["evV"].as<double>(), 18.5, 1e-9));
  CHECK(doc.as<JsonObject>().size() == 14);
  char text[STATE_JSON_MAX + 1];
  const size_t length = serializeJson(doc, text, sizeof(text));
  CHECK(length > 0 && length <= STATE_JSON_MAX);
  JsonDocument parsed;
  CHECK(deserializeJson(parsed, text) == DeserializationError::Ok);
  Rig restarted(77UL);
  CHECK(readState(parsed.as<JsonObjectConst>(), &restarted.watch));
  CHECK(sameChange(restarted.watch.owed(), rig.last));
  CHECK(sameState(restarted.watch.state(), rig.watch.state()));
  // The first poll after the restart gives no event of its own, and the alarm is still owed.
  restarted.start(kDead);
  CHECK(restarted.events() == 0);
  CHECK(sameChange(restarted.watch.owed(), rig.last));

  // Told: nothing is owed, the flash copy has none of the four members, and reads back so. The
  // alarm itself is still on.
  restarted.watch.said();
  CHECK(nothingOwed(restarted.watch));
  CHECK(restarted.watch.alert());
  CHECK(restarted.watch.darkSec() == 26 * kHourSec + 45 * 60);
  JsonDocument toldDoc;
  writeState(restarted.watch, toldDoc.to<JsonObject>());
  CHECK(toldDoc["ev"].isNull() && toldDoc["evD"].isNull() && toldDoc["evV"].isNull() && toldDoc["evS"].isNull());
  // Nor the highest voltage of the alarm's time, which the telling ended (said()).
  CHECK(toldDoc["dV"].isNull());
  CHECK(toldDoc.as<JsonObject>().size() == 9);
  Watch told;
  CHECK(readState(toldDoc.as<JsonObjectConst>(), &told));
  CHECK(nothingOwed(told));
  // Said once more, with nothing owed: nothing changes.
  const State before = restarted.watch.state();
  restarted.watch.said();
  CHECK(sameState(restarted.watch.state(), before));
  // A copy that owes nothing, read into a watch that owes something: it owes nothing.
  CHECK(!nothingOwed(rig.watch));
  CHECK(readState(toldDoc.as<JsonObjectConst>(), &rig.watch));
  CHECK(nothingOwed(rig.watch));
  // The repeat comes when it is due, told or not.
  restarted.run(kDead, 24 * 60 - 45 - 1);
  CHECK(restarted.stillDark == 0 && nothingOwed(restarted.watch));
  restarted.run(kDead, 1);
  CHECK(restarted.stillDark == 1);
  CHECK(restarted.watch.owed().event == EVENT_STILL_DARK);
  CHECK(restarted.watch.owed().darkSec == 50 * kHourSec);
  CHECK(sameChange(restarted.watch.owed(), restarted.last));

  // A newer event takes the place of one that was never told: the sun's return that of a
  // repeat, and the alarm of the next dark stretch that of a return. A repeat does not: it
  // joins the repeat before it, as it does the alarm (testAlarmNeverTold()).
  Rig next;
  next.start(kNight);
  next.run(kDead, 26 * 60);
  CHECK(next.watch.owed().event == EVENT_DARK);
  next.watch.said();
  next.run(kDead, 24 * 60);
  CHECK(next.stillDark == 1);
  CHECK(next.watch.owed().event == EVENT_STILL_DARK);
  CHECK(next.watch.owed().darkSec == 50 * kHourSec);
  next.run(kDead, 24 * 60);
  CHECK(next.dark == 1 && next.stillDark == 2);
  CHECK(next.watch.owed().event == EVENT_STILL_DARK);
  CHECK(next.watch.owed().darkSec == 74 * kHourSec);
  {
    JsonDocument stillDoc;
    writeState(next.watch, stillDoc.to<JsonObject>());
    CHECK(stillDoc["ev"].as<int>() == 2 && stillDoc["al"].as<int>() == 1);
    Watch read;
    CHECK(readState(stillDoc.as<JsonObjectConst>(), &read));
    CHECK(sameChange(read.owed(), next.last));
  }
  next.run(kSun, 11);
  CHECK(next.back == 1);
  CHECK(next.watch.owed().event == EVENT_BACK);
  CHECK(next.watch.owed().darkSec == 74 * kHourSec + 660);
  CHECK(next.watch.owed().panelMaxV == 0.0f && next.watch.owed().sunSec == 0);
  CHECK(!next.watch.alert());
  {
    JsonDocument backDoc;
    writeState(next.watch, backDoc.to<JsonObject>());
    CHECK(backDoc["ev"].as<int>() == 3 && backDoc["al"].as<int>() == 0);
    CHECK(backDoc["evD"].as<uint32_t>() == 74 * kHourSec + 660);
    Watch read;
    CHECK(readState(backDoc.as<JsonObjectConst>(), &read));
    CHECK(sameChange(read.owed(), next.last));
    CHECK(!read.alert());
  }
  // Hours of sun and the end of the day leave what is owed as it is.
  next.run(kSun, 300);
  next.watch.finishDay(next.nowMs);
  CHECK(next.watch.owed().event == EVENT_BACK && next.watch.owed().darkSec == 74 * kHourSec + 660);
  next.run(kDead, 26 * 60 - 1);
  CHECK(next.watch.owed().event == EVENT_BACK);
  next.run(kDead, 1);
  CHECK(next.dark == 2);
  CHECK(next.watch.owed().event == EVENT_DARK);
  CHECK(next.watch.owed().darkSec == 26 * kHourSec);
  CHECK(next.watch.alert());

  // A reading beyond what a copy may hold is capped in it, so that the copy still reads.
  Rig wild;
  wild.start(kNight);
  wild.run(sampleOf(300.0f, 300.5f, 0.0f), 26 * 60);
  CHECK(wild.dark == 1 && wild.watch.owed().panelMaxV > 300.0f);
  JsonDocument wildDoc;
  writeState(wild.watch, wildDoc.to<JsonObject>());
  Watch wildRead;
  CHECK(readState(wildDoc.as<JsonObjectConst>(), &wildRead));
  CHECK(wildRead.owed().event == EVENT_DARK && near(wildRead.owed().panelMaxV, VOLTS_MAX, 1e-3));
}

// The alarm itself is told once, and a repeat may be left out: the client leaves them out in
// CRITICAL_HIBERNATE. So when a repeat falls due while the alarm is still owed (the client had no
// memory for its note), the repeat joins it: what is owed stays the alarm, with the hours of now
// and the figures of both. Made a repeat, the alarm could be left out without ever having been
// told; and with the repeat's figures alone, sun in bursts that it had to tell of would be lost
// behind a day without any. The poll's own event is the repeat all the same.
static void testAlarmNeverTold() {
  // Three minutes of sun in bursts on the first day, at 18.5 V, and none after: 0.2 V.
  Rig rig;
  rig.start(kNight);
  rig.run(kDead, 12 * 60);
  rig.run(kSun, 3);
  rig.run(kDead, 14 * 60 - 3);
  CHECK(rig.dark == 1 && rig.watch.owed().event == EVENT_DARK);
  CHECK(rig.watch.owed().darkSec == 26 * kHourSec && rig.watch.owed().sunSec == 3 * 60);
  CHECK(near(rig.watch.owed().panelMaxV, 18.5, 1e-4));
  CHECK(sameChange(rig.watch.owed(), rig.last));
  // Not told for a day, in which there was no sun at all. The repeat falls due: the poll's own
  // event is the repeat, with the figures of its day, ...
  rig.run(kDead, 24 * 60 - 1);
  CHECK(rig.events() == 1 && rig.watch.owed().darkSec == 26 * kHourSec);
  rig.run(kDead, 1);
  CHECK(rig.dark == 1 && rig.stillDark == 1);
  CHECK(rig.last.event == EVENT_STILL_DARK && rig.last.darkSec == 50 * kHourSec);
  CHECK(rig.last.sunSec == 0 && near(rig.last.panelMaxV, 0.2, 1e-4));
  // ... and what is owed is the alarm still, with the hours of now and the figures of both
  // days: the sun in bursts and the 18.5 V are not lost.
  CHECK(rig.watch.owed().event == EVENT_DARK);
  CHECK(rig.watch.owed().darkSec == 50 * kHourSec);
  CHECK(rig.watch.owed().sunSec == 3 * 60);
  CHECK(near(rig.watch.owed().panelMaxV, 18.5, 1e-4));
  CHECK(rig.watch.alert());
  // The figures of the next alarm start over with the repeat, as with any.
  CHECK(rig.watch.state().sinceAlertSec == 0 && rig.watch.state().windowSunSec == 0 &&
        rig.watch.state().windowMaxV == 0.0f);
  // Its note is the alarm's, and its text tells of the bursts. The repeat's own figures would
  // have made it "no sun", of 50 hours in which there was some.
  {
    JsonDocument note;
    CHECK(writeAlert(rig.watch.owed(), note.to<JsonObject>()));
    CHECK(strcmp(note["alert"] | "", ALERT_DARK) == 0 && note["h"].as<int>() == 50 && note["sunM"].as<int>() == 3);
    Alert alert;
    CHECK(readAlert(note.as<JsonObjectConst>(), &alert));
    char text[SMS_TEXT_MAX];
    describeAlert(alert, "Silas", 12.1f, 0.2f, text, sizeof(text));
    CHECK_TEXT(text, "Silas: no steady sun on the solar panel for 50 h, only 3 min in bursts (battery 12.1V). "
                     "Look for a loose or corroded connection.");
    JsonDocument alone;
    CHECK(writeAlert(rig.last, alone.to<JsonObject>()));
    CHECK(readAlert(alone.as<JsonObjectConst>(), &alert));
    describeAlert(alert, "Silas", 12.1f, 0.2f, text, sizeof(text));
    CHECK_TEXT(text, "Silas: no sun on the solar panel for 50 h: it read 0.2V at most (battery 12.1V). "
                     "Check its fuse, breaker and cable.");
  }
  // A day more, with a minute of sun at 15 V: the sun adds up, and the highest voltage stays
  // the highest.
  rig.run(kDead, 60);
  rig.run(sampleOf(12.6f, 15.0f, 0.0f), 1);
  rig.run(kDead, 24 * 60 - 61);
  CHECK(rig.dark == 1 && rig.stillDark == 2);
  CHECK(rig.last.event == EVENT_STILL_DARK && rig.last.sunSec == 60 && near(rig.last.panelMaxV, 15.0, 1e-4));
  CHECK(rig.watch.owed().event == EVENT_DARK && rig.watch.owed().darkSec == 74 * kHourSec);
  CHECK(rig.watch.owed().sunSec == 4 * 60 && near(rig.watch.owed().panelMaxV, 18.5, 1e-4));
  // Over a restart as well: the flash copy has the alarm as owed ("ev" 1) with the figures of
  // the three days, and the watch that reads it joins the next repeat to it too.
  JsonDocument doc;
  writeState(rig.watch, doc.to<JsonObject>());
  CHECK(doc["ev"].as<int>() == 1 && doc["al"].as<int>() == 1 && doc["evD"].as<uint32_t>() == 74 * kHourSec);
  CHECK(doc["evS"].as<uint32_t>() == 4 * 60 && near(doc["evV"].as<double>(), 18.5, 1e-9));
  Rig restarted(5UL);
  CHECK(readState(doc.as<JsonObjectConst>(), &restarted.watch));
  CHECK(sameChange(restarted.watch.owed(), rig.watch.owed()));
  restarted.start(kDead);
  restarted.run(kDead, 24 * 60 - 1);
  CHECK(restarted.events() == 0);
  restarted.run(kDead, 1);
  CHECK(restarted.dark == 0 && restarted.stillDark == 1);
  CHECK(restarted.watch.owed().event == EVENT_DARK && restarted.watch.owed().darkSec == 98 * kHourSec);
  CHECK(restarted.watch.owed().sunSec == 4 * 60 && near(restarted.watch.owed().panelMaxV, 18.5, 1e-4));
  // Told at last. From then on a repeat is owed as a repeat, with the figures of its own day.
  restarted.watch.said();
  restarted.run(kDead, 24 * 60);
  CHECK(restarted.stillDark == 2);
  CHECK(restarted.watch.owed().event == EVENT_STILL_DARK && restarted.watch.owed().darkSec == 122 * kHourSec);
  CHECK(restarted.watch.owed().sunSec == 0 && near(restarted.watch.owed().panelMaxV, 0.2, 1e-4));
  CHECK(sameChange(restarted.watch.owed(), restarted.last));
  // A repeat that is not told is joined by the next one in the same way: a repeat still, with
  // the figures of both, and of a third.
  restarted.run(kDead, 60);
  restarted.run(kSun, 2);
  restarted.run(kDead, 24 * 60 - 62);
  CHECK(restarted.stillDark == 3);
  CHECK(restarted.last.sunSec == 2 * 60 && near(restarted.last.panelMaxV, 18.5, 1e-4));
  CHECK(restarted.watch.owed().event == EVENT_STILL_DARK && restarted.watch.owed().darkSec == 146 * kHourSec);
  CHECK(restarted.watch.owed().sunSec == 2 * 60 && near(restarted.watch.owed().panelMaxV, 18.5, 1e-4));
  restarted.run(kDead, 24 * 60);
  CHECK(restarted.stillDark == 4 && restarted.last.sunSec == 0 && near(restarted.last.panelMaxV, 0.2, 1e-4));
  CHECK(restarted.watch.owed().event == EVENT_STILL_DARK && restarted.watch.owed().darkSec == 170 * kHourSec);
  CHECK(restarted.watch.owed().sunSec == 2 * 60 && near(restarted.watch.owed().panelMaxV, 18.5, 1e-4));
  CHECK(restarted.dark == 0 && restarted.back == 0);

  // A client that tells each event as it comes owes nothing when the next one falls due, and
  // each has the figures of its own day, as it had.
  Rig telling;
  telling.start(kNight);
  telling.run(kDead, 12 * 60);
  telling.run(kSun, 3);
  telling.run(kDead, 14 * 60 - 3);
  CHECK(telling.dark == 1 && telling.watch.owed().sunSec == 3 * 60);
  telling.watch.said();
  telling.run(kDead, 24 * 60);
  CHECK(telling.stillDark == 1 && telling.watch.owed().event == EVENT_STILL_DARK);
  CHECK(telling.watch.owed().sunSec == 0 && near(telling.watch.owed().panelMaxV, 0.2, 1e-4));
  CHECK(sameChange(telling.watch.owed(), telling.last));

  // A client that can tell again half a day after the repeat fell due tells the alarm then,
  // late and once, and the next repeat comes a day after the one that joined it.
  Rig late;
  late.start(kNight);
  late.run(kDead, (26 + 24 + 12) * 60);
  CHECK(late.dark == 1 && late.stillDark == 1);
  CHECK(late.watch.owed().event == EVENT_DARK && late.watch.owed().darkSec == 50 * kHourSec);
  late.watch.said();
  late.run(kDead, 12 * 60 - 1);
  CHECK(late.events() == 2 && nothingOwed(late.watch));
  late.run(kDead, 1);
  CHECK(late.stillDark == 2 && late.watch.owed().event == EVENT_STILL_DARK);
  CHECK(late.watch.owed().darkSec == 74 * kHourSec);

  // The sun's return takes the place of an alarm that was never told, as of any other event:
  // "sun again after N h" is then the one word there is of that time, and a true one. ...
  Rig sunny;
  sunny.start(kNight);
  sunny.run(kDead, 26 * 60);
  CHECK(sunny.watch.owed().event == EVENT_DARK);
  sunny.run(kSun, 11);
  CHECK(sunny.back == 1 && sunny.watch.owed().event == EVENT_BACK && !sunny.watch.alert());
  // ... and the alarm of the next time without sun takes the place of a return that was never
  // told. A repeat does not join a return: there is none while the sun is back.
  sunny.run(kDead, 26 * 60);
  CHECK(sunny.dark == 2 && sunny.watch.owed().event == EVENT_DARK && sunny.watch.owed().darkSec == 26 * kHourSec);
  CHECK(sameChange(sunny.watch.owed(), sunny.last));
  sunny.run(kDead, 24 * 60);
  CHECK(sunny.dark == 2 && sunny.stillDark == 1);
  CHECK(sunny.watch.owed().event == EVENT_DARK && sunny.watch.owed().darkSec == 50 * kHourSec);

  // The sun of the two is never more than the time it is of, whatever a flash copy held: the
  // copy written after the joining must read (readState() takes none with more sun than time).
  State crafted;
  memset(&crafted, 0, sizeof(crafted));
  crafted.darkSec = 50 * kHourSec - 60;
  crafted.sinceAlertSec = DARK_REPEAT_SEC - 60;
  crafted.windowSunSec = 49 * kHourSec;
  crafted.windowMaxV = 14.0f;
  crafted.alert = true;
  crafted.owed.event = EVENT_DARK;
  crafted.owed.darkSec = 26 * kHourSec;
  crafted.owed.sunSec = 26 * kHourSec;
  crafted.owed.panelMaxV = 12.0f;
  Rig capped;
  capped.watch.restore(crafted);
  capped.start(kDead);
  capped.run(kDead, 1);
  CHECK(capped.stillDark == 1 && capped.last.sunSec == 49 * kHourSec);
  CHECK(capped.watch.owed().event == EVENT_DARK && capped.watch.owed().darkSec == 50 * kHourSec);
  CHECK(capped.watch.owed().sunSec == 50 * kHourSec && near(capped.watch.owed().panelMaxV, 14.0, 1e-4));
  {
    JsonDocument cappedDoc;
    writeState(capped.watch, cappedDoc.to<JsonObject>());
    Watch read;
    CHECK(readState(cappedDoc.as<JsonObjectConst>(), &read));
    CHECK(sameChange(read.owed(), capped.watch.owed()));
  }
  // And the two add up without wrapping.
  crafted.darkSec = 0xFFFFFFFFUL - 60;
  crafted.windowSunSec = 0xFFFFFF00UL;
  crafted.owed.darkSec = 0xFFFFFF00UL;
  crafted.owed.sunSec = 0xFFFFFF00UL;
  Rig wide;
  wide.watch.restore(crafted);
  wide.start(kDead);
  wide.run(kDead, 1);
  CHECK(wide.stillDark == 1);
  CHECK(wide.watch.owed().event == EVENT_DARK && wide.watch.owed().darkSec == 0xFFFFFFFFUL);
  CHECK(wide.watch.owed().sunSec == 0xFFFFFFFFUL);
}

// The polls stop, or start over (Watch::pollsStopped()): the first poll after that stands for no
// time and starts a run of sun over, as the first one after a start does. What the watch holds
// stays.
static void testPollsStopped() {
  // Sun at the polls on either side of ten minutes without monitoring is not steady sun: with
  // the alarm on, "sun again" must not come of it.
  Rig rig;
  rig.start(kNight);
  rig.run(kDead, 26 * 60);
  CHECK(rig.dark == 1 && rig.watch.alert());
  rig.run(kSun, 1);
  const State before = rig.watch.state();
  rig.watch.pollsStopped();
  CHECK(sameState(rig.watch.state(), before));  // figures, the time without sun, the alarm: all as they were
  rig.after(10 * kMinuteMs, kSun);
  CHECK(rig.back == 0 && rig.watch.alert());
  // The ten minutes are not time that polls covered: neither of the day nor of the time without
  // steady sun. The poll's sun counts as a second, as at any poll that stands for no time.
  CHECK(rig.watch.today().seenSec == before.day.seenSec);
  CHECK(rig.watch.today().sunSec == before.day.sunSec + 1);
  CHECK(rig.watch.darkSec() == before.darkSec);
  // Steady sun then takes ten minutes of polls from that poll on.
  rig.run(kSun, 9);
  CHECK(rig.back == 0);
  rig.run(kSun, 1);
  CHECK(rig.back == 1 && !rig.watch.alert());
  CHECK(rig.last.darkSec == before.darkSec + 600);

  // Without the stop the same two polls are steady sun (ten minutes from the one to the other,
  // within what a poll may stand for): that is what the stop is told for.
  Rig unstopped;
  unstopped.start(kNight);
  unstopped.run(kDead, 26 * 60);
  unstopped.run(kSun, 1);
  unstopped.after(10 * kMinuteMs, kSun);
  CHECK(unstopped.back == 1);

  // Polls an hour apart: a poll may then stand for three and a half hours. Three hours without
  // monitoring are not three hours without sun.
  Rig hourly;
  hourly.watch.setPollInterval(3600000UL);
  hourly.start(kNight);
  hourly.every(3600000UL, kDead, 23);
  CHECK(hourly.watch.darkSec() == 23 * kHourSec && hourly.events() == 0);
  hourly.watch.pollsStopped();
  hourly.after(3 * 3600000UL, kDead);
  CHECK(hourly.watch.darkSec() == 23 * kHourSec && hourly.events() == 0);
  CHECK(hourly.watch.today().seenSec == 23 * kHourSec);
  hourly.every(3600000UL, kDead, 2);
  CHECK(hourly.watch.darkSec() == 25 * kHourSec && hourly.events() == 0);
  hourly.every(3600000UL, kDead, 1);
  CHECK(hourly.dark == 1 && hourly.last.darkSec == 26 * kHourSec);
  // ... where a watch that is not told counts them, and gives the alarm three hours of
  // monitoring early.
  Rig untold;
  untold.watch.setPollInterval(3600000UL);
  untold.start(kNight);
  untold.every(3600000UL, kDead, 23);
  untold.after(3 * 3600000UL, kDead);
  CHECK(untold.dark == 1 && untold.last.darkSec == 26 * kHourSec);

  // What is owed stays owed over a stop, and the alarm that is on stays on.
  Rig owing;
  owing.start(kNight);
  owing.run(kDead, 26 * 60);
  const Change owed = owing.watch.owed();
  CHECK(owed.event == EVENT_DARK);
  owing.watch.pollsStopped();
  CHECK(sameChange(owing.watch.owed(), owed) && owing.watch.alert());
  owing.after(5 * kMinuteMs, kDead);
  CHECK(sameChange(owing.watch.owed(), owed) && owing.watch.darkSec() == 26 * kHourSec);

  // The leftover of a second from before the stop goes with it, as over any gap.
  Rig leftover;
  leftover.start(kNight);
  leftover.after(1500, kNight);
  leftover.after(1500, kNight);
  CHECK(leftover.watch.today().seenSec == 3);
  leftover.after(1900, kNight);
  CHECK(leftover.watch.today().seenSec == 4);  // 900 ms left over
  leftover.watch.pollsStopped();
  leftover.after(1100, kNight);
  CHECK(leftover.watch.today().seenSec == 4);
  leftover.after(1100, kNight);
  CHECK(leftover.watch.today().seenSec == 5);  // 1100 ms: one second, and not two with the 900

  // Told before any poll, twice in a row, and in every pass while no poll comes: nothing to it.
  Rig fresh;
  fresh.watch.pollsStopped();
  fresh.watch.pollsStopped();
  fresh.start(kSun);
  CHECK(fresh.watch.today().seenSec == 0 && fresh.watch.today().sunSec == 0);
  fresh.run(kSun, 10);
  CHECK(fresh.watch.today().seenSec == 600 && fresh.watch.darkSec() == 0);
  for (int pass = 0; pass < 1000; ++pass) {
    fresh.watch.pollsStopped();
  }
  fresh.run(kSun, 1);  // the first poll after: no time
  CHECK(fresh.watch.today().seenSec == 600);
  fresh.run(kSun, 1);
  CHECK(fresh.watch.today().seenSec == 660);

  // A stop in the middle of a run of sun starts the run over, however short the stop: the nine
  // minutes before it do not count toward steady sun.
  Rig mid;
  mid.start(kNight);
  mid.run(kDead, 26 * 60);
  mid.run(kSun, 10);
  CHECK(mid.back == 0);
  mid.watch.pollsStopped();
  mid.run(kSun, 10);
  CHECK(mid.back == 0);
  mid.run(kSun, 1);
  CHECK(mid.back == 1);

  // A reader that starts over every few hours, each time with a stop: the time without sun
  // still adds up, less the time around each stop, and the alarm still comes.
  Rig restarts;
  restarts.start(kNight);
  unsigned minutes = 0;
  while (restarts.dark == 0 && minutes < 40 * 60) {
    ++minutes;
    if (minutes % 180 == 0) {
      restarts.watch.pollsStopped();
    }
    restarts.run(kDead, 1);
  }
  // 179 of every 180 minutes count: after eight stops the alarm is eight minutes late.
  CHECK(restarts.dark == 1 && minutes == 26 * 60 + 8);
  CHECK(restarts.last.darkSec == 26 * kHourSec);
}

// ---------------------------------------------------------------------------------------------
// The client's JSON
// ---------------------------------------------------------------------------------------------

// Whatever the client does to its watch, in whatever order: what is owed goes with the alarm
// (an alarm or a repeat is owed only while the alarm is on, the sun's return only while it is
// off), never tells of more sun than time, changes only with an event, and the flash copy of
// every state reads back as that state. A walk by a fixed pseudo-random sequence: weather in
// long stretches with stray readings in it, polls at odd times and after gaps, readings that
// are missing (one of them, or both: a poll with the battery's voltage and neither reading is
// the one that a client passes on and the watch passes over), polls that stop, restarts from
// the flash copy, daily reports, and a client that for long stretches cannot tell what is owed
// (so that repeats join alarms never told, and alarms are told hours late). Before every poll
// the walk says how far apart the polls come, as the client does (notePanelPoll()). The walk
// keeps an account of its own of what a telling has to tell: the sun in bursts and the highest
// voltage of all the time since the telling before it. And of when there is one: an alarm or a
// repeat is not told while the sun is on, which the walk knows by the last poll that the watch
// took. What comes of a telling that was held back so is counted: the alarm with the run's sun
// as a burst, or the sun's return in its place. While the watch holds one back, the walk brings
// on what has to leave that as it is far more often than chance does: polls that are passed
// over, polls that stop, the day's end, and another spacing of the polls. And a restart, which
// ends the wait unless the poll after it shows sun.
//
// The walk keeps an account of its own of the time as well: of how long each poll stands for
// (the time since the last poll that the watch took, in whole seconds, with what is left over
// of a second carried to the next poll; or none after a gap, which drops that too), and of
// steady sun, which is 10 minutes from the first poll of a run of sun to the latest, with sun
// at every poll that the watch took in between. A run starts over with a poll after a gap and
// with the day's end, and with nothing else: not with a poll that is passed over, and not with
// another spacing of the polls that the client names without a stop (its power state changed:
// in the lowest one its loop sleeps 5 minutes, and polls that are set closer come 5 minutes
// apart). The time without steady sun ends, and the sun's return falls due, at the polls at
// which the walk's own run has reached the 10 minutes, and at no other.
//
// A restart here is from a copy of the watch as it is, read into a watch that is newly built,
// as a client's is, or into the one that was polled, which has to go on from there as the new
// one does. (restore() leaves in it what it knew of its polls: the spacing that was named, the
// last poll's time, what was left over of a second, a run of sun. None of that can show: the
// first poll after it stands for no time, drops what was left over and starts a run over, and
// a client names the spacing before it.)
// A client can restart from an older copy, and then tell a second time what it had told: that
// is no other case for the watch, which after restore() is its state and nothing else, and
// every such state is one that this walk comes to with a telling that waits. Which copy a
// client has at a restart is the client's matter, and is tried with the client's own code.
static void testWatchWalk() {
  unsigned alarms = 0, repeats = 0, returns = 0, joins = 0, joinedFirst = 0, restarts = 0, stops = 0, copies = 0;
  unsigned toldLate = 0, toldMore = 0, returnsTold = 0, heldBack = 0, heldTold = 0, heldReplaced = 0;
  unsigned heldPassedOver = 0;  // polls passed over with an alarm or a repeat owed and the sun off
  unsigned overReturn = 0, waitPassedOver = 0, waitNeither = 0, waitStops = 0, waitDayEnds = 0;
  unsigned waitShifts = 0, waitRestarts = 0, steadyRuns = 0, steadyPastNeither = 0, steadyPastShift = 0;
  unsigned splitByReport = 0;  // first polls after a report that stood in the new day for less than their time
  unsigned sunAcrossMark = 0;  // polls with sun that stood for time from before the two hours and after
  for (uint32_t seed = 1; seed <= 6; ++seed) {
    uint32_t x = seed * 2654435761UL;
    const auto pick = [&x](uint32_t n) -> uint32_t {
      x = x * 1664525UL + 1013904223UL;
      return (x >> 10) % n;
    };
    Rig rig(seed * 7919UL);
    rig.start(kNight);
    unsigned weather = 0;  // 0 night, 1 sun, 2 a dead panel, 3 a panel that shows sun now and then
    bool memory = true;    // the client can make its alarm note
    uint32_t dayMs = 0;
    uint32_t pollMs = 60000UL;  // how far apart the client's polls come, as it says before each
    // The walk's account: the sun at polls that were not steady sun, and the highest voltage,
    // from two hours into a time without steady sun, since the last alarm or repeat that was
    // told. It starts over with a telling and with steady sun, and with nothing else: not with
    // an event that could not be told, where the watch's own window does.
    uint64_t sunSinceTold = 0;
    float maxVSinceTold = 0.0f;
    // Whether the sun is on, as the walk knows it: the last poll that the watch took showed sun.
    // A restart forgets it, and nothing else does: not the day's end, and not polls that stop.
    bool sunShowing = false;
    // A telling of an alarm or a repeat was held back for the sun, and what came of it is open.
    bool holding = false;
    // The walk's account of the time and of steady sun (see the top): whether the watch took a
    // poll since the last start or stop, and how long ago; the run of sun that is on, from its
    // first poll to the latest; and what the run has been through so far.
    bool pollBefore = true;      // the start's poll
    uint64_t sinceTakenMs = 0;
    uint32_t leftMs = 0;         // what was left over of a second at the last poll that it took
    bool dayEndedSince = false;  // the day ended since that poll, ...
    uint64_t dayEndedAfterMs = 0;  // ... this long after it
    bool runOn = false;
    uint32_t runSec = 0;
    bool runPastNeither = false;  // a poll with neither reading was passed over in it
    bool runPastShift = false;    // the polls' spacing changed in it, with no stop
    // The client's power state: in its lowest one the loop sleeps 5 minutes, and polls that are
    // set closer than that come 5 minutes apart (solarPollSpacingMs()).
    bool sleeps = false;
    uint32_t named = 60000UL;  // the spacing that the watch was last told
    for (uint32_t i = 0; i < 80000UL; ++i) {
      if (pick(2500) == 0) weather = pick(4);
      if (pick(3000) == 0) memory = !memory;
      // A telling that waits for the sun in weather with sun now and then is nearly always made
      // at the next poll, which shows none. At each poll at which one waits in that weather, one
      // time in four the weather turns to sun that stays, so that the walk comes by enough of
      // the other end as well: the sun's return in the alarm's place.
      if (holding && weather == 3 && pick(4) == 0) weather = 1;
      Sample s = weather == 0 ? kNight : (weather == 1 ? kSun : (weather == 2 ? kDead : (pick(8) == 0 ? kSun : kDead)));
      const uint32_t missing = pick(64);
      if (missing == 0) s.panelVolts = NAN;
      if (missing == 1) s.chargeAmps = NAN;
      if (missing == 2) s.batteryVolts = NAN;
      if (missing == 3) {
        // Neither reading, with the battery's voltage: the one poll that a client passes on and
        // the watch passes over (the solar reader gives no poll without that voltage).
        s.panelVolts = NAN;
        s.chargeAmps = NAN;
      }
      const Event owedAtStart = rig.watch.owed().event;
      const bool alarmOwedAtStart = owedAtStart == EVENT_DARK || owedAtStart == EVENT_STILL_DARK;
      // The client's memory comes and goes by chance, and three cases depend on just when it
      // does, which chance alone brings on too seldom. So the walk helps them along. Now and
      // then the client can make its note again just as the sun shows, with an alarm or a
      // repeat owed: the telling that has to wait. Not so with the sun's return owed: sun
      // follows a return, and the walk would then never leave one untold for long. A return
      // is helped to its telling only once the time without steady sun that came after it has
      // figures of its own (the return that is told with those already counted), and seldom
      // enough that others stay untold until a new alarm takes their place. For both of
      // these, the note of the sun's return cannot be made three times in four (where the
      // return comes, below).
      if (!memory && alarmOwedAtStart && sunOn(s.panelVolts, s.batteryVolts, s.chargeAmps) && pick(16) == 0) {
        memory = true;
      }
      if (!memory && owedAtStart == EVENT_BACK &&
          (rig.watch.state().windowSunSec > 0 || rig.watch.state().windowMaxV > 0.0f) && pick(2000) == 0) {
        memory = true;
      }
      // While the watch holds an alarm or a repeat back for the sun (whether or not the client
      // could tell it), the walk brings on what has to leave that as it is, far more often than
      // chance does: a poll that is passed over, of either kind, polls that stop, and another
      // power state of the client (one poll in eight for each; the day's end is brought on
      // after the poll, below). It also brings on what ends the wait: a restart (one poll in
      // forty: the watch then knows of no sun until a poll shows it).
      const uint32_t waitPick = (sunShowing && alarmOwedAtStart) ? pick(40) : 40;
      const uint32_t waiting = waitPick / 5;
      const bool waitRestart = waitPick == 20;
      if (waiting == 0) {
        s.panelVolts = NAN;
        s.chargeAmps = NAN;
      }
      if (waiting == 1) s.batteryVolts = NAN;
      // The client's power state changes now and then, and with it how far apart its polls come
      // where they are set closer than its loop sleeps. More often early in a run of sun, as
      // where the battery recovers with the sun's return.
      if (waiting == 3 || pick(runOn && runSec < SUN_BACK_SEC ? 60 : 3000) == 0) {
        sleeps = !sleeps;
      }
      uint32_t stepMs = kMinuteMs;
      const uint32_t how = pick(200);
      if (how == 0) stepMs = 0;
      if (how == 1) stepMs = 1 + pick(999);
      if (how >= 2 && how < 6) stepMs = (2 + pick(13)) * kMinuteMs;
      if (how == 6) stepMs = (16 + pick(600)) * kMinuteMs;  // longer than a poll stands for
      bool startsOver = false;  // the polls stopped, or the client restarted, just before this poll
      const bool stopsNow = pick(900) == 0;
      if (stopsNow || waiting == 2) {
        // What the watch holds stays through a stop, and so does what it has to tell: an alarm
        // that is held back for the sun stays held back.
        const State held = rig.watch.state();
        const Change toTell = rig.watch.owedNow();
        rig.watch.pollsStopped();
        CHECK(sameState(rig.watch.state(), held) && sameChange(rig.watch.owedNow(), toTell));
        startsOver = true;
        pollBefore = false;
        ++stops;
        if (sunShowing && alarmOwedAtStart) {
          ++waitStops;
        }
      }
      if (pick(4000) == 0) {
        // Polls set to another interval: the client says that its polls start over with the
        // change (applyConfigUpdate()), and names the new spacing before the next poll, as it
        // does before every poll.
        const State held = rig.watch.state();
        const Change toTell = rig.watch.owedNow();
        pollMs = pick(2) == 0 ? 60000UL : 600000UL;
        rig.watch.pollsStopped();
        CHECK(sameState(rig.watch.state(), held) && sameChange(rig.watch.owedNow(), toTell));
        startsOver = true;
        pollBefore = false;
      }
      if (pick(2500) == 0 || waitRestart) {
        // A restart: the watch is what its flash copy holds. The copy is read into a watch that
        // is newly built or, as often, into the one that was polled.
        JsonDocument doc;
        writeState(rig.watch, doc.to<JsonObject>());
        if (pick(2) == 0) {
          Watch fresh;
          CHECK(readState(doc.as<JsonObjectConst>(), &fresh));
          rig.watch = fresh;
        } else {
          const State copied = rig.watch.state();
          CHECK(readState(doc.as<JsonObjectConst>(), &rig.watch));
          CHECK(sameState(rig.watch.state(), copied));
        }
        if (sunShowing && alarmOwedAtStart) {
          // The watch held an alarm or a repeat back, and knows of no sun now: it has that to tell.
          CHECK(rig.watch.owedNow().event == owedAtStart);
          ++waitRestarts;
        }
        startsOver = true;
        pollBefore = false;
        sunShowing = false;
        ++restarts;
      }

      // The client says how far apart its polls come before every poll (notePanelPoll()), the
      // first one after a restart too. That changes nothing that the watch holds or has to
      // tell, also where it is another spacing than at the poll before.
      const uint32_t spacing = (sleeps && pollMs < 300000UL) ? 300000UL : pollMs;
      const State before = rig.watch.state();
      const Change toTellBefore = rig.watch.owedNow();
      rig.watch.setPollInterval(spacing);
      CHECK(sameState(rig.watch.state(), before) && sameChange(rig.watch.owedNow(), toTellBefore));
      // Whether the watch holds an alarm or a repeat back for the sun as this poll comes (a
      // restart just before it has ended that).
      const bool waitsAtPoll =
          sunShowing && (before.owed.event == EVENT_DARK || before.owed.event == EVENT_STILL_DARK);
      if (spacing != named) {
        named = spacing;
        if (pollBefore) {
          // Another spacing with no stop since the last poll that the watch took.
          if (runOn) {
            runPastShift = true;
          }
          if (waitsAtPoll) {
            ++waitShifts;
          }
        }
      }
      const Change change = rig.after(stepMs, s);
      const State after = rig.watch.state();
      const Change &owed = after.owed;
      CHECK(owed.event != EVENT_BACK || !after.alert);
      CHECK((owed.event != EVENT_DARK && owed.event != EVENT_STILL_DARK) || after.alert);
      CHECK(owed.sunSec <= owed.darkSec);
      CHECK(owed.event != EVENT_NONE || nothingOwed(rig.watch));
      CHECK(after.day.sunSec <= after.day.seenSec);
      CHECK(after.windowSunSec <= after.darkSec);
      if (startsOver) {
        // The first poll after a stop or a start stands for no time, and is no steady sun.
        CHECK(after.day.seenSec == before.day.seenSec && after.darkSec == before.darkSec);
        CHECK(change.event != EVENT_BACK);
      }
      // The walk's account of the time that this poll stands for, and of steady sun (see the
      // top). A poll that the watch passes over leaves both as they are.
      const bool taken = isfinite(s.batteryVolts) && (isfinite(s.panelVolts) || isfinite(s.chargeAmps));
      sinceTakenMs += stepMs;
      if (taken) {
        // A gap: no poll since the last start or stop, or none for longer than a poll may stand
        // for at the spacing that the client named. The poll after it stands for no time, and
        // what was left over of a second before it is dropped. Any other poll stands for the
        // time since the last poll that the watch took, in whole seconds, with what was left
        // over of a second then; what is left over now goes to the next poll.
        const uint64_t longest = (uint64_t)spacing * 7 / 2;
        const bool gap = !pollBefore || sinceTakenMs > (longest > STEP_CAP_MS ? longest : (uint64_t)STEP_CAP_MS);
        const uint64_t wholeMs = gap ? 0 : sinceTakenMs + leftMs;
        const uint32_t stood = (uint32_t)(wholeMs / 1000U);
        // Where the day ended since the last poll that the watch took, the poll stands in the new
        // day only for the seconds that end after the day's end.
        const uint32_t beforeDay = (gap || !dayEndedSince) ? 0 : (uint32_t)((dayEndedAfterMs + leftMs) / 1000U);
        if (beforeDay > 0) ++splitByReport;
        leftMs = (uint32_t)(wholeMs % 1000U);
        dayEndedSince = false;
        CHECK(after.day.seenSec == before.day.seenSec + stood - beforeDay);
        const bool sun = sunOn(s.panelVolts, s.batteryVolts, s.chargeAmps);
        const bool steadyBefore = runOn && runSec >= SUN_BACK_SEC;
        if (sun && runOn && !gap) {
          runSec += stood;
        } else if (sun) {
          runSec = 0;
          runPastNeither = false;
          runPastShift = false;
        }
        runOn = sun;
        if (sun && runSec >= SUN_BACK_SEC) {
          // Steady sun: the time without it is over, and the alarm with it, whose end is told.
          CHECK(after.darkSec == 0 && !after.alert && (change.event == EVENT_BACK) == before.alert);
          if (!steadyBefore) {
            ++steadyRuns;
            if (runPastNeither) {
              ++steadyPastNeither;
            }
            if (runPastShift) {
              ++steadyPastShift;
            }
          }
        } else {
          // No steady sun: the time without it runs on, and no return is told.
          CHECK(change.event != EVENT_BACK && after.darkSec == before.darkSec + stood);
        }
        pollBefore = true;
        sinceTakenMs = 0;
      } else if (runOn && isfinite(s.batteryVolts)) {
        runPastNeither = true;
      }
      // The walk's account of this poll, by the rules and not by the watch's window: a poll
      // that the watch takes counts from two hours into the time without steady sun, or while
      // the alarm is on, with its voltage and, when it shows sun, with the time it stands for
      // after the two hours (all of it while the alarm is on; a second where that is none).
      // Steady sun starts the account over.
      if (after.darkSec == 0) {
        sunSinceTold = 0;
        maxVSinceTold = 0.0f;
      } else if (isfinite(s.batteryVolts) && (isfinite(s.panelVolts) || isfinite(s.chargeAmps)) &&
                 (before.alert || after.darkSec >= DARK_SETTLE_SEC)) {
        const uint32_t stood = after.darkSec - before.darkSec;
        const uint32_t afterMark = after.darkSec - DARK_SETTLE_SEC;
        const uint32_t counted = (!before.alert && afterMark < stood) ? afterMark : stood;
        if (isfinite(s.panelVolts) && s.panelVolts > maxVSinceTold) {
          maxVSinceTold = s.panelVolts;
        }
        if (sunOn(s.panelVolts, s.batteryVolts, s.chargeAmps)) {
          sunSinceTold += counted > 0 ? counted : 1;
          if (counted < stood) ++sunAcrossMark;
        }
      }
      if (taken) {
        sunShowing = sunOn(s.panelVolts, s.batteryVolts, s.chargeAmps);
      } else {
        // A poll that is passed over: nothing that the watch holds has changed, and the sun is
        // on or off as it was (so an alarm that waited for the sun still waits, which the
        // checks of what is told now go by, below).
        CHECK(sameState(after, before) && change.event == EVENT_NONE);
        if (waitsAtPoll) {
          ++waitPassedOver;
          if (isfinite(s.batteryVolts)) {
            ++waitNeither;
          }
        }
      }
      // An event falls due at a poll without sun, or is the sun's return.
      CHECK(change.event == EVENT_NONE || sunShowing == (change.event == EVENT_BACK));
      // What is owed as it is told now (owedNow()): an alarm or a repeat with the hours that the
      // time without steady sun has reached, which are never fewer than it fell due with, and
      // with what the panel has shown since the event beside what is owed: the higher voltage,
      // and the sun of both, never more than the time. That is all the time since the telling
      // before, as the walk has it. Not while the sun is on, nor at a poll that the watch passed
      // over: then there is nothing to tell, and the alarm stays owed. The sun's return, and
      // nothing, as they are.
      const Change told = rig.watch.owedNow();
      const uint32_t sunToTell = sunSinceTold > after.darkSec ? after.darkSec : (uint32_t)sunSinceTold;
      if (owed.event == EVENT_DARK || owed.event == EVENT_STILL_DARK) {
        const uint64_t sun = (uint64_t)owed.sunSec + after.windowSunSec;
        const uint32_t sunOwedNow = sun > after.darkSec ? after.darkSec : (uint32_t)sun;
        const float maxVOwedNow = after.windowMaxV > owed.panelMaxV ? after.windowMaxV : owed.panelMaxV;
        CHECK(owed.darkSec <= after.darkSec);
        if (sunShowing || !taken) {
          CHECK(sameChange(told, Change()));
          if (!sunShowing) {
            ++heldPassedOver;
          }
        } else {
          CHECK(told.event == owed.event && told.darkSec == after.darkSec);
          CHECK(told.panelMaxV == maxVOwedNow);
          CHECK(told.sunSec == sunOwedNow);
        }
        // Held back or not, what there is to tell is what the walk has.
        CHECK(sunOwedNow == sunToTell);
        CHECK(near(maxVOwedNow, maxVSinceTold, 0.006));
      } else {
        CHECK(sameChange(told, owed));
        // With no alarm or repeat owed, the window alone is what the next one has to tell.
        CHECK(after.windowSunSec == sunToTell);
        CHECK(near(after.windowMaxV, maxVSinceTold, 0.006));
      }
      CHECK(sameState(rig.watch.state(), after));
      switch (change.event) {
        case EVENT_NONE:
          CHECK(after.alert == before.alert);
          CHECK(sameChange(owed, before.owed));
          break;
        case EVENT_DARK:
          CHECK(!before.alert && after.alert);
          CHECK(before.owed.event == EVENT_NONE || before.owed.event == EVENT_BACK);
          CHECK(sameChange(owed, change));
          ++alarms;
          if (before.owed.event == EVENT_BACK) {
            // The new alarm took the place of a return that was never told.
            ++overReturn;
          }
          break;
        case EVENT_BACK:
          CHECK(before.alert && !after.alert);
          CHECK(sameChange(owed, change));
          CHECK(after.darkSec == 0);
          ++returns;
          if (memory && pick(4) != 0) {
            // Three times in four, the client cannot make the note of the return (see the top).
            memory = false;
          }
          if (holding) {
            // The run that held the alarm back turned steady: the return is told in its place.
            CHECK(before.owed.event == EVENT_DARK || before.owed.event == EVENT_STILL_DARK);
            holding = false;
            ++heldReplaced;
          }
          break;
        case EVENT_STILL_DARK:
          CHECK(before.alert && after.alert);
          CHECK(before.owed.event != EVENT_BACK);
          ++repeats;
          if (before.owed.event == EVENT_NONE) {
            CHECK(sameChange(owed, change));
          } else {
            // The repeat joined what was owed: the event it was, the hours of now, the higher
            // voltage, and the sun of both, never more than the time.
            const uint64_t sun = (uint64_t)before.owed.sunSec + change.sunSec;
            CHECK(owed.event == before.owed.event);
            CHECK(owed.darkSec == change.darkSec && owed.darkSec == after.darkSec);
            CHECK(owed.panelMaxV == (change.panelMaxV > before.owed.panelMaxV ? change.panelMaxV : before.owed.panelMaxV));
            CHECK(owed.sunSec == (sun > owed.darkSec ? owed.darkSec : (uint32_t)sun));
            ++joins;
            if (owed.event == EVENT_DARK) {
              ++joinedFirst;
            }
          }
          break;
      }
      if (change.event != EVENT_NONE || pick(40) == 0) {
        // The flash copy of this state reads, and reads as this state.
        JsonDocument doc;
        writeState(rig.watch, doc.to<JsonObject>());
        char text[STATE_JSON_MAX + 1];
        const size_t length = serializeJson(doc, text, sizeof(text));
        CHECK(length > 0 && length <= STATE_JSON_MAX);
        JsonDocument parsed;
        CHECK(deserializeJson(parsed, text) == DeserializationError::Ok);
        Watch read;
        CHECK(readState(parsed.as<JsonObjectConst>(), &read));
        CHECK(sameState(read.state(), after));
        ++copies;
      }

      dayMs += stepMs;
      // The day's end: after 24 hours, and far more often while the watch holds an alarm or a
      // repeat back for the sun. It leaves what there is to tell as it is.
      const bool waitsNow = sunShowing && (owed.event == EVENT_DARK || owed.event == EVENT_STILL_DARK);
      if (dayMs >= 1440UL * kMinuteMs || (waitsNow && pick(8) == 0)) {
        const Change toTell = rig.watch.owedNow();
        dayMs = 0;
        rig.watch.finishDay(rig.nowMs);
        runOn = false;  // a run of sun starts over with the day
        dayEndedSince = true;
        dayEndedAfterMs = sinceTakenMs;  // the day ends with the last poll that was given
        CHECK(sameChange(rig.watch.owedNow(), toTell));
        if (waitsNow) {
          ++waitDayEnds;
        }
      }
      const State held = rig.watch.state();
      const Change telling = rig.watch.owedNow();
      if (memory && held.owed.event != EVENT_NONE && telling.event == EVENT_NONE) {
        // The client could tell, and has nothing to: an alarm or a repeat, while the sun is on
        // (also after the day's end, which leaves that as it is), or at a poll that the watch
        // passed over. Nothing changes.
        CHECK((sunShowing || !taken) && (held.owed.event == EVENT_DARK || held.owed.event == EVENT_STILL_DARK));
        CHECK(sameState(rig.watch.state(), held));
        if (sunShowing) {
          if (!holding) {
            ++heldBack;
          }
          holding = true;
        }
      } else if (memory && held.owed.event != EVENT_NONE) {
        // The client tells what is owed, as owedNow() gives it, and says so. An alarm or a
        // repeat takes what the panel showed since the event with it: the window starts over,
        // and so does the walk's account. The sun's return takes nothing: what the window
        // holds by then is of the time since, and stays for the alarm that may come of it.
        const bool alarmOrRepeat = telling.event == EVENT_DARK || telling.event == EVENT_STILL_DARK;
        if (telling.darkSec > held.owed.darkSec) {
          ++toldLate;
          if (telling.sunSec > held.owed.sunSec || telling.panelMaxV > held.owed.panelMaxV) {
            ++toldMore;
          }
        }
        rig.watch.said();
        State expected = held;
        expected.owed = Change();
        if (alarmOrRepeat) {
          // Never while the sun is on, nor at a poll that was passed over. One that was held back
          // for a run of sun is told when the run has broken off, and tells of it: a second of
          // sun at the least.
          CHECK(!sunShowing && taken);
          if (holding) {
            CHECK(telling.sunSec > 0);
            holding = false;
            ++heldTold;
          }
          expected.windowSunSec = 0;
          expected.windowMaxV = 0.0f;
          expected.windowVoltsRead = false;
          sunSinceTold = 0;
          maxVSinceTold = 0.0f;
        } else {
          CHECK(telling.event == EVENT_BACK && !holding);
          if (held.windowSunSec > 0 || held.windowMaxV > 0.0f) {
            ++returnsTold;
          }
        }
        CHECK(sameState(rig.watch.state(), expected) && nothingOwed(rig.watch));
      }
    }
  }
  // The walk came by all of it.
  CHECK(alarms >= 20 && returns >= 20 && repeats >= 20);
  CHECK(joins >= 5 && joinedFirst >= 2);
  CHECK(restarts >= 50 && stops >= 200 && copies >= 5000);
  CHECK(toldLate >= 5 && toldMore >= 3 && returnsTold >= 1);
  CHECK(heldBack >= 10 && heldTold >= 5 && heldReplaced >= 5);
  CHECK(heldTold + heldReplaced <= heldBack);
  CHECK(heldPassedOver >= 20);
  CHECK(overReturn >= 3);
  CHECK(waitPassedOver >= 150 && waitNeither >= 75 && waitStops >= 75 && waitDayEnds >= 75);
  CHECK(waitShifts >= 40 && waitRestarts >= 15);
  CHECK(steadyRuns >= 400 && steadyPastNeither >= 60 && steadyPastShift >= 20);
  CHECK(splitByReport >= 25U);
  CHECK(sunAcrossMark >= 2U);
  printf("  (the watch's walk: %u alarms, %u repeats of which %u joined what was owed (%u a first alarm), %u returns, "
         "%u told with more hours than they fell due with (%u of them with more sun or a higher voltage as well), "
         "%u returns told with the next time's figures already counted, %u tellings held back while the sun was on "
         "(%u then told with the run of sun as a burst, %u given up for the sun's return), %u restarts, %u stops, "
         "%u flash copies read back)\n",
         alarms, repeats, joins, joinedFirst, returns, toldLate, toldMore, returnsTold, heldBack, heldTold, heldReplaced,
         restarts, stops, copies);
  printf("  (the walk, while the watch held an alarm or a repeat back for the sun: %u polls passed over (%u of them "
         "with the battery's voltage and neither reading, as a client's are), %u stops, %u day's ends; and %u alarms "
         "took the place of a return that was never told; %u polls passed over held back an alarm or a repeat with "
         "the sun off)\n",
         waitPassedOver, waitNeither, waitStops, waitDayEnds, overReturn, heldPassedOver);
  printf("  (the walk's own account of steady sun: %u runs of sun turned steady, %u of them past a poll with neither "
         "reading and %u past another spacing of the polls with no stop; while the watch held an alarm or a repeat "
         "back, the spacing changed so %u times and the client restarted %u times)\n",
         steadyRuns, steadyPastNeither, steadyPastShift, waitShifts, waitRestarts);
  printf("  (the walk's days: %u first polls after a day's end stood in the new day for less than their time; "
         "%u polls with sun stood for time from before two hours into the time without steady sun and from after)\n",
         splitByReport, sunAcrossMark);
}

static void testWriteDay() {
  Day day;
  memset(&day, 0, sizeof(day));  // no LOAD reading: no use (use_client.inc)
  day.seenSec = 86220;       // 1437 minutes
  day.sunSec = 36749;        // 612 minutes and 29 s: 612
  day.panelMaxV = 19.2449f;
  day.bestW = 54.86f;
  JsonDocument doc;
  writeDay(day, false, 5 * kHourSec, doc["panel"].to<JsonObject>());
  char text[128];
  serializeJson(doc, text, sizeof(text));
  CHECK_TEXT(text, "{\"panel\":{\"seen\":1437,\"sun\":612,\"vMax\":19.2,\"wMax\":54.9}}");

  // With the alarm on, the hours without sun: whole hours, and at least 1.
  JsonDocument alarmDoc;
  writeDay(day, true, 26 * kHourSec + 3599, alarmDoc.to<JsonObject>());
  CHECK(alarmDoc["dark"].as<int>() == 26);
  JsonDocument early;
  writeDay(day, true, 120, early.to<JsonObject>());
  CHECK(early["dark"].as<int>() == 1);
  JsonDocument late;
  writeDay(day, true, 0xFFFFFFFFUL, late.to<JsonObject>());
  CHECK(late["dark"].as<unsigned long>() == 0xFFFFUL);

  // Figures out of range are held to it.
  Day wild;
  memset(&wild, 0, sizeof(wild));
  wild.seenSec = 60;
  wild.sunSec = 60;
  wild.panelMaxV = 5000.0f;
  wild.bestW = 1.0e9f;
  JsonDocument wildDoc;
  writeDay(wild, false, 0, wildDoc.to<JsonObject>());
  CHECK(near(wildDoc["vMax"].as<double>(), 200.0, 1e-9));
  CHECK(near(wildDoc["wMax"].as<double>(), 20000.0, 1e-9));
}

static void testWriteAlert() {
  Change change;
  change.event = EVENT_DARK;
  change.darkSec = 26 * kHourSec + 59;
  change.panelMaxV = 0.2449f;
  change.voltsRead = true;
  change.sunSec = 0;
  JsonDocument doc;
  CHECK(writeAlert(change, doc.to<JsonObject>()));
  char text[128];
  serializeJson(doc, text, sizeof(text));
  CHECK_TEXT(text, "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0.2}");

  change.event = EVENT_STILL_DARK;
  change.darkSec = 50 * kHourSec;
  change.panelMaxV = 18.46f;
  change.sunSec = 18 * 60 + 31;
  JsonDocument again;
  CHECK(writeAlert(change, again.to<JsonObject>()));
  serializeJson(again, text, sizeof(text));
  CHECK_TEXT(text, "{\"alert\":\"panel_dark\",\"h\":50,\"avMax\":18.5,\"sunM\":19}");

  // No poll of its time read the panel's voltage: no highest, whatever panelMaxV holds.
  change.voltsRead = false;
  JsonDocument unread;
  CHECK(writeAlert(change, unread.to<JsonObject>()));
  serializeJson(unread, text, sizeof(text));
  CHECK_TEXT(text, "{\"alert\":\"panel_dark\",\"h\":50,\"sunM\":19}");
  change.sunSec = 0;
  JsonDocument unreadNoSun;
  CHECK(writeAlert(change, unreadNoSun.to<JsonObject>()));
  serializeJson(unreadNoSun, text, sizeof(text));
  CHECK_TEXT(text, "{\"alert\":\"panel_dark\",\"h\":50}");
  change.voltsRead = true;

  change.event = EVENT_BACK;
  change.darkSec = 74 * kHourSec + 600;
  JsonDocument back;
  CHECK(writeAlert(change, back.to<JsonObject>()));
  serializeJson(back, text, sizeof(text));
  CHECK_TEXT(text, "{\"alert\":\"panel_ok\",\"h\":74}");

  change.event = EVENT_NONE;
  JsonDocument none;
  JsonObject noneObj = none.to<JsonObject>();
  CHECK(!writeAlert(change, noneObj));
  CHECK(noneObj.size() == 0);
}

// A day's profile with every level in it: night, a hill from 08:00 to 17:30 UTC, night.
static const char *const kHillProfile = "................0123456789876543210.............";

// Keeps the half hours `halves` to hold shade, each of their shadows (shadeRuns()) with the
// highest shoulder there is.
static void keepShadeAtHighest(ClientPanel &panel, uint64_t halves) {
  uint64_t runs[SHADE_SHOULDERS];
  const uint8_t count = shadeRuns(halves, runs);
  uint16_t highest[SHADE_SHOULDERS];
  for (uint8_t k = 0; k < SHADE_SHOULDERS; ++k) {
    highest[k] = k < count ? SHADE_SHOULDER_MAX : (uint16_t)0;
  }
  panel.keepShade(halves, highest);
}

// Shade held by three runs of half hours, from 00:00, from 01:00 and from 02:00 to 23:30 UTC, in
// 15 digits: as many runs as have a shoulder of their own, and with the highest shoulder each,
// their shoulders take 15 digits too (the widest line).
static const uint64_t kWidestShade = 0x7FFFFFFFFFF5ULL;
static void keepWidestShade(ClientPanel &panel) { keepShadeAtHighest(panel, kWidestShade); }

// The note of `change` as text ("" for none).
static std::string noteOf(const Change &change) {
  JsonDocument doc;
  if (!writeAlert(change, doc.to<JsonObject>())) {
    return "";
  }
  std::string text;
  serializeJson(doc, text);
  return text;
}

// The watch's flash copy as text.
static std::string copyOf(const Watch &watch) {
  JsonDocument doc;
  writeState(watch, doc.to<JsonObject>());
  std::string text;
  serializeJson(doc, text);
  return text;
}

// An alarm of a time in which no poll read the panel's voltage (each read the charge current
// alone) has no highest voltage: its note has no "avMax", and the flash copy keeps none for it
// (the review's 21st round). 0 V there was taken for a reading, and the server told of an input
// with nothing behind it. The time is the alarm's own: a voltage read before it (in the first
// two hours without steady sun), before steady sun ended a time, or in the time of the alarm
// before is not its voltage. A voltage of 0.0 that a poll read is one.
static void testAlarmWithoutTheVoltage() {
  const Sample kCurrentOnly = sampleOf(12.6f, NAN, 0.0f);
  const Sample kRead = sampleOf(12.6f, 0.3f, 0.0f);
  const Sample kZero = sampleOf(12.6f, 0.0f, NAN);
  const Sample kSun = sampleOf(13.2f, 18.4f, 3.0f);
  const char *const kAlarm = "{\"alert\":\"panel_dark\",\"h\":26}";
  const char *const kRepeat = "{\"alert\":\"panel_dark\",\"h\":50}";

  // 26 hours of polls with the current alone, after steady sun.
  Rig unread;
  unread.start(kSun);
  unread.run(kSun, 60);
  unread.run(kCurrentOnly, 26 * 60);
  CHECK(unread.dark == 1);
  CHECK_TEXT(noteOf(unread.last).c_str(), kAlarm);
  CHECK_TEXT(noteOf(unread.watch.owedNow()).c_str(), kAlarm);
  // The flash copy owes it without a highest, and keeps none of the time since.
  const std::string owing = copyOf(unread.watch);
  CHECK(owing.find("\"ev\":1,") != std::string::npos);
  CHECK(owing.find("\"evV\"") == std::string::npos && owing.find("\"dV\"") == std::string::npos);
  // Read back, the alarm is still owed without one, also at a poll with the current alone ...
  JsonDocument owingDoc;
  CHECK(deserializeJson(owingDoc, owing) == DeserializationError::Ok);
  Rig restarted;
  CHECK(readState(owingDoc.as<JsonObjectConst>(), &restarted.watch));
  CHECK_TEXT(copyOf(restarted.watch).c_str(), owing.c_str());
  restarted.start(kCurrentOnly);
  CHECK_TEXT(noteOf(restarted.watch.owedNow()).c_str(), kAlarm);
  // ... and a poll that reads 0.0 V gives it that: a voltage that was read.
  restarted.run(kZero, 1);
  CHECK_TEXT(noteOf(restarted.watch.owedNow()).c_str(), "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0}");
  CHECK(copyOf(restarted.watch).find("\"dV\":0,") != std::string::npos);
  // The server reads the note without a highest, and its text names no voltage.
  JsonDocument note;
  CHECK(deserializeJson(note, noteOf(unread.last)) == DeserializationError::Ok);
  Alert alert;
  CHECK(readAlert(note.as<JsonObjectConst>(), &alert));
  char sms[SMS_TEXT_MAX];
  describeAlert(alert, "Silas", 12.6f, NAN, sms, sizeof(sms));
  CHECK_TEXT(sms, "Silas: no sun on the solar panel for 26 h (battery 12.6V). Its voltage was not read, only its "
                  "charge current.");
  // Told, the repeat a day later tells of that day alone: without a highest again.
  unread.watch.said();
  unread.run(kCurrentOnly, 24 * 60);
  CHECK(unread.stillDark == 1);
  CHECK_TEXT(noteOf(unread.last).c_str(), kRepeat);

  // A voltage read before the alarm's time (the first hour without sun) is not the alarm's.
  Rig before;
  before.start(kSun);
  before.run(kSun, 60);
  before.run(kRead, 60);
  before.run(kCurrentOnly, 25 * 60);
  CHECK(before.dark == 1);
  CHECK_TEXT(noteOf(before.last).c_str(), kAlarm);
  // One read in its time is: 0.0 V at the tenth hour.
  Rig zero;
  zero.start(kSun);
  zero.run(kSun, 60);
  zero.run(kCurrentOnly, 10 * 60);
  zero.run(kZero, 1);
  zero.run(kCurrentOnly, 16 * 60 - 1);
  CHECK(zero.dark == 1);
  CHECK_TEXT(noteOf(zero.last).c_str(), "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0}");
  // Steady sun ends a time in which the voltage was read: the next alarm's time has none.
  Rig ended;
  ended.start(kSun);
  ended.run(kSun, 60);
  ended.run(kRead, 3 * 60);  // the alarm's time from the second hour, with 0.3 V
  CHECK(copyOf(ended.watch).find("\"dV\":0.3,") != std::string::npos);
  ended.run(kSun, 15);  // steady sun
  CHECK(copyOf(ended.watch).find("\"dV\"") == std::string::npos);
  ended.run(kCurrentOnly, 26 * 60);
  CHECK(ended.dark == 1);
  CHECK_TEXT(noteOf(ended.last).c_str(), kAlarm);
  // The time of a told alarm ends with it: its repeat has none of its voltage.
  Rig told;
  told.start(kSun);
  told.run(kSun, 60);
  told.run(kRead, 26 * 60);
  CHECK(told.dark == 1);
  CHECK_TEXT(noteOf(told.last).c_str(), "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0.3}");
  told.watch.said();
  told.run(kCurrentOnly, 24 * 60);
  CHECK(told.stillDark == 1);
  CHECK_TEXT(noteOf(told.last).c_str(), kRepeat);
  // An alarm that is still owed when its repeat falls due tells of both times: a voltage read in
  // either is its highest, ...
  Rig joined;
  joined.start(kSun);
  joined.run(kSun, 60);
  joined.run(kCurrentOnly, 26 * 60);
  joined.run(kCurrentOnly, 10 * 60);
  joined.run(sampleOf(12.6f, 0.4f, NAN), 1);
  joined.run(kCurrentOnly, 14 * 60 - 1);
  CHECK(joined.dark == 1 && joined.stillDark == 1);
  CHECK(joined.watch.owed().event == EVENT_DARK);
  CHECK_TEXT(noteOf(joined.watch.owedNow()).c_str(), "{\"alert\":\"panel_dark\",\"h\":50,\"avMax\":0.4}");
  // ... in the first time as well, ...
  Rig joinedRead;
  joinedRead.start(kSun);
  joinedRead.run(kSun, 60);
  joinedRead.run(kRead, 26 * 60);
  joinedRead.run(kCurrentOnly, 24 * 60);
  CHECK(joinedRead.dark == 1 && joinedRead.stillDark == 1);
  CHECK_TEXT(noteOf(joinedRead.watch.owedNow()).c_str(), "{\"alert\":\"panel_dark\",\"h\":50,\"avMax\":0.3}");
  // ... and none in either is none.
  Rig joinedUnread;
  joinedUnread.start(kSun);
  joinedUnread.run(kSun, 60);
  joinedUnread.run(kCurrentOnly, 50 * 60);
  CHECK(joinedUnread.dark == 1 && joinedUnread.stillDark == 1);
  CHECK_TEXT(noteOf(joinedUnread.watch.owedNow()).c_str(), kRepeat);
  // An owed alarm told later takes a voltage read since: ...
  Rig late;
  late.start(kSun);
  late.run(kSun, 60);
  late.run(kCurrentOnly, 26 * 60);
  late.run(sampleOf(12.6f, 0.2f, NAN), 1);
  CHECK_TEXT(noteOf(late.watch.owedNow()).c_str(), "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0.2}");
  // ... and a copy made then keeps it, as that time's highest.
  const std::string lateCopy = copyOf(late.watch);
  CHECK(lateCopy.find("\"dV\":0.2,") != std::string::npos && lateCopy.find("\"evV\"") == std::string::npos);
  JsonDocument lateDoc;
  CHECK(deserializeJson(lateDoc, lateCopy) == DeserializationError::Ok);
  Watch lateRead;
  CHECK(readState(lateDoc.as<JsonObjectConst>(), &lateRead));
  CHECK_TEXT(noteOf(lateRead.owedNow()).c_str(), "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0.2}");

  // A copy without a highest of the alarm's time reads; one whose highest is no voltage does not.
  const char *const kGood[] = {
      "{\"ver\":1,\"seen\":600,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":93600,\"al\":1,\"rep\":0,\"dSun\":0,\"ev\":1,"
      "\"evD\":93600,\"evS\":0}",
      "{\"ver\":1,\"seen\":600,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":93600,\"al\":1,\"rep\":0,\"dV\":0,\"dSun\":0,\"ev\":1,"
      "\"evD\":93600,\"evV\":0,\"evS\":0}",
  };
  for (size_t i = 0; i < sizeof(kGood) / sizeof(kGood[0]); ++i) {
    JsonDocument doc;
    CHECK(deserializeJson(doc, kGood[i]) == DeserializationError::Ok);
    Watch watch;
    CHECK(readState(doc.as<JsonObjectConst>(), &watch));
    CHECK_TEXT(copyOf(watch).c_str(), kGood[i]);
    CHECK_TEXT(noteOf(watch.owedNow()).c_str(), i == 0 ? kAlarm : "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0}");
  }
  const char *const kBad[] = {
      "{\"ver\":1,\"seen\":600,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":93600,\"al\":1,\"rep\":0,\"dV\":-1,\"dSun\":0}",
      "{\"ver\":1,\"seen\":600,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":93600,\"al\":1,\"rep\":0,\"dV\":\"0\",\"dSun\":0}",
      "{\"ver\":1,\"seen\":600,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":93600,\"al\":1,\"rep\":0,\"dV\":900,\"dSun\":0}",
      "{\"ver\":1,\"seen\":600,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":93600,\"al\":1,\"rep\":0,\"dSun\":0,\"ev\":1,"
      "\"evD\":93600,\"evV\":true,\"evS\":0}",
      "{\"ver\":1,\"seen\":600,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":93600,\"al\":1,\"rep\":0,\"dSun\":0,\"ev\":1,"
      "\"evD\":93600,\"evV\":-0.5,\"evS\":0}",
  };
  for (size_t i = 0; i < sizeof(kBad) / sizeof(kBad[0]); ++i) {
    JsonDocument doc;
    CHECK(deserializeJson(doc, kBad[i]) == DeserializationError::Ok);
    Watch watch;
    const bool taken = readState(doc.as<JsonObjectConst>(), &watch);
    CHECK(!taken);
    if (taken) {
      printf("  taken: %s\n", kBad[i]);
    }
  }
}

static void testSizes() {
  // The day in the daily report, with its key: the longest it can be, with the use at the most
  // that is told with a tenth (479999.9 Wh: WATT_HOURS_MAX is told as 480000).
  Day day;
  memset(&day, 0, sizeof(day));
  day.seenSec = 0xFFFFFFFFUL;
  day.sunSec = 0xFFFFFFFFUL;
  day.useSec = 0xFFFFFFFFUL;
  day.useWattSec = 479999.9f * 3600.0f;
  size_t longest = 0;
  const float kVolts[] = {199.94f, 200.0f, 99.9f};
  const float kWatts[] = {19999.9f, 20000.0f, 9999.9f};
  for (size_t v = 0; v < 3; ++v) {
    for (size_t w = 0; w < 3; ++w) {
      day.panelMaxV = kVolts[v];
      day.bestW = kWatts[w];
      JsonDocument doc;
      writeDay(day, true, 0xFFFFFFFFUL, doc["panel"].to<JsonObject>());
      const size_t length = measureJson(doc) - 2;  // without the braces around it
      if (length > longest) longest = length;
    }
  }
  CHECK(longest == 96);
  // A usual day takes about 55, and 66 with the use of the field's TankAlarm on LOAD.
  Day usual;
  memset(&usual, 0, sizeof(usual));
  usual.seenSec = kDaySec;
  usual.sunSec = 36000;
  usual.panelMaxV = 19.2f;
  usual.bestW = 54.9f;
  JsonDocument usualDoc;
  writeDay(usual, false, 0, usualDoc["panel"].to<JsonObject>());
  CHECK(measureJson(usualDoc) - 2 == 55);
  usual.useSec = kDaySec;
  usual.useWattSec = 28.8f * 3600.0f;
  JsonDocument usedDoc;
  writeDay(usual, false, 0, usedDoc["panel"].to<JsonObject>());
  CHECK(measureJson(usedDoc) - 2 == 66);

  // The flash copy.
  State s;
  memset(&s, 0, sizeof(s));
  s.day.seenSec = 0xFFFFFFFFUL;
  s.day.sunSec = 0xFFFFFFFFUL;
  s.day.panelMaxV = 199.99f;
  s.day.bestW = 19999.99f;
  s.darkSec = 0xFFFFFFFFUL;
  s.sinceAlertSec = 0xFFFFFFFFUL;
  s.windowSunSec = 0xFFFFFFFFUL;
  s.windowMaxV = 199.99f;
  s.windowVoltsRead = true;
  s.alert = true;
  Watch watch;
  watch.restore(s);
  JsonDocument stateDoc;
  writeState(watch, stateDoc.to<JsonObject>());
  CHECK(measureJson(stateDoc) <= STATE_JSON_MAX);
  CHECK(measureJson(stateDoc) == 146);
  Watch back;
  CHECK(readState(stateDoc.as<JsonObjectConst>(), &back));
  // ... and with an event still to be told.
  s.owed.event = EVENT_STILL_DARK;
  s.owed.darkSec = 0xFFFFFFFFUL;
  s.owed.panelMaxV = 199.99f;
  s.owed.voltsRead = true;
  s.owed.sunSec = 0xFFFFFFFFUL;
  watch.restore(s);
  JsonDocument owedDoc;
  writeState(watch, owedDoc.to<JsonObject>());
  CHECK(measureJson(owedDoc) <= STATE_JSON_MAX);
  CHECK(measureJson(owedDoc) == 200);
  CHECK(readState(owedDoc.as<JsonObjectConst>(), &back));
  CHECK(back.owed().event == EVENT_STILL_DARK && back.owed().sunSec == 0xFFFFFFFFUL);
  // ... and with the sun's return still to be told, with the readings of its poll.
  s.alert = false;
  s.owed.event = EVENT_BACK;
  s.owed.back = sampleOf(199.99f, 199.99f, 199.99f);
  watch.restore(s);
  JsonDocument backDoc;
  writeState(watch, backDoc.to<JsonObject>());
  CHECK(measureJson(backDoc) <= STATE_JSON_MAX);
  CHECK(measureJson(backDoc) == 239);
  CHECK(readState(backDoc.as<JsonObjectConst>(), &back));
  CHECK(back.owed().event == EVENT_BACK && near(back.owed().back.chargeAmps, 199.99, 1e-3));

  // A client's panel in the server's file: a full strip of the longest numbers.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  panel.usualSunMin = 1440;
  panel.darkHours = 65535;
  panel.saidAt = 4294967295UL;
  panel.dropAt = 4294967295UL;
  panel.owed = OWED_ALL;
  panel.verdicts = VERDICT_ALL;
  for (uint8_t k = 0; k + 1U < ALERT_KINDS; ++k) panel.verdictAt[k] = 4294967295UL;
  panel.labelW = 65535;
  panel.batteryAh = BATTERY_AH_MAX;
  panel.batteryType = BATTERY_TYPE_CUSTOM;
  panel.nominalV = 24;
  panel.raisedAt = 4000000013UL;  // the newest day's end: a later one is not read back
  keepWidestShade(panel);
  for (uint8_t i = 0; i < STRIP_DAYS; ++i) {
    DayMark m;
    memset(&m, 0, sizeof(m));
    m.end = 4000000000UL + i;
    m.seenMin = 65535;
    m.sunMin = 65535;
    m.maxVTenths = 2000;
    m.bestWTenths = 65535;
    m.useWh = 65535;
    CHECK(setProfile(&m, kHillProfile, 65535, 65535));
    CHECK(panel.strip.add(m));
  }
  JsonDocument clientDoc;
  writeClient(panel, clientDoc.to<JsonArray>());
  CHECK(measureJson(clientDoc) == 1611);
  CHECK(measureJson(clientDoc) <= CLIENT_JSON_MAX);
  // The header's rule: the widest + 1, rounded up to 16.
  CHECK(CLIENT_JSON_MAX == (measureJson(clientDoc) + 1 + 15) / 16 * 16);
  // 44 bytes a day, and 680 for a client.
  CHECK(sizeof(DayMark) == 44);
  CHECK(sizeof(ClientPanel) == 680);
  // 100 bytes for what waits for the file, and 40 of them at the most: the READMEs say the 40.
  CHECK(ARRIVALS_MAX == 40);
  CHECK(sizeof(Arrival) == 100);
  CHECK(sizeof(Arrivals) == 4004);
}

// ---------------------------------------------------------------------------------------------
// The server: a day from a report
// ---------------------------------------------------------------------------------------------

static bool readDayText(const char *json, uint32_t end, DayMark *mark, uint16_t *darkHours) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) {
    return false;
  }
  return readDay(doc.as<JsonObjectConst>(), end, mark, darkHours);
}

static void testReadDay() {
  DayMark m;
  uint16_t dark = 99;
  CHECK(readDayText("{\"seen\":1437,\"sun\":612,\"vMax\":19.2,\"wMax\":54.9}", 1796371200UL, &m, &dark));
  CHECK(m.end == 1796371200UL);
  CHECK(m.seenMin == 1437);
  CHECK(m.sunMin == 612);
  CHECK(m.maxVTenths == 192);
  CHECK(m.bestWTenths == 549);
  CHECK(dark == 0);
  CHECK(readDayText("{\"seen\":1440,\"sun\":3,\"vMax\":10.4,\"wMax\":0.3}", 5, &m, &dark));
  CHECK(m.maxVTenths == 104 && m.bestWTenths == 3);  // 10.4 is 10.3999996 as a float
  // The client sends tenths. A figure between two tenths goes to the nearer one.
  CHECK(readDayText("{\"seen\":1440,\"sun\":600,\"vMax\":19.26,\"wMax\":54.96}", 5, &m, &dark));
  CHECK(m.maxVTenths == 193 && m.bestWTenths == 550);
  CHECK(readDayText("{\"seen\":1440,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":31}", 5, &m, &dark));
  CHECK(dark == 31);
  CHECK(m.sunMin == 0 && m.maxVTenths == 0 && m.bestWTenths == 0);
  // A power beyond what the mark holds is capped.
  CHECK(readDayText("{\"seen\":1440,\"sun\":600,\"vMax\":200,\"wMax\":20000}", 5, &m, &dark));
  CHECK(m.maxVTenths == 2000);
  CHECK(m.bestWTenths == 0xFFFF);
  // A day too long for its minutes (reports missed for weeks) keeps its share of sun.
  CHECK(readDayText("{\"seen\":131070,\"sun\":43690,\"vMax\":19,\"wMax\":50}", 5, &m, &dark));
  CHECK(m.seenMin == 0xFFFF);
  CHECK(m.sunMin == 21845);
  CHECK(sunPerDay(m) == 480);
  // ... and a minute of it at the least when it had any: only a report without sun is a day
  // without.
  CHECK(readDayText("{\"seen\":131070,\"sun\":1,\"vMax\":19,\"wMax\":50}", 5, &m, &dark));
  CHECK(m.seenMin == 0xFFFF && m.sunMin == 1);
  CHECK(readDayText("{\"seen\":4000000000,\"sun\":3,\"vMax\":19,\"wMax\":50}", 5, &m, &dark));
  CHECK(m.seenMin == 0xFFFF && m.sunMin == 1);
  CHECK(readDayText("{\"seen\":131070,\"sun\":2,\"vMax\":19,\"wMax\":50}", 5, &m, &dark));
  CHECK(m.sunMin == 1);
  CHECK(readDayText("{\"seen\":131070,\"sun\":4,\"vMax\":19,\"wMax\":50}", 5, &m, &dark));
  CHECK(m.sunMin == 2);
  CHECK(readDayText("{\"seen\":131070,\"sun\":0,\"vMax\":19,\"wMax\":50}", 5, &m, &dark));
  CHECK(m.seenMin == 0xFFFF && m.sunMin == 0);

  const char *const kBad[] = {
      "{}",
      "{\"sun\":612,\"vMax\":19.2,\"wMax\":54.9}",
      "{\"seen\":1437,\"vMax\":19.2,\"wMax\":54.9}",
      "{\"seen\":1437,\"sun\":612,\"wMax\":54.9}",
      "{\"seen\":1437,\"sun\":612,\"vMax\":19.2}",
      "{\"seen\":-1,\"sun\":0,\"vMax\":19.2,\"wMax\":54.9}",
      "{\"seen\":1437,\"sun\":1438,\"vMax\":19.2,\"wMax\":54.9}",
      "{\"seen\":1437.5,\"sun\":612,\"vMax\":19.2,\"wMax\":54.9}",
      "{\"seen\":\"1437\",\"sun\":612,\"vMax\":19.2,\"wMax\":54.9}",
      "{\"seen\":1437,\"sun\":612,\"vMax\":-1,\"wMax\":54.9}",
      "{\"seen\":1437,\"sun\":612,\"vMax\":201,\"wMax\":54.9}",
      "{\"seen\":1437,\"sun\":612,\"vMax\":19.2,\"wMax\":-0.5}",
      "{\"seen\":1437,\"sun\":612,\"vMax\":19.2,\"wMax\":1e9}",
      "{\"seen\":1437,\"sun\":612,\"vMax\":\"19.2\",\"wMax\":54.9}",
      "{\"seen\":1437,\"sun\":612,\"vMax\":19.2,\"wMax\":54.9,\"dark\":-1}",
      "{\"seen\":1437,\"sun\":612,\"vMax\":19.2,\"wMax\":54.9,\"dark\":70000}",
      "{\"seen\":1437,\"sun\":612,\"vMax\":19.2,\"wMax\":54.9,\"dark\":\"26\"}",
      "[1437,612,19.2,54.9]",
  };
  for (size_t i = 0; i < sizeof(kBad) / sizeof(kBad[0]); ++i) {
    DayMark untouched;
    memset(&untouched, 0x5A, sizeof(untouched));
    uint16_t hours = 7;
    const bool taken = readDayText(kBad[i], 5, &untouched, &hours);
    CHECK(!taken);
    if (taken) {
      printf("  taken: %s\n", kBad[i]);
    }
    CHECK(untouched.end == 0x5A5A5A5AUL && hours == 7);
  }
}

static DayMark markOf(uint32_t end, uint16_t seenMin, uint16_t sunMin, uint16_t maxVTenths = 192,
                      uint16_t bestWTenths = 549) {
  DayMark m;
  memset(&m, 0, sizeof(m));
  m.end = end;
  m.seenMin = seenMin;
  m.sunMin = sunMin;
  m.maxVTenths = maxVTenths;
  m.bestWTenths = bestWTenths;
  return m;
}

static void testJudging() {
  // 20 hours covered is judged; a minute less is not.
  CHECK(judged(markOf(1, 1200, 500)));
  CHECK(!judged(markOf(1, 1199, 500)));
  // Sun per 24 hours covered.
  CHECK(sunPerDay(markOf(1, 1440, 600)) == 600);
  CHECK(sunPerDay(markOf(1, 1200, 600)) == 720);
  CHECK(sunPerDay(markOf(1, 2880, 1200)) == 600);
  // The days around a daily report that went out two hours late, the late hours dark: the
  // day of 26 hours shows a thirteenth less than its 520 minutes, the day of 22 hours an
  // eleventh more than its 440. Both are judged; a day of 18 hours is not.
  CHECK(judged(markOf(1, 1560, 520)) && sunPerDay(markOf(1, 1560, 520)) == 480);
  CHECK(judged(markOf(1, 1320, 440)) && sunPerDay(markOf(1, 1320, 440)) == 480);
  CHECK(!judged(markOf(1, 1080, 300)));
  CHECK(sunPerDay(markOf(1, 1437, 612)) == 613);
  CHECK(sunPerDay(markOf(1, 1439, 720)) == 721);  // 720.5, to the nearest
  CHECK(sunPerDay(markOf(1, 1439, 719)) == 719);  // 719.4997
  CHECK(sunPerDay(markOf(1, 1200, 1300)) == 1440);  // more sun than day cannot be read, but is held to a day
  CHECK(sunPerDay(markOf(1, 0, 0)) == 0);
  CHECK(sunPerDay(markOf(1, 1440, 1440)) == 1440);
  CHECK(sunPerDay(markOf(1, 65535, 65535)) == 1440);
  // One at the least for a day with any sun, where a minute or two in a day that ran on for
  // more than 48 hours would round to none. None only for a day whose report has none.
  CHECK(sunPerDay(markOf(1, 2880, 1)) == 1);    // 0.5, to the nearest
  CHECK(sunPerDay(markOf(1, 2881, 1)) == 1);    // 0.4998
  CHECK(sunPerDay(markOf(1, 3000, 1)) == 1);
  CHECK(sunPerDay(markOf(1, 65535, 1)) == 1);
  CHECK(sunPerDay(markOf(1, 65535, 22)) == 1);  // 0.48
  CHECK(sunPerDay(markOf(1, 65535, 23)) == 1);  // 0.51
  CHECK(sunPerDay(markOf(1, 65535, 69)) == 2);  // 1.52
  CHECK(sunPerDay(markOf(1, 2881, 0)) == 0);
  CHECK(sunPerDay(markOf(1, 65535, 0)) == 0);
  CHECK(sunPerDay(markOf(1, 0, 1)) == 0);       // a day of which polls covered nothing
  // A day without sun: under 30 minutes, and judged.
  CHECK(darkDay(markOf(1, 1440, 0)));
  CHECK(darkDay(markOf(1, 1440, 29)));
  CHECK(!darkDay(markOf(1, 1440, 30)));
  CHECK(!darkDay(markOf(1, 1100, 0)));
  // A day in which the sun cannot have been steady: fewer minutes of it than steady sun takes,
  // and judged.
  CHECK(STEADY_SUN_MIN == 10);
  CHECK(noSteadySun(markOf(1, 1440, 0)));
  CHECK(noSteadySun(markOf(1, 1440, 9)));
  CHECK(!noSteadySun(markOf(1, 1440, 10)));
  CHECK(!noSteadySun(markOf(1, 1440, 29)));
  CHECK(!noSteadySun(markOf(1, 1100, 0)));
  CHECK(noSteadySun(markOf(1, 1200, 0)));
  // By the minutes as the report has them, not per 24 hours covered: 9 minutes in 20 hours are
  // 11 in 24, and still not 10 in a row; 15 minutes in 48 hours are 8 in 24, and may have been.
  CHECK(sunPerDay(markOf(1, 1200, 9)) == 11 && noSteadySun(markOf(1, 1200, 9)));
  CHECK(sunPerDay(markOf(1, 2880, 15)) == 8 && !noSteadySun(markOf(1, 2880, 15)));
  CHECK(darkDay(markOf(1, 2880, 15)));
}

// ---------------------------------------------------------------------------------------------
// The server: the strip
// ---------------------------------------------------------------------------------------------

static const uint32_t kDay0 = 1796371200UL;  // a daily report, UTC seconds

static uint32_t dayEnd(int day) { return kDay0 + (uint32_t)day * kDaySec; }

static void testStripAdd() {
  Strip strip{};
  CHECK(strip.size() == 0);
  CHECK(strip.newest() == nullptr);
  CHECK(strip.add(markOf(dayEnd(2), 1440, 600)));
  CHECK(strip.add(markOf(dayEnd(0), 1440, 601)));
  CHECK(strip.add(markOf(dayEnd(1), 1440, 602)));
  CHECK(strip.size() == 3);
  CHECK(strip.at(0).sunMin == 601 && strip.at(1).sunMin == 602 && strip.at(2).sunMin == 600);
  CHECK(strip.newest()->end == dayEnd(2));
  // The same day again replaces itself.
  CHECK(strip.add(markOf(dayEnd(1), 1440, 333)));
  CHECK(strip.size() == 3);
  CHECK(strip.at(1).sunMin == 333);
  // Fourteen days are kept: the oldest goes.
  for (int day = 3; day < 14; ++day) {
    CHECK(strip.add(markOf(dayEnd(day), 1440, (uint16_t)(600 + day))));
  }
  CHECK(strip.size() == STRIP_DAYS);
  CHECK(strip.at(0).end == dayEnd(0));
  CHECK(strip.add(markOf(dayEnd(14), 1440, 614)));
  CHECK(strip.size() == STRIP_DAYS);
  CHECK(strip.at(0).end == dayEnd(1));
  CHECK(strip.newest()->end == dayEnd(14));
  // A day older than all of them is not taken; one between two of them is, and pushes the
  // oldest out.
  CHECK(!strip.add(markOf(dayEnd(0), 1440, 1)));
  CHECK(strip.at(0).end == dayEnd(1));
  CHECK(strip.add(markOf(dayEnd(5) + 3600, 1440, 2)));
  CHECK(strip.size() == STRIP_DAYS);
  CHECK(strip.at(0).end == dayEnd(2));
  CHECK(strip.at(3).end == dayEnd(5) && strip.at(4).end == dayEnd(5) + 3600 && strip.at(5).end == dayEnd(6));
  for (uint8_t i = 1; i < strip.size(); ++i) {
    CHECK(strip.at(i - 1).end < strip.at(i).end);
  }
  strip.clear();
  CHECK(strip.size() == 0);
}

static void testUsualSun() {
  Strip strip{};
  // Fewer than five days that count: nothing is usual yet.
  for (int day = 0; day < 4; ++day) {
    strip.add(markOf(dayEnd(day), 1440, 600));
  }
  CHECK(strip.usualSunMin() == 0);
  strip.add(markOf(dayEnd(4), 1440, 0));     // a day without sun does not count
  strip.add(markOf(dayEnd(5), 1000, 400));   // nor does a day that is not judged
  CHECK(strip.usualSunMin() == 0);
  strip.add(markOf(dayEnd(6), 1440, 700));
  CHECK(strip.usualSunMin() == 600);         // 600 600 600 600 700
  strip.add(markOf(dayEnd(7), 1440, 800));
  CHECK(strip.usualSunMin() == 600);         // 600 600 600 600 700 800: (600 + 600) / 2
  strip.add(markOf(dayEnd(8), 1440, 900));
  CHECK(strip.usualSunMin() == 600);         // 600 x4 700 800 900
  strip.add(markOf(dayEnd(9), 1440, 1000));
  CHECK(strip.usualSunMin() == 650);         // 600 x4 700 800 900 1000: (600 + 700) / 2
  // Per 24 hours covered.
  Strip partial{};
  for (int day = 0; day < 5; ++day) {
    partial.add(markOf(dayEnd(day), 1200, 500));
  }
  CHECK(partial.usualSunMin() == 600);
  // Too little sun to be the measure of anything.
  Strip dim{};
  for (int day = 0; day < 6; ++day) {
    dim.add(markOf(dayEnd(day), 1440, 119));
  }
  CHECK(dim.usualSunMin() == 0);
  dim.clear();
  for (int day = 0; day < 6; ++day) {
    dim.add(markOf(dayEnd(day), 1440, 120));
  }
  CHECK(dim.usualSunMin() == 120);
}

// ---------------------------------------------------------------------------------------------
// The server: dropping out
// ---------------------------------------------------------------------------------------------

// Adds a day and gives what it changed.
static uint16_t addDay(ClientPanel &panel, int day, uint16_t sunMin, uint16_t seenMin = 1440, uint16_t darkHours = 0) {
  uint16_t changes = 0xFFFF;
  CHECK(panel.addDay(markOf(dayEnd(day), seenMin, sunMin), darkHours, &changes));
  return changes;
}

// A day of 20 covered hours that ended `n` times 20 hours after day 5's end: the days of a
// client whose reports come 20 hours apart.
static uint16_t addDay20(ClientPanel &panel, int n, uint16_t sunMin, uint16_t seenMin = 1200) {
  uint16_t changes = 0xFFFF;
  CHECK(panel.addDay(markOf(dayEnd(5) + (uint32_t)n * 20UL * kHourSec, seenMin, sunMin), 0, &changes));
  return changes;
}

static void testDroppingOut() {
  // A clear summer week, then a panel whose connection opens from 10:30 to 16:30 (266 minutes
  // of sun by the simulation, against 829).
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  CHECK(panel.status() == STATUS_NONE);
  for (int day = 0; day < 7; ++day) {
    CHECK(addDay(panel, day, 829) == 0);
  }
  CHECK(panel.status() == STATUS_OK);
  CHECK(addDay(panel, 7, 266) == 0);            // one short day says nothing
  CHECK(panel.status() == STATUS_OK);
  CHECK(addDay(panel, 8, 266) == CHANGE_DROP_BEGAN);
  CHECK(panel.status() == STATUS_DROPPING);
  CHECK(panel.usualSunMin == 829);
  // It stays said, against the same usual figure, however long it lasts: two weeks of short
  // days do not become the usual ones.
  for (int day = 9; day < 40; ++day) {
    CHECK(addDay(panel, day, 266) == 0);
    CHECK(panel.status() == STATUS_DROPPING);
    CHECK(panel.usualSunMin == 829);
  }
  CHECK(panel.strip.usualSunMin() == 266);
  // The connection is remade: one good day is not enough, two of three are.
  CHECK(addDay(panel, 40, 600) == 0);
  CHECK(panel.status() == STATUS_DROPPING);
  CHECK(addDay(panel, 41, 610) == CHANGE_DROP_ENDED);
  CHECK(panel.status() == STATUS_OK);
  CHECK(panel.usualSunMin == 0);
  // The strip still holds twelve short days, which are the usual ones now: nothing begins.
  CHECK(addDay(panel, 42, 620) == 0);
  CHECK(panel.status() == STATUS_OK);
}

static void testDroppingPatterns() {
  // Short, good, short: 2 of the last 3.
  ClientPanel a;
  memset(&a, 0, sizeof(a));
  for (int day = 0; day < 6; ++day) addDay(a, day, 800);
  CHECK(addDay(a, 6, 300) == 0);
  CHECK(addDay(a, 7, 800) == 0);
  CHECK(addDay(a, 8, 300) == CHANGE_DROP_BEGAN);
  // Short, good, good, short: not.
  ClientPanel b;
  memset(&b, 0, sizeof(b));
  for (int day = 0; day < 6; ++day) addDay(b, day, 800);
  CHECK(addDay(b, 6, 300) == 0);
  CHECK(addDay(b, 7, 800) == 0);
  CHECK(addDay(b, 8, 800) == 0);
  CHECK(addDay(b, 9, 300) == 0);
  CHECK(b.status() == STATUS_OK);
  // At 60% of the usual it is not short; a minute under, it is. 60% of 800 is 480.
  ClientPanel c;
  memset(&c, 0, sizeof(c));
  for (int day = 0; day < 6; ++day) addDay(c, day, 800);
  CHECK(addDay(c, 6, 480) == 0);
  CHECK(addDay(c, 7, 480) == 0);
  CHECK(addDay(c, 8, 479) == 0);
  CHECK(addDay(c, 9, 479) == CHANGE_DROP_BEGAN);
  // Heavy overcast (638 minutes against 829) is not short: cloud does not do it.
  ClientPanel d;
  memset(&d, 0, sizeof(d));
  for (int day = 0; day < 6; ++day) addDay(d, day, 829);
  for (int day = 6; day < 12; ++day) CHECK(addDay(d, day, 638) == 0);
  CHECK(d.status() == STATUS_OK);
  // Nothing is usual with fewer than five days, so nothing begins: two good days, then short
  // ones. By the fifth day the short days are the usual ones.
  ClientPanel e;
  memset(&e, 0, sizeof(e));
  for (int day = 0; day < 2; ++day) addDay(e, day, 800);
  CHECK(addDay(e, 2, 300) == 0);
  CHECK(addDay(e, 3, 300) == 0);
  CHECK(e.strip.usualSunMin() == 0);
  CHECK(addDay(e, 4, 300) == 0);
  CHECK(e.strip.usualSunMin() == 300);
  CHECK(addDay(e, 5, 300) == 0);
  CHECK(e.status() == STATUS_OK);
  // Three good days and two short ones are five: the good ones are still the usual.
  ClientPanel e2;
  memset(&e2, 0, sizeof(e2));
  for (int day = 0; day < 3; ++day) addDay(e2, day, 800);
  CHECK(addDay(e2, 3, 300) == 0);
  CHECK(addDay(e2, 4, 300) == CHANGE_DROP_BEGAN);
  CHECK(e2.usualSunMin == 800);
  // Days that are not judged are neither short nor good.
  ClientPanel f;
  memset(&f, 0, sizeof(f));
  for (int day = 0; day < 6; ++day) addDay(f, day, 800);
  CHECK(addDay(f, 6, 100, 1000) == 0);
  CHECK(addDay(f, 7, 100, 1000) == 0);
  CHECK(f.status() == STATUS_OK);
  CHECK(addDay(f, 8, 300) == 0);
  CHECK(addDay(f, 9, 300) == CHANGE_DROP_BEGAN);
  CHECK(addDay(f, 10, 800, 1000) == 0);
  CHECK(addDay(f, 11, 800, 1000) == 0);
  CHECK(addDay(f, 12, 800, 1000) == 0);
  CHECK(f.status() == STATUS_DROPPING);
  CHECK(addDay(f, 13, 800) == 0);
  CHECK(addDay(f, 14, 800) == CHANGE_DROP_ENDED);
}

static void testDroppingWindow() {
  // A report was missed: the two short days are two days apart, with nothing between. Both are
  // within the last three days.
  ClientPanel a;
  memset(&a, 0, sizeof(a));
  for (int day = 0; day < 6; ++day) addDay(a, day, 800);
  CHECK(addDay(a, 6, 300) == 0);
  CHECK(addDay(a, 8, 300) == CHANGE_DROP_BEGAN);
  // Three days apart: the first is no longer one of the last three.
  ClientPanel b;
  memset(&b, 0, sizeof(b));
  for (int day = 0; day < 6; ++day) addDay(b, day, 800);
  CHECK(addDay(b, 6, 300) == 0);
  CHECK(addDay(b, 9, 300) == 0);
  CHECK(b.status() == STATUS_OK);
  // The reports come an hour late, or early: still the last three days.
  ClientPanel c;
  memset(&c, 0, sizeof(c));
  for (int day = 0; day < 6; ++day) addDay(c, day, 800);
  uint16_t changes = 0;
  CHECK(c.addDay(markOf(dayEnd(6) - 3600, 1440, 300), 0, &changes) && changes == 0);
  CHECK(c.addDay(markOf(dayEnd(7), 1440, 800), 0, &changes) && changes == 0);
  CHECK(c.addDay(markOf(dayEnd(8) + 3600, 1440, 300), 0, &changes) && changes == CHANGE_DROP_BEGAN);

  // The last three days, and not all that ended within the 60 hours. Days of 20 hours, as when
  // the hour of the report is moved, put four of them into that time. In 20 covered hours 250
  // minutes of sun are 300 a day, which is short of the usual 800, and 667 are 800.
  CHECK(sunPerDay(markOf(1, 1200, 250)) == 300 && sunPerDay(markOf(1, 1200, 667)) == 800);
  ClientPanel d;
  memset(&d, 0, sizeof(d));
  for (int day = 0; day < 6; ++day) addDay(d, day, 800);
  // Short, good, good, short: one of the last three is short, and nothing begins. (Two of the
  // four in the 60 hours are, which used to begin it.)
  CHECK(addDay20(d, 1, 250) == 0);
  CHECK(addDay20(d, 2, 667) == 0);
  CHECK(addDay20(d, 3, 667) == 0);
  CHECK(addDay20(d, 4, 250) == 0);
  CHECK(d.status() == STATUS_OK && d.usualSunMin == 0 && d.owed == 0);
  CHECK(d.strip.at(d.strip.size() - 4).end + DROP_WINDOW_SEC == d.strip.newest()->end);
  // The next short day is the second of the last three.
  CHECK(addDay20(d, 5, 250) == CHANGE_DROP_BEGAN);
  CHECK(d.usualSunMin == 800 && d.owed == OWED_DROP);
  // It ends the same way. Good, short, short, good: one of the last three is good, and nothing
  // ends, though two of the four in the 60 hours are. The good day after that ends it.
  CHECK(addDay20(d, 6, 250) == 0);
  CHECK(addDay20(d, 7, 250) == 0);
  CHECK(addDay20(d, 8, 667) == 0);
  CHECK(addDay20(d, 9, 250) == 0);
  CHECK(addDay20(d, 10, 250) == 0);
  CHECK(addDay20(d, 11, 667) == 0);
  CHECK(d.status() == STATUS_DROPPING && d.usualSunMin == 800 && d.owed == OWED_DROP);
  CHECK(addDay20(d, 12, 667) == CHANGE_DROP_ENDED);
  CHECK(d.status() == STATUS_OK && d.usualSunMin == 0 && d.owed == 0);
  // A day that was not judged is passed over, and is not one of the three: short, good, a day
  // with too few polls, short are two short days of the last three that were judged.
  ClientPanel e;
  memset(&e, 0, sizeof(e));
  for (int day = 0; day < 6; ++day) addDay(e, day, 800);
  CHECK(addDay20(e, 1, 250) == 0);
  CHECK(addDay20(e, 2, 667) == 0);
  CHECK(addDay20(e, 3, 100, 1000) == 0);
  CHECK(addDay20(e, 4, 250) == CHANGE_DROP_BEGAN);
  // The 60 hours still hold: of days 24 hours apart, the same four have the first short day
  // 72 hours before the last, and it is not one of them, though it is one of the last three
  // that were judged. The alert waits for the next short day.
  ClientPanel f;
  memset(&f, 0, sizeof(f));
  for (int day = 0; day < 6; ++day) addDay(f, day, 800);
  CHECK(addDay(f, 6, 300) == 0);
  CHECK(addDay(f, 7, 800) == 0);
  CHECK(addDay(f, 8, 100, 1000) == 0);
  CHECK(addDay(f, 9, 300) == 0);
  CHECK(f.status() == STATUS_OK);
  CHECK(f.strip.newest()->end - f.strip.at(f.strip.size() - 4).end == DROP_WINDOW_SEC + 12UL * kHourSec);
  CHECK(addDay(f, 10, 300) == CHANGE_DROP_BEGAN);
  CHECK(f.usualSunMin == 800 && f.owed == OWED_DROP);
  // With two days in three not judged, no two days that were judged end within 60 hours of each
  // other, and a panel that is short on every day that was judged is not said to drop out.
  ClientPanel f2;
  memset(&f2, 0, sizeof(f2));
  for (int day = 0; day < 6; ++day) addDay(f2, day, 800);
  for (int day = 6; day <= 14; ++day) {
    CHECK(addDay(f2, day, day % 3 == 2 ? 300 : 100, day % 3 == 2 ? 1440 : 1000) == 0);
  }
  CHECK(f2.status() == STATUS_OK && f2.usualSunMin == 0 && f2.owed == 0);
  CHECK(f2.strip.usualSunMin() == 800);  // they are still short of what is usual
  uint8_t shortDays = 0, alarmDays = 0, goodDays = 0;
  f2.strip.lastDays(800, &shortDays, &alarmDays, &goodDays);
  CHECK(shortDays == 1 && alarmDays == 0 && goodDays == 0);
  // Nor does such a panel's dropping out end: two days in three not judged leave one good day.
  ClientPanel f3;
  memset(&f3, 0, sizeof(f3));
  for (int day = 0; day < 6; ++day) addDay(f3, day, 800);
  CHECK(addDay(f3, 6, 300) == 0);
  CHECK(addDay(f3, 7, 300) == CHANGE_DROP_BEGAN);
  for (int day = 8; day <= 16; ++day) {
    CHECK(addDay(f3, day, day % 3 == 1 ? 800 : 100, day % 3 == 1 ? 1440 : 1000) == 0);
  }
  CHECK(f3.status() == STATUS_DROPPING && f3.usualSunMin == 800 && f3.owed == OWED_DROP);
  // However many days ended within the 60 hours, the last three are looked at. Here six did, 12
  // hours apart. (Days that are judged have 20 covered hours each, so a client's own clock does
  // not make that. The count does not lean on it.)
  ClientPanel g;
  memset(&g, 0, sizeof(g));
  for (int day = 0; day < 6; ++day) addDay(g, day, 800);
  const uint32_t from = dayEnd(5);
  const uint32_t k12h = 12UL * kHourSec;
  CHECK(g.addDay(markOf(from + 1 * k12h, 1440, 300), 0, &changes) && changes == 0);
  CHECK(g.addDay(markOf(from + 2 * k12h, 1440, 800), 0, &changes) && changes == 0);
  CHECK(g.addDay(markOf(from + 3 * k12h, 1440, 800), 0, &changes) && changes == 0);
  CHECK(g.addDay(markOf(from + 4 * k12h, 1440, 300), 0, &changes) && changes == 0);
  CHECK(g.addDay(markOf(from + 5 * k12h, 1440, 800), 0, &changes) && changes == 0);
  CHECK(g.addDay(markOf(from + 6 * k12h, 1440, 800), 0, &changes) && changes == 0);
  CHECK(g.addDay(markOf(from + 7 * k12h, 1440, 300), 0, &changes) && changes == 0);
  CHECK(g.addDay(markOf(from + 8 * k12h, 1440, 300), 0, &changes) && changes == CHANGE_DROP_BEGAN);
}

static void statusText(const ClientPanel &panel, char *out, size_t size);

// What is usual is taken from the two weeks up to the newest day. The strip keeps a number of
// days, not a span of time, so after a client was away it still holds days from before.
static void testUsualWindow() {
  // A clear summer week, half a year without the client, and then winter days with 480 minutes
  // of sun. Held against the summer's 829 they would be short days, and the second of them
  // would begin a dropping out.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 7; ++day) {
    CHECK(addDay(panel, day, 829) == 0);
  }
  CHECK(panel.strip.usualSunMin() == 829);
  CHECK(addDay(panel, 182, 480) == 0);
  CHECK(panel.strip.usualSunMin() == 0);  // one day of this season is not what is usual
  CHECK(addDay(panel, 183, 480) == 0);
  CHECK(panel.status() == STATUS_OK);
  CHECK(panel.usualSunMin == 0 && panel.owed == 0);
  // The site page gets no usual figure until this season has its five days.
  char text[192];
  statusText(panel, text, sizeof(text));
  CHECK(strstr(text, "\"usual\"") == nullptr);
  CHECK(addDay(panel, 184, 480) == 0);
  CHECK(addDay(panel, 185, 480) == 0);
  CHECK(panel.strip.usualSunMin() == 0);
  CHECK(addDay(panel, 186, 480) == 0);
  CHECK(panel.strip.usualSunMin() == 480);
  CHECK(panel.strip.size() == 12);  // the summer's days are still held, and do not count
  statusText(panel, text, sizeof(text));
  CHECK(strstr(text, "\"usual\":480") != nullptr);
  // A panel that then drops out is held against the winter's figure.
  CHECK(addDay(panel, 187, 150) == 0);
  CHECK(addDay(panel, 188, 150) == CHANGE_DROP_BEGAN);
  CHECK(panel.usualSunMin == 480);

  // A day that ended exactly two weeks before the newest still counts; a second more, and it
  // does not.
  Strip edge{};
  edge.add(markOf(dayEnd(0), 1440, 600));
  for (int day = 11; day <= 14; ++day) {
    edge.add(markOf(dayEnd(day), 1440, 600));
  }
  CHECK(dayEnd(14) - dayEnd(0) == USUAL_WINDOW_SEC);
  CHECK(edge.usualSunMin() == 600);
  Strip past{};
  past.add(markOf(dayEnd(0) - 1, 1440, 600));
  for (int day = 11; day <= 14; ++day) {
    past.add(markOf(dayEnd(day), 1440, 600));
  }
  CHECK(past.usualSunMin() == 0);
  // The days from before do not move the median of the days that count: of all twelve it would
  // be 829.
  Strip mixed{};
  for (int day = 0; day < 7; ++day) {
    mixed.add(markOf(dayEnd(day), 1440, 829));
  }
  for (int day = 100; day < 105; ++day) {
    mixed.add(markOf(dayEnd(day), 1440, 400));
  }
  CHECK(mixed.usualSunMin() == 400);
  // The two weeks move with the newest day, for a client whose reports come now and then.
  Strip moving{};
  for (int day = 0; day < 5; ++day) {
    moving.add(markOf(dayEnd(day), 1440, 600));
  }
  moving.add(markOf(dayEnd(14), 1440, 700));
  CHECK(moving.usualSunMin() == 600);  // days 0 to 4 and 14: 600 x5 700
  moving.add(markOf(dayEnd(15), 1440, 700));
  CHECK(moving.usualSunMin() == 600);  // 1 to 4, 14 and 15: 600 x4 700 700
  moving.add(markOf(dayEnd(17), 1440, 700));
  CHECK(moving.usualSunMin() == 700);  // 3, 4, 14, 15 and 17: 600 600 700 700 700
  moving.add(markOf(dayEnd(19), 1440, 700));
  CHECK(moving.usualSunMin() == 0);    // 14, 15, 17 and 19: four days
  // A day that arrives late counts when it ended within the two weeks.
  moving.add(markOf(dayEnd(18), 1440, 700));
  CHECK(moving.usualSunMin() == 700);
  CHECK(moving.newest()->end == dayEnd(19));

  // A panel that was dropping out when its client went quiet is still held against the figure
  // it was told with, however long the silence: nothing begins again, and nothing is owed again.
  ClientPanel latched;
  memset(&latched, 0, sizeof(latched));
  for (int day = 0; day < 7; ++day) {
    addDay(latched, day, 829);
  }
  addDay(latched, 7, 266);
  CHECK(addDay(latched, 8, 266) == CHANGE_DROP_BEGAN);
  latched.told(OWED_DROP);
  CHECK(addDay(latched, 190, 480) == 0);
  CHECK(latched.status() == STATUS_DROPPING && latched.usualSunMin == 829 && latched.owed == 0);
  statusText(latched, text, sizeof(text));
  CHECK(strstr(text, "\"usual\":829") != nullptr);
  // Winter days under 60% of the summer's figure (497 minutes) do not end it ...
  CHECK(addDay(latched, 191, 480) == 0);
  CHECK(latched.status() == STATUS_DROPPING);
  // ... and two of three that reach it do, as before.
  CHECK(addDay(latched, 192, 500) == 0);
  CHECK(addDay(latched, 193, 500) == CHANGE_DROP_ENDED);
  CHECK(latched.status() == STATUS_OK && latched.usualSunMin == 0);
  // From then on, what is usual is this season's.
  CHECK(latched.strip.usualSunMin() == 0);    // four days of it so far
  CHECK(addDay(latched, 194, 150) == 0);
  CHECK(latched.strip.usualSunMin() == 480);  // 150 480 480 500 500
  CHECK(addDay(latched, 195, 150) == CHANGE_DROP_BEGAN);
  CHECK(latched.usualSunMin == 480 && latched.owed == OWED_DROP);
}

static void testDarkDaysAreNotDroppingOut() {
  // The panel dies: days without any sun are the alarm's to report.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 7; ++day) addDay(panel, day, 829);
  for (int day = 7; day < 12; ++day) {
    CHECK(addDay(panel, day, 0) == 0);
    CHECK(panel.status() == STATUS_DARK_DAY);
    CHECK(panel.usualSunMin == 0);
  }
  // One short day next to a dark one is not two short days either.
  CHECK(addDay(panel, 12, 300) == 0);
  CHECK(panel.status() == STATUS_OK);
  CHECK(addDay(panel, 13, 300) == CHANGE_DROP_BEGAN);
  // A panel that drops out and then dies: the dropping out does not end with days without sun.
  for (int day = 14; day < 20; ++day) {
    CHECK(addDay(panel, day, 0) == 0);
    CHECK(panel.usualSunMin == 829);
    CHECK(panel.status() == STATUS_DARK_DAY);
  }
  CHECK(addDay(panel, 20, 829) == 0);
  CHECK(panel.status() == STATUS_DROPPING);
  CHECK(addDay(panel, 21, 829) == CHANGE_DROP_ENDED);

  // The alarm's days are those in which the sun cannot have been steady, with under 10 minutes
  // of it (noSteadySun()), and not every day without sun, which is one with under 30. Steady sun
  // for 20 minutes a day starts the alarm's 26 hours over every day, so the alarm never comes:
  // two such days are a panel that drops out. (They used not to count either, and nothing at all
  // told of such a panel.)
  ClientPanel twenty;
  memset(&twenty, 0, sizeof(twenty));
  for (int day = 0; day < 7; ++day) addDay(twenty, day, 829);
  CHECK(addDay(twenty, 7, 20) == 0);
  CHECK(twenty.status() == STATUS_DARK_DAY);
  CHECK(addDay(twenty, 8, 20) == CHANGE_DROP_BEGAN);
  CHECK(twenty.usualSunMin == 829 && twenty.owed == OWED_DROP);
  // What the site page tells of is the newest day, which had no sun to speak of.
  CHECK(twenty.status() == STATUS_DARK_DAY);
  char text[DROP_ALERT_TEXT_MAX];
  describeDropAlert(twenty, "Silas", text, sizeof(text));
  CHECK_TEXT(text, "Silas: the solar panel is dropping out. On 2 of the last 3 days it showed sun for less than "
                   "60% of the usual 13.8 h a day (0.3 h in the last day). Cloud alone should not do this: "
                   "look for a loose or corroded connection, a failing panel or new shade.");
  // It ends as any dropping out does, and days without sun do not end it.
  CHECK(addDay(twenty, 9, 0) == 0);
  CHECK(addDay(twenty, 10, 829) == 0);
  CHECK(addDay(twenty, 11, 829) == CHANGE_DROP_ENDED);
  // At 10 minutes a day it is so, ...
  ClientPanel ten;
  memset(&ten, 0, sizeof(ten));
  for (int day = 0; day < 7; ++day) addDay(ten, day, 829);
  CHECK(addDay(ten, 7, 10) == 0);
  CHECK(addDay(ten, 8, 10) == CHANGE_DROP_BEGAN);
  // ... and at 9 the days are the alarm's, however many.
  ClientPanel nine;
  memset(&nine, 0, sizeof(nine));
  for (int day = 0; day < 7; ++day) addDay(nine, day, 829);
  for (int day = 7; day < 12; ++day) {
    CHECK(addDay(nine, day, 9) == 0);
    CHECK(nine.usualSunMin == 0 && nine.owed == 0);
  }
  // One day of each kind is one short day that counts: the next one makes two.
  ClientPanel mixed;
  memset(&mixed, 0, sizeof(mixed));
  for (int day = 0; day < 7; ++day) addDay(mixed, day, 829);
  CHECK(addDay(mixed, 7, 9) == 0);
  CHECK(addDay(mixed, 8, 20) == 0);
  CHECK(addDay(mixed, 9, 20) == CHANGE_DROP_BEGAN);
  // By the day's minutes as reported: 9 minutes in 20 covered hours are 11 a day, and the
  // alarm's still; 15 minutes in a day of 48 covered hours are 8 a day, and count.
  ClientPanel raw;
  memset(&raw, 0, sizeof(raw));
  for (int day = 0; day < 7; ++day) addDay(raw, day, 829);
  CHECK(addDay(raw, 7, 9, 1200) == 0);
  CHECK(addDay(raw, 8, 9, 1200) == 0);
  CHECK(raw.usualSunMin == 0);
  CHECK(addDay(raw, 10, 15, 2880) == 0);
  CHECK(addDay(raw, 12, 15, 2880) == CHANGE_DROP_BEGAN);
}

static void testLateAndRepeatedDays() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 7; ++day) addDay(panel, day, 829);
  CHECK(addDay(panel, 9, 266) == 0);
  CHECK(panel.saidAt == dayEnd(9));
  // The day before arrives late. It is kept and looked at as a new day is (the review's
  // twenty-second round): with it two of the last three days are short, and the dropping out
  // begins. What its report says of the alarm is older than what is held, and is not taken.
  CHECK(addDay(panel, 8, 266, 1440, 31) == CHANGE_DROP_BEGAN);
  CHECK(panel.status() == STATUS_DROPPING && panel.usualSunMin == 829 && panel.owed == OWED_DROP);
  CHECK(panel.strip.size() == 9);
  CHECK(panel.darkHours == 0 && panel.saidAt == dayEnd(9));
  // Either report handled a second time (the server restarted while it handled it) begins
  // nothing again, and neither does the next day, also short.
  CHECK(addDay(panel, 9, 266) == 0);
  CHECK(addDay(panel, 8, 266) == 0);
  CHECK(panel.status() == STATUS_DROPPING && panel.usualSunMin == 829 && panel.owed == OWED_DROP);
  CHECK(panel.strip.size() == 9);
  CHECK(addDay(panel, 10, 266) == 0);
  CHECK(addDay(panel, 10, 266) == 0);
  CHECK(panel.status() == STATUS_DROPPING);
  CHECK(panel.strip.size() == 10);
  // A day a second time says nothing of the alarm either: what it said the first time holds ...
  CHECK(addDay(panel, 10, 266, 1440, 31) == 0);
  CHECK(panel.darkHours == 0);
  CHECK(panel.saidAt == dayEnd(10));
  // ... and so does what an alarm note of the same minute said since.
  CHECK(panel.say(dayEnd(10), 26));
  CHECK(addDay(panel, 10, 266) == 0);
  CHECK(panel.darkHours == 26);
  CHECK(panel.say(dayEnd(10), 0));
  // The end of a dropping out is no different: a good day, then the good day before it arriving
  // late, end it. The first of the two a second time, and the next day, end or begin nothing.
  ClientPanel ending;
  memset(&ending, 0, sizeof(ending));
  for (int day = 0; day < 7; ++day) addDay(ending, day, 829);
  addDay(ending, 7, 266);
  CHECK(addDay(ending, 8, 266) == CHANGE_DROP_BEGAN);
  CHECK(addDay(ending, 10, 829) == 0);
  CHECK(ending.status() == STATUS_DROPPING);
  CHECK(addDay(ending, 9, 829) == CHANGE_DROP_ENDED);
  CHECK(ending.status() == STATUS_OK && ending.usualSunMin == 0 && ending.owed == 0);
  CHECK(addDay(ending, 10, 829) == 0);
  CHECK(addDay(ending, 11, 829) == 0);
  CHECK(ending.status() == STATUS_OK);
  // A day older than all the days held is not kept.
  for (int day = 11; day < 30; ++day) addDay(panel, day, 829);
  uint16_t changes = 0xFFFF;
  CHECK(!panel.addDay(markOf(dayEnd(1), 1440, 0), 5, &changes));
  CHECK(changes == 0);
  CHECK(panel.darkHours == 0);

  // A late day into a full strip is no different: it pushes the oldest day out, and with it two
  // of the last three days are short.
  ClientPanel full;
  memset(&full, 0, sizeof(full));
  for (int day = 0; day < 12; ++day) addDay(full, day, 829);
  CHECK(addDay(full, 13, 266) == 0);
  CHECK(addDay(full, 14, 829) == 0);
  CHECK(full.strip.size() == STRIP_DAYS && full.strip.at(0).end == dayEnd(0));
  CHECK(addDay(full, 12, 266) == CHANGE_DROP_BEGAN);
  CHECK(full.strip.size() == STRIP_DAYS && full.strip.at(0).end == dayEnd(1));
  CHECK(full.status() == STATUS_DROPPING && full.usualSunMin == 829 && full.owed == OWED_DROP);
  CHECK(addDay(full, 15, 266) == 0);
  // And it ends one: a good day late, which makes two good days of the last three.
  ClientPanel fullEnding;
  memset(&fullEnding, 0, sizeof(fullEnding));
  for (int day = 0; day < 11; ++day) addDay(fullEnding, day, 829);
  addDay(fullEnding, 11, 266);
  CHECK(addDay(fullEnding, 12, 266) == CHANGE_DROP_BEGAN);
  CHECK(addDay(fullEnding, 14, 829) == 0);
  CHECK(fullEnding.strip.size() == STRIP_DAYS);
  CHECK(addDay(fullEnding, 13, 829) == CHANGE_DROP_ENDED);
  CHECK(fullEnding.strip.size() == STRIP_DAYS && fullEnding.strip.at(0).end == dayEnd(1));
  CHECK(fullEnding.status() == STATUS_OK && fullEnding.usualSunMin == 0 && fullEnding.owed == 0);
  CHECK(addDay(fullEnding, 15, 829) == 0);

  // A late day that ended before the last 60 hours is looked at too: it can be the fifth day
  // that gives a usual figure, and the days after it are then short against it.
  ClientPanel fifth;
  memset(&fifth, 0, sizeof(fifth));
  CHECK(addDay(fifth, 2, 829) == 0);
  CHECK(addDay(fifth, 3, 829) == 0);
  CHECK(addDay(fifth, 5, 266) == 0);
  CHECK(addDay(fifth, 6, 266) == 0);
  CHECK(fifth.strip.usualSunMin() == 0);
  CHECK(addDay(fifth, 1, 829) == CHANGE_DROP_BEGAN);
  CHECK(fifth.usualSunMin == 829 && fifth.owed == OWED_DROP && fifth.saidAt == dayEnd(6));
  CHECK(fifth.dropAt == dayEnd(1));

  // A report handled a second time is not looked at again: its day is held, and it begins or
  // ends nothing, as it did not the first time. So also right after its day ended a dropping
  // out, when the days held now have a higher usual figure than the one the dropping out was
  // held against. Days of 5 hours of sun were usual, and the panel dropped out. Its client then
  // reported only every third day, days of 13.8 hours, so that no two good days ended it. Two
  // days of 6.7 hours do, and are short against the 13.8 hours usual now: the next day begins
  // it again, and not the day's report a second time.
  ClientPanel twice;
  memset(&twice, 0, sizeof(twice));
  for (int day = 0; day < 7; ++day) addDay(twice, day, 300);
  addDay(twice, 7, 100);
  CHECK(addDay(twice, 8, 100) == CHANGE_DROP_BEGAN && twice.usualSunMin == 300 && twice.dropAt == dayEnd(8));
  for (int day = 11; day <= 20; day += 3) CHECK(addDay(twice, day, 829) == 0);
  CHECK(addDay(twice, 23, 400) == 0);
  CHECK(addDay(twice, 24, 400) == CHANGE_DROP_ENDED);
  CHECK(twice.strip.usualSunMin() == 829);
  CHECK(addDay(twice, 24, 400) == 0);
  CHECK(twice.usualSunMin == 0 && twice.dropAt == 0 && twice.owed == 0 && twice.status() == STATUS_OK);
  CHECK(addDay(twice, 25, 400) == CHANGE_DROP_BEGAN && twice.usualSunMin == 829 && twice.dropAt == dayEnd(25));

  // What a late day says of the alarm is not taken, whatever the panel holds: also not by one
  // whose line in the file says less than its days do (no line that the server writes does, and
  // the reader takes one).
  // (A line as this version writes it, and one as the version before the profiles wrote it.)
  for (int version = CLIENT_VERSION_1; version <= CLIENT_VERSION; ++version) {
    JsonDocument doc;
    JsonArray line = doc.to<JsonArray>();
    line.add(version);
    line.add(0);
    line.add(0);
    line.add(dayEnd(1));  // said at day 1's end ...
    line.add(0);
    line.add(0);  // not dropping out
    if (version == CLIENT_VERSION) {
      line.add(0);  // no verdict
      line.add(0);  // no label
      line.add(0);  // no battery: no capacity, kind or voltage
      line.add(0);
      line.add(0);
      line.add(0);  // no rise of the rated power
      line.add(0);  // no half hours that hold shade, and no shoulder of theirs
      line.add(0);
      for (uint8_t k = 0; k + 1U < ALERT_KINDS; ++k) line.add(0);  // no verdict began
    }
    line.add(dayEnd(3));  // ... and a day that ended two days after it
    line.add(1440);
    line.add(829);
    line.add(192);
    line.add(300);
    if (version == CLIENT_VERSION) {
      line.add(0);  // no profile: no best half hour, no energy, and an empty text
      line.add(0);
      line.add("");
      line.add(0);  // no use
    }
    ClientPanel odd;
    CHECK(readClient(doc.as<JsonArrayConst>(), &odd));
    CHECK(odd.saidAt == dayEnd(1) && odd.strip.size() == 1 && odd.darkHours == 0);
    CHECK(addDay(odd, 2, 829, 1440, 31) == 0);
    CHECK(odd.strip.size() == 2);
    CHECK(odd.darkHours == 0 && odd.saidAt == dayEnd(1));
    // A new day's word is taken as ever.
    CHECK(addDay(odd, 4, 829, 1440, 31) == 0);
    CHECK(odd.darkHours == 31 && odd.saidAt == dayEnd(4));
  }
}

// The alert that a panel begins to drop out is owed until it is told: the server may not be able
// to send it at that moment.
static void testOwedAlert() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 7; ++day) {
    addDay(panel, day, 829);
    CHECK(panel.owed == 0);
  }
  CHECK(addDay(panel, 7, 266) == 0);
  CHECK(panel.owed == 0);                       // one short day owes nothing
  CHECK(addDay(panel, 8, 266) == CHANGE_DROP_BEGAN);
  CHECK(panel.owed == OWED_DROP);
  // The day that began it is kept while it lasts (the alert's email id is made of it).
  CHECK(panel.dropAt == dayEnd(8));
  // It stays owed over the days that follow, and over the same report a second time, ...
  CHECK(addDay(panel, 9, 266) == 0);
  CHECK(addDay(panel, 9, 266) == 0);
  CHECK(panel.owed == OWED_DROP && panel.dropAt == dayEnd(8));
  // ... and over the file.
  char line[CLIENT_LINE_MAX + 1];
  CHECK(writeClientLine("dev:1", panel, line, sizeof(line)) > 0);
  char head[64];
  snprintf(head, sizeof(head), "{\"c\":\"dev:1\",\"pd\":[2,829,0,%lu,1,%lu,0,0,", (unsigned long)dayEnd(9),
           (unsigned long)dayEnd(8));
  CHECK(strncmp(line, head, strlen(head)) == 0);
  char uid[CLIENT_ID_MAX + 1];
  ClientPanel read;
  memset(&read, 0, sizeof(read));
  CHECK(readClientLine(line, uid, sizeof(uid), &read));
  CHECK(read.owed == OWED_DROP && read.usualSunMin == 829 && read.status() == STATUS_DROPPING);
  CHECK(read.dropAt == dayEnd(8));
  // Telling something else leaves it owed; telling it does not.
  panel.told(0);
  CHECK(panel.owed == OWED_DROP);
  panel.told((uint8_t)~OWED_DROP);
  CHECK(panel.owed == OWED_DROP);
  panel.told(OWED_DROP);
  CHECK(panel.owed == 0);
  CHECK(panel.status() == STATUS_DROPPING);     // what is said of the panel stays
  CHECK(panel.usualSunMin == 829 && panel.dropAt == dayEnd(8));
  // Once told it is not owed again while the dropping out lasts: not by more short days, not by
  // a day a second time, and not by a day that arrives late.
  CHECK(addDay(panel, 11, 266) == 0);
  CHECK(addDay(panel, 11, 266) == 0);
  CHECK(addDay(panel, 10, 266) == 0);
  CHECK(panel.owed == 0);
  CHECK(writeClientLine("dev:1", panel, line, sizeof(line)) > 0);
  CHECK(readClientLine(line, uid, sizeof(uid), &read));
  CHECK(read.owed == 0 && read.usualSunMin == 829 && read.dropAt == dayEnd(8));
  // It ends, and begins again: owed again, with the day that began it now.
  CHECK(addDay(panel, 12, 829) == 0);
  CHECK(addDay(panel, 13, 829) == CHANGE_DROP_ENDED);
  CHECK(panel.owed == 0 && panel.dropAt == 0);
  for (int day = 14; day < 30; ++day) addDay(panel, day, 829);
  CHECK(panel.owed == 0);
  CHECK(addDay(panel, 30, 200) == 0);
  CHECK(addDay(panel, 31, 200) == CHANGE_DROP_BEGAN);
  CHECK(panel.owed == OWED_DROP && panel.dropAt == dayEnd(31));

  // A dropping out that ends before its alert could be told owes nothing any more: there is
  // nothing left to say.
  CHECK(addDay(panel, 32, 829) == 0);
  CHECK(panel.owed == OWED_DROP);               // one good day does not end it
  CHECK(addDay(panel, 33, 829) == CHANGE_DROP_ENDED);
  CHECK(panel.owed == 0 && panel.dropAt == 0);
  CHECK(panel.status() == STATUS_OK);

  // A day that is not kept changes nothing that is owed.
  ClientPanel old;
  memset(&old, 0, sizeof(old));
  for (int day = 20; day < 27; ++day) addDay(old, day, 829);
  addDay(old, 27, 266);
  CHECK(addDay(old, 28, 266) == CHANGE_DROP_BEGAN);
  for (int day = 29; day < 34; ++day) addDay(old, day, 266);
  CHECK(old.strip.size() == STRIP_DAYS && old.owed == OWED_DROP && old.dropAt == dayEnd(28));
  uint16_t changes = 0xFFFF;
  CHECK(!old.addDay(markOf(dayEnd(1), 1440, 829), 0, &changes));
  CHECK(changes == 0 && old.owed == OWED_DROP && old.dropAt == dayEnd(28));
}

// ---------------------------------------------------------------------------------------------
// The server: what the client says of its alarm
// ---------------------------------------------------------------------------------------------

static void testSay() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  // The alarm note, at 20:00.
  CHECK(panel.say(dayEnd(0) + 18 * kHourSec, 26));
  CHECK(panel.status() == STATUS_NO_SUN);
  CHECK(panel.darkHours == 26);
  // The daily report after it says so too.
  CHECK(addDay(panel, 1, 0, 1440, 32) == 0);
  CHECK(panel.darkHours == 32);
  CHECK(panel.status() == STATUS_NO_SUN);
  // "panel_ok" in the morning.
  CHECK(panel.say(dayEnd(1) + 7 * kHourSec, 0));
  CHECK(panel.darkHours == 0);
  // The newest day still had no sun.
  CHECK(panel.status() == STATUS_DARK_DAY);
  // A report from before that, arriving after it, does not turn the alarm back on.
  CHECK(!panel.say(dayEnd(1) + 6 * kHourSec, 31));
  CHECK(panel.darkHours == 0);
  // Of two alarm notes of the same minute, the one that arrives later holds.
  CHECK(panel.say(dayEnd(1) + 7 * kHourSec, 33));
  CHECK(panel.darkHours == 33);
  CHECK(panel.say(dayEnd(1) + 7 * kHourSec, 0));
  CHECK(panel.darkHours == 0);
  uint16_t changes = 0;
  CHECK(panel.addDay(markOf(dayEnd(1) - 60, 1440, 0), 31, &changes));
  CHECK(panel.darkHours == 0);
  // The next daily report, without "dark": a day with sun.
  CHECK(addDay(panel, 2, 500) == 0);
  CHECK(panel.status() == STATUS_OK);
  // A daily report that does not say "dark" turns the alarm off, if the note for it was lost.
  CHECK(panel.say(dayEnd(2) + 3600, 26));
  CHECK(panel.status() == STATUS_NO_SUN);
  CHECK(addDay(panel, 3, 500) == 0);
  CHECK(panel.status() == STATUS_OK);
  // The alarm outranks the rest.
  ClientPanel both;
  memset(&both, 0, sizeof(both));
  for (int day = 0; day < 7; ++day) addDay(both, day, 829);
  addDay(both, 7, 266);
  CHECK(addDay(both, 8, 266) == CHANGE_DROP_BEGAN);
  CHECK(both.say(dayEnd(8) + 60, 26));
  CHECK(both.status() == STATUS_NO_SUN);
  CHECK(both.say(dayEnd(8) + 120, 0));
  CHECK(both.status() == STATUS_DROPPING);
  CHECK(strcmp(statusName(STATUS_NONE), "none") == 0 && strcmp(statusName(STATUS_OK), "ok") == 0 &&
        strcmp(statusName(STATUS_DROPPING), "drop") == 0 && strcmp(statusName(STATUS_DARK_DAY), "darkDay") == 0 &&
        strcmp(statusName(STATUS_NO_SUN), "noSun") == 0);
}

// ---------------------------------------------------------------------------------------------
// A client's panel as its line of the server's file has it
// ---------------------------------------------------------------------------------------------

static bool samePanel(const ClientPanel &a, const ClientPanel &b) {
  if (a.saidAt != b.saidAt || a.darkHours != b.darkHours || a.usualSunMin != b.usualSunMin || a.dropAt != b.dropAt ||
      a.owed != b.owed || a.verdicts != b.verdicts || memcmp(a.verdictAt, b.verdictAt, sizeof(a.verdictAt)) != 0 ||
      a.labelW != b.labelW || a.batteryAh != b.batteryAh || a.batteryType != b.batteryType ||
      a.nominalV != b.nominalV || a.raisedAt != b.raisedAt || a.shadeKept() != b.shadeKept() ||
      memcmp(a.shadeShoulders, b.shadeShoulders, sizeof(a.shadeShoulders)) != 0 || a.strip.size() != b.strip.size()) {
    return false;
  }
  for (uint8_t i = 0; i < a.strip.size(); ++i) {
    const DayMark &x = a.strip.at(i);
    const DayMark &y = b.strip.at(i);
    if (x.end != y.end || x.seenMin != y.seenMin || x.sunMin != y.sunMin || x.maxVTenths != y.maxVTenths ||
        x.bestWTenths != y.bestWTenths || x.peakWTenths != y.peakWTenths || x.wattHours != y.wattHours ||
        x.useWh != y.useWh || memcmp(x.prof, y.prof, sizeof(x.prof)) != 0) {
      return false;
    }
  }
  return true;
}

static void testClientRoundTrip() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  CHECK(empty(panel));
  for (int day = 0; day < 7; ++day) addDay(panel, day, (uint16_t)(820 + day));
  addDay(panel, 7, 266);
  addDay(panel, 8, 250);
  panel.say(dayEnd(8) + 500, 27);
  CHECK(!empty(panel));

  JsonDocument doc;
  writeClient(panel, doc["pd"].to<JsonArray>());
  char text[CLIENT_JSON_MAX + 16];
  const size_t length = serializeJson(doc, text, sizeof(text));
  CHECK(length > 0 && length < sizeof(text));
  JsonDocument parsed;
  CHECK(deserializeJson(parsed, text) == DeserializationError::Ok);
  ClientPanel read;
  memset(&read, 0x77, sizeof(read));
  CHECK(readClient(parsed["pd"].as<JsonArrayConst>(), &read));
  CHECK(samePanel(read, panel));
  CHECK(read.status() == STATUS_NO_SUN);
  CHECK(read.usualSunMin == panel.usualSunMin && read.usualSunMin > 0);

  // An empty panel: twenty numbers, and it reads back empty.
  ClientPanel none;
  memset(&none, 0, sizeof(none));
  JsonDocument noneDoc;
  writeClient(none, noneDoc.to<JsonArray>());
  serializeJson(noneDoc, text, sizeof(text));
  CHECK_TEXT(text, "[2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]");
  CHECK(readClient(noneDoc.as<JsonArrayConst>(), &read));
  CHECK(empty(read));
  CHECK(read.status() == STATUS_NONE);
}

static bool readClientText(const char *json, ClientPanel *panel) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) {
    return false;
  }
  return readClient(doc.as<JsonArrayConst>(), panel);
}

static void testClientRejects() {
  ClientPanel panel;
  CHECK(readClientText("[1,829,0,1796371260,0,1796371200,1796284800,1440,829,192,549,1796371200,1440,266,203,121]",
                       &panel));
  CHECK(panel.strip.size() == 2);
  CHECK(panel.usualSunMin == 829 && panel.dropAt == 1796371200UL);
  CHECK(panel.owed == 0);
  // The same with its alert still owed.
  CHECK(readClientText("[1,829,0,1796371260,1,1796371200,1796284800,1440,829,192,549,1796371200,1440,266,203,121]",
                       &panel));
  CHECK(panel.strip.size() == 2 && panel.usualSunMin == 829 && panel.owed == OWED_DROP);
  CHECK(panel.dropAt == 1796371200UL);
  // The day that began the dropping out may be one that the strip no longer holds.
  CHECK(readClientText("[1,829,0,1796371260,0,4294967295,1796284800,1440,829,192,549]", &panel));
  CHECK(panel.dropAt == 4294967295UL);
  const char *const kBad[] = {
      "[]",
      "[1,0,0,0,0]",
      "[2,0,0,0,0,0]",
      "[0,0,0,0,0,0]",
      "[\"1\",0,0,0,0,0]",
      "[1,-1,0,0,0,0]",
      "[1,0,70000,0,0,0]",
      "[1,0,0,-5,0,0]",
      // What is owed: a number, of the alerts this version knows, and the one for dropping out
      // only for a panel that drops out.
      "[1,0,0,0,-1,0]",
      "[1,0,0,0,\"1\",0]",
      "[1,0,0,0,1.5,0]",
      "[1,0,0,0,256,0]",
      "[1,829,0,0,2,1796284800,1796284800,1440,829,192,549]",
      "[1,829,0,0,3,1796284800,1796284800,1440,829,192,549]",
      "[1,0,0,0,1,0]",
      "[1,0,0,0,1,0,1796284800,1440,829,192,549]",
      // The day that began the dropping out: a time, for a panel that drops out, and for no other.
      "[1,0,0,0,0,1796284800,1796284800,1440,829,192,549]",
      "[1,829,0,0,0,0,1796284800,1440,829,192,549]",
      "[1,829,0,0,1,0,1796284800,1440,829,192,549]",
      "[1,829,0,0,0,-1,1796284800,1440,829,192,549]",
      "[1,829,0,0,0,\"1796284800\",1796284800,1440,829,192,549]",
      "[1,829,0,0,0,1796284800.5,1796284800,1440,829,192,549]",
      "[1,829,0,0,0,4294967296,1796284800,1440,829,192,549]",
      "[1,0,0,0,0,0,1796284800,1440,829,192]",
      "[1,0,0,0,0,0,1796284800,1440,829,192,549,1796371200]",
      "[1,0,0,0,0,0,1796284800,1440,1441,192,549]",
      "[1,0,0,0,0,0,1796284800,1440,829,2001,549]",
      "[1,0,0,0,0,0,1796284800,1440,829,192,70000]",
      "[1,0,0,0,0,0,1796284800,1440,829,192.5,549]",
      "[1,0,0,0,0,0,0,1440,829,192,549]",
      "[1,0,0,0,0,0,1796371200,1440,829,192,549,1796284800,1440,829,192,549]",
      "[1,0,0,0,0,0,1796284800,1440,829,192,549,1796284800,1440,829,192,549]",
      // The layouts before: before what is owed was kept, a day's five numbers after four; before
      // the day that began the dropping out was kept, after five. Not six: neither is read.
      "[1,829,0,1796371260,1796284800,1440,829,192,549,1796371200,1440,266,203,121]",
      "[1,829,0,1796371260,0,1796284800,1440,829,192,549,1796371200,1440,266,203,121]",
      "[1,0,0,1796371260,0,1796284800,1440,829,192,549]",
      "{\"ver\":1}",
      "7",
  };
  for (size_t i = 0; i < sizeof(kBad) / sizeof(kBad[0]); ++i) {
    memset(&panel, 0x77, sizeof(panel));
    const bool taken = readClientText(kBad[i], &panel);
    CHECK(!taken);
    if (taken) {
      printf("  taken: %s\n", kBad[i]);
    }
    CHECK(empty(panel) && panel.usualSunMin == 0 && panel.dropAt == 0 && panel.owed == 0);
  }
  // Fifteen days are one too many.
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  arr.add(1);
  arr.add(0);
  arr.add(0);
  arr.add(0);
  arr.add(0);
  arr.add(0);
  for (int day = 0; day < 15; ++day) {
    arr.add(dayEnd(day));
    arr.add(1440);
    arr.add(600);
    arr.add(190);
    arr.add(500);
  }
  CHECK(!readClient(doc.as<JsonArrayConst>(), &panel));
  CHECK(empty(panel));
}

// ---------------------------------------------------------------------------------------------
// The server's file of panel days, a line for each client
// ---------------------------------------------------------------------------------------------

// A full strip of the longest numbers.
static ClientPanel widestPanel() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  panel.usualSunMin = 1440;
  panel.darkHours = 65535;
  panel.saidAt = 4294967295UL;
  panel.dropAt = 4294967295UL;
  // As much as can be said and owed at once, in the most digits: weak and too small are never
  // both said, nor too big and on the big side, and the margin is never said with too small or
  // weak. A verdict with an alert keeps the day that began it while it is said.
  panel.owed = OWED_DROP | OWED_SHADE | OWED_BIG | OWED_MARGIN | OWED_BACKUP;
  panel.verdicts = VERDICT_SHADE | VERDICT_BIG | VERDICT_MARGIN | VERDICT_BACKUP;
  for (uint8_t kind = 1; kind < ALERT_KINDS; ++kind) {
    if ((panel.verdicts & VERDICT_OF_ALERT[kind]) != 0) panel.verdictAt[kind - 1] = 4294967295UL;
  }
  panel.labelW = 65535;
  panel.batteryAh = BATTERY_AH_MAX;
  panel.batteryType = BATTERY_TYPE_AGM;
  panel.nominalV = 24;
  panel.raisedAt = 4000000013UL;  // the newest day's end: a later one is not read back
  keepWidestShade(panel);          // shade said, and held
  for (uint8_t i = 0; i < STRIP_DAYS; ++i) {
    DayMark m = markOf(4000000000UL + i, 65535, 65535, 2000, 65535);
    CHECK(setProfile(&m, kHillProfile, 65535, 65535));
    m.useWh = 65535;
    panel.strip.add(m);
  }
  return panel;
}

// A panel that drops out, with its client's alarm on.
static ClientPanel droppingPanel() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 7; ++day) addDay(panel, day, (uint16_t)(820 + day));
  addDay(panel, 7, 266);
  addDay(panel, 8, 250);
  panel.say(dayEnd(8) + 500, 27);
  return panel;
}

// 47 characters, the longest id the server keeps.
static const char *const kLongestId = "dev:8600000000000010000000000000000000000000000";

static void testClientLine() {
  const ClientPanel panel = droppingPanel();
  char line[CLIENT_LINE_MAX + 1];
  memset(line, 0x7F, sizeof(line));
  size_t length = writeClientLine("dev:860000000000001", panel, line, sizeof(line));
  CHECK(length > 0 && length < sizeof(line));
  CHECK(strlen(line) == length);
  CHECK(line[length - 1] == '\n');
  CHECK(strchr(line, '\n') == line + length - 1);  // one line
  CHECK(strncmp(line, "{\"c\":\"dev:860000000000001\",\"pd\":[2,", 35) == 0);
  CHECK(line[length - 2] == '}');

  char uid[CLIENT_ID_MAX + 1];
  strcpy(uid, "before");
  ClientPanel read;
  memset(&read, 0x77, sizeof(read));
  CHECK(readClientLine(line, uid, sizeof(uid), &read));
  CHECK_TEXT(uid, "dev:860000000000001");
  CHECK(samePanel(read, panel));
  CHECK(read.status() == STATUS_NO_SUN);
  // The newline is not needed to read it.
  line[length - 1] = '\0';
  memset(&read, 0x77, sizeof(read));
  CHECK(readClientLine(line, uid, sizeof(uid), &read));
  CHECK(samePanel(read, panel));

  // A client that has only said something of its alarm, with no day yet.
  ClientPanel said;
  memset(&said, 0, sizeof(said));
  said.say(1796371260UL, 27);
  length = writeClientLine("dev:1", said, line, sizeof(line));
  CHECK_TEXT(line, "{\"c\":\"dev:1\",\"pd\":[2,0,27,1796371260,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]}\n");
  CHECK(length == 71);
  CHECK(readClientLine(line, uid, sizeof(uid), &read));
  CHECK_TEXT(uid, "dev:1");
  CHECK(samePanel(read, said));

  // The longest line: the longest id, and a full strip of the longest numbers.
  CHECK(strlen(kLongestId) == CLIENT_ID_MAX);
  const ClientPanel widest = widestPanel();
  length = writeClientLine(kLongestId, widest, line, sizeof(line));
  CHECK(length == 1655);
  CHECK(length <= CLIENT_LINE_MAX);
  // The header's rule: the widest + 1, rounded up to 16.
  CHECK(CLIENT_LINE_MAX == (length + 1 + 15) / 16 * 16);
  CHECK(readClientLine(line, uid, sizeof(uid), &read));
  CHECK_TEXT(uid, kLongestId);
  CHECK(samePanel(read, widest));
  // It fits a buffer with room for its terminating zero, and no smaller one.
  char tight[CLIENT_LINE_MAX + 1];
  memset(tight, 0x7F, sizeof(tight));
  CHECK(writeClientLine(kLongestId, widest, tight, length + 1) == length);
  CHECK(tight[length] == '\0' && tight[length + 1] == 0x7F);
  memset(tight, 0x7F, sizeof(tight));
  CHECK(writeClientLine(kLongestId, widest, tight, length) == 0);
  CHECK(tight[length] == 0x7F);

  // Nothing to write.
  ClientPanel none;
  memset(&none, 0, sizeof(none));
  CHECK(writeClientLine(nullptr, panel, line, sizeof(line)) == 0);
  CHECK(writeClientLine("", panel, line, sizeof(line)) == 0);
  CHECK(writeClientLine("dev:86000000000000100000000000000000000000000000", panel, line, sizeof(line)) == 0);  // 48
  CHECK(writeClientLine("dev:1", none, line, sizeof(line)) == 0);
  CHECK(writeClientLine("dev:1", panel, line, 1) == 0);
  CHECK(writeClientLine("dev:1", panel, line, 0) == 0);

  // Lines that are not one leave the id and the panel as they were.
  const char *const kBad[] = {
      "",
      "\n",
      "{}",
      "[]",
      "7",
      "{\"c\":\"dev:1\"}",
      "{\"pd\":[1,0,27,1796371260,0,0]}",
      "{\"c\":\"\",\"pd\":[1,0,27,1796371260,0,0]}",
      "{\"c\":7,\"pd\":[1,0,27,1796371260,0,0]}",
      "{\"c\":\"dev:1\",\"pd\":[1,0,0,0,0,0]}",
      "{\"c\":\"dev:1\",\"pd\":[2,0,27,1796371260,0,0]}",
      "{\"c\":\"dev:1\",\"pd\":{}}",
      "{\"c\":\"dev:1\",\"pd\":7}",
      "{\"c\":\"dev:1\",\"pd\":[1,0,27,1796371260,0,0]",
      "{\"c\":\"dev:1\",\"pd\":[1,0,27,1796371260,0,0,1796284800,1440,829,192]}",
      "{\"c\":\"dev:86000000000000100000000000000000000000000000\",\"pd\":[1,0,27,1796371260,0,0]}",
      "not a line of this file",
  };
  for (size_t i = 0; i < sizeof(kBad) / sizeof(kBad[0]); ++i) {
    strcpy(uid, "before");
    read = said;
    const bool taken = readClientLine(kBad[i], uid, sizeof(uid), &read);
    CHECK(!taken);
    if (taken) {
      printf("  taken: %s\n", kBad[i]);
    }
    CHECK_TEXT(uid, "before");
    CHECK(samePanel(read, said));
  }
  CHECK(!readClientLine(nullptr, uid, sizeof(uid), &read));
  // An id that the caller's buffer cannot hold is not cut short.
  char small[6];
  strcpy(small, "small");
  CHECK(!readClientLine("{\"c\":\"dev:12\",\"pd\":[1,0,27,1796371260,0,0]}", small, sizeof(small), &read));
  CHECK_TEXT(small, "small");
  CHECK(readClientLine("{\"c\":\"dev:1\",\"pd\":[1,0,27,1796371260,0,0]}", small, sizeof(small), &read));
  CHECK_TEXT(small, "dev:1");
  // An id longer than any the server keeps is refused, also when the caller's buffer holds it.
  char wide[64];
  strcpy(wide, "wide");
  CHECK(!readClientLine("{\"c\":\"dev:86000000000000100000000000000000000000000000\",\"pd\":[1,0,27,1796371260,0,0]}",
                        wide, sizeof(wide), &read));
  CHECK_TEXT(wide, "wide");
  CHECK(readClientLine("{\"c\":\"dev:8600000000000010000000000000000000000000000\",\"pd\":[1,0,27,1796371260,0,0]}",
                       wide, sizeof(wide), &read));
  CHECK_TEXT(wide, kLongestId);
  // An alarm said at no time (which the server does not keep) is still something: it is read.
  CHECK(readClientLine("{\"c\":\"dev:1\",\"pd\":[1,0,26,0,0,0]}", wide, sizeof(wide), &read));
  CHECK(read.darkHours == 26 && read.saidAt == 0 && read.status() == STATUS_NO_SUN);
}

// What counts as a panel with nothing in it: no day, no alarm, and nothing said.
static void testEmpty() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  CHECK(empty(panel));
  panel.darkHours = 26;
  CHECK(!empty(panel));
  memset(&panel, 0, sizeof(panel));
  panel.saidAt = 1796371260UL;
  CHECK(!empty(panel));
  // A day with nothing said, as only a file written by hand has it.
  memset(&panel, 0, sizeof(panel));
  panel.strip.add(markOf(dayEnd(0), 1440, 600, 192, 549));
  CHECK(!empty(panel));
  char line[CLIENT_LINE_MAX + 1];
  CHECK(writeClientLine("dev:1", panel, line, sizeof(line)) > 0);
  CHECK_TEXT(line, "{\"c\":\"dev:1\",\"pd\":[2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1796371200,1440,600,192,549,0,0,"
                   "\"\",0]}\n");
  // The usual sun alone, which is only kept while a panel with days drops out, is nothing, and
  // so is the day that began the dropping out.
  memset(&panel, 0, sizeof(panel));
  panel.usualSunMin = 829;
  CHECK(empty(panel));
  panel.dropAt = dayEnd(8);
  CHECK(empty(panel));
  panel.usualSunMin = 0;
  CHECK(empty(panel));
}

struct TakenLines {
  int count;
  char uid[8][CLIENT_ID_MAX + 1];
  ClientPanel panel[8];
};

static unsigned readLines(const char *text, size_t bufSize, TakenLines *taken) {
  taken->count = 0;
  FILE *fp = tmpfile();
  CHECK(fp != nullptr);
  if (fp == nullptr) {
    return 9999;
  }
  fputs(text, fp);
  rewind(fp);
  char buf[CLIENT_LINE_MAX + 1];
  CHECK(bufSize <= sizeof(buf));
  const unsigned refused = readClientLines(fp, buf, bufSize, [taken](const char *uid, const ClientPanel &panel) {
    if (taken->count < 8) {
      strcpy(taken->uid[taken->count], uid);
      taken->panel[taken->count] = panel;
    }
    ++taken->count;
  });
  fclose(fp);
  return refused;
}

static void testClientLines() {
  const ClientPanel dropping = droppingPanel();
  const ClientPanel widest = widestPanel();
  ClientPanel said;
  memset(&said, 0, sizeof(said));
  said.say(1796371260UL, 27);

  // The file as the server writes it: a line for each client.
  char text[4 * CLIENT_LINE_MAX + 4096];
  size_t length = 0;
  length += writeClientLine("dev:860000000000001", dropping, text + length, sizeof(text) - length);
  length += writeClientLine(kLongestId, widest, text + length, sizeof(text) - length);
  length += writeClientLine("dev:3", said, text + length, sizeof(text) - length);
  TakenLines taken;
  CHECK(readLines(text, CLIENT_LINE_MAX + 1, &taken) == 0);
  CHECK(taken.count == 3);
  CHECK_TEXT(taken.uid[0], "dev:860000000000001");
  CHECK(samePanel(taken.panel[0], dropping));
  CHECK_TEXT(taken.uid[1], kLongestId);
  CHECK(samePanel(taken.panel[1], widest));
  CHECK_TEXT(taken.uid[2], "dev:3");
  CHECK(samePanel(taken.panel[2], said));

  // An empty file, and one of empty lines: nothing, and nothing refused.
  CHECK(readLines("", CLIENT_LINE_MAX + 1, &taken) == 0);
  CHECK(taken.count == 0);
  CHECK(readLines("\n\n\n", CLIENT_LINE_MAX + 1, &taken) == 0);
  CHECK(taken.count == 0);

  // Lines that are not one are counted and passed over, and the lines around them are read: an
  // empty line (not counted), a line of something else, a line far too long for the buffer, and
  // a last line without its newline.
  length = 0;
  length += writeClientLine("dev:1", said, text + length, sizeof(text) - length);
  length += (size_t)snprintf(text + length, sizeof(text) - length, "\nnot a line of this file\n");
  length += writeClientLine("dev:2", dropping, text + length, sizeof(text) - length);
  memset(text + length, 'x', 3000);
  length += 3000;
  text[length++] = '\n';
  length += (size_t)snprintf(text + length, sizeof(text) - length, "{\"c\":\"dev:3\",\"pd\":[1,0,27,1796371260,0,0]}");
  CHECK(readLines(text, CLIENT_LINE_MAX + 1, &taken) == 2);
  CHECK(taken.count == 3);
  CHECK_TEXT(taken.uid[0], "dev:1");
  CHECK_TEXT(taken.uid[1], "dev:2");
  CHECK(samePanel(taken.panel[1], dropping));
  CHECK_TEXT(taken.uid[2], "dev:3");
  CHECK(samePanel(taken.panel[2], said));

  // A line fits a buffer that holds it with its newline and a terminating zero. With a buffer of
  // 64, that is a line of 62 characters: the id below makes it that long, and one more character
  // makes it a line too long, passed over whole, with the line after it still read.
  const char *const kFits = "{\"c\":\"dev:000000000000000000001\",\"pd\":[1,0,27,1796371260,0,0]}\n";
  const char *const kTooLong = "{\"c\":\"dev:0000000000000000000002\",\"pd\":[1,0,27,1796371260,0,0]}\n";
  CHECK(strlen(kFits) == 63 && strlen(kTooLong) == 64);
  snprintf(text, sizeof(text), "%s%s%s", kFits, kTooLong, "{\"c\":\"dev:3\",\"pd\":[1,0,27,1796371260,0,0]}\n");
  CHECK(readLines(text, 64, &taken) == 1);
  CHECK(taken.count == 2);
  CHECK_TEXT(taken.uid[0], "dev:000000000000000000001");
  CHECK_TEXT(taken.uid[1], "dev:3");
  // With a buffer of 65 both fit.
  CHECK(readLines(text, 65, &taken) == 0);
  CHECK(taken.count == 3);
  CHECK_TEXT(taken.uid[1], "dev:0000000000000000000002");
  // A line of twice the buffer and more is one line that is not read, not two or three.
  memset(text, 'x', 200);
  snprintf(text + 200, sizeof(text) - 200, "\n%s", kFits);
  CHECK(readLines(text, 64, &taken) == 1);
  CHECK(taken.count == 1);
  // A last line without its newline is read when the buffer would have held its newline too
  // (62 characters in a buffer of 64). One character more, and it cannot be told from the first
  // piece of a longer line: not read.
  char last[80];
  snprintf(last, sizeof(last), "%s", kFits);
  last[strlen(last) - 1] = '\0';
  CHECK(strlen(last) == 62);
  CHECK(readLines(last, 64, &taken) == 0);
  CHECK(taken.count == 1);
  snprintf(last, sizeof(last), "%s", kTooLong);
  last[strlen(last) - 1] = '\0';
  CHECK(strlen(last) == 63);
  CHECK(readLines(last, 64, &taken) == 1);
  CHECK(taken.count == 0);
  CHECK(readLines(last, 65, &taken) == 0);
  CHECK(taken.count == 1);
  // A last line of one character, without a newline, is a line that is not one.
  snprintf(text, sizeof(text), "%sx", kFits);
  CHECK(readLines(text, CLIENT_LINE_MAX + 1, &taken) == 1);
  CHECK(taken.count == 1);
  snprintf(text, sizeof(text), "%sx\n", kFits);
  CHECK(readLines(text, CLIENT_LINE_MAX + 1, &taken) == 1);
  CHECK(taken.count == 1);
  // A buffer that holds nothing reads nothing, and one of two characters finds every line too
  // long for it.
  CHECK(readLines(kFits, 1, &taken) == 0);
  CHECK(taken.count == 0);
  CHECK(readLines(kFits, 0, &taken) == 0);
  CHECK(taken.count == 0);
  CHECK(readLines(kFits, 2, &taken) == 1);
  CHECK(taken.count == 0);
  snprintf(text, sizeof(text), "%s\n%s", kFits, kFits);
  CHECK(readLines(text, 2, &taken) == 2);
  CHECK(taken.count == 0);
}

// ---------------------------------------------------------------------------------------------
// Reading without memory, and a file that does not read to its end
// ---------------------------------------------------------------------------------------------

// A flash copy that could not be read for lack of memory is not one that is damaged: whoever
// takes it for that starts from nothing, and writes that over what may be a good copy.
static void testReadStateText() {
  Rig rig;
  rig.start(kNight);
  rig.run(kDead, 27 * 60);
  rig.run(kSun, 3);
  const State before = rig.watch.state();
  CHECK(before.alert && before.owed.event == EVENT_DARK);  // the alarm is on, and still to send
  JsonDocument doc;
  writeState(rig.watch, doc.to<JsonObject>());
  char text[STATE_JSON_MAX + 1];
  CHECK(serializeJson(doc, text, sizeof(text)) > 0);

  // With memory, the text reads as readState() reads its document.
  Watch read;
  bool noMemory = true;
  CHECK(readStateText(text, &read, &noMemory));
  CHECK(!noMemory);
  CHECK(sameState(read.state(), before));

  // Out of memory at any of its allocations: not read, said to be for lack of memory, and the
  // watch left as it was. With one allocation more each time, until there are enough.
  Rig other;
  other.start(kNight);
  other.run(kSun, 5);
  const State was = other.watch.state();
  long enough = -1;
  for (long works = 0; works < 100 && enough < 0; ++works) {
    Watch watch = other.watch;
    noMemory = false;
    heapLeft(works);
    const bool taken = readStateText(text, &watch, &noMemory);
    heapLeft(-1);
    if (taken) {
      CHECK(!noMemory);
      CHECK(sameState(watch.state(), before));
      enough = works;
    } else {
      CHECK(noMemory);
      CHECK(sameState(watch.state(), was));
    }
  }
  CHECK(enough > 0);

  // Text that is not a flash copy is refused, and not for lack of memory.
  static const char *const kNot[] = {"", "{", "[]", "{}", "null", "not a flash copy"};
  for (const char *bad : kNot) {
    Watch watch = other.watch;
    noMemory = true;
    CHECK(!readStateText(bad, &watch, &noMemory));
    CHECK(!noMemory);
    CHECK(sameState(watch.state(), was));
  }
  // So is a copy that is cut short, by half or by its last character alone, and no text at all.
  char cut[STATE_JSON_MAX + 1];
  snprintf(cut, sizeof(cut), "%s", text);
  cut[strlen(cut) / 2] = '\0';
  Watch watch = other.watch;
  noMemory = true;
  CHECK(!readStateText(cut, &watch, &noMemory));
  CHECK(!noMemory);
  snprintf(cut, sizeof(cut), "%s", text);
  CHECK(cut[strlen(cut) - 1] == '}');
  cut[strlen(cut) - 1] = '\0';
  noMemory = true;
  CHECK(!readStateText(cut, &watch, &noMemory));
  CHECK(!noMemory);
  CHECK(sameState(watch.state(), was));
  noMemory = true;
  CHECK(!readStateText(nullptr, &watch, &noMemory));
  CHECK(!noMemory);
  CHECK(sameState(watch.state(), was));
}

// The same for a line of the server's file.
static void testReadClientLineWithoutMemory() {
  const ClientPanel panel = droppingPanel();
  char line[CLIENT_LINE_MAX + 1];
  CHECK(writeClientLine("dev:860000000000001", panel, line, sizeof(line)) > 0);
  ClientPanel marker;
  memset(&marker, 0x5A, sizeof(marker));
  ClientPanel out;
  long enough = -1;
  for (long works = 0; works < 100 && enough < 0; ++works) {
    char uid[CLIENT_ID_MAX + 1] = "as it was";
    memcpy(&out, &marker, sizeof(out));
    bool noMemory = false;
    heapLeft(works);
    const bool taken = readClientLine(line, uid, sizeof(uid), &out, &noMemory);
    heapLeft(-1);
    if (taken) {
      CHECK(!noMemory);
      CHECK_TEXT(uid, "dev:860000000000001");
      CHECK(samePanel(out, panel));
      enough = works;
    } else {
      CHECK(noMemory);
      CHECK_TEXT(uid, "as it was");
      CHECK(memcmp(&out, &marker, sizeof(out)) == 0);
    }
  }
  CHECK(enough > 0);
  // Whoever does not ask why gets the same answers.
  char uid[CLIENT_ID_MAX + 1] = "";
  heapLeft(0);
  CHECK(!readClientLine(line, uid, sizeof(uid), &out));
  heapLeft(-1);
  CHECK(readClientLine(line, uid, sizeof(uid), &out));
  CHECK(samePanel(out, panel));
  // A line that is not one is refused, and not for lack of memory.
  static const char *const kNot[] = {"",   "not a line of this file", "{", "[]", "{\"c\":\"dev:1\"}",
                                     "{\"pd\":[1,0,0,0,0,0]}"};
  for (const char *bad : kNot) {
    bool noMemory = true;
    CHECK(!readClientLine(bad, uid, sizeof(uid), &out, &noMemory));
    CHECK(!noMemory);
  }
  bool noMemory = true;
  CHECK(!readClientLine(nullptr, uid, sizeof(uid), &out, &noMemory));
  CHECK(!noMemory);
}

// Makes every further read from `fp` fail, as a file system's read error does: what is behind
// the stream becomes something that is not open for reading.
static void breakReads(FILE *fp) {
  const int unreadable = open("/dev/null", O_WRONLY);
  CHECK(unreadable >= 0);
  if (unreadable >= 0) {
    CHECK(dup2(unreadable, fileno(fp)) >= 0);
    close(unreadable);
  }
}

struct LinesRead {
  unsigned refused;
  bool whole;
};

// The text as a file, read with a buffer of `bufSize`. `during(fp, n)` is called before the
// first read (n is 0) and after each line that is taken (n is their number so far). The stream
// has no buffer of its own, so that a read which `during` breaks is the very next one.
// `wholeBefore` is what the answer holds before the read, which must not show in it.
template <typename During>
static LinesRead readWhole(const char *text, size_t bufSize, TakenLines *taken, During during,
                           bool wholeBefore = false) {
  LinesRead result = {9999, wholeBefore};
  taken->count = 0;
  FILE *fp = tmpfile();
  CHECK(fp != nullptr);
  if (fp == nullptr) {
    return result;
  }
  setvbuf(fp, nullptr, _IONBF, 0);
  fputs(text, fp);
  rewind(fp);
  during(fp, 0);
  char buf[CLIENT_LINE_MAX + 1];
  CHECK(bufSize <= sizeof(buf));
  result.refused = readClientLines(
      fp, buf, bufSize,
      [taken, fp, &during](const char *uid, const ClientPanel &panel) {
        if (taken->count < 8) {
          strcpy(taken->uid[taken->count], uid);
          taken->panel[taken->count] = panel;
        }
        ++taken->count;
        during(fp, taken->count);
      },
      &result.whole);
  fclose(fp);
  return result;
}

// readClientLines() says whether it read the file whole. Whoever would write the file again from
// what was taken must know: the lines that were not read are otherwise lost.
static void testClientLinesWhole() {
  const ClientPanel dropping = droppingPanel();
  ClientPanel said;
  memset(&said, 0, sizeof(said));
  said.say(1796371260UL, 27);
  char text[4 * CLIENT_LINE_MAX + 64];
  size_t length = 0;
  length += writeClientLine("dev:1", dropping, text + length, sizeof(text) - length);
  length += writeClientLine("dev:2", said, text + length, sizeof(text) - length);
  length += writeClientLine("dev:3", dropping, text + length, sizeof(text) - length);
  TakenLines taken;
  const auto nothing = [](FILE *, int) {};

  // Read to its end, a file is whole, whatever its lines are: good ones, none, lines that are
  // not one, and lines too long for the buffer.
  LinesRead read = readWhole(text, CLIENT_LINE_MAX + 1, &taken, nothing);
  CHECK(read.whole && read.refused == 0 && taken.count == 3);
  read = readWhole("", CLIENT_LINE_MAX + 1, &taken, nothing);
  CHECK(read.whole && read.refused == 0 && taken.count == 0);
  read = readWhole("not a line of this file\n\n{\"c\":\"dev:1\"}\n", CLIENT_LINE_MAX + 1, &taken, nothing);
  CHECK(read.whole && read.refused == 2 && taken.count == 0);
  read = readWhole(text, 2, &taken, nothing);
  CHECK(read.whole && read.refused == 3 && taken.count == 0);
  // A buffer that holds nothing reads nothing, which is not a file read whole.
  read = readWhole(text, 1, &taken, nothing, true);
  CHECK(!read.whole && read.refused == 0 && taken.count == 0);
  read = readWhole(text, 0, &taken, nothing, true);
  CHECK(!read.whole && read.refused == 0 && taken.count == 0);

  // The allocations that reading the first line takes.
  char first[CLIENT_LINE_MAX + 1];
  CHECK(writeClientLine("dev:1", dropping, first, sizeof(first)) > 0);
  char uid[CLIENT_ID_MAX + 1];
  ClientPanel out;
  const unsigned long madeBefore = gHeap.made;
  CHECK(readClientLine(first, uid, sizeof(uid), &out));
  const long firstTakes = (long)(gHeap.made - madeBefore);
  CHECK(firstTakes > 0);

  // No memory for the second line, and memory again for the third. The lines around it are
  // taken, it is not counted as a line that is not one, and the file is not read whole.
  heapLeft(firstTakes, 1);
  read = readWhole(text, CLIENT_LINE_MAX + 1, &taken, nothing, true);
  heapLeft(-1);
  CHECK(!read.whole && read.refused == 0);
  CHECK(taken.count == 2);
  CHECK_TEXT(taken.uid[0], "dev:1");
  CHECK_TEXT(taken.uid[1], "dev:3");
  CHECK(samePanel(taken.panel[1], dropping));
  // No memory from the second line on, and none at all.
  heapLeft(firstTakes);
  read = readWhole(text, CLIENT_LINE_MAX + 1, &taken, nothing);
  heapLeft(-1);
  CHECK(!read.whole && read.refused == 0 && taken.count == 1);
  heapLeft(0);
  read = readWhole(text, CLIENT_LINE_MAX + 1, &taken, nothing, true);
  heapLeft(-1);
  CHECK(!read.whole && read.refused == 0 && taken.count == 0);
  // A line there was no memory for beside one that is not a line: the second is counted, the
  // first is not.
  char mixed[4 * CLIENT_LINE_MAX + 64];
  length = 0;
  length += writeClientLine("dev:1", dropping, mixed + length, sizeof(mixed) - length);
  length += writeClientLine("dev:2", said, mixed + length, sizeof(mixed) - length);
  length += (size_t)snprintf(mixed + length, sizeof(mixed) - length, "not a line of this file\n");
  length += writeClientLine("dev:3", dropping, mixed + length, sizeof(mixed) - length);
  heapLeft(firstTakes, 1);
  read = readWhole(mixed, CLIENT_LINE_MAX + 1, &taken, nothing, true);
  heapLeft(-1);
  CHECK(!read.whole && read.refused == 1 && taken.count == 2);
  read = readWhole(mixed, CLIENT_LINE_MAX + 1, &taken, nothing);
  CHECK(read.whole && read.refused == 1 && taken.count == 3);

  // A read error after the first line: what was read is taken, and the file is not whole.
  read = readWhole(
      text, CLIENT_LINE_MAX + 1, &taken,
      [](FILE *fp, int count) {
        if (count == 1) {
          breakReads(fp);
        }
      },
      true);
  CHECK(!read.whole && read.refused == 0 && taken.count == 1);
  CHECK_TEXT(taken.uid[0], "dev:1");
  // One before anything was read: nothing is taken, and that is not an empty file.
  read = readWhole(
      text, CLIENT_LINE_MAX + 1, &taken,
      [](FILE *fp, int count) {
        if (count == 0) {
          breakReads(fp);
        }
      },
      true);
  CHECK(!read.whole && read.refused == 0 && taken.count == 0);
}

// ---------------------------------------------------------------------------------------------
// The server: when a note was made, and what the site page gets
// ---------------------------------------------------------------------------------------------

static void testNoteTime() {
  const double kNote = 1796371230.0;
  // The client's own time, to the minute, before the note reached Notehub.
  CHECK(noteTime(1796371200.0, kNote, kNote + 70.0) == 1796371200UL);
  // A note that waited in the client's buffer for a week keeps its own time.
  CHECK(noteTime(kNote - 7.0 * 86400.0, kNote, kNote) == 1796371230UL - 7UL * 86400UL);
  // A client clock up to ten minutes ahead of the note is taken, one further ahead is not.
  CHECK(noteTime(kNote + 600.0, kNote, 0.0) == 1796371830UL);
  CHECK(noteTime(kNote + 601.0, kNote, 0.0) == 1796371230UL);
  // No time of the client's own (0, or a clock that was never set): the note's.
  CHECK(noteTime(0.0, kNote, kNote) == 1796371230UL);
  CHECK(noteTime(86400.0, kNote, kNote) == 1796371230UL);
  CHECK(noteTime(-5.0, kNote, kNote) == 1796371230UL);
  // A note without a time: the client's, held against the server's clock.
  CHECK(noteTime(1796371200.0, 0.0, kNote) == 1796371200UL);
  CHECK(noteTime(kNote + 600.0, 0.0, kNote) == 1796371830UL);
  CHECK(noteTime(kNote + 601.0, 0.0, kNote) == 0);
  // The note's time wins over the server's clock as the reference.
  CHECK(noteTime(kNote + 300.0, kNote, kNote - 86400.0) == 1796371530UL);
  // Neither the note nor the server has a time: the client's is all there is.
  CHECK(noteTime(1796371200.0, 0.0, 0.0) == 1796371200UL);
  // Nothing is a time.
  CHECK(noteTime(0.0, 0.0, kNote) == 0);
  CHECK(noteTime(0.0, 0.0, 0.0) == 0);
  CHECK(noteTime(5.0e9, 86400.0, 0.0) == 0);
  // What counts as a time: after September 2020 and before the year 2096.
  CHECK(!isTime(1.6e9));
  CHECK(isTime(1.6e9 + 1.0));
  CHECK(isTime(4.0e9 - 1.0));
  CHECK(!isTime(4.0e9));
  CHECK(!isTime(0.0));
}

// A daily report that reaches the server twice (the review's eighteenth round): the server knows
// a report that brought a day by the hash of its body (reportHash()), among the last
// REPORTS_TAKEN_MAX (ReportsTaken).
static uint32_t fnvOf(const std::string &text) {
  uint32_t h = 2166136261u;
  for (unsigned char c : text) {
    h ^= c;
    h *= 16777619u;
  }
  return h;
}
static void testReportsTaken() {
  // FNV-1a of the JSON that ArduinoJson writes of the body: "{}" for an empty one, a known value.
  JsonDocument empty;
  empty.to<JsonObject>();
  CHECK(reportHash(empty.as<JsonVariantConst>()) == 0x5465b825u);
  // The same body, read from two notes, has the same hash; it is that of its text as written.
  const char *kBody =
      "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":0,\"p\":0,\"v\":12.84,"
      "\"solar\":{\"bv\":12.84,\"panel\":{\"seen\":1440,\"sun\":266,\"vMax\":19.2,\"wMax\":54.9}},"
      "\"sensors\":[{\"k\":0,\"l\":41.5}]}";
  JsonDocument first;
  JsonDocument second;
  CHECK(deserializeJson(first, kBody) == DeserializationError::Ok);
  CHECK(deserializeJson(second, kBody) == DeserializationError::Ok);
  const uint32_t hash = reportHash(first.as<JsonVariantConst>());
  CHECK(reportHash(second.as<JsonVariantConst>()) == hash);
  std::string text;
  serializeJson(first, text);
  CHECK(hash == fnvOf(text));
  // A body that differs in anything has another: a figure of the day, the client, the time, a
  // reading of another part of the report, a value's type.
  const char *kOthers[] = {"sun", "c", "t", "v", "l", "seen"};
  for (const char *what : kOthers) {
    JsonDocument other;
    CHECK(deserializeJson(other, kBody) == DeserializationError::Ok);
    if (strcmp(what, "sun") == 0) other["solar"]["panel"]["sun"] = 267;
    if (strcmp(what, "c") == 0) other["c"] = "dev:860000000000002";
    if (strcmp(what, "t") == 0) other["t"] = 1796371200UL;
    if (strcmp(what, "v") == 0) other["v"] = 12.85;
    if (strcmp(what, "l") == 0) other["sensors"][0]["l"] = 41.6;
    if (strcmp(what, "seen") == 0) other["solar"]["panel"]["seen"] = "1440";
    CHECK(reportHash(other.as<JsonVariantConst>()) != hash);
  }

  // Zeroed, as the server's global is, the list is empty: no hash is in it, 0 neither.
  ReportsTaken taken;
  memset(&taken, 0, sizeof(taken));
  CHECK(!taken.has(0) && !taken.has(hash) && !taken.has(0xFFFFFFFFu));
  taken.add(hash);
  CHECK(taken.has(hash) && !taken.has(0));
  // It keeps the last REPORTS_TAKEN_MAX: one more has the oldest give way, then the next oldest.
  taken.clear();
  CHECK(!taken.has(hash));
  for (uint32_t i = 0; i < REPORTS_TAKEN_MAX; ++i) {
    taken.add(1000u + i);
  }
  for (uint32_t i = 0; i < REPORTS_TAKEN_MAX; ++i) {
    CHECK(taken.has(1000u + i));
  }
  for (uint32_t more = 0; more < 2u * REPORTS_TAKEN_MAX + 3u; ++more) {
    taken.add(5000u + more);
    // Held: the last REPORTS_TAKEN_MAX added, and nothing older.
    uint32_t heldCount = 0;
    for (uint32_t i = 0; i < REPORTS_TAKEN_MAX; ++i) {
      heldCount += taken.has(1000u + i) ? 1u : 0u;
    }
    for (uint32_t j = 0; j <= more; ++j) {
      heldCount += taken.has(5000u + j) ? 1u : 0u;
    }
    CHECK(heldCount == REPORTS_TAKEN_MAX);
    CHECK(taken.has(5000u + more));
    if (more < REPORTS_TAKEN_MAX) {
      CHECK(!taken.has(1000u + more));
      CHECK(more + 1 == REPORTS_TAKEN_MAX || taken.has(1000u + more + 1));
    } else {
      CHECK(!taken.has(5000u + more - REPORTS_TAKEN_MAX));
      CHECK(taken.has(5000u + more - REPORTS_TAKEN_MAX + 1));
    }
  }
  // A hash of 0 is one like any other.
  taken.clear();
  taken.add(0);
  CHECK(taken.has(0) && !taken.has(1));
}

static void testFreshAndLastHeard() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  CHECK(lastHeard(panel) == 0);
  addDay(panel, 0, 600);
  CHECK(lastHeard(panel) == dayEnd(0));
  // 48 hours after the day ended it is still fresh, a second later it is not.
  CHECK(fresh(panel, (double)dayEnd(0)));
  CHECK(fresh(panel, (double)dayEnd(0) + 48.0 * 3600.0));
  CHECK(!fresh(panel, (double)dayEnd(0) + 48.0 * 3600.0 + 1.0));
  // A server without a clock calls nothing old.
  CHECK(fresh(panel, 0.0));
  // A day that ended after the server's time (the client's clock runs ahead) is fresh.
  CHECK(fresh(panel, (double)dayEnd(0) - 300.0));
  // What the client says of its alarm later than the day counts too, while the alarm is on.
  panel.say(dayEnd(0) + 3UL * kHourSec, 27);
  CHECK(lastHeard(panel) == dayEnd(0) + 3UL * kHourSec);
  CHECK(fresh(panel, (double)dayEnd(0) + 51.0 * 3600.0));
  CHECK(!fresh(panel, (double)dayEnd(0) + 51.0 * 3600.0 + 1.0));
  // ... and a day that ends after it does again.
  addDay(panel, 1, 600, 1440, 27);
  CHECK(lastHeard(panel) == dayEnd(1));
  // An alarm note alone.
  ClientPanel said;
  memset(&said, 0, sizeof(said));
  said.say(1796371260UL, 27);
  CHECK(lastHeard(said) == 1796371260UL);
  // A day with nothing said (addDay() always says something with a day; a file written by hand
  // may not): the day's end counts.
  ClientPanel byHand;
  memset(&byHand, 0, sizeof(byHand));
  byHand.strip.add(markOf(dayEnd(0), 1440, 600, 192, 549));
  CHECK(lastHeard(byHand) == dayEnd(0));
  CHECK(fresh(byHand, (double)dayEnd(0) + 48.0 * 3600.0));
  CHECK(!fresh(byHand, (double)dayEnd(0) + 48.0 * 3600.0 + 1.0));
  // ... and something said before the newest day ended does not make the panel older.
  byHand.saidAt = dayEnd(0) - kHourSec;
  CHECK(lastHeard(byHand) == dayEnd(0));

  // What status() says stands for its own time (statusAt()): the client's last word of its
  // alarm while that is on, and otherwise the newest day, whose status it then is. An alarm note
  // after that day does not make the day recent (the review's fourteenth round): the daily
  // reports stopped bringing the panel's day, and three weeks later the alarm came, then the
  // sun's return.
  ClientPanel late;
  memset(&late, 0, sizeof(late));
  addDay(late, 0, 12);
  CHECK(late.status() == STATUS_DARK_DAY && statusAt(late) == dayEnd(0));
  const uint32_t alarmAt = dayEnd(21);
  late.say(alarmAt, 26);
  CHECK(late.status() == STATUS_NO_SUN && statusAt(late) == alarmAt);
  CHECK(fresh(late, (double)alarmAt + 48.0 * 3600.0));
  CHECK(!fresh(late, (double)alarmAt + 48.0 * 3600.0 + 1.0));
  late.say(alarmAt + kHourSec, 0);
  CHECK(lastHeard(late) == alarmAt + kHourSec);
  CHECK(late.status() == STATUS_DARK_DAY && statusAt(late) == dayEnd(0));
  CHECK(!fresh(late, (double)alarmAt + 2.0 * 3600.0));
  CHECK(fresh(late, 0.0));  // a server without a clock calls nothing old
  CHECK(fresh(late, (double)dayEnd(0) + 48.0 * 3600.0));
  CHECK(!fresh(late, (double)dayEnd(0) + 48.0 * 3600.0 + 1.0));
  // A new day is the panel's status again.
  addDay(late, 22, 600);
  CHECK(late.status() == STATUS_OK && statusAt(late) == dayEnd(22) && fresh(late, (double)dayEnd(22) + 3600.0));
  // The alarm said before any day, and its end: no status to tell, by the last word.
  said.say(1796371260UL + 600UL, 0);
  CHECK(said.status() == STATUS_NONE && statusAt(said) == 1796371860UL);
  // While the alarm is on, it is the last word, also where that came with a day.
  ClientPanel withDay;
  memset(&withDay, 0, sizeof(withDay));
  addDay(withDay, 0, 0, 1440, 30);
  CHECK(withDay.status() == STATUS_NO_SUN && statusAt(withDay) == dayEnd(0));
}

// ---------------------------------------------------------------------------------------------
// The server: what arrives while its file of days is still to be read
// ---------------------------------------------------------------------------------------------

static ClientPanel clearWeek() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 7; ++day) {
    addDay(panel, day, 829);
  }
  return panel;
}

// (The two below count no check of their own: the runs of testArrivalsInOrder() make thousands.)
static Arrival dayArrival(const char *uid, int day, uint16_t sunMin, uint16_t darkHours = 0, uint16_t seenMin = 1440) {
  Arrival arrival;
  memset(&arrival, 0, sizeof(arrival));
  if (!arrivalOf(uid, ARRIVAL_DAY, markOf(dayEnd(day), seenMin, sunMin), darkHours, &arrival)) {
    CHECK(false);
  }
  return arrival;
}

static Arrival saidArrival(const char *uid, uint32_t at, uint16_t hours) {
  DayMark said;
  memset(&said, 0, sizeof(said));
  said.end = at;
  Arrival arrival;
  memset(&arrival, 0, sizeof(arrival));
  if (!arrivalOf(uid, ARRIVAL_SAID, said, hours, &arrival)) {
    CHECK(false);
  }
  return arrival;
}

// The server removes the client.
static Arrival goneArrival(const char *uid) {
  DayMark none;
  memset(&none, 0, sizeof(none));
  Arrival arrival;
  memset(&arrival, 0, sizeof(arrival));
  if (!arrivalOf(uid, ARRIVAL_GONE, none, 0, &arrival)) {
    CHECK(false);
  }
  return arrival;
}

static bool sameArrival(const Arrival &a, const Arrival &b) {
  return strcmp(a.uid, b.uid) == 0 && a.kind == b.kind && a.hours == b.hours && a.day.end == b.day.end &&
         a.day.seenMin == b.day.seenMin && a.day.sunMin == b.day.sunMin && a.day.maxVTenths == b.day.maxVTenths &&
         a.day.bestWTenths == b.day.bestWTenths;
}

// One arrival into its client's panel, as the server takes it: a removal leaves nothing of the
// panel, and anything else goes to takeArrival().
static uint16_t takeOne(const Arrival &arrival, ClientPanel *panel) {
  uint16_t changes = 0;
  if (arrival.kind == ARRIVAL_GONE) {
    memset(panel, 0, sizeof(*panel));
  } else {
    takeArrival(arrival, panel, &changes);
  }
  return changes;
}

// Takes what waits, in its order, into the panel of the client `uid`.
static void takeAll(const Arrivals &waiting, const char *uid, ClientPanel *panel) {
  for (uint8_t i = 0; i < waiting.size(); ++i) {
    if (strcmp(waiting.at(i).uid, uid) == 0) {
      takeOne(waiting.at(i), panel);
    }
  }
}

static void testArrival() {
  static const char *const kUid = "dev:860000000000001";
  ClientPanel none;
  memset(&none, 0, sizeof(none));

  // An arrival holds the client's id, whole and ended, with nothing after it.
  Arrival arrival;
  memset(&arrival, 0x5A, sizeof(arrival));
  CHECK(arrivalOf(kUid, ARRIVAL_DAY, markOf(dayEnd(3), 1440, 600, 201, 432), 27, &arrival));
  CHECK_TEXT(arrival.uid, kUid);
  for (size_t i = strlen(kUid); i < sizeof(arrival.uid); ++i) {
    CHECK(arrival.uid[i] == '\0');
  }
  CHECK(arrival.kind == ARRIVAL_DAY && arrival.hours == 27 && arrival.day.end == dayEnd(3));
  CHECK(arrival.day.seenMin == 1440 && arrival.day.sunMin == 600 && arrival.day.maxVTenths == 201 &&
        arrival.day.bestWTenths == 432);
  CHECK(arrival.report == 0);  // the server gives a day the hash of its report
  // The longest id fits; one character more, no id, and an empty one are no client's.
  char longest[CLIENT_ID_MAX + 2];
  memset(longest, 'a', sizeof(longest));
  longest[CLIENT_ID_MAX] = '\0';
  CHECK(arrivalOf(longest, ARRIVAL_SAID, markOf(dayEnd(3), 0, 0, 0, 0), 0, &arrival));
  CHECK(strlen(arrival.uid) == CLIENT_ID_MAX && strcmp(arrival.uid, longest) == 0);
  CHECK(sizeof(arrival.uid) == CLIENT_ID_MAX + 1);
  longest[CLIENT_ID_MAX] = 'a';
  longest[CLIENT_ID_MAX + 1] = '\0';
  Arrival untouched;
  memset(&untouched, 0x5A, sizeof(untouched));
  CHECK(!arrivalOf(longest, ARRIVAL_DAY, markOf(dayEnd(3), 1440, 600), 0, &untouched));
  CHECK(!arrivalOf(nullptr, ARRIVAL_DAY, markOf(dayEnd(3), 1440, 600), 0, &untouched));
  CHECK(!arrivalOf("", ARRIVAL_DAY, markOf(dayEnd(3), 1440, 600), 0, &untouched));
  for (size_t i = 0; i < sizeof(untouched); ++i) {
    CHECK(((const unsigned char *)&untouched)[i] == 0x5A);
  }

  // A day is taken as addDay() takes it, with what its report says of the alarm ...
  ClientPanel panel = clearWeek();
  uint16_t changes = 0xFFFF;
  CHECK(takeArrival(dayArrival(kUid, 7, 266, 27), &panel, &changes));
  CHECK(changes == 0 && panel.strip.size() == 8 && panel.darkHours == 27 && panel.saidAt == dayEnd(7));
  ClientPanel byHand = clearWeek();
  uint16_t byHandChanges = 0;
  CHECK(byHand.addDay(markOf(dayEnd(7), 1440, 266), 27, &byHandChanges));
  CHECK(samePanel(panel, byHand));
  // ... and gives the change that addDay() gives.
  changes = 0xFFFF;
  CHECK(takeArrival(dayArrival(kUid, 8, 266), &panel, &changes));
  CHECK(changes == CHANGE_DROP_BEGAN && panel.owed == OWED_DROP && panel.usualSunMin == 829);
  changes = 0xFFFF;
  CHECK(takeArrival(dayArrival(kUid, 9, 829), &panel, &changes));
  CHECK(changes == 0);
  changes = 0xFFFF;
  CHECK(takeArrival(dayArrival(kUid, 10, 829), &panel, &changes));
  CHECK(changes == CHANGE_DROP_ENDED && panel.owed == 0 && panel.usualSunMin == 0);
  // What an alarm note said is taken as say() takes it, and changes nothing else.
  ClientPanel before = panel;
  changes = 0xFFFF;
  CHECK(takeArrival(saidArrival(kUid, dayEnd(10) + 600, 26), &panel, &changes));
  CHECK(changes == 0 && panel.darkHours == 26 && panel.saidAt == dayEnd(10) + 600);
  before.say(dayEnd(10) + 600, 26);
  CHECK(samePanel(panel, before));
  // Nothing is kept of something said before what is held ...
  before = panel;
  changes = 0xFFFF;
  CHECK(!takeArrival(saidArrival(kUid, dayEnd(10) + 599, 0), &panel, &changes));
  CHECK(changes == 0 && samePanel(panel, before));
  // ... of a day older than all the days of a full strip ...
  ClientPanel full = none;
  for (int day = 10; day < 24; ++day) {
    addDay(full, day, 829);
  }
  before = full;
  changes = 0xFFFF;
  CHECK(!takeArrival(dayArrival(kUid, 2, 266, 30), &full, &changes));
  CHECK(changes == 0 && samePanel(full, before));
  // ... or of an arrival of no kind.
  Arrival noKind = dayArrival(kUid, 30, 266, 30);
  noKind.kind = 0;
  changes = 0xFFFF;
  CHECK(!takeArrival(noKind, &full, &changes));
  CHECK(changes == 0 && samePanel(full, before));
  noKind.kind = 4;
  changes = 0xFFFF;
  CHECK(!takeArrival(noKind, &full, &changes));
  CHECK(changes == 0 && samePanel(full, before));
  // A removal is none for a panel either: the server drops the client's entry for it, and the
  // panel itself is not touched here, whatever the removal carries.
  CHECK(ARRIVAL_DAY == 1 && ARRIVAL_SAID == 2 && ARRIVAL_GONE == 3);
  noKind.kind = ARRIVAL_GONE;
  changes = 0xFFFF;
  CHECK(!takeArrival(noKind, &full, &changes));
  CHECK(changes == 0 && samePanel(full, before));
  const Arrival gone = goneArrival(kUid);
  CHECK_TEXT(gone.uid, kUid);
  CHECK(gone.kind == ARRIVAL_GONE && gone.hours == 0 && gone.day.end == 0 && gone.day.seenMin == 0 &&
        gone.day.sunMin == 0 && gone.day.maxVTenths == 0 && gone.day.bestWTenths == 0);
  ClientPanel dropping = clearWeek();
  addDay(dropping, 7, 266);
  addDay(dropping, 8, 266);
  dropping.say(dayEnd(8) + 60, 27);
  CHECK(dropping.owed == OWED_DROP && dropping.darkHours == 27);
  before = dropping;
  changes = 0xFFFF;
  CHECK(!takeArrival(gone, &dropping, &changes));
  CHECK(changes == 0 && samePanel(dropping, before));
}

// The arrivals that wait for the file keep their order, and are the newest ARRIVALS_MAX of them,
// removals aside: those give way last.
static void testArrivalsWait() {
  static const char *const kA = "dev:860000000000001";
  static const char *const kB = "dev:860000000000002";
  static const char *const kC = "dev:860000000000003";
  Arrivals waiting{};
  CHECK(waiting.size() == 0 && waiting.dropped() == 0);
  CHECK(waiting.lastOf(kA) == 0 && waiting.lastOf(nullptr) == 0 && waiting.lastOf("") == 0);

  const Arrival first = dayArrival(kA, 7, 266);
  const Arrival second = saidArrival(kB, dayEnd(7) + 60, 26);
  const Arrival third = dayArrival(kA, 8, 250, 27);
  const Arrival fourth = dayArrival(kC, 8, 700);
  const Arrival fifth = saidArrival(kA, dayEnd(8) + 60, 0);
  CHECK(!waiting.add(first));
  CHECK(waiting.lastOf(kA) == ARRIVAL_DAY && waiting.lastOf(kB) == 0 && waiting.lastOf(kC) == 0);
  CHECK(!waiting.add(second));
  CHECK(waiting.lastOf(kB) == ARRIVAL_SAID && waiting.lastOf(kC) == 0);
  CHECK(!waiting.add(third));
  CHECK(!waiting.add(fourth));
  CHECK(!waiting.add(fifth));
  CHECK(waiting.size() == 5 && waiting.dropped() == 0);
  // What waits last of each: of the first client a day, another day and then an alarm note.
  CHECK(waiting.lastOf(kA) == ARRIVAL_SAID && waiting.lastOf(kB) == ARRIVAL_SAID && waiting.lastOf(kC) == ARRIVAL_DAY);
  CHECK(sameArrival(waiting.at(0), first) && sameArrival(waiting.at(1), second) && sameArrival(waiting.at(2), third) &&
        sameArrival(waiting.at(3), fourth) && sameArrival(waiting.at(4), fifth));
  // The same arrival a second time waits a second time: the server handled its note twice.
  CHECK(!waiting.add(third));
  CHECK(waiting.size() == 6 && sameArrival(waiting.at(5), third));
  // ... and now a day again. An id that begins like another is not that other.
  CHECK(waiting.lastOf(kA) == ARRIVAL_DAY && waiting.lastOf(kB) == ARRIVAL_SAID && waiting.lastOf(kC) == ARRIVAL_DAY);
  CHECK(waiting.lastOf("dev:860000000000009") == 0 && waiting.lastOf(nullptr) == 0 && waiting.lastOf("") == 0);
  CHECK(waiting.lastOf("dev:86000000000000") == 0 && waiting.lastOf("dev:8600000000000011") == 0);

  // A client that the server removes waits in its turn, after what arrived of it: nothing that
  // waits is taken out for it, and what arrives later comes after it.
  const Arrival gone = goneArrival(kA);
  CHECK(!waiting.add(gone));
  CHECK(waiting.size() == 7 && sameArrival(waiting.at(6), gone));
  // Last of the client waits its removal: one more would find nothing to take away. Of the
  // others waits what waited.
  CHECK(waiting.lastOf(kA) == ARRIVAL_GONE && waiting.lastOf(kB) == ARRIVAL_SAID && waiting.lastOf(kC) == ARRIVAL_DAY);
  CHECK(sameArrival(waiting.at(0), first) && sameArrival(waiting.at(1), second) && sameArrival(waiting.at(2), third) &&
        sameArrival(waiting.at(3), fourth) && sameArrival(waiting.at(4), fifth) && sameArrival(waiting.at(5), third));
  const Arrival sixth = dayArrival(kA, 9, 600);
  CHECK(!waiting.add(sixth));
  CHECK(waiting.size() == 8 && sameArrival(waiting.at(6), gone) && sameArrival(waiting.at(7), sixth));
  CHECK(waiting.lastOf(kA) == ARRIVAL_DAY);  // ... and a removal would find that day
  // A removal alone, then with what arrives after it of another client and of its own.
  Arrivals only{};
  CHECK(!only.add(goneArrival(kB)));
  CHECK(only.size() == 1 && only.at(0).kind == ARRIVAL_GONE && only.lastOf(kB) == ARRIVAL_GONE);
  CHECK(!only.add(saidArrival(kC, dayEnd(9), 26)));
  CHECK(only.lastOf(kB) == ARRIVAL_GONE && only.lastOf(kC) == ARRIVAL_SAID);
  CHECK(!only.add(dayArrival(kB, 9, 500)));
  CHECK(only.lastOf(kB) == ARRIVAL_DAY);
  CHECK(!only.add(goneArrival(kB)));
  CHECK(only.size() == 4 && only.lastOf(kB) == ARRIVAL_GONE && only.lastOf(kC) == ARRIVAL_SAID);
  waiting.clear();
  CHECK(waiting.size() == 0 && waiting.lastOf(kA) == 0);

  // ARRIVALS_MAX wait at the most. One more has the oldest give way, and is itself the last.
  for (int i = 0; i < (int)ARRIVALS_MAX; ++i) {
    CHECK(!waiting.add(dayArrival(i % 2 == 0 ? kA : kB, i, (uint16_t)(100 + i))));
    CHECK(waiting.size() == i + 1);
  }
  CHECK(waiting.dropped() == 0);
  CHECK(waiting.at(0).day.end == dayEnd(0) && waiting.at(ARRIVALS_MAX - 1).day.end == dayEnd(ARRIVALS_MAX - 1));
  CHECK(waiting.add(dayArrival(kC, 100, 500)));
  CHECK(waiting.size() == ARRIVALS_MAX && waiting.dropped() == 1);
  CHECK(waiting.at(0).day.end == dayEnd(1) && waiting.at(0).day.sunMin == 101 && strcmp(waiting.at(0).uid, kB) == 0);
  CHECK(waiting.at(ARRIVALS_MAX - 2).day.end == dayEnd(ARRIVALS_MAX - 1));
  CHECK(waiting.at(ARRIVALS_MAX - 1).day.end == dayEnd(100) && strcmp(waiting.at(ARRIVALS_MAX - 1).uid, kC) == 0);
  for (uint8_t i = 1; i + 1 < waiting.size(); ++i) {
    CHECK(waiting.at(i - 1).day.end + kDaySec == waiting.at(i).day.end);
  }
  CHECK(waiting.add(dayArrival(kC, 101, 501)));
  CHECK(waiting.add(dayArrival(kC, 102, 502)));
  CHECK(waiting.size() == ARRIVALS_MAX && waiting.dropped() == 3);
  CHECK(waiting.at(0).day.end == dayEnd(3) && waiting.at(ARRIVALS_MAX - 1).day.end == dayEnd(102));
  // The count of those that gave way stays until clear().
  waiting.clear();
  CHECK(waiting.size() == 0 && waiting.dropped() == 0);
  CHECK(!waiting.add(dayArrival(kC, 103, 503)));
  CHECK(waiting.size() == 1 && waiting.dropped() == 0);
  waiting.clear();
  // The count stops at its end.
  for (unsigned i = 0; i < 0xFFFFU + (unsigned)ARRIVALS_MAX + 5U; ++i) {
    waiting.add(first);
  }
  CHECK(waiting.size() == ARRIVALS_MAX && waiting.dropped() == 0xFFFF);

  // A removal does not give way while a day or an alarm note waits: the oldest of those does.
  // Nothing would say the removal again, and a day is said again by no one either, but a client
  // that came back after it was removed is worse than a day that is missing.
  waiting.clear();
  CHECK(!waiting.add(goneArrival(kA)));
  CHECK(!waiting.add(dayArrival(kB, 1, 101)));
  CHECK(!waiting.add(goneArrival(kB)));
  for (int i = 3; i < (int)ARRIVALS_MAX; ++i) {
    CHECK(!waiting.add(dayArrival(kC, i, (uint16_t)(100 + i))));
  }
  CHECK(waiting.size() == ARRIVALS_MAX && waiting.dropped() == 0);
  const Arrival late = saidArrival(kC, dayEnd(50), 26);
  CHECK(waiting.add(late));
  CHECK(waiting.size() == ARRIVALS_MAX && waiting.dropped() == 1);
  // The day of the second client went, from between the two removals, and the rest moved up.
  CHECK(sameArrival(waiting.at(0), goneArrival(kA)) && sameArrival(waiting.at(1), goneArrival(kB)));
  for (int i = 2; i + 1 < (int)ARRIVALS_MAX; ++i) {
    CHECK(waiting.at((uint8_t)i).kind == ARRIVAL_DAY && waiting.at((uint8_t)i).day.end == dayEnd(i + 1) &&
          waiting.at((uint8_t)i).day.sunMin == 100 + i + 1 && strcmp(waiting.at((uint8_t)i).uid, kC) == 0);
  }
  CHECK(sameArrival(waiting.at(ARRIVALS_MAX - 1), late));
  CHECK(waiting.lastOf(kA) == ARRIVAL_GONE && waiting.lastOf(kB) == ARRIVAL_GONE && waiting.lastOf(kC) == ARRIVAL_SAID);
  // The next one has the oldest day give way again, not a removal.
  CHECK(waiting.add(dayArrival(kA, 60, 700)));
  CHECK(waiting.dropped() == 2 && waiting.at(1).kind == ARRIVAL_GONE && waiting.at(2).day.end == dayEnd(4));
  CHECK(waiting.at(ARRIVALS_MAX - 2).kind == ARRIVAL_SAID && waiting.at(ARRIVALS_MAX - 1).day.end == dayEnd(60));
  CHECK(waiting.lastOf(kA) == ARRIVAL_DAY);

  // When only removals wait, the oldest of them gives way.
  waiting.clear();
  char uid[32];
  for (int i = 0; i < (int)ARRIVALS_MAX; ++i) {
    snprintf(uid, sizeof(uid), "dev:8600000000001%02d", i);
    CHECK(!waiting.add(goneArrival(uid)));
  }
  CHECK(waiting.add(dayArrival(kA, 7, 266)));
  CHECK(waiting.size() == ARRIVALS_MAX && waiting.dropped() == 1);
  CHECK_TEXT(waiting.at(0).uid, "dev:860000000000101");
  CHECK_TEXT(waiting.at(ARRIVALS_MAX - 2).uid, "dev:860000000000139");
  CHECK(waiting.at(ARRIVALS_MAX - 2).kind == ARRIVAL_GONE);
  CHECK(waiting.at(ARRIVALS_MAX - 1).kind == ARRIVAL_DAY && waiting.at(ARRIVALS_MAX - 1).day.end == dayEnd(7));
  // Now one day waits, the last of them all: it gives way to the next arrival, ...
  CHECK(waiting.add(dayArrival(kA, 8, 250)));
  CHECK(waiting.dropped() == 2);
  CHECK_TEXT(waiting.at(0).uid, "dev:860000000000101");
  CHECK(waiting.at(ARRIVALS_MAX - 2).kind == ARRIVAL_GONE);
  CHECK(waiting.at(ARRIVALS_MAX - 1).day.end == dayEnd(8) && waiting.at(ARRIVALS_MAX - 1).day.sunMin == 250);
  // ... also to a removal, after which removals are all that waits.
  CHECK(waiting.add(goneArrival(kA)));
  CHECK(waiting.dropped() == 3 && waiting.lastOf(kA) == ARRIVAL_GONE);
  for (uint8_t i = 0; i < waiting.size(); ++i) {
    CHECK(waiting.at(i).kind == ARRIVAL_GONE);
  }
  CHECK_TEXT(waiting.at(0).uid, "dev:860000000000101");
  CHECK_TEXT(waiting.at(ARRIVALS_MAX - 1).uid, kA);
  // And one more removal has the oldest removal give way.
  CHECK(waiting.add(goneArrival(kB)));
  CHECK(waiting.dropped() == 4);
  CHECK_TEXT(waiting.at(0).uid, "dev:860000000000102");
  CHECK_TEXT(waiting.at(ARRIVALS_MAX - 2).uid, kA);
  CHECK_TEXT(waiting.at(ARRIVALS_MAX - 1).uid, kB);
}

// A day that waits holds the hash of the daily report that brought it (the review's twentieth
// round): a report sent again is known by it while it waits, and no longer once it gave way. An
// alarm note or a removal stands for no report, whatever its `report` holds.
static void testWaitingReports() {
  Arrivals waiting{};
  CHECK(!waiting.holdsReport(0) && !waiting.holdsReport(0x12345678u));
  Arrival first = dayArrival("dev:1", 3, 600);
  first.report = 0x12345678u;
  CHECK(!waiting.add(first));
  CHECK(waiting.holdsReport(0x12345678u) && !waiting.holdsReport(0x12345679u) && !waiting.holdsReport(0));
  Arrival said = saidArrival("dev:2", dayEnd(3) + 60U, 26);
  said.report = 0x0BADF00Du;
  Arrival gone = goneArrival("dev:3");
  gone.report = 0x0DDBA11u;
  CHECK(!waiting.add(said) && !waiting.add(gone));
  CHECK(!waiting.holdsReport(0x0BADF00Du) && !waiting.holdsReport(0x0DDBA11u));
  // Days of other reports fill the rest. One more, and the oldest, the first day, gives way with
  // its report's hash.
  for (uint8_t i = waiting.size(); i < ARRIVALS_MAX; ++i) {
    Arrival day = dayArrival("dev:4", 4 + i, 600);
    day.report = 0xA0000000u + i;
    CHECK(!waiting.add(day));
  }
  CHECK(waiting.size() == ARRIVALS_MAX && waiting.holdsReport(0x12345678u));
  Arrival last = dayArrival("dev:5", 60, 600);
  last.report = 0xFFFFFFFFu;
  CHECK(waiting.add(last));
  CHECK(!waiting.holdsReport(0x12345678u) && waiting.holdsReport(0xFFFFFFFFu));
  CHECK(waiting.holdsReport(0xA0000003u) && waiting.holdsReport(0xA0000000u + ARRIVALS_MAX - 1));
  // The alarm note gives way next, and then the day after the removal: the removal stays.
  Arrival more = dayArrival("dev:5", 61, 600);
  more.report = 0xFFFFFFFEu;
  CHECK(waiting.add(more) && waiting.at(0).kind == ARRIVAL_GONE && waiting.holdsReport(0xA0000003u));
  Arrival another = dayArrival("dev:5", 62, 600);
  another.report = 0xFFFFFFFDu;
  CHECK(waiting.add(another) && waiting.at(0).kind == ARRIVAL_GONE && !waiting.holdsReport(0xA0000003u));
  CHECK(waiting.holdsReport(0xA0000004u) && waiting.holdsReport(0xFFFFFFFDu));
  waiting.clear();
  CHECK(!waiting.holdsReport(0xFFFFFFFFu) && !waiting.holdsReport(0xA0000004u));
}

// Why the arrivals wait, and are not taken into a panel with nothing in it that is put together
// with the file's afterwards: what an arrival does depends on what is held when it is taken, and
// on the order of the arrivals.
static void testArrivalsInOrder() {
  static const char *const kUid = "dev:860000000000001";
  ClientPanel none;
  memset(&none, 0, sizeof(none));
  const ClientPanel week = clearWeek();

  // The file holds a clear week. A short day arrives, and then the short day before it, late.
  // At a server that holds the week the late day begins the dropping out: it is looked at as a
  // new day is. So it is when the two waited.
  Arrivals waiting{};
  waiting.add(dayArrival(kUid, 9, 266));
  waiting.add(dayArrival(kUid, 8, 266));
  ClientPanel late = week;
  takeAll(waiting, kUid, &late);
  CHECK(late.strip.size() == 9 && late.strip.at(7).end == dayEnd(8) && late.strip.at(8).end == dayEnd(9));
  CHECK(late.usualSunMin == 829 && late.owed == OWED_DROP && late.status() == STATUS_DROPPING);
  ClientPanel atOnce = week;
  CHECK(addDay(atOnce, 9, 266) == 0);
  CHECK(addDay(atOnce, 8, 266) == CHANGE_DROP_BEGAN);
  CHECK(samePanel(late, atOnce));
  // The order the days arrived in is not to be had back from the days: a dropping out is held
  // against the usual figure of the days held when it begins. A week of 11.7 to 13.7 hours of
  // sun, two short days and then a day of 16.7 hours: in the order of the days the second short
  // day begins it, against the 12.3 hours of the week and the first of them; arriving the other
  // way round, the first short day begins it, with all of them held (12.5 hours).
  ClientPanel rising;
  memset(&rising, 0, sizeof(rising));
  for (int day = 0; day < 7; ++day) addDay(rising, day, (uint16_t)(700 + 20 * day));
  waiting.clear();
  waiting.add(dayArrival(kUid, 7, 266));
  waiting.add(dayArrival(kUid, 8, 266));
  waiting.add(dayArrival(kUid, 9, 1000));
  ClientPanel inOrder = rising;
  takeAll(waiting, kUid, &inOrder);
  CHECK(inOrder.usualSunMin == 740 && inOrder.owed == OWED_DROP && inOrder.status() == STATUS_DROPPING);
  waiting.clear();
  waiting.add(dayArrival(kUid, 9, 1000));
  waiting.add(dayArrival(kUid, 8, 266));
  waiting.add(dayArrival(kUid, 7, 266));
  ClientPanel backwards = rising;
  takeAll(waiting, kUid, &backwards);
  CHECK(backwards.usualSunMin == 750 && backwards.owed == OWED_DROP && backwards.status() == STATUS_DROPPING);
  CHECK(!samePanel(inOrder, backwards));

  // The file holds a day whose report said the alarm was off, and the alarm note of the same
  // minute, which came after it and said that it is on. The report arrives a second time: its
  // day is held, so it says nothing, and the alarm stays on.
  ClientPanel keptOn = week;
  CHECK(addDay(keptOn, 7, 10, 1440, 0) == 0);
  CHECK(keptOn.say(dayEnd(7), 26));
  CHECK(keptOn.darkHours == 26 && keptOn.saidAt == dayEnd(7) && keptOn.status() == STATUS_NO_SUN);
  waiting.clear();
  waiting.add(dayArrival(kUid, 7, 10, 0));
  ClientPanel again = keptOn;
  takeAll(waiting, kUid, &again);
  CHECK(samePanel(again, keptOn));
  CHECK(again.darkHours == 26 && again.status() == STATUS_NO_SUN);
  // Taken into a panel with nothing in it, the same report is a new day, and says that the alarm
  // is off for that minute: nothing then tells that from an alarm note of the minute, which does
  // end the alarm.
  ClientPanel alone = none;
  takeAll(waiting, kUid, &alone);
  CHECK(alone.saidAt == dayEnd(7) && alone.darkHours == 0);
  waiting.clear();
  waiting.add(saidArrival(kUid, dayEnd(7), 0));
  ClientPanel saidOnly = none;
  takeAll(waiting, kUid, &saidOnly);
  CHECK(saidOnly.saidAt == alone.saidAt && saidOnly.darkHours == alone.darkHours);
  ClientPanel ended = keptOn;
  takeAll(waiting, kUid, &ended);
  CHECK(ended.darkHours == 0 && ended.saidAt == dayEnd(7) && ended.status() == STATUS_DARK_DAY);
  // Of two alarm notes for the same minute, the one that arrived last stands.
  waiting.clear();
  waiting.add(saidArrival(kUid, dayEnd(7) + 60, 0));
  waiting.add(saidArrival(kUid, dayEnd(7) + 60, 27));
  ClientPanel lastOn = keptOn;
  takeAll(waiting, kUid, &lastOn);
  CHECK(lastOn.darkHours == 27 && lastOn.saidAt == dayEnd(7) + 60);
  waiting.clear();
  waiting.add(saidArrival(kUid, dayEnd(7) + 60, 27));
  waiting.add(saidArrival(kUid, dayEnd(7) + 60, 0));
  ClientPanel lastOff = keptOn;
  takeAll(waiting, kUid, &lastOff);
  CHECK(lastOff.darkHours == 0 && lastOff.saidAt == dayEnd(7) + 60);

  // A client is removed between two of its arrivals: what arrived before goes with its panel,
  // and what arrives after begins a panel anew. Taken out of what waits instead, the removal
  // would also take the day that came after it; left out, the days from before would stay.
  waiting.clear();
  waiting.add(dayArrival(kUid, 7, 266, 27));
  waiting.add(goneArrival(kUid));
  waiting.add(dayArrival(kUid, 8, 700));
  ClientPanel anew = week;
  takeAll(waiting, kUid, &anew);
  CHECK(anew.strip.size() == 1 && anew.strip.at(0).end == dayEnd(8) && anew.strip.at(0).sunMin == 700);
  CHECK(anew.darkHours == 0 && anew.saidAt == dayEnd(8) && anew.usualSunMin == 0 && anew.owed == 0);
  // A removal last leaves nothing.
  waiting.add(goneArrival(kUid));
  ClientPanel nothing = week;
  takeAll(waiting, kUid, &nothing);
  CHECK(empty(nothing));

  // Whatever arrives for two clients, in whatever order, with days that are late or come twice,
  // with alarm notes between them, and with the server removing one of the two now and then:
  // what waited and is then taken in its order gives what the same arrivals give when each is
  // taken as it comes. More than ARRIVALS_MAX of them give what is left when, each time one more
  // came than can wait, the oldest day or alarm note was left out (kept below as a plain list,
  // by rules written out here and not taken from the header).
  static const char *const kOther = "dev:860000000000002";
  uint32_t seed = 20261205UL;
  const auto next = [&seed]() {
    seed = seed * 1664525UL + 1013904223UL;
    return seed >> 8;
  };
  static const uint16_t kSunMin[] = {829, 829, 829, 700, 480, 266, 250, 0};
  unsigned began = 0;
  unsigned recovered = 0;
  unsigned lateDays = 0;
  unsigned sameMinute = 0;
  unsigned overfull = 0;
  unsigned removals = 0;
  unsigned removalsKept = 0;
  unsigned anewAfter = 0;
  unsigned lastKinds[4] = {0, 0, 0, 0};  // rounds by the kind of what waited last of the first client
  for (int round = 0; round < 900; ++round) {
    // What the file kept of each: nothing, or a run of days with something said after it.
    ClientPanel kept[2] = {none, none};
    for (int c = 0; c < 2; ++c) {
      const int days = (int)(next() % 13U);
      for (int day = 0; day < days; ++day) {
        uint16_t changes = 0;
        kept[c].addDay(markOf(dayEnd(day), 1440, kSunMin[next() % 8U]), 0, &changes);
      }
      if (days > 0 && next() % 3U == 0) {
        kept[c].say(dayEnd(days - 1) + (next() % 2U) * 3600UL, (uint16_t)(26U + next() % 30U));
      }
    }
    const int count = 1 + (int)(next() % (round % 4 == 0 ? 60U : 24U));
    // In one round of three the server removes clients while the arrivals wait, and in a few of
    // those it removes them often.
    const uint32_t goneOneIn = round % 3 != 0 ? 0U : (round % 9 == 0 ? 3U : 12U);
    Arrival arrivals[60];
    for (int i = 0; i < count; ++i) {
      const char *uid = next() % 2U == 0 ? kUid : kOther;
      // Days from the file's last on, mostly in their order: one in three comes late or twice.
      const int day = 10 + i / 2 - (next() % 3U == 0 ? (int)(next() % 5U) : 0);
      if (goneOneIn != 0 && next() % goneOneIn == 0) {
        arrivals[i] = goneArrival(uid);
        ++removals;
      } else if (next() % 4U == 0) {
        // An alarm note, often of the very minute a day ends at.
        const uint32_t at = dayEnd(day) + (next() % 2U == 0 ? 0UL : (next() % 3U) * 1800UL);
        arrivals[i] = saidArrival(uid, at, next() % 2U == 0 ? (uint16_t)0 : (uint16_t)(26U + next() % 30U));
        sameMinute += at == dayEnd(day) ? 1U : 0U;
      } else {
        const uint16_t seen = next() % 8U == 0 ? (uint16_t)1000 : (uint16_t)1440;
        arrivals[i] = dayArrival(uid, day, kSunMin[next() % 8U],
                                 next() % 6U == 0 ? (uint16_t)(26U + next() % 40U) : (uint16_t)0, seen);
      }
    }
    // Which of them are left when no more than ARRIVALS_MAX can wait: the list, by hand.
    int left[60];
    int leftCount = 0;
    unsigned gaveWayByHand = 0;
    for (int i = 0; i < count; ++i) {
      if (leftCount == (int)ARRIVALS_MAX) {
        int out = -1;
        for (int k = 0; k < leftCount && out < 0; ++k) {
          if (arrivals[left[k]].kind != ARRIVAL_GONE) {
            out = k;
          }
        }
        if (out < 0) {
          out = 0;
        }
        for (int k = out; k + 1 < leftCount; ++k) {
          left[k] = left[k + 1];
        }
        --leftCount;
        ++gaveWayByHand;
      }
      left[leftCount++] = i;
    }
    overfull += gaveWayByHand > 0 ? 1U : 0U;
    // Taken as they come.
    ClientPanel direct[2] = {kept[0], kept[1]};
    bool goneBefore[2] = {false, false};
    for (int k = 0; k < leftCount; ++k) {
      const Arrival &arrival = arrivals[left[k]];
      const int c = strcmp(arrival.uid, kUid) == 0 ? 0 : 1;
      ClientPanel &panel = direct[c];
      const DayMark *newest = panel.strip.newest();
      lateDays += arrival.kind == ARRIVAL_DAY && newest != nullptr && arrival.day.end < newest->end ? 1U : 0U;
      if (arrival.kind == ARRIVAL_GONE) {
        goneBefore[c] = true;
        ++removalsKept;
      } else if (goneBefore[c]) {
        goneBefore[c] = false;
        ++anewAfter;
      }
      const uint16_t changes = takeOne(arrival, &panel);
      began += (changes & CHANGE_DROP_BEGAN) != 0 ? 1U : 0U;
      recovered += (changes & CHANGE_DROP_ENDED) != 0 ? 1U : 0U;
    }
    // Waiting, then taken.
    Arrivals held{};
    unsigned gaveWay = 0;
    for (int i = 0; i < count; ++i) {
      gaveWay += held.add(arrivals[i]) ? 1U : 0U;
    }
    CHECK(gaveWay == gaveWayByHand && held.dropped() == gaveWay);
    CHECK(held.size() == leftCount);
    bool sameList = held.size() == leftCount;
    uint8_t lastFirst = 0;  // the kind of what waits last of each client, by hand
    uint8_t lastOther = 0;
    for (int k = 0; k < leftCount && sameList; ++k) {
      sameList = sameArrival(held.at((uint8_t)k), arrivals[left[k]]);
      (strcmp(arrivals[left[k]].uid, kUid) == 0 ? lastFirst : lastOther) = arrivals[left[k]].kind;
    }
    CHECK(sameList);
    CHECK(held.lastOf(kUid) == lastFirst && held.lastOf(kOther) == lastOther);
    lastKinds[lastFirst < 4 ? lastFirst : 0] += 1U;
    ClientPanel waited[2] = {kept[0], kept[1]};
    takeAll(held, kUid, &waited[0]);
    takeAll(held, kOther, &waited[1]);
    CHECK(samePanel(waited[0], direct[0]));
    CHECK(samePanel(waited[1], direct[1]));
    // Without removals the newest ARRIVALS_MAX are what is left.
    if (goneOneIn == 0) {
      CHECK(leftCount == (count > (int)ARRIVALS_MAX ? (int)ARRIVALS_MAX : count));
      CHECK(left[0] == count - leftCount);
    }
    // A removal last: nothing of that client is left, and the other's panel is as before.
    Arrivals ending = held;
    ending.add(goneArrival(kUid));
    ClientPanel gone = kept[0];
    takeAll(ending, kUid, &gone);
    CHECK(empty(gone));
    if (held.size() < ARRIVALS_MAX) {
      ClientPanel other = kept[1];
      takeAll(ending, kOther, &other);
      CHECK(samePanel(other, direct[1]));
    }
  }
  // The runs do hold panels that drop out and recover, days that come late, alarm notes of the
  // minute a day ends at, more arrivals than can wait, removals, and arrivals after a removal.
  CHECK(began > 50 && recovered > 20 && lateDays > 500 && sameMinute > 300 && overfull > 20);
  CHECK(removals > 300 && removalsKept > 250 && anewAfter > 150);
  // ... and rounds at whose end nothing of a client waits, a day, an alarm note, or its removal.
  CHECK(lastKinds[0] > 10 && lastKinds[ARRIVAL_DAY] > 200 && lastKinds[ARRIVAL_SAID] > 60 && lastKinds[ARRIVAL_GONE] > 20);
}

// A daily report and an alarm note of the same minute. Their times are whole minutes, and the
// server takes the alarm notes that wait at Notehub before the daily reports, whichever of the
// two the client made first. The note stands either way: made after the report it is the newer
// word, and a report made after it says the same of the alarm as it does.
static void testReportAndAlarmOfOneMinute() {
  static const char *const kUid = "dev:860000000000001";
  // The client makes the report with the alarm off, and the 26 hours are up later in that
  // minute. The server takes the note first. The report's day is new and is kept, and the alarm
  // stays on. (The report used to turn it off: the site page and the daily email then showed a
  // day without sun where the client's alarm was on.)
  ClientPanel panel = clearWeek();
  CHECK(panel.say(dayEnd(7), 26));
  CHECK(addDay(panel, 7, 0) == 0);
  CHECK(panel.darkHours == 26 && panel.saidAt == dayEnd(7));
  CHECK(panel.status() == STATUS_NO_SUN);
  CHECK(panel.strip.size() == 8 && panel.strip.newest()->end == dayEnd(7) && panel.strip.newest()->sunMin == 0);
  // The other way: the alarm is on, the report says so, and "panel_ok" follows in that minute.
  // The report does not turn the alarm back on.
  ClientPanel ok = clearWeek();
  CHECK(ok.say(dayEnd(6) + kHourSec, 50));
  CHECK(ok.say(dayEnd(7), 0));
  CHECK(addDay(ok, 7, 5, 1440, 74) == 0);
  CHECK(ok.darkHours == 0 && ok.saidAt == dayEnd(7));
  CHECK(ok.status() == STATUS_DARK_DAY);
  // When the server takes the report first (the note reached Notehub after it), the note is
  // taken after it and stands: the same panel in either order.
  ClientPanel reportFirst = clearWeek();
  CHECK(addDay(reportFirst, 7, 0) == 0);
  CHECK(reportFirst.saidAt == dayEnd(7) && reportFirst.darkHours == 0);
  CHECK(reportFirst.say(dayEnd(7), 26));
  CHECK(samePanel(reportFirst, panel));
  ClientPanel okFirst = clearWeek();
  CHECK(okFirst.say(dayEnd(6) + kHourSec, 50));
  CHECK(addDay(okFirst, 7, 5, 1440, 74) == 0);
  CHECK(okFirst.darkHours == 74);
  CHECK(okFirst.say(dayEnd(7), 0));
  CHECK(samePanel(okFirst, ok));
  // The report a second time changes nothing in either.
  CHECK(addDay(panel, 7, 0) == 0);
  CHECK(samePanel(reportFirst, panel));
  CHECK(addDay(ok, 7, 5, 1440, 74) == 0);
  CHECK(samePanel(okFirst, ok));

  // A report of a later minute than the note is the newer word, and is taken ...
  ClientPanel later = clearWeek();
  CHECK(later.say(dayEnd(7) - 60, 26));
  CHECK(addDay(later, 7, 300) == 0);
  CHECK(later.darkHours == 0 && later.saidAt == dayEnd(7));
  // ... and one of an earlier minute is not: its day is new, and it says nothing of the alarm.
  ClientPanel earlier = clearWeek();
  CHECK(earlier.say(dayEnd(7) + 60, 26));
  CHECK(addDay(earlier, 7, 300) == 0);
  CHECK(earlier.darkHours == 26 && earlier.saidAt == dayEnd(7) + 60);
  CHECK(earlier.strip.newest()->end == dayEnd(7));
  // The first report of a panel is taken with what it says, and so is every report after it.
  ClientPanel first;
  memset(&first, 0, sizeof(first));
  CHECK(addDay(first, 0, 0, 1440, 30) == 0);
  CHECK(first.darkHours == 30 && first.saidAt == dayEnd(0));
  CHECK(addDay(first, 1, 0, 1440, 54) == 0);
  CHECK(first.darkHours == 54 && first.saidAt == dayEnd(1));
  CHECK(addDay(first, 2, 400) == 0);
  CHECK(first.darkHours == 0 && first.saidAt == dayEnd(2));

  // A day whose report says nothing of the alarm is judged for the dropping out all the same.
  ClientPanel drop = clearWeek();
  CHECK(addDay(drop, 7, 266) == 0);
  CHECK(drop.say(dayEnd(8), 0));
  CHECK(addDay(drop, 8, 266) == CHANGE_DROP_BEGAN);
  CHECK(drop.saidAt == dayEnd(8) && drop.darkHours == 0 && drop.owed == OWED_DROP && drop.usualSunMin == 829);

  // What waited for the file is taken the same way (takeArrival()).
  Arrivals waiting{};
  waiting.add(saidArrival(kUid, dayEnd(7), 26));
  waiting.add(dayArrival(kUid, 7, 0, 0));
  ClientPanel waited = clearWeek();
  takeAll(waiting, kUid, &waited);
  CHECK(samePanel(waited, panel));
  waiting.clear();
  waiting.add(dayArrival(kUid, 7, 0, 0));
  waiting.add(saidArrival(kUid, dayEnd(7), 26));
  waited = clearWeek();
  takeAll(waiting, kUid, &waited);
  CHECK(samePanel(waited, panel));
}

// An alarm or a repeat that is owed is told at a poll that the watch counted, without sun: not
// at a try that gave it nothing, one that failed (tried()) or one that it passed over (no
// battery voltage, or neither of the panel's readings). The panel's state is not known then:
// after a restart no poll may have read it yet, and an alarm that waited for memory would be
// told of a time that the try cannot say goes on. The next poll that counts, with either of the
// panel's readings, tells it. The sun's return is told at any try, with its own readings.
static void testOwedWaitsForAReading() {
  Rig rig;
  rig.start(kNight);
  rig.run(kDead, 26 * 60);
  CHECK(rig.dark == 1 && rig.watch.owed().event == EVENT_DARK);  // its note was not made
  const Change owed = rig.watch.owedNow();
  CHECK(owed.event == EVENT_DARK && owed.darkSec == 26 * kHourSec);
  rig.after(kMinuteMs, sampleOf(12.6f, NAN, NAN));
  CHECK(sameChange(rig.watch.owedNow(), Change()));
  rig.after(kMinuteMs, sampleOf(NAN, 0.2f, 0.0f));
  CHECK(sameChange(rig.watch.owedNow(), Change()));
  rig.nowMs += kMinuteMs;
  rig.watch.tried(rig.nowMs);
  CHECK(sameChange(rig.watch.owedNow(), Change()));
  // Still owed all the while, as it was.
  CHECK(sameChange(rig.watch.owed(), owed) && rig.watch.darkSec() == 26 * kHourSec);
  // A poll with the charge current alone counts: told, with the hours of now (the three tries
  // and this poll's own minute).
  rig.after(kMinuteMs, sampleOf(12.6f, NAN, 0.0f));
  const Change told = rig.watch.owedNow();
  CHECK(told.event == EVENT_DARK && told.darkSec == 26 * kHourSec + 4 * 60);
  rig.watch.said();
  CHECK(nothingOwed(rig.watch));

  // A restart from a copy that owes it: before any try, owedNow() gives it as the copy has it;
  // a first poll that is passed over does not tell it, and one with the panel's voltage alone
  // does.
  Rig owing;
  owing.start(kNight);
  owing.run(kDead, 26 * 60);
  JsonDocument doc;
  writeState(owing.watch, doc.to<JsonObject>());
  Watch restarted;
  CHECK(readState(doc.as<JsonObjectConst>(), &restarted));
  CHECK(sameChange(restarted.owedNow(), owing.watch.owedNow()));
  restarted.addPoll(5000UL, sampleOf(12.6f, NAN, NAN));
  CHECK(sameChange(restarted.owedNow(), Change()));
  restarted.addPoll(65000UL, sampleOf(12.6f, 0.2f, NAN));
  CHECK(restarted.owedNow().event == EVENT_DARK && restarted.owedNow().darkSec == 26 * kHourSec);
  // ... also when the restart comes in the middle: the watch the copy is read into knew of no
  // try, whatever the one before it knew.
  restarted.addPoll(125000UL, sampleOf(12.6f, NAN, NAN));
  CHECK(sameChange(restarted.owedNow(), Change()));
  CHECK(readState(doc.as<JsonObjectConst>(), &restarted));
  CHECK(sameChange(restarted.owedNow(), owing.watch.owedNow()));

  // The sun's return, owed: told at a try that gave nothing as well.
  Rig back;
  back.start(kNight);
  back.run(kDead, 26 * 60);
  back.watch.said();
  back.run(kSun, 11);
  CHECK(back.back == 1 && back.watch.owed().event == EVENT_BACK);
  const Change returned = back.watch.owedNow();
  back.after(kMinuteMs, sampleOf(13.6f, NAN, NAN));
  CHECK(sameChange(back.watch.owedNow(), returned));
  back.nowMs += kMinuteMs;
  back.watch.tried(back.nowMs);
  CHECK(sameChange(back.watch.owedNow(), returned));
}

// An alarm that is told late (the client had no memory for its note when it fell due) tells of
// all the time until its telling (Watch::owedNow()). Its note carries the time of its making,
// and of two words of the alarm the server keeps the later one: with the hours of the event,
// its count would go back behind what a daily report said in between. And with the hours of
// the telling beside the figures of the event alone, its text would say of hours in which the
// panel showed sun that there was none.
static void testAlarmToldLate() {
  const Sample kBurst = sampleOf(13.6f, 19.5f, 2.4f);
  // Three minutes of sun in bursts on the first day. At the poll of the event, what is told
  // is what is owed.
  Rig rig;
  rig.start(kNight);
  rig.run(kDead, 12 * 60);
  rig.run(kSun, 3);
  rig.run(kDead, 14 * 60 - 3);
  CHECK(rig.dark == 1 && rig.watch.owed().event == EVENT_DARK && rig.watch.owed().darkSec == 26 * kHourSec);
  CHECK(sameChange(rig.watch.owedNow(), rig.watch.owed()));
  // Five hours on, with two more minutes of sun on the way, at a higher voltage: what is owed
  // is as it was, and what is told is of all 31 hours: their five minutes of sun in bursts, and
  // the highest voltage of them.
  rig.run(kDead, 60);
  rig.run(kBurst, 2);
  rig.run(kDead, 4 * 60 - 2);
  CHECK(rig.events() == 1 && rig.watch.darkSec() == 31 * kHourSec);
  const State stateBefore = rig.watch.state();
  const Change owedBefore = rig.watch.owed();
  const Change told = rig.watch.owedNow();
  CHECK(told.event == EVENT_DARK && told.darkSec == 31 * kHourSec);
  CHECK(told.sunSec == 5 * 60 && near(told.panelMaxV, 19.5, 1e-4));
  // Asking changes nothing in the watch.
  CHECK(sameState(rig.watch.state(), stateBefore));
  CHECK(sameChange(rig.watch.owed(), owedBefore) && owedBefore.darkSec == 26 * kHourSec);
  CHECK(owedBefore.sunSec == 3 * 60 && near(owedBefore.panelMaxV, 18.5, 1e-4));
  CHECK(stateBefore.windowSunSec == 2 * 60 && near(stateBefore.windowMaxV, 19.5, 1e-4));
  CHECK(sameChange(rig.watch.owedNow(), told));
  // The server had a daily report three hours after the event, which said 29 hours. The note
  // that is made two hours after that says 31, and stands. With the hours of the event the
  // count would have gone back to 26, and the text would have said so.
  ClientPanel panel = clearWeek();
  CHECK(addDay(panel, 7, 3, 1440, 29) == 0);
  CHECK(panel.darkHours == 29 && panel.saidAt == dayEnd(7));
  {
    JsonDocument note;
    CHECK(writeAlert(told, note.to<JsonObject>()));
    CHECK(strcmp(note["alert"] | "", ALERT_DARK) == 0 && note["h"].as<int>() == 31 && note["sunM"].as<int>() == 5);
    CHECK(near(note["avMax"].as<double>(), 19.5, 1e-6));
    Alert alert;
    CHECK(readAlert(note.as<JsonObjectConst>(), &alert));
    CHECK(panel.say(dayEnd(7) + 2 * kHourSec, alert.hours));
    CHECK(panel.darkHours == 31 && panel.status() == STATUS_NO_SUN);
    char text[SMS_TEXT_MAX];
    describeAlert(alert, "Silas", 12.1f, 0.2f, text, sizeof(text));
    CHECK_TEXT(text, "Silas: no steady sun on the solar panel for 31 h, only 5 min in bursts (battery 12.1V). "
                     "Look for a loose or corroded connection.");
    JsonDocument asOwed;
    CHECK(writeAlert(owedBefore, asOwed.to<JsonObject>()));
    CHECK(asOwed["h"].as<int>() == 26 && asOwed["sunM"].as<int>() == 3);
  }
  // Told. What the panel showed since the event went with the telling, and is not kept for
  // the repeat. That one comes a day after the alarm fell due, not a day after its telling,
  // and tells of the 19 hours since the telling: no sun in them, and 0.2 V.
  rig.watch.said();
  CHECK(nothingOwed(rig.watch) && sameChange(rig.watch.owedNow(), Change()));
  CHECK(rig.watch.state().windowSunSec == 0 && rig.watch.state().windowMaxV == 0.0f);
  CHECK(rig.watch.state().sinceAlertSec == 5 * kHourSec && rig.watch.darkSec() == 31 * kHourSec && rig.watch.alert());
  rig.run(kDead, 19 * 60 - 1);
  CHECK(rig.events() == 1);
  rig.run(kDead, 1);
  CHECK(rig.stillDark == 1 && rig.last.darkSec == 50 * kHourSec);
  CHECK(rig.last.sunSec == 0 && near(rig.last.panelMaxV, 0.2, 1e-4));
  CHECK(sameChange(rig.watch.owedNow(), rig.watch.owed()));
  // A repeat that is told late tells of all the time until its telling as well: a minute of
  // sun at 17.5 V came half an hour after it fell due.
  rig.run(kDead, 30);
  rig.run(sampleOf(13.6f, 17.5f, 1.0f), 1);
  rig.run(kDead, 59);
  CHECK(rig.watch.owed().event == EVENT_STILL_DARK && rig.watch.owed().darkSec == 50 * kHourSec);
  CHECK(rig.watch.owed().sunSec == 0 && near(rig.watch.owed().panelMaxV, 0.2, 1e-4));
  CHECK(rig.watch.owedNow().event == EVENT_STILL_DARK && rig.watch.owedNow().darkSec == 51 * kHourSec + 1800);
  CHECK(rig.watch.owedNow().sunSec == 60 && near(rig.watch.owedNow().panelMaxV, 17.5, 1e-4));
  {
    JsonDocument note;
    CHECK(writeAlert(rig.watch.owedNow(), note.to<JsonObject>()));
    CHECK(note["h"].as<int>() == 51 && note["sunM"].as<int>() == 1 && near(note["avMax"].as<double>(), 17.5, 1e-6));
  }
  // The next repeat is a day after this one fell due, and has nothing of that minute.
  rig.watch.said();
  rig.run(kDead, 22 * 60 + 30 - 1);
  CHECK(rig.stillDark == 1);
  rig.run(kDead, 1);
  CHECK(rig.stillDark == 2 && rig.last.darkSec == 74 * kHourSec);
  CHECK(rig.last.sunSec == 0 && near(rig.last.panelMaxV, 0.2, 1e-4));

  // What this is for. An alarm without any sun before it fell due, and three minutes of it in
  // the five hours until its telling: at the event its text says "no sun" and 0.2 V, which is
  // true of the 26 hours. Told at 31 hours it tells of the bursts, where the figures of the
  // event beside the hours of the telling would have said "no sun ... for 31 h: it read 0.2V
  // at most" of hours with 19.5 V in them, and sent someone to the fuse.
  Rig clear;
  clear.start(kNight);
  clear.run(kDead, 26 * 60);
  CHECK(clear.dark == 1 && clear.watch.owed().sunSec == 0 && near(clear.watch.owed().panelMaxV, 0.2, 1e-4));
  {
    JsonDocument note;
    CHECK(writeAlert(clear.watch.owedNow(), note.to<JsonObject>()));
    CHECK(note["sunM"].isNull());
    Alert alert;
    CHECK(readAlert(note.as<JsonObjectConst>(), &alert));
    char text[SMS_TEXT_MAX];
    describeAlert(alert, "Silas", 12.1f, 0.2f, text, sizeof(text));
    CHECK_TEXT(text, "Silas: no sun on the solar panel for 26 h: it read 0.2V at most (battery 12.1V). "
                     "Check its fuse, breaker and cable.");
  }
  clear.run(kDead, 60);
  clear.run(kBurst, 3);
  clear.run(kDead, 4 * 60 - 3);
  CHECK(clear.events() == 1 && clear.watch.owed().sunSec == 0);
  {
    JsonDocument note;
    CHECK(writeAlert(clear.watch.owedNow(), note.to<JsonObject>()));
    CHECK(note["h"].as<int>() == 31 && note["sunM"].as<int>() == 3 && near(note["avMax"].as<double>(), 19.5, 1e-6));
    Alert alert;
    CHECK(readAlert(note.as<JsonObjectConst>(), &alert));
    char text[SMS_TEXT_MAX];
    describeAlert(alert, "Silas", 12.1f, 0.2f, text, sizeof(text));
    CHECK_TEXT(text, "Silas: no steady sun on the solar panel for 31 h, only 3 min in bursts (battery 12.1V). "
                     "Look for a loose or corroded connection.");
  }
  // A single poll with sun that stands for no time (the first after the polls stopped) is told
  // too: a second of sun, which the note gives as a minute.
  Rig once;
  once.start(kNight);
  once.run(kDead, 26 * 60);
  once.run(kDead, 30);
  once.watch.pollsStopped();
  once.after(5 * kMinuteMs, kBurst);
  once.run(kDead, 30);
  CHECK(once.events() == 1 && once.watch.owedNow().sunSec == 1 && near(once.watch.owedNow().panelMaxV, 19.5, 1e-4));
  {
    JsonDocument note;
    CHECK(writeAlert(once.watch.owedNow(), note.to<JsonObject>()));
    CHECK(note["h"].as<int>() == 27 && note["sunM"].as<int>() == 1);
  }

  // An alarm that its repeat joined, told half a day after that with two more minutes of sun
  // on the way: 62 hours, with the bursts of its first day and of the last half. (What is owed
  // has the hours and the figures of the joining.)
  Rig joined;
  joined.start(kNight);
  joined.run(kDead, 12 * 60);
  joined.run(kSun, 3);
  joined.run(kDead, (14 + 24) * 60 - 3);
  CHECK(joined.dark == 1 && joined.stillDark == 1);
  CHECK(joined.watch.owed().event == EVENT_DARK && joined.watch.owed().darkSec == 50 * kHourSec);
  CHECK(sameChange(joined.watch.owedNow(), joined.watch.owed()));
  joined.run(kDead, 6 * 60);
  joined.run(kBurst, 2);
  joined.run(kDead, 6 * 60 - 2);
  CHECK(joined.events() == 2);
  CHECK(joined.watch.owed().event == EVENT_DARK && joined.watch.owed().darkSec == 50 * kHourSec);
  CHECK(joined.watch.owed().sunSec == 3 * 60 && near(joined.watch.owed().panelMaxV, 18.5, 1e-4));
  CHECK(joined.watch.owedNow().event == EVENT_DARK && joined.watch.owedNow().darkSec == 62 * kHourSec);
  CHECK(joined.watch.owedNow().sunSec == 5 * 60 && near(joined.watch.owedNow().panelMaxV, 19.5, 1e-4));
  {
    // A daily report six hours after the joining said 56 hours; the note says 62.
    ClientPanel server = clearWeek();
    CHECK(addDay(server, 7, 0, 1440, 56) == 0);
    JsonDocument note;
    CHECK(writeAlert(joined.watch.owedNow(), note.to<JsonObject>()));
    Alert alert;
    CHECK(readAlert(note.as<JsonObjectConst>(), &alert));
    CHECK(alert.hours == 62 && alert.sunMin == 5);
    CHECK(server.say(dayEnd(7) + 6 * kHourSec, alert.hours));
    CHECK(server.darkHours == 62);
  }

  // The flash copy keeps what is owed, with the hours it fell due with ("evD") and its figures,
  // beside the time without steady sun ("dark") and what the panel showed since the event
  // ("dSun", "dV"): the watch that reads it tells what the one that wrote it would have.
  JsonDocument doc;
  writeState(joined.watch, doc.to<JsonObject>());
  CHECK(doc["evD"].as<uint32_t>() == 50 * kHourSec && doc["dark"].as<uint32_t>() == 62 * kHourSec);
  CHECK(doc["evS"].as<uint32_t>() == 3 * 60 && doc["dSun"].as<uint32_t>() == 2 * 60);
  Rig restarted(7UL);
  CHECK(readState(doc.as<JsonObjectConst>(), &restarted.watch));
  CHECK(sameChange(restarted.watch.owedNow(), joined.watch.owedNow()));
  restarted.start(kDead);
  restarted.run(kDead, 60);
  CHECK(restarted.watch.owed().darkSec == 50 * kHourSec && restarted.watch.owedNow().darkSec == 63 * kHourSec);
  CHECK(restarted.watch.owedNow().sunSec == 5 * 60 && near(restarted.watch.owedNow().panelMaxV, 19.5, 1e-4));
  // A restart can bring an older copy back, written at the event (here, when the repeat joined
  // the alarm) and before the alarm was told. The second telling is then from that copy and
  // what the polls since the restart add (none here): the first said 62 hours, the second says
  // 50, with the copy's three minutes.
  Rig copyAtEvent;
  copyAtEvent.start(kNight);
  copyAtEvent.run(kDead, 12 * 60);
  copyAtEvent.run(kSun, 3);
  copyAtEvent.run(kDead, (14 + 24) * 60 - 3);
  JsonDocument early;
  writeState(copyAtEvent.watch, early.to<JsonObject>());
  Watch second;
  CHECK(readState(early.as<JsonObjectConst>(), &second));
  CHECK(second.owedNow().event == EVENT_DARK && second.owedNow().darkSec == 50 * kHourSec);
  CHECK(second.owedNow().sunSec == 3 * 60 && near(second.owedNow().panelMaxV, 18.5, 1e-4));

  // The sun's return is told as it is owed, however late: its hours are those of the time that
  // it ended, and the watch counts none while the sun is steady, or a new time since.
  Rig back;
  back.start(kNight);
  back.run(kDead, 30 * 60);
  CHECK(back.dark == 1);
  back.watch.said();
  back.run(kSun, 11);
  CHECK(back.back == 1 && back.watch.owed().event == EVENT_BACK);
  const Change returned = back.watch.owed();
  CHECK(returned.darkSec == 30 * kHourSec + 660);
  back.run(kSun, 300);
  CHECK(back.watch.darkSec() == 0 && sameChange(back.watch.owedNow(), returned));
  // Five hours without steady sun follow, with two minutes of it in bursts in the fourth: they
  // belong to the new time, and the return has nothing of them, in what is told or in what its
  // telling leaves behind. The alarm that comes of the new time tells them.
  back.run(kDead, 3 * 60);
  back.run(kBurst, 2);
  back.run(kDead, 2 * 60 - 2);
  CHECK(back.watch.darkSec() == 5 * kHourSec && sameChange(back.watch.owedNow(), returned));
  CHECK(back.watch.state().windowSunSec == 2 * 60 && near(back.watch.state().windowMaxV, 19.5, 1e-4));
  back.watch.said();
  CHECK(nothingOwed(back.watch));
  CHECK(back.watch.state().windowSunSec == 2 * 60 && near(back.watch.state().windowMaxV, 19.5, 1e-4));
  back.run(kDead, 21 * 60);
  CHECK(back.dark == 2 && back.last.darkSec == 26 * kHourSec);
  CHECK(back.last.sunSec == 2 * 60 && near(back.last.panelMaxV, 19.5, 1e-4));
  // Also where a flash copy holds a return of fewer hours than the watch counts now (no watch
  // makes one, as a return is owed for 26 hours or more, and gives way to the alarm that the
  // next 26 bring), and whatever the copy's window holds.
  State crafted;
  memset(&crafted, 0, sizeof(crafted));
  crafted.darkSec = 2 * kHourSec;
  crafted.windowSunSec = 300;
  crafted.windowMaxV = 16.0f;
  crafted.owed.event = EVENT_BACK;
  crafted.owed.darkSec = kHourSec;
  Watch odd;
  odd.restore(crafted);
  CHECK(sameChange(odd.owedNow(), crafted.owed));
  odd.said();
  CHECK(odd.state().windowSunSec == 300 && odd.state().windowMaxV == 16.0f && nothingOwed(odd));
  // With nothing owed, said() changes nothing.
  odd.said();
  CHECK(odd.state().windowSunSec == 300 && odd.state().windowMaxV == 16.0f && odd.darkSec() == 2 * kHourSec);
  // Never fewer hours than the alarm fell due with, whatever a flash copy held of the time.
  memset(&crafted, 0, sizeof(crafted));
  crafted.alert = true;
  crafted.darkSec = 28 * kHourSec;
  crafted.owed.event = EVENT_DARK;
  crafted.owed.darkSec = 30 * kHourSec;
  crafted.owed.sunSec = 120;
  crafted.owed.panelMaxV = 14.0f;
  odd.restore(crafted);
  CHECK(sameChange(odd.owedNow(), crafted.owed));
  crafted.darkSec = 30 * kHourSec + 1;
  odd.restore(crafted);
  CHECK(odd.owedNow().darkSec == 30 * kHourSec + 1 && odd.owedNow().sunSec == 120);
  CHECK(odd.owedNow().event == EVENT_DARK && near(odd.owedNow().panelMaxV, 14.0, 1e-6));
  // What the window holds is told with it: the higher of the two voltages, either way round,
  // and the sun of both, never more than the hours that are told, also where the two are more
  // than a number holds.
  crafted.windowSunSec = 60;
  crafted.windowMaxV = 9.0f;
  odd.restore(crafted);
  CHECK(odd.owedNow().sunSec == 180 && near(odd.owedNow().panelMaxV, 14.0, 1e-6));
  crafted.windowMaxV = 16.5f;
  odd.restore(crafted);
  CHECK(odd.owedNow().sunSec == 180 && near(odd.owedNow().panelMaxV, 16.5, 1e-6));
  crafted.owed.sunSec = 30 * kHourSec - 10;
  crafted.windowSunSec = 100;
  odd.restore(crafted);
  CHECK(odd.owedNow().sunSec == 30 * kHourSec + 1);
  crafted.darkSec = 28 * kHourSec;  // the hours that are told are then the event's
  crafted.windowSunSec = 28 * kHourSec;
  odd.restore(crafted);
  CHECK(odd.owedNow().darkSec == 30 * kHourSec && odd.owedNow().sunSec == 30 * kHourSec);
  crafted.darkSec = 0xFFFFFFFFUL;
  crafted.owed.darkSec = 0xFFFFFFF0UL;
  crafted.owed.sunSec = 0xFFFFFFF0UL;
  crafted.windowSunSec = 0x20;
  odd.restore(crafted);
  CHECK(odd.owedNow().darkSec == 0xFFFFFFFFUL && odd.owedNow().sunSec == 0xFFFFFFFFUL);
  crafted.owed.sunSec = 0x7FFFFFFFUL;
  crafted.windowSunSec = 0x7FFFFFFFUL;
  odd.restore(crafted);
  CHECK(odd.owedNow().sunSec == 0xFFFFFFFEUL);
  // The telling starts the window over, for a repeat as for an alarm, and leaves the rest.
  crafted.owed.event = EVENT_STILL_DARK;
  crafted.sinceAlertSec = 777;
  odd.restore(crafted);
  odd.said();
  CHECK(odd.state().windowSunSec == 0 && odd.state().windowMaxV == 0.0f && nothingOwed(odd));
  CHECK(odd.state().sinceAlertSec == 777 && odd.darkSec() == 0xFFFFFFFFUL && odd.alert());
  // It is the telling of an alarm or a repeat that does so, not the alarm being on: with nothing
  // owed, said() leaves what the panel showed since the last telling, which is the next repeat's.
  crafted.owed = Change();
  crafted.windowSunSec = 240;
  crafted.windowMaxV = 15.5f;
  odd.restore(crafted);
  CHECK(odd.alert() && nothingOwed(odd));
  odd.said();
  CHECK(odd.state().windowSunSec == 240 && odd.state().windowMaxV == 15.5f && nothingOwed(odd));
  CHECK(odd.state().sinceAlertSec == 777 && odd.darkSec() == 0xFFFFFFFFUL && odd.alert());
  // With nothing owed there is nothing to tell, whatever the watch counts.
  Rig quiet;
  quiet.start(kNight);
  quiet.run(kDead, 5 * 60);
  CHECK(quiet.watch.darkSec() == 5 * kHourSec && nothingOwed(quiet.watch));
  CHECK(sameChange(quiet.watch.owedNow(), Change()));

  // An alarm that is still owed is not told while the sun is on: the run may turn steady, and
  // then the sun's return is what there is to say. Here the client can make its note again at
  // the first poll of the sun's return, 30 hours in. Told there, the alarm would say "only 1
  // min in bursts" and send someone to look for a loose connection, ten minutes before the
  // return's note. Nothing is told at that poll or at the nine after it, and the alarm stays
  // owed as it fell due. The eleventh poll makes the sun steady: the return takes the alarm's
  // place, with nothing of it.
  Rig coming;
  coming.start(kNight);
  coming.run(kDead, 30 * 60);
  CHECK(coming.dark == 1 && coming.watch.owedNow().event == EVENT_DARK);
  CHECK(coming.watch.owedNow().darkSec == 30 * kHourSec && coming.watch.owedNow().sunSec == 0);
  const Change fellDue = coming.watch.owed();
  CHECK(fellDue.event == EVENT_DARK && fellDue.darkSec == 26 * kHourSec);
  for (uint32_t minute = 1; minute <= 10; ++minute) {
    coming.run(kSun, 1);
    CHECK(coming.events() == 1 && sameChange(coming.watch.owedNow(), Change()));
    CHECK(sameChange(coming.watch.owed(), fellDue) && coming.watch.alert());
    CHECK(coming.watch.state().windowSunSec == minute * 60 && coming.watch.darkSec() == 30 * kHourSec + minute * 60);
  }
  coming.run(kSun, 1);
  CHECK(coming.back == 1 && coming.watch.owed().event == EVENT_BACK && !coming.watch.alert());
  CHECK(sameChange(coming.watch.owedNow(), coming.watch.owed()));
  CHECK(coming.watch.owedNow().darkSec == 30 * kHourSec + 660 && coming.watch.owedNow().sunSec == 0);
  CHECK(coming.watch.state().windowSunSec == 0 && coming.watch.state().windowMaxV == 0.0f);
  {
    JsonDocument note;
    CHECK(writeAlert(coming.watch.owedNow(), note.to<JsonObject>()));
    CHECK(strcmp(note["alert"] | "", ALERT_OK) == 0 && note["h"].as<int>() == 30 && note["sunM"].isNull());
  }
  coming.watch.said();
  CHECK(nothingOwed(coming.watch));

  // When the run breaks off, the next poll without sun tells the alarm, with the run's sun as
  // the burst that it was: five minutes at 19.5 V, told 30 hours and 6 minutes in.
  Rig broken;
  broken.start(kNight);
  broken.run(kDead, 30 * 60);
  broken.run(kBurst, 5);
  CHECK(broken.events() == 1 && sameChange(broken.watch.owedNow(), Change()));
  CHECK(broken.watch.owed().event == EVENT_DARK && broken.watch.owed().darkSec == 26 * kHourSec);
  CHECK(broken.watch.owed().sunSec == 0 && near(broken.watch.owed().panelMaxV, 0.2, 1e-4));
  broken.run(kDead, 1);
  CHECK(broken.events() == 1);
  const Change burst = broken.watch.owedNow();
  CHECK(burst.event == EVENT_DARK && burst.darkSec == 30 * kHourSec + 360);
  CHECK(burst.sunSec == 5 * 60 && near(burst.panelMaxV, 19.5, 1e-4));
  {
    JsonDocument note;
    CHECK(writeAlert(burst, note.to<JsonObject>()));
    CHECK(note["h"].as<int>() == 30 && note["sunM"].as<int>() == 5 && near(note["avMax"].as<double>(), 19.5, 1e-6));
    Alert alert;
    CHECK(readAlert(note.as<JsonObjectConst>(), &alert));
    char text[SMS_TEXT_MAX];
    describeAlert(alert, "Silas", 12.1f, 0.2f, text, sizeof(text));
    CHECK_TEXT(text, "Silas: no steady sun on the solar panel for 30 h, only 5 min in bursts (battery 12.1V). "
                     "Look for a loose or corroded connection.");
  }
  broken.watch.said();
  CHECK(nothingOwed(broken.watch) && broken.watch.state().windowSunSec == 0);

  // Whether the sun is on goes by the last poll that counted. The day's end leaves it as it is
  // (the run starts over there, and the sun is on all the same), and so do polls that stop
  // and a poll that is passed over. A poll that counts with one reading shows what that one
  // shows. And a poll that is passed over shows nothing, whatever it read: it holds the alarm
  // back itself, as the panel's state at it is not known, until a poll counts again.
  Rig held;
  held.start(kNight);
  held.run(kDead, 30 * 60);
  held.run(kSun, 2);
  CHECK(sameChange(held.watch.owedNow(), Change()));
  held.watch.finishDay(held.nowMs);
  CHECK(sameChange(held.watch.owedNow(), Change()) && held.watch.owed().event == EVENT_DARK);
  held.watch.pollsStopped();
  CHECK(sameChange(held.watch.owedNow(), Change()));
  held.run(sampleOf(NAN, 0.2f, 0.0f), 1);
  CHECK(sameChange(held.watch.owedNow(), Change()) && held.watch.owed().event == EVENT_DARK);
  // A client passes on no poll without the battery's voltage. The one it does pass on that the
  // watch passes over has that voltage and neither reading, and comes, as every poll of a
  // client does, after the client has said how far apart its polls come. Neither of the two
  // shows anything.
  held.watch.setPollInterval(kMinuteMs);
  CHECK(sameChange(held.watch.owedNow(), Change()));
  held.run(sampleOf(13.6f, NAN, NAN), 1);
  CHECK(sameChange(held.watch.owedNow(), Change()) && held.watch.owed().event == EVENT_DARK);
  // Nor does another spacing, which the client names when its power state changes, and says
  // nothing of a stop with it: the alarm waits through the change, and through a poll that is
  // passed over after it, which is the order of a client's calls. (The stop above is still the
  // last that this watch heard of its polls. The case `running` below has the same without a
  // stop, which is how a client's power state changes.)
  held.watch.setPollInterval(300000UL);
  CHECK(sameChange(held.watch.owedNow(), Change()));
  held.run(sampleOf(13.6f, NAN, NAN), 1);
  CHECK(sameChange(held.watch.owedNow(), Change()) && held.watch.owed().event == EVENT_DARK);
  held.watch.setPollInterval(kMinuteMs);
  CHECK(sameChange(held.watch.owedNow(), Change()));
  held.run(kDead, 1);  // the first poll after the stop: it stands for no time
  CHECK(held.watch.owedNow().event == EVENT_DARK && held.watch.owedNow().darkSec == 30 * kHourSec + 120);
  CHECK(held.watch.owedNow().sunSec == 2 * 60 && near(held.watch.owedNow().panelMaxV, 18.5, 1e-4));
  held.run(sampleOf(NAN, 18.5f, 2.4f), 1);
  CHECK(sameChange(held.watch.owedNow(), Change()) && held.watch.owed().event == EVENT_DARK);
  CHECK(held.watch.state().windowSunSec == 2 * 60);  // ... and adds no sun
  held.run(sampleOf(13.6f, NAN, 2.4f), 1);
  CHECK(sameChange(held.watch.owedNow(), Change()));
  // (That poll stood for the two minutes since the last one that counted.)
  held.run(sampleOf(12.6f, 0.2f, NAN), 1);
  CHECK(held.watch.owedNow().event == EVENT_DARK && held.watch.owedNow().sunSec == 4 * 60);
  CHECK(held.events() == 1);

  // The same with the polls running, as they are when a client's power state changes: no stop
  // comes before the other spacing. The alarm waits through the change, and through the poll
  // that the watch passes over after it, which is where a client asks what there is to tell;
  // and so it does when the spacing changes back.
  Rig running;
  running.start(kNight);
  for (int poll = 0; poll < 30 * 60; ++poll) {
    running.watch.setPollInterval(kMinuteMs);
    running.after(kMinuteMs, kDead);
  }
  for (int poll = 0; poll < 2; ++poll) {
    running.watch.setPollInterval(kMinuteMs);
    running.after(kMinuteMs, kSun);
  }
  CHECK(sameChange(running.watch.owedNow(), Change()) && running.watch.owed().event == EVENT_DARK);
  running.watch.setPollInterval(300000UL);
  CHECK(sameChange(running.watch.owedNow(), Change()));
  running.after(300000UL, sampleOf(13.6f, NAN, NAN));
  CHECK(sameChange(running.watch.owedNow(), Change()) && running.watch.owed().event == EVENT_DARK);
  running.watch.setPollInterval(kMinuteMs);
  CHECK(sameChange(running.watch.owedNow(), Change()));
  running.after(kMinuteMs, sampleOf(13.6f, NAN, NAN));
  CHECK(sameChange(running.watch.owedNow(), Change()) && running.watch.owed().event == EVENT_DARK);
  // The poll without sun that ends the wait stands for the seven minutes since the last poll
  // that counted. Before it the client names its spacing, as before every poll: it is the one
  // that the watch has already, and that ends no wait either.
  running.watch.setPollInterval(kMinuteMs);
  CHECK(sameChange(running.watch.owedNow(), Change()));
  running.after(kMinuteMs, kDead);
  CHECK(running.watch.owedNow().event == EVENT_DARK && running.watch.owedNow().darkSec == 30 * kHourSec + 120 + 420);
  CHECK(running.watch.owedNow().sunSec == 2 * 60 && near(running.watch.owedNow().panelMaxV, 18.5, 1e-4));
  CHECK(running.events() == 1);

  // A poll that is passed over shows nothing however late it comes. After an hour without
  // polls the alarm waits on through one of each kind: the last poll that counted showed sun.
  // The good poll after them is the first after the gap all the same. It stands for no time,
  // and as it shows no sun it is where the alarm is told, with the two minutes of sun.
  Rig lapse;
  lapse.start(kNight);
  lapse.run(kDead, 26 * 60);
  lapse.run(kSun, 2);
  CHECK(lapse.dark == 1 && sameChange(lapse.watch.owedNow(), Change()));
  lapse.after(60 * kMinuteMs, sampleOf(13.6f, NAN, NAN));
  CHECK(sameChange(lapse.watch.owedNow(), Change()) && lapse.watch.owed().event == EVENT_DARK);
  lapse.after(kMinuteMs, sampleOf(NAN, 0.2f, 0.0f));
  CHECK(sameChange(lapse.watch.owedNow(), Change()) && lapse.watch.owed().event == EVENT_DARK);
  const uint32_t seenInLapse = lapse.watch.today().seenSec;
  lapse.after(kMinuteMs, kDead);
  CHECK(lapse.watch.today().seenSec == seenInLapse);
  CHECK(lapse.watch.owedNow().event == EVENT_DARK && lapse.watch.owedNow().darkSec == 26 * kHourSec + 120);
  CHECK(lapse.watch.owedNow().sunSec == 2 * 60 && near(lapse.watch.owedNow().panelMaxV, 18.5, 1e-4));
  CHECK(lapse.events() == 1);

  // Another spacing makes no alarm wait that no sun holds back: a client names the spacing
  // before a poll, and the alarm is what there is to tell after the change as before it. The
  // poll that the watch then passes over holds it back, as any such poll does, through the
  // next change too; the poll after it, which counts, tells it.
  Rig named;
  named.start(kNight);
  for (int poll = 0; poll < 26 * 60; ++poll) {
    named.watch.setPollInterval(kMinuteMs);
    named.after(kMinuteMs, kDead);
  }
  CHECK(named.dark == 1 && named.watch.owedNow().event == EVENT_DARK);
  named.watch.setPollInterval(300000UL);
  CHECK(named.watch.owedNow().event == EVENT_DARK);
  named.after(300000UL, sampleOf(13.6f, NAN, NAN));
  CHECK(sameChange(named.watch.owedNow(), Change()) && named.watch.owed().event == EVENT_DARK);
  named.watch.setPollInterval(kMinuteMs);
  CHECK(sameChange(named.watch.owedNow(), Change()));
  named.after(kMinuteMs, kDead);
  CHECK(named.watch.owedNow().event == EVENT_DARK && named.watch.owedNow().darkSec == 26 * kHourSec + 360);

  // After a restart the watch knows of no sun until a poll shows it: what its flash copy owes
  // is told at once, unless the first poll shows sun. That poll stands for no time and counts
  // as a second of sun, which a telling at it would give as "1 min in bursts". Here the copy
  // is the one made when the alarm fell due.
  Rig atEvent;
  atEvent.start(kNight);
  atEvent.run(kDead, 26 * 60);
  CHECK(atEvent.dark == 1);
  JsonDocument eventCopy;
  writeState(atEvent.watch, eventCopy.to<JsonObject>());
  Rig morning(5UL);
  CHECK(readState(eventCopy.as<JsonObjectConst>(), &morning.watch));
  CHECK(morning.watch.owedNow().event == EVENT_DARK && morning.watch.owedNow().darkSec == 26 * kHourSec);
  morning.start(kSun);
  CHECK(morning.events() == 0 && sameChange(morning.watch.owedNow(), Change()));
  CHECK(morning.watch.owed().event == EVENT_DARK && morning.watch.state().windowSunSec == 1);
  // The sun stays: ten minutes on, the return is what is told.
  Rig stays = morning;
  stays.run(kSun, 9);
  CHECK(stays.events() == 0 && sameChange(stays.watch.owedNow(), Change()));
  stays.run(kSun, 1);
  CHECK(stays.back == 1 && stays.watch.owedNow().event == EVENT_BACK);
  CHECK(stays.watch.owedNow().darkSec == 26 * kHourSec + 600);
  // Or it was one reading: the next poll tells the alarm, with that second of sun.
  morning.run(kDead, 1);
  CHECK(morning.events() == 0 && morning.watch.owedNow().event == EVENT_DARK);
  CHECK(morning.watch.owedNow().darkSec == 26 * kHourSec + 60 && morning.watch.owedNow().sunSec == 1);
  CHECK(near(morning.watch.owedNow().panelMaxV, 18.5, 1e-4));

  // restore() forgets what the last poll showed: a watch that is given a flash copy tells what
  // the copy owes, whatever it polled before. A repeat waits for the sun as an alarm does.
  Rig sunny;
  sunny.start(kNight);
  sunny.run(kSun, 3);
  memset(&crafted, 0, sizeof(crafted));
  crafted.alert = true;
  crafted.darkSec = 60 * kHourSec;
  crafted.sinceAlertSec = kHourSec;
  crafted.owed.event = EVENT_STILL_DARK;
  crafted.owed.darkSec = 59 * kHourSec;
  crafted.owed.panelMaxV = 0.2f;
  sunny.watch.restore(crafted);
  CHECK(sunny.watch.owedNow().event == EVENT_STILL_DARK && sunny.watch.owedNow().darkSec == 60 * kHourSec);
  sunny.run(kSun, 1);
  CHECK(sameChange(sunny.watch.owedNow(), Change()) && sameChange(sunny.watch.owed(), crafted.owed));
  sunny.run(kDead, 1);
  CHECK(sunny.watch.owedNow().event == EVENT_STILL_DARK && sunny.watch.owedNow().darkSec == 60 * kHourSec + 60);
  CHECK(sunny.watch.owedNow().sunSec == 1 && near(sunny.watch.owedNow().panelMaxV, 18.5, 1e-4));
}

// What leaves a telling as it is, tried at random. The cases above pin a poll that is passed
// over and a spacing that is named at a time or two each, with an alarm that waits. This goes
// through the rest in short trials. What is owed when a trial starts is an alarm, a repeat, or
// an alarm that a repeat has joined, each of them due at once or waiting behind two polls with
// sun; or the sun's return, with the sun still on or two polls without it later. Then come, in
// any order and at any time, the things that the watch has to leave it alone at: a poll that is
// passed over, of the client's kind (the battery's voltage and neither reading) or without the
// battery's voltage, whatever its other readings would show, within what a poll may stand for
// after the last one that counted or later; the spacing of the polls named with no stop, the
// one that the watch has or another, which leaves a poll the same room or not; polls that
// stop; and the end of a day. After each of these there is to tell what there was, but that
// from a poll that is passed over on, an alarm or a repeat is held back until a poll counts
// (owedNow()); and the state that the watch saves is what it was (the end of a day empties its
// day, and no more).
// Two watches go through every trial. One is given all of it, and the other is not given the
// polls that are passed over. The polls that count after it are the same for both, and so is
// what they give and leave behind. The first of them stands for the time since the last poll
// that counted, by the trial's own account: for none after a stop, or when it comes later than
// a poll may stand for at the spacing named last. At that poll an alarm or a repeat is told
// when the poll shows no sun, with the hours up to it, and with the sun of the two polls as a
// burst where it waited. When the poll shows sun, nothing is told, or the sun's return where
// the poll makes the run of sun steady, which the trial works out for itself as well. A return
// that is owed stays as it is throughout.
// The readings of the polls that are passed over (as wide as the client's reader lets through),
// the spacings (5 s to an hour) and the times (a millisecond to 77.5 hours and a minute) are drawn
// anew in every trial. Half of the trials start five minutes before the clock's end, at 49.7 days.
static void testWhatLeavesATellingAlone() {
  enum { kAlarm, kRepeat, kJoined, kReturn };
  static const Event kOwed[] = {EVENT_DARK, EVENT_STILL_DARK, EVENT_DARK, EVENT_BACK};
  // Sixteen starts: what is owed (four), in its first or its second form (waiting; for the
  // return, two polls without sun after it), and the clock (near its end in the later eight).
  Rig bases[16];
  for (unsigned b = 0; b < 16; ++b) {
    const unsigned kind = b % 8 / 2;
    const bool second = b % 2 == 1;
    // How many minutes the start takes: the later eight end five minutes before the clock's end.
    const uint32_t minutes =
        (kind == kAlarm ? 26U * 60U : (kind == kReturn ? 26U * 60U + 11U : 50U * 60U)) + (second ? 2U : 0U);
    const uint32_t lead = (minutes + 5U) * kMinuteMs;
    Rig rig(b < 8 ? 1000UL : (uint32_t)(0U - lead));
    rig.start(kNight);
    rig.run(kDead, 26 * 60);
    // The alarm was told, and its repeat falls due 24 hours after it; or it was not, and the
    // repeat joins it.
    if (kind == kRepeat) rig.watch.said();
    if (kind == kRepeat || kind == kJoined) rig.run(kDead, 24 * 60);
    if (kind == kReturn) {
      // The alarm was told, and the eleventh poll with sun makes it steady.
      rig.watch.said();
      rig.run(kSun, 11);
    }
    if (second) rig.run(kind == kReturn ? kDead : kSun, 2);
    CHECK(rig.nowMs == (b < 8 ? 1000UL + minutes * kMinuteMs : (uint32_t)(0U - 5U * kMinuteMs)));
    CHECK(rig.dark == 1 && rig.stillDark == (kind == kRepeat || kind == kJoined ? 1u : 0u) &&
          rig.back == (kind == kReturn ? 1u : 0u));
    CHECK(rig.watch.owed().event == kOwed[kind] && rig.watch.alert() == (kind != kReturn));
    CHECK(rig.watch.owedNow().event == (kind != kReturn && second ? EVENT_NONE : kOwed[kind]));
    bases[b] = rig;
  }
  // What the trials met, by what was owed (eight). Polls passed over: of the client's kind
  // within what a poll may stand for, and later than that or after a stop; without the battery's
  // voltage, the same two. The spacing named again, another with the same room, another with
  // other room. A stop. The end of a day.
  enum { kCases = 9 };
  unsigned met[8][kCases];
  memset(met, 0, sizeof(met));
  // And what the first poll that counted came to: an alarm or a repeat told, one held back,
  // steady sun; a return that stayed owed.
  unsigned first[8][4];
  memset(first, 0, sizeof(first));
  unsigned stoodForNone = 0, stoodForTime = 0;
  // First polls that counted after a day's end and stood in the new day for less than their time.
  unsigned splitByReport = 0;
  unsigned passedOverTheEnd = 0, countedOverTheEnd = 0, timeOverTheEnd = 0;  // after the clock started over
  static const float kNoNumber[] = {NAN, INFINITY, -INFINITY};
  uint32_t x = 990274311UL;
  const auto pick = [&x](uint32_t n) -> uint32_t {
    x = x * 1664525UL + 1013904223UL;
    return (x >> 10) % n;
  };
  // How long after what came before it a poll comes: within a minute, or within the 15 minutes
  // that a poll may stand for at the least (three times in eight each); past them, up to twice
  // as long; or half an hour to 5.5 hours and, one time in eleven, up to 77.5 hours and a minute.
  const auto waitOf = [&pick]() -> uint32_t {
    const uint32_t span = pick(8);
    if (span < 3) return 1UL + pick(60000UL);
    if (span < 6) return 60000UL + pick(840001UL);
    if (span == 6) return 900001UL + pick(900000UL);
    const uint32_t r = pick(331UL);  // from 300 on, 144 minutes to a step
    return (r < 300 ? 30UL + r : 330UL + (r - 300UL) * 144UL) * 60000UL + pick(60000UL);
  };
  const unsigned kTrials = 48000;
  for (unsigned trial = 0; trial < kTrials; ++trial) {
    const unsigned b = trial % 16;
    const unsigned st = b % 8;
    const unsigned kind = st / 2;
    const bool waits = kind != kReturn && st % 2 == 1;
    Rig all = bases[b];      // is given everything
    Rig counted = bases[b];  // is not given the polls that are passed over
    const Change toTell = all.watch.owedNow();
    State before = all.watch.state();
    uint32_t spacing = kMinuteMs;   // the polls so far came a minute apart
    uint32_t roomMs = STEP_CAP_MS;  // what a poll may stand for at that spacing
    uint64_t sinceCountedMs = 0;    // since the last poll that counted
    uint64_t reportAfterMs = 0;     // ... until the day last ended, if it did
    bool stopped = false;
    bool dayEnded = false;
    bool passedOver = false;  // the last poll given was passed over
    const unsigned steps = 1 + pick(5);
    for (unsigned step = 0; step < steps; ++step) {
      const unsigned what = pick(9);
      if (what < 5) {
        // A poll that the watch passes over. A client names its spacing before every poll.
        const uint32_t wait = waitOf();
        const bool lacking = pick(2) == 1;
        Sample s;
        if (!lacking) {
          // The client's kind: a battery of 5 to 40 V, as its reader takes it, and neither reading.
          const float battery = 5.0f + 0.01f * (float)pick(3501);
          const float volts = kNoNumber[pick(3)];
          const float amps = kNoNumber[pick(3)];
          s = sampleOf(battery, volts, amps);
        } else {
          // Without the battery's voltage: other readings are there or not, up to 80 V and 100 A.
          const float volts = pick(4) == 0 ? kNoNumber[pick(3)] : 0.05f * (float)pick(1601);
          const uint32_t form = pick(8);  // no current twice in eight, one up to 5 A three times
          const float amps = form < 2 ? kNoNumber[pick(3)] : (form < 5 ? 0.01f : 0.2f) * (float)pick(501);
          s = sampleOf(kNoNumber[pick(3)], volts, amps);
        }
        all.watch.setPollInterval(spacing);
        counted.watch.setPollInterval(spacing);
        const Change given = all.after(wait, s);
        counted.nowMs += wait;
        sinceCountedMs += wait;
        CHECK(given.event == EVENT_NONE && given.darkSec == before.darkSec &&
              all.events() == counted.events());
        passedOver = true;
        const bool late = stopped || sinceCountedMs > roomMs;
        ++met[st][(lacking ? 2 : 0) + (late ? 1 : 0)];
        if (b >= 8 && all.nowMs < 0x80000000UL) ++passedOverTheEnd;
      } else if (what < 7) {
        // The spacing named with no stop: the one that the watch has, or another, from 5 s to
        // an hour. Up to 257 s it leaves a poll the 15 minutes (STEP_CAP_MS).
        const uint32_t which = pick(4);
        uint32_t next = spacing;
        if (which == 1 || which == 2) next = 5000UL + pick(295001UL);
        if (which == 3) next = 300001UL + pick(3300000UL);
        const uint64_t longest = (uint64_t)next * 7 / 2;
        const uint32_t nextRoom = longest <= STEP_CAP_MS ? STEP_CAP_MS : (uint32_t)longest;
        ++met[st][next == spacing ? 4 : (nextRoom == roomMs ? 5 : 6)];
        spacing = next;
        roomMs = nextRoom;
        all.watch.setPollInterval(spacing);
        counted.watch.setPollInterval(spacing);
      } else if (what == 7) {
        all.watch.pollsStopped();
        counted.watch.pollsStopped();
        stopped = true;
        ++met[st][7];
      } else {
        // The day ends, for both watches: each gives the day that was and starts an empty one,
        // at the time of the last poll given, which can be later than the last that counted.
        // The first poll that counts after it stands in the new day for the time since then.
        const Day was = all.watch.today();
        const Day a = all.watch.finishDay(all.nowMs);
        const Day c = counted.watch.finishDay(counted.nowMs);
        CHECK(a.seenSec == was.seenSec && a.sunSec == was.sunSec && a.panelMaxV == was.panelMaxV && a.bestW == was.bestW);
        CHECK(c.seenSec == was.seenSec && c.sunSec == was.sunSec && c.panelMaxV == was.panelMaxV && c.bestW == was.bestW);
        memset(&before.day, 0, sizeof(before.day));
        dayEnded = true;
        reportAfterMs = sinceCountedMs;
        ++met[st][8];
      }
      const bool heldBack = passedOver && kind != kReturn;
      CHECK(sameChange(all.watch.owedNow(), heldBack ? Change() : toTell) && sameChange(counted.watch.owedNow(), toTell));
      CHECK(sameState(all.watch.state(), before) && sameState(counted.watch.state(), before));
    }
    // Polls that count, the same for both watches: a first one at any time, then a minute apart.
    const unsigned polls = 1 + pick(14);
    const unsigned weather = pick(3);  // no sun, sun, sun now and then
    for (unsigned k = 0; k < polls; ++k) {
      const uint32_t wait = k == 0 ? waitOf() : kMinuteMs;
      const Sample s = weather == 0 ? kDead : (weather == 1 ? kSun : (pick(3) == 0 ? kSun : kDead));
      const uint32_t seenBefore = all.watch.today().seenSec;
      all.watch.setPollInterval(spacing);
      counted.watch.setPollInterval(spacing);
      const Change a = all.after(wait, s);
      const Change c = counted.after(wait, s);
      CHECK(sameChange(a, c) && all.events() == counted.events());
      CHECK(sameChange(all.watch.owedNow(), counted.watch.owedNow()) && sameChange(all.watch.owed(), counted.watch.owed()));
      CHECK(sameState(all.watch.state(), counted.watch.state()));
      if (kind == kReturn) {
        // A return that is owed stays as it is: only a new alarm takes its place, 26 hours on.
        CHECK(a.event == EVENT_NONE && sameChange(all.watch.owedNow(), toTell));
      }
      if (k > 0) continue;
      sinceCountedMs += wait;
      const bool none = stopped || sinceCountedMs > roomMs;
      const uint32_t sec = none ? 0 : (uint32_t)(sinceCountedMs / 1000U);
      CHECK(all.watch.today().seenSec == seenBefore + (none ? 0 : sec - (uint32_t)(reportAfterMs / 1000U)));
      ++(none ? stoodForNone : stoodForTime);
      if (!none && reportAfterMs >= 1000U) ++splitByReport;
      if (b >= 8 && all.nowMs < 0x80000000UL) {
        ++countedOverTheEnd;
        if (!none) ++timeOverTheEnd;
      }
      const Change tells = all.watch.owedNow();
      if (kind == kReturn) {
        ++first[st][3];
      } else if (!sunOn(s.panelVolts, s.batteryVolts, s.chargeAmps)) {
        // No sun: the alarm or the repeat is told, with all the time until now, and with the
        // sun of the two polls as a burst where it waited.
        CHECK(a.event == EVENT_NONE && tells.event == kOwed[kind] && tells.darkSec == before.darkSec + sec);
        CHECK(tells.sunSec == (waits ? 120u : 0u) && near(tells.panelMaxV, waits ? 18.5 : 0.2, 0.006));
        CHECK(all.watch.state().darkSec == tells.darkSec && all.watch.alert());
        ++first[st][0];
      } else {
        // Sun: no alarm and no repeat is told. The run of sun is steady with this poll when it
        // began ten minutes before it or longer. It began at the first of the two polls with
        // sun before the trial, a minute before the second; and a stop, a gap or the end of a
        // day starts a run over.
        const bool steady = waits && !none && !dayEnded && 60 + sec >= SUN_BACK_SEC;
        if (steady) {
          CHECK(a.event == EVENT_BACK && sameChange(tells, a) && a.darkSec == before.darkSec + sec);
          CHECK(all.watch.state().darkSec == 0 && !all.watch.alert());
          ++first[st][2];
        } else {
          CHECK(a.event == EVENT_NONE && tells.event == EVENT_NONE && all.watch.owed().event == kOwed[kind]);
          ++first[st][1];
        }
      }
    }
  }
  // That the trials came by each case, about twice as often as is asked for: each of the nine
  // with each of the eight things owed, and each outcome of the first poll that counted with
  // each of them that can have it.
  unsigned sums[kCases];
  memset(sums, 0, sizeof(sums));
  unsigned least = 0xFFFFFFFFu;
  for (unsigned st = 0; st < 8; ++st) {
    for (unsigned c = 0; c < kCases; ++c) {
      sums[c] += met[st][c];
      if (met[st][c] < least) least = met[st][c];
    }
  }
  unsigned told = 0, held = 0, steady = 0, kept = 0;
  unsigned leastTold = 0xFFFFFFFFu, leastHeld = 0xFFFFFFFFu, leastSteady = 0xFFFFFFFFu, leastKept = 0xFFFFFFFFu;
  for (unsigned st = 0; st < 8; ++st) {
    told += first[st][0];
    held += first[st][1];
    steady += first[st][2];
    kept += first[st][3];
    if (st / 2 == kReturn) {
      if (first[st][3] < leastKept) leastKept = first[st][3];
      continue;
    }
    if (first[st][0] < leastTold) leastTold = first[st][0];
    if (first[st][1] < leastHeld) leastHeld = first[st][1];
    if (st % 2 == 1 && first[st][2] < leastSteady) leastSteady = first[st][2];
  }
  CHECK(least >= 480);
  CHECK(leastTold >= 1600 && leastHeld >= 1200 && leastSteady >= 110 && leastKept >= 3000);
  CHECK(stoodForNone >= 16000 && stoodForTime >= 7000);
  CHECK(splitByReport >= 800U);
  CHECK(passedOverTheEnd >= 13000 && countedOverTheEnd >= 9500 && timeOverTheEnd >= 2000);
  printf("  (the trials of what leaves a telling alone: %u trials; %u polls passed over, %u of them after a stop or "
         "later than a poll may stand for; the spacing named again %u times, another with the same room %u times, "
         "another with other room %u times; %u stops; %u ends of a day; each of the eight things owed met each of "
         "these %u times or more; after the clock started over, %u polls passed over and %u first polls that counted, "
         "%u of them with no stop or gap before; the first poll that counted came after a stop or a gap %u times and "
         "with neither %u times; it told an alarm or a repeat %u times, held one back %u times, made the sun steady "
         "%u times, and left a return owed %u times)\n",
         kTrials, sums[0] + sums[1] + sums[2] + sums[3], sums[1] + sums[3], sums[4], sums[5], sums[6], sums[7], sums[8],
         least, passedOverTheEnd, countedOverTheEnd, timeOverTheEnd, stoodForNone, stoodForTime, told, held, steady,
         kept);
  printf("  (of those first polls that counted, %u came after the end of a day and stood in the new one for less "
         "than their time)\n",
         splitByReport);
}

static void statusText(const ClientPanel &panel, char *out, size_t size) {
  JsonDocument doc;
  JsonObject obj = doc.to<JsonObject>();
  const bool written = writeStatus(panel, obj);
  CHECK(written == !empty(panel));
  serializeJson(doc, out, size);
}

static void testWriteStatus() {
  char text[512];
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  // Nothing for a panel with nothing in it.
  statusText(panel, text, sizeof(text));
  CHECK_TEXT(text, "{}");

  // One day: not enough for a usual figure.
  addDay(panel, 0, 829);
  statusText(panel, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"ok\",\"at\":1796371200,\"day\":1796371200,\"sun\":829,\"v\":19.2,\"w\":54.9}");
  // A week: the usual figure too.
  for (int day = 1; day < 7; ++day) addDay(panel, day, 829);
  statusText(panel, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"ok\",\"at\":1796889600,\"day\":1796889600,\"sun\":829,\"v\":19.2,\"w\":54.9,\"usual\":829}");
  // Dropping out: the usual figure is the one it is held against.
  addDay(panel, 7, 266);
  addDay(panel, 8, 250);
  CHECK(panel.usualSunMin == 829);
  statusText(panel, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"drop\",\"at\":1797062400,\"day\":1797062400,\"sun\":250,\"v\":19.2,\"w\":54.9,\"usual\":829}");
  // A newest day that polls covered for 20 hours: its sun per 24 hours. One they covered for
  // less is not judged, and gives no sun figure.
  addDay(panel, 9, 300, 1200);
  statusText(panel, text, sizeof(text));
  CHECK(strstr(text, "\"sun\":360,") != nullptr);
  addDay(panel, 10, 100, 700);
  statusText(panel, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"drop\",\"at\":1797235200,\"day\":1797235200,\"v\":19.2,\"w\":54.9,\"usual\":829}");
  // A day without sun, with what the panel read.
  uint16_t changes = 0;
  panel.addDay(markOf(dayEnd(11), 1440, 3, 104, 0), 0, &changes);
  statusText(panel, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"darkDay\",\"at\":1797321600,\"day\":1797321600,\"sun\":3,\"v\":10.4,\"w\":0,\"usual\":829}");
  // The client's alarm, said an hour after the day ended.
  panel.say(dayEnd(11) + kHourSec, 31);
  statusText(panel, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"noSun\",\"at\":1797325200,\"h\":31,\"day\":1797321600,\"sun\":3,\"v\":10.4,\"w\":0,\"usual\":829}");

  // An alarm note before any day.
  ClientPanel said;
  memset(&said, 0, sizeof(said));
  said.say(1796371260UL, 27);
  statusText(said, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"noSun\",\"at\":1796371260,\"h\":27}");
  // ... and after the client has said that the sun is back.
  said.say(1796371260UL + 600UL, 0);
  statusText(said, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"none\",\"at\":1796371860}");

  // The alarm, then the sun's return, said three weeks after the newest day (the review's
  // fourteenth round): "at" is the last word, and "day" the day's end, by which the page shows
  // that day's status as old, and the alarm without that day's figures.
  ClientPanel late;
  memset(&late, 0, sizeof(late));
  addDay(late, 0, 829);
  late.say(dayEnd(21), 26);
  statusText(late, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"noSun\",\"at\":1798185600,\"h\":26,\"day\":1796371200,\"sun\":829,\"v\":19.2,\"w\":54.9}");
  late.say(dayEnd(21) + kHourSec, 0);
  statusText(late, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"ok\",\"at\":1798189200,\"day\":1796371200,\"sun\":829,\"v\":19.2,\"w\":54.9}");

  // A day with nothing said, as a file written by hand may have it: "at" is the day's end.
  ClientPanel byHand;
  memset(&byHand, 0, sizeof(byHand));
  byHand.strip.add(markOf(dayEnd(0), 1440, 600, 192, 549));
  statusText(byHand, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"ok\",\"at\":1796371200,\"day\":1796371200,\"sun\":600,\"v\":19.2,\"w\":54.9}");

  // A panel that has dropped out for so long that most of the days kept are short ones: the
  // usual figure stays the one it was held against when it began, not what is usual by now.
  ClientPanel longDrop;
  memset(&longDrop, 0, sizeof(longDrop));
  for (int day = 0; day < 7; ++day) addDay(longDrop, day, 829);
  for (int day = 7; day < 18; ++day) addDay(longDrop, day, 250);
  CHECK(longDrop.usualSunMin == 829);
  CHECK(longDrop.strip.usualSunMin() == 250);
  statusText(longDrop, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"drop\",\"at\":1797840000,\"day\":1797840000,\"sun\":250,\"v\":19.2,\"w\":54.9,\"usual\":829}");

  // The longest it gets without anything said from the profiles (testVerdictTexts() has the
  // longest with).
  ClientPanel widest = widestPanel();
  widest.owed = OWED_DROP;
  widest.verdicts = 0;
  statusText(widest, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"noSun\",\"at\":4294967295,\"h\":65535,\"day\":4000000013,\"sun\":1440,\"v\":200,\"w\":6553.5,\"usual\":1440,"
                   "\"pk\":6553.5,\"lbl\":65535,\"bah\":5000,\"use\":1460,\"bk\":41}");
}

// ---------------------------------------------------------------------------------------------
// The server's words
// ---------------------------------------------------------------------------------------------

static bool plainAscii(const char *text) {
  for (const char *p = text; *p != '\0'; ++p) {
    if (*p < 0x20 || *p > 0x7E) {
      return false;
    }
  }
  return true;
}

static Alert alertOf(bool dark, uint16_t hours, float panelMaxV, uint16_t sunMin, bool voltsRead = true) {
  Alert a;
  a.dark = dark;
  a.hours = hours;
  a.panelMaxV = panelMaxV;
  a.voltsRead = voltsRead;
  a.sunMin = sunMin;
  return a;
}
// An alarm without sun whose note had no highest voltage: no poll of its day read the panel's.
static Alert unreadAlertOf(uint16_t hours, uint16_t sunMin = 0) { return alertOf(true, hours, 0.0f, sunMin, false); }

static void testReadAlert() {
  JsonDocument doc;
  CHECK(deserializeJson(doc, "{\"c\":\"dev:1\",\"y\":\"solar\",\"alert\":\"panel_dark\",\"bv\":12.6,\"av\":0.1,"
                             "\"ic\":0,\"h\":26,\"avMax\":0.2}") == DeserializationError::Ok);
  Alert alert;
  CHECK(readAlert(doc.as<JsonObjectConst>(), &alert));
  CHECK(alert.dark && alert.hours == 26 && near(alert.panelMaxV, 0.2, 1e-6) && alert.sunMin == 0);
  doc["sunM"] = 19;
  CHECK(readAlert(doc.as<JsonObjectConst>(), &alert));
  CHECK(alert.sunMin == 19);
  CHECK(alert.voltsRead);
  JsonDocument ok;
  CHECK(deserializeJson(ok, "{\"alert\":\"panel_ok\",\"h\":74}") == DeserializationError::Ok);
  CHECK(readAlert(ok.as<JsonObjectConst>(), &alert));
  CHECK(!alert.dark && alert.hours == 74);
  // No poll of the alarm's day read the panel's voltage: the note has no highest. A highest of
  // 0.0 is a voltage that was read.
  const char *const kUnread[] = {"{\"alert\":\"panel_dark\",\"h\":26}", "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":null}",
                                 "{\"alert\":\"panel_dark\",\"h\":26,\"sunM\":19}"};
  for (size_t i = 0; i < sizeof(kUnread) / sizeof(kUnread[0]); ++i) {
    JsonDocument unread;
    CHECK(deserializeJson(unread, kUnread[i]) == DeserializationError::Ok);
    memset(&alert, 0x55, sizeof(alert));
    CHECK(readAlert(unread.as<JsonObjectConst>(), &alert));
    CHECK(alert.dark && alert.hours == 26 && !alert.voltsRead && alert.panelMaxV == 0.0f);
    CHECK(alert.sunMin == (i == 2 ? 19 : 0));
  }
  JsonDocument zero;
  CHECK(deserializeJson(zero, "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0}") == DeserializationError::Ok);
  CHECK(readAlert(zero.as<JsonObjectConst>(), &alert));
  CHECK(alert.voltsRead && alert.panelMaxV == 0.0f);

  CHECK(isPanelAlert("panel_dark") && isPanelAlert("panel_ok"));
  CHECK(!isPanelAlert("battery_critical") && !isPanelAlert("") && !isPanelAlert(nullptr) &&
        !isPanelAlert("panel_dark2"));
  const char *const kBad[] = {
      "{\"alert\":\"battery_low\",\"h\":26,\"avMax\":0.2}",
      "{\"h\":26,\"avMax\":0.2}",
      "{\"alert\":\"panel_dark\",\"avMax\":0.2}",
      "{\"alert\":\"panel_dark\",\"h\":-1,\"avMax\":0.2}",
      "{\"alert\":\"panel_dark\",\"h\":70000,\"avMax\":0.2}",
      "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":\"0.2\"}",
      "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":true}",
      "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":-3}",
      "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":900}",
      "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0.2,\"sunM\":-4}",
      "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0.2,\"sunM\":\"x\"}",
      "{\"alert\":\"panel_ok\"}",
      "{\"alert\":\"panel_ok\",\"h\":\"74\"}",
  };
  for (size_t i = 0; i < sizeof(kBad) / sizeof(kBad[0]); ++i) {
    JsonDocument bad;
    CHECK(deserializeJson(bad, kBad[i]) == DeserializationError::Ok);
    const bool taken = readAlert(bad.as<JsonObjectConst>(), &alert);
    CHECK(!taken);
    if (taken) {
      printf("  taken: %s\n", kBad[i]);
    }
  }
}

static void testAlertTexts() {
  char text[SMS_TEXT_MAX];
  describeAlert(alertOf(true, 26, 0.2f, 0), "Silas", 12.6f, 0.1f, text, sizeof(text));
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 26 h: it read 0.2V at most (battery 12.6V). "
                   "Check its fuse, breaker and cable.");
  describeAlert(alertOf(true, 50, 10.4f, 0), "Silas", 12.1f, 9.8f, text, sizeof(text));
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 50 h: it read 10.4V at most (battery 12.1V). "
                   "Check the panel and its connections.");
  describeAlert(alertOf(true, 26, 18.5f, 19), "Silas", 12.4f, 0.3f, text, sizeof(text));
  CHECK_TEXT(text, "Silas: no steady sun on the solar panel for 26 h, only 19 min in bursts (battery 12.4V). "
                   "Look for a loose or corroded connection.");
  describeAlert(alertOf(false, 74, 0.0f, 0), "Silas", 12.9f, 18.2f, text, sizeof(text));
  CHECK_TEXT(text, "Silas: sun on the solar panel again after 74 h (panel 18.2V, battery 12.9V).");
  // A note without the panel's voltage (the client's poll did not read it) gives not a number,
  // and the text goes without it.
  describeAlert(alertOf(false, 74, 0.0f, 0), "Silas", 12.9f, NAN, text, sizeof(text));
  CHECK_TEXT(text, "Silas: sun on the solar panel again after 74 h (battery 12.9V).");
  describeAlert(alertOf(false, 74, 0.0f, 0), "Silas", 12.9f, INFINITY, text, sizeof(text));
  CHECK_TEXT(text, "Silas: sun on the solar panel again after 74 h (battery 12.9V).");
  describeAlert(alertOf(false, 74, 0.0f, 0), "Silas", 12.9f, 0.0f, text, sizeof(text));
  CHECK_TEXT(text, "Silas: sun on the solar panel again after 74 h (panel 0.0V, battery 12.9V).");
  // The texts for no sun never name it: they name the highest of the day before.
  describeAlert(alertOf(true, 26, 0.2f, 0), "Silas", 12.6f, NAN, text, sizeof(text));
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 26 h: it read 0.2V at most (battery 12.6V). "
                   "Check its fuse, breaker and cable.");
  // No poll of the alarm's day read the panel's voltage: the text names none, nor what one would
  // tell of the input, whatever the note's "av" (the poll at which it was made) and the highest
  // as kept (0 from a note without one). With sun in bursts, as any alarm with bursts.
  const char *const kUnreadText =
      "Silas: no sun on the solar panel for 26 h (battery 12.6V). Its voltage was not read, only its charge current.";
  describeAlert(unreadAlertOf(26), "Silas", 12.6f, NAN, text, sizeof(text));
  CHECK_TEXT(text, kUnreadText);
  describeAlert(unreadAlertOf(26), "Silas", 12.6f, 0.1f, text, sizeof(text));
  CHECK_TEXT(text, kUnreadText);
  describeAlert(alertOf(true, 26, 18.5f, 0, false), "Silas", 12.6f, 0.1f, text, sizeof(text));
  CHECK_TEXT(text, kUnreadText);
  describeAlert(unreadAlertOf(26, 19), "Silas", 12.4f, NAN, text, sizeof(text));
  CHECK_TEXT(text, "Silas: no steady sun on the solar panel for 26 h, only 19 min in bursts (battery 12.4V). "
                   "Look for a loose or corroded connection.");
  // ... and a highest of 0.0 that a poll read is an input with nothing behind it.
  describeAlert(alertOf(true, 26, 0.0f, 0), "Silas", 12.6f, NAN, text, sizeof(text));
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 26 h: it read 0.0V at most (battery 12.6V). "
                   "Check its fuse, breaker and cable.");
  // The line between an input with nothing behind it and one with too little.
  describeAlert(alertOf(true, 26, 2.94f, 0), "S", 12.6f, 0.0f, text, sizeof(text));
  CHECK(strstr(text, "it read 2.9V at most") != nullptr && strstr(text, "Check its fuse") != nullptr);
  describeAlert(alertOf(true, 26, 3.0f, 0), "S", 12.6f, 0.0f, text, sizeof(text));
  CHECK(strstr(text, "it read 3.0V at most") != nullptr && strstr(text, "Check the panel and its") != nullptr);
  // No text names a cause that nobody has checked: a panel that failed, or snow where no weather
  // is given (testAlertWeather() has the texts with it).
  const Alert kEvery[] = {
      alertOf(true, 26, 0.2f, 0),  alertOf(true, 26, 12.7f, 0), alertOf(true, 26, 18.5f, 19),
      alertOf(false, 26, 0.0f, 0), unreadAlertOf(26),           unreadAlertOf(26, 19),
  };
  char longName[61];
  memset(longName, 'W', 60);
  longName[60] = '\0';
  for (size_t i = 0; i < sizeof(kEvery) / sizeof(kEvery[0]); ++i) {
    // The full wording, the shorter one that a long name gets, and the last, of a small buffer.
    const size_t kRoom[] = {sizeof(text), sizeof(text), 27};
    for (size_t n = 0; n < sizeof(kRoom) / sizeof(kRoom[0]); ++n) {
      describeAlert(kEvery[i], n == 1 ? longName : "Silas", 11.9f, 12.4f, text, kRoom[n]);
      CHECK(text[0] != '\0');
      CHECK(strstr(text, "snow") == nullptr && strstr(text, "fail") == nullptr);
    }
  }

  // Every text fits a text message, in plain ASCII, whatever the site's name and the numbers.
  // A site name has up to 31 characters: with it, up to 999 hours and voltages under 100 V, each
  // text keeps its advice.
  char site[64];
  for (size_t nameLength = 0; nameLength < sizeof(site); ++nameLength) {
    memset(site, 'W', nameLength);
    site[nameLength] = '\0';
    const Alert kWide[] = {
        alertOf(true, 65535, 2.9f, 0), alertOf(true, 65535, 199.9f, 0), alertOf(true, 65535, 199.9f, 65535),
        alertOf(false, 65535, 0.0f, 0), unreadAlertOf(65535),
    };
    for (size_t i = 0; i < sizeof(kWide) / sizeof(kWide[0]); ++i) {
      memset(text, 0x7F, sizeof(text));
      describeAlert(kWide[i], site, 199.9f, 199.9f, text, sizeof(text));
      const size_t length = strnlen(text, sizeof(text));
      CHECK(length > 0 && length < SMS_TEXT_MAX);
      CHECK(plainAscii(text));
      CHECK(strncmp(text, site, nameLength) == 0 || strncmp(text, "Solar panel:", 12) == 0);
      // ... and without a panel voltage to name.
      memset(text, 0x7F, sizeof(text));
      describeAlert(kWide[i], site, 199.9f, NAN, text, sizeof(text));
      const size_t without = strnlen(text, sizeof(text));
      CHECK(without > 0 && without < SMS_TEXT_MAX);
      CHECK(plainAscii(text));
      CHECK(strncmp(text, site, nameLength) == 0 || strncmp(text, "Solar panel:", 12) == 0);
      CHECK(strstr(text, "nan") == nullptr && strstr(text, "inf") == nullptr);
    }
    const Alert kUsual[] = {
        alertOf(true, 999, 2.9f, 0), alertOf(true, 999, 99.9f, 0), alertOf(true, 999, 99.9f, 1439),
        alertOf(false, 999, 0.0f, 0), unreadAlertOf(999),
    };
    const char *const kAdvice[] = {"Check its fuse, breaker and cable.",
                                   "Check the panel and its connections.",
                                   "Look for a loose or corroded connection.", "again after 999 h (panel 99.9V",
                                   "Its voltage was not read, only its charge current."};
    for (size_t i = 0; i < sizeof(kUsual) / sizeof(kUsual[0]); ++i) {
      memset(text, 0x7F, sizeof(text));
      describeAlert(kUsual[i], site, 99.9f, 99.9f, text, sizeof(text));
      const size_t length = strnlen(text, sizeof(text));
      CHECK(length > 0 && length < SMS_TEXT_MAX);
      CHECK(plainAscii(text));
      if (nameLength <= 31) {
        CHECK(strncmp(text, site, nameLength) == 0);
        CHECK(strstr(text, kAdvice[i]) != nullptr);
      }
    }
  }
  // A name too long for the full wording gets the short one, with the same figures.
  memset(site, 'W', 60);
  site[60] = '\0';
  describeAlert(alertOf(true, 26, 0.2f, 0), site, 12.6f, 0.1f, text, sizeof(text));
  CHECK(strstr(text, ": no sun on the solar panel for 26 h (0.2V at most, battery 12.6V)") != nullptr);
  CHECK(strlen(text) == 60 + 66);
  // ... and without a voltage, the short wording names none.
  describeAlert(unreadAlertOf(26), site, 12.6f, 0.1f, text, sizeof(text));
  CHECK(strncmp(text, site, 60) == 0);
  CHECK_TEXT(text + 60, ": no sun on the solar panel for 26 h (battery 12.6V)");
  // A buffer with room for all but the terminating zero does not get a text cut short: the short
  // wording instead. One character more, and the full one.
  char full[SMS_TEXT_MAX];
  describeAlert(alertOf(true, 26, 0.2f, 0), "Silas", 12.6f, 0.1f, full, sizeof(full));
  const size_t fullLength = strlen(full);
  char exact[SMS_TEXT_MAX];
  describeAlert(alertOf(true, 26, 0.2f, 0), "Silas", 12.6f, 0.1f, exact, fullLength);
  CHECK_TEXT(exact, "Silas: no sun on the solar panel for 26 h (0.2V at most, battery 12.6V)");
  describeAlert(alertOf(true, 26, 0.2f, 0), "Silas", 12.6f, 0.1f, exact, fullLength + 1);
  CHECK_TEXT(exact, full);
  // The same for the text without a voltage.
  CHECK(strlen(kUnreadText) == 109);
  describeAlert(unreadAlertOf(26), "Silas", 12.6f, 0.1f, exact, 109);
  CHECK_TEXT(exact, "Silas: no sun on the solar panel for 26 h (battery 12.6V)");
  describeAlert(unreadAlertOf(26), "Silas", 12.6f, 0.1f, exact, 110);
  CHECK_TEXT(exact, kUnreadText);
  // One minute of sun in bursts is bursts.
  describeAlert(alertOf(true, 26, 18.5f, 1), "Silas", 12.4f, 0.3f, text, sizeof(text));
  CHECK(strstr(text, "only 1 min in bursts") != nullptr);
  // An alarm that tells of sun in bursts says so in every wording, the shorter ones too: "no
  // sun" would say that there was none. The server gives the client's id for a site without a
  // name, and with an id of 47 characters the advice no longer fits.
  char uid[48];
  memset(uid, '8', sizeof(uid) - 1);
  memcpy(uid, "dev:", 4);
  uid[sizeof(uid) - 1] = '\0';
  describeAlert(alertOf(true, 26, 18.5f, 19), uid, 12.4f, 0.3f, text, sizeof(text));
  CHECK(strncmp(text, uid, 47) == 0);
  CHECK_TEXT(text + 47, ": no steady sun on the solar panel for 26 h, only 19 min in bursts (battery 12.4V)");
  // The same id and an alarm without bursts: the advice goes as well, and it says "no sun".
  describeAlert(alertOf(true, 26, 18.5f, 0), uid, 12.4f, 0.3f, text, sizeof(text));
  CHECK(strncmp(text, uid, 47) == 0);
  CHECK_TEXT(text + 47, ": no sun on the solar panel for 26 h (18.5V at most, battery 12.4V)");
  // Where each wording of an alarm with bursts gives way, by the length of the name: the advice
  // goes when the full text no longer fits, and the minutes when the shorter one does not either.
  char longSite[121];
  unsigned withAdvice = 0, withMinutes = 0, shortest = 0;
  for (size_t nameLength = 0; nameLength < sizeof(longSite); ++nameLength) {
    memset(longSite, 'W', nameLength);
    longSite[nameLength] = '\0';
    char fullText[400];
    char shorterText[400];
    const int fullLength = snprintf(fullText, sizeof(fullText),
                                    "%s: no steady sun on the solar panel for 26 h, only 19 min in bursts (battery 12.4V). "
                                    "Look for a loose or corroded connection.",
                                    longSite);
    const int shorterLength =
        snprintf(shorterText, sizeof(shorterText),
                 "%s: no steady sun on the solar panel for 26 h, only 19 min in bursts (battery 12.4V)", longSite);
    describeAlert(alertOf(true, 26, 18.5f, 19), longSite, 12.4f, 0.3f, text, sizeof(text));
    if (fullLength < (int)SMS_TEXT_MAX) {
      CHECK_TEXT(text, fullText);
      ++withAdvice;
    } else if (shorterLength < (int)SMS_TEXT_MAX) {
      CHECK_TEXT(text, shorterText);
      ++withMinutes;
    } else {
      CHECK_TEXT(text, "Solar panel: no steady sun");
      ++shortest;
    }
  }
  CHECK(withAdvice == 36 && withMinutes == 42 && shortest == 43);  // names of up to 35, 77 and 120 characters
  // For every length of name, the widest figures and absurd ones: an alarm with bursts says
  // "no steady sun" and never "no sun", with the minutes in all but the shortest wording, and
  // an alarm without bursts never speaks of steady sun or of bursts.
  const uint16_t kBurstMinutes[] = {1, 19, 1439, 65535};
  const uint16_t kAlarmHours[] = {26, 999, 65535};
  const float kBatteries[] = {12.4f, 99.9f, 199.9f, 1e30f, -1e30f};
  for (size_t nameLength = 0; nameLength < sizeof(longSite); ++nameLength) {
    memset(longSite, 'W', nameLength);
    longSite[nameLength] = '\0';
    for (size_t m = 0; m < sizeof(kBurstMinutes) / sizeof(kBurstMinutes[0]); ++m) {
      for (size_t h = 0; h < sizeof(kAlarmHours) / sizeof(kAlarmHours[0]); ++h) {
        for (size_t b = 0; b < sizeof(kBatteries) / sizeof(kBatteries[0]); ++b) {
          memset(text, 0x7F, sizeof(text));
          describeAlert(alertOf(true, kAlarmHours[h], 18.5f, kBurstMinutes[m]), longSite, kBatteries[b], 0.3f, text,
                        sizeof(text));
          const size_t length = strnlen(text, sizeof(text));
          CHECK(length > 0 && length < SMS_TEXT_MAX && plainAscii(text));
          CHECK(strstr(text, "no steady sun") != nullptr && strstr(text, "no sun") == nullptr);
          char minutesText[40];
          snprintf(minutesText, sizeof(minutesText), "only %u min in bursts", (unsigned)kBurstMinutes[m]);
          CHECK(strstr(text, minutesText) != nullptr || strcmp(text, "Solar panel: no steady sun") == 0);
          memset(text, 0x7F, sizeof(text));
          describeAlert(alertOf(true, kAlarmHours[h], 18.5f, 0), longSite, kBatteries[b], 0.3f, text, sizeof(text));
          const size_t without = strnlen(text, sizeof(text));
          CHECK(without > 0 && without < SMS_TEXT_MAX && plainAscii(text));
          CHECK(strstr(text, "no sun") != nullptr && strstr(text, "steady") == nullptr &&
                strstr(text, "bursts") == nullptr);
          // Without a voltage read: no voltage of the panel in any wording, nor what it would tell.
          memset(text, 0x7F, sizeof(text));
          describeAlert(alertOf(true, kAlarmHours[h], 18.5f, 0, false), longSite, kBatteries[b], 0.3f, text,
                        sizeof(text));
          const size_t unread = strnlen(text, sizeof(text));
          CHECK(unread > 0 && unread < SMS_TEXT_MAX && plainAscii(text));
          CHECK(strstr(text, "no sun") != nullptr && strstr(text, "steady") == nullptr &&
                strstr(text, "at most") == nullptr && strstr(text, "18.5") == nullptr && strstr(text, "0.3V") == nullptr &&
                strstr(text, "fuse") == nullptr && strstr(text, "failed") == nullptr);
        }
      }
    }
  }
  // And in a buffer of any size: the full text, the one without the advice, the shortest, or
  // (in a buffer too small for that, which 26 characters and the zero need) a piece of the
  // shortest. Never a piece of a longer one, and never "no sun".
  char burstFull[SMS_TEXT_MAX];
  describeAlert(alertOf(true, 26, 18.5f, 19), "Silas", 12.4f, 0.3f, burstFull, sizeof(burstFull));
  const char *const kBurstShorter = "Silas: no steady sun on the solar panel for 26 h, only 19 min in bursts (battery 12.4V)";
  const char *const kBurstShortest = "Solar panel: no steady sun";
  CHECK(strlen(burstFull) == 129 && strlen(kBurstShorter) == 87 && strlen(kBurstShortest) == 26);
  for (size_t size = 1; size <= sizeof(burstFull); ++size) {
    char small[SMS_TEXT_MAX + 1];
    memset(small, 0x7F, sizeof(small));
    describeAlert(alertOf(true, 26, 18.5f, 19), "Silas", 12.4f, 0.3f, small, size);
    CHECK(small[size] == 0x7F);  // nothing written past the buffer
    const size_t length = strnlen(small, size);
    CHECK(length < size);
    if (size > 129) {
      CHECK_TEXT(small, burstFull);
    } else if (size > 87) {
      CHECK_TEXT(small, kBurstShorter);
    } else if (size > 26) {
      CHECK_TEXT(small, kBurstShortest);
    } else {
      CHECK(length == size - 1 && strncmp(small, kBurstShortest, length) == 0);
    }
  }
  // A buffer too small for anything else.
  char tiny[24];
  describeAlert(alertOf(true, 26, 0.2f, 0), "Silas", 12.6f, 0.1f, tiny, sizeof(tiny));
  CHECK_TEXT(tiny, "Solar panel: no sun");
  describeAlert(unreadAlertOf(26), "Silas", 12.6f, 0.1f, tiny, sizeof(tiny));
  CHECK_TEXT(tiny, "Solar panel: no sun");
  describeAlert(alertOf(false, 26, 0.2f, 0), "A site with a long name", 12.6f, 0.1f, tiny, sizeof(tiny));
  CHECK_TEXT(tiny, "Solar panel: sun again");
  describeAlert(alertOf(false, 26, 0.2f, 0), "A site with a long name", 12.6f, NAN, tiny, sizeof(tiny));
  CHECK_TEXT(tiny, "Solar panel: sun again");
  // The text without the panel's voltage is shorter, and gives way to the short wording later:
  // with room for all of it but the terminating zero, and with that too.
  char without[SMS_TEXT_MAX];
  describeAlert(alertOf(false, 74, 0.0f, 0), "Silas", 12.9f, NAN, without, sizeof(without));
  const size_t withoutLength = strlen(without);
  CHECK(withoutLength == 63);
  describeAlert(alertOf(false, 74, 0.0f, 0), "Silas", 12.9f, NAN, exact, withoutLength);
  CHECK_TEXT(exact, "Silas: sun on the solar panel again");
  describeAlert(alertOf(false, 74, 0.0f, 0), "Silas", 12.9f, NAN, exact, withoutLength + 1);
  CHECK_TEXT(exact, without);
  describeAlert(alertOf(false, 74, 0.0f, 0), "Silas", 12.9f, 18.2f, exact, withoutLength + 1);
  CHECK_TEXT(exact, "Silas: sun on the solar panel again");
  char one[1] = {'x'};
  describeAlert(alertOf(true, 26, 0.2f, 0), "Silas", 12.6f, 0.1f, one, 0);
  CHECK(one[0] == 'x');
}

static AlertWeather noSnowUnder(const char *sky) {
  AlertWeather weather;
  memset(&weather, 0, sizeof(weather));
  weather.snow = WEATHER_NO_SNOW;
  weather.sky = sky;
  return weather;
}

static AlertWeather snowOf(uint16_t tenths, const char *days, uint8_t kind = WEATHER_SNOW) {
  AlertWeather weather;
  memset(&weather, 0, sizeof(weather));
  weather.snow = kind;
  weather.snowTenths = tenths;
  snprintf(weather.snowDays, sizeof(weather.snowDays), "%s", days);
  return weather;
}

// The alarm's text with what the forecast said of its time.
static void testAlertWeather() {
  char text[SMS_TEXT_MAX];
  const Alert covered = alertOf(true, 26, 12.7f, 0);  // the panel's input reads something
  const Alert open = alertOf(true, 26, 0.2f, 0);      // ... and next to nothing
  const Alert unread = unreadAlertOf(26);
  const AlertWeather cloudy = noSnowUnder("mostly cloudy");
  const AlertWeather noSnow = noSnowUnder(nullptr);
  const AlertWeather snow = snowOf(40, "Dec 19");
  const AlertWeather later = snowOf(40, "Dec 19", WEATHER_LATE_SNOW);
  AlertWeather unknown;
  memset(&unknown, 0, sizeof(unknown));

  // Issue 360: a mostly cloudy day, and no snow forecast.
  describeAlert(covered, "Silas", 11.9f, 12.4f, text, sizeof(text), &cloudy);
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 26 h: it read 12.7V at most (battery 11.9V). "
                   "Forecast there: mostly cloudy, no snow. Check the panel and its connections.");
  describeAlert(open, "Silas", 11.9f, 0.1f, text, sizeof(text), &cloudy);
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 26 h: it read 0.2V at most (battery 11.9V). "
                   "Forecast there: mostly cloudy, no snow. Check its fuse, breaker and cable.");
  describeAlert(unread, "Silas", 11.9f, NAN, text, sizeof(text), &cloudy);
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 26 h (battery 11.9V). Its voltage was not read, only its "
                   "charge current. Forecast there: mostly cloudy, no snow.");
  // The sky is not known.
  describeAlert(covered, "Silas", 11.9f, 12.4f, text, sizeof(text), &noSnow);
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 26 h: it read 12.7V at most (battery 11.9V). "
                   "No snow was forecast there. Check the panel and its connections.");
  // Snow was forecast: that is where to look first, whatever the panel's input read.
  describeAlert(covered, "Silas", 11.9f, 12.4f, text, sizeof(text), &snow);
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 26 h: it read 12.7V at most (battery 11.9V). "
                   "4 in of snow was forecast there for Dec 19: check for snow first.");
  describeAlert(open, "Silas", 11.9f, 0.1f, text, sizeof(text), &snow);
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 26 h: it read 0.2V at most (battery 11.9V). "
                   "4 in of snow was forecast there for Dec 19: check for snow first.");
  describeAlert(unread, "Silas", 11.9f, NAN, text, sizeof(text), &snow);
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 26 h (battery 11.9V). Its voltage was not read, only its "
                   "charge current. Snow was forecast there: check for snow first.");
  const AlertWeather twoDays = snowOf(3, "Dec 31 to Jan 2");
  describeAlert(covered, "Silas", 11.9f, 12.4f, text, sizeof(text), &twoDays);
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 26 h: it read 12.7V at most (battery 11.9V). "
                   "0.3 in of snow was forecast there for Dec 31 to Jan 2: check for snow first.");
  // Snow that came when the panel had been without sun for a day is not why the sun was lost. It is
  // told as it was forecast, and where to look is what the panel's input read.
  const Alert days = alertOf(true, 74, 12.7f, 0);
  describeAlert(days, "Silas", 11.6f, 12.4f, text, sizeof(text), &later);
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 74 h: it read 12.7V at most (battery 11.6V). "
                   "4 in of snow was forecast for Dec 19. Check the panel and its connections.");
  describeAlert(alertOf(true, 74, 0.2f, 0), "Silas", 11.6f, 0.1f, text, sizeof(text), &later);
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 74 h: it read 0.2V at most (battery 11.6V). "
                   "4 in of snow was forecast for Dec 19. Check its fuse, breaker and cable.");
  describeAlert(unreadAlertOf(74), "Silas", 11.6f, NAN, text, sizeof(text), &later);
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 74 h (battery 11.6V). Its voltage was not read, only its "
                   "charge current. 4 in of snow was forecast for Dec 19.");
  // The snow of 23 December 2026 at Silas, three days after its last sun: all of it in 158 characters.
  const AlertWeather dusting = snowOf(1, "Dec 23", WEATHER_LATE_SNOW);
  describeAlert(days, "Silas", 11.6f, 12.4f, text, sizeof(text), &dusting);
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 74 h: it read 12.7V at most (battery 11.6V). "
                   "0.1 in of snow was forecast for Dec 23. Check the panel and its connections.");
  CHECK(strlen(text) == 158);
  // Of two days, with the advice in fewer words.
  const AlertWeather laterDays = snowOf(3, "Dec 31 to Jan 2", WEATHER_LATE_SNOW);
  describeAlert(days, "Silas", 11.6f, 12.4f, text, sizeof(text), &laterDays);
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 74 h: it read 12.7V at most (battery 11.6V). "
                   "Snow was forecast for Dec 31 to Jan 2. Check the panel and its wiring.");

  // How much: tenths below an inch, and whole inches from there.
  const struct {
    uint16_t tenths;
    const char *text;
  } kMuch[] = {{1, "0.1 in"},  {9, "0.9 in"},   {10, "1 in"},     {14, "1 in"},        {15, "2 in"},
               {24, "2 in"},   {25, "3 in"},    {99, "10 in"},    {1708, "171 in"},    {65535, "6554 in"}};
  for (size_t i = 0; i < sizeof(kMuch) / sizeof(kMuch[0]); ++i) {
    char much[12];
    describeSnow(kMuch[i].tenths, much, sizeof(much));
    CHECK_TEXT(much, kMuch[i].text);
  }

  // Sun in bursts, and snow in the forecast. Snow does not come and go by the minute, so it is not
  // what to look for first, whenever it came: it is told as it was forecast, and the advice stays
  // the bursts' own, in fewer words. The panel's reading has no part in this text.
  const Alert bursts = alertOf(true, 26, 18.5f, 19);
  for (const AlertWeather *weather : {&snow, &later}) {
    for (const Alert &alert : {bursts, unreadAlertOf(26, 19)}) {
      describeAlert(alert, "Silas", 12.4f, 0.3f, text, sizeof(text), weather);
      CHECK_TEXT(text, "Silas: no steady sun on the solar panel for 26 h, only 19 min in bursts (battery 12.4V). "
                       "4 in of snow was forecast for Dec 19. Look for a loose connection.");
    }
  }
  // The alarm of 23 December 2026 at Silas, which came on the morning of that snow: 157 characters.
  const Alert morningOf = alertOf(true, 74, 14.3f, 12);
  const AlertWeather morning = snowOf(2, "Dec 23", WEATHER_LATE_SNOW);
  describeAlert(morningOf, "Silas", 11.5f, NAN, text, sizeof(text), &morning);
  CHECK_TEXT(text, "Silas: no steady sun on the solar panel for 74 h, only 12 min in bursts (battery 11.5V). "
                   "0.2 in of snow was forecast for Dec 23. Look for a loose connection.");
  CHECK(strlen(text) == 157);
  // Of two days, without how much. And a longer name leaves room for the advice alone.
  for (const AlertWeather *weather : {&twoDays, &laterDays}) {
    describeAlert(morningOf, "Silas", 11.5f, NAN, text, sizeof(text), weather);
    CHECK_TEXT(text, "Silas: no steady sun on the solar panel for 74 h, only 12 min in bursts (battery 11.5V). "
                     "Snow was forecast for Dec 31 to Jan 2. Look for a loose connection.");
    describeAlert(morningOf, "Silas County Line Road", 11.5f, NAN, text, sizeof(text), weather);
    CHECK_TEXT(text, "Silas County Line Road: no steady sun on the solar panel for 74 h, only 12 min in bursts "
                     "(battery 11.5V). Look for a loose or corroded connection.");
  }

  // Weather that is not known and sun that is back: the text is the one without. So is that of an
  // alarm with sun in bursts for which no snow was forecast: it says nothing of the weather.
  const Alert kWithout[] = {bursts, unreadAlertOf(26, 19), alertOf(false, 74, 0.0f, 0)};
  const AlertWeather *const kWeathers[] = {&unknown, &cloudy, &noSnow, &snow, &later};
  for (size_t w = 0; w < sizeof(kWeathers) / sizeof(kWeathers[0]); ++w) {
    const Alert kAlerts[] = {covered, open, unread, kWithout[0], kWithout[1], kWithout[2]};
    for (size_t i = 0; i < sizeof(kAlerts) / sizeof(kAlerts[0]); ++i) {
      if ((w > 0 && i < 3) || (w > 2 && (i == 3 || i == 4))) {
        continue;
      }
      char plain[SMS_TEXT_MAX];
      describeAlert(kAlerts[i], "Silas", 12.4f, 0.3f, plain, sizeof(plain));
      describeAlert(kAlerts[i], "Silas", 12.4f, 0.3f, text, sizeof(text), kWeathers[w]);
      CHECK_TEXT(text, plain);
    }
  }

  // The wordings of each text, the longest first, as they give way to the length of a site's name.
  const std::string kReadSome = ": no sun on the solar panel for 26 h: it read 12.7V at most (battery 11.9V).";
  const std::string kReadNone = ": no sun on the solar panel for 26 h: it read 0.2V at most (battery 11.9V).";
  const std::string kNotRead =
      ": no sun on the solar panel for 26 h (battery 11.9V). Its voltage was not read, only its charge current.";
  const std::string kShortSome = ": no sun on the solar panel for 26 h (12.7V at most, battery 11.9V)";
  const std::string kShortNone = ": no sun on the solar panel for 26 h (0.2V at most, battery 11.9V)";
  const std::string kShortNotRead = ": no sun on the solar panel for 26 h (battery 11.9V)";
  const std::string kBursts = ": no steady sun on the solar panel for 26 h, only 19 min in bursts (battery 11.9V)";
  const struct {
    Alert alert;
    const AlertWeather *weather;
    std::vector<std::string> wordings;
  } kTexts[] = {
      {covered, &cloudy,
       {kReadSome + " Forecast there: mostly cloudy, no snow. Check the panel and its connections.",
        kReadSome + " No snow was forecast there. Check the panel and its connections.",
        kReadSome + " No snow forecast. Check the panel and its wiring.",
        kReadSome + " Check the panel and its connections.", kShortSome}},
      {covered, &noSnow,
       {kReadSome + " No snow was forecast there. Check the panel and its connections.",
        kReadSome + " No snow forecast. Check the panel and its wiring.",
        kReadSome + " Check the panel and its connections.", kShortSome}},
      {covered, &snow,
       {kReadSome + " 4 in of snow was forecast there for Dec 19: check for snow first.",
        kReadSome + " Snow was forecast for Dec 19: check for snow first.",
        kReadSome + " Snow was forecast there: check for snow first.",
        kReadSome + " Check the panel and its connections.", kShortSome}},
      {covered, &later,
       {kReadSome + " 4 in of snow was forecast for Dec 19. Check the panel and its connections.",
        kReadSome + " 4 in of snow was forecast for Dec 19. Check the panel and its wiring.",
        kReadSome + " Snow was forecast for Dec 19. Check the panel and its wiring.",
        kReadSome + " Check the panel and its connections.", kShortSome}},
      {covered, nullptr, {kReadSome + " Check the panel and its connections.", kShortSome}},
      {open, &cloudy,
       {kReadNone + " Forecast there: mostly cloudy, no snow. Check its fuse, breaker and cable.",
        kReadNone + " No snow was forecast there. Check its fuse, breaker and cable.",
        kReadNone + " No snow forecast. Check its fuse and cable.",
        kReadNone + " Check its fuse, breaker and cable.", kShortNone}},
      {open, &snow,
       {kReadNone + " 4 in of snow was forecast there for Dec 19: check for snow first.",
        kReadNone + " Snow was forecast for Dec 19: check for snow first.",
        kReadNone + " Snow was forecast there: check for snow first.",
        kReadNone + " Check its fuse, breaker and cable.", kShortNone}},
      {open, &later,
       {kReadNone + " 4 in of snow was forecast for Dec 19. Check its fuse, breaker and cable.",
        kReadNone + " 4 in of snow was forecast for Dec 19. Check its fuse and cable.",
        kReadNone + " Snow was forecast for Dec 19. Check its fuse and cable.",
        kReadNone + " Check its fuse, breaker and cable.", kShortNone}},
      {unread, &cloudy,
       {kNotRead + " Forecast there: mostly cloudy, no snow.", kNotRead + " No snow was forecast there.",
        kNotRead + " No snow forecast.", kNotRead, kShortNotRead}},
      {unread, &later,
       {kNotRead + " 4 in of snow was forecast for Dec 19.", kNotRead + " Snow was forecast for Dec 19.", kNotRead,
        kShortNotRead}},
      {unread, &snow,
       {kNotRead + " 4 in of snow was forecast there for Dec 19: check for snow first.",
        kNotRead + " Snow was forecast for Dec 19: check for snow first.",
        kNotRead + " Snow was forecast there: check for snow first.", kNotRead, kShortNotRead}},
      {bursts, &snow,
       {kBursts + ". 4 in of snow was forecast for Dec 19. Look for a loose connection.",
        kBursts + ". Snow was forecast for Dec 19. Look for a loose connection.",
        kBursts + ". Look for a loose or corroded connection.", kBursts}},
      {bursts, &later,
       {kBursts + ". 4 in of snow was forecast for Dec 19. Look for a loose connection.",
        kBursts + ". Snow was forecast for Dec 19. Look for a loose connection.",
        kBursts + ". Look for a loose or corroded connection.", kBursts}},
      {bursts, &cloudy, {kBursts + ". Look for a loose or corroded connection.", kBursts}},
      {bursts, nullptr, {kBursts + ". Look for a loose or corroded connection.", kBursts}},
  };
  for (size_t i = 0; i < sizeof(kTexts) / sizeof(kTexts[0]); ++i) {
    const std::vector<std::string> &wordings = kTexts[i].wordings;
    std::vector<unsigned> used(wordings.size() + 1, 0);
    for (size_t nameLength = 0; nameLength <= 120; ++nameLength) {
      const std::string name(nameLength, 'W');
      size_t fitting = 0;
      while (fitting < wordings.size() && nameLength + wordings[fitting].size() >= SMS_TEXT_MAX) {
        ++fitting;
      }
      ++used[fitting];
      memset(text, 0x7F, sizeof(text));
      describeAlert(kTexts[i].alert, name.c_str(), 11.9f, 12.4f, text, sizeof(text), kTexts[i].weather);
      CHECK_TEXT(text, fitting < wordings.size() ? (name + wordings[fitting]).c_str()
                                                 : (kTexts[i].alert.sunMin > 0 ? "Solar panel: no steady sun"
                                                                               : "Solar panel: no sun"));
    }
    // Each of them is some site's text, but for the unread voltage's longest one of snow, of 170
    // characters without a name.
    for (size_t n = 0; n < used.size(); ++n) {
      CHECK(used[n] > 0 || (kTexts[i].alert.voltsRead == false && kTexts[i].weather == &snow && n == 0));
    }
  }

  // Up to 31 characters of a site's name, 999 hours and voltages under 100 V: a text that has room
  // for its advice has room for what the forecast says of snow too, in some wording. But for snow
  // that came later: that is told with its day and before the advice, or not at all, and with the
  // longest names the advice is all that there is room for.
  const AlertWeather widest = snowOf(65535, "Dec 31 to Jan 2");
  const AlertWeather widestLater = snowOf(65535, "Dec 31 to Jan 2", WEATHER_LATE_SNOW);
  const AlertWeather widestSky = noSnowUnder("mostly cloudy");
  const std::string longName(31, 'W');
  const float kVolts[] = {2.9f, 99.9f};
  for (size_t v = 0; v < 2; ++v) {
    describeAlert(alertOf(true, 999, kVolts[v], 0), longName.c_str(), 99.9f, 99.9f, text, sizeof(text), &widest);
    CHECK(strstr(text, " Snow was forecast there: check for snow first.") != nullptr);
    describeAlert(alertOf(true, 999, kVolts[v], 0), longName.c_str(), 99.9f, 99.9f, text, sizeof(text), &widestSky);
    CHECK(strstr(text, v == 0 ? " No snow forecast. Check its fuse and cable."
                              : " No snow forecast. Check the panel and its wiring.") != nullptr);
    for (const AlertWeather *weather : {&later, &widestLater}) {
      describeAlert(alertOf(true, 999, kVolts[v], 0), longName.c_str(), 99.9f, 99.9f, text, sizeof(text), weather);
      CHECK(strstr(text, "now") == nullptr);
      CHECK(strstr(text, v == 0 ? "V). Check its fuse, breaker and cable."
                                : "V). Check the panel and its connections.") != nullptr);
    }
  }
  // With sun in bursts and the widest figures, the longest name has room for the advice, as it had
  // before there were forecasts, and for no snow beside it.
  for (const AlertWeather *weather : {&snow, &later, &widest, &widestLater, &widestSky}) {
    describeAlert(alertOf(true, 999, 99.9f, 65535), longName.c_str(), 99.9f, 99.9f, text, sizeof(text), weather);
    CHECK_TEXT(text, (longName + ": no steady sun on the solar panel for 999 h, only 65535 min in bursts "
                                 "(battery 99.9V). Look for a loose or corroded connection.")
                         .c_str());
    CHECK(strlen(text) == SMS_TEXT_MAX - 1);
  }
  // There a name of up to 7 characters has room for how much snow, where it is of one day, and one
  // of up to 17 for its day.
  for (size_t nameLength = 0; nameLength <= 31; ++nameLength) {
    const std::string name(nameLength, 'W');
    for (uint16_t hours : {(uint16_t)74, (uint16_t)999}) {
      describeAlert(alertOf(true, hours, 14.3f, 12), name.c_str(), 11.5f, 12.4f, text, sizeof(text), &morning);
      const size_t wide = nameLength + (hours > 99 ? 1 : 0);
      const bool much =
          strstr(text, "V). 0.2 in of snow was forecast for Dec 23. Look for a loose connection.") != nullptr;
      const bool day = strstr(text, "V). Snow was forecast for Dec 23. Look for a loose connection.") != nullptr;
      CHECK(much == (wide <= 7) && day == (wide > 7 && wide <= 17));
      CHECK(much || day || strstr(text, "V). Look for a loose or corroded connection.") != nullptr);
    }
  }
  // A name of up to 20 characters has room for the day of such snow, where it is one day.
  for (size_t nameLength = 0; nameLength <= 31; ++nameLength) {
    const std::string name(nameLength, 'W');
    for (uint16_t hours : {(uint16_t)26, (uint16_t)999}) {
      describeAlert(alertOf(true, hours, 12.7f, 0), name.c_str(), 11.6f, 12.4f, text, sizeof(text), &dusting);
      const bool toldOf = strstr(text, " for Dec 23. Check the panel and its ") != nullptr;
      CHECK(toldOf == (nameLength + (hours > 99 ? 1 : 0) <= 21));
      CHECK(toldOf || strstr(text, "V). Check the panel and its connections.") != nullptr);
    }
  }
  // Any name, any figures: the text fits, in plain ASCII, and names snow only as the forecast does.
  const AlertWeather *const kEvery[] = {&unknown, &cloudy, &noSnow, &snow, &twoDays, &widest, &later, &laterDays,
                                        &widestLater};
  const float kReadings[] = {0.0f, 2.9f, 12.7f, 199.9f, 1e30f, -1e30f};
  const uint16_t kHours[] = {26, 999, 65535};
  for (size_t nameLength = 0; nameLength <= 120; ++nameLength) {
    const std::string name(nameLength, 'W');
    for (size_t w = 0; w < sizeof(kEvery) / sizeof(kEvery[0]); ++w) {
      for (size_t r = 0; r < sizeof(kReadings) / sizeof(kReadings[0]); ++r) {
        for (size_t h = 0; h < sizeof(kHours) / sizeof(kHours[0]); ++h) {
          for (int read = 0; read < 2; ++read) {
            memset(text, 0x7F, sizeof(text));
            describeAlert(alertOf(true, kHours[h], kReadings[r], 0, read == 1), name.c_str(), kReadings[r], NAN, text,
                          sizeof(text), kEvery[w]);
            const size_t length = strnlen(text, sizeof(text));
            CHECK(length > 0 && length < SMS_TEXT_MAX && plainAscii(text));
            CHECK(strstr(text, "no sun") != nullptr && strstr(text, "nan") == nullptr);
            const bool names = strstr(text, "now") != nullptr;  // "snow", "Snow"
            const bool none = strstr(text, "o snow") != nullptr;  // "No snow", "no snow"
            const bool first = strstr(text, ": check for snow first.") != nullptr;
            const uint8_t kind = kEvery[w]->snow;
            CHECK(kind == WEATHER_SNOW || kind == WEATHER_LATE_SNOW ? !none : (names == none));
            CHECK(kind != WEATHER_NOT_KNOWN || !names);
            // To look for snow first is said of all snow of the first day that is told, and of no other.
            CHECK(first == (kind == WEATHER_SNOW && names));
            // Later snow is told with its day and with where to look, but for a text whose voltage
            // was not read, which has no such advice.
            if (kind == WEATHER_LATE_SNOW && names) {
              CHECK(strstr(text, (std::string(" for ") + kEvery[w]->snowDays + ".").c_str()) != nullptr);
              CHECK((strstr(text, ". Check ") != nullptr) == (read == 1));
            }
          }
        }
      }
    }
  }
  // The same with sun in bursts: the text fits, says "no steady sun", and names snow only where it
  // was forecast, with its day and the bursts' own advice. It never says to look for snow first,
  // nor that there was none.
  const uint16_t kMinutes[] = {1, 19, 65535};
  for (size_t nameLength = 0; nameLength <= 120; ++nameLength) {
    const std::string name(nameLength, 'W');
    for (size_t w = 0; w < sizeof(kEvery) / sizeof(kEvery[0]); ++w) {
      for (size_t r = 0; r < sizeof(kReadings) / sizeof(kReadings[0]); ++r) {
        for (size_t h = 0; h < sizeof(kHours) / sizeof(kHours[0]); ++h) {
          for (size_t m = 0; m < sizeof(kMinutes) / sizeof(kMinutes[0]); ++m) {
            memset(text, 0x7F, sizeof(text));
            describeAlert(alertOf(true, kHours[h], 18.5f, kMinutes[m], r % 2 == 0), name.c_str(), kReadings[r], NAN,
                          text, sizeof(text), kEvery[w]);
            const size_t length = strnlen(text, sizeof(text));
            CHECK(length > 0 && length < SMS_TEXT_MAX && plainAscii(text));
            CHECK(strstr(text, "no steady sun") != nullptr && strstr(text, "nan") == nullptr);
            const bool names = strstr(text, "now") != nullptr;  // "snow", "Snow"
            const uint8_t kind = kEvery[w]->snow;
            CHECK(!names || kind == WEATHER_SNOW || kind == WEATHER_LATE_SNOW);
            CHECK(strstr(text, "o snow") == nullptr && strstr(text, "snow first") == nullptr);
            CHECK((strstr(text, "orecast") != nullptr) == names);
            if (names) {
              const std::string end = std::string(" for ") + kEvery[w]->snowDays + ". Look for a loose connection.";
              CHECK(length > end.size() && strcmp(text + length - end.size(), end.c_str()) == 0);
            }
          }
        }
      }
    }
  }
  // A buffer of any size: a whole wording, or a piece of the shortest where that needs more room.
  for (size_t size = 1; size <= sizeof(text); ++size) {
    char small[SMS_TEXT_MAX + 1];
    memset(small, 0x7F, sizeof(small));
    describeAlert(morningOf, "Silas", 11.5f, NAN, small, size, &morning);
    CHECK(small[size] == 0x7F);  // nothing written past the buffer
    const char *const kMorning[] = {
        "Silas: no steady sun on the solar panel for 74 h, only 12 min in bursts (battery 11.5V). "
        "0.2 in of snow was forecast for Dec 23. Look for a loose connection.",
        "Silas: no steady sun on the solar panel for 74 h, only 12 min in bursts (battery 11.5V). "
        "Snow was forecast for Dec 23. Look for a loose connection.",
        "Silas: no steady sun on the solar panel for 74 h, only 12 min in bursts (battery 11.5V). "
        "Look for a loose or corroded connection.",
        "Silas: no steady sun on the solar panel for 74 h, only 12 min in bursts (battery 11.5V)",
        "Solar panel: no steady sun"};
    size_t fitting = 0;
    while (fitting < 4 && strlen(kMorning[fitting]) >= size) {
      ++fitting;
    }
    CHECK_TEXT(small, std::string(kMorning[fitting]).substr(0, size - 1).c_str());
  }
  for (size_t size = 1; size <= sizeof(text); ++size) {
    char small[SMS_TEXT_MAX + 1];
    memset(small, 0x7F, sizeof(small));
    describeAlert(covered, "Silas", 11.9f, 12.4f, small, size, &cloudy);
    CHECK(small[size] == 0x7F);  // nothing written past the buffer
    const std::vector<std::string> &wordings = kTexts[0].wordings;
    size_t fitting = 0;
    while (fitting < wordings.size() && 5 + wordings[fitting].size() >= size) {
      ++fitting;
    }
    const std::string whole = fitting < wordings.size() ? "Silas" + wordings[fitting] : "Solar panel: no sun";
    CHECK_TEXT(small, whole.substr(0, size - 1).c_str());
  }
}

static void testAttentionTexts() {
  char text[ATTENTION_TEXT_MAX];
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  strcpy(text, "x");
  CHECK(!describeAttention(panel, text, sizeof(text)));
  CHECK(text[0] == '\0');
  for (int day = 0; day < 7; ++day) addDay(panel, day, 829);
  CHECK(!describeAttention(panel, text, sizeof(text)));

  addDay(panel, 7, 266);
  addDay(panel, 8, 266);
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel drops out: sun on it for 4.4 h in the last day, 13.8 h is usual");
  char alertText[DROP_ALERT_TEXT_MAX];
  describeDropAlert(panel, "Silas", alertText, sizeof(alertText));
  CHECK_TEXT(alertText,
             "Silas: the solar panel is dropping out. On 2 of the last 3 days it showed sun for less than 60% of the "
             "usual 13.8 h a day (4.4 h in the last day). Cloud alone should not do this: look for a loose or "
             "corroded connection, a failing panel or new shade.");
  // A last day of 20 hours covered: its sun per 24 hours (300 of 1200 minutes is 6.0 h).
  addDay(panel, 9, 300, 1200);
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel drops out: sun on it for 6.0 h in the last day, 13.8 h is usual");
  describeDropAlert(panel, "Silas", alertText, sizeof(alertText));
  CHECK(strstr(alertText, "(6.0 h in the last day)") != nullptr);
  // The newest day was not judged (a day arrived while the alert was still owed): the usual
  // figure alone, in both. Nothing is known of that day's sun, so nothing is said of it.
  addDay(panel, 10, 100, 700);
  describeDropAlert(panel, "Silas", alertText, sizeof(alertText));
  CHECK_TEXT(alertText,
             "Silas: the solar panel is dropping out. On 2 of the last 3 days it showed sun for less than 60% of the "
             "usual 13.8 h a day. Cloud alone should not do this: look for a loose or corroded connection, a failing "
             "panel or new shade.");
  CHECK(strstr(alertText, "in the last day") == nullptr);
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel drops out: 13.8 h of sun a day is usual");
  // A day of no polls at all is not one with no sun either.
  addDay(panel, 10, 0, 0);
  CHECK(panel.usualSunMin > 0 && panel.strip.newest()->seenMin == 0);
  describeDropAlert(panel, "Silas", alertText, sizeof(alertText));
  CHECK(strstr(alertText, "in the last day") == nullptr);
  CHECK(strstr(alertText, "usual 13.8 h a day. Cloud") != nullptr);
  {
    // The dropping out can begin while the newest day was not judged: a short day, a day of 11
    // hours covered, then the short day before the first (late). The alert it then owes says
    // nothing of the newest day's sun.
    ClientPanel late;
    memset(&late, 0, sizeof(late));
    for (int day = 0; day < 7; ++day) addDay(late, day, 829);
    CHECK(addDay(late, 8, 266) == 0);
    CHECK(addDay(late, 9, 600, 660) == 0);
    CHECK(late.usualSunMin == 0 && late.owed == 0);
    CHECK(addDay(late, 7, 266) == CHANGE_DROP_BEGAN);
    CHECK(late.owed == OWED_DROP && !judged(*late.strip.newest()));
    CHECK(late.dropAt == dayEnd(7));  // the late day began it
    describeDropAlert(late, "Silas", alertText, sizeof(alertText));
    CHECK_TEXT(alertText,
               "Silas: the solar panel is dropping out. On 2 of the last 3 days it showed sun for less than 60% of "
               "the usual 13.8 h a day. Cloud alone should not do this: look for a loose or corroded connection, a "
               "failing panel or new shade.");
    // The next day is judged, and is said.
    CHECK(addDay(late, 10, 250) == 0);
    describeDropAlert(late, "Silas", alertText, sizeof(alertText));
    CHECK(strstr(alertText, "usual 13.8 h a day (4.2 h in the last day). Cloud") != nullptr);
  }
  {
    // An alert that is still owed while later days arrive tells of the last 3 days only while 2
    // of them are short (the review's twenty-second round). Two good days that ended 72 hours
    // apart, more than the 60 hours of the last days, do not end the dropping out, and leave no
    // short day among them: the alert then tells of the earlier days. The next good day ends it.
    ClientPanel owed;
    memset(&owed, 0, sizeof(owed));
    for (int day = 0; day < 7; ++day) addDay(owed, day, 829);
    addDay(owed, 7, 266);
    CHECK(addDay(owed, 8, 266) == CHANGE_DROP_BEGAN);
    CHECK(addDay(owed, 9, 829) == 0);
    describeDropAlert(owed, "Silas", alertText, sizeof(alertText));
    CHECK(strstr(alertText, "out. On 2 of the last 3 days it showed sun for less than 60% of the usual 13.8 h a day "
                            "(13.8 h in the last day). Cloud") != nullptr);
    CHECK(addDay(owed, 12, 829) == 0);
    CHECK(owed.status() == STATUS_DROPPING && owed.owed == OWED_DROP);
    describeDropAlert(owed, "Silas", alertText, sizeof(alertText));
    CHECK_TEXT(alertText,
               "Silas: the solar panel is dropping out. Earlier, on 2 of 3 days, it showed sun for less than 60% of "
               "the usual 13.8 h a day (13.8 h in the last day). Cloud alone should not do this: look for a loose or "
               "corroded connection, a failing panel or new shade.");
    CHECK(addDay(owed, 13, 829) == CHANGE_DROP_ENDED && owed.owed == 0);
    // One short day among them, and a day between that is missing (its report was lost), is not
    // 2 either.
    ClientPanel lost;
    memset(&lost, 0, sizeof(lost));
    for (int day = 0; day < 7; ++day) addDay(lost, day, 829);
    addDay(lost, 7, 266);
    CHECK(addDay(lost, 8, 266) == CHANGE_DROP_BEGAN);
    CHECK(addDay(lost, 10, 829) == 0);
    describeDropAlert(lost, "Silas", alertText, sizeof(alertText));
    CHECK(strstr(alertText, "out. Earlier, on 2 of 3 days, it showed sun for less than 60% of the usual 13.8 h a day "
                            "(13.8 h in the last day). Cloud") != nullptr);
    // Nor are days that were not judged: one of them leaves the 2 short days that began it in
    // the last 60 hours, two do not.
    ClientPanel unjudged;
    memset(&unjudged, 0, sizeof(unjudged));
    for (int day = 0; day < 7; ++day) addDay(unjudged, day, 829);
    addDay(unjudged, 7, 266);
    CHECK(addDay(unjudged, 8, 266) == CHANGE_DROP_BEGAN);
    CHECK(addDay(unjudged, 9, 300, 700) == 0);
    describeDropAlert(unjudged, "Silas", alertText, sizeof(alertText));
    CHECK(strstr(alertText, "out. On 2 of the last 3 days it showed sun for less than 60% of the usual 13.8 h a day. "
                            "Cloud") != nullptr);
    CHECK(addDay(unjudged, 10, 300, 700) == 0);
    describeDropAlert(unjudged, "Silas", alertText, sizeof(alertText));
    CHECK_TEXT(alertText,
               "Silas: the solar panel is dropping out. Earlier, on 2 of 3 days, it showed sun for less than 60% of "
               "the usual 13.8 h a day. Cloud alone should not do this: look for a loose or corroded connection, a "
               "failing panel or new shade.");
    // The last days are held against the usual figure the dropping out was said against, as the
    // text names it, and not against the usual figure of the days held now: after a week of short
    // days that is theirs, against which they are not short.
    ClientPanel week;
    memset(&week, 0, sizeof(week));
    for (int day = 0; day < 7; ++day) addDay(week, day, 829);
    for (int day = 7; day < 15; ++day) addDay(week, day, 266);
    CHECK(week.usualSunMin == 829 && week.strip.usualSunMin() == 266 && week.owed == OWED_DROP);
    describeDropAlert(week, "Silas", alertText, sizeof(alertText));
    CHECK(strstr(alertText, "out. On 2 of the last 3 days it showed sun for less than 60% of the usual 13.8 h a day "
                            "(4.4 h in the last day). Cloud") != nullptr);
    // Days on which the sun cannot have been steady (noSteadySun()) count as short in the text:
    // they had less than 60% of the usual sun, though they do not begin a dropping out.
    CHECK(addDay(unjudged, 11, 5) == 0);
    CHECK(addDay(unjudged, 12, 5) == 0);
    describeDropAlert(unjudged, "Silas", alertText, sizeof(alertText));
    CHECK(strstr(alertText, "out. On 2 of the last 3 days it showed sun for less than 60% of the usual 13.8 h a day "
                            "(0.1 h in the last day). Cloud") != nullptr);
  }
  {
    // With no day at all (never so when an alert is owed) there is no last day to tell of.
    ClientPanel none;
    memset(&none, 0, sizeof(none));
    describeDropAlert(none, "Silas", alertText, sizeof(alertText));
    CHECK(strstr(alertText, "usual 0.0 h a day. Cloud") != nullptr);
  }

  // A day without sun is one with under half an hour of it: the text gives the minutes when
  // there were any, per 24 hours covered, as the email alert of a dropping out does in hours.
  uint16_t changes = 0;
  panel.addDay(markOf(dayEnd(11), 1440, 3, 104, 0), 0, &changes);
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "only 3 min of sun on the solar panel in the last day (it read 10.4 V at most)");
  {
    ClientPanel some = panel;
    some.addDay(markOf(dayEnd(12), 1440, 29, 185, 0), 0, &changes);
    CHECK(some.status() == STATUS_DARK_DAY);
    CHECK(describeAttention(some, text, sizeof(text)));
    CHECK_TEXT(text, "only 29 min of sun on the solar panel in the last day (it read 18.5 V at most)");
    // 20 minutes in the 20 hours that polls covered are 24 in a day.
    some.addDay(markOf(dayEnd(13), 1200, 20, 185, 0), 0, &changes);
    CHECK(some.status() == STATUS_DARK_DAY);
    CHECK(describeAttention(some, text, sizeof(text)));
    CHECK_TEXT(text, "only 24 min of sun on the solar panel in the last day (it read 18.5 V at most)");
    some.addDay(markOf(dayEnd(14), 1440, 0, 2, 0), 0, &changes);
    CHECK(some.status() == STATUS_DARK_DAY);
    CHECK(describeAttention(some, text, sizeof(text)));
    CHECK_TEXT(text, "no sun on the solar panel in the last day (it read 0.2 V at most)");
    {
      // One minute is told as that, also of a day that ran on for 50 hours, where a minute per
      // 24 hours covered would round to none: the line says "no sun" only of a report without
      // any (sunPerDay()).
      ClientPanel one = some;
      one.addDay(markOf(dayEnd(15), 1440, 1, 185, 0), 0, &changes);
      CHECK(one.status() == STATUS_DARK_DAY);
      CHECK(describeAttention(one, text, sizeof(text)));
      CHECK_TEXT(text, "only 1 min of sun on the solar panel in the last day (it read 18.5 V at most)");
      one.addDay(markOf(dayEnd(16), 3000, 1, 185, 0), 0, &changes);
      CHECK(one.status() == STATUS_DARK_DAY);
      CHECK(describeAttention(one, text, sizeof(text)));
      CHECK_TEXT(text, "only 1 min of sun on the solar panel in the last day (it read 18.5 V at most)");
      one.addDay(markOf(dayEnd(17), 3000, 0, 185, 0), 0, &changes);
      CHECK(one.status() == STATUS_DARK_DAY);
      CHECK(describeAttention(one, text, sizeof(text)));
      CHECK_TEXT(text, "no sun on the solar panel in the last day (it read 18.5 V at most)");
    }
    // Half an hour is a day with sun, and this one drops out.
    some.addDay(markOf(dayEnd(15), 1440, 30, 185, 0), 0, &changes);
    CHECK(some.status() == STATUS_DROPPING);
  }
  panel.say(dayEnd(11) + 60, 31);
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "no steady sun on the solar panel for 31 h");

  // The longest of each fits its buffer. The alert's is one that tells of the earlier days,
  // which is a character longer than one of the last 3 days.
  ClientPanel wide;
  memset(&wide, 0, sizeof(wide));
  for (int day = 0; day < 6; ++day) {
    wide.addDay(markOf(dayEnd(day), 1440, 1440, 2000, 65535), 0, &changes);
  }
  wide.usualSunMin = 1440;
  CHECK(describeAttention(wide, text, sizeof(text)));
  CHECK(strlen(text) == 80);
  char site[64];
  memset(site, 'W', 63);
  site[63] = '\0';
  memset(alertText, 0x7F, sizeof(alertText));
  describeDropAlert(wide, site, alertText, sizeof(alertText));
  CHECK(strnlen(alertText, sizeof(alertText)) == 309);
  CHECK(strstr(alertText, "out. Earlier, on 2 of 3 days, it showed") != nullptr);
  CHECK(strstr(alertText, "usual 24.0 h a day (24.0 h in the last day). Cloud") != nullptr);
  CHECK(strstr(alertText, "new shade.") != nullptr);
  CHECK(plainAscii(alertText));
  {
    ClientPanel lastThree;
    memset(&lastThree, 0, sizeof(lastThree));
    for (int day = 0; day < 5; ++day) addDay(lastThree, day, 1440);
    addDay(lastThree, 5, 500);
    CHECK(addDay(lastThree, 6, 500) == CHANGE_DROP_BEGAN && lastThree.usualSunMin == 1440);
    CHECK(addDay(lastThree, 7, 1440) == 0);
    memset(alertText, 0x7F, sizeof(alertText));
    describeDropAlert(lastThree, site, alertText, sizeof(alertText));
    CHECK(strnlen(alertText, sizeof(alertText)) == 308);
    CHECK(strstr(alertText, "out. On 2 of the last 3 days it showed") != nullptr);
    CHECK(strstr(alertText, "usual 24.0 h a day (24.0 h in the last day). Cloud") != nullptr);
  }
  wide.addDay(markOf(dayEnd(6), 1440, 0, 2000, 0), 0, &changes);
  CHECK(describeAttention(wide, text, sizeof(text)));
  CHECK(strlen(text) == 67);
  {
    ClientPanel minutes = wide;
    minutes.addDay(markOf(dayEnd(7), 1440, 29, 2000, 0), 0, &changes);
    CHECK(describeAttention(minutes, text, sizeof(text)));
    CHECK(strlen(text) == 79);
  }
  wide.say(dayEnd(6) + 1, 65535);
  CHECK(describeAttention(wide, text, sizeof(text)));
  CHECK_TEXT(text, "no steady sun on the solar panel for 65535 h");
  CHECK(strlen(text) == 44);
  // A buffer too small cuts the text, and does not run over.
  char small[20];
  memset(small, 0x7F, sizeof(small));
  CHECK(describeAttention(wide, small, 10));
  CHECK(strlen(small) == 9 && small[10] == 0x7F);
  describeDropAlert(wide, "Silas", small, 10);
  CHECK(strlen(small) == 9 && small[10] == 0x7F);
  CHECK(!describeAttention(wide, small, 0));

  CHECK(hoursTenths(266) == 44);
  CHECK(hoursTenths(829) == 138);
  CHECK(hoursTenths(0) == 0);
  CHECK(hoursTenths(59) == 10);
  CHECK(hoursTenths(1440) == 240);
  CHECK(hoursTenths(65535) == 10923);
}

// ---------------------------------------------------------------------------------------------
// From the client's polls to the server's status
// ---------------------------------------------------------------------------------------------

// The client: a watch, and the notes it would send.
struct Site {
  Rig rig;
  ClientPanel panel;
  uint32_t clock;       // UTC seconds, in step with the rig's millis
  unsigned texts;
  char lastText[SMS_TEXT_MAX];
  uint16_t lastChanges;

  Site() : clock(kDay0), texts(0), lastChanges(0) {
    memset(&panel, 0, sizeof(panel));
    lastText[0] = '\0';
    rig.start(kNight);
  }

  // One day of polls, the alarm notes they give, and the daily report at its end.
  void day(Profile profile) {
    for (uint32_t minute = 0; minute < 1440; ++minute) {
      rig.nowMs += kMinuteMs;
      clock += 60;
      const Sample s = profile(minute);
      const Change change = rig.poll(s);
      JsonDocument note;
      note["bv"] = tenths(s.batteryVolts);
      if (isfinite(s.panelVolts)) {
        note["av"] = tenths(s.panelVolts);  // as the client: left out when the poll did not read it
      }
      if (!writeAlert(change, note.as<JsonObject>())) {
        continue;
      }
      // Through text, as it goes through Notehub.
      char wire[256];
      serializeJson(note, wire, sizeof(wire));
      JsonDocument received;
      CHECK(deserializeJson(received, wire) == DeserializationError::Ok);
      Alert alert;
      CHECK(readAlert(received.as<JsonObjectConst>(), &alert));
      describeAlert(alert, "Silas", received["bv"] | 0.0f, received["av"] | (float)NAN, lastText,
                    sizeof(lastText));
      ++texts;
      panel.say(clock, alert.dark ? (alert.hours > 0 ? alert.hours : 1) : 0);
    }
    JsonDocument report;
    writeDay(rig.watch.today(), rig.watch.alert(), rig.watch.darkSec(), report["solar"]["panel"].to<JsonObject>());
    rig.watch.finishDay(rig.nowMs);
    char wire[256];
    serializeJson(report, wire, sizeof(wire));
    JsonDocument received;
    CHECK(deserializeJson(received, wire) == DeserializationError::Ok);
    DayMark mark;
    uint16_t darkHours = 0;
    CHECK(readDay(received["solar"]["panel"].as<JsonObjectConst>(), clock, &mark, &darkHours));
    CHECK(panel.addDay(mark, darkHours, &lastChanges));
  }
};

static void testDeadPanelEndToEnd() {
  Site site;
  for (int i = 0; i < 6; ++i) {
    site.day(healthyDay);
    CHECK(site.panel.status() == STATUS_OK);
  }
  CHECK(site.texts == 0);
  CHECK(site.panel.strip.newest()->sunMin == 600 && site.panel.strip.newest()->seenMin == 1440);

  // The fuse opens in the night after day 6. The last sun was 7 hours before the report.
  site.day(deadDay);
  // 26 hours after the last sun is 19 hours into this day: one text.
  CHECK(site.texts == 1);
  CHECK_TEXT(site.lastText, "Silas: no sun on the solar panel for 26 h: it read 0.2V at most (battery 12.6V). "
                            "Check its fuse, breaker and cable.");
  // The daily report 5 hours later says the same, should the text have been lost.
  CHECK(site.panel.status() == STATUS_NO_SUN);
  CHECK(site.panel.darkHours == 31);
  CHECK(site.panel.strip.newest()->sunMin == 0 && site.panel.strip.newest()->maxVTenths == 2);
  char text[ATTENTION_TEXT_MAX];
  CHECK(describeAttention(site.panel, text, sizeof(text)));
  CHECK_TEXT(text, "no steady sun on the solar panel for 31 h");
  CHECK(site.lastChanges == 0);

  // Two more days: a text a day.
  site.day(deadDay);
  CHECK(site.texts == 2);
  CHECK(strstr(site.lastText, "for 50 h") != nullptr);
  site.day(deadDay);
  CHECK(site.texts == 3);
  CHECK(site.panel.darkHours == 79);

  // The fuse is replaced: ten minutes into the sun, a text says so.
  site.day(healthyDay);
  CHECK(site.texts == 4);
  CHECK_TEXT(site.lastText, "Silas: sun on the solar panel again after 86 h (panel 18.5V, battery 13.6V).");
  CHECK(site.panel.status() == STATUS_OK);
  CHECK(site.panel.darkHours == 0);
  CHECK(!describeAttention(site.panel, text, sizeof(text)));
  // And nothing after that: the days without sun are not a panel that drops out.
  for (int i = 0; i < 20; ++i) {
    site.day(healthyDay);
    CHECK(site.lastChanges == 0);
    CHECK(site.panel.status() == STATUS_OK);
  }
  CHECK(site.texts == 4);
}

// The panel's fuse opens, and from then on the solar reader takes no panel voltage (a count
// under zero, which it reads as unsigned, is out of its range): the polls go on without one.
static Sample openFuseDay(uint32_t) { return sampleOf(12.6f, NAN, 0.0f); }
// When the sun is back, only the current shows it.
static Sample currentOnlyDay(uint32_t minute) {
  return minute >= 420 && minute < 1020 ? sampleOf(13.4f, NAN, 2.0f) : sampleOf(12.7f, NAN, 0.0f);
}

static void testReadingsNotTakenEndToEnd() {
  Site site;
  for (int i = 0; i < 6; ++i) {
    site.day(healthyDay);
  }
  CHECK(site.texts == 0);
  // 26 hours after the last sun, 19 hours into the day: one text, as for a panel that reads 0 V.
  site.day(openFuseDay);
  CHECK(site.texts == 1);
  CHECK_TEXT(site.lastText, "Silas: no sun on the solar panel for 26 h: it read 0.0V at most (battery 12.6V). "
                            "Check its fuse, breaker and cable.");
  CHECK(site.panel.status() == STATUS_NO_SUN);
  CHECK(site.panel.darkHours == 31);
  CHECK(site.panel.strip.newest()->seenMin == 1440 && site.panel.strip.newest()->sunMin == 0);
  CHECK(site.panel.strip.newest()->maxVTenths == 0);
  // The sun is back, by the current: the text has no panel voltage to name.
  site.day(currentOnlyDay);
  CHECK(site.texts == 2);
  CHECK_TEXT(site.lastText, "Silas: sun on the solar panel again after 38 h (battery 13.4V).");
  CHECK(site.panel.status() == STATUS_OK);
  CHECK(site.panel.darkHours == 0);
  CHECK(site.panel.strip.newest()->seenMin == 1440 && site.panel.strip.newest()->sunMin == 600);
  CHECK(site.panel.strip.newest()->maxVTenths == 0 && site.panel.strip.newest()->bestWTenths == 268);
}

static void testDroppingPanelEndToEnd() {
  Site site;
  for (int i = 0; i < 6; ++i) {
    site.day(healthyDay);
  }
  site.day(droppingDay);
  CHECK(site.lastChanges == 0);
  CHECK(site.panel.strip.newest()->sunMin == 240);
  site.day(droppingDay);
  CHECK(site.lastChanges == CHANGE_DROP_BEGAN);
  CHECK(site.panel.status() == STATUS_DROPPING);
  char text[ATTENTION_TEXT_MAX];
  CHECK(describeAttention(site.panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel drops out: sun on it for 4.0 h in the last day, 10.0 h is usual");
  // The client has nothing to send a text about: the panel shows steady sun every day.
  CHECK(site.texts == 0);
  site.day(healthyDay);
  CHECK(site.lastChanges == 0);
  site.day(healthyDay);
  CHECK(site.lastChanges == CHANGE_DROP_ENDED);
  CHECK(site.panel.status() == STATUS_OK);
}

// The panel's connection holds for 20 minutes a day, at noon.
static Sample twentyMinuteDay(uint32_t minute) { return minute >= 720 && minute < 740 ? kSun : kDead; }

// What the client's alarm cannot tell of, the server's days do: 20 minutes of steady sun a day
// start the alarm's 26 hours over every day.
static void testTwentyMinutesADayEndToEnd() {
  Site site;
  for (int i = 0; i < 6; ++i) {
    site.day(healthyDay);
  }
  site.day(twentyMinuteDay);
  CHECK(site.texts == 0 && site.lastChanges == 0);
  CHECK(site.panel.strip.newest()->sunMin == 20 && site.panel.strip.newest()->seenMin == 1440);
  CHECK(site.panel.status() == STATUS_DARK_DAY);
  char text[ATTENTION_TEXT_MAX];
  CHECK(describeAttention(site.panel, text, sizeof(text)));
  CHECK_TEXT(text, "only 20 min of sun on the solar panel in the last day (it read 18.5 V at most)");
  // The second such day begins the dropping out, and the server's email goes out.
  site.day(twentyMinuteDay);
  CHECK(site.texts == 0);
  CHECK(site.lastChanges == CHANGE_DROP_BEGAN);
  CHECK(site.panel.owed == OWED_DROP && site.panel.usualSunMin == 600);
  char alertText[DROP_ALERT_TEXT_MAX];
  describeDropAlert(site.panel, "Silas", alertText, sizeof(alertText));
  CHECK_TEXT(alertText, "Silas: the solar panel is dropping out. On 2 of the last 3 days it showed sun for less than "
                        "60% of the usual 10.0 h a day (0.3 h in the last day). Cloud alone should not do this: "
                        "look for a loose or corroded connection, a failing panel or new shade.");
  // Two weeks of it: the client never has anything to say, and the longest time without steady
  // sun stays under a day.
  for (int i = 0; i < 14; ++i) {
    site.day(twentyMinuteDay);
    CHECK(site.lastChanges == 0);
    CHECK(site.rig.watch.darkSec() == 700 * 60);
  }
  CHECK(site.texts == 0 && !site.rig.watch.alert());
  CHECK(site.panel.usualSunMin == 600 && site.panel.darkHours == 0);
}

// A connection that holds for some minutes around the daily report, in a pattern of three days:
// ten minutes before a report and a minute after it, then five before the next and six after,
// then a minute before the third and ten after. Each stretch is eleven minutes of sun in a row.
static Sample acrossReportDayA(uint32_t minute) { return minute < 10 || minute >= 1430 ? kSun : kDead; }
static Sample acrossReportDayB(uint32_t minute) { return minute < 1 || minute >= 1435 ? kSun : kDead; }
static Sample acrossReportDayC(uint32_t minute) { return minute < 6 || minute >= 1439 ? kSun : kDead; }

// Sun that lies across the daily report (the review's sixth round). Were each of these
// stretches steady sun, the client's alarm would never come, and the server would leave two days
// in three to that alarm, as days with under ten minutes of sun: nobody would be told. A run of
// sun starts over with the day, so none of them is steady, and the alarm comes.
static void testSunAcrossTheReportEndToEnd() {
  Site site;
  for (int i = 0; i < 6; ++i) {
    site.day(healthyDay);
  }
  site.day(acrossReportDayA);
  // 26 hours after the last steady sun, which was 7 hours before the sixth report.
  CHECK(site.texts == 1 && site.rig.dark == 1);
  CHECK_TEXT(site.lastText, "Silas: no steady sun on the solar panel for 26 h, only 10 min in bursts (battery 12.6V). "
                            "Look for a loose or corroded connection.");
  CHECK(site.panel.strip.newest()->sunMin == 20);
  CHECK(site.panel.status() == STATUS_NO_SUN && site.panel.darkHours == 31);
  site.day(acrossReportDayB);
  CHECK(site.panel.strip.newest()->sunMin == 6);
  site.day(acrossReportDayC);
  CHECK(site.panel.strip.newest()->sunMin == 7);
  CHECK(site.rig.stillDark == 2 && site.rig.back == 0 && site.texts == 3);
  CHECK(site.panel.status() == STATUS_NO_SUN && site.panel.darkHours == 79);
  for (int i = 0; i < 2; ++i) {
    site.day(acrossReportDayA);
    site.day(acrossReportDayB);
    site.day(acrossReportDayC);
  }
  CHECK(site.rig.dark == 1 && site.rig.stillDark == 8 && site.rig.back == 0);
  CHECK(site.rig.watch.alert() && site.panel.status() == STATUS_NO_SUN);
}

// The panel is dead until noon, and repaired then.
static Sample repairedAtNoonDay(uint32_t minute) {
  if (minute < 720) return kDead;
  return minute < 1020 ? kSun : kNight;
}

// Days without any sun stay the alarm's, also once the alarm is over: a panel that was dead for
// three days and is repaired at noon has a short day behind it, and is not one that drops out.
static void testRepairedAtNoonEndToEnd() {
  Site site;
  for (int i = 0; i < 6; ++i) {
    site.day(healthyDay);
  }
  for (int i = 0; i < 3; ++i) {
    site.day(deadDay);
    CHECK(site.lastChanges == 0);
  }
  CHECK(site.texts == 3);
  CHECK(site.panel.status() == STATUS_NO_SUN && site.panel.darkHours == 79);
  site.day(repairedAtNoonDay);
  CHECK(site.texts == 4);
  CHECK_TEXT(site.lastText, "Silas: sun on the solar panel again after 91 h (panel 18.5V, battery 13.6V).");
  // The day of the repair had half the usual sun, and the two before it none: the alarm told of
  // those, and no email says "dropping out" on the day the panel is back.
  CHECK(site.panel.strip.newest()->sunMin == 300);
  CHECK(site.panel.strip.usualSunMin() == 600);
  CHECK(site.lastChanges == 0);
  CHECK(site.panel.status() == STATUS_OK && site.panel.darkHours == 0 && site.panel.owed == 0);
  for (int i = 0; i < 5; ++i) {
    site.day(healthyDay);
    CHECK(site.lastChanges == 0);
    CHECK(site.panel.status() == STATUS_OK);
  }
  CHECK(site.texts == 4);
}

// A client whose daily report is made at noon: sun for the five hours before each report and for
// the five after it.
static Sample noonReportDay(uint32_t minute) { return minute < 300 || minute >= 1140 ? kSun : kNight; }

// One day without sun between days with sun, at such a client. The time without steady sun is
// that day's 24 hours and the ten minutes it takes the sun to be steady after it, which stays
// under the alarm's 26 hours. The day does not count toward a dropping out either (noSteadySun()).
// So no alert tells of it: the daily email's line and the badge do, until the next report. Two
// such days in a row are the alarm's. (With the report at night the nights before and after a
// single day make up the hours, and the alarm comes 19 hours into it: testDeadPanelEndToEnd().)
static void testOneDarkDayWithReportsAtNoonEndToEnd() {
  Site site;
  for (int i = 0; i < 6; ++i) {
    site.day(noonReportDay);
    CHECK(site.panel.status() == STATUS_OK);
  }
  CHECK(site.texts == 0 && site.panel.strip.newest()->sunMin == 600);
  CHECK(site.rig.watch.darkSec() == 0);
  site.day(deadDay);
  CHECK(site.texts == 0 && !site.rig.watch.alert() && site.rig.events() == 0);
  CHECK(site.rig.watch.darkSec() == 24 * kHourSec);
  CHECK(site.panel.strip.newest()->sunMin == 0 && site.panel.strip.newest()->seenMin == 1440);
  CHECK(site.lastChanges == 0 && site.panel.owed == 0 && site.panel.darkHours == 0);
  CHECK(site.panel.status() == STATUS_DARK_DAY);
  char text[ATTENTION_TEXT_MAX];
  CHECK(describeAttention(site.panel, text, sizeof(text)));
  CHECK_TEXT(text, "no sun on the solar panel in the last day (it read 0.2 V at most)");
  // The sun is steady again ten minutes into the next day: nothing was said, and nothing is.
  site.day(noonReportDay);
  CHECK(site.texts == 0 && site.rig.events() == 0 && site.lastChanges == 0);
  CHECK(site.panel.status() == STATUS_OK && site.panel.owed == 0);
  CHECK(!describeAttention(site.panel, text, sizeof(text)));
  for (int i = 0; i < 3; ++i) {
    site.day(noonReportDay);
    CHECK(site.texts == 0 && site.lastChanges == 0 && site.panel.status() == STATUS_OK);
  }
  // Two such days in a row: the alarm comes 26 hours after the last steady sun, two hours into
  // the second.
  site.day(deadDay);
  CHECK(site.texts == 0 && site.panel.status() == STATUS_DARK_DAY);
  site.day(deadDay);
  CHECK(site.texts == 1 && site.rig.dark == 1);
  CHECK_TEXT(site.lastText, "Silas: no sun on the solar panel for 26 h: it read 0.2V at most (battery 12.6V). "
                            "Check its fuse, breaker and cable.");
  CHECK(site.panel.status() == STATUS_NO_SUN && site.panel.darkHours == 48);
  CHECK(site.lastChanges == 0);
}

// The client's flash copy as the client sketch makes it: at the day's end, at an event, and
// every 6 hours since the last copy or the start (PANEL_DAY_SAVE_INTERVAL_MS). A restart has the
// watch as its last copy had it. The panel is dead from the end of a healthy day, and the client
// restarts every `upMinutes` (0: never). The minutes of polls until the alarm, 0 when it has not
// come after `maxMinutes`.
static unsigned minutesUntilDarkAlarm(unsigned upMinutes, unsigned maxMinutes) {
  Rig rig;
  rig.start(kNight);
  runDay(rig, healthyDay);
  rig.watch.finishDay(rig.nowMs);
  JsonDocument saved;
  writeState(rig.watch, saved.to<JsonObject>());
  unsigned sinceCopy = 0;
  unsigned up = 0;
  for (unsigned minute = 1; minute <= maxMinutes; ++minute) {
    rig.run(kDead, 1);
    if (rig.dark != 0) {
      return minute;
    }
    ++sinceCopy;
    ++up;
    if (minute % 1440 == 0) {
      rig.watch.finishDay(rig.nowMs);
    }
    if (minute % 1440 == 0 || sinceCopy >= 360) {
      saved.clear();
      writeState(rig.watch, saved.to<JsonObject>());
      sinceCopy = 0;
    }
    if (upMinutes != 0 && up >= upMinutes) {
      Rig next(rig.nowMs % 1000);
      CHECK(readState(saved.as<JsonObjectConst>(), &next.watch));
      rig = next;
      rig.start(kDead);
      up = 0;
      sinceCopy = 0;
    }
  }
  return 0;
}

static void testRestartsEndToEnd() {
  // Without a restart the alarm comes 26 hours after the last steady sun, which was 7 hours
  // before the healthy day's end: 19 hours of polls into the dead panel's time.
  CHECK(minutesUntilDarkAlarm(0, 10 * 1440) == 19 * 60);
  // A client that restarts every 8 hours (a flat battery cycling) loses the 2 hours since its
  // copy each time: the alarm still comes, later by what the restarts lose.
  CHECK(minutesUntilDarkAlarm(480, 10 * 1440) == 23 * 60);
  // One that restarts every 5 hours never makes the copy of the 6 hours. It keeps what the day's
  // end copied: of each day the time since the restart before the report. The alarm comes on the
  // sixth day, 4 hours into it. (Its days are not judged by the server either: polls cover under
  // 20 hours of each, as far as the copies have them.)
  CHECK(minutesUntilDarkAlarm(300, 10 * 1440) == 5 * 1440 + 4 * 60);
  // And one that restarts every hour keeps of each day the hour before the report: the restart
  // of that minute comes after the day's end has made its copy. An hour a day on top of the 7
  // hours brings the alarm in the first hour of the nineteenth day, and not in the ten days of
  // the runs above. (With restarts that fall earlier before the report, less of each day is
  // kept, and the alarm comes later still.)
  CHECK(minutesUntilDarkAlarm(60, 10 * 1440) == 0);
  CHECK(minutesUntilDarkAlarm(60, 18 * 1440) == 0);
  CHECK(minutesUntilDarkAlarm(60, 30 * 1440) == 18 * 1440 + 60);
}

// ---------------------------------------------------------------------------------------------
// Sun at single polls
// ---------------------------------------------------------------------------------------------

static void testSunMinutes() {
  // Minutes go to the nearest, and any sun at all is a minute of it at the least.
  CHECK(minutesOf(0) == 0 && minutesOf(29) == 0 && minutesOf(30) == 1 && minutesOf(89) == 1 && minutesOf(90) == 2);
  CHECK(sunMinutesOf(0) == 0);
  CHECK(sunMinutesOf(1) == 1);
  CHECK(sunMinutesOf(29) == 1);
  CHECK(sunMinutesOf(30) == 1);
  CHECK(sunMinutesOf(89) == 1);
  CHECK(sunMinutesOf(90) == 2);
  CHECK(sunMinutesOf(36749) == 612);
  CHECK(sunMinutesOf(0xFFFFFFFFUL) == minutesOf(0xFFFFFFFFUL));

  // The day of the daily report: a second of sun is a minute of it, and none is none.
  Day day;
  memset(&day, 0, sizeof(day));
  day.seenSec = 86400;
  day.sunSec = 1;
  day.panelMaxV = 18.5f;
  char text[128];
  {
    JsonDocument doc;
    writeDay(day, false, 0, doc.to<JsonObject>());
    serializeJson(doc, text, sizeof(text));
    CHECK_TEXT(text, "{\"seen\":1440,\"sun\":1,\"vMax\":18.5,\"wMax\":0}");
    day.sunSec = 29;
    writeDay(day, false, 0, doc.to<JsonObject>());
    CHECK(doc["sun"].as<int>() == 1);
    day.sunSec = 0;
    writeDay(day, false, 0, doc.to<JsonObject>());
    CHECK(doc["sun"].as<int>() == 0);
  }
  // Never more sun than time, which the server's reader refuses: of a day that polls covered
  // for under half a minute, whatever its sun, and of one they covered for a minute.
  const uint32_t kSeen[] = {0, 1, 29, 30, 59, 60, 89, 90, 149};
  for (size_t i = 0; i < sizeof(kSeen) / sizeof(kSeen[0]); ++i) {
    for (uint32_t sun = 0; sun <= kSeen[i]; ++sun) {
      day.seenSec = kSeen[i];
      day.sunSec = sun;
      JsonDocument doc;
      writeDay(day, false, 0, doc.to<JsonObject>());
      CHECK(doc["sun"].as<uint32_t>() <= doc["seen"].as<uint32_t>());
      CHECK(doc["seen"].as<uint32_t>() == minutesOf(kSeen[i]));
      CHECK(doc["sun"].as<uint32_t>() == (sunMinutesOf(sun) < minutesOf(kSeen[i]) ? sunMinutesOf(sun) : minutesOf(kSeen[i])));
      DayMark mark;
      uint16_t dark = 0;
      CHECK(readDay(doc.as<JsonObjectConst>(), 5, &mark, &dark));
    }
  }
  day.seenSec = 29;
  day.sunSec = 29;
  {
    JsonDocument doc;
    writeDay(day, false, 0, doc.to<JsonObject>());
    CHECK(doc["seen"].as<int>() == 0 && doc["sun"].as<int>() == 0);
  }

  // The alarm: a second of sun is "sunM" 1, and without any the note has no "sunM".
  Change change;
  change.event = EVENT_DARK;
  change.darkSec = 26 * kHourSec;
  change.panelMaxV = 18.5f;
  change.voltsRead = true;
  const uint32_t kSun[] = {1, 10, 25, 29, 30, 89};
  for (size_t i = 0; i < sizeof(kSun) / sizeof(kSun[0]); ++i) {
    change.sunSec = kSun[i];
    JsonDocument doc;
    CHECK(writeAlert(change, doc.to<JsonObject>()));
    serializeJson(doc, text, sizeof(text));
    CHECK_TEXT(text, "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":18.5,\"sunM\":1}");
  }
  change.sunSec = 90;
  {
    JsonDocument doc;
    CHECK(writeAlert(change, doc.to<JsonObject>()));
    CHECK(doc["sunM"].as<int>() == 2);
  }
  change.sunSec = 0;
  {
    JsonDocument doc;
    CHECK(writeAlert(change, doc.to<JsonObject>()));
    serializeJson(doc, text, sizeof(text));
    CHECK_TEXT(text, "{\"alert\":\"panel_dark\",\"h\":26,\"avMax\":18.5}");
  }
}

// The text the server makes of an alarm, through the note's text as it goes through Notehub.
static void alarmText(const Change &change, const Sample &atPoll, char *out, size_t size) {
  JsonDocument note;
  note["bv"] = tenths(atPoll.batteryVolts);
  note["av"] = tenths(atPoll.panelVolts);
  CHECK(writeAlert(change, note.as<JsonObject>()));
  char wire[256];
  serializeJson(note, wire, sizeof(wire));
  JsonDocument received;
  CHECK(deserializeJson(received, wire) == DeserializationError::Ok);
  Alert alert;
  CHECK(readAlert(received.as<JsonObjectConst>(), &alert));
  describeAlert(alert, "Silas", received["bv"] | 0.0f, received["av"] | (float)NAN, out, size);
}

static void testSunAtPollsThatStandForNoTime() {
  char text[SMS_TEXT_MAX];
  const Sample bright = sampleOf(13.6f, 19.0f, 3.0f);

  // An RS-485 link that works by night and brings one poll in twenty by day. The polls of the
  // day come 20 minutes apart, so each stands for no time: no steady sun is seen, the 14 hours
  // of the night before stay, and 12 hours into the next night the alarm comes. Every one of
  // the day's polls read sun on the panel, and the alarm says so: "no sun ... part of it may
  // have failed" would send someone to change a panel that reads 19 V and charges at 3 A.
  Rig rig;
  rig.start(kNight);
  rig.run(kNight, 14 * 60);
  rig.every(20 * kMinuteMs, bright, 30);
  CHECK(rig.watch.darkSec() == 14 * kHourSec);
  CHECK(rig.watch.today().seenSec == 14 * kHourSec);
  CHECK(rig.watch.today().sunSec == 30);
  CHECK(rig.watch.state().windowSunSec == 30);
  rig.run(kNight, 12 * 60 - 1);
  CHECK(rig.dark == 0);
  rig.run(kNight, 1);
  CHECK(rig.dark == 1);
  CHECK(rig.last.darkSec == 26 * kHourSec);
  CHECK(rig.last.sunSec == 30);
  CHECK(near(rig.last.panelMaxV, 19.0, 1e-4));
  alarmText(rig.last, kNight, text, sizeof(text));
  CHECK_TEXT(text, "Silas: no steady sun on the solar panel for 26 h, only 1 min in bursts (battery 12.8V). "
                   "Look for a loose or corroded connection.");
  // The next day is the same, and the repeat says the same of it.
  rig.run(kNight, 2 * 60);
  rig.every(20 * kMinuteMs, bright, 30);
  rig.run(kNight, 22 * 60 - 1);
  CHECK(rig.stillDark == 0);
  rig.run(kNight, 1);
  CHECK(rig.stillDark == 1);
  CHECK(rig.last.sunSec == 30);
  alarmText(rig.last, kNight, text, sizeof(text));
  CHECK_TEXT(text, "Silas: no steady sun on the solar panel for 50 h, only 1 min in bursts (battery 12.8V). "
                   "Look for a loose or corroded connection.");

  // One reading with sun, the first after 20 minutes without a poll, in the day before the
  // alarm of a panel that is otherwise dead.
  Rig once;
  once.start(kNight);
  once.run(kDead, 10 * 60);
  once.after(20 * kMinuteMs, kSun);
  CHECK(once.watch.state().windowSunSec == 1);
  CHECK(once.watch.darkSec() == 10 * kHourSec);
  once.run(kDead, 16 * 60 - 1);
  CHECK(once.dark == 0);
  once.run(kDead, 1);
  CHECK(once.dark == 1);
  CHECK(once.last.sunSec == 1);
  CHECK(near(once.last.panelMaxV, 18.5, 1e-4));
  alarmText(once.last, kDead, text, sizeof(text));
  CHECK_TEXT(text, "Silas: no steady sun on the solar panel for 26 h, only 1 min in bursts (battery 12.6V). "
                   "Look for a loose or corroded connection.");
  // Without that reading the same panel is one without sun.
  Rig never;
  never.start(kNight);
  never.run(kDead, 10 * 60);
  never.after(20 * kMinuteMs, kDead);
  never.run(kDead, 16 * 60);
  CHECK(never.dark == 1);
  CHECK(never.last.sunSec == 0);
  alarmText(never.last, kDead, text, sizeof(text));
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 26 h: it read 0.2V at most (battery 12.6V). "
                   "Check its fuse, breaker and cable.");

  // Polls 10 seconds apart, and one of them with sun: 10 seconds of it, under half a minute.
  // And polls 25 seconds apart.
  const uint32_t kApartMs[] = {10000UL, 25000UL};
  for (size_t i = 0; i < 2; ++i) {
    const uint32_t polls = 26UL * 3600000UL / kApartMs[i];
    Rig fast;
    fast.start(kNight);
    fast.every(kApartMs[i], kDead, polls / 2);
    fast.after(kApartMs[i], kSun);
    fast.every(kApartMs[i], kDead, polls - polls / 2 - 2);
    CHECK(fast.dark == 0);
    fast.after(kApartMs[i], kDead);
    CHECK(fast.dark == 1);
    CHECK(fast.last.sunSec == kApartMs[i] / 1000UL);
    alarmText(fast.last, kDead, text, sizeof(text));
    CHECK_TEXT(text, "Silas: no steady sun on the solar panel for 26 h, only 1 min in bursts (battery 12.6V). "
                     "Look for a loose or corroded connection.");
  }

  // The same for the day of the daily report, and for the daily email's line of it.
  Rig day;
  day.start(kNight);
  day.run(kDead, 12 * 60);
  day.after(20 * kMinuteMs, kSun);
  day.run(kDead, 12 * 60);
  CHECK(day.watch.today().seenSec == 24 * kHourSec && day.watch.today().sunSec == 1);
  CHECK(day.events() == 0);
  JsonDocument report;
  writeDay(day.watch.today(), day.watch.alert(), day.watch.darkSec(), report.to<JsonObject>());
  char wire[128];
  serializeJson(report, wire, sizeof(wire));
  CHECK_TEXT(wire, "{\"seen\":1440,\"sun\":1,\"vMax\":18.5,\"wMax\":32.6}");
  DayMark mark;
  uint16_t darkHours = 0;
  CHECK(readDayText(wire, dayEnd(1), &mark, &darkHours));
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  uint16_t changes = 0;
  CHECK(panel.addDay(mark, darkHours, &changes));
  CHECK(panel.status() == STATUS_DARK_DAY);
  char line[ATTENTION_TEXT_MAX];
  CHECK(describeAttention(panel, line, sizeof(line)));
  CHECK_TEXT(line, "only 1 min of sun on the solar panel in the last day (it read 18.5 V at most)");
  JsonDocument badge;
  CHECK(writeStatus(panel, badge.to<JsonObject>()));
  CHECK(badge["sun"].as<int>() == 1);

  // Never more sun than time, in the day and in the alarm's day: the flash copy's reader goes
  // by that. A day that begins with polls that stand for no time has seen nothing yet, ...
  Rig gaps;
  gaps.start(kSun);
  gaps.every(20 * kMinuteMs, kSun, 5);
  CHECK(gaps.watch.today().seenSec == 0 && gaps.watch.today().sunSec == 0);
  // (That is the one case in which sun at a poll goes uncounted. When no later poll of the day
  // shows any, the day is told as one without sun.)
  {
    Rig first;
    first.start(kSun);
    first.run(kDead, 24 * 60);
    CHECK(first.watch.today().seenSec == 24 * kHourSec && first.watch.today().sunSec == 0);
    JsonDocument told;
    writeDay(first.watch.today(), first.watch.alert(), first.watch.darkSec(), told.to<JsonObject>());
    CHECK(told["seen"].as<int>() == 1440 && told["sun"].as<int>() == 0);
  }
  // ... and after a minute of polls, sixty-one such polls are sixty seconds of sun.
  gaps.run(kDead, 1);
  gaps.every(20 * kMinuteMs, kSun, 59);
  CHECK(gaps.watch.today().seenSec == 60 && gaps.watch.today().sunSec == 59);
  gaps.every(20 * kMinuteMs, kSun, 2);
  CHECK(gaps.watch.today().seenSec == 60 && gaps.watch.today().sunSec == 60);
  {
    JsonDocument doc;
    writeState(gaps.watch, doc.to<JsonObject>());
    Watch back;
    CHECK(readState(doc.as<JsonObjectConst>(), &back));
  }
  // The alarm's day holds no more sun than the time without steady sun.
  State full;
  memset(&full, 0, sizeof(full));
  full.day.seenSec = 3 * kHourSec;
  full.day.sunSec = 2 * kHourSec;
  full.darkSec = DARK_SETTLE_SEC;
  full.windowSunSec = DARK_SETTLE_SEC - 1;
  Rig window;
  window.watch.restore(full);
  window.start(kSun);
  CHECK(window.watch.state().windowSunSec == DARK_SETTLE_SEC);
  window.after(20 * kMinuteMs, kSun);
  CHECK(window.watch.state().windowSunSec == DARK_SETTLE_SEC);
  CHECK(window.watch.darkSec() == DARK_SETTLE_SEC);
  CHECK(window.watch.today().sunSec == 2 * kHourSec + 2);
  {
    JsonDocument doc;
    writeState(window.watch, doc.to<JsonObject>());
    Watch back;
    CHECK(readState(doc.as<JsonObjectConst>(), &back));
    CHECK(back.state().windowSunSec == DARK_SETTLE_SEC);
  }
  // Before the alarm's day begins (two hours in), sun at such a poll is the day's alone.
  State young;
  memset(&young, 0, sizeof(young));
  young.day.seenSec = kHourSec;
  young.darkSec = DARK_SETTLE_SEC - 1;
  Rig early;
  early.watch.restore(young);
  early.start(kSun);
  CHECK(early.watch.state().windowSunSec == 0);
  CHECK(early.watch.today().sunSec == 1);

  // Polls that come less than a second apart: one with sun, in a second that is not full
  // yet, is a second of sun all the same.
  Rig quick;
  quick.start(kDead);
  quick.run(kDead, 1);
  quick.after(400, kSun);
  CHECK(quick.watch.today().seenSec == 60 && quick.watch.today().sunSec == 1);
  quick.after(400, kDead);
  quick.after(400, kDead);
  CHECK(quick.watch.today().seenSec == 61 && quick.watch.today().sunSec == 1);
}

// ---------------------------------------------------------------------------------------------
// The end of a long time without steady sun
// ---------------------------------------------------------------------------------------------

// Sun for a quarter of an hour, none for the next, all day.
static Sample brokenDay(uint32_t minute) {
  return minute >= 420 && minute < 1020 && ((minute - 420) / 15) % 2 == 0 ? kSun : kNight;
}

static void testEndedLongDark() {
  CHECK(!endedLongDark(0, 0));
  CHECK(!endedLongDark(60, 0));
  CHECK(!endedLongDark(DARK_SETTLE_SEC - 1, 0));
  CHECK(endedLongDark(DARK_SETTLE_SEC, 0));
  CHECK(endedLongDark(DARK_ALERT_SEC, 0));
  CHECK(endedLongDark(0xFFFFFFFFUL, 0));
  CHECK(!endedLongDark(DARK_SETTLE_SEC, 1));
  CHECK(!endedLongDark(DARK_SETTLE_SEC, DARK_SETTLE_SEC + 60));
  CHECK(!endedLongDark(DARK_ALERT_SEC, DARK_ALERT_SEC));
  CHECK(!endedLongDark(0xFFFFFFFFUL, 0xFFFFFFFFUL));

  // Healthy days: once a day, at the poll that makes the morning's sun steady, and that poll
  // gives no event. The flash copy written then holds no time without sun.
  Rig rig;
  rig.start(kNight);
  unsigned ended = 0;
  for (int d = 0; d < 7; ++d) {
    for (uint32_t minute = 0; minute < 1440; ++minute) {
      const uint32_t before = rig.watch.darkSec();
      rig.nowMs += kMinuteMs;
      const Change change = rig.poll(healthyDay(minute));
      if (endedLongDark(before, rig.watch.darkSec())) {
        ++ended;
        CHECK(minute == 430);
        CHECK(change.event == EVENT_NONE);
        CHECK(before >= 7 * kHourSec);
        JsonDocument doc;
        writeState(rig.watch, doc.to<JsonObject>());
        CHECK(doc["dark"].as<uint32_t>() == 0 && doc["dSun"].as<uint32_t>() == 0);
      }
    }
    rig.watch.finishDay(rig.nowMs);
  }
  CHECK(ended == 7);
  CHECK(rig.events() == 0);

  // Broken weather ends a time without steady sun twenty times a day. Only the first of them,
  // the night's, is a long one.
  Rig broken;
  broken.start(kNight);
  unsigned long ends = 0;
  ended = 0;
  for (int d = 0; d < 3; ++d) {
    for (uint32_t minute = 0; minute < 1440; ++minute) {
      const uint32_t before = broken.watch.darkSec();
      broken.nowMs += kMinuteMs;
      broken.poll(brokenDay(minute));
      if (before > 0 && broken.watch.darkSec() == 0) {
        ++ends;
      }
      if (endedLongDark(before, broken.watch.darkSec())) {
        ++ended;
        CHECK(minute == 430);
      }
    }
    broken.watch.finishDay(broken.nowMs);
  }
  CHECK(ends == 60);
  CHECK(ended == 3);

  // With the alarm on, the poll that brings the sun back is one of them too.
  Rig dead;
  dead.start(kNight);
  dead.run(kDead, 30 * 60);
  CHECK(dead.dark == 1);
  dead.run(kSun, 10);
  const uint32_t before = dead.watch.darkSec();
  CHECK(before == 30 * kHourSec + 600);
  dead.run(kSun, 1);
  CHECK(dead.back == 1);
  CHECK(endedLongDark(before, dead.watch.darkSec()));
}

// ---------------------------------------------------------------------------------------------
// A full table of panels
// ---------------------------------------------------------------------------------------------

static void testGivesWay() {
  // The panel heard of longest ago gives way to a client the table does not hold only when the
  // server had not heard of it for 48 hours before that client's note.
  ClientPanel held;
  memset(&held, 0, sizeof(held));
  addDay(held, 0, 600);
  CHECK(lastHeard(held) == dayEnd(0));
  CHECK(!givesWayTo(held, dayEnd(0)));
  CHECK(!givesWayTo(held, dayEnd(0) + 1));
  CHECK(!givesWayTo(held, dayEnd(1)));
  CHECK(!givesWayTo(held, dayEnd(0) + FRESH_SEC));
  CHECK(givesWayTo(held, dayEnd(0) + FRESH_SEC + 1));
  CHECK(givesWayTo(held, dayEnd(30)));
  // Never to a note from before it was last heard of, nor to one without a time.
  CHECK(!givesWayTo(held, dayEnd(0) - 1));
  CHECK(!givesWayTo(held, dayEnd(0) - FRESH_SEC - 1));
  CHECK(!givesWayTo(held, 1));
  CHECK(!givesWayTo(held, 0));
  // What its client said of the alarm after the day counts as heard, as for lastHeard().
  held.say(dayEnd(0) + 3UL * kHourSec, 27);
  CHECK(!givesWayTo(held, dayEnd(0) + FRESH_SEC + 1));
  CHECK(!givesWayTo(held, dayEnd(0) + 3UL * kHourSec + FRESH_SEC));
  CHECK(givesWayTo(held, dayEnd(0) + 3UL * kHourSec + FRESH_SEC + 1));
  // Its days count as heard too, where the server's file says less of the alarm than of them.
  ClientPanel days;
  memset(&days, 0, sizeof(days));
  addDay(days, 0, 600);
  days.saidAt = dayEnd(0) - 5UL * kDaySec;
  CHECK(lastHeard(days) == dayEnd(0));
  CHECK(!givesWayTo(days, dayEnd(0) + FRESH_SEC));
  CHECK(givesWayTo(days, dayEnd(0) + FRESH_SEC + 1));
  // A panel with nothing in it gives way to any note with a time.
  ClientPanel nothing;
  memset(&nothing, 0, sizeof(nothing));
  CHECK(givesWayTo(nothing, dayEnd(0)));
  CHECK(!givesWayTo(nothing, 0));
  CHECK(!givesWayTo(nothing, FRESH_SEC));
  CHECK(givesWayTo(nothing, FRESH_SEC + 1));
  // The times do not wrap.
  ClientPanel last;
  memset(&last, 0, sizeof(last));
  last.say(0xFFFFFFFFUL, 0);
  CHECK(!givesWayTo(last, 0xFFFFFFFFUL));
  CHECK(!givesWayTo(last, 5));
  ClientPanel first;
  memset(&first, 0, sizeof(first));
  first.say(5, 0);
  CHECK(givesWayTo(first, 0xFFFFFFFFUL));
  // For a panel that the server last heard of with its newest day, it is the rule of fresh(): it
  // gives way at the time from which the daily email leaves it out and the site page shows its
  // badge as old. (After a later alarm note, givesWayTo() goes by that note, and fresh() still by
  // the day while the alarm is off: statusAt().)
  ClientPanel one;
  memset(&one, 0, sizeof(one));
  addDay(one, 0, 600);
  for (long offset = -3 * (long)kDaySec; offset <= 3 * (long)kDaySec; offset += 1800) {
    const uint32_t at = (uint32_t)((long)dayEnd(0) + offset);
    CHECK(givesWayTo(one, at) == !fresh(one, (double)at));
  }
  CHECK(givesWayTo(one, dayEnd(0) + FRESH_SEC + 1) && !fresh(one, (double)(dayEnd(0) + FRESH_SEC + 1)));
  CHECK(!givesWayTo(one, dayEnd(0) + FRESH_SEC) && fresh(one, (double)(dayEnd(0) + FRESH_SEC)));
  // The alarm and the sun's return said after the day: the daily email leaves the panel out once
  // that day is more than 48 hours old, and the panel gives way only more than 48 hours after the
  // return's note.
  ClientPanel ok;
  memset(&ok, 0, sizeof(ok));
  addDay(ok, 0, 600);
  ok.say(dayEnd(0) + 2UL * kHourSec, 27);
  ok.say(dayEnd(0) + 3UL * kHourSec, 0);
  CHECK(statusAt(ok) == dayEnd(0) && lastHeard(ok) == dayEnd(0) + 3UL * kHourSec);
  CHECK(!fresh(ok, (double)(dayEnd(0) + FRESH_SEC + 1)));
  CHECK(!givesWayTo(ok, dayEnd(0) + FRESH_SEC + 1));
  CHECK(!givesWayTo(ok, dayEnd(0) + 3UL * kHourSec + FRESH_SEC));
  CHECK(givesWayTo(ok, dayEnd(0) + 3UL * kHourSec + FRESH_SEC + 1));
}

// ---------------------------------------------------------------------------------------------
// A panel that drops out from the start
// ---------------------------------------------------------------------------------------------

static void testDroppingOutFromTheStart() {
  // The dropping out is told against the panel's own usual day, which takes five judged days
  // with sun. Three good days before the short ones are enough: with the second short day there
  // are five, and the good ones are still the middle of them.
  ClientPanel three;
  memset(&three, 0, sizeof(three));
  for (int day = 0; day < 3; ++day) {
    CHECK(addDay(three, day, 600) == 0);
  }
  CHECK(addDay(three, 3, 240) == 0);
  CHECK(three.strip.usualSunMin() == 0);  // four days: nothing is usual yet
  CHECK(addDay(three, 4, 240) == CHANGE_DROP_BEGAN);
  CHECK(three.usualSunMin == 600);
  // "With sun" is half an hour of it or more (DARK_DAY_SUN_MIN). Short days with that much
  // still make up the five ...
  ClientPanel half;
  memset(&half, 0, sizeof(half));
  for (int day = 0; day < 3; ++day) {
    CHECK(addDay(half, day, 600) == 0);
  }
  CHECK(addDay(half, 3, 30) == 0);
  CHECK(addDay(half, 4, 30) == CHANGE_DROP_BEGAN);
  CHECK(half.usualSunMin == 600);
  // ... and short days with less do not: after three or four good days there is never a usual
  // figure, and nothing is said of such a panel, however long it lasts. Its days show as days
  // without sun, in the daily email's line and the page's badge. (With under 10 minutes a day
  // the client's alarm tells of it; with 10 to 29 the alarm stays off when 10 of them come in
  // a row.)
  for (int good = 3; good <= 4; ++good) {
    for (int sun = 10; sun <= 29; sun += 19) {
      ClientPanel little;
      memset(&little, 0, sizeof(little));
      for (int day = 0; day < good; ++day) {
        CHECK(addDay(little, day, 600) == 0);
      }
      for (int day = good; day < good + 30; ++day) {
        CHECK(addDay(little, day, (uint16_t)sun) == 0);
        CHECK(little.status() == STATUS_DARK_DAY);
        CHECK(little.owed == 0);
        CHECK(little.strip.usualSunMin() == 0);
      }
    }
  }
  // After five good days it is said, with the second short day.
  ClientPanel five;
  memset(&five, 0, sizeof(five));
  for (int day = 0; day < 5; ++day) {
    CHECK(addDay(five, day, 600) == 0);
  }
  CHECK(addDay(five, 5, 20) == 0);
  CHECK(five.status() == STATUS_DARK_DAY);
  CHECK(addDay(five, 6, 20) == CHANGE_DROP_BEGAN);
  CHECK(five.usualSunMin == 600);
  CHECK(five.status() == STATUS_DARK_DAY);  // the badge of a day without sun stands before that of a dropping out

  // Two good days are not. When there are five days the short ones are the middle of them, and
  // are taken as usual from then on: nothing is said, however long it lasts.
  ClientPanel two;
  memset(&two, 0, sizeof(two));
  CHECK(addDay(two, 0, 600) == 0);
  CHECK(addDay(two, 1, 600) == 0);
  for (int day = 2; day < 40; ++day) {
    CHECK(addDay(two, day, 240) == 0);
    CHECK(two.status() == STATUS_OK);
    CHECK(two.owed == 0);
  }
  CHECK(two.strip.usualSunMin() == 240);

  // A panel that is short from the first day the server hears of it is never told of either.
  ClientPanel never;
  memset(&never, 0, sizeof(never));
  for (int day = 0; day < 40; ++day) {
    CHECK(addDay(never, day, 240) == 0);
    CHECK(never.status() == STATUS_OK);
  }
  // Without sun at all it is: by the daily email's line and the page's badge, day by day (and
  // by the client's alarm, which needs none of this).
  ClientPanel dark;
  memset(&dark, 0, sizeof(dark));
  for (int day = 0; day < 40; ++day) {
    CHECK(addDay(dark, day, 0) == 0);
    CHECK(dark.status() == STATUS_DARK_DAY);
  }

  // A client that was away for 20 days comes back with a panel that drops out: the good days
  // from before are of another time and no longer usual, so this is a start like the first.
  ClientPanel away;
  memset(&away, 0, sizeof(away));
  for (int day = 0; day < 10; ++day) {
    CHECK(addDay(away, day, 600) == 0);
  }
  for (int day = 30; day < 60; ++day) {
    CHECK(addDay(away, day, 240) == 0);
    CHECK(away.status() == STATUS_OK);
  }
  // After 10 days away they still are (the two weeks up to the newest day hold enough of them),
  // and the second short day says it.
  ClientPanel shortly;
  memset(&shortly, 0, sizeof(shortly));
  for (int day = 0; day < 10; ++day) {
    CHECK(addDay(shortly, day, 600) == 0);
  }
  CHECK(addDay(shortly, 20, 240) == 0);
  CHECK(addDay(shortly, 21, 240) == CHANGE_DROP_BEGAN);
  CHECK(shortly.usualSunMin == 600);
}

// ---------------------------------------------------------------------------------------------
// The client: the last 24 hours by the half hour
// ---------------------------------------------------------------------------------------------

static const uint32_t kMidnight = 1796083200UL;  // 2026-12-01 00:00 UTC
static const uint32_t kHalfSec = 1800UL;
static const char *const kNoProfile = "------------------------------------------------";

// A watch with a clock: millis and UTC seconds in step.
struct ClockRig {
  Watch watch;
  uint32_t nowMs;
  uint32_t epoch;
  char text[SLOTS + 1];

  explicit ClockRig(uint32_t startEpoch, uint32_t startMs = 5000UL) : nowMs(startMs), epoch(startEpoch) {
    text[0] = '\0';
  }

  // The first poll after a start, which stands for no time.
  void start(const Sample &s) { watch.addPoll(nowMs, s, epoch); }

  // One poll, `sec` seconds after the one before.
  void after(uint32_t sec, const Sample &s) {
    nowMs += sec * 1000UL;
    epoch += sec;
    watch.addPoll(nowMs, s, epoch);
  }

  // Polls a minute apart until the clock reads `until`.
  void runTo(uint32_t until, const Sample &s) {
    while (epoch < until) {
      after(60, s);
    }
  }

  // The clock is set to `to` between two polls: the next poll, `sec` later, reads it.
  void setClock(uint32_t to, uint32_t sec, const Sample &s) {
    nowMs += sec * 1000UL;
    epoch = to;
    watch.addPoll(nowMs, s, epoch);
  }

  const Slots &slots() const { return watch.slots(); }
  // Of the half hour `half` of the UTC day, among those held.
  uint16_t seen(uint32_t half) const { return watch.slots().seenSec[half % SLOTS]; }
  uint16_t sun(uint32_t half) const { return watch.slots().sunSec[half % SLOTS]; }
  float wattSec(uint32_t half) const { return watch.slots().wattSec[half % SLOTS]; }

  // The profile as the daily report has it, or "none" when no half hour is known.
  const char *profile() {
    float peakW = 0.0f;
    float wattHours = 0.0f;
    return profileOf(watch.slots(), text, &peakW, &wattHours) ? text : "none";
  }
};

static bool emptySlots(const Slots &sl) {
  for (uint8_t i = 0; i < SLOTS; ++i) {
    if (sl.seenSec[i] != 0 || sl.sunSec[i] != 0 || sl.wattSec[i] != 0.0f) {
      return false;
    }
  }
  return sl.nowSeenSec == 0 && sl.nowSunSec == 0 && sl.nowWattSec == 0.0f;
}

static void testHalfHoursNeedAClock() {
  // Without a clock (the client's is not set yet) the polls count for the day and for no half
  // hour, and the daily report has no profile.
  Rig rig;
  rig.start(kSun);
  rig.run(kSun, 120);
  CHECK(rig.watch.today().seenSec == 7200 && rig.watch.today().sunSec == 7200);
  CHECK(rig.watch.slots().hand == 0 && emptySlots(rig.watch.slots()));
  char prof[SLOTS + 1];
  float peakW = 1.0f;
  float wattHours = 1.0f;
  CHECK(!profileOf(rig.watch.slots(), prof, &peakW, &wattHours));
  CHECK_TEXT(prof, kNoProfile);
  CHECK(peakW == 0.0f && wattHours == 0.0f);
  JsonDocument doc;
  JsonObject obj = doc.to<JsonObject>();
  CHECK(!writeProfile(rig.watch.slots(), obj));
  CHECK(obj.size() == 0);

  // A clock that is no time is none either.
  const uint32_t kNoTimes[] = {0UL, 1UL, 1600000000UL, 4000000000UL, 0xFFFFFFFFUL};
  for (size_t i = 0; i < sizeof(kNoTimes) / sizeof(kNoTimes[0]); ++i) {
    Watch watch;
    watch.addPoll(1000UL, kSun, kNoTimes[i]);
    watch.addPoll(61000UL, kSun, kNoTimes[i]);
    CHECK(watch.today().seenSec == 60);
    CHECK(watch.slots().hand == 0 && emptySlots(watch.slots()));
  }
  // The first and the last second that are one.
  const uint32_t kTimes[] = {1600000001UL, 3999999999UL};
  for (size_t i = 0; i < sizeof(kTimes) / sizeof(kTimes[0]); ++i) {
    Watch watch;
    watch.addPoll(1000UL, kSun, kTimes[i] - 60UL);
    watch.addPoll(61000UL, kSun, kTimes[i]);
    CHECK(watch.slots().hand == kTimes[i] / kHalfSec);
    CHECK(!emptySlots(watch.slots()));
  }

  // Once the clock is set, the polls go to their half hours. What came before is in the day's
  // figures and in no half hour.
  Watch late;
  late.addPoll(1000UL, kSun, 0);
  late.addPoll(61000UL, kSun, 0);
  late.addPoll(121000UL, kSun, kMidnight + 600);
  CHECK(late.today().seenSec == 120);
  CHECK(late.slots().hand == kMidnight / kHalfSec && late.slots().nowSeenSec == 60);
  // ... and when it is lost again, they stay where they are.
  late.addPoll(181000UL, kSun, 0);
  CHECK(late.today().seenSec == 180);
  CHECK(late.slots().hand == kMidnight / kHalfSec && late.slots().nowSeenSec == 60);
}

static void testHalfHoursOfADay() {
  // Polls a minute apart from midnight UTC: night, sun from 07:00 to 17:00, night.
  ClockRig rig(kMidnight);
  rig.start(kNight);
  CHECK(rig.slots().hand == kMidnight / kHalfSec && emptySlots(rig.slots()));
  for (uint32_t minute = 0; minute < 1440; ++minute) {
    rig.after(60, healthyDay(minute));
  }
  // The last poll came at midnight to the second: it stands for the minute before, so the day's
  // 48 half hours are all over and whole, and the one that is on has nothing yet.
  CHECK(rig.epoch == kMidnight + kDaySec);
  CHECK(rig.slots().hand == kMidnight / kHalfSec + 48);
  CHECK(rig.slots().nowSeenSec == 0 && rig.slots().nowSunSec == 0 && rig.slots().nowWattSec == 0.0f);
  const float kSunWattSec = 13.6f * 2.4f * 1800.0f;
  for (uint32_t half = 0; half < SLOTS; ++half) {
    const bool sun = half >= 14 && half < 34;
    CHECK(rig.seen(half) == 1800);
    CHECK(rig.sun(half) == (sun ? 1800 : 0));
    // A half hour without sun holds no energy: the 0.03 A that the charge current reads at
    // night never went into the battery.
    CHECK(sun ? near(rig.wattSec(half), kSunWattSec, 1.0) : rig.wattSec(half) == 0.0f);
  }
  CHECK_TEXT(rig.profile(), "..............99999999999999999999..............");
  char prof[SLOTS + 1];
  float peakW = 0.0f;
  float wattHours = 0.0f;
  CHECK(profileOf(rig.slots(), prof, &peakW, &wattHours));
  CHECK(near(peakW, 13.6 * 2.4, 1e-3));
  // 10 hours of 32.64 W. The 0.38 W that the charge current reads through the 14 hours of the
  // night count for nothing: with them the day would have 331.8 Wh.
  CHECK(near(wattHours, 10.0 * 13.6 * 2.4, 0.01));
  JsonDocument doc;
  CHECK(writeProfile(rig.slots(), doc.to<JsonObject>()));
  char json[160];
  serializeJson(doc, json, sizeof(json));
  CHECK_TEXT(json, "{\"wh\":326.4,\"pk\":32.6,\"prof\":\"..............99999999999999999999..............\"}");
  // The day's figures are the same day, counted the other way.
  CHECK(rig.watch.today().seenSec == kDaySec && rig.watch.today().sunSec == 36000);

  // The half hour that is on is not in the profile, however far it has come: its place still
  // has the half hour of a day before.
  rig.runTo(kMidnight + kDaySec + 1740, kSun);
  CHECK(rig.slots().hand == kMidnight / kHalfSec + 48);
  CHECK(rig.slots().nowSeenSec == 1740 && rig.slots().nowSunSec == 1740);
  CHECK(near(rig.slots().nowWattSec, 13.6 * 2.4 * 1740.0, 1.0));
  CHECK(rig.seen(0) == 1800 && rig.sun(0) == 0);
  CHECK_TEXT(rig.profile(), "..............99999999999999999999..............");
  // When it is over it takes that place. The poll at 00:30:00 stands for its last minute.
  rig.after(60, kSun);
  CHECK(rig.slots().hand == kMidnight / kHalfSec + 49);
  CHECK(rig.slots().nowSeenSec == 0 && rig.slots().nowSunSec == 0 && rig.slots().nowWattSec == 0.0f);
  CHECK(rig.seen(0) == 1800 && rig.sun(0) == 1800 && near(rig.wattSec(0), kSunWattSec, 1.0));
  CHECK_TEXT(rig.profile(), "9.............99999999999999999999..............");
  // ... and the poll a second into the next half hour is of both.
  rig.after(1, kNight);
  rig.runTo(kMidnight + kDaySec + 3541, kNight);
  rig.after(60, kNight);
  CHECK(rig.epoch == kMidnight + kDaySec + 3601);
  CHECK(rig.slots().hand == kMidnight / kHalfSec + 50);
  CHECK(rig.seen(1) == 1800 && rig.slots().nowSeenSec == 1);  // its last 59 seconds are of this poll

  // The daily report ends the day and leaves the half hours as they are.
  const Slots before = rig.slots();
  const Day day = rig.watch.finishDay(rig.nowMs);
  CHECK(day.seenSec > kDaySec && rig.watch.today().seenSec == 0);
  CHECK(memcmp(&before, &rig.slots(), sizeof(before)) == 0);
}

static void testAPollStandsForTheTimeBeforeIt() {
  // Polls 50 minutes apart, as in a low-power state: the poll at 01:10 after one at 00:20 stands
  // for the 10 minutes left of the first half hour, all of the second and 10 minutes of the third.
  ClockRig rig(kMidnight + 1200);
  rig.watch.setPollInterval(3000000UL);
  rig.start(kSun);
  rig.after(3000, kSun);
  const uint32_t first = kMidnight / kHalfSec;
  CHECK(rig.slots().hand == first + 2);
  CHECK(rig.seen(0) == 600 && rig.sun(0) == 600);
  CHECK(rig.seen(1) == 1800 && rig.sun(1) == 1800);
  CHECK(rig.slots().nowSeenSec == 600 && rig.slots().nowSunSec == 600);
  CHECK(near(rig.wattSec(0), 13.6 * 2.4 * 600.0, 0.5));
  CHECK(near(rig.wattSec(1), 13.6 * 2.4 * 1800.0, 0.5));
  CHECK(near(rig.slots().nowWattSec, 13.6 * 2.4 * 600.0, 0.5));
  CHECK(rig.watch.today().seenSec == 3000);
  // The next, without sun: the 20 minutes left of the third, and 30 of the fourth.
  rig.after(3000, kNight);
  CHECK(rig.slots().hand == first + 4);
  CHECK(rig.seen(2) == 1800 && rig.sun(2) == 600);
  CHECK(rig.seen(3) == 1800 && rig.sun(3) == 0);
  CHECK(rig.slots().nowSeenSec == 0);
  // The 20 minutes without sun add no energy to the third.
  CHECK(near(rig.wattSec(2), 13.6 * 2.4 * 600.0, 0.5));
  // The first half hour has 10 minutes, which is enough to be known. The third had sun for a
  // third of it, the fourth none, and the fifth is the one that is on.
  CHECK(strncmp(rig.profile(), "993.-", 5) == 0);

  // Without the longer interval a poll stands for 15 minutes at most (STEP_CAP_MS), and one that
  // comes later than that after the poll before it for no time at all: the hand moves on with
  // the clock, and the half hours it passes have nothing.
  ClockRig capped(kMidnight + 1200);
  capped.start(kSun);
  capped.after(3000, kSun);
  CHECK(capped.slots().hand == first + 2);
  CHECK(capped.seen(0) == 0 && capped.seen(1) == 0 && capped.slots().nowSeenSec == 0);
  CHECK(capped.watch.today().seenSec == 0);
  // 15 minutes to the second are still one poll's time: the 10 minutes of its own half hour and
  // the last 5 of the one before.
  ClockRig atCap(kMidnight + 1500);
  atCap.start(kSun);
  atCap.after(900, kSun);
  CHECK(atCap.slots().hand == first + 1);
  CHECK(atCap.seen(0) == 300 && atCap.sun(0) == 300 && atCap.slots().nowSeenSec == 600);
  CHECK(atCap.watch.today().seenSec == 900);
  // ... and a second more is a gap.
  ClockRig overCap(kMidnight + 1500);
  overCap.start(kSun);
  overCap.after(901, kSun);
  CHECK(overCap.slots().hand == first + 1);
  CHECK(overCap.seen(0) == 0 && overCap.slots().nowSeenSec == 0 && overCap.watch.today().seenSec == 0);

  // A poll that stands for longer than the half hours held: the day it is of is counted whole,
  // the half hours take the last 24 hours of it and the one that is on its own part.
  ClockRig far(kMidnight + 600);
  far.watch.setPollInterval(100UL * 3600UL * 1000UL);
  far.start(kSun);
  far.after(30UL * 3600UL, kSun);
  CHECK(far.watch.today().seenSec == 30UL * 3600UL);
  CHECK(far.slots().hand == first + 60 && far.slots().nowSeenSec == 600);
  for (uint32_t half = 0; half < SLOTS; ++half) {
    CHECK(far.seen(half) == 1800 && far.sun(half) == 1800);
  }
  CHECK_TEXT(far.profile(), "999999999999999999999999999999999999999999999999");
}

// The day of testHalfHoursOfADay() with the link down for 25 minutes of each half hour from 10:00
// to 14:00 UTC (no poll succeeds). The poll that comes back after each gap stands for no time, so
// polls cover 6 minutes of the first of those half hours, 5 of each other, and 29 of the half hour
// from 14:00: 1240 minutes of the day, which is enough to judge it. Each half hour is still known
// and has sun, so the profile is the whole day's. In the energy each half hour with sun counts
// whole, at the power that its polls read: 326.4 Wh, as for the whole day, where the polls alone
// read 217.6 Wh. A panel's harvest for the margin is such a day's energy (Reading::harvestWh), and
// the site's use is taken per 24 hours covered (usePerDay()): neither may be short by what the
// polls missed, or the margin would be said of a panel that keeps up (testMarginWithMiddayGaps()).
static void testEnergyOfHalfHoursInPart() {
  ClockRig rig(kMidnight);
  rig.start(kNight);
  for (uint32_t minute = 0; minute < 1440; ++minute) {
    if (minute >= 600 && minute < 840 && minute % 30 >= 6) {
      rig.nowMs += 60000UL;  // the link is down: no poll
      rig.epoch += 60U;
      continue;
    }
    rig.after(60, healthyDay(minute));
  }
  // The day's sun has a second more for each of the 8 polls that came back after a gap: sun at a
  // poll is a second of sun at the least.
  CHECK(rig.watch.today().seenSec == 1240UL * 60UL && rig.watch.today().sunSec == 400UL * 60UL + 8UL);
  CHECK(rig.seen(20) == 360 && rig.sun(20) == 360);
  for (uint32_t half = 21; half < 28; ++half) {
    CHECK(rig.seen(half) == 300 && rig.sun(half) == 300);
  }
  CHECK(rig.seen(28) == 1740 && rig.sun(28) == 1740);
  CHECK(rig.seen(19) == 1800 && rig.seen(29) == 1800);
  CHECK_TEXT(rig.profile(), "..............99999999999999999999..............");
  char prof[SLOTS + 1];
  float peakW = 0.0f;
  float wattHours = 0.0f;
  CHECK(profileOf(rig.slots(), prof, &peakW, &wattHours));
  CHECK(near(peakW, 13.6 * 2.4, 1e-3));
  CHECK(near(wattHours, 10.0 * 13.6 * 2.4, 0.01));
  JsonDocument doc;
  CHECK(writeProfile(rig.slots(), doc.to<JsonObject>()));
  char json[160];
  serializeJson(doc, json, sizeof(json));
  CHECK_TEXT(json, "{\"wh\":326.4,\"pk\":32.6,\"prof\":\"..............99999999999999999999..............\"}");
  // A half hour with sun and no power counts for nothing, however little of it polls covered; one
  // with sun counts for 30 minutes at its mean power, whether polls covered 5 minutes of it or,
  // after the clock was set back by 10 minutes, 40.
  Slots sl;
  memset(&sl, 0, sizeof(sl));
  sl.seenSec[0] = 300;
  sl.sunSec[0] = 300;
  sl.seenSec[1] = 300;
  sl.sunSec[1] = 300;
  sl.wattSec[1] = 32.64f * 300.0f;
  sl.seenSec[2] = 2400;
  sl.sunSec[2] = 2400;
  sl.wattSec[2] = 32.64f * 2400.0f;
  CHECK(profileOf(sl, prof, &peakW, &wattHours));
  CHECK(strncmp(prof, "099-", 4) == 0 && near(wattHours, 32.64, 0.01));
}

static void testHalfHoursOfTheLastDay() {
  // A day of sun around the clock, then a day without: each half hour of the first day stays
  // until the same half hour of the second is over.
  ClockRig rig(kMidnight);
  rig.start(kSun);
  rig.runTo(kMidnight + kDaySec, kSun);
  CHECK_TEXT(rig.profile(), "999999999999999999999999999999999999999999999999");
  rig.runTo(kMidnight + kDaySec + 12 * kHourSec, kNight);
  CHECK_TEXT(rig.profile(), "........................999999999999999999999999");
  CHECK(rig.seen(23) == 1800 && rig.sun(23) == 0 && rig.sun(24) == 1800);
  rig.runTo(kMidnight + 2 * kDaySec, kNight);
  CHECK_TEXT(rig.profile(), "................................................");
  // The energy is that of the half hours held: none by now, as a poll without sun gives none.
  char prof[SLOTS + 1];
  float peakW = 1.0f;
  float wattHours = 0.0f;
  CHECK(profileOf(rig.slots(), prof, &peakW, &wattHours));
  CHECK(peakW == 0.0f && wattHours == 0.0f);
}

static void testHalfHoursWithGaps() {
  // The link is down from 10:00 to 13:00 (no poll succeeds). The poll at 13:00 comes later than a
  // poll may stand for, so it stands for no time: the half hours from 10:00 to 13:00 have nothing.
  ClockRig rig(kMidnight);
  rig.start(kSun);
  rig.runTo(kMidnight + 10 * kHourSec, kSun);
  rig.after(3 * kHourSec, kSun);
  CHECK(rig.slots().hand == kMidnight / kHalfSec + 26);
  for (uint32_t half = 20; half < 26; ++half) {
    CHECK(rig.seen(half) == 0 && rig.sun(half) == 0 && rig.wattSec(half) == 0.0f);
  }
  CHECK(rig.seen(19) == 1800 && rig.slots().nowSeenSec == 0);
  CHECK_TEXT(rig.profile(), "99999999999999999999----------------------------");
  // The polls after it count again, each for its minute.
  rig.runTo(kMidnight + 13 * kHourSec + 1800, kSun);
  CHECK(rig.seen(26) == 1800 && rig.sun(26) == 1800);
  CHECK_TEXT(rig.profile(), "99999999999999999999------9---------------------");
  // A half hour takes what the polls in it stand for and no more: 299 s, then 900 s of a poll that
  // comes as late as a poll may, and nothing of the one that comes a second later than that.
  ClockRig edge(kMidnight);
  edge.start(kSun);
  edge.after(299, kSun);
  edge.after(900, kSun);  // 00:19:59
  CHECK(edge.slots().nowSeenSec == 1199);
  edge.after(901, kSun);  // 00:35:00: the half hour is over, with what it had
  CHECK(edge.seen(0) == 1199 && edge.slots().nowSeenSec == 0);
  // A half hour is known with 5 minutes of polls and not with a second less.
  ClockRig thin(kMidnight + 1500);
  thin.start(kSun);
  thin.after(299, kSun);
  thin.after(60, kSun);  // 00:30:59, 59 s into the next half hour
  CHECK(thin.seen(0) == 300 && thin.slots().nowSeenSec == 59);
  CHECK(strncmp(thin.profile(), "9-", 2) == 0);
  ClockRig thinner(kMidnight + 1501);  // a second later
  thinner.start(kSun);
  thinner.after(299, kSun);
  thinner.after(60, kSun);
  CHECK(thinner.seen(0) == 299 && thinner.slots().nowSeenSec == 60);
  CHECK_TEXT(thinner.profile(), "none");

  // The client is off for about a day: of the half hours it held, only those of the last 24 hours
  // stay.
  ClockRig off(kMidnight + 600);
  off.start(kSun);
  off.runTo(kMidnight + 6 * kHourSec, kSun);
  CHECK(off.seen(11) == 1800);
  off.after(kDaySec - 1800, kSun);  // 05:30 the next day: the hand is 47 half hours on
  CHECK(off.slots().hand == kMidnight / kHalfSec + 12 + 47);
  // The one half hour still held is the last before the client went off. The poll that came
  // back stands for no time, so the half hour before it has nothing either.
  CHECK(off.seen(11) == 1800 && off.seen(12) == 0 && off.seen(10) == 0);
  off.after(60, kSun);
  CHECK(off.slots().nowSeenSec == 60);
  off.after(kDaySec - 60, kSun);  // 05:30 the day after: 48 half hours on
  CHECK(off.slots().hand == kMidnight / kHalfSec + 12 + 47 + 48);
  CHECK(off.slots().nowSeenSec == 0);
  // The half hour that was on when it went off again is the oldest of the 24 hours before the one
  // that is on now: it is held with what it had, and nothing else is.
  for (uint32_t half = 0; half < SLOTS; ++half) {
    CHECK(off.seen(half) == (half == 11 ? 60 : 0) && off.sun(half) == (half == 11 ? 60 : 0));
  }
  CHECK(near(off.wattSec(11), 13.6 * 2.4 * 60.0, 0.1));
  // Half an hour later it is not of the last 24 hours any more, and nothing is held.
  off.after(1800, kSun);
  CHECK(off.slots().hand == kMidnight / kHalfSec + 12 + 47 + 49);
  CHECK(emptySlots(off.slots()));
}

static void testHalfHoursTurnWithoutAPoll() {
  // A day of sun around the clock, then the link goes down at 10:00 of the next day and no poll
  // comes any more. The daily report at 13:00 would show the sun of the day before at the places
  // of 10:00 to 13:00, told a second time: the half hours held are still the 24 hours before the
  // last poll.
  ClockRig rig(kMidnight);
  rig.start(kSun);
  rig.runTo(kMidnight + kDaySec + 10 * kHourSec, kSun);
  const uint32_t first = kMidnight / kHalfSec;
  CHECK(rig.slots().hand == first + 48 + 20 && rig.slots().nowSeenSec == 0);
  CHECK_TEXT(rig.profile(), "999999999999999999999999999999999999999999999999");
  // Turned to the report's time they are the 24 hours before 13:00, with nothing where no poll came.
  const State before = rig.watch.state();
  CHECK(rig.watch.turnTo(kMidnight + kDaySec + 13 * kHourSec));
  CHECK(rig.slots().hand == first + 48 + 26);
  CHECK(rig.slots().nowSeenSec == 0 && rig.slots().nowSunSec == 0 && rig.slots().nowWattSec == 0.0f);
  for (uint32_t half = 0; half < SLOTS; ++half) {
    const bool down = half >= 20 && half < 26;
    CHECK(rig.seen(half) == (down ? 0 : 1800) && rig.sun(half) == (down ? 0 : 1800));
    CHECK(down ? rig.wattSec(half) == 0.0f : rig.wattSec(half) > 0.0f);
  }
  CHECK_TEXT(rig.profile(), "99999999999999999999------9999999999999999999999");
  // Nothing else of the watch moves: the day's figures, the time without steady sun, what is owed.
  const State &after = rig.watch.state();
  CHECK(memcmp(&before.day, &after.day, sizeof(before.day)) == 0);
  CHECK(before.darkSec == after.darkSec && before.sinceAlertSec == after.sinceAlertSec);
  CHECK(before.windowSunSec == after.windowSunSec && before.windowMaxV == after.windowMaxV);
  CHECK(before.alert == after.alert && memcmp(&before.owed, &after.owed, sizeof(before.owed)) == 0);
  // A second turn to the same time, or to a later one in the same half hour, changes nothing.
  const Slots turned = rig.slots();
  CHECK(rig.watch.turnTo(kMidnight + kDaySec + 13 * kHourSec));
  CHECK(rig.watch.turnTo(kMidnight + kDaySec + 13 * kHourSec + 1799));
  CHECK(memcmp(&turned, &rig.slots(), sizeof(turned)) == 0);
  // ... and a second later the next half hour is on, and the one before it had no poll.
  CHECK(rig.watch.turnTo(kMidnight + kDaySec + 13 * kHourSec + 1800));
  CHECK(rig.slots().hand == first + 48 + 27 && rig.seen(26) == 0);
  CHECK_TEXT(rig.profile(), "99999999999999999999-------999999999999999999999");
  // With no poll for a day from the last one, nothing is known of the last 24 hours.
  CHECK(rig.watch.turnTo(kMidnight + 2 * kDaySec + 10 * kHourSec - 1));
  CHECK_TEXT(rig.profile(), "-------------------9----------------------------");  // 09:30 to 10:00 is left
  CHECK(rig.watch.turnTo(kMidnight + 2 * kDaySec + 10 * kHourSec));
  CHECK_TEXT(rig.profile(), "none");
  CHECK(rig.slots().hand == first + 96 + 20 && emptySlots(rig.slots()));

  // The half hour that is on takes its place with what it has, when it is over and not before.
  ClockRig part(kMidnight);
  part.start(kSun);
  part.runTo(kMidnight + 10 * kHourSec + 1200, kSun);  // 10:20
  CHECK(part.slots().hand == first + 20 && part.slots().nowSeenSec == 1200);
  CHECK(part.watch.turnTo(kMidnight + 10 * kHourSec + 1799));
  CHECK(part.slots().hand == first + 20 && part.slots().nowSeenSec == 1200 && part.seen(20) == 0);
  CHECK(part.watch.turnTo(kMidnight + 10 * kHourSec + 1800));
  CHECK(part.slots().hand == first + 21 && part.slots().nowSeenSec == 0);
  CHECK(part.seen(20) == 1200 && part.sun(20) == 1200);
  CHECK(near(part.wattSec(20), 13.6 * 2.4 * 1200.0, 1.0));
  // A poll that comes after the turn still stands for its time, in the half hours it is of: the one
  // at 10:31, 11 minutes after the poll before it, adds ten minutes to the half hour that the turn
  // put in its place, and a minute to the one that is on.
  part.after(660, kNight);
  CHECK(part.slots().hand == first + 21 && part.slots().nowSeenSec == 60 && part.slots().nowSunSec == 0);
  CHECK(part.seen(20) == 1800 && part.sun(20) == 1200);
  CHECK(part.watch.today().seenSec == 10 * kHourSec + 1860);

  // A clock that is no time turns nothing, and says so: the client then sends no profile.
  ClockRig unset(kMidnight);
  unset.start(kSun);
  unset.runTo(kMidnight + 10 * kHourSec, kSun);
  const Slots held = unset.slots();
  const uint32_t kNoTimes[] = {0UL, 1UL, 1600000000UL, 4000000000UL, 0xFFFFFFFFUL};
  for (size_t i = 0; i < sizeof(kNoTimes) / sizeof(kNoTimes[0]); ++i) {
    CHECK(!unset.watch.turnTo(kNoTimes[i]));
    CHECK(memcmp(&held, &unset.slots(), sizeof(held)) == 0);
  }
  // The first and the last second that are one.
  const uint32_t kTimes[] = {1600000001UL, 3999999999UL};
  for (size_t i = 0; i < sizeof(kTimes) / sizeof(kTimes[0]); ++i) {
    Watch watch;
    CHECK(watch.turnTo(kTimes[i]));
    CHECK(watch.slots().hand == kTimes[i] / kHalfSec && emptySlots(watch.slots()));
  }

  // A watch that never had a clock gets its hand from the turn, and still has no profile.
  ClockRig fresh(kMidnight + 600);
  CHECK(fresh.watch.slots().hand == 0);
  CHECK(fresh.watch.turnTo(kMidnight + 600));
  CHECK(fresh.slots().hand == first && emptySlots(fresh.slots()));
  CHECK_TEXT(fresh.profile(), "none");
  // ... and the polls go on from there.
  fresh.start(kSun);
  fresh.runTo(kMidnight + 1800, kSun);
  CHECK(fresh.slots().hand == first + 1 && fresh.seen(0) == 1200);

  // A clock set back by less than a day leaves the hand where it is, as it does at a poll, and one
  // that is a day or more back, or more than a day on, leaves nothing held. Until the clock is
  // back in the hand's half hour the turn says no, and the client sends no profile: the half hours
  // held reach past the clock's (testNoProfileWhileTheClockIsBehind()).
  ClockRig back(kMidnight);
  back.start(kSun);
  back.runTo(kMidnight + 12 * kHourSec + 600, kSun);
  const Slots noon = back.slots();
  const uint32_t kBehind[] = {kMidnight + 10 * kHourSec, kMidnight + 12 * kHourSec - 47 * kHalfSec,
                              kMidnight + 12 * kHourSec - 1};
  for (size_t i = 0; i < sizeof(kBehind) / sizeof(kBehind[0]); ++i) {
    CHECK(!back.watch.turnTo(kBehind[i]));
    CHECK(memcmp(&noon, &back.slots(), sizeof(noon)) == 0);
  }
  CHECK(back.watch.turnTo(kMidnight + 12 * kHourSec));
  CHECK(back.watch.turnTo(kMidnight + 12 * kHourSec + 1799));
  CHECK(memcmp(&noon, &back.slots(), sizeof(noon)) == 0);
  CHECK(back.watch.turnTo(kMidnight + 12 * kHourSec + 47 * kHalfSec));
  CHECK(back.slots().hand == first + 24 + 47 && back.slots().nowSeenSec == 0);
  CHECK(back.seen(24) == 600 && back.seen(23) == 1800 && back.seen(22) == 0);  // 11:30 to 12:10 is left
  const uint32_t kJumps[] = {kMidnight + 12 * kHourSec - 48 * kHalfSec, kMidnight - 10 * kDaySec,
                             kMidnight + 12 * kHourSec + 49 * kHalfSec, kMidnight + 400 * kDaySec};
  for (size_t i = 0; i < sizeof(kJumps) / sizeof(kJumps[0]); ++i) {
    ClockRig jump(kMidnight);
    jump.start(kSun);
    jump.runTo(kMidnight + 12 * kHourSec + 600, kSun);
    CHECK(jump.watch.turnTo(kJumps[i]));
    CHECK(jump.slots().hand == kJumps[i] / kHalfSec && emptySlots(jump.slots()));
  }
  // A day on, the half hour that was on is the oldest of the 24 hours before the one that is on
  // now: it takes its place with what it has, as at a turn of less than a day, and is all that is
  // left.
  ClockRig dayOn(kMidnight);
  dayOn.start(kSun);
  dayOn.runTo(kMidnight + 12 * kHourSec + 600, kSun);
  CHECK(dayOn.watch.turnTo(kMidnight + 12 * kHourSec + 48 * kHalfSec));
  CHECK(dayOn.slots().hand == first + 24 + 48);
  CHECK(dayOn.slots().nowSeenSec == 0 && dayOn.slots().nowSunSec == 0 && dayOn.slots().nowWattSec == 0.0f);
  for (uint32_t half = 0; half < SLOTS; ++half) {
    CHECK(dayOn.seen(half) == (half == 24 ? 600 : 0) && dayOn.sun(half) == (half == 24 ? 600 : 0));
  }
  CHECK(near(dayOn.wattSec(24), 13.6 * 2.4 * 600.0, 1.0));
  CHECK_TEXT(dayOn.profile(), "------------------------9-----------------------");  // 12:00 to 12:10
  // ... the same as when the clock gets there by way of the half hour before.
  ClockRig twice(kMidnight);
  twice.start(kSun);
  twice.runTo(kMidnight + 12 * kHourSec + 600, kSun);
  CHECK(twice.watch.turnTo(kMidnight + 12 * kHourSec + 47 * kHalfSec));
  CHECK(twice.watch.turnTo(kMidnight + 12 * kHourSec + 48 * kHalfSec));
  CHECK(memcmp(&dayOn.slots(), &twice.slots(), sizeof(Slots)) == 0);
  // Half an hour later it is not of the last 24 hours any more.
  CHECK(dayOn.watch.turnTo(kMidnight + 12 * kHourSec + 49 * kHalfSec));
  CHECK(dayOn.slots().hand == first + 24 + 49 && emptySlots(dayOn.slots()));
}

static void testClockSetBack() {
  // The clock is set back by two hours at 12:00:30. The hand stays where it was, and the polls go
  // to the half hours of the new clock, on top of what those hold.
  ClockRig rig(kMidnight);
  rig.start(kSun);
  rig.runTo(kMidnight + 12 * kHourSec, kSun);
  rig.after(30, kSun);
  const uint32_t hand = kMidnight / kHalfSec + 24;
  CHECK(rig.slots().hand == hand && rig.slots().nowSeenSec == 30);
  rig.setClock(kMidnight + 10 * kHourSec + 90, 60, kNight);  // 10:01:30
  CHECK(rig.slots().hand == hand && rig.slots().nowSeenSec == 30);
  CHECK(rig.seen(20) == 1860 && rig.sun(20) == 1800);
  rig.runTo(kMidnight + 10 * kHourSec + 1830, kNight);  // 10:30:30
  CHECK(rig.seen(20) == 1800 + 1770 && rig.seen(21) == 1800 + 30);
  // Back at the hand's half hour, the polls go on in it.
  rig.runTo(kMidnight + 12 * kHourSec + 30, kNight);
  CHECK(rig.slots().hand == hand && rig.slots().nowSeenSec == 60);
  rig.after(60, kNight);
  CHECK(rig.slots().nowSeenSec == 120);
  CHECK(rig.seen(23) == 3600 && rig.sun(23) == 1800);

  // Set back by a day or more, or on by more than a day: nothing held is of the last 24 hours.
  const uint32_t kJumps[] = {kMidnight - 12 * kHourSec, kMidnight - 10 * kDaySec,
                             kMidnight + 36 * kHourSec + kHalfSec, kMidnight + 400 * kDaySec};
  for (size_t i = 0; i < sizeof(kJumps) / sizeof(kJumps[0]); ++i) {
    ClockRig jump(kMidnight);
    jump.start(kSun);
    jump.runTo(kMidnight + 12 * kHourSec, kSun);
    jump.setClock(kJumps[i] + 600, 60, kSun);
    CHECK(jump.slots().hand == (kJumps[i] + 600) / kHalfSec);
    CHECK(jump.slots().nowSeenSec == 60);
    for (uint32_t half = 0; half < SLOTS; ++half) {
      CHECK(jump.seen(half) == 0 && jump.sun(half) == 0 && jump.wattSec(half) == 0.0f);
    }
  }
  // 47 half hours back or on is still within them.
  ClockRig back(kMidnight);
  back.start(kSun);
  back.runTo(kMidnight + 12 * kHourSec, kSun);
  back.setClock(kMidnight + 12 * kHourSec - 47 * kHalfSec + 60, 60, kSun);
  CHECK(back.slots().hand == kMidnight / kHalfSec + 24);
  CHECK(back.seen(24 + 48 - 47) == 60 && back.seen(23) == 1800);
  ClockRig on(kMidnight);
  on.start(kSun);
  on.runTo(kMidnight + 12 * kHourSec, kSun);
  on.setClock(kMidnight + 12 * kHourSec + 47 * kHalfSec + 60, 60, kSun);
  CHECK(on.slots().hand == kMidnight / kHalfSec + 24 + 47);
  CHECK(on.slots().nowSeenSec == 60);
  CHECK(on.seen(23) == 1800 && on.seen(22) == 0 && on.seen(24) == 0);  // 11:30 to 12:00 is the only one left
  // On by a day, the half hour that was on is the oldest of them: it stays with what it had.
  ClockRig dayOn(kMidnight);
  dayOn.start(kSun);
  dayOn.runTo(kMidnight + 12 * kHourSec, kSun);
  dayOn.after(30, kSun);
  dayOn.setClock(kMidnight + 12 * kHourSec + 48 * kHalfSec + 60, 60, kSun);
  CHECK(dayOn.slots().hand == kMidnight / kHalfSec + 24 + 48);
  CHECK(dayOn.slots().nowSeenSec == 60);
  for (uint32_t half = 0; half < SLOTS; ++half) {
    CHECK(dayOn.seen(half) == (half == 24 ? 30 : 0));  // 12:00 to 12:00:30 is the only one left
  }
}

// The daily report's panel block as the client makes it at `epoch` by its clock
// (appendPanelDayToDaily()), through text as it goes through Notehub, to the server's reading
// (readDay()): `prof` gets the profile that the server read, empty when it read none.
static void reportThrough(ClockRig &rig, uint32_t epoch, char *prof) {
  JsonDocument note;
  JsonObject out = note["solar"]["panel"].to<JsonObject>();
  writeDay(rig.watch.today(), rig.watch.alert(), rig.watch.darkSec(), out);
  if (rig.watch.turnTo(epoch)) {
    writeProfile(rig.watch.slots(), out);
  }
  char wire[384];
  const size_t length = serializeJson(note, wire, sizeof(wire));
  CHECK(length > 0 && length < sizeof(wire));
  JsonDocument received;
  CHECK(deserializeJson(received, wire) == DeserializationError::Ok);
  DayMark mark;
  uint16_t darkHours = 0;
  CHECK(readDay(received["solar"]["panel"].as<JsonObjectConst>(), epoch, &mark, &darkHours));
  profileText(mark, prof);
}

static void testNoProfileWhileTheClockIsBehind() {
  // Polls with sun from midnight; the clock reads 12:00:30 when it is set back by two hours, and
  // the polls go on in the dark. The hand stays at 12:00, and the half hours held are still the
  // 24 hours before it: those of 10:00 to 12:00 hold the polls of the clock as it was. The server
  // reads a profile as the 24 hours before its report: in one sent at 10:30 it would take them for
  // the same hours of the day before, of which no poll came. The report has none.
  ClockRig rig(kMidnight);
  rig.start(kSun);
  rig.runTo(kMidnight + 12 * kHourSec, kSun);
  rig.after(30, kSun);
  const uint32_t hand = kMidnight / kHalfSec + 24;
  rig.setClock(kMidnight + 10 * kHourSec + 30, 60, kNight);  // 10:00:30
  rig.runTo(kMidnight + 10 * kHourSec + 1830, kNight);       // 10:30:30
  char prof[SLOTS + 1];
  reportThrough(rig, rig.epoch, prof);
  CHECK_TEXT(prof, "");
  CHECK(rig.slots().hand == hand);
  // ... nor one up to the last second before the hand's half hour ...
  rig.runTo(kMidnight + 12 * kHourSec - 30, kNight);  // 11:59:30
  reportThrough(rig, kMidnight + 12 * kHourSec - 1, prof);
  CHECK_TEXT(prof, "");
  // ... and from the hand's half hour on, it has the 24 hours before it again: the half hours of
  // 10:00 to 12:00 with the polls of both clocks, half of them in the sun ('5'), until those of
  // the next day take their places.
  reportThrough(rig, kMidnight + 12 * kHourSec, prof);
  CHECK_TEXT(prof, "999999999999999999995555------------------------");
  CHECK(rig.slots().hand == hand);
}

static void testHalfHourCounters() {
  // The seconds of a half hour stop at 0xFFFF (they get there only with a clock that is set back
  // again and again), with no more sun than polls.
  State s;
  memset(&s, 0, sizeof(s));
  s.slots.hand = kMidnight / kHalfSec + 10;
  s.slots.nowSeenSec = 65500;
  s.slots.nowSunSec = 65490;
  s.slots.seenSec[9] = 65500;
  s.slots.sunSec[9] = 65490;
  Watch watch;
  watch.restore(s);
  watch.addPoll(1000UL, kSun, kMidnight + 10 * kHalfSec + 100);
  watch.addPoll(61000UL, kSun, kMidnight + 10 * kHalfSec + 160);
  CHECK(watch.slots().nowSeenSec == 0xFFFF && watch.slots().nowSunSec == 0xFFFF);
  watch.addPoll(121000UL, kSun, kMidnight + 9 * kHalfSec + 160);  // set back by half an hour
  CHECK(watch.slots().seenSec[9] == 0xFFFF && watch.slots().sunSec[9] == 0xFFFF);
  watch.addPoll(181000UL, kNight, kMidnight + 9 * kHalfSec + 220);
  CHECK(watch.slots().seenSec[9] == 0xFFFF && watch.slots().sunSec[9] == 0xFFFF);

  // A power no panel gives counts as the most one may give, so that the energy stays a number.
  // (The half hour has 29 minutes of polls, the first poll standing for no time, and counts for
  // all 30 of them in the energy, at the power that its polls read.)
  const Sample kWild[] = {sampleOf(1000.0f, 1100.0f, 1000.0f), sampleOf(3.0e38f, 3.0e38f, 10.0f)};
  for (size_t i = 0; i < sizeof(kWild) / sizeof(kWild[0]); ++i) {
    ClockRig rig(kMidnight + 60);
    rig.start(kSun);
    rig.after(60, kWild[i]);
    CHECK(rig.slots().nowWattSec == WATTS_MAX * 60.0f);
    rig.runTo(kMidnight + 1800, kSun);
    char prof[SLOTS + 1];
    float peakW = 0.0f;
    float wattHours = 0.0f;
    CHECK(profileOf(rig.slots(), prof, &peakW, &wattHours));
    CHECK(isfinite(peakW) && isfinite(wattHours));
    CHECK(near(wattHours, (WATTS_MAX * 60.0 + 13.6 * 2.4 * 1680.0) * 1800.0 / 1740.0 / 3600.0, 0.01));
    // ... and the flash copy is one that is read back.
    JsonDocument doc;
    writeState(rig.watch, doc.to<JsonObject>());
    Watch back;
    CHECK(readState(doc.as<JsonObjectConst>(), &back));
    CHECK(near(back.slots().wattSec[0], WATTS_MAX * 60.0 + 13.6 * 2.4 * 1680.0, 4.0));
  }
  // A reading below zero gives no power and takes none away.
  ClockRig below(kMidnight + 60);
  below.start(kSun);
  below.after(60, sampleOf(13.0f, 18.0f, -5.0f));
  below.after(60, sampleOf(-13.0f, 18.0f, 5.0f));
  CHECK(below.slots().nowSeenSec == 120 && below.slots().nowWattSec == 0.0f);
}

// A half hour of `seenSec`, `sunSec` of them with sun, and a mean power of `watts` over the
// time covered.
static void setHalf(Slots *sl, uint8_t i, uint16_t seenSec, uint16_t sunSec, float watts) {
  sl->seenSec[i] = seenSec;
  sl->sunSec[i] = sunSec;
  sl->wattSec[i] = watts * (float)seenSec;
}

static void profileText(const Slots &sl, char *out, size_t size) {
  JsonDocument doc;
  JsonObject obj = doc.to<JsonObject>();
  if (!writeProfile(sl, obj)) {
    snprintf(out, size, "none");
    return;
  }
  serializeJson(doc, out, size);
}

// Writes a profile from half hours that are gone when it returns.
static void profileOfLocalSlots(JsonObject out) {
  Slots sl;
  memset(&sl, 0, sizeof(sl));
  for (uint8_t i = 0; i < SLOTS; ++i) {
    setHalf(&sl, i, 1800, 1800, (float)(i + 1));
  }
  CHECK(writeProfile(sl, out));
}

static void scribbleOnTheStack() {
  volatile char junk[2048];
  for (size_t i = 0; i < sizeof(junk); ++i) {
    junk[i] = 'X';
  }
  CHECK(junk[100] == 'X');
}

static void testProfileLevels() {
  Slots sl;
  memset(&sl, 0, sizeof(sl));
  sl.hand = kMidnight / kHalfSec;
  // Known with 300 s of polls, sun with 300 s of sun.
  setHalf(&sl, 0, 299, 299, 100.0f);
  setHalf(&sl, 1, 300, 299, 100.0f);
  setHalf(&sl, 2, 300, 300, 100.0f);
  setHalf(&sl, 3, 1800, 1800, 100.0f);
  // The levels: the mean power in tenths of the best half hour's, rounded down.
  setHalf(&sl, 4, 1800, 1800, 99.9f);
  setHalf(&sl, 5, 1800, 1800, 90.0f);
  setHalf(&sl, 6, 1800, 1800, 89.0f);
  setHalf(&sl, 7, 1800, 1800, 50.0f);
  setHalf(&sl, 8, 1800, 1800, 10.0f);
  setHalf(&sl, 9, 1800, 1800, 9.0f);
  setHalf(&sl, 10, 1800, 1800, 0.0f);  // sun and no power
  // The mean is over the time covered by polls, not over the time with sun.
  sl.seenSec[11] = 1800;
  sl.sunSec[11] = 900;
  sl.wattSec[11] = 100.0f * 900.0f;
  // No sun, though a little went in (a charge current under the sun test's).
  setHalf(&sl, 12, 1800, 0, 2.0f);
  // The half hour that is on is not in it.
  sl.nowSeenSec = 1800;
  sl.nowSunSec = 1800;
  sl.nowWattSec = 500.0f * 1800.0f;

  char prof[SLOTS + 1];
  float peakW = 0.0f;
  float wattHours = 0.0f;
  CHECK(profileOf(sl, prof, &peakW, &wattHours));
  CHECK_TEXT(prof, "-.9999851005.-----------------------------------");
  CHECK(near(peakW, 100.0, 1e-3));
  // The energy is of every half hour held: one with sun counts whole, at the mean power of its
  // polls, so the third's 5 minutes of polls give it 30 minutes' worth (150000 Ws more than they
  // read); one without sun, and one not known, count as their polls read them.
  CHECK(near(wattHours, 1139720.0 / 3600.0, 0.01));
  char json[160];
  profileText(sl, json, sizeof(json));
  CHECK_TEXT(json, "{\"wh\":316.6,\"pk\":100,\"prof\":\"-.9999851005.-----------------------------------\"}");

  // Half hours that are known, none with sun: a profile all the same, with no best half hour.
  Slots night;
  memset(&night, 0, sizeof(night));
  for (uint8_t i = 0; i < SLOTS; ++i) {
    setHalf(&night, i, 1800, i == 5 ? 299 : 0, 1.0f);
  }
  profileText(night, json, sizeof(json));
  CHECK_TEXT(json, "{\"wh\":24,\"pk\":0,\"prof\":\"................................................\"}");
  // One half hour known is enough for one, ...
  Slots one;
  memset(&one, 0, sizeof(one));
  setHalf(&one, 47, 300, 0, 0.0f);
  profileText(one, json, sizeof(json));
  CHECK_TEXT(json, "{\"wh\":0,\"pk\":0,\"prof\":\"-----------------------------------------------.\"}");
  // ... and the half hour that is on is not: none is over yet.
  Slots on;
  memset(&on, 0, sizeof(on));
  on.hand = kMidnight / kHalfSec;
  on.nowSeenSec = 1740;
  on.nowSunSec = 1740;
  on.nowWattSec = 50000.0f;
  profileText(on, json, sizeof(json));
  CHECK_TEXT(json, "none");
  // Sun and no power at all (a controller that does not charge): every level is 0.
  Slots idle;
  memset(&idle, 0, sizeof(idle));
  for (uint8_t i = 20; i < 30; ++i) {
    setHalf(&idle, i, 1800, 1800, 0.0f);
  }
  profileText(idle, json, sizeof(json));
  CHECK_TEXT(json, "{\"wh\":0,\"pk\":0,\"prof\":\"--------------------0000000000------------------\"}");

  // More than a panel may give: both figures stop at their limits.
  Slots wild;
  memset(&wild, 0, sizeof(wild));
  for (uint8_t i = 0; i < SLOTS; ++i) {
    wild.seenSec[i] = 1800;
    wild.sunSec[i] = 1800;
    wild.wattSec[i] = 1.0e9f;
  }
  profileText(wild, json, sizeof(json));
  CHECK_TEXT(json, "{\"wh\":480000,\"pk\":20000,\"prof\":\"999999999999999999999999999999999999999999999999\"}");

  // The characters are copied into the document: they are a local array of writeProfile().
  JsonDocument doc;
  profileOfLocalSlots(doc.to<JsonObject>());
  scribbleOnTheStack();
  serializeJson(doc, json, sizeof(json));
  CHECK_TEXT(json, "{\"wh\":588,\"pk\":48,\"prof\":\"000011111222223333344445555566666777778888899999\"}");
}

static void testProfileSizes() {
  // The profile in the daily report: the longest it can be, with its three keys.
  Slots sl;
  memset(&sl, 0, sizeof(sl));
  size_t longest = 0;
  const float kPeaks[] = {12345.6f, 19999.9f, 20000.0f, 9999.9f};
  const float kEnergies[] = {123456.7f, 479999.9f, 480000.0f, 99999.9f};
  for (size_t p = 0; p < 4; ++p) {
    for (size_t e = 0; e < 4; ++e) {
      // One half hour at the peak, and the rest of the energy over the others.
      const double rest = ((double)kEnergies[e] * 3600.0 - (double)kPeaks[p] * 1800.0) / 47.0;
      for (uint8_t i = 0; i < SLOTS; ++i) {
        sl.seenSec[i] = 1800;
        sl.sunSec[i] = 1800;
        sl.wattSec[i] = i == 0 ? kPeaks[p] * 1800.0f : (float)rest;
      }
      JsonDocument doc;
      CHECK(writeProfile(sl, doc.to<JsonObject>()));
      const size_t length = measureJson(doc) - 2;  // without the braces around it
      if (length > longest) longest = length;
    }
  }
  CHECK(longest == 84);
  // With the day's figures before it, in "panel": 96 for those at the most, with the use
  // (testSizes()), a comma and these.
  Day day;
  memset(&day, 0, sizeof(day));
  day.seenSec = 0xFFFFFFFFUL;
  day.sunSec = 0xFFFFFFFFUL;
  day.panelMaxV = 199.94f;
  day.bestW = 19999.9f;
  day.useSec = 0xFFFFFFFFUL;
  day.useWattSec = 479999.9f * 3600.0f;
  for (uint8_t i = 0; i < SLOTS; ++i) {
    sl.wattSec[i] = i == 0 ? 12345.6f * 1800.0f : (float)((123456.7 * 3600.0 - 12345.6 * 1800.0) / 47.0);
  }
  JsonDocument both;
  JsonObject panel = both["panel"].to<JsonObject>();
  writeDay(day, true, 0xFFFFFFFFUL, panel);
  CHECK(writeProfile(sl, panel));
  CHECK(measureJson(both) - 2 == 96 + 1 + 84);
  // A usual day's takes 78, after the 55 of the day's figures (66 with the use, testSizes()) and a
  // comma.
  ClockRig rig(kMidnight);
  rig.start(kNight);
  for (uint32_t minute = 0; minute < 1440; ++minute) {
    rig.after(60, healthyDay(minute));
  }
  JsonDocument usual;
  CHECK(writeProfile(rig.slots(), usual.to<JsonObject>()));
  CHECK(measureJson(usual) - 2 == 78);
}

static void stateText(const Watch &watch, char *out, size_t size) {
  JsonDocument doc;
  writeState(watch, doc.to<JsonObject>());
  CHECK(!doc.overflowed());
  const size_t length = serializeJson(doc, out, size);
  CHECK(length > 0 && length < size);
}

static bool readStateText(const char *json, Watch *watch) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) {
    return false;
  }
  return readState(doc.as<JsonObjectConst>(), watch);
}

static void testStateWithHalfHours() {
  // A day and a half of polls with a clock, the last of them 10 minutes into a half hour.
  ClockRig rig(kMidnight);
  rig.start(kNight);
  for (uint32_t minute = 0; minute < 2170; ++minute) {
    rig.after(60, healthyDay(minute % 1440));
  }
  const State before = rig.watch.state();
  CHECK(before.slots.hand == kMidnight / kHalfSec + 72 && before.slots.nowSeenSec == 600);
  char text[STATE_JSON_MAX + 1];
  stateText(rig.watch, text, sizeof(text));
  CHECK(strstr(text, "\"hand\":997896,\"sl\":[1800,0,0,") != nullptr);
  CHECK(strstr(text, ",1800,1800,58752,") != nullptr);
  // The half hour that is on comes last: 10 minutes of sun.
  CHECK(strcmp(text + strlen(text) - 18, ",600,600,19584]}") == 0 || strstr(text, ",600,600,19584]}") != nullptr);
  JsonDocument parsed;
  CHECK(deserializeJson(parsed, text) == DeserializationError::Ok);
  CHECK(parsed["sl"].as<JsonArrayConst>().size() == 147);

  Watch restored;
  CHECK(readStateText(text, &restored));
  CHECK(sameState(restored.state(), before));
  // What is read back writes the same copy again.
  char again[STATE_JSON_MAX + 1];
  stateText(restored, again, sizeof(again));
  CHECK_TEXT(again, text);

  // After the restart the first poll stands for no time, and the hand moves on from where it
  // was: the half hour that was on takes its place with what it had, and those the client was
  // off for have nothing.
  restored.addPoll(777000UL, kSun, rig.epoch + 2 * kHourSec);  // 14:10
  const Slots &sl = restored.slots();
  CHECK(sl.hand == kMidnight / kHalfSec + 76 && sl.nowSeenSec == 0);
  CHECK(sl.seenSec[24] == 600 && sl.sunSec[24] == 600 && near(sl.wattSec[24], 19584.0, 0.51));
  CHECK(sl.seenSec[25] == 0 && sl.seenSec[26] == 0 && sl.seenSec[27] == 0);
  CHECK(sl.seenSec[23] == 1800 && sl.seenSec[28] == 1800);  // 28: yesterday's 14:00 to 14:30, until this one is over
  restored.addPoll(837000UL, kSun, rig.epoch + 2 * kHourSec + 60);
  CHECK(restored.slots().nowSeenSec == 60);

  // Without a clock the copy has no half hours, ...
  Rig plain;
  plain.start(kNight);
  plain.run(kSun, 30);
  stateText(plain.watch, text, sizeof(text));
  CHECK(strstr(text, "hand") == nullptr && strstr(text, "sl") == nullptr);
  // ... and a watch that reads one has none: it takes the place of all the watch held.
  Watch had = rig.watch;
  CHECK(had.slots().hand != 0);
  CHECK(readStateText(text, &had));
  CHECK(had.slots().hand == 0 && emptySlots(had.slots()));
  CHECK(sameState(had.state(), plain.watch.state()));
  // So is a copy that the firmware before the half hours wrote.
  Watch old;
  CHECK(readStateText("{\"ver\":1,\"seen\":7200,\"sun\":3600,\"vMax\":18.5,\"wMax\":32.64,\"dark\":3600,\"al\":0,"
                      "\"rep\":0,\"dV\":0,\"dSun\":0}",
                      &old));
  CHECK(old.today().seenSec == 7200 && old.darkSec() == 3600);
  CHECK(old.slots().hand == 0 && emptySlots(old.slots()));
}

// The flash copy of a watch with half hours, with one member set to `value` (JSON) or, for a
// null `value`, taken out; `index` >= 0 sets that number of "sl" instead.
static bool readChangedState(const char *text, const char *key, int index, const char *value, const Watch &from) {
  JsonDocument doc;
  CHECK(deserializeJson(doc, text) == DeserializationError::Ok);
  if (value == nullptr) {
    doc.remove(key);
  } else {
    JsonDocument val;
    CHECK(deserializeJson(val, value) == DeserializationError::Ok);
    if (index >= 0) {
      doc[key][index] = val.as<JsonVariantConst>();
    } else {
      doc[key] = val.as<JsonVariantConst>();
    }
  }
  Watch watch = from;
  const bool read = readState(doc.as<JsonObjectConst>(), &watch);
  if (!read) {
    // Refused: the watch is as it was.
    CHECK(sameState(watch.state(), from.state()));
  }
  return read;
}

static void testStateWithHalfHoursRejects() {
  ClockRig rig(kMidnight);
  rig.start(kNight);
  for (uint32_t minute = 0; minute < 730; ++minute) {
    rig.after(60, healthyDay(minute));
  }
  Watch other;  // what a refused copy must leave alone
  other.addPoll(1000UL, kSun, kMidnight + 5 * kDaySec);
  other.addPoll(61000UL, kSun, kMidnight + 5 * kDaySec + 60);
  char text[STATE_JSON_MAX + 1];
  stateText(rig.watch, text, sizeof(text));
  CHECK(readChangedState(text, "seen", -1, "43800", other));  // as it is: read

  // The hand and the half hours come together.
  CHECK(!readChangedState(text, "hand", -1, nullptr, other));
  CHECK(!readChangedState(text, "sl", -1, nullptr, other));
  // The hand is a half hour of a time.
  CHECK(!readChangedState(text, "hand", -1, "0", other));
  CHECK(!readChangedState(text, "hand", -1, "888888", other));
  CHECK(readChangedState(text, "hand", -1, "888889", other));
  CHECK(readChangedState(text, "hand", -1, "2222222", other));
  CHECK(!readChangedState(text, "hand", -1, "2222223", other));
  CHECK(!readChangedState(text, "hand", -1, "-997896", other));
  CHECK(!readChangedState(text, "hand", -1, "997896.5", other));
  CHECK(!readChangedState(text, "hand", -1, "\"997896\"", other));
  CHECK(!readChangedState(text, "hand", -1, "4294967296", other));
  // Three numbers for each of the half hours held and for the one that is on.
  CHECK(!readChangedState(text, "sl", -1, "[]", other));
  CHECK(!readChangedState(text, "sl", -1, "7", other));
  CHECK(!readChangedState(text, "sl", -1, "\"1800,0,691\"", other));
  {
    JsonDocument doc;
    CHECK(deserializeJson(doc, text) == DeserializationError::Ok);
    JsonArray sl = doc["sl"].as<JsonArray>();
    Watch watch = other;
    sl.add(0);
    CHECK(sl.size() == 148 && !readState(doc.as<JsonObjectConst>(), &watch));
    sl.add(0);
    sl.add(0);
    CHECK(sl.size() == 150 && !readState(doc.as<JsonObjectConst>(), &watch));
    for (int i = 0; i < 4; ++i) sl.remove(sl.size() - 1);
    CHECK(sl.size() == 146 && !readState(doc.as<JsonObjectConst>(), &watch));
    sl.remove(sl.size() - 1);
    sl.remove(sl.size() - 1);
    CHECK(sl.size() == 144 && !readState(doc.as<JsonObjectConst>(), &watch));  // as without the one that is on
    CHECK(sameState(watch.state(), other.state()));
  }
  // The numbers of a half hour: the 15th, which had sun (07:00 to 07:30), and the last, which is on.
  const int kTriples[] = {14 * 3, 48 * 3};
  for (size_t t = 0; t < 2; ++t) {
    const int at = kTriples[t];
    CHECK(readChangedState(text, "sl", at, "65535", other));
    CHECK(!readChangedState(text, "sl", at, "65536", other));
    CHECK(!readChangedState(text, "sl", at, "-1", other));
    CHECK(!readChangedState(text, "sl", at, "1800.5", other));
    CHECK(!readChangedState(text, "sl", at, "\"1800\"", other));
    CHECK(!readChangedState(text, "sl", at, "null", other));
    CHECK(!readChangedState(text, "sl", at + 1, "65536", other));
    CHECK(!readChangedState(text, "sl", at + 1, "-1", other));
    CHECK(!readChangedState(text, "sl", at + 1, "0.5", other));
    CHECK(!readChangedState(text, "sl", at + 2, "-1", other));
    CHECK(!readChangedState(text, "sl", at + 2, "4294967296", other));
    CHECK(!readChangedState(text, "sl", at + 2, "58752.5", other));
    CHECK(!readChangedState(text, "sl", at + 2, "true", other));
  }
  // No more sun than polls: the 15th half hour has 1800 s of both.
  CHECK(readChangedState(text, "sl", 14 * 3 + 1, "1800", other));
  CHECK(!readChangedState(text, "sl", 14 * 3 + 1, "1801", other));
  CHECK(!readChangedState(text, "sl", 14 * 3, "1799", other));
  // No more power than a panel may give for the seconds covered: 20 kW for 1800 s.
  CHECK(readChangedState(text, "sl", 14 * 3 + 2, "36000000", other));
  CHECK(!readChangedState(text, "sl", 14 * 3 + 2, "36000001", other));
  // ... and the same of the half hour that is on, which has 600 s by now (12:10).
  CHECK(readChangedState(text, "sl", 48 * 3 + 1, "600", other));
  CHECK(!readChangedState(text, "sl", 48 * 3 + 1, "601", other));
  CHECK(readChangedState(text, "sl", 48 * 3 + 2, "12000000", other));
  CHECK(!readChangedState(text, "sl", 48 * 3 + 2, "12000001", other));
  // A half hour without polls has neither sun nor energy.
  CHECK(!readChangedState(text, "sl", 30 * 3 + 1, "1", other));
  CHECK(!readChangedState(text, "sl", 30 * 3 + 2, "1", other));
}

static void testStateSizes() {
  // The flash copy at its longest: every counter and every half hour at its limit, the day's use
  // too, and the sun's return still to be told, with the three readings of the poll that brought
  // it back, each as long as writeReading() makes one. The two highest voltages are there, as
  // polls read the panel's voltage (a return that the copy of an older version owes has "evV").
  State s;
  memset(&s, 0, sizeof(s));
  s.day.seenSec = 0xFFFFFFFFUL;
  s.day.sunSec = 0xFFFFFFFFUL;
  s.day.useSec = 0xFFFFFFFFUL;
  s.day.useWattSec = 3.0e38f;  // more than is kept: 32 bits
  s.day.panelMaxV = 199.99f;
  s.day.bestW = 19999.99f;
  s.darkSec = 0xFFFFFFFFUL;
  s.sinceAlertSec = 0xFFFFFFFFUL;
  s.windowSunSec = 0xFFFFFFFFUL;
  s.windowMaxV = 199.99f;
  s.windowVoltsRead = true;
  s.alert = false;  // the sun's return is owed with the alarm off (readState())
  s.owed.event = EVENT_BACK;
  s.owed.darkSec = 0xFFFFFFFFUL;
  s.owed.panelMaxV = 199.99f;
  s.owed.voltsRead = true;
  s.owed.sunSec = 0xFFFFFFFFUL;
  s.owed.back = sampleOf(199.99f, 199.99f, 199.99f);
  s.slots.hand = 2222222UL;
  for (uint8_t i = 0; i < SLOTS; ++i) {
    s.slots.seenSec[i] = 0xFFFF;
    s.slots.sunSec[i] = 0xFFFF;
    s.slots.wattSec[i] = 3.0e9f;  // more than is kept: 20 kW for 65535 s
  }
  s.slots.nowSeenSec = 0xFFFF;
  s.slots.nowSunSec = 0xFFFF;
  s.slots.nowWattSec = 3.0e38f;
  Watch watch;
  watch.restore(s);
  JsonDocument doc;
  writeState(watch, doc.to<JsonObject>());
  CHECK(!doc.overflowed());
  CHECK(measureJson(doc) == 1423);
  CHECK(measureJson(doc) <= STATE_JSON_MAX);
  char text[STATE_JSON_MAX + 1];
  CHECK(serializeJson(doc, text, sizeof(text)) == 1423);
  CHECK(strstr(text, ",\"wMax\":19999.99,\"use\":4294967295,\"useS\":4294967295,\"dark\":4294967295,") != nullptr);
  CHECK(strstr(text, ",\"ev\":3,\"evD\":4294967295,\"evV\":199.99,\"evS\":4294967295,\"evB\":199.99,"
                     "\"evA\":199.99,\"evI\":199.99,\"hand\":2222222,"
                     "\"sl\":[65535,65535,1310700000,65535,65535,1310700000,") != nullptr);
  CHECK(strcmp(text + strlen(text) - 25, ",65535,65535,1310700000]}") == 0);
  Watch back;
  CHECK(readStateText(text, &back));
  CHECK(back.owed().event == EVENT_BACK && near(back.owed().back.batteryVolts, 199.99, 1e-3) &&
        near(back.owed().back.panelVolts, 199.99, 1e-3) && near(back.owed().back.chargeAmps, 199.99, 1e-3));
  CHECK(back.slots().hand == 2222222UL && back.slots().nowSeenSec == 0xFFFF);
  CHECK(back.slots().wattSec[47] == 1310700000.0f && back.slots().nowWattSec == 1310700000.0f);
  CHECK(back.today().useSec == 0xFFFFFFFFUL && back.today().useWattSec == 4294967295.0f);
  // An alarm or a repeat still to be told has the same figures without the readings: 39
  // characters fewer.
  s.alert = true;
  s.owed.event = EVENT_STILL_DARK;
  watch.restore(s);
  JsonDocument alarmDoc;
  writeState(watch, alarmDoc.to<JsonObject>());
  CHECK(!alarmDoc.overflowed());
  CHECK(measureJson(alarmDoc) == 1384);
  CHECK(readState(alarmDoc.as<JsonObjectConst>(), &back));
  CHECK(back.owed().event == EVENT_STILL_DARK && back.slots().hand == 2222222UL);
  // A usual copy, of a client that has run a day with its clock set, is about 700 characters.
  ClockRig rig(kMidnight);
  rig.start(kNight);
  for (uint32_t minute = 0; minute < 1450; ++minute) {
    rig.after(60, healthyDay(minute % 1440));
  }
  JsonDocument usual;
  writeState(rig.watch, usual.to<JsonObject>());
  CHECK(measureJson(usual) == 704);
}

#include "use_client.inc"

// ---------------------------------------------------------------------------------------------
// The server: a day's profile
// ---------------------------------------------------------------------------------------------

// A profile with `fill` at every half hour but for `levels`, which run on from half hour `first`,
// around the clock.
static const char *makeProfile(char *out, char fill, uint8_t first, const char *levels) {
  memset(out, fill, SLOTS);
  out[SLOTS] = '\0';
  for (size_t k = 0; levels[k] != '\0'; ++k) {
    out[(first + k) % SLOTS] = levels[k];
  }
  return out;
}

static void testDayProfile() {
  // A day with nothing in it has no profile.
  DayMark m = markOf(dayEnd(0), 1440, 600);
  CHECK(!hasProfile(m) && !profiled(m));
  for (uint8_t slot = 0; slot < SLOTS; ++slot) {
    CHECK(levelAt(m, slot) == LEVEL_UNKNOWN);
  }
  char text[SLOTS + 1];
  memset(text, 'x', sizeof(text));
  profileText(m, text);
  CHECK_TEXT(text, "");

  // Every level at every half hour, and its neighbours stay as they are.
  const int8_t kLevels[] = {LEVEL_UNKNOWN, LEVEL_NO_SUN, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
  for (uint8_t slot = 0; slot < SLOTS; ++slot) {
    for (size_t l = 0; l < sizeof(kLevels); ++l) {
      for (uint8_t other = 0; other < SLOTS; ++other) {
        setLevel(&m, other, 5);
      }
      setLevel(&m, slot, kLevels[l]);
      bool others = true;
      for (uint8_t other = 0; other < SLOTS; ++other) {
        others = others && (other == slot || levelAt(m, other) == 5);
      }
      CHECK(levelAt(m, slot) == kLevels[l] && others);
    }
  }
  // What is no level is kept as not known, and so is read what no level writes.
  const int8_t kNoLevels[] = {10, 11, 12, 127, -3, -128};
  for (size_t l = 0; l < sizeof(kNoLevels); ++l) {
    setLevel(&m, 7, 5);
    setLevel(&m, 7, kNoLevels[l]);
    CHECK(levelAt(m, 7) == LEVEL_UNKNOWN && levelAt(m, 6) == 5 && levelAt(m, 8) == 5);
  }
  m.prof[0] = 0xFC;
  m.prof[1] = 0xDE;
  CHECK(levelAt(m, 0) == LEVEL_UNKNOWN && levelAt(m, 1) == LEVEL_UNKNOWN);
  CHECK(levelAt(m, 2) == LEVEL_UNKNOWN && levelAt(m, 3) == LEVEL_UNKNOWN);

  // A level as its character, and back.
  for (size_t l = 0; l < sizeof(kLevels); ++l) {
    int8_t back = 99;
    CHECK(charLevel(levelChar(kLevels[l]), &back) && back == kLevels[l]);
  }
  CHECK(levelChar(LEVEL_UNKNOWN) == '-' && levelChar(LEVEL_NO_SUN) == '.' && levelChar(0) == '0' && levelChar(9) == '9');
  CHECK(levelChar(10) == '-' && levelChar(-3) == '-');
  const char kNoChars[] = {' ', '/', ':', 'a', 'x', '+', ',', '_', '\0', '\n'};
  for (size_t c = 0; c < sizeof(kNoChars); ++c) {
    int8_t level = 99;
    CHECK(!charLevel(kNoChars[c], &level));
  }

  // A profile as the daily report has it.
  m = markOf(dayEnd(0), 1440, 600);
  CHECK(setProfile(&m, kHillProfile, 326, 332));
  CHECK(hasProfile(m) && profiled(m) && m.peakWTenths == 326 && m.wattHours == 332);
  profileText(m, text);
  CHECK_TEXT(text, kHillProfile);
  CHECK(levelAt(m, 15) == LEVEL_NO_SUN && levelAt(m, 16) == 0 && levelAt(m, 25) == 9);
  CHECK(levelAt(m, 34) == 0 && levelAt(m, 35) == LEVEL_NO_SUN && levelAt(m, 47) == LEVEL_NO_SUN);
  // The day's other figures are left alone.
  CHECK(m.end == dayEnd(0) && m.seenMin == 1440 && m.sunMin == 600 && m.maxVTenths == 192 && m.bestWTenths == 549);
  char mixed[SLOTS + 1];
  CHECK(setProfile(&m, makeProfile(mixed, '-', 40, "..0123456789.."), 65535, 65535));
  profileText(m, text);
  CHECK_TEXT(text, "6789..----------------------------------..012345");
  CHECK(m.peakWTenths == 65535 && m.wattHours == 65535);

  // What is no profile is refused, and the day is left without one: the one it had is gone too.
  char longer[SLOTS + 2];
  memset(longer, '.', SLOTS + 1);
  longer[SLOTS + 1] = '\0';
  char shorter[SLOTS];
  memset(shorter, '.', SLOTS - 1);
  shorter[SLOTS - 1] = '\0';
  char letter[SLOTS + 1];
  makeProfile(letter, '.', 20, "0123x56");
  char space[SLOTS + 1];
  makeProfile(space, '.', 47, " ");
  const char *const kNoProfiles[] = {nullptr, "", "9", shorter, longer, letter, space, kNoProfile};
  for (size_t i = 0; i < sizeof(kNoProfiles) / sizeof(kNoProfiles[0]); ++i) {
    CHECK(setProfile(&m, kHillProfile, 326, 332));
    CHECK(!setProfile(&m, kNoProfiles[i], 326, 332));
    CHECK(!hasProfile(m) && !profiled(m) && m.peakWTenths == 0 && m.wattHours == 0);
    CHECK(m.end == dayEnd(0) && m.seenMin == 1440 && m.sunMin == 600 && m.maxVTenths == 192 && m.bestWTenths == 549);
  }
  // A best half hour and no half hour with sun do not go together. Without one, a profile with
  // no sun in it is one: a day without sun.
  const char *const kNightOnly = "................................................";
  CHECK(!setProfile(&m, kNightOnly, 1, 0));
  CHECK(!hasProfile(m));
  CHECK(setProfile(&m, kNightOnly, 0, 9));
  CHECK(hasProfile(m) && !profiled(m) && m.wattHours == 9);
  // Sun and no power is a profile too. It says nothing of the panel.
  CHECK(setProfile(&m, "--------------------0000000000------------------", 0, 0));
  CHECK(hasProfile(m) && !profiled(m));
  // One half hour known is enough.
  CHECK(setProfile(&m, "-----------------------------------------------.", 0, 0));
  CHECK(hasProfile(m) && !profiled(m) && levelAt(m, 47) == LEVEL_NO_SUN && levelAt(m, 46) == LEVEL_UNKNOWN);
  CHECK(setProfile(&m, "9-----------------------------------------------", 1, 0));
  CHECK(hasProfile(m) && profiled(m));
  clearProfile(&m);
  CHECK(!hasProfile(m) && !profiled(m) && m.peakWTenths == 0 && m.wattHours == 0);
  profileText(m, text);
  CHECK_TEXT(text, "");
}

// The day of a daily report with `extra` after its figures.
static bool readDayWith(const char *extra, DayMark *mark) {
  char json[320];
  snprintf(json, sizeof(json), "{\"seen\":1440,\"sun\":600,\"vMax\":19.2,\"wMax\":54.9%s}", extra);
  uint16_t darkHours = 0;
  return readDayText(json, dayEnd(1), mark, &darkHours);
}

static void testReadDayWithProfile() {
  DayMark m;
  memset(&m, 0x55, sizeof(m));
  char text[SLOTS + 1];
  CHECK(readDayWith(",\"wh\":331.8,\"pk\":32.6,\"prof\":\"................0123456789876543210.............\"", &m));
  CHECK(m.end == dayEnd(1) && m.seenMin == 1440 && m.sunMin == 600 && m.maxVTenths == 192 && m.bestWTenths == 549);
  CHECK(m.peakWTenths == 326 && m.wattHours == 332 && hasProfile(m));
  profileText(m, text);
  CHECK_TEXT(text, kHillProfile);
  // The best half hour to a tenth of a watt, the energy to a watt-hour.
  CHECK(readDayWith(",\"wh\":331.4,\"pk\":32.64,\"prof\":\"................0123456789876543210.............\"", &m));
  CHECK(m.peakWTenths == 326 && m.wattHours == 331);
  CHECK(readDayWith(",\"wh\":331.6,\"pk\":32.66,\"prof\":\"................0123456789876543210.............\"", &m));
  CHECK(m.peakWTenths == 327 && m.wattHours == 332);
  CHECK(readDayWith(",\"wh\":0,\"pk\":0.04,\"prof\":\"................0123456789876543210.............\"", &m));
  CHECK(m.peakWTenths == 0 && m.wattHours == 0 && hasProfile(m) && !profiled(m));
  // Both stop at what the day keeps.
  CHECK(readDayWith(",\"wh\":480000,\"pk\":20000,\"prof\":\"................0123456789876543210.............\"", &m));
  CHECK(m.peakWTenths == 65535 && m.wattHours == 65535);
  CHECK(readDayWith(",\"wh\":65534.4,\"pk\":6553.44,\"prof\":\"................0123456789876543210.............\"", &m));
  CHECK(m.peakWTenths == 65534 && m.wattHours == 65534);
  // A day without sun.
  CHECK(readDayWith(",\"wh\":9.2,\"pk\":0,\"prof\":\"................................................\"", &m));
  CHECK(hasProfile(m) && !profiled(m) && m.wattHours == 9);

  // A day whose profile is not one this version reads is taken all the same, without it.
  const char *const kRefused[] = {
      "",
      ",\"wh\":331.8,\"pk\":32.6",
      ",\"pk\":32.6,\"prof\":\"................0123456789876543210.............\"",
      ",\"wh\":331.8,\"prof\":\"................0123456789876543210.............\"",
      ",\"wh\":-1,\"pk\":32.6,\"prof\":\"................0123456789876543210.............\"",
      ",\"wh\":480000.5,\"pk\":32.6,\"prof\":\"................0123456789876543210.............\"",
      ",\"wh\":\"331.8\",\"pk\":32.6,\"prof\":\"................0123456789876543210.............\"",
      ",\"wh\":331.8,\"pk\":-0.1,\"prof\":\"................0123456789876543210.............\"",
      ",\"wh\":331.8,\"pk\":20000.5,\"prof\":\"................0123456789876543210.............\"",
      ",\"wh\":331.8,\"pk\":null,\"prof\":\"................0123456789876543210.............\"",
      ",\"wh\":331.8,\"pk\":32.6,\"prof\":48",
      ",\"wh\":331.8,\"pk\":32.6,\"prof\":[\"................0123456789876543210.............\"]",
      ",\"wh\":331.8,\"pk\":32.6,\"prof\":\"...............0123456789876543210.............\"",
      ",\"wh\":331.8,\"pk\":32.6,\"prof\":\".................0123456789876543210.............\"",
      ",\"wh\":331.8,\"pk\":32.6,\"prof\":\"................0123456789x76543210.............\"",
      ",\"wh\":331.8,\"pk\":32.6,\"prof\":\"------------------------------------------------\"",
      ",\"wh\":331.8,\"pk\":32.6,\"prof\":\"................................................\"",
  };
  for (size_t i = 0; i < sizeof(kRefused) / sizeof(kRefused[0]); ++i) {
    memset(&m, 0x55, sizeof(m));
    CHECK(readDayWith(kRefused[i], &m));
    CHECK(m.seenMin == 1440 && m.sunMin == 600 && m.maxVTenths == 192 && m.bestWTenths == 549);
    CHECK(!hasProfile(m) && m.peakWTenths == 0 && m.wattHours == 0);
  }
  // A profile is no day by itself.
  uint16_t darkHours = 0;
  CHECK(!readDayText("{\"wh\":331.8,\"pk\":32.6,\"prof\":\"................0123456789876543210.............\"}", dayEnd(1),
                     &m, &darkHours));
  // readProfile() by itself: what the day had is gone when the report has none.
  CHECK(setProfile(&m, kHillProfile, 326, 332));
  JsonDocument none;
  none["seen"] = 1440;
  CHECK(!readProfile(none.as<JsonObjectConst>(), &m));
  CHECK(!hasProfile(m) && m.peakWTenths == 0 && m.wattHours == 0);
}

// ---------------------------------------------------------------------------------------------
// The server: the shape of a day
// ---------------------------------------------------------------------------------------------

// The half hours of a profile with sun, as bits.
static uint64_t sunBits(const char *prof) {
  uint64_t bits = 0;
  for (uint8_t i = 0; i < SLOTS; ++i) {
    if (prof[i] >= '0' && prof[i] <= '9') {
      bits |= 1ULL << i;
    }
  }
  return bits;
}

static void testSunSpan() {
  uint8_t first = 99;
  // No sun at all, or sun around the clock: no sun's time to speak of.
  CHECK(sunSpan(0, &first) == 0 && first == 0);
  first = 99;
  CHECK(sunSpan((1ULL << SLOTS) - 1ULL, &first) == 0 && first == 0);
  // Bits beyond the day's half hours are not looked at.
  CHECK(sunSpan(~0ULL, &first) == 0 && first == 0);
  CHECK(sunSpan(1ULL << 50, &first) == 0 && first == 0);
  CHECK(sunSpan((1ULL << 50) | (1ULL << 7), &first) == 1 && first == 7);

  CHECK(sunSpan(sunBits(kHillProfile), &first) == 19 && first == 16);
  // One half hour with sun, and one without.
  CHECK(sunSpan(1ULL << 0, &first) == 1 && first == 0);
  CHECK(sunSpan(1ULL << 47, &first) == 1 && first == 47);
  CHECK(sunSpan(((1ULL << SLOTS) - 1ULL) & ~(1ULL << 0), &first) == 47 && first == 1);
  CHECK(sunSpan(((1ULL << SLOTS) - 1ULL) & ~(1ULL << 47), &first) == 47 && first == 0);
  CHECK(sunSpan(((1ULL << SLOTS) - 1ULL) & ~(1ULL << 20), &first) == 47 && first == 21);
  // The sun's time runs over midnight UTC, as it does east of Greenwich.
  char prof[SLOTS + 1];
  CHECK(sunSpan(sunBits(makeProfile(prof, '.', 42, "012345543210")), &first) == 12 && first == 42);
  CHECK(sunSpan(sunBits(makeProfile(prof, '.', 47, "99")), &first) == 2 && first == 47);
  CHECK(sunSpan(sunBits(makeProfile(prof, '.', 1, "99")), &first) == 2 && first == 1);
  // A stretch without sun inside it: the night is the longest stretch, the others are of the day.
  CHECK(sunSpan(sunBits(makeProfile(prof, '.', 10, "99999...9999999999999")), &first) == 21 && first == 10);
  CHECK(sunSpan(sunBits(makeProfile(prof, '.', 40, "9.......9999999")), &first) == 15 && first == 40);
  // Half hours that are not known have no sun here: a client that is off at night.
  CHECK(sunSpan(sunBits(makeProfile(prof, '-', 20, "5678999876543210")), &first) == 16 && first == 20);
  // Of two stretches without sun of one length, the first from 00:00 on is the night.
  for (uint8_t i = 0; i < SLOTS; ++i) prof[i] = i < 12 || (i >= 24 && i < 36) ? '9' : '.';
  CHECK(sunSpan(sunBits(prof), &first) == 36 && first == 24);
  for (uint8_t i = 0; i < SLOTS; ++i) prof[i] = (i >= 6 && i < 18) || (i >= 30 && i < 42) ? '9' : '.';
  CHECK(sunSpan(sunBits(prof), &first) == 36 && first == 30);  // the stretch from 09:00 is the first: the one over midnight starts at 21:00
}

static DayShape shapeOfText(const char *prof, uint16_t peakWTenths = 500) {
  DayMark m = markOf(dayEnd(0), 1440, 600);
  CHECK(setProfile(&m, prof, peakWTenths, 300));
  return shapeOf(m);
}

static bool isShape(const DayShape &shape, Shape kind, bool working, bool allDay) {
  return shape.kind == kind && shape.working == working && shape.allDay == allDay;
}

static void testDayShapes() {
  char prof[SLOTS + 1];
  // A hill from dawn to dusk: the battery took all the panel gave, all day.
  CHECK(isShape(shapeOfText(kHillProfile), SHAPE_WHOLE, true, true));
  // A day without a profile, without sun, or with sun around the clock: nothing is read.
  CHECK(isShape(shapeOf(markOf(dayEnd(0), 1440, 600)), SHAPE_NONE, false, false));
  CHECK(isShape(shapeOfText("................................................", 0), SHAPE_NONE, false, false));
  CHECK(isShape(shapeOfText("999999999999999999999999999999999999999999999999"), SHAPE_NONE, false, false));

  // The sun's time is read from 12 half hours on.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 20, "15799975310")), SHAPE_NONE, false, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 20, "157999975310")), SHAPE_WHOLE, true, false));
  // ... and only when every half hour of it is known. One that is not known, outside it, is no matter.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 16, "012345678-876543210")), SHAPE_NONE, false, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 16, "0-23456789876543210")), SHAPE_NONE, false, false));
  makeProfile(prof, '.', 16, "0123456789876543210");
  prof[5] = '-';
  prof[40] = '-';
  CHECK(isShape(shapeOfText(prof), SHAPE_WHOLE, true, true));
  // Over midnight UTC it reads the same.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 40, "0123456789876543210")), SHAPE_WHOLE, true, true));

  // A table and not a hill: the battery was full by mid-morning and set the power from then on.
  CHECK(isShape(shapeOfText("..............299997555555555555552............."), SHAPE_WHOLE, false, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "0499999999999999940")), SHAPE_WHOLE, false, false));
  // 60% of the sun's time at 8 tenths or more is still a hill (12 of 20), a half hour more is not.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "01578888888888887510")), SHAPE_WHOLE, true, true));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "01588888888888887510")), SHAPE_WHOLE, false, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "01577777777777777510")), SHAPE_WHOLE, true, true));

  // Working: half of the middle third at 7 tenths or more. Of 12 half hours the middle third is
  // the 5th to the 8th.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 20, "157977665421")), SHAPE_WHOLE, true, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 20, "157976665421")), SHAPE_WHOLE, false, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 20, "999966667999")), SHAPE_WHOLE, false, false));
  // ... of 13, the 5th to the 9th: 3 of the 5.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 20, "1579777665421")), SHAPE_WHOLE, true, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 20, "1579776665421")), SHAPE_WHOLE, false, false));

  // Until evening: the later half of the sun's time gave 80% of the earlier half. Here the
  // earlier six sum to 38.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 20, "157997777631")), SHAPE_WHOLE, true, true));   // 31
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 20, "157997777531")), SHAPE_WHOLE, true, false));  // 30
  // With an odd number the middle half hour is of neither half.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 20, "1579970777631")), SHAPE_WHOLE, true, true));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 20, "1579979777531")), SHAPE_WHOLE, true, false));
  // A half hour without sun inside the sun's time counts as nothing given.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 20, "157997.77763100")), SHAPE_WHOLE, true, false));

  // The start was not seen: the client had no polls before a first half hour that is no dawn.
  CHECK(isShape(shapeOfText(makeProfile(prof, '-', 20, "5678999876543210")), SHAPE_CUT, true, false));
  makeProfile(prof, '.', 20, "5678999876543210");
  prof[19] = '-';
  CHECK(isShape(shapeOfText(prof), SHAPE_CUT, true, false));
  // A first half hour at 1 tenth or under is dawn, whatever came before it, ...
  CHECK(isShape(shapeOfText(makeProfile(prof, '-', 20, "1678999876543210")), SHAPE_WHOLE, true, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '-', 20, "0678999876543210")), SHAPE_WHOLE, true, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '-', 20, "2678999876543210")), SHAPE_CUT, true, false));
  // ... and so is any first half hour after one that had no sun.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 20, "5678999876543210")), SHAPE_WHOLE, true, false));
  // A day without its start is never one that worked until evening, however it ended.
  CHECK(isShape(shapeOfText(makeProfile(prof, '-', 20, "567899999999")), SHAPE_NONE, false, false));
  makeProfile(prof, '-', 20, "567777777777");
  prof[32] = '.';
  CHECK(isShape(shapeOfText(prof), SHAPE_CUT, true, false));

  // The end was not seen (the client lost power before dusk): nothing is read from the day.
  CHECK(isShape(shapeOfText(makeProfile(prof, '-', 16, "01234567899876")), SHAPE_NONE, false, false));
  makeProfile(prof, '.', 16, "01234567899876");
  prof[30] = '-';
  CHECK(isShape(shapeOfText(prof), SHAPE_NONE, false, false));
  // A last half hour at 1 tenth or under is dusk.
  CHECK(isShape(shapeOfText(makeProfile(prof, '-', 16, "01234567899871")), SHAPE_WHOLE, true, true));
  CHECK(isShape(shapeOfText(makeProfile(prof, '-', 16, "01234567899872")), SHAPE_NONE, false, false));
}

// ---------------------------------------------------------------------------------------------
// The server: what the profiles say, against the simulation
// ---------------------------------------------------------------------------------------------

// One day of a simulated fortnight, and what tests/host/panel_day/sim/rules_sim.py reads after it.
struct SimDay {
  uint32_t end;
  uint16_t peakWTenths;
  uint16_t wattHours;
  const char *prof;
  uint8_t said;       // VERDICT_... after this day
  uint16_t best;      // the reading of the days held: Reading::bestWTenths, ...
  uint8_t below;
  uint8_t workDays;
  uint8_t smallDays;
  uint8_t cutDays;
  uint64_t firm;      // the shaded half hours with WITNESS_DAYS witnesses
  uint64_t kept;      // ... and with SHADE_END_DAYS at NOTCH_HOLD_PERCENT, which keep it said
  uint8_t kind;       // the day's own shape: Shape, ...
  uint8_t working;
  uint8_t allDay;
};

struct SimFortnight {
  const char *name;
  uint16_t labelW;
  SimDay days[14];
};

static const SimFortnight kFortnights[] = {
#include "fortnights.inc"
};

static const SimFortnight *fortnightNamed(const char *name) {
  for (size_t i = 0; i < sizeof(kFortnights) / sizeof(kFortnights[0]); ++i) {
    if (strcmp(kFortnights[i].name, name) == 0) {
      return &kFortnights[i];
    }
  }
  CHECK(false);
  return &kFortnights[0];
}

static DayMark markOfSimDay(const SimDay &d) {
  DayMark m = markOf(d.end, 1440, 600);
  // A day whose client was off around the clock has no profile.
  const bool taken = setProfile(&m, d.prof, d.peakWTenths, d.wattHours);
  CHECK(taken == (strcmp(d.prof, kNoProfile) != 0));
  return m;
}

// The panel after the first `days` days of a fortnight.
static ClientPanel panelAfter(const SimFortnight &f, int days = 14) {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int i = 0; i < days; ++i) {
    uint16_t changes = 0;
    CHECK(panel.addDay(markOfSimDay(f.days[i]), 0, &changes, labelOnly(f.labelW)));
  }
  return panel;
}

static void testFortnights() {
  const size_t count = sizeof(kFortnights) / sizeof(kFortnights[0]);
  CHECK(count == 39);
  unsigned weak = 0;
  unsigned small = 0;
  unsigned shade = 0;
  unsigned held = 0;  // days on which shade is said with no half hour that shows it
  for (size_t f = 0; f < count; ++f) {
    const SimFortnight &fortnight = kFortnights[f];
    ClientPanel panel;
    memset(&panel, 0, sizeof(panel));
    uint8_t saidBefore = 0;
    uint8_t owed = 0;
    unsigned wrong = 0;
    for (int i = 0; i < 14; ++i) {
      const SimDay &d = fortnight.days[i];
      const DayMark m = markOfSimDay(d);
      // The day's own shape.
      const DayShape shape = shapeOf(m);
      if (shape.kind != d.kind || shape.working != (d.working != 0) || shape.allDay != (d.allDay != 0)) ++wrong;
      uint16_t changes = 0xFFFF;
      CHECK(panel.addDay(m, 0, &changes, labelOnly(fortnight.labelW)));
      // What is said after it, and what the days held read as.
      if (panel.verdicts != d.said || panel.labelW != fortnight.labelW) ++wrong;
      const Reading r = readDays(panel.strip, fortnight.labelW);
      if (r.bestWTenths != d.best || r.below != (d.below != 0) || r.workDays != d.workDays ||
          r.smallDays != d.smallDays || r.cutDays != d.cutDays) {
        ++wrong;
      }
      if (r.weak != (r.below && r.workDays >= 3) || r.small != (fortnight.labelW > 0 && !r.below && r.smallDays >= 5)) {
        ++wrong;
      }
      if (shadeSlots(panel.strip, WITNESS_DAYS) != d.firm ||
          shadeSlots(panel.strip, SHADE_END_DAYS, NOTCH_HOLD_PERCENT) != d.kept) {
        ++wrong;
      }
      if (shadeSlotsToTell(panel.strip) != (d.firm != 0 ? d.firm : d.kept)) ++wrong;
      if ((d.said & VERDICT_SHADE) != 0 && d.firm == 0 && d.kept == 0) ++held;
      // What begins and ends with it, and what is owed from then on.
      uint8_t expected = 0;
      const uint8_t kVerdicts[] = {VERDICT_WEAK, VERDICT_SMALL, VERDICT_SHADE};
      const uint8_t kBegan[] = {CHANGE_WEAK_BEGAN, CHANGE_SMALL_BEGAN, CHANGE_SHADE_BEGAN};
      const uint8_t kEnded[] = {CHANGE_WEAK_ENDED, CHANGE_SMALL_ENDED, CHANGE_SHADE_ENDED};
      const uint8_t kOwed[] = {OWED_WEAK, OWED_SMALL, OWED_SHADE};
      for (int v = 0; v < 3; ++v) {
        const bool was = (saidBefore & kVerdicts[v]) != 0;
        const bool is = (d.said & kVerdicts[v]) != 0;
        if (is && !was) {
          expected |= kBegan[v];
          owed |= kOwed[v];
        } else if (was && !is) {
          expected |= kEnded[v];
          owed &= (uint8_t)~kOwed[v];
        }
      }
      if (changes != expected || panel.owed != owed) ++wrong;
      saidBefore = d.said;
      if (wrong != 0) {
        printf("  (fortnight \"%s\", day %d: the C++ and the simulation differ)\n", fortnight.name, i);
        break;
      }
    }
    CHECK(wrong == 0);
    // Weak and too small are never said together, and neither without a label.
    CHECK((panel.verdicts & (VERDICT_WEAK | VERDICT_SMALL)) != (VERDICT_WEAK | VERDICT_SMALL));
    CHECK(fortnight.labelW > 0 || (panel.verdicts & (VERDICT_WEAK | VERDICT_SMALL)) == 0);
    weak += (panel.verdicts & VERDICT_WEAK) != 0 ? 1U : 0U;
    small += (panel.verdicts & VERDICT_SMALL) != 0 ? 1U : 0U;
    shade += (panel.verdicts & VERDICT_SHADE) != 0 ? 1U : 0U;

    // The panel through the server's file and back, and judged again from what was read: the
    // same is said.
    char line[CLIENT_LINE_MAX + 1];
    const size_t length = writeClientLine("dev:860000000000001", panel, line, sizeof(line));
    CHECK(length > 0);
    char uid[CLIENT_ID_MAX + 1];
    ClientPanel read;
    CHECK(readClientLine(line, uid, sizeof(uid), &read));
    CHECK(samePanel(read, panel));
    CHECK(judge(read.verdicts, read.strip, read.labelW, nullptr, read.labelW, read.raisedAt, read.shadeKept(),
                read.shadeShoulders) == panel.verdicts);
    // The same day again (its report handled twice) changes nothing.
    uint16_t again = 0xFFFF;
    const ClientPanel before = panel;
    CHECK(panel.addDay(markOfSimDay(fortnight.days[13]), 0, &again, labelOnly(fortnight.labelW)));
    CHECK(again == 0 && samePanel(panel, before));
  }
  // What the 39 end as: the fully grey fortnight is the one that reads as weak and is not.
  CHECK(weak == 6 && small == 10 && shade == 7);
  // Two of them reach the hold of the half hours kept (ClientPanel::shadeKept()): a clear day and
  // the 8 days of grey after it, and a clear day, then a dim one after what shaded the panel was
  // taken away.
  CHECK(held == 11);
  // One of them by its name, whole and in part, as the tests below take them.
  const SimFortnight *shaded = fortnightNamed("shade 10:30 to 11:45, hungry, clear winter");
  CHECK(panelAfter(*shaded).verdicts == (VERDICT_SMALL | VERDICT_SHADE));
  CHECK(panelAfter(*shaded, 3).strip.size() == 3 && panelAfter(*shaded, 3).verdicts == 0);
}

// ---------------------------------------------------------------------------------------------
// The server: what the profiles say, by hand
// ---------------------------------------------------------------------------------------------

// A table: the battery was full by mid-morning.
static const char *const kTableProfile = "..............299997555555555555552.............";
// The hill with a notch from 11:00 to 12:00 UTC.
static const char *const kNotchProfile = "................0123452289876543210.............";
// The same dip read shallower: the day's best held down by the battery (3 tenths between 6 and
// 9), or haze that half fills it (3 tenths between 5 and 8).
static const char *const kShallowNotch = "................0123463399876543210.............";
static const char *const kShallowerNotch = "................0123453389876543210.............";

static DayMark profileDay(int day, const char *prof, uint16_t peakWTenths, uint16_t wattHours, uint16_t sunMin = 600) {
  DayMark m = markOf(dayEnd(day), 1440, sunMin);
  CHECK(setProfile(&m, prof, peakWTenths, wattHours));
  return m;
}

// Adds a day with a profile and gives what it changed.
static uint16_t addProfileDay(ClientPanel &panel, int day, const char *prof, uint16_t peakWTenths, uint16_t wattHours,
                              uint16_t label, uint16_t sunMin = 600) {
  uint16_t changes = 0xFFFF;
  CHECK(panel.addDay(profileDay(day, prof, peakWTenths, wattHours, sunMin), 0, &changes, labelOnly(label)));
  return changes;
}

static void testWeakPanel() {
  // A 70 W label, and a panel that gives 18.1 W at its best while the battery takes all it
  // gives: weak from the third such day on.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  CHECK(addProfileDay(panel, 0, kHillProfile, 181, 111, 70) == 0);
  CHECK(addProfileDay(panel, 1, kHillProfile, 181, 111, 70) == 0);
  CHECK(panel.verdicts == 0 && panel.owed == 0 && panel.status() == STATUS_OK && panel.labelW == 70);
  CHECK(addProfileDay(panel, 2, kHillProfile, 181, 111, 70) == CHANGE_WEAK_BEGAN);
  CHECK(panel.verdicts == VERDICT_WEAK && panel.owed == OWED_WEAK && panel.status() == STATUS_WEAK);
  Reading r;
  CHECK(judge(panel.verdicts, panel.strip, 70, &r) == VERDICT_WEAK);
  CHECK(r.bestWTenths == 181 && r.mostWattHours == 111 && r.profiledDays == 3 && r.workDays == 3 && r.below && r.weak &&
        !r.small);
  // It is said once.
  CHECK(addProfileDay(panel, 3, kHillProfile, 181, 111, 70) == 0);
  panel.told(OWED_WEAK);
  CHECK(panel.owed == 0 && panel.verdicts == VERDICT_WEAK);
  // A better day that is still under half the label: the days at its level are now too few, and
  // it stays said all the same.
  CHECK(addProfileDay(panel, 4, kHillProfile, 349, 200, 70) == 0);
  CHECK(readDays(panel.strip, 70).workDays == 1 && !readDays(panel.strip, 70).weak && readDays(panel.strip, 70).below);
  CHECK(panel.verdicts == VERDICT_WEAK);
  // WEAK_END_PERCENT of the rated power at its best (38.5 W of 70 W): no longer weak.
  CHECK(addProfileDay(panel, 5, kHillProfile, 385, 200, 70) == CHANGE_WEAK_ENDED);
  CHECK(panel.verdicts == 0 && panel.owed == 0 && panel.status() == STATUS_OK);

  // An end takes back an alert that was not sent yet.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) addProfileDay(panel, day, kHillProfile, 181, 111, 70);
  CHECK(panel.owed == OWED_WEAK);
  CHECK(addProfileDay(panel, 3, kHillProfile, 400, 250, 70) == CHANGE_WEAK_ENDED);
  CHECK(panel.owed == 0);

  // A low best says nothing while the battery fills by mid-morning: it sets the power then.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 14; ++day) {
    CHECK(addProfileDay(panel, day, kTableProfile, 85, 52, 70) == 0);
  }
  CHECK(readDays(panel.strip, 70).below && readDays(panel.strip, 70).workDays == 0);
  CHECK(panel.verdicts == 0 && panel.status() == STATUS_OK);
  // Two working days among them are not enough, a third is.
  memset(&panel, 0, sizeof(panel));
  const char *const kTwoOfFive[] = {kHillProfile, kTableProfile, kTableProfile, kHillProfile, kTableProfile};
  for (int day = 0; day < 5; ++day) {
    CHECK(addProfileDay(panel, day, kTwoOfFive[day], 181, 111, 70) == 0);
  }
  CHECK(addProfileDay(panel, 5, kHillProfile, 181, 111, 70) == CHANGE_WEAK_BEGAN);

  // Days at the panel's level: a working day counts with a best half hour of 75% of the best of
  // all, and, as a whole day, with 85% of the most energy of any.
  memset(&panel, 0, sizeof(panel));
  addProfileDay(panel, 0, kTableProfile, 200, 100, 70);  // the best and the most
  addProfileDay(panel, 1, kHillProfile, 150, 85, 70);
  addProfileDay(panel, 2, kHillProfile, 150, 85, 70);
  CHECK(addProfileDay(panel, 3, kHillProfile, 149, 85, 70) == 0);  // 74.5% of the best
  CHECK(addProfileDay(panel, 4, kHillProfile, 150, 84, 70) == 0);  // 84% of the most
  CHECK(readDays(panel.strip, 70).workDays == 2);
  CHECK(addProfileDay(panel, 5, kHillProfile, 150, 85, 70) == CHANGE_WEAK_BEGAN);
  // A day without its start has less energy whatever the panel gave, so only its best counts.
  memset(&panel, 0, sizeof(panel));
  char cut[SLOTS + 1];
  makeProfile(cut, '-', 20, "5678999876543210");
  addProfileDay(panel, 0, kTableProfile, 200, 100, 70);
  addProfileDay(panel, 1, cut, 150, 40, 70);
  addProfileDay(panel, 2, cut, 150, 40, 70);
  CHECK(addProfileDay(panel, 3, cut, 149, 40, 70) == 0);
  CHECK(addProfileDay(panel, 4, cut, 150, 1, 70) == CHANGE_WEAK_BEGAN);

  // Under half the label, to the tenth of a watt: 18.1 W is under half of 37 W and not of 36 W.
  for (uint16_t label = 35; label <= 38; ++label) {
    memset(&panel, 0, sizeof(panel));
    for (int day = 0; day < 3; ++day) addProfileDay(panel, day, kHillProfile, 181, 111, label);
    CHECK((panel.verdicts == VERDICT_WEAK) == (label >= 37));
    CHECK(panel.labelW == label);
  }
  // Without a label nothing is weak.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 14; ++day) {
    CHECK(addProfileDay(panel, day, kHillProfile, 181, 111, 0) == 0);
  }
  CHECK(panel.verdicts == 0 && panel.labelW == 0 && !readDays(panel.strip, 0).below);
  // The rated power is entered. A first one may come with another panel, so the days held before
  // it begin no weak: weak is said on the third work day after it. Corrected to 30 W, the day after
  // takes it back: 18.1 W is more than half of that, and a panel that gives what its label says to
  // a battery that takes it all day is too small.
  CHECK(addProfileDay(panel, 14, kHillProfile, 181, 111, 70) == 0);
  CHECK(panel.labelW == 70 && panel.owed == 0 && panel.raisedAt == dayEnd(13));
  CHECK(addProfileDay(panel, 15, kHillProfile, 181, 111, 70) == 0);
  CHECK(addProfileDay(panel, 16, kHillProfile, 181, 111, 70) == CHANGE_WEAK_BEGAN);
  CHECK(panel.labelW == 70 && panel.owed == OWED_WEAK);
  CHECK(addProfileDay(panel, 17, kHillProfile, 181, 111, 30) == (CHANGE_WEAK_ENDED | CHANGE_SMALL_BEGAN));
  CHECK(panel.labelW == 30 && panel.owed == OWED_SMALL && panel.verdicts == VERDICT_SMALL);
  // Back to 70 W: too small ends, its best now under half. A rated power raised from one entered
  // is also what a bigger panel brings, so the days held before it begin no weak: weak begins on
  // the third work day after the rise. Then taken out with the verdict on: it ends too.
  CHECK(addProfileDay(panel, 18, kHillProfile, 181, 111, 70) == CHANGE_SMALL_ENDED);
  CHECK(panel.owed == 0 && panel.verdicts == 0 && panel.raisedAt == dayEnd(17));
  CHECK(addProfileDay(panel, 19, kHillProfile, 181, 111, 70) == 0);
  CHECK(addProfileDay(panel, 20, kHillProfile, 181, 111, 70) == CHANGE_WEAK_BEGAN);
  CHECK(panel.owed == OWED_WEAK && panel.verdicts == VERDICT_WEAK);
  CHECK(addProfileDay(panel, 21, kHillProfile, 181, 111, 0) == CHANGE_WEAK_ENDED);
  CHECK(panel.labelW == 0 && panel.verdicts == 0 && panel.owed == 0);
  // The largest label there is.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) addProfileDay(panel, day, kHillProfile, 65535, 65535, 65535);
  CHECK(panel.verdicts == VERDICT_WEAK);  // 6553.5 W of 65535 W
}

// The days on which the charger, not the panel, set the power after the best (shapeOf()). After
// the day's first half hour at its best level, a stretch of half hours within one level of each
// other, at 3 tenths of the best or more (PLATEAU_LEVEL), while the sun's course fell by half
// (PLATEAU_COURSE_PERCENT). Or, right after the half hours from there on at 8 tenths or more (the
// battery's absorption), a stretch at one level, at 3 tenths or more, while the course fell to two
// thirds (FLOAT_COURSE_PERCENT: the float). A battery that took all the panel gave would have
// followed the sun down, so such a day is neither a working day nor one on which the battery took
// all it gave until evening.
static void testDaysTheChargerHeld() {
  char prof[SLOTS + 1];
  // 21 half hours of sun from 07:00 UTC; after the best, 4 tenths from the 15th to the 19th, while
  // the sun's course fell to 49% of what it was at the 15th (185 of 377): held. Before, this was a
  // day on which the battery took all the panel gave, all day.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012346789999864444410")), SHAPE_WHOLE, false, false));
  // Held from half an hour later, while the course fell to 54% (185 of 341): the battery may still
  // have taken all, and nothing is taken from the day.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012346789999876444410")), SHAPE_WHOLE, true, true));
  // At 3 tenths it is held; at 2 it is not.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012346789999863333310")), SHAPE_WHOLE, false, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012346789999862222210")), SHAPE_WHOLE, true, false));
  // One level apart it is held; two apart it is not.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012346789999864343410")), SHAPE_WHOLE, false, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012346789999865353510")), SHAPE_WHOLE, true, true));
  // Only after the day's best: haze that thins as the sun goes down can hold a hungry battery's
  // power at 8 tenths until its best, late in the afternoon.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "024677777788888888940")), SHAPE_WHOLE, true, true));
  // A day without its start (no polls at sunrise) is held all the same, and is no working day.
  CHECK(isShape(shapeOfText(makeProfile(prof, '-', 18, "46789999988655551")), SHAPE_CUT, false, false));
  // A day of 15 hours of sun, at 4 and then 3 tenths while the course fell to 51% (459 of 899):
  // not held. (A weak panel's day in the simulation, on which its battery was full.)
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 11, "001234678999887444444333332100")), SHAPE_WHOLE, true, false));

  // The float after the absorption. Fog until 13:00 in winter, on a full battery: the battery
  // filled at the day's best, the charger held that through its absorption until 16:00, and then
  // its float, at 6 tenths for two half hours while the course fell to 63% (117 of 185): held.
  // Before, this was a day on which the battery took all the panel gave, all day: neither the hold
  // at the best (to 60% of the course, 245 of 405) nor the float fell to half.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012345678888999999663")), SHAPE_WHOLE, false, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012345678888999999553")), SHAPE_WHOLE, false, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "001234566777999999442")), SHAPE_WHOLE, false, false));
  // The absorption's power can fall a level as the battery tops up: the float after it is seen all
  // the same.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012345678999999988663")), SHAPE_WHOLE, false, false));
  // At 3 tenths it is held; at 2 it is not.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012345678888999999331")), SHAPE_WHOLE, false, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012345678888999999221")), SHAPE_WHOLE, true, true));
  // Two thirds is the bar: 5 tenths from the 15th half hour to the 18th, while the course fell to
  // 65% (245 of 377), is held; from the 12th to the 17th, while it fell to 68% (297 of 437), it is
  // not. Nor is a float of two half hours an hour before dusk (to 76%, 185 of 245).
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012345678999995555321")), SHAPE_WHOLE, false, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012345678995555554321")), SHAPE_WHOLE, true, true));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012345678899999995531")), SHAPE_WHOLE, true, true));
  // Only right after the best's half hours: later on, a hungry battery's power can stay at one
  // level for a while under cloud that thins as the sun goes down.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012345678999975555321")), SHAPE_WHOLE, true, true));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012345678999999987441")), SHAPE_WHOLE, true, true));
  // A float that steps down from 7 tenths to 6 right after the absorption and stays there while the
  // course falls to 56% from its first half hour (459 to 259), and to 54% from the course's highest
  // within it (483 to 259): an overcast winter afternoon of a site whose battery stays
  // full (in the simulated seasons, 140 W at 24 V with a light load). Within 6 and 7 tenths a power
  // that followed the sun keeps three quarters of its highest: held (STEP_COURSE_PERCENT). Before,
  // a working day.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 13, "0258999977766666666410")), SHAPE_WHOLE, false, false));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 13, "0148999977766666666410")), SHAPE_WHOLE, false, false));
  // Such a day of the simulated seasons now, their charger passing no more than the panel gives: 7
  // tenths for eight half hours after the absorption, then 6, while the course falls to 59% from
  // the float's first half hour (391 to 231), and to 58% from the course's highest within it (399
  // to 231): held with a bar of 58% or more. Without the rule, two or three such days said weak of
  // a healthy panel in each of six winters.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "01479999777777776410")), SHAPE_WHOLE, false, false));
  // ... but not one that the sun brings under while the course is still at 69% (315 of 459): the
  // gap that the header's top comment names, pinned.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 13, "0258999977766666664410")), SHAPE_WHOLE, true, false));
  // What it cannot see (the header's top comment, "What none of this sees"): an absorption that
  // ends a little after 16:00, so that its float fills one whole half hour only. The half hour it
  // shares with the absorption is at 6 or 7 tenths, the float at 5: still a day on which the
  // battery took all the panel gave.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012345678888999999653")), SHAPE_WHOLE, true, true));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012345678888999999753")), SHAPE_WHOLE, true, true));
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "002345677888999999653")), SHAPE_WHOLE, true, true));
  // The simulation's day now (the header's example), its charger passing no more than the panel
  // gives: the same, with the foggy morning at 7 tenths and not 8.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012345667777999999653")), SHAPE_WHOLE, true, true));
  // ... and the other kind that the header names: an absorption of 170 minutes that ends at 15:50,
  // whose last half hour is at 7 tenths, under TABLE_LEVEL, so that the float is taken to begin
  // there. Its two half hours at 5 tenths, over which the course falls only to 63% (185 to 117),
  // are not held either: a working day, all day.
  CHECK(isShape(shapeOfText(makeProfile(prof, '.', 14, "012345667777999997553")), SHAPE_WHOLE, true, true));

  // Clear days of panels turned toward the west, or that follow the sun, from a model of clear days
  // in air of average clarity (the air the light goes through, and the sky's own light) at 30 to 48
  // degrees of latitude. Their power stays near its best into the afternoon and then falls fast, and
  // none of them is held: they are days on which the battery took all the panel gave. A bar of 70%
  // for any stretch at 8 or 9 tenths would hold each of these.
  static const char *const kClearTurned[] = {
      "...............00000124578999998630.............",  // 30 degrees, winter, tilted 45, facing west
      "...............00000012457899999740.............",  // 30, winter, a wall facing 240 degrees
      ".............000000123567899999987520...........",  // 30, equinox, tilted 45, facing west
      "..........000000000012345778999999875410........",  // 40, summer, tilted 60, facing west
      "............0246788999999999998876520...........",  // 40, equinox, following the sun
      "..........02456788999999999999988765420.........",  // 30, summer, following the sun
  };
  for (const char *const turned : kClearTurned) {
    CHECK(isShape(shapeOfText(turned), SHAPE_WHOLE, true, true));
  }
  // In clean air (a second model of clear days), a steep panel turned well west of south stays at 8
  // or 9 tenths so late into the afternoon that the course falls by half meanwhile, and its clear
  // days can be held, as the header's top comment says: the gap, pinned.
  // 46 degrees, 12 February, a wall facing 240 degrees: held.
  CHECK(isShape(shapeOfText("..............00011113467899999851.............."), SHAPE_WHOLE, false, false));
  // 42 degrees, 23 April, tilted 50 degrees, facing west: held.
  CHECK(isShape(shapeOfText("...........000000111234577899999988641.........."), SHAPE_WHOLE, false, false));
  // The same day of a wall facing south: not held.
  CHECK(isShape(shapeOfText("..............02467889999998875420.............."), SHAPE_WHOLE, true, true));

  // A day whose power follows the sun is never held, whatever the length of its sun: within one
  // level, at 3 tenths or more, the power stays above three fifths, and the course falls to half.
  // The sun's course as shapeOf() takes it (a parabola over the sun's time), and a sine.
  for (uint8_t n = WINDOW_MIN; n < SLOTS; ++n) {
    char parabola[SLOTS + 1];
    char sine[SLOTS + 1];
    uint32_t top = 0;
    for (uint8_t k = 0; k < n; ++k) {
      const uint32_t course = (2UL * k + 1UL) * (2UL * n - 2UL * k - 1UL);
      if (course > top) top = course;
    }
    for (uint8_t k = 0; k < n; ++k) {
      const uint32_t course = (2UL * k + 1UL) * (2UL * n - 2UL * k - 1UL);
      const uint32_t level = 10UL * course / top;
      parabola[k] = (char)('0' + (level > 9UL ? 9UL : level));
      const int s = (int)(10.0 * sin(3.14159265358979 * ((double)k + 0.5) / (double)n) /
                          sin(3.14159265358979 * ((double)(n / 2U) + 0.5) / (double)n));
      sine[k] = (char)('0' + (s > 9 ? 9 : s));
    }
    parabola[n] = '\0';
    sine[n] = '\0';
    const uint8_t first = (uint8_t)((SLOTS - n) / 2U);
    CHECK(isShape(shapeOfText(makeProfile(prof, '.', first, parabola)), SHAPE_WHOLE, true, true));
    CHECK(isShape(shapeOfText(makeProfile(prof, '.', first, sine)), SHAPE_WHOLE, true, true));
    // The same days with the battery full at the end of their best, the charger holding the power
    // at `hold` tenths of it until the sun gives less: the charger set the power on all of them.
    // At 3 tenths that is seen on every day, and at 4 and 5 on most: on some (the shortest sine day
    // at 4, days of either course at 5) the sun gives less than the hold before the course has
    // fallen to half, and the day reads as one on which the battery took all the panel gave. At 2,
    // 6 and 7 tenths it is seen on none: 2 is under PLATEAU_LEVEL, and at 6 and 7 the sun soon gives
    // less than the hold, before the course has fallen to two thirds of where the flat stretch
    // began. The gap that the header's top comment names ("What none of this sees"), pinned here.
    const char *const courses[2] = {parabola, sine};
    for (uint8_t c = 0; c < 2; ++c) {
      const bool ofSine = c == 1;
      uint8_t lastBest = 0;
      for (uint8_t k = 0; k < n; ++k) {
        if (courses[c][k] == '9') lastBest = k;
      }
      for (char hold = '2'; hold <= '7'; ++hold) {
        char levels[SLOTS + 1];
        memcpy(levels, courses[c], sizeof(levels));
        for (uint8_t k = (uint8_t)(lastBest + 1U); k < n; ++k) {
          if (levels[k] > hold) levels[k] = hold;
        }
        const DayShape shape = shapeOfText(makeProfile(prof, '.', first, levels));
        if (hold == '3' || (hold == '4' && !(ofSine && n == WINDOW_MIN)) || (hold == '5' && !ofSine && n >= 25)) {
          CHECK(!shape.working && !shape.allDay);
        } else if (hold != '5') {
          CHECK(shape.working);  // the gap, pinned
        }
      }
    }
  }
}

// Weak is not read from days on which a full battery set the power. A healthy panel of 70 W in a
// simulated winter, the site's use cut from 2 A to 0.2 A: a fortnight from ten days after it, fog
// days, on which the battery filled at about 10 W and the charger then held about half of that
// while the sun went down, and clear ones, on which it was full by mid-morning and gave 13 W at
// its best. Before, the fog days were days on which the battery took all the panel gave through
// the middle of the day, and once the hungry days of before the cut were no longer held, weak was
// said of the panel: 13.3 W at its best in 14 days, against its rated 70 W.
struct StripDay {
  const char *prof;
  uint16_t peakWTenths;
  uint16_t wattHours;
  uint16_t sunMin;
};
static const StripDay kFogAfterCut[14] = {
    {"..............012345788999999865551.............", 107, 71, 620},
    {"..............012346789999999866551.............", 103, 70, 620},
    {"..............012346789999999866552.............", 101, 69, 620},
    {"..............179987555544444444441.............", 133, 75, 626},
    {"..............012346789999987555551.............", 102, 66, 620},
    {"..............012346789999988655551.............", 102, 67, 620},
    {"..............012346789999998655551.............", 102, 68, 620},
    {"..............179987555544444444441.............", 129, 74, 626},
    {"..............012346789999987555551.............", 102, 66, 620},
    {"..............012346789999988655551.............", 102, 67, 620},
    {"..............012346789999998655551.............", 102, 68, 620},
    {"..............179987555544444444441.............", 129, 74, 626},
    {"..............012346789999987555551.............", 102, 66, 620},
    {"..............012346789999988655551.............", 102, 67, 620},
};

// A healthy panel of 70 W, a light load (0.1 A), 75 Ah, in a simulated winter: a hungry clear day,
// a week of clear days on which the battery was full at the best and the charger held the power,
// two weeks of heavy overcast whose hills the battery took, which read as a weak panel (the
// header's top comment), and then clear days with the battery full again. Its day `day`.
static const StripDay &overcastFortnightDay(int day) {
  static const StripDay kDays[3] = {
      {"..............013467896432111111110.............", 533, 195, 626},  // hungry
      {"..............299996555555555555552.............", 85, 52, 626},    // full
      {"..............012346789999987643210.............", 67, 39, 605},    // heavy overcast
  };
  return kDays[day == 0 ? 0 : (day < 8 || day >= 22) ? 1 : 2];
}

static void testWeakNotFromHeldDays() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  uint16_t changed = 0;
  for (int day = 0; day < 14; ++day) {
    const StripDay &d = kFogAfterCut[day];
    changed |= addProfileDay(panel, day, d.prof, d.peakWTenths, d.wattHours, 70, d.sunMin);
    // Neither kind of day is one on which the battery took all the panel gave.
    CHECK(!shapeOfText(d.prof, d.peakWTenths).working && !shapeOfText(d.prof, d.peakWTenths).allDay);
  }
  CHECK(changed == 0 && panel.verdicts == 0 && panel.owed == 0 && panel.status() == STATUS_OK);
  Reading r = readDays(panel.strip, 70);
  CHECK(r.profiledDays == 14 && r.bestWTenths == 133 && r.below && r.workDays == 0 && r.smallDays == 0 && !r.weak &&
        !r.small);

  // A weak panel's hungry days still say weak: a simulated panel that gives 24 W of its rated
  // 70 W, a load that its battery never fills for, and fog until noon and clear days in turn.
  // Weak from the third clear day, as before.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 6; ++day) {
    const bool fog = day % 2 == 0;
    const uint16_t changes =
        addProfileDay(panel, day,
                      fog ? "..............000001111111998754210............." :
                            "..............012456789999987654210.............",
                      fog ? 225 : 240, fog ? 69 : 148, 70, fog ? 614 : 624);
    CHECK(changes == (day == 5 ? CHANGE_WEAK_BEGAN : 0));
  }
  r = readDays(panel.strip, 70);
  CHECK(panel.verdicts == VERDICT_WEAK && r.workDays == 3 && r.weak);
  // ... and so do its days on which the power held near flat for a while, but not while the sun's
  // course fell by half: broken cloud (6 and 5 tenths while it fell to 65%), and patchy cloud in
  // summer (3 tenths while it fell to 69%).
  const StripDay kNearlyHeld[2] = {
      {"..............012356486948736565200.............", 112, 57, 620},
      {"...........00122235678789988643576333200........", 143, 102, 843},
  };
  for (const StripDay &d : kNearlyHeld) {
    memset(&panel, 0, sizeof(panel));
    for (int day = 0; day < 3; ++day) {
      CHECK(addProfileDay(panel, day, d.prof, d.peakWTenths, d.wattHours, 70, d.sunMin) ==
            (day == 2 ? CHANGE_WEAK_BEGAN : 0));
    }
  }

  // The float after the absorption: a healthy panel of 70 W with a light load (0.1 A) that is
  // never cut, 200 Ah, in a simulated winter. Clear days, on which the battery is full by
  // mid-morning, and thick fog until 13:00, in turn. On the fog days the battery filled at about
  // 6 W, the charger held that through its absorption of 180 minutes, and then its float until
  // dusk. Before, the fog days were days on which the battery took all the panel gave, and weak was
  // said from the sixth day on: 6.7 W at its best, against its rated 70 W.
  const StripDay kFogFloat[2] = {
      {"..............399999855555555555552.............", 67, 44, 626},
      {"..............012345678888999999663.............", 57, 40, 615},
  };
  memset(&panel, 0, sizeof(panel));
  changed = 0;
  for (int day = 0; day < 14; ++day) {
    const StripDay &d = kFogFloat[day % 2];
    changed |= addProfileDay(panel, day, d.prof, d.peakWTenths, d.wattHours, 70, d.sunMin);
    CHECK(!shapeOfText(d.prof, d.peakWTenths).working);
  }
  r = readDays(panel.strip, 70);
  CHECK(changed == 0 && panel.verdicts == 0 && r.profiledDays == 14 && r.bestWTenths == 67 && r.below &&
        r.workDays == 0 && !r.weak && !r.small);

  // A float that steps down a level right after the absorption and holds through the afternoon: a
  // healthy panel of 140 W at 24 V, 75 Ah and a light load (1.2 W), in a simulated winter, its
  // battery full all along. The fortnight before a false weak of the simulated seasons: before,
  // weak was said on its last day, 16.4 W at its best in 12 days, against its rated 140 W.
  const StripDay kFloatStepsDown[14] = {
      {"..............49999776666666666663..............", 153, 108, 603},
      {"..............39999877777666666663..............", 147, 106, 605},
      {"..............01245789999977654210..............", 139, 80, 595},
      {"..............01245789999977754210..............", 139, 81, 598},
      {"..............01245789999977754210..............", 139, 81, 600},
      {"................................................", 0, 0, 0},
      {"................................................", 0, 0, 0},
      {"..............01245789999988654210..............", 50, 29, 591},
      {".............001245688999998654210..............", 141, 83, 609},
      {".............0147999876666666666310.............", 164, 103, 619},
      {".............0588999777777777767730.............", 142, 105, 627},
      {".............0148999977766666666410.............", 146, 100, 625},
      {".............0258999977766666666410.............", 146, 100, 627},
      {".............0258999977766666666410.............", 145, 100, 629},
  };
  memset(&panel, 0, sizeof(panel));
  changed = 0;
  for (int day = 0; day < 14; ++day) {
    const StripDay &d = kFloatStepsDown[day];
    changed |= addProfileDay(panel, day, d.prof, d.peakWTenths, d.wattHours, 140, d.sunMin);
  }
  r = readDays(panel.strip, 140);
  CHECK(changed == 0 && panel.verdicts == 0 && r.profiledDays == 12 && r.bestWTenths == 164 && r.below &&
        r.workDays == 0 && !r.weak);

  // The cost (the header's top comment, "What none of this sees"): a weak panel whose battery
  // fills at its best shows its charger and not itself on those days, and nothing is said of it.
  // A simulated panel that gives 45% of its rated 70 W, a light load (0.1 A), 75 Ah, in summer,
  // with fog until 13:00 and clear days in turn: its battery fills at its best on both. Before the
  // days that the charger held were set aside, weak was said from the fifth day on.
  const StripDay kWeakButFull[4] = {
      {"............01123345566777999955555555540.......", 58, 44, 849},
      {"...........048999855444444444444444444430.......", 64, 48, 878},
      {"............01123455677888999955555556640.......", 50, 42, 849},
      {"...........048999855444444444444444444430.......", 63, 48, 878},
  };
  memset(&panel, 0, sizeof(panel));
  changed = 0;
  for (int day = 0; day < 14; ++day) {
    const StripDay &d = kWeakButFull[day < 2 ? day : 2 + day % 2];
    changed |= addProfileDay(panel, day, d.prof, d.peakWTenths, d.wattHours, 70, d.sunMin);
  }
  r = readDays(panel.strip, 70);
  CHECK(changed == 0 && panel.verdicts == 0 && r.profiledDays == 14 && r.bestWTenths == 64 && r.below &&
        r.workDays == 0 && !r.weak);

  // What it cannot see (the header's top comment, "What none of this sees"): the same fog with an
  // absorption that ends so late that its float fills one whole half hour only (in the simulation:
  // an absorption of 185 to 195 minutes that ends between 16:05 and 16:15, and a float of 13.4 or
  // 13.5 V). Such fog days still read as days on which the battery took all the panel gave, and
  // weak is said from the third of them on, the fifth day, as before.
  const StripDay kFogShortFloat[3] = {
      {"..............002345677888999999653.............", 60, 41, 615},
      {"..............399998865544444444442.............", 72, 46, 626},
      {"..............012345678888999999653.............", 59, 41, 615},
  };
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 14; ++day) {
    const StripDay &d = kFogShortFloat[day == 0 ? 0 : 2 - day % 2];
    CHECK(addProfileDay(panel, day, d.prof, d.peakWTenths, d.wattHours, 70, d.sunMin) ==
          (day == 4 ? CHANGE_WEAK_BEGAN : 0));
  }
  r = readDays(panel.strip, 70);
  CHECK(panel.verdicts == VERDICT_WEAK && r.bestWTenths == 72 && r.workDays == 7 && r.weak);

  // Nor a charger that holds under 3 tenths of the day's best once the battery is full, as with a
  // light load on days of thin fog. Such days still read as days on which the battery took all the
  // panel gave, and three of them under half the rated power say weak, as before.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) {
    CHECK(addProfileDay(panel, day, "..............012346789998652222221.............", 150, 70, 70, 620) ==
          (day == 2 ? CHANGE_WEAK_BEGAN : 0));
  }
  CHECK(panel.verdicts == VERDICT_WEAK);

  // What this leaves (the header's top comment, "What none of this sees"): once said, weak is held
  // while the best of the days read is under half the rated power, and where the battery is full by
  // the best of every bright day, that best is the full battery's. The overcast fortnight
  // (overcastFortnightDay()) says weak of a healthy panel on its last day, with its email, and the
  // 40 clear days after it, with the battery full again, hold it, though the panel gives 53.3 W.
  // Pinned. (Taking it back once no day read is a working day would end it on the 14th of them,
  // and a weak panel's just as well, below.)
  memset(&panel, 0, sizeof(panel));
  unsigned saidOnFull = 0;
  unsigned emails = 0;
  for (int day = 0; day < 62; ++day) {
    const StripDay &d = overcastFortnightDay(day);
    CHECK(addProfileDay(panel, day, d.prof, d.peakWTenths, d.wattHours, 70, d.sunMin) ==
          (day == 21 ? CHANGE_WEAK_BEGAN : 0));
    if (day >= 22 && panel.verdicts == VERDICT_WEAK) {
      ++saidOnFull;
    }
    if ((panel.owed & OWED_WEAK) != 0) {
      ++emails;
      panel.told(OWED_WEAK);
    }
  }
  CHECK(saidOnFull == 40 && emails == 1 && panel.verdicts == VERDICT_WEAK);
  // The same hold keeps a weak panel said where its battery is full every day. A simulated panel
  // that gives 45% of its rated 70 W, a light load (0.13 A), 75 Ah: hungry days, on which weak is
  // said, with its email; 40 clear days on which the battery was full at the best and the charger
  // held the power; then three hungry days again (shorter days, or a heavier load). Weak is held
  // throughout, with its one email.
  const StripDay kWeakThenFull[6] = {
      {"..............012456789999987654210.............", 268, 166, 624},
      {"..............012456789999987653210.............", 66, 40, 610},
      {"..............012456789999987654210.............", 268, 167, 623},
      {"..............012356789999987653210.............", 25, 15, 587},
      {"..............012356789998654222210.............", 300, 151, 622},
      {"..............048998855555444444430.............", 95, 56, 622},  // full
  };
  memset(&panel, 0, sizeof(panel));
  saidOnFull = 0;
  emails = 0;
  for (int day = 0; day < 48; ++day) {
    const StripDay &d = kWeakThenFull[day < 5 ? day : day < 45 ? 5 : 0];
    CHECK(addProfileDay(panel, day, d.prof, d.peakWTenths, d.wattHours, 70, d.sunMin) ==
          (day == 4 ? CHANGE_WEAK_BEGAN : 0));
    if (day >= 5 && day < 45 && panel.verdicts == VERDICT_WEAK) {
      ++saidOnFull;
    }
    if ((panel.owed & OWED_WEAK) != 0) {
      ++emails;
      panel.told(OWED_WEAK);
    }
  }
  CHECK(saidOnFull == 40 && emails == 1 && panel.verdicts == VERDICT_WEAK);
}

static void testPanelTooSmall() {
  // A panel that gives what its label says (55.5 W of 70 W), on a site where the battery takes
  // all of it from morning to evening: too small, from the fifth such day of a week on.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 4; ++day) {
    CHECK(addProfileDay(panel, day, kHillProfile, 555, 353, 70) == 0);
  }
  CHECK(readDays(panel.strip, 70).smallDays == 4 && readDays(panel.strip, 70).workDays == 4);
  CHECK(addProfileDay(panel, 4, kHillProfile, 555, 353, 70) == CHANGE_SMALL_BEGAN);
  CHECK(panel.verdicts == VERDICT_SMALL && panel.owed == OWED_SMALL && panel.status() == STATUS_SMALL);
  Reading r;
  CHECK(judge(panel.verdicts, panel.strip, 70, &r) == VERDICT_SMALL);
  CHECK(r.smallDays == 5 && r.cutDays == 0 && !r.below && r.small && !r.weak);
  CHECK(addProfileDay(panel, 5, kHillProfile, 555, 353, 70) == 0);
  CHECK(addProfileDay(panel, 6, kHillProfile, 555, 353, 70) == 0);
  // Of the last 7 days: the newest and the six before it.
  CHECK(readDays(panel.strip, 70).smallDays == 7);
  CHECK(addProfileDay(panel, 7, kHillProfile, 555, 353, 70) == 0);
  CHECK(readDays(panel.strip, 70).smallDays == 7 && readDays(panel.strip, 70).workDays == 8);
  panel.told(OWED_SMALL);
  // The battery fills again (the load is gone): it stays said while more than 2 of the last 7
  // days still show it.
  CHECK(addProfileDay(panel, 8, kTableProfile, 555, 353, 70) == 0);
  CHECK(addProfileDay(panel, 9, kTableProfile, 555, 353, 70) == 0);
  CHECK(readDays(panel.strip, 70).smallDays == 5);
  CHECK(addProfileDay(panel, 10, kTableProfile, 555, 353, 70) == 0);
  CHECK(readDays(panel.strip, 70).smallDays == 4 && !readDays(panel.strip, 70).small && panel.verdicts == VERDICT_SMALL);
  CHECK(addProfileDay(panel, 11, kTableProfile, 555, 353, 70) == 0);
  CHECK(readDays(panel.strip, 70).smallDays == 3 && panel.verdicts == VERDICT_SMALL);
  CHECK(addProfileDay(panel, 12, kTableProfile, 555, 353, 70) == CHANGE_SMALL_ENDED);
  CHECK(readDays(panel.strip, 70).smallDays == 2 && panel.verdicts == 0 && panel.status() == STATUS_OK);
  // Three or four such days do not begin it.
  memset(&panel, 0, sizeof(panel));
  const char *const kFourOfSeven[] = {kHillProfile,  kTableProfile, kHillProfile, kTableProfile,
                                      kHillProfile,  kTableProfile, kHillProfile};
  for (int day = 0; day < 7; ++day) {
    CHECK(addProfileDay(panel, day, kFourOfSeven[day], 555, 353, 70) == 0);
  }
  CHECK(readDays(panel.strip, 70).smallDays == 4 && panel.verdicts == 0);

  // Days that ended more than 6.5 days before the newest are not of the last week: five such
  // days with gaps of two days between them never come together.
  memset(&panel, 0, sizeof(panel));
  for (int i = 0; i < 7; ++i) {
    CHECK(addProfileDay(panel, 2 * i, kHillProfile, 555, 353, 70) == 0);
  }
  CHECK(readDays(panel.strip, 70).smallDays == 4 && readDays(panel.strip, 70).workDays == 7);
  // ... and to the second: a day that ended 156 hours before the newest counts, one a second older does not.
  for (uint32_t extra = 0; extra < 2; ++extra) {
    memset(&panel, 0, sizeof(panel));
    uint16_t changes = 0;
    DayMark old = profileDay(0, kHillProfile, 555, 353);
    old.end = dayEnd(6) + 12 * kHourSec - 156 * kHourSec - extra;
    CHECK(panel.addDay(old, 0, &changes, labelOnly(70)));
    for (int day = 3; day < 6; ++day) addProfileDay(panel, day, kHillProfile, 555, 353, 70);
    DayMark newest = profileDay(6, kHillProfile, 555, 353);
    newest.end = dayEnd(6) + 12 * kHourSec;
    CHECK(panel.addDay(newest, 0, &changes, labelOnly(70)));
    CHECK(readDays(panel.strip, 70).smallDays == (extra == 0 ? 5 : 4));
    CHECK(changes == (extra == 0 ? CHANGE_SMALL_BEGAN : 0));
  }

  // A panel under half its label is never too small, whatever the battery takes: it is weak.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 7; ++day) addProfileDay(panel, day, kHillProfile, 349, 250, 70);
  CHECK(panel.verdicts == VERDICT_WEAK && readDays(panel.strip, 70).smallDays == 7 && !readDays(panel.strip, 70).small);
  // At half the label it is too small and not weak.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 7; ++day) addProfileDay(panel, day, kHillProfile, 350, 250, 70);
  CHECK(panel.verdicts == VERDICT_SMALL);
  // When a better day shows that the panel is not weak after all (WEAK_END_PERCENT of the rated
  // power), weak ends and too small begins.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 6; ++day) addProfileDay(panel, day, kHillProfile, 349, 250, 70);
  CHECK(panel.verdicts == VERDICT_WEAK);
  CHECK(addProfileDay(panel, 6, kHillProfile, 385, 250, 70) == (CHANGE_WEAK_ENDED | CHANGE_SMALL_BEGAN));
  CHECK(panel.verdicts == VERDICT_SMALL && panel.owed == OWED_SMALL);
  // Without a label nothing is too small, and with the label taken out it ends.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 7; ++day) CHECK(addProfileDay(panel, day, kHillProfile, 555, 353, 0) == 0);
  CHECK(panel.verdicts == 0 && readDays(panel.strip, 0).smallDays == 7);
  CHECK(addProfileDay(panel, 7, kHillProfile, 555, 353, 70) == CHANGE_SMALL_BEGAN);
  CHECK(addProfileDay(panel, 8, kHillProfile, 555, 353, 0) == CHANGE_SMALL_ENDED);

  // A hill that ends early (the battery filled in the afternoon) is a working day and not a small one.
  memset(&panel, 0, sizeof(panel));
  char early[SLOTS + 1];
  makeProfile(early, '.', 20, "157997777531");
  for (int day = 0; day < 7; ++day) CHECK(addProfileDay(panel, day, early, 555, 353, 70) == 0);
  CHECK(readDays(panel.strip, 70).workDays == 7 && readDays(panel.strip, 70).smallDays == 0);
  // Days without their start (no readings when the sun came up: the client had no power then, or
  // could not read the charger) count when they worked through the middle of the day, and are told
  // apart.
  memset(&panel, 0, sizeof(panel));
  char cut[SLOTS + 1];
  makeProfile(cut, '-', 20, "5678999876543210");
  for (int day = 0; day < 4; ++day) CHECK(addProfileDay(panel, day, cut, 555, 200, 70) == 0);
  CHECK(addProfileDay(panel, 4, kHillProfile, 555, 353, 70) == CHANGE_SMALL_BEGAN);
  CHECK(readDays(panel.strip, 70).smallDays == 5 && readDays(panel.strip, 70).cutDays == 4);
}

static void testShade() {
  // A dip from 11:00 to 12:00 UTC, on every clear day: shade from the fourth such day on.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) {
    CHECK(addProfileDay(panel, day, kNotchProfile, 555, 300, 0) == 0);
  }
  CHECK(shadeSlots(panel.strip, 3) == 0xC00000ULL && shadeSlots(panel.strip, 4) == 0);
  CHECK(addProfileDay(panel, 3, kNotchProfile, 555, 300, 0) == CHANGE_SHADE_BEGAN);
  CHECK(panel.verdicts == VERDICT_SHADE && panel.owed == OWED_SHADE && panel.status() == STATUS_SHADE);
  CHECK(shadeSlots(panel.strip, WITNESS_DAYS) == 0xC00000ULL && shadeSlotsToTell(panel.strip) == 0xC00000ULL);
  CHECK(panel.shadeKept() == 0xC00000ULL && panel.shadeShoulders[0] == 305);  // 30.5 W, from 10:30 to 11:00
  panel.told(OWED_SHADE);
  // Overcast days after it neither show the dip nor fill it: the four clear days stay the witnesses.
  for (int day = 4; day < 14; ++day) {
    CHECK(addProfileDay(panel, day, kHillProfile, 100, 60, 0) == 0);
  }
  CHECK(shadeSlots(panel.strip, WITNESS_DAYS) == 0xC00000ULL);
  // As they leave the 14 days it stays said down to two of them, and is told from those.
  CHECK(addProfileDay(panel, 14, kHillProfile, 100, 60, 0) == 0);
  CHECK(shadeSlots(panel.strip, WITNESS_DAYS) == 0 && shadeSlots(panel.strip, 3) == 0xC00000ULL);
  CHECK(shadeSlotsToTell(panel.strip) == 0xC00000ULL && panel.verdicts == VERDICT_SHADE);
  CHECK(addProfileDay(panel, 15, kHillProfile, 100, 60, 0) == 0);
  CHECK(shadeSlots(panel.strip, SHADE_END_DAYS, NOTCH_HOLD_PERCENT) == 0xC00000ULL && shadeSlots(panel.strip, 3) == 0);
  // With one left, and then none, the overcast days still could not show the dip: the half hours
  // that last bore it out hold it, and are the ones told.
  CHECK(addProfileDay(panel, 16, kHillProfile, 100, 60, 0) == 0);
  CHECK(addProfileDay(panel, 17, kHillProfile, 100, 60, 0) == 0);
  CHECK(shadeSlots(panel.strip, 1) == 0 && shadeSlotsToTell(panel.strip) == 0);
  CHECK(panel.verdicts == VERDICT_SHADE && panel.status() == STATUS_SHADE && panel.owed == 0);
  CHECK(panel.shadeKept() == 0xC00000ULL && panel.shadeShoulders[0] == 305 && shadeSlotsToTell(panel) == 0xC00000ULL);
  char text[ATTENTION_TEXT_MAX];
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks shaded from 11:00 to 12:00 (UTC)");
  // Through the server's file and back (a restart) the hold is the same, ...
  char line[CLIENT_LINE_MAX + 1];
  CHECK(writeClientLine("dev:860000000000001", panel, line, sizeof(line)) > 0);
  char uid[CLIENT_ID_MAX + 1];
  ClientPanel read;
  memset(&read, 0x77, sizeof(read));
  CHECK(readClientLine(line, uid, sizeof(uid), &read) && samePanel(read, panel));
  panel = read;
  // ... however many such days come.
  for (int day = 18; day < 40; ++day) {
    CHECK(addProfileDay(panel, day, kHillProfile, 100, 60, 0) == 0);
  }
  CHECK(panel.verdicts == VERDICT_SHADE && panel.shadeKept() == 0xC00000ULL);
  // When the clear days come back with the dip, it is not said again: no second email.
  for (int day = 40; day < 44; ++day) {
    CHECK(addProfileDay(panel, day, kNotchProfile, 555, 300, 0) == 0);
  }
  CHECK(panel.verdicts == VERDICT_SHADE && panel.owed == 0 && shadeSlotsToTell(panel.strip) == 0xC00000ULL);
  // A clear working day without the dip ends it at once: whatever stood there is gone.
  CHECK(addProfileDay(panel, 44, kHillProfile, 555, 353, 0) == CHANGE_SHADE_ENDED);
  CHECK(panel.verdicts == 0 && panel.status() == STATUS_OK && panel.owed == 0);
  CHECK(panel.shadeKept() == 0 && panel.shadeShoulders[0] == 0);
  // Two or three witnesses, once that day has left the 14, do not begin it again.
  for (int day = 45; day < 58; ++day) {
    CHECK(addProfileDay(panel, day, kHillProfile, 100, 60, 0) == 0);
  }
  CHECK(addProfileDay(panel, 58, kNotchProfile, 555, 300, 0) == 0);
  CHECK(addProfileDay(panel, 59, kNotchProfile, 555, 300, 0) == 0);
  CHECK(addProfileDay(panel, 60, kNotchProfile, 555, 300, 0) == 0);
  CHECK(shadeSlots(panel.strip, 3) == 0xC00000ULL && panel.verdicts == 0);

  // One clear day without the dip fills it: whatever stood there is gone, and it ends at once.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 6; ++day) addProfileDay(panel, day, kNotchProfile, 555, 300, 0);
  CHECK(panel.verdicts == VERDICT_SHADE && panel.owed == OWED_SHADE);
  CHECK(addProfileDay(panel, 6, kHillProfile, 555, 353, 0) == CHANGE_SHADE_ENDED);
  CHECK(panel.owed == 0 && shadeSlots(panel.strip, 1) == 0);

  // A day with the same dip read shallower, its best held down by the battery to 46.1 W (the
  // envelope there is 52.9% of its shoulder), does not take shade back while its witnesses stand,
  // and they are still the half hours told: the envelope may be up to NOTCH_HOLD_PERCENT of its
  // shoulder while shade is said. Nor is the same shade said a second time when that day leaves.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 4; ++day) addProfileDay(panel, day, kNotchProfile, 555, 300, 0);
  CHECK(panel.verdicts == VERDICT_SHADE && panel.owed == OWED_SHADE);
  panel.told(OWED_SHADE);
  CHECK(addProfileDay(panel, 4, kShallowNotch, 461, 264, 0) == 0);
  CHECK(panel.verdicts == VERDICT_SHADE && shadeSlots(panel.strip, WITNESS_DAYS) == 0);
  CHECK(shadeSlotsToTell(panel.strip) == 0xC00000ULL);
  for (int day = 5; day < 19; ++day) {
    CHECK(addProfileDay(panel, day, kNotchProfile, 555, 300, 0) == 0);
    CHECK(shadeSlotsToTell(panel.strip) == 0xC00000ULL);
  }
  CHECK(panel.verdicts == VERDICT_SHADE && panel.owed == 0);
  // The same once the day that set the shoulder leaves the 14: the envelope's dip, which a day
  // with a shallower one set, is then 63.6% of the shoulder that is left.
  memset(&panel, 0, sizeof(panel));
  CHECK(addProfileDay(panel, 0, kNotchProfile, 555, 300, 0) == 0);
  CHECK(addProfileDay(panel, 1, kNotchProfile, 400, 216, 0) == 0);
  CHECK(addProfileDay(panel, 2, kNotchProfile, 400, 216, 0) == 0);
  CHECK(addProfileDay(panel, 3, kNotchProfile, 400, 216, 0) == CHANGE_SHADE_BEGAN);
  panel.told(OWED_SHADE);
  CHECK(addProfileDay(panel, 4, kShallowerNotch, 400, 230, 0) == 0);
  for (int day = 5; day < 22; ++day) {
    CHECK(addProfileDay(panel, day, kNotchProfile, 400, 216, 0) == 0);
    CHECK(panel.verdicts == VERDICT_SHADE && shadeSlotsToTell(panel.strip) == 0xC00000ULL);
    CHECK((shadeSlots(panel.strip, WITNESS_DAYS) == 0) == (day >= 14 && day < 18));
  }
  CHECK(panel.owed == 0);
  // A day of thin haze without the dip, at a little over half the clear days' power, gives the
  // half hours lit. With the clear days' witnesses in the 14 it does not take shade back: the
  // envelope is 63.9% of its shoulder from 11:00, and 73.7% from 11:30, which is told no more.
  // The half hours kept are still the clear days' (no dip of half or less is left). Nor would
  // this day end the hold that they keep: it gave them under three quarters of the shoulder kept.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 4; ++day) addProfileDay(panel, day, kNotchProfile, 555, 300, 0);
  CHECK(addProfileDay(panel, 4, kHillProfile, 300, 190, 0) == 0);
  CHECK(panel.verdicts == VERDICT_SHADE && shadeSlotsToTell(panel.strip) == 0x400000ULL);
  CHECK(shadeSlotsToKeep(panel.strip) == 0 && panel.shadeKept() == 0xC00000ULL && panel.shadeShoulders[0] == 305);
  CHECK(shadeSlotsLit(panel.strip, panel.shadeKept(), panel.shadeShoulders[0]) == 0);

  // It needs no label, and goes with either of the other two.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) addProfileDay(panel, day, kNotchProfile, 555, 300, 70);
  CHECK(addProfileDay(panel, 3, kNotchProfile, 555, 300, 70) == CHANGE_SHADE_BEGAN);
  CHECK(addProfileDay(panel, 4, kNotchProfile, 555, 300, 70) == CHANGE_SMALL_BEGAN);
  CHECK(panel.verdicts == (VERDICT_SMALL | VERDICT_SHADE) && panel.status() == STATUS_SMALL);
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 2; ++day) addProfileDay(panel, day, kNotchProfile, 181, 100, 70);
  CHECK(addProfileDay(panel, 2, kNotchProfile, 181, 100, 70) == CHANGE_WEAK_BEGAN);
  CHECK(addProfileDay(panel, 3, kNotchProfile, 181, 100, 70) == CHANGE_SHADE_BEGAN);
  CHECK(panel.verdicts == (VERDICT_WEAK | VERDICT_SHADE) && panel.status() == STATUS_WEAK);
  CHECK(panel.owed == (OWED_WEAK | OWED_SHADE));
  panel.told(OWED_WEAK);
  CHECK(panel.owed == OWED_SHADE);
}

// A strip of `count` days with the same profile and best half hour.
static Strip stripOf(const char *prof, uint8_t count, uint16_t peakWTenths = 555) {
  Strip strip{};
  for (uint8_t i = 0; i < count; ++i) {
    CHECK(strip.add(profileDay(i, prof, peakWTenths, 300)));
  }
  return strip;
}

static void testShadeSlots() {
  char prof[SLOTS + 1];
  Strip none{};
  CHECK(shadeSlots(none, 1) == 0 && shadeSlots(none, 0) == 0);
  // Days without a profile, or with one that has no best half hour, are not looked at.
  Strip plain{};
  for (int day = 0; day < 5; ++day) plain.add(markOf(dayEnd(day), 1440, 600));
  CHECK(shadeSlots(plain, 1) == 0);
  CHECK(shadeSlots(stripOf(kNotchProfile, 5, 0), 1) == 0);
  // A hill has none.
  CHECK(shadeSlots(stripOf(kHillProfile, 14), 1) == 0);
  CHECK(shadeSlots(stripOf(kTableProfile, 14), 1) == 0);

  // A notch: at most half of the lower shoulder. Next to a shoulder of 5 tenths (11 twentieths of
  // the best) 2 tenths (5) is one and 3 tenths (7) is not.
  CHECK(shadeSlots(stripOf(makeProfile(prof, '.', 16, "0123452789876543210"), 4), 4) == 1ULL << 22);
  CHECK(shadeSlots(stripOf(makeProfile(prof, '.', 16, "0123453789876543210"), 4), 4) == 0);
  // The lower shoulder counts: after the peak, a dip to 2 tenths between 9 and 5 tenths is one,
  // and between 9 and 4 tenths (9 twentieths) it is not.
  CHECK(shadeSlots(stripOf(makeProfile(prof, '.', 16, "0123456789825432100"), 4), 4) == 1ULL << 27);
  CHECK(shadeSlots(stripOf(makeProfile(prof, '.', 16, "0123456789824321000"), 4), 4) == 0);
  // The shoulders are the highest before and after, not the neighbours: a wide dip is one all along.
  CHECK(shadeSlots(stripOf(makeProfile(prof, '.', 16, "0123456711119876543"), 4), 4) == 0xFULL << 24);
  // No sun at all at that time is shade as well.
  CHECK(shadeSlots(stripOf(makeProfile(prof, '.', 16, "01234567..987654321"), 4), 4) == 0x3ULL << 24);
  // The lower shoulder has to be 30% of the best that any half hour gave: a dip at dawn or dusk
  // is none. Here the left shoulder is 2 tenths (5 of 19), and with 3 tenths (7 of 19) it is one.
  CHECK(shadeSlots(stripOf(makeProfile(prof, '.', 16, "0120456789876543210"), 4), 4) == 0);
  CHECK(shadeSlots(stripOf(makeProfile(prof, '.', 16, "0130456789876543210"), 4), 4) == 1ULL << 19);
  // The first and the last half hour of the sun's time are never shade.
  CHECK(shadeSlots(stripOf(makeProfile(prof, '.', 16, "0999999999999999990"), 4), 4) == 0);

  // Over midnight UTC the half hours are the same ones of the day.
  CHECK(shadeSlots(stripOf(makeProfile(prof, '.', 40, "0123452289876543210"), 4), 4) == ((1ULL << 46) | (1ULL << 47)));
  CHECK(shadeSlots(stripOf(makeProfile(prof, '.', 41, "0123452289876543210"), 4), 4) == ((1ULL << 47) | (1ULL << 0)));
  CHECK(shadeSlots(stripOf(makeProfile(prof, '.', 42, "0123452289876543210"), 4), 4) == 0x3ULL);

  // As many days as asked for have to show it themselves.
  for (uint8_t days = 1; days <= 5; ++days) {
    const Strip strip = stripOf(kNotchProfile, days);
    for (uint8_t minDays = 1; minDays <= 6; ++minDays) {
      CHECK((shadeSlots(strip, minDays) != 0) == (minDays <= days));
    }
  }
  // A witness has shoulders of its own that are half of the best days': a dim day with the same
  // dip is none at 36% and is one at 54%.
  Strip dim = stripOf(kNotchProfile, 3);
  dim.add(profileDay(3, kNotchProfile, 200, 100));
  CHECK(shadeSlots(dim, 4) == 0 && shadeSlots(dim, 3) == 0xC00000ULL);
  Strip bright = stripOf(kNotchProfile, 3);
  bright.add(profileDay(3, kNotchProfile, 300, 150));
  CHECK(shadeSlots(bright, 4) == 0xC00000ULL);
  // A day that does not know that half hour is none, and neither is one whose dip is not there.
  Strip unknown = stripOf(kNotchProfile, 3);
  unknown.add(profileDay(3, "................012345--89876543210.............", 555, 300));
  CHECK(shadeSlots(unknown, 4) == 0 && shadeSlots(unknown, 3) == 0xC00000ULL);
  // A day that was bright in one of the two half hours: that one is no shade any more, whatever
  // the other days show, and the other half hour has its four days.
  Strip half = stripOf(kNotchProfile, 3);
  half.add(profileDay(3, "................0123452789876543210.............", 555, 300));
  CHECK(shadeSlots(half, 4) == 1ULL << 22 && shadeSlots(half, 1) == 1ULL << 22);
  // ... and one that had no sun at all in it: shade there too.
  Strip dark = stripOf(kNotchProfile, 3);
  dark.add(profileDay(3, "................0123452.89876543210.............", 555, 300));
  CHECK(shadeSlots(dark, 4) == 0xC00000ULL);

  // Cloud comes at another time each day: every day has a dip, and no half hour is low on all.
  Strip cloud{};
  for (uint8_t day = 0; day < 8; ++day) {
    makeProfile(prof, '.', 16, "0123456789876543210");
    prof[20 + day] = '1';
    prof[21 + day] = '1';
    cloud.add(profileDay(day, prof, 555, 300));
  }
  CHECK(shadeSlots(cloud, 1) == 0);
  // ... but the same two half hours on four of the eight days are not shade either, because the
  // other four days were bright then.
  Strip mixed{};
  for (uint8_t day = 0; day < 8; ++day) {
    mixed.add(profileDay(day, day % 2 == 0 ? kNotchProfile : kHillProfile, 555, 300));
  }
  CHECK(shadeSlots(mixed, 1) == 0);
}

static void testLateDaysAndVerdicts() {
  // What the profiles say is read again for every day that is taken, also one that arrives late:
  // the third working day here is the one of the middle.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  CHECK(addProfileDay(panel, 0, kHillProfile, 181, 111, 70) == 0);
  CHECK(addProfileDay(panel, 2, kHillProfile, 181, 111, 70) == 0);
  CHECK(addProfileDay(panel, 1, kHillProfile, 181, 111, 70) == CHANGE_WEAK_BEGAN);
  CHECK(panel.verdicts == VERDICT_WEAK && panel.owed == OWED_WEAK && panel.strip.size() == 3);
  CHECK(panel.saidAt == dayEnd(2));  // what the client said of its alarm is the newest day's still
  // A late day can take it back as well: a day on which the panel gave half its label, which
  // arrives after the day that followed it.
  CHECK(addProfileDay(panel, 3, kHillProfile, 181, 111, 70) == 0);
  CHECK(addProfileDay(panel, 5, kHillProfile, 181, 111, 70) == 0);
  uint16_t changes = 0xFFFF;
  CHECK(panel.addDay(profileDay(4, kHillProfile, 400, 250), 0, &changes, labelOnly(70)));
  CHECK(changes == CHANGE_WEAK_ENDED && panel.verdicts == 0 && panel.owed == 0);
  // A late day is looked at for the dropping out as a new one is: with it held, 2 of the last 3
  // days are short, and it begins. The first rated power it brings marks the days held up to the
  // newest as days that begin no weak.
  ClientPanel drop;
  memset(&drop, 0, sizeof(drop));
  for (int day = 0; day < 7; ++day) addProfileDay(drop, day, kHillProfile, 181, 111, 0, 829);
  CHECK(addProfileDay(drop, 9, kHillProfile, 181, 111, 0, 266) == 0);
  CHECK(addProfileDay(drop, 8, kHillProfile, 181, 111, 70, 266) == CHANGE_DROP_BEGAN);
  CHECK(drop.usualSunMin == 829 && drop.owed == OWED_DROP && drop.labelW == 70 && drop.raisedAt == dayEnd(9));

  // A day older than all 14 held is not taken, and changes nothing: not the label either.
  ClientPanel full;
  memset(&full, 0, sizeof(full));
  for (int day = 1; day <= 14; ++day) addProfileDay(full, day, kHillProfile, 181, 111, 70);
  CHECK(full.verdicts == VERDICT_WEAK);
  const ClientPanel before = full;
  changes = 0xFFFF;
  CHECK(!full.addDay(profileDay(0, kHillProfile, 800, 500), 0, &changes, labelOnly(30)));
  CHECK(changes == 0 && samePanel(full, before));
  // The newest day again, with the label corrected in between: read again, against the new label.
  changes = 0xFFFF;
  CHECK(full.addDay(profileDay(14, kHillProfile, 181, 111), 0, &changes, labelOnly(30)));
  CHECK(changes == (CHANGE_WEAK_ENDED | CHANGE_SMALL_BEGAN) && full.labelW == 30 && full.strip.size() == 14);

  // A day can begin the dropping out and a verdict at once.
  ClientPanel both;
  memset(&both, 0, sizeof(both));
  for (int day = 0; day < 5; ++day) addProfileDay(both, day, kHillProfile, 100, 60, 0, 829);
  addProfileDay(both, 5, kNotchProfile, 555, 300, 0, 829);
  addProfileDay(both, 6, kNotchProfile, 555, 300, 0, 829);
  CHECK(addProfileDay(both, 7, kNotchProfile, 555, 300, 0, 266) == 0);
  CHECK(addProfileDay(both, 8, kNotchProfile, 555, 300, 0, 266) == (CHANGE_DROP_BEGAN | CHANGE_SHADE_BEGAN));
  CHECK(both.owed == (OWED_DROP | OWED_SHADE) && both.status() == STATUS_DROPPING);
  both.told(OWED_DROP);
  CHECK(both.owed == OWED_SHADE);
  both.told(OWED_ALL);
  CHECK(both.owed == 0 && both.verdicts == VERDICT_SHADE && both.usualSunMin == 829);
}

// The label's power from the settings, as the server's page writes them and as a person may
// have written them by hand.
static uint16_t labelOf(const char *settings) {
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, settings);
  CHECK(err == DeserializationError::Ok);
  return labelWatts(doc["solarPanel"]);
}

#define CHECK_LABEL(settings, want)                                                             \
  do {                                                                                          \
    const unsigned got_ = labelOf(settings);                                                    \
    ++gChecks;                                                                                  \
    if (got_ != (unsigned)(want)) {                                                             \
      ++gFailures;                                                                              \
      printf("FAIL %s:%d: label %u W, want %u W\n", __FILE__, __LINE__, got_, (unsigned)(want)); \
    }                                                                                           \
  } while (0)

static void testLabelWatts() {
  // As the page writes it: every figure of the label, and how many panels.
  CHECK_LABEL("{\"site\":\"A\",\"solarPanel\":{\"model\":\"KC70\",\"watts\":70,\"vmp\":16.9,\"imp\":4.14,"
              "\"voc\":21.5,\"isc\":4.35,\"count\":1}}",
              70);
  CHECK_LABEL("{\"solarPanel\":{\"watts\":70,\"count\":2}}", 140);
  CHECK_LABEL("{\"solarPanel\":{\"watts\":70.4,\"count\":3}}", 211);    // 211.2
  CHECK_LABEL("{\"solarPanel\":{\"watts\":70.5}}", 71);                 // rounded, one panel
  CHECK_LABEL("{\"solarPanel\":{\"watts\":0.6}}", 1);
  CHECK_LABEL("{\"solarPanel\":{\"watts\":200,\"count\":100}}", 20000);  // WATTS_MAX, and PANELS_MAX
  // No label: no "solarPanel", none in it, or no power in it.
  CHECK_LABEL("{\"site\":\"A\"}", 0);
  CHECK_LABEL("{\"solarPanel\":null}", 0);
  CHECK_LABEL("{\"solarPanel\":{}}", 0);
  CHECK_LABEL("{\"solarPanel\":{\"model\":\"KC70\",\"vmp\":16.9,\"count\":1}}", 0);
  CHECK_LABEL("{\"solarPanel\":70}", 0);
  // Figures that are no label to judge against.
  CHECK_LABEL("{\"solarPanel\":{\"watts\":0}}", 0);
  CHECK_LABEL("{\"solarPanel\":{\"watts\":0.4}}", 0);       // under half a watt
  CHECK_LABEL("{\"solarPanel\":{\"watts\":-70}}", 0);
  CHECK_LABEL("{\"solarPanel\":{\"watts\":\"70\"}}", 0);    // text, not a number
  CHECK_LABEL("{\"solarPanel\":{\"watts\":true}}", 0);
  CHECK_LABEL("{\"solarPanel\":{\"watts\":70,\"count\":0}}", 0);
  CHECK_LABEL("{\"solarPanel\":{\"watts\":70,\"count\":101}}", 0);
  CHECK_LABEL("{\"solarPanel\":{\"watts\":70,\"count\":-1}}", 0);
  CHECK_LABEL("{\"solarPanel\":{\"watts\":70,\"count\":256}}", 0);  // not taken as 0 or 1 either
  CHECK_LABEL("{\"solarPanel\":{\"watts\":70,\"count\":1.5}}", 0);
  CHECK_LABEL("{\"solarPanel\":{\"watts\":70,\"count\":\"2\"}}", 0);
  CHECK_LABEL("{\"solarPanel\":{\"watts\":70,\"count\":null}}", 70);  // as if not given
  CHECK_LABEL("{\"solarPanel\":{\"watts\":200.1,\"count\":100}}", 0);  // over WATTS_MAX
  CHECK_LABEL("{\"solarPanel\":{\"watts\":20000.5}}", 0);
  CHECK_LABEL("{\"solarPanel\":{\"watts\":1e300}}", 0);
  // The total is the page's (batterySizingText()): each panel's power to the nearest tenth of a
  // watt, as the page saves it and shows a figure written by hand, times the count, in whole
  // tenths, rounded half up to watts. Halves of a watt in all go up, whatever float the parser
  // made of the figure: ArduinoJson reads "16.3" as 163 times 0.1f, which is 16.3000011, and a
  // product of floats would carry its error across the half.
  CHECK_LABEL("{\"solarPanel\":{\"watts\":4.1,\"count\":15}}", 62);    // 61.5
  CHECK_LABEL("{\"solarPanel\":{\"watts\":16.3,\"count\":15}}", 245);  // 244.5
  CHECK_LABEL("{\"solarPanel\":{\"watts\":16.299999999999997,\"count\":15}}", 245);  // held as a double
  CHECK_LABEL("{\"solarPanel\":{\"watts\":200.01,\"count\":100}}", 20000);  // 200.0 a panel, as the page shows it
  CHECK_LABEL("{\"solarPanel\":{\"watts\":20000.04}}", 20000);
  CHECK_LABEL("{\"solarPanel\":{\"watts\":20000.06}}", 0);              // 20000.1: over WATTS_MAX
  CHECK_LABEL("{\"solarPanel\":{\"watts\":0.04,\"count\":100}}", 0);   // 0.0 a panel: the page refuses it
  CHECK_LABEL("{\"solarPanel\":{\"watts\":0.1,\"count\":5}}", 1);      // 0.5 W in all
  CHECK_LABEL("{\"solarPanel\":{\"watts\":0.1,\"count\":4}}", 0);      // 0.4 W in all
  // More digits than a float holds: read as a double, 16.3 a panel as the page shows it (a float
  // would make it 16.35, and 16.4).
  CHECK_LABEL("{\"solarPanel\":{\"watts\":16.349999999,\"count\":10}}", 163);
  // Over WATTS_MAX, and not 5 W from tenths past 2^32 (4294967346) that wrap.
  CHECK_LABEL("{\"solarPanel\":{\"watts\":429496734.6}}", 0);
  // Read with a filter, as the server reads it out of the client's whole settings.
  JsonDocument filter;
  filter["solarPanel"]["watts"] = true;
  filter["solarPanel"]["count"] = true;
  JsonDocument doc;
  CHECK(deserializeJson(doc, "{\"site\":\"A\",\"sensors\":[{\"t\":1}],\"solarPanel\":{\"model\":\"KC70\",\"watts\":70,"
                             "\"count\":2}}",
                        DeserializationOption::Filter(filter)) == DeserializationError::Ok);
  CHECK(labelWatts(doc["solarPanel"]) == 140);
  CHECK(doc["site"].isNull() && doc["solarPanel"]["model"].isNull());
  // A label that a document holds as a double, or as a float, comes to the same.
  JsonDocument held;
  held["solarPanel"]["watts"] = 16.3;
  held["solarPanel"]["count"] = 15;
  CHECK(labelWatts(held["solarPanel"]) == 245);
  held["solarPanel"]["watts"] = 16.3f;
  CHECK(labelWatts(held["solarPanel"]) == 245);
  held["solarPanel"]["watts"] = 4.1;
  CHECK(labelWatts(held["solarPanel"]) == 62);
}

// labelWatts() against the page's sum (batterySizingText(): Math.floor((Math.round(watts*10)*count+5)/10))
// over the limits of the page's save (collectSolarPanel()): each rated power in tenths of a watt, k
// from 1, and each count c from 1 to PANELS_MAX, with k*c tenths at most WATTS_MAX, 1,037,431 of
// them. The page saves all but the 8 under half a watt in all, which are no label to either (0 W).
// Each as the page writes it (JSON.stringify() of k/10: "16.3", "70") and read as the server reads
// it, and as a document that holds k/10 as a double. Just over WATTS_MAX, for each count, is no
// label.
static void testLabelWattsAsThePageSumsThem() {
  const uint32_t most = (uint32_t)WATTS_MAX * 10UL;
  unsigned long labels = 0, wrongText = 0, wrongDouble = 0, wrongOver = 0;
  JsonDocument doc;
  JsonDocument held;
  char text[64];
  for (uint32_t count = 1; count <= PANELS_MAX; ++count) {
    held["count"] = count;
    for (uint32_t k = 1; k * count <= most + count; ++k) {
      const bool over = k * count > most;
      const unsigned want = over ? 0U : (unsigned)((k * count + 5UL) / 10UL);
      if (k % 10U == 0U) {
        snprintf(text, sizeof(text), "{\"watts\":%lu,\"count\":%lu}", (unsigned long)(k / 10U), (unsigned long)count);
      } else {
        snprintf(text, sizeof(text), "{\"watts\":%lu.%lu,\"count\":%lu}", (unsigned long)(k / 10U),
                 (unsigned long)(k % 10U), (unsigned long)count);
      }
      if (deserializeJson(doc, text) != DeserializationError::Ok) {
        ++wrongText;
        continue;
      }
      held["watts"] = (double)k / 10.0;
      const unsigned fromText = labelWatts(doc.as<JsonVariantConst>());
      const unsigned fromDouble = labelWatts(held.as<JsonVariantConst>());
      if (over) {
        wrongOver += (fromText != 0U || fromDouble != 0U) ? 1UL : 0UL;
      } else {
        ++labels;
        wrongText += fromText != want ? 1UL : 0UL;
        wrongDouble += fromDouble != want ? 1UL : 0UL;
      }
      if ((fromText != want || fromDouble != want) && wrongText + wrongDouble + wrongOver <= 5) {
        printf("  %s: %u W as text, %u W as a double, want %u W\n", text, fromText, fromDouble, want);
      }
    }
  }
  CHECK(labels == 1037431UL);
  CHECK(wrongText == 0);
  CHECK(wrongDouble == 0);
  CHECK(wrongOver == 0);
}

static void testStatusOrder() {
  // The one that needs a look first: no sun, a day without sun, dropping out, then weak, too
  // small, shade.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  panel.verdicts = VERDICT_SHADE;
  CHECK(panel.status() == STATUS_NONE);  // no day yet
  panel.strip.add(markOf(dayEnd(0), 1440, 600));
  CHECK(panel.status() == STATUS_SHADE);
  panel.verdicts = VERDICT_SMALL | VERDICT_SHADE;
  CHECK(panel.status() == STATUS_SMALL);
  panel.verdicts = VERDICT_WEAK | VERDICT_SHADE;
  CHECK(panel.status() == STATUS_WEAK);
  panel.verdicts = VERDICT_ALL;
  CHECK(panel.status() == STATUS_WEAK);
  panel.usualSunMin = 829;
  CHECK(panel.status() == STATUS_DROPPING);
  panel.strip.add(markOf(dayEnd(1), 1440, 3));
  CHECK(panel.status() == STATUS_DARK_DAY);
  panel.darkHours = 27;
  CHECK(panel.status() == STATUS_NO_SUN);
  CHECK_TEXT(statusName(STATUS_WEAK), "weak");
  CHECK_TEXT(statusName(STATUS_SMALL), "small");
  CHECK_TEXT(statusName(STATUS_SHADE), "shade");
  CHECK_TEXT(statusName(STATUS_OK), "ok");
  CHECK_TEXT(statusName((Status)11), "none");
}

// ---------------------------------------------------------------------------------------------
// The server: the words for what the profiles say
// ---------------------------------------------------------------------------------------------

// `count` half hours from `first` on, around the clock, as bits.
static uint64_t halfHours(unsigned first, unsigned count) {
  uint64_t bits = 0;
  for (unsigned k = 0; k < count; ++k) {
    bits |= 1ULL << ((first + k) % SLOTS);
  }
  return bits;
}

static const char *hoursText(uint64_t slots, int offsetMin) {
  static char text[HOURS_TEXT_MAX];
  memset(text, 0x7F, sizeof(text));
  describeHours(slots, offsetMin, text, sizeof(text));
  return text;
}

static void testDescribeHours() {
  CHECK_TEXT(hoursText(0, 0), "");
  CHECK_TEXT(hoursText(halfHours(0, 48), 0), "all day");
  CHECK_TEXT(hoursText(halfHours(0, 48), -360), "all day");
  CHECK_TEXT(hoursText(halfHours(21, 3), 0), "10:30 to 12:00");
  CHECK_TEXT(hoursText(halfHours(21, 1), 0), "10:30 to 11:00");
  // On a clock ahead of UTC or behind it, by hours, half hours and quarters.
  CHECK_TEXT(hoursText(halfHours(21, 3), -360), "04:30 to 06:00");
  CHECK_TEXT(hoursText(halfHours(21, 3), -300), "05:30 to 07:00");
  CHECK_TEXT(hoursText(halfHours(21, 3), 330), "16:00 to 17:30");
  CHECK_TEXT(hoursText(halfHours(21, 3), 345), "16:15 to 17:45");
  CHECK_TEXT(hoursText(halfHours(21, 3), -210), "07:00 to 08:30");
  CHECK_TEXT(hoursText(halfHours(21, 3), 840), "00:30 to 02:00");
  CHECK_TEXT(hoursText(halfHours(21, 3), -720), "22:30 to 00:00");
  // An offset of more than a day is the same clock.
  CHECK_TEXT(hoursText(halfHours(21, 3), 1440), "10:30 to 12:00");
  CHECK_TEXT(hoursText(halfHours(21, 3), -1440), "10:30 to 12:00");
  CHECK_TEXT(hoursText(halfHours(21, 3), 1500), "11:30 to 13:00");
  CHECK_TEXT(hoursText(halfHours(21, 3), -1500), "09:30 to 11:00");
  CHECK_TEXT(hoursText(halfHours(21, 3), -360 - 2880), "04:30 to 06:00");

  // Two stretches, and more than two.
  CHECK_TEXT(hoursText(halfHours(21, 3) | halfHours(28, 1), 0), "10:30 to 12:00 and 14:00 to 14:30");
  CHECK_TEXT(hoursText(halfHours(21, 3) | halfHours(28, 1) | halfHours(32, 2), 0),
             "10:30 to 12:00 and 14:00 to 14:30 and other times");
  CHECK_TEXT(hoursText(0x555555555555ULL, 0), "00:00 to 00:30 and 01:00 to 01:30 and other times");
  CHECK_TEXT(hoursText(0xAAAAAAAAAAAAULL, 0), "00:30 to 01:00 and 01:30 to 02:00 and other times");
  // In the order of the clock's day: 01:00 UTC is the evening before in Chicago, 15:00 UTC the morning.
  CHECK_TEXT(hoursText(halfHours(2, 2) | halfHours(30, 2), 0), "01:00 to 02:00 and 15:00 to 16:00");
  CHECK_TEXT(hoursText(halfHours(2, 2) | halfHours(30, 2), -360), "09:00 to 10:00 and 19:00 to 20:00");
  CHECK_TEXT(hoursText(halfHours(2, 2) | halfHours(30, 2) | halfHours(12, 1), -360),
             "00:00 to 00:30 and 09:00 to 10:00 and other times");
  // On a clock a quarter off, the day's first stretch is the first that begins after its midnight.
  CHECK_TEXT(hoursText(halfHours(36, 1) | halfHours(38, 1), 345), "00:45 to 01:15 and 23:45 to 00:15");

  // Over midnight, up to it and from it.
  CHECK_TEXT(hoursText(halfHours(46, 4), 0), "23:00 to 01:00");
  CHECK_TEXT(hoursText(halfHours(44, 4), 0), "22:00 to 00:00");
  CHECK_TEXT(hoursText(halfHours(0, 2), 0), "00:00 to 01:00");
  CHECK_TEXT(hoursText(halfHours(46, 4) | halfHours(10, 2), 0), "05:00 to 06:00 and 23:00 to 01:00");
  CHECK_TEXT(hoursText(halfHours(11, 3), -360), "23:30 to 01:00");
  CHECK_TEXT(hoursText(halfHours(6, 47), 0), "03:00 to 02:30");
  // Bits beyond the day's half hours are not looked at.
  CHECK_TEXT(hoursText((1ULL << 50) | halfHours(21, 3), 0), "10:30 to 12:00");
  CHECK_TEXT(hoursText(1ULL << 50, 0), "");
  CHECK_TEXT(hoursText(~0ULL, 0), "all day");

  // The longest there is fills the buffer to its last character.
  CHECK(strlen(hoursText(halfHours(21, 3) | halfHours(28, 1) | halfHours(32, 2), 0)) == HOURS_TEXT_MAX - 1);
  // A buffer too small cuts the text and does not run over.
  char small[24];
  memset(small, 0x7F, sizeof(small));
  describeHours(halfHours(21, 3) | halfHours(28, 1), 0, small, 8);
  CHECK_TEXT(small, "10:30 t");
  CHECK(small[8] == 0x7F);
  describeHours(halfHours(21, 3) | halfHours(28, 1), 0, small, 20);
  CHECK_TEXT(small, "10:30 to 12:00 and ");
  describeHours(halfHours(21, 3), 0, small, 1);
  CHECK_TEXT(small, "");
  small[0] = 'x';
  describeHours(halfHours(21, 3), 0, small, 0);
  CHECK(small[0] == 'x');
  CHECK_TEXT(clockName(0), "UTC");
  CHECK_TEXT(clockName(-360), "server time");
  CHECK_TEXT(clockName(60), "server time");
}

// A hill with three dips in it that still works all day: from 08:00 UTC, with the dips at 11:00,
// 12:30 and 14:00.
static const char *const kThreeDips = "................0135792992992975310.............";
// 63 characters, the longest site name the server keeps.
static const char *const kLongestSite = "Silas Solar Site With A Name That Is As Long As Any Name May Be";

// Fourteen days PROFILE_APART_SEC apart, as close as days are all read (daysRead()), so that eight
// of them ended within the last week (SMALL_WINDOW_SEC): each with `prof`, the best half hour and
// the energy as large as a day keeps, judged against `label`.
static ClientPanel crowdedPanel(const char *prof, uint16_t label) {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (uint32_t i = 0; i < STRIP_DAYS; ++i) {
    DayMark m = markOf(dayEnd(0) + i * PROFILE_APART_SEC, 1440, 1440);
    CHECK(setProfile(&m, prof, 65535, 65535));
    uint16_t changes = 0;
    CHECK(panel.addDay(m, 0, &changes, labelOnly(label)));
  }
  return panel;
}

static void testVerdictTexts() {
  char text[ATTENTION_TEXT_MAX];
  char alert[VERDICT_ALERT_TEXT_MAX];
  memset(text, 0x7F, sizeof(text));
  memset(alert, 0x7F, sizeof(alert));

  // A weak panel.
  const ClientPanel weak = panelAfter(*fortnightNamed("weak panel (30%), load 0.5 A, clear winter"));
  CHECK(weak.verdicts == VERDICT_WEAK && weak.status() == STATUS_WEAK);
  CHECK(describeAttention(weak, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks weak: its best half hour in 14 days gave 18.0 W, under half its rated 70 W");
  describeVerdictAlert(weak, VERDICT_WEAK, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert,
             "Silas: the solar panel looks weak: its best half hour in 14 days gave 18.0 W, under half its rated 70 W. "
             "On 14 of those days the battery took all the panel gave through the middle of the day, so the panel set "
             "that figure and not the battery. Look for dirt or damage on the panel, a failed bypass diode or a poor "
             "connection, and check the label figures in the client's settings.");
  CHECK(plainAscii(alert));
  // The first day it is said: the third.
  const ClientPanel weak3 = panelAfter(*fortnightNamed("weak panel (30%), load 0.5 A, clear winter"), 3);
  CHECK(weak3.owed == OWED_WEAK);
  describeVerdictAlert(weak3, VERDICT_WEAK, "Silas", -360, alert, sizeof(alert));
  CHECK(strncmp(alert, "Silas: the solar panel looks weak: its best half hour in 3 days gave 18.0 W, under half its "
                       "rated 70 W. On 3 of those days the battery took",
                139) == 0);
  // While it stays said with a best that no working day gave, the alert gives the share of the
  // rated power that the best half hour gave, and neither the figure nor that the panel set it:
  // here a table, on which the battery was full by mid-morning, gave 34.9 W, under half. (Before:
  // "34.9 W at its best in 4 days ... That is the mean of its best half hour.") ...
  ClientPanel kept;
  memset(&kept, 0, sizeof(kept));
  for (int day = 0; day < 3; ++day) addProfileDay(kept, day, kHillProfile, 181, 111, 70);
  addProfileDay(kept, 3, kTableProfile, 349, 200, 70);
  CHECK(kept.verdicts == VERDICT_WEAK && readDays(kept.strip, 70).workDays == 0);
  CHECK(readDays(kept.strip, 70).bestWTenths == 349 && !shapeOfText(kTableProfile).working);
  describeVerdictAlert(kept, VERDICT_WEAK, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert,
             "Silas: the solar panel looks weak: its best half hour in 4 days gave under half its rated 70 W. Look "
             "for dirt or damage on the panel, a failed bypass diode or a poor connection, and check the label "
             "figures in the client's settings.");
  // ... and with one day left that has a profile, it is one day.
  memset(&kept, 0, sizeof(kept));
  for (int day = 0; day < 3; ++day) addProfileDay(kept, day, kHillProfile, 181, 111, 70);
  for (int day = 3; day < 16; ++day) {
    uint16_t changes = 0;
    CHECK(kept.addDay(markOf(dayEnd(day), 1440, 600), 0, &changes, labelOnly(70)) && changes == 0);
  }
  CHECK(describeAttention(kept, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks weak: its best half hour in 1 day gave 18.1 W, under half its rated 70 W");
  // When no day held has a profile any more, the days without one show what the panel gave at
  // their polls: 54.9 W, more than half its rated 70 W, which ends it. (Days that show under half,
  // or none, hold it: testWeakHeldThroughDaysWithNothingRead().)
  uint16_t ended = 0;
  CHECK(kept.addDay(markOf(dayEnd(16), 1440, 600), 0, &ended, labelOnly(70)) && ended == CHANGE_WEAK_ENDED);
  CHECK(kept.verdicts == 0 && readDays(kept.strip, 70).profiledDays == 0);
  CHECK(!describeAttention(kept, text, sizeof(text)));
  CHECK_TEXT(text, "");

  // A panel too small for its site.
  const ClientPanel small = panelAfter(*fortnightNamed("panel too small: load 2 A, clear winter"));
  CHECK(small.verdicts == VERDICT_SMALL && small.status() == STATUS_SMALL);
  CHECK(describeAttention(small, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks too small for this site: the battery took all it gave on 7 days of the last week");
  describeVerdictAlert(small, VERDICT_SMALL, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert,
             "Silas: the solar panel looks too small for this site: the battery took all it gave on 7 days of the last "
             "week. It took everything from morning to evening, so it did not fill. The panel itself is not the weak "
             "part: its best half hour gave 54.8 W, against its rated 70 W. The site uses more than the panel puts "
             "back: a bigger panel or a smaller load.");
  CHECK(plainAscii(alert));
  // ... where the client loses power every night: its readings miss the sunrise, and the battery is
  // named as what may be at fault if it had no power then. A client that had power and could not
  // read the charger until later in the morning (its link down) sends the same profile, so the
  // words say no more than the readings show.
  const ClientPanel cut = panelAfter(*fortnightNamed("too small, cut off each night: load 2 A, clear winter"));
  describeVerdictAlert(cut, VERDICT_SMALL, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert,
             "Silas: the solar panel looks too small for this site: the battery took all it gave on 7 days of the last "
             "week. It took everything from morning to evening, so it did not fill. The panel itself is not the weak "
             "part: its best half hour gave 54.8 W, against its rated 70 W. The site uses more than the panel puts "
             "back: a bigger panel or a smaller load. On 7 of those days the client's readings missed the sunrise: if "
             "it had no power then, the battery may also no longer hold a night's worth.");

  // Shade, alone and with one of the other two, on UTC and on the server's clock.
  const ClientPanel shade = panelAfter(*fortnightNamed("shade 13:00 to 15:30, hungry, mixed winter"));
  CHECK(shade.verdicts == VERDICT_SHADE && shade.status() == STATUS_SHADE);
  CHECK(describeAttention(shade, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks shaded from 13:00 to 15:30 (UTC)");
  CHECK(describeAttention(shade, text, sizeof(text), -360));
  CHECK_TEXT(text, "the solar panel looks shaded from 07:00 to 09:30 (server time)");
  describeVerdictAlert(shade, VERDICT_SHADE, "Silas", -360, alert, sizeof(alert));
  CHECK_TEXT(alert,
             "Silas: the solar panel looks shaded from 07:00 to 09:30 (server time). At that time it gave half or less "
             "of what it gave before and after, on at least 4 of the last 14 days. Cloud does not keep to the clock: "
             "look for a pole, a tank, a tree or a building in the sun's path.");
  CHECK(plainAscii(alert));
  const ClientPanel both = panelAfter(*fortnightNamed("shade 10:30 to 11:45, hungry, clear winter"));
  CHECK(both.verdicts == (VERDICT_SMALL | VERDICT_SHADE));
  CHECK(describeAttention(both, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks too small for this site: the battery took all it gave on 7 days of the last week; "
                   "it looks shaded from 10:30 to 11:30 (UTC)");
  // Each alert tells of its own verdict only.
  describeVerdictAlert(both, VERDICT_SHADE, "Silas", 0, alert, sizeof(alert));
  CHECK(strncmp(alert, "Silas: the solar panel looks shaded from 10:30 to 11:30 (UTC). At that time", 75) == 0);
  CHECK(strstr(alert, "too small") == nullptr);
  describeVerdictAlert(both, VERDICT_SMALL, "Silas", 0, alert, sizeof(alert));
  CHECK(strncmp(alert, "Silas: the solar panel looks too small for this site: the battery took all it gave on 7 days of "
                       "the last week. It took",
                118) == 0);
  CHECK(strstr(alert, "shaded") == nullptr);
  // Kept said by two or three days: the alert, when it goes out that late, says as many.
  ClientPanel late;
  memset(&late, 0, sizeof(late));
  for (int day = 0; day < 4; ++day) addProfileDay(late, day, kNotchProfile, 555, 300, 0);
  for (int day = 4; day < 15; ++day) addProfileDay(late, day, kHillProfile, 100, 60, 0);
  CHECK(late.verdicts == VERDICT_SHADE && late.owed == OWED_SHADE && shadeSlots(late.strip, WITNESS_DAYS) == 0);
  describeVerdictAlert(late, VERDICT_SHADE, "Silas", 0, alert, sizeof(alert));
  CHECK(strncmp(alert, "Silas: the solar panel looks shaded from 11:00 to 12:00 (UTC). At that time it gave half or less of "
                       "what it gave before and after, on at least 2 of the last 14 days.",
                165) == 0);

  // With the dropping out, the profiles' words follow it; with the alarm on or a day without sun
  // those come alone, as the more urgent.
  ClientPanel drop;
  memset(&drop, 0, sizeof(drop));
  for (int day = 0; day < 5; ++day) addProfileDay(drop, day, kHillProfile, 100, 60, 0, 829);
  addProfileDay(drop, 5, kNotchProfile, 555, 300, 0, 829);
  addProfileDay(drop, 6, kNotchProfile, 555, 300, 0, 829);
  addProfileDay(drop, 7, kNotchProfile, 555, 300, 0, 266);
  addProfileDay(drop, 8, kNotchProfile, 555, 300, 0, 266);
  CHECK(drop.status() == STATUS_DROPPING && drop.verdicts == VERDICT_SHADE);
  CHECK(describeAttention(drop, text, sizeof(text), -360));
  CHECK_TEXT(text, "the solar panel drops out: sun on it for 4.4 h in the last day, 13.8 h is usual; it looks shaded from "
                   "05:00 to 06:00 (server time)");
  uint16_t changes = 0;
  drop.addDay(profileDay(9, kNotchProfile, 555, 300, 3), 0, &changes, labelOnly(0));
  CHECK(drop.status() == STATUS_DARK_DAY && drop.verdicts == VERDICT_SHADE);
  CHECK(describeAttention(drop, text, sizeof(text)));
  CHECK_TEXT(text, "only 3 min of sun on the solar panel in the last day (it read 19.2 V at most)");
  drop.say(dayEnd(9) + 60, 27);
  CHECK(describeAttention(drop, text, sizeof(text)));
  CHECK_TEXT(text, "no steady sun on the solar panel for 27 h");

  // describeVerdicts() by itself: the verdicts asked for, after what the text has.
  char clause[VERDICTS_TEXT_MAX];
  clause[0] = '\0';
  describeVerdicts(both, VERDICT_SHADE, 0, clause, sizeof(clause));
  CHECK_TEXT(clause, "the solar panel looks shaded from 10:30 to 11:30 (UTC)");
  snprintf(clause, sizeof(clause), "first");
  describeVerdicts(both, VERDICT_ALL, 0, clause, sizeof(clause));
  CHECK_TEXT(clause, "first; it looks too small for this site: the battery took all it gave on 7 days of the last week; it "
                     "looks shaded from 10:30 to 11:30 (UTC)");
  snprintf(clause, sizeof(clause), "first");
  describeVerdicts(both, VERDICT_WEAK, 0, clause, sizeof(clause));
  CHECK_TEXT(clause, "first");
  describeVerdicts(both, 0, 0, clause, sizeof(clause));
  CHECK_TEXT(clause, "first");
  describeVerdicts(both, VERDICT_ALL, 0, clause, 0);
  CHECK_TEXT(clause, "first");
  // Said of a panel whose days no longer show which half hours (a file written by hand): no times.
  ClientPanel byHand;
  memset(&byHand, 0, sizeof(byHand));
  byHand.strip.add(markOf(dayEnd(0), 1440, 600));
  byHand.verdicts = VERDICT_SHADE;
  CHECK(describeAttention(byHand, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks shaded for part of the day");
  // Its alert, if still owed, names no time, so it gives no figure a day must reach before and
  // after it, and says nothing of the days since (shadeBarOf() gives 0).
  CHECK(shadeBarOf(byHand) == 0);
  describeVerdictAlert(byHand, VERDICT_SHADE, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "Silas: the solar panel looks shaded for part of the day. At that time it gave half or less of "
                    "what it gave before and after on days with sun. Cloud does not keep to the clock: look for a "
                    "pole, a tank, a tree or a building in the sun's path.");
  ClientPanel oneDay;
  memset(&oneDay, 0, sizeof(oneDay));
  oneDay.strip.add(profileDay(0, kHillProfile, 555, 353));
  oneDay.verdicts = VERDICT_SMALL;
  oneDay.labelW = 70;
  CHECK(describeAttention(oneDay, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks too small for this site: the battery took all it gave on most days of a week, "
                   "and too few days since have shown it filling");

  // No alert for a verdict that is not said, or for what is no single verdict.
  const uint8_t kNone[] = {VERDICT_WEAK, VERDICT_SHADE, 0, VERDICT_WEAK | VERDICT_SMALL, VERDICT_ALL, 8, 0xFF};
  for (size_t i = 0; i < sizeof(kNone); ++i) {
    memset(alert, 0x7F, sizeof(alert));
    describeVerdictAlert(small, kNone[i], "Silas", 0, alert, sizeof(alert));
    CHECK_TEXT(alert, "");
  }

  // The longest of each. Weak with shade at three times of day, on the server's clock:
  const ClientPanel wideWeak = crowdedPanel(kThreeDips, 65535);
  CHECK(wideWeak.verdicts == (VERDICT_WEAK | VERDICT_SHADE));
  CHECK(describeAttention(wideWeak, text, sizeof(text), -360));
  CHECK_TEXT(text, "the solar panel looks weak: its best half hour in 14 days gave 6553.5 W, under half its rated "
                   "65535 W; it looks shaded from 05:00 to 05:30 and 06:30 to 07:00 and other times (server time)");
  CHECK(strlen(text) == 187);
  // ... and in the server's serial line when weak begins, as the sketch writes it into its line of
  // 160 characters with the end, for an id of CLIENT_ID_MAX characters: 148, whole. Weak begins only
  // with days read, so its words with none, which would not fit beside this id, are never written
  // there: the words are asked for here only with days read, as when weak begins. Asked for without
  // that test, GCC 14 and newer at -O2 see the id's length and warn that those words would be cut.
  const char *const longestId = "dev:8600000000000010000000000000000000000000001";
  CHECK(strlen(longestId) == CLIENT_ID_MAX);
  char serialLine[160];
  const int serialHead = snprintf(serialLine, sizeof(serialLine), "Solar panel of %s looks weak: ", longestId);
  CHECK(fits(serialHead, sizeof(serialLine)));
  const Reading wideRead = readDays(wideWeak.strip, wideWeak.labelW);
  CHECK(wideRead.profiledDays == 14);
  if (wideRead.profiledDays > 0) {
    describeWeak(wideWeak, wideRead, serialLine + serialHead, sizeof(serialLine) - (size_t)serialHead);
  }
  CHECK_TEXT(serialLine + serialHead, "its best half hour in 14 days gave 6553.5 W, under half its rated 65535 W");
  CHECK(strlen(serialLine) == 148);
  // ... too small with the same shade, which is longer:
  const ClientPanel wideSmall = crowdedPanel(kThreeDips, 13107);
  CHECK(wideSmall.verdicts == (VERDICT_SMALL | VERDICT_SHADE) && readDays(wideSmall.strip, 13107).smallDays == 8);
  CHECK(describeAttention(wideSmall, text, sizeof(text), -360));
  CHECK_TEXT(text, "the solar panel looks too small for this site: the battery took all it gave on 8 days of the last week; "
                   "it looks shaded from 05:00 to 05:30 and 06:30 to 07:00 and other times (server time)");
  CHECK(strlen(text) == 188);
  CHECK(strlen(text) < VERDICTS_TEXT_MAX);
  // ... and after the dropping out, the longest line of the daily email:
  ClientPanel wideDrop = wideSmall;
  wideDrop.usualSunMin = 1440;
  CHECK(wideDrop.status() == STATUS_DROPPING);
  CHECK(describeAttention(wideDrop, text, sizeof(text), -360));
  CHECK(strncmp(text, "the solar panel drops out: sun on it for 24.0 h in the last day, 24.0 h is usual; it looks too small "
                      "for this site",
                114) == 0);
  CHECK(strlen(text) == 257);
  CHECK(strlen(text) < ATTENTION_TEXT_MAX);
  CHECK(plainAscii(text));

  // The three alerts at their longest, for the longest site name.
  CHECK(strlen(kLongestSite) == 63);
  describeVerdictAlert(wideWeak, VERDICT_WEAK, kLongestSite, -360, alert, sizeof(alert));
  CHECK(strstr(alert, "On 14 of those days the battery took") != nullptr && strstr(alert, "client's settings.") != nullptr);
  CHECK(strlen(alert) == 440);
  describeVerdictAlert(wideWeak, VERDICT_SHADE, kLongestSite, -360, alert, sizeof(alert));
  CHECK(strstr(alert, "and other times (server time). At that time") != nullptr && strstr(alert, "sun's path.") != nullptr);
  CHECK(strlen(alert) == 365);
  char cutProfile[SLOTS + 1];
  makeProfile(cutProfile, '-', 20, "5678999876543210");
  const ClientPanel wideCut = crowdedPanel(cutProfile, 13107);
  CHECK(wideCut.verdicts == VERDICT_SMALL && readDays(wideCut.strip, 13107).cutDays == 8);
  describeVerdictAlert(wideCut, VERDICT_SMALL, kLongestSite, -360, alert, sizeof(alert));
  CHECK(strstr(alert, "The panel itself is not the weak part: its best half hour gave 6553.5 W, against its rated "
                      "13107 W.") != nullptr);
  CHECK(strstr(alert, "On 8 of those days the client's readings missed the sunrise: if it had no power then") != nullptr &&
        strstr(alert, "night's worth.") != nullptr);
  CHECK(strlen(alert) == 550);
  CHECK(strlen(alert) < VERDICT_ALERT_TEXT_MAX);
  CHECK(plainAscii(alert));

  // A buffer too small for an alert gets the site and what is said, cut where it ends.
  char tight[80];
  memset(tight, 0x7F, sizeof(tight));
  describeVerdictAlert(shade, VERDICT_SHADE, "Silas", 0, tight, 70);
  CHECK_TEXT(tight, "Silas: the solar panel looks shaded from 13:00 to 15:30 (UTC)");
  CHECK(tight[70] == 0x7F);
  memset(tight, 0x7F, sizeof(tight));
  describeVerdictAlert(shade, VERDICT_SHADE, "Silas", 0, tight, 20);
  CHECK_TEXT(tight, "Silas: the solar pa");
  CHECK(tight[20] == 0x7F);
  tight[0] = 'x';
  describeVerdictAlert(shade, VERDICT_SHADE, "Silas", 0, tight, 0);
  CHECK(tight[0] == 'x');
  // ... and one too small for the daily email's line cuts it.
  memset(tight, 0x7F, sizeof(tight));
  CHECK(describeAttention(both, tight, 40));
  CHECK_TEXT(tight, "the solar panel looks too small for thi");
  CHECK(tight[40] == 0x7F);
  memset(tight, 0x7F, sizeof(tight));
  CHECK(describeAttention(wideDrop, tight, 30, -360));
  CHECK_TEXT(tight, "the solar panel drops out: su");
  CHECK(tight[30] == 0x7F);
}

// ---------------------------------------------------------------------------------------------
// The server's file: version 2, and version 1 read
// ---------------------------------------------------------------------------------------------

static void clientText(const ClientPanel &panel, char *out, size_t size) {
  JsonDocument doc;
  writeClient(panel, doc.to<JsonArray>());
  CHECK(!doc.overflowed());
  const size_t length = serializeJson(doc, out, size);
  CHECK(length > 0 && length < size);
}

// Shade said of four clear days with the dip from 11:00 to 12:00 UTC (and told), then 14 overcast
// days, which could not show it: held by the half hours that last bore it out.
static ClientPanel heldShade() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 4; ++day) addProfileDay(panel, day, kNotchProfile, 555, 300, 0);
  panel.told(OWED_SHADE);
  for (int day = 4; day < 18; ++day) CHECK(addProfileDay(panel, day, kHillProfile, 100, 60, 0) == 0);
  CHECK(panel.verdicts == VERDICT_SHADE && panel.owed == 0 && shadeSlots(panel.strip, 1) == 0);
  CHECK(panel.shadeKept() == 0xC00000ULL && panel.shadeShoulders[0] == 305);
  return panel;
}

// Whether the held shade alert's "No day since ..." (`alert`, of describeVerdictAlert()) is true of
// the days read: none on which the battery took all the panel gave (shapeOf()), with the figure of
// the words or more before and after a half hour named (shadeSlotsToTell()), gave that half hour
// three quarters of the lower of those or more. A day's power before and after is taken within the
// sun's time of the days read, as the rules take it: a day read has no sun outside it. True when
// the alert does not say it, and false when it says it without a figure.
static bool heldWordsHold(const ClientPanel &panel, const char *alert) {
  static const char kSince[] = " No day since on which the battery took all the panel gave, with ";
  const char *const at = strstr(alert, kSince);
  if (at == nullptr) {
    return strstr(alert, "No day since") == nullptr;
  }
  unsigned whole = 0;
  unsigned tenth = 0;
  if (sscanf(at + sizeof(kSince) - 1, "%u.%u", &whole, &tenth) != 2 || tenth > 9) {
    return false;
  }
  const uint64_t bar = ((uint64_t)whole * 10U + tenth) * 20U;  // as slotPower() gives it
  const uint64_t named = shadeSlotsToTell(panel);
  const uint16_t read = daysRead(panel.strip);
  uint32_t envelope[SLOTS];
  uint8_t first = 0;
  const uint8_t n = shadeSpan(panel.strip, read, envelope, &first);
  for (uint8_t d = 0; d < panel.strip.size(); ++d) {
    const DayMark &m = panel.strip.at(d);
    if (!isRead(read, d) || !shapeOf(m).working) {
      continue;
    }
    for (uint8_t i = 1; i + 1 < n; ++i) {
      const uint8_t slot = (uint8_t)((first + i) % SLOTS);
      const int32_t here = slotPower(m, slot);
      if (((named >> slot) & 1ULL) == 0 || here < 0) {
        continue;
      }
      const uint32_t left = highestPower(m, first, i);
      const uint32_t right = highestPower(m, (uint8_t)((first + i + 1U) % SLOTS), (uint8_t)(n - i - 1U));
      const uint32_t lower = left < right ? left : right;
      if (lower >= bar && (uint64_t)here * 100U >= (uint64_t)lower * NEAR_PERCENT) {
        return false;
      }
    }
  }
  return true;
}

static void testShadeHeld() {
  // While shade is said the envelope may be up to NOTCH_HOLD_PERCENT of its lower shoulder; the
  // witnesses still have at most half of theirs. Next to 5 tenths (11 twentieths of the best) a
  // day's 3 tenths there (7: 63.6%) leaves a notch at that bar, and 4 tenths (9: 81.8%) does not.
  Strip strip = stripOf(kNotchProfile, 3);
  strip.add(profileDay(3, kShallowerNotch, 555, 300));
  CHECK(shadeSlots(strip, 3) == 0 && shadeSlots(strip, 3, NOTCH_HOLD_PERCENT) == 0xC00000ULL);
  CHECK(shadeSlots(strip, 4, NOTCH_HOLD_PERCENT) == 0);  // the shallower day is no witness
  strip = stripOf(kNotchProfile, 3);
  strip.add(profileDay(3, "................0123454489876543210.............", 555, 300));
  CHECK(shadeSlots(strip, 3, NOTCH_HOLD_PERCENT) == 0);

  // Days that could not show the dip hold it, each by itself: ...
  char cut[SLOTS + 1];
  makeProfile(cut, '-', 24, "9876543210");
  struct Holding {
    const char *prof;
    uint16_t peakWTenths;
  };
  const Holding kHolding[] = {
      {kNoProfile, 0},         // the client off around the clock: no profile
      {kHillProfile, 30},      // snow on the panel: a glow of 3 W
      {kHillProfile, 234},     // a dim day of sun: its shoulders there under half the one kept
      // An overcast day at a little over half the clear days' power: its shoulders there are over
      // half the one kept, but it gave those half hours under three quarters of it, 22.8 W of
      // 30.5 W from 11:30. Under a grey sky a pole or a tank hardly darkens the panel.
      {kHillProfile, 304},
      {kShallowerNotch, 400},  // haze that half fills the dip: 63.6% of its own shoulder there
      {kTableProfile, 555},    // the battery full before 11:00: its charger, not the sun, set the power
      {cut, 555},              // the client back at noon after the low voltage disconnect
      // The battery full at 13:00, after those half hours: they are lit, and the sun set the power
      // there, but only a working day ends the hold (the header's top comment, "What none of this
      // sees").
      {"................0123456789733333310.............", 555},
  };
  for (size_t i = 0; i < sizeof(kHolding) / sizeof(kHolding[0]); ++i) {
    ClientPanel panel = heldShade();
    uint16_t changes = 0xFFFF;
    DayMark m = markOf(dayEnd(18), 1440, 600);
    if (kHolding[i].peakWTenths > 0) {
      CHECK(setProfile(&m, kHolding[i].prof, kHolding[i].peakWTenths, 100));
    }
    CHECK(panel.addDay(m, 0, &changes, labelOnly(0)));
    CHECK(changes == 0 && panel.verdicts == VERDICT_SHADE && panel.shadeKept() == 0xC00000ULL);
    if (changes != 0) {
      printf("  ended by: %s at %u\n", kHolding[i].prof, (unsigned)kHolding[i].peakWTenths);
    }
  }
  // ... and a day of sun that gives either half hour lit at three quarters of the shoulder kept
  // or more ends it: a tree felled, or a sun that has moved past what shades the panel.
  ClientPanel panel = heldShade();
  CHECK(addProfileDay(panel, 18, kHillProfile, 305, 186, 0) == CHANGE_SHADE_ENDED);
  CHECK(panel.verdicts == 0 && panel.shadeKept() == 0 && panel.shadeShoulders[0] == 0);
  panel = heldShade();
  CHECK(addProfileDay(panel, 18, "................0123456289876543210.............", 555, 300, 0) == CHANGE_SHADE_ENDED);

  // The half hours held are the ones the days last showed. The dip narrowed to 11:30 to 12:00
  // before the overcast days; a clear day with 11:00 lit and 11:30 still dark holds it.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 4; ++day) addProfileDay(panel, day, kNotchProfile, 555, 300, 0);
  for (int day = 4; day < 8; ++day) {
    CHECK(addProfileDay(panel, day, "................0123456289876543210.............", 555, 300, 0) == 0);
  }
  CHECK(panel.verdicts == VERDICT_SHADE && panel.shadeKept() == 0x800000ULL && panel.shadeShoulders[0] == 361);
  for (int day = 8; day < 22; ++day) CHECK(addProfileDay(panel, day, kHillProfile, 100, 60, 0) == 0);
  CHECK(panel.verdicts == VERDICT_SHADE && shadeSlotsToTell(panel.strip) == 0 && panel.shadeKept() == 0x800000ULL);
  CHECK(addProfileDay(panel, 22, "................0123456289876543210.............", 555, 300, 0) == 0);
  CHECK(addProfileDay(panel, 23, kHillProfile, 555, 353, 0) == CHANGE_SHADE_ENDED);

  // Shade said with no half hours kept, as only a file written by hand has it, is held only while
  // the days show it.
  panel = heldShade();
  panel.keepShade(0, nullptr);
  CHECK(addProfileDay(panel, 18, kHillProfile, 100, 60, 0) == CHANGE_SHADE_ENDED);

  // The words: the half hours held, on either clock, ...
  panel = heldShade();
  char text[ATTENTION_TEXT_MAX];
  CHECK(describeAttention(panel, text, sizeof(text), -360));
  CHECK_TEXT(text, "the solar panel looks shaded from 05:00 to 06:00 (server time)");
  statusText(panel, text, sizeof(text));
  CHECK(strstr(text, "\"txt\":\"the solar panel looks shaded from 11:00 to 12:00 (UTC)\"") != nullptr);
  // ... and an alert still owed when the hold began, which counts no days: those that showed the
  // dip may have left the 14.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 4; ++day) addProfileDay(panel, day, kNotchProfile, 555, 300, 0);
  for (int day = 4; day < 18; ++day) addProfileDay(panel, day, kHillProfile, 100, 60, 0);
  CHECK(panel.verdicts == VERDICT_SHADE && panel.owed == OWED_SHADE && shadeSlotsToTell(panel.strip) == 0);
  char alert[VERDICT_ALERT_TEXT_MAX];
  describeVerdictAlert(panel, VERDICT_SHADE, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert,
             "Silas: the solar panel looks shaded from 11:00 to 12:00 (UTC). At that time it gave half or less of what "
             "it gave before and after on days with sun. No day since on which the battery took all the panel gave, "
             "with 30.5 W or more before and after that time, has given that time three quarters of what it gave "
             "before and after it. Cloud does not keep to the clock: look for a pole, a tank, a tree or a building in "
             "the sun's path.");
  CHECK(plainAscii(alert) && heldWordsHold(panel, alert));
  // The longest such alert: three dips, on the server's clock, for the longest site name.
  ClientPanel wide;
  memset(&wide, 0, sizeof(wide));
  for (int day = 0; day < 4; ++day) addProfileDay(wide, day, kThreeDips, 65535, 65535, 0);
  for (int day = 4; day < 18; ++day) addProfileDay(wide, day, kHillProfile, 100, 60, 0);
  CHECK(wide.verdicts == VERDICT_SHADE && shadeSlotsToTell(wide.strip) == 0);
  CHECK(wide.shadeKept() == ((1ULL << 22) | (1ULL << 25) | (1ULL << 28)));
  CHECK(wide.shadeShoulders[0] == SHADE_SHOULDER_MAX && wide.shadeShoulders[1] == SHADE_SHOULDER_MAX &&
        wide.shadeShoulders[2] == SHADE_SHOULDER_MAX);
  describeVerdictAlert(wide, VERDICT_SHADE, kLongestSite, -360, alert, sizeof(alert));
  CHECK(strstr(alert, "and other times (server time). At that time") != nullptr && strstr(alert, "sun's path.") != nullptr);
  CHECK(strstr(alert, " with 6225.8 W or more before and after that time, ") != nullptr && heldWordsHold(wide, alert));
  CHECK(strlen(alert) == 528);
  CHECK(strlen(alert) < VERDICT_ALERT_TEXT_MAX);
}

// The half hours kept, and their shoulder, are taken where the envelope's dip is half its
// shoulder or less (shadeSlotsToKeep()), as when shade began, and not where a shallower one keeps
// it said: once the clear day that set the shoulder leaves, a day that half fills the dip leaves
// one of 63.6% of the dimmer days' shoulder, and a shoulder taken there, 22.0 W against the clear
// day's 30.5 W, would let a dim day end the hold.
static void testShadeKeptAtHalf() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  CHECK(addProfileDay(panel, 0, kNotchProfile, 555, 300, 0) == 0);
  CHECK(addProfileDay(panel, 1, kNotchProfile, 400, 216, 0) == 0);
  CHECK(addProfileDay(panel, 2, kNotchProfile, 400, 216, 0) == 0);
  CHECK(addProfileDay(panel, 3, kNotchProfile, 400, 216, 0) == CHANGE_SHADE_BEGAN);
  CHECK(panel.shadeKept() == 0xC00000ULL && panel.shadeShoulders[0] == 305);
  panel.told(OWED_SHADE);
  CHECK(addProfileDay(panel, 4, kShallowerNotch, 400, 230, 0) == 0);
  for (int day = 5; day < 15; ++day) CHECK(addProfileDay(panel, day, kHillProfile, 100, 60, 0) == 0);
  // Day 0 has left: the dip that keeps it said is the shallower day's.
  CHECK(panel.verdicts == VERDICT_SHADE && shadeSlotsToTell(panel.strip) == 0xC00000ULL);
  CHECK(shadeSlotsToKeep(panel.strip) == 0 && shadeShoulderOf(panel.strip, 0xC00000ULL) == 220);
  CHECK(panel.shadeKept() == 0xC00000ULL && panel.shadeShoulders[0] == 305);
  CHECK(addProfileDay(panel, 15, kHillProfile, 100, 60, 0) == 0);
  CHECK(addProfileDay(panel, 16, kHillProfile, 100, 60, 0) == 0);
  CHECK(panel.verdicts == VERDICT_SHADE && shadeSlotsToTell(panel.strip) == 0);
  // A dim day of sun, 25 W at its best: it gave 11:30 at 18.8 W, over three quarters of 22.0 W
  // and under three quarters of 30.5 W. It holds.
  CHECK(addProfileDay(panel, 17, kHillProfile, 250, 150, 0) == 0);
  CHECK(panel.verdicts == VERDICT_SHADE && panel.owed == 0 && panel.shadeKept() == 0xC00000ULL);
  CHECK(shadeSlotsLit(panel.strip, 0xC00000ULL, 220) == 0x800000ULL && shadeSlotsLit(panel.strip, 0xC00000ULL, 305) == 0);
  // A clear one ends it.
  CHECK(addProfileDay(panel, 18, kHillProfile, 555, 353, 0) == CHANGE_SHADE_ENDED);
  CHECK(panel.shadeKept() == 0 && panel.shadeShoulders[0] == 0);

  // Dips of half or less on dimmer days take the shoulder down with them: they are the days that
  // bear it out then.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 4; ++day) addProfileDay(panel, day, kNotchProfile, 555, 300, 0);
  for (int day = 4; day < 18; ++day) CHECK(addProfileDay(panel, day, kNotchProfile, 400, 216, 0) == 0);
  CHECK(panel.verdicts == VERDICT_SHADE && panel.shadeKept() == 0xC00000ULL && panel.shadeShoulders[0] == 220);
}

// The held shade alert gives a figure, the shoulder kept or more, and says that no day since with
// that much or more before and after the half hours named has given them three quarters of what it
// gave before and after. The shoulder kept is the lower of the most that the days held gave before
// them and the most after them, when the days last showed the dip (shadeShoulderOf()). Days that
// did not show it can set that above every day that did: here a bright morning clouded over from
// 11:00, and a bright afternoon after cloud until 12:00, at 57.0 W, beside four days that showed
// the dip at 38.0 W. A later day as bright as those four, which gave 11:00 30.0 W, 79% of its
// 38.0 W before and after, does not end the hold, and the words do not say that no such day came:
// they say that none came with 57.0 W or more before and after that time. One that did, and gave
// 11:00 three quarters of it, ends it.
static void testHeldShadeWordsGiveTheBar() {
  const char *const kDip = "................0135792297654321................";
  const char *const kMorning = "................0135791111111111................";
  const char *const kAfternoon = "................0111111199876543................";
  const char *const kLitAt11 = "................0135797797654321................";
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) CHECK(addProfileDay(panel, day, kDip, 400, 280, 0) == 0);
  CHECK(addProfileDay(panel, 3, kDip, 400, 280, 0) == CHANGE_SHADE_BEGAN);
  CHECK(panel.shadeKept() == 0xC00000ULL && panel.shadeShoulders[0] == 380);
  CHECK(addProfileDay(panel, 4, kMorning, 600, 200, 0) == 0);
  CHECK(addProfileDay(panel, 5, kAfternoon, 600, 200, 0) == 0);
  CHECK(panel.shadeKept() == 0xC00000ULL && panel.shadeShoulders[0] == 570);
  // Two weeks of overcast, with the email still owed: the days that showed the dip have left.
  for (int day = 6; day < 20; ++day) CHECK(addProfileDay(panel, day, kHillProfile, 100, 60, 0) == 0);
  CHECK(panel.verdicts == VERDICT_SHADE && panel.owed == OWED_SHADE && shadeSlotsToTell(panel.strip) == 0);
  CHECK(panel.shadeKept() == 0xC00000ULL && panel.shadeShoulders[0] == 570);
  const char *const kWords =
      "Silas: the solar panel looks shaded from 11:00 to 12:00 (UTC). At that time it gave half or less of what it "
      "gave before and after on days with sun. No day since on which the battery took all the panel gave, with 57.0 W "
      "or more before and after that time, has given that time three quarters of what it gave before and after it. "
      "Cloud does not keep to the clock: look for a pole, a tank, a tree or a building in the sun's path.";
  char alert[VERDICT_ALERT_TEXT_MAX];
  describeVerdictAlert(panel, VERDICT_SHADE, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, kWords);
  CHECK(heldWordsHold(panel, alert));
  // The day as bright as those that showed the dip: 11:00 lit at 30.0 W, 38.0 W before and after.
  ClientPanel dim = panel;
  CHECK(addProfileDay(dim, 20, kLitAt11, 400, 290, 0) == 0);
  CHECK(dim.verdicts == VERDICT_SHADE && dim.shadeKept() == 0xC00000ULL && dim.shadeShoulders[0] == 570);
  CHECK(shadeSlotsLit(dim.strip, 0xC00000ULL, 570) == 0 && shapeOf(dim.strip.at(dim.strip.size() - 1U)).working);
  describeVerdictAlert(dim, VERDICT_SHADE, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, kWords);
  CHECK(heldWordsHold(dim, alert));
  // A day with 57.0 W before and after 11:00 that gave it 39.0 W, 68% of that, holds it too ...
  ClientPanel under = panel;
  CHECK(addProfileDay(under, 20, "................0135796697654321................", 600, 430, 0) == 0);
  CHECK(under.verdicts == VERDICT_SHADE && under.shadeKept() == 0xC00000ULL);
  describeVerdictAlert(under, VERDICT_SHADE, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, kWords);
  CHECK(heldWordsHold(under, alert));
  // ... and one that gave it 45.0 W, 79%, ends it.
  ClientPanel bright = panel;
  CHECK(addProfileDay(bright, 20, kLitAt11, 600, 430, 0) == CHANGE_SHADE_ENDED);
  CHECK(bright.verdicts == 0 && bright.shadeKept() == 0 && bright.owed == 0);
}

// The held shade alert's words on a walk by a fixed pseudo-random sequence of days, with the alert
// owed throughout: clear days with what shades the panel at 11:00 or at 14:00 UTC or both, taken
// away on some day or never; days of a bright morning clouded over from 11:00, or of a bright
// afternoon after cloud until 12:00, which can set the shoulder kept above every day that showed a
// dip; days with the shaded times half lit; overcast days; a battery full by mid-morning; and days
// without a report, all at any brightness. Each day that shade is said, its words are held to the
// days read (heldWordsHold()).
static void testHeldShadeWordsWalk() {
  static const char kCourse[] = "02356789999998765320";  // 08:00 to 18:00 UTC on a clear day
  unsigned shaded = 0;
  unsigned held = 0;
  unsigned untrue = 0;
  for (uint32_t seed = 1; seed <= 400; ++seed) {
    uint32_t x = seed * 2654435761UL;
    const auto pick = [&x](uint32_t n) -> uint32_t {
      x = x * 1664525UL + 1013904223UL;
      return (x >> 10) % n;
    };
    const uint32_t where = 1U + pick(3);  // 1: at 11:00, 2: at 14:00, 3: both
    const int takenAway = pick(3) == 0 ? 1000 : 10 + (int)pick(35);
    ClientPanel panel;
    memset(&panel, 0, sizeof(panel));
    uint32_t kind = 0;
    int stretch = 0;
    for (int day = 0; day < 50; ++day) {
      if (stretch == 0) {
        kind = pick(7);
        stretch = 1 + (int)pick(5);
      }
      --stretch;
      if (kind == 6) {
        continue;  // no report
      }
      const bool there = day < takenAway;
      char prof[SLOTS + 1];
      memset(prof, '.', SLOTS);
      prof[SLOTS] = '\0';
      memcpy(prof + 16, kCourse, sizeof(kCourse) - 1U);
      if (kind == 0 && there && (where & 1U) != 0) {
        prof[22] = '2';
        prof[23] = '3';
      }
      if ((kind == 0 || kind == 2) && there && (where & 2U) != 0) {
        prof[28] = '3';
        prof[29] = '2';
      }
      if (kind == 1) {
        memset(prof + 22, '1', 13);
      } else if (kind == 2) {
        memset(prof + 17, '1', 7);
      } else if (kind == 4) {
        memset(prof + 22, '6', 2);
        memset(prof + 28, '5', 2);
      } else if (kind == 5) {
        memcpy(prof, kTableProfile, SLOTS);
      }
      const uint16_t peak = (uint16_t)(kind == 3 ? 60U + pick(200) : 150U + pick(550));
      addProfileDay(panel, day, prof, peak, (uint16_t)(peak / 2U + 20U), 0);
      if ((panel.verdicts & VERDICT_SHADE) == 0) {
        continue;
      }
      ++shaded;
      char alert[VERDICT_ALERT_TEXT_MAX];
      describeVerdictAlert(panel, VERDICT_SHADE, "Silas", 0, alert, sizeof(alert));
      held += strstr(alert, "No day since") != nullptr ? 1U : 0U;
      untrue += heldWordsHold(panel, alert) ? 0U : 1U;
    }
  }
  CHECK(untrue == 0 && held > 1000);
  printf("  (the held shade words on the walk: shade said on %u days, the held sentence on %u, untrue on %u)\n", shaded,
         held, untrue);
}

// What ends shade that the half hours kept hold (shadeSlotsLit()): a working day read that gives
// one of them at three quarters of the shoulder kept or more, with its own shoulders there at half
// of it or more and the half hour at three quarters of the lower of them.
static void testShadeLitDays() {
  // A day on which the battery filled about noon (from a simulated winter): its charger then let
  // through what the site used, at 4 and 5 tenths of the day's best from 13:30, a stretch too
  // short for the sun's course to fall to half over it (chargerHeld()), so the day reads as a
  // working one. At 14:00, the half hour kept, its shoulders are over half the 24.0 W kept and
  // the half hour three quarters of the lower of them, but it gave 10.6 W, under three quarters
  // of the shoulder kept. It holds.
  const char *const kDipAt14 = "...............012345678998725420...............";
  const char *const kGreyAt14 = "...............012345678998765420...............";
  const char *const kFloat = "...............015861119987445520...............";
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) CHECK(addProfileDay(panel, day, kDipAt14, 436, 250, 0) == 0);
  CHECK(addProfileDay(panel, 3, kDipAt14, 436, 250, 0) == CHANGE_SHADE_BEGAN);
  panel.told(OWED_SHADE);
  for (int day = 4; day < 18; ++day) CHECK(addProfileDay(panel, day, kGreyAt14, 100, 60, 0) == 0);
  CHECK(panel.verdicts == VERDICT_SHADE && panel.shadeKept() == (1ULL << 28) && panel.shadeShoulders[0] == 240);
  CHECK(shapeOf(profileDay(18, kFloat, 235, 110)).working);
  ClientPanel held = panel;
  CHECK(addProfileDay(held, 18, kFloat, 235, 110, 0) == 0);
  CHECK(held.verdicts == VERDICT_SHADE && held.owed == 0 && held.shadeKept() == (1ULL << 28));
  // A clear day without the dip ends it.
  CHECK(addProfileDay(panel, 18, kGreyAt14, 436, 300, 0) == CHANGE_SHADE_ENDED);

  // A day of sun from dawn at 06:00 to 11:30, and of cloud after it: it gave 11:00 at 28.5 W,
  // over three quarters of the 30.5 W kept, and its shoulder before that half hour is as high,
  // but the one after it, 13.5 W, is under half the shoulder kept: the sun was not out there as
  // on the days that showed the dip. It holds. With 19.5 W after 11:30, it ends.
  panel = heldShade();
  CHECK(addProfileDay(panel, 18, "............0246789999943210....................", 300, 150, 0) == 0);
  CHECK(panel.verdicts == VERDICT_SHADE && panel.shadeKept() == 0xC00000ULL);
  panel = heldShade();
  CHECK(addProfileDay(panel, 18, "............0246789999963210....................", 300, 150, 0) ==
        CHANGE_SHADE_ENDED);

  // A clear day without the dip whose report came less than 20 hours before the newest one is not
  // read (daysRead()): the newest's profile carries the most of its sun. It holds. 20 hours before
  // the newest, it is read and ends it.
  panel = heldShade();
  uint16_t changes = 0xFFFF;
  DayMark late = profileDay(17, kHillProfile, 555, 353);
  late.end = dayEnd(17) - 19UL * kHourSec;
  CHECK(panel.addDay(late, 0, &changes, labelOnly(0)));
  CHECK(changes == 0 && panel.verdicts == VERDICT_SHADE && panel.shadeKept() == 0xC00000ULL);
  panel = heldShade();
  late.end = dayEnd(17) - 20UL * kHourSec;
  CHECK(panel.addDay(late, 0, &changes, labelOnly(0)));
  CHECK(changes == CHANGE_SHADE_ENDED);
}

// Two shadows held together: a day that gives a half hour of one of them lit lets the half hours
// of that one go, and the other's still hold shade (shadeSlotsGone()).
static void testTwoShadesHeld() {
  // Dips from 11:00 to 12:00 and from 14:00 to 15:00 UTC, then two weeks of overcast.
  const char *const kTwoDips = "................0123452289871143210.............";
  const uint64_t kFirst = 0xC00000ULL;     // 11:00 to 12:00
  const uint64_t kSecond = 0x30000000ULL;  // 14:00 to 15:00
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) CHECK(addProfileDay(panel, day, kTwoDips, 555, 300, 0) == 0);
  CHECK(addProfileDay(panel, 3, kTwoDips, 555, 300, 0) == CHANGE_SHADE_BEGAN);
  panel.told(OWED_SHADE);
  for (int day = 4; day < 18; ++day) CHECK(addProfileDay(panel, day, kHillProfile, 100, 60, 0) == 0);
  CHECK(panel.verdicts == VERDICT_SHADE && panel.shadeKept() == (kFirst | kSecond));
  CHECK(panel.shadeShoulders[0] == 305 && panel.shadeShoulders[1] == 250 && panel.shadeShoulders[2] == 0);
  char text[ATTENTION_TEXT_MAX];
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks shaded from 11:00 to 12:00 and 14:00 to 15:00 (UTC)");
  // A clear day with the first dip and not the second: what shaded the panel from 14:00 is gone,
  // and what shades it from 11:00 still holds shade, with no second email, and is all that is
  // told. The server's file keeps it so.
  ClientPanel one = panel;
  CHECK(addProfileDay(one, 18, kNotchProfile, 555, 300, 0) == 0);
  CHECK(one.verdicts == VERDICT_SHADE && one.owed == 0 && one.shadeKept() == kFirst);
  CHECK(one.shadeShoulders[0] == 305 && one.shadeShoulders[1] == 0);
  CHECK(describeAttention(one, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks shaded from 11:00 to 12:00 (UTC)");
  char line[CLIENT_LINE_MAX + 1];
  CHECK(writeClientLine("dev:860000000000002", one, line, sizeof(line)) > 0);
  char uid[CLIENT_ID_MAX + 1];
  ClientPanel read;
  memset(&read, 0x77, sizeof(read));
  CHECK(readClientLine(line, uid, sizeof(uid), &read) && samePanel(read, one) && read.shadeKept() == kFirst);
  // Days that cannot show the dip go on holding it, and a day that gives 11:00 lit ends it.
  for (int day = 19; day < 25; ++day) CHECK(addProfileDay(one, day, kHillProfile, 100, 60, 0) == 0);
  CHECK(one.verdicts == VERDICT_SHADE && one.shadeKept() == kFirst);
  CHECK(addProfileDay(one, 25, kHillProfile, 555, 353, 0) == CHANGE_SHADE_ENDED);
  CHECK(one.shadeKept() == 0 && one.shadeShoulders[0] == 0);
  // Half hours side by side are taken for one shadow's: 14:00 lit and 14:30 still dark, as when
  // what shades the panel has moved with the season, lets both go.
  ClientPanel two = panel;
  CHECK(addProfileDay(two, 18, "................0123452289876143210.............", 555, 300, 0) == 0);
  CHECK(two.verdicts == VERDICT_SHADE && two.shadeKept() == kFirst);
  // The second dip and not the first: the other way round.
  two = panel;
  CHECK(addProfileDay(two, 18, "................0123456789871143210.............", 555, 300, 0) == 0);
  CHECK(two.verdicts == VERDICT_SHADE && two.shadeKept() == kSecond);
  CHECK(describeAttention(two, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks shaded from 14:00 to 15:00 (UTC)");
  // A day that gives both lit ends it.
  two = panel;
  CHECK(addProfileDay(two, 18, kHillProfile, 555, 353, 0) == CHANGE_SHADE_ENDED);

  // Around the clock: where noon is near midnight UTC, half hours 47 and 0 are side by side. A day
  // that gives 23:30 lit, with dips at 00:00 and at 02:30, shows the shadow of 23:30 and 00:00
  // gone, and not the one of 02:30.
  Strip strip{};
  CHECK(strip.add(profileDay(0, "29876143210.............................01234567", 555, 300)));
  CHECK(shapeOf(strip.at(0)).working);
  const uint64_t kept = (1ULL << 47) | 1ULL | (1ULL << 5);
  CHECK(shadeSlotsLit(strip, kept, 400) == (1ULL << 47));
  CHECK(shadeSlotsGone(strip, kept, 400) == ((1ULL << 47) | 1ULL));
  CHECK(shadeSlotsGone(strip, kept, 600) == 0);  // 23:30 at 41.6 W: under three quarters of 60.0 W
}

// Of two shadows held, one that the days held no longer show, while the other's still bear shade
// out, stays kept beside it until a day shows it gone (verdictChange()): nothing has shown that what
// shades the panel there went. A dip that moved to the half hour next to the ones kept is the same
// shadow's, and the half hours kept move with it.
static void testTwoShadesKeptApart() {
  // Dips from 11:00 to 12:00 and from 14:00 to 15:00 UTC; then six days of clear mornings and cloud
  // from 13:30, which show the first dip and neither show the second nor give its time lit; then two
  // weeks of overcast. On day 14 the second dip has 3 days held to the first's 9, and on day 17 none.
  const char *const kTwoDips = "................0123452289871143210.............";
  const char *const kCloudFrom1330 = "................0123452289821111110.............";
  const char *const kSecondDip = "................0123456789871143210.............";
  const uint64_t kFirst = 0xC00000ULL;     // 11:00 to 12:00
  const uint64_t kSecond = 0x30000000ULL;  // 14:00 to 15:00
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) CHECK(addProfileDay(panel, day, kTwoDips, 555, 300, 0) == 0);
  CHECK(addProfileDay(panel, 3, kTwoDips, 555, 300, 0) == CHANGE_SHADE_BEGAN);
  panel.told(OWED_SHADE);
  for (int day = 4; day < 10; ++day) CHECK(addProfileDay(panel, day, kCloudFrom1330, 555, 250, 0) == 0);
  CHECK(panel.verdicts == VERDICT_SHADE && panel.shadeKept() == (kFirst | kSecond));
  CHECK(panel.shadeShoulders[0] == 305 && panel.shadeShoulders[1] == 250 && panel.shadeShoulders[2] == 0);
  // A clear day with the first dip and the second's time lit, while the first's days bear shade out:
  // what shaded the panel from 14:00 is gone, and its half hours go.
  ClientPanel lit = panel;
  CHECK(addProfileDay(lit, 10, kNotchProfile, 555, 300, 0) == 0);
  CHECK(lit.verdicts == VERDICT_SHADE && lit.shadeKept() == kFirst);
  CHECK(lit.shadeShoulders[0] == 305 && lit.shadeShoulders[1] == 0);
  // What shaded the panel from 11:00 goes while its days still show it. Once the second's days
  // have left the two weeks, a day with sun to 70 W and 11:00 at 60% of its shoulder (neither
  // dipped nor lit) leaves the first's days showing it at up to NOTCH_HOLD_PERCENT and none
  // bearing it out, so its shoulder kept stays 30.5 W. Then a clear day as bright as those that
  // showed the dip, with the second's dip, gives 11:00 and 11:30 lit at 25.0 W against its 30.5 W
  // before them: under 70% of the brighter day's 38.9 W, so the first's days hold it until they
  // leave the two weeks, with the second held beside it. An alert still owed then names both, and
  // does not say that no day since has given that time three quarters of what it gave before and
  // after it.
  ClientPanel gone = panel;
  for (int day = 10; day < 18; ++day) CHECK(addProfileDay(gone, day, kHillProfile, 100, 60, 0) == 0);
  CHECK(addProfileDay(gone, 18, "................0123453389821111110.............", 700, 300, 0) == 0);
  CHECK(shadeSlotsToKeep(gone.strip) == 0 && shadeSlotsToTell(gone.strip) == kFirst);
  CHECK(gone.shadeKept() == (kFirst | kSecond) && gone.shadeShoulders[0] == 305 && gone.shadeShoulders[1] == 250);
  CHECK(addProfileDay(gone, 19, "................0123454489871143210.............", 555, 250, 0) == 0);
  CHECK(gone.verdicts == VERDICT_SHADE && gone.shadeKept() == (kFirst | kSecond));
  CHECK(gone.shadeShoulders[0] == 305 && gone.shadeShoulders[1] == 250);
  CHECK(shadeSlotsToKeep(gone.strip) == 0 && shadeSlotsToTell(gone.strip) == kFirst);
  CHECK(shadeSlotsToTell(gone) == (kFirst | kSecond));
  CHECK(shadeSlotsLit(gone.strip, kFirst, 305) == kFirst && shadeSlotsLit(gone.strip, kSecond, 250) == 0);
  char goneAlert[VERDICT_ALERT_TEXT_MAX];
  describeVerdictAlert(gone, VERDICT_SHADE, "Silas", 0, goneAlert, sizeof(goneAlert));
  CHECK_TEXT(goneAlert,
             "Silas: the solar panel looks shaded from 11:00 to 12:00 and 14:00 to 15:00 (UTC). At that time it gave "
             "half or less of what it gave before and after on days with sun. Cloud does not keep to the clock: look "
             "for a pole, a tank, a tree or a building in the sun's path.");
  CHECK(heldWordsHold(gone, goneAlert));
  // The words name both all along, also while the first's days still show it and the second's no
  // longer do (from day 14), and so does an alert still owed then, which counts no days. Its figure
  // is the first's shoulder as those days show it, 30.525 W, rounded up, above the 30.5 W kept.
  bool both = true;
  bool named = true;
  char text[ATTENTION_TEXT_MAX];
  char alert[VERDICT_ALERT_TEXT_MAX];
  for (int day = 10; day < 24; ++day) {
    CHECK(addProfileDay(panel, day, kHillProfile, 100, 60, 0) == 0);
    both = both && panel.verdicts == VERDICT_SHADE && panel.shadeKept() == (kFirst | kSecond) &&
           panel.shadeShoulders[0] == 305 && panel.shadeShoulders[1] == 250;
    named = named && describeAttention(panel, text, sizeof(text)) &&
            strcmp(text, "the solar panel looks shaded from 11:00 to 12:00 and 14:00 to 15:00 (UTC)") == 0;
    if (day == 15) {
      CHECK(shadeSlotsToTell(panel.strip) == kFirst && shadeSlotsToTell(panel) == (kFirst | kSecond));
      describeVerdictAlert(panel, VERDICT_SHADE, "Silas", 0, alert, sizeof(alert));
      CHECK_TEXT(alert,
                 "Silas: the solar panel looks shaded from 11:00 to 12:00 and 14:00 to 15:00 (UTC). At that time it "
                 "gave half or less of what it gave before and after on days with sun. No day since on which the "
                 "battery took all the panel gave, with 30.6 W or more before and after that time, has given that "
                 "time three quarters of what it gave before and after it. Cloud does not keep to the clock: look for "
                 "a pole, a tank, a tree or a building in the sun's path.");
      CHECK(heldWordsHold(panel, alert));
    }
  }
  CHECK(both);
  CHECK(named);
  CHECK(shadeSlotsToTell(panel.strip) == 0);
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks shaded from 11:00 to 12:00 and 14:00 to 15:00 (UTC)");
  // What shaded the panel from 11:00 is gone: clear days without the first dip and with the second
  // hold shade with the second alone, and owe no second email.
  bool second = true;
  for (int day = 24; day < 30; ++day) {
    const uint16_t changes = addProfileDay(panel, day, kSecondDip, 555, 300, 0);
    second = second && changes == 0 && panel.verdicts == VERDICT_SHADE && panel.owed == 0 &&
             panel.shadeKept() == kSecond;
  }
  CHECK(second);
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks shaded from 14:00 to 15:00 (UTC)");

  // A dip that moved half an hour later, to 11:30 to 12:30, with 11:00 at 63.6% of its lower
  // shoulder (neither dipped nor lit): the half hours kept are the moved ones, and not 11:00 with
  // them, which a day that gave 11:00 lit would take back with the dip.
  panel = heldShade();
  for (int day = 18; day < 22; ++day) {
    CHECK(addProfileDay(panel, day, "................0123453229876543210.............", 555, 300, 0) == 0);
  }
  CHECK(panel.verdicts == VERDICT_SHADE && panel.shadeKept() == 0x1800000ULL);

  // Each keeps its own shoulder. Days that show the second dip and neither show the first nor give
  // its time lit (cloud until 12:30): once the first's days have left the two weeks, the second's
  // bear shade out with their own shoulder, 25.0 W, and the first's are kept beside them with
  // theirs, 30.5 W, so that a day must still give 11:00 three quarters of that.
  const char *const kCloudUntil1230 = "................1111111189871143210.............";
  ClientPanel other;
  memset(&other, 0, sizeof(other));
  for (int day = 0; day < 4; ++day) addProfileDay(other, day, kTwoDips, 555, 300, 0);
  other.told(OWED_SHADE);
  for (int day = 4; day < 10; ++day) CHECK(addProfileDay(other, day, kCloudUntil1230, 555, 250, 0) == 0);
  for (int day = 10; day < 15; ++day) CHECK(addProfileDay(other, day, kHillProfile, 100, 60, 0) == 0);
  CHECK(shadeSlotsToKeep(other.strip) == kSecond && shadeShoulderOf(other.strip, kSecond) == 250);
  CHECK(other.verdicts == VERDICT_SHADE && other.shadeKept() == (kFirst | kSecond));
  CHECK(other.shadeShoulders[0] == 305 && other.shadeShoulders[1] == 250);
  // A brighter day that bears the first dip out, 70 W at its best, while the second is kept apart:
  // the first's shoulder rises with it, and the second keeps its own.
  ClientPanel brighter;
  memset(&brighter, 0, sizeof(brighter));
  for (int day = 0; day < 4; ++day) addProfileDay(brighter, day, kTwoDips, 555, 300, 0);
  brighter.told(OWED_SHADE);
  for (int day = 4; day < 10; ++day) CHECK(addProfileDay(brighter, day, kCloudFrom1330, 555, 250, 0) == 0);
  for (int day = 10; day < 14; ++day) CHECK(addProfileDay(brighter, day, kHillProfile, 100, 60, 0) == 0);
  CHECK(addProfileDay(brighter, 14, kCloudFrom1330, 700, 320, 0) == 0);
  CHECK(shadeSlotsToKeep(brighter.strip) == kFirst && shadeShoulderOf(brighter.strip, kFirst) == 385);
  CHECK(brighter.verdicts == VERDICT_SHADE && brighter.shadeKept() == (kFirst | kSecond));
  CHECK(brighter.shadeShoulders[0] == 385 && brighter.shadeShoulders[1] == 250);
  // A day of 35.0 W with the first dip gives 14:00 at 22.8 W and 14:30 at 19.3 W, over three
  // quarters of the second's own 25.0 W and under three quarters of the first's 38.5 W: the
  // second is gone, and the first still bears shade out.
  CHECK(addProfileDay(brighter, 15, kNotchProfile, 350, 189, 0) == 0);
  CHECK(brighter.verdicts == VERDICT_SHADE && brighter.owed == 0 && brighter.shadeKept() == kFirst);
  CHECK(brighter.shadeShoulders[0] == 385 && brighter.shadeShoulders[1] == 0);

  // A clear day that half fills the first dip, to 63.6% of its shoulder, and gives the second's time
  // lit: the first's days keep shade said (the envelope there is under NOTCH_HOLD_PERCENT) and no
  // longer bear it out (it is over NOTCH_PERCENT), and the second's half hours go at once, as they
  // would beside days that bear shade out. Its alert, still owed, names the first alone, which its
  // days show.
  const char *const kFirstHalfFilled = "................0123453389875543210.............";
  ClientPanel filled;
  memset(&filled, 0, sizeof(filled));
  for (int day = 0; day < 4; ++day) addProfileDay(filled, day, kTwoDips, 555, 300, 0);
  CHECK(filled.owed == OWED_SHADE && filled.shadeKept() == (kFirst | kSecond));
  CHECK(addProfileDay(filled, 4, kFirstHalfFilled, 555, 300, 0) == 0);
  CHECK(shadeSlotsToKeep(filled.strip) == 0 && shadeSlots(filled.strip, SHADE_END_DAYS, NOTCH_HOLD_PERCENT) == kFirst);
  CHECK(shadeSlotsLit(filled.strip, kSecond, 250) == kSecond);
  CHECK(filled.verdicts == VERDICT_SHADE && filled.shadeKept() == kFirst);
  CHECK(filled.shadeShoulders[0] == 305 && filled.shadeShoulders[1] == 0);
  CHECK(shadeSlotsToTell(filled) == kFirst);
  describeVerdictAlert(filled, VERDICT_SHADE, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert,
             "Silas: the solar panel looks shaded from 11:00 to 12:00 (UTC). At that time it gave half or less of what "
             "it gave before and after, on at least 2 of the last 5 days. Cloud does not keep to the clock: look for a "
             "pole, a tank, a tree or a building in the sun's path.");

  // The runs kept apart from given half hours: a run that holds or touches one of them is the same
  // shadow's, also around the clock (half hours 47 and 0 are side by side).
  CHECK(shadeSlotsApart(kFirst | kSecond, kFirst) == kSecond);
  CHECK(shadeSlotsApart(kFirst | kSecond, 0x1800000ULL) == kSecond);  // 11:30 to 12:30 touches 11:00
  CHECK(shadeSlotsApart(kFirst, 0x6000000ULL) == kFirst);              // 12:30 to 13:30 does not
  CHECK(shadeSlotsApart(kFirst | kSecond, 0) == (kFirst | kSecond));
  CHECK(shadeSlotsApart(0, kFirst) == 0);
  const uint64_t around = (1ULL << 47) | 1ULL | (1ULL << 5);
  CHECK(shadeSlotsApart(around, 1ULL << 1) == (1ULL << 5));
  CHECK(shadeSlotsApart(around, 1ULL << 46) == (1ULL << 5));
  CHECK(shadeSlotsApart(around, 1ULL << 6) == ((1ULL << 47) | 1ULL));
}

// Each run of half hours kept has a shoulder of its own (ClientPanel::shadeShoulders): a day shows
// a shadow gone against the shoulder of that shadow's own half hours, taken when the days last
// showed it (shadeShoulderOf()), and not against the brightest of those kept beside it.
static void testEachShadowItsOwnShoulder() {
  const char *const kTwoDips = "................0123452289871143210.............";
  const char *const kDimAfternoon = "................0123456789875543210.............";
  const char *const kFirstDipDimAfternoon = "................0123452289875543210.............";
  const uint64_t kFirst = 0xC00000ULL;     // 11:00 to 12:00
  const uint64_t kSecond = 0x30000000ULL;  // 14:00 to 15:00
  // Both dips on four clear days, then two weeks of overcast: each is kept with the lower shoulder
  // of its own days, 30.5 W at 10:30 for the first and 25.0 W at 15:00 for the second.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) CHECK(addProfileDay(panel, day, kTwoDips, 555, 300, 0) == 0);
  CHECK(addProfileDay(panel, 3, kTwoDips, 555, 300, 0) == CHANGE_SHADE_BEGAN);
  panel.told(OWED_SHADE);
  for (int day = 4; day < 18; ++day) CHECK(addProfileDay(panel, day, kHillProfile, 100, 60, 0) == 0);
  CHECK(panel.verdicts == VERDICT_SHADE && panel.shadeKept() == (kFirst | kSecond));
  CHECK(panel.shadeShoulders[0] == 305 && panel.shadeShoulders[1] == 250 && panel.shadeShoulders[2] == 0);
  // Both taken away: a clear day of 38.0 W at its best, a little dimmer after 13:30, gives 11:00
  // at 24.7 W and 14:00 at 20.9 W, each over three quarters of its own shoulder (22.9 W and
  // 18.8 W), and ends shade. Against the higher shoulder alone, 14:00 would need 22.9 W, and shade
  // would stay said for a shadow that is gone.
  ClientPanel gone = panel;
  CHECK(addProfileDay(gone, 18, kDimAfternoon, 380, 230, 0) == CHANGE_SHADE_ENDED);
  CHECK(gone.verdicts == 0 && gone.shadeKept() == 0 && gone.shadeShoulders[0] == 0 && gone.shadeShoulders[1] == 0);
  CHECK(shadeSlotsLit(gone.strip, kSecond, 250) == kSecond && shadeSlotsLit(gone.strip, kSecond, 305) == 0);
  // The same day with the first dip: the second goes, and the first holds shade with its shoulder.
  ClientPanel first = panel;
  CHECK(addProfileDay(first, 18, kFirstDipDimAfternoon, 380, 210, 0) == 0);
  CHECK(first.verdicts == VERDICT_SHADE && first.owed == 0 && first.shadeKept() == kFirst);
  CHECK(first.shadeShoulders[0] == 305 && first.shadeShoulders[1] == 0);
  // Through the server's file and back each keeps its own: 305 and 250, 16 bits each.
  char line[CLIENT_LINE_MAX + 1];
  CHECK(writeClientLine("dev:860000000000003", panel, line, sizeof(line)) > 0);
  CHECK(strstr(line, ",817889280,16384305,") != nullptr);
  char uid[CLIENT_ID_MAX + 1];
  ClientPanel read;
  memset(&read, 0x77, sizeof(read));
  CHECK(readClientLine(line, uid, sizeof(uid), &read) && samePanel(read, panel));
  CHECK(addProfileDay(read, 18, kDimAfternoon, 380, 230, 0) == CHANGE_SHADE_ENDED);

  // What holds shade (shadeSlotsHeld()): each run not shown gone against its own shoulder, and no
  // run without one.
  const uint16_t kOwn[SHADE_SHOULDERS] = {305, 250};
  const uint16_t kHigher[SHADE_SHOULDERS] = {305, 305};
  const uint16_t kFirstOnly[SHADE_SHOULDERS] = {305};
  CHECK(shadeSlotsHeld(gone.strip, kFirst | kSecond, kOwn) == 0);
  CHECK(shadeSlotsHeld(gone.strip, kFirst | kSecond, kHigher) == kSecond);
  CHECK(shadeSlotsHeld(panel.strip, kFirst | kSecond, kOwn) == (kFirst | kSecond));
  CHECK(shadeSlotsHeld(panel.strip, kFirst | kSecond, kFirstOnly) == kFirst);
  CHECK(shadeSlotsHeld(panel.strip, kFirst | kSecond, nullptr) == 0);

  // The runs, in the order of the clock from midnight UTC; one across midnight comes last.
  uint64_t runs[SHADE_SHOULDERS];
  CHECK(shadeRuns(0, runs) == 0 && runs[0] == 0 && runs[1] == 0 && runs[2] == 0);
  CHECK(shadeRuns(kSecond | kFirst, runs) == 2 && runs[0] == kFirst && runs[1] == kSecond && runs[2] == 0);
  const uint64_t around = (1ULL << 47) | 1ULL | (1ULL << 5);
  CHECK(shadeRuns(around, runs) == 2 && runs[0] == (1ULL << 5) && runs[1] == ((1ULL << 47) | 1ULL));
  const uint64_t all = (1ULL << SLOTS) - 1ULL;
  CHECK(shadeRuns(all, runs) == 1 && runs[0] == all && runs[1] == 0);
  // Runs past the third go with it, and share its shoulder.
  CHECK(shadeRuns((1ULL << 2) | (1ULL << 6) | (3ULL << 10) | (1ULL << 20), runs) == 3 && runs[0] == (1ULL << 2) &&
        runs[1] == (1ULL << 6) && runs[2] == ((3ULL << 10) | (1ULL << 20)));
  // Four dips, at 09:30, 11:00, 13:00 and 14:30 UTC, the first and the last by shoulders of
  // 25.0 W, the other two by 47.2 W: the fourth is kept with the third's.
  const char *const kFourDips = "................02416839993861420...............";
  ClientPanel four;
  memset(&four, 0, sizeof(four));
  for (int day = 0; day < 3; ++day) CHECK(addProfileDay(four, day, kFourDips, 555, 300, 0) == 0);
  CHECK(addProfileDay(four, 3, kFourDips, 555, 300, 0) == CHANGE_SHADE_BEGAN);
  CHECK(four.shadeKept() == ((1ULL << 19) | (1ULL << 22) | (1ULL << 26) | (1ULL << 29)));
  CHECK(four.shadeShoulders[0] == 250 && four.shadeShoulders[1] == 472 && four.shadeShoulders[2] == 472);

  // A dip that moved with the season, to the half hours next to those kept, is the same shadow's,
  // and takes the shoulder of the days held now at its half hours (shadeShoulderOf()): 22.0 W, set
  // by the days of 40.0 W that show it, where the clear days of 55.5 W that first showed it gave
  // 30.5 W.
  panel = heldShade();
  for (int day = 18; day < 22; ++day) {
    CHECK(addProfileDay(panel, day, "................0123453229876543210.............", 400, 216, 0) == 0);
  }
  CHECK(panel.verdicts == VERDICT_SHADE && panel.shadeKept() == 0x1800000ULL);
  CHECK(panel.shadeShoulders[0] == 220 && panel.shadeShoulders[1] == 0);
}

// Shade said with no half hours kept (ClientPanel::verdictChange()). What shaded the panel from
// 11:00 bore shade out and was kept. A dip from 14:00 shows on two days and keeps shade said, but
// never bears it out: days that half fill it hold the envelope there over NOTCH_PERCENT, and under
// NOTCH_HOLD_PERCENT. A day that shows the first shadow gone takes it back, and nothing is left
// kept. The dip's two days then hold shade by themselves: the words name the dip, the server's
// file keeps the panel as it is, and shade ends once those days leave the two weeks.
static void testShadeHeldByItsDaysAlone() {
  // 11:00 to 12:00 dipped, and 14:00 to 15:00 half filled: 5 of the 9 of its lower shoulder
  // (55.6%). Then both dipped. Then 11:00 lit, and 14:00 half filled again.
  const char *const kFirstDipSecondHalf = "................0123452289872243210.............";
  const char *const kTwoDips = "................0123452289871143210.............";
  const char *const kSecondHalf = "................0123456789872243210.............";
  const uint64_t kFirst = 0xC00000ULL;     // 11:00 to 12:00
  const uint64_t kSecond = 0x30000000ULL;  // 14:00 to 15:00
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) CHECK(addProfileDay(panel, day, kFirstDipSecondHalf, 555, 300, 0) == 0);
  CHECK(addProfileDay(panel, 3, kFirstDipSecondHalf, 555, 300, 0) == CHANGE_SHADE_BEGAN);
  CHECK(panel.shadeKept() == kFirst && panel.shadeShoulders[0] == 305);
  CHECK(panel.alertAt(alertKind(OWED_SHADE)) == dayEnd(3));
  // Two clear days with both dips: the first still bears shade out, and is all that is kept. The
  // second's two days show it at up to NOTCH_HOLD_PERCENT, and not at NOTCH_PERCENT.
  for (int day = 4; day < 6; ++day) CHECK(addProfileDay(panel, day, kTwoDips, 555, 300, 0) == 0);
  CHECK(shadeSlotsToKeep(panel.strip) == kFirst && panel.shadeKept() == kFirst);
  CHECK(shadeSlots(panel.strip, SHADE_END_DAYS, NOTCH_HOLD_PERCENT) == (kFirst | kSecond));
  // A clear day that gives 11:00 lit and half fills 14:00: what shaded the panel from 11:00 is
  // gone, and no half hour bears shade out. The second's two days still show it, and hold shade
  // with nothing kept: no end, and no second email.
  CHECK(addProfileDay(panel, 6, kSecondHalf, 555, 300, 0) == 0);
  CHECK(panel.verdicts == VERDICT_SHADE && panel.owed == OWED_SHADE && panel.shadeKept() == 0);
  CHECK(panel.shadeShoulders[0] == 0 && panel.shadeShoulders[1] == 0 && panel.shadeShoulders[2] == 0);
  CHECK(shadeSlotsToKeep(panel.strip) == 0 && shadeSlots(panel.strip, SHADE_END_DAYS, NOTCH_HOLD_PERCENT) == kSecond);
  CHECK(shadeSlotsToTell(panel) == kSecond);
  // The words name the dip that the days show, on the site page and in the daily email, ...
  char text[ATTENTION_TEXT_MAX];
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks shaded from 14:00 to 15:00 (UTC)");
  statusText(panel, text, sizeof(text));
  CHECK(strstr(text, "\"txt\":\"the solar panel looks shaded from 14:00 to 15:00 (UTC)\"") != nullptr);
  // ... and so does the alert, still owed, with the days that show it.
  char alert[VERDICT_ALERT_TEXT_MAX];
  describeVerdictAlert(panel, VERDICT_SHADE, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert,
             "Silas: the solar panel looks shaded from 14:00 to 15:00 (UTC). At that time it gave half or less of what "
             "it gave before and after, on at least 2 of the last 7 days. Cloud does not keep to the clock: look for a "
             "pole, a tank, a tree or a building in the sun's path.");
  // The server's file keeps it so: shade said, with the day that began it, and no half hours kept
  // and no shoulder. readClient() takes the line back, as it takes the array alone.
  char line[CLIENT_LINE_MAX + 1];
  CHECK(writeClientLine("dev:860000000000004", panel, line, sizeof(line)) > 0);
  char head[96];
  snprintf(head, sizeof(head), "\"pd\":[2,0,0,%lu,%u,0,%u,0,0,0,0,0,0,0,0,0,%lu,0,0,0,", (unsigned long)dayEnd(6),
           (unsigned)OWED_SHADE, (unsigned)VERDICT_SHADE, (unsigned long)dayEnd(3));
  CHECK(strstr(line, head) != nullptr);
  char uid[CLIENT_ID_MAX + 1];
  ClientPanel read;
  memset(&read, 0x77, sizeof(read));
  CHECK(readClientLine(line, uid, sizeof(uid), &read) && samePanel(read, panel));
  CHECK_TEXT(uid, "dev:860000000000004");
  char json[CLIENT_JSON_MAX];
  clientText(panel, json, sizeof(json));
  ClientPanel array;
  memset(&array, 0x77, sizeof(array));
  CHECK(readClientText(json, &array) && samePanel(array, panel));
  // Overcast days, which cannot show the dip, go on holding it, in memory and as read back from
  // the file, with the words as they were, while both of its days are held: to day 17, when the
  // first of them, day 4, is the oldest day held. With day 18 it leaves the two weeks, and shade
  // ends: one day is left that shows the dip, and nothing is kept.
  bool held = true;
  for (int day = 7; day < 18; ++day) {
    const uint16_t changes = addProfileDay(panel, day, kHillProfile, 100, 60, 0);
    held = held && changes == 0 && addProfileDay(read, day, kHillProfile, 100, 60, 0) == 0 &&
           panel.verdicts == VERDICT_SHADE && panel.shadeKept() == 0 && samePanel(read, panel) &&
           describeAttention(panel, text, sizeof(text)) &&
           strcmp(text, "the solar panel looks shaded from 14:00 to 15:00 (UTC)") == 0;
  }
  CHECK(held);
  CHECK(panel.strip.size() == STRIP_DAYS && panel.strip.at(0).end == dayEnd(4));
  CHECK(shadeSlots(panel.strip, SHADE_END_DAYS, NOTCH_HOLD_PERCENT) == kSecond);
  CHECK(addProfileDay(panel, 18, kHillProfile, 100, 60, 0) == CHANGE_SHADE_ENDED);
  CHECK(panel.verdicts == 0 && panel.owed == 0 && panel.shadeKept() == 0 && panel.strip.at(0).end == dayEnd(5));
  CHECK(panel.alertAt(alertKind(OWED_SHADE)) == 0);
  CHECK(shadeSlots(panel.strip, 1, NOTCH_HOLD_PERCENT) == kSecond);
  CHECK(addProfileDay(read, 18, kHillProfile, 100, 60, 0) == CHANGE_SHADE_ENDED && samePanel(read, panel));
}

// "[head,day]" of version 2, with what is left out (null) as a line has it that is read.
static bool readHeadAndDay(const char *head, const char *day, ClientPanel *panel) {
  char json[512];
  snprintf(json, sizeof(json), "[%s,%s]", head != nullptr ? head : "2,0,0,1796371260,0,0,0,70,0,0,0,0,0,0,0,0,0,0,0,0",
           day != nullptr ? day
                          : "1796371200,1440,600,192,549,555,300,"
                            "\"................0123456789876543210.............\",0");
  memset(panel, 0x77, sizeof(*panel));
  return readClientText(json, panel);
}

static void testClientFileVersions() {
  // Version 2: what the profiles say, the label, the battery's figures and the half hours that
  // hold shade in the head, and for each day its best half hour, its energy, its profile and its
  // use.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  char cut[SLOTS + 1];
  panel.strip.add(markOf(dayEnd(0), 1440, 600));
  panel.strip.add(profileDay(1, kNotchProfile, 555, 300));
  panel.strip.add(profileDay(2, makeProfile(cut, '-', 20, "5678999876543210"), 181, 75));
  panel.saidAt = dayEnd(2);
  panel.verdicts = VERDICT_SMALL | VERDICT_SHADE;
  panel.verdictAt[alertKind(OWED_SMALL) - 1] = dayEnd(1);  // each with the day that began it
  panel.verdictAt[alertKind(OWED_SHADE) - 1] = dayEnd(2);
  panel.owed = OWED_SHADE;
  panel.labelW = 70;
  const uint16_t kShoulder[SHADE_SHOULDERS] = {527};
  panel.keepShade((1ULL << 22) | (1ULL << 23), kShoulder);
  char text[CLIENT_JSON_MAX + 1];
  clientText(panel, text, sizeof(text));
  CHECK_TEXT(text, "[2,0,0,1796544000,8,0,6,70,0,0,0,0,12582912,527,0,1796457600,1796544000,0,0,0,"
                   "1796371200,1440,600,192,549,0,0,\"\",0,"
                   "1796457600,1440,600,192,549,555,300,\"................0123452289876543210.............\",0,"
                   "1796544000,1440,600,192,549,181,75,\"--------------------5678999876543210------------\",0]");
  ClientPanel read;
  memset(&read, 0x77, sizeof(read));
  CHECK(readClientText(text, &read));
  CHECK(samePanel(read, panel));
  CHECK(read.verdicts == (VERDICT_SMALL | VERDICT_SHADE) && read.owed == OWED_SHADE && read.labelW == 70);
  CHECK(read.alertAt(alertKind(OWED_SMALL)) == dayEnd(1) && read.alertAt(alertKind(OWED_SHADE)) == dayEnd(2));
  CHECK(read.shadeKept() == ((1ULL << 22) | (1ULL << 23)) && read.shadeShoulders[0] == 527);
  // Each day has its own profile back: the texts are copied into the document one by one.
  char prof[SLOTS + 1];
  profileText(read.strip.at(0), prof);
  CHECK_TEXT(prof, "");
  profileText(read.strip.at(1), prof);
  CHECK_TEXT(prof, kNotchProfile);
  profileText(read.strip.at(2), prof);
  CHECK_TEXT(prof, cut);
  CHECK(read.strip.at(1).peakWTenths == 555 && read.strip.at(1).wattHours == 300 && read.strip.at(2).wattHours == 75);

  // Version 1, which the firmware before the profiles wrote: read, with nothing said by the
  // profiles, no label, and days without a profile.
  CHECK(readClientText("[1,829,0,1796371260,1,1796371200,1796284800,1440,829,192,549,1796371200,1440,266,203,121]",
                       &read));
  CHECK(read.verdicts == 0 && read.labelW == 0 && read.owed == OWED_DROP && read.usualSunMin == 829);
  CHECK(read.dropAt == 1796371200UL && read.alertAt(0) == 1796371200UL);
  CHECK(read.strip.size() == 2 && read.status() == STATUS_DROPPING);
  for (uint8_t i = 0; i < read.strip.size(); ++i) {
    CHECK(!hasProfile(read.strip.at(i)) && read.strip.at(i).peakWTenths == 0 && read.strip.at(i).wattHours == 0);
  }
  // Written again it is version 2.
  clientText(read, text, sizeof(text));
  CHECK_TEXT(text, "[2,829,0,1796371260,1,1796371200,0,0,0,0,0,0,0,0,0,0,0,0,0,0,"
                   "1796284800,1440,829,192,549,0,0,\"\",0,"
                   "1796371200,1440,266,203,121,0,0,\"\",0]");
  // The numbers of one version are not a line of the other.
  CHECK(!readClientText("[2,829,0,1796371260,1,1796371200,1796284800,1440,829,192,549,1796371200,1440,266,203,121]",
                        &read));
  CHECK(!readClientText("[1,0,0,1796371260,0,0,0,70,0,0,0,0,0,0,0,0,0,0,0,0,1796371200,1440,600,192,549,555,300,"
                        "\"................0123456789876543210.............\",0]",
                        &read));
  CHECK(!readClientText("[3,0,0,1796371260,0,0,0,70,0,0,0,0,0,0,0,0,0,0,0,0]", &read));
  // A rise of the rated power is of days held: none without one.
  CHECK(readClientText("[2,0,0,1796371260,0,0,0,70,0,0,0,0,0,0,0,0,0,0,0,0]", &read) && read.raisedAt == 0);
  CHECK(!readClientText("[2,0,0,1796371260,0,0,0,70,0,0,0,1,0,0,0,0,0,0,0,0]", &read));

  // The head of version 2.
  CHECK(readHeadAndDay(nullptr, nullptr, &read));
  CHECK(read.strip.size() == 1 && read.labelW == 70 && read.verdicts == 0 && profiled(*read.strip.newest()));
  const char *const kHeads[] = {
      "2,0,0,1796371260,2,0,1,70,0,0,0,0,0,0,1796371200,0,0,0,0,0",   // weak, and its alert owed
      "2,0,0,1796371260,4,0,2,70,0,0,0,0,0,0,0,1796371200,0,0,0,0",   // too small
      "2,0,0,1796371260,8,0,4,0,0,0,0,0,0,0,0,0,1796371200,0,0,0",    // shade needs no label
      "2,0,0,1796371260,10,0,5,70,0,0,0,0,0,0,1796371200,0,1796371200,0,0,0",  // weak and shade
      "2,0,0,1796371260,12,0,6,70,0,0,0,0,0,0,0,1796371200,1796371200,0,0,0",  // too small and shade
      "2,829,0,1796371260,13,1796371200,6,70,0,0,0,0,0,0,0,1796371200,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,6,65535,0,0,0,0,0,0,0,1796371200,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,2,0,1,70,0,0,0,0,0,0,4294967295,0,0,0,0,0",  // weak, of a day as late as a time goes
      "2,0,0,1796371260,0,0,0,70,0,0,0,1796371200,0,0,0,0,0,0,0,0",          // the rated power raised as the day ended
      "2,0,0,1796371260,0,0,0,140,0,0,0,1,0,0,0,0,0,0,0,0",                  // ... or long before it
      // Shade held by two half hours, and by all 48 at the highest shoulder.
      "2,0,0,1796371260,8,0,4,0,0,0,0,0,12582912,527,0,0,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,281474976710655,62258,0,0,1796371200,0,0,0",
      // Two runs, from 11:00 and from 14:00, with 30.5 W and 25.0 W: 16 bits each, the first lowest.
      "2,0,0,1796371260,8,0,4,0,0,0,0,0,817889280,16384305,0,0,1796371200,0,0,0",
      // Three, each at the highest shoulder; four, the third and fourth with the third's.
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,140737488355317,267400154116914,0,0,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,1049668,12885032961,0,0,1796371200,0,0,0",
  };
  for (size_t i = 0; i < sizeof(kHeads) / sizeof(kHeads[0]); ++i) {
    const bool taken = readHeadAndDay(kHeads[i], nullptr, &read);
    CHECK(taken);
    if (!taken) {
      printf("  not taken: %s\n", kHeads[i]);
    }
  }
  const char *const kBadHeads[] = {
      // What the profiles say: a number, of the bits this version knows.
      "2,0,0,1796371260,0,0,128,70,0,0,0,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,255,70,0,0,0,0,0,0,1796371200,1796371200,1796371200,1796371200,1796371200,1796371200",
      "2,0,0,1796371260,0,0,-1,70,0,0,0,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,1.5,70,0,0,0,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,\"1\",70,0,0,0,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,256,70,0,0,0,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,null,70,0,0,0,0,0,0,0,0,0,0,0,0",
      // The label: watts, up to 65535.
      "2,0,0,1796371260,0,0,0,-1,0,0,0,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,65536,0,0,0,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70.5,0,0,0,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,\"70\",0,0,0,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,null,0,0,0,0,0,0,0,0,0,0,0,0",
      // An alert is owed only for what is said, and only the alerts this version knows.
      "2,0,0,1796371260,128,0,0,70,0,0,0,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,2,0,0,70,0,0,0,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,2,0,2,70,0,0,0,0,0,0,0,1796371200,0,0,0,0",
      "2,0,0,1796371260,4,0,1,70,0,0,0,0,0,0,1796371200,0,0,0,0,0",
      "2,0,0,1796371260,4,0,4,70,0,0,0,0,0,0,0,0,1796371200,0,0,0",
      "2,0,0,1796371260,8,0,2,70,0,0,0,0,0,0,0,1796371200,0,0,0,0",
      "2,0,0,1796371260,14,0,6,70,0,0,0,0,0,0,0,1796371200,1796371200,0,0,0",
      "2,0,0,1796371260,1,0,6,70,0,0,0,0,0,0,0,1796371200,1796371200,0,0,0",
      // Weak and too small are said against a label, and never both.
      "2,0,0,1796371260,0,0,1,0,0,0,0,0,0,0,1796371200,0,0,0,0,0",
      "2,0,0,1796371260,0,0,2,0,0,0,0,0,0,0,0,1796371200,0,0,0,0",
      "2,0,0,1796371260,0,0,5,0,0,0,0,0,0,0,1796371200,0,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,6,0,0,0,0,0,0,0,0,1796371200,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,3,70,0,0,0,0,0,0,1796371200,1796371200,0,0,0,0",
      "2,0,0,1796371260,0,0,7,70,0,0,0,0,0,0,1796371200,1796371200,1796371200,0,0,0",
      // When the rated power last rose: a time, of a day held (verdictChange()).
      "2,0,0,1796371260,0,0,0,70,0,0,0,1796371201,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,0,0,0,-1,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,0,0,0,4294967296,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,0,0,0,1.5,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,0,0,0,\"0\",0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,0,0,0,null,0,0,0,0,0,0,0,0",
      // The half hours that hold shade: a whole number of a day's 48 bits, with a shoulder for each
      // run of them up to the third (shadeRuns()), in tenths of a watt up to SHADE_SHOULDER_MAX, and
      // all only while shade is said (verdictChange()).
      "2,0,0,1796371260,0,0,0,0,0,0,0,0,12582912,527,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,2,70,0,0,0,0,12582912,527,0,1796371200,0,0,0,0",
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,12582912,0,0,0,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,0,527,0,0,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,281474976710656,527,0,0,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,18446744073709551615,527,0,0,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,18446744073709551616,527,0,0,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,-1,527,0,0,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,1.5,527,0,0,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,\"12582912\",527,0,0,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,null,527,0,0,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,12582912,65536,0,0,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,12582912,-1,0,0,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,12582912,null,0,0,1796371200,0,0,0",
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,12582912,62259,0,0,1796371200,0,0,0",            // over the highest
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,281474976710655,65535,0,0,1796371200,0,0,0",     // ... as all 48 at 65535
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,817889280,305,0,0,1796371200,0,0,0",             // a run without its shoulder
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,817889280,16384000,0,0,1796371200,0,0,0",        // ... the first
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,12582912,16384305,0,0,1796371200,0,0,0",         // a shoulder without its run
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,12582912,281474976710656,0,0,1796371200,0,0,0",  // past three shoulders
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,12582912,1.5,0,0,1796371200,0,0,0",
      // The third over the highest.
      "2,0,0,1796371260,0,0,4,0,0,0,0,0,140737488355317,267404449084210,0,0,1796371200,0,0,0",
      // The day that began what an alert tells of: one while it is said, in its own place, and none
      // otherwise (dropChange(), verdictStep()), a time.
      "2,0,0,1796371260,8,0,4,0,0,0,0,0,12582912,527,0,0,0,0,0,0",
      "2,0,0,1796371260,2,0,1,70,0,0,0,0,0,0,0,1796371200,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,0,0,0,0,0,0,1796371200,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,0,0,0,0,0,0,0,0,0,0,0,1796371200",
      "2,829,0,1796371260,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,1796371200,0,0,0,0,0,0,0,0,0,0,0,0,0,0",
      "2,829,0,1796371260,1,-1,0,0,0,0,0,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,2,0,1,70,0,0,0,0,0,0,-1,0,0,0,0,0",
      "2,0,0,1796371260,2,0,1,70,0,0,0,0,0,0,4294967296,0,0,0,0,0",
      "2,0,0,1796371260,2,0,1,70,0,0,0,0,0,0,1796371200.5,0,0,0,0,0",
      "2,0,0,1796371260,2,0,1,70,0,0,0,0,0,0,\"1796371200\",0,0,0,0,0",
      "2,0,0,1796371260,2,0,1,70,0,0,0,0,0,0,null,0,0,0,0,0",
      // A number short, and one too many.
      "2,0,0,1796371260,0,0,0,70,0,0,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,0,0,0,0,0,0,0,0,0,0,0,0,0",
      "3,0,0,1796371260,0,0,0,70,0,0,0,0,0,0,0,0,0,0,0,0",
  };
  for (size_t i = 0; i < sizeof(kBadHeads) / sizeof(kBadHeads[0]); ++i) {
    const bool taken = readHeadAndDay(kBadHeads[i], nullptr, &read);
    CHECK(!taken);
    if (taken) {
      printf("  taken: %s\n", kBadHeads[i]);
    }
    CHECK(empty(read) && read.verdicts == 0 && read.owed == 0 && read.labelW == 0 && read.shadeKept() == 0);
    for (uint8_t k = 0; k < SHADE_SHOULDERS; ++k) {
      CHECK(read.shadeShoulders[k] == 0);
    }
  }

  // A day of version 2.
  const char *const kDays[] = {
      "1796371200,1440,600,192,549,0,0,\"\",0",
      "1796371200,1440,600,192,549,0,9,\"................................................\",0",
      "1796371200,1440,600,192,549,0,0,\"--------------------0000000000------------------\",0",
      "1796371200,1440,600,192,549,65535,65535,\"................0123456789876543210.............\",0",
      "1796371200,1440,600,192,549,1,0,\"9-----------------------------------------------\",0",
  };
  for (size_t i = 0; i < sizeof(kDays) / sizeof(kDays[0]); ++i) {
    const bool taken = readHeadAndDay(nullptr, kDays[i], &read);
    CHECK(taken);
    if (!taken) {
      printf("  not taken: %s\n", kDays[i]);
    }
  }
  const char *const kBadDays[] = {
      // Its nine values.
      "1796371200,1440,600,192,549,555,300,\"................0123456789876543210.............\"",
      "1796371200,1440,600,192,549,555,300,\"................0123456789876543210.............\",0,0",
      // The profile: a text, and one that is a profile.
      "1796371200,1440,600,192,549,555,300,48,0",
      "1796371200,1440,600,192,549,555,300,null,0",
      "1796371200,1440,600,192,549,555,300,[\"................0123456789876543210.............\"],0",
      "1796371200,1440,600,192,549,555,300,\"...............0123456789876543210.............\",0",
      "1796371200,1440,600,192,549,555,300,\".................0123456789876543210.............\",0",
      "1796371200,1440,600,192,549,555,300,\"................0123456789x76543210.............\",0",
      "1796371200,1440,600,192,549,555,300,\"------------------------------------------------\",0",
      "1796371200,1440,600,192,549,0,0,\"------------------------------------------------\",0",
      // A best half hour goes with a half hour of sun, and both figures with a profile.
      "1796371200,1440,600,192,549,1,300,\"................................................\",0",
      "1796371200,1440,600,192,549,1,0,\"\",0",
      "1796371200,1440,600,192,549,0,1,\"\",0",
      // The two figures: whole numbers up to 65535.
      "1796371200,1440,600,192,549,-1,300,\"................0123456789876543210.............\",0",
      "1796371200,1440,600,192,549,65536,300,\"................0123456789876543210.............\",0",
      "1796371200,1440,600,192,549,55.5,300,\"................0123456789876543210.............\",0",
      "1796371200,1440,600,192,549,\"555\",300,\"................0123456789876543210.............\",0",
      "1796371200,1440,600,192,549,555,-1,\"................0123456789876543210.............\",0",
      "1796371200,1440,600,192,549,555,65536,\"................0123456789876543210.............\",0",
      "1796371200,1440,600,192,549,555,300.5,\"................0123456789876543210.............\",0",
      "1796371200,1440,600,192,549,555,null,\"................0123456789876543210.............\",0",
      // What a day of version 1 is refused for is refused here too.
      "0,1440,600,192,549,555,300,\"................0123456789876543210.............\",0",
      "1796371200,1440,1441,192,549,555,300,\"................0123456789876543210.............\",0",
      "1796371200,1440,600,2001,549,555,300,\"................0123456789876543210.............\",0",
      "1796371200,1440,600,192,70000,555,300,\"................0123456789876543210.............\",0",
  };
  for (size_t i = 0; i < sizeof(kBadDays) / sizeof(kBadDays[0]); ++i) {
    const bool taken = readHeadAndDay(nullptr, kBadDays[i], &read);
    CHECK(!taken);
    if (taken) {
      printf("  taken: %s\n", kBadDays[i]);
    }
    CHECK(empty(read) && read.labelW == 0);
  }
  // Fourteen days are read, fifteen are one too many; and they come the oldest first.
  for (int days = 14; days <= 15; ++days) {
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();
    arr.add(2);
    for (int i = 0; i < 19; ++i) arr.add(0);
    for (int day = 0; day < days; ++day) {
      arr.add(dayEnd(day));
      arr.add(1440);
      arr.add(600);
      arr.add(190);
      arr.add(500);
      arr.add(555);
      arr.add(300);
      arr.add(kHillProfile);
      arr.add(0);
    }
    CHECK(readClient(doc.as<JsonArrayConst>(), &read) == (days == 14));
    CHECK(read.strip.size() == (days == 14 ? 14 : 0));
  }
  CHECK(!readClientText("[2,0,0,1796371260,0,0,0,70,0,0,0,0,0,0,0,0,0,0,0,0,"
                        "1796457600,1440,600,192,549,0,0,\"\",0,1796371200,1440,600,192,549,0,0,\"\",0]",
                        &read));
  CHECK(!readClientText("[2,0,0,1796371260,0,0,0,70,0,0,0,0,0,0,0,0,0,0,0,0,"
                        "1796371200,1440,600,192,549,0,0,\"\",0,1796371200,1440,600,192,549,0,0,\"\",0]",
                        &read));
}

// ---------------------------------------------------------------------------------------------
// The server's site page: the status with what the profiles say
// ---------------------------------------------------------------------------------------------

// Writes a status from a panel that is gone when it returns.
static void statusOfLocalPanel(JsonObject out) {
  const ClientPanel panel = panelAfter(*fortnightNamed("shade 13:00 to 15:30, hungry, mixed winter"));
  CHECK(writeStatus(panel, out, -360));
}

static void testStatusWithVerdicts() {
  char text[640];
  // Too small and shaded: the status of the first, both in "vd", and the words.
  const ClientPanel both = panelAfter(*fortnightNamed("shade 10:30 to 11:45, hungry, clear winter"));
  statusText(both, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"small\",\"at\":1797138000,\"day\":1797138000,\"sun\":600,\"v\":19.2,\"w\":54.9,\"usual\":600,\"vd\":6,"
                   "\"txt\":\"the solar panel looks too small for this site: the battery took all it gave on 7 days of "
                   "the last week; it looks shaded from 10:30 to 11:30 (UTC)\",\"pk\":54.8,\"lbl\":70}");
  // The shaded hours on the server's clock.
  JsonDocument doc;
  CHECK(writeStatus(both, doc.to<JsonObject>(), -360));
  CHECK_TEXT(doc["txt"].as<const char *>(),
             "the solar panel looks too small for this site: the battery took all it gave on 7 days of the last week; "
             "it looks shaded from 04:30 to 05:30 (server time)");
  // Weak, and shade without a label.
  const ClientPanel weak = panelAfter(*fortnightNamed("weak panel (30%), load 0.5 A, clear winter"));
  statusText(weak, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"weak\",\"at\":1797138000,\"day\":1797138000,\"sun\":600,\"v\":19.2,\"w\":54.9,\"usual\":600,\"vd\":1,"
                   "\"txt\":\"the solar panel looks weak: its best half hour in 14 days gave 18.0 W, under half its "
                   "rated 70 W\",\"pk\":18,\"lbl\":70}");
  const ClientPanel noLabel = panelAfter(*fortnightNamed("no label set: weak panel, shade 13:00 to 15:30"));
  statusText(noLabel, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"shade\",\"at\":1797138000,\"day\":1797138000,\"sun\":600,\"v\":19.2,\"w\":54.9,\"usual\":600,\"vd\":4,"
                   "\"txt\":\"the solar panel looks shaded from 13:00 to 15:30 (UTC)\",\"pk\":18}");
  // Nothing said: the label all the same, for the page to show, and the best half hour when a
  // working day gave it. Here none did: the battery was full by mid-morning on each, and their best
  // of 27.7 W is the full battery's, not the panel's.
  const ClientPanel healthy = panelAfter(*fortnightNamed("healthy, light load, clear winter"));
  CHECK(readDays(healthy.strip, 70).bestWTenths == 277);
  for (uint8_t i = 0; i < healthy.strip.size(); ++i) {
    CHECK(!shapeOf(healthy.strip.at(i)).working);
  }
  statusText(healthy, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"ok\",\"at\":1797138000,\"day\":1797138000,\"sun\":600,\"v\":19.2,\"w\":54.9,\"usual\":600,\"lbl\":70}");
  // Days without a profile: no best half hour.
  ClientPanel plain;
  memset(&plain, 0, sizeof(plain));
  uint16_t changes = 0;
  plain.addDay(markOf(dayEnd(0), 1440, 600), 0, &changes, labelOnly(70));
  statusText(plain, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"ok\",\"at\":1796371200,\"day\":1796371200,\"sun\":600,\"v\":19.2,\"w\":54.9,\"lbl\":70}");
  // With the alarm on, the status is the alarm's and the profiles' words are there still.
  ClientPanel alarm = both;
  alarm.say(1797138060UL, 27);
  statusText(alarm, text, sizeof(text));
  CHECK(strncmp(text,
                "{\"st\":\"noSun\",\"at\":1797138060,\"h\":27,\"day\":1797138000,\"sun\":600,\"v\":19.2,\"w\":54.9,"
                "\"usual\":600,\"vd\":6,\"txt\":\"the solar panel looks too small",
                139) == 0);

  // The longest status there is.
  ClientPanel wide = crowdedPanel(kThreeDips, 13107);
  wide.usualSunMin = 1440;
  wide.say(4294967295UL, 65535);
  JsonDocument wideDoc;
  CHECK(writeStatus(wide, wideDoc.to<JsonObject>(), -360));
  CHECK(!wideDoc.overflowed());
  CHECK(measureJson(wideDoc) == 327);
  // The words are copied into the document: they are a local array of writeStatus().
  JsonDocument local;
  statusOfLocalPanel(local.to<JsonObject>());
  scribbleOnTheStack();
  CHECK_TEXT(local["txt"].as<const char *>(), "the solar panel looks shaded from 07:00 to 09:30 (server time)");
}

// ---------------------------------------------------------------------------------------------
// From the client's polls to what the server says of the panel
// ---------------------------------------------------------------------------------------------

// A site with a clock: the client's watch, its daily report at 05:00 UTC, and the server's days.
struct ProfileSite {
  ClockRig rig;
  ClientPanel panel;
  uint16_t label;
  float scale;        // of the panel's power: 1 for a healthy one
  bool hungry;        // the battery takes all the panel gives, all day
  bool shaded;        // an obstruction from 11:00 to 12:00 UTC
  uint16_t lastChanges;
  char lastProfile[SLOTS + 1];

  ProfileSite(uint16_t labelW, float powerScale, bool takesAll, bool obstruction)
      : rig(kMidnight + 5 * kHourSec), label(labelW), scale(powerScale), hungry(takesAll), shaded(obstruction),
        lastChanges(0) {
    memset(&panel, 0, sizeof(panel));
    lastProfile[0] = '\0';
    rig.start(kNight);
  }

  // What the controller reads at `minute` of the UTC day: sun from 07:00 to 17:00, the charge
  // current a hill of up to 4 A, or, with a battery that fills, 0.5 A from 09:30 on.
  Sample at(uint32_t minute) const {
    if (minute < 420 || minute >= 1020) {
      return kNight;
    }
    float amps = 4.0f * scale * (float)sin(3.14159265 * ((double)minute - 420.0) / 600.0);
    if (shaded && minute >= 660 && minute < 720) {
      amps *= 0.15f;
    }
    if (!hungry && minute >= 570 && amps > 0.5f) {
      amps = 0.5f;
    }
    return sampleOf(13.0f, 17.5f, amps);
  }

  // A day of polls a minute apart from 05:00 UTC, then the daily report and the server's reading.
  void day() {
    for (uint32_t i = 0; i < 1440; ++i) {
      const uint32_t minute = ((rig.epoch - kMidnight) / 60U) % 1440U;
      rig.after(60, at(minute));
    }
    report();
  }

  void report() {
    JsonDocument note;
    JsonObject out = note["solar"]["panel"].to<JsonObject>();
    writeDay(rig.watch.today(), rig.watch.alert(), rig.watch.darkSec(), out);
    writeProfile(rig.watch.slots(), out);
    rig.watch.finishDay(rig.nowMs);
    // Through text, as it goes through Notehub.
    char wire[384];
    const size_t length = serializeJson(note, wire, sizeof(wire));
    CHECK(length > 0 && length < sizeof(wire));
    JsonDocument received;
    CHECK(deserializeJson(received, wire) == DeserializationError::Ok);
    DayMark mark;
    uint16_t darkHours = 0;
    CHECK(readDay(received["solar"]["panel"].as<JsonObjectConst>(), rig.epoch, &mark, &darkHours));
    profileText(mark, lastProfile);
    CHECK(panel.addDay(mark, darkHours, &lastChanges, labelOnly(label)));
  }

  // The client restarts: its watch comes back from the flash copy, `offSec` later.
  void restart(uint32_t offSec) {
    char text[STATE_JSON_MAX + 1];
    stateText(rig.watch, text, sizeof(text));
    Watch fresh;
    CHECK(readStateText(text, &fresh));
    rig.watch = fresh;
    rig.nowMs = 3000UL;
    rig.epoch += offSec;
    rig.start(at(((rig.epoch - kMidnight) / 60U) % 1440U));
  }
};

static void testProfilesEndToEnd() {
  char text[ATTENTION_TEXT_MAX];
  // A healthy 52 W of a 70 W label, on a site whose battery never fills: too small on the fifth day.
  ProfileSite small(70, 1.0f, true, false);
  for (int day = 1; day <= 4; ++day) {
    small.day();
    CHECK(small.lastChanges == 0);
  }
  CHECK_TEXT(small.lastProfile, "..............02356789999998765320..............");
  CHECK(small.panel.strip.newest()->peakWTenths == 518 && small.panel.strip.newest()->wattHours == 331);
  CHECK(isShape(shapeOf(*small.panel.strip.newest()), SHAPE_WHOLE, true, true));
  small.day();
  CHECK(small.lastChanges == CHANGE_SMALL_BEGAN && small.panel.status() == STATUS_SMALL);
  CHECK(describeAttention(small.panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks too small for this site: the battery took all it gave on 5 days of the last week");

  // The same panel where the battery fills by mid-morning: nothing is said in two weeks.
  ProfileSite full(70, 1.0f, false, false);
  for (int day = 1; day <= 14; ++day) {
    full.day();
    CHECK(full.lastChanges == 0);
  }
  CHECK_TEXT(full.lastProfile, "..............13589111111111111111..............");
  CHECK(isShape(shapeOf(*full.panel.strip.newest()), SHAPE_WHOLE, false, false));
  CHECK(full.panel.status() == STATUS_OK && !describeAttention(full.panel, text, sizeof(text)));

  // A panel that gives 30% of that: weak on the third day.
  ProfileSite weak(70, 0.3f, true, false);
  weak.day();
  weak.day();
  CHECK(weak.lastChanges == 0);
  weak.day();
  CHECK(weak.lastChanges == CHANGE_WEAK_BEGAN && weak.panel.status() == STATUS_WEAK);
  CHECK(describeAttention(weak.panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks weak: its best half hour in 3 days gave 15.5 W, under half its rated 70 W");

  // An obstruction from 11:00 to 12:00 UTC: shade on the fourth day, and too small on the fifth.
  ProfileSite shade(70, 1.0f, true, true);
  for (int day = 1; day <= 3; ++day) {
    shade.day();
    CHECK(shade.lastChanges == 0);
  }
  CHECK_TEXT(shade.lastProfile, "..............02356789119998765320..............");
  shade.day();
  CHECK(shade.lastChanges == CHANGE_SHADE_BEGAN && shade.panel.status() == STATUS_SHADE);
  shade.day();
  CHECK(shade.lastChanges == CHANGE_SMALL_BEGAN && shade.panel.status() == STATUS_SMALL);
  CHECK(describeAttention(shade.panel, text, sizeof(text), -360));
  CHECK_TEXT(text, "the solar panel looks too small for this site: the battery took all it gave on 5 days of the last week; "
                   "it looks shaded from 05:00 to 06:00 (server time)");

  // The client restarts at noon on the third day and is off for ten minutes: the half hour it
  // was off in is still known, and the day counts like the others.
  ProfileSite restarted(70, 1.0f, true, false);
  restarted.day();
  restarted.day();
  for (uint32_t i = 0; i < 7 * 60; ++i) {
    restarted.rig.after(60, restarted.at(((restarted.rig.epoch - kMidnight) / 60U) % 1440U));
  }
  restarted.restart(600);
  while ((restarted.rig.epoch - kMidnight) % kDaySec != 5 * kHourSec) {
    restarted.rig.after(60, restarted.at(((restarted.rig.epoch - kMidnight) / 60U) % 1440U));
  }
  restarted.report();
  CHECK_TEXT(restarted.lastProfile, "..............02356789999998765320..............");
  CHECK(restarted.panel.strip.newest()->seenMin == 1430);
  restarted.day();
  CHECK(restarted.lastChanges == 0);
  restarted.day();
  CHECK(restarted.lastChanges == CHANGE_SMALL_BEGAN);
  // Off for three hours over noon, the day has half hours that are not known and is not read:
  // the fifth day is then only the fourth that counts.
  ProfileSite off(70, 1.0f, true, false);
  off.day();
  off.day();
  for (uint32_t i = 0; i < 6 * 60; ++i) {
    off.rig.after(60, off.at(((off.rig.epoch - kMidnight) / 60U) % 1440U));
  }
  off.restart(3 * kHourSec);
  while ((off.rig.epoch - kMidnight) % kDaySec != 5 * kHourSec) {
    off.rig.after(60, off.at(((off.rig.epoch - kMidnight) / 60U) % 1440U));
  }
  off.report();
  CHECK_TEXT(off.lastProfile, "..............02457899------875420..............");
  CHECK(isShape(shapeOf(*off.panel.strip.newest()), SHAPE_NONE, false, false));
  off.day();
  off.day();
  CHECK(off.lastChanges == 0 && readDays(off.panel.strip, 70).smallDays == 4);
  off.day();
  CHECK(off.lastChanges == CHANGE_SMALL_BEGAN);
}

#include "battery_server.inc"
#include "verdict_days.inc"
#include "estimates.inc"

int main() {
  // First of all, before any estimate code has run: the walks of testEstimatesTellNothing()
  // without an estimate, for it to compare its walks with.
  walkWithoutEstimates();
  testSunTest();
  testFirstPollStandsForNoTime();
  testEmptyDay();
  testStepCap();
  testMillisWrap();
  testTriesAcrossTheWrap();
  testTriedLetsGoOnlyPastTheGuard();
  testRemainderIsCarried();
  testBadSamplesArePassedOver();
  testReadingsNotTaken();
  testDayFigures();
  testDayCountsEverySunPoll();
  testHealthyDaysNeverAlert();
  testLongNightsAndShortDays();
  testDarkAlertAndRepeats();
  testStrayReadingsDoNotHideADeadPanel();
  testNothingIsSaidDuringARunOfSun();
  testOneReadingIsNotSteadySun();
  testWindowVoltage();
  testSunAcrossTheSettleMark();
  testOutagesAreNotCounted();
  testPollsFarApart();
  testPollsThatFailBetween();
  testFinishDayKeepsTheDarkTime();
  testRunOfSunEndsWithTheDay();
  testDayBeginsAtItsReport();
  testCountersDoNotWrap();
  testStateRoundTrip();
  testReturnReadings();
  testStateRejects();
  testOwedEvent();
  testAlarmNeverTold();
  testPollsStopped();
  testWatchWalk();
  testWriteDay();
  testWriteAlert();
  testAlarmWithoutTheVoltage();
  testSizes();
  testReadDay();
  testJudging();
  testSunMinutes();
  testStripAdd();
  testUsualSun();
  testDroppingOut();
  testDroppingPatterns();
  testDroppingWindow();
  testUsualWindow();
  testDarkDaysAreNotDroppingOut();
  testLateAndRepeatedDays();
  testOwedAlert();
  testSay();
  testClientRoundTrip();
  testClientRejects();
  testClientLine();
  testEmpty();
  testClientLines();
  testReadStateText();
  testReadClientLineWithoutMemory();
  testClientLinesWhole();
  testNoteTime();
  testReportsTaken();
  testFreshAndLastHeard();
  testArrival();
  testArrivalsWait();
  testWaitingReports();
  testArrivalsInOrder();
  testReportAndAlarmOfOneMinute();
  testAlarmToldLate();
  testOwedWaitsForAReading();
  testWhatLeavesATellingAlone();
  testWriteStatus();
  testReadAlert();
  testAlertTexts();
  testAlertWeather();
  testAttentionTexts();
  testDeadPanelEndToEnd();
  testReadingsNotTakenEndToEnd();
  testDroppingPanelEndToEnd();
  testTwentyMinutesADayEndToEnd();
  testSunAcrossTheReportEndToEnd();
  testRepairedAtNoonEndToEnd();
  testOneDarkDayWithReportsAtNoonEndToEnd();
  testRestartsEndToEnd();
  testSunAtPollsThatStandForNoTime();
  testEndedLongDark();
  testGivesWay();
  testDroppingOutFromTheStart();
  testHalfHoursNeedAClock();
  testHalfHoursOfADay();
  testAPollStandsForTheTimeBeforeIt();
  testHalfHoursOfTheLastDay();
  testHalfHoursWithGaps();
  testEnergyOfHalfHoursInPart();
  testHalfHoursTurnWithoutAPoll();
  testClockSetBack();
  testNoProfileWhileTheClockIsBehind();
  testHalfHourCounters();
  testProfileLevels();
  testProfileSizes();
  testStateWithHalfHours();
  testStateWithHalfHoursRejects();
  testStateSizes();
  testUseSums();
  testUseKey();
  testUseFlashCopy();
  testUseSizes();
  testUseWalk();
  testDayProfile();
  testReadDayWithProfile();
  testSunSpan();
  testDayShapes();
  testFortnights();
  testWeakPanel();
  testDaysTheChargerHeld();
  testWeakNotFromHeldDays();
  testWeakWordsOfAFullBattery();
  testWeakWordsInEveryPlace();
  testPanelTooSmall();
  testShade();
  testShadeSlots();
  testShadeLitDays();
  testTwoShadesHeld();
  testTwoShadesKeptApart();
  testEachShadowItsOwnShoulder();
  testShadeHeldByItsDaysAlone();
  testShadeHeld();
  testShadeKeptAtHalf();
  testHeldShadeWordsGiveTheBar();
  testHeldShadeWordsWalk();
  testLateDaysAndVerdicts();
  testLabelWatts();
  testLabelWattsAsThePageSumsThem();
  testStatusOrder();
  testDescribeHours();
  testVerdictTexts();
  testClientFileVersions();
  testStatusWithVerdicts();
  testProfilesEndToEnd();
  testReadDayUse();
  testUsePerDay();
  testReadSettings();
  testChargeRate();
  testBigBattery();
  testAlertDays();
  testSettingsKept();
  testUseOf();
  testMargin();
  testMarginHarvest();
  testMarginHeldThroughDaysThatShowNothing();
  testMarginHeldOnceSaid();
  testMarginEndsWhenThePanelKeepsUp();
  testDaysThatShowNothingOfTheUse();
  testDisconnectEndToEnd();
  testFellFromBest();
  testMarginNotEndedByBrokenCloud();
  testMarginGapAtEveryCount();
  testHeldMarginTexts();
  testBackup();
  testUseAtDisconnect();
  testBackupDaysWithTheMarginAlone();
  testBatteryWorkedCases();
  testBatteryBits();
  testStatusOrderOfEveryPair();
  testBatteryFile();
  testBatteryTexts();
  testBatteryTextSizes();
  testBatteryStatus();
  testBatteryFreshness();
  testBatteryLateDays();
  testBatteryEndToEnd();
  testMarginWithMiddayGaps();
  testDaysRead();
  testDaysOfTheTwoWeeks();
  testReportHourMovedEarlier();
  testAllHungryWithAMovedReport();
  testSolarOnlyReports();
  testSharedHalfHoursCountOnce();
  testReportHourMovedEndToEnd();
  testMarginWithAMovedReport();
  testSmallHeldThroughDaysThatSayNothing();
  testSmallEndsWithTheBatteryFilling();
  testFillShown();
  testSmallHeldThroughHalfOvercastDays();
  testHeldSmallTexts();
  testWeakHeldThroughDaysWithNothingRead();
  testWeakHeldThroughSettingsAndPolls();
  testWeakEndsOverItsLine();
  testWeakNotBegunByDaysBeforeAHigherRatedPower();
  testRaisedAtThroughTheFile();
  testWeakOverHalfThenNothingRead();
  testCutDaysNeverEndTheWarnings();
  testCutDaysThroughSettingsChanges();
  testWholeDaysEndWhatCutDaysHeld();
  testFileLineWeakWithMargin();
  testRatedPowerOfTwoPanels();
  testEstimateSizes();
  testHalfOf();
  testEstimateKindsMatchReadDays();
  testHarvestDaysSetPower();
  testEstimateDisqualifiers();
  testFoldOncePerDay();
  testUncountedCloseDay();
  testFillDaysNeedAVoltage();
  testHalfYears();
  testCountChangeClears();
  testEstimateOtherPanels();
  testFewerPanelsWaitForTheStrip();
  testVocOfADayLongerThanItsProfile();
  testEstimateDaysOfTheTwoWeeks();
  testEstimateInputsOf();
  testShownAfterThreeDays();
  testAmps();
  testWpRule();
  testZeroNeverShown();
  testEnteredHides();
  testEstimateStatusKeys();
  testEstimateLineRoundTrip();
  testEstimateLineRejects();
  testEstimateLineOpenForLaterKeys();
  testEstimateLines();
  testEstimateMerge();
  testEstimateSaveDue();
  testEstimateFileBound();
  testEstimatesTellNothing();

  printf("panel_day: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
