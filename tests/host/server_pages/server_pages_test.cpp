// Host tests for what the server answers its Contacts, Server Settings and Serial Monitor pages
// (see README.md). How the pages use it is held by server_pages_test.js.
//
//   - Contacts: addContactChoices() lists the sites and the sensor alarms a contact can be given,
//     from the stored configurations, and from the sensors of a client without one.
//   - Server Settings: buildUsbUpdateStatus() and newerFirmwareWaits(), what the update card of a
//     server that is updated over USB says.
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

struct EthernetClient {};

// The clock. A time that a float holds exactly (a multiple of 128) is among the log's lines: as a
// double, ArduinoJson writes it with 7 digits.
static double now = 1781535488.0;
static double currentEpoch() { return now; }

// The update that waits in Notehub, as the Notecard tells it.
static bool notehubReady = false;
static bool isNotehubDfuReady() { return notehubReady; }
static char gDfuVersion[32] = {0};

static bool isValidClientUid(const char *uid) { return strncmp(uid, "dev:", 4) == 0; }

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
static void beginChunkedCsvDownload(EthernetClient &, const String &name) { download = std::string(name.c_str()) + "\n"; }
static void sendChunk(EthernetClient &, const char *data, size_t length) { download.append(data, length); }
static void endChunkedResponse(EthernetClient &) {}

#include <server_pages_common.inc>
#include <server_pages_blocks.inc>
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
  testUpdateStatus();
  testServerLog();
  testClientLogs();
  printf("server_pages: %d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
