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
}

static void testStepCap() {
  // The link was down for two hours: the next poll stands for 15 minutes.
  Rig rig;
  rig.start(kNight);
  rig.nowMs += 2UL * 3600000UL;
  rig.poll(kSun);
  CHECK(rig.watch.today().seenSec == 900);
  CHECK(rig.watch.today().sunSec == 900);

  // With a poll every hour, a poll stands for up to two.
  Rig hourly;
  hourly.watch.setPollInterval(3600000UL);
  hourly.start(kNight);
  hourly.nowMs += 3600000UL;
  hourly.poll(kNight);
  CHECK(hourly.watch.today().seenSec == 3600);
  hourly.nowMs += 5UL * 3600000UL;
  hourly.poll(kNight);
  CHECK(hourly.watch.today().seenSec == 3600 + 7200);

  // A short interval leaves the cap where it is, and a huge one does not wrap.
  Rig quick;
  quick.watch.setPollInterval(10000UL);
  quick.start(kNight);
  quick.nowMs += 3600000UL;
  quick.poll(kNight);
  CHECK(quick.watch.today().seenSec == 900);
  Rig huge;
  huge.watch.setPollInterval(0xFFFFFFFFUL);
  huge.start(kNight);
  huge.nowMs += 3600000UL;
  huge.poll(kNight);
  CHECK(huge.watch.today().seenSec == 3600);
  Rig half;
  half.watch.setPollInterval(0x80000000UL);  // twice this is 2^32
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
}

static void testMillisWrap() {
  Rig rig(0xFFFFFFFFUL - 90000UL);
  rig.start(kSun);
  rig.run(kSun, 5);  // millis() wraps during these
  CHECK(rig.nowMs < 1000000UL);
  CHECK(rig.watch.today().seenSec == 300);
  CHECK(rig.watch.today().sunSec == 300);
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
  const Day done = rig.watch.finishDay();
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
    rig.watch.finishDay();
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
  // sun, once. It stands for 15 minutes of the day's sun (the cap), but a run of sun begins with
  // it, at nothing: the alarm stays on.
  Rig rig;
  rig.start(kNight);
  rig.run(kDead, 26 * 60);
  CHECK(rig.dark == 1);
  rig.after(2UL * 3600000UL, kSun);
  CHECK(rig.back == 0);
  CHECK(rig.watch.alert());
  CHECK(rig.watch.today().sunSec == 900);
  CHECK(rig.watch.darkSec() == 26 * kHourSec + 900);
  rig.run(kDead, 1);
  CHECK(rig.back == 0 && rig.watch.alert());
  // The repeat comes 24 hours of polls after the alarm, of which 16 minutes are behind it, and
  // says how much sun there was.
  rig.run(kDead, 24 * 60 - 16 - 1);
  CHECK(rig.stillDark == 0);
  rig.run(kDead, 1);
  CHECK(rig.stillDark == 1);
  CHECK(rig.last.sunSec == 900);
  CHECK(rig.back == 0);

  // Before an alarm such a reading does not start the 26 hours over either.
  Rig quiet;
  quiet.start(kNight);
  quiet.run(kDead, 20 * 60);
  quiet.after(2UL * 3600000UL, kSun);
  CHECK(quiet.watch.darkSec() == 20 * kHourSec + 900);
  quiet.run(kDead, 6 * 60 - 15 - 1);
  CHECK(quiet.dark == 0);
  quiet.run(kDead, 1);
  CHECK(quiet.dark == 1);
  CHECK(quiet.last.darkSec == 26 * kHourSec);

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
  // With a poll an hour, a poll stands for up to two: the second poll with sun is steady sun,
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

static void testOutagesAreNotCounted() {
  // 20 hours without sun, the RS-485 link down for 10 (no polls), and 5 h 44 min more: the
  // watch has seen 20 h + 15 min (the cap) + 5 h 44 min, which is a minute short of 26 hours.
  Rig rig;
  rig.start(kNight);
  rig.run(kDead, 20 * 60);
  rig.nowMs += 10UL * 3600000UL;
  rig.poll(kDead);
  rig.run(kDead, 5 * 60 + 44);
  CHECK(rig.events() == 0);
  CHECK(rig.watch.darkSec() == 26 * kHourSec - 60);
  rig.run(kDead, 1);
  CHECK(rig.dark == 1);
}

static void testFinishDayKeepsTheDarkTime() {
  Rig rig;
  rig.start(kDead);
  rig.run(kDead, 20 * 60 - 30);
  rig.run(sampleOf(12.6f, 10.4f, 0.0f), 30);
  const Day day = rig.watch.finishDay();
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

static bool sameChange(const Change &a, const Change &b) {
  return a.event == b.event && a.darkSec == b.darkSec && near(a.panelMaxV, b.panelMaxV, 0.006) &&
         a.sunSec == b.sunSec;
}

static bool sameState(const State &a, const State &b) {
  return a.day.seenSec == b.day.seenSec && a.day.sunSec == b.day.sunSec &&
         near(a.day.panelMaxV, b.day.panelMaxV, 0.006) && near(a.day.bestW, b.day.bestW, 0.006) &&
         a.darkSec == b.darkSec && a.sinceAlertSec == b.sinceAlertSec && a.windowSunSec == b.windowSunSec &&
         near(a.windowMaxV, b.windowMaxV, 0.006) && a.alert == b.alert && sameChange(a.owed, b.owed);
}

static bool nothingOwed(const Watch &watch) {
  const Change &owed = watch.owed();
  return owed.event == EVENT_NONE && owed.darkSec == 0 && owed.panelMaxV == 0.0f && owed.sunSec == 0;
}

static void testStateRoundTrip() {
  // A watch in the middle of an alarm, with every member in use.
  Rig rig;
  rig.start(kNight);
  runDay(rig, healthyDay);
  rig.watch.finishDay();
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
      {"rep", "999999999"}, {"dV", "1e9"},   {"dV", "null"},      {"dSun", "-1"},     {"dSun", "999999999"},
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
  const char *const kKeys[] = {"ver", "seen", "sun", "vMax", "wMax", "dark", "al", "rep", "dV", "dSun"};
  for (size_t i = 0; i < sizeof(kKeys) / sizeof(kKeys[0]); ++i) {
    JsonDocument doc;
    doc.set(good);
    doc.remove(kKeys[i]);
    Watch watch;
    CHECK(!readState(doc.as<JsonObjectConst>(), &watch));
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
      {"evV", "null"},   {"evV", "\"1\""}, {"evS", "-1"},     {"evS", "null"},   {"evS", "93601"},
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
  // One of the three members that go with "ev" missing: not taken. "ev" itself missing: a copy
  // that owes nothing, whatever else it holds.
  const char *const kOwedKeys[] = {"evD", "evV", "evS"};
  for (size_t i = 0; i < sizeof(kOwedKeys) / sizeof(kOwedKeys[0]); ++i) {
    JsonDocument doc;
    doc.set(owes);
    doc.remove(kOwedKeys[i]);
    Watch watch;
    CHECK(!readState(doc.as<JsonObjectConst>(), &watch));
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
  CHECK(toldDoc.as<JsonObject>().size() == 10);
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

  // A newer event takes the place of one that was never told: the repeat that of the alarm,
  // the sun's return that of the repeat, and the alarm of the next dark stretch that of a return.
  Rig next;
  next.start(kNight);
  next.run(kDead, 26 * 60);
  CHECK(next.watch.owed().event == EVENT_DARK);
  next.run(kDead, 24 * 60);
  CHECK(next.stillDark == 1);
  CHECK(next.watch.owed().event == EVENT_STILL_DARK);
  CHECK(next.watch.owed().darkSec == 50 * kHourSec);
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
  CHECK(next.watch.owed().darkSec == 50 * kHourSec + 660);
  CHECK(next.watch.owed().panelMaxV == 0.0f && next.watch.owed().sunSec == 0);
  CHECK(!next.watch.alert());
  {
    JsonDocument backDoc;
    writeState(next.watch, backDoc.to<JsonObject>());
    CHECK(backDoc["ev"].as<int>() == 3 && backDoc["al"].as<int>() == 0);
    CHECK(backDoc["evD"].as<uint32_t>() == 50 * kHourSec + 660);
    Watch read;
    CHECK(readState(backDoc.as<JsonObjectConst>(), &read));
    CHECK(sameChange(read.owed(), next.last));
    CHECK(!read.alert());
  }
  // Hours of sun and the end of the day leave what is owed as it is.
  next.run(kSun, 300);
  next.watch.finishDay();
  CHECK(next.watch.owed().event == EVENT_BACK && next.watch.owed().darkSec == 50 * kHourSec + 660);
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

// ---------------------------------------------------------------------------------------------
// The client's JSON
// ---------------------------------------------------------------------------------------------

static void testWriteDay() {
  Day day;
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

static void testSizes() {
  // The day in the daily report, with its key: the longest it can be.
  Day day;
  day.seenSec = 0xFFFFFFFFUL;
  day.sunSec = 0xFFFFFFFFUL;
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
  CHECK(longest == 81);
  // A usual day takes about 55.
  Day usual;
  usual.seenSec = kDaySec;
  usual.sunSec = 36000;
  usual.panelMaxV = 19.2f;
  usual.bestW = 54.9f;
  JsonDocument usualDoc;
  writeDay(usual, false, 0, usualDoc["panel"].to<JsonObject>());
  CHECK(measureJson(usualDoc) - 2 == 55);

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
  s.owed.sunSec = 0xFFFFFFFFUL;
  watch.restore(s);
  JsonDocument owedDoc;
  writeState(watch, owedDoc.to<JsonObject>());
  CHECK(measureJson(owedDoc) <= STATE_JSON_MAX);
  CHECK(measureJson(owedDoc) == 200);
  CHECK(readState(owedDoc.as<JsonObjectConst>(), &back));
  CHECK(back.owed().event == EVENT_STILL_DARK && back.owed().sunSec == 0xFFFFFFFFUL);

  // A client's panel in the server's file: a full strip of the longest numbers.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  panel.usualSunMin = 1440;
  panel.darkHours = 65535;
  panel.saidAt = 4294967295UL;
  panel.owed = OWED_ALL;
  for (uint8_t i = 0; i < STRIP_DAYS; ++i) {
    DayMark m;
    m.end = 4000000000UL + i;
    m.seenMin = 65535;
    m.sunMin = 65535;
    m.maxVTenths = 2000;
    m.bestWTenths = 65535;
    CHECK(panel.strip.add(m));
  }
  JsonDocument clientDoc;
  writeClient(panel, clientDoc.to<JsonArray>());
  CHECK(measureJson(clientDoc) <= CLIENT_JSON_MAX);
  CHECK(measureJson(clientDoc) == 503);
  // 12 bytes a day, and 184 for a client.
  CHECK(sizeof(DayMark) == 12);
  CHECK(sizeof(ClientPanel) == 184);
  // 64 bytes for what waits for the file, and 40 of them at the most: the READMEs say the 40.
  CHECK(ARRIVALS_MAX == 40);
  CHECK(sizeof(Arrival) == 64);
  CHECK(sizeof(Arrivals) == 2564);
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
  CHECK(sunPerDay(markOf(1, 1437, 612)) == 613);
  CHECK(sunPerDay(markOf(1, 1439, 720)) == 721);  // 720.5, to the nearest
  CHECK(sunPerDay(markOf(1, 1439, 719)) == 719);  // 719.4997
  CHECK(sunPerDay(markOf(1, 1200, 1300)) == 1440);  // more sun than day cannot be read, but is held to a day
  CHECK(sunPerDay(markOf(1, 0, 0)) == 0);
  CHECK(sunPerDay(markOf(1, 1440, 1440)) == 1440);
  CHECK(sunPerDay(markOf(1, 65535, 65535)) == 1440);
  // A day without sun: under 30 minutes, and judged.
  CHECK(darkDay(markOf(1, 1440, 0)));
  CHECK(darkDay(markOf(1, 1440, 29)));
  CHECK(!darkDay(markOf(1, 1440, 30)));
  CHECK(!darkDay(markOf(1, 1100, 0)));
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
static uint8_t addDay(ClientPanel &panel, int day, uint16_t sunMin, uint16_t seenMin = 1440, uint16_t darkHours = 0) {
  uint8_t changes = 0xFF;
  CHECK(panel.addDay(markOf(dayEnd(day), seenMin, sunMin), darkHours, &changes));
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
  uint8_t changes = 0;
  CHECK(c.addDay(markOf(dayEnd(6) - 3600, 1440, 300), 0, &changes) && changes == 0);
  CHECK(c.addDay(markOf(dayEnd(7), 1440, 800), 0, &changes) && changes == 0);
  CHECK(c.addDay(markOf(dayEnd(8) + 3600, 1440, 300), 0, &changes) && changes == CHANGE_DROP_BEGAN);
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
}

static void testLateAndRepeatedDays() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 7; ++day) addDay(panel, day, 829);
  CHECK(addDay(panel, 9, 266) == 0);
  // The day before arrives late: it is kept, but says nothing.
  CHECK(addDay(panel, 8, 266) == 0);
  CHECK(panel.status() == STATUS_OK);
  CHECK(panel.strip.size() == 9);
  // The newest day's report is handled a second time (the server restarted while it handled
  // it). Two of the last three days are short now, and still nothing begins.
  CHECK(addDay(panel, 9, 266) == 0);
  CHECK(panel.status() == STATUS_OK);
  CHECK(panel.usualSunMin == 0);
  CHECK(panel.strip.size() == 9);
  // The next day sees both.
  CHECK(addDay(panel, 10, 266) == CHANGE_DROP_BEGAN);
  // The same report handled twice begins nothing twice.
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
  // The end of a dropping out is no different: a good day, the good day before it arriving
  // late, and the first of the two a second time end nothing. The next day does.
  ClientPanel ending;
  memset(&ending, 0, sizeof(ending));
  for (int day = 0; day < 7; ++day) addDay(ending, day, 829);
  addDay(ending, 7, 266);
  CHECK(addDay(ending, 8, 266) == CHANGE_DROP_BEGAN);
  CHECK(addDay(ending, 10, 829) == 0);
  CHECK(addDay(ending, 9, 829) == 0);
  CHECK(addDay(ending, 10, 829) == 0);
  CHECK(ending.status() == STATUS_DROPPING);
  CHECK(ending.usualSunMin == 829);
  CHECK(addDay(ending, 11, 829) == CHANGE_DROP_ENDED);
  CHECK(ending.status() == STATUS_OK);
  // A day older than all the days held is not kept.
  for (int day = 11; day < 30; ++day) addDay(panel, day, 829);
  uint8_t changes = 0xFF;
  CHECK(!panel.addDay(markOf(dayEnd(1), 1440, 0), 5, &changes));
  CHECK(changes == 0);
  CHECK(panel.darkHours == 0);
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
  // It stays owed over the days that follow, and over the same report a second time, ...
  CHECK(addDay(panel, 9, 266) == 0);
  CHECK(addDay(panel, 9, 266) == 0);
  CHECK(panel.owed == OWED_DROP);
  // ... and over the file.
  char line[CLIENT_LINE_MAX + 1];
  CHECK(writeClientLine("dev:1", panel, line, sizeof(line)) > 0);
  char head[64];
  snprintf(head, sizeof(head), "{\"c\":\"dev:1\",\"pd\":[1,829,0,%lu,1,", (unsigned long)dayEnd(9));
  CHECK(strncmp(line, head, strlen(head)) == 0);
  char uid[CLIENT_ID_MAX + 1];
  ClientPanel read;
  memset(&read, 0, sizeof(read));
  CHECK(readClientLine(line, uid, sizeof(uid), &read));
  CHECK(read.owed == OWED_DROP && read.usualSunMin == 829 && read.status() == STATUS_DROPPING);
  // Telling something else leaves it owed; telling it does not.
  panel.told(0);
  CHECK(panel.owed == OWED_DROP);
  panel.told((uint8_t)~OWED_DROP);
  CHECK(panel.owed == OWED_DROP);
  panel.told(OWED_DROP);
  CHECK(panel.owed == 0);
  CHECK(panel.status() == STATUS_DROPPING);     // what is said of the panel stays
  CHECK(panel.usualSunMin == 829);
  // Once told it is not owed again while the dropping out lasts: not by more short days, not by
  // a day a second time, and not by a day that arrives late.
  CHECK(addDay(panel, 11, 266) == 0);
  CHECK(addDay(panel, 11, 266) == 0);
  CHECK(addDay(panel, 10, 266) == 0);
  CHECK(panel.owed == 0);
  CHECK(writeClientLine("dev:1", panel, line, sizeof(line)) > 0);
  CHECK(readClientLine(line, uid, sizeof(uid), &read));
  CHECK(read.owed == 0 && read.usualSunMin == 829);
  // It ends, and begins again: owed again.
  CHECK(addDay(panel, 12, 829) == 0);
  CHECK(addDay(panel, 13, 829) == CHANGE_DROP_ENDED);
  CHECK(panel.owed == 0);
  for (int day = 14; day < 30; ++day) addDay(panel, day, 829);
  CHECK(panel.owed == 0);
  CHECK(addDay(panel, 30, 200) == 0);
  CHECK(addDay(panel, 31, 200) == CHANGE_DROP_BEGAN);
  CHECK(panel.owed == OWED_DROP);

  // A dropping out that ends before its alert could be told owes nothing any more: there is
  // nothing left to say.
  CHECK(addDay(panel, 32, 829) == 0);
  CHECK(panel.owed == OWED_DROP);               // one good day does not end it
  CHECK(addDay(panel, 33, 829) == CHANGE_DROP_ENDED);
  CHECK(panel.owed == 0);
  CHECK(panel.status() == STATUS_OK);

  // A day that is not kept changes nothing that is owed.
  ClientPanel old;
  memset(&old, 0, sizeof(old));
  for (int day = 20; day < 27; ++day) addDay(old, day, 829);
  addDay(old, 27, 266);
  CHECK(addDay(old, 28, 266) == CHANGE_DROP_BEGAN);
  for (int day = 29; day < 34; ++day) addDay(old, day, 266);
  CHECK(old.strip.size() == STRIP_DAYS && old.owed == OWED_DROP);
  uint8_t changes = 0xFF;
  CHECK(!old.addDay(markOf(dayEnd(1), 1440, 829), 0, &changes));
  CHECK(changes == 0 && old.owed == OWED_DROP);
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
  // Of two things said at the same minute, the one that arrives later holds.
  CHECK(panel.say(dayEnd(1) + 7 * kHourSec, 33));
  CHECK(panel.darkHours == 33);
  CHECK(panel.say(dayEnd(1) + 7 * kHourSec, 0));
  CHECK(panel.darkHours == 0);
  uint8_t changes = 0;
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
  if (a.saidAt != b.saidAt || a.darkHours != b.darkHours || a.usualSunMin != b.usualSunMin || a.owed != b.owed ||
      a.strip.size() != b.strip.size()) {
    return false;
  }
  for (uint8_t i = 0; i < a.strip.size(); ++i) {
    const DayMark &x = a.strip.at(i);
    const DayMark &y = b.strip.at(i);
    if (x.end != y.end || x.seenMin != y.seenMin || x.sunMin != y.sunMin || x.maxVTenths != y.maxVTenths ||
        x.bestWTenths != y.bestWTenths) {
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

  // An empty panel: five numbers, and it reads back empty.
  ClientPanel none;
  memset(&none, 0, sizeof(none));
  JsonDocument noneDoc;
  writeClient(none, noneDoc.to<JsonArray>());
  serializeJson(noneDoc, text, sizeof(text));
  CHECK_TEXT(text, "[1,0,0,0,0]");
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
  CHECK(readClientText("[1,829,0,1796371260,0,1796284800,1440,829,192,549,1796371200,1440,266,203,121]", &panel));
  CHECK(panel.strip.size() == 2);
  CHECK(panel.usualSunMin == 829);
  CHECK(panel.owed == 0);
  // The same with its alert still owed.
  CHECK(readClientText("[1,829,0,1796371260,1,1796284800,1440,829,192,549,1796371200,1440,266,203,121]", &panel));
  CHECK(panel.strip.size() == 2 && panel.usualSunMin == 829 && panel.owed == OWED_DROP);
  const char *const kBad[] = {
      "[]",
      "[1,0,0,0]",
      "[2,0,0,0,0]",
      "[0,0,0,0,0]",
      "[\"1\",0,0,0,0]",
      "[1,-1,0,0,0]",
      "[1,0,70000,0,0]",
      "[1,0,0,-5,0]",
      // What is owed: a number, of the alerts this version knows, and the one for dropping out
      // only for a panel that drops out.
      "[1,0,0,0,-1]",
      "[1,0,0,0,\"1\"]",
      "[1,0,0,0,1.5]",
      "[1,0,0,0,256]",
      "[1,829,0,0,2,1796284800,1440,829,192,549]",
      "[1,829,0,0,3,1796284800,1440,829,192,549]",
      "[1,0,0,0,1]",
      "[1,0,0,0,1,1796284800,1440,829,192,549]",
      "[1,0,0,0,0,1796284800,1440,829,192]",
      "[1,0,0,0,0,1796284800,1440,829,192,549,1796371200]",
      "[1,0,0,0,0,1796284800,1440,1441,192,549]",
      "[1,0,0,0,0,1796284800,1440,829,2001,549]",
      "[1,0,0,0,0,1796284800,1440,829,192,70000]",
      "[1,0,0,0,0,1796284800,1440,829,192.5,549]",
      "[1,0,0,0,0,0,1440,829,192,549]",
      "[1,0,0,0,0,1796371200,1440,829,192,549,1796284800,1440,829,192,549]",
      "[1,0,0,0,0,1796284800,1440,829,192,549,1796284800,1440,829,192,549]",
      // The layout before what is owed was kept: a day's five numbers after four, not five.
      "[1,829,0,1796371260,1796284800,1440,829,192,549,1796371200,1440,266,203,121]",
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
    CHECK(empty(panel) && panel.usualSunMin == 0 && panel.owed == 0);
  }
  // Fifteen days are one too many.
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  arr.add(1);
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
  for (uint8_t i = 0; i < STRIP_DAYS; ++i) {
    panel.strip.add(markOf(4000000000UL + i, 65535, 65535, 2000, 65535));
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
  CHECK(strncmp(line, "{\"c\":\"dev:860000000000001\",\"pd\":[1,", 35) == 0);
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
  CHECK_TEXT(line, "{\"c\":\"dev:1\",\"pd\":[1,0,27,1796371260,0]}\n");
  CHECK(length == 41);
  CHECK(readClientLine(line, uid, sizeof(uid), &read));
  CHECK_TEXT(uid, "dev:1");
  CHECK(samePanel(read, said));

  // The longest line: the longest id, and a full strip of the longest numbers.
  CHECK(strlen(kLongestId) == CLIENT_ID_MAX);
  const ClientPanel widest = widestPanel();
  length = writeClientLine(kLongestId, widest, line, sizeof(line));
  CHECK(length == 565);
  CHECK(length <= CLIENT_LINE_MAX);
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
      "{\"pd\":[1,0,27,1796371260,0]}",
      "{\"c\":\"\",\"pd\":[1,0,27,1796371260,0]}",
      "{\"c\":7,\"pd\":[1,0,27,1796371260,0]}",
      "{\"c\":\"dev:1\",\"pd\":[1,0,0,0,0]}",
      "{\"c\":\"dev:1\",\"pd\":[2,0,27,1796371260,0]}",
      "{\"c\":\"dev:1\",\"pd\":{}}",
      "{\"c\":\"dev:1\",\"pd\":7}",
      "{\"c\":\"dev:1\",\"pd\":[1,0,27,1796371260,0]",
      "{\"c\":\"dev:1\",\"pd\":[1,0,27,1796371260,0,1796284800,1440,829,192]}",
      "{\"c\":\"dev:86000000000000100000000000000000000000000000\",\"pd\":[1,0,27,1796371260,0]}",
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
  CHECK(!readClientLine("{\"c\":\"dev:12\",\"pd\":[1,0,27,1796371260,0]}", small, sizeof(small), &read));
  CHECK_TEXT(small, "small");
  CHECK(readClientLine("{\"c\":\"dev:1\",\"pd\":[1,0,27,1796371260,0]}", small, sizeof(small), &read));
  CHECK_TEXT(small, "dev:1");
  // An id longer than any the server keeps is refused, also when the caller's buffer holds it.
  char wide[64];
  strcpy(wide, "wide");
  CHECK(!readClientLine("{\"c\":\"dev:86000000000000100000000000000000000000000000\",\"pd\":[1,0,27,1796371260,0]}", wide,
                        sizeof(wide), &read));
  CHECK_TEXT(wide, "wide");
  CHECK(readClientLine("{\"c\":\"dev:8600000000000010000000000000000000000000000\",\"pd\":[1,0,27,1796371260,0]}", wide,
                       sizeof(wide), &read));
  CHECK_TEXT(wide, kLongestId);
  // An alarm said at no time (which the server does not keep) is still something: it is read.
  CHECK(readClientLine("{\"c\":\"dev:1\",\"pd\":[1,0,26,0,0]}", wide, sizeof(wide), &read));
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
  CHECK_TEXT(line, "{\"c\":\"dev:1\",\"pd\":[1,0,0,0,0,1796371200,1440,600,192,549]}\n");
  // The usual sun alone, which is only kept while a panel with days drops out, is nothing.
  memset(&panel, 0, sizeof(panel));
  panel.usualSunMin = 829;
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
  length += (size_t)snprintf(text + length, sizeof(text) - length, "{\"c\":\"dev:3\",\"pd\":[1,0,27,1796371260,0]}");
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
  const char *const kFits = "{\"c\":\"dev:00000000000000000000001\",\"pd\":[1,0,27,1796371260,0]}\n";
  const char *const kTooLong = "{\"c\":\"dev:000000000000000000000002\",\"pd\":[1,0,27,1796371260,0]}\n";
  CHECK(strlen(kFits) == 63 && strlen(kTooLong) == 64);
  snprintf(text, sizeof(text), "%s%s%s", kFits, kTooLong, "{\"c\":\"dev:3\",\"pd\":[1,0,27,1796371260,0]}\n");
  CHECK(readLines(text, 64, &taken) == 1);
  CHECK(taken.count == 2);
  CHECK_TEXT(taken.uid[0], "dev:00000000000000000000001");
  CHECK_TEXT(taken.uid[1], "dev:3");
  // With a buffer of 65 both fit.
  CHECK(readLines(text, 65, &taken) == 0);
  CHECK(taken.count == 3);
  CHECK_TEXT(taken.uid[1], "dev:000000000000000000000002");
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
                                     "{\"pd\":[1,0,0,0,0]}"};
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
  // What the client says of its alarm later than the day counts too.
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

static bool sameArrival(const Arrival &a, const Arrival &b) {
  return strcmp(a.uid, b.uid) == 0 && a.kind == b.kind && a.hours == b.hours && a.day.end == b.day.end &&
         a.day.seenMin == b.day.seenMin && a.day.sunMin == b.day.sunMin && a.day.maxVTenths == b.day.maxVTenths &&
         a.day.bestWTenths == b.day.bestWTenths;
}

// Takes what waits, in its order, into the panel of the client `uid`.
static void takeAll(const Arrivals &waiting, const char *uid, ClientPanel *panel) {
  for (uint8_t i = 0; i < waiting.size(); ++i) {
    if (strcmp(waiting.at(i).uid, uid) == 0) {
      uint8_t changes = 0;
      takeArrival(waiting.at(i), panel, &changes);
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
  uint8_t changes = 0xFF;
  CHECK(takeArrival(dayArrival(kUid, 7, 266, 27), &panel, &changes));
  CHECK(changes == 0 && panel.strip.size() == 8 && panel.darkHours == 27 && panel.saidAt == dayEnd(7));
  ClientPanel byHand = clearWeek();
  uint8_t byHandChanges = 0;
  CHECK(byHand.addDay(markOf(dayEnd(7), 1440, 266), 27, &byHandChanges));
  CHECK(samePanel(panel, byHand));
  // ... and gives the change that addDay() gives.
  changes = 0xFF;
  CHECK(takeArrival(dayArrival(kUid, 8, 266), &panel, &changes));
  CHECK(changes == CHANGE_DROP_BEGAN && panel.owed == OWED_DROP && panel.usualSunMin == 829);
  changes = 0xFF;
  CHECK(takeArrival(dayArrival(kUid, 9, 829), &panel, &changes));
  CHECK(changes == 0);
  changes = 0xFF;
  CHECK(takeArrival(dayArrival(kUid, 10, 829), &panel, &changes));
  CHECK(changes == CHANGE_DROP_ENDED && panel.owed == 0 && panel.usualSunMin == 0);
  // What an alarm note said is taken as say() takes it, and changes nothing else.
  ClientPanel before = panel;
  changes = 0xFF;
  CHECK(takeArrival(saidArrival(kUid, dayEnd(10) + 600, 26), &panel, &changes));
  CHECK(changes == 0 && panel.darkHours == 26 && panel.saidAt == dayEnd(10) + 600);
  before.say(dayEnd(10) + 600, 26);
  CHECK(samePanel(panel, before));
  // Nothing is kept of something said before what is held ...
  before = panel;
  changes = 0xFF;
  CHECK(!takeArrival(saidArrival(kUid, dayEnd(10) + 599, 0), &panel, &changes));
  CHECK(changes == 0 && samePanel(panel, before));
  // ... of a day older than all the days of a full strip ...
  ClientPanel full = none;
  for (int day = 10; day < 24; ++day) {
    addDay(full, day, 829);
  }
  before = full;
  changes = 0xFF;
  CHECK(!takeArrival(dayArrival(kUid, 2, 266, 30), &full, &changes));
  CHECK(changes == 0 && samePanel(full, before));
  // ... or of an arrival of no kind.
  Arrival noKind = dayArrival(kUid, 30, 266, 30);
  noKind.kind = 0;
  changes = 0xFF;
  CHECK(!takeArrival(noKind, &full, &changes));
  CHECK(changes == 0 && samePanel(full, before));
  noKind.kind = 3;
  changes = 0xFF;
  CHECK(!takeArrival(noKind, &full, &changes));
  CHECK(changes == 0 && samePanel(full, before));
}

// The arrivals that wait for the file keep their order, and are the newest ARRIVALS_MAX of them.
static void testArrivalsWait() {
  static const char *const kA = "dev:860000000000001";
  static const char *const kB = "dev:860000000000002";
  static const char *const kC = "dev:860000000000003";
  Arrivals waiting{};
  CHECK(waiting.size() == 0 && waiting.dropped() == 0);
  CHECK(waiting.forget(kA) == 0);

  const Arrival first = dayArrival(kA, 7, 266);
  const Arrival second = saidArrival(kB, dayEnd(7) + 60, 26);
  const Arrival third = dayArrival(kA, 8, 250, 27);
  const Arrival fourth = dayArrival(kC, 8, 700);
  const Arrival fifth = saidArrival(kA, dayEnd(8) + 60, 0);
  CHECK(!waiting.add(first));
  CHECK(!waiting.add(second));
  CHECK(!waiting.add(third));
  CHECK(!waiting.add(fourth));
  CHECK(!waiting.add(fifth));
  CHECK(waiting.size() == 5 && waiting.dropped() == 0);
  CHECK(sameArrival(waiting.at(0), first) && sameArrival(waiting.at(1), second) && sameArrival(waiting.at(2), third) &&
        sameArrival(waiting.at(3), fourth) && sameArrival(waiting.at(4), fifth));
  // The same arrival a second time waits a second time: the server handled its note twice.
  CHECK(!waiting.add(third));
  CHECK(waiting.size() == 6 && sameArrival(waiting.at(5), third));

  // A client that is removed takes its arrivals with it; the others keep their order.
  CHECK(waiting.forget("dev:860000000000009") == 0);
  CHECK(waiting.forget(nullptr) == 0);
  CHECK(waiting.forget("") == 0);
  CHECK(waiting.size() == 6);
  CHECK(waiting.forget(kA) == 4);
  CHECK(waiting.size() == 2 && sameArrival(waiting.at(0), second) && sameArrival(waiting.at(1), fourth));
  CHECK(waiting.forget(kA) == 0);
  CHECK(waiting.forget(kC) == 1);
  CHECK(waiting.size() == 1 && sameArrival(waiting.at(0), second));
  CHECK(waiting.forget(kB) == 1);
  CHECK(waiting.size() == 0 && waiting.dropped() == 0);
  // An id that begins like another is not that other.
  CHECK(!waiting.add(dayArrival("dev:86000000000000", 7, 266)));
  CHECK(!waiting.add(dayArrival("dev:8600000000000011", 7, 266)));
  CHECK(waiting.forget(kA) == 0 && waiting.size() == 2);
  waiting.clear();
  CHECK(waiting.size() == 0);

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
  // With room again nothing gives way, and the count of those that did stays until clear().
  CHECK(waiting.forget(kC) == 3);
  CHECK(waiting.size() == ARRIVALS_MAX - 3 && waiting.dropped() == 3);
  CHECK(!waiting.add(dayArrival(kC, 103, 503)));
  CHECK(waiting.dropped() == 3);
  waiting.clear();
  CHECK(waiting.size() == 0 && waiting.dropped() == 0);
  // The count stops at its end.
  for (unsigned i = 0; i < 0xFFFFU + (unsigned)ARRIVALS_MAX + 5U; ++i) {
    waiting.add(first);
  }
  CHECK(waiting.size() == ARRIVALS_MAX && waiting.dropped() == 0xFFFF);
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
  // At a server that holds the week the late day begins nothing: the first of the two was judged
  // without it, and a day that arrives late is not judged. So it is when the two waited.
  Arrivals waiting{};
  waiting.add(dayArrival(kUid, 9, 266));
  waiting.add(dayArrival(kUid, 8, 266));
  ClientPanel late = week;
  takeAll(waiting, kUid, &late);
  CHECK(late.strip.size() == 9 && late.strip.at(7).end == dayEnd(8) && late.strip.at(8).end == dayEnd(9));
  CHECK(late.usualSunMin == 0 && late.owed == 0 && late.status() == STATUS_OK);
  ClientPanel atOnce = week;
  CHECK(addDay(atOnce, 9, 266) == 0);
  CHECK(addDay(atOnce, 8, 266) == 0);
  CHECK(samePanel(late, atOnce));
  // The next day sees both.
  CHECK(addDay(late, 10, 829) == CHANGE_DROP_BEGAN);
  // In the order of the days the second of them begins the dropping out: the order they arrived
  // in is not to be had back from the days.
  waiting.clear();
  waiting.add(dayArrival(kUid, 8, 266));
  waiting.add(dayArrival(kUid, 9, 266));
  ClientPanel inOrder = week;
  takeAll(waiting, kUid, &inOrder);
  CHECK(inOrder.usualSunMin == 829 && inOrder.owed == OWED_DROP && inOrder.status() == STATUS_DROPPING);
  CHECK(!samePanel(inOrder, late));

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
  // Of two things said for the same minute, the one that arrived last stands.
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

  // Whatever arrives for two clients, in whatever order, with days that are late or come twice
  // and with alarm notes between them: what waited and is then taken in its order gives what
  // the same arrivals give when each is taken as it comes. More than ARRIVALS_MAX of them give
  // what the newest ARRIVALS_MAX give.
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
  for (int round = 0; round < 600; ++round) {
    // What the file kept of each: nothing, or a run of days with something said after it.
    ClientPanel kept[2] = {none, none};
    for (int c = 0; c < 2; ++c) {
      const int days = (int)(next() % 13U);
      for (int day = 0; day < days; ++day) {
        uint8_t changes = 0;
        kept[c].addDay(markOf(dayEnd(day), 1440, kSunMin[next() % 8U]), 0, &changes);
      }
      if (days > 0 && next() % 3U == 0) {
        kept[c].say(dayEnd(days - 1) + (next() % 2U) * 3600UL, (uint16_t)(26U + next() % 30U));
      }
    }
    const int count = 1 + (int)(next() % (round % 4 == 0 ? 60U : 24U));
    Arrival arrivals[60];
    for (int i = 0; i < count; ++i) {
      const char *uid = next() % 2U == 0 ? kUid : kOther;
      // Days from the file's last on, mostly in their order: one in three comes late or twice.
      const int day = 10 + i / 2 - (next() % 3U == 0 ? (int)(next() % 5U) : 0);
      if (next() % 4U == 0) {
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
    // Taken as they come, the oldest left out when more than ARRIVALS_MAX came.
    const int from = count > (int)ARRIVALS_MAX ? count - (int)ARRIVALS_MAX : 0;
    overfull += from > 0 ? 1U : 0U;
    ClientPanel direct[2] = {kept[0], kept[1]};
    for (int i = from; i < count; ++i) {
      ClientPanel &panel = direct[strcmp(arrivals[i].uid, kUid) == 0 ? 0 : 1];
      const DayMark *newest = panel.strip.newest();
      lateDays += arrivals[i].kind == ARRIVAL_DAY && newest != nullptr && arrivals[i].day.end < newest->end ? 1U : 0U;
      uint8_t changes = 0;
      takeArrival(arrivals[i], &panel, &changes);
      began += (changes & CHANGE_DROP_BEGAN) != 0 ? 1U : 0U;
      recovered += (changes & CHANGE_DROP_ENDED) != 0 ? 1U : 0U;
    }
    // Waiting, then taken.
    Arrivals held{};
    unsigned gaveWay = 0;
    for (int i = 0; i < count; ++i) {
      gaveWay += held.add(arrivals[i]) ? 1U : 0U;
    }
    CHECK(gaveWay == (unsigned)from && held.dropped() == gaveWay);
    CHECK(held.size() == count - from);
    ClientPanel waited[2] = {kept[0], kept[1]};
    takeAll(held, kUid, &waited[0]);
    takeAll(held, kOther, &waited[1]);
    CHECK(samePanel(waited[0], direct[0]));
    CHECK(samePanel(waited[1], direct[1]));
    // One of the two is removed while they wait: its arrivals are gone, and the other's are
    // taken as before.
    Arrivals without = held;
    uint8_t ofFirst = 0;
    for (uint8_t i = 0; i < held.size(); ++i) {
      ofFirst += strcmp(held.at(i).uid, kUid) == 0 ? 1 : 0;
    }
    CHECK(without.forget(kUid) == ofFirst && without.size() == held.size() - ofFirst);
    ClientPanel other = kept[1];
    takeAll(without, kOther, &other);
    CHECK(samePanel(other, direct[1]));
    ClientPanel gone = none;
    takeAll(without, kUid, &gone);
    CHECK(empty(gone));
  }
  // The runs do hold panels that drop out and recover, days that come late, alarm notes of the
  // minute a day ends at, and more arrivals than can wait.
  CHECK(began > 50 && recovered > 20 && lateDays > 500 && sameMinute > 300 && overfull > 20);
}

static void statusText(const ClientPanel &panel, char *out, size_t size) {
  JsonDocument doc;
  JsonObject obj = doc.to<JsonObject>();
  const bool written = writeStatus(panel, obj);
  CHECK(written == !empty(panel));
  serializeJson(doc, out, size);
}

static void testWriteStatus() {
  char text[192];
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  // Nothing for a panel with nothing in it.
  statusText(panel, text, sizeof(text));
  CHECK_TEXT(text, "{}");

  // One day: not enough for a usual figure.
  addDay(panel, 0, 829);
  statusText(panel, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"ok\",\"at\":1796371200,\"sun\":829,\"v\":19.2,\"w\":54.9}");
  // A week: the usual figure too.
  for (int day = 1; day < 7; ++day) addDay(panel, day, 829);
  statusText(panel, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"ok\",\"at\":1796889600,\"sun\":829,\"v\":19.2,\"w\":54.9,\"usual\":829}");
  // Dropping out: the usual figure is the one it is held against.
  addDay(panel, 7, 266);
  addDay(panel, 8, 250);
  CHECK(panel.usualSunMin == 829);
  statusText(panel, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"drop\",\"at\":1797062400,\"sun\":250,\"v\":19.2,\"w\":54.9,\"usual\":829}");
  // A newest day that polls covered for 20 hours: its sun per 24 hours. One they covered for
  // less is not judged, and gives no sun figure.
  addDay(panel, 9, 300, 1200);
  statusText(panel, text, sizeof(text));
  CHECK(strstr(text, "\"sun\":360,") != nullptr);
  addDay(panel, 10, 100, 700);
  statusText(panel, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"drop\",\"at\":1797235200,\"v\":19.2,\"w\":54.9,\"usual\":829}");
  // A day without sun, with what the panel read.
  uint8_t changes = 0;
  panel.addDay(markOf(dayEnd(11), 1440, 3, 104, 0), 0, &changes);
  statusText(panel, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"darkDay\",\"at\":1797321600,\"sun\":3,\"v\":10.4,\"w\":0,\"usual\":829}");
  // The client's alarm, said an hour after the day ended.
  panel.say(dayEnd(11) + kHourSec, 31);
  statusText(panel, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"noSun\",\"at\":1797325200,\"h\":31,\"sun\":3,\"v\":10.4,\"w\":0,\"usual\":829}");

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

  // A day with nothing said, as a file written by hand may have it: "at" is the day's end.
  ClientPanel byHand;
  memset(&byHand, 0, sizeof(byHand));
  byHand.strip.add(markOf(dayEnd(0), 1440, 600, 192, 549));
  statusText(byHand, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"ok\",\"at\":1796371200,\"sun\":600,\"v\":19.2,\"w\":54.9}");

  // A panel that has dropped out for so long that most of the days kept are short ones: the
  // usual figure stays the one it was held against when it began, not what is usual by now.
  ClientPanel longDrop;
  memset(&longDrop, 0, sizeof(longDrop));
  for (int day = 0; day < 7; ++day) addDay(longDrop, day, 829);
  for (int day = 7; day < 18; ++day) addDay(longDrop, day, 250);
  CHECK(longDrop.usualSunMin == 829);
  CHECK(longDrop.strip.usualSunMin() == 250);
  statusText(longDrop, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"drop\",\"at\":1797840000,\"sun\":250,\"v\":19.2,\"w\":54.9,\"usual\":829}");

  // The longest it gets.
  const ClientPanel widest = widestPanel();
  statusText(widest, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"noSun\",\"at\":4294967295,\"h\":65535,\"sun\":1440,\"v\":200,\"w\":6553.5,\"usual\":1440}");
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

static Alert alertOf(bool dark, uint16_t hours, float panelMaxV, uint16_t sunMin) {
  Alert a;
  a.dark = dark;
  a.hours = hours;
  a.panelMaxV = panelMaxV;
  a.sunMin = sunMin;
  return a;
}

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
  JsonDocument ok;
  CHECK(deserializeJson(ok, "{\"alert\":\"panel_ok\",\"h\":74}") == DeserializationError::Ok);
  CHECK(readAlert(ok.as<JsonObjectConst>(), &alert));
  CHECK(!alert.dark && alert.hours == 74);

  CHECK(isPanelAlert("panel_dark") && isPanelAlert("panel_ok"));
  CHECK(!isPanelAlert("battery_critical") && !isPanelAlert("") && !isPanelAlert(nullptr) &&
        !isPanelAlert("panel_dark2"));
  const char *const kBad[] = {
      "{\"alert\":\"battery_low\",\"h\":26,\"avMax\":0.2}",
      "{\"h\":26,\"avMax\":0.2}",
      "{\"alert\":\"panel_dark\",\"avMax\":0.2}",
      "{\"alert\":\"panel_dark\",\"h\":-1,\"avMax\":0.2}",
      "{\"alert\":\"panel_dark\",\"h\":70000,\"avMax\":0.2}",
      "{\"alert\":\"panel_dark\",\"h\":26}",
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
                   "Check for snow, then its fuse, breaker and cable.");
  describeAlert(alertOf(true, 50, 10.4f, 0), "Silas", 12.1f, 9.8f, text, sizeof(text));
  CHECK_TEXT(text, "Silas: no sun on the solar panel for 50 h: it read 10.4V at most (battery 12.1V). "
                   "Part of it may have failed, or snow covers it.");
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
                   "Check for snow, then its fuse, breaker and cable.");
  // The line between an input with nothing behind it and one with too little.
  describeAlert(alertOf(true, 26, 2.94f, 0), "S", 12.6f, 0.0f, text, sizeof(text));
  CHECK(strstr(text, "it read 2.9V at most") != nullptr && strstr(text, "Check for snow") != nullptr);
  describeAlert(alertOf(true, 26, 3.0f, 0), "S", 12.6f, 0.0f, text, sizeof(text));
  CHECK(strstr(text, "it read 3.0V at most") != nullptr && strstr(text, "Part of it may have failed") != nullptr);

  // Every text fits a text message, in plain ASCII, whatever the site's name and the numbers.
  // A site name has up to 31 characters: with it, up to 999 hours and voltages under 100 V, each
  // text keeps its advice.
  char site[64];
  for (size_t nameLength = 0; nameLength < sizeof(site); ++nameLength) {
    memset(site, 'W', nameLength);
    site[nameLength] = '\0';
    const Alert kWide[] = {
        alertOf(true, 65535, 2.9f, 0), alertOf(true, 65535, 199.9f, 0), alertOf(true, 65535, 199.9f, 65535),
        alertOf(false, 65535, 0.0f, 0),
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
        alertOf(false, 999, 0.0f, 0),
    };
    const char *const kAdvice[] = {"Check for snow, then its fuse, breaker and cable.",
                                   "Part of it may have failed, or snow covers it.",
                                   "Look for a loose or corroded connection.", "again after 999 h (panel 99.9V"};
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
  // One minute of sun in bursts is bursts.
  describeAlert(alertOf(true, 26, 18.5f, 1), "Silas", 12.4f, 0.3f, text, sizeof(text));
  CHECK(strstr(text, "only 1 min in bursts") != nullptr);
  // A buffer too small for anything else.
  char tiny[24];
  describeAlert(alertOf(true, 26, 0.2f, 0), "Silas", 12.6f, 0.1f, tiny, sizeof(tiny));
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
    // The dropping out can begin with a day that was not judged: a short day, then the short day
    // before it (late: it changes nothing by itself), then a day of 11 hours covered. The alert
    // it then owes says nothing of that day's sun.
    ClientPanel late;
    memset(&late, 0, sizeof(late));
    for (int day = 0; day < 7; ++day) addDay(late, day, 829);
    CHECK(addDay(late, 8, 266) == 0);
    CHECK(addDay(late, 7, 266) == 0);
    CHECK(late.usualSunMin == 0 && late.owed == 0);
    CHECK(addDay(late, 9, 600, 660) == CHANGE_DROP_BEGAN);
    CHECK(late.owed == OWED_DROP && !judged(*late.strip.newest()));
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
    // With no day at all (never so when an alert is owed) there is no last day to tell of.
    ClientPanel none;
    memset(&none, 0, sizeof(none));
    describeDropAlert(none, "Silas", alertText, sizeof(alertText));
    CHECK(strstr(alertText, "usual 0.0 h a day. Cloud") != nullptr);
  }

  uint8_t changes = 0;
  panel.addDay(markOf(dayEnd(11), 1440, 3, 104, 0), 0, &changes);
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "no sun on the solar panel in the last day (it read 10.4 V at most)");
  panel.say(dayEnd(11) + 60, 31);
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "no sun on the solar panel for 31 h");

  // The longest of each fits its buffer.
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
  CHECK(strnlen(alertText, sizeof(alertText)) == 308);
  CHECK(strstr(alertText, "new shade.") != nullptr);
  CHECK(plainAscii(alertText));
  wide.addDay(markOf(dayEnd(6), 1440, 0, 2000, 0), 0, &changes);
  CHECK(describeAttention(wide, text, sizeof(text)));
  CHECK(strlen(text) == 67);
  wide.say(dayEnd(6) + 1, 65535);
  CHECK(describeAttention(wide, text, sizeof(text)));
  CHECK(strlen(text) == 37);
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
  uint8_t lastChanges;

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
    rig.watch.finishDay();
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
                            "Check for snow, then its fuse, breaker and cable.");
  // The daily report 5 hours later says the same, should the text have been lost.
  CHECK(site.panel.status() == STATUS_NO_SUN);
  CHECK(site.panel.darkHours == 31);
  CHECK(site.panel.strip.newest()->sunMin == 0 && site.panel.strip.newest()->maxVTenths == 2);
  char text[ATTENTION_TEXT_MAX];
  CHECK(describeAttention(site.panel, text, sizeof(text)));
  CHECK_TEXT(text, "no sun on the solar panel for 31 h");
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
                            "Check for snow, then its fuse, breaker and cable.");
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

static void testRestartsEndToEnd() {
  // A client that restarts every 5 hours (a flat battery cycling) and keeps its flash copy from
  // the hour before: the alarm still comes, later by what the restarts lose.
  Rig rig;
  rig.start(kNight);
  runDay(rig, healthyDay);
  unsigned minutes = 0;
  while (rig.dark == 0 && minutes < 40 * 60) {
    JsonDocument saved;
    for (unsigned m = 0; m < 300 && rig.dark == 0; ++m, ++minutes) {
      if (m % 60 == 0) {
        saved.clear();
        writeState(rig.watch, saved.to<JsonObject>());
      }
      rig.run(kDead, 1);
    }
    if (rig.dark != 0) {
      break;
    }
    Rig next(rig.nowMs % 1000);
    CHECK(readState(saved.as<JsonObjectConst>(), &next.watch));
    next.dark = rig.dark;
    rig = next;
    rig.start(kDead);
  }
  CHECK(rig.dark == 1);
  // 19 hours of polls were needed; each restart lost the hour since its copy.
  CHECK(minutes > 19 * 60 && minutes <= 25 * 60);
}

int main() {
  testSunTest();
  testFirstPollStandsForNoTime();
  testStepCap();
  testMillisWrap();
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
  testOutagesAreNotCounted();
  testFinishDayKeepsTheDarkTime();
  testCountersDoNotWrap();
  testStateRoundTrip();
  testStateRejects();
  testOwedEvent();
  testWriteDay();
  testWriteAlert();
  testSizes();
  testReadDay();
  testJudging();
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
  testFreshAndLastHeard();
  testArrival();
  testArrivalsWait();
  testArrivalsInOrder();
  testWriteStatus();
  testReadAlert();
  testAlertTexts();
  testAttentionTexts();
  testDeadPanelEndToEnd();
  testReadingsNotTakenEndToEnd();
  testDroppingPanelEndToEnd();
  testRestartsEndToEnd();

  printf("panel_day: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
