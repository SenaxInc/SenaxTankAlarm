// Host tests for the client sketch's own solar state code. The lines under test are the
// sketch's: lift_sketch.py copies them out of TankAlarm-112025-Client-BluesOpta.ino (the state
// file's name, the solar-only variables, the functions that load and save the state, the
// pieces of setup(), loop(), applyConfigUpdate() and updatePowerState() that use them, and what a
// start does first for files left in their .tmp, recoverOrphanedTmpFiles()), and the Makefile
// gives this file the result as solar_state_lifted.inc. The writer, the opener and the recovery
// of a .tmp are the repository's own (TankAlarm_Platform.h, TankAlarm_StoredFile.h).
//
// A pass of loop() is the sketch's too, from the daily report to the sunset check
// (liftedReportAndSunsetBlock()): the report's save writes the sunset flag as it stands, so how
// often the flash is written depends on which of the two loop() runs first. An earlier version
// of this file wrote those few lines out by hand, the sunset check first, and counted a save a
// day too many for the days whose report goes on the first pass.
//
// What these lines must do, and did not:
//   - save the state where a save can take the file's place. The file was on "/fs", which on the
//     client is the update partition's FAT volume: its rename() does not replace a file, so only
//     the first save took, and every start read that first save again;
//   - leave that volume alone from now on, the old file and its .tmp included;
//   - keep the battery-failure flag raised once the fallback has raised it. A full load right
//     after put the stored flag back, and every pass sent the alarm again;
//   - likewise keep the flags when solar-only is switched on while the client runs;
//   - treat the file as the client's other files that are saved through a .tmp: a state that is
//     only in its .tmp (a save whose rename failed while there was no file) is put in the file's
//     place at a start, is read from the .tmp while that cannot be done, and is not written over;
//     and the file is looked for before it is opened.
//
// The board's two file systems are folders of this test's own, behind the wrappers below: "/cfg"
// renames like LittleFS, "/fs" like FAT. The rest of the sketch is stood in for by a few lines
// (the configuration, the clock, the Notecard, publishNote()).
//
//   solar_state_sketch_test <folder>     writes its files into <folder>, which it makes

#include <errno.h>
#include <ftw.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <string>
#include <vector>

// ArduinoJson's default allocator, which the code under test uses, takes its memory through these
// two, so that a test can make the board run out of it. A block that is already held can still be
// made smaller, as on the board.
static bool gNoMemory = false;
static void *hostMalloc(size_t size) { return gNoMemory ? nullptr : malloc(size); }
static void *hostRealloc(void *block, size_t size) {
  return (gNoMemory && block == nullptr) ? nullptr : realloc(block, size);
}
#define malloc(size) hostMalloc(size)
#define realloc(block, size) hostRealloc(block, size)
#include <ArduinoJson.h>
#undef malloc
#undef realloc

#include "Arduino.h"
#include "TankAlarm_Battery.h"
#include "TankAlarm_Config.h"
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

// ---------------------------------------------------------------------------------------------
// The board's file systems.
// ---------------------------------------------------------------------------------------------
namespace board {

enum Volume {
  kNowhere = 0,  // a name that is not mounted: Mbed answers ENODEV
  kCfg = 1,      // "/cfg": the client's own LittleFS (QSPI partition 4)
  kFs = 2,       // "/fs": the update partition's FAT volume, mounted by the MCUboot core
};

struct Counts {
  int opensToRead;
  int opensToWrite;
  int renames;  // tried
  int renamed;  // done
  int removes;
  int stats;
  int calls() const { return opensToRead + opensToWrite + renames + removes + stats; }
  int changes() const { return opensToWrite + renames + removes; }
};

static std::string root;    // holds a folder for each board
static std::string folder;  // the board in use: <root>/<name>, with "cfg" and "fs" inside
static Counts counts[3];
// The file calls since the counts were last cleared, in their order: "stat <path>", "read <path>"
// (an open to read), "write <path>" (an open to write), "rename <from>" and "remove <path>".
static std::vector<std::string> calls;

// Faults, each for the next call of its kind only, or for as many as its "Times" says.
static int failOpenToRead = 0;        // fopen() for reading fails with this errno, ...
static std::string failOpenToReadOf;  // ... when this is set, only the open of this path
static int failOpenToWrite = 0;       // fopen() for writing fails with this errno
static int failRename = 0;            // rename() fails with this errno and moves nothing, ...
static int failRenameTimes = 1;       // ... so many times in a row
static int failStat = 0;              // stat() fails with this errno, ...
static int failStatTimes = 1;         // ... so many times in a row
static bool failRead = false;         // fread() reads nothing and leaves the stream in error
static bool failWrite = false;        // fwrite() writes nothing and leaves the stream in error
static FILE *inError = nullptr;

static void clearCounts() {
  memset(counts, 0, sizeof(counts));
  calls.clear();
}

// A fault that is set fails this call, and is used up after the last of its times.
static bool faultHits(int *fault, int *times) {
  if (*fault == 0) {
    return false;
  }
  errno = *fault;
  if (--*times <= 0) {
    *fault = 0;
    *times = 1;
  }
  return true;
}

static Volume volumeOf(const char *path, std::string *host) {
  const std::string name = path;
  if (name.compare(0, 5, "/cfg/") == 0) {
    *host = folder + name;
    return kCfg;
  }
  if (name.compare(0, 4, "/fs/") == 0) {
    *host = folder + name;
    return kFs;
  }
  return kNowhere;
}

static FILE *openFile(const char *path, const char *mode) {
  std::string host;
  const Volume volume = volumeOf(path, &host);
  const bool writes = strpbrk(mode, "wa+") != nullptr;
  if (writes) {
    ++counts[volume].opensToWrite;
  } else {
    ++counts[volume].opensToRead;
  }
  calls.push_back(std::string(writes ? "write " : "read ") + path);
  if (volume == kNowhere) {
    errno = ENODEV;
    return nullptr;
  }
  int *fault = writes ? &failOpenToWrite : &failOpenToRead;
  if (*fault != 0 && (writes || failOpenToReadOf.empty() || failOpenToReadOf == path)) {
    errno = *fault;
    *fault = 0;
    if (!writes) {
      failOpenToReadOf.clear();
    }
    return nullptr;
  }
  return fopen(host.c_str(), mode);
}

static int renameFile(const char *from, const char *to) {
  std::string hostFrom;
  std::string hostTo;
  const Volume volume = volumeOf(from, &hostFrom);
  const Volume volumeTo = volumeOf(to, &hostTo);
  ++counts[volume].renames;
  calls.push_back(std::string("rename ") + from);
  if (volume == kNowhere || volumeTo == kNowhere) {
    errno = ENODEV;
    return -1;
  }
  if (volume != volumeTo) {
    errno = EXDEV;
    return -1;
  }
  if (faultHits(&failRename, &failRenameTimes)) {
    return -1;
  }
  if (volume == kFs) {
    // FAT: f_rename() answers FR_EXIST when the new name is in use, and Mbed makes it EEXIST.
    struct stat st;
    if (stat(hostTo.c_str(), &st) == 0) {
      errno = EEXIST;
      return -1;
    }
  }
  const int result = rename(hostFrom.c_str(), hostTo.c_str());
  if (result == 0) {
    ++counts[volume].renamed;
  }
  return result;
}

static int removeFile(const char *path) {
  std::string host;
  const Volume volume = volumeOf(path, &host);
  ++counts[volume].removes;
  calls.push_back(std::string("remove ") + path);
  if (volume == kNowhere) {
    errno = ENODEV;
    return -1;
  }
  return remove(host.c_str());
}

// The looks of the writer, of the opener and of a start's recovery.
static int statFile(const char *path, struct stat *st) {
  std::string host;
  const Volume volume = volumeOf(path, &host);
  ++counts[volume].stats;
  calls.push_back(std::string("stat ") + path);
  if (volume == kNowhere) {
    errno = ENODEV;
    return -1;
  }
  if (faultHits(&failStat, &failStatTimes)) {
    return -1;
  }
  return stat(host.c_str(), st);
}

static size_t readFile(void *to, size_t size, size_t count, FILE *file) {
  if (failRead) {
    failRead = false;
    inError = file;
    return 0;
  }
  return fread(to, size, count, file);
}

static size_t writeFile(const void *from, size_t size, size_t count, FILE *file) {
  if (failWrite) {
    failWrite = false;
    inError = file;
    errno = ENOSPC;
    return 0;
  }
  return fwrite(from, size, count, file);
}

static int errorOf(FILE *file) { return (file == inError) ? 1 : ferror(file); }

static int closeFile(FILE *file) {
  if (file == inError) {
    inError = nullptr;
  }
  return fclose(file);
}

}  // namespace board

// ---------------------------------------------------------------------------------------------
// The code under test. Only calls are replaced ("struct stat" stays as it is), and every system
// header these names come from is in already.
// ---------------------------------------------------------------------------------------------
#define fopen board::openFile
#define rename board::renameFile
#define remove board::removeFile
#define stat(path, st) board::statFile(path, st)
#define fread board::readFile
#define fwrite board::writeFile
#define ferror board::errorOf
#define fclose board::closeFile

// The repository's own writer, its recovery of a .tmp, and its opener for a stored file. Their
// POSIX parts compile without the Mbed headers.
#define TANKALARM_POSIX_FILE_IO_AVAILABLE
#include "TankAlarm_Platform.h"
#include "TankAlarm_StoredFile.h"

// What the sketch has around the lifted lines, as far as they use it.
#define FILESYSTEM_AVAILABLE
#define POSIX_FILE_IO_AVAILABLE
#define ARDUINO_ARCH_MBED  // after TankAlarm_Platform.h: it selects the lifted functions' branch

struct HostConfig {
  SolarOnlyConfig solarOnlyConfig;
  VinMonitorConfig vinMonitor;
  char siteName[32];
  uint8_t reportHour;  // the scheduled daily report, UTC
  uint8_t reportMinute;
};
static HostConfig gConfig;

static bool gStorageUp = true;  // the client's own file system is mounted
static bool isStorageAvailable() { return gStorageUp; }

static char gDeviceUID[48] = "dev:864475040000000";
#define ALARM_FILE "alarm.qo"

static double gClock = 0.0;      // UTC seconds; 0 = the clock is not set
static bool gClockKnown = true;  // false: the time runs on, and the client has not got it yet
static double currentEpoch() { return gClockKnown ? gClock : 0.0; }
// The sketch keeps the time of its last sync with the Notecard, and takes "not 0" for "the clock
// is set". Here that is the clock itself, and nothing has to fetch the time.
#define gLastSyncedEpoch currentEpoch()
static void ensureTimeSync() {}
static uint32_t noteEpochMinute(double epoch) {
  if (!(epoch > 0.0)) {
    return 0;
  }
  const uint32_t seconds = (uint32_t)epoch;
  return seconds - (seconds % 60U);
}
static float roundTo(float value, int decimals) {
  (void)decimals;
  return value;
}

static std::vector<std::string> gLog;
static void addSerialLog(const char *message) { gLog.push_back(message); }

struct Note {
  std::string file;
  std::string body;
  bool sync;
};
static std::vector<Note> gNotes;
static void publishNote(const char *fileName, JsonDocument &doc, bool syncNow) {
  Note note;
  note.file = fileName;
  serializeJson(doc, note.body);
  note.sync = syncNow;
  gNotes.push_back(note);
}

// The Notecard, as far as the sunset protocol's hub.sync goes.
struct J {
  int unused;
};
static int gHubSyncs = 0;
struct HostNotecard {
  J request;
  J response;
  J *newRequest(const char *name) {
    if (strcmp(name, "hub.sync") == 0) {
      ++gHubSyncs;
    }
    return &request;
  }
  J *requestAndResponse(J *) { return &response; }
  void deleteResponse(J *) {}
};
static HostNotecard notecard;
static const char *JGetString(J *, const char *) { return ""; }

static void performStartupDebounce();

// The daily report itself. loop()'s lines around it are lifted; what it sends is not this
// suite's subject.
static int gReportsSent = 0;
static void sendDailyReport() { ++gReportsSent; }
// What is new in the solar charger's own log, which loop() sends just before the report. Nor is this.
static void sendChargerLogNews(bool) {}
// The end of the solar panel's day, which loop() calls after the report. Not this suite's subject.
static void finishPanelDay() {}

#include "solar_state_lifted.inc"

#undef fopen
#undef rename
#undef remove
#undef stat
#undef fread
#undef fwrite
#undef ferror
#undef fclose

// setup()'s debounce waits for steady power, then says so. Here it only takes its time.
static unsigned long gDebounceMs = 30000UL;
static void performStartupDebounce() {
  gHostMillis += gDebounceMs;
  gSolarOnlyStartupComplete = true;
  gSolarOnlySensorsReady = true;
}

// ---------------------------------------------------------------------------------------------
// The test's own tools.
// ---------------------------------------------------------------------------------------------
static const char *const kState = SOLAR_STATE_FILE;
static const char *const kStateTmp = SOLAR_STATE_FILE ".tmp";  // what a save writes, then renames
static const char *const kOldState = "/fs/solar_state.json";  // where it was

static std::string hostPath(const std::string &path) { return board::folder + path; }

static bool exists(const std::string &path) {
  struct stat st;
  return stat(hostPath(path).c_str(), &st) == 0;
}

static std::string textOf(const std::string &path) {
  FILE *file = fopen(hostPath(path).c_str(), "rb");
  if (file == nullptr) {
    return "(none)";
  }
  std::string text;
  char buf[512];
  size_t got;
  while ((got = fread(buf, 1, sizeof(buf), file)) > 0) {
    text.append(buf, got);
  }
  fclose(file);
  return text;
}

static void put(const std::string &path, const std::string &text) {
  FILE *file = fopen(hostPath(path).c_str(), "wb");
  if (file == nullptr || fwrite(text.data(), 1, text.size(), file) != text.size() || fclose(file) != 0) {
    perror(hostPath(path).c_str());
    exit(2);
  }
}

static int removeEntry(const char *path, const struct stat *, int, struct FTW *) { return remove(path); }

// A board of its own for a test: both volumes there and empty.
static void newBoard(const char *name) {
  board::folder = board::root + "/" + name;
  nftw(board::folder.c_str(), removeEntry, 16, FTW_DEPTH | FTW_PHYS);
  if (mkdir(board::folder.c_str(), 0755) != 0 || mkdir(hostPath("/cfg").c_str(), 0755) != 0 ||
      mkdir(hostPath("/fs").c_str(), 0755) != 0) {
    perror(board::folder.c_str());
    exit(2);
  }
  board::clearCounts();
  board::failOpenToRead = 0;
  board::failOpenToReadOf.clear();
  board::failOpenToWrite = 0;
  board::failRename = 0;
  board::failRenameTimes = 1;
  board::failStat = 0;
  board::failStatTimes = 1;
  board::failRead = false;
  board::failWrite = false;
  gStorageUp = true;
  gNoMemory = false;
  gNotes.clear();
  gLog.clear();
  gHubSyncs = 0;
  Serial.printed.clear();
  gClock = 0.0;
  gClockKnown = true;
  gDebounceMs = 30000UL;
  memset(&gConfig, 0, sizeof(gConfig));
  initSolarOnlyConfig(&gConfig.solarOnlyConfig);
  initVinMonitorConfig(&gConfig.vinMonitor);
  strcpy(gConfig.siteName, "North Lease");
  // 05:00 UTC: with kDawn at 07:00 UTC, a time of night at which a solar-only client is off.
  gConfig.reportHour = DEFAULT_REPORT_HOUR;
  gConfig.reportMinute = DEFAULT_REPORT_MINUTE;
  gReportsSent = 0;
}

// The state file's text, written here by hand so that it does not lean on the header under test.
static std::string stateText(double lastReport, unsigned long bootCount, bool batteryFailed, bool sunsetActive) {
  char text[200];
  snprintf(text, sizeof(text), "{\"lastReportEpoch\":%lu,\"bootCount\":%lu,\"batteryFailed\":%s,\"sunsetActive\":%s}",
           (unsigned long)lastReport, bootCount, batteryFailed ? "true" : "false", sunsetActive ? "true" : "false");
  return text;
}

static bool printed(const char *text) { return Serial.printed.find(text) != std::string::npos; }

static int savesTaken() { return board::counts[board::kCfg].renamed; }

// The client starts: new RAM, then what setup() runs for the state. First the recovery of files
// left in their .tmp, which initializeStorage() makes after a mount that worked, then setup()'s
// solar-only lines.
static void powerUp() {
  liftedRestartRam();
  gHostMillis = 0;
  Serial.printed.clear();
  if (gStorageUp) {
    recoverOrphanedTmpFiles();
  }
  liftedStartBlock();
}

// loop()'s lines from the daily report to the sunset check, once, with the clock where it is:
// the report when it is due, with what loop() does after it (the report time, the save, the next
// scheduled time), and then the sunset check. All of it is the sketch's, in the sketch's order.
// Returns whether a daily report went.
static bool reportIfDue() {
  const int before = gReportsSent;
  liftedReportAndSunsetBlock(millis());
  return gReportsSent != before;
}

// One pass of loop(), a minute long, as far as solar-only mode goes.
static void pass(float vin) {
  gVinVoltage = vin;
  reportIfDue();
  gHostMillis += 60000UL;
  gClock += 60.0;
}

static int notesOfType(const char *type) {
  const std::string needle = std::string("\"y\":\"") + type + "\"";
  int found = 0;
  for (const Note &note : gNotes) {
    if (note.body.find(needle) != std::string::npos) {
      ++found;
    }
  }
  return found;
}

static const double kDawn = 1780038000.0;  // a morning, UTC seconds
static const double kDay = 86400.0;

// ---------------------------------------------------------------------------------------------
// The file is on the client's own file system, and every save takes its place.
// ---------------------------------------------------------------------------------------------
static void testEverySaveTakesTheFilesPlace() {
  newBoard("saves");
  gConfig.solarOnlyConfig.enabled = true;
  CHECK(std::string(kState) == "/cfg/solar_state.json");

  // First start: nothing to load, and the boot count is saved.
  gClock = kDawn;
  powerUp();
  CHECK(printed("No solar state file found"));
  CHECK(gSolarOnlyBootCount == 1);
  CHECK(textOf(kState) == stateText(0, 1, false, false));
  CHECK(savesTaken() == 1);

  // Second and third start: each reads what the one before saved, and saves its own. On the FAT
  // volume the file stayed at the first save, so every start was "boot #2".
  powerUp();
  CHECK(printed("Solar state loaded from flash"));
  CHECK(gSolarOnlyBootCount == 2);
  CHECK(textOf(kState) == stateText(0, 2, false, false));
  powerUp();
  CHECK(gSolarOnlyBootCount == 3);
  CHECK(textOf(kState) == stateText(0, 3, false, false));
  CHECK(savesTaken() == 3);

  // The report time: the first report goes at once, and the next start knows of it.
  CHECK(reportIfDue());
  CHECK(textOf(kState) == stateText(kDawn, 3, false, false));
  gClock = kDawn + 3.0 * 3600.0;
  powerUp();
  CHECK(gSolarOnlyLastReportEpoch == kDawn);
  CHECK(gSolarOnlyBootCount == 4);
  CHECK(textOf(kState) == stateText(kDawn, 4, false, false));

  // No save left its .tmp behind, and none failed.
  CHECK(!exists(std::string(kState) + ".tmp"));
  CHECK(!printed("Failed to save solar state"));

  // The update partition was not asked a thing.
  CHECK(board::counts[board::kFs].calls() == 0);
  CHECK(board::counts[board::kNowhere].calls() == 0);
  CHECK(!exists(kOldState) && !exists(std::string(kOldState) + ".tmp"));
}

// The reason the file moved, shown with the repository's own writer on the two volumes as this
// test models them: on "/cfg" a second save takes the file's place, on "/fs" it cannot.
static void testWhyTheFileMoved() {
  newBoard("why");
  const std::string first = stateText(0, 1, false, false);
  const std::string second = stateText(kDawn, 2, false, true);

#define fopen board::openFile
#define rename board::renameFile
#define remove board::removeFile
  CHECK(tankalarm_posix_write_file_atomic("/cfg/x.json", first.data(), first.size()));
  CHECK(tankalarm_posix_write_file_atomic("/cfg/x.json", second.data(), second.size()));
  CHECK(tankalarm_posix_write_file_atomic("/fs/x.json", first.data(), first.size()));
  CHECK(!tankalarm_posix_write_file_atomic("/fs/x.json", second.data(), second.size()));
#undef fopen
#undef rename
#undef remove
  CHECK(textOf("/cfg/x.json") == second);
  CHECK(!exists("/cfg/x.json.tmp"));
  CHECK(textOf("/fs/x.json") == first);         // stuck at the first save
  CHECK(textOf("/fs/x.json.tmp") == second);    // the newest state, where no start looks
  CHECK(printed("atomic write failed (rename): /fs/x.json"));
}

// What the firmware before this one left on the update partition stays there, untouched and
// unread: the first save, and beside it the .tmp of the last save that failed.
static void testTheOldFilesAreLeftAlone() {
  newBoard("old-files");
  gConfig.solarOnlyConfig.enabled = true;
  gConfig.vinMonitor.enabled = true;
  const std::string oldFile = stateText(0, 1, false, false);
  const std::string oldTmp = "{\"lastReportEpoch\":1779950000.25,\"bootCount\":2,\"batteryFailed\":false,\"sunsetActive\":true}";
  const std::string image(3000, '\xA5');
  put(kOldState, oldFile);
  put(std::string(kOldState) + ".tmp", oldTmp);
  put("/fs/update.bin", image);
  put("/fs/scratch.bin", image);

  // A day of the new firmware: a start, the daily report, sunset, and a start the day after.
  gClock = kDawn;
  powerUp();
  // Nothing is carried over: the count starts again, and the first daily report goes at once.
  CHECK(gSolarOnlyBootCount == 1);
  CHECK(gSolarOnlyLastReportEpoch == 0.0);
  CHECK(!gSolarOnlySunsetActive);
  pass(13.2f);
  CHECK(gReportsSent >= 1);
  pass(9.8f);
  pass(9.7f);
  pass(9.6f);
  pass(9.5f);
  CHECK(notesOfType("solar_sunset") == 1);
  gClock = kDawn + kDay;
  powerUp();
  CHECK(gSolarOnlyBootCount == 2);
  CHECK(savesTaken() >= 4);

  CHECK(board::counts[board::kFs].calls() == 0);
  CHECK(textOf(kOldState) == oldFile);
  CHECK(textOf(std::string(kOldState) + ".tmp") == oldTmp);
  CHECK(textOf("/fs/update.bin") == image);
  CHECK(textOf("/fs/scratch.bin") == image);
}

// ---------------------------------------------------------------------------------------------
// A state that has not changed is not written again; a save that failed is tried again.
// ---------------------------------------------------------------------------------------------
static void testOnlyAChangedStateIsWritten() {
  newBoard("unchanged");
  gConfig.solarOnlyConfig.enabled = true;
  gClock = kDawn;
  powerUp();
  board::clearCounts();

  // Nothing changed: no call at all.
  saveSolarStateToFlash();
  saveSolarStateToFlash();
  CHECK(board::counts[board::kCfg].calls() == 0);

  // Each field, when it changes, is written once.
  gSolarOnlyLastReportEpoch = kDawn + 0.25;
  saveSolarStateToFlash();
  CHECK(savesTaken() == 1);
  CHECK(textOf(kState) == stateText(kDawn, 1, false, false));
  gSolarOnlyLastReportEpoch = kDawn + 0.75;  // the same second: the same text
  saveSolarStateToFlash();
  CHECK(savesTaken() == 1);
  gSolarOnlyLastReportEpoch = kDawn + 1.0;
  saveSolarStateToFlash();
  CHECK(savesTaken() == 2);
  gSolarOnlyBootCount = 9;
  saveSolarStateToFlash();
  CHECK(savesTaken() == 3);
  gSolarOnlyBatteryFailed = true;
  saveSolarStateToFlash();
  CHECK(savesTaken() == 4);
  gSolarOnlySunsetActive = true;
  saveSolarStateToFlash();
  CHECK(savesTaken() == 5);
  CHECK(textOf(kState) == stateText(kDawn + 1.0, 9, true, true));
  saveSolarStateToFlash();
  CHECK(savesTaken() == 5);
  CHECK(board::counts[board::kCfg].opensToWrite == 5 && board::counts[board::kCfg].renames == 5);

  // And back to an earlier state: written, because the file no longer holds it.
  gSolarOnlySunsetActive = false;
  saveSolarStateToFlash();
  CHECK(savesTaken() == 6);
  CHECK(textOf(kState) == stateText(kDawn + 1.0, 9, true, false));
  const std::string held = textOf(kState);

  // A save that fails at the rename: said so, the file as it was, and the next save writes
  // although the state has not changed since the attempt.
  Serial.printed.clear();
  board::clearCounts();
  gSolarOnlyBootCount = 10;
  board::failRename = EIO;
  saveSolarStateToFlash();
  CHECK(printed("Warning: Failed to save solar state"));
  CHECK(textOf(kState) == held);
  CHECK(savesTaken() == 0);
  saveSolarStateToFlash();
  CHECK(savesTaken() == 1);
  CHECK(textOf(kState) == stateText(kDawn + 1.0, 10, true, false));
  CHECK(!exists(std::string(kState) + ".tmp"));
  saveSolarStateToFlash();
  CHECK(savesTaken() == 1);

  // The same when the .tmp cannot be opened, and when it cannot be written.
  Serial.printed.clear();
  gSolarOnlyBootCount = 11;
  board::failOpenToWrite = ENOSPC;
  saveSolarStateToFlash();
  CHECK(printed("Warning: Failed to save solar state"));
  CHECK(textOf(kState) == stateText(kDawn + 1.0, 10, true, false));
  saveSolarStateToFlash();
  CHECK(savesTaken() == 2);
  CHECK(textOf(kState) == stateText(kDawn + 1.0, 11, true, false));

  Serial.printed.clear();
  gSolarOnlyBootCount = 12;
  board::failWrite = true;
  saveSolarStateToFlash();
  CHECK(printed("Warning: Failed to save solar state"));
  CHECK(textOf(kState) == stateText(kDawn + 1.0, 11, true, false));
  saveSolarStateToFlash();
  CHECK(savesTaken() == 3);
  CHECK(textOf(kState) == stateText(kDawn + 1.0, 12, true, false));

  // A save that failed and was not tried again: the next start reads the last one that took.
  gSolarOnlyBootCount = 50;
  board::failRename = EIO;
  saveSolarStateToFlash();
  powerUp();
  CHECK(gSolarOnlyBootCount == 13);
  CHECK(gSolarOnlyLastReportEpoch == kDawn + 1.0);
  CHECK(gSolarOnlyBatteryFailed && !gSolarOnlySunsetActive);
  // The .tmp that the failed save left is gone: the start's recovery removed it.
  CHECK(printed("tmp cleanup: removed orphan /cfg/solar_state.json.tmp"));
  CHECK(textOf(kState) == stateText(kDawn + 1.0, 13, true, false));
  CHECK(!exists(kStateTmp));

  // A read tells the client what the file holds: a start whose state equals it writes nothing.
  put(kState, stateText(kDawn, 4294967295UL, false, false));
  board::clearCounts();
  liftedRestartRam();
  loadSolarStateFromFlash();
  saveSolarStateToFlash();
  CHECK(board::counts[board::kCfg].changes() == 0);
  CHECK(board::counts[board::kCfg].opensToRead == 1);

  // A read that fails: the client no longer knows what the file holds, and the next save writes
  // although the state is the one it last saved.
  // Nothing is taken from what the client remembers of the file, either.
  gSolarOnlyBootCount = 77;
  saveSolarStateToFlash();
  board::clearCounts();
  board::failOpenToRead = EIO;
  gSolarOnlyBootCount = 3;
  takeStoredSolarCounters();
  CHECK(gSolarOnlyBootCount == 3);
  gSolarOnlyBootCount = 77;
  saveSolarStateToFlash();
  CHECK(savesTaken() == 1);
  CHECK(textOf(kState) == stateText(kDawn, 77, false, false));

  // No file yet, and a state with nothing in it: still written, for the client does not know of
  // a file that holds it.
  newBoard("unchanged-empty");
  liftedRestartRam();
  saveSolarStateToFlash();
  CHECK(savesTaken() == 1);
  CHECK(textOf(kState) == stateText(0, 0, false, false));
  saveSolarStateToFlash();
  CHECK(savesTaken() == 1);
}

// The board is out of memory for a JSON document.
static void testWithoutMemory() {
  // At a save: nothing is written, the file stays whole, and the save is made when there is
  // memory again. (serializeJson() writes what there is of a document that ran out.)
  newBoard("no-memory");
  gConfig.solarOnlyConfig.enabled = true;
  gClock = kDawn;
  powerUp();
  const std::string held = textOf(kState);
  board::clearCounts();
  Serial.printed.clear();
  gSolarOnlyBootCount = 5;
  gNoMemory = true;
  saveSolarStateToFlash();
  gNoMemory = false;
  CHECK(printed("Warning: Failed to save solar state (no memory)"));
  CHECK(board::counts[board::kCfg].calls() == 0);
  CHECK(textOf(kState) == held);
  saveSolarStateToFlash();
  CHECK(savesTaken() == 1);
  CHECK(textOf(kState) == stateText(0, 5, false, false));

  // At a start's load: the file is whole, and the client goes on without it.
  put(kState, stateText(kDawn, 7, true, true));
  liftedRestartRam();
  Serial.printed.clear();
  gNoMemory = true;
  loadSolarStateFromFlash();
  gNoMemory = false;
  CHECK(printed("Warning: solar state file did not read as a solar state"));
  CHECK(gSolarOnlyBootCount == 0 && gSolarOnlyLastReportEpoch == 0.0);
  CHECK(!gSolarOnlyBatteryFailed && !gSolarOnlySunsetActive);
  CHECK(textOf(kState) == stateText(kDawn, 7, true, true));

  // When the fallback is raised: the flag stays up, and the state is saved by the next save.
  newBoard("no-memory-fallback");
  gConfig.solarOnlyConfig.batteryFailureFallback = true;
  gConfig.solarOnlyConfig.batteryFailureThreshold = 2;
  put(kState, stateText(kDawn - kDay, 5, false, true));
  gClock = kDawn;
  powerUp();
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  liftedBatteryFallbackBlock(10.4f);
  gNoMemory = true;
  liftedBatteryFallbackBlock(10.4f);
  gNoMemory = false;
  CHECK(gSolarOnlyBatteryFailed);
  CHECK(gNotes.size() == 1);
  CHECK(textOf(kState) == stateText(kDawn - kDay, 5, false, true));
  for (int i = 0; i < 10; ++i) {
    liftedBatteryFallbackBlock(10.4f);
  }
  CHECK(gSolarOnlyBatteryFailed && gNotes.size() == 1);
  gPowerState = POWER_STATE_NORMAL;
  liftedBatteryFallbackBlock(12.9f);
  CHECK(!gSolarOnlyBatteryFailed);
  // The client took nothing from the file it could not read, so its own boot count, 0, is saved.
  CHECK(textOf(kState) == stateText(0, 0, false, false));
}

// ---------------------------------------------------------------------------------------------
// A start with a file that is not there, cannot be read, or is not a state.
// ---------------------------------------------------------------------------------------------
static void testAStartWithoutAUsableFile() {
  // What the firmware before this one wrote on a volume that kept it loads as it is: the report
  // time as a double, in full.
  newBoard("load");
  gConfig.solarOnlyConfig.enabled = true;
  gClock = kDawn + kDay;
  put(kState, "{\"lastReportEpoch\":1780038000.5,\"bootCount\":41,\"batteryFailed\":false,\"sunsetActive\":true}");
  powerUp();
  CHECK(printed("Solar state loaded from flash"));
  CHECK(gSolarOnlyLastReportEpoch == 1780038000.5);
  CHECK(gSolarOnlyBootCount == 42);
  CHECK(!gSolarOnlyBatteryFailed && gSolarOnlySunsetActive);
  CHECK(textOf(kState) == stateText(1780038000.0, 42, false, true));

  // Keys this firmware does not know do not stop a load; they are gone at the next save.
  put(kState, "{\"v\":3,\"lastReportEpoch\":1780038000,\"bootCount\":7,\"panel\":[1,2],"
              "\"batteryFailed\":true,\"sunsetActive\":false}");
  powerUp();
  CHECK(gSolarOnlyBootCount == 8 && gSolarOnlyBatteryFailed && !gSolarOnlySunsetActive);
  CHECK(textOf(kState) == stateText(1780038000.0, 8, true, false));

  // The file does not open, for another reason than not being there: said so with the errno,
  // nothing is taken, and the start's save writes a new state over it.
  put(kState, stateText(kDawn, 7, true, true));
  board::failOpenToRead = EIO;
  powerUp();
  CHECK(printed("Warning: solar state file did not open, errno 5"));
  CHECK(!printed("No solar state file found"));
  CHECK(!printed("Solar state loaded from flash"));
  CHECK(gSolarOnlyBootCount == 1 && gSolarOnlyLastReportEpoch == 0.0);
  CHECK(!gSolarOnlyBatteryFailed && !gSolarOnlySunsetActive);
  CHECK(textOf(kState) == stateText(0, 1, false, false));

  // It opens and the read fails.
  put(kState, stateText(kDawn, 7, true, true));
  board::failRead = true;
  powerUp();
  CHECK(printed("Warning: solar state file could not be read"));
  CHECK(gSolarOnlyBootCount == 1 && gSolarOnlyLastReportEpoch == 0.0);
  CHECK(!gSolarOnlyBatteryFailed && !gSolarOnlySunsetActive);
  CHECK(textOf(kState) == stateText(0, 1, false, false));

  // It reads, and is not a state.
  const std::string whole = stateText(kDawn, 7, true, true);
  const std::string notStates[] = {
      "", "null", "[]", "42", "\"text\"", "{", whole.substr(0, 20), whole.substr(0, whole.size() - 1),
      std::string(600, 'x'), std::string("{\"note\":\"") + std::string(300, 'n') + "\",\"bootCount\":7}",
  };
  for (const std::string &text : notStates) {
    put(kState, text);
    powerUp();
    if (!printed("Warning: solar state file did not read as a solar state") || gSolarOnlyBootCount != 1 ||
        gSolarOnlyLastReportEpoch != 0.0 || gSolarOnlyBatteryFailed || gSolarOnlySunsetActive ||
        textOf(kState) != stateText(0, 1, false, false)) {
      printf("FAIL a start took \"%.40s\"\n", text.c_str());
      CHECK(false);
    }
    CHECK(!printed("No solar state file found"));
  }

  // A state with more after it, as long as the state is whole within the bytes that are read.
  put(kState, whole + std::string(600, ' '));
  powerUp();
  CHECK(gSolarOnlyBootCount == 8 && gSolarOnlyBatteryFailed && gSolarOnlySunsetActive);

  // The bytes that are read: one less than solarstate::kTextSize. A state that ends on the last
  // of them loads, and one that ends a byte later does not.
  const std::string open255 = whole.substr(0, whole.size() - 1) +
                              std::string(solarstate::kTextSize - 1 - whole.size(), ' ');
  CHECK(open255.size() == 254);
  put(kState, open255 + "}");
  powerUp();
  CHECK(printed("Solar state loaded from flash") && gSolarOnlyBootCount == 8);
  put(kState, open255 + " }");
  powerUp();
  CHECK(printed("Warning: solar state file did not read as a solar state") && gSolarOnlyBootCount == 1);

  // A .tmp beside the file (a save that was cut before its rename) is not read: the start's
  // recovery removes it. (More of this in testAStateLeftInItsTmp().)
  put(kState, stateText(kDawn, 20, false, false));
  put(kStateTmp, "{\"lastReportEpoch\":17800");
  powerUp();
  CHECK(gSolarOnlyBootCount == 21);
  CHECK(textOf(kState) == stateText(kDawn, 21, false, false));
  CHECK(!exists(kStateTmp));
}

// The client's own file system is not there (the board has no partition 4, or the mount failed):
// no file call at all, and the client runs on what it has in memory.
static void testWithoutStorage() {
  newBoard("no-storage");
  gConfig.solarOnlyConfig.enabled = true;
  gConfig.solarOnlyConfig.batteryFailureFallback = true;
  gStorageUp = false;
  put(kState, stateText(kDawn, 7, true, true));
  gClock = kDawn + kDay;
  powerUp();
  CHECK(gSolarOnlyBootCount == 1 && gSolarOnlyLastReportEpoch == 0.0);
  CHECK(reportIfDue());
  takeStoredSolarCounters();
  saveSolarStateToFlash();
  CHECK(gSolarOnlyBootCount == 1 && gSolarOnlyLastReportEpoch == kDawn + kDay);
  CHECK(board::counts[board::kCfg].calls() == 0);
  CHECK(board::counts[board::kFs].calls() == 0);
  CHECK(board::counts[board::kNowhere].calls() == 0);
  CHECK(textOf(kState) == stateText(kDawn, 7, true, true));
  CHECK(!printed("Failed to save"));
}

// ---------------------------------------------------------------------------------------------
// The battery-failure fallback.
// ---------------------------------------------------------------------------------------------
static void criticalPasses(int passes) {
  for (int i = 0; i < passes; ++i) {
    gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
    liftedBatteryFallbackBlock(10.4f);
    gHostMillis += 300000UL;  // POWER_CRITICAL_SLEEP_MS: a pass every 5 minutes
    gClock += 300.0;
  }
}

static void testTheFallbackKeepsItsFlag() {
  // A client on a battery, with the fallback asked for. An earlier solar-only spell left a
  // state on flash, as every solar-only start does: batteryFailed false.
  newBoard("fallback");
  gConfig.solarOnlyConfig.batteryFailureFallback = true;
  gConfig.solarOnlyConfig.batteryFailureThreshold = 3;
  put(kState, stateText(kDawn - 30.0 * kDay, 12, false, true));
  gClock = kDawn;
  powerUp();
  // Not solar-only: the start loads nothing and saves nothing. (Its recovery of files left in
  // their .tmp looks at the folder, as at every start, and finds nothing to do.)
  CHECK(board::counts[board::kCfg].opensToRead == 0 && board::counts[board::kCfg].changes() == 0);
  board::clearCounts();
  CHECK(gSolarOnlyStartupComplete && gSolarOnlySensorsReady);
  CHECK(gSolarOnlyBootCount == 0);
  // It has sent a daily report since it started; loop() notes the time on every client.
  gSolarOnlyLastReportEpoch = kDawn - 3600.0;

  // Two passes in CRITICAL: counted, nothing else.
  criticalPasses(2);
  CHECK(gSolarOnlyBatFailCount == 2 && !gSolarOnlyBatteryFailed);
  CHECK(gNotes.empty());
  CHECK(board::counts[board::kCfg].calls() == 0);

  // The third raises the fallback: one alarm, with the SMS mark.
  criticalPasses(1);
  CHECK(gSolarOnlyBatteryFailed);
  CHECK(isSolarOnlyActive());
  CHECK(printed("BATTERY FAILURE DETECTED"));
  CHECK(gNotes.size() == 1);
  if (gNotes.size() == 1) {
    CHECK(gNotes[0].file == "alarm.qo" && gNotes[0].sync);
    CHECK(gNotes[0].body.find("\"y\":\"battery_failure\"") != std::string::npos);
    CHECK(gNotes[0].body.find("\"se\":true") != std::string::npos);
    CHECK(gNotes[0].body.find("\"failCount\":3") != std::string::npos);
  }
  // From the stored state it took the boot count, which was higher. Not the report time, which
  // was older than its own, and not the flags: the stored batteryFailed was false and the stored
  // sunsetActive true.
  CHECK(gSolarOnlyBootCount == 12);
  CHECK(gSolarOnlyLastReportEpoch == kDawn - 3600.0);
  CHECK(!gSolarOnlySunsetActive);
  CHECK(textOf(kState) == stateText(kDawn - 3600.0, 12, true, false));
  CHECK(savesTaken() == 1);

  // The battery stays flat for four more hours, a pass every 5 minutes. The flag stays up, no
  // alarm is sent again and nothing more is written. (Reloading the stored flag, each of these
  // passes raised the fallback anew and sent the alarm: 48 more.)
  criticalPasses(48);
  CHECK(gSolarOnlyBatteryFailed);
  CHECK(gNotes.size() == 1);
  CHECK(savesTaken() == 1);
  CHECK(board::counts[board::kCfg].opensToRead == 1);

  // LOW_POWER is not a recovery; ECO is, and it is saved.
  gPowerState = POWER_STATE_LOW_POWER;
  liftedBatteryFallbackBlock(11.6f);
  CHECK(gSolarOnlyBatteryFailed && savesTaken() == 1);
  gPowerState = POWER_STATE_ECO;
  liftedBatteryFallbackBlock(12.1f);
  CHECK(!gSolarOnlyBatteryFailed);
  CHECK(printed("Battery recovered"));
  CHECK(textOf(kState) == stateText(kDawn - 3600.0, 12, false, false));
  CHECK(savesTaken() == 2);
  CHECK(gNotes.size() == 1);

  // A second failure is a second alarm, and one only.
  criticalPasses(6);
  CHECK(gSolarOnlyBatteryFailed);
  CHECK(gNotes.size() == 2);
  CHECK(textOf(kState) == stateText(kDawn - 3600.0, 12, true, false));
  CHECK(savesTaken() == 3);
  CHECK(board::counts[board::kFs].calls() == 0);
}

static void testTheFallbackAndTheStoredState() {
  // The stored report time is the later one (the client restarted an hour ago and has not
  // reported since): it is taken, so that the fallback's opportunistic rule does not send a
  // report that went a few hours ago.
  newBoard("fallback-later");
  gConfig.solarOnlyConfig.batteryFailureFallback = true;
  gConfig.solarOnlyConfig.batteryFailureThreshold = 2;
  put(kState, stateText(kDawn - 7200.0, 3, true, true));
  gClock = kDawn;
  powerUp();
  criticalPasses(2);
  CHECK(gSolarOnlyBatteryFailed && !gSolarOnlySunsetActive);
  CHECK(gSolarOnlyLastReportEpoch == kDawn - 7200.0);
  CHECK(gSolarOnlyBootCount == 3);
  CHECK(gNotes.size() == 1);
  gPowerState = POWER_STATE_NORMAL;
  CHECK(!liftedReportDueBlock());
  // The file already said batteryFailed true: the state differs in the sunset flag, so it is
  // written once.
  CHECK(textOf(kState) == stateText(kDawn - 7200.0, 3, true, false));
  CHECK(savesTaken() == 1);

  // No file: the fallback is raised all the same, and its state is the first one written.
  newBoard("fallback-no-file");
  gConfig.solarOnlyConfig.batteryFailureFallback = true;
  gConfig.solarOnlyConfig.batteryFailureThreshold = 2;
  gClock = kDawn;
  powerUp();
  criticalPasses(5);
  CHECK(gSolarOnlyBatteryFailed && gNotes.size() == 1);
  CHECK(textOf(kState) == stateText(0, 0, true, false));

  // A file that cannot be read, or is not a state: the same, and it is written over.
  newBoard("fallback-unread");
  gConfig.solarOnlyConfig.batteryFailureFallback = true;
  gConfig.solarOnlyConfig.batteryFailureThreshold = 2;
  put(kState, "{\"lastReportEpoch\":17800");
  gClock = kDawn;
  powerUp();
  criticalPasses(5);
  CHECK(gSolarOnlyBatteryFailed && gNotes.size() == 1);
  CHECK(printed("Warning: solar state file did not read as a solar state"));
  CHECK(textOf(kState) == stateText(0, 0, true, false));
  CHECK(savesTaken() == 1);

  // The save fails when the fallback is raised: the flag stays up and the alarm is not repeated.
  // The state is written by the next save, here the recovery's.
  newBoard("fallback-save-fails");
  gConfig.solarOnlyConfig.batteryFailureFallback = true;
  gConfig.solarOnlyConfig.batteryFailureThreshold = 2;
  put(kState, stateText(kDawn - kDay, 5, false, false));
  gClock = kDawn;
  powerUp();
  criticalPasses(1);
  board::failRename = EIO;
  criticalPasses(4);
  CHECK(gSolarOnlyBatteryFailed && gNotes.size() == 1);
  CHECK(printed("Warning: Failed to save solar state"));
  CHECK(textOf(kState) == stateText(kDawn - kDay, 5, false, false));
  gPowerState = POWER_STATE_NORMAL;
  liftedBatteryFallbackBlock(12.8f);
  CHECK(!gSolarOnlyBatteryFailed);
  CHECK(textOf(kState) == stateText(kDawn - kDay, 5, false, false));
  // The stored state equals the client's again, but the client cannot know that after a failed
  // save: it writes.
  CHECK(savesTaken() == 1);

  // Not asked for, or the client is set to solar-only: the lines do nothing.
  newBoard("fallback-off");
  gConfig.solarOnlyConfig.batteryFailureFallback = false;
  gClock = kDawn;
  powerUp();
  board::clearCounts();
  criticalPasses(30);
  CHECK(!gSolarOnlyBatteryFailed && gNotes.empty() && board::counts[board::kCfg].calls() == 0);
  gConfig.solarOnlyConfig.batteryFailureFallback = true;
  gConfig.solarOnlyConfig.enabled = true;
  powerUp();
  board::clearCounts();
  criticalPasses(30);
  CHECK(!gSolarOnlyBatteryFailed && gNotes.empty() && board::counts[board::kCfg].calls() == 0);
}

// ---------------------------------------------------------------------------------------------
// Solar-only switched on, and off, by a new configuration while the client runs.
// ---------------------------------------------------------------------------------------------
static void testSwitchedOnWhileRunning() {
  // The stored state is an earlier spell's, and it ended at a sunset.
  newBoard("switched");
  put(kState, stateText(kDawn - 30.0 * kDay, 9, true, true));
  gClock = kDawn;
  powerUp();
  gSolarOnlyLastReportEpoch = kDawn - 3600.0;  // this run's last daily report
  gSolarOnlySunsetActive = true;               // whatever it was: the handler clears it
  gSolarOnlyStateSaved = true;

  gConfig.solarOnlyConfig.enabled = true;
  liftedSolarOnlySwitchedBlock(false);
  CHECK(isSolarOnlyActive());
  CHECK(gSolarOnlyStartupComplete && gSolarOnlySensorsReady);
  // The flags are this run's: the sunset flag the handler has just cleared stays cleared, and
  // the stored batteryFailed is not taken.
  CHECK(!gSolarOnlySunsetActive && !gSolarOnlyStateSaved);
  CHECK(!gSolarOnlyBatteryFailed);
  // The boot count goes on from the stored one; the report time is this run's, the later one,
  // so the switch does not send a daily report of its own.
  CHECK(gSolarOnlyBootCount == 9);
  CHECK(gSolarOnlyLastReportEpoch == kDawn - 3600.0);
  CHECK(!liftedReportDueBlock());
  // The handler reads, and writes nothing.
  CHECK(board::counts[board::kCfg].opensToRead == 1);
  CHECK(board::counts[board::kCfg].changes() == 0);
  CHECK(textOf(kState) == stateText(kDawn - 30.0 * kDay, 9, true, true));
  // The next start counts on.
  powerUp();
  CHECK(gSolarOnlyBootCount == 10);

  // A stored report time that is the later one is taken.
  newBoard("switched-later");
  put(kState, stateText(kDawn - 1800.0, 2, false, false));
  gClock = kDawn;
  powerUp();
  gConfig.solarOnlyConfig.enabled = true;
  liftedSolarOnlySwitchedBlock(false);
  CHECK(gSolarOnlyLastReportEpoch == kDawn - 1800.0 && gSolarOnlyBootCount == 2);
  CHECK(!liftedReportDueBlock());

  // No file: nothing to take, and the first report goes at once.
  newBoard("switched-no-file");
  gClock = kDawn;
  powerUp();
  gConfig.solarOnlyConfig.enabled = true;
  liftedSolarOnlySwitchedBlock(false);
  CHECK(gSolarOnlyBootCount == 0 && gSolarOnlyLastReportEpoch == 0.0);
  CHECK(liftedReportDueBlock());

  // Switched off again: the fallback's flag and count are cleared, and no file call is made.
  gSolarOnlyBatteryFailed = true;
  gSolarOnlyBatFailCount = 7;
  board::clearCounts();
  gConfig.solarOnlyConfig.enabled = false;
  liftedSolarOnlySwitchedBlock(true);
  CHECK(!gSolarOnlyBatteryFailed && gSolarOnlyBatFailCount == 0);
  CHECK(!isSolarOnlyActive());
  CHECK(board::counts[board::kCfg].calls() == 0);

  // Already on, or still off: neither branch runs.
  gConfig.solarOnlyConfig.enabled = true;
  liftedSolarOnlySwitchedBlock(true);
  gConfig.solarOnlyConfig.enabled = false;
  liftedSolarOnlySwitchedBlock(false);
  CHECK(board::counts[board::kCfg].calls() == 0);
}

// ---------------------------------------------------------------------------------------------
// A state that is only in its .tmp: its save's rename failed while there was no file.
// ---------------------------------------------------------------------------------------------
static void testAStateLeftInItsTmp() {
  // The state's first save fails at its rename. The state is in the .tmp, and there is no file.
  newBoard("tmp-only");
  gConfig.solarOnlyConfig.enabled = true;
  gClock = kDawn;
  board::failRename = EIO;
  powerUp();
  CHECK(gSolarOnlyBootCount == 1);
  CHECK(printed("Warning: Failed to save solar state"));
  CHECK(!exists(kState) && textOf(kStateTmp) == stateText(0, 1, false, false));
  // The next save of that run puts the .tmp in the file's place, and then takes that place.
  CHECK(reportIfDue());
  CHECK(printed("Put its .tmp in its place: /cfg/solar_state.json"));
  CHECK(textOf(kState) == stateText(kDawn, 1, false, false) && !exists(kStateTmp));

  // No save follows in that run: the next start's recovery puts the .tmp in the file's place,
  // and the start goes on from the state in it. (The solar state's pair is on the start's list.)
  newBoard("tmp-only-next-start");
  gConfig.solarOnlyConfig.enabled = true;
  gClock = kDawn;
  board::failRename = EIO;
  powerUp();
  CHECK(!exists(kState) && textOf(kStateTmp) == stateText(0, 1, false, false));
  powerUp();
  CHECK(printed("tmp cleanup: recovered /cfg/solar_state.json"));
  CHECK(printed("Solar state loaded from flash"));
  CHECK(gSolarOnlyBootCount == 2);
  CHECK(textOf(kState) == stateText(0, 2, false, false) && !exists(kStateTmp));
  CHECK(board::counts[board::kFs].calls() == 0);

  // The start's recovery cannot rename it either: the state is read from the .tmp, and the
  // start's save puts the .tmp in the file's place before it writes.
  newBoard("tmp-only-recovery-fails");
  gConfig.solarOnlyConfig.enabled = true;
  gClock = kDawn + kDay;
  put(kStateTmp, stateText(kDawn, 6, false, true));
  board::failRename = EIO;  // the recovery's
  powerUp();
  CHECK(printed("tmp cleanup: rename failed, read from its .tmp: /cfg/solar_state.json"));
  CHECK(printed("Only in its .tmp, which could not be renamed; read from there: /cfg/solar_state.json"));
  CHECK(printed("Solar state loaded from flash"));
  CHECK(gSolarOnlyBootCount == 7 && gSolarOnlyLastReportEpoch == kDawn);
  CHECK(!gSolarOnlyBatteryFailed && gSolarOnlySunsetActive);
  CHECK(printed("Put its .tmp in its place: /cfg/solar_state.json"));
  CHECK(textOf(kState) == stateText(kDawn, 7, false, true) && !exists(kStateTmp));
  CHECK(board::counts[board::kCfg].renamed == 2);  // the .tmp into the file's place, then the save

  // Renames go on failing: the state is read from the .tmp at each start, and nothing is written
  // over it, the only copy, while it cannot be put in the file's place.
  newBoard("tmp-only-renames-fail");
  gConfig.solarOnlyConfig.enabled = true;
  gClock = kDawn + kDay;
  put(kStateTmp, stateText(kDawn, 6, false, true));
  for (int start = 0; start < 3; ++start) {
    board::failRename = EIO;
    board::failRenameTimes = 2;  // the recovery's and the save's
    board::clearCounts();
    powerUp();
    CHECK(printed("Solar state loaded from flash"));
    CHECK(gSolarOnlyBootCount == 7 && gSolarOnlyLastReportEpoch == kDawn && gSolarOnlySunsetActive);
    CHECK(printed("Only in its .tmp, which could not be renamed, so nothing is written: /cfg/solar_state.json"));
    CHECK(printed("Warning: Failed to save solar state"));
    CHECK(!exists(kState) && textOf(kStateTmp) == stateText(kDawn, 6, false, true));
    CHECK(board::counts[board::kCfg].opensToWrite == 0 && board::counts[board::kCfg].removes == 0);
    CHECK(board::counts[board::kCfg].renames == 2 && board::counts[board::kCfg].renamed == 0);
  }
  // The flash takes a rename again: the next save puts the .tmp in place, and writes.
  saveSolarStateToFlash();
  CHECK(textOf(kState) == stateText(kDawn, 7, false, true) && !exists(kStateTmp));

  // A .tmp with nothing in it (a first save that was cut before it was closed) is no state. The
  // start's recovery removes it, and the first state is saved.
  newBoard("tmp-empty");
  gConfig.solarOnlyConfig.enabled = true;
  put(kStateTmp, "");
  powerUp();
  CHECK(printed("tmp cleanup: removed empty /cfg/solar_state.json.tmp"));
  CHECK(printed("No solar state file found") && !printed("Warning"));
  CHECK(gSolarOnlyBootCount == 1);
  CHECK(textOf(kState) == stateText(0, 1, false, false) && !exists(kStateTmp));
  // Read while it is still there (the load by itself): no state, no warning, and the save that
  // follows takes the file's place.
  newBoard("tmp-empty-load");
  put(kStateTmp, "");
  liftedRestartRam();
  Serial.printed.clear();
  loadSolarStateFromFlash();
  CHECK(printed("No solar state file found") && !printed("Warning"));
  CHECK(gSolarOnlyBootCount == 0);
  saveSolarStateToFlash();
  CHECK(textOf(kState) == stateText(0, 0, false, false) && !exists(kStateTmp));

  // A .tmp beside the file is a save that never took the file's place, whatever it holds: the
  // file is the state. The load opens the file alone, and a start's recovery removes the .tmp.
  newBoard("tmp-beside");
  gConfig.solarOnlyConfig.enabled = true;
  gClock = kDawn + kDay;
  put(kState, stateText(kDawn, 20, false, false));
  put(kStateTmp, stateText(kDawn + 3600.0, 90, true, true));
  liftedRestartRam();
  board::clearCounts();
  loadSolarStateFromFlash();
  CHECK(gSolarOnlyBootCount == 20 && gSolarOnlyLastReportEpoch == kDawn);
  CHECK(!gSolarOnlyBatteryFailed && !gSolarOnlySunsetActive);
  CHECK(board::counts[board::kCfg].opensToRead == 1 && board::counts[board::kCfg].changes() == 0);
  CHECK(textOf(kStateTmp) == stateText(kDawn + 3600.0, 90, true, true));
  powerUp();
  CHECK(printed("tmp cleanup: removed orphan /cfg/solar_state.json.tmp"));
  CHECK(gSolarOnlyBootCount == 21 && !gSolarOnlyBatteryFailed && !gSolarOnlySunsetActive);
  CHECK(textOf(kState) == stateText(kDawn, 21, false, false) && !exists(kStateTmp));

  // A lone .tmp that does not open is a state that cannot be read: nothing is taken, it is said
  // with the errno, and the start's save writes a new state (after the .tmp went into the file's
  // place, which it then takes).
  newBoard("tmp-only-unread");
  gConfig.solarOnlyConfig.enabled = true;
  gClock = kDawn + kDay;
  put(kStateTmp, stateText(kDawn, 6, false, true));
  board::failRename = EIO;  // the recovery's
  board::failOpenToRead = EIO;
  board::failOpenToReadOf = kStateTmp;
  powerUp();
  CHECK(printed("Warning: solar state file did not open, errno 5"));
  CHECK(!printed("No solar state file found") && !printed("Solar state loaded from flash"));
  CHECK(gSolarOnlyBootCount == 1 && gSolarOnlyLastReportEpoch == 0.0 && !gSolarOnlySunsetActive);
  CHECK(textOf(kState) == stateText(0, 1, false, false) && !exists(kStateTmp));

  // A lone .tmp that is not a state (it cannot be a cut one: what a .tmp holds reaches the folder
  // when it is closed) is no state either, and is written over in the same way.
  newBoard("tmp-only-not-a-state");
  gConfig.solarOnlyConfig.enabled = true;
  put(kStateTmp, "[1,2,3]");
  board::failRename = EIO;  // the recovery's
  powerUp();
  CHECK(printed("Warning: solar state file did not read as a solar state"));
  CHECK(gSolarOnlyBootCount == 1);
  CHECK(textOf(kState) == stateText(0, 1, false, false) && !exists(kStateTmp));

  // The battery-failure fallback reads the same way: it takes the counters of a state that is
  // only in its .tmp, and its save puts that .tmp in place first.
  newBoard("tmp-only-fallback");
  gConfig.solarOnlyConfig.batteryFailureFallback = true;
  gConfig.solarOnlyConfig.batteryFailureThreshold = 2;
  gClock = kDawn;
  put(kStateTmp, stateText(kDawn - kDay, 5, false, true));
  board::failRename = EIO;  // the recovery's
  powerUp();
  CHECK(!exists(kState) && exists(kStateTmp));
  criticalPasses(2);
  CHECK(gSolarOnlyBatteryFailed && gNotes.size() == 1);
  CHECK(gSolarOnlyBootCount == 5 && gSolarOnlyLastReportEpoch == kDawn - kDay);
  CHECK(textOf(kState) == stateText(kDawn - kDay, 5, true, false) && !exists(kStateTmp));

  // So does a configuration that switches solar-only on. It writes nothing, so the .tmp stays
  // where it is, for the next save or the next start.
  newBoard("tmp-only-switched");
  gClock = kDawn;
  put(kStateTmp, stateText(kDawn - 1800.0, 2, false, false));
  board::failRename = EIO;  // the recovery's
  powerUp();
  board::clearCounts();
  gConfig.solarOnlyConfig.enabled = true;
  liftedSolarOnlySwitchedBlock(false);
  CHECK(gSolarOnlyLastReportEpoch == kDawn - 1800.0 && gSolarOnlyBootCount == 2);
  CHECK(board::counts[board::kCfg].changes() == 0);
  CHECK(!exists(kState) && textOf(kStateTmp) == stateText(kDawn - 1800.0, 2, false, false));
  powerUp();
  CHECK(gSolarOnlyBootCount == 3);
  CHECK(textOf(kState) == stateText(kDawn - 1800.0, 3, false, false) && !exists(kStateTmp));
}

// ---------------------------------------------------------------------------------------------
// The state is looked for before it is opened, and nothing is opened where the look fails.
// (What is read goes into the next save, and on the board the first file call after one that
// failed can be shown the folder as it was one change earlier: TankAlarm_StoredFile.h.)
// ---------------------------------------------------------------------------------------------
static void testTheLookBeforeTheOpen() {
  newBoard("look-first");
  gConfig.solarOnlyConfig.enabled = true;
  gClock = kDawn + kDay;
  const std::string look = std::string("stat ") + kState;
  const std::string open = std::string("read ") + kState;

  // A file that is there: the look, then the open of the file, and nothing else.
  put(kState, stateText(kDawn, 7, true, true));
  liftedRestartRam();
  board::clearCounts();
  loadSolarStateFromFlash();
  CHECK(gSolarOnlyBootCount == 7);
  CHECK(board::calls.size() == 2 && board::calls[0] == look && board::calls[1] == open);

  // The same where a running client reads it (the fallback, a new configuration).
  board::clearCounts();
  takeStoredSolarCounters();
  CHECK(board::calls.size() == 2 && board::calls[0] == look && board::calls[1] == open);

  // No file and no .tmp: the first call is the look all the same.
  remove(hostPath(kState).c_str());
  liftedRestartRam();
  board::clearCounts();
  Serial.printed.clear();
  loadSolarStateFromFlash();
  CHECK(!board::calls.empty() && board::calls[0] == look);
  CHECK(printed("No solar state file found"));

  // The look fails: nothing is opened, no state is taken, and it is said with the look's errno.
  put(kState, stateText(kDawn, 7, true, true));
  put(kStateTmp, stateText(kDawn, 8, true, true));
  liftedRestartRam();
  board::clearCounts();
  Serial.printed.clear();
  board::failStat = EIO;
  loadSolarStateFromFlash();
  CHECK(board::calls.size() == 1 && board::calls[0] == look);
  CHECK(printed("Warning: solar state file did not open, errno 5"));
  CHECK(!printed("No solar state file found") && !printed("Solar state loaded from flash"));
  CHECK(gSolarOnlyBootCount == 0 && gSolarOnlyLastReportEpoch == 0.0);
  CHECK(!gSolarOnlyBatteryFailed && !gSolarOnlySunsetActive);
  // The client does not know what the file holds, so its next save writes, and the state that
  // could not be looked for is written over, as one that cannot be read is.
  saveSolarStateToFlash();
  CHECK(textOf(kState) == stateText(0, 0, false, false) && !exists(kStateTmp));

  // A start while the folder cannot be looked at: no state is taken, and the save is refused as
  // well (the writer looks before it writes), so the state is there for the start after it.
  put(kState, stateText(kDawn, 7, true, true));
  board::failStat = EIO;
  board::failStatTimes = 1000;
  board::clearCounts();
  powerUp();
  CHECK(printed("Warning: solar state file did not open, errno 5"));
  CHECK(gSolarOnlyBootCount == 1 && !gSolarOnlyBatteryFailed && !gSolarOnlySunsetActive);
  CHECK(printed("Warning: Failed to save solar state"));
  CHECK(board::counts[board::kCfg].opensToRead == 0 && board::counts[board::kCfg].changes() == 0);
  CHECK(textOf(kState) == stateText(kDawn, 7, true, true));
  board::failStat = 0;
  board::failStatTimes = 1;
  powerUp();
  CHECK(printed("Solar state loaded from flash"));
  CHECK(gSolarOnlyBootCount == 8 && gSolarOnlyBatteryFailed && gSolarOnlySunsetActive);
  CHECK(textOf(kState) == stateText(kDawn, 8, true, true));
}

// ---------------------------------------------------------------------------------------------
// Days of a solar-only client: what is sent, and how often the flash is written.
// ---------------------------------------------------------------------------------------------

// The first five passes after a start. With lateClock the client has not got the time yet on the
// first two: the Notecard answers "time is not yet set" until it has it (syncTimeFromNotecard()),
// and a solar-only client's Notecard starts when the client does. A report that is due then
// waits for the third pass.
static void firstPasses(float vin, bool lateClock) {
  for (int i = 0; i < 5; ++i) {
    gClockKnown = !(lateClock && i < 2);
    pass(vin);
  }
  gClockKnown = true;
}

// From the morning's start to the evening's power loss, with a divider on Vin. Returns the saves.
static int sunnyDay(double dawn, int extraPowerCycles, bool lateClock) {
  const int before = savesTaken();
  gClock = dawn;
  powerUp();
  firstPasses(13.4f, lateClock);
  for (int cycle = 0; cycle < extraPowerCycles; ++cycle) {  // a cloud takes the panel's power
    gClock += 1800.0;
    powerUp();
    firstPasses(13.1f, lateClock);
  }
  gClock = dawn + 11.0 * 3600.0;
  float vin = 10.4f;
  for (int i = 0; i < 12; ++i) {  // dusk: Vin falls 0.1 V a minute, through the 10.0 V mark
    pass(vin);
    vin -= 0.1f;
  }
  return savesTaken() - before;
}

static void testDaysOfASolarOnlyClient() {
  // The day's report goes on the first pass after the start: the client has the time, and the
  // sensors their voltage.
  newBoard("days");
  gConfig.solarOnlyConfig.enabled = true;
  gConfig.vinMonitor.enabled = true;

  // The first day, three saves: the start (boot count), the daily report, the sunset's first
  // sign. The sunset's confirmation finds the state unchanged and writes nothing.
  CHECK(sunnyDay(kDawn, 0, false) == 3);
  CHECK(gReportsSent == 1 && notesOfType("solar_sunset") == 1 && gHubSyncs == 1);
  CHECK(textOf(kState) == stateText(kDawn, 1, false, true));

  // Every day after it, two: the start and the report. loop() sends the report before it checks
  // for sunset, so the report's save still carries the flag of the evening before, which the
  // start loaded. The check then drops the flag, in memory only, and at dusk the file already
  // says what the client sets.
  for (int day = 1; day < 5; ++day) {
    const double dawn = kDawn + day * kDay;
    CHECK(sunnyDay(dawn, 0, false) == 2);
    CHECK(gReportsSent == day + 1);
    CHECK(notesOfType("solar_sunset") == day + 1);
    CHECK(gHubSyncs == day + 1);
    CHECK(gSolarOnlyBootCount == (uint32_t)(day + 1));
    CHECK(textOf(kState) == stateText(dawn, (unsigned long)(day + 1), false, true));
  }

  // One such morning, pass by pass. The start finds the sunset flag of the evening before.
  const double sixth = kDawn + 5.0 * kDay;
  gClock = sixth;
  powerUp();
  CHECK(gSolarOnlySunsetActive && gSolarOnlyBootCount == 6);
  CHECK(textOf(kState) == stateText(sixth - kDay, 6, false, true));
  const int saves = savesTaken();
  // The first pass: the report, saved with the flag still up, and then the sunset check, which
  // takes the flag down without a save.
  pass(13.4f);
  CHECK(gReportsSent == 6);
  CHECK(textOf(kState) == stateText(sixth, 6, false, true));
  CHECK(!gSolarOnlySunsetActive);
  pass(13.4f);
  CHECK(savesTaken() == saves + 1);
  // So the file says "sunset" all day. A start in daylight (a cloud took the panel's power)
  // loads that, and its first pass takes the flag down again: one save, the boot count's, and
  // no sunset is reported.
  gClock += 1800.0;
  powerUp();
  CHECK(gSolarOnlySunsetActive && gSolarOnlyBootCount == 7);
  pass(13.1f);
  CHECK(!gSolarOnlySunsetActive);
  CHECK(textOf(kState) == stateText(sixth, 7, false, true));
  CHECK(savesTaken() == saves + 2);
  CHECK(gReportsSent == 6 && notesOfType("solar_sunset") == 5);

  // The report cannot go on the first pass, because the client has not got the time yet. The
  // sunset check of that pass takes the flag down before the report is saved, the report's save
  // writes it as down, and at dusk the flag is news again: three saves a day, every day.
  newBoard("days-late-clock");
  gConfig.solarOnlyConfig.enabled = true;
  gConfig.vinMonitor.enabled = true;
  for (int day = 0; day < 4; ++day) {
    const double dawn = kDawn + day * kDay;
    CHECK(sunnyDay(dawn, 0, true) == 3);
    CHECK(gReportsSent == day + 1);
    CHECK(notesOfType("solar_sunset") == day + 1);
    // The report went on the third pass, two minutes after the start.
    CHECK(textOf(kState) == stateText(dawn + 120.0, (unsigned long)(day + 1), false, true));
  }

  // The same where the client has the time and the sensors do not have their voltage yet: Vin
  // is above the sunset voltage (10.0 V) and below the sensor gate's (11.0 V).
  newBoard("days-gate");
  gConfig.solarOnlyConfig.enabled = true;
  gConfig.vinMonitor.enabled = true;
  CHECK(sunnyDay(kDawn, 0, false) == 3);
  gClock = kDawn + kDay;
  powerUp();
  CHECK(gSolarOnlySunsetActive);
  const int atStart = savesTaken();
  pass(10.5f);
  CHECK(gReportsSent == 1 && !gSolarOnlySunsetActive && savesTaken() == atStart);
  pass(13.4f);
  CHECK(gReportsSent == 2);
  CHECK(textOf(kState) == stateText(kDawn + kDay + 60.0, 2, false, false));
  CHECK(savesTaken() == atStart + 1);
  pass(9.9f);  // dusk
  CHECK(gSolarOnlySunsetActive);
  CHECK(textOf(kState) == stateText(kDawn + kDay + 60.0, 2, false, true));
  CHECK(savesTaken() == atStart + 2);

  // A day of passing clouds: three more starts, each one save, and still one daily report.
  // (With the file stuck at its first save, every one of these starts sent a daily report.)
  newBoard("clouds");
  gConfig.solarOnlyConfig.enabled = true;
  gConfig.vinMonitor.enabled = true;
  CHECK(sunnyDay(kDawn, 0, false) == 3);
  CHECK(sunnyDay(kDawn + kDay, 3, false) == 5);
  CHECK(gReportsSent == 2);
  CHECK(gSolarOnlyBootCount == 5);
  CHECK(notesOfType("solar_sunset") == 2);
  CHECK(textOf(kState) == stateText(kDawn + kDay, 5, false, true));
  // And where every start has to wait for the time: the report's save, the three starts' and
  // the sunset's.
  newBoard("clouds-late-clock");
  gConfig.solarOnlyConfig.enabled = true;
  gConfig.vinMonitor.enabled = true;
  CHECK(sunnyDay(kDawn, 0, true) == 3);
  CHECK(sunnyDay(kDawn + kDay, 3, true) == 6);
  CHECK(gReportsSent == 2);
  CHECK(gSolarOnlyBootCount == 5);
  CHECK(notesOfType("solar_sunset") == 2);
  CHECK(textOf(kState) == stateText(kDawn + kDay + 120.0, 5, false, true));

  // Without a divider on Vin there is no sunset protocol: the start and the report, two saves,
  // whenever the report goes.
  newBoard("no-divider");
  gConfig.solarOnlyConfig.enabled = true;
  gConfig.vinMonitor.enabled = false;
  CHECK(sunnyDay(kDawn, 0, false) == 2);
  CHECK(sunnyDay(kDawn + kDay, 0, false) == 2);
  CHECK(sunnyDay(kDawn + 2.0 * kDay, 0, true) == 2);
  CHECK(gReportsSent == 3 && gNotes.empty());
  CHECK(textOf(kState) == stateText(kDawn + 2.0 * kDay + 120.0, 3, false, false));
}

// What loop() leaves out of a pass: the daily report while the client is in CRITICAL_HIBERNATE,
// and both the report and the sunset check until the start's debounce is over.
static void testWhatAPassLeavesOut() {
  newBoard("left-out");
  gConfig.solarOnlyConfig.enabled = true;
  gConfig.vinMonitor.enabled = true;
  gClock = kDawn;
  powerUp();
  CHECK(textOf(kState) == stateText(0, 1, false, false));

  // CRITICAL_HIBERNATE: the report is due and is not sent. The sunset check runs all the same.
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  pass(13.4f);
  CHECK(liftedReportDueBlock() && gReportsSent == 0);
  CHECK(gNextDailyReportEpoch == 0.0);
  pass(9.9f);
  CHECK(gSolarOnlySunsetActive && gReportsSent == 0);
  CHECK(textOf(kState) == stateText(0, 1, false, true));
  // Out of it again, the report goes on the next pass.
  gPowerState = POWER_STATE_ECO;
  pass(13.4f);
  CHECK(gReportsSent == 1 && !gSolarOnlySunsetActive);
  CHECK(textOf(kState) == stateText(kDawn + 120.0, 1, false, true));

  // The debounce is not over (setup() ends it before loop() runs, so this is the sketch's own
  // caution): neither the report nor the sunset check.
  gClock = kDawn + kDay;
  powerUp();
  gSolarOnlyStartupComplete = false;
  const int saves = savesTaken();
  pass(13.4f);
  // The flag that the start loaded is still up, and no Vin has been looked at.
  CHECK(gSolarOnlySunsetActive && gSolarOnlyLastVin == 0.0f);
  pass(9.9f);
  pass(9.8f);
  CHECK(gReportsSent == 1 && gSolarOnlySunsetActive && savesTaken() == saves);
  CHECK(gSolarOnlyLastVin == 0.0f);
  gSolarOnlyStartupComplete = true;
  pass(13.4f);
  CHECK(gReportsSent == 2 && !gSolarOnlySunsetActive && savesTaken() == saves + 1);

  // A client on a battery has no sunset protocol, whatever its Vin does.
  newBoard("left-out-battery");
  gConfig.vinMonitor.enabled = true;
  gClock = kDawn;
  powerUp();
  board::clearCounts();
  pass(13.4f);
  pass(9.9f);
  pass(9.8f);
  pass(9.7f);
  pass(9.6f);
  CHECK(!gSolarOnlySunsetActive && gSolarOnlyLastVin == 0.0f);
  CHECK(gNotes.empty() && gHubSyncs == 0 && gReportsSent == 0);
  CHECK(board::counts[board::kCfg].calls() == 0);
}

// The scheduled report time, which the solar-only rule honours beside its own twenty hours. The
// lines that set it are the sketch's: after a report, the next one is a day on.
static void testTheScheduledTime() {
  newBoard("schedule");
  gConfig.solarOnlyConfig.enabled = true;
  gConfig.reportHour = 12;  // 12:00 UTC, five hours after this test's dawn
  gConfig.reportMinute = 30;
  const double scheduled = kDawn + 5.5 * 3600.0;
  // The last report went ten hours before this start: the twenty hours' rule asks for none
  // until well after the scheduled time.
  put(kState, stateText(kDawn - 10.0 * 3600.0, 3, false, false));
  gClock = kDawn;
  powerUp();
  CHECK(!reportIfDue());
  CHECK(gNextDailyReportEpoch == scheduled);
  gClock = scheduled - 60.0;
  CHECK(!reportIfDue());
  // At its time it goes, once, and the next is a day on.
  gClock = scheduled;
  CHECK(reportIfDue());
  CHECK(gNextDailyReportEpoch == scheduled + kDay);
  CHECK(textOf(kState) == stateText(scheduled, 4, false, false));
  gClock = scheduled + 60.0;
  CHECK(!reportIfDue());
  CHECK(gReportsSent == 1 && savesTaken() == 2);

  // A client that has not got the time has no scheduled time either, and sets one when it has.
  newBoard("schedule-no-clock");
  gConfig.solarOnlyConfig.enabled = true;
  gClock = kDawn;
  gClockKnown = false;
  powerUp();
  CHECK(!reportIfDue());
  CHECK(gNextDailyReportEpoch == 0.0);
  gClockKnown = true;
  CHECK(reportIfDue());
  // 05:00 UTC, the default: the next one is twenty-two hours after this test's dawn.
  CHECK(gNextDailyReportEpoch == kDawn + 22.0 * 3600.0);

  // A client on a battery reports at its scheduled time. loop() notes the time of the report
  // there too, and writes no solar state for it.
  newBoard("schedule-battery");
  gConfig.reportHour = 12;
  gConfig.reportMinute = 30;
  gClock = kDawn;
  powerUp();
  board::clearCounts();
  CHECK(!reportIfDue());
  CHECK(gNextDailyReportEpoch == scheduled);
  gClock = scheduled;
  CHECK(reportIfDue());
  CHECK(gSolarOnlyLastReportEpoch == scheduled);
  CHECK(gNextDailyReportEpoch == scheduled + kDay);
  CHECK(!reportIfDue());
  CHECK(board::counts[board::kCfg].calls() == 0);
  CHECK(!exists(kState));
}

// A restart inside the sunset's confirmation time finds the flag and goes on from it: the
// sunset is confirmed, and reported once.
static void testARestartAtSunset() {
  newBoard("sunset-restart");
  gConfig.solarOnlyConfig.enabled = true;
  gConfig.vinMonitor.enabled = true;
  gReportsSent = 0;
  gClock = kDawn;
  powerUp();
  pass(13.4f);
  gClock = kDawn + 11.0 * 3600.0;
  pass(9.9f);  // below the sunset voltage and falling: the protocol begins, and is saved
  CHECK(gSolarOnlySunsetActive);
  CHECK(textOf(kState) == stateText(kDawn, 1, false, true));
  CHECK(notesOfType("solar_sunset") == 0);

  gDebounceMs = 300000UL;  // at dusk the start's debounce gives up after its five minutes
  powerUp();
  CHECK(gSolarOnlySunsetActive && gSolarOnlyBootCount == 2);
  pass(9.6f);  // the first pass has no earlier Vin to compare with
  CHECK(notesOfType("solar_sunset") == 0);
  pass(9.5f);
  CHECK(notesOfType("solar_sunset") == 1);
  pass(9.4f);
  pass(9.3f);
  CHECK(notesOfType("solar_sunset") == 1);
  CHECK(textOf(kState) == stateText(kDawn, 2, false, true));
  CHECK(gReportsSent == 1);
}

// The stored report time and a clock that was, or is, wrong.
static void testAStoredTimeAheadOfTheClock() {
  newBoard("clock");
  gConfig.solarOnlyConfig.enabled = true;
  gReportsSent = 0;

  // An hour ahead (the clock stepped back): believed. No second report.
  put(kState, stateText(kDawn + 3600.0, 4, false, false));
  gClock = kDawn;
  powerUp();
  CHECK(!reportIfDue());
  CHECK(gReportsSent == 0);

  // Three days ahead: not believed. The report goes, and the file has the clock's time again.
  put(kState, stateText(kDawn + 3.0 * kDay, 4, false, false));
  powerUp();
  CHECK(reportIfDue());
  CHECK(gReportsSent == 1);
  CHECK(textOf(kState) == stateText(kDawn, 5, false, false));
  CHECK(!reportIfDue());

  // The clock is not set: the rule waits, as it always did.
  gClock = 0.0;
  powerUp();
  CHECK(!reportIfDue());
}

int main(int argc, char **argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: %s <folder>\n", argv[0]);
    return 2;
  }
  board::root = argv[1];
  if (mkdir(board::root.c_str(), 0755) != 0 && errno != EEXIST) {
    perror(board::root.c_str());
    return 2;
  }

  testEverySaveTakesTheFilesPlace();
  testWhyTheFileMoved();
  testTheOldFilesAreLeftAlone();
  testOnlyAChangedStateIsWritten();
  testAStartWithoutAUsableFile();
  testWithoutStorage();
  testWithoutMemory();
  testTheFallbackKeepsItsFlag();
  testTheFallbackAndTheStoredState();
  testSwitchedOnWhileRunning();
  testAStateLeftInItsTmp();
  testTheLookBeforeTheOpen();
  testDaysOfASolarOnlyClient();
  testWhatAPassLeavesOut();
  testTheScheduledTime();
  testARestartAtSunset();
  testAStoredTimeAheadOfTheClock();

  printf("solar_state_sketch: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
