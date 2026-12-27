// The client sketch's sendDailyReport(), whole, lifted out of the sketch with what it calls
// (daily_extract.py), and loop()'s pass for a report that is due, run on a PC against stand-ins
// for the rest of the sketch. Beside client_harness.cpp, which has stand-ins of its own for the
// solar reader's and the client's configuration that the whole function cannot do with.
//
// What it is for: a client without a monitor in its daily report still sends the report's first
// part, with its solar block and the panel's day in it, and the reports of clients with monitors
// are what they were. A client with monitors and no solar block reports as before, and
// the battery's range of the day starts over with each report.
//
// And (round 7) a first part that runs out of memory is not sent: the sketch's documents take
// their memory from an allocator that fails on request (failing_alloc.h), at every allocation of
// a report in turn. The report is tried again a quarter of an hour later, by each of the rules
// by which loop() finds a report due (duePass(), loop()'s own block).
//
// And (round 9) the battery's lowest and highest voltage of the day, which take the readings made
// after the last report: the battery's sample after a report can be a reading of the charger or
// of the Vin divider made before it (testBatteryDayAfterReport()).
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <set>
#include <string>
#include <type_traits>
#include <vector>

#include <ArduinoJson.h>
#include "failing_alloc.h"
// #343's solar state helpers (the client folder's own header): loop()'s report block asks
// solarstate::hoursSinceReport() how long ago the last report went. Not there before #343.
#if __has_include(<TankAlarm_SolarState.h>)
#include <TankAlarm_SolarState.h>
#endif
// How long the Notecard has not got through to Notehub, which the report tells once it is over.
#define private public
#include <TankAlarm_NotecardLink.h>
#undef private

#define JsonDocument TestJsonDocument
#include <TankAlarm_PanelDay.h>
// The real solar and battery headers: SolarData, SolarConfig, SolarManager, BatteryData, ...
#define private public
#include <TankAlarm_Solar.h>
#undef private
#include <TankAlarm_ChargerWatch.h>
#include <TankAlarm_Battery.h>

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
#define CHECK_TEXT(got, want)                                                                \
  do {                                                                                       \
    ++gChecks;                                                                               \
    const std::string got_ = (got);                                                          \
    const std::string want_ = (want);                                                        \
    if (got_ != want_) {                                                                     \
      ++gFailures;                                                                           \
      printf("FAIL %s:%d:\n  got  \"%s\"\n  want \"%s\"\n", __FILE__, __LINE__, got_.c_str(), want_.c_str()); \
    }                                                                                        \
  } while (0)
#define CHECK_NUM(got, want)                                                                 \
  do {                                                                                       \
    ++gChecks;                                                                               \
    const long long got_ = (long long)(got);                                                 \
    const long long want_ = (long long)(want);                                               \
    if (got_ != want_) {                                                                     \
      ++gFailures;                                                                           \
      printf("FAIL %s:%d: %s is %lld, want %lld\n", __FILE__, __LINE__, #got, got_, want_);  \
    }                                                                                        \
  } while (0)

// ---------------------------------------------------------------------------------------------
// Stand-ins for Arduino
// ---------------------------------------------------------------------------------------------
#define F(x) x
static std::string gSerial;
struct SerialStub {
  void print(const char *s) { gSerial += s != nullptr ? s : "(null)"; }
  template <typename T, typename = typename std::enable_if<std::is_arithmetic<T>::value>::type>
  void print(T v) { gSerial += std::to_string(v); }
  void print(double v, int digits) {
    char text[32];
    snprintf(text, sizeof(text), "%.*f", digits, v);
    gSerial += text;
  }
  template <typename T> void println(T v) { print(v); gSerial += '\n'; }
};
static SerialStub Serial;

static unsigned long gMillis = 0;
static unsigned long millis() { return gMillis; }
// The microseconds go with them, 250 into the millisecond: the mark of the client's run is of them
// and of the clock's second, as both are when the first report with the charger's part is made
// (chargerRun(), charger::runMark()). The run's number in the client's count of its runs is in the
// mark too, on the Opta, and goes with it as "rn": the count is in one of its processor's registers,
// which this harness is built without, so the number is 0 here and a report has no "rn", but where a
// test gives a run its mark and its number itself, as a run has them that said something of its
// charger before (clientWithChargerDay(), testReportSaysItsRun()). (The charger_watch suite has the
// count.)
static unsigned long micros() { return (uint32_t)(gMillis * 1000UL + 250); }
static double gNow = 0.0;
// The clock stands still between the harness's own moves, or runs on by gClockStep at each
// reading (testProfileAtTheReportsTime()): each reading is then later than the one before it.
static double gClockStep = 0.0;
static double currentEpoch() {
  const double now = gNow;
  gNow += gClockStep;
  return now;
}
static std::vector<std::string> gSerialLogs;
static void addSerialLog(const char *message) { gSerialLogs.push_back(message); }
// As TankAlarm_Utils.h has it.
static float roundTo(float val, int decimals) {
  float multiplier = pow(10, decimals);
  return round(val * multiplier) / multiplier;
}

static char gDeviceUID[48] = "dev:860000000000001";
#define ALARM_FILE "alarm.qo"
#define DAILY_FILE "daily.qo"

// ---------------------------------------------------------------------------------------------
// The sketch's own types and globals
// ---------------------------------------------------------------------------------------------
#include "lifted_types.inc"

// ---------------------------------------------------------------------------------------------
// Stand-ins for the rest of the sketch
// ---------------------------------------------------------------------------------------------
struct Note {
  std::string file, json;
  bool sync;
  double clock;  // where the clock stood as the note went out
  bool sent;     // the Notecard has it, and not the note buffer
};
static std::vector<Note> gNotes;
// The parts of a report that the Notecard does not take, by their number: those that go into the note
// buffer, and those that it does not take either.
static std::set<int> gBufferedParts, gLostParts;
static std::vector<std::string> gLostNotes;
// As the sketch's publishNote() begins (daily_extract.py checks that it does): the schema and the
// firmware version go into the note itself. It says whether the note is safe, and whether it is the
// Notecard that has it (tests/host/charger_watch runs the sketch's own).
static bool publishNote(const char *fileName, JsonDocument &doc, bool syncNow, bool *sent = nullptr) {
  doc["_sv"] = NOTEFILE_SCHEMA_VERSION;
  doc["fv"] = FIRMWARE_VERSION;
  std::string json;
  serializeJson(doc, json);
  const int part = doc["p"] | -1;
  const bool lost = gLostParts.count(part) != 0, taken = gNotecardAvailable && !lost && gBufferedParts.count(part) == 0;
  if (sent != nullptr) {
    *sent = taken;
  }
  if (lost) {
    gLostNotes.push_back(json);
    return false;
  }
  gNotes.push_back({fileName, json, syncNow, gNow, taken});
  return true;
}
// The Notecard, for the requests that sendDailyReport() makes of it itself: the sync of a report
// whose last part did not ask for one, and the Notecard's UID where the client does not have it
// yet. A request is noted when it is sent, with how many notes had gone out by then. Every request
// ever sent is counted, and so is every one that a check expected (checkSync()): main() holds the
// two against each other at the end, so a request in a case that does not look for one fails
// there. (And the hub settings, which testChargerOnlyIsConfigured() looks at: what a request was
// given is noted as "key=value;". Its name also goes into gCardTrace, among the kicks of the
// watchdog, which testHubSettingsKickTheWatchdog() and testSyncWhenTheLastIsLeftOut() look at.) A
// request holds the loop for gRequestMs, which a case can set to an answer late within the
// Notecard library's 30 seconds a try, and the time of the last kick is kept.
struct J {
  std::string name;
  std::string fields;
};
struct SentRequest {
  std::string name;
  size_t notesBefore;
  std::string fields;
};
static std::vector<SentRequest> gRequests;
static unsigned long gRequestsEver = 0, gRequestsExpected = 0;
static bool gNoRequestMemory = false;  // newRequest() gives none
static bool gRequestFails = false;     // sendRequest() says that it failed, and no answer comes
static std::string gNotecardUid;       // what hub.get gives, empty: nothing
static std::string gCardTrace;
static unsigned long gRequestMs = 0, gLastKickMillis = 0;
static void dfuKickWatchdog() {
  gCardTrace += "kick ";
  gLastKickMillis = gMillis;
}
struct NotecardStub {
  J *newRequest(const char *name) { return gNoRequestMemory ? nullptr : new J{name, ""}; }
  bool sendRequest(J *req) {
    gRequests.push_back({req->name, gNotes.size(), req->fields});
    gCardTrace += req->name + " ";
    gMillis += gRequestMs;
    ++gRequestsEver;
    delete req;
    return !gRequestFails;
  }
  // A request that waits for its answer: the answer has nothing in it (no "err"), but the
  // Notecard's UID where that was asked for (JGetString()).
  J *requestAndResponse(J *req) {
    gRequests.push_back({req->name, gNotes.size(), req->fields});
    gCardTrace += req->name + " ";
    gMillis += gRequestMs;
    ++gRequestsEver;
    J *rsp = gRequestFails ? nullptr : new J{req->name, ""};
    delete req;
    return rsp;
  }
  void deleteResponse(J *rsp) { delete rsp; }
};
static NotecardStub notecard;
static void JAddStringToObject(J *req, const char *key, const char *value) {
  req->fields += std::string(key) + "=" + value + ";";
}
static void JAddIntToObject(J *req, const char *key, int value) {
  req->fields += std::string(key) + "=" + std::to_string(value) + ";";
}
static void JAddBoolToObject(J *req, const char *key, bool value) {
  req->fields += std::string(key) + (value ? "=true;" : "=false;");
}
static const char *JGetString(J *rsp, const char *key) {
  return rsp->name == "hub.get" && strcmp(key, "device") == 0 && !gNotecardUid.empty() ? gNotecardUid.c_str() : nullptr;
}
static bool gConfigDirty = false;  // the client's settings are to be saved
// What setup() and loop() do for a client's monitors and for a client that awaits its
// configuration (testChargerOnlyIsConfigured()): counted, and the registrations' reasons kept.
static int gSamples = 0;
static void sampleMonitors() { ++gSamples; }
static std::vector<std::string> gRegistrations;
static void sendRegistration(const char *reason) { gRegistrations.push_back(reason); }
// The looks for the server's notes that loop() makes (testInboundPollsByPowerState()): counted.
static int gConfigPolls = 0, gRelayPolls = 0, gSerialPolls = 0, gLocationPolls = 0, gSyncPolls = 0, gTelemetryPolls = 0;
static void pollForConfigUpdates() { ++gConfigPolls; }
static void pollForRelayCommands() { ++gRelayPolls; }
static void pollForSerialRequests() { ++gSerialPolls; }
static void pollForLocationRequests() { ++gLocationPolls; }
static void pollForSyncRequests() { ++gSyncPolls; }
static void pollForTelemetryRequests() { ++gTelemetryPolls; }
static float gMonitorHeightStub = 96.0f;
static float getMonitorHeight(const MonitorConfig &) { return gMonitorHeightStub; }
static bool gSolarOnly = false;
static bool isSolarOnlyActive() { return gSolarOnly; }
static int gSolarStateSaves = 0;
static void saveSolarStateToFlash() { ++gSolarStateSaves; }
// The cellular signal as the Notecard has it, whether that is weak, how often it was asked for, and
// how long the Notecard takes to answer (tests/host/notecard_link runs the sketch's own
// readWeakSignal()).
static SignalReading gSignal;
static bool gSignalWeak = false;
static unsigned gSignalReads = 0;
static unsigned long gSignalTakesMs = 0;
static bool readWeakSignal(SignalReading &signal) {
  ++gSignalReads;
  gMillis += gSignalTakesMs;
  signal = gSignal;
  return gSignalWeak;
}
// What is new in the charger's own log goes out just before each daily report, for the report's sync
// (tests/host/charger_watch runs it): here only that it was called, and after how many notes.
static std::vector<size_t> gLogNews;
static void sendChargerLogNews(bool beforeReport) {
  CHECK(beforeReport);
  gLogNews.push_back(gNotes.size());
}
// The schedule: the sketch's own function (lifted under another name), with its calls counted.
static int gSchedules = 0;
static void scheduleNextDailyReportLifted();
static void scheduleNextDailyReport() {
  ++gSchedules;
  scheduleNextDailyReportLifted();
}
// Whether the battery's voltage lets the sensors be read (the solar-only mode's rule for a report).
static bool gVoltageGateOpen = true;
static bool isSensorVoltageGateOpen() { return gVoltageGateOpen; }

// The solar reader's diagnostics, as stand-ins that the tests set.
static uint32_t sErrCount = 0, sErrTo = 0, sErrCrc = 0, sErrIda = 0, sErrIfu = 0, sErrOth = 0;
// ... with the last error's text, address, time and plausibility (testLargestFirstPartFits() sets
// them, and start() puts them back).
static const char *sErrText = "Timeout";
static uint16_t sErrAddress = 0, sErrMs = 0;
static bool sErrImplausible = false;
static int gModbusResets = 0;
SolarManager::SolarManager() : _initialized(false), _lastPollMillis(0), _noChargeConsecutivePolls(0), _cachedHoldingFC(0) {
  memset(&_config, 0, sizeof(_config));
  memset(&_data, 0, sizeof(_data));
}
uint32_t SolarManager::getModbusErrorCount() const { return sErrCount; }
const char *SolarManager::getLastModbusError() const { return sErrCount > 0 ? sErrText : ""; }
uint16_t SolarManager::getLastModbusFailAddress() const { return sErrAddress; }
uint16_t SolarManager::getLastModbusResponseMs() const { return sErrMs; }
bool SolarManager::wasLastReadImplausible() const { return sErrImplausible; }
uint32_t SolarManager::getModbusErrTimeout() const { return sErrTo; }
uint32_t SolarManager::getModbusErrCrc() const { return sErrCrc; }
uint32_t SolarManager::getModbusErrIllegalAddr() const { return sErrIda; }
uint32_t SolarManager::getModbusErrIllegalFunc() const { return sErrIfu; }
uint32_t SolarManager::getModbusErrOther() const { return sErrOth; }
// As the reader's own (TankAlarm_Solar.cpp), which also empties the last error's text: it is not
// given without a count here.
void SolarManager::resetModbusErrorStats() {
  ++gModbusResets;
  sErrCount = sErrTo = sErrCrc = sErrIda = sErrIfu = sErrOth = 0;
  sErrAddress = sErrMs = 0;
  sErrImplausible = false;
}

// The flash: a folder on the PC stands for /cfg.
static char gDir[512];
static std::string hostPath(const char *path) {
  if (strncmp(path, "/cfg/", 5) != 0) {
    printf("FAIL a path outside /cfg: %s\n", path);
    ++gFailures;
    return std::string(gDir) + "/stray";
  }
  return std::string(gDir) + "/" + (path + 5);
}
static bool gStorage = true;
static bool isStorageAvailable() { return gStorage; }
static int gWrites = 0;
static bool tankalarm_posix_write_file_atomic(const char *path, const char *data, size_t len) {
  ++gWrites;
  const std::string target = hostPath(path);
  const std::string tmp = target + ".tmp";
  FILE *fp = fopen(tmp.c_str(), "wb");
  if (fp == nullptr) {
    return false;
  }
  const bool ok = fwrite(data, 1, len, fp) == len;
  fclose(fp);
  return ok && rename(tmp.c_str(), target.c_str()) == 0;
}
static int gOpensToFail = 0;  // the next so many opens of the flash copy fail with EIO
static FILE *harnessFopen(const char *path, const char *mode) {
  if (gOpensToFail > 0) {
    --gOpensToFail;
    errno = EIO;
    return nullptr;
  }
  return fopen(hostPath(path).c_str(), mode);
}
static int harnessStat(const char *path, struct stat *st) { return stat(hostPath(path).c_str(), st); }

// The Vin divider's pin, for the sketch's own reader (readVinDividerVoltage(), lifted).
static int gAnalogRaw = 0;
static int gAnalogReads = 0;
static int analogRead(uint8_t pin) {
  (void)pin;
  ++gAnalogReads;
  return gAnalogRaw;
}
static void delay(unsigned long ms) { (void)ms; }

#define POSIX_FILE_IO_AVAILABLE
#define fopen harnessFopen
#define stat(path, st) harnessStat(path, st)
// The Common library's file helpers, as the sketch has them: loadPanelDay() opens the flash copy
// with tankalarm_posix_fopen_stored() (TankAlarm_StoredFile.h), which looks at the folder with
// tankalarm_posix_path_state() before it opens anything, and opens the copy's .tmp with
// tankalarm_posix_fopen_saved() (TankAlarm_Platform.h, PR 339) when only that is there. They run
// on the stand-ins above. The library's own atomic writer is renamed out of the way: the lifted
// code calls the stand-in above.
#define TANKALARM_POSIX_FILE_IO_AVAILABLE
#define tankalarm_posix_write_file_atomic tankalarm_posix_write_file_atomic_platform
#include <TankAlarm_Platform.h>
#include <TankAlarm_StoredFile.h>
#undef tankalarm_posix_write_file_atomic
#include "lifted_code.inc"
#undef fopen
#undef stat

// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------
static const char *const kFile = "/cfg/panel_day.json";
static void wipeFlash() {
  remove(hostPath(kFile).c_str());
  remove((hostPath(kFile) + ".tmp").c_str());
}
static std::string flash() {
  FILE *fp = fopen(hostPath(kFile).c_str(), "rb");
  if (fp == nullptr) {
    return "(none)";
  }
  char buf[4096];
  const size_t len = fread(buf, 1, sizeof(buf) - 1, fp);
  fclose(fp);
  return std::string(buf, len);
}

// The flash copy without its half hours ("hand" and "sl", which writeState() puts last): the
// day, the time without sun and what is owed. The tests from before there were half hours check
// those by their text; the half hours have tests of their own (client_harness.cpp).
static std::string dayOf(const std::string &copy) {
  const size_t at = copy.find(",\"hand\":");
  if (at == std::string::npos) {
    return copy;
  }
  const size_t sl = copy.find(",\"sl\":[", at);
  const size_t end = sl == std::string::npos ? std::string::npos : copy.find(']', sl);
  if (end == std::string::npos) {
    return copy;  // not as writeState() makes a copy: compared whole, and so told apart
  }
  return copy.substr(0, at) + copy.substr(end + 1);
}
// A report's text without the panel's profile ("wh", "pk" and "prof", which appendPanelDayToDaily()
// puts after the day's figures), for the same tests.
static std::string withoutProfile(const std::string &text) {
  const size_t at = text.find(",\"wh\":");
  if (at == std::string::npos) {
    return text;
  }
  const size_t prof = text.find(",\"prof\":\"", at);
  const size_t end = prof == std::string::npos ? std::string::npos : text.find('"', prof + 9);
  if (end == std::string::npos) {
    return text;
  }
  return text.substr(0, at) + text.substr(end + 1);
}

static const unsigned long kMin = 60000UL;
static const float kSunB = 13.2f, kSunP = 18.4f, kSunA = 3.0f;   // a panel in the sun
static const float kDarkB = 12.6f, kDarkP = 0.3f, kDarkA = 0.0f;  // nothing on the panel's input

// The current out of the charger's LOAD output that each poll reads, or not a number for polls
// that do not read it (the reader then says so: SolarData::loadCurrentRead). start() sets none.
static float gLoadAmps = NAN;

// How a solar block with the charger's day ends, after the report's time: how long the client had run
// when the report was made, in seconds, the mark of its run and, where the run has one, its number
// (appendChargerDayToDaily()). Of the report that was made last, where no figure is given: nothing
// has looked at the run's time since.
static std::string ran(unsigned long long up) {
  return ",\"up\":" + std::to_string(up) + ",\"run\":" + std::to_string(gChargerRun) +
         (gChargerRunNumber != 0 ? ",\"rn\":" + std::to_string(gChargerRunNumber) : "");
}
static std::string ran() { return ran(gRunMs / 1000); }

// A client that has just started, with a SunSaver that answers and `monitors` monitors, each of
// which is in the daily report or not.
static void start(uint8_t monitors, bool dailyOn) {
  gLoadAmps = NAN;
  gChargerWatch = charger::Watch();
  gChargerRun = gChargerRunNumber = 0;
  gRunLookMillis = 0;
  gRunMs = 0;
  gPanelWatch = panelday::Watch();
  gPanelDaySavedMillis = 0;
  gPanelDayReady = false;
  gPanelDayLoadTries = 0;
  gPanelDayReportPassed = false;
  gPanelDayHeldOver = false;
  gPanelDayCopyDarkSec = 0;
  gDailyReportGivenUp = false;
  gDailyReportGivenUpMillis = 0;
  gDailyReportTries = 0;
  gNextDailyReportEpoch = 0.0;
  gSolarOnlyStartupComplete = false;
  lastFallbackReportMillis = 0;
  gVoltageGateOpen = true;
  heapLeft(-1);
  gOpensToFail = 0;
  gMillis = 0;
  gNow = 1796400030.5;
  gClockStep = 0.0;
  gNotes.clear();
  gBufferedParts.clear();
  gLostParts.clear();
  gLostNotes.clear();
  gRequests.clear();
  gCardTrace.clear();
  gRequestMs = 0;
  gLastKickMillis = 0;
  gNotecardAvailable = true;
  gNoRequestMemory = false;
  gRequestFails = false;
  gNotecardUid.clear();
  gConfigDirty = false;
  gSerial.clear();
  gSerialLogs.clear();
  gStorage = true;
  gWrites = 0;
  gSolarOnly = false;
  gSolarStateSaves = 0;
  gLogNews.clear();
  gSchedules = 0;
  gModbusResets = 0;
  sErrCount = sErrTo = sErrCrc = sErrIda = sErrIfu = sErrOth = 0;
  sErrText = "Timeout";
  sErrAddress = sErrMs = 0;
  sErrImplausible = false;
  gPowerState = POWER_STATE_NORMAL;
  gEffectiveBatteryVoltage = 0.0f;
  gEffectiveVoltageSource = nullptr;
  gPowerStateChangeMillis = 0;
  gSignal = {1, -89, -112, -14, "lte"};
  gSignalWeak = true;
  gSignalReads = 0;
  gSignalTakesMs = 0;
  gNotecardLink = notecardlink::Watch();
  gCurrentLoopI2cErrors = 0;
  gI2cBusRecoveryCount = 0;
  gCurrentLoopReadsOk = 0;
  gCurrentLoopOverRange = 0;
  gVinVoltage = 0.0f;
  gSolarOnlyLastReportEpoch = 0.0;
  memset(&gBatteryData, 0, sizeof(gBatteryData));
  gBatteryDayMpptRead = 0;
  gBatteryDayVinRead = 0;
  gBatteryDayFresh = false;
  gVinReadCount = 0;
  gAnalogRaw = 0;
  gAnalogReads = 0;
  memset(&gConfig, 0, sizeof(gConfig));
  memset(gMonitorState, 0, sizeof(gMonitorState));
  strcpy(gConfig.siteName, "Silas");
  strcpy(gConfig.deviceUid, "dev:860000000000001");
  gConfig.solarCharger.enabled = true;
  gConfig.solarCharger.includeInDailyReport = true;
  gConfig.solarCharger.pollIntervalSec = 60;
  gConfig.solarCharger.alertOnLowBattery = true;
  gConfig.monitorCount = monitors;
  for (uint8_t i = 0; i < monitors; ++i) {
    MonitorConfig &m = gConfig.monitors[i];
    m.id = (char)('A' + i);
    snprintf(m.name, sizeof(m.name), "Tank %u", (unsigned)(i + 1));
    m.sensorIndex = (uint8_t)(i + 1);
    m.objectType = OBJECT_TANK;
    m.sensorInterface = SENSOR_ANALOG;
    m.enableDailyReport = dailyOn;
    m.alarmsEnabled = true;
    gMonitorState[i].currentValue = 40.0f + i;
    gMonitorState[i].currentSensorVoltage = 2.5f;
    gMonitorState[i].lastReadingEpoch = gNow - 120.0;
  }
  gSolarManager = SolarManager();
  gSolarManager._config = gConfig.solarCharger;
  gSolarManager._initialized = true;
  // setup(): the flash copy, as it was before the restart.
  panelDayReady();
}

// One pass of loop() with a solar poll that succeeded and read all of its values.
static void poll(unsigned long ms, float batteryV, float panelV, float chargeA) {
  gMillis = ms;
  SolarData &d = gSolarManager._data;
  d.batteryVoltage = batteryV;
  d.arrayVoltage = panelV;
  d.chargeCurrent = chargeA;
  d.arrayVoltageRead = true;
  d.chargeCurrentRead = true;
  d.loadCurrentRead = !isnan(gLoadAmps);
  if (d.loadCurrentRead) {
    d.loadCurrent = gLoadAmps;
  }
  d.lastReadMillis = (uint32_t)ms;
  d.lastPollOk = true;
  d.communicationOk = true;
  if (d.firstReadMillis == 0) d.firstReadMillis = (uint32_t)ms;
  // The battery's lowest and highest of the day: SolarManager::readRegisters()'s own code.
  readerKeepsDailyRange(d);
  notePanelPoll();
}
// What the charger's own watch is told after a poll, with what was read of the other registers
// (noteChargerPoll()).
static void chargerPoll(float batteryV, float loadA, const charger::Reads &r, unsigned long ms) {
  gMillis = ms;
  gChargerWatch.addLoad(batteryV, loadA, r, charger::CHEMISTRY_UNKNOWN, (uint32_t)ms);
  gChargerWatch.addGroup(r);
}
// A day of polls a minute apart from `fromMs`: `sunMin` minutes of sun, then dark up to 24 hours.
// Returns the time of the last poll.
static unsigned long day(unsigned long fromMs, unsigned sunMin) {
  unsigned long ms = fromMs;
  for (unsigned i = 0; i < 1440; ++i) {
    ms = fromMs + (unsigned long)i * kMin;
    if (i < sunMin) {
      poll(ms, kSunB, kSunP, kSunA);
    } else {
      poll(ms, kDarkB, kDarkP, kDarkA);
    }
    gNow += 60.0;
  }
  return ms;
}
static unsigned countNotes(const char *file) {
  unsigned n = 0;
  for (const Note &note : gNotes) {
    if (note.file == file) ++n;
  }
  return n;
}
static void printNotes(const char *title) {
  printf("  -- %s: %u note(s)\n", title, (unsigned)gNotes.size());
  for (const Note &note : gNotes) {
    printf("     %s%s %s\n", note.file.c_str(), note.sync ? " (sync)" : "", note.json.c_str());
  }
}

// The sync that sends a report at once, of the one report whose notes are in gNotes (they come
// first, before any alarm of the report's end). Its last part asks for it, and no part before
// the last. When the last part did not ask (it expected more to follow, and every monitor after
// it was left out for lack of memory), or the Notecard did not take it, the client asks the Notecard
// itself: once, by the request of that name, after the report's parts, and only where the Notecard has
// one of them. Returns whether it had to.
static bool checkSync() {
  size_t dailies = 0;
  bool earlyAsked = false, lastAsked = false, inARow = true, anySent = false, lastSent = false;
  for (size_t n = 0; n < gNotes.size(); ++n) {
    if (gNotes[n].file != DAILY_FILE) {
      continue;
    }
    if (n != dailies) {
      inARow = false;
    }
    if (lastAsked) {
      earlyAsked = true;
    }
    lastAsked = gNotes[n].sync;
    lastSent = gNotes[n].sent;
    anySent = anySent || lastSent;
    ++dailies;
  }
  CHECK(dailies > 0);
  CHECK(inARow);
  CHECK(!earlyAsked);
  const bool wanted = anySent && !(lastAsked && lastSent);
  CHECK_NUM(gRequests.size(), wanted ? 1 : 0);
  if (wanted) {
    ++gRequestsExpected;
  }
  if (wanted && gRequests.size() == 1) {
    CHECK_TEXT(gRequests[0].name, "hub.sync");
    CHECK(gRequests[0].notesBefore >= dailies);
  }
  return wanted;
}
static const char *const kSyncFailedPrint = "Daily report: sync request failed; it goes with the Notecard's next sync\n";

// ---------------------------------------------------------------------------------------------
// The cases
// ---------------------------------------------------------------------------------------------

// A client with a SunSaver and no monitor at all. Three days, a report due each. (It used to
// send no daily report, and the end of the day then threw the panel's day away.)
static void testNoMonitors() {
  printf("== a client with a SunSaver and NO monitors, three days\n");
  wipeFlash();
  start(0, false);
  unsigned long ms = kMin;
  for (int d = 1; d <= 3; ++d) {
    const size_t before = gNotes.size();
    ms = day(ms, 600) + kMin;
    const panelday::Day today = gPanelWatch.today();
    printf("  day %d before the report: seen %lu s, sun %lu s, vMax %.1f, bestW %.1f\n", d, (unsigned long)today.seenSec,
           (unsigned long)today.sunSec, (double)today.panelMaxV, (double)today.bestW);
    CHECK(today.seenSec >= 86000);
    CHECK(today.sunSec >= 35900 && today.sunSec <= 36000);
    reportPass(true);
    printf("  day %d after the report: %u daily note(s) in all, seen %lu s, flash %s\n", d, countNotes(DAILY_FILE),
           (unsigned long)gPanelWatch.today().seenSec, flash().c_str());
    // The day is ended by the report that carried it.
    CHECK_NUM(gPanelWatch.today().seenSec, 0);
    CHECK_NUM(gPanelWatch.today().sunSec, 0);
    CHECK_NUM(gSchedules, d);
    CHECK_NUM(gLogNews.size(), d);
    CHECK_NUM(gLogNews.back(), before);  // ahead of the report's first note
    CHECK_NUM(gNotes.size() - before, 1);
    CHECK_NUM(countNotes(DAILY_FILE), d);
    CHECK_NUM(gModbusResets, d);
  }
  printNotes("all notes of the three days");
  // The first day's report, whole. The run's mark in it is of the microseconds that the client had run
  // when the report was made, a day and 250 of them, as micros() counts them (500654330: it starts over
  // every 71.6 minutes), and of the clock's second then, 1796486430 (charger::runMark()). The figure in
  // the text was worked out apart from that code.
  CHECK_NUM(gChargerRun, charger::runMark(500654330UL, 1796486430UL, 0));
  if (gNotes.size() == 3) {
    CHECK_TEXT(gNotes[0].file, DAILY_FILE);
    CHECK(gNotes[0].sync);
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":1796486400,\"p\":0,\"m\":false,\"v\":12.6,\"vs\":\"mppt\","
               "\"solar\":{\"commOk\":1,\"scInit\":1,\"bv\":12.6,\"av\":0.3,\"ic\":0,\"bvMin\":12.6,\"bvMax\":13.2,"
               "\"panel\":{\"seen\":1439,\"sun\":599,\"vMax\":18.4,\"wMax\":39.6,\"wh\":395.7,\"pk\":39.6,"
               "\"prof\":\"9999............................9999999999999999\"},\"chg\":{},\"at\":1796486430,\"up\":86400,\"run\":2696520167},"
               "\"sig\":{\"bars\":1,\"rssi\":-89,\"rsrp\":-112,\"rsrq\":-14,\"rat\":\"lte\"},\"alarms\":[],\"sensors\":[],"
               "\"_sv\":1,\"fv\":\"" FIRMWARE_VERSION "\"}");
  }
}

// ... and one whose monitors are all left out of the daily report.
static void testMonitorsNotDaily() {
  printf("== a client with a SunSaver and two monitors, neither in the daily report; one in alarm\n");
  wipeFlash();
  start(2, false);
  gMonitorState[1].highAlarmLatched = true;
  gCurrentLoopI2cErrors = 61;  // over the threshold of the I2C alarm
  gI2cBusRecoveryCount = 2;
  sErrCount = 4;
  sErrTo = 4;
  const unsigned long ms = day(kMin, 480) + kMin;
  (void)ms;
  reportPass(true);
  printNotes("after the report");
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gNotes.size(), 2);
  if (gNotes.size() == 2) {
    CHECK_TEXT(gNotes[0].file, DAILY_FILE);
    CHECK(gNotes[0].json.find("\"panel\":{\"seen\":1439,\"sun\":479,") != std::string::npos);
    CHECK(gNotes[0].json.find("\"p\":0,\"m\":false,") != std::string::npos);
    CHECK(gNotes[0].json.find("\"alarms\":[{\"k\":2,\"hi\":true,\"lo\":false}],\"sensors\":[],\"_sv\"") != std::string::npos);
    CHECK(gNotes[0].json.find("\"merr\":4,\"merrTo\":4") != std::string::npos);
    CHECK_TEXT(gNotes[1].file, ALARM_FILE);
    CHECK(gNotes[1].json.find("\"y\":\"i2c-error-rate\",\"errs\":61,\"recs\":2") != std::string::npos);
  }
  CHECK_NUM(gCurrentLoopI2cErrors, 0);
  CHECK_NUM(gModbusResets, 1);
  CHECK_NUM(sErrCount, 0);
  // The monitors' own state is not touched by a report that holds none of them.
  CHECK(gMonitorState[0].lastDailySentValue == 0.0f);
}

// The control: one monitor in the daily report, as before.
static void testOneMonitor() {
  printf("== the control: a client with a SunSaver and one monitor in the daily report\n");
  wipeFlash();
  start(1, true);
  day(kMin, 600);
  reportPass(true);
  printNotes("after the report");
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].file, DAILY_FILE);
    CHECK(gNotes[0].sync);
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":1796486400,\"p\":0,\"m\":false,\"v\":12.6,\"vs\":\"mppt\","
               "\"solar\":{\"commOk\":1,\"scInit\":1,\"bv\":12.6,\"av\":0.3,\"ic\":0,\"bvMin\":12.6,\"bvMax\":13.2,"
               "\"panel\":{\"seen\":1439,\"sun\":599,\"vMax\":18.4,\"wMax\":39.6,\"wh\":395.7,\"pk\":39.6,"
               "\"prof\":\"9999............................9999999999999999\"},\"chg\":{},\"at\":1796486430" + ran() + "},"
               "\"sig\":{\"bars\":1,\"rssi\":-89,\"rsrp\":-112,\"rsrq\":-14,\"rat\":\"lte\"},\"alarms\":[],"
               "\"sensors\":[{\"n\":\"Tank 1\",\"k\":1,\"ot\":\"tank\",\"st\":\"analog\",\"vt\":2.5,\"lvl\":40,\"cap\":96,\"t\":1796399880}],"
               "\"_sv\":1,\"fv\":\"" FIRMWARE_VERSION "\"}");
  }
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gModbusResets, 1);
  CHECK(gMonitorState[0].lastDailySentValue == 40.0f);
}

// The field's TankAlarm on the charger's LOAD output, 0.1 A: the day's use goes out in the first
// part, between the best power and the profile, with the one monitor beside it as before. 599
// minutes in the sun at 13.2 V and 840 at 12.6 V: 110,944.8 watt-seconds, 30.8 Wh.
// And with the panel's day and profile at their longest, the use among them, the first part of a
// client like it still has room for its monitor: an entry goes into a part that stays within
// DAILY_NOTE_PAYLOAD_LIMIT with it (appendDailyMonitor()).
static void testUseInTheReport() {
  printf("== the day's use in the daily report: one monitor, the TankAlarm on the charger's LOAD output\n");
  wipeFlash();
  start(1, true);
  gLoadAmps = 0.1f;
  day(kMin, 600);
  reportPass(true);
  printNotes("after the report");
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].file, DAILY_FILE);
    CHECK(gNotes[0].sync);
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":1796486400,\"p\":0,\"m\":false,\"v\":12.6,\"vs\":\"mppt\","
               "\"solar\":{\"commOk\":1,\"scInit\":1,\"bv\":12.6,\"av\":0.3,\"ic\":0,\"bvMin\":12.6,\"bvMax\":13.2,"
               "\"panel\":{\"seen\":1439,\"sun\":599,\"vMax\":18.4,\"wMax\":39.6,\"use\":30.8,\"wh\":395.7,\"pk\":39.6,"
               "\"prof\":\"9999............................9999999999999999\"},\"chg\":{},\"at\":1796486430" + ran() + "},"
               "\"sig\":{\"bars\":1,\"rssi\":-89,\"rsrp\":-112,\"rsrq\":-14,\"rat\":\"lte\"},\"alarms\":[],"
               "\"sensors\":[{\"n\":\"Tank 1\",\"k\":1,\"ot\":\"tank\",\"st\":\"analog\",\"vt\":2.5,\"lvl\":40,\"cap\":96,\"t\":1796399880}],"
               "\"_sv\":1,\"fv\":\"" FIRMWARE_VERSION "\"}");
  }
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gPanelWatch.today().useSec, 0);
  CHECK(gMonitorState[0].lastDailySentValue == 40.0f);

  // The panel's day and profile at their longest (testLargestFirstPartFits() has them), in the
  // report of the same client.
  wipeFlash();
  start(1, true);
  gLoadAmps = 0.1f;
  poll(kMin, kSunB, kSunP, kSunA);
  panelday::State s;
  memset(&s, 0, sizeof(s));
  s.day.seenSec = s.day.sunSec = s.day.useSec = 0xFFFFFFFFUL;
  s.day.panelMaxV = 199.94f;
  s.day.bestW = 19999.9f;
  s.day.useWattSec = 479999.9f * 3600.0f;
  s.darkSec = 0xFFFFFFFFUL;
  s.alert = true;
  for (uint8_t i = 0; i < panelday::SLOTS; ++i) {
    s.slots.seenSec[i] = s.slots.sunSec[i] = 1800;
    s.slots.wattSec[i] = i == 0 ? 12345.6f * 1800.0f : (float)((123456.7 * 3600.0 - 12345.6 * 1800.0) / 47.0);
  }
  s.slots.hand = (uint32_t)gNow / panelday::SLOT_SEC;
  gPanelWatch.restore(s);
  reportPass(true);
  printNotes("after the report, with the longest panel day");
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    const std::string &json = gNotes[0].json;
    CHECK(json.find(",\"wMax\":19999.9,\"use\":479999.9,\"dark\":65535,\"wh\":123456.7,\"pk\":12345.6,\"prof\":\"9" +
                    std::string(47, '4') + "\"},\"chg\":{},\"at\":1796400030" + ran() + "},") != std::string::npos);
    CHECK(json.find("\"sensors\":[{\"n\":\"Tank 1\",\"k\":1,") != std::string::npos);
    // The part as appendDailyMonitor() measured it, before publishNote() and the report's end
    // added "m", "_sv" and "fv".
    TestJsonDocument part;
    CHECK(deserializeJson(part, json) == DeserializationError::Ok);
    part.remove("m");
    part.remove("_sv");
    part.remove("fv");
    const size_t size = measureJson(part);
    printf("  the first part with the longest panel day and one monitor: %u of %u bytes\n", (unsigned)size,
           (unsigned)DAILY_NOTE_PAYLOAD_LIMIT);
    CHECK_NUM(size, 574);
    CHECK(size <= DAILY_NOTE_PAYLOAD_LIMIT);
  }
  CHECK(gMonitorState[0].lastDailySentValue == 40.0f);
}

// A dead panel on a client without monitors: what the server is told of it.
static void testDarkNoMonitors() {
  printf("== a client with a SunSaver and NO monitors whose panel is dead, three days\n");
  wipeFlash();
  start(0, false);
  unsigned long ms = kMin;
  for (int d = 1; d <= 3; ++d) {
    ms = day(ms, 0) + kMin;
    reportPass(true);
  }
  printNotes("all notes of the three days");
  CHECK(gPanelWatch.alert());
  // "panel_dark" after 26 hours, and again 24 hours later: both in the three days.
  CHECK_NUM(countNotes(ALARM_FILE), 2);
  CHECK_NUM(countNotes(DAILY_FILE), 3);
}

// No solar block in the report, no monitor in it: nothing is sent, and nothing of the report's
// end runs.
static void testNoSolarBlock() {
  printf("== no monitor in the report and no solar block either\n");
  // The SunSaver is read, but left out of the daily report.
  wipeFlash();
  start(0, false);
  gConfig.solarCharger.includeInDailyReport = false;
  gSolarManager._config = gConfig.solarCharger;
  gCurrentLoopI2cErrors = 61;
  day(kMin, 600);
  const uint32_t seenBefore = gPanelWatch.today().seenSec;
  reportPass(true);
  printNotes("solar read, includeInDailyReport off");
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gModbusResets, 0);
  CHECK_NUM(gCurrentLoopI2cErrors, 61);
  // The day is ended all the same, by finishPanelDay(): its figures go nowhere.
  printf("  the day: %lu s seen before the report, %lu s after it\n", (unsigned long)seenBefore,
         (unsigned long)gPanelWatch.today().seenSec);
  CHECK(seenBefore >= 86000);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);

  // No SunSaver at all, a battery block by the Vin divider.
  wipeFlash();
  start(0, false);
  gConfig.solarCharger.enabled = false;
  gSolarManager._config = gConfig.solarCharger;
  gSolarManager._initialized = false;
  gConfig.batteryMonitor.enabled = true;
  gConfig.batteryMonitor.includeInDailyReport = true;
  gConfig.vinMonitor.enabled = true;
  gVinVoltage = 12.4f;
  reportPass(true);
  printNotes("no SunSaver, battery block by the Vin divider");
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gModbusResets, 0);
}

// The solar block is in the report, but the panel's day has nothing in it: the link was down all
// day, or the flash copy is still to be read.
static void testNothingOfTheDay() {
  printf("== no monitor in the report, a solar block, and no figures of the panel's day\n");
  // The link never answered: no poll succeeded.
  wipeFlash();
  start(0, false);
  gSolarManager._data.communicationOk = false;
  gSolarManager._data.consecutiveErrors = 9;
  gNow += 86400.0;
  gMillis = 1440 * kMin;
  reportPass(true);
  printNotes("the link down all day");
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"panel\"") == std::string::npos);
    CHECK(gNotes[0].json.find("\"solar\":{\"commOk\":0,\"scInit\":1,\"errs\":9,") != std::string::npos);
    CHECK(gNotes[0].json.find("\"p\":0,\"m\":false,") != std::string::npos);
    CHECK(gNotes[0].json.find("\"sensors\":[],\"_sv\"") != std::string::npos);
    CHECK(gNotes[0].json.find("\"v\":") == std::string::npos);  // no voltage either
  }

  // The flash copy holds most of a day and does not open at the start. The report comes before
  // the first poll, and makes no try of its own while the charger is polled.
  wipeFlash();
  start(0, false);
  {
    FILE *fp = fopen(hostPath(kFile).c_str(), "wb");
    const char *copy = "{\"ver\":1,\"seen\":80000,\"sun\":30000,\"vMax\":18.4,\"wMax\":39.6,\"dark\":0,\"al\":0,\"rep\":0,\"dV\":0,\"dSun\":0}";
    fwrite(copy, 1, strlen(copy), fp);
    fclose(fp);
  }
  gPanelDayReady = false;
  gPanelDayLoadTries = 0;
  gOpensToFail = 1;
  panelDayReady();  // setup(): not read
  CHECK(!gPanelDayReady);
  gSolarManager._data.communicationOk = true;
  gSolarManager._data.batteryVoltage = 12.9f;
  reportPass(true);
  printNotes("the flash copy not read yet");
  CHECK_TEXT(flash(), "{\"ver\":1,\"seen\":80000,\"sun\":30000,\"vMax\":18.4,\"wMax\":39.6,\"dark\":0,\"al\":0,\"rep\":0,\"dV\":0,\"dSun\":0}");
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"panel\"") == std::string::npos);
  }
  // The copy's day ended with that report (the fourth check; before, it ran on into the next
  // one). The poll that reads the copy drops it, with one write, and the next report has its
  // own day alone: ten hours of sun and the night after.
  CHECK_NUM(gWrites, 0);
  poll(kMin, kSunB, kSunP, kSunA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flash(), "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":0,\"al\":0,\"rep\":0,\"dV\":0,\"dSun\":0}");
  gNotes.clear();
  day(2 * kMin, 600);
  reportPass(true);
  printNotes("the day after a report that the flash copy missed");
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"panel\":{\"seen\":1440,\"sun\":600,\"vMax\":18.4,\"wMax\":39.6,\"wh\":") != std::string::npos);
  }
}

// The reports of several parts, which the loop's condition for the first part must leave as
// they are.
static void testManyMonitors() {
  printf("== MANY: eight monitors with long names, all in the daily report; two alarms latched\n");
  wipeFlash();
  start(8, true);
  for (uint8_t i = 0; i < 8; ++i) {
    snprintf(gConfig.monitors[i].name, sizeof(gConfig.monitors[i].name), "North battery tank no %u", (unsigned)(i + 1));
  }
  gMonitorState[2].highAlarmLatched = true;
  gMonitorState[6].lowAlarmLatched = true;
  day(kMin, 600);
  reportPass(true);
  printNotes("after the report");
  CHECK(gNotes.size() >= 2);
  unsigned sensors = 0;
  for (size_t n = 0; n < gNotes.size(); ++n) {
    JsonDocument doc;
    deserializeJson(doc, gNotes[n].json);
    CHECK_NUM(doc["p"] | 99, n);
    CHECK((doc["m"] | false) == (n + 1 < gNotes.size()));
    CHECK(gNotes[n].sync == (n + 1 == gNotes.size()));
    CHECK(doc["solar"].is<JsonObject>() == (n == 0));
    sensors += (unsigned)doc["sensors"].as<JsonArray>().size();
  }
  CHECK_NUM(sensors, 8);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);

  printf("== MANY: eight monitors, only the last one in the daily report\n");
  wipeFlash();
  start(8, false);
  gConfig.monitors[7].enableDailyReport = true;
  day(kMin, 600);
  reportPass(true);
  printNotes("after the report");
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"sensors\":[{\"n\":\"Tank 8\",\"k\":8,") != std::string::npos);
    CHECK(gNotes[0].json.find("\"m\":false") != std::string::npos);
  }
}

// What the first part of a report says of the Notecard's link: the signal, only when it is weak, and
// the longest time without contact with Notehub since the last report, once that is over. The signal
// is asked for once in a report, however many parts it has. A report that ran out of memory leaves
// the time without contact to the next one.
static void testLinkInTheReport() {
  printf("== the signal and the time without contact with Notehub, in the first part alone\n");
  const unsigned long h = 60 * kMin;
  for (int weak = 0; weak <= 1; ++weak) {
    wipeFlash();
    start(8, true);
    gSignalWeak = weak == 1;
    // Notehub is reached at 1 h, and then not again before 16 h: 14 h without contact at the looks
    // between, over the 3 h after which the Notecard is late. From 16 h on it is out of contact
    // again, for another reason, which is not that of the time that the report tells of.
    CHECK_NUM(gNotecardLink.look(0, false, 1000, 60), notecardlink::STEP_NONE);
    for (unsigned long i = 1; i <= 16; ++i) {
      if (i == 15) gNotecardLink.heardWhy("{network}{no-coverage}");
      gNotecardLink.look(i * h, false, i < 16 ? 1100 : 1200, 60);
    }
    CHECK_NUM(gNotecardLink.gapMinutes(), 14 * 60);
    for (unsigned long i = 17; i <= 20; ++i) gNotecardLink.look(i * h, false, 1200, 60);
    gNotecardLink.heardWhy("{extended-network-failure}");
    CHECK(gNotecardLink.late());
    reportPass(true);
    printNotes(weak == 1 ? "weak signal" : "good signal");
    CHECK(gNotes.size() >= 2);
    CHECK_NUM(gSignalReads, 1);
    for (size_t n = 0; n < gNotes.size(); ++n) {
      const std::string &json = gNotes[n].json;
      CHECK((json.find("\"sig\":{\"bars\":1,\"rssi\":-89,\"rsrp\":-112,\"rsrq\":-14,\"rat\":\"lte\"},") != std::string::npos) ==
            (n == 0 && weak == 1));
      CHECK((json.find("\"sig\"") != std::string::npos) == (n == 0 && weak == 1));
      CHECK((json.find("\"link\":{\"gap\":840,\"why\":\"{network}{no-coverage}\"},") != std::string::npos) == (n == 0));
      CHECK((json.find("\"link\"") != std::string::npos) == (n == 0));
    }
    // It is told: the next report has nothing of it.
    CHECK_NUM(gNotecardLink.gapMinutes(), 0);
    CHECK_TEXT(gNotecardLink.gapWhy(), "");
    CHECK_TEXT(gNotecardLink.why(), "{extended-network-failure}");
    gNotes.clear();
    gRequests.clear();
    reportPass(true);
    CHECK(!gNotes.empty() && gNotes[0].json.find("\"link\"") == std::string::npos);
  }

  // A figure of the signal that the Notecard did not give is left out, and so is all of it without
  // a reading.
  wipeFlash();
  start(1, true);
  gSignal = {1, 0, -112, 0, ""};
  reportPass(true);
  CHECK(!gNotes.empty() && gNotes[0].json.find("\"sig\":{\"bars\":1,\"rsrp\":-112},") != std::string::npos);
  wipeFlash();
  start(1, true);
  gSignalWeak = false;
  gSignal = {0, 0, 0, 0, ""};
  reportPass(true);
  CHECK(!gNotes.empty() && gNotes[0].json.find("\"sig\"") == std::string::npos);

  // A time without contact that lasts still when a report is made: that report does not tell of it,
  // and the one after its end does, with the codes that the Notecard gave during it and the restart
  // that it took.
  wipeFlash();
  start(1, true);
  gNotecardLink.look(0, true, 1000, 60);
  for (unsigned long i = 1; i <= 30; ++i) {
    if (gNotecardLink.look(i * h, false, 1000, 60) == notecardlink::STEP_SYNC) {
      gNotecardLink.heardWhy("{network}");
    }
    if (i == 25) {
      CHECK(gNotecardLink.late());
      gNotes.clear();
      gRequests.clear();
      reportPass(true);
      CHECK(!gNotes.empty() && gNotes[0].json.find("\"link\"") == std::string::npos);
      CHECK_TEXT(gNotecardLink.why(), "{network}");
    }
  }
  gNotecardLink.look(31 * h, true, 2000, 60);
  // The report's first try has no memory, and tells of nothing: the next one does.
  gNotes.clear();
  gRequests.clear();
  heapLeft(0);
  reportPass(true);
  heapLeft(-1);
  CHECK(gNotes.empty() && gDailyReportGivenUp);
  CHECK_NUM(gNotecardLink.gapMinutes(), 30 * 60);
  CHECK_TEXT(gNotecardLink.gapWhy(), "{network}");
  gMillis += DAILY_REPORT_RETRY_MS;
  reportPass(true);
  CHECK(!gNotes.empty() &&
        gNotes[0].json.find("\"link\":{\"gap\":1800,\"rst\":1,\"why\":\"{network}\"},") != std::string::npos);
  CHECK_NUM(gNotecardLink.gapMinutes(), 0);
  CHECK_NUM(gNotecardLink.gapRestarts(), 0);
  CHECK_TEXT(gNotecardLink.gapWhy(), "");
  gRequests.clear();

  // Nor is it told by a report whose first part is lost, as neither the Notecard nor the note buffer
  // took it, or by one that goes out under the device label, which the server does not take: the next
  // report under the UID tells of it. With a solar block in the report and without one.
  char uidBefore[sizeof(gDeviceUID)];
  memcpy(uidBefore, gDeviceUID, sizeof(gDeviceUID));
  enum { PART_LOST, UNDER_THE_LABEL, UNTOLD_WAYS };
  for (const bool block : {true, false}) {
    for (int way = 0; way < UNTOLD_WAYS; ++way) {
      wipeFlash();
      start(1, true);
      gConfig.solarCharger.includeInDailyReport = block;
      gSignalWeak = false;
      CHECK_NUM(gNotecardLink.look(0, false, 1000, 60), notecardlink::STEP_NONE);
      for (unsigned long i = 1; i <= 16; ++i) {
        if (i == 15) gNotecardLink.heardWhy("{network}{no-coverage}");
        gNotecardLink.look(i * h, false, i < 16 ? 1100 : 1200, 60);
      }
      CHECK_NUM(gNotecardLink.gapMinutes(), 14 * 60);
      if (way == PART_LOST) {
        gLostParts = {0};
      } else {
        strcpy(gDeviceUID, "dev:Silas tank");
        gConfig.deviceUid[0] = '\0';
      }
      gNotes.clear();
      gRequests.clear();
      sendDailyReport();
      // The part said it, to nobody.
      const std::string unheard = way == PART_LOST ? (gLostNotes.size() == 1 ? gLostNotes[0] : "") : gNotes.size() == 1 ? gNotes[0].json : "";
      CHECK(unheard.find("\"link\":{\"gap\":840,\"why\":\"{network}{no-coverage}\"},") != std::string::npos);
      CHECK_NUM(gNotecardLink.gapMinutes(), 14 * 60);
      CHECK_TEXT(gNotecardLink.gapWhy(), "{network}{no-coverage}");
      // (The report with a solar block asked the Notecard for the UID, which it did not give.)
      const bool asked = way == UNDER_THE_LABEL && block;
      CHECK_NUM(gRequests.size(), asked ? 1 : 0);
      gRequestsExpected += asked ? 1 : 0;
      gLostParts.clear();
      memcpy(gDeviceUID, uidBefore, sizeof(gDeviceUID));
      strcpy(gConfig.deviceUid, uidBefore);
      gNotes.clear();
      gRequests.clear();
      sendDailyReport();
      CHECK_NUM(gNotes.size(), 1);
      CHECK(!gNotes.empty() && gNotes[0].json.find("\"link\":{\"gap\":840,\"why\":\"{network}{no-coverage}\"},") != std::string::npos);
      CHECK_NUM(gNotecardLink.gapMinutes(), 0);
      CHECK_TEXT(gNotecardLink.gapWhy(), "");
      CHECK_NUM(gRequests.size(), 0);
    }
  }
}

// The report of a client with monitors and without a solar block goes as it always did, and no
// block is made for it. solarBlockInDailyReport() decides on the block for the report's start
// and for the block's maker: by the configuration, not by whether the reader's library came up.
static void testMonitorsWithoutSolarBlock() {
  printf("== one monitor in the daily report; no SunSaver configured\n");
  wipeFlash();
  start(1, true);
  gConfig.solarCharger.enabled = false;
  gSolarManager._config = gConfig.solarCharger;
  gSolarManager._initialized = false;
  gNow += 86400.0;
  gMillis = 1440 * kMin;
  reportPass(true);
  printNotes("no SunSaver");
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].file, DAILY_FILE);
    CHECK(gNotes[0].sync);
    CHECK(gNotes[0].json.find("\"solar\"") == std::string::npos);
    CHECK(gNotes[0].json.find("\"panel\"") == std::string::npos);
    CHECK(gNotes[0].json.find("\"sensors\":[{\"n\":\"Tank 1\",\"k\":1,") != std::string::npos);
    CHECK(gNotes[0].json.find("\"m\":false") != std::string::npos);
  }
  CHECK_NUM(gSchedules, 1);
  CHECK(gMonitorState[0].lastDailySentValue == 40.0f);

  printf("== one monitor in the daily report; a SunSaver that is read and left out of the report\n");
  wipeFlash();
  start(1, true);
  gConfig.solarCharger.includeInDailyReport = false;
  gSolarManager._config = gConfig.solarCharger;
  day(kMin, 600);
  CHECK(gPanelWatch.today().seenSec >= 86000);
  reportPass(true);
  printNotes("SunSaver read, includeInDailyReport off");
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"solar\"") == std::string::npos);
    CHECK(gNotes[0].json.find("\"panel\"") == std::string::npos);
    CHECK(gNotes[0].json.find("\"sensors\":[{\"n\":\"Tank 1\",\"k\":1,") != std::string::npos);
  }
  // The day ends with the report all the same.
  CHECK_NUM(gPanelWatch.today().seenSec, 0);

  printf("== a SunSaver that is configured and whose library never came up; no monitors, then one\n");
  for (uint8_t monitors = 0; monitors <= 1; ++monitors) {
    wipeFlash();
    start(monitors, true);
    gSolarManager._initialized = false;
    gNow += 86400.0;
    gMillis = 1440 * kMin;
    reportPass(true);
    printNotes(monitors == 0 ? "library down, no monitors" : "library down, one monitor");
    CHECK_NUM(gNotes.size(), 1);
    if (gNotes.size() == 1) {
      // The block says so, where no block would look like a charger that is switched off.
      CHECK(gNotes[0].json.find("\"solar\":{\"commOk\":0,\"scInit\":0,\"chg\":{},\"at\":1796486430" + ran() + "}") != std::string::npos);
      CHECK(gNotes[0].json.find("\"panel\"") == std::string::npos);
      CHECK((gNotes[0].json.find("\"sensors\":[]") != std::string::npos) == (monitors == 0));
    }
  }
}

// The charger is switched on in the settings and its library did not come up: no poll is made,
// and the report has its solar block all the same. The end of the report goes by the polls (the
// third reading), where it went by the setting. The day that the flash copy brought back is in
// the first report and ends with it, and the reports after that have nothing to end and write
// nothing. A copy that did not read at the start is tried by each report, as no poll tries it:
// its day was not in that report, and ends with it.
static void putFlash(const char *text) {
  FILE *fp = fopen(hostPath(kFile).c_str(), "wb");
  fwrite(text, 1, strlen(text), fp);
  fclose(fp);
}
static void testLibraryDownAndTheFlashCopy() {
  printf("== the library never came up; the flash copy holds most of a day\n");
  const char *const copy = "{\"ver\":1,\"seen\":80000,\"sun\":30000,\"vMax\":18.4,\"wMax\":39.6,\"dark\":0,\"al\":0,\"rep\":0,\"dV\":0,\"dSun\":0}";
  const char *const ended = "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":0,\"al\":0,\"rep\":0,\"dV\":0,\"dSun\":0}";
  wipeFlash();
  putFlash(copy);
  start(0, false);  // setup() reads the copy
  CHECK(gPanelDayReady);
  CHECK_NUM(gPanelWatch.today().seenSec, 80000);
  gSolarManager._initialized = false;
  CHECK(!gSolarManager.isEnabled());
  gNow += 86400.0;
  gMillis = 1440 * kMin;
  reportPass(true);
  printNotes("library down, the copy read at the start");
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"solar\":{\"commOk\":0,\"scInit\":0,"
                              "\"panel\":{\"seen\":1333,\"sun\":500,\"vMax\":18.4,\"wMax\":39.6},\"chg\":{},\"at\":1796486430" + ran() + "}") != std::string::npos);
  }
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(dayOf(flash()), ended);
  // The next two reports: the block without a day, and no write.
  for (const char *at : {"1796572830", "1796659230"}) {
    gNotes.clear();
    gNow += 86400.0;
    gMillis += 1440 * kMin;
    reportPass(true);
    CHECK_NUM(gNotes.size(), 1);
    if (gNotes.size() == 1) {
      CHECK(gNotes[0].json.find(std::string("\"solar\":{\"commOk\":0,\"scInit\":0,\"chg\":{},\"at\":") + at + ran() + "}") != std::string::npos);
    }
  }
  CHECK_NUM(gWrites, 1);

  printf("== the library never came up; the flash copy does not open at the start\n");
  wipeFlash();
  putFlash(copy);
  start(0, false);
  gPanelWatch = panelday::Watch();
  gPanelDayReady = false;
  gPanelDayLoadTries = 0;
  gPanelDayCopyDarkSec = 0;
  gOpensToFail = 1;
  panelDayReady();  // setup(): not read
  CHECK(!gPanelDayReady);
  gSolarManager._initialized = false;
  gNow += 86400.0;
  gMillis = 1440 * kMin;
  reportPass(true);
  printNotes("library down, the copy read by the report");
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"solar\":{\"commOk\":0,\"scInit\":0,\"chg\":{},\"at\":1796486430" + ran() + "}") != std::string::npos);
    CHECK(gNotes[0].json.find("\"panel\"") == std::string::npos);
  }
  CHECK(gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 1);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flash(), ended);
  gNotes.clear();
  gNow += 86400.0;
  gMillis += 1440 * kMin;
  reportPass(true);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"panel\"") == std::string::npos);
  }
  CHECK_NUM(gWrites, 1);

  // The copy opens neither at the start nor at the first two reports, and then the library
  // comes up (the fourth check). The first poll reads the copy: its day ended with those
  // reports, and the report of the day after has that day alone. (Before, the copy's 1333
  // minutes were in it too.)
  printf("== the library came up after two reports; the flash copy read at the first poll\n");
  wipeFlash();
  putFlash(copy);
  start(0, false);
  gPanelWatch = panelday::Watch();
  gPanelDayReady = false;
  gPanelDayLoadTries = 0;
  gPanelDayCopyDarkSec = 0;
  gOpensToFail = 3;
  panelDayReady();  // setup(): not read
  gSolarManager._initialized = false;
  for (const char *at : {"1796486430", "1796572830"}) {
    gNotes.clear();
    gNow += 86400.0;
    gMillis += 1440 * kMin;
    reportPass(true);
    CHECK_NUM(gNotes.size(), 1);
    if (gNotes.size() == 1) {
      CHECK(gNotes[0].json.find(std::string("\"solar\":{\"commOk\":0,\"scInit\":0,\"chg\":{},\"at\":") + at + ran() + "}") != std::string::npos);
    }
  }
  CHECK(!gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 3);
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(flash(), copy);
  gSolarManager._initialized = true;
  CHECK(gSolarManager.isEnabled());
  gNotes.clear();
  const unsigned long from = gMillis + kMin;
  poll(from, kDarkB, kDarkP, kDarkA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 3);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flash(), ended);
  day(from + kMin, 600);
  reportPass(true);
  printNotes("library up after two reports, the copy read at the first poll");
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"panel\":{\"seen\":1440,\"sun\":600,\"vMax\":18.4,\"wMax\":39.6,\"wh\":") != std::string::npos);
  }
}

// After a report the battery's lowest and highest of the day start over, so that the next
// report covers its own day and not the time since the start.
static void testDayRangeStartsOver() {
  printf("== the battery's range of the day starts over with each report\n");
  wipeFlash();
  start(0, false);
  const unsigned long ms = day(kMin, 600) + kMin;  // the battery between 12.6 V and 13.2 V
  gBatteryData.voltageMin = 12.1f;
  gBatteryData.voltageMax = 13.3f;
  reportPass(true);
  CHECK(gBatteryData.voltageMin == 0.0f);
  CHECK(gBatteryData.voltageMax == 0.0f);
  CHECK(!gSolarManager._data.dailyStatsSeeded);
  // The second day's battery stays at 12.9 V.
  for (unsigned i = 0; i < 1440; ++i) {
    poll(ms + (unsigned long)i * kMin, 12.9f, kDarkP, kDarkA);
    gNow += 60.0;
  }
  reportPass(true);
  printNotes("two days");
  std::vector<std::string> daily;
  for (const Note &note : gNotes) {
    if (note.file == DAILY_FILE) daily.push_back(note.json);
  }
  CHECK_NUM(daily.size(), 2);
  if (daily.size() == 2) {
    CHECK(daily[0].find("\"bvMin\":12.6,\"bvMax\":13.2,") != std::string::npos);
    CHECK(daily[1].find("\"bvMin\":12.9,\"bvMax\":12.9,") != std::string::npos);
  }
}

// ---------------------------------------------------------------------------------------------
// Round 9: the battery's day takes the readings made after the report
// ---------------------------------------------------------------------------------------------
// The battery monitor on, and in the daily report.
static void batteryMonitorOn() {
  gConfig.batteryMonitor.enabled = true;
  gConfig.batteryMonitor.includeInDailyReport = true;
  gConfig.batteryMonitor.normalVoltage = 12.2f;
  gConfig.batteryMonitor.highVoltage = 14.8f;
}
// The Vin divider on, at its defaults (22 and 47 kOhm).
static void vinMonitorOn() {
  initVinMonitorConfig(&gConfig.vinMonitor);
  gConfig.vinMonitor.enabled = true;
}
// loop()'s battery poll at `ms`: the battery's voltage sampled, which is the last reading of its
// source (getEffectiveBatteryVoltage()).
static void batteryPoll(unsigned long ms) {
  gMillis = ms;
  CHECK(pollBatteryVoltage(gBatteryData, gConfig.batteryMonitor));
}
// loop()'s Vin poll at `ms`, the pin at `volts` of battery: the sketch's own reader puts it in
// gVinVoltage, as loop() does.
static void vinRead(unsigned long ms, float volts) {
  gMillis = ms;
  const float ratio = vinDividerRatio(&gConfig.vinMonitor);
  gAnalogRaw = (int)lroundf(volts * ratio * VIN_MONITOR_ADC_MAX / VIN_MONITOR_ADC_REF_VOLTAGE);
  const int readsBefore = gAnalogReads;
  gVinVoltage = readVinDividerVoltage();
  CHECK_NUM(gAnalogReads, readsBefore + 8);  // it read the pin: 8 samples
  CHECK(fabsf(gVinVoltage - volts) < 0.006f);
}
// The battery block of the last daily report's first part ("(none)" for none, "(no block)" for a
// part without one).
static std::string batteryBlock() {
  for (size_t n = gNotes.size(); n-- > 0;) {
    if (gNotes[n].file != DAILY_FILE) continue;
    TestJsonDocument doc;
    if (deserializeJson(doc, gNotes[n].json) || (doc["p"] | -1) != 0) continue;
    if (doc["battery"].isNull()) return "(no block)";
    std::string text;
    serializeJson(doc["battery"], text);
    return text;
  }
  return "(none)";
}
// The solar block's lowest and highest battery voltage of the day, as the last report's first part
// has them ("(none)" without the two).
static std::string solarRange() {
  for (size_t n = gNotes.size(); n-- > 0;) {
    if (gNotes[n].file != DAILY_FILE) continue;
    TestJsonDocument doc;
    if (deserializeJson(doc, gNotes[n].json) || (doc["p"] | -1) != 0) continue;
    if (doc["solar"]["bvMin"].isNull() || doc["solar"]["bvMax"].isNull()) return "(none)";
    char text[48];
    snprintf(text, sizeof(text), "%.2f..%.2f", doc["solar"]["bvMin"].as<double>(), doc["solar"]["bvMax"].as<double>());
    return text;
  }
  return "(none)";
}
// Whether a reading of the divider is the one asked for (to the pin's step, 3.6 mV).
static bool near(float got, float want) { return fabsf(got - want) < 0.006f; }
// A report at `ms`, out at once.
static void reportAt(unsigned long ms) {
  gMillis = ms;
  gNotes.clear();
  gRequests.clear();
  reportPass(true);
  CHECK(!gDailyReportGivenUp);
}

static void testBatteryDayAfterReport() {
  printf("== the battery's day takes the readings made after the report\n");
  const unsigned long h = 60 * kMin;

  // The review's case. The charger is read once an hour, and the battery monitor samples every 5
  // minutes what the charger's last read gave. 11 V at the read before the report.
  wipeFlash();
  start(0, false);
  batteryMonitorOn();
  gConfig.solarCharger.pollIntervalSec = 3600;
  gSolarManager._config = gConfig.solarCharger;
  poll(h, 11.0f, kDarkP, kDarkA);
  batteryPoll(h + 5 * kMin);  // the client's first day: the first sample since the start sets it
  CHECK(gBatteryDayFresh);
  CHECK(gBatteryData.voltageMin == 11.0f && gBatteryData.voltageMax == 11.0f);
  reportAt(h + 10 * kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":11,\"src\":\"mppt\",\"vMin\":11,\"vMax\":11}");
  // The day starts over: nothing in it yet, and the charger's read that it began after.
  CHECK(!gBatteryDayFresh);
  CHECK(gBatteryData.voltageMin == 0.0f && gBatteryData.voltageMax == 0.0f);
  CHECK_NUM(gBatteryDayMpptRead, h);
  CHECK_NUM(gBatteryDayVinRead, 0);
  // Samples after the report and before the charger's next read are its 11 V of before. They
  // stand in for the day until a reading made after the report comes.
  batteryPoll(h + 15 * kMin);
  batteryPoll(h + 20 * kMin);
  CHECK(!gBatteryDayFresh);
  CHECK(gBatteryData.voltage == 11.0f);
  CHECK(gBatteryData.voltageMin == 11.0f && gBatteryData.voltageMax == 11.0f);
  // The charger's next read, 13 V, and every read after it at 13 V or more: the day starts over at
  // the first sample of them, and the 11 V is not in it.
  poll(2 * h, 13.0f, kSunP, kSunA);
  batteryPoll(2 * h + 5 * kMin);
  CHECK(gBatteryDayFresh);
  CHECK(gBatteryData.voltageMin == 13.0f && gBatteryData.voltageMax == 13.0f);
  batteryPoll(2 * h + 10 * kMin);  // the same read again
  poll(3 * h, 13.4f, kSunP, kSunA);
  batteryPoll(3 * h + 5 * kMin);
  poll(4 * h, 13.1f, kSunP, kSunA);
  batteryPoll(4 * h + 5 * kMin);
  CHECK(gBatteryData.voltageMin == 13.0f && gBatteryData.voltageMax == 13.4f);
  reportAt(4 * h + 10 * kMin);
  // The battery's range is the charger's own for the day (the solar block's bvMin and bvMax).
  CHECK_TEXT(batteryBlock(), "{\"v\":13.1,\"src\":\"mppt\",\"vMin\":13,\"vMax\":13.4}");
  CHECK_TEXT(solarRange(), "13.00..13.40");
  CHECK_NUM(gBatteryDayMpptRead, 4 * h);

  // A report before any reading made after the one before it: the day's figures are those of the
  // samples of the reading of before, as the solar block's are the charger's last voltage.
  batteryPoll(4 * h + 15 * kMin);
  reportAt(4 * h + 20 * kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":13.1,\"src\":\"mppt\",\"vMin\":13.1,\"vMax\":13.1}");
  CHECK_TEXT(solarRange(), "13.10..13.10");
  // ... and one right after it, before any sample of loop(): the report's own sample of the
  // charger's read of before stands in (round 9's second pass).
  reportAt(4 * h + 25 * kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":13.1,\"src\":\"mppt\",\"vMin\":13.1,\"vMax\":13.1}");
  CHECK(!gBatteryDayFresh);

  // A reading made after the report that is sampled after a sample of the one before: it starts
  // the day over, also when the old reading was lower or higher than every new one.
  batteryPoll(4 * h + 30 * kMin);  // the 13.1 V of before
  poll(5 * h, 12.7f, kDarkP, kDarkA);
  batteryPoll(5 * h + 5 * kMin);
  CHECK(gBatteryData.voltageMin == 12.7f && gBatteryData.voltageMax == 12.7f);
  poll(6 * h, 12.8f, kDarkP, kDarkA);
  batteryPoll(6 * h + 5 * kMin);
  reportAt(6 * h + 10 * kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":12.8,\"src\":\"mppt\",\"vMin\":12.7,\"vMax\":12.8}");
  CHECK_TEXT(solarRange(), "12.70..12.80");

  // The Vin divider as the source: no charger. A report needs a monitor then.
  wipeFlash();
  start(1, true);
  batteryMonitorOn();
  vinMonitorOn();
  gSolarManager._initialized = false;
  vinRead(kMin, 12.2f);
  CHECK_NUM(gVinReadCount, 1);
  batteryPoll(2 * kMin);
  CHECK(gBatteryDayFresh);
  reportAt(3 * kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":12.2,\"src\":\"vin-divider\",\"vMin\":12.2,\"vMax\":12.2}");
  CHECK_NUM(gBatteryDayVinRead, 1);
  CHECK_NUM(gBatteryDayMpptRead, 0);
  batteryPoll(4 * kMin);  // the divider's reading of before
  CHECK(!gBatteryDayFresh);
  CHECK(near(gBatteryData.voltageMin, 12.2f) && near(gBatteryData.voltageMax, 12.2f));
  vinRead(5 * kMin, 12.6f);
  batteryPoll(10 * kMin);
  CHECK(gBatteryDayFresh);
  CHECK(near(gBatteryData.voltageMin, 12.6f) && near(gBatteryData.voltageMax, 12.6f));
  vinRead(10 * kMin, 12.4f);
  batteryPoll(15 * kMin);
  CHECK(near(gBatteryData.voltageMin, 12.4f) && near(gBatteryData.voltageMax, 12.6f));
  reportAt(16 * kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":12.4,\"src\":\"vin-divider\",\"vMin\":12.4,\"vMax\":12.6}");
  CHECK_NUM(gBatteryDayVinRead, 3);

  // The source changes within the day. The charger's read after the report goes in; then the
  // charger stops answering, and the divider's reading, made before the report, is the battery's
  // voltage (for the alerts and the power state) but not one of the day; its next reading is.
  wipeFlash();
  start(0, false);
  batteryMonitorOn();
  vinMonitorOn();
  vinRead(kMin, 11.8f);
  poll(2 * kMin, 12.5f, kDarkP, kDarkA);
  batteryPoll(3 * kMin);
  CHECK(gBatteryData.voltage == 12.5f && gBatteryDayFresh);
  reportAt(4 * kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":12.5,\"src\":\"mppt\",\"vMin\":12.5,\"vMax\":12.5}");
  CHECK_NUM(gBatteryDayMpptRead, 2 * kMin);
  CHECK_NUM(gBatteryDayVinRead, 1);
  poll(h, 12.8f, kDarkP, kDarkA);
  batteryPoll(h + kMin);
  CHECK(gBatteryDayFresh);
  CHECK(gBatteryData.voltageMin == 12.8f && gBatteryData.voltageMax == 12.8f);
  gSolarManager._data.communicationOk = false;
  batteryPoll(h + 6 * kMin);
  CHECK(near(gBatteryData.voltage, 11.8f));
  CHECK_TEXT(gBatteryData.mode, "vin-divider");
  CHECK(gBatteryData.voltageMin == 12.8f && gBatteryData.voltageMax == 12.8f);
  vinRead(h + 7 * kMin, 11.9f);
  batteryPoll(h + 11 * kMin);
  CHECK(near(gBatteryData.voltageMin, 11.9f) && gBatteryData.voltageMax == 12.8f);
  // ... and back: a charger that answers again with a read made since the report.
  poll(2 * h, 13.2f, kSunP, kSunA);
  batteryPoll(2 * h + kMin);
  CHECK(gBatteryData.voltageMax == 13.2f && near(gBatteryData.voltageMin, 11.9f));
  reportAt(2 * h + 2 * kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":13.2,\"src\":\"mppt\",\"vMin\":11.9,\"vMax\":13.2}");

  // Polls that fail after the report: the charger still counts as answering until its fifth in a
  // row (SOLAR_COMM_FAILURE_THRESHOLD), with the read of before, which is not one of the new day.
  wipeFlash();
  start(0, false);
  batteryMonitorOn();
  poll(kMin, 12.0f, kDarkP, kDarkA);
  batteryPoll(2 * kMin);
  reportAt(3 * kMin);
  for (unsigned i = 1; i <= 4; ++i) {  // as SolarManager::readRegisters() leaves a poll that failed
    gSolarManager._data.lastPollOk = false;
    gSolarManager._data.consecutiveErrors = (uint8_t)i;
    batteryPoll((3 + i) * kMin);
  }
  CHECK(gSolarManager.isCommunicationOk());
  CHECK(!gBatteryDayFresh && gBatteryData.voltageMin == 12.0f && gBatteryData.voltageMax == 12.0f);
  poll(10 * kMin, 12.3f, kDarkP, kDarkA);
  batteryPoll(11 * kMin);
  CHECK(gBatteryDayFresh && gBatteryData.voltageMin == 12.3f && gBatteryData.voltageMax == 12.3f);

  // Round 9's second pass (the readers): each report samples the battery itself when its source
  // answers. A report soon after another, after the charger's next read and before loop()'s next
  // sample, gives that read, and the day's figures start over with it. (Before, it gave the 11 V
  // of before the first report, which only stood in.)
  wipeFlash();
  start(0, false);
  batteryMonitorOn();
  gConfig.solarCharger.pollIntervalSec = 3600;
  gSolarManager._config = gConfig.solarCharger;
  poll(h, 11.0f, kDarkP, kDarkA);
  batteryPoll(h + 5 * kMin);
  reportAt(h + 10 * kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":11,\"src\":\"mppt\",\"vMin\":11,\"vMax\":11}");
  batteryPoll(h + 15 * kMin);  // the 11 V of before stands in
  CHECK(!gBatteryDayFresh && gBatteryData.voltageMin == 11.0f);
  poll(h + 20 * kMin, 13.0f, kSunP, kSunA);
  reportAt(h + 22 * kMin);  // loop()'s next sample is at h + 25 min
  CHECK_TEXT(batteryBlock(), "{\"v\":13,\"src\":\"mppt\",\"vMin\":13,\"vMax\":13}");
  CHECK_TEXT(solarRange(), "13.00..13.00");
  CHECK(!gBatteryDayFresh);
  CHECK_NUM(gBatteryDayMpptRead, h + 20 * kMin);
  // The last read before a report is in that report's figures, also when loop() had not sampled
  // it: here the charger's read a minute before the report, lower than any other of the day.
  poll(2 * h, 12.8f, kSunP, kSunA);
  batteryPoll(2 * h + 5 * kMin);
  poll(3 * h, 10.5f, kDarkP, kDarkA);
  reportAt(3 * h + kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":10.5,\"src\":\"mppt\",\"vMin\":10.5,\"vMax\":12.8}");
  CHECK_TEXT(solarRange(), "10.50..12.80");
  // ... and in the next day it stands in, until the charger's next read.
  batteryPoll(3 * h + 5 * kMin);
  CHECK(!gBatteryDayFresh && gBatteryData.voltageMin == 10.5f && gBatteryData.voltageMax == 10.5f);
  // The same with the divider, which loop() reads after it samples the battery.
  wipeFlash();
  start(1, true);
  batteryMonitorOn();
  vinMonitorOn();
  gSolarManager._initialized = false;
  vinRead(kMin, 12.4f);
  batteryPoll(6 * kMin);
  vinRead(6 * kMin, 12.9f);
  batteryPoll(11 * kMin);
  vinRead(11 * kMin, 12.1f);  // after loop()'s sample of that pass
  reportAt(11 * kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":12.1,\"src\":\"vin-divider\",\"vMin\":12.1,\"vMax\":12.9}");
  CHECK_NUM(gBatteryDayVinRead, 3);
  batteryPoll(16 * kMin);
  CHECK(!gBatteryDayFresh && near(gBatteryData.voltageMin, 12.1f) && near(gBatteryData.voltageMax, 12.1f));
  // The divider's reading is kept by the sketch's reader itself, not only by its callers.
  gVinVoltage = 0.0f;
  gMillis = 17 * kMin;
  gAnalogRaw = (int)lroundf(12.7f * vinDividerRatio(&gConfig.vinMonitor) * VIN_MONITOR_ADC_MAX / VIN_MONITOR_ADC_REF_VOLTAGE);
  const float kept = readVinDividerVoltage();
  CHECK(near(kept, 12.7f) && gVinVoltage == kept);
  CHECK_NUM(gVinReadCount, 4);
  batteryPoll(18 * kMin);
  CHECK(gBatteryDayFresh && near(gBatteryData.voltageMin, 12.7f) && near(gBatteryData.voltageMax, 12.7f));
  // ... and a reading of a divider that is off is kept too (0), and counts: the battery then has
  // no source. (No caller reads a divider that is off: this is what the reader would do.)
  gConfig.vinMonitor.enabled = false;
  const int readsBefore = gAnalogReads;
  CHECK(readVinDividerVoltage() == 0.0f && gVinVoltage == 0.0f);
  CHECK_NUM(gAnalogReads, readsBefore);
  CHECK_NUM(gVinReadCount, 5);
  gConfig.vinMonitor.enabled = true;

  // Round 9's third pass (the readers): the config update's own block for the divider, turning it
  // off and on again after a report. Off, the battery has no divider; on again, the divider is a
  // source only with its next reading, which starts the day over (the block sets the reading of
  // before to 0, and does not count it).
  wipeFlash();
  start(1, true);
  batteryMonitorOn();
  vinMonitorOn();
  gSolarManager._initialized = false;
  vinRead(kMin, 12.2f);
  batteryPoll(2 * kMin);
  reportAt(3 * kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":12.2,\"src\":\"vin-divider\",\"vMin\":12.2,\"vMax\":12.2}");
  CHECK_NUM(gBatteryDayVinRead, 1);
  {
    TestJsonDocument cfg;
    cfg["vinMonitor"]["enabled"] = false;
    vinConfigUpdate(cfg);
  }
  CHECK(!gConfig.vinMonitor.enabled && gVinVoltage == 0.0f);
  CHECK_NUM(gVinReadCount, 1);
  gMillis = 4 * kMin;
  CHECK(!pollBatteryVoltage(gBatteryData, gConfig.batteryMonitor));  // no source
  {
    TestJsonDocument cfg;
    cfg["vinMonitor"]["enabled"] = true;
    vinConfigUpdate(cfg);
  }
  CHECK(gConfig.vinMonitor.enabled && gVinVoltage == 0.0f && gLastVinPollMillis == 0);
  CHECK_NUM(gVinReadCount, 1);
  gMillis = 5 * kMin;
  CHECK(!pollBatteryVoltage(gBatteryData, gConfig.batteryMonitor));  // none until its next reading
  CHECK(!gBatteryDayFresh && gBatteryData.voltageMin == 0.0f && gBatteryData.voltageMax == 0.0f);
  vinRead(6 * kMin, 12.6f);
  batteryPoll(7 * kMin);
  CHECK(gBatteryDayFresh && near(gBatteryData.voltageMin, 12.6f) && near(gBatteryData.voltageMax, 12.6f));
  reportAt(8 * kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":12.6,\"src\":\"vin-divider\",\"vMin\":12.6,\"vMax\":12.6}");
  CHECK_NUM(gBatteryDayVinRead, 2);

  // A try that is not sent for lack of memory, before the charger's next read: its own sample of
  // the read of before only stands in, and nothing starts over. The try after the next read gives
  // that read, and the day starts over with it.
  wipeFlash();
  start(0, false);
  batteryMonitorOn();
  gConfig.solarCharger.pollIntervalSec = 3600;
  gSolarManager._config = gConfig.solarCharger;
  poll(h, 11.0f, kDarkP, kDarkA);
  batteryPoll(h + 5 * kMin);
  reportAt(h + 10 * kMin);
  CHECK_NUM(gBatteryDayMpptRead, h);
  gMillis = h + 20 * kMin;
  gNotes.clear();
  heapLeft(0);
  reportPass(true);
  heapLeft(-1);
  CHECK(gNotes.empty() && gDailyReportGivenUp);
  CHECK(!gBatteryDayFresh && gBatteryData.voltageMin == 11.0f && gBatteryData.voltageMax == 11.0f);
  CHECK_NUM(gBatteryDayMpptRead, h);
  poll(2 * h, 12.6f, kDarkP, kDarkA);
  reportAt(2 * h + kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":12.6,\"src\":\"mppt\",\"vMin\":12.6,\"vMax\":12.6}");
  CHECK_NUM(gBatteryDayMpptRead, 2 * h);

  // A report whose source does not answer keeps the last sample: the charger counts as down after
  // its fifth failed poll in a row, and there is no divider. The day's figures so far stay; right
  // after a report there are none, and the block gives the last voltage alone. Once loop() has
  // sampled no source, there is no block.
  wipeFlash();
  start(0, false);
  batteryMonitorOn();
  // (First, a report before loop()'s first sample of the battery: its own sample gives the block.)
  poll(kMin, 12.3f, kDarkP, kDarkA);
  CHECK(!gBatteryData.valid);
  reportAt(kMin + 1000);
  CHECK_TEXT(batteryBlock(), "{\"v\":12.3,\"src\":\"mppt\",\"vMin\":12.3,\"vMax\":12.3}");
  poll(2 * kMin, 12.4f, kDarkP, kDarkA);
  batteryPoll(2 * kMin + 1000);
  gSolarManager._data.communicationOk = false;
  reportAt(3 * kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":12.4,\"src\":\"mppt\",\"vMin\":12.4,\"vMax\":12.4}");
  reportAt(4 * kMin);
  CHECK_TEXT(batteryBlock(), "{\"v\":12.4,\"src\":\"mppt\"}");
  CHECK(gBatteryData.valid);
  gMillis = 5 * kMin;
  CHECK(!pollBatteryVoltage(gBatteryData, gConfig.batteryMonitor));
  reportAt(6 * kMin);
  CHECK_TEXT(batteryBlock(), "(no block)");

  // millis() goes round between the charger's read that the day began after and its next one. A
  // read whose time is lower than that read's is one made since, as is any whose time differs from
  // it. Only a read 2^32 ms after it to the millisecond is taken for it (the sketch's comment at
  // batteryReadSinceDayStart()), and the read after that one is not.
  wipeFlash();
  start(0, false);
  batteryMonitorOn();
  const unsigned long round = 0x100000000UL;  // 2^32 ms
  poll(round - 30 * kMin, 11.0f, kDarkP, kDarkA);
  batteryPoll(round - 25 * kMin);
  startBatteryDay();  // as a daily report ends
  CHECK_NUM(gBatteryDayMpptRead, (uint32_t)(round - 30 * kMin));
  batteryPoll(round - 15 * kMin);
  CHECK(!gBatteryDayFresh && gBatteryData.voltageMin == 11.0f && gBatteryData.voltageMax == 11.0f);
  // The next reads are set as SolarManager::readRegisters() leaves a read, without the watch,
  // whose clock in this harness is not 32 bits wide.
  SolarData &d = gSolarManager._data;
  d.batteryVoltage = 13.0f;
  d.lastReadMillis = (uint32_t)(round + 30 * kMin);
  batteryPoll(round + 35 * kMin);
  CHECK(gBatteryDayFresh && gBatteryData.voltageMin == 13.0f && gBatteryData.voltageMax == 13.0f);
  startBatteryDay();
  CHECK_NUM(gBatteryDayMpptRead, (uint32_t)(30 * kMin));
  d.batteryVoltage = 12.0f;  // a read 2^32 ms after that one
  batteryPoll(round + 40 * kMin);
  CHECK(!gBatteryDayFresh && gBatteryData.voltageMin == 12.0f && gBatteryData.voltageMax == 12.0f);
  d.batteryVoltage = 12.5f;
  d.lastReadMillis = (uint32_t)(31 * kMin);
  batteryPoll(round + 45 * kMin);
  CHECK(gBatteryDayFresh && gBatteryData.voltageMin == 12.5f && gBatteryData.voltageMax == 12.5f);
}

// ---------------------------------------------------------------------------------------------
// Round 7: a first part that runs out of memory
// ---------------------------------------------------------------------------------------------
static unsigned countText(const std::string &hay, const char *needle) {
  unsigned n = 0;
  for (size_t at = hay.find(needle); at != std::string::npos; at = hay.find(needle, at + 1)) {
    ++n;
  }
  return n;
}
static unsigned logsSaying(const char *text) {
  unsigned n = 0;
  for (const std::string &log : gSerialLogs) {
    if (log == text) ++n;
  }
  return n;
}
// Tries of a daily report that were not sent for lack of memory, by what each prints.
static unsigned triesNotSent() { return countText(gSerial, "Daily report not sent: out of memory for its first part\n"); }
static const char *const kNotSentLog = "Daily report not sent: out of memory, trying again";
static const char *const kHeldOverLog = "Solar panel: day's figures held over, out of memory";
static const char *const kHeldOverPrint =
    "Solar panel: no memory for the day's figures in the daily report; they go with the next one\n";
// ... and the same of the charger's day (appendChargerDayToDaily()).
static const char *const kChargerHeldLog = "Solar charger: day's figures held over, out of memory";
static const char *const kChargerHeldPrint =
    "Solar charger: no memory for the day's figures in the daily report; they go with the next one\n";
// What the charger's watch would write into a report now, as the solar block's "chg".
static std::string chargerDayNow() {
  TestJsonDocument doc;
  gChargerWatch.writeDay(doc.to<JsonObject>(), true);
  std::string text;
  serializeJson(doc["chg"], text);
  return text;
}

// A note without how long its client had run and the mark of its run, which the charger's day has
// after its time: both are of the moment at which the report was made, and another try has others.
// The run's number goes with them, where the run has one: it is the last of the three.
static std::string lessRun(const std::string &json) {
  const size_t from = json.find(",\"up\":");
  if (from == std::string::npos) {
    return json;
  }
  size_t to = from + 6;
  while (to < json.size() && isdigit((unsigned char)json[to])) {
    ++to;
  }
  if (to == from + 6 || json.compare(to, 7, ",\"run\":") != 0) {
    return "no up and run in " + json;
  }
  size_t digits = to + 7;
  for (to = digits; to < json.size() && isdigit((unsigned char)json[to]);) {
    ++to;
  }
  if (to == digits) {
    return "no run in " + json;
  }
  if (json.compare(to, 6, ",\"rn\":") == 0) {
    digits = to + 6;
    for (to = digits; to < json.size() && isdigit((unsigned char)json[to]);) {
      ++to;
    }
    if (to == digits) {
      return "no rn in " + json;
    }
  }
  return json.substr(0, from) + json.substr(to);
}
// The same notes, but for those two figures.
static bool sameNotes(const std::vector<Note> &a, const std::vector<Note> &b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i].file != b[i].file || lessRun(a[i].json) != lessRun(b[i].json) || a[i].sync != b[i].sync) {
      return false;
    }
  }
  return true;
}

// What the server acts on in a first part: the note without the panel's day, the charger's, the
// sensors and what comes after them. The panel's day goes to `panel` ("" when the note has none),
// the list of latched alarms to `alarms` ("(none)" when the note has no list), and the charger's
// day with its time to `charger`, as "<chg> at <at>" ("" when the note has neither of the two).
// With them go how long the client had run and the mark of its run, which another try has anew: they
// are taken out as well, to gActedUp and gActedRun, and a day that lacks one of them says so. So is
// the run's number, to gActedNumber (0: the block has none): a block that has it without the run's
// mark says so too.
static uint32_t gActedUp = 0, gActedRun = 0, gActedNumber = 0;
static std::string actedOn(const std::string &json, std::string &panel, std::string &alarms, std::string &charger) {
  panel.clear();
  charger.clear();
  alarms = "(none)";
  TestJsonDocument doc;
  if (deserializeJson(doc, json) || !doc.is<JsonObject>()) {
    return "(not a note)";
  }
  JsonObject solar = doc["solar"];
  if (!solar.isNull() && !solar["panel"].isNull()) {
    serializeJson(solar["panel"], panel);
    solar.remove("panel");
  }
  gActedUp = gActedRun = gActedNumber = 0;
  if (!solar.isNull() &&
      (!solar["chg"].isNull() || !solar["at"].isNull() || !solar["up"].isNull() || !solar["run"].isNull() || !solar["rn"].isNull())) {
    std::string at;
    serializeJson(solar["chg"], charger);
    serializeJson(solar["at"], at);
    charger += " at " + at;
    if (solar["up"].is<uint32_t>() && solar["run"].is<uint32_t>() && solar["run"].as<uint32_t>() != 0) {
      gActedUp = solar["up"].as<uint32_t>();
      gActedRun = solar["run"].as<uint32_t>();
      if (solar["rn"].is<uint32_t>() && solar["rn"].as<uint32_t>() != 0) {
        gActedNumber = solar["rn"].as<uint32_t>();
      } else if (!solar["rn"].isNull()) {
        charger += " with a number that is none";
      }
    } else {
      charger += " without its run";
    }
    solar.remove("chg");
    solar.remove("at");
    solar.remove("up");
    solar.remove("run");
    solar.remove("rn");
  }
  if (doc["alarms"].is<JsonArray>()) {
    alarms.clear();
    serializeJson(doc["alarms"], alarms);
  }
  doc.remove("sensors");
  doc.remove("m");
  doc.remove("_sv");
  doc.remove("fv");
  std::string rest;
  serializeJson(doc, rest);
  return rest;
}
static std::string actedOn(const std::string &json, std::string &panel, std::string &alarms) {
  std::string charger;
  return actedOn(json, panel, alarms, charger);
}

// Clients for the cases below. Each has two hours of polls behind it, one with sun and one
// without, so that the panel's day has figures; counts of the day that the report's end starts
// over; and tank alarms latched. gLastPollMs is the time of the last poll.
static unsigned long gLastPollMs = 0;
static void twoHoursOfPolls() {
  for (unsigned i = 0; i < 121; ++i) {
    gLastPollMs = kMin + (unsigned long)i * kMin;
    if (i < 61) {
      poll(gLastPollMs, kSunB, kSunP, kSunA);
    } else {
      poll(gLastPollMs, kDarkB, kDarkP, kDarkA);
    }
  }
  gMillis = gLastPollMs + kMin;
  gCurrentLoopI2cErrors = 61;  // over the threshold of the I2C alarm
  gI2cBusRecoveryCount = 2;
  gCurrentLoopReadsOk = 5000;
  sErrCount = 4;
  sErrTo = 4;
  gBatteryData.voltageMin = 12.1f;
  gBatteryData.voltageMax = 13.3f;
}
// Three monitors in the report, two of them in alarm.
static void clientThreeMonitors() {
  wipeFlash();
  start(3, true);
  gMonitorState[0].highAlarmLatched = true;
  gMonitorState[2].lowAlarmLatched = true;
  twoHoursOfPolls();
}
// Two monitors that are left out of the report, one in alarm both ways; a battery block and a
// power block beside the solar one; the client in its solar-only mode.
static void clientNoneInReport() {
  wipeFlash();
  start(2, false);
  gMonitorState[1].highAlarmLatched = true;
  gMonitorState[1].lowAlarmLatched = true;
  gSolarOnly = true;
  gSolarOnlyStartupComplete = true;  // as on a client that runs: the mode makes no report before
  gPowerState = POWER_STATE_ECO;
  gEffectiveBatteryVoltage = 12.0f;
  gConfig.batteryMonitor.enabled = true;
  gConfig.batteryMonitor.includeInDailyReport = true;
  twoHoursOfPolls();
  gBatteryData.valid = true;
  gBatteryData.voltage = 12.6f;
  strcpy(gBatteryData.mode, "mppt");
}
// Eight monitors with long names, which take several parts; two in alarm.
static void clientEightMonitors() {
  wipeFlash();
  start(8, true);
  for (uint8_t i = 0; i < 8; ++i) {
    snprintf(gConfig.monitors[i].name, sizeof(gConfig.monitors[i].name), "North battery tank no %u", (unsigned)(i + 1));
  }
  gMonitorState[2].highAlarmLatched = true;
  gMonitorState[6].lowAlarmLatched = true;
  twoHoursOfPolls();
}
// No monitor at all: the report is its solar block's part alone, with an empty list of alarms.
static void clientNoMonitors() {
  wipeFlash();
  start(0, false);
  twoHoursOfPolls();
}
// Three monitors, and a day of the charger's other registers: LOAD on, its cut-off, a fault that is
// over, amp hours, a sweep and the temperatures.
static const char *const kChargerDay = "{\"ls\":1,\"lvd\":11.12,\"flt\":[0,2,0],\"ai\":31,\"aih\":2,\"ao\":1,\"aoh\":2,\"pm\":55.1,"
                                       "\"vmp\":17.5,\"voc\":21.4,\"ta\":[4,19],\"th\":31,\"tb\":[-3,-3]}";
static const uint32_t kRunBefore = 0x9E3779B1UL, kRunNumberBefore = 0x2B5C0029UL;
static void clientWithChargerDay() {
  clientThreeMonitors();
  // This run said something of its charger before, an alarm: its mark is made, and it has its number
  // in the client's count of its runs. The report says both.
  gChargerRun = kRunBefore;
  gChargerRunNumber = kRunNumberBefore;
  const unsigned long now = gMillis;
  charger::Reads r;
  memset(&r, 0, sizeof(r));
  r.hasState = r.hasCutoff = r.hasSweep = r.hasHeatsink = r.hasAmbient = r.hasRemote = r.hasCharge = r.hasLoad = true;
  r.liveRead = r.dayRead = charger::ALL_WORDS;
  r.state = LOAD_STATE_ON;
  r.cutoff = 3768;
  r.chargeTenths = 41230;
  r.loadTenths = 9120;
  r.vmp = 5931;
  r.pmax = 3643;
  r.voc = 7254;
  r.heatsink = 31;
  r.ambient = 4;
  r.remote = (uint8_t)-3;
  chargerPoll(kSunB, 0.07f, r, 2 * kMin);
  r.pmax = 3650;
  r.ambient = 19;
  r.live.load = SS_LOAD_FAULT_OVERCURRENT;
  chargerPoll(kSunB, 0.07f, r, 3 * kMin);
  r.live.load = 0;
  r.chargeTenths += 31;
  r.loadTenths += 1;
  chargerPoll(kDarkB, 0.07f, r, gLastPollMs);
  gMillis = now;
}

struct MemoryTally {
  unsigned runs, givenUp, withDay, withoutDay;
  unsigned withCharger, withoutCharger;  // of those sent: with the charger's day, and without it
  unsigned chargerAlone;                 // ... without it, and with the panel's day
  unsigned leftOut;  // of those sent: with a monitor that no part had the memory for
  unsigned movedOn;  // of those sent: with every monitor, in more parts than the report has with all its memory
  unsigned asked;    // of those sent: the last monitor was left out, and the client asked for the sync itself
  unsigned unmarked; // parts sent without their mark of whether more follow (none should be)
};

// The monitors' entries of a report, as they went out in its parts: each entry's text and number.
struct Entries {
  std::vector<std::string> texts;
  std::vector<long> numbers;
  unsigned parts = 0;
  bool parse = true;    // every part is a note, and its sensors are a list or not there
  bool inOrder = true;  // the parts are numbered 0, 1, 2, ... as they went out
};
static Entries entriesOf(const std::vector<Note> &notes) {
  Entries all;
  for (const Note &note : notes) {
    if (note.file != DAILY_FILE) {
      continue;
    }
    TestJsonDocument doc;
    if (deserializeJson(doc, note.json) || !doc.is<JsonObject>()) {
      all.parse = false;
      continue;
    }
    if (!doc["p"].is<long>() || doc["p"].as<long>() != (long)all.parts) {
      all.inOrder = false;
    }
    ++all.parts;
    if (doc["sensors"].isNull()) {
      continue;
    }
    if (!doc["sensors"].is<JsonArray>()) {
      all.parse = false;
      continue;
    }
    for (JsonVariant entry : doc["sensors"].as<JsonArray>()) {
      std::string text;
      serializeJson(entry, text);
      all.texts.push_back(text);
      all.numbers.push_back(entry["k"] | -1L);
    }
  }
  return all;
}

// What a report that was sent holds of the monitors, whatever memory it lacked: every entry
// that went out, in any part, is the whole entry (the text it has in the report that had all its
// memory: `whole`), the entries come in the monitors' order and none twice, and a monitor that
// is missing is one that the report says it left out for lack of memory, at the serial port for
// each and in one line of the serial log for all. A monitor that was left out is not marked as
// sent. Returns how many were left out.
static unsigned checkEntries(const Entries &whole) {
  const Entries got = entriesOf(gNotes);
  CHECK(got.parse);
  CHECK(got.inOrder);
  std::vector<bool> went(whole.texts.size(), false);
  bool known = true, same = true;
  size_t at = 0;
  for (size_t i = 0; i < got.texts.size(); ++i) {
    while (at < whole.texts.size() && whole.numbers[at] != got.numbers[i]) {
      ++at;
    }
    if (at == whole.texts.size()) {
      known = false;  // no monitor's number, a number twice, or out of the monitors' order
      break;
    }
    if (got.texts[i] != whole.texts[at]) {
      same = false;
      printf("  a monitor's entry went out as %s\n  and not as                  %s\n", got.texts[i].c_str(), whole.texts[at].c_str());
    }
    went[at] = true;
    ++at;
  }
  CHECK(known);
  CHECK(same);
  const unsigned leftOut = countText(gSerial, "Daily report entry skipped; out of memory\n");
  CHECK_NUM(got.texts.size() + leftOut, whole.texts.size());
  CHECK_NUM(countText(gSerial, "Daily report entry skipped; single monitor exceeds payload limit\n"), 0);
  char line[64];
  snprintf(line, sizeof(line), "Daily report: %u monitor(s) left out, out of memory", leftOut);
  unsigned lines = 0;
  for (const std::string &log : gSerialLogs) {
    if (log.find("left out, out of memory") != std::string::npos) ++lines;
  }
  CHECK_NUM(lines, leftOut > 0 ? 1 : 0);
  CHECK_NUM(logsSaying(line), leftOut > 0 ? 1 : 0);
  size_t entry = 0;
  for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
    if (!gConfig.monitors[i].enableDailyReport) {
      CHECK(gMonitorState[i].lastDailySentValue == 0.0f);
      continue;
    }
    if (entry < went.size()) {
      CHECK(gMonitorState[i].lastDailySentValue == (went[entry] ? gMonitorState[i].currentValue : 0.0f));
    }
    ++entry;
  }
  CHECK_NUM(entry, whole.texts.size());
  return leftOut;
}

// The mark of each part of a report that went out: whether more parts follow ("m"). The server
// takes a part without one for the report's last (handleDaily(): "m" | false), and then misses
// the parts after it that never came. Every part has it, true or false: true on each part but
// the last, and on the last too when every monitor after it was left out for lack of memory
// (the part was made before they were tried). Returns how many parts went without one.
static unsigned checkMoreMarks(const std::vector<Note> &notes, bool lastLeftOut) {
  size_t parts = 0;
  for (const Note &note : notes) {
    if (note.file == DAILY_FILE) ++parts;
  }
  size_t part = 0;
  unsigned unmarked = 0;
  for (const Note &note : notes) {
    if (note.file != DAILY_FILE) {
      continue;
    }
    TestJsonDocument doc;
    CHECK(!deserializeJson(doc, note.json));
    const bool want = part + 1 < parts || lastLeftOut;
    if (!doc["m"].is<bool>()) {
      ++unmarked;
      printf("  part %u of %u went out without its mark: %s\n", (unsigned)part, (unsigned)parts, note.json.c_str());
    }
    CHECK(doc["m"].is<bool>() && doc["m"].as<bool>() == want);
    ++part;
  }
  return unmarked;
}

// The report of one client with every one of its allocations failing in turn: for good from
// there on (a heap that is used up), and once (one block that was not to be had). What goes out
// is either nothing at all, and then nothing of the day was started over and the report is as
// it would have been at the next try; or a first part that holds all that the server acts on,
// with the whole list of latched alarms, the panel's day whole or not at all, and after it the
// charger's day with its time, whole or not at all. Neither of the two days holds the report back,
// and the one that it did not carry goes on.
static void sweepFirstPart(const char *title, void (*make)(), const char *alarmsWant, MemoryTally &tally) {
  printf("== memory fails at each allocation in turn: %s\n", title);
  // With all the memory it asks for.
  make();
  const uint32_t seenBefore = gPanelWatch.today().seenSec;
  CHECK_NUM(seenBefore, 7200);
  const std::string chargerDayBefore = chargerDayNow();
  reportPass(true);
  const std::vector<Note> whole = gNotes;
  CHECK(!gDailyReportGivenUp);
  CHECK(!whole.empty() && whole[0].file == DAILY_FILE);
  if (whole.empty()) {
    return;
  }
  std::string wholePanel, wholeAlarms, wholeCharger;
  const std::string wholeRest = actedOn(whole[0].json, wholePanel, wholeAlarms, wholeCharger);
  CHECK_TEXT(wholeAlarms, alarmsWant);
  // The charger's day as the watch had it, at the report's second; the solar block ends with the two.
  CHECK_TEXT(wholeCharger, chargerDayBefore + " at 1796400030");
  CHECK(whole[0].json.find("},\"chg\":" + chargerDayBefore + ",\"at\":1796400030" + ran() + "},") != std::string::npos);
  // With how long the client had run by then, which is its millis() here, and the mark of its run. And
  // the run's number, where the run has one: the last of the block.
  CHECK_NUM(gActedUp, (uint32_t)(gMillis / 1000));
  CHECK(gActedRun != 0 && gActedRun == gChargerRun);
  CHECK_NUM(gActedNumber, make == clientWithChargerDay ? kRunNumberBefore : 0);
  CHECK_NUM(gChargerRunNumber, gActedNumber);
  CHECK(make != clientWithChargerDay || gChargerRun == kRunBefore);
  CHECK((whole[0].json.find(",\"run\":2654435761,\"rn\":727449641},") != std::string::npos) == (make == clientWithChargerDay));
  CHECK((whole[0].json.find("\"rn\"") != std::string::npos) == (make == clientWithChargerDay));
  // The report ended that day: what the watch has now is of now alone.
  const std::string chargerDayAfter = chargerDayNow();
  CHECK_TEXT(chargerDayAfter, make == clientWithChargerDay ? "{\"ls\":1,\"lvd\":11.12}" : "{}");
  CHECK_TEXT(chargerDayBefore, make == clientWithChargerDay ? kChargerDay : "{}");
  CHECK_NUM(logsSaying(kChargerHeldLog), 0);
  // Its monitors' entries: every monitor that is in the report, each once, none left out.
  const Entries wholeEntries = entriesOf(whole);
  CHECK(wholeEntries.parse && wholeEntries.inOrder);
  CHECK_NUM(checkEntries(wholeEntries), 0);
  CHECK_NUM(checkMoreMarks(whole, false), 0);
  // Its last part asks for the sync, so the client has nothing to ask the Notecard itself.
  CHECK(!checkSync());
  {
    unsigned inReport = 0;
    for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
      if (gConfig.monitors[i].enableDailyReport) ++inReport;
    }
    CHECK_NUM(wholeEntries.texts.size(), inReport);
  }
  bool shownLeftOut = false, shownMovedOn = false;
  // (Here the clock stands still while the polls go on: the profile is not checked by its text.)
  CHECK_TEXT(withoutProfile(wholePanel), "{\"seen\":120,\"sun\":60,\"vMax\":18.4,\"wMax\":39.6}");
  CHECK(wholePanel.find(",\"prof\":\"") != std::string::npos);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gSchedules, 1);
  const int solarStateSavesWhole = gSolarStateSaves;
  // ... and the same a quarter of an hour later, which is what a second try sends.
  make();
  gMillis += DAILY_REPORT_RETRY_MS;
  reportPass(true);
  CHECK(sameNotes(gNotes, whole));
  CHECK(!checkSync());

  bool followedHeldOver = false, followedChargerHeld = false;
  for (int once = 0; once <= 1; ++once) {
    bool swept = false;
    for (long k = 0; k < 20000 && !swept; ++k) {
      make();
      const int writesBefore = gWrites;
      const double lastReportBefore = gSolarOnlyLastReportEpoch;
      const bool freshBefore = gBatteryDayFresh;
      const uint32_t mpptReadBefore = gBatteryDayMpptRead;
      heapLeft(k, once ? 1 : -1);
      reportPass(true);
      const long failed = gAlloc.failed;
      heapLeft(-1);
      if (failed == 0) {
        // The pass got all the memory it asked for: every allocation has had its turn.
        CHECK(sameNotes(gNotes, whole));
        CHECK(!checkSync());
        swept = true;
        break;
      }
      ++tally.runs;
      if (gDailyReportGivenUp) {
        ++tally.givenUp;
        // Not sent: no note at all, no later part and no alarm of the report's end; nothing
        // of the day started over; nothing written; the schedule and the time of the last
        // report as they were.
        CHECK_NUM(gNotes.size(), 0);
        CHECK_NUM(gRequests.size(), 0);
        CHECK_NUM(gSchedules, 0);
        CHECK_NUM(gSolarStateSaves, 0);
        CHECK_NUM(gWrites, writesBefore);
        CHECK(gSolarOnlyLastReportEpoch == lastReportBefore);
        CHECK_NUM(gCurrentLoopI2cErrors, 61);
        CHECK_NUM(gI2cBusRecoveryCount, 2);
        CHECK_NUM(gCurrentLoopReadsOk, 5000);
        CHECK_NUM(gModbusResets, 0);
        CHECK_NUM(sErrCount, 4);
        if (gConfig.batteryMonitor.enabled && gConfig.batteryMonitor.includeInDailyReport) {
          // ... but for the battery's sample, which the report takes before it looks at its
          // memory: one of the day's, as loop()'s would be. The charger's last read was made
          // since the day began, so the day's figures start over with it.
          CHECK(!freshBefore);
          CHECK(gBatteryDayFresh && gBatteryData.voltageMin == kDarkB && gBatteryData.voltageMax == kDarkB);
        } else {
          CHECK(gBatteryData.voltageMin == 12.1f && gBatteryData.voltageMax == 13.3f);
          CHECK(gBatteryDayFresh == freshBefore);
        }
        CHECK(gBatteryDayMpptRead == mpptReadBefore);
        CHECK(gSolarManager._data.dailyStatsSeeded);
        CHECK_NUM(gPanelWatch.today().seenSec, seenBefore);
        CHECK(!gPanelDayHeldOver);
        CHECK(!gPanelDayReportPassed);
        CHECK_NUM(gDailyReportGivenUpMillis, gMillis);
        CHECK_NUM(gDailyReportTries, 1);
        CHECK_NUM(triesNotSent(), 1);
        CHECK_NUM(logsSaying(kNotSentLog), 1);
        CHECK_NUM(logsSaying(kHeldOverLog), 0);
        CHECK_NUM(countText(gSerial, kHeldOverPrint), 0);
        // The charger's day was not asked for, and goes on.
        CHECK_NUM(logsSaying(kChargerHeldLog), 0);
        CHECK_NUM(countText(gSerial, kChargerHeldPrint), 0);
        CHECK_TEXT(chargerDayNow(), chargerDayBefore);
        for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
          CHECK(gMonitorState[i].lastDailySentValue == 0.0f);  // no monitor is marked as sent
        }
        // It is not tried again within the quarter of an hour, memory or not ...
        gMillis += DAILY_REPORT_RETRY_MS - 1;
        reportPass(true);
        CHECK_NUM(gNotes.size(), 0);
        CHECK_NUM(gRequests.size(), 0);
        CHECK(gDailyReportGivenUp);
        CHECK_NUM(triesNotSent(), 1);
        // ... and then goes out as it would have: every note of it, with the day's counts and
        // the panel's day.
        gMillis += 1;
        reportPass(true);
        CHECK(!gDailyReportGivenUp);
        CHECK_NUM(gDailyReportTries, 0);
        CHECK(sameNotes(gNotes, whole));
        CHECK(!checkSync());
        CHECK_NUM(gSchedules, 1);
        CHECK_NUM(gSolarStateSaves, solarStateSavesWhole);
        CHECK_NUM(gPanelWatch.today().seenSec, 0);
        CHECK(gPanelDayReportPassed);
        CHECK_NUM(gCurrentLoopI2cErrors, 0);
        CHECK_NUM(gModbusResets, 1);
        CHECK_NUM(logsSaying(kNotSentLog), 1);
        continue;
      }
      // Sent. Its first part is whole in all that the server acts on.
      CHECK(!gNotes.empty());
      if (gNotes.empty()) {
        continue;
      }
      CHECK_TEXT(gNotes[0].file, DAILY_FILE);
      std::string panel, alarms, charger;
      const std::string rest = actedOn(gNotes[0].json, panel, alarms, charger);
      CHECK_TEXT(alarms, alarmsWant);
      CHECK_TEXT(rest, wholeRest);
      CHECK(panel.empty() || panel == wholePanel);
      // The charger's day with its time: both or neither, and not where the panel's day, which comes
      // before it, found no memory. Carried, it ended; else it goes on, and the client says so once.
      CHECK(charger.empty() || charger == wholeCharger);
      CHECK(charger.empty() || !panel.empty());
      // And the run's two figures with them, or neither: of this try's own moment. The run's number
      // too, where the run has one.
      CHECK(charger.empty() ? gActedUp == 0 && gActedRun == 0 : gActedUp == (uint32_t)(gRunMs / 1000) && gActedRun == gChargerRun);
      CHECK_NUM(gActedNumber, charger.empty() ? 0 : gChargerRunNumber);
      CHECK_NUM(gChargerRunNumber, make == clientWithChargerDay ? kRunNumberBefore : 0);
      CHECK((gNotes[0].json.find("\"rn\"") != std::string::npos) == (gActedNumber != 0));
      CHECK_TEXT(chargerDayNow(), charger.empty() ? chargerDayBefore : chargerDayAfter);
      CHECK_NUM(logsSaying(kChargerHeldLog), charger.empty() ? 1 : 0);
      CHECK_NUM(countText(gSerial, kChargerHeldPrint), charger.empty() ? 1 : 0);
      ++(charger.empty() ? tally.withoutCharger : tally.withCharger);
      tally.chargerAlone += charger.empty() && !panel.empty() ? 1 : 0;
      CHECK_NUM(triesNotSent(), 0);
      CHECK_NUM(logsSaying(kNotSentLog), 0);
      CHECK_NUM(gDailyReportTries, 0);
      // The monitors: whole entries only, each in some part or left out and said so. One
      // allocation that fails costs the report one monitor at the most; a heap that is used up
      // costs it every monitor from there on.
      const unsigned leftOut = checkEntries(wholeEntries);
      const Entries sent = entriesOf(gNotes);
      if (once) {
        CHECK(leftOut <= 1);
      }
      // The sync: the last part asks for it. When the report's last monitor was left out, the
      // part before it had said that more would follow, and the client asks the Notecard itself.
      const bool lastLeftOut =
          !wholeEntries.numbers.empty() && (sent.numbers.empty() || sent.numbers.back() != wholeEntries.numbers.back());
      const bool asked = checkSync();
      CHECK(asked == lastLeftOut);
      // Each part says whether more follow, whatever memory the report lacked.
      tally.unmarked += checkMoreMarks(gNotes, lastLeftOut);
      CHECK_NUM(countText(gSerial, kSyncFailedPrint), 0);
      if (asked) {
        ++tally.asked;
        CHECK(leftOut > 0);
      }
      if (leftOut > 0) {
        ++tally.leftOut;
        if (!shownLeftOut) {
          shownLeftOut = true;
          printNotes(once ? "one allocation failed, and a monitor is left out" : "the heap is used up, and monitors are left out");
        }
      } else if (sent.parts > wholeEntries.parts) {
        ++tally.movedOn;
        if (!shownMovedOn) {
          shownMovedOn = true;
          printNotes("every monitor is there, in more parts");
        }
      } else {
        // In the parts of the report that had all its memory, with every entry: the same notes
        // but for what the first part may lack (the panel's day).
        CHECK_NUM(sent.parts, wholeEntries.parts);
      }
      // The report's end ran, and loop() moved on.
      CHECK_NUM(gSchedules, 1);
      CHECK_NUM(gSolarStateSaves, solarStateSavesWhole);
      CHECK(gSolarOnlyLastReportEpoch == gNow);
      CHECK_NUM(gCurrentLoopI2cErrors, 0);
      CHECK_NUM(gModbusResets, 1);
      CHECK(gBatteryData.voltageMin == 0.0f && gBatteryData.voltageMax == 0.0f);
      CHECK(!gBatteryDayFresh && gBatteryDayMpptRead == gSolarManager._data.lastReadMillis);
      if (panel.empty()) {
        // Without the panel's day, which did not fit: it is held over, with nothing written.
        ++tally.withoutDay;
        CHECK_NUM(gPanelWatch.today().seenSec, seenBefore);
        CHECK_NUM(gPanelWatch.today().sunSec, 3600);
        CHECK(!gPanelDayHeldOver);
        CHECK(!gPanelDayReportPassed);
        CHECK_NUM(logsSaying(kHeldOverLog), 1);
        CHECK_NUM(countText(gSerial, kHeldOverPrint), 1);
        if (once) {
          CHECK_NUM(gWrites, writesBefore);
        }
        if (once && !followedHeldOver) {
          // An hour of polls more, and the next report: it carries the two as one day, and
          // ends it.
          followedHeldOver = true;
          gNotes.clear();
          gRequests.clear();
          for (unsigned i = 1; i <= 60; ++i) {
            poll(gLastPollMs + (unsigned long)i * kMin, kDarkB, kDarkP, kDarkA);
          }
          gMillis = gLastPollMs + 61 * kMin;
          reportPass(true);
          CHECK(!gNotes.empty());
          if (!gNotes.empty()) {
            std::string nextPanel, nextAlarms, nextCharger;
            actedOn(gNotes[0].json, nextPanel, nextAlarms, nextCharger);
            CHECK_TEXT(withoutProfile(nextPanel), "{\"seen\":180,\"sun\":60,\"vMax\":18.4,\"wMax\":39.6}");
            CHECK(nextPanel.find(",\"prof\":\"") != std::string::npos);
            CHECK_TEXT(nextAlarms, alarmsWant);
            CHECK(!checkSync());
            // ... and the charger's day, which was held over with it. (The clock stands still here.)
            CHECK_TEXT(nextCharger, wholeCharger);
          }
          CHECK_TEXT(chargerDayNow(), chargerDayAfter);
          CHECK_NUM(gPanelWatch.today().seenSec, 0);
          CHECK(gPanelDayReportPassed);
          CHECK_NUM(gWrites, writesBefore + 1);
          CHECK_NUM(gSchedules, 2);
        }
      } else {
        // With the panel's day, which ended with the report.
        ++tally.withDay;
        CHECK_NUM(gPanelWatch.today().seenSec, 0);
        CHECK(gPanelDayReportPassed);
        CHECK_NUM(logsSaying(kHeldOverLog), 0);
        CHECK_NUM(countText(gSerial, kHeldOverPrint), 0);
      }
      if (once && charger.empty() && !panel.empty() && !followedChargerHeld) {
        // The charger's day alone was held over. The next report, at the same second, has it whole
        // and ends it; the panel's day, which this one carried, is not told again. (The last of the
        // pass: the client is made anew for the next.)
        followedChargerHeld = true;
        gNotes.clear();
        gSerial.clear();
        sendDailyReport();
        CHECK(!gNotes.empty());
        if (!gNotes.empty()) {
          std::string nextPanel, nextAlarms, nextCharger;
          actedOn(gNotes[0].json, nextPanel, nextAlarms, nextCharger);
          CHECK_TEXT(nextCharger, wholeCharger);
          CHECK_TEXT(nextPanel, "");
          CHECK_TEXT(nextAlarms, alarmsWant);
        }
        CHECK_TEXT(chargerDayNow(), chargerDayAfter);
        CHECK_NUM(countText(gSerial, kChargerHeldPrint), 0);
        printf("  the charger's day alone was held over, and the next report had it: %s\n", wholeCharger.c_str());
      }
    }
    CHECK(swept);
  }
}

static void testFirstPartWithoutMemory() {
  struct Client {
    const char *title;
    void (*make)();
    const char *alarms;
  };
  static const Client kClients[] = {
      {"three monitors in the report, two in alarm", clientThreeMonitors,
       "[{\"k\":1,\"hi\":true,\"lo\":false},{\"k\":3,\"hi\":false,\"lo\":true}]"},
      {"two monitors left out of the report, one in alarm; battery and power blocks; solar-only", clientNoneInReport,
       "[{\"k\":2,\"hi\":true,\"lo\":true}]"},
      {"eight monitors, several parts, two in alarm", clientEightMonitors,
       "[{\"k\":3,\"hi\":true,\"lo\":false},{\"k\":7,\"hi\":false,\"lo\":true}]"},
      {"no monitor at all", clientNoMonitors, "[]"},
      {"three monitors, and a day of the charger's other registers", clientWithChargerDay,
       "[{\"k\":1,\"hi\":true,\"lo\":false},{\"k\":3,\"hi\":false,\"lo\":true}]"},
  };
  MemoryTally all = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  unsigned notSentPlain = 0, notSentWithCharger = 0;
  for (const Client &client : kClients) {
    MemoryTally tally = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    sweepFirstPart(client.title, client.make, client.alarms, tally);
    notSentPlain = client.make == clientThreeMonitors ? tally.givenUp : notSentPlain;
    notSentWithCharger = client.make == clientWithChargerDay ? tally.givenUp : notSentWithCharger;
    printf("  %u passes with a failed allocation: %u not sent, %u sent with the panel's day, %u sent without it;"
           " of those sent, %u left a monitor out and %u took more parts; in %u the client asked for the sync itself;"
           " %u had the charger's day, %u not (%u of them had the panel's)\n",
           tally.runs, tally.givenUp, tally.withDay, tally.withoutDay, tally.leftOut, tally.movedOn, tally.asked,
           tally.withCharger, tally.withoutCharger, tally.chargerAlone);
    CHECK(tally.givenUp > 0);
    CHECK(tally.withDay > 0);
    CHECK_NUM(tally.unmarked, 0);
    CHECK_NUM(tally.givenUp + tally.withDay + tally.withoutDay, tally.runs);
    CHECK(tally.asked <= tally.leftOut);
    // The charger's day goes with a report that is sent, or not: never where the panel's day did not.
    CHECK_NUM(tally.withCharger + tally.withoutCharger, tally.withDay + tally.withoutDay);
    CHECK_NUM(tally.withoutCharger, tally.withoutDay + tally.chargerAlone);
    CHECK(tally.withCharger > 0);
#if ARDUINOJSON_POOL_CAPACITY <= 16
    // With pools this small a day of the charger's registers reaches into another pool, so some
    // pass runs out of memory inside it: the report goes out with the panel's day and without it.
    if (client.make == clientWithChargerDay) {
      CHECK(tally.chargerAlone > 0);
    }
#endif
    if (client.make == clientEightMonitors) {
      // Its report has a second part, whose document runs out of memory in some pass. In some
      // the heap is used up from there on: the monitors of that part are all left out, the
      // report's last among them.
      CHECK(tally.leftOut > 0);
      CHECK(tally.asked > 0);
    }
#if ARDUINOJSON_POOL_CAPACITY <= 16
    // With pools this small every few members of an entry ask for memory (with the library's
    // own pools an entry asks for none: a monitor's name is not copied), so some pass runs out
    // in the entries of a first part, which then go into a later one.
    if (client.make == clientThreeMonitors || client.make == clientEightMonitors) {
      CHECK(tally.leftOut > 0);
      CHECK(tally.movedOn > 0);
    }
#endif
    if (client.make == clientNoneInReport || client.make == clientNoMonitors) {
      CHECK_NUM(tally.leftOut + tally.movedOn + tally.asked, 0);
    }
    all.asked += tally.asked;
    all.runs += tally.runs;
    all.givenUp += tally.givenUp;
    all.withDay += tally.withDay;
    all.withoutDay += tally.withoutDay;
    all.withCharger += tally.withCharger;
    all.withoutCharger += tally.withoutCharger;
    all.chargerAlone += tally.chargerAlone;
    all.leftOut += tally.leftOut;
    all.movedOn += tally.movedOn;
    all.unmarked += tally.unmarked;
  }
  printf("  pools of %d slots: %u passes in all, %u not sent, %u with the day, %u without; %u left a monitor out, %u took more parts;"
         " in %u the client asked for the sync itself; %u parts went without their mark of more to follow\n",
         (int)ARDUINOJSON_POOL_CAPACITY, all.runs, all.givenUp, all.withDay, all.withoutDay, all.leftOut, all.movedOn, all.asked,
         all.unmarked);
#if ARDUINOJSON_POOL_CAPACITY <= 16
  // With pools this small the panel's block always reaches into another pool, so some pass
  // runs out of memory inside it.
  CHECK(all.withoutDay > 0);
#endif
  // The charger's day holds no report back: the client that has one gives its report up in as many
  // passes as the same client without one, however much memory that day asks for. (It is written
  // after the first part was found whole.)
  CHECK(notSentPlain > 0);
  CHECK_NUM(notSentWithCharger, notSentPlain);
}

// The profile of the last 24 hours goes with the panel's day, whole or not at all
// (appendPanelDayToDaily()), and the half hours run on through a report as they do through the
// day: a report that does not carry the day does not end them either. Day A has two hours of sun
// from 16:00 UTC, day B one hour; the clock moves on with the polls, a minute at each.
static void testProfileOfADayHeldOver() {
  printf("== the profile in the report that carries a day held over\n");
  // With all its memory, day A's report has day A's profile: sun from 16:00 to 18:00, and no
  // sun in the 22 hours after (16:00 to 16:30 lacks the half minute before its first poll's).
  // The energy counts each half hour with sun whole, at the power that its polls read: the one
  // from 16:00 for all of its 1800 s, and the one to 18:00 for the 1770 s of its 1800 that had
  // sun. 7170 s at 39.6 W are 78.9 Wh.
  wipeFlash();
  start(1, true);
  day(kMin, 120);
  reportPass(true);
  const std::string kDayA = "{\"seen\":1439,\"sun\":119,\"vMax\":18.4,\"wMax\":39.6,\"wh\":78.9,\"pk\":39.6,"
                            "\"prof\":\"................................9999............\"}";
  CHECK_NUM(gNotes.size(), 1);
  if (!gNotes.empty()) {
    std::string panel, alarms;
    actedOn(gNotes[0].json, panel, alarms);
    CHECK_TEXT(panel, kDayA);
  }
  CHECK(!checkSync());

  // The same report with one allocation failing, each in turn.
  bool triedAgain = false, heldOver = false;
  for (long k = 0; k < 2000 && !(triedAgain && heldOver); ++k) {
    wipeFlash();
    start(1, true);
    const unsigned long ms = day(kMin, 120);
    const int writesBefore = gWrites;
    heapLeft(k, 1);
    reportPass(true);
    const long failed = gAlloc.failed;
    heapLeft(-1);
    if (failed == 0) {
      break;  // every allocation of the pass has had its turn
    }
    if (gDailyReportGivenUp) {
      if (triedAgain) {
        continue;
      }
      // Not sent at all, as its first part had no memory before the panel's day: it is tried
      // again a quarter of an hour later, with the day as it is then, 15 minutes longer, and the
      // profile of then (the half hours are the same 48 at that time, and the minutes since
      // 16:00 are in the one that is on, which is not in it).
      triedAgain = true;
      CHECK_NUM(gNotes.size(), 0);
      for (unsigned i = 1; i <= 15; ++i) {
        poll(ms + (unsigned long)i * kMin, kDarkB, kDarkP, kDarkA);
        gNow += 60.0;
      }
      reportPass(true);
      CHECK(!gDailyReportGivenUp);
      CHECK_NUM(gNotes.size(), 1);
      if (!gNotes.empty()) {
        std::string panel, alarms;
        actedOn(gNotes[0].json, panel, alarms);
        CHECK_TEXT(panel, "{\"seen\":1454,\"sun\":119,\"vMax\":18.4,\"wMax\":39.6,\"wh\":78.9,\"pk\":39.6,"
                          "\"prof\":\"................................9999............\"}");
      }
      CHECK(!checkSync());
      CHECK_NUM(gPanelWatch.today().seenSec, 0);
      continue;
    }
    CHECK(!gNotes.empty());
    if (gNotes.empty()) {
      continue;
    }
    checkSync();
    if (heldOver || gNotes[0].json.find("\"panel\"") != std::string::npos) {
      continue;
    }
    // Sent without the panel's day, which did not fit: the day is held over, and none of the
    // profile went out either. Nothing is written for the day's end, and the half hours still
    // hold day A's sun.
    heldOver = true;
    CHECK(gNotes[0].json.find("\"wh\"") == std::string::npos);
    CHECK(gNotes[0].json.find("\"pk\"") == std::string::npos);
    CHECK(gNotes[0].json.find("\"prof\"") == std::string::npos);
    CHECK_NUM(logsSaying(kHeldOverLog), 1);
    CHECK_NUM(gPanelWatch.today().seenSec, 1439 * 60);
    CHECK_NUM(gWrites, writesBefore);
    CHECK_NUM(gPanelWatch.slots().sunSec[32], 1770);
    CHECK_NUM(gPanelWatch.slots().sunSec[33], 1800);
    CHECK_NUM(gPanelWatch.slots().sunSec[34], 1800);
    CHECK_NUM(gPanelWatch.slots().sunSec[35], 1770);
    // Day B, and its report with all its memory: the two days as one, and the profile of the
    // last 24 hours, which are day B's: sun from 16:00 to 17:00, and none where day A had it
    // until 18:00. 3570 s of sun at 39.6 W are 39.3 Wh.
    gNotes.clear();
    gRequests.clear();
    day(ms + kMin, 60);
    reportPass(true);
    CHECK_NUM(gNotes.size(), 1);
    if (!gNotes.empty()) {
      std::string panel, alarms;
      actedOn(gNotes[0].json, panel, alarms);
      CHECK_TEXT(panel, "{\"seen\":2879,\"sun\":179,\"vMax\":18.4,\"wMax\":39.6,\"wh\":39.3,\"pk\":39.6,"
                        "\"prof\":\"................................99..............\"}");
    }
    CHECK(!checkSync());
    CHECK_NUM(gPanelWatch.today().seenSec, 0);
    CHECK(gPanelDayReportPassed);
  }
  CHECK(triedAgain);
  CHECK(heldOver);
}

// The profile is of the 24 hours before the report's own time, the "t" that the report takes
// once for all of its parts and by which the server places the half hours (panelday::heldHalf()),
// and not of those before the clock as it reads when the profile is made: making the report can
// take the clock into the next half hour (Copilot's review of 8b6dcd4). Polls a minute apart from
// 16:00:30 UTC, with sun on the first day until 17:00, dark until 15:00 on the second day and sun
// from then on, the last poll at 15:59:30. The report is made with the clock a millisecond later
// at each reading, from 8 starts a millisecond apart, the latest half a millisecond before 16:00,
// and from one half a millisecond after it. In one of the first 8 at least, the report's time is
// 15:59 and the clock has passed 16:00 when its first part goes out. A report of 15:59 has the 24
// hours to 15:30, in which the half hour from 15:30 is the first day's, which no poll covered
// ('-'). One of 16:00 has the 24 hours to 16:00, in which that half hour is the second day's, with
// sun, and its energy with it: 71,280 watt-seconds, 19.8 Wh more.
static void testProfileAtTheReportsTime() {
  printf("== the profile of the 24 hours before the report's own time\n");
  const double k1600 = 1796400000.0 + 86400.0;  // 16:00:00 UTC on the second day
  const std::string kTo1530 = "{\"seen\":1439,\"sun\":119,\"vMax\":18.4,\"wMax\":39.6,\"wh\":59.4,\"pk\":39.6,"
                              "\"prof\":\"..............................9-99..............\"}";
  const std::string kTo1600 = "{\"seen\":1439,\"sun\":119,\"vMax\":18.4,\"wMax\":39.6,\"wh\":79.2,\"pk\":39.6,"
                              "\"prof\":\"..............................9999..............\"}";
  unsigned at1559 = 0, at1600 = 0, across = 0;
  for (int k = 0; k <= 8; ++k) {
    wipeFlash();
    start(1, true);
    for (unsigned i = 0; i < 1440; ++i) {
      const bool sun = i < 60 || i >= 1380;
      poll(kMin + (unsigned long)i * kMin, sun ? kSunB : kDarkB, sun ? kSunP : kDarkP, sun ? kSunA : kDarkA);
      gNow += 60.0;
    }
    gNow = k < 8 ? k1600 - 0.0005 - 0.001 * k : k1600 + 0.0005;
    gClockStep = 0.001;
    reportPass(true);
    gClockStep = 0.0;
    CHECK_NUM(gNotes.size(), 1);
    if (gNotes.empty()) {
      continue;
    }
    TestJsonDocument note;
    CHECK(!deserializeJson(note, gNotes[0].json));
    const uint32_t t = note["t"] | 0UL;
    std::string panel, alarms;
    actedOn(gNotes[0].json, panel, alarms);
    if (t == (uint32_t)k1600 - 60U) {
      ++at1559;
      CHECK_TEXT(panel, kTo1530);
      if (gNotes[0].clock >= k1600) {
        ++across;
      }
    } else {
      CHECK_NUM(t, (uint32_t)k1600);
      ++at1600;
      CHECK_TEXT(panel, kTo1600);
    }
    CHECK(!checkSync());
  }
  CHECK(across > 0);
  CHECK(at1600 > 0);
  CHECK_NUM(at1559 + at1600, 9);
}

// A report whose last part did not ask the Notecard for a sync. Six monitors with long names:
// the first part takes five, and the sixth is the first of a part of its own, where one
// allocation that fails leaves it out. The part that went out before it had said that more
// would follow, and so asked for no sync: the report would wait for the Notecard's next sync
// of its own, which is hours away on a solar client. The client asks for it itself. No other
// note follows this report that could bring a sync: the day's I2C errors are one under the
// threshold of their alarm.
static void clientSixMonitors() {
  wipeFlash();
  start(6, true);
  for (uint8_t i = 0; i < 6; ++i) {
    snprintf(gConfig.monitors[i].name, sizeof(gConfig.monitors[i].name), "North tank %u", (unsigned)(i + 1));
  }
  twoHoursOfPolls();
  gCurrentLoopI2cErrors = I2C_ERROR_ALERT_THRESHOLD - 1;
}
static void testSyncWhenTheLastIsLeftOut() {
  printf("== the sync of a report whose last monitor is left out for lack of memory\n");
  // With all its memory: two parts, the second with the sixth monitor alone, which asks for the
  // sync. Nothing else is asked of the Notecard.
  clientSixMonitors();
  reportPass(true);
  printNotes("with all its memory");
  CHECK_NUM(gNotes.size(), 2);
  CHECK_NUM(countNotes(DAILY_FILE), 2);
  if (gNotes.size() == 2) {
    CHECK(!gNotes[0].sync && gNotes[1].sync);
    CHECK(gNotes[0].json.find("\"m\":true") != std::string::npos);
    CHECK(gNotes[1].json.find("\"p\":1,\"m\":false,\"sensors\":[{\"n\":\"North tank 6\",\"k\":6,") != std::string::npos);
    CHECK(gNotes[1].json.find("\"m\":false") != std::string::npos);
  }
  CHECK(!checkSync());
  CHECK_NUM(countText(gSerial, kSyncFailedPrint), 0);
  CHECK_TEXT(gCardTrace, "");

  // One allocation fails, each in turn.
  unsigned passes = 0, lastOut = 0;
  long firstK = -1;
  bool swept = false;
  for (long k = 0; k < 20000 && !swept; ++k) {
    clientSixMonitors();
    heapLeft(k, 1);
    reportPass(true);
    const long failed = gAlloc.failed;
    heapLeft(-1);
    if (failed == 0) {
      swept = true;
      break;
    }
    ++passes;
    if (gDailyReportGivenUp) {
      CHECK_NUM(gNotes.size(), 0);
      CHECK_NUM(gRequests.size(), 0);
      CHECK_TEXT(gCardTrace, "");
      continue;
    }
    CHECK_NUM(countNotes(ALARM_FILE), 0);
    const Entries sent = entriesOf(gNotes);
    const bool sixthOut = sent.numbers.empty() || sent.numbers.back() != 6;
    const bool asked = checkSync();
    CHECK(asked == sixthOut);
    CHECK_NUM(countText(gSerial, kSyncFailedPrint), 0);
    // The watchdog is kicked before the request and right after it (below), and not at all
    // where there is none.
    CHECK_TEXT(gCardTrace, asked ? "kick hub.sync kick " : "");
    if (!asked) {
      continue;
    }
    // The sixth monitor is left out. The one part that went out is the first, whole: it said
    // that more would follow, and asked for no sync. The client asked, after it.
    ++lastOut;
    if (firstK < 0) {
      firstK = k;
      printNotes("one allocation failed, and the last monitor is left out");
    }
    CHECK_NUM(gNotes.size(), 1);
    if (gNotes.size() == 1) {
      CHECK(!gNotes[0].sync);
      CHECK(gNotes[0].json.find("\"m\":true") != std::string::npos);
    }
    CHECK_NUM(sent.numbers.size(), 5);
    CHECK_NUM(countText(gSerial, "Daily report entry skipped; out of memory\n"), 1);
    CHECK_NUM(logsSaying("Daily report: 1 monitor(s) left out, out of memory"), 1);
    CHECK_NUM(gRequests.size(), 1);
    if (gRequests.size() == 1) {
      CHECK_TEXT(gRequests[0].name, "hub.sync");
      CHECK_NUM(gRequests[0].notesBefore, 1);
    }
    // The report's end ran: the day's counts start over.
    CHECK(!gDailyReportGivenUp);
    CHECK_NUM(gCurrentLoopI2cErrors, 0);
    CHECK_NUM(gModbusResets, 1);
  }
  CHECK(swept);
  printf("  %u passes with one failed allocation: in %u the last monitor was left out, and the client asked for the sync\n",
         passes, lastOut);
  CHECK(lastOut > 0);
  if (firstK < 0) {
    return;
  }

  // The same pass on a client whose Notecard takes no notes: the part went into the note buffer
  // (publishNote()), and nothing is asked of the Notecard.
  clientSixMonitors();
  gNotecardAvailable = false;
  heapLeft(firstK, 1);
  reportPass(true);
  heapLeft(-1);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(!gNotes.empty() && !gNotes[0].sync);
  CHECK_NUM(entriesOf(gNotes).numbers.size(), 5);
  CHECK(!checkSync());
  CHECK_NUM(gRequests.size(), 0);
  CHECK_NUM(countText(gSerial, kSyncFailedPrint), 0);
  CHECK_NUM(gCurrentLoopI2cErrors, 0);
  CHECK_TEXT(gCardTrace, "");

  // The Notecard does not take the request: it was made once, the serial port says what
  // becomes of the report, and the report's end runs as ever.
  clientSixMonitors();
  gRequestFails = true;
  heapLeft(firstK, 1);
  reportPass(true);
  heapLeft(-1);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(checkSync());
  CHECK_NUM(countText(gSerial, kSyncFailedPrint), 1);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gCurrentLoopI2cErrors, 0);
  CHECK_NUM(gSchedules, 1);
  CHECK_TEXT(gCardTrace, "kick hub.sync kick ");

  // No memory for the request either: none is sent, and the serial port says the same.
  clientSixMonitors();
  gNoRequestMemory = true;
  heapLeft(firstK, 1);
  reportPass(true);
  heapLeft(-1);
  CHECK_NUM(gNotes.size(), 1);
  CHECK_NUM(entriesOf(gNotes).numbers.size(), 5);
  CHECK_NUM(gRequests.size(), 0);
  CHECK_NUM(countText(gSerial, kSyncFailedPrint), 1);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gCurrentLoopI2cErrors, 0);
  CHECK_NUM(gSchedules, 1);
  CHECK_TEXT(gCardTrace, "kick kick ");

  // With the day's I2C errors at the threshold their alarm follows the report, with a sync of
  // its own. The client asks for the report's sync all the same, before that alarm is made.
  clientSixMonitors();
  gCurrentLoopI2cErrors = I2C_ERROR_ALERT_THRESHOLD;
  heapLeft(firstK, 1);
  reportPass(true);
  heapLeft(-1);
  CHECK_NUM(gNotes.size(), 2);
  CHECK_NUM(countNotes(ALARM_FILE), 1);
  CHECK(checkSync());
  if (gRequests.size() == 1) {
    CHECK_NUM(gRequests[0].notesBefore, 1);
  }
  CHECK_TEXT(gCardTrace, "kick hub.sync kick ");

  // The request takes 29 seconds, an answer late within the Notecard library's 30 seconds a try
  // (Copilot's twenty-ninth review), and succeeds or fails. Kicked only before it, the
  // watchdog would have gone those 29 seconds without a kick by the end of the pass, which then
  // goes on to safeSleep() with no other: that kicks first after its first piece of sleep, 5
  // seconds in ECO and 15 in LOW_POWER, and the watchdog's 30 seconds would run out. It is kicked
  // right after the request, and the pass ends with the time since then none.
  for (int refused = 0; refused < 2; ++refused) {
    clientSixMonitors();
    gRequestFails = refused == 1;
    gRequestMs = 29000;
    heapLeft(firstK, 1);
    const unsigned long before = gMillis;
    reportPass(true);
    heapLeft(-1);
    CHECK_NUM(gNotes.size(), 1);
    CHECK(checkSync());
    CHECK_NUM(countText(gSerial, kSyncFailedPrint), refused);
    CHECK(!gDailyReportGivenUp);
    CHECK_NUM(gSchedules, 1);
    CHECK_TEXT(gCardTrace, "kick hub.sync kick ");
    CHECK_NUM(gMillis - before, 29000);
    CHECK_NUM(gMillis - gLastKickMillis, 0);
  }
}

// A part that the Notecard does not take is in the note buffer, or lost where that does not take it
// either, and the sync that it asks for waits with it, or is lost. Where that is the last one and the
// Notecard has the other, the client asks for the sync itself. Where it has none there is nothing to
// send.
static void testSyncWhenAPartIsNotSent() {
  printf("== the sync of a report of two parts, of which the Notecard does not take one, or both\n");
  enum { SENT, BUFFERED, LOST };
  for (bool available : {true, false}) {
    for (int first : {SENT, BUFFERED, LOST}) {
      for (int last : {SENT, BUFFERED, LOST}) {
        clientSixMonitors();
        gNotecardAvailable = available;
        for (int part = 0; part < 2; ++part) {
          const int what = part == 0 ? first : last;
          if (what != SENT) {
            (what == LOST ? gLostParts : gBufferedParts).insert(part);
          }
        }
        reportPass(true);
        CHECK_NUM(gLostNotes.size(), gLostParts.size());
        CHECK_NUM(gNotes.size(), 2 - gLostParts.size());
        CHECK_NUM(countText(gSerial, "Daily report queued\n"), first == LOST && last == LOST ? 0 : 1);
        if (!gNotes.empty()) {
          CHECK(checkSync() == (available && first == SENT && last != SENT));
        }
        CHECK_NUM(gRequests.size(), available && first == SENT && last != SENT ? 1 : 0);
        // The report's end runs whatever became of the parts.
        CHECK_NUM(gCurrentLoopI2cErrors, 0);
        CHECK_NUM(gModbusResets, 1);
      }
    }
  }
}

// An entry that the document has not even a slot for: add<JsonObject>() then gives a null object
// and leaves the list as it was. There is nothing of this monitor to take out again, and the
// entry before it, which went in whole and is counted as sent, has to stay. A part's document
// comes to this when its last pool of slots is full and the next one is not to be had. The sweep
// above meets it only where a pool happens to end just before an entry, so it is made here:
// one entry, then filler values one at a time, and at each count the next entry without any
// memory. Where the pool still has slots, the entry gets as far as they reach (and goes in whole
// when they are enough); where it has none, the entry gets no slot at all.
static void testEntryWithoutASlot() {
  printf("== a monitor's entry in a document that has no slot for it\n");
  wipeFlash();
  start(2, true);
  unsigned fitted = 0, cutShort = 0, noSlot = 0;
  const unsigned fillers = 2U * (unsigned)ARDUINOJSON_POOL_CAPACITY + 40U;
  for (unsigned f = 0; f <= fillers; ++f) {
    // The same document twice: once to see whether an entry gets a slot there, once for the call.
    bool gotSlot = false;
    for (int call = 0; call <= 1; ++call) {
      gMonitorState[0].lastDailySentValue = 0.0f;
      gMonitorState[1].lastDailySentValue = 0.0f;
      heapLeft(-1);
      TestJsonDocument doc;
      JsonArray sensors = doc["sensors"].to<JsonArray>();
      CHECK(appendDailyMonitor(doc, sensors, 0, 100000U));
      std::string first;
      serializeJson(sensors[0], first);
      JsonArray filler = doc["f"].to<JsonArray>();
      for (unsigned i = 0; i < f; ++i) {
        filler.add(1);
      }
      CHECK(!doc.overflowed());
      CHECK_NUM(sensors.size(), 1);
      heapLeft(0);
      if (call == 0) {
        JsonObject probe = sensors.add<JsonObject>();
        gotSlot = !probe.isNull();
        heapLeft(-1);
        CHECK_NUM(sensors.size(), gotSlot ? 2 : 1);
        CHECK(doc.overflowed() == !gotSlot);
        continue;
      }
      const bool went = appendDailyMonitor(doc, sensors, 1, 100000U);
      const long failed = gAlloc.failed;
      heapLeft(-1);
      std::string firstAfter;
      serializeJson(sensors[0], firstAfter);
      // The entry before it is there as it was, whatever became of this one.
      CHECK_TEXT(firstAfter.c_str(), first.c_str());
      CHECK(gMonitorState[0].lastDailySentValue == gMonitorState[0].currentValue);
      if (went) {
        // The slots that were left were enough for all of it: nothing asked the heap.
        ++fitted;
        CHECK(gotSlot);
        CHECK_NUM(failed, 0);
        CHECK(!doc.overflowed());
        CHECK_NUM(sensors.size(), 2);
        CHECK(gMonitorState[1].lastDailySentValue == gMonitorState[1].currentValue);
        continue;
      }
      if (gotSlot) {
        ++cutShort;
      } else {
        ++noSlot;
      }
      CHECK(failed > 0);
      CHECK(doc.overflowed());
      CHECK_NUM(sensors.size(), 1);
      CHECK(gMonitorState[1].lastDailySentValue == 0.0f);
      // The document still serializes, with the one entry.
      std::string text;
      serializeJson(doc["sensors"], text);
      CHECK_TEXT(text.c_str(), ("[" + first + "]").c_str());
    }
  }
  printf("  %u fillers tried: the next entry went in whole %u times, was cut short and taken out %u times, got no slot %u times\n",
         fillers + 1, fitted, cutShort, noSlot);
  CHECK(noSlot >= 1);
  CHECK(cutShort >= 1);
#if ARDUINOJSON_POOL_CAPACITY <= 16
  // An entry has more slots than such a pool: it never goes in without the heap.
  CHECK_NUM(fitted, 0);
#else
  CHECK(fitted >= 1);
#endif
  CHECK_NUM(fitted + cutShort + noSlot, fillers + 1);
}

// No monitor's entry is too large for a part of its own. The largest that the client's types
// allow, in a part of its own beside the longest device id and site name, stays under the
// limit of a part: every text at its full length in quotes, which are written as two characters
// each (no character is written as more), each kind of sensor with every field it can have,
// and numbers that are written long. So when an
// entry fails in a part of its own, it is for lack of memory: sendDailyReport()'s last branch,
// for an entry that fits no part, is never taken ("single monitor exceeds payload limit").
static void testLargestEntryFits() {
  printf("== the largest entry a monitor can have, in a part of its own\n");
  wipeFlash();
  start(8, true);
  char uidBefore[sizeof(gDeviceUID)];
  memcpy(uidBefore, gDeviceUID, sizeof(gDeviceUID));
  memset(gDeviceUID, '"', sizeof(gDeviceUID) - 1);
  gDeviceUID[sizeof(gDeviceUID) - 1] = '\0';
  memset(gConfig.siteName, '"', sizeof(gConfig.siteName) - 1);
  gConfig.siteName[sizeof(gConfig.siteName) - 1] = '\0';
  // roundTo() makes nothing of a value too small, and no number of one too large (written as
  // null): the longest are those with a sign, seven digits and an exponent of two.
  static const float kLong[] = {-1234567.9f, -0.12f, 3.0e38f, -1.234568e30f, 16777215.0f};
  static const SensorInterface kKinds[] = {SENSOR_DIGITAL, SENSOR_CURRENT_LOOP, SENSOR_ANALOG, SENSOR_PULSE};
  static const ObjectType kObjects[] = {OBJECT_TANK, OBJECT_ENGINE, OBJECT_PUMP, OBJECT_GAS, OBJECT_FLOW};
  size_t largest = 0;
  std::string largestText;
  unsigned tried = 0;
  for (const SensorInterface kind : kKinds) {
    for (const ObjectType object : kObjects) {
      for (int reused = 0; reused <= 1; ++reused) {
        for (const float value : kLong) {
          for (uint8_t reason = 0; reason <= 9; ++reason) {
            if (kind != SENSOR_CURRENT_LOOP && reason > 0) {
              continue;  // the fault's text is the current loop's alone
            }
            MonitorConfig &m = gConfig.monitors[0];
            MonitorRuntime &state = gMonitorState[0];
            memset(m.name, '"', sizeof(m.name) - 1);
            m.name[sizeof(m.name) - 1] = '\0';
            memset(m.measurementUnit, '"', sizeof(m.measurementUnit) - 1);
            m.measurementUnit[sizeof(m.measurementUnit) - 1] = '\0';
            m.sensorIndex = 255;
            m.userNumber = 255;
            m.objectType = object;
            m.sensorInterface = kind;
            m.loopPowerEnabled = true;
            m.sensorMinVoltage = 30.0f;
            m.hasLearnedCalibration = true;
            m.calVersion = (decltype(m.calVersion))-1;
            state.currentValue = value;
            state.currentSensorMa = value;
            state.currentSensorVoltage = value > 0.0f ? value : -value;
            state.lastSupplyVoltage = 31.9f;  // under the sensor's lowest supply plus 2.2 V: "lv"
            state.clipSuspected = true;
            state.lastLoopPowerOk = true;
            state.sensorFailed = true;
            state.sampleReused = reused != 0;
            state.lastReadingEpoch = 4294967295.0;
            state.clFault = reason;
            gMonitorHeightStub = value;
            TestJsonDocument doc;
            doc["c"] = gDeviceUID;
            doc["s"] = gConfig.siteName;
            doc["t"] = 4294967280UL;
            doc["p"] = (uint8_t)255;
            JsonArray sensors = doc["sensors"].to<JsonArray>();
            CHECK(appendDailyMonitor(doc, sensors, 0, DAILY_NOTE_PAYLOAD_LIMIT));
            CHECK(!doc.overflowed());
            CHECK_NUM(sensors.size(), 1);
            doc["m"] = false;
            const size_t size = measureJson(doc);
            ++tried;
            if (size > largest) {
              largest = size;
              largestText.clear();
              serializeJson(doc, largestText);
            }
          }
        }
      }
    }
  }
  gMonitorHeightStub = 96.0f;
  printf("  %u entries tried; the largest part of one monitor has %u of %u bytes:\n     %s\n", tried, (unsigned)largest,
         (unsigned)DAILY_NOTE_PAYLOAD_LIMIT, largestText.c_str());
  CHECK(tried == 4 * 5 * 2 * 5 + 5 * 2 * 5 * 9);
  CHECK(largest > 0 && largest <= DAILY_NOTE_PAYLOAD_LIMIT);
  // Every text in it is there at its full length: 23, 7, 47 and 31 quotes, two characters each.
  CHECK_NUM(countText(largestText, "\\\""), 23 + 7 + 47 + 31);

  // Eight such monitors in a report: each has a part's room, none is skipped.
  for (uint8_t i = 1; i < 8; ++i) {
    gConfig.monitors[i] = gConfig.monitors[0];
    gConfig.monitors[i].sensorIndex = (uint8_t)(248 + i);
    gMonitorState[i] = gMonitorState[0];
  }
  gConfig.monitors[0].sensorIndex = 248;
  gSerial.clear();
  twoHoursOfPolls();
  reportPass(true);
  const Entries sent = entriesOf(gNotes);
  CHECK(sent.parse && sent.inOrder);
  CHECK_NUM(sent.texts.size(), 8);
  for (size_t i = 0; i < sent.numbers.size(); ++i) {
    CHECK_NUM(sent.numbers[i], 248 + (long)i);
  }
  CHECK(sent.parts >= 2);
  for (const Note &note : gNotes) {
    if (note.file == DAILY_FILE) {
      // What publishNote() adds to a part after the size was looked at ("_sv" and "fv"; the mark
      // of more parts has its place in the part from the start, as false, the longer value).
      CHECK(note.json.size() <= DAILY_NOTE_PAYLOAD_LIMIT + 48U);
      // The part without those two, as it was looked at: within the limit, its mark set.
      const size_t added = note.json.rfind(",\"_sv\":");
      CHECK(added != std::string::npos && added + 1 <= DAILY_NOTE_PAYLOAD_LIMIT);
    }
  }
  CHECK_NUM(countText(gSerial, "Daily report entry skipped; single monitor exceeds payload limit\n"), 0);
  CHECK_NUM(countText(gSerial, "Daily report entry skipped; out of memory\n"), 0);
  CHECK_NUM(countText(gSerial, "Daily report queued\n"), 1);
  memcpy(gDeviceUID, uidBefore, sizeof(gDeviceUID));
}

// The first part at its longest, with the panel's profile in it. publishNote() writes a note into
// a buffer of its own (PUBLISH_NOTE_BUFFER characters), and a longer one into memory from the
// heap, which can fail. A note that waits in the note buffer for the Notecard is read back a line
// at a time in NOTE_REPLAY_LINE_MAX characters, with the file's name, the sync's flag, two tabs
// and the line's end, and a longer line is skipped. The first part has no limit of its own: the
// monitors that do not fit beside its block go to the parts after it. So the part must fit both,
// with every text at its full length (in quotes, written as two characters each, where the text
// can hold any character), the numbers written long, all eight monitors with both alarms latched,
// the charger's other registers with all that they say in a day (fullChargerDay()), and the panel's day
// (its use too) and profile at their longest. Both blocks that a charger can have are tried, the one
// of a link that answers and the one of a link that is down, with the numbers of
// testLargestEntryFits() and the Vin divider's reading among them.
static const char *const kFullCharger =
    "\"chg\":{\"ls\":3,\"cut\":2,\"lvd\":31.86,\"flt\":[511,127,249087],\"fltp\":1,\"ai\":238610,\"aih\":1193,\"ao\":238610,\"aoh\":1193,"
    "\"pm\":989.5,\"vmp\":89.8,\"voc\":89.8,\"ta\":[-40,120],\"th\":120,\"tb\":[-40,120]}";
static const char *const kFullChargerDay =
    "\"chg\":{\"flt\":[511,127,249087],\"fltp\":1,\"ai\":238610,\"aih\":1193,\"ao\":238610,\"aoh\":1193,"
    "\"pm\":989.5,\"vmp\":89.8,\"voc\":89.8,\"ta\":[-40,120],\"th\":120,\"tb\":[-40,120]}";
static void fullChargerDay() {
  const unsigned long now = gMillis;
  charger::Reads r;
  memset(&r, 0, sizeof(r));
  // The faults that are on, without those kept for the day (dayRead): the report marks them as not
  // all read ("fltp").
  r.hasState = r.hasCutoff = r.hasSweep = r.hasHeatsink = r.hasAmbient = r.hasRemote = r.hasCharge = r.hasLoad = true;
  r.liveRead = charger::ALL_WORDS;
  r.state = LOAD_STATE_LVD;
  r.cutoff = 10800;
  r.live = charger::words(SS_ARRAY_FAULT_KNOWN, SS_LOAD_FAULT_KNOWN, SS_ALARM_KNOWN);
  r.vmp = r.voc = 30440;
  r.pmax = 1;
  r.heatsink = r.ambient = r.remote = (uint8_t)-40;
  chargerPoll(30.0f, 1.0f, r, 120001);
  // Another sweep, so that it counts as one of this day, the other end of the temperatures, and all
  // that the charger can add to its amp hours in the 49.7 days that millis() counts.
  r.pmax = 65535;
  r.heatsink = r.ambient = r.remote = 120;
  r.chargeTenths = r.loadTenths = 238610;
  chargerPoll(30.0f, 1.0f, r, 120000);
  gMillis = now;
}
static void testLargestFirstPartFits() {
  printf("== the longest first part of a daily report, with the panel's profile\n");
  char uidBefore[sizeof(gDeviceUID)];
  memcpy(uidBefore, gDeviceUID, sizeof(gDeviceUID));
  memset(gDeviceUID, '"', sizeof(gDeviceUID) - 1);
  gDeviceUID[sizeof(gDeviceUID) - 1] = '\0';
  char errorText[SOLAR_ERROR_TEXT_ROOM];
  memset(errorText, '"', sizeof(errorText) - 1);
  errorText[sizeof(errorText) - 1] = '\0';
  static const float kLong[] = {-1234567.9f, -0.12f, 3.0e38f, -1.234568e30f, 16777215.0f};
  // The divider's reading goes into the report as it is read, without roundTo(), and is taken from
  // 0.5 V up (getEffectiveBatteryVoltage()).
  static const float kVin[] = {1234567.9f, 0.5123457f, 3.0e38f, 1.234568e30f, 16777215.0f};
  std::string longest[2];  // of a link that is down, and of one that answers
  unsigned tried = 0;
  for (int up = 0; up <= 1; ++up) {
    for (const float value : kLong) {
      for (const float vin : kVin) {
        wipeFlash();
        start(MAX_MONITORS, false);  // no monitor in the report: its first part is alone, "m" false
        memset(gConfig.siteName, '"', sizeof(gConfig.siteName) - 1);
        gConfig.siteName[sizeof(gConfig.siteName) - 1] = '\0';
        for (uint8_t i = 0; i < MAX_MONITORS; ++i) {
          gConfig.monitors[i].sensorIndex = (uint8_t)(248 + i);
          gMonitorState[i].highAlarmLatched = true;
          gMonitorState[i].lowAlarmLatched = true;
        }
        batteryMonitorOn();
        vinMonitorOn();
        gVinVoltage = vin;
        // The lowest power state, entered as long ago as the Opta's millis() counts.
        gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
        gEffectiveBatteryVoltage = value;
        gMillis = 0xFFFFFFFFUL;
        gPowerStateChangeMillis = 1;
        // And the client has run for as long as its figure for that can say, 136 years, in a run with
        // the longest mark and the longest number.
        gRunLookMillis = (uint32_t)gMillis;
        gRunMs = 0xFFFFFFFFULL * 1000ULL + 999;
        gChargerRun = 0xFFFFFFFFUL;
        gChargerRunNumber = 0xFFFFFFFFUL;
        // A weak signal, with every number at its longest, and a time without contact with Notehub.
        gSignal.rssi = gSignal.rsrp = gSignal.rsrq = INT_MIN;
        memset(gSignal.rat, '"', sizeof(gSignal.rat) - 1);
        gSignal.rat[sizeof(gSignal.rat) - 1] = '\0';
        gNotecardLink.gapMinutes_ = 0xFFFFFFFFUL;
        gNotecardLink.gapRestarts_ = 255;
        memset(gNotecardLink.gapWhy_, '"', sizeof(gNotecardLink.gapWhy_) - 1);
        gNotecardLink.gapWhy_[sizeof(gNotecardLink.gapWhy_) - 1] = '\0';
        // The charger: every count at the most it holds, and every reading at `value`. With a
        // link that answers and a battery's voltage of 0.1 V or less, the divider's is the one
        // the report gives.
        sErrCount = sErrTo = sErrCrc = sErrIda = sErrIfu = sErrOth = 0xFFFFFFFFUL;
        sErrText = errorText;
        sErrAddress = sErrMs = 0xFFFF;
        sErrImplausible = true;
        fullChargerDay();
        SolarData &d = gSolarManager._data;
        d.communicationOk = up != 0;
        d.batteryVoltage = d.arrayVoltage = d.chargeCurrent = value;
        d.batteryVoltageMinDaily = d.batteryVoltageMaxDaily = fabsf(value);
        d.consecutiveErrors = 255;
        d.firstReadMillis = 1;
        // The panel's day and profile at their longest (the header's testSizes() and
        // testProfileSizes()), with the alarm for the dark on and the half hours turned to now.
        // The day's use is the most that is told with a tenth: 479999.9 Wh.
        panelday::State s;
        memset(&s, 0, sizeof(s));
        s.day.seenSec = s.day.sunSec = 0xFFFFFFFFUL;
        s.day.useSec = 0xFFFFFFFFUL;
        s.day.useWattSec = 479999.9f * 3600.0f;
        s.day.panelMaxV = 199.94f;
        s.day.bestW = 19999.9f;
        s.darkSec = 0xFFFFFFFFUL;
        s.alert = true;
        for (uint8_t i = 0; i < panelday::SLOTS; ++i) {
          s.slots.seenSec[i] = s.slots.sunSec[i] = 1800;
          s.slots.wattSec[i] =
              i == 0 ? 12345.6f * 1800.0f : (float)((123456.7 * 3600.0 - 12345.6 * 1800.0) / 47.0);
        }
        s.slots.hand = (uint32_t)gNow / panelday::SLOT_SEC;
        gPanelWatch.restore(s);
        sendDailyReport();
        ++tried;
        CHECK(!gDailyReportGivenUp && !gPanelDayHeldOver);
        CHECK_NUM(gNotes.size(), 1);
        if (gNotes.size() != 1) {
          continue;
        }
        const std::string &json = gNotes[0].json;
        CHECK(gNotes[0].file == DAILY_FILE && gNotes[0].sync);
        CHECK(json.find(",\"wMax\":19999.9,\"use\":479999.9,\"dark\":65535,\"wh\":123456.7,\"pk\":12345.6,\"prof\":\"9" +
                        std::string(47, '4') + "\"},\"chg\":{") != std::string::npos);
        CHECK(json.find("\"p\":0,\"m\":false,") != std::string::npos);
        CHECK(json.find("\"sensors\":[],\"_sv\"") != std::string::npos);
        if (json.size() > longest[up].size()) {
          longest[up] = json;
        }
      }
    }
  }
  memcpy(gDeviceUID, uidBefore, sizeof(gDeviceUID));
  CHECK_NUM(tried, 2 * 5 * 5);
  for (int up = 0; up <= 1; ++up) {
    const std::string &text = longest[up];
    printf("  %s: the longest has %u characters (%u without the profile):\n     %s\n",
           up ? "a link that answers" : "a link that is down", (unsigned)text.size(),
           (unsigned)withoutProfile(text).size(), text.c_str());
    // With the charger's other registers: all of them, or without a link what the day brought. Every text
    // is there at its full length: 47 quotes of the device's id, 31 of the site's name, 7 of the
    // radio's technology, 95 of the Notecard's codes for a time without contact and, without a link,
    // the last error's, two characters each.
    // The charger's day, with its time and with the run's three figures at their longest, is the last
    // of the solar block, after the panel's.
    CHECK(text.find("\"}," + std::string(up ? kFullCharger : kFullChargerDay) +
                    ",\"at\":1796400030,\"up\":4294967295,\"run\":4294967295,\"rn\":4294967295},") != std::string::npos);
    CHECK_NUM(countText(text, "\\\""), 47 + 31 + 7 + 95 + (up ? 0 : SOLAR_ERROR_TEXT_ROOM - 1));
    CHECK_NUM(countText(text, "{\"k\":"), MAX_MONITORS);
    // The profile at its longest, after a comma: 84 characters (testProfileSizes()).
    CHECK_NUM(text.size() - withoutProfile(text).size(), 1 + 84);
    // Beside the firmware's version in "fv". (With the texts of the charger's faults and alarms,
    // which no client up to 2.4.0 could send, a link that answers had 1696.) A time without contact
    // with Notehub is 235 of it, and the run's three figures are 49.
    CHECK_NUM(text.size(), (up ? 1710 : 1741) + strlen(FIRMWARE_VERSION));
  }
  const std::string &largestText = longest[0].size() > longest[1].size() ? longest[0] : longest[1];
  const size_t largest = largestText.size();
  const std::string line = std::string(DAILY_FILE) + "\t1\t" + largestText + "\n";
  printf("  the longer one's line in the note buffer has %u characters\n", (unsigned)line.size());
  CHECK_NUM(line.size(), largest + 12);
  // publishNote() takes memory from the heap for a note of PUBLISH_NOTE_BUFFER characters or more.
  CHECK(largest < PUBLISH_NOTE_BUFFER);
  // fgets() reads at most NOTE_REPLAY_LINE_MAX - 1 characters of a line, and a line that does not
  // end in them is skipped.
  CHECK(line.size() <= NOTE_REPLAY_LINE_MAX - 1);
}

// The charger's other registers in the report (solar.chg, TankAlarm_ChargerWatch.h): what the watch
// has when the report is made. The day's part of it, the faults, the amp hours, the best sweep and
// the temperatures, begins anew once the report's first part, which has it, is safe with the Notecard
// or in the note buffer, and with no other report but one that has no solar block; of a link that is
// down, or a library that did not come up again, that part alone is told.
static std::string chargerIn(const std::string &json) {
  const size_t at = json.find("\"chg\":{");
  return at == std::string::npos ? "" : json.substr(at, json.find('}', at) + 1 - at);
}
static void testChargerInTheReport() {
  printf("== the charger's faults, cut-off, amp hours, sweep and temperatures in the report\n");
  wipeFlash();
  start(1, true);
  // Nothing read: the block is there with nothing in it, which tells the server that there is a charger.
  poll(kMin, kSunB, kSunP, kSunA);
  sendDailyReport();
  CHECK_NUM(gNotes.size(), 1);
  CHECK_TEXT(gNotes.size() == 1 ? chargerIn(gNotes[0].json) : "", "\"chg\":{}");

  charger::Reads r;
  memset(&r, 0, sizeof(r));
  r.hasState = r.hasCutoff = r.hasSweep = r.hasHeatsink = r.hasAmbient = r.hasRemote = r.hasCharge = r.hasLoad = true;
  r.liveRead = r.dayRead = charger::ALL_WORDS;
  r.state = LOAD_STATE_ON;
  r.cutoff = 3768;  // 11.5 V in the specification's scale, 11.12 V in the one the client goes by
  r.chargeTenths = 41230;
  r.loadTenths = 9120;
  r.vmp = 5931;
  r.pmax = 3643;
  r.voc = 7254;
  r.heatsink = 31;
  r.ambient = 4;
  r.remote = SS_REMOTE_TEMP_NONE;
  chargerPoll(kSunB, 0.07f, r, 2 * kMin);
  r.pmax = 3650;
  r.ambient = 19;
  r.live.load = SS_LOAD_FAULT_OVERCURRENT;
  chargerPoll(kSunB, 0.07f, r, 3 * kMin);
  r.live.load = 0;
  r.chargeTenths += 31;
  r.loadTenths += 1;
  chargerPoll(kSunB, 0.07f, r, 122 * kMin);
  const std::string lasting = "\"chg\":{\"ls\":1,\"lvd\":11.12,\"flt\":[0,2,0],\"ai\":31,\"aih\":2,\"ao\":1,\"aoh\":2,\"pm\":55.1,"
                              "\"vmp\":17.5,\"voc\":21.4,\"ta\":[4,19],\"th\":31}";

  // A report that cannot be made for lack of memory keeps the day, whole.
  gNotes.clear();
  heapLeft(0);
  sendDailyReport();
  heapLeft(-1);
  CHECK(gDailyReportGivenUp);
  CHECK_NUM(gNotes.size(), 0);

  sendDailyReport();
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(chargerIn(gNotes[0].json), lasting);
    // In the solar block, after the battery's figures. After it the block has the report's time to the
    // second, which the charger's alarms have too; the report's own is cut to the minute.
    CHECK(gNotes[0].json.find("\"bvMax\":13.2," + lasting + ",\"at\":1796400030" + ran() + "},\"sig\":{") != std::string::npos);
    CHECK(gNotes[0].json.find("\"t\":1796400000,") != std::string::npos);
  }

  // The report ended the day: the next has what is known of now alone. The faults and the amp hours
  // were not read since, and so it says nothing of them.
  const std::string ofNow = "\"chg\":{\"ls\":1,\"lvd\":11.12}";
  gMillis += 5 * kMin;
  gNotes.clear();
  sendDailyReport();
  CHECK_TEXT(gNotes.size() == 1 ? chargerIn(gNotes[0].json) : "", ofNow);

  // The link goes down in the day, or the library does not come up again after new settings: what the
  // day brought before that is told, and nothing of now. The fault that was seen has a mark that there
  // may be others ("fltp").
  for (int way = 0; way < 2; ++way) {
    r.live.load = SS_LOAD_FAULT_OVERCURRENT;
    r.pmax = way == 0 ? 3660 : 3661;  // another sweep than the last one
    r.chargeTenths += 9;
    chargerPoll(kSunB, 0.07f, r, (182 + 60 * way) * kMin);
    gSolarManager._data.communicationOk = way == 1;
    gSolarManager._initialized = way == 0;
    gNotes.clear();
    sendDailyReport();
    CHECK_TEXT(gNotes.size() == 1 ? chargerIn(gNotes[0].json) : "",
               "\"chg\":{\"flt\":[0,2,0],\"fltp\":1,\"ai\":9,\"aih\":1,\"ao\":0,\"aoh\":1,\"pm\":55.3,\"vmp\":17.5,\"voc\":21.4,"
               "\"ta\":[19,19],\"th\":31}");
    CHECK(gNotes.size() == 1 && gNotes[0].json.find(way == 0 ? "\"commOk\":0,\"scInit\":1," : "\"commOk\":0,\"scInit\":0,") != std::string::npos);
    // ... and a day on which it never came up brought nothing. The solar block has its time all the same,
    // once the client knows it.
    for (double now : {0.0, gNow}) {
      gNow = now;
      gNotes.clear();
      sendDailyReport();
      CHECK_TEXT(gNotes.size() == 1 ? chargerIn(gNotes[0].json) : "", "\"chg\":{}");
      CHECK(gNotes.size() == 1 && (gNotes[0].json.find("\"at\":1796400030" + ran() + "}") != std::string::npos) == (now > 0.0));
      CHECK(gNotes.size() == 1 && (gNotes[0].json.find("\"at\":") != std::string::npos) == (now > 0.0));
    }
  }

  // A report of two parts, the first of which has the charger. Where that one is lost, the day goes
  // on: the next report has it, with what came since. The other one does not matter to it.
  for (int lost = -1; lost <= 1; ++lost) {
    wipeFlash();
    start(MAX_MONITORS, true);
    for (uint8_t i = 0; i < MAX_MONITORS; ++i) {
      memset(gConfig.monitors[i].name, 'n', sizeof(gConfig.monitors[i].name) - 1);
      gConfig.monitors[i].name[sizeof(gConfig.monitors[i].name) - 1] = '\0';
    }
    poll(kMin, kSunB, kSunP, kSunA);
    r.pmax = 3643;
    r.ambient = 4;
    r.live.load = SS_LOAD_FAULT_OVERCURRENT;
    chargerPoll(kSunB, 0.07f, r, 2 * kMin);
    r.pmax = 3650;
    r.chargeTenths += 20;
    r.loadTenths += 3;
    chargerPoll(kSunB, 0.07f, r, 63 * kMin);
    gLostParts = {lost};
    sendDailyReport();
    CHECK(checkSync() == (lost == 1));
    gRequests.clear();
    CHECK_NUM(gNotes.size() + gLostNotes.size(), 2);
    CHECK_NUM(gLostNotes.size(), lost < 0 ? 0 : 1);
    const std::string first = lost == 0 && !gLostNotes.empty() ? gLostNotes[0] : gNotes.empty() ? "" : gNotes[0].json;
    CHECK_TEXT(chargerIn(first), "\"chg\":{\"ls\":1,\"lvd\":11.12,\"flt\":[0,2,0],\"ai\":20,\"aih\":1,\"ao\":3,\"aoh\":1,\"pm\":55.1,"
                                 "\"vmp\":17.5,\"voc\":21.4,\"ta\":[4,4],\"th\":31}");
    r.live.load = 0;
    r.day.array = SS_ARRAY_FAULT_ARRAY_HVD;
    r.pmax = 3000;  // a new sweep, less good than the one before the report
    r.ambient = 19;
    r.chargeTenths += 40;
    r.loadTenths += 2;
    chargerPoll(kSunB, 0.07f, r, 183 * kMin);
    r.day.array = 0;
    gLostParts.clear();
    gNotes.clear();
    sendDailyReport();
    CHECK_NUM(gNotes.size(), 2);
    CHECK_TEXT(gNotes.empty() ? "" : chargerIn(gNotes[0].json),
               lost == 0 ? "\"chg\":{\"ls\":1,\"lvd\":11.12,\"flt\":[16,2,0],\"ai\":60,\"aih\":3,\"ao\":5,\"aoh\":3,\"pm\":55.1,"
                           "\"vmp\":17.5,\"voc\":21.4,\"ta\":[4,19],\"th\":31}"
                         : "\"chg\":{\"ls\":1,\"lvd\":11.12,\"flt\":[16,0,0],\"ai\":40,\"aih\":2,\"ao\":2,\"aoh\":2,\"pm\":45.3,"
                           "\"vmp\":17.5,\"voc\":21.4,\"ta\":[19,19],\"th\":31}");
    // And that one ended the day.
    gNotes.clear();
    sendDailyReport();
    CHECK_TEXT(gNotes.empty() ? "" : chargerIn(gNotes[0].json), ofNow);
  }

  // No monitor in the report, and the solar block is switched off: no report goes out, and the day ends
  // at its time all the same. The first one after the block is switched on tells nothing of it.
  wipeFlash();
  start(0, false);
  gConfig.solarCharger.includeInDailyReport = false;
  poll(kMin, kSunB, kSunP, kSunA);
  r.live.load = SS_LOAD_FAULT_OVERCURRENT;
  chargerPoll(kSunB, 0.07f, r, 2 * kMin);
  r.live.load = 0;
  r.chargeTenths += 50;
  chargerPoll(kSunB, 0.07f, r, 122 * kMin);
  gNotes.clear();
  sendDailyReport();
  CHECK_NUM(gNotes.size(), 0);
  gConfig.solarCharger.includeInDailyReport = true;
  sendDailyReport();
  CHECK_TEXT(gNotes.size() == 1 ? chargerIn(gNotes[0].json) : "", ofNow);

  // The server takes no report of a client that goes by its label, or files it as another client's:
  // each report asks for the Notecard's UID first. One that goes out under the label all the same has
  // nothing of the charger, and the day goes on until one goes out under the UID.
  char uidBefore[sizeof(gDeviceUID)];
  memcpy(uidBefore, gDeviceUID, sizeof(gDeviceUID));
  strcpy(gDeviceUID, "dev:Silas tank");
  wipeFlash();
  start(1, true);
  gConfig.deviceUid[0] = '\0';
  poll(kMin, kSunB, kSunP, kSunA);
  chargerPoll(kSunB, 0.07f, r, 2 * kMin);
  r.chargeTenths += 17;
  chargerPoll(kSunB, 0.07f, r, 62 * kMin);
  const std::string whole = "\"chg\":{\"ls\":1,\"lvd\":11.12,\"flt\":[0,0,0],\"ai\":17,\"aih\":1,\"ao\":0,\"aoh\":1,\"ta\":[19,19],\"th\":31}";
  // The Notecard is not there, it does not answer, it has no memory for the question, it answers
  // without a UID, it gives one, and it is not asked again.
  enum { NOT_THERE, SILENT, NOT_ASKED, WITHOUT_IT, GIVES_IT, KNOWN, CASES };
  for (int report = 0; report < CASES; ++report) {
    gNotecardAvailable = report != NOT_THERE;
    gRequestFails = report == SILENT;
    gNoRequestMemory = report == NOT_ASKED;
    gNotecardUid = report >= GIVES_IT ? uidBefore : "";
    gConfigDirty = false;
    gNotes.clear();
    gRequests.clear();
    sendDailyReport();
    CHECK_NUM(gNotes.size(), 1);
    CHECK_TEXT(gNotes.empty() ? "" : chargerIn(gNotes[0].json), report < GIVES_IT ? "" : report == GIVES_IT ? whole : ofNow);
    const std::string client = std::string("{\"c\":\"") + (report < GIVES_IT ? "dev:Silas tank" : uidBefore) + "\",";
    CHECK(gNotes.empty() || gNotes[0].json.rfind(client, 0) == 0);
    // The rest of the solar block is there under the label too, as it is on a client of before these
    // readings. The time to the second goes with the charger's day alone, and the two are the block's
    // last.
    CHECK(gNotes.empty() || (gNotes[0].json.find("\"chg\"") == std::string::npos) == (report < GIVES_IT));
    CHECK(gNotes.empty() || (gNotes[0].json.find("\"at\":") == std::string::npos) == (report < GIVES_IT));
    CHECK(gNotes.empty() || report >= GIVES_IT || gNotes[0].json.find("\"solar\":{\"commOk\":1,\"scInit\":1,\"bv\":") != std::string::npos);
    CHECK(gNotes.empty() || report < GIVES_IT || gNotes[0].json.find("},\"at\":1796400030" + ran() + "},\"sig\":{") != std::string::npos);
    const bool asked = report == SILENT || report == WITHOUT_IT || report == GIVES_IT;
    CHECK_NUM(gRequests.size(), asked ? 1 : 0);
    CHECK(!asked || (gRequests[0].name == "hub.get" && gRequests[0].notesBefore == 0));
    gRequestsExpected += asked ? 1 : 0;
    CHECK(gConfigDirty == (report == GIVES_IT));
    CHECK_TEXT(gConfig.deviceUid, report < GIVES_IT ? "" : uidBefore);
  }
  // Nor has a report under the label what the day brought before the charger's link went down, or
  // before the library did not come up again: all of it is in the first one that goes out under the UID.
  for (int way = 0; way < 2; ++way) {
    wipeFlash();
    start(1, true);
    strcpy(gDeviceUID, "dev:Silas tank");
    gConfig.deviceUid[0] = '\0';
    gNotecardUid = "";
    poll(kMin, kSunB, kSunP, kSunA);
    chargerPoll(kSunB, 0.07f, r, 2 * kMin);
    r.chargeTenths += 23;
    chargerPoll(kSunB, 0.07f, r, 62 * kMin);
    gSolarManager._data.communicationOk = way == 1;
    gSolarManager._initialized = way == 0;
    const char *const block = way == 0 ? "\"solar\":{\"commOk\":0,\"scInit\":1," : "\"solar\":{\"commOk\":0,\"scInit\":0";
    for (bool known : {false, false, true}) {
      gNotecardUid = known ? uidBefore : "";
      gNotes.clear();
      gRequests.clear();
      sendDailyReport();
      CHECK_NUM(gNotes.size(), 1);
      CHECK(gNotes.empty() || gNotes[0].json.find(block) != std::string::npos);
      CHECK_TEXT(gNotes.empty() ? "" : chargerIn(gNotes[0].json),
                 known ? "\"chg\":{\"ai\":23,\"aih\":1,\"ao\":0,\"aoh\":1,\"ta\":[19,19],\"th\":31}" : "");
      CHECK(gNotes.empty() || (gNotes[0].json.find("\"chg\"") == std::string::npos) == !known);
      CHECK(gNotes.empty() || (gNotes[0].json.find("\"at\":") == std::string::npos) == !known);
      CHECK_NUM(gRequests.size(), 1);
      gRequestsExpected += 1;
    }
    gNotes.clear();
    sendDailyReport();
    CHECK_TEXT(gNotes.empty() ? "" : chargerIn(gNotes[0].json), "\"chg\":{}");
    gSolarManager._data.communicationOk = true;
    gSolarManager._initialized = true;
  }
  // Nothing is asked for a report that is not made.
  gConfig.deviceUid[0] = '\0';
  gConfig.monitorCount = 0;
  gConfig.solarCharger.includeInDailyReport = false;
  gNotes.clear();
  gRequests.clear();
  sendDailyReport();
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gRequests.size(), 0);
}

// A report without a solar block carries nothing of the charger, so nothing in it waits for the
// Notecard's UID: a client that goes by its label sends it as it did before these readings, and does
// not ask the Notecard for the UID first, though the Notecard would give it (sendDailyReport()). So
// it is with a client that watches no charger, and with one that watches one and leaves it out of the
// report. And the charger's day ends with such a report whatever became of its one part, as it does
// where no report is made: nothing of that day was in the part, and the first report after the block
// is switched on is not to tell of the days before it.
static void testNoSolarBlockAsksNoUid() {
  printf("== a report without a solar block: the UID is not asked for, and the charger's day ends with it\n");
  char uidBefore[sizeof(gDeviceUID)];
  memcpy(uidBefore, gDeviceUID, sizeof(gDeviceUID));
  static const char kLabel[] = "dev:Silas tank";
  // The client has its UID; it has none, and the Notecard would give it; or the Notecard has none to give.
  enum { KNOWN, TO_BE_HAD, NOT_TO_BE_HAD, UIDS };
  // The report's one part is taken by the Notecard, goes into the note buffer, or is lost.
  enum { TAKEN, BUFFERED, LOST, WAYS };
  unsigned days = 0;
  for (const bool watched : {false, true}) {
    for (int uid = 0; uid < UIDS; ++uid) {
      for (int way = 0; way < WAYS; ++way) {
        wipeFlash();
        start(1, true);
        gConfig.solarCharger.enabled = watched;
        gConfig.solarCharger.includeInDailyReport = !watched;
        gSolarManager._config = gConfig.solarCharger;
        gSolarManager._initialized = watched;
        CHECK(!solarBlockInDailyReport());
        const char *const name = uid == KNOWN ? uidBefore : kLabel;
        strcpy(gDeviceUID, name);
        if (uid != KNOWN) {
          gConfig.deviceUid[0] = '\0';
        }
        gNotecardUid = uid == TO_BE_HAD ? uidBefore : "";
        charger::Reads r;
        memset(&r, 0, sizeof(r));
        r.hasState = r.hasCutoff = r.hasHeatsink = r.hasAmbient = r.hasRemote = r.hasCharge = r.hasLoad = true;
        r.liveRead = r.dayRead = charger::ALL_WORDS;
        r.state = LOAD_STATE_ON;
        r.cutoff = 3768;
        r.chargeTenths = 41230;
        r.loadTenths = 9120;
        r.heatsink = 31;
        r.ambient = 19;
        r.remote = SS_REMOTE_TEMP_NONE;
        if (watched) {
          poll(kMin, kSunB, kSunP, kSunA);
          chargerPoll(kSunB, 0.07f, r, 2 * kMin);
          r.chargeTenths += 17;
          chargerPoll(kSunB, 0.07f, r, 62 * kMin);
        }
        if (way == BUFFERED) {
          gBufferedParts = {0};
        } else if (way == LOST) {
          gLostParts = {0};
        }
        gNotes.clear();
        gRequests.clear();
        gConfigDirty = false;
        sendDailyReport();
        CHECK_NUM(gNotes.size(), way == LOST ? 0 : 1);
        CHECK_NUM(gLostNotes.size(), way == LOST ? 1 : 0);
        const std::string part = way == LOST ? (gLostNotes.size() == 1 ? gLostNotes[0] : "") : gNotes.size() == 1 ? gNotes[0].json : "";
        // Under the name that the client had, with its monitor and nothing of the sun or the charger.
        CHECK(part.rfind(std::string("{\"c\":\"") + name + "\",", 0) == 0);
        CHECK(part.find("\"sensors\":[{") != std::string::npos);
        CHECK(part.find("\"solar\"") == std::string::npos && part.find("\"chg\"") == std::string::npos);
        // The Notecard was not asked for its UID, nor for a sync, and the client is who it was.
        CHECK_NUM(gRequests.size(), 0);
        CHECK(!gConfigDirty);
        CHECK_TEXT(gConfig.deviceUid, uid == KNOWN ? uidBefore : "");
        CHECK_TEXT(gDeviceUID, name);
        if (!watched) {
          continue;
        }
        // The charger's day ended with that report. The block is switched on, and the client has its
        // UID: the next report has the hour since, and not the 1.7 Ah of the hour before.
        gBufferedParts.clear();
        gLostParts.clear();
        gConfig.solarCharger.includeInDailyReport = true;
        memcpy(gDeviceUID, uidBefore, sizeof(gDeviceUID));
        strcpy(gConfig.deviceUid, uidBefore);
        r.chargeTenths += 5;
        chargerPoll(kSunB, 0.07f, r, 122 * kMin);
        gNotes.clear();
        gRequests.clear();
        sendDailyReport();
        CHECK_NUM(gNotes.size(), 1);
        CHECK_TEXT(gNotes.size() == 1 ? chargerIn(gNotes[0].json) : "",
                   "\"chg\":{\"ls\":1,\"lvd\":11.12,\"flt\":[0,0,0],\"ai\":5,\"aih\":1,\"ao\":0,\"aoh\":1,\"ta\":[19,19],\"th\":31}");
        CHECK_NUM(gRequests.size(), 0);
        ++days;
      }
    }
  }
  CHECK_NUM(days, UIDS * WAYS);
  memcpy(gDeviceUID, uidBefore, sizeof(gDeviceUID));
}

// The charger's day in the report says of which run of the client it is, and how long that run had
// gone at the report's time: "run" and "up", after "at", as the charger's alarms have them
// (appendChargerDayToDaily()). The server puts a run's reports and alarms in the order of "up"
// (charger::runTime()): an alarm's note that waited in the note buffer, from before the clock was set,
// is the older word after a report that the client made later.
static uint32_t numberIn(const std::string &json, const char *name) {
  const size_t at = json.find(std::string("\"") + name + "\":");
  return at == std::string::npos ? 0 : (uint32_t)strtoul(json.c_str() + at + strlen(name) + 3, nullptr, 10);
}
static void testReportSaysItsRun() {
  printf("== the run's mark and how long the run had gone, in the report's solar block\n");
  wipeFlash();
  start(1, true);
  poll(kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gChargerRun, 0);
  // Two hours and 3.7 seconds into the run. Both figures of time are of one moment, taken before the
  // block is made: the Notecard is asked for the signal after it, and takes four seconds to answer.
  gMillis = 120 * kMin + 3700;
  gSignalTakesMs = 4000;
  sendDailyReport();
  gSignalTakesMs = 0;
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() != 1) {
    return;
  }
  CHECK(gMillis >= 120 * kMin + 3700 + 4000);
  // The mark is of the moment at which the first of them was made, by the client's microseconds and by
  // its clock's second (charger::runMark()), and never 0. The charger's part joins the report last,
  // after the Notecard was asked for the signal: the mark is of that moment, four seconds on.
  const uint32_t mark = gChargerRun;
  const unsigned long madeMs = gMillis;
  CHECK(mark != 0 && (mark & 1) == 1);
  CHECK_NUM(mark, charger::runMark((uint32_t)(madeMs * 1000UL + 250), 1796400030UL, 0));
  CHECK(mark != ((uint32_t)(madeMs * 1000UL + 250) | 1UL));
  CHECK(gNotes[0].json.find("\"chg\":{},\"at\":1796400030,\"up\":7203,\"run\":" + std::to_string(mark) + "},\"sig\":{") != std::string::npos);
  // No number of the run here, where the client has no count of its runs: the block ends with the mark.
  CHECK(gChargerRunNumber == 0 && gNotes[0].json.find("\"rn\"") == std::string::npos);
  // The next day's has the same mark, and a day more.
  gMillis = 1560 * kMin + 999;
  gNotes.clear();
  sendDailyReport();
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gNotes.size() == 1 && gNotes[0].json.find("\"chg\":{},\"at\":1796400030,\"up\":93600,\"run\":" + std::to_string(mark) + "},") != std::string::npos);
  CHECK_NUM(gChargerRun, mark);
  // 50 days into the run, after millis() has started over (49.7 days): the figure counts on. loop() looks
  // at the run's time in every pass, as it does at the clock; here once, on day 40.
  const unsigned long kDay = 1440 * kMin;
  gMillis = 40 * kDay;
  CHECK(runMillis() == 40ULL * kDay);
  gMillis = 50 * kDay + 1500;
  CHECK(gMillis > 0xFFFFFFFFUL && (uint32_t)millis() == 25032704UL + 1500);
  gNotes.clear();
  sendDailyReport();
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gNotes.size() == 1 && gNotes[0].json.find("\"chg\":{},\"at\":1796400030,\"up\":4320001,\"run\":" + std::to_string(mark) + "},") != std::string::npos);
  // Without a clock the block has no time, and the two all the same: the server then goes by the time
  // of the report's note, and by where "up" puts it in its run.
  gNow = 0.0;
  gMillis += 5 * kMin;
  gNotes.clear();
  sendDailyReport();
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gNotes.size() == 1 && gNotes[0].json.find("\"chg\":{},\"up\":4320301,\"run\":" + std::to_string(mark) + "},") != std::string::npos);
  CHECK(gNotes.size() == 1 && gNotes[0].json.find("\"at\":") == std::string::npos);
  // The run's number, on a client that counts its runs (the Opta): the last of the block, after the
  // mark, as "rn". It is the run's, as the mark is, and every report of the run has the same: with a
  // clock and without. The server knows by it which of two runs came first (charger::ranBefore()).
  for (const bool clock : {false, true}) {
    gChargerRunNumber = 0x2B5C0029UL;
    gNow = clock ? 1796400030.0 : 0.0;
    gMillis += 5 * kMin;
    gNotes.clear();
    sendDailyReport();
    CHECK_NUM(gNotes.size(), 1);
    const std::string up = std::to_string(4320301 + (clock ? 600 : 300));
    CHECK(gNotes.size() == 1 && gNotes[0].json.find(std::string("\"chg\":{},") + (clock ? "\"at\":1796400030," : "") + "\"up\":" + up +
                                                    ",\"run\":" + std::to_string(mark) + ",\"rn\":727449641},") != std::string::npos);
    CHECK(gChargerRun == mark && gChargerRunNumber == 0x2B5C0029UL);
  }
  gNow = 0.0;
  // Another run of the client has another mark, and begins at nothing.
  start(1, true);
  poll(kMin, kSunB, kSunP, kSunA);
  gMillis = 120 * kMin + 3701;
  sendDailyReport();
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gChargerRun != 0 && gChargerRun != mark);
  CHECK(gNotes.size() == 1 && numberIn(gNotes[0].json, "run") == gChargerRun);
  CHECK(gNotes.size() == 1 && numberIn(gNotes[0].json, "up") == 7203);
  // So has a run that comes to its first report at the very microsecond of its own time at which the
  // first run came to its own, as a client that starts again can: its clock says a later second, here
  // by the 40 seconds of a restart and by a day, and that is in the mark too.
  for (const double later : {40.0, 86400.0}) {
    start(1, true);
    poll(kMin, kSunB, kSunP, kSunA);
    gMillis = 120 * kMin + 3700;
    gNow += later;
    gSignalTakesMs = 4000;
    sendDailyReport();
    gSignalTakesMs = 0;
    CHECK_NUM(gNotes.size(), 1);
    CHECK_NUM(gMillis, madeMs);
    CHECK(gChargerRun != 0 && gChargerRun != mark);
    CHECK_NUM(gChargerRun, charger::runMark((uint32_t)(madeMs * 1000UL + 250), 1796400030UL + (uint32_t)later, 0));
    CHECK(gNotes.size() == 1 && numberIn(gNotes[0].json, "run") == gChargerRun);
    CHECK(gNotes.size() == 1 && numberIn(gNotes[0].json, "up") == 7203);
  }
  // Without a clock, and without a count as here, the microseconds are all that the mark is made of,
  // and two such runs have the same.
  uint32_t bare = 0;
  for (int again = 0; again < 2; ++again) {
    start(1, true);
    poll(kMin, kSunB, kSunP, kSunA);
    gMillis = 120 * kMin + 3700;
    gNow = 0.0;
    gSignalTakesMs = 4000;
    sendDailyReport();
    gSignalTakesMs = 0;
    CHECK_NUM(gNotes.size(), 1);
    CHECK_NUM(gMillis, madeMs);
    CHECK_NUM(gChargerRun, (uint32_t)(madeMs * 1000UL + 250) | 1UL);
    CHECK(gNotes.size() == 1 && numberIn(gNotes[0].json, "run") == gChargerRun);
    CHECK(again == 0 || gChargerRun == bare);
    bare = gChargerRun;
  }
  CHECK(bare != mark);
  // A client without a charger says neither: its report has no solar block.
  start(1, true);
  gConfig.solarCharger.enabled = false;
  gMillis = 120 * kMin;
  sendDailyReport();
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gNotes.size() == 1 && gNotes[0].json.find("\"solar\"") == std::string::npos);
  CHECK(gNotes.size() == 1 && gNotes[0].json.find("\"up\"") == std::string::npos && gNotes[0].json.find("\"run\"") == std::string::npos);
  CHECK(gNotes.size() == 1 && gNotes[0].json.find("\"rn\"") == std::string::npos);
  CHECK(gChargerRun == 0 && gChargerRunNumber == 0);
}

// The charger's day and its time go into the solar block whole or not at all
// (appendChargerDayToDaily()): the document is filled up to every place before a pool's end and
// past it, and then the heap gives a few blocks more, or none. Either both are there, as the watch
// has them, or neither is, the document is marked as out of memory, and the client says once that
// the day is held over.
static void testChargerDayWholeOrNotAtAll() {
  printf("== the charger's day in a solar block that has no memory for it\n");
  clientWithChargerDay();
  const std::string day = kChargerDay;
  CHECK_TEXT(chargerDayNow(), day);
  const auto textOf = [](JsonObject solar) {
    std::string text;
    serializeJson(solar, text);
    return text;
  };
  unsigned whole = 0, heldOver = 0, longestRun = 0;
  for (int fails = -1; fails <= 1; fails += 2) {  // the heap stays empty from there on, or one allocation fails
    for (long left = 0; left <= 12; ++left) {
      unsigned run = 0;
      for (unsigned pad = 0; pad < 2 * ARDUINOJSON_POOL_CAPACITY + 40; ++pad) {
        TestJsonDocument doc;
        JsonObject solar = doc["solar"].to<JsonObject>();
        solar["commOk"] = 1;
        JsonArray filler = doc["pad"].to<JsonArray>();
        for (unsigned i = 0; i < pad; ++i) {
          filler.add(i);
        }
        CHECK(!doc.overflowed());
        gSerial.clear();
        gSerialLogs.clear();
        heapLeft(left, fails);
        const bool carried = appendChargerDayToDaily(doc, 1796400030UL, 86430);
        const long failed = gAlloc.failed;
        heapLeft(-1);
        // Held over exactly where an allocation failed.
        CHECK(carried == (failed == 0));
        if (carried) {
          ++whole;
          run = 0;
          CHECK_TEXT(textOf(solar), "{\"commOk\":1,\"chg\":" + day + ",\"at\":1796400030" + ran(86430) + "}");
          CHECK(!doc.overflowed());
          CHECK_NUM(countText(gSerial, kChargerHeldPrint), 0);
          CHECK_NUM(logsSaying(kChargerHeldLog), 0);
        } else {
          ++heldOver;
          longestRun = std::max(longestRun, ++run);
          CHECK_TEXT(textOf(solar), "{\"commOk\":1}");
          CHECK(doc.overflowed());
          CHECK_NUM(countText(gSerial, kChargerHeldPrint), 1);
          CHECK_NUM(logsSaying(kChargerHeldLog), 1);
          CHECK_NUM(gSerialLogs.size(), 1);
        }
        CHECK_NUM(filler.size(), pad);
      }
    }
  }
  printf("  pools of %d slots: whole in %u documents, held over in %u (up to %u in a row)\n", (int)ARDUINOJSON_POOL_CAPACITY, whole,
         heldOver, longestRun);
  CHECK(whole > 0 && heldOver > 0);
  // The day and its time take more than one slot, so more than one place in a row has no room for them.
  CHECK(longestRun > 1);

  // A document that had run out before gets neither, whatever memory there is by now.
  {
    TestJsonDocument doc;
    JsonObject solar = doc["solar"].to<JsonObject>();
    solar["commOk"] = 1;
    heapLeft(0);
    doc["lost"] = std::string(2000, 'x');
    heapLeft(-1);
    CHECK(doc.overflowed());
    gSerial.clear();
    gSerialLogs.clear();
    CHECK(!appendChargerDayToDaily(doc, 1796400030UL, 86430));
    CHECK_TEXT(textOf(solar), "{\"commOk\":1}");
    CHECK_NUM(countText(gSerial, kChargerHeldPrint), 1);
    CHECK_NUM(logsSaying(kChargerHeldLog), 1);
  }
  // Without a clock the day goes without its time, and is whole by itself.
  {
    TestJsonDocument doc;
    JsonObject solar = doc["solar"].to<JsonObject>();
    solar["commOk"] = 1;
    CHECK(appendChargerDayToDaily(doc, 0, 86430));
    CHECK_TEXT(textOf(solar), "{\"commOk\":1,\"chg\":" + day + ran(86430) + "}");
  }
  // After a link that went down, or a library that did not come up again, the day alone is told:
  // nothing of now, and the faults with the mark that there may be others.
  for (int way = 0; way < 2; ++way) {
    gSolarManager._data.communicationOk = way == 1;
    gSolarManager._initialized = way == 0;
    TestJsonDocument doc;
    JsonObject solar = doc["solar"].to<JsonObject>();
    CHECK(appendChargerDayToDaily(doc, 1796400030UL, 86430));
    CHECK_TEXT(textOf(solar), "{\"chg\":{\"flt\":[0,2,0],\"fltp\":1,\"ai\":31,\"aih\":2,\"ao\":1,\"aoh\":2,\"pm\":55.1,\"vmp\":17.5,\"voc\":21.4,"
                              "\"ta\":[4,19],\"th\":31,\"tb\":[-3,-3]},\"at\":1796400030" + ran(86430) + "}");
  }
  gSolarManager._data.communicationOk = true;
  gSolarManager._initialized = true;
  // Nothing is written, and nothing is held over, where there is no solar block, or where the report
  // goes out under the device label: sendDailyReport() ends the day of the one, and lets that of the
  // other go on.
  {
    TestJsonDocument doc;
    doc["c"] = gDeviceUID;
    gSerial.clear();
    CHECK(appendChargerDayToDaily(doc, 1796400030UL, 86430));
    std::string text;
    serializeJson(doc, text);
    CHECK_TEXT(text, std::string("{\"c\":\"") + gDeviceUID + "\"}");
    char uidBefore[sizeof(gDeviceUID)], storedBefore[sizeof(gConfig.deviceUid)];
    memcpy(uidBefore, gDeviceUID, sizeof(gDeviceUID));
    memcpy(storedBefore, gConfig.deviceUid, sizeof(storedBefore));
    CHECK(haveDeviceUid());
    strcpy(gDeviceUID, "Silas tank");
    gConfig.deviceUid[0] = '\0';
    JsonObject solar = doc["solar"].to<JsonObject>();
    solar["commOk"] = 1;
    heapLeft(0);
    CHECK(appendChargerDayToDaily(doc, 1796400030UL, 86430));
    heapLeft(-1);
    CHECK_TEXT(textOf(solar), "{\"commOk\":1}");
    CHECK(!doc.overflowed());
    CHECK_NUM(countText(gSerial, kChargerHeldPrint), 0);
    memcpy(gDeviceUID, uidBefore, sizeof(gDeviceUID));
    memcpy(gConfig.deviceUid, storedBefore, sizeof(storedBefore));
  }
  CHECK_TEXT(chargerDayNow(), day);  // the helper itself ends no day
}

// A client whose LOAD went off at the low battery, which it told, and is on again since a few minutes:
// nothing is owed, and a report made now says that LOAD is on.
static void clientAfterACutThatWasTold() {
  wipeFlash();
  start(1, true);
  gNotes.clear();
  gLostNotes.clear();
  poll(kMin, kSunB, kSunP, kSunA);
  charger::Reads r;
  memset(&r, 0, sizeof(r));
  r.hasState = r.hasCutoff = true;
  r.cutoff = 3768;
  r.state = LOAD_STATE_ON;
  chargerPoll(kSunB, 0.07f, r, 2 * kMin);  // something runs from LOAD
  r.state = LOAD_STATE_LVD;
  chargerPoll(11.0f, 0.0f, r, 3 * kMin);
  CHECK(gChargerWatch.owed() == charger::EVENT_CUT);
  gChargerWatch.told(charger::EVENT_CUT);
  r.state = LOAD_STATE_ON;
  chargerPoll(kSunB, 0.07f, r, 4 * kMin);
  chargerPoll(kSunB, 0.07f, r, 5 * kMin);
  CHECK(gChargerWatch.owed() == charger::EVENT_NONE);
  CHECK_TEXT(chargerDayNow(), "{\"ls\":1,\"lvd\":11.12}");
}
// Whether LOAD that goes off now is news to the client's watch: it is after a report that said that
// LOAD was on again, as the server shows it on from then (charger::Watch::finishDay()). Asked of a copy.
static bool cutIsNewsNow() {
  charger::Watch watch = gChargerWatch;
  charger::Reads r;
  memset(&r, 0, sizeof(r));
  r.hasState = r.hasCutoff = true;
  r.cutoff = 3768;
  r.state = LOAD_STATE_LVD;
  watch.addLoad(11.0f, 0.0f, r, charger::CHEMISTRY_UNKNOWN, (uint32_t)(6 * kMin));
  return watch.owed() == charger::EVENT_CUT;
}

// What a report says of LOAD counts only where it went out with the charger's day. One that had no
// memory for the day, or whose first part was lost, said it to nobody: a later report that ends the day
// without a word of the charger, as the solar block was switched off meanwhile, does not go by it
// (charger::Watch::holdDayOver(); found by a bug planted in the lines of the review's nineteenth round).
static void testChargerDayNotCarriedSaysNothingOfLoad() {
  printf("== what a report said of LOAD where it went out without the charger's day\n");
  // The report that ends the day without the solar block.
  const auto reportWithoutTheBlock = []() {
    gConfig.solarCharger.includeInDailyReport = false;
    gNotes.clear();
    sendDailyReport();
    CHECK_NUM(gNotes.size(), 1);
    CHECK(gNotes.size() == 1 && gNotes[0].json.find("\"solar\"") == std::string::npos);
  };
  // It went out with the day: LOAD was said to be on, and that counts once.
  clientAfterACutThatWasTold();
  CHECK(!cutIsNewsNow());
  sendDailyReport();
  CHECK_NUM(gNotes.size(), 1);
  CHECK_TEXT(gNotes.size() == 1 ? chargerIn(gNotes[0].json) : "", "\"chg\":{\"ls\":1,\"lvd\":11.12}");
  CHECK(cutIsNewsNow());
  reportWithoutTheBlock();
  CHECK(cutIsNewsNow());

  // No memory for the day, in a solar block filled up to each place before a pool's end, with a heap
  // that gives no block more, or a few: where the day was written and taken out again, nothing was said.
  unsigned heldOver = 0, whole = 0;
  for (unsigned n = 0; n < 4 * (ARDUINOJSON_POOL_CAPACITY + 40); ++n) {
    const unsigned pad = n / 4;
    const long left = (long)(n % 4);
    clientAfterACutThatWasTold();
    {
      TestJsonDocument doc;
      JsonObject solar = doc["solar"].to<JsonObject>();
      solar["commOk"] = 1;
      JsonArray filler = doc["pad"].to<JsonArray>();
      for (unsigned i = 0; i < pad; ++i) {
        filler.add(i);
      }
      CHECK(!doc.overflowed());
      heapLeft(left);
      const bool carried = appendChargerDayToDaily(doc, 1796400030UL, 86430);
      heapLeft(-1);
      CHECK(!cutIsNewsNow());  // the helper ends no day
      if (carried) {
        // As sendDailyReport() does once the part is safe.
        ++whole;
        gChargerWatch.finishDay();
        CHECK(cutIsNewsNow());
        continue;
      }
      ++heldOver;
    }
    reportWithoutTheBlock();
    CHECK(!cutIsNewsNow());
  }
  CHECK(heldOver > 0 && whole > 0);

  // The first part, with the day in it, is lost: neither the Notecard nor the note buffer took it.
  for (const bool lost : {true, false}) {
    clientAfterACutThatWasTold();
    if (lost) {
      gLostParts = {0};
    }
    sendDailyReport();
    gLostParts.clear();
    CHECK_NUM(gLostNotes.size(), lost ? 1 : 0);
    CHECK_TEXT(chargerIn(lost && !gLostNotes.empty() ? gLostNotes[0] : gNotes.empty() ? "" : gNotes[0].json), "\"chg\":{\"ls\":1,\"lvd\":11.12}");
    CHECK(cutIsNewsNow() == !lost);
    reportWithoutTheBlock();
    CHECK(cutIsNewsNow() == !lost);
  }
  gConfig.solarCharger.includeInDailyReport = true;
}

// One minute of loop(): a poll, and the pass that looks whether a report is due (duePass(), which
// is loop()'s own rules and what follows them).
static unsigned long gMinuteMs = 0;
static void minute(bool memory, bool sun = true) {
  gMinuteMs += kMin;
  if (sun) {
    poll(gMinuteMs, kSunB, kSunP, kSunA);
  } else {
    poll(gMinuteMs, kDarkB, kDarkP, kDarkA);
  }
  gNow += 60.0;
  if (!memory) {
    heapLeft(0);
  }
  duePass();
  heapLeft(-1);
}

// A report that was not sent stays due and is tried again a quarter of an hour later, and not
// before: by the schedule, in the solar-only mode and on a client that never had the time, and
// also when the rule that made it due no longer says so (a config update has scheduled the next
// report anew, or the client's own 24 hours count from the try).
static void testReportTriedAgain() {
  printf("== a daily report that was not sent is tried again a quarter of an hour later\n");
  // By the schedule. The client's clock says 16:00:30 UTC, and the report is due at 17:00.
  wipeFlash();
  start(1, true);
  gMonitorState[0].highAlarmLatched = true;
  gConfig.reportHour = 17;
  gConfig.reportMinute = 0;
  scheduleNextDailyReport();  // as loop() does once the time is known
  CHECK(gNextDailyReportEpoch == 1796403600.0);
  CHECK_NUM(gSchedules, 1);
  gMinuteMs = 0;
  for (int i = 1; i <= 59; ++i) {
    minute(true);
  }
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(triesNotSent(), 0);
  minute(false);  // due, and no memory for its first part
  CHECK_NUM(triesNotSent(), 1);
  CHECK(gDailyReportGivenUp);
  CHECK_NUM(gDailyReportGivenUpMillis, 60 * kMin);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gSchedules, 1);
  CHECK(gNextDailyReportEpoch == 1796403600.0);
  CHECK_NUM(gWrites, 0);
  CHECK_NUM(logsSaying(kNotSentLog), 1);
  for (int i = 61; i <= 74; ++i) {
    minute(true);  // still due by the schedule, with memory there: not tried yet
  }
  CHECK_NUM(triesNotSent(), 1);
  CHECK_NUM(gNotes.size(), 0);
  minute(false);  // a quarter of an hour after the first try: the second, and still no memory
  CHECK_NUM(triesNotSent(), 2);
  CHECK(gDailyReportGivenUp);
  CHECK_NUM(gDailyReportGivenUpMillis, 75 * kMin);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gSchedules, 1);
  CHECK_NUM(logsSaying(kNotSentLog), 1);  // the serial log is told of the first alone
  for (int i = 76; i <= 80; ++i) {
    minute(true);
  }
  // A config update comes in: applyConfigUpdate() schedules the next report anew, whatever it
  // changed, and that is tomorrow's. By the schedule nothing is due any more.
  scheduleNextDailyReport();
  CHECK_NUM(gSchedules, 2);
  CHECK(gNextDailyReportEpoch == 1796403600.0 + 86400.0);
  CHECK(currentEpoch() < gNextDailyReportEpoch);
  for (int i = 81; i <= 89; ++i) {
    minute(true);
  }
  CHECK_NUM(triesNotSent(), 2);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gWrites, 0);
  CHECK(gDailyReportGivenUp);
  minute(true);  // the third try, with memory: the report that was given up is due all the same
  CHECK_NUM(triesNotSent(), 2);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].file, DAILY_FILE);
    CHECK(gNotes[0].sync);
    // The report of 17:30, with the panel's 89 minutes and the list of alarms. Its energy counts
    // the three half hours of sun whole, at the power that their polls read: 59.4 Wh.
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":1796405400,\"p\":0,\"m\":false,\"v\":13.2,\"vs\":\"mppt\","
               "\"solar\":{\"commOk\":1,\"scInit\":1,\"bv\":13.2,\"av\":18.4,\"ic\":3,\"bvMin\":13.2,\"bvMax\":13.2,"
               "\"panel\":{\"seen\":89,\"sun\":89,\"vMax\":18.4,\"wMax\":39.6,\"wh\":59.4,\"pk\":39.6,"
               "\"prof\":\"--------------------------------999-------------\"},\"chg\":{},\"at\":1796405430" + ran() + "},"
               "\"sig\":{\"bars\":1,\"rssi\":-89,\"rsrp\":-112,\"rsrq\":-14,\"rat\":\"lte\"},"
               "\"alarms\":[{\"k\":1,\"hi\":true,\"lo\":false}],"
               "\"sensors\":[{\"n\":\"Tank 1\",\"k\":1,\"ot\":\"tank\",\"st\":\"analog\",\"vt\":2.5,\"lvl\":40,\"cap\":96,\"t\":1796399880}],"
               "\"_sv\":1,\"fv\":\"" FIRMWARE_VERSION "\"}");
  }
  CHECK_NUM(gSchedules, 3);
  CHECK(gNextDailyReportEpoch == 1796403600.0 + 86400.0);  // tomorrow's, not the day after's
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gWrites, 1);
  for (int i = 91; i <= 125; ++i) {
    minute(true);  // and no second report a quarter of an hour on
  }
  CHECK_NUM(gNotes.size(), 1);
  CHECK_NUM(triesNotSent(), 2);
  CHECK_NUM(gSchedules, 3);
  // The next day's report runs out of memory too: that is a new run of tries, and the serial
  // log is told of its first.
  gNow = 1796403600.0 + 86400.0 - 30.0;
  minute(false);
  CHECK_NUM(triesNotSent(), 3);
  CHECK_NUM(logsSaying(kNotSentLog), 2);
  CHECK_NUM(gNotes.size(), 1);
  for (int i = 0; i < 14; ++i) {
    minute(true);
  }
  CHECK_NUM(gNotes.size(), 1);
  minute(true);
  CHECK_NUM(gNotes.size(), 2);
  CHECK_NUM(gSchedules, 4);
  CHECK(gNextDailyReportEpoch == 1796403600.0 + 2.0 * 86400.0);

  // In the solar-only mode a report is due 20 hours after the last one, while the battery's
  // voltage lets the sensors be read. The last one was 19 and a half hours ago.
  wipeFlash();
  start(0, false);
  gSolarOnly = true;
  gSolarOnlyStartupComplete = true;
  gVoltageGateOpen = true;
  gConfig.solarOnlyConfig.opportunisticReportHours = 20;
  const double lastReport = gNow - 19.5 * 3600.0;
  gSolarOnlyLastReportEpoch = lastReport;
  gMinuteMs = 0;
  for (int i = 1; i <= 29; ++i) {
    minute(true);
  }
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(triesNotSent(), 0);
  minute(false);  // 20 hours: due, and no memory
  CHECK_NUM(triesNotSent(), 1);
  CHECK(gDailyReportGivenUp);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gSolarStateSaves, 0);  // the time of the last report is not moved on, nor saved
  CHECK(gSolarOnlyLastReportEpoch == lastReport);
  CHECK_NUM(gSchedules, 0);
  for (int i = 31; i <= 44; ++i) {
    minute(true);
  }
  CHECK_NUM(triesNotSent(), 1);
  CHECK_NUM(gNotes.size(), 0);
  // A quarter of an hour on the voltage is too low for the sensors: the report is not due by
  // the mode's own rule, and the second try waits for it.
  gVoltageGateOpen = false;
  minute(true);
  minute(true);
  CHECK_NUM(gNotes.size(), 0);
  CHECK(gDailyReportGivenUp);
  gVoltageGateOpen = true;
  minute(true);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"panel\":{\"seen\":46,\"sun\":46,") != std::string::npos);
    CHECK(gNotes[0].json.find("\"p\":0,\"m\":false,") != std::string::npos);
    CHECK(gNotes[0].json.find("\"alarms\":[],\"sensors\":[],\"_sv\"") != std::string::npos);
  }
  CHECK_NUM(gSolarStateSaves, 1);
  CHECK(gSolarOnlyLastReportEpoch == gNow);
  CHECK_NUM(gSchedules, 1);
  minute(true);
  CHECK_NUM(gNotes.size(), 1);

  // The same mode, and a report that is due by the schedule alone (the last one was two hours
  // ago). It is not sent, and a config update then schedules the next one anew: neither of the
  // mode's rules says "due" any more. It is tried again all the same, under the mode's own
  // conditions: with the time known, the start-up over and the voltage high enough.
  wipeFlash();
  start(0, false);
  gSolarOnly = true;
  gSolarOnlyStartupComplete = true;
  gVoltageGateOpen = true;
  gConfig.solarOnlyConfig.opportunisticReportHours = 20;
  gConfig.reportHour = 17;
  gConfig.reportMinute = 0;
  scheduleNextDailyReport();
  CHECK(gNextDailyReportEpoch == 1796403600.0);
  gNow = 1796403600.0 - 90.0;
  gSolarOnlyLastReportEpoch = gNow - 2.0 * 3600.0;
  gMinuteMs = 0;
  minute(true);
  CHECK_NUM(triesNotSent(), 0);
  minute(false);  // 17:00:30: due by the schedule, and no memory
  CHECK_NUM(triesNotSent(), 1);
  CHECK(gDailyReportGivenUp);
  CHECK_NUM(gDailyReportGivenUpMillis, 2 * kMin);
  scheduleNextDailyReport();  // the config update
  CHECK(gNextDailyReportEpoch == 1796403600.0 + 86400.0);
  for (int i = 3; i <= 16; ++i) {
    minute(true);
  }
  CHECK_NUM(triesNotSent(), 1);
  CHECK_NUM(gNotes.size(), 0);
  {
    // The quarter of an hour is over. Each of the mode's three conditions holds the try back
    // while it is not met.
    const double nowWas = gNow;
    gVoltageGateOpen = false;
    minute(true);
    CHECK_NUM(gNotes.size(), 0);
    gVoltageGateOpen = true;
    gSolarOnlyStartupComplete = false;
    minute(true);
    CHECK_NUM(gNotes.size(), 0);
    gSolarOnlyStartupComplete = true;
    gNow = 0.0;  // (the time cannot be lost on the client: the rule is tried all the same)
    gMinuteMs += kMin;
    poll(gMinuteMs, kSunB, kSunP, kSunA);
    duePass();
    CHECK_NUM(gNotes.size(), 0);
    CHECK(gDailyReportGivenUp);
    CHECK_NUM(triesNotSent(), 1);
    gNow = nowWas + 3.0 * 60.0;
  }
  minute(true);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"panel\":{\"seen\":19,\"sun\":19,") != std::string::npos);
  }
  CHECK_NUM(gSolarStateSaves, 1);
  CHECK(gSolarOnlyLastReportEpoch == gNow);
  CHECK(gNextDailyReportEpoch == 1796403600.0 + 86400.0);
  for (int i = 0; i < 20; ++i) {
    minute(true);
  }
  CHECK_NUM(gNotes.size(), 1);

  // A client that never had the time sends a report every 24 hours of its own clock, which is
  // moved on when the report is tried. One that is not sent then is tried again a quarter of an
  // hour later all the same, and the reports after it keep to the 24 hours of the first try.
  wipeFlash();
  start(1, true);
  gNow = 0.0;
  gNextDailyReportEpoch = 0.0;
  lastFallbackReportMillis = 0;
  const unsigned long kDay = 24UL * 60UL * kMin;
  gMillis = kDay - 1;
  duePass();
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(triesNotSent(), 0);
  gMillis = kDay;
  heapLeft(0);
  duePass();
  heapLeft(-1);
  CHECK_NUM(triesNotSent(), 1);
  CHECK(gDailyReportGivenUp);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(lastFallbackReportMillis, kDay);
  gMillis = kDay + DAILY_REPORT_RETRY_MS - 1;
  duePass();
  CHECK_NUM(triesNotSent(), 1);
  CHECK_NUM(gNotes.size(), 0);
  gMillis = kDay + DAILY_REPORT_RETRY_MS;
  heapLeft(0);
  duePass();  // the second try, and still no memory
  heapLeft(-1);
  CHECK_NUM(triesNotSent(), 2);
  CHECK(gDailyReportGivenUp);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(logsSaying(kNotSentLog), 1);
  gMillis = kDay + 2 * DAILY_REPORT_RETRY_MS - 1;
  duePass();
  CHECK_NUM(triesNotSent(), 2);
  CHECK_NUM(gNotes.size(), 0);
  gMillis = kDay + 2 * DAILY_REPORT_RETRY_MS;
  duePass();  // the third, with memory
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"t\":0,\"p\":0,") != std::string::npos);
  }
  CHECK_NUM(gSchedules, 1);
  CHECK_NUM(lastFallbackReportMillis, kDay);  // the client's 24 hours count from the first try
  for (unsigned long later = 3 * DAILY_REPORT_RETRY_MS; later < kDay; later += DAILY_REPORT_RETRY_MS) {
    gMillis = kDay + later;
    duePass();
  }
  gMillis = 2 * kDay - 1;
  duePass();
  CHECK_NUM(gNotes.size(), 1);
  CHECK_NUM(triesNotSent(), 2);
  gMillis = 2 * kDay;
  duePass();
  CHECK_NUM(gNotes.size(), 2);
  CHECK_NUM(gSchedules, 2);
  CHECK_NUM(lastFallbackReportMillis, 2 * kDay);

  // The quarter of an hour over a wrap of millis() (every 49.7 days on the client). The pass's
  // own rules say "not due" here (reportPass(false)): the report that was given up is due by
  // its mark alone.
  wipeFlash();
  start(1, true);
  poll(kMin, kSunB, kSunP, kSunA);
  poll(2 * kMin, kSunB, kSunP, kSunA);
  gMillis = 0xFFFFF000UL;
  heapLeft(0);
  reportPass(true);
  heapLeft(-1);
  CHECK(gDailyReportGivenUp);
  CHECK_NUM(gDailyReportGivenUpMillis, 0xFFFFF000UL);
  gMillis = 0x00000200UL;  // wrapped: 4.6 seconds after the try
  reportPass(false);
  CHECK(gDailyReportGivenUp);
  CHECK_NUM(gNotes.size(), 0);
  reportPass(true);  // nor when the pass's rules say "due"
  CHECK(gDailyReportGivenUp);
  CHECK_NUM(gNotes.size(), 0);
  gMillis = DAILY_REPORT_RETRY_MS - 0x1000UL - 1;  // a millisecond short of the quarter of an hour
  reportPass(false);
  CHECK(gDailyReportGivenUp);
  CHECK_NUM(gNotes.size(), 0);
  reportPass(true);
  CHECK(gDailyReportGivenUp);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(triesNotSent(), 1);
  gMillis = DAILY_REPORT_RETRY_MS - 0x1000UL;
  reportPass(false);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(countNotes(DAILY_FILE), 1);
  // With no report given up, a pass in which none is due does nothing, however long ago the
  // last try was.
  gMillis += 4 * DAILY_REPORT_RETRY_MS;
  reportPass(false);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(countNotes(DAILY_FILE), 1);
  CHECK_NUM(triesNotSent(), 1);
  wipeFlash();
  start(1, true);
  poll(kMin, kSunB, kSunP, kSunA);
  gMillis = 2 * DAILY_REPORT_RETRY_MS;
  reportPass(false);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(triesNotSent(), 0);
  CHECK_NUM(gSchedules, 0);
}

// A report that cannot be built is tried nine times in all, a quarter of an hour apart, and is
// then given up for the day: the next one comes at its own time, with the counts and the panel's
// day of both days. A try that goes out ends the tries, and the next shortage has nine of its
// own. In the solar-only mode the tries go on. Nothing of the tries is kept over a restart.
static const char *const kGivenUpLog = "Daily report given up for today: out of memory";
static unsigned givenUpPrints() { return countText(gSerial, "Daily report given up for today: out of memory\n"); }
static void testReportGivenUpForTheDay() {
  printf("== a daily report that cannot be built for two hours is given up for the day\n");
  // By the schedule. The client's clock says 16:00:30 UTC, and the report is due at 17:00.
  wipeFlash();
  start(1, true);
  gMonitorState[0].highAlarmLatched = true;
  gCurrentLoopI2cErrors = 7;
  sErrCount = 2;
  sErrTo = 2;
  gBatteryData.voltageMin = 12.1f;
  gConfig.reportHour = 17;
  gConfig.reportMinute = 0;
  scheduleNextDailyReport();
  CHECK(gNextDailyReportEpoch == 1796403600.0);
  gMinuteMs = 0;
  for (int i = 1; i <= 59; ++i) {
    minute(true);
  }
  CHECK_NUM(triesNotSent(), 0);
  CHECK_NUM(gDailyReportTries, 0);
  // No memory from 17:00:30 on: a try then, and one every quarter of an hour.
  for (int i = 60; i <= 179; ++i) {
    minute(false);
    const unsigned tries = 1U + (unsigned)(i - 60) / 15U;
    CHECK_NUM(triesNotSent(), tries);
    CHECK_NUM(gDailyReportTries, tries);
    CHECK(gDailyReportGivenUp);
  }
  // Eight tries, the last at 18:45:30. Nothing has moved on, and nothing is written.
  CHECK_NUM(triesNotSent(), 8);
  CHECK_NUM(gDailyReportGivenUpMillis, 165 * kMin);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gSchedules, 1);
  CHECK(gNextDailyReportEpoch == 1796403600.0);
  CHECK(gSolarOnlyLastReportEpoch == 0.0);
  CHECK_NUM(gWrites, 0);
  CHECK_NUM(logsSaying(kNotSentLog), 1);
  CHECK_NUM(logsSaying(kGivenUpLog), 0);
  CHECK_NUM(givenUpPrints(), 0);
  minute(false);  // 19:00:30: the ninth try, two hours after the first, and the last
  CHECK_NUM(triesNotSent(), 9);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gDailyReportTries, 0);
  CHECK_NUM(logsSaying(kGivenUpLog), 1);
  CHECK_NUM(givenUpPrints(), 1);
  CHECK_NUM(logsSaying(kNotSentLog), 1);
  CHECK_NUM(gSerialLogs.size(), 2);  // the serial log has the first try and the last, and no line between
  CHECK_NUM(gNotes.size(), 0);
  // All goes on as after a report: tomorrow's is scheduled, and the last one counts as of now.
  CHECK_NUM(gSchedules, 2);
  CHECK(gNextDailyReportEpoch == 1796403600.0 + 86400.0);
  CHECK(gSolarOnlyLastReportEpoch == gNow);
  CHECK_NUM(gSolarStateSaves, 0);
  // But nothing of the day has started over, the panel's day runs on, and nothing is written.
  CHECK_NUM(gWrites, 0);
  CHECK_NUM(gCurrentLoopI2cErrors, 7);
  CHECK_NUM(sErrCount, 2);
  CHECK_NUM(gModbusResets, 0);
  CHECK(gBatteryData.voltageMin == 12.1f);
  CHECK(gSolarManager._data.dailyStatsSeeded);
  CHECK_NUM(gPanelWatch.today().seenSec, 179 * 60);
  CHECK(!gPanelDayHeldOver);
  CHECK(!gPanelDayReportPassed);
  // No try after that, with memory or without ...
  for (int i = 181; i <= 300; ++i) {
    minute(i % 2 == 0);
  }
  CHECK_NUM(triesNotSent(), 9);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gSchedules, 2);
  CHECK_NUM(gWrites, 0);
  CHECK_NUM(gSerialLogs.size(), 2);
  // ... until the next day's report, which has the panel's two days as one and the counts of both.
  gNow = 1796403600.0 + 86400.0 - 30.0;
  minute(true);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].file, DAILY_FILE);
    CHECK(gNotes[0].json.find("\"t\":1796490000,\"p\":0,") != std::string::npos);
    CHECK(gNotes[0].json.find("\"merr\":2,\"merrTo\":2,") != std::string::npos);
    CHECK(gNotes[0].json.find("\"panel\":{\"seen\":300,\"sun\":300,") != std::string::npos);
    CHECK(gNotes[0].json.find("\"alarms\":[{\"k\":1,\"hi\":true,\"lo\":false}],\"sensors\":[{\"n\":\"Tank 1\",") != std::string::npos);
  }
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gSchedules, 3);
  CHECK(gNextDailyReportEpoch == 1796403600.0 + 2.0 * 86400.0);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK(gPanelDayReportPassed);
  CHECK_NUM(gWrites, 1);
  CHECK_NUM(gCurrentLoopI2cErrors, 0);
  CHECK_NUM(gModbusResets, 1);
  // The day after, the same shortage: a run of tries of its own, nine again.
  gNow = 1796403600.0 + 2.0 * 86400.0 - 30.0;
  for (int i = 0; i < 120; ++i) {
    minute(false);
    CHECK(gDailyReportGivenUp);
  }
  CHECK_NUM(triesNotSent(), 9 + 8);
  CHECK_NUM(logsSaying(kNotSentLog), 2);
  CHECK_NUM(logsSaying(kGivenUpLog), 1);
  minute(false);
  CHECK_NUM(triesNotSent(), 9 + 9);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(logsSaying(kGivenUpLog), 2);
  CHECK_NUM(gSchedules, 4);
  CHECK(gNextDailyReportEpoch == 1796403600.0 + 3.0 * 86400.0);
  CHECK_NUM(gNotes.size(), 1);

  // The last try goes out: two hours late, and past the end of the UTC day. The next report
  // is at its own time, 22 hours on. (16:00 UTC is 1796400000; the report is due at 23:00.)
  wipeFlash();
  start(1, true);
  gConfig.reportHour = 23;
  gConfig.reportMinute = 0;
  gNow = 1796425200.0 - 90.0;
  scheduleNextDailyReport();
  CHECK(gNextDailyReportEpoch == 1796425200.0);
  gMinuteMs = 0;
  minute(true);  // 22:59:30
  CHECK_NUM(triesNotSent(), 0);
  for (int i = 0; i < 120; ++i) {
    minute(false);  // 23:00:30 to 00:59:30: eight tries
  }
  CHECK_NUM(triesNotSent(), 8);
  CHECK(gDailyReportGivenUp);
  CHECK_NUM(gDailyReportTries, 8);
  CHECK_NUM(gNotes.size(), 0);
  minute(true);  // 01:00:30: the ninth, with memory
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gDailyReportTries, 0);
  CHECK_NUM(triesNotSent(), 8);
  CHECK_NUM(logsSaying(kGivenUpLog), 0);
  CHECK_NUM(givenUpPrints(), 0);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"t\":1796432400,\"p\":0,") != std::string::npos);
    CHECK(gNotes[0].json.find("\"panel\":{\"seen\":121,\"sun\":121,") != std::string::npos);
  }
  CHECK_NUM(gSchedules, 2);
  CHECK(gNextDailyReportEpoch == 1796425200.0 + 86400.0);
  CHECK(gSolarOnlyLastReportEpoch == gNow);
  CHECK_NUM(gWrites, 1);
  for (int i = 0; i < 40; ++i) {
    minute(i % 2 == 0);
  }
  CHECK_NUM(gNotes.size(), 1);
  CHECK_NUM(triesNotSent(), 8);
  // The next day's report meets the same shortage: nine tries again, and not the one that the
  // run before had left.
  gNow = 1796425200.0 + 86400.0 - 30.0;
  for (int i = 0; i < 120; ++i) {
    minute(false);
    CHECK(gDailyReportGivenUp);
  }
  CHECK_NUM(triesNotSent(), 8 + 8);
  minute(false);
  CHECK_NUM(triesNotSent(), 8 + 9);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(logsSaying(kGivenUpLog), 1);
  CHECK_NUM(gNotes.size(), 1);

  // In the solar-only mode, whose reports come when they can, the tries go on: 300 of them here,
  // more than their count holds, which stays at its highest.
  wipeFlash();
  start(0, false);
  gSolarOnly = true;
  gSolarOnlyStartupComplete = true;
  gConfig.solarOnlyConfig.opportunisticReportHours = 20;
  poll(kMin, kSunB, kSunP, kSunA);
  poll(2 * kMin, kSunB, kSunP, kSunA);
  gMillis = 3 * kMin;
  heapLeft(0);
  reportPass(true);
  for (int i = 2; i <= 300; ++i) {
    gMillis += DAILY_REPORT_RETRY_MS;
    reportPass(false);
    CHECK(gDailyReportGivenUp);
    CHECK_NUM(gDailyReportTries, i < 255 ? i : 255);
  }
  heapLeft(-1);
  CHECK_NUM(triesNotSent(), 300);
  CHECK_NUM(logsSaying(kNotSentLog), 1);
  CHECK_NUM(logsSaying(kGivenUpLog), 0);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gSchedules, 0);
  CHECK_NUM(gSolarStateSaves, 0);
  CHECK_NUM(gWrites, 0);
  // The mode ends while the report is still not sent (the battery is back): the next try that
  // finds no memory is the last, as more than nine were made.
  gSolarOnly = false;
  gMillis += DAILY_REPORT_RETRY_MS;
  heapLeft(0);
  reportPass(false);
  heapLeft(-1);
  CHECK_NUM(triesNotSent(), 301);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gDailyReportTries, 0);
  CHECK_NUM(logsSaying(kGivenUpLog), 1);
  CHECK_NUM(gSchedules, 1);
  CHECK_NUM(gSolarStateSaves, 0);
  CHECK_NUM(gNotes.size(), 0);
  // The same mode, and a try that goes out after twelve that did not.
  wipeFlash();
  start(0, false);
  gSolarOnly = true;
  gSolarOnlyStartupComplete = true;
  gConfig.solarOnlyConfig.opportunisticReportHours = 20;
  poll(kMin, kSunB, kSunP, kSunA);
  poll(2 * kMin, kSunB, kSunP, kSunA);
  gMillis = 3 * kMin;
  heapLeft(0);
  reportPass(true);
  for (int i = 2; i <= 12; ++i) {
    gMillis += DAILY_REPORT_RETRY_MS;
    reportPass(false);
  }
  heapLeft(-1);
  CHECK_NUM(triesNotSent(), 12);
  CHECK(gDailyReportGivenUp);
  gMillis += DAILY_REPORT_RETRY_MS;
  reportPass(false);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gDailyReportTries, 0);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"panel\":{\"seen\":1,\"sun\":1,") != std::string::npos);
  }
  CHECK_NUM(logsSaying(kGivenUpLog), 0);
  CHECK_NUM(gSolarStateSaves, 1);
  CHECK_NUM(gSchedules, 1);

  // A client that never had the time: nine tries from its 24 hours on, and then nothing until
  // 24 hours after the first of them.
  wipeFlash();
  start(1, true);
  gNow = 0.0;
  gNextDailyReportEpoch = 0.0;
  lastFallbackReportMillis = 0;
  const unsigned long kDay = 24UL * 60UL * kMin;
  heapLeft(0);
  for (unsigned long i = 0; i <= 7; ++i) {
    gMillis = kDay + i * DAILY_REPORT_RETRY_MS;
    duePass();
    CHECK(gDailyReportGivenUp);
  }
  CHECK_NUM(triesNotSent(), 8);
  gMillis = kDay + 8 * DAILY_REPORT_RETRY_MS;
  duePass();
  heapLeft(-1);
  CHECK_NUM(triesNotSent(), 9);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(logsSaying(kGivenUpLog), 1);
  CHECK_NUM(gSchedules, 1);
  CHECK(gNextDailyReportEpoch == 0.0);
  CHECK_NUM(lastFallbackReportMillis, kDay);
  for (unsigned long later = 9 * DAILY_REPORT_RETRY_MS; later < kDay; later += DAILY_REPORT_RETRY_MS) {
    gMillis = kDay + later;
    duePass();
  }
  gMillis = 2 * kDay - 1;
  duePass();
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(triesNotSent(), 9);
  gMillis = 2 * kDay;
  duePass();
  CHECK_NUM(gNotes.size(), 1);
  CHECK_NUM(lastFallbackReportMillis, 2 * kDay);
  CHECK_NUM(gSchedules, 2);

  // A restart between two tries. The mark is not kept: the next report is the one that the
  // schedule gives at the start, tomorrow's. It has the panel's day as the flash copy had it
  // and what came after the restart, as one day.
  wipeFlash();
  start(1, true);
  gConfig.reportHour = 17;
  gConfig.reportMinute = 0;
  scheduleNextDailyReport();
  gMinuteMs = 0;
  for (int i = 1; i <= 59; ++i) {
    minute(true);
  }
  minute(false);  // 17:00:30: not sent
  CHECK(gDailyReportGivenUp);
  for (int i = 0; i < 5; ++i) {
    minute(true);
  }
  CHECK_NUM(gPanelWatch.today().seenSec, 64 * 60);
  CHECK(savePanelDay());  // (the copy as it is now: a restart finds the one last written, up to 6 hours old)
  {
    const double nowWas = gNow;
    start(1, true);  // the restart: nothing but the flash is kept
    gNow = nowWas;
  }
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gDailyReportTries, 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 64 * 60);
  gConfig.reportHour = 17;
  gConfig.reportMinute = 0;
  scheduleNextDailyReport();  // as setup() does
  CHECK(gNextDailyReportEpoch == 1796403600.0 + 86400.0);
  gMinuteMs = 0;
  for (int i = 0; i < 180; ++i) {
    minute(true);
  }
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(triesNotSent(), 0);
  gNow = 1796403600.0 + 86400.0 - 30.0;
  minute(true);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"panel\":{\"seen\":244,\"sun\":244,") != std::string::npos);
  }

  // A report that was not sent, and then a config update that leaves nothing to report (no
  // monitor is in the report, and the solar block is taken out of it). The next try finds
  // nothing to send: the mark is taken back, and the tries end. (In the solar-only mode, where
  // no count ends them.)
  wipeFlash();
  start(0, false);
  gSolarOnly = true;
  gSolarOnlyStartupComplete = true;
  poll(kMin, kSunB, kSunP, kSunA);
  poll(2 * kMin, kSunB, kSunP, kSunA);
  gMillis = 3 * kMin;
  heapLeft(0);
  reportPass(true);
  heapLeft(-1);
  CHECK(gDailyReportGivenUp);
  CHECK_NUM(gDailyReportTries, 1);
  gConfig.solarCharger.includeInDailyReport = false;
  gMillis += DAILY_REPORT_RETRY_MS;
  reportPass(false);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gDailyReportTries, 0);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(triesNotSent(), 1);
  CHECK_NUM(gSchedules, 1);
  CHECK_NUM(gSolarStateSaves, 1);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);  // the panel's day ends unsent, as with any report that has no solar block
  CHECK_NUM(gWrites, 1);
  for (int i = 0; i < 8; ++i) {
    gMillis += DAILY_REPORT_RETRY_MS;
    reportPass(false);
  }
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gSchedules, 1);
  CHECK_NUM(gSolarStateSaves, 1);
  CHECK_NUM(gWrites, 1);
  CHECK_NUM(gNotes.size(), 0);
}

// A client with a solar charger and no monitors is configured (Copilot's twenty-third review).
// Every client without monitors was taken for one that awaits its configuration: a charger-only
// client, which PR 340 made a configuration of its own (its daily report carries the solar block,
// and it raises the panel's alarms), registered itself at its start and every 6 hours, asked for
// inbound notes every minute in every power state, and had its Notecard look for them every 5
// minutes instead of every hour. Run on the sketch's own code (daily_extract.py):
// awaitingConfiguration(), setup()'s note at the start, loop()'s sample block and its interval for
// inbound notes, the Notecard's hub settings and the end of a service window, which go by the
// Notecard's intervals of the power state (notecardInboundMinutes(), notecardOutboundMinutes()).
static void testChargerOnlyIsConfigured() {
  struct Kind {
    const char *name;
    uint8_t monitors;
    bool charger;
    bool awaiting;
  };
  const Kind kinds[] = {{"nothing configured", 0, false, true},
                        {"a charger and no monitors", 0, true, false},
                        {"a monitor", 1, false, false},
                        {"a monitor and a charger", 1, true, false}};
  const ClientConfig saved = gConfig;
  for (const Kind &k : kinds) {
    gConfig.monitorCount = k.monitors;
    gConfig.solarCharger.enabled = k.charger;
    CHECK(awaitingConfiguration() == k.awaiting);
    // The interval for inbound notes: a minute in every power state while the client awaits its
    // configuration; else an hour on solar power and 10 minutes on the grid, in ECO and LOW_POWER
    // too (the polls read the Notecard, which costs no radio time: those states space out the
    // Notecard's own check-ins instead, below).
    const PowerState states[] = {POWER_STATE_NORMAL, POWER_STATE_ECO, POWER_STATE_LOW_POWER};
    for (int solar = 0; solar < 2; ++solar) {
      gConfig.solarPowered = solar == 1;
      for (int i = 0; i < 3; ++i) {
        gPowerState = states[i];
        const unsigned long want = k.awaiting ? 60000UL : (solar == 1 ? 3600000UL : 600000UL);
        CHECK_NUM(inboundIntervalPass(), want);
      }
    }
    gPowerState = POWER_STATE_NORMAL;
    // The note at the start: a registration only while the client awaits its configuration, and
    // a sample where there are monitors.
    gRegistrations.clear();
    gSamples = 0;
    gSolarOnly = false;
    bootPass();
    CHECK_NUM(gRegistrations.size(), k.awaiting ? 1 : 0);
    if (k.awaiting && gRegistrations.size() == 1) {
      CHECK_TEXT(gRegistrations[0], "boot");
    }
    CHECK_NUM(gSamples, k.monitors > 0 ? 1 : 0);
    // 13 hours of passes a minute apart, with a sample due every 30 minutes: the monitors are
    // sampled where there are any, a client that awaits its configuration says so every 6 hours,
    // and a charger-only client does neither.
    gConfig.sampleSeconds = 1800;
    gLastTelemetryMillis = 0;
    gLastHeartbeatMillis = 0;
    gRegistrations.clear();
    gSamples = 0;
    for (unsigned long now = 60000UL; now <= 13 * 3600000UL; now += 60000UL) {
      samplePass(now);
    }
    CHECK_NUM(gRegistrations.size(), k.awaiting ? 2 : 0);
    for (const std::string &reason : gRegistrations) {
      CHECK_TEXT(reason, "heartbeat");
    }
    CHECK_NUM(gSamples, k.monitors > 0 ? 26 : 0);
    // The Notecard's hub settings on solar power: periodic, with inbound notes looked for every 5
    // minutes while the client awaits its configuration, in every power state; once it has one,
    // every hour, with the notes sent without a sync of their own going every 6 hours, and in ECO,
    // LOW_POWER and CRITICAL_HIBERNATE 4 and 2 times, then 12 and 4 times as far apart; then the
    // requests for the location, the motion and the power-loss alert, as always. The intervals set
    // are kept as what the Notecard has (for followPowerStateWithNotecard()).
    const PowerState all[] = {POWER_STATE_NORMAL, POWER_STATE_ECO, POWER_STATE_LOW_POWER,
                              POWER_STATE_CRITICAL_HIBERNATE};
    const char *const intervals[] = {"outbound=360;inbound=60;", "outbound=720;inbound=240;",
                                     "outbound=1440;inbound=720;", "outbound=1440;inbound=720;"};
    const int inbounds[] = {60, 240, 720, 720};
    const int outbounds[] = {360, 720, 1440, 1440};
    for (int i = 0; i < 4; ++i) {
      gPowerState = all[i];
      const std::string want = k.awaiting ? "outbound=360;inbound=5;" : intervals[i];
      gConfig.solarPowered = true;
      snprintf(gConfig.productUid, sizeof(gConfig.productUid), "com.example.tank");
      gConfig.clientFleet[0] = '\0';
      gNoRequestMemory = false;
      gRequestFails = false;
      gRequests.clear();
      gNotecardInboundMinutes = 0;
      gNotecardOutboundMinutes = 0;
      configureNotecardHubMode(true);
      gRequestsExpected += 4;
      CHECK_NUM(gRequests.size(), 4);
      if (gRequests.size() == 4) {
        CHECK_TEXT(gRequests[0].name, "hub.set");
        CHECK_TEXT(gRequests[0].fields, "product=com.example.tank;mode=periodic;" + want);
        CHECK_TEXT(gRequests[1].name, "card.location.mode");
        CHECK_TEXT(gRequests[2].name, "card.motion.sync");
        CHECK_TEXT(gRequests[3].name, "card.voltage");
      }
      CHECK_NUM(gNotecardInboundMinutes, k.awaiting ? 5 : inbounds[i]);
      CHECK_NUM(gNotecardOutboundMinutes, k.awaiting ? 360 : outbounds[i]);
      // ... and the end of a service window puts the same intervals back.
      gServiceWindowActive = true;
      gServiceWindowUntil = 5000;
      gNotecardAvailable = true;
      gRequests.clear();
      gNotecardInboundMinutes = 0;
      gNotecardOutboundMinutes = 0;
      checkServiceWindowExpiry(5000);
      gRequestsExpected += 1;
      CHECK(!gServiceWindowActive);
      CHECK_NUM(gRequests.size(), 1);
      if (gRequests.size() == 1) {
        CHECK_TEXT(gRequests[0].name, "hub.set");
        CHECK_TEXT(gRequests[0].fields, "mode=periodic;" + want);
      }
      CHECK_NUM(gNotecardInboundMinutes, k.awaiting ? 5 : inbounds[i]);
      CHECK_NUM(gNotecardOutboundMinutes, k.awaiting ? 360 : outbounds[i]);
      // A request that fails at the end of the window leaves the intervals not known (0).
      gServiceWindowActive = true;
      gRequests.clear();
      gRequestFails = true;
      checkServiceWindowExpiry(5000);
      gRequestsExpected += 1;
      gRequestFails = false;
      CHECK(!gServiceWindowActive);
      CHECK_NUM(gRequests.size(), 1);
      CHECK_NUM(gNotecardInboundMinutes, 0);
      CHECK_NUM(gNotecardOutboundMinutes, 0);
    }
    // On the grid: continuous, and no intervals are kept.
    gPowerState = POWER_STATE_ECO;
    gConfig.solarPowered = false;
    gRequests.clear();
    gNotecardInboundMinutes = 240;
    gNotecardOutboundMinutes = 720;
    configureNotecardHubMode(true);
    gRequestsExpected += 4;
    CHECK_NUM(gRequests.size(), 4);
    if (gRequests.size() == 4) {
      CHECK_TEXT(gRequests[0].fields, "product=com.example.tank;mode=continuous;");
    }
    CHECK_NUM(gNotecardInboundMinutes, 0);
    CHECK_NUM(gNotecardOutboundMinutes, 0);
    gPowerState = POWER_STATE_NORMAL;
  }
  gConfig = saved;
  gPowerState = POWER_STATE_NORMAL;
  gRequests.clear();
  gRegistrations.clear();
  gSerial.clear();
  gSerialLogs.clear();
}

// The configuration is looked for in every power state, CRITICAL_HIBERNATE too; the server's other
// notes are left where they are there, as the client reads no sensor and switches no relay. Up to
// v2.6.0 a client in CRITICAL_HIBERNATE looked for nothing: one that slept by a wrong power
// setting could not be given the right one. Run on loop()'s own lines (daily_extract.py).
static void testInboundPollsByPowerState() {
  const ClientConfig saved = gConfig;
  const PowerState all[] = {POWER_STATE_NORMAL, POWER_STATE_ECO, POWER_STATE_LOW_POWER,
                            POWER_STATE_CRITICAL_HIBERNATE};
  // A configured client on the grid and on solar power, and one that awaits its configuration.
  const struct {
    uint8_t monitors;
    bool solar;
    unsigned long intervalMs;
  } kinds[] = {{1, false, 600000UL}, {1, true, 3600000UL}, {0, false, 60000UL}, {0, true, 60000UL}};
  for (const auto &kind : kinds) {
    gConfig.monitorCount = kind.monitors;
    gConfig.solarCharger.enabled = false;
    gConfig.solarPowered = kind.solar;
    for (PowerState state : all) {
      gPowerState = state;
      gLastConfigCheckMillis = gLastRelayCheckMillis = gLastSerialRequestCheckMillis = 0;
      gLastLocationRequestCheckMillis = gLastTelemetryRequestCheckMillis = 0;
      gConfigPolls = gRelayPolls = gSerialPolls = gLocationPolls = gSyncPolls = gTelemetryPolls = 0;
      // A day of passes five minutes apart, which is how long CRITICAL_HIBERNATE sleeps.
      const unsigned long passMs = 300000UL;
      int passes = 0;
      for (unsigned long now = passMs; now <= 24 * 3600000UL; now += passMs) {
        inboundPollsPass(now);
        ++passes;
      }
      CHECK_NUM(passes, 288);
      const int want = kind.intervalMs <= passMs ? passes : (int)(24 * 3600000UL / kind.intervalMs);
      const bool asleep = state == POWER_STATE_CRITICAL_HIBERNATE;
      CHECK_NUM(gConfigPolls, want);
      CHECK_NUM(gRelayPolls, asleep ? 0 : want);
      CHECK_NUM(gSerialPolls, asleep ? 0 : want);
      CHECK_NUM(gLocationPolls, asleep ? 0 : want);
      CHECK_NUM(gTelemetryPolls, asleep ? 0 : want);
      CHECK_NUM(gSyncPolls, asleep ? 0 : want);  // in the pass of the look for the configuration
      CHECK_NUM(gLastConfigCheckMillis, want == passes ? 24 * 3600000UL : (unsigned long)want * kind.intervalMs);
    }
  }
  gConfig = saved;
  gPowerState = POWER_STATE_NORMAL;
}

// The hub settings asked for from loop() (Copilot's twenty-seventh review): a config update that
// turns the solar charger alone on or off on a client without monitors asks for them again while
// the watchdog runs, as do one that changes the hardware and a Notecard that answers again
// (checkNotecardHealth()). The Notecard library waits up to 30 seconds a try for the answer to
// each of the four requests: the watchdog is kicked before each and after the last, so that the
// update is saved and its note deleted before 30 seconds run out. setup() calls
// initializeNotecard() before it starts the watchdog, and that call kicks nothing
// (daily_extract.py checks which call passes which).
static void testHubSettingsKickTheWatchdog() {
  const ClientConfig saved = gConfig;
  gConfig.monitorCount = 0;
  gConfig.solarCharger.enabled = true;
  snprintf(gConfig.productUid, sizeof(gConfig.productUid), "com.example.tank");
  gNoRequestMemory = false;
  gRequestFails = false;
  // On solar power and on the grid.
  for (int solar = 0; solar < 2; ++solar) {
    gConfig.solarPowered = solar == 1;
    gCardTrace.clear();
    configureNotecardHubMode(true);
    gRequestsExpected += 4;
    CHECK_TEXT(gCardTrace, "kick hub.set kick card.location.mode kick card.motion.sync kick card.voltage kick ");
    gCardTrace.clear();
    configureNotecardHubMode(false);
    gRequestsExpected += 4;
    CHECK_TEXT(gCardTrace, "hub.set card.location.mode card.motion.sync card.voltage ");
  }
  gConfig = saved;
  gRequests.clear();
  gCardTrace.clear();
}

int main() {
  const char *const tmp = getenv("TMPDIR");
  snprintf(gDir, sizeof(gDir), "%s/paneldailyXXXXXX", (tmp != nullptr && tmp[0] != '\0') ? tmp : "/tmp");
  if (mkdtemp(gDir) == nullptr) {
    printf("no folder for the flash\n");
    return 2;
  }
  // As the sketch starts, no daily report is waiting for another try and no day is held over.
  // (start() sets these for the cases below, so the sketch's own first values are looked at here.)
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gDailyReportGivenUpMillis, 0);
  CHECK(!gPanelDayHeldOver);
  CHECK_NUM(DAILY_REPORT_RETRY_MS, 900000UL);
  CHECK_NUM(gDailyReportTries, 0);
  // Nine tries a quarter of an hour apart: the last is two hours after the first.
  CHECK_NUM(DAILY_REPORT_TRIES, 9);
  CHECK_NUM((DAILY_REPORT_TRIES - 1) * DAILY_REPORT_RETRY_MS, 7200000UL);
  // ... and the battery's day has begun with the start: every reading is one of it.
  CHECK(!gBatteryDayFresh);
  CHECK_NUM(gBatteryDayMpptRead, 0);
  CHECK_NUM(gBatteryDayVinRead, 0);
  CHECK_NUM(gVinReadCount, 0);
  testNoMonitors();
  testMonitorsNotDaily();
  testOneMonitor();
  testUseInTheReport();
  testDarkNoMonitors();
  testNoSolarBlock();
  testNothingOfTheDay();
  testManyMonitors();
  testLinkInTheReport();
  testMonitorsWithoutSolarBlock();
  testLibraryDownAndTheFlashCopy();
  testDayRangeStartsOver();
  testBatteryDayAfterReport();
  testFirstPartWithoutMemory();
  testProfileOfADayHeldOver();
  testProfileAtTheReportsTime();
  testSyncWhenTheLastIsLeftOut();
  testSyncWhenAPartIsNotSent();
  testEntryWithoutASlot();
  testLargestEntryFits();
  testLargestFirstPartFits();
  testChargerInTheReport();
  testNoSolarBlockAsksNoUid();
  testReportSaysItsRun();
  testChargerDayWholeOrNotAtAll();
  testChargerDayNotCarriedSaysNothingOfLoad();
  testReportTriedAgain();
  testReportGivenUpForTheDay();
  testChargerOnlyIsConfigured();
  testInboundPollsByPowerState();
  testHubSettingsKickTheWatchdog();
  // Every request that went to the Notecard in any case above was one that a check expected.
  CHECK_NUM(gRequestsEver, gRequestsExpected);
  CHECK(gRequestsEver > 0);
  wipeFlash();
  rmdir(gDir);
  printf("panel daily harness: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
