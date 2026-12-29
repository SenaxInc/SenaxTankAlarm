// The client sketch's panel code, lifted out of the sketch (extract.py) and run on a PC against
// stand-ins for the rest of the sketch: made-up solar polls go in, and the alarm notes, the daily
// report's block and the flash copy come out. What it covers is listed at main().
//
//   make -C tests/host/panel_client test ARDUINOJSON_DIR=/path/to/ArduinoJson/src
//
// Not covered: the wrap of millis() in the 6-hourly save (unsigned long has 64 bits on a PC, 32 on
// the Opta; the watch's own wrap is in tests/host/panel_day, the tries that failed across one,
// which the sketch tells the watch of, in testFailedPollsAcrossTheClockWrap(), and the clock's,
// whose time goes into the alarm notes, in testClockPastTheWrap()), and anything that needs the
// SunSaver, the Notecard or the Opta's flash.
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <ArduinoJson.h>
#include "failing_alloc.h"
// The documents of the lifted code take their memory from gAlloc.
#define JsonDocument TestJsonDocument
#include <TankAlarm_PanelDay.h>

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
// Stand-ins for Arduino and for the rest of the sketch
// ---------------------------------------------------------------------------------------------
#define F(x) x
static std::string gSerial;
struct SerialStub {
  void print(const char *s) { gSerial += s; }
  void print(unsigned long v) { gSerial += std::to_string(v); }
  void print(unsigned v) { gSerial += std::to_string(v); }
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
static double gNow = 0.0;
// The clock stands still at gNow, as the tests from before the half hours have it, or runs on
// with millis() from gNow at gClockAtMillis (runClock()). 0.0: not set.
static bool gClockRuns = false;
static unsigned long gClockAtMillis = 0;
static double currentEpoch() {
  if (!gClockRuns || gNow <= 0.0) {
    return gNow;
  }
  return gNow + (double)(unsigned long)(gMillis - gClockAtMillis) / 1000.0;
}

static std::vector<std::string> gSerialLogs;
static void addSerialLog(const char *message) { gSerialLogs.push_back(message); }

// As TankAlarm_Utils.h has it.
static float roundTo(float val, int decimals) {
  float multiplier = pow(10, decimals);
  return round(val * multiplier) / multiplier;
}

enum PowerState : uint8_t {
  POWER_STATE_NORMAL = 0,
  POWER_STATE_ECO = 1,
  POWER_STATE_LOW_POWER = 2,
  POWER_STATE_CRITICAL_HIBERNATE = 3
};
static PowerState gPowerState = POWER_STATE_NORMAL;

// The fields of SolarData and SolarConfig (TankAlarm_Solar.h) that the panel code reads, and
// those that the solar reader's block writes (readerTakes(), lifted from TankAlarm_Solar.cpp),
// with their types (extract.py looks for each in the header).
struct SolarData {
  float batteryVoltage;
  float arrayVoltage;
  float chargeCurrent;
  float loadCurrent;
  uint32_t lastReadMillis;
  bool arrayVoltageRead;
  bool chargeCurrentRead;
  bool loadCurrentRead;
  bool lastPollOk;
  uint8_t systemNominalV;
};
// What the reader's block notes beside the data.
static bool sSolarLastReadImplausible = false;
// What enableDfuMode() did, in order (testFirmwareUpdate()): c the configuration was saved, p
// the writer of the panel's flash copy was called, e the solar reader was stopped, u the update
// was staged, o its failure was reported, b the solar reader was begun again.
static std::string gDfuOrder;
// Every field of the header's, in its order (extract.py compares).
struct SolarConfig {
  bool enabled;
  uint8_t modbusSlaveId;
  uint16_t modbusBaudRate;
  uint16_t modbusTimeoutMs;
  uint16_t pollIntervalSec;
  float batteryLowVoltage;
  float batteryCriticalVoltage;
  float batteryHighVoltage;
  bool alertOnLowBattery;
  bool alertOnFault;
  bool alertOnCommFailure;
  bool includeInDailyReport;
};
// What a read of the charger gives (SolarManager::readRegisters()), which the tests say: the
// next one that a poll makes (gNextRead), and the one that the reader makes as it starts
// (gBeginRead, which fails unless a test says otherwise, so that a start is what it was before
// the watch was given that reading).
struct Read {
  bool ok;               // it succeeds (by its registers, the reader's own code can still reject it)
  bool byRegisters;      // given as the charger's four registers, or as the values below
  uint16_t regs[4];
  float batteryV, panelV, chargeA;
  bool arrayRead, chargeRead;
  float loadA;    // the current out of the charger's LOAD output ...
  bool loadRead;  // ... which a read by values takes only when this says so (goodRead() does not)
  unsigned long takesMs;  // how long it holds the loop: a read that fails waits for its timeouts
};
static Read gNextRead;
static Read gBeginRead;
struct SolarManagerStub {
  SolarData data;
  SolarConfig config;  // the reader's own, as begin() or setConfig() left it
  bool on;             // begun and not ended
  bool beginFails;     // the Modbus library does not start: begin() fails
  int begins;          // calls of begin() for a charger that is switched on
  int forced;          // calls of forcePollSoon()
  uint32_t lastPollMillis;  // as SolarManager::_lastPollMillis (32 bits, as on the Opta)
  bool pollDue;        // the pass that is run now has a poll in it: the tests say when the polls come ...
  bool byInterval;     // ... or the reader does, by its interval, as SolarManager::poll() has it
  int reads;           // reads of the charger so far, by begin() and by poll()
  // As SolarManager::readRegisters(): the data, the time and the mark of a read that succeeded,
  // and the mark alone of one that failed (extract.py looks at the reader for that).
  bool read(const Read &r);
  // As SolarManager::poll(): none while the charger is not polled, none before it is due; the
  // interval counts from the pass's time, and the read is made whether or not it succeeds.
  bool poll(unsigned long nowMillis);
  const SolarData &getData() const { return data; }
  // As SolarManager::isEnabled(): switched on in the configuration, and begun. (By the client's
  // configuration: the tests switch that off, where the sketch also ends the reader, or leave
  // it on and clear `on` for a library that did not start. The config update's block, run
  // whole, does as the sketch does, and the two then agree as they do on the client.)
  bool isEnabled() const;
  void end() {
    on = false;
    gDfuOrder += 'e';
  }
  // As SolarManager::begin(): nothing to begin for a charger that is switched off, and the
  // configuration is taken before the library is started (extract.py looks at both).
  bool begin(const SolarConfig &c) {
    gDfuOrder += 'b';
    if (!c.enabled) {
      on = false;
      return true;
    }
    ++begins;
    config = c;
    on = !beginFails;
    if (on) {
      read(gBeginRead);  // the reader's first reading, once its library has started
    }
    return on;
  }
  void setConfig(const SolarConfig &c) { config = c; }
  const SolarConfig &getConfig() const { return config; }
  void forcePollSoon() {
    ++forced;
    lastPollMillis = 0;
  }
};
static SolarManagerStub gSolarManager;
// The watch of the charger's other registers, the rounds in which they are read and the reader of the
// charger's own log (TankAlarm_ChargerWatch.h, TankAlarm_ChargerLog.h; tests/host/charger_watch runs
// them): here only whether a config update left them as they were, or made new ones
// (testChargerWatchStartsOver()).
namespace charger {
struct Watch {
  int polls = 0;
};
struct Rounds {
  int polls = 0;
};
}  // namespace charger
static charger::Watch gChargerWatch;
static charger::Rounds gChargerRounds;
struct {
  int polls;
  void reset() { polls = 0; }
} static gChargerLog;
// The battery's alarms by the charger's readings, as the sketch keeps them (noteSolarAlert()): the
// kinds that went out in the last hour, and whether a critical battery was told by a text.
static uint16_t gSolarAlarmSent = 0;
static bool gSolarCriticalTold = false;
struct ClientConfig {
  char siteName[32];
  bool solarPowered;
  SolarConfig solarCharger;
};
static ClientConfig gConfig;
bool SolarManagerStub::isEnabled() const { return on && gConfig.solarCharger.enabled; }
static char gDeviceUID[48] = "dev:860000000000001";
#define ALARM_FILE "alarm.qo"

static std::string flash();
struct Note {
  std::string file, json;
  bool sync;
  std::string flashThen;  // the flash copy as it was when the note was made
};
static std::vector<Note> gNotes;
// What the panel's alarm did, in order (testAlarmNoteKicksTheWatchdog()): n a note went to
// publishNote(), k the watchdog was kicked, w the atomic writer was called.
static std::string gAlarmTrace;
static void publishNote(const char *fileName, JsonDocument &doc, bool syncNow) {
  std::string json;
  serializeJson(doc, json);
  gNotes.push_back({fileName, json, syncNow, flash()});
  gAlarmTrace += 'n';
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
static int gWrites = 0;        // calls of the atomic writer
static int gWritesToFail = 0;  // the next so many fail
// LittleFS v1, the Opta's file system, right after a file call that failed (TankAlarm_StoredFile.h):
// it keeps its note of which bytes of the flash its read buffer holds when a read fails, and the
// next call that looks into the folder can then be answered from the buffer's old bytes, from the
// folder as it was one change earlier: a file as it was one save earlier, or not there. That call
// reads the flash anew on its way, and the call after it is answered from the folder as it is.
// Every call that the stand-ins here make fail (an open, a read, a look, a write) marks the next
// call as one right after a failure, and an open to read made as that call is counted
// (gOpensRightAfterAFailure): a loader looks first. With gEarlierFolder set, that next call is
// answered from the folder one change earlier where it asks for the flash copy: the copy is
// gEarlierCopy there ("(none)": not there).
static bool gLastCallFailed = false;
static int gOpensRightAfterAFailure = 0;
static bool gEarlierFolder = false;
static std::string gEarlierCopy = "(none)";
static bool isFlashCopy(const char *path) { return strcmp(path, "/cfg/panel_day.json") == 0; }
static bool tankalarm_posix_write_file_atomic(const char *path, const char *data, size_t len) {
  ++gWrites;
  gDfuOrder += 'p';
  gAlarmTrace += 'w';
  // The library's writer looks at the folder before it changes anything (and asks twice where it
  // acts on the answer), so a write is never answered from an earlier folder.
  gLastCallFailed = false;
  if (gWritesToFail > 0) {
    --gWritesToFail;
    gLastCallFailed = true;
    return false;
  }
  gEarlierCopy = flash();  // the copy as it was one save earlier, from now on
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
// The firmware update (enableDfuMode(), lifted whole). The update itself is a stand-in: it notes
// what the panel's flash copy held and what had been done when it was called, and then fails or
// succeeds as the test asks. (On the Opta a success does not return: the client restarts.)
#define TANKALARM_DFU_MCUBOOT 1
#define DEVICE_ROLE 1
struct TankAlarmDfuStatus {
  uint32_t firmwareLength;
  char version[32];
};
struct Notecard {};
static Notecard notecard;
// What the client keeps of the Notecard's intervals (followPowerStateWithNotecard()): a failed
// staging forgets them.
static int gNotecardInboundMinutes = 0;
static int gNotecardOutboundMinutes = 0;
static bool gDfuUpdateAvailable = false;
static char gDfuVersion[32] = {0};
static bool gDfuInProgress = false;
static bool gConfigDirty = false;
static uint32_t gDfuFirmwareLength = 0;
static TankAlarmDfuStatus gDfuStatus;
static bool gServiceWindowActive = false;  // no service window open (dfuRestoreHubMode(), lifted)
static void persistConfigIfDirty() {
  gConfigDirty = false;
  gDfuOrder += 'c';
}
static void dfuKickWatchdog() { gAlarmTrace += 'k'; }
struct DfuCall {
  std::string flash;  // the panel's flash copy as it was when the update was staged
  int writes;         // calls of the atomic writer until then
  bool inProgress;
  std::string hubMode;
};
static std::vector<DfuCall> gDfuCalls;
static bool gDfuResult = false;  // what the update returns
static bool tankalarm_performMcubootUpdate(Notecard &, const TankAlarmDfuStatus &, const char *hubMode, uint8_t,
                                           void (*)() = nullptr) {
  gDfuOrder += 'u';
  gDfuCalls.push_back({flash(), gWrites, gDfuInProgress, hubMode});
  return gDfuResult;
}
static std::vector<std::string> gOtaReports;
static bool sendOtaReportNote(const char *st, const char *targetV, const char *reason) {
  gDfuOrder += 'o';
  gOtaReports.push_back(std::string(st) + "|" + targetV + "|" + reason);
  return true;
}

static int gOpenFiles = 0;    // files the lifted code has open
static int gOpens = 0;        // calls of fopen()
static int gOpensToFail = 0;  // the next so many fail ...
static int gOpenErrno = EIO;  // ... and leave this in errno (0: fopen() does not say why, errno stays as it was)
static int gReadsToFail = 0;  // the next so many files that open do not read: a read error

static FILE *harnessFopen(const char *path, const char *mode) {
  ++gOpens;
  const bool rightAfterAFailure = gLastCallFailed;
  gLastCallFailed = false;
  if (rightAfterAFailure && strchr(mode, 'r') != nullptr) {
    ++gOpensRightAfterAFailure;
  }
  if (gOpensToFail > 0) {
    --gOpensToFail;
    if (gOpenErrno != 0) {
      errno = gOpenErrno;
    }
    gLastCallFailed = true;
    return nullptr;
  }
  std::string file = hostPath(path);
  if (rightAfterAFailure && gEarlierFolder && isFlashCopy(path)) {
    if (gEarlierCopy == "(none)") {
      errno = ENOENT;
      return nullptr;
    }
    file += ".earlier";  // the bytes the copy's entry in the earlier folder names
    FILE *earlier = fopen(file.c_str(), "wb");
    fwrite(gEarlierCopy.data(), 1, gEarlierCopy.size(), earlier);
    fclose(earlier);
  }
  FILE *fp = fopen(file.c_str(), mode);
  if (fp != nullptr) {
    ++gOpenFiles;
    if (gReadsToFail > 0) {
      --gReadsToFail;
      // What is behind the stream becomes something that is not open for reading.
      const int unreadable = open("/dev/null", O_WRONLY);
      dup2(unreadable, fileno(fp));
      close(unreadable);
      gLastCallFailed = true;  // its read is the next call, and fails
    }
  }
  return fp;
}
static int gStats = 0;       // calls of stat()
static int gStatErrno = -1;  // -1: stat() looks at the folder; otherwise it fails and leaves this in errno (0: errno stays as it was)
static int harnessStat(const char *path, struct stat *st) {
  ++gStats;
  const bool rightAfterAFailure = gLastCallFailed;
  gLastCallFailed = false;
  if (gStatErrno >= 0) {
    if (gStatErrno != 0) {
      errno = gStatErrno;
    }
    gLastCallFailed = true;
    return -1;
  }
  if (rightAfterAFailure && gEarlierFolder && isFlashCopy(path)) {
    if (gEarlierCopy == "(none)") {
      errno = ENOENT;
      return -1;
    }
    memset(st, 0, sizeof(*st));
    st->st_mode = S_IFREG | 0644;
    st->st_size = (off_t)gEarlierCopy.size();
    return 0;
  }
  return stat(hostPath(path).c_str(), st);
}
static int harnessFclose(FILE *fp) {
  --gOpenFiles;
  return fclose(fp);
}

static void delay(unsigned long ms) { (void)ms; }  // TankAlarm_StoredFile.h names it

#define POSIX_FILE_IO_AVAILABLE
#define fopen harnessFopen
#define fclose harnessFclose
#define stat(path, st) harnessStat(path, st)
// The Common library's file helpers, as the sketch has them: loadPanelDay() opens the flash copy
// with tankalarm_posix_fopen_stored() (TankAlarm_StoredFile.h), which looks at the folder with
// tankalarm_posix_path_state() before it opens anything, and opens the copy's .tmp with
// tankalarm_posix_fopen_saved() (TankAlarm_Platform.h, PR 339) when only that is there. They run
// on the stand-ins above. The library's own atomic writer is renamed out of the way: the lifted
// code calls the stand-in above.
// The clock's own stand-ins (testClockPastTheWrap()): extract.py lifts the sketch's clock into this
// namespace, with the Opta's 32-bit "long", where millis() and the Notecard are these. The
// Notecard answers card.time with gAnswer, or not at all, and takes gAnswerTakesMs to do it.
namespace clockcase {
static uint32_t gMs = 0;
static uint32_t millis() { return gMs; }
struct J {
  double time;
  const char *err;
};
static J gAnswer = {0.0, nullptr};
static bool gCardAnswers = true;
static int gAsks = 0;  // card.time requests that went to the Notecard
static uint32_t gAnswerTakesMs = 0;
struct Card {
  J *newRequest(const char *name) {
    static J request;
    return strcmp(name, "card.time") == 0 ? &request : nullptr;
  }
  J *requestAndResponse(J *) {
    ++gAsks;
    gMs += gAnswerTakesMs;
    return gCardAnswers ? &gAnswer : nullptr;
  }
  void deleteResponse(J *) {}
};
static Card notecard;
static const char *JGetString(J *rsp, const char *field) { return strcmp(field, "err") == 0 ? rsp->err : nullptr; }
static double JGetNumber(J *rsp, const char *field) { return strcmp(field, "time") == 0 ? rsp->time : 0.0; }
static uint8_t gNotecardFailureCount = 0;
static unsigned long gLastSuccessfulNotecardComm = 0;
}  // namespace clockcase

#define TANKALARM_POSIX_FILE_IO_AVAILABLE
#define tankalarm_posix_write_file_atomic tankalarm_posix_write_file_atomic_platform
#include <TankAlarm_Platform.h>
#include <TankAlarm_StoredFile.h>
#undef tankalarm_posix_write_file_atomic
// (extract.py gives the functions that compare or subtract times of millis() the Opta's 32-bit
// "long": notePanelPoll(), timeSolarPoll(), panelPollSpacingMs() and notePanelStartRead().)
#include "lifted.inc"
#undef fopen
#undef fclose
#undef stat

bool SolarManagerStub::read(const Read &r) {
  ++reads;
  gMillis += r.takesMs;
  bool ok = r.ok;
  if (ok && r.byRegisters) {
    SolarData next = data;
    ok = readerTakes(r.regs, next);
    if (ok) {
      data = next;
    }
  } else if (ok) {
    data.batteryVoltage = r.batteryV;
    if (r.arrayRead) {
      data.arrayVoltage = r.panelV;
    }
    if (r.chargeRead) {
      data.chargeCurrent = r.chargeA;
    }
    if (r.loadRead) {
      data.loadCurrent = r.loadA;
    }
    data.arrayVoltageRead = r.arrayRead;
    data.chargeCurrentRead = r.chargeRead;
    data.loadCurrentRead = r.loadRead;
  }
  if (ok) {
    data.lastReadMillis = (uint32_t)millis();
    data.lastPollOk = true;
  } else {
    data.lastPollOk = false;
  }
  return ok;
}
bool SolarManagerStub::poll(unsigned long nowMillis) {
  if (!isEnabled()) {
    return false;
  }
  if (byInterval) {
    if ((uint32_t)((uint32_t)nowMillis - lastPollMillis) < (uint32_t)config.pollIntervalSec * 1000UL) {
      return false;
    }
  } else if (!pollDue) {
    return false;
  }
  pollDue = false;
  lastPollMillis = (uint32_t)nowMillis;
  read(gNextRead);
  return true;
}
// A read that succeeds with these values (both of the panel's readings taken), and one that fails.
static Read goodRead(float batteryV, float panelV, float chargeA) {
  Read r;
  memset(&r, 0, sizeof(r));
  r.ok = true;
  r.batteryV = batteryV;
  r.panelV = panelV;
  r.chargeA = chargeA;
  r.arrayRead = true;
  r.chargeRead = true;
  return r;
}
static Read failedRead(unsigned long takesMs = 0) {
  Read r;
  memset(&r, 0, sizeof(r));
  r.takesMs = takesMs;
  return r;
}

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
// those by their text; the half hours have tests of their own (testHalfHours() and after).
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
static std::string flashDay() { return dayOf(flash()); }
static void putFlash(const std::string &text) {
  FILE *fp = fopen(hostPath(kFile).c_str(), "wb");
  fwrite(text.data(), 1, text.size(), fp);
  fclose(fp);
}
// The copy's .tmp, as a write leaves it that stopped before its rename.
static void putTmp(const std::string &text) {
  FILE *fp = fopen((hostPath(kFile) + ".tmp").c_str(), "wb");
  fwrite(text.data(), 1, text.size(), fp);
  fclose(fp);
}
static std::string tmpFlash() {
  FILE *fp = fopen((hostPath(kFile) + ".tmp").c_str(), "rb");
  if (fp == nullptr) {
    return "(none)";
  }
  char buf[4096];
  const size_t len = fread(buf, 1, sizeof(buf) - 1, fp);
  fclose(fp);
  return std::string(buf, len);
}

// A client that has just started: nothing in RAM, the flash as it is. (What the run before it did
// is looked at first: it must have opened nothing to read right after a file call that failed.
// That is a failure, and is not counted as a check at each start: main() counts it once.)
static void start() {
  if (gOpensRightAfterAFailure != 0) {
    ++gFailures;
    printf("FAIL before a start: %d open(s) to read right after a file call that failed\n", gOpensRightAfterAFailure);
  }
  gPanelWatch = panelday::Watch();
  gPanelDaySavedMillis = 0;
  gPanelDayReady = false;
  gPanelDayLoadTries = 0;
  gPanelDayReportPassed = false;
  gPanelDayHeldOver = false;
  gPanelDayCopyDarkSec = 0;
  gSolarTryTimed = false;
  gSolarTryAtMillis = 0;
  for (uint8_t i = 0; i < SOLAR_TRY_GAPS; ++i) {
    gSolarTryGapsMs[i] = 0;
  }
  gPanelReadNoted = false;
  gPanelNotedReadMillis = 0;
  gDailyReportGivenUp = false;
  gDailyReportGivenUpMillis = 0;
  gOpens = 0;
  gOpensToFail = 0;
  gOpenErrno = EIO;
  gReadsToFail = 0;
  gStats = 0;
  gStatErrno = -1;
  gLastCallFailed = false;
  gOpensRightAfterAFailure = 0;
  gEarlierFolder = false;
  gEarlierCopy = "(none)";
  gMillis = 0;
  gNow = 1796400030.5;
  gClockRuns = false;
  gClockAtMillis = 0;
  gNotes.clear();
  gSerial.clear();
  gSerialLogs.clear();
  gPowerState = POWER_STATE_NORMAL;
  gStorage = true;
  gWrites = 0;
  gWritesToFail = 0;
  heapLeft(-1);
  memset(&gConfig, 0, sizeof(gConfig));
  strcpy(gConfig.siteName, "Silas");
  gConfig.solarCharger.enabled = true;
  gConfig.solarCharger.modbusSlaveId = 1;
  gConfig.solarCharger.modbusBaudRate = 9600;
  gConfig.solarCharger.modbusTimeoutMs = 1000;
  gConfig.solarCharger.pollIntervalSec = 60;
  gConfig.solarCharger.batteryLowVoltage = 11.8f;
  gConfig.solarCharger.batteryCriticalVoltage = 11.5f;
  gConfig.solarCharger.batteryHighVoltage = 14.8f;
  gConfig.solarCharger.alertOnLowBattery = true;
  gConfig.solarCharger.alertOnFault = true;
  gConfig.solarCharger.includeInDailyReport = true;
  memset(&gSolarManager.data, 0, sizeof(gSolarManager.data));
  gSolarManager.config = gConfig.solarCharger;
  gSolarManager.on = true;
  gSolarManager.beginFails = false;
  gSolarManager.begins = 0;
  gSolarManager.forced = 0;
  gSolarManager.lastPollMillis = 0;
  gSolarManager.pollDue = false;
  gSolarManager.byInterval = false;
  gSolarManager.reads = 0;
  gNextRead = failedRead();
  gBeginRead = failedRead();
  gDfuUpdateAvailable = false;
  gDfuVersion[0] = '\0';
  gDfuInProgress = false;
  gConfigDirty = false;
  gDfuFirmwareLength = 0;
  memset(&gDfuStatus, 0, sizeof(gDfuStatus));
  gDfuOrder.clear();
  gDfuCalls.clear();
  gDfuResult = false;
  gOtaReports.clear();
  gAlarmTrace.clear();
}

// One pass of loop() at `ms` after the start, with a poll in it: what loop() does before the poll
// in every pass (passBeforePoll(), lifted from it), and then its solar block (solarPass(),
// lifted from it too), in which the reader polls, the try is timed and the poll goes to the
// watch. What the charger answers is `read`. As in loop(), no poll is made while the charger is
// not polled (SolarManager::isEnabled()): the pass then goes by with nothing for the watch.
static void pass(unsigned long ms, const Read &read) {
  gMillis = ms;
  passBeforePoll();
  gNextRead = read;
  gSolarManager.pollDue = true;
  solarPass(ms);
  gSolarManager.pollDue = false;
}
// ... and a pass in which no poll is due.
static void idlePass(unsigned long ms) {
  gMillis = ms;
  passBeforePoll();
  solarPass(ms);
}
// A pass with a solar poll that succeeded and read all of its values.
static void poll(unsigned long ms, float batteryV, float panelV, float chargeA) {
  pass(ms, goodRead(batteryV, panelV, chargeA));
}
// ... and with one that succeeded without one of its readings, or without both: the reader
// leaves what an earlier poll read in its place, and says so.
static void pollWithout(unsigned long ms, float batteryV, bool arrayRead, float panelV, bool chargeRead, float chargeA) {
  Read r = goodRead(batteryV, panelV, chargeA);
  r.arrayRead = arrayRead;
  r.chargeRead = chargeRead;
  pass(ms, r);
}
// ... with the current out of the charger's LOAD output too, or without it: the reader then keeps
// the LOAD current of an earlier poll, and says so (SolarData::loadCurrentRead).
static void pollReads(unsigned long ms, float batteryV, bool arrayRead, float panelV, bool chargeRead, float chargeA,
                      bool loadRead, float loadA) {
  Read r = goodRead(batteryV, panelV, chargeA);
  r.arrayRead = arrayRead;
  r.chargeRead = chargeRead;
  r.loadRead = loadRead;
  r.loadA = loadA;
  pass(ms, r);
}
// A poll that read all of its values, the LOAD current among them.
static void pollLoad(unsigned long ms, float batteryV, float panelV, float chargeA, float loadA) {
  pollReads(ms, batteryV, true, panelV, true, chargeA, true, loadA);
}
// `count` of them, `stepMs` apart, the first at `fromMs`. Returns the time of the last one.
static unsigned long pollsLoad(unsigned long fromMs, unsigned long stepMs, unsigned count, float batteryV, float panelV,
                               float chargeA, float loadA) {
  unsigned long ms = fromMs;
  for (unsigned i = 0; i < count; ++i) {
    ms = fromMs + (unsigned long)i * stepMs;
    pollLoad(ms, batteryV, panelV, chargeA, loadA);
  }
  return ms;
}
// A voltage and a current as the charger's registers hold them, by the reader's own scales.
static uint16_t rawVolts(double volts) { return (uint16_t)lround(volts * SS_SCALE_DIVISOR / SS_SCALE_VOLTAGE_12V); }
static uint16_t rawAmps(double amps) { return (uint16_t)(int16_t)lround(amps * SS_SCALE_DIVISOR / SS_SCALE_CURRENT_12V); }
// A pass with a solar poll that read its four registers as given. What becomes of them is the
// reader's own code (readerTakes()); taking its result up is done as SolarManager::readRegisters()
// does it: the data of a poll that succeeded, with its time, and nothing but the mark of failure
// for one that the reader rejects. True when the poll succeeded.
static bool pollRaw(unsigned long ms, uint16_t batteryRaw, uint16_t arrayRaw, uint16_t chargeRaw, uint16_t loadRaw = 0) {
  Read r;
  memset(&r, 0, sizeof(r));
  r.ok = true;
  r.byRegisters = true;
  r.regs[0] = batteryRaw;
  r.regs[1] = arrayRaw;
  r.regs[2] = chargeRaw;
  r.regs[3] = loadRaw;
  const int readsBefore = gSolarManager.reads;
  pass(ms, r);
  return gSolarManager.reads != readsBefore && gSolarManager.data.lastPollOk;
}
// ... and with one that failed: the readings and the time of the last good read stay. It holds
// the loop for `takesMs`, which is when the try is over.
static void failedPoll(unsigned long ms, unsigned long takesMs = 0) {
  pass(ms, failedRead(takesMs));
}
// `count` polls, `stepMs` apart, the first at `fromMs`. Returns the time of the last one.
static unsigned long polls(unsigned long fromMs, unsigned long stepMs, unsigned count, float batteryV, float panelV,
                           float chargeA) {
  unsigned long ms = fromMs;
  for (unsigned i = 0; i < count; ++i) {
    ms = fromMs + (unsigned long)i * stepMs;
    poll(ms, batteryV, panelV, chargeA);
  }
  return ms;
}
static const float kSunB = 13.2f, kSunP = 18.4f, kSunA = 3.0f;   // a panel in the sun
static const float kDarkB = 12.6f, kDarkP = 0.3f, kDarkA = 0.0f;  // nothing on the panel's input

// The time of a daily report made now, as sendDailyReport() takes it for all of the report
// (its "t"), and gives it to appendPanelDayToDaily().
static uint32_t reportTime() { return noteEpochMinute(currentEpoch()); }

// The first part of a daily report as sendDailyReport() has it when it calls the hook.
static std::string daily(bool withSolar) {
  TestJsonDocument doc;
  doc["c"] = gDeviceUID;
  if (withSolar) {
    doc["solar"]["commOk"] = 1;
  }
  appendPanelDayToDaily(doc, reportTime());
  std::string json;
  serializeJson(doc, json);
  return json;
}

static const unsigned long kMin = 60000UL;
static const unsigned long kHour = 3600000UL;

// The watch as savePanelDay() would write it now.
static std::string watchText() {
  TestJsonDocument doc;
  panelday::writeState(gPanelWatch, doc.to<JsonObject>());
  std::string json;
  serializeJson(doc, json);
  return json;
}
// A firmware update is ready, as the sketch's check for one leaves it. What enableDfuMode() does
// is noted from here on.
static void updateReady() {
  gDfuOrder.clear();
  gDfuUpdateAvailable = true;
  gDfuFirmwareLength = 400000;
  strcpy(gDfuVersion, "1.9.99");
  strcpy(gDfuStatus.version, "1.9.99");
  gDfuStatus.firmwareLength = 400000;
}
// Whether enableDfuMode() did the one thing before the other (each once).
static bool dfuBefore(char first, char second) {
  const size_t i = gDfuOrder.find(first), j = gDfuOrder.find(second);
  return i != std::string::npos && j != std::string::npos && i < j && gDfuOrder.find(first, i + 1) == std::string::npos &&
         gDfuOrder.find(second, j + 1) == std::string::npos;
}

// ---------------------------------------------------------------------------------------------
// The tests
// ---------------------------------------------------------------------------------------------

// A day with sun: no alarm, the day's figures in the daily report, the flash copy after 6 hours.
static void testSunnyDay() {
  start();
  wipeFlash();
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1}}");  // no poll yet: no figures
  // 601 polls a minute apart: the first stands for no time, the others for a minute each.
  poll(kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1}}");  // still nothing covered
  for (unsigned i = 2; i <= 359; ++i) {
    poll(i * kMin, kSunB, kSunP, kSunA);
  }
  CHECK_NUM(gWrites, 0);  // not within the first 6 hours: the flash is written seldom, to spare it
  CHECK_TEXT(flashDay(), "(none)");
  poll(360 * kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 1);  // 6 hours after the start
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":21540,\"sun\":21540,\"vMax\":18.4,\"wMax\":39.6,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");
  polls(361 * kMin, kMin, 241, kSunB, kSunP, kSunA);  // up to 601 minutes after the start
  CHECK_NUM(gPanelWatch.today().seenSec, 36000);
  CHECK_NUM(gPanelWatch.today().sunSec, 36000);
  CHECK_NUM(gWrites, 1);  // and not again in the 4 hours since
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":21540,\"sun\":21540,\"vMax\":18.4,\"wMax\":39.6,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gSerialLogs.size(), 0);
  CHECK_TEXT(gSerial, "");
  CHECK(!gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.darkSec(), 0);

  // The daily report: in its solar block, and only there.
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":600,\"sun\":600,\"vMax\":18.4,\"wMax\":39.6}}}");
  CHECK_TEXT(withoutProfile(daily(false)), "{\"c\":\"dev:860000000000001\"}");
  {
    TestJsonDocument doc;
    appendPanelDayToDaily(doc, reportTime());
    CHECK(doc.isNull());  // a report without a solar block is left as it is, also an empty one
    doc["solar"] = "none";
    appendPanelDayToDaily(doc, reportTime());
    std::string json;
    serializeJson(doc, json);
    CHECK_TEXT(json, "{\"solar\":\"none\"}");  // ... and a "solar" that is no block
  }

  // The day ends with the report: the next one starts from nothing, and the copy says so.
  finishPanelDay();
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gWrites, 2);
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1}}");
  // The poll after it stands for the time since the one before the report.
  poll(602 * kMin, kSunB, 17.0f, 2.0f);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":1,\"sun\":1,\"vMax\":17,\"wMax\":26.4}}}");
  CHECK_NUM(gOpenFiles, 0);
  // The 6 hours count from the last write, which was the day's end at 601 minutes: nothing at
  // 12 hours after the start, where the write after the first would have been due.
  polls(603 * kMin, kMin, 358, kSunB, 17.0f, 2.0f);  // up to 960 minutes
  CHECK_NUM(gWrites, 2);
  poll(961 * kMin, kSunB, 17.0f, 2.0f);  // 6 hours after the day's end
  CHECK_NUM(gWrites, 3);
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":21600,\"sun\":21600,\"vMax\":17,\"wMax\":26.4,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");
}

// 26 hours without sun: one alarm note, again after 24 hours, and "panel_ok" when the sun is back.
static void testDarkAlarm() {
  start();
  wipeFlash();
  // The first poll stands for no time; 1,559 more are 25 h 59 min.
  unsigned long ms = polls(kMin, kMin, 719, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gWrites, 1);  // at 6 h, and not again before 12 h
  ms = polls(ms + kMin, kMin, 1, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gWrites, 2);  // at 12 h
  ms = polls(ms + kMin, kMin, 840, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 93540);
  CHECK_NUM(gNotes.size(), 0);
  CHECK(!gPanelWatch.alert());
  CHECK_NUM(gWrites, 4);  // every 6 hours, at 6 h to 24 h after the start
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);  // 26 h of polls
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gPanelWatch.alert());
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].file, "alarm.qo");
    CHECK(gNotes[0].sync);
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":26,"
               "\"avMax\":0.3,\"bv\":12.6,\"av\":0.3,\"ic\":0,\"se\":true}");
  }
  CHECK_NUM(gSerialLogs.size(), 1);
  if (gSerialLogs.size() == 1) {
    CHECK_TEXT(gSerialLogs[0], "Solar panel: no steady sun for 26 h (panel 0.30V at most, battery 12.60V)");
  }
  CHECK_TEXT(gSerial, "Solar panel: no steady sun for 26 h (panel 0.30V at most, battery 12.60V)\n");
  // The copy is written twice with the alarm. Before the note is made, with the alarm owed, so
  // that a restart from there on still sends it ...
  CHECK_NUM(gWrites, 6);
  if (gNotes.size() == 1) {
    CHECK_TEXT(dayOf(gNotes[0].flashThen),
               "{\"ver\":1,\"seen\":93600,\"sun\":0,\"vMax\":0.3,\"wMax\":0,\"dark\":93600,\"al\":1,\"rep\":0,\"dSun\":0,"
               "\"ev\":1,\"evD\":93600,\"evV\":0.3,\"evS\":0}");
  }
  // ... and after it, without, so that a restart does not send it again.
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":93600,\"sun\":0,\"vMax\":0.3,\"wMax\":0,\"dark\":93600,\"al\":1,\"rep\":0,\"dSun\":0}");
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  // The daily report says the hours while the alarm is on.
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":1560,\"sun\":0,\"vMax\":0.3,\"wMax\":0,\"dark\":26}}}");
  finishPanelDay();  // the day ends, the time without sun runs on
  CHECK_NUM(gPanelWatch.darkSec(), 93600);
  CHECK(gPanelWatch.alert());

  // 24 hours more, with a few minutes of sun in short bursts: said again, with what the panel read.
  gNow += 86400.0;
  ms = polls(ms + kMin, kMin, 700, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 4, kDarkB, 14.5f, 0.1f);  // 4 minutes over the battery: sun, not steady
  ms = polls(ms + kMin, kMin, 735, kDarkB, 10.4f, kDarkA);
  CHECK_NUM(gNotes.size(), 1);  // 23 h 59 min since the alarm
  ms += kMin;
  poll(ms, kDarkB, 10.4f, kDarkA);
  CHECK_NUM(gNotes.size(), 2);
  if (gNotes.size() == 2) {
    CHECK_TEXT(gNotes[1].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796486400,\"alert\":\"panel_dark\",\"h\":50,"
               "\"avMax\":14.5,\"sunM\":4,\"bv\":12.6,\"av\":10.4,\"ic\":0,\"se\":true}");
  }
  CHECK_NUM(gSerialLogs.size(), 2);
  if (gSerialLogs.size() == 2) {
    CHECK_TEXT(gSerialLogs[1], "Solar panel: no steady sun for 50 h (panel 14.50V at most, battery 12.60V)");
  }
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":86400,\"sun\":240,\"vMax\":14.5,\"wMax\":1.26,\"dark\":180000,\"al\":1,\"rep\":0,\"dSun\":0}");
  if (gNotes.size() == 2) {
    CHECK_TEXT(dayOf(gNotes[1].flashThen),
               "{\"ver\":1,\"seen\":86400,\"sun\":240,\"vMax\":14.5,\"wMax\":1.26,\"dark\":180000,\"al\":1,\"rep\":0,\"dSun\":0,"
               "\"ev\":2,\"evD\":180000,\"evV\":14.5,\"evS\":240}");
  }

  // The sun comes back: nothing is said at the first poll with sun, nor for 9 minutes after it.
  // The poll 10 minutes after the first says it.
  ms = polls(ms + kMin, kMin, 10, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  CHECK(gPanelWatch.alert());
  const int writesBefore = gWrites;
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 3);
  if (gNotes.size() == 3) {
    CHECK_TEXT(gNotes[2].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796486400,\"alert\":\"panel_ok\",\"h\":50,"
               "\"bv\":13.2,\"av\":18.4,\"ic\":3,\"se\":true}");
    CHECK(gNotes[2].sync);
  }
  CHECK_NUM(gSerialLogs.size(), 3);
  if (gSerialLogs.size() == 3) {
    CHECK_TEXT(gSerialLogs[2], "Solar panel: sun again after 50 h (panel 18.40V)");
  }
  CHECK(!gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gWrites, writesBefore + 2);  // written before the note and after it
  if (gNotes.size() == 3) {
    CHECK_TEXT(dayOf(gNotes[2].flashThen),
               "{\"ver\":1,\"seen\":87060,\"sun\":900,\"vMax\":18.4,\"wMax\":39.6,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0,"
               "\"ev\":3,\"evD\":180660,\"evS\":0,\"evB\":13.2,\"evA\":18.4,\"evI\":3}");
  }
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":87060,\"sun\":900,\"vMax\":18.4,\"wMax\":39.6,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");
  // No "dark" in the daily report once the alarm is off.
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":1451,\"sun\":15,\"vMax\":18.4,\"wMax\":39.6}}}");
  CHECK_NUM(gOpenFiles, 0);
}

// The text is asked for with the low-battery setting, and only then.
static void testNoTextWanted() {
  start();
  wipeFlash();
  gConfig.solarCharger.alertOnLowBattery = false;
  strcpy(gConfig.siteName, "");
  gNow = 0.0;  // and a client whose clock is not set says so with a time of 0
  polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"\",\"y\":\"solar\",\"t\":0,\"alert\":\"panel_dark\",\"h\":26,"
               "\"avMax\":0.3,\"bv\":12.6,\"av\":0.3,\"ic\":0}");
  }
}

// In CRITICAL_HIBERNATE the first alarm and "panel_ok" go out, and the daily repeats do not.
static void testHibernate() {
  start();
  wipeFlash();
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  // Polls come 5 minutes apart there, and here every other one fails: each of those that
  // succeed stands for its 10 minutes.
  unsigned long ms = polls(10 * kMin, 10 * kMin, 157, kDarkB, kDarkP, kDarkA);  // 26 h
  CHECK_NUM(gPanelWatch.darkSec(), 93600);
  CHECK_NUM(gNotes.size(), 1);  // the first alarm goes out
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"alert\":\"panel_dark\",\"h\":26,") != std::string::npos);
  }
  ms = polls(ms + 10 * kMin, 10 * kMin, 144, kDarkB, kDarkP, kDarkA);  // 24 h more
  CHECK_NUM(gPanelWatch.darkSec(), 180000);
  CHECK_NUM(gNotes.size(), 1);       // the repeat is left out ...
  CHECK_NUM(gSerialLogs.size(), 1);  // ... and not logged as sent, ...
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);  // ... nor kept for later
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":180000,\"sun\":0,\"vMax\":0.3,\"wMax\":0,\"dark\":180000,\"al\":1,\"rep\":0,\"dSun\":0}");
  ms = polls(ms + 10 * kMin, 10 * kMin, 144, kDarkB, kDarkP, kDarkA);  // and 24 h more
  CHECK_NUM(gNotes.size(), 1);
  // Out of hibernation: the next repeat goes out again.
  gPowerState = POWER_STATE_LOW_POWER;
  ms = polls(ms + 10 * kMin, 10 * kMin, 143, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  ms += 10 * kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 2);
  if (gNotes.size() == 2) {
    CHECK(gNotes[1].json.find("\"alert\":\"panel_dark\",\"h\":98,") != std::string::npos);
  }
  // Back in hibernation, one poll reads sun, between polls that read none. It stands for 10
  // minutes of the day's sun, and is not steady sun.
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  ms += 10 * kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  ms += 10 * kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 2);
  CHECK(gPanelWatch.alert());
  // The sun returns: two polls with sun in a row, 10 minutes apart, are steady sun.
  ms += 10 * kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  CHECK(gPanelWatch.alert());
  ms += 10 * kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 3);
  if (gNotes.size() == 3) {
    CHECK(gNotes[2].json.find("\"alert\":\"panel_ok\",\"h\":98,") != std::string::npos);
  }
  CHECK(!gPanelWatch.alert());
}

// publishNote() kicks the watchdog before its request to the Notecard, which can hold the loop
// for up to 30 seconds, the Notecard library's wait for an answer. In CRITICAL_HIBERNATE the pass
// can then go on to safeSleep() with no other kick, and that kicks first after 15 seconds of
// sleep: so the watchdog is kicked again right after each note of the panel's alarm, before the
// flash copy is written. A repeat that is left out makes no note, and needs no kick.
static void testAlarmNoteKicksTheWatchdog() {
  start();
  wipeFlash();
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  unsigned long ms = polls(10 * kMin, 10 * kMin, 156, kDarkB, kDarkP, kDarkA);  // 25 h 50 min
  CHECK_NUM(gNotes.size(), 0);
  gAlarmTrace.clear();
  ms += 10 * kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);  // 26 h: the first alarm
  CHECK_NUM(gNotes.size(), 1);
  // The event to flash, the note, the kick, and the note's being made to flash.
  CHECK_TEXT(gAlarmTrace, "wnkw");
  gAlarmTrace.clear();
  ms = polls(ms + 10 * kMin, 10 * kMin, 144, kDarkB, kDarkP, kDarkA);  // 24 h more: the repeat
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gAlarmTrace.find('n') == std::string::npos && gAlarmTrace.find('k') == std::string::npos);
  CHECK(gAlarmTrace.find("ww") != std::string::npos);  // left out: its event and its end to flash
  // The sun returns: two polls with sun in a row.
  ms += 10 * kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  gAlarmTrace.clear();
  ms += 10 * kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  if (gNotes.size() == 2) {
    CHECK(gNotes[1].json.find("\"alert\":\"panel_ok\",") != std::string::npos);
  }
  CHECK_TEXT(gAlarmTrace, "wnkw");
  // In LOW_POWER, which sleeps 30 seconds in two halves, the same: the kick follows the note in
  // every power state.
  gPowerState = POWER_STATE_LOW_POWER;
  ms = polls(ms + 10 * kMin, 10 * kMin, 155, kDarkB, kDarkP, kDarkA);  // 25 h 50 min
  CHECK_NUM(gNotes.size(), 2);
  gAlarmTrace.clear();
  ms += 10 * kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 3);
  CHECK_TEXT(gAlarmTrace, "wnkw");
}

// Polls that failed count for nothing, and an outage is not credited to the poll after it.
static void testFailedPollsAndGaps() {
  start();
  wipeFlash();
  unsigned long ms = polls(kMin, kMin, 10, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.today().seenSec, 540);
  for (unsigned i = 1; i <= 360; ++i) {
    failedPoll(ms + i * kMin);  // the link is down for 6 hours
  }
  CHECK_NUM(gPanelWatch.today().seenSec, 540);
  CHECK_NUM(gPanelWatch.darkSec(), 540);  // 9 minutes of sun are not steady sun yet
  CHECK_NUM(gWrites, 0);                  // nor is the copy written by a poll that failed, though it is due
  ms += 361 * kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);  // the first good poll after it stands for no time
  CHECK_NUM(gPanelWatch.today().seenSec, 540);
  CHECK_NUM(gPanelWatch.today().sunSec, 540);
  CHECK_NUM(gPanelWatch.darkSec(), 540);
  CHECK_NUM(gWrites, 1);  // and writes the copy, the 6 hours being over

  // A battery voltage that is no number is passed over like a failed poll.
  poll(ms + kMin, NAN, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 540);
  poll(ms + 2 * kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 660);  // the next one stands for the 2 minutes
  // Thirteen polls in a row that failed leave the next one within 15 minutes of the last, and it
  // stands for them; a fourteenth leaves it 15 minutes and a little away, and it stands for none.
  ms += 2 * kMin;
  for (unsigned i = 1; i <= 13; ++i) {
    failedPoll(ms + i * (kMin + 20));
  }
  ms += 14 * (kMin + 20);
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 660 + 840);
  for (unsigned i = 1; i <= 14; ++i) {
    failedPoll(ms + i * (kMin + 20));
  }
  ms += 15 * (kMin + 20);
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 660 + 840);
  CHECK_NUM(gPanelWatch.darkSec(), 660 + 840);

  // A solar poll interval of an hour: a poll stands for its hour, also with one or two that
  // failed before it, and for no time after more.
  start();
  wipeFlash();
  gConfig.solarCharger.pollIntervalSec = 3600;
  poll(kHour, kSunB, kSunP, kSunA);
  poll(2 * kHour + 300, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.today().seenSec, 3600);
  failedPoll(3 * kHour + 500);
  poll(4 * kHour + 700, kSunB, kSunP, kSunA);   // one failed between
  CHECK_NUM(gPanelWatch.today().seenSec, 10800);
  failedPoll(5 * kHour + 900);
  failedPoll(6 * kHour + 1000);
  poll(7 * kHour + 1200, kSunB, kSunP, kSunA);  // two failed
  CHECK_NUM(gPanelWatch.today().seenSec, 21601);
  failedPoll(8 * kHour + 1300);
  failedPoll(9 * kHour + 1500);
  failedPoll(10 * kHour + 1600);
  poll(11 * kHour + 1800, kSunB, kSunP, kSunA); // three failed: a gap
  CHECK_NUM(gPanelWatch.today().seenSec, 21601);
  for (unsigned long h = 12; h <= 15; ++h) {
    failedPoll(h * kHour + 1800 + 100 * (h - 11));
  }
  poll(16 * kHour + 2400, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.today().seenSec, 21601);
  // The same hours with no try at a poll in them (one pass of the client's loop that takes
  // that long) are counted up to three and a half hours, and not beyond: an hour is the most
  // that the watch is told of how far apart the tries came.
  poll(19 * kHour + 2400, kSunB, kSunP, kSunA);  // three hours
  CHECK_NUM(gPanelWatch.today().seenSec, 21601 + 10800);
  poll(22 * kHour + 30 * kMin + 2400, kSunB, kSunP, kSunA);  // three and a half
  CHECK_NUM(gPanelWatch.today().seenSec, 21601 + 10800 + 12600);
  poll(26 * kHour + 2401, kSunB, kSunP, kSunA);  // and a millisecond more than that
  CHECK_NUM(gPanelWatch.today().seenSec, 21601 + 10800 + 12600);
  CHECK_NUM(panelPollSpacingMs(), 3600000);
  poll(27 * kHour + 2401, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.today().seenSec, 21601 + 10800 + 12600 + 3600);
  // The longest interval the config can hold.
  gConfig.solarCharger.pollIntervalSec = 65535;
  poll(27 * kHour + 2401 + 65535000UL, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.today().seenSec, 21601 + 10800 + 12600 + 3600 + 65535);
  // With solar monitoring switched off, the first report ends the day that was under way, with
  // one write. The reports after it end nothing and write nothing (testMonitoringSwitchedOff()).
  gConfig.solarCharger.enabled = false;
  const int writesBefore = gWrites;
  finishPanelDay();
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gWrites, writesBefore + 1);
  finishPanelDay();
  CHECK_NUM(gWrites, writesBefore + 1);
}

// How far apart the polls come is what the watch is told: the poll interval, taken at the first
// pass of loop() that is at least that long after the last poll, and a pass sleeps for as long
// as the power state says.
static void testPollSpacing() {
  start();
  struct Case {
    PowerState state;
    uint16_t intervalSec;
    uint32_t spacingMs;
  };
  static const Case kCases[] = {
      {POWER_STATE_NORMAL, 5, 5000UL},
      {POWER_STATE_NORMAL, 60, 60000UL},
      {POWER_STATE_NORMAL, 61, 61000UL},
      {POWER_STATE_NORMAL, 3600, 3600000UL},
      {POWER_STATE_NORMAL, 65535, 65535000UL},
      {POWER_STATE_ECO, 5, 5000UL},
      {POWER_STATE_ECO, 7, 10000UL},
      {POWER_STATE_ECO, 60, 60000UL},
      {POWER_STATE_ECO, 61, 65000UL},
      {POWER_STATE_LOW_POWER, 5, 30000UL},
      {POWER_STATE_LOW_POWER, 30, 30000UL},
      {POWER_STATE_LOW_POWER, 31, 60000UL},
      {POWER_STATE_LOW_POWER, 60, 60000UL},
      {POWER_STATE_LOW_POWER, 3600, 3600000UL},
      {POWER_STATE_CRITICAL_HIBERNATE, 5, 300000UL},
      {POWER_STATE_CRITICAL_HIBERNATE, 60, 300000UL},
      {POWER_STATE_CRITICAL_HIBERNATE, 300, 300000UL},
      {POWER_STATE_CRITICAL_HIBERNATE, 301, 600000UL},
      {POWER_STATE_CRITICAL_HIBERNATE, 400, 600000UL},
      {POWER_STATE_CRITICAL_HIBERNATE, 600, 600000UL},
      {POWER_STATE_CRITICAL_HIBERNATE, 3600, 3600000UL},
      {POWER_STATE_CRITICAL_HIBERNATE, 3601, 3900000UL},
      {POWER_STATE_CRITICAL_HIBERNATE, 65535, 65700000UL},
      // No interval at all would be a poll at every pass.
      {POWER_STATE_NORMAL, 0, 100UL},
      {POWER_STATE_CRITICAL_HIBERNATE, 0, 300000UL},
  };
  for (const Case &c : kCases) {
    gPowerState = c.state;
    gConfig.solarCharger.pollIntervalSec = c.intervalSec;
    CHECK_NUM(solarPollSpacingMs(), c.spacingMs);
  }
  // The sleeps themselves, which the figures above are made of.
  CHECK_NUM(getPowerStateSleepMs(POWER_STATE_NORMAL), 100);
  CHECK_NUM(getPowerStateSleepMs(POWER_STATE_ECO), 5000);
  CHECK_NUM(getPowerStateSleepMs(POWER_STATE_LOW_POWER), 30000);
  CHECK_NUM(getPowerStateSleepMs(POWER_STATE_CRITICAL_HIBERNATE), 300000);
}

// A client in CRITICAL_HIBERNATE whose RS-485 link loses two polls of every three. Its polls
// come 5 minutes apart whatever the interval is set to (60 s here), so the good ones come 907.5 s
// apart: more than 15 minutes. They still stand for their time, because the watch is told the
// 5 minutes, and a dead panel has its alarm after 26 hours of them. (Told the 60 seconds, the
// watch took every one of these polls for the first after an outage, and nobody watched the
// panel in the state in which the battery is nearly flat.)
static void testHibernateWithPollsThatFail() {
  start();
  wipeFlash();
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  unsigned long ms = 300200UL;
  poll(ms, kDarkB, kDarkP, kDarkA);
  unsigned good = 0;
  while (gNotes.empty() && good < 200) {
    failedPoll(ms + 302500UL);
    failedPoll(ms + 605000UL);
    ms += 907500UL;
    poll(ms, kDarkB, kDarkP, kDarkA);
    ++good;
  }
  CHECK_NUM(good, 104);
  CHECK_NUM(gPanelWatch.darkSec(), 94380);
  CHECK_NUM(gPanelWatch.today().seenSec, 94380);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0.3,") != std::string::npos);
  }
  // Three in a row that fail are an outage there too: the poll after them stands for no time.
  failedPoll(ms + 302500UL);
  failedPoll(ms + 605000UL);
  failedPoll(ms + 907500UL);
  ms += 1210000UL;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 94380);
  // Out of hibernation the polls come a minute apart again, and 15 minutes are the longest a
  // poll stands for: the same 907.5 s, with fourteen polls in them that fail, are then an outage.
  gPowerState = POWER_STATE_NORMAL;
  ms += 60100UL;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 94380 + 60);
  for (unsigned long i = 1; i <= 14; ++i) {
    failedPoll(ms + i * 60500UL);
  }
  ms += 907500UL;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 94380 + 60);
  CHECK_NUM(panelPollSpacingMs(), 60500);
  // The same 907.5 s as one pass of the client's loop, with no try at a poll in them, are none:
  // the client was busy, the link was not down, and the watch is told how far apart the tries
  // really came (testPassesThatTakeLong()).
  ms += 907500UL;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(panelPollSpacingMs(), 342833);  // a third of 907.5 s and twice 60.5 s
  CHECK_NUM(gPanelWatch.today().seenSec, 94380 + 60 + 907);
  // With an interval of 7 minutes the hibernating client polls every 10: one poll that failed
  // leaves the next 20 minutes and a little after the last, and it stands for them.
  start();
  wipeFlash();
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  gConfig.solarCharger.pollIntervalSec = 420;
  poll(600300UL, kDarkB, kDarkP, kDarkA);
  failedPoll(1200600UL);
  poll(1806800UL, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 1206);
  failedPoll(2407100UL);
  failedPoll(3008100UL);
  poll(3614300UL, kDarkB, kDarkP, kDarkA);  // two failed: 30 minutes and a little
  CHECK_NUM(gPanelWatch.today().seenSec, 1206 + 1808);
}

// The solar reader does not take an array voltage above 80 V or a current above 100 A: the value
// of an earlier poll stays in its place, the poll still succeeds, and the reader says which of
// the three are the poll's own (SolarData::arrayVoltageRead, chargeCurrentRead,
// loadCurrentRead). The polls here are given as the charger's registers, and the reader's own
// code decides.
static void testReaderSaysWhatItRead() {
  start();
  wipeFlash();
  const SolarData &data = gSolarManager.data;
  CHECK(!data.arrayVoltageRead && !data.chargeCurrentRead && !data.loadCurrentRead);  // nothing read yet, as at a start
  // A poll in the sun: all of it is the poll's own.
  CHECK(pollRaw(kMin, rawVolts(13.2), rawVolts(18.4), rawAmps(3.0), rawAmps(0.25)));
  CHECK(data.arrayVoltageRead && data.chargeCurrentRead && data.loadCurrentRead);
  CHECK(fabs(data.loadCurrent - 0.25f) < 0.01f);
  CHECK(fabs(data.batteryVoltage - 13.2f) < 0.01f);
  CHECK(fabs(data.arrayVoltage - 18.4f) < 0.01f);
  CHECK(fabs(data.chargeCurrent - 3.0f) < 0.01f);
  // The array register a few counts under zero, which the reader takes as unsigned: 193 V. The
  // poll succeeds, the 18.4 V stay, and the reader says that they are not this poll's.
  CHECK(pollRaw(2 * kMin, rawVolts(12.6), 0xFFF0, rawAmps(0.0)));
  CHECK(!data.arrayVoltageRead);
  CHECK(data.chargeCurrentRead);
  CHECK(data.loadCurrentRead);  // each reading by its own flag
  CHECK(fabs(data.arrayVoltage - 18.4f) < 0.01f);
  CHECK(fabs(data.batteryVoltage - 12.6f) < 0.01f);
  CHECK(data.chargeCurrent == 0.0f);
  // The next poll reads it again.
  CHECK(pollRaw(3 * kMin, rawVolts(12.6), rawVolts(0.3), rawAmps(0.0)));
  CHECK(data.arrayVoltageRead);
  CHECK(fabs(data.arrayVoltage - 0.3f) < 0.01f);
  // Where the line is: the highest count that scales to 80 V or less is taken, the next is not.
  uint16_t top = 0;
  while (scaleVoltage((uint16_t)(top + 1)) <= 80.0f) {
    ++top;
  }
  CHECK(top > 20000 && top < 30000);
  CHECK(pollRaw(4 * kMin, rawVolts(12.6), top, rawAmps(0.0)));
  CHECK(data.arrayVoltageRead);
  CHECK(data.arrayVoltage == scaleVoltage(top));
  CHECK(pollRaw(5 * kMin, rawVolts(12.6), (uint16_t)(top + 1), rawAmps(0.0)));
  CHECK(!data.arrayVoltageRead);
  CHECK(data.arrayVoltage == scaleVoltage(top));
  // The charge current is signed, and its scale ends at 79.16 A: whatever the register holds,
  // the reader takes it (under zero as zero), so that reading is always the poll's own. So is
  // the LOAD current, in the register after it, on the same scale: here each holds the other's
  // count.
  const uint16_t kCurrents[] = {0x0000, 0x0001, 0x7FFF, 0x8000, 0xFFF0, 0xFFFF};
  const size_t kCount = sizeof(kCurrents) / sizeof(kCurrents[0]);
  for (size_t i = 0; i < kCount; ++i) {
    CHECK(pollRaw((6 + i) * kMin, rawVolts(12.6), rawVolts(0.3), kCurrents[i], kCurrents[kCount - 1 - i]));
    CHECK(data.chargeCurrentRead);
    CHECK(data.chargeCurrent >= 0.0f && data.chargeCurrent <= 79.17f);
    CHECK(data.loadCurrentRead);
    CHECK(data.loadCurrent >= 0.0f && data.loadCurrent <= 79.17f);
  }
  CHECK(pollRaw(12 * kMin, rawVolts(12.6), rawVolts(0.3), 0x7FFF, 0x0000));
  CHECK(fabs(data.chargeCurrent - 79.16f) < 0.01f);
  CHECK(data.loadCurrent == 0.0f);
  CHECK(pollRaw(13 * kMin, rawVolts(12.6), rawVolts(0.3), 0x0000, 0x7FFF));
  CHECK(data.chargeCurrent == 0.0f);
  CHECK(fabs(data.loadCurrent - 79.16f) < 0.01f);
  CHECK(data.loadCurrentRead);
  // A battery voltage out of range fails the poll: nothing of it is taken, and the watch is not
  // given it.
  const uint32_t seen = gPanelWatch.today().seenSec;
  const uint32_t useSeen = gPanelWatch.today().useSec;
  const SolarData before = data;
  CHECK(!pollRaw(14 * kMin, rawVolts(45.0), rawVolts(18.4), rawAmps(3.0), rawAmps(1.0)));
  CHECK(!data.lastPollOk);
  CHECK(data.batteryVoltage == before.batteryVoltage && data.arrayVoltage == before.arrayVoltage &&
        data.chargeCurrent == before.chargeCurrent && data.lastReadMillis == before.lastReadMillis);
  CHECK(data.loadCurrent == before.loadCurrent && data.loadCurrentRead == before.loadCurrentRead);
  CHECK_NUM(gPanelWatch.today().useSec, useSeen);
  CHECK_NUM(gPanelWatch.today().seenSec, seen);
  CHECK(!pollRaw(15 * kMin, rawVolts(4.0), rawVolts(18.4), rawAmps(3.0)));
  CHECK_NUM(gPanelWatch.today().seenSec, seen);
  CHECK_NUM(gNotes.size(), 0);
}

// A value that the reader kept from an earlier poll is no reading, and the watch is not given
// it. The panel's fuse opens in the sun, and from then on the array register reads a few counts
// under zero: the reader holds the 18.4 V of the last poll in the sun for good.
static void testKeptVoltageIsNoReading() {
  start();
  wipeFlash();
  unsigned long ms = 0;
  for (unsigned i = 1; i <= 61; ++i) {
    ms = i * kMin;
    pollRaw(ms, rawVolts(13.2), rawVolts(18.4), rawAmps(3.0));
  }
  CHECK_NUM(gPanelWatch.today().sunSec, 3600);
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  for (unsigned i = 0; i < 26 * 60 - 1; ++i) {
    ms += kMin;
    pollRaw(ms, rawVolts(12.6), 0xFFFD, 0xFFF8);  // the current a little under zero too, as at night
  }
  CHECK(gSolarManager.data.arrayVoltage > 18.0f);  // the reader still holds the 18.4 V ...
  CHECK(!gSolarManager.data.arrayVoltageRead);
  // ... and they counted for nothing: the polls are covered, without sun.
  CHECK_NUM(gPanelWatch.today().sunSec, 3600);
  CHECK_NUM(gPanelWatch.today().seenSec, 3600 + (26 * 60 - 1) * 60);
  CHECK_NUM(gPanelWatch.darkSec(), (26 * 60 - 1) * 60);
  CHECK_NUM(gNotes.size(), 0);
  ms += kMin;
  pollRaw(ms, rawVolts(12.6), 0xFFFD, 0xFFF8);
  // The alarm, after 26 hours of them. No poll of the day before read a voltage, so the note has
  // no highest ("avMax"), which would be 0 V and read as an input with nothing behind it, and no
  // "av": the 18.4 V are not this poll's. Nor do the log and the flash copy give one.
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":26,"
               "\"bv\":12.6,\"ic\":0,\"se\":true}");
    CHECK_TEXT(dayOf(gNotes[0].flashThen),
               "{\"ver\":1,\"seen\":97200,\"sun\":3600,\"vMax\":18.4,\"wMax\":39.6,\"use\":0,\"useS\":97200,\"dark\":93600,"
               "\"al\":1,\"rep\":0,\"dSun\":0,\"ev\":1,\"evD\":93600,\"evS\":0}");
  }
  CHECK_NUM(gSerialLogs.size(), 1);
  if (gSerialLogs.size() == 1) {
    CHECK_TEXT(gSerialLogs[0], "Solar panel: no steady sun for 26 h (panel voltage not read, battery 12.60V)");
  }
  // The day's highest voltage is that of the hour in the sun, and of no poll since. The LOAD
  // register read 0 at every poll, which the reader takes as the poll's own: 0 Wh of use.
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":1620,\"sun\":60,\"vMax\":18.4,\"wMax\":39.6,\"use\":0,\"dark\":26}}}");

  // Current into the battery is sun, also while the panel's voltage is not read: after ten
  // minutes of it the alarm ends, and neither the note nor the log names a panel voltage.
  for (unsigned i = 0; i < 10; ++i) {
    ms += kMin;
    pollRaw(ms, rawVolts(13.4), 0xFFFD, rawAmps(2.0));
  }
  CHECK_NUM(gNotes.size(), 1);
  ms += kMin;
  pollRaw(ms, rawVolts(13.4), 0xFFFD, rawAmps(2.0));
  CHECK_NUM(gNotes.size(), 2);
  if (gNotes.size() == 2) {
    CHECK_TEXT(gNotes[1].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_ok\",\"h\":26,"
               "\"bv\":13.4,\"ic\":2,\"se\":true}");
  }
  CHECK_NUM(gSerialLogs.size(), 2);
  if (gSerialLogs.size() == 2) {
    CHECK_TEXT(gSerialLogs[1], "Solar panel: sun again after 26 h");
  }
  CHECK(!gPanelWatch.alert());
  // The power of those polls is in the day's figures, their voltage is not.
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":1631,\"sun\":71,\"vMax\":18.4,\"wMax\":39.6,\"use\":0}}}");
  CHECK_NUM(gOpenFiles, 0);

  // The same from a start, so that nothing of an hour in the sun is in the figures: a current
  // that the reader kept counts for as little as a voltage that it kept. Here the kept current
  // is that of the first poll, 3 A, and the panel reads 0.3 V at every poll since.
  start();
  wipeFlash();
  poll(kMin, kSunB, kSunP, kSunA);
  ms = kMin;
  for (unsigned i = 0; i < 26 * 60; ++i) {
    ms += kMin;
    pollWithout(ms, kDarkB, true, kDarkP, false, 0.0f);
  }
  CHECK(gSolarManager.data.chargeCurrent == kSunA);
  CHECK_NUM(gPanelWatch.today().sunSec, 0);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":26,"
               "\"avMax\":0.3,\"bv\":12.6,\"av\":0.3,\"se\":true}");
  }
  // The first poll's power is in the day's figures, and none since: 3 A that were not read
  // make no power with the battery's 12.6 V.
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":1560,\"sun\":0,\"vMax\":18.4,\"wMax\":39.6,\"dark\":26}}}");
  // A voltage with the margin shows sun without a current that was read.
  for (unsigned i = 0; i < 11; ++i) {
    ms += kMin;
    pollWithout(ms, kSunB, true, kSunP, false, 0.0f);
  }
  CHECK_NUM(gNotes.size(), 2);
  if (gNotes.size() == 2) {
    CHECK_TEXT(gNotes[1].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_ok\",\"h\":26,"
               "\"bv\":13.2,\"av\":18.4,\"se\":true}");
  }
  CHECK_NUM(gSerialLogs.size(), 2);
  if (gSerialLogs.size() == 2) {
    CHECK_TEXT(gSerialLogs[1], "Solar panel: sun again after 26 h (panel 18.40V)");
  }

  // A poll with neither reading has nothing of the panel: it is passed over like one that
  // failed, and the next poll stands for its time.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 10, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.today().seenSec, 540);
  for (unsigned i = 1; i <= 5; ++i) {
    pollWithout(ms + i * kMin, kDarkB, false, 0.0f, false, 0.0f);
  }
  CHECK_NUM(gPanelWatch.today().seenSec, 540);
  CHECK_NUM(gPanelWatch.today().sunSec, 540);
  poll(ms + 6 * kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.today().seenSec, 900);
  CHECK_NUM(gPanelWatch.today().sunSec, 900);
  CHECK_NUM(gNotes.size(), 0);
}

// A restart: the day and the time without sun come back from flash, and no alarm goes out twice.
static void testRestart() {
  start();
  wipeFlash();
  panelDayReady();  // a first start: no copy, nothing said
  CHECK_TEXT(gSerial, "");
  CHECK_NUM(gSerialLogs.size(), 0);
  polls(kMin, kMin, 1201, kDarkB, kDarkP, kDarkA);  // 20 h without sun
  CHECK_NUM(gPanelWatch.darkSec(), 72000);
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":64740,\"sun\":0,\"vMax\":0.3,\"wMax\":0,\"dark\":64740,\"al\":0,\"rep\":0,\"dV\":0.3,\"dSun\":0}");

  start();  // the client restarts: the copy of 18 h is what it has, and the 2 hours since are lost
  panelDayReady();
  CHECK_NUM(gPanelWatch.darkSec(), 64740);
  CHECK_NUM(gPanelWatch.today().seenSec, 64740);
  CHECK(!gPanelWatch.alert());
  CHECK_TEXT(gSerial, "Solar panel: restored, 1079 min of the day so far, 17 h without steady sun\n");
  CHECK_NUM(gOpenFiles, 0);
  // The first poll after it stands for no time; 481 more make the 26 hours.
  unsigned long ms = polls(kMin, kMin, 481, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 0);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0.3,") != std::string::npos);
  }

  start();  // a restart right after the alarm: it is not sent again
  panelDayReady();
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.darkSec(), 93600);
  CHECK_TEXT(gSerial, "Solar panel: restored, 1560 min of the day so far, 26 h without steady sun (alarm on)\n");
  ms = polls(kMin, kMin, 1440, kDarkB, kDarkP, kDarkA);  // 23 h 59 min of polls
  CHECK_NUM(gNotes.size(), 0);
  poll(ms + kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);  // the repeat, 24 hours of polls after the alarm
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"alert\":\"panel_dark\",\"h\":50,") != std::string::npos);
  }

  start();  // and a restart with the alarm on, into the sun: "panel_ok" still goes out
  panelDayReady();
  CHECK(gPanelWatch.alert());
  polls(kMin, kMin, 10, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 0);  // the first poll after a restart begins the run of sun
  poll(11 * kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"alert\":\"panel_ok\",\"h\":50,") != std::string::npos);
  }
  CHECK_NUM(gOpenFiles, 0);
}

// A restart between the alarm's poll and its note: the copy written before the note owes the
// alarm, and the first poll after the restart sends it.
static void testRestartBeforeTheNote() {
  const std::string whole =
      "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":26,"
      "\"avMax\":0.3,\"bv\":12.5,\"av\":0.2,\"ic\":0,\"se\":true}";
  start();
  wipeFlash();
  polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  const std::string owing = gNotes.empty() ? "" : gNotes[0].flashThen;
  CHECK(owing.find("\"ev\":1,") != std::string::npos);

  start();  // the note was never made: the flash is as it was when it would have been
  putFlash(owing);
  panelDayReady();
  CHECK(gPanelWatch.alert());
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_TEXT(gSerial, "Solar panel: restored, 1560 min of the day so far, 26 h without steady sun (alarm on)\n"
                      "Solar panel: an alarm from before the restart is still to send\n");
  CHECK_NUM(gSerialLogs.size(), 1);
  if (gSerialLogs.size() == 1) {
    CHECK_TEXT(gSerialLogs[0], "Solar panel: alarm from before the restart still to send");
  }
  CHECK_NUM(gNotes.size(), 0);  // not at the start: there are no readings to send with it yet
  // A poll that fails does not send it either.
  failedPoll(kMin);
  CHECK_NUM(gNotes.size(), 0);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  // The first poll that succeeds does, with its own readings and what the alarm said: the
  // highest voltage is the copy's 0.3 V, which this poll's 0.2 V does not reach. The copy
  // written after the note has nothing kept for the next repeat: that one tells of the time
  // from here on.
  poll(2 * kMin, 12.5f, 0.2f, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json, whole);
    CHECK_TEXT(gNotes[0].flashThen, owing);  // nothing was written before the note
  }
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  CHECK_NUM(gWrites, 1);  // the copy, without the alarm
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":93600,\"sun\":0,\"vMax\":0.3,\"wMax\":0,\"dark\":93600,\"al\":1,\"rep\":0,\"dSun\":0}");
  // The polls after it send nothing more, until the repeat.
  unsigned long ms = polls(3 * kMin, kMin, 1439, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  poll(ms + kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 2);

  // A restart after the note and before the second write: the alarm goes out a second time,
  // which is the price of never losing it.
  start();
  putFlash(owing);
  panelDayReady();
  poll(kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  start();
  panelDayReady();  // ... and once the second write is there, not a third time
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  CHECK_TEXT(gSerial, "Solar panel: restored, 1560 min of the day so far, 26 h without steady sun (alarm on)\n");
  poll(kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 0);

  // The sun's return is owed the same way: the copy before its note has it, and a restart sends it.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 11, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  const std::string owingBack = gNotes.size() == 2 ? gNotes[1].flashThen : "";
  CHECK(owingBack.find("\"al\":0,") != std::string::npos && owingBack.find("\"ev\":3,\"evD\":94260,") != std::string::npos);
  start();
  putFlash(owingBack);
  panelDayReady();
  CHECK(!gPanelWatch.alert());
  CHECK(gPanelWatch.owed().event == panelday::EVENT_BACK);
  poll(kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_ok\",\"h\":26,"
               "\"bv\":13.2,\"av\":18.4,\"ic\":3,\"se\":true}");
  }
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  CHECK(flash().find("\"ev\"") == std::string::npos);

  // A repeat that is owed over a restart into CRITICAL_HIBERNATE is left out there, and is not
  // owed after that.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 1561 + 1440, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 2);
  const std::string owingRepeat = gNotes.size() == 2 ? gNotes[1].flashThen : "";
  CHECK(owingRepeat.find("\"ev\":2,") != std::string::npos);
  start();
  putFlash(owingRepeat);
  panelDayReady();
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  poll(kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 0);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  CHECK(flash().find("\"ev\"") == std::string::npos);
  CHECK(flash().find("\"al\":1,") != std::string::npos);

  // Asked to send no event, sendPanelAlarm() sends nothing and says there is nothing more to tell.
  start();
  wipeFlash();
  panelday::Change none;
  memset(&none, 0, sizeof(none));
  CHECK(sendPanelAlarm(none));
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gSerialLogs.size(), 0);
  CHECK_NUM(gOpenFiles, 0);
}

// An alarm that is owed is told at a poll that the watch counts, without sun: not at one that
// read neither the panel's voltage nor the charge current, which the watch passes over. The
// panel's state is not known then: after a restart no poll may have read it yet, and an alarm
// whose note found no memory would be told of a time that this poll cannot say goes on. The
// next poll that reads either tells it.
static void testAlarmWaitsForAReading() {
  start();
  wipeFlash();
  polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  const std::string owing = gNotes.empty() ? "" : gNotes[0].flashThen;
  CHECK(owing.find("\"ev\":1,") != std::string::npos);

  // A restart before the note: the first poll after it reads nothing of the panel.
  start();
  putFlash(owing);
  panelDayReady();
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  pollWithout(kMin, kDarkB, false, 0.0f, false, 0.0f);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gSerialLogs.size(), 1);  // the restart's line alone
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_NUM(gWrites, 0);
  // Five more like it, a minute apart: still nothing.
  for (unsigned i = 2; i <= 6; ++i) {
    pollWithout(i * kMin, kDarkB, false, 0.0f, false, 0.0f);
  }
  CHECK_NUM(gNotes.size(), 0);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  // The first poll that reads the panel's voltage, and no sun, tells it.
  pollWithout(7 * kMin, 12.5f, true, 0.2f, false, 0.0f);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":26,"
               "\"avMax\":0.3,\"bv\":12.5,\"av\":0.2,\"se\":true}");
  }
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  CHECK_NUM(gWrites, 1);

  // The same with a charge current alone, which is a reading of the panel too.
  start();
  putFlash(owing);
  panelDayReady();
  pollWithout(kMin, kDarkB, false, 0.0f, false, 0.0f);
  CHECK_NUM(gNotes.size(), 0);
  pollWithout(2 * kMin, kDarkB, false, 0.0f, true, 0.0f);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].json.find("\"alert\":\"panel_dark\",\"h\":26,") != std::string::npos);
  }

  // An alarm whose note found no memory as it fell due: the poll after, which reads nothing of
  // the panel, does not tell it either; the one after that does.
  start();
  wipeFlash();
  polls(kMin, kMin, 1560, kDarkB, kDarkP, kDarkA);
  gStorage = false;  // so that only the note takes memory
  heapLeft(0);
  poll(1561 * kMin, kDarkB, kDarkP, kDarkA);
  heapLeft(-1);
  CHECK_NUM(gNotes.size(), 0);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  pollWithout(1562 * kMin, kDarkB, false, 0.0f, false, 0.0f);
  CHECK_NUM(gNotes.size(), 0);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  poll(1563 * kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":26,"
               "\"avMax\":0.3,\"bv\":12.6,\"av\":0.3,\"ic\":0,\"se\":true}");
  }
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);

  // The sun's return is told at any poll that succeeded, with the readings of the poll that
  // brought it back: it does not wait for a reading.
  start();
  wipeFlash();
  unsigned long ms = polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  gStorage = false;
  ms = polls(ms + kMin, kMin, 10, kSunB, kSunP, kSunA);
  heapLeft(0);
  poll(ms + kMin, kSunB, kSunP, kSunA);
  heapLeft(-1);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_BACK);
  pollWithout(ms + 2 * kMin, kSunB, false, 0.0f, false, 0.0f);
  CHECK_NUM(gNotes.size(), 2);
  if (gNotes.size() == 2) {
    CHECK_TEXT(gNotes[1].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_ok\",\"h\":26,"
               "\"bv\":13.2,\"av\":18.4,\"ic\":3,\"se\":true}");
  }
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  CHECK_NUM(gOpenFiles, 0);
}

// An alarm of a time in which no poll read the panel's voltage, only the charge current, gives no
// highest voltage: not in the note ("avMax"), the log or the flash copy, and not after a restart.
// 0 V would be taken for a reading, and the server would tell of an input with nothing behind it
// (the review's 21st round). A voltage of 0.0 that a poll read is one.
static void testAlarmWithoutTheVoltage() {
  const std::string kHead =
      "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",";
  start();
  wipeFlash();
  unsigned long ms = 0;
  for (unsigned i = 1; i <= 1561; ++i) {
    ms = i * kMin;
    pollWithout(ms, kDarkB, false, 0.0f, true, kDarkA);
  }
  CHECK_NUM(gNotes.size(), 1);
  const std::string owing = gNotes.empty() ? "" : gNotes[0].flashThen;
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json, kHead + "\"h\":26,\"bv\":12.6,\"ic\":0,\"se\":true}");
  }
  CHECK(owing.find("\"ev\":1,") != std::string::npos);
  CHECK(owing.find("\"evV\"") == std::string::npos && owing.find("\"dV\"") == std::string::npos);
  CHECK_NUM(gSerialLogs.size(), 1);
  if (gSerialLogs.size() == 1) {
    CHECK_TEXT(gSerialLogs[0], "Solar panel: no steady sun for 26 h (panel voltage not read, battery 12.60V)");
  }
  CHECK(flash().find("\"dV\"") == std::string::npos);
  // Its repeat a day later, of a day that read the current alone too.
  for (unsigned i = 0; i < 1440; ++i) {
    ms += kMin;
    pollWithout(ms, kDarkB, false, 0.0f, true, kDarkA);
  }
  CHECK_NUM(gNotes.size(), 2);
  if (gNotes.size() == 2) {
    CHECK_TEXT(gNotes[1].json, kHead + "\"h\":50,\"bv\":12.6,\"ic\":0,\"se\":true}");
  }
  CHECK_NUM(gSerialLogs.size(), 2);
  if (gSerialLogs.size() == 2) {
    CHECK_TEXT(gSerialLogs[1], "Solar panel: no steady sun for 50 h (panel voltage not read, battery 12.60V)");
  }

  // A restart before the first note: the copy owes an alarm without a highest, and the first
  // poll after it that reads the current alone tells it without one ...
  start();
  putFlash(owing);
  panelDayReady();
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK && !gPanelWatch.owed().voltsRead);
  pollWithout(kMin, kDarkB, false, 0.0f, true, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json, kHead + "\"h\":26,\"bv\":12.6,\"ic\":0,\"se\":true}");
  }
  // ... and one that reads the panel's 0.0 V tells it with that, a voltage that was read.
  start();
  putFlash(owing);
  panelDayReady();
  pollWithout(kMin, kDarkB, true, 0.0f, true, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json, kHead + "\"h\":26,\"avMax\":0,\"bv\":12.6,\"av\":0,\"ic\":0,\"se\":true}");
  }
  CHECK_NUM(gSerialLogs.size(), 2);  // the restart's line, and the alarm's
  if (gSerialLogs.size() == 2) {
    CHECK_TEXT(gSerialLogs[1], "Solar panel: no steady sun for 26 h (panel 0.00V at most, battery 12.60V)");
  }
  CHECK_NUM(gOpenFiles, 0);
}

// One poll that reads sun after an outage is not steady sun: the alarm stays on, and no
// "panel_ok" goes out.
static void testOneSunnyPollAfterAnOutage() {
  start();
  wipeFlash();
  unsigned long ms = polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  for (unsigned i = 1; i <= 120; ++i) {
    failedPoll(ms + i * kMin);  // the link is down for 2 hours
  }
  ms += 121 * kMin;
  poll(ms, kSunB, kSunP, kSunA);  // it stands for no time; its voltage counts, and its sun as a second
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.today().sunSec, 1);
  CHECK_NUM(gPanelWatch.darkSec(), 93600);
  CHECK(gPanelWatch.today().panelMaxV > 18.3f);
  ms = polls(ms + kMin, kMin, 30, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gPanelWatch.alert());
  // Sun at every poll for 10 minutes is: the first of them begins the run.
  ms = polls(ms + kMin, kMin, 10, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  poll(ms + kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  CHECK(!gPanelWatch.alert());
}

// A client in CRITICAL_HIBERNATE whose charger does not answer for 49.7 days and a few minutes.
// It sends no daily report there, so nothing ends the panel's day, and millis() wraps in that
// time: by its 32-bit clock the next good poll comes 5 minutes after the last. The tries that
// failed let the last good poll go once it is more than half of those 49.7 days old
// (panelday::Watch::tried()), so the next one is the first after a gap: it stands for no time,
// and its sun does not carry on the run of sun from before the outage. Without that, one poll
// with sun after weeks without a reading made the 5 minutes that the run had before them steady
// sun, and "panel_ok" went out.
static void testFailedPollsAcrossTheClockWrap() {
  start();
  wipeFlash();
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  unsigned long ms = polls(5 * kMin, 5 * kMin, 313, kDarkB, kDarkP, kDarkA);  // 26 h
  CHECK_NUM(gNotes.size(), 1);  // the alarm
  CHECK(gPanelWatch.alert());
  ms += 5 * kMin;
  poll(ms, kSunB, kSunP, kSunA);  // a run of sun begins ...
  ms += 5 * kMin;
  poll(ms, kSunB, kSunP, kSunA);  // ... and has 5 of its 10 minutes
  CHECK_NUM(gNotes.size(), 1);
  const unsigned long seenBefore = gPanelWatch.today().seenSec;
  const unsigned long sunBefore = gPanelWatch.today().sunSec;
  const unsigned long darkBefore = gPanelWatch.darkSec();
  CHECK_NUM(seenBefore, 26 * 3600 + 600);
  // The charger does not answer: a try every 5 minutes, the last of them 2^32 ms and a little
  // after the last good poll.
  const unsigned long lastGoodMs = ms;
  unsigned tries = 0;
  for (unsigned long at = lastGoodMs + 5 * kMin; at < lastGoodMs + 0x100000000UL + 5 * kMin; at += 5 * kMin) {
    failedPoll(at);
    ++tries;
  }
  CHECK_NUM(tries, 14317);
  ms = lastGoodMs + 0x100000000UL + 5 * kMin;
  CHECK_NUM((uint32_t)ms - (uint32_t)lastGoodMs, 300000UL);  // 5 minutes by the client's clock
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);  // no "panel_ok"
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.today().seenSec, seenBefore);  // it stands for no time ...
  CHECK_NUM(gPanelWatch.today().sunSec, sunBefore + 1);  // ... and its sun is a second
  CHECK_NUM(gPanelWatch.darkSec(), darkBefore);
  // The run that it begins is steady sun 10 minutes later.
  ms += 5 * kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  ms += 5 * kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  if (gNotes.size() == 2) {
    CHECK(gNotes[1].json.find("\"alert\":\"panel_ok\",\"h\":26,") != std::string::npos);
  }
  CHECK(!gPanelWatch.alert());
}

// A copy that cannot be read: the day starts from nothing, and the log says so.
static void testUnreadableCopy() {
  const char *const kLog = "Solar panel: flash copy not readable, day starts from nothing";
  const char *const kGood =
      "{\"ver\":1,\"seen\":7200,\"sun\":3600,\"vMax\":18.4,\"wMax\":39.6,\"dark\":600,\"al\":0,\"rep\":0,\"dSun\":0}";
  const std::string bad[] = {
      "",
      "garbage",
      "[1,2,3]",
      "{\"ver\":2,\"seen\":7200,\"sun\":3600,\"vMax\":18.4,\"wMax\":39.6,\"dark\":600,\"al\":0,\"rep\":0,\"dSun\":0}",
      "{\"ver\":1,\"seen\":3600,\"sun\":7200,\"vMax\":18.4,\"wMax\":39.6,\"dark\":600,\"al\":0,\"rep\":0,\"dSun\":0}",
      "{\"ver\":1,\"seen\":7200,\"sun\":3600,\"vMax\":18.4,\"wMax\":39.6,\"dark\":600,\"al\":0,\"rep\":0,\"dV\":0",
      // longer than a copy can be: read up to its limit, which cuts it short
      std::string("{\"ver\":1,\"seen\":7200,\"sun\":3600,\"vMax\":18.4,\"wMax\":39.6,\"dark\":600,\"al\":0,\"rep\":0,\"dSun\":0,\"x\":\"") +
          std::string(panelday::STATE_JSON_MAX, 'x') + "\"}",
      // an alarm owed with the alarm off, and one with a member missing
      "{\"ver\":1,\"seen\":7200,\"sun\":3600,\"vMax\":18.4,\"wMax\":39.6,\"dark\":600,\"al\":0,\"rep\":0,\"dSun\":0,"
      "\"ev\":1,\"evD\":600,\"evV\":0.3,\"evS\":0}",
      "{\"ver\":1,\"seen\":7200,\"sun\":3600,\"vMax\":18.4,\"wMax\":39.6,\"dark\":600,\"al\":1,\"rep\":0,\"dSun\":0,"
      "\"ev\":1,\"evD\":600,\"evV\":0.3}",
      // a highest voltage of an alarm's time that is no voltage
      "{\"ver\":1,\"seen\":7200,\"sun\":3600,\"vMax\":18.4,\"wMax\":39.6,\"dark\":7800,\"al\":0,\"rep\":0,\"dV\":-1,"
      "\"dSun\":0}",
      "{\"ver\":1,\"seen\":7200,\"sun\":3600,\"vMax\":18.4,\"wMax\":39.6,\"dark\":600,\"al\":1,\"rep\":0,\"dSun\":0,"
      "\"ev\":1,\"evD\":600,\"evV\":\"0.3\",\"evS\":0}",
  };
  for (const std::string &text : bad) {
    start();
    putFlash(text);
    panelDayReady();
    CHECK_NUM(gPanelWatch.today().seenSec, 0);
    CHECK_NUM(gPanelWatch.darkSec(), 0);
    CHECK_NUM(gSerialLogs.size(), 1);
    if (gSerialLogs.size() == 1) {
      CHECK_TEXT(gSerialLogs[0], kLog);
    }
    CHECK_TEXT(gSerial, "Solar panel: the flash copy is not one this version reads, so its day starts from nothing\n");
    CHECK_NUM(gOpenFiles, 0);
    CHECK(gPanelDayReady);  // settled at once: another try would read the same
    CHECK_NUM(gPanelDayLoadTries, 0);
    // The next save writes a good copy over it.
    CHECK(savePanelDay());
    CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");
  }
  // The good one reads, also at the size limit of a copy.
  start();
  putFlash(kGood);
  panelDayReady();
  CHECK_NUM(gPanelWatch.today().seenSec, 7200);
  CHECK_NUM(gPanelWatch.today().sunSec, 3600);
  CHECK_NUM(gPanelWatch.darkSec(), 600);
  CHECK_NUM(gSerialLogs.size(), 0);
  start();
  std::string padded = kGood;
  padded.insert(1, std::string(panelday::STATE_JSON_MAX - padded.size(), ' '));
  CHECK_NUM(padded.size(), panelday::STATE_JSON_MAX);
  putFlash(padded);
  panelDayReady();
  CHECK_NUM(gPanelWatch.today().seenSec, 7200);
  CHECK_NUM(gOpenFiles, 0);

}

// The flash copy is there and could not be read just now: it did not open, it did not read, or
// there was no memory to read it with. It is kept, nothing goes to the watch or to flash
// meanwhile, and it is read at a later poll (the review's fourth round). Before, the watch
// started from nothing and its next save went over the copy: the day so far, the time without
// sun and an alarm still to send were lost.
static void testCopyNotReadYet() {
  const char *const kFirst = "Solar panel: flash copy not read yet, trying again";
  const char *const kGivenUp = "Solar panel: flash copy unreadable, day starts from nothing";
  const std::string whole =
      "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":26,"
      "\"avMax\":0.4,\"bv\":12.5,\"av\":0.4,\"ic\":0,\"se\":true}";
  // A copy from 26 hours without sun, with the alarm still to send.
  start();
  wipeFlash();
  polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  const std::string owing = gNotes.empty() ? "" : gNotes[0].flashThen;
  CHECK(owing.find("\"ev\":1,") != std::string::npos);

  // The ways a read fails for a reason that may pass.
  for (int way = 0; way < 4; ++way) {
    start();
    putFlash(owing);
    if (way == 0) {  // it is there, and did not open
      gOpensToFail = 1;
      gOpenErrno = EIO;
    } else if (way == 1) {  // ... and fopen() did not say why: stat() finds it there
      gOpensToFail = 1;
      gOpenErrno = 0;
      errno = ENOENT;  // left by something earlier, and not about this file
    } else if (way == 2) {  // it opened, and did not read
      gReadsToFail = 1;
    } else {  // no memory to read it with
      heapLeft(0);
    }
    CHECK(!panelDayReady());  // setup()
    heapLeft(-1);
    CHECK(!gPanelDayReady);
    CHECK_NUM(gPanelDayLoadTries, 1);
    CHECK_NUM(gOpens, 1);
    CHECK_NUM(gOpenFiles, 0);
    CHECK_NUM(gStats, 1);  // the look before the open
    CHECK_TEXT(gSerial, "Solar panel: the flash copy could not be read just now; it is kept and tried again\n");
    CHECK_NUM(gSerialLogs.size(), 1);
    if (gSerialLogs.size() == 1) {
      CHECK_TEXT(gSerialLogs[0], kFirst);
    }
    // Meanwhile nothing of the watch is reported or written: the copy stays as it is. (A daily
    // report that is due in this time ends the copy's day: testCopyReadsAfterAReport().)
    CHECK_NUM(gPanelWatch.today().seenSec, 0);
    CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1}}");
    CHECK(!savePanelDay());
    CHECK_NUM(gWrites, 0);
    CHECK_TEXT(flash(), owing);
    CHECK_NUM(gOpens, 1);  // none of those asked for the copy again
    // The next poll reads it: the day so far, the time without sun, and the alarm that is still
    // to send, which goes out with this poll's readings. The alarm tells of all the time until
    // its telling: its highest voltage is this poll's 0.4 V, over the copy's 0.3 V.
    poll(kMin, 12.5f, 0.4f, kDarkA);
    CHECK(gPanelDayReady);
    CHECK_NUM(gPanelDayLoadTries, 1);
    CHECK_NUM(gOpens, 2);
    CHECK_NUM(gOpenFiles, 0);
    CHECK(gSerial.find("Solar panel: restored, 1560 min of the day so far, 26 h without steady sun (alarm on)\n") !=
          std::string::npos);
    CHECK(gPanelWatch.alert());
    CHECK_NUM(gPanelWatch.darkSec(), 93600);
    CHECK_NUM(gNotes.size(), 1);
    if (gNotes.size() == 1) {
      CHECK_TEXT(gNotes[0].json, whole);
      CHECK_TEXT(gNotes[0].flashThen, owing);  // nothing was written before the note
    }
    CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
    CHECK_NUM(gWrites, 1);
    CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":93600,\"sun\":0,\"vMax\":0.4,\"wMax\":0,\"dark\":93600,\"al\":1,\"rep\":0,\"dSun\":0}");
    // The copy is not asked for again.
    poll(2 * kMin, kDarkB, kDarkP, kDarkA);
    CHECK_NUM(gOpens, 2);
    CHECK_NUM(gPanelWatch.darkSec(), 93660);
  }

  // A copy that is not there, nor its .tmp, is no copy: settled at once, with nothing said. (The
  // copy is opened with tankalarm_posix_fopen_stored(): a look at the folder first, and where that
  // finds no copy, an open of the copy, which says "no such file", a second look, and the open of
  // the .tmp, which says so too.)
  start();
  wipeFlash();
  CHECK(panelDayReady());
  CHECK_NUM(gOpens, 2);
  CHECK_NUM(gStats, 2);
  CHECK_NUM(gOpenFiles, 0);
  CHECK_NUM(gPanelDayLoadTries, 0);
  CHECK_TEXT(gSerial, "");
  // An open that fails and does not say "no such file" leaves the copy unread, also where the
  // folder holds none: nothing looks at the folder after it, as that look would be the first call
  // after one that failed, and its "not there" could be the folder's of one change earlier
  // (testCopyAfterAFailedCall()). The next poll tries again, and finds no copy.
  for (int why = 0; why < 2; ++why) {
    start();
    wipeFlash();
    gOpensToFail = 1;
    gOpenErrno = why == 0 ? 0 : EIO;  // fopen() does not say why, or says something else
    CHECK(!panelDayReady());
    CHECK_NUM(gOpens, 1);
    CHECK_NUM(gStats, 1);  // the look before the open
    CHECK_NUM(gPanelDayLoadTries, 1);
    CHECK_TEXT(gSerial, "Solar panel: the flash copy could not be read just now; it is kept and tried again\n");
    poll(kMin, kDarkB, kDarkP, kDarkA);
    CHECK(gPanelDayReady);
    CHECK_NUM(gPanelDayLoadTries, 1);
    CHECK_NUM(gOpens, 3);
    CHECK_NUM(gStats, 3);
    CHECK_NUM(gWrites, 0);
  }
  // ... and so does one where only the copy's .tmp is there.
  start();
  wipeFlash();
  putTmp(owing);
  gOpensToFail = 1;
  gOpenErrno = EIO;
  CHECK(!panelDayReady());
  CHECK_NUM(gStats, 1);
  CHECK_NUM(gPanelDayLoadTries, 1);
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(tmpFlash(), owing);
  // An open that says "no such file" of a copy that the look before it found leaves the copy
  // unread: one of the two answers is wrong (tankalarm_posix_fopen_stored()). The next poll reads
  // it.
  start();
  putFlash(owing);
  gOpensToFail = 1;
  gOpenErrno = ENOENT;
  CHECK(!panelDayReady());
  CHECK_NUM(gOpens, 1);
  CHECK_NUM(gStats, 1);
  CHECK_NUM(gOpenFiles, 0);
  CHECK_NUM(gPanelDayLoadTries, 1);
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gWrites, 0);
  poll(kMin, 12.5f, 0.4f, kDarkA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gOpens, 2);
  CHECK_NUM(gOpenFiles, 0);
  CHECK_NUM(gPanelWatch.darkSec(), 93600);
  CHECK(gPanelWatch.alert());
  CHECK(gSerial.find("Solar panel: restored, 1560 min of the day so far, 26 h without steady sun (alarm on)\n") !=
        std::string::npos);
  CHECK_NUM(gNotes.size(), 1);
  // A look that fails leaves the copy unread, and nothing is opened.
  start();
  putFlash(owing);
  gStatErrno = EIO;
  CHECK(!panelDayReady());
  CHECK_NUM(gOpens, 0);
  CHECK_NUM(gStats, 1);
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gWrites, 0);
  // A copy in its .tmp alone (its very first write stopped before the rename) is read from there,
  // and the next write takes the copy's place.
  start();
  wipeFlash();
  putTmp(owing);
  CHECK(panelDayReady());
  CHECK_NUM(gOpens, 2);
  CHECK_NUM(gStats, 2);
  CHECK_NUM(gOpenFiles, 0);
  CHECK_NUM(gPanelDayLoadTries, 0);
  CHECK(gSerial.find("Only in its .tmp, which could not be renamed; read from there: /cfg/panel_day.json\n"
                     "Solar panel: restored, 1560 min of the day so far, 26 h without steady sun (alarm on)\n") == 0);
  CHECK_NUM(gPanelWatch.darkSec(), 93600);
  CHECK(gPanelWatch.owed().event != panelday::EVENT_NONE);
  CHECK(savePanelDay());
  CHECK_NUM(gWrites, 1);
  CHECK(flash().find("\"dark\":93600,\"al\":1,") != std::string::npos);
  CHECK_TEXT(tmpFlash(), "(none)");
  // ... an empty one alone is no copy (the first write stopped before anything was in it) ...
  start();
  wipeFlash();
  putTmp("");
  CHECK(panelDayReady());
  CHECK_NUM(gOpens, 2);
  CHECK_NUM(gStats, 2);
  CHECK_NUM(gOpenFiles, 0);
  CHECK_TEXT(gSerial, "");
  // ... and one that opens and does not read is kept and tried again: the next poll reads it.
  start();
  wipeFlash();
  putTmp(owing);
  gReadsToFail = 1;
  CHECK(!panelDayReady());
  CHECK_NUM(gOpens, 2);
  CHECK_NUM(gStats, 2);  // the look before the open, and the one after the copy's "no such file"
  CHECK_NUM(gOpenFiles, 0);
  CHECK_NUM(gPanelDayLoadTries, 1);
  CHECK_TEXT(gSerial, "Solar panel: the flash copy could not be read just now; it is kept and tried again\n");
  poll(kMin, 12.5f, 0.4f, kDarkA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gOpens, 4);
  CHECK_NUM(gOpenFiles, 0);
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json, whole);
  }
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(tmpFlash(), "(none)");
  CHECK(flash().find("\"dark\":93600,\"al\":1,") != std::string::npos);
  // A look that fails and does not say why leaves the copy unread too.
  start();
  putFlash(owing);
  gStatErrno = 0;
  errno = ENOENT;  // an older one, which the look did not set
  CHECK(!panelDayReady());
  CHECK_NUM(gOpens, 0);
  // Without storage nothing is kept, and nothing is asked.
  start();
  putFlash(owing);
  gStorage = false;
  gOpensToFail = 1;
  CHECK(panelDayReady());
  CHECK_NUM(gOpens, 0);
  CHECK_NUM(gPanelWatch.darkSec(), 0);

  // A copy that never reads is given up at the fifth try: one at the start, then one at each
  // solar poll, also at a poll that failed.
  start();
  putFlash(owing);
  gOpensToFail = 100;
  CHECK(!panelDayReady());
  failedPoll(kMin);
  CHECK_NUM(gPanelDayLoadTries, 2);
  poll(2 * kMin, kSunB, kSunP, kSunA);
  poll(3 * kMin, kSunB, kSunP, kSunA);
  CHECK(!gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 4);
  CHECK_NUM(gOpens, 4);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gWrites, 0);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_TEXT(flash(), owing);
  CHECK_NUM(gSerialLogs.size(), 1);  // said once so far
  poll(4 * kMin, kSunB, kSunP, kSunA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, PANEL_DAY_LOAD_TRIES);
  CHECK_NUM(gPanelDayLoadTries, 5);
  CHECK_NUM(gOpens, 5);
  CHECK_NUM(gSerialLogs.size(), 2);
  if (gSerialLogs.size() == 2) {
    CHECK_TEXT(gSerialLogs[1], kGivenUp);
  }
  CHECK_TEXT(gSerial, "Solar panel: the flash copy could not be read just now; it is kept and tried again\n"
                      "Solar panel: the flash copy could not be read, so its day starts from nothing\n");
  // The watch starts from nothing, with the poll of that try as its first.
  CHECK(!gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gNotes.size(), 0);
  // ... and it took the copy's place at once, as it was before that poll (the third reading:
  // left on flash until the next write that is due, the copy could read at a later start).
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");
  CHECK_NUM(gPanelDayCopyDarkSec, 0);
  poll(5 * kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.today().seenSec, 60);
  CHECK_NUM(gOpens, 5);  // the copy is not asked for again
  CHECK_NUM(gWrites, 1);
  CHECK(savePanelDay());
  // (A minute of sun is not steady sun yet, so the time without it runs: "dark" is 60.)
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":60,\"sun\":60,\"vMax\":18.4,\"wMax\":39.6,\"dark\":60,\"al\":0,\"rep\":0,\"dSun\":0}");

  // One reason after another: the copy is read at the try that works, here the fifth.
  start();
  putFlash(owing);
  gOpensToFail = 2;
  CHECK(!panelDayReady());
  failedPoll(kMin);
  gReadsToFail = 1;
  failedPoll(2 * kMin);
  heapLeft(0);
  failedPoll(3 * kMin);
  heapLeft(-1);
  CHECK(!gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 4);
  CHECK_TEXT(flash(), owing);
  failedPoll(4 * kMin);
  CHECK(gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 4);
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.darkSec(), 93600);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);  // a poll that failed does not send it
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gSerialLogs.size(), 2);  // "not read yet" once, and the alarm that is still to send
  CHECK_NUM(gOpenFiles, 0);
  poll(5 * kMin, 12.5f, 0.4f, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json, whole);
  }

  // A copy that is damaged is not waited for: the watch starts from nothing at once, as before.
  start();
  putFlash("garbage");
  CHECK(panelDayReady());
  CHECK_NUM(gPanelDayLoadTries, 0);
  CHECK_NUM(gOpens, 1);
  poll(kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gOpens, 1);
  wipeFlash();
}

// How many lines of the serial log say `text`.
static int logsSaying(const std::string &text) {
  int count = 0;
  for (const std::string &line : gSerialLogs) {
    if (line == text) {
      ++count;
    }
  }
  return count;
}

// A daily report goes by while the flash copy is still to be read (the fourth check). The report
// has no figures of the panel, as the watch holds none, and it ends the day all the same: when
// the copy reads, its day is ended there, unsent, with one write (none for a day that holds
// nothing), and the time without sun and the alarm stay. Before, the copy's day was the day
// under way from then on and went out with the next report: after the reports that a charger
// that was not polled had let go by, as part of a day weeks later.
// LittleFS v1 right after a file call that failed (the stand-ins' gEarlierFolder): the next call
// that looks into the folder can be answered from the folder as it was one change earlier, with
// the copy as it was one save earlier or with no copy. The loader looks at the folder before it
// opens the copy (tankalarm_posix_fopen_stored()), so that call is the look, whose answer only
// chooses between the copy and its .tmp, and the open that follows is answered from the folder as
// it is. Nor does anything look at the folder after an open that failed: a copy that did not open
// is unread, and the next try begins with a look again.
static void testCopyAfterAFailedCall() {
  const char *const kFirst = "Solar panel: flash copy not read yet, trying again";
  // The copy saved last: 26 hours without sun, with the alarm still to send.
  start();
  wipeFlash();
  polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  const std::string owing = gNotes.empty() ? "" : gNotes[0].flashThen;
  CHECK(owing.find("\"dark\":93600,\"al\":1,") != std::string::npos);
  // The one saved before it: 20 hours without sun, no alarm yet.
  const std::string older =
      "{\"ver\":1,\"seen\":72000,\"sun\":0,\"vMax\":0.3,\"wMax\":0,\"dark\":72000,\"al\":0,\"rep\":0,\"dV\":0.3,\"dSun\":0}";

  // A read of the copy fails at the start. The try at the next poll is the next file call, and the
  // folder one change earlier holds the older copy, or no copy (its first save was that change).
  for (int earlier = 0; earlier < 2; ++earlier) {
    start();
    putFlash(owing);
    gEarlierFolder = true;
    gEarlierCopy = earlier == 0 ? older : "(none)";
    gReadsToFail = 1;
    CHECK(!panelDayReady());  // setup()
    CHECK_NUM(gPanelDayLoadTries, 1);
    CHECK(gLastCallFailed);
    poll(kMin, 12.5f, 0.4f, kDarkA);
    CHECK(gPanelDayReady);
    CHECK_NUM(gPanelDayLoadTries, 1);
    CHECK_NUM(gOpensRightAfterAFailure, 0);
    CHECK(gPanelWatch.alert());
    CHECK_NUM(gPanelWatch.darkSec(), 93600);
    CHECK_NUM(gNotes.size(), 1);  // the alarm that was still to send
    CHECK(gSerialLogs.size() >= 2);
    if (gSerialLogs.size() >= 2) {
      CHECK_TEXT(gSerialLogs[0], kFirst);
      CHECK_TEXT(gSerialLogs[1], "Solar panel: alarm from before the restart still to send");
    }
    CHECK_NUM(gWrites, 1);  // the write after the note, with the copy that was saved last in it
    CHECK(flash().find("\"dark\":93600,\"al\":1,") != std::string::npos);
  }

  // The file call before the start's first try failed (another file's): the try is the next call.
  for (int earlier = 0; earlier < 2; ++earlier) {
    start();
    putFlash(owing);
    gEarlierFolder = true;
    gEarlierCopy = earlier == 0 ? older : "(none)";
    gLastCallFailed = true;
    CHECK(panelDayReady());
    CHECK_NUM(gOpensRightAfterAFailure, 0);
    CHECK_NUM(gPanelDayLoadTries, 0);
    CHECK(gPanelWatch.alert());
    CHECK_NUM(gPanelWatch.darkSec(), 93600);
    CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  }

  // The copy's open fails, and the folder one change earlier has no copy: the copy is unread, and
  // nothing looks at the folder after the open, so no "not there" of that folder can settle it as
  // no copy (which the next write would then go over). The next poll reads it.
  start();
  putFlash(owing);
  gEarlierFolder = true;
  gEarlierCopy = "(none)";
  gOpensToFail = 1;
  gOpenErrno = EIO;
  CHECK(!panelDayReady());
  CHECK_NUM(gPanelDayLoadTries, 1);
  CHECK_NUM(gStats, 1);  // the look before the open
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_TEXT(flash(), owing);
  poll(kMin, 12.5f, 0.4f, kDarkA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gOpensRightAfterAFailure, 0);
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.darkSec(), 93600);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(flash().find("\"dark\":93600,\"al\":1,") != std::string::npos);
  // ... and so for a look that fails: the next poll's look is the call after it.
  start();
  putFlash(owing);
  gEarlierFolder = true;
  gEarlierCopy = older;
  gStatErrno = EIO;
  CHECK(!panelDayReady());
  gStatErrno = -1;
  CHECK_NUM(gOpens, 0);
  poll(kMin, 12.5f, 0.4f, kDarkA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gOpensRightAfterAFailure, 0);
  CHECK_NUM(gPanelWatch.darkSec(), 93600);
  CHECK_NUM(gNotes.size(), 1);

  // A copy that the folder as it is holds only in its .tmp (its first save stopped before the
  // rename), after a read that failed: the look right after the failure may find the older copy
  // or none; the open after it finds no copy and the .tmp is read.
  for (int earlier = 0; earlier < 2; ++earlier) {
    start();
    wipeFlash();
    putTmp(owing);
    gEarlierFolder = true;
    gEarlierCopy = earlier == 0 ? older : "(none)";
    gLastCallFailed = true;
    CHECK(!panelDayReady() == (earlier == 0));
    if (earlier == 0) {
      // The look said "there" (the earlier folder's), and the open that followed said "no such
      // file": one of the two answers is wrong, and the copy is tried again at the next poll.
      CHECK_NUM(gPanelDayLoadTries, 1);
      poll(kMin, 12.5f, 0.4f, kDarkA);
      CHECK(gPanelDayReady);
    }
    CHECK_NUM(gOpensRightAfterAFailure, 0);
    CHECK_NUM(gPanelWatch.darkSec(), 93600);
    CHECK(gPanelWatch.alert());
  }
  start();
}

static void testCopyReadsAfterAReport() {
  const char *const kEmptyDay = "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}";
  const char *const kUnsentLine = "Solar panel: a daily report went by before the flash copy was read, so its day ends unsent\n";
  const std::string kUnsentLog = "Solar panel: flash copy read after a report, its day ends unsent";
  const std::string whole =
      "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":26,"
      "\"avMax\":0.4,\"bv\":12.5,\"av\":0.4,\"ic\":0,\"se\":true}";
  // A copy from 26 hours without sun, with the alarm still to send.
  start();
  wipeFlash();
  polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  const std::string owing = gNotes.empty() ? "" : gNotes[0].flashThen;
  CHECK_TEXT(dayOf(owing), "{\"ver\":1,\"seen\":93600,\"sun\":0,\"vMax\":0.3,\"wMax\":0,\"dark\":93600,\"al\":1,\"rep\":0,\"dSun\":0,"
                    "\"ev\":1,\"evD\":93600,\"evV\":0.3,\"evS\":0}");

  // The charger is polled, and the report falls between two tries: it is no try itself, has no
  // figures, ends nothing and writes nothing.
  start();
  putFlash(owing);
  gOpensToFail = 1;
  CHECK(!panelDayReady());  // setup()
  CHECK(!gPanelDayReportPassed);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1}}");
  finishPanelDay();
  CHECK(gPanelDayReportPassed);
  CHECK(!gPanelDayReady);
  CHECK_NUM(gOpens, 1);
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(flash(), owing);
  // The next poll reads the copy. Its 1560 minutes ended with that report and are dropped; the 26
  // hours without sun and the alarm are the copy's, and the alarm that was still to send goes
  // out with this poll's readings. Two writes: the day ended, with the alarm still owed, and
  // then the watch without it.
  poll(kMin, 12.5f, 0.4f, kDarkA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gOpens, 2);
  CHECK_TEXT(gSerial, std::string("Solar panel: the flash copy could not be read just now; it is kept and tried again\n"
                                  "Solar panel: restored, 1560 min of the day so far, 26 h without steady sun (alarm on)\n"
                                  "Solar panel: an alarm from before the restart is still to send\n") +
                          kUnsentLine + "Solar panel: no steady sun for 26 h (panel 0.40V at most, battery 12.50V)\n");
  CHECK_NUM(logsSaying(kUnsentLog), 1);
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.darkSec(), 93600);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json, whole);
    CHECK_TEXT(dayOf(gNotes[0].flashThen), "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":93600,\"al\":1,\"rep\":0,\"dSun\":0,"
                                    "\"ev\":1,\"evD\":93600,\"evV\":0.3,\"evS\":0}");
  }
  CHECK_NUM(gWrites, 2);
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0.4,\"wMax\":0,\"dark\":93600,\"al\":1,\"rep\":0,\"dSun\":0}");
  // The next report has the minutes since, and nothing of the day before it.
  poll(2 * kMin, kDarkB, kDarkP, kDarkA);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":1,\"sun\":0,\"vMax\":0.4,\"wMax\":0,\"dark\":26}}}");
  CHECK_NUM(gOpens, 2);

  // A copy whose day holds nothing (it was written at a day's end) has nothing to end: no write,
  // nothing said, and its three hours without sun are back.
  start();
  wipeFlash();
  polls(kMin, kMin, 181, kDarkB, kDarkP, kDarkA);
  finishPanelDay();
  CHECK_NUM(gWrites, 1);
  const std::string ended = flash();
  CHECK_TEXT(dayOf(ended), "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":10800,\"al\":0,\"rep\":0,\"dV\":0.3,\"dSun\":0}");
  start();
  gOpensToFail = 1;
  CHECK(!panelDayReady());
  finishPanelDay();
  poll(kMin, kDarkB, kDarkP, kDarkA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gPanelWatch.darkSec(), 10800);
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(flash(), ended);
  CHECK(gSerial.find("unsent") == std::string::npos);
  CHECK_NUM(logsSaying(kUnsentLog), 0);
  // A day that holds readings and no time is a day all the same (its one poll stood for none),
  // and ends too.
  start();
  putFlash("{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":17.5,\"wMax\":20,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");
  gOpensToFail = 1;
  CHECK(!panelDayReady());
  finishPanelDay();
  poll(kMin, kDarkB, kDarkP, kDarkA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flashDay(), kEmptyDay);
  CHECK(gPanelWatch.today().panelMaxV < 1.0f);  // this poll's 0.3 V, not the copy's 17.5 V
  // Nor has a copy that this version does not read: it is left as it is until a write is due.
  start();
  putFlash("garbage");
  gOpensToFail = 1;
  CHECK(!panelDayReady());
  finishPanelDay();
  poll(kMin, kSunB, kSunP, kSunA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(flashDay(), "garbage");

  // Ten hours of sun, the copy at 6 hours: 359 minutes of the day.
  start();
  wipeFlash();
  polls(kMin, kMin, 601, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 1);
  const std::string copy = flash();
  CHECK(copy.find("\"seen\":21540,\"sun\":21540,") != std::string::npos);

  // The charger is not polled, and the copy does not open at the start nor at the two daily
  // reports after it: with its library not started (the reports have their solar block), and
  // with monitoring switched off. Then polls come (a new configuration begins the library, or
  // switches monitoring on), at night. The first of them reads the copy: its day ended with
  // those reports. The first report after that has its own day and no more: ten hours of night
  // and fourteen of sun. (Before: 1798 minutes, 1199 of them with sun.)
  for (int way = 0; way < 2; ++way) {
    start();
    putFlash(copy);
    gSolarManager.on = false;
    gConfig.solarCharger.enabled = way == 0;
    gOpensToFail = 3;
    CHECK(!panelDayReady());
    for (int report = 0; report < 2; ++report) {
      gMillis += 24UL * kHour;
      CHECK_TEXT(daily(way == 0), way == 0 ? "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1}}" : "{\"c\":\"dev:860000000000001\"}");
      finishPanelDay();
    }
    CHECK(!gPanelDayReady);
    CHECK_NUM(gPanelDayLoadTries, 3);
    CHECK_NUM(gOpens, 3);
    CHECK_NUM(gWrites, 0);
    CHECK_TEXT(flash(), copy);
    gSolarManager.on = true;
    gConfig.solarCharger.enabled = true;
    unsigned long ms = gMillis + kMin;
    poll(ms, kDarkB, kDarkP, kDarkA);
    CHECK(gPanelDayReady);
    CHECK_NUM(gPanelDayLoadTries, 3);
    CHECK_NUM(gOpens, 4);
    CHECK(gSerial.find("Solar panel: restored, 359 min of the day so far, 0 h without steady sun\n") != std::string::npos);
    CHECK(gSerial.find(kUnsentLine) != std::string::npos);
    CHECK_NUM(gWrites, 1);
    CHECK_TEXT(flashDay(), kEmptyDay);
    ms = polls(ms + kMin, kMin, 599, kDarkB, kDarkP, kDarkA);
    ms = polls(ms + kMin, kMin, 840, kSunB, kSunP, kSunA);
    CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":1439,\"sun\":840,\"vMax\":18.4,\"wMax\":39.6}}}");
  }

  // A copy that is given up after a report went by is written over as ever, once.
  start();
  putFlash(copy);
  gOpensToFail = 100;
  CHECK(!panelDayReady());
  finishPanelDay();
  polls(kMin, kMin, 4, kSunB, kSunP, kSunA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 5);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flashDay(), kEmptyDay);
  CHECK(gSerial.find("unsent") == std::string::npos);
  gOpensToFail = 0;

  // The write of the day's end fails: the watch's day is ended all the same, the copy still has
  // its own and is not known, and the next write is the next one that is due, 6 hours after
  // that try. It has the new day alone.
  start();
  putFlash(copy);
  gOpensToFail = 1;
  CHECK(!panelDayReady());
  finishPanelDay();
  gWritesToFail = 1;
  poll(kMin, kSunB, kSunP, kSunA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flash(), copy);
  CHECK_NUM(gPanelDayCopyDarkSec, PANEL_DAY_COPY_UNKNOWN);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  unsigned long ms = polls(2 * kMin, kMin, 359, kSunB, kSunP, kSunA);  // to 6 hours
  CHECK_NUM(gWrites, 1);
  poll(ms + kMin, kSunB, kSunP, kSunA);  // 6 hours after the try
  CHECK_NUM(gWrites, 2);
  CHECK(flash().find("\"seen\":21600,\"sun\":21600,") != std::string::npos);
  // ... and where the charger is not polled, the report at which the copy read makes one more
  // try for a copy that is not known, as it does when a copy is given up.
  start();
  putFlash(copy);
  gSolarManager.on = false;
  gOpensToFail = 2;
  CHECK(!panelDayReady());
  finishPanelDay();
  CHECK(!gPanelDayReady);
  CHECK_NUM(gWrites, 0);
  gWritesToFail = 1;
  finishPanelDay();
  CHECK(gPanelDayReady);
  CHECK(panelday::empty(gPanelWatch.today()));
  CHECK_NUM(gWrites, 2);
  CHECK_TEXT(flashDay(), kEmptyDay);
  finishPanelDay();
  CHECK_NUM(gWrites, 2);

  // Only the run that made the report knows of it. After a restart while the copy is still to be
  // read, the copy's day is the one under way again, as after any restart.
  start();
  putFlash(copy);
  gOpensToFail = 1;
  CHECK(!panelDayReady());
  finishPanelDay();
  CHECK(gPanelDayReportPassed);
  start();  // the restart: the mark is at the sketch's first value again, which main() checks
  CHECK(panelDayReady());
  CHECK_NUM(logsSaying(kUnsentLog), 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 21540);
  CHECK_NUM(gWrites, 0);
  // A copy that reads at the start is not touched by the reports after it, whatever they mark:
  // the day under way is the report's, and ends with it, sent.
  start();
  CHECK(panelDayReady());
  polls(kMin, kMin, 61, kSunB, kSunP, kSunA);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":419,\"sun\":419,\"vMax\":18.4,\"wMax\":39.6}}}");
  finishPanelDay();
  CHECK(gPanelDayReportPassed);
  CHECK_NUM(gWrites, 1);
  polls(62 * kMin, kMin, 60, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.today().seenSec, 3600);
  CHECK_NUM(gWrites, 1);
  wipeFlash();
  CHECK_NUM(gOpenFiles, 0);
}

// No flash, a write that fails, and no memory: nothing is written, and it is tried again 6 hours on.
static void testSaveFails() {
  start();
  wipeFlash();
  gStorage = false;
  panelDayReady();
  polls(kMin, kMin, 200, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 0);
  CHECK(!savePanelDay());
  CHECK_TEXT(flashDay(), "(none)");
  CHECK_NUM(gPanelWatch.today().seenSec, 11940);  // the watch goes on in RAM
  // ... and a copy is not read without it.
  putFlash("{\"ver\":1,\"seen\":7200,\"sun\":3600,\"vMax\":18.4,\"wMax\":39.6,\"dark\":600,\"al\":0,\"rep\":0,\"dSun\":0}");
  start();
  gStorage = false;
  panelDayReady();
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_TEXT(gSerial, "");

  // Two writes that fail: tried at 6 h and 12 h, and not in between, written at 18 h.
  start();
  wipeFlash();
  gWritesToFail = 2;
  polls(kMin, kMin, 719, kSunB, kSunP, kSunA);  // to 11 h 59 min
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flashDay(), "(none)");
  polls(720 * kMin, kMin, 360, kSunB, kSunP, kSunA);  // to 17 h 59 min
  CHECK_NUM(gWrites, 2);
  CHECK_TEXT(flashDay(), "(none)");
  poll(1080 * kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 3);
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":64740,\"sun\":64740,\"vMax\":18.4,\"wMax\":39.6,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");

  // The copy's writes fail when the alarm is due: the alarm goes out all the same, once.
  start();
  wipeFlash();
  polls(kMin, kMin, 1560, kDarkB, kDarkP, kDarkA);
  int writesBefore = gWrites;
  gWritesToFail = 2;
  poll(1561 * kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK_NUM(gWrites, writesBefore + 2);
  CHECK(flash().find("\"al\":0") != std::string::npos);  // the copy of 24 h, from before the alarm
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].flashThen.find("\"al\":0") != std::string::npos);
  }
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  poll(1562 * kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  // Only the write before the note fails: the one after it lands, without the alarm in it.
  start();
  wipeFlash();
  polls(kMin, kMin, 1560, kDarkB, kDarkP, kDarkA);
  writesBefore = gWrites;
  gWritesToFail = 1;
  poll(1561 * kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK_NUM(gWrites, writesBefore + 2);
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":93600,\"sun\":0,\"vMax\":0.3,\"wMax\":0,\"dark\":93600,\"al\":1,\"rep\":0,\"dSun\":0}");

  // No memory for the copy: not written, not even in part.
  start();
  wipeFlash();
  polls(kMin, kMin, 30, kSunB, kSunP, kSunA);
  for (long left = 0; left < 8; ++left) {
    heapLeft(left);
    const bool saved = savePanelDay();
    const long failed = gAlloc.failed;
    heapLeft(-1);
    if (failed > 0) {
      CHECK(!saved);
      CHECK_TEXT(flashDay(), "(none)");
    } else {
      CHECK(saved);
      CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":1740,\"sun\":1740,\"vMax\":18.4,\"wMax\":39.6,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");
      wipeFlash();
    }
  }
}

// No memory for the alarm note: no note that lacks a part goes out. The whole note, or none,
// and then the watch keeps owing the alarm and the next poll sends it.
static void testNoteWithoutMemory() {
  const std::string whole =
      "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":26,"
      "\"avMax\":0.3,\"bv\":12.6,\"av\":0.3,\"ic\":0,\"se\":true}";
  int wholeNotes = 0, none = 0;
  for (long left = 0; left < 8; ++left) {
    start();
    wipeFlash();
    polls(kMin, kMin, 1560, kDarkB, kDarkP, kDarkA);
    gStorage = false;  // so that only the note takes memory
    heapLeft(left);
    poll(1561 * kMin, kDarkB, kDarkP, kDarkA);
    const long failed = gAlloc.failed;
    heapLeft(-1);
    CHECK(gPanelWatch.alert());
    if (failed > 0) {
      ++none;
      CHECK_NUM(gNotes.size(), 0);
      CHECK_NUM(gSerialLogs.size(), 0);  // nor does the log say it went
      CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
      // Still no memory at the next poll: still owed, still nothing sent or logged.
      heapLeft(left);
      poll(1562 * kMin, kDarkB, kDarkP, kDarkA);
      heapLeft(-1);
      CHECK_NUM(gNotes.size(), 0);
      CHECK_NUM(gSerialLogs.size(), 0);
      CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
      // With memory again, the poll after that sends it, as the alarm said it.
      poll(1563 * kMin, kDarkB, kDarkP, kDarkA);
      CHECK_NUM(gNotes.size(), 1);
      if (gNotes.size() == 1) {
        CHECK_TEXT(gNotes[0].json, whole);
      }
      CHECK_NUM(gSerialLogs.size(), 1);
    } else {
      ++wholeNotes;
      CHECK_NUM(gNotes.size(), 1);
      if (gNotes.size() == 1) {
        CHECK_TEXT(gNotes[0].json, whole);
      }
    }
    CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
    // Once sent, it is not sent again.
    poll(1564 * kMin, kDarkB, kDarkP, kDarkA);
    CHECK_NUM(gNotes.size(), 1);
  }
  CHECK(wholeNotes > 0);
  CHECK(none > 0);

  // With the flash there: the copy written when the note could not be made owes the alarm, so
  // a restart before the next poll does not lose it either.
  start();
  wipeFlash();
  polls(kMin, kMin, 1560, kDarkB, kDarkP, kDarkA);
  int writes = gWrites;
  gWritesToFail = 0;
  // The copy takes its memory first: find a budget that lets the copy through and not the note.
  bool found = false;
  for (long left = 1; left < 16 && !found; ++left) {
    start();
    wipeFlash();
    polls(kMin, kMin, 1560, kDarkB, kDarkP, kDarkA);
    writes = gWrites;
    heapLeft(left);
    poll(1561 * kMin, kDarkB, kDarkP, kDarkA);
    heapLeft(-1);
    if (gNotes.empty() && flash().find("\"ev\":1,") != std::string::npos) {
      found = true;
      CHECK_NUM(gWrites, writes + 1);
      CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
      const std::string owing = flash();
      start();
      panelDayReady();
      CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
      poll(kMin, kDarkB, kDarkP, kDarkA);
      CHECK_NUM(gNotes.size(), 1);
      if (gNotes.size() == 1) {
        CHECK_TEXT(gNotes[0].json, whole);
        CHECK_TEXT(gNotes[0].flashThen, owing);
      }
      CHECK(flash().find("\"ev\"") == std::string::npos);
    }
  }
  CHECK(found);

  // The daily report's block without memory: the block whole, or none of it, and then the day
  // is marked as held over (finishPanelDay() keeps it for the next report). sendDailyReport()
  // calls this with a first part that has all it needs and has not overflowed. The document
  // takes its memory in pools of slots, so the block runs out of memory only where it reaches
  // from one pool into the next: the document is padded to every length around that.
  // The profile goes with the figures (the clock stands still here: the 29 minutes of polls lie
  // across 16:00, and the half hour before it is the one of them that is held: it counts whole in
  // the energy, at the power that its polls read, 19.8 Wh). Its text is
  // copied into the document, which takes memory of its own: where the figures had theirs and
  // the profile did not, the figures go out again with it. The heap allows a few more allocations
  // at each turn, so that every one of them is the one that fails somewhere.
  start();
  wipeFlash();
  polls(kMin, kMin, 30, kSunB, kSunP, kSunA);
  int wholeBlocks = 0, heldOver = 0, profileOnly = 0;
  const std::string panelWhole = ",\"panel\":{\"seen\":29,\"sun\":29,\"vMax\":18.4,\"wMax\":39.6,\"wh\":19.8,\"pk\":39.6,"
                                 "\"prof\":\"-------------------------------9----------------\"}}}";
  for (int allow = 0; allow <= 3; ++allow) {
    for (int pad = 0; pad <= ARDUINOJSON_POOL_CAPACITY + 8; ++pad) {
      gPanelDayHeldOver = false;
      gSerialLogs.clear();
      // Two documents made alike: the first has only the day's figures written into it, as
      // before there was a profile, to tell where those alone would have had their memory.
      bool dayFits = false;
      for (int run = 0; run < 2; ++run) {
        TestJsonDocument doc;
        JsonArray padding = doc["pad"].to<JsonArray>();
        for (int i = 0; i < pad; ++i) {
          padding.add(i);
        }
        doc["solar"]["commOk"] = 1;
        CHECK(!doc.overflowed());
        std::string was;
        serializeJson(doc, was);
        heapLeft(allow);
        if (run == 0) {
          JsonObject solar = doc["solar"].as<JsonObject>();
          panelday::writeDay(gPanelWatch.today(), gPanelWatch.alert(), gPanelWatch.darkSec(),
                             solar["panel"].to<JsonObject>());
          dayFits = !doc.overflowed();
          heapLeft(-1);
          continue;
        }
        appendPanelDayToDaily(doc, reportTime());
        const long failed = gAlloc.failed;
        heapLeft(-1);
        std::string is;
        serializeJson(doc, is);
        if (failed > 0) {
          ++heldOver;
          if (dayFits) {
            ++profileOnly;
          }
          CHECK(doc.overflowed());
          CHECK_TEXT(is, was);  // not a field of the block is left in the report
          CHECK(gPanelDayHeldOver);
          CHECK_NUM(gSerialLogs.size(), 1);
          if (gSerialLogs.size() == 1) {
            CHECK_TEXT(gSerialLogs[0], "Solar panel: day's figures held over, out of memory");
          }
        } else {
          ++wholeBlocks;
          CHECK(dayFits);
          CHECK(!doc.overflowed());
          CHECK_TEXT(is, was.substr(0, was.size() - 2) + panelWhole);
          CHECK(!gPanelDayHeldOver);
          CHECK_NUM(gSerialLogs.size(), 0);
        }
      }
    }
  }
  CHECK(wholeBlocks > 0);
  CHECK(heldOver > 0);
  CHECK(profileOnly > 0);
  // A document that had overflowed before (which sendDailyReport() does not come here with: it
  // gives such a first part up) gets no block either, also with memory there again: whether a
  // block is whole could not be told in it.
  {
    gPanelDayHeldOver = false;
    gSerialLogs.clear();
    TestJsonDocument doc;
    doc["solar"]["commOk"] = 1;
    heapLeft(0);
    JsonArray padding = doc["pad"].to<JsonArray>();
    for (int i = 0; i < 2 * ARDUINOJSON_POOL_CAPACITY && !doc.overflowed(); ++i) {
      padding.add(i);
    }
    heapLeft(-1);
    CHECK(doc.overflowed());
    std::string was;
    serializeJson(doc, was);
    appendPanelDayToDaily(doc, reportTime());
    std::string is;
    serializeJson(doc, is);
    CHECK_TEXT(is, was);
    CHECK(is.find("\"solar\":{\"commOk\":1}") != std::string::npos);
    CHECK(gPanelDayHeldOver);
    CHECK_NUM(gSerialLogs.size(), 1);
  }
  // Nothing is held over where there is nothing to carry: a day without any time yet, or a
  // report without a solar block.
  gPanelDayHeldOver = false;
  CHECK_TEXT(withoutProfile(daily(false)), "{\"c\":\"dev:860000000000001\"}");
  CHECK(!gPanelDayHeldOver);
  start();
  wipeFlash();
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1}}");
  CHECK(!gPanelDayHeldOver);

  // What becomes of a day that was held over: finishPanelDay() leaves it as it is, once, and
  // writes nothing. The polls after it add to the same day, and the next report that has room
  // carries the two as one and ends it.
  start();
  wipeFlash();
  unsigned long ms = polls(kMin, kMin, 30, kSunB, kSunP, kSunA);
  {
    TestJsonDocument doc;
    doc["solar"]["commOk"] = 1;
    heapLeft(0);
    JsonArray padding = doc["pad"].to<JsonArray>();
    for (int i = 0; i < 2 * ARDUINOJSON_POOL_CAPACITY && !doc.overflowed(); ++i) {
      padding.add(i);
    }
    heapLeft(-1);
    appendPanelDayToDaily(doc, reportTime());
  }
  CHECK(gPanelDayHeldOver);
  writes = gWrites;
  finishPanelDay();
  CHECK(!gPanelDayHeldOver);
  CHECK(!gPanelDayReportPassed);
  CHECK_NUM(gWrites, writes);
  CHECK_NUM(gPanelWatch.today().seenSec, 29 * 60);
  CHECK_NUM(gPanelWatch.today().sunSec, 29 * 60);
  ms = polls(ms + kMin, kMin, 31, kDarkB, kDarkP, kDarkA);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":60,\"sun\":29,\"vMax\":18.4,\"wMax\":39.6}}}");
  CHECK(!gPanelDayHeldOver);
  finishPanelDay();
  CHECK(gPanelDayReportPassed);
  CHECK_NUM(gWrites, writes + 1);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":1860,\"al\":0,\"rep\":0,\"dSun\":0}");
}

// Steady sun ends a night. That is no event while the alarm is off, and the copy goes to flash
// at once all the same: a restart later in the day must not bring the night back from a copy
// made at night, or the night after adds to it, up to the alarm of a panel that is well.
static void testRestartAfterTheMorningsSun() {
  start();
  wipeFlash();
  // A night of 14 hours: copies at 6 and at 12 hours.
  unsigned long ms = polls(kMin, kMin, 841, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 50400);
  CHECK_NUM(gWrites, 2);
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":43140,\"sun\":0,\"vMax\":0.3,\"wMax\":0,\"dark\":43140,\"al\":0,\"rep\":0,\"dV\":0.3,\"dSun\":0}");
  // The morning. Ten polls with sun are not steady sun yet, and write nothing ...
  ms = polls(ms + kMin, kMin, 10, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.darkSec(), 51000);
  CHECK_NUM(gWrites, 2);
  // ... the eleventh is: the 14 hours are over, and the copy says so at once, without a note.
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gWrites, 3);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gSerialLogs.size(), 0);
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":51060,\"sun\":660,\"vMax\":18.4,\"wMax\":39.6,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");
  // Sun for three hours more. Nothing is written: the 6 hours count from the morning's write.
  ms = polls(ms + kMin, kMin, 180, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 3);
  CHECK_NUM(gPanelWatch.darkSec(), 0);

  // The client restarts in the afternoon. What comes back is the morning, not the night.
  start();
  panelDayReady();
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 51060);
  CHECK_TEXT(gSerial, "Solar panel: restored, 851 min of the day so far, 0 h without steady sun\n");
  // The evening and a night of 14 hours, and the next morning's sun: no alarm. (From the copy
  // of the night before, 12 hours, the alarm came 14 hours into this night.)
  ms = polls(kMin, kMin, 841, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 50400);
  CHECK_NUM(gNotes.size(), 0);
  CHECK(!gPanelWatch.alert());
  ms = polls(ms + kMin, kMin, 11, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gNotes.size(), 0);
  CHECK(flash().find("\"dark\":0,\"al\":0,") != std::string::npos);

  // A time without steady sun of under two hours that the sun ends is not written for: broken
  // weather ends one many times a day, and each write wears the flash. (The copy is one that
  // holds a night, so that the length of the time that ends is all that decides here; see
  // testWritesForTheSunsReturn() for the copy's part.)
  const char *const kNightCopy =
      "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":36000,\"al\":0,\"rep\":0,\"dV\":0.3,\"dSun\":0}";
  start();
  putFlash(kNightCopy);
  panelDayReady();
  ms = polls(kMin, kMin, 11, kSunB, kSunP, kSunA);        // the morning's sun, steady at the eleventh poll
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gWrites, 1);
  gWritesToFail = 1;
  CHECK(!savePanelDay());                                 // a write that fails: the copy is not known now
  CHECK_NUM(gWrites, 2);
  ms = polls(ms + kMin, kMin, 120, kDarkB, kDarkP, kDarkA);  // 2 h
  CHECK_NUM(gPanelWatch.darkSec(), 7200);
  ms = polls(ms + kMin, kMin, 10, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 2);
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);                          // steady: 2 h 10 min were without
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gWrites, 3);
  start();
  putFlash(kNightCopy);
  panelDayReady();
  ms = polls(kMin, kMin, 11, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 1);
  gWritesToFail = 1;
  CHECK(!savePanelDay());
  ms = polls(ms + kMin, kMin, 109, kDarkB, kDarkP, kDarkA);  // 1 h 49 min
  ms = polls(ms + kMin, kMin, 10, kSunB, kSunP, kSunA);      // 1 h 59 min, the last ten with sun
  CHECK_NUM(gPanelWatch.darkSec(), 7140);
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);                          // steady
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gWrites, 2);

  // With the alarm on, the sun's return is an event and is written as one: twice, before its
  // note and after, and not a third time for the end of the time without sun.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  ms = polls(ms + kMin, kMin, 10, kSunB, kSunP, kSunA);
  const int writesBefore = gWrites;
  poll(ms + kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  CHECK_NUM(gWrites, writesBefore + 2);

  // A morning's write that fails is not tried again at the next poll: the next write is the
  // next one that is due.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 841, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 10, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 2);
  gWritesToFail = 1;
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 3);
  CHECK(flash().find("\"dark\":43140,") != std::string::npos);  // the night's copy is still there
  ms = polls(ms + kMin, kMin, 359, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 3);
  poll(ms + kMin, kSunB, kSunP, kSunA);                         // 6 hours after the try
  CHECK_NUM(gWrites, 4);
  CHECK(flash().find("\"dark\":0,") != std::string::npos);
  CHECK_NUM(gOpenFiles, 0);
}

// The time without steady sun that the flash copy holds, or -1 when there is no copy.
static long flashDark() {
  const std::string text = flash();
  const size_t at = text.find("\"dark\":");
  return at == std::string::npos ? -1L : atol(text.c_str() + at + 7);
}

// The end of a long time without steady sun is written only when the flash copy still holds
// such a time (the second reading: written whatever the copy held, broken weather made a write
// of every break in the cloud, up to twelve a day). A restart brings back what the copy holds,
// so a copy that holds less than two hours of it needs no write, as a time that short needs none.
static void testWritesForTheSunsReturn() {
  // No copy on flash yet: a restart would bring nothing back, and nothing is written.
  start();
  wipeFlash();
  unsigned long ms = polls(kMin, kMin, 121, kDarkB, kDarkP, kDarkA);  // 2 h
  CHECK_NUM(gPanelWatch.darkSec(), 7200);
  ms = polls(ms + kMin, kMin, 11, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(flashDay(), "(none)");

  // What the copy holds decides, from two hours on. The copy is the one the client started from.
  for (int dark = 7199; dark <= 7200; ++dark) {
    char copy[160];
    snprintf(copy, sizeof(copy),
             "{\"ver\":1,\"seen\":7200,\"sun\":0,\"vMax\":0.3,\"wMax\":0,\"dark\":%d,\"al\":0,\"rep\":0,\"dV\":0.3,\"dSun\":0}", dark);
    start();
    putFlash(copy);
    panelDayReady();
    CHECK_NUM(gPanelWatch.darkSec(), (uint32_t)dark);
    ms = polls(kMin, kMin, 10, kSunB, kSunP, kSunA);
    CHECK_NUM(gWrites, 0);
    poll(ms + kMin, kSunB, kSunP, kSunA);  // steady sun: over two hours without it end, in the watch
    CHECK_NUM(gPanelWatch.darkSec(), 0);
    CHECK_NUM(gWrites, dark == 7200 ? 1 : 0);
    CHECK_NUM(flashDark(), dark == 7200 ? 0 : 7199);
  }

  // Broken weather. The morning's sun ends the night, which the copy holds: written.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 601, kDarkB, kDarkP, kDarkA);  // 10 hours of night, the copy at 6
  CHECK_NUM(gWrites, 1);
  CHECK_NUM(flashDark(), 21540);
  ms = polls(ms + kMin, kMin, 11, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 2);
  CHECK_NUM(flashDark(), 0);
  // Cloud for 2 h 5 min and a break of 12 minutes, twice: over two hours without steady sun end
  // each time, and the copy, which holds none of them, is left as it is.
  for (int spell = 0; spell < 2; ++spell) {
    ms = polls(ms + kMin, kMin, 125, kDarkB, kDarkP, kDarkA);
    CHECK(gPanelWatch.darkSec() >= 7200);
    ms = polls(ms + kMin, kMin, 12, kSunB, kSunP, kSunA);
    CHECK_NUM(gPanelWatch.darkSec(), 0);
    CHECK_NUM(gWrites, 2);
  }
  // The 6-hourly write, 6 hours after the morning's, falls 86 minutes into the next spell of
  // cloud. The copy then holds 86 minutes: under two hours, so the break that ends the spell, at
  // 2 h 16 min, is not written either.
  ms = polls(ms + kMin, kMin, 85, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gWrites, 2);
  ms = polls(ms + kMin, kMin, 1, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gWrites, 3);
  CHECK_NUM(flashDark(), 5160);
  CHECK_NUM(gPanelWatch.darkSec(), 5160);
  ms = polls(ms + kMin, kMin, 50, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 8160);
  ms = polls(ms + kMin, kMin, 12, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gWrites, 3);
  CHECK_NUM(flashDark(), 5160);
  // The next 6-hourly write falls 2 h 31 min into a spell: now the copy holds a long time, and
  // the break that ends it is written, at its eleventh poll.
  ms = polls(ms + kMin, kMin, 147, kSunB, kSunP, kSunA);
  ms = polls(ms + kMin, kMin, 150, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gWrites, 3);
  ms = polls(ms + kMin, kMin, 1, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gWrites, 4);
  CHECK_NUM(flashDark(), 9060);
  ms = polls(ms + kMin, kMin, 10, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 4);
  poll(ms + kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gWrites, 5);
  CHECK_NUM(flashDark(), 0);

  // A copy that is given up unread is written over at once (the third reading), so that what
  // the flash holds is known from then on: no time without sun. The sun that ends the first
  // long time after it is no write.
  const char *const kOld =
      "{\"ver\":1,\"seen\":600,\"sun\":0,\"vMax\":0.3,\"wMax\":0,\"dark\":80000,\"al\":0,\"rep\":0,\"dV\":0.3,\"dSun\":0}";
  start();
  putFlash(kOld);
  gOpensToFail = 100;
  CHECK(!panelDayReady());
  ms = polls(kMin, kMin, 4, kDarkB, kDarkP, kDarkA);  // the fifth try gives it up
  CHECK(gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 5);
  CHECK_NUM(gWrites, 1);
  CHECK_NUM(flashDark(), 0);
  CHECK_NUM(gPanelDayCopyDarkSec, 0);
  ms = polls(ms + kMin, kMin, 121, kDarkB, kDarkP, kDarkA);
  CHECK(gPanelWatch.darkSec() >= 7200);
  ms = polls(ms + kMin, kMin, 11, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gWrites, 1);
  // When that write fails, the copy is still on flash and may read at a later start: what it
  // holds is not known, so the first long time that the sun ends is written, as after any write
  // that failed, and takes its place.
  start();
  putFlash(kOld);
  gOpensToFail = 100;
  gWritesToFail = 1;
  CHECK(!panelDayReady());
  ms = polls(kMin, kMin, 4, kDarkB, kDarkP, kDarkA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flash(), kOld);
  CHECK_NUM(gPanelDayCopyDarkSec, PANEL_DAY_COPY_UNKNOWN);
  ms = polls(ms + kMin, kMin, 121, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 10, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flash(), kOld);
  poll(ms + kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 2);
  CHECK_NUM(flashDark(), 0);
  // A copy that this version does not read brings nothing back: nothing is written for it
  // until the next write that is due.
  start();
  putFlash("garbage");
  CHECK(panelDayReady());
  ms = polls(kMin, kMin, 122, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 11, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(flashDay(), "garbage");

  // After a write that failed the copy is the one from before, or the new one: not known. The
  // next long time that the sun ends is written, whatever the write held that failed.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 30, kSunB, kSunP, kSunA);
  gWritesToFail = 1;
  CHECK(!savePanelDay());
  CHECK_NUM(gWrites, 1);
  ms = polls(ms + kMin, kMin, 125, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 12, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 2);
  CHECK_NUM(flashDark(), 0);
  // ... and with the copy known again, the break after the next spell is not written.
  ms = polls(ms + kMin, kMin, 125, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 12, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 2);
  // No memory for a write leaves the copy as it was, and it is not known all the same: the
  // rule is the same for every write that did not succeed.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 30, kSunB, kSunP, kSunA);
  heapLeft(0);
  CHECK(!savePanelDay());
  heapLeft(-1);
  CHECK_NUM(gWrites, 0);
  ms = polls(ms + kMin, kMin, 125, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 12, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 1);
  CHECK_NUM(flashDark(), 0);
  CHECK_NUM(gOpenFiles, 0);
}

// The weather of a day, by the minute of the day: whether the panel has sun.
typedef bool (*Weather)(int minuteOfDay);
static bool clearSky(int m) { return m >= 7 * 60 && m < 19 * 60; }
// Overcast from 07:00 to 19:00 with a break of 12 minutes every 2 h 5 min: six breaks, each
// after more than two hours without steady sun (the second reading's weather).
static bool brokenSky(int m) { return m >= 7 * 60 && m < 19 * 60 && ((m - 7 * 60) % 125) < 12; }
// Some minutes of sun at 05:00, 07:20, 13:31 and 19:41, and cloud between them: with the
// daily report at 07:20, the report and every 6-hourly write by day fall two hours or more into
// the cloud, at the first minute of a break, and the break turns to steady sun ten minutes
// later. (Twelve minutes at 07:20: the report starts the run of sun over.)
static bool worstSky(int m) {
  return (m >= 300 && m < 311) || (m >= 440 && m < 452) || (m >= 811 && m < 822) || (m >= 1181 && m < 1192);
}

// The third reading's weather: cloud with a break of some minutes that turns to steady sun just
// after the report at 02:48 and just after each 6-hourly write of the day, the first of which
// falls at 00:21 by what the evening before did (its last write was for a break at 18:11).
static bool tenSkyEve(int m) { return m >= 18 * 60 + 11 && m < 18 * 60 + 26; }
static bool tenSky(int m) {
  return (m >= 13 && m < 25) || (m >= 169 && m < 180) || (m >= 704 && m < 716) || (m >= 1066 && m < 1078) ||
         (m >= 1428 && m < 1440);
}

// `days` days of polls a minute apart in that weather (the first day in `firstDay`, where one
// is given), with the daily report at `reportMinute` of each day. The writes of each day,
// midnight to midnight. And at every minute: the copy holds no more of a time without steady
// sun than the watch does, or less than two hours of it. That is what a restart at that minute
// would bring back too much.
static std::vector<int> writesByDay(int days, int reportMinute, Weather weather, Weather firstDay = nullptr) {
  std::vector<int> writes((size_t)days, 0);
  start();
  wipeFlash();
  unsigned long tooMuch = 0;
  for (unsigned long m = 1; m < (unsigned long)days * 1440UL; ++m) {
    const int minuteOfDay = (int)(m % 1440UL);
    const bool sun = (m < 1440UL && firstDay != nullptr) ? firstDay(minuteOfDay) : weather(minuteOfDay);
    const int before = gWrites;
    poll(m * kMin, sun ? kSunB : kDarkB, sun ? kSunP : kDarkP, sun ? kSunA : kDarkA);
    if (minuteOfDay == reportMinute) {
      daily(true);
      finishPanelDay();
    }
    writes[(size_t)(m / 1440UL)] += gWrites - before;
    const long copyDark = flashDark();
    if (copyDark > (long)gPanelWatch.darkSec() && copyDark >= 7200) {
      ++tooMuch;
    }
  }
  CHECK_NUM(tooMuch, 0);
  CHECK_NUM(gNotes.size(), 0);  // no alarm in any of these
  return writes;
}

// How often the copy goes to flash in a day: five times in clear weather, and in the second
// reading's broken weather too (nine before). In weather made for it, eight day after day, and
// ten in one calendar day (the third reading): the most that a day with one report can have,
// as its four 6-hourly writes and the report's each have one for the sun's return after them.
static void testWritesADay() {
  static const int kReports[] = {0, 6 * 60, 12 * 60, 18 * 60};
  for (int reportMinute : kReports) {
    const std::vector<int> clear = writesByDay(5, reportMinute, clearSky);
    const std::vector<int> broken = writesByDay(5, reportMinute, brokenSky);
    for (size_t day = 2; day < 5; ++day) {
      CHECK_NUM(clear[day], 5);
      CHECK_NUM(broken[day], 5);
    }
  }
  // A report that falls into the last minutes of a spell of cloud, over two hours in, adds one:
  // the copy then holds that time, and the break right after it is written.
  const std::vector<int> late = writesByDay(5, 9 * 60 + 12, brokenSky);
  for (size_t day = 2; day < 5; ++day) {
    CHECK_NUM(late[day], 6);
  }
  const std::vector<int> worst = writesByDay(5, 7 * 60 + 20, worstSky);
  for (size_t day = 2; day < 5; ++day) {
    CHECK_NUM(worst[day], 8);
  }
  const std::vector<int> ten = writesByDay(2, 2 * 60 + 48, tenSky, tenSkyEve);
  CHECK_NUM(ten[1], 10);
}

// Solar monitoring is off, and the flash copy could not be read at the start (the second
// reading). No poll comes to try it again, so each daily report does: once it reads, its day
// ends with that report, unsent. Before, the copy stayed unread for as long as monitoring was
// off, was read at the first poll after, and its day was in the first report then.
static void testSwitchedOffWithCopyUnread() {
  const char *const kEmptyDay = "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}";
  // Ten hours of sun, the copy at 6 hours. Monitoring is switched off, and the client restarts
  // before the day's report.
  start();
  wipeFlash();
  polls(kMin, kMin, 601, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 1);
  const std::string copy = flash();
  CHECK(copy.find("\"seen\":21540,\"sun\":21540,") != std::string::npos);
  start();
  gConfig.solarCharger.enabled = false;
  gSolarManager.on = false;
  gOpensToFail = 1;
  CHECK(!panelDayReady());  // setup(): the copy does not open
  CHECK_NUM(gPanelDayLoadTries, 1);
  // The first report tries it again, reads it, ends its day and writes that: one write.
  CHECK_TEXT(withoutProfile(daily(false)), "{\"c\":\"dev:860000000000001\"}");
  finishPanelDay();
  CHECK(gPanelDayReady);
  CHECK_NUM(gOpens, 2);
  CHECK(gSerial.find("Solar panel: restored, 359 min of the day so far, 0 h without steady sun\n") != std::string::npos);
  CHECK(panelday::empty(gPanelWatch.today()));
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flashDay(), kEmptyDay);
  // The reports of the days it stays off ask for nothing and write nothing.
  for (int day = 0; day < 5; ++day) {
    finishPanelDay();
  }
  CHECK_NUM(gWrites, 1);
  CHECK_NUM(gOpens, 2);
  // On again, at night, days later: the first report has the two hours of polls since, and
  // nothing of the day from before.
  gConfig.solarCharger.enabled = true;
  gSolarManager.on = true;
  polls(5UL * 24UL * kHour, kMin, 121, kDarkB, kDarkP, kDarkA);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":120,\"sun\":0,\"vMax\":0.3,\"wMax\":0}}}");

  // The copy reads only at the third report: until then nothing ends and nothing is written.
  start();
  putFlash(copy);
  gConfig.solarCharger.enabled = false;
  gOpensToFail = 3;
  CHECK(!panelDayReady());
  finishPanelDay();
  finishPanelDay();
  CHECK(!gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 3);
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(flash(), copy);
  finishPanelDay();
  CHECK(gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 3);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flashDay(), kEmptyDay);

  // A copy that never reads is given up at the fifth try, which is the fourth report. It is
  // still on flash and may read at a later start, with its day: so the watch, which holds
  // nothing, is written over it then, once.
  start();
  putFlash(copy);
  gConfig.solarCharger.enabled = false;
  gOpensToFail = 100;
  CHECK(!panelDayReady());
  for (int report = 0; report < 3; ++report) {
    finishPanelDay();
  }
  CHECK(!gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 4);
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(flash(), copy);
  finishPanelDay();
  CHECK(gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 5);
  CHECK(gSerial.find("Solar panel: the flash copy could not be read, so its day starts from nothing\n") != std::string::npos);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flashDay(), kEmptyDay);
  for (int report = 0; report < 5; ++report) {
    finishPanelDay();
  }
  CHECK_NUM(gWrites, 1);
  CHECK_NUM(gOpens, 5);
  // (Left as it was, it read at the next start, and with monitoring on again before a report,
  // its ten hours were in the first report.)
  gOpensToFail = 0;
  start();
  panelDayReady();
  CHECK(panelday::empty(gPanelWatch.today()));
  // That write is panelDayReady()'s own. When it fails, the report makes one more for a copy
  // that is not known; when that fails too, the copy is still there, and the next report
  // writes over it.
  start();
  putFlash(copy);
  gConfig.solarCharger.enabled = false;
  gOpensToFail = 100;
  CHECK(!panelDayReady());
  for (int report = 0; report < 3; ++report) {
    finishPanelDay();
  }
  CHECK_NUM(gWrites, 0);
  gWritesToFail = 2;
  finishPanelDay();
  CHECK(gPanelDayReady);
  CHECK_NUM(gWrites, 2);
  CHECK_TEXT(flash(), copy);
  CHECK_NUM(gPanelDayCopyDarkSec, PANEL_DAY_COPY_UNKNOWN);
  finishPanelDay();
  CHECK_NUM(gWrites, 3);
  CHECK_TEXT(flashDay(), kEmptyDay);
  finishPanelDay();
  CHECK_NUM(gWrites, 3);
  gOpensToFail = 0;

  // A charger that is switched on in the settings and whose library did not start is not
  // polled either (the third reading: finishPanelDay() went by the setting alone, so no report
  // made a try, and the copy read at the first poll, whenever that came). The report has its
  // solar block, by the setting. The copy's day was not in it, and ends with the report at
  // which the copy reads.
  start();
  putFlash(copy);
  gSolarManager.on = false;
  gOpensToFail = 1;
  CHECK(!panelDayReady());
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1}}");
  finishPanelDay();
  CHECK(gPanelDayReady);
  CHECK_NUM(gOpens, 2);
  CHECK(panelday::empty(gPanelWatch.today()));
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flashDay(), kEmptyDay);
  // The reports after it have nothing to end, and write nothing. (Before, each wrote the watch
  // as it was: a write a day for nothing.)
  for (int day = 0; day < 5; ++day) {
    CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1}}");
    finishPanelDay();
  }
  CHECK_NUM(gWrites, 1);
  CHECK_NUM(gOpens, 2);
  // A copy that reads at the start: its day is in the first report, which ends it with one
  // write, and the reports after that write nothing.
  start();
  putFlash(copy);
  gSolarManager.on = false;
  CHECK(panelDayReady());
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":359,\"sun\":359,\"vMax\":18.4,\"wMax\":39.6}}}");
  finishPanelDay();
  CHECK(panelday::empty(gPanelWatch.today()));
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flashDay(), kEmptyDay);
  finishPanelDay();
  CHECK_NUM(gWrites, 1);
  // A copy that never reads is given up at the fourth report, and written over then.
  start();
  putFlash(copy);
  gSolarManager.on = false;
  gOpensToFail = 100;
  CHECK(!panelDayReady());
  for (int report = 0; report < 3; ++report) {
    finishPanelDay();
  }
  CHECK(!gPanelDayReady);
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(flash(), copy);
  finishPanelDay();
  CHECK(gPanelDayReady);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flashDay(), kEmptyDay);
  gOpensToFail = 0;
  // Once the library has started (a new configuration begins it again) polls come, and the
  // reports end and write the day as ever, also a day without a poll that succeeded.
  gSolarManager.on = true;
  polls(kMin, kMin, 61, kSunB, kSunP, kSunA);
  finishPanelDay();
  CHECK_NUM(gWrites, 2);
  finishPanelDay();
  CHECK_NUM(gWrites, 3);

  // The write that ends the day fails: the copy still has the day, so the next report tries
  // again, and the one after that has nothing left to do.
  start();
  wipeFlash();
  polls(kMin, kMin, 601, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 1);
  const std::string open = flash();
  gConfig.solarCharger.enabled = false;
  gWritesToFail = 1;
  finishPanelDay();
  CHECK_NUM(gWrites, 2);
  CHECK_TEXT(flash(), open);
  CHECK(panelday::empty(gPanelWatch.today()));
  finishPanelDay();
  CHECK_NUM(gWrites, 3);
  CHECK_TEXT(flashDay(), kEmptyDay);
  finishPanelDay();
  CHECK_NUM(gWrites, 3);

  // A copy that this version does not read is left as it is while monitoring is off: it
  // brings nothing back.
  start();
  putFlash("garbage");
  gConfig.solarCharger.enabled = false;
  CHECK(panelDayReady());
  for (int report = 0; report < 3; ++report) {
    finishPanelDay();
  }
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(flashDay(), "garbage");
  // With monitoring on a report is no try: the polls are (testCopyNotReadYet()).
  start();
  putFlash(copy);
  gOpensToFail = 1;
  CHECK(!panelDayReady());
  finishPanelDay();
  CHECK(!gPanelDayReady);
  CHECK_NUM(gOpens, 1);
  CHECK_NUM(gWrites, 0);
  wipeFlash();
  CHECK_NUM(gOpenFiles, 0);
}

// A flash copy that could not be read at a start is given up after five tries, and the watch
// starts from nothing. The copy was left on flash until the next write that was due, up to 6
// hours later (the third reading): a restart in that time at which it did read brought back its
// night, after hours of sun that the run between had seen, and the next night came on top, up to
// the alarm of a panel that is well. Now the watch is written over the copy when it is given up.
static void testCopyGivenUpIsWrittenOver() {
  // A night: ten hours without sun, the copy at 6 hours of it (5 h 59 min of polls).
  start();
  wipeFlash();
  polls(kMin, kMin, 601, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gWrites, 1);
  CHECK_NUM(flashDark(), 21540);
  const std::string night = flash();
  // The client restarts before dawn, and the copy does not read: five tries.
  start();
  gOpensToFail = 5;
  CHECK(!panelDayReady());
  unsigned long ms = polls(kMin, kMin, 4, kDarkB, kDarkP, kDarkA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 5);
  CHECK_NUM(gWrites, 1);
  CHECK_NUM(flashDark(), 0);
  // 100 minutes of night and four hours of sun: nothing to write, as the time that the sun
  // ended was under two hours.
  ms = polls(ms + kMin, kMin, 100, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 6000);
  ms = polls(ms + kMin, kMin, 240, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gWrites, 1);
  // A second restart, under 6 hours after the first, and the flash reads now: there is no
  // night in it to bring back.
  start();
  CHECK(panelDayReady());
  CHECK_NUM(gPanelDayLoadTries, 0);
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK(panelday::empty(gPanelWatch.today()));
  // An overcast afternoon and the night after it, 20 hours and 10 minutes: no alarm. (With the
  // 21540 s of the copy that was given up they were 26 hours, and the alarm came.)
  polls(kMin, kMin, 1211, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 72600);
  CHECK(!gPanelWatch.alert());
  CHECK_NUM(gNotes.size(), 0);

  // Given up in daylight: the first poll stands for no time, and no sun's return follows that
  // would be a write. Written at once all the same.
  start();
  putFlash(night);
  gOpensToFail = 5;
  CHECK(!panelDayReady());
  ms = polls(kMin, kMin, 4, kSunB, kSunP, kSunA);
  CHECK(gPanelDayReady);
  CHECK_NUM(gWrites, 1);
  CHECK_NUM(flashDark(), 0);
  ms = polls(ms + kMin, kMin, 240, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 1);
  start();
  CHECK(panelDayReady());
  CHECK_NUM(gPanelWatch.darkSec(), 0);

  // The write fails: the copy is still there and is not known, and the next write is the next
  // one that is due, 6 hours after that try.
  start();
  putFlash(night);
  gOpensToFail = 5;
  gWritesToFail = 1;
  CHECK(!panelDayReady());
  ms = polls(kMin, kMin, 4, kSunB, kSunP, kSunA);  // given up at 4 minutes
  CHECK(gPanelDayReady);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flash(), night);
  CHECK_NUM(gPanelDayCopyDarkSec, PANEL_DAY_COPY_UNKNOWN);
  ms = polls(ms + kMin, kMin, 359, kSunB, kSunP, kSunA);  // to 6 h 3 min
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flash(), night);
  poll(ms + kMin, kSunB, kSunP, kSunA);  // 6 hours after the try
  CHECK_NUM(gWrites, 2);
  CHECK_NUM(flashDark(), 0);
  CHECK_NUM(gOpenFiles, 0);
  wipeFlash();
}

// Before the client restarts into new firmware, the watch goes to flash as it is now
// (enableDfuMode(), run whole but for the update itself): the restart would otherwise take the
// day and the time without sun back to a copy up to 6 hours old. Only with solar monitoring on.
static void testFirmwareUpdate() {
  // Ten hours of sun and an evening of 100 minutes. The one copy so far is the 6-hourly one.
  start();
  wipeFlash();
  unsigned long ms = polls(kMin, kMin, 601, kSunB, kSunP, kSunA);
  ms = polls(ms + kMin, kMin, 100, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":21540,\"sun\":21540,\"vMax\":18.4,\"wMax\":39.6,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");
  const std::string now = watchText();
  CHECK_TEXT(dayOf(now), "{\"ver\":1,\"seen\":42000,\"sun\":36000,\"vMax\":18.4,\"wMax\":39.6,\"dark\":6000,\"al\":0,\"rep\":0,\"dSun\":0}");
  // An update is ready. Its staging fails this time, so the function runs to its end. The
  // Notecard's intervals that the client kept (ECO's) are not known after it.
  updateReady();
  gNotecardInboundMinutes = 240;
  gNotecardOutboundMinutes = 720;
  enableDfuMode();
  CHECK_NUM(gNotecardInboundMinutes, 0);
  CHECK_NUM(gNotecardOutboundMinutes, 0);
  CHECK_NUM(gDfuCalls.size(), 1);
  if (gDfuCalls.size() == 1) {
    CHECK_TEXT(gDfuCalls[0].flash, now);  // the copy was written before the update was staged
    CHECK_NUM(gDfuCalls[0].writes, 2);
    CHECK(gDfuCalls[0].inProgress);
    CHECK_TEXT(gDfuCalls[0].hubMode, "continuous");
  }
  CHECK_NUM(gWrites, 2);  // once, and not again after the update failed
  CHECK_TEXT(flash(), now);
  CHECK(dfuBefore('p', 'u'));
  CHECK_TEXT(gDfuOrder, "peuob");  // the copy, the reader stopped, the update, its failure reported, the reader on again
  CHECK(!gDfuInProgress && !gDfuUpdateAvailable && gDfuFirmwareLength == 0 && gDfuVersion[0] == '\0');
  CHECK_NUM(gOtaReports.size(), 1);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_TEXT(watchText(), now);  // the watch itself is as it was, and the next poll goes on from it
  // Had the update gone through, the client would have started anew from that copy: the day's
  // ten hours of sun and the evening are there. (The copy before it had 6 hours of the day.)
  start();
  panelDayReady();
  CHECK_NUM(gPanelWatch.today().seenSec, 42000);
  CHECK_NUM(gPanelWatch.today().sunSec, 36000);
  CHECK_NUM(gPanelWatch.darkSec(), 6000);
  CHECK_TEXT(gSerial, "Solar panel: restored, 700 min of the day so far, 1 h without steady sun\n");

  // An update that goes through (the stand-in returns, where the Opta restarts), in a client on
  // solar power whose configuration is still to be saved: that first, then the copy.
  start();
  wipeFlash();
  gConfig.solarPowered = true;
  ms = polls(kMin, kMin, 61, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(flashDay(), "(none)");
  const std::string hour = watchText();
  CHECK_TEXT(dayOf(hour), "{\"ver\":1,\"seen\":3600,\"sun\":3600,\"vMax\":18.4,\"wMax\":39.6,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");
  updateReady();
  gConfigDirty = true;
  gDfuResult = true;
  gNotecardInboundMinutes = 240;
  gNotecardOutboundMinutes = 720;
  enableDfuMode();
  CHECK_NUM(gNotecardInboundMinutes, 240);
  CHECK_NUM(gNotecardOutboundMinutes, 720);
  CHECK_NUM(gDfuCalls.size(), 1);
  if (gDfuCalls.size() == 1) {
    CHECK_TEXT(gDfuCalls[0].flash, hour);
    CHECK_NUM(gDfuCalls[0].writes, 1);
    CHECK_TEXT(gDfuCalls[0].hubMode, "periodic");
  }
  CHECK(dfuBefore('c', 'u') && dfuBefore('p', 'u'));
  CHECK_TEXT(gDfuOrder, "cpeu");
  CHECK_NUM(gOtaReports.size(), 0);
  CHECK_NUM(gWrites, 1);

  // With solar monitoring switched off the watch is not fed, and nothing is written for the
  // update: the copy stays the last one made.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 601, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 1);
  const std::string sixHours = flash();
  gConfig.solarCharger.enabled = false;
  gSolarManager.on = false;
  updateReady();
  enableDfuMode();
  CHECK_NUM(gDfuCalls.size(), 1);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flash(), sixHours);
  CHECK_TEXT(gDfuOrder, "uo");  // and the solar reader is not begun after the failure

  // A client that never had solar monitoring has no flash copy, and gets none ...
  start();
  wipeFlash();
  gConfig.solarCharger.enabled = false;
  gSolarManager.on = false;
  CHECK(panelDayReady());  // setup()'s call: there is no copy, which settles it
  updateReady();
  gConfigDirty = true;
  enableDfuMode();
  CHECK_NUM(gDfuCalls.size(), 1);
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(flashDay(), "(none)");
  CHECK_TEXT(gDfuOrder, "cuo");
  // ... so its next start has nothing to say of a panel.
  start();
  gConfig.solarCharger.enabled = false;
  CHECK(panelDayReady());
  CHECK_TEXT(gSerial, "");
  CHECK_NUM(gSerialLogs.size(), 0);

  // While the flash copy is still to be read, nothing is written over it for an update either.
  start();
  wipeFlash();
  const char *const kCopy = "{\"ver\":1,\"seen\":30000,\"sun\":12000,\"vMax\":18.4,\"wMax\":39.6,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}";
  putFlash(kCopy);
  gOpensToFail = 1;
  CHECK(!panelDayReady());
  updateReady();
  enableDfuMode();
  CHECK_NUM(gDfuCalls.size(), 1);  // the update is not held up
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(flash(), kCopy);

  // An update that is under way already, or one without its length, does nothing at all.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 61, kSunB, kSunP, kSunA);
  updateReady();
  gDfuInProgress = true;
  enableDfuMode();
  CHECK_NUM(gDfuCalls.size(), 0);
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(gDfuOrder, "");
  gDfuInProgress = false;
  gDfuFirmwareLength = 0;
  enableDfuMode();
  CHECK_NUM(gDfuCalls.size(), 0);
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(gDfuOrder, "");
  CHECK(!gDfuInProgress);

  // A copy that cannot be written does not hold the update up, nor does a flash that is not there.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 61, kSunB, kSunP, kSunA);
  updateReady();
  gWritesToFail = 1;
  enableDfuMode();
  CHECK_NUM(gDfuCalls.size(), 1);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flashDay(), "(none)");
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 61, kSunB, kSunP, kSunA);
  gStorage = false;
  updateReady();
  enableDfuMode();
  CHECK_NUM(gDfuCalls.size(), 1);
  CHECK_NUM(gWrites, 0);
  CHECK_NUM(gOpenFiles, 0);
  (void)ms;
}

// Solar monitoring is switched off in the afternoon, and on again days later. The day that was
// under way ends with the first report after it was switched off, unsent, and the first report
// with monitoring on again has the polls since and nothing else.
static void testMonitoringSwitchedOff() {
  start();
  wipeFlash();
  unsigned long ms = polls(kMin, kMin, 601, kSunB, kSunP, kSunA);  // 10 hours of sun
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":600,\"sun\":600,\"vMax\":18.4,\"wMax\":39.6}}}");
  CHECK_NUM(gWrites, 1);  // at 6 hours
  gConfig.solarCharger.enabled = false;  // no polls from here on, and no solar block in a report
  CHECK_TEXT(withoutProfile(daily(false)), "{\"c\":\"dev:860000000000001\"}");
  finishPanelDay();
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gPanelWatch.today().sunSec, 0);
  CHECK(gPanelWatch.today().panelMaxV == 0.0f && gPanelWatch.today().bestW == 0.0f);
  CHECK_NUM(gWrites, 2);
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");
  // The reports of the days it stays off write nothing more.
  for (int day = 0; day < 5; ++day) {
    CHECK_TEXT(withoutProfile(daily(false)), "{\"c\":\"dev:860000000000001\"}");
    finishPanelDay();
  }
  CHECK_NUM(gWrites, 2);
  // On again, at night: the first poll stands for no time, and two hours of polls follow.
  gConfig.solarCharger.enabled = true;
  ms += 5UL * 24UL * kHour;
  ms = polls(ms, kMin, 121, kDarkB, kDarkP, kDarkA);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":120,\"sun\":0,\"vMax\":0.3,\"wMax\":0}}}");
  finishPanelDay();
  CHECK_NUM(gPanelWatch.today().seenSec, 0);

  // Switched off, and the client restarts before a report: the copy's day comes back, and the
  // first report ends it the same way.
  start();
  wipeFlash();
  polls(kMin, kMin, 601, kSunB, kSunP, kSunA);
  CHECK_NUM(gWrites, 1);
  start();
  gConfig.solarCharger.enabled = false;
  panelDayReady();
  CHECK_NUM(gPanelWatch.today().seenSec, 21540);
  finishPanelDay();
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");
  finishPanelDay();
  CHECK_NUM(gWrites, 1);

  // Switched off right after a first poll, which stood for no time: the day holds that poll's
  // readings and no time yet. It is under way, and ends with the first report as any other:
  // the first report with monitoring on again must not tell of a voltage from before.
  start();
  wipeFlash();
  poll(kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK(gPanelWatch.today().panelMaxV > 18.0f && gPanelWatch.today().bestW > 39.0f);
  CHECK(!panelday::empty(gPanelWatch.today()));
  CHECK_NUM(gWrites, 0);
  gConfig.solarCharger.enabled = false;
  CHECK_TEXT(withoutProfile(daily(false)), "{\"c\":\"dev:860000000000001\"}");
  finishPanelDay();
  CHECK(panelday::empty(gPanelWatch.today()));
  CHECK_NUM(gWrites, 1);
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}");
  finishPanelDay();
  CHECK_NUM(gWrites, 1);
  gConfig.solarCharger.enabled = true;
  polls(kMin + 5UL * 24UL * kHour, kMin, 121, kDarkB, kDarkP, kDarkA);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":120,\"sun\":0,\"vMax\":0.3,\"wMax\":0}}}");

  // Switched off at night, after two hours of polls that read no voltage at all on the
  // panel's input: the day holds time and no reading, and is under way all the same.
  start();
  wipeFlash();
  polls(kMin, kMin, 121, kDarkB, 0.0f, 0.0f);
  CHECK_NUM(gPanelWatch.today().seenSec, 7200);
  CHECK(gPanelWatch.today().panelMaxV == 0.0f && gPanelWatch.today().bestW == 0.0f);
  CHECK_NUM(gWrites, 0);
  gConfig.solarCharger.enabled = false;
  finishPanelDay();
  CHECK(panelday::empty(gPanelWatch.today()));
  CHECK_NUM(gWrites, 1);
  finishPanelDay();
  CHECK_NUM(gWrites, 1);

  // With monitoring on, a day's end is written also when no poll succeeded in that day (the
  // RS-485 link was down): it is the one write of such a day, and the one that brings the
  // copy up to date when the write before it failed.
  start();
  wipeFlash();
  polls(kMin, kMin, 61, kSunB, kSunP, kSunA);
  finishPanelDay();
  CHECK_NUM(gWrites, 1);
  CHECK(panelday::empty(gPanelWatch.today()));
  finishPanelDay();
  CHECK_NUM(gWrites, 2);
  gWritesToFail = 1;
  polls(62 * kMin, kMin, 60, kDarkB, kDarkP, kDarkA);  // an hour without sun
  finishPanelDay();  // this write fails: the copy is still the one of the day before
  CHECK_NUM(gWrites, 3);
  CHECK(flash().find("\"seen\":0,\"sun\":0,") != std::string::npos && flash().find("\"dark\":0,") != std::string::npos);
  CHECK(panelday::empty(gPanelWatch.today()));
  finishPanelDay();  // a day without a poll: its end is written, and the hour is in the copy
  CHECK_NUM(gWrites, 4);
  CHECK(flash().find("\"seen\":0,\"sun\":0,") != std::string::npos && flash().find("\"dark\":3600,") != std::string::npos);

  // Switched off four hours into the night, with a copy from three hours into it: the first
  // report ends the day with one write, and that copy holds the four hours. It is a copy that
  // is known, whatever time without sun it holds: the reports after it write nothing.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 541, kSunB, kSunP, kSunA);        // 9 hours of sun
  ms = polls(ms + kMin, kMin, 240, kDarkB, kDarkP, kDarkA);  // 4 hours of night
  CHECK_NUM(gWrites, 2);                                     // at 6 and at 12 hours
  CHECK_NUM(flashDark(), 10740);
  CHECK_NUM(gPanelDayCopyDarkSec, 10740);
  gConfig.solarCharger.enabled = false;
  finishPanelDay();
  CHECK(panelday::empty(gPanelWatch.today()));
  CHECK_NUM(gWrites, 3);
  CHECK_NUM(flashDark(), 14400);
  CHECK_NUM(gPanelDayCopyDarkSec, 14400);
  for (int day = 0; day < 5; ++day) {
    finishPanelDay();
  }
  CHECK_NUM(gWrites, 3);

  // A client that never had solar monitoring writes nothing at its reports, ever.
  start();
  wipeFlash();
  gConfig.solarCharger.enabled = false;
  panelDayReady();
  for (int day = 0; day < 5; ++day) {
    finishPanelDay();
  }
  CHECK_NUM(gWrites, 0);
  CHECK_TEXT(flashDay(), "(none)");

  // An alarm that was on stays on through it: the time without sun runs on over the days
  // without polls as over any outage, and the sun's return is still told.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  gConfig.solarCharger.enabled = false;
  finishPanelDay();
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.darkSec(), 93600);
  CHECK(flash().find("\"seen\":0,\"sun\":0,") != std::string::npos && flash().find("\"dark\":93600,\"al\":1,") != std::string::npos);
  // The copy holds that time without sun, as it should: it is the watch's. So the reports of
  // the days it stays off write nothing more.
  CHECK_NUM(gPanelDayCopyDarkSec, 93600);
  const int writesWithAlarm = gWrites;
  for (int day = 0; day < 5; ++day) {
    finishPanelDay();
  }
  CHECK_NUM(gWrites, writesWithAlarm);
  gConfig.solarCharger.enabled = true;
  ms += 5UL * 24UL * kHour;
  ms = polls(ms, kMin, 10, kSunB, kSunP, kSunA);  // the first of them begins the run of sun
  CHECK_NUM(gNotes.size(), 1);
  poll(ms + kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  if (gNotes.size() == 2) {
    CHECK(gNotes[1].json.find("\"alert\":\"panel_ok\",\"h\":26,") != std::string::npos);
  }
  CHECK_NUM(gOpenFiles, 0);
}

// ---------------------------------------------------------------------------------------------
// Round 7: the reader stopped and started, and an alarm that could not be told for a day
// ---------------------------------------------------------------------------------------------

// A config update from the server, as the sketch takes its solar block (solarConfigUpdate(),
// lifted whole from the handler of the update).
static void configUpdate(const char *json) {
  TestJsonDocument doc;
  const DeserializationError err = deserializeJson(doc, json);
  CHECK(!err);
  CHECK(!doc.overflowed());
  solarConfigUpdate(doc);
}

// A client whose alarm has just come: 26 hours of polls a minute apart without sun, and the
// alarm's note sent. Returns the time of the last poll.
static unsigned long darkUntilTheAlarm() {
  start();
  wipeFlash();
  const unsigned long ms = polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gNotes.size(), 1);
  CHECK_NUM(gPanelWatch.darkSec(), 93600);
  CHECK_NUM(gPanelWatch.today().seenSec, 93600);
  gDfuOrder.clear();
  return ms;
}

static bool lastNoteSays(const char *text) {
  return !gNotes.empty() && gNotes.back().json.find(text) != std::string::npos;
}

// The charger's reader is stopped, or stopped and started again: the time until the next poll
// is not time that polls covered, however short it is. That poll stands for no time and starts
// a run of sun over, and everything else of the watch stays (panelday::Watch::pollsStopped()).
static void testReaderStops() {
  // Monitoring is switched off for ten minutes by a config update, between two polls with sun,
  // while the alarm is on. Ten minutes are within what a poll may stand for (15 minutes), so
  // without the stop the two polls would be ten minutes of sun in a row: "panel_ok" of a panel
  // that nobody watched meanwhile.
  unsigned long ms = darkUntilTheAlarm();
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);  // sun: a run begins
  CHECK_NUM(gPanelWatch.darkSec(), 93660);
  std::string before = watchText();
  configUpdate("{\"solarCharger\":{\"enabled\":false}}");
  CHECK(!gSolarManager.isEnabled());
  CHECK_TEXT(gDfuOrder, "e");
  CHECK(!gSerialLogs.empty() && gSerialLogs.back() == "Solar charger disabled via config update");
  for (unsigned long i = 1; i < 10; ++i) {
    poll(ms + i * kMin, kSunB, kSunP, kSunA);  // passes of loop() that make no poll
  }
  CHECK_TEXT(watchText(), before);  // nothing was counted, and nothing of the watch was lost
  configUpdate("{\"solarCharger\":{\"enabled\":true}}");
  CHECK(gSolarManager.isEnabled());
  CHECK_TEXT(gDfuOrder, "eeb");
  CHECK_NUM(gSolarManager.begins, 1);
  CHECK(!gSerialLogs.empty() && gSerialLogs.back() == "Solar charger reinitialized via config update");
  CHECK_TEXT(watchText(), before);
  ms += 10 * kMin;
  poll(ms, kSunB, kSunP, kSunA);  // sun again, ten minutes after the poll before the stop
  CHECK_NUM(gNotes.size(), 1);    // not steady sun: no "panel_ok" ...
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.darkSec(), 93660);  // ... and the ten minutes are no time that polls covered
  CHECK_NUM(gPanelWatch.today().seenSec, 93660);
  CHECK_NUM(gPanelWatch.today().sunSec, 61);  // the poll's sun counts as a second, as after any gap
  // Steady sun is ten minutes of sun from that poll on.
  ms = polls(ms + kMin, kMin, 9, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gPanelWatch.alert());
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":26,"));
  CHECK(!gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.today().seenSec, 94260);
  CHECK_NUM(gPanelWatch.today().sunSec, 661);

  // The control: the same ten minutes with the reader on and its polls failing. That is time
  // that polls covered (the room for polls that fail between two that succeed), and the two
  // polls with sun are steady sun. So it is the stop that the case above shows, and nothing else.
  ms = darkUntilTheAlarm();
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);
  for (unsigned long i = 1; i < 10; ++i) {
    failedPoll(ms + i * kMin);
  }
  ms += 10 * kMin;
  CHECK_NUM(gNotes.size(), 1);
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":26,"));
  CHECK(!gPanelWatch.alert());

  // Switched off and on again within one pass of loop(), which so never finds the reader off:
  // the config update says the stop itself. With polls a minute apart the run of sun starts
  // over at the first poll after it, and steady sun comes a minute later than it would have.
  ms = darkUntilTheAlarm();
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);  // the run begins
  before = watchText();
  configUpdate("{\"solarCharger\":{\"enabled\":false}}");
  configUpdate("{\"solarCharger\":{\"enabled\":true}}");
  CHECK_TEXT(gDfuOrder, "eeb");
  CHECK_TEXT(watchText(), before);
  ms = polls(ms + kMin, kMin, 10, kSunB, kSunP, kSunA);  // ten minutes after the run began
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.darkSec(), 93660 + 540);  // the first of these polls stood for no time
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);  // ten minutes after the first poll since the restart
  CHECK_NUM(gNotes.size(), 2);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\""));

  // Polls an hour apart, and monitoring off for three hours. A poll then stands for up to three
  // and a half hours, so without the stop the three hours would count as time without sun:
  // here they would make the 26 hours full, and "panel_dark" would tell of hours in which the
  // charger was not read.
  start();
  wipeFlash();
  gConfig.solarCharger.pollIntervalSec = 3600;
  gSolarManager.config = gConfig.solarCharger;
  ms = polls(kHour, kHour, 24, kDarkB, kDarkP, kDarkA);  // 23 hours of polls
  CHECK_NUM(gPanelWatch.darkSec(), 23UL * 3600UL);
  configUpdate("{\"solarCharger\":{\"enabled\":false}}");
  poll(ms + kHour, kDarkB, kDarkP, kDarkA);      // passes without a poll
  poll(ms + 2 * kHour, kDarkB, kDarkP, kDarkA);
  configUpdate("{\"solarCharger\":{\"enabled\":true}}");
  ms += 3 * kHour;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 23UL * 3600UL);
  CHECK_NUM(gPanelWatch.today().seenSec, 23UL * 3600UL);
  CHECK(!gPanelWatch.alert());
  CHECK_NUM(gNotes.size(), 0);
  // The alarm comes after 26 hours of polls: three more of them.
  ms = polls(ms + kHour, kHour, 2, kDarkB, kDarkP, kDarkA);
  CHECK(!gPanelWatch.alert());
  CHECK_NUM(gNotes.size(), 0);
  ms += kHour;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":26,"));
  // The control: three hours of polls that failed, with the reader on, do count.
  start();
  wipeFlash();
  gConfig.solarCharger.pollIntervalSec = 3600;
  gSolarManager.config = gConfig.solarCharger;
  ms = polls(kHour, kHour, 24, kDarkB, kDarkP, kDarkA);
  failedPoll(ms + kHour);
  failedPoll(ms + 2 * kHour);
  ms += 3 * kHour;
  CHECK_NUM(gNotes.size(), 0);
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 26UL * 3600UL);
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gNotes.size(), 1);

  // The reader is started again for another slave id, in a run of sun of four minutes. The
  // pass of loop() never finds it off. Six more minutes of sun do not make the ten: the run
  // starts over with the first poll on the new line.
  ms = darkUntilTheAlarm();
  ms = polls(ms + kMin, kMin, 5, kSunB, kSunP, kSunA);  // a run of four minutes
  CHECK_NUM(gNotes.size(), 1);
  CHECK_NUM(gPanelWatch.darkSec(), 93600 + 300);
  before = watchText();
  configUpdate("{\"solarCharger\":{\"slaveId\":2}}");
  CHECK_TEXT(gDfuOrder, "eb");
  CHECK_NUM(gSolarManager.begins, 1);
  CHECK_NUM(gSolarManager.config.modbusSlaveId, 2);
  CHECK(gSolarManager.isEnabled());
  CHECK(!gSerialLogs.empty() && gSerialLogs.back() == "Solar charger reinitialized via config update");
  CHECK_TEXT(watchText(), before);
  ms = polls(ms + kMin, kMin, 10, kSunB, kSunP, kSunA);  // nine minutes from the first of them
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.darkSec(), 93600 + 300 + 540);
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\""));

  // The reader does not start again (the Modbus library fails): no polls from there on, and
  // nothing is counted. Started with the next change of its line, the first poll stands for no
  // time.
  ms = darkUntilTheAlarm();
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);
  before = watchText();
  gSolarManager.beginFails = true;
  configUpdate("{\"solarCharger\":{\"baudRate\":19200}}");
  CHECK(!gSolarManager.isEnabled());
  CHECK_TEXT(gDfuOrder, "eb");
  CHECK(!gSerialLogs.empty() && gSerialLogs.back() == "Solar charger reinit failed via config update");
  for (unsigned long i = 1; i < 10; ++i) {
    poll(ms + i * kMin, kSunB, kSunP, kSunA);
  }
  CHECK_TEXT(watchText(), before);
  gSolarManager.beginFails = false;
  configUpdate("{\"solarCharger\":{\"baudRate\":9600}}");
  CHECK(gSolarManager.isEnabled());
  CHECK_TEXT(gDfuOrder, "ebeb");
  ms += 10 * kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.darkSec(), 93660);

  // A firmware update that fails: the reader is stopped while the update is staged, which
  // takes minutes, and is started again when it fails. Sun at the poll before and at the poll
  // ten minutes later is not steady sun.
  ms = darkUntilTheAlarm();
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);
  int writes = gWrites;
  updateReady();
  gDfuResult = false;
  enableDfuMode();
  CHECK_TEXT(gDfuOrder, "peuob");
  CHECK_NUM(gWrites, writes + 1);
  CHECK(gSolarManager.isEnabled());
  before = watchText();
  CHECK_TEXT(flash(), before);  // the copy written for the update is the watch as it is
  ms += 10 * kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.darkSec(), 93660);
  ms = polls(ms + kMin, kMin, 9, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\""));

  // The polls are set further apart, to an hour, after three hours in which every poll failed.
  // The watch judges the time since the poll before by how far apart the polls come at the
  // poll: by the hour it is told then, three hours are within what a poll may stand for, and
  // the hours of failed polls would count, which by the minute they were set to are a gap.
  // The config update says the stop with the change, and the poll it forces stands for no time.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 61, kDarkB, kDarkP, kDarkA);  // an hour of polls
  CHECK_NUM(gPanelWatch.darkSec(), 3600);
  for (unsigned long i = 1; i <= 180; ++i) {
    failedPoll(ms + i * kMin);
  }
  ms += 180 * kMin;
  CHECK_NUM(gPanelWatch.darkSec(), 3600);
  configUpdate("{\"solarCharger\":{\"pollIntervalSec\":3600}}");
  CHECK_NUM(gSolarManager.forced, 1);
  CHECK_NUM(gSolarManager.config.pollIntervalSec, 3600);
  CHECK_NUM(gSolarManager.begins, 0);  // the reader itself runs on
  CHECK(gSolarManager.isEnabled());
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);  // three hours and a minute after the last poll that succeeded
  CHECK_NUM(gPanelWatch.darkSec(), 3600);
  CHECK_NUM(gPanelWatch.today().seenSec, 3600);
  // From there each poll stands for its hour.
  ms += kHour;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 7200);
  // The same settings sent again change nothing: no poll is forced, and nothing stops.
  configUpdate("{\"solarCharger\":{\"pollIntervalSec\":3600}}");
  CHECK_NUM(gSolarManager.forced, 1);
  ms += kHour;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 10800);
  // Nor does a change of thresholds alone.
  configUpdate("{\"solarCharger\":{\"batteryLowV\":11.9,\"alertOnFault\":false}}");
  CHECK_NUM(gSolarManager.forced, 1);
  CHECK_NUM(gSolarManager.begins, 0);
  CHECK(gSolarManager.config.batteryLowVoltage > 11.89f && gSolarManager.config.batteryLowVoltage < 11.91f);
  CHECK(!gSolarManager.config.alertOnFault);
  ms += kHour;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 14400);
  // The polls set closer together again: the poll that this forces stands for no time either.
  configUpdate("{\"solarCharger\":{\"pollIntervalSec\":60}}");
  CHECK_NUM(gSolarManager.forced, 2);
  ms += 5 * kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 14400);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 14460);

  // A change of thresholds in a run of sun: the run goes on, and steady sun comes ten minutes
  // after its first poll.
  ms = darkUntilTheAlarm();
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);
  configUpdate("{\"solarCharger\":{\"batteryHighV\":15.0,\"alertOnLow\":true}}");
  CHECK_TEXT(gDfuOrder, "");
  CHECK_NUM(gSolarManager.forced, 0);
  ms = polls(ms + kMin, kMin, 9, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\""));

  // What is owed stays owed over a stop: an alarm whose note could not be made is told by the
  // first poll after the reader was started again, with the hours and the figures it had.
  start();
  wipeFlash();
  polls(kMin, kMin, 1560, kDarkB, kDarkP, kDarkA);
  gStorage = false;  // so that only the note takes memory
  heapLeft(0);
  poll(1561 * kMin, kDarkB, kDarkP, kDarkA);  // the alarm, and no memory for its note
  heapLeft(-1);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_NUM(gNotes.size(), 0);
  configUpdate("{\"solarCharger\":{\"slaveId\":3}}");
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_NUM(gPanelWatch.owed().darkSec, 93600);
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gNotes.size(), 0);
  poll(1562 * kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0.3,\"bv\":12.6,"));
  CHECK_NUM(gPanelWatch.darkSec(), 93600);  // that poll stood for no time
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);

  // The backstop: a pass of loop() that finds the reader off says the stop, by whatever way it
  // went off. (Nothing in the sketch starts the reader again without saying the stop itself;
  // here the harness does.) One such pass is enough.
  ms = darkUntilTheAlarm();
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);
  gSolarManager.on = false;
  poll(ms + kMin, kSunB, kSunP, kSunA);  // a pass without a poll
  gSolarManager.on = true;
  ms += 10 * kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gPanelWatch.darkSec(), 93660);
  CHECK_NUM(gOpenFiles, 0);
}

// A day in CRITICAL_HIBERNATE up to ten minutes before the alarm: polls ten minutes apart (as in
// testHibernate()), all without sun but two single ones, ten and twelve hours in. A single poll
// with sun stands for its ten minutes of sun and is no steady sun. Returns the time of the last
// poll, after which polls have covered 25 hours and 50 minutes.
static unsigned long hibernateDayWithBursts() {
  const unsigned long step = 10 * kMin;
  unsigned long ms = polls(step, step, 60, kDarkB, kDarkP, kDarkA);
  ms += step;
  poll(ms, kDarkB, kSunP, 0.1f);
  ms = polls(ms + step, step, 11, kDarkB, kDarkP, kDarkA);
  ms += step;
  poll(ms, kDarkB, kSunP, 0.1f);
  ms = polls(ms + step, step, 83, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 93000);
  CHECK(!gPanelWatch.alert());
  CHECK_NUM(gNotes.size(), 0);
  return ms;
}

// The watch of the charger's other registers starts over with a config update by which the charger
// may be another one, or after which it is read again for the first time in a while: what it knew,
// and which alarms it had sent, was of the other one, or of then. So does the reader of the charger's
// own log, which owes the server all of that then. Else they go on, also where the solar reader itself
// is started again.
static void testChargerWatchStartsOver() {
  struct Case {
    const char *update;
    const char *reader;  // what the reader did: e it was stopped, b it was begun
    bool over;
  };
  static const Case CASES[] = {
      {"{\"solarCharger\":{\"slaveId\":2}}", "eb", true},
      {"{\"solarCharger\":{\"baudRate\":19200}}", "eb", true},
      {"{\"solarCharger\":{\"baudRate\":19200,\"timeoutMs\":2000}}", "eb", true},
      {"{\"solarCharger\":{\"timeoutMs\":2000}}", "eb", false},
      {"{\"solarCharger\":{\"slaveId\":0,\"baudRate\":1200}}", "eb", false},  // neither is allowed: 1 and 9600 are taken
      {"{\"solarCharger\":{\"slaveId\":1,\"baudRate\":9600,\"timeoutMs\":1000}}", "", false},
      {"{\"solarCharger\":{\"pollIntervalSec\":30}}", "", false},
      {"{\"solarCharger\":{\"batteryLowV\":11.9,\"alertOnFault\":false}}", "", false},
      {"{\"solarCharger\":{\"enabled\":true}}", "", false},
      {"{\"site\":\"Silas\"}", "", false},
  };
  for (const Case &c : CASES) {
    start();
    gChargerWatch.polls = gChargerRounds.polls = gChargerLog.polls = 7;
    gSolarAlarmSent = 0x0006;
    gSolarCriticalTold = true;
    configUpdate(c.update);
    CHECK_TEXT(gDfuOrder, c.reader);
    CHECK_NUM(gChargerWatch.polls, c.over ? 0 : 7);
    CHECK_NUM(gChargerRounds.polls, c.over ? 0 : 7);
    CHECK_NUM(gChargerLog.polls, c.over ? 0 : 7);
    // The battery's alarms too: another charger's battery is told anew, with its text.
    CHECK_NUM(gSolarAlarmSent, c.over ? 0 : 0x0006);
    CHECK(gSolarCriticalTold == !c.over);
  }
  // Switched off and, some time later, on again with the same settings.
  start();
  gChargerWatch.polls = gChargerRounds.polls = gChargerLog.polls = 7;
  gSolarAlarmSent = 0x0006;
  gSolarCriticalTold = true;
  configUpdate("{\"solarCharger\":{\"enabled\":false}}");
  CHECK_NUM(gChargerLog.polls, 7);  // the server can still ask for what was read
  CHECK(gSolarAlarmSent == 0x0006 && gSolarCriticalTold);
  configUpdate("{\"solarCharger\":{\"enabled\":true}}");
  CHECK_TEXT(gDfuOrder, "eeb");
  CHECK_NUM(gChargerWatch.polls, 0);
  CHECK_NUM(gChargerRounds.polls, 0);
  CHECK_NUM(gChargerLog.polls, 0);
  CHECK(gSolarAlarmSent == 0 && !gSolarCriticalTold);
  // A firmware update that fails starts the reader again, at the same charger minutes later.
  start();
  wipeFlash();
  gChargerWatch.polls = gChargerRounds.polls = gChargerLog.polls = 7;
  updateReady();
  gDfuResult = false;
  enableDfuMode();
  CHECK(gSolarManager.isEnabled() && gSolarManager.begins == 1);
  CHECK_NUM(gChargerWatch.polls, 7);
  CHECK_NUM(gChargerRounds.polls, 7);
  CHECK_NUM(gChargerLog.polls, 7);
}

// The first alarm cannot be told for a day, for lack of memory, and its repeat falls due. What
// is owed stays the alarm: a repeat is left out in CRITICAL_HIBERNATE, and the alarm must not
// be left out with it, as the only word there is of it. It then tells of the time of both.
static void testFirstAlarmNeverSent() {
  const unsigned long step = 10 * kMin;
  const std::string late =
      "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":50,"
      "\"avMax\":18.4,\"sunM\":20,\"bv\":12.6,\"av\":0.3,\"ic\":0,\"se\":true}";

  // In CRITICAL_HIBERNATE, with nothing kept in flash, so that only the note takes memory.
  start();
  wipeFlash();
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  gStorage = false;
  unsigned long ms = hibernateDayWithBursts();
  heapLeft(0);
  ms += step;
  poll(ms, kDarkB, kDarkP, kDarkA);  // 26 hours: the alarm, and no memory for its note
  CHECK(gPanelWatch.alert());
  CHECK(gAlloc.failed > 0);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gSerialLogs.size(), 0);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_NUM(gPanelWatch.owed().darkSec, 93600);
  CHECK_NUM(gPanelWatch.owed().sunSec, 1200);
  CHECK(gPanelWatch.owed().panelMaxV > 18.39f && gPanelWatch.owed().panelMaxV < 18.41f);
  // No memory for the 24 hours after it either: every poll tries the note, and none makes it.
  ms = polls(ms + step, step, 143, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 179400);
  CHECK_NUM(gNotes.size(), 0);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_NUM(gPanelWatch.owed().darkSec, 93600);
  ms += step;
  poll(ms, kDarkB, kDarkP, kDarkA);  // 50 hours: the repeat falls due
  CHECK_NUM(gPanelWatch.darkSec(), 180000);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gSerialLogs.size(), 0);
  // It joined the alarm, which is still the alarm and still owed, with the hours of now and
  // the figures of both days.
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_NUM(gPanelWatch.owed().darkSec, 180000);
  CHECK_NUM(gPanelWatch.owed().sunSec, 1200);
  CHECK(gPanelWatch.owed().panelMaxV > 18.39f && gPanelWatch.owed().panelMaxV < 18.41f);
  CHECK_NUM(gPanelWatch.state().sinceAlertSec, 0);  // the next repeat is 24 hours from here
  // Memory is there again: the next poll tells the alarm, in hibernation too.
  heapLeft(-1);
  ms += step;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].file, "alarm.qo");
    CHECK(gNotes[0].sync);
    CHECK_TEXT(gNotes[0].json, late);
  }
  CHECK_NUM(gSerialLogs.size(), 1);
  if (gSerialLogs.size() == 1) {
    CHECK_TEXT(gSerialLogs[0], "Solar panel: no steady sun for 50 h (panel 18.40V at most, battery 12.60V)");
  }
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  // The repeat 24 hours after the one that joined is a repeat of an alarm that was told: left
  // out in hibernation, as before.
  ms = polls(ms + step, step, 142, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 265800);
  CHECK_NUM(gPanelWatch.state().sinceAlertSec, 85800);
  ms += step;
  poll(ms, kDarkB, kDarkP, kDarkA);  // 74 hours
  CHECK_NUM(gPanelWatch.darkSec(), 266400);
  CHECK_NUM(gPanelWatch.state().sinceAlertSec, 0);
  CHECK_NUM(gNotes.size(), 1);
  CHECK_NUM(gSerialLogs.size(), 1);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);

  // The same with the flash there, and a restart between the repeat and the note. The copy
  // written when the repeat falls due owes the alarm, as the alarm, with the figures of both
  // days: the client that starts from it in hibernation tells it. (The copy takes its memory
  // before the note does: a budget is looked for that lets the copy through and not the note.)
  bool found = false;
  for (long left = 1; left < 16 && !found; ++left) {
    start();
    wipeFlash();
    gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
    ms = hibernateDayWithBursts();
    heapLeft(0);
    ms = polls(ms + step, step, 144, kDarkB, kDarkP, kDarkA);  // the alarm and 23 h 50 min more, without memory
    CHECK(gPanelWatch.alert());
    CHECK_NUM(gPanelWatch.darkSec(), 179400);
    CHECK_NUM(gNotes.size(), 0);
    CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
    CHECK(flash().find("\"ev\"") == std::string::npos);  // no copy could be written meanwhile
    heapLeft(left);
    ms += step;
    poll(ms, kDarkB, kDarkP, kDarkA);  // 50 hours: the repeat falls due
    heapLeft(-1);
    CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
    if (gNotes.empty() && flash().find("\"ev\":") != std::string::npos) {
      found = true;
      const std::string owing = flash();
      CHECK_TEXT(dayOf(owing),
                 "{\"ver\":1,\"seen\":180000,\"sun\":1200,\"vMax\":18.4,\"wMax\":1.26,\"dark\":180000,\"al\":1,\"rep\":0,"
                 "\"dSun\":0,\"ev\":1,\"evD\":180000,\"evV\":18.4,\"evS\":1200}");
      start();
      gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
      panelDayReady();
      CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
      CHECK_NUM(gPanelWatch.owed().darkSec, 180000);
      CHECK_NUM(gPanelWatch.owed().sunSec, 1200);
      poll(step, kDarkB, kDarkP, kDarkA);
      CHECK_NUM(gNotes.size(), 1);
      if (gNotes.size() == 1) {
        CHECK_TEXT(gNotes[0].json, late);
        CHECK_TEXT(gNotes[0].flashThen, owing);
      }
      CHECK(flash().find("\"ev\"") == std::string::npos);
      CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
    }
  }
  CHECK(found);

  // Outside hibernation a repeat is told, so the alarm was never lost there. What it tells is
  // now of the time of both: four minutes of sun in bursts on the first day are not lost
  // behind a second day without any, whose own figures would make the text "no sun".
  start();
  wipeFlash();
  gStorage = false;
  ms = polls(kMin, kMin, 700, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 4, kDarkB, 14.5f, 0.1f);
  ms = polls(ms + kMin, kMin, 856, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 93540);
  heapLeft(0);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);  // 26 hours
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_NUM(gPanelWatch.owed().darkSec, 93600);
  CHECK_NUM(gPanelWatch.owed().sunSec, 240);
  ms = polls(ms + kMin, kMin, 1439, kDarkB, kDarkP, kDarkA);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_NUM(gPanelWatch.owed().darkSec, 93600);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);  // 50 hours
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_NUM(gPanelWatch.owed().darkSec, 180000);
  CHECK_NUM(gPanelWatch.owed().sunSec, 240);
  CHECK(gPanelWatch.owed().panelMaxV > 14.49f && gPanelWatch.owed().panelMaxV < 14.51f);
  CHECK_NUM(gNotes.size(), 0);
  heapLeft(-1);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":50,"
               "\"avMax\":14.5,\"sunM\":4,\"bv\":12.6,\"av\":0.3,\"ic\":0,\"se\":true}");
  }
  CHECK_NUM(gSerialLogs.size(), 1);
  // The repeat after it is told as its own, with its own day's figures.
  ms = polls(ms + kMin, kMin, 1438, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);  // 74 hours
  CHECK_NUM(gNotes.size(), 2);
  if (gNotes.size() == 2) {
    CHECK_TEXT(gNotes[1].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":74,"
               "\"avMax\":0.3,\"bv\":12.6,\"av\":0.3,\"ic\":0,\"se\":true}");
  }

  // The sun comes back while the late alarm is still owed: its return takes the alarm's place,
  // as it did before, and is told once there is memory. (Nobody was told that the panel was
  // without sun; the return says for how long it was.)
  start();
  wipeFlash();
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  gStorage = false;
  ms = hibernateDayWithBursts();
  heapLeft(0);
  ms = polls(ms + step, step, 145, kDarkB, kDarkP, kDarkA);  // the alarm, and the repeat that joins it
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_NUM(gPanelWatch.owed().darkSec, 180000);
  ms += step;
  poll(ms, kSunB, kSunP, kSunA);
  ms += step;
  poll(ms, kSunB, kSunP, kSunA);  // two polls with sun ten minutes apart: steady sun
  CHECK(!gPanelWatch.alert());
  CHECK(gPanelWatch.owed().event == panelday::EVENT_BACK);
  CHECK_NUM(gNotes.size(), 0);
  heapLeft(-1);
  ms += step;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":50,"));
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  CHECK_NUM(gOpenFiles, 0);
}

// An alarm that is told late tells of all the time until its telling. The server takes a note's
// hours as those of the note's time, which is the time of its sending: with the hours that the
// alarm fell due with, a daily report made between the two would have said more, and the
// server's count would go back. The voltage and the bursts in the note are those of the same
// time, so that its text does not say "no sun" of hours that had some; the repeat after it
// tells of the time since the telling.
static void testAlarmToldLate() {
  start();
  wipeFlash();
  gStorage = false;  // so that only the note takes memory
  unsigned long ms = polls(kMin, kMin, 1560, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 93540);
  heapLeft(0);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);  // 26 hours: the alarm, and no memory for its note
  CHECK(gPanelWatch.alert());
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_NUM(gPanelWatch.owed().darkSec, 93600);
  CHECK_NUM(gPanelWatch.owedNow().darkSec, 93600);
  // Five hours more without memory, with three minutes of sun in a burst in them.
  ms = polls(ms + kMin, kMin, 100, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 3, kDarkB, 17.5f, 0.1f);
  ms = polls(ms + kMin, kMin, 197, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 111600);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gSerialLogs.size(), 0);
  // What is owed is the alarm as it fell due; told now, it would say the hours of now, with
  // the burst that came since.
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_NUM(gPanelWatch.owed().darkSec, 93600);
  CHECK_NUM(gPanelWatch.owed().sunSec, 0);
  CHECK_NUM(gPanelWatch.owedNow().darkSec, 111600);
  CHECK_NUM(gPanelWatch.owedNow().sunSec, 180);
  heapLeft(-1);
  // A daily report that goes out now says 31 hours.
  CHECK(daily(true).find("\"dark\":31") != std::string::npos);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);  // memory is there again: 31 hours and a minute
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].file, "alarm.qo");
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":31,"
               "\"avMax\":17.5,\"sunM\":3,\"bv\":12.6,\"av\":0.3,\"ic\":0,\"se\":true}");
  }
  CHECK_NUM(gSerialLogs.size(), 1);
  if (gSerialLogs.size() == 1) {
    CHECK_TEXT(gSerialLogs[0], "Solar panel: no steady sun for 31 h (panel 17.50V at most, battery 12.60V)");
  }
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  CHECK(gPanelWatch.owedNow().event == panelday::EVENT_NONE);
  // The repeat comes 24 hours after the alarm fell due, and not after its note: at 50 hours. It
  // tells of the time since the alarm was told, in which the panel showed nothing: the burst
  // was the alarm's to tell, and is not told twice.
  ms = polls(ms + kMin, kMin, 1138, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 179940);
  CHECK_NUM(gNotes.size(), 1);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 2);
  if (gNotes.size() == 2) {
    CHECK_TEXT(gNotes[1].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":50,"
               "\"avMax\":0.3,\"bv\":12.6,\"av\":0.3,\"ic\":0,\"se\":true}");
  }

  // A repeat that is told late does the same: it fell due at 50 hours, and is told at 53, with
  // the two minutes of sun that the three hours between had.
  start();
  wipeFlash();
  gStorage = false;
  ms = polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);  // the alarm, told as it fell due
  CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":26,"));
  ms = polls(ms + kMin, kMin, 1439, kDarkB, kDarkP, kDarkA);
  heapLeft(0);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);  // 50 hours: the repeat, and no memory
  CHECK_NUM(gPanelWatch.darkSec(), 180000);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_STILL_DARK);
  ms = polls(ms + kMin, kMin, 100, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 2, kDarkB, 16.5f, 0.1f);
  ms = polls(ms + kMin, kMin, 78, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK_NUM(gPanelWatch.owed().darkSec, 180000);
  heapLeft(-1);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 2);
  CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":53,\"avMax\":16.5,\"sunM\":2,\"bv\":12.6,"));
  // ... and the next repeat, at 74 hours, tells of the 21 hours since: nothing.
  ms = polls(ms + kMin, kMin, 1258, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 2);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 3);
  CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":74,\"avMax\":0.3,\"bv\":12.6,"));

  // The sun's return is told as it was, however late: it says for how long the panel had been
  // without sun when the sun came back, and that time has ended.
  ms = darkUntilTheAlarm();
  gStorage = false;
  heapLeft(0);
  ms = polls(ms + kMin, kMin, 11, kSunB, kSunP, kSunA);  // ten minutes of steady sun: its return, and no memory
  CHECK(!gPanelWatch.alert());
  CHECK(gPanelWatch.owed().event == panelday::EVENT_BACK);
  const uint32_t darkThen = gPanelWatch.owed().darkSec;
  CHECK(darkThen >= 93600);
  ms = polls(ms + kMin, kMin, 200, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK_NUM(gPanelWatch.owed().darkSec, darkThen);
  CHECK_NUM(gPanelWatch.owedNow().darkSec, darkThen);
  heapLeft(-1);
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":26,"));
  CHECK_NUM(gOpenFiles, 0);
}

// The sun's return told late, at a poll without sun, tells what the poll that brought the sun back
// read: not "sun again" with the 0.3 V of a dark panel (the review's fourteenth round). The flash
// copy keeps those readings with the return that is owed, so a restart before its note does not
// lose them either.
static void testLateReturnTellsItsOwnReadings() {
  unsigned long ms = darkUntilTheAlarm();
  gStorage = false;  // so that only the note takes memory
  heapLeft(0);
  ms = polls(ms + kMin, kMin, 11, kSunB, kSunP, kSunA);  // the sun's return, and no memory for its note
  CHECK(gPanelWatch.owed().event == panelday::EVENT_BACK);
  CHECK_NUM(gNotes.size(), 1);
  heapLeft(-1);
  gSerialLogs.clear();
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);  // memory again, at a poll without sun
  CHECK_NUM(gNotes.size(), 2);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":26,\"bv\":13.2,\"av\":18.4,\"ic\":3,\"se\":true}"));
  CHECK_NUM(gSerialLogs.size(), 1);
  if (gSerialLogs.size() == 1) {
    CHECK_TEXT(gSerialLogs[0], "Solar panel: sun again after 26 h (panel 18.40V)");
  }
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);

  // Over a restart: the copy written with the return keeps its readings, and the note made after
  // the restart, at a poll without sun, tells them.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 11, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  const std::string owingBack = gNotes.size() == 2 ? gNotes[1].flashThen : "";
  start();
  putFlash(owingBack);
  panelDayReady();
  CHECK(gPanelWatch.owed().event == panelday::EVENT_BACK);
  poll(kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":26,\"bv\":13.2,\"av\":18.4,\"ic\":3,\"se\":true}"));

  // A copy of the version before owes the return without its readings: the note gives the
  // battery's of the poll at which it is made, and neither the panel's voltage nor the current.
  std::string older = owingBack;
  const std::string kKept = ",\"evB\":13.2,\"evA\":18.4,\"evI\":3";
  const std::string::size_type keptAt = older.find(kKept);
  CHECK(keptAt != std::string::npos);
  if (keptAt != std::string::npos) older.erase(keptAt, kKept.size());
  start();
  putFlash(older);
  panelDayReady();
  CHECK(gPanelWatch.owed().event == panelday::EVENT_BACK);
  gSerialLogs.clear();
  poll(kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":26,\"bv\":12.6,\"se\":true}"));
  CHECK_NUM(gSerialLogs.size(), 1);
  if (gSerialLogs.size() == 1) {
    CHECK_TEXT(gSerialLogs[0], "Solar panel: sun again after 26 h");
  }

  // The poll that brought the sun back did not read the panel's voltage (its current showed the
  // sun): the late note has no "av", though the poll at which it is made read one. Then one that
  // did not read the current: no "ic".
  for (int without = 0; without < 2; ++without) {
    ms = darkUntilTheAlarm();
    gStorage = false;
    heapLeft(0);
    ms = polls(ms + kMin, kMin, 10, kSunB, kSunP, kSunA);
    ms += kMin;
    pollWithout(ms, kSunB, without == 1, without == 1 ? kSunP : 0.0f, without == 0, without == 0 ? kSunA : 0.0f);
    CHECK(gPanelWatch.owed().event == panelday::EVENT_BACK);
    CHECK_NUM(gNotes.size(), 1);
    heapLeft(-1);
    gSerialLogs.clear();
    ms += kMin;
    poll(ms, kDarkB, kDarkP, kDarkA);
    CHECK_NUM(gNotes.size(), 2);
    CHECK(lastNoteSays(without == 0 ? "\"alert\":\"panel_ok\",\"h\":26,\"bv\":13.2,\"ic\":3,\"se\":true}"
                                    : "\"alert\":\"panel_ok\",\"h\":26,\"bv\":13.2,\"av\":18.4,\"se\":true}"));
    CHECK_NUM(gSerialLogs.size(), 1);
    if (gSerialLogs.size() == 1) {
      CHECK_TEXT(gSerialLogs[0], without == 0 ? "Solar panel: sun again after 26 h"
                                              : "Solar panel: sun again after 26 h (panel 18.40V)");
    }
  }

  // Told at a poll with sun that read other figures, the note still gives the return's poll.
  ms = darkUntilTheAlarm();
  gStorage = false;
  heapLeft(0);
  ms = polls(ms + kMin, kMin, 11, kSunB, kSunP, kSunA);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_BACK);
  heapLeft(-1);
  ms += kMin;
  poll(ms, 13.5f, 19.1f, 4.2f);
  CHECK_NUM(gNotes.size(), 2);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":26,\"bv\":13.2,\"av\":18.4,\"ic\":3,\"se\":true}"));
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  CHECK_NUM(gOpenFiles, 0);
}

static bool anyNoteSays(const char *text) {
  for (size_t i = 0; i < gNotes.size(); ++i) {
    if (gNotes[i].json.find(text) != std::string::npos) {
      return true;
    }
  }
  return false;
}

// An alarm that is told late is not told while the sun is on (panelday::Watch::owedNow()): the
// run of sun may turn steady, and then the sun's return is what the client has to say. Told in
// the run, the alarm counted the run's sun so far as sun in bursts, and its text sent someone
// to look for a loose connection ten minutes before "panel_ok".
static void testLateAlarmWaitsForTheSun() {
  // The memory is back just as the sun comes up, four hours after the alarm fell due. Nothing
  // is told at the ten polls of the run, and the eleventh makes the sun steady: "panel_ok" is
  // the one note, and no "panel_dark" goes out at all.
  start();
  wipeFlash();
  gStorage = false;  // so that only the note takes memory
  unsigned long ms = polls(kMin, kMin, 1560, kDarkB, kDarkP, kDarkA);
  heapLeft(0);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);  // 26 hours: the alarm, and no memory for its note
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  ms = polls(ms + kMin, kMin, 240, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 108000);
  CHECK_NUM(gNotes.size(), 0);
  heapLeft(-1);
  for (int i = 1; i <= 10; ++i) {
    ms += kMin;
    poll(ms, kSunB, kSunP, kSunA);
    CHECK_NUM(gNotes.size(), 0);
    CHECK_NUM(gSerialLogs.size(), 0);
    CHECK(gPanelWatch.alert());
    CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
    CHECK_NUM(gPanelWatch.owed().darkSec, 93600);
    CHECK(gPanelWatch.owedNow().event == panelday::EVENT_NONE);
  }
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_ok\",\"h\":30,"
               "\"bv\":13.2,\"av\":18.4,\"ic\":3,\"se\":true}");
  }
  CHECK(!anyNoteSays("panel_dark"));
  CHECK_NUM(gSerialLogs.size(), 1);
  if (gSerialLogs.size() == 1) {
    CHECK_TEXT(gSerialLogs[0], "Solar panel: sun again after 30 h (panel 18.40V)");
  }
  CHECK(!gPanelWatch.alert());
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);

  // The same, and the run of sun breaks off after four minutes: the poll after it tells the
  // alarm, with those minutes as the burst that they were.
  start();
  wipeFlash();
  gStorage = false;
  ms = polls(kMin, kMin, 1560, kDarkB, kDarkP, kDarkA);
  heapLeft(0);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 240, kDarkB, kDarkP, kDarkA);
  heapLeft(-1);
  ms = polls(ms + kMin, kMin, 4, kDarkB, 17.5f, 0.1f);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gSerialLogs.size(), 0);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":30,"
               "\"avMax\":17.5,\"sunM\":4,\"bv\":12.6,\"av\":0.3,\"ic\":0,\"se\":true}");
  }
  CHECK_NUM(gSerialLogs.size(), 1);
  if (gSerialLogs.size() == 1) {
    CHECK_TEXT(gSerialLogs[0], "Solar panel: no steady sun for 30 h (panel 17.50V at most, battery 12.60V)");
  }
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  CHECK(gPanelWatch.alert());

  // A restart with the alarm still owed, and the first poll after it shows sun. Before, that
  // poll told the alarm, with the second of sun that it counts as "1 min in bursts". Now
  // nothing is told and nothing is written, and the alarm stays owed.
  start();
  wipeFlash();
  polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  const std::string owing = gNotes.empty() ? "" : gNotes[0].flashThen;
  CHECK(owing.find("\"ev\":1,") != std::string::npos);
  start();
  putFlash(owing);
  panelDayReady();
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK(gPanelWatch.owedNow().event == panelday::EVENT_DARK);  // before any poll: no sun has shown
  poll(kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gWrites, 0);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_TEXT(flash(), owing);
  // It was one reading: the next poll shows no sun and tells the alarm, with that second.
  poll(2 * kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].json,
               "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796400000,\"alert\":\"panel_dark\",\"h\":26,"
               "\"avMax\":18.4,\"sunM\":1,\"bv\":12.6,\"av\":0.3,\"ic\":0,\"se\":true}");
    CHECK_TEXT(gNotes[0].flashThen, owing);
  }
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  CHECK_NUM(gWrites, 1);
  // Or the sun stays: ten minutes after the restart "panel_ok" is the one note.
  start();
  putFlash(owing);
  panelDayReady();
  ms = polls(kMin, kMin, 10, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gWrites, 0);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  poll(ms + kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":26,"));
  CHECK(!anyNoteSays("panel_dark"));
  CHECK(flash().find("\"ev\"") == std::string::npos && flash().find("\"al\":0,") != std::string::npos);

  // A repeat that is owed over a restart into CRITICAL_HIBERNATE waits for the sun as well:
  // it is left out at the first poll that shows none.
  start();
  wipeFlash();
  polls(kMin, kMin, 1561 + 1440, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 2);
  const std::string owingRepeat = gNotes.size() == 2 ? gNotes[1].flashThen : "";
  CHECK(owingRepeat.find("\"ev\":2,") != std::string::npos);
  start();
  putFlash(owingRepeat);
  panelDayReady();
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  poll(kMin, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 0);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_STILL_DARK);
  CHECK_NUM(gWrites, 0);
  poll(2 * kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 0);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  CHECK_NUM(gWrites, 1);
  CHECK(flash().find("\"ev\"") == std::string::npos && flash().find("\"al\":1,") != std::string::npos);
  CHECK_NUM(gOpenFiles, 0);
}

// The flash copy while an alarm is owed. The watch goes to flash when the alarm falls due, and
// then as at any other time: every 6 hours, and at each daily report. So a client that restarts
// between an alarm's note and the write after it tells the alarm a second time as the last of
// those copies has it: with that copy's hours and figures, which are not those the alarm fell
// due with where a later copy was written, and not those of the first telling either.
static void testSecondTellingIsTheLastCopys() {
  // How often the alarm's note asks for memory when it gets none: the next case lets exactly
  // that many asks fail, so that the note is not made and the write after it is.
  start();
  wipeFlash();
  gStorage = false;
  unsigned long ms = polls(kMin, kMin, 1560, kDarkB, kDarkP, kDarkA);
  heapLeft(0);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  const long asks = gAlloc.failed;
  CHECK(asks > 0);
  CHECK_NUM(gNotes.size(), 0);

  // The alarm falls due at 26 hours: the copy is written (one ask for memory), and the note has
  // none. Two minutes of sun at 28 hours. At 32 hours the 6-hourly write falls due and is made,
  // with the alarm still owed. Three minutes of sun at 33 hours. At 34 hours the note is made.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 1560, kDarkB, kDarkP, kDarkA);
  const int writesBefore = gWrites;
  heapLeft(1);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gWrites, writesBefore + 1);
  CHECK_NUM(gNotes.size(), 0);
  CHECK(flash().find("\"dark\":93600,") != std::string::npos && flash().find("\"ev\":1,\"evD\":93600,") != std::string::npos);
  // A try at the note that fails writes nothing, also when there is memory for a write just
  // after it: the copy is written for an event and after a telling, and never for a try, or a
  // client that is short of memory would write its flash at every poll.
  heapLeft(0, asks);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gAlloc.failed, asks);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gWrites, writesBefore + 1);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  heapLeft(0);
  ms = polls(ms + kMin, kMin, 117, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 2, kDarkB, 17.5f, 0.1f);
  ms = polls(ms + kMin, kMin, 239, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 115140);
  CHECK_NUM(gWrites, writesBefore + 1);
  heapLeft(0, asks);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);  // 32 hours: no note, and the 6-hourly write
  CHECK_NUM(gAlloc.failed, asks);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gWrites, writesBefore + 2);
  const std::string sixHourly = flash();
  CHECK_TEXT(dayOf(sixHourly), "{\"ver\":1,\"seen\":115200,\"sun\":120,\"vMax\":17.5,\"wMax\":1.26,\"dark\":115200,\"al\":1,\"rep\":21600,"
                        "\"dV\":17.5,\"dSun\":120,\"ev\":1,\"evD\":93600,\"evV\":0.3,\"evS\":0}");
  heapLeft(0);
  ms = polls(ms + kMin, kMin, 58, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 3, kDarkB, 18.0f, 0.1f);
  ms = polls(ms + kMin, kMin, 58, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gWrites, writesBefore + 2);
  heapLeft(-1);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);  // 34 hours: the first telling
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":34,\"avMax\":18,\"sunM\":5,\"bv\":12.6,"));
  CHECK_TEXT(gNotes.empty() ? "" : gNotes[0].flashThen.c_str(), sixHourly.c_str());
  CHECK(flash().find("\"ev\"") == std::string::npos);
  // A restart before the write that followed the note: the copy is the 6-hourly one, and the
  // second telling says 32 hours with the two minutes of the first burst. Not the 26 hours
  // that the alarm fell due with, and not the 34 of the first telling.
  start();
  putFlash(sixHourly);
  panelDayReady();
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_NUM(gPanelWatch.owed().darkSec, 93600);
  poll(kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":32,\"avMax\":17.5,\"sunM\":2,\"bv\":12.6,"));
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);

  // The same with the copy that a daily report writes: the alarm falls due at 26 hours, a burst
  // at 28, the report at 29 (its solar block says 29 hours), a burst at 30, and the note at 31.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 1560, kDarkB, kDarkP, kDarkA);
  heapLeft(1);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  heapLeft(0);
  ms = polls(ms + kMin, kMin, 118, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 2, kDarkB, 17.5f, 0.1f);
  ms = polls(ms + kMin, kMin, 60, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.darkSec(), 104400);
  heapLeft(-1);
  CHECK(daily(true).find("\"dark\":29") != std::string::npos);
  finishPanelDay();
  const std::string atReport = flash();
  CHECK_TEXT(dayOf(atReport), "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":104400,\"al\":1,\"rep\":10800,"
                       "\"dV\":17.5,\"dSun\":120,\"ev\":1,\"evD\":93600,\"evV\":0.3,\"evS\":0}");
  heapLeft(0);
  ms = polls(ms + kMin, kMin, 58, kDarkB, kDarkP, kDarkA);
  ms = polls(ms + kMin, kMin, 3, kDarkB, 18.0f, 0.1f);
  ms = polls(ms + kMin, kMin, 58, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 0);
  heapLeft(-1);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":31,\"avMax\":18,\"sunM\":5,\"bv\":12.6,"));
  CHECK_TEXT(gNotes.empty() ? "" : gNotes[0].flashThen.c_str(), atReport.c_str());
  start();
  putFlash(atReport);
  panelDayReady();
  poll(kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":29,\"avMax\":17.5,\"sunM\":2,\"bv\":12.6,"));
  // And where that telling has to wait in its turn (here for three hours without memory), its
  // hours are the copy's with the time since the restart.
  start();
  putFlash(atReport);
  panelDayReady();
  heapLeft(0);
  ms = polls(kMin, kMin, 181, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 0);
  heapLeft(-1);
  poll(ms + kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":32,\"avMax\":17.5,\"sunM\":2,\"bv\":12.6,"));
  CHECK_NUM(gOpenFiles, 0);
}

// ---------------------------------------------------------------------------------------------
// Round 8: how far apart the tries at a poll really come, and the reading that a start takes
// ---------------------------------------------------------------------------------------------

// The three times from one try at a poll to the next that the client keeps, the newest first.
#define CHECK_GAPS(g0, g1, g2)            \
  do {                                    \
    CHECK_NUM(gSolarTryGapsMs[0], (g0));  \
    CHECK_NUM(gSolarTryGapsMs[1], (g1));  \
    CHECK_NUM(gSolarTryGapsMs[2], (g2));  \
  } while (0)
// What the watch is told with these three kept (panelPollSpacingMs()).
static uint32_t toldWith(uint32_t g0, uint32_t g1, uint32_t g2) {
  gSolarTryGapsMs[0] = g0;
  gSolarTryGapsMs[1] = g1;
  gSolarTryGapsMs[2] = g2;
  return panelPollSpacingMs();
}
// A client that starts, as setup() does it for the charger and the panel's watch, in its order
// (extract.py looks at that): the solar reader is begun, which takes its first reading `ms`
// after the start and gets `read` for it, and then the flash copy is read (its first
// `opensToFail` tries do not open it). The flash is as the test left it.
static void setupAt(unsigned long ms, const Read &read, uint16_t intervalSec = 60, int opensToFail = 0) {
  start();
  gConfig.solarCharger.pollIntervalSec = intervalSec;
  gMillis = ms;
  gSolarManager.on = false;
  gBeginRead = read;
  if (gConfig.solarCharger.enabled) {
    gSolarManager.begin(gConfig.solarCharger);
  }
  gBeginRead = failedRead();
  gOpensToFail = opensToFail;
  panelDayReady();
}
// One pass of loop() at `ms` in which the reader itself says whether a poll is due, by its
// interval, as SolarManager::poll() has it (gSolarManager.byInterval). `read` is what the
// charger answers if one is.
static void passBy(unsigned long ms, const Read &read) {
  gMillis = ms;
  passBeforePoll();
  gNextRead = read;
  solarPass(ms);
}

// Every try at a poll is timed, and the last three times from one to the next are kept.
static void testTriesAreTimed() {
  start();
  wipeFlash();
  CHECK(!gSolarTryTimed);
  CHECK_GAPS(0, 0, 0);
  // The first try has none before it: no time is kept for it.
  poll(5000, kDarkB, kDarkP, kDarkA);
  CHECK(gSolarTryTimed);
  CHECK_NUM(gSolarTryAtMillis, 5000);
  CHECK_GAPS(0, 0, 0);
  CHECK_NUM(panelPollSpacingMs(), 60000);
  // A poll that fails is timed when it is over: this one held the loop for 6.2 s of timeouts.
  failedPoll(65000, 6200);
  CHECK_NUM(gSolarTryAtMillis, 71200);
  CHECK_GAPS(66200, 0, 0);
  // One that succeeds is timed as its reading is, which is the time that the watch is given:
  // so the times between two polls that the watch takes add up to what the later one stands for.
  Read r = goodRead(kDarkB, kDarkP, kDarkA);
  r.takesMs = 250;
  pass(125000, r);
  CHECK_NUM(gSolarManager.data.lastReadMillis, 125250);
  CHECK_NUM(gSolarTryAtMillis, 125250);
  CHECK_GAPS(54050, 66200, 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 120);  // 120.25 s
  CHECK_NUM(panelPollSpacingMs(), 60000);       // a third of the two is less than the settings give
  // The three newest are kept.
  failedPoll(185000, 1000);
  CHECK_GAPS(60750, 54050, 66200);
  poll(245000, kDarkB, kDarkP, kDarkA);
  CHECK_GAPS(59000, 60750, 54050);
  CHECK_NUM(gPanelWatch.today().seenSec, 240);  // 120.25 s and 119.75 s
  // A poll that the watch passes over, for its battery voltage that is no number, is a try like
  // any other.
  poll(305000, NAN, kDarkP, kDarkA);
  CHECK_GAPS(60000, 59000, 60750);
  CHECK_NUM(gSolarTryAtMillis, 305000);
  CHECK_NUM(gPanelWatch.today().seenSec, 240);
  // A pass of loop() without a poll times nothing ...
  idlePass(335000);
  CHECK_GAPS(60000, 59000, 60750);
  CHECK_NUM(gSolarTryAtMillis, 305000);
  // ... nor does one in which the charger is not polled: the times stay as they are.
  gSolarManager.on = false;
  pass(365000, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_GAPS(60000, 59000, 60750);
  CHECK_NUM(gSolarTryAtMillis, 305000);
  gSolarManager.on = true;
  poll(425000, kDarkB, kDarkP, kDarkA);
  CHECK_GAPS(120000, 60000, 59000);
  CHECK_NUM(gPanelWatch.today().seenSec, 240);  // the first poll after the polls stopped

  // The clock of millis() starts over after 49.7 days: a time across that is what it is, for a
  // poll that succeeds and for one that fails.
  start();
  wipeFlash();
  poll(0xFFFFFF00UL, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gSolarTryAtMillis, 0xFFFFFF00UL);
  poll(0x100000100UL, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gSolarTryAtMillis, 0x100UL);
  CHECK_GAPS(512, 0, 0);
  failedPoll(0x100000100UL + 60000UL, 300);
  CHECK_GAPS(60300, 512, 0);
  start();
  wipeFlash();
  failedPoll(0xFFFFFF00UL);
  CHECK_NUM(gSolarTryAtMillis, 0xFFFFFF00UL);
  failedPoll(0x100000000UL, 0x100);
  CHECK_NUM(gSolarTryAtMillis, 0x100UL);
  CHECK_GAPS(512, 0, 0);
  poll(0x100000100UL + 60000UL, kDarkB, kDarkP, kDarkA);
  CHECK_GAPS(60000, 512, 0);

  // What the watch is told of them: a third of what the three add up to, in whole milliseconds,
  // where that is more than the settings give. Polls set to a minute, in the normal power state:
  start();
  CHECK_NUM(solarPollSpacingMs(), 60000);
  CHECK_NUM(toldWith(0, 0, 0), 60000);
  CHECK_NUM(toldWith(60000, 60000, 60000), 60000);
  CHECK_NUM(toldWith(60000, 60000, 60003), 60001);
  CHECK_NUM(toldWith(60001, 60001, 60000), 60000);
  CHECK_NUM(toldWith(970000, 0, 0), 323333);
  CHECK_NUM(toldWith(0, 970000, 0), 323333);
  CHECK_NUM(toldWith(0, 0, 970000), 323333);
  CHECK_NUM(toldWith(970000, 970000, 0), 646666);
  CHECK_NUM(toldWith(970000, 0, 970000), 646666);
  CHECK_NUM(toldWith(0, 970000, 970000), 646666);
  CHECK_NUM(toldWith(970000, 970000, 970000), 970000);
  CHECK_NUM(toldWith(970000, 60000, 60000), 363333);
  CHECK_NUM(toldWith(60000, 970000, 60000), 363333);
  CHECK_NUM(toldWith(60000, 60000, 970000), 363333);
  CHECK_NUM(toldWith(100000, 200000, 600000), 300000);
  CHECK_NUM(toldWith(600000, 100000, 200000), 300000);
  // An hour at the most.
  CHECK_NUM(SOLAR_TRY_SPACING_MAX_MS, 3600000UL);
  CHECK_NUM(toldWith(3600000UL, 3600000UL, 3599999UL), 3599999UL);
  CHECK_NUM(toldWith(3600000UL, 3600000UL, 3600000UL), 3600000UL);
  CHECK_NUM(toldWith(3600001UL, 3600001UL, 3600001UL), 3600000UL);
  CHECK_NUM(toldWith(10800003UL, 0, 0), 3600000UL);
  CHECK_NUM(toldWith(0, 0, 10799999UL), 3599999UL);
  // Times of weeks, as a client keeps them whose solar monitoring was off for that long: what
  // they add up to does not fit 32 bits, and is still the hour.
  CHECK_NUM(toldWith(0xFFFFFFFFUL, 0xFFFFFFFFUL, 0xFFFFFFFFUL), 3600000UL);
  CHECK_NUM(toldWith(0xFFFFFFFFUL, 2, 0), 3600000UL);
  CHECK_NUM(toldWith(0x80000000UL, 0x80000000UL, 6), 3600000UL);
  CHECK_NUM(toldWith(6, 0x80000000UL, 0x80000000UL), 3600000UL);
  // What the settings give is the least: in CRITICAL_HIBERNATE polls set to a minute come 5
  // minutes apart, and polls set to 7 minutes come 10 minutes apart.
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  CHECK_NUM(toldWith(0, 0, 0), 300000);
  CHECK_NUM(toldWith(302500, 302500, 0), 300000);
  CHECK_NUM(toldWith(302500, 302500, 302500), 302500);
  gConfig.solarCharger.pollIntervalSec = 420;
  CHECK_NUM(toldWith(302500, 302500, 302500), 600000);
  CHECK_NUM(toldWith(606200, 600000, 600000), 602066);
  // Polls set to an hour are told as an hour, whatever the times are ...
  gPowerState = POWER_STATE_NORMAL;
  gConfig.solarCharger.pollIntervalSec = 3600;
  CHECK_NUM(toldWith(0, 0, 0), 3600000UL);
  CHECK_NUM(toldWith(970000, 970000, 970000), 3600000UL);
  CHECK_NUM(toldWith(0xFFFFFFFFUL, 0xFFFFFFFFUL, 0xFFFFFFFFUL), 3600000UL);
  // ... and the longest interval that the config can hold as it is: the hour limits only what
  // is measured.
  gConfig.solarCharger.pollIntervalSec = 65535;
  CHECK_NUM(toldWith(0, 0, 0), 65535000UL);
  CHECK_NUM(toldWith(0xFFFFFFFFUL, 0xFFFFFFFFUL, 0xFFFFFFFFUL), 65535000UL);
}

// A client whose passes of loop() take long: tank sensors that warm up for minutes hold each
// pass, and a pass has one try at a poll in it however short the polls are set. The watch goes
// by how far apart the tries really came.
static void testPassesThatTakeLong() {
  // Passes of 16 minutes and 10 seconds with polls set to a minute (four sensors that warm up for
  // four minutes each, as the review has it). Told the minute, the watch took every poll for the
  // first after an outage: no time counted, no day's figures, and no alarm for a dead panel.
  const unsigned long kPass = 970000UL;
  start();
  wipeFlash();
  poll(kPass, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1}}");
  poll(2 * kPass, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(panelPollSpacingMs(), 323333);
  CHECK_NUM(gPanelWatch.today().seenSec, 970);  // the second poll counts already
  poll(3 * kPass, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(panelPollSpacingMs(), 646666);
  CHECK_NUM(gPanelWatch.today().seenSec, 1940);
  poll(4 * kPass, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(panelPollSpacingMs(), 970000);
  CHECK_NUM(gPanelWatch.today().seenSec, 2910);
  CHECK(daily(true).find("\"panel\":{\"seen\":49,\"sun\":0,") != std::string::npos);
  // The alarm of a panel that gives nothing comes after 26 hours of them.
  unsigned long n = 4;
  while (gNotes.empty() && n < 200) {
    ++n;
    poll(n * kPass, kDarkB, kDarkP, kDarkA);
  }
  CHECK_NUM(n, 98);
  CHECK_NUM(gPanelWatch.darkSec(), 94090);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0.3,"));
  CHECK(gPanelWatch.alert());
  // Steady sun ends it: two polls with sun, a pass apart, are over ten minutes of sun.
  poll(99 * kPass, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 1);
  poll(100 * kPass, kSunB, kSunP, kSunA);
  CHECK_NUM(gNotes.size(), 2);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":26,"));
  CHECK(!gPanelWatch.alert());

  // One poll that fails between two that succeed, and two, are counted as they are with any
  // spacing. Three in a row are an outage.
  start();
  wipeFlash();
  polls(kPass, kPass, 4, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 2910);
  failedPoll(5 * kPass, 6200);
  poll(6 * kPass, kDarkB, kDarkP, kDarkA);
  CHECK_GAPS(963800, 976200, 970000);
  CHECK_NUM(gPanelWatch.today().seenSec, 2910 + 1940);
  failedPoll(7 * kPass, 6200);
  failedPoll(8 * kPass, 6200);
  poll(9 * kPass, kDarkB, kDarkP, kDarkA);
  CHECK_GAPS(963800, 970000, 976200);
  CHECK_NUM(panelPollSpacingMs(), 970000);
  CHECK_NUM(gPanelWatch.today().seenSec, 2910 + 1940 + 2910);
  failedPoll(10 * kPass, 6200);
  failedPoll(11 * kPass, 6200);
  failedPoll(12 * kPass, 6200);
  poll(13 * kPass, kDarkB, kDarkP, kDarkA);
  CHECK_GAPS(963800, 970000, 970000);
  CHECK_NUM(panelPollSpacingMs(), 967933);
  CHECK_NUM(gPanelWatch.today().seenSec, 2910 + 1940 + 2910);
  poll(14 * kPass, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 2910 + 1940 + 2910 + 970);

  // Uneven passes: the sensors are sampled every half hour or so, and the passes between have
  // polls a minute apart. One long pass, then thirteen polls a minute apart, four times over:
  // all of it is counted.
  start();
  wipeFlash();
  unsigned long ms = kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  for (unsigned round = 0; round < 4; ++round) {
    ms += kPass;
    poll(ms, kDarkB, kDarkP, kDarkA);
    CHECK_NUM(panelPollSpacingMs(), round == 0 ? 323333 : 363333);
    ms = polls(ms + kMin, kMin, 13, kDarkB, kDarkP, kDarkA);
    CHECK_NUM(panelPollSpacingMs(), 60000);
  }
  CHECK_NUM(gPanelWatch.today().seenSec, 7000);
  // Polls that fail before the long pass: five of them and the pass are within what the watch
  // allows then (three and a half times a third of 970 s and two minutes, 1271.6 s) ...
  for (unsigned long i = 1; i <= 5; ++i) {
    failedPoll(ms + i * kMin);
  }
  ms += 5 * kMin + kPass;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_GAPS(970000, 60000, 60000);
  CHECK_NUM(panelPollSpacingMs(), 363333);
  CHECK_NUM(gPanelWatch.today().seenSec, 7000 + 1270);
  // ... six are not ...
  ms = polls(ms + kMin, kMin, 3, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 7000 + 1270 + 180);
  for (unsigned long i = 1; i <= 6; ++i) {
    failedPoll(ms + i * kMin);
  }
  ms += 6 * kMin + kPass;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_GAPS(970000, 60000, 60000);
  CHECK_NUM(gPanelWatch.today().seenSec, 7000 + 1270 + 180);
  // ... and neither are the thirteen of an outage that one long pass ends: the one pass does not
  // make the minutes before it long. (The longest of the three times, in place of a third of
  // them all, would count this.)
  ms = polls(ms + kMin, kMin, 3, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 7000 + 1270 + 180 + 180);
  for (unsigned long i = 1; i <= 13; ++i) {
    failedPoll(ms + i * kMin);
  }
  ms += 13 * kMin + kPass;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 7000 + 1270 + 180 + 180);
  // Two polls that fail and a long pass, wherever the long pass comes among the three times:
  // counted.
  ms = polls(ms + kMin, kMin, 3, kDarkB, kDarkP, kDarkA);
  unsigned long seen = 7000 + 1270 + 180 + 180 + 180;
  CHECK_NUM(gPanelWatch.today().seenSec, seen);
  failedPoll(ms + kMin);
  failedPoll(ms + 2 * kMin);
  ms += 2 * kMin + kPass;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_GAPS(970000, 60000, 60000);
  seen += 1090;
  CHECK_NUM(gPanelWatch.today().seenSec, seen);
  failedPoll(ms + kMin);
  failedPoll(ms + kMin + kPass);
  ms += 2 * kMin + kPass;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_GAPS(60000, 970000, 60000);
  seen += 1090;
  CHECK_NUM(gPanelWatch.today().seenSec, seen);
  failedPoll(ms + kPass);
  failedPoll(ms + kPass + kMin);
  ms += 2 * kMin + kPass;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_GAPS(60000, 60000, 970000);
  seen += 1090;
  CHECK_NUM(gPanelWatch.today().seenSec, seen);
}

// Two polls that fail around a change of power state. The client is in CRITICAL_HIBERNATE with
// polls set to five and a half minutes, so they come 10 minutes apart. One fails; the battery
// recovers and the client is back in the normal state, where the next try comes when it is due
// and fails as well; the one after it succeeds, 21 minutes after the last that did. The watch
// used to be told how far apart the polls come in the state at the poll alone (5.5 minutes:
// room for 19.25), and took the 21 minutes for an outage. The tries came 7 minutes apart on
// average, and the 21 minutes are counted.
static void testTwoFailedPollsAroundHibernate() {
  start();
  wipeFlash();
  gConfig.solarCharger.pollIntervalSec = 330;
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  CHECK_NUM(solarPollSpacingMs(), 600000);
  poll(100000, kDarkB, kDarkP, kDarkA);
  poll(700000, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 600);
  failedPoll(1300000, 6200);
  gPowerState = POWER_STATE_NORMAL;
  CHECK_NUM(solarPollSpacingMs(), 330000);
  failedPoll(1630000, 1000);
  poll(1960000, kDarkB, kDarkP, kDarkA);
  CHECK_GAPS(329000, 324800, 606200);
  CHECK_NUM(panelPollSpacingMs(), 420000);
  CHECK_NUM(gPanelWatch.today().seenSec, 600 + 1260);
  // A third poll that fails makes it an outage, as it does in one state.
  failedPoll(2290000, 1000);
  failedPoll(2620000, 1000);
  failedPoll(2950000, 1000);
  poll(3280000, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(panelPollSpacingMs(), 330000);
  CHECK_NUM(gPanelWatch.today().seenSec, 600 + 1260);
}

// The solar reader takes a reading of the charger as it starts (SolarManager::begin()). The
// watch gets it at the next pass of loop(), as of when it was taken: it stands for no time, and
// the first poll after it stands for the time since.
static void testStartsReading() {
  // Polls set to an hour. The reader's first reading comes 2 s after the start, and its first
  // poll is due an hour after the start. Without the start's reading the watch had its first
  // poll then, which stands for no time: the first hour after every start was not counted.
  wipeFlash();
  setupAt(2000, goodRead(kDarkB, kDarkP, kDarkA), 3600);
  gSolarManager.byInterval = true;
  CHECK_NUM(gSolarManager.reads, 1);
  CHECK(gPanelDayReady);
  CHECK(!gSolarTryTimed);  // setup() itself gives the watch nothing
  CHECK(!gPanelReadNoted);
  CHECK(gPanelWatch.today().panelMaxV == 0.0f);
  passBy(30000, failedRead());  // the first pass of loop(), half a minute after the start
  CHECK_NUM(gSolarManager.reads, 1);  // no poll is due
  CHECK(gSolarTryTimed);
  CHECK_NUM(gSolarTryAtMillis, 2000);  // timed as of when it was taken
  CHECK(gPanelReadNoted);
  CHECK_NUM(gPanelNotedReadMillis, 2000);
  CHECK(gPanelWatch.today().panelMaxV == kDarkP);  // the watch has it
  CHECK_NUM(gPanelWatch.today().seenSec, 0);       // and it stands for no time
  CHECK_NUM(gWrites, 0);
  const std::string given = watchText();
  for (unsigned long ms = 60000; ms < kHour; ms += 30000) {
    passBy(ms, failedRead());
  }
  CHECK_NUM(gSolarManager.reads, 1);
  CHECK_GAPS(0, 0, 0);
  CHECK_TEXT(watchText(), given);  // given once
  passBy(kHour, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_NUM(gSolarManager.reads, 2);
  CHECK_GAPS(3598000, 0, 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 3598);  // the first poll counts the time since the start's reading
  passBy(2 * kHour, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_NUM(gPanelWatch.today().seenSec, 7198);

  // A setup() that takes long (a Notecard that is slow to answer), and a first pass of loop()
  // that does: the reading is timed as of when it was taken, not as of the pass that gives it to
  // the watch, so the time to the next try is the time that the next poll stands for.
  wipeFlash();
  setupAt(2000, goodRead(kDarkB, kDarkP, kDarkA));
  idlePass(200000);
  CHECK_NUM(gSolarTryAtMillis, 2000);
  poll(1000000, kDarkB, kDarkP, kDarkA);
  CHECK_GAPS(998000, 0, 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 998);
  // With polls set to a minute a poll is due at the first pass already: the start's reading goes
  // first, and the poll counts the time since it.
  wipeFlash();
  setupAt(2000, goodRead(kDarkB, kDarkP, kDarkA));
  gSolarManager.byInterval = true;
  passBy(200000, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_NUM(gSolarManager.reads, 2);
  CHECK_GAPS(198000, 0, 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 198);
  // A reading taken in the very first millisecond is one too.
  wipeFlash();
  setupAt(0, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_NUM(gSolarManager.data.lastReadMillis, 0);
  idlePass(100);
  CHECK(gSolarTryTimed);
  CHECK(gPanelReadNoted);
  CHECK(gPanelWatch.today().panelMaxV == kDarkP);
  poll(60000, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 60);

  // An alarm that was owed when the client restarted (its note was never made) is told at the
  // start's reading, a pass after the start, and not at the first poll an hour later ...
  start();
  wipeFlash();
  polls(kMin, kMin, 1561, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gNotes.size(), 1);
  const std::string owing = gNotes.empty() ? "" : gNotes[0].flashThen;
  CHECK(owing.find("\"ev\":1,") != std::string::npos);
  putFlash(owing);
  setupAt(2000, goodRead(kDarkB, kDarkP, kDarkA), 3600);
  gSolarManager.byInterval = true;
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_NUM(gNotes.size(), 0);
  passBy(30000, failedRead());
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0.3,"));
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  CHECK_NUM(gWrites, 1);  // the write of a telling, which the first poll's telling made before
  // ... unless that reading shows sun: then it waits, for the poll without sun that it is told
  // at, with the sun since ...
  putFlash(owing);
  setupAt(2000, goodRead(kSunB, kSunP, kSunA), 3600);
  gSolarManager.byInterval = true;
  passBy(30000, failedRead());
  CHECK_NUM(gNotes.size(), 0);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  CHECK_NUM(gWrites, 0);
  passBy(kHour, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":26,\"avMax\":18.4,\"sunM\":1,"));
  CHECK_NUM(gPanelWatch.darkSec(), 93600 + 3598);
  // ... or for steady sun, which takes its place: sun at the start's reading and at the first
  // poll an hour after it.
  putFlash(owing);
  setupAt(2000, goodRead(kSunB, kSunP, kSunA), 3600);
  gSolarManager.byInterval = true;
  passBy(30000, failedRead());
  passBy(kHour, goodRead(kSunB, kSunP, kSunA));
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":26,"));
  CHECK(!gPanelWatch.alert());
  // The alarm that is told at a start's reading without sun stays told when the polls after it
  // show the sun back: the sun's return follows as a note of its own, at the second poll with
  // sun. That is a note and a write of the flash copy more than the polls alone would have made
  // (the control below, a start whose read fails): there the first poll, with sun, holds the
  // alarm back, and the sun's return is sent in its place.
  putFlash(owing);
  setupAt(2000, goodRead(kDarkB, kDarkP, kDarkA), 3600);
  gSolarManager.byInterval = true;
  passBy(30000, failedRead());
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":26,"));
  CHECK_NUM(gWrites, 1);
  passBy(kHour, goodRead(kSunB, kSunP, kSunA));
  CHECK_NUM(gNotes.size(), 1);
  CHECK_NUM(gWrites, 1);
  CHECK(gPanelWatch.alert());
  passBy(2 * kHour, goodRead(kSunB, kSunP, kSunA));
  CHECK_NUM(gNotes.size(), 2);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":27,"));  // 93600 s + 3598 s + 3600 s
  CHECK_NUM(gWrites, 3);
  CHECK(!gPanelWatch.alert());
  putFlash(owing);
  setupAt(2000, failedRead(3200), 3600);
  gSolarManager.byInterval = true;
  passBy(30000, failedRead());
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gWrites, 0);
  passBy(kHour, goodRead(kSunB, kSunP, kSunA));
  CHECK_NUM(gNotes.size(), 0);
  CHECK_NUM(gWrites, 0);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_DARK);
  passBy(2 * kHour, goodRead(kSunB, kSunP, kSunA));
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":27,"));  // 93600 s + 3600 s
  CHECK_NUM(gWrites, 2);
  CHECK(!gPanelWatch.alert());

  // A start's read that fails gives the watch nothing, and is no try that is timed: the first
  // poll is the watch's first, as it was.
  wipeFlash();
  setupAt(2000, failedRead(3200), 3600);
  gSolarManager.byInterval = true;
  CHECK_NUM(gSolarManager.reads, 1);
  passBy(30000, failedRead());
  CHECK(!gSolarTryTimed);
  CHECK(!gPanelReadNoted);
  passBy(kHour, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK(gSolarTryTimed);
  CHECK_GAPS(0, 0, 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  passBy(2 * kHour, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_NUM(gPanelWatch.today().seenSec, 3600);
  // So does a reader whose library does not start: it takes no reading at all.
  wipeFlash();
  start();
  gSolarManager.on = false;
  gSolarManager.beginFails = true;
  gBeginRead = goodRead(kDarkB, kDarkP, kDarkA);
  gMillis = 2000;
  CHECK(!gSolarManager.begin(gConfig.solarCharger));
  panelDayReady();
  CHECK_NUM(gSolarManager.reads, 0);
  idlePass(30000);
  CHECK(!gSolarTryTimed);
  CHECK(!gPanelReadNoted);

  // A start's reading that the watch passes over (no battery voltage) is a try that is timed,
  // and nothing for the watch: the first poll is its first.
  wipeFlash();
  setupAt(2000, goodRead(NAN, kDarkP, kDarkA), 3600);
  gSolarManager.byInterval = true;
  passBy(30000, failedRead());
  CHECK(gSolarTryTimed);
  CHECK(gPanelReadNoted);
  CHECK(gPanelWatch.today().panelMaxV == 0.0f);
  passBy(kHour, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_GAPS(3598000, 0, 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  passBy(2 * kHour, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_NUM(gPanelWatch.today().seenSec, 3600);

  // The flash copy cannot be read at the start. The start's reading is then no reading for the
  // watch, which is not there yet: it is timed and marked as seen, and no try at the copy is
  // made for it, in the first pass or in any pass after. The first poll makes the next try at
  // the copy, as before, and is the first poll of the watch that the copy gives.
  const char *const kCopy = "{\"ver\":1,\"seen\":30000,\"sun\":12000,\"vMax\":18.4,\"wMax\":39.6,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}";
  putFlash(kCopy);
  setupAt(2000, goodRead(kDarkB, kDarkP, kDarkA), 3600, 1);
  gSolarManager.byInterval = true;
  CHECK(!gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 1);
  CHECK_NUM(gOpens, 1);
  passBy(30000, failedRead());
  CHECK(gSolarTryTimed);
  CHECK_NUM(gSolarTryAtMillis, 2000);
  CHECK(gPanelReadNoted);
  CHECK_NUM(gPanelNotedReadMillis, 2000);
  for (unsigned long ms = 60000; ms < kHour; ms += 30000) {
    passBy(ms, failedRead());
  }
  CHECK(!gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 1);
  CHECK_NUM(gOpens, 1);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_TEXT(flash(), kCopy);
  passBy(kHour, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK(gPanelDayReady);
  CHECK_NUM(gOpens, 2);
  CHECK_GAPS(3598000, 0, 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 30000);  // the copy's day, and no time for this poll
  passBy(2 * kHour, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_NUM(gPanelWatch.today().seenSec, 33600);

  // Polls while the copy cannot be read are tries like any other, each timed once: the watch gets
  // none of them, and none is taken for a start's reading at the pass after it. (The start's own
  // read failed here; setup()'s try at the copy and those of two polls do not open it.)
  putFlash(kCopy);
  setupAt(2000, failedRead(), 60, 3);
  CHECK(!gPanelDayReady);
  poll(kMin, kDarkB, kDarkP, kDarkA);
  CHECK(!gPanelDayReady);
  CHECK(gPanelReadNoted);
  CHECK_NUM(gPanelNotedReadMillis, kMin);
  idlePass(kMin + 30000);
  CHECK_GAPS(0, 0, 0);
  CHECK_NUM(gSolarTryAtMillis, kMin);
  poll(2 * kMin, kDarkB, kDarkP, kDarkA);
  idlePass(2 * kMin + 30000);
  CHECK(!gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 3);
  CHECK_GAPS(60000, 0, 0);
  poll(3 * kMin, kDarkB, kDarkP, kDarkA);  // the copy is read: the watch's first poll
  CHECK(gPanelDayReady);
  CHECK_GAPS(60000, 60000, 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 30000);
  idlePass(3 * kMin + 30000);
  CHECK_GAPS(60000, 60000, 0);
  poll(4 * kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 30060);
}

// The start's reading is a poll in all but the time it stands for, and brings what a poll of
// that time would: so a start can bring a note or a write of the flash copy that the polls alone
// would not have made. Each history is played twice: with the start's reading, and with a start
// whose read fails, which is the old outcome (the polls alone).
static void testStartsReadingIsAPoll() {
  // An alarm that falls due at a poll with sun: the 26 hours without steady sun are reached at a
  // poll that shows sun, at which the watch says nothing. New line settings come half a minute
  // later, and the start's reading shows no sun: the alarm is told at it. Steady sun then ends
  // it, with the sun's return: two notes and four writes. The polls alone tell nothing, and
  // write once, when the sun ends the long time without it that the copy holds.
  for (int i = 0; i < 2; ++i) {
    const bool startRead = (i == 0);
    start();
    wipeFlash();
    unsigned long ms = polls(kMin, kMin, 1560, kDarkB, kDarkP, kDarkA);
    CHECK_NUM(gPanelWatch.darkSec(), 93540);
    ms += kMin;
    poll(ms, kSunB, kSunP, kSunA);
    CHECK_NUM(gPanelWatch.darkSec(), 93600);  // 26 hours, at a poll with sun
    CHECK(!gPanelWatch.alert());
    CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
    CHECK_NUM(gNotes.size(), 0);
    const int writesBefore = gWrites;
    gMillis = ms + 30000;
    gBeginRead = startRead ? goodRead(kDarkB, kDarkP, kDarkA) : failedRead(3200);
    configUpdate("{\"solarCharger\":{\"timeoutMs\":2000}}");
    gBeginRead = failedRead();
    idlePass(ms + 34000);
    if (startRead) {
      CHECK_NUM(gNotes.size(), 1);
      CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":26,\"avMax\":18.4,\"sunM\":1,"));
      CHECK(gPanelWatch.alert());
      CHECK_NUM(gWrites, writesBefore + 2);
    } else {
      CHECK_NUM(gNotes.size(), 0);
      CHECK(!gPanelWatch.alert());
      CHECK_NUM(gWrites, writesBefore);
    }
    ms = polls(ms + kMin, kMin, 10, kSunB, kSunP, kSunA);
    CHECK_NUM(gNotes.size(), startRead ? 1 : 0);
    CHECK_NUM(gWrites, writesBefore + (startRead ? 2 : 0));
    ms += kMin;
    poll(ms, kSunB, kSunP, kSunA);  // ten minutes after the first poll with sun after the start
    CHECK_NUM(gPanelWatch.darkSec(), 0);
    CHECK(!gPanelWatch.alert());
    if (startRead) {
      CHECK_NUM(gNotes.size(), 2);
      CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":26,"));  // 94,230 s
      CHECK_NUM(gWrites, writesBefore + 4);
    } else {
      CHECK_NUM(gNotes.size(), 0);
      CHECK_NUM(gWrites, writesBefore + 1);
    }
  }

  // The same for a repeat: 24 hours since the alarm are reached at a poll with sun. A firmware
  // update 20 s later cannot be staged, and the reading of the reader's start again shows no
  // sun: the repeat is told at it, as the sun's return is after it. The polls alone tell the
  // sun's return only. (Both write the copy at the try at the update.)
  for (int i = 0; i < 2; ++i) {
    const bool startRead = (i == 0);
    unsigned long ms = darkUntilTheAlarm();
    ms = polls(ms + kMin, kMin, 1439, kDarkB, kDarkP, kDarkA);
    CHECK_NUM(gNotes.size(), 1);
    ms += kMin;
    poll(ms, kSunB, kSunP, kSunA);
    CHECK_NUM(gPanelWatch.darkSec(), 180000);
    CHECK_NUM(gNotes.size(), 1);  // 24 hours since the alarm, at a poll with sun
    const int writesBefore = gWrites;
    updateReady();
    gMillis = ms + 20000;
    gBeginRead = startRead ? goodRead(kDarkB, kDarkP, kDarkA) : failedRead(3200);
    enableDfuMode();
    gBeginRead = failedRead();
    CHECK_TEXT(gDfuOrder, "peuob");
    CHECK_NUM(gWrites, writesBefore + 1);
    idlePass(ms + 25000);
    if (startRead) {
      CHECK_NUM(gNotes.size(), 2);
      CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":50,\"avMax\":18.4,\"sunM\":1,"));
      CHECK_NUM(gWrites, writesBefore + 3);
    } else {
      CHECK_NUM(gNotes.size(), 1);
      CHECK_NUM(gWrites, writesBefore + 1);
    }
    ms = polls(ms + kMin, kMin, 10, kSunB, kSunP, kSunA);
    CHECK_NUM(gNotes.size(), startRead ? 2 : 1);
    ms += kMin;
    poll(ms, kSunB, kSunP, kSunA);
    CHECK_NUM(gNotes.size(), startRead ? 3 : 2);
    CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":50,"));  // 180,640 s, and 180,600 s
    CHECK_NUM(gWrites, writesBefore + (startRead ? 5 : 3));
    CHECK(!gPanelWatch.alert());
  }

  // A reading with sun can begin the ten minutes of steady sun that end an alarm. The alarm is on
  // and told, and the client restarts with polls set to an hour: the start's reading and the first
  // poll an hour after it show sun, and the polls after that do not. With the start's reading
  // that hour is steady sun, and the sun's return is told. The polls alone have one poll with
  // sun, which stands for no time: the alarm stays on.
  for (int i = 0; i < 2; ++i) {
    const bool startRead = (i == 0);
    darkUntilTheAlarm();
    setupAt(2000, startRead ? goodRead(kSunB, kSunP, kSunA) : failedRead(3200), 3600);
    gSolarManager.byInterval = true;
    CHECK(gPanelWatch.alert());
    CHECK_NUM(gPanelWatch.darkSec(), 93600);
    passBy(30000, failedRead());
    CHECK_NUM(gNotes.size(), 0);
    CHECK_NUM(gWrites, 0);
    passBy(kHour, goodRead(kSunB, kSunP, kSunA));
    if (startRead) {
      CHECK_NUM(gNotes.size(), 1);
      CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":26,"));  // 97,198 s
      CHECK_NUM(gWrites, 2);
      CHECK(!gPanelWatch.alert());
      CHECK_NUM(gPanelWatch.darkSec(), 0);
    } else {
      CHECK_NUM(gNotes.size(), 0);
      CHECK_NUM(gWrites, 0);
      CHECK(gPanelWatch.alert());
      CHECK_NUM(gPanelWatch.darkSec(), 93600);
    }
    passBy(2 * kHour, goodRead(kDarkB, kDarkP, kDarkA));
    CHECK_NUM(gNotes.size(), startRead ? 1 : 0);
    CHECK_NUM(gPanelWatch.darkSec(), startRead ? 3600 : 97200);
    CHECK(gPanelWatch.alert() == !startRead);
  }

  // The 6-hourly write of the flash copy can fall on the start's reading: 350 minutes of polls a
  // minute apart, 40 minutes of polls that fail (which write nothing), and new line settings with
  // a good reading, six and a half hours after the start. The daily report then ends the day
  // before the next poll, and its write starts the 6 hours over: that is one write more than the
  // polls alone, for good.
  for (int i = 0; i < 2; ++i) {
    const bool startRead = (i == 0);
    start();
    wipeFlash();
    unsigned long ms = polls(kMin, kMin, 350, kDarkB, kDarkP, kDarkA);
    CHECK_NUM(gWrites, 0);
    for (unsigned long k = 1; k <= 40; ++k) {
      failedPoll(ms + k * kMin);
    }
    ms += 40 * kMin;
    CHECK_NUM(gWrites, 0);
    gMillis = ms + 30000;
    gBeginRead = startRead ? goodRead(kDarkB, kDarkP, kDarkA) : failedRead(3200);
    configUpdate("{\"solarCharger\":{\"timeoutMs\":2000}}");
    gBeginRead = failedRead();
    idlePass(ms + 34000);
    CHECK_NUM(gWrites, startRead ? 1 : 0);
    gMillis = ms + 45000;
    finishPanelDay();  // the daily report
    CHECK_NUM(gWrites, startRead ? 2 : 1);
    polls(ms + kMin, kMin, 30, kDarkB, kDarkP, kDarkA);
    CHECK_NUM(gWrites, startRead ? 2 : 1);
    // The first poll stands in the new day for the quarter minute since the report (the quarter
    // minute from the reading to the report is in neither day), or for none.
    CHECK_NUM(gPanelWatch.today().seenSec, startRead ? 1755 : 1740);
  }

  // The day holds the start's reading. Solar monitoring is switched off and a daily report ends
  // the day (one write); 8 hours later monitoring is switched on, and the start's reading falls
  // on the 6-hourly write. The reader's poll is due at once, in the pass of the switch-on (begin()
  // leaves the time of its last poll as it was), and again a minute later: both fail, and
  // monitoring is switched off again. The next daily report ends a day that holds the reading,
  // with a write. The polls alone write nothing after the first report: their polls failed, and
  // a report while the charger is not polled leaves an empty day.
  for (int i = 0; i < 2; ++i) {
    const bool startRead = (i == 0);
    start();
    wipeFlash();
    const unsigned long ms = polls(kMin, kMin, 6, kDarkB, kDarkP, kDarkA);
    configUpdate("{\"solarCharger\":{\"enabled\":false}}");
    gMillis = ms + 30000;
    finishPanelDay();
    CHECK_NUM(gWrites, 1);
    CHECK(panelday::empty(gPanelWatch.today()));
    gMillis = ms + 8 * kHour;
    gBeginRead = startRead ? goodRead(kDarkB, kDarkP, kDarkA) : failedRead(3200);
    configUpdate("{\"solarCharger\":{\"enabled\":true}}");
    gBeginRead = failedRead();
    gSolarManager.byInterval = true;
    const int readsBefore = gSolarManager.reads;
    passBy(ms + 8 * kHour + 4000, failedRead(3200));
    CHECK_NUM(gSolarManager.reads, readsBefore + 1);  // the poll that was due at once
    CHECK_NUM(gWrites, startRead ? 2 : 1);
    CHECK(panelday::empty(gPanelWatch.today()) == !startRead);
    passBy(ms + 8 * kHour + kMin + 4000, failedRead(3200));
    CHECK_NUM(gSolarManager.reads, readsBefore + 2);
    CHECK_NUM(gWrites, startRead ? 2 : 1);
    gMillis = ms + 8 * kHour + 2 * kMin;
    configUpdate("{\"solarCharger\":{\"enabled\":false}}");
    gMillis = ms + 24 * kHour;
    finishPanelDay();
    CHECK_NUM(gWrites, startRead ? 3 : 1);
    CHECK(panelday::empty(gPanelWatch.today()));
  }
}

// A firmware update that cannot be staged, in the pass of a daily report: loop() makes its solar
// block, then the update's check, then the report (sendDailyReport(), finishPanelDay()). The
// reader's start after the update takes its reading after the solar block, in the day that the
// report ends: it goes to the watch as the day ends, as a poll of that day. The report has gone
// without it, the next day holds none of it, and the next day's first poll stands for the time
// since it. (Given in the next pass, the reading would have counted in the next day: there the
// 18.4 V and 39.6 W of a day in which the panel read 0.3 V and gave nothing.) Played twice: with
// the start's reading, and with a start whose read fails.
static void testDayEndsWithAStartsReading() {
  for (int i = 0; i < 2; ++i) {
    const bool startRead = (i == 0);
    start();
    wipeFlash();
    unsigned long ms = polls(kMin, kMin, 61, kSunB, kSunP, kSunA);  // the last is the report's pass's poll
    CHECK_NUM(gPanelWatch.today().seenSec, 3600);
    CHECK_NUM(gWrites, 0);
    updateReady();
    gMillis = ms + 20000;
    gBeginRead = startRead ? goodRead(kSunB, kSunP, kSunA) : failedRead(3200);
    enableDfuMode();
    gBeginRead = failedRead();
    CHECK_TEXT(gDfuOrder, "peuob");
    CHECK_NUM(gWrites, 1);
    gMillis = ms + 25000;
    CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":60,\"sun\":60,\"vMax\":18.4,\"wMax\":39.6}}}");
    finishPanelDay();
    CHECK(gPanelReadNoted);
    CHECK_NUM(gPanelNotedReadMillis, startRead ? ms + 20000 : ms);  // given as the day ended
    CHECK_NUM(gSolarTryAtMillis, startRead ? ms + 20000 : ms);
    CHECK_GAPS(startRead ? 20000 : 60000, 60000, 60000);
    CHECK(panelday::empty(gPanelWatch.today()));  // and ended with that day
    CHECK_NUM(gWrites, 2);
    const std::string ended = watchText();
    idlePass(ms + 30000);  // the next pass gives nothing
    CHECK_GAPS(startRead ? 20000 : 60000, 60000, 60000);
    CHECK_TEXT(watchText(), ended);
    polls(ms + 80000, kMin, 60, kDarkB, kDarkP, kDarkA);
    // The first of them stands in the new day for the 55 seconds since the report (the 5 from the
    // reading to the report are in neither day), or for none after a start whose read failed; the
    // next day has the panel's 0.3 V either way.
    CHECK_NUM(gPanelWatch.today().seenSec, startRead ? 3595 : 3540);
    CHECK_TEXT(withoutProfile(daily(true)), startRead ? "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":60,\"sun\":0,\"vMax\":0.3,\"wMax\":0}}}"
                                      : "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":59,\"sun\":0,\"vMax\":0.3,\"wMax\":0}}}");
  }

  // A day that the report could not carry (no memory for its figures) is held over: nothing ends
  // and nothing is given as the report passes. The next pass gives the reading, into the day that
  // runs on, and the next report carries it, as one day of two.
  {
    start();
    wipeFlash();
    unsigned long ms = polls(kMin, kMin, 61, kDarkB, kDarkP, kDarkA);
    updateReady();
    gMillis = ms + 20000;
    gBeginRead = goodRead(kSunB, kSunP, kSunA);
    enableDfuMode();
    gBeginRead = failedRead();
    CHECK_NUM(gWrites, 1);
    gMillis = ms + 25000;
    gPanelDayHeldOver = true;
    finishPanelDay();
    CHECK(!gPanelDayHeldOver);
    CHECK_NUM(gPanelNotedReadMillis, ms);
    CHECK(gPanelWatch.today().panelMaxV == kDarkP);
    CHECK_NUM(gPanelWatch.today().seenSec, 3600);
    CHECK_NUM(gWrites, 1);
    idlePass(ms + 30000);
    CHECK_NUM(gPanelNotedReadMillis, ms + 20000);
    CHECK(gPanelWatch.today().panelMaxV == kSunP);  // in the day that runs on
    CHECK_NUM(gPanelWatch.today().seenSec, 3600);     // standing for no time
    poll(ms + 80000, kDarkB, kDarkP, kDarkA);
    CHECK_NUM(gPanelWatch.today().seenSec, 3660);
    CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":61,\"sun\":1,\"vMax\":18.4,\"wMax\":39.6}}}");
  }

  // While the flash copy is still to be read, the reading is timed and marked as the day ends, as
  // it is in a pass, and no try at the copy is made for it: the copy stays as it is, and the next
  // poll makes the next try. The reading never reaches the watch.
  {
    const char *const kCopy = "{\"ver\":1,\"seen\":30000,\"sun\":12000,\"vMax\":18.4,\"wMax\":39.6,\"dark\":0,\"al\":0,\"rep\":0,\"dSun\":0}";
    putFlash(kCopy);
    setupAt(2000, failedRead(), 60, 3);
    CHECK(!gPanelDayReady);
    CHECK_NUM(gOpens, 1);
    poll(kMin, kDarkB, kDarkP, kDarkA);
    CHECK_NUM(gOpens, 2);
    updateReady();
    gMillis = kMin + 20000;
    gBeginRead = goodRead(kSunB, kSunP, kSunA);
    enableDfuMode();
    gBeginRead = failedRead();
    gMillis = kMin + 25000;
    finishPanelDay();
    CHECK_NUM(gOpens, 2);  // no try for it
    CHECK(!gPanelDayReady);
    CHECK_NUM(gPanelNotedReadMillis, kMin + 20000);
    CHECK_NUM(gSolarTryAtMillis, kMin + 20000);
    CHECK_GAPS(20000, 0, 0);
    CHECK_TEXT(flash(), kCopy);
    idlePass(kMin + 30000);
    CHECK_NUM(gOpens, 2);
    CHECK_GAPS(20000, 0, 0);
    poll(2 * kMin, kDarkB, kDarkP, kDarkA);
    CHECK_NUM(gOpens, 3);
    CHECK(!gPanelDayReady);
    poll(3 * kMin, kDarkB, kDarkP, kDarkA);  // the copy reads: its day ended with the report
    CHECK(gPanelDayReady);
    CHECK_NUM(gOpens, 4);
    CHECK_GAPS(60000, 40000, 20000);
    CHECK_NUM(gPanelWatch.today().seenSec, 0);
    CHECK(gPanelWatch.today().panelMaxV == kDarkP);
  }

  // A repeat that is owed from before a restart, in CRITICAL_HIBERNATE, where repeats are left
  // out. A start's reading meets that state where a firmware update fails at the daily check,
  // which runs in it, or where a configuration starts the reader there (one is looked for in that
  // state too, which up to v2.6.0 it was not): setup()'s reading goes to the watch in loop()'s
  // first pass, before updatePowerState() can move the state. Here the restart's own read fails,
  // and the client is put into that state after three passes: so soon updatePowerState() took it
  // there up to v2.6.0. It now takes three readings of the battery, some minutes more, which
  // moves the times below and changes nothing else. The daily check's first run waits for the 2
  // minutes after the start
  // (DAILY_DFU_BOOT_GRACE_MS), and the passes then come 5 minutes apart (POWER_CRITICAL_SLEEP_MS):
  // it runs in the next pass, and the update fails 10 s into it. The failed update's dark reading
  // says the repeat at the pass after, with no note and with the write that follows a telling,
  // and steady sun then ends the alarm with the sun's return. The polls alone hold the repeat back
  // at their first poll, which shows sun, and the sun's return takes its place: the same note,
  // and one write less.
  {
    const unsigned long alarmAt = darkUntilTheAlarm();
    polls(alarmAt + kMin, kMin, 1440, kDarkB, kDarkP, kDarkA);
    CHECK_NUM(gNotes.size(), 2);
    CHECK(lastNoteSays("\"alert\":\"panel_dark\",\"h\":50,"));
    const std::string owingRepeat = gNotes.size() == 2 ? gNotes[1].flashThen : "";
    CHECK(owingRepeat.find("\"ev\":2,") != std::string::npos);
    for (int i = 0; i < 2; ++i) {
      const bool updateRead = (i == 0);
      putFlash(owingRepeat);
      setupAt(2000, failedRead(3200), 3600);
      gSolarManager.byInterval = true;
      passBy(30000, failedRead());
      passBy(30200, failedRead());
      passBy(30400, failedRead());
      gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
      unsigned long passMs = 30400 + 300000;
      passBy(passMs, failedRead());  // no poll is due before an hour after the start
      CHECK(gPanelWatch.alert());
      CHECK(gPanelWatch.owed().event == panelday::EVENT_STILL_DARK);
      CHECK_NUM(gPanelWatch.darkSec(), 180000);
      CHECK_NUM(gWrites, 0);
      updateReady();
      gMillis = passMs + 10000;
      gBeginRead = updateRead ? goodRead(kDarkB, kDarkP, kDarkA) : failedRead(3200);
      enableDfuMode();
      gBeginRead = failedRead();
      CHECK_NUM(gWrites, 1);  // enableDfuMode()'s own write
      passMs = 340400 + 300000;
      passBy(passMs, failedRead());
      CHECK_NUM(gNotes.size(), 0);
      CHECK_NUM(gWrites, updateRead ? 2 : 1);
      CHECK(gPanelWatch.owed().event == (updateRead ? panelday::EVENT_NONE : panelday::EVENT_STILL_DARK));
      while (passMs + 300000 < kHour) {
        passMs += 300000;
        passBy(passMs, failedRead());
      }
      passMs += 300000;
      CHECK_NUM(passMs, 3640400);
      passBy(passMs, goodRead(kSunB, kSunP, kSunA));  // the first poll, an hour after the start
      CHECK_NUM(gNotes.size(), 0);
      CHECK_NUM(gWrites, updateRead ? 2 : 1);
      CHECK_NUM(gPanelWatch.darkSec(), updateRead ? 183300 : 180000);
      for (int k = 0; k < 11; ++k) {
        passMs += 300000;
        passBy(passMs, goodRead(kSunB, kSunP, kSunA));
      }
      CHECK_NUM(gNotes.size(), 0);
      passMs += 300000;
      passBy(passMs, goodRead(kSunB, kSunP, kSunA));  // the second poll, an hour after the first
      CHECK_NUM(gNotes.size(), 1);
      CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":51,"));  // 186,900 s, and 183,600 s
      CHECK_NUM(gWrites, updateRead ? 4 : 3);
      CHECK(!gPanelWatch.alert());
    }
  }

  // A start's reading that a failed update took, and solar monitoring switched off by a config
  // update in the next pass, before its solar block: the reading never goes to the watch, as the
  // charger is not polled, and a daily report while monitoring is off does not look for it.
  // Switched on again, the reader takes a new reading, which is given: the reader's poll is due
  // at once in the pass of the switch-on, and stands for the second since that reading.
  {
    start();
    wipeFlash();
    const unsigned long ms = polls(kMin, kMin, 6, kDarkB, kDarkP, kDarkA);
    updateReady();
    gMillis = ms + 20000;
    gBeginRead = goodRead(kSunB, kSunP, kSunA);
    enableDfuMode();
    gBeginRead = failedRead();
    gMillis = ms + 30000;
    configUpdate("{\"solarCharger\":{\"enabled\":false}}");
    idlePass(ms + 31000);
    CHECK_NUM(gPanelNotedReadMillis, ms);
    CHECK(gPanelWatch.today().panelMaxV == kDarkP);
    CHECK_NUM(gPanelWatch.today().seenSec, 300);
    gMillis = ms + 2 * kHour;
    finishPanelDay();
    CHECK_NUM(gPanelNotedReadMillis, ms);
    CHECK(panelday::empty(gPanelWatch.today()));
    gMillis = ms + 3 * kHour;
    gBeginRead = goodRead(kDarkB, kDarkP, kDarkA);
    configUpdate("{\"solarCharger\":{\"enabled\":true}}");
    gBeginRead = failedRead();
    gSolarManager.byInterval = true;
    passBy(ms + 3 * kHour + 1000, goodRead(kDarkB, kDarkP, kDarkA));
    CHECK_NUM(gSolarManager.reads, 9);  // six polls, the update's start, the switch-on and its poll
    CHECK_NUM(gPanelNotedReadMillis, ms + 3 * kHour + 1000);
    CHECK(gPanelWatch.today().panelMaxV == kDarkP);
    CHECK_NUM(gPanelWatch.today().seenSec, 1);
    passBy(ms + 3 * kHour + kMin + 1000, goodRead(kDarkB, kDarkP, kDarkA));
    CHECK_NUM(gPanelWatch.today().seenSec, 61);
  }
}

// The reader is started again while the client runs: for new line settings from the server,
// after a firmware update that could not be staged, and when solar monitoring is switched on.
// Each start takes a reading, which the watch gets before the next poll (in the very pass, where
// a config update started the reader): it stands for no time, as the polls were stopped before
// it, and the poll after it stands for the time since. A reading that is still to go to the
// watch when the polls start over at another interval is let go.
static void testReaderStartsAgain() {
  // A new Modbus timeout, half a minute after the sixth of the polls a minute apart, with sun.
  start();
  wipeFlash();
  unsigned long ms = polls(kMin, kMin, 6, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.today().seenSec, 300);
  CHECK_NUM(gPanelWatch.darkSec(), 300);
  gMillis = ms + 30000;
  gBeginRead = goodRead(kSunB, kSunP, kSunA);
  configUpdate("{\"solarCharger\":{\"timeoutMs\":2000}}");
  gBeginRead = failedRead();
  CHECK_NUM(gSolarManager.begins, 1);
  CHECK_NUM(gSolarManager.reads, 7);
  CHECK_NUM(gSolarManager.data.lastReadMillis, ms + 30000);
  CHECK_GAPS(60000, 60000, 60000);  // the config update itself gives the watch nothing
  CHECK_NUM(gSolarTryAtMillis, ms);
  idlePass(ms + 31000);  // the next pass of loop()
  CHECK_GAPS(30000, 60000, 60000);
  CHECK_NUM(gSolarTryAtMillis, ms + 30000);
  CHECK_NUM(gPanelNotedReadMillis, ms + 30000);
  CHECK_NUM(gPanelWatch.today().seenSec, 300);  // no time: the reader was stopped before it
  const std::string given = watchText();
  idlePass(ms + 32000);
  idlePass(ms + 45000);
  CHECK_GAPS(30000, 60000, 60000);  // given once
  CHECK_TEXT(watchText(), given);
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);  // the next poll stands for the half minute since
  CHECK_GAPS(30000, 30000, 60000);
  CHECK_NUM(gPanelWatch.today().seenSec, 330);
  // The run of sun started over at the start's reading: steady sun is ten minutes from there.
  ms = polls(ms + kMin, kMin, 9, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.today().seenSec, 870);
  CHECK_NUM(gPanelWatch.darkSec(), 870);  // 9.5 minutes of it
  ms += kMin;
  poll(ms, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.darkSec(), 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 930);

  // A firmware update that cannot be staged: the reader is stopped for it and begun again.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 6, kDarkB, kDarkP, kDarkA);
  updateReady();
  gMillis = ms + 20000;
  gBeginRead = goodRead(kDarkB, kDarkP, kDarkA);
  gBeginRead.takesMs = 250;
  enableDfuMode();
  gBeginRead = failedRead();
  CHECK_TEXT(gDfuOrder, "peuob");
  CHECK_NUM(gSolarManager.data.lastReadMillis, ms + 20250);
  CHECK_GAPS(60000, 60000, 60000);
  idlePass(ms + 21000);
  CHECK_GAPS(20250, 60000, 60000);
  CHECK_NUM(gSolarTryAtMillis, ms + 20250);
  CHECK_NUM(gPanelWatch.today().seenSec, 300);
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 339);  // 39.75 s
  ms += kMin;
  poll(ms, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 399);

  // Solar monitoring switched off, and on again a minute and a half after the last poll. The
  // reader's poll is due at once, in the pass of the switch-on (begin() leaves the time of its
  // last poll as it was): the start's reading goes to the watch before it, and the poll stands
  // for the second since.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 6, kDarkB, kDarkP, kDarkA);
  configUpdate("{\"solarCharger\":{\"enabled\":false}}");
  pass(ms + kMin, goodRead(kDarkB, kDarkP, kDarkA));  // a pass with the charger not polled
  CHECK_NUM(gSolarManager.reads, 6);
  gMillis = ms + 90000;
  gBeginRead = goodRead(kDarkB, kDarkP, kDarkA);
  configUpdate("{\"solarCharger\":{\"enabled\":true}}");
  gBeginRead = failedRead();
  CHECK_NUM(gSolarManager.reads, 7);
  gSolarManager.byInterval = true;
  passBy(ms + 91000, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_NUM(gSolarManager.reads, 8);
  CHECK_GAPS(1000, 90000, 60000);
  CHECK_NUM(gPanelWatch.today().seenSec, 301);
  passBy(ms + 151000, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_NUM(gSolarManager.reads, 9);
  CHECK_NUM(gPanelWatch.today().seenSec, 361);

  // A start whose read fails gives nothing, and the reading of the last poll before it, which
  // the reader still holds, is not given again: the next poll is the first after the stop.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 6, kDarkB, kDarkP, kDarkA);
  gMillis = ms + 30000;
  gBeginRead = failedRead(3200);
  configUpdate("{\"solarCharger\":{\"timeoutMs\":2000}}");
  gBeginRead = failedRead();
  CHECK_NUM(gSolarManager.reads, 7);
  const std::string before = watchText();
  idlePass(ms + 34000);
  CHECK_GAPS(60000, 60000, 60000);
  CHECK_NUM(gSolarTryAtMillis, ms);
  CHECK_TEXT(watchText(), before);
  poll(ms + kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 300);
  poll(ms + 2 * kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 360);
  // Nor is it when the reader's library does not start, with the charger then not polled ...
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 6, kDarkB, kDarkP, kDarkA);
  gMillis = ms + 30000;
  gSolarManager.beginFails = true;
  gBeginRead = goodRead(kDarkB, kDarkP, kDarkA);
  configUpdate("{\"solarCharger\":{\"timeoutMs\":2000}}");
  CHECK(!gSolarManager.isEnabled());
  CHECK_NUM(gSolarManager.reads, 6);
  CHECK(gSolarManager.data.lastPollOk);  // the reader still holds the last poll's reading
  idlePass(ms + 31000);
  CHECK_GAPS(60000, 60000, 60000);
  CHECK_NUM(gSolarTryAtMillis, ms);
  // ... and it starts on a later try, with a reading: that one is given.
  gSolarManager.beginFails = false;
  gMillis = ms + 90000;
  configUpdate("{\"solarCharger\":{\"timeoutMs\":1500}}");
  gBeginRead = failedRead();
  CHECK(gSolarManager.isEnabled());
  CHECK_NUM(gSolarManager.reads, 7);
  idlePass(ms + 91000);
  CHECK_GAPS(90000, 60000, 60000);
  CHECK_NUM(gPanelNotedReadMillis, ms + 90000);
  CHECK_NUM(gPanelWatch.today().seenSec, 300);
  poll(ms + 2 * kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 330);

  // Another poll interval comes from the server before the start's reading has gone to the
  // watch (loop() takes a config update before its solar block). The polls start over with it,
  // and the reading was taken before that: it is let go, marked and not timed, so that the first
  // poll at the new interval is the first after the stop and stands for no time. (Given after
  // the stop, the reading would have been the first, and that poll would have stood for the time
  // since it, across the stop: 3598 s here.)
  wipeFlash();
  setupAt(2000, goodRead(kDarkB, kDarkP, kDarkA));
  gSolarManager.byInterval = true;
  gMillis = 30000;
  configUpdate("{\"solarCharger\":{\"pollIntervalSec\":3600}}");
  CHECK_NUM(gSolarManager.begins, 1);  // the reader runs on
  CHECK_NUM(gSolarManager.forced, 1);
  CHECK(gPanelReadNoted);
  CHECK_NUM(gPanelNotedReadMillis, 2000);
  CHECK(!gSolarTryTimed);
  passBy(31000, failedRead());
  CHECK_NUM(gSolarManager.reads, 1);
  CHECK(!gSolarTryTimed);
  CHECK(gPanelWatch.today().panelMaxV == 0.0f);  // the watch never has it
  passBy(kHour, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_NUM(gSolarManager.reads, 2);
  CHECK_GAPS(0, 0, 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  passBy(2 * kHour, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_GAPS(3600000, 0, 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 3600);
  // The same in a client that has run for a while: a firmware update that cannot be staged
  // starts the reader again at the end of a pass, and the next pass brings polls set to five
  // minutes. The client has been up for longer than that, so a poll is due in that very pass
  // (SolarManager::forcePollSoon()): it is the first after the stop.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 6, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 300);
  updateReady();
  gMillis = ms + 20000;
  gBeginRead = goodRead(kDarkB, kDarkP, kDarkA);
  enableDfuMode();
  gBeginRead = failedRead();
  CHECK_NUM(gSolarManager.reads, 7);
  CHECK_NUM(gSolarManager.data.lastReadMillis, ms + 20000);
  gMillis = ms + 50000;
  configUpdate("{\"solarCharger\":{\"pollIntervalSec\":300}}");
  CHECK_NUM(gSolarManager.forced, 1);
  CHECK(gPanelReadNoted);
  CHECK_NUM(gPanelNotedReadMillis, ms + 20000);
  CHECK_GAPS(60000, 60000, 60000);  // not timed
  CHECK_NUM(gSolarTryAtMillis, ms);
  gSolarManager.byInterval = true;
  passBy(ms + 50000, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_NUM(gSolarManager.reads, 8);  // the poll that was asked for soon
  CHECK_GAPS(50000, 60000, 60000);    // the time since the last try that was timed
  CHECK_NUM(gPanelWatch.today().seenSec, 300);  // no time (330 s, were the reading given first)
  passBy(ms + 50000 + 5 * kMin, goodRead(kDarkB, kDarkP, kDarkA));
  CHECK_NUM(gSolarManager.reads, 9);
  CHECK_NUM(gPanelWatch.today().seenSec, 600);
  // A reading that the watch has had is not touched by it: the mark stays as it was.
  start();
  wipeFlash();
  ms = polls(kMin, kMin, 6, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelNotedReadMillis, ms);
  gMillis = ms + 30000;
  configUpdate("{\"solarCharger\":{\"pollIntervalSec\":120}}");
  CHECK(gPanelReadNoted);
  CHECK_NUM(gPanelNotedReadMillis, ms);
  CHECK_GAPS(60000, 60000, 60000);
  idlePass(ms + 31000);
  CHECK_NUM(gPanelWatch.today().seenSec, 300);
  poll(ms + 2 * kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 300);  // the first poll at the new interval
  poll(ms + 4 * kMin, kDarkB, kDarkP, kDarkA);
  CHECK_NUM(gPanelWatch.today().seenSec, 420);
  // Only another interval lets it go. A config update that changes other settings of the reader
  // (an alarm's threshold, or the poll interval to the one it has) in the very pass after a start
  // leaves the start's reading to the next solar block, which gives it.
  for (int i = 0; i < 2; ++i) {
    wipeFlash();
    setupAt(2000, goodRead(kDarkB, kDarkP, kDarkA), 3600);
    gSolarManager.byInterval = true;
    gMillis = 30000;
    configUpdate(i == 0 ? "{\"solarCharger\":{\"batteryLowV\":11.9}}" : "{\"solarCharger\":{\"pollIntervalSec\":3600}}");
    CHECK_NUM(gSolarManager.forced, 0);
    CHECK(!gPanelReadNoted);
    passBy(31000, failedRead());
    CHECK(gPanelReadNoted);
    CHECK_NUM(gPanelNotedReadMillis, 2000);
    CHECK(gPanelWatch.today().panelMaxV == kDarkP);
    passBy(kHour, goodRead(kDarkB, kDarkP, kDarkA));
    CHECK_NUM(gPanelWatch.today().seenSec, 3598);
  }

  // A stop of weeks: solar monitoring switched off for 30 days, and for 49, which puts the
  // start's reading more than half the clock's round (2^31 ms) after the last reading that the
  // watch had. The reading is known by its time, which is another one, and is given. The
  // reader's poll is due at once in the pass of the switch-on, and fails here: the reading stays
  // the last one dealt with, and the next poll stands for the time since it.
  for (int i = 0; i < 2; ++i) {
    const unsigned long offMs = (i == 0 ? 30UL : 49UL) * 24UL * kHour;
    start();
    wipeFlash();
    ms = polls(kMin, kMin, 6, kDarkB, kDarkP, kDarkA);
    configUpdate("{\"solarCharger\":{\"enabled\":false}}");
    idlePass(ms + 30000);
    gMillis = ms + offMs;
    gBeginRead = goodRead(kDarkB, kDarkP, kDarkA);
    configUpdate("{\"solarCharger\":{\"enabled\":true}}");
    gBeginRead = failedRead();
    CHECK_NUM(gSolarManager.data.lastReadMillis, ms + offMs);
    gSolarManager.byInterval = true;
    passBy(ms + offMs + 1000, failedRead());
    CHECK_NUM(gSolarManager.reads, 8);  // six polls, the start's reading and the poll that failed
    CHECK(gPanelReadNoted);
    CHECK_NUM(gPanelNotedReadMillis, ms + offMs);
    CHECK_NUM(gSolarTryAtMillis, ms + offMs + 1000);
    CHECK_GAPS(1000, offMs, 60000);
    CHECK_NUM(gPanelWatch.today().seenSec, 300);
    passBy(ms + offMs + kMin + 1000, goodRead(kDarkB, kDarkP, kDarkA));
    CHECK_NUM(gPanelWatch.today().seenSec, 361);
  }
}

// ---------------------------------------------------------------------------------------------
// Round 8: made-up histories of a client, drawn at random
// ---------------------------------------------------------------------------------------------

// A small generator of the harness's own (xorshift64*), so that a run is the same everywhere.
struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ULL + 0x632BE59BD9B4E019ULL) {
    if (s == 0) {
      s = 1;
    }
    next();
    next();
  }
  uint64_t next() {
    s ^= s >> 12;
    s ^= s << 25;
    s ^= s >> 27;
    return s * 0x2545F4914F6CDD1DULL;
  }
  uint64_t below(uint64_t n) { return (next() >> 11) % n; }  // 0 to n - 1
  bool chance(unsigned outOf100) { return below(100) < outOf100; }
};

// One step of a client's history.
struct Step {
  enum Kind {
    PASS,          // a pass of loop()
    OFF,           // a config update that switches solar monitoring off
    ON,            // ... and one that switches it on
    NEW_TIMEOUT,   // one with another Modbus timeout: the reader is started again
    NEW_INTERVAL,  // one with another poll interval
    UPDATE_FAILS,  // a firmware update that cannot be staged: the reader is stopped and begun again
    POWER,         // the power state changes
    REPORT         // a daily report ends the panel's day (finishPanelDay())
  };
  Kind kind;
  unsigned long afterMs;  // it comes this long after the step before was over
  unsigned long busyMs;   // PASS: of that, how long this pass itself took before its solar block (the sensors)
  Read read;              // PASS: what the charger answers if a poll is due; ON, NEW_TIMEOUT, UPDATE_FAILS: to the reader's first read
  PowerState state;       // POWER
  unsigned value;         // NEW_TIMEOUT, NEW_INTERVAL
};
// ... as the client takes it. The reader says by its interval whether a poll is due
// (gSolarManager.byInterval), from the time that loop() took as the pass began: the solar block
// comes after the sensors were sampled, which is what makes a pass long.
static void doStep(const Step &s) {
  char json[96];
  switch (s.kind) {
    case Step::PASS: {
      gMillis += s.afterMs - s.busyMs;
      const unsigned long now = gMillis;
      gMillis += s.busyMs;
      passBeforePoll();
      gNextRead = s.read;
      solarPass(now);
      return;
    }
    case Step::OFF:
      gMillis += s.afterMs;
      configUpdate("{\"solarCharger\":{\"enabled\":false}}");
      return;
    case Step::ON:
      gMillis += s.afterMs;
      gBeginRead = s.read;
      configUpdate("{\"solarCharger\":{\"enabled\":true}}");
      gBeginRead = failedRead();
      return;
    case Step::NEW_TIMEOUT:
      gMillis += s.afterMs;
      gBeginRead = s.read;
      snprintf(json, sizeof(json), "{\"solarCharger\":{\"timeoutMs\":%u}}", s.value);
      configUpdate(json);
      gBeginRead = failedRead();
      return;
    case Step::NEW_INTERVAL:
      gMillis += s.afterMs;
      snprintf(json, sizeof(json), "{\"solarCharger\":{\"pollIntervalSec\":%u}}", s.value);
      configUpdate(json);
      return;
    case Step::UPDATE_FAILS:
      gMillis += s.afterMs;
      gBeginRead = s.read;
      updateReady();
      gDfuResult = false;
      enableDfuMode();
      gBeginRead = failedRead();
      return;
    case Step::POWER:
      gMillis += s.afterMs;
      gPowerState = s.state;
      return;
    case Step::REPORT:
      gMillis += s.afterMs;
      finishPanelDay();
      return;
  }
}

// A reading of the charger: it fails `failPct` times in a hundred, holding the loop for its
// timeouts. One that succeeds has sun or none; some lack the panel's voltage or the charge
// current, which the watch takes with what they have, and some lack both or the battery
// voltage, which it passes over.
static Read drawRead(Rng &rng, unsigned failPct) {
  static const unsigned long kHolds[] = {0, 1000, 3200, 6200, 16000, 25500};
  if (rng.below(100) < failPct) {
    return failedRead(kHolds[rng.below(6)]);
  }
  Read r = rng.chance(40) ? goodRead(kSunB, kSunP, kSunA) : goodRead(kDarkB, kDarkP, kDarkA);
  r.takesMs = rng.chance(50) ? 0 : 100 + (unsigned long)rng.below(900);
  const unsigned odd = (unsigned)rng.below(100);
  if (odd < 6) {
    r.batteryV = NAN;
  } else if (odd < 10) {
    r.arrayRead = false;
    r.chargeRead = false;
  } else if (odd < 16) {
    r.arrayRead = false;
  } else if (odd < 22) {
    r.chargeRead = false;
  }
  return r;
}
// Whether the watch takes it (panelday::Watch::addPoll()).
static bool watchTakes(const Read &r) { return r.ok && isfinite(r.batteryV) && (r.arrayRead || r.chargeRead); }
// How long until the next pass: as the polls are set and a little late, or anything from a
// second to five hours.
static unsigned long drawGap(Rng &rng, unsigned intervalSec) {
  switch (rng.below(7)) {
    case 0:
    case 1:
      return (unsigned long)intervalSec * 1000UL + (unsigned long)rng.below((uint64_t)intervalSec * 100UL + 1UL);
    case 2:
      return 1000UL + (unsigned long)rng.below(119000UL);  // up to 2 minutes
    case 3:
      return 2UL * kMin + (unsigned long)rng.below(18UL * kMin);  // 2 to 20 minutes
    case 4:
      return 20UL * kMin + (unsigned long)rng.below(60UL * kMin);  // 20 to 80 minutes
    case 5:
      return 80UL * kMin + (unsigned long)rng.below(70UL * kMin);  // 80 minutes to 2.5 hours
    default:
      return 150UL * kMin + (unsigned long)rng.below(150UL * kMin);  // 2.5 to 5 hours
  }
}
static const unsigned kIntervals[] = {5, 30, 60, 61, 280, 300, 330, 420, 600, 900, 1800, 3600};
static const unsigned kIntervalCount = sizeof(kIntervals) / sizeof(kIntervals[0]);

// The next step of a history. `on` (solar monitoring is switched on), `intervalSec` and
// `timeoutMs` are the settings as the steps so far leave them, and are kept up. `baseMs` is how
// far apart this client's passes come as a rule.
static Step drawStep(Rng &rng, unsigned failPct, bool &on, unsigned &intervalSec, unsigned &timeoutMs, unsigned long &baseMs,
                     bool stops) {
  Step s;
  memset(&s, 0, sizeof(s));
  s.kind = Step::PASS;
  s.read = failedRead();
  const unsigned what = (unsigned)rng.below(100);
  if (what >= 76 && what < 80) {
    s.kind = Step::REPORT;
  } else if (what >= 80 && what < 86) {
    s.kind = Step::POWER;
    s.state = (PowerState)rng.below(4);
  } else if (stops && what >= 86 && what < 90) {
    s.kind = on ? Step::OFF : Step::ON;
  } else if (stops && on && what >= 90 && what < 93) {
    s.kind = Step::NEW_TIMEOUT;
  } else if (stops && on && what >= 93 && what < 97) {
    s.kind = Step::NEW_INTERVAL;
  } else if (stops && on && what >= 97) {
    s.kind = Step::UPDATE_FAILS;
  }
  switch (s.kind) {
    case Step::PASS:
      if (rng.chance(5)) {
        baseMs = drawGap(rng, intervalSec);
      }
      s.afterMs = rng.chance(70) ? baseMs / 100UL * (90UL + (unsigned long)rng.below(21)) + 1000UL : drawGap(rng, intervalSec);
      s.busyMs = rng.chance(50) ? 0 : (unsigned long)rng.below(s.afterMs);
      s.read = drawRead(rng, failPct);
      break;
    case Step::OFF:
      on = false;
      s.afterMs = 1000UL + (unsigned long)rng.below(60000UL);
      break;
    case Step::ON:
      on = true;
      s.afterMs = 1000UL + (unsigned long)rng.below(60000UL);
      s.read = drawRead(rng, failPct);
      break;
    case Step::NEW_TIMEOUT:
      timeoutMs = timeoutMs == 1000 ? 2000 : 1000;
      s.value = timeoutMs;
      s.afterMs = 1000UL + (unsigned long)rng.below(60000UL);
      s.read = drawRead(rng, failPct);
      break;
    case Step::NEW_INTERVAL: {
      unsigned next = kIntervals[rng.below(kIntervalCount)];
      if (next == intervalSec) {
        next = intervalSec == 60 ? 3600 : 60;
      }
      intervalSec = next;
      s.value = next;
      s.afterMs = 1000UL + (unsigned long)rng.below(60000UL);
      break;
    }
    case Step::UPDATE_FAILS:
      s.afterMs = 1000UL + (unsigned long)rng.below(60000UL);
      s.read = drawRead(rng, failPct);
      break;
    case Step::POWER:
    case Step::REPORT:
      s.afterMs = 1000UL + (unsigned long)rng.below(60000UL);
      break;
  }
  return s;
}
// A daily report in the pass of the step before: a few seconds after it.
static Step reportStep(Rng &rng) {
  Step s;
  memset(&s, 0, sizeof(s));
  s.kind = Step::REPORT;
  s.read = failedRead();
  s.afterMs = 1000UL + (unsigned long)rng.below(10000UL);
  return s;
}

// The rule, said over again in plain terms and whole milliseconds since the client started (64
// bits, where the client has the 32 of millis()): the times of the tries, what the watch is told
// of them, and what a poll stands for.
struct RuleModel {
  bool timed;
  uint64_t tryAt;
  uint64_t gaps[3];
  bool havePrev;
  uint64_t prevAt;
  uint64_t restMs;
  uint64_t seenSec;
  bool reported;      // a daily report since the last reading the watch took, ...
  uint64_t reportAt;  // ... at this time: the next one stands in the day for the time since then
  bool off;           // solar monitoring is switched off
  bool pending;       // the reader holds a reading that it took as it started, which the watch has not been given
                      // (a new poll interval before the next pass lets it go)
  uint64_t pendingAt;
  bool pendingTaken;  // ... and the watch will take it
  unsigned between;   // tries since the last reading the watch took that it did not take
  unsigned intervalSec;

  enum What { NOT_TAKEN, FIRST, COUNTED, GAP };
  struct Given {
    What what;
    uint64_t stepMs;
    unsigned between;
    uint64_t floorMs;
    uint64_t toldMs;
  };

  // How far apart the polls come by the settings: the interval, in whole sleeps of the power state.
  static uint64_t floorMs(PowerState state, unsigned intervalSec) {
    static const uint64_t kSleep[] = {100, 5000, 30000, 300000};
    const uint64_t sleep = kSleep[(int)state];
    uint64_t passes = ((uint64_t)intervalSec * 1000 + sleep - 1) / sleep;
    if (passes == 0) {
      passes = 1;
    }
    return passes * sleep;
  }
  static uint64_t capOf(uint64_t toldMs) {
    const uint64_t cap = toldMs * 7 / 2;
    return cap < 900000 ? 900000 : cap;
  }
  void tried(uint64_t at) {
    if (timed) {
      gaps[2] = gaps[1];
      gaps[1] = gaps[0];
      gaps[0] = at - tryAt;
    }
    timed = true;
    tryAt = at;
  }
  uint64_t told(PowerState state) const {
    uint64_t came = (gaps[0] + gaps[1] + gaps[2]) / 3;
    if (came > 3600000) {
      came = 3600000;
    }
    const uint64_t least = floorMs(state, intervalSec);
    return came > least ? came : least;
  }
  Given give(uint64_t at, bool taken, PowerState state) {
    Given g;
    g.what = NOT_TAKEN;
    g.stepMs = 0;
    g.between = between;
    g.floorMs = floorMs(state, intervalSec);
    g.toldMs = told(state);
    if (!taken) {
      ++between;
      return g;
    }
    g.stepMs = at - prevAt;
    if (!havePrev) {
      g.what = FIRST;
      restMs = 0;
    } else if (g.stepMs > capOf(g.toldMs)) {
      g.what = GAP;
      restMs = 0;
    } else {
      g.what = COUNTED;
      const uint64_t total = g.stepMs + restMs;
      // Of its whole seconds, those that end after a daily report since the reading before.
      const uint64_t beforeReport = reported ? (reportAt - prevAt + restMs) / 1000 : 0;
      seenSec += total / 1000 - beforeReport;
      restMs = total % 1000;
    }
    havePrev = true;
    prevAt = at;
    between = 0;
    reported = false;
    return g;
  }
  // The reader was started: the polls stopped before it, and it took a reading or failed to.
  void started(const Read &r, uint64_t at) {
    havePrev = false;
    pending = r.ok;
    pendingAt = at;
    pendingTaken = watchTakes(r);
  }
};

// Histories of a client drawn at random, held against the rule as it is said over again in
// RuleModel (the seconds of the day after every step, and what the watch is told at every poll),
// and against what follows from the rule, by the client's own outcome (the day's seconds grew
// at the poll, or did not):
//   - a poll with at most two tries between it and the last that the watch took, no more than
//     three and a half hours after that one, stands for its time;
//   - a poll more than three and a half hours after it stands for none;
//   - whatever the settings' figure alone would count (the rule before the tries were timed) is
//     counted;
//   - the reading that a start takes stands for no time, and one that is still to be given when
//     the polls start over at another interval is not given;
//   - a daily report ends the day (its seconds start from nothing), and a start's reading that is
//     still to be given then, while the charger is polled, goes to the watch first: a firmware
//     update that cannot be staged is followed by a report in its pass two times in five. The
//     next day begins at the report: the first reading after it that counts stands in that day
//     for the seconds that end after the report.
// Each case is counted, and a least number of each is asked for.
static void testTriesAgainstTheRule() {
  const unsigned kTrials = 30000;
  unsigned long nTaken[3] = {0, 0, 0}, nByTries = 0, nOver = 0, nBySettings = 0, nManyCounted = 0, nManyGap = 0;
  unsigned long nStartAlone = 0, nStartWithPoll = 0, nFirst = 0, nNotTaken = 0, nFailed = 0, nAcrossWrap = 0;
  unsigned long nInState[4] = {0, 0, 0, 0}, nTold = 0, nToldByTries = 0, nStartLetGo = 0, nReports = 0, nStartAtDayEnd = 0;
  unsigned long wrongSeconds = 0, wrongTold = 0, wrongOutcome = 0, wrongStart = 0;
  long firstBad = -1;
  wipeFlash();
  for (unsigned trial = 0; trial < kTrials; ++trial) {
    Rng rng(trial + 1);
    unsigned intervalSec = kIntervals[rng.below(kIntervalCount)];
    static const unsigned kFailPct[] = {5, 25, 50, 75};
    const unsigned failPct = kFailPct[rng.below(4)];
    const bool nearWrap = rng.chance(20);
    const unsigned long t0 =
        nearWrap ? 0xFFFFFFFFUL - (unsigned long)rng.below(6UL * kHour) : 1000UL + (unsigned long)rng.below(120000UL);
    const Read first = drawRead(rng, failPct);
    setupAt(t0, first, (uint16_t)intervalSec);
    gSolarManager.byInterval = true;
    gStorage = false;  // the flash is not the subject here
    RuleModel m;
    memset(&m, 0, sizeof(m));
    m.intervalSec = intervalSec;
    m.started(first, gMillis);
    bool on = true;
    unsigned timeoutMs = 1000;
    unsigned long baseMs = drawGap(rng, intervalSec);
    const unsigned steps = 20 + (unsigned)rng.below(40);
    bool bad = false;
    bool reportNext = false;
    for (unsigned i = 0; i < steps && !bad; ++i) {
      const Step s = reportNext ? reportStep(rng) : drawStep(rng, failPct, on, intervalSec, timeoutMs, baseMs, true);
      reportNext = s.kind == Step::UPDATE_FAILS && rng.chance(40);
      const uint32_t seenBefore = gPanelWatch.today().seenSec;
      const int readsBefore = gSolarManager.reads;
      const unsigned long checksBefore = gChecks;
      doStep(s);
      gChecks = checksBefore;  // configUpdate()'s own two: the trial is one check, below
      const bool grew = gPanelWatch.today().seenSec > seenBefore;
      switch (s.kind) {
        case Step::PASS: {
          if (m.off) {
            m.havePrev = false;
            break;
          }
          bool startGiven = false;
          if (m.pending) {
            m.pending = false;
            m.tried(m.pendingAt);
            const RuleModel::Given g = m.give(m.pendingAt, m.pendingTaken, gPowerState);
            startGiven = true;
            if (g.what == RuleModel::COUNTED || g.what == RuleModel::GAP) {
              ++wrongStart;  // the polls were stopped before every start: it is the first, or not taken
              bad = true;
            }
          }
          if (gSolarManager.reads == readsBefore) {
            if (startGiven) {
              ++nStartAlone;
              if (grew) {
                ++wrongStart;
                bad = true;
              }
            }
            break;
          }
          if (startGiven) {
            ++nStartWithPoll;
          }
          m.tried(gMillis);  // the try was over now, whether it succeeded or failed
          if (!s.read.ok) {
            ++m.between;
            ++nFailed;
            break;
          }
          const RuleModel::Given g = m.give(gMillis, watchTakes(s.read), gPowerState);
          ++nTold;
          if (g.toldMs > g.floorMs) {
            ++nToldByTries;
          }
          if (panelPollSpacingMs() != g.toldMs) {
            ++wrongTold;
            bad = true;
          }
          if (g.what == RuleModel::NOT_TAKEN) {
            ++nNotTaken;
            break;
          }
          if (g.what == RuleModel::FIRST) {
            ++nFirst;
            break;
          }
          ++nInState[(int)gPowerState];
          if (m.prevAt > 0xFFFFFFFFULL && m.prevAt - g.stepMs <= 0xFFFFFFFFULL) {
            ++nAcrossWrap;
          }
          const uint64_t bySettings = RuleModel::capOf(g.floorMs);
          const uint64_t kMost = 12600000;  // three and a half hours
          if (g.between <= 2 && g.stepMs <= kMost) {
            ++nTaken[g.between];
            if (g.stepMs > bySettings) {
              ++nByTries;
            }
            if (!grew) {
              ++wrongOutcome;
              bad = true;
            }
          }
          if (g.stepMs > kMost) {
            ++nOver;
            if (grew) {
              ++wrongOutcome;
              bad = true;
            }
          }
          if (g.stepMs <= bySettings) {
            ++nBySettings;
            if (!grew) {
              ++wrongOutcome;
              bad = true;
            }
          }
          if (g.between >= 3 && g.stepMs <= kMost && g.stepMs > bySettings) {
            if (grew) {
              ++nManyCounted;
            } else {
              ++nManyGap;
            }
          }
          break;
        }
        case Step::OFF:
          m.off = true;
          break;
        case Step::ON:
          m.off = false;
          m.started(s.read, gMillis);
          break;
        case Step::NEW_TIMEOUT:
        case Step::UPDATE_FAILS:
          m.started(s.read, gMillis);
          break;
        case Step::NEW_INTERVAL:
          // The polls start over. A start's reading that is still to be given was taken before
          // that, and is let go: it is no try, and the watch does not get it.
          if (m.pending) {
            ++nStartLetGo;
            m.pending = false;
          }
          m.havePrev = false;
          m.intervalSec = s.value;
          break;
        case Step::POWER:
          break;
        case Step::REPORT:
          // The day ends. While the charger is polled, a start's reading that is still to be
          // given goes to the watch first, as a poll of that day: a try, and the first after the
          // stop (or one that the watch does not take).
          ++nReports;
          if (!m.off && m.pending) {
            m.pending = false;
            m.tried(m.pendingAt);
            const RuleModel::Given g = m.give(m.pendingAt, m.pendingTaken, gPowerState);
            ++nStartAtDayEnd;
            if (g.what == RuleModel::COUNTED || g.what == RuleModel::GAP) {
              ++wrongStart;
              bad = true;
            }
          }
          m.seenSec = 0;
          m.reported = true;
          m.reportAt = gMillis;
          break;
      }
      if ((uint64_t)gPanelWatch.today().seenSec != m.seenSec) {
        ++wrongSeconds;
        bad = true;
      }
      if (bad && firstBad < 0) {
        firstBad = (long)trial;
        printf("testTriesAgainstTheRule: trial %u step %u (kind %d): the day's seconds %lu, by the rule %llu\n", trial, i,
               (int)s.kind, (unsigned long)gPanelWatch.today().seenSec, (unsigned long long)m.seenSec);
      }
    }
    CHECK(!bad);
  }
  CHECK_NUM(wrongSeconds, 0);
  CHECK_NUM(wrongTold, 0);
  CHECK_NUM(wrongOutcome, 0);
  CHECK_NUM(wrongStart, 0);
  printf("testTriesAgainstTheRule: %u histories. Polls that the watch took after another: with 0, 1, 2 tries between and "
         "within 3.5 h %lu, %lu, %lu (%lu of them beyond what the settings alone allow); over 3.5 h %lu; within what the "
         "settings allow %lu; with 3 tries or more between, beyond the settings and within 3.5 h: %lu counted, %lu not. "
         "By power state %lu, %lu, %lu, %lu; across the clock's wrap %lu. First polls %lu, polls passed over %lu, failed "
         "%lu. Start's readings given alone %lu, in a pass with a poll %lu, let go at a new poll interval %lu, given as a "
         "daily report ended the day %lu (of %lu reports). Told at %lu polls, at %lu of them more than the settings give.\n",
         kTrials, nTaken[0], nTaken[1], nTaken[2], nByTries, nOver, nBySettings, nManyCounted, nManyGap, nInState[0],
         nInState[1], nInState[2], nInState[3], nAcrossWrap, nFirst, nNotTaken, nFailed, nStartAlone, nStartWithPoll,
         nStartLetGo, nStartAtDayEnd, nReports, nTold, nToldByTries);
  CHECK(nTaken[0] >= 100000);
  CHECK(nTaken[1] >= 20000);
  CHECK(nTaken[2] >= 5000);
  CHECK(nByTries >= 20000);
  CHECK(nOver >= 5000);
  CHECK(nBySettings >= 50000);
  CHECK(nManyCounted >= 500);
  CHECK(nManyGap >= 500);
  CHECK(nInState[0] >= 20000 && nInState[1] >= 20000 && nInState[2] >= 20000 && nInState[3] >= 20000);
  CHECK(nAcrossWrap >= 500);
  CHECK(nStartAlone >= 2000);
  CHECK(nStartWithPoll >= 2000);
  CHECK(nStartLetGo >= 1500);
  CHECK(nStartAtDayEnd >= 2000);
  CHECK(nReports >= 30000);
  CHECK(nToldByTries >= 50000);
}

// A time that is kept from before the polls stopped or started over changes nothing. Each
// history is run twice: a client as it is, and a twin whose three times and the time of its last
// try are made other ones at the stop (emptied as at a start, or anything up to 49 days). After
// the same steps the two have the same watch, the same notes and the same flash copy at every
// step. They are told different spacings on the way (counted: at a poll that stood for time),
// which is what the room for two polls that fail makes no difference to.
static void testOldTimesChangeNothing() {
  const unsigned kTrials = 6000;
  unsigned long nToldOtherwise = 0, nToldOtherwiseCounted = 0, nDiffer = 0;
  long firstBad = -1;
  for (unsigned trial = 0; trial < kTrials; ++trial) {
    // The history, drawn first.
    Rng rng(1000003ULL + trial);
    unsigned intervalSec = kIntervals[rng.below(kIntervalCount)];
    const unsigned startInterval = intervalSec;
    static const unsigned kFailPct[] = {5, 25, 50};
    const unsigned failPct = kFailPct[rng.below(3)];
    const unsigned long t0 = 1000UL + (unsigned long)rng.below(120000UL);
    const Read first = drawRead(rng, failPct);
    bool on = true;
    unsigned timeoutMs = 1000;
    unsigned long baseMs = drawGap(rng, intervalSec);
    std::vector<Step> before, stop, after;
    for (unsigned i = 3 + (unsigned)rng.below(20); i > 0; --i) {
      before.push_back(drawStep(rng, failPct, on, intervalSec, timeoutMs, baseMs, false));
    }
    // The stop: monitoring off for some passes and on again, new line settings, a new poll
    // interval, or a firmware update that fails.
    Step s;
    memset(&s, 0, sizeof(s));
    s.read = failedRead();
    s.afterMs = 1000UL + (unsigned long)rng.below(60000UL);
    switch (rng.below(4)) {
      case 0:
        s.kind = Step::OFF;
        stop.push_back(s);
        for (unsigned i = (unsigned)rng.below(3); i > 0; --i) {
          Step p = s;
          p.kind = Step::PASS;
          p.afterMs = drawGap(rng, intervalSec);
          stop.push_back(p);
        }
        s.kind = Step::ON;
        s.read = drawRead(rng, failPct);
        stop.push_back(s);
        break;
      case 1:
        s.kind = Step::NEW_TIMEOUT;
        s.value = 2000;
        s.read = drawRead(rng, failPct);
        stop.push_back(s);
        break;
      case 2:
        s.kind = Step::NEW_INTERVAL;
        intervalSec = kIntervals[rng.below(kIntervalCount)];
        if (intervalSec == startInterval) {
          intervalSec = startInterval == 60 ? 3600 : 60;
        }
        s.value = intervalSec;
        stop.push_back(s);
        break;
      default:
        s.kind = Step::UPDATE_FAILS;
        s.read = drawRead(rng, failPct);
        stop.push_back(s);
        // Half of the time in the pass of a daily report, which then gives the reading.
        if (rng.chance(50)) {
          after.push_back(reportStep(rng));
        }
        break;
    }
    for (unsigned i = 2 + (unsigned)rng.below(12); i > 0; --i) {
      after.push_back(drawStep(rng, failPct, on, intervalSec, timeoutMs, baseMs, false));
    }
    // The twin's other times.
    uint32_t other[3] = {0, 0, 0};
    bool otherTimed = false;
    unsigned long otherAt = 0;
    if (!rng.chance(25)) {
      otherTimed = true;
      for (int i = 0; i < 3; ++i) {
        switch (rng.below(4)) {
          case 0:
            other[i] = 0;
            break;
          case 1:
            other[i] = (uint32_t)rng.below(4000000UL);  // up to a little over an hour
            break;
          case 2:
            other[i] = (uint32_t)rng.below(40000000UL);  // up to eleven hours
            break;
          default:
            other[i] = (uint32_t)rng.below(0x100000000ULL);
            break;
        }
      }
      otherAt = (unsigned long)rng.below(0x100000000ULL);
    }
    // The two runs.
    std::vector<std::string> seen[2];
    std::vector<uint32_t> told[2], seconds[2];
    for (int twin = 0; twin < 2; ++twin) {
      const unsigned long checksBefore = gChecks;
      wipeFlash();
      setupAt(t0, first, (uint16_t)startInterval);
      gSolarManager.byInterval = true;
      for (const Step &b : before) {
        doStep(b);
      }
      for (const Step &b : stop) {
        doStep(b);
      }
      if (twin == 1) {
        gSolarTryTimed = otherTimed;
        gSolarTryAtMillis = otherAt;
        for (int i = 0; i < 3; ++i) {
          gSolarTryGapsMs[i] = other[i];
        }
      }
      for (const Step &a : after) {
        doStep(a);
        std::string all = watchText() + "|" + flash() + "|" + std::to_string(gWrites) + "|" + std::to_string(gNotes.size());
        for (const Note &n : gNotes) {
          all += "|" + n.json;
        }
        seen[twin].push_back(all);
        told[twin].push_back(panelPollSpacingMs());
        seconds[twin].push_back(gPanelWatch.today().seenSec);
      }
      gChecks = checksBefore;  // configUpdate()'s own: the trial is one check, below
    }
    const bool same = seen[0] == seen[1];
    bool toldOtherwise = false, toldOtherwiseCounted = false;
    for (size_t i = 0; i < told[0].size(); ++i) {
      if (told[0][i] != told[1][i]) {
        toldOtherwise = true;
        if (seconds[0][i] > (i == 0 ? 0 : seconds[0][i - 1]) && i > 0) {
          toldOtherwiseCounted = true;
        }
      }
    }
    nToldOtherwise += toldOtherwise ? 1 : 0;
    nToldOtherwiseCounted += toldOtherwiseCounted ? 1 : 0;
    if (!same) {
      ++nDiffer;
      if (firstBad < 0) {
        firstBad = (long)trial;
        for (size_t i = 0; i < seen[0].size(); ++i) {
          if (seen[0][i] != seen[1][i]) {
            printf("testOldTimesChangeNothing: trial %u, step %u after the stop:\n  as it is: %s\n  the twin:  %s\n", trial,
                   (unsigned)i, seen[0][i].c_str(), seen[1][i].c_str());
            break;
          }
        }
      }
    }
    CHECK(same);
  }
  CHECK_NUM(nDiffer, 0);
  printf("testOldTimesChangeNothing: %u histories, each run twice. The twin was told another spacing than the client in "
         "%lu of them, in %lu at a poll that stood for time.\n",
         kTrials, nToldOtherwise, nToldOtherwiseCounted);
  CHECK(nToldOtherwise >= 2000);
  CHECK(nToldOtherwiseCounted >= 300);
}

// ---------------------------------------------------------------------------------------------
// The half hours: each poll goes to the half hour of the UTC day in which its read ended, and
// the daily report has the last 24 hours by the half hour next to the day's figures
// ---------------------------------------------------------------------------------------------

// The clock as the Notecard set it: `epochNow` now, and running on with millis() from here.
static void runClock(double epochNow) {
  gClockRuns = true;
  gNow = epochNow;
  gClockAtMillis = gMillis;
}
// The half hour of a UTC second, and its place among those held.
static uint32_t halfOf(double epoch) { return (uint32_t)epoch / panelday::SLOT_SEC; }
static uint8_t placeOf(uint32_t half) { return (uint8_t)(half % panelday::SLOTS); }
// A key's value in a JSON text, as text: a string without its quotes ("" when it is not there).
static std::string valueOf(const std::string &json, const char *key) {
  const std::string k = std::string("\"") + key + "\":";
  const size_t at = json.find(k);
  if (at == std::string::npos) {
    return "";
  }
  const size_t from = at + k.size();
  if (from < json.size() && json[from] == '"') {
    const size_t end = json.find('"', from + 1);
    return end == std::string::npos ? "" : json.substr(from + 1, end - from - 1);
  }
  const size_t end = json.find_first_of(",}]", from);
  return end == std::string::npos ? "" : json.substr(from, end - from);
}
static const double k1600 = 1796400000.0;  // 16:00:00 UTC

static void testHalfHoursOfPolls() {
  // No clock: the polls count for the day as ever and go to no half hour. The report has no
  // profile, and the flash copy no half hours.
  start();
  wipeFlash();
  gNow = 0.0;
  polls(kMin, kMin, 90, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.today().seenSec, 5340);
  CHECK_NUM(gPanelWatch.slots().hand, 0);
  CHECK_TEXT(daily(true),
             "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":89,\"sun\":89,\"vMax\":18.4,\"wMax\":39.6}}}");
  CHECK_NUM(gPanelWatch.slots().hand, 0);  // and the report did not set one
  CHECK(savePanelDay());
  CHECK(flash().find("\"hand\"") == std::string::npos);

  // The clock set, 16:00:30.5 at the start: 90 polls a minute apart with sun, the first at
  // 16:01:30 (it stands for no time), the last at 17:30:30. Each other one stands for the minute
  // up to its read, in the half hours that minute falls in.
  start();
  wipeFlash();
  runClock(k1600 + 30.5);
  polls(kMin, kMin, 90, kSunB, kSunP, kSunA);
  {
    const panelday::Slots &sl = gPanelWatch.slots();
    CHECK_NUM(sl.hand, halfOf(k1600 + 5430.0));  // 17:30
    CHECK_NUM(sl.seenSec[32], 1710);  // 16:01:30 to 16:30
    CHECK_NUM(sl.seenSec[33], 1800);
    CHECK_NUM(sl.seenSec[34], 1800);
    CHECK_NUM(sl.nowSeenSec, 30);     // 17:30 to 17:30:30
    CHECK_NUM(sl.sunSec[32], 1710);
    CHECK_NUM(sl.seenSec[31], 0);
    CHECK_NUM(sl.seenSec[35], 0);
  }
  // The energy counts each of the three half hours whole, at the power that its polls read: 39.6 W
  // for an hour and a half, 59.4 Wh, though polls covered 28.5 minutes of the first.
  CHECK_TEXT(daily(true), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":89,\"sun\":89,\"vMax\":18.4,"
                          "\"wMax\":39.6,\"wh\":59.4,\"pk\":39.6,\"prof\":\"--------------------------------999-------------\"}}}");
  // The flash copy has them: the hand, and the seconds, the seconds of sun and the watt-seconds
  // of each half hour, the one that is on last.
  CHECK(savePanelDay());
  const std::string copy = flash();
  CHECK(copy.find(",\"hand\":998003,\"sl\":[0,0,0,") != std::string::npos);
  CHECK(copy.find(",1710,1710,67716,1800,1800,71280,1800,1800,71280,0,0,0,") != std::string::npos);
  CHECK(copy.size() > 30 && copy.substr(copy.size() - 13) == ",30,30,1188]}");
  // A restart a minute later brings them back: the next report has the same profile.
  const std::string before = withoutProfile(daily(true)) + valueOf(daily(true), "prof");
  start();
  runClock(k1600 + 5490.5);
  CHECK(panelDayReady());
  CHECK_TEXT(watchText(), copy);
  CHECK_TEXT(withoutProfile(daily(true)) + valueOf(daily(true), "prof"), before);
}

// The time of the read, not the time at which the watch gets the poll.
static void testHalfHourOfTheRead() {
  // The reading of a start, taken at 16:29:50 and given at the first pass of loop(), at
  // 16:30:20: it goes to the half hour from 16:00.
  wipeFlash();
  setupAt(2000, goodRead(kSunB, kSunP, kSunA));
  runClock(k1600 + 1790.0);
  idlePass(32000);
  CHECK(gPanelReadNoted);
  CHECK_NUM(gPanelWatch.slots().hand, halfOf(k1600 + 1790.0));
  CHECK_NUM(gPanelWatch.slots().hand, 998000);
  // The poll at 16:30:50 stands for the minute since it: 10 seconds of the half hour from 16:00
  // and 50 of the one from 16:30.
  poll(62000, kSunB, kSunP, kSunA);
  CHECK_NUM(gPanelWatch.slots().hand, 998001);
  CHECK_NUM(gPanelWatch.slots().seenSec[32], 10);
  CHECK_NUM(gPanelWatch.slots().nowSeenSec, 50);

  // Taken before the clock was set: the reading at 2 s, the clock set at 40 s (16:30:10 then),
  // the reading given at 45 s. Its time is 16:29:32, by millis() and the time of that setting.
  wipeFlash();
  setupAt(2000, goodRead(kSunB, kSunP, kSunA));
  gNow = 0.0;
  gMillis = 40000;
  runClock(k1600 + 1810.0);
  idlePass(45000);
  CHECK_NUM(gPanelWatch.slots().hand, halfOf(k1600 + 1772.0));
  CHECK_NUM(gPanelWatch.slots().hand, 998000);
  // ... and while the clock is not set at all when it is given, it goes to no half hour.
  wipeFlash();
  setupAt(2000, goodRead(kSunB, kSunP, kSunA));
  gNow = 0.0;
  idlePass(45000);
  CHECK(gPanelReadNoted);
  CHECK(gPanelWatch.today().panelMaxV == kSunP);
  CHECK_NUM(gPanelWatch.slots().hand, 0);

  // A poll whose read ended a while before the watch is told of it (a solar alarm note before
  // it that took long to make, or a first read of the flash copy): the read at 16:29:58.5, the
  // watch told 15 s later, at 16:30:13.5. It stands for the time since the poll before it up to
  // its read, and in the half hours of that time.
  start();
  wipeFlash();
  runClock(k1600 + 1738.5 - 60.0);
  poll(kMin, kSunB, kSunP, kSunA);                      // 16:28:58.5
  CHECK_NUM(gPanelWatch.slots().hand, 998000);
  gMillis = 2 * kMin;
  gNextRead = goodRead(kSunB, kSunP, kSunA);
  gSolarManager.read(gNextRead);                        // the read ends at 16:29:58.5 ...
  gMillis += 15000;
  notePanelPoll();                                      // ... and the watch is told at 16:30:13.5
  CHECK_NUM(gPanelWatch.today().seenSec, 60);
  CHECK_NUM(gPanelWatch.slots().hand, 998000);
  CHECK_NUM(gPanelWatch.slots().nowSeenSec, 60);
}

// The report's profile is of the 24 hours before the report: where the polls stopped hours
// before it (the charger's link down), those hours are not known, and are not the day before.
static void testProfileAfterTheLinkWentDown() {
  start();
  wipeFlash();
  runClock(k1600 + 30.5);
  unsigned long ms = polls(kMin, kMin, 360, kSunB, kSunP, kSunA);   // sun to 22:00:30
  ms = polls(ms + kMin, kMin, 1080, kDarkB, kDarkP, kDarkA);       // the night, to 16:00:30
  ms = polls(ms + kMin, kMin, 60, kSunB, kSunP, kSunA);            // sun to 17:00:30, then nothing
  CHECK_NUM(ms, 1500 * kMin);
  CHECK_NUM(gPanelWatch.slots().hand, halfOf(k1600 + 86400.0 + 3630.0));  // 17:00 of the second day
  gMillis = 1800 * kMin;  // the report at 22:00:30
  const std::string report = daily(true);
  CHECK_TEXT(valueOf(report, "prof"), "................................99----------....");
  CHECK_TEXT(valueOf(report, "pk"), "39.6");
  CHECK_TEXT(valueOf(report, "wh"), "39.9");
  CHECK_NUM(gPanelWatch.slots().hand, halfOf(k1600 + 86400.0 + 6.0 * 3600.0));  // turned to 22:00
  // The same report with the clock not set (as a report by the millis() fallback has it): none.
  gNow = 0.0;
  gClockRuns = false;
  CHECK(valueOf(daily(true), "prof").empty());
  // A clock a day past the last poll: of the 24 hours, only the half hour of that poll is held, as
  // the oldest of them, with what the polls covered of it. Half an hour later none is, and there
  // is no profile.
  start();
  wipeFlash();
  runClock(k1600 + 30.5);
  polls(kMin, kMin, 149, kSunB, kSunP, kSunA);  // the last at 18:29:30.5
  CHECK_TEXT(valueOf(daily(true), "prof"), "--------------------------------9999------------");
  gMillis = 149 * kMin + 86400000UL;
  CHECK_TEXT(valueOf(daily(true), "prof"), "------------------------------------9-----------");
  CHECK_NUM(gPanelWatch.slots().hand, halfOf(k1600 + 86400.0 + 7200.0));  // 18:00 of the next day
  CHECK_NUM(gPanelWatch.slots().seenSec[36], 1770);  // 18:00 to 18:29:30 of the day before
  gMillis += 30 * kMin;
  CHECK(valueOf(daily(true), "prof").empty());
  CHECK(!valueOf(daily(true), "seen").empty());  // the day's figures still go
}

// The clock set back by two hours at 18:00:30 (by the Notecard's time, say): the hand stays at the
// half hour from 18:00, and the half hours held are still the 24 hours before it, those from 16:00
// to 18:00 with the polls of the clock as it was. The server reads a profile as the 24 hours
// before its report, and would take those for the same hours of the day before: until the clock
// is back in the hand's half hour, a report has none. The day's figures still go.
static void testNoProfileWhileTheClockIsBehind() {
  start();
  wipeFlash();
  runClock(k1600 - 3600.0 + 30.5);
  unsigned long ms = polls(kMin, kMin, 180, kSunB, kSunP, kSunA);  // sun from 15:00:30 to 18:00:30
  const uint32_t hand = halfOf(k1600 + 7200.0);
  CHECK_NUM(gPanelWatch.slots().hand, hand);
  runClock(k1600 + 30.5);                                   // 16:00:30 again
  ms = polls(ms + kMin, kMin, 30, kDarkB, kDarkP, kDarkA);  // dark to 16:30:30
  const std::string report = daily(true);
  CHECK(valueOf(report, "prof").empty() && valueOf(report, "pk").empty() && valueOf(report, "wh").empty());
  CHECK(!valueOf(report, "seen").empty());
  CHECK_NUM(gPanelWatch.slots().hand, hand);
  // ... up to the last second before 18:00 ...
  ms = polls(ms + kMin, kMin, 89, kDarkB, kDarkP, kDarkA);  // to 17:59:30
  gMillis = ms + 29000;                                      // 17:59:59.5
  CHECK(valueOf(daily(true), "prof").empty());
  // ... and from 18:00 on the report has the 24 hours before it again: the half hours from 16:00
  // to 18:00 with the polls of both clocks, half of them in the sun ('5').
  gMillis = ms + 30000;  // 18:00:00.5
  CHECK_TEXT(valueOf(daily(true), "prof"), "------------------------------995555------------");
  CHECK_TEXT(valueOf(daily(true), "pk"), "39.6");
  CHECK_NUM(gPanelWatch.slots().hand, hand);
}

// ---------------------------------------------------------------------------------------------
// The site's use: the current out of the charger's LOAD output goes to the watch with each poll
// that read it, and the day's use goes out in the daily report and into the flash copy
// ---------------------------------------------------------------------------------------------

// The day's use so far, in watt-seconds and in seconds.
static float useWattSec() { return gPanelWatch.today().useWattSec; }
static uint32_t useSec() { return gPanelWatch.today().useSec; }

// The current out of the charger's LOAD output goes to the watch with each poll that read it,
// and the watch sums the site's use from it over the day's time (panelday::Watch::addPoll()). A
// poll that did not read it gives the watch none: the current that the reader kept from an
// earlier poll would count again for this poll's time. Each of the three readings goes by its
// own flag. Given by values first, with and without each of them, and then as the charger's
// registers, where the reader's own code takes the LOAD register as the current.
static void testLoadCurrentGoesToTheWatch() {
  start();
  wipeFlash();
  // The field's TankAlarm on LOAD at night: 0.1 A at 12.6 V, polls a minute apart. The first
  // stands for no time, the 60 after it for an hour: 12.6 x 0.1 x 3600 = 4536 watt-seconds.
  pollLoad(kMin, kDarkB, kDarkP, kDarkA, 0.1f);
  CHECK_NUM(useSec(), 0);
  CHECK(useWattSec() == 0.0f);
  unsigned long ms = pollsLoad(2 * kMin, kMin, 60, kDarkB, kDarkP, kDarkA, 0.1f);
  CHECK_NUM(gPanelWatch.today().seenSec, 3600);
  CHECK_NUM(useSec(), 3600);
  CHECK(fabsf(useWattSec() - 4536.0f) < 0.5f);
  // In the daily report: 1.26 Wh, to tenths.
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":60,\"sun\":0,"
                                          "\"vMax\":0.3,\"wMax\":0,\"use\":1.3}}}");
  // A poll that did not read the LOAD current, while the reader holds the 0.1 A of the poll
  // before it: its minute is in the day's time and not in the use, and the day then goes out
  // without its use, which would read low.
  ms += kMin;
  pollReads(ms, kDarkB, true, kDarkP, true, kDarkA, false, 2.0f);
  CHECK(gSolarManager.data.loadCurrent == 0.1f && !gSolarManager.data.loadCurrentRead);
  CHECK_NUM(gPanelWatch.today().seenSec, 3660);
  CHECK_NUM(useSec(), 3600);
  CHECK(fabsf(useWattSec() - 4536.0f) < 0.5f);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":61,\"sun\":0,"
                                          "\"vMax\":0.3,\"wMax\":0}}}");
  // In the sun at 13.2 V: the LOAD current is read where the charge current is not, and the other
  // way round. The use is the LOAD current's, 0.25 A (198 watt-seconds a minute), and not the
  // 3 A that go into the battery.
  ms += kMin;
  pollReads(ms, kSunB, true, kSunP, false, 0.0f, true, 0.25f);
  CHECK_NUM(useSec(), 3660);
  CHECK(fabsf(useWattSec() - (4536.0f + 198.0f)) < 0.5f);
  ms += kMin;
  pollReads(ms, kSunB, true, kSunP, true, kSunA, false, 0.0f);
  CHECK(gSolarManager.data.loadCurrent == 0.25f);
  CHECK_NUM(useSec(), 3660);
  CHECK(fabsf(useWattSec() - (4536.0f + 198.0f)) < 0.5f);
  ms += kMin;
  pollLoad(ms, kSunB, kSunP, kSunA, 0.25f);
  CHECK_NUM(useSec(), 3720);
  CHECK(fabsf(useWattSec() - (4536.0f + 2.0f * 198.0f)) < 0.5f);
  CHECK_NUM(gPanelWatch.today().seenSec, 3840);
  // A poll with neither of the panel's readings is passed over, as one that failed: no time and
  // no use, whatever the LOAD current read. So is a poll that failed.
  ms += kMin;
  pollReads(ms, kSunB, false, 0.0f, false, 0.0f, true, 0.5f);
  CHECK(gSolarManager.data.loadCurrent == 0.5f && gSolarManager.data.loadCurrentRead);
  ms += kMin;
  failedPoll(ms);
  CHECK_NUM(gPanelWatch.today().seenSec, 3840);
  CHECK_NUM(useSec(), 3720);
  CHECK(fabsf(useWattSec() - (4536.0f + 2.0f * 198.0f)) < 0.5f);
  // The next poll stands for their time, with its own current: 0.25 A for 3 minutes.
  ms += kMin;
  pollLoad(ms, kSunB, kSunP, kSunA, 0.25f);
  CHECK_NUM(gPanelWatch.today().seenSec, 4020);
  CHECK_NUM(useSec(), 3900);
  CHECK(fabsf(useWattSec() - (4536.0f + 5.0f * 198.0f)) < 0.5f);
  // The day ends with the report, without its use. The next one is all read, and has its use: 5
  // minutes at 0.25 A, 0.3 Wh (the first poll after the report stands for the minute since it).
  finishPanelDay();
  CHECK_NUM(useSec(), 0);
  CHECK(useWattSec() == 0.0f);
  pollsLoad(ms + kMin, kMin, 5, kSunB, kSunP, kSunA, 0.25f);
  CHECK_NUM(gPanelWatch.today().seenSec, 300);
  CHECK_NUM(useSec(), 300);
  CHECK_TEXT(valueOf(daily(true), "use"), "0.3");
  CHECK_NUM(gOpenFiles, 0);

  // As the charger's registers: the reader's own code takes the LOAD register as the current, a
  // count a little under zero as none (a reading of nothing on LOAD), and up to the top of its
  // scale, 79.16 A, as a current like any other.
  start();
  wipeFlash();
  const float volts = scaleVoltage(rawVolts(12.8));
  const float quarter = scaleCurrent(rawAmps(0.25));
  CHECK(fabsf(quarter - 0.25f) < 0.01f);
  CHECK(pollRaw(kMin, rawVolts(12.8), rawVolts(0.3), rawAmps(0.0), rawAmps(0.25)));
  CHECK(pollRaw(2 * kMin, rawVolts(12.8), rawVolts(0.3), rawAmps(0.0), rawAmps(0.25)));
  CHECK_NUM(useSec(), 60);
  CHECK(fabsf(useWattSec() - volts * quarter * 60.0f) < 0.01f);
  CHECK(pollRaw(3 * kMin, rawVolts(12.8), rawVolts(0.3), rawAmps(0.0), 0xFFF8));
  CHECK(gSolarManager.data.loadCurrent == 0.0f && gSolarManager.data.loadCurrentRead);
  CHECK_NUM(useSec(), 120);
  CHECK(fabsf(useWattSec() - volts * quarter * 60.0f) < 0.01f);
  CHECK(pollRaw(4 * kMin, rawVolts(12.8), rawVolts(0.3), rawAmps(0.0), 0x7FFF));
  CHECK_NUM(useSec(), 180);
  CHECK(fabsf(useWattSec() - (volts * quarter * 60.0f + volts * scaleCurrent(0x7FFF) * 60.0f)) < 0.5f);
  CHECK(fabsf(volts * scaleCurrent(0x7FFF) * 60.0f - 12.8f * 79.16f * 60.0f) < 10.0f);
  // 191 and 60,792 watt-seconds: 16.9 Wh.
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":3,\"sun\":0,"
                                          "\"vMax\":0.3,\"wMax\":0,\"use\":16.9}}}");
  CHECK_NUM(gNotes.size(), 0);
}

// "use" in the daily report: the day's use in Wh to tenths, after the best power and before the
// hours without steady sun, for a day all of whose time had a reading of the LOAD current. A day
// that is held over, as its report had no memory for it, runs on with its use, and the next
// report carries the two as one day, with the use of both; or without a use, when a poll of
// either part did not read the current.
static void testUseInTheDailyReport() {
  start();
  wipeFlash();
  // 26 hours without sun, with 0.1 A out of LOAD at 12.6 V: the alarm, and the use beside it,
  // 26 x 3600 x 1.26 = 117,936 watt-seconds, 32.8 Wh.
  unsigned long ms = pollsLoad(kMin, kMin, 26 * 60 + 1, kDarkB, kDarkP, kDarkA, 0.1f);
  CHECK(gPanelWatch.alert());
  CHECK_NUM(gNotes.size(), 1);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":1560,\"sun\":0,"
                                          "\"vMax\":0.3,\"wMax\":0,\"use\":32.8,\"dark\":26}}}");
  finishPanelDay();

  // The next day's report has no memory for its figures: the day is held over, and the polls
  // after it add to it, its use too. Half an hour at 0.1 A, and then half an hour at 0.2 A: 2268
  // and 4536 watt-seconds, 1.9 Wh in all.
  ms = pollsLoad(ms + kMin, kMin, 30, kDarkB, kDarkP, kDarkA, 0.1f);
  {
    TestJsonDocument doc;
    doc["solar"]["commOk"] = 1;
    heapLeft(0);
    JsonArray padding = doc["pad"].to<JsonArray>();
    for (int i = 0; i < 2 * ARDUINOJSON_POOL_CAPACITY && !doc.overflowed(); ++i) {
      padding.add(i);
    }
    heapLeft(-1);
    appendPanelDayToDaily(doc, reportTime());
    std::string json;
    serializeJson(doc, json);
    CHECK(json.find("panel") == std::string::npos);
  }
  CHECK(gPanelDayHeldOver);
  finishPanelDay();
  CHECK(!gPanelDayHeldOver);
  CHECK_NUM(gPanelWatch.today().seenSec, 1800);
  CHECK_NUM(useSec(), 1800);
  ms = pollsLoad(ms + kMin, kMin, 30, kDarkB, kDarkP, kDarkA, 0.2f);
  CHECK_NUM(useSec(), 3600);
  CHECK(fabsf(useWattSec() - (2268.0f + 4536.0f)) < 0.5f);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":60,\"sun\":0,"
                                          "\"vMax\":0.3,\"wMax\":0,\"use\":1.9,\"dark\":27}}}");
  finishPanelDay();
  CHECK_NUM(useSec(), 0);

  // A day held over with a poll that did not read the current: the two parts go out as one day
  // without a use, as the seconds of that poll had no reading.
  ms = pollsLoad(ms + kMin, kMin, 10, kDarkB, kDarkP, kDarkA, 0.1f);
  ms += kMin;
  pollReads(ms, kDarkB, true, kDarkP, true, kDarkA, false, 0.0f);
  {
    TestJsonDocument doc;
    doc["solar"]["commOk"] = 1;
    heapLeft(0);
    JsonArray padding = doc["pad"].to<JsonArray>();
    for (int i = 0; i < 2 * ARDUINOJSON_POOL_CAPACITY && !doc.overflowed(); ++i) {
      padding.add(i);
    }
    heapLeft(-1);
    appendPanelDayToDaily(doc, reportTime());
  }
  CHECK(gPanelDayHeldOver);
  finishPanelDay();
  ms = pollsLoad(ms + kMin, kMin, 10, kDarkB, kDarkP, kDarkA, 0.1f);
  CHECK_NUM(gPanelWatch.today().seenSec, 1260);
  CHECK_NUM(useSec(), 1200);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":21,\"sun\":0,"
                                          "\"vMax\":0.3,\"wMax\":0,\"dark\":27}}}");
  CHECK_NUM(gOpenFiles, 0);
}

// The flash copy keeps the day's use: "use", whole watt-seconds, and "useS", its seconds, after
// the best power. A restart brings the day back with its use, and the day goes out with it: the
// time since the copy is lost from the day's time and from its use alike. A copy of the version
// before the use has neither key: it still reads, and its day goes out without its use, as its
// seconds had no reading. The day after it has its use again.
static void testUseInTheFlashCopy() {
  start();
  wipeFlash();
  // 6 hours of polls with 0.1 A out of LOAD at 12.6 V: the copy at the poll 6 hours after the
  // start has 359 minutes of them, 27,140.4 watt-seconds.
  unsigned long ms = pollsLoad(kMin, kMin, 360, kDarkB, kDarkP, kDarkA, 0.1f);
  CHECK_NUM(gWrites, 1);
  const std::string copy = flashDay();
  CHECK_TEXT(copy, "{\"ver\":1,\"seen\":21540,\"sun\":0,\"vMax\":0.3,\"wMax\":0,\"use\":27140,\"useS\":21540,\"dark\":21540,"
                   "\"al\":0,\"rep\":0,\"dV\":0.3,\"dSun\":0}");
  // The restart: the day comes back with its use. The first poll after it stands for no time,
  // and the 30 after it for half an hour, all read: 359 + 30 minutes in the day, 29,408.4
  // watt-seconds, 8.2 Wh.
  start();
  CHECK(panelDayReady());
  CHECK_NUM(gPanelWatch.today().seenSec, 21540);
  CHECK_NUM(useSec(), 21540);
  CHECK(useWattSec() == 27140.0f);
  ms = pollsLoad(kMin, kMin, 31, kDarkB, kDarkP, kDarkA, 0.1f);
  CHECK_NUM(gPanelWatch.today().seenSec, 23340);
  CHECK_NUM(useSec(), 23340);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":389,\"sun\":0,"
                                          "\"vMax\":0.3,\"wMax\":0,\"use\":8.2}}}");
  // A day that a poll without the current read some of keeps the seconds that had one, and the
  // copy too: the restart brings back a day that goes out without its use.
  ms += kMin;
  pollReads(ms, kDarkB, true, kDarkP, true, kDarkA, false, 0.0f);
  CHECK(savePanelDay());
  CHECK_TEXT(valueOf(flash(), "seen"), "23400");
  CHECK_TEXT(valueOf(flash(), "useS"), "23340");
  CHECK_TEXT(valueOf(flash(), "use"), "29408");
  start();
  CHECK(panelDayReady());
  CHECK_NUM(gPanelWatch.today().seenSec, 23400);
  CHECK_NUM(useSec(), 23340);
  pollsLoad(kMin, kMin, 3, kDarkB, kDarkP, kDarkA, 0.1f);
  CHECK_NUM(useSec(), 23460);
  CHECK(valueOf(daily(true), "seen") == "392" && valueOf(daily(true), "use").empty());

  // A copy of the version before the use, of the same 359 minutes: it reads, with no use, and its
  // day goes out without one, also with each poll after the restart read. The copy written at the
  // day's end has no use either: the day that it ends had none. The next day has its use.
  wipeFlash();
  putFlash("{\"ver\":1,\"seen\":21540,\"sun\":0,\"vMax\":0.3,\"wMax\":0,\"dark\":21540,\"al\":0,\"rep\":0,\"dV\":0.3,\"dSun\":0}");
  start();
  CHECK(panelDayReady());
  CHECK_NUM(gPanelWatch.today().seenSec, 21540);
  CHECK_NUM(gPanelWatch.darkSec(), 21540);
  CHECK_NUM(useSec(), 0);
  CHECK(useWattSec() == 0.0f);
  ms = pollsLoad(kMin, kMin, 31, kDarkB, kDarkP, kDarkA, 0.1f);
  CHECK_NUM(gPanelWatch.today().seenSec, 23340);
  CHECK_NUM(useSec(), 1800);
  CHECK_TEXT(withoutProfile(daily(true)), "{\"c\":\"dev:860000000000001\",\"solar\":{\"commOk\":1,\"panel\":{\"seen\":389,\"sun\":0,"
                                          "\"vMax\":0.3,\"wMax\":0}}}");
  CHECK(savePanelDay());
  CHECK_TEXT(valueOf(flash(), "useS"), "1800");
  finishPanelDay();
  CHECK_TEXT(flashDay(), "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":23340,\"al\":0,\"rep\":0,\"dV\":0.3,\"dSun\":0}");
  pollsLoad(ms + kMin, kMin, 10, kDarkB, kDarkP, kDarkA, 0.1f);
  CHECK_NUM(gPanelWatch.today().seenSec, 600);
  CHECK_NUM(useSec(), 600);
  CHECK_TEXT(valueOf(daily(true), "use"), "0.2");
  CHECK_NUM(gOpenFiles, 0);
}

// The flash copy at its longest: every counter and every half hour at its limit, the day's use
// too, and the sun's return still to be told, with the three readings of the poll that brought
// it back (an alarm or a repeat that is owed has the same figures without them). It goes through
// the client's own write and read, which both take up to panelday::STATE_JSON_MAX characters, and
// comes back the same after a restart. The return is then told late, at the first poll, with the readings that
// the copy kept and not that poll's, and the copy written after its note keeps the half hours. The
// two highest voltages are there, as polls read the panel's voltage (a return that the copy of an
// older version owes has "evV").
static void testLongestCopy() {
  start();
  wipeFlash();
  panelday::State s;
  memset(&s, 0, sizeof(s));
  s.day.seenSec = 0xFFFFFFFFUL;
  s.day.sunSec = 0xFFFFFFFFUL;
  s.day.useSec = 0xFFFFFFFFUL;
  s.day.useWattSec = 3.0e38f;  // more than the copy keeps: the most of 32 bits
  s.day.panelMaxV = 199.99f;
  s.day.bestW = 19999.99f;
  s.darkSec = 0xFFFFFFFFUL;
  s.sinceAlertSec = 0xFFFFFFFFUL;
  s.windowSunSec = 0xFFFFFFFFUL;
  s.windowMaxV = 199.99f;
  s.windowVoltsRead = true;
  s.alert = false;  // the sun's return is owed with the alarm off
  s.owed.event = panelday::EVENT_BACK;
  s.owed.darkSec = 0xFFFFFFFFUL;
  s.owed.panelMaxV = 199.99f;
  s.owed.voltsRead = true;
  s.owed.sunSec = 0xFFFFFFFFUL;
  s.owed.back.batteryVolts = 199.99f;
  s.owed.back.panelVolts = 199.99f;
  s.owed.back.chargeAmps = 199.99f;
  // The half hour that is on is that of the first poll after the restart, so that the poll,
  // which stands for no time, leaves the half hours as they are. It is one of 15 January 2027
  // (08:00 to 08:30 UTC), the first whose number has seven digits, as all have from then on.
  const double kLater = 1800000030.5;
  s.slots.hand = halfOf(kLater);
  for (uint8_t i = 0; i < panelday::SLOTS; ++i) {
    s.slots.seenSec[i] = 0xFFFF;
    s.slots.sunSec[i] = 0xFFFF;
    s.slots.wattSec[i] = 3.0e9f;
  }
  s.slots.nowSeenSec = 0xFFFF;
  s.slots.nowSunSec = 0xFFFF;
  s.slots.nowWattSec = 3.0e38f;
  gPanelWatch.restore(s);
  gPanelDayReady = true;
  CHECK(savePanelDay());
  const std::string copy = flash();
  CHECK_NUM(copy.size(), 1423);
  CHECK(copy.size() <= panelday::STATE_JSON_MAX);
  CHECK(copy.find(",\"wMax\":19999.99,\"use\":4294967295,\"useS\":4294967295,\"dark\":4294967295,") != std::string::npos);
  const std::string kOwed = ",\"ev\":3,\"evD\":4294967295,\"evV\":199.99,\"evS\":4294967295,"
                            "\"evB\":199.99,\"evA\":199.99,\"evI\":199.99";
  CHECK(copy.find(kOwed + ",\"hand\":1000000,\"sl\":[65535,65535,1310700000,") != std::string::npos);
  CHECK(copy.size() > 25 && copy.substr(copy.size() - 25) == ",65535,65535,1310700000]}");

  // The restart: the copy is read whole, through the client's own buffer.
  start();
  gNow = kLater;
  CHECK(panelDayReady());
  CHECK_TEXT(watchText(), copy);
  CHECK(gPanelWatch.owed().event == panelday::EVENT_BACK);
  CHECK_NUM(gPanelWatch.slots().hand, 1000000);
  CHECK_NUM(gPanelWatch.slots().nowSeenSec, 0xFFFF);
  // The first poll after it, with sun and readings of its own: the return's note gives those of
  // the poll that brought the sun back, as the copy kept them, and the hours as far as a note
  // tells them.
  gSerialLogs.clear();
  poll(kMin, 13.5f, 19.1f, 4.2f);
  CHECK_NUM(gNotes.size(), 1);
  CHECK(lastNoteSays("\"alert\":\"panel_ok\",\"h\":65535,\"bv\":199.99,\"av\":199.99,\"ic\":199.99,\"se\":true}"));
  CHECK_NUM(gSerialLogs.size(), 1);
  if (gSerialLogs.size() == 1) {
    CHECK_TEXT(gSerialLogs[0], "Solar panel: sun again after 1193046 h (panel 199.99V)");
  }
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  // The note was made from the copy that owes it, and the copy after it owes nothing and keeps
  // the half hours as they were.
  if (gNotes.size() == 1) {
    CHECK_TEXT(gNotes[0].flashThen, copy);
  }
  std::string told = copy;
  const std::string::size_type owedAt = told.find(kOwed);
  CHECK(owedAt != std::string::npos);
  if (owedAt != std::string::npos) told.erase(owedAt, kOwed.size());
  CHECK_TEXT(flash(), told);

  // The client reads up to panelday::STATE_JSON_MAX characters of its copy: with spaces before it
  // up to that many, the longest copy reads whole; with one more it is cut short, is not a copy
  // that this version reads, and the watch starts from nothing.
  start();
  putFlash(std::string(panelday::STATE_JSON_MAX - copy.size(), ' ') + copy);
  CHECK(panelDayReady());
  CHECK_TEXT(watchText(), copy);
  start();
  putFlash(std::string(panelday::STATE_JSON_MAX + 1 - copy.size(), ' ') + copy);
  CHECK(panelDayReady());
  CHECK(gPanelWatch.owed().event == panelday::EVENT_NONE);
  CHECK_NUM(gPanelWatch.slots().hand, 0);
  CHECK_NUM(gPanelWatch.today().seenSec, 0);
  CHECK_NUM(gSerialLogs.size(), 1);
  if (gSerialLogs.size() == 1) {
    CHECK_TEXT(gSerialLogs[0], "Solar panel: flash copy not readable, day starts from nothing");
  }
}

// The hand of the half hours (panelday::Slots::hand) is the half hour that is on, which no poll
// need have come in. Polls a minute apart up to 04:59:30, then the daily report at 05:00:02 (the
// default hour, 05:00 UTC): appendPanelDayToDaily() turns the half hours to the report's time,
// 05:00 (turnTo()), so the hand is the 05:00 one, one past the newest poll's, with nothing in it
// yet. The flash copy
// written then holds that hand, and the half hour that is on as 0,0,0. After a restart the hand
// reads back where it was.
static void testVerifierHandAtTheDailyReport() {
  const double k0400 = 1796356800.0;  // 2026-12-04 04:00:00 UTC
  start();
  wipeFlash();
  runClock(k0400 + 30.5);
  polls(kMin, kMin, 59, kDarkB, kDarkP, kDarkA);  // the last read at 04:59:30.5
  const uint32_t newestPoll = halfOf(k0400 + 30.5 + 59 * 60.0);
  CHECK_NUM(gPanelWatch.slots().hand, newestPoll);  // 04:30
  gMillis = 3571500;                                 // the clock reads 05:00:02 now
  daily(true);
  CHECK_NUM(gPanelWatch.slots().hand, newestPoll + 1);  // 05:00: no poll came in it
  CHECK_NUM(gPanelWatch.slots().nowSeenSec, 0);
  CHECK(savePanelDay());
  const std::string copy = flash();
  char want[32];
  snprintf(want, sizeof(want), ",\"hand\":%u,", (unsigned)(newestPoll + 1));
  CHECK(copy.find(want) != std::string::npos);
  CHECK(copy.size() > 10 && copy.substr(copy.size() - 8) == ",0,0,0]}");
  // A restart: the next poll, at 05:00:30.5, would go to the hand's half hour, as the one that is on.
  start();
  runClock(k0400 + 3630.5);
  gMillis = 0;
  CHECK(panelDayReady());
  CHECK_NUM(gPanelWatch.slots().hand, newestPoll + 1);
}

// The sketch's clock across the wrap of millis() (Copilot's twenty-third review). A client in
// CRITICAL_HIBERNATE does not sync its clock (loop() skips ensureTimeSync() there), and its battery
// can stay that low for weeks: the clock ran on as the Notecard's time at the last sync plus
// millis() less its value then, in 32 bits, which lost 49.7 days at the wrap. A panel_dark told
// before it and the panel_ok that ends it after it went to the server with the panel_ok dated
// first, and the server took the panel_ok for an old note. Run on the sketch's own clock (the
// namespace clockcase, lifted by extract.py), with loop()'s first step in every pass.
static void testClockPastTheWrap() {
  const double kT0 = 1796342400.0;  // the Notecard's time at the sync
  const uint64_t kDay = 86400000ULL, kHour = 3600000ULL;
  uint64_t elapsed = 0;
  // Passes in CRITICAL_HIBERNATE, a pass every POWER_CRITICAL_SLEEP_MS, until `until` after the
  // sync: no sync, and no look at the clock but loop()'s own.
  auto hibernate = [&elapsed](uint64_t until) {
    while (elapsed < until) {
      clockcase::gMs += POWER_CRITICAL_SLEEP_MS;
      elapsed += POWER_CRITICAL_SLEEP_MS;
      clockcase::loopLook();
    }
  };
  // The Notecard answers with its time, an hour before millis() wraps.
  auto syncNow = [&elapsed](double time) {
    clockcase::gLastSyncedEpoch = 0.0;  // no time yet, so the next look syncs
    clockcase::gMs = (uint32_t)(0x100000000ULL - 3600000ULL);
    clockcase::gAnswer = {time, nullptr};
    clockcase::gCardAnswers = true;
    clockcase::gAsks = 0;
    clockcase::ensureTimeSync();
    elapsed = 0;
  };
  syncNow(kT0);
  CHECK_NUM(clockcase::gAsks, 1);
  CHECK_NUM(clockcase::currentEpoch(), kT0);
  // How long the client has run counts on by the same looks (runMillis()): the solar charger's alarms
  // and daily reports say it, and the server puts a run's in the order of that figure.
  const uint64_t ranAtSync = clockcase::runMillis();
  CHECK(ranAtSync == 0x100000000ULL - 3600000ULL);
  // The panel goes dark on day 48 and comes back on day 51, after the wrap (49.7 days): the alarm
  // notes' times are the clock's, as the sketch writes them.
  hibernate(48 * kDay);
  const double dark = clockcase::currentEpoch();
  CHECK(clockcase::gRunMs == ranAtSync + 48 * kDay);  // loop()'s look alone kept it
  hibernate(51 * kDay);
  const double back = clockcase::currentEpoch();
  CHECK(clockcase::runMillis() == ranAtSync + 51 * kDay);
  CHECK(clockcase::gRunMs > 0x100000000ULL && (uint32_t)clockcase::gRunMs == clockcase::gMs);
  CHECK_NUM(clockcase::gAsks, 1);  // no sync in all that time
  CHECK_NUM(dark, kT0 + 48 * 86400.0);
  CHECK_NUM(back, kT0 + 51 * 86400.0);
  CHECK(noteEpochMinute(back) > noteEpochMinute(dark));
  CHECK_NUM(noteEpochMinute(back) - noteEpochMinute(dark), 3 * 86400);
  hibernate(60 * kDay);
  CHECK_NUM(clockcase::currentEpoch(), kT0 + 60 * 86400.0);
  // Nothing but loop()'s own look between two looks 51 days apart: the panel goes dark a day
  // after the sync and comes back on day 52.
  syncNow(kT0);
  hibernate(kDay);
  const double darkOnDay1 = clockcase::currentEpoch();
  hibernate(52 * kDay);
  const double backOnDay52 = clockcase::currentEpoch();
  CHECK_NUM(darkOnDay1, kT0 + 86400.0);
  CHECK_NUM(backOnDay52, kT0 + 52 * 86400.0);
  CHECK_NUM(noteEpochMinute(backOnDay52) - noteEpochMinute(darkOnDay1), 51 * 86400);

  // Out of hibernation an hour past a wrap of the time since the sync, the first pass asks the
  // Notecard (which the wrap had put off for another 6 hours), and its time is taken.
  syncNow(kT0);
  const uint64_t kWrapAndAnHour = 0x100000000ULL + kHour;
  hibernate(kWrapAndAnHour - kWrapAndAnHour % POWER_CRITICAL_SLEEP_MS);
  clockcase::gMs += (uint32_t)(kWrapAndAnHour % POWER_CRITICAL_SLEEP_MS);
  clockcase::loopLook();
  CHECK_NUM(clockcase::gAsks, 1);
  CHECK_NUM(clockcase::currentEpoch(), kT0 + kWrapAndAnHour / 1000.0);
  // The Notecard takes 2 s to answer: its time is that of its answer, and the clock counts on from
  // there, not from the ask.
  const uint64_t ranBeforeTheAsk = clockcase::runMillis();
  clockcase::gAnswer = {kT0 + 5000000.0, nullptr};
  clockcase::gAnswerTakesMs = 2000;
  clockcase::ensureTimeSync();
  clockcase::gAnswerTakesMs = 0;
  CHECK_NUM(clockcase::gAsks, 2);
  CHECK_NUM(clockcase::currentEpoch(), kT0 + 5000000.0);
  // A sync starts the time since the sync over, and not how long the client has run.
  CHECK(clockcase::runMillis() == ranBeforeTheAsk + 2000);
  // The next pass, a second later, does not ask again: the sync started the 6 hours over.
  clockcase::gMs += 1000;
  clockcase::loopLook();
  clockcase::ensureTimeSync();
  CHECK_NUM(clockcase::gAsks, 2);
  CHECK_NUM(clockcase::currentEpoch(), kT0 + 5000001.0);

  // The time within a pass counts too: the clock is read later in a pass than loop()'s look (after
  // a solar poll, or tank sensors that warm up), and currentEpoch() and ensureTimeSync() each look
  // again. A pass that begins a second before the 6 hours since the sync are up, and asks 90 s
  // later, asks the Notecard; and the time read 90 s into a pass is 90 s later than at its start.
  syncNow(kT0);
  clockcase::gMs += (uint32_t)(6 * kHour - 1000);
  clockcase::loopLook();
  clockcase::gMs += 90000;
  clockcase::gAnswer = {kT0 + 6 * 3600.0 + 89.0, nullptr};
  clockcase::ensureTimeSync();
  CHECK_NUM(clockcase::gAsks, 2);
  CHECK_NUM(clockcase::currentEpoch(), kT0 + 6 * 3600.0 + 89.0);
  syncNow(kT0);
  clockcase::gMs += (uint32_t)kHour;
  clockcase::loopLook();
  clockcase::gMs += 90000;
  CHECK_NUM(clockcase::currentEpoch(), kT0 + 3600.0 + 90.0);
  CHECK_NUM(clockcase::gAsks, 1);

  // A Notecard that stops answering, outside hibernation: every pass after the 6 hours asks again,
  // and the clock runs on from the last sync, across the wrap, never back.
  clockcase::gLastSyncedEpoch = 0.0;
  clockcase::gMs = 0xF0000000u;
  clockcase::gAnswer = {kT0, nullptr};
  clockcase::gAsks = 0;
  clockcase::ensureTimeSync();
  CHECK_NUM(clockcase::gAsks, 1);
  clockcase::gCardAnswers = false;
  elapsed = 0;
  double before = kT0;
  int backwards = 0;
  long long asked = 0, passes = 0;
  while (elapsed < 50 * kDay) {
    clockcase::gMs += 10 * 60000;  // a pass every 10 minutes
    elapsed += 10 * 60000;
    clockcase::loopLook();
    const int asksBefore = clockcase::gAsks;
    clockcase::ensureTimeSync();
    if (clockcase::gAsks != asksBefore) {
      ++asked;
    }
    ++passes;
    const double now = clockcase::currentEpoch();
    if (now < before) {
      ++backwards;
    }
    before = now;
  }
  CHECK_NUM(backwards, 0);
  CHECK_NUM(clockcase::currentEpoch(), kT0 + 50 * 86400.0);
  CHECK_NUM(asked, passes - 36);  // every pass after the first 6 hours (36 passes)
  clockcase::gCardAnswers = true;
}

int main() {
  const char *const tmp = getenv("TMPDIR");
  snprintf(gDir, sizeof(gDir), "%s/panelclientXXXXXX", (tmp != nullptr && tmp[0] != '\0') ? tmp : "/tmp");
  if (mkdtemp(gDir) == nullptr) {
    printf("no folder for the flash\n");
    return 2;
  }
  // As the sketch starts, the flash copy is still to be read and no try has been made. (start()
  // sets both for the cases below, so the sketch's own first values are looked at here.)
  CHECK(!gPanelDayReady);
  CHECK_NUM(gPanelDayLoadTries, 0);
  CHECK(!gPanelDayReportPassed);
  CHECK_NUM(gPanelDayCopyDarkSec, 0);
  // ... no day is held over, and no daily report is waiting for another try.
  CHECK(!gPanelDayHeldOver);
  CHECK(!gDailyReportGivenUp);
  CHECK_NUM(gDailyReportGivenUpMillis, 0);
  CHECK_NUM(DAILY_REPORT_RETRY_MS, 900000UL);
  CHECK_NUM(gDailyReportTries, 0);
  // ... no try at a solar poll has been timed, and no reading of the charger has been here.
  CHECK(!gSolarTryTimed);
  CHECK_NUM(gSolarTryAtMillis, 0);
  CHECK_NUM(SOLAR_TRY_GAPS, 3);
  CHECK_NUM(sizeof(gSolarTryGapsMs) / sizeof(gSolarTryGapsMs[0]), 3);
  CHECK_GAPS(0, 0, 0);
  CHECK_NUM(SOLAR_TRY_SPACING_MAX_MS, 3600000UL);
  CHECK(!gPanelReadNoted);
  CHECK_NUM(gPanelNotedReadMillis, 0);
  testSunnyDay();
  testDarkAlarm();
  testNoTextWanted();
  testHibernate();
  testAlarmNoteKicksTheWatchdog();
  testFailedPollsAndGaps();
  testPollSpacing();
  testHibernateWithPollsThatFail();
  testReaderSaysWhatItRead();
  testKeptVoltageIsNoReading();
  testRestart();
  testRestartBeforeTheNote();
  testAlarmWaitsForAReading();
  testAlarmWithoutTheVoltage();
  testRestartAfterTheMorningsSun();
  testWritesForTheSunsReturn();
  testWritesADay();
  testFirmwareUpdate();
  testMonitoringSwitchedOff();
  testSwitchedOffWithCopyUnread();
  testOneSunnyPollAfterAnOutage();
  testFailedPollsAcrossTheClockWrap();
  testUnreadableCopy();
  testCopyNotReadYet();
  testCopyAfterAFailedCall();
  testCopyReadsAfterAReport();
  testCopyGivenUpIsWrittenOver();
  testSaveFails();
  testNoteWithoutMemory();
  testReaderStops();
  testChargerWatchStartsOver();
  testFirstAlarmNeverSent();
  testAlarmToldLate();
  testLateReturnTellsItsOwnReadings();
  testLateAlarmWaitsForTheSun();
  testSecondTellingIsTheLastCopys();
  testTriesAreTimed();
  testPassesThatTakeLong();
  testTwoFailedPollsAroundHibernate();
  testStartsReading();
  testStartsReadingIsAPoll();
  testDayEndsWithAStartsReading();
  testReaderStartsAgain();
  testTriesAgainstTheRule();
  testOldTimesChangeNothing();
  testHalfHoursOfPolls();
  testHalfHourOfTheRead();
  testProfileAfterTheLinkWentDown();
  testNoProfileWhileTheClockIsBehind();
  testLoadCurrentGoesToTheWatch();
  testUseInTheDailyReport();
  testUseInTheFlashCopy();
  testLongestCopy();
  testVerifierHandAtTheDailyReport();
  testClockPastTheWrap();
  CHECK_NUM(gOpensRightAfterAFailure, 0);
  wipeFlash();
  rmdir(gDir);
  printf("panel client harness: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
