// The client's own charger code on a simulated SunSaver MPPT: the Opta's side of
// TankAlarm-112025-Common/src/TankAlarm_Solar.cpp, whole, with TankAlarm_ChargerWatch.h, and the
// client sketch's functions from noteChargerPoll() to publishNote(), and its loopSleepMs() and
// updatePowerState(), lifted out of the sketch (../tools/lift_from_sketch.py). What is asked of the
// charger, and when; that nothing is written to it; that a reply which comes late is never taken for
// another register's; the alarm notes, LOAD's ahead of every read that can wait, and each kept, with
// its time, until it is safe with the Notecard or in the note buffer, and has the client's UID;
// that a poll goes on soon after a lost reply, however long the client sleeps; and when the charger's
// own log is read, and its notes go out: after a start, with the daily report and as the server asks
// (tests/host/charger_log has the reading itself).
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

#include "TankAlarm_Battery.h"
#include "TankAlarm_ChargerLog.h"
#include "TankAlarm_ChargerWatch.h"
#include "TankAlarm_PanelDay.h"  // panelday::isTime()

// ---------------------------------------------------------------------------------------------
// The sketch's functions, and stand-ins for what they use of it
// ---------------------------------------------------------------------------------------------

#define JsonDocument TestJsonDocument
#define ALARM_FILE "alarm.qo"
#define DAILY_FILE "daily.qo"
#define TELEMETRY_REQUEST_FILE "telemetry_request.qi"

static const double T0 = 1798000042.0;  // December 2026, 42 seconds into a minute

static SolarManager gSolarManager;
static charger::Rounds gChargerRounds;
// The sketch's watch, which looks at the totals that it is given: a daily report has only what came to
// them, and that would not show each one that is wrong.
struct LookingWatch : charger::Watch {
  unsigned totals = 0;  // that were read
  void addGroup(const charger::Reads &reads) {
    const auto held = [](uint16_t high) { return (uint32_t)gWire.registers[high] << 16 | gWire.registers[(uint16_t)(high + 1)]; };
    if (reads.hasCharge) {
      CHECK_NUM(reads.chargeTenths, held(0x17));
    }
    if (reads.hasLoad) {
      CHECK_NUM(reads.loadTenths, held(0x1F));
    }
    totals += (reads.hasCharge ? 1 : 0) + (reads.hasLoad ? 1 : 0);
    charger::Watch::addGroup(reads);
  }
};
static LookingWatch gChargerWatch;
// The sketch's reader of the charger's own log, which asks for nothing until a test switches it on: the
// tests of all else go by what is asked for at each poll.
struct SwitchedLog : chargerlog::Reader {
  bool on = false;
  template <class Bus>
  bool read(Bus &bus, uint32_t nowSec) {
    return on && chargerlog::Reader::read(bus, nowSec);
  }
};
static SwitchedLog gChargerLog;
static const char *const UID = "dev:860000000000001";
static char gDeviceUID[48];
static bool gConfigDirty = false;
struct MonitorConfig {
  char name[4], relayTargetClient[4];
  uint8_t relayMask, relayMode;
  bool enableServerUpload;
};
struct {
  char siteName[32], deviceUid[32];
  SolarConfig solarCharger;
  BatteryConfig batteryMonitor;
  VinMonitorConfig vinMonitor;  // no divider: the charger alone reads the battery
  // For updatePowerState(): no thresholds of its own, and no monitor whose relays it would move.
  float powerEcoEnterV, powerLowEnterV, powerCriticalEnterV, powerEcoExitV, powerLowExitV, powerCriticalExitV;
  uint8_t monitorCount;
  MonitorConfig monitors[1];
  struct {
    bool enabled, batteryFailureFallback;
    uint8_t batteryFailureThreshold;
  } solarOnlyConfig;
} static gConfig;

static double gClockAtStart = T0;  // 0: not set
static double currentEpoch() { return gClockAtStart > 0.0 ? gClockAtStart + hostMillis / 1000.0 : 0.0; }

// The STM32's RTC backup registers, in one of which the client counts its runs for the run's mark
// and number (chargerRunNumber()). They keep their values through a restart of the client, so
// startClient() leaves them as they are; a test that has the client without power for longer than
// they last sets the count back to nothing. A write takes only while the protection is off, as on the STM32, and
// each start of the client here begins with it on: the count stands still where the sketch stops
// taking it off.
struct RTC_TypeDef {
  int unused;
};
static RTC_TypeDef gRtc;
#define RTC (&gRtc)
struct RTC_HandleTypeDef {
  RTC_TypeDef *Instance;
  int Lock;
};
#define RTC_BKP_DR21 21u
static uint32_t gBackup[32];
static bool gBackupOpen = false;  // the write protection is off (PWR_CR1's DBP bit)
static int gBackupReads = 0, gBackupWrites = 0, gBackupBadHandles = 0;
// (inline: where the sketch stops calling one of these, a check fails, not the build)
static inline void HAL_PWR_EnableBkUpAccess() { gBackupOpen = true; }
static inline uint32_t HAL_RTCEx_BKUPRead(RTC_HandleTypeDef *hrtc, uint32_t backupRegister) {
  if (hrtc->Instance != RTC) ++gBackupBadHandles;
  ++gBackupReads;
  return gBackup[backupRegister];
}
static inline void HAL_RTCEx_BKUPWrite(RTC_HandleTypeDef *hrtc, uint32_t backupRegister, uint32_t data) {
  if (hrtc->Instance != RTC) ++gBackupBadHandles;
  ++gBackupWrites;
  if (gBackupOpen) gBackup[backupRegister] = data;
}
// This run's number in the client's count of its runs, once its mark is made: the count in the lower
// half and the counting's tag in the upper one (charger::nextRunNumber()).
static uint32_t &gRunCount = gBackup[RTC_BKP_DR21];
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

// What publishNote() and lookUpDeviceUid() use of the Notecard's library (note-c), and the note buffer
// in flash, which tests/host/note_buffer tests. Either can fail to take a note, and the library can lack
// the memory for a part of the request.
#define NOTEFILE_SCHEMA_VERSION 1
#define FIRMWARE_VERSION "0.0.0"
static const std::string STAMPS = ",\"_sv\":1,\"fv\":\"0.0.0\"}";  // what publishNote() adds, at the note's end
struct Note {
  std::string file, json;  // without the stamps
  bool sync, buffered;
  bool kept;               // in the note buffer, which was asked to keep it before other notes
  uint32_t atMs;           // when it was safe, ...
  size_t requests;         // ... and what the charger had been asked for by then (gWire.requests)
};
static std::vector<Note> gNotes;  // that are safe
static void keepNote(const std::string &file, std::string json, bool sync, bool buffered, bool kept = false) {
  const size_t end = json.size() - std::min(json.size(), STAMPS.size());
  CHECK_TEXT(json.substr(end), STAMPS);
  gNotes.push_back({file, json.substr(0, end) + "}", sync, buffered, kept, hostMillis, gWire.requests.size()});
}

struct J {
  std::string name, file;       // a request's
  std::string text, request;    // a body's
  std::string err, device;      // an answer's
  bool sync = false, del = false;
  J *body = nullptr;
  ~J() { delete body; }
};
static bool gKickOwed = false;  // a request was made, and the watchdog has not been kicked since
struct FakeNotecard {
  // What becomes of a note: the Notecard answers, or does not; or there is no memory for the request,
  // its file, its sync, its body, or the body's place in it.
  enum Answer { TAKES_IT, AN_ERROR, NO_ANSWER, NO_REQUEST, NO_FILE, NO_SYNC, NO_PARSE, NO_BODY } answer = TAKES_IT;
  static const int ANSWERS = NO_BODY + 1;
  uint32_t takesMs = 0;  // how long a request holds the loop
  unsigned tries = 0, requests = 0;  // notes that were tried, and requests that went out
  std::string lastBody;              // of the last note that went out, taken or not, without the stamps
  // The other request, for its UID: it gives it, or has none yet; or it does not answer; or there is no
  // memory for the request.
  enum UidAnswer { GIVES_UID, HAS_NONE, NO_UID_ANSWER, NO_UID_REQUEST } uidAnswer = GIVES_UID;
  std::string uid = UID;
  unsigned lookUps = 0;
  // The server's requests that wait in TELEMETRY_REQUEST_FILE, and whether the Notecard answers a look at
  // them, or takes one out of the file; and how many looks there were, and requests for a sync.
  std::vector<std::string> waiting;
  bool givesThem = true, takesThemOut = true;
  unsigned looks = 0, syncs = 0;
  J *newRequest(const char *name) {
    J *request = new J;
    request->name = name;
    if (request->name == "note.get" || request->name == "hub.sync") {
      return request;
    }
    const bool forUid = request->name == "hub.get";
    CHECK(forUid || request->name == "note.add");
    ++(forUid ? lookUps : tries);
    if (forUid ? uidAnswer == NO_UID_REQUEST : answer == NO_REQUEST) {
      delete request;
      return nullptr;
    }
    return request;
  }
  bool sendRequest(J *request) {
    CHECK_TEXT(request->name, "hub.sync");
    delete request;
    ++syncs;
    return true;
  }
  J *requestAndResponse(J *request) {
    if (request->name == "note.get") {
      CHECK_TEXT(request->file, TELEMETRY_REQUEST_FILE);
      const bool out = request->del;
      delete request;
      hostMillis += takesMs;
      gKickOwed = true;
      looks += out ? 0 : 1;
      if (!givesThem) {
        return nullptr;
      }
      J *response = new J;
      if (waiting.empty()) {
        response->err = "no notes available in queue {note-noexist}";
        return response;
      }
      response->body = new J;
      response->body->request = waiting.front();
      if (out && takesThemOut) {
        waiting.erase(waiting.begin());
      }
      return response;
    }
    if (request->name == "hub.get") {
      delete request;
      J *response = uidAnswer == NO_UID_ANSWER ? nullptr : new J;
      if (response != nullptr) {
        response->device = uidAnswer == GIVES_UID ? uid : "";
        response->err = uidAnswer == GIVES_UID ? "" : "no UID yet";
      }
      return response;
    }
    CHECK(!request->file.empty() && request->body != nullptr);  // whole
    ++requests;
    lastBody = request->body->text.substr(0, request->body->text.size() - std::min(request->body->text.size(), STAMPS.size())) + "}";
    CHECK(Watchdog::get_instance().lastMs == hostMillis);  // kicked right before it
    hostMillis += takesMs;
    gKickOwed = true;
    J *response = answer == NO_ANSWER ? nullptr : new J;
    if (answer == AN_ERROR) {
      response->err = "notefile is full";
    } else if (response != nullptr) {
      keepNote(request->file, request->body->text, request->sync, false);
    }
    delete request;
    return response;
  }
  void deleteResponse(J *response) { delete response; }
};
static FakeNotecard notecard;
static J *JAddStringToObject(J *j, const char *key, const char *value) {
  CHECK_TEXT(key, "file");
  if (notecard.answer == FakeNotecard::NO_FILE) {
    return nullptr;
  }
  j->file = value;
  return j;
}
static J *JAddBoolToObject(J *j, const char *key, bool value) {
  if (strcmp(key, "delete") == 0) {
    CHECK_TEXT(j->name, "note.get");
    j->del = value;
    return j;
  }
  CHECK_TEXT(key, "sync");
  if (notecard.answer == FakeNotecard::NO_SYNC) {
    return nullptr;
  }
  j->sync = value;
  return j;
}
static J *JParse(const char *text) {
  if (notecard.answer == FakeNotecard::NO_PARSE) {
    return nullptr;
  }
  J *j = new J;
  j->text = text;
  return j;
}
static void JDelete(J *j) { delete j; }
static void JAddItemToObject(J *j, const char *key, J *item) {
  CHECK_TEXT(key, "body");
  if (notecard.answer == FakeNotecard::NO_BODY) {
    JDelete(item);  // as note-c does
    return;
  }
  j->body = item;
}
static J *JGetObjectItem(J *j, const char *key) {
  CHECK_TEXT(key, "body");
  return j->body;
}
static J *JGetObject(J *j, const char *key) { return JGetObjectItem(j, key); }
static const char *JGetString(J *j, const char *key) {
  if (strcmp(key, "request") == 0) {
    return j->request.c_str();
  }
  CHECK(strcmp(key, "err") == 0 || strcmp(key, "device") == 0);
  return strcmp(key, "err") == 0 ? j->err.c_str() : j->device.c_str();
}
static bool gNotecardAvailable = true;
static unsigned gNotecardFailureCount = 0, gFlushes = 0;
static unsigned long gLastSuccessfulNotecardComm = 0;
static bool gBufferTakesIt = true;
static bool bufferNoteForRetry(const char *file, const char *payload, bool syncNow, bool keep) {
  if (gBufferTakesIt) {
    keepNote(file, payload, syncNow, true, keep);
  }
  return gBufferTakesIt;
}
static void flushBufferedNotes() { ++gFlushes; }
static void dfuKickWatchdog() {
  gKickOwed = false;
  Watchdog::get_instance().kick();
}
#define TANKALARM_WATCHDOG_AVAILABLE
#define mbedWatchdog Watchdog::get_instance()

// And what updatePowerState() uses of the sketch: PowerState as it is there, and stand-ins that
// have nothing to do here, as no monitor is configured.
enum PowerState : uint8_t { POWER_STATE_NORMAL = 0, POWER_STATE_ECO = 1, POWER_STATE_LOW_POWER = 2, POWER_STATE_CRITICAL_HIBERNATE = 3 };
enum { MAX_RELAYS = 4, RELAY_MODE_MOMENTARY = 0, RELAY_SRC_ALARM = 1 };
struct {
  bool highAlarmLatched, lowAlarmLatched, sensorFailed;
  float currentValue, lastReportedValue;
} static gMonitorState[1];
// The answers to the Update button, which this suite only counts.
static unsigned gSamples = 0, gReadingsSent = 0;
static void sampleMonitors() { ++gSamples; }
static void sendTelemetry(uint8_t, const char *reason, bool syncNow) {
  CHECK_TEXT(reason, "ondemand");
  CHECK(syncNow);
  ++gReadingsSent;
}
static void setRelayState(uint8_t, bool on) { CHECK(!on); }
static bool isMonitorRelayActive(uint8_t) { return false; }
static void triggerRemoteRelays(const char *, uint8_t, bool) {}
static void activateRelayForMonitor(uint8_t, uint8_t, int, unsigned long) {}
// (No configuration arrives here, so no set-up of the sensors is ever owed after a sleep.)
static void reinitializeHardware() { CHECK(false); }
static void resetTelemetryBaselines() { CHECK(false); }
static void takeStoredSolarCounters() {}
static void saveSolarStateToFlash() {}
static uint32_t noteEpochMinute(double epoch) { return (uint32_t)epoch / 60 * 60; }
static float getEffectiveBatteryVoltage() { return gSolarManager.isCommunicationOk() ? gSolarManager.getData().batteryVoltage : 0.0f; }
static const char *const gEffectiveVoltageSource = "mppt";  // where that one is from: not a divider,
static const uint32_t gVinReadCount = 0;                    // which was never read
static std::string gStates;  // that the client went into
static void sendPowerStateChange(PowerState, PowerState to, float) { gStates += (char)('0' + to); }

static bool gHeapIsEmpty = false;  // for publishNote()'s own buffer
static void *hostMalloc(size_t size) { return gHeapIsEmpty ? nullptr : malloc(size); }
// As the sketch declares it: the lifter's own declarations have no default arguments.
static bool publishNote(const char *fileName, JsonDocument &doc, bool syncNow, bool *sent = nullptr, bool keep = false);

#define malloc hostMalloc
#include <charger_client_lifted.inc>
#undef malloc

// ---------------------------------------------------------------------------------------------
// The client
// ---------------------------------------------------------------------------------------------

static const uint32_t POLL_MS = SOLAR_DEFAULT_POLL_INTERVAL_SEC * 1000UL;
static const uint32_t TICK_MS = 100;  // from one pass of loop() to the next

static uint16_t rawVolts(float v) { return (uint16_t)lroundf(v * SS_SCALE_DIVISOR / SS_SCALE_VOLTAGE_12V); }

// A charger with a value of its own in every register that the client reads, so that a value taken
// for another register's shows. It refuses every other one.
static void fillCharger() {
  gWire = SunSaverWire();
  gWire.registers = {
      {0x08, 4096},   // 12.50 V
      {0x09, 5715},   // 17.44 V
      {0x0B, 911},    // 2.20 A
      {0x0C, 33},     // 0.08 A: a TankAlarm on LOAD
      {0x0D, 0x0021}, {0x0F, 0x0013}, {0x10, 0x0011},                 // 33, 19 and 17 degrees
      {0x12, 0x0000}, {0x1B, 0x0000}, {0x23, 0x0000}, {0x24, 0x0040},  // no fault; "current limit"
      {0x2F, 0x0000}, {0x30, 0x0040}, {0x31, 0x0000}, {0x32, 0x0080},  // two that raise no alarm
      {0x17, 0x0002}, {0x18, 0x1234}, {0x1F, 0x0001}, {0x20, 0x4321},
      {0x1A, 0x0001}, {0x1C, 3768},                                    // LOAD on; cut-off 11.50 V
      {0x28, 5505},   {0x29, 2980},   {0x2A, 6947},                    // the last sweep: 16.8 V, 21.2 V
  };
}

// Whether the last request of the last asked() was given up, and when.
static bool gGivenUp = false;
static uint32_t gGivenUpMs = 0;
// Whether a request has been looked at by asked() since the client's start, and when the last one of
// them was over; and the least that the line rests between two (SOLAR_REQUEST_GAP_MS, but for a test
// that gives the reader another rest).
static bool gAnyEnded = false;
static uint32_t gLastEndedMs = 0;
static uint32_t gLeastRestMs = SOLAR_REQUEST_GAP_MS;
// When the client started, by millis(): startClient()'s five seconds, or where a test sets the time on
// before the reader begins.
static uint32_t gStartedMs = 0;

// An alarm's note without how long its run had gone, the run's mark and the run's number, which every
// one of them has before its "alert" (testAlarmsWithoutAClock() holds them against the poll's time and
// the run's first note): what the tests of other things hold a note against.
static std::string lessRun(const std::string &json) {
  const size_t from = json.find(",\"up\":"), to = json.find(",\"alert\":");
  const size_t mark = json.find(",\"run\":", from == std::string::npos ? 0 : from);
  const size_t number = json.find(",\"rn\":", mark == std::string::npos ? 0 : mark);
  if (from == std::string::npos || to == std::string::npos || mark == std::string::npos || number == std::string::npos || number > to ||
      mark < from + 7 || number < mark + 8 || to < number + 6 || json.find_first_not_of("0123456789", from + 6) != mark ||
      json.find_first_not_of("0123456789", mark + 7) != number || json.find_first_not_of("0123456789", number + 6) != to) {
    return "no up, run and rn before the alert: " + json;
  }
  return json.substr(0, from) + json.substr(to);
}

static void startClient(uint32_t timeoutMs = 1000) {
  fillCharger();
  gGivenUp = false;
  gGivenUpMs = 0;
  gAnyEnded = false;
  gLeastRestMs = SOLAR_REQUEST_GAP_MS;
  hostMillis = gStartedMs = 5000;
  hostMicrosIn = 0;
  gChargerRun = gChargerRunNumber = 0;  // a start of the client, five seconds ago
  gBackupOpen = false;
  gRunLookMillis = 0;
  gRunMs = 0;
  Serial.printed.clear();
  gLog.clear();
  gNotes.clear();
  notecard = FakeNotecard();
  gNotecardAvailable = gBufferTakesIt = true;
  gNotecardFailureCount = gFlushes = 0;
  gHeapIsEmpty = false;
  gClockAtStart = T0;
  heapLeft(-1);
  strcpy(gDeviceUID, UID);
  gConfigDirty = false;
  gConfig = decltype(gConfig)();
  strcpy(gConfig.siteName, "Silas");
  strcpy(gConfig.deviceUid, UID);
  gConfig.batteryMonitor.batteryType = BATTERY_TYPE_AGM;
  gSolarManager = SolarManager();
  gSolarManager.resetModbusErrorStats();
  // The line's rest before a request is the reader's own for as long as the client runs, over a
  // reader that is started again too: a client's start has it as it is built.
  sSolarAsked = false;
  sSolarGapMs = SOLAR_REQUEST_GAP_MS;
  sSolarUnheard = 0;
  sSolarPollRead = false;
  gChargerRounds = charger::Rounds();
  gChargerWatch = LookingWatch();
  gChargerLog = SwitchedLog();
  gChargerLogNoteTime = 0;
  gChargerLogAsked = false;
  gChargerLogAskedMillis = 0;
  gLastTelemetryRequestHandledMillis = 0;
  gSamples = gReadingsSent = 0;
  gPowerState = POWER_STATE_NORMAL;
  gChargerReadMillis = 0;
  gSolarAlarmSent = 0;
  memset(gSolarAlarmMillis, 0, sizeof(gSolarAlarmMillis));
  gSolarCriticalTold = false;
  gConfig.solarCharger = gSolarManager.getConfig();
  gConfig.solarCharger.enabled = true;
  gConfig.solarCharger.modbusTimeoutMs = (uint16_t)timeoutMs;
}
static std::string asked();
// What setup() does. The start's reading counts as a poll does: the first round of the charger's other
// registers follows it.
static void beginCharger() {
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  noteChargerStartRead();
  asked();
}

// What loop() does in a pass, at the time `now` that it took as the pass began: testLoop() holds
// both this and beginCharger() against the sketch. True where a poll was over in the pass.
static bool loopPass(unsigned long now) {
  Watchdog::get_instance().lastMs = hostMillis;
  if (gSolarManager.isEnabled()) {
    noteChargerStartRead();
  }
  if (gSolarManager.isEnabled()) {
    if (gSolarManager.poll(now)) {
      noteChargerPoll();
      return true;
    }
  }
  return false;
}
// The next poll, at the next whole minute: the passes until it is over. (By the count of millis(),
// which starts over every 49.7 days: the minute after that is one all the same.) A reader that is on
// has polled within forty seconds of it; where it is off, those forty seconds pass.
static void nextPoll() {
  hostMillis += POLL_MS - hostMillis % POLL_MS;
  int pass = 0;
  for (; pass < 400 && !loopPass(millis()); ++pass) {
    hostMillis += TICK_MS;
  }
  CHECK(pass < 400 || !gSolarManager.isEnabled());
}
static void nextPolls(int count) {
  for (int i = 0; i < count; ++i) {
    nextPoll();
  }
}

// The registers asked for since the last call: "08 09 0B", with "04:" before one asked by function 4.
// None was asked for while the reply to a request that was given up before it could still come, and
// none before the line had rested since the request before it.
static std::string asked() {
  std::string text;
  for (const SunSaverWire::Request &r : gWire.requests) {
    char one[16];
    snprintf(one, sizeof(one), "%s%s%02X", text.empty() ? "" : " ", r.function == 4 ? "04:" : "", (unsigned)r.address);
    text += one;
    CHECK(r.function == 3 || r.function == 4);  // reads, of one register at a time
    CHECK_NUM(r.count, 1);
    CHECK_NUM(r.slave, 1);
    CHECK(!gGivenUp || r.atMs - gGivenUpMs >= SOLAR_LATE_REPLY_MS);
    gGivenUp = r.givenUp;
    gGivenUpMs = r.givenUpMs;
    CHECK(!gAnyEnded || (uint32_t)(r.atMs - gLastEndedMs) >= gLeastRestMs);
    gAnyEnded = true;
    gLastEndedMs = r.endedMs;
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

static const char *const GROUPS[charger::Rounds::GROUPS] = {"12 1B 23 24", "2F 30 31 32", "28 29 2A 28 29 2A",
                                                            "0D 0F 10",    "17 18 17",    "1F 20 1F"};
// Those of the `round`-th round: 0 is the start's own, and the n-th poll's is n. The faults' and the
// temperatures' groups begin with another register each time they come round.
static std::string ofRound(int round) {
  const int group = round % charger::Rounds::GROUPS, lap = round / charger::Rounds::GROUPS;
  const std::string all = GROUPS[group];
  if (group != 0 && group != 1 && group != 3) {
    return all;
  }
  const size_t first = 3 * (size_t)(lap % (group == 3 ? 3 : 4));
  return first == 0 ? all : all.substr(first) + " " + all.substr(0, first - 1);
}
static const std::string POLL = "08 09 0B 0C";
// What follows a poll that succeeded: LOAD's two registers and the round's group.
static std::string after(int round) { return "1A 1C " + ofRound(round); }
// The first `count` of some registers.
static std::string firstOf(const std::string &registers, size_t count) {
  size_t end = 0;
  for (; count > 0 && end != std::string::npos; --count) {
    end = registers.find(' ', end == 0 ? 0 : end + 1);
  }
  return registers.substr(0, end);
}

// The first start after the client's own (so it is the first test): nothing was asked of the charger
// before, and it does not wait for a reply.
static void testFirstStart() {
  startClient();
  hostMillis = 0;
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  CHECK_NUM(gWire.requests[0].atMs, 0);
}

static void testWhatIsAsked() {
  startClient();
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  CHECK_TEXT(asked(), POLL);
  noteChargerStartRead();
  CHECK_TEXT(asked(), after(0));
  for (int poll = 1; poll <= 12 * charger::Rounds::GROUPS; ++poll) {
    nextPoll();
    CHECK_TEXT(asked(), POLL + " " + after(poll));
    CHECK(gSolarManager.lastPollClean());
    gWire.registers[0x18] = (uint16_t)(0x1234 + poll / 10);
    gWire.registers[0x20] = (uint16_t)(0x4321 + poll / 30);
  }
  CHECK(gNotes.empty());
  // All of it, as the daily report has it. The sweep is the one that the client found at its start.
  // The amp hours are of 66 minutes: from the fourth and the fifth poll to the last but two and but one.
  CHECK_TEXT(block(), "{\"chg\":{\"ls\":1,\"lvd\":11.5,\"flt\":[0,64,192],\"ai\":6,\"aih\":1,\"ao\":2,\"aoh\":1,"
                      "\"ta\":[19,19],\"th\":33,\"tb\":[17,17]}}");
  gWire.registers[0x29] = 3200;
  nextPolls(6);
  CHECK_TEXT(block(), "{\"chg\":{\"ls\":1,\"lvd\":11.5,\"flt\":[0,64,192],\"ai\":7,\"aih\":1,\"ao\":2,\"aoh\":1,"
                      "\"pm\":48.3,\"vmp\":16.8,\"voc\":21.2,\"ta\":[19,19],\"th\":33,\"tb\":[17,17]}}");

  // One that gives nothing beside the poll's four: the groups have their turn once LOAD's two
  // registers are left out for a while.
  startClient();
  for (const auto &one : gWire.registers) {
    if (one.first < 0x08 || one.first > 0x0C) {
      gWire.silent.insert(one.first);
    }
  }
  beginCharger();
  nextPolls(2 * charger::Rounds::SILENT_ROUNDS - 1);
  CHECK(asked().find("12") == std::string::npos);
  nextPoll();
  CHECK_TEXT(asked(), POLL + " 12");
  CHECK_TEXT(block(), "{\"chg\":{}}");

  // Nothing is asked for between the polls, or of a charger that is switched off in the settings.
  hostMillis += 100;
  CHECK(!gSolarManager.poll(millis()));
  gConfig.solarCharger.enabled = false;
  gSolarManager.setConfig(gConfig.solarCharger);
  nextPolls(5);
  CHECK_TEXT(asked(), "");
}

// A panel in daylight that brings no charge, at three polls in a row, while the battery is more than
// 0.2 V under the float voltage: that is 13.4 V, by the measure of the setting for a low battery.
static void testNoCharge() {
  for (float bank : {1.0f, 2.0f}) {
    for (float above : {-0.05f, 0.05f}) {
      startClient();
      gConfig.solarCharger.batteryLowVoltage = bank * BATTERY_VOLTAGE_LOW;
      const float volts = bank * 13.4f - 0.2f + above;
      gWire.registers[0x08] = rawVolts(volts);
      gWire.registers[0x09] = rawVolts(volts + 3.2f);
      gWire.registers[0x0B] = 0;
      beginCharger();
      nextPoll();
      CHECK(!gSolarManager.getData().noChargeAlertActive);
      nextPoll();
      CHECK(gSolarManager.getData().noChargeAlertActive == (above < 0.0f));
    }
  }
}

// ---------------------------------------------------------------------------------------------
// The alarms of the battery's limits and of the link (noteSolarAlert(), sendSolarAlarm())
// ---------------------------------------------------------------------------------------------

// What loop() does in a pass with these alarms on: the charger's own first (noteChargerPoll()), then
// what the poll asks an alarm for. testLoop() holds it against the sketch.
static bool alarmPass(unsigned long now) {
  Watchdog::get_instance().lastMs = hostMillis;
  noteChargerStartRead();
  if (gSolarManager.poll(now)) {
    noteChargerPoll();
    SolarAlertType alert = gSolarManager.checkAlerts();
    noteSolarAlert(alert, now);
    return true;
  }
  return false;
}
static void alarmPoll() {
  hostMillis += POLL_MS - hostMillis % POLL_MS;
  int pass = 0;
  for (; pass < 400 && !alarmPass(millis()); ++pass) {
    hostMillis += TICK_MS;
  }
  CHECK(pass < 400);
}
static void alarmPolls(int count) {
  for (int i = 0; i < count; ++i) {
    alarmPoll();
  }
}
// The alarms among the notes since the last call, by their names, each with "!" where it asks for a
// text and an email: "battery_low battery_critical! ". Each went out with a sync of its own.
static std::string alarmsTold() {
  std::string text;
  for (const Note &note : gNotes) {
    const size_t at = note.json.find("\"alert\":\"");
    CHECK(at != std::string::npos && note.file == "alarm.qo" && note.sync);
    if (at == std::string::npos) {
      continue;
    }
    const size_t from = at + 9;
    text += note.json.substr(from, note.json.find('"', from) - from);
    text += note.json.find("\"se\":true") != std::string::npos ? "! " : " ";
  }
  gNotes.clear();
  return text;
}
static void setBattery(float volts) { gWire.registers[0x08] = rawVolts(volts); }

// The limits as a client has them that was given none, and what each brings: a note when the battery
// passes it, and one an hour for as long as it stays there.
static void testBatteryAlarms() {
  startClient();
  CHECK(gConfig.solarCharger.batteryLowVoltage == 12.0f);
  CHECK(gConfig.solarCharger.batteryCriticalVoltage == 11.8f);
  CHECK(gConfig.solarCharger.batteryHighVoltage == 15.2f);
  CHECK(gConfig.solarCharger.alertOnLowBattery);
  beginCharger();
  setBattery(12.01f);
  alarmPolls(5);
  CHECK_TEXT(alarmsTold(), "");
  // Under the low limit: at once, with the reading, and without a text.
  setBattery(11.99f);
  alarmPoll();
  CHECK_NUM(gNotes.size(), 1);
  CHECK_TEXT(gNotes.empty() ? "" : gNotes[0].json,
             "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":" +
                 std::to_string((uint32_t)(T0 + hostMillis / 1000.0) / 60 * 60) +
                 ",\"alert\":\"battery_low\",\"bv\":11.99,\"av\":17.44,\"ic\":2.2}");
  CHECK_TEXT(alarmsTold(), "battery_low ");
  CHECK_NUM(gLog.size(), 1);
  CHECK_TEXT(gLog.empty() ? "" : gLog[0], "Solar: Battery voltage low (11.99V)");
  // Then once an hour.
  for (int hour = 0; hour < 3; ++hour) {
    alarmPolls(59);
    CHECK_TEXT(alarmsTold(), "");
    alarmPoll();
    CHECK_TEXT(alarmsTold(), "battery_low ");
  }
  // Under the critical limit: at once, though the low battery was told a minute ago, and with a text.
  setBattery(11.79f);
  alarmPoll();
  CHECK_NUM(gNotes.size(), 1);
  CHECK(!gNotes.empty() && gNotes[0].json.find(",\"alert\":\"battery_critical\",\"bv\":11.79,\"av\":17.44,\"ic\":2.2,\"se\":true}") !=
                               std::string::npos);
  CHECK_TEXT(alarmsTold(), "battery_critical! ");
  // The notes of the hours after it ask for none: the battery is as it was told to be. Up to v2.7.1
  // each did, and nothing ended them but CRITICAL_HIBERNATE, which began at the same voltage.
  for (int hour = 0; hour < 30; ++hour) {
    alarmPolls(59);
    CHECK_TEXT(alarmsTold(), "");
    alarmPoll();
    CHECK_TEXT(alarmsTold(), "battery_critical ");
  }
  // Nor does one after the battery was above the critical limit only: it was low all the while.
  setBattery(11.99f);
  alarmPolls(61);
  CHECK_TEXT(alarmsTold(), "battery_low battery_low ");
  setBattery(11.79f);
  alarmPolls(61);
  CHECK_TEXT(alarmsTold(), "battery_critical battery_critical ");
  // One poll that reads the battery at the low limit or above ends that: the next time it is critical
  // is told by a text again. (The register's next count above 12.0 V is 12.003 V.)
  gWire.registers[0x08] = 3933;
  CHECK(3933 * 100.0f / 32768.0f >= 12.0f && 3932 * 100.0f / 32768.0f < 12.0f);
  alarmPoll();
  CHECK_TEXT(alarmsTold(), "");
  setBattery(11.79f);
  alarmPolls(3);
  CHECK_TEXT(alarmsTold(), "");  // within the hour of the last one
  alarmPolls(58);
  CHECK_TEXT(alarmsTold(), "battery_critical! ");
  alarmPolls(60);
  CHECK_TEXT(alarmsTold(), "battery_critical ");

  // A reading at the low limit itself ends the low spell too: there the battery is not low
  // (SolarManager::checkAlerts()). With limits of the owner's, as no count of the register is 12.0 V:
  // 4096 is 12.5 V.
  startClient();
  gConfig.solarCharger.batteryLowVoltage = 12.5f;
  gConfig.solarCharger.batteryCriticalVoltage = 12.0f;
  beginCharger();
  setBattery(11.90f);
  alarmPoll();
  CHECK_TEXT(alarmsTold(), "battery_critical! ");
  gWire.registers[0x08] = 4096;
  alarmPoll();
  CHECK(gSolarManager.getData().batteryVoltage == 12.5f);
  CHECK_TEXT(alarmsTold(), "");
  setBattery(11.90f);
  alarmPolls(60);
  CHECK_TEXT(alarmsTold(), "battery_critical! ");
  // And one just under it does not.
  gWire.registers[0x08] = 4095;
  alarmPoll();
  CHECK_TEXT(alarmsTold(), "battery_low ");
  setBattery(11.90f);
  alarmPolls(60);
  CHECK_TEXT(alarmsTold(), "battery_critical ");

  // The high limit: above anything that the controller charges to.
  startClient();
  beginCharger();
  setBattery(15.19f);
  alarmPolls(3);
  CHECK_TEXT(alarmsTold(), "");
  setBattery(15.21f);
  alarmPolls(61);
  CHECK_TEXT(alarmsTold(), "battery_high battery_high ");

  // A client that is told not to ask for a text asks for none, and has none to its name: once it is
  // told to, the next note of a critical battery asks.
  startClient();
  gConfig.solarCharger.alertOnLowBattery = false;
  beginCharger();
  setBattery(11.75f);
  alarmPolls(61);
  CHECK_TEXT(alarmsTold(), "battery_critical battery_critical ");
  gConfig.solarCharger.alertOnLowBattery = true;
  alarmPolls(120);
  CHECK_TEXT(alarmsTold(), "battery_critical! battery_critical ");
}

// A battery that stands at a limit is under it at one poll and over it at the next. Each kind of alarm
// goes out once an hour at the most, and the text once.
static void testBatteryAtALimit() {
  // At the critical limit: to and fro between critical and low.
  startClient();
  beginCharger();
  setBattery(12.50f);
  alarmPolls(2);
  std::string told;
  for (int poll = 0; poll < 600; ++poll) {
    setBattery(poll % 2 == 0 ? 11.79f : 11.81f);
    alarmPoll();
    told += alarmsTold();
  }
  // Ten hours: ten of each, the first critical one alone with a text.
  std::string want = "battery_critical! battery_low ";
  for (int hour = 1; hour < 10; ++hour) {
    want += "battery_critical battery_low ";
  }
  CHECK_TEXT(told, want);

  // At the low limit: to and fro between low and nothing.
  startClient();
  beginCharger();
  told.clear();
  for (int poll = 0; poll < 600; ++poll) {
    setBattery(poll % 2 == 0 ? 11.99f : 12.01f);
    alarmPoll();
    told += alarmsTold();
  }
  want.clear();
  for (int hour = 0; hour < 10; ++hour) {
    want += "battery_low ";
  }
  CHECK_TEXT(told, want);

  // A battery that is critical every other poll and above the low limit in between: each time it is
  // critical is another time, and each is told by a text, but the note comes once an hour.
  startClient();
  beginCharger();
  told.clear();
  for (int poll = 0; poll < 180; ++poll) {
    setBattery(poll % 2 == 0 ? 11.79f : 12.01f);
    alarmPoll();
    told += alarmsTold();
  }
  CHECK_TEXT(told, "battery_critical! battery_critical! battery_critical! ");

  // A panel in the sun that gives nothing, and a battery at the critical limit: by day the alarm is of
  // the one or of the other. Up to v2.7.1 every change of the alarm was a note of its own.
  startClient();
  gWire.registers[0x0B] = 0;
  beginCharger();
  told.clear();
  for (int poll = 0; poll < 300; ++poll) {
    setBattery(poll % 2 == 0 ? 11.79f : 11.81f);
    alarmPoll();
    told += alarmsTold();
  }
  // (The first poll's alarm is the battery's: the panel's takes three polls.)
  CHECK_TEXT(told, "battery_critical! no_charge battery_critical no_charge battery_critical no_charge battery_critical no_charge "
                   "battery_critical no_charge ");
}

// The alarms and the power state. None goes out in CRITICAL_HIBERNATE, and none counts as sent there:
// the first poll after it tells what the battery is.
static void testBatteryAlarmsAndTheStates() {
  startClient();
  beginCharger();
  setBattery(11.75f);
  alarmPoll();
  CHECK_TEXT(alarmsTold(), "battery_critical! ");
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  alarmPolls(200);
  CHECK_TEXT(alarmsTold(), "");
  CHECK_NUM(gSolarAlarmSent, 0);
  gPowerState = POWER_STATE_LOW_POWER;
  alarmPoll();
  CHECK_TEXT(alarmsTold(), "battery_critical ");  // told by a text before, and never above the low limit since
  // A client that comes into CRITICAL_HIBERNATE with the first critical reading says nothing of it by
  // these alarms; the state's own note does (changePowerState()). (A charger whose cut-off is set to
  // 11.0 V: at the factory's 11.5 V its own warning would go out, which no state holds back.)
  startClient();
  gWire.registers[0x1C] = rawVolts(11.0f);
  beginCharger();
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  setBattery(11.40f);
  alarmPolls(90);
  CHECK_TEXT(alarmsTold(), "");
  CHECK(!gSolarCriticalTold);
  // Out of it at a battery that is still low: the alarm of that, and no text.
  setBattery(11.90f);
  gPowerState = POWER_STATE_LOW_POWER;
  alarmPoll();
  CHECK_TEXT(alarmsTold(), "battery_low ");
  // In the other states the alarms are as in NORMAL.
  for (uint8_t state : {POWER_STATE_NORMAL, POWER_STATE_ECO, POWER_STATE_LOW_POWER}) {
    startClient();
    beginCharger();
    gPowerState = (PowerState)state;
    setBattery(11.75f);
    alarmPolls(61);
    CHECK_TEXT(alarmsTold(), "battery_critical! battery_critical ");
  }
}

// A link that is lost keeps the last reading, which is no reading of now: it ends no low spell, and
// the battery's alarms rest while the link is taken for down.
static void testBatteryAlarmsWithoutTheLink() {
  startClient();
  beginCharger();
  setBattery(11.75f);
  alarmPoll();
  CHECK_TEXT(alarmsTold(), "battery_critical! ");
  // The charger falls silent with a battery above the low limit in its register: nobody reads it.
  setBattery(12.50f);
  for (uint16_t address = 0; address < 0x40; ++address) {
    gWire.silent.insert(address);
  }
  alarmPolls(90);
  CHECK(!gSolarManager.isCommunicationOk());
  CHECK(gSolarCriticalTold);
  // The link's own alarm is off by default, and the battery's last reading tells nothing by now. (Within
  // the hour of its text there was no note either way: the reading stood for four polls at the most.)
  CHECK_TEXT(alarmsTold(), "");
  // It answers again, with the battery as low as before: the alarm, and no text.
  gWire.silent.clear();
  setBattery(11.75f);
  alarmPoll();
  CHECK(gSolarManager.isCommunicationOk());
  CHECK_TEXT(alarmsTold(), "battery_critical ");
  // With the link's alarm on, the lost link is told once an hour.
  startClient();
  gConfig.solarCharger.alertOnCommFailure = true;
  beginCharger();
  for (uint16_t address = 0; address < 0x40; ++address) {
    gWire.silent.insert(address);
  }
  alarmPolls(4);
  CHECK_TEXT(alarmsTold(), "");
  alarmPolls(121);
  CHECK_TEXT(alarmsTold(), "comm_fail comm_fail comm_fail ");
}

// How often `part` is in `text`.
static size_t timesIn(const std::string &text, const std::string &part) {
  size_t times = 0;
  for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
    ++times;
  }
  return times;
}

// A note that is lost, as neither the Notecard nor the note buffer took it, has told nothing: the alarm
// goes out after the next poll, with its text. The note with the text is told once, so it asks the
// note buffer to keep it before the readings that come after it; the others do not.
static void testBatteryAlarmThatIsLost() {
  for (const float battery : {11.75f, 11.95f}) {
    const bool critical = battery < 11.8f;
    const std::string name = critical ? "battery_critical" : "battery_low";
    startClient();
    beginCharger();
    gNotecardAvailable = gBufferTakesIt = false;
    setBattery(battery);
    alarmPolls(3);
    CHECK(gNotes.empty() && notecard.tries == 0);
    CHECK(!gSolarCriticalTold);
    CHECK_NUM(gSolarAlarmSent, 0);
    CHECK_NUM(timesIn(Serial.printed, "Solar alarm lost: to be sent again after the next poll\n"), 3);
    CHECK_NUM(timesIn(Serial.printed, "Solar alarm sent to server"), 0);
    CHECK(gLog.empty());  // the log has no line for each try
    // The note buffer takes it: told, and where it has the text, kept.
    gBufferTakesIt = true;
    alarmPoll();
    CHECK(gNotes.size() == 1 && gNotes[0].buffered && gNotes[0].kept == critical);
    CHECK_NUM(gLog.size(), 1);
    CHECK_TEXT(gLog.empty() ? "" : gLog[0], critical ? "Solar: Battery voltage CRITICAL (11.75V)" : "Solar: Battery voltage low (11.95V)");
    CHECK_TEXT(alarmsTold(), name + (critical ? "! " : " "));
    CHECK(gSolarCriticalTold == critical);
    // The hour is counted from the note that was safe, and the next one has no text and is not kept.
    alarmPolls(59);
    CHECK_TEXT(alarmsTold(), "");
    alarmPoll();
    CHECK(gNotes.size() == 1 && gNotes[0].buffered && !gNotes[0].kept);
    CHECK_TEXT(alarmsTold(), name + " ");
    // Lost again an hour later, and safe with the Notecard at the poll after that.
    gBufferTakesIt = false;
    alarmPolls(60);
    CHECK(gNotes.empty());
    gNotecardAvailable = true;
    alarmPoll();
    CHECK(gNotes.size() == 1 && !gNotes[0].buffered && !gNotes[0].kept);
    CHECK_TEXT(alarmsTold(), name + " ");
    alarmPolls(59);
    CHECK_TEXT(alarmsTold(), "");
    alarmPoll();
    CHECK_TEXT(alarmsTold(), name + " ");
  }
  // A Notecard that takes the note: nothing is asked of the note buffer.
  startClient();
  beginCharger();
  gBufferTakesIt = false;
  setBattery(11.75f);
  alarmPoll();
  CHECK(gNotes.size() == 1 && !gNotes[0].buffered && !gNotes[0].kept);
  CHECK_TEXT(alarmsTold(), "battery_critical! ");
  CHECK(gSolarCriticalTold);

  // A client without its UID goes by its label, under which the server takes no note: the text is
  // not told by such a note, and is asked for with each one until the client has its UID.
  startClient();
  strcpy(gDeviceUID, "Silas tank");
  gConfig.deviceUid[0] = '\0';
  beginCharger();
  setBattery(11.75f);
  alarmPolls(61);
  CHECK(gNotes.size() == 2 && gNotes[0].json.find("{\"c\":\"Silas tank\",") == 0);
  CHECK_TEXT(alarmsTold(), "battery_critical! battery_critical! ");
  CHECK(!gSolarCriticalTold);
  strcpy(gDeviceUID, UID);
  strcpy(gConfig.deviceUid, UID);
  alarmPolls(60);
  CHECK(gNotes.size() == 1 && gNotes[0].json.find(std::string("{\"c\":\"") + UID + "\",") == 0);
  CHECK_TEXT(alarmsTold(), "battery_critical! ");
  CHECK(gSolarCriticalTold);
  alarmPolls(60);
  CHECK_TEXT(alarmsTold(), "battery_critical ");
}

// Without memory for the whole note none goes out: a note that lacks a part would say something else,
// and one that lacks its "se" would pass for the note that asked for the text. Nothing is told by it,
// and the alarm is made again after the next poll, a critical battery's with its text.
static void testBatteryAlarmWithoutMemory() {
  for (const float battery : {11.75f, 11.95f}) {
    const bool critical = battery < 11.8f;
    const std::string told = critical ? "battery_critical! " : "battery_low ";
    const std::string end = std::string(",\"alert\":\"") + (critical ? "battery_critical" : "battery_low") + "\",\"bv\":" +
                            (critical ? "11.75" : "11.95") + ",\"av\":17.44,\"ic\":2.2" + (critical ? ",\"se\":true}" : "}");
    long needed = 0;
    for (long left = 0; left < 40; ++left) {
      startClient();
      beginCharger();
      setBattery(12.50f);
      alarmPolls(3);
      setBattery(battery);
      heapLeft(left);
      alarmPoll();
      const bool failed = gAlloc.failed > 0;
      heapLeft(-1);
      if (!failed) {
        needed = left;
        CHECK_TEXT(alarmsTold(), told);
        break;
      }
      CHECK(gNotes.empty() && gLog.empty());
      CHECK(!gSolarCriticalTold);
      CHECK_NUM(gSolarAlarmSent, 0);
      CHECK_NUM(timesIn(Serial.printed, "Solar alarm lost for lack of memory: to be made again after the next poll\n"), 1);
      CHECK_NUM(timesIn(Serial.printed, "Solar alarm sent to server"), 0);
      alarmPoll();
      CHECK_NUM(gNotes.size(), 1);
      CHECK(!gNotes.empty() && gNotes[0].json.size() > end.size() &&
            gNotes[0].json.compare(gNotes[0].json.size() - end.size(), end.size(), end) == 0);
      CHECK_TEXT(alarmsTold(), told);
      CHECK(gSolarCriticalTold == critical);
      alarmPolls(60);
      CHECK_TEXT(alarmsTold(), critical ? "battery_critical " : "battery_low ");
    }
    CHECK(needed > 0);
  }
}

// The hour between two notes of a kind is counted across the wrap of millis(), and a note of long ago
// holds none back after it.
static void testBatteryAlarmsAcrossTheWrap() {
  startClient();
  beginCharger();
  hostMillis = 0xFFFFFFFFu - 25u * 60000u;  // 25 minutes before the wrap
  gStartedMs = hostMillis;
  setBattery(11.99f);
  alarmPoll();
  CHECK_TEXT(alarmsTold(), "battery_low ");
  const uint32_t firstMs = hostMillis;
  alarmPolls(58);
  CHECK_TEXT(alarmsTold(), "");
  CHECK(hostMillis < firstMs);  // past the wrap
  alarmPolls(2);
  CHECK_TEXT(alarmsTold(), "battery_low ");
  // A note, then nothing for all but half an hour of millis()'s 49.7 days: the next one is not taken
  // for one of the last hour. (The polls in between, which clear the kind's bit, are the minute's.)
  setBattery(12.50f);
  alarmPolls(70);
  CHECK_NUM(gSolarAlarmSent, 0);
  CHECK_TEXT(alarmsTold(), "");
  hostMillis += 0xFFFFFFFFu - 100u * 60000u;
  setBattery(11.99f);
  alarmPoll();
  CHECK_TEXT(alarmsTold(), "battery_low ");
}

// A battery that runs down as the one at the Silas site did in December 2026, by its charger's log:
// about 0.2 V a day at the end, to the cut-off of 11.5 V, with the client on LOAD. One text of a
// critical battery, a day and more before the charger's own warning, and the notes between. The
// client saves power on the way, and reads its tanks to the end: its lowest state begins at the
// voltage at which the charger switches it off.
static void testBatteryRunsDown() {
  startClient();
  gPowerState = POWER_STATE_NORMAL;
  gPowerStateDebounce = 0;
  gPowerStateLastRead[0] = gPowerStateLastRead[1] = 0;
  gStates.clear();
  beginCharger();
  setBattery(12.10f);
  for (int i = 0; i < 3; ++i) {
    alarmPoll();
    updatePowerState();
  }
  CHECK_TEXT(alarmsTold(), "");
  CHECK_TEXT(gStates, "");
  std::string told;
  unsigned low = 0, critical = 0, texts = 0, near = 0;
  int firstLow = -1, firstCritical = -1, firstNear = -1, poll = 0, eco = -1, lowPower = -1;
  // A count of the register (3 mV) every 20 minutes: 0.22 V a day.
  for (uint16_t raw = rawVolts(12.10f); raw > 3768; --raw) {
    gWire.registers[0x08] = raw;
    for (int i = 0; i < 20; ++i, ++poll) {
      alarmPoll();
      updatePowerState();
      eco = eco < 0 && gPowerState == POWER_STATE_ECO ? poll : eco;
      lowPower = lowPower < 0 && gPowerState == POWER_STATE_LOW_POWER ? poll : lowPower;
      for (const Note &note : gNotes) {
        const bool text = note.json.find("\"se\":true") != std::string::npos;
        if (note.json.find("\"alert\":\"battery_low\"") != std::string::npos) {
          ++low;
          firstLow = firstLow < 0 ? poll : firstLow;
          CHECK(!text);
        } else if (note.json.find("\"alert\":\"battery_critical\"") != std::string::npos) {
          ++critical;
          firstCritical = firstCritical < 0 ? poll : firstCritical;
          texts += text ? 1 : 0;
          CHECK(text == (critical == 1));
        } else {
          CHECK(note.json.find("\"alert\":\"load_cut_near\"") != std::string::npos && text);
          ++near;
          firstNear = firstNear < 0 ? poll : firstNear;
        }
      }
      gNotes.clear();
    }
  }
  CHECK_NUM(texts, 1);
  CHECK_NUM(near, 1);
  // Under 12.0 V, under 11.8 V and within 0.2 V of the cut-off, at the first poll that reads it so.
  CHECK_NUM(firstLow, 20 * (rawVolts(12.10f) - 3932));
  CHECK_NUM(firstCritical, 20 * (rawVolts(12.10f) - 3866));
  CHECK_NUM(firstNear, 20 * (rawVolts(12.10f) - 3833) + 1);  // two polls in a row
  CHECK(3932 * 100.0f / 32768.0f < 12.0f && 3933 * 100.0f / 32768.0f >= 12.0f);
  CHECK(3866 * 100.0f / 32768.0f < 11.8f && 3867 * 100.0f / 32768.0f >= 11.8f);
  CHECK((3833 - 3768) * 100.0f / 32768.0f <= 0.2f && (3834 - 3768) * 100.0f / 32768.0f > 0.2f);
  // An hourly note while it lasts: 22 hours low, 22 hours critical before the charger's warning and
  // 21 after it.
  const int polls = poll;
  CHECK_NUM(low, (firstCritical - firstLow + 59) / 60);
  CHECK_NUM(critical, (polls - firstCritical + 59) / 60);
  CHECK(firstNear - firstCritical > 10 * 60);
  CHECK(polls - firstCritical > 31 * 60);  // from the text to the cut-off: a day and seven hours
  // The power states go by the same two voltages, each at the third reading under it, and the
  // client is in LOW_POWER, in which it reads its tanks, at the last reading above the cut-off.
  CHECK_NUM(eco, firstLow + 2);
  CHECK_NUM(lowPower, firstCritical + 2);
  CHECK_TEXT(gStates, "12");
  CHECK_NUM(gPowerState, POWER_STATE_LOW_POWER);
  CHECK(gSolarManager.getData().batteryVoltage >= 11.5f && gSolarManager.getData().batteryVoltage < 11.51f);
  // At the cut-off a client on LOAD is off. One that is wired to the battery itself goes on, into
  // CRITICAL_HIBERNATE at the third reading, and its battery alarms rest from then on.
  gWire.registers[0x08] = 3768;
  for (int i = 0; i < 3; ++i) {
    CHECK_TEXT(gStates, "12");
    alarmPoll();
    updatePowerState();
  }
  CHECK_TEXT(gStates, "123");
  gNotes.clear();
  alarmPolls(120);
  CHECK(alarmsTold().find("battery_") == std::string::npos);
}

// Each of the registers asked for by function 4: "04:08 04:09" of "08 09".
static std::string byFunction4(const std::string &registers) {
  std::string text = "04:";
  for (char c : registers) {
    text += c;
    text += c == ' ' ? "04:" : "";
  }
  return text;
}

// A charger that answers function 4 alone.
static void testInputRegisters() {
  // One that refuses function 3: function 4 follows at once, as a refusal is an answer.
  startClient();
  gWire.holding = false;
  gWire.input = true;
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  CHECK(hostMillis < 5000 + 2000);
  CHECK_TEXT(asked(), "08 " + byFunction4(POLL));
  CHECK(Serial.printed.find("Startup probe OK via FC04 (input)\n") != std::string::npos);
  // Started again, for another charger, the reader begins with function 3 as at first.
  gWire.holding = true;
  gWire.input = false;
  Serial.printed.clear();
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  CHECK_TEXT(asked(), POLL);
  CHECK(Serial.printed.find("Startup probe OK via FC03 (holding)\n") != std::string::npos);
  // One that says nothing to it: the second try is by function 4.
  startClient();
  gWire.holding = false;
  gWire.input = gWire.ignores = true;
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  CHECK_TEXT(asked(), "08 " + byFunction4(POLL));
  CHECK(gSolarManager.getData().lastPollOk);
  noteChargerStartRead();
  CHECK_TEXT(asked(), byFunction4(after(0)));

  startClient();
  gWire.holding = false;
  gWire.input = true;
  beginCharger();
  nextPoll();
  CHECK_TEXT(asked(), "04:08 04:09 04:0B 04:0C 04:1A 04:1C 04:2F 04:30 04:31 04:32");
  for (int poll = 2; poll <= 11; ++poll) {
    nextPoll();
    CHECK_TEXT(asked(), byFunction4(POLL + " " + after(poll)));
  }
  CHECK_TEXT(block(), "{\"chg\":{\"ls\":1,\"lvd\":11.5,\"flt\":[0,64,192],\"ta\":[19,19],\"th\":33,\"tb\":[17,17]}}");
  CHECK_NUM(gChargerWatch.totals, 4);  // twice each
}

// What the poll has is what the charger holds.
static void checkPollIsTrue() {
  const SolarData &data = gSolarManager.getData();
  CHECK(fabsf(data.batteryVoltage - 12.50f) < 0.01f && fabsf(data.arrayVoltage - 17.44f) < 0.01f);
  CHECK(fabsf(data.chargeCurrent - 2.20f) < 0.01f && fabsf(data.loadCurrent - 0.08f) < 0.01f);
}

// The registers of a try at a poll: by function 3, or with function 4 asked first, which this charger
// refuses. It ends with the request `lost` (from 0), if that is one of them.
static std::string tryOf(int number, int lost) {
  const std::string all = number % 2 == 0 ? POLL : "04:08 " + POLL;
  return lost < 0 ? all : firstOf(all, (size_t)lost + 1);
}

// A request of the poll's own that gets no answer ends the try. The poll goes on in a later pass,
// when no reply to it can come any more, and asks by the other function first. The other registers
// follow once it has succeeded. A poll has three tries, and one where the poll before it failed.
static void testTries() {
  for (int first = 0; first < 4; ++first) {
    for (int second = -1; second < 5; ++second) {
      for (int third = -1; third < (second < 0 ? 0 : 4); ++third) {
        startClient();
        beginCharger();
        nextPolls(2);
        asked();
        gWire.registers[0x08] = rawVolts(12.9f);
        const int lost[3] = {first, second, third};
        hostMillis = (hostMillis / POLL_MS + 1) * POLL_MS;
        const uint32_t startMs = hostMillis;
        int tries = 0;
        for (bool over = false; !over; ++tries) {
          CHECK(tries < 3);
          if (lost[tries] >= 0) {
            gWire.replyMsOf[(size_t)lost[tries]] = SunSaverWire::NEVER;
          }
          const uint32_t givenUpMs = gGivenUpMs;
          while (gWire.requests.empty()) {
            over = loopPass(hostMillis);
            CHECK(over || !gSolarManager.lastPollClean());
            hostMillis += gWire.requests.empty() ? TICK_MS : 0;
          }
          if (tries > 0) {
            // As soon as it can.
            CHECK(gWire.requests[0].atMs - givenUpMs < SOLAR_LATE_REPLY_MS + TICK_MS);
          }
          CHECK(over == (lost[tries] < 0 || tries == 2));
          if (!over) {
            // Until it is over the data are the last poll's, which was a good one.
            CHECK(fabsf(gSolarManager.getData().batteryVoltage - 12.50f) < 0.01f);
            CHECK(gSolarManager.getData().lastPollOk && gSolarManager.isCommunicationOk());
          }
          CHECK_TEXT(asked(), tryOf(tries, lost[tries]) + (lost[tries] < 0 ? " " + after(3) : ""));
        }
        CHECK_NUM(tries, second < 0 ? 2 : 3);
        const bool failed = third >= 0;
        CHECK(gSolarManager.getData().lastPollOk == !failed && gSolarManager.lastPollClean() == !failed);
        CHECK(fabsf(gSolarManager.getData().batteryVoltage - (failed ? 12.50f : 12.90f)) < 0.01f);
        // The next poll comes an interval after this one began. After one that failed it has one try.
        gWire.replyMsOf[1] = SunSaverWire::NEVER;
        while (gWire.requests.empty()) {
          CHECK(loopPass(hostMillis) == (failed && !gWire.requests.empty()));
          hostMillis += TICK_MS;
        }
        CHECK(gWire.requests[0].atMs - startMs >= POLL_MS && gWire.requests[0].atMs - startMs < POLL_MS + TICK_MS);
        CHECK_TEXT(asked(), "08 09");
        CHECK(gSolarManager.getData().lastPollOk == !failed);
        nextPoll();
        CHECK(gSolarManager.lastPollClean());
      }
    }
  }

  // A charger that answers both functions goes on with the one that it answered last.
  startClient();
  gWire.input = true;
  beginCharger();
  gWire.replyMsOf[2] = SunSaverWire::NEVER;
  nextPoll();
  CHECK_TEXT(asked(), "08 09 0B " + byFunction4(POLL + " " + after(1)));
  nextPoll();
  CHECK_TEXT(asked(), byFunction4(POLL + " " + after(2)));
  gWire.replyMsOf[0] = SunSaverWire::NEVER;
  nextPoll();
  CHECK_TEXT(asked(), "04:08 " + POLL + " " + after(3));
  checkPollIsTrue();

  // The reader's start makes its tries in place, and has a reading where one of them succeeds. It has
  // three as soon as it knows a function that is answered, and two before that.
  for (int answered = 0; answered < 4; ++answered) {
    startClient();
    gWire.replyMsOf[(size_t)answered] = SunSaverWire::NEVER;
    gWire.replyMsOf[(size_t)answered + 2] = SunSaverWire::NEVER;
    CHECK(gSolarManager.begin(gConfig.solarCharger));
    CHECK(gSolarManager.getData().lastPollOk == (answered > 0));
    CHECK_TEXT(asked(), answered == 0 ? "08 04:08 08" : tryOf(0, answered) + " 04:08 08 " + POLL);
    if (answered > 0) {
      checkPollIsTrue();
    }
  }

  // A dead line: every pass of the loop is held for one time-out at the most.
  for (uint32_t timeoutMs : {500u, 1000u, 4000u}) {
    for (bool everAnswered : {true, false}) {
      startClient(timeoutMs);
      gWire.replyMs = everAnswered ? 60 : SunSaverWire::NEVER;
      CHECK(gSolarManager.begin(gConfig.solarCharger));
      noteChargerStartRead();
      CHECK_TEXT(asked(), everAnswered ? POLL + " " + after(0) : "08 04:08");
      gWire.replyMs = SunSaverWire::NEVER;
      std::string text;
      for (int polls = 0; polls < 5; hostMillis += TICK_MS) {
        const uint32_t startMs = hostMillis;
        const bool over = loopPass(hostMillis);
        CHECK(hostMillis - startMs <= timeoutMs);
        if (over) {
          text += asked() + "|";
          ++polls;
        }
      }
      CHECK_TEXT(text, everAnswered ? "08 04:08 08|08|08|08|08|" : "08 04:08|08 04:08|08 04:08|08 04:08|08 04:08|");
      CHECK(!gSolarManager.isCommunicationOk());
      gWire.replyMs = 60;
      nextPolls(7);
      CHECK(gSolarManager.isCommunicationOk() && gSolarManager.lastPollClean());
    }
  }
}

// A charger that says nothing to function 4, where the SunSaver answers it and the charger of
// testTries() refuses it. After a reply that was lost, the second try's one request, by function 4,
// gets no answer either, and the third try has the reading by function 3 again: one time-out and
// one rest later than at the other two, and with one try by function 3 less. The next poll comes an
// interval after the poll's first try all the same, and the reader stays with function 3.
static void testTriesAtAChargerSilentToFunction4() {
  for (int first = 0; first < 4; ++first) {
    for (int third = -1; third < 4; ++third) {
      startClient();
      gWire.ignores = true;
      beginCharger();
      nextPolls(2);
      asked();
      gWire.registers[0x08] = rawVolts(12.9f);
      hostMillis = (hostMillis / POLL_MS + 1) * POLL_MS;
      const uint32_t startMs = hostMillis;
      const bool failed = third >= 0;
      const std::string texts[3] = {firstOf(POLL, (size_t)first + 1), "04:08",
                                    failed ? firstOf(POLL, (size_t)third + 1) : POLL + " " + after(3)};
      uint32_t triedMs[3] = {0, 0, 0};
      for (int tries = 0; tries < 3; ++tries) {
        if (tries == 0 || (tries == 2 && failed)) {
          gWire.replyMsOf[(size_t)(tries == 0 ? first : third)] = SunSaverWire::NEVER;
        }
        const uint32_t givenUpMs = gGivenUpMs;
        bool over = false;
        while (gWire.requests.empty()) {
          over = loopPass(hostMillis);
          CHECK(over || !gSolarManager.lastPollClean());
          hostMillis += gWire.requests.empty() ? TICK_MS : 0;
        }
        triedMs[tries] = gWire.requests[0].atMs;
        // Each try after the first as soon as the line is quiet, and no sooner.
        CHECK(tries == 0 || (triedMs[tries] - givenUpMs >= SOLAR_LATE_REPLY_MS &&
                             triedMs[tries] - givenUpMs < SOLAR_LATE_REPLY_MS + TICK_MS));
        CHECK(over == (tries == 2));
        if (!over) {
          CHECK(fabsf(gSolarManager.getData().batteryVoltage - 12.50f) < 0.01f);
          CHECK(gSolarManager.getData().lastPollOk && gSolarManager.isCommunicationOk());
        }
        CHECK_TEXT(asked(), texts[tries]);
      }
      // The third try begins two time-outs and two rests after the first, and what the first try was
      // answered before its lost reply: 12 seconds and up to 0.18.
      CHECK_NUM(triedMs[0], startMs);
      CHECK(triedMs[2] - startMs >= 2 * (1000 + SOLAR_LATE_REPLY_MS) + 60u * (uint32_t)first &&
            triedMs[2] - startMs < 2 * (1000 + SOLAR_LATE_REPLY_MS) + 60u * (uint32_t)first + 2 * TICK_MS);
      CHECK(gSolarManager.getData().lastPollOk == !failed && gSolarManager.lastPollClean() == !failed);
      CHECK(fabsf(gSolarManager.getData().batteryVoltage - (failed ? 12.50f : 12.90f)) < 0.01f);
      // The next poll comes an interval after this one began, by function 3.
      while (gWire.requests.empty()) {
        CHECK(loopPass(hostMillis) == !gWire.requests.empty());
        hostMillis += TICK_MS;
      }
      CHECK(gWire.requests[0].atMs - startMs >= POLL_MS && gWire.requests[0].atMs - startMs < POLL_MS + TICK_MS);
      CHECK_TEXT(asked(), POLL + " " + after(failed ? 3 : 4));
      CHECK(gSolarManager.lastPollClean());
      CHECK(fabsf(gSolarManager.getData().batteryVoltage - 12.90f) < 0.01f);
    }
  }
}

// Nothing beside the poll's own registers after a poll that failed.
static void testOnlyAfterACleanPoll() {
  // A line that is down.
  startClient();
  beginCharger();
  nextPolls(6);
  const std::string before = block(false);
  asked();
  gWire.replyMs = SunSaverWire::NEVER;
  nextPolls(charger::FRESH_POLLS);
  CHECK(asked().find("1A") == std::string::npos);
  CHECK(!gChargerWatch.stateKnown());
  CHECK_TEXT(block(false), before);  // what the day had brought, and nothing of now
  CHECK_TEXT(before, "{\"chg\":{\"flt\":[0,64,192],\"fltp\":1,\"ta\":[19,19],\"th\":33,\"tb\":[17,17]}}");
  // From the start on, too: no function was found that the charger answers.
  startClient();
  gWire.slave = 7;
  beginCharger();
  nextPolls(20);
  CHECK(asked().find("1A") == std::string::npos);
  CHECK_TEXT(block(), "{\"chg\":{}}");
  uint16_t word = 0;
  CHECK_NUM(gSolarManager.readExtra(0x1A, &word), SolarManager::EXTRA_READ_NOT_ASKED);
  CHECK_TEXT(asked(), "");

  // A battery voltage that cannot be one: the poll failed, though all of it was answered. The line is
  // quiet, and the reader itself asks for nothing beside such a poll, whoever calls it.
  startClient();
  beginCharger();
  gWire.registers[0x08] = 100;
  for (int poll = 0; poll < 3; ++poll) {
    nextPoll();
    CHECK(!gSolarManager.lastPollClean());
    CHECK_TEXT(asked(), POLL);
    word = 7;
    CHECK_NUM(gSolarManager.readExtra(0x1A, &word), SolarManager::EXTRA_READ_NOT_ASKED);
    CHECK_NUM(word, 7);
    CHECK_TEXT(asked(), "");
  }
  // The next one that succeeds goes on with the group whose turn it was.
  gWire.registers[0x08] = 4096;
  nextPoll();
  CHECK_TEXT(asked(), POLL + " " + after(1));

  // A poll that is under way. Its first try ended with a refusal, after which the line is quiet at
  // once, and until the poll is over the data are those of the poll before it, a good one: nothing
  // is asked for beside it either, at once or later.
  for (uint32_t laterMs : {0u, 100u, (uint32_t)SOLAR_LATE_REPLY_MS, 30000u}) {
    startClient();
    beginCharger();
    nextPolls(2);
    asked();
    gWire.registers.erase(0x0B);
    hostMillis = (hostMillis / POLL_MS + 1) * POLL_MS;
    CHECK(!loopPass(hostMillis));
    CHECK_TEXT(asked(), "08 09 0B 04:0B");
    hostMillis += laterMs;
    CHECK(gSolarManager.pollUnderWay() && gSolarManager.getData().lastPollOk);
    CHECK(!gSolarManager.lastPollClean());
    word = 7;
    CHECK_NUM(gSolarManager.readExtra(0x1A, &word), SolarManager::EXTRA_READ_NOT_ASKED);
    CHECK_NUM(word, 7);
    CHECK_TEXT(asked(), "");
    // The poll goes on in the next pass, and the others follow once it has succeeded.
    gWire.registers[0x0B] = 911;
    hostMillis += TICK_MS;
    CHECK(loopPass(hostMillis));
    CHECK_TEXT(asked(), "04:08 " + POLL + " " + after(3));
    CHECK(gSolarManager.lastPollClean());
    checkPollIsTrue();
  }
}

// The first of the other registers that gets no answer is the last one of its poll. The poll itself
// succeeded, and the reader's counts of errors are the polls' alone.
static void testStopsAtAMiss() {
  for (int round = 1; round <= charger::Rounds::GROUPS; ++round) {
    const std::string all = POLL + " " + after(round);
    const size_t firstExtra = 4, count = (all.size() + 1) / 3;
    for (size_t lost = firstExtra; lost < count; ++lost) {
      startClient();
      beginCharger();
      nextPolls(round - 1);
      asked();
      const uint32_t errors = gSolarManager.getModbusErrorCount(), timeouts = gSolarManager.getModbusErrTimeout();
      gWire.replyMsOf[lost] = SunSaverWire::NEVER;
      nextPoll();
      CHECK_TEXT(asked(), all.substr(0, POLL.size() + (lost - firstExtra + 1) * 3));
      CHECK(gSolarManager.getData().lastPollOk && gSolarManager.isCommunicationOk() && !gSolarManager.lastPollClean());
      CHECK_NUM(gSolarManager.getModbusErrorCount(), errors);
      CHECK_NUM(gSolarManager.getModbusErrTimeout(), timeouts);
      CHECK_TEXT(gSolarManager.getLastModbusError(), "");  // no poll had one
      CHECK_NUM(gSolarManager.getLastModbusFailAddress(), 0);
      CHECK(gSolarManager.getLastModbusResponseMs() < 100);
      nextPoll();
      CHECK_TEXT(asked(), POLL + " " + after(round + (lost < firstExtra + 2 ? 0 : 1)));
    }
  }
}

// A register that this controller does not have costs its own figure, and no more.
static void testRefusals() {
  startClient();
  gWire.registers.erase(0x1B);
  gWire.registers.erase(0x1C);
  gWire.registers.erase(0x2A);
  gWire.registers.erase(0x0F);
  beginCharger();
  nextPolls(6);
  CHECK_TEXT(asked(), POLL + " 1A 1C 2F 30 31 32 " + POLL + " 1A 1C 28 29 2A " + POLL + " 1A 1C 0D 0F 10 " + POLL + " 1A 1C 17 18 17 " +
                          POLL + " 1A 1C 1F 20 1F " + POLL + " 1A 1C 1B 23 24 12");
  CHECK_TEXT(block(), "{\"chg\":{\"ls\":1,\"flt\":[0,64,192],\"fltp\":1,\"th\":33,\"tb\":[17,17]}}");
  CHECK_NUM(gChargerWatch.totals, 2);
  // A fault is seen beside one: here an overload, of the controller's day alone.
  gWire.registers.erase(0x31);
  gWire.registers[0x30] = SS_LOAD_FAULT_OVERCURRENT;
  nextPolls(6);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gNotes[0].json.find("\"alert\":\"charger_fault\",\"flt\":[0,2,") != std::string::npos);
}

// The four texts of the library's that say that the controller refused; every other error is a
// request that went without an answer.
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
    // After a refusal the next register can be asked for, and after no answer none is: the reader
    // says that it made no request, which is another thing than a request without an answer.
    uint16_t word = 0;
    CHECK_NUM(gSolarManager.readExtra(0x1D, &word), c.refusal ? SolarManager::EXTRA_READ_REFUSED : SolarManager::EXTRA_READ_MISSED);
    CHECK_NUM(gSolarManager.readExtra(0x1C, &word), c.refusal ? SolarManager::EXTRA_READ_OK : SolarManager::EXTRA_READ_NOT_ASKED);
    CHECK_TEXT(asked(), c.refusal ? "1D 1C" : "1D");
    // One of the poll's own: the other function follows at once after a refusal, or with the next try.
    gWire.registers.erase(0x09);
    nextPoll();
    CHECK_TEXT(firstOf(asked(), 3), c.refusal ? "08 09 04:09" : "08 09 04:08");
  }
}

// ---------------------------------------------------------------------------------------------
// Late replies
// ---------------------------------------------------------------------------------------------

// The hazard itself, without the reader: a reply that comes after its request was given up answers the
// next one, and is taken for the other register's. The reader does not ask for the next one.
static void testWhatALateReplyDoes() {
  startClient();
  beginCharger();
  nextPolls(2);
  asked();
  gWire.replyMsOf[0] = 1500;
  gWire.replyMsOf[1] = 1500;
  CHECK_NUM(ModbusRTUClient.requestFrom(1, HOLDING_REGISTERS, 0x1C, 1), 0);
  CHECK_NUM(ModbusRTUClient.requestFrom(1, HOLDING_REGISTERS, 0x1A, 1), 1);
  CHECK_NUM(ModbusRTUClient.read(), 3768);  // the cut-off, for LOAD's state
  gWire.requests.clear();
  gWire.replyMsOf.clear();
  // What lies on the line, LOAD's state, is cleared away before a request of the reader's.
  hostMillis += 1000;
  uint16_t word = 0;
  CHECK_NUM(gSolarManager.readExtra(0x1C, &word), SolarManager::EXTRA_READ_OK);
  CHECK_NUM(word, 3768);
  asked();
  gWire.replyMsOf[0] = 1500;
  word = 7;
  CHECK_NUM(gSolarManager.readExtra(0x1C, &word), SolarManager::EXTRA_READ_MISSED);
  CHECK_NUM(gSolarManager.readExtra(0x1A, &word), SolarManager::EXTRA_READ_NOT_ASKED);
  hostMillis += 60000;
  CHECK_NUM(gSolarManager.readExtra(0x1A, &word), SolarManager::EXTRA_READ_NOT_ASKED);  // not before the next poll
  CHECK_NUM(word, 7);
  CHECK_TEXT(asked(), "1C");
  nextPoll();
  CHECK_TEXT(asked(), POLL + " 1A 1C " + ofRound(3));
}

// The simulated line itself where millis() starts over, which it does every 49.7 days: it keeps its
// times across that point as the reader counts its waits, by the time since a request. A request whose
// time-out ends after that point, with its reply before the point, after it, in the time-out's last
// millisecond and after that; a late reply and the request after it on both sides; and what lay on
// the line from before.
static void testTheWireAcrossTheWrap() {
  const auto before = [](uint32_t ms) { return (uint32_t)(0u - ms); };  // so long before millis() starts over
  startClient();
  ModbusRTUClient.setTimeout(1000);

  // The reply comes before that point, and the time-out would end after it: taken, when it comes.
  hostMillis = before(300);
  CHECK_NUM(ModbusRTUClient.requestFrom(1, HOLDING_REGISTERS, 0x1C, 1), 1);
  CHECK_NUM(ModbusRTUClient.read(), 3768);
  CHECK_NUM(hostMillis, before(240));
  CHECK(!gWire.requests.back().givenUp);
  // After it, in time: taken, and the time has gone on to it. Also in the first millisecond of all.
  for (uint32_t ahead : {30u, 60u}) {
    hostMillis = before(ahead);
    CHECK_NUM(ModbusRTUClient.requestFrom(1, HOLDING_REGISTERS, 0x1A, 1), 1);
    CHECK_NUM(ModbusRTUClient.read(), 1);
    CHECK_NUM(hostMillis, 60 - ahead);
    CHECK(!gWire.requests.back().givenUp);
  }
  // In the time-out's last millisecond, and in the one after that: that request is given up when the
  // time-out ends, and its reply lies on the line from its own millisecond on, not before.
  for (uint32_t takes : {1000u, 1001u}) {
    hostMillis = before(400);
    gWire.replyMsOf[gWire.requests.size()] = takes;
    CHECK_NUM(ModbusRTUClient.requestFrom(1, HOLDING_REGISTERS, 0x1C, 1), takes == 1000 ? 1 : 0);
    CHECK_NUM(hostMillis, 600);
    CHECK(gWire.requests.back().givenUp == (takes != 1000));
    if (takes != 1000) {
      CHECK_NUM(gWire.requests.back().givenUpMs, 600);
      CHECK_TEXT(ModbusRTUClient.lastError(), "Connection timed out");
      CHECK_NUM(sSolarRS485.available(), 0);
      CHECK_NUM(sSolarRS485.read(), -1);
      hostMillis = 601;
      CHECK_NUM(sSolarRS485.available(), 1);
      CHECK_NUM(sSolarRS485.read(), 3768 & 0xFF);
      CHECK_NUM(sSolarRS485.available(), 0);
    }
  }
  CHECK(gWire.underWay.empty());

  // A reply that was given up before that point and comes after it is not on the line until it
  // comes, and a request in between has its own reply, which comes first.
  hostMillis = before(1300);
  gWire.replyMsOf[gWire.requests.size()] = 1500;
  CHECK_NUM(ModbusRTUClient.requestFrom(1, HOLDING_REGISTERS, 0x1C, 1), 0);
  CHECK_NUM(hostMillis, before(300));
  CHECK_NUM(sSolarRS485.available(), 0);
  CHECK_NUM(ModbusRTUClient.requestFrom(1, HOLDING_REGISTERS, 0x1A, 1), 1);
  CHECK_NUM(ModbusRTUClient.read(), 1);
  CHECK_NUM(hostMillis, before(240));
  hostMillis = 199;
  CHECK_NUM(sSolarRS485.available(), 0);
  hostMillis = 200;
  CHECK_NUM(sSolarRS485.available(), 1);
  drainRS485Rx();
  CHECK(gWire.underWay.empty());

  // The hazard itself across that point (testWhatALateReplyDoes() has it away from it): the late
  // reply is the answer to the next request of its function, whose own reply is still to come.
  hostMillis = before(1300);
  gWire.replyMsOf[gWire.requests.size()] = 1500;
  gWire.replyMsOf[gWire.requests.size() + 1] = 1500;
  CHECK_NUM(ModbusRTUClient.requestFrom(1, HOLDING_REGISTERS, 0x1C, 1), 0);
  hostMillis = before(100);
  CHECK_NUM(ModbusRTUClient.requestFrom(1, HOLDING_REGISTERS, 0x1A, 1), 1);
  CHECK_NUM(ModbusRTUClient.read(), 3768);  // the cut-off, for LOAD's state
  CHECK_NUM(hostMillis, 200);
  hostMillis = 1399;
  CHECK_NUM(sSolarRS485.available(), 0);
  hostMillis = 1400;
  CHECK_NUM(sSolarRS485.available(), 1);
  CHECK_NUM(sSolarRS485.read(), 1);  // LOAD's state, which nobody asks for any more
  CHECK(gWire.underWay.empty());

  // What came before that point and was not taken lies on the line after it, and the reader clears it
  // away before its next request. Of two that lie there, the one that came first is read first.
  hostMillis = before(5000);
  gWire.replyMsOf[gWire.requests.size()] = 2500;
  gWire.replyMsOf[gWire.requests.size() + 1] = 6500;
  CHECK_NUM(ModbusRTUClient.requestFrom(1, HOLDING_REGISTERS, 0x1C, 1), 0);  // its reply comes 2.5 s before that point
  CHECK_NUM(ModbusRTUClient.requestFrom(1, HOLDING_REGISTERS, 0x1A, 1), 0);  // and this one's 2.5 s after it
  CHECK_NUM(hostMillis, before(3000));
  CHECK_NUM(sSolarRS485.available(), 0);
  hostMillis = before(2500);
  CHECK_NUM(sSolarRS485.available(), 1);
  for (uint32_t after : {0u, 2000u, 2499u}) {
    hostMillis = after;
    CHECK_NUM(sSolarRS485.available(), 1);
    CHECK_NUM(gWire.underWay.size(), 2);
  }
  hostMillis = 3000;
  CHECK_NUM(sSolarRS485.read(), 3768 & 0xFF);
  CHECK_NUM(sSolarRS485.read(), 1);
  CHECK_NUM(sSolarRS485.available(), 0);
  // One that lies there from before that point is the answer to a request after it at once: the time
  // stays, and does not go back to when the reply came. The request's own reply is under way then.
  hostMillis = before(5000);
  gWire.replyMsOf[gWire.requests.size()] = 2500;
  CHECK_NUM(ModbusRTUClient.requestFrom(1, HOLDING_REGISTERS, 0x1C, 1), 0);
  hostMillis = 2000;
  CHECK_NUM(ModbusRTUClient.requestFrom(1, HOLDING_REGISTERS, 0x1A, 1), 1);
  CHECK_NUM(ModbusRTUClient.read(), 3768);
  CHECK_NUM(hostMillis, 2000);
  CHECK(!gWire.requests.back().givenUp);
  CHECK_NUM(sSolarRS485.available(), 0);
  hostMillis = 2060;
  CHECK_NUM(sSolarRS485.read(), 1);
  // The reader's own clearing, of one from before that point.
  hostMillis = before(5000);
  gWire.replyMsOf[gWire.requests.size()] = 2500;
  CHECK_NUM(ModbusRTUClient.requestFrom(1, HOLDING_REGISTERS, 0x1C, 1), 0);
  hostMillis = 2000;
  CHECK_NUM(gWire.underWay.size(), 1);
  drainRS485Rx();
  CHECK(gWire.underWay.empty());

  // A reply says which function it answers, and no more: one of function 3 that comes late is no
  // answer to a request by function 4, which is given up when it comes, across that point too.
  gWire.input = true;
  hostMillis = before(1300);
  gWire.replyMsOf[gWire.requests.size()] = 1500;
  gWire.replyMsOf[gWire.requests.size() + 1] = 1500;
  CHECK_NUM(ModbusRTUClient.requestFrom(1, HOLDING_REGISTERS, 0x1C, 1), 0);
  hostMillis = before(100);
  CHECK_NUM(ModbusRTUClient.requestFrom(1, INPUT_REGISTERS, 0x1A, 1), 0);
  CHECK_TEXT(ModbusRTUClient.lastError(), "Invalid data");
  CHECK_NUM(hostMillis, 200);
  CHECK(gWire.requests.back().givenUp);
  CHECK_NUM(gWire.requests.back().givenUpMs, 200);
  CHECK_NUM(gWire.underWay.size(), 1);  // its own reply, which nobody asks for any more
  hostMillis = 1400;
  drainRS485Rx();
  CHECK(gWire.underWay.empty());
  gWire.requests.clear();
  gWire.replyMsOf.clear();
}

// What the block says is what the charger holds, whatever parts of it there are. Its totals stand still.
// It names LOAD's cut-off only after a poll that succeeded: one that failed has no current of LOAD's
// by which the cut-off would stand. Returns whether it names one.
static bool checkBlockIsTrue() {
  JsonDocument truth, doc;
  deserializeJson(truth, "{\"ls\":1,\"lvd\":11.5,\"ai\":0,\"ao\":0,\"ta\":[19,19],\"th\":33,\"tb\":[17,17]}");
  gChargerWatch.writeDay(doc.to<JsonObject>(), true);
  const bool cutoffNamed = !doc["chg"]["lvd"].isNull();
  CHECK(!cutoffNamed || gSolarManager.getData().lastPollOk);
  for (JsonPairConst part : doc["chg"].as<JsonObjectConst>()) {
    if (strcmp(part.key().c_str(), "fltp") == 0) {
      CHECK_NUM(part.value().as<uint32_t>(), 1);
    } else if (strcmp(part.key().c_str(), "aih") == 0 || strcmp(part.key().c_str(), "aoh") == 0) {
      const uint32_t hours = part.value().as<uint32_t>();
      CHECK(hours >= 1 && hours * 3600000ull <= (uint32_t)(hostMillis - gStartedMs) + 1800000ull);
    } else if (strcmp(part.key().c_str(), "flt") == 0) {
      // Seen so far: of the two words that hold something, none, one or both.
      CHECK_NUM(part.value()[0].as<uint32_t>(), 0);
      CHECK_NUM(part.value()[1].as<uint32_t>() & ~0x0040ul, 0);
      CHECK_NUM(part.value()[2].as<uint32_t>() & ~0x00C0ul, 0);
    } else {
      CHECK_TEXT(jsonOf(part.value()), jsonOf(truth[part.key()]));
    }
  }
  return cutoffNamed;
}

static void testLateReplies() {
  // Each request of the reader's start and of eleven polls in turn, those of the poll's own among
  // them: late by a little, by most of a time-out, and up to the last moment that is waited for.
  for (uint32_t takes : {1001u, 1090u, 1500u, 1999u, 2600u, 5990u}) {
    for (size_t late = 0; late < 11 * 11; ++late) {
      startClient();
      gWire.replyMsOf[late] = takes;
      CHECK(gSolarManager.begin(gConfig.solarCharger));
      checkPollIsTrue();
      for (int poll = 0; poll < 16; ++poll) {
        nextPoll();
        CHECK(gSolarManager.getData().lastPollOk);
        checkPollIsTrue();
        checkBlockIsTrue();
      }
      CHECK(gWire.requests.size() > late && gWire.requests[late].givenUp);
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
  unsigned long clean = 0, polls = 0, failed = 0, totals = 0, unnamed = 0;
  unsigned long overTheWrap = 0;
  for (int run = 0; run < 1500; ++run) {
    startClient();
    // Every fifth of them starts one to thirty-nine minutes before millis() starts over, each at a
    // place of its own: its forty polls go across that point. (Not in the last minute before it: the
    // reader's first poll after its start comes once millis() is a minute, which is at once but for a
    // start that no client has, with millis() right before that point.)
    const bool nearTheWrap = run % 5 == 4;
    if (nearTheWrap) {
      hostMillis = gStartedMs = 0u - (POLL_MS + 1u + ((uint32_t)run * 7919u) % (38u * POLL_MS));
    }
    beginCharger();
    gWire.input = run % 2 != 0;  // every second charger answers both functions
    for (size_t i = 0; i < 1000; ++i) {
      const uint32_t what = below(40);
      if (what < 4) {
        gWire.replyMsOf[i] = what == 0 ? SunSaverWire::NEVER : what == 1 ? 990 : 1000 + below(4000);
      }
    }
    bool cutoffKnown = false;
    for (int poll = 0; poll < 40; ++poll) {
      nextPoll();
      checkPollIsTrue();
      // The cut-off that was read once is in the block after every poll that succeeded, as LOAD's
      // current is the same throughout, and after none that failed.
      const bool ok = gSolarManager.getData().lastPollOk;
      const bool named = checkBlockIsTrue();
      CHECK(named || !ok || !cutoffKnown);
      unnamed += cutoffKnown && !named ? 1 : 0;
      cutoffKnown = cutoffKnown || named;
      ++polls;
      clean += gSolarManager.lastPollClean() ? 1 : 0;
      failed += ok ? 0 : 1;
    }
    CHECK(gNotes.empty());
    totals += gChargerWatch.totals;
    asked();
    overTheWrap += nearTheWrap && hostMillis < 0x80000000ul ? 1 : 0;
  }
  CHECK_NUM(overTheWrap, 300);
  CHECK(clean * 4 > polls && clean * 10 < polls * 9);  // the line was neither good nor dead
  CHECK(failed * 1000 > polls && totals > 10000 && unnamed * 2 > failed);
  if (clean * 4 <= polls || clean * 10 >= polls * 9 || failed * 1000 <= polls || totals <= 10000 || unnamed * 2 <= failed) {
    printf("poor line: %lu polls, %lu clean, %lu failed, %lu totals, %lu without the cut-off\n", polls, clean, failed, totals, unnamed);
  }
}

// The reader's polls where millis() starts over: a poll's requests on both sides of that point, with
// each of its ten in turn the one whose reply crosses it, or only its time-out, or the wait after it.
// Once with every reply in time, and with each request in turn slow, late by a little, late until the
// last moment that is waited for, or lost. Each poll has what the charger holds, nothing is asked
// while a late reply can still come (asked()), and what came late is cleared off the line. With every
// reply in time no request is given up and a poll asks what a poll asks, once; with one late or lost,
// that one is given up and no other.
static void testPollsAcrossTheWrap() {
  const auto before = [](uint32_t ms) { return (uint32_t)(0u - ms); };  // so long before millis() starts over
  unsigned long cases = 0, straddled = 0;
  for (uint32_t ahead : {1u, 30u, 60u, 90u, 150u, 210u, 270u, 330u, 390u, 450u, 510u, 570u, 640u, 1000u, 1700u, 4100u, 5900u}) {
    for (uint32_t takes : {60u, 990u, 1001u, 1500u, 5990u, SunSaverWire::NEVER}) {
      for (size_t late = 0; late < (takes == 60 ? 1 : 10); ++late) {
        startClient();
        // The client starts more than a poll's interval before that point, and its first poll begins
        // `ahead` before it.
        hostMillis = before(ahead + POLL_MS + 5000);
        gStartedMs = hostMillis;
        beginCharger();
        hostMillis = before(ahead);
        gWire.replyMsOf[late] = takes;
        size_t givenUp = 0;
        for (int poll = 1; poll <= 3; ++poll) {
          int passes = 0;
          for (; !loopPass(hostMillis) && passes < 1500; ++passes) {
            hostMillis += TICK_MS;
          }
          CHECK(passes < 1500);
          CHECK(gSolarManager.getData().lastPollOk);
          checkPollIsTrue();
          checkBlockIsTrue();
          if (poll == 1 && !gWire.requests.empty() && gWire.requests.front().atMs > 0x80000000ul && hostMillis < 0x80000000ul) {
            ++straddled;
          }
          for (const SunSaverWire::Request &r : gWire.requests) {
            givenUp += r.givenUp ? 1 : 0;
          }
          const std::string registers = asked();
          if (takes <= 1000) {
            CHECK_TEXT(registers, POLL + " " + after(poll));
          }
          hostMillis += TICK_MS;
        }
        CHECK_NUM(givenUp, takes <= 1000 ? 0 : 1);
        CHECK(gWire.underWay.empty());
        CHECK(gNotes.empty());
        ++cases;
      }
    }
  }
  // The first poll's own requests were on both sides of that point in most of the cases; in the others
  // it was the wait after a slow or late reply.
  CHECK(cases > 800 && straddled * 5 > cases * 4);
  if (cases <= 800 || straddled * 5 <= cases * 4) {
    printf("polls where millis() starts over: %lu cases, the first poll on both sides of that point in %lu\n", cases, straddled);
  }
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
      nextPolls(3);
      asked();
      gWire.replyMsOf[4] = 1000 + late;
      nextPoll();
      const uint32_t missedMs = hostMillis;
      hostMillis += after;
      asked();
      Watchdog::get_instance().kick();
      Watchdog::get_instance().longestMs = 0;
      gSolarManager.end();
      CHECK(gSolarManager.begin(gConfig.solarCharger));
      CHECK_NUM(gWire.requests[0].atMs - missedMs, std::max((uint32_t)SOLAR_LATE_REPLY_MS, after));
      CHECK(Watchdog::get_instance().longestMs <= 1000);
      CHECK_TEXT(asked(), POLL);
      checkPollIsTrue();
      CHECK(gSolarManager.isCommunicationOk());
    }
  }

  // And one in the middle of a poll, between two of its tries: that poll is given up, and the next
  // one comes when it would have.
  startClient();
  beginCharger();
  nextPolls(3);
  asked();
  gWire.replyMsOf[1] = 1500;
  hostMillis += POLL_MS;
  const uint32_t startMs = hostMillis;
  CHECK(!loopPass(hostMillis));
  hostMillis += 1000;
  gSolarManager.end();
  CHECK(!gSolarManager.poll(hostMillis));
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  CHECK_TEXT(asked(), "08 09 " + POLL);
  checkPollIsTrue();
  CHECK(!loopPass(hostMillis));
  CHECK_TEXT(asked(), after(4));  // for the start's reading, in place of that poll's
  gWire.replyMsOf[0] = SunSaverWire::NEVER;
  while (gWire.requests.empty()) {
    CHECK(!loopPass(hostMillis));  // its first try
    hostMillis += TICK_MS;
  }
  CHECK(gWire.requests[0].atMs - startMs >= POLL_MS && gWire.requests[0].atMs - startMs < POLL_MS + TICK_MS);
}

// A charger whose answers are slow holds the loop for each of them. The poll's four are asked for all
// the same, as they always were. The other registers are asked for until they have taken two seconds
// together since the poll (SOLAR_EXTRA_BUDGET_MS), LOAD's state first, so they hold the pass for those
// two seconds and one request more at the most. What was not asked for has its turn at a later poll,
// or goes without: the faults' and the temperatures' groups begin with another register each time, and
// the sweep and the totals count only whole. A SunSaver answers within some tens of milliseconds, and
// all of them are read.
static void testSlowAnswers() {
  struct Case {
    uint32_t timeoutMs, replyMs;
    size_t most;        // of the other registers, in one pass
    const char *block;  // what the daily report has after twelve times round the groups
  };
  static const char *const HEAD = "{\"chg\":{\"ls\":1,\"lvd\":11.5,\"flt\":[0,64,192]";
  static const char *const TOTALS = ",\"ai\":6,\"aih\":1,\"ao\":2,\"aoh\":1";
  static const char *const SWEEP = ",\"pm\":48.3,\"vmp\":16.8,\"voc\":21.2";
  static const char *const TEMPS = ",\"ta\":[19,19],\"th\":33,\"tb\":[17,17]}}";
  const std::string all = std::string(HEAD) + TOTALS + SWEEP + TEMPS, noSweep = std::string(HEAD) + TOTALS + TEMPS;
  const std::string noTotals = std::string(HEAD) + TEMPS;
  // The alarms' two halves count only together, and one register in a round never reads both.
  const std::string oneInARound = std::string("{\"chg\":{\"ls\":1,\"lvd\":11.5,\"flt\":[0,64,0],\"fltp\":1") + TEMPS;
  for (const Case &c : {Case{1000, 60, 8, all.c_str()}, Case{1000, 250, 8, all.c_str()}, Case{1000, 285, 8, all.c_str()},
                        Case{1000, 286, 7, noSweep.c_str()}, Case{1000, 400, 5, noSweep.c_str()},
                        Case{1000, 500, 4, noTotals.c_str()}, Case{1000, 990, 3, oneInARound.c_str()},
                        Case{4000, 1000, 2, "{\"chg\":{\"ls\":1,\"lvd\":11.5}}"},
                        Case{4000, 1999, 2, "{\"chg\":{\"ls\":1,\"lvd\":11.5}}"}, Case{4000, 2000, 1, "{\"chg\":{\"ls\":1}}"},
                        Case{4000, 3900, 1, "{\"chg\":{\"ls\":1}}"}}) {
    startClient(c.timeoutMs);
    gWire.replyMs = c.replyMs;
    beginCharger();
    for (int poll = 1; poll <= 12 * charger::Rounds::GROUPS; ++poll) {
      hostMillis = (hostMillis / POLL_MS + 1) * POLL_MS;
      const uint32_t startMs = hostMillis;
      CHECK(loopPass(hostMillis));
      const std::string others = firstOf(after(poll), c.most);
      const uint32_t requests = 4 + (uint32_t)(others.size() + 1) / 3;
      // Each but the first waits for the line's rest before it, which is none of the two seconds.
      CHECK_NUM(hostMillis - startMs, requests * c.replyMs + (requests - 1) * SOLAR_REQUEST_GAP_MS);
      CHECK(hostMillis - startMs - (requests - 1) * SOLAR_REQUEST_GAP_MS < 4 * c.replyMs + SOLAR_EXTRA_BUDGET_MS + c.replyMs);
      CHECK_TEXT(asked(), POLL + " " + others);
      CHECK(gSolarManager.lastPollClean());
      gWire.registers[0x18] = (uint16_t)(0x1234 + poll / 10);
      gWire.registers[0x20] = (uint16_t)(0x4321 + poll / 30);
      gWire.registers[0x29] = (uint16_t)(poll < 36 ? 2980 : 3200);
    }
    CHECK(gNotes.empty());
    CHECK_TEXT(block(), c.block);
  }

  // A refusal takes its time as an answer does, and counts with them: of a charger that does not give
  // LOAD's cut-off, two seconds are over with the first register of the group.
  startClient();
  gWire.registers.erase(0x1C);
  gWire.replyMs = 990;
  beginCharger();
  for (int poll = 1; poll <= 2 * charger::Rounds::GROUPS; ++poll) {
    nextPoll();
    CHECK_TEXT(asked(), POLL + " " + firstOf(after(poll), 3));
  }
  // One register of a group in a round: after two times round, the second fault word of the day's and
  // two of the temperatures.
  CHECK_TEXT(block(), "{\"chg\":{\"ls\":1,\"flt\":[0,64,0],\"fltp\":1,\"ta\":[19,19],\"th\":33}}");

  // Answers that take long for a while, and then come at once again. In those polls the time was over
  // after LOAD's state, or after its cut-off: what follows was not asked for, which says nothing of
  // those registers. So the first poll after them asks for all of them, the cut-off too (three rounds
  // in which it gave no answer would leave it out of the next five), and for the group whose turn it
  // was when the answers began to take long.
  for (uint32_t replyMs : {1000u, 2000u, 3900u}) {
    for (int slow : {1, 2, 3, 4, 10}) {
      startClient(4000);
      beginCharger();
      nextPolls(2);
      asked();
      gWire.replyMs = replyMs;
      for (int poll = 0; poll < slow; ++poll) {
        nextPoll();
        CHECK_TEXT(asked(), POLL + (replyMs == 1000 ? " 1A 1C" : " 1A"));
        CHECK(gSolarManager.lastPollClean());
        CHECK(gChargerWatch.stateKnown());
      }
      gWire.replyMs = 60;
      for (int poll = 3; poll <= 3 + charger::Rounds::GROUPS; ++poll) {
        nextPoll();
        CHECK_TEXT(asked(), POLL + " " + after(poll));
        checkPollIsTrue();
      }
      CHECK(gNotes.empty());
    }
  }
}

// The longest that the reader leaves the watchdog are two requests, for a register that is asked for by
// both functions.
static void testWatchdogIsKicked() {
  startClient(4000);
  beginCharger();
  Watchdog::get_instance().longestMs = 0;
  uint32_t longestPassMs = 0;
  for (int polls = 0; polls < 60; hostMillis += TICK_MS) {
    for (size_t i = 0; i < 20; ++i) {
      gWire.replyMsOf[i] = (i + (size_t)polls) % 4 == 0 && polls % 3 == 0 ? SunSaverWire::NEVER : 3900;
    }
    const uint32_t startMs = hostMillis;
    polls += loopPass(hostMillis) ? 1 : 0;
    Watchdog::get_instance().kick();
    longestPassMs = std::max(longestPassMs, hostMillis - startMs);
    asked();
  }
  // ... and the line's rest before each of the two, which on this line has come to its longest.
  CHECK_NUM(gSolarManager.getRequestGapMs(), SOLAR_REQUEST_GAP_MAX_MS);
  CHECK(Watchdog::get_instance().longestMs > 4000 &&
        Watchdog::get_instance().longestMs <= 2 * (4000 + SOLAR_REQUEST_GAP_MAX_MS));
  // A pass is held for the poll's four, and beside them for what begins within the two seconds
  // (testSlowAnswers()), with the line's rest before each: less than the watchdog waits, though it
  // is not for that.
  CHECK(longestPassMs > 4 * 3900 &&
        longestPassMs <= 4 * (4000 + SOLAR_REQUEST_GAP_MAX_MS) + SOLAR_EXTRA_BUDGET_MS + 4000 + SOLAR_REQUEST_GAP_MAX_MS);
}

// ---------------------------------------------------------------------------------------------
// The alarm notes
// ---------------------------------------------------------------------------------------------

static void testAlarmNotes() {
  startClient();
  gWire.registers[0x1C] = rawVolts(11.5f);
  beginCharger();
  nextPolls(3);
  CHECK(gNotes.empty());
  Serial.printed.clear();
  gWire.registers[0x08] = rawVolts(11.68f);
  nextPoll();
  CHECK(gNotes.empty());
  nextPoll();
  CHECK_NUM(gNotes.size(), 1);
  CHECK_TEXT(gNotes[0].file, "alarm.qo");
  CHECK(gNotes[0].sync);
  CHECK_TEXT(lessRun(gNotes[0].json), "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1798000342,\"alert\":\"load_cut_near\","
                                      "\"lvd\":11.5,\"bv\":11.68,\"se\":true}");
  // With how long the client had run at the poll that showed it, and the mark of this run: of the
  // microseconds that it had run when it made this note, the first alarm of its run, of its clock's
  // second then, which is the poll's, and of the run's number (charger::runMark()).
  CHECK(gRunCount != 0 && gChargerRunNumber == gRunCount);
  const std::string run = "\"run\":" + std::to_string(charger::runMark((uint32_t)(gNotes[0].atMs * 1000UL), 1798000342UL, gRunCount)) +
                          ",\"rn\":" + std::to_string(gRunCount) + ",";
  CHECK(gNotes[0].json.find(",\"t\":1798000342,\"up\":300," + run + "\"alert\":") != std::string::npos);
  CHECK(gNotes[0].atMs >= 300000UL && gNotes[0].atMs < 301000UL);
  CHECK(!gKickOwed);
  const std::string text = "Silas: battery 11.7V; at 11.5V the solar charger switches its LOAD output off, and this TankAlarm with it if LOAD feeds it.";
  CHECK_NUM(gLog.size(), 1);
  CHECK_TEXT(gLog[0], text);
  CHECK(Serial.printed.find(text + "\n") != std::string::npos);
  nextPolls(20);
  CHECK_NUM(gNotes.size(), 1);

  // With the setting for a low battery off, the note goes without the word that asks for a text;
  // the faults go by a setting of their own.
  gConfig.solarCharger.alertOnLowBattery = false;
  gNotes.clear();
  gWire.registers[0x1A] = LOAD_STATE_LVD;
  gWire.registers[0x1B] = SS_LOAD_FAULT_OVERCURRENT;
  nextPolls(6);
  CHECK_NUM(gNotes.size(), 2);
  CHECK_TEXT(lessRun(gNotes[0].json), "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1798001602,\"alert\":\"load_cut\",\"lvd\":11.5,"
                             "\"bv\":11.68}");
  CHECK_TEXT(lessRun(gNotes[1].json), "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1798001842,\"alert\":\"charger_fault\","
                             "\"flt\":[0,2,0],\"bv\":11.68,\"se\":true}");
  CHECK_TEXT(gLog.back(), "Silas: the solar charger reports: overload on LOAD (battery 11.7V).");
  gConfig.solarCharger.alertOnLowBattery = true;
  gConfig.solarCharger.alertOnFault = false;
  gNotes.clear();
  gWire.registers[0x1A] = LOAD_STATE_ON;
  gWire.registers[0x08] = rawVolts(12.8f);
  gWire.registers[0x12] = SS_ARRAY_FAULT_ARRAY_HVD;
  gClockAtStart = 0.0;
  nextPolls(6);
  // The one of LOAD's was told, and the others raise no alarm. The report has them all.
  CHECK_NUM(gNotes.size(), 1);
  // Without a time, the note has both as well: this run's mark is the one of its first alarm.
  CHECK_TEXT(gNotes[0].json, "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":0,\"up\":2160," + run + "\"alert\":\"charger_fault\","
                             "\"flt\":[16,0,0],\"bv\":12.8}");
  CHECK(gNotes[0].atMs >= 2160000UL && gNotes[0].atMs < 2162000UL);  // made in the pass of the poll at 2160 s
  CHECK(block().find("\"flt\":[16,66,192],") != std::string::npos);
  // That LOAD is on again is told once it has lasted an hour.
  nextPolls(54);
  CHECK_NUM(gNotes.size(), 1);
  nextPoll();
  CHECK_NUM(gNotes.size(), 2);
  CHECK_TEXT(gNotes[1].json, "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":0,\"up\":5520," + run + "\"alert\":\"load_on\",\"lvd\":11.5,"
                             "\"bv\":12.8,\"se\":true}");

  // Nothing on LOAD: the faults alone.
  startClient();
  gWire.registers[0x0C] = 0xFFF0;  // a little under zero, as the bench read it
  gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
  gWire.registers[0x2F] = SS_ARRAY_FAULT_FETS_SHORTED;
  beginCharger();
  nextPolls(12);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gNotes[0].json.find("\"charger_fault\"") != std::string::npos);
}

// A client whose clock is not set: its alarms have no time, and two that say the same of the same
// voltages would be one note, word for word, which the server takes once (charger::Undated). A
// warning, its all-clear and the warning again are three notes all the same: each has how long the
// client had run at the poll that showed it, and the two warnings differ in that alone. They have the
// same mark of the client's run, which is of the time at which the first of them was made. With a
// clock the time tells them apart as well, and the note has both figures all the same: the server puts
// a run's alarms in the order of how long the run had gone (charger::runTime()), also one with a time
// and one without.
static void testAlarmsWithoutAClock() {
  uint32_t madeMs[2] = {0, 0}, marks[2] = {0, 0};
  for (bool clock : {false, true}) {
    startClient();
    hostMicrosIn = 617;
    gClockAtStart = clock ? T0 : 0.0;
    gWire.registers[0x1C] = rawVolts(11.5f);
    // (The client's count of its runs, as if it went on from the same run with each of the two: the
    // same number. The forty-first run of a counting whose tag is 0x2B5C.)
    const uint32_t BEFORE = 0x2B5C0028UL;
    gRunCount = BEFORE;
    const int reads = gBackupReads, writes = gBackupWrites;
    beginCharger();
    nextPolls(3);
    CHECK(gChargerRun == 0 && gChargerRunNumber == 0);
    // No mark yet, and no run counted: the count goes with the mark.
    CHECK(gRunCount == BEFORE && gBackupReads == reads && gBackupWrites == writes);
    std::string warnings[2], without[2], run;
    for (int time = 0; time < 2; ++time) {
      gNotes.clear();
      gWire.registers[0x08] = rawVolts(11.68f);
      nextPolls(2);
      CHECK_NUM(gNotes.size(), 1);
      if (gNotes.size() != 1) {
        return;
      }
      // The poll's time: it began with a whole minute, and the note went out within the second.
      const unsigned ran = (unsigned)(hostMillis / 1000);
      CHECK_NUM(ran % 60, 0);
      char when[64];
      snprintf(when, sizeof(when), "\"t\":%u,\"up\":%u,", clock ? (unsigned)T0 + ran : 0u, ran);
      if (time == 0) {
        // The first note of the run: the mark is of its making, and never 0. It is of the
        // microseconds that the client had run by then and of the run's number, the next in the
        // client's count, and with a clock of the clock's second too. The note has the number as well.
        const uint32_t ranMicros = (uint32_t)(gNotes[0].atMs * 1000UL + 617);
        CHECK_NUM(gRunCount, BEFORE + 1);
        CHECK_NUM(gChargerRunNumber, BEFORE + 1);
        CHECK_NUM(gChargerRun, charger::runMark(ranMicros, clock ? (uint32_t)T0 + ran : 0, BEFORE + 1));
        CHECK(gChargerRun != 0 && (gChargerRun & 1) == 1);
        CHECK_NUM((uint32_t)(gNotes[0].atMs / 1000), ran);
        madeMs[clock ? 1 : 0] = gNotes[0].atMs;
        marks[clock ? 1 : 0] = gChargerRun;
        run = "\"run\":" + std::to_string(gChargerRun) + ",\"rn\":727449641,";
      }
      // The run is counted once, with its mark: the count's register is read once and written once,
      // with the RTC's handle.
      CHECK(gRunCount == BEFORE + 1 && gChargerRunNumber == BEFORE + 1 && gBackupReads == reads + 1 && gBackupWrites == writes + 1 &&
            gBackupBadHandles == 0);
      CHECK_TEXT(gNotes[0].json, std::string("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",") + when + run +
                                     "\"alert\":\"load_cut_near\",\"lvd\":11.5,\"bv\":11.68,\"se\":true}");
      warnings[time] = gNotes[0].json;
      without[time] = gNotes[0].json;
      if (without[time].find(when) != std::string::npos) {
        without[time].erase(without[time].find(when), strlen(when));
      }
      // An hour at half a volt above the cut-off, and it is over.
      gNotes.clear();
      gWire.registers[0x08] = rawVolts(12.1f);
      hostMicrosIn = 100 + (uint32_t)time;  // the time within the millisecond is another by now
      nextPolls(62);
      CHECK_NUM(gNotes.size(), 1);
      CHECK(gNotes.size() == 1 && gNotes[0].json.find("\"alert\":\"load_cut_clear\"") != std::string::npos);
      // With the time of its own poll, an hour or more after the warning's, and the same mark.
      const unsigned cleared = gNotes.size() == 1 ? (unsigned)(gNotes[0].atMs / 1000) : 0;
      snprintf(when, sizeof(when), "\"t\":%u,\"up\":%u,", clock ? (unsigned)T0 + cleared : 0u, cleared);
      CHECK(cleared >= ran + 3600 && cleared % 60 == 0);
      CHECK(gNotes.size() == 1 && gNotes[0].json.find(std::string(",\"y\":\"solar\",") + when + run + "\"alert\"") != std::string::npos);
    }
    CHECK(warnings[0] != warnings[1]);
    CHECK_TEXT(without[0], without[1]);
  }
  // The two runs made that note at the same microsecond of their own time, and had the same number
  // here: the clock tells them apart.
  CHECK_NUM(madeMs[1], madeMs[0]);
  CHECK(marks[0] != 0 && marks[1] != 0 && marks[0] != marks[1]);
}

// The time that a client had run starts over with the client, and one that runs from LOAD starts
// again after every cut-off. Before its clock is set, it can find the controller's warning in the
// reading of its start, as the run before did: at the same second, with the same voltages. The two
// notes differ in the run's mark and its number alone. Without a clock the mark is of the microsecond
// at which each run made its first such note and of the run's number in the client's count of its
// runs. So they differ also where both runs came to it at the same microsecond. (A client whose count
// began anew, after more days without power than the count's register lasts, makes the tag of its new
// counting of that microsecond and of its clock: without a clock and at the same microsecond it has
// the first run's number a second time, and its note is the same then.
// testRestartsAtTheSameMicrosecond() has more of this.)
static void testAlarmsWithoutAClockAfterARestart() {
  std::string notes[4], without[4];
  const uint32_t within[4] = {250, 252, 250, 250};
  uint32_t tags[4] = {};
  gRunCount = 0;
  for (int run = 0; run < 4; ++run) {
    startClient();
    hostMicrosIn = within[run];
    gClockAtStart = 0.0;
    if (run == 3) {
      gRunCount = 0;  // the register lost its value: the count begins anew
    }
    gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
    gWire.registers[0x08] = rawVolts(11.68f);
    beginCharger();
    CHECK_NUM(gNotes.size(), 1);
    if (gNotes.size() != 1) {
      return;
    }
    notes[run] = gNotes[0].json;
    // The count in the number's lower half, and the tag of the counting that the first run began in
    // its upper one.
    CHECK_NUM(gRunCount & 0xFFFFUL, run == 3 ? 1 : run + 1);
    CHECK((gRunCount >> 16) != 0 && gChargerRunNumber == gRunCount);
    tags[run] = gRunCount >> 16;
    const std::string mark = "\"run\":" + std::to_string(charger::runMark((uint32_t)(gNotes[0].atMs * 1000UL + within[run]), 0, gRunCount)) +
                             ",\"rn\":" + std::to_string(gRunCount) + ",";
    CHECK_TEXT(notes[run], "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":0,\"up\":5," + mark +
                               "\"alert\":\"load_cut_near\",\"bv\":11.68,\"se\":true}");
    without[run] = notes[run];
    if (without[run].find(mark) != std::string::npos) {
      without[run].erase(without[run].find(mark), mark.size());
    }
  }
  CHECK(notes[0] != notes[1]);
  CHECK_TEXT(without[0], without[1]);
  CHECK_TEXT(without[1], "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":0,\"up\":5,\"alert\":\"load_cut_near\",\"bv\":11.68,"
                         "\"se\":true}");
  // The same microsecond in a later run: another note, by the run's number alone,
  CHECK(notes[0] != notes[2]);
  CHECK_TEXT(without[0], without[2]);
  // ... and the same note where the number is the same too.
  CHECK_TEXT(notes[0], notes[3]);
  CHECK(tags[0] == tags[1] && tags[1] == tags[2] && tags[2] == tags[3]);

  // A note that is lost and made again has the mark of the first time, so that it is the same note
  // where the same poll showed its alarm: if the first one reached the server after all, the server
  // takes the two for one. The fault here was read once, and is over at the polls after it.
  startClient();
  hostMicrosIn = 333;
  gClockAtStart = 0.0;
  beginCharger();
  nextPolls(6);  // every group of registers was read once
  CHECK(gNotes.empty());
  gWire.registers[0x12] = SS_ARRAY_FAULT_ARRAY_HVD;
  notecard.answer = FakeNotecard::NO_ANSWER;
  gBufferTakesIt = false;
  int polls = 0;
  while (notecard.requests == 0 && polls < 8) {
    nextPoll();
    ++polls;
  }
  CHECK_NUM(notecard.requests, 1);
  const std::string first = notecard.lastBody;
  const uint32_t mark = gChargerRun;
  CHECK_NUM(mark, charger::runMark((uint32_t)(hostMillis * 1000UL + 333), 0, gRunCount));
  const uint32_t number = gChargerRunNumber;
  CHECK(number != 0 && number == gRunCount);
  // `up` is the second of the poll that showed it, which began at the whole minute; the note is made later in the pass.
  CHECK(first.find("\"t\":0,\"up\":" + std::to_string(hostMillis / POLL_MS * (POLL_MS / 1000)) + ",\"run\":" + std::to_string(mark) + ",\"rn\":" +
                   std::to_string(number) + ",\"alert\":\"charger_fault\"") != std::string::npos);
  gWire.registers[0x12] = 0;
  hostMicrosIn = 777;
  nextPolls(3);
  CHECK(gNotes.empty());
  CHECK(notecard.requests >= 3);
  CHECK_TEXT(notecard.lastBody, first);
  notecard.answer = FakeNotecard::TAKES_IT;
  nextPoll();
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gNotes.size() == 1 && gNotes[0].json == first);
  CHECK_NUM(gChargerRun, mark);
  CHECK(gChargerRunNumber == number && gRunCount == number);
}

// A number of a note, by the text before it ("\"t\":").
static uint32_t numberAfter(const std::string &json, const char *before) {
  const size_t at = json.find(before);
  return at == std::string::npos ? 0 : (uint32_t)strtoul(json.c_str() + at + strlen(before), nullptr, 10);
}

// A client that starts again goes the same way to a note that it makes as it starts, and can come to
// it at the very microsecond of its own time at which the run before did. With that count alone for
// the mark, as it was, the two runs were one to the server (charger::runTime()): it put the new run's
// warning into the old run's order, before what the old run had said later, and as the older word the
// warning got no text. The mark is also of the run's number in the client's count of its runs, which
// a register keeps through restarts and through days without power, and of the clock's second, which
// a client whose Notecard has the time knows before it reads its charger (charger::runMark()). Either
// tells two such runs apart. (The review's twenty-sixth round.)
static void testRestartsAtTheSameMicrosecond() {
  // The first run, and others that started so much later: seconds after it (a watchdog's restart),
  // an hour, a day, days, and more than the week within which the server holds a run's notes together.
  const uint32_t laters[] = {0, 9, 40, 4000, 90000, 172800, 432000, 700000};
  const size_t RUNS = sizeof(laters) / sizeof(laters[0]);
  // With the clock set and the count kept, with either alone, and with neither: a client that was
  // without power for longer than the count's register lasts, and whose Notecard has no time yet.
  uint32_t marks[2][2][RUNS] = {}, numbers[2][2][RUNS] = {}, times[RUNS] = {};
  uint32_t madeMs = 0;
  for (const bool clock : {true, false}) {
    for (const bool counted : {true, false}) {
      gRunCount = 0;
      for (size_t run = 0; run < RUNS; ++run) {
        startClient();
        hostMicrosIn = 250;
        gClockAtStart = clock ? T0 + laters[run] : 0.0;
        if (!counted) {
          gRunCount = 0;
        }
        gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
        gWire.registers[0x08] = rawVolts(11.68f);
        CHECK(gChargerRun == 0 && gChargerRunNumber == 0);
        beginCharger();
        CHECK_NUM(gNotes.size(), 1);
        if (gNotes.size() != 1) {
          return;
        }
        // Each run made its note at the same moment of its own time, to the microsecond, and each says
        // the same of that time: five seconds.
        madeMs = madeMs == 0 ? gNotes[0].atMs : madeMs;
        CHECK_NUM(gNotes[0].atMs, madeMs);
        const uint32_t ranMicros = (uint32_t)(madeMs * 1000UL + 250);
        const uint32_t mark = marks[clock ? 1 : 0][counted ? 1 : 0][run] = gChargerRun;
        const uint32_t time = clock ? (uint32_t)T0 + laters[run] + 5 : 0;
        // The run's number: with the count kept the next of the counting that the first of these runs
        // began, and without it the first of a counting of its own, whose tag is of the microseconds
        // and the clock's second (charger::nextRunNumber()).
        const uint32_t number = numbers[clock ? 1 : 0][counted ? 1 : 0][run] = gChargerRunNumber;
        const uint32_t second = clock ? (uint32_t)T0 + laters[run] + madeMs / 1000 : 0;
        CHECK_NUM(gRunCount, number);
        CHECK_NUM(number & 0xFFFFUL, counted ? run + 1 : 1);
        CHECK((number >> 16) != 0);
        if (counted && run > 0) {
          CHECK_NUM(number, numbers[clock ? 1 : 0][1][run - 1] + 1);
        } else {
          CHECK_NUM(number, charger::nextRunNumber(0, ranMicros, second));
        }
        CHECK_NUM(mark, charger::runMark(ranMicros, second, number));
        CHECK(mark != (ranMicros | 1UL) && (mark & 1UL) == 1);
        CHECK_TEXT(gNotes[0].json, "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":" + std::to_string(time) +
                                       ",\"up\":5,\"run\":" + std::to_string(mark) + ",\"rn\":" + std::to_string(number) +
                                       ",\"alert\":\"load_cut_near\",\"bv\":11.68,\"se\":true}");
        CHECK_NUM(numberAfter(gNotes[0].json, "\"t\":"), time);
        if (clock) {
          times[run] = time;
        }
        // No two of them have the same mark, but with neither a clock nor a count: there all have.
        for (size_t other = 0; other < run; ++other) {
          CHECK((mark == marks[clock ? 1 : 0][counted ? 1 : 0][other]) == (!clock && !counted));
        }
      }
    }
  }
  CHECK(madeMs >= 5000 && madeMs < 6000);
  // What the clock alone gives is another mark than what the count alone gives, and than what both
  // give. (The first run has the number 1 with the count kept or not.)
  for (size_t run = 0; run < RUNS; ++run) {
    CHECK((marks[1][1][run] == marks[1][0][run]) == (run == 0) && (marks[0][1][run] == marks[0][0][run]) == (run == 0));
    CHECK(marks[1][1][run] != marks[0][1][run] && marks[1][0][run] != marks[0][1][run] && marks[1][0][run] != marks[0][0][run]);
  }

  // At the server. The first run said more after its warning: the all-clear an hour later, and the
  // charger's part of its daily report where it ran for a day. With the client's clock set, each has
  // its time. Without, each goes by the time at which its note reached Notehub, a minute after it was
  // made.
  for (const bool clock : {true, false}) {
    const uint32_t late = clock ? 0 : 60;
    const uint32_t *const own = marks[clock ? 1 : 0][1];
    for (size_t run = 1; run < RUNS; ++run) {
      for (const bool shared : {false, true}) {
        charger::RunClocks runs = charger::RunClocks();
        const uint32_t warned = times[0] + late, came = times[run] + late;
        CHECK_NUM(charger::runTime(own[0], 5, warned, clock, &runs), warned);
        uint32_t last = warned;  // the time of the first run's last word
        if (laters[run] > 3700) {
          last = warned + 3660;
          CHECK_NUM(charger::runTime(own[0], 3665, last, clock, &runs), last);
        }
        if (laters[run] > 86400) {
          last = warned + 86395;
          CHECK_NUM(charger::runTime(own[0], 86400, last, clock, &runs), last);
        }
        CHECK(came > last);
        // The next run's warning, under its own mark: by its own time, or its note's, which makes it
        // the newest word. Under the first run's mark, as the microseconds alone made it: as the older
        // word beside that run's all-clear, since both warnings say that their run had gone for five
        // seconds. With a time of its own by the second before that all-clear, and without one by the
        // time of the first run's warning. Not so where the first run said nothing after its warning
        // and the new one has a time, or where it would be put more than a week from its time.
        const uint32_t at = charger::runTime(shared ? own[0] : own[run], 5, came, clock, &runs);
        const uint32_t held = clock ? warned + 3659 : warned;
        if (!shared || (clock && last == warned) || came - held > charger::RUN_BACK_SEC) {
          CHECK_NUM(at, came);
        } else {
          CHECK_NUM(at, held);
          CHECK(at <= last && (at < last || last == warned));
        }
        CHECK(shared || at > last);
      }
    }
  }
}

// Which of two runs came first (the review's thirtieth round). A note that the Notecard did not take
// waits in the client's flash, and after a restart it goes out behind the new run's first note. The
// server never heard of its run then, and a note without a time of its own went by the time at which
// it came: a warning from before the restart was the newer word after what the new run said. Each
// note of the charger says its run's number in the client's count of its runs, "rn", after the run's
// mark: the next run has the next number, and the server puts what a run said before the beginning
// of the run after it (charger::runTime(), charger::ranBefore()).
static void testAWarningFromTheRunBefore() {
  // The first run of a client whose register holds nothing: the controller's warning in the reading of
  // its start, before the clock is set.
  gRunCount = 0;
  startClient();
  hostMicrosIn = 250;
  gClockAtStart = 0.0;
  gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
  gWire.registers[0x08] = rawVolts(11.68f);
  beginCharger();
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() != 1) {
    return;
  }
  const std::string before = gNotes[0].json;
  const uint32_t markBefore = gChargerRun, numberBefore = gChargerRunNumber;
  // The client starts again, forty seconds on by the clock that it has by then, and finds the same.
  startClient();
  hostMicrosIn = 250;
  gClockAtStart = T0 + 40;
  gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
  gWire.registers[0x08] = rawVolts(11.68f);
  beginCharger();
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() != 1) {
    return;
  }
  const std::string after = gNotes[0].json;
  // The first run began a counting, and the next run has the next number of it. Each note says its own.
  CHECK((numberBefore & 0xFFFFUL) == 1 && (numberBefore >> 16) != 0);
  CHECK(gChargerRunNumber == numberBefore + 1 && gRunCount == numberBefore + 1 && gChargerRun != markBefore);
  CHECK_NUM(numberAfter(before, "\"rn\":"), numberBefore);
  CHECK_NUM(numberAfter(after, "\"rn\":"), numberBefore + 1);
  CHECK(numberAfter(before, "\"run\":") == markBefore && numberAfter(after, "\"run\":") == gChargerRun);
  CHECK(numberAfter(before, "\"t\":") == 0 && numberAfter(after, "\"t\":") == (uint32_t)T0 + 45);
  CHECK(numberAfter(before, "\"up\":") == 5 && numberAfter(after, "\"up\":") == 5);
  CHECK(charger::ranBefore(numberAfter(before, "\"rn\":"), numberAfter(after, "\"rn\":")));
  // At the server. The new run's warning reached it at once. The old run's waited in the client's
  // flash and comes a minute later: it goes by the second before the new run began, the older word.
  // Without the numbers, as it was, by its note's time: the newer one.
  for (const bool numbered : {true, false}) {
    charger::RunClocks runs = charger::RunClocks();
    CHECK_NUM(charger::runTime(numberAfter(after, "\"run\":"), numberAfter(after, "\"up\":"), numberAfter(after, "\"t\":"), true, &runs,
                               numbered ? numberAfter(after, "\"rn\":") : 0),
              (uint32_t)T0 + 45);
    CHECK_NUM(charger::runTime(numberAfter(before, "\"run\":"), numberAfter(before, "\"up\":"), (uint32_t)T0 + 105, false, &runs,
                               numbered ? numberAfter(before, "\"rn\":") : 0),
              numbered ? (uint32_t)T0 + 39 : (uint32_t)T0 + 105);
  }

  // A count at its end, a register that holds a count without a tag, and one that holds nothing: the
  // run begins a counting, with a tag of its own that is not the one before, and says that number. Of
  // the run before and this one, the numbers say nothing.
  for (const uint32_t held : {(uint32_t)0x2B5CFFFFUL, (uint32_t)(numberBefore | 0xFFFFUL), (uint32_t)40, (uint32_t)0xFFFFUL, (uint32_t)0}) {
    gRunCount = held;
    startClient();
    hostMicrosIn = 250;
    gClockAtStart = T0 + 80;
    gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
    gWire.registers[0x08] = rawVolts(11.68f);
    beginCharger();
    CHECK_NUM(gNotes.size(), 1);
    if (gNotes.size() != 1) {
      return;
    }
    const uint32_t ranMicros = (uint32_t)(gNotes[0].atMs * 1000UL + 250), second = (uint32_t)T0 + 80 + (uint32_t)(gNotes[0].atMs / 1000);
    const uint32_t number = gChargerRunNumber;
    CHECK_NUM(number, charger::nextRunNumber(held, ranMicros, second));
    CHECK((number & 0xFFFFUL) == 1 && (number >> 16) != 0 && (number >> 16) != (held >> 16));
    CHECK_NUM(gRunCount, number);
    CHECK_NUM(numberAfter(gNotes[0].json, "\"rn\":"), number);
    CHECK_NUM(gChargerRun, charger::runMark(ranMicros, second, number));
    CHECK(!charger::ranBefore(held, number) && !charger::ranBefore(number, held));
  }

  // A board that keeps no count of its runs, as any but the Opta, has its mark without a number, and
  // its notes say none: they are as they were, and the server puts its runs in no order.
  startClient();
  hostMicrosIn = 250;
  gClockAtStart = 0.0;
  gChargerRun = charger::runMark(5000250UL, 0, 0);
  gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
  gWire.registers[0x08] = rawVolts(11.68f);
  const int reads = gBackupReads, writes = gBackupWrites;
  beginCharger();
  CHECK_NUM(gNotes.size(), 1);
  CHECK_TEXT(gNotes.size() == 1 ? gNotes[0].json : "",
             "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":0,\"up\":5,\"run\":5000251,\"alert\":\"load_cut_near\","
             "\"bv\":11.68,\"se\":true}");
  CHECK(gChargerRunNumber == 0 && gBackupReads == reads && gBackupWrites == writes);
}

// A client that has run for 49.7 days: millis() starts over, and how long the client had run counts on
// in what it says of its charger (runMillis(), which loop() looks at with its clock in every pass, and
// charger::upSeconds()). The server puts a run's alarms in the order of that figure
// (charger::runTime()): LOAD that goes off right after millis() started over would else be the older
// word beside the warning from right before, by 49.7 days, also with a time of its own, and the server
// would leave its text out.
static void testAlarmsPastTheWrap() {
  const uint64_t WRAP_MS = 4294967296ull;
  for (bool clock : {false, true}) {
    startClient();
    // Ten minutes before millis() starts over.
    hostMillis = (uint32_t)(WRAP_MS - 600000ull);
    CHECK(runMillis() == WRAP_MS - 600000ull);
    hostMicrosIn = 411;
    gClockAtStart = clock ? T0 : 0.0;
    gWire.registers[0x1C] = rawVolts(11.5f);
    beginCharger();
    nextPolls(3);
    CHECK(gNotes.empty());
    gWire.registers[0x08] = rawVolts(11.68f);
    nextPolls(2);
    CHECK_NUM(gNotes.size(), 1);
    if (gNotes.size() != 1) {
      return;
    }
    // The warning, of a poll from before: its `up` is millis() in seconds, as in any other run.
    const uint32_t warnedMs = gChargerWatch.sightOf(charger::EVENT_NEAR).ms;
    CHECK(warnedMs > 0xFFFFFFFFul - 600000ul && hostMillis >= warnedMs && hostMillis - warnedMs < 1000);
    const uint32_t mark = gChargerRun;
    char warning[200];
    const uint32_t number = gChargerRunNumber;
    CHECK(number != 0);
    snprintf(warning, sizeof(warning), "\"t\":%u,\"up\":%u,\"run\":%u,\"rn\":%u,\"alert\":\"load_cut_near\"",
             clock ? (unsigned)(T0 + hostMillis / 1000.0 - (hostMillis - warnedMs) / 1000.0) : 0u, (unsigned)(warnedMs / 1000),
             (unsigned)mark, (unsigned)number);
    CHECK(gNotes[0].json.find(warning) != std::string::npos);
    CHECK(warnedMs / 1000 > 4294367 && warnedMs / 1000 < 4294967);
    const std::string warned = gNotes[0].json;

    // millis() starts over, and loop() looks on. (This test's clock goes by millis() alone, so it is set
    // on by hand; the client's own counts on, see panel_client's testClockPastTheWrap().)
    gNotes.clear();
    while (hostMillis > 0xFFFFFFFFul - 600000ul) {
      nextPoll();
      runMillis();
    }
    gClockAtStart = clock ? T0 + WRAP_MS / 1000.0 : 0.0;
    CHECK(gNotes.empty());
    CHECK(hostMillis < 120000);
    CHECK(runMillis() == WRAP_MS + hostMillis);
    // LOAD goes off.
    gWire.registers[0x1A] = LOAD_STATE_LVD;
    nextPoll();
    CHECK_NUM(gNotes.size(), 1);
    if (gNotes.size() != 1) {
      return;
    }
    const uint32_t cutMs = gChargerWatch.sightOf(charger::EVENT_CUT).ms;
    CHECK(cutMs < 180000 && hostMillis >= cutMs && hostMillis - cutMs < 1000);
    // Its `up` counts on: 49.7 days and the seconds since.
    const uint32_t cutUp = (uint32_t)((WRAP_MS + cutMs) / 1000);
    CHECK(cutUp > 4294967 && cutUp - warnedMs / 1000 < 600);
    char cut[200];
    snprintf(cut, sizeof(cut), "\"t\":%u,\"up\":%u,\"run\":%u,\"rn\":%u,\"alert\":\"load_cut\"",
             clock ? (unsigned)(T0 + (WRAP_MS + cutMs) / 1000.0) : 0u, (unsigned)cutUp, (unsigned)mark, (unsigned)number);
    CHECK(gNotes[0].json.find(cut) != std::string::npos);
    CHECK_NUM(gChargerRun, mark);
    CHECK_NUM(gChargerRunNumber, number);

    // At the server the cut is the newer word of the two, in either order of arrival. (With millis()
    // in seconds for `up`, as it was, the cut with a time went by the second before the warning's.)
    for (bool cutFirst : {false, true}) {
      charger::RunClocks runs = charger::RunClocks();
      const uint32_t reached = (uint32_t)T0 + 5000000;  // where an alarm has no time: its note's
      const uint32_t warnedAt = clock ? (uint32_t)(T0 + warnedMs / 1000.0) : reached;
      const uint32_t cutAt = clock ? (uint32_t)(T0 + (WRAP_MS + cutMs) / 1000.0) : reached + 2;
      uint32_t at[2];
      for (int n = 0; n < 2; ++n) {
        const bool isCut = (n == 0) == cutFirst;
        at[isCut ? 1 : 0] = charger::runTime(mark, isCut ? cutUp : warnedMs / 1000, isCut ? cutAt : warnedAt, clock, &runs);
      }
      CHECK(at[1] > at[0]);
      CHECK(!clock || (at[0] == warnedAt && at[1] == cutAt));
      charger::RunClocks before = charger::RunClocks();
      charger::runTime(mark, warnedMs / 1000, warnedAt, clock, &before);
      CHECK(!clock || charger::runTime(mark, cutMs / 1000, cutAt, clock, &before) == warnedAt - 1);
    }
  }
}

// The reading that the reader takes as it starts goes to the watch as a poll's does, once, in setup().
// The first poll comes a minute later, or an hour.
static void testTheStartsReading() {
  // The controller's own warning is on: it is told once LOAD's state is read, before the next request
  // is made.
  const std::string all = POLL + " " + after(0);
  for (size_t lost = 4; lost <= 10; ++lost) {
    startClient(4000);
    gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
    gWire.replyMsOf[lost] = SunSaverWire::NEVER;  // 10: none of them
    CHECK(gSolarManager.begin(gConfig.solarCharger));
    CHECK_NUM(gWire.requests.size(), 4);
    const uint32_t startedMs = hostMillis;
    noteChargerStartRead();
    CHECK_NUM(gNotes.size(), lost == 4 ? 0 : 1);  // 4: the state itself
    if (lost > 4) {
      CHECK_NUM(gNotes[0].requests, 5);
      CHECK(gNotes[0].atMs - startedMs < 200);
      CHECK_TEXT(lessRun(gNotes[0].json), "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":" +
                                     std::to_string((uint32_t)(T0 + gNotes[0].atMs / 1000.0)) +
                                     ",\"alert\":\"load_cut_near\",\"bv\":12.5,\"se\":true}");
    }
    CHECK_TEXT(asked(), firstOf(all, lost + 1));
    // Not again before the first poll, which goes on where this one left off.
    while (hostMillis < POLL_MS) {
      CHECK(!loopPass(hostMillis));
      hostMillis += TICK_MS;
    }
    CHECK_TEXT(asked(), "");
    nextPoll();
    CHECK_TEXT(asked(), POLL + " " + after(lost <= 5 ? 0 : 1));
    CHECK_NUM(gNotes.size(), 1);
  }
  // A battery that is close to the cut-off: the start's reading is the first of the two that it takes,
  // and a poll that is due right after it, as where the start came late, shows the same moment.
  for (uint32_t atMs : {5000u, 70000u}) {
    startClient();
    hostMillis = atMs;
    gWire.registers[0x08] = (uint16_t)(3768 + rawVolts(0.1f));
    beginCharger();
    CHECK(loopPass(hostMillis) == (atMs > POLL_MS));
    CHECK(gNotes.empty());
    nextPoll();
    CHECK_NUM(gNotes.size(), 1);
  }
  // A start without a reading: the first poll that has one is the first of all.
  startClient();
  gWire.replyMs = SunSaverWire::NEVER;
  beginCharger();
  gWire.replyMs = 60;
  while (hostMillis < POLL_MS) {
    CHECK(!loopPass(hostMillis));
    hostMillis += TICK_MS;
  }
  CHECK_TEXT(asked(), "");
  nextPoll();
  CHECK_TEXT(asked(), POLL + " " + after(0));
  // And the reader is started again, for new settings: that reading goes to the watch as well, once.
  nextPolls(2);
  asked();
  gSolarManager.end();
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  CHECK(!loopPass(hostMillis));
  CHECK_TEXT(asked(), POLL + " " + after(3));
  hostMillis += TICK_MS;
  CHECK(!loopPass(hostMillis));
  CHECK_TEXT(asked(), "");
}

// A client that runs from LOAD may not have the seconds that a request without an answer takes: an
// alarm of LOAD's goes out as soon as its two registers are read. One of the faults, whose registers
// come after them, goes out at the end of the same poll.
static void testLoadsAlarmGoesFirst() {
  for (int round = 1; round <= charger::Rounds::GROUPS; ++round) {
    for (bool lost : {false, true}) {
      startClient(4000);
      beginCharger();
      nextPolls(round - 1);
      asked();
      gWire.registers[0x1A] = LOAD_STATE_LVD;
      gWire.registers[0x12] = SS_ARRAY_FAULT_ARRAY_HVD;
      gWire.registers[0x2F] = SS_ARRAY_FAULT_FETS_SHORTED;
      if (lost) {
        gWire.replyMsOf[6] = SunSaverWire::NEVER;  // the group's first
      }
      nextPoll();
      const bool faultsRead = !lost && round % charger::Rounds::GROUPS <= 1;
      CHECK_NUM(gNotes.size(), faultsRead ? 2 : 1);
      CHECK(gNotes[0].json.find("\"alert\":\"load_cut\"") != std::string::npos);
      CHECK_NUM(gNotes[0].requests, 6);  // the poll's four, and LOAD's two
      CHECK_NUM(gNotes[0].atMs - gWire.requests[0].atMs, 6 * 60 + 5 * SOLAR_REQUEST_GAP_MS);  // at once after them
      if (faultsRead) {
        CHECK(gNotes[1].json.find("\"alert\":\"charger_fault\"") != std::string::npos);
        CHECK_NUM(gNotes[1].requests, gWire.requests.size());
      }
      CHECK_TEXT(asked(), POLL + " 1A 1C " + (lost ? firstOf(ofRound(round), 1) : ofRound(round)));
    }
  }
  // The controller's own warning does not wait for the cut-off either, which is read after it. The
  // alarm has the one that is known, where LOAD's current is what it was then.
  for (bool known : {true, false}) {
    for (int round = 1; round <= charger::Rounds::GROUPS; ++round) {
      startClient(4000);
      beginCharger();
      nextPolls(round - 1);
      asked();
      gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
      gWire.registers[0x0C] = (uint16_t)((known ? 1.0f : 1.2f) * SS_SCALE_DIVISOR / SS_SCALE_CURRENT_12V);
      gWire.registers[0x1C] = rawVolts(11.0f);
      gWire.replyMsOf[5] = SunSaverWire::NEVER;
      nextPoll();
      CHECK_NUM(gNotes.size(), 1);
      CHECK_NUM(gNotes[0].requests, 5);
      CHECK_NUM(gNotes[0].atMs - gWire.requests[0].atMs, 5 * 60 + 4 * SOLAR_REQUEST_GAP_MS);
      CHECK(gNotes[0].json.find(known ? ",\"alert\":\"load_cut_near\",\"lvd\":11.5,\"bv\":12.5," : ",\"alert\":\"load_cut_near\",\"bv\":12.5,") !=
            std::string::npos);
      CHECK_TEXT(asked(), POLL + " 1A 1C");
      nextPoll();  // the group kept its turn
      CHECK_TEXT(asked(), POLL + " " + after(round));
      CHECK(block().find("\"lvd\":11,") != std::string::npos);
      CHECK_NUM(gNotes.size(), 1);
    }
  }

  // A note that is lost is tried again after the next poll, and not at the end of the same one: each
  // try can hold the loop for most of the watchdog's time. The other registers are read all the same.
  for (bool ofLoad : {true, false}) {
    startClient();
    beginCharger();
    notecard.answer = FakeNotecard::NO_ANSWER;
    notecard.takesMs = 29000;
    gBufferTakesIt = false;
    gWire.registers[0x1A] = ofLoad ? LOAD_STATE_LVD : LOAD_STATE_ON;
    gWire.registers[0x12] = SS_ARRAY_FAULT_ARRAY_HVD;  // read after the sixth poll
    for (int poll = 1; poll <= 10; ++poll) {
      nextPoll();
      CHECK_NUM(notecard.requests, ofLoad ? poll : std::max(poll - 5, 0));
      CHECK_TEXT(asked(), POLL + " 1A 1C " + ofRound(poll));
    }
    CHECK(gNotes.empty());
    notecard.answer = FakeNotecard::TAKES_IT;
    nextPoll();
    CHECK_NUM(gNotes.size(), ofLoad ? 2 : 1);
  }

  // One that is still owed goes out after a poll that failed, and after one whose first other request
  // got no answer. Nothing is read then, however long the note holds the loop: the next poll goes on
  // where the one before left off.
  for (bool failed : {true, false}) {
    for (uint32_t takesMs : {100ul, 2 * SOLAR_LATE_REPLY_MS}) {
      startClient();
      beginCharger();
      nextPolls(3);
      gWire.registers[0x1A] = LOAD_STATE_LVD;
      gNotecardAvailable = gBufferTakesIt = false;
      nextPoll();
      CHECK_NUM(gChargerWatch.owed(), charger::EVENT_CUT);
      asked();
      gNotecardAvailable = true;
      notecard.takesMs = takesMs;
      gWire.registers[0x08] = failed ? 100 : 4096;  // no battery's voltage
      gWire.replyMsOf[4] = SunSaverWire::NEVER;
      nextPoll();
      CHECK_NUM(gNotes.size(), 1);
      CHECK_TEXT(asked(), POLL + (failed ? "" : " 1A"));
      gWire.registers[0x08] = 4096;
      nextPoll();
      CHECK_TEXT(asked(), POLL + " " + after(5));
      CHECK_NUM(gNotes.size(), 1);
    }
  }
}

// How close is close goes by the battery that the settings name, and by a cut-off that is of LOAD's
// present current: 0.15 V above it is near for a lead-acid battery, and not for a lithium one. With a
// cut-off as high as a lithium battery's, the battery is taken for one where the settings do not
// tell: they say AGM where nobody entered a type, and some types are no bank at a SunSaver. Flooded,
// gel and sealed are there only where somebody chose them, and keep a lead-acid battery's margin.
static void testAlarmByTheBattery() {
  struct Case {
    BatteryType type;
    float above;   // of the cut-off
    bool near;
    float cutoff;  // 0: the 11.50 V that the charger has here
  };
  for (const Case &c : {Case{BATTERY_TYPE_AGM, 0.15f, true, 0.0f},      Case{BATTERY_TYPE_NONE, 0.15f, true, 0.0f},
                        Case{BATTERY_TYPE_CUSTOM, 0.15f, true, 0.0f},   Case{BATTERY_TYPE_LIPO, 0.15f, true, 0.0f},
                        Case{BATTERY_TYPE_FLOODED, 0.15f, true, 0.0f},  Case{BATTERY_TYPE_GEL, 0.15f, true, 0.0f},
                        Case{BATTERY_TYPE_SLA, 0.15f, true, 0.0f},      Case{BATTERY_TYPE_LIFEPO4, 0.15f, false, 0.0f},
                        Case{BATTERY_TYPE_LI_ION, 0.15f, false, 0.0f},  Case{BATTERY_TYPE_LIFEPO4, 0.05f, true, 0.0f},
                        Case{BATTERY_TYPE_AGM, 0.25f, false, 0.0f},     Case{BATTERY_TYPE_AGM, 0.15f, false, 12.5f},
                        Case{BATTERY_TYPE_NONE, 0.15f, false, 12.5f},   Case{BATTERY_TYPE_CUSTOM, 0.15f, false, 12.5f},
                        Case{BATTERY_TYPE_LIPO, 0.15f, false, 12.5f},   Case{BATTERY_TYPE_AGM, 0.05f, true, 12.5f},
                        Case{BATTERY_TYPE_FLOODED, 0.15f, true, 12.5f}, Case{BATTERY_TYPE_GEL, 0.15f, true, 12.5f},
                        Case{BATTERY_TYPE_SLA, 0.15f, true, 12.5f},     Case{BATTERY_TYPE_FLOODED, 0.25f, false, 12.5f},
                        Case{BATTERY_TYPE_LIFEPO4, 0.15f, false, 12.5f}, Case{BATTERY_TYPE_LI_ION, 0.05f, true, 12.5f}}) {
    startClient();
    gConfig.batteryMonitor.batteryType = c.type;
    if (c.cutoff > 0.0f) {
      gWire.registers[0x1C] = rawVolts(c.cutoff);
    }
    gWire.registers[0x08] = (uint16_t)(gWire.registers[0x1C] + rawVolts(c.above));
    beginCharger();
    nextPolls(5);
    CHECK_NUM(gNotes.size(), c.near ? 1 : 0);
    CHECK(gNotes.empty() || gNotes[0].json.find("\"alert\":\"load_cut_near\"") != std::string::npos);
  }
  // The register of the cut-off falls silent, and a pump draws 3 A from LOAD: whether the battery is
  // near it is not known then, and the controller's own warning, which counts, goes without it.
  startClient();
  beginCharger();
  nextPoll();
  gWire.silent.insert(0x1C);
  gWire.registers[0x0C] = (uint16_t)(3.0f * SS_SCALE_DIVISOR / SS_SCALE_CURRENT_12V);
  gWire.registers[0x08] = (uint16_t)(3768 + rawVolts(0.1f));
  nextPolls(20);
  CHECK(gNotes.empty());
  CHECK(fabsf(gSolarManager.getData().loadCurrent - 3.0f) < 0.01f);
  gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
  nextPoll();
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gNotes[0].json.find("\"load_cut_near\",\"bv\"") != std::string::npos);
  // The pump off again, it is known.
  startClient();
  beginCharger();
  nextPoll();
  gWire.silent.insert(0x1C);
  gWire.registers[0x08] = (uint16_t)(3768 + rawVolts(0.1f));
  nextPolls(20);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gNotes[0].json.find("\"load_cut_near\",\"lvd\":11.5,") != std::string::npos);

  // The controller is put on a bank of 12 V after one of 24 V while the client goes on, and the
  // register of the cut-off is silent after that. The cut-off of the bank before, which every voltage
  // of the new battery is below, is not what that battery is held against, and no report names it.
  // Once the register answers, the battery is held against the new bank's.
  startClient();
  gWire.registers[0x08] = rawVolts(25.6f);
  gWire.registers[0x1C] = rawVolts(23.0f);
  beginCharger();
  nextPolls(3);
  CHECK(gNotes.empty());
  CHECK(block().rfind("{\"chg\":{\"ls\":1,\"lvd\":23,", 0) == 0);
  gWire.registers[0x08] = rawVolts(12.6f);
  gWire.registers[0x1C] = rawVolts(11.5f);
  gWire.silent.insert(0x1C);
  for (int poll = 0; poll < 20; ++poll) {
    nextPoll();
    CHECK(gNotes.empty());
    CHECK(gChargerWatch.stateKnown() && gChargerWatch.cutoffVolts() == 0.0f);
    CHECK(block().rfind("{\"chg\":{\"ls\":1,\"flt\":", 0) == 0);
  }
  gWire.silent.clear();
  nextPolls(20);
  CHECK(gNotes.empty());
  CHECK(block().rfind("{\"chg\":{\"ls\":1,\"lvd\":11.5,", 0) == 0);
  gWire.registers[0x08] = rawVolts(11.6f);
  nextPolls(2);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gNotes[0].json.find("\"load_cut_near\",\"lvd\":11.5,") != std::string::npos);
}

// The passes of loop() up to the end of the next poll, at whatever interval the polls come. Returns
// when the poll's reading was taken.
static uint32_t pollWhenDue() {
  for (int pass = 0; pass < 40000 && !loopPass(hostMillis); ++pass) {
    hostMillis += TICK_MS;
  }
  CHECK(gSolarManager.getData().lastPollOk);
  return gSolarManager.getData().lastReadMillis;
}

// The 30 seconds that a warning waits for are between two readings of the battery. The watch goes by
// the time at which a poll's reading comes to it, which is taken before LOAD's own registers are read:
// an answer of theirs that takes seconds is no time between two readings, and the note has the time
// of the poll.
static void testWarningGoesByThePollsTimes() {
  const std::string head = "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":";
  const std::string near = ",\"alert\":\"load_cut_near\",\"lvd\":11.5,\"bv\":11.68,\"se\":true}";
  // What a slow answer is of: LOAD's state, its cut-off, or neither.
  enum { NONE = 0, STATE = 4, CUTOFF = 5 };  // the requests' numbers in a pass, after the poll's four
  for (int slow : {NONE, STATE, CUTOFF}) {
    // Polls 28 seconds apart, and a slow answer after the second that shows the battery near the
    // cut-off: the pass ends over 30 seconds after the first of them, and the readings are 28 apart.
    startClient(4000);
    gConfig.solarCharger.pollIntervalSec = 28;
    gWire.registers[0x1C] = rawVolts(11.5f);
    beginCharger();
    pollWhenDue();
    gWire.registers[0x08] = rawVolts(11.68f);
    asked();
    const uint32_t firstMs = pollWhenDue();
    CHECK(gNotes.empty());
    asked();
    if (slow != NONE) {
      gWire.replyMsOf[(size_t)slow] = slow == STATE ? 3000 : 2500;
    }
    const uint32_t secondMs = pollWhenDue();
    CHECK(secondMs - firstMs >= 28000 && secondMs - firstMs < 28000 + TICK_MS);
    CHECK((hostMillis - firstMs > 30000) == (slow != NONE));
    CHECK(gNotes.empty());
    // The third is 56 seconds after the first, and its note has the time of the poll though the
    // answers after it took 2 seconds and more.
    asked();
    gWire.replyMsOf[STATE] = 1990;
    gWire.replyMsOf[CUTOFF] = 2500;
    const uint32_t thirdMs = pollWhenDue();
    CHECK_NUM(gNotes.size(), 1);
    CHECK(gNotes[0].atMs - thirdMs >= 4490);
    CHECK_TEXT(lessRun(gNotes[0].json), head + std::to_string((uint32_t)(T0 + thirdMs / 1000.0)) + near);
    CHECK((uint32_t)(T0 + gNotes[0].atMs / 1000.0) - (uint32_t)(T0 + thirdMs / 1000.0) >= 4);

    // Polls 30 seconds apart, and a slow answer after the first of the two: the warning comes with the
    // second all the same.
    startClient(4000);
    gConfig.solarCharger.pollIntervalSec = 30;
    gWire.registers[0x1C] = rawVolts(11.5f);
    beginCharger();
    pollWhenDue();
    gWire.registers[0x08] = rawVolts(11.68f);
    asked();
    if (slow != NONE) {
      gWire.replyMsOf[(size_t)slow] = slow == STATE ? 1990 : 2500;
    }
    const uint32_t oneMs = pollWhenDue();
    CHECK(gNotes.empty());
    const uint32_t twoMs = pollWhenDue();
    CHECK(twoMs - oneMs >= 30000 && twoMs - oneMs < 30000 + TICK_MS);
    CHECK_NUM(gNotes.size(), 1);
    if (gNotes.size() == 1) {
      CHECK_TEXT(lessRun(gNotes[0].json), head + std::to_string((uint32_t)(T0 + twoMs / 1000.0)) + near);
    }
  }

  // A reading of the reader's start can come to the watch a while after it was taken: after a firmware
  // staging that failed it comes with the next pass, and a daily report can be written in between,
  // without it. An alarm of it has the time at which it came, which is after that report's: by the
  // reading's own the server would take the report for the newer word.
  startClient();
  beginCharger();
  nextPolls(2);
  gSolarManager.end();
  gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  const uint32_t readMs = gSolarManager.getData().lastReadMillis;
  hostMillis += 20000;
  const std::string report = block();
  CHECK(report.find("\"ls\":1,") != std::string::npos);
  const uint32_t passMs = hostMillis;
  CHECK(passMs - readMs == 20000);
  CHECK(!loopPass(hostMillis));
  CHECK_NUM(gNotes.size(), 1);
  CHECK_TEXT(lessRun(gNotes[0].json),
             head + std::to_string((uint32_t)(T0 + passMs / 1000.0)) + ",\"alert\":\"load_cut_near\",\"lvd\":11.5,\"bv\":12.5,\"se\":true}");
}

// publishNote() says whether the note is safe: with the Notecard, or else in the note buffer, and which
// of the two to one who asks. For a note that fits its own buffer, and for a longer one, which takes
// memory from the heap; with `sync` and without. A request that there was not the memory to make whole
// does not go out, and does not count against the Notecard. Whichever way a note comes to the note
// buffer, the buffer is asked to keep it before other notes where its sender asked for that (`keep`),
// and only there.
static void testWhetherANoteIsSafe() {
  for (size_t size : {20u, 3000u}) {
    for (int combination = 0; combination < FakeNotecard::ANSWERS * 16; ++combination) {
      const int answer = combination / 16;
      const bool available = (combination & 1) != 0, buffer = (combination & 2) != 0, sync = (combination & 4) != 0;
      const bool keep = (combination & 8) != 0;
      startClient();
      notecard.answer = (FakeNotecard::Answer)answer;
      gNotecardAvailable = available;
      gBufferTakesIt = buffer;
      JsonDocument doc;
      doc["text"] = std::string(size, 'x');
      const std::string json = jsonOf(doc);
      const bool taken = available && (answer == FakeNotecard::TAKES_IT || (answer == FakeNotecard::NO_SYNC && !sync));
      bool sent = !taken;
      CHECK(publishNote("alarm.qo", doc, sync, &sent, keep) == (taken || buffer) && sent == taken);
      CHECK_NUM(gNotes.size(), taken || buffer ? 1 : 0);
      if (!gNotes.empty()) {
        CHECK_TEXT(gNotes[0].json, json);
        CHECK(gNotes[0].buffered == !taken && gNotes[0].sync == sync && gNotes[0].file == "alarm.qo");
        CHECK(gNotes[0].kept == (keep && !taken));
      }
      const bool refused = available && (answer == FakeNotecard::AN_ERROR || answer == FakeNotecard::NO_ANSWER);
      CHECK_NUM(notecard.requests, taken || refused ? 1 : 0);
      CHECK_NUM(gFlushes, taken ? 1 : 0);
      CHECK_NUM(gNotecardFailureCount, refused || (available && answer == FakeNotecard::NO_REQUEST) ? 1 : 0);
    }
    // No memory for its buffer.
    startClient();
    gHeapIsEmpty = true;
    JsonDocument doc;
    doc["text"] = std::string(size, 'x');
    bool sent = size >= 2000;
    CHECK(publishNote("alarm.qo", doc, true, &sent) == (size < 2000) && sent == (size < 2000));
    CHECK_NUM(gNotes.size(), size < 2000 ? 1 : 0);
    // ... nor does it go to the note buffer, whose keeping was asked for.
    startClient();
    gHeapIsEmpty = true;
    gNotecardAvailable = false;
    CHECK(publishNote("alarm.qo", doc, true, nullptr, true) == (size < 2000));
    CHECK_NUM(gNotes.size(), size < 2000 ? 1 : 0);
    CHECK(gNotes.empty() || (gNotes[0].buffered && gNotes[0].kept));
    // A sender that does not say is not kept before others.
    startClient();
    gNotecardAvailable = false;
    CHECK(publishNote("alarm.qo", doc, true));
    CHECK(gNotes.size() == 1 && gNotes[0].buffered && !gNotes[0].kept);
  }
  // Notes that just fit its own buffer of 2048 characters, or just do not.
  for (size_t whole = 2045; whole <= 2050; ++whole) {
    startClient();
    JsonDocument doc;
    doc["text"] = "";
    doc["text"] = std::string(whole - (jsonOf(doc).size() - 1 + STAMPS.size()), 'x');
    const std::string json = jsonOf(doc);
    CHECK(publishNote("alarm.qo", doc, true));
    CHECK_NUM(measureJson(doc), whole);
    CHECK(gNotes.size() == 1 && gNotes[0].json == json);
  }
}

// An alarm that neither the Notecard nor the note buffer took is still owed: it goes out after a
// later poll, once. One of LOAD's says what is true by then. One of a fault that is over by then, by
// the controller's words of now and of the day, tells of it all the same.
static void testAlarmUntilItIsSafe() {
  for (int one = 0; one < 2 * FakeNotecard::ANSWERS; ++one) {
    const int answer = one / 2;
    const bool over = one % 2 != 0;
    for (uint8_t later : {LOAD_STATE_LVD_WARNING, LOAD_STATE_LVD}) {
      startClient();
      beginCharger();
      nextPolls(3);
      notecard.answer = (FakeNotecard::Answer)answer;
      gNotecardAvailable = answer != FakeNotecard::TAKES_IT;
      gBufferTakesIt = false;
      notecard.takesMs = 29000;
      gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
      gWire.registers[0x2F] = SS_ARRAY_FAULT_FETS_SHORTED;
      Watchdog::get_instance().longestMs = 0;
      nextPolls(6);
      CHECK(gNotes.empty() && gLog.empty());
      CHECK_NUM(gChargerWatch.owed(), charger::EVENT_NEAR);
      CHECK(!gKickOwed && Watchdog::get_instance().longestMs <= 29000);
      if (over) {
        gWire.registers[0x2F] = 0;
        nextPolls(charger::Rounds::GROUPS);
        CHECK_NUM(charger::conditionsOf(gChargerWatch.faultsNow(), true), 0);
      }
      gWire.registers[0x1A] = later;
      const bool buffer = answer != FakeNotecard::TAKES_IT;
      gBufferTakesIt = buffer;
      gNotecardAvailable = true;
      nextPolls(12);
      CHECK_NUM(gNotes.size(), 2);
      CHECK_NUM(gLog.size(), 2);
      if (gNotes.size() == 2) {
        CHECK(gNotes[0].json.find(later == LOAD_STATE_LVD ? "\"load_cut\"" : "\"load_cut_near\"") != std::string::npos);
        CHECK(gNotes[0].json.find(over ? "\"t\":1798001002," : "\"t\":1798000642,") != std::string::npos);  // of that poll, the tenth
        CHECK(gNotes[1].json.find("\"alert\":\"charger_fault\",\"flt\":[2,0,0],") != std::string::npos);
        CHECK(gNotes[1].json.find("\"t\":1798000462,") != std::string::npos);  // the seventh, which read its word
        CHECK(gNotes[0].buffered == buffer && gNotes[1].buffered == buffer);
        // The charger's alarms are told once, and count as told once the note buffer has them: they
        // ask it to keep them where readings that come later fill it.
        CHECK(gNotes[0].kept == buffer && gNotes[1].kept == buffer);
      }
    }
  }
}

// The server takes no note of a client that goes by its label, or files it as another client's: an
// alarm is owed until the client has its UID. Each try at it asks the Notecard for that, where there
// is one.
static void testAlarmWaitsForTheUid() {
  for (int one = 0; one < 6; ++one) {
    const int uidAnswer = FakeNotecard::HAS_NONE + one % 3;
    const char *label = one < 3 ? "Silas tank" : "dev:860000000000009";
    startClient();
    strcpy(gDeviceUID, label);
    gConfig.deviceUid[0] = '\0';
    notecard.uid = "dev:860000000000002";
    notecard.uidAnswer = (FakeNotecard::UidAnswer)uidAnswer;
    beginCharger();
    nextPolls(3);
    CHECK_NUM(notecard.lookUps, 0);  // nothing to send
    gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
    gWire.registers[0x2F] = SS_ARRAY_FAULT_FETS_SHORTED;  // read after the seventh poll
    nextPolls(5);
    CHECK_NUM(notecard.lookUps, 5);
    gNotecardAvailable = false;
    nextPolls(2);
    CHECK_NUM(notecard.lookUps, 5);
    CHECK(gNotes.empty() && gLog.empty() && notecard.tries == 0);
    CHECK_NUM(gChargerWatch.owed(), charger::EVENT_NEAR);
    CHECK(!lookUpDeviceUid());
    CHECK_TEXT(gDeviceUID, label);
    CHECK(gConfig.deviceUid[0] == '\0' && !gConfigDirty);
    notecard.lookUps = 5;
    gNotecardAvailable = true;
    notecard.uidAnswer = FakeNotecard::GIVES_UID;
    nextPolls(3);
    CHECK_NUM(notecard.lookUps, 6);
    CHECK_NUM(gNotes.size(), 2);
    CHECK_TEXT(lessRun(gNotes[0].json), "{\"c\":\"dev:860000000000002\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1798000702,\"alert\":\"load_cut_near\","
                               "\"lvd\":11.5,\"bv\":12.5,\"se\":true}");
    CHECK(gNotes[1].json.find("{\"c\":\"dev:860000000000002\",") == 0 && gNotes[1].json.find("\"charger_fault\"") != std::string::npos);
    CHECK_TEXT(gDeviceUID, "dev:860000000000002");
    CHECK_TEXT(gConfig.deviceUid, "dev:860000000000002");
    CHECK(gConfigDirty);
  }
  // A UID that is known, from this start or an earlier one, is not asked for again.
  startClient();
  notecard.uidAnswer = FakeNotecard::NO_UID_ANSWER;
  gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
  beginCharger();
  CHECK_NUM(gNotes.size(), 1);
  CHECK_NUM(notecard.lookUps, 0);
  CHECK(!lookUpDeviceUid());  // which says so
  CHECK_TEXT(gDeviceUID, UID);
  // The settings are saved for a UID that they do not have.
  for (const char *stored : {"", "dev:860000000000001", "dev:860000000000003", "Silas tank"}) {
    startClient();
    gDeviceUID[0] = '\0';
    strcpy(gConfig.deviceUid, stored);
    CHECK(lookUpDeviceUid() && haveDeviceUid());
    CHECK_TEXT(gDeviceUID, UID);
    CHECK_TEXT(gConfig.deviceUid, UID);
    CHECK(gConfigDirty == (strcmp(stored, UID) != 0));
  }
  // The settings keep 31 characters of one. It is known by them in this start, and in the next.
  startClient();
  gDeviceUID[0] = gConfig.deviceUid[0] = '\0';
  notecard.uid = "dev:860000000000001-longer-than-any";
  CHECK(!haveDeviceUid());
  CHECK(lookUpDeviceUid() && haveDeviceUid());
  CHECK_TEXT(gDeviceUID, notecard.uid);
  CHECK_TEXT(gConfig.deviceUid, notecard.uid.substr(0, 31));
  strcpy(gDeviceUID, gConfig.deviceUid);
  CHECK(haveDeviceUid());
  // What stands in for one until then, whatever it looks like.
  for (const char *label : {"", "Silas", "dev:860000000000001"}) {
    startClient();
    gConfig.deviceUid[0] = '\0';
    strcpy(gDeviceUID, label);
    CHECK(!haveDeviceUid());
  }
}

// One that goes out late has the time and the voltages of the last poll that showed what it says, so
// that the server does not take it for news: where LOAD's registers are silent by then, or the line is
// down, that is the one that raised it.
static void testLateAlarmKeepsItsTime() {
  enum { LOAD_IS_SILENT, LINE_IS_DOWN, SEEN_AGAIN };
  const std::string head = "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":";
  for (int then : {LOAD_IS_SILENT, LINE_IS_DOWN, SEEN_AGAIN}) {
    startClient();
    gClockAtStart = 0.0;  // the clock is set only before the last poll
    beginCharger();
    nextPolls(3);
    gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
    gWire.registers[0x1C] = rawVolts(11.5f);
    gWire.registers[0x08] = rawVolts(11.9f);
    gNotecardAvailable = gBufferTakesIt = false;
    nextPoll();
    if (then == LOAD_IS_SILENT) {
      gWire.silent = {0x1A, 0x1C};
    } else if (then == LINE_IS_DOWN) {
      gWire.replyMs = SunSaverWire::NEVER;
    }
    gWire.registers[0x08] = rawVolts(12.1f);
    gWire.registers[0x1C] = rawVolts(11.4f);
    nextPolls(5);
    CHECK(gNotes.empty());
    gNotecardAvailable = true;
    gClockAtStart = T0;
    nextPoll();
    CHECK_NUM(gNotes.size(), 1);
    CHECK_TEXT(lessRun(gNotes[0].json), head + (then == SEEN_AGAIN ? "1798000642,\"alert\":\"load_cut_near\",\"lvd\":11.4,\"bv\":12.1,\"se\":true}"
                                                          : "1798000282,\"alert\":\"load_cut_near\",\"lvd\":11.5,\"bv\":11.9,\"se\":true}"));
  }
  // A fault: its register comes round again six polls later.
  startClient();
  beginCharger();
  nextPolls(5);
  gWire.registers[0x12] = SS_ARRAY_FAULT_ARRAY_HVD;
  gWire.registers[0x08] = rawVolts(12.9f);
  gNotecardAvailable = gBufferTakesIt = false;
  nextPoll();
  gWire.registers[0x08] = rawVolts(13.4f);
  nextPolls(3);
  CHECK(gNotes.empty());
  gNotecardAvailable = true;
  nextPoll();
  CHECK_NUM(gNotes.size(), 1);
  CHECK_TEXT(lessRun(gNotes[0].json), head + "1798000402,\"alert\":\"charger_fault\",\"flt\":[16,0,0],\"bv\":12.9,\"se\":true}");
}

// Without memory for the whole note none goes out, and it is sent after a later poll.
static void testNoteWithoutMemory() {
  long needed = 0;
  for (long left = 0; left < 40; ++left) {
    startClient();
    beginCharger();
    nextPolls(3);
    gWire.registers[0x1A] = LOAD_STATE_LVD_WARNING;
    heapLeft(left);
    nextPoll();
    const bool failed = gAlloc.failed > 0;
    heapLeft(-1);
    if (!failed) {
      needed = left;
      CHECK_NUM(gNotes.size(), 1);
      break;
    }
    CHECK(gNotes.empty() && gLog.empty());
    CHECK_NUM(gChargerWatch.owed(), charger::EVENT_NEAR);
    nextPoll();
    CHECK_NUM(gNotes.size(), 1);
    CHECK_TEXT(lessRun(gNotes[0].json), "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1798000342,\"alert\":\"load_cut_near\","
                               "\"lvd\":11.5,\"bv\":12.5,\"se\":true}");
  }
  CHECK(needed > 0);
}

// ---------------------------------------------------------------------------------------------
// The sketch's loop()
// ---------------------------------------------------------------------------------------------

// A whole pass of loop(), as far as the charger and the power state go: testLoop() holds this against
// the sketch. Returns the sleep at its end.
static uint32_t wholePass() {
  loopPass(millis());
  updatePowerState();
  const uint32_t sleepMs = (uint32_t)loopSleepMs();
  hostMillis += sleepMs;
  return sleepMs;
}
static const uint32_t STATE_SLEEP_MS[] = {100, 5000, 30000, 300000};
static const float STATE_VOLTS[] = {12.60f, 12.05f, 11.90f, 11.40f};  // at which the state stays as it is

static void startInState(uint8_t state) {
  startClient();
  // Far from LOAD's cut-off at all of them: no alarm of it.
  gWire.registers[0x1C] = rawVolts(10.8f);
  gWire.registers[0x08] = rawVolts(STATE_VOLTS[state]);
  gConfig.solarOnlyConfig.batteryFailureFallback = true;
  gConfig.solarOnlyConfig.batteryFailureThreshold = 10;
  gPowerState = (PowerState)state;
  gPowerStateDebounce = gSolarOnlyBatFailCount = 0;
  gPowerStateLastRead[0] = gPowerStateLastRead[1] = 0;
  gSolarOnlyBatteryFailed = false;
  gStates.clear();
  beginCharger();
}

// The client sleeps for up to 5 minutes at the end of a pass, and the poll of the charger is made in
// a pass. One whose try got no answer goes on SOLAR_LATE_REPLY_MS later all the same.
static void testSleepWhileAPollGoesOn() {
  for (uint8_t state = POWER_STATE_NORMAL; state <= POWER_STATE_CRITICAL_HIBERNATE; ++state) {
    const uint32_t stateMs = STATE_SLEEP_MS[state];
    CHECK_NUM(getPowerStateSleepMs((PowerState)state), stateMs);
    for (int lost = 0; lost <= 3; ++lost) {
      startInState(state);
      // The passes before the poll that loses its first requests, each with the state's own sleep.
      nextPolls(3);
      asked();
      for (int i = 0; i < lost; ++i) {
        gWire.replyMsOf[(size_t)i] = SunSaverWire::NEVER;
      }
      while (gWire.requests.empty()) {
        const uint32_t startMs = hostMillis;
        const uint32_t sleepMs = wholePass();
        CHECK_NUM(sleepMs, gWire.requests.empty() || lost == 0 ? stateMs : std::min(stateMs, (uint32_t)SOLAR_LATE_REPLY_MS));
        CHECK(hostMillis - startMs >= sleepMs);
      }
      const uint32_t startMs = gWire.requests[0].atMs;
      while (gSolarManager.pollUnderWay()) {
        wholePass();
      }
      // "08", then "04:08" (which is lost, or refused) and "08" again.
      CHECK_NUM(std::count_if(gWire.requests.begin(), gWire.requests.end(), [](const SunSaverWire::Request &r) { return r.address == 0x08; }),
                lost == 0 ? 1 : 3);
      CHECK(gSolarManager.lastPollClean() == (lost < 3));
      // Three tries at the most, with one time-out and one wait after each, and what is read at last.
      CHECK(gWire.requests.back().atMs - startMs < std::min(lost, 2) * (1000 + SOLAR_LATE_REPLY_MS + TICK_MS) + 1500);
      asked();
      CHECK_NUM(wholePass(), stateMs);
      CHECK_NUM(gPowerState, state);
      CHECK(gStates.empty() && gNotes.empty());
    }
  }

  // With the charger switched off in the settings in the middle of a poll, nothing goes on.
  startInState(POWER_STATE_CRITICAL_HIBERNATE);
  gWire.replyMs = SunSaverWire::NEVER;
  hostMillis += POLL_MS;
  CHECK_NUM(wholePass(), SOLAR_LATE_REPLY_MS);
  gConfig.solarCharger.enabled = false;
  gSolarManager.setConfig(gConfig.solarCharger);
  CHECK_NUM(loopSleepMs(), 300000);
}

// updatePowerState() counts the passes in CRITICAL_HIBERNATE, which stand for time. The short ones,
// while a poll goes on, are not counted: by them a battery would be taken for failed in a part of
// the time. (The readings that ask for another state are counted one by one:
// testReadingsAreCountedNotPasses().)
static void testShortPassesAreNotCounted() {
  // The battery stays critical, and every poll loses its first try: ten passes of 5 minutes.
  for (bool lossy : {false, true}) {
    startInState(POWER_STATE_CRITICAL_HIBERNATE);
    hostMillis += POLL_MS;
    const uint32_t startMs = hostMillis;
    int passes = 0, whole = 0;
    while (gNotes.empty() && passes < 100) {
      asked();
      if (lossy && !gSolarManager.pollUnderWay()) {
        gWire.replyMsOf[0] = SunSaverWire::NEVER;
      }
      const uint8_t before = gSolarOnlyBatFailCount;
      const bool full = wholePass() == 300000;
      CHECK_NUM(gSolarOnlyBatFailCount - before, full ? 1 : 0);
      whole += full ? 1 : 0;
      ++passes;
    }
    CHECK_NUM(whole, 10);
    CHECK_NUM(passes, lossy ? 20 : 10);
    CHECK(hostMillis - startMs >= 10 * 300000u && hostMillis - startMs < 10 * 310000u);
    CHECK_NUM(gNotes.size(), 1);
    CHECK(gNotes[0].json.find("\"y\":\"battery_failure\"") != std::string::npos);
    CHECK(gNotes[0].json.find("\"failCount\":10,") != std::string::npos);
  }

  // It recovers: seen seconds after a poll's first try got no answer, and believed after three
  // readings, which are three passes of the state's own length there, as ever.
  for (int lost = 0; lost < 3; ++lost) {
    startInState(POWER_STATE_CRITICAL_HIBERNATE);
    hostMillis += POLL_MS;
    wholePass();
    asked();
    gWire.registers[0x08] = rawVolts(12.8f);
    for (int i = 0; i < lost; ++i) {
      gWire.replyMsOf[(size_t)i] = SunSaverWire::NEVER;
    }
    const uint32_t startMs = hostMillis;
    while (gSolarManager.getData().batteryVoltage < 12.0f && hostMillis - startMs < 3000000) {
      CHECK_NUM(gPowerStateDebounce, 0);
      loopPass(millis());
      if (gSolarManager.pollUnderWay()) {
        updatePowerState();
        hostMillis += (uint32_t)loopSleepMs();
      }
    }
    CHECK(hostMillis - startMs < (uint32_t)lost * 7000 + 2000);
    updatePowerState();
    CHECK_NUM(gPowerStateDebounce, 1);
    hostMillis += (uint32_t)loopSleepMs();
    wholePass();
    CHECK_NUM(gPowerStateDebounce, 2);
    CHECK(gStates.empty());
    wholePass();
    CHECK_TEXT(gStates, "2");
    CHECK_NUM(gPowerState, POWER_STATE_LOW_POWER);
  }

  // On a poor line, by chance: a pass is counted where it sleeps for the state's time, and only then.
  uint32_t seed = 11;
  const auto below = [&seed](uint32_t n) {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 8) % n;
  };
  unsigned long shorts = 0, fulls = 0;
  for (int run = 0; run < 300; ++run) {
    const uint8_t state = run % 2 == 0 ? POWER_STATE_CRITICAL_HIBERNATE : POWER_STATE_LOW_POWER;
    startInState(state);
    gConfig.solarOnlyConfig.batteryFailureThreshold = 255;
    for (int pass = 0; pass < 200; ++pass) {
      asked();
      for (size_t i = 0; i < 12; ++i) {
        if (below(12) == 0) {
          gWire.replyMsOf[i] = SunSaverWire::NEVER;
        }
      }
      const uint8_t before = gSolarOnlyBatFailCount;
      const bool goesOn = gSolarManager.pollUnderWay();
      const uint32_t sleepMs = wholePass();
      if (!gSolarManager.isCommunicationOk()) {
        break;  // five polls in a row failed: there is no voltage to go by any more
      }
      const bool full = sleepMs == STATE_SLEEP_MS[state];
      CHECK(full || sleepMs == SOLAR_LATE_REPLY_MS);
      CHECK(full == !gSolarManager.pollUnderWay());
      CHECK(!goesOn || !gWire.requests.empty());  // a short sleep is long enough for the next try
      CHECK_NUM((uint8_t)(gSolarOnlyBatFailCount - before), state == POWER_STATE_CRITICAL_HIBERNATE && full ? 1 : 0);
      shorts += full ? 0 : 1;
      fulls += full ? 1 : 0;
    }
    CHECK(!gSolarManager.isCommunicationOk() || gPowerState == state);
  }
  CHECK(shorts > 5000 && fulls > 20000);
  if (shorts <= 5000 || fulls <= 20000) {
    printf("sleeps: %lu short, %lu full\n", shorts, fulls);
  }
}

// Whole passes of loop() until the charger was read `count` times more. Before each pass the state
// is the one that the client started in, and the server was told nothing. Returns the passes.
static int passesUntilRead(int count, uint8_t state) {
  uint32_t lastRead = gSolarManager.getData().lastReadMillis;
  int passes = 0;
  for (int readings = 0; readings < count && passes < 200000; ++passes) {
    CHECK_NUM(gPowerState, state);
    CHECK(gStates.empty());
    wholePass();
    if (gSolarManager.getData().lastReadMillis != lastRead) {
      lastRead = gSolarManager.getData().lastReadMillis;
      ++readings;
    }
  }
  return passes;
}

// The power state goes by the charger's readings, one a poll, and not by the passes of loop() that
// look at one. Up to v2.6.0 the passes were counted: in NORMAL a single reading below a limit had
// the client in CRITICAL_HIBERNATE a third of a second later (H-10).
static void testReadingsAreCountedNotPasses() {
  for (uint8_t state : {POWER_STATE_NORMAL, POWER_STATE_ECO, POWER_STATE_LOW_POWER}) {
    const int passesAPoll = (int)(POLL_MS / STATE_SLEEP_MS[state]);  // 600, 12 and 2

    // The battery reads below the last limit from now on: the third reading changes the state.
    startInState(state);
    gWire.registers[0x08] = rawVolts(11.30f);
    const uint32_t startMs = hostMillis;
    int passes = passesUntilRead(2, state);
    CHECK_NUM(gPowerState, state);
    CHECK_NUM(gPowerStateDebounce, 2);
    CHECK(gStates.empty());
    passes += passesUntilRead(1, state);
    CHECK_NUM(gPowerState, POWER_STATE_CRITICAL_HIBERNATE);
    CHECK_TEXT(gStates, "3");
    // Two poll intervals at the least, with all their passes (the first polls after a start take
    // long: the charger's log is read with them).
    CHECK(passes > 2 * passesAPoll && passes <= 3 * passesAPoll + 3);
    CHECK(hostMillis - startMs > 2 * POLL_MS);

    // One reading below it among good ones, however often loop() looks at it, changes nothing.
    startInState(state);
    for (int round = 0; round < 3; ++round) {
      gWire.registers[0x08] = rawVolts(11.30f);
      passes = passesUntilRead(1, state);
      CHECK_NUM(gPowerStateDebounce, 1);
      gWire.registers[0x08] = rawVolts(STATE_VOLTS[state]);
      // The passes up to the next poll all see the low reading.
      const uint32_t lowRead = gSolarManager.getData().lastReadMillis;
      int looks = 0;
      while (hostMillis + STATE_SLEEP_MS[state] - lowRead < POLL_MS - 1000) {
        wholePass();
        ++looks;
        CHECK_NUM(gSolarManager.getData().lastReadMillis, lowRead);
        CHECK_NUM(gPowerStateDebounce, 1);
        CHECK_NUM(gPowerState, state);
      }
      CHECK(looks >= passesAPoll * 9 / 10 - 2);  // 585 in NORMAL, 10 in ECO
      passesUntilRead(1, state);
      CHECK_NUM(gPowerStateDebounce, 0);
      passesUntilRead(2, state);
    }
    CHECK_NUM(gPowerState, state);
    CHECK(gStates.empty());
  }

  // The charger answers no more after one low reading. That reading stays the battery's voltage
  // until five polls in a row have failed, and is one reading for all that time. Then there is no
  // voltage to go by: the client is in NORMAL, and says so where it was in another state.
  for (uint8_t state : {POWER_STATE_NORMAL, POWER_STATE_ECO, POWER_STATE_LOW_POWER, POWER_STATE_CRITICAL_HIBERNATE}) {
    startInState(state);
    const bool asleep = state == POWER_STATE_CRITICAL_HIBERNATE;
    gWire.registers[0x08] = rawVolts(asleep ? 12.80f : 11.30f);
    passesUntilRead(1, state);
    CHECK_NUM(gPowerStateDebounce, 1);
    gWire.replyMs = SunSaverWire::NEVER;
    const uint32_t startMs = hostMillis;
    int passes = 0;
    for (; gSolarManager.isCommunicationOk() && passes < 200000; ++passes) {
      CHECK_NUM(gPowerState, state);
      CHECK_NUM(gPowerStateDebounce, 1);
      CHECK(gStates.empty());
      wholePass();
    }
    CHECK(hostMillis - startMs > 4 * POLL_MS);
    CHECK(passes >= 5);
    // The pass that ends the fifth failed poll may be a short one in LOW_POWER and
    // CRITICAL_HIBERNATE; the first whole pass after it has the client in NORMAL.
    for (int i = 0; i < 3 && gPowerState != POWER_STATE_NORMAL; ++i) {
      wholePass();
    }
    CHECK_NUM(gPowerState, POWER_STATE_NORMAL);
    CHECK_NUM(gPowerStateDebounce, 0);
    CHECK_TEXT(gStates, state == POWER_STATE_NORMAL ? "" : "0");
    for (int i = 0; i < 50; ++i) {
      wholePass();
    }
    CHECK_TEXT(gStates, state == POWER_STATE_NORMAL ? "" : "0");
  }
}

// ---------------------------------------------------------------------------------------------
// The charger's own log of its days (TankAlarm_ChargerLog.h)
// ---------------------------------------------------------------------------------------------

// A record of the log, with words of its own beside its hours.
static void writeRecord(uint8_t place, uint32_t hours, uint16_t seed = 0) {
  const uint16_t first = (uint16_t)(0x8000 + place * 16);
  for (uint16_t i = 0; i < 16; ++i) {
    gWire.registers[(uint16_t)(first + i)] = (uint16_t)(0x0101 * (i + 1) + seed + place);
  }
  gWire.registers[first] = (uint16_t)hours;
  gWire.registers[(uint16_t)(first + 1)] = (uint16_t)(((hours >> 16) & 0xFFu) | 0x0100);
}
static void setHours(uint32_t hours) {
  gWire.registers[0x21] = (uint16_t)(hours >> 16);
  gWire.registers[0x22] = (uint16_t)hours;
}
// A client whose charger has a log of so many days, the newest of 5 hours ago.
static void startClientWithLog(uint8_t days, uint32_t timeoutMs = 1000) {
  startClient(timeoutMs);
  gChargerLog.on = true;
  for (uint16_t address = 0x8000; address < 0x8200; ++address) {
    gWire.registers[address] = 0;
  }
  for (uint8_t place = 0; place < days; ++place) {
    writeRecord(place, 20000u + 24u * place);
  }
  setHours(20000u + 24u * days - 19u);
}
static uint32_t runSeconds() { return hostMillis / 1000; }
// The note of the log that the client has just made, of some of the records that it holds. `before`: the time of
// the note that it names as the one before it, 0: it names none. `later`: by how many seconds its own time is later
// than the clock's, as others were made in the same second.
static std::string logNote(uint32_t places, uint32_t before = 0, uint32_t later = 0) {
  JsonDocument log;
  const uint32_t at = (uint32_t)currentEpoch() + later;
  gChargerLog.write(log.to<JsonObject>(), places, runSeconds());
  if (before != 0) {
    CHECK(log["prev"] == at);  // the next one would name this one
    log["prev"] = before;
  } else {
    log.remove("prev");
  }
  return "{\"c\":\"" + std::string(UID) + "\",\"s\":\"Silas\",\"y\":\"chglog\",\"t\":" + std::to_string(at) +
         ",\"p\":8,\"m\":true,\"log\":" + jsonOf(log) + "}";
}
static uint32_t timeOf(const Note &note) {
  JsonDocument doc;
  CHECK(deserializeJson(doc, note.json) == DeserializationError::Ok);
  return doc["t"].as<uint32_t>();
}
// The polls until the pass through the log that is on, or that comes next, has ended.
static int pollsToTheEnd() {
  int polls = 0;
  for (bool begun = false; polls < 1000; ++polls) {
    asked();
    nextPoll();
    bool any = false;
    for (const SunSaverWire::Request &r : gWire.requests) {
      any = any || r.address >= 0x8000;
    }
    begun = begun || any;
    if (begun && !gWire.requests.empty() && gWire.requests.back().address == 0x21) {
      ++polls;
      break;
    }
  }
  asked();
  return polls;
}

// Sixteen registers of the log at the most, after all else that follows a poll, and only then.
static void testLogIsReadLast() {
  startClientWithLog(32);
  const auto ofLog = [](int first, int count) {
    std::string text;
    for (int i = 0; i < count; ++i) {
      char one[8];
      snprintf(one, sizeof(one), " %04X", 0x8000 + first + i);
      text += one;
    }
    return text;
  };
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  noteChargerStartRead();
  CHECK_TEXT(asked(), POLL + " " + after(0) + ofLog(0, 16));
  nextPoll();  // two words of the record again, and the next record
  CHECK_TEXT(asked(), POLL + " " + after(1) + ofLog(0, 2) + ofLog(16, 14));
  // Not after a poll that failed, ...
  gWire.replyMsOf[1] = gWire.replyMsOf[3] = gWire.replyMsOf[5] = SunSaverWire::NEVER;
  nextPoll();
  CHECK(!gSolarManager.getData().lastPollOk);
  CHECK_TEXT(asked(), "08 09 04:08 08 08 09");
  // (Three requests in a row that followed an answer went without one, so the line rests longer
  // now, and fewer registers would be asked for after a poll: testTheLinesRest(). This charger gets
  // the rest back that the reader is built with.)
  CHECK_NUM(gSolarManager.getRequestGapMs(), SOLAR_REQUEST_GAP_MS * SOLAR_REQUEST_GAP_GROWTH);
  sSolarGapMs = SOLAR_REQUEST_GAP_MS;
  // ... nor after a request beside the poll that got no answer.
  for (size_t lost = 4; lost < 9; ++lost) {
    gWire.replyMsOf[lost] = SunSaverWire::NEVER;
    nextPoll();
    CHECK_NUM(gWire.requests.size(), lost + 1);
    CHECK(asked().find(" 80") == std::string::npos);
  }
  nextPoll();
  CHECK(asked().find(ofLog(30, 2) + ofLog(16, 2) + ofLog(32, 12)) != std::string::npos);

  // A charger that takes long for each answer has the log's reads end with the others', once they have
  // taken two seconds together. It gets there all the same.
  startClientWithLog(2);
  beginCharger();
  gWire.replyMs = 230;
  nextPoll();
  const std::string slow = asked();
  CHECK(slow.find(ofLog(0, 2) + ofLog(16, 1)) != std::string::npos && slow.find("8011") == std::string::npos);
  CHECK(pollsToTheEnd() < 60);
  CHECK(gChargerLog.whole());

  // An alarm that comes of the reads before them goes out first.
  startClientWithLog(32);
  beginCharger();
  nextPolls(5);
  asked();
  notecard.takesMs = 29000;
  gWire.registers[0x12] = SS_ARRAY_FAULT_OVERCURRENT;
  nextPoll();
  CHECK_NUM(gNotes.size(), 1);
  CHECK_TEXT(gNotes[0].file, ALARM_FILE);
  CHECK_NUM(gNotes[0].requests, 4 + 2 + 4);
  CHECK_NUM(gWire.requests.size(), 4 + 2 + 4 + 16);
  CHECK_NUM(gWire.requests[10].address & 0xFE00, 0x8000);
}

// All of the log once after a start, when the first pass through it is over, without a sync. Then what
// is new goes with the daily report, and nothing where there is nothing new.
static void testLogAfterAStartAndWithTheReport() {
  startClientWithLog(32);
  beginCharger();
  int polls = 0;
  for (; polls < 100 && gNotes.empty(); ++polls) {
    CHECK(!gChargerLog.whole());
    sendChargerLogNews(true);  // a report before that has none of it
    CHECK(gNotes.empty());
    nextPoll();
  }
  CHECK_NUM(polls, 36);  // and the start's own reading: 37 times
  CHECK_NUM(gNotes.size(), 1);
  CHECK_TEXT(gNotes[0].file, DAILY_FILE);
  CHECK(!gNotes[0].sync && !gNotes[0].buffered && !gNotes[0].kept);
  CHECK_NUM(gNotes[0].atMs, hostMillis);
  CHECK_TEXT(gNotes[0].json, logNote(0xFFFFFFFFul));
  CHECK(gNotes[0].json.find("\"log\":{\"h\":20749,\"ago\":0,\"all\":1,\"n\":4294967295,\"b\":[\"") != std::string::npos);
  CHECK_TEXT(gLog.back(), "Charger log: 32 of the 32 records read were sent");
  CHECK_NUM(gChargerLog.unsent(), 0);
  CHECK(!gKickOwed);  // the watchdog was kicked once the note had gone
  // The passes after it bring nothing new.
  nextPolls(60 * 7);
  CHECK(gWire.requests.size() > 60 * 7 * 10);
  sendChargerLogNews(true);
  CHECK_NUM(gNotes.size(), 1);

  // A new day in the place of the oldest, and the last figures of the day before.
  writeRecord(0, 20768);
  gWire.registers[0x8000 + 31 * 16 + 5] = 0x0777;
  setHours(20770);
  pollsToTheEnd();
  CHECK_NUM(gNotes.size(), 1);  // nothing goes out by itself any more
  CHECK_NUM(gChargerLog.unsent(), 0x80000001ul);
  hostMillis += 125000;
  sendChargerLogNews(true);
  CHECK_NUM(gNotes.size(), 2);
  CHECK_TEXT(gNotes[1].file, DAILY_FILE);
  CHECK(!gNotes[1].sync);  // the report asks for it
  CHECK_TEXT(gNotes[1].json, logNote(0x80000001ul, timeOf(gNotes[0])));
  CHECK(gNotes[1].json.find("\"log\":{\"h\":20770,\"ago\":125,\"prev\":" + std::to_string(timeOf(gNotes[0])) +
                            ",\"n\":2147483649,\"b\":[\"") != std::string::npos);
  CHECK_TEXT(gLog.back(), "Charger log: 2 of the 32 records read were sent");
  sendChargerLogNews(true);
  CHECK_NUM(gNotes.size(), 2);
  // And the next day. Each such note names the one before it, not a try that came to nothing.
  writeRecord(1, 20792);
  setHours(20794);
  pollsToTheEnd();
  notecard.answer = FakeNotecard::AN_ERROR;
  gBufferTakesIt = false;
  sendChargerLogNews(true);
  CHECK_NUM(gNotes.size(), 2);
  notecard.answer = FakeNotecard::TAKES_IT;
  hostMillis += 60000;
  sendChargerLogNews(true);
  CHECK_NUM(gNotes.size(), 3);
  CHECK(timeOf(gNotes[1]) > timeOf(gNotes[0]) && timeOf(gNotes[2]) > timeOf(gNotes[1]));
  CHECK_TEXT(gNotes[2].json, logNote(2, timeOf(gNotes[1])));
  // By the time that is in it, also where the Notecard takes a while to take it.
  notecard.takesMs = 5000;
  for (uint8_t place = 2; place < 4; ++place) {
    writeRecord(place, 20768u + 24u * place);
    setHours(20770u + 24u * place);
    pollsToTheEnd();
    const uint32_t before = timeOf(gNotes.back()), now = (uint32_t)currentEpoch();
    sendChargerLogNews(true);
    CHECK_NUM(gNotes.size(), place + 2);
    CHECK(timeOf(gNotes.back()) == now && (uint32_t)currentEpoch() >= now + 5);
    CHECK(gNotes.back().json.find(",\"prev\":" + std::to_string(before) + ",\"n\":" + std::to_string(1u << place) + ",") != std::string::npos);
  }

  // An empty log goes too, once: that there is nothing in it.
  startClientWithLog(0);
  beginCharger();
  pollsToTheEnd();
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gNotes[0].json.find("\"all\":1,\"n\":0,\"b\":[]}") != std::string::npos);
  sendChargerLogNews(true);
  nextPolls(200);
  CHECK_NUM(gNotes.size(), 1);

  // A charger that gives no log has nothing to send.
  startClient();
  gChargerLog.on = true;
  beginCharger();
  nextPolls(400);
  sendChargerLogNews(true);
  CHECK(gChargerLog.passed() && !gChargerLog.whole() && gNotes.empty() && gLog.empty());
}

// Records that are gone, because somebody cleared the log: what is left of it goes when the pass that found it is
// over, as all that there is, also where that is nothing.
static void testLogThatWasCleared() {
  for (const uint8_t left : {3, 0}) {
    const auto clear = [left] {
      startClientWithLog(8);
      beginCharger();
      pollsToTheEnd();
      CHECK_NUM(gNotes.size(), 1);
      CHECK_TEXT(gNotes[0].json, logNote(0xFF));
      for (uint16_t address = 0x8000 + left * 16; address < 0x8000 + 8 * 16; ++address) {
        gWire.registers[address] = 0;
      }
    };
    const char *const text = left == 0 ? "\"all\":1,\"n\":0,\"b\":[]}" : "\"all\":1,\"n\":7,\"b\":[\"";
    clear();
    pollsToTheEnd();
    CHECK_NUM(gNotes.size(), 2);
    if (gNotes.size() != 2) {
      return;  // what follows is of that note
    }
    CHECK_TEXT(gNotes[1].file, DAILY_FILE);
    CHECK_TEXT(gNotes[1].json, logNote((1u << left) - 1u));
    CHECK(gNotes[1].json.find(text) != std::string::npos && !gNotes[1].sync);
    // Once.
    sendChargerLogNews(true);
    pollsToTheEnd();
    CHECK_NUM(gNotes.size(), 2);
    // Where the client hibernates then, or the note is not safe, it goes with the next report.
    for (const bool hibernates : {true, false}) {
      clear();
      gPowerState = hibernates ? POWER_STATE_CRITICAL_HIBERNATE : POWER_STATE_NORMAL;
      notecard.answer = hibernates ? FakeNotecard::TAKES_IT : FakeNotecard::AN_ERROR;
      gBufferTakesIt = false;
      pollsToTheEnd();
      CHECK_NUM(gNotes.size(), 1);
      gPowerState = POWER_STATE_NORMAL;
      notecard.answer = FakeNotecard::TAKES_IT;
      sendChargerLogNews(true);
      CHECK_NUM(gNotes.size(), 2);
      if (gNotes.size() != 2) {
        return;
      }
      CHECK(gNotes[1].json.find(text) != std::string::npos);
      sendChargerLogNews(true);
      CHECK_NUM(gNotes.size(), 2);
    }
  }
}

// A charger that empties the place after the one that it writes, as the one at the Silas site was seen to do,
// here after every second one: its oldest day goes a day before its place is written again. That is no cleared
// log. Nothing goes out when the pass that finds it is over, and the day's record goes with the daily report,
// alone.
static void testLogWhoseOldestGaveWay() {
  const auto empty = [](uint8_t place, uint16_t word) {
    for (uint16_t i = 0; i < 16; ++i) {
      gWire.registers[(uint16_t)(0x8000 + place * 16 + i)] = word;
    }
  };
  for (const uint16_t word : {0x0000, 0xFFFF}) {
    startClientWithLog(32);  // the newest at place 31, the oldest at 0
    beginCharger();
    pollsToTheEnd();
    CHECK_NUM(gNotes.size(), 1);
    if (gNotes.size() != 1) {
      return;  // what follows goes by that note
    }
    CHECK_TEXT(gNotes[0].json, logNote(0xFFFFFFFFul));
    size_t notes = 1;
    uint32_t hours = 20000u + 24u * 31u;
    for (uint8_t place = 0; place < 6; ++place) {
      // Dusk: the day's record, and after every second one the place after it is empty.
      const bool empties = place % 2 == 0;
      hours += 24;
      writeRecord(place, hours);
      if (empties) {
        empty((uint8_t)(place + 1), word);
      }
      setHours(hours + 2);
      pollsToTheEnd();
      const uint32_t held = empties ? ~(2ul << place) : 0xFFFFFFFFul;
      CHECK_NUM(gChargerLog.held(), held);
      CHECK_NUM(gChargerLog.unsent(), 1ul << place);
      CHECK(!gChargerLog.wholeOwed());
      // Nothing by itself, at that pass or at the next ones of the night.
      nextPolls(60 * 7);
      CHECK_NUM(gNotes.size(), notes);
      CHECK(!gChargerLog.wholeOwed());
      sendChargerLogNews(true);
      CHECK_NUM(gNotes.size(), notes + 1);
      if (gNotes.size() != notes + 1) {
        return;  // what follows is of that note
      }
      ++notes;
      CHECK(!gNotes.back().sync);
      CHECK_TEXT(gNotes.back().json, logNote(1ul << place, timeOf(gNotes[notes - 2])));
      CHECK(gNotes.back().json.find("\"all\"") == std::string::npos);
      CHECK(gNotes.back().json.find(",\"n\":" + std::to_string(1u << place) + ",\"b\":[\"") != std::string::npos);
      CHECK_TEXT(gLog.back(), empties ? "Charger log: 1 of the 31 records read were sent"
                                      : "Charger log: 1 of the 32 records read were sent");
      sendChargerLogNews(true);
      CHECK_NUM(gNotes.size(), notes);
    }
    // Two places that are empty at once are another matter, also the oldest two, after the newest: all that
    // is left goes when the pass is over.
    empty(6, word);
    empty(7, word);
    pollsToTheEnd();
    CHECK_NUM(gNotes.size(), notes + 1);
    CHECK_TEXT(gNotes.back().json, logNote(0xFFFFFF3Ful));
    CHECK(gNotes.back().json.find("\"all\":1,\"n\":4294967103,\"b\":[\"") != std::string::npos && !gNotes.back().sync);
    CHECK_TEXT(gLog.back(), "Charger log: 30 of the 30 records read were sent");
  }
}

// Another charger in this one's place while the client runs on, of which nobody tells it: one that has run for
// more hours, with its newest record before an empty place. By their hours alone the record that the client held
// from that place would be an oldest one that gave way. But every record is another one: all of the log goes when
// the pass that reads it is over, although a daily report's note went out while that pass was under way, with the
// first of the records. Without it the server would keep the first charger's record from that place.
static void testLogOfAnotherCharger() {
  startClientWithLog(32);
  beginCharger();
  pollsToTheEnd();
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() != 1) {
    return;  // what follows goes by that note
  }
  for (uint8_t place = 0; place < 32; ++place) {
    if (place != 9) {
      writeRecord(place, 90000u + 24u * ((place + 22u) % 32u), 7);  // the oldest at place 10, the newest at 8
    } else {
      for (uint16_t i = 0; i < 16; ++i) {
        gWire.registers[(uint16_t)(0x8000 + place * 16 + i)] = 0;
      }
    }
  }
  setHours(90000u + 24u * 30u + 3u);
  // The next pass up to its first records, then the daily report.
  int polls = 0;
  for (; polls < 400 && gChargerLog.unsent() == 0; ++polls) {
    nextPoll();
  }
  asked();
  const uint32_t first = gChargerLog.unsent();
  CHECK(polls < 400 && first != 0 && gChargerLog.held() == 0xFFFFFFFFul && !gChargerLog.wholeOwed());
  sendChargerLogNews(true);
  CHECK_NUM(gNotes.size(), 2);
  if (gNotes.size() != 2) {
    return;
  }
  CHECK(gNotes[1].json.find("\"all\"") == std::string::npos);
  CHECK(gNotes[1].json.find(",\"n\":" + std::to_string(first) + ",\"b\":[\"") != std::string::npos);
  // The rest of the pass, and all of the log by itself at its end.
  pollsToTheEnd();
  CHECK_NUM(gChargerLog.held(), 0xFFFFFDFFul);
  CHECK_NUM(gNotes.size(), 3);
  if (gNotes.size() != 3) {
    return;
  }
  CHECK_TEXT(gNotes[2].file, DAILY_FILE);
  CHECK_TEXT(gNotes[2].json, logNote(0xFFFFFDFFul));
  CHECK(gNotes[2].json.find("\"all\":1,\"n\":4294966783,\"b\":[\"") != std::string::npos && !gNotes[2].sync);
  CHECK_TEXT(gLog.back(), "Charger log: 31 of the 31 records read were sent");
  // Once.
  sendChargerLogNews(true);
  pollsToTheEnd();
  CHECK_NUM(gNotes.size(), 3);
  CHECK(!gChargerLog.wholeOwed() && gChargerLog.unsent() == 0);
}

// What keeps it back: a client that leaves the solar block out of its daily report, one whose Notecard
// is away, and one in CRITICAL_HIBERNATE, which sends its alarms alone. It is read all the same, and goes
// with the next report.
static void testWhatKeepsTheLogBack() {
  for (int why = 0; why < 3; ++why) {
    startClientWithLog(3);
    gConfig.solarCharger.includeInDailyReport = why != 0;
    gNotecardAvailable = why != 1;
    gPowerState = why == 2 ? POWER_STATE_CRITICAL_HIBERNATE : POWER_STATE_NORMAL;
    beginCharger();
    pollsToTheEnd();
    CHECK(gChargerLog.whole());
    CHECK(gNotes.empty() && notecard.tries == 0);
    if (why < 2) {
      sendChargerLogNews(true);  // loop() makes no report in CRITICAL_HIBERNATE
      CHECK(gNotes.empty() && notecard.tries == 0);
    }
    gConfig.solarCharger.includeInDailyReport = true;
    gNotecardAvailable = true;
    gPowerState = POWER_STATE_NORMAL;
    sendChargerLogNews(true);
    CHECK_NUM(gNotes.size(), 1);
    CHECK_TEXT(gNotes[0].json, logNote(7));
    CHECK(gNotes[0].json.find("\"all\":1") != std::string::npos);
  }
  // Without the report the whole log goes when the next pass is over, three hours later.
  startClientWithLog(3);
  gNotecardAvailable = false;
  beginCharger();
  pollsToTheEnd();
  gNotecardAvailable = true;
  const uint32_t firstMs = hostMillis;
  while (gNotes.empty() && hostMillis - firstMs < 20000000) {
    nextPoll();
  }
  CHECK_NUM(gNotes.size(), 1);
  CHECK(hostMillis - firstMs > 10700000 && hostMillis - firstMs < 11400000);
}

// The server's request: one answer with all of the log, and a sync, at once where the first pass is over,
// else when it is.
static void testLogWhenTheServerAsks() {
  startClientWithLog(4);
  beginCharger();
  pollForTelemetryRequests();
  CHECK_NUM(notecard.looks, 1);
  CHECK(gNotes.empty() && !gChargerLogAsked);
  nextPoll();
  notecard.waiting = {"charger_log"};
  pollForTelemetryRequests();
  CHECK(notecard.waiting.empty() && gChargerLogAsked);
  CHECK_TEXT(gLog.back(), "Server requested the charger log");
  CHECK(gNotes.empty());
  pollsToTheEnd();
  CHECK_NUM(gNotes.size(), 1);  // and not a second one as after every start
  CHECK_TEXT(gNotes[0].file, DAILY_FILE);
  CHECK(gNotes[0].sync);
  CHECK_TEXT(gNotes[0].json, logNote(15));
  CHECK(!gChargerLogAsked && !gChargerLog.wholeOwed());
  nextPolls(10);
  notecard.waiting = {"charger_log"};
  pollForTelemetryRequests();
  CHECK_NUM(gNotes.size(), 2);
  CHECK(gNotes[1].sync);
  CHECK_TEXT(gNotes[1].json, logNote(15));
  CHECK_NUM(gSamples, 0);  // no reading was asked for
  pollForTelemetryRequests();
  CHECK_NUM(gNotes.size(), 2);

  // Also of a client that leaves the solar block out of its report, and with the Notecard away: the
  // answer waits in the note buffer then.
  gConfig.solarCharger.includeInDailyReport = false;
  gNotecardAvailable = false;
  gChargerLogAsked = true;
  answerChargerLogRequest();
  CHECK_NUM(gNotes.size(), 3);
  CHECK(gNotes[2].buffered && gNotes[2].sync && !gNotes[2].kept);
  CHECK(!gChargerLogAsked);

  // A charger without a log: the server is told so. The first pass knows it at its second request.
  startClient();
  gChargerLog.on = true;
  beginCharger();
  notecard.waiting = {"charger_log"};
  pollForTelemetryRequests();
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gNotes[0].json.find("\"log\":{\"no\":1}}") != std::string::npos);

  // One that does not answer, or not to all: two hours after the first request, at the next look, with
  // what there is. The requests in between do not put that off.
  for (bool some : {false, true}) {
    startClientWithLog(4);
    if (some) {
      beginCharger();
      nextPolls(2);
    }
    gWire.replyMs = SunSaverWire::NEVER;
    if (!some) {
      gSolarManager.begin(gConfig.solarCharger);
    }
    notecard.waiting = {"charger_log"};
    pollForTelemetryRequests();
    const uint32_t firstMs = hostMillis;
    CHECK(gNotes.empty() && gChargerLogAsked);
    for (int look = 0; gNotes.empty() && look < 200; ++look) {
      nextPoll();
      if (look % 30 == 0) {
        notecard.waiting = {"charger_log"};
      }
      pollForTelemetryRequests();
    }
    CHECK_NUM(gNotes.size(), 1);
    CHECK(hostMillis - firstMs >= 7200000 && hostMillis - firstMs < 7200000 + 2 * 60000);
    CHECK(gNotes[0].sync && !gChargerLogAsked && gChargerLog.wholeOwed());
    if (some) {
      CHECK(gNotes[0].json.find("\"log\":{\"n\":3,\"b\":[\"") != std::string::npos);
    } else {
      CHECK(gNotes[0].json.find("\"log\":{\"no\":2}}") != std::string::npos);
    }
  }

  // One that is switched off in the settings: at once.
  startClientWithLog(4);
  gConfig.solarCharger.enabled = false;
  notecard.waiting = {"charger_log"};
  pollForTelemetryRequests();
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gNotes[0].json.find("\"log\":{\"no\":2}}") != std::string::npos);

  // In CRITICAL_HIBERNATE nothing goes out, also where the pass ends: after it.
  startClientWithLog(4);
  beginCharger();
  notecard.waiting = {"charger_log"};
  pollForTelemetryRequests();
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  pollsToTheEnd();
  CHECK(gNotes.empty() && gChargerLogAsked);
  gPowerState = POWER_STATE_NORMAL;
  pollForTelemetryRequests();
  CHECK_NUM(gNotes.size(), 1);
}

// All the requests that wait are taken at one look, up to four of them: a reading is taken once, and
// the log goes out once.
static void testRequestsThatWait() {
  const auto run = [](const std::vector<std::string> &waiting) {
    startClientWithLog(4);
    beginCharger();
    pollsToTheEnd();
    gNotes.clear();
    gConfig.monitorCount = 1;
    gConfig.monitors[0].enableServerUpload = true;
    gMonitorState[0].currentValue = 47.5f;
    notecard.waiting = waiting;
    pollForTelemetryRequests();
    gConfig.monitorCount = 0;
  };
  run({"telemetry"});
  CHECK_NUM(gSamples, 1);
  CHECK_NUM(gReadingsSent, 1);
  CHECK(gMonitorState[0].lastReportedValue == 47.5f);
  CHECK(gNotes.empty() && notecard.waiting.empty());
  CHECK_NUM(notecard.looks, 2);
  run({"telemetry", "charger_log"});
  CHECK(gSamples == 1 && gReadingsSent == 1 && gNotes.size() == 1 && notecard.waiting.empty());
  run({"charger_log", "charger_log", "telemetry", "telemetry"});
  CHECK(gSamples == 1 && gReadingsSent == 1 && gNotes.size() == 1 && notecard.waiting.empty());
  CHECK_TEXT(gLog.back(), "Charger log: 4 of the 4 records read were sent");
  run({"something else", "", "charger_log", "telemetry", "telemetry", "charger_log"});
  CHECK(gSamples == 1 && gReadingsSent == 1 && gNotes.size() == 1);
  CHECK_NUM(notecard.waiting.size(), 2);
  CHECK_NUM(notecard.looks, 4);
  CHECK(!gKickOwed);
  // A client without a monitor asks for the sync itself.
  startClientWithLog(4);
  notecard.waiting = {"telemetry"};
  pollForTelemetryRequests();
  CHECK(gSamples == 1 && gReadingsSent == 0 && notecard.syncs == 1);
  // A request that the Notecard does not take out of its file is met again, four times at the most.
  startClientWithLog(4);
  notecard.waiting = {"telemetry"};
  notecard.takesThemOut = false;
  pollForTelemetryRequests();
  CHECK_NUM(notecard.looks, 4);
  CHECK_NUM(gSamples, 1);
  // Nor does one that does not answer hold the loop.
  startClientWithLog(4);
  notecard.waiting = {"telemetry"};
  notecard.givesThem = false;
  pollForTelemetryRequests();
  CHECK(notecard.looks == 1 && gSamples == 0);
  // One that takes seconds for each answer does not keep the watchdog waiting: it is kicked after each
  // request that was taken, which are two looks at the file.
  startClientWithLog(4);
  beginCharger();
  pollsToTheEnd();
  notecard.takesMs = 7000;
  notecard.waiting = {"charger_log", "something else", "something else", "something else"};
  Watchdog::get_instance().kick();
  Watchdog::get_instance().longestMs = 0;
  pollForTelemetryRequests();
  CHECK(notecard.waiting.empty() && notecard.looks == 4);
  CHECK(Watchdog::get_instance().longestMs >= 14000 && Watchdog::get_instance().longestMs < 15000);
}

// The records count as sent once their note is safe, with the Notecard or in the note buffer, and only
// then: else they go with a later one.
static void testLogUntilItIsSafe() {
  for (int answer = 0; answer < FakeNotecard::ANSWERS; ++answer) {
    for (bool buffer : {true, false}) {
      for (bool ask : {false, true}) {
        startClientWithLog(4);
        beginCharger();
        notecard.answer = (FakeNotecard::Answer)answer;
        gBufferTakesIt = buffer;
        gChargerLogAsked = ask;
        pollsToTheEnd();
        // (Only a request with a sync can lack the memory for it.)
        const bool taken = answer == FakeNotecard::TAKES_IT || (answer == FakeNotecard::NO_SYNC && !ask);
        const bool safe = taken || buffer;
        CHECK_NUM(gNotes.size(), safe ? 1 : 0);
        CHECK_NUM(notecard.lookUps, 0);  // the UID is known
        CHECK_NUM(gChargerLog.unsent(), safe ? 0 : 15);
        CHECK(gChargerLog.wholeOwed() == !safe && gChargerLogAsked == (ask && !safe));
        if (safe) {
          CHECK(gNotes[0].buffered == !taken && gNotes[0].sync == ask);
          continue;
        }
        notecard.answer = FakeNotecard::TAKES_IT;
        notecard.waiting.clear();
        pollForTelemetryRequests();
        CHECK_NUM(gNotes.size(), ask ? 1 : 0);
        sendChargerLogNews(true);
        CHECK_NUM(gNotes.size(), 1);
        CHECK_TEXT(gNotes[0].json, logNote(15, 0, 1));  // the first try was in the same second
        CHECK(!gChargerLog.wholeOwed() && !gChargerLogAsked && gChargerLog.unsent() == 0);
      }
    }
  }

  // A request whose answer was lost is met by the whole log that goes with the next report.
  startClientWithLog(4);
  beginCharger();
  notecard.answer = FakeNotecard::AN_ERROR;
  gBufferTakesIt = false;
  gChargerLogAsked = true;
  pollsToTheEnd();
  CHECK(gNotes.empty() && gChargerLogAsked);
  notecard.answer = FakeNotecard::TAKES_IT;
  sendChargerLogNews(true);
  CHECK(gNotes.size() == 1 && !gChargerLogAsked);
  CHECK_TEXT(gNotes[0].json, logNote(15, 0, 1));
  pollForTelemetryRequests();
  CHECK_NUM(gNotes.size(), 1);
  // Not by one that has only the news: the next look at the requests answers it then.
  writeRecord(4, 20096);
  setHours(20101);
  pollsToTheEnd();
  notecard.answer = FakeNotecard::AN_ERROR;
  gChargerLogAsked = true;
  answerChargerLogRequest();
  notecard.answer = FakeNotecard::TAKES_IT;
  sendChargerLogNews(true);
  CHECK(gNotes.size() == 2 && gChargerLogAsked);
  CHECK_TEXT(gNotes[1].json, logNote(16, timeOf(gNotes[0]), 1));
  pollForTelemetryRequests();
  CHECK(gNotes.size() == 3 && !gChargerLogAsked);
  CHECK_TEXT(gNotes[2].json, logNote(31, 0, 2));

  // Not under the label that stands in for the Notecard's UID: the client asks for the UID first.
  for (bool ask : {false, true}) {
    startClientWithLog(4);
    gConfig.deviceUid[0] = '\0';
    strcpy(gDeviceUID, "Tank farm");
    notecard.uidAnswer = FakeNotecard::HAS_NONE;
    beginCharger();
    gChargerLogAsked = ask;
    pollsToTheEnd();
    CHECK(gNotes.empty() && gChargerLog.wholeOwed() && gChargerLogAsked == ask);
    CHECK_NUM(notecard.lookUps, 1);
    notecard.uidAnswer = FakeNotecard::GIVES_UID;
    if (ask) {
      answerChargerLogRequest();
    } else {
      sendChargerLogNews(true);
    }
    CHECK_NUM(gNotes.size(), 1);
    CHECK_TEXT(gNotes[0].json, logNote(15));
    CHECK(gNotes[0].sync == ask && !gChargerLog.wholeOwed() && !gChargerLogAsked);
    CHECK_NUM(notecard.lookUps, 2);
  }

  // Without the memory for all of it there is no note, and never one that lacks a part.
  startClientWithLog(32);
  beginCharger();
  gNotecardAvailable = false;
  pollsToTheEnd();
  gNotecardAvailable = true;
  bool whole = false;
  int lacking = 0;
  for (; !whole && lacking < 400; ++lacking) {
    heapLeft(lacking);
    whole = sendChargerLog(true, false);
    heapLeft(-1);
    CHECK(whole == !gNotes.empty() && gChargerLog.wholeOwed() == !whole);
  }
  CHECK(whole && lacking > 5);
  CHECK_TEXT(gNotes[0].json, logNote(0xFFFFFFFFul));
}

// Each note of the log has a later time than the one before it, also where both are made within a second or the
// clock is set back in between: so the server has all that they say, whichever of the two comes first.
static void testLogNotesInOneSecond() {
  // What the server has of the notes that come to it in some order: how many days, and "whole" where that is all.
  const auto serverHas = [](const std::vector<size_t> &order) {
    chargerlog::Copy copy;
    for (const size_t i : order) {
      JsonDocument doc;
      CHECK(deserializeJson(doc, gNotes[i].json) == DeserializationError::Ok);
      CHECK(copy.take(doc["log"], doc["t"].as<uint32_t>()));
    }
    JsonDocument page;
    copy.writePage(page.to<JsonObject>());
    return std::to_string(page["days"].size()) + (page["whole"].as<bool>() ? " whole" : "");
  };
  // Some polls after the first note, with a day in the log that is new since.
  // (A charger and a line so quick that a whole pass fits into a second: answers within 10 ms, and no
  // more of a rest than that. With the rest that the reader is built with, a pass that reads the
  // log takes longer; notes of one second are made all the same, as below.)
  const auto start = [](int polls) {
    startClientWithLog(4);
    gWire.replyMs = 10;
    sSolarGapMs = gLeastRestMs = 10;
    beginCharger();
    pollsToTheEnd();
    writeRecord(4, 20096);
    setHours(20101);
    nextPolls(polls);
  };
  start(0);
  int polls = 0;
  for (; gChargerLog.unsent() == 0; ++polls) {
    nextPoll();
  }

  // The server's request is answered, the poll of the same pass finds the new day, and the daily report is due.
  start(polls - 1);
  CHECK(gNotes.size() == 1 && gChargerLog.unsent() == 0);
  hostMillis += POLL_MS - hostMillis % POLL_MS;
  const uint32_t second = (uint32_t)currentEpoch();
  notecard.waiting = {"charger_log"};
  pollForTelemetryRequests();
  CHECK_TEXT(gNotes.back().json, logNote(15));
  CHECK(loopPass(millis()));
  sendChargerLogNews(true);
  CHECK_NUM((uint32_t)currentEpoch(), second);
  CHECK_NUM(gNotes.size(), 3);
  CHECK_TEXT(gNotes[2].json, logNote(16, second, 1));
  CHECK_TEXT(serverHas({0, 1, 2}), "5 whole");
  CHECK_TEXT(serverHas({0, 2, 1}), "5");  // and it asks for all of it once more

  // The clock is set back. No note has a time more than ten minutes ahead of it: the server would not go by that
  // (panelday::noteTime()), as it did not go by the one of the note before. The right time stands then.
  for (const uint32_t back : {1, 7, 590, 599, 600, 86400}) {
    start(polls);
    sendChargerLogNews(true);
    const uint32_t last = timeOf(gNotes[1]);
    CHECK_NUM(last, (uint32_t)currentEpoch());
    gClockAtStart -= back;
    for (uint32_t note = 1; note <= 3; ++note) {
      gChargerLogAsked = true;
      answerChargerLogRequest();
      CHECK_NUM(gNotes.size(), 2 + note);
      const uint32_t late = back < 599 ? 0 : back == 599 ? 2 : 1;  // from which on it is the clock's
      CHECK_NUM(timeOf(gNotes.back()), late == 0 || note < late ? last + note : last - back + note - late);
    }
    hostMillis += 1000000;
    gChargerLogAsked = true;
    answerChargerLogRequest();
    CHECK_NUM(timeOf(gNotes.back()), (uint32_t)currentEpoch());
  }

  // Also where the first one says that there is no log, and where the first one is lost, as it seems: the Notecard
  // can have it all the same.
  startClientWithLog(4);
  gConfig.solarCharger.enabled = false;
  notecard.waiting = {"charger_log"};
  pollForTelemetryRequests();
  CHECK(gNotes.size() == 1 && gNotes[0].json.find("{\"no\":2}") != std::string::npos);
  gConfig.solarCharger.enabled = true;
  beginCharger();
  notecard.answer = FakeNotecard::AN_ERROR;
  gBufferTakesIt = false;
  pollsToTheEnd();
  const uint32_t lost = (uint32_t)currentEpoch();
  notecard.answer = FakeNotecard::TAKES_IT;
  CHECK_NUM(gNotes.size(), 1);
  gClockAtStart -= lost - timeOf(gNotes[0]);  // to the time of the first one
  sendChargerLogNews(true);
  CHECK_NUM(timeOf(gNotes[1]), lost + 1);
}

// The largest note that there can be: 32 records, and every name as long as it can be. It fits the buffer in
// which publishNote() makes its text, and a line of the note buffer in flash, which is read back into
// NOTE_REPLAY_LINE_MAX bytes.
static void testLargestLogNote() {
  startClientWithLog(32);
  for (uint8_t place = 0; place < 32; ++place) {
    writeRecord(place, 0xFFFF00u - 24u * place);
  }
  setHours(0xFFFFFFFEul);
  memset(gConfig.siteName, '\"', sizeof(gConfig.siteName) - 1);  // two bytes each in the note
  gConfig.siteName[sizeof(gConfig.siteName) - 1] = '\0';
  memset(gDeviceUID, 'x', sizeof(gDeviceUID) - 1);
  gDeviceUID[sizeof(gDeviceUID) - 1] = '\0';
  gNotecardAvailable = false;
  beginCharger();
  pollsToTheEnd();
  hostMillis = 4294000000u;
  gRunLookMillis = 0;
  gChargerLogAsked = true;
  answerChargerLogRequest();
  CHECK_NUM(gNotes.size(), 1);
  const std::string line = gNotes[0].file + "\t1\t" + gNotes[0].json + STAMPS + "\n";
  CHECK(gNotes[0].json.find("\"b\":[\"") != std::string::npos);
  CHECK(line.size() > 1700 && line.size() + 20 < 2048);
}

// None is made before the clock is set, or while it has what the server takes for no time, also where the
// note buffer alone would take the note: the server puts these notes in the order of their times. What is
// owed waits, and so does the server's request; and the Notecard is not asked for its UID for nothing.
static void testLogWaitsForTheClock() {
  for (bool ask : {false, true}) {
    for (int answer : {FakeNotecard::TAKES_IT, FakeNotecard::AN_ERROR}) {
      for (double clock : {0.0, 86400.0}) {
        startClientWithLog(4);
        gClockAtStart = clock;
        gConfig.deviceUid[0] = '\0';
        strcpy(gDeviceUID, "Tank farm");
        notecard.answer = (FakeNotecard::Answer)answer;
        beginCharger();
        gChargerLogAsked = ask;
        pollsToTheEnd();
        pollForTelemetryRequests();
        sendChargerLogNews(true);  // a report of a client that never had the time
        CHECK(gNotes.empty() && notecard.tries == 0 && notecard.lookUps == 0);
        CHECK(gChargerLog.wholeOwed() && gChargerLog.unsent() == 15 && gChargerLogAsked == ask);
        // With the time it goes: at the next look at the requests, or after the next pass through the log.
        gClockAtStart = T0;
        if (ask) {
          pollForTelemetryRequests();
        } else {
          pollsToTheEnd();
        }
        CHECK_NUM(gNotes.size(), 1);
        CHECK_TEXT(gNotes[0].json, logNote(15));
        CHECK(gNotes[0].sync == ask && gNotes[0].buffered == (answer == FakeNotecard::AN_ERROR));
        CHECK(!gChargerLog.wholeOwed() && gChargerLog.unsent() == 0 && !gChargerLogAsked);
        // Nor a note with the news alone, nor an answer while the Notecard is away.
        writeRecord(4, 20096);
        setHours(20101);
        pollsToTheEnd();
        gClockAtStart = clock;
        sendChargerLogNews(true);
        gNotecardAvailable = false;
        gChargerLogAsked = true;
        answerChargerLogRequest();
        CHECK(gNotes.size() == 1 && gChargerLogAsked && gChargerLog.unsent() == 16);
      }
    }
  }
}

// How long ago the hourmeter was read goes by the client's own run, past the end of millis() too.
static void testLogAcrossTheWrap() {
  startClientWithLog(2);
  beginCharger();
  gNotecardAvailable = false;
  pollsToTheEnd();
  gNotecardAvailable = true;
  hostMillis += 90500;
  sendChargerLogNews(true);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gNotes[0].json.find(",\"log\":{\"h\":20029,\"ago\":90,") != std::string::npos ||
        gNotes[0].json.find(",\"log\":{\"h\":20029,\"ago\":91,") != std::string::npos);

  // The passes go on across the time when millis() starts over.
  startClientWithLog(2);
  hostMillis = 0xFFFFFFFFul - 3600000ul;
  gRunMs = hostMillis;
  gRunLookMillis = hostMillis;
  beginCharger();
  pollsToTheEnd();
  CHECK_NUM(gNotes.size(), 1);
  asked();
  int passes = 0;
  for (int poll = 0; poll < 60 * 10; ++poll) {
    nextPoll();
    passes += asked().find(" 21 22 21") != std::string::npos ? 1 : 0;
  }
  CHECK(hostMillis < 0x7FFFFFFFul);
  CHECK_NUM(passes, 3);
}

// ---------------------------------------------------------------------------------------------
// The line's rest before each request
// ---------------------------------------------------------------------------------------------

// The requests since the last asked(): each went out no sooner than `restMs` after the one before it
// was over, and each that follows another in one go, without a request between them that was given
// up, exactly then.
static void checkRests(uint32_t restMs) {
  for (size_t i = 1; i < gWire.requests.size(); ++i) {
    const uint32_t rested = gWire.requests[i].atMs - gWire.requests[i - 1].endedMs;
    CHECK(rested >= restMs);
    if (!gWire.requests[i - 1].givenUp && rested < SOLAR_LATE_REPLY_MS) {
      CHECK_NUM(rested, restMs);
    }
  }
}

// A SunSaver behind its MRC-1 adapter does not hear a request that follows its own reply at once
// (stub/sunsaver_wire.h, deafMs), and the reader sent one request right after the other. So the
// line rests before every request, since the one before it was over: SOLAR_REQUEST_GAP_MS as the
// reader is built, and longer once requests that followed an answer went without one: each such
// request until a poll has read the charger, and three of them in a row from then on.
static void testTheLinesRest() {
  // What Silas's charger did to the reader of v2.5.0 to v2.7.0, which kept no rest: register 8 was
  // answered, register 9 right after it never, at the start's three tries and at every poll. The
  // client's first telemetry on v2.7.0 said so: no battery voltage, scErr "to", scMaddr 9,
  // scResMs 1009, scOkEver 0. (Up to v2.4.0 the reader asked again by the other function code a
  // time-out later, and that one was heard.)
  startClient();
  sSolarGapMs = gLeastRestMs = 0;
  gWire.deafMs = 5;
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  noteChargerStartRead();
  CHECK_TEXT(asked(), "08 09 04:08 08 08 09");
  for (int poll = 1; poll <= 6; ++poll) {
    nextPoll();
    CHECK_TEXT(asked(), "08 09");
    CHECK(!gSolarManager.getData().lastPollOk && !gSolarManager.isCommunicationOk());
    CHECK_NUM(gSolarManager.getData().firstReadMillis, 0);
    CHECK_TEXT(gSolarManager.getLastModbusErrorTag(), "to");
    CHECK_NUM(gSolarManager.getLastModbusFailAddress(), 9);
    CHECK_NUM(gSolarManager.getLastModbusResponseMs(), 1000);
  }
  CHECK_NUM(gSolarManager.getRequestGapMs(), 0);

  // With the rest, a charger that hears every request is asked for the same as ever, each request
  // SOLAR_REQUEST_GAP_MS after the one before it was over, a pass's first after longer.
  startClientWithLog(32);
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  noteChargerStartRead();
  CHECK_NUM(gWire.requests.size(), 4 + 2 + 4 + 16);
  checkRests(SOLAR_REQUEST_GAP_MS);
  asked();
  for (int poll = 1; poll <= 12; ++poll) {
    nextPoll();
    checkRests(SOLAR_REQUEST_GAP_MS);
    CHECK(gWire.requests[0].atMs - gLastEndedMs > 50000);
    asked();
  }
  CHECK_NUM(gSolarManager.getRequestGapMs(), SOLAR_REQUEST_GAP_MS);
  CHECK_NUM(gWire.unheard, 0);

  // A charger that is deaf for a moment after each of its replies, for up to that rest: all of its
  // answers come, at the start's first try and at every poll after it, and the log is read.
  for (uint32_t deafMs : {1u, 5u, (uint32_t)SOLAR_REQUEST_GAP_MS}) {
    for (bool both : {false, true}) {
      startClientWithLog(32);
      gWire.deafMs = deafMs;
      gWire.input = both;
      const uint32_t startMs = hostMillis;
      CHECK(gSolarManager.begin(gConfig.solarCharger));
      CHECK_NUM(hostMillis - startMs, 4 * 60 + 3 * SOLAR_REQUEST_GAP_MS);
      CHECK(gSolarManager.getData().lastPollOk && gSolarManager.isCommunicationOk());
      CHECK(fabsf(gSolarManager.getData().batteryVoltage - 12.50f) < 0.01f);
      noteChargerStartRead();
      CHECK_NUM(gWire.requests.size(), 4 + 2 + 4 + 16);
      CHECK(asked().find(POLL + " " + after(0) + " 8000") == 0);
      for (int poll = 1; poll <= 40; ++poll) {
        nextPoll();
        CHECK(gSolarManager.lastPollClean());
        checkRests(SOLAR_REQUEST_GAP_MS);
        CHECK(asked().find(POLL + " " + after(poll)) == 0);
      }
      CHECK(gChargerLog.whole());
      CHECK_NUM(gWire.unheard, 0);
      CHECK_NUM(gSolarManager.getRequestGapMs(), SOLAR_REQUEST_GAP_MS);
      CHECK_NUM(gSolarManager.getModbusErrorCount(), 0);
    }
  }

  // One that is deaf for longer. Until a poll has read the charger, every request that followed an
  // answer and got none makes the rest four times as long, until the charger hears or the rest is a
  // second. The start has three tries: where 200 ms are enough its second one reads, at 800 ms its
  // third, and at a second the first poll after it.
  struct Deaf {
    uint32_t deafMs, restMs;
    int startTry;      // the try of the start that reads; 0: none of them, and the first poll does
    size_t others;     // of the other registers, after a poll that succeeded; 0: all of its round
  };
  const uint32_t growth = SOLAR_REQUEST_GAP_GROWTH, rest = SOLAR_REQUEST_GAP_MS;
  CHECK(rest == 50 && rest * growth == 200 && rest * growth * growth == 800 && SOLAR_REQUEST_GAP_MAX_MS == 1000);
  CHECK_NUM(SOLAR_REQUEST_GAP_MISSES, 3);
  const std::string said = "Solar: requests right after an answer go unheard; the line now rests ";
  // The lines of the serial log, since the client's start, that say that the rest has grown.
  const auto linesSaid = [&]() {
    size_t lines = 0;
    for (size_t at = Serial.printed.find(said); at != std::string::npos; at = Serial.printed.find(said, at + 1)) {
      ++lines;
    }
    return lines;
  };
  for (const Deaf &c : {Deaf{rest + 1, rest * growth, 2, 0}, Deaf{rest * growth, rest * growth, 2, 0},
                        Deaf{rest * growth + 1, rest * growth * growth, 3, 4}, Deaf{rest * growth * growth, rest * growth * growth, 3, 4},
                        Deaf{rest * growth * growth + 1, SOLAR_REQUEST_GAP_MAX_MS, 0, 3},
                        Deaf{SOLAR_REQUEST_GAP_MAX_MS, SOLAR_REQUEST_GAP_MAX_MS, 0, 3}}) {
    for (bool both : {false, true}) {
      startClient();
      gWire.deafMs = c.deafMs;
      gWire.input = both;
      const uint32_t startMs = hostMillis;
      CHECK(gSolarManager.begin(gConfig.solarCharger));
      const uint32_t startTookMs = hostMillis - startMs;
      noteChargerStartRead();
      const unsigned unheard = c.startTry == 0 ? 3 : (unsigned)c.startTry - 1;
      CHECK_NUM(gWire.unheard, unheard);
      CHECK_NUM(gSolarManager.getRequestGapMs(), c.restMs);
      CHECK(gSolarManager.getData().lastPollOk == (c.startTry != 0));
      CHECK((gSolarManager.getData().firstReadMillis != 0) == (c.startTry != 0));
      // The first try: register 8, and register 9 unheard 50 ms after its reply. The second, by the
      // other function first: that one is answered or refused, and the request after it goes out
      // 200 ms later. The third: register 8 again, and register 9 800 ms after its reply. A try
      // that reads goes on at the rest that it began with, and so do the reads that follow it.
      const size_t tries = c.startTry == 2 ? (both ? 6 : 7) : c.startTry == 3 ? 8 : 6;
      const size_t extras = c.startTry == 0 ? 0 : c.others == 0 ? 6 : c.others;
      CHECK_NUM(gWire.requests.size(), tries + extras);
      for (size_t i = 1; i < gWire.requests.size(); ++i) {
        const uint32_t rested = gWire.requests[i].atMs - gWire.requests[i - 1].endedMs;
        if (i == 2 || (i == 4 && c.startTry != 2)) {
          CHECK(rested >= SOLAR_LATE_REPLY_MS - 1000 && gWire.requests[i - 1].givenUp);  // the next try
        } else {
          CHECK_NUM(rested, i == 1 ? rest : i == 3 || c.startTry == 2 ? rest * growth : rest * growth * growth);
        }
      }
      // A try that fails takes its time-out and the five seconds after it; one that reads, its three
      // rests besides the four answers.
      CHECK(startTookMs < (c.startTry == 2 ? 8000u : c.startTry == 3 ? 16000u : 15000u));
      const std::string start = asked();
      const std::string firstTwo = both ? "08 09 04:08 04:09" : "08 09 04:08 08";
      if (c.startTry == 2) {
        CHECK(both ? start.find("08 09 04:08 04:09 04:0B 04:0C 04:1A 04:1C 04:12") == 0
                   : start == "08 09 04:08 08 09 0B 0C " + after(0));
      } else if (c.startTry == 3) {
        CHECK(both ? start.find(firstTwo + " 04:08 04:09 04:0B 04:0C 04:1A 04:1C") == 0
                   : start == firstTwo + " " + POLL + " " + firstOf(after(0), c.others));
      } else {
        CHECK_TEXT(start, firstTwo + (both ? " 04:08 04:09" : " 08 09"));
      }
      // Each time the rest grew, the serial log has a line that says so, and none besides.
      CHECK_NUM(linesSaid(), unheard);
      CHECK(Serial.printed.rfind(said + std::to_string(c.restMs) + " ms before each request\n") == Serial.printed.rfind(said));
      // From then on every poll reads, at its first try, and the others after it as far as the
      // rests leave time for them (SOLAR_EXTRA_REST_BUDGET_MS), LOAD's two first.
      const int round = c.startTry != 0 ? 1 : 0;  // the start's reading had the first round
      for (int poll = 0; poll < 12; ++poll) {
        nextPoll();
        CHECK(gSolarManager.lastPollClean() && gSolarManager.isCommunicationOk());
        CHECK(fabsf(gSolarManager.getData().batteryVoltage - 12.50f) < 0.01f);
        checkRests(c.restMs);
        const std::string were = asked();
        CHECK(were.find(both ? "04:08 04:09 04:0B 04:0C 04:1A 04:1C" : "08 09 0B 0C 1A 1C") == 0);
        if (c.others == 0) {
          // Thirteen at the most, which is more than a round has.
          CHECK(both || were == POLL + " " + after(round + poll));
        } else {
          CHECK_NUM(std::count(were.begin(), were.end(), ' ') + 1, 4 + c.others);
        }
      }
      CHECK_NUM(gWire.unheard, unheard);
      CHECK_NUM(gSolarManager.getRequestGapMs(), c.restMs);
      CHECK_NUM(linesSaid(), unheard);
      CHECK(gChargerWatch.stateKnown());
      CHECK_NUM(gSolarManager.getModbusErrorCount(), unheard);
      // A reader that is started again, as by new settings, keeps the rest: it is the line's.
      gSolarManager.end();
      hostMillis += 30000;
      gWire.requests.clear();
      CHECK(gSolarManager.begin(gConfig.solarCharger));
      CHECK(gSolarManager.getData().lastPollOk);
      CHECK_NUM(gWire.requests.size(), 4);
      checkRests(c.restMs);
      CHECK_NUM(gWire.unheard, unheard);
      asked();
    }
  }

  // With the log to read as well, thirteen requests follow a poll at a rest of 200 ms, where it was
  // twenty-four: the log is read all the same, in more polls.
  startClientWithLog(32);
  gWire.deafMs = rest * growth;
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  noteChargerStartRead();
  CHECK_NUM(gWire.requests.size(), 2 + 1 + 4 + 13);  // the first try's two, the refusal, the second try and what follows it
  CHECK_NUM(gSolarManager.getRequestGapMs(), rest * growth);
  asked();
  int pollsForTheLog = 0, pollsWithThirteen = 0;
  for (; !gChargerLog.whole() && pollsForTheLog < 500; ++pollsForTheLog) {
    nextPoll();
    CHECK(gWire.requests.size() <= 4 + 13);
    pollsWithThirteen += gWire.requests.size() == 4 + 13 ? 1 : 0;
    checkRests(rest * growth);
    asked();
  }
  CHECK(pollsForTheLog > 40 && pollsForTheLog < 200);
  CHECK_NUM(pollsWithThirteen, pollsForTheLog - 1);  // all but the last, which had the log's end to read

  // The reads beside a poll end once their rests have come to SOLAR_EXTRA_REST_BUDGET_MS: at a rest
  // of half a second (which the reader does not come to by itself) after five of them, with more
  // of the log still to read.
  startClientWithLog(32);
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  noteChargerStartRead();
  nextPolls(2);
  asked();
  sSolarGapMs = gLeastRestMs = SOLAR_EXTRA_REST_BUDGET_MS / 5;
  for (int poll = 0; poll < 3; ++poll) {
    nextPoll();
    CHECK(!gChargerLog.whole());
    CHECK_NUM(gWire.requests.size(), 4 + 5);
    checkRests(SOLAR_EXTRA_REST_BUDGET_MS / 5);
    asked();
  }

  // And one that no rest is long enough for: the rest is at its longest when the start is over, and
  // stays there, a poll has its one try a minute, and nothing is read. (Up to v2.4.0 that was so as
  // well: the second asking came a second after the first.)
  startClient();
  gWire.deafMs = 5000;
  beginCharger();
  CHECK_NUM(gSolarManager.getRequestGapMs(), SOLAR_REQUEST_GAP_MAX_MS);
  for (int poll = 1; poll <= 12; ++poll) {
    nextPoll();
    CHECK_NUM(gWire.requests[1].atMs - gWire.requests[0].endedMs, SOLAR_REQUEST_GAP_MAX_MS);
    CHECK_TEXT(asked(), "08 09");
    CHECK(!gSolarManager.getData().lastPollOk);
    CHECK_NUM(gSolarManager.getRequestGapMs(), SOLAR_REQUEST_GAP_MAX_MS);
  }
  CHECK_NUM(gSolarManager.getData().firstReadMillis, 0);
  CHECK_NUM(gWire.unheard, 3 + 12);

  // A charger that is off answers nothing, and the rest stays as it is: none of those requests
  // followed an answer.
  startClient();
  gWire.replyMs = SunSaverWire::NEVER;
  beginCharger();
  for (int poll = 1; poll <= 12; ++poll) {
    nextPoll();
    CHECK(!gSolarManager.getData().lastPollOk);
  }
  CHECK_NUM(gSolarManager.getRequestGapMs(), rest);
  // It is switched on: read at the next poll, with the rest as built.
  gWire.replyMs = 60;
  asked();
  nextPoll();
  CHECK(gSolarManager.lastPollClean());
  checkRests(rest);
  asked();
  // One that is off at the start and deaf for a while after its replies once it is on: no poll has
  // read it yet, so each poll that fails, which has one try, makes the rest longer, and the first
  // one at a rest that is long enough reads.
  for (const uint32_t deafMs : {rest + 1, rest * growth, rest * growth + 1, rest * growth * growth, rest * growth * growth + 1,
                                (uint32_t)SOLAR_REQUEST_GAP_MAX_MS}) {
    startClient();
    gWire.replyMs = SunSaverWire::NEVER;
    beginCharger();
    nextPolls(3);
    CHECK_NUM(gSolarManager.getRequestGapMs(), rest);
    gWire.replyMs = 60;
    gWire.deafMs = deafMs;
    asked();
    const int failed = deafMs <= rest * growth ? 1 : deafMs <= rest * growth * growth ? 2 : 3;
    for (int poll = 1; poll <= failed; ++poll) {
      nextPoll();
      CHECK_TEXT(asked(), "08 09");
      CHECK(!gSolarManager.getData().lastPollOk);
      CHECK_NUM(gSolarManager.getRequestGapMs(), poll == 1 ? rest * growth : poll == 2 ? rest * growth * growth : SOLAR_REQUEST_GAP_MAX_MS);
    }
    for (int poll = 0; poll < 3; ++poll) {
      nextPoll();
      CHECK(gSolarManager.lastPollClean());
      checkRests(failed == 1 ? rest * growth : failed == 2 ? rest * growth * growth : SOLAR_REQUEST_GAP_MAX_MS);
      asked();
    }
    CHECK_NUM(gWire.unheard, failed);
  }

  // A reply that is lost at the start, before any poll has read this charger, is taken for a request
  // that was not heard where it followed an answer: the rest is 200 ms from then on, which costs
  // nothing that is read, and the second try reads. The start's first request follows none.
  for (size_t lost = 0; lost < 4; ++lost) {
    startClient();
    gWire.replyMsOf[lost] = SunSaverWire::NEVER;
    CHECK(gSolarManager.begin(gConfig.solarCharger));
    noteChargerStartRead();
    CHECK(gSolarManager.getData().lastPollOk);
    CHECK_NUM(gSolarManager.getRequestGapMs(), lost == 0 ? rest : rest * growth);
    CHECK_TEXT(asked(), firstOf(POLL, lost + 1) + " 04:08 " + POLL + " " + after(0));
    CHECK_NUM(linesSaid(), lost == 0 ? 0 : 1);
    // Once a poll has read it, one reply that is lost makes the rest no longer, and the serial log
    // says nothing of it.
    for (size_t later = 0; later < 4; ++later) {
      gWire.replyMsOf[later] = SunSaverWire::NEVER;
      nextPoll();
      CHECK(gSolarManager.lastPollClean());
      CHECK_NUM(gSolarManager.getRequestGapMs(), lost == 0 ? rest : rest * growth);
      asked();
    }
    CHECK_NUM(linesSaid(), lost == 0 ? 0 : 1);
    CHECK_NUM(gWire.unheard, 0);
  }
  // A start whose first try reads has settled it as well: a reader that is started again later, as
  // by new settings, in the same run of the client, takes one lost reply for no more than that.
  startClient();
  beginCharger();
  gSolarManager.end();
  hostMillis += 30000;
  gWire.replyMsOf[1] = SunSaverWire::NEVER;
  CHECK(gSolarManager.begin(gConfig.solarCharger));
  CHECK(gSolarManager.getData().lastPollOk);
  CHECK_NUM(gSolarManager.getRequestGapMs(), rest);
  CHECK_TEXT(asked(), "08 09 04:08 " + POLL);
  CHECK_NUM(linesSaid(), 0);

  // After that, one reply that is lost is no reason for a longer rest, wherever in a poll it is: the
  // try after it reads.
  for (size_t lost = 0; lost < 4 + 8; ++lost) {
    startClient();
    beginCharger();
    nextPolls(3);
    asked();
    gWire.replyMsOf[lost] = SunSaverWire::NEVER;
    nextPolls(3);
    CHECK(gSolarManager.lastPollClean());
    CHECK_NUM(gSolarManager.getRequestGapMs(), rest);
    CHECK_NUM(linesSaid(), 0);
    asked();
  }
  // Nor are two, with a request between them that followed an answer and had one: the second try's
  // register 8, asked for again after the refusal.
  startClient();
  beginCharger();
  nextPolls(2);
  asked();
  gWire.replyMsOf[1] = gWire.replyMsOf[5] = SunSaverWire::NEVER;
  nextPoll();
  CHECK_TEXT(asked(), "08 09 04:08 08 09 0B 08 09 0B 0C " + after(3));
  CHECK_NUM(gSolarManager.getRequestGapMs(), rest);
  // Nor two in a row: the first try's register 9, and the second try's register 8 as it is asked
  // for again after the refusal, which is an answer. The third try reads.
  gWire.replyMsOf[1] = gWire.replyMsOf[3] = SunSaverWire::NEVER;
  nextPoll();
  CHECK_NUM(gSolarManager.getRequestGapMs(), rest);
  CHECK_TEXT(asked(), "08 09 04:08 08 08 09 0B 0C " + after(4));
  CHECK(gSolarManager.lastPollClean());
  CHECK_NUM(linesSaid(), 0);
  // Three in a row are: those two, and the third try's register 9. The poll has failed by then, and
  // the next one has the longer rest.
  gWire.replyMsOf[1] = gWire.replyMsOf[3] = gWire.replyMsOf[5] = SunSaverWire::NEVER;
  nextPoll();
  CHECK_NUM(gSolarManager.getRequestGapMs(), rest * growth);
  CHECK_TEXT(asked(), "08 09 04:08 08 08 09");
  CHECK(!gSolarManager.getData().lastPollOk);
  CHECK_NUM(linesSaid(), 1);
  nextPoll();
  CHECK(gSolarManager.lastPollClean());
  checkRests(rest * growth);
  CHECK_TEXT(asked(), POLL + " " + after(5));
  CHECK_NUM(gWire.unheard, 0);  // this charger heard them all: the replies were lost

  // A reply that cannot be read is none that was not heard, before a poll has read the charger and
  // after. Here the reply to a request that was given up comes in the place of the one to a request
  // by the other function, four times in a row.
  uint16_t word = 0;
  for (const bool pollRead : {false, true}) {
    startClient();
    sSolarPollRead = pollRead;
    gWire.input = true;
    ModbusRTUClient.setTimeout(1000);
    for (int times = 0; times < 4; ++times) {
      hostMillis += 60000;
      gWire.replyMsOf[gWire.requests.size()] = 1250;
      CHECK(!readHoldingRegisters(1, 0x08, 1, &word));  // given up after a second; its reply comes 250 ms later
      hostMillis += 100;
      CHECK(readInputRegisters(1, 0x08, 1, &word));     // answered
      CHECK(!readInputRegisters(1, 0x09, 1, &word));    // follows it, and gets the late reply of function 3
      CHECK_TEXT(ModbusRTUClient.lastError(), "Invalid data");
      CHECK(!gWire.requests.back().givenUp || gWire.requests.back().givenUpMs - gWire.requests.back().atMs < 1000);
      CHECK_NUM(gSolarManager.getRequestGapMs(), rest);
    }
    // Requests that bring nothing back, in the same places, are: the third of them once a poll has
    // read the charger, and each of them before that, up to the longest rest.
    for (int times = 1; times <= 4; ++times) {
      hostMillis += 60000;
      CHECK(readInputRegisters(1, 0x08, 1, &word));
      gWire.replyMsOf[gWire.requests.size()] = SunSaverWire::NEVER;
      CHECK(!readInputRegisters(1, 0x09, 1, &word));
      CHECK_NUM(gSolarManager.getRequestGapMs(), pollRead ? (times < 3 ? rest : rest * growth)
                                                 : times == 1 ? rest * growth : times == 2 ? rest * growth * growth
                                                                                           : SOLAR_REQUEST_GAP_MAX_MS);
    }
    CHECK(sSolarPollRead == pollRead);  // these calls are no poll
  }
  // What counts is a request that follows an answer by less than the longest rest. One that comes a
  // second after it or later does not: no rest that the reader has would have been longer. (The
  // request after it is answered and counts for nothing either way: it follows none that was.)
  const auto directCalls = [&](bool pollRead) {
    startClient();
    sSolarPollRead = pollRead;
    gWire.input = true;
    ModbusRTUClient.setTimeout(1000);
    gWire.requests.clear();
    gWire.replyMsOf.clear();
    gWire.underWay.clear();
    hostMillis += 60000;
  };
  const auto lost = [&](uint16_t address) {
    gWire.replyMsOf[gWire.requests.size()] = SunSaverWire::NEVER;
    CHECK(!readInputRegisters(1, address, 1, &word));
    CHECK_TEXT(ModbusRTUClient.lastError(), "Connection timed out");
  };
  for (const uint32_t later : {(uint32_t)SOLAR_REQUEST_GAP_MAX_MS - 1, (uint32_t)SOLAR_REQUEST_GAP_MAX_MS}) {
    directCalls(true);
    CHECK(readInputRegisters(1, 0x08, 1, &word));
    hostMillis += later;
    lost(0x09);                                    // the one in question
    for (int times = 0; times < 2; ++times) {
      hostMillis += 60000;
      CHECK(readInputRegisters(1, 0x08, 1, &word));
      lost(0x09);                                  // two that count
    }
    CHECK_NUM(gSolarManager.getRequestGapMs(), later < SOLAR_REQUEST_GAP_MAX_MS ? rest * growth : rest);
    // Before a poll has read the charger, the one in question decides by itself.
    directCalls(false);
    CHECK(readInputRegisters(1, 0x08, 1, &word));
    hostMillis += later;
    lost(0x09);
    CHECK_NUM(gSolarManager.getRequestGapMs(), later < SOLAR_REQUEST_GAP_MAX_MS ? rest * growth : rest);
  }
  // Nor does one that follows a request without an answer, however soon. (The reader leaves the
  // line alone for SOLAR_LATE_REPLY_MS after such a one; these calls do not.)
  for (const bool pollRead : {true, false}) {
    directCalls(pollRead);
    CHECK(readInputRegisters(1, 0x08, 1, &word));
    for (int times = 0; times < 5; ++times) {
      // The first of them followed an answer: before a poll has read the charger, the rest is longer
      // for that one, and for none of the others.
      const uint32_t restNow = pollRead || times == 0 ? rest : rest * growth;
      lost(0x09);
      CHECK_NUM(gWire.requests.back().atMs - gWire.requests[gWire.requests.size() - 2].endedMs, restNow);
    }
    CHECK_NUM(gSolarManager.getRequestGapMs(), pollRead ? rest : rest * growth);
  }
  // A refusal is an answer: the request after it counts, and a refusal of a request that followed an
  // answer starts the count over, as a reply does.
  directCalls(true);
  gWire.input = false;                                   // this charger refuses function 4
  for (int times = 1; times <= 2; ++times) {
    hostMillis += 60000;
    CHECK(readHoldingRegisters(1, 0x08, 1, &word));
    gWire.replyMsOf[gWire.requests.size()] = SunSaverWire::NEVER;
    CHECK(!readHoldingRegisters(1, 0x09, 1, &word));     // two that followed an answer and had none
  }
  hostMillis += 60000;
  CHECK(readHoldingRegisters(1, 0x08, 1, &word));
  CHECK(!readInputRegisters(1, 0x08, 1, &word));         // refused: heard, so the count starts over
  CHECK_TEXT(ModbusRTUClient.lastError(), "Illegal function");
  for (int times = 1; times <= 3; ++times) {
    gWire.replyMsOf[gWire.requests.size()] = SunSaverWire::NEVER;
    CHECK(!readHoldingRegisters(1, 0x09, 1, &word));     // right after a refusal each: the third makes it longer
    CHECK_NUM(gSolarManager.getRequestGapMs(), times < 3 ? rest : rest * growth);
    hostMillis += 60000;
    CHECK(!readInputRegisters(1, 0x08, 1, &word));       // refused, after a long silence
    CHECK_TEXT(ModbusRTUClient.lastError(), "Illegal function");
  }
  // Before a poll has read the charger, the first request that goes unheard right after a refusal
  // makes the rest longer, and a refusal itself none.
  directCalls(false);
  gWire.input = false;
  for (int times = 1; times <= 3; ++times) {
    hostMillis += 60000;
    CHECK(readHoldingRegisters(1, 0x08, 1, &word));
    CHECK(!readInputRegisters(1, 0x08, 1, &word));       // refused, right after an answer
    CHECK_TEXT(ModbusRTUClient.lastError(), "Illegal function");
    CHECK_NUM(gSolarManager.getRequestGapMs(), rest);
  }
  gWire.replyMsOf[gWire.requests.size()] = SunSaverWire::NEVER;
  CHECK(!readHoldingRegisters(1, 0x09, 1, &word));       // right after the refusal
  CHECK_NUM(gSolarManager.getRequestGapMs(), rest * growth);
  // The rest is counted from the end of the request before: time that has passed since is not
  // waited for again.
  for (const uint32_t passed : {0u, 1u, 20u, 49u, 50u, 51u, 300u, 1500u}) {
    directCalls(passed % 2 == 0);
    CHECK(readInputRegisters(1, 0x08, 1, &word));
    hostMillis += passed;
    CHECK(readInputRegisters(1, 0x09, 1, &word));
    CHECK_NUM(gWire.requests[1].atMs - gWire.requests[0].endedMs, passed < rest ? rest : passed);
  }
  // The first request of all waits for nothing.
  directCalls(false);
  const uint32_t firstAtMs = hostMillis;
  CHECK(readInputRegisters(1, 0x08, 1, &word));
  CHECK_NUM(gWire.requests[0].atMs, firstAtMs);
  gWire.requests.clear();
  gWire.replyMsOf.clear();
  gWire.underWay.clear();
}


// loop() calls noteChargerPoll() once, after every poll that is over, in any power state: in
// the block of poll(), at its first level, ahead of the solar alarms that can hold the loop and of the
// panel's watch.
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
  for (const char *later : {"gSolarManager.checkAlerts()", "noteSolarAlert(", "sendSolarAlarm(", "publishNote("}) {
    const size_t first = sketch.find(later, poll);
    CHECK(first != std::string::npos && first > at);
  }
  // The alarms of the battery's limits and of the link, right after it and in the same block: what the
  // poll asks for goes to noteSolarAlert(), in every power state, and nowhere else (alarmPass()).
  const std::string alarms = "\n      SolarAlertType alert = gSolarManager.checkAlerts();\n      noteSolarAlert(alert, now);\n";
  const size_t alarmsAt = sketch.find(alarms, at);
  CHECK(alarmsAt != std::string::npos && alarmsAt < panel);
  CHECK(sketch.find(alarms, alarmsAt + 1) == std::string::npos);
  // (Lines of code that name it: a comment's line begins with "//".)
  const auto linesOfCodeWith = [&sketch](const char *name) {
    size_t lines = 0;
    for (size_t from = 0; (from = sketch.find(name, from)) != std::string::npos; ++from) {
      const size_t begin = sketch.rfind('\n', from) + 1;
      lines += sketch.compare(sketch.find_first_not_of(' ', begin), 2, "//") != 0 ? 1 : 0;
    }
    return lines;
  };
  CHECK_NUM(linesOfCodeWith("noteSolarAlert("), 3);  // its declaration, the call and itself
  CHECK_NUM(linesOfCodeWith("sendSolarAlarm("), 3);  // its declaration, noteSolarAlert()'s call and itself
  size_t calls = 0;
  for (size_t from = 0; (from = sketch.find("noteChargerPoll()", from)) != std::string::npos; ++from) {
    ++calls;
  }
  CHECK_NUM(calls, 4);  // its declaration, the call, itself, and noteChargerStartRead()'s call

  // The start's reading: in setup() once the reader has started, before anything else of the start;
  // and in every pass of loop() with the charger on, before the panel's watch and the poll.
  const size_t setup = sketch.find("\nvoid setup() {\n"), setupEnd = sketch.find("\n}\n", setup);
  const size_t begin = sketch.find("\n    if (gSolarManager.begin(gConfig.solarCharger)) {\n", setup);
  const size_t inSetup = sketch.find("\n      noteChargerStartRead();\n    } else {\n", begin);
  CHECK(setup != std::string::npos && begin != std::string::npos && inSetup != std::string::npos && inSetup < setupEnd);
  CHECK(sketch.find("\n    }", begin) > inSetup);  // in the block of begin()'s success
  const size_t loop = sketch.find("\nvoid loop() {\n"), end = sketch.find("\n}\n", loop);
  CHECK(loop != std::string::npos && end != std::string::npos && loop < poll);
  const size_t inLoop = sketch.find("\n  if (!gSolarManager.isEnabled()) {\n    gPanelWatch.pollsStopped();\n  } else {\n"
                                    "    noteChargerStartRead();\n    notePanelStartRead();\n  }\n", loop);
  CHECK(inLoop != std::string::npos && inLoop < poll);
  size_t startCalls = 0;
  for (size_t from = 0; (from = sketch.find("noteChargerStartRead();", from)) != std::string::npos; ++from) {
    ++startCalls;
  }
  CHECK_NUM(startCalls, 3);  // its declaration and these two

  // What is new in the charger's log goes right before the daily report, for the report's sync, and the
  // server's requests are looked for in one place, outside CRITICAL_HIBERNATE (testLogWhenTheServerAsks()).
  const size_t report = sketch.find("\n    if (reportDue) {\n      sendChargerLogNews(true);\n      sendDailyReport();\n", loop);
  CHECK(report != std::string::npos && report < end);
  const size_t requests = sketch.find("\n      pollForTelemetryRequests();\n", loop);
  const size_t inbound = sketch.rfind("\n  if (gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {\n", requests);
  CHECK(requests < poll && inbound > loop && inbound < requests && sketch.find("\n  }\n", inbound) > requests);
  // The configuration alone is looked for in every power state: at loop()'s first level, in one
  // place, right before that block (tests/host/panel_client runs these lines).
  const std::string config = "\n  if (now - gLastConfigCheckMillis >= inboundInterval) {\n    gLastConfigCheckMillis = now;\n"
                             "    pollForConfigUpdates();\n  }\n";
  const size_t configAt = sketch.find(config, loop);
  CHECK(configAt != std::string::npos && configAt < inbound);
  if (configAt != std::string::npos && configAt < inbound) {
    // Nothing but comments between the two.
    std::stringstream between(sketch.substr(configAt + config.size(), inbound + 1 - configAt - config.size()));
    for (std::string line; std::getline(between, line);) {
      CHECK(line.empty() || line.compare(0, 4, "  //") == 0);
    }
  }
  size_t configCalls = 0;
  for (size_t from = 0; (from = sketch.find("pollForConfigUpdates();", from)) != std::string::npos; ++from) {
    ++configCalls;
  }
  CHECK_NUM(configCalls, 2);  // its declaration and this call

  // And after the poll, whatever it brought, the power state; and it ends with the sleep.
  const size_t state = sketch.find("\n  updatePowerState();\n", loop);
  CHECK(state != std::string::npos && state > at && state < end);
  const std::string sleep = "\n  safeSleep(loopSleepMs());";
  CHECK(sketch.compare(end - sleep.size(), sleep.size(), sleep) == 0);
  CHECK(sketch.find("safeSleep(", loop) == end - sleep.size() + 3);
}

// Where else the client asks for its UID: as it starts, before the one in its settings or its label can
// stand in for it, and once the Notecard answers again, where the settings have none. (And before a daily
// report, which tests/host/panel_client runs.)
static void testWhereTheUidIsAskedFor() {
  std::ifstream file(CLIENT_SKETCH);
  std::stringstream all;
  all << file.rdbuf();
  const std::string sketch = all.str();
  const size_t start = sketch.find("\nstatic void initializeNotecard() {\n"), startEnd = sketch.find("\n}\n", start);
  const size_t asked = sketch.find("\n  lookUpDeviceUid();\n", start);
  const size_t instead = sketch.find("\n  if (gDeviceUID[0] == '\\0' && gConfig.deviceUid[0] != '\\0') {\n", start);
  CHECK(start != std::string::npos && asked != std::string::npos && instead != std::string::npos && asked < instead && instead < startEnd);
  const size_t health = sketch.find("\nstatic bool checkNotecardHealth() {\n"), healthEnd = sketch.find("\n}\n", health);
  const size_t again = sketch.find("\n  if (gConfig.deviceUid[0] == '\\0' && lookUpDeviceUid()) {\n", health);
  CHECK(health != std::string::npos && again != std::string::npos && again < healthEnd);
}

int main() {
  // As the sketch starts, before startClient() stands in for a start: no mark of the run yet, and no
  // number; and all of the charger's log is owed.
  CHECK(gChargerRun == 0 && gChargerRunNumber == 0);
  CHECK(gChargerLog.wholeOwed() && !gChargerLogAsked);
  testFirstStart();
  testWhatIsAsked();
  testNoCharge();
  testBatteryAlarms();
  testBatteryAtALimit();
  testBatteryAlarmsAndTheStates();
  testBatteryAlarmsWithoutTheLink();
  testBatteryAlarmThatIsLost();
  testBatteryAlarmWithoutMemory();
  testBatteryAlarmsAcrossTheWrap();
  testBatteryRunsDown();
  testInputRegisters();
  testTries();
  testTriesAtAChargerSilentToFunction4();
  testOnlyAfterACleanPoll();
  testStopsAtAMiss();
  testRefusals();
  testWhatIsARefusal();
  testWhatALateReplyDoes();
  testTheWireAcrossTheWrap();
  testLateReplies();
  testPollsAcrossTheWrap();
  testNextPollAfterAMiss();
  testStartAfterAMiss();
  testSlowAnswers();
  testWatchdogIsKicked();
  testAlarmNotes();
  testAlarmsWithoutAClock();
  testAlarmsWithoutAClockAfterARestart();
  testRestartsAtTheSameMicrosecond();
  testAWarningFromTheRunBefore();
  testAlarmsPastTheWrap();
  testTheStartsReading();
  testLoadsAlarmGoesFirst();
  testAlarmByTheBattery();
  testWarningGoesByThePollsTimes();
  testWhetherANoteIsSafe();
  testAlarmUntilItIsSafe();
  testAlarmWaitsForTheUid();
  testLateAlarmKeepsItsTime();
  testNoteWithoutMemory();
  testSleepWhileAPollGoesOn();
  testShortPassesAreNotCounted();
  testReadingsAreCountedNotPasses();
  testLogIsReadLast();
  testLogAfterAStartAndWithTheReport();
  testLogThatWasCleared();
  testLogWhoseOldestGaveWay();
  testLogOfAnotherCharger();
  testWhatKeepsTheLogBack();
  testLogWhenTheServerAsks();
  testRequestsThatWait();
  testLogUntilItIsSafe();
  testLogNotesInOneSecond();
  testLargestLogNote();
  testLogWaitsForTheClock();
  testLogAcrossTheWrap();
  testTheLinesRest();
  testLoop();
  testWhereTheUidIsAskedFor();
  printf("charger_client: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
