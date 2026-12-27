// Host tests for what the server answers its Contacts, Calibration, Server Settings and Serial
// Monitor pages (see README.md). How the pages use it is held by server_pages_test.js.
//
//   - Contacts: addContactChoices() lists the sites and the sensor alarms a contact can be given,
//     from the stored configurations, and from the sensors of a client without one.
//   - Calibration: sendSensorJson() gives a sensor's 4-20 mA current with the time it was read.
//   - Server Settings: buildUsbUpdateStatus() and newerFirmwareWaits(), what the update card of a
//     server that is updated over USB says.
//     What it does with the settings: handleServerSettingsPost(), and handleConfigPost() with its
//     "server" part, take all of a request or none of it, and say what could not be saved.
//   - Client configuration: handleConfigPost() takes no sensor without a number of its own, nor one
//     with the number of a sensor that was removed, and keeps the highest number the client ever had.
//     handleClientConfigGet() gives a client's configuration, and says that a client has none only
//     when it has read the stored ones.
//   - Login: handleLoginPost() keeps the first PIN that a server is given.
//   - Phone numbers: samePhoneNumber(), by which a STOP finds its contact.
//   - Serial Monitor: handleSerialLogsGet() and handleSerialLogsDownload() give the newest lines
//     of a log, addClientSerialLog() keeps a client's, and findOrCreateClientSerialBuffer() finds
//     room for one more client.
//
// The code under test is the sketch's own text: ../tools/lift_from_sketch.py and
// ../ftp_transfer/lift_blocks.py copy it, by name, into the build folder.

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <map>
#include <string>
#include <vector>

#include "Arduino.h"  // the suite's stub

#include <ArduinoJson.h>

#include "TankAlarm_SensorNumbers.h"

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

namespace server {
#define strlcpy hostStrlcpy

struct EthernetClient {
  std::string printed;
  void print(const __FlashStringHelper *text) { printed += reinterpret_cast<const char *>(text); }
  void print(const char *text) { printed += text; }
  void print(size_t number) { printed += std::to_string(number); }
  template <typename T> void println(T value) { print(value); println(); }
  void println() { printed += '\n'; }
};

// The clock. A time that a float holds exactly (a multiple of 128) is among the log's lines: as a
// double, ArduinoJson writes it with 7 digits.
static double now = 1781535488.0;
static double currentEpoch() { return now; }

// The update that waits in Notehub, as the Notecard tells it.
static bool notehubReady = false;
static bool isNotehubDfuReady() { return notehubReady; }
static char gDfuVersion[32] = {0};

static bool isValidClientUid(const char *uid) { return strncmp(uid, "dev:", 4) == 0; }
struct SensorRecord;
static bool sensorChange24h(const SensorRecord &, float *) { return false; }  // tests/host/day_change

static String getQueryParam(const String &query, const char *key) {
  const std::string text = std::string("&") + query.c_str() + "&";
  const std::string name = std::string("&") + key + "=";
  const size_t at = text.find(name);
  if (at == std::string::npos) return String();
  const size_t from = at + name.size();
  return String(text.substr(from, text.find('&', from) - from).c_str());
}

// What the server answers.
static JsonDocument answer;
static std::string download;
static void respondJson(EthernetClient &, const JsonDocument &doc) {
  std::string sent;
  serializeJson(doc, sent);
  answer.clear();
  deserializeJson(answer, sent);
}
static int status;               // of the last answer in plain text (200 for one in JSON)
static std::string statusText;
static void respondJson(EthernetClient &, const String &body) {
  status = 200;
  statusText = body.c_str();
}
static void respondStatus(EthernetClient &, int code, const char *message) {
  status = code;
  statusText = message;
}
static void respondStatus(EthernetClient &client, int code, const String &message) {
  respondStatus(client, code, message.c_str());
}
static void beginChunkedCsvDownload(EthernetClient &, const String &name) { download = std::string(name.c_str()) + "\n"; }
template <typename Client>
struct TankAlarmWebAnswer {
  explicit TankAlarmWebAnswer(Client &) {}
};
static void sendChunk(TankAlarmWebAnswer<EthernetClient> &, const char *data, size_t length) {
  download.append(data, length);
}
static void endChunkedResponse(TankAlarmWebAnswer<EthernetClient> &) {}

#include <server_pages_common.inc>
#include <server_pages_blocks.inc>

// What the settings are for, and where they are kept.
struct SerialPort {
  template <typename T> void print(T) {}
  template <typename T> void println(T) {}
};
static SerialPort Serial;
static bool requireValidPin(EthernetClient &, const char *) { return true; }
static bool isAuthRateLimited(EthernetClient &) { return false; }
static int loginsRefused = 0;
static void recordAuthFailure() { ++loginsRefused; }
static void resetAuthFailures() { loginsRefused = 0; }
static char gSessionToken[17] = "";
static void generateSessionToken() { snprintf(gSessionToken, sizeof(gSessionToken), "0123456789abcdef"); }
static void emitSessionCookie(EthernetClient &client, const char *session) {
  client.print("Set-Cookie: ");
  client.println(session);
}
static ServerConfig fileConfig;  // the configuration's file
static bool flashFails = false;
static bool writeConfigFile(const ServerConfig &cfg) {
  if (flashFails) return false;
  fileConfig = cfg;
  return true;
}
static HistorySettings gHistorySettings;
#define STORE_HISTORY_SETTINGS 1
#define STORE_CLIENT_CONFIGS 2
static bool historyRead = true, configsRead = true;  // whether these files were read
static void (*lateConfigs)() = nullptr;  // what a load that works only when the store is asked brings
static bool storeUsable(uint8_t store) {
  if (store != STORE_CLIENT_CONFIGS) return historyRead;
  if (!configsRead && lateConfigs) {
    lateConfigs();
    lateConfigs = nullptr;
    configsRead = true;
  }
  return configsRead;
}
static double gNextViewerSummaryEpoch = 0.0;
static std::string followUps;  // what the server did next, in the order it did it
static bool historyFails = false;
static bool saveHistorySettings() {
  followUps += historyFails ? "history not saved; " : "history saved; ";
  return !historyFails;
}
static void armFtpAutoBackup() { followUps += "backup; "; }
static void scheduleNextDailyEmail() { followUps += "daily email; "; }
static void scheduleNextViewerSummary() { gNextViewerSummaryEpoch = now + 6 * 3600.0; }
static void publishViewerSummary() { followUps += "viewer summary; "; }
static void initializeNotecard() { followUps += "notecard; "; }
enum class ConfigDispatchStatus {
  Ok, OkWithPurge, PayloadTooLarge, NotecardFailure, StorageUnread, CachedOnly, OutOfMemory
};
static std::string dispatched, dispatchedConfig;  // which clients', and the last one's text
static ConfigDispatchStatus dispatchOutcome = ConfigDispatchStatus::Ok;
static ConfigDispatchStatus dispatchClientConfig(const char *uid, JsonVariantConst config) {
  dispatched += uid;
  dispatchedConfig.clear();
  serializeJson(config, dispatchedConfig);
  return dispatchOutcome;
}
static bool setServerSettings(EthernetClient &client, JsonObjectConst settings, bool overUnread);

#include <server_pages_lifted.inc>
#undef strlcpy
}  // namespace server

using namespace server;

// --- Contacts ---

static std::string alarmText(const char *sensor) {
  JsonDocument doc;
  deserializeJson(doc, sensor);
  char out[32];
  configuredAlarmText(doc.as<JsonObjectConst>(), out, sizeof(out));
  return out;
}

static void testAlarmText() {
  CHECK_TEXT(alarmText("{}"), "");
  CHECK_TEXT(alarmText("{\"highAlarm\":100}"), "high");
  CHECK_TEXT(alarmText("{\"lowAlarm\":12.5}"), "low");
  CHECK_TEXT(alarmText("{\"highAlarm\":100,\"lowAlarm\":0}"), "high/low");
  CHECK_TEXT(alarmText("{\"highAlarm\":100,\"alarmsEnabled\":false}"), "");
  CHECK_TEXT(alarmText("{\"alarmsEnabled\":true}"), "");
  CHECK_TEXT(alarmText("{\"sensor\":\"digital\",\"highAlarm\":1,\"alarmsEnabled\":true}"), "float switch");
  CHECK_TEXT(alarmText("{\"sensor\":\"digital\",\"alarmsEnabled\":false}"), "");
  CHECK_TEXT(alarmText("{\"trackUnloads\":true}"), "unloads");
  CHECK_TEXT(alarmText("{\"highAlarm\":100,\"lowAlarm\":5,\"trackUnloads\":true}"), "high/low, unloads");
}

static void storeConfig(const char *uid, const char *site, const char *payload) {
  ClientConfigSnapshot &snap = gClientConfigs[gClientConfigCount++];
  memset(&snap, 0, sizeof(snap));
  hostStrlcpy(snap.uid, uid, sizeof(snap.uid));
  hostStrlcpy(snap.site, site, sizeof(snap.site));
  hostStrlcpy(snap.payload, payload, sizeof(snap.payload));
}

static void addRecord(const char *uid, const char *site, const char *label, uint8_t index, const char *alarmType) {
  SensorRecord &rec = gSensorRecords[gSensorRecordCount++];
  memset(&rec, 0, sizeof(rec));
  hostStrlcpy(rec.clientUid, uid, sizeof(rec.clientUid));
  hostStrlcpy(rec.site, site, sizeof(rec.site));
  hostStrlcpy(rec.label, label, sizeof(rec.label));
  hostStrlcpy(rec.alarmType, alarmType, sizeof(rec.alarmType));
  rec.sensorIndex = index;
}

static void testContactChoices() {
  gClientConfigCount = 0;
  gSensorRecordCount = 0;
  // A configured client: its sensors' alarms are offered though none has ever been raised, and
  // what its records remember of an older configuration is not.
  storeConfig("dev:1", "North", "{\"sensors\":[{\"number\":1,\"name\":\"Crude\",\"highAlarm\":100},"
              "{\"number\":2,\"name\":\"No limits\"},{\"number\":3,\"name\":\"Float\",\"sensor\":\"digital\",\"highAlarm\":1}]}");
  storeConfig("dev:2", "North", "{\"sensors\":[{\"number\":1,\"name\":\"Water\",\"lowAlarm\":5,\"trackUnloads\":true}]}");
  addRecord("dev:1", "Old name", "Crude", 1, "high");
  addRecord("dev:1", "Old name", "Gone", 4, "low");
  // A client without one: what has alarmed.
  addRecord("dev:3", "South", "Sump", 1, "low");
  addRecord("dev:3", "South", "Quiet", 2, "");

  JsonDocument doc;
  addContactChoices(doc);
  std::string sites, alarms;
  serializeJson(doc["sites"], sites);
  serializeJson(doc["alarms"], alarms);
  CHECK_TEXT(sites, "[\"North\",\"South\"]");
  CHECK_TEXT(alarms,
             "[{\"id\":\"dev:1_1\",\"site\":\"North\",\"label\":\"Crude\",\"type\":\"high\"},"
             "{\"id\":\"dev:1_3\",\"site\":\"North\",\"label\":\"Float\",\"type\":\"float switch\"},"
             "{\"id\":\"dev:2_1\",\"site\":\"North\",\"label\":\"Water\",\"type\":\"low, unloads\"},"
             "{\"id\":\"dev:3_1\",\"site\":\"South\",\"label\":\"Sump\",\"type\":\"low\"}]");
}

// --- Calibration ---

// The fields of a sensor in the server's list that say which current it has, and from when.
static std::string currentOf(const SensorRecord &rec) {
  EthernetClient client;
  gSensorRecordCount = 1;
  gSensorRecords[0] = rec;
  answer.clear();
  sendSensorJson(client);
  JsonDocument told;
  const JsonObjectConst sensor = answer["sensors"][0];
  for (JsonPairConst field : sensor) {
    const std::string name = field.key().c_str();
    if (name == "ma" || name == "mt" || name == "flt" || name == "u") told[name] = field.value();
  }
  std::string text;
  serializeJson(told, text);
  return text;
}

static void testSensorsCurrent() {
  SensorRecord rec;
  memset(&rec, 0, sizeof(rec));
  hostStrlcpy(rec.clientUid, "dev:1", sizeof(rec.clientUid));
  rec.sensorIndex = 1;
  // Times that a float holds (multiples of 128) come out whole.
  rec.lastUpdateEpoch = 1781535488.0;
  CHECK_TEXT(currentOf(rec), "{\"u\":1781535488}");
  rec.sensorMa = 11.25f;
  rec.sensorMaEpoch = 1781535360.0;
  CHECK_TEXT(currentOf(rec), "{\"ma\":11.25,\"mt\":1781535360,\"u\":1781535488}");
  // Hours of messages without a current: it stays, and so does its time.
  rec.lastUpdateEpoch += 6 * 3600.0;
  hostStrlcpy(rec.sensorFault, "read_fail", sizeof(rec.sensorFault));
  CHECK_TEXT(currentOf(rec), "{\"ma\":11.25,\"mt\":1781535360,\"flt\":\"read_fail\",\"u\":1781557088}");
  // From when it is, is not known. No other time stands in.
  rec.sensorMaEpoch = 0.0;
  rec.readingEpoch = 1781535360.0;
  CHECK_TEXT(currentOf(rec), "{\"ma\":11.25,\"flt\":\"read_fail\",\"u\":1781557088}");
  // A time and no current: a daily report has taken the current away.
  rec.sensorMa = 0.0f;
  rec.sensorMaEpoch = 1781535360.0;
  CHECK_TEXT(currentOf(rec), "{\"flt\":\"read_fail\",\"u\":1781557088}");
}

// --- Server Settings ---

static std::string usbStatus(const GitHubFirmwareTargetState &state) {
  char out[160];
  buildUsbUpdateStatus(state, out, sizeof(out));
  return out;
}

static void testUpdateStatus() {
  const std::string runs = std::string("This server runs v") + FIRMWARE_VERSION;
  GitHubFirmwareTargetState state = {};
  notehubReady = false;
  CHECK_TEXT(usbStatus(state), runs + ". Press Check for Update to look for a newer version");
  state.checked = true;
  CHECK_TEXT(usbStatus(state), "No newer version in Notehub or on GitHub. " + runs);
  state.updateAvailable = true;
  hostStrlcpy(state.latestVersion, "99.0.0", sizeof(state.latestVersion));
  CHECK_TEXT(usbStatus(state), "v99.0.0 is on GitHub. " + runs + ": install the new version over USB");
  state = GitHubFirmwareTargetState();
  hostStrlcpy(state.error, "no route", sizeof(state.error));
  CHECK_TEXT(usbStatus(state), "No newer version waits in Notehub. The check on GitHub failed: no route");

  notehubReady = true;
  hostStrlcpy(gDfuVersion, "99.1.0", sizeof(gDfuVersion));
  CHECK(newerFirmwareWaits());
  CHECK_TEXT(usbStatus(state), "v99.1.0 waits in Notehub. " + runs + ": install the new version over USB");
  // The Notecard keeps the file after the update over USB: the version that runs is no news.
  hostStrlcpy(gDfuVersion, FIRMWARE_VERSION, sizeof(gDfuVersion));
  CHECK(!newerFirmwareWaits());
  hostStrlcpy(gDfuVersion, "0.9.9", sizeof(gDfuVersion));
  CHECK(!newerFirmwareWaits());
  hostStrlcpy(gDfuVersion, "99.1.0", sizeof(gDfuVersion));
  notehubReady = false;
  CHECK(!newerFirmwareWaits());
}

// The settings of a server that has been in use for a while.
static void setUpServer() {
  memset(&gConfig, 0, sizeof(gConfig));
  hostStrlcpy(gConfig.productUid, "com.example:tanks", sizeof(gConfig.productUid));
  hostStrlcpy(gConfig.ftpHost, "192.168.1.50", sizeof(gConfig.ftpHost));
  hostStrlcpy(gConfig.ftpUser, "tanks", sizeof(gConfig.ftpUser));
  hostStrlcpy(gConfig.ftpPass, "secret", sizeof(gConfig.ftpPass));
  hostStrlcpy(gConfig.ftpPath, "/tankalarm/server", sizeof(gConfig.ftpPath));
  hostStrlcpy(gConfig.configPin, "4321", sizeof(gConfig.configPin));
  gConfig.ftpEnabled = gConfig.ftpPassive = gConfig.ftpBackupOnChange = true;
  gConfig.ftpPort = 21;
  gConfig.dailyHour = 6;
  gConfig.smsOnHigh = gConfig.smsOnLow = true;
  gConfig.smsReminderHours = 6;
  gConfig.updatePolicy = 1;
  fileConfig = gConfig;
  gConfigDirty = gConfigUnread = false;
  memset(&gHistorySettings, 0, sizeof(gHistorySettings));
  gHistorySettings.ftpArchiveEnabled = true;
  historyRead = true;
  historyFails = false;
  flashFails = false;
  followUps.clear();
  dispatched.clear();
  configsRead = true;
}
// The answer to a request, by its number and text, and what the server did next.
static std::string settingsPage(const char *body) {
  EthernetClient client;
  followUps.clear();
  handleServerSettingsPost(client, String(body));
  return std::to_string(status) + " " + statusText + " | " + followUps;
}
static std::string apiConfig(const char *body) {
  EthernetClient client;
  followUps.clear();
  handleConfigPost(client, String(body));
  return std::to_string(status) + " " + statusText + " | " + followUps;
}
// Nothing has changed, in memory or in the file, since setUpServer().
static bool untouched() {
  static ServerConfig now, file;
  now = gConfig;
  file = fileConfig;
  const bool same = !gConfigDirty && followUps.empty() && gHistorySettings.ftpArchiveEnabled;
  setUpServer();
  return same && memcmp(&now, &gConfig, sizeof(now)) == 0 && memcmp(&file, &gConfig, sizeof(file)) == 0;
}

static const char kSaved[] = "200 {\"success\":true,\"message\":\"Settings saved\"} | ";

static void testSettingsPage() {
  setUpServer();
  // The page's own form, with a few things changed in it.
  CHECK_TEXT(settingsPage("{\"server\":{\"productUid\":\"com.example:tanks\",\"githubRouteAlias\":\"\",\"serverDownSmsEnabled\":true,"
                          "\"viewerEnabled\":true,\"viewerNet\":{\"m\":1,\"ip\":\"192.168.1.15\",\"gw\":\"\",\"sn\":\"255.255.255.0\",\"dns\":\"\"},"
                          "\"updatePolicy\":0,\"checkClientVersionAlerts\":false,\"ftp\":{\"enabled\":true,\"passive\":true,\"ftpsEnabled\":true,"
                          "\"ftpsTrustMode\":0,\"ftpsFingerprint\":\"\",\"ftpsTlsServerName\":\"nas\",\"backupOnChange\":true,\"restoreOnBoot\":false,"
                          "\"archiveHistory\":false,\"host\":\"nas.example.com\",\"port\":2121,\"user\":\"tanks\",\"path\":\"/backup\"}}}"),
             std::string(kSaved) + "backup; viewer summary; history saved; ");
  CHECK_TEXT(gConfig.ftpHost, "nas.example.com");
  CHECK_TEXT(gConfig.ftpPass, "secret");  // the page sends a password only when one was typed
  CHECK_TEXT(gConfig.viewerNetIp, "192.168.1.15");
  CHECK(gConfig.ftpPort == 2121 && gConfig.ftpsEnabled && gConfig.viewerEnabled && gConfig.viewerNetMode == 1);
  CHECK(gConfig.serverDownSmsEnabled && !gConfig.checkClientVersionAlerts && gConfig.updatePolicy == 0);
  CHECK(!gHistorySettings.ftpArchiveEnabled);
  CHECK(gConfig.smsOnHigh && gConfig.smsReminderHours == 6 && gConfig.dailyHour == 6);  // not in the form
  CHECK(memcmp(&fileConfig, &gConfig, sizeof(gConfig)) == 0 && !gConfigDirty);
  CHECK_TEXT(fileConfig.configPin, "4321");
  // The same form again: the viewer's profile keeps its revision, and nothing is started anew.
  const double rev = gConfig.viewerNetRev;
  CHECK(rev == floor(now));
  now += 1000.5;
  CHECK_TEXT(settingsPage("{\"viewerNet\":{\"m\":1,\"ip\":\"192.168.1.15\",\"gw\":\"\",\"sn\":\"255.255.255.0\",\"dns\":\"\"}}"),
             std::string(kSaved) + "backup; ");
  CHECK(gConfig.viewerNetRev == rev);
  CHECK_TEXT(settingsPage("{\"viewerNet\":{\"m\":0}}"), std::string(kSaved) + "backup; viewer summary; ");
  CHECK(gConfig.viewerNetRev == floor(now) && gConfig.viewerNetIp[0] == '\0');
  now -= 1000.5;

  setUpServer();
  CHECK_TEXT(settingsPage("{\"dailyHour\":7}"), std::string(kSaved) + "backup; daily email; ");
  CHECK_TEXT(settingsPage("{\"dailyHour\":7,\"dailyMinute\":0}"), std::string(kSaved) + "backup; ");
  CHECK_TEXT(settingsPage("{\"ftp\":{\"enabled\":false}}"), kSaved);
  CHECK_TEXT(settingsPage("{\"productUid\":\"com.example:other\"}"), std::string(kSaved) + "notecard; ");
  CHECK_TEXT(settingsPage("{\"ftp\":{\"pass\":\"\"}}"), kSaved);
  CHECK_TEXT(gConfig.ftpPass, "");

  // The daily backup's switch and its time of day are taken from the form, and saved. It asks for
  // no backup by itself: the one after this save is "Auto-backup on save"'s.
  setUpServer();
  CHECK(!gConfig.ftpBackupDaily && gConfig.ftpBackupDailyHour == 0);
  CHECK_TEXT(settingsPage("{\"ftp\":{\"backupDaily\":true,\"backupDailyHour\":4,\"backupDailyMinute\":30}}"),
             std::string(kSaved) + "backup; ");
  CHECK(gConfig.ftpBackupDaily && gConfig.ftpBackupDailyHour == 4 && gConfig.ftpBackupDailyMinute == 30);
  CHECK(memcmp(&fileConfig, &gConfig, sizeof(gConfig)) == 0 && !gConfigDirty);
  CHECK_TEXT(settingsPage("{\"ftp\":{\"backupOnChange\":false}}"), kSaved);
  CHECK(gConfig.ftpBackupDaily && !gConfig.ftpBackupOnChange);  // each switch for itself
  // A form that names neither (a page that was opened before the update) leaves them as they are.
  settingsPage("{\"ftp\":{\"host\":\"nas\",\"backupOnChange\":true,\"restoreOnBoot\":false}}");
  CHECK(gConfig.ftpBackupDaily && gConfig.ftpBackupDailyHour == 4 && gConfig.ftpBackupDailyMinute == 30);
  // Every time of day is taken as it is: midnight, a full hour, the last minute of the day.
  static const int kTimes[][2] = {{0, 0}, {0, 59}, {23, 0}, {23, 59}, {12, 30}};
  for (const int *time : kTimes) {
    char form[96];
    snprintf(form, sizeof(form), "{\"ftp\":{\"backupDailyHour\":%d,\"backupDailyMinute\":%d}}", time[0], time[1]);
    settingsPage(form);
    CHECK(gConfig.ftpBackupDaily && gConfig.ftpBackupDailyHour == time[0] && gConfig.ftpBackupDailyMinute == time[1]);
  }
  // A time of day that is none is brought to one, as the daily email's is.
  settingsPage("{\"ftp\":{\"backupDaily\":false,\"backupDailyHour\":24,\"backupDailyMinute\":-1}}");
  CHECK(!gConfig.ftpBackupDaily && gConfig.ftpBackupDailyHour == 23 && gConfig.ftpBackupDailyMinute == 0);
  settingsPage("{\"ftp\":{\"backupDailyHour\":-1,\"backupDailyMinute\":60}}");
  CHECK(gConfig.ftpBackupDailyHour == 0 && gConfig.ftpBackupDailyMinute == 59);
  settingsPage("{\"ftp\":{\"backupDailyHour\":\"5\",\"backupDailyMinute\":null}}");
  CHECK(gConfig.ftpBackupDailyHour == 0 && gConfig.ftpBackupDailyMinute == 59);
  CHECK(memcmp(&fileConfig, &gConfig, sizeof(gConfig)) == 0);
}

static void testSettingsRefused() {
  // One value that cannot be kept, and none of the request is in use.
  setUpServer();
  const std::string longHost(64, 'h'), longUser(32, 'u'), longUid(64, 'p');
  CHECK_TEXT(settingsPage(("{\"productUid\":\"com.example:other\",\"dailyHour\":9,\"ftp\":{\"archiveHistory\":false,\"host\":\"" + longHost + "\"}}").c_str()),
             "400 FTP host is too long (max 63 characters) | ");
  CHECK(untouched());
  CHECK_TEXT(settingsPage(("{\"smsOnHigh\":false,\"ftp\":{\"enabled\":false,\"user\":\"" + longUser + "\"}}").c_str()),
             "400 FTP user is too long (max 31 characters) | ");
  CHECK(untouched());
  CHECK_TEXT(settingsPage(("{\"productUid\":\"" + longUid + "\"}").c_str()), "400 Product UID is too long (max 63 characters) | ");
  CHECK(untouched());
  // As long as there is room.
  CHECK_TEXT(settingsPage(("{\"productUid\":\"" + longUid.substr(1) + "\"}").c_str()), std::string(kSaved) + "backup; notecard; ");
  CHECK_TEXT(gConfig.productUid, longUid.substr(1));

  // The viewer's addresses. The first one used to be cut to 192.168.100.100, which is another device.
  setUpServer();
  CHECK_TEXT(settingsPage("{\"viewerNet\":{\"m\":1,\"ip\":\"192.168.100.1000\"}}"), "400 Invalid viewer IP address | ");
  CHECK(untouched());
  // Good numbers, and one sign more than is kept of an address.
  CHECK_TEXT(settingsPage("{\"viewerNet\":{\"m\":1,\"ip\":\"192.168.001.0015\"}}"), "400 Invalid viewer IP address | ");
  CHECK(untouched());
  CHECK_TEXT(settingsPage("{\"viewerNet\":{\"m\":1,\"ip\":\"192.168.1.15\",\"gw\":\"192.168.1\"}}"), "400 Invalid viewer gateway | ");
  CHECK(untouched());
  CHECK_TEXT(settingsPage("{\"viewerNet\":{\"m\":1}}"), "400 Static viewer mode requires an IP address | ");
  CHECK(untouched());

  // The fingerprint, as the server's page, openssl and a browser give it.
  const std::string hex = "00112233445566778899AABBCCDDEEFF00112233445566778899AABBCCDDEEFF";
  std::string colons, spaced;
  for (size_t i = 0; i < hex.size(); i += 2) {
    colons += (i ? ":" : "") + hex.substr(i, 2);
    spaced += (i ? " " : "") + hex.substr(i, 2);
  }
  for (char &c : spaced) c = (char)tolower((unsigned char)c);
  const std::string forms[] = {hex, colons, spaced};
  for (const std::string &form : forms) {
    setUpServer();
    CHECK_TEXT(settingsPage(("{\"ftp\":{\"ftpsFingerprint\":\"" + form + "\"}}").c_str()), std::string(kSaved) + "backup; ");
    CHECK_TEXT(gConfig.ftpsFingerprint, hex);
  }
  setUpServer();
  const std::string wrong[] = {hex.substr(1), hex + "0", colons.substr(0, 64), "none", "sha256 Fingerprint=" + colons};
  for (const std::string &form : wrong) {
    CHECK_TEXT(settingsPage(("{\"ftp\":{\"ftpsFingerprint\":\"" + form + "\"}}").c_str()),
               "400 The FTPS fingerprint must have 64 hexadecimal digits (0-9, A-F) | ");
    CHECK(untouched());
  }

  // The archive switch is kept elsewhere. While that was not read, a request that would turn it is refused.
  historyRead = false;
  CHECK(settingsPage("{\"dailyHour\":9,\"ftp\":{\"archiveHistory\":false}}").compare(0, 4, "503 ") == 0);
  CHECK(untouched());
  historyRead = false;
  CHECK_TEXT(settingsPage("{\"dailyHour\":9,\"ftp\":{\"archiveHistory\":true}}"), std::string(kSaved) + "backup; daily email; ");

  CHECK_TEXT(settingsPage("{"), "400 Invalid JSON | ");
  CHECK_TEXT(settingsPage("[1]"), "400 Missing settings object | ");
}

static void testSettingKinds() {
  setUpServer();
  // What is not there, null or of another kind changes nothing (null used to reach strlcpy()).
  CHECK(settingsPage("{\"productUid\":null,\"smsPrimary\":null,\"smsOnHigh\":null,\"smsOnLow\":\"no\",\"dailyHour\":\"9\",\"dailyMinute\":null,"
                     "\"smsReminderHours\":null,\"updatePolicy\":\"2\",\"viewerNet\":null,\"serverFleet\":7,\"ftp\":{\"host\":null,\"port\":null,"
                     "\"enabled\":null,\"ftpsTrustMode\":null,\"ftpsFingerprint\":null}}") == std::string(kSaved) + "backup; ");
  followUps.clear();
  CHECK(untouched());
  // A number outside its limits: the nearest one (the reminder's hours used to become 0, which
  // turns the reminders off, and the hour stayed as it came at /api/config).
  settingsPage("{\"dailyHour\":24,\"dailyMinute\":-1,\"smsReminderHours\":300,\"updatePolicy\":9,\"ftp\":{\"port\":70000,\"ftpsTrustMode\":2}}");
  CHECK(gConfig.dailyHour == 23 && gConfig.dailyMinute == 0 && gConfig.smsReminderHours == 255);
  CHECK(gConfig.updatePolicy == UPDATE_POLICY_DISABLED && gConfig.ftpPort == 21 && gConfig.ftpsTrustMode == 0);
  settingsPage("{\"smsReminderHours\":0,\"smsOnClear\":1,\"smsOnHigh\":0,\"ftp\":{\"port\":65535}}");
  CHECK(gConfig.smsReminderHours == 0 && gConfig.smsOnClear && !gConfig.smsOnHigh && gConfig.ftpPort == 65535);
}

static void testApiConfig() {
  // POST /api/config takes the same settings under "server", few or many.
  setUpServer();
  CHECK_TEXT(apiConfig("{\"server\":{\"smsOnClear\":true,\"smsReminderHours\":12,\"ftp\":{\"pass\":\"\"}}}"), "200 OK | backup; ");
  CHECK(gConfig.smsOnClear && gConfig.smsReminderHours == 12 && !gConfigDirty);
  CHECK_TEXT(gConfig.ftpPass, "secret");  // an empty one means "as it is" here
  CHECK(memcmp(&fileConfig, &gConfig, sizeof(gConfig)) == 0);
  setUpServer();
  CHECK_TEXT(apiConfig(("{\"server\":{\"smsOnClear\":true,\"dailyEmail\":\"" + std::string(64, 'e') + "\"},"
                        "\"client\":\"dev:1\",\"config\":{\"site\":\"North\",\"sensors\":[]}}").c_str()),
             "400 Daily email address is too long (max 63 characters) | ");
  CHECK(dispatched.empty() && untouched());
  CHECK_TEXT(apiConfig("{\"server\":{\"smsOnClear\":true},\"client\":\"dev:1\",\"config\":{\"site\":\"North\",\"sensors\":[]}}"),
             "200 OK | backup; ");
  CHECK_TEXT(dispatched, "dev:1");
  // Whoever sends a client's configuration is told when it was not kept.
  const struct {
    ConfigDispatchStatus outcome;
    const char *told;
  } kNotKept[] = {
      {ConfigDispatchStatus::OutOfMemory, "503 The server ran out of memory while it prepared this config, so the config "
                                          "was not saved or sent. Try again in a few minutes. | "},
      {ConfigDispatchStatus::StorageUnread, "503 The stored client configurations or calibrations could not be read just "
                                            "now, so this configuration was not saved or sent. Try again in a minute. | "},
      {ConfigDispatchStatus::NotecardFailure, "500 Failed to queue config | "},
  };
  for (const auto &each : kNotKept) {
    dispatchOutcome = each.outcome;
    CHECK_TEXT(apiConfig("{\"client\":\"dev:1\",\"config\":{\"site\":\"North\",\"sensors\":[]}}"), each.told);
  }
  dispatchOutcome = ConfigDispatchStatus::Ok;

  // A save that fails: told, in use all the same, and loop() saves again (gConfigDirty).
  setUpServer();
  flashFails = true;
  CHECK_TEXT(apiConfig("{\"server\":{\"dailyHour\":9}}"),
             "500 The settings are in use, but could not be saved. The server tries again every 5 minutes. "
             "Until then a restart brings the old ones back. | daily email; ");
  CHECK(gConfigDirty && gConfig.dailyHour == 9 && fileConfig.dailyHour == 6);
  CHECK(settingsPage("{\"dailyHour\":10}").compare(0, 4, "500 ") == 0);
  CHECK(gConfigDirty && gConfig.dailyHour == 10);
  flashFails = false;
  CHECK_TEXT(settingsPage("{\"dailyHour\":10}"), std::string(kSaved) + "backup; ");
  CHECK(!gConfigDirty && fileConfig.dailyHour == 10);

  // The stored configuration was not read at the start, and the defaults run. One setting does not
  // put them in its place, the settings page's whole form does.
  setUpServer();
  gConfigUnread = true;
  hostStrlcpy(gConfig.ftpHost, "", sizeof(gConfig.ftpHost));
  CHECK_TEXT(apiConfig("{\"server\":{\"smsOnClear\":true}}"),
             "500 The settings are in use until the next restart, but were not saved: the stored ones could not be read. "
             "Save them on the Server Settings page to put them in their place. | ");
  CHECK_TEXT(fileConfig.ftpHost, "192.168.1.50");
  CHECK(gConfigUnread && gConfig.smsOnClear && !fileConfig.smsOnClear);
  CHECK_TEXT(settingsPage("{\"smsOnClear\":true,\"ftp\":{\"host\":\"nas\"}}"), std::string(kSaved) + "backup; ");
  CHECK_TEXT(fileConfig.ftpHost, "nas");
  CHECK(!gConfigUnread && !gConfigDirty);
}

// A sensor's history, calibration and alarms are filed under its number, so no other sensor may get
// it. The highest number that a client ever had stands in its stored configuration ("snh"), and
// nowhere else. (Which numbers are good: ../sensor_numbers. Without memory: ../short_memory.)
static void testSensorNumbers() {
  setUpServer();
  gClientConfigCount = 0;
  const auto post = [](const char *config, const char *more = "") {
    dispatched.clear();
    dispatchedConfig.clear();
    return apiConfig(("{\"client\":\"dev:1\"" + std::string(more) + ",\"config\":" + config + "}").c_str());
  };
  // One without its sensors, or without a number for each, is not taken: the client would take it.
  CHECK_TEXT(post("{\"site\":\"North\"}"), "400 Invalid sensor numbers: the config must include its sensors list | ");
  CHECK_TEXT(post("{\"sensors\":[{\"number\":1},{\"name\":\"Oil\"}]}"), "400 Invalid sensor numbers: sensor 2 has no number | ");
  CHECK_TEXT(post("{\"sensors\":[{\"number\":4},{\"number\":4}]}"), "400 Invalid sensor numbers: sensor number 4 is used twice | ");
  CHECK(dispatched.empty());

  // A client's first configuration has nothing before it to be held against.
  CHECK_TEXT(post("{\"sensors\":[{\"number\":1},{\"number\":3}]}"), "200 OK | ");
  CHECK_TEXT(dispatchedConfig, "{\"sensors\":[{\"number\":1},{\"number\":3}],\"snh\":3}");

  // This one had sensors 1 to 5, and has three of them left.
  gClientConfigCount = 1;
  memset(&gClientConfigs[0], 0, sizeof(gClientConfigs[0]));
  hostStrlcpy(gClientConfigs[0].uid, "dev:1", sizeof(gClientConfigs[0].uid));
  hostStrlcpy(gClientConfigs[0].payload, "{\"sensors\":[{\"number\":1},{\"number\":2},{\"number\":4}],\"snh\":5}",
              sizeof(gClientConfigs[0].payload));
  // The mark outlasts an old file, which has none or a lower one, and goes up with a new sensor.
  CHECK_TEXT(post("{\"sensors\":[{\"number\":1},{\"number\":2}]}"), "200 OK | ");
  CHECK_TEXT(dispatchedConfig, "{\"sensors\":[{\"number\":1},{\"number\":2}],\"snh\":5}");
  CHECK_TEXT(post("{\"snh\":2,\"sensors\":[{\"number\":2}]}"), "200 OK | ");
  CHECK_TEXT(dispatchedConfig, "{\"snh\":5,\"sensors\":[{\"number\":2}]}");
  CHECK_TEXT(post("{\"snh\":5,\"sensors\":[{\"number\":4},{\"number\":6}]}"), "200 OK | ");
  CHECK_TEXT(dispatchedConfig, "{\"snh\":6,\"sensors\":[{\"number\":4},{\"number\":6}]}");
  // The number of one that is gone: only when the person says so, and the client is not told that.
  CHECK_TEXT(post("{\"sensors\":[{\"number\":5},{\"number\":1},{\"number\":3}]}"), "409 Sensor numbers already used: 3, 5 | ");
  CHECK_TEXT(post("{\"sensors\":[{\"number\":3}],\"reuseRetired\":true}"), "409 Sensor numbers already used: 3 | ");
  CHECK(dispatched.empty());
  CHECK_TEXT(post("{\"sensors\":[{\"number\":3}]}", ",\"reuseRetired\":true"), "200 OK | ");
  CHECK_TEXT(dispatched + " " + dispatchedConfig, "dev:1 {\"sensors\":[{\"number\":3}],\"snh\":5}");
  // The number that the page gave to a new sensor, when the client has a sensor with it by now, which
  // was added from another tab. It is refused in the same way, and "newNumbers" goes no further.
  CHECK_TEXT(post("{\"sensors\":[{\"number\":4},{\"number\":1},{\"number\":2}]}"), "200 OK | ");
  CHECK_TEXT(post("{\"sensors\":[{\"number\":4},{\"number\":1},{\"number\":2}]}", ",\"newNumbers\":[4]"),
             "409 Sensor numbers already used: 4 | ");
  CHECK_TEXT(post("{\"sensors\":[{\"number\":4},{\"number\":3},{\"number\":2}]}", ",\"newNumbers\":[4,3]"),
             "409 Sensor numbers already used: 3, 4 | ");
  CHECK(dispatched.empty());
  CHECK_TEXT(post("{\"sensors\":[{\"number\":4},{\"number\":6}]}", ",\"newNumbers\":[6]"), "200 OK | ");
  CHECK_TEXT(dispatchedConfig, "{\"sensors\":[{\"number\":4},{\"number\":6}],\"snh\":6}");
  CHECK_TEXT(post("{\"sensors\":[{\"number\":4}]}", ",\"newNumbers\":[4],\"reuseRetired\":true"), "200 OK | ");
  CHECK_TEXT(dispatchedConfig, "{\"sensors\":[{\"number\":4}],\"snh\":5}");

  // While the stored configurations are not read, nobody knows the mark, and the load that is tried
  // again when this one is taken would bring it back too late.
  configsRead = false;
  gClientConfigCount = 0;
  CHECK_TEXT(post("{\"sensors\":[{\"number\":3}]}"),
             "503 The stored client configurations or calibrations could not be read just now, so this configuration was "
             "not saved or sent. Try again in a minute. | ");
  CHECK(dispatched.empty());
  configsRead = true;
}

// What the Configuration page is told when it asks for one client. It starts a new configuration for
// a client that has none, and numbers a new sensor past the ones that a client has used, so "none" has
// to be the truth: not so while the file with the stored configurations was not read.
static std::string clientAnswer(const char *query) {
  EthernetClient client;
  handleClientConfigGet(client, String(query));
  return std::to_string(status) + " " + statusText;
}

static void testClientAnswer() {
  static const char kUnread[] = "503 The stored client configurations could not be read just now. Try again in a minute.";
  static const char kNorth[] = "{\"sensors\":[{\"number\":1}],\"snh\":4}";
  const std::string dispatch = "\"dispatch\":{\"pending\":false,\"attempts\":0,\"lastDispatchEpoch\":0,\"lastAckEpoch\":0,"
                               "\"lastAckStatus\":\"\",\"answered\":false,\"configVersion\":\"\"}}";
  setUpServer();
  gClientConfigCount = 0;
  CHECK_TEXT(clientAnswer("summary=1"), "400 Missing uid parameter");
  CHECK_TEXT(clientAnswer("uid=dev:1"), "404 No config found for client");
  storeConfig("dev:1", "North", kNorth);
  storeConfig("dev:2", "South", "");  // sent and refused before it was kept
  CHECK_TEXT(clientAnswer("uid=dev:1"), std::string("200 {\"config\":") + kNorth + "," + dispatch);
  CHECK_TEXT(clientAnswer("uid=dev:2"), "404 No config found for client");
  CHECK_TEXT(clientAnswer("uid=dev:3"), "404 No config found for client");
  // The file was not read: what memory holds since then is given, and of others nothing is known.
  configsRead = false;
  CHECK_TEXT(clientAnswer("uid=dev:1"), std::string("200 {\"config\":") + kNorth + "," + dispatch);
  CHECK_TEXT(clientAnswer("uid=dev:2"), kUnread);
  CHECK_TEXT(clientAnswer("uid=dev:3"), kUnread);
  // It is read when this one asks: the answer is what it holds.
  gClientConfigCount = 0;
  lateConfigs = []() { storeConfig("dev:3", "West", kNorth); };
  CHECK_TEXT(clientAnswer("uid=dev:3"), std::string("200 {\"config\":") + kNorth + "," + dispatch);
  gClientConfigCount = 0;
  configsRead = false;
  lateConfigs = []() { storeConfig("dev:3", "West", kNorth); };
  CHECK_TEXT(clientAnswer("uid=dev:4"), "404 No config found for client");
  gClientConfigCount = 0;
}

// The archive switch is kept with the history settings, in a file of its own. One that could not be
// saved there is in use, and the page says so. It is saved again by the next request, whatever that
// one changes: the same form once more used to be answered with "saved", and nothing was written.
static void testArchiveSwitch() {
  static const std::string kNotSaved =
      "500 The settings are saved, except the archive switch: it is in use, but could not be saved. "
      "The server tries again within an hour. Until then a restart brings the old one back. | ";
  static const char kForm[] = "{\"dailyHour\":9,\"ftp\":{\"archiveHistory\":false}}";
  setUpServer();
  historyFails = true;
  CHECK_TEXT(settingsPage(kForm), kNotSaved + "backup; daily email; history not saved; ");
  CHECK(!gHistorySettings.ftpArchiveEnabled && fileConfig.dailyHour == 9 && !gConfigDirty);
  CHECK_TEXT(settingsPage(kForm), kNotSaved + "backup; history not saved; ");
  CHECK_TEXT(settingsPage("{\"dailyHour\":10}"), kNotSaved + "backup; daily email; history not saved; ");
  CHECK_TEXT(apiConfig("{\"server\":{\"smsOnClear\":true},\"client\":\"dev:1\",\"config\":{\"site\":\"North\",\"sensors\":[]}}"),
             kNotSaved + "backup; history not saved; ");
  CHECK(dispatched.empty() && fileConfig.smsOnClear);
  historyFails = false;
  CHECK_TEXT(settingsPage(kForm), std::string(kSaved) + "backup; daily email; history saved; ");
  CHECK_TEXT(settingsPage(kForm), std::string(kSaved) + "backup; ");  // it is in its file now

  // Neither of the two files takes its part: the answer is the settings' own, and the switch's turn
  // comes with the next request.
  setUpServer();
  flashFails = historyFails = true;
  CHECK_TEXT(settingsPage("{\"smsOnClear\":true,\"ftp\":{\"archiveHistory\":false}}"),
             "500 The settings are in use, but could not be saved. The server tries again every 5 minutes. "
             "Until then a restart brings the old ones back. | history not saved; ");
  CHECK(gConfigDirty && !gHistorySettings.ftpArchiveEnabled);
  flashFails = false;
  CHECK_TEXT(settingsPage("{\"smsOnClear\":true}"), kNotSaved + "backup; history not saved; ");
  historyFails = false;
  CHECK_TEXT(settingsPage("{\"smsOnClear\":true}"), std::string(kSaved) + "backup; history saved; ");
  CHECK_TEXT(settingsPage("{\"smsOnClear\":true}"), std::string(kSaved) + "backup; ");
}

// --- Login ---

// The answer to a login: its number, and the session that it gives.
static std::string login(const char *body) {
  EthernetClient client;
  status = 0;
  handleLoginPost(client, String(body));
  if (status != 0) return std::to_string(status) + " " + statusText;
  const size_t cookie = client.printed.find("Set-Cookie: ");
  return client.printed.substr(9, 3) + (cookie == std::string::npos ? "" : " " + client.printed.substr(cookie + 12, 16));
}

static void testFirstPin() {
  // A new server has no PIN, and takes the one of the first login.
  setUpServer();
  gConfig.configPin[0] = fileConfig.configPin[0] = '\0';
  for (const char *none : {"{}", "{\"pin\":\"\"}", "{\"pin\":\"135\"}", "{\"pin\":\"13579\"}", "{\"pin\":\"135x\"}", "{\"pin\":1357}"}) {
    CHECK_TEXT(login(none), "400 Please set a 4-digit PIN on first login");
  }
  CHECK(gConfig.configPin[0] == '\0' && !gConfigDirty);
  CHECK_TEXT(login("{\"pin\":\"1357\"}"), "200 0123456789abcdef");
  CHECK_TEXT(fileConfig.configPin, "1357");
  CHECK(!gConfigDirty);
  // From then on it is the only one.
  CHECK_TEXT(login("{\"pin\":\"2468\"}"), "401");
  CHECK_TEXT(login("{}"), "401");
  CHECK(loginsRefused == 2);
  CHECK_TEXT(login("{\"pin\":\"1357\"}"), "200 0123456789abcdef");
  CHECK(loginsRefused == 0);
  CHECK_TEXT(login("{"), "400 Invalid JSON");

  // The save fails: loop() saves again (gConfigDirty). Lost at a restart, the PIN would be whichever
  // the next one to log in types.
  setUpServer();
  gConfig.configPin[0] = fileConfig.configPin[0] = '\0';
  flashFails = true;
  CHECK_TEXT(login("{\"pin\":\"1357\"}"), "200 0123456789abcdef");
  CHECK_TEXT(gConfig.configPin, "1357");
  CHECK(gConfigDirty && fileConfig.configPin[0] == '\0');
  setUpServer();
}

// --- Phone numbers ---

static void testPhoneNumbers() {
  const char *const same[] = {"+15551234567", "15551234567", "5551234567", "(555) 123-4567", "+1 555-123-4567", "1-555-123-4567"};
  for (const char *a : same) {
    for (const char *b : same) CHECK(samePhoneNumber(a, b));
    CHECK(!samePhoneNumber(a, "+15551234568"));
    CHECK(!samePhoneNumber(a, "+445551234567"));
    CHECK(!samePhoneNumber(a, "+5551234567"));  // with '+', ten digits are another country's
    CHECK(!samePhoneNumber(a, "1234567"));
    CHECK(!samePhoneNumber(a, ""));
    CHECK(!samePhoneNumber(a, nullptr));
  }
  CHECK(samePhoneNumber("+49 151 1234 5678", "+4915112345678"));
  CHECK(!samePhoneNumber("+4915112345678", "+4915112345679"));
  // Longer than any number: not compared by their first digits alone.
  CHECK(!samePhoneNumber("+123456789012345678901234567890", "+123456789012345678901234567891"));
}

// --- Serial Monitor ---

// The messages of the answer, and that each stands beside its own time: line n was written at
// `start` + n.
static std::string messages(double start) {
  std::string text;
  for (JsonObjectConst row : answer["logs"].as<JsonArrayConst>()) {
    const std::string message = row["message"] | "";
    text += (text.empty() ? "" : " ") + message;
    CHECK(row["timestamp"].is<uint32_t>());
    CHECK(row["timestamp"].as<double>() == start + atoi(message.c_str()));
  }
  return text;
}
static std::string lines(int from, int to) {
  std::string text;
  for (int i = from; i <= to; ++i) text += (text.empty() ? "" : " ") + std::to_string(i);
  return text;
}
static std::string csvMessages() {
  std::string text;
  size_t at = download.find("timestamp,level");
  at = download.find('\n', at) + 1;
  while (at < download.size()) {
    const size_t end = download.find('\n', at);
    const std::string line = download.substr(at, end - at);
    const size_t quote = line.find('"');
    text += (text.empty() ? "" : " ") + line.substr(quote + 1, line.size() - quote - 2);
    at = end + 1;
  }
  return text;
}
static std::string serverLines(const char *query, double start) {
  EthernetClient client;
  handleSerialLogsGet(client, String(query));
  const std::string shown = messages(start);
  handleSerialLogsDownload(client, String(query));
  CHECK_TEXT(csvMessages(), shown);  // the file holds what the page shows
  return shown;
}

static void testServerLog() {
  memset(&gServerSerial, 0, sizeof(gServerSerial));
  const double start = now;
  CHECK_TEXT(serverLines("source=server", start), "");
  for (int i = 1; i <= 40; ++i) {
    now = start + i;
    addServerSerialLog(std::to_string(i).c_str(), "info", "test");
  }
  CHECK_TEXT(serverLines("source=server", start), lines(1, 40));
  CHECK_TEXT(serverLines("source=server&max=5", start), lines(36, 40));
  // More than the log holds: the newest ones, not the first ones it still has.
  for (int i = 41; i <= 200; ++i) {
    now = start + i;
    addServerSerialLog(std::to_string(i).c_str(), "info", "test");
    if (i == 60 || i == 61 || i == 75 || i == 200) {
      const int held = (i < SERVER_SERIAL_BUFFER_SIZE) ? i : SERVER_SERIAL_BUFFER_SIZE;
      CHECK_TEXT(serverLines("source=server", start), lines(i - SERIAL_DEFAULT_MAX_ENTRIES + 1, i));
      CHECK_TEXT(serverLines("source=server&max=60", start), lines(i - held + 1, i));
      CHECK_TEXT(serverLines("max=1", start), lines(i, i));
    }
  }
  char query[80];
  snprintf(query, sizeof(query), "source=server&since=%.0f", start + 190);
  CHECK_TEXT(serverLines(query, start), lines(191, 200));
  snprintf(query, sizeof(query), "source=server&max=3&since=%.0f", start + 190);
  CHECK_TEXT(serverLines(query, start), lines(198, 200));
  snprintf(query, sizeof(query), "source=server&since=%.0f", start + 200);
  CHECK_TEXT(serverLines(query, start), "");
}

// A client's answer to a request: its last lines, as handleSerialLog() takes them.
static void clientAnswers(const char *uid, double start, int from, int to) {
  JsonDocument note;
  note["client"] = uid;
  JsonArray logs = note["logs"].to<JsonArray>();
  for (int i = from; i <= to; ++i) {
    JsonObject line = logs.add<JsonObject>();
    line["timestamp"] = start + i;
    line["message"] = std::to_string(i);
  }
  handleSerialLog(note, now);
}
static std::string clientLines(const char *uid, double start) {
  EthernetClient client;
  handleSerialLogsGet(client, String((std::string("source=client&client=") + uid).c_str()));
  return messages(start);
}

static void testClientLogs() {
  gClientSerialBufferCount = 0;
  memset(gClientSerialBuffers, 0, sizeof(gClientSerialBuffers));
  const double start = now;
  clientAnswers("dev:1", start, 1, 20);
  CHECK_TEXT(clientLines("dev:1", start), lines(1, 20));
  // The next answer holds the lines that came with the last one too: each is kept once.
  clientAnswers("dev:1", start, 6, 25);
  CHECK_TEXT(clientLines("dev:1", start), lines(1, 25));
  clientAnswers("dev:1", start, 6, 25);
  CHECK_TEXT(clientLines("dev:1", start), lines(1, 25));
  CHECK(answer["meta"]["awaitingLogs"] == false);
  CHECK(answer["meta"]["lastLogEpoch"] == (uint32_t)(start + 25));
  clientAnswers("dev:1", start, 21, 40);
  CHECK_TEXT(clientLines("dev:1", start), lines(40 - CLIENT_SERIAL_BUFFER_SIZE + 1, 40));

  // One client more than there are buffers: the one that was heard longest ago gives its up.
  for (int c = 1; c <= MAX_CLIENT_SERIAL_LOGS; ++c) {
    now = start + 100 * c;
    clientAnswers(("dev:" + std::to_string(c)).c_str(), start, 1, 3);
  }
  now = start + 1000;
  clientAnswers("dev:1", start, 41, 41);  // the first is heard again
  clientAnswers("dev:new", start, 7, 9);
  CHECK_TEXT(clientLines("dev:new", start), lines(7, 9));
  CHECK_TEXT(clientLines("dev:2", start), "");
  CHECK_TEXT(clientLines("dev:3", start), lines(1, 3));
  CHECK(!clientLines("dev:1", start).empty());
  // One that was only asked counts as in use as well.
  now = start + 2000;
  findOrCreateClientSerialBuffer("dev:3")->lastRequestEpoch = now;
  clientAnswers("dev:next", start, 1, 1);
  CHECK_TEXT(clientLines("dev:3", start), lines(1, 3));
  CHECK_TEXT(clientLines("dev:4", start), "");
  CHECK(findOrCreateClientSerialBuffer("not a device") == nullptr);
}

int main() {
  testAlarmText();
  testContactChoices();
  testSensorsCurrent();
  testUpdateStatus();
  testSettingsPage();
  testSettingsRefused();
  testSettingKinds();
  testApiConfig();
  testSensorNumbers();
  testClientAnswer();
  testArchiveSwitch();
  testFirstPin();
  testPhoneNumbers();
  testServerLog();
  testClientLogs();
  printf("server_pages: %d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
