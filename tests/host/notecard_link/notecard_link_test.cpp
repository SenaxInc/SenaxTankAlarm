// Host tests for the client's look at whether its Notecard gets through to Notehub, and for the
// cellular signal that its daily report carries only when it is weak: the rules in
// TankAlarm_NotecardLink.h (notecardlink::Watch, notecardlink::statusCodes()), and the functions of
// the client sketch that ask the Notecard and act on them (checkNotecardLink(), askNotecard(),
// readWeakSignal()). See README.md.
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include <Arduino.h>

#include <TankAlarm_NotecardLink.h>
#include <notecard_link_config.inc>  // SOLAR_INBOUND_INTERVAL_MINUTES
#include <notecard_link_utils.inc>   // tankalarm_signalIsWeak()

using notecardlink::statusCodes;
using notecardlink::Step;
using notecardlink::STEP_NONE;
using notecardlink::STEP_RESTART;
using notecardlink::STEP_SYNC;
using notecardlink::Watch;

// ---- What the lifted code takes from the rest of the sketch ----
enum PowerState : uint8_t {
  POWER_STATE_NORMAL = 0,
  POWER_STATE_ECO = 1,
  POWER_STATE_LOW_POWER = 2,
  POWER_STATE_CRITICAL_HIBERNATE = 3,
};
static PowerState gPowerState = POWER_STATE_NORMAL;

// The few fields of the client's configuration that the lifted code reads.
struct SolarChargerSettings {
  bool enabled;
};
struct ClientConfig {
  bool solarPowered;
  uint8_t monitorCount;
  SolarChargerSettings solarCharger;
};
static ClientConfig gConfig;
static bool gNotecardAvailable = true;
static uint8_t gNotecardFailureCount = 0;
static bool gDfuInProgress = false;
static Watch gNotecardLink;
struct SignalReading {
  int bars;
  int rssi;
  int rsrp;
  int rsrq;
  char rat[8];
};

static std::vector<std::string> gSerialLogs;
static void addSerialLog(const char *message) { gSerialLogs.push_back(message); }

// The Notecard. An answer is a J with fields, one inside another ("net"), kept by their names; what
// each request is answered with is set by the test (gAnswers), and a request that it has nothing
// for is answered with an empty body, as the Notecard does. A name in gSilent gets no answer. Every
// request is kept, with its flag, and with the kicks of the watchdog since the one before it.
struct J {
  std::string name;
  std::map<std::string, std::string> texts;
  std::map<std::string, long long> numbers;
  std::map<std::string, bool> flags;
  std::map<std::string, J> objects;
};
struct Request {
  std::string text;  // "hub.sync allow"
  int kicks;
};
static std::map<std::string, J> gAnswers;
static std::map<std::string, bool> gSilent;
static bool gNoMemory = false;
static std::vector<Request> gRequests;
static int gKicks = 0;
static int gOpenAnswers = 0;
static void dfuKickWatchdog() { ++gKicks; }
struct NotecardStub {
  J *newRequest(const char *name) {
    if (gNoMemory) {
      return nullptr;
    }
    J *req = new J();
    req->name = name;
    return req;
  }
  J *requestAndResponse(J *req) {
    std::string text = req->name;
    for (const auto &flag : req->flags) {
      text += " " + flag.first + (flag.second ? "" : "=false");
    }
    gRequests.push_back({text, gKicks});
    gKicks = 0;
    const std::string name = req->name;
    delete req;
    if (gSilent.count(name) != 0) {
      return nullptr;
    }
    ++gOpenAnswers;
    return new J(gAnswers[name]);
  }
  void deleteResponse(J *rsp) {
    --gOpenAnswers;
    delete rsp;
  }
};
static NotecardStub notecard;
static void JAddBoolToObject(J *req, const char *key, bool value) { req->flags[key] = value; }
// What an answer has not reads as note-c gives it: "", 0, false, null.
static const char *JGetString(J *rsp, const char *key) {
  return (rsp != nullptr && rsp->texts.count(key) != 0) ? rsp->texts[key].c_str() : "";
}
static long long JGetInt(J *rsp, const char *key) {
  return (rsp != nullptr && rsp->numbers.count(key) != 0) ? rsp->numbers[key] : 0;
}
static bool JGetBool(J *rsp, const char *key) {
  return rsp != nullptr && rsp->flags.count(key) != 0 && rsp->flags[key];
}
static J *JGetObject(J *rsp, const char *key) {
  return (rsp != nullptr && rsp->objects.count(key) != 0) ? &rsp->objects[key] : nullptr;
}

// askNotecard()'s second argument has its default in the sketch's forward declaration, which is
// not lifted.
static J *askNotecard(const char *request, const char *flag = nullptr);

// The Opta's unsigned long has 32 bits, as its millis() has: the lifted code is built with
// unsigned long as 32 bits (the host's has 64), so that the clock wraps where the Opta's does.
#define long int
#include <notecard_link_lifted.inc>
#undef long

// ---- Checks ----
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

#define CHECK_TEXT(a, b)                                                                     \
  do {                                                                                       \
    ++gChecks;                                                                               \
    const std::string checkA = (a);                                                          \
    const std::string checkB = (b);                                                          \
    if (checkA != checkB) {                                                                  \
      ++gFailures;                                                                           \
      std::printf("%s:%d: [%s] CHECK_TEXT failed: %s is \"%s\", %s is \"%s\"\n", __FILE__, \
                  __LINE__, gCase, #a, checkA.c_str(), #b, checkB.c_str());                  \
    }                                                                                        \
  } while (0)

static const uint32_t MINUTE = 60UL * 1000UL;
static const uint32_t HOUR = 60UL * MINUTE;

// ---- The rules ----

// A watch with its clock and its Notecard's count, looked at every hour, as the sketch does.
struct Watched {
  Watch watch;
  uint32_t now;
  uint32_t received;
  uint32_t checkIn;
  explicit Watched(uint32_t checkInMinutes, uint32_t start = 0)
      : now(start), received(1000), checkIn(checkInMinutes) {}
  // The look an hour later, with a session since the last one or without.
  Step hour(bool session) {
    now += HOUR;
    if (session) {
      received += 200;
    }
    return watch.look(now, false, received, checkIn);
  }
  // `hours` looks without a session: the steps asked for, as "S4 R24", by the hours of silence.
  std::string silence(int hours) {
    std::string steps;
    for (int i = 0; i < hours; ++i) {
      const Step step = hour(false);
      if (step != STEP_NONE) {
        steps += (steps.empty() ? "" : " ") + std::string(step == STEP_SYNC ? "S" : "R") +
                 std::to_string(watch.silentMinutes() / 60U);
      }
    }
    return steps;
  }
};

// A client on solar power whose Notecard checks in every hour, and one in LOW_POWER that does every
// 12 hours: never late, nothing asked, nothing to tell.
static void testHealthy() {
  gCase = "healthy";
  Watched hourly(60);
  for (int i = 0; i < 24 * 60; ++i) {
    CHECK_EQ(hourly.hour(true), STEP_NONE);
    CHECK(!hourly.watch.late());
  }
  CHECK_EQ(hourly.watch.silentMinutes(), 0);
  CHECK_EQ(hourly.watch.gapMinutes(), 0);
  Watched low(720);
  for (int i = 0; i < 24 * 60; ++i) {
    CHECK_EQ(low.hour(i % 12 == 0), STEP_NONE);
    CHECK(!low.watch.late());
  }
  CHECK_EQ(low.watch.gapMinutes(), 0);
  CHECK_EQ(low.watch.gapRestarts(), 0);
}

// Every other check-in fails: that is not late yet, for any interval.
static void testOneCheckInMayFail() {
  gCase = "one check-in may fail";
  for (uint32_t checkIn : {60U, 240U, 720U}) {
    Watched client(checkIn);
    for (uint32_t i = 1; i <= 400; ++i) {
      CHECK_EQ(client.hour(i % (2U * checkIn / 60U) == 0), STEP_NONE);
    }
    CHECK_EQ(client.watch.gapMinutes(), 0);
  }
}

// After how long the Notecard is late, by its longest wait between two check-ins.
static void testLateMinutes() {
  gCase = "late minutes";
  const struct {
    uint32_t checkIn;
    uint32_t late;
  } wants[] = {{0, 180}, {5, 180}, {60, 180}, {61, 182}, {240, 540}, {720, 1500}};
  for (const auto &want : wants) {
    Watched client(want.checkIn);
    client.hour(true);  // the first count
    CHECK_EQ(client.watch.lateMinutes(), want.late);
    while (client.watch.silentMinutes() < want.late) {
      CHECK(!client.watch.late());
      client.hour(false);
    }
    CHECK(client.watch.late());
  }
}

// What is asked for in a long silence, hour by hour: a sync once it is late and every 6 hours
// after (at the check-ins' own interval where that is longer), a restart after a day (or after
// twice as long as makes it late), a sync at the look after it, and so on.
static void testStepsOfASilence() {
  gCase = "steps of a silence";
  Watched normal(60);
  normal.hour(false);
  normal.hour(true);
  CHECK_TEXT(normal.silence(80), "S3 S9 S15 S21 R24 S25 S31 S37 S43 R48 S49 S55 S61 S67 R72 S73 S79");
  Watched eco(240);
  eco.hour(false);
  eco.hour(true);
  CHECK_TEXT(eco.silence(60), "S9 S15 S21 R24 S25 S31 S37 S43 R48 S49 S55");
  Watched low(720);
  low.hour(false);
  low.hour(true);
  CHECK_TEXT(low.silence(130), "S25 S37 S49 R50 S51 S63 S75 S87 S99 R100 S101 S113 S125");
  Watched eightHours(480);
  eightHours.hour(false);
  eightHours.hour(true);
  CHECK_TEXT(eightHours.silence(70), "S17 S25 S33 R34 S35 S43 S51 S59 S67 R68 S69");
  Watched grid(0);
  grid.hour(false);
  grid.hour(true);
  CHECK_TEXT(grid.silence(30), "S3 S9 S15 S21 R24 S25");
  // The same to the minute, with a look every minute.
  Watch close;
  close.look(MINUTE, true, 1000, 60);
  std::string steps;
  for (uint32_t minute = 1; minute <= 1500; ++minute) {
    const Step step = close.look((1 + minute) * MINUTE, false, 1000, 60);
    if (step != STEP_NONE) {
      steps += (step == STEP_SYNC ? " S" : " R") + std::to_string(minute);
    }
  }
  CHECK_TEXT(steps, " S180 S540 S900 S1260 R1440 S1441");
}

// From the client's start: the first count is none to go by, and the silence counts from millis()
// 0. A Notecard that never gets through is asked and restarted as one that no longer does.
static void testFromTheStart() {
  gCase = "from the start";
  Watched never(60);
  CHECK_TEXT(never.silence(30), "S3 S9 S15 S21 R24 S25");
  Watched first(60);
  CHECK_EQ(first.hour(true), STEP_NONE);  // the count is what the next ones are held against
  CHECK_EQ(first.watch.silentMinutes(), 60);
  CHECK_EQ(first.hour(true), STEP_NONE);
  CHECK_EQ(first.watch.silentMinutes(), 0);
}

// A silence that was late is told once it is over: how long it was at the last look without a
// session, the restarts it took, and the last that was heard of why. One that was not late leaves
// nothing, nor does one that goes on. Of two between two reports the longer one is told, with its
// own restarts and reason. Told, it is gone, and a silence that goes on meanwhile is told whole when
// it ends.
static void testGap() {
  gCase = "gap";
  Watched client(60);
  const auto checkGap = [&client](uint32_t hours, uint8_t restarts, const char *why) {
    CHECK_EQ(client.watch.gapMinutes(), hours * 60);
    CHECK_EQ(client.watch.gapRestarts(), restarts);
    CHECK_TEXT(client.watch.gapWhy(), why);
  };
  client.hour(true);
  client.hour(true);
  client.silence(2);
  client.watch.heardWhy("{short}");
  CHECK_EQ(client.hour(true), STEP_NONE);
  checkGap(0, 0, "");
  CHECK_TEXT(client.watch.why(), "");
  client.silence(4);
  client.watch.heardWhy("nothing {first}");
  CHECK_TEXT(client.watch.why(), "{first}");
  // Words without a code, or with half of one, do not take away what was heard before.
  for (const char *none : {"modem: connecting", "", "{half", "half}", (const char *)nullptr}) {
    client.watch.heardWhy(none);
    CHECK_TEXT(client.watch.why(), "{first}");
  }
  client.silence(22);
  client.watch.heardWhy("modem {network}{no-coverage}");
  CHECK(client.watch.late());
  checkGap(0, 0, "");
  CHECK_EQ(client.hour(true), STEP_NONE);
  CHECK(!client.watch.late());
  checkGap(26, 1, "{network}{no-coverage}");
  CHECK_TEXT(client.watch.why(), "");
  // A shorter one, and one that is as long.
  for (const int hours : {3, 26}) {
    client.silence(hours);
    client.watch.heardWhy("{later}");
    checkGap(26, 1, "{network}{no-coverage}");
    CHECK_TEXT(client.watch.why(), "{later}");
    client.hour(true);
    checkGap(26, 1, "{network}{no-coverage}");
  }
  // A longer one, of which nothing was heard: it does not take the other's reason.
  client.silence(49);
  client.hour(true);
  checkGap(49, 2, "");
  client.silence(50);
  client.watch.heardWhy("{longest}");
  client.hour(true);
  checkGap(50, 2, "{longest}");
  client.watch.gapTold();
  checkGap(0, 0, "");
  client.silence(10);
  client.watch.heardWhy("{lasting}");
  client.watch.gapTold();
  checkGap(0, 0, "");
  client.silence(10);
  client.hour(true);
  checkGap(20, 0, "{lasting}");
}

// Each silence starts the steps anew.
static void testStepsAfterASession() {
  gCase = "steps after a session";
  Watched client(60);
  client.hour(true);
  client.hour(true);
  CHECK_TEXT(client.silence(25), "S3 S9 S15 S21 R24 S25");
  client.hour(true);
  CHECK_TEXT(client.silence(4), "S3");
  client.hour(true);
  CHECK_TEXT(client.silence(25), "S3 S9 S15 S21 R24 S25");
}

// An open session: on grid power the count stands still for as long as it lasts.
static void testConnected() {
  gCase = "connected";
  Watch watch;
  uint32_t now = 0;
  for (int i = 0; i < 100; ++i) {
    now += HOUR;
    CHECK_EQ(watch.look(now, true, 5000, 0), STEP_NONE);
    CHECK_EQ(watch.silentMinutes(), 0);
  }
  // The count is held against from there on, too.
  now += HOUR;
  CHECK_EQ(watch.look(now, false, 5000, 0), STEP_NONE);
  CHECK_EQ(watch.silentMinutes(), 60);
  now += HOUR;
  CHECK_EQ(watch.look(now, false, 5001, 0), STEP_NONE);
  CHECK_EQ(watch.silentMinutes(), 0);
}

// The count of another Notecard, or of one set back to new, is lower: no session, but what the next
// ones are held against. No count at all changes nothing.
static void testCountGoesBackOrIsMissing() {
  gCase = "count goes back or is missing";
  Watch watch;
  watch.look(HOUR, true, 90000, 60);
  watch.look(2 * HOUR, false, 40, 60);
  CHECK_EQ(watch.silentMinutes(), 60);
  watch.look(3 * HOUR, false, 0, 60);
  CHECK_EQ(watch.silentMinutes(), 120);
  watch.look(4 * HOUR, false, 40, 60);
  CHECK_EQ(watch.silentMinutes(), 180);
  watch.look(5 * HOUR, false, 41, 60);
  CHECK_EQ(watch.silentMinutes(), 0);
  watch.look(6 * HOUR, false, 0, 60);
  CHECK_EQ(watch.silentMinutes(), 60);
  watch.look(7 * HOUR, false, 42, 60);  // higher than the last one it gave
  CHECK_EQ(watch.silentMinutes(), 0);
  // One that never gives a count is known by its open session alone.
  Watch none;
  none.look(HOUR, false, 0, 60);
  none.look(2 * HOUR, false, 0, 60);
  CHECK_EQ(none.silentMinutes(), 120);
  none.look(3 * HOUR, false, 7, 60);  // the first it gives
  CHECK_EQ(none.silentMinutes(), 180);
  none.look(4 * HOUR, true, 0, 60);
  CHECK_EQ(none.silentMinutes(), 0);
}

// The longest wait between check-ins since the last session holds: a Notecard that is given its
// hourly check-ins back after LOW_POWER has not missed the hours before. The next session ends it.
static void testCheckInsChange() {
  gCase = "check-ins change";
  Watched client(720);
  client.hour(true);
  client.hour(true);
  CHECK_TEXT(client.silence(11), "");
  client.checkIn = 60;
  CHECK_TEXT(client.silence(13), "");
  CHECK_EQ(client.watch.lateMinutes(), 1500);
  client.hour(true);
  CHECK_EQ(client.watch.gapMinutes(), 0);
  CHECK_EQ(client.watch.lateMinutes(), 180);
  client.silence(2);
  client.checkIn = 720;  // it is given less to do in the middle of a silence
  CHECK_TEXT(client.silence(22), "");
  CHECK_TEXT(client.silence(1), "S25");
}

// A Notecard that is late, and is then given longer check-ins: by those it is late no more, and is left
// alone until it is late by them too. Only a session ends the silence, and all of it is told.
static void testLongerCheckInsWhileLate() {
  gCase = "longer check-ins while it is late";
  Watched client(60);
  client.hour(true);
  client.hour(true);
  CHECK_TEXT(client.silence(2), "");
  CHECK(!client.watch.late() && !client.watch.wasLate());
  CHECK_TEXT(client.silence(1), "S3");
  CHECK(client.watch.late() && client.watch.wasLate());
  client.checkIn = 240;
  CHECK_TEXT(client.silence(5), "");
  CHECK(!client.watch.late() && client.watch.wasLate());
  Watched later = client;
  client.hour(true);
  CHECK(!client.watch.wasLate());
  CHECK_EQ(client.watch.gapMinutes(), 8 * 60);
  CHECK_TEXT(later.silence(17), "S9 S15 S21 R24 S25");
  // ... also when the last that was asked of it was a restart.
  Watched restarted(60);
  CHECK_TEXT(restarted.silence(24), "S3 S9 S15 S21 R24");
  restarted.checkIn = 1440;
  CHECK_TEXT(restarted.silence(1), "");
  CHECK(!restarted.watch.late() && restarted.watch.wasLate());
  restarted.hour(true);
  CHECK(!restarted.watch.wasLate());
  CHECK_EQ(restarted.watch.gapMinutes(), 25 * 60);
  CHECK_EQ(restarted.watch.gapRestarts(), 1);
}

// The next look makes up for those that could not be made (the battery in CRITICAL_HIBERNATE, a
// Notecard that did not answer): the time counts, and a session in it is known by the count.
static void testLooksLeftOut() {
  gCase = "looks left out";
  Watch watch;
  watch.look(HOUR, false, 1000, 60);
  watch.look(2 * HOUR, false, 1200, 60);
  const uint32_t tenDays = 10UL * 24UL * HOUR;
  CHECK_EQ(watch.look(2 * HOUR + tenDays, false, 1300, 60), STEP_NONE);
  CHECK_EQ(watch.silentMinutes(), 0);
  CHECK_EQ(watch.gapMinutes(), 0);
  // Without a session it is a restart at once, and then a sync.
  CHECK_EQ(watch.look(2 * HOUR + 2 * tenDays, false, 1300, 60), STEP_RESTART);
  CHECK_EQ(watch.silentMinutes(), 10 * 24 * 60);
  CHECK_EQ(watch.look(3 * HOUR + 2 * tenDays, false, 1300, 60), STEP_SYNC);
}

// The clock wraps after 49.7 days.
static void testClockWraps() {
  gCase = "clock wraps";
  Watched client(60, 0U - 5U * HOUR);
  client.watch.look(client.now, true, client.received, 60);
  CHECK_TEXT(client.silence(30), "S3 S9 S15 S21 R24 S25");
  CHECK_EQ(client.watch.silentMinutes(), 30 * 60);
  client.hour(true);
  CHECK_EQ(client.watch.gapMinutes(), 30 * 60);
  // A silence longer than the clock: 100 days.
  CHECK(!client.silence(100 * 24).empty());
  CHECK_EQ(client.watch.silentMinutes(), 100 * 24 * 60);
  client.hour(true);
  CHECK_EQ(client.watch.gapMinutes(), 100 * 24 * 60);
  CHECK_EQ(client.watch.gapRestarts(), 100);
  // The restarts of most of a year stay at the most that the count holds.
  client.watch.gapTold();
  client.silence(300 * 24);
  client.hour(true);
  CHECK_EQ(client.watch.gapMinutes(), 300 * 24 * 60);
  CHECK_EQ(client.watch.gapRestarts(), 255);
}

static std::string codesOf(const char *status, size_t size = 96) {
  std::vector<char> out(size + 1, '#');
  statusCodes(status, out.data(), size);
  CHECK_EQ(out[size], '#');
  return std::string(out.data());
}

// The codes of a status text, in braces: each once, in their order, and only whole ones.
static void testStatusCodes() {
  gCase = "status codes";
  CHECK_TEXT(codesOf(nullptr), "");
  CHECK_TEXT(codesOf(""), "");
  CHECK_TEXT(codesOf("starting communications"), "");
  CHECK_TEXT(codesOf("completed {sync-end}"), "{sync-end}");
  CHECK_TEXT(codesOf("modem: can't connect (111 min remaining) {network}{extended-network-failure}"),
             "{network}{extended-network-failure}");
  CHECK_TEXT(codesOf("{network} idle {network}{disconnected} {network}"), "{network}{disconnected}");
  CHECK_TEXT(codesOf("{a}{ab}{b}{a"), "{a}{ab}{b}");
  CHECK_TEXT(codesOf("no end {network"), "");
  CHECK_TEXT(codesOf("}{x}"), "{x}");
  CHECK_TEXT(codesOf("{}{x}"), "{}{x}");
  // What there is no room for is left out whole, and a shorter one after it still goes in.
  CHECK_TEXT(codesOf("{network}{extended-network-failure}{x}", 35), "{network}{x}");
  CHECK_TEXT(codesOf("{network}{extended-network-failure}", 36), "{network}{extended-network-failure}");
  CHECK_TEXT(codesOf("{network}{extended-network-failure}", 35), "{network}");
  CHECK_TEXT(codesOf("{x}", 4), "{x}");
  CHECK_TEXT(codesOf("{x}", 3), "");
  CHECK_TEXT(codesOf("{x}", 1), "");
  char untouched = '#';
  statusCodes("{x}", &untouched, 0);
  CHECK_EQ(untouched, '#');
  statusCodes("{x}", nullptr, 96);
}

// ---- The sketch ----

// The test's clock: the Opta's millis(), which has 32 bits.
static uint32_t gNow = 0;

static void reset(const char *name) {
  gCase = name;
  gAnswers.clear();
  gSilent.clear();
  gRequests.clear();
  gSerialLogs.clear();
  Serial.printed.clear();
  gNoMemory = false;
  gKicks = 0;
  gOpenAnswers = 0;
  gPowerState = POWER_STATE_NORMAL;
  gConfig.solarPowered = true;
  gConfig.monitorCount = 1;
  gConfig.solarCharger.enabled = false;
  gNotecardAvailable = true;
  gNotecardFailureCount = 0;
  gDfuInProgress = false;
  gNotecardLink = Watch();
  gNotecardLinkMillis = 0;
  gNotecardInboundMinutes = 60;
  gNow = 0;
  gAnswers["card.usage.get"].numbers["bytes_received"] = 1000;
}

// A session with Notehub: the count goes up at its end.
static void session() { gAnswers["card.usage.get"].numbers["bytes_received"] += 250; }

// Passes of loop(), one a minute.
static void minutes(int count) {
  for (int i = 0; i < count; ++i) {
    gNow += MINUTE;
    checkNotecardLink(gNow);
  }
}

static std::string requests() {
  std::string all;
  for (const Request &request : gRequests) {
    all += (all.empty() ? "" : ", ") + request.text;
  }
  gRequests.clear();
  return all;
}

// Every request has the watchdog kicked right before it, and the last one after it as well; every
// answer was given back.
static void checkKicks() {
  for (size_t i = 0; i < gRequests.size(); ++i) {
    CHECK(gRequests[i].kicks >= 1);
  }
  CHECK(gRequests.empty() || gKicks >= 1);
  CHECK_EQ(gOpenAnswers, 0);
}

static const char *const LOOK = "card.usage.get, hub.status";

// A look every hour, and nothing in between: two questions that the Notecard answers by itself.
static void testLookEveryHour() {
  reset("a look every hour");
  minutes(59);
  CHECK_TEXT(requests(), "");
  minutes(1);
  checkKicks();
  CHECK_TEXT(requests(), LOOK);
  minutes(59);
  CHECK_TEXT(requests(), "");
  for (int i = 0; i < 100; ++i) {
    session();
    minutes(i == 0 ? 1 : 60);
    CHECK_TEXT(requests(), LOOK);
  }
  CHECK(gSerialLogs.empty());
  CHECK_TEXT(Serial.printed, "");
  CHECK_EQ(gNotecardLink.silentMinutes(), 0);
}

// No session: once the Notecard is late it is asked why not, and for a sync that also takes it out
// of a penalty box; after a day it is restarted, and is then not available until the health check
// finds it. The serial log says each.
static void testSilence() {
  reset("a silence");
  gAnswers["hub.sync.status"].texts["status"] =
      "modem: can't connect (111 min remaining) {network}{extended-network-failure}";
  minutes(2 * 60);
  gRequests.clear();
  minutes(60);
  checkKicks();
  CHECK_TEXT(requests(), std::string(LOOK) + ", hub.sync.status, hub.sync allow");
  CHECK_EQ(gSerialLogs.size(), 1);
  CHECK_TEXT(gSerialLogs.back(),
             "Notehub not reached for 3 h: asking for a sync {network}{extended-network-failure}");
  CHECK_TEXT(gNotecardLink.why(), "{network}{extended-network-failure}");
  CHECK_TEXT(Serial.printed, gSerialLogs.back() + "\n");
  for (int i = 0; i < 5; ++i) {
    minutes(60);
    CHECK_TEXT(requests(), LOOK);
  }
  // The next one's reason is the newest.
  gAnswers["hub.sync.status"].texts["status"] = "{no-coverage}";
  minutes(60);
  CHECK_TEXT(requests(), std::string(LOOK) + ", hub.sync.status, hub.sync allow");
  CHECK_TEXT(gSerialLogs.back(), "Notehub not reached for 9 h: asking for a sync {no-coverage}");
  minutes(14 * 60);
  gRequests.clear();
  gKicks = 0;
  CHECK(gNotecardAvailable);
  minutes(60);
  checkKicks();
  CHECK_TEXT(requests(), std::string(LOOK) + ", card.restart");
  CHECK_TEXT(gSerialLogs.back(), "Notehub not reached for 24 h: restarting the Notecard");
  CHECK(!gNotecardAvailable);
  // The health check finds it again a few minutes later.
  minutes(5);
  gNotecardAvailable = true;
  minutes(54);
  CHECK_TEXT(requests(), "");
  minutes(1);
  CHECK_TEXT(requests(), std::string(LOOK) + ", hub.sync.status, hub.sync allow");
  // A session: the log says that it is over, and the daily report tells how long it was.
  session();
  gSerialLogs.clear();
  Serial.printed.clear();
  minutes(60);
  CHECK_TEXT(requests(), LOOK);
  CHECK_EQ(gSerialLogs.size(), 1);
  CHECK_TEXT(gSerialLogs.back(), "Notehub reached again after 25 h or more");
  CHECK_TEXT(Serial.printed, "Notehub reached again after 25 h or more\n");
  CHECK_EQ(gNotecardLink.gapMinutes(), 25 * 60);
  CHECK_EQ(gNotecardLink.gapRestarts(), 1);
  CHECK_TEXT(gNotecardLink.gapWhy(), "{no-coverage}");
  CHECK_TEXT(gNotecardLink.why(), "");
  CHECK_EQ(gOpenAnswers, 0);
}

// Two silences before the daily report is made, with a reason each. The report tells the longer one
// with the reason that the Notecard gave in it, whichever of them came first, and one that is made
// while the second lasts tells the first with its own.
static void testReasonsOfTwoSilences() {
  for (int longerFirst = 0; longerFirst <= 1; ++longerFirst) {
    reset(longerFirst != 0 ? "two silences, the longer one first" : "two silences, the shorter one first");
    minutes(60);
    session();
    minutes(60);
    const int hours[2] = {longerFirst != 0 ? 14 : 4, longerFirst != 0 ? 4 : 14};
    const char *const codes[2] = {longerFirst != 0 ? "{no-coverage}" : "{network}",
                                  longerFirst != 0 ? "{network}" : "{no-coverage}"};
    for (int i = 0; i < 2; ++i) {
      gAnswers["hub.sync.status"].texts["status"] = codes[i];
      minutes(hours[i] * 60);
      CHECK_TEXT(gNotecardLink.why(), codes[i]);
      CHECK_EQ(gNotecardLink.gapMinutes(), i == 0 ? 0 : hours[0] * 60);
      CHECK_TEXT(gNotecardLink.gapWhy(), i == 0 ? "" : codes[0]);
      session();
      minutes(60);
    }
    CHECK_EQ(gNotecardLink.gapMinutes(), 14 * 60);
    CHECK_EQ(gNotecardLink.gapRestarts(), 0);
    CHECK_TEXT(gNotecardLink.gapWhy(), "{no-coverage}");
    CHECK_TEXT(gNotecardLink.why(), "");
  }
}

// The Notecard does not answer what it is asked to do, or says that it cannot: the serial monitor
// says so, and the look goes on as if it had. The reason is the one it gave before when it gives
// none now.
static void testStepNotTaken() {
  reset("a step not taken");
  gAnswers["hub.sync.status"].texts["status"] = "{no-coverage}";
  minutes(3 * 60);
  gSilent["hub.sync.status"] = true;
  gSilent["hub.sync"] = true;
  Serial.printed.clear();
  minutes(6 * 60);
  CHECK_TEXT(Serial.printed,
             "Notehub not reached for 9 h: asking for a sync {no-coverage}\n"
             "WARNING: the Notecard did not take it: no answer\n");
  CHECK_TEXT(gNotecardLink.why(), "{no-coverage}");
  minutes(14 * 60);
  Serial.printed.clear();
  gAnswers["card.restart"].texts["err"] = "cannot do that {dfu-in-progress}";
  minutes(60);
  CHECK_TEXT(Serial.printed,
             "Notehub not reached for 24 h: restarting the Notecard\n"
             "WARNING: the Notecard did not take it: cannot do that {dfu-in-progress}\n");
  CHECK(!gNotecardAvailable);
  CHECK_EQ(gOpenAnswers, 0);
}

// A client that goes over to ECO or LOW_POWER while its Notecard is late: by the longer check-ins it is
// late no more, and nothing is asked of it. But there was no session, and the serial log says that
// Notehub is reached again only once there is one. The daily report tells of all of it.
static void testPowerStateChangesWhileLate() {
  for (const PowerState state : {POWER_STATE_ECO, POWER_STATE_LOW_POWER}) {
    reset(state == POWER_STATE_ECO ? "ECO while it is late" : "LOW_POWER while it is late");
    gAnswers["hub.sync.status"].texts["status"] = "{network}";
    minutes(60);
    session();
    minutes(60);
    minutes(4 * 60);
    CHECK_EQ(gSerialLogs.size(), 1);
    CHECK_TEXT(gSerialLogs.back(), "Notehub not reached for 3 h: asking for a sync {network}");
    gPowerState = state;
    gNotecardInboundMinutes = state == POWER_STATE_ECO ? 240 : 720;
    minutes(4 * 60);
    CHECK_EQ(gSerialLogs.size(), 1);
    CHECK_EQ(gNotecardLink.gapMinutes(), 0);
    session();
    minutes(60);
    CHECK_EQ(gSerialLogs.size(), 2);
    CHECK_TEXT(gSerialLogs.back(), "Notehub reached again after 8 h or more");
    CHECK_EQ(gNotecardLink.gapMinutes(), 8 * 60);
    CHECK_TEXT(gNotecardLink.gapWhy(), "{network}");
  }
}

// A Notecard on grid power, with an open session: its count stands still.
static void testConnectedClient() {
  reset("connected");
  gConfig.solarPowered = false;
  gAnswers["hub.status"].flags["connected"] = true;
  minutes(100 * 60);
  CHECK_EQ(gNotecardLink.silentMinutes(), 0);
  CHECK(gSerialLogs.empty());
  gAnswers["hub.status"].flags["connected"] = false;
  // The check-in interval it had on solar power is no longer one: late after 3 hours.
  gNotecardInboundMinutes = 720;
  minutes(2 * 60);
  CHECK(gSerialLogs.empty());
  minutes(60);
  CHECK_EQ(gSerialLogs.size(), 1);
}

// Solar power: late goes by the check-ins that the Notecard was given, and by those of its power
// state where they are longer or it is not known what it has.
static void testCheckInsOfThePowerState() {
  const struct {
    PowerState state;
    int given;
    uint32_t lateHours;
  } wants[] = {
      {POWER_STATE_NORMAL, 60, 3},      {POWER_STATE_NORMAL, 0, 3},     {POWER_STATE_NORMAL, 240, 9},
      {POWER_STATE_ECO, 240, 9},        {POWER_STATE_ECO, 0, 9},        {POWER_STATE_ECO, 60, 9},
      {POWER_STATE_LOW_POWER, 720, 25}, {POWER_STATE_LOW_POWER, 0, 25}, {POWER_STATE_NORMAL, 720, 25},
  };
  for (const auto &want : wants) {
    reset("check-ins of the power state");
    gPowerState = want.state;
    gNotecardInboundMinutes = want.given;
    minutes((int)(want.lateHours - 1) * 60);
    CHECK(gSerialLogs.empty());
    minutes(60);
    CHECK_EQ(gSerialLogs.size(), 1);
  }
  // A client that awaits its configuration has its Notecard look for it every 5 minutes.
  reset("awaiting its configuration");
  gConfig.monitorCount = 0;
  gPowerState = POWER_STATE_LOW_POWER;
  gNotecardInboundMinutes = 5;
  minutes(2 * 60);
  CHECK(gSerialLogs.empty());
  minutes(60);
  CHECK_EQ(gSerialLogs.size(), 1);
}

// No look while the Notecard does not answer, an update is staged or the battery is critical: the
// first pass after it looks, and counts that time too.
static void testNoLook() {
  for (int why = 0; why < 3; ++why) {
    reset(why == 0 ? "not available" : why == 1 ? "update staged" : "battery critical");
    minutes(60);
    session();
    minutes(60);
    gRequests.clear();
    gNotecardAvailable = why != 0;
    gDfuInProgress = why == 1;
    gPowerState = why == 2 ? POWER_STATE_CRITICAL_HIBERNATE : POWER_STATE_NORMAL;
    minutes(5 * 60);
    CHECK_TEXT(requests(), "");
    gNotecardAvailable = true;
    gDfuInProgress = false;
    gPowerState = POWER_STATE_NORMAL;
    minutes(1);
    CHECK_TEXT(requests(), std::string(LOOK) + ", hub.sync.status, hub.sync allow");
    CHECK_EQ(gNotecardLink.silentMinutes(), 5 * 60 + 1);
    minutes(59);
    CHECK_TEXT(requests(), "");
    minutes(1);
    CHECK_TEXT(requests(), LOOK);
  }
}

// A Notecard that answers again after four days, and has not got through since: it is restarted at
// once, and the serial log has the hours of it all.
static void testLongTimeWithoutLooks() {
  reset("a long time without looks");
  minutes(60);
  session();
  minutes(60);
  gNotecardAvailable = false;
  minutes(100 * 60);
  gNotecardAvailable = true;
  gRequests.clear();
  minutes(1);
  CHECK_TEXT(requests(), std::string(LOOK) + ", card.restart");
  CHECK_TEXT(gSerialLogs.empty() ? "" : gSerialLogs.back(), "Notehub not reached for 100 h: restarting the Notecard");
  gNotecardAvailable = true;  // the health check found it again
  session();
  minutes(60);
  CHECK_TEXT(gSerialLogs.back(), "Notehub reached again after 100 h or more");
  CHECK_EQ(gNotecardLink.gapMinutes(), 100 * 60 + 1);
}

// What the Notecard library answers itself when the Notecard does not.
static J noAnswer() {
  J rsp;
  rsp.texts["err"] = "failed to reset Notecard interface {io}";
  rsp.texts["src"] = "note-c";
  return rsp;
}

// No answer to the question for the count, or no memory for one: the failure counts, for the health
// check, no step is taken, and the look an hour later makes up for the time.
static void testNoAnswer() {
  for (int which = 0; which < 3; ++which) {
    reset(which == 0 ? "no usage" : which == 1 ? "no usage, in the library's words" : "no memory");
    const J answer = gAnswers["card.usage.get"];
    if (which == 0) {
      gSilent["card.usage.get"] = true;
    } else if (which == 1) {
      gAnswers["card.usage.get"] = noAnswer();
    } else {
      gNoMemory = true;
    }
    minutes(4 * 60);
    CHECK_EQ(gNotecardFailureCount, 4);
    CHECK(gSerialLogs.empty());
    CHECK_TEXT(requests(), which == 2 ? "" : "card.usage.get, card.usage.get, card.usage.get, card.usage.get");
    CHECK_EQ(gOpenAnswers, 0);
    gSilent.clear();
    gNoMemory = false;
    gAnswers["card.usage.get"] = answer;
    minutes(60);
    CHECK_EQ(gNotecardFailureCount, 4);
    CHECK_EQ(gNotecardLink.silentMinutes(), 5 * 60);
    CHECK_TEXT(requests(), std::string(LOOK) + ", hub.sync.status, hub.sync allow");
  }
}

// An error in place of the count says nothing of a session, nor that there was none: a Notecard that
// gives one every time is not taken for one out of contact. The first look without an error makes up
// for the time, and holds its count against the last one that was given. An open session is one all
// the same.
static void testErrorInPlaceOfTheCount() {
  reset("an error in place of the count");
  minutes(60);
  session();
  minutes(60);
  const J answer = gAnswers["card.usage.get"];
  gAnswers["card.usage.get"] = J();
  gAnswers["card.usage.get"].texts["err"] = "cannot do that {not-supported}";
  for (int failed = 0; failed < 2; ++failed) {
    if (failed != 0) gAnswers["hub.status"].texts["err"] = "unable to connect to notehub {notehub-open-failure}";
    gRequests.clear();
    minutes(5 * 60);
    CHECK_EQ(gRequests.size(), 2 * 5);  // the looks, and nothing asked of the Notecard
    CHECK(gSerialLogs.empty());
    CHECK_EQ(gNotecardFailureCount, 0);
    CHECK_EQ(gNotecardLink.silentMinutes(), 0);
    CHECK_EQ(gOpenAnswers, 0);
  }
  gAnswers["hub.status"] = J();
  const J error = gAnswers["card.usage.get"];
  gAnswers["card.usage.get"] = answer;
  minutes(60);
  CHECK_EQ(gNotecardLink.silentMinutes(), 11 * 60);
  session();
  minutes(60);
  CHECK_EQ(gNotecardLink.silentMinutes(), 0);

  gCase = "an error in place of the count, and an open session";
  gSerialLogs.clear();
  minutes(2 * 60);
  CHECK_EQ(gNotecardLink.silentMinutes(), 2 * 60);
  gAnswers["card.usage.get"] = error;
  gAnswers["hub.status"].flags["connected"] = true;
  minutes(60);
  CHECK_EQ(gNotecardLink.silentMinutes(), 0);
  minutes(5 * 60);
  gAnswers["hub.status"].flags["connected"] = false;
  gAnswers["card.usage.get"] = answer;  // the count of before
  minutes(60);
  CHECK_EQ(gNotecardLink.silentMinutes(), 60);
  CHECK(gSerialLogs.empty());
}

// A connection that failed is an error in the answer of hub.status, which says nothing of "connected"
// then, for as long as none works. The count goes on standing still, and the steps are taken as in
// any silence: an error is not a reason to look away. The same where hub.status is not answered at
// all, although the count is.
static void testFailedConnection() {
  for (int which = 0; which < 4; ++which) {
    reset(which == 0   ? "a connection that failed"
          : which == 1 ? "hub.status: no answer, in the library's words"
          : which == 2 ? "hub.status: no answer"
                       : "hub.status: another error");
    minutes(60);
    session();
    minutes(60);
    if (which == 2) {
      gSilent["hub.status"] = true;
    } else {
      gAnswers["hub.status"] = which == 1 ? noAnswer() : J();
      if (which == 0) gAnswers["hub.status"].texts["err"] = "unable to connect to notehub {notehub-open-failure}";
      if (which == 3) gAnswers["hub.status"].texts["err"] = "cannot tell";
    }
    minutes(2 * 60);
    CHECK_EQ(gNotecardLink.silentMinutes(), 2 * 60);
    gRequests.clear();
    minutes(60);
    checkKicks();
    CHECK_TEXT(requests(), std::string(LOOK) + ", hub.sync.status, hub.sync allow");
    const std::string why = which == 0 ? "{notehub-open-failure}" : "";
    CHECK_TEXT(gSerialLogs.empty() ? "" : gSerialLogs.back(), "Notehub not reached for 3 h: asking for a sync " + why);
    CHECK_TEXT(gNotecardLink.why(), why);
    CHECK_EQ(gNotecardFailureCount, which == 1 || which == 2 ? 3 : 0);
    minutes(20 * 60);
    CHECK_EQ(gSerialLogs.size(), 4);  // after 3, 9, 15 and 21 hours
    gRequests.clear();
    minutes(60);
    CHECK_TEXT(requests(), std::string(LOOK) + ", card.restart");
    CHECK_TEXT(gSerialLogs.back(), "Notehub not reached for 24 h: restarting the Notecard");
    gNotecardAvailable = true;  // the health check found it again
    // A session, whatever hub.status says beside the count that went up
    session();
    minutes(60);
    CHECK_TEXT(gSerialLogs.back(), "Notehub reached again after 24 h or more");
    CHECK_EQ(gNotecardLink.gapMinutes(), 24 * 60);
    CHECK_EQ(gNotecardLink.gapRestarts(), 1);
    CHECK_TEXT(gNotecardLink.gapWhy(), why);
    CHECK_EQ(gOpenAnswers, 0);
  }
}

// The reason has the codes of all that the Notecard says of it, each once: the error of hub.status,
// that of the last sync, and how things stand. The library's word that no answer came is none.
static void testReasonsFromErrors() {
  const char *const failed = "unable to connect to notehub {notehub-open-failure}";
  const char *const sync = "sync error {sync-error}";
  const char *const status = "modem: can't connect (111 min remaining) {network}{sync-error}";
  for (int says = 0; says < 8; ++says) {
    reset("the reason's codes");
    std::string why;
    if ((says & 1) != 0) {
      gAnswers["hub.status"].texts["err"] = failed;
      why += "{notehub-open-failure}";
    }
    if ((says & 2) != 0) {
      gAnswers["hub.sync.status"].texts["err"] = sync;
      why += "{sync-error}";
    }
    if ((says & 4) != 0) {
      gAnswers["hub.sync.status"].texts["status"] = status;
      why += (says & 2) != 0 ? "{network}" : "{network}{sync-error}";
    }
    minutes(3 * 60);
    CHECK_TEXT(gNotecardLink.why(), why);
    CHECK_EQ(gSerialLogs.size(), 1);
    CHECK_TEXT(gSerialLogs.back(), "Notehub not reached for 3 h: asking for a sync " + why);
    // None the next time, and then words without a code: the last one stays, up to the daily report.
    gAnswers["hub.status"] = J();
    gAnswers["hub.sync.status"] = (says & 1) != 0 ? noAnswer() : J();
    minutes(6 * 60);
    CHECK_EQ(gSerialLogs.size(), 2);
    CHECK_TEXT(gNotecardLink.why(), why);
    gAnswers["hub.status"].texts["err"] = "not connected";
    gAnswers["hub.sync.status"] = J();
    gAnswers["hub.sync.status"].texts["status"] = "modem: connecting";
    minutes(6 * 60);
    CHECK_EQ(gSerialLogs.size(), 3);
    CHECK_TEXT(gSerialLogs.back(), "Notehub not reached for 15 h: asking for a sync " + why);
    CHECK_TEXT(gNotecardLink.why(), why);
    gAnswers["hub.status"] = J();
    session();
    minutes(60);
    CHECK_EQ(gNotecardLink.gapMinutes(), 15 * 60);
    CHECK_TEXT(gNotecardLink.gapWhy(), why);
    CHECK_EQ(gOpenAnswers, 0);
  }
  // No answer to the one question: the error that came for the other is the reason all the same.
  for (int library = 0; library <= 1; ++library) {
    reset("the reason of hub.status alone");
    gAnswers["hub.status"].texts["err"] = failed;
    if (library != 0) {
      gAnswers["hub.sync.status"] = noAnswer();
    } else {
      gSilent["hub.sync.status"] = true;
    }
    minutes(3 * 60);
    CHECK_TEXT(gNotecardLink.why(), "{notehub-open-failure}");
    CHECK_TEXT(gSerialLogs.empty() ? "" : gSerialLogs.back(),
               "Notehub not reached for 3 h: asking for a sync {notehub-open-failure}");
    CHECK_EQ(gOpenAnswers, 0);
  }
  // Texts longer than there is room for: no code is cut.
  reset("a long reason");
  gAnswers["hub.status"].texts["err"] = std::string(200, 'x') + " {notehub-open-failure}";
  gAnswers["hub.sync.status"].texts["status"] = "{network}{extended-network-failure}{no-coverage}";
  minutes(3 * 60);
  CHECK_TEXT(gNotecardLink.why(), "{notehub-open-failure}{network}");
  reset("a reason that is too long by itself");
  gAnswers["hub.status"].texts["err"] = std::string(400, 'x') + " {notehub-open-failure}";
  gAnswers["hub.sync.status"].texts["status"] = "{network}";
  minutes(3 * 60);
  CHECK_TEXT(gNotecardLink.why(), "");
}

// The looks go on over the wrap of the clock.
static void testSketchClockWraps() {
  reset("the sketch's clock wraps");
  gNow = 0U - 90U * MINUTE;
  gNotecardLinkMillis = gNow;
  gNotecardLink.look(gNow, true, 1000, 60);
  for (int i = 0; i < 4; ++i) {
    minutes(59);
    CHECK_TEXT(requests(), "");
    session();
    minutes(1);
    CHECK_TEXT(requests(), LOOK);
  }
  CHECK_EQ(gNotecardLink.silentMinutes(), 0);
}

// The signal: weak is the one bar that the Notecard gives the weakest. 0 bars is no reading.
static void testWeakSignal() {
  reset("weak signal");
  for (int bars = -1; bars <= 5; ++bars) {
    J net;
    net.numbers["bars"] = bars;
    net.numbers["rssi"] = -84;
    net.numbers["rsrp"] = -114;
    net.numbers["rsrq"] = -21;
    net.texts["rat"] = "emtc";
    gAnswers["card.wireless"].objects["net"] = net;
    SignalReading signal;
    CHECK_EQ(readWeakSignal(signal), bars == 1);
    CHECK_EQ(signal.bars, bars);
    CHECK(signal.rssi == -84 && signal.rsrp == -114 && signal.rsrq == -21);
    CHECK_TEXT(signal.rat, "emtc");
    checkKicks();
    CHECK_TEXT(requests(), "card.wireless");
  }
  // A longer name of the radio is cut.
  gAnswers["card.wireless"].objects["net"].texts["rat"] = "0123456789";
  SignalReading cut;
  readWeakSignal(cut);
  CHECK_TEXT(cut.rat, "0123456");
  // Bars that stand outside "net" are none (Blues puts them inside), nor is an answer without it.
  gAnswers["card.wireless"] = J();
  gAnswers["card.wireless"].numbers["bars"] = 1;
  SignalReading none;
  std::memset(&none, 0x55, sizeof(none));
  CHECK(!readWeakSignal(none));
  CHECK_EQ(none.bars, 0);
  CHECK(none.rssi == 0 && none.rsrp == 0 && none.rsrq == 0);
  CHECK_TEXT(none.rat, "");
  // No answer, no memory, and a Notecard that is known not to answer, which is not asked.
  gRequests.clear();
  gSilent["card.wireless"] = true;
  CHECK(!readWeakSignal(none));
  CHECK_TEXT(requests(), "card.wireless");
  gNoMemory = true;
  CHECK(!readWeakSignal(none));
  gNoMemory = false;
  gSilent.clear();
  gAnswers["card.wireless"].objects["net"].numbers["bars"] = 1;
  gNotecardAvailable = false;
  std::memset(&none, 0x55, sizeof(none));
  CHECK(!readWeakSignal(none));
  CHECK_EQ(none.bars, 0);
  CHECK_TEXT(requests(), "");
  gNotecardAvailable = true;
  CHECK(readWeakSignal(none));
  CHECK_EQ(gOpenAnswers, 0);
}

int main() {
  testHealthy();
  testOneCheckInMayFail();
  testLateMinutes();
  testStepsOfASilence();
  testFromTheStart();
  testGap();
  testStepsAfterASession();
  testConnected();
  testCountGoesBackOrIsMissing();
  testCheckInsChange();
  testLongerCheckInsWhileLate();
  testLooksLeftOut();
  testClockWraps();
  testStatusCodes();
  testLookEveryHour();
  testSilence();
  testReasonsOfTwoSilences();
  testPowerStateChangesWhileLate();
  testStepNotTaken();
  testConnectedClient();
  testCheckInsOfThePowerState();
  testNoLook();
  testLongTimeWithoutLooks();
  testNoAnswer();
  testErrorInPlaceOfTheCount();
  testFailedConnection();
  testReasonsFromErrors();
  testSketchClockWraps();
  testWeakSignal();
  std::printf("notecard_link: %d checks, %d failed\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
