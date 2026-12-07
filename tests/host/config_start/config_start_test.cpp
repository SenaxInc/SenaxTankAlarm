// Host tests for what the client and the server do with their saved configuration at a start, and
// for the rule that follows from it. See README.md.
//
// A start that finds no configuration saves the defaults. A start whose configuration is there
// and could not be read (the file does not open, its read stops short, it does not parse) must
// not: the defaults would be written over a configuration that is still on the flash. It tries the
// load again, then runs on the defaults without saving them, and says so. On the client, a whole
// configuration from the server then ends that, and a part of one is refused.
//
// The code under test is the sketches' own text: ../tools/lift_from_sketch.py copies it, by name,
// into the build folder. From the client sketch: ensureConfigLoaded(), persistConfigIfDirty(), the
// one place that saves the client's configuration, and pollForConfigUpdates() with
// isWholeClientConfig(), which take a configuration from the server. From the server sketch:
// ensureConfigLoaded(), saveConfig(), through which everything but the settings page saves the
// server's configuration, and saveConfigOverUnread(), which is the settings page's. What these
// call is faked here: the loaders answer as the test tells them, and the writers count their
// calls. The two sketches use the same names, so each side has a namespace of its own. What the
// server's client config page sends is read from the server sketch when the test runs.

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <ArduinoJson.h>

#include "Arduino.h"  // the suite's stub: F(), a Serial that keeps what is printed, delay(), millis()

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
  uint32_t configEpoch;  // when the server made the configuration that runs (0: unknown)
};
static ClientConfig gConfig;
static const uint32_t kSavedEpoch = 500;  // that of the saved configuration

static bool storageAvailable = true;
static bool isStorageAvailable() { return storageAvailable; }

static int defaultsMade = 0;
static void createDefaultConfig(ClientConfig &cfg) {
  cfg.what = DEFAULTS;
  cfg.configEpoch = 0;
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
  cfg.configEpoch = kSavedEpoch;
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
static char gPendingConfigAckVersion[16] = "";
static unsigned long gPendingConfigAckRetryAt = 0;
static unsigned long gPendingConfigAckRetryDelayMs = 0;
static int ackSends = 0;
static void attemptPendingConfigAckSend() { ++ackSends; }

// The answers that go out at once (sendConfigAck()), as the server gets them. While acksFail is
// set, the Notecard takes none: sendConfigAck() says so, and failedAcks counts them.
struct Ack {
  bool success;
  std::string message;
  std::string version;
};
static std::vector<Ack> acks;
static bool acksFail = false;
static int failedAcks = 0;
static bool sendConfigAck(bool success, const char *message, const char *configVersion) {
  if (acksFail) {
    ++failedAcks;
    return false;
  }
  acks.push_back(Ack{success, message ? message : "", configVersion ? configVersion : ""});
  return true;
}

// The Notecard, as pollForConfigUpdates() uses it. Its inbox, config.qi, holds the notes from the
// server: a note.get hands on the oldest one, and takes it away when it asks for "delete".
#define CONFIG_INBOX_FILE "config.qi"
#define NOTECARD_FAILURE_THRESHOLD 5
struct J {
  std::string request;  // a request: what it asks for, and its fields
  std::map<std::string, std::string> strings;
  std::map<std::string, bool> bools;
  bool hasBody = false;  // a response that holds a note, ...
  std::string body;      // ... and the note's body, as JSON
};
static std::vector<std::string> inbox;     // the notes of config.qi, oldest first
static std::vector<std::string> requests;  // each request, as "note.get config.qi [delete]"
struct HostNotecard {
  J *newRequest(const char *request) {
    J *req = new J();
    req->request = request;
    return req;
  }
  J *requestAndResponse(J *req) {
    const bool remove = req->bools.count("delete") != 0 && req->bools["delete"];
    requests.push_back(req->request + " " + req->strings["file"] + (remove ? " delete" : ""));
    delete req;
    J *rsp = new J();
    if (!inbox.empty()) {
      rsp->hasBody = true;
      rsp->body = inbox.front();
      if (remove) {
        inbox.erase(inbox.begin());
      }
    }
    return rsp;
  }
  void deleteResponse(J *rsp) { delete rsp; }
};
static HostNotecard notecard;
static void JAddStringToObject(J *object, const char *name, const char *value) { object->strings[name] = value; }
static void JAddBoolToObject(J *object, const char *name, bool value) { object->bools[name] = value; }
static J *JGetObject(J *object, const char *name) {
  return (object->hasBody && strcmp(name, "body") == 0) ? object : nullptr;
}
static char *JConvertToJSONString(J *object) { return strdup(object->body.c_str()); }
static void NoteFree(void *text) { free(text); }
static int healthChecks = 0;
static bool checkNotecardHealth() {
  ++healthChecks;
  return false;
}

// applyConfigUpdate() is not run here (it sets up the hardware): below, it does what it does with
// the flags, and keeps what it was given.
static void applyConfigUpdate(const JsonDocument &doc);

#define strlcpy hostStrlcpy
#include <client_start_lifted.inc>  // made by lift_from_sketch.py, in the build folder
#undef strlcpy

static std::vector<std::string> applied;  // each configuration applied, as JSON
static void applyConfigUpdate(const JsonDocument &doc) {
  std::string json;
  serializeJson(doc, json);
  applied.push_back(json);
  gConfig.what = FROM_SERVER;
  gConfigUnread = false;
  gConfigDirty = true;
}

static const int kAttempts = CONFIG_LOAD_ATTEMPTS;
static const unsigned long kRetryMs = CONFIG_LOAD_RETRY_MS;

// A start: the client's memory is new.
static void start(std::initializer_list<Load> answers) {
  gConfig.what = NOTHING;
  gConfig.configEpoch = 0;
  gConfigDirty = false;
  gConfigUnread = false;
  gPendingConfigAck = false;
  gPendingConfigAckSuccess = false;
  gPendingConfigAckMessage[0] = '\0';
  gPendingConfigAckVersion[0] = '\0';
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

// A poll: pollForConfigUpdates() takes the oldest note of config.qi (inbox), and removes it once it
// has been answered.
static void poll() {
  requests.clear();
  acks.clear();
  failedAcks = 0;
  applied.clear();
  logLines.clear();
  Serial.printed.clear();
  pollForConfigUpdates();
}

// A configuration from the server, the one note in config.qi, and a poll.
static void receive(const std::string &body) {
  inbox.assign(1, body);
  poll();
}

// The note was answered and taken out of config.qi.
static bool removed() {
  return inbox.empty() && requests == std::vector<std::string>({"note.get config.qi", "note.get config.qi delete"});
}

// It was refused: nothing was applied, the server is told at once (with the version it gave the
// configuration), and both logs say so.
static bool refused(const char *version) {
  return applied.empty() && acks.size() == 1 && !acks[0].success &&
         acks[0].message == "Not applied: saved config unreadable; send the whole config" &&
         acks[0].version == version && removed() && !gPendingConfigAck && printed("Partial config refused") &&
         logLines == std::vector<std::string>({"Partial config refused: saved config unreadable"});
}

// It was applied: the answer waits for its save (persistConfigIfDirty()).
static bool taken(const char *version) {
  return applied.size() == 1 && acks.empty() && removed() && gPendingConfigAck && gPendingConfigAckSuccess &&
         std::string(gPendingConfigAckVersion) == version && gConfigDirty && logLines.empty();
}

// A whole configuration, as the server's client config page sends one, with what the server adds
// (its version, and when it was made) ...
static const char kWhole[] =
    "{\"site\":\"North Yard\",\"deviceLabel\":\"Tank 4\",\"sampleSeconds\":1800,\"reportHour\":13,"
    "\"reportMinute\":30,\"sensors\":[{\"number\":1,\"name\":\"Diesel\"}],\"_cv\":\"0000AA01\",\"_ts\":1000}";
// ... and a part of one, as the server's /api/config passes it on.
static const char kPart[] = "{\"sampleSeconds\":600,\"_cv\":\"0000AA02\",\"_ts\":1001}";

// kWhole with one of its settings taken out (json null), or set to what json holds.
static std::string wholeWith(const char *key, const char *json) {
  JsonDocument doc;
  CHECK(!deserializeJson(doc, kWhole));
  if (json) {
    JsonDocument value;
    CHECK(!deserializeJson(value, json));
    doc[key] = value;
  } else {
    doc.remove(key);
  }
  std::string out;
  serializeJson(doc, out);
  return out;
}

static void testPoll() {
  gNotecardAvailable = true;
  storageAvailable = true;
  saveWorks = true;

  // Where the saved configuration was read, a part of one is merged into it, and the answer waits
  // for its save. Its time is that of the configuration from then on.
  start({LOADED});
  CHECK(gConfig.configEpoch == kSavedEpoch);
  receive(kPart);
  CHECK(taken("0000AA02") && applied[0] == kPart);
  CHECK(gConfig.configEpoch == 1001 && !gConfigUnread);
  persistConfigIfDirty();
  CHECK(saves == 1 && inTheFile == FROM_SERVER && ackSends == 1);
  // ... and one that is not later than the configuration that runs is not applied.
  start({LOADED});
  receive("{\"sampleSeconds\":600,\"_cv\":\"0000AA03\",\"_ts\":500}");
  CHECK(applied.empty() && removed() && gConfig.configEpoch == kSavedEpoch && gConfig.what == SAVED);
  CHECK(!printed("Partial config refused"));

  // Where it could not be read, a part of one is refused: merged into the defaults, it would be
  // saved in the place of the configuration that is still there. Nothing changes.
  start({UNREAD});
  receive(kPart);
  CHECK(refused("0000AA02"));
  CHECK(gConfigUnread && !gConfigDirty && gConfig.what == DEFAULTS && gConfig.configEpoch == 0);
  persistConfigIfDirty();
  CHECK(saves == 0 && ackSends == 0);
  // ... so is one with no version and no time,
  receive("{\"sampleSeconds\":600}");
  CHECK(refused("") && gConfigUnread);
  // ... and one that lacks any of the settings that a whole one has, or whose monitors are not a list.
  for (const char *key : {"site", "deviceLabel", "sampleSeconds", "reportHour", "reportMinute", "sensors"}) {
    receive(wholeWith(key, nullptr));
    CHECK(refused("0000AA01") && gConfigUnread);
    receive(wholeWith(key, "null"));
    CHECK(refused("0000AA01") && gConfigUnread);
  }
  receive(wholeWith("sensors", "{\"number\":1}"));
  CHECK(refused("0000AA01") && gConfigUnread);
  receive(wholeWith("sensors", "7"));
  CHECK(refused("0000AA01") && gConfigUnread);
  CHECK(gConfig.what == DEFAULTS && gConfig.configEpoch == 0 && saves == 0);
  // A note that is not JSON is answered as it always was.
  receive("{\"sampleSeconds\":");
  CHECK(applied.empty() && acks.size() == 1 && !acks[0].success && acks[0].message == "Invalid JSON");
  CHECK(removed() && gConfigUnread && !printed("Partial config refused"));
  // A whole one is taken: it runs, and is saved in the place of the one that could not be read.
  // Its time becomes the configuration's: the time of the one that could not be read is unknown.
  receive(kWhole);
  CHECK(taken("0000AA01") && applied[0] == kWhole);
  CHECK(!gConfigUnread && gConfig.what == FROM_SERVER && gConfig.configEpoch == 1000);
  persistConfigIfDirty();
  CHECK(saves == 1 && inTheFile == FROM_SERVER && !gConfigDirty && ackSends == 1);
  // ... and from then on a part of one is merged as usual.
  receive(kPart);
  CHECK(taken("0000AA02") && gConfig.configEpoch == 1001);
  // A whole one with no monitors (an empty list) is whole too.
  start({UNREAD});
  receive(wholeWith("sensors", "[]"));
  CHECK(taken("0000AA01") && !gConfigUnread);

  // Where the Notecard does not take the answer that refuses it, the note stays in config.qi until
  // a poll's answer goes out: nothing is applied, and each poll refuses it and sends the answer
  // again. The client's log keeps the refusal only when its answer goes. (The server would send
  // the configuration again, and in the end give it up, as it does where no answer came.)
  start({UNREAD});
  acksFail = true;
  receive(kPart);
  CHECK(applied.empty() && acks.empty() && failedAcks == 1 && !gPendingConfigAck && logLines.empty());
  CHECK(inbox == std::vector<std::string>({kPart}) && requests == std::vector<std::string>({"note.get config.qi"}));
  CHECK(printed("Partial config refused") && printed("keeping config.qi for retry"));
  CHECK(gConfigUnread && !gConfigDirty && gConfig.what == DEFAULTS && gConfig.configEpoch == 0);
  poll();
  CHECK(applied.empty() && failedAcks == 1 && inbox.size() == 1 && printed("keeping config.qi for retry") &&
        logLines.empty());
  acksFail = false;
  poll();
  CHECK(refused("0000AA02") && !printed("keeping config.qi"));
  CHECK(gConfigUnread && gConfig.what == DEFAULTS && gConfig.configEpoch == 0);
  // ... the notes behind it (the server's resends of the part, or a whole one) wait until it has
  // gone, and are then taken one a poll,
  start({UNREAD});
  acksFail = true;
  inbox = {kPart, kPart, kWhole};
  poll();
  CHECK(applied.empty() && failedAcks == 1 && inbox == std::vector<std::string>({kPart, kPart, kWhole}));
  acksFail = false;
  poll();
  CHECK(applied.empty() && acks.size() == 1 && !acks[0].success && acks[0].version == "0000AA02");
  CHECK(inbox == std::vector<std::string>({kPart, kWhole}) && logLines.size() == 1);
  poll();
  CHECK(applied.empty() && acks.size() == 1 && !acks[0].success && acks[0].version == "0000AA02");
  CHECK(inbox == std::vector<std::string>({kWhole}) && logLines.size() == 1);
  CHECK(requests == std::vector<std::string>({"note.get config.qi", "note.get config.qi delete"}));
  poll();
  CHECK(taken("0000AA01") && applied[0] == kWhole && !gConfigUnread && gConfig.configEpoch == 1000);
  // ... and after a start that reads the saved configuration, the part is merged into it.
  start({UNREAD});
  acksFail = true;
  receive(kPart);
  CHECK(failedAcks == 1 && inbox.size() == 1 && applied.empty());
  acksFail = false;
  start({LOADED});
  poll();
  CHECK(taken("0000AA02") && applied[0] == kPart && gConfig.configEpoch == 1001);
  // A note that is not JSON is taken out of config.qi all the same: it is of no use.
  start({UNREAD});
  acksFail = true;
  receive("{\"sampleSeconds\":");
  CHECK(applied.empty() && acks.empty() && failedAcks == 1 && removed() && !printed("keeping config.qi"));
  acksFail = false;

  // No note in config.qi: the look is all that is made.
  start({UNREAD});
  inbox.clear();
  requests.clear();
  acks.clear();
  pollForConfigUpdates();
  CHECK(requests == std::vector<std::string>({"note.get config.qi"}) && acks.empty());
  CHECK(gConfigUnread && gConfig.what == DEFAULTS);
}

// A key at the top level of an object literal, and whether its value starts with an empty list:
// `[]`, with nothing but white space or comments between the brackets (only how the value starts is
// read: `[].concat(x)` counts, `([])` does not).
struct LiteralKey {
  std::string name;
  bool emptyList;
};

// The index of the first character at or after text[i] that is neither white space nor in a
// comment; text.size() where there is none, also where a comment does not end.
static size_t skipBlanks(const std::string &text, size_t i) {
  while (i < text.size()) {
    if (isspace((unsigned char)text[i])) {
      ++i;
    } else if (text.compare(i, 2, "//") == 0) {
      i = text.find('\n', i + 2);
    } else if (text.compare(i, 2, "/*") == 0) {
      i = text.find("*/", i + 2);  // from after the opener: "/*/" ends no comment
      if (i != std::string::npos) {
        i += 2;
      }
    } else {
      return i;
    }
  }
  return text.size();
}

// Whether a '/' that comes after `last` (the last character read that is neither white space nor
// in a comment) opens a regular expression: an operand comes next. After anything else it is a
// division. The server's page checker (check_web_pages.py) tells the two apart by the same
// characters; it also reads words such as `return`, which this does not.
static bool regexMayFollow(char last) {
  static const std::string operandNext = "(,=:[!&|?{};+-*%<>~^";
  return operandNext.find(last) != std::string::npos;
}

// The keys at the top level of the JavaScript object literal whose opening brace stands just before
// text[from], in their order. Brackets inside the values are counted. Strings, regular expressions
// and comments are stepped over, so that what they hold is taken for neither a key nor a bracket,
// and white space or comments may stand around a key's colon. Only names are read as keys, not
// quoted, number or computed ([k]) ones. That is all the JavaScript it reads: a template literal
// runs to its next backtick (one inside a ${} ends it), a spread adds no key, and a regular
// expression ends at its line's end at the latest. False where a name in a key's place has no colon
// after it (a shorthand property, a method) or the literal does not end; the keys found before are
// kept.
static bool readTopLevelKeys(const std::string &text, size_t from, std::vector<LiteralKey> &keys) {
  int depth = 1;
  bool keyNext = true;  // after the opening brace, and after a comma at the top level
  char last = '{';
  size_t i = from;
  while ((i = skipBlanks(text, i)) < text.size()) {
    const char c = text[i];
    const bool keyHere = keyNext;
    keyNext = false;
    if (keyHere && (isalpha((unsigned char)c) || c == '_' || c == '$')) {
      size_t end = i;
      while (end < text.size() && (isalnum((unsigned char)text[end]) || text[end] == '_' || text[end] == '$')) {
        ++end;
      }
      const size_t colon = skipBlanks(text, end);
      if (colon >= text.size() || text[colon] != ':') {
        return false;
      }
      const size_t open = skipBlanks(text, colon + 1);
      const size_t close = (open < text.size() && text[open] == '[') ? skipBlanks(text, open + 1) : text.size();
      keys.push_back({text.substr(i, end - i), close < text.size() && text[close] == ']'});
      i = colon;  // read next, as what comes before the value
      continue;
    }
    if (c == '\'' || c == '"' || c == '`') {
      for (++i; i < text.size() && text[i] != c; ++i) {
        if (text[i] == '\\') {
          ++i;
        }
      }
    } else if (c == '/' && regexMayFollow(last)) {
      bool inClass = false;  // in a [...] class a '/' ends nothing
      for (++i; i < text.size() && text[i] != '\n' && (inClass || text[i] != '/'); ++i) {
        if (text[i] == '\\') {
          ++i;
        } else if (text[i] == '[') {
          inClass = true;
        } else if (text[i] == ']') {
          inClass = false;
        }
      }
    } else if (c == '{' || c == '[' || c == '(') {
      ++depth;
    } else if (c == '}' || c == ']' || c == ')') {
      if (--depth == 0) {
        return true;
      }
    } else if (c == ',' && depth == 1) {
      keyNext = true;
    }
    last = c;
    ++i;
  }
  return false;
}

// The keys that readTopLevelKeys() finds in `body` (the literal after its opening brace), in their
// order, with "[]" after one whose value is an empty list; "-" ahead of them where it answers false.
static std::string keysOf(const char *body) {
  std::vector<LiteralKey> keys;
  std::string found = readTopLevelKeys(body, 0, keys) ? "" : "-";
  for (size_t k = 0; k < keys.size(); ++k) {
    found += (k == 0 ? "" : ",") + keys[k].name + (keys[k].emptyList ? "[]" : "");
  }
  return found;
}

// The reader, on literals made for it. JavaScript finds the same keys in each, but in the one with
// keys that are not names and where the answer is "-" (a shorthand property, literals that do not
// end).
static void testTopLevelKeyReader() {
  CHECK(keysOf("a:1,b:{c:2,d:[3,{e:4}]},f:g(5,6),h:i?j:k}") == "a,b,f,h");
  CHECK(keysOf("a:f(1,2)?x:y,b:1}") == "a,b");
  CHECK(keysOf("_a:1,$b:2,a_1:3,b2:4}") == "_a,$b,a_1,b2");
  // Only names are read as keys: not quoted, number or computed ones, nor a name in the value after
  // one of those.
  CHECK(keysOf("a:1,'b':c,2:d,[e]:f,g:2}") == "a,g");
  // An empty list, and white space or comments around a key's colon or between its brackets.
  CHECK(keysOf("sensors:[],x:1,y:[ ],z:[1]}") == "sensors[],x,y[],z");
  CHECK(keysOf("a :1,b\t:\n2,c/*x*/:/*y*/3}") == "a,b,c");
  CHECK(keysOf("s: [ /* none */ ],t:[\n],u:[ 1 ]}") == "s[],t[],u");
  // Strings: brackets, quotes, commas and comment openers in one count for nothing.
  CHECK(keysOf("a:'}',b:\"{\",c:`]`,d:'\\'',e:\"\\\"\",f:'x,g:1',h:1}") == "a,b,c,d,e,f,h");
  CHECK(keysOf("a:\"it's\",b:'\\\\',c:`\n`,d:f(')'),e:[\"]\"],g:1}") == "a,b,c,d,e,g");
  CHECK(keysOf("a:'/*',b:'//',c:1}") == "a,b,c");
  // A comment is no key, and a bracket in one counts for nothing.
  CHECK(keysOf("a:1,/*b:2,*/c:3}") == "a,c");
  CHECK(keysOf("a:1,// b:2,\nc:3}") == "a,c");
  CHECK(keysOf("a:1,//}\nc:3}") == "a,c");
  CHECK(keysOf("a:1/* } */,c:3}") == "a,c");
  CHECK(keysOf("a:1,/*x*/c:3}") == "a,c");
  CHECK(keysOf("a:f(/* ) */1),b:[// ]\n2],c:3}") == "a,b,c");
  // "/*/" opens a comment and ends none; "/**/" is a whole one.
  CHECK(keysOf("a:1,/*/ } */c:3}") == "a,c");
  CHECK(keysOf("a:1,/*/ b:2, */c:3}") == "a,c");
  CHECK(keysOf("a:1,/**/c:3}") == "a,c");
  CHECK(keysOf("a:1,/* x **/c:3}") == "a,c");
  // The read goes on after the whole "*/": a comment right after one, or a '*' or '/' after one.
  CHECK(keysOf("a:1,/*x*//*y*/c:3}") == "a,c");
  CHECK(keysOf("a:2/*x*/*3,c:1}") == "a,c");
  CHECK(keysOf("a:1/*x*//2,b:3}") == "a,b");
  // A regular expression, where an operand comes next: what it holds counts for nothing ...
  CHECK(keysOf("a:1,b:s.replace(/\\//g,'_'),c:3}") == "a,b,c");
  CHECK(keysOf("a:/^https?:\\/\\//.test(u),b:/\\/*$/,c:1}") == "a,b,c");
  CHECK(keysOf("a:/[/*]/,b:/}/g,c:f(/,d:/),e:[1,/]/],g:h?/'/:/{/,i:1}") == "a,b,c,e,g,i");
  CHECK(keysOf("a:[/]/],b:x=/}/,c:!/}/,d:1&&/}/,e:2||/}/,f:3?/}/:/}/,g:4+/}/,h:5-/}/,i:6*/}/,"
                "j:7%/}/,k:8</}/,l:9>/}/,m:~/}/,n:1^/}/,o:()=>{/}/;/}/;if(x){}/}/.test(y)},p:1}") ==
        "a,b,c,d,e,f,g,h,i,j,k,l,m,n,o,p");
  // ... and elsewhere a '/' is a division.
  CHECK(keysOf("a:x/2,b:3/4,c:(5)/6,d:e[0]/7,f:'8'/9,g:h/*i*//2,j:1}") == "a,b,c,d,f,g,j");
  CHECK(keysOf("a:\"8\"/9,b:`8`/9,c:/8//9,d:2/3,e:1}") == "a,b,c,d,e");
  // After ++ a '/' is read as a regular expression's start (it is a division there), which ends at
  // its line's end at the latest.
  CHECK(keysOf("a:x++/2\n,b:3}") == "a,b");
  // A name with no colon after it, and literals that do not end.
  CHECK(keysOf("a,b:1}") == "-");
  CHECK(keysOf("a:1,b:{c:2}") == "-a,b");
  CHECK(keysOf("a:1,/* b:2}") == "-a");
  CHECK(keysOf("a:1,// b:2}") == "-a");
  // The read ends at the literal's closing brace.
  CHECK(keysOf("a:1};x={b:2,c:3}") == "a");
}

// The server's client config page is what sends a whole configuration: its collectConfig() makes
// one object literal, `const cfg={...}`, and then fills in the monitors. That literal is read here
// from the server sketch (SERVER_SKETCH, from the Makefile). A configuration with each of its
// top-level settings, and with the monitors as the list it starts them with, must be whole for
// isWholeClientConfig(): were the page to stop sending one of the settings that a whole one has,
// a client whose saved configuration could not be read would refuse every configuration it sends.
static void testPageSendsWholeConfig() {
  std::ifstream in(SERVER_SKETCH);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const std::string function = "function collectConfig(){";
  const std::string literal = "const cfg={";
  const size_t at = text.find(function);
  CHECK(at != std::string::npos && text.find(function, at + 1) == std::string::npos);
  const size_t i = (at == std::string::npos) ? std::string::npos : text.find(literal, at);
  // Once in the sketch, as the function is: this search does not step over comments, so an older
  // literal kept in a comment ahead of the real one would be read in its place.
  CHECK(i != std::string::npos && text.find(literal) == i && text.find(literal, i + 1) == std::string::npos);
  if (i == std::string::npos) {
    return;
  }
  // Each key is set to 1, except one that the literal starts as an empty list (the monitors), which
  // is set to an empty list.
  std::vector<LiteralKey> keys;
  CHECK(readTopLevelKeys(text, i + literal.size(), keys));
  JsonDocument sent;
  for (const LiteralKey &key : keys) {
    if (key.emptyList) {
      sent[key.name].to<JsonArray>();
    } else {
      sent[key.name] = 1;
    }
  }
  CHECK(isWholeClientConfig(sent));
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
  client::testPoll();
  client::testTopLevelKeyReader();
  client::testPageSendsWholeConfig();
  server::test();
  if (failures) {
    fprintf(stderr, "config_start: %d of %d checks failed\n", failures, checks);
    return 1;
  }
  printf("config_start: all %d checks passed\n", checks);
  return 0;
}
