// Host tests of the server's part of the SunSaver MPPT's log: the server sketch's own functions that keep
// what came of each client's log, ask a client for all of it, and answer the site page ("Read charger log").
// The Makefile lifts them out of the sketch. The records themselves are tested in charger_log_test.cpp; the
// way of a note through handleDaily(), the daily email's line and the removal of a client in
// ../panel_server.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <new>
#include <string>
#include <vector>

#include <ArduinoJson.h>
#include "../panel_server/failing_alloc.h"
// A document on the test's own memory, which never runs out. Those of the sketch take theirs from gAlloc.
typedef ArduinoJson::JsonDocument PlainJsonDocument;
#define JsonDocument TestJsonDocument

#include "TankAlarm_ChargerLog.h"
#include "TankAlarm_PanelDay.h"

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
#define CHECK_TEXT(got, want)                                                                               \
  do {                                                                                                      \
    ++gChecks;                                                                                              \
    const std::string got_ = (got);                                                                         \
    const std::string want_ = (want);                                                                       \
    if (got_ != want_) {                                                                                    \
      ++gFailures;                                                                                          \
      printf("FAIL %s:%d:\n  got  \"%s\"\n  want \"%s\"\n", __FILE__, __LINE__, got_.c_str(), want_.c_str()); \
    }                                                                                                       \
  } while (0)

// The heap that the sketch takes a log's entry from: the next so many of them find no room.
static int gEntriesToFail = 0;
void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
  if (gEntriesToFail > 0) {
    --gEntriesToFail;
    return nullptr;
  }
  try {
    return ::operator new(size);
  } catch (const std::bad_alloc &) {
    return nullptr;
  }
}

// ---------------------------------------------------------------------------------------------
// Stand-ins for Arduino and for the rest of the sketch
// ---------------------------------------------------------------------------------------------
class __FlashStringHelper;
#define F(text) (reinterpret_cast<const __FlashStringHelper *>(text))
static const char *plain(const __FlashStringHelper *text) { return reinterpret_cast<const char *>(text); }

class String {
 public:
  String() {}
  String(const std::string &text) : text_(text) {}
  // For deserializeJson(), which reads a request's body
  typedef std::string::const_iterator const_iterator;
  const_iterator begin() const { return text_.begin(); }
  const_iterator end() const { return text_.end(); }
  const char *c_str() const { return text_.c_str(); }
  unsigned int length() const { return (unsigned int)text_.length(); }

 private:
  std::string text_;
};
using std::max;

static std::string gSerial;
struct SerialPort {
  void print(const __FlashStringHelper *text) { gSerial += plain(text); }
  void print(const char *text) { gSerial += text; }
  void print(size_t number) { gSerial += std::to_string(number); }
  template <typename T> void println(T text) {
    print(text);
    gSerial += '\n';
  }
};
static SerialPort Serial;
static void serialPrintUntrusted(const char *text) { Serial.println(text); }
static void addServerSerialLog(const char *, const char *, const char *) {}

static size_t hostStrlcpy(char *dst, const char *src, size_t size) {
  const size_t length = strlen(src);
  if (size > 0) {
    const size_t copied = length < size - 1 ? length : size - 1;
    memcpy(dst, src, copied);
    dst[copied] = '\0';
  }
  return length;
}
#define strlcpy hostStrlcpy

static double gNow = 0.0;
static double currentEpoch() { return gNow; }

struct ServerConfig {
  char productUid[64];
};
static ServerConfig gConfig;
struct ClientMetadata {
  double updateRequestedEpoch;
};
static ClientMetadata gMetadata;
static ClientMetadata *findClientMetadata(const char *) { return &gMetadata; }
static ClientMetadata *findOrCreateClientMetadata(const char *) { return &gMetadata; }

// The Notecard: what it was asked for, and what is not to go well.
struct J {
  PlainJsonDocument doc;
};
static int gLiveJ = 0;  // requests, bodies and answers that were made and not freed
static bool gNoRequest = false, gNoBody = false, gNoAnswer = false;
static std::string gCardErr;
static std::vector<std::string> gCardNotes;  // that it took
static J *newJ() {
  ++gLiveJ;
  return new J;
}
static void JDelete(J *j) {
  --gLiveJ;
  delete j;
}
static J *JCreateObject() { return gNoBody ? nullptr : newJ(); }
static void JAddStringToObject(J *j, const char *key, const char *value) { j->doc[key] = std::string(value); }
static void JAddBoolToObject(J *j, const char *key, bool value) { j->doc[key] = value; }
static void JAddNumberToObject(J *j, const char *key, double value) { j->doc[key] = (int)value; }
static void JAddItemToObject(J *j, const char *key, J *item) {
  j->doc[key] = item->doc;
  JDelete(item);
}
static const char *JGetString(J *j, const char *key) { return j->doc[key] | ""; }
struct NotecardStub {
  J *newRequest(const char *name) {
    if (gNoRequest) {
      return nullptr;
    }
    J *req = newJ();
    req->doc["req"] = std::string(name);
    return req;
  }
  J *requestAndResponse(J *req) {
    std::string text;
    serializeJson(req->doc, text);
    JDelete(req);
    if (gNoAnswer) {
      return nullptr;
    }
    if (gCardErr.empty()) {
      gCardNotes.push_back(text);
    }
    J *rsp = newJ();
    if (!gCardErr.empty()) {
      rsp->doc["err"] = gCardErr;
    }
    return rsp;
  }
  void deleteResponse(J *rsp) { JDelete(rsp); }
};
static NotecardStub notecard;

static std::vector<std::string> gTransmissions;
static void logTransmission(const char *clientUid, const char *site, const char *type, const char *status, const char *detail) {
  gTransmissions.push_back(std::string(clientUid) + "|" + site + "|" + type + "|" + status + "|" + detail);
}

// The browser, and what it is answered.
struct EthernetClient {};
static int gStatus = 0;
static std::string gAnswer;
static void respondStatus(EthernetClient &, int status, const __FlashStringHelper *message) {
  gStatus = status;
  gAnswer = plain(message);
}
static bool respondJson(EthernetClient &, const JsonDocument &doc) {
  gStatus = 200;
  gAnswer.clear();
  serializeJson(doc, gAnswer);
  return true;
}
static bool gSignedIn = true;
static bool requireValidPin(EthernetClient &client, const char *) {
  if (!gSignedIn) {
    respondStatus(client, 401, F("Session expired"));
  }
  return gSignedIn;
}
static String getQueryParam(const String &query, const char *key) {
  const std::string text = std::string("&") + query.c_str() + "&";
  const std::string name = std::string("&") + key + "=";
  const size_t at = text.find(name);
  if (at == std::string::npos) {
    return String();
  }
  const size_t from = at + name.size();
  return String(text.substr(from, text.find('&', from) - from));
}

// The sketch's own.
#include <charger_log_common.inc>
#include <charger_log_blocks.inc>
static ChargerLog *gChargerLogs[20];
#include <charger_log_lifted.inc>
static_assert(sizeof(gChargerLogs) / sizeof(gChargerLogs[0]) == MAX_CLIENT_METADATA, "as in the sketch");

// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------
static const char *const kSilas = "dev:860000000000001";
static const uint32_t T0 = 1798000042ul;  // December 2026
static const uint32_t HOUR = 3600, DAY = 86400;

static void restartServer() {
  for (ChargerLog *&log : gChargerLogs) {
    delete log;
    log = nullptr;
  }
}
static void freshServer() {
  restartServer();
  gNow = T0;
  gSerial.clear();
  strcpy(gConfig.productUid, "com.example.product:tankalarm");
  gMetadata.updateRequestedEpoch = 0.0;
  gCardNotes.clear();
  gTransmissions.clear();
  gCardErr.clear();
  gNoRequest = gNoBody = gNoAnswer = false;
  gSignedIn = true;
  heapLeft(-1);
  heapRefusesSizes(0, 0);
}
static uint8_t entries() {
  uint8_t count = 0;
  for (const ChargerLog *log : gChargerLogs) {
    count = (uint8_t)(count + (log != nullptr));
  }
  return count;
}
static std::string uidOf(int client) { return "dev:86000000000" + std::to_string(1000 + client); }

// GET /api/charger-log and POST /api/charger-log.
static std::string get(const std::string &query) {
  EthernetClient browser;
  gStatus = 0;
  gAnswer.clear();
  handleChargerLogGet(browser, String(query));
  return std::to_string(gStatus) + " " + gAnswer;
}
static std::string page(const std::string &uid = kSilas) { return get("client=" + uid); }
static std::string post(const std::string &body) {
  EthernetClient browser;
  gStatus = 0;
  gAnswer.clear();
  handleChargerLogPost(browser, String(body));
  return std::to_string(gStatus) + " " + gAnswer;
}
static std::string read(const std::string &uid = kSilas) { return post("{\"client\":\"" + uid + "\"}"); }
static const char *const kAsked = "200 Asked \u2014 the client answers at its next check-in";
static const char *const kAlready = "200 Already asked \u2014 the client answers at its next check-in";

// A client with its SunSaver: the reader of the client's sketch, and its notes.
struct Client {
  std::string uid;
  uint16_t registers[512];
  uint32_t hours;       // of the charger, one for each of the clock's from T0 on
  chargerlog::Reader reader;
  bool answers = true;

  explicit Client(const std::string &uid) : uid(uid), hours(20000) {
    memset(registers, 0, sizeof(registers));
    for (int day = 31; day >= 0; --day) {
      write(20000 - 24u * (uint32_t)day);
    }
  }
  // A day's record that ends at some hours.
  void write(uint32_t at) {
    uint16_t *r = registers + (at / 24 % 32) * 16;
    memset(r, 0, 32);
    r[0] = (uint16_t)at;
    r[1] = (uint16_t)((at >> 16) & 0xFFu);
    r[3] = (uint16_t)(4000 + at % 200);
    r[4] = (uint16_t)(4500 + at % 300);
    r[5] = (uint16_t)(at % 250);
    r[6] = (uint16_t)(at % 120);
  }
  SolarManager::ExtraRead readExtra(uint16_t address, uint16_t *word, bool) {
    if (!answers) {
      return SolarManager::EXTRA_READ_MISSED;
    }
    *word = address >= 0x8000 ? registers[address - 0x8000] : (uint16_t)(address == 0x0021 ? hours >> 16 : hours);
    return SolarManager::EXTRA_READ_OK;
  }
  // The day `day` after T0 is over, and the reader has seen it.
  void live(uint32_t day) {
    for (uint32_t at = 20000 + 24; at <= 20000 + 24 * day; at += 24) {
      write(at);
    }
    hours = 20000 + 24 * day;
    const uint32_t nowSec = 100000 + day * DAY;
    for (uint32_t poll = 0; poll < 200; ++poll) {
      reader.read(*this, nowSec + poll * 60);
    }
  }
  // A note with some of the records, as it is sent at the end of that day, or some seconds later; "": there is
  // nothing to send.
  std::string note(uint32_t day, bool whole, uint32_t later = 0) {
    const uint32_t places = whole ? reader.held() : reader.unsent();
    if (places == 0 && !whole) {
      return "";
    }
    PlainJsonDocument doc;
    doc["c"] = uid;
    doc["y"] = chargerlog::NOTE_TYPE;
    const uint32_t at = T0 + day * DAY + 12000 + later;
    doc["t"] = at;
    reader.write(doc["log"].to<JsonObject>(), places, 100000 + day * DAY + 12000 + later);
    reader.sent(places, at);
    std::string text;
    serializeJson(doc, text);
    return text;
  }
};
// The note reaches the server.
static void arrives(const std::string &note, uint32_t at) {
  JsonDocument doc;
  CHECK(deserializeJson(doc, note) == DeserializationError::Ok);
  gNow = at;
  handleChargerLogNote(doc, at);
}
// The days of a page's answer: "<hours>:<words>" for each.
static std::vector<std::string> daysOf(const std::string &answer) {
  PlainJsonDocument doc;
  CHECK(deserializeJson(doc, answer.substr(4)) == DeserializationError::Ok);
  std::vector<std::string> days;
  for (JsonObjectConst day : doc["days"].as<JsonArrayConst>()) {
    days.push_back(std::to_string(day["h"] | 0u) + ":" + (day["raw"] | ""));
  }
  return days;
}

// ---------------------------------------------------------------------------------------------
// The request
// ---------------------------------------------------------------------------------------------
static void testRequest() {
  const auto noteWith = [](const char *request) {
    return std::string("{\"req\":\"note.add\",\"file\":\"command.qo\",\"sync\":true,\"body\":{\"_target\":\"") + kSilas +
           "\",\"_type\":\"telemetry_request\",\"request\":\"" + request + "\",\"source\":\"server-dashboard\",\"_sv\":1}}";
  };
  freshServer();
  CHECK(sendTelemetryRequestCommand(kSilas, chargerlog::REQUEST));
  CHECK(sendTelemetryRequestCommand(kSilas, "telemetry"));
  CHECK(gCardNotes == std::vector<std::string>({noteWith("charger_log"), noteWith("telemetry")}));
  CHECK(gTransmissions == std::vector<std::string>(
                              {std::string(kSilas) + "||telemetry_request|outbox|Solar charger's log requested",
                               std::string(kSilas) + "||telemetry_request|outbox|On-demand telemetry update requested"}));

  // Whatever goes wrong with it, it says so, tells of no request, and leaves nothing behind.
  const auto fails = [](const char *uid) {
    gCardNotes.clear();
    gTransmissions.clear();
    CHECK(!sendTelemetryRequestCommand(uid, chargerlog::REQUEST));
    CHECK(gCardNotes.empty() && gTransmissions.empty() && gLiveJ == 0);
    freshServer();
  };
  fails(nullptr);
  fails("");
  gConfig.productUid[0] = '\0';
  fails(kSilas);
  gNoRequest = true;
  fails(kSilas);
  gNoBody = true;
  fails(kSilas);
  gNoAnswer = true;
  fails(kSilas);
  gCardErr = "timeout: no response from Notecard {io}";
  fails(kSilas);

  // The dashboard's Update button asks for a reading alone, and makes no entry for a log.
  EthernetClient browser;
  handleTelemetryRequestPost(browser, String(std::string("{\"client\":\"") + kSilas + "\"}"));
  CHECK(gStatus == 200);
  CHECK(gCardNotes == std::vector<std::string>({noteWith("telemetry")}));
  CHECK(entries() == 0 && gLiveJ == 0);
}

// ---------------------------------------------------------------------------------------------
// The table of logs
// ---------------------------------------------------------------------------------------------
static void testTable() {
  freshServer();
  CHECK(findChargerLog(kSilas) == nullptr && !removeChargerLog(kSilas));
  ChargerLog *silas = findOrCreateChargerLog(kSilas, gNow);
  CHECK(silas != nullptr && findChargerLog(kSilas) == silas && findOrCreateChargerLog(kSilas, gNow) == silas);
  CHECK_TEXT(silas->clientUid, kSilas);
  CHECK(silas->askedAt == 0 && !silas->open && silas->copy.empty() && !silas->copy.whole());
  CHECK(entries() == 1);
  for (const char *uid : {"", "Silas", "dev:", "dev:<b>"}) {
    CHECK(findOrCreateChargerLog(uid, gNow) == nullptr);
  }
  CHECK(entries() == 1);
  CHECK(removeChargerLog(kSilas) && entries() == 0 && !removeChargerLog(kSilas));
  // The longest id that there can be is known again, and a longer one is none.
  const std::string longest = "dev:" + std::string(43, '7');
  ChargerLog *held = findOrCreateChargerLog(longest.c_str(), gNow);
  CHECK(held != nullptr && findChargerLog(longest.c_str()) == held);
  CHECK(findOrCreateChargerLog((longest + "7").c_str(), gNow) == nullptr && entries() == 1);
  CHECK(removeChargerLog(longest.c_str()) && entries() == 0);

  // Without the memory for an entry there is none, and with it there is one the next time.
  gEntriesToFail = 1;
  CHECK(findOrCreateChargerLog(kSilas, gNow) == nullptr && entries() == 0);
  CHECK(findOrCreateChargerLog(kSilas, gNow) != nullptr && entries() == 1);

  // Twenty clients, whose last notes came an hour apart, the first one's first. One was asked and never
  // answered.
  const auto heard = [](const std::string &uid, uint32_t at) {
    JsonDocument doc;
    deserializeJson(doc, "{\"n\":1,\"b\":[\"TiAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\"]}");
    ChargerLog *log = findChargerLog(uid.c_str());
    CHECK(log != nullptr && log->copy.take(doc.as<JsonObjectConst>(), at));
  };
  freshServer();
  for (int i = 0; i < 20; ++i) {
    CHECK(findOrCreateChargerLog(uidOf(i).c_str(), gNow) != nullptr);
    if (i != 7) {
      heard(uidOf(i), T0 + (uint32_t)i * HOUR);
    }
  }
  ChargerLog *asked = findChargerLog(uidOf(7).c_str());
  asked->askedAt = T0 + 90000;
  CHECK(entries() == 20);
  const double old = (double)panelday::FRESH_SEC;
  CHECK(findOrCreateChargerLog(kSilas, T0 + old) == nullptr);
  CHECK(findOrCreateChargerLog(kSilas, 0.0) == nullptr);  // without a clock none is old
  CHECK(entries() == 20 && findChargerLog(uidOf(0).c_str()) != nullptr);
  // The first one gives way once it is old, and no other.
  silas = findOrCreateChargerLog(kSilas, T0 + old + 1);
  CHECK(silas != nullptr && silas->copy.empty() && entries() == 20);
  CHECK(findChargerLog(uidOf(0).c_str()) == nullptr);
  heard(kSilas, T0 + 40 * HOUR);
  CHECK(findOrCreateChargerLog(uidOf(0).c_str(), T0 + old + 1) == nullptr);
  // Then the next, whichever place it has; one without a memory for the new entry gives way all the same.
  CHECK(findOrCreateChargerLog(uidOf(20).c_str(), T0 + old + HOUR + 1) != nullptr);
  CHECK(findChargerLog(uidOf(1).c_str()) == nullptr);
  heard(uidOf(20), T0 + 40 * HOUR);
  gEntriesToFail = 1;
  CHECK(findOrCreateChargerLog(uidOf(21).c_str(), T0 + old + 2 * HOUR + 1) == nullptr);
  CHECK(findChargerLog(uidOf(2).c_str()) == nullptr && entries() == 19);
  CHECK(findOrCreateChargerLog(uidOf(21).c_str(), T0 + old + 2 * HOUR + 1) != nullptr && entries() == 20);
  heard(uidOf(21), T0 + 40 * HOUR);
  // The one that was asked goes by that.
  for (int i = 3; i < 20; ++i) {
    if (i != 7) {
      heard(uidOf(i), T0 + 40 * HOUR);
    }
  }
  CHECK(findOrCreateChargerLog(uidOf(22).c_str(), T0 + 90000 + old) == nullptr);
  CHECK(findOrCreateChargerLog(uidOf(22).c_str(), T0 + 90000 + old + 1) != nullptr);
  CHECK(findChargerLog(uidOf(7).c_str()) == nullptr && entries() == 20);
}

// ---------------------------------------------------------------------------------------------
// What the site page is answered
// ---------------------------------------------------------------------------------------------
static void testGet() {
  freshServer();
  CHECK_TEXT(get(""), "400 Missing 'client' UID");
  CHECK_TEXT(get("client="), "400 Missing 'client' UID");
  CHECK_TEXT(get("uid=dev:1"), "400 Missing 'client' UID");
  CHECK_TEXT(page(), "200 {\"open\":false,\"whole\":false,\"days\":[]}");
  CHECK(entries() == 0);  // to look makes no entry

  CHECK_TEXT(read(), kAsked);
  CHECK_TEXT(page(), "200 {\"asked\":1798000042,\"open\":true,\"whole\":false,\"days\":[]}");
  // The record of a day, by hand: 20000 h, 12.00 to 14.10 V, 23.4 Ah in and 5.6 out.
  const std::string log = "\"n\":8,\"b\":[\"TiAAAAAAD1wSDADqADgAAAAAAAAAAAAAAAAAAAAAAAA\"]";
  arrives(std::string("{\"c\":\"") + kSilas + "\",\"t\":1798003642,\"log\":{\"h\":20001,\"ago\":600," + log + "}}", T0 + 3700);
  const std::string day = "\"days\":[{\"h\":20000,\"end\":1797999442,\"bMin\":12,\"bMax\":14.1,\"in\":23.4,\"out\":5.6,\"pMax\":0,"
                          "\"ab\":0,\"eq\":0,\"fl\":0,\"place\":3,"
                          "\"raw\":\"4E20 0000 0000 0F5C 120C 00EA 0038 0000 0000 0000 0000 0000 0000 0000 0000 0000\"}]}";
  CHECK_TEXT(page(), "200 {\"asked\":1798000042,\"open\":true,\"read\":1798003042,\"hours\":20001,\"whole\":false," + day);
  arrives(std::string("{\"c\":\"") + kSilas + "\",\"t\":1798003700,\"log\":{\"h\":20001,\"ago\":658,\"all\":1," + log + "}}", T0 + 3800);
  CHECK_TEXT(page(), "200 {\"asked\":1798000042,\"open\":false,\"read\":1798003042,\"hours\":20001,\"whole\":true," + day);
  CHECK_TEXT(page(uidOf(1)), "200 {\"open\":false,\"whole\":false,\"days\":[]}");
  // One without a charger to read, whose server was not asked by a person.
  arrives("{\"c\":\"" + uidOf(1) + "\",\"t\":1798003700,\"log\":{\"no\":2}}", T0 + 3800);
  CHECK_TEXT(page(uidOf(1)), "200 {\"open\":false,\"whole\":false,\"no\":2,\"days\":[]}");

  // Where the memory gives out on the answer there is an error, never a part of the log.
  Client client(kSilas);
  client.live(1);
  arrives(client.note(1, true), T0 + DAY + 12010);
  const std::string whole = page();
  CHECK(daysOf(whole).size() == 32 && whole.compare(0, 4, "200 ") == 0);
  int wholes = 0, errors = 0;
  for (long left = 0; left < 400 && wholes < 3; ++left) {
    heapLeft(left);
    const std::string got = page();
    const long failed = gAlloc.failed;
    heapLeft(-1);
    if (failed == 0) {
      ++wholes;
      CHECK_TEXT(got, whole);
    } else {
      ++errors;
      CHECK_TEXT(got, "500 Not enough memory for the charger's log");
    }
  }
  CHECK(wholes == 3 && errors > 5);
}

static void testPost() {
  freshServer();
  CHECK_TEXT(post("{\"client\":"), "400 Invalid JSON");
  CHECK_TEXT(post(""), "400 Invalid JSON");
  for (const char *body : {"{}", "{\"client\":\"\"}", "{\"client\":7}", "{\"client\":\"Silas\"}", "{\"client\":\"dev:\"}"}) {
    CHECK_TEXT(post(body), "400 Missing or invalid 'client' UID");
  }
  gSignedIn = false;
  CHECK_TEXT(read(), "401 Session expired");
  gSignedIn = true;
  gConfig.productUid[0] = '\0';
  CHECK_TEXT(read(), "500 Product UID not configured \u2014 cannot ask for the charger's log");
  strcpy(gConfig.productUid, "com.example.product:tankalarm");
  CHECK(gCardNotes.empty() && entries() == 0);
  gEntriesToFail = 1;
  CHECK_TEXT(read(), "500 The server has no room for this charger's log");
  CHECK(gCardNotes.empty() && entries() == 0);

  // One request, however often the button is pressed, until there is an answer or the hour is over.
  CHECK_TEXT(read(), kAsked);
  CHECK(gCardNotes.size() == 1 && gCardNotes[0].find("\"request\":\"charger_log\"") != std::string::npos);
  CHECK(gCardNotes[0].find(kSilas) != std::string::npos && gLiveJ == 0);
  CHECK_TEXT(read(), kAlready);
  gNow = T0 + HOUR - 1;
  CHECK_TEXT(read(), kAlready);
  CHECK(gCardNotes.size() == 1);
  CHECK_TEXT(read(uidOf(1)), kAsked);  // of another client
  CHECK(gCardNotes.size() == 2);
  gNow = T0 + HOUR;
  CHECK_TEXT(read(), kAsked);
  CHECK(gCardNotes.size() == 3);
  CHECK(findChargerLog(kSilas)->askedAt == T0 + HOUR);
  arrives(std::string("{\"c\":\"") + kSilas + "\",\"t\":1798003700,\"log\":{\"no\":1}}", T0 + HOUR + 60);
  CHECK_TEXT(read(), kAsked);  // it was answered: a new one goes out
  CHECK(gCardNotes.size() == 4);

  // One that did not go out is no request: the next press tries again.
  freshServer();
  gCardErr = "timeout: no response from Notecard {io}";
  CHECK_TEXT(read(), "500 Failed to send the request");
  CHECK_TEXT(page(), "200 {\"open\":false,\"whole\":false,\"days\":[]}");
  gCardErr.clear();
  CHECK_TEXT(read(), kAsked);
  // Also of a client that was asked before: that request stands.
  gNow = T0 + 2 * HOUR;
  gNoAnswer = true;
  CHECK_TEXT(read(), "500 Failed to send the request");
  CHECK_TEXT(page(), "200 {\"asked\":1798000042,\"open\":true,\"whole\":false,\"days\":[]}");

  // Without a clock the server cannot tell how long ago it asked, and asks.
  freshServer();
  gNow = 0.0;
  CHECK_TEXT(read(), kAsked);
  CHECK_TEXT(page(), "200 {\"open\":true,\"whole\":false,\"days\":[]}");
  CHECK_TEXT(read(), kAsked);
  CHECK(gCardNotes.size() == 2);
}

// ---------------------------------------------------------------------------------------------
// From the client's reader to the page
// ---------------------------------------------------------------------------------------------
static void testDaysOfAClient() {
  // Forty days: all of the log at the client's start, each day what is new, and a start of the server in between.
  // `other` is a server that heard of the client on the last day only, and asked for the rest.
  Client client(kSilas);
  freshServer();
  client.live(0);
  arrives(client.note(0, true), T0 + 12010);
  CHECK(daysOf(page()).size() == 32 && gCardNotes.empty());
  for (uint32_t day = 1; day <= 40; ++day) {
    client.live(day);
    const std::string note = client.note(day, false);
    CHECK(note.size() < 300);  // a day's note is a small one
    if (day == 21) {
      restartServer();
    }
    arrives(note, T0 + day * DAY + 12010);
    CHECK_TEXT(client.note(day, false), "");  // nothing is left to send
    const std::vector<std::string> days = daysOf(page());
    CHECK(days.size() == (day == 21 ? 1u : 32u));
    CHECK_TEXT(days[0].substr(0, 6), std::to_string(20000 + 24 * day) + ":");
    // The request for the rest, and its answer, an hour later.
    CHECK(gCardNotes.size() == (day < 21 ? 0u : 1u));
    if (day == 21) {
      CHECK(page().find("\"open\":true") != std::string::npos);
      arrives(client.note(day, true), T0 + day * DAY + 15610);
      CHECK(daysOf(page()).size() == 32 && page().find("\"open\":false") != std::string::npos);
      CHECK(page().find("\"whole\":true") != std::string::npos);
    }
  }
  // The page has the charger's log, word for word.
  const std::vector<std::string> days = daysOf(page());
  for (uint32_t i = 0; i < 32 && i < days.size(); ++i) {
    const uint32_t hours = 20000 + 24 * (40 - i);
    std::string words;
    for (uint8_t w = 0; w < 16; ++w) {
      char word[8];
      snprintf(word, sizeof(word), "%s%04X", w > 0 ? " " : "", (unsigned)client.registers[(hours / 24 % 32) * 16 + w]);
      words += word;
    }
    CHECK_TEXT(days[i], std::to_string(hours) + ":" + words);
  }

  // A charger that does not answer: the client says so when it is asked, and the page has the days that came before.
  client.answers = false;
  Client silent(uidOf(1));
  silent.answers = false;
  silent.live(0);
  CHECK_TEXT(read(uidOf(1)), kAsked);
  arrives(silent.note(41, true), T0 + 41 * DAY);
  CHECK(page(uidOf(1)).find("\"open\":false,\"whole\":false,\"no\":2,\"days\":[]}") != std::string::npos);
}

// ---------------------------------------------------------------------------------------------
// Notes that come late
// ---------------------------------------------------------------------------------------------
// One that had to wait at the client comes after newer ones, and Notehub gives it a later time than
// theirs. Its own time says how old it is: it brings the days that no newer note told of.
static void testLateLog() {
  Client client(kSilas);
  client.live(0);
  const std::string start = client.note(0, true);
  freshServer();
  for (uint32_t day = 1; day <= 3; ++day) {
    client.live(day);
    arrives(client.note(day, false), T0 + day * DAY + 12010);
  }
  CHECK(daysOf(page()).size() == 3 && page().find("\"whole\":false") != std::string::npos);
  arrives(start, T0 + 3 * DAY + 20000);
  const std::vector<std::string> days = daysOf(page());
  CHECK(days.size() == 32);
  // The server does not say that this is all of it: it has asked for the whole log by then, on each of these days.
  CHECK(page().find("\"whole\":false") != std::string::npos && page().find("\"open\":true") != std::string::npos);
  CHECK(gCardNotes.size() == 3);
  // They are those of the charger, as all of the log that was read on the last day has them.
  const std::string last = client.note(3, true);
  freshServer();
  arrives(last, T0 + 3 * DAY + 20000);
  CHECK(days == daysOf(page()));
  // A client's clock that is far ahead counts for nothing: such a note goes by the time at Notehub, and
  // does not outdate those after it.
  const std::string time = "\"t\":" + std::to_string(T0 + 12000), ahead = "\"t\":" + std::to_string(T0 + 30 * DAY);
  std::string wrong = start;
  CHECK(wrong.find(time) != std::string::npos);
  wrong.replace(wrong.find(time), time.size(), ahead);
  freshServer();
  arrives(wrong, T0 + 12010);
  CHECK(daysOf(page()).size() == 32 && daysOf(page()) != days);
  arrives(last, T0 + 3 * DAY + 20000);
  CHECK(days == daysOf(page()));
}

// The whole log of the client's start comes late, or once more, after a restart of the server: that had notes since,
// and has them no more. The next one names the last of them, so the server knows, and asks for the whole log. As
// it does after a note that was lost.
static void testLateLogAfterARestart() {
  Client client(kSilas);
  client.live(0);
  const std::string start = client.note(0, true);
  freshServer();
  arrives(start, T0 + 12010);
  uint32_t day = 1;
  const auto oneDay = [&](bool comes) {
    client.live(day);
    const std::string note = client.note(day, false);
    if (comes) {
      arrives(note, T0 + day * DAY + 12010);
    }
    ++day;
  };
  const std::string whole = "\"whole\":true", part = "\"whole\":false", open = "\"open\":true";
  // All that the charger has, as of the last day.
  const auto answered = [&] {
    CHECK(page().find(part) != std::string::npos && page().find(open) != std::string::npos);
    arrives(client.note(day - 1, true), T0 + (day - 1) * DAY + 15610);
    CHECK(page().find(whole) != std::string::npos && page().find(open) == std::string::npos);
    const std::vector<std::string> days = daysOf(page());
    CHECK(days.size() == 32);
    for (uint32_t i = 0; i < days.size(); ++i) {
      CHECK_TEXT(days[i].substr(0, 6), std::to_string(20000 + 24 * (day - 1 - i)) + ":");
    }
  };
  while (day <= 5) {
    oneDay(true);
  }
  CHECK(page().find(whole) != std::string::npos && gCardNotes.empty());
  restartServer();
  arrives(start, T0 + 5 * DAY + 20000);
  CHECK(daysOf(page()).size() == 32 && gCardNotes.empty());
  oneDay(true);
  CHECK(gCardNotes.size() == 1);
  answered();
  oneDay(true);
  oneDay(true);
  CHECK(page().find(whole) != std::string::npos && gCardNotes.size() == 1);
  oneDay(false);
  CHECK(page().find(whole) != std::string::npos && gCardNotes.size() == 1);  // nobody can know yet
  oneDay(true);
  CHECK(gCardNotes.size() == 2);
  answered();
}

// The client answers a request, and right after that a new day goes out with its daily report. The times of the two
// are a second apart, also where both were made within one (sendChargerLog() in the client's sketch), so the server
// has the new day in whichever order they come. Where the later one comes first it does not know that it has all.
static void testTwoNotesASecondApart() {
  for (const bool inOrder : {true, false}) {
    Client client(kSilas);
    client.live(0);
    freshServer();
    arrives(client.note(0, true), T0 + 12010);
    gNow = T0 + DAY;
    CHECK_TEXT(read(), kAsked);
    const std::string answer = client.note(1, true);
    client.live(1);
    const std::string news = client.note(1, false, 1);
    arrives(inOrder ? answer : news, T0 + DAY + 12010);
    arrives(inOrder ? news : answer, T0 + DAY + 12020);
    CHECK(daysOf(page()).size() == 32 && daysOf(page())[0].compare(0, 6, "20024:") == 0);
    CHECK(page().find(inOrder ? "\"whole\":true" : "\"whole\":false") != std::string::npos);
    CHECK(page().find("\"open\":false") != std::string::npos && gCardNotes.size() == 1);
    // It asks for all of it with the next day then.
    client.live(2);
    arrives(client.note(2, false), T0 + 2 * DAY + 12010);
    CHECK(gCardNotes.size() == (inOrder ? 1 : 2));
    CHECK(daysOf(page()).size() == 32 && daysOf(page())[0].compare(0, 6, "20048:") == 0);
    const std::vector<std::string> days = daysOf(page());
    arrives(client.note(2, true, 60), T0 + 2 * DAY + 12070);
    CHECK(page().find("\"whole\":true") != std::string::npos && daysOf(page()) == days);
  }
}

// A request is open until the client answers it. What the client made before it, all of the log after a
// start or its answer to the request before, is no answer to it, whenever it comes; nor is a second copy
// of such a note. (By as much as the two clocks can differ, a note from just before it is taken for one.)
static void testAnswerFromBeforeTheRequest() {
  const std::string open = "\"open\":true", closed = "\"open\":false";
  const auto note = [](const char *log, uint32_t at) {
    return std::string("{\"c\":\"") + kSilas + "\",\"t\":" + std::to_string(at) + ",\"log\":{" + log + "}}";
  };
  const char *const logs[] = {"\"h\":20001,\"ago\":600,\"all\":1,\"n\":8,\"b\":[\"TiAAAAAAD1wSDADqADgAAAAAAAAAAAAAAAAAAAAAAAA\"]",
                              "\"all\":1,\"n\":0,\"b\":[]", "\"no\":1", "\"no\":2"};
  const char *const news = "\"n\":16,\"b\":[\"TjgAAAAAD1wSDADqADgAAAAAAAAAAAAAAAAAAAAAAAA\"]";
  for (const char *log : logs) {
    const uint32_t asked = T0 + DAY;
    for (uint32_t before : {DAY, HOUR, 601u}) {
      freshServer();
      gNow = asked;
      CHECK_TEXT(read(), kAsked);
      const std::string late = note(log, asked - before);
      arrives(note(news, asked + 30), asked + 40);  // nor are the news that came since
      arrives(late, asked + 60);
      CHECK(page().find(open) != std::string::npos);
      CHECK_TEXT(read(), kAlready);
      arrives(note(log, asked + 90), asked + 100);
      CHECK(page().find(closed) != std::string::npos);
      // Asked again after its answer: a second copy of either is no answer to that.
      gNow = asked + 2 * HOUR;
      CHECK_TEXT(read(), kAsked);
      arrives(late, asked + 2 * HOUR + 10);
      arrives(note(log, asked + 90), asked + 2 * HOUR + 20);
      CHECK(page().find(open) != std::string::npos);
      CHECK_TEXT(read(), kAlready);
      CHECK(gCardNotes.size() == 2);
    }
    freshServer();
    gNow = asked;
    CHECK_TEXT(read(), kAsked);
    arrives(note(log, asked - 600), asked + 60);
    CHECK(page().find(closed) != std::string::npos);
    // The server had no clock when it asked: it cannot tell, and takes the next one for the answer.
    freshServer();
    gNow = 0.0;
    CHECK_TEXT(read(), kAsked);
    arrives(note(log, asked - DAY), asked);
    CHECK(page().find(closed) != std::string::npos);
  }
}

// ---------------------------------------------------------------------------------------------
// Months on a bad line
// ---------------------------------------------------------------------------------------------
static uint32_t gSeed = 1;
static uint32_t randomBelow(uint32_t below) {
  gSeed = gSeed * 1103515245u + 12345u;
  return (gSeed >> 8) % below;
}

// A site hour by hour, both sides as the sketches do it. On a bad line notes and requests are lost, and notes come
// up to three days late, or twice, and the server is started again. Everywhere the client is started again now and
// then, the charger is without power for some hours, or somebody clears its log, and a request for a register is lost.
// Some chargers empty the place after the one that they write, as the one at the Silas site does after every second
// place (`empties` 2), or after every place (1): their oldest day goes before its place is written again.
struct Site {
  const bool badLine;
  const uint8_t empties;
  std::string gaveWay;  // the day that the last record made give way so, as days() has one: "" where it did not
  uint16_t registers[512];
  uint32_t hours = 20000, written = 20000;
  uint8_t next = 0;  // the place of the next record
  bool power = true, quiet = false;
  chargerlog::Reader reader;
  uint32_t clientStart = 0;  // seconds after T0, as all times here
  bool asked = false;
  uint32_t askedAt = 0;
  std::vector<std::pair<uint32_t, std::string>> notes;  // by the hour in which they reach the server
  std::vector<uint32_t> requests;                       // the hours in which they are there for the client
  size_t made = 0;  // requests of the server, ...
  size_t own = 0;   // ... and those that nobody pressed the button for

  Site(bool badLine, uint8_t empties) : badLine(badLine), empties(empties) {
    memset(registers, 0, sizeof(registers));
    for (uint32_t day = 31; day > 0; --day) {
      write(20000 - 24 * day);
    }
    write(20000);
    gaveWay.clear();  // before the client's time
  }
  void write(uint32_t at) {
    uint16_t *const r = registers + next * 16;
    const bool emptiesNext = empties != 0 && next % empties == 0;
    next = (uint8_t)((next + 1) % 32);
    memset(r, 0, 32);
    r[0] = (uint16_t)at;
    r[1] = (uint16_t)((at >> 16) & 0xFFu);
    r[3] = (uint16_t)(4000 + randomBelow(200));
    r[4] = (uint16_t)(4500 + randomBelow(300));
    r[5] = (uint16_t)randomBelow(250);
    r[6] = (uint16_t)randomBelow(120);
    gaveWay = emptiesNext ? dayAt(next) : "";
    if (emptiesNext) {
      memset(registers + next * 16, 0, 32);
    }
  }
  SolarManager::ExtraRead readExtra(uint16_t address, uint16_t *word, bool) {
    if (!quiet && randomBelow(200) == 0) {
      return SolarManager::EXTRA_READ_MISSED;
    }
    *word = address >= 0x8000 ? registers[address - 0x8000] : (uint16_t)(address == 0x0021 ? hours >> 16 : hours);
    return SolarManager::EXTRA_READ_OK;
  }
  // The client's part (sendChargerLog(), sendChargerLogNews() and answerChargerLogRequest() of its sketch).
  void send(uint32_t places, uint32_t at) {
    PlainJsonDocument doc;
    doc["c"] = kSilas;
    doc["y"] = chargerlog::NOTE_TYPE;
    doc["t"] = T0 + at;
    reader.write(doc["log"].to<JsonObject>(), places, at - clientStart);
    reader.sent(places, T0 + at);
    std::string text;
    serializeJson(doc, text);
    const uint32_t roll = badLine && !quiet ? randomBelow(100) : 99;
    if (roll < 10) {
      return;
    }
    const uint32_t due = at / HOUR + (roll < 20 ? 1 + randomBelow(72) : 0);
    notes.push_back({due, text});
    if (roll >= 20 && roll < 30) {
      notes.push_back({due + randomBelow(72), text});
    }
  }
  void sendNews(bool beforeReport, uint32_t at) {
    if (reader.wholeOwed()) {
      if (reader.whole()) {
        send(reader.held(), at);
      }
    } else if (beforeReport && reader.unsent() != 0) {
      send(reader.unsent(), at);
    }
  }
  void answer(uint32_t at) {
    if (asked && (reader.passed() || at - askedAt >= 2 * HOUR)) {
      send(reader.held(), at);
      asked = false;
    }
  }
  void anHour(uint32_t hour, bool writes) {
    const uint32_t from = hour * HOUR;
    if (!quiet && randomBelow(24 * 20) == 0) {
      power = false;
    } else if (quiet || randomBelow(20) == 0) {
      power = true;
    }
    if (power && ++hours - written >= 24 && writes) {
      write(hours);
      written = hours;
    }
    if (!quiet && randomBelow(24 * 60) == 0) {
      memset(registers, 0, sizeof(registers));
      gaveWay.clear();
    }
    if (!quiet && randomBelow(24 * 25) == 0) {
      reader.reset();
      clientStart = from;
      asked = false;
    }
    for (uint32_t at = from; power && at < from + HOUR; at += 60) {
      if (reader.read(*this, at - clientStart)) {
        if (asked) {
          answer(at);
        } else {
          sendNews(false, at);
        }
      }
    }
    if (hour % 24 == 8) {
      sendNews(true, from + 3590);
    }
    if (hour % 5 == 0) {
      for (size_t i = 0; i < requests.size();) {
        if (requests[i] > hour) {
          ++i;
          continue;
        }
        requests.erase(requests.begin() + (long)i);
        askedAt = asked ? askedAt : from + 3595;
        asked = true;
      }
      answer(from + 3595);
    }
    // The server's.
    gNow = T0 + from + 3599;
    if (badLine && !quiet && randomBelow(24 * 15) == 0) {
      restartServer();
    }
    for (size_t i = 0; i < notes.size();) {
      if (notes[i].first > hour) {
        ++i;
        continue;
      }
      const std::string note = notes[i].second;
      notes.erase(notes.begin() + (long)i);
      arrives(note, (uint32_t)gNow);
    }
    own += gCardNotes.size() - made;
    if (!quiet && randomBelow(24 * 12) == 0) {
      read();
    }
    for (; made < gCardNotes.size(); ++made) {
      if (!badLine || quiet || randomBelow(10) != 0) {
        requests.push_back(hour + randomBelow(3));
      }
    }
  }
  // The record at a place as the page has a day, "" where there is none.
  std::string dayAt(uint8_t place) const {
    const uint16_t *const r = registers + place * 16;
    const uint32_t at = (uint32_t)r[0] | ((uint32_t)(r[1] & 0xFFu) << 16);
    if (at == 0) {
      return "";
    }
    std::string words;
    for (uint8_t w = 0; w < 16; ++w) {
      char word[8];
      snprintf(word, sizeof(word), "%s%04X", w > 0 ? " " : "", (unsigned)r[w]);
      words += word;
    }
    return std::to_string(at) + ":" + words;
  }
  // Its log as the page has it.
  std::vector<std::string> days() const {
    std::vector<std::string> newestFirst;
    for (uint8_t back = 1; back <= 32; ++back) {
      const std::string day = dayAt((uint8_t)((next + 32 - back) % 32));
      if (!day.empty()) {
        newestFirst.push_back(day);
      }
    }
    return newestFirst;
  }
};

// Once all has gone well for ten days after sixty of that, the server has the charger's log, and says so. Where no
// note is lost or late, and the server is not started again, it never asks by itself. Of a charger that made its
// oldest day give way for the last record, the server has that day too, as the oldest: the client sent nothing
// for it. (It has it not where the charger wrote while a pass through the log was at that place: the client then
// took the log for cleared and sent all of it.)
static void testMonthsOnABadLine() {
  size_t own = 0, kept = 0, gone = 0;
  for (bool badLine : {true, false}) {
    for (uint32_t site = 0; site < 200; ++site) {
      gSeed = 7000 + site;
      freshServer();
      Site there(badLine, site % 4 == 2 ? 2 : site % 4 == 3 ? 1 : 0);
      for (uint32_t hour = 0; hour < 70 * 24 + 9; ++hour) {
        there.quiet = hour >= 60 * 24;
        there.anHour(hour, hour < 70 * 24);
      }
      const std::string said = page();
      CHECK(said.find("\"whole\":true") != std::string::npos);
      std::vector<std::string> days = there.days();
      if (!there.gaveWay.empty() && daysOf(said) != days) {
        days.push_back(there.gaveWay);
        ++kept;
      } else {
        gone += !there.gaveWay.empty();
      }
      CHECK(daysOf(said) == days);
      CHECK(badLine || there.own == 0);
      own += there.own;
    }
  }
  CHECK(own > 1000 && own < 200 * 60);
  CHECK(kept > 100 && gone < 5);
}

int main() {
  testRequest();
  testTable();
  testGet();
  testPost();
  testDaysOfAClient();
  testLateLog();
  testLateLogAfterARestart();
  testTwoNotesASecondApart();
  testAnswerFromBeforeTheRequest();
  testMonthsOnABadLine();
  restartServer();
  CHECK(gLiveJ == 0);
  printf("charger_log_server: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
