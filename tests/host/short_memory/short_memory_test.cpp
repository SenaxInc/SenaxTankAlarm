// Host tests for what the server stores, sends and answers when its memory runs out.
//
// The heap of the board's server is small, and a String or a JSON document that finds no memory says
// so only to who asks: the String is one character short and goes on, the document leaves out what
// did not fit. Both can still be read as JSON. Stored, such a text replaces the whole one; shown on
// a page, it comes back with the next save. So each of these is whole, or it is not used:
//
//   - the server's own settings file and the heartbeat (writeConfigFile(), saveServerHeartbeatEpoch()).
//     That the settings come back from it as they were is tested here too (loadConfig());
//   - a request with a body (readHttpRequest());
//   - what a page shows and saves back: the contacts (handleContactsGet()) and the daily report's
//     format (handleEmailFormatGet(), handleEmailFormatPost()), which is not taken for "none is
//     stored" either when it could not be read;
//   - a text (sendSmsAlert(), sendSingleSms()).
//
// A client's configuration that comes in (handleConfigPost()) is held against the stored one, where
// alone the highest sensor number that this client ever had is kept. Without memory to read it, the
// new one is not taken: it would lower that mark, or give a sensor the number of one that is gone.
//
// A sensor's calibration is kept here and in its client, which works out its alarms with it. A new
// one, or its reset (handleCalibrationPost(), handleCalibrationDelete()), is a change of three files
// and a configuration to send: wherever memory, a write or the sending fails, the answer says how
// far it came, and the next try ends with the client told.
//
// Each request for memory is refused once, and once with all those that come after it. The code is
// the sketch's own text: ../tools/lift_from_sketch.py and ../ftp_transfer/lift_blocks.py copy it, by
// name, into the build folder.

#include <ctype.h>
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "Arduino.h"  // viewer_notes' stub

// The memory that the JSON documents ask for (ArduinoJson's allocator takes it through these two),
// and the Strings: the test can refuse one request for it, or every one from there on. A block that
// is held can still be made smaller, as on the board.
static unsigned long memoryAsked = 0;        // how many requests there were
static unsigned long memoryRefusedFrom = 0;  // the first that is refused, and the last (0: none is)
static unsigned long memoryRefusedTo = 0;
static bool memoryRefused() {
  ++memoryAsked;
  return memoryRefusedFrom != 0 && memoryAsked >= memoryRefusedFrom && memoryAsked <= memoryRefusedTo;
}
static std::map<void *, size_t> memoryBlocks;  // how large the block at an address is
static void *hostMalloc(size_t size) {
  void *const block = memoryRefused() ? nullptr : malloc(size);
  if (block) {
    memoryBlocks[block] = size;
  }
  return block;
}
static void *hostRealloc(void *held, size_t size) {
  if (held == nullptr || size > memoryBlocks[held]) {
    if (memoryRefused()) {
      return nullptr;
    }
  }
  void *const block = realloc(held, size);
  if (block) {
    memoryBlocks[block] = size;
  }
  return block;
}
#define malloc hostMalloc
#define realloc hostRealloc
#include <ArduinoJson.h>
#undef malloc
#undef realloc
// The Strings grow on the same memory: String.cpp is built with this for its realloc().
extern "C" {
void *tankStringRealloc(void *held, size_t size) { return hostRealloc(held, size); }
// What else String.cpp takes from the board's core, for numbers. The Strings here that are made of
// one are made of a sensor's number and of a count.
char *itoa(int value, char *out, int) {
  sprintf(out, "%d", value);
  return out;
}
char *ltoa(long, char *, int) { abort(); }
char *utoa(unsigned value, char *out, int) {
  sprintf(out, "%u", value);
  return out;
}
char *ultoa(unsigned long, char *, int) { abort(); }
char *dtostrf(double, signed char, unsigned char, char *) { abort(); }
}

static int failures = 0, checks = 0;
#define CHECK(cond)                                                              \
  do {                                                                           \
    ++checks;                                                                    \
    if (!(cond)) {                                                               \
      ++failures;                                                                \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);  \
    }                                                                            \
  } while (0)

#define CHECK_TEXT(actual, expected)                                                        \
  do {                                                                                      \
    ++checks;                                                                               \
    const std::string got = (actual);                                                       \
    if (got != (expected)) {                                                                \
      ++failures;                                                                           \
      fprintf(stderr, "%s:%d: got %s, expected %s\n", __FILE__, __LINE__, got.c_str(),     \
              std::string(expected).c_str());                                               \
    }                                                                                       \
  } while (0)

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
#define strlcpy hostStrlcpy

static unsigned long hostMillis = 0;
unsigned long millis() { return hostMillis; }
static void delay(unsigned long ms) { hostMillis += ms; }
static void safeSleep(unsigned long ms) { hostMillis += ms; }
static void dfuKickWatchdog() {}

// The test's own documents, and those of the stand-ins, always find memory.
struct SteadyMemory : ArduinoJson::Allocator {
  void *allocate(size_t size) override { return malloc(size); }
  void deallocate(void *block) override { free(block); }
  void *reallocate(void *block, size_t size) override { return realloc(block, size); }
};
static SteadyMemory steady;
static JsonDocument json(const std::string &text) {
  JsonDocument doc(&steady);
  CHECK(!deserializeJson(doc, text));
  return doc;
}
template <typename T>
static std::string text(const T &value) {
  std::string out;
  serializeJson(value, out);
  return out;
}

// Calls run() with each request for memory refused in turn, once alone and once with all those that
// come after it, until there is none left to refuse. The last time of each, nothing was refused.
static void withEachRefused(const std::function<void()> &prepare, const std::function<void()> &run,
                            const std::function<void(bool refused)> &look) {
  for (int fromThereOn = 0; fromThereOn < 2; ++fromThereOn) {
    for (unsigned long request = 1;; ++request) {
      prepare();
      memoryAsked = 0;
      memoryRefusedFrom = request;
      memoryRefusedTo = fromThereOn ? ULONG_MAX : request;
      run();
      memoryRefusedFrom = 0;
      const bool refused = memoryAsked >= request;
      look(refused);
      if (!refused) break;
    }
  }
}

// --- What the lifted code calls ---

#define FILESYSTEM_AVAILABLE
#define DEFAULT_ADMIN_PIN "0000"

// The flash: its files, those that do not read, and how often one was written
static int fileSystem;
static int *mbedFS = &fileSystem;
static std::map<std::string, std::string> files;
static std::set<std::string> unreadable;
static std::map<std::string, bool> failing;  // a write that says it failed, and whether it did write
static int writes = 0;
static int configSavesNoted = 0;
static bool serverWriteFileAtomic(const char *path, const char *data, size_t length) {
  ++writes;
  const bool fails = failing.count(path) != 0;
  if (!fails || failing[path]) files[path] = std::string(data, length);
  return !fails;
}
static void flashConfigSaveWorked() { ++configSavesNoted; }
static bool gConfigDirty = false;
static char *tankalarm_posix_read_whole(const char *path, long maxBytes, bool *unread) {
  if (unread) *unread = unreadable.count(path) != 0;
  if (unreadable.count(path) || files.count(path) == 0 || (long)files[path].size() > maxBytes) return nullptr;
  char *const copy = (char *)hostMalloc(files[path].size() + 1);
  if (copy) memcpy(copy, files[path].c_str(), files[path].size() + 1);
  return copy;
}

enum TankAlarmStored : uint8_t { TANKALARM_STORED_NONE, TANKALARM_STORED_READ, TANKALARM_STORED_DAMAGED, TANKALARM_STORED_UNREAD };
static TankAlarmStored tankalarm_posix_read_saved(const char *path, size_t maxBytes, char **outText, size_t *outLen,
                                                  bool *noMemory = nullptr) {
  *outText = nullptr;
  *outLen = 0;
  if (noMemory) *noMemory = false;
  if (unreadable.count(path)) return TANKALARM_STORED_UNREAD;
  if (files.count(path) == 0) return TANKALARM_STORED_NONE;
  const std::string &held = files[path];
  char *const copy = (held.size() > maxBytes) ? nullptr : (char *)hostMalloc(held.size() + 1);
  if (!copy) {
    if (noMemory) *noMemory = held.size() <= maxBytes;
    return TANKALARM_STORED_UNREAD;
  }
  memcpy(copy, held.c_str(), held.size() + 1);
  *outText = copy;
  *outLen = held.size();
  return TANKALARM_STORED_READ;
}

// The stored contacts (stored_file has their loader and their saver)
static const char CONTACTS_PATH[] = "/fs/contacts_config.json";
static TankAlarmStored readContactsConfig(JsonDocument &doc) {
  doc.clear();
  if (unreadable.count(CONTACTS_PATH)) return TANKALARM_STORED_UNREAD;
  if (files.count(CONTACTS_PATH) == 0) return TANKALARM_STORED_NONE;
  const DeserializationError err = deserializeJson(doc, files[CONTACTS_PATH]);
  if (!err) return TANKALARM_STORED_READ;
  doc.clear();
  return (err == DeserializationError::NoMemory) ? TANKALARM_STORED_UNREAD : TANKALARM_STORED_DAMAGED;
}
static int8_t heldOptOut(const char *, bool) { return -1; }
static void addContactChoices(JsonDocument &doc) {
  doc["sites"].add("North field");
  doc["alarms"][0]["id"] = "dev:1_1";
  doc["alarms"][0]["name"] = "Diesel, day tank by the pump";
}

// A browser, and what it gets
struct EthernetClient {
  std::string request;
  size_t taken = 0;
  std::string rest;             // of the request, and when it comes
  unsigned long restAtMs = 0;
  bool stays = false;           // true: the browser keeps the connection open
  int available() {
    if (!rest.empty() && hostMillis >= restAtMs) {
      request += rest;
      rest.clear();
    }
    return (int)(request.size() - taken);
  }
  bool connected() { return stays || available() > 0; }
  int read() { return (unsigned char)request[taken++]; }
};
static int status = 0;
static std::string answer;
static void respondStatus(EthernetClient &, int code, const char *message) {
  status = code;
  answer = message;
}
static void respondStatus(EthernetClient &client, int code, const __FlashStringHelper *message) {
  respondStatus(client, code, reinterpret_cast<const char *>(message));
}
static void respondStatus(EthernetClient &client, int code, const String &message) {
  respondStatus(client, code, message.c_str() ? message.c_str() : "");
}
static void respondJson(EthernetClient &, const String &body, int code) {
  status = code;
  answer.assign(body.length() > 0 ? body.c_str() : "", body.length());
}
static bool respondJson(EthernetClient &, const JsonDocument &doc) {  // straight to the browser
  status = 200;
  answer = text(doc);
  return true;
}
static void respondContactsUnread(EthernetClient &) { status = 503; }
static bool requireValidPin(EthernetClient &, const char *pin) { return pin && strcmp(pin, "4321") == 0; }

// note-c's JSON objects and the Notecard, as far as the texts need them
struct J {
  JsonDocument doc;
  J() : doc(&steady) {}
};
static void JDelete(J *object) { delete object; }
static J *JParse(const char *body) {
  J *object = new J();
  if (deserializeJson(object->doc, body) || !object->doc.is<JsonObject>()) {
    delete object;
    return nullptr;
  }
  return object;
}
static J *JAddStringToObject(J *object, const char *name, const char *value) {
  object->doc[name] = value;
  return object;
}
static J *JAddBoolToObject(J *object, const char *name, bool value) {
  object->doc[name] = value;
  return object;
}
static void JAddItemToObject(J *object, const char *name, J *item) {
  object->doc[name] = item->doc;
  delete item;
}
static J *JGetObjectItem(J *object, const char *name) { return object->doc[name].isNull() ? nullptr : object; }
static const char *JGetString(J *object, const char *name) { return object->doc[name] | ""; }
static void stampSchemaVersion(J *) {}
struct Notecard {
  std::vector<std::string> texts;  // the bodies that went to sms.qo
  J *newRequest(const char *request) {
    J *req = new J();
    req->doc["req"] = request;
    return req;
  }
  J *requestAndResponse(J *req) {
    CHECK_TEXT(text(req->doc["req"]) + text(req->doc["file"]), "\"note.add\"\"sms.qo\"");
    texts.push_back(text(req->doc["body"]));
    delete req;
    return new J();
  }
  void deleteResponse(J *rsp) { delete rsp; }
};
static Notecard notecard;
static std::vector<std::string> transmissions;
static void logTransmission(const char *, const char *, const char *what, const char *state, const char *detail) {
  transmissions.push_back(std::string(what) + " " + state + ": " + detail);
}

struct IPAddress {
  uint8_t bytes[4];
  IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d) : bytes{a, b, c, d} {}
  uint8_t operator[](int at) const { return bytes[at]; }
};
static IPAddress gStaticIp(192, 168, 1, 200), gStaticGateway(192, 168, 1, 1);
static IPAddress gStaticSubnet(255, 255, 255, 0), gStaticDns(8, 8, 4, 4);

#include "TankAlarm_ChargerWatch.h"  // charger::Texted: who has a text that is owed
#include <short_memory_blocks.inc>
static ServerConfig gConfig;
static bool samePhoneNumber(const char *a, const char *b);

// --- What a calibration needs of the server ---

#include "TankAlarm_CalibrationLog.h"
#include "TankAlarm_Config.h"
#include "TankAlarm_LocalClock.h"
#include "TankAlarm_SensorNumbers.h"

// The log is read and added to as a file: a copy of it, which takes its place when it is closed.
static std::map<FILE *, std::string> added;
static FILE *hostOpen(const char *path, const char *mode) {
  FILE *const file = tmpfile();
  CHECK(file != nullptr);
  const std::string held = files.count(path) ? files[path] : "";
  CHECK(fwrite(held.data(), 1, held.size(), file) == held.size());
  if (mode[0] == 'a') {
    added[file] = path;
  } else {
    rewind(file);
  }
  return file;
}
static int hostClose(FILE *file) {
  const auto at = added.find(file);
  if (at != added.end()) {
    std::string held((size_t)ftell(file), ' ');
    rewind(file);
    CHECK(fread(&held[0], 1, held.size(), file) == held.size());
    files[at->second] = held;
    added.erase(at);
  }
  return fclose(file);
}
static FILE *tankalarm_posix_fopen_saved(const char *path, const char *mode) {
  errno = unreadable.count(path) ? EIO : ENOENT;
  return (unreadable.count(path) || files.count(path) == 0) ? nullptr : hostOpen(path, mode);
}
static FILE *tankalarm_posix_fopen_stored(const char *path, const char *mode) {
  return tankalarm_posix_fopen_saved(path, mode);
}
static int tankalarm_posix_path_state(const char *path) { return unreadable.count(path) ? -1 : (int)files.count(path); }
static bool tankalarm_posix_put_tmp_in_place(const char *, const char *) { return true; }
static void posix_log_error(const char *, const char *) {}

enum ServerStoreId : uint8_t { STORE_CLIENT_CONFIGS, STORE_CALIBRATION, STORE_COUNT };
static TankAlarmStored gStored[STORE_COUNT];
static bool storeUsable(uint8_t store) { return gStored[store] != TANKALARM_STORED_UNREAD; }
static bool storeMaySave(uint8_t store) { return storeUsable(store); }

struct SensorRecord {
  char clientUid[48];
  uint8_t sensorIndex;
  float sensorMa;
  bool alarmActive;
  char alarmType[24];
};
static SensorRecord gSensorRecords[4];
static uint8_t gSensorRecordCount = 0;
static bool gSensorRegistryDirty = false;
static SensorRecord *findSensorByHash(const char *uid, uint8_t sensor) {
  for (uint8_t i = 0; i < gSensorRecordCount; ++i) {
    if (strcmp(gSensorRecords[i].clientUid, uid) == 0 && gSensorRecords[i].sensorIndex == sensor) return &gSensorRecords[i];
  }
  return nullptr;
}
struct ClientMetadata {
  float latitude, longitude;
  int8_t signalBars;
};
static ClientMetadata *findClientMetadata(const char *) { return nullptr; }
static float getCachedTemperature(const char *) { return TEMPERATURE_UNAVAILABLE; }
static float nwsGetCalibrationTemperature(const char *, double) { return TEMPERATURE_UNAVAILABLE; }
static double serverClock = 1780000500.0;  // 2026-05-28, 20:35 UTC
static double currentEpoch() { return serverClock; }
static void serialPrintUntrusted(const char *) {}
static void pruneOrphanedSensorRecords(const char *) {}
static void clearAlarmEvent(const char *, uint8_t) {}
static void notePanelEstimateConfig(const char *, JsonVariantConst) {}
static std::vector<std::string> serverLog;
static void addServerSerialLog(const char *message, const char *, const char *) { serverLog.push_back(message); }

enum class ConfigDispatchStatus {
  Ok, OkWithPurge, PayloadTooLarge, NotecardFailure, StorageUnread, CachedOnly, OutOfMemory
};
static std::vector<std::string> configsSent;  // what the client was given
static bool notecardFails = false;
static bool sendConfigViaNotecard(const char *, const char *config) {
  if (!notecardFails) configsSent.push_back(config);
  return !notecardFails;
}
static void saveClientConfigSnapshots();
static bool setServerSettings(EthernetClient &, JsonObjectConst, bool) { return false; }  // none comes in here

#include <short_memory_utils.inc>  // tankalarm_signalIsWeak()
#define fopen hostOpen
#define fclose hostClose
#include <short_memory_server.inc>
#undef fopen
#undef fclose

static std::vector<ClientConfigSnapshot> configsFile;
static void saveClientConfigSnapshots() { configsFile.assign(gClientConfigs, gClientConfigs + gClientConfigCount); }

// --- The start of each case ---

static const char CONTACTS[] =
    "{\"contacts\":[{\"id\":\"c1\",\"name\":\"Office, the desk by the door\",\"phone\":\"+19185550101\"},"
    "{\"id\":\"c2\",\"name\":\"Ann\",\"phone\":\"+19185550102\",\"email\":\"ann@example.org\",\"alarmAssociations\":[\"dev:1_1\"]},"
    "{\"id\":\"c3\",\"name\":\"Ben\",\"phone\":\"+19185550103\"}],"
    "\"dailyReportRecipients\":[\"c2\"],\"smsAlertRecipients\":[\"c1\",\"c2\",\"c3\"],\"serverSmsRecipients\":[],"
    "\"emailAlertRecipients\":[\"c2\"],\"adminEmailRecipients\":[\"c2\"],"
    "\"smsOptOut\":[\"+19185550103\"],\"emailOptOut\":[]}";

static void start() {
  serverClock = 1780000500.0;
  gConfigDirty = false;
  files.clear();
  unreadable.clear();
  writes = 0;
  configSavesNoted = 0;
  status = 0;
  answer.clear();
  notecard = Notecard();
  transmissions.clear();
  Serial.printed.clear();
  gConfig = ServerConfig();
  strlcpy(gConfig.serverName, "Tulsa, the shed by the gate", sizeof(gConfig.serverName));
  strlcpy(gConfig.serverFleet, "tankalarm-server", sizeof(gConfig.serverFleet));
  strlcpy(gConfig.clientFleet, "tankalarm-clients", sizeof(gConfig.clientFleet));
  strlcpy(gConfig.productUid, "com.example.somebody:tanks", sizeof(gConfig.productUid));
  strlcpy(gConfig.smsPrimary, "+19185550109", sizeof(gConfig.smsPrimary));
  strlcpy(gConfig.smsSecondary, "+15555555555", sizeof(gConfig.smsSecondary));  // the placeholder
  strlcpy(gConfig.dailyEmail, "reports@example.org", sizeof(gConfig.dailyEmail));
  strlcpy(gConfig.configPin, "4321", sizeof(gConfig.configPin));
  gConfig.dailyHour = 6;
  gConfig.dailyTzOffsetMinutes = -360;
  gConfig.dailyDstMode = localclock::US_DATES;
  gConfig.ftpEnabled = true;
  gConfig.ftpPort = 2121;
  strlcpy(gConfig.ftpHost, "nas.example.org", sizeof(gConfig.ftpHost));
  strlcpy(gConfig.ftpUser, "tanks", sizeof(gConfig.ftpUser));
  strlcpy(gConfig.ftpPass, "a password of some length", sizeof(gConfig.ftpPass));
  strlcpy(gConfig.ftpPath, "/backups/tulsa", sizeof(gConfig.ftpPath));
  strlcpy(gConfig.ftpsFingerprint, std::string(64, 'A').c_str(), sizeof(gConfig.ftpsFingerprint));
}

// --- The server's own settings, and the heartbeat ---

static void testSettingsFile() {
  static const char PATH[] = "/fs/server_config.json";
  start();
  CHECK(writeConfigFile(gConfig) && writes == 1 && configSavesNoted == 1);
  const std::string before = files[PATH];
  CHECK_TEXT(text(json(before)["dns"]), "[8,8,4,4]");  // the last of it
  CHECK_TEXT(text(json(before)["configPin"]), "\"4321\"");
  gConfig.dailyHour = 7;
  CHECK(writeConfigFile(gConfig));
  const std::string after = files[PATH];
  CHECK(before != after && before.size() == after.size());

  int written = 0, refused = 0;
  bool said = false;
  withEachRefused(
      [&]() {
        start();
        files[PATH] = before;
        gConfig.dailyHour = 7;
      },
      [&]() { said = writeConfigFile(gConfig); },
      [&](bool wasRefused) {
        CHECK_TEXT(files[PATH], said ? after : before);
        CHECK(writes == (said ? 1 : 0) && configSavesNoted == writes);
        CHECK(said || wasRefused);
        if (!said) CHECK(writeConfigFile(gConfig) && files[PATH] == after);  // the next try
        ++(said ? written : refused);
      });
  CHECK(written >= 2 && refused >= 30);

  start();
  mbedFS = nullptr;
  CHECK(!writeConfigFile(gConfig) && !saveServerHeartbeatEpoch(1780000000.0) && writes == 0);
  mbedFS = &fileSystem;
}

// The settings as they were saved, after a restart. What the file says of daylight saving time beside
// its setting is for firmware up to v2.5.0, whose page had a box that adds an hour: whether one has to
// be added just now. A file that such a version saved has the box alone. In a zone that changes its
// clocks it says no more than when somebody last thought of it, and the clock goes by itself from then on.
static void testSettingsComeBack() {
  using namespace localclock;
  static const char PATH[] = "/fs/server_config.json";
  const double summer = 1780000500.0, winter = 1798186800.0;  // 2026-05-28 and 2026-12-25
  struct Saved {
    int16_t zone;
    uint8_t daylight;
    double at;
    bool added;
  };
  const Saved saved[] = {{-360, US_DATES, summer, true},          {-360, US_DATES, winter, false},
                         {-360, US_DATES, 0.0, false},            {-360, STANDARD_ALL_YEAR, summer, false},
                         {-360, AHEAD_ALL_YEAR, winter, true},    {0, STANDARD_ALL_YEAR, summer, false},
                         {-600, STANDARD_ALL_YEAR, winter, false}, {330, AHEAD_ALL_YEAR, summer, true}};
  for (const Saved &was : saved) {
    start();
    gConfig.dailyTzOffsetMinutes = was.zone;
    gConfig.dailyDstMode = was.daylight;
    serverClock = was.at;
    CHECK(writeConfigFile(gConfig));
    const std::string file = files[PATH];
    CHECK(json(file)["dailyDstMode"] == was.daylight && json(file)["dailyDstEnabled"] == was.added);
    ServerConfig back;
    bool unread = true;
    CHECK(loadConfig(back, &unread) && !unread && !gConfigDirty);
    CHECK(back.dailyDstMode == was.daylight && back.dailyTzOffsetMinutes == was.zone && back.dailyHour == 6);
    CHECK(writeConfigFile(back));
    CHECK_TEXT(files[PATH], file);  // so all the rest is as it was, too
  }

  struct Old {
    int16_t zone;
    bool ticked;
    uint8_t daylight;
  };
  const Old old[] = {{-360, true, US_DATES},          {-360, false, US_DATES},          {-300, true, US_DATES},
                     {-540, false, US_DATES},         {-600, false, STANDARD_ALL_YEAR}, {-600, true, AHEAD_ALL_YEAR},
                     {0, false, STANDARD_ALL_YEAR},   {0, true, AHEAD_ALL_YEAR},        {60, true, AHEAD_ALL_YEAR}};
  for (const Old &was : old) {
    start();
    CHECK(writeConfigFile(gConfig));
    JsonDocument doc = json(files[PATH]);
    doc.remove("dailyDstMode");
    doc["dailyTzOffsetMinutes"] = was.zone;
    doc["dailyDstEnabled"] = was.ticked;
    for (int more = 0; more < 4; ++more) {
      if (more == 1) doc["dailyDstMode"] = 3;  // no setting that there is
      if (more == 2) doc["dailyDstMode"] = "2";
      if (more == 3) doc["dailyDstMode"] = nullptr;
      files[PATH] = text(doc);
      ServerConfig back;
      CHECK(loadConfig(back, nullptr) && back.dailyDstMode == was.daylight && back.dailyTzOffsetMinutes == was.zone);
    }
  }
  // A file without the box counts as one with a box that is not ticked.
  start();
  CHECK(writeConfigFile(gConfig));
  for (int zone : {-360, 60}) {
    JsonDocument doc = json(files[PATH]);
    doc.remove("dailyDstMode");
    doc.remove("dailyDstEnabled");
    doc["dailyTzOffsetMinutes"] = zone;
    files[PATH] = text(doc);
    ServerConfig back;
    CHECK(loadConfig(back, nullptr) && back.dailyDstMode == (zone == -360 ? US_DATES : STANDARD_ALL_YEAR));
  }

  // The daily backup: its switch and its time of day come back as they were saved, whatever the
  // switch for a backup after a save says, over plain FTP and over FTPS.
  for (int daily = 0; daily < 2; ++daily) {
    for (int onSave = 0; onSave < 2; ++onSave) {
      for (int ftps = 0; ftps < 2; ++ftps) {
        start();
        gConfig.ftpBackupDaily = daily != 0;
        gConfig.ftpBackupOnChange = onSave != 0;
        gConfig.ftpsEnabled = ftps != 0;
        gConfig.ftpBackupDailyHour = 23;
        gConfig.ftpBackupDailyMinute = 59;
        CHECK(writeConfigFile(gConfig));
        const std::string file = files[PATH];
        CHECK(json(file)["ftp"]["backupDaily"] == (daily != 0) && json(file)["ftp"]["backupDailyHour"] == 23 &&
              json(file)["ftp"]["backupDailyMinute"] == 59);
        ServerConfig back;
        CHECK(loadConfig(back, nullptr) && back.ftpBackupDaily == (daily != 0) && back.ftpBackupOnChange == (onSave != 0));
        CHECK(back.ftpsEnabled == (ftps != 0) && back.ftpBackupDailyHour == 23 && back.ftpBackupDailyMinute == 59);
        CHECK(writeConfigFile(back));
        CHECK_TEXT(files[PATH], file);

        // A file that names no such switch, as firmware up to v2.6.0 saved it (and as a restore
        // brings it from that firmware's backup): the daily backup is made where the server was to
        // back up by itself after a save, over plain FTP, where a backup takes seconds. Over FTPS
        // it holds the server for about ten minutes, and is not begun night after night until
        // someone ticks its box. Its time of day is the usual one.
        JsonDocument doc = json(file);
        doc["ftp"].remove("backupDaily");
        doc["ftp"].remove("backupDailyHour");
        doc["ftp"].remove("backupDailyMinute");
        files[PATH] = text(doc);
        const bool taken = onSave != 0 && ftps == 0;
        ServerConfig old;
        old.ftpsEnabled = ftps == 0;  // (what the struct held before: the file's own FTPS setting counts)
        CHECK(loadConfig(old, nullptr) && old.ftpBackupDaily == taken && old.ftpBackupOnChange == (onSave != 0));
        CHECK(old.ftpsEnabled == (ftps != 0));
        CHECK(old.ftpBackupDailyHour == FTP_DAILY_BACKUP_HOUR_DEFAULT && old.ftpBackupDailyMinute == FTP_DAILY_BACKUP_MINUTE_DEFAULT);
        // ... and the first save names it, so that the switches are set apart from then on: FTPS
        // that is turned on or off later changes nothing of it.
        CHECK(writeConfigFile(old));
        CHECK(json(files[PATH])["ftp"]["backupDaily"] == taken &&
              json(files[PATH])["ftp"]["backupDailyHour"] == FTP_DAILY_BACKUP_HOUR_DEFAULT);
        doc = json(files[PATH]);
        doc["ftp"]["ftpsEnabled"] = ftps == 0;
        files[PATH] = text(doc);
        ServerConfig turned;
        CHECK(loadConfig(turned, nullptr) && turned.ftpBackupDaily == taken && turned.ftpsEnabled == (ftps == 0));
      }
    }
  }
  // Every time of day comes back, midnight and a full hour too.
  static const uint8_t kTimes[][2] = {{0, 0}, {0, 30}, {5, 0}, {12, 7}, {23, 0}, {2, 0}};
  for (const uint8_t *time : kTimes) {
    start();
    gConfig.ftpBackupDaily = true;
    gConfig.ftpBackupDailyHour = time[0];
    gConfig.ftpBackupDailyMinute = time[1];
    CHECK(writeConfigFile(gConfig));
    CHECK(json(files[PATH])["ftp"]["backupDailyHour"] == time[0] && json(files[PATH])["ftp"]["backupDailyMinute"] == time[1]);
    ServerConfig back;
    CHECK(loadConfig(back, nullptr) && back.ftpBackupDaily);
    CHECK(back.ftpBackupDailyHour == time[0] && back.ftpBackupDailyMinute == time[1]);
  }
  // The usual time of day is 2:00, which the settings page's field and the Backup and Recovery
  // Guide name. A server's first settings have it, and no backup of either kind made unasked.
  CHECK(FTP_DAILY_BACKUP_HOUR_DEFAULT == 2 && FTP_DAILY_BACKUP_MINUTE_DEFAULT == 0);
  start();
  ServerConfig first;
  createDefaultConfig(first);
  CHECK(!first.ftpEnabled && !first.ftpBackupOnChange && !first.ftpBackupDaily);
  CHECK(first.ftpBackupDailyHour == 2 && first.ftpBackupDailyMinute == 0);
  CHECK(writeConfigFile(first));
  CHECK(json(files[PATH])["ftp"]["backupDaily"] == false && json(files[PATH])["ftp"]["backupDailyHour"] == 2 &&
        json(files[PATH])["ftp"]["backupDailyMinute"] == 0);
  ServerConfig firstBack;
  CHECK(loadConfig(firstBack, nullptr) && !firstBack.ftpBackupDaily && !firstBack.ftpBackupOnChange);
  CHECK(firstBack.ftpBackupDailyHour == 2 && firstBack.ftpBackupDailyMinute == 0);

  // A time of day that is none (a file changed by hand) gives the usual one, hour and minute.
  static const char *const kNoTime[] = {"\"backupDailyHour\":24,\"backupDailyMinute\":0",  "\"backupDailyHour\":4,\"backupDailyMinute\":60",
                                        "\"backupDailyHour\":-1,\"backupDailyMinute\":30", "\"backupDailyHour\":4,\"backupDailyMinute\":-1",
                                        "\"backupDailyHour\":\"4\",\"backupDailyMinute\":30", "\"backupDailyHour\":4",
                                        "\"backupDailyMinute\":30",                           "\"backupDailyHour\":null,\"backupDailyMinute\":30"};
  for (const char *time : kNoTime) {
    start();
    gConfig.ftpBackupDaily = true;
    gConfig.ftpBackupDailyHour = 4;
    gConfig.ftpBackupDailyMinute = 30;
    CHECK(writeConfigFile(gConfig));
    std::string file = files[PATH];
    const std::string saved = "\"backupDailyHour\":4,\"backupDailyMinute\":30";
    const size_t at = file.find(saved);
    CHECK(at != std::string::npos);
    if (at == std::string::npos) continue;
    file.replace(at, saved.size(), time);
    files[PATH] = file;
    ServerConfig back;
    CHECK(loadConfig(back, nullptr) && back.ftpBackupDaily);
    CHECK(back.ftpBackupDailyHour == FTP_DAILY_BACKUP_HOUR_DEFAULT && back.ftpBackupDailyMinute == FTP_DAILY_BACKUP_MINUTE_DEFAULT);
  }
}

static void testHeartbeat() {
  static const char PATH[] = "/fs/server_heartbeat.json";
  int written = 0, refused = 0;
  bool said = false;
  withEachRefused(
      [&]() {
        start();
        files[PATH] = "{\"epoch\":1780000000}";
      },
      [&]() { said = saveServerHeartbeatEpoch(1780003600.0); },
      [&](bool wasRefused) {
        CHECK_TEXT(files[PATH], said ? "{\"epoch\":1780003600}" : "{\"epoch\":1780000000}");
        CHECK(said || wasRefused);
        ++(said ? written : refused);
      });
  CHECK(written >= 2 && refused >= 2);
  start();
  CHECK(!saveServerHeartbeatEpoch(0.0) && writes == 0);
}

// --- A request ---

struct Request {
  bool read = false;
  String method, path, body;
  size_t length = 0;
  bool tooLarge = false;
  char session[17] = "";
};
static Request request(EthernetClient &client, unsigned long headersMs) {
  Request r;
  r.read = readHttpRequest(client, headersMs, r.method, r.path, r.body, r.length, r.tooLarge, r.session,
                           sizeof(r.session));
  return r;
}
static Request request(const std::string &sent) {
  EthernetClient client;
  client.request = sent;
  return request(client, 5000);
}
static std::string post(const std::string &body) {
  return "POST /api/contacts?x=1 HTTP/1.1\r\nHost: server\r\nCookie: a=b; tankalarm_session=0123456789abcdef\r\n"
         "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}
static std::string plain(const String &value) { return std::string(value.length() > 0 ? value.c_str() : "", value.length()); }

static void testRequest() {
  start();
  const std::string body = "{\"pin\":\"4321\",\"smsAlertRecipients\":[\"c1\",\"c2\"],\"dailyReportRecipients\":[\"c1\"]}";
  Request r = request(post(body));
  CHECK(r.read && !r.tooLarge && r.length == body.size());
  CHECK_TEXT(plain(r.method) + " " + plain(r.path) + " " + r.session, "POST /api/contacts?x=1 0123456789abcdef");
  CHECK_TEXT(plain(r.body), body);
  r = request("GET /api/clients HTTP/1.1\r\nX-Session: fedcba9876543210\r\n\r\n");
  CHECK(r.read && r.body.length() == 0);
  CHECK_TEXT(plain(r.path) + " " + r.session, "/api/clients fedcba9876543210");
  // One that is too large is not read; one that is as large as may be is.
  r = request(post(std::string(MAX_HTTP_BODY_BYTES + 1, 'x')));
  CHECK(r.read && r.tooLarge && r.body.length() == 0);
  r = request(post(std::string(MAX_HTTP_BODY_BYTES - 1, 'x')));
  CHECK(r.read && !r.tooLarge && r.body.length() == MAX_HTTP_BODY_BYTES - 1);
  CHECK(!request("GET\r\n\r\n").read && !request("GET " + std::string(600, 'a') + " HTTP/1.1\r\n\r\n").read);
  // Without a whole first line there is no page asked for that could be "Not Found".
  for (const char *part : {"", "GET /api/clients", "GET /api/clients HTTP/1.1", "GET /api/clients HTTP/1.1\r", "\r\n\r\n"}) {
    CHECK(!request(part).read);
  }
  // With one there is, also when the browser goes away in the middle of the rest.
  CHECK(request("GET /api/clients HTTP/1.1\r\nHost: ser").read);
  // One that says no more while its connection is open holds up loop() for the headers' time, and
  // what comes within that time counts.
  for (unsigned long headersMs : {1000UL, 3210UL, 5000UL}) {
    const auto reads = [&](const char *first, const char *rest, unsigned long afterMs) {
      EthernetClient client;
      client.stays = true;
      client.request = first;
      client.rest = rest;
      client.restAtMs = hostMillis + afterMs;
      return request(client, headersMs);
    };
    const char *const SESSION = "ver\r\nX-Session: fedcba9876543210\r\n\r\n";
    unsigned long before = hostMillis;
    CHECK(!reads("GET", "", 0).read && hostMillis - before == headersMs);
    before = hostMillis;
    r = reads("GET /api/clients HTTP/1.1\r\nHost: ser", "", 0);
    CHECK(r.read && r.session[0] == '\0' && hostMillis - before == headersMs);
    before = hostMillis;
    r = reads("GET /api/clients HTTP/1.1\r\nHost: ser", SESSION, headersMs - 1);
    CHECK(r.read && hostMillis - before == headersMs - 1);
    CHECK_TEXT(r.session, "fedcba9876543210");
    r = reads("GET /api/clients HTTP/1.1\r\nHost: ser", SESSION, headersMs);
    CHECK(r.read && r.session[0] == '\0');
  }

  // A character that found no memory was left out, and the page's list was saved without a contact.
  int whole = 0, refused = 0;
  withEachRefused([&]() { start(); }, [&]() { r = request(post(body)); },
                  [&](bool wasRefused) {
                    if (r.read && r.body.length() > 0) {
                      CHECK_TEXT(plain(r.body), body);
                      ++whole;
                    } else {
                      CHECK(wasRefused && !r.read);
                      ++refused;
                    }
                  });
  CHECK(whole >= 3 && refused >= 3);
}

// --- What a page shows and saves back ---

static void testContactsPage() {
  EthernetClient client;
  start();
  files[CONTACTS_PATH] = CONTACTS;
  handleContactsGet(client);
  const std::string wanted = answer;
  CHECK(status == 200);
  CHECK_TEXT(text(json(wanted)["contacts"]), text(json(CONTACTS)["contacts"]));
  CHECK_TEXT(text(json(wanted)["dailySchedule"]), "{\"hour\":6,\"minute\":0,\"tzOffsetMinutes\":-360,\"dstMode\":2}");
  CHECK_TEXT(text(json(wanted)["sites"]), "[\"North field\"]");
  int whole = 0, refused = 0;
  withEachRefused(
      [&]() {
        start();
        files[CONTACTS_PATH] = CONTACTS;
      },
      [&]() { handleContactsGet(client); },
      [&](bool wasRefused) {
        if (status == 200) {
          CHECK_TEXT(answer, wanted);
          ++whole;
        } else {
          CHECK(wasRefused && status == 503);
          ++refused;
        }
      });
  CHECK(whole >= 2 && refused >= 10);
}

static void testReportFormat() {
  static const char PATH[] = "/fs/email_format.json";
  const std::string own = "{\"emailSubject\":\"Tanks of the Tulsa district, {date}\",\"companyName\":\"Example Oil\","
                          "\"includeDate\":true,\"dateFormat\":\"iso\",\"useColors\":false}";
  EthernetClient client;
  // None is stored, or one that is none: the page starts with the usual one.
  start();
  handleEmailFormatGet(client);
  const std::string usual = answer;
  CHECK(status == 200 && json(usual)["emailSubject"] == "Daily Sensor Summary - {date}" && json(usual)["useDividers"] == true);
  for (const char *none : {"{\"emailSubject\":\"Tan", "[1,2]", "7"}) {
    start();
    files[PATH] = none;
    handleEmailFormatGet(client);
    CHECK(status == 200);
    CHECK_TEXT(answer, usual);
  }
  // One that is there and does not read just now: the page is not given the usual one in its place,
  // which its next save would write over it.
  start();
  files[PATH] = own;
  unreadable.insert(PATH);
  handleEmailFormatGet(client);
  CHECK(status == 503);
  unreadable.clear();
  handleEmailFormatGet(client);
  CHECK(status == 200);
  CHECK_TEXT(answer, own);

  int whole = 0, refused = 0;
  for (int stored = 0; stored < 2; ++stored) {
    withEachRefused(
        [&]() {
          start();
          if (stored) files[PATH] = own;
        },
        [&]() { handleEmailFormatGet(client); },
        [&](bool wasRefused) {
          if (status == 200) {
            CHECK_TEXT(answer, stored ? own : usual);
            ++whole;
          } else {
            CHECK(wasRefused && status == 503);
            ++refused;
          }
        });
  }
  CHECK(whole >= 4 && refused >= 6);

  // A save: all of it, or the one before stays and the page is told.
  start();
  handleEmailFormatPost(client, String(("{\"pin\":\"4321\"," + own.substr(1)).c_str()));
  CHECK(status == 200);
  CHECK_TEXT(files[PATH], own);
  handleEmailFormatPost(client, String("{\"pin\":\"1111\",\"emailSubject\":\"Other\"}"));
  CHECK_TEXT(files[PATH], own);
  int saved = 0;
  refused = 0;
  String body;
  withEachRefused(
      [&]() {
        start();
        files[PATH] = usual;
        body = ("{\"pin\":\"4321\"," + own.substr(1)).c_str();
      },
      [&]() { handleEmailFormatPost(client, body); },
      [&](bool wasRefused) {
        CHECK_TEXT(files[PATH], status == 200 ? own : usual);
        CHECK(status == 200 || wasRefused);
        ++(status == 200 ? saved : refused);
      });
  CHECK(saved >= 2 && refused >= 5);
}

// --- Texts ---

static void testTexts() {
  static const char MESSAGE[] = "North field #1 high alarm: 112.4 in";
  const auto textTo = [&](const char *number) {
    return "{\"message\":\"" + std::string(MESSAGE) + "\",\"to\":\"" + number + "\"}";
  };
  start();
  files[CONTACTS_PATH] = CONTACTS;
  bool failed = true;
  charger::Texted texted = {};
  CHECK(sendSmsAlert(MESSAGE, "dev:1_1", "smsAlertRecipients", &failed, &texted) == 2);  // Ben has replied STOP
  CHECK(!failed && texted.count == 2);
  CHECK(notecard.texts.size() == 2);
  CHECK_TEXT(notecard.texts[0], textTo("+19185550101"));
  CHECK_TEXT(notecard.texts[1], textTo("+19185550102"));
  // One without its words, or without its number, was handed to the Notecard and counted as sent. What
  // was left out for want of memory goes with the next try, and to nobody a second time.
  int all = 0, fewer = 0, told = 0, others = 0;
  uint8_t sent = 0;
  withEachRefused(
      [&]() {
        start();
        files[CONTACTS_PATH] = CONTACTS;
        texted = charger::Texted();
      },
      [&]() { sent = sendSmsAlert(MESSAGE, "dev:1_1", "smsAlertRecipients", &failed, &texted); },
      [&](bool wasRefused) {
        CHECK(sent == notecard.texts.size());
        for (const std::string &one : notecard.texts) {
          // The last is the number in the settings, for a server whose contacts do not read.
          CHECK(one == textTo("+19185550101") || one == textTo("+19185550102") || one == textTo("+19185550109"));
        }
        CHECK(sent == 2 || wasRefused);
        CHECK(failed == (sent < 2));
        ++(sent == 2 ? all : fewer);
        int leftOut = 0;
        for (const std::string &line : transmissions) {
          if (line == "sms error: No memory for the message") ++leftOut;
        }
        told += leftOut;
        // Without memory for the first one, the second goes out all the same.
        if (leftOut == 1 && sent == 1 && notecard.texts[0] == textTo("+19185550102")) ++others;
        sendSmsAlert(MESSAGE, "dev:1_1", "smsAlertRecipients", &failed, &texted);
        CHECK(!failed);
        for (const char *number : {"+19185550101", "+19185550102"}) {
          CHECK(std::count(notecard.texts.begin(), notecard.texts.end(), textTo(number)) == 1);
        }
      });
  CHECK(all >= 2 && fewer >= 5 && told >= 3 && others >= 2);
  // Who has the text is known by the number, however it is written by the next try.
  for (const char *phone : {"(918) 555-0101", "1 918 555 0101", "918.555.0101", "+19185550111", "+9185550101"}) {
    start();
    files[CONTACTS_PATH] = CONTACTS;
    texted = charger::Texted();
    CHECK(sendSmsAlert(MESSAGE, "dev:1_1", "smsAlertRecipients", &failed, &texted) == 2);
    std::string rewritten = CONTACTS;
    rewritten.replace(rewritten.find("+19185550101"), 12, phone);
    files[CONTACTS_PATH] = rewritten;
    const uint8_t again = samePhoneNumber(phone, "+19185550101") ? 0 : 1;
    CHECK(sendSmsAlert(MESSAGE, "dev:1_1", "smsAlertRecipients", &failed, &texted) == again && !failed);
    CHECK(notecard.texts.size() == 2U + again && (again == 0 || notecard.texts[2] == textTo(phone)));
    CHECK(again == (phone[0] == '+' ? 1 : 0));
  }

  int one = 0, none = 0;
  bool said = false;
  withEachRefused([&]() { start(); }, [&]() { said = sendSingleSms("+19185550102", MESSAGE); },
                  [&](bool wasRefused) {
                    CHECK(notecard.texts.size() == (said ? 1U : 0U) && (said || wasRefused));
                    if (said) CHECK_TEXT(notecard.texts[0], textTo("+19185550102"));
                    ++(said ? one : none);
                  });
  CHECK(one >= 2 && none >= 2);
  start();
  CHECK(!sendSingleSms("+15555555555", MESSAGE) && !sendSingleSms("+19185550102", "") && notecard.texts.empty());
}

// --- A sensor's calibration, here and in its client ---

static const char LOG_PATH[] = "/fs/calibration_log.txt";
static const char CALIBRATIONS_PATH[] = "/fs/calibration_data.txt";

// What a server has of its calibrations: the start of each case.
struct Calibrated {
  std::map<std::string, std::string> files;
  std::vector<SensorCalibration> calibrations;
  std::vector<ClientConfigSnapshot> configs;
};
static Calibrated held() {
  Calibrated now;
  now.files = files;
  now.calibrations.assign(gSensorCalibrations, gSensorCalibrations + gSensorCalibrationCount);
  now.configs.assign(gClientConfigs, gClientConfigs + gClientConfigCount);
  return now;
}
static void startWith(const Calibrated &before) {
  start();
  files = before.files;
  failing.clear();
  configsSent.clear();
  serverLog.clear();
  notecardFails = false;
  gStored[STORE_CLIENT_CONFIGS] = gStored[STORE_CALIBRATION] = TANKALARM_STORED_READ;
  std::copy(before.calibrations.begin(), before.calibrations.end(), gSensorCalibrations);
  gSensorCalibrationCount = (uint8_t)before.calibrations.size();
  std::copy(before.configs.begin(), before.configs.end(), gClientConfigs);
  gClientConfigCount = (uint8_t)before.configs.size();
  configsFile = before.configs;
}
static void restart() {
  gStored[STORE_CALIBRATION] = readCalibrationData();
  CHECK(gStored[STORE_CALIBRATION] == TANKALARM_STORED_READ);
  std::copy(configsFile.begin(), configsFile.end(), gClientConfigs);
  gClientConfigCount = (uint8_t)configsFile.size();
}

// The client in the north answers for the configuration that it was sent last (handleConfigAck()).
static void clientSays(const char *word) {
  gClientConfigs[0].pendingDispatch = false;
  gClientConfigs[0].dispatchAttempts = 0;
  strlcpy(gClientConfigs[0].lastAckStatus, word, sizeof(gClientConfigs[0].lastAckStatus));
  configsFile[0] = gClientConfigs[0];
}

static std::string readingOf(const char *uid, int sensor, float mA, float level) {
  return "{\"pin\":\"4321\",\"clientUid\":\"" + std::string(uid) + "\",\"sensorIndex\":" + std::to_string(sensor) +
         ",\"sensorReading\":" + std::to_string(mA) + ",\"verifiedLevelInches\":" + std::to_string(level) + "}";
}
static std::string resetOf(const char *uid, int sensor) {
  return "{\"pin\":\"4321\",\"clientUid\":\"" + std::string(uid) + "\",\"sensorIndex\":" + std::to_string(sensor) + "}";
}
// Its answer, with its status in front
static std::string enter(const std::string &body) {
  EthernetClient client;
  handleCalibrationPost(client, String(body.c_str()));
  return std::to_string(status) + " " + answer;
}
static std::string reset(const std::string &body) {
  EthernetClient client;
  handleCalibrationDelete(client, String(body.c_str()));
  return std::to_string(status) + " " + answer;
}

// Whether a configuration gives the sensor a learned calibration, and all of it
static bool gives(const std::string &config, int sensor) {
  const JsonDocument doc = json(config);
  for (JsonObjectConst one : doc["sensors"].as<JsonArrayConst>()) {
    if (one["number"] == sensor) {
      int keys = 0;
      for (const char *key : {"calHasCal", "calSlope", "calOffset", "calTempCoef", "calTempF", "calVersion"}) {
        if (!one[key].isNull()) ++keys;
      }
      CHECK(keys == 0 || (keys == 6 && one["calHasCal"] == true));
      return keys != 0;
    }
  }
  CHECK(false);
  return false;
}
// Whether the server has one for it: in memory, and in the file, each told apart from the other
static bool learned(const char *uid, int sensor) {
  const SensorCalibration *cal = findSensorCalibration(uid, (uint8_t)sensor);
  return cal && cal->hasLearnedCalibration;
}
static bool saved(const char *uid, int sensor) {
  const std::string start = "\n" + std::string(uid) + "\t" + std::to_string(sensor) + "\t";
  const std::string text = "\n" + files[CALIBRATIONS_PATH];
  const size_t at = text.find(start);
  if (at == std::string::npos) return false;
  const std::string line = text.substr(at + 1, text.find('\n', at + 1) - at - 1);
  size_t field = 0;
  for (int i = 0; i < 6; ++i) field = line.find('\t', field) + 1;  // the seventh says so
  return line[field] == '1';
}
static int readings(const char *uid, int sensor) {
  const std::string start = "\n" + std::string(uid) + "\t" + std::to_string(sensor) + "\t";
  const std::string text = "\n" + files[LOG_PATH];
  int count = 0;
  for (size_t at = text.find(start); at != std::string::npos; at = text.find(start, at + 1)) ++count;
  return count;
}

static const char NORTH[] = "dev:000000000000001", SOUTH[] = "dev:000000000000002";

// The client in the north has three sensors: the first two have a calibration, the third one reading.
// This server holds no configuration of the one in the south.
static Calibrated calibratedServer() {
  startWith(Calibrated());
  gSensorRecordCount = 0;
  for (int i = 0; i < 4; ++i) {
    SensorRecord &record = gSensorRecords[gSensorRecordCount++];
    memset(&record, 0, sizeof(record));
    strlcpy(record.clientUid, i < 3 ? NORTH : SOUTH, sizeof(record.clientUid));
    record.sensorIndex = (uint8_t)(i < 3 ? i + 1 : 1);
  }
  const JsonDocument config = json(
      "{\"site\":\"North field\",\"sensors\":[{\"number\":1,\"name\":\"Diesel\"},{\"number\":2,\"name\":\"Water, "
      "the tank behind the shed\"},{\"number\":3,\"name\":\"Brine\"}]}");
  CHECK(dispatchClientConfig(NORTH, config.as<JsonVariantConst>()) == ConfigDispatchStatus::Ok);
  for (int sensor = 1; sensor <= 3; ++sensor) {
    CHECK_TEXT(enter(readingOf(NORTH, sensor, 4.5f, 10.0f)), "200 Calibration entry saved");
    if (sensor < 3) CHECK_TEXT(enter(readingOf(NORTH, sensor, 12.5f, 90.0f)), "200 Calibration entry saved");
  }
  CHECK_TEXT(enter(readingOf(SOUTH, 1, 8.0f, 40.0f)), "200 Calibration entry saved");
  CHECK_TEXT(enter(readingOf(SOUTH, 1, 16.0f, 120.0f)), "200 Calibration entry saved");
  CHECK(learned(NORTH, 1) && learned(NORTH, 2) && !learned(NORTH, 3) && learned(SOUTH, 1));
  CHECK(saved(NORTH, 1) && saved(NORTH, 2) && !saved(NORTH, 3) && saved(SOUTH, 1));
  const std::string stored = gClientConfigs[0].payload;
  CHECK(configsSent.size() == 3 && configsSent.back() == stored);  // with the first, and at each line
  CHECK(gives(stored, 1) && gives(stored, 2) && !gives(stored, 3));
  const JsonDocument sent = json(stored);
  CHECK(fabs(sent["sensors"][0]["calSlope"].as<float>() - 10.0f) < 1e-4f);
  CHECK(fabs(sent["sensors"][0]["calOffset"].as<float>() + 35.0f) < 1e-3f);
  clientSays("applied");
  return held();
}

static void testCalibrationReset() {
  const Calibrated before = calibratedServer();
  const std::string body = resetOf(NORTH, 1);
  // The others keep theirs, whatever becomes of the first one's.
  const auto othersStay = [&]() {
    CHECK(learned(NORTH, 2) && saved(NORTH, 2) && learned(SOUTH, 1) && saved(SOUTH, 1));
    CHECK(readings(NORTH, 2) == 2 && readings(NORTH, 3) == 1 && readings(SOUTH, 1) == 2);
    CHECK(gives(gClientConfigs[0].payload, 2));
    for (const std::string &config : configsSent) CHECK(gives(config, 2) && !gives(config, 1));
  };
  const auto isReset = [&]() {
    othersStay();
    CHECK(!learned(NORTH, 1) && !saved(NORTH, 1) && readings(NORTH, 1) == 0);
    CHECK(configsSent.size() == 1 && !gives(gClientConfigs[0].payload, 1) && gClientConfigs[0].pendingDispatch);
  };
  const auto asBefore = [&](int readingsLeft) {
    othersStay();
    CHECK(learned(NORTH, 1) && saved(NORTH, 1) && readings(NORTH, 1) == readingsLeft);
    CHECK(findSensorCalibration(NORTH, 1)->learnedSlope == before.calibrations[0].learnedSlope);
    CHECK(findSensorCalibration(NORTH, 1)->entryCount == 2);
    CHECK(configsSent.empty() && gives(gClientConfigs[0].payload, 1));
  };

  startWith(before);
  CHECK_TEXT(reset(body), "200 Calibration reset for sensor 1, removed 2 log entries");
  isReset();
  // Once more, when the client uses it: there is nothing left to tell.
  clientSays("applied");
  CHECK_TEXT(reset(body), "200 Calibration reset for sensor 1");
  CHECK(configsSent.size() == 1 && !gClientConfigs[0].pendingDispatch);
  // It refused it, or it never came and the tries are over: it still has the line, and is told again.
  for (const char *word : {"rejected", ""}) {
    clientSays(word);
    configsSent.clear();
    CHECK_TEXT(reset(body), "200 Calibration reset for sensor 1");
    isReset();
  }
  // Firmware up to 2.3.1 left the answer to the configuration before beside one that still waits.
  clientSays("applied");
  gClientConfigs[0].pendingDispatch = true;
  configsSent.clear();
  CHECK_TEXT(reset(body), "200 Calibration reset for sensor 1");
  isReset();

  // Its save fails: nothing is reset, and the next try does all of it, a restart in between or not.
  // One that says so although it did write is found out by that restart.
  static const char KEPT[] = "500 The readings of this sensor are deleted, but its calibration could not be reset and "
                             "stays in use. Press Reset again in a minute.";
  for (int restarted = 0; restarted < 2; ++restarted) {
    for (int written = 0; written < 2; ++written) {
      startWith(before);
      failing[CALIBRATIONS_PATH] = written != 0;
      CHECK_TEXT(reset(body), KEPT);
      if (!written) asBefore(0);
      CHECK(learned(NORTH, 1) && configsSent.empty());
      failing.clear();
      if (restarted) restart();
      CHECK(learned(NORTH, 1) == !(restarted && written));
      CHECK_TEXT(reset(body), "200 Calibration reset for sensor 1");
      isReset();
    }
  }
  startWith(before);
  failing[LOG_PATH] = false;
  CHECK_TEXT(reset(body), "500 Failed to rewrite the calibration log; calibration not reset");
  asBefore(2);
  // The Notecard takes no configuration now: it goes out later, from dispatchPendingConfigs().
  startWith(before);
  notecardFails = true;
  CHECK_TEXT(reset(body), "200 Calibration reset for sensor 1, removed 2 log entries");
  CHECK(configsSent.empty() && !gives(gClientConfigs[0].payload, 1) && gClientConfigs[0].pendingDispatch);
  // It takes this one in the place of one that still waited.
  startWith(before);
  gLastConfigPurgeCount = 1;
  CHECK_TEXT(reset(body), "200 Calibration reset for sensor 1, removed 2 log entries");
  isReset();
  gLastConfigPurgeCount = 0;
  // Stored calibrations or configurations that do not read just now
  for (const uint8_t store : {STORE_CALIBRATION, STORE_CLIENT_CONFIGS}) {
    startWith(before);
    gStored[store] = TANKALARM_STORED_UNREAD;
    CHECK(reset(body).substr(0, 4) == "503 " && enter(readingOf(NORTH, 3, 12.5f, 90.0f)).substr(0, 4) == "503 ");
    asBefore(2);
  }

  // Without memory for one thing or another, now and at the next try after it: with and without a
  // restart in between.
  int whole = 0, nothing = 0, readingsOnly = 0, notTold = 0;
  for (int restarted = 0; restarted < 2; ++restarted) {
    EthernetClient client;
    String request;
    withEachRefused(
        [&]() {
          startWith(before);
          request = body.c_str();
        },
        [&]() { handleCalibrationDelete(client, request); },
        [&](bool wasRefused) {
          if (status == 200) {
            isReset();
            ++whole;
          } else if (std::to_string(status) + " " + answer == KEPT) {
            asBefore(0);
            ++readingsOnly;
          } else if (answer.find("Calibration reset, but the client could not be told: ") == 0) {
            othersStay();
            CHECK(!learned(NORTH, 1) && !saved(NORTH, 1) && readings(NORTH, 1) == 0);
            CHECK(configsSent.empty() && gives(gClientConfigs[0].payload, 1));
            CHECK(serverLog.size() == 1 && serverLog[0] == std::string("Calibration not sent to client ") + NORTH);
            ++notTold;
          } else {
            CHECK(status == 400 || answer.find("; calibration not reset") != std::string::npos);
            asBefore(2);
            ++nothing;
          }
          CHECK(status == 200 || wasRefused);
          const bool told = !configsSent.empty();
          if (told) clientSays("applied");
          if (restarted) restart();
          CHECK(reset(body).substr(0, 4) == "200 ");
          if (told) gClientConfigs[0].pendingDispatch = true;  // (as isReset() asks for it)
          isReset();
        });
  }
  CHECK(whole >= 50 && nothing >= 100 && readingsOnly >= 2 && notTold >= 100);

  // Nothing to tell a client: the sensor has one reading, or this server holds no configuration of it.
  startWith(before);
  CHECK_TEXT(reset(resetOf(NORTH, 3)), "200 Calibration reset for sensor 3, removed 1 log entries");
  CHECK_TEXT(reset(resetOf(SOUTH, 1)), "200 Calibration reset for sensor 1, removed 2 log entries");
  CHECK(configsSent.empty() && !learned(SOUTH, 1) && !saved(SOUTH, 1) && learned(NORTH, 1) && saved(NORTH, 1));
  // One that this server has lost, and that the client still has
  startWith(before);
  files.erase(LOG_PATH);
  gSensorCalibrationCount = 0;
  CHECK_TEXT(reset(body), "200 Calibration reset for sensor 1");
  CHECK(configsSent.size() == 1 && !gives(configsSent[0], 1));
  // No such sensor, and not with this PIN
  startWith(before);
  CHECK_TEXT(reset(resetOf(SOUTH, 2)), "404 Unknown client/sensor");
  answer.clear();
  reset("{\"pin\":\"1111\"," + body.substr(14));
  CHECK(answer.empty());
  asBefore(2);
}

static void testCalibrationEntry() {
  const Calibrated before = calibratedServer();
  static const char USED[] = "200 Calibration entry saved";
  static const char NOT_USED[] = "200 Calibration entry saved, but not used yet: the calibration log could not be read. "
                                 "The next reading of this sensor brings both in.";
  static const char NOT_STORED[] = "200 Calibration entry saved, but the new calibration could not be stored: a restart "
                                   "of the server brings back the one before. The next reading of this sensor stores it.";
  static const char NOT_TOLD[] = "200 Calibration entry saved, but the client could not be told: its alarms go by the "
                                 "calibration that it had. Open its configuration and press Save Configuration to Device.";
  // The third sensor's second reading gives it a calibration.
  const std::string body = readingOf(NORTH, 3, 12.5f, 90.0f);
  int used = 0, notUsed = 0, notTold = 0, notSaved = 0;
  EthernetClient client;
  String request;
  withEachRefused(
      [&]() {
        startWith(before);
        request = body.c_str();
      },
      [&]() { handleCalibrationPost(client, request); },
      [&](bool wasRefused) {
        const std::string said = std::to_string(status) + " " + answer;
        const bool now = learned(NORTH, 3), stored = saved(NORTH, 3);
        CHECK(learned(NORTH, 1) && saved(NORTH, 1) && readings(NORTH, 1) == 2);
        CHECK(readings(NORTH, 3) == (status == 200 ? 2 : 1));
        CHECK((serverLog.size() == 1) == (said == NOT_TOLD));
        if (said == USED || said == "200 ") {  // the page has words of its own for an answer without any
          CHECK(now && stored && configsSent.size() == 1 && gives(configsSent[0], 3));
          ++used;
        } else if (said == NOT_USED) {
          CHECK(!now && !stored && configsSent.empty() && findSensorCalibration(NORTH, 3)->entryCount == 1);
          ++notUsed;
        } else if (said == NOT_TOLD) {
          CHECK(now && configsSent.empty() && !gives(gClientConfigs[0].payload, 3));
          ++notTold;
        } else {
          CHECK(status == 400 && !now && !stored && configsSent.empty());
          ++notSaved;
        }
        CHECK(said == USED || wasRefused);
        // The next reading makes up for whatever this one lacked.
        configsSent.clear();
        CHECK_TEXT(enter(readingOf(NORTH, 3, 20.5f, 170.0f)), USED);
        CHECK(learned(NORTH, 3) && saved(NORTH, 3) && configsSent.size() == 1 && gives(configsSent[0], 3) && gives(configsSent[0], 1));
      });
  CHECK(used >= 5 && notUsed >= 20 && notTold >= 50 && notSaved >= 5);
  // The log does not read when the figures are fitted from it, or they cannot be written.
  startWith(before);
  unreadable.insert(LOG_PATH);
  CHECK_TEXT(enter(body), NOT_USED);
  CHECK(configsSent.empty() && !learned(NORTH, 3));
  startWith(before);
  failing[CALIBRATIONS_PATH] = false;
  CHECK_TEXT(enter(body), NOT_STORED);
  restart();
  CHECK(!learned(NORTH, 3) && gives(gClientConfigs[0].payload, 3));
  failing.clear();
  CHECK_TEXT(enter(body), USED);
  CHECK(learned(NORTH, 3) && saved(NORTH, 3) && configsSent.size() == 2);

  // A reading that leaves none where the client was given one, as the log is gone: the client hears
  // of it, with the next one if not with this.
  int heard = 0, later = 0;
  const std::string first = readingOf(NORTH, 1, 8.0f, 45.0f);
  withEachRefused(
      [&]() {
        startWith(before);
        files.erase(LOG_PATH);
        request = first.c_str();
      },
      [&]() { handleCalibrationPost(client, request); },
      [&](bool) {
        if (configsSent.empty()) {
          CHECK(gives(gClientConfigs[0].payload, 1));
          enter(first);
          ++later;
        } else {
          ++heard;
        }
        CHECK(!learned(NORTH, 1) && !saved(NORTH, 1));
        CHECK(configsSent.size() == 1 && !gives(configsSent[0], 1) && gives(configsSent[0], 2));
      });
  CHECK(heard >= 10 && later >= 60);

  // As many sensors as there is room for: one more is not taken, until one of them is reset.
  startWith(before);
  while (gSensorCalibrationCount < MAX_CALIBRATION_SENSORS) {
    SensorCalibration &cal = gSensorCalibrations[gSensorCalibrationCount];
    memset(&cal, 0, sizeof(cal));
    snprintf(cal.clientUid, sizeof(cal.clientUid), "dev:10000000000%04d", (int)gSensorCalibrationCount);
    cal.sensorIndex = 1;
    cal.entryCount = 1;
    ++gSensorCalibrationCount;
  }
  gSensorCalibrations[MAX_CALIBRATION_SENSORS - 1].entryCount = 0;  // in use, whatever its count says
  gSensorCalibrations[MAX_CALIBRATION_SENSORS - 1].hasLearnedCalibration = true;
  const std::string log = files[LOG_PATH];
  SensorCalibration *const second = findSensorCalibration(NORTH, 2);
  gSensorRecords[1].sensorIndex = 4;  // a new one
  CHECK_TEXT(enter(readingOf(NORTH, 4, 4.5f, 10.0f)),
             "409 Not saved: the server has no room for the calibration of one more sensor. Reset one that is no longer "
             "needed, then enter this reading again.");
  CHECK(files[LOG_PATH] == log && !findSensorCalibration(NORTH, 4));
  CHECK_TEXT(enter(readingOf(NORTH, 3, 12.5f, 90.0f)), "200 Calibration entry saved");  // one that has its place
  CHECK(reset(resetOf(NORTH, 2)).substr(0, 4) == "200 ");
  CHECK_TEXT(enter(readingOf(NORTH, 4, 4.5f, 10.0f)), "200 Calibration entry saved");
  CHECK(findSensorCalibration(NORTH, 4) == second && second->entryCount == 1);
  CHECK(!findSensorCalibration(NORTH, 2) && gSensorCalibrationCount == MAX_CALIBRATION_SENSORS);
  CHECK(learned(NORTH, 1) && learned(SOUTH, 1) && readings(NORTH, 4) == 1);

  // The longest figures there are leave each sensor a line of its own in the file.
  startWith(before);
  SensorCalibration &longest = *findSensorCalibration(NORTH, 1);
  strlcpy(longest.clientUid, ("dev:" + std::string(43, '9')).c_str(), sizeof(longest.clientUid));
  longest.sensorIndex = longest.entryCount = longest.tempEntryCount = 255;
  longest.learnedSlope = longest.learnedOffset = longest.learnedTempCoef = -FLT_MAX;
  longest.lastCalibrationEpoch = CALIBRATION_TIMESTAMP_MAX;
  longest.hasTempCompensation = true;
  const SensorCalibration was = longest;
  CHECK(saveCalibrationData());
  restart();
  CHECK(gSensorCalibrationCount == before.calibrations.size() && learned(NORTH, 2) && learned(SOUTH, 1));
  const SensorCalibration *const back = findSensorCalibration(was.clientUid, 255);
  CHECK(back && back->learnedSlope == was.learnedSlope && back->learnedOffset == was.learnedOffset);
  CHECK(back && back->learnedTempCoef == was.learnedTempCoef && back->lastCalibrationEpoch == was.lastCalibrationEpoch);
  CHECK(back && back->entryCount == 255 && back->tempEntryCount == 255 && back->hasTempCompensation);
}

// --- A client's configuration that comes in ---

static void testConfigPost() {
  startWith(Calibrated());
  const JsonDocument first = json("{\"site\":\"North field\",\"sensors\":[{\"number\":1},{\"number\":2},{\"number\":4}],\"snh\":5}");
  CHECK(dispatchClientConfig(NORTH, first.as<JsonVariantConst>()) == ConfigDispatchStatus::Ok);
  const Calibrated before = held();
  const std::string stored = before.configs[0].payload;
  const auto bodyWith = [](const std::string &sensors) {
    return "{\"pin\":\"4321\",\"client\":\"" + std::string(NORTH) + "\",\"config\":{\"site\":\"North field, by the road\"," +
           "\"sensors\":[" + sensors + "]}}";
  };
  EthernetClient client;
  String request;

  // From a file that is older than the mark: taken with the mark, or not at all.
  const std::string older = bodyWith("{\"number\":1},{\"number\":4}");
  const std::string wanted = "{\"site\":\"North field, by the road\",\"sensors\":[{\"number\":1},{\"number\":4}],\"snh\":5}";
  int taken = 0, refused = 0;
  withEachRefused(
      [&]() {
        startWith(before);
        request = older.c_str();
      },
      [&]() { handleConfigPost(client, request); },
      [&](bool wasRefused) {
        if (status == 200) {
          CHECK_TEXT(gClientConfigs[0].payload, wanted);
          CHECK(configsSent.size() == 1 && configsSent[0] == wanted);
          ++taken;
        } else {
          CHECK(wasRefused && (status == 503 || status == 400));
          CHECK_TEXT(gClientConfigs[0].payload, stored);
          CHECK(configsSent.empty());
          ++refused;
        }
      });
  CHECK(taken >= 2 && refused >= 20);

  // With the number of a sensor that is gone: whatever else is said, it is not taken.
  const std::string reused = bodyWith("{\"number\":1},{\"number\":3}");
  int told = 0, other = 0;
  withEachRefused(
      [&]() {
        startWith(before);
        request = reused.c_str();
      },
      [&]() { handleConfigPost(client, request); },
      [&](bool wasRefused) {
        if (status == 409) {
          CHECK_TEXT(answer, "Sensor numbers already used: 3");
          ++told;
        } else {
          CHECK(wasRefused && (status == 503 || status == 400));
          ++other;
        }
        CHECK_TEXT(gClientConfigs[0].payload, stored);
        CHECK(configsSent.empty());
      });
  CHECK(told >= 2 && other >= 10);
}

int main() {
  testSettingsFile();
  testSettingsComeBack();
  testHeartbeat();
  testRequest();
  testContactsPage();
  testReportFormat();
  testTexts();
  testConfigPost();
  testCalibrationReset();
  testCalibrationEntry();
  printf("short_memory: %d checks, %d failures\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
