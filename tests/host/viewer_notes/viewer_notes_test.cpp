// Host tests for what the viewer and the server send each other over Notehub.
//
//   - The summary: serviceSummaryInbox() finds one within half a minute of its arrival, the newest
//     of several is the one that is shown, and what the server publishes (publishViewerSummary())
//     is what the viewer's dashboard gets (sendSensorJson()).
//   - The contacts: a person's list goes from the viewer's page to the server and back
//     (handleContactsPost() of the viewer, handleViewerContacts(), "vc" in the summary). What the
//     server's own Contacts page sets for one of them stays, and nothing is cut on the way. When
//     memory runs out on the server, the list is taken up whole or waits.
//   - What waits on the server for its contacts to read, or for memory (applyHeldContactChanges()):
//     that list, and the opt-outs of a STOP or START. None is lost while it waits.
//   - The time of the daily report, which the server's Contacts page sends with its lists: both
//     are saved, or neither is.
//   - When the summary goes out, and the daily email, which goes by the same clock: also when that
//     is set only after the server's start, and again soon when a summary could not be sent. What
//     the limit on alarm texts (checkSmsRateLimit()) goes by until then.
//   - The network profile: one from the server is used at once, and once.
//   - "Request Update": the server answers with a summary, one a minute at the most.
//
// Both sketches' code is their own text: ../tools/lift_from_sketch.py and
// ../ftp_transfer/lift_blocks.py copy it, by name, into the build folder. Between them stand a
// Notecard for each and a Notehub that takes the notes from one to the other.

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <deque>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "Arduino.h"  // the suite's stub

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
// What else String.cpp takes from the board's core, for numbers. No String here is made of one.
char *itoa(int, char *, int) { abort(); }
char *ltoa(long, char *, int) { abort(); }
char *utoa(unsigned, char *, int) { abort(); }
char *ultoa(unsigned long, char *, int) { abort(); }
char *dtostrf(double, signed char, unsigned char, char *) { abort(); }
}

#include "TankAlarm_WebAnswer.h"
#include <unistd.h>  // which the board's core brings, for the server's header:
#include FLASHSAVE_H  // TankAlarm_FlashSave.h, for its hash
#include LOCALCLOCK_H  // TankAlarm_LocalClock.h, the server's own clock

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

// --- The clocks: Notehub's time, which both sides have from their Notecard, and millis() ---

static double now = 0.0;
static uint32_t hostMillis = 0;
unsigned long millis() { return hostMillis; }
static void pass(double seconds) {
  now += seconds;
  hostMillis += (uint32_t)(seconds * 1000.0);
}

// --- note-c's JSON objects, as far as the two sketches use them ---

// They always find memory: note-c makes an object whole or gives none, which the sketches ask for.
struct NoteMemory : ArduinoJson::Allocator {
  void *allocate(size_t size) override { return malloc(size); }
  void deallocate(void *block) override { free(block); }
  void *reallocate(void *block, size_t size) override { return realloc(block, size); }
};
static NoteMemory noteMemory;

struct J {
  JsonDocument doc;
  std::vector<J *> parts;  // those that JGetObject() gave out: they go with this one
  J() : doc(&noteMemory) {}
  J(const J &) = delete;
  J &operator=(const J &) = delete;
  ~J() {
    for (J *part : parts) delete part;
  }
};
static void JDelete(J *object) { delete object; }
static J *JParse(const char *text) {
  J *object = new J();
  if (deserializeJson(object->doc, text) || !object->doc.is<JsonObject>()) {
    delete object;
    return nullptr;
  }
  return object;
}
static void JAddStringToObject(J *object, const char *name, const char *value) { object->doc[name] = value; }
static void JAddBoolToObject(J *object, const char *name, bool value) { object->doc[name] = value; }
static void JAddItemToObject(J *object, const char *name, J *item) {
  object->doc[name] = item->doc;
  delete item;
}
static J *JGetObject(J *object, const char *name) {
  if (!object->doc[name].is<JsonObject>()) return nullptr;
  J *part = new J();
  part->doc.set(object->doc[name]);
  object->parts.push_back(part);
  return part;
}
static const char *JGetString(J *object, const char *name) { return object->doc[name] | ""; }
static double JGetNumber(J *object, const char *name) { return object->doc[name] | 0.0; }
static char *JConvertToJSONString(J *object) {
  std::string text;
  serializeJson(object->doc, text);
  return strdup(text.c_str());
}
static void NoteFree(void *text) { free(text); }

// --- The Notecards ---

struct Note {
  std::string file;
  std::string body;
};
struct Notecard {
  bool answers = true;     // false: no response at all
  bool takesNotes = true;  // false: a note.add is refused
  std::deque<std::string> inbox;  // bodies of the one inbound file that is read here
  std::vector<Note> outbox;
  size_t looks = 0;  // note.get requests

  J *newRequest(const char *request) {
    J *req = new J();
    req->doc["req"] = request;
    return req;
  }
  J *requestAndResponse(J *req) {
    const std::string name = req->doc["req"] | "";
    J *rsp = nullptr;
    if (name == "note.get") ++looks;
    if (answers) {
      rsp = new J();
      if (name == "note.add") {
        if (takesNotes) {
          std::string body;
          serializeJson(req->doc["body"], body);
          outbox.push_back(Note{req->doc["file"] | "", body});
          rsp->doc["total"] = 1;
        } else {
          rsp->doc["err"] = "no room for the note";
        }
      } else if (name == "note.get") {
        CHECK_TEXT(req->doc["file"] | "", "viewer_summary.qi");
        if (inbox.empty()) {
          rsp->doc["err"] = "no notes available in queue {note-noexist}";
        } else {
          deserializeJson(rsp->doc["body"], inbox.front());
          rsp->doc["time"] = 1.0;
          if (req->doc["delete"] | false) inbox.pop_front();
        }
      }
    }
    delete req;
    return rsp;
  }
  bool sendRequest(J *req) {
    J *rsp = requestAndResponse(req);
    const bool sent = rsp && JGetString(rsp, "err")[0] == '\0';
    delete rsp;
    return sent;
  }
  void deleteResponse(J *rsp) { delete rsp; }
};

#include <viewer_notes_common.inc>

// --- The viewer ---

namespace viewer {

struct EthernetClient : HostPrint {
  std::string request;  // what the browser sends
  size_t taken = 0;
  int available() const { return (int)(request.size() - taken); }
  bool connected() const { return true; }
  int read() { return (unsigned char)request[taken++]; }
  size_t write(const uint8_t *data, size_t length) {
    printed.append((const char *)data, length);
    return length;
  }
};
static void safeSleep(unsigned long ms) { pass((double)ms / 1000.0); }

static Notecard notecard;
static double currentEpoch() { return now; }

// What its page gets
static int status = 0;
static std::string answer;
static void respondStatus(EthernetClient &, int code, const char *message) {
  status = code;
  answer = message;
}
static void respondJson(EthernetClient &, const String &body) {
  status = 200;
  answer.assign(body.length() > 0 ? body.c_str() : "", body.length());  // no memory: no text at all
}

// The file of the network profile, and the network address (ethernet_link has tests of its own
// for that)
static std::string profileFile;
static FILE *tankalarm_posix_fopen_saved(const char *path, const char *) {
  CHECK_TEXT(path, "/vcfg/viewer_net.json");
  if (profileFile.empty()) return nullptr;
  return fmemopen(&profileFile[0], profileFile.size(), "r");
}
static bool tankalarm_posix_write_file_atomic(const char *path, const char *data, size_t length) {
  CHECK_TEXT(path, "/vcfg/viewer_net.json");
  profileFile.assign(data, length);
  return true;
}
static int addressesAskedFor = 0;
static void beginEthernet() { ++addressesAskedFor; }

static char gViewerUid[48] = {0};
static char gSourceServerName[32] = {0};
static char gSourceServerUid[48] = {0};

#include <viewer_notes_viewer_blocks.inc>
static ViewerConfig gConfig;
static void handleViewerSummary(JsonDocument &doc, double epoch);
static void fetchViewerSummary();
#include <viewer_notes_viewer.inc>
#undef VIEWER_SUMMARY_FILE

}  // namespace viewer

// --- The server ---

namespace server {

struct EthernetClient {};

static Notecard notecard;
static bool clockSet = true;  // false: the Notecard does not have the time yet
static double currentEpoch() { return clockSet ? now : 0.0; }

static int status = 0;
static std::string answer;
static void respondStatus(EthernetClient &, int code, const __FlashStringHelper *message) {
  status = code;
  answer = reinterpret_cast<const char *>(message);
}
static void respondJson(EthernetClient &, const String &body, int code = 200) {
  status = code;
  answer.assign(body.length() > 0 ? body.c_str() : "", body.length());  // no memory: no text at all
}
static bool requireValidPin(EthernetClient &, const char *) { return true; }

// The settings, as far as the lifted code reads them
struct Settings {
  char serverName[32];
  bool viewerEnabled;
  uint8_t viewerNetMode;
  char viewerNetIp[16];
  char viewerNetGateway[16];
  char viewerNetSubnet[16];
  char viewerNetDns[16];
  double viewerNetRev;
  uint8_t dailyHour;
  uint8_t dailyMinute;
  int16_t dailyTzOffsetMinutes;
  uint8_t dailyDstMode;
};
static Settings gConfig;
static int settingsSaved = 0;
static bool saveConfig(const Settings &) {
  ++settingsSaved;
  return true;
}
static std::vector<double> dailyEmails;  // when each was sent
static void sendDailyEmail() { dailyEmails.push_back(now); }
static char gServerUid[48] = "dev:server";

// The stored contacts. The server's own functions keep them; here stand their file, and what the
// rules for stored files make of it (../stored_file has the tests of those).
#define FILESYSTEM_AVAILABLE
enum TankAlarmStored : uint8_t { TANKALARM_STORED_NONE, TANKALARM_STORED_READ, TANKALARM_STORED_DAMAGED, TANKALARM_STORED_UNREAD };
enum ServerStoreId : uint8_t { STORE_CONTACTS, STORE_COUNT };
static TankAlarmStored gStored[STORE_COUNT];
static bool gStoreMoveFailed[STORE_COUNT];  // true: the file takes no save until a restart
static int hostFileSystem;
static int *mbedFS = &hostFileSystem;
static std::string contactsFile;
static bool contactsRead = true;   // false: the file is there and does not read
static bool contactsWrite = true;  // false: a write of it fails
static bool loadStoreJson(uint8_t store, JsonDocument &doc, uint8_t, bool) {
  doc.clear();
  gStored[store] = TANKALARM_STORED_NONE;
  if (!contactsRead) {
    gStored[store] = TANKALARM_STORED_UNREAD;
  } else if (!contactsFile.empty()) {
    const DeserializationError err = deserializeJson(doc, contactsFile);
    if (err) doc.clear();
    gStored[store] = !err ? TANKALARM_STORED_READ
                          : (err == DeserializationError::NoMemory) ? TANKALARM_STORED_UNREAD : TANKALARM_STORED_DAMAGED;
  }
  return gStored[store] == TANKALARM_STORED_READ;
}
static bool storeMaySave(uint8_t store) { return !gStoreMoveFailed[store] && gStored[store] != TANKALARM_STORED_UNREAD; }
static bool serverWriteFileAtomic(const char *path, const char *data, size_t length) {
  CHECK_TEXT(path, "/fs/contacts_config.json");
  if (contactsWrite) contactsFile.assign(data, length);
  return contactsWrite;
}
static void respondContactsUnread(EthernetClient &) { status = 503; }
static std::vector<std::string> welcomed;
static bool sendSingleSms(const char *phone, const char *) {
  welcomed.push_back(phone);
  return true;
}
static std::vector<std::string> serverLog;
static void addServerSerialLog(const char *message, const char *, const char *) { serverLog.push_back(message); }
static std::vector<std::string> transmissions;
static void logTransmission(const char *, const char *, const char *what, const char *state, const char *) {
  transmissions.push_back(std::string(what) + " " + state);
}
static void stampSchemaVersion(J *body) { body->doc["_sv"] = NOTEFILE_SCHEMA_VERSION; }

#include <viewer_notes_server_blocks.inc>
static const ServerStoreDef kServerStores[STORE_COUNT] = {{"/fs" CONTACTS_CONFIG_PATH, "contacts", 32768UL, false}};

// The sensors' display: no configuration is kept here, and no history
struct ClientConfigSnapshot {
  char site[32];
};
struct ClientMetadata {
  float vinVoltage;
  double vinVoltageEpoch;
};
static ClientMetadata metadata;
static const ClientConfigSnapshot *findClientConfigSnapshot(const char *) { return nullptr; }
static void getConfiguredSensorDisplay(const char *, uint8_t, ConfiguredSensorDisplay &out) { memset(&out, 0, sizeof(out)); }
static bool sensorChange24h(const SensorRecord &, float *delta) {
  *delta = -1.94f;
  return true;
}
static ClientMetadata *findClientMetadata(const char *) { return &metadata; }
static double roundTo(double value, int places) {
  const double scale = pow(10.0, places);
  return round(value * scale) / scale;
}

static void publishViewerSummary();
#include <viewer_notes_server.inc>

}  // namespace server

// --- The start of each case ---

// A start of the viewer: what its flash holds stays.
static void startViewer() {
  using namespace viewer;
  notecard = Notecard();
  memset(gSensorRecords, 0, sizeof(gSensorRecords));
  gSensorRecordCount = 0;
  strlcpy(gViewerUid, "dev:viewer", sizeof(gViewerUid));
  gSourceServerName[0] = '\0';
  gSourceServerUid[0] = '\0';
  gSourceRefreshSeconds = VIEWER_SUMMARY_INTERVAL_SECONDS;
  gSourceBaseHour = VIEWER_SUMMARY_BASE_HOUR;
  gLastSummaryGeneratedEpoch = 0.0;
  gLastSummaryFetchEpoch = 0.0;
  gLastSummaryLookMs = hostMillis;
  gLastSyncedEpoch = now;
  gNotecardAvailable = true;
  gNotecardFailureCount = 0;
  gLastSuccessfulNotecardComm = 0;
  gViewerContacts = String();
  gViewerContactsSyncedEpoch = 0.0;
  gViewerContactsKnown = false;
  gNetCfgStorageOk = true;
  gEthernetStarted = false;
  gConfig = ViewerConfig();
  const uint8_t ip[4] = {192, 168, 1, 15}, gateway[4] = {192, 168, 1, 1}, subnet[4] = {255, 255, 255, 0};
  memcpy(gConfig.staticIp, ip, 4);
  memcpy(gConfig.staticGateway, gateway, 4);
  memcpy(gConfig.staticSubnet, subnet, 4);
  memcpy(gConfig.staticDns, gateway, 4);
  addressesAskedFor = 0;
  loadNetConfig();
  gEthernetStarted = true;
}

static void startServer() {
  using namespace server;
  notecard = Notecard();
  memset(gSensorRecords, 0, sizeof(gSensorRecords));
  gSensorRecordCount = 0;
  gContactsCache = String();
  gContactsCacheValid = false;
  gHeldOptOutCount = 0;
  gHeldViewerContacts = String();
  gHeldViewerContactsEpoch = 0.0;
  gHeldViewerContactsTried = false;
  gNextViewerSummaryEpoch = 0.0;
  gLastViewerSummaryEpoch = 0.0;
  gNextDailyEmailEpoch = 0.0;
  dailyEmails.clear();
  gConfig = Settings();
  strlcpy(gConfig.serverName, "Tulsa", sizeof(gConfig.serverName));
  gConfig.viewerEnabled = true;
  gConfig.dailyHour = 5;
  gConfig.dailyMinute = 30;
  settingsSaved = 0;
  contactsFile.clear();
  contactsRead = true;
  contactsWrite = true;
  gStored[STORE_CONTACTS] = TANKALARM_STORED_NONE;
  gStoreMoveFailed[STORE_CONTACTS] = false;
  serverLog.clear();
  welcomed.clear();
  transmissions.clear();
  metadata = ClientMetadata();
  scheduleNextDailyEmail();  // as setup() does
  scheduleNextViewerSummary();
}

static void start() {
  now = 1781535488.0 + 100.0;  // 15 June 2026, 15:00 UTC and some minutes
  hostMillis = 1000000;
  Serial.printed.clear();
  viewer::profileFile.clear();
  server::clockSet = true;
  startViewer();
  startServer();
}

// Notehub and its routes: what one side has sent is at the other's Notecard.
static void toTheViewer() {
  for (const Note &note : server::notecard.outbox) {
    CHECK_TEXT(note.file, "viewer_summary.qo");
    viewer::notecard.inbox.push_back(note.body);
  }
  server::notecard.outbox.clear();
}
static void toTheServer() {
  std::vector<Note> notes;
  notes.swap(viewer::notecard.outbox);
  for (const Note &note : notes) {
    JsonDocument body;
    CHECK(!deserializeJson(body, note.body));
    CHECK(body["_sv"] == NOTEFILE_SCHEMA_VERSION);
    if (note.file == "viewer_contacts.qo") {
      server::handleViewerContacts(body, now);
    } else {
      CHECK_TEXT(note.file, "viewer_request.qo");
      server::handleViewerRequest(body, now);
    }
  }
}

// loop() of the viewer for so many seconds
static void runViewer(int seconds) {
  for (int i = 0; i < seconds * 10; ++i) {
    pass(0.1);
    viewer::serviceSummaryInbox();
  }
}

// loop() of the server, as far as the daily email and the summary go
static void runServer() {
  server::serviceDailyEmail();
  server::serviceViewerSummary();
}

// --- The pages ---

static std::string text(JsonVariantConst value) {
  std::string out;
  serializeJson(value, out);
  return out;
}

static JsonDocument viewerContacts() {
  viewer::EthernetClient client;
  viewer::handleContactsGet(client);
  JsonDocument doc;
  CHECK(!deserializeJson(doc, viewer::answer));
  return doc;
}

static JsonDocument viewerSensors() {
  viewer::EthernetClient client;
  viewer::sendSensorJson(client);
  const size_t body = client.printed.find("\n\n");
  CHECK(body != std::string::npos);
  JsonDocument doc;
  CHECK(!deserializeJson(doc, client.printed.substr(body + 2)));
  CHECK(client.printed.find("Content-Length: " + std::to_string(client.printed.size() - body - 2) + "\n") !=
        std::string::npos);
  return doc;
}

// The viewer gets this request (handleWebRequests()'s way for it).
static void postOnTheViewer(const std::string &json) {
  viewer::EthernetClient client;
  client.request = "POST /api/contacts HTTP/1.1\r\nHost: 192.168.1.15\r\nContent-Length: " +
                   std::to_string(json.size()) + "\r\n\r\n" + json;
  String method, path, body;
  size_t length = 0;
  bool tooLarge = false;
  if (!viewer::readHttpRequest(client, 5000, method, path, body, length, tooLarge)) {
    viewer::respondStatus(client, 400, "Bad Request");
  } else if (method == "POST" && path == "/api/contacts") {
    viewer::handleContactsPost(client, body);
  } else {
    viewer::respondStatus(client, 404, "Not Found");
  }
}

// Saves what the viewer's contacts page posts: its whole list
static JsonDocument saveOnTheViewer(const JsonDocument &contacts) {
  postOnTheViewer(text(contacts));
  JsonDocument doc;
  if (viewer::status == 200) deserializeJson(doc, viewer::answer);
  return doc;
}

static JsonDocument stored() {
  JsonDocument doc;
  CHECK(!deserializeJson(doc, server::contactsFile));
  return doc;
}

// The same, whatever the order of an object's fields
static bool same(const JsonDocument &a, const JsonDocument &b) {
  return a.as<JsonVariantConst>() == b.as<JsonVariantConst>();
}

static JsonDocument json(const char *text) {
  JsonDocument doc;
  if (deserializeJson(doc, text)) {
    fprintf(stderr, "test fault: %s\n", text);
    abort();
  }
  return doc;
}

// The server's contacts, as its own pages may have left them: one of the office's, and two of the
// viewer's, of which one gets one alarm only and no texts, and is ticked for the admin's emails.
static const char STORED_CONTACTS[] =
    "{\"contacts\":["
    "{\"id\":\"c1\",\"name\":\"Office\",\"phone\":\"+19185550101\",\"email\":\"office@example.org\"},"
    "{\"id\":\"vc_1_0\",\"name\":\"Ann\",\"phone\":\"+19185550102\",\"cat\":\"viewer\"},"
    "{\"id\":\"vc_1_1\",\"name\":\"Ben\",\"phone\":\"+19185550103\",\"email\":\"ben@example.org\",\"cat\":\"viewer\","
    "\"alarmAssociations\":[\"dev:1_1\"]}],"
    "\"dailyReportRecipients\":[\"c1\",\"vc_1_1\"],\"smsAlertRecipients\":[\"c1\",\"vc_1_0\"],"
    "\"emailAlertRecipients\":[\"c1\",\"vc_1_1\"],\"serverSmsRecipients\":[\"c1\"],"
    "\"adminEmailRecipients\":[\"vc_1_1\",\"c1\"],"
    "\"smsOptOut\":[],\"emailOptOut\":[]}";

// The list that waits on the server (the note's body), or "".
static std::string waitingList() {
  const String &list = server::gHeldViewerContacts;
  return list.length() > 0 ? std::string(list.c_str(), list.length()) : std::string();
}
// loop() of the server tries once a minute what waits.
static void minutePasses() {
  pass(60.0);
  server::applyHeldContactChanges();
}
// The entries of one of the server's lists, as one text.
static std::string joined(const std::vector<std::string> &list) {
  std::string all;
  for (const std::string &entry : list) all += (all.empty() ? "" : ", ") + entry;
  return all;
}
// How many lines of the server's log begin like this.
static int logged(const char *start) {
  int lines = 0;
  for (const std::string &line : server::serverLog) lines += line.compare(0, strlen(start), start) == 0 ? 1 : 0;
  return lines;
}

// Both sides know the same list.
static void startWithContacts() {
  start();
  server::contactsFile = STORED_CONTACTS;
  server::publishViewerSummary();
  toTheViewer();
  runViewer(31);
}

// --- The summary ---

static void addSensor(const char *uid, const char *label, float level, float mA) {
  server::SensorRecord &rec = server::gSensorRecords[server::gSensorRecordCount++];
  strlcpy(rec.clientUid, uid, sizeof(rec.clientUid));
  strlcpy(rec.site, "Cox", sizeof(rec.site));
  strlcpy(rec.label, label, sizeof(rec.label));
  strlcpy(rec.objectType, "gas", sizeof(rec.objectType));
  strlcpy(rec.sensorType, "currentLoop", sizeof(rec.sensorType));
  strlcpy(rec.measurementUnit, "psi", sizeof(rec.measurementUnit));
  strlcpy(rec.alarmType, "clear", sizeof(rec.alarmType));
  rec.sensorIndex = 1;
  rec.currentValue = level;
  rec.sensorMa = mA;
  rec.lastUpdateEpoch = 1781535488.0;  // a multiple of 128: a float holds it
}

static void testSummary() {
  start();
  addSensor("dev:1", "Wellhead", 31.84f, 14.17f);
  addSensor("dev:2", "New", NAN, 0.0f);      // no reading yet
  addSensor("dev:3", "Empty", 0.0f, 4.0f);  // a 0 is a reading
  server::metadata.vinVoltage = 11.94f;
  server::metadata.vinVoltageEpoch = now - 3600.0;

  now = 1781535488.0 + 128.0;  // the summary's own time is one that a float holds, too
  server::publishViewerSummary();
  toTheViewer();
  CHECK(viewerSensors()["rc"] == 0);
  runViewer(31);
  JsonDocument page = viewerSensors();
  CHECK(page["rc"] == 3);
  CHECK_TEXT(text(page["sn"]), "\"Tulsa\"");
  CHECK_TEXT(text(page["si"]), "\"dev:server\"");
  // Whole seconds, all of them
  CHECK_TEXT(text(page["ge"]), "1781535616");
  CHECK_TEXT(text(page["sensors"][0]["u"]), "1781535488");
  CHECK(page["lf"].is<uint32_t>() && page["ls"].is<uint32_t>() && page["nf"].is<uint32_t>());
  CHECK(page["lf"].as<double>() >= 1781535616.0 && page["lf"].as<double>() <= now);
  // The server's next one by its clock: 18:00 UTC
  CHECK_TEXT(text(page["nf"]), std::to_string(1781481600 + 18 * 3600));
  CHECK_TEXT(text(page["sensors"][0]["l"]), "31.8");
  CHECK_TEXT(text(page["sensors"][0]["ma"]), "14.17");
  CHECK_TEXT(text(page["sensors"][0]["d"]), "-1.9");
  CHECK_TEXT(text(page["sensors"][0]["v"]), "11.94");
  CHECK_TEXT(text(page["sensors"][0]["mu"]), "\"psi\"");
  CHECK_TEXT(text(page["sensors"][1]["n"]), "\"New\"");
  CHECK_TEXT(text(page["sensors"][1]["l"]), "null");
  CHECK_TEXT(text(page["sensors"][2]["l"]), "0");
}

static void testSummaryInbox() {
  // A look every 30 seconds, not with every pass of loop()
  start();
  runViewer(3600);
  CHECK(viewer::notecard.looks >= 118 && viewer::notecard.looks <= 120);

  // Whenever one comes, it is shown within half a minute.
  start();
  for (int i = 0; i < 40; ++i) {
    runViewer(97);
    server::gConfig.serverName[0] = (char)('A' + i % 26);
    server::publishViewerSummary();
    toTheViewer();
    runViewer(31);
    CHECK_TEXT(text(viewerSensors()["sn"]), std::string("\"") + server::gConfig.serverName + "\"");
    CHECK(viewer::notecard.inbox.empty());
  }

  // Several at once, as after a night without power: the newest is what is shown, also when there
  // are more than one look takes.
  start();
  for (int i = 0; i < 45; ++i) {
    snprintf(server::gConfig.serverName, sizeof(server::gConfig.serverName), "Server %d", i);
    server::publishViewerSummary();
  }
  toTheViewer();
  runViewer(31);
  CHECK(viewer::notecard.inbox.size() == 25);
  runViewer(62);
  CHECK(viewer::notecard.inbox.empty());
  CHECK_TEXT(text(viewerSensors()["sn"]), "\"Server 44\"");

  // The Notecard does not answer: after five looks it counts as unavailable, and loop()'s health
  // check asks for it from then on.
  start();
  viewer::notecard.answers = false;
  runViewer(3600);
  CHECK(!viewer::gNotecardAvailable);
  CHECK(viewer::notecard.looks == NOTECARD_FAILURE_THRESHOLD);
  // It is back: the looks go on.
  viewer::notecard.answers = true;
  viewer::gNotecardAvailable = true;
  server::publishViewerSummary();
  toTheViewer();
  runViewer(31);
  CHECK(viewer::notecard.inbox.empty());
}

// --- The contacts ---

static void testContactsRoundTrip() {
  startWithContacts();
  JsonDocument page = viewerContacts();
  CHECK_TEXT(text(page["contacts"]),
             "[{\"id\":\"vc_1_0\",\"name\":\"Ann\",\"phone\":\"+19185550102\"},"
             "{\"id\":\"vc_1_1\",\"name\":\"Ben\",\"phone\":\"+19185550103\",\"email\":\"ben@example.org\"}]");
  CHECK(page["synced"].is<uint32_t>() && page["synced"].as<double>() <= now && page["synced"].as<double>() > now - 31.0);

  // A third person is added on the viewer's page.
  JsonObject added = page["contacts"].add<JsonObject>();
  added["name"] = "Cy";
  added["phone"] = "+19185550104";
  added["email"] = "cy@example.org";
  JsonDocument answer = saveOnTheViewer(page);
  CHECK(answer["success"] == true);
  // The page reads the list again: the new contact has its id.
  JsonDocument again = viewerContacts();
  CHECK(again["contacts"].size() == 3);
  const std::string id = again["contacts"][2]["id"] | "";
  CHECK(id.compare(0, 3, "vc_") == 0);
  CHECK(id.size() > 8);

  toTheServer();
  CHECK_TEXT(joined(server::transmissions), "viewer_summary outbox, viewer_contacts applied, viewer_summary outbox");
  JsonDocument kept = stored();
  CHECK(kept["contacts"].size() == 4);
  CHECK_TEXT(text(kept["contacts"][0]), text(json(STORED_CONTACTS)["contacts"][0]));  // the office's
  // Ben still gets the one alarm, and no texts; his place in the daily report is as it was.
  CHECK_TEXT(text(kept["contacts"][2]["alarmAssociations"]), "[\"dev:1_1\"]");
  CHECK_TEXT(text(kept["contacts"][2]["cat"]), "\"viewer\"");
  CHECK_TEXT(text(kept["smsAlertRecipients"]), "[\"c1\",\"vc_1_0\",\"" + id + "\"]");
  CHECK_TEXT(text(kept["emailAlertRecipients"]), "[\"c1\",\"vc_1_1\",\"" + id + "\"]");
  CHECK_TEXT(text(kept["dailyReportRecipients"]), "[\"c1\",\"vc_1_1\"]");
  CHECK_TEXT(text(kept["serverSmsRecipients"]), "[\"c1\"]");
  CHECK_TEXT(text(kept["adminEmailRecipients"]), "[\"vc_1_1\",\"c1\"]");  // nobody is put there by a viewer
  CHECK(server::welcomed.size() == 1 && server::welcomed[0] == "+19185550104");

  // The server's answer is a summary with the list: the viewer's stays what it was.
  toTheViewer();
  runViewer(31);
  CHECK_TEXT(text(viewerContacts()["contacts"]), text(again["contacts"]));

  // Saved again without a change: nothing changes, and nobody gets a text.
  saveOnTheViewer(viewerContacts());
  toTheServer();
  CHECK(same(stored(), kept));
  CHECK(server::welcomed.size() == 1);

  // Two new ones at once have ids of their own, and so has one that comes a second later.
  page = viewerContacts();
  page["contacts"].add<JsonObject>().set(json("{\"name\":\"Di\",\"phone\":\"+19185550105\"}").as<JsonObjectConst>());
  page["contacts"].add<JsonObject>().set(json("{\"name\":\"Ed\",\"phone\":\"+19185550106\"}").as<JsonObjectConst>());
  saveOnTheViewer(page);
  pass(1.0);
  page = viewerContacts();
  page["contacts"].add<JsonObject>().set(json("{\"name\":\"Flo\",\"phone\":\"+19185550107\"}").as<JsonObjectConst>());
  saveOnTheViewer(page);
  page = viewerContacts();
  CHECK(page["contacts"].size() == 6);
  for (size_t i = 0; i < 6; ++i) {
    for (size_t j = i + 1; j < 6; ++j) CHECK(page["contacts"][i]["id"] != page["contacts"][j]["id"]);
  }
}

static void testContactChanges() {
  // Another name, and a number written another way: the alarms and the switches stay.
  startWithContacts();
  JsonDocument page = viewerContacts();
  page["contacts"][1]["name"] = "Benjamin";
  page["contacts"][1]["phone"] = "(918) 555-0103";
  saveOnTheViewer(page);
  toTheServer();
  JsonDocument kept = stored();
  CHECK_TEXT(text(kept["contacts"][2]["name"]), "\"Benjamin\"");
  CHECK_TEXT(text(kept["contacts"][2]["phone"]), "\"(918) 555-0103\"");
  CHECK_TEXT(text(kept["contacts"][2]["alarmAssociations"]), "[\"dev:1_1\"]");
  CHECK_TEXT(text(kept["smsAlertRecipients"]), "[\"c1\",\"vc_1_0\"]");
  CHECK(server::welcomed.empty());

  // Another number: that is a new one to get texts at.
  page = viewerContacts();
  page["contacts"][1]["phone"] = "+19185550199";
  saveOnTheViewer(page);
  toTheServer();
  kept = stored();
  CHECK_TEXT(text(kept["smsAlertRecipients"]), "[\"c1\",\"vc_1_0\",\"vc_1_1\"]");
  CHECK_TEXT(text(kept["contacts"][2]["alarmAssociations"]), "[\"dev:1_1\"]");
  CHECK(server::welcomed.size() == 1 && server::welcomed[0] == "+19185550199");

  // The email address gone, and one for Ann
  page = viewerContacts();
  page["contacts"][1].remove("email");
  page["contacts"][0]["email"] = "ann@example.org";
  saveOnTheViewer(page);
  toTheServer();
  kept = stored();
  CHECK(kept["contacts"][2]["email"].isNull());
  CHECK_TEXT(text(kept["contacts"][1]["email"]), "\"ann@example.org\"");
  CHECK_TEXT(text(kept["emailAlertRecipients"]), "[\"c1\",\"vc_1_1\",\"vc_1_0\"]");

  // The admin has switched Ann's emails off: another name leaves them off, another address does not.
  JsonDocument admin = stored();
  admin["emailAlertRecipients"].remove(2);
  server::EthernetClient client;
  server::handleContactsPost(client, String(text(admin).c_str()));
  page = viewerContacts();
  page["contacts"][0]["name"] = "Anna";
  page["contacts"][0]["email"] = "Ann@Example.org";
  saveOnTheViewer(page);
  toTheServer();
  CHECK_TEXT(text(stored()["emailAlertRecipients"]), "[\"c1\",\"vc_1_1\"]");
  page["contacts"][0]["email"] = "anna@example.org";
  saveOnTheViewer(page);
  toTheServer();
  CHECK_TEXT(text(stored()["emailAlertRecipients"]), "[\"c1\",\"vc_1_1\",\"vc_1_0\"]");

  // Ann is removed: from every list. The office's contact is not the viewer's to remove.
  page = viewerContacts();
  page["contacts"].remove(0);
  saveOnTheViewer(page);
  toTheServer();
  kept = stored();
  CHECK(kept["contacts"].size() == 2);
  CHECK_TEXT(text(kept["contacts"][0]["id"]), "\"c1\"");
  CHECK_TEXT(text(kept["smsAlertRecipients"]), "[\"c1\",\"vc_1_1\"]");
  CHECK_TEXT(text(kept["emailAlertRecipients"]), "[\"c1\",\"vc_1_1\"]");
  CHECK_TEXT(text(kept["dailyReportRecipients"]), "[\"c1\",\"vc_1_1\"]");
  CHECK_TEXT(text(kept["adminEmailRecipients"]), "[\"vc_1_1\",\"c1\"]");

  // All of them
  saveOnTheViewer(json("{\"contacts\":[]}"));
  toTheServer();
  kept = stored();
  CHECK(kept["contacts"].size() == 1);
  CHECK_TEXT(text(kept["smsAlertRecipients"]), "[\"c1\"]");
  CHECK_TEXT(text(kept["adminEmailRecipients"]), "[\"c1\"]");
  toTheViewer();
  runViewer(31);
  CHECK_TEXT(text(viewerContacts()["contacts"]), "[]");
}

// Long names and addresses arrive as they were typed. And a viewer up to v2.3.1, which keeps 31
// characters of a name, 19 of a number and 47 of an address, takes nothing off the stored ones by
// sending its list back.
static void testLongContacts() {
  const std::string name = "Maximiliane von und zu Lerchenfeld-Oberhausen (night shift)";
  const std::string phone = "+1 (918) 555-0108 ext. 12345";
  const std::string email = "maximiliane.lerchenfeld-oberhausen.night.shift@operations.example.org";
  startWithContacts();
  JsonDocument page = viewerContacts();
  JsonObject added = page["contacts"].add<JsonObject>();
  added["name"] = name;
  added["phone"] = phone;
  added["email"] = email;
  saveOnTheViewer(page);
  toTheServer();
  toTheViewer();
  runViewer(31);
  JsonDocument kept = stored();
  CHECK_TEXT(kept["contacts"][3]["name"].as<std::string>(), name);
  CHECK_TEXT(kept["contacts"][3]["phone"].as<std::string>(), phone);
  CHECK_TEXT(kept["contacts"][3]["email"].as<std::string>(), email);
  page = viewerContacts();
  CHECK_TEXT(page["contacts"][2]["name"].as<std::string>(), name);
  CHECK_TEXT(page["contacts"][2]["phone"].as<std::string>(), phone);
  CHECK_TEXT(page["contacts"][2]["email"].as<std::string>(), email);

  // The older viewer's list
  JsonDocument note;
  note["_sv"] = NOTEFILE_SCHEMA_VERSION;
  note["vi"] = "dev:viewer";
  note["contacts"] = page["contacts"];
  note["contacts"][2]["name"] = name.substr(0, 31);
  note["contacts"][2]["phone"] = phone.substr(0, 19);
  note["contacts"][2]["email"] = email.substr(0, 47);
  server::handleViewerContacts(note, now);
  CHECK(same(stored(), kept));

  // Changed by a person behind what the older viewer keeps
  note["contacts"][2]["name"] = name.substr(0, 40) + " (day shift)";
  note["contacts"][2]["phone"] = phone.substr(0, 23) + " 77";
  note["contacts"][2]["email"] = email.substr(0, 52) + "@example.org";
  server::handleViewerContacts(note, now);
  kept = stored();
  CHECK_TEXT(kept["contacts"][3]["name"].as<std::string>(), name.substr(0, 40) + " (day shift)");
  CHECK_TEXT(kept["contacts"][3]["phone"].as<std::string>(), phone.substr(0, 23) + " 77");
  CHECK_TEXT(kept["contacts"][3]["email"].as<std::string>(), email.substr(0, 52) + "@example.org");

  // Shortened by a person, to another length: that is what they want.
  note["contacts"][2]["name"] = name.substr(0, 11);
  note["contacts"][2]["phone"] = phone.substr(0, 17);
  note["contacts"][2]["email"] = "m@example.org";
  server::handleViewerContacts(note, now);
  kept = stored();
  CHECK_TEXT(kept["contacts"][3]["name"].as<std::string>(), name.substr(0, 11));
  CHECK_TEXT(kept["contacts"][3]["phone"].as<std::string>(), phone.substr(0, 17));
  CHECK_TEXT(kept["contacts"][3]["email"].as<std::string>(), "m@example.org");

  // Twelve of the longest that the page lets through fit in what the viewer reads of a request.
  JsonDocument full;
  for (int i = 0; i < 12; ++i) {
    JsonObject c = full["contacts"].add<JsonObject>();
    c["name"] = std::string(60, 'n');
    c["phone"] = std::string(20, '1');
    c["email"] = std::string(240, 'e') + "@example.org";
  }
  CHECK(text(full).size() < 8192);
  CHECK(saveOnTheViewer(full)["success"] == true);
  CHECK(viewerContacts()["contacts"].size() == 12);
}

static void testContactsRefused() {
  startWithContacts();
  const std::string before = text(viewerContacts());

  saveOnTheViewer(json("{\"contacts\":[{\"name\":\"Nobody\"}]}"));  // neither a phone nor an email
  CHECK(viewer::status == 400);
  saveOnTheViewer(json("{\"contacts\":[{\"phone\":\"+19185550104\"}]}"));
  CHECK(viewer::status == 400);
  saveOnTheViewer(json("{}"));
  CHECK(viewer::status == 400);
  postOnTheViewer("{\"contacts\":[");
  CHECK(viewer::status == 400);
  JsonDocument many;
  for (int i = 0; i < 13; ++i) many["contacts"].add<JsonObject>().set(json("{\"name\":\"N\",\"phone\":\"1\"}").as<JsonObjectConst>());
  saveOnTheViewer(many);
  CHECK(viewer::status == 400);
  CHECK(viewer::notecard.outbox.empty());
  CHECK_TEXT(text(viewerContacts()), before);

  // The Notecard does not take the note: the page is told, and the list stays as it was.
  viewer::notecard.takesNotes = false;
  JsonDocument page = viewerContacts();
  page["contacts"].remove(0);
  CHECK(saveOnTheViewer(page)["success"] == false);
  CHECK_TEXT(text(viewerContacts()), before);
  viewer::notecard.takesNotes = true;
  viewer::notecard.answers = false;
  CHECK(saveOnTheViewer(page)["success"] == false);
  viewer::notecard.answers = true;
  viewer::gNotecardAvailable = false;
  CHECK(saveOnTheViewer(page)["success"] == false);
  CHECK_TEXT(text(viewerContacts()), before);

  // The server cannot read its stored contacts: the list waits, and nothing is written. It is tried
  // once a minute, and the log says once that it waits. A newer list takes its place.
  startWithContacts();
  page = viewerContacts();
  page["contacts"].remove(0);
  server::contactsRead = false;
  server::serverLog.clear();
  for (int lists = 1; lists <= 2; ++lists) {
    page["contacts"][0]["name"] = lists == 1 ? "Benjamin" : "Ben (night)";
    saveOnTheViewer(page);
    const std::string note = viewer::notecard.outbox[0].body;
    toTheServer();
    for (int minute = 0; minute < 3; ++minute) {
      CHECK_TEXT(waitingList(), note);
      CHECK_TEXT(server::contactsFile, STORED_CONTACTS);
      minutePasses();
    }
    CHECK(logged("Viewer contacts held in memory: the stored contacts could not be read") == lists);
    CHECK(server::serverLog.size() == (size_t)lists);
  }
  CHECK(server::notecard.outbox.empty());
  server::contactsRead = true;
  minutePasses();
  CHECK_TEXT(waitingList(), "");
  CHECK_TEXT(text(stored()["contacts"][1]["name"]), "\"Ben (night)\"");
  CHECK(stored()["contacts"].size() == 2 && server::notecard.outbox.size() == 1);

  // The contacts are too large for their file with this list, or the file takes no save until a
  // restart: no later try would keep it. The viewer is told by the old one, and nobody gets a text
  // for a list that does not count.
  const JsonDocument cy = json("{\"name\":\"Cy\",\"phone\":\"+19185550104\"}");
  for (int tooLarge = 0; tooLarge < 2; ++tooLarge) {
    startWithContacts();
    page = viewerContacts();
    page["contacts"].add(cy);
    saveOnTheViewer(page);
    if (tooLarge) {  // the file is as large as one can be
      JsonDocument full = stored();
      full["pad"] = "";
      full["pad"] = std::string(server::kServerStores[server::STORE_CONTACTS].maxBytes - text(full).size(), 'x');
      server::contactsFile = text(full);
    }
    server::gStoreMoveFailed[server::STORE_CONTACTS] = !tooLarge;
    const std::string file = server::contactsFile;
    server::notecard.outbox.clear();
    server::serverLog.clear();
    server::transmissions.clear();
    toTheServer();
    CHECK_TEXT(waitingList(), "");
    CHECK_TEXT(server::contactsFile, file);
    CHECK(server::welcomed.empty());
    CHECK(logged("Viewer contacts not updated") == 1 && logged("Viewer contacts held") == 0);
    CHECK_TEXT(joined(server::transmissions), "viewer_contacts error, viewer_summary outbox");
    toTheViewer();
    runViewer(31);
    CHECK_TEXT(text(viewerContacts()["contacts"]), text(json(before.c_str())["contacts"]));
  }

  // The write fails: the list is in use, and it is in the file with the next save that works.
  startWithContacts();
  page = viewerContacts();
  page["contacts"].add(cy);
  saveOnTheViewer(page);
  server::contactsWrite = false;
  server::notecard.outbox.clear();
  server::transmissions.clear();
  toTheServer();
  CHECK_TEXT(waitingList(), "");
  CHECK_TEXT(server::contactsFile, STORED_CONTACTS);
  CHECK(server::welcomed.size() == 1);
  CHECK_TEXT(joined(server::transmissions), "viewer_contacts error, viewer_summary outbox");
  toTheViewer();
  runViewer(31);
  CHECK(viewerContacts()["contacts"].size() == 3);
  server::contactsWrite = true;
  server::holdOptOut("+19185550102", false, true);
  minutePasses();
  CHECK(stored()["contacts"].size() == 4);
  CHECK_TEXT(text(stored()["smsOptOut"]), "[\"+19185550102\"]");
}

// The viewer's list is in its memory only. What it sends is always the whole list, and the server
// drops the contacts that this lacks: from a start until the server's list is here, a contact that
// was added took all the others from the server.
static void testContactsNotKnown() {
  const JsonDocument cy = json("{\"name\":\"Cy\",\"phone\":\"+19185550104\"}");
  startWithContacts();
  CHECK(viewerContacts()["known"] == true);
  startViewer();
  JsonDocument page = viewerContacts();
  CHECK(page["known"] == false && page["synced"] == 0 && page["contacts"].size() == 0);
  page["contacts"].add(cy);
  saveOnTheViewer(page);
  CHECK(viewer::status == 503);
  CHECK(viewer::answer.find("nothing was saved") != std::string::npos);
  CHECK(viewer::answer.find("Request Update") != std::string::npos);
  CHECK(viewer::notecard.outbox.empty());
  CHECK_TEXT(text(viewerContacts()["contacts"]), "[]");
  // As the page says: Request Update brings the list, and then it can be changed.
  viewer::EthernetClient client;
  viewer::handleRequestUpdatePost(client);
  toTheServer();
  toTheViewer();
  runViewer(31);
  page = viewerContacts();
  CHECK(page["known"] == true && page["contacts"].size() == 2);
  page["contacts"].add(cy);
  CHECK(saveOnTheViewer(page)["success"] == true);
  toTheServer();
  CHECK(stored()["contacts"].size() == 4);

  // A server that has no contacts at all says so, and the first one can be added here.
  start();
  server::publishViewerSummary();
  CHECK(server::notecard.outbox.size() == 1);
  CHECK(server::notecard.outbox[0].body.find("\"vc\":[]") != std::string::npos);
  toTheViewer();
  runViewer(31);
  page = viewerContacts();
  CHECK(page["known"] == true && page["synced"].as<double>() > 0.0 && page["contacts"].size() == 0);
  page["contacts"].add(cy);
  CHECK(saveOnTheViewer(page)["success"] == true);
  toTheServer();
  CHECK(stored()["contacts"].size() == 1);

  // One up to v2.3.1 sends no list then.
  start();
  viewer::notecard.inbox.push_back("{\"sn\":\"Tulsa\",\"si\":\"dev:server\",\"sensors\":[]}");
  runViewer(31);
  CHECK(viewerContacts()["known"] == true && viewerContacts()["contacts"].size() == 0);

  // The server's admin has added a contact for the viewer, and then the server cannot read its
  // contacts. The viewer shows its list still, without the new one, and changes nothing: its next
  // save took that contact away once the server could read them again.
  startWithContacts();
  const std::string before = text(viewerContacts()["contacts"]);
  JsonDocument admin = stored();
  admin["contacts"].add(
      json("{\"id\":\"vc_3_0\",\"name\":\"Dee\",\"phone\":\"+19185550105\",\"cat\":\"viewer\"}"));
  server::contactsFile = text(admin);
  server::contactsRead = false;
  server::publishViewerSummary();
  CHECK(server::notecard.outbox.size() == 1);
  const std::string summary = server::notecard.outbox[0].body;
  CHECK(summary.find("\"vcu\":true") != std::string::npos);
  CHECK(summary.find("\"vc\":") == std::string::npos);
  toTheViewer();
  runViewer(31);
  page = viewerContacts();
  CHECK(page["known"] == false);
  CHECK_TEXT(text(page["contacts"]), before);
  page["contacts"].add(cy);
  saveOnTheViewer(page);
  CHECK(viewer::status == 503 && viewer::notecard.outbox.empty());
  CHECK_TEXT(text(viewerContacts()["contacts"]), before);
  // Request Update once they read: now it has all of them, and its next save keeps them.
  server::contactsRead = true;
  pass(120.0);  // the server answers one request a minute
  viewer::handleRequestUpdatePost(client);
  toTheServer();
  toTheViewer();
  runViewer(31);
  page = viewerContacts();
  CHECK(page["known"] == true && page["contacts"].size() == 3);
  page["contacts"].add(cy);
  CHECK(saveOnTheViewer(page)["success"] == true);
  toTheServer();
  CHECK(stored()["contacts"].size() == 5);
  CHECK_TEXT(text(stored()["contacts"][3]["name"]), "\"Dee\"");
  // A viewer that has started since still knows nothing.
  startViewer();
  viewer::notecard.inbox.push_back(summary);
  runViewer(31);
  CHECK(viewerContacts()["known"] == false);
  saveOnTheViewer(json("{\"contacts\":[]}"));
  CHECK(viewer::status == 503 && viewer::notecard.outbox.empty());

  // Damaged contacts are lost on the server: nothing is left there for a list from the viewer to
  // take away. The viewer's own may be the last copy, and a change made there brings it back.
  startWithContacts();
  server::contactsFile = "{\"contacts\":[{\"id\":\"c1\"";
  server::publishViewerSummary();
  CHECK(server::notecard.outbox.size() == 1);
  CHECK(server::notecard.outbox[0].body.find("\"vc") == std::string::npos);  // neither of the two
  toTheViewer();
  runViewer(31);
  page = viewerContacts();
  CHECK(page["known"] == true);
  CHECK_TEXT(text(page["contacts"]), before);
  page["contacts"].add(cy);
  CHECK(saveOnTheViewer(page)["success"] == true);
  toTheServer();
  CHECK(stored()["contacts"].size() == 3);
  CHECK_TEXT(text(stored()["contacts"][0]["name"]), "\"Ann\"");
}

// Memory runs out on the viewer: each request for it is refused once, and once with all those that
// come after it. A list that was cut short went to the server as if it were all of it, or stood here
// until the next save sent it.
static void testViewerShortOfMemory() {
  const JsonDocument cy = json("{\"id\":\"vc_2_0\",\"name\":\"Cy\",\"phone\":\"+19185550104\"}");
  startWithContacts();
  const JsonDocument before = viewerContacts();
  JsonDocument page = before;
  page["contacts"].add(cy);
  const std::string wanted = text(page["contacts"]);
  saveOnTheViewer(page);
  const std::string wantedNote = viewer::notecard.outbox[0].body;
  CHECK_TEXT(text(json(wantedNote.c_str())["contacts"]), wanted);

  // A save
  int saved = 0, refused = 0;
  for (int fromThereOn = 0; fromThereOn < 2; ++fromThereOn) {
    for (unsigned long request = 1;; ++request) {
      startWithContacts();
      memoryAsked = 0;
      memoryRefusedFrom = request;
      memoryRefusedTo = fromThereOn ? ULONG_MAX : request;
      postOnTheViewer(text(page));
      memoryRefusedFrom = 0;
      const bool wasRefused = memoryAsked >= request;
      if (!viewer::notecard.outbox.empty()) {
        CHECK(viewer::notecard.outbox.size() == 1);
        CHECK_TEXT(viewer::notecard.outbox[0].body, wantedNote);
        CHECK_TEXT(text(viewerContacts()["contacts"]), wanted);
        ++saved;
      } else {
        // Nothing went out, and the page does not take it for saved.
        CHECK(wasRefused);
        JsonDocument told;
        CHECK(viewer::status != 200 || deserializeJson(told, viewer::answer) || told["success"] == false);
        CHECK_TEXT(text(viewerContacts()), text(before));
        ++refused;
        CHECK(saveOnTheViewer(page)["success"] == true);  // the next try
        CHECK_TEXT(text(viewerContacts()["contacts"]), wanted);
      }
      if (!wasRefused) break;
    }
  }
  CHECK(saved >= 5 && refused >= 100);
  // Of a request that came whole, the page is not told that something is wrong with it.
  for (unsigned long request = 1;; ++request) {
    viewer::EthernetClient client;
    startWithContacts();
    const String body(text(page).c_str());
    memoryAsked = 0;
    memoryRefusedFrom = memoryRefusedTo = request;
    viewer::handleContactsPost(client, body);
    memoryRefusedFrom = 0;
    CHECK(viewer::status == 503 || viewer::status == 200);
    if (memoryAsked < request) break;
  }

  // The page asks for the list: it gets all of it, or an error.
  int whole = 0;
  refused = 0;
  for (int fromThereOn = 0; fromThereOn < 2; ++fromThereOn) {
    for (unsigned long request = 1;; ++request) {
      viewer::EthernetClient client;
      startWithContacts();
      memoryAsked = 0;
      memoryRefusedFrom = request;
      memoryRefusedTo = fromThereOn ? ULONG_MAX : request;
      viewer::handleContactsGet(client);
      memoryRefusedFrom = 0;
      if (viewer::status == 200) {
        CHECK_TEXT(viewer::answer, text(before));
        ++whole;
      } else {
        CHECK(viewer::status == 503);
        ++refused;
      }
      if (memoryAsked < request) break;
    }
  }
  CHECK(whole >= 2 && refused >= 10);

  // A summary comes with a contact that the server's admin has added.
  int taken = 0, missed = 0;
  for (int fromThereOn = 0; fromThereOn < 2; ++fromThereOn) {
    for (unsigned long request = 1;; ++request) {
      startWithContacts();
      JsonDocument admin = stored();
      admin["contacts"].add(cy);
      admin["contacts"][3]["cat"] = "viewer";
      server::contactsFile = text(admin);
      server::publishViewerSummary();
      toTheViewer();
      memoryAsked = 0;
      memoryRefusedFrom = request;
      memoryRefusedTo = fromThereOn ? ULONG_MAX : request;
      viewer::fetchViewerSummary();
      memoryRefusedFrom = 0;
      CHECK(viewer::notecard.inbox.empty());
      const bool wasRefused = memoryAsked >= request;
      if (viewerContacts()["known"] == true) {
        CHECK_TEXT(text(viewerContacts()["contacts"]), wanted);
        ++taken;
      } else {
        // The list is the one before, and nothing can be made of it: a save would take the new
        // contact from the server again. The next summary brings it.
        CHECK(wasRefused);
        CHECK_TEXT(text(viewerContacts()["contacts"]), text(before["contacts"]));
        CHECK(viewerContacts()["synced"] == before["synced"]);
        saveOnTheViewer(viewerContacts());
        CHECK(viewer::status == 503 && viewer::notecard.outbox.empty());
        ++missed;
        server::publishViewerSummary();
        toTheViewer();
        runViewer(31);
        CHECK(viewerContacts()["known"] == true);
        CHECK_TEXT(text(viewerContacts()["contacts"]), wanted);
      }
      if (!wasRefused) break;
    }
  }
  CHECK(taken >= 2 && missed >= 10);
}

// Memory runs out while the server takes up a list: each request for it is refused once, and once
// with all those that come after it. The list is taken up whole then, or it waits and is taken up
// by the next try. A former entry that found no memory for its copy made the contact a new one:
// it got every alarm, and texts that the admin had switched off for it.
static void testContactsShortOfMemory() {
  // Two of the three stay, one of them with another name, and one is new.
  static const char NEW_LIST[] =
      "{\"vi\":\"dev:viewer\",\"contacts\":["
      "{\"id\":\"vc_1_0\",\"name\":\"Ann\",\"phone\":\"+19185550102\"},"
      "{\"id\":\"vc_1_1\",\"name\":\"Benjamin\",\"phone\":\"+19185550103\",\"email\":\"ben@example.org\"},"
      "{\"id\":\"vc_2_0\",\"name\":\"Cy\",\"phone\":\"+19185550104\",\"email\":\"cy@example.org\"}]}";
  startWithContacts();
  JsonDocument note = json(NEW_LIST);
  server::handleViewerContacts(note, now);
  const std::string whole = server::contactsFile;
  const std::string viewersBefore = text(viewerContacts()["contacts"]);
  toTheViewer();
  runViewer(31);
  const std::string viewersAfter = text(viewerContacts()["contacts"]);
  CHECK_TEXT(viewersAfter, text(json(NEW_LIST)["contacts"]));
  CHECK_TEXT(text(stored()["contacts"][2]["alarmAssociations"]), "[\"dev:1_1\"]");
  CHECK_TEXT(text(stored()["smsAlertRecipients"]), "[\"c1\",\"vc_1_0\",\"vc_2_0\"]");
  CHECK(server::welcomed.size() == 1);

  int held = 0, takenUp = 0, told = 0, dropped = 0;
  for (int fromThereOn = 0; fromThereOn < 2; ++fromThereOn) {
    for (unsigned long request = 1;; ++request) {
      startWithContacts();
      server::notecard.outbox.clear();
      server::serverLog.clear();
      note = json(NEW_LIST);
      memoryAsked = 0;
      memoryRefusedFrom = request;
      memoryRefusedTo = fromThereOn ? ULONG_MAX : request;
      server::handleViewerContacts(note, now);
      memoryRefusedFrom = 0;
      const bool refused = memoryAsked >= request;
      if (logged("Viewer contacts dropped") > 0) {
        // Not even memory for the list itself. The viewer has shown it as taken since it sent it,
        // and hears in half a minute what stands.
        CHECK(refused && fromThereOn == 1);
        CHECK_TEXT(server::contactsFile, STORED_CONTACTS);
        CHECK(waitingList().empty() && server::welcomed.empty() && server::notecard.outbox.empty());
        ++dropped;
        saveOnTheViewer(json(NEW_LIST));
        viewer::notecard.outbox.clear();
        CHECK_TEXT(text(viewerContacts()["contacts"]), viewersAfter);
        pass(31.0);
        runServer();
        toTheViewer();
        runViewer(31);
        CHECK_TEXT(text(viewerContacts()["contacts"]), viewersBefore);
        continue;
      }
      if (!waitingList().empty()) {
        CHECK(refused);
        CHECK_TEXT(server::contactsFile, STORED_CONTACTS);
        CHECK_TEXT(waitingList(), text(json(NEW_LIST)));
        CHECK(server::welcomed.empty() && server::notecard.outbox.empty());
        ++held;
        minutePasses();
        CHECK(waitingList().empty());
      } else {
        ++takenUp;
      }
      CHECK_TEXT(server::contactsFile, whole);
      CHECK(server::welcomed.size() == 1 && server::welcomed[0] == "+19185550104");
      // The viewer is told of all of it, or keeps what it has: it would send a shorter list back.
      toTheViewer();
      runViewer(31);
      const std::string viewers = text(viewerContacts()["contacts"]);
      if (viewers != viewersBefore) CHECK_TEXT(viewers, viewersAfter);
      told += (viewers == viewersAfter) ? 1 : 0;
      if (!refused) break;  // more requests than there are: all of them have been refused by now
    }
  }
  CHECK(held >= 10 && takenUp >= 10 && told >= 10 && dropped >= 10);

  // It has to wait since the contacts do not read, and there is no memory for it, or not for all of
  // it. Then none waits, not the older one either that did: what the viewer is told is what stands.
  held = dropped = 0;
  for (int fromThereOn = 0; fromThereOn < 2; ++fromThereOn) {
    for (unsigned long request = 1;; ++request) {
      startWithContacts();
      server::contactsRead = false;
      note = json("{\"contacts\":[]}");
      server::handleViewerContacts(note, now);
      CHECK_TEXT(waitingList(), "{\"contacts\":[]}");
      server::serverLog.clear();
      note = json(NEW_LIST);
      memoryAsked = 0;
      memoryRefusedFrom = request;
      memoryRefusedTo = fromThereOn ? ULONG_MAX : request;
      server::handleViewerContacts(note, now);
      memoryRefusedFrom = 0;
      const bool refused = memoryAsked >= request;
      if (waitingList().empty()) {
        CHECK(refused && logged("Viewer contacts dropped: the stored contacts could not be read") == 1);
        CHECK(server::gNextViewerSummaryEpoch == now + 30.0);
        ++dropped;
      } else {
        CHECK_TEXT(waitingList(), text(json(NEW_LIST)));
        CHECK(logged("Viewer contacts held in memory") == 1);
        ++held;
      }
      if (!refused) break;
    }
  }
  CHECK(held >= 2 && dropped >= 10);
}

// A STOP, a START and a viewer's list that the server could not record wait together: until its
// contacts read, and then until there is memory. None is lost by a try that did not work, and what
// comes of them is the same.
static void testChangesThatWait() {
  std::string whole;
  int waited = 0, worked = 0;
  for (int fromThereOn = 0; fromThereOn < 2; ++fromThereOn) {
    for (unsigned long request = 0;; ++request) {  // the first time around, nothing is refused
      startWithContacts();
      JsonDocument contacts = stored();
      contacts["smsOptOut"].add("+19185550109");
      server::contactsFile = text(contacts);
      const std::string before = server::contactsFile;
      server::contactsRead = false;
      server::holdOptOut("+19185550103", false, true);
      server::holdOptOut("(918) 555-0109", false, false);
      server::holdOptOut("ben@example.org", true, true);
      server::holdOptOut("+19185550199", false, false);  // which is on no list
      JsonDocument note = json("{\"vi\":\"dev:viewer\",\"contacts\":["
                               "{\"id\":\"vc_1_1\",\"name\":\"Ben\",\"phone\":\"+19185550103\",\"email\":\"ben@example.org\"},"
                               "{\"name\":\"Cy\",\"phone\":\"+19185550104\"}]}");
      const std::string idOfCy = "vc_" + std::to_string((unsigned long)now) + "_1";  // by the note's time
      server::handleViewerContacts(note, now);
      minutePasses();
      CHECK(server::gHeldOptOutCount == 4 && waitingList() == text(note));
      CHECK_TEXT(server::contactsFile, before);
      // They count while they wait.
      CHECK(server::isSmsOptedOut(contacts, "+19185550103") && !server::isSmsOptedOut(contacts, "+19185550109"));

      server::contactsRead = true;
      server::serverLog.clear();
      server::notecard.outbox.clear();
      memoryAsked = 0;
      memoryRefusedFrom = request;
      memoryRefusedTo = fromThereOn ? ULONG_MAX : request;
      server::applyHeldContactChanges();
      memoryRefusedFrom = 0;
      const bool refused = memoryAsked >= request;
      if (!waitingList().empty()) {
        CHECK(refused && waitingList() == text(note));
        CHECK(logged("Viewer contacts") == 0 && server::welcomed.empty() && server::notecard.outbox.empty());
        ++waited;
        minutePasses();
      } else {
        ++worked;
      }
      CHECK(server::gHeldOptOutCount == 0 && waitingList().empty());
      if (whole.empty()) {
        whole = server::contactsFile;
        CHECK_TEXT(text(stored()["smsOptOut"]), "[\"+19185550103\"]");
        CHECK_TEXT(text(stored()["emailOptOut"]), "[\"ben@example.org\"]");
        CHECK_TEXT(stored()["contacts"][2]["name"].as<std::string>(), "Cy");
        CHECK_TEXT(stored()["contacts"][2]["id"].as<std::string>(), idOfCy);
        CHECK(stored()["contacts"].size() == 3);
      }
      CHECK_TEXT(server::contactsFile, whole);
      CHECK_TEXT(joined(server::welcomed), "+19185550104");
      if (request > 0 && !refused) break;
    }
  }
  CHECK(waited >= 20 && worked >= 10);
}

// A change to a viewer's contact on the server's own page reaches the viewer within a minute, so
// that its next save does not undo it.
static void testAdminsChange() {
  startWithContacts();
  server::EthernetClient client;
  JsonDocument admin = stored();
  admin["contacts"][1]["name"] = "Ann (home)";
  server::handleContactsPost(client, String(text(admin).c_str()));
  CHECK(server::status == 200);
  CHECK(server::notecard.outbox.empty());  // not at once: several changes in a row go in one
  for (int i = 0; i < 29; ++i) {
    pass(1.0);
    runServer();
  }
  CHECK(server::notecard.outbox.empty());
  pass(2.0);
  runServer();
  CHECK(server::notecard.outbox.size() == 1);
  toTheViewer();
  runViewer(31);
  CHECK_TEXT(text(viewerContacts()["contacts"][0]["name"]), "\"Ann (home)\"");
  saveOnTheViewer(viewerContacts());
  toTheServer();
  CHECK_TEXT(text(stored()["contacts"][1]["name"]), "\"Ann (home)\"");
  // And the next summary comes at its usual hour.
  server::notecard.outbox.clear();
  CHECK(server::gNextViewerSummaryEpoch == 1781481600.0 + 18 * 3600.0);

  // Each thing that the viewer shows counts, and a contact that comes or goes.
  const char *const changes[] = {
      "{\"id\":\"vc_1_0\",\"name\":\"Ann\",\"phone\":\"+19185550111\",\"cat\":\"viewer\"}",
      "{\"id\":\"vc_1_0\",\"name\":\"Ann\",\"phone\":\"+19185550102\",\"email\":\"a@example.org\",\"cat\":\"viewer\"}",
      "{\"id\":\"vc_1_0\",\"name\":\"Ann\",\"phone\":\"+19185550102\"}",  // no longer the viewer's
      "{\"id\":\"vc_1_0\",\"name\":\"Ann+\",\"phone\":\"19185550102\",\"cat\":\"viewer\"}",  // the same signs in a row
  };
  for (const char *change : changes) {
    startWithContacts();
    admin = stored();
    admin["contacts"][1] = json(change);
    server::handleContactsPost(client, String(text(admin).c_str()));
    CHECK(server::gNextViewerSummaryEpoch == now + 30.0);
  }
  startWithContacts();
  admin = stored();
  admin["contacts"][2]["phone"] = "+19185550199";  // the viewer's second contact
  server::handleContactsPost(client, String(text(admin).c_str()));
  CHECK(server::gNextViewerSummaryEpoch == now + 30.0);

  // What the viewer does not know is no reason for a summary, nor is a change to the office's.
  startWithContacts();
  const double usual = server::gNextViewerSummaryEpoch;
  admin = stored();
  admin["contacts"][0]["name"] = "Office, day";
  admin["contacts"][1]["alarmAssociations"].add("dev:1_2");
  admin["smsAlertRecipients"].clear();
  server::handleContactsPost(client, String(text(admin).c_str()));
  CHECK(server::gNextViewerSummaryEpoch == usual);
  // Nor is a page that sends one of the lists only.
  server::handleContactsPost(client, String("{\"smsAlertRecipients\":[\"c1\"]}"));
  CHECK(server::gNextViewerSummaryEpoch == usual);
  CHECK(stored()["contacts"].size() == 3);

  // One that is due sooner anyway is not put off.
  startWithContacts();
  server::gNextViewerSummaryEpoch = now + 10.0;
  admin = stored();
  admin["contacts"][1]["name"] = "Ann (home)";
  server::handleContactsPost(client, String(text(admin).c_str()));
  CHECK(server::gNextViewerSummaryEpoch == now + 10.0);

  // Without a viewer there is nobody to tell.
  startWithContacts();
  server::gConfig.viewerEnabled = false;
  server::gNextViewerSummaryEpoch = 0.0;
  admin = stored();
  admin["contacts"][1]["name"] = "Ann (home)";
  server::handleContactsPost(client, String(text(admin).c_str()));
  CHECK(server::gNextViewerSummaryEpoch == 0.0);
}

// loop() of the server for so many hours, a pass each ten seconds. The answer: when a summary was
// queued and when an email was sent, by the hour of the day.
static std::string serverRunsFor(double hours) {
  std::string times;
  size_t emails = server::dailyEmails.size();
  for (int i = 0; i < (int)(hours * 360.0); ++i) {
    pass(10.0);
    runServer();
    const int minutes = (int)(fmod(now, 86400.0) / 60.0);
    char at[24];
    if (server::dailyEmails.size() > emails) {
      ++emails;
      snprintf(at, sizeof(at), "email %d:%02d, ", minutes / 60, minutes % 60);
      times += at;
    }
    for (const Note &note : server::notecard.outbox) {
      CHECK_TEXT(note.file, "viewer_summary.qo");
      snprintf(at, sizeof(at), "%d:%02d, ", minutes / 60, minutes % 60);
      times += at;
    }
    server::notecard.outbox.clear();
  }
  return times;
}

// The daily email and the summaries go out at set times, which the server works out at its start. A
// Notecard that has lost its power does not have the time then: none was worked out, and neither
// went out until the server was started once more.
static void testClockSetLate() {
  static const char DAY[] = "18:00, 0:00, email 5:30, 6:00, 12:00, ";
  start();
  CHECK_TEXT(serverRunsFor(24.0), DAY);
  CHECK_TEXT(serverRunsFor(24.0), DAY);

  start();
  server::clockSet = false;
  startServer();
  CHECK_TEXT(serverRunsFor(0.5), "");
  server::clockSet = true;
  CHECK_TEXT(serverRunsFor(0.1), "");  // it does not make up for one that it missed
  CHECK_TEXT(serverRunsFor(23.4), DAY);
  CHECK_TEXT(serverRunsFor(24.0), DAY);

  // Without a viewer there is the email alone.
  start();
  server::clockSet = false;
  startServer();
  server::gConfig.viewerEnabled = false;
  serverRunsFor(0.1);
  server::clockSet = true;
  CHECK_TEXT(serverRunsFor(24.0), "email 5:30, ");
  CHECK(server::gNextViewerSummaryEpoch == 0.0);
}

// An alarm that the server reads before its clock is set: the Notecard took it in while the server
// had no power, and has lost the time since. The limit on texts asked for the clock and let none
// through, neither the text nor the email. No reminder came later either: those are for alarms
// that had a text.
static void testAlarmBeforeTheClock() {
  start();
  server::SensorRecord rec = {};
  const double came = now - 7200.0;
  // As handleAlarm() asks, with the time that the note has from Notehub in the record
  const auto alarmTold = [&rec](double time) {
    rec.lastUpdateEpoch = time;
    return server::checkSmsRateLimit(&rec, false);
  };
  const auto endTold = [&rec](double time) {
    rec.lastUpdateEpoch = time;
    return server::checkSmsRateLimit(&rec, true);
  };

  server::clockSet = false;
  rec.smsAlertsInLastHour = 2;  // from the registry, which does not keep their times
  CHECK(alarmTold(came));
  CHECK(rec.lastSmsAlertEpoch == came);  // the reminders count from here
  CHECK(!alarmTold(came + 299.0));       // five minutes apart, as ever
  CHECK(alarmTold(came + 300.0));
  CHECK(!alarmTold(came + 6900.0));      // and two at most, however long they waited
  CHECK(endTold(came + 7000.0));         // the end of an alarm is always told
  CHECK(rec.lastSmsAlertEpoch == came + 300.0);
  server::SensorRecord other = {};
  CHECK(!server::checkSmsRateLimit(&other, false));  // a note without a time
  CHECK(!server::checkSmsRateLimit(&other, true));

  // From then on the limit goes by the clock, whatever time a note has.
  server::clockSet = true;
  CHECK(alarmTold(came));
  CHECK(rec.lastSmsAlertEpoch == now);
  pass(299.0);
  CHECK(!alarmTold(now));
  pass(1.0);
  CHECK(alarmTold(now));
  pass(3299.0);
  CHECK(!alarmTold(now));  // the third within the hour
  pass(1.0);
  CHECK(alarmTold(now));
  CHECK(rec.smsAlertsInLastHour == 2);
}

// A summary that could not be sent waited for its next hour, up to six hours later. Until then the
// viewer did not know what the server's admin had changed, and its next save undid it.
static void testSummaryNotSent() {
  for (int why = 0; why < 3; ++why) {
    startWithContacts();
    server::EthernetClient client;
    JsonDocument admin = stored();
    admin["contacts"].add(
        json("{\"id\":\"vc_3_0\",\"name\":\"Dee\",\"phone\":\"+19185550105\",\"cat\":\"viewer\"}"));
    server::handleContactsPost(client, String(text(admin).c_str()));
    CHECK(server::status == 200);
    server::transmissions.clear();
    // The Notecard does not take it, or does not answer; or there is no memory for it.
    server::notecard.takesNotes = why != 0;
    server::notecard.answers = why != 1;
    memoryAsked = 0;
    memoryRefusedFrom = (why == 2) ? 1 : 0;
    memoryRefusedTo = ULONG_MAX;
    CHECK_TEXT(serverRunsFor(1.25), "");
    memoryRefusedFrom = 0;
    CHECK_TEXT(joined(server::transmissions),
               "viewer_summary failed, viewer_summary failed, viewer_summary failed");
    server::notecard.takesNotes = server::notecard.answers = true;
    CHECK_TEXT(serverRunsFor(0.2), "");
    for (int i = 0; i < 10 && server::notecard.outbox.empty(); ++i) {
      pass(30.0);
      runServer();
    }
    CHECK(server::notecard.outbox.size() == 1);
    CHECK(server::gNextViewerSummaryEpoch == 1781481600.0 + 18 * 3600.0);  // its usual hour again
    toTheViewer();
    runViewer(31);
    CHECK(viewerContacts()["contacts"].size() == 3);
    saveOnTheViewer(viewerContacts());
    toTheServer();
    CHECK(stored()["contacts"].size() == 4);
  }

  // So does one that answers the viewer. One that is due sooner than that is not put off.
  start();
  server::notecard.takesNotes = false;
  JsonDocument request = json("{\"vi\":\"dev:viewer\"}");
  pass(1800.0);  // the server answers one request a minute
  server::handleViewerRequest(request, now);
  CHECK(server::gNextViewerSummaryEpoch == now + 1800.0);
  server::gNextViewerSummaryEpoch = now + 30.0;
  server::publishViewerSummary();
  CHECK(server::gNextViewerSummaryEpoch == now + 30.0);
}

// The daily email keeps to its hour on the server's clock when that is put forward and back
static void testEmailOverTheClocksChange() {
  start();
  server::gConfig.viewerEnabled = false;  // the email alone
  server::gConfig.dailyHour = 4;
  server::gConfig.dailyMinute = 0;
  server::gConfig.dailyTzOffsetMinutes = -360;
  server::gConfig.dailyDstMode = localclock::US_DATES;
  now = 1805011200.0 - 44 * 3600.0;  // 2027-03-14, 08:00 UTC, is when Tulsa's clocks go forward
  server::scheduleNextDailyEmail();
  CHECK_TEXT(serverRunsFor(72.0), "email 10:00, email 9:00, email 9:00, ");
  now = 1825570800.0 - 43 * 3600.0;  // ... and 2027-11-07, 07:00 UTC, when they go back
  server::scheduleNextDailyEmail();
  CHECK_TEXT(serverRunsFor(72.0), "email 9:00, email 10:00, email 10:00, ");
  // Off, or an hour ahead all year: the same hour of UTC throughout
  server::gConfig.dailyDstMode = localclock::STANDARD_ALL_YEAR;
  now = 1805011200.0 - 44 * 3600.0;
  server::scheduleNextDailyEmail();
  CHECK_TEXT(serverRunsFor(72.0), "email 10:00, email 10:00, email 10:00, ");
  server::gConfig.dailyDstMode = localclock::AHEAD_ALL_YEAR;
  now = 1805011200.0 - 44 * 3600.0;
  server::scheduleNextDailyEmail();
  CHECK_TEXT(serverRunsFor(72.0), "email 9:00, email 9:00, email 9:00, ");
}

static bool reportTimeIs(int hour, int minute, int offset, int daylight) {
  const server::Settings &config = server::gConfig;
  return config.dailyHour == hour && config.dailyMinute == minute && config.dailyTzOffsetMinutes == offset &&
         config.dailyDstMode == daylight;
}

// The server's Contacts page sends the time of the daily report along with the contacts. The time
// goes into the server's settings and not into the contacts' file. When memory runs out, both are
// taken up or neither is: with a time that had found no memory, or only a part of it, the page
// said "saved".
static void testReportTime() {
  using localclock::AHEAD_ALL_YEAR;
  using localclock::STANDARD_ALL_YEAR;
  using localclock::US_DATES;
  startWithContacts();
  JsonDocument page = stored();
  page["contacts"][0]["name"] = "Office, day";
  const std::string wanted = text(page);
  page["dailySchedule"] = json("{\"hour\":17,\"minute\":45,\"tzOffsetMinutes\":-360,\"dstMode\":1}");
  page["pin"] = "1234";
  server::EthernetClient client;
  server::handleContactsPost(client, String(text(page).c_str()));
  CHECK(server::status == 200 && reportTimeIs(17, 45, -360, AHEAD_ALL_YEAR) && server::settingsSaved == 1);
  CHECK_TEXT(server::contactsFile, wanted);
  CHECK_TEXT(text(json(server::answer.c_str())["saved"]), "true");
  // The same once more changes nothing; a part of it, that part; none, nothing.
  server::handleContactsPost(client, String(text(page).c_str()));
  CHECK(server::settingsSaved == 1);
  server::handleContactsPost(client, String("{\"dailySchedule\":{\"minute\":15}}"));
  CHECK(reportTimeIs(17, 15, -360, AHEAD_ALL_YEAR) && server::settingsSaved == 2);
  server::handleContactsPost(client, String("{\"dailySchedule\":{\"hour\":99,\"minute\":-4,\"tzOffsetMinutes\":9999,\"dstMode\":1}}"));
  CHECK(reportTimeIs(23, 0, 840, AHEAD_ALL_YEAR) && server::settingsSaved == 3);
  for (const char *none : {"{}", "{\"dailySchedule\":null}", "{\"dailySchedule\":\"17:45\"}", "{\"dailySchedule\":[7]}"}) {
    server::handleContactsPost(client, String(none));
    CHECK(server::status == 200 && reportTimeIs(23, 0, 840, AHEAD_ALL_YEAR) && server::settingsSaved == 3);
  }
  CHECK_TEXT(server::contactsFile, wanted);
  // Each daylight saving setting is taken up; the next email's time goes by it at once.
  now = 1798186800.0;  // 2026-12-25, 08:20 UTC
  for (int daylight : {STANDARD_ALL_YEAR, US_DATES, AHEAD_ALL_YEAR}) {
    server::handleContactsPost(client, String(("{\"dailySchedule\":{\"hour\":4,\"minute\":0,\"tzOffsetMinutes\":-360,"
                                               "\"dstMode\":" + std::to_string(daylight) + "}}").c_str()));
    CHECK(server::status == 200 && reportTimeIs(4, 0, -360, daylight));
    CHECK(server::gNextDailyEmailEpoch == 1798192800.0 - (daylight == AHEAD_ALL_YEAR ? 3600.0 : 0.0));  // 10:00 UTC
  }
  CHECK(server::settingsSaved == 6);
  // A page that was opened before the server's update sends the box that it had then ("dst"), ticked or
  // not, and one that names no setting that there is, or none at all, is no better: the setting stays as
  // long as the zone does. For another zone it is what is usual there.
  for (const char *other : {",\"dst\":false", ",\"dst\":true", ",\"dstMode\":3", ",\"dstMode\":-1", ",\"dstMode\":true",
                            ",\"dstMode\":\"2\"", ",\"dstMode\":null", ""}) {
    const std::string rest = std::string(other) + "}}";
    server::settingsSaved = 0;
    server::gConfig.dailyDstMode = AHEAD_ALL_YEAR;
    server::handleContactsPost(client, String(("{\"dailySchedule\":{\"tzOffsetMinutes\":-360" + rest).c_str()));
    CHECK(server::status == 200 && reportTimeIs(4, 0, -360, AHEAD_ALL_YEAR) && server::settingsSaved == 0);
    server::handleContactsPost(client, String(("{\"dailySchedule\":{\"tzOffsetMinutes\":-300" + rest).c_str()));
    CHECK(server::status == 200 && reportTimeIs(4, 0, -300, US_DATES) && server::settingsSaved == 1);
    server::handleContactsPost(client, String(("{\"dailySchedule\":{\"tzOffsetMinutes\":-600" + rest).c_str()));
    CHECK(server::status == 200 && reportTimeIs(4, 0, -600, STANDARD_ALL_YEAR) && server::settingsSaved == 2);
    server::handleContactsPost(client, String(("{\"dailySchedule\":{\"tzOffsetMinutes\":-360" + rest).c_str()));
  }

  int saved = 0, refused = 0;
  for (int fromThereOn = 0; fromThereOn < 2; ++fromThereOn) {
    for (unsigned long request = 1;; ++request) {
      startWithContacts();
      const String body(text(page).c_str());
      memoryAsked = 0;
      memoryRefusedFrom = request;
      memoryRefusedTo = fromThereOn ? ULONG_MAX : request;
      server::handleContactsPost(client, body);
      memoryRefusedFrom = 0;
      if (server::contactsFile == wanted) {
        CHECK(server::status == 200 && reportTimeIs(17, 45, -360, AHEAD_ALL_YEAR) && server::settingsSaved == 1);
        ++saved;
      } else {
        CHECK_TEXT(server::contactsFile, STORED_CONTACTS);
        CHECK(server::status != 200 && reportTimeIs(5, 30, 0, STANDARD_ALL_YEAR) && server::settingsSaved == 0);
        ++refused;
      }
      if (memoryAsked < request) break;
    }
  }
  CHECK(saved >= 2 && refused >= 20);
}

// Of a request to the viewer there has to be a whole first line: without one no page is asked for
// that could be "Not Found". (What the server does with half a request: ../short_memory.)
static void testHalfARequest() {
  start();
  uint32_t tookMs = 0;
  const auto reads = [&tookMs](const char *request, unsigned long headersMs) {
    viewer::EthernetClient client;
    client.request = request;
    String method, path, body;
    size_t length = 0;
    bool tooLarge = false;
    const uint32_t before = hostMillis;
    const bool read = viewer::readHttpRequest(client, headersMs, method, path, body, length, tooLarge);
    tookMs = hostMillis - before;
    return read;
  };
  // The connection stays open: what is not whole holds up loop() for the headers' time, and no longer.
  for (unsigned long headersMs : {1000UL, 3210UL, 5000UL}) {
    for (const char *part : {"", "GET /api/contacts", "GET /api/contacts HTTP/1.1", "GET /api/contacts HTTP/1.1\r"}) {
      CHECK(!reads(part, headersMs) && tookMs == headersMs);
    }
    CHECK(!reads("\r\n\r\n", headersMs) && tookMs == 0);
    CHECK(reads("GET /api/contacts HTTP/1.1\r\n\r\n", headersMs) && tookMs == 0);
    CHECK(reads("GET /api/contacts HTTP/1.1\r\nHost: 192.168.1.", headersMs) && tookMs == headersMs);
  }
}

// --- The network profile ---

static void sendProfile(uint8_t mode, const char *ip, const char *gateway, double revision) {
  server::gConfig.viewerNetMode = mode;
  strlcpy(server::gConfig.viewerNetIp, ip, sizeof(server::gConfig.viewerNetIp));
  strlcpy(server::gConfig.viewerNetGateway, gateway, sizeof(server::gConfig.viewerNetGateway));
  server::gConfig.viewerNetRev = revision;
  server::publishViewerSummary();
  toTheViewer();
  runViewer(31);
}

static bool viewersAddressIs(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
  const uint8_t *ip = viewer::gConfig.staticIp;
  return ip[0] == a && ip[1] == b && ip[2] == c && ip[3] == d;
}

static void testNetworkProfile() {
  start();
  server::publishViewerSummary();  // no profile set: nothing in the summary, and nothing done
  toTheViewer();
  runViewer(31);
  CHECK(viewer::addressesAskedFor == 0 && viewer::profileFile.empty());

  // One that is set is used at once, and once: each summary brings it again.
  const double revision = 1781535488.0;  // a float holds it
  sendProfile(1, "192.168.7.120", "192.168.7.1", revision);
  CHECK(viewer::addressesAskedFor == 1);
  CHECK(viewer::gConfig.useStaticIp && viewersAddressIs(192, 168, 7, 120));
  CHECK(viewer::gConfig.staticGateway[2] == 7);
  CHECK(viewer::gConfig.staticSubnet[0] == 255);  // not sent: as it was
  sendProfile(1, "192.168.7.120", "192.168.7.1", revision);
  CHECK(viewer::addressesAskedFor == 1);

  // After a restart it comes from the flash, and the summary's is no news.
  startViewer();
  CHECK(viewer::gConfig.useStaticIp && viewersAddressIs(192, 168, 7, 120));
  CHECK(viewer::gConfig.netConfigRev == revision);
  sendProfile(1, "192.168.7.120", "192.168.7.1", revision);
  CHECK(viewer::addressesAskedFor == 0);

  // During setup() the summary is taken up before the Ethernet starts: no second start.
  startViewer();
  viewer::gEthernetStarted = false;
  sendProfile(1, "192.168.7.121", "192.168.7.1", revision + 60.0);
  CHECK(viewer::addressesAskedFor == 0 && viewersAddressIs(192, 168, 7, 121));
  viewer::gEthernetStarted = true;

  // Back to the router's address, with another fallback
  sendProfile(0, "192.168.7.9", "192.168.7.1", revision + 120.0);
  CHECK(viewer::addressesAskedFor == 1);
  CHECK(!viewer::gConfig.useStaticIp && viewersAddressIs(192, 168, 7, 9));

  // A fixed address that is none: the profile in force stays.
  for (const char *wrong : {"", "192.168.7", "192.168.7.256", "192.168.7.1.1", "printer"}) {
    sendProfile(1, wrong, "192.168.7.1", revision + 180.0);
    CHECK(viewer::addressesAskedFor == 1);
    CHECK(!viewer::gConfig.useStaticIp && viewersAddressIs(192, 168, 7, 9));
  }
  // A gateway that is none leaves the one before.
  sendProfile(1, "192.168.7.122", "gateway", revision + 240.0);
  CHECK(viewer::gConfig.useStaticIp && viewersAddressIs(192, 168, 7, 122));
  CHECK(viewer::gConfig.staticGateway[2] == 7 && viewer::gConfig.staticGateway[3] == 1);

  // Without storage: used, and taken from the first summary again after a restart.
  start();
  viewer::gNetCfgStorageOk = false;
  sendProfile(1, "192.168.7.120", "192.168.7.1", revision);
  CHECK(viewer::addressesAskedFor == 1 && viewer::profileFile.empty());

  // Memory runs out while one is taken up: the file holds the profile before or all of the new
  // one, and the next summary brings what is missing. With a part of the new one the viewer would
  // have started with a mixture of two networks.
  start();
  sendProfile(1, "192.168.7.120", "192.168.7.1", revision);
  const std::string before = viewer::profileFile;
  sendProfile(1, "10.20.30.41", "10.20.30.1", revision + 60.0);
  const std::string after = viewer::profileFile;
  CHECK(before != after && after.find("41") != std::string::npos);
  int kept = 0, notKept = 0;
  for (int fromThereOn = 0; fromThereOn < 2; ++fromThereOn) {
    for (unsigned long request = 1;; ++request) {
      start();
      sendProfile(1, "192.168.7.120", "192.168.7.1", revision);
      strlcpy(server::gConfig.viewerNetIp, "10.20.30.41", sizeof(server::gConfig.viewerNetIp));
      strlcpy(server::gConfig.viewerNetGateway, "10.20.30.1", sizeof(server::gConfig.viewerNetGateway));
      server::gConfig.viewerNetRev = revision + 60.0;
      server::publishViewerSummary();
      toTheViewer();
      memoryAsked = 0;
      memoryRefusedFrom = request;
      memoryRefusedTo = fromThereOn ? ULONG_MAX : request;
      viewer::fetchViewerSummary();
      memoryRefusedFrom = 0;
      const bool wasRefused = memoryAsked >= request;
      CHECK(viewer::profileFile == before || viewer::profileFile == after);
      if (viewer::profileFile == before) {
        CHECK(wasRefused);
        ++notKept;
        startViewer();
        CHECK(viewersAddressIs(192, 168, 7, 120) && viewer::gConfig.staticGateway[2] == 7);
        server::publishViewerSummary();
        toTheViewer();
        runViewer(31);
      } else {
        ++kept;
      }
      CHECK_TEXT(viewer::profileFile, after);
      CHECK(viewersAddressIs(10, 20, 30, 41) && viewer::gConfig.staticGateway[2] == 30);
      if (!wasRefused) break;
    }
  }
  CHECK(kept >= 2 && notKept >= 5);
}

// --- "Request Update" ---

static JsonDocument requestUpdate() {
  viewer::EthernetClient client;
  viewer::handleRequestUpdatePost(client);
  JsonDocument doc;
  deserializeJson(doc, viewer::answer);
  return doc;
}

static void testRequestUpdate() {
  start();
  // The server's limit is one a minute, from one request to the next.
  pass(3600.0);
  CHECK(requestUpdate()["success"] == true);
  CHECK(viewer::notecard.outbox.size() == 1);
  JsonDocument note;
  deserializeJson(note, viewer::notecard.outbox[0].body);
  CHECK_TEXT(text(note["vi"]), "\"dev:viewer\"");
  CHECK(note["t"].is<uint32_t>());
  toTheServer();
  CHECK(server::notecard.outbox.size() == 1);
  toTheViewer();
  runViewer(31);
  CHECK(viewer::gLastSummaryFetchEpoch > 0.0);
  requestUpdate();
  toTheServer();
  CHECK(server::notecard.outbox.empty());
  pass(60.0);
  requestUpdate();
  toTheServer();
  CHECK(server::notecard.outbox.size() == 1);

  // Switched off on the server's settings page: no summary at all
  pass(60.0);
  server::notecard.outbox.clear();
  server::gConfig.viewerEnabled = false;
  requestUpdate();
  toTheServer();
  CHECK(server::notecard.outbox.empty());

  viewer::notecard.outbox.clear();
  viewer::notecard.takesNotes = false;
  CHECK(requestUpdate()["success"] == false);
}

int main() {
  CHECK(!viewer::gViewerContactsKnown);  // as the sketch starts
  testSummary();
  testSummaryInbox();
  testContactsRoundTrip();
  testContactChanges();
  testLongContacts();
  testContactsRefused();
  testContactsNotKnown();
  testViewerShortOfMemory();
  testContactsShortOfMemory();
  testChangesThatWait();
  testAdminsChange();
  testClockSetLate();
  testEmailOverTheClocksChange();
  testAlarmBeforeTheClock();
  testSummaryNotSent();
  testReportTime();
  testHalfARequest();
  testNetworkProfile();
  testRequestUpdate();
  printf("viewer_notes: %d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
