// Host tests for the client's config file: saveConfigToFlash() and loadConfigFromFlash() of
// TankAlarm-112025-Client-BluesOpta.ino, with the functions that make a config.
//
// The save wrote the config's text from a buffer of 4096 bytes and checked only that the text
// was not empty. The text of three monitors or more is longer than that: its file was cut off
// at 4096 bytes, the save counted as done ("Config applied and persisted" went to the server),
// and the next start could not read the file and wrote the defaults over it. The save now
// writes the whole text or nothing, and a start loads every text the save can write. These
// tests hold the two together: a config of one monitor to MAX_MONITORS, as the firmware's
// defaults, as a site sets it up and with every text and number at its longest, is saved
// whole, loaded by a start, and the same after it.
//
// And a monitor's entry in a configuration from the server: resetMonitorForUpdate() and
// parseMonitorFromJson() together. The configuration page leaves a key out when its setting is
// switched off, and a setting left out must not stay in force.
//
// The code under test is not copied into this file. lift_config_code.py lifts it out of the
// sketch when the suite is built, and the writer is TankAlarm_Platform.h's own. A folder of
// this PC stands for the client's /cfg.
//
//   client_config_test <folder>     writes its files into <folder>, which it makes

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <memory>
#include <string>

#include <ArduinoJson.h>

#include "Arduino.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                     \
  do {                                                                  \
    ++checks;                                                           \
    if (!(cond)) {                                                      \
      ++failures;                                                       \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
    }                                                                   \
  } while (0)

// As CHECK, and names the config the check was made with.
#define CHECK_FOR(what, cond)                                           \
  do {                                                                  \
    ++checks;                                                           \
    if (!(cond)) {                                                      \
      ++failures;                                                       \
      printf("FAIL %s:%d: %s: %s\n", __FILE__, __LINE__, (what), #cond); \
    }                                                                   \
  } while (0)

// ---------------------------------------------------------------------------------------------
// The client's flash: /cfg is a folder of this PC, and a write to it can be made to fail
// ---------------------------------------------------------------------------------------------
namespace flash {

std::string folder;
bool writesFail = false;  // every fopen() that writes fails with EIO
int writes = 0;           // fopen()s that write, whether they fail or not

std::string hostPath(const char *path) {
  if (strncmp(path, "/cfg/", 5) != 0) {
    printf("FAIL a path outside /cfg: %s\n", path);
    ++failures;
    return folder + "/outside_cfg";
  }
  return folder + "/" + (path + 5);
}

}  // namespace flash

static FILE *test_fopen(const char *path, const char *mode) {
  if (strchr(mode, 'w') != nullptr || strchr(mode, 'a') != nullptr) {
    ++flash::writes;
    if (flash::writesFail) {
      errno = EIO;
      return nullptr;
    }
  }
  return fopen(flash::hostPath(path).c_str(), mode);
}

static int test_rename(const char *from, const char *to) {
  return rename(flash::hostPath(from).c_str(), flash::hostPath(to).c_str());
}

static int test_remove(const char *path) {
  return remove(flash::hostPath(path).c_str());
}

// The header does not call stat() at present. Should it come to, the call must reach this
// folder as the others do.
__attribute__((unused)) static int test_stat(const char *path, struct stat *st) {
  return stat(flash::hostPath(path).c_str(), st);
}

// ---------------------------------------------------------------------------------------------
// Memory that runs out: the malloc() of the code under test, and the memory of its documents
// ---------------------------------------------------------------------------------------------
namespace heap {

long left = -1;  // malloc()s that still work; -1: every one does

void *take(size_t size) {
  if (left == 0) {
    return nullptr;
  }
  if (left > 0) {
    --left;
  }
  return malloc(size);
}

}  // namespace heap

// A document of the code under test takes its memory from here. Once `left` allocations are
// used up, every further one fails; making a block smaller always works, as with newlib.
struct DocumentMemory : ArduinoJson::Allocator {
  long left = -1;  // allocations that still work; -1: every one does
  long failed = 0;

  bool take() {
    if (left == 0) {
      ++failed;
      return false;
    }
    if (left > 0) {
      --left;
    }
    return true;
  }
  void *allocate(size_t size) override { return take() ? malloc(size) : nullptr; }
  void deallocate(void *block) override { free(block); }
  void *reallocate(void *block, size_t size) override {
    // The library asks for more only when a document grows; every such call counts.
    return take() ? realloc(block, size) : nullptr;
  }
};

static DocumentMemory gDocumentMemory;

class TestJsonDocument : public ArduinoJson::JsonDocument {
 public:
  TestJsonDocument() : ArduinoJson::JsonDocument(&gDocumentMemory) {}
};

// ---------------------------------------------------------------------------------------------
// The code under test
// ---------------------------------------------------------------------------------------------
// The file calls are replaced for the header and for the lifted code only: the system headers
// and ArduinoJson are in already. "struct stat" stays as it is.
#define stat(path, st) test_stat(path, st)
#define fopen test_fopen
#define rename test_rename
#define remove test_remove
#define TANKALARM_POSIX_FILE_IO_AVAILABLE
// The header reads a file whole into memory it takes itself: that malloc() is the test's too.
#define malloc(size) heap::take(size)
#include "TankAlarm_Platform.h"
#undef malloc
#undef stat
#undef rename
#undef remove

#include "TankAlarm_Config.h"
#include "TankAlarm_Solar.h"
#include "TankAlarm_Battery.h"

// What the sketch has around its config code on an Opta. The code only asks whether the file
// system object is there.
#define ARDUINO_ARCH_MBED
#define FILESYSTEM_AVAILABLE
static int gFileSystemStandIn = 0;
static int *mbedFS = &gFileSystemStandIn;

// The longest config file the code under test saves and loads. It reads the limit from this
// variable, so that a check can put a text exactly at the limit and one byte over it. Every
// other check runs with the sketch's own figure, which the lifted code brings as
// SKETCH_CLIENT_CONFIG_MAX_BYTES.
static size_t gConfigMaxBytes = 0;
#define CLIENT_CONFIG_MAX_BYTES gConfigMaxBytes

#define JsonDocument TestJsonDocument
#define malloc(size) heap::take(size)
// The sketch is not built with these warnings, and what they find in it is not this suite's
// to change.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wtype-limits"
#ifdef __clang__  // its name for what GCC finds with -Wtype-limits
#pragma GCC diagnostic ignored "-Wtautological-constant-out-of-range-compare"
#endif
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include <client_config_lifted.inc>
#pragma GCC diagnostic pop
#undef malloc
#undef JsonDocument
#undef fopen

// Loads the saved config as a start does: true when one was loaded. Every check loads through
// here. The loader is called with the parameters it has in the sketch, so that this suite builds
// on the loader as it stands. Where it takes a second one (a bool *), it tells a start through
// it that a config is there and was not loaded, and the start then does not save the defaults
// over it: gLastUnread keeps that answer, 1 for a config there and not loaded and 0 otherwise,
// and -1 after a loader without it.
static int gLastUnread = -1;
template <typename Loader>
static auto loadWith(Loader loader, ClientConfig &cfg, int) -> decltype(loader(cfg, (bool *)nullptr)) {
  bool unread = false;
  const bool loaded = loader(cfg, &unread);
  gLastUnread = unread ? 1 : 0;
  return loaded;
}
template <typename Loader>
static auto loadWith(Loader loader, ClientConfig &cfg, long) -> decltype(loader(cfg)) {
  gLastUnread = -1;
  return loader(cfg);
}
static bool loadConfig(ClientConfig &cfg) { return loadWith(loadConfigFromFlash, cfg, 0); }

// ---------------------------------------------------------------------------------------------
// The files of the folder
// ---------------------------------------------------------------------------------------------
static const char *const kConfigFile = "client_config.json";
static const char *const kConfigTmp = "client_config.json.tmp";

static std::string inFolder(const char *name) { return flash::folder + "/" + name; }

static bool fileThere(const char *name) {
  struct stat st;
  return stat(inFolder(name).c_str(), &st) == 0;
}

static std::string fileBytes(const char *name) {
  std::string bytes;
  FILE *file = fopen(inFolder(name).c_str(), "rb");
  if (file == nullptr) {
    return bytes;
  }
  char block[4096];
  size_t got;
  while ((got = fread(block, 1, sizeof(block), file)) > 0) {
    bytes.append(block, got);
  }
  fclose(file);
  return bytes;
}

// Writes a file of the folder: true when it holds the bytes.
static bool writeFile(const char *name, const std::string &bytes) {
  FILE *file = fopen(inFolder(name).c_str(), "wb");
  if (file == nullptr) {
    return false;
  }
  const bool written = fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
  return (fclose(file) == 0) && written;
}

static void putFile(const char *name, const std::string &bytes) {
  CHECK(writeFile(name, bytes));
}

// The flash as a client has it before its first save, and nothing that fails.
static void freshClient() {
  remove(inFolder(kConfigFile).c_str());
  remove(inFolder(kConfigTmp).c_str());
  flash::writesFail = false;
  flash::writes = 0;
  heap::left = -1;
  gDocumentMemory.left = -1;
  gDocumentMemory.failed = 0;
  mbedFS = &gFileSystemStandIn;
  gConfigMaxBytes = SKETCH_CLIENT_CONFIG_MAX_BYTES;
  Serial.printed.clear();
}

static int timesPrinted(const char *text) {
  int times = 0;
  for (size_t at = Serial.printed.find(text); at != std::string::npos; at = Serial.printed.find(text, at + 1)) {
    ++times;
  }
  return times;
}

// ---------------------------------------------------------------------------------------------
// Configs
// ---------------------------------------------------------------------------------------------
#define TEXT(field, value) strlcpy(field, value, sizeof(field))
// Fills a text to its last character with quotes: each takes two bytes in the file.
#define FULL(field)                              \
  do {                                           \
    memset(field, '"', sizeof(field) - 1);       \
    field[sizeof(field) - 1] = '\0';             \
  } while (0)

// The firmware's own defaults: createDefaultConfig(), and initMonitorDefaults() for each
// further monitor.
static void defaultsConfig(ClientConfig &cfg, uint8_t monitors) {
  createDefaultConfig(cfg);
  for (uint8_t i = 1; i < monitors; ++i) {
    initMonitorDefaults(cfg.monitors[i], i);
  }
  cfg.monitorCount = monitors;
}

// A site as the server's page sets one up: 4-20 mA tanks with alarms, a relay on another
// client, unload tracking, a learned calibration, the solar charger and the battery.
static void siteConfig(ClientConfig &cfg, uint8_t monitors) {
  createDefaultConfig(cfg);
  TEXT(cfg.siteName, "North Yard Tank Farm");
  TEXT(cfg.deviceUid, "dev:860322068056545");
  TEXT(cfg.deviceLabel, "North Yard Client");
  TEXT(cfg.productUid, "com.example.fleet:tankalarm");
  TEXT(cfg.dailyEmail, "operations@example.com");
  cfg.sampleSeconds = 1800;
  cfg.reportHour = 6;
  cfg.reportMinute = 30;
  cfg.solarPowered = true;
  cfg.solarCharger.enabled = true;
  cfg.solarCharger.pollIntervalSec = 300;
  cfg.solarCharger.alertOnCommFailure = true;
  initBatteryConfig(&cfg.batteryMonitor, BATTERY_TYPE_LIFEPO4, 12);
  cfg.powerEcoEnterV = 12.5f;
  cfg.powerEcoExitV = 12.75f;
  cfg.healthCheckBaseIntervalMs = 600000;
  cfg.configEpoch = 1796515200;
  cfg.monitorCount = monitors;
  for (uint8_t i = 0; i < monitors; ++i) {
    MonitorConfig &mon = cfg.monitors[i];
    initMonitorDefaults(mon, i);
    snprintf(mon.name, sizeof(mon.name), "North Tank %u", (unsigned)(i + 1));
    TEXT(mon.contents, "Diesel");
    mon.userNumber = (uint8_t)(10 + i);
    mon.sensorInterface = SENSOR_CURRENT_LOOP;
    mon.primaryPin = i;
    mon.currentLoopChannel = i;
    mon.alarmsEnabled = true;
    mon.highAlarmThreshold = 110.5f + i;
    mon.lowAlarmThreshold = 18.25f;
    mon.enableAlarmSms = true;
    mon.reportThreshold = 2.5f;
    TEXT(mon.relayTargetClient, "dev:860322068056529");
    mon.relayMask = 0x03;
    mon.relayTrigger = RELAY_TRIGGER_HIGH;
    mon.relayMode = RELAY_MODE_UNTIL_CLEAR;
    mon.relayMomentarySeconds[0] = 600;
    mon.relayMomentarySeconds[1] = 900;
    mon.sensorMountHeight = 1.5f;
    mon.sensorRangeMax = 15.0f;
    mon.fluidType = FLUID_DIESEL;
    mon.hasLearnedCalibration = true;
    mon.calSlope = 6.5f;
    mon.calOffset = -26.25f;
    mon.calTempCoef = 0.125f;
    mon.calTempF = 68.5f;
    mon.calVersion = 1796515000u + i;
    mon.trackUnloads = true;
    mon.unloadDropPercent = 60.0f;
    mon.unloadAlarmSms = true;
  }
}

// Every text filled to its last character, every number the longest its field holds and a
// start keeps, every key that is written only when set, and "false" for "true".
static void longestConfig(ClientConfig &cfg, uint8_t monitors) {
  const float longest = -1.234568e-30f;   // 13 characters in the file
  const float positive = 1.234568e-30f;   // 12, for a field that takes none below zero
  createDefaultConfig(cfg);
  FULL(cfg.siteName);
  FULL(cfg.deviceUid);
  FULL(cfg.deviceLabel);
  FULL(cfg.clientFleet);
  FULL(cfg.serverFleet);
  FULL(cfg.productUid);
  FULL(cfg.dailyEmail);
  cfg.sampleSeconds = 65535;
  cfg.reportHour = 255;
  cfg.reportMinute = 255;
  cfg.clearButtonPin = -128;
  cfg.clearButtonActiveHigh = false;
  cfg.solarPowered = false;
  cfg.currentLoopI2cAddress = 255;
  cfg.solarCharger.enabled = false;
  cfg.solarCharger.modbusSlaveId = 247;
  cfg.solarCharger.modbusBaudRate = 57600;
  cfg.solarCharger.modbusTimeoutMs = 3999;
  cfg.solarCharger.pollIntervalSec = 3599;
  cfg.solarCharger.batteryCriticalVoltage = 10.12345f;
  cfg.solarCharger.batteryLowVoltage = 11.12345f;
  cfg.solarCharger.batteryHighVoltage = 14.12345f;
  cfg.solarCharger.alertOnLowBattery = false;
  cfg.solarCharger.alertOnFault = false;
  cfg.solarCharger.alertOnCommFailure = false;
  cfg.solarCharger.includeInDailyReport = false;
  initBatteryConfig(&cfg.batteryMonitor, BATTERY_TYPE_LIFEPO4, 255);
  cfg.batteryMonitor.enabled = false;
  cfg.vinMonitor.enabled = false;
  cfg.vinMonitor.analogPin = 7;
  cfg.vinMonitor.r1Kohm = positive;
  cfg.vinMonitor.r2Kohm = positive;
  cfg.vinMonitor.pollIntervalSec = 65535;
  cfg.vinMonitor.includeInDailyReport = false;
  cfg.solarOnlyConfig.enabled = false;
  cfg.solarOnlyConfig.startupDebounceVoltage = longest;
  cfg.solarOnlyConfig.startupDebounceSec = 65535;
  cfg.solarOnlyConfig.startupWarmupSec = 65535;
  cfg.solarOnlyConfig.sensorGateVoltage = longest;
  cfg.solarOnlyConfig.sunsetVoltage = longest;
  cfg.solarOnlyConfig.sunsetConfirmSec = 65535;
  cfg.solarOnlyConfig.opportunisticReportHours = 65535;
  cfg.solarOnlyConfig.batteryFailureFallback = false;
  cfg.solarOnlyConfig.batteryFailureThreshold = 255;
  cfg.powerEcoEnterV = positive;
  cfg.powerLowEnterV = positive;
  cfg.powerCriticalEnterV = positive;
  cfg.powerEcoExitV = positive;
  cfg.powerLowExitV = positive;
  cfg.powerCriticalExitV = positive;
  cfg.healthCheckBaseIntervalMs = 2147483647;
  cfg.configEpoch = 2147483647;
  cfg.monitorCount = monitors;
  for (uint8_t i = 0; i < monitors; ++i) {
    MonitorConfig &mon = cfg.monitors[i];
    initMonitorDefaults(mon, i);
    mon.id = '"';
    FULL(mon.name);
    FULL(mon.contents);
    mon.sensorIndex = 255;
    mon.userNumber = 255;
    mon.objectType = OBJECT_TANK;
    mon.sensorInterface = SENSOR_CURRENT_LOOP;
    mon.primaryPin = -32768;
    mon.secondaryPin = -32768;
    mon.currentLoopChannel = -32768;
    mon.pulsePin = -32768;
    mon.pulsesPerUnit = 255;
    mon.hallEffectType = HALL_EFFECT_OMNIPOLAR;
    mon.hallEffectDetection = HALL_DETECT_PULSE;
    mon.pulseSampleDurationMs = 4294967295u;
    mon.pulseAccumulatedMode = false;
    mon.expectedPulseRate = positive;
    mon.alarmsEnabled = false;
    mon.highAlarmThreshold = longest;
    mon.lowAlarmThreshold = longest;
    mon.hysteresisValue = positive;
    mon.enableDailyReport = false;
    mon.enableAlarmSms = false;
    mon.enableServerUpload = false;
    mon.reportThreshold = positive;
    FULL(mon.relayTargetClient);
    mon.relayMask = 255;
    mon.relayTrigger = RELAY_TRIGGER_HIGH;
    mon.relayMode = RELAY_MODE_MANUAL_RESET;
    for (uint8_t r = 0; r < 4; ++r) {
      mon.relayMomentarySeconds[r] = 65535;
    }
    mon.relayMaxOnSeconds = 604800;
    FULL(mon.digitalTrigger);
    TEXT(mon.digitalSwitchMode, "NC");
    mon.currentLoopType = CURRENT_LOOP_ULTRASONIC;
    mon.sensorMountHeight = positive;
    mon.loopPowerEnabled = false;
    mon.loopPowerMode = LOOP_POWER_MODE_PWM;
    mon.loopPowerPwmChannel = -32768;
    mon.loopPowerWarmup = 4294967295u;
    mon.loopPowerSampleDelay = 65535;
    mon.sensorMinVoltage = positive;
    mon.sensorRangeMin = longest;
    mon.sensorRangeMax = longest;
    FULL(mon.sensorRangeUnit);
    mon.fluidType = FLUID_HEATING_OIL;
    mon.fluidSpecificGravity = 1.234568f;
    mon.hasLearnedCalibration = true;
    mon.calSlope = longest;
    mon.calOffset = longest;
    mon.calTempCoef = longest;
    mon.calTempF = longest;
    mon.calVersion = 4294967295u;
    mon.analogVoltageMin = longest;
    mon.analogVoltageMax = longest;
    FULL(mon.measurementUnit);
    mon.stuckDetectionEnabled = false;
    mon.trackUnloads = false;
    mon.unloadEmptyHeight = positive;
    mon.unloadDropThreshold = positive;
    mon.unloadDropPercent = 12.34568f;
    mon.unloadAlarmSms = false;
    mon.unloadAlarmEmail = false;
  }
}

typedef void (*MakeConfig)(ClientConfig &cfg, uint8_t monitors);
struct Kind {
  const char *name;
  MakeConfig make;
};
static const Kind kKinds[] = {
    {"the firmware's defaults", defaultsConfig},
    {"a site with alarms, relays and calibration", siteConfig},
    {"every text and number at its longest", longestConfig},
};

// ---------------------------------------------------------------------------------------------
// What a saved config must be
// ---------------------------------------------------------------------------------------------
// The first place two texts differ, with what stands there in each.
static void showDifference(const std::string &first, const std::string &second) {
  size_t at = 0;
  while (at < first.size() && at < second.size() && first[at] == second[at]) {
    ++at;
  }
  const size_t from = at > 40 ? at - 40 : 0;
  printf("  the texts are %zu and %zu bytes and differ at byte %zu:\n  first  ...%s\n  second ...%s\n",
         first.size(), second.size(), at, first.substr(from, 80).c_str(), second.substr(from, 80).c_str());
}

// Saves cfg on a client without a config file. Checks that the file is the config's whole text,
// that a start loads it, and that what the start loaded is what was saved: it has the monitors
// by their names, and saved again it gives the same file. Returns the file's size.
static size_t checkSavedWholeAndLoads(const char *what, const ClientConfig &cfg) {
  freshClient();
  CHECK_FOR(what, saveConfigToFlash(cfg));
  const std::string saved = fileBytes(kConfigFile);
  CHECK_FOR(what, !saved.empty());
  CHECK_FOR(what, !fileThere(kConfigTmp));

  // The file is the text and no more: it ends where the text ends, and holds no end mark.
  CHECK_FOR(what, !saved.empty() && saved[saved.size() - 1] == '}');
  CHECK_FOR(what, saved.find('\0') == std::string::npos);
  // A text that was cut off does not parse, and it lost the last thing the save writes.
  {
    JsonDocument doc;
    const DeserializationError error = deserializeJson(doc, saved);
    CHECK_FOR(what, !error);
    if (error) {
      printf("  the saved file of %zu bytes does not parse: %s\n", saved.size(), error.c_str());
    }
    CHECK_FOR(what, doc["sensors"].as<JsonArrayConst>().size() == cfg.monitorCount);
    CHECK_FOR(what, doc["configEpoch"].is<uint32_t>() && doc["configEpoch"].as<uint32_t>() == cfg.configEpoch);
  }
  // The save wrote nothing a start refuses for its size.
  CHECK_FOR(what, saved.size() <= (size_t)SKETCH_CLIENT_CONFIG_MAX_BYTES);

  std::unique_ptr<ClientConfig> loaded(new ClientConfig);
  memset(loaded.get(), 0xA5, sizeof(ClientConfig));
  const bool loadedIt = loadConfig(*loaded);
  CHECK_FOR(what, loadedIt);
  if (!loadedIt) {
    return saved.size();
  }
  CHECK_FOR(what, loaded->monitorCount == cfg.monitorCount);
  CHECK_FOR(what, strcmp(loaded->siteName, cfg.siteName) == 0);
  CHECK_FOR(what, strcmp(loaded->deviceUid, cfg.deviceUid) == 0);
  CHECK_FOR(what, loaded->configEpoch == cfg.configEpoch);
  for (uint8_t i = 0; i < cfg.monitorCount && i < loaded->monitorCount; ++i) {
    CHECK_FOR(what, loaded->monitors[i].id == cfg.monitors[i].id);
    CHECK_FOR(what, strcmp(loaded->monitors[i].name, cfg.monitors[i].name) == 0);
    CHECK_FOR(what, loaded->monitors[i].sensorIndex == cfg.monitors[i].sensorIndex);
    CHECK_FOR(what, loaded->monitors[i].alarmsEnabled == cfg.monitors[i].alarmsEnabled);
    CHECK_FOR(what, loaded->monitors[i].highAlarmThreshold == cfg.monitors[i].highAlarmThreshold);
    CHECK_FOR(what, loaded->monitors[i].lowAlarmThreshold == cfg.monitors[i].lowAlarmThreshold);
    CHECK_FOR(what, loaded->monitors[i].relayMask == cfg.monitors[i].relayMask);
  }

  // Every value the file holds came back: saved again, the loaded config gives the same file.
  CHECK_FOR(what, saveConfigToFlash(*loaded));
  const std::string again = fileBytes(kConfigFile);
  CHECK_FOR(what, again == saved);
  if (again != saved) {
    showDifference(saved, again);
  }
  return saved.size();
}

// ---------------------------------------------------------------------------------------------
// The tests
// ---------------------------------------------------------------------------------------------
static size_t gLongestFile = 0;

static void everyConfigIsSavedWholeAndLoaded() {
  printf("Size of the config file in bytes, by the number of monitors:\n");
  for (const Kind &kind : kKinds) {
    printf("  %-44s", kind.name);
    for (uint8_t monitors = 1; monitors <= MAX_MONITORS; ++monitors) {
      std::unique_ptr<ClientConfig> cfg(new ClientConfig);
      kind.make(*cfg, monitors);
      char what[96];
      snprintf(what, sizeof(what), "%s, %u monitor(s)", kind.name, (unsigned)monitors);
      const size_t size = checkSavedWholeAndLoads(what, *cfg);
      printf(" %6zu", size);
      if (size > gLongestFile) {
        gLongestFile = size;
      }
    }
    printf("\n");
  }
  printf("  a start loads up to %zu bytes; the longest file above has %zu\n",
         (size_t)SKETCH_CLIENT_CONFIG_MAX_BYTES, gLongestFile);
  // The buffer the save had: the configs this is about are longer.
  CHECK(gLongestFile > 4096);
}

// The limit is the loader's, and the save keeps to it: a text of exactly the limit is saved and
// loaded, a text one byte longer is not written, and the file from before stays.
static void aTextOverTheLimitIsNotWritten() {
  std::unique_ptr<ClientConfig> small(new ClientConfig);
  std::unique_ptr<ClientConfig> large(new ClientConfig);
  std::unique_ptr<ClientConfig> larger(new ClientConfig);
  std::unique_ptr<ClientConfig> loaded(new ClientConfig);
  siteConfig(*small, 1);
  siteConfig(*large, 3);
  siteConfig(*larger, 4);

  freshClient();
  CHECK(saveConfigToFlash(*large));
  const std::string largeText = fileBytes(kConfigFile);
  CHECK(largeText.size() > 4096);

  // Exactly the limit: saved, and a start loads it.
  freshClient();
  gConfigMaxBytes = largeText.size();
  CHECK(saveConfigToFlash(*large));
  CHECK(fileBytes(kConfigFile) == largeText);
  CHECK(loadConfig(*loaded));
  CHECK(loaded->monitorCount == 3);

  // One byte over: nothing is written, the file from before stays and a start loads it.
  freshClient();
  CHECK(saveConfigToFlash(*small));
  const std::string smallText = fileBytes(kConfigFile);
  gConfigMaxBytes = largeText.size() - 1;
  flash::writes = 0;
  CHECK(!saveConfigToFlash(*large));
  CHECK(flash::writes == 0);
  CHECK(fileBytes(kConfigFile) == smallText);
  CHECK(!fileThere(kConfigTmp));
  CHECK(loadConfig(*loaded));
  CHECK(loaded->monitorCount == 1);

  // The save is tried again in every pass of loop(): it says why it failed, with both sizes,
  // once for each size of text. A save of another size comes first, so that whatever failed
  // before this test, the next one is new.
  CHECK(!saveConfigToFlash(*larger));
  Serial.printed.clear();
  CHECK(!saveConfigToFlash(*large));
  CHECK(timesPrinted("Failed to serialize config") == 1);
  CHECK(timesPrinted((std::to_string(largeText.size()) + " bytes").c_str()) == 1);
  CHECK(timesPrinted((" " + std::to_string(gConfigMaxBytes) + " ").c_str()) == 1);
  CHECK(!saveConfigToFlash(*large));
  CHECK(!saveConfigToFlash(*large));
  CHECK(timesPrinted("Failed to serialize config") == 1);
  CHECK(!saveConfigToFlash(*larger));
  CHECK(timesPrinted("Failed to serialize config") == 2);
  CHECK(flash::writes == 0);
  CHECK(fileBytes(kConfigFile) == smallText);

  // The loader's side of the same limit: a file one byte over it is not loaded, and is a config
  // that is there all the same, which a start does not write the defaults over.
  freshClient();
  putFile(kConfigFile, largeText);
  gConfigMaxBytes = largeText.size() - 1;
  CHECK(!loadConfig(*loaded));
  CHECK(gLastUnread == 1);
  gConfigMaxBytes = largeText.size();
  CHECK(loadConfig(*loaded));
  CHECK(gLastUnread == 0);
  CHECK(loaded->monitorCount == 3);
}

// What the save left before it wrote the text whole: the first 4096 bytes of the text of three
// monitors or more. A start does not load that file, with this firmware as with the one
// before it, so such a client gets its config from the server again. Cut off after any other
// number of bytes the text is not loaded either, nor is a file that holds no config at all.
// The loader tells the start that a cut-off text, and a text that is no config, is a config
// that is there, so that the start runs on the defaults without saving them over it.
static void aFileThatWasCutOffIsNotLoaded() {
  std::unique_ptr<ClientConfig> cfg(new ClientConfig);
  std::unique_ptr<ClientConfig> loaded(new ClientConfig);
  siteConfig(*cfg, 3);

  freshClient();
  CHECK(saveConfigToFlash(*cfg));
  const std::string whole = fileBytes(kConfigFile);
  CHECK(whole.size() > 4096);
  CHECK(loadConfig(*loaded));

  putFile(kConfigFile, whole.substr(0, 4096));
  CHECK(!loadConfig(*loaded));
  CHECK(gLastUnread == 1);
  CHECK(timesPrinted("Config deserialization failed") == 1);

  int notWritten = 0;
  int loadedCutOff = 0;
  int takenForNone = 0;
  for (size_t length = 1; length < whole.size(); ++length) {
    if (!writeFile(kConfigFile, whole.substr(0, length))) {
      ++notWritten;
    } else if (loadConfig(*loaded)) {
      ++loadedCutOff;
      printf("  the text cut off after %zu of %zu bytes was loaded\n", length, whole.size());
    } else if (gLastUnread != 1) {
      ++takenForNone;
      printf("  the text cut off after %zu of %zu bytes was taken for no config\n", length, whole.size());
    }
  }
  CHECK(notWritten == 0);
  CHECK(loadedCutOff == 0);
  CHECK(takenForNone == 0);

  putFile(kConfigFile, "");
  CHECK(!loadConfig(*loaded));
  putFile(kConfigFile, "not a config");
  CHECK(!loadConfig(*loaded));
  CHECK(gLastUnread == 1);

  // The whole text again: loaded as before.
  putFile(kConfigFile, whole);
  CHECK(loadConfig(*loaded));
  CHECK(loaded->monitorCount == 3);
}

// A document that ran out of memory lacks what did not fit, and is whole JSON all the same: a
// start would take it for the config. The save's documents get memory for k allocations, for
// every k from none to enough: nothing is written until the document is whole.
static void aDocumentThatRanOutOfMemoryIsNotWritten() {
  std::unique_ptr<ClientConfig> before(new ClientConfig);
  std::unique_ptr<ClientConfig> cfg(new ClientConfig);
  siteConfig(*before, 1);
  siteConfig(*cfg, MAX_MONITORS);

  freshClient();
  CHECK(saveConfigToFlash(*cfg));
  const std::string whole = fileBytes(kConfigFile);

  freshClient();
  CHECK(saveConfigToFlash(*before));
  const std::string beforeText = fileBytes(kConfigFile);

  // With memory for `allocations` allocations, then one more, until a save asks for no more
  // than it gets.
  long refused = 0;
  bool saved = false;
  for (long allocations = 0;; ++allocations) {
    gDocumentMemory.left = allocations;
    gDocumentMemory.failed = 0;
    flash::writes = 0;
    saved = saveConfigToFlash(*cfg);
    if (gDocumentMemory.failed == 0) {
      CHECK(saved);
      CHECK(fileBytes(kConfigFile) == whole);
      break;
    }
    ++refused;
    CHECK(!saved);
    CHECK(flash::writes == 0);
    const bool fileKept = fileBytes(kConfigFile) == beforeText;
    CHECK(fileKept);
    if (saved || !fileKept) {
      break;  // the file is not the one from before any more: the next round would start wrong
    }
  }
  gDocumentMemory.left = -1;
  CHECK(saved);
  // The document takes more than one allocation, so some of these saves ran out part way.
  CHECK(refused > 1);
  CHECK(!fileThere(kConfigTmp));
}

// The text goes into a buffer of its own size. Without memory for it nothing is written, and
// the file from before stays. A start without memory for the file loads nothing either.
static void withoutMemoryForTheTextNothingIsWritten() {
  std::unique_ptr<ClientConfig> before(new ClientConfig);
  std::unique_ptr<ClientConfig> cfg(new ClientConfig);
  std::unique_ptr<ClientConfig> loaded(new ClientConfig);
  siteConfig(*before, 1);
  siteConfig(*cfg, MAX_MONITORS);

  freshClient();
  CHECK(saveConfigToFlash(*before));
  const std::string beforeText = fileBytes(kConfigFile);
  flash::writes = 0;
  heap::left = 0;
  CHECK(!saveConfigToFlash(*cfg));
  CHECK(flash::writes == 0);
  CHECK(fileBytes(kConfigFile) == beforeText);
  CHECK(!fileThere(kConfigTmp));
  CHECK(!loadConfig(*loaded));

  heap::left = -1;
  CHECK(saveConfigToFlash(*cfg));
  CHECK(loadConfig(*loaded));
  CHECK(loaded->monitorCount == MAX_MONITORS);
}

// A write that fails is a save that failed, and the file from before stays.
static void aWriteThatFailsLeavesTheFile() {
  std::unique_ptr<ClientConfig> before(new ClientConfig);
  std::unique_ptr<ClientConfig> cfg(new ClientConfig);
  std::unique_ptr<ClientConfig> loaded(new ClientConfig);
  siteConfig(*before, 2);
  siteConfig(*cfg, 5);

  freshClient();
  CHECK(saveConfigToFlash(*before));
  const std::string beforeText = fileBytes(kConfigFile);
  flash::writes = 0;
  flash::writesFail = true;
  CHECK(!saveConfigToFlash(*cfg));
  CHECK(flash::writes > 0);  // it was the write that failed, nothing before it
  CHECK(fileBytes(kConfigFile) == beforeText);
  CHECK(loadConfig(*loaded));
  CHECK(loaded->monitorCount == 2);

  flash::writesFail = false;
  CHECK(saveConfigToFlash(*cfg));
  CHECK(loadConfig(*loaded));
  CHECK(loaded->monitorCount == 5);
}

// Without a file system nothing is saved or loaded.
static void withoutAFileSystemNothingIsSavedOrLoaded() {
  std::unique_ptr<ClientConfig> cfg(new ClientConfig);
  std::unique_ptr<ClientConfig> loaded(new ClientConfig);
  siteConfig(*cfg, 3);

  freshClient();
  CHECK(saveConfigToFlash(*cfg));
  mbedFS = nullptr;
  flash::writes = 0;
  CHECK(!saveConfigToFlash(*cfg));
  CHECK(flash::writes == 0);
  CHECK(!loadConfig(*loaded));
  mbedFS = &gFileSystemStandIn;
  CHECK(loadConfig(*loaded));
  CHECK(loaded->monitorCount == 3);
}

static std::string replaced(std::string text, const std::string &from, const std::string &to) {
  const size_t at = text.find(from);
  CHECK(at != std::string::npos && text.find(from, at + 1) == std::string::npos);
  return at == std::string::npos ? text : text.replace(at, from.size(), to);
}

// Up to 2.4.0 every client saved "alertOnFault":false, a default from when its alarm of the solar
// charger's faults could not go off. That false is nobody's choice: the setting has another name
// in the file now, and is on where the file does not have it.
static void theChargersFaultAlarmIsOnUnlessItWasSwitchedOff() {
  std::unique_ptr<ClientConfig> cfg(new ClientConfig);
  std::unique_ptr<ClientConfig> loaded(new ClientConfig);
  siteConfig(*cfg, 1);
  CHECK(cfg->solarCharger.alertOnFault);

  freshClient();
  CHECK(saveConfigToFlash(*cfg));
  const std::string on = fileBytes(kConfigFile);
  CHECK(loadConfig(*loaded));
  CHECK(loaded->solarCharger.alertOnFault);
  // Nothing is saved under the old name.
  CHECK(on.find("\"alertOnFault\"") == std::string::npos);

  cfg->solarCharger.alertOnFault = false;
  CHECK(saveConfigToFlash(*cfg));
  CHECK(fileBytes(kConfigFile) == replaced(on, "\"alertOnChargerFault\":true", "\"alertOnChargerFault\":false"));
  CHECK(loadConfig(*loaded));
  CHECK(!loaded->solarCharger.alertOnFault);

  // 2.4.0's file, and one that has both.
  putFile(kConfigFile, replaced(on, "\"alertOnChargerFault\":true", "\"alertOnFault\":false"));
  CHECK(loadConfig(*loaded));
  CHECK(loaded->solarCharger.enabled);
  CHECK(loaded->solarCharger.alertOnFault);
  putFile(kConfigFile, replaced(on, "\"alertOnChargerFault\":true", "\"alertOnFault\":true,\"alertOnChargerFault\":false"));
  CHECK(loadConfig(*loaded));
  CHECK(!loaded->solarCharger.alertOnFault);

  // A file without the charger's settings.
  loaded->solarCharger.alertOnFault = false;
  putFile(kConfigFile, replaced(on, "\"solarCharger\":", "\"another\":"));
  CHECK(loadConfig(*loaded));
  CHECK(!loaded->solarCharger.enabled);
  CHECK(loaded->solarCharger.alertOnFault);
}

// Up to 2.7.1 every client saved the limits of the charger's battery alarms as "batteryLowV",
// "batteryCriticalV" and "batteryHighV": 11.8, 11.5 and 14.8 V, defaults for voltages that the
// charger was read 3.3 % too low in (SS_SCALE_VOLTAGE_12V). Those figures are nobody's choice: the
// limits have other names in the file now, and are the defaults of now where the file does not
// have them.
static void theChargersBatteryLimitsAreNotTheOldFilesOnes() {
  std::unique_ptr<ClientConfig> cfg(new ClientConfig);
  std::unique_ptr<ClientConfig> loaded(new ClientConfig);
  siteConfig(*cfg, 1);
  const SolarConfig &limits = loaded->solarCharger;
  // (To the float's last digit or two: ArduinoJson reads a short decimal in single precision.)
  const auto are = [&limits](float low, float critical, float high) {
    return fabsf(limits.batteryLowVoltage - low) < 1e-5f && fabsf(limits.batteryCriticalVoltage - critical) < 1e-5f &&
           fabsf(limits.batteryHighVoltage - high) < 1e-5f;
  };
  // The defaults: a lead-acid battery's low and critical limits (TankAlarm_Battery.h), and a high
  // one above every voltage that the charger charges to.
  *loaded = *cfg;
  CHECK(are(12.0f, 11.8f, 15.2f));
  CHECK(are(BATTERY_VOLTAGE_LOW, BATTERY_VOLTAGE_CRITICAL, BATTERY_VOLTAGE_HIGH));

  freshClient();
  CHECK(saveConfigToFlash(*cfg));
  const std::string saved = fileBytes(kConfigFile);
  const std::string now = "\"lowV\":12,\"criticalV\":11.8,\"highV\":15.2,";
  CHECK(saved.find(now) != std::string::npos);
  // Nothing is saved under the old names.
  for (const char *name : {"\"batteryLowV\"", "\"batteryCriticalV\"", "\"batteryHighV\""}) {
    CHECK(saved.find(name) == std::string::npos);
  }

  // 2.7.1's file: its three figures are not taken, and the next save has none of them.
  const std::string before = "\"batteryLowV\":11.8,\"batteryCriticalV\":11.5,\"batteryHighV\":14.8,";
  memset(&loaded->solarCharger, 0, sizeof(loaded->solarCharger));
  putFile(kConfigFile, replaced(saved, now, before));
  CHECK(loadConfig(*loaded));
  CHECK(loaded->solarCharger.enabled && loaded->solarCharger.pollIntervalSec == 300);
  CHECK(are(12.0f, 11.8f, 15.2f));
  CHECK(saveConfigToFlash(*loaded));
  CHECK(fileBytes(kConfigFile) == saved);
  // Nor are they in any other order, or with figures of somebody's own under those names.
  putFile(kConfigFile, replaced(saved, now, "\"batteryHighV\":13.9,\"batteryLowV\":12.6,\"batteryCriticalV\":12.2,"));
  CHECK(loadConfig(*loaded));
  CHECK(are(12.0f, 11.8f, 15.2f));

  // Limits of one's own, as a config update sets them, are saved and loaded under the names of now,
  cfg->solarCharger.batteryLowVoltage = 12.3f;
  cfg->solarCharger.batteryCriticalVoltage = 12.1f;
  cfg->solarCharger.batteryHighVoltage = 14.9f;
  CHECK(saveConfigToFlash(*cfg));
  const std::string own = "\"lowV\":12.3,\"criticalV\":12.1,\"highV\":14.9,";
  CHECK(fileBytes(kConfigFile) == replaced(saved, now, own));
  CHECK(loadConfig(*loaded));
  CHECK(are(12.3f, 12.1f, 14.9f));
  // also beside the old names, and each by itself.
  putFile(kConfigFile, replaced(saved, now, before + own));
  CHECK(loadConfig(*loaded));
  CHECK(are(12.3f, 12.1f, 14.9f));
  putFile(kConfigFile, replaced(saved, now, before + "\"criticalV\":11.6,"));
  CHECK(loadConfig(*loaded));
  CHECK(are(12.0f, 11.6f, 15.2f));
  // Limits that are out of order are none (sanitizeSolarConfig()): the old file's low one, 11.8 V,
  // would not be above the critical one of now.
  putFile(kConfigFile, replaced(saved, now, "\"lowV\":11.8,"));
  CHECK(loadConfig(*loaded));
  CHECK(are(12.0f, 11.8f, 15.2f));

  // A file without the charger's settings.
  memset(&loaded->solarCharger, 0, sizeof(loaded->solarCharger));
  putFile(kConfigFile, replaced(saved, "\"solarCharger\":", "\"another\":"));
  CHECK(loadConfig(*loaded));
  CHECK(!loaded->solarCharger.enabled);
  CHECK(are(12.0f, 11.8f, 15.2f));
}

// ---------------------------------------------------------------------------------------------
// A monitor's entry in a configuration from the server
// ---------------------------------------------------------------------------------------------
// Takes an entry over as applyConfigUpdate() does. `added`: the client had no monitor there.
static void takeEntry(MonitorConfig &mon, uint8_t index, bool added, const char *entry) {
  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, entry);
  CHECK(!error);
  resetMonitorForUpdate(mon, index, added);
  parseMonitorFromJson(mon, doc.as<JsonObjectConst>(), index);
}

// What the page sends for a 4-20 mA tank with only a low limit ticked: the high limit, the relay
// and the contents that the client had before are left out, and are off after it.
static void aSettingLeftOutIsSwitchedOff() {
  std::unique_ptr<ClientConfig> cfg(new ClientConfig);
  siteConfig(*cfg, 2);
  MonitorConfig &mon = cfg->monitors[1];
  mon.relayMaxOnSeconds = 3600;
  mon.pulseSampleDurationMs = 12345;
  mon.expectedPulseRate = 900.0f;
  mon.hallEffectType = HALL_EFFECT_BIPOLAR;
  mon.hallEffectDetection = HALL_DETECT_TIME_BASED;
  mon.pulseAccumulatedMode = true;
  mon.unloadEmptyHeight = 4.5f;
  mon.unloadDropThreshold = 30.0f;
  mon.unloadAlarmEmail = false;
  takeEntry(mon, 1, false,
            "{\"id\":\"B\",\"monitorType\":\"tank\",\"name\":\"South Tank\",\"number\":2,\"sensor\":\"currentLoop\","
            "\"loopChannel\":3,\"hysteresis\":2,\"daily\":true,\"upload\":true,\"reportThreshold\":0,"
            "\"stuckDetection\":false,\"currentLoopType\":\"pressure\",\"sensorMountHeight\":2.5,"
            "\"sensorRangeMin\":0,\"sensorRangeMax\":10,\"sensorRangeUnit\":\"PSI\",\"fluidType\":\"water\","
            "\"lowAlarm\":12,\"alarmsEnabled\":true,\"alarmSms\":false}");
  // Taken over.
  CHECK(strcmp(mon.name, "South Tank") == 0);
  CHECK(mon.sensorIndex == 2);
  CHECK(mon.currentLoopChannel == 3);
  CHECK(mon.lowAlarmThreshold == 12.0f);
  CHECK(mon.alarmsEnabled);
  CHECK(!mon.enableAlarmSms);
  CHECK(!mon.stuckDetectionEnabled);
  CHECK(mon.sensorMountHeight == 2.5f);
  CHECK(mon.sensorRangeMax == 10.0f);
  CHECK(mon.fluidType == FLUID_WATER);
  // Left out, so off: a limit is then one that no reading reaches.
  CHECK(mon.highAlarmThreshold == 1e9f);
  CHECK(mon.contents[0] == '\0');
  CHECK(mon.userNumber == 0);
  CHECK(mon.relayTargetClient[0] == '\0');
  CHECK(mon.relayMask == 0);
  CHECK(mon.relayMode == RELAY_MODE_MOMENTARY);
  CHECK(mon.relayMomentarySeconds[0] == 0 && mon.relayMomentarySeconds[1] == 0);
  CHECK(mon.relayMaxOnSeconds == 0);
  CHECK(!mon.hasLearnedCalibration);
  // Settings that no page offers stay: the entry says nothing about them.
  CHECK(mon.pulseSampleDurationMs == 12345);
  CHECK(mon.expectedPulseRate == 900.0f);
  CHECK(mon.hallEffectType == HALL_EFFECT_BIPOLAR);
  CHECK(mon.hallEffectDetection == HALL_DETECT_TIME_BASED);
  CHECK(mon.pulseAccumulatedMode);
  CHECK(mon.trackUnloads);
  CHECK(mon.unloadEmptyHeight == 4.5f);
  CHECK(mon.unloadDropThreshold == 30.0f);
  CHECK(mon.unloadDropPercent == 60.0f);
  CHECK(mon.unloadAlarmSms);
  CHECK(!mon.unloadAlarmEmail);
  // The monitor beside it is as it was.
  CHECK(cfg->monitors[0].highAlarmThreshold == 110.5f);
  CHECK(cfg->monitors[0].relayMask == 0x03);

  // And an entry that names them changes them.
  takeEntry(mon, 1, false, "{\"sensor\":\"currentLoop\",\"trackUnloads\":false,\"unloadDropPercent\":40}");
  CHECK(!mon.trackUnloads);
  CHECK(mon.unloadDropPercent == 40.0f);
}

// A monitor the client did not have starts from the defaults, whatever its place held: the
// place keeps the settings of a monitor that was taken out before.
static void aNewMonitorStartsFromTheDefaults() {
  std::unique_ptr<ClientConfig> fresh(new ClientConfig);
  std::unique_ptr<ClientConfig> used(new ClientConfig);
  std::unique_ptr<ClientConfig> zeroed(new ClientConfig);
  const char *const entry = "{\"name\":\"North Tank\",\"sensor\":\"currentLoop\",\"loopChannel\":1}";
  defaultsConfig(*fresh, 3);
  siteConfig(*used, 3);
  defaultsConfig(*zeroed, 3);
  memset((void *)&zeroed->monitors[2], 0, sizeof(MonitorConfig));
  takeEntry(used->monitors[2], 2, true, entry);
  takeEntry(zeroed->monitors[2], 2, true, entry);
  for (const ClientConfig *cfg : {used.get(), zeroed.get()}) {
    const MonitorConfig &mon = cfg->monitors[2];
    CHECK(strcmp(mon.name, "North Tank") == 0);
    CHECK(mon.id == 'C');
    CHECK(mon.sensorIndex == 3);
    CHECK(!mon.alarmsEnabled);
    CHECK(mon.highAlarmThreshold == 1e9f);
    CHECK(mon.lowAlarmThreshold == -1e9f);
    CHECK(!mon.trackUnloads);
    CHECK(mon.unloadDropPercent == fresh->monitors[2].unloadDropPercent);
    CHECK(mon.unloadEmptyHeight == fresh->monitors[2].unloadEmptyHeight);
    CHECK(!mon.unloadAlarmSms && mon.unloadAlarmEmail);
    CHECK(mon.pulseSampleDurationMs == fresh->monitors[2].pulseSampleDurationMs);
    CHECK(mon.pulsesPerUnit == 1);
    CHECK(mon.loopPowerEnabled && mon.loopPowerWarmup == 3000);
    CHECK(mon.enableDailyReport && mon.enableServerUpload);
  }
}

// The unit a monitor's figures carry. A level is in inches whatever unit the sensor's range is
// given in, and names none; a pressure has its range's.
static void aLevelCarriesNoUnitOfItsRange() {
  const struct {
    const char *entry;
    const char *unit;
  } entries[] = {
      {"{\"monitorType\":\"tank\",\"sensor\":\"currentLoop\",\"sensorRangeUnit\":\"m\"}", ""},
      {"{\"monitorType\":\"tank\",\"sensor\":\"currentLoop\",\"sensorRangeUnit\":\"bar\"}", ""},
      {"{\"monitorType\":\"tank\",\"sensor\":\"currentLoop\",\"sensorRangeUnit\":\"PSI\"}", ""},
      {"{\"monitorType\":\"tank\",\"sensor\":\"analog\",\"sensorRangeUnit\":\"kPa\"}", ""},
      {"{\"monitorType\":\"gas\",\"sensor\":\"currentLoop\",\"sensorRangeUnit\":\"PSI\"}", "psi"},
      {"{\"monitorType\":\"gas\",\"sensor\":\"currentLoop\",\"sensorRangeUnit\":\"bar\"}", "bar"},
      {"{\"monitorType\":\"rpm\",\"sensor\":\"pulse\"}", "rpm"},
      {"{\"monitorType\":\"flow\",\"sensor\":\"pulse\"}", "gpm"},
      {"{\"monitorType\":\"gas\",\"sensor\":\"currentLoop\",\"measurementUnit\":\"oz/in2\"}", "oz/in2"},
  };
  for (const auto &entry : entries) {
    std::unique_ptr<ClientConfig> cfg(new ClientConfig);
    siteConfig(*cfg, 1);
    TEXT(cfg->monitors[0].measurementUnit, "ft");  // whatever it had
    takeEntry(cfg->monitors[0], 0, false, entry.entry);
    CHECK_FOR(entry.entry, strcmp(cfg->monitors[0].measurementUnit, entry.unit) == 0);
    // It is the same after the next start.
    freshClient();
    CHECK_FOR(entry.entry, saveConfigToFlash(*cfg));
    std::unique_ptr<ClientConfig> loaded(new ClientConfig);
    CHECK_FOR(entry.entry, loadConfig(*loaded));
    CHECK_FOR(entry.entry, strcmp(loaded->monitors[0].measurementUnit, entry.unit) == 0);
  }
}

// A relay's time goes up to 65535 s. A longer one is cut to that and not to 0, which stands for
// the default of 30 minutes.
static void aLongRelayTimeIsCutToTheLongest() {
  std::unique_ptr<ClientConfig> cfg(new ClientConfig);
  siteConfig(*cfg, 1);
  takeEntry(cfg->monitors[0], 0, false, "{\"relayMomentaryDurations\":[600,65535,65536,86400]}");
  CHECK(cfg->monitors[0].relayMomentarySeconds[0] == 600);
  CHECK(cfg->monitors[0].relayMomentarySeconds[1] == 65535);
  CHECK(cfg->monitors[0].relayMomentarySeconds[2] == 65535);
  CHECK(cfg->monitors[0].relayMomentarySeconds[3] == 65535);
}

int main(int argc, char **argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: %s <folder for the test's files>\n", argv[0]);
    return 2;
  }
  flash::folder = argv[1];
  if (mkdir(flash::folder.c_str(), 0777) != 0 && errno != EEXIST) {
    fprintf(stderr, "cannot make %s: %s\n", flash::folder.c_str(), strerror(errno));
    return 2;
  }

  everyConfigIsSavedWholeAndLoaded();
  aTextOverTheLimitIsNotWritten();
  aFileThatWasCutOffIsNotLoaded();
  aDocumentThatRanOutOfMemoryIsNotWritten();
  withoutMemoryForTheTextNothingIsWritten();
  aWriteThatFailsLeavesTheFile();
  withoutAFileSystemNothingIsSavedOrLoaded();
  theChargersFaultAlarmIsOnUnlessItWasSwitchedOff();
  theChargersBatteryLimitsAreNotTheOldFilesOnes();
  aSettingLeftOutIsSwitchedOff();
  aNewMonitorStartsFromTheDefaults();
  aLevelCarriesNoUnitOfItsRange();
  aLongRelayTimeIsCutToTheLongest();

  remove(inFolder(kConfigFile).c_str());
  remove(inFolder(kConfigTmp).c_str());
  if (failures != 0) {
    printf("client_config: %d of %d checks FAILED\n", failures, checks);
    return 1;
  }
  printf("client_config: all %d checks passed\n", checks);
  return 0;
}
