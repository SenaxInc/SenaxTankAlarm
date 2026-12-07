// Host tests for what the client and the server do with their saved configuration at a start, and
// for the rule that follows from it. See README.md.
//
// A start that finds no configuration saves the defaults. A start whose configuration is there
// and could not be read (the file does not open, its read stops short, it does not parse) must
// not: the defaults would be written over a configuration that is still on the flash. It tries the
// load again, then runs on the defaults without saving them, and says so.
//
// The code under test is the sketches' own text: ../tools/lift_from_sketch.py copies it, by name,
// into the build folder. From the client sketch: ensureConfigLoaded() and persistConfigIfDirty(),
// the one place that saves the client's configuration. From the server sketch:
// ensureConfigLoaded(), saveConfig(), through which everything but the settings page saves the
// server's configuration, and saveConfigOverUnread(), which is the settings page's. What these
// call is faked here: the loaders answer as the test tells them, and the writers count their
// calls. The two sketches use the same names, so each side has a namespace of its own.

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

#include "Arduino.h"  // the suite's stub: F(), a Serial that keeps what is printed, delay()

#define FILESYSTEM_AVAILABLE

static int failures = 0, checks = 0;
#define CHECK(cond)                                                              \
  do {                                                                           \
    ++checks;                                                                    \
    if (!(cond)) {                                                               \
      ++failures;                                                                \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);  \
    }                                                                            \
  } while (0)

static bool printed(const std::string &what) {
  return Serial.printed.find(what) != std::string::npos;
}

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

// What a load answers: a configuration, none (nothing was ever saved), or one that is there and
// could not be read.
enum Load { LOADED, NONE, UNREAD };
// What is in memory, or in the file.
enum { NOTHING = 0, DEFAULTS = 1, SAVED = 2, FROM_SERVER = 3 };

// ---------------------------------------------------------------------------------------------
// The client
// ---------------------------------------------------------------------------------------------
namespace client {

struct ClientConfig {
  int what;
};
static ClientConfig gConfig;

static bool storageAvailable = true;
static bool isStorageAvailable() { return storageAvailable; }

static int defaultsMade = 0;
static void createDefaultConfig(ClientConfig &cfg) {
  cfg.what = DEFAULTS;
  ++defaultsMade;
}

static std::vector<Load> loads;  // what each load answers; the last one answers every later load
static int loadCalls = 0;
static std::vector<size_t> waitsBeforeLoad;  // how many waits had been made when each load was asked for
static bool loadConfigFromFlash(ClientConfig &cfg, bool *unread) {
  const size_t n = (size_t)loadCalls < loads.size() ? (size_t)loadCalls : loads.size() - 1;
  const Load answer = loads[n];
  ++loadCalls;
  waitsBeforeLoad.push_back(hostDelays.size());
  *unread = (answer == UNREAD);
  if (answer != LOADED) {
    return false;
  }
  cfg.what = SAVED;
  return true;
}

static std::vector<std::string> logLines;
static void addSerialLog(const char *message) { logLines.push_back(message); }

static bool saveWorks = true;
static int saves = 0;      // calls of saveConfigToFlash()
static int inTheFile = 0;  // what the last save that worked wrote
static bool saveConfigToFlash(const ClientConfig &cfg) {
  ++saves;
  if (!saveWorks) {
    return false;
  }
  inTheFile = cfg.what;
  return true;
}

// The answer the server waits for after it sent a configuration.
static bool gPendingConfigAck = false;
static bool gPendingConfigAckSuccess = false;
static char gPendingConfigAckMessage[64] = "";
static int ackSends = 0;
static void attemptPendingConfigAckSend() { ++ackSends; }

#define strlcpy hostStrlcpy
#include <client_start_lifted.inc>  // made by lift_from_sketch.py, in the build folder
#undef strlcpy

static const int kAttempts = CONFIG_LOAD_ATTEMPTS;
static const unsigned long kRetryMs = CONFIG_LOAD_RETRY_MS;

// A start: the client's memory is new.
static void start(std::initializer_list<Load> answers) {
  gConfig.what = NOTHING;
  gConfigDirty = false;
  gConfigUnread = false;
  gPendingConfigAck = false;
  gPendingConfigAckSuccess = false;
  gPendingConfigAckMessage[0] = '\0';
  defaultsMade = 0;
  loads = answers;
  loadCalls = 0;
  waitsBeforeLoad.clear();
  logLines.clear();
  saves = 0;
  inTheFile = NOTHING;
  ackSends = 0;
  hostDelays.clear();
  Serial.printed.clear();
  ensureConfigLoaded();
}

static void test() {
  CHECK(kAttempts == 3 && kRetryMs == 100);
  // As the sketch starts, no configuration is unread and no save is owed.
  CHECK(!gConfigUnread && !gConfigDirty);
  storageAvailable = true;
  saveWorks = true;

  // The saved configuration loads: it runs, and nothing is written, waited for or said.
  start({LOADED});
  CHECK(gConfig.what == SAVED && loadCalls == 1 && defaultsMade == 0 && saves == 0);
  CHECK(!gConfigUnread && !gConfigDirty && hostDelays.empty());
  CHECK(Serial.printed.empty() && logLines.empty());

  // None was ever saved (a first start): the defaults run and are saved, at once.
  start({NONE});
  CHECK(gConfig.what == DEFAULTS && loadCalls == 1 && hostDelays.empty());
  CHECK(saves == 1 && inTheFile == DEFAULTS && !gConfigDirty && !gConfigUnread);
  CHECK(printed("Default configuration written to flash") && logLines.empty());
  // ... and where that save fails, the serial log does not say that it was written. The save is
  // still owed.
  saveWorks = false;
  start({NONE});
  CHECK(saves == 1 && inTheFile == NOTHING && gConfigDirty && !gConfigUnread);
  CHECK(printed("Default configuration could not be written to flash"));
  CHECK(!printed("Default configuration written to flash"));
  saveWorks = true;

  // One is there and could not be read, at every try: it is tried CONFIG_LOAD_ATTEMPTS times,
  // CONFIG_LOAD_RETRY_MS apart. Then the defaults run and are NOT saved, and both logs say so.
  start({UNREAD});
  CHECK(loadCalls == kAttempts && hostDelays == std::vector<unsigned long>({kRetryMs, kRetryMs}));
  // ... each wait lies between two tries: none before the first try, and none after the last.
  CHECK(waitsBeforeLoad == std::vector<size_t>({0, 1, 2}));
  CHECK(gConfig.what == DEFAULTS && defaultsMade == 1);
  CHECK(saves == 0 && inTheFile == NOTHING && gConfigUnread);
  CHECK(printed("Saved configuration could not be read: running on defaults, which are not saved"));
  CHECK(!printed("Default configuration"));
  CHECK(logLines.size() == 1 && logLines[0].find("not saved") != std::string::npos);
  // ... nor are they saved later in that session, however often a save is asked for (the device
  // UID that the Notecard reports asks for one).
  for (int i = 0; i < 3; ++i) {
    gConfigDirty = true;
    persistConfigIfDirty();
  }
  CHECK(saves == 0 && gConfigDirty && gConfigUnread);
  // ... until the server sends a configuration: that one is what runs then, and it is saved
  // (applyConfigUpdate() lowers the one flag and raises the other).
  gConfig.what = FROM_SERVER;
  gConfigUnread = false;
  gConfigDirty = true;
  persistConfigIfDirty();
  CHECK(saves == 1 && inTheFile == FROM_SERVER && !gConfigDirty);

  // It could not be read at first, and loads at a later try: it runs, as if it had loaded at once.
  start({UNREAD, LOADED});
  CHECK(gConfig.what == SAVED && loadCalls == 2 && hostDelays.size() == 1);
  CHECK(defaultsMade == 0 && saves == 0 && !gConfigUnread && !gConfigDirty);
  CHECK(Serial.printed.empty() && logLines.empty());
  start({UNREAD, UNREAD, LOADED});
  CHECK(gConfig.what == SAVED && loadCalls == 3 && hostDelays.size() == 2);
  CHECK(defaultsMade == 0 && saves == 0 && !gConfigUnread);

  // It could not be read at first, and a later try finds none: that is not believed (after a read
  // that failed the file system may not find what is there). The defaults are not saved.
  start({UNREAD, NONE});
  CHECK(loadCalls == 2 && gConfig.what == DEFAULTS && saves == 0 && gConfigUnread);
  CHECK(printed("could not be read") && !printed("Default configuration"));
  start({UNREAD, UNREAD, NONE});
  CHECK(loadCalls == 3 && gConfig.what == DEFAULTS && saves == 0 && gConfigUnread);

  // No file system at all: the defaults run in memory, and nothing is loaded, saved or held back.
  storageAvailable = false;
  start({LOADED});
  CHECK(gConfig.what == DEFAULTS && loadCalls == 0 && saves == 0 && !gConfigUnread);
  CHECK(printed("filesystem unavailable"));
  gConfigDirty = true;
  persistConfigIfDirty();
  CHECK(saves == 0 && gConfigDirty);
  storageAvailable = true;

  // persistConfigIfDirty() apart from the start. Nothing to save: nothing is saved.
  start({LOADED});
  persistConfigIfDirty();
  CHECK(saves == 0);
  // A change is saved once,
  gConfigDirty = true;
  persistConfigIfDirty();
  persistConfigIfDirty();
  CHECK(saves == 1 && inTheFile == SAVED && !gConfigDirty);
  // ... and a save that fails is still owed.
  saveWorks = false;
  gConfigDirty = true;
  persistConfigIfDirty();
  CHECK(saves == 2 && gConfigDirty);
  saveWorks = true;
  persistConfigIfDirty();
  CHECK(saves == 3 && !gConfigDirty);

  // The answer to a configuration from the server goes out when its save has been tried, and
  // tells how the save went.
  gPendingConfigAck = true;
  gConfigDirty = true;
  persistConfigIfDirty();
  CHECK(ackSends == 1 && gPendingConfigAckSuccess);
  CHECK(std::string(gPendingConfigAckMessage) == "Config applied and persisted");
  saveWorks = false;
  gConfigDirty = true;
  persistConfigIfDirty();
  CHECK(ackSends == 2 && !gPendingConfigAckSuccess);
  CHECK(std::string(gPendingConfigAckMessage) == "Flash persistence failed");
  saveWorks = true;
}

}  // namespace client

// Each sketch has its own figures for the tries.
#undef CONFIG_LOAD_ATTEMPTS
#undef CONFIG_LOAD_RETRY_MS

// ---------------------------------------------------------------------------------------------
// The server
// ---------------------------------------------------------------------------------------------
namespace server {

struct ServerConfig {
  int what;
};
static ServerConfig gConfig;

static int defaultsMade = 0;
static void createDefaultConfig(ServerConfig &cfg) {
  cfg.what = DEFAULTS;
  ++defaultsMade;
}

static std::vector<Load> loads;  // what each load answers; the last one answers every later load
static int loadCalls = 0;
static std::vector<size_t> waitsBeforeLoad;  // for each load: the waits that had been made when it was called
static bool loadConfig(ServerConfig &cfg, bool *unread) {
  const size_t n = (size_t)loadCalls < loads.size() ? (size_t)loadCalls : loads.size() - 1;
  const Load answer = loads[n];
  ++loadCalls;
  waitsBeforeLoad.push_back(hostDelays.size());
  *unread = (answer == UNREAD);
  if (answer != LOADED) {
    return false;
  }
  cfg.what = SAVED;
  return true;
}

static std::vector<std::string> logLines;  // "level/source: message"
static void addServerSerialLog(const char *message, const char *level, const char *source) {
  logLines.push_back(std::string(level) + "/" + source + ": " + message);
}

static bool writeWorks = true;
static int writes = 0;     // calls of writeConfigFile()
static int inTheFile = 0;  // what the last write that worked wrote
static bool writeConfigFile(const ServerConfig &cfg) {
  ++writes;
  if (!writeWorks) {
    return false;
  }
  inTheFile = cfg.what;
  return true;
}

static int snapshotLoads = 0;
static void loadClientConfigSnapshots() { ++snapshotLoads; }

#include <server_start_lifted.inc>  // made by lift_from_sketch.py, in the build folder

static const int kAttempts = CONFIG_LOAD_ATTEMPTS;
static const unsigned long kRetryMs = CONFIG_LOAD_RETRY_MS;

// ensureConfigLoaded() once more in the same session, as after a restore from the backup.
static void loadAgain(std::initializer_list<Load> answers) {
  defaultsMade = 0;
  loads = answers;
  loadCalls = 0;
  waitsBeforeLoad.clear();
  logLines.clear();
  writes = 0;
  snapshotLoads = 0;
  hostDelays.clear();
  Serial.printed.clear();
  ensureConfigLoaded();
}

// A start: the server's memory is new.
static void start(std::initializer_list<Load> answers) {
  gConfig.what = NOTHING;
  gConfigDirty = false;
  gConfigUnread = false;
  gPaused = false;
  inTheFile = NOTHING;
  loadAgain(answers);
}

static void test() {
  CHECK(kAttempts == 3 && kRetryMs == 100);
  // As the sketch starts, no configuration is unread, no save is owed and the server is not
  // paused. (ensureConfigLoaded() leaves the last two as they are when the configuration loads.)
  CHECK(!gConfigUnread && !gConfigDirty && !gPaused);
  writeWorks = true;

  // The saved configuration loads: it runs, the server is not paused, and nothing is written,
  // waited for or said.
  start({LOADED});
  CHECK(gConfig.what == SAVED && loadCalls == 1 && defaultsMade == 0 && writes == 0);
  CHECK(!gConfigUnread && !gPaused && hostDelays.empty() && snapshotLoads == 1);
  CHECK(Serial.printed.empty() && logLines.empty());

  // None was ever saved (a first start): the defaults run and are saved, and the server waits,
  // paused, to be set up.
  start({NONE});
  CHECK(gConfig.what == DEFAULTS && loadCalls == 1 && hostDelays.empty());
  CHECK(writes == 1 && inTheFile == DEFAULTS && !gConfigUnread && gPaused && snapshotLoads == 1);
  CHECK(printed("Default server configuration created") && logLines.empty());

  // One is there and could not be read, at every try: it is tried CONFIG_LOAD_ATTEMPTS times,
  // CONFIG_LOAD_RETRY_MS apart. Then the defaults run and are NOT saved, and both logs say so.
  // The server is paused: under the defaults it would take the clients' notes for another fleet.
  start({UNREAD});
  CHECK(loadCalls == kAttempts && hostDelays == std::vector<unsigned long>({kRetryMs, kRetryMs}));
  // Each wait comes before the try it is for: none before the first try, and none after the last.
  CHECK(waitsBeforeLoad == std::vector<size_t>({0, 1, 2}));
  CHECK(gConfig.what == DEFAULTS && defaultsMade == 1);
  CHECK(writes == 0 && inTheFile == NOTHING && gConfigUnread && gPaused && snapshotLoads == 1);
  CHECK(printed("Saved server configuration could not be read: running on defaults, which are not saved"));
  CHECK(!printed("Default server configuration created"));
  CHECK(logLines.size() == 1 &&
        logLines[0] == "error/config: Saved settings could not be read: on defaults, not saved");
  // ... nor does anything save them later, or what is changed in them (a PIN, the time of the
  // daily report): saveConfig() writes nothing, and says that it did not save.
  for (int i = 0; i < 3; ++i) {
    CHECK(!saveConfig(gConfig));
  }
  CHECK(writes == 0 && inTheFile == NOTHING && gConfigUnread);
  // ... until someone saves the server's settings. A save of them that fails changes nothing;
  writeWorks = false;
  CHECK(!saveConfigOverUnread(gConfig));
  CHECK(writes == 1 && inTheFile == NOTHING && gConfigUnread);
  CHECK(!saveConfig(gConfig) && writes == 1);
  // ... one that works puts them in the unread configuration's place, and from then on what is
  // in memory is saved again.
  writeWorks = true;
  gConfig.what = FROM_SERVER;
  CHECK(saveConfigOverUnread(gConfig));
  CHECK(writes == 2 && inTheFile == FROM_SERVER && !gConfigUnread);
  CHECK(saveConfig(gConfig) && writes == 3);

  // It could not be read at first, and loads at a later try: it runs, as if it had loaded at once.
  start({UNREAD, LOADED});
  CHECK(gConfig.what == SAVED && loadCalls == 2 && hostDelays.size() == 1);
  CHECK(defaultsMade == 0 && writes == 0 && !gConfigUnread && !gPaused);
  CHECK(Serial.printed.empty() && logLines.empty());
  start({UNREAD, UNREAD, LOADED});
  CHECK(gConfig.what == SAVED && loadCalls == 3 && hostDelays.size() == 2);
  CHECK(defaultsMade == 0 && writes == 0 && !gConfigUnread && !gPaused);

  // It could not be read at first, and a later try finds none: that is not believed (after a read
  // that failed the file system may not find what is there). The defaults are not saved.
  start({UNREAD, NONE});
  CHECK(loadCalls == 2 && gConfig.what == DEFAULTS && writes == 0 && gConfigUnread && gPaused);
  CHECK(printed("could not be read") && !printed("Default server configuration created"));
  start({UNREAD, UNREAD, NONE});
  CHECK(loadCalls == 3 && gConfig.what == DEFAULTS && writes == 0 && gConfigUnread);

  // A save that was owed when the configuration turned out to be unread is not made: what would
  // be saved now is the defaults.
  start({LOADED});
  gConfigDirty = true;
  loadAgain({UNREAD});
  CHECK(gConfigUnread && !gConfigDirty && writes == 0);

  // The load after a restore from the backup decides anew, both ways.
  loadAgain({LOADED});
  CHECK(!gConfigUnread && gConfig.what == SAVED && writes == 0);
  CHECK(saveConfig(gConfig) && writes == 1);
  // ... but it does not lift the pause that the defaults brought: only a person does that.
  CHECK(gPaused);
  loadAgain({UNREAD});
  CHECK(gConfigUnread && gConfig.what == DEFAULTS && writes == 0);
  // ... and a later load whose first look finds none saved is believed (it follows no read that
  // failed in the same load): the flag comes down, and the defaults are saved.
  loadAgain({NONE});
  CHECK(!gConfigUnread && gConfig.what == DEFAULTS && writes == 1 && inTheFile == DEFAULTS && gPaused);

  // A save that was owed is dropped in that one case only, where the configuration turned out to
  // be unread. It stays owed over a load that works (loadConfig() asks for one itself, when it has
  // filled in what an older file lacked), and over one that finds none saved.
  start({LOADED});
  gConfigDirty = true;
  loadAgain({LOADED});
  CHECK(gConfigDirty && writes == 0);
  loadAgain({NONE});
  CHECK(gConfigDirty && writes == 1 && inTheFile == DEFAULTS && gPaused);

  // saveConfig() and saveConfigOverUnread() where nothing is unread: both write, and both hand
  // on what the write said.
  start({LOADED});
  CHECK(saveConfig(gConfig) && writes == 1 && inTheFile == SAVED);
  CHECK(saveConfigOverUnread(gConfig) && writes == 2 && !gConfigUnread);
  writeWorks = false;
  CHECK(!saveConfig(gConfig) && writes == 3);
  CHECK(!saveConfigOverUnread(gConfig) && writes == 4 && !gConfigUnread);
  writeWorks = true;
}

}  // namespace server

int main() {
  client::test();
  server::test();
  if (failures) {
    fprintf(stderr, "config_start: %d of %d checks failed\n", failures, checks);
    return 1;
  }
  printf("config_start: all %d checks passed\n", checks);
  return 0;
}
