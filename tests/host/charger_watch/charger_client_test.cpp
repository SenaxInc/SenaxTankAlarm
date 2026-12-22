// The client's own charger code on a simulated SunSaver MPPT: the Opta's side of
// TankAlarm-112025-Common/src/TankAlarm_Solar.cpp, whole, with TankAlarm_ChargerWatch.h, and the
// client sketch's noteChargerPoll() and sendChargerAlarm(), lifted out of the sketch
// (../tools/lift_from_sketch.py). What is asked of the charger, and when; that nothing is written
// to it; that a reply which comes late is never taken for another register's; and the alarm notes.
//
//   make -C tests/host/charger_watch test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # v7.4.3

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <Arduino.h>
#include <ArduinoJson.h>
#include "../panel_client/failing_alloc.h"

#ifndef CLIENT_SKETCH
#define CLIENT_SKETCH "../../../TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino"
#endif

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
#define CHECK_TEXT(got, want)                                                                               \
  do {                                                                                                      \
    ++gChecks;                                                                                              \
    const std::string got_ = (got);                                                                         \
    const std::string want_ = (want);                                                                       \
    if (got_ != want_) {                                                                                    \
      ++gFailures;                                                                                          \
      printf("FAIL %s:%d:\n  got  \"%s\"\n  want \"%s\"\n", __FILE__, __LINE__, got_.c_str(), want_.c_str()); \
    }                                                                                                       \
  } while (0)
#define CHECK_NUM(got, want)                                                                \
  do {                                                                                      \
    ++gChecks;                                                                              \
    const long long got_ = (long long)(got);                                                \
    const long long want_ = (long long)(want);                                              \
    if (got_ != want_) {                                                                    \
      ++gFailures;                                                                          \
      printf("FAIL %s:%d: %s is %lld, want %lld\n", __FILE__, __LINE__, #got, got_, want_); \
    }                                                                                       \
  } while (0)

// ---------------------------------------------------------------------------------------------
// The reader, built as for the Opta
// ---------------------------------------------------------------------------------------------

// The watchdog: when it was last kicked, and the longest that the reader has left it since.
class Watchdog {
 public:
  static Watchdog &get_instance() {
    static Watchdog one;
    return one;
  }
  void kick() {
    longestMs = std::max(longestMs, hostMillis - lastMs);
    lastMs = hostMillis;
  }
  uint32_t lastMs = 0, longestMs = 0;
};

#define ARDUINO_OPTA 1
#define ARDUINO_ARCH_MBED 1
// TankAlarm_Common.h stays out, by its own guard: all that the reader takes from it is the macro
// for the watchdog, as TankAlarm_Platform.h has it.
#define TANKALARM_COMMON_H
#define TANKALARM_WATCHDOG_KICK(watchdog) (watchdog).kick()
#include "TankAlarm_Solar.cpp"

#include "TankAlarm_ChargerWatch.h"

// ---------------------------------------------------------------------------------------------
// The sketch's functions, and stand-ins for what they use of it
// ---------------------------------------------------------------------------------------------

#define JsonDocument TestJsonDocument
#define ALARM_FILE "alarm.qo"

static const double T0 = 1798000042.0;  // December 2026, 42 seconds into a minute

static SolarManager gSolarManager;
static charger::Rounds gChargerRounds;
static charger::Watch gChargerWatch;
static char gDeviceUID[48] = "dev:860000000000001";
struct {
  char siteName[32];
  SolarConfig solarCharger;
} static gConfig;

static double gClockAtStart = T0;  // 0: not set
static double currentEpoch() { return gClockAtStart > 0.0 ? gClockAtStart + hostMillis / 1000.0 : 0.0; }
// As TankAlarm_Utils.h has it.
static float roundTo(float val, int decimals) {
  float multiplier = pow(10, decimals);
  return round(val * multiplier) / multiplier;
}
static std::vector<std::string> gLog;
static void addSerialLog(const char *message) { gLog.push_back(message); }

static std::string jsonOf(JsonVariantConst v) {
  std::string text;
  serializeJson(v, text);
  return text;
}

struct Note {
  std::string file, json;
  bool sync;
};
static std::vector<Note> gNotes;
static bool gKickOwed = false;  // a note went out, and the watchdog has not been kicked since
static void publishNote(const char *file, JsonDocument &doc, bool syncNow) {
  gNotes.push_back({file, jsonOf(doc), syncNow});
  gKickOwed = true;
}
static void dfuKickWatchdog() {
  gKickOwed = false;
  Watchdog::get_instance().kick();
}

#include <charger_client_lifted.inc>

// ---------------------------------------------------------------------------------------------
// The client
// ---------------------------------------------------------------------------------------------

static const uint32_t POLL_MS = SOLAR_DEFAULT_POLL_INTERVAL_SEC * 1000UL;

static uint16_t rawVolts(float v) { return (uint16_t)lroundf(v * SS_SCALE_DIVISOR / SS_SCALE_VOLTAGE_12V); }

// A charger with a value of its own in every register that the client reads, so that a value taken
// for another register's shows. The registers that the specification does not have, 0x35 and 0x36
// among them, are refused.
static void fillCharger() {
  gWire = SunSaverWire();
  gWire.registers = {
      {0x08, 4236},   // 12.50 V
      {0x09, 5911},   // 17.44 V
      {0x0B, 911},    // 2.20 A
      {0x0C, 33},     // 0.08 A: a TankAlarm on LOAD
      {0x0D, 0x0021}, {0x0F, 0x0013}, {0x10, 0x0011},                 // 33, 19 and 17 degrees
      {0x12, 0x0000}, {0x1B, 0x0000}, {0x23, 0x0000}, {0x24, 0x0040},  // no fault; "current limit"
      {0x2F, 0x0000}, {0x30, 0x0040}, {0x31, 0x0000}, {0x32, 0x0080},  // two that raise no alarm
      {0x17, 0x0002}, {0x18, 0x1234}, {0x1F, 0x0001}, {0x20, 0x4321},
      {0x1A, 0x0001}, {0x1C, 3768},                                    // LOAD on; cut-off 11.12 V
      {0x28, 5700},   {0x29, 2980},   {0x2A, 7190},                    // the last sweep
      {0x33, 4100},                                                    // the lowest voltage ever
  };
}

static void startClient(uint32_t timeoutMs = 1000) {
  fillCharger();
  hostMillis = 5000;
  Serial.printed.clear();
  gLog.clear();
  gNotes.clear();
  gClockAtStart = T0;
  heapLeft(-1);
  strcpy(gConfig.siteName, "Silas");
  gSolarManager = SolarManager();
  gSolarManager.resetModbusErrorStats();
  gChargerRounds = charger::Rounds();
  gChargerWatch = charger::Watch();
  gConfig.solarCharger = gSolarManager.getConfig();
  gConfig.solarCharger.enabled = true;
  gConfig.solarCharger.modbusTimeoutMs = (uint16_t)timeoutMs;
}
static void beginCharger() {
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  gWire.requests.clear();
}

// What loop() does in a pass, at the time `now` that it took as the pass began: testLoop() holds
// this against the sketch. True where the pass had a poll in it.
static bool loopPass(unsigned long now) {
  Watchdog::get_instance().lastMs = hostMillis;
  if (gSolarManager.isEnabled()) {
    if (gSolarManager.poll(now)) {
      noteChargerPoll();
      return true;
    }
  }
  return false;
}
// The next poll, at the next whole minute.
static void pass() {
  hostMillis = std::max(hostMillis, (hostMillis / POLL_MS + 1) * POLL_MS);
  loopPass(millis());
}
static void passes(int count) {
  for (int i = 0; i < count; ++i) {
    pass();
  }
}

// The registers asked for since the last call: "08 09 0B", with "04:" before one asked by function 4.
static std::string asked() {
  std::string text;
  for (const SunSaverWire::Request &r : gWire.requests) {
    char one[16];
    snprintf(one, sizeof(one), "%s%s%02X", text.empty() ? "" : " ", r.function == 4 ? "04:" : "", (unsigned)r.address);
    text += one;
    CHECK(r.function == 3 || r.function == 4);  // reads, of one register at a time
    CHECK_NUM(r.count, 1);
    CHECK_NUM(r.slave, 1);
  }
  gWire.requests.clear();
  gWire.replyMsOf.clear();
  return text;
}
static std::string block(bool linkUp = true) {
  JsonDocument doc;
  gChargerWatch.writeDay(doc.to<JsonObject>(), linkUp);
  return jsonOf(doc);
}

static const char *const GROUPS[charger::Rounds::GROUPS] = {"12 1B 23 24", "2F 30 31 32", "28 29 2A 28",
                                                            "0D 0F 10",    "17 18 17",    "1F 20 1F"};
static const std::string POLL = "08 09 0B 0C";
// The setpoints' probe, while one of its registers is refused: at the reader's start, and then with
// every eleventh poll.
static const std::string PROBE = " 33 35 04:35";
static const int PROBE_EVERY = SOLAR_SETPOINT_PROBE_REST_POLLS + 1;

// The first start after the client's own (so it is the first test): nothing was asked of the charger
// before, and it does not wait for a reply.
static void testFirstStart() {
  startClient();
  hostMillis = 0;
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  CHECK_NUM(gWire.requests[0].atMs, 0);
}

static void testWhatIsAsked() {
  CHECK_NUM(PROBE_EVERY, 11);
  startClient();
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  CHECK_TEXT(asked(), "08 " + POLL + PROBE);
  for (int poll = 1; poll <= 6 * charger::Rounds::GROUPS; ++poll) {
    pass();
    CHECK_TEXT(asked(), POLL + (poll % PROBE_EVERY == 0 ? PROBE : "") + " 1A 1C " + GROUPS[(poll - 1) % charger::Rounds::GROUPS]);
    CHECK(gSolarManager.lastPollClean());
  }
  CHECK(gNotes.empty());
  // All of it, as the daily report has it. The sweep is the one that the client found at its start.
  CHECK_TEXT(block(), "{\"chg\":{\"ls\":1,\"lvd\":11.12,\"flt\":[0,64,192],\"ai\":135732,\"ao\":82721,\"ta\":[19,19],\"th\":33,\"tb\":[17,17]}}");
  gWire.registers[0x29] = 3200;
  passes(6);
  CHECK_TEXT(block(), "{\"chg\":{\"ls\":1,\"lvd\":11.12,\"flt\":[0,64,192],\"ai\":135732,\"ao\":82721,\"pm\":48.3,\"vmp\":16.8,\"voc\":21.2,"
                      "\"ta\":[19,19],\"th\":33,\"tb\":[17,17]}}");

  // A controller that has something at the setpoints' addresses, which is no setpoint: the probe
  // gives up after three polls, and the rest goes on.
  startClient();
  gWire.registers[0x35] = 0;
  gWire.registers[0x36] = 0;
  beginCharger();
  pass();
  CHECK_TEXT(asked(), POLL + " 33 35 36 1A 1C 12 1B 23 24");
  pass();
  CHECK_TEXT(asked(), POLL + " 33 35 36 1A 1C 2F 30 31 32");
  for (int poll = 0; poll < 3 * PROBE_EVERY; ++poll) {
    pass();
    CHECK_TEXT(asked(), POLL + " 1A 1C " + GROUPS[(poll + 2) % charger::Rounds::GROUPS]);
  }
  // One that has setpoints there: read once. It is not asked again, also when the first try was for
  // nothing, nor is it while the polls fail.
  startClient();
  gWire.registers[0x33] = rawVolts(14.1f);
  gWire.registers[0x35] = rawVolts(13.4f);
  gWire.registers[0x36] = 0;
  gWire.replyMsOf[6] = SunSaverWire::NEVER;  // the reader's start asks "08 08 09 0B 0C 33 35"
  beginCharger();
  gWire.replyMsOf.clear();
  CHECK(!gSolarManager.getData().setpointsValid);
  passes(4);
  gWire.replyMs = SunSaverWire::NEVER;
  passes(20);
  gWire.replyMs = 60;
  passes(6);
  CHECK(asked().find("33") == std::string::npos);
  CHECK(!gSolarManager.getData().setpointsValid);
  pass();
  CHECK_TEXT(asked().substr(0, 20), POLL + " 33 35 36");
  CHECK(gSolarManager.getData().setpointsValid);
  CHECK(fabsf(gSolarManager.getData().vFloatSetpoint - 13.4f) < 0.01f);
  passes(3 * PROBE_EVERY);
  CHECK(asked().find("33") == std::string::npos);
  // A new start of the reader asks for them at once.
  startClient();
  beginCharger();
  passes(3);
  asked();
  gSolarManager.end();
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  CHECK_TEXT(asked(), "08 " + POLL + PROBE);

  // Nothing is asked for between the polls, or of a charger that is switched off in the settings.
  hostMillis += 100;
  CHECK(!gSolarManager.poll(millis()));
  gConfig.solarCharger.enabled = false;
  gSolarManager.setConfig(gConfig.solarCharger);
  passes(5);
  CHECK_TEXT(asked(), "");
}

// A charger that answers function 4 alone.
static void testInputRegisters() {
  startClient();
  gWire.holding = false;
  gWire.input = true;
  beginCharger();
  pass();
  CHECK_TEXT(asked(), "04:08 04:09 04:0B 04:0C 04:1A 04:1C 04:12 04:1B 04:23 04:24");
  passes(PROBE_EVERY - 2);
  asked();
  pass();
  CHECK_TEXT(asked(), "04:08 04:09 04:0B 04:0C 04:33 04:35 35 04:1A 04:1C 04:17 04:18 04:17");
  CHECK_TEXT(block(), "{\"chg\":{\"ls\":1,\"lvd\":11.12,\"flt\":[0,64,192],\"ai\":135732,\"ao\":82721,\"ta\":[19,19],\"th\":33,\"tb\":[17,17]}}");
}

// Nothing beside the poll's own registers where one of its requests got no answer, also when a
// second try did.
static void testOnlyAfterACleanPoll() {
  for (int before : {4, PROBE_EVERY - 1}) {  // the second with the setpoints' probe in the poll that is looked at
    const size_t requests = before == 4 ? 4 : 7;
    for (size_t lost = 0; lost < requests; ++lost) {
      startClient();
      beginCharger();
      passes(before);
      asked();
      gWire.replyMsOf[lost] = SunSaverWire::NEVER;
      pass();
      CHECK(asked().find("1A") == std::string::npos);
      CHECK(!gSolarManager.lastPollClean());
      CHECK(gSolarManager.getData().lastPollOk);
      // The next one, all answered: on with the group whose turn it was.
      pass();
      CHECK_TEXT(asked(), POLL + " 1A 1C " + GROUPS[before % charger::Rounds::GROUPS]);
    }
  }

  // A controller that never answers for one of the setpoints' registers: its other registers are
  // read all the same, after every poll without the probe.
  for (uint16_t address : {0x33, 0x35, 0x36}) {
    startClient();
    gWire.registers[0x33] = rawVolts(14.1f);
    gWire.registers[0x35] = rawVolts(13.4f);
    gWire.silent.insert(address);
    beginCharger();
    int group = 0;
    for (int poll = 1; poll <= 4 * PROBE_EVERY; ++poll) {
      pass();
      const std::string requests = asked();
      if (poll % PROBE_EVERY == 0) {
        CHECK(requests.find(" 33") != std::string::npos && requests.find("1A") == std::string::npos);
        CHECK(!gSolarManager.lastPollClean());
      } else {
        CHECK_TEXT(requests, POLL + " 1A 1C " + GROUPS[group++ % charger::Rounds::GROUPS]);
      }
      CHECK(gSolarManager.getData().lastPollOk);
    }
    CHECK_TEXT(block(), "{\"chg\":{\"ls\":1,\"lvd\":11.12,\"flt\":[0,64,192],\"ai\":135732,\"ao\":82721,\"ta\":[19,19],\"th\":33,\"tb\":[17,17]}}");
  }

  // A line that is down: a poll that failed, and none of the others.
  startClient();
  beginCharger();
  passes(6);
  const std::string before = block(false);
  asked();
  gWire.replyMs = SunSaverWire::NEVER;
  passes(charger::FRESH_POLLS);
  CHECK(asked().find("1A") == std::string::npos);
  CHECK(!gChargerWatch.stateKnown() && gChargerWatch.cutoffVolts() == 0.0f);
  CHECK_TEXT(block(), before);  // what the day had brought, and nothing of now
  CHECK_TEXT(before, "{\"chg\":{\"flt\":[0,64,192],\"ta\":[19,19],\"th\":33,\"tb\":[17,17]}}");
  // From the start on, too: no function was found that the charger answers.
  startClient();
  gWire.slave = 7;
  beginCharger();
  passes(20);
  CHECK(asked().find("1A") == std::string::npos);
  CHECK_TEXT(block(), "{}");
  uint16_t word = 0;
  CHECK_NUM(gSolarManager.readExtra(0x1A, &word), SolarManager::EXTRA_READ_MISSED);
  CHECK_TEXT(asked(), "");

  // A battery voltage that cannot be one: the poll failed, though all of it was answered.
  startClient();
  beginCharger();
  gWire.registers[0x08] = 100;
  pass();
  CHECK(!gSolarManager.lastPollClean());
  CHECK_TEXT(asked(), POLL);
}

// The first of the other registers that gets no answer is the last one of its poll. The poll itself
// succeeded, and the reader's counts of errors are the polls' alone.
static void testStopsAtAMiss() {
  for (size_t group = 0; group < charger::Rounds::GROUPS; ++group) {
    const std::string all = POLL + " 1A 1C " + GROUPS[group];
    const size_t firstExtra = 4, count = firstExtra + 2 + (strlen(GROUPS[group]) + 1) / 3;
    for (size_t lost = firstExtra; lost < count; ++lost) {
      startClient();
      beginCharger();
      passes((int)group);
      asked();
      const uint32_t errors = gSolarManager.getModbusErrorCount(), timeouts = gSolarManager.getModbusErrTimeout();
      gWire.replyMsOf[lost] = SunSaverWire::NEVER;
      pass();
      CHECK_TEXT(asked(), all.substr(0, POLL.size() + (lost - firstExtra + 1) * 3));
      CHECK(gSolarManager.lastPollClean() && gSolarManager.isCommunicationOk());
      CHECK_NUM(gSolarManager.getModbusErrorCount(), errors);
      CHECK_NUM(gSolarManager.getModbusErrTimeout(), timeouts);
      CHECK_TEXT(gSolarManager.getLastModbusError(), "Illegal function");  // the probe's, as the reader started
      CHECK_NUM(gSolarManager.getLastModbusFailAddress(), 0x35);
      CHECK(gSolarManager.getLastModbusResponseMs() < 100);
      pass();
      const size_t next = lost < firstExtra + 2 ? group : (group + 1) % charger::Rounds::GROUPS;
      CHECK_TEXT(asked(), POLL + " 1A 1C " + GROUPS[next]);
    }
  }
}

// A register that this controller does not have costs its group, and no more.
static void testRefusals() {
  startClient();
  gWire.registers.erase(0x1B);
  gWire.registers.erase(0x1C);
  gWire.registers.erase(0x2A);
  beginCharger();
  passes(6);
  CHECK_TEXT(asked(), POLL + " 1A 1C 12 1B " + POLL + " 1A 1C 2F 30 31 32 " + POLL + " 1A 1C 28 29 2A " + POLL + " 1A 1C 0D 0F 10 " +
                          POLL + " 1A 1C 17 18 17 " + POLL + " 1A 1C 1F 20 1F");
  CHECK_TEXT(block(), "{\"chg\":{\"ls\":1,\"flt\":[0,64,128],\"ai\":135732,\"ao\":82721,\"ta\":[19,19],\"th\":33,\"tb\":[17,17]}}");
}

// The four texts of the library's that say that the controller refused; every other error is a
// request that went without an answer. (The setpoints' probe asks for a register that is not
// there.)
static void testWhatIsARefusal() {
  struct Case {
    const char *text;
    bool refusal;
  };
  static const Case CASES[] = {{"Illegal function", true},
                               {"Illegal data address", true},
                               {"Illegal data value", true},
                               {"Slave device or server failure", true},
                               {"Slave device or server is busy", false},
                               {"Connection timed out", false},
                               {"Invalid CRC", false},
                               {"Invalid data", false},
                               {"", false},
                               {"Illegal", false}};
  for (const Case &c : CASES) {
    startClient();
    gWire.refusal = c.text;
    beginCharger();
    passes(PROBE_EVERY);
    CHECK(gSolarManager.getData().lastPollOk);
    CHECK(gSolarManager.lastPollClean() == c.refusal);
    uint16_t word = 0;
    CHECK_NUM(gSolarManager.readExtra(0x1D, &word), c.refusal ? SolarManager::EXTRA_READ_REFUSED : SolarManager::EXTRA_READ_MISSED);
    CHECK_NUM(gSolarManager.readExtra(0x1C, &word), SolarManager::EXTRA_READ_OK);
  }
}

// ---------------------------------------------------------------------------------------------
// Late replies
// ---------------------------------------------------------------------------------------------

// The hazard itself: a reply that comes after its request was given up answers the next one, and
// is taken for the other register's.
static void testWhatALateReplyDoes() {
  startClient();
  beginCharger();
  passes(2);
  asked();
  gWire.replyMsOf[0] = 1500;
  gWire.replyMsOf[1] = 1500;
  uint16_t word = 0;
  CHECK_NUM(gSolarManager.readExtra(0x1C, &word), SolarManager::EXTRA_READ_MISSED);
  CHECK_NUM(gSolarManager.readExtra(0x1A, &word), SolarManager::EXTRA_READ_OK);
  CHECK_NUM(word, 3768);  // the cut-off, for LOAD's state
  // Once the line has been quiet, what lies there, LOAD's state, is cleared away before a request.
  hostMillis += 60000;
  CHECK_NUM(gSolarManager.readExtra(0x1C, &word), SolarManager::EXTRA_READ_OK);
  CHECK_NUM(word, 3768);
}

// What the block says is what the charger holds, whatever parts of it there are.
static void checkBlockIsTrue() {
  JsonDocument truth, doc;
  deserializeJson(truth, "{\"ls\":1,\"lvd\":11.12,\"ai\":135732,\"ao\":82721,\"ta\":[19,19],\"th\":33,\"tb\":[17,17]}");
  gChargerWatch.writeDay(doc.to<JsonObject>(), true);
  for (JsonPairConst part : doc["chg"].as<JsonObjectConst>()) {
    if (strcmp(part.key().c_str(), "flt") == 0) {
      // Seen so far: of the two words that hold something, none, one or both.
      CHECK_NUM(part.value()[0].as<uint32_t>(), 0);
      CHECK_NUM(part.value()[1].as<uint32_t>() & ~0x0040ul, 0);
      CHECK_NUM(part.value()[2].as<uint32_t>() & ~0x00C0ul, 0);
    } else {
      CHECK_TEXT(jsonOf(part.value()), jsonOf(truth[part.key()]));
    }
  }
}

static void testLateReplies() {
  // Each request of seven polls in turn: late by a little, by most of a time-out, and by several.
  for (uint32_t takes : {1001u, 1090u, 1500u, 1999u, 2600u, 7100u}) {
    for (size_t late = 0; late < 7 * 14; ++late) {
      startClient();
      beginCharger();
      gWire.replyMsOf[late] = takes;
      for (int poll = 0; poll < 16; ++poll) {
        pass();
        checkBlockIsTrue();
      }
      CHECK(gNotes.empty());
      CHECK(gChargerWatch.stateKnown());
      asked();
    }
  }

  // And a poor line: a request in ten late, lost or slow, by a fixed pseudo-random sequence.
  uint32_t seed = 7;
  const auto below = [&seed](uint32_t n) {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 8) % n;
  };
  unsigned long clean = 0, polls = 0, full = 0;
  for (int run = 0; run < 1500; ++run) {
    startClient();
    beginCharger();
    for (size_t i = 0; i < 1000; ++i) {
      const uint32_t what = below(40);
      if (what < 4) {
        gWire.replyMsOf[i] = what == 0 ? SunSaverWire::NEVER : what == 1 ? 990 : 1000 + below(4000);
      }
    }
    for (int poll = 0; poll < 40; ++poll) {
      pass();
      checkBlockIsTrue();
      ++polls;
      clean += gSolarManager.lastPollClean() ? 1 : 0;
    }
    CHECK(gNotes.empty());
    full += block().find("\"ai\"") != std::string::npos ? 1 : 0;
    asked();
  }
  CHECK(clean * 4 > polls && clean * 10 < polls * 9);  // the line was neither good nor dead
  CHECK(full > 200);
}

// What the poll has is what the charger holds.
static void checkPollIsTrue() {
  const SolarData &data = gSolarManager.getData();
  CHECK(fabsf(data.batteryVoltage - 12.50f) < 0.01f && fabsf(data.arrayVoltage - 17.44f) < 0.01f);
  CHECK(fabsf(data.chargeCurrent - 2.20f) < 0.01f && fabsf(data.loadCurrent - 0.08f) < 0.01f);
}

// The next poll does not take the reply to the last request before it for the battery's voltage,
// however short the interval is: it waits after a request that got no answer, and only then.
static void testNextPollAfterAMiss() {
  const uint32_t TICK_MS = 100;  // from one pass of loop() to the next
  for (uint32_t intervalSec : {5u, 7u, 60u}) {
    for (uint32_t timeoutMs : {500u, 1000u, 4000u}) {
      startClient(timeoutMs);
      gConfig.solarCharger.pollIntervalSec = (uint16_t)intervalSec;
      beginCharger();
      // Without a miss the polls come at the interval.
      uint32_t last = 0;
      for (int polls = 0; polls < 12;) {
        const uint32_t now = hostMillis;
        if (loopPass(now)) {
          CHECK(polls == 0 || now - last < intervalSec * 1000 + TICK_MS);
          last = now;
          ++polls;
        }
        hostMillis += TICK_MS;
      }
      // One of the reads beside a poll gets no answer in time, and its reply comes later: at once, up
      // to just before the next poll, or not at all.
      for (size_t lost = 0; lost < 6 * 6; ++lost) {
        for (uint32_t late : {1u, 60u, 700u, 2500u, 4000u, 4990u, SunSaverWire::NEVER}) {
          asked();
          gWire.underWay.clear();
          const size_t extra = lost % 6;  // of the poll after some others, so that each group has its turn
          for (size_t skip = 0; skip < lost / 6;) {
            skip += loopPass(hostMillis) ? 1 : 0;
            hostMillis += TICK_MS;
          }
          asked();
          gWire.replyMsOf[4 + extra] = late == SunSaverWire::NEVER ? late : timeoutMs + late;
          uint32_t missedMs = 0, polls = 0;
          for (uint32_t until = hostMillis + 3 * std::max(intervalSec * 1000, 10000u) + 4 * timeoutMs; hostMillis < until;) {
            const size_t before = gWire.requests.size();
            if (loopPass(hostMillis)) {
              ++polls;
              checkPollIsTrue();
              checkBlockIsTrue();
              if (missedMs != 0) {
                CHECK(gWire.requests[before].atMs - missedMs >= SOLAR_LATE_REPLY_MS);
                missedMs = 0;
              }
              if (before <= 4 + extra && gWire.requests.size() == 5 + extra) {
                missedMs = hostMillis;  // that request was the last of its poll
              }
            }
            hostMillis += TICK_MS;
          }
          CHECK(polls >= 2 && missedMs == 0);
          CHECK(gNotes.empty());
        }
      }
    }
  }

  // The wait ends by the clock, also across the wrap of millis().
  startClient();
  gConfig.solarCharger.pollIntervalSec = 5;
  beginCharger();
  hostMillis = 0xFFFFFFFFul - 3000;
  gSolarManager.forcePollSoon();
  gWire.replyMsOf[4] = SunSaverWire::NEVER;
  CHECK(loopPass(hostMillis));
  const uint32_t missedMs = hostMillis;
  uint32_t waited = 0;
  while (!loopPass(hostMillis) && waited < 20000) {
    hostMillis += TICK_MS;
    waited += TICK_MS;
  }
  CHECK_NUM(waited, SOLAR_LATE_REPLY_MS);
  CHECK(missedMs > 0xFFFF0000ul && hostMillis < 20000);
}

// A start of the reader (new settings) right after a request that got no answer waits for it too,
// and kicks the watchdog meanwhile.
static void testStartAfterAMiss() {
  for (uint32_t late : {1u, 900u, 3000u, 4990u}) {
    for (uint32_t after : {0u, 1500u, 6000u}) {
      startClient();
      beginCharger();
      passes(3);
      asked();
      gWire.replyMsOf[4] = 1000 + late;
      pass();
      const uint32_t missedMs = hostMillis;
      hostMillis += after;
      asked();
      Watchdog::get_instance().kick();
      Watchdog::get_instance().longestMs = 0;
      gSolarManager.end();
      CHECK(gSolarManager.begin(gConfig.solarCharger));
      CHECK_NUM(gWire.requests[0].atMs - missedMs, std::max((uint32_t)SOLAR_LATE_REPLY_MS, after));
      CHECK(Watchdog::get_instance().longestMs <= 1000);
      CHECK_TEXT(asked(), "08 " + POLL + PROBE);
      checkPollIsTrue();
      CHECK(gSolarManager.isCommunicationOk());
    }
  }
}

// The longest that the reader leaves the watchdog is one request to each of the two functions.
static void testWatchdogIsKicked() {
  startClient(4000);
  beginCharger();
  Watchdog::get_instance().longestMs = 0;
  uint32_t longestPassMs = 0;
  for (int poll = 0; poll < 60; ++poll) {
    for (size_t i = 0; i < 20; ++i) {
      gWire.replyMsOf[i] = (i + (size_t)poll) % 4 == 0 && poll % 3 == 0 ? SunSaverWire::NEVER : 3900;
    }
    const uint32_t start = std::max(hostMillis, (hostMillis / POLL_MS + 1) * POLL_MS);
    pass();
    Watchdog::get_instance().kick();
    longestPassMs = std::max(longestPassMs, hostMillis - start);
    asked();
  }
  CHECK(Watchdog::get_instance().longestMs <= 3 * 4000 + 200);
  CHECK(longestPassMs > 30000);  // which the watchdog would not wait for
}

// ---------------------------------------------------------------------------------------------
// The alarm notes
// ---------------------------------------------------------------------------------------------

static void testAlarmNotes() {
  startClient();
  gWire.registers[0x1C] = rawVolts(11.5f);
  beginCharger();
  passes(3);
  CHECK(gNotes.empty());
  Serial.printed.clear();
  gWire.registers[0x08] = rawVolts(11.68f);
  pass();
  CHECK(gNotes.empty());
  pass();
  CHECK_NUM(gNotes.size(), 1);
  CHECK_TEXT(gNotes[0].file, "alarm.qo");
  CHECK(gNotes[0].sync);
  CHECK_TEXT(gNotes[0].json, "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1798000342,\"alert\":\"load_cut_near\","
                             "\"lvd\":11.5,\"bv\":11.68,\"se\":true}");
  CHECK(!gKickOwed);
  const std::string text = "Silas: battery 11.7V; at 11.5V the solar charger switches its LOAD output off, and this TankAlarm with it if LOAD feeds it.";
  CHECK_NUM(gLog.size(), 1);
  CHECK_TEXT(gLog[0], text);
  CHECK(Serial.printed.find(text + "\n") != std::string::npos);
  passes(20);
  CHECK_NUM(gNotes.size(), 1);

  // With the setting for a low battery off, the note goes without the word that asks for a text;
  // the faults go by a setting of their own.
  gConfig.solarCharger.alertOnLowBattery = false;
  gNotes.clear();
  gWire.registers[0x1A] = LOAD_STATE_LVD;
  gWire.registers[0x1B] = SS_LOAD_FAULT_OVERCURRENT;
  passes(6);
  CHECK_NUM(gNotes.size(), 2);
  CHECK_TEXT(gNotes[0].json, "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1798001602,\"alert\":\"load_cut\",\"lvd\":11.5,"
                             "\"bv\":11.68}");
  CHECK_TEXT(gNotes[1].json, "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1798001902,\"alert\":\"charger_fault\","
                             "\"flt\":[0,66,192],\"bv\":11.68,\"se\":true}");
  CHECK_TEXT(gLog.back(), "Silas: the solar charger reports: overload on LOAD (battery 11.7V).");
  gConfig.solarCharger.alertOnLowBattery = true;
  gConfig.solarCharger.alertOnFault = false;
  gNotes.clear();
  gWire.registers[0x1A] = LOAD_STATE_ON;
  gWire.registers[0x08] = rawVolts(12.8f);
  gWire.registers[0x12] = SS_ARRAY_FAULT_ARRAY_HVD;
  gClockAtStart = 0.0;
  passes(6);
  CHECK_NUM(gNotes.size(), 2);
  CHECK_TEXT(gNotes[0].json, "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":0,\"alert\":\"load_on\",\"lvd\":11.5,\"bv\":12.8,"
                             "\"se\":true}");
  CHECK_TEXT(gNotes[1].json, "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":0,\"alert\":\"charger_fault\",\"flt\":[16,66,192],"
                             "\"bv\":12.8}");

  // Nothing on LOAD: the faults alone.
  startClient();
  gWire.registers[0x0C] = 0xFFF0;  // a little under zero, as the bench read it
  gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
  gWire.registers[0x2F] = SS_ARRAY_FAULT_FETS_SHORTED;
  beginCharger();
  passes(12);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gNotes[0].json.find("\"charger_fault\"") != std::string::npos);
}

// Without memory for the whole note none goes out, and it is sent after a later poll.
static void testNoteWithoutMemory() {
  long needed = 0;
  for (long left = 0; left < 40; ++left) {
    startClient();
    beginCharger();
    passes(3);
    gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
    heapLeft(left);
    pass();
    const bool failed = gAlloc.failed > 0;
    heapLeft(-1);
    if (!failed) {
      needed = left;
      CHECK_NUM(gNotes.size(), 1);
      break;
    }
    CHECK(gNotes.empty() && gLog.empty());
    CHECK_NUM(gChargerWatch.owed(), charger::EVENT_NEAR);
    pass();
    CHECK_NUM(gNotes.size(), 1);
    CHECK_TEXT(gNotes[0].json, "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1798000342,\"alert\":\"load_cut_near\","
                               "\"lvd\":11.12,\"bv\":12.5,\"se\":true}");
  }
  CHECK(needed > 0);
}

// ---------------------------------------------------------------------------------------------
// The sketch's loop()
// ---------------------------------------------------------------------------------------------

// loop() calls noteChargerPoll() once, after every try at a poll, in or out of any power state: in
// the block of poll(), at its first level, ahead of the solar alarms that can hold the loop, and
// before the panel's watch.
static void testLoop() {
  std::ifstream file(CLIENT_SKETCH);
  std::stringstream all;
  all << file.rdbuf();
  const std::string sketch = all.str();
  const std::string call = "\n      noteChargerPoll();\n";
  const size_t at = sketch.find(call);
  CHECK(at != std::string::npos);
  CHECK(sketch.find(call, at + 1) == std::string::npos);
  const size_t poll = sketch.rfind("\n  if (gSolarManager.isEnabled()) {\n    if (gSolarManager.poll(now)) {\n", at);
  CHECK(poll != std::string::npos);
  CHECK(sketch.find("\n    }\n", poll) > at);
  const size_t panel = sketch.find("\n      notePanelPoll();\n", poll);
  CHECK(panel != std::string::npos && panel > at && panel < sketch.find("\n    }\n", poll));
  for (const char *alarm : {"gSolarManager.checkAlerts()", "sendSolarAlarm(", "publishNote("}) {
    const size_t first = sketch.find(alarm, poll);
    CHECK(first != std::string::npos && first > at);
  }
  size_t calls = 0;
  for (size_t from = 0; (from = sketch.find("noteChargerPoll()", from)) != std::string::npos; ++from) {
    ++calls;
  }
  CHECK_NUM(calls, 3);  // its declaration, the call and itself
}

int main() {
  testFirstStart();
  testWhatIsAsked();
  testInputRegisters();
  testOnlyAfterACleanPoll();
  testStopsAtAMiss();
  testRefusals();
  testWhatIsARefusal();
  testWhatALateReplyDoes();
  testLateReplies();
  testNextPollAfterAMiss();
  testStartAfterAMiss();
  testWatchdogIsKicked();
  testAlarmNotes();
  testNoteWithoutMemory();
  testLoop();
  printf("charger_client: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
