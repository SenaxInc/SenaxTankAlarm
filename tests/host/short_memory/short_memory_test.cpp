// Host tests for what the server stores, sends and answers when its memory runs out.
//
// The heap of the board's server is small, and a String or a JSON document that finds no memory says
// so only to who asks: the String is one character short and goes on, the document leaves out what
// did not fit. Both can still be read as JSON. Stored, such a text replaces the whole one; shown on
// a page, it comes back with the next save. So each of these is whole, or it is not used:
//
//   - the server's own settings file and the heartbeat (writeConfigFile(), saveServerHeartbeatEpoch());
//   - a request with a body (readHttpRequest());
//   - what a page shows and saves back: the contacts (handleContactsGet()) and the daily report's
//     format (handleEmailFormatGet(), handleEmailFormatPost()), which is not taken for "none is
//     stored" either when it could not be read;
//   - a text (sendSmsAlert(), sendSingleSms()).
//
// Each request for memory is refused once, and once with all those that come after it. The code is
// the sketch's own text: ../tools/lift_from_sketch.py and ../ftp_transfer/lift_blocks.py copy it, by
// name, into the build folder.

#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
// What else String.cpp takes from the board's core, for numbers. No String here is made of one.
char *itoa(int, char *, int) { abort(); }
char *ltoa(long, char *, int) { abort(); }
char *utoa(unsigned, char *, int) { abort(); }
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
static int writes = 0;
static int configSavesNoted = 0;
static bool serverWriteFileAtomic(const char *path, const char *data, size_t length) {
  ++writes;
  files[path] = std::string(data, length);
  return true;
}
static void flashConfigSaveWorked() { ++configSavesNoted; }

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
static bool loadContactsConfig(JsonDocument &doc) { return readContactsConfig(doc) == TANKALARM_STORED_READ; }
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
  int available() const { return (int)(request.size() - taken); }
  bool connected() const { return taken < request.size(); }
  int read() { return (unsigned char)request[taken++]; }
};
static int status = 0;
static std::string answer;
static void respondStatus(EthernetClient &, int code, const __FlashStringHelper *message) {
  status = code;
  answer = reinterpret_cast<const char *>(message);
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
static void JAddStringToObject(J *object, const char *name, const char *value) { object->doc[name] = value; }
static void JAddBoolToObject(J *object, const char *name, bool value) { object->doc[name] = value; }
static void JAddItemToObject(J *object, const char *name, J *item) {
  object->doc[name] = item->doc;
  delete item;
}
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
  uint8_t operator[](int at) const { return bytes[at]; }
};
static IPAddress gStaticIp = {{192, 168, 1, 200}}, gStaticGateway = {{192, 168, 1, 1}};
static IPAddress gStaticSubnet = {{255, 255, 255, 0}}, gStaticDns = {{8, 8, 4, 4}};

#include <short_memory_blocks.inc>
static ServerConfig gConfig;
static bool samePhoneNumber(const char *a, const char *b);
#include <short_memory_server.inc>

// --- The start of each case ---

static const char CONTACTS[] =
    "{\"contacts\":[{\"id\":\"c1\",\"name\":\"Office, the desk by the door\",\"phone\":\"+19185550101\"},"
    "{\"id\":\"c2\",\"name\":\"Ann\",\"phone\":\"+19185550102\",\"email\":\"ann@example.org\",\"alarmAssociations\":[\"dev:1_1\"]},"
    "{\"id\":\"c3\",\"name\":\"Ben\",\"phone\":\"+19185550103\"}],"
    "\"dailyReportRecipients\":[\"c2\"],\"smsAlertRecipients\":[\"c1\",\"c2\",\"c3\"],\"serverSmsRecipients\":[],"
    "\"emailAlertRecipients\":[\"c2\"],\"smsOptOut\":[\"+19185550103\"],\"emailOptOut\":[]}";

static void start() {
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
static Request request(const std::string &sent) {
  Request r;
  EthernetClient client;
  client.request = sent;
  r.read = readHttpRequest(client, r.method, r.path, r.body, r.length, r.tooLarge, r.session, sizeof(r.session));
  return r;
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
  CHECK_TEXT(text(json(wanted)["dailySchedule"]), "{\"hour\":6,\"minute\":0,\"tzOffsetMinutes\":-360,\"dst\":false}");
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
  CHECK(sendSmsAlert(MESSAGE, "dev:1_1", "smsAlertRecipients") == 2);  // Ben has replied STOP
  CHECK(notecard.texts.size() == 2);
  CHECK_TEXT(notecard.texts[0], textTo("+19185550101"));
  CHECK_TEXT(notecard.texts[1], textTo("+19185550102"));
  // One without its words, or without its number, was handed to the Notecard and counted as sent.
  int all = 0, fewer = 0, told = 0, others = 0;
  uint8_t sent = 0;
  withEachRefused(
      [&]() {
        start();
        files[CONTACTS_PATH] = CONTACTS;
      },
      [&]() { sent = sendSmsAlert(MESSAGE, "dev:1_1", "smsAlertRecipients"); },
      [&](bool wasRefused) {
        CHECK(sent == notecard.texts.size());
        for (const std::string &one : notecard.texts) {
          // The last is the number in the settings, for a server whose contacts do not read.
          CHECK(one == textTo("+19185550101") || one == textTo("+19185550102") || one == textTo("+19185550109"));
        }
        CHECK(sent == 2 || wasRefused);
        ++(sent == 2 ? all : fewer);
        int leftOut = 0;
        for (const std::string &line : transmissions) {
          if (line == "sms error: No memory for the message") ++leftOut;
        }
        told += leftOut;
        // Without memory for the first one, the second goes out all the same.
        if (leftOut == 1 && sent == 1 && notecard.texts[0] == textTo("+19185550102")) ++others;
      });
  CHECK(all >= 2 && fewer >= 5 && told >= 3 && others >= 2);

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

int main() {
  testSettingsFile();
  testHeartbeat();
  testRequest();
  testContactsPage();
  testReportFormat();
  testTexts();
  printf("short_memory: %d checks, %d failures\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
