// Host tests for TankAlarm-112025-Client-BluesOpta/TankAlarm_SolarState.h: the solar-only state's
// JSON text, what a running client takes from a stored copy, the opportunistic rule's hours, and
// the compile-time check of the file's path.
//
// Build and run: make -C tests/host/solar_state test ARDUINOJSON_DIR=<ArduinoJson>/src
//
// The sketch's own use of this header (its load, its save, the battery-failure fallback and the
// configuration handler) is tested by solar_state_sketch_test.cpp beside this file.

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <limits>
#include <map>
#include <string>

#include "TankAlarm_SolarState.h"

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

using solarstate::State;

static const double kNaN = std::numeric_limits<double>::quiet_NaN();
static const double kInf = std::numeric_limits<double>::infinity();

static State make(double lastReportEpoch, uint32_t bootCount, bool batteryFailed, bool sunsetActive) {
  State state;
  state.lastReportEpoch = lastReportEpoch;
  state.bootCount = bootCount;
  state.batteryFailed = batteryFailed;
  state.sunsetActive = sunsetActive;
  return state;
}

// Field by field, the report time exactly.
static bool equal(const State &a, const State &b) {
  return a.lastReportEpoch == b.lastReportEpoch && a.bootCount == b.bootCount &&
         a.batteryFailed == b.batteryFailed && a.sunsetActive == b.sunsetActive;
}

static std::string textOf(const State &state) {
  char buf[solarstate::kTextSize];
  const size_t len = solarstate::encode(state, buf, sizeof(buf));
  CHECK(len == strlen(buf));
  return std::string(buf, len);
}

// ArduinoJson's "no memory": an allocator that gives `budget` allocations and then none. Giving a
// block back, and making one smaller, always work, as on the board (ArduinoJson relies on it).
class CountedAllocator : public ArduinoJson::Allocator {
 public:
  explicit CountedAllocator(int budget) : budget_(budget) {}
  virtual ~CountedAllocator() {}
  void *allocate(size_t size) override {
    if (!take()) {
      return nullptr;
    }
    void *block = malloc(size);
    if (block != nullptr) {
      sizes_[(uintptr_t)block] = size;
    }
    return block;
  }
  void deallocate(void *block) override {
    sizes_.erase((uintptr_t)block);
    free(block);
  }
  void *reallocate(void *block, size_t size) override {
    const uintptr_t key = (uintptr_t)block;
    const std::map<uintptr_t, size_t>::const_iterator held = sizes_.find(key);
    const size_t was = (held != sizes_.end()) ? held->second : 0;
    if (size > was && !take()) {
      return nullptr;
    }
    void *moved = realloc(block, size);
    if (moved != nullptr) {
      sizes_.erase(key);
      sizes_[(uintptr_t)moved] = size;
    }
    return moved;
  }

 private:
  bool take() {
    if (budget_ <= 0) {
      return false;
    }
    --budget_;
    return true;
  }
  int budget_;
  std::map<uintptr_t, size_t> sizes_;  // of the blocks given out, by address
};

// ---------------------------------------------------------------------------------------------

static void testReportSeconds() {
  CHECK(equal(solarstate::none(), make(0.0, 0, false, false)));

  CHECK(solarstate::reportSeconds(0.0) == 0);
  CHECK(solarstate::reportSeconds(0.999) == 0);
  CHECK(solarstate::reportSeconds(1.0) == 1);
  CHECK(solarstate::reportSeconds(1780086412.0) == 1780086412u);
  CHECK(solarstate::reportSeconds(1780086412.999) == 1780086412u);  // cut, never rounded up
  CHECK(solarstate::reportSeconds(4294967295.0) == 4294967295u);
  CHECK(solarstate::reportSeconds(4294967295.9) == 4294967295u);
  CHECK(solarstate::reportSeconds(4294967296.0) == 0);  // does not fit: none, not a wrapped time
  CHECK(solarstate::reportSeconds(1e300) == 0);
  CHECK(solarstate::reportSeconds(-1.0) == 0);
  CHECK(solarstate::reportSeconds(-1780086412.0) == 0);
  CHECK(solarstate::reportSeconds(kNaN) == 0);
  CHECK(solarstate::reportSeconds(kInf) == 0);
  CHECK(solarstate::reportSeconds(-kInf) == 0);
}

static void testEncode() {
  // The text, to the character: the keys and their order are the ones the file always had.
  CHECK(textOf(make(1780086412.75, 7, false, true)) ==
        "{\"lastReportEpoch\":1780086412,\"bootCount\":7,\"batteryFailed\":false,\"sunsetActive\":true}");
  CHECK(textOf(solarstate::none()) ==
        "{\"lastReportEpoch\":0,\"bootCount\":0,\"batteryFailed\":false,\"sunsetActive\":false}");
  CHECK(textOf(make(0.0, 1, true, false)) ==
        "{\"lastReportEpoch\":0,\"bootCount\":1,\"batteryFailed\":true,\"sunsetActive\":false}");

  // A time that a float holds exactly. As a double it was written as 1.780086e9, 400 s early.
  CHECK(textOf(make(1780086400.0, 2, false, false)) ==
        "{\"lastReportEpoch\":1780086400,\"bootCount\":2,\"batteryFailed\":false,\"sunsetActive\":false}");
  // Every such time near now, and its neighbours, comes back to the second.
  for (uint32_t t = 1780000000u; t < 1780100000u; t += 128u) {
    for (uint32_t d = 0; d < 3; ++d) {
      char buf[solarstate::kTextSize];
      State back = solarstate::none();
      const size_t len = solarstate::encode(make((double)(t + d), 1, false, false), buf, sizeof(buf));
      if (len == 0 || !solarstate::decode(buf, &back) || back.lastReportEpoch != (double)(t + d)) {
        CHECK(false);
        return;
      }
    }
  }

  // A time that is not one is written as none.
  CHECK(textOf(make(kNaN, 3, false, false)) == textOf(make(0.0, 3, false, false)));
  CHECK(textOf(make(kInf, 3, false, false)) == textOf(make(0.0, 3, false, false)));
  CHECK(textOf(make(-5.0, 3, false, false)) == textOf(make(0.0, 3, false, false)));
  CHECK(textOf(make(4294967296.0, 3, false, false)) == textOf(make(0.0, 3, false, false)));

  // The longest text, and the room for it.
  const std::string longest = textOf(make(4294967295.0, 4294967295u, false, false));
  CHECK(longest ==
        "{\"lastReportEpoch\":4294967295,\"bootCount\":4294967295,\"batteryFailed\":false,\"sunsetActive\":false}");
  CHECK(longest.size() == 96);
  CHECK(longest.size() < solarstate::kTextSize);

  // A buffer with room for the text and its terminator takes it; one byte less takes nothing,
  // and what it holds then is an empty text, not a cut one.
  const State state = make(1780086412.0, 7, false, true);
  const std::string text = textOf(state);
  for (size_t size = 0; size <= text.size() + 2; ++size) {
    char buf[solarstate::kTextSize];
    memset(buf, 'x', sizeof(buf));
    const size_t len = solarstate::encode(state, buf, size);
    if (size >= text.size() + 1) {
      CHECK(len == text.size());
      CHECK(buf[len] == '\0' && text == buf);
    } else {
      CHECK(len == 0);
      CHECK(buf[0] == (size == 0 ? 'x' : '\0'));  // no room at all: not a byte is written
    }
    CHECK(buf[sizeof(buf) - 1] == 'x');
  }
  CHECK(solarstate::encode(state, nullptr, 100) == 0);
}

static void testDecode() {
  State out = make(5.0, 5, true, true);

  // What this firmware writes.
  CHECK(solarstate::decode(
      "{\"lastReportEpoch\":1780086412,\"bootCount\":7,\"batteryFailed\":false,\"sunsetActive\":true}", &out));
  CHECK(equal(out, make(1780086412.0, 7, false, true)));

  // What the firmware before it wrote: the report time as a double, in full...
  CHECK(solarstate::decode(
      "{\"lastReportEpoch\":1780086412.345,\"bootCount\":2,\"batteryFailed\":true,\"sunsetActive\":false}", &out));
  CHECK(equal(out, make(1780086412.345, 2, true, false)));
  // ...or with 7 digits, when a float held it (the time was 1780086400)...
  CHECK(solarstate::decode(
      "{\"lastReportEpoch\":1.780086e9,\"bootCount\":2,\"batteryFailed\":false,\"sunsetActive\":true}", &out));
  CHECK(fabs(out.lastReportEpoch - 1780086000.0) <= 64.0);
  CHECK(out.bootCount == 2 && !out.batteryFailed && out.sunsetActive);
  // ...and its first save, which is all the old file ever held.
  CHECK(solarstate::decode(
      "{\"lastReportEpoch\":0,\"bootCount\":1,\"batteryFailed\":false,\"sunsetActive\":false}", &out));
  CHECK(equal(out, make(0.0, 1, false, false)));

  // Round trip, to the second, with every pair of flags.
  const double times[] = {0.0, 1.0, 59.0, 1780086399.0, 1780086400.0, 1780086401.0, 2147483647.0,
                          2147483648.0, 4294967295.0};
  const uint32_t counts[] = {0u, 1u, 2u, 255u, 256u, 65535u, 65536u, 2147483647u, 2147483648u, 4294967295u};
  for (double t : times) {
    for (uint32_t c : counts) {
      for (int flags = 0; flags < 4; ++flags) {
        const State in = make(t + 0.25, c, (flags & 1) != 0, (flags & 2) != 0);
        char buf[solarstate::kTextSize];
        State back = make(5.0, 5, true, true);
        CHECK(solarstate::encode(in, buf, sizeof(buf)) > 0);
        CHECK(solarstate::decode(buf, &back));
        CHECK(equal(back, make(t, c, in.batteryFailed, in.sunsetActive)));
        CHECK(solarstate::same(in, back));
      }
    }
  }

  // A key that is missing reads as 0 or false; the others still load.
  CHECK(solarstate::decode("{}", &out));
  CHECK(equal(out, solarstate::none()));
  CHECK(solarstate::decode("{\"bootCount\":9}", &out));
  CHECK(equal(out, make(0.0, 9, false, false)));
  CHECK(solarstate::decode("{\"lastReportEpoch\":1780086412,\"sunsetActive\":true}", &out));
  CHECK(equal(out, make(1780086412.0, 0, false, true)));

  // A value of the wrong type reads as 0 or false, key by key.
  CHECK(solarstate::decode(
      "{\"lastReportEpoch\":\"1780086412\",\"bootCount\":\"7\",\"batteryFailed\":1,\"sunsetActive\":\"true\"}", &out));
  CHECK(equal(out, solarstate::none()));
  CHECK(solarstate::decode(
      "{\"lastReportEpoch\":true,\"bootCount\":-3,\"batteryFailed\":null,\"sunsetActive\":0}", &out));
  CHECK(equal(out, solarstate::none()));
  CHECK(solarstate::decode(
      "{\"lastReportEpoch\":[1780086412],\"bootCount\":2.5,\"batteryFailed\":{},\"sunsetActive\":[]}", &out));
  CHECK(equal(out, solarstate::none()));
  CHECK(solarstate::decode("{\"lastReportEpoch\":1780086412,\"bootCount\":4294967296}", &out));
  CHECK(equal(out, make(1780086412.0, 0, false, false)));

  // A report time that is not one reads as none.
  CHECK(solarstate::decode("{\"lastReportEpoch\":-1780086412,\"bootCount\":4}", &out));
  CHECK(equal(out, make(0.0, 4, false, false)));
  CHECK(solarstate::decode("{\"lastReportEpoch\":0.5,\"bootCount\":4}", &out));
  CHECK(equal(out, make(0.0, 4, false, false)));
  CHECK(solarstate::decode("{\"lastReportEpoch\":4294967296,\"bootCount\":4}", &out));
  CHECK(equal(out, make(0.0, 4, false, false)));
  CHECK(solarstate::decode("{\"lastReportEpoch\":1e300,\"bootCount\":4}", &out));
  CHECK(equal(out, make(0.0, 4, false, false)));
  CHECK(solarstate::decode("{\"lastReportEpoch\":1e999,\"bootCount\":4}", &out));
  CHECK(equal(out, make(0.0, 4, false, false)));

  // Keys this firmware does not know are passed over, wherever they are.
  CHECK(solarstate::decode(
      "{\"v\":2,\"lastReportEpoch\":1780086412,\"panel\":{\"a\":[1,2]},\"bootCount\":7,"
      "\"batteryFailed\":true,\"sunsetActive\":true,\"note\":\"x\"}", &out));
  CHECK(equal(out, make(1780086412.0, 7, true, true)));

  // What follows a whole object is not read (the file is written whole, by .tmp and rename).
  CHECK(solarstate::decode("{\"bootCount\":7}\n", &out));
  CHECK(equal(out, make(0.0, 7, false, false)));
  CHECK(solarstate::decode("  {\"bootCount\":8}   ", &out));
  CHECK(equal(out, make(0.0, 8, false, false)));
  CHECK(solarstate::decode("{\"bootCount\":9}{\"bootCount\":10}", &out));
  CHECK(equal(out, make(0.0, 9, false, false)));

  // Text that is not a JSON object is no state, and what the caller had is left alone.
  const char *const notStates[] = {
      "", " ", "\n", "null", "true", "42", "1780086412", "\"text\"", "[]", "[{\"bootCount\":7}]",
      "{", "{\"lastReportEpoch\":", "{\"lastReportEpoch\":1780086412", "{\"lastReportEpoch\":1780086412,",
      "{\"lastReportEpoch\":1780086412,\"bootCount\":7,\"batteryFailed\":false,\"sunsetActive\":tr",
      "\xFF\xFF\xFF\xFF", "{\"bootCount\" 7}", "{bootCount:7", "}", "lastReportEpoch=1780086412",
  };
  for (size_t i = 0; i < sizeof(notStates) / sizeof(notStates[0]); ++i) {
    State kept = make(1234.0, 56, true, true);
    if (solarstate::decode(notStates[i], &kept) || !equal(kept, make(1234.0, 56, true, true))) {
      printf("FAIL decode took text %u of notStates\n", (unsigned)i);
      CHECK(false);
    }
  }

  // Every cut of a whole text: no state, except the cut at the end, which is the whole text.
  const std::string whole =
      "{\"lastReportEpoch\":1780086412,\"bootCount\":7,\"batteryFailed\":true,\"sunsetActive\":true}";
  for (size_t cut = 0; cut <= whole.size(); ++cut) {
    State kept = make(1234.0, 56, false, false);
    const bool took = solarstate::decode(whole.substr(0, cut).c_str(), &kept);
    CHECK(took == (cut == whole.size()));
    if (cut < whole.size()) {
      CHECK(equal(kept, make(1234.0, 56, false, false)));
    }
  }

  // Nothing to read from, or nowhere to put it.
  State kept = make(1234.0, 56, true, true);
  CHECK(!solarstate::decode(nullptr, &kept));
  CHECK(equal(kept, make(1234.0, 56, true, true)));
  CHECK(!solarstate::decode("{}", nullptr));
}

static void testNoMemory() {
  const State state = make(1780086412.0, 7, true, true);
  const std::string text = textOf(state);

  // With no memory at all there is no text, and no state.
  {
    CountedAllocator none(0);
    JsonDocument doc(&none);
    char buf[solarstate::kTextSize];
    memset(buf, 'x', sizeof(buf));
    CHECK(solarstate::encodeWith(doc, state, buf, sizeof(buf)) == 0);
    CHECK(buf[0] == '\0');
  }
  {
    CountedAllocator none(0);
    JsonDocument doc(&none);
    State kept = make(1234.0, 56, false, false);
    CHECK(!solarstate::decodeWith(doc, text.c_str(), &kept));
    CHECK(equal(kept, make(1234.0, 56, false, false)));
  }

  // Memory that runs out part of the way: the whole text or none of it, never a text with keys
  // missing (it would load back as a state whose boot count is 0 and whose flags are false).
  bool sawNone = false;
  bool sawWhole = false;
  for (int budget = 0; budget < 64; ++budget) {
    CountedAllocator counted(budget);
    JsonDocument doc(&counted);
    char buf[solarstate::kTextSize];
    memset(buf, 'x', sizeof(buf));
    const size_t len = solarstate::encodeWith(doc, state, buf, sizeof(buf));
    if (len == 0) {
      sawNone = true;
      CHECK(buf[0] == '\0');
    } else {
      sawWhole = true;
      CHECK(text == buf);
    }
  }
  CHECK(sawNone && sawWhole);

  // The same for reading: the whole state or none, and none leaves the caller's state alone.
  sawNone = false;
  sawWhole = false;
  for (int budget = 0; budget < 64; ++budget) {
    CountedAllocator counted(budget);
    JsonDocument doc(&counted);
    State kept = make(1234.0, 56, false, false);
    if (solarstate::decodeWith(doc, text.c_str(), &kept)) {
      sawWhole = true;
      CHECK(equal(kept, state));
    } else {
      sawNone = true;
      CHECK(equal(kept, make(1234.0, 56, false, false)));
    }
  }
  CHECK(sawNone && sawWhole);

  // A document that was used before, and one that had run out, are no trouble.
  {
    JsonDocument doc;
    doc["old"] = "value";
    doc["bootCount"] = 99;
    char buf[solarstate::kTextSize];
    CHECK(solarstate::encodeWith(doc, state, buf, sizeof(buf)) == text.size());
    CHECK(text == buf);
    State back = solarstate::none();
    CHECK(solarstate::decodeWith(doc, "{\"bootCount\":3}", &back));
    CHECK(equal(back, make(0.0, 3, false, false)));
  }
}

static void testSame() {
  const State state = make(1780086412.25, 7, false, true);
  CHECK(solarstate::same(state, state));
  CHECK(solarstate::same(state, make(1780086412.0, 7, false, true)));    // the same second
  CHECK(solarstate::same(state, make(1780086412.999, 7, false, true)));
  CHECK(!solarstate::same(state, make(1780086413.0, 7, false, true)));
  CHECK(!solarstate::same(state, make(1780086411.999, 7, false, true)));
  CHECK(!solarstate::same(state, make(1780086412.25, 8, false, true)));
  CHECK(!solarstate::same(state, make(1780086412.25, 7, true, true)));
  CHECK(!solarstate::same(state, make(1780086412.25, 7, false, false)));
  CHECK(!solarstate::same(state, make(0.0, 7, false, true)));
  // Times that are all written as "none" are the same state.
  CHECK(solarstate::same(make(0.0, 1, false, false), make(kNaN, 1, false, false)));
  CHECK(solarstate::same(make(0.0, 1, false, false), make(-3.0, 1, false, false)));
  CHECK(solarstate::same(make(0.0, 1, false, false), make(0.5, 1, false, false)));
  // same() says what encode() writes: equal exactly when the texts are equal.
  const State samples[] = {
      make(0.0, 0, false, false),          make(0.4, 0, false, false),
      make(1780086412.0, 7, false, true),  make(1780086412.6, 7, false, true),
      make(1780086413.0, 7, false, true),  make(1780086412.0, 8, false, true),
      make(1780086412.0, 7, true, true),   make(1780086412.0, 7, false, false),
      make(kNaN, 7, false, true),          make(4294967296.0, 7, false, true),
  };
  for (const State &a : samples) {
    for (const State &b : samples) {
      CHECK(solarstate::same(a, b) == (textOf(a) == textOf(b)));
    }
  }
}

// takeStoredCounters() on a running client's report time and boot count; returns them as a State
// whose flags are false.
static State taken(double runningTime, uint32_t runningCount, const State &stored) {
  double lastReportEpoch = runningTime;
  uint32_t bootCount = runningCount;
  solarstate::takeStoredCounters(stored, &lastReportEpoch, &bootCount);
  return make(lastReportEpoch, bootCount, false, false);
}

static void testTakeStoredCounters() {
  // The fallback's case: the file is an earlier spell's, and the running client has not reported
  // yet. The higher count and the later time are taken.
  CHECK(equal(taken(0.0, 0, make(1780000000.0, 12, false, true)), make(1780000000.0, 12, false, false)));

  // An older firmware's time, with its fraction, is taken as it was stored.
  CHECK(equal(taken(1779000000.0, 0, make(1780000000.75, 0, false, false)), make(1780000000.75, 0, false, false)));

  // A running client that has reported since: its own time stays.
  CHECK(equal(taken(1780086412.0, 0, make(1780000000.0, 12, false, false)), make(1780086412.0, 12, false, false)));

  // The file is the older in both: nothing is taken.
  CHECK(equal(taken(1780086412.5, 30, make(1780000000.0, 12, true, false)), make(1780086412.5, 30, false, false)));

  // Equal times: the running one stays, fraction and all.
  CHECK(equal(taken(1780086412.5, 3, make(1780086412.0, 3, false, false)), make(1780086412.5, 3, false, false)));
  CHECK(equal(taken(1780086412.0, 3, make(1780086412.9, 3, false, false)), make(1780086412.0, 3, false, false)));

  // A file with nothing in it, and times that are not times.
  CHECK(equal(taken(1780086412.0, 3, solarstate::none()), make(1780086412.0, 3, false, false)));
  CHECK(equal(taken(1780086412.0, 3, make(kNaN, 2, true, true)), make(1780086412.0, 3, false, false)));
  CHECK(equal(taken(1780086412.0, 3, make(kInf, 2, true, true)), make(1780086412.0, 3, false, false)));
  CHECK(equal(taken(1780086412.0, 3, make(-1.0, 2, true, true)), make(1780086412.0, 3, false, false)));
  CHECK(equal(taken(-1.0, 3, make(1780000000.0, 2, true, true)), make(1780000000.0, 3, false, false)));
  {
    double lastReportEpoch = kNaN;
    uint32_t bootCount = 3;
    solarstate::takeStoredCounters(make(1780000000.0, 2, true, true), &lastReportEpoch, &bootCount);
    CHECK(lastReportEpoch == 1780000000.0 && bootCount == 3);
  }

  // Never a lower count or an earlier time, whatever the stored flags are.
  const double times[] = {0.0, 1780000000.0, 1780086412.0, 4294967295.0};
  const uint32_t counts[] = {0u, 5u, 4294967295u};
  for (int flags = 0; flags < 4; ++flags) {
    for (double runTime : times) {
      for (double storedTime : times) {
        for (uint32_t runCount : counts) {
          for (uint32_t storedCount : counts) {
            const State stored = make(storedTime, storedCount, (flags & 1) != 0, (flags & 2) != 0);
            const State got = taken(runTime, runCount, stored);
            CHECK(got.lastReportEpoch == (storedTime > runTime ? storedTime : runTime));
            CHECK(got.bootCount == (storedCount > runCount ? storedCount : runCount));
          }
        }
      }
    }
  }
}

static void testHoursSinceReport() {
  const double now = 1780086412.0;
  const double never = solarstate::kReportNeverHours;
  CHECK(never == 9999.0);

  // No report time known: long ago.
  CHECK(solarstate::hoursSinceReport(now, 0.0) == never);
  CHECK(solarstate::hoursSinceReport(now, -1.0) == never);
  CHECK(solarstate::hoursSinceReport(now, kNaN) == never);

  // A report time in the past: the hours since.
  CHECK(solarstate::hoursSinceReport(now, now) == 0.0);
  CHECK(solarstate::hoursSinceReport(now, now - 3600.0) == 1.0);
  CHECK(solarstate::hoursSinceReport(now, now - 20.0 * 3600.0) == 20.0);
  CHECK(solarstate::hoursSinceReport(now, now - 20.0 * 3600.0 + 1.0) < 20.0);
  CHECK(solarstate::hoursSinceReport(now, 1.0) > 400000.0);  // an old file: long ago, and due

  // The clock stepped back a little at a time sync: not due, and not "never" either (that would
  // send a second report).
  CHECK(solarstate::hoursSinceReport(now - 5.0, now) < 0.0);
  CHECK(solarstate::hoursSinceReport(now - 5.0, now) > -0.01);
  CHECK(solarstate::hoursSinceReport(now - 3600.0, now) == -1.0);
  CHECK(solarstate::hoursSinceReport(now - 86400.0, now) == -24.0);  // a day ahead is still believed

  // More than a day ahead of the clock: a wrong clock wrote it, or the clock is wrong now. Taken
  // at its word, it would hold the report back until the clock had passed it.
  CHECK(solarstate::hoursSinceReport(now - 86401.0, now) == never);
  CHECK(solarstate::hoursSinceReport(now, now + 86401.0) == never);
  CHECK(solarstate::hoursSinceReport(now, 4294967295.0) == never);
  CHECK(solarstate::hoursSinceReport(now, kInf) == never);
  CHECK(solarstate::hoursSinceReport(1.0, now) == never);

  // The rule as the sketch applies it, with the default 20 hours: due or not.
  const double threshold = 20.0;
  CHECK(solarstate::hoursSinceReport(now, 0.0) >= threshold);
  CHECK(!(solarstate::hoursSinceReport(now, now - 19.9 * 3600.0) >= threshold));
  CHECK(solarstate::hoursSinceReport(now, now - 20.0 * 3600.0) >= threshold);
  CHECK(!(solarstate::hoursSinceReport(now - 5.0, now) >= threshold));
  CHECK(solarstate::hoursSinceReport(now, now + 2.0 * 86400.0) >= threshold);
}

// The compile-time check itself: these are the forms the sketch's static_assert relies on.
static_assert(solarstate::pathIsUnder("/cfg/solar_state.json", "/cfg"), "under its mount");
static_assert(!solarstate::pathIsUnder("/fs/solar_state.json", "/cfg"), "the update partition");
static_assert(!solarstate::pathIsUnder("/cfg", "/cfg"), "the mount itself");
static_assert(!solarstate::pathIsUnder("/cfg/", "/cfg"), "no name after the mount");
static_assert(!solarstate::pathIsUnder("/cfgx/solar_state.json", "/cfg"), "another mount");
static_assert(!solarstate::pathIsUnder("/solar_state.json", "/cfg"), "no mount");

static void testPathIsUnder() {
  CHECK(solarstate::pathIsUnder("/cfg/solar_state.json", "/cfg"));
  CHECK(solarstate::pathIsUnder("/cfg/a", "/cfg"));
  CHECK(solarstate::pathIsUnder("/cfg/dir/file", "/cfg"));
  CHECK(solarstate::pathIsUnder("/fs/solar_state.json", "/fs"));
  CHECK(!solarstate::pathIsUnder("/fs/solar_state.json", "/cfg"));
  CHECK(!solarstate::pathIsUnder("/cfg/solar_state.json", "/fs"));
  CHECK(!solarstate::pathIsUnder("/cfg", "/cfg"));
  CHECK(!solarstate::pathIsUnder("/cfg/", "/cfg"));
  CHECK(!solarstate::pathIsUnder("/cf", "/cfg"));
  CHECK(!solarstate::pathIsUnder("/cfgx/solar_state.json", "/cfg"));
  CHECK(!solarstate::pathIsUnder("cfg/solar_state.json", "/cfg"));
  CHECK(!solarstate::pathIsUnder("/solar_state.json", "/cfg"));
  CHECK(!solarstate::pathIsUnder("", "/cfg"));
  CHECK(!solarstate::pathIsUnder("/CFG/solar_state.json", "/cfg"));
}

int main() {
  testReportSeconds();
  testEncode();
  testDecode();
  testNoMemory();
  testSame();
  testTakeStoredCounters();
  testHoursSinceReport();
  testPathIsUnder();
  printf("solar_state: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
