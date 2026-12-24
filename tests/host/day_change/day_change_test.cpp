// Host tests for a sensor's 24 hour change as the server gives it (see README.md).
//
// The dashboard's card showed "+10.3 psi/24h" for a wellhead whose pressure had risen 0.4 psi
// since the day before. The figure was the reading less the sensor record's "previous value",
// which moved on only when two readings came 22 hours or more apart: a reading asked for on
// demand, or a level change reported between two daily reports, left the comparison at a
// reading of days or weeks before. The History page had a figure of its own, counted back from
// the server's clock, which shrank to nothing while a reading aged.
//
// Both now come from the sensor's stored history: the reading shown less the history's level a
// day before that reading (warmRingChangeOverDay() in WarmTierStore.h, and sensorChange24h() in
// the server sketch, which finds a sensor's history for it), and no figure where the history
// cannot say what that level was.
//
// The day before a reading begins 24 hours before the time at which the reading was taken. The
// sensor's record keeps that time beside its level (readingEpoch), from the note that brought
// the level, where the note says it. The cards' figure was first counted back from the
// record's last update, which for a telemetry or an alarm note is the time at which the note
// reached the server: a note that came three hours after its reading showed seven eighths of
// the day's change, and a value that came, or was sent again, a day after it was read showed
// none. A level that no note dates has no figure.
//
// The code under test is the code itself. The header is included as it stands; out of the
// sketch, ../tools/lift_from_sketch.py copies sensorChange24h() and findSensorHistory(), with
// the server's own filing of a reading (recordTelemetrySnapshot()), dailyReadingEndsFault() and
// noteValueEpoch(), which says whether a note dates its level; and lift_parts.py the two
// structs, from each of the four functions that send the figure the block that does it, from
// handleDaily() the line that calls dailyReadingEndsFault(), and from the four note handlers
// and the registry's save and load functions the statements that give a record the time of
// its level, write it to the file and read it back.

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <limits>
#include <string>
#include <vector>

#include <ArduinoJson.h>

#include "Arduino.h"  // the suite's stub: F(), millis() and a Serial that keeps what is printed

#include "TankAlarm_DigitalDisplay.h"  // alarmNoteCarriesValue(), which handleAlarm() asks
#include "WarmTierStore.h"  // TelemetrySnapshot, warmRingChangeOverDay() and what files a reading

static int failures = 0, checks = 0;
#define CHECK(cond)                                                              \
  do {                                                                           \
    ++checks;                                                                    \
    if (!(cond)) {                                                               \
      ++failures;                                                                \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);  \
    }                                                                            \
  } while (0)

// `actual` is `expected`, give or take `tolerance` (a NaN is neither)
#define CHECK_NEAR(actual, expected, tolerance)                                                   \
  do {                                                                                            \
    ++checks;                                                                                     \
    const double got_ = (actual);                                                                 \
    const double want_ = (expected);                                                              \
    if (!(fabs(got_ - want_) <= (tolerance))) {                                                   \
      ++failures;                                                                                 \
      fprintf(stderr, "%s:%d: %s is %.7g, expected %.7g\n", __FILE__, __LINE__, #actual, got_,   \
              want_);                                                                             \
    }                                                                                             \
  } while (0)

#define CHECK_TEXT(actual, expected)                                                        \
  do {                                                                                      \
    ++checks;                                                                               \
    const std::string got_ = (actual);                                                      \
    if (got_ != (expected)) {                                                               \
      ++failures;                                                                           \
      fprintf(stderr, "%s:%d: got %s, expected %s\n", __FILE__, __LINE__, got_.c_str(),    \
              std::string(expected).c_str());                                               \
    }                                                                                       \
  } while (0)

static const double MINUTE = 60.0;
static const double HOUR = 3600.0;
static const double DAY = 86400.0;
// The time the cases count from: 2026-12-16 00:00:00 UTC
static const double T0 = 1797379200.0;

static const float NOT_A_NUMBER = std::numeric_limits<float>::quiet_NaN();
static const float INFINITE = std::numeric_limits<float>::infinity();

// What a question about a reading's change was answered with
struct Answer {
  bool has;      // there is a figure
  float change;  // the figure
};
// What `change` holds before each question. A question that is answered with no figure has to
// leave it alone.
static const float UNTOUCHED = -12345.5f;

// ---------------------------------------------------------------------------------------------
// The history's own lookup: warmRingChangeOverDay()
// ---------------------------------------------------------------------------------------------

// A ring of snapshots as the server keeps one for a sensor. add() writes a snapshot as
// recordTelemetrySnapshot() does once it has decided to keep one (filingIsTheServers() below
// holds the two against each other), also where the server would not: two snapshots of one
// time, a snapshot at the time 0, a level that is no number. A ring that an older build saved
// can hold those.
struct Ring {
  std::vector<TelemetrySnapshot> snaps;  // just `cap` of them, so that a read past the ring is caught
  uint16_t cap;
  uint16_t count = 0;
  uint16_t writeIndex = 0;
  uint16_t legacy = 0;  // how many of its oldest entries older firmware saved (legacyCount)

  explicit Ring(uint16_t capacity) : snaps(capacity), cap(capacity) {
    for (TelemetrySnapshot &snap : snaps) snap = TelemetrySnapshot{0.0, 0.0f, 0.0f};
  }
  Ring &add(double timestamp, float level) {
    snaps[writeIndex] = TelemetrySnapshot{timestamp, level, 0.0f};
    writeIndex = (uint16_t)((writeIndex + 1) % cap);
    if (count < cap) ++count;
    return *this;
  }
};

static Answer ask(const Ring &ring, double epoch, float level) {
  float change = UNTOUCHED;
  const bool has = warmRingChangeOverDay(ring.snaps.data(), ring.cap, ring.count, ring.writeIndex,
                                         ring.legacy, epoch, level, &change);
  if (!has) CHECK(change == UNTOUCHED);
  return Answer{has, change};
}

// A snapshot of the very second a day before the reading: the reading less its level
static void aSnapshotOfThatSecond() {
  Ring ring(8);
  ring.add(T0 - DAY, 30.0f);
  Answer a = ask(ring, T0, 33.5f);
  CHECK(a.has);
  CHECK(a.change == 3.5f);

  // ... whatever else the ring holds, before, between and at the reading's own time
  Ring more(8);
  more.add(T0 - 2 * DAY, 10.0f).add(T0 - DAY - HOUR, 20.0f).add(T0 - DAY, 30.0f);
  more.add(T0 - DAY + HOUR, 31.0f).add(T0 - 12 * HOUR, 32.0f).add(T0, 33.5f);
  a = ask(more, T0, 33.5f);
  CHECK(a.has);
  CHECK(a.change == 3.5f);

  // ... and however far the next reading after it is: a level that is known needs no line
  Ring alone(8);
  alone.add(T0 - 30 * DAY, 5.0f).add(T0 - DAY, 30.0f);
  a = ask(alone, T0, 28.0f);
  CHECK(a.has);
  CHECK(a.change == -2.0f);

  // The day is counted back from the reading, to the second
  Ring second(8);
  second.add(T0 - DAY + 17.0, 30.0f);
  a = ask(second, T0 + 17.0, 33.5f);
  CHECK(a.has);
  CHECK(a.change == 3.5f);
}

// No snapshot of that second: the level on the line between the nearest reading before it and
// the nearest one after it
static void theLineBetweenTwo() {
  // 10 at 30 hours before the reading and 22 at 18 hours before it: 16 a day before it
  Ring ring(8);
  ring.add(T0 - 30 * HOUR, 10.0f).add(T0 - 18 * HOUR, 22.0f);
  Answer a = ask(ring, T0, 25.0f);
  CHECK(a.has);
  CHECK(a.change == 9.0f);

  // The reading's own level takes no part in that: the snapshot after is nearer than it is
  a = ask(ring, T0, 100.0f);
  CHECK(a.has);
  CHECK(a.change == 84.0f);

  // The nearest of several on each side
  Ring several(8);
  several.add(T0 - 50 * HOUR, 1.0f).add(T0 - 30 * HOUR, 10.0f).add(T0 - 18 * HOUR, 22.0f);
  several.add(T0 - 6 * HOUR, 90.0f).add(T0 - HOUR, 95.0f);
  a = ask(several, T0, 25.0f);
  CHECK(a.has);
  CHECK(a.change == 9.0f);

  // A level that falls, and one below zero
  Ring falling(8);
  falling.add(T0 - 30 * HOUR, 4.0f).add(T0 - 18 * HOUR, -8.0f);
  a = ask(falling, T0, -9.5f);
  CHECK(a.has);
  CHECK(a.change == -7.5f);  // -2 a day before it

  // One second before that time is not that second: the line, not the snapshot's level
  Ring near(8);
  near.add(T0 - DAY - 1.0, 10.0f).add(T0 - DAY + 3.0, 14.0f);
  a = ask(near, T0, 14.0f);
  CHECK(a.has);
  CHECK(a.change == 3.0f);  // 11 a day before it

  // Levels as large as a counter's: the line is worked out in double, so a small change keeps
  // its digits (a float holds 1,000,000.33 only to a sixteenth)
  Ring large(8);
  large.add(T0 - 36 * HOUR, 1000000.0f);
  a = ask(large, T0, 1000001.0f);
  CHECK(a.has);
  CHECK_NEAR(a.change, 2.0 / 3.0, 1e-4);
}

// The reading itself is the reading after that time where the ring has none: the ring may not
// hold it (the server shows a reused value, a faulted one and an alarm note's, and files none)
static void theReadingIsTheOneAfter() {
  // 10 at 30 hours before a reading of 40: 16 a day before it
  Ring ring(8);
  ring.add(T0 - 30 * HOUR, 10.0f);
  Answer a = ask(ring, T0, 40.0f);
  CHECK(a.has);
  CHECK(a.change == 24.0f);

  // A snapshot later than the reading is not the reading after that time: the reading is nearer
  Ring later(8);
  later.add(T0 - 30 * HOUR, 10.0f).add(T0 + 2 * HOUR, 500.0f);
  a = ask(later, T0, 40.0f);
  CHECK(a.has);
  CHECK(a.change == 24.0f);

  // The ring's copy of the reading, at the reading's own time, does not stand in for it: the
  // level asked about is the one shown (a current-loop level is worked out again on arrival).
  // 10 at 36 hours before a reading of 34: 18 a day before it
  Ring copy(8);
  copy.add(T0 - 36 * HOUR, 10.0f).add(T0, 50.0f);
  a = ask(copy, T0, 34.0f);
  CHECK(a.has);
  CHECK(a.change == 16.0f);
}

// Nothing at or before that time: the ring does not reach a day back, and there is no figure
static void theRingDoesNotReachBack() {
  Ring empty(8);
  CHECK(!ask(empty, T0, 33.5f).has);

  Ring young(8);
  young.add(T0 - 23 * HOUR, 10.0f).add(T0 - 12 * HOUR, 11.0f).add(T0, 12.0f);
  CHECK(!ask(young, T0, 12.0f).has);

  // One second short of a day
  Ring short1(8);
  short1.add(T0 - DAY + 1.0, 10.0f);
  CHECK(!ask(short1, T0, 12.0f).has);

  // The same ring a day later does reach back
  CHECK(ask(young, T0 + DAY, 12.0f).has);
}

// The two readings around that time may be WARM_DAY_GAP_MAX_SEC apart, a day and a half, and no
// further: where a report did not come, or a site was off, nothing says what the level was
static void theGapLimit() {
  CHECK(WARM_DAY_GAP_MAX_SEC == 36 * HOUR);

  // The reading is the one after: 36 hours and no more between the snapshot and it
  Ring edge(8);
  edge.add(T0 - 36 * HOUR, 10.0f);
  Answer a = ask(edge, T0, 20.0f);
  CHECK(a.has);
  CHECK_NEAR(a.change, 20.0 - (10.0 + 12.0 / 36.0 * 10.0), 1e-5);
  Ring over(8);
  over.add(T0 - 36 * HOUR - 1.0, 10.0f);
  CHECK(!ask(over, T0, 20.0f).has);

  // A snapshot is the one after: 26 hours before that time and 10 after it
  Ring edge2(8);
  edge2.add(T0 - DAY - 26 * HOUR, 10.0f).add(T0 - DAY + 10 * HOUR, 20.0f);
  a = ask(edge2, T0, 21.0f);
  CHECK(a.has);
  CHECK_NEAR(a.change, 21.0 - (10.0 + 26.0 / 36.0 * 10.0), 1e-5);
  Ring over2(8);
  over2.add(T0 - DAY - 26 * HOUR, 10.0f).add(T0 - DAY + 10 * HOUR + 1.0, 20.0f);
  CHECK(!ask(over2, T0, 21.0f).has);

  // A month's silence that ended with the reading, and one that ended an hour before it
  Ring silence(8);
  silence.add(T0 - 30 * DAY, 23.0f);
  CHECK(!ask(silence, T0, 32.5f).has);
  silence.add(T0 - HOUR, 32.4f);
  CHECK(!ask(silence, T0, 32.5f).has);

  // A daily report that never came leaves two readings two days apart: no figure, where the
  // line between them would give half of the two days' change as the day's
  Ring missed(8);
  missed.add(T0 - 3 * DAY, 60.0f).add(T0 - 2 * DAY, 50.0f);
  CHECK(!ask(missed, T0, 30.0f).has);
  // ... also with the minutes that lie between a report and its reading
  Ring missedLate(8);
  missedLate.add(T0 - 2 * DAY - 30 * MINUTE, 50.0f);
  CHECK(!ask(missedLate, T0 + 30 * MINUTE, 30.0f).has);
  // ... and a figure again a day after the reading that did come
  missed.add(T0, 30.0f);
  a = ask(missed, T0 + DAY, 27.0f);
  CHECK(a.has);
  CHECK(a.change == -3.0f);

  // A reading that moves by hours from one day to the next (a site that reads only by
  // daylight): 30 hours and 19 hours between two days' readings
  Ring daylight(8);
  daylight.add(T0 - 3 * DAY + 17 * HOUR, 50.0f).add(T0 - 2 * DAY + 12 * HOUR, 48.0f);
  a = ask(daylight, T0 - DAY + 18 * HOUR, 45.0f);  // 30 hours after the 48, which was at 12:00
  CHECK(a.has);
  CHECK_NEAR(a.change, 45.0 - (48.0 - 3.0 * (6.0 / 30.0)), 1e-5);
  daylight.add(T0 - DAY + 18 * HOUR, 45.0f);
  a = ask(daylight, T0 + 13 * HOUR, 44.0f);  // 19 hours after the 45: the line from the 48 to the 45
  CHECK(a.has);
  CHECK_NEAR(a.change, 44.0 - (48.0 - 3.0 * (25.0 / 30.0)), 1e-5);

  // The limit is on the two readings around that time, not on how old the ring's oldest is
  Ring old(8);
  old.add(T0 - 60 * DAY, 1.0f).add(T0 - 30 * HOUR, 10.0f).add(T0 - 18 * HOUR, 22.0f);
  a = ask(old, T0, 25.0f);
  CHECK(a.has);
  CHECK(a.change == 9.0f);
}

// The ring is not taken to be in time order (copies arrive out of order), is read from its
// oldest entry to its newest wherever its write position stands, and never outside of what it
// holds
static void theRingAsItIsKept() {
  // Filed newest first
  Ring backwards(8);
  backwards.add(T0, 25.0f).add(T0 - 18 * HOUR, 22.0f).add(T0 - 30 * HOUR, 10.0f).add(T0 - 50 * HOUR, 1.0f);
  Answer a = ask(backwards, T0, 25.0f);
  CHECK(a.has);
  CHECK(a.change == 9.0f);

  // A full ring that has started over: the two entries written over are gone. One of them was
  // a snapshot of the second a day before the reading
  Ring wrapped(4);
  wrapped.add(T0 - DAY, 99.0f).add(T0 - 40 * HOUR, 5.0f);
  wrapped.add(T0 - 30 * HOUR, 10.0f).add(T0 - 18 * HOUR, 22.0f).add(T0 - 10 * HOUR, 23.0f).add(T0 - 5 * HOUR, 24.0f);
  CHECK(wrapped.count == 4 && wrapped.writeIndex == 2);
  a = ask(wrapped, T0, 25.0f);
  CHECK(a.has);
  CHECK(a.change == 9.0f);

  // Every entry of a full ring is read, at each place the write position can stand
  for (uint16_t turn = 0; turn < 5; ++turn) {
    for (uint16_t which = 0; which < 5; ++which) {
      Ring full(5);
      for (uint16_t i = 0; i < turn; ++i) full.add(T0 - 2 * HOUR, 70.0f);  // written over below
      for (uint16_t i = 0; i < 5; ++i) {
        if (i == which) full.add(T0 - DAY, 30.0f);
        else full.add(T0 - HOUR - i, 70.0f);
      }
      a = ask(full, T0, 33.5f);
      CHECK(a.has);
      CHECK(a.change == 3.5f);
    }
  }

  // A ring that is not full, whose entries do not start at the array's start (they do after
  // the server has dropped old ones): only its `count` newest places are read. The places
  // outside hold a snapshot of the very second, which must count for nothing.
  Ring window(6);
  for (TelemetrySnapshot &snap : window.snaps) snap = TelemetrySnapshot{T0 - DAY, 99.0f, 0.0f};
  window.snaps[1] = TelemetrySnapshot{T0 - 30 * HOUR, 10.0f, 0.0f};
  window.snaps[2] = TelemetrySnapshot{T0 - 18 * HOUR, 22.0f, 0.0f};
  window.snaps[3] = TelemetrySnapshot{T0 - 6 * HOUR, 24.0f, 0.0f};
  window.count = 3;
  window.writeIndex = 4;
  a = ask(window, T0, 25.0f);
  CHECK(a.has);
  CHECK(a.change == 9.0f);
  // ... and the same across the array's end
  Ring across(6);
  for (TelemetrySnapshot &snap : across.snaps) snap = TelemetrySnapshot{T0 - DAY, 99.0f, 0.0f};
  across.snaps[5] = TelemetrySnapshot{T0 - 30 * HOUR, 10.0f, 0.0f};
  across.snaps[0] = TelemetrySnapshot{T0 - 18 * HOUR, 22.0f, 0.0f};
  across.count = 2;
  across.writeIndex = 1;
  a = ask(across, T0, 25.0f);
  CHECK(a.has);
  CHECK(a.change == 9.0f);

  // A count beyond the ring's size (a damaged one) reads the ring once and nothing past it
  Ring damaged(4);
  damaged.add(T0 - 30 * HOUR, 10.0f).add(T0 - 18 * HOUR, 22.0f);
  damaged.count = 9;
  a = ask(damaged, T0, 25.0f);
  CHECK(a.has);
  CHECK(a.change == 9.0f);
  damaged.count = 0xFFFF;
  a = ask(damaged, T0, 25.0f);
  CHECK(a.has);
  CHECK(a.change == 9.0f);

  // A ring of one place, and one that holds nothing
  Ring one(1);
  one.add(T0 - 2 * DAY, 1.0f).add(T0 - DAY, 30.0f);
  a = ask(one, T0, 33.5f);
  CHECK(a.has);
  CHECK(a.change == 3.5f);
  Ring none(4);
  none.snaps[0] = TelemetrySnapshot{T0 - DAY, 30.0f, 0.0f};  // in the array, not in the ring
  CHECK(!ask(none, T0, 33.5f).has);
}

// A snapshot without a time or without a level is no reading
static void whatIsNoReading() {
  // Each of these stands at a place where it would change the figure if it counted: at that
  // second, or nearer to it than the two readings that count
  const double noTime[] = {0.0, -1.0, -T0, (double)NOT_A_NUMBER, -(double)INFINITE};
  for (double timestamp : noTime) {
    Ring ring(8);
    ring.add(timestamp, 99.0f).add(T0 - 30 * HOUR, 10.0f).add(T0 - 18 * HOUR, 22.0f).add(timestamp, 99.0f);
    const Answer a = ask(ring, T0, 25.0f);
    CHECK(a.has);
    CHECK(a.change == 9.0f);
  }
  const float noLevel[] = {NOT_A_NUMBER, INFINITE, -INFINITE};
  for (float level : noLevel) {
    Ring ring(8);
    ring.add(T0 - DAY, level).add(T0 - 30 * HOUR, 10.0f).add(T0 - 25 * HOUR, level);
    ring.add(T0 - 23 * HOUR, level).add(T0 - 18 * HOUR, 22.0f);
    const Answer a = ask(ring, T0, 25.0f);
    CHECK(a.has);
    CHECK(a.change == 9.0f);

    // Alone, they are no history at all
    Ring only(8);
    only.add(T0 - DAY, level);
    CHECK(!ask(only, T0, 25.0f).has);
  }
  // A time in the far future is after the reading, and stays out as any later snapshot does
  Ring future(8);
  future.add((double)INFINITE, 99.0f).add(T0 - DAY, 30.0f);
  const Answer a = ask(future, T0, 33.5f);
  CHECK(a.has);
  CHECK(a.change == 3.5f);
}

// Of two snapshots with one time the one filed first counts: the one the ring itself keeps
// (warmRingHasAcquisition() has the server drop the second)
static void twoOfOneTime() {
  // ... at that second
  Ring exact(8);
  exact.add(T0 - DAY, 30.0f).add(T0 - DAY, 80.0f);
  Answer a = ask(exact, T0, 33.5f);
  CHECK(a.has);
  CHECK(a.change == 3.5f);

  // ... before it
  Ring before(8);
  before.add(T0 - 30 * HOUR, 10.0f).add(T0 - 30 * HOUR, 70.0f).add(T0 - 18 * HOUR, 22.0f);
  a = ask(before, T0, 25.0f);
  CHECK(a.has);
  CHECK(a.change == 9.0f);

  // ... after it
  Ring after(8);
  after.add(T0 - 30 * HOUR, 10.0f).add(T0 - 18 * HOUR, 22.0f).add(T0 - 18 * HOUR, 90.0f);
  a = ask(after, T0, 25.0f);
  CHECK(a.has);
  CHECK(a.change == 9.0f);
}

// A reading without a time or without a level has no figure, and nothing is read through a
// pointer that is not there
static void aReadingThatIsNone() {
  Ring ring(8);
  ring.add(T0 - 2 * DAY, 20.0f).add(T0 - DAY, 30.0f).add(1.0, 5.0f);

  // No level
  CHECK(!ask(ring, T0, NOT_A_NUMBER).has);
  CHECK(!ask(ring, T0, INFINITE).has);
  CHECK(!ask(ring, T0, -INFINITE).has);

  // No time: 0 (a record that no report has dated), before 1970, not a number, without end
  CHECK(!ask(ring, 0.0, 33.5f).has);
  CHECK(!ask(ring, DAY, 33.5f).has);
  CHECK(!ask(ring, -T0, 33.5f).has);
  CHECK(!ask(ring, (double)NOT_A_NUMBER, 33.5f).has);
  CHECK(!ask(ring, (double)INFINITE, 33.5f).has);
  CHECK(!ask(ring, -(double)INFINITE, 33.5f).has);

  // No ring, and nowhere to put the figure
  float change = UNTOUCHED;
  CHECK(!warmRingChangeOverDay(nullptr, 8, 3, 3, 0, T0, 33.5f, &change));
  CHECK(change == UNTOUCHED);
  CHECK(!warmRingChangeOverDay(ring.snaps.data(), ring.cap, ring.count, ring.writeIndex, 0, T0, 33.5f, nullptr));
  // A ring of no places
  CHECK(!warmRingChangeOverDay(ring.snaps.data(), 0, 0, 0, 0, T0, 33.5f, &change));
  CHECK(change == UNTOUCHED);

  // And with all of it there, a figure
  const Answer a = ask(ring, T0, 33.5f);
  CHECK(a.has);
  CHECK(a.change == 3.5f);
}

// The entries that older firmware saved, the ring's `legacy` oldest, are no readings: one of
// them can be a value sent again, a stand-in or filed at the time it arrived (S-D03)
static void olderFirmwaresEntries() {
  // A ring of nothing but those: no figure, though one of them is of that very second
  Ring all(8);
  all.add(T0 - 30 * HOUR, 10.0f).add(T0 - DAY, 30.0f).add(T0 - 18 * HOUR, 22.0f);
  CHECK(ask(all, T0, 33.5f).has);  // as readings they would give one
  all.legacy = 3;
  CHECK(!ask(all, T0, 33.5f).has);

  // The 0 that such firmware filed for a read that failed, at the second a day before the
  // reading: no rise of the whole level
  Ring zero(8);
  zero.add(T0 - 2 * DAY, 33.0f).add(T0 - DAY, 0.0f);
  zero.legacy = 2;
  CHECK(!ask(zero, T0, 33.5f).has);

  // One of them at that very second and two readings around it: the line between the two
  Ring second(8);
  second.add(T0 - DAY, 99.0f).add(T0 - 30 * HOUR, 10.0f).add(T0 - 18 * HOUR, 22.0f);
  second.legacy = 1;
  Answer a = ask(second, T0, 25.0f);
  CHECK(a.has);
  CHECK(a.change == 9.0f);

  // One of them is not the reading before that time (it is nearer to it than the reading
  // that counts) ...
  Ring before(8);
  before.add(T0 - 25 * HOUR, 99.0f).add(T0 - 30 * HOUR, 10.0f).add(T0 - 18 * HOUR, 22.0f);
  before.legacy = 1;
  a = ask(before, T0, 25.0f);
  CHECK(a.has);
  CHECK(a.change == 9.0f);
  // ... nor the one after it
  Ring after(8);
  after.add(T0 - 20 * HOUR, 99.0f).add(T0 - 30 * HOUR, 10.0f).add(T0 - 18 * HOUR, 22.0f);
  after.legacy = 1;
  a = ask(after, T0, 25.0f);
  CHECK(a.has);
  CHECK(a.change == 9.0f);

  // With the only reading before that time among them, there is none: no figure
  Ring only(8);
  only.add(T0 - 30 * HOUR, 10.0f).add(T0 - 18 * HOUR, 22.0f);
  only.legacy = 1;
  CHECK(!ask(only, T0, 25.0f).has);

  // Just the `legacy` oldest are left out, not one more and not one fewer: of four entries
  // that are each of that very second, the oldest that is a reading counts
  for (uint16_t legacy = 0; legacy <= 5; ++legacy) {
    Ring four(8);
    four.add(T0 - DAY, 10.0f).add(T0 - DAY, 20.0f).add(T0 - DAY, 30.0f).add(T0 - DAY, 40.0f);
    four.legacy = legacy;
    a = ask(four, T0, 50.0f);
    CHECK(a.has == (legacy < 4));
    if (a.has) CHECK(a.change == 50.0f - 10.0f * (float)(legacy + 1));
  }

  // They are the oldest where the ring's entries begin, wherever its write position stands:
  // a full ring that has started over, at each place
  for (uint16_t turn = 0; turn < 5; ++turn) {
    Ring full(5);
    for (uint16_t i = 0; i < turn; ++i) full.add(T0 - 2 * HOUR, 70.0f);  // written over below
    full.add(T0 - DAY, 99.0f).add(T0 - 25 * HOUR, 98.0f);                // older firmware's
    full.add(T0 - 30 * HOUR, 10.0f).add(T0 - 18 * HOUR, 22.0f).add(T0 - HOUR, 24.0f);
    full.legacy = 2;
    a = ask(full, T0, 25.0f);
    CHECK(a.has);
    CHECK(a.change == 9.0f);
    full.legacy = 3;  // the reading before that time too
    CHECK(!ask(full, T0, 25.0f).has);
  }
  // ... and in a ring that is not full and does not start at the array's start
  Ring window(6);
  for (TelemetrySnapshot &snap : window.snaps) snap = TelemetrySnapshot{T0 - DAY, 99.0f, 0.0f};
  window.snaps[4] = TelemetrySnapshot{T0 - DAY, 98.0f, 0.0f};       // older firmware's
  window.snaps[5] = TelemetrySnapshot{T0 - 30 * HOUR, 10.0f, 0.0f};
  window.snaps[0] = TelemetrySnapshot{T0 - 18 * HOUR, 22.0f, 0.0f};
  window.count = 3;
  window.writeIndex = 1;
  window.legacy = 1;
  a = ask(window, T0, 25.0f);
  CHECK(a.has);
  CHECK(a.change == 9.0f);

  // More of them than the ring holds (a damaged count): no entry is a reading, and nothing
  // is read past the ring
  Ring damaged(4);
  damaged.add(T0 - 30 * HOUR, 10.0f).add(T0 - 18 * HOUR, 22.0f);
  damaged.legacy = 3;
  CHECK(!ask(damaged, T0, 25.0f).has);
  damaged.legacy = 0xFFFF;
  CHECK(!ask(damaged, T0, 25.0f).has);
  damaged.count = 0xFFFF;  // a count beyond the ring's size reads the ring once
  CHECK(!ask(damaged, T0, 25.0f).has);
  damaged.legacy = 0;
  CHECK(ask(damaged, T0, 25.0f).has);
}

// The same question answered in another way, for the walk below: from the list of what was
// filed, oldest first, and not from the ring's memory. Its `legacy` first are older firmware's.
static bool changeByTheBook(const std::vector<TelemetrySnapshot> &filed, size_t legacy, double epoch,
                            float level, double *change) {
  if (!std::isfinite(level)) return false;
  const double dayBefore = epoch - 86400.0;
  const TelemetrySnapshot *before = nullptr;
  const TelemetrySnapshot *after = nullptr;
  for (size_t i = legacy; i < filed.size(); ++i) {
    const TelemetrySnapshot &snap = filed[i];
    if (!(snap.timestamp > 0.0) || !std::isfinite(snap.level)) continue;
    if (snap.timestamp <= dayBefore && (!before || snap.timestamp > before->timestamp)) before = &snap;
    if (snap.timestamp > dayBefore && snap.timestamp < epoch && (!after || snap.timestamp < after->timestamp)) {
      after = &snap;
    }
  }
  if (!before) return false;
  if (before->timestamp == dayBefore) {
    *change = (double)level - (double)before->level;
    return true;
  }
  const double afterTime = after ? after->timestamp : epoch;
  const double afterLevel = after ? (double)after->level : (double)level;
  const double apart = afterTime - before->timestamp;
  if (apart > 36.0 * 3600.0) return false;
  const double part = (dayBefore - before->timestamp) / apart;
  *change = (double)level - ((double)before->level + part * (afterLevel - (double)before->level));
  return true;
}

// A fixed pseudo-random sequence (the same on every machine)
static uint32_t gSeed = 20261219u;
static uint32_t nextRandom(uint32_t below) {
  gSeed = gSeed * 1664525u + 1013904223u;
  return (gSeed >> 8) % below;
}

// 300,000 rings of 1 to 9 places, with up to 24 snapshots filed in any order of time at whole
// hours around the day before a reading (so that the same times, that very second and the gap
// limit come up often), some of them no readings, in one ring of four some of the oldest
// entries older firmware's, against the answer by the book
static void aWalkOfRings() {
  long withFigure = 0, without = 0, overGap = 0, exact = 0, olderChanged = 0;
  for (long trial = 0; trial < 300000; ++trial) {
    const uint16_t cap = (uint16_t)(1 + nextRandom(9));
    Ring ring(cap);
    std::vector<TelemetrySnapshot> filed;
    const double epoch = T0 + HOUR * nextRandom(48) + (nextRandom(4) == 0 ? 0.5 : 0.0);
    const double dayBefore = epoch - DAY;
    const uint32_t adds = nextRandom(25);
    // Most trials keep their snapshots near that time, the rest spread them over five days.
    // They are whole hours from it, so that one of that very second comes up often.
    const uint32_t spread = nextRandom(3) == 0 ? 120 : 16;
    const uint32_t hoursBack = spread * 3 / 5;
    for (uint32_t i = 0; i < adds; ++i) {
      double timestamp = dayBefore + HOUR * ((double)nextRandom(spread) - (double)hoursBack);
      float level = (float)nextRandom(41) - 5.0f;
      const uint32_t odd = nextRandom(40);
      if (odd == 0) timestamp = 0.0;
      else if (odd == 1) timestamp = (double)NOT_A_NUMBER;
      else if (odd == 2) level = NOT_A_NUMBER;
      else if (odd == 3) level = INFINITE;
      else if (odd == 4) timestamp = epoch;
      else if (odd == 5) timestamp = epoch + HOUR;
      ring.add(timestamp, level);
      filed.push_back(TelemetrySnapshot{timestamp, level, 0.0f});
      if (filed.size() > cap) filed.erase(filed.begin());
    }
    const float level = (nextRandom(60) == 0) ? NOT_A_NUMBER : (float)nextRandom(41) - 5.0f;
    // Up to two more than the ring holds
    if (nextRandom(4) == 0) ring.legacy = (uint16_t)nextRandom((uint32_t)ring.count + 3);
    double expected = 0.0;
    const bool expectFigure = changeByTheBook(filed, ring.legacy, epoch, level, &expected);
    if (ring.legacy > 0) {
      // How often those entries decide the answer: with them as readings it is another
      double asReadings = 0.0;
      const bool figureAsReadings = changeByTheBook(filed, 0, epoch, level, &asReadings);
      if (figureAsReadings != expectFigure || (expectFigure && fabs(asReadings - expected) > 1e-3)) ++olderChanged;
    }
    float change = UNTOUCHED;
    const bool has = warmRingChangeOverDay(ring.snaps.data(), ring.cap, ring.count, ring.writeIndex,
                                           ring.legacy, epoch, level, &change);
    if (has != expectFigure || (has && !(fabs((double)change - expected) <= 1e-4)) ||
        (!has && change != UNTOUCHED)) {
      ++failures;
      fprintf(stderr, "%s:%d: walk trial %ld: figure %d (%.6f), by the book %d (%.6f)\n", __FILE__, __LINE__,
              trial, (int)has, (double)change, (int)expectFigure, expected);
      if (failures > 20) return;
    }
    ++checks;
    // What the ring holds as readings: not older firmware's entries
    std::vector<TelemetrySnapshot> readings;
    for (size_t i = ring.legacy; i < filed.size(); ++i) readings.push_back(filed[i]);
    if (has) {
      ++withFigure;
      for (const TelemetrySnapshot &snap : readings) {
        if (snap.timestamp == dayBefore && std::isfinite(snap.level)) {
          ++exact;
          break;
        }
      }
    } else {
      ++without;
      // How many of those had readings on both sides and were refused for the gap alone
      bool anyBefore = false;
      for (const TelemetrySnapshot &snap : readings) {
        if (snap.timestamp > 0.0 && snap.timestamp <= dayBefore && std::isfinite(snap.level)) anyBefore = true;
      }
      if (anyBefore && std::isfinite(level)) ++overGap;
    }
  }
  // The walk has to come by each kind of answer many times, or it shows nothing
  CHECK(withFigure > 50000);
  CHECK(without > 50000);
  CHECK(overGap > 5000);
  CHECK(exact > 5000);
  CHECK(olderChanged > 5000);
  printf("    walk: %ld rings with a figure (%ld from a snapshot of that second), %ld without (%ld for the gap); "
         "older firmware's entries decided %ld\n",
         withFigure, exact, without, overGap, olderChanged);
}

// ---------------------------------------------------------------------------------------------
// The server sketch's own code
// ---------------------------------------------------------------------------------------------

// strlcpy() is not in every PC's C library.
static size_t hostStrlcpy(char *dst, const char *src, size_t size) {
  const size_t length = strlen(src);
  if (size > 0) {
    const size_t copied = (length < size - 1) ? length : size - 1;
    memcpy(dst, src, copied);
    dst[copied] = '\0';
  }
  return length;
}

namespace server {

#include <day_change_common.inc>   // MAX_SENSOR_RECORDS, out of TankAlarm_Common.h
#include <day_change_utils.inc>    // tankalarm_roundTo(), out of TankAlarm_Utils.h
#include <day_change_defines.inc>  // the sizes of the history, out of the sketch
#include <day_change_structs.inc>  // struct SensorRecord and struct SensorHourlyHistory, out of the sketch

// The server's clock, which the filing of a reading asks for (a reading from more than an hour
// ahead of it is not filed)
static double hostNow = 0.0;
static double currentEpoch() { return hostNow; }

// The server's log, which the filing of a reading writes to when it drops one
static int gLogLines = 0;
static void addServerSerialLog(const char *message, const char *level, const char *source) {
  (void)message;
  (void)level;
  (void)source;
  ++gLogLines;
}

#define strlcpy hostStrlcpy
#include <day_change_lifted.inc>  // made by lift_from_sketch.py, in the build folder
#undef strlcpy

#include <day_change_writers.inc>  // made by lift_parts.py: the four blocks that send the figure
#include <day_change_calls.inc>    // made by lift_parts.py: handleDaily()'s call, as dailyEntryFault()
#include <day_change_times.inc>    // made by lift_parts.py: those that give a level or a current its time

}  // namespace server

using namespace server;

// The names in what follows are made up: the repository is public.
static const char *const CLIENT = "dev:860000000000001";
static const char *const OTHER_CLIENT = "dev:860000000000002";

static uint8_t gSensors = 0;  // how many of gSensorRecords the case has made

static void reset() {
  memset(gSensorRecords, 0, sizeof(gSensorRecords));
  gSensors = 0;
  memset(gSensorHistory, 0, sizeof(gSensorHistory));
  gSensorHistoryCount = 0;
  gWarmState = WarmRollupState();
  hostNow = T0 - 60 * DAY;
  hostMillis = 0;
  gLogLines = 0;
  Serial.printed.clear();
}

// A sensor's record as upsertSensorRecord() makes one: all of it 0, but for whose it is, the
// server's clock in the place of a reading's time, and a level that is no number (none yet)
static SensorRecord &newSensor(const char *uid, uint8_t sensorIndex) {
  SensorRecord &rec = gSensorRecords[gSensors++];
  memset(&rec, 0, sizeof(rec));
  hostStrlcpy(rec.clientUid, uid, sizeof(rec.clientUid));
  rec.sensorIndex = sensorIndex;
  rec.currentValue = NAN;
  newRecordValueTime(rec);
  rec.lastUpdateEpoch = hostNow;
  rec.firstSeenEpoch = hostNow;
  return rec;
}

// What the note handlers leave in a sensor's record and its history. They are not lifted as
// a whole (other pull requests change them, and they take most of the sketch with them), so
// these say what each does with a reading, and run the handlers' own statements for what the
// figure hangs on: the one that gives the record the time of its level (telemetryValueTime(),
// alarmValueTime(), dailyValueTime() and unloadValueTime(); alarmLevel() is all of handleAlarm()'s
// `if` around it) and the one of handleDaily() that lets a reading end a fault (dailyEntryFault()).
// They run those too that give the record its 4-20 mA current and the current's time
// (telemetryCurrent(), alarmCurrent(), dailyCurrent()).
// All are made by lift_parts.py.

// The firmware of a client whose notes carry the time of the reading they bring (v2.2.16 or
// later), and of one before it
static const char *const CLIENT_FIRMWARE = "2.3.1";
static const char *const OLDER_FIRMWARE = "2.2.15";

// A note as the server reads one: from its text
static JsonDocument gNoteDoc;
static JsonDocument &noteOf(const std::string &json) {
  gNoteDoc.clear();
  const DeserializationError error = deserializeJson(gNoteDoc, json);
  CHECK(!error);
  return gNoteDoc;
}
// A time as a note's text has it: whole seconds, as a client writes them, where it is whole
static std::string seconds(double epoch) {
  char text[40];
  snprintf(text, sizeof(text), (epoch == floor(epoch)) ? "%.0f" : "%.3f", epoch);
  return text;
}
// The text of a telemetry or an alarm note with a level, taken at `taken`, from a client of
// the firmware `fv`; `more` is what else the note says (it begins with a comma)
static std::string levelNote(double taken, float level, const char *more = "", const char *fv = CLIENT_FIRMWARE) {
  char text[320];
  snprintf(text, sizeof(text), "{\"c\":\"%s\",\"k\":1,\"fv\":\"%s\",\"ot\":\"tank\",\"st\":\"analog\",\"lvl\":%.4f,\"t\":%s%s}",
           CLIENT, fv, (double)level, seconds(taken).c_str(), more);
  return text;
}

// A telemetry note (handleTelemetry()): the record takes the level that the server reads from
// the note, the note's fault or none, and the time at which the note arrived; the handler's
// own statement gives it the time of that level. A fresh reading is filed in the history at
// the time the note has for it.
static void telemetryNote(SensorRecord &rec, const std::string &note, float level, double arrival, bool fresh) {
  if (hostNow < arrival) hostNow = arrival;
  JsonDocument &doc = noteOf(note);
  rec.sensorFault[0] = '\0';
  const char *fault = doc["fault"] | "";
  if (fault[0] != '\0') hostStrlcpy(rec.sensorFault, fault, sizeof(rec.sensorFault));
  telemetryCurrent(&rec, doc);
  rec.currentValue = level;
  telemetryValueTime(&rec, doc);
  rec.lastUpdateEpoch = arrival;
  if (fresh) {
    recordTelemetrySnapshot(rec.clientUid, "Wellsite", rec.sensorIndex, 48.0f, level, 0.0f, doc["t"] | 0.0);
  }
}
// ... with a fresh reading, taken at `taken` (a whole minute from a client since v2.2.16). The
// note reaches the server `noteAfter` later.
static void telemetry(SensorRecord &rec, double taken, float level, double noteAfter = 35.0) {
  telemetryNote(rec, levelNote(taken, level), level, taken + noteAfter, true);
}
// A sensor's entry of a daily report as the server reads one, from its text
static JsonDocument gEntryDoc;
static JsonObject entryOf(const std::string &json) {
  gEntryDoc.clear();
  const DeserializationError error = deserializeJson(gEntryDoc, json);
  CHECK(!error);
  return gEntryDoc.as<JsonObject>();
}
// A reading in a daily report (handleDaily()): the handler's own lines say what becomes of an
// earlier fault and which time the level gets, the record takes the level and, as the time of
// its last update, the time the reading was taken, and the history files the reading at that
// time. The report itself comes later. `entry` is the entry's text.
static void dailyEntry(SensorRecord &rec, const std::string &entry, double taken, float level, double reportAfter) {
  if (hostNow < taken + reportAfter) hostNow = taken + reportAfter;
  const JsonObject t = entryOf(entry);
  dailyCurrent(&rec, t);
  dailyEntryFault(&rec, t);
  rec.currentValue = level;
  dailyValueTime(&rec, t);
  rec.lastUpdateEpoch = taken;
  recordTelemetrySnapshot(rec.clientUid, "Wellsite", rec.sensorIndex, 48.0f, level, 0.0f, t["t"] | 0.0);
}
static void daily(SensorRecord &rec, double taken, float level, double reportAfter = 28.0) {
  dailyEntry(rec, "{\"k\":1,\"st\":\"currentLoop\",\"ma\":14.66,\"t\":" + seconds(taken) + "}", taken, level, reportAfter);
}
// A current-loop sensor's entry of a daily report that is flagged and brings no current
// (handleDaily(), "Fix 8"): the record keeps the level it has, and with it that level's time.
// As the time of its last update it takes the entry's, which is the last good reading's, or
// the report's where the entry has none (`at`). Nothing is filed. `entry` is the entry's text.
static void flaggedDaily(SensorRecord &rec, double at, const char *entry, double reportAfter = 28.0) {
  if (hostNow < at + reportAfter) hostNow = at + reportAfter;
  dailyCurrent(&rec, entryOf(entry));
  dailyEntryFault(&rec, entryOf(entry));
  rec.lastUpdateEpoch = at;
}
// An alarm note (handleAlarm()): the record takes the note's fault or none, and the time at which
// the note arrived. The handler's own lines say whether it takes the level that the server reads
// from the note, with its time, or keeps the one it has. Nothing is filed.
static void alarmNoteOf(SensorRecord &rec, const std::string &note, float level, double arrival) {
  if (hostNow < arrival) hostNow = arrival;
  JsonDocument &doc = noteOf(note);
  rec.sensorFault[0] = '\0';
  const char *fault = doc["fault"] | "";
  if (fault[0] != '\0') hostStrlcpy(rec.sensorFault, fault, sizeof(rec.sensorFault));
  alarmCurrent(&rec, doc);
  alarmLevel(&rec, doc, level);
  rec.lastUpdateEpoch = arrival;
}
// ... with the reading that raised the alarm, taken at `taken`
static void alarmNote(SensorRecord &rec, double taken, float level, double noteAfter = 35.0) {
  alarmNoteOf(rec, levelNote(taken, level, ",\"y\":\"high\",\"th\":40,\"tl\":5"), level, taken + noteAfter);
}
// A reading that the record takes and the history does not file for another reason: a current
// loop's outside of 4 to 20 mA, a value sent again (handleTelemetry()), a level of 0 in a daily
// report (handleDaily()). To the record and the history it is as an alarm note's.
static void shownNotFiled(SensorRecord &rec, double at, float level) { alarmNote(rec, at, level); }
// A telemetry note of a read that failed (handleTelemetry()): the record takes the fault, a
// level that is a stand-in (0 for a current-loop sensor) and the note's time. The note's own
// time is the last good reading's, here of an hour before. Nothing is filed.
static void faultedTelemetry(SensorRecord &rec, double at, const char *fault) {
  const std::string note = std::string("{\"c\":\"") + CLIENT + "\",\"k\":1,\"fv\":\"" + CLIENT_FIRMWARE +
                           "\",\"ot\":\"gas\",\"st\":\"currentLoop\",\"fault\":\"" + fault +
                           "\",\"ma_raw\":0.02,\"ru\":1,\"r\":\"sample\",\"t\":" + seconds(at - HOUR) + "}";
  telemetryNote(rec, note, 0.0f, at, false);
}
// An alarm note without a reading (handleAlarm()): the clear that a client sends when a new
// configuration ends a latched alarm, sensor-recovered, sensor-fault, sensor-stuck. The server
// reads a 0 from it, which is no level.
static void alarmWithoutAReading(SensorRecord &rec, double at, const char *type) {
  const std::string note = std::string("{\"c\":\"") + CLIENT + "\",\"s\":\"Wellsite\",\"k\":1,\"fv\":\"" +
                           CLIENT_FIRMWARE + "\",\"y\":\"" + type + "\",\"rd\":0,\"t\":" + seconds(at) + "}";
  alarmNoteOf(rec, note, 0.0f, at + 20.0);
}
// An unload (handleUnload()): the record takes the level that the tank was emptied to and the
// event's time, and the handler's own statement gives it the time of that level. Nothing is
// filed, and a fault stays as it is. `event` is the note's text.
static void unloadNote(SensorRecord &rec, const std::string &event, float emptiedTo, double arrival) {
  if (hostNow < arrival) hostNow = arrival;
  JsonDocument &doc = noteOf(event);
  double eventEpoch = doc["t"] | 0.0;
  if (eventEpoch <= 0.0) eventEpoch = arrival;
  rec.currentValue = emptiedTo;
  unloadValueTime(&rec, doc);
  rec.lastUpdateEpoch = eventEpoch;
}
// A restart of the server: the registry file keeps a record's level and the time of it, and
// not its fault. saveSensorRegistry()'s own statement writes the time and fillSensorRegistry()'s
// reads it, from the file's text. With `olderFile`, the file is one that a version before this
// field saved: it has the level and the time of the last update ("u"), and no time of the level.
static void restart(SensorRecord &rec, bool olderFile = false) {
  JsonDocument file;
  JsonObject obj = file.to<JsonObject>();
  obj["u"] = (uint32_t)rec.lastUpdateEpoch;
  if (!olderFile) savedValueTime(obj, rec);
  std::string text;
  serializeJson(file, text);
  JsonDocument read;
  const DeserializationError error = deserializeJson(read, text);
  CHECK(!error);
  rec.sensorFault[0] = '\0';
  rec.readingEpoch = -1.0;  // whatever the loader does not write would show
  loadedValueTime(rec, read.as<JsonObject>());
}

// The figure on the sensor's card
static Answer card(const SensorRecord &rec) {
  float change = UNTOUCHED;
  const bool has = sensorChange24h(rec, &change);
  if (!has) CHECK(change == UNTOUCHED);
  return Answer{has, change};
}

static const SensorHourlyHistory *historyOf(const SensorRecord &rec) {
  return findSensorHistory(rec.clientUid, rec.sensorIndex);
}

// Ring::add() above writes a snapshot as the server's own filing does
static void filingIsTheServers() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  Ring ring(MAX_HOURLY_HISTORY_PER_SENSOR);
  // More readings than the ring holds, a minute apart and not in order of time
  for (int i = 0; i < 2 * MAX_HOURLY_HISTORY_PER_SENSOR + 7; ++i) {
    const double taken = T0 + MINUTE * ((i * 37) % 251);
    telemetry(rec, taken, 20.0f + (float)(i % 13));
    ring.add(taken, 20.0f + (float)(i % 13));
  }
  const SensorHourlyHistory *hist = historyOf(rec);
  CHECK(hist != nullptr);
  if (!hist) return;
  CHECK(hist->snapshotCount == ring.count);
  CHECK(hist->writeIndex == ring.writeIndex);
  CHECK(sizeof(hist->snapshots) == ring.snaps.size() * sizeof(TelemetrySnapshot));
  bool same = true;
  for (uint16_t i = 0; i < ring.cap; ++i) {
    same = same && hist->snapshots[i].timestamp == ring.snaps[i].timestamp &&
           hist->snapshots[i].level == ring.snaps[i].level;
  }
  CHECK(same);
}

// The case that was reported, with made-up names and levels near the ones seen: a wellhead
// that was off for a month, back on a Wednesday afternoon, read on demand a few times a day
// beside its daily report at 08:00 UTC.
static void theReportedCase() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  const double day1 = T0, day2 = T0 + DAY, day3 = T0 + 2 * DAY;

  // Before the silence
  daily(rec, day1 - 31 * DAY + 8 * HOUR, 23.1f);
  daily(rec, day1 - 30 * DAY + 8 * HOUR, 23.0f);
  Answer a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, -0.1, 1e-4);

  // Back after a month. The card showed "+9.5 psi/24h" here, and from then on the change since
  // the reading of a month ago. Nothing says what the pressure was the day before.
  telemetry(rec, day1 + 20 * HOUR, 32.5f);
  CHECK(!card(rec).has);
  telemetry(rec, day1 + 21 * HOUR + 19 * MINUTE, 32.6f);
  CHECK(!card(rec).has);
  telemetry(rec, day1 + 23 * HOUR + 19 * MINUTE, 32.6f);
  CHECK(!card(rec).has);
  telemetry(rec, day2 + 1 * HOUR + 19 * MINUTE, 32.7f);
  CHECK(!card(rec).has);
  // The first daily report, and the readings asked for until a day has passed since the
  // client came back
  daily(rec, day2 + 8 * HOUR, 32.9f);
  CHECK(!card(rec).has);
  telemetry(rec, day2 + 17 * HOUR + 19 * MINUTE, 32.9f);
  CHECK(!card(rec).has);
  telemetry(rec, day2 + 19 * HOUR + 19 * MINUTE, 32.0f);
  CHECK(!card(rec).has);

  // A day after the first reading back, the history brackets the day before: the line
  // between 32.6 at 23:19 and 32.7 at 01:19, at 00:19 (the reading's time less a day; the
  // note came 35 seconds after the reading, which moves nothing)
  telemetry(rec, day3 + 19 * MINUTE, 32.1f);
  a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, 32.1 - (32.6 + 0.1 * (3600.0 / 7200.0)), 1e-4);

  // The second daily report: 33.3 against the 32.9 of the report a day before. This is the
  // reading whose card showed "+10.3 psi/24h".
  daily(rec, day3 + 8 * HOUR, 33.3f);
  a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, 0.4, 1e-4);

  // A reading asked for at midday: against the line between the two readings asked for a day
  // before, 32.9 at 17:19 and 32.0 at 19:19
  telemetry(rec, day3 + 18 * HOUR + 19 * MINUTE, 33.7f);
  a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, 33.7 - (32.9 - 0.9 * (3600.0 / 7200.0)), 1e-4);
  CHECK_NEAR(a.change, 1.25, 1e-4);

  // The reading of a month ago is still in the history, and takes no part
  const SensorHourlyHistory *hist = historyOf(rec);
  CHECK(hist && hist->snapshotCount == 12);
  CHECK(gSensorHistoryCount == 1);
}

// A sensor that reports once a day: today's reading less yesterday's, from its second day on
static void onceADay() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  const float levels[] = {40.0f, 38.5f, 37.25f, 47.0f, 45.5f, 45.5f, 44.0f};
  daily(rec, T0 + 8 * HOUR, levels[0]);
  CHECK(!card(rec).has);  // the first day
  for (int day = 1; day < 7; ++day) {
    daily(rec, T0 + day * DAY + 8 * HOUR, levels[day]);
    const Answer a = card(rec);
    CHECK(a.has);
    CHECK(a.change == levels[day] - levels[day - 1]);
  }
  // A level that did not change is a figure too: 0
  daily(rec, T0 + 7 * DAY + 8 * HOUR, 44.0f);
  Answer a = card(rec);
  CHECK(a.has);
  CHECK(a.change == 0.0f);

  // The figure belongs to the reading: it is the same however long ago that reading is
  hostNow += 20 * HOUR;
  a = card(rec);
  CHECK(a.has);
  CHECK(a.change == 0.0f);

  // A reading taken a minute later in the day than the one before, and one a minute earlier:
  // the line between the two days around it, which is nearly the reading of the day before
  daily(rec, T0 + 8 * DAY + 8 * HOUR + MINUTE, 46.0f);  // 44 a day and a minute before
  a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, 46.0 - (44.0 + 2.0 * (60.0 / 86460.0)), 1e-4);
  daily(rec, T0 + 9 * DAY + 8 * HOUR - MINUTE, 50.0f);  // 46 at a day less two minutes before
  a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, 50.0 - (44.0 + 2.0 * (86340.0 / 86460.0)), 1e-4);
}

// A second day that begins a minute short of a day after the first reading: no figure yet,
// and one with the next reading
static void theSecondDayAMinuteEarly() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  daily(rec, T0 + 8 * HOUR, 40.0f);
  daily(rec, T0 + DAY + 8 * HOUR - MINUTE, 38.0f);
  CHECK(!card(rec).has);
  daily(rec, T0 + 2 * DAY + 8 * HOUR, 37.0f);
  const Answer a = card(rec);
  CHECK(a.has);
  // The start of its day is a minute after the 38, on the line from there to the 37 itself
  CHECK_NEAR(a.change, 37.0 - (38.0 - 1.0 * (60.0 / 86460.0)), 1e-4);
}

// A sensor that reports every hour, for five days: every reading less the one 24 hours
// before it, also once its ring has started over (it holds 90)
static void everyHour() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 2);
  float levels[5 * 24];
  for (int hour = 0; hour < 5 * 24; ++hour) {
    // Levels that lie on no line, so that each figure needs the very snapshot of a day before
    // it: with one place of the ring not read, the line between its neighbours says otherwise
    levels[hour] = 20.0f + 0.5f * (float)((hour * 37) % 23);
    daily(rec, T0 + hour * HOUR, levels[hour]);
    const Answer a = card(rec);
    if (hour < 24) {
      CHECK(!a.has);
    } else {
      CHECK(a.has);
      CHECK(a.change == levels[hour] - levels[hour - 24]);
    }
  }
  const SensorHourlyHistory *hist = historyOf(rec);
  CHECK(hist && hist->snapshotCount == MAX_HOURLY_HISTORY_PER_SENSOR && hist->writeIndex == 30);

  // The same from telemetry notes, each of which reaches the server after its reading, by a
  // minute and a half or by most of an hour: every reading less the one 24 hours before it
  // all the same. The day is counted back from the reading, not from the note.
  const double noteAfter[] = {90.0, 10 * MINUTE, 59 * MINUTE};
  for (double after : noteAfter) {
    reset();
    SensorRecord &other = newSensor(CLIENT, 2);
    for (int hour = 0; hour < 5 * 24; ++hour) {
      telemetry(other, T0 + hour * HOUR, levels[hour], after);
      CHECK(other.readingEpoch == T0 + hour * HOUR && other.lastUpdateEpoch == T0 + hour * HOUR + after);
      const Answer a = card(other);
      if (hour < 24) {
        CHECK(!a.has);
      } else {
        CHECK(a.has);
        CHECK(a.change == levels[hour] - levels[hour - 24]);
      }
    }
  }
}

// Readings at odd times, some of them arriving late and out of order
static void oddTimes() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  // A reading of Tuesday 05:00 that arrives after the one of 21:10 (a queue that drained late)
  daily(rec, T0 + 21 * HOUR + 10 * MINUTE, 22.0f);
  daily(rec, T0 + 5 * HOUR, 10.0f);
  // The record now shows the reading that arrived last, the one of 05:00: nothing a day before
  CHECK(!card(rec).has);
  // Wednesday 11:00: 10 at 05:00 and 22 at 21:10, 970 minutes apart; 360 minutes of them by 11:00
  daily(rec, T0 + DAY + 11 * HOUR, 30.0f);
  Answer a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, 30.0 - (10.0 + 12.0 * (360.0 / 970.0)), 1e-4);
  // Wednesday 21:10, to the minute a day after a reading
  daily(rec, T0 + DAY + 21 * HOUR + 10 * MINUTE, 31.0f);
  a = card(rec);
  CHECK(a.has);
  CHECK(a.change == 9.0f);

  // A copy of a reading that the history already holds is not filed again, whatever its level
  const SensorHourlyHistory *hist = historyOf(rec);
  CHECK(hist && hist->snapshotCount == 4);
  daily(rec, T0 + 21 * HOUR + 10 * MINUTE, 99.0f);
  CHECK(hist && hist->snapshotCount == 4);
  daily(rec, T0 + 2 * DAY + 21 * HOUR + 10 * MINUTE, 35.0f);
  a = card(rec);
  CHECK(a.has);
  CHECK(a.change == 4.0f);
}

// A site that goes quiet: no figure for the first day after three days of silence, nor on the
// day after one daily report that never came
static void aSilence() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  daily(rec, T0 + 8 * HOUR, 40.0f);
  daily(rec, T0 + DAY + 8 * HOUR, 39.0f);
  CHECK(card(rec).has);

  // Four days later
  daily(rec, T0 + 5 * DAY + 8 * HOUR, 31.0f);
  CHECK(!card(rec).has);
  telemetry(rec, T0 + 5 * DAY + 15 * HOUR, 30.5f);
  CHECK(!card(rec).has);
  // A day after the first reading back
  daily(rec, T0 + 6 * DAY + 8 * HOUR, 30.0f);
  Answer a = card(rec);
  CHECK(a.has);
  CHECK(a.change == -1.0f);

  // The report of the next day never comes. The line from the 30 to the 26 would say -2.0,
  // which is what the level did in a day only if it fell evenly: no figure
  daily(rec, T0 + 8 * DAY + 8 * HOUR, 26.0f);
  CHECK(!card(rec).has);
  // ... nor for a reading asked for that afternoon
  telemetry(rec, T0 + 8 * DAY + 15 * HOUR, 25.5f);
  CHECK(!card(rec).has);
  // ... and one again with the next day's report
  daily(rec, T0 + 9 * DAY + 8 * HOUR, 25.0f);
  a = card(rec);
  CHECK(a.has);
  CHECK(a.change == -1.0f);
}

// A sensor at rest outside of what the history takes: a current loop under 4 mA, whose level
// shows as 0 and is not filed. The first day's figure is the fall from the last level filed.
// After that the history has nothing for a day earlier, and no figure is made up from the
// level of two days before.
static void atRestAndNotFiled() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  daily(rec, T0 + 8 * HOUR, 33.0f);
  daily(rec, T0 + DAY + 8 * HOUR, 33.5f);
  // Down to nothing that afternoon; the next three daily readings are shown and not filed
  shownNotFiled(rec, T0 + 2 * DAY + 8 * HOUR, 0.0f);
  Answer a = card(rec);
  CHECK(a.has);
  CHECK(a.change == -33.5f);
  shownNotFiled(rec, T0 + 3 * DAY + 8 * HOUR, 0.0f);
  CHECK(!card(rec).has);  // the line from the 33.5 of two days before would say -16.75
  shownNotFiled(rec, T0 + 4 * DAY + 8 * HOUR, 0.0f);
  CHECK(!card(rec).has);
  // Back in range: the first reading filed has no figure, the one a day after it has
  daily(rec, T0 + 5 * DAY + 8 * HOUR, 12.0f);
  CHECK(!card(rec).has);
  daily(rec, T0 + 6 * DAY + 8 * HOUR, 14.0f);
  a = card(rec);
  CHECK(a.has);
  CHECK(a.change == 2.0f);
}

// A reading that the history does not hold: an alarm note's level, at the time that reading
// was taken
static void aReadingThatWasNotFiled() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  daily(rec, T0 + 8 * HOUR, 40.0f);
  daily(rec, T0 + DAY + 8 * HOUR, 30.0f);
  // Two hours after the second report: 40 falling to 30 over the day before, 39.1666 by 10:00
  alarmNote(rec, T0 + DAY + 10 * HOUR, 12.0f);
  Answer a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, 12.0 - (40.0 - 10.0 * (2.0 / 24.0)), 1e-4);
  CHECK(historyOf(rec) && historyOf(rec)->snapshotCount == 2);
  // ... and the same when the note reaches the server five hours after that reading
  alarmNote(rec, T0 + DAY + 10 * HOUR, 12.0f, 5 * HOUR);
  a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, 12.0 - (40.0 - 10.0 * (2.0 / 24.0)), 1e-4);

  // An alarm note on the day after a single reading: the reading itself is the one after
  reset();
  SensorRecord &single = newSensor(CLIENT, 1);
  daily(single, T0 + 8 * HOUR, 40.0f);
  alarmNote(single, T0 + DAY + 14 * HOUR, 10.0f);  // 30 hours later: 34 a day before the reading
  a = card(single);
  CHECK(a.has);
  CHECK_NEAR(a.change, 10.0 - 34.0, 1e-4);
}

// A faulted reading has no figure: its level is a stand-in, and the cards show the fault in
// its place
static void aFaultedReading() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  daily(rec, T0 + 8 * HOUR, 33.0f);
  daily(rec, T0 + DAY + 8 * HOUR, 33.5f);
  CHECK(card(rec).has);
  faultedTelemetry(rec, T0 + DAY + 9 * HOUR, "read_fail");
  CHECK(!card(rec).has);
  // Whatever the fault is called
  faultedTelemetry(rec, T0 + DAY + 9 * HOUR, "x");
  CHECK(!card(rec).has);
  // The next good reading has one again
  telemetry(rec, T0 + DAY + 10 * HOUR, 33.6f);
  const Answer a = card(rec);
  CHECK(a.has);
  CHECK(a.change > 0.5f && a.change < 0.6f);
}

// A fault that a telemetry note left ends with the sensor's next healthy reading, also when a
// daily report brings it. The daily handler never touched the fault, so the card showed FAULT
// through every healthy daily reading until the sensor's next telemetry, and there would have
// been no figure for as long. The handler's own line (dailyEntryFault()) and the function it
// calls (dailyReadingEndsFault()) are the sketch's.
static void aFaultThenADailyReading() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  hostStrlcpy(rec.sensorType, "currentLoop", sizeof(rec.sensorType));
  daily(rec, T0 + 8 * HOUR, 33.0f);
  daily(rec, T0 + DAY + 8 * HOUR, 33.5f);
  CHECK(card(rec).has);

  // A read that failed, asked for in the afternoon
  faultedTelemetry(rec, T0 + DAY + 15 * HOUR, "read_fail");
  CHECK_TEXT(rec.sensorFault, "read_fail");
  CHECK(!card(rec).has);

  // The night's report says the sensor still fails: flagged, with the fault and no current.
  // The record keeps its level and its fault.
  flaggedDaily(rec, T0 + DAY + 8 * HOUR,
               "{\"k\":1,\"st\":\"currentLoop\",\"fault\":\"read_fail\",\"ma_raw\":0.02,\"sf\":1,\"ru\":1,"
               "\"t\":1797494400}");
  CHECK_TEXT(rec.sensorFault, "read_fail");
  CHECK(!card(rec).has);

  // The next night's report brings a healthy reading: the fault is over, and the figure is
  // that reading against the one of two days before... which is too far back. A day later
  // there is one again.
  daily(rec, T0 + 3 * DAY + 8 * HOUR, 33.9f);
  CHECK_TEXT(rec.sensorFault, "");
  CHECK(!card(rec).has);
  daily(rec, T0 + 4 * DAY + 8 * HOUR, 34.0f);
  Answer a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, 0.1, 1e-4);

  // A fault in the afternoon and a healthy reading in the next report: the figure of that
  // reading, against the report of the day before
  faultedTelemetry(rec, T0 + 4 * DAY + 15 * HOUR, "open_loop");
  CHECK(!card(rec).has);
  daily(rec, T0 + 5 * DAY + 8 * HOUR, 34.4f);
  CHECK_TEXT(rec.sensorFault, "");
  a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, 0.4, 1e-4);

  // The fault goes the way of the level, in the order in which the notes are handled: the
  // server handles a poll's telemetry notes before its daily reports. A report that was built
  // before a faulted note and comes in with it gives the record its own reading back (level
  // and time), and that reading has no fault. The figure is that reading's.
  faultedTelemetry(rec, T0 + 6 * DAY + 8 * HOUR + 19 * 60, "read_fail");
  CHECK(!card(rec).has);
  daily(rec, T0 + 6 * DAY + 8 * HOUR, 34.9f);
  CHECK_TEXT(rec.sensorFault, "");
  CHECK(rec.currentValue == 34.9f && rec.lastUpdateEpoch == T0 + 6 * DAY + 8 * HOUR);
  CHECK(rec.readingEpoch == T0 + 6 * DAY + 8 * HOUR);
  a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, 0.5, 1e-4);

  // What ends a fault and what does not, by the entry. Each is asked of the function and of
  // the handler's line.
  const char *const healthy[] = {
      "{}",
      "{\"k\":1,\"st\":\"currentLoop\",\"ma\":14.66,\"t\":1797408000}",
      "{\"k\":1,\"lvl\":0,\"cap\":48}",       // a level of 0 is a reading
      "{\"k\":1,\"sf\":0,\"ru\":0}",          // flags that say no
      "{\"k\":1,\"fault\":null}",              // no fault
  };
  const char *const flagged[] = {
      "{\"k\":1,\"sf\":1}",
      "{\"k\":1,\"ru\":1}",
      "{\"k\":1,\"sf\":1,\"ru\":1}",
      "{\"k\":1,\"sf\":0,\"ru\":1}",
      "{\"k\":1,\"sf\":2}",
      "{\"k\":1,\"ru\":2}",
      "{\"k\":1,\"fault\":\"read_fail\"}",     // a fault of its own, without a flag
      "{\"k\":1,\"fault\":\"\"}",              // ... also one without a name
      "{\"k\":1,\"st\":\"currentLoop\",\"fault\":\"read_fail\",\"ma_raw\":0.02,\"ru\":1}",
      "{\"k\":1,\"ma\":14.66,\"ru\":1}",       // a current with a flag: an older client's
  };
  for (const char *entry : healthy) {
    hostStrlcpy(rec.sensorFault, "read_fail", sizeof(rec.sensorFault));
    dailyReadingEndsFault(rec, entryOf(entry));
    CHECK_TEXT(rec.sensorFault, "");
    hostStrlcpy(rec.sensorFault, "read_fail", sizeof(rec.sensorFault));
    dailyEntryFault(&rec, entryOf(entry));
    CHECK_TEXT(rec.sensorFault, "");
    // ... and a record without a fault stays without
    dailyEntryFault(&rec, entryOf(entry));
    CHECK_TEXT(rec.sensorFault, "");
  }
  for (const char *entry : flagged) {
    hostStrlcpy(rec.sensorFault, "read_fail", sizeof(rec.sensorFault));
    dailyReadingEndsFault(rec, entryOf(entry));
    CHECK_TEXT(rec.sensorFault, "read_fail");
    dailyEntryFault(&rec, entryOf(entry));
    CHECK_TEXT(rec.sensorFault, "read_fail");
    // It sets none either: the record keeps the last good level for such an entry, which a
    // fault on the card would hide
    rec.sensorFault[0] = '\0';
    dailyReadingEndsFault(rec, entryOf(entry));
    dailyEntryFault(&rec, entryOf(entry));
    CHECK_TEXT(rec.sensorFault, "");
  }

  // The fault of the sensor that the entry is of
  SensorRecord &other = newSensor(CLIENT, 2);
  hostStrlcpy(rec.sensorFault, "read_fail", sizeof(rec.sensorFault));
  hostStrlcpy(other.sensorFault, "open_loop", sizeof(other.sensorFault));
  dailyEntryFault(&rec, entryOf("{\"k\":1,\"ma\":14.66}"));
  CHECK_TEXT(rec.sensorFault, "");
  CHECK_TEXT(other.sensorFault, "open_loop");
  // ... and the other way round
  hostStrlcpy(rec.sensorFault, "read_fail", sizeof(rec.sensorFault));
  dailyEntryFault(&other, entryOf("{\"k\":2,\"ma\":9.5}"));
  CHECK_TEXT(other.sensorFault, "");
  CHECK_TEXT(rec.sensorFault, "read_fail");
  // Nothing else of the record: in one whose every byte is 1, a 0 or an empty text written
  // anywhere shows. A healthy entry ends the fault text and leaves the rest, a flagged one
  // leaves all of it.
  SensorRecord ones;
  memset(&ones, 1, sizeof(ones));
  SensorRecord filled;
  memset(&filled, 1, sizeof(filled));
  dailyEntryFault(&filled, entryOf("{\"k\":1,\"sf\":1,\"fault\":\"read_fail\"}"));
  CHECK(memcmp(&filled, &ones, sizeof(filled)) == 0);
  dailyEntryFault(&filled, entryOf("{\"k\":1,\"ma\":14.66}"));
  CHECK(filled.sensorFault[0] == '\0');
  filled.sensorFault[0] = 1;
  CHECK(memcmp(&filled, &ones, sizeof(filled)) == 0);

  // A flagged entry on a record without a fault: the level and the figure it had
  reset();
  SensorRecord &kept = newSensor(CLIENT, 1);
  hostStrlcpy(kept.sensorType, "currentLoop", sizeof(kept.sensorType));
  daily(kept, T0 + 8 * HOUR, 33.0f);
  daily(kept, T0 + DAY + 8 * HOUR, 33.5f);
  flaggedDaily(kept, T0 + DAY + 8 * HOUR, "{\"k\":1,\"st\":\"currentLoop\",\"fault\":\"read_fail\",\"ru\":1}", DAY);
  CHECK_TEXT(kept.sensorFault, "");
  CHECK(kept.currentValue == 33.5f);
  a = card(kept);
  CHECK(a.has);
  CHECK(a.change == 0.5f);
  // ... also where the entry has no time of its own and the record's last update becomes the
  // report's, a day and a half after the level it keeps: the level's own time stays, and the
  // day is counted back from there. Counted back from the last update, the figure was the
  // level against itself.
  flaggedDaily(kept, T0 + 2 * DAY + 20 * HOUR, "{\"k\":1,\"st\":\"currentLoop\",\"fault\":\"read_fail\",\"ru\":1}");
  CHECK(kept.currentValue == 33.5f && kept.lastUpdateEpoch == T0 + 2 * DAY + 20 * HOUR);
  CHECK(kept.readingEpoch == T0 + DAY + 8 * HOUR);
  a = card(kept);
  CHECK(a.has);
  CHECK(a.change == 0.5f);
}

// A float switch has a state and no level: no figure, whatever its history holds. The cards
// of the dashboard and the Viewer show none for one, and the site page showed what it was
// sent ("+1.0 in/24h"). Every other kind of sensor has its figure.
static void aFloatSwitch() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  hostStrlcpy(rec.sensorType, "digital", sizeof(rec.sensorType));
  daily(rec, T0 + 8 * HOUR, 1.0f);
  daily(rec, T0 + DAY + 8 * HOUR, 1.0f);
  CHECK(!card(rec).has);
  telemetry(rec, T0 + DAY + 12 * HOUR, 0.0f);
  CHECK(!card(rec).has);

  // The same record and history under each other kind, and under names that are not that one
  const char *const kinds[] = {"", "analog", "currentLoop", "pulse", "Digital", "digital2", "digita"};
  for (const char *kind : kinds) {
    hostStrlcpy(rec.sensorType, kind, sizeof(rec.sensorType));
    const Answer a = card(rec);
    CHECK(a.has);
    CHECK(a.change == -1.0f);
  }
}

// A sensor that files more readings in a day than its history holds (90): the history never
// reaches a day back, and there is no figure. At 72 a day it does.
static void moreThanTheRingHolds() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 3);
  for (int i = 0; i < 3 * 96; ++i) {  // every 15 minutes for three days
    telemetry(rec, T0 + i * 15 * MINUTE, 20.0f + (float)(i % 7));
    CHECK(!card(rec).has);
  }
  const SensorHourlyHistory *hist = historyOf(rec);
  CHECK(hist && hist->snapshotCount == MAX_HOURLY_HISTORY_PER_SENSOR);
  CHECK(hist && hist->snapshots[hist->writeIndex].timestamp > rec.readingEpoch - DAY);  // its oldest

  reset();
  SensorRecord &slower = newSensor(CLIENT, 3);
  float levels[3 * 72];
  for (int i = 0; i < 3 * 72; ++i) {  // every 20 minutes
    levels[i] = 20.0f + (float)(i % 7);
    telemetry(slower, T0 + i * 20 * MINUTE, levels[i]);
    const Answer a = card(slower);
    CHECK(a.has == (i >= 72));
    // The reading of a day before is the ring's oldest but one
    if (a.has && i >= 72) CHECK(a.change == levels[i] - levels[i - 72]);
  }
}

// A sensor without a history: a new record, a sensor whose readings are not filed, and one
// beyond the sensors that the server keeps a history for
static void noHistory() {
  reset();
  // A record that no reading has reached yet: it has no level. Asking does not make a history
  // for it.
  hostNow = T0;
  SensorRecord &fresh = newSensor(CLIENT, 1);
  CHECK(!card(fresh).has);
  CHECK(gSensorHistoryCount == 0);
  CHECK(findSensorHistory(CLIENT, 1) == nullptr);
  CHECK(gSensorHistoryCount == 0);

  // Nor has a new record of a sensor that the server has a history for (one that a full
  // registry dropped, and that a note without a reading made again)
  SensorRecord &known = newSensor(CLIENT, 9);
  daily(known, T0 + HOUR, 12.0f);
  daily(known, T0 + DAY + HOUR, 14.0f);
  CHECK(card(known).has && card(known).change == 2.0f);
  SensorRecord &again = newSensor(CLIENT, 9);
  CHECK(historyOf(again) != nullptr && !card(again).has);
  CHECK(isnan(again.currentValue) && again.readingEpoch == 0.0);
  daily(again, T0 + 2 * DAY + HOUR, 15.0f);
  CHECK(card(again).has && card(again).change == 1.0f);
  reset();
  hostNow = T0;
  newSensor(CLIENT, 1);  // `fresh` again

  // Its first reading. The card showed the whole level as the day's change here ("+33.3").
  telemetry(fresh, T0 + HOUR, 33.3f);
  CHECK(!card(fresh).has);
  // ... and its readings of the first 24 hours, also the one 23 hours after the first, with
  // another in between
  telemetry(fresh, T0 + 3 * HOUR, 33.4f);
  CHECK(!card(fresh).has);
  telemetry(fresh, T0 + 24 * HOUR, 33.5f);
  CHECK(!card(fresh).has);
  // 24 hours after the first, there is one
  telemetry(fresh, T0 + 25 * HOUR, 33.6f);
  CHECK(card(fresh).has);

  // Readings without a time of their own are not filed (an old client's): no figure, however
  // many days of them. The record has no time for its level either.
  reset();
  SensorRecord &undated = newSensor(CLIENT, 1);
  for (int day = 0; day < 4; ++day) {
    const double arrival = T0 + day * DAY + 8 * HOUR;
    telemetryNote(undated, "{\"c\":\"dev:860000000000001\",\"k\":1,\"st\":\"analog\",\"lvl\":40}", 40.0f - day, arrival, true);
    CHECK(undated.currentValue == 40.0f - day && undated.lastUpdateEpoch == arrival && undated.readingEpoch == 0.0);
    CHECK(!card(undated).has);
  }
  const SensorHourlyHistory *hist = historyOf(undated);
  CHECK(hist && hist->snapshotCount == 0);  // a history that holds nothing
  // ... nor with a time for the level that no note gave it, while the history holds nothing
  undated.readingEpoch = undated.lastUpdateEpoch;
  CHECK(!card(undated).has);

  // The server keeps a history for MAX_HISTORY_SENSORS sensors. The next one has none.
  reset();
  hostMillis = 400000;  // the server says so once in five minutes
  for (int k = 1; k <= MAX_HISTORY_SENSORS + 1; ++k) {
    SensorRecord &rec = newSensor(CLIENT, (uint8_t)k);
    daily(rec, T0 + 8 * HOUR, 40.0f);
    daily(rec, T0 + DAY + 8 * HOUR, 30.0f + k);
  }
  CHECK(gSensorHistoryCount == MAX_HISTORY_SENSORS);
  CHECK(gLogLines == 1);
  for (int k = 1; k <= MAX_HISTORY_SENSORS; ++k) {
    const Answer a = card(gSensorRecords[k - 1]);
    CHECK(a.has);
    CHECK(a.change == (float)k - 10.0f);
  }
  CHECK(!card(gSensorRecords[MAX_HISTORY_SENSORS]).has);
  CHECK(gSensorHistoryCount == MAX_HISTORY_SENSORS);
}

// Each sensor's figure comes from its own history: the client and the sensor's number both
// say whose it is
static void whoseHistory() {
  reset();
  SensorRecord &first = newSensor(CLIENT, 1);
  SensorRecord &second = newSensor(CLIENT, 2);
  SensorRecord &elsewhere = newSensor(OTHER_CLIENT, 1);
  daily(first, T0 + 8 * HOUR, 40.0f);
  daily(second, T0 + 8 * HOUR, 10.0f);
  daily(elsewhere, T0 + 8 * HOUR, 70.0f);
  daily(first, T0 + DAY + 8 * HOUR, 41.0f);
  daily(second, T0 + DAY + 8 * HOUR, 12.0f);
  daily(elsewhere, T0 + DAY + 8 * HOUR, 67.0f);
  CHECK(card(first).change == 1.0f);
  CHECK(card(second).change == 2.0f);
  CHECK(card(elsewhere).change == -3.0f);

  CHECK(gSensorHistoryCount == 3);
  CHECK(findSensorHistory(CLIENT, 1) == &gSensorHistory[0]);
  CHECK(findSensorHistory(CLIENT, 2) == &gSensorHistory[1]);
  CHECK(findSensorHistory(OTHER_CLIENT, 1) == &gSensorHistory[2]);
  // Neither part alone finds one
  CHECK(findSensorHistory(OTHER_CLIENT, 2) == nullptr);
  CHECK(findSensorHistory(CLIENT, 3) == nullptr);
  CHECK(findSensorHistory("dev:86000000000000", 1) == nullptr);  // a client's id, a digit short
  CHECK(findSensorHistory("", 1) == nullptr);
  CHECK(gSensorHistoryCount == 3);
  // A history that was let go (the count is what says how many there are) is not found
  gSensorHistoryCount = 2;
  CHECK(findSensorHistory(OTHER_CLIENT, 1) == nullptr);
  CHECK(!card(elsewhere).has);
}

// What pruneHotTierIfNeeded() leaves of a ring of which it keeps the newest `keep` snapshots:
// those at the array's start, oldest first, the count and the write position after them, and
// the places past them as they were. Those still hold snapshots, which are no longer the
// ring's.
static void packRing(SensorHourlyHistory &hist, uint16_t keep) {
  std::vector<TelemetrySnapshot> kept;
  for (uint16_t j = (uint16_t)(hist.snapshotCount - keep); j < hist.snapshotCount; ++j) {
    kept.push_back(hist.snapshots[(hist.writeIndex + 2 * MAX_HOURLY_HISTORY_PER_SENSOR - hist.snapshotCount + j) %
                                  MAX_HOURLY_HISTORY_PER_SENSOR]);
  }
  for (uint16_t j = 0; j < keep; ++j) hist.snapshots[j] = kept[j];
  hist.snapshotCount = keep;
  hist.writeIndex = (uint16_t)(keep % MAX_HOURLY_HISTORY_PER_SENSOR);
}

// A ring as the server leaves it after it has dropped old snapshots, or read its saved copy
// at a start: its entries moved to the array's start, oldest first
static void aRingThatWasPacked() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  for (int hour = 0; hour < 100; ++hour) daily(rec, T0 + hour * HOUR, 10.0f + (float)(hour % 7));
  const Answer before = card(rec);
  CHECK(before.has);
  CHECK(before.change == (float)(99 % 7) - (float)(75 % 7));

  SensorHourlyHistory *hist = &gSensorHistory[0];
  CHECK(hist->snapshotCount == 90 && hist->writeIndex == 10);
  // The newest 40
  packRing(*hist, 40);
  CHECK(hist->snapshotCount == 40 && hist->writeIndex == 40);
  CHECK(hist->snapshots[0].timestamp == T0 + 60 * HOUR && hist->snapshots[39].timestamp == T0 + 99 * HOUR);
  const Answer after = card(rec);
  CHECK(after.has);
  CHECK(after.change == before.change);

  // With only the newest 24 kept, the reading of a day before (hour 75) is no longer the
  // ring's. The array still holds it, in a place past the count, which is not read.
  packRing(*hist, 24);
  CHECK(hist->snapshots[0].timestamp == T0 + 76 * HOUR && hist->snapshotCount == 24);
  bool stillThere = false;
  for (uint16_t j = 24; j < MAX_HOURLY_HISTORY_PER_SENSOR; ++j) {
    stillThere = stillThere || hist->snapshots[j].timestamp == T0 + 75 * HOUR;
  }
  CHECK(stillThere);
  CHECK(!card(rec).has);
}

// A history that older firmware saved. loadHotTierSnapshot() counts its entries as the
// history's legacyCount: any of them can be a value sent again, a stand-in or filed at the time
// it arrived. They are no readings for the figure, so the first one comes a day after the
// first reading that this firmware filed.
static void olderFirmwaresHistory() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  daily(rec, T0 + 8 * HOUR, 33.0f);
  daily(rec, T0 + DAY + 8 * HOUR, 33.2f);
  CHECK(card(rec).has);
  SensorHourlyHistory *hist = &gSensorHistory[0];
  // As that firmware filed a read that failed, and as the update's first start leaves the
  // history that it reads
  hist->snapshots[1].level = 0.0f;
  hist->legacyCount = hist->snapshotCount;
  CHECK(!card(rec).has);

  // The first reading after the update, a day after that 0. As a reading the 0 would make
  // the figure the whole level ("+33.4").
  daily(rec, T0 + 2 * DAY + 8 * HOUR, 33.4f);
  CHECK(hist->snapshotCount == 3 && hist->legacyCount == 2);
  CHECK(!card(rec).has);
  // ... and one asked for at midday, between two of those entries and the new one
  telemetry(rec, T0 + 2 * DAY + 18 * HOUR, 33.6f);
  CHECK(!card(rec).has);
  // A day after the first reading that this firmware filed, there is a figure
  daily(rec, T0 + 3 * DAY + 8 * HOUR, 33.5f);
  Answer a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, 0.1, 1e-4);

  // Another sensor's history, which this firmware filed, has its figure all along
  SensorRecord &newer = newSensor(CLIENT, 2);
  daily(newer, T0 + 2 * DAY + 8 * HOUR, 10.0f);
  daily(newer, T0 + 3 * DAY + 8 * HOUR, 12.0f);
  CHECK(gSensorHistory[1].legacyCount == 0);
  a = card(newer);
  CHECK(a.has);
  CHECK(a.change == 2.0f);

  // A full ring of such entries, an hour apart: each new reading writes over the oldest of
  // them (the server's own filing counts them down), and the figure begins 24 hours after the
  // first new reading
  reset();
  SensorRecord &busy = newSensor(CLIENT, 1);
  for (int hour = 0; hour < MAX_HOURLY_HISTORY_PER_SENSOR; ++hour) daily(busy, T0 + hour * HOUR, 70.0f);
  hist = &gSensorHistory[0];
  hist->legacyCount = hist->snapshotCount;
  for (int i = 0; i < 2 * MAX_HOURLY_HISTORY_PER_SENSOR; ++i) {
    const int hour = MAX_HOURLY_HISTORY_PER_SENSOR + i;
    daily(busy, T0 + hour * HOUR, 20.0f + 0.5f * (float)((i * 37) % 23));
    const int left = MAX_HOURLY_HISTORY_PER_SENSOR - 1 - i;
    CHECK(hist->legacyCount == (left > 0 ? left : 0));
    a = card(busy);
    CHECK(a.has == (i >= 24));
    if (a.has) CHECK(a.change == 0.5f * (float)((i * 37) % 23) - 0.5f * (float)(((i - 24) * 37) % 23));
  }

  // After the server has dropped old snapshots, the count is of what was kept (packRing()
  // keeps the newest, as the server does): here 10 of older firmware's and 30 of this one's
  reset();
  SensorRecord &pruned = newSensor(CLIENT, 1);
  for (int hour = 0; hour < 70; ++hour) daily(pruned, T0 + hour * HOUR, hour < 40 ? 70.0f : 20.0f + (float)(hour % 5));
  hist = &gSensorHistory[0];
  packRing(*hist, 40);  // hours 30 to 69
  hist->legacyCount = 10;
  a = card(pruned);
  CHECK(a.has);
  CHECK(a.change == (float)(69 % 5) - (float)(45 % 5));  // hour 69 against hour 45
  hist->legacyCount = 16;  // hours 30 to 45: the reading of a day before is one of them
  CHECK(!card(pruned).has);
}

// ---------------------------------------------------------------------------------------------
// The time of the level: which day the figure is of
// ---------------------------------------------------------------------------------------------

// A note that reaches the server long after its reading was taken: the figure is the reading's,
// counted back from the time it was taken. Counted back from the note's arrival, as it was, a
// sensor that rose 6.0 in a day showed 5.25 of it for a note three hours late, 3.0 for one half
// a day late and nothing for one a day late.
static void aNoteThatComesLate() {
  const double lateBy[] = {0.0, 35.0, 10 * MINUTE, HOUR, 3 * HOUR, 12 * HOUR, 23 * HOUR, DAY,
                           DAY + 1.0, 30 * HOUR, 3 * DAY, 30 * DAY};
  for (double late : lateBy) {
    // A telemetry note
    reset();
    SensorRecord &rec = newSensor(CLIENT, 1);
    daily(rec, T0 + 8 * HOUR, 40.0f);
    telemetry(rec, T0 + DAY + 8 * HOUR, 46.0f, late);
    CHECK(rec.readingEpoch == T0 + DAY + 8 * HOUR && rec.lastUpdateEpoch == T0 + DAY + 8 * HOUR + late);
    Answer a = card(rec);
    CHECK(a.has);
    CHECK(a.change == 6.0f);
    // An alarm note, whose reading the history does not hold
    reset();
    SensorRecord &alarmed = newSensor(CLIENT, 1);
    daily(alarmed, T0 + 8 * HOUR, 40.0f);
    alarmNote(alarmed, T0 + DAY + 8 * HOUR, 46.0f, late);
    CHECK(alarmed.readingEpoch == T0 + DAY + 8 * HOUR && alarmed.lastUpdateEpoch == T0 + DAY + 8 * HOUR + late);
    a = card(alarmed);
    CHECK(a.has);
    CHECK(a.change == 6.0f);
    // A daily report, whose reading can be most of a day old when the report is sent
    reset();
    SensorRecord &reported = newSensor(CLIENT, 1);
    daily(reported, T0 + 8 * HOUR, 40.0f);
    daily(reported, T0 + DAY + 8 * HOUR, 46.0f, late);
    a = card(reported);
    CHECK(a.has);
    CHECK(a.change == 6.0f);
  }

  // A client that was out of reach for six hours sends the readings of those hours at once,
  // and the server takes them newest first: each one's figure is its own reading's, against
  // the reading of 24 hours before it
  reset();
  SensorRecord &rec = newSensor(CLIENT, 2);
  float levels[54];
  for (int hour = 0; hour < 54; ++hour) levels[hour] = 20.0f + 0.5f * (float)((hour * 37) % 23);
  for (int hour = 0; hour < 48; ++hour) daily(rec, T0 + hour * HOUR, levels[hour]);
  for (int hour = 53; hour >= 48; --hour) {
    telemetry(rec, T0 + hour * HOUR, levels[hour], (54 - hour) * HOUR + 2 * MINUTE);
    CHECK(rec.lastUpdateEpoch == T0 + 54 * HOUR + 2 * MINUTE);
    const Answer a = card(rec);
    CHECK(a.has);
    CHECK(a.change == levels[hour] - levels[hour - 24]);
  }

  // A value that the client sends again a day later ("ru": it has read nothing newer). It is
  // the same reading with the same time, and has the same figure; the history does not file
  // it a second time. This was the reading that showed no change at all.
  reset();
  SensorRecord &again = newSensor(CLIENT, 1);
  daily(again, T0 + 8 * HOUR, 40.0f);
  telemetry(again, T0 + DAY + 8 * HOUR, 46.0f);
  CHECK(card(again).change == 6.0f);
  telemetryNote(again, levelNote(T0 + DAY + 8 * HOUR, 46.0f, ",\"ru\":1,\"r\":\"sample\""), 46.0f,
                T0 + 2 * DAY + 8 * HOUR + 35.0, false);
  CHECK(again.lastUpdateEpoch == T0 + 2 * DAY + 8 * HOUR + 35.0 && again.readingEpoch == T0 + DAY + 8 * HOUR);
  Answer a = card(again);
  CHECK(a.has);
  CHECK(a.change == 6.0f);
  CHECK(historyOf(again) && historyOf(again)->snapshotCount == 2);
  // ... and with its sensor failed since ("sf")
  telemetryNote(again, levelNote(T0 + DAY + 8 * HOUR, 46.0f, ",\"ru\":1,\"sf\":1"), 46.0f, T0 + 3 * DAY, false);
  a = card(again);
  CHECK(a.has);
  CHECK(a.change == 6.0f);

  // The server's clock takes no part: the same figure a month on
  hostNow += 30 * DAY;
  a = card(again);
  CHECK(a.has);
  CHECK(a.change == 6.0f);
}

// What a telemetry or an alarm note says of the time of its level: noteValueEpoch(), the
// sketch's own
static double valueTime(const std::string &note, bool alarm) {
  return noteValueEpoch(noteOf(note).as<JsonObjectConst>(), alarm);
}
static void whichNoteDatesItsLevel() {
  reset();
  const double taken = T0 + DAY + 8 * HOUR;
  hostNow = taken + 2 * HOUR;
  const std::string t = ",\"t\":" + seconds(taken);

  // A client whose notes carry the time of their reading (v2.2.16 or later)
  const char *const exact[] = {"2.2.16", "2.2.17", "2.3.0", "2.3.1", "2.10.0", "3.0.0", "10.0", "2.2.16.1"};
  // What an alarm note calls itself ("y"): the four that tell of a crossing, and what is none
  // of them: the two other notes that bring a level, the notes about a sensor's own state, a
  // client's own alarms, and names that only look like one of the four
  const char *const crossings[] = {"high", "low", "triggered", "not_triggered"};
  const char *const notCrossings[] = {"clear",        "relay_timeout", "sensor-recovered", "sensor-fault", "sensor-stuck",
                                      "solar",        "battery",       "power",            "",             "High",
                                      "HIGH",         "highs",         "hig",              "lows",         "low ",
                                      "nottriggered", "not-triggered", "untriggered",      "clear-high",   "higher"};
  for (const char *fv : exact) {
    const std::string head = std::string("{\"c\":\"") + CLIENT + "\",\"k\":1,\"fv\":\"" + fv + "\"" + t;
    // Its level, whichever key brings it, also one of 0
    const char *const level[] = {
        ",\"lvl\":33.5}",
        ",\"lvl\":0}",
        ",\"ma\":14.66}",
        ",\"ma\":3.8}",
        ",\"ma\":0}",
        ",\"sensorMa\":14.66}",
        ",\"fl\":1}",
        ",\"fl\":0}",
        ",\"rm\":1250}",
        ",\"rm\":0}",
        ",\"lvl\":33.5,\"ru\":0,\"sf\":0}",
        ",\"lvl\":33.5,\"fault\":null}",  // no fault
        ",\"ot\":\"gas\",\"mu\":\"psi\",\"st\":\"currentLoop\",\"pg\":1,\"ma\":14.66,\"vsup\":24.1,\"r\":\"sample\",\"v\":12.4}",
    };
    // ... and one that it flags: sent again, or of a sensor that has failed since
    const char *const flaggedLevel[] = {
        ",\"lvl\":33.5,\"ru\":1}",
        ",\"lvl\":33.5,\"sf\":1}",
        ",\"lvl\":33.5,\"ru\":1,\"sf\":1}",
        ",\"lvl\":33.5,\"ru\":2}",
        ",\"ma\":14.66,\"sf\":2}",
    };

    // A telemetry note dates every one of these, and its answer to a request on demand: it
    // carries the time of its reading, or none
    for (const char *rest : level) CHECK(valueTime(head + rest, false) == taken);
    for (const char *rest : flaggedLevel) CHECK(valueTime(head + rest, false) == taken);
    CHECK(valueTime(head + ",\"lvl\":33.5,\"r\":\"ondemand\"}", false) == taken);
    CHECK(valueTime(head + ",\"lvl\":33.5,\"ru\":1,\"r\":\"ondemand\"}", false) == taken);
    CHECK(valueTime(head + ",\"y\":\"clear\",\"lvl\":33.5}", false) == taken);  // "y" is nothing to it

    // An alarm note dates its level where it tells of a crossing: that note goes out of the
    // sampling pass that read its value. Not a level that the client flags.
    for (const char *type : crossings) {
      const std::string alarmHead = head + ",\"y\":\"" + type + "\"";
      for (const char *rest : level) CHECK(valueTime(alarmHead + rest, true) == taken);
      for (const char *rest : flaggedLevel) CHECK(valueTime(alarmHead + rest, true) == 0.0);
    }
    // A clear and a relay timeout can go out between two passes, with the time of sending
    // beside a level that the client read before its clock was set: they date nothing, nor
    // does a note of any other kind, of none, or with its kind under another key
    for (const char *type : notCrossings) {
      const std::string alarmHead = head + ",\"y\":\"" + type + "\"";
      for (const char *rest : level) CHECK(valueTime(alarmHead + rest, true) == 0.0);
      for (const char *rest : flaggedLevel) CHECK(valueTime(alarmHead + rest, true) == 0.0);
    }
    for (const char *rest : level) CHECK(valueTime(head + rest, true) == 0.0);
    CHECK(valueTime(head + ",\"y\":null,\"lvl\":33.5}", true) == 0.0);
    CHECK(valueTime(head + ",\"y\":1,\"lvl\":33.5}", true) == 0.0);
    CHECK(valueTime(head + ",\"y\":true,\"lvl\":33.5}", true) == 0.0);
    CHECK(valueTime(head + ",\"y\":[\"high\"],\"lvl\":33.5}", true) == 0.0);
    CHECK(valueTime(head + ",\"type\":\"high\",\"alarm\":\"high\",\"Y\":\"high\",\"lvl\":33.5}", true) == 0.0);

    // A read that failed has no level: the record gets a stand-in for it
    const char *const faulted[] = {
        ",\"st\":\"currentLoop\",\"fault\":\"read_fail\",\"ma_raw\":0.02,\"ru\":1}",
        ",\"fault\":\"read_fail\"}",
        ",\"fault\":\"\"}",                       // a fault without a name
        ",\"lvl\":33.5,\"fault\":\"over_range\"}",  // ... also beside a level
        ",\"ma\":14.66,\"fault\":\"x\"}",
        ",\"lvl\":33.5,\"fault\":\"\"}",          // ... and without a name beside one: such a
        ",\"ma\":14.66,\"fault\":\"\"}",           // reading is not filed either
    };
    for (const char *rest : faulted) {
      CHECK(valueTime(head + rest, false) == 0.0);
      CHECK(valueTime(head + ",\"y\":\"high\"" + rest, true) == 0.0);
    }
    // A note without a level brings none: the notes that a client sends without a reading,
    // and what is no level
    const char *const without[] = {
        "}",
        ",\"s\":\"Wellsite\",\"y\":\"clear\",\"rd\":0}",
        ",\"s\":\"Wellsite\",\"y\":\"sensor-recovered\",\"rd\":0}",
        ",\"s\":\"Wellsite\",\"y\":\"sensor-fault\",\"rd\":3.2}",
        ",\"s\":\"Wellsite\",\"y\":\"sensor-stuck\",\"rd\":14.5}",
        ",\"s\":\"Wellsite\",\"y\":\"high\",\"rd\":41.5}",  // a crossing without one, too
        ",\"y\":\"low\",\"lvl\":null}",
        ",\"y\":\"triggered\",\"ma_raw\":14.66}",
        ",\"y\":\"high\",\"vt\":2.5,\"cap\":48,\"th\":40,\"tl\":5,\"ot\":\"tank\",\"st\":\"analog\",\"mu\":\"inches\"}",
        ",\"y\":\"high\",\"pk\":80,\"em\":10}",
        ",\"y\":\"high\",\"level\":33.5,\"Lvl\":33.5,\"LVL\":33.5}",
    };
    for (const char *rest : without) {
      CHECK(valueTime(head + rest, false) == 0.0);
      CHECK(valueTime(head + rest, true) == 0.0);
    }
  }

  // An older client's, and one that does not say what it is. Its time dates a level that it
  // has read and sends for the first time, in a telemetry note that is no answer on demand.
  const char *const older[] = {"2.2.15", "2.2.9", "2.1.99", "2.0.56", "1.9.0", "0", "abc"};
  for (int i = 0; i <= (int)(sizeof(older) / sizeof(older[0])) + 1; ++i) {
    std::string head = std::string("{\"c\":\"") + CLIENT + "\",\"k\":1";
    if (i < (int)(sizeof(older) / sizeof(older[0]))) {
      head += std::string(",\"fv\":\"") + older[i] + "\"";
    } else if (i == (int)(sizeof(older) / sizeof(older[0]))) {
      head += ",\"fv\":\"\"";
    }  // and one with no "fv" at all
    head += t;
    CHECK(valueTime(head + ",\"lvl\":33.5}", false) == taken);
    CHECK(valueTime(head + ",\"ma\":14.66,\"r\":\"sample\"}", false) == taken);
    CHECK(valueTime(head + ",\"lvl\":33.5,\"ru\":0,\"sf\":0}", false) == taken);
    CHECK(valueTime(head + ",\"lvl\":33.5,\"r\":\"ondemand2\"}", false) == taken);
    // Flagged, it may be a value that the client has not read since its start, stamped with
    // the time of sending
    CHECK(valueTime(head + ",\"lvl\":33.5,\"ru\":1}", false) == 0.0);
    CHECK(valueTime(head + ",\"lvl\":33.5,\"sf\":1}", false) == 0.0);
    CHECK(valueTime(head + ",\"lvl\":33.5,\"ru\":2}", false) == 0.0);
    CHECK(valueTime(head + ",\"lvl\":33.5,\"sf\":2}", false) == 0.0);
    CHECK(valueTime(head + ",\"lvl\":33.5,\"ru\":1,\"sf\":1}", false) == 0.0);
    // ... and its answer on demand can be such a value under no flag
    CHECK(valueTime(head + ",\"lvl\":33.5,\"r\":\"ondemand\"}", false) == 0.0);
    CHECK(valueTime(head + ",\"lvl\":0,\"r\":\"ondemand\"}", false) == 0.0);
    // Its alarm note's time can be the time of sending, hours after the reading: a
    // crossing's too
    CHECK(valueTime(head + ",\"lvl\":33.5}", true) == 0.0);
    for (const char *type : crossings) {
      CHECK(valueTime(head + ",\"lvl\":33.5,\"y\":\"" + type + "\"}", true) == 0.0);
      CHECK(valueTime(head + ",\"ma\":14.66,\"ru\":0,\"sf\":0,\"y\":\"" + type + "\"}", true) == 0.0);
    }
    CHECK(valueTime(head + ",\"ma\":14.66,\"y\":\"clear\"}", true) == 0.0);
    CHECK(valueTime(head + ",\"lvl\":33.5,\"y\":\"relay_timeout\"}", true) == 0.0);
    // A read that failed and a note without a level, as for any client
    CHECK(valueTime(head + ",\"lvl\":33.5,\"fault\":\"read_fail\"}", false) == 0.0);
    CHECK(valueTime(head + "}", false) == 0.0);
  }

  // A time that is none dates nothing, and a time is kept in whole seconds: what files the
  // reading in the history says so (warmAcquisitionEpoch()), so the two are one number
  const std::string telemetryHead = std::string("{\"c\":\"") + CLIENT + "\",\"k\":1,\"fv\":\"2.3.1\",\"lvl\":33.5";
  for (int alarm = 0; alarm < 2; ++alarm) {
    const bool a = alarm != 0;
    const std::string head = telemetryHead + (a ? ",\"y\":\"low\"" : "");
    CHECK(valueTime(head + "}", a) == 0.0);  // none: the client has read nothing since its start
    CHECK(valueTime(head + ",\"t\":0}", a) == 0.0);
    CHECK(valueTime(head + ",\"t\":null}", a) == 0.0);
    CHECK(valueTime(head + ",\"t\":\"1797494400\"}", a) == 0.0);
    CHECK(valueTime(head + ",\"t\":-1797494400}", a) == 0.0);
    CHECK(valueTime(head + ",\"t\":1577836799}", a) == 0.0);  // before 2020: a clock that was not set
    CHECK(valueTime(head + ",\"t\":1577836800}", a) == 1577836800.0);
    CHECK(valueTime(head + ",\"t\":4102444800}", a) == 0.0);  // 2100
    CHECK(valueTime(head + ",\"t\":1797494400.75}", a) == 1797494400.0);
    CHECK(valueTime(head + ",\"t\":1797494459.999}", a) == 1797494459.0);
    // Up to an hour ahead of the server's clock
    CHECK(valueTime(head + ",\"t\":" + seconds(hostNow + HOUR) + "}", a) == hostNow + HOUR);
    CHECK(valueTime(head + ",\"t\":" + seconds(hostNow + HOUR + 1) + "}", a) == 0.0);
    CHECK(valueTime(head + ",\"t\":" + seconds(hostNow - 300 * DAY) + "}", a) == hostNow - 300 * DAY);
  }
  // ... which is not asked while it is not set
  hostNow = 0.0;
  CHECK(valueTime(telemetryHead + ",\"t\":" + seconds(T0 + 400 * DAY) + "}", false) == T0 + 400 * DAY);
  CHECK(valueTime(telemetryHead + ",\"y\":\"high\",\"t\":" + seconds(T0 + 400 * DAY) + "}", true) == T0 + 400 * DAY);
  CHECK(valueTime(telemetryHead + ",\"t\":1577836799}", false) == 0.0);
}

// The statement of each handler that gives the record the time of the level it takes, and the
// two of the registry's loader: the sketch's own, each run on a record of which nothing else
// may change
static void theHandlersOwnLines() {
  reset();
  const double taken = T0 + DAY + 8 * HOUR;
  hostNow = taken + 2 * HOUR;
  SensorRecord ones;
  memset(&ones, 1, sizeof(ones));
  auto onlyTheTime = [&ones](SensorRecord &rec, double expected) {
    CHECK(rec.readingEpoch == expected);
    rec.readingEpoch = ones.readingEpoch;
    CHECK(memcmp(&rec, &ones, sizeof(rec)) == 0);
  };
  const std::string fromOlder = levelNote(taken, 33.5f, "", OLDER_FIRMWARE);
  SensorRecord rec;

  // handleTelemetry(): a telemetry note's rules. An older client's first sending of a level
  // tells the two handlers apart.
  memset(&rec, 1, sizeof(rec));
  telemetryValueTime(&rec, noteOf(levelNote(taken, 33.5f)));
  onlyTheTime(rec, taken);
  telemetryValueTime(&rec, noteOf(fromOlder));
  onlyTheTime(rec, taken);
  telemetryValueTime(&rec, noteOf(levelNote(taken, 33.5f, ",\"fault\":\"read_fail\"")));
  onlyTheTime(rec, 0.0);
  // handleAlarm(): an alarm note's. A newer client's clear tells the two handlers apart the
  // other way round.
  alarmValueTime(&rec, noteOf(levelNote(taken, 33.5f, ",\"y\":\"low\"")));
  onlyTheTime(rec, taken);
  alarmValueTime(&rec, noteOf(fromOlder));
  onlyTheTime(rec, 0.0);
  const std::string clear = levelNote(taken, 33.5f, ",\"y\":\"clear\"");
  alarmValueTime(&rec, noteOf(clear));
  onlyTheTime(rec, 0.0);
  telemetryValueTime(&rec, noteOf(clear));
  onlyTheTime(rec, taken);

  // handleDaily(): the entry's own time, in whole seconds, and none without it. The handler
  // falls back on the report's time for the record's last update, not for this.
  dailyValueTime(&rec, entryOf("{\"k\":1,\"lvl\":12.5,\"t\":" + seconds(taken) + "}"));
  onlyTheTime(rec, taken);
  dailyValueTime(&rec, entryOf("{\"k\":1,\"lvl\":12.5,\"t\":" + seconds(taken + 0.5) + "}"));
  onlyTheTime(rec, taken);
  dailyValueTime(&rec, entryOf("{\"k\":1,\"lvl\":12.5}"));
  onlyTheTime(rec, 0.0);
  dailyValueTime(&rec, entryOf("{\"k\":1,\"lvl\":12.5,\"t\":0}"));
  onlyTheTime(rec, 0.0);
  dailyValueTime(&rec, entryOf("{\"k\":1,\"lvl\":12.5,\"t\":1577836799}"));
  onlyTheTime(rec, 0.0);
  dailyValueTime(&rec, entryOf("{\"k\":1,\"lvl\":12.5,\"t\":" + seconds(hostNow + HOUR) + "}"));
  onlyTheTime(rec, hostNow + HOUR);
  dailyValueTime(&rec, entryOf("{\"k\":1,\"lvl\":12.5,\"t\":" + seconds(hostNow + HOUR + 1) + "}"));
  onlyTheTime(rec, 0.0);  // more than an hour ahead of the server's clock
  // A flagged entry of a level that the handler takes (not a current loop's): its time is
  // the time of the reading that it sends again, from any client
  dailyValueTime(&rec, entryOf("{\"k\":1,\"lvl\":12.5,\"ru\":1,\"sf\":1,\"t\":" + seconds(taken) + "}"));
  onlyTheTime(rec, taken);

  // handleUnload(): the event's time, not its peak's, and none without it
  const std::string unloadHead = std::string("{\"c\":\"") + CLIENT + "\",\"s\":\"Wellsite\",\"k\":1,\"pk\":80,\"em\":10,\"pt\":" +
                                 seconds(taken - 5 * HOUR);
  unloadValueTime(&rec, noteOf(unloadHead + ",\"t\":" + seconds(taken) + "}"));
  onlyTheTime(rec, taken);
  unloadValueTime(&rec, noteOf(unloadHead + "}"));
  onlyTheTime(rec, 0.0);
  unloadValueTime(&rec, noteOf(unloadHead + ",\"t\":" + seconds(hostNow + 2 * HOUR) + "}"));
  onlyTheTime(rec, 0.0);

  // fillSensorRegistry(): what the file has under "re", for a record and for one that the
  // file holds twice. A file of a version before this field has none, and the time of the
  // record's last update ("u") does not stand in for it. The server's clock is not asked: at
  // a start it may not be set.
  struct Loaded {
    const char *file;
    double expected;
  };
  const Loaded loaded[] = {
      {"{\"l\":33.5,\"u\":1797494435,\"re\":1797494400}", 1797494400.0},
      {"{\"l\":33.5,\"u\":1797494435}", 0.0},
      {"{\"l\":33.5,\"u\":1797494435,\"re\":0}", 0.0},
      {"{\"l\":33.5,\"u\":1797494435,\"re\":null}", 0.0},
      {"{\"l\":33.5,\"u\":1797494435,\"re\":\"1797494400\"}", 0.0},
      {"{\"l\":33.5,\"u\":1797494435,\"re\":-1797494400}", 0.0},
      {"{\"l\":33.5,\"u\":1797494435,\"re\":1577836799}", 0.0},
      {"{\"l\":33.5,\"u\":1797494435,\"re\":1577836800}", 1577836800.0},
      {"{\"l\":33.5,\"u\":1797494435,\"re\":4102444799}", 4102444799.0},
      {"{\"l\":33.5,\"u\":1797494435,\"re\":4102444800}", 0.0},
      {"{\"l\":33.5,\"u\":1797494435,\"re\":1e30}", 0.0},
      {"{\"l\":33.5,\"u\":1797494435,\"re\":1797494400.9}", 1797494400.0},
      {"{\"l\":33.5,\"u\":1797494435,\"re\":1900000000}", 1900000000.0},  // years ahead of the clock
  };
  for (const Loaded &one : loaded) {
    loadedValueTime(rec, entryOf(one.file));
    onlyTheTime(rec, one.expected);
    loadedAgainValueTime(&rec, entryOf(one.file));
    onlyTheTime(rec, one.expected);
  }

  // saveSensorRegistry(): the time in whole seconds, as a number that reads back as it was
  // (written as it is, a time that a float holds exactly would lose its last digits), and no
  // key for a level without a time
  const double times[] = {T0, T0 + 8 * HOUR, T0 + DAY + 8 * HOUR, T0 + 1.0, T0 + 12345.0, 1577836800.0, 4102444799.0};
  for (double time : times) {
    memset(&rec, 0, sizeof(rec));
    rec.readingEpoch = time;
    JsonDocument file;
    savedValueTime(file.to<JsonObject>(), rec);
    std::string text;
    serializeJson(file, text);
    CHECK_TEXT(text, "{\"re\":" + seconds(time) + "}");
    JsonDocument read;
    CHECK(!deserializeJson(read, text));
    rec.readingEpoch = 0.0;
    loadedValueTime(rec, read.as<JsonObject>());
    CHECK(rec.readingEpoch == time);
  }
  memset(&rec, 0, sizeof(rec));
  JsonDocument none;
  savedValueTime(none.to<JsonObject>(), rec);
  std::string text;
  serializeJson(none, text);
  CHECK_TEXT(text, "{}");
}

// The 4-20 mA current of a record, and when it was read (sensorMa, sensorMaEpoch). A level that
// a person has measured is paired with it, and the calibration page says how old it is: that is
// told by the current's own time, which stays with it while notes come that bring none.
static void theCurrentAndItsTime() {
  reset();
  const double taken = T0 + DAY + 8 * HOUR;
  hostNow = taken + 2 * HOUR;
  // Each handler's own statements, on a record of which nothing else may change
  SensorRecord ones, rec;
  memset(&ones, 1, sizeof(ones));
  hostStrlcpy(ones.sensorType, "currentLoop", sizeof(ones.sensorType));
  memcpy(&rec, &ones, sizeof(rec));
  auto onlyTheCurrent = [&ones, &rec](float mA, double at) {
    CHECK(rec.sensorMa == mA);
    CHECK(rec.sensorMaEpoch == at);
    rec.sensorMa = ones.sensorMa;
    rec.sensorMaEpoch = ones.sensorMaEpoch;
    CHECK(memcmp(&rec, &ones, sizeof(rec)) == 0);
  };
  auto currentNote = [](const std::string &rest, const char *fv = CLIENT_FIRMWARE) {
    return std::string("{\"c\":\"") + CLIENT + "\",\"k\":1,\"fv\":\"" + fv + "\",\"ot\":\"tank\",\"st\":\"currentLoop\"," + rest + "}";
  };
  const std::string t = ",\"t\":" + seconds(taken);

  // handleTelemetry()
  telemetryCurrent(&rec, noteOf(currentNote("\"ma\":11.25" + t)));
  onlyTheCurrent(11.25f, taken);
  telemetryCurrent(&rec, noteOf(currentNote("\"sensorMa\":11.25" + t)));  // as an older client named it
  onlyTheCurrent(11.25f, taken);
  telemetryCurrent(&rec, noteOf(currentNote("\"ma\":3.75,\"ru\":1,\"sf\":1" + t)));  // sent again: its own time
  onlyTheCurrent(3.75f, taken);
  telemetryCurrent(&rec, noteOf(currentNote("\"ma\":11.25")));
  onlyTheCurrent(11.25f, 0.0);
  telemetryCurrent(&rec, noteOf(currentNote("\"ma\":11.25,\"r\":\"ondemand\"" + t)));
  onlyTheCurrent(11.25f, taken);
  telemetryCurrent(&rec, noteOf(currentNote("\"ma\":11.25,\"r\":\"ondemand\"" + t, OLDER_FIRMWARE)));
  onlyTheCurrent(11.25f, 0.0);
  // No current in the note: a fault's time is the note's own, and a level's is no current's.
  telemetryCurrent(&rec, noteOf(currentNote("\"fault\":\"read_fail\",\"ma_raw\":0.02,\"ru\":1" + t)));
  onlyTheCurrent(ones.sensorMa, ones.sensorMaEpoch);
  telemetryCurrent(&rec, noteOf(levelNote(taken, 33.5f)));
  onlyTheCurrent(ones.sensorMa, ones.sensorMaEpoch);

  // handleAlarm(): a crossing dates its current, a clear and an older client's alarm do not.
  alarmCurrent(&rec, noteOf(currentNote("\"y\":\"high\",\"ma\":18.5" + t)));
  onlyTheCurrent(18.5f, taken);
  alarmCurrent(&rec, noteOf(currentNote("\"y\":\"clear\",\"ma\":17.25" + t)));
  onlyTheCurrent(17.25f, 0.0);
  alarmCurrent(&rec, noteOf(currentNote("\"y\":\"high\",\"ma\":18.5" + t, OLDER_FIRMWARE)));
  onlyTheCurrent(18.5f, 0.0);
  alarmCurrent(&rec, noteOf(currentNote("\"y\":\"sensor-fault\",\"rd\":0" + t)));
  onlyTheCurrent(ones.sensorMa, ones.sensorMaEpoch);

  // handleDaily(): the entry's own time, and none without it. A current loop's entry without a
  // current takes the record's away; another sensor's says nothing about one.
  dailyCurrent(&rec, entryOf("{\"k\":1,\"ma\":14.75" + t + "}"));
  onlyTheCurrent(14.75f, taken);
  dailyCurrent(&rec, entryOf("{\"k\":1,\"sensorMa\":14.75" + t + "}"));
  onlyTheCurrent(14.75f, taken);
  dailyCurrent(&rec, entryOf("{\"k\":1,\"ma\":14.75}"));
  onlyTheCurrent(14.75f, 0.0);
  dailyCurrent(&rec, entryOf("{\"k\":1,\"ma\":14.75,\"t\":" + seconds(hostNow + 2 * HOUR) + "}"));
  onlyTheCurrent(14.75f, 0.0);
  dailyCurrent(&rec, entryOf("{\"k\":1,\"sf\":1" + t + "}"));
  onlyTheCurrent(0.0f, ones.sensorMaEpoch);
  hostStrlcpy(ones.sensorType, "analog", sizeof(ones.sensorType));
  memcpy(&rec, &ones, sizeof(rec));
  dailyCurrent(&rec, entryOf("{\"k\":1,\"lvl\":33.5" + t + "}"));
  onlyTheCurrent(ones.sensorMa, ones.sensorMaEpoch);

  // A day of a sensor: a current at eight, then hours of messages without one. The time of the
  // last message moves on with each, and the calibration page took it for the current's age.
  reset();
  SensorRecord &loop = newSensor(CLIENT, 1);
  hostStrlcpy(loop.sensorType, "currentLoop", sizeof(loop.sensorType));
  telemetryNote(loop, currentNote("\"ma\":11.25" + t), 56.0f, taken + 35.0, true);
  faultedTelemetry(loop, taken + 3 * HOUR, "read_fail");
  CHECK(loop.lastUpdateEpoch == taken + 3 * HOUR && loop.sensorMa == 11.25f && loop.sensorMaEpoch == taken);
  alarmWithoutAReading(loop, taken + 4 * HOUR, "sensor-fault");
  CHECK(loop.lastUpdateEpoch > taken + 4 * HOUR && loop.sensorMa == 11.25f && loop.sensorMaEpoch == taken);
  unloadNote(loop, std::string("{\"c\":\"") + CLIENT + "\",\"k\":1,\"pk\":80,\"em\":10,\"t\":" + seconds(taken + 5 * HOUR) + "}",
             10.0f, taken + 5 * HOUR + 35.0);
  CHECK(loop.readingEpoch == taken + 5 * HOUR && loop.sensorMa == 11.25f && loop.sensorMaEpoch == taken);
  // It reads again: a new current, with its time
  telemetryNote(loop, currentNote("\"ma\":6.5,\"t\":" + seconds(taken + 6 * HOUR)), 12.0f, taken + 6 * HOUR + 35.0, true);
  CHECK(loop.sensorMa == 6.5f && loop.sensorMaEpoch == taken + 6 * HOUR);
}

// An alarm note without a reading leaves the record its level, that level's time and with them the
// figure. The card showed the 0 that the server reads from such a note, and the whole level as the
// day's fall ("-33.4").
static void anAlarmNoteWithoutAReading() {
  const char *const bare[] = {"clear", "sensor-recovered", "sensor-fault", "sensor-stuck"};
  for (const char *type : bare) {
    reset();
    SensorRecord &rec = newSensor(CLIENT, 1);
    daily(rec, T0 + 8 * HOUR, 33.0f);
    daily(rec, T0 + DAY + 8 * HOUR, 33.5f);
    const double at = T0 + DAY + 14 * HOUR;
    alarmWithoutAReading(rec, at, type);
    for (int restarts = 0; restarts < 2; ++restarts) {
      CHECK(rec.currentValue == 33.5f && rec.readingEpoch == T0 + DAY + 8 * HOUR && rec.lastUpdateEpoch == at + 20.0);
      const Answer a = card(rec);
      CHECK(a.has && a.change == 0.5f);
      restart(rec);
    }
    daily(rec, T0 + 2 * DAY + 8 * HOUR, 34.5f);
    const Answer next = card(rec);
    CHECK(next.has && next.change == 1.0f);
  }
  // A sensor that nothing was read of yet has none after it either
  reset();
  SensorRecord &unread = newSensor(CLIENT, 1);
  alarmWithoutAReading(unread, T0 + 8 * HOUR, "sensor-fault");
  CHECK(isnan(unread.currentValue) && unread.readingEpoch == 0.0 && !card(unread).has);
}

// A level that no note dates has no figure, whatever the history holds: the card showed one
// for each of these, counted back from the time at which the note came.
static void aLevelThatNoNoteDates() {
  // What every case begins with: two daily readings a day apart, and a figure
  auto twoDays = []() -> SensorRecord & {
    reset();
    SensorRecord &rec = newSensor(CLIENT, 1);
    daily(rec, T0 + 8 * HOUR, 33.0f);
    daily(rec, T0 + DAY + 8 * HOUR, 33.5f);
    const Answer a = card(rec);
    CHECK(a.has && a.change == 0.5f);
    return rec;
  };
  // ... and what it ends with: the sensor's next reading has its figure again
  auto nextReading = [](SensorRecord &rec) {
    daily(rec, T0 + 2 * DAY + 8 * HOUR, 34.5f);
    const Answer a = card(rec);
    CHECK(a.has);
    CHECK(a.change == 1.0f);
  };
  const double at = T0 + DAY + 14 * HOUR;

  // An alarm's clear and a relay timeout, with the level that the client holds. Either can
  // go out between two sampling passes, and a client that has read nothing with its clock
  // set since its start then puts the time of sending beside a level of an unknown time: the
  // note does not say which time it has. The card showed a figure counted back from it.
  const char *const betweenPasses[] = {"clear", "relay_timeout"};
  for (const char *type : betweenPasses) {
    SensorRecord &rec = twoDays();
    const std::string more = std::string(",\"y\":\"") + type + "\",\"th\":40,\"tl\":5";
    alarmNoteOf(rec, levelNote(at, 33.7f, more.c_str()), 33.7f, at + 35.0);
    CHECK(rec.currentValue == 33.7f && rec.readingEpoch == 0.0 && rec.lastUpdateEpoch == at + 35.0);
    CHECK(!card(rec).has);
    nextReading(rec);
  }
  // The note of the crossing itself has its figure: it goes out of the pass that read its
  // value (33.0 rising to 33.5 over the day before, 33.125 by 14:00). Not on a value that
  // the client flags.
  {
    SensorRecord &rec = twoDays();
    alarmNoteOf(rec, levelNote(at, 33.7f, ",\"y\":\"high\",\"th\":33.6,\"tl\":5"), 33.7f, at + 35.0);
    CHECK(rec.readingEpoch == at);
    const Answer a = card(rec);
    CHECK(a.has);
    CHECK_NEAR(a.change, 33.7 - 33.125, 1e-4);
    alarmNoteOf(rec, levelNote(at, 33.7f, ",\"y\":\"high\",\"ru\":1"), 33.7f, at + 70.0);
    CHECK(rec.currentValue == 33.7f && rec.readingEpoch == 0.0);
    CHECK(!card(rec).has);
    nextReading(rec);
  }

  // A read that failed, after a restart. The fault is not saved, so the cards show its
  // stand-in as a level again; the stand-in has no time, and that is saved.
  {
    SensorRecord &rec = twoDays();
    faultedTelemetry(rec, at, "read_fail");
    CHECK(!card(rec).has);
    restart(rec);
    CHECK_TEXT(rec.sensorFault, "");
    CHECK(rec.currentValue == 0.0f && rec.readingEpoch == 0.0);
    CHECK(!card(rec).has);
    nextReading(rec);
  }

  // An older client's value that it sends again or sends on demand, which it may not have read
  // since its start, and its alarm note. Its first sending of a reading has a figure.
  {
    SensorRecord &rec = twoDays();
    telemetryNote(rec, levelNote(at, 33.7f, ",\"ru\":1", OLDER_FIRMWARE), 33.7f, at + 35.0, false);
    CHECK(rec.currentValue == 33.7f && rec.readingEpoch == 0.0);
    CHECK(!card(rec).has);
    telemetryNote(rec, levelNote(at, 33.7f, ",\"sf\":1", OLDER_FIRMWARE), 33.7f, at + 35.0, false);
    CHECK(!card(rec).has);
    telemetryNote(rec, levelNote(at, 0.0f, ",\"r\":\"ondemand\"", OLDER_FIRMWARE), 0.0f, at + 35.0, false);
    CHECK(!card(rec).has);
    alarmNoteOf(rec, levelNote(at, 33.7f, ",\"y\":\"high\"", OLDER_FIRMWARE), 33.7f, at + 35.0);
    CHECK(rec.readingEpoch == 0.0);
    CHECK(!card(rec).has);
    telemetryNote(rec, levelNote(at, 33.7f, ",\"r\":\"sample\"", OLDER_FIRMWARE), 33.7f, at + 35.0, true);
    CHECK(rec.readingEpoch == at);
    const Answer a = card(rec);
    CHECK(a.has);
    CHECK_NEAR(a.change, 33.7 - (33.0 + 0.5 * (6.0 / 24.0)), 1e-4);
    nextReading(rec);
  }

  // A client's answer on demand before it has read anything since its start: a level and no
  // time
  {
    SensorRecord &rec = twoDays();
    const std::string note = std::string("{\"c\":\"") + CLIENT + "\",\"k\":1,\"fv\":\"" + CLIENT_FIRMWARE +
                             "\",\"st\":\"analog\",\"lvl\":0,\"r\":\"ondemand\"}";
    telemetryNote(rec, note, 0.0f, at, false);
    CHECK(rec.currentValue == 0.0f && rec.readingEpoch == 0.0);
    CHECK(!card(rec).has);
    nextReading(rec);
  }

  // A reading whose time is none: taken before the client's clock was set
  {
    SensorRecord &rec = twoDays();
    telemetryNote(rec, levelNote(86400.0 * 3, 33.7f), 33.7f, at, true);
    CHECK(rec.readingEpoch == 0.0);
    CHECK(!card(rec).has);
    CHECK(historyOf(rec) && historyOf(rec)->snapshotCount == 2);  // nor is it filed
    nextReading(rec);
  }

  // A daily report's entry without a time of its own. The record's last update is then the
  // report's time; the level has none.
  {
    SensorRecord &rec = twoDays();
    dailyEntry(rec, "{\"k\":1,\"st\":\"analog\",\"lvl\":33.9}", T0 + 2 * DAY + 8 * HOUR, 33.9f, 0.0);
    CHECK(rec.currentValue == 33.9f && rec.lastUpdateEpoch == T0 + 2 * DAY + 8 * HOUR && rec.readingEpoch == 0.0);
    CHECK(!card(rec).has);
    // ... and is not filed. The next reading, an hour later: the 33.5 of 08:00 the day before
    // rising to this 34.0 over 25 hours, an hour of them by 09:00
    CHECK(historyOf(rec) && historyOf(rec)->snapshotCount == 2);
    daily(rec, T0 + 2 * DAY + 9 * HOUR, 34.0f);
    const Answer a = card(rec);
    CHECK(a.has);
    CHECK_NEAR(a.change, 34.0 - (33.5 + 0.5 * (1.0 / 25.0)), 1e-4);
  }
}

// The level and its time through a restart of the server, and after an update from a version
// that did not save the time
static void throughARestart() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  daily(rec, T0 + 8 * HOUR, 33.0f);
  telemetry(rec, T0 + DAY + 8 * HOUR, 33.5f, 3 * HOUR);
  Answer a = card(rec);
  CHECK(a.has && a.change == 0.5f);
  restart(rec);
  CHECK(rec.readingEpoch == T0 + DAY + 8 * HOUR);
  a = card(rec);
  CHECK(a.has);
  CHECK(a.change == 0.5f);
  // ... and through a second one
  restart(rec);
  a = card(rec);
  CHECK(a.has);
  CHECK(a.change == 0.5f);

  // The first start after the update: the file has the level and the time of the record's
  // last update, which is not the time of the level (here three hours after it). No figure,
  // until the sensor's next note brings a level with its time: the history is all there.
  restart(rec, true);
  CHECK(rec.readingEpoch == 0.0 && rec.currentValue == 33.5f);
  CHECK(rec.lastUpdateEpoch == T0 + DAY + 11 * HOUR);
  CHECK(!card(rec).has);
  telemetry(rec, T0 + DAY + 20 * HOUR, 33.9f);
  a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, 33.9 - (33.0 + 0.5 * (12.0 / 24.0)), 1e-4);
  // ... or its next daily report
  restart(rec, true);
  CHECK(!card(rec).has);
  daily(rec, T0 + 2 * DAY + 8 * HOUR, 34.5f);
  a = card(rec);
  CHECK(a.has);
  CHECK(a.change == 1.0f);
}

// An unload: the level that the tank was emptied to, at the event's time
static void anUnload() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  daily(rec, T0 + 8 * HOUR, 80.0f);
  daily(rec, T0 + DAY + 8 * HOUR, 81.0f);
  const double emptied = T0 + DAY + 14 * HOUR;
  const std::string head = std::string("{\"c\":\"") + CLIENT + "\",\"s\":\"Wellsite\",\"k\":1,\"pk\":81.2,\"em\":10,\"pt\":" +
                           seconds(emptied - HOUR);
  // 80 rising to 81 over the day before, 80.25 by 14:00
  unloadNote(rec, head + ",\"t\":" + seconds(emptied) + "}", 10.0f, emptied + 50.0);
  CHECK(rec.readingEpoch == emptied && rec.lastUpdateEpoch == emptied);
  Answer a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, 10.0 - 80.25, 1e-4);
  // An event without a time: the handler takes the note's arrival for the record's last
  // update, and the level has no time
  unloadNote(rec, head + "}", 10.0f, emptied + 4 * HOUR);
  CHECK(rec.readingEpoch == 0.0 && rec.lastUpdateEpoch == emptied + 4 * HOUR);
  CHECK(!card(rec).has);
}

// ---------------------------------------------------------------------------------------------
// What is sent
// ---------------------------------------------------------------------------------------------

static std::string written(const JsonDocument &doc) {
  std::string out;
  serializeJson(doc, out);
  return out;
}

// The three places that send a sensor's figure as "d": the sensors list, the dashboard's and
// the site page's data, and the Viewer's summary. Each sends it where there is one and leaves
// the key out where there is none.
static void theCardsData() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);  // gSensorRecords[0]
  SensorRecord &young = newSensor(CLIENT, 2);  // gSensorRecords[1]
  daily(rec, T0 + 8 * HOUR, 32.5f);
  daily(rec, T0 + DAY + 8 * HOUR, 33.25f);
  daily(young, T0 + DAY + 8 * HOUR, 7.0f);
  CHECK(card(rec).has && card(rec).change == 0.75f);
  CHECK(!card(young).has);

  // The sensors list (sendSensorJson())
  {
    JsonDocument doc;
    JsonObject obj = doc.to<JsonObject>();
    obj["l"] = 33.25f;
    sensorJsonChange(obj, 0);
    CHECK_TEXT(written(doc), "{\"l\":33.25,\"d\":0.75}");
    JsonDocument none;
    obj = none.to<JsonObject>();
    obj["l"] = 7;
    sensorJsonChange(obj, 1);
    CHECK_TEXT(written(none), "{\"l\":7}");
  }
  // The dashboard's and the site page's data (sendClientDataJson())
  {
    JsonDocument doc;
    JsonObject obj = doc.to<JsonObject>();
    obj["l"] = 33.25f;
    clientDataChange(obj, rec);
    CHECK_TEXT(written(doc), "{\"l\":33.25,\"d\":0.75}");
    JsonDocument none;
    obj = none.to<JsonObject>();
    obj["l"] = 7;
    clientDataChange(obj, young);
    CHECK_TEXT(written(none), "{\"l\":7}");
  }
  // The Viewer's summary (publishViewerSummary()), in tenths
  {
    JsonDocument doc;
    JsonObject obj = doc.to<JsonObject>();
    obj["l"] = 33.25f;
    viewerSummaryChange(obj, 0);
    CHECK_TEXT(written(doc), "{\"l\":33.25,\"d\":0.8}");
    JsonDocument none;
    obj = none.to<JsonObject>();
    obj["l"] = 7;
    viewerSummaryChange(obj, 1);
    CHECK_TEXT(written(none), "{\"l\":7}");
  }

  // A figure of 0 is sent: no change is not the same as no figure
  daily(rec, T0 + 2 * DAY + 8 * HOUR, 33.25f);
  {
    JsonDocument doc;
    JsonObject obj = doc.to<JsonObject>();
    sensorJsonChange(obj, 0);
    CHECK_TEXT(written(doc), "{\"d\":0}");
    JsonDocument doc2;
    obj = doc2.to<JsonObject>();
    clientDataChange(obj, rec);
    CHECK_TEXT(written(doc2), "{\"d\":0}");
    JsonDocument doc3;
    obj = doc3.to<JsonObject>();
    viewerSummaryChange(obj, 0);
    CHECK_TEXT(written(doc3), "{\"d\":0}");
  }

  // The list and the pages get the figure as it is; the Viewer's is rounded to tenths
  daily(rec, T0 + 3 * DAY + 8 * HOUR, 32.87f);
  const Answer a = card(rec);
  CHECK(a.has);
  CHECK_NEAR(a.change, -0.38, 1e-4);
  {
    JsonDocument doc;
    JsonObject obj = doc.to<JsonObject>();
    sensorJsonChange(obj, 0);
    CHECK(obj["d"].is<float>() && obj["d"].as<float>() == a.change);
    JsonDocument doc2;
    obj = doc2.to<JsonObject>();
    clientDataChange(obj, rec);
    CHECK(obj["d"].is<float>() && obj["d"].as<float>() == a.change);
    JsonDocument doc3;
    obj = doc3.to<JsonObject>();
    viewerSummaryChange(obj, 0);
    CHECK_TEXT(written(doc3), "{\"d\":-0.4}");
  }

  // A faulted reading's key is left out in all three
  faultedTelemetry(rec, T0 + 3 * DAY + 9 * HOUR, "read_fail");
  {
    JsonDocument doc;
    JsonObject obj = doc.to<JsonObject>();
    sensorJsonChange(obj, 0);
    clientDataChange(obj, rec);
    viewerSummaryChange(obj, 0);
    CHECK_TEXT(written(doc), "{}");
  }
}

// The History page's figure ("change24h"), in tenths: of the history's latest reading, by the
// same lookup; left out where there is none
static void theHistoryPagesData() {
  reset();
  SensorRecord &rec = newSensor(CLIENT, 1);
  daily(rec, T0 + 8 * HOUR, 32.5f);
  SensorHourlyHistory &hist = gSensorHistory[0];
  {
    JsonDocument doc;
    JsonObject obj = doc.to<JsonObject>();
    obj["currentLevel"] = 32.5f;
    historyChange(obj, hist);
    CHECK_TEXT(written(doc), "{\"currentLevel\":32.5}");  // the first day
  }
  daily(rec, T0 + DAY + 8 * HOUR, 33.25f);
  {
    JsonDocument doc;
    JsonObject obj = doc.to<JsonObject>();
    obj["currentLevel"] = 33.25f;
    historyChange(obj, hist);
    CHECK_TEXT(written(doc), "{\"currentLevel\":33.25,\"change24h\":0.8}");
  }
  // The figure does not go by the server's clock: the same a week later
  hostNow += 7 * DAY;
  {
    JsonDocument doc;
    historyChange(doc.to<JsonObject>(), hist);
    CHECK_TEXT(written(doc), "{\"change24h\":0.8}");
  }
  // No change is a figure
  daily(rec, T0 + 9 * DAY + 8 * HOUR, 20.0f);
  daily(rec, T0 + 10 * DAY + 8 * HOUR, 20.0f);
  {
    JsonDocument doc;
    historyChange(doc.to<JsonObject>(), hist);
    CHECK_TEXT(written(doc), "{\"change24h\":0}");
  }
  // After a silence, none
  daily(rec, T0 + 20 * DAY + 8 * HOUR, 25.0f);
  {
    JsonDocument doc;
    historyChange(doc.to<JsonObject>(), hist);
    CHECK_TEXT(written(doc), "{}");
  }
  // The page shows the snapshot that was written last as the latest reading, and the figure is
  // that reading's: here a reading of the day before that arrived late. 25 at 08:00 against the
  // line between the two readings of ten days earlier, which were 20 both.
  daily(rec, T0 + 21 * DAY + 8 * HOUR, 30.0f);
  daily(rec, T0 + 20 * DAY + 20 * HOUR, 27.5f);
  {
    JsonDocument doc;
    historyChange(doc.to<JsonObject>(), hist);
    // 27.5 at 20:00 against the line between 25 (08:00 that day) and... a day before 20:00 is
    // between the 20 of ten days earlier and the 25 of 08:00: too far apart
    CHECK_TEXT(written(doc), "{}");
  }
  daily(rec, T0 + 22 * DAY + 8 * HOUR, 31.0f);
  daily(rec, T0 + 21 * DAY + 20 * HOUR, 30.5f);  // written last; 27.5 a day before it
  {
    JsonDocument doc;
    historyChange(doc.to<JsonObject>(), hist);
    CHECK_TEXT(written(doc), "{\"change24h\":3}");
  }
  // A ring that was packed (packRing()): the page's figure is of what the ring holds, and
  // nothing past its count is read
  reset();
  SensorRecord &packed = newSensor(CLIENT, 1);
  for (int hour = 0; hour < 60; ++hour) daily(packed, T0 + hour * HOUR, 10.0f + (float)((hour * 7) % 11));
  packRing(gSensorHistory[0], 40);  // hours 20 to 59
  {
    JsonDocument doc;
    historyChange(doc.to<JsonObject>(), gSensorHistory[0]);
    // hour 59 (level 16) against hour 35 (level 13)
    CHECK_TEXT(written(doc), "{\"change24h\":3}");
  }
  // The same readings with the newest 24 kept, hours 36 to 59: hour 35 is still in the array,
  // in its old place past the count
  reset();
  SensorRecord &shorter = newSensor(CLIENT, 1);
  for (int hour = 0; hour < 60; ++hour) daily(shorter, T0 + hour * HOUR, 10.0f + (float)((hour * 7) % 11));
  packRing(gSensorHistory[0], 24);
  CHECK(gSensorHistory[0].snapshotCount == 24 && gSensorHistory[0].snapshots[23].timestamp == T0 + 59 * HOUR);
  CHECK(gSensorHistory[0].snapshots[35].timestamp == T0 + 35 * HOUR);
  {
    JsonDocument doc;
    historyChange(doc.to<JsonObject>(), gSensorHistory[0]);
    CHECK_TEXT(written(doc), "{}");
  }

  // A ring that has started over, with the reading of a day before in the array's last place:
  // hour 113 (level 29) against hour 89 (level 22), whose neighbours (26.5 and 29) lie on no
  // line with it
  reset();
  SensorRecord &over = newSensor(CLIENT, 1);
  for (int hour = 0; hour < 114; ++hour) daily(over, T0 + hour * HOUR, 20.0f + 0.5f * (float)((hour * 37) % 23));
  CHECK(gSensorHistory[0].writeIndex == 24);
  CHECK(gSensorHistory[0].snapshots[MAX_HOURLY_HISTORY_PER_SENSOR - 1].timestamp == T0 + 89 * HOUR);
  {
    JsonDocument doc;
    historyChange(doc.to<JsonObject>(), gSensorHistory[0]);
    CHECK_TEXT(written(doc), "{\"change24h\":7}");
  }

  // Older firmware's entries are no readings for the page's figure either
  reset();
  SensorRecord &older = newSensor(CLIENT, 1);
  daily(older, T0 + 8 * HOUR, 0.0001f);  // nearly the 0 of a read that failed (a 0 is not filed here)
  daily(older, T0 + DAY + 8 * HOUR, 33.25f);
  {
    JsonDocument doc;
    historyChange(doc.to<JsonObject>(), gSensorHistory[0]);
    CHECK_TEXT(written(doc), "{\"change24h\":33.2}");  // as readings: the whole level
  }
  gSensorHistory[0].legacyCount = 1;  // the first is older firmware's
  {
    JsonDocument doc;
    historyChange(doc.to<JsonObject>(), gSensorHistory[0]);
    CHECK_TEXT(written(doc), "{}");
  }
  daily(older, T0 + 2 * DAY + 8 * HOUR, 33.5f);
  {
    JsonDocument doc;
    historyChange(doc.to<JsonObject>(), gSensorHistory[0]);
    CHECK_TEXT(written(doc), "{\"change24h\":0.3}");  // against the 33.25, a reading
  }
  gSensorHistory[0].legacyCount = 3;  // a history of nothing but those
  {
    JsonDocument doc;
    historyChange(doc.to<JsonObject>(), gSensorHistory[0]);
    CHECK_TEXT(written(doc), "{}");
  }

  // A wrapped ring's latest snapshot is found where the writing left it: with the write
  // position back at the array's start, it is the array's last place
  reset();
  SensorRecord &busy = newSensor(CLIENT, 1);
  for (int hour = 0; hour < 2 * MAX_HOURLY_HISTORY_PER_SENSOR; ++hour) daily(busy, T0 + hour * HOUR, (float)(hour % 30));
  CHECK(gSensorHistory[0].writeIndex == 0);
  {
    JsonDocument doc;
    historyChange(doc.to<JsonObject>(), gSensorHistory[0]);
    // hour 179 (level 29) against hour 155 (level 5)
    CHECK_TEXT(written(doc), "{\"change24h\":24}");
  }
}

int main() {
  struct Case {
    const char *name;
    void (*run)();
  };
  const Case cases[] = {
    {"a snapshot of that second", aSnapshotOfThatSecond},
    {"the line between two", theLineBetweenTwo},
    {"the reading is the one after", theReadingIsTheOneAfter},
    {"the ring does not reach back", theRingDoesNotReachBack},
    {"the gap limit", theGapLimit},
    {"the ring as it is kept", theRingAsItIsKept},
    {"what is no reading", whatIsNoReading},
    {"two of one time", twoOfOneTime},
    {"a reading that is none", aReadingThatIsNone},
    {"older firmware's entries", olderFirmwaresEntries},
    {"a walk of rings", aWalkOfRings},
    {"filing is the server's", filingIsTheServers},
    {"the reported case", theReportedCase},
    {"once a day", onceADay},
    {"the second day a minute early", theSecondDayAMinuteEarly},
    {"every hour", everyHour},
    {"odd times", oddTimes},
    {"a silence", aSilence},
    {"at rest and not filed", atRestAndNotFiled},
    {"a reading that was not filed", aReadingThatWasNotFiled},
    {"a faulted reading", aFaultedReading},
    {"a fault, then a daily reading", aFaultThenADailyReading},
    {"a float switch", aFloatSwitch},
    {"more than the ring holds", moreThanTheRingHolds},
    {"no history", noHistory},
    {"whose history", whoseHistory},
    {"a ring that was packed", aRingThatWasPacked},
    {"older firmware's history", olderFirmwaresHistory},
    {"a note that comes late", aNoteThatComesLate},
    {"which note dates its level", whichNoteDatesItsLevel},
    {"the handlers' own lines", theHandlersOwnLines},
    {"the current and its time", theCurrentAndItsTime},
    {"an alarm without a reading", anAlarmNoteWithoutAReading},
    {"a level that no note dates", aLevelThatNoNoteDates},
    {"through a restart", throughARestart},
    {"an unload", anUnload},
    {"the cards' data", theCardsData},
    {"the History page's data", theHistoryPagesData},
  };
  for (const Case &c : cases) {
    const int before = failures;
    c.run();
    printf("%-32s %s\n", c.name, failures == before ? "ok" : "FAILED");
  }
  printf("%d checks, %d failures\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
