// The server sketch's panel code, lifted out of the sketch (extract.py) and run on a PC against
// stand-ins for the rest of the sketch. What it covers is listed at main().
//
//   make -C tests/host/panel_server test ARDUINOJSON_DIR=<ArduinoJson's src> ARDUINO_HOST_DIR=<dir>
//
// (<dir>: a folder that holds ArduinoCore-API 1.5.2, whose String the Opta's core brings.)
// On Linux or WSL only, with glibc: harnessFopen() makes a file that does not behave with
// fopencookie(), which macOS does not have.
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <functional>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <ArduinoJson.h>
#include "failing_alloc.h"
// A document on the harness's own memory, which never runs out.
typedef ArduinoJson::JsonDocument PlainJsonDocument;
// The documents of the lifted code, and of TankAlarm_PanelDay.h, take their memory from gAlloc.
#define JsonDocument TestJsonDocument
#include <TankAlarm_PanelDay.h>
#include <TankAlarm_ChargerWatch.h>
#include <TankAlarm_ChargerLog.h>
// What was forecast for a client's site, as handleAlarm() reads it (tested in ../panel_weather).
#include "../../../TankAlarm-112025-Server-BluesOpta/TankAlarm_PanelWeather.h"
// The server's own clock, by which the emails' lines tell their times (tested in ../local_clock).
#include "../../../TankAlarm-112025-Server-BluesOpta/TankAlarm_LocalClock.h"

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
#define CHECK_TEXT(got, want)                                                                \
  do {                                                                                       \
    ++gChecks;                                                                               \
    const std::string got_ = (got);                                                          \
    const std::string want_ = (want);                                                        \
    if (got_ != want_) {                                                                     \
      ++gFailures;                                                                           \
      printf("FAIL %s:%d:\n  got  \"%s\"\n  want \"%s\"\n", __FILE__, __LINE__, got_.c_str(), want_.c_str()); \
    }                                                                                        \
  } while (0)

// ---------------------------------------------------------------------------------------------
// Stand-ins for Arduino and for the rest of the sketch
// ---------------------------------------------------------------------------------------------
#define F(x) x
#define HEX 16
static std::string gSerial;
struct SerialStub {
  void print(const char *s) { gSerial += s; }
  void print(char c) { gSerial += c; }
  void print(int v, int = 10) { gSerial += std::to_string(v); }
  void print(unsigned v, int = 10) { gSerial += std::to_string(v); }
  void print(long v) { gSerial += std::to_string(v); }
  void print(unsigned long v) { gSerial += std::to_string(v); }
  void print(float v) { char b[32]; snprintf(b, sizeof(b), "%.2f", (double)v); gSerial += b; }
  void print(double v) { char b[32]; snprintf(b, sizeof(b), "%.2f", v); gSerial += b; }
  void write(unsigned char c) { gSerial += (char)c; }
  template <typename T> void println(T v) { print(v); gSerial += '\n'; }
  template <typename T> void println(T v, int base) { print(v, base); gSerial += '\n'; }
  void println() { gSerial += '\n'; }
};
static SerialStub Serial;

// millis() is an unsigned long, which is 32 bits on the Opta and 64 on this PC. Here it is 32,
// and so are the longs of the lifted code (see where it is included) and its constants written
// with UL (extract.py writes them with U), so that the clock and a sum with one of them wrap here
// as they do there, after 49.7 days.
static uint32_t gMillis = 1000;
static uint32_t millis() { return gMillis; }
static double gNow = 0.0;
static double currentEpoch() { return gNow; }

static size_t harnessStrlcpy(char *dst, const char *src, size_t size) {
  const size_t len = strlen(src);
  if (size > 0) {
    const size_t n = len < size - 1 ? len : size - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
  }
  return len;
}
#define strlcpy harnessStrlcpy

#define MAX_CLIENT_METADATA 20
#define TEMPERATURE_UNAVAILABLE -999.0f
#define MIN_SMS_ALERT_INTERVAL_SECONDS 300
#define MAX_EMAIL_BUFFER 800
#define FILESYSTEM_AVAILABLE
#define ARDUINO_OPTA
// The build's switch for the weather in a panel alarm, which a test turns off.
static bool gWeatherEnabled = true;
#define PANEL_WEATHER_ENABLED gWeatherEnabled

struct LogLine {
  std::string message, level, source;
};
static std::vector<LogLine> gLog;
static void addServerSerialLog(const char *message, const char *level = "info", const char *source = "server") {
  gLog.push_back({message, level, source});
}
static void serialPrintUntrusted(const char *s) { Serial.println(s); }

static bool gClientMetadataDirty = false;
static std::vector<std::string> gSms;
static std::string fileText();
struct Email {
  std::string subject, message;
  std::string fileThen;  // the file of panel days as it was when the email was sent
  std::string to;
  std::string id;         // the message id, by which the bridge tells a second try of the note
  size_t bodyLength = 0;    // of its JSON, as sendEmailAlert() wrote it
  bool idInBody = false;  // whether the body has an "id" at all (null or not)
};
static std::vector<Email> gEmails;
// A text goes to one number, unless it is refused, as by a Notecard that does not take it, or goes
// through the sketch's own function (gSmsSketch): then to those of the contacts, one note for each.
static bool gSmsRefused = false;
static bool gSmsSketch = false;
static int gSmsTries = 0;
static std::vector<std::string> gSmsTo;  // of the sketch's own notes
static uint8_t sketchSendSmsAlert(const char *message, const char *alarmId, const char *listKey, bool *failed,
                                  charger::Texted *texted);
static uint8_t sendSmsAlert(const char *message, const char *alarmId = nullptr, const char *listKey = "smsAlertRecipients",
                            bool *failed = nullptr, charger::Texted *texted = nullptr) {
  ++gSmsTries;
  if (gSmsSketch) {
    return sketchSendSmsAlert(message, alarmId, listKey, failed, texted);
  }
  if (failed != nullptr) {
    *failed = gSmsRefused;
  }
  if (gSmsRefused) {
    return 0;
  }
  gSms.push_back(message);
  return 1;
}

// sendEmailAlert() is the sketch's own (lifted). What it stands on is stood in for here: the
// contacts, Arduino's String, and the Notecard, which can be made to refuse a note.
// The contacts are the sketch's own to read (loadContactsConfig(), lifted) from
// /fs/contacts_config.json: setContacts() further down writes that file. The cache of them is
// the sketch's String, which is a std::string here.
static const char *const kContactsOne =
    "{\"contacts\":[{\"id\":\"c1\",\"name\":\"Ops\",\"email\":\"ops@example.com\"}],"
    "\"emailAlertRecipients\":[\"c1\"]}";
static std::string gContactsCache;
static bool gContactsCacheValid = false;
static bool isRealEmailAddress(const char *email) { return email != nullptr && strchr(email, '@') != nullptr; }
static bool isRealPhoneNumber(const char *number) { return number != nullptr && number[0] == '+'; }
static bool isSmsOptedOut(JsonDocument &doc, const char *number) {
  for (JsonVariant v : doc["smsOptOut"].as<JsonArray>()) {
    if (strcmp(v | "", number) == 0) return true;
  }
  return false;
}
static bool isEmailOptedOut(JsonDocument &doc, const char *email) {
  for (JsonVariant v : doc["optedOut"].as<JsonArray>()) {
    if (strcmp(v | "", email) == 0) return true;
  }
  return false;
}
static int gEmailIds = 0;
static void buildEmailMessageId(char *out, size_t outLen) { snprintf(out, outLen, "srv-%d", ++gEmailIds); }
// The server's id, which its Notecard gives (hub.get's "device"; empty while it has given none).
static const char *const kServerUid = "dev:860000000099999";
static char gServerUid[48] = "";
// What the Notecard was asked, in order, with each kick of the watchdog among the requests.
static std::string gCardTrace;
static void dfuKickWatchdog() { gCardTrace += "kick "; }
static unsigned long gDelayed = 0;
static void delay(unsigned long ms) { gDelayed += ms; }
struct Transmission {
  std::string type, status, detail;
};
static std::vector<Transmission> gTransmissions;
static void logTransmission(const char *, const char *, const char *type, const char *status, const char *detail) {
  gTransmissions.push_back({type, status, detail});
}
// Arduino's String itself, not a stand-in: the Opta core's own String.h, and its String.cpp built
// unchanged beside this file (the Makefile). What a String does when there is no memory for its text
// is the core's own doing here: one that cannot be made has no text at all (its c_str() is
// null), one that cannot grow stays as it was, and += does not say so. The realloc() the Strings
// grow on is tankStringRealloc() (arduino_stubs.cpp), which can refuse: all growths, the ones
// after so many that work, or those past a size.
#undef F
#include ARDUINO_STRING_H
#undef F
#define F(x) x
extern "C" {
extern long gStrLeft, gStrFailing, gStrMaxBytes, gStrCalls, gStrFailed;
extern int gStrAllFail;
}
// The Strings' heap as it is when nothing is to go wrong.
static void stringsWork() {
  gStrLeft = -1;
  gStrFailing = -1;
  gStrMaxBytes = -1;
  gStrAllFail = 0;
  gStrCalls = 0;
  gStrFailed = 0;
}
// The Notecard: a note.add of an email is taken (and the email counted as sent), refused with an
// error, not answered, or taken with its answer lost on the way back (CARD_LOST: the email goes
// out, and the sketch hears nothing of it). Of a request that the Notecard does not answer its
// library (note-c 1.8.5, n_request.c) gives the sketch an answer of its own, after tries of its
// own: an error that has "{io}" in it. It gives none at all (CARD_NULL) only where it has no
// memory, for the request's text or for that answer. hub.get and card.version, which the server asks
// for its own device UID (learnServerUid()), give gHubDevice and gVersionDevice, where they answer
// without an error: an empty one is a Notecard that gives none.
struct J {
  std::string text;
  std::string file;
  bool sync = false;
  std::string err;
  std::string name;    // a request's: "note.add", "hub.get", ...
  std::string device;  // a response's "device"
  J *body = nullptr;
};
enum CardReply { CARD_OK, CARD_ERR, CARD_SILENT, CARD_LOST, CARD_NULL };
static std::vector<CardReply> gCardReplies;  // for the next requests, in order; CARD_OK after them
static std::string gCardRefusing;  // a note whose body has this text is refused (CARD_ERR), always
// The message of each email note that the Notecard was asked to add, whether it took it or not:
// one that it refuses is asked for twice in a row (the email alert's own two tries).
static std::vector<std::string> gEmailTries;
static int gCardRequests = 0;
static int gNewRequestsToFail = 0;
static int gNewRequestsFirst = 0;  // so many requests are made before those fail
static int gParsesToFail = 0;
static int gFileAddsToFail = 0;  // the next so many JAddStringToObject() have no memory for what they add
static int gSyncAddsToFail = 0;  // the same of JAddBoolToObject()
static int gBodyAddsToFail = 0;  // the next so many JAddItemToObject() have none for the item's name
static int gNotesMisfiled = 0;   // requests the Notecard took without an error that send nothing now: no file, no sync, or no body
static std::string gHubDevice, gVersionDevice;  // what hub.get and card.version give as "device"
static int gUidLookups = 0;                      // hub.get and card.version requests
static int gLiveJ = 0;  // requests, bodies and responses that were made and not freed
static void JDelete(J *j) {
  if (j == nullptr) return;
  JDelete(j->body);
  --gLiveJ;
  delete j;
}
static J *JParse(const char *text) {
  if (gParsesToFail > 0) {
    --gParsesToFail;
    return nullptr;
  }
  ++gLiveJ;
  J *j = new J;
  j->text = text;
  return j;
}
// As note-c's (n_cjson.c): without memory for the item nothing is added, and null says so ...
static J *JAddStringToObject(J *j, const char *key, const char *value) {
  if (gFileAddsToFail > 0) {
    --gFileAddsToFail;
    return nullptr;
  }
  if (strcmp(key, "file") == 0) j->file = value;
  return j;  // note-c gives the item it added: anything but null here
}
static J *JAddBoolToObject(J *j, const char *key, bool value) {
  if (gSyncAddsToFail > 0) {
    --gSyncAddsToFail;
    return nullptr;
  }
  if (strcmp(key, "sync") == 0) j->sync = value;
  return j;
}
// ... and here the item is freed, and nothing says so: the request is then without it.
static void JAddItemToObject(J *j, const char *, J *item) {
  if (gBodyAddsToFail > 0) {
    --gBodyAddsToFail;
    JDelete(item);
    return;
  }
  j->body = item;
}
static J *JGetObjectItem(const J *j, const char *key) { return strcmp(key, "body") == 0 ? j->body : nullptr; }
static const char *JGetString(J *j, const char *key) {
  if (strcmp(key, "err") == 0) return j->err.c_str();
  if (strcmp(key, "device") == 0) return j->device.c_str();
  return "";
}
static void stampSchemaVersion(J *) {}
struct NotecardStub {
  J *newRequest(const char *name) {
    if (gNewRequestsToFail > 0 && gNewRequestsFirst > 0) {
      --gNewRequestsFirst;
    } else if (gNewRequestsToFail > 0) {
      --gNewRequestsToFail;
      return nullptr;
    }
    ++gLiveJ;
    J *req = new J;
    req->name = name;
    return req;
  }
  // The request is the Notecard's from here, whatever becomes of it.
  J *requestAndResponse(J *req) {
    if (req->file == "email.qo" && req->body != nullptr) {
      PlainJsonDocument tried;  // the harness's own memory, not the lifted code's
      if (deserializeJson(tried, req->body->text) == DeserializationError::Ok) {
        gEmailTries.push_back(tried["message"] | "");
      }
    }
    CardReply reply = CARD_OK;
    if (!gCardRefusing.empty() && req->body != nullptr && req->body->text.find(gCardRefusing) != std::string::npos) {
      reply = CARD_ERR;
    } else if (!gCardReplies.empty()) {
      reply = gCardReplies.front();
      gCardReplies.erase(gCardReplies.begin());
    }
    ++gCardRequests;
    const bool taken = reply == CARD_OK || reply == CARD_LOST;
    const std::string name = req->name;
    gCardTrace += name + " ";
    const bool lookup = name == "hub.get" || name == "card.version";
    gUidLookups += lookup;
    if (lookup) {
      // Asked, not a note: nothing is added to the Notecard.
    } else if (taken && req->file == "sms.qo" && req->sync && req->body != nullptr) {
      PlainJsonDocument note;
      if (deserializeJson(note, req->body->text) == DeserializationError::Ok) {
        gSms.push_back(note["message"] | "");
        gSmsTo.push_back(note["to"] | "");
      }
    } else if (taken && req->file == "email.qo" && req->sync && req->body != nullptr) {
      PlainJsonDocument note;  // the harness's own memory, not the lifted code's
      if (deserializeJson(note, req->body->text) == DeserializationError::Ok) {
        Email email;
        email.subject = note["subject"] | "";
        email.message = note["message"] | "";
        email.fileThen = fileText();
        email.to = note["to"] | "";
        email.id = note["id"] | "";
        email.bodyLength = req->body->text.size();
        email.idInBody = req->body->text.find("\"id\":") != std::string::npos;
        gEmails.push_back(email);
      }
    } else if (taken) {
      // A note without a file goes into the Notecard's default file, where the email route does
      // not look, and one without a sync waits for the next one. One without a body is taken here as
      // well: the worse of what the Notecard may do.
      ++gNotesMisfiled;
    }
    JDelete(req);
    if (reply == CARD_NULL) {
      return nullptr;
    }
    ++gLiveJ;
    J *rsp = new J;
    if (reply == CARD_SILENT || reply == CARD_LOST) {
      rsp->err = "timeout: no response from Notecard {io}";  // the library's words (n_i2c.c)
    } else if (reply == CARD_ERR) {
      rsp->err = "the Notecard refuses the note: over its limitation {too-big}";  // an error of its own, with no "{io}"
    } else if (name == "hub.get") {
      rsp->device = gHubDevice;
    } else if (name == "card.version") {
      rsp->device = gVersionDevice;
    }
    return rsp;
  }
  void deleteResponse(J *rsp) { JDelete(rsp); }
};
static NotecardStub notecard;

// The fields that the client list reads (sendClientDataJson()), with their types; the payload is
// shorter here than the sketch's (4096). panelSettingsFor() reads the panel's label and the
// battery's figures out of it.
struct ClientConfigSnapshot {
  char uid[48];
  char site[32];
  char payload[512];
  bool pendingDispatch;
  char configVersion[16];
  double lastAckEpoch;
  char lastAckStatus[16];
  uint8_t dispatchAttempts;
  double lastDispatchEpoch;
};
static ClientConfigSnapshot gClientConfigs[4];
static uint8_t gClientConfigCount = 0;
static ClientConfigSnapshot *findClientConfigSnapshot(const char *clientUid) {
  for (uint8_t i = 0; i < gClientConfigCount; ++i) {
    if (strcmp(gClientConfigs[i].uid, clientUid) == 0) return &gClientConfigs[i];
  }
  return nullptr;
}
// The server's settings, as far as the panel's code reads them: the time zone and the daylight saving
// setting of its clock, which panelOffsetMinutes() gives the shaded hours on. (And whether the
// server backs up to an FTP server, which the start's look at the stored files reads:
// takeUpStoresStartedAnew().)
struct ServerConfigStandIn {
  int16_t dailyTzOffsetMinutes;
  uint8_t dailyDstMode;
  char smsPrimary[20] = "";
  char smsSecondary[20] = "";
  bool ftpEnabled = true;
};
static ServerConfigStandIn gConfig = {0, localclock::STANDARD_ALL_YEAR};
struct SensorRecord {
  char clientUid[48];
  char site[32];
};
static SensorRecord gSensorRecords[8];
static uint8_t gSensorRecordCount = 0;

// What the client list's request is answered with.
struct EthernetClient {};
static int gPageStatus = 0;
static std::string gPageBody;
static void respondStatus(EthernetClient &, int status, const char *message) {
  gPageStatus = status;
  gPageBody = message;
}
static bool respondJson(EthernetClient &, const JsonDocument &doc) {
  gPageStatus = 200;
  gPageBody.clear();
  serializeJson(doc, gPageBody);
  return true;
}

static int gFirmwareNotes = 0;
static void noteClientFirmwareAndReconcile(const char *, const char *, double) { ++gFirmwareNotes; }
static double warmAcquisitionEpoch(double reported, double now) { return reported > 0.0 ? reported : now; }
static int sensorAlarms = 0;

// The file system: "/fs/..." is a folder of the PC, and a write can be made to fail.
static char gDir[512];
static int gMbedFsObject = 0;
static int *mbedFS = &gMbedFsObject;
static int gWritesToFail = 0;
static int gWrites = 0;
// The file of panel estimates (PR 348) is counted apart, so that gWrites and gWritesToFail stay
// the panel days' (and the other files'), as the cases before the estimates count them.
static const char *const kEstimatesFile = "/fs/panel_estimates.ndjson";
static int gEstimateWritesToFail = 0;
static int gEstimateWrites = 0;
static std::string hostPath(const char *path) {
  if (strncmp(path, "/fs/", 4) != 0) {
    printf("path outside /fs: %s\n", path);
    exit(2);
  }
  return std::string(gDir) + "/" + (path + 4);
}
static int gOpenFiles = 0;       // files the lifted code has open
static int gOpens = 0;           // calls of fopen() in the lifted code
static int gOpensToFail = 0;     // the next so many fail ...
static int gOpenErrno = EIO;     // ... and leave this in errno (0: fopen() does not say why, errno stays as it was)
static int gReadsToFail = 0;     // the next so many files that open give a read error ...
static long gReadFailAfter = 0;  // ... after this many bytes
static int gSeeksToFail = 0;     // the next so many files that open cannot be sought in: their size cannot be told ...
static int gSeeksThatWork = 0;   // ... after this many seeks that work ...
static int gSeekFails = -1;      // ... and then for this many seeks (-1: for all that follow)
static long gSizeLie = 0;        // the next file that opens is told to be this much longer than it is
// A file that does not behave: it is read through this, which gives so many of its bytes and
// then a read error, refuses to be sought in, or tells a size the file does not have.
struct OddFile {
  FILE *real;
  long readsLeft;  // bytes given before the read error; -1: no read error
  int seeksLeft;   // seeks that work before they fail; -1: every one does
  int seekFails;   // seeks that then fail before they work again; -1: all that follow
  long sizeLie;
  long told;       // the position last told
};
static ssize_t oddRead(void *cookie, char *buf, size_t size) {
  OddFile *f = (OddFile *)cookie;
  if (f->readsLeft == 0) {
    errno = EIO;
    return -1;
  }
  size_t want = size;
  if (f->readsLeft > 0 && (size_t)f->readsLeft < want) want = (size_t)f->readsLeft;
  const size_t got = fread(buf, 1, want, f->real);
  if (f->readsLeft > 0) f->readsLeft -= (long)got;
  f->told += (long)got;
  return (ssize_t)got;
}
static int oddSeek(void *cookie, off64_t *offset, int whence) {
  OddFile *f = (OddFile *)cookie;
  if (whence == SEEK_CUR && *offset == 0) {  // only asked where it is
    *offset = f->told;
    return 0;
  }
  if (f->seeksLeft == 0) {
    if (f->seekFails != 0) {
      if (f->seekFails > 0) --f->seekFails;
      errno = EIO;
      return -1;
    }
    f->seeksLeft = -1;  // the ones that fail are used up
  }
  if (f->seeksLeft > 0) --f->seeksLeft;
  if (fseek(f->real, (long)*offset, whence) != 0) return -1;
  f->told = ftell(f->real) + (whence == SEEK_END ? f->sizeLie : 0);
  *offset = f->told;
  return 0;
}
static int oddClose(void *cookie) {
  OddFile *f = (OddFile *)cookie;
  const int result = fclose(f->real);
  delete f;
  return result;
}
// The file of panel estimates and its .tmp (PR 348) are opened and looked at with counters and
// faults of their own, so that those above stay the panel days' (and the contacts'), as the cases
// before the estimates count them.
static bool isEstimatesPath(const char *path) {
  const size_t n = strlen(kEstimatesFile);
  return strncmp(path, kEstimatesFile, n) == 0 && (path[n] == '\0' || strcmp(path + n, ".tmp") == 0);
}
static int gEstimateOpens = 0;          // calls of fopen() for it
static int gEstimateOpensToFail = 0;    // the next so many fail ...
static int gEstimateOpenErrno = EIO;    // ... and leave this in errno
static int gEstimateReadsToFail = 0;    // the next so many of its opens give a read error ...
static long gEstimateReadFailAfter = 0; // ... after this many bytes
static int gEstimateStats = 0;          // calls of stat() for it
static int gEstimateStatErrno = -1;     // -1: it looks at the folder; otherwise it fails with this in errno
static FILE *estimatesFopen(const char *path, const char *mode) {
  ++gEstimateOpens;
  if (gEstimateOpensToFail > 0) {
    --gEstimateOpensToFail;
    errno = gEstimateOpenErrno;
    return nullptr;
  }
  FILE *real = fopen(hostPath(path).c_str(), mode);
  if (!real) return nullptr;
  ++gOpenFiles;
  if (gEstimateReadsToFail == 0) return real;
  --gEstimateReadsToFail;
  OddFile *odd = new OddFile{real, gEstimateReadFailAfter, -1, -1, 0, 0};
  cookie_io_functions_t io = {oddRead, nullptr, oddSeek, oddClose};
  FILE *fp = fopencookie(odd, "r", io);
  if (!fp) {
    printf("no stream for %s\n", path);
    exit(2);
  }
  return fp;
}
static FILE *harnessFopen(const char *path, const char *mode) {
  if (isEstimatesPath(path)) return estimatesFopen(path, mode);
  ++gOpens;
  if (gOpensToFail > 0) {
    --gOpensToFail;
    if (gOpenErrno != 0) errno = gOpenErrno;
    return nullptr;
  }
  FILE *real = fopen(hostPath(path).c_str(), mode);  // of a file that is not there: null, and ENOENT in errno
  if (!real) return nullptr;
  ++gOpenFiles;
  const bool readFails = gReadsToFail > 0;
  const bool seekFails = gSeeksToFail > 0;
  if (!readFails && !seekFails && gSizeLie == 0) return real;
  OddFile *odd = new OddFile{real, readFails ? gReadFailAfter : -1, seekFails ? gSeeksThatWork : -1, gSeekFails, gSizeLie, 0};
  if (readFails) --gReadsToFail;
  if (seekFails) --gSeeksToFail;
  gSizeLie = 0;
  cookie_io_functions_t io = {oddRead, nullptr, oddSeek, oddClose};
  FILE *fp = fopencookie(odd, "r", io);
  if (!fp) {
    printf("no stream for %s\n", path);
    exit(2);
  }
  return fp;
}
static int harnessFclose(FILE *fp) {
  --gOpenFiles;
  return fclose(fp);
}
// stat() in the lifted code, which asks it whether a file that did not open is there.
static int gStats = 0;       // calls of it
static int gStatErrno = -1;  // -1: it looks at the folder; otherwise it fails and leaves this in errno (0: errno stays as it was)
static int harnessStat(const char *path, struct stat *st) {
  if (isEstimatesPath(path)) {
    ++gEstimateStats;
    if (gEstimateStatErrno >= 0) {
      errno = gEstimateStatErrno;
      return -1;
    }
    return stat(hostPath(path).c_str(), st);
  }
  ++gStats;
  if (gStatErrno >= 0) {
    if (gStatErrno != 0) errno = gStatErrno;
    return -1;
  }
  return stat(hostPath(path).c_str(), st);
}
// The knobs above, as they are when nothing is to go wrong.
static void noFaults() {
  gOpensToFail = 0;
  gOpenErrno = EIO;
  gReadsToFail = 0;
  gReadFailAfter = 0;
  gSeeksToFail = 0;
  gSeeksThatWork = 0;
  gSeekFails = -1;
  gSizeLie = 0;
  gStatErrno = -1;
  gEstimateOpensToFail = 0;
  gEstimateOpenErrno = EIO;
  gEstimateReadsToFail = 0;
  gEstimateReadFailAfter = 0;
  gEstimateStatErrno = -1;
}
// malloc() in the lifted code: the next gMallocsToFail calls give nothing.
static int gMallocsToFail = 0;
static int gMallocs = 0;
static void *harnessMalloc(size_t size) {
  ++gMallocs;
  if (gMallocsToFail > 0) {
    --gMallocsToFail;
    return nullptr;
  }
  return malloc(size);
}
// As the sketch's, which opens the file to see whether it is there: false as well for a file that
// is there and does not open (gExistsToFail: the next so many calls).
static int gExistsToFail = 0;
static int gExistsAsked = 0;
static bool posix_file_exists(const char *path) {
  ++gExistsAsked;
  if (gExistsToFail > 0) {
    --gExistsToFail;
    return false;
  }
  struct stat st;
  return stat(hostPath(path).c_str(), &st) == 0;
}
static void posix_log_error(const char *op, const char *path) { gSerial += std::string("posix error ") + op + " " + path + "\n"; }
// As the sketch's: to a .tmp, which then takes the file's place.
static bool posix_write_file(const char *path, const char *data, size_t len) {
  const bool estimates = strcmp(path, kEstimatesFile) == 0;
  int &writes = estimates ? gEstimateWrites : gWrites;
  int &toFail = estimates ? gEstimateWritesToFail : gWritesToFail;
  ++writes;
  if (toFail > 0) {
    --toFail;
    return false;
  }
  const std::string target = hostPath(path);
  const std::string tmp = target + ".tmp";
  FILE *fp = fopen(tmp.c_str(), "wb");
  if (!fp) return false;
  const bool ok = fwrite(data, 1, len, fp) == len;
  fclose(fp);
  return ok && rename(tmp.c_str(), target.c_str()) == 0;
}
// As the sketch's for a file that is not too long to be read back: the clients' metadata here.
static bool storeFits(uint8_t, size_t) { return true; }
// What loop() knows of the server and its Notecard.
static bool gPaused = false;
static bool gNotecardAvailable = true;
// The contacts file: "" for none at all.
static const char *const kContactsFile = "/fs/contacts_config.json";
static void setContacts(const char *json) {
  const std::string path = hostPath(kContactsFile);
  if (json[0] == '\0') {
    remove(path.c_str());
    return;
  }
  FILE *fp = fopen(path.c_str(), "wb");
  if (!fp || fwrite(json, 1, strlen(json), fp) != strlen(json) || fclose(fp) != 0) {
    printf("cannot write %s\n", path.c_str());
    exit(2);
  }
}
// remove() and rename() of the Common library's file helpers (below): on the harness's folder, as
// fopen() and stat() are. gRenamesToFail: the next so many renames fail, with gRenameErrno.
static int gRenames = 0;
static int gRenamesToFail = 0;
static int gRenameErrno = EIO;
static int gRemoves = 0;
static int harnessRemove(const char *path) {
  ++gRemoves;
  return remove(hostPath(path).c_str());
}
static int harnessRename(const char *from, const char *to) {
  ++gRenames;
  if (gRenamesToFail > 0) {
    --gRenamesToFail;
    errno = gRenameErrno;
    return -1;
  }
  return rename(hostPath(from).c_str(), hostPath(to).c_str());
}
// The outdoor temperature's store (NwsTemperature.h, tests/host/nws_temp): a client's entry that
// findOrCreateClientMetadata() gives to another client takes the first one's samples with it.
struct NwsTempStore {
  std::vector<std::string> forgotten;
};
static NwsTempStore gNwsTemp;
static bool gNwsTempDirty = false;
static bool nwsForgetClient(NwsTempStore &store, const char *uid) {
  store.forgotten.push_back(uid);
  return false;  // none of the harness's clients has samples
}
// Set by loadClientMetadataCache() when the table was read whole; the store reads it to drop the
// samples of clients that the table does not list, which the harness does not do.
static bool gClientMetadataLoaded = false;
#define fopen harnessFopen
#define fclose harnessFclose
#define malloc harnessMalloc
#define stat(path, st) harnessStat(path, st)
// The Common library's file helpers, as the sketch has them since PRs 339 and 344 (on master):
// tankalarm_posix_fopen_stored(), which looks at the folder before it opens a stored file,
// tankalarm_posix_read_saved() and tankalarm_stored_may_save(), which moves a file that was not
// read aside. They run on the stand-ins above. Their remove() and rename() end with them: the
// lifted code calls remove() of JSON documents. Included without ARDUINO_OPTA, which would bring
// in mbed's headers: only their POSIX part is wanted.
#pragma push_macro("ARDUINO_OPTA")
#undef ARDUINO_OPTA
#define TANKALARM_POSIX_FILE_IO_AVAILABLE
#define remove(path) harnessRemove(path)
#define rename(from, to) harnessRename(from, to)
#include "TankAlarm_Platform.h"
#include "TankAlarm_StoredFile.h"
#undef remove
#undef rename
#pragma pop_macro("ARDUINO_OPTA")
#define POSIX_FILE_IO_AVAILABLE
// handleDaily() asks the sketch's own header which part of a daily report is its first (#328).
#include "../../../TankAlarm-112025-Server-BluesOpta/TankAlarm_DailyParts.h"
// The daily email's lines say what time they stand for in the words of the client's power alerts.
#include "../../../TankAlarm-112025-Server-BluesOpta/TankAlarm_ClientPower.h"
// What the server asked its clients for: "<client>: <request>" for each. (The sketch's own function runs
// in tests/host/charger_log.)
static std::vector<std::string> gRequests;
static bool gRequestRefused = false;
static bool sendTelemetryRequestCommand(const char *clientUid, const char *request) {
  if (gRequestRefused) return false;
  gRequests.push_back(std::string(clientUid) + ": " + request);
  return true;
}
using std::max;
// The Opta's long is 32 bits: the lifted code's clock arithmetic is the Opta's only when its
// longs are 32 bits here as well. (The lifted code includes nothing.)
#define long int

#include "lifted.inc"

#undef long
#undef fopen
#undef fclose
#undef malloc
#undef stat

// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------
static const char *const kDaysFile = "/fs/panel_days.ndjson";
static const uint32_t kDay0 = 1796371200UL;  // a daily report, UTC seconds
static const uint32_t kDaySec = 86400UL;

static std::string fileText() {
  FILE *fp = fopen(hostPath(kDaysFile).c_str(), "rb");
  if (!fp) return "(no file)";
  std::string text;
  char buf[512];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) text.append(buf, n);
  fclose(fp);
  return text;
}
// Any file of the harness's folder, by its path on the server ("(no file)" when it is not there).
static std::string hostText(const std::string &path) {
  FILE *fp = fopen(hostPath(path.c_str()).c_str(), "rb");
  if (!fp) return "(no file)";
  std::string text;
  char buf[512];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) text.append(buf, n);
  fclose(fp);
  return text;
}
static void writeFileText(const std::string &text) {
  FILE *fp = fopen(hostPath(kDaysFile).c_str(), "wb");
  fwrite(text.data(), 1, text.size(), fp);
  fclose(fp);
}
static int linesIn(const std::string &text) {
  int n = 0;
  for (char c : text) n += c == '\n';
  return n;
}

// What a start knows of the stored files (kServerStores): no load has run, and no move aside has
// failed since.
static void storesAtStart() {
  for (uint8_t i = 0; i < STORE_COUNT; ++i) {
    gStored[i] = TANKALARM_STORED_NONE;
    gStoreMoveFailed[i] = false;
  }
  gStoresStartedAnew = 0;  // (the marks for the backup, which are kept in memory alone)
}

// The mark that a store's file was moved aside and started anew in this run (storeMaySave()): an
// automatic FTP backup does not send such a file over the FTP server's copy (tests/host/ftp_transfer).
static uint16_t startedAnew(uint8_t store) {
  return (uint16_t)(1u << store);
}

// What a start knows of the panel estimates (PR 348): nothing taken up, nothing to write, no client
// removed while their file waits.
static void estimatesAtStart() {
  gPanelEstimatesGoneCount = 0;
  memset(gPanelEstimatesGone, 0, sizeof(gPanelEstimatesGone));
  gPanelEstimatesDirty = false;
  gPanelEstimatesFailed = false;
  gPanelEstimatesSaveSoon = false;
  gPanelEstimatesTaken = false;
  gPanelEstimatesRestored = false;
  gPanelEstimatesLoadTries = 0;
  gPanelEstimatesLoadMillis = 0;
  gPanelEstimatesTryMillis = 0;
  gPanelEstimatesFileT = 0;
  gPanelEstimateInputsRefused = false;
  gPanelEstimateInputsRefusedMillis = 0;
}
// The file of estimates and those beside it, gone.
static void removeEstimatesFiles() {
  for (const char *end : {"", ".tmp", ".unread", ".bad"}) {
    remove((hostPath(kEstimatesFile) + end).c_str());
  }
}

// What came of the solar chargers' logs is in RAM only.
static void chargerLogsAtStart() {
  for (ChargerLog *&log : gChargerLogs) {
    delete log;
    log = nullptr;
  }
}

// The server as it is after a start with empty flash.
static void freshServer() {
  chargerLogsAtStart();
  gRequests.clear();
  gRequestRefused = false;
  removeEstimatesFiles();
  estimatesAtStart();
  remove(hostPath(kDaysFile).c_str());
  remove((hostPath(kDaysFile) + ".tmp").c_str());
  memset(gClientMetadata, 0, sizeof(gClientMetadata));
  gClientMetadataCount = 0;
  gClientMetadataDirty = false;
  memset(gPanelClients, 0, sizeof(gPanelClients));
  gPanelClientCount = 0;
  memset((void *)&gPanelWaiting, 0, sizeof(gPanelWaiting));  // nothing waits: as the sketch starts
  memset((void *)&gPanelReportsTaken, 0, sizeof(gPanelReportsTaken));  // no report taken yet
  memset((void *)&gChargerReportsTaken, 0, sizeof(gChargerReportsTaken));
  memset(&gChargerAlarmsUndated, 0, sizeof(gChargerAlarmsUndated));
  memset((void *)&gChargerAlarmsTaken, 0, sizeof(gChargerAlarmsTaken));
  gPanelDaysTaken = false;
  gPanelDaysLoadTries = 0;
  gPanelDaysLoadMillis = 0;
  gPanelDaysLackUntil = 0;
  gPanelDaysDirty = false;
  gPanelDaysTryMillis = 0;
  gClientConfigCount = 0;
  gSensorRecordCount = 0;
  gSms.clear();
  gSmsRefused = false;
  gSmsSketch = false;
  gSmsTries = 0;
  gSmsTo.clear();
  gEmails.clear();
  gLog.clear();
  gSerial.clear();
  setContacts(kContactsOne);
  gContactsCache.clear();
  gContactsCacheValid = false;
  stringsWork();
  gPaused = false;
  gNotecardAvailable = true;
  gCardReplies.clear();
  gCardRefusing.clear();
  gEmailTries.clear();
  gCardRequests = 0;
  strcpy(gServerUid, kServerUid);
  gHubDevice = kServerUid;
  gVersionDevice = kServerUid;
  gUidLookups = 0;
  gCardTrace.clear();
  gNewRequestsToFail = gNewRequestsFirst = 0;
  gParsesToFail = 0;
  gFileAddsToFail = 0;
  gSyncAddsToFail = 0;
  gBodyAddsToFail = 0;
  gNotesMisfiled = 0;
  gExistsToFail = 0;
  gExistsAsked = 0;
  gTransmissions.clear();
  gPanelAlertRefused = false;
  gPanelAlertRefusedMillis = 0;
  gPanelAlertFirst = 0;
  gPanelAlertFirstKind = 0;
  gWritesToFail = 0;
  gWrites = 0;
  gEstimateWritesToFail = 0;
  gEstimateWrites = 0;
  gMallocsToFail = 0;
  gMallocs = 0;
  noFaults();
  gOpens = 0;
  gStats = 0;
  gEstimateOpens = 0;
  gEstimateStats = 0;
  sensorAlarms = 0;
  gFirmwareNotes = 0;
  mbedFS = &gMbedFsObject;
  heapLeft(-1);
  heapRefusesSizes(0, 0);
  gConfig = {0, localclock::STANDARD_ALL_YEAR};
  storesAtStart();
  gRenames = 0;
  gRenamesToFail = 0;
  gRenameErrno = EIO;
  gRemoves = 0;
  remove((hostPath(kDaysFile) + ".unread").c_str());
  remove((hostPath(kDaysFile) + ".bad").c_str());
  loadPanelDays();  // setup(): there is no file, and so nothing to take up
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 0 && gSerial.empty());
}
// The server loses what RAM held: the files stay. The metadata cache, which is not part of this
// harness, is stood in for by the ids it would hold. The table of panels takes nothing from it.
static void loseRam(const std::vector<std::string> &cachedClients) {
  estimatesAtStart();
  chargerLogsAtStart();
  memset(gClientMetadata, 0, sizeof(gClientMetadata));
  gClientMetadataCount = 0;
  memset(gPanelClients, 0, sizeof(gPanelClients));
  gPanelClientCount = 0;
  memset((void *)&gPanelWaiting, 0, sizeof(gPanelWaiting));  // nothing waits: as the sketch starts
  memset((void *)&gPanelReportsTaken, 0, sizeof(gPanelReportsTaken));  // no report taken yet
  memset((void *)&gChargerReportsTaken, 0, sizeof(gChargerReportsTaken));
  memset(&gChargerAlarmsUndated, 0, sizeof(gChargerAlarmsUndated));
  memset((void *)&gChargerAlarmsTaken, 0, sizeof(gChargerAlarmsTaken));
  gPanelDaysTaken = false;
  gPanelDaysLoadTries = 0;
  gPanelDaysLoadMillis = 0;
  gPanelDaysLackUntil = 0;
  gPanelDaysDirty = false;
  gPanelDaysTryMillis = 0;
  gPanelAlertRefused = false;
  gPanelAlertRefusedMillis = 0;
  gPanelAlertFirst = 0;
  gPanelAlertFirstKind = 0;
  gNotecardAvailable = true;
  gMillis = 1000;  // millis() starts over with the server
  gClientMetadataDirty = false;
  for (const std::string &uid : cachedClients) {
    CHECK(findOrCreateClientMetadata(uid.c_str()) != nullptr);
  }
  gClientMetadataDirty = false;
  noFaults();
  storesAtStart();
  gRenamesToFail = 0;
  gSerial.clear();
}
// A restart: RAM is lost, and setup() takes up the file of panel days.
static void restartServer(const std::vector<std::string> &cachedClients) {
  loseRam(cachedClients);
  loadPanelDays();
  CHECK(gOpenFiles == 0);
}

static void alarmNote(const char *json, double epoch) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) {
    printf("bad test JSON: %s\n", json);
    exit(2);
  }
  handleAlarm(doc, epoch);
}
// A daily report handled (handleDaily()), and nothing after it: the server as it is when
// processNotefile()'s handler has returned, before the note is deleted and loop() goes on.
static void dailyHandled(const char *json, double epoch) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) {
    printf("bad test JSON: %s\n", json);
    exit(2);
  }
  handleDaily(doc, epoch);
}
// A daily report as the server takes it: handled, deleted from the Notecard (processNotefile(),
// which is not part of this harness and asks nothing of what is here), and then loop()'s panel
// passes, which send an alert email that the report owes.
static void dailyNote(const char *json, double epoch) {
  dailyHandled(json, epoch);
  loopPanels();
}
// A daily report of `uid` for the day that ends at `end`, as the client writes it.
static std::string dailyJson(const char *uid, const char *site, uint32_t end, unsigned sunMin, unsigned seenMin = 1440,
                             const char *more = "") {
  char json[512];
  snprintf(json, sizeof(json),
           "{\"c\":\"%s\",\"s\":\"%s\",\"t\":%lu,\"p\":0,\"v\":12.9,\"vs\":\"mppt\","
           "\"solar\":{\"bv\":12.9,\"av\":0.3,\"panel\":{\"seen\":%u,\"sun\":%u,\"vMax\":19.2,\"wMax\":54.9%s}},"
           "\"sensors\":[],\"m\":false}",
           uid, site, (unsigned long)end, seenMin, sunMin, more);
  return json;
}
// That report, as the server takes it (dailyNote()).
static void dailyReport(const char *uid, const char *site, uint32_t end, unsigned sunMin, unsigned seenMin = 1440,
                        const char *more = "") {
  gNow = (double)end + 40.0;
  dailyNote(dailyJson(uid, site, end, sunMin, seenMin, more).c_str(), (double)end + 30.0);
}
// That report handled, and no more (dailyHandled()).
static void reportHandled(const char *uid, const char *site, uint32_t end, unsigned sunMin) {
  gNow = (double)end + 40.0;
  dailyHandled(dailyJson(uid, site, end, sunMin).c_str(), (double)end + 30.0);
}
// What the client list's pass over its clients adds to the entry of the client `uid`: its
// panel's badge, or nothing.
static std::string pageJson(const char *uid) {
  JsonDocument doc;
  JsonArray clients = doc.to<JsonArray>();
  clients.add<JsonObject>()["c"] = uid;
  addPanelsToClientList(doc, clients);
  JsonObject entry = clients[0];
  entry.remove("c");
  std::string text;
  serializeJson(entry, text);
  return text;
}
// The client list after the sketch's loop over the clients that have a configuration and no
// sensor record, and after its pass that adds the panels' badges. `listed` are the ids the
// sensor records put in the list before the loop.
static std::string configOnlyJson(const char *filter = "", const std::vector<std::string> &listed = {}) {
  JsonDocument doc;
  JsonArray clients = doc.to<JsonArray>();
  for (const std::string &uid : listed) {
    clients.add<JsonObject>()["c"] = uid;
  }
  pageConfigOnlyClients(clients, String(filter));
  addPanelsToClientList(doc, clients);
  std::string text;
  serializeJson(doc, text);
  return text;
}
// The client list as sendClientDataJson() ends it, and the answer it gives: `listed` as above,
// the sketch's loop over the clients with a configuration and no sensor record, and then the
// function's own end (the check that the list is whole, the panels' badges, the answer).
// `heapAtEnd`: the allocations that still work once the end begins (-1: all of them).
// `brokenBefore`: the document ran out of memory before the end, while the list was built.
static void clientList(bool summaryOnly, const std::vector<std::string> &listed = {}, long heapAtEnd = -1,
                       bool brokenBefore = false, const char *filter = "") {
  JsonDocument doc;
  doc["srv"]["n"] = "Server";
  JsonArray clients = doc["cs"].to<JsonArray>();
  for (const std::string &uid : listed) {
    JsonObject entry = clients.add<JsonObject>();
    entry["c"] = uid;
    entry["tc"] = 1;
  }
  pageConfigOnlyClients(clients, String(filter));
  if (brokenBefore) {
    heapLeft(0);
    doc["lost"] = std::string(2000, 'x');
    heapLeft(-1);
  }
  gPageStatus = 0;
  gPageBody.clear();
  EthernetClient client;
  heapLeft(heapAtEnd);
  pageTail(client, doc, clients, String(filter), summaryOnly);
  heapLeft(-1);
}
// The end of a line of the daily email about the panel of `uid`: the time that it stands for, on the
// server's clock.
static std::string asOf(const char *uid) {
  const uint32_t said = panelday::statusAt(findPanelClient(uid)->panel);
  if (said == 0) return " (as of an unknown time)";
  const int offset = localOffsetMinutes(said);
  const long local = (long)said + offset * 60L;
  const time_t at = (time_t)local;
  char date[16], text[48];
  strftime(date, sizeof(date), "%b", gmtime(&at));
  const long minute = local % 86400L / 60L;
  snprintf(text, sizeof(text), " (as of %ld:%02ld %s%s on %s %d)", (minute / 60 + 11) % 12 + 1, minute % 60,
           minute < 720 ? "AM" : "PM", offset == 0 ? " UTC" : "", date, gmtime(&at)->tm_mday);
  return text;
}
// The panels' lines in the daily email, without the times that they end with: each has its own
// (testEmailLinesSayWhen() has them in full).
static std::string emailLines(double now) {
  JsonDocument doc;
  addPanelsToDailyEmail(doc, now);
  for (JsonObject line : doc["panels"].as<JsonArray>()) {
    const std::string text = line["text"] | "", end = asOf(line["client"] | "");
    const bool ends = text.size() > end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
    CHECK(ends);
    if (ends) line["text"] = text.substr(0, text.size() - end.size());
  }
  std::string text;
  serializeJson(doc, text);
  return text;
}
static bool logHas(const char *needle, const char *level) {
  for (const LogLine &l : gLog) {
    if (l.message.find(needle) != std::string::npos && l.level == level && l.source == "panel") return true;
  }
  return false;
}
// The same for the lines of master's stored-file code (storeNoteLoad(), storeMaySave()).
static bool storeLogHas(const char *needle, const char *level) {
  for (const LogLine &l : gLog) {
    if (l.message.find(needle) != std::string::npos && l.level == level && l.source == "storage") return true;
  }
  return false;
}
// Whether the next pass of the owed emails begins with the email of the kind `kind` (as in
// kPanelAlertOwed[]: 0 for dropping out) of the client in the place `client` of the table.
static bool turnAt(uint8_t client, uint8_t kind) { return gPanelAlertFirst == client && gPanelAlertFirstKind == kind; }
static const panelday::ClientPanel &panelOf(const char *uid) {
  static panelday::ClientPanel none;
  const PanelClient *held = findPanelClient(uid);
  return held ? held->panel : none;
}
// The hash of a report that the tests give notePanelDay() when they call it themselves, where
// handleDaily() gives the hash of the report's body: none of their reports reaches the server twice.
static const uint32_t kDirectReport = 0;
// And whether the day ends at its report's own time, which the tests' days do: they keep their
// profiles (testNoProfileAtTheNotesTime()).
static const bool kOwnTime = true;
// The day that a report of dailyReport() carries, as the server keeps it.
static panelday::DayMark dayMark(uint32_t end, unsigned sunMin, unsigned seenMin = 1440) {
  panelday::DayMark mark;
  memset(&mark, 0, sizeof(mark));  // no profile
  mark.end = end;
  mark.seenMin = (uint16_t)seenMin;
  mark.sunMin = (uint16_t)sunMin;
  mark.maxVTenths = 192;
  mark.bestWTenths = 549;
  return mark;
}

static const char *const kSilas = "dev:860000000000001";
static const char *const kDarkNote =
    "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\",\"h\":26,"
    "\"avMax\":0.3,\"bv\":12.64,\"av\":0.21,\"ic\":0,\"se\":true}";
static const char *const kOkNote =
    "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796389200,\"alert\":\"panel_ok\",\"h\":31,"
    "\"bv\":12.91,\"av\":18.42,\"ic\":1.8,\"se\":true}";

// ---------------------------------------------------------------------------------------------
// The panel's alarm
// ---------------------------------------------------------------------------------------------
static void testDarkAlarm() {
  freshServer();
  gNow = 1796371290.0;
  alarmNote(kDarkNote, 1796371260.0);
  // One text and one email, in words.
  CHECK(gSms.size() == 1 && gEmails.size() == 1);
  CHECK_TEXT(gSms.empty() ? "" : gSms[0],
             "Silas: no sun on the solar panel for 26 h: it read 0.3V at most (battery 12.6V). Check its fuse, "
             "breaker and cable.");
  CHECK(!gSms.empty() && gSms[0].size() < 160);
  CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].subject, "TankAlarm Alert");
  CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].message, gSms.empty() ? "?" : gSms[0]);
  // As for every system alarm.
  const ClientMetadata *meta = findClientMetadata(kSilas);
  CHECK(meta != nullptr);
  if (!meta) return;
  CHECK_TEXT(meta->lastSystemAlarmType, "solar");
  CHECK(meta->lastSystemAlarmEpoch == 1796371260.0);
  // ... but for the limit of its text, which is its own (round 9).
  CHECK(meta->lastPanelSmsEpoch == 1796371290.0);
  CHECK(meta->lastSystemSmsEpoch == 0.0);
  CHECK(sensorAlarms == 0);
  // What it says is kept, at the alarm's own time, and in the file at once.
  CHECK(panelOf(kSilas).darkHours == 26 && panelOf(kSilas).saidAt == 1796371200UL);
  CHECK(panelOf(kSilas).status() == panelday::STATUS_NO_SUN);
  CHECK(!gPanelDaysDirty);
  CHECK_TEXT(fileText(),
             "{\"c\":\"dev:860000000000001\",\"pd\":[2,0,26,1796371200,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]}\n");
  CHECK(logHas("Solar panel of dev:860000000000001: no steady sun for 26 h (it read 0.3 V at most)", "warn"));
  CHECK_TEXT(pageJson(kSilas), "{\"pan\":{\"st\":\"noSun\",\"at\":1796371200,\"h\":26}}");
  CHECK_TEXT(emailLines(1796371290.0),
             "{\"panels\":[{\"client\":\"dev:860000000000001\",\"text\":\"no steady sun on the solar panel for 26 h\"}]}");

  // The same note again, a minute later (Notehub delivered it twice): no second text, the same
  // state, and no second write.
  const int writes = gWrites;
  gNow += 60.0;
  alarmNote(kDarkNote, 1796371260.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1);
  CHECK(gSerial.find("Solar panel alarm text and email not sent: no newer than one before it") != std::string::npos);
  CHECK(gSerial.find("System alarm SMS suppressed by rate limit") == std::string::npos);
  CHECK(meta->lastPanelSmsEpoch == 1796371290.0 && meta->lastPanelSmsDark);
  CHECK(meta->lastPanelAlarmAt == 1796371200UL && meta->lastPanelAlarmDark);
  CHECK(panelOf(kSilas).darkHours == 26 && panelOf(kSilas).saidAt == 1796371200UL);
  // (say() takes a statement of the same time again, so the file is written again: once more.)
  CHECK(gWrites == writes + 1);

  // The repeat a day later: a text again, with the day's own figures.
  gNow = 1796371290.0 + 86400.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796457600,\"alert\":\"panel_dark\","
            "\"h\":50,\"avMax\":10.4,\"bv\":12.21,\"av\":0.2,\"ic\":0,\"se\":true}",
            1796457660.0);
  CHECK(gSms.size() == 2);
  CHECK_TEXT(gSms.back(),
             "Silas: no sun on the solar panel for 50 h: it read 10.4V at most (battery 12.2V). Check the panel and "
             "its connections.");
  CHECK(panelOf(kSilas).darkHours == 50 && panelOf(kSilas).saidAt == 1796457600UL);

  // The sun is back.
  gNow = 1796389290.0 + 86400.0 * 2;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796562000,\"alert\":\"panel_ok\","
            "\"h\":79,\"bv\":12.91,\"av\":18.42,\"ic\":1.8,\"se\":true}",
            1796562060.0);
  CHECK(gSms.size() == 3);
  CHECK_TEXT(gSms.back(), "Silas: sun on the solar panel again after 79 h (panel 18.4V, battery 12.9V).");
  CHECK(panelOf(kSilas).darkHours == 0 && panelOf(kSilas).saidAt == 1796562000UL);
  CHECK(panelOf(kSilas).status() == panelday::STATUS_NONE);
  CHECK(logHas("Solar panel of dev:860000000000001: sun again after 79 h", "info"));
  CHECK_TEXT(fileText(), "{\"c\":\"dev:860000000000001\",\"pd\":[2,0,0,1796562000,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]}\n");
  CHECK_TEXT(pageJson(kSilas), "{\"pan\":{\"st\":\"none\",\"at\":1796562000}}");
  CHECK_TEXT(emailLines(gNow), "null");
}

// ---------------------------------------------------------------------------------------------
// What was forecast for the site, in the alarm's text (issue 360: the text named snow on a cloudy
// day with none about)
// ---------------------------------------------------------------------------------------------
// The text of an alarm of 2026-12-04 08:00 UTC, on a server with the record `weather` for the site.
// The daily reports came at that hour too, the last of them on that day. Of each day the client's
// polls covered as many hours as `covered` has for it. The sun was last steady at 06:00 UTC of the
// second one, and with `burst` there were some minutes of it at 20:00 UTC in the last.
static std::string darkText(const char *weather, float longitude, const char *note = kDarkNote,
                            double noteEpoch = 1796371260.0, const std::vector<unsigned> &covered = {24, 24, 24},
                            bool burst = false) {
  freshServer();
  for (size_t day = 0; day < covered.size(); ++day) {
    const unsigned sunMin = day == 1 ? 30 : (burst && day + 1 == covered.size() ? 6 : 0);
    std::string profile(48, '.');
    if (sunMin > 0) {
      profile[day == 1 ? 12 : 40] = '9';
    }
    dailyReport(kSilas, "Silas", 1796371200UL - 86400UL * (uint32_t)(covered.size() - 1 - day), sunMin,
                covered[day] * 60, (",\"pk\":0,\"wh\":0,\"prof\":\"" + profile + "\"").c_str());
  }
  CHECK(gSms.empty() && gEmails.empty());
  gNow = 1796371290.0;
  ClientMetadata *meta = findOrCreateClientMetadata(kSilas);
  CHECK(meta != nullptr);
  if (!meta) return "";
  strlcpy(meta->weather, weather, sizeof(meta->weather));
  meta->longitude = longitude;
  alarmNote(note, noteEpoch);
  CHECK(gSms.size() == 1 && gEmails.size() == 1);
  if (gSms.size() != 1 || gEmails.size() != 1) return "";
  CHECK_TEXT(gEmails[0].message, gSms[0]);  // the email says the same
  CHECK_TEXT(meta->weather, weather);
  return gSms[0];
}

static void testAlarmWeather() {
  // The alarm of 2026-12-04 08:00 UTC, 2 in the morning in Tulsa, tells of the 26 hours before it:
  // from the start of the period 83161, 06:00 UTC on the 3rd.
  const std::string dark = "Silas: no sun on the solar panel for 26 h: it read 0.3V at most (battery 12.6V).";
  const float tulsa = -95.99f;
  CHECK_TEXT(darkText("83161:.0.T.T.0.0", tulsa),
             dark + " Forecast there: mostly cloudy, no snow. Check its fuse, breaker and cable.");
  CHECK_TEXT(darkText("83161:.0ATAT.0.0", tulsa),
             dark + " 2 in of snow was forecast there for Dec 3: check for snow first.");
  // Snow of the alarm's own six hours is not why there was no sun the day before: it is told as it
  // was forecast, and where to look is what the panel's input read.
  CHECK_TEXT(darkText("83161:.0.T.T.0A0", tulsa),
             dark + " 1 in of snow was forecast for Dec 4. Check its fuse, breaker and cable.");
  // Snow from before the last sun is not why there has been none since.
  CHECK_TEXT(darkText("83157:.0KT.T.0.0.T.T.0.0", tulsa),
             dark + " Forecast there: mostly cloudy, no snow. Check its fuse, breaker and cable.");
  // No forecast, or none for the alarm's time: nothing of the weather.
  CHECK_TEXT(darkText("", tulsa), dark + " Check its fuse, breaker and cable.");
  CHECK_TEXT(darkText("83100:.0.T.T.0.0", tulsa), dark + " Check its fuse, breaker and cable.");
  CHECK_TEXT(darkText("83161:.0-----.0.0", tulsa), dark + " Check its fuse, breaker and cable.");

  // The daily reports tell how much of each day the client's polls covered. Where that was 10, 8 and 6
  // hours of the last three, the 26 hours of the alarm reach back to the sun of the day before those:
  // that there was no snow is said only of all of that time (from the period 83153 on), and of its
  // snow the text says nothing. A few minutes of sun in the last night change nothing of that.
  const std::vector<unsigned> missed = {24, 24, 10, 8, 6};
  for (bool burst : {false, true}) {
    CHECK_TEXT(darkText("83153:.0.T.T.0.0.T.T.0.0.T.T.0.0", tulsa, kDarkNote, 1796371260.0, missed, burst),
               dark + " Forecast there: mostly cloudy, no snow. Check its fuse, breaker and cable.");
    for (const char *weather : {"83153:.0.TKT.0.0.T.T.0.0.T.T.0.0", "83154:.T.T.0.0.T.T.0.0.T.T.0.0"}) {
      CHECK_TEXT(darkText(weather, tulsa, kDarkNote, 1796371260.0, missed, burst),
                 dark + " Check its fuse, breaker and cable.");
    }
  }
  // Where the reports do not reach back that far, that there was none is not said at all.
  for (const std::vector<unsigned> &covered : {std::vector<unsigned>{}, {24}, {24, 24}, {24, 10, 8, 6}}) {
    CHECK_TEXT(darkText("83153:.0.T.T.0.0.T.T.0.0.T.T.0.0", tulsa, kDarkNote, 1796371260.0, covered),
               dark + " Check its fuse, breaker and cable.");
    CHECK_TEXT(darkText("83161:.0ATAT.0.0", tulsa, kDarkNote, 1796371260.0, covered),
               dark + " 2 in of snow was forecast there for Dec 3: check for snow first.");
  }

  // Nor while the server has yet to read the file with the client's days, after a restart.
  darkText("83161:.0.T.T.0.0", tulsa);
  loseRam({kSilas});
  strlcpy(findClientMetadata(kSilas)->weather, "83161:.0.T.T.0.0", sizeof(gClientMetadata[0].weather));
  gSms.clear();
  alarmNote(kDarkNote, 1796371260.0);
  CHECK(findPanelClient(kSilas) == nullptr);
  CHECK_TEXT(gSms.empty() ? "" : gSms.back(), dark + " Check its fuse, breaker and cable.");

  // A build that asks for no weather speaks of none, also with what one that did has left in the file.
  gWeatherEnabled = false;
  for (const char *weather : {"83161:.0.T.T.0.0", "83161:.0ATAT.0.0"}) {
    CHECK_TEXT(darkText(weather, tulsa), dark + " Check its fuse, breaker and cable.");
  }
  gWeatherEnabled = true;

  // A note without a time of its own goes by when it reached Notehub; one that has none at all has
  // no days to look up.
  const char *const kNoTime =
      "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"alert\":\"panel_dark\",\"h\":26,"
      "\"avMax\":0.3,\"bv\":12.64,\"av\":0.21,\"ic\":0,\"se\":true}";
  CHECK_TEXT(darkText("83161:.0.T.T.0.0", tulsa, kNoTime),
             dark + " Forecast there: mostly cloudy, no snow. Check its fuse, breaker and cable.");
  CHECK_TEXT(darkText("83161:.0.T.T.0.0", tulsa, kNoTime, 0.0), dark + " Check its fuse, breaker and cable.");

  // The repeat a day later speaks of its own 50 hours: of the snow of the first of them too.
  const auto repeatText = [tulsa](const char *weather) -> std::string {
    freshServer();
    gNow = 1796371290.0 + 86400.0;
    ClientMetadata *meta = findOrCreateClientMetadata(kSilas);
    CHECK(meta != nullptr);
    if (!meta) return "";
    strlcpy(meta->weather, weather, sizeof(meta->weather));
    meta->longitude = tulsa;
    alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796457600,"
              "\"alert\":\"panel_dark\",\"h\":50,\"avMax\":10.4,\"bv\":12.21,\"av\":0.2,\"ic\":0,\"se\":true}",
              1796457660.0);
    return gSms.empty() ? "" : gSms.back();
  };
  const std::string repeat = "Silas: no sun on the solar panel for 50 h: it read 10.4V at most (battery 12.2V).";
  CHECK_TEXT(repeatText("83161:.0AT.T.0.0.G.G.0.0"),
             repeat + " 1 in of snow was forecast there for Dec 3: check for snow first.");
  // Its sun was at 06:00 UTC on the 3rd. Snow of a period that began less than a day after that can
  // be why it was lost. Snow that began a day after it, or later, came to a panel that had been
  // without sun for a day: it is told as it was forecast, and where to look is what the panel's
  // input read. So is snow of the repeat's own six hours.
  CHECK_TEXT(repeatText("83161:.0.T.TA0.0.G.G.0.0"),
             repeat + " 1 in of snow was forecast there for Dec 3: check for snow first.");
  CHECK_TEXT(repeatText("83161:.0.T.T.0A0.G.G.0.0"),
             repeat + " 1 in of snow was forecast for Dec 4. Check the panel and its connections.");
  CHECK_TEXT(repeatText("83161:.0.T.T.0.0.G.G.0A0"),
             repeat + " 1 in of snow was forecast for Dec 5. Check the panel and its connections.");
  CHECK_TEXT(repeatText("83161:.0.T.TA0A0.G.G.0A0"),
             repeat + " 3 in of snow was forecast there for Dec 3 to 5: check for snow first.");

  // An alarm that tells of sun in bursts: snow does not come and go by the minute, so it is told as
  // it was forecast, that of the first day as that of the alarm's own six hours, and where to look
  // stays what the bursts say. Of a forecast without snow, and without a forecast, the text is the
  // one that there was before.
  const char *const kBurstNote =
      "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\","
      "\"h\":26,\"avMax\":18.5,\"sunM\":12,\"bv\":12.64,\"av\":0.21,\"ic\":0,\"se\":true}";
  const std::string bursts = "Silas: no steady sun on the solar panel for 26 h, only 12 min in bursts (battery 12.6V).";
  CHECK_TEXT(darkText("83161:.0ATAT.0.0", tulsa, kBurstNote),
             bursts + " 2 in of snow was forecast for Dec 3. Look for a loose connection.");
  CHECK_TEXT(darkText("83161:.0.T.T.0A0", tulsa, kBurstNote),
             bursts + " 1 in of snow was forecast for Dec 4. Look for a loose connection.");
  // Of two days: with how much in the 159 characters that there are, and without where it takes one more.
  CHECK_TEXT(darkText("83161:.0AT.T.0A0", tulsa, kBurstNote),
             bursts + " 2 in of snow was forecast for Dec 3 to 4. Look for a loose connection.");
  CHECK_TEXT(darkText("83161:.0zT.T.0z0", tulsa, kBurstNote),
             bursts + " Snow was forecast for Dec 3 to 4. Look for a loose connection.");
  for (const char *weather : {"83161:.0.T.T.0.0", "83157:.0KT.T.0.0.T.T.0.0", "83161:.0-----.0.0", ""}) {
    CHECK_TEXT(darkText(weather, tulsa, kBurstNote), bursts + " Look for a loose or corroded connection.");
  }
  gWeatherEnabled = false;
  CHECK_TEXT(darkText("83161:.0ATAT.0.0", tulsa, kBurstNote), bursts + " Look for a loose or corroded connection.");
  gWeatherEnabled = true;

  // Sun again: the forecast has no say.
  freshServer();
  gNow = 1796389290.0;
  ClientMetadata *meta = findOrCreateClientMetadata(kSilas);
  strlcpy(meta->weather, "83161:.0ATAT.0.0", sizeof(meta->weather));
  alarmNote(kOkNote, 1796389260.0);
  CHECK_TEXT(gSms.empty() ? "" : gSms.back(),
             "Silas: sun on the solar panel again after 31 h (panel 18.4V, battery 12.9V).");
}

// ---------------------------------------------------------------------------------------------
// Round 9: the panel's alarm has a five-minute limit of its own, apart from the one that the
// client's other system alarms share, as each tank alarm has its own
// (these have one each as well since then: testSystemAlarmsEachTold())
// ---------------------------------------------------------------------------------------------
static const char *const kBatteryNote =
    "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"battery\",\"alert\":\"critical\",\"v\":11.42,\"se\":true}";
static const char *const kPowerNote =
    "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"power\",\"from\":\"LOW_POWER\",\"to\":\"CRITICAL_HIBERNATE\","
    "\"v\":11.38,\"se\":true}";
static void testPanelAlarmOwnLimit() {
  // The review's case: a battery alarm with a text, and the panel's alarm a minute later. Both are
  // told, each with its text and its email.
  freshServer();
  gNow = 1796371230.0;
  alarmNote(kBatteryNote, 1796371200.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1);
  CHECK_TEXT(gSms.empty() ? "" : gSms[0], "Silas Battery: critical (11.4V)");
  gNow = 1796371290.0;
  alarmNote(kDarkNote, 1796371260.0);
  CHECK(gSms.size() == 2 && gEmails.size() == 2);
  CHECK(gSms.size() == 2 && gSms[1].rfind("Silas: no sun on the solar panel for 26 h:", 0) == 0);
  CHECK_TEXT(gEmails.empty() ? "" : gEmails.back().message, gSms.empty() ? "?" : gSms.back());
  CHECK(gSerial.find("System alarm SMS suppressed by rate limit") == std::string::npos);
  const ClientMetadata *meta = findClientMetadata(kSilas);
  CHECK(meta != nullptr);
  if (!meta) return;
  CHECK(meta->lastSystemSmsEpoch == 1796371230.0 && meta->lastPanelSmsEpoch == 1796371290.0);
  CHECK_TEXT(meta->lastSystemAlarmType, "solar");
  // The battery's alarm again within five minutes of its first: held back by its own limit, text and
  // email, as before.
  gNow = 1796371350.0;
  alarmNote(kBatteryNote, 1796371320.0);
  CHECK(gSms.size() == 2 && gEmails.size() == 2);
  CHECK(gSerial.find("System alarm SMS suppressed by rate limit") != std::string::npos);
  CHECK(meta->lastSystemSmsEpoch == 1796371230.0 && meta->lastPanelSmsEpoch == 1796371290.0);
  // The panel's note a second time (Notehub delivered it twice), within its own five minutes: not
  // told again.
  gSerial.clear();
  gNow = 1796371400.0;
  alarmNote(kDarkNote, 1796371260.0);
  CHECK(gSms.size() == 2 && gEmails.size() == 2);
  CHECK(gSerial.find("Solar panel alarm text and email not sent: no newer than one before it") != std::string::npos);
  CHECK(meta->lastPanelSmsEpoch == 1796371290.0);
  // The battery's next alarm, five minutes after its first and within a minute of the panel's
  // second note: told.
  gNow = 1796371530.0;
  alarmNote(kBatteryNote, 1796371500.0);
  CHECK(gSms.size() == 3 && gEmails.size() == 3);
  CHECK(meta->lastSystemSmsEpoch == 1796371530.0 && meta->lastPanelSmsEpoch == 1796371290.0);
  // ... and the panel's own limit runs out on its own time: its alarm a day later is told, with
  // the battery's within the minute before it.
  gNow = 1796371290.0 + 86400.0 - 30.0;
  alarmNote(kBatteryNote, gNow - 30.0);
  gNow += 30.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796457600,\"alert\":\"panel_dark\","
            "\"h\":50,\"avMax\":10.4,\"bv\":12.21,\"av\":0.2,\"ic\":0,\"se\":true}",
            gNow - 30.0);
  CHECK(gSms.size() == 5 && gEmails.size() == 5);
  CHECK(gSms.size() == 5 && gSms[4].rfind("Silas: no sun on the solar panel for 50 h:", 0) == 0);
  CHECK(meta->lastPanelSmsEpoch == 1796371290.0 + 86400.0);

  // The other way round: the panel's alarm first, and the battery's within a minute of it. The
  // panel's text does not hold the battery's back. (The notes of a client that was out of reach,
  // which arrive in a burst, an hour after they were made.)
  freshServer();
  gNow = 1796375000.0;
  alarmNote(kDarkNote, 1796374990.0);
  gNow = 1796375030.0;
  alarmNote(kBatteryNote, 1796375020.0);
  CHECK(gSms.size() == 2 && gEmails.size() == 2);
  CHECK_TEXT(gSms.empty() ? "" : gSms.back(), "Silas Battery: critical (11.4V)");
  CHECK_TEXT(gEmails.empty() ? "" : gEmails.back().message, "Silas Battery: critical (11.4V)");
  meta = findClientMetadata(kSilas);
  CHECK(meta != nullptr);
  if (!meta) return;
  CHECK(meta->lastSystemSmsEpoch == 1796375030.0 && meta->lastPanelSmsEpoch == 1796375000.0);
  CHECK_TEXT(meta->lastSystemAlarmType, "battery");
  // "panel_ok" of the same burst, made ten minutes after "panel_dark" and arriving a minute after
  // it: told too, with its text and its email, as it says otherwise than the last panel alarm
  // told (round 9's second pass), and its state taken.
  gNow = 1796375060.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371800,\"alert\":\"panel_ok\","
            "\"h\":27,\"bv\":12.91,\"av\":18.42,\"ic\":1.8,\"se\":true}",
            1796375050.0);
  CHECK(gSms.size() == 3 && gEmails.size() == 3);
  CHECK_TEXT(gSms.empty() ? "" : gSms.back(), "Silas: sun on the solar panel again after 27 h (panel 18.4V, battery 12.9V).");
  CHECK_TEXT(gEmails.empty() ? "" : gEmails.back().message, gSms.empty() ? "?" : gSms.back());
  CHECK(meta->lastPanelSmsEpoch == 1796375060.0 && !meta->lastPanelSmsDark);
  CHECK(meta->lastSystemSmsEpoch == 1796375030.0);
  CHECK(meta->lastPanelAlarmAt == 1796371800UL && !meta->lastPanelAlarmDark);
  CHECK(panelOf(kSilas).status() == panelday::STATUS_NONE);
  CHECK_TEXT(pageJson(kSilas), "{\"pan\":{\"st\":\"none\",\"at\":1796371800}}");

  // A client that asks for no text: neither limit is started, by either kind. (A burst, a day
  // after the panel_dark was made: the client was out of reach.)
  freshServer();
  const double burst = 1796457630.0;  // when the burst reached Notehub
  gNow = burst + 30.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"battery\",\"alert\":\"low\",\"v\":11.9}", burst);
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\","
            "\"h\":26,\"avMax\":0.3,\"bv\":12.64,\"av\":0.21,\"ic\":0}",
            burst);
  CHECK(gSms.empty() && gEmails.empty());
  meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastSystemSmsEpoch == 0.0 && meta->lastPanelSmsEpoch == 0.0 && !meta->lastPanelSmsDark);
  // The order of the panel's alarms counts it all the same (round 9's third pass).
  CHECK(meta && meta->lastPanelAlarmAt == 1796371200UL && meta->lastPanelAlarmDark);
  // A solar alarm that is not the panel's ("low_battery" of the charger) goes by the battery's limit.
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"alert\":\"low_battery\",\"bv\":11.6,\"se\":true}",
            burst);
  CHECK(gSms.size() == 1);
  CHECK(meta && meta->lastSystemSmsEpoch == burst + 30.0 && meta->lastPanelSmsEpoch == 0.0);
  // The panel_dark's repeat of a day later, a minute after, which asks for a text (alertOnLow was
  // switched on in between): told.
  gNow += 60.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796457600,\"alert\":\"panel_dark\","
            "\"h\":50,\"avMax\":10.4,\"bv\":12.21,\"av\":0.2,\"ic\":0,\"se\":true}",
            burst);
  CHECK(gSms.size() == 2 && gEmails.size() == 2);
  CHECK(meta && meta->lastSystemSmsEpoch == burst + 30.0 && meta->lastPanelSmsEpoch == burst + 90.0);
  CHECK(meta && meta->lastPanelAlarmAt == 1796457600UL && meta->lastPanelAlarmDark);
}

// ---------------------------------------------------------------------------------------------
// The client's other system alarms: five minutes between two that say the same, and none takes the
// text and the email of one that says something else
// ---------------------------------------------------------------------------------------------
static std::string newTexts();
static const char *const kSystemLimitHeld = "System alarm SMS suppressed by rate limit";
static const char *const kCriticalNote =
    "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"alert\":\"battery_critical\",\"bv\":11.46,"
    "\"av\":13.12,\"ic\":0,\"se\":true}";
static const char *const kFailureNote =
    "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"battery_failure\",\"v\":11.21,\"failCount\":10,\"se\":true}";
static const char *const kBatteryText = "Silas Battery: critical (11.4V)\n";
static const char *const kCriticalText = "Silas Solar: battery_critical (11.5V)\n";
static const char *const kPowerText = "Silas: battery too low (11.4V), no tank readings until it recovers.\n";
static const char *const kFailureText = "Silas Battery FAILURE - solar-only fallback (11.2V)\n";

static void testSystemAlarmsEachTold() {
  // A site on 2026-12-23, by its server's log: the battery is critical, and 64 seconds later the
  // client goes into its lowest power state, from which on it is silent. Both are told.
  freshServer();
  gNow = 1798052096.0;
  alarmNote(kCriticalNote, gNow - 2.0);
  CHECK_TEXT(newTexts(), kCriticalText);
  gNow += 64.0;
  alarmNote(kPowerNote, gNow - 2.0);
  CHECK_TEXT(newTexts(), kPowerText);
  CHECK(gSerial.find(kSystemLimitHeld) == std::string::npos);

  // The same alarm again, as of a client that restarts, or of a note that Notehub delivers twice:
  // held back for five minutes from its own last text, not from the other's.
  gNow = 1798052096.0 + 299.0;
  alarmNote(kCriticalNote, gNow - 2.0);
  CHECK_TEXT(newTexts(), "");
  CHECK(gSerial.find(kSystemLimitHeld) != std::string::npos);
  gNow += 1.0;
  alarmNote(kCriticalNote, gNow - 2.0);
  alarmNote(kPowerNote, gNow - 2.0);
  CHECK_TEXT(newTexts(), kCriticalText);
  gNow = 1798052096.0 + 64.0 + 299.0;
  alarmNote(kPowerNote, gNow - 2.0);
  CHECK_TEXT(newTexts(), "");
  gNow += 1.0;
  alarmNote(kPowerNote, gNow - 2.0);
  CHECK_TEXT(newTexts(), kPowerText);

  // All that such a client says, and its panel, in one second, as of one that was out of reach:
  // whatever the order the notes come in, each is told once, and not again when it comes a second
  // time. The charger's word of a critical battery and the battery monitor's are the same news: one
  // of the two is told.
  struct Said {
    const char *note, *text;
    int news;
  };
  const std::vector<Said> all = {
      {kCriticalNote, kCriticalText, 0},
      {kBatteryNote, kBatteryText, 0},
      {kPowerNote, kPowerText, 1},
      {kFailureNote, kFailureText, 2},
      {kOkNote, "Silas: sun on the solar panel again after 31 h (panel 18.4V, battery 12.9V).\n", 3}};
  std::vector<int> order = {0, 1, 2, 3, 4};
  do {
    freshServer();
    gNow = 1796389290.0;
    std::string expected;
    std::set<int> told;
    for (int i : order) {
      alarmNote(all[i].note, gNow - 2.0);
      if (told.insert(all[i].news).second) {
        expected += all[i].text;
      }
    }
    CHECK_TEXT(newTexts(), expected);
    CHECK(told.size() == 4);
    for (int i : order) {
      alarmNote(all[i].note, gNow - 2.0);
    }
    CHECK_TEXT(newTexts(), "");
  } while (std::next_permutation(order.begin(), order.end()));

  // The panel's own limit goes on beside them: a newer panel_dark within its five minutes is held
  // back, also after the text of another alarm.
  freshServer();
  gNow = 1796371290.0;
  alarmNote(kDarkNote, gNow - 2.0);
  CHECK(newTexts().rfind("Silas: no sun on the solar panel for 26 h", 0) == 0);
  gNow += 60.0;
  alarmNote(kPowerNote, gNow - 2.0);
  CHECK_TEXT(newTexts(), kPowerText);
  gNow += 60.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371380,\"alert\":\"panel_dark\","
            "\"h\":26,\"avMax\":0.3,\"bv\":12.64,\"av\":0.21,\"ic\":0,\"se\":true}",
            gNow - 2.0);
  CHECK_TEXT(newTexts(), "");
  CHECK(gSerial.find("Solar panel alarm text and email suppressed by rate limit") != std::string::npos);

  // Each client has limits of its own.
  freshServer();
  gNow = 1798052096.0;
  alarmNote(kPowerNote, gNow - 2.0);
  alarmNote("{\"c\":\"dev:860000000000002\",\"s\":\"North\",\"y\":\"power\",\"from\":\"ECO\",\"to\":\"CRITICAL_HIBERNATE\","
            "\"v\":11.44,\"se\":true}",
            gNow - 2.0);
  CHECK_TEXT(newTexts(), std::string(kPowerText) + "North: battery too low (11.4V), no tank readings until it recovers.\n");

  // A change of the power state that asks for no text starts no limit: the client goes into
  // LOW_POWER, and a minute later into the lowest state.
  freshServer();
  gNow = 1798052096.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"power\",\"from\":\"ECO\",\"to\":\"LOW_POWER\",\"v\":11.7}",
            gNow - 2.0);
  CHECK_TEXT(newTexts(), "");
  gNow += 60.0;
  alarmNote(kPowerNote, gNow - 2.0);
  CHECK_TEXT(newTexts(), kPowerText);

  // While the server's clock is not set none of them is told, and no limit is started.
  freshServer();
  for (const Said &said : all) {
    gNow = 0.0;
    alarmNote(said.note, 0.0);
  }
  CHECK_TEXT(newTexts(), "");
  gNow = 1798052096.0;
  alarmNote(kPowerNote, gNow - 2.0);
  alarmNote(kFailureNote, gNow - 2.0);
  alarmNote(kBatteryNote, gNow - 2.0);
  CHECK_TEXT(newTexts(), std::string(kPowerText) + kFailureText + kBatteryText);
}

// The words of the alarm that the client went into its lowest power state: what it means for the
// site, and not the names that the states have in the code.
static void testPowerAlarmWords() {
  const auto textOf = [](const std::string &site, const char *from, const char *to, const char *volts) {
    freshServer();
    gNow = 1798052096.0;
    const std::string note = "{\"c\":\"dev:860000000000001\"," + site + "\"y\":\"power\",\"from\":\"" + from +
                             "\",\"to\":\"" + to + "\",\"v\":" + volts + ",\"se\":true}";
    alarmNote(note.c_str(), gNow - 2.0);
    return newTexts();
  };
  const std::string words = " no tank readings until it recovers.\n";
  CHECK_TEXT(textOf("\"s\":\"Silas\",", "LOW_POWER", "CRITICAL_HIBERNATE", "11.46"),
             "Silas: battery too low (11.5V)," + words);
  CHECK_TEXT(textOf("\"s\":\"Silas\",", "NORMAL", "CRITICAL_HIBERNATE", "22.8"),
             "Silas: battery too low (22.8V)," + words);
  // The longest name that a client can have for its site: one text message all the same.
  const std::string longest(31, 'S');
  const std::string text = textOf("\"s\":\"" + longest + "\",", "ECO", "CRITICAL_HIBERNATE", "11.46");
  CHECK_TEXT(text, longest + ": battery too low (11.5V)," + words);
  CHECK(text.size() <= 160);
  // A client that has no name for its site goes by its id.
  for (const char *site : {"", "\"s\":\"\","}) {
    CHECK_TEXT(textOf(site, "LOW_POWER", "CRITICAL_HIBERNATE", "11.46"),
               "dev:860000000000001: battery too low (11.5V)," + words);
  }
  // Of another change no client asks for a text. One that did would have the states by their names.
  CHECK_TEXT(textOf("\"s\":\"Silas\",", "CRITICAL_HIBERNATE", "LOW_POWER", "12.31"),
             "Silas Power: CRITICAL_HIBERNATE->LOW_POWER (12.3V)\n");
}

// Round 9's second and third passes: the rules of the panel's alarm. It is told unless it is older
// than the newest panel alarm before it (one that came late), or as old and says the same (the
// same note again), or it says what the last one told said within five minutes of it.
static const char *const kPanelOrderHeld = "Solar panel alarm text and email not sent: no newer than one before it";
static const char *const kPanelLimitHeld = "Solar panel alarm text and email suppressed by rate limit";
// A panel alarm of the client at `t` (0: a note without "t") that reached Notehub at `notehubAt`
// (0: no time from Notehub) and the server at `arrivedAt`.
static void panelAlarmVia(bool dark, uint32_t t, unsigned hours, double notehubAt, double arrivedAt) {
  char at[24] = "";
  if (t != 0) snprintf(at, sizeof(at), "\"t\":%lu,", (unsigned long)t);
  char json[320];
  if (dark) {
    snprintf(json, sizeof(json),
             "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",%s\"alert\":\"panel_dark\",\"h\":%u,"
             "\"avMax\":0.3,\"bv\":12.64,\"av\":0.21,\"ic\":0,\"se\":true}",
             at, hours);
  } else {
    snprintf(json, sizeof(json),
             "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",%s\"alert\":\"panel_ok\",\"h\":%u,"
             "\"bv\":12.91,\"av\":18.42,\"ic\":1.8,\"se\":true}",
             at, hours);
  }
  gNow = arrivedAt;
  alarmNote(json, notehubAt);
}
// ... arriving at the server at `arrivedAt`, ten seconds after Notehub had it, or with no time
// from Notehub either when it has no "t".
static void panelAlarm(bool dark, uint32_t t, unsigned hours, double arrivedAt) {
  panelAlarmVia(dark, t, hours, t != 0 ? arrivedAt - 10.0 : 0.0, arrivedAt);
}
static bool smsSays(size_t i, const char *start) { return i < gSms.size() && gSms[i].rfind(start, 0) == 0; }
static const char *const kDarkText = "Silas: no sun on the solar panel for ";
static const char *const kOkText = "Silas: sun on the solar panel again after ";

static void testPanelAlarmRules() {
  const uint32_t T = 1796371200;  // the time of a panel_dark
  // panel_dark, and the panel_ok made eleven minutes later, 660 s apart at the server too: both
  // told, each with its email.
  freshServer();
  panelAlarm(true, T, 26, T + 90.0);
  panelAlarm(false, T + 660, 27, T + 750.0);
  CHECK(gSms.size() == 2 && gEmails.size() == 2);
  CHECK(smsSays(0, kDarkText) && smsSays(1, kOkText));
  CHECK(gSerial.find(kPanelOrderHeld) == std::string::npos && gSerial.find(kPanelLimitHeld) == std::string::npos);
  // In a burst, the other way round: panel_ok, then the panel_dark of 26 hours later, then the
  // panel_ok after that, a second apart. Each is told, in its order.
  freshServer();
  panelAlarm(false, T, 30, T + 200000.0);
  panelAlarm(true, T + 26 * 3600, 26, T + 200001.0);
  panelAlarm(false, T + 27 * 3600, 27, T + 200002.0);
  CHECK(gSms.size() == 3 && gEmails.size() == 3);
  CHECK(smsSays(0, kOkText) && smsSays(1, kDarkText) && smsSays(2, kOkText));
  CHECK(panelOf(kSilas).status() == panelday::STATUS_NONE && panelOf(kSilas).saidAt == T + 27 * 3600);
  const ClientMetadata *meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelSmsEpoch == T + 200002.0 && !meta->lastPanelSmsDark);
  CHECK(meta && meta->lastPanelAlarmAt == T + 27 * 3600 && meta->lastSystemSmsEpoch == 0.0);

  // An older note that arrives after a newer one: held back, text and email, also a day later,
  // and the site page keeps the newer one's state. Here the panel_ok arrives first, and the
  // panel_dark before it comes late.
  freshServer();
  panelAlarm(false, T + 660, 27, T + 4000.0);
  gSerial.clear();
  panelAlarm(true, T, 26, T + 4001.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1 && smsSays(0, kOkText));
  CHECK(gSerial.find(kPanelOrderHeld) != std::string::npos);
  CHECK(panelOf(kSilas).status() == panelday::STATUS_NONE && panelOf(kSilas).saidAt == T + 660);
  panelAlarm(true, T, 26, T + 4001.0 + 86400.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1);
  meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelSmsEpoch == T + 4000.0 && !meta->lastPanelSmsDark && meta->lastPanelAlarmAt == T + 660);
  // The same note again an hour later, past the five minutes: held back by its order.
  freshServer();
  panelAlarm(true, T, 26, T + 90.0);
  gSerial.clear();
  panelAlarm(true, T, 26, T + 3690.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1);
  CHECK(gSerial.find(kPanelOrderHeld) != std::string::npos && gSerial.find(kPanelLimitHeld) == std::string::npos);

  // Two of the same kind, the second newer: held back by the limit 299 s after the last told,
  // but counted for the order, so that an older note after it is held back too, though it is
  // newer than the one told. 300 s after the last told, a newer one of the same kind is told.
  // (A burst: each note arrives after the client made it, two days after the first.)
  freshServer();
  const double S = T + 2 * 86400 + 4000.0;
  panelAlarm(true, T, 26, S);
  gSerial.clear();
  panelAlarm(true, T + 86400, 50, S + 299.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1);
  CHECK(gSerial.find(kPanelLimitHeld) != std::string::npos && gSerial.find(kPanelOrderHeld) == std::string::npos);
  meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelAlarmAt == T + 86400 && meta->lastPanelSmsEpoch == S && meta->lastPanelSmsDark);
  gSerial.clear();
  panelAlarm(false, T + 43200, 12, S + 299.5);
  CHECK(gSms.size() == 1 && gEmails.size() == 1);
  CHECK(gSerial.find(kPanelOrderHeld) != std::string::npos);
  panelAlarm(true, T + 2 * 86400, 74, S + 300.0);
  CHECK(gSms.size() == 2 && gEmails.size() == 2 && smsSays(1, "Silas: no sun on the solar panel for 74 h"));
  CHECK(meta && meta->lastPanelSmsEpoch == S + 300.0 && meta->lastPanelAlarmAt == T + 2 * 86400);
  // ... and of another kind, at once: told.
  panelAlarm(false, T + 2 * 86400 + 3600, 75, S + 301.0);
  CHECK(gSms.size() == 3 && smsSays(2, kOkText));

  // Notes with no time at all (no "t", and none from Notehub): nothing to order them by, so
  // only the limit holds back the second of two of the same kind, within five minutes.
  freshServer();
  panelAlarm(true, 0, 26, T + 90.0);
  panelAlarm(true, 0, 26, T + 389.0);
  CHECK(gSms.size() == 1);
  CHECK(gSerial.find(kPanelLimitHeld) != std::string::npos);
  panelAlarm(true, 0, 26, T + 390.0);
  CHECK(gSms.size() == 2);
  panelAlarm(false, 0, 27, T + 391.0);
  CHECK(gSms.size() == 3 && smsSays(2, kOkText));
  meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelAlarmAt == 0);
  // ... and one without a time leaves the order as it was: a timed note that came before it
  // and comes again after it is still held back.
  freshServer();
  panelAlarm(true, T, 26, T + 90.0);
  panelAlarm(false, 0, 27, T + 800.0);
  CHECK(gSms.size() == 2);
  panelAlarm(true, T, 26, T + 1500.0);
  CHECK(gSms.size() == 2);
  meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelAlarmAt == T);
  // A note without "t" is ordered by the time it reached Notehub (panelday::noteTime(), as
  // notePanelAlarm() orders it): the same note again an hour later is held back.
  freshServer();
  panelAlarmVia(true, 0, 26, T + 80.0, T + 90.0);
  meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelAlarmAt == T + 80);
  gSerial.clear();
  panelAlarmVia(true, 0, 26, T + 80.0, T + 3690.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1);
  CHECK(gSerial.find(kPanelOrderHeld) != std::string::npos);
  // ... and so is a note whose "t" is more than ten minutes ahead of that, from a client whose
  // clock ran ahead, so that it does not hold back the notes after it, which the client's clock,
  // set right again, gives their true time. Ten minutes ahead is still the note's own time.
  freshServer();
  panelAlarmVia(true, T + 2 * 86400, 26, T + 80.0, T + 90.0);
  meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelAlarmAt == T + 80);
  panelAlarmVia(false, T + 3600, 27, T + 3610.0, T + 3620.0);
  CHECK(gSms.size() == 2 && gEmails.size() == 2 && smsSays(0, kDarkText) && smsSays(1, kOkText));
  CHECK(meta && meta->lastPanelAlarmAt == T + 3600);
  panelAlarmVia(true, T + 4800, 28, T + 4200.0, T + 4210.0);
  CHECK(gSms.size() == 3 && smsSays(2, kDarkText));
  CHECK(meta && meta->lastPanelAlarmAt == T + 4800);
  // ... and one without a time from Notehub whose "t" is more than ten minutes ahead of the
  // server's clock has no time at all (the site page does not keep it either): it is told, is not
  // ordered, and holds back none of the notes after it.
  freshServer();
  panelAlarmVia(true, T + 2 * 86400, 26, 0.0, T + 90.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1 && smsSays(0, kDarkText));
  CHECK(panelday::empty(panelOf(kSilas)));
  meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelAlarmAt == 0);
  panelAlarmVia(false, T + 660, 27, T + 740.0, T + 750.0);
  CHECK(gSms.size() == 2 && gEmails.size() == 2 && smsSays(1, kOkText));
  CHECK(meta && meta->lastPanelAlarmAt == T + 660);

  // Round 9's third pass. Two notes that say otherwise and have one time: a client that started
  // without the time (its Notecard took long to connect) sends its notes without "t", and Notehub
  // can have two of them in the same second. Both are told, and the later stands on the site
  // page, as notePanelAlarm() takes it (ClientPanel::say()). The later again is held back.
  freshServer();
  panelAlarmVia(true, 0, 26, T + 80.0, T + 90.0);
  panelAlarmVia(false, 0, 27, T + 80.0, T + 91.0);
  CHECK(gSms.size() == 2 && gEmails.size() == 2 && smsSays(0, kDarkText) && smsSays(1, kOkText));
  CHECK(gSerial.find(kPanelOrderHeld) == std::string::npos && gSerial.find(kPanelLimitHeld) == std::string::npos);
  CHECK(panelOf(kSilas).status() == panelday::STATUS_NONE && panelOf(kSilas).saidAt == T + 80);
  meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelAlarmAt == T + 80 && !meta->lastPanelAlarmDark);
  gSerial.clear();
  panelAlarmVia(false, 0, 27, T + 80.0, T + 3690.0);
  CHECK(gSms.size() == 2 && gEmails.size() == 2 && gSerial.find(kPanelOrderHeld) != std::string::npos);
  // ... the first of them again is told again: only the newest is kept, and the site page takes it
  // as well (the lesser harm, beside losing the second's text).
  panelAlarmVia(true, 0, 26, T + 80.0, T + 3700.0);
  CHECK(gSms.size() == 3 && gEmails.size() == 3 && smsSays(2, kDarkText));
  CHECK(panelOf(kSilas).status() == panelday::STATUS_NO_SUN && meta && meta->lastPanelAlarmDark);
  // ... two that say the same and have one time (a panel_dark and its repeat, both without "t"):
  // only the first is told, and the site page has the later one's hours.
  freshServer();
  panelAlarmVia(true, 0, 26, T + 80.0, T + 90.0);
  gSerial.clear();
  panelAlarmVia(true, 0, 50, T + 80.0, T + 91.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1 && gSerial.find(kPanelOrderHeld) != std::string::npos);
  CHECK(panelOf(kSilas).darkHours == 50 && panelOf(kSilas).saidAt == T + 80);
  // ... and the other way round, the panel_ok first: both told, and the site page shows the alarm.
  freshServer();
  panelAlarmVia(false, 0, 27, T + 80.0, T + 90.0);
  panelAlarmVia(true, 0, 26, T + 80.0, T + 91.0);
  CHECK(gSms.size() == 2 && gEmails.size() == 2 && smsSays(0, kOkText) && smsSays(1, kDarkText));
  CHECK(panelOf(kSilas).status() == panelday::STATUS_NO_SUN && panelOf(kSilas).saidAt == T + 80);
  meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelAlarmAt == T + 80 && meta->lastPanelAlarmDark);

  // Two panel_ok, the second newer: held back 299 s after the last one told, and told 300 s after
  // it (the five minutes hold for either kind).
  freshServer();
  panelAlarm(false, T, 27, T + 90.0);
  gSerial.clear();
  panelAlarm(false, T + 60, 27, T + 389.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1 && gSerial.find(kPanelLimitHeld) != std::string::npos &&
        gSerial.find(kPanelOrderHeld) == std::string::npos);
  panelAlarm(false, T + 120, 27, T + 390.0);
  CHECK(gSms.size() == 2 && gEmails.size() == 2 && smsSays(1, kOkText));

  // A newer note that asked for no text counts for the order too: an older panel_dark that comes
  // late after it, asking for one, is held back, as the site page keeps the newer state.
  freshServer();
  gNow = T + 4000.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371860,\"alert\":\"panel_ok\","
            "\"h\":27,\"bv\":12.91,\"av\":18.42,\"ic\":1.8}",
            T + 3990.0);
  CHECK(gSms.empty() && gEmails.empty());
  gSerial.clear();
  panelAlarm(true, T, 26, T + 4001.0);
  CHECK(gSms.empty() && gEmails.empty() && gSerial.find(kPanelOrderHeld) != std::string::npos);
  CHECK(panelOf(kSilas).status() == panelday::STATUS_NONE && panelOf(kSilas).saidAt == T + 660);
  meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelAlarmAt == T + 660 && !meta->lastPanelAlarmDark && meta->lastPanelSmsEpoch == 0.0);

  // While the server's clock is not set (just after a start), nothing is told, as for every system
  // alarm. The order counts the note all the same, by its own time, as the site page does, and
  // the next note is told once the clock is set.
  freshServer();
  gSerial.clear();
  panelAlarmVia(true, T, 26, T + 80.0, 0.0);
  CHECK(gSms.empty() && gEmails.empty() && gSerial.find(kPanelLimitHeld) != std::string::npos);
  CHECK(panelOf(kSilas).status() == panelday::STATUS_NO_SUN && panelOf(kSilas).saidAt == T);
  meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelAlarmAt == T && meta->lastPanelAlarmDark && meta->lastPanelSmsEpoch == 0.0);
  // ... the same note once more after the clock is set (its delete had failed): the same note
  // again, as the site page has it, held back.
  gSerial.clear();
  panelAlarmVia(true, T, 26, T + 80.0, T + 150.0);
  CHECK(gSms.empty() && gEmails.empty() && gSerial.find(kPanelOrderHeld) != std::string::npos);
  panelAlarm(false, T + 660, 27, T + 750.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1 && smsSays(0, kOkText));

  // A restart: what the rules keep is in RAM, as the shared limit is, so they start over. A panel
  // alarm right after it is told, and so is a note that comes again.
  freshServer();
  panelAlarm(true, T, 26, T + 90.0);
  restartServer({kSilas});
  meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelAlarmAt == 0 && meta->lastPanelSmsEpoch == 0.0 && !meta->lastPanelSmsDark &&
        !meta->lastPanelAlarmDark);
  panelAlarm(true, T, 26, T + 150.0);
  CHECK(gSms.size() == 2 && smsSays(1, kDarkText));
  // ... and so they do when the client's record gives way to another's, in a table of client
  // records that is full (MAX_CLIENT_METADATA).
  freshServer();
  panelAlarm(true, T, 26, T + 90.0);
  for (unsigned i = 1; i <= MAX_CLIENT_METADATA; ++i) {
    char uid[32];
    snprintf(uid, sizeof(uid), "dev:8611111111%05u", i);
    CHECK(findOrCreateClientMetadata(uid) != nullptr);
  }
  CHECK(findClientMetadata(kSilas) == nullptr);
  panelAlarm(true, T, 26, T + 150.0);
  CHECK(gSms.size() == 2 && smsSays(1, kDarkText));
  meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelAlarmAt == T && meta->lastPanelSmsEpoch == T + 150.0);
}

// Round 24: a panel alarm that arrives after a newer word of its client that says otherwise is held
// back, text and email: a daily report or an alarm note of a later time, which the panel holds
// (notePanelAlarm() passes the older note over, ClientPanel::say()). Told, it would say what the
// site page does not. One that the newer word confirms is told: it may be the first word of its
// alarm that comes with a text (a report says the alarm, and sends none).
static const char *const kPanelOverruled = "Solar panel alarm text and email not sent: the client said otherwise since";
static void testOldNoteAfterNewerWord() {
  const std::string::size_type npos = std::string::npos;
  const uint32_t T2 = kDay0 + 3UL * kDaySec;  // the daily report's time
  const uint32_t T1 = T2 - 5UL * 3600UL;      // the alarm note's, five hours before it
  // The report says the alarm is on, and the panel_ok before it comes late: the sun came back,
  // and went again (the panel_dark between the two is on its way too). Held back: the site page
  // shows no sun. It counts for the order all the same, as a note that asks for no text does.
  freshServer();
  dailyReport(kSilas, "Silas", T2, 2, 1440, ",\"dark\":30");
  gSerial.clear();
  panelAlarm(false, T1, 31, T2 + 600.0);
  CHECK(gSms.empty() && gEmails.empty());
  CHECK(gSerial.find(kPanelOverruled) != npos && gSerial.find(kPanelOrderHeld) == npos &&
        gSerial.find(kPanelLimitHeld) == npos);
  CHECK(panelOf(kSilas).status() == panelday::STATUS_NO_SUN && panelOf(kSilas).darkHours == 30 &&
        panelOf(kSilas).saidAt == T2);
  CHECK(pageJson(kSilas).find("\"st\":\"noSun\"") != npos);
  const ClientMetadata *meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelAlarmAt == T1 && !meta->lastPanelAlarmDark && meta->lastPanelSmsEpoch == 0.0);
  // ... the panel_dark between them, late as well: told, as the report confirms it.
  panelAlarm(true, T1 + 3600, 26, T2 + 700.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1 && smsSays(0, kDarkText));
  CHECK(meta && meta->lastPanelAlarmAt == T1 + 3600 && meta->lastPanelAlarmDark);
  // ... and the panel_ok once more (its delete failed): held back by its order, as before.
  gSerial.clear();
  panelAlarm(false, T1, 31, T2 + 800.0);
  CHECK(gSms.size() == 1 && gSerial.find(kPanelOrderHeld) != npos);
  // The report says the alarm is on, and the panel_dark before it comes late: told, the first word
  // of the alarm with a text.
  freshServer();
  dailyReport(kSilas, "Silas", T2, 2, 1440, ",\"dark\":30");
  gSerial.clear();
  panelAlarm(true, T1, 26, T2 + 600.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1 && smsSays(0, kDarkText));
  CHECK(gSerial.find(kPanelOverruled) == npos);
  CHECK(panelOf(kSilas).darkHours == 30 && panelOf(kSilas).saidAt == T2);
  // The report says the sun is back (no "dark"), and the panel_ok before it comes late: told.
  freshServer();
  dailyReport(kSilas, "Silas", T2, 600);
  panelAlarm(false, T1, 31, T2 + 600.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1 && smsSays(0, kOkText));
  // The report says the sun is back, and a panel_dark before it comes late: held back.
  freshServer();
  dailyReport(kSilas, "Silas", T2, 600);
  gSerial.clear();
  panelAlarm(true, T1, 26, T2 + 600.0);
  CHECK(gSms.empty() && gEmails.empty() && gSerial.find(kPanelOverruled) != npos);
  CHECK(panelOf(kSilas).status() == panelday::STATUS_OK && panelOf(kSilas).darkHours == 0);
  // A newer alarm note that said otherwise, from before a restart, which lost the notes' order (it
  // is in RAM): the panel has it from the file, and the older note that comes after the restart
  // is held back.
  freshServer();
  panelAlarm(false, T2, 31, T2 + 90.0);
  CHECK(gSms.size() == 1);
  restartServer({kSilas});
  gSerial.clear();
  panelAlarm(true, T1, 26, T2 + 600.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1 && gSerial.find(kPanelOverruled) != npos);
  CHECK(panelOf(kSilas).darkHours == 0 && panelOf(kSilas).saidAt == T2);
  // ... and so is one older than a report from before the restart.
  freshServer();
  dailyReport(kSilas, "Silas", T2, 2, 1440, ",\"dark\":30");
  restartServer({kSilas});
  gSerial.clear();
  panelAlarm(false, T1, 31, T2 + 600.0);
  CHECK(gSms.empty() && gEmails.empty() && gSerial.find(kPanelOverruled) != npos);
  // ... and one that comes after the client's record gave way to another's, in a table of client
  // records that is full: the record's order starts over, and the panel, which is kept apart from
  // it, holds the note back.
  freshServer();
  dailyReport(kSilas, "Silas", T2, 2, 1440, ",\"dark\":30");
  for (unsigned i = 1; i <= MAX_CLIENT_METADATA; ++i) {
    char uid[32];
    snprintf(uid, sizeof(uid), "dev:8611111111%05u", i);
    ClientMetadata *other = findOrCreateClientMetadata(uid);
    CHECK(other != nullptr);
    if (other) other->vinVoltageEpoch = (double)T2 + 1000.0;  // heard of since: the client's goes
  }
  CHECK(findClientMetadata(kSilas) == nullptr);
  gSerial.clear();
  panelAlarm(false, T1, 31, T2 + 600.0);
  CHECK(gSms.empty() && gEmails.empty() && gSerial.find(kPanelOverruled) != npos);
  meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastPanelAlarmAt == T1);
  // Of one minute, the report's and the note's: the note stands (ClientPanel::addDay()), and is
  // told, whichever arrives first.
  freshServer();
  dailyReport(kSilas, "Silas", T2, 2, 1440, ",\"dark\":30");
  panelAlarm(false, T2, 31, T2 + 600.0);
  CHECK(gSms.size() == 1 && smsSays(0, kOkText));
  CHECK(panelOf(kSilas).darkHours == 0 && panelOf(kSilas).saidAt == T2);
  freshServer();
  panelAlarm(false, T2, 31, T2 + 20.0);
  dailyReport(kSilas, "Silas", T2, 2, 1440, ",\"dark\":30");
  CHECK(gSms.size() == 1 && smsSays(0, kOkText) && panelOf(kSilas).darkHours == 0);
  // A note with no time at all (no "t", and none from Notehub) cannot be held against anything:
  // told, as before, and the site page keeps the report's word.
  freshServer();
  dailyReport(kSilas, "Silas", T2, 2, 1440, ",\"dark\":30");
  panelAlarm(false, 0, 31, T2 + 600.0);
  CHECK(gSms.size() == 1 && smsSays(0, kOkText));
  CHECK(panelOf(kSilas).darkHours == 30 && panelOf(kSilas).saidAt == T2);
  // A client that asks for no text: nothing to hold back, and nothing said of it.
  freshServer();
  dailyReport(kSilas, "Silas", T2, 2, 1440, ",\"dark\":30");
  gSerial.clear();
  char quiet[256];
  snprintf(quiet, sizeof(quiet),
           "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":%lu,\"alert\":\"panel_ok\",\"h\":31,"
           "\"bv\":12.91,\"av\":18.42,\"ic\":1.8}",
           (unsigned long)T1);
  gNow = (double)T2 + 600.0;
  alarmNote(quiet, (double)T2 + 590.0);
  CHECK(gSms.empty() && gSerial.find(kPanelOverruled) == npos);

  // While the file of panel days is still to be read, the report and the note wait for it, and
  // the note's text does not: the report that waits before it holds it back.
  std::string file;
  {
    freshServer();
    dailyReport(kSilas, "Silas", kDay0, 600);
    dailyReport("dev:2", "East", kDay0, 600);
    file = fileText();
  }
  writeFileText(file);
  loseRam({kSilas});
  gOpensToFail = 1;
  loadPanelDays();
  CHECK(!gPanelDaysTaken);
  dailyReport(kSilas, "Silas", T2, 2, 1440, ",\"dark\":30");
  gSerial.clear();
  panelAlarm(false, T1, 31, T2 + 600.0);
  CHECK(gSms.empty() && gEmails.empty() && gSerial.find(kPanelOverruled) != npos);
  CHECK(gPanelWaiting.size() == 2);
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && panelOf(kSilas).darkHours == 30 && panelOf(kSilas).saidAt == T2);
  CHECK(panelOf(kSilas).strip.size() == 2);
  // ... only the client's own: another client's report that says the alarm is on does not hold
  // back the note of a client whose own report says the sun is back.
  gSms.clear();
  gEmails.clear();
  writeFileText(file);
  loseRam({kSilas});
  gOpensToFail = 1;
  loadPanelDays();
  CHECK(!gPanelDaysTaken);
  dailyReport("dev:2", "East", T2, 2, 1440, ",\"dark\":30");
  dailyReport(kSilas, "Silas", T2, 600);
  panelAlarm(false, T1, 31, T2 + 600.0);
  CHECK(gSms.size() == 1 && smsSays(0, kOkText));
  // ... and a removal of the client that waits between the two: what arrived of it before goes
  // with its panel, and the note, which begins a panel anew, is told.
  gSms.clear();
  gEmails.clear();
  writeFileText(file);
  loseRam({kSilas});
  gOpensToFail = 1;
  loadPanelDays();
  CHECK(!gPanelDaysTaken);
  dailyReport(kSilas, "Silas", T2, 2, 1440, ",\"dark\":30");
  CHECK(removeClientMetadata(kSilas));
  panelAlarm(false, T1, 31, T2 + 600.0);
  CHECK(gSms.size() == 1 && smsSays(0, kOkText));
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && panelOf(kSilas).strip.size() == 0 && panelOf(kSilas).saidAt == T1 &&
        panelOf(kSilas).darkHours == 0);
  // ... but a newer word that only the file holds is not known before the file is read: the note
  // is told then (the text does not wait for the file), and the site page has the newer word once
  // the file is read.
  gSms.clear();
  gEmails.clear();
  {
    freshServer();
    dailyReport(kSilas, "Silas", T2, 2, 1440, ",\"dark\":30");
    file = fileText();
  }
  writeFileText(file);
  loseRam({kSilas});
  gOpensToFail = 1;
  loadPanelDays();
  CHECK(!gPanelDaysTaken);
  panelAlarm(false, T1, 31, T2 + 600.0);
  CHECK(gSms.size() == 1 && smsSays(0, kOkText));
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && panelOf(kSilas).darkHours == 30 && panelOf(kSilas).saidAt == T2);
}

static void testAlarmWithoutText() {
  // A client that asks for no text ("se" absent): nothing is sent, and the state is kept all the same.
  freshServer();
  gNow = 1796371290.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\","
            "\"h\":26,\"avMax\":0.3,\"sunM\":7,\"bv\":12.64,\"av\":0.21,\"ic\":0}",
            1796371260.0);
  CHECK(gSms.empty() && gEmails.empty());
  CHECK(panelOf(kSilas).darkHours == 26);
  CHECK(fileText().find("\"pd\":[2,0,26,1796371200,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]") != std::string::npos);
  const ClientMetadata *meta = findClientMetadata(kSilas);
  CHECK(meta && meta->lastSystemSmsEpoch == 0.0 && meta->lastPanelSmsEpoch == 0.0);

  // Sun in short bursts: the text says so. (On a server of its own: the note above, the same
  // but for "se", counts for the order of the panel's alarms, and this one would be held back
  // as the same note again.)
  freshServer();
  gNow = 1796371290.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\","
            "\"h\":26,\"avMax\":18.9,\"sunM\":7,\"bv\":12.64,\"av\":0.21,\"ic\":0,\"se\":true}",
            1796371260.0);
  CHECK(gSms.size() == 1);
  CHECK_TEXT(gSms.empty() ? "" : gSms[0],
             "Silas: no steady sun on the solar panel for 26 h, only 7 min in bursts (battery 12.6V). Look for a loose "
             "or corroded connection.");
}

static void testAlarmOddNotes() {
  // A note without a site: the client's id stands in.
  freshServer();
  gNow = 1796371290.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\",\"h\":26,"
            "\"avMax\":0.3,\"bv\":12.64,\"av\":0.21,\"se\":true}",
            1796371260.0);
  CHECK(gSms.size() == 1);
  CHECK(!gSms.empty() && gSms[0].rfind("dev:860000000000001: no sun on the solar panel for 26 h", 0) == 0);

  // ... and with the longest id the server keeps (47 characters), the text of an alarm with sun
  // in bursts no longer fits the server's 160 characters with its advice. The shorter wording
  // still says "no steady sun", with the minutes, and not "no sun" with the panel's voltage:
  // the panel gave power, in bursts.
  freshServer();
  gNow = 1796371290.0;
  {
    const std::string uid = "dev:" + std::string(43, '8');
    const std::string note = "{\"c\":\"" + uid + "\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\",\"h\":26,"
                             "\"avMax\":18.5,\"sunM\":19,\"bv\":12.64,\"av\":0.21,\"se\":true}";
    alarmNote(note.c_str(), 1796371260.0);
    CHECK(gSms.size() == 1);
    CHECK_TEXT(gSms.empty() ? "" : gSms[0],
               uid + ": no steady sun on the solar panel for 26 h, only 19 min in bursts (battery 12.6V)");
    CHECK(gSms.empty() || gSms[0].size() < 160);
    // Without bursts, the same client's shorter text is the one about no sun.
    freshServer();
    gNow = 1796371290.0;
    const std::string dark = "{\"c\":\"" + uid + "\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\",\"h\":26,"
                             "\"avMax\":18.5,\"bv\":12.64,\"av\":0.21,\"se\":true}";
    alarmNote(dark.c_str(), 1796371260.0);
    CHECK(gSms.size() == 1);
    CHECK_TEXT(gSms.empty() ? "" : gSms[0],
               uid + ": no sun on the solar panel for 26 h (18.5V at most, battery 12.6V)");
  }

  // A panel alarm this server cannot read (no hours): the text every solar alarm gets, and
  // nothing kept.
  freshServer();
  gNow = 1796371290.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\","
            "\"bv\":12.64,\"se\":true}",
            1796371260.0);
  CHECK(gSms.size() == 1);
  CHECK_TEXT(gSms.empty() ? "" : gSms[0], "Silas Solar: panel_dark (12.6V)");
  CHECK(panelday::empty(panelOf(kSilas)));
  CHECK_TEXT(fileText(), "(no file)");
  CHECK(gSerial.find("Solar panel alarm from dev:860000000000001 is not in a layout this server reads") !=
        std::string::npos);

  // Another solar alarm is as before, and touches nothing of the panel.
  freshServer();
  gNow = 1796371290.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"battery_critical\","
            "\"bv\":11.5,\"se\":true}",
            1796371260.0);
  CHECK(gSms.size() == 1);
  CHECK_TEXT(gSms.empty() ? "" : gSms[0], "Silas Solar: battery_critical (11.5V)");
  CHECK(panelday::empty(panelOf(kSilas)));
  CHECK_TEXT(fileText(), "(no file)");
  CHECK(gWrites == 0);
  CHECK(gSerial.find("layout") == std::string::npos);
  CHECK(!logHas("Solar panel", "warn") && !logHas("Solar panel", "info"));
  CHECK_TEXT(pageJson(kSilas), "{}");
  // ... and so is a battery alarm that happens to carry the panel's word.
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"battery\",\"alert\":\"panel_dark\",\"h\":26,"
            "\"avMax\":0.3,\"v\":11.9,\"se\":true}",
            1796371260.0 + 400.0);
  gNow += 400.0;
  CHECK(panelday::empty(panelOf(kSilas)));
  CHECK(gWrites == 0);

  // An id that is not a client's: nothing at all.
  freshServer();
  alarmNote("{\"c\":\"860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\",\"h\":26,"
            "\"avMax\":0.3,\"bv\":12.64,\"se\":true}",
            1796371260.0);
  CHECK(gSms.empty() && gClientMetadataCount == 0);
  CHECK_TEXT(fileText(), "(no file)");

  // A note older than what the server holds (it waited in the client's buffer) changes nothing
  // that is held, and is not told (round 9's second pass): it is older than the panel alarm
  // told before it, and would say what is no longer so.
  freshServer();
  gNow = 1796562090.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796562000,\"alert\":\"panel_ok\","
            "\"h\":79,\"bv\":12.91,\"av\":18.42,\"se\":true}",
            1796562060.0);
  gNow += 900.0;
  alarmNote(kDarkNote, gNow - 30.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1);
  CHECK(gSerial.find("Solar panel alarm text and email not sent: no newer than one before it") != std::string::npos);
  CHECK(panelOf(kSilas).darkHours == 0 && panelOf(kSilas).saidAt == 1796562000UL);

  // A client without a clock (t: 0): the time the note reached Notehub.
  freshServer();
  gNow = 1796371290.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":0,\"alert\":\"panel_dark\",\"h\":26,"
            "\"avMax\":0.3,\"bv\":12.64,\"se\":true}",
            1796371260.0);
  CHECK(panelOf(kSilas).saidAt == 1796371260UL);
  // Neither has a time: told, as it was asked, and not kept (the server's own time would say
  // when it handled the note, not when the client wrote it).
  freshServer();
  gNow = 1796371290.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"alert\":\"panel_dark\",\"h\":26,"
            "\"avMax\":0.3,\"bv\":12.64,\"se\":true}",
            0.0);
  CHECK(gSms.size() == 1);
  CHECK(!gSms.empty() && gSms[0].rfind("Silas: no sun on the solar panel for 26 h", 0) == 0);
  CHECK(panelday::empty(panelOf(kSilas)));
  CHECK_TEXT(fileText(), "(no file)");
  CHECK(gWrites == 0);
  // A client clock far ahead of the note's own time: the note's time is the alarm's.
  freshServer();
  gNow = 1796371290.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1899999999,\"alert\":\"panel_dark\","
            "\"h\":26,\"avMax\":0.3,\"bv\":12.64,\"se\":true}",
            1796371260.0);
  CHECK(panelOf(kSilas).saidAt == 1796371260UL && panelOf(kSilas).darkHours == 26);
  // A note without a time at Notehub: the client's is taken when the server's clock does not
  // call it ahead ...
  freshServer();
  gNow = 1796371290.0;
  alarmNote(kDarkNote, 0.0);
  CHECK(panelOf(kSilas).saidAt == 1796371200UL && panelOf(kSilas).darkHours == 26);
  // ... and with a client clock far ahead of the server's there is no time to keep it at.
  freshServer();
  gNow = 1796371290.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1899999999,\"alert\":\"panel_dark\","
            "\"h\":26,\"avMax\":0.3,\"bv\":12.64,\"se\":true}",
            0.0);
  CHECK(gSms.size() == 1);
  CHECK(panelday::empty(panelOf(kSilas)));
  CHECK(gWrites == 0);
  // A server whose clock is not set yet sends no system alarm's text (its limit of one text in
  // five minutes counts from that clock: so it was before the panel's alarm, and so it is for
  // it). The note's time still serves to keep what it says.
  freshServer();
  gNow = 0.0;
  alarmNote(kDarkNote, 1796371260.0);
  CHECK(gSms.empty() && gEmails.empty());
  CHECK(gSerial.find("Solar panel alarm text and email suppressed by rate limit") != std::string::npos);
  // ... and a battery alarm by its own limit.
  alarmNote(kBatteryNote, 1796371270.0);
  CHECK(gSms.empty() && gEmails.empty());
  CHECK(gSerial.find("System alarm SMS suppressed by rate limit") != std::string::npos);
  CHECK(panelOf(kSilas).darkHours == 26 && panelOf(kSilas).saidAt == 1796371200UL);
  // ... and with no time anywhere, nothing is kept.
  freshServer();
  gNow = 0.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"alert\":\"panel_dark\",\"h\":26,"
            "\"avMax\":0.3,\"bv\":12.64,\"se\":true}",
            0.0);
  CHECK(gSms.empty());
  CHECK(panelday::empty(panelOf(kSilas)));
  CHECK_TEXT(fileText(), "(no file)");
  // An alarm of hours the client could not count ("h": 0 with the alarm on) is kept as on.
  freshServer();
  gNow = 1796371290.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\","
            "\"h\":0,\"avMax\":0.3,\"bv\":12.64}",
            1796371260.0);
  CHECK(panelOf(kSilas).darkHours == 1 && panelOf(kSilas).saidAt == 1796371200UL);
  CHECK(panelOf(kSilas).status() == panelday::STATUS_NO_SUN);
  CHECK_TEXT(pageJson(kSilas), "{\"pan\":{\"st\":\"noSun\",\"at\":1796371200,\"h\":1}}");
  // "panel_ok" with hours is kept as off, whatever its hours.
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371800,\"alert\":\"panel_ok\","
            "\"h\":27,\"bv\":12.9,\"av\":18.4}",
            1796371860.0);
  CHECK(panelOf(kSilas).darkHours == 0 && panelOf(kSilas).saidAt == 1796371800UL);
}

// ---------------------------------------------------------------------------------------------
// The day a daily report carries
// ---------------------------------------------------------------------------------------------
static void testDailyReport() {
  freshServer();
  dailyReport(kSilas, "Silas", kDay0, 612, 1437);
  const ClientMetadata *meta = findClientMetadata(kSilas);
  CHECK(meta != nullptr);
  if (!meta) return;
  CHECK(panelOf(kSilas).strip.size() == 1);
  const panelday::DayMark *day = panelOf(kSilas).strip.newest();
  CHECK(day && day->end == kDay0 && day->seenMin == 1437 && day->sunMin == 612 && day->maxVTenths == 192 &&
        day->bestWTenths == 549);
  CHECK(panelOf(kSilas).saidAt == kDay0 && panelOf(kSilas).darkHours == 0);
  CHECK(!gPanelDaysDirty);
  CHECK_TEXT(fileText(), "{\"c\":\"dev:860000000000001\",\"pd\":[2,0,0,1796371200,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,"
                         "1796371200,1437,612,192,549,0,0,\"\",0]}\n");
  CHECK(gSerial.find("Panel day from dev:860000000000001: sun for 612 of 1437 min, 19.2 V at most, 54.9 W at best") !=
        std::string::npos);
  // The rest of the report is handled as before.
  CHECK(meta->vinVoltage > 12.89f && meta->vinVoltage < 12.91f);
  CHECK(gFirmwareNotes == 1);
  CHECK(gEmails.empty() && gSms.empty());
  CHECK_TEXT(pageJson(kSilas), "{\"pan\":{\"st\":\"ok\",\"at\":1796371200,\"day\":1796371200,\"sun\":613,\"v\":19.2,\"w\":54.9}}");
  CHECK_TEXT(emailLines((double)kDay0 + 100.0), "null");

  // The same report again replaces the day: one day still.
  dailyReport(kSilas, "Silas", kDay0, 612, 1437);
  CHECK(panelOf(kSilas).strip.size() == 1);

  // A report without a solar block has no panel day.
  dailyNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":1796457600,\"p\":0,\"v\":12.9,\"sensors\":[]}", 1796457630.0);
  CHECK(panelOf(kSilas).strip.size() == 1);
  // A solar block without the panel's figures (the link was down all day, or an older client).
  gSerial.clear();
  dailyNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":1796457600,\"p\":0,\"solar\":{\"bv\":12.9},\"sensors\":[]}",
            1796457630.0);
  CHECK(panelOf(kSilas).strip.size() == 1);
  CHECK(gSerial.find("Panel day") == std::string::npos);
  // ... or with something else under the name.
  dailyNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":1796457600,\"p\":0,\"solar\":{\"bv\":12.9,\"panel\":7},"
            "\"sensors\":[]}",
            1796457630.0);
  CHECK(panelOf(kSilas).strip.size() == 1);
  CHECK(gSerial.find("Panel day") == std::string::npos);
  // Figures this server cannot read.
  gSerial.clear();
  dailyNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":1796457600,\"p\":0,"
            "\"solar\":{\"panel\":{\"seen\":1440,\"sun\":1500,\"vMax\":19.2,\"wMax\":54.9}},\"sensors\":[]}",
            1796457630.0);
  CHECK(panelOf(kSilas).strip.size() == 1);
  CHECK(gSerial.find("Panel day from dev:860000000000001 is not in a layout this server reads") != std::string::npos);
  // The day is read from the solar block whichever part of the report carries it (the client
  // puts it in the first, which an older server counted from 1).
  dailyNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":1796457600,\"p\":1,"
            "\"solar\":{\"panel\":{\"seen\":1440,\"sun\":600,\"vMax\":19.2,\"wMax\":54.9}},\"sensors\":[]}",
            1796457630.0);
  CHECK(panelOf(kSilas).strip.size() == 2);
  dailyNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":1796457600,\"p\":2,"
            "\"solar\":{\"panel\":{\"seen\":1440,\"sun\":590,\"vMax\":19.2,\"wMax\":54.9}},\"sensors\":[]}",
            1796457630.0);
  CHECK(panelOf(kSilas).strip.size() == 2);  // the same day again: it replaces the one before

  // A client clock far ahead of the note: the day ends when the note reached Notehub.
  gNow = 1796544100.0;
  dailyNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":1899999999,\"p\":0,"
            "\"solar\":{\"panel\":{\"seen\":1440,\"sun\":600,\"vMax\":19.2,\"wMax\":54.9}},\"sensors\":[]}",
            1796544030.0);
  CHECK(panelOf(kSilas).strip.size() == 3);
  CHECK(panelOf(kSilas).strip.newest() && panelOf(kSilas).strip.newest()->end == 1796544030UL);
  // A note without a time at Notehub: the client's time is held against the server's clock.
  // One far ahead of it is no time to keep the day at ... (A report of its own: the one before
  // again would be known as such, and bring no day: testReportArrivesTwice().)
  gSerial.clear();
  gNow = 1796630500.0;
  dailyNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":1899999999,\"p\":0,"
            "\"solar\":{\"panel\":{\"seen\":1440,\"sun\":601,\"vMax\":19.2,\"wMax\":54.9}},\"sensors\":[]}",
            0.0);
  CHECK(panelOf(kSilas).strip.size() == 3);
  CHECK(gSerial.find("has no time, and the note has none: not kept") != std::string::npos);
  // ... and one that is not ahead is the day's end.
  dailyNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":1796630400,\"p\":0,"
            "\"solar\":{\"panel\":{\"seen\":1440,\"sun\":600,\"vMax\":19.2,\"wMax\":54.9}},\"sensors\":[]}",
            0.0);
  CHECK(panelOf(kSilas).strip.size() == 4);
  CHECK(panelOf(kSilas).strip.newest() && panelOf(kSilas).strip.newest()->end == 1796630400UL);
  // No time anywhere: not kept, and said so.
  gSerial.clear();
  gNow = 0.0;
  dailyNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":0,\"p\":0,"
            "\"solar\":{\"panel\":{\"seen\":1440,\"sun\":600,\"vMax\":19.2,\"wMax\":54.9}},\"sensors\":[]}",
            0.0);
  CHECK(panelOf(kSilas).strip.size() == 4);
  CHECK(gSerial.find("has no time, and the note has none: not kept") != std::string::npos);
  // A day older than the 14 kept, once they are full: not kept, and nothing is written for it.
  for (int d = 4; d < 17; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 600);
  CHECK(panelOf(kSilas).strip.size() == 14);
  gSerial.clear();
  const std::string before = fileText();
  const int writesBefore = gWrites;
  dailyReport(kSilas, "Silas", kDay0 - 30UL * kDaySec, 600);
  CHECK(gSerial.find("is older than the days this server keeps: not kept") != std::string::npos);
  CHECK(gSerial.find(": sun for ") == std::string::npos);
  CHECK(gWrites == writesBefore && !gPanelDaysDirty);
  CHECK_TEXT(fileText(), before);
  CHECK(linesIn(before) == 1);

  // An id that is not a client's.
  freshServer();
  dailyReport("860000000000001", "Silas", kDay0, 612);
  CHECK(gClientMetadataCount == 0);
  CHECK_TEXT(fileText(), "(no file)");
}

static void testAlarmSeenInDailyReport() {
  // The alarm note was lost: the daily report says the alarm is on, and the server shows it.
  freshServer();
  dailyReport(kSilas, "Silas", kDay0, 2, 1440, ",\"dark\":31");
  CHECK(panelOf(kSilas).darkHours == 31 && panelOf(kSilas).saidAt == kDay0);
  CHECK(panelOf(kSilas).status() == panelday::STATUS_NO_SUN);
  CHECK(gSms.empty());
  CHECK_TEXT(emailLines((double)kDay0 + 100.0),
             "{\"panels\":[{\"client\":\"dev:860000000000001\",\"text\":\"no steady sun on the solar panel for 31 h\"}]}");
  // "panel_ok" was lost too: the next report, without "dark", ends it.
  dailyReport(kSilas, "Silas", kDay0 + kDaySec, 600);
  CHECK(panelOf(kSilas).darkHours == 0);
  CHECK(panelOf(kSilas).status() == panelday::STATUS_OK);
  // An alarm note that says "dark" for a time before that report changes nothing ...
  gNow = (double)(kDay0 + kDaySec) + 500.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\","
            "\"h\":26,\"avMax\":0.3,\"bv\":12.64}",
            gNow);
  CHECK(panelOf(kSilas).darkHours == 0);
  // ... and one for a time after it does.
  char note[320];
  snprintf(note, sizeof(note),
           "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":%lu,\"alert\":\"panel_dark\",\"h\":26,"
           "\"avMax\":0.3,\"bv\":12.64}",
           (unsigned long)(kDay0 + kDaySec + 3600UL));
  gNow = (double)(kDay0 + kDaySec) + 3700.0;
  alarmNote(note, gNow);
  CHECK(panelOf(kSilas).darkHours == 26);
}

// Seven usual days and two short ones for a client: the second begins the dropping out.
static void dropBegins(const char *uid, const char *site) {
  for (int d = 0; d < 7; ++d) dailyReport(uid, site, kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(uid, site, kDay0 + 7UL * kDaySec, 266);
  dailyReport(uid, site, kDay0 + 8UL * kDaySec, 250);
}
// The same for each of `uids`: first the reports of the days before for each, in turn, and then the
// report of the day that begins the dropping out for each, in turn, handled with no loop() pass
// after it (reportHandled()). Each of their emails is owed and due then, and none was tried.
// (A list of plain texts: GCC 15 at -O2 takes the end of a vector of std::string made for a call
// in a loop for a free of memory that is not on the heap (-Wfree-nonheap-object), and -Werror
// stops the build.)
static void dropsBegun(std::initializer_list<const char *> uids) {
  for (const char *uid : uids) {
    for (int d = 0; d < 7; ++d) dailyReport(uid, "", kDay0 + (uint32_t)d * kDaySec, 829);
    dailyReport(uid, "", kDay0 + 7UL * kDaySec, 266);
  }
  for (const char *uid : uids) reportHandled(uid, "", kDay0 + 8UL * kDaySec, 250);
}
// The head of kSilas's line in the file of panel days once its dropping out began at day 8, up to
// what the panel owes.
static const std::string kSilasHead = "{\"c\":\"dev:860000000000001\",\"pd\":[2,829,0,1797062400,";

static void testDroppingOut() {
  freshServer();
  strcpy(gClientConfigs[0].uid, kSilas);
  strcpy(gClientConfigs[0].site, "Silas Config");
  gClientConfigCount = 1;
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  CHECK(gEmails.empty());
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  CHECK(gEmails.empty());
  CHECK_TEXT(emailLines((double)(kDay0 + 7UL * kDaySec) + 100.0), "null");
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  // An email alert, once, to the contacts that take them; no text. It names the site the server
  // knows (the config's), not the report's: loop() sends it once the report is handled.
  CHECK(gEmails.size() == 1 && gSms.empty());
  CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].subject, "TankAlarm Solar Panel");
  CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].message,
             "Silas Config: the solar panel is dropping out. On 2 of the last 3 days it showed sun for less than 60% "
             "of the usual 13.8 h a day (4.2 h in the last day). Cloud alone should not do this: look for a loose or "
             "corroded connection, a failing panel or new shade.");
  CHECK(logHas("Solar panel of dev:860000000000001 is dropping out", "warn"));
  CHECK(!logHas("shows its usual sun again", "info"));
  CHECK(panelOf(kSilas).usualSunMin == 829);
  // The email went out after the file was written: the file then held this day, and the email as
  // owed. Sent, it is written again, with nothing owed.
  const std::string day8 = std::to_string(kDay0 + 8UL * kDaySec);
  if (!gEmails.empty()) {
    CHECK(gEmails[0].fileThen.rfind(kSilasHead + "1,", 0) == 0);
    CHECK(gEmails[0].fileThen.find(day8) != std::string::npos);
  }
  CHECK(fileText().find(day8) != std::string::npos);
  CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);
  CHECK_TEXT(pageJson(kSilas),
             "{\"pan\":{\"st\":\"drop\",\"at\":1797062400,\"day\":1797062400,\"sun\":250,\"v\":19.2,\"w\":54.9,\"usual\":829}}");
  // The daily email names the site the server knows (the config's).
  CHECK_TEXT(emailLines((double)(kDay0 + 8UL * kDaySec) + 100.0),
             "{\"panels\":[{\"client\":\"dev:860000000000001\",\"site\":\"Silas Config\",\"text\":\"the solar panel "
             "drops out: sun on it for 4.2 h in the last day, 13.8 h is usual\"}]}");
  // The same report again, and another short day: no second alert.
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  dailyReport(kSilas, "Silas", kDay0 + 9UL * kDaySec, 240);
  CHECK(gEmails.size() == 1);
  // Two good days end it, with a line in the log and no email.
  dailyReport(kSilas, "Silas", kDay0 + 10UL * kDaySec, 800);
  CHECK(panelOf(kSilas).usualSunMin == 829);
  CHECK(!logHas("shows its usual sun again", "info"));
  gLog.clear();
  dailyReport(kSilas, "Silas", kDay0 + 11UL * kDaySec, 810);
  CHECK(panelOf(kSilas).usualSunMin == 0);
  CHECK(logHas("Solar panel of dev:860000000000001 shows its usual sun again", "info"));
  CHECK(!logHas("is dropping out", "warn"));
  CHECK(gEmails.size() == 1);
  CHECK_TEXT(emailLines((double)(kDay0 + 11UL * kDaySec) + 100.0), "null");

  // The report's handler asks nothing of the Notecard (the review's thirty-first round): it takes
  // the day, and writes the file with the email owed, which loop() sends once the report is
  // handled. The Notecard keeps a note until its handler returns, and a request that it does not
  // answer holds the server past the watchdog's 30 seconds: with the email sent from the handler,
  // a restart then had the report handled again at each start, and the email tried again. A
  // restart (the watchdog's, say) on the way to the email loses nothing now, and sends it once:
  // 0, before the file is written: the report, which the Notecard still has, is handled again as
  //    a day the server does not hold, and owes the email again;
  // 1, after it, before the Notecard deletes the report: the report is handled again, its day is
  //    held then, and makes the email that the file owes due at once;
  // 2, after the report is deleted: the file owes the email, and loop() sends it five minutes
  //    after the start;
  // 3, between the email and the write after it: the file still owes it, and it goes to the
  //    Notecard a second time five minutes after the start, with the message id of the first
  //    (sendOwedPanelAlerts()): the bridge sends it once.
  for (int when = 0; when < 4; ++when) {
    freshServer();
    for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
    dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
    const std::string fileBefore = fileText();
    gCardRequests = 0;
    gCardTrace.clear();
    gMillis = 500000;
    reportHandled(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
    CHECK(gCardRequests == 0 && gCardTrace.empty() && gEmails.empty());
    CHECK(panelOf(kSilas).owed == panelday::OWED_DROP && !gPanelDaysDirty);
    const std::string fileOwed = fileText();
    CHECK(fileOwed.rfind(kSilasHead + "1,", 0) == 0 && fileOwed.find(day8) != std::string::npos);
    if (when == 0) {
      writeFileText(fileBefore);
      restartServer({kSilas});
      CHECK(panelOf(kSilas).usualSunMin == 0 && panelOf(kSilas).strip.size() == 8);
      dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
    } else if (when == 1) {
      restartServer({kSilas});
      CHECK(panelOf(kSilas).owed == panelday::OWED_DROP && panelOf(kSilas).strip.size() == 9);
      loopPanels();
      CHECK(gEmails.empty());
      dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
    } else if (when == 2) {
      restartServer({kSilas});
      gMillis = 299999;
      loopPanels();
      CHECK(gEmails.empty());
      gMillis = 300000;
      loopPanels();
    } else {
      gWritesToFail = 1;
      loopPanels();
      CHECK(gEmails.size() == 1 && gPanelDaysDirty);
      CHECK_TEXT(fileText().c_str(), fileOwed.c_str());
      restartServer({kSilas});
      CHECK(panelOf(kSilas).owed == panelday::OWED_DROP);
      gMillis = 299999;
      loopPanels();
      CHECK(gEmails.size() == 1);
      gMillis = 300000;
      loopPanels();
    }
    CHECK(gEmails.size() == (when == 3 ? 2u : 1u));
    if (gEmails.size() == 2) {
      CHECK_TEXT(gEmails[1].message.c_str(), gEmails[0].message.c_str());
      CHECK(!gEmails[0].id.empty() && gEmails[1].id == gEmails[0].id);
    }
    CHECK(!gEmails.empty() && gEmails.back().fileThen.rfind(kSilasHead + "1,", 0) == 0);
    CHECK(panelOf(kSilas).owed == 0 && !gPanelDaysDirty);
    const std::string fileAfter = fileText();
    CHECK(fileAfter.rfind(kSilasHead + "0,", 0) == 0 && fileAfter.find(day8) != std::string::npos);
    // A restart after the write: the day is held, and its report alerts nothing a second time.
    restartServer({kSilas});
    CHECK(panelOf(kSilas).usualSunMin == 829 && panelOf(kSilas).strip.size() == 9 && panelOf(kSilas).owed == 0);
    dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
    gMillis += 300000;
    loopPanels();
    CHECK(gEmails.size() == (when == 3 ? 2u : 1u));
    CHECK_TEXT(fileText().c_str(), fileAfter.c_str());
  }

  // A short day, then the short day before it arriving late: with it two of the last three days
  // are short, and its report begins the dropping out (the review's twenty-second round). The
  // email gives the newest day's sun. The first of the two a second time, and the next day's
  // report, alert nothing more.
  freshServer();
  strcpy(gClientConfigs[0].uid, kSilas);
  strcpy(gClientConfigs[0].site, "Silas");
  gClientConfigCount = 1;
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 9UL * kDaySec, 266);
  CHECK(gEmails.empty());
  gLog.clear();
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gEmails.size() == 1);
  CHECK(panelOf(kSilas).usualSunMin == 829 && panelOf(kSilas).owed == 0 && panelOf(kSilas).strip.size() == 9);
  CHECK(logHas("Solar panel of dev:860000000000001 is dropping out", "warn"));
  CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].message,
             "Silas: the solar panel is dropping out. On 2 of the last 3 days it showed sun for less than 60% of the "
             "usual 13.8 h a day (4.4 h in the last day). Cloud alone should not do this: look for a loose or "
             "corroded connection, a failing panel or new shade.");
  dailyReport(kSilas, "Silas", kDay0 + 9UL * kDaySec, 266);
  dailyReport(kSilas, "Silas", kDay0 + 10UL * kDaySec, 829);
  CHECK(gEmails.size() == 1);
  CHECK(panelOf(kSilas).usualSunMin == 829 && panelOf(kSilas).owed == 0);

  // The alert names the site the server knows: the config's, else a sensor's (also when the config
  // has none), else the client. Not the report's own (0): loop() sends the email once the report is
  // handled. (handleDaily() gives the report's site to the client's sensors that the report holds,
  // after the panel's day: a client with monitors has it among the sensors' then.)
  const char *const kWant[] = {"dev:860000000000001: the solar", "Silas Config: the solar", "Sensor Site: the solar",
                               "dev:860000000000001: the solar", "Sensor Site: the solar",
                               "dev:860000000000001: the solar"};
  for (int which = 0; which < 6; ++which) {
    freshServer();
    if (which == 1 || which == 4 || which == 5) {
      strcpy(gClientConfigs[0].uid, "dev:1");
      strcpy(gClientConfigs[0].site, "Another Config");
      strcpy(gClientConfigs[1].uid, kSilas);
      strcpy(gClientConfigs[1].site, which == 1 ? "Silas Config" : "");
      gClientConfigCount = 2;
    }
    if (which == 1 || which == 2 || which == 4) {
      strcpy(gSensorRecords[0].clientUid, "dev:1");
      strcpy(gSensorRecords[0].site, "Elsewhere");
      strcpy(gSensorRecords[1].clientUid, kSilas);
      strcpy(gSensorRecords[1].site, "");
      strcpy(gSensorRecords[2].clientUid, kSilas);
      strcpy(gSensorRecords[2].site, "Sensor Site");
      gSensorRecordCount = 3;
    }
    const char *site = which == 0 ? "Report Site" : "";
    for (int d = 0; d < 7; ++d) dailyReport(kSilas, site, kDay0 + (uint32_t)d * kDaySec, 829);
    dailyReport(kSilas, site, kDay0 + 7UL * kDaySec, 266);
    dailyReport(kSilas, site, kDay0 + 8UL * kDaySec, 250);
    CHECK(gEmails.size() == 1);
    CHECK(!gEmails.empty() && gEmails[0].message.rfind(kWant[which], 0) == 0);
    if (!gEmails.empty() && gEmails[0].message.rfind(kWant[which], 0) != 0) printf("  got: %s\n", gEmails[0].message.c_str());
  }
}

// The email about a panel that begins to drop out is owed until the Notecard has its note.
static void testOwedAlertEmail() {
  // The Notecard refuses the note twice (the email alert's two tries): no email, and it is owed,
  // in the file too.
  freshServer();
  strcpy(gClientConfigs[0].uid, kSilas);
  strcpy(gClientConfigs[0].site, "Silas Config");
  gClientConfigCount = 1;
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  CHECK(panelOf(kSilas).owed == 0 && gCardRequests == 0);
  gCardReplies = {CARD_ERR, CARD_SILENT};
  gMillis = 500000;
  gSerial.clear();
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gEmails.empty());
  CHECK(gCardRequests == 2 && gDelayed > 0);
  CHECK(panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK(panelOf(kSilas).usualSunMin == 829);
  CHECK(logHas("Solar panel of dev:860000000000001 is dropping out", "warn"));
  CHECK(gSerial.find("Solar panel alert for dev:860000000000001 not sent, trying again in 5 minutes") != std::string::npos);
  CHECK(fileText().rfind(kSilasHead + "1,", 0) == 0);
  CHECK(!gPanelDaysDirty);
  // The site page and the daily email say it meanwhile.
  CHECK(pageJson(kSilas).find("\"st\":\"drop\"") != std::string::npos);
  // loop() tries again five minutes after the last try, not before.
  int writes = gWrites;
  gMillis += 299999;
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 2 && gEmails.empty());
  gMillis += 1;
  gCardReplies = {CARD_SILENT, CARD_ERR};
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 4 && gEmails.empty());
  CHECK(panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK(gWrites == writes);                     // nothing changed: nothing written
  // ... and five minutes after that try, not after the first.
  gMillis += 299999;
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 4);
  gMillis += 1;
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 5);
  CHECK(gEmails.size() == 1 && gSms.empty());
  CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].subject, "TankAlarm Solar Panel");
  // With no report at hand, the email names the site the server knows.
  CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].message,
             "Silas Config: the solar panel is dropping out. On 2 of the last 3 days it showed sun for less than 60% "
             "of the usual 13.8 h a day (4.2 h in the last day). Cloud alone should not do this: look for a loose or "
             "corroded connection, a failing panel or new shade.");
  CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].to, "ops@example.com");
  CHECK(panelOf(kSilas).owed == 0);
  CHECK(panelOf(kSilas).usualSunMin == 829);    // what is said of the panel stays
  CHECK(gWrites == writes + 1 && !gPanelDaysDirty);
  CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);
  // Sent: loop() has nothing more to do, however long it runs, and no later day sends it again.
  for (int i = 0; i < 5; ++i) {
    gMillis += 300000;
    retryOwedPanelAlerts();
  }
  dailyReport(kSilas, "Silas", kDay0 + 9UL * kDaySec, 240);
  CHECK(gCardRequests == 5 && gEmails.size() == 1 && gWrites == writes + 2);
  CHECK(gLiveJ == 0);

  // An email still owed while later days arrive (the review's twenty-second round). A good day,
  // and another 72 hours later, more than the 60 hours of the last days: they do not end the
  // dropping out, and leave no short day among the last days. The email that goes out then tells
  // of the earlier days that began it. (Each report five minutes after the last refusal: one
  // that comes sooner waits for the pause, as the next case shows.)
  freshServer();
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  gCardReplies = {CARD_ERR, CARD_ERR};
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gEmails.empty() && panelOf(kSilas).owed == panelday::OWED_DROP);
  gCardReplies = {CARD_ERR, CARD_ERR};
  gMillis += 300000;
  dailyReport(kSilas, "Silas", kDay0 + 9UL * kDaySec, 829);
  CHECK(gCardRequests == 4 && gEmails.empty() && panelOf(kSilas).owed == panelday::OWED_DROP);
  gMillis += 300000;
  dailyReport(kSilas, "Silas", kDay0 + 12UL * kDaySec, 829);
  CHECK(gCardRequests == 5 && gEmails.size() == 1);
  CHECK(panelOf(kSilas).owed == 0 && panelOf(kSilas).usualSunMin == 829);
  CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].message,
             "dev:860000000000001: the solar panel is dropping out. Earlier, on 2 of 3 days, it showed sun for less "
             "than 60% of the usual 13.8 h a day (13.8 h in the last day). Cloud alone should not do this: look for a "
             "loose or corroded connection, a failing panel or new shade.");
  dailyReport(kSilas, "Silas", kDay0 + 13UL * kDaySec, 829);
  CHECK(panelOf(kSilas).usualSunMin == 0 && gEmails.size() == 1);
  // A report that comes during the pause after a refusal makes its client's email due, and it
  // waits for the pause like any other: no try until five minutes after the refusal, and the first
  // pass after that sends it.
  freshServer();
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  gCardReplies = {CARD_ERR, CARD_ERR};
  gMillis = 500000;
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gCardRequests == 2 && gEmails.empty() && gPanelAlertRefused);
  gMillis = 799999;
  dailyReport(kSilas, "Silas", kDay0 + 9UL * kDaySec, 829);
  CHECK(gCardRequests == 2 && gEmails.empty() && panelOf(kSilas).owed == panelday::OWED_DROP);
  gMillis = 800000;
  loopPanels();
  CHECK(gCardRequests == 3 && gEmails.size() == 1 && panelOf(kSilas).owed == 0);

  // One refusal: the email alert's own second try sends it, and nothing is owed.
  freshServer();
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  gCardReplies = {CARD_SILENT};
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gCardRequests == 2 && gEmails.size() == 1);
  CHECK(panelOf(kSilas).owed == 0);
  CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 2 && gEmails.size() == 1);

  // A request that cannot be made, or a body that cannot be parsed, for lack of memory: owed.
  for (int which = 0; which < 2; ++which) {
    freshServer();
    for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
    dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
    if (which == 0) {
      gNewRequestsToFail = 2;
    } else {
      gParsesToFail = 1;
    }
    dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
    CHECK(gEmails.empty() && gCardRequests == 0);
    CHECK(panelOf(kSilas).owed == panelday::OWED_DROP);
    CHECK(gLiveJ == 0);
    gMillis += 300000;
    retryOwedPanelAlerts();
    CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0);
    CHECK(gLiveJ == 0);
  }

  // No memory to read the contacts' file: who takes email alerts is not known then, which is
  // not "nobody". Owed, and sent when the memory is there. (The memory fails once the report is
  // handled: the file's write, which the handler makes, takes memory too.)
  freshServer();
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  reportHandled(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  gMallocsToFail = 1;
  gSerial.clear();
  loopPanels();
  CHECK(gMallocsToFail == 0 && gOpenFiles == 0);
  CHECK(gEmails.empty() && gCardRequests == 0);
  CHECK(panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK(gSerial.find("Solar panel alert for dev:860000000000001 not sent, trying again in 5 minutes") != std::string::npos);
  CHECK(gSerial.find("Cannot allocate") == std::string::npos);   // it was the contacts' memory, not the file's
  CHECK(fileText().rfind(kSilasHead + "1,", 0) == 0 && !gPanelDaysDirty);
  gMillis += 300000;
  gMallocsToFail = 1;
  retryOwedPanelAlerts();
  CHECK(gEmails.empty() && panelOf(kSilas).owed == panelday::OWED_DROP);
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0);
  CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);
  CHECK(gOpenFiles == 0 && gLiveJ == 0);

  // The contacts' file is there and cannot be read just now: it did not open, it did not read
  // to its end, or its size could not be told (the review's fourth round). Who takes email
  // alerts is not known then, which is not "nobody": owed, and sent once the file reads. Before,
  // a file that did not open read as no contacts, and the alert was dropped for good.
  for (int way = 0; way < 4; ++way) {
    freshServer();
    for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
    dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
    const auto fault = [way]() {
      noFaults();
      if (way == 0) {         // it is there, and did not open
        gOpensToFail = 1;
      } else if (way == 1) {  // ... and fopen() did not say why: stat() finds it there
        gOpensToFail = 1;
        gOpenErrno = 0;
      } else if (way == 2) {  // a read error part of the way
        gReadsToFail = 1;
        gReadFailAfter = 20;
      } else {                // its size cannot be told
        gSeeksToFail = 1;
      }
    };
    fault();
    gSerial.clear();
    dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
    CHECK(gOpensToFail == 0 && gReadsToFail == 0 && gSeeksToFail == 0 && gOpenFiles == 0);
    CHECK(gEmails.empty() && gCardRequests == 0);
    CHECK(panelOf(kSilas).owed == panelday::OWED_DROP);
    CHECK(gSerial.find("Solar panel alert for dev:860000000000001 not sent, trying again in 5 minutes") != std::string::npos);
    CHECK(fileText().rfind(kSilasHead + "1,", 0) == 0 && !gPanelDaysDirty);
    // Still not readable at the next try: still owed.
    gMillis += 300000;
    fault();
    loopPanels();
    CHECK(gEmails.empty() && panelOf(kSilas).owed == panelday::OWED_DROP);
    CHECK(gOpenFiles == 0);
    // It reads: sent.
    noFaults();
    gMillis += 300000;
    loopPanels();
    CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0);
    CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].to, "ops@example.com");
    CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);
    CHECK(gOpenFiles == 0 && gLiveJ == 0);
  }
  // No contacts' file at all is "nobody": nothing is owed. Where the look finds no file and the
  // open after it fails without saying "not there" (master's tankalarm_posix_fopen_stored()), one
  // of the two answers is wrong, and the contacts are not known: the alert is owed, and the try
  // five minutes on finds nobody, and owes nothing.
  for (int way = 0; way < 3; ++way) {
    freshServer();
    setContacts("");
    for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
    dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
    if (way > 0) {
      gOpensToFail = 1;
      gOpenErrno = way == 1 ? 0 : EIO;  // fopen() does not say why, or says something else
    }
    dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
    CHECK(gOpensToFail == 0);
    CHECK(gEmails.empty() && gCardRequests == 0);
    if (way > 0) {
      CHECK(panelOf(kSilas).owed == panelday::OWED_DROP);
      CHECK(fileText().rfind(kSilasHead + "1,", 0) == 0);
      gMillis += 300000;
      loopPanels();
      CHECK(gEmails.empty() && gCardRequests == 0);
    }
    CHECK(panelOf(kSilas).owed == 0 && panelOf(kSilas).usualSunMin == 829);
    CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);
  }

  // A contacts' file that reads whole and does not parse (TANKALARM_STORED_DAMAGED, the review's
  // twenty-first round): who takes email alerts is not known either, until a save of the contacts
  // moves it aside and starts a new file. Owed, also over a restart, and sent once the file is
  // mended. Before, it counted as nobody, and the alert was dropped for good.
  freshServer();
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  setContacts("{\"contacts\":[{\"id\":\"c1\",");
  gSerial.clear();
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gEmails.empty() && gCardRequests == 0);
  CHECK(panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK(gSerial.find("Solar panel alert for dev:860000000000001 not sent, trying again in 5 minutes") != std::string::npos);
  CHECK(fileText().rfind(kSilasHead + "1,", 0) == 0 && !gPanelDaysDirty);
  // Another try reads the same bytes: still owed, and still after a restart.
  gMillis += 300000;
  loopPanels();
  CHECK(gEmails.empty() && gCardRequests == 0 && panelOf(kSilas).owed == panelday::OWED_DROP);
  restartServer({kSilas});
  CHECK(panelOf(kSilas).owed == panelday::OWED_DROP && panelOf(kSilas).usualSunMin == 829);
  gMillis += 300000;
  loopPanels();
  CHECK(gEmails.empty() && gCardRequests == 0 && panelOf(kSilas).owed == panelday::OWED_DROP);
  // The contacts are saved again: sent, at the next try.
  setContacts(kContactsOne);
  gMillis += 300000;
  loopPanels();
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0);
  CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].to, "ops@example.com");
  CHECK(gEmails.empty() || gEmails[0].message.rfind("dev:860000000000001: the solar panel is dropping out.", 0) == 0);
  CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);
  CHECK(gOpenFiles == 0 && gLiveJ == 0);

  // No memory for the list of recipients: the same.
  freshServer();
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  gStrAllFail = 1;
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gEmails.empty() && gCardRequests == 0);
  CHECK(panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK(fileText().rfind(kSilasHead + "1,", 0) == 0);
  gStrAllFail = 0;
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0);
  CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].to, "ops@example.com");

  // Nobody takes email alerts: nothing is sent, and nothing is owed. It would never go out, and
  // a contact who opts in a week later should not get last week's news.
  const char *const kNobody[] = {
      "",
      "{\"contacts\":[{\"id\":\"c1\",\"email\":\"ops@example.com\"}]}",
      "{\"contacts\":[{\"id\":\"c1\",\"email\":\"ops@example.com\"}],\"emailAlertRecipients\":[]}",
      "{\"contacts\":[{\"id\":\"c1\",\"email\":\"ops@example.com\"}],\"emailAlertRecipients\":[\"c2\"]}",
      "{\"contacts\":[{\"id\":\"c1\",\"email\":\"placeholder\"}],\"emailAlertRecipients\":[\"c1\"]}",
      "{\"contacts\":[{\"id\":\"c1\",\"email\":\"ops@example.com\"}],\"emailAlertRecipients\":[\"c1\"],"
      "\"optedOut\":[\"ops@example.com\"]}",
  };
  for (size_t i = 0; i < sizeof(kNobody) / sizeof(kNobody[0]); ++i) {
    freshServer();
    setContacts(kNobody[i]);
    dropBegins(kSilas, "Silas");
    CHECK(gEmails.empty() && gCardRequests == 0);
    CHECK(panelOf(kSilas).owed == 0);
    CHECK(panelOf(kSilas).usualSunMin == 829);
    CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);
    setContacts(kContactsOne);
    gMillis += 300000;
    retryOwedPanelAlerts();
    dailyReport(kSilas, "Silas", kDay0 + 9UL * kDaySec, 240);
    CHECK(gEmails.empty() && gCardRequests == 0);
  }

  // A restart with the alert owed: the file has it, and loop() sends it five minutes after the
  // start (the Notecard's time to come up), with the site the server knows, here none.
  freshServer();
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  gCardReplies = {CARD_ERR, CARD_ERR};
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gEmails.empty() && panelOf(kSilas).owed == panelday::OWED_DROP);
  restartServer({kSilas});
  CHECK(panelOf(kSilas).owed == panelday::OWED_DROP && panelOf(kSilas).usualSunMin == 829);
  retryOwedPanelAlerts();
  gMillis = 299999;
  retryOwedPanelAlerts();
  CHECK(gEmails.empty());
  gMillis = 300000;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 1);
  CHECK(!gEmails.empty() && gEmails[0].message.rfind("dev:860000000000001: the solar panel is dropping out.", 0) == 0);
  CHECK(panelOf(kSilas).owed == 0);
  CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);
  restartServer({kSilas});
  CHECK(panelOf(kSilas).owed == 0);
  gMillis += 600000;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 1);

  // The next day's report comes while the alert is owed, five minutes after the refusal: the pass
  // after the report sends it, with the day that the report brought, and the site the server
  // knows (its config's).
  freshServer();
  strcpy(gClientConfigs[0].uid, kSilas);
  strcpy(gClientConfigs[0].site, "Silas");
  gClientConfigCount = 1;
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  gCardReplies = {CARD_ERR, CARD_ERR};
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gEmails.empty());
  gMillis += 300000;
  dailyReport(kSilas, "Silas", kDay0 + 9UL * kDaySec, 240);
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0);
  CHECK(!gEmails.empty() && gEmails[0].message.find("(4.0 h in the last day)") != std::string::npos);
  CHECK(!gEmails.empty() && gEmails[0].message.rfind("Silas: the solar panel is dropping out.", 0) == 0);

  // The dropping out ends while its alert is owed: nothing is left to say, and nothing is sent.
  freshServer();
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  gCardReplies = {CARD_ERR, CARD_ERR, CARD_ERR, CARD_ERR, CARD_ERR, CARD_ERR};
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  gMillis += 300000;
  dailyReport(kSilas, "Silas", kDay0 + 9UL * kDaySec, 829);
  CHECK(gCardRequests == 4 && panelOf(kSilas).owed == panelday::OWED_DROP);
  gMillis += 300000;
  dailyReport(kSilas, "Silas", kDay0 + 10UL * kDaySec, 829);
  CHECK(gCardRequests == 4);
  CHECK(panelOf(kSilas).owed == 0 && panelOf(kSilas).usualSunMin == 0);
  CHECK(logHas("shows its usual sun again", "info"));
  gCardReplies.clear();
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK(gEmails.empty() && gCardRequests == 4);
  CHECK(fileText().rfind("{\"c\":\"dev:860000000000001\",\"pd\":[2,0,0,1797235200,0,", 0) == 0);

  // Two clients owe an alert: one pass of loop() sends both and writes the file once. A client
  // that owes nothing is left alone.
  freshServer();
  dropBegins("dev:3", "East");
  CHECK(gEmails.size() == 1);                   // the first client's, which the Notecard took
  dropsBegun({"dev:1", "dev:2"});
  CHECK(gEmails.size() == 1 && gCardRequests == 1);
  CHECK(panelOf("dev:1").owed == panelday::OWED_DROP && panelOf("dev:2").owed == panelday::OWED_DROP);
  CHECK(panelOf("dev:3").owed == 0);
  writes = gWrites;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 3);
  if (gEmails.size() == 3) {
    CHECK(gEmails[1].message.rfind("dev:1: the solar panel is dropping out.", 0) == 0);
    CHECK(gEmails[2].message.rfind("dev:2: the solar panel is dropping out.", 0) == 0);
  }
  CHECK(panelOf("dev:1").owed == 0 && panelOf("dev:2").owed == 0);
  CHECK(gWrites == writes + 1 && !gPanelDaysDirty);
  // One of two goes out, the other stays owed, and the next pass sends it.
  freshServer();
  dropsBegun({"dev:1", "dev:2"});
  gCardReplies = {CARD_OK, CARD_ERR, CARD_ERR};
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 1 && panelOf("dev:1").owed == 0 && panelOf("dev:2").owed == panelday::OWED_DROP);
  // (owed, then the day that began the dropping out, the rest of the head, and the first day)
  CHECK(fileText().find(",0,1797062400,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1796371200,") != std::string::npos &&
        fileText().find(",1,1797062400,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1796371200,") != std::string::npos);
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 2 && panelOf("dev:2").owed == 0);

  // The first of two cannot be sent: the second is not tried in that pass, as it would fare no
  // better and each try holds loop(). Both go out in the next.
  freshServer();
  dropsBegun({"dev:1", "dev:2"});
  CHECK(gCardRequests == 0);
  writes = gWrites;
  gCardReplies = {CARD_ERR, CARD_ERR};
  gSerial.clear();
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 2 && gEmails.empty() && gWrites == writes);
  CHECK(panelOf("dev:1").owed == panelday::OWED_DROP && panelOf("dev:2").owed == panelday::OWED_DROP);
  CHECK(gSerial.find("Solar panel alert for dev:1 not sent") != std::string::npos);
  CHECK(gSerial.find("Solar panel alert for dev:2") == std::string::npos);
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 4 && gEmails.size() == 2 && gWrites == writes + 1);
  CHECK(panelOf("dev:1").owed == 0 && panelOf("dev:2").owed == 0);
  // Of three, the first goes out and the second does not: the third waits with it, and the
  // file has the first as sent.
  freshServer();
  dropsBegun({"dev:1", "dev:2", "dev:3"});
  CHECK(gCardRequests == 0);
  gCardReplies = {CARD_OK, CARD_ERR, CARD_ERR};
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 3 && gEmails.size() == 1);
  CHECK(panelOf("dev:1").owed == 0 && panelOf("dev:2").owed == panelday::OWED_DROP &&
        panelOf("dev:3").owed == panelday::OWED_DROP);
  {
    const std::string text = fileText();
    CHECK(linesIn(text) == 3);
    CHECK(text.find("{\"c\":\"dev:1\",\"pd\":[2,829,0,1797062400,0,") != std::string::npos);
    CHECK(text.find("{\"c\":\"dev:2\",\"pd\":[2,829,0,1797062400,1,") != std::string::npos);
    CHECK(text.find("{\"c\":\"dev:3\",\"pd\":[2,829,0,1797062400,1,") != std::string::npos);
  }
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 5 && gEmails.size() == 3);
  CHECK(panelOf("dev:2").owed == 0 && panelOf("dev:3").owed == 0);

  // An email that cannot be sent while the others can: one whose text needs more memory than
  // there is, say (the twelfth review). A pass stops at it, and the next one begins with the
  // client after it and goes round: the others go out, and it is tried again in every pass.
  // (Before, every pass began with the first client and stopped there, and the others waited
  // for their clients' next daily reports.)
  freshServer();
  dropsBegun({"dev:1", "dev:2", "dev:3"});
  CHECK(gCardRequests == 0 && gEmails.empty());
  gCardRefusing = "dev:1: the solar panel";
  writes = gWrites;
  gSerial.clear();
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 2 && gEmails.empty() && gWrites == writes);
  CHECK(gSerial.find("Solar panel alert for dev:1 not sent") != std::string::npos);
  CHECK(gSerial.find("Solar panel alert for dev:2") == std::string::npos);
  gMillis += 300000;
  gSerial.clear();
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 2);
  if (gEmails.size() == 2) {
    CHECK(gEmails[0].message.rfind("dev:2: the solar panel is dropping out.", 0) == 0);
    CHECK(gEmails[1].message.rfind("dev:3: the solar panel is dropping out.", 0) == 0);
  }
  CHECK(gCardRequests == 6);  // dev:2's, dev:3's, and dev:1's two tries
  CHECK(gSerial.find("Solar panel alert for dev:1 not sent") != std::string::npos);
  CHECK(panelOf("dev:1").owed == panelday::OWED_DROP && panelOf("dev:2").owed == 0 && panelOf("dev:3").owed == 0);
  CHECK(gWrites == writes + 1 && !gPanelDaysDirty);
  {
    const std::string text = fileText();
    CHECK(text.find("{\"c\":\"dev:1\",\"pd\":[2,829,0,1797062400,1,") != std::string::npos);
    CHECK(text.find("{\"c\":\"dev:2\",\"pd\":[2,829,0,1797062400,0,") != std::string::npos);
    CHECK(text.find("{\"c\":\"dev:3\",\"pd\":[2,829,0,1797062400,0,") != std::string::npos);
  }
  // Left alone, it is the one try of each pass, and nothing is written for it.
  for (int pass = 0; pass < 3; ++pass) {
    gMillis += 300000;
    retryOwedPanelAlerts();
  }
  CHECK(gCardRequests == 12 && gEmails.size() == 2 && gWrites == writes + 1);
  // It goes out once it can.
  gCardRefusing.clear();
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 3 && gCardRequests == 13);
  CHECK(!gEmails.empty() && gEmails.back().message.rfind("dev:1: the solar panel is dropping out.", 0) == 0);
  CHECK(panelOf("dev:1").owed == 0 && gWrites == writes + 2);
  // The one that fails is not the first of the table: the pass after it begins after it, and
  // goes round to the clients before it.
  freshServer();
  dropsBegun({"dev:1", "dev:2", "dev:3"});
  gCardRefusing = "dev:2: the solar panel";
  retryOwedPanelAlerts();  // dev:1 goes out, dev:2 is refused
  CHECK(gEmails.size() == 1 && gCardRequests == 3);
  CHECK(panelOf("dev:1").owed == 0 && panelOf("dev:3").owed == panelday::OWED_DROP);
  gMillis += 300000;
  retryOwedPanelAlerts();  // dev:3 first, then round to dev:2
  CHECK(gEmails.size() == 2 && gCardRequests == 6);
  CHECK(!gEmails.empty() && gEmails.back().message.rfind("dev:3: the solar panel is dropping out.", 0) == 0);
  CHECK(panelOf("dev:2").owed == panelday::OWED_DROP && panelOf("dev:3").owed == 0);
  // When none can be sent (the Notecard refuses them all), each pass still makes one try, and
  // the passes take the clients in turn.
  freshServer();
  dropsBegun({"dev:1", "dev:2", "dev:3"});
  for (int pass = 0; pass < 7; ++pass) {
    const char *const want[] = {"dev:1", "dev:2", "dev:3"};
    gMillis += 300000;
    gCardReplies = {CARD_ERR, CARD_ERR};
    gSerial.clear();
    retryOwedPanelAlerts();
    const size_t at = gSerial.find(std::string("Solar panel alert for ") + want[pass % 3] + " not sent");
    CHECK(at != std::string::npos);
    CHECK(gSerial.find("Solar panel alert for", at + 1) == std::string::npos);  // that one alone
  }
  CHECK(gEmails.empty() && gCardRequests == 14);
  // A restart begins the turn at the first client again (the turn is in RAM only).
  restartServer({});
  CHECK(panelOf("dev:1").owed == panelday::OWED_DROP && panelOf("dev:3").owed == panelday::OWED_DROP);
  gMillis += 300000;
  gCardReplies = {CARD_ERR, CARD_ERR};
  gSerial.clear();
  retryOwedPanelAlerts();
  CHECK(gSerial.find("Solar panel alert for dev:1 not sent") != std::string::npos);
  // A client that goes from the table before the one that the next pass begins with: the
  // entries after it move down, and the turn with them, so the pass still begins with that
  // client. One removed at the turn hands it to the client after it, and one after it changes
  // nothing. (Before, a removal before the turn moved it on by one client.) Way 3 has two passes
  // before the removal, so the turn is two clients in. Ways 4 to 6 have three, so the turn is at
  // the last client, and that one is removed: the turn is one past the end, and the next pass
  // begins with the first client, or with one that the table took in at its end before it. In
  // way 6 another client is removed after that, and the turn stays one past the end.
  for (int way = 0; way < 7; ++way) {
    freshServer();
    dropsBegun({"dev:1", "dev:2", "dev:3", "dev:4"});
    gCardRefusing = "the solar panel is dropping out";
    gMillis += 300000;
    gSerial.clear();
    retryOwedPanelAlerts();  // dev:1 is refused: the next pass begins with dev:2
    CHECK(gSerial.find("Solar panel alert for dev:1 not sent") != std::string::npos);
    if (way >= 3) {
      gMillis += 300000;
      gSerial.clear();
      retryOwedPanelAlerts();  // dev:2 is refused: the next pass begins with dev:3
      CHECK(gSerial.find("Solar panel alert for dev:2 not sent") != std::string::npos);
    }
    if (way >= 4) {
      gMillis += 300000;
      gSerial.clear();
      retryOwedPanelAlerts();  // dev:3 is refused: the next pass begins with dev:4, the last
      CHECK(gSerial.find("Solar panel alert for dev:3 not sent") != std::string::npos);
    }
    const char *const gone[] = {"dev:1", "dev:2", "dev:4", "dev:1", "dev:4", "dev:4", "dev:4"};
    const char *const want[] = {"dev:2", "dev:3", "dev:2", "dev:3", "dev:1", "dev:5", "dev:1"};
    CHECK(removePanelClient(gone[way]) && gPanelClientCount == 3 && findPanelClient(gone[way]) == nullptr);
    if (way == 6) {
      CHECK(removePanelClient("dev:2") && gPanelClientCount == 2 && findPanelClient("dev:2") == nullptr);
    }
    if (way == 5) {
      // A client begins to drop out before the next pass: the table takes it in at its end,
      // where the turn is. Its email waits for the pause, and it is owed.
      dropBegins("dev:5", "");
      CHECK(gPanelClientCount == 4 && findPanelClient("dev:5") == &gPanelClients[3]);
      CHECK(panelOf("dev:5").owed == panelday::OWED_DROP);
    }
    gMillis += 300000;
    gSerial.clear();
    retryOwedPanelAlerts();
    const size_t at = gSerial.find(std::string("Solar panel alert for ") + want[way] + " not sent");
    CHECK(at != std::string::npos);
    CHECK(gSerial.find("Solar panel alert for", at + 1) == std::string::npos);  // that one alone
  }
  // A refusal of the table's last client leaves the turn one past the end too: the next pass
  // begins with the first client (way 0), or with a client that the table took in at its end
  // before that pass (way 1), which is the one after the refused client. (A turn that went to the
  // first client at once would leave that one for the end of the pass.)
  for (int way = 0; way < 2; ++way) {
    freshServer();
    dropsBegun({"dev:1", "dev:2", "dev:3", "dev:4"});
    gCardRefusing = "the solar panel is dropping out";
    for (const char *uid : {"dev:1", "dev:2", "dev:3", "dev:4"}) {
      gMillis += 300000;
      gSerial.clear();
      retryOwedPanelAlerts();  // one refused in each pass, dev:4 the last
      const size_t at = gSerial.find(std::string("Solar panel alert for ") + uid + " not sent");
      CHECK(at != std::string::npos);
      CHECK(gSerial.find("Solar panel alert for", at + 1) == std::string::npos);
    }
    if (way == 1) {
      dropBegins("dev:5", "");
      CHECK(gPanelClientCount == 5 && findPanelClient("dev:5") == &gPanelClients[4]);
      CHECK(panelOf("dev:5").owed == panelday::OWED_DROP);
    }
    gMillis += 300000;
    gSerial.clear();
    retryOwedPanelAlerts();
    const char *const want = way == 0 ? "dev:1" : "dev:5";
    const size_t at = gSerial.find(std::string("Solar panel alert for ") + want + " not sent");
    CHECK(at != std::string::npos);
    CHECK(gSerial.find("Solar panel alert for", at + 1) == std::string::npos);  // that one alone
  }

  // The write after a retry that sent the email fails: the alert is not sent again, and the
  // file follows when loop() next writes it.
  freshServer();
  gCardReplies = {CARD_ERR, CARD_ERR};
  dropBegins(kSilas, "Silas");
  gMillis += 300000;
  gWritesToFail = 1;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0 && gPanelDaysDirty);
  CHECK(fileText().rfind(kSilasHead + "1,", 0) == 0);
  gMillis += 300000;
  retryOwedPanelAlerts();
  savePanelDaysIfDirty(false);
  CHECK(gEmails.size() == 1 && !gPanelDaysDirty);
  CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);

  // Another client's report had the file written a little before the retry: the retry writes
  // it at once all the same, and does not leave an alert that is sent as owed in the file,
  // where a restart would send it a second time.
  freshServer();
  gCardReplies = {CARD_ERR, CARD_ERR};
  dropBegins(kSilas, "Silas");
  gMillis += 200000;
  dailyReport("dev:2", "South", kDay0, 700);
  CHECK(!gPanelDaysDirty && fileText().rfind(kSilasHead + "1,", 0) == 0);
  writes = gWrites;
  gMillis += 100000;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0);
  CHECK(gWrites == writes + 1 && !gPanelDaysDirty);
  CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);

  // The clock of millis() wraps between a try and the next (it is 32 bits here, as on the Opta).
  freshServer();
  gMillis = 0xFFFFFFFFUL - 1000;
  gCardReplies = {CARD_ERR, CARD_ERR};
  dropBegins(kSilas, "Silas");
  CHECK(gEmails.empty());
  gMillis += 200000;  // wraps
  CHECK(gMillis == 198999);
  retryOwedPanelAlerts();
  CHECK(gEmails.empty());
  gMillis += 99999;
  retryOwedPanelAlerts();
  CHECK(gEmails.empty() && gCardRequests == 2);
  gMillis += 1;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 1);
  // A try less than five minutes before the wrap is not followed by another until its five
  // minutes are over, on either side of the wrap.
  freshServer();
  gMillis = 0xFFFFFFFFUL - 200000;
  gCardReplies = {CARD_ERR, CARD_ERR};
  dropBegins(kSilas, "Silas");
  CHECK(gCardRequests == 2);
  gMillis += 1000;
  retryOwedPanelAlerts();
  gMillis += 198000;
  retryOwedPanelAlerts();
  CHECK(gMillis == 0xFFFFFFFFUL - 1000);
  gMillis += 2000;    // wraps
  retryOwedPanelAlerts();
  gMillis += 98999;
  retryOwedPanelAlerts();
  CHECK(gEmails.empty() && gCardRequests == 2);
  gMillis += 1;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 1 && gCardRequests == 3);

  // The server is paused, or its Notecard is known not to answer: loop() leaves the alert owed
  // and asks nothing of the Notecard, however long that lasts, and sends it once that is over.
  for (int which = 0; which < 2; ++which) {
    freshServer();
    gCardReplies = {CARD_ERR, CARD_ERR};
    dropBegins(kSilas, "Silas");
    CHECK(gCardRequests == 2);
    if (which == 0) {
      gPaused = true;
    } else {
      gNotecardAvailable = false;
    }
    for (int i = 0; i < 3; ++i) {
      gMillis += 300000;
      retryOwedPanelAlerts();
    }
    CHECK(gEmails.empty() && gCardRequests == 2);
    CHECK(panelOf(kSilas).owed == panelday::OWED_DROP);
    CHECK(fileText().rfind(kSilasHead + "1,", 0) == 0);
    gPaused = false;
    gNotecardAvailable = true;
    retryOwedPanelAlerts();
    CHECK(gEmails.size() == 1 && gCardRequests == 3 && panelOf(kSilas).owed == 0);
    CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);
  }

  // A client that was removed owes nothing.
  freshServer();
  gCardReplies = {CARD_ERR, CARD_ERR};
  dropBegins(kSilas, "Silas");
  CHECK(removeClientMetadata(kSilas));
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK(gEmails.empty() && gCardRequests == 2);
  CHECK(gLiveJ == 0);
}

// Round 24: the email that a panel began to drop out has a message id of its own: the server's id,
// the client's, and the end of the day that began the dropping out (ClientPanel::dropAt). It is
// the same at every try of the email, also after a restart: the file of panel days keeps the day.
// So the bridge sends the email once where a try reached the Notecard and its answers were lost
// (CARD_LOST), within the 6 hours that it remembers an id. Another dropping out is another email,
// with an id of its own.
static void testOwedAlertKeepsItsId() {
  const std::string day8 = std::to_string((unsigned long)(kDay0 + 8UL * kDaySec));
  const std::string want = std::string(kServerUid) + "-drop-dev:860000000000001-" + day8;
  // Both tries of the note.add reach the Notecard, and neither answer comes back: owed, and the
  // retry five minutes on, which the Notecard takes, has the same id.
  freshServer();
  gMillis = 500000;
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  gCardReplies = {CARD_LOST, CARD_LOST};
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gEmails.size() == 2 && panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK(panelOf(kSilas).dropAt == kDay0 + 8UL * kDaySec);
  CHECK(gEmails.size() == 2 && gEmails[0].id == want && gEmails[1].id == want);
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 3 && panelOf(kSilas).owed == 0 && panelOf(kSilas).dropAt == kDay0 + 8UL * kDaySec);
  CHECK(gEmails.size() == 3 && gEmails[2].id == gEmails[0].id && gEmails[2].id == want);
  // The dropping out ends, and begins again: another email, with the day that began it.
  dailyReport(kSilas, "Silas", kDay0 + 9UL * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 10UL * kDaySec, 829);
  CHECK(panelOf(kSilas).usualSunMin == 0 && panelOf(kSilas).dropAt == 0 && gEmails.size() == 3);
  dailyReport(kSilas, "Silas", kDay0 + 11UL * kDaySec, 250);
  dailyReport(kSilas, "Silas", kDay0 + 12UL * kDaySec, 250);
  CHECK(gEmails.size() == 4 && panelOf(kSilas).usualSunMin == 829 && panelOf(kSilas).dropAt == kDay0 + 12UL * kDaySec);
  CHECK(gEmails.size() == 4 &&
        gEmails[3].id == std::string(kServerUid) + "-drop-dev:860000000000001-" +
                             std::to_string((unsigned long)(kDay0 + 12UL * kDaySec)));

  // A restart while the email is owed, after the Notecard took a try and lost its answers: the
  // file has the dropping out with its day, and the retry after the restart has the same id.
  freshServer();
  gMillis = 500000;
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  gCardReplies = {CARD_LOST, CARD_ERR};
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK(fileText().rfind(kSilasHead + "1," + std::to_string((unsigned long)(kDay0 + 8UL * kDaySec)) + ",", 0) == 0);
  restartServer({kSilas});
  CHECK(panelOf(kSilas).owed == panelday::OWED_DROP && panelOf(kSilas).dropAt == kDay0 + 8UL * kDaySec);
  gMillis = 300000;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 2 && panelOf(kSilas).owed == 0);
  CHECK(gEmails.size() == 2 && gEmails[1].id == gEmails[0].id && gEmails[1].id == want);

  // A restart after the email went out, before the file says so (the write after the email
  // failed): the file has the email owed, with the day that began the dropping out, and the try
  // five minutes after the start has the same id.
  freshServer();
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  reportHandled(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  gWritesToFail = 1;
  loopPanels();
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0 && gPanelDaysDirty);
  CHECK(fileText().rfind(kSilasHead + "1," + day8 + ",", 0) == 0);
  restartServer({kSilas});
  CHECK(panelOf(kSilas).strip.size() == 9 && panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK(panelOf(kSilas).dropAt == kDay0 + 8UL * kDaySec);
  gMillis = 300000;
  loopPanels();
  CHECK(gEmails.size() == 2 && panelOf(kSilas).owed == 0);
  CHECK(gEmails.size() == 2 && gEmails[1].id == gEmails[0].id && gEmails[1].id == want);

  // A later day while the email is still owed: the try after its report has the same id, of the
  // day that began the dropping out, not of the newest day.
  freshServer();
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  gCardReplies = {CARD_LOST, CARD_ERR};
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == panelday::OWED_DROP);
  gCardReplies = {CARD_LOST, CARD_ERR};
  gMillis += 300000;
  dailyReport(kSilas, "Silas", kDay0 + 9UL * kDaySec, 250);
  CHECK(gEmails.size() == 2 && panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK(panelOf(kSilas).saidAt == kDay0 + 9UL * kDaySec && panelOf(kSilas).dropAt == kDay0 + 8UL * kDaySec);
  CHECK(gEmails.size() == 2 && gEmails[0].id == want && gEmails[1].id == want);

  // The longest ids the server keeps, of 47 characters each, and a day's end of 10 digits: the id
  // has them whole, 111 characters.
  freshServer();
  strcpy(gServerUid, "dev:8600000000009990000000000000000000000000000");
  const char *const longest = "dev:8600000000000010000000000000000000000000000";
  CHECK(strlen(gServerUid) == 47 && strlen(longest) == 47);
  dropBegins(longest, "Silas");
  CHECK(gEmails.size() == 1 && gEmails[0].id == std::string(gServerUid) + "-drop-" + longest + "-" + day8);
  CHECK(gEmails.size() == 1 && gEmails[0].id.size() == 111);
}

// Round 25: the email's id names this server by its Notecard's device UID (hub.get's "device",
// else card.version's). A start whose Notecard gave none, one that was slow to start, say, would
// have had "server" in its place: a try after a restart that knew the UID would then have another
// id than the tries before it (or the other way round), and the bridge would send the email twice.
// Now the Notecard is asked again at each try while the server has no UID (learnServerUid()), and
// the email waits for it, as one that was not sent.
static void testOwedAlertWaitsForServerUid() {
  const std::string day8 = std::to_string((unsigned long)(kDay0 + 8UL * kDaySec));
  const std::string want = std::string(kServerUid) + "-drop-dev:860000000000001-" + day8;
  const char *const waits =
      "Solar panel alert for dev:860000000000001 waits for this server's device UID, trying again in 5 minutes\n";
  // The review's case: both tries reach the Notecard and their answers are lost, and the start
  // after the restart got no UID from its Notecard.
  freshServer();
  gMillis = 500000;
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  gCardReplies = {CARD_LOST, CARD_LOST};
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gEmails.size() == 2 && gEmails[0].id == want && gEmails[1].id == want);
  CHECK(panelOf(kSilas).owed == panelday::OWED_DROP && gUidLookups == 0);
  restartServer({kSilas});
  gServerUid[0] = '\0';
  gHubDevice.clear();
  gVersionDevice.clear();
  gCardRequests = 0;
  gMillis = 300000;
  gCardTrace.clear();
  retryOwedPanelAlerts();
  // Not tried: the Notecard was asked for its UID, by hub.get and then by card.version, and gave
  // none. The email is still owed, in the file too. The Notecard library waits up to 30 seconds
  // for the answer to either request, and loop() kicked the watchdog only before them: it is
  // kicked before each, and after the last (the twenty-sixth review).
  CHECK(gEmails.size() == 2 && gCardRequests == 2 && gUidLookups == 2 && gServerUid[0] == '\0');
  CHECK_TEXT(gCardTrace, "kick hub.get kick card.version kick ");
  CHECK(panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK(fileText().rfind(kSilasHead + "1," + day8 + ",", 0) == 0);
  CHECK(gSerial.find(waits) != std::string::npos);
  // As after a refusal, no pass for 5 minutes.
  gMillis += 299999;
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 2 && gEmails.size() == 2);
  // The Notecard gives its UID now: the server keeps it, and the email goes with the id of the
  // tries before the restart.
  gHubDevice = kServerUid;
  gMillis += 1;
  gCardTrace.clear();
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 3 && gEmails[2].id == want && panelOf(kSilas).owed == 0);
  CHECK(strcmp(gServerUid, kServerUid) == 0 && gUidLookups == 3 && gCardRequests == 4);
  // hub.get gave it: no card.version, a kick after hub.get, the email's own before its note, and
  // one after the email (testWatchdogKickedAfterAlertEmail()).
  CHECK_TEXT(gCardTrace, "kick hub.get kick kick note.add kick ");
  CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);
  // Known from then on: another client's email asks for no UID.
  gCardTrace.clear();
  dropBegins("dev:2", "");
  CHECK(gEmails.size() == 4 && gEmails[3].id == std::string(kServerUid) + "-drop-dev:2-" + day8);
  CHECK(gUidLookups == 3 && gCardRequests == 5);
  CHECK_TEXT(gCardTrace, "kick note.add kick ");

  // The email that a report begins waits too, at the pass after the report, with the try's time
  // its own. Two clients owe: a pass tries the first, which waits, and no pass follows for five
  // minutes. The next begins with the client after the one that waited.
  freshServer();
  gServerUid[0] = '\0';
  gHubDevice.clear();
  gVersionDevice.clear();
  gMillis = 1000000;
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  reportHandled(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gUidLookups == 0 && gCardRequests == 0 && gCardTrace.empty());  // the report's handler asks nothing
  CHECK(panelOf(kSilas).owed == panelday::OWED_DROP && fileText().rfind(kSilasHead + "1,", 0) == 0);
  loopPanels();
  CHECK(gEmails.empty() && gUidLookups == 2 && gCardRequests == 2 && panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK(findPanelClient(kSilas) != nullptr && findPanelClient(kSilas)->alertTryMillis == 1000000);
  CHECK(gSerial.find(waits) != std::string::npos);
  dropBegins("dev:2", "");
  CHECK(gEmails.empty() && gUidLookups == 2 && panelOf("dev:2").owed == panelday::OWED_DROP);
  gMillis += 300000;
  gSerial.clear();
  retryOwedPanelAlerts();
  CHECK(gEmails.empty() && gUidLookups == 4 && gCardRequests == 4);
  CHECK(gSerial.find("Solar panel alert for dev:2 waits for this server's device UID") != std::string::npos);
  CHECK(gSerial.find("Solar panel alert for dev:860000000000001") == std::string::npos);
  // hub.get fails, and card.version gives the UID: it is kept, and the next pass, which begins
  // with the client after the one that waited (round to the first), sends both.
  gVersionDevice = kServerUid;
  gCardReplies = {CARD_ERR};
  gMillis += 300000;
  gCardTrace.clear();
  retryOwedPanelAlerts();
  CHECK(strcmp(gServerUid, kServerUid) == 0 && gUidLookups == 6);
  CHECK_TEXT(gCardTrace, "kick hub.get kick card.version kick kick note.add kick kick note.add kick ");
  CHECK(gEmails.size() == 2 && panelOf(kSilas).owed == 0 && panelOf("dev:2").owed == 0);
  CHECK(gEmails.size() == 2 && gEmails[0].id == want);
  CHECK(gEmails.size() == 2 && gEmails[1].id == std::string(kServerUid) + "-drop-dev:2-" + day8);
  // A Notecard that does not answer the lookup at all: the email waits as well.
  freshServer();
  gServerUid[0] = '\0';
  gCardReplies = {CARD_SILENT, CARD_SILENT};
  dropBegins(kSilas, "Silas");
  CHECK(gEmails.empty() && gUidLookups == 2 && gServerUid[0] == '\0' && panelOf(kSilas).owed == panelday::OWED_DROP);
  // The start's call, before the watchdog is started (initializeNotecard() passes false), kicks
  // nothing, and keeps the UID it learns.
  gHubDevice.clear();
  gCardTrace.clear();
  CHECK(learnServerUid(false) && strcmp(gServerUid, kServerUid) == 0);
  CHECK_TEXT(gCardTrace, "hub.get card.version ");
  CHECK(gLiveJ == 0);
}

// The twenty-seventh review: sendEmailAlert() kicks the watchdog before each try at its note, and
// the Notecard library waits up to 30 seconds for the answer to a try. What came after the email
// until loop() kicked the watchdog again could outlast its 30 seconds (processNotefile()'s deletion
// of the report, while the email went out from the report's handler). The watchdog is kicked after
// the email, sent or not.
static void testWatchdogKickedAfterAlertEmail() {
  // Sent at the pass after the report that begins the dropping out.
  freshServer();
  gMillis = 1000000;
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  gCardTrace.clear();
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0);
  CHECK_TEXT(gCardTrace, "kick note.add kick ");
  // Refused at both of its tries: the kick comes after the second.
  freshServer();
  gMillis = 1000000;
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  gCardReplies = {CARD_ERR, CARD_ERR};
  gCardTrace.clear();
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gEmails.empty() && panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK_TEXT(gCardTrace, "kick note.add kick note.add kick ");
  // Tried again from loop() and not answered at all (the library's time limit at each try): the
  // same.
  gCardReplies = {CARD_SILENT, CARD_SILENT};
  gMillis += 300000;
  gCardTrace.clear();
  retryOwedPanelAlerts();
  CHECK(gEmails.empty() && panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK_TEXT(gCardTrace, "kick note.add kick note.add kick ");
  // And sent at the next.
  gMillis += 300000;
  gCardTrace.clear();
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0);
  CHECK_TEXT(gCardTrace, "kick note.add kick ");
  CHECK(gLiveJ == 0);
}

// An owed email is tried again by its own last try (the thirteenth review). Before, every try,
// the one that a client's daily report made at once too, set the one time that the retries
// counted from: emails that went out with other clients' reports put off the retry of one that
// was owed, for as long as they came less than 5 minutes apart. Since the thirty-first review the
// email goes out from loop() alone: a client's report makes its email due at once, and the pass
// after the report sends it, unless a refused pass holds every email back for its 5 minutes.
// loop() is called here every half minute.
static void testOwedAlertOwnTime() {
  // The review's case: dev:1's email is refused, and the reports of fifteen other clients begin
  // their dropping out every four minutes for an hour. Each of their emails goes out at the pass
  // after its report, but for the first: its report comes during the pause after dev:1's refusal,
  // and it goes out when the pause is over, ahead of dev:1's (in its turn). dev:1's is tried again
  // 5 minutes after its own try, not after the last of theirs.
  freshServer();
  gMillis = 1000000;
  gCardReplies = {CARD_ERR, CARD_ERR};
  dropBegins("dev:1", "");
  CHECK(gEmails.empty() && gCardRequests == 2 && panelOf("dev:1").owed == panelday::OWED_DROP);
  {
    const uint32_t refused = gMillis;
    uint32_t sentAt = 0;
    int next = 2;
    for (uint32_t t = 30000; t <= 2UL * 3600000UL; t += 30000) {
      gMillis = refused + t;
      if (t % 240000 == 0 && next <= 16) {
        char uid[16];
        snprintf(uid, sizeof(uid), "dev:%d", next++);
        const size_t before = gEmails.size();
        dropBegins(uid, "");
        if (t < 300000) {
          CHECK(panelOf(uid).owed == panelday::OWED_DROP && gEmails.size() == before);  // it waits for the pause
        } else {
          CHECK(panelOf(uid).owed == 0 && gEmails.size() == before + 1);  // its email went out at once
        }
      }
      retryOwedPanelAlerts();
      if (sentAt == 0 && panelOf("dev:1").owed == 0) {
        sentAt = t;
      }
    }
    CHECK(sentAt == 300000);
    if (sentAt != 300000) printf("  dev:1's email went out %u ms after its refusal\n", (unsigned)sentAt);
    CHECK(next == 17 && gEmails.size() == 16 && gCardRequests == 18);
    CHECK(gEmails.size() > 1 && gEmails[0].message.rfind("dev:2: ", 0) == 0 &&
          gEmails[1].message.rfind("dev:1: the solar panel is dropping out.", 0) == 0);
  }

  // A report during the pause after a refused pass makes its client's email due, and it waits for
  // the pause to be over with the others: dev:2's report comes a minute after dev:1's refusal,
  // and the pass at 5 minutes sends both, dev:2's first (the client after the refused one).
  freshServer();
  gMillis = 1000000;
  gCardReplies = {CARD_ERR, CARD_ERR};
  dropBegins("dev:1", "");
  gMillis += 60000;
  dropBegins("dev:2", "");
  CHECK(gCardRequests == 2 && panelOf("dev:1").owed == panelday::OWED_DROP &&
        panelOf("dev:2").owed == panelday::OWED_DROP);
  {
    uint32_t sent1 = 0, sent2 = 0;
    for (uint32_t t = 90000; t <= 900000; t += 30000) {  // from after dev:2's report
      gMillis = 1000000 + t;
      retryOwedPanelAlerts();
      if (sent1 == 0 && panelOf("dev:1").owed == 0) sent1 = t;
      if (sent2 == 0 && panelOf("dev:2").owed == 0) sent2 = t;
    }
    CHECK(sent1 == 300000 && sent2 == 300000);
    if (sent1 != 300000 || sent2 != 300000) printf("  sent at %u and %u ms\n", (unsigned)sent1, (unsigned)sent2);
    CHECK(gCardRequests == 4 && gEmails.size() == 2);
    CHECK(gEmails.size() == 2 && gEmails[0].message.rfind("dev:2: ", 0) == 0 &&
          gEmails[1].message.rfind("dev:1: ", 0) == 0);
  }
  // The same where the report is the refused client's own: its email, due at once, waits for the
  // pause as well, and goes out in its turn.
  freshServer();
  gMillis = 1000000;
  dropsBegun({"dev:1", "dev:2"});
  gCardReplies = {CARD_ERR, CARD_ERR};
  retryOwedPanelAlerts();  // dev:1 refused: the pause, and the turn is past its email
  CHECK(gCardRequests == 2);
  CHECK(turnAt(0, 1));
  gMillis = 1000000 + 100000;
  dailyReport("dev:1", "", kDay0 + 9UL * kDaySec, 240);
  CHECK(gCardRequests == 2 && panelOf("dev:1").owed == panelday::OWED_DROP);
  gMillis = 1000000 + 299999;
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 2);
  gMillis = 1000000 + 300000;
  retryOwedPanelAlerts();  // dev:2, then dev:1
  CHECK(gCardRequests == 4 && gEmails.size() == 2);
  CHECK(gEmails.size() == 2 && gEmails[0].message.rfind("dev:2: ", 0) == 0 &&
        gEmails[1].message.rfind("dev:1: ", 0) == 0);

  // A pass that is refused stops there, and the next comes 5 minutes after it, also for an email
  // that is due before then: each try holds loop() while the Notecard refuses.
  freshServer();
  gMillis = 1000000;
  dropsBegun({"dev:1", "dev:2"});
  CHECK(gCardRequests == 0);
  gCardReplies = {CARD_ERR, CARD_ERR};
  retryOwedPanelAlerts();  // dev:1 refused: dev:2, due as well, waits
  CHECK(gCardRequests == 2 && panelOf("dev:1").owed == panelday::OWED_DROP &&
        panelOf("dev:2").owed == panelday::OWED_DROP);
  for (uint32_t t = 30000; t < 300000; t += 30000) {
    gMillis = 1000000 + t;
    retryOwedPanelAlerts();
  }
  CHECK(gCardRequests == 2);
  gMillis = 1000000 + 300000;
  retryOwedPanelAlerts();  // begins with dev:2, then dev:1
  CHECK(gCardRequests == 4 && gEmails.size() == 2);
  CHECK(gEmails.size() == 2 && gEmails[0].message.rfind("dev:2: ", 0) == 0 &&
        gEmails[1].message.rfind("dev:1: ", 0) == 0);
  // A report does not put its client's email first: once the pause is over, the pass after
  // dev:3's report goes round from the turn, as any pass does.
  freshServer();
  gMillis = 1000000;
  dropsBegun({"dev:1", "dev:2", "dev:3"});
  gCardReplies = {CARD_ERR, CARD_ERR};
  retryOwedPanelAlerts();  // dev:1 refused: the turn is past its email
  CHECK(gCardRequests == 2);
  CHECK(turnAt(0, 1));
  gMillis = 1000000 + 300000;
  dailyReport("dev:3", "", kDay0 + 9UL * kDaySec, 240);
  CHECK(gCardRequests == 5 && gEmails.size() == 3);
  CHECK(gEmails.size() == 3 && gEmails[0].message.rfind("dev:2: ", 0) == 0 &&
        gEmails[1].message.rfind("dev:3: ", 0) == 0 &&
        gEmails[2].message.rfind("dev:1: ", 0) == 0);

  // After a start, the emails that the file owes wait 5 minutes (the Notecard's time to come up),
  // each by its own time, and a client whose report comes in that time has its email due at once:
  // the pass after the report sends it, and passes the others over. Only a refusal moves the turn,
  // so the others keep theirs: dev:2's report at 2 minutes sends its email, and dev:1's and dev:3's
  // go out at 5, dev:1's first.
  freshServer();
  gMillis = 1000000;
  dropsBegun({"dev:1", "dev:2", "dev:3"});
  restartServer({});
  CHECK(panelOf("dev:1").owed == panelday::OWED_DROP && panelOf("dev:2").owed == panelday::OWED_DROP &&
        panelOf("dev:3").owed == panelday::OWED_DROP && gMillis == 1000);
  gMillis = 120000;
  dailyReport("dev:2", "", kDay0 + 9UL * kDaySec, 240);
  CHECK(gCardRequests == 1 && gEmails.size() == 1 && panelOf("dev:2").owed == 0);
  CHECK(turnAt(0, 0));
  CHECK(panelOf("dev:1").owed == panelday::OWED_DROP && panelOf("dev:3").owed == panelday::OWED_DROP);
  for (uint32_t t = 150000; t < 300000; t += 30000) {
    gMillis = t;
    retryOwedPanelAlerts();
  }
  CHECK(gCardRequests == 1);
  gMillis = 300000;
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 3 && gEmails.size() == 3);
  CHECK(gEmails.size() == 3 && gEmails[1].message.rfind("dev:1: ", 0) == 0 &&
        gEmails[2].message.rfind("dev:3: ", 0) == 0);
  // Where a pass passes a client over and is refused at one after it, the turn goes past the
  // refused email: the client passed over comes after the clients that the pass did not reach.
  // Here the pass after dev:2's report at 2 minutes passes dev:1 over and is refused at dev:2,
  // and the pass at 7 minutes begins with dev:3, then dev:1 and dev:2.
  freshServer();
  gMillis = 1000000;
  dropsBegun({"dev:1", "dev:2", "dev:3"});
  restartServer({});
  gMillis = 120000;
  gCardReplies = {CARD_ERR, CARD_ERR};
  dailyReport("dev:2", "", kDay0 + 9UL * kDaySec, 240);
  CHECK(gCardRequests == 2 && gEmails.empty());
  CHECK(turnAt(1, 1));
  gMillis = 419999;
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 2);
  gMillis = 420000;
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 5 && gEmails.size() == 3);
  CHECK(gEmails.size() == 3 && gEmails[0].message.rfind("dev:3: ", 0) == 0 &&
        gEmails[1].message.rfind("dev:1: ", 0) == 0 &&
        gEmails[2].message.rfind("dev:2: ", 0) == 0);

  // Across millis() coming round: refused 6 minutes before, tried again 5 minutes after, a
  // minute before it comes round; and one refused a minute before it comes round is tried 4
  // minutes after.
  for (int way = 0; way < 2; ++way) {
    freshServer();
    const uint32_t refused = way == 0 ? 0xFFFFFFFFu - 359999u : 0xFFFFFFFFu - 59999u;
    gMillis = refused;
    gCardReplies = {CARD_ERR, CARD_ERR};
    dropBegins("dev:1", "");
    gMillis = refused + 1000u;
    retryOwedPanelAlerts();
    CHECK(gCardRequests == 2);
    gMillis = refused + 299999u;
    retryOwedPanelAlerts();
    CHECK(gCardRequests == 2 && panelOf("dev:1").owed == panelday::OWED_DROP);
    gMillis = refused + 300000u;
    retryOwedPanelAlerts();
    CHECK(gCardRequests == 3 && panelOf("dev:1").owed == 0);
  }

  // The pause after a refused pass is 5 minutes to the millisecond, also across millis() coming
  // round, and a pass after it begins with the client after the refused one.
  for (int way = 0; way < 2; ++way) {
    freshServer();
    const uint32_t start = way == 0 ? 1000000u : 0xFFFFFFFFu - 400000u;
    gMillis = start;
    dropsBegun({"dev:1", "dev:2"});
    gMillis = start + 300000u;
    gCardReplies = {CARD_ERR, CARD_ERR};
    retryOwedPanelAlerts();  // dev:1 refused
    CHECK(gCardRequests == 2);
    for (const uint32_t t : {301000u, 399999u, 400001u}) {  // in the second way, before millis() comes round and after it
      gMillis = start + t;
      retryOwedPanelAlerts();
    }
    CHECK(gCardRequests == 2);
    gMillis = start + 599999u;
    retryOwedPanelAlerts();
    CHECK(gCardRequests == 2);
    gMillis = start + 600000u;
    retryOwedPanelAlerts();
    CHECK(gCardRequests == 4 && gEmails.size() == 2);
    CHECK(gEmails.size() == 2 && gEmails[0].message.rfind("dev:2: ", 0) == 0);
  }

  // A removal moves each client's time of its last try with it. dev:1's email went out; the
  // file owes dev:2's and dev:3's, and after a start dev:3's report makes its email due at once.
  // dev:1 is removed before loop()'s next pass: the pass sends dev:3's, and dev:2's goes out 5
  // minutes after the start.
  freshServer();
  gMillis = 1000000;
  dropsBegun({"dev:1", "dev:2", "dev:3"});
  gCardReplies = {CARD_OK, CARD_ERR, CARD_ERR};
  retryOwedPanelAlerts();  // dev:1 sent, dev:2 refused
  CHECK(gEmails.size() == 1 && panelOf("dev:1").owed == 0);
  restartServer({});
  gMillis = 120000;
  reportHandled("dev:3", "", kDay0 + 9UL * kDaySec, 240);
  CHECK(removePanelClient("dev:1") && gPanelClientCount == 2 && findPanelClient("dev:2") == &gPanelClients[0] &&
        findPanelClient("dev:3") == &gPanelClients[1]);
  CHECK(gPanelClients[0].alertTryMillis == 0 &&
        gPanelClients[1].alertTryMillis == (uint32_t)(120000UL - PANEL_ALERT_RETRY_MS));
  loopPanels();
  CHECK(gEmails.size() == 2 && panelOf("dev:3").owed == 0 && panelOf("dev:2").owed == panelday::OWED_DROP);
  gMillis = 299999;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 2);
  gMillis = 300000;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 3 && panelOf("dev:2").owed == 0);

  // The pause after a refused pass ends with its 5 minutes, for good: when millis() comes round to
  // the time of that refusal again, 49.7 days later, an email that is due then is not held back.
  freshServer();
  gMillis = 1000000;
  gCardReplies = {CARD_ERR, CARD_ERR};
  dropBegins("dev:1", "");
  gMillis = 1000000 + 300000;
  gCardReplies = {CARD_ERR, CARD_ERR};
  retryOwedPanelAlerts();  // a refused pass
  CHECK(gCardRequests == 4);
  gMillis = 1000000 + 600000;
  retryOwedPanelAlerts();  // the pause is over: dev:1 goes out
  CHECK(gCardRequests == 5 && panelOf("dev:1").owed == 0);
  gMillis = 1000000 + 300000 + 30000;  // millis() has come round: half a minute after that refusal's time
  dropBegins("dev:2", "");
  CHECK(gCardRequests == 6 && panelOf("dev:2").owed == 0);

  // The pause after a refused pass runs out also while the server is paused, or while its
  // Notecard is known not to answer, so that it holds nothing back when millis() comes round to
  // the refusal's time again: dev:2's email, due by its own time, goes out at once. (dev:1's own
  // time, that of the refused pass, comes round with it: its email waits 5 minutes from there,
  // as it would have 49.7 days before.)
  for (int way = 0; way < 2; ++way) {
    freshServer();
    gMillis = 1000000;
    dropsBegun({"dev:1", "dev:2"});
    gMillis = 1000000 + 300000;
    gCardReplies = {CARD_ERR, CARD_ERR};
    retryOwedPanelAlerts();  // dev:1 refused: no pass until 10 minutes
    CHECK(gCardRequests == 2);
    CHECK(turnAt(0, 1));
    if (way == 0) {
      gPaused = true;
    } else {
      gNotecardAvailable = false;
    }
    for (uint32_t t = 330000; t <= 900000; t += 30000) {
      gMillis = 1000000 + t;
      retryOwedPanelAlerts();
    }
    CHECK(gCardRequests == 2);
    gMillis = 1000000 + 300000 + 60000;  // 49.7 days on: a minute after the refusal's time
    gPaused = false;
    gNotecardAvailable = true;
    retryOwedPanelAlerts();
    CHECK(gCardRequests == 3 && panelOf("dev:2").owed == 0 && panelOf("dev:1").owed == panelday::OWED_DROP);
    gMillis = 1000000 + 599999;
    retryOwedPanelAlerts();
    CHECK(gCardRequests == 3);
    gMillis = 1000000 + 600000;
    retryOwedPanelAlerts();
    CHECK(gCardRequests == 4 && panelOf("dev:1").owed == 0);
  }

  // A pass that sends an email and is then refused holds the passes back as well: dev:3's email,
  // due, is not tried at loop()'s next pass, but 5 minutes after the refusal.
  freshServer();
  gMillis = 1000000;
  dropsBegun({"dev:1", "dev:2", "dev:3"});
  gCardReplies = {CARD_OK, CARD_ERR, CARD_ERR};
  retryOwedPanelAlerts();  // dev:1 sent, dev:2 refused
  CHECK(gCardRequests == 3 && gEmails.size() == 1);
  CHECK(turnAt(1, 1));
  gCardReplies = {CARD_ERR, CARD_ERR};
  gMillis = 1000000 + 1;
  retryOwedPanelAlerts();
  CHECK(gCardRequests == 3);
  gCardReplies.clear();
  gMillis = 1000000 + 300000;
  retryOwedPanelAlerts();  // dev:3, then dev:2
  CHECK(gCardRequests == 5 && gEmails.size() == 3);
  CHECK(gEmails.size() == 3 && gEmails[1].message.rfind("dev:3: ", 0) == 0 && gEmails[2].message.rfind("dev:2: ", 0) == 0);

  // A full table that takes a new client in the place of a quiet one leaves the turn where it is,
  // whether that place is before the turn or after it: the next pass still begins with the email
  // after the refused one. Here dev:3's email is refused (the turn is past it, and the next client
  // is dev:4), and dev:21 takes the place of dev:1, dev:4 or dev:6, quiet for nine days.
  for (const int at : {0, 3, 5}) {
    freshServer();
    gMillis = 1000000;
    for (int k = 1; k <= 20; ++k) {
      char uid[16];
      snprintf(uid, sizeof(uid), "dev:%d", k);
      if (k == 3 || k == 5) {
        for (int d = 0; d < 7; ++d) dailyReport(uid, "", kDay0 + (uint32_t)d * kDaySec, 829);
        dailyReport(uid, "", kDay0 + 7UL * kDaySec, 266);
      } else {
        dailyReport(uid, "", k - 1 == at ? kDay0 : kDay0 + 8UL * kDaySec, 829);
      }
    }
    reportHandled("dev:3", "", kDay0 + 8UL * kDaySec, 250);
    reportHandled("dev:5", "", kDay0 + 8UL * kDaySec, 250);
    CHECK(gPanelClientCount == 20 && gCardRequests == 0);
    gMillis = 1000000 + 300000;
    gCardReplies = {CARD_ERR, CARD_ERR};
    retryOwedPanelAlerts();  // dev:3 refused: the turn is past its email
    CHECK(gCardRequests == 2);
    CHECK(turnAt(2, 1));
    dailyReport("dev:21", "", kDay0 + 9UL * kDaySec, 829);
    CHECK(gPanelClientCount == 20 && findPanelClient("dev:21") == &gPanelClients[at]);
    CHECK(turnAt(2, 1));
    gMillis = 1000000 + 600000;
    retryOwedPanelAlerts();  // dev:5, then round to dev:3
    CHECK(gCardRequests == 4 && gEmails.size() == 2);
    CHECK(gEmails.size() == 2 && gEmails[0].message.rfind("dev:5: ", 0) == 0 && gEmails[1].message.rfind("dev:3: ", 0) == 0);
  }
}

// The contacts as the email alert reads them since the merge of master (PR 344): its
// readContactsConfig(), which answers what it found, and loadContactsConfig() for the callers that
// only read. An alert owes its email when the contacts are there and could not be read just now
// (UNREAD), which is not the same as there being none (NONE) or a file of no use (DAMAGED).
// (PR 340 had a loadContactsConfig(doc, &unread) of its own for this; master's reader answers
// the same question for every caller, and its own suites test it in full.)
static void testContactsRead() {
  freshServer();
  {
    JsonDocument doc;
    CHECK(readContactsConfig(doc) == TANKALARM_STORED_READ);
    CHECK_TEXT(doc["emailAlertRecipients"][0] | "", "c1");
    CHECK_TEXT(doc["contacts"][0]["email"] | "", "ops@example.com");
    JsonDocument plain;
    CHECK(loadContactsConfig(plain));                        // as every other caller asks
    CHECK_TEXT(plain["emailAlertRecipients"][0] | "", "c1");
    CHECK(gOpenFiles == 0);
  }
  // No file: there are no contacts, and that is not a failure to read them.
  setContacts("");
  {
    JsonDocument doc;
    CHECK(readContactsConfig(doc) == TANKALARM_STORED_NONE && !doc.overflowed());
    CHECK(!loadContactsConfig(doc));
    // The look finds no file, and the open after it fails without saying "not there": one of the
    // two is wrong, so the contacts are not known. The next try finds none.
    for (int way = 0; way < 2; ++way) {
      noFaults();
      gOpensToFail = 1;
      gOpenErrno = way == 0 ? 0 : EIO;                       // fopen() does not say why, or says something else
      CHECK(readContactsConfig(doc) == TANKALARM_STORED_UNREAD && doc.isNull());
      CHECK(gOpensToFail == 0 && gOpenFiles == 0);
      noFaults();
      CHECK(readContactsConfig(doc) == TANKALARM_STORED_NONE);
    }
    noFaults();
  }
  // A file that is there and does not open, or that no look can tell of: the contacts are not
  // known.
  setContacts(kContactsOne);
  for (int way = 0; way < 3; ++way) {
    noFaults();
    if (way == 0) {         // the open fails, and says why
      gOpensToFail = 1;
    } else if (way == 1) {  // the open fails, and does not say why
      gOpensToFail = 1;
      gOpenErrno = 0;
    } else {                // the look fails: nothing is opened
      gStatErrno = EIO;
    }
    JsonDocument doc;
    errno = ENOENT;         // an older one, which is not about this file
    CHECK(readContactsConfig(doc) == TANKALARM_STORED_UNREAD && doc.isNull());
    CHECK(gOpenFiles == 0);
    noFaults();
    CHECK(readContactsConfig(doc) == TANKALARM_STORED_READ);  // and it reads at the next try
  }
  noFaults();
  // An empty file is none; one that is cut off is of no use (damaged): both are what they are at
  // every try, and no failure to read.
  {
    FILE *fp = fopen(hostPath(kContactsFile).c_str(), "wb");
    CHECK(fp != nullptr);
    if (fp) fclose(fp);
    JsonDocument doc;
    CHECK(readContactsConfig(doc) == TANKALARM_STORED_NONE && !doc.overflowed());
    CHECK(gOpenFiles == 0);
  }
  setContacts("{\"contacts\":[{\"id\":\"c1\",");
  {
    JsonDocument doc;
    CHECK(readContactsConfig(doc) == TANKALARM_STORED_DAMAGED && doc.isNull());
    CHECK(gOpenFiles == 0);
  }
  // One larger than the reader takes is not read (master's rule: it is there, and not read whole).
  {
    const std::string padded = std::string(kContactsOne) + std::string(32768 - strlen(kContactsOne), ' ');
    setContacts((padded + " ").c_str());                     // 32769 bytes
    JsonDocument doc;
    CHECK(readContactsConfig(doc) == TANKALARM_STORED_UNREAD);
    CHECK(gOpenFiles == 0);
    setContacts(padded.c_str());                             // 32768 bytes: read
    CHECK(readContactsConfig(doc) == TANKALARM_STORED_READ);
    CHECK_TEXT(doc["emailAlertRecipients"][0] | "", "c1");
    CHECK(gOpenFiles == 0);
  }
  // Its size cannot be told, or it cannot be put back to its start: not read, and not "none".
  setContacts(kContactsOne);
  for (int way = 0; way < 3; ++way) {
    // 0: the seek to its end fails, and the one back; 1: the one back to its start alone;
    // 2: the one to its end alone
    gSeeksToFail = 1;
    gSeeksThatWork = way == 1 ? 1 : 0;
    gSeekFails = way == 2 ? 1 : -1;
    JsonDocument doc;
    CHECK(readContactsConfig(doc) == TANKALARM_STORED_UNREAD);
    CHECK(gSeeksToFail == 0 && gOpenFiles == 0);
    noFaults();
  }
  // No memory for the file's text: not read, and the file is closed.
  gMallocsToFail = 1;
  {
    JsonDocument doc;
    CHECK(readContactsConfig(doc) == TANKALARM_STORED_UNREAD);
    CHECK(gMallocsToFail == 0 && gOpenFiles == 0);
  }
  // A read error, at once or part of the way, or a file that ends before its size is read:
  // part of the file is not the file. It would read as damaged, or as fewer contacts.
  for (int way = 0; way < 3; ++way) {
    if (way == 0) {
      gReadsToFail = 1;
      gReadFailAfter = 0;
    } else if (way == 1) {
      gReadsToFail = 1;
      gReadFailAfter = 40;
    } else {
      gSizeLie = 5;
    }
    JsonDocument doc;
    CHECK(readContactsConfig(doc) == TANKALARM_STORED_UNREAD);
    CHECK(gReadsToFail == 0 && gSizeLie == 0 && gOpenFiles == 0);
    CHECK(doc.isNull());                                     // nothing of the part that was read
    noFaults();
  }
  // No memory for the document: that is no reading of the contacts either.
  heapLeft(0);
  {
    JsonDocument doc;
    CHECK(readContactsConfig(doc) == TANKALARM_STORED_UNREAD);
    CHECK(gOpenFiles == 0);
  }
  heapLeft(-1);
  // With the copy of them in memory (after a save), the file is not read, whatever became of it.
  gContactsCache = kContactsOne;
  gContactsCacheValid = true;
  setContacts("");
  {
    JsonDocument doc;
    const int opens = gOpens;
    CHECK(readContactsConfig(doc) == TANKALARM_STORED_READ && gOpens == opens);
    CHECK_TEXT(doc["emailAlertRecipients"][0] | "", "c1");
  }
  freshServer();
}

// sendEmailAlert() itself: what it gives back, and what it says of a failure.
static void testEmailAlertResult() {
  freshServer();
  bool failed = true;
  // Sent.
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 1 && !failed);
  CHECK(gEmails.size() == 1 && gCardRequests == 1);
  CHECK(sendEmailAlert("Subject", "Message") == 1);          // nobody asks
  // Nothing to send.
  failed = true;
  CHECK(sendEmailAlert("Subject", "", nullptr, &failed) == 0 && !failed);
  failed = true;
  CHECK(sendEmailAlert("Subject", nullptr, nullptr, &failed) == 0 && !failed);
  CHECK(sendEmailAlert("Subject", "") == 0);
  // Nobody to send it to.
  setContacts("");
  failed = true;
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 0 && !failed);
  setContacts("{\"contacts\":[{\"id\":\"c1\",\"email\":\"ops@example.com\"}],\"emailAlertRecipients\":[\"c9\"]}");
  failed = true;
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 0 && !failed);
  CHECK(gCardRequests == 2);
  // No memory to read the contacts' file: that is not "nobody", and worth another try.
  setContacts(kContactsOne);
  gMallocsToFail = 1;
  failed = false;
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 0 && failed);
  CHECK(gMallocsToFail == 0 && gOpenFiles == 0 && gCardRequests == 2);
  gMallocsToFail = 1;
  CHECK(sendEmailAlert("Subject", "Message") == 0);          // nobody asks: no different
  CHECK(gMallocsToFail == 0 && gOpenFiles == 0 && gCardRequests == 2);
  // The contacts' file is there and did not open, or did not read: not "nobody" either.
  gOpensToFail = 1;
  failed = false;
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 0 && failed);
  gReadsToFail = 1;
  gReadFailAfter = 5;
  failed = false;
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 0 && failed);
  gOpensToFail = 1;
  CHECK(sendEmailAlert("Subject", "Message") == 0);          // nobody asks: no different
  CHECK(gOpensToFail == 0 && gReadsToFail == 0 && gOpenFiles == 0 && gCardRequests == 2);
  // The contacts are in the cache alone (saved, and the file gone since), and there is no memory
  // to read them from it: the document says so, and that is not "nobody" either.
  gContactsCache = kContactsOne;
  gContactsCacheValid = true;
  setContacts("");
  heapLeft(0);
  failed = false;
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 0 && failed);
  heapLeft(-1);
  failed = true;
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 1 && !failed);  // with memory, from the cache
  CHECK(gCardRequests == 3 && gEmails.size() == 3);
  gEmails.pop_back();
  gCardRequests = 2;
  gContactsCache.clear();
  gContactsCacheValid = false;
  setContacts(kContactsOne);
  // No memory for the list of recipients (an Arduino String, which then stays empty without a
  // word): there was someone to send to, so that is not "nobody" either.
  gStrAllFail = 1;
  failed = false;
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 0 && failed);
  CHECK(sendEmailAlert("Subject", "Message") == 0);          // nobody asks: no different
  CHECK(gCardRequests == 2);
  // ... which it is when the only contact has opted out, with or without that memory.
  setContacts("{\"contacts\":[{\"id\":\"c1\",\"email\":\"ops@example.com\"}],\"emailAlertRecipients\":[\"c1\"],"
              "\"optedOut\":[\"ops@example.com\"]}");
  failed = true;
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 0 && !failed);
  gStrAllFail = 0;
  failed = true;
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 0 && !failed);
  CHECK(gCardRequests == 2);
  // Too large for the buffer (2304 bytes since the battery's alerts): another try would not change
  // that.
  setContacts(kContactsOne);
  const std::string huge(2400, 'x');
  failed = true;
  CHECK(sendEmailAlert("Subject", huge.c_str(), nullptr, &failed) == 0 && !failed);
  CHECK(gCardRequests == 2);
  // The Notecard does not take it: twice an error, twice no answer, one of each.
  const CardReply kRefusals[3][2] = {{CARD_ERR, CARD_ERR}, {CARD_SILENT, CARD_SILENT}, {CARD_SILENT, CARD_ERR}};
  for (int i = 0; i < 3; ++i) {
    gCardReplies = {kRefusals[i][0], kRefusals[i][1]};
    failed = false;
    CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 0 && failed);
    gCardReplies = {kRefusals[i][0], kRefusals[i][1]};
    CHECK(sendEmailAlert("Subject", "Message") == 0);        // nobody asks: no different
  }
  CHECK(gEmails.size() == 2);
  // The second try takes it.
  gCardReplies = {CARD_ERR};
  failed = true;
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 1 && !failed);
  CHECK(gEmails.size() == 3);
  // Out of memory at each allocation in turn: never an email without its parts, and a failure
  // that is told as one, until the memory suffices. The message id is the last of them: for this
  // caller, which tries again, memory that ran out there is a failure too, and its next try sends
  // the email whole, id and all (the review's eighteenth round).
  const std::string::size_type npos = std::string::npos;
  const char *const kIdLacked = "WARNING: out of memory for an email alert's message id - sent without it\n";
  const char *const kIdRetried = "ERROR: out of memory for an email alert's message id - not sent, to be tried again\n";
  int sent = 0;
  int failures = 0;
  int withoutId = 0;
  int idRetried = 0;
  long idRun = -1;
  for (long left = 0; left < 200; ++left) {
    gEmails.clear();
    gSerial.clear();
    heapLeft(left);
    failed = false;
    const uint8_t queued = sendEmailAlert("Subject", "Message of the alert", nullptr, &failed);
    heapLeft(-1);
    if (queued == 1) {
      ++sent;
      CHECK(!failed && gEmails.size() == 1);
      CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].message, "Message of the alert");
      CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].subject, "Subject");
      CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].to, "ops@example.com");
      if (!gEmails.empty() && !gEmails[0].idInBody) {
        ++withoutId;
      } else {
        CHECK(!gEmails.empty() && !gEmails[0].id.empty() && gSerial.find("message id") == npos);
      }
    } else {
      ++failures;
      CHECK(failed && gEmails.empty());
      CHECK(sent == 0);  // once the memory suffices it keeps sufficing
      if (gSerial.find(kIdRetried) != npos) {
        ++idRetried;
        idRun = left;
      }
    }
  }
  CHECK(sent > 150 && failures >= 3 && withoutId == 0 && idRetried == 1);
  CHECK(idRun == failures - 1);  // the last run without the email: the id is the last part
  printf("  (the email alert out of memory: %d runs without the email, all told as failures, %d of them for its message id alone; %d with it, %d of them without its message id)\n",
         failures, idRetried, sent, withoutId);
  // One allocation alone fails, each in turn, for a caller that tries again and for one that
  // does not (a tank alarm's, a battery's). The message id's: the email of the caller that does
  // not try again goes without the id, and the one that does is told of a failure, to send the
  // email whole on its next try. Any other is a failure for both, as above.
  for (int asks = 0; asks < 2; ++asks) {
    int lacked = 0;
    int retried = 0;
    int whole = 0;
    int none = 0;
    for (long left = 0; left < 200; ++left) {
      gEmails.clear();
      gSerial.clear();
      heapLeft(left, 1);
      failed = false;
      const uint8_t queued = asks ? sendEmailAlert("Subject", "Message of the alert", nullptr, &failed)
                                  : sendEmailAlert("Subject", "Message of the alert");
      const bool ranOut = gAlloc.failed > 0;
      heapLeft(-1);
      if (queued == 1) {
        CHECK(!failed && gEmails.size() == 1);
        CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].message, "Message of the alert");
        CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].to, "ops@example.com");
        if (!gEmails.empty() && !gEmails[0].idInBody) {
          ++lacked;
          CHECK(ranOut && gSerial.find(kIdLacked) != npos && asks == 0);
        } else {
          ++whole;
          CHECK(!ranOut && !gEmails.empty() && !gEmails[0].id.empty());
        }
      } else {
        ++none;
        CHECK(ranOut && gEmails.empty());
        CHECK(failed == (asks == 1));  // told as a failure to the caller that tries again
        CHECK(whole == 0);
        if (gSerial.find(kIdRetried) != npos) {
          ++retried;
          CHECK(asks == 1 && gSerial.find(kIdLacked) == npos);
        }
      }
    }
    CHECK(lacked == (asks == 0 ? 1 : 0) && retried == (asks == 1 ? 1 : 0) && whole > 150 && none >= 3);
    if (lacked != (asks == 0 ? 1 : 0) || retried != (asks == 1 ? 1 : 0)) {
      printf("  (one allocation failing, %s: %d runs sent without the id, %d not sent for it)\n",
             asks ? "a caller that tries again" : "nobody asks", lacked, retried);
    }
  }
  CHECK(gLiveJ == 0);
}

// The list that an email goes to: that of the alarms, or the one that the caller names. The emails
// about a client's power go to "adminEmailRecipients" (sendOwedPowerEmails()), and to nobody else.
static void testEmailAlertList() {
  freshServer();
  const char *const kContacts =
      "{\"contacts\":[{\"id\":\"c1\",\"email\":\"ops@example.com\"},{\"id\":\"c2\",\"email\":\"admin@example.com\"},"
      "{\"id\":\"c3\",\"email\":\"second@example.com\"},{\"id\":\"c4\",\"email\":\"out@example.com\"}],"
      "\"emailAlertRecipients\":[\"c1\"],\"adminEmailRecipients\":[\"c2\",\"c4\",\"c3\"],"
      "\"optedOut\":[\"out@example.com\"]}";
  setContacts(kContacts);
  bool failed = true;
  CHECK(sendEmailAlert("Power", "Message", nullptr, &failed, "power-1", "adminEmailRecipients") == 1 && !failed);
  CHECK(gEmails.size() == 1);
  if (gEmails.size() == 1) {
    CHECK_TEXT(gEmails[0].to, "admin@example.com,second@example.com");
    CHECK_TEXT(gEmails[0].id, "power-1");
  }
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 1 && !failed);
  CHECK_TEXT(gEmails.size() == 2 ? gEmails[1].to : "", "ops@example.com");
  // Nobody in the list named, or no such list: the alarms' list does not stand in for it.
  setContacts(kContactsOne);
  failed = true;
  CHECK(sendEmailAlert("Power", "Message", nullptr, &failed, "power-2", "adminEmailRecipients") == 0 && !failed);
  setContacts("{\"contacts\":[{\"id\":\"c1\",\"email\":\"ops@example.com\"}],\"emailAlertRecipients\":[\"c1\"],"
              "\"adminEmailRecipients\":[]}");
  failed = true;
  CHECK(sendEmailAlert("Power", "Message", nullptr, &failed, "power-2", "adminEmailRecipients") == 0 && !failed);
  CHECK(gEmails.size() == 2 && gCardRequests == 2);
  // ... nor does its absence stop an email to the one named.
  setContacts("{\"contacts\":[{\"id\":\"c1\",\"email\":\"ops@example.com\"}],\"adminEmailRecipients\":[\"c1\"]}");
  CHECK(sendEmailAlert("Power", "Message", nullptr, &failed, "power-2", "adminEmailRecipients") == 1 && !failed);
  CHECK_TEXT(gEmails.size() == 3 ? gEmails[2].to : "", "ops@example.com");
  // Contacts that could not be read are not "nobody", for any list.
  setContacts(kContacts);
  gOpensToFail = 1;
  failed = false;
  CHECK(sendEmailAlert("Power", "Message", nullptr, &failed, "power-3", "adminEmailRecipients") == 0 && failed);
  CHECK(gOpensToFail == 0 && gCardRequests == 3);
  freshServer();
}

// The reports of two days reach the server in the wrong order, both within a second, as they may after
// a time without contact: the client's signal is the newer report's, by the reports' own times. Of
// reports without one, from a client whose clock is not set, it is that of the note which reached
// Notehub last.
static void testSignalOfALateReport() {
  const std::string weak = "\"sig\":{\"bars\":1,\"rsrp\":-112},";
  const auto report = [](uint32_t t, const std::string &sig) {
    return "{\"c\":\"dev:1\",\"s\":\"North\",\"t\":" + std::to_string(t) + ",\"p\":0," + sig +
           "\"sensors\":[],\"m\":false}";
  };
  const uint32_t today = kDay0 + kDaySec;
  const double came = today + 30.0;
  const auto bars = []() {
    const ClientMetadata *meta = findClientMetadata("dev:1");
    return meta != nullptr ? (int)meta->signalBars : -99;
  };
  for (int todayWeak = 0; todayWeak <= 1; ++todayWeak) {
    freshServer();
    gNow = came + 10.0;
    dailyNote(report(today, todayWeak != 0 ? weak : "").c_str(), came);
    CHECK(bars() == (todayWeak != 0 ? 1 : -1));
    dailyNote(report(kDay0, todayWeak != 0 ? "" : weak).c_str(), came);
    CHECK(bars() == (todayWeak != 0 ? 1 : -1));
    // The next day's counts again.
    gNow += kDaySec;
    dailyNote(report(today + kDaySec, todayWeak != 0 ? "" : weak).c_str(), came + kDaySec);
    CHECK(bars() == (todayWeak != 0 ? -1 : 1));

    freshServer();
    gNow = came + 10.0;
    dailyNote(report(0, todayWeak != 0 ? weak : "").c_str(), came);
    dailyNote(report(0, todayWeak != 0 ? "" : weak).c_str(), came - 5.0);
    CHECK(bars() == (todayWeak != 0 ? 1 : -1));
    dailyNote(report(0, todayWeak != 0 ? "" : weak).c_str(), came + 5.0);
    CHECK(bars() == (todayWeak != 0 ? -1 : 1));
  }
  freshServer();
}

// The alert email's list of recipients when the memory for it runs short (the review's sixth
// round). The list is an Arduino String, here the Opta core's own. Before, an address there was
// no memory for was left out without a word (String's += does not say), the email went to the
// rest and counted as sent, and the others never got it.
static const char *const kContactsThree =
    "{\"contacts\":[{\"id\":\"c1\",\"email\":\"ops@example.com\"},{\"id\":\"c2\",\"email\":\"second@example.com\"},"
    "{\"id\":\"c3\",\"email\":\"third.person@example.com\"}],\"emailAlertRecipients\":[\"c1\",\"c2\",\"c3\"]}";
static const char *const kAllThree = "ops@example.com,second@example.com,third.person@example.com";
// Whether `to` is whole addresses of kContactsThree, in their order and each at most once:
// not half an address, and not two run together. `count`: how many.
static bool wholeAddressesOnly(const std::string &to, int *count) {
  static const char *const kOrder[3] = {"ops@example.com", "second@example.com", "third.person@example.com"};
  *count = 0;
  if (to.empty()) return true;
  size_t from = 0;
  int next = 0;
  for (;;) {
    const size_t comma = to.find(',', from);
    const std::string one = to.substr(from, comma == std::string::npos ? std::string::npos : comma - from);
    while (next < 3 && one != kOrder[next]) ++next;
    if (next == 3) return false;
    ++next;
    ++*count;
    if (comma == std::string::npos) return true;
    from = comma + 1;
  }
}

// sendEmailAlert()'s message id (round 24): the caller's, where it gives one, and else one made
// for the email (here "srv-" and a count), also for an empty one.
static void testEmailAlertId() {
  freshServer();
  bool failed = true;
  const char *const given = "dev:860000000099999-drop-dev:1-1796371200";
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 1 && !failed);
  const int made = gEmailIds;
  CHECK(gEmails.size() == 1 && gEmails[0].id == "srv-" + std::to_string(made) && gEmails[0].idInBody);
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed, given) == 1 && !failed);
  CHECK(gEmails.size() == 2 && gEmails[1].id == given && gEmails[1].idInBody && gEmailIds == made);
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed, "") == 1 && !failed);
  CHECK(gEmails.size() == 3 && gEmails[2].id == "srv-" + std::to_string(made + 1));
  CHECK(sendEmailAlert("Subject", "Message", nullptr, nullptr, given) == 1);  // nobody asks
  CHECK(gEmails.size() == 4 && gEmails[3].id == given && gEmailIds == made + 1);
  CHECK(sendEmailAlert("Subject", "Message") == 1);
  CHECK(gEmails.size() == 5 && gEmails[4].id == "srv-" + std::to_string(made + 2));
  CHECK(gLiveJ == 0);
}

static void testEmailRecipients() {
  const std::string::size_type npos = std::string::npos;
  const char *const kCut = "ERROR: out of memory for the list of email alert recipients\n";
  freshServer();
  setContacts(kContactsThree);
  bool failed = true;
  // With the memory for it: one email, to all three.
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 1 && !failed);
  CHECK(gEmails.size() == 1 && gCardRequests == 1);
  CHECK_TEXT(gEmails.empty() ? "" : gEmails.back().to, kAllThree);
  CHECK(!gTransmissions.empty() && gTransmissions.back().detail.rfind("3 recipient(s): Message", 0) == 0);
  CHECK(gSerial.find("Email alert dispatched to 3 recipient(s): Message\n") != npos && gSerial.find(kCut) == npos);
  const long growths = gStrCalls;  // the growths of Strings that one send asks for
  CHECK(growths == 4 && gStrFailed == 0);  // the list as it is made, and once for each address

  // The Strings' heap refuses: one growth, each in turn; two in a row; every one from each on;
  // and every growth past a size, for every size up to the whole list's.
  struct Way {
    long left, failing, maxBytes;
  };
  std::vector<Way> ways;
  for (long n = 0; n <= growths; ++n) {
    ways.push_back({n, 1, -1});
    ways.push_back({n, 2, -1});
    ways.push_back({n, -1, -1});
  }
  for (long bytes = 0; bytes <= (long)strlen(kAllThree) + 2; ++bytes) ways.push_back({-1, -1, bytes});
  int notSent = 0, toAll = 0, toSome = 0, toNone = 0;
  for (const Way &way : ways) {
    // A caller that tries again (the panel's alert), and one that does not (a tank's alarm).
    for (int asks = 0; asks < 2; ++asks) {
      gEmails.clear();
      gTransmissions.clear();
      gSerial.clear();
      gCardRequests = 0;
      stringsWork();
      gStrLeft = way.left;
      gStrFailing = way.failing;
      gStrMaxBytes = way.maxBytes;
      failed = false;
      const uint8_t queued =
          asks == 0 ? sendEmailAlert("Subject", "Message", nullptr, &failed) : sendEmailAlert("Subject", "Message");
      const long refused = gStrFailed;
      stringsWork();
      CHECK(gLiveJ == 0 && gOpenFiles == 0);
      CHECK(gEmails.size() == (size_t)queued && gCardRequests == (int)queued && gNotesMisfiled == 0);
      const std::string to = gEmails.empty() ? "" : gEmails.back().to;
      int count = 0;
      CHECK(wholeAddressesOnly(to, &count));
      if (queued == 1) {
        // What the log says went out is what the list holds.
        char want[32];
        snprintf(want, sizeof(want), "%d recipient(s): ", count);
        CHECK(count >= 1 && !gTransmissions.empty() && gTransmissions.back().detail.rfind(want, 0) == 0);
      }
      if (asks == 0) {
        // To all of them, or to nobody and told as a failure: the caller tries again, and a
        // list with part of them, once sent, would never be made whole.
        if (queued == 1) {
          CHECK(!failed && to == kAllThree && gSerial.find(kCut) == npos);
          ++toAll;
        } else {
          CHECK(failed && refused > 0 && gSerial.find(kCut) != npos);
          ++notSent;
        }
      } else if (queued == 1 && to != kAllThree) {
        // Nobody tries again: it goes to those there was memory for, which is said.
        CHECK(refused > 0 && gSerial.find(kCut) != npos);
        ++toSome;
      } else if (queued == 0) {
        CHECK(refused > 0 && gSerial.find(kCut) != npos);
        ++toNone;
      } else {
        CHECK(gSerial.find(kCut) == npos);
      }
    }
  }
  CHECK(notSent >= 40 && toAll >= 5 && toSome >= 30 && toNone >= 5);
  printf("  (the alert email's recipients out of memory, %zu ways: with a caller that tries again %d not sent and %d to all "
         "three; without one %d to those there was memory for and %d to nobody)\n",
         ways.size(), notSent, toAll, toSome, toNone);

  // Which address is left out, said exactly: the second one's growth is refused.
  gEmails.clear();
  gStrLeft = 2;
  gStrFailing = 1;
  CHECK(sendEmailAlert("Subject", "Message") == 1);
  stringsWork();
  CHECK_TEXT(gEmails.empty() ? "" : gEmails.back().to, "ops@example.com,third.person@example.com");
  CHECK(!gTransmissions.empty() && gTransmissions.back().detail.rfind("2 recipient(s): ", 0) == 0);
  // ... and with a caller that tries again nothing goes, and the next address is not looked at.
  gEmails.clear();
  gStrLeft = 2;
  gStrFailing = 1;
  failed = false;
  CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 0 && failed && gEmails.empty());
  CHECK(gStrCalls == 3);  // the list, the first address, and the second's, which was refused
  stringsWork();

  // The Strings' heap and the documents' run out together, at every pair of counts: all of it
  // or nothing, and nothing is told as a failure.
  int both = 0;
  for (long n = 0; n <= growths; ++n) {
    for (long left = 0; left < 60; ++left) {
      gEmails.clear();
      stringsWork();
      gStrLeft = n;
      gStrFailing = -1;
      heapLeft(left);
      failed = false;
      const uint8_t queued = sendEmailAlert("Subject", "Message", nullptr, &failed);
      heapLeft(-1);
      stringsWork();
      CHECK((queued == 1 && !failed && gEmails.size() == 1 && gEmails.back().to == kAllThree) ||
            (queued == 0 && failed && gEmails.empty()));
      both += queued == 1 ? 1 : 0;
    }
  }
  CHECK(both >= 10 && gLiveJ == 0);

  // A panel's alert with three to send it to, and no memory for the third address when the
  // day arrives that begins the dropping out: nothing goes, the alert stays owed, in the file
  // too, and five minutes later it goes to all three.
  freshServer();
  setContacts(kContactsThree);
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  CHECK(gEmails.empty() && gStrCalls == 0);
  gStrLeft = 3;
  gStrFailing = 1;
  gSerial.clear();
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gStrFailed == 1);
  stringsWork();
  CHECK(gEmails.empty() && gCardRequests == 0);
  CHECK(panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK(gSerial.find(kCut) != npos);
  CHECK(gSerial.find("Solar panel alert for dev:860000000000001 not sent, trying again in 5 minutes") != npos);
  CHECK(fileText().rfind(kSilasHead + "1,", 0) == 0 && !gPanelDaysDirty);
  gMillis += 299999;
  loopPanels();
  CHECK(gEmails.empty());
  gMillis += 1;
  loopPanels();
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0);
  CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].to, kAllThree);
  CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);

  // Who is in the list already is told as it was before (",list," holds ",address,"), now
  // without the two Strings that telling it made, which could fail as well. An address that is
  // the end or the start of another is not that other, and upper case is not lower case.
  freshServer();
  setContacts("{\"contacts\":[{\"id\":\"c1\",\"email\":\"ops@example.com\"},{\"id\":\"c2\",\"email\":\"ops@example.com\"},"
              "{\"id\":\"c3\",\"email\":\"OPS@example.com\"},{\"id\":\"c4\",\"email\":\"s@example.com\"},"
              "{\"id\":\"c5\",\"email\":\"ops@example.co\"},{\"id\":\"c6\",\"email\":\"s@example.com\"},"
              "{\"id\":\"c7\",\"email\":\"ops@example.co\"},{\"id\":\"c8\",\"email\":\"no address\"},{\"id\":\"c9\"}],"
              "\"emailAlertRecipients\":[\"c1\",\"c2\",\"c3\",\"c4\",\"c5\",\"c6\",\"c7\",\"c8\",\"c9\",\"c0\",\"c1\"]}");
  CHECK(sendEmailAlert("Subject", "Message") == 1);
  CHECK_TEXT(gEmails.empty() ? "" : gEmails.back().to, "ops@example.com,OPS@example.com,s@example.com,ops@example.co");
  CHECK(!gTransmissions.empty() && gTransmissions.back().detail.rfind("4 recipient(s): ", 0) == 0);
  // A contact's field with two addresses in it is one entry, as before: found again as a whole,
  // and its second address as one that is in the list.
  setContacts("{\"contacts\":[{\"id\":\"c1\",\"email\":\"a@example.com,b@example.com\"},{\"id\":\"c2\",\"email\":\"b@example.com\"},"
              "{\"id\":\"c3\",\"email\":\"a@example.com,b@example.com\"},{\"id\":\"c4\",\"email\":\"a@example.com\"}],"
              "\"emailAlertRecipients\":[\"c1\",\"c2\",\"c3\",\"c4\"]}");
  CHECK(sendEmailAlert("Subject", "Message") == 1);
  CHECK_TEXT(gEmails.empty() ? "" : gEmails.back().to, "a@example.com,b@example.com");
  CHECK(!gTransmissions.empty() && gTransmissions.back().detail.rfind("1 recipient(s): ", 0) == 0);
  // The same answer as the old test's for 20,000 lists and addresses out of four characters,
  // the comma among them.
  {
    unsigned state = 12345;
    auto next = [&state]() {
      state = state * 1103515245u + 12345u;
      return (state >> 16) & 0x7fffu;
    };
    static const char kLetters[] = "ab,@";
    int differ = 0, found = 0, missing = 0;
    for (int round = 0; round < 20000; ++round) {
      std::string list, email;
      for (unsigned i = next() % 13u; i > 0; --i) list += kLetters[next() % 4u];
      if (list.empty() || next() % 3u == 0) {
        for (unsigned i = 1u + next() % 4u; i > 0; --i) email += kLetters[next() % 4u];
      } else {
        // A piece of the list: often an entry of it, more often the end, the start or the
        // middle of one, or the end of one with the start of the next.
        const size_t from = next() % list.size();
        email = list.substr(from, 1u + next() % (list.size() - from));
      }
      const bool want = ("," + list + ",").find("," + email + ",") != npos;
      const String held(list.c_str());
      const bool got = emailListHas(held, email.c_str());
      differ += got != want ? 1 : 0;
      (want ? found : missing) += 1;
    }
    CHECK(differ == 0);
    CHECK(found > 1500 && missing > 1500);
    printf("  (who is in the list, against the old test: %d lists with the address and %d without, %d answers differ)\n", found,
           missing, differ);
  }
  // A list that never got memory holds nobody, and takes an address once there is memory.
  {
    gStrAllFail = 1;
    String none("ops@example.com");
    CHECK(gStrFailed == 1 && none.c_str() == nullptr && none.length() == 0);
    CHECK(!emailListHas(none, "ops@example.com") && !emailListHas(none, ""));
    CHECK(!addToEmailList(none, "ops@example.com") && none.length() == 0);
    stringsWork();
    CHECK(addToEmailList(none, "ops@example.com") && emailListHas(none, "ops@example.com"));
    CHECK(addToEmailList(none, "second@example.com"));
    CHECK_TEXT(none.c_str(), "ops@example.com,second@example.com");
    // An address that does not fit leaves the list as it was, to the character, and says so.
    gStrAllFail = 1;
    CHECK(!addToEmailList(none, "third.person@example.com"));
    CHECK_TEXT(none.c_str(), "ops@example.com,second@example.com");
    CHECK(none.length() == 34 && gStrFailed == 1);
    // With room kept for it beforehand no growth is asked for.
    stringsWork();
    CHECK(none.reserve(100));
    gStrAllFail = 1;
    gStrCalls = 0;
    CHECK(addToEmailList(none, "third.person@example.com") && gStrCalls == 0);
    CHECK_TEXT(none.c_str(), kAllThree);
    stringsWork();
    CHECK(!emailListHas(none, "") && !emailListHas(none, "ops@example.co") && !emailListHas(none, "person@example.com"));
    CHECK(emailListHas(none, "second@example.com") && emailListHas(none, "third.person@example.com"));
  }
  // The comma goes before every entry but the first, however short the list is. (No address the
  // sketch puts in is that short: this is the function's own rule.)
  {
    String shortList;
    CHECK(addToEmailList(shortList, "a") && addToEmailList(shortList, "b") && addToEmailList(shortList, "c"));
    CHECK_TEXT(shortList.c_str(), "a,b,c");
    CHECK(shortList.length() == 5 && emailListHas(shortList, "a") && emailListHas(shortList, "b") && emailListHas(shortList, "c"));
  }

  // No more than ten addresses, as before, and the count is of those in the list. One that is
  // in the list already, or has opted out, or takes other alarms only, is none of the ten.
  {
    std::string contacts = "{\"contacts\":[";
    std::string ids;
    for (int i = 1; i <= 14; ++i) {
      char one[160];
      snprintf(one, sizeof(one), "%s{\"id\":\"c%d\",\"email\":\"p%d@example.com\"%s}", i > 1 ? "," : "", i, i == 3 ? 1 : i,
               i == 5 ? ",\"alarmAssociations\":[\"other\"]" : "");
      contacts += one;
      snprintf(one, sizeof(one), "%s\"c%d\"", i > 1 ? "," : "", i);
      ids += one;
    }
    contacts += "],\"emailAlertRecipients\":[" + ids + "],\"optedOut\":[\"p2@example.com\"]}";
    freshServer();
    setContacts(contacts.c_str());
    // 14 contacts: the third has the first's address, the second has opted out, the fifth
    // takes another alarm only. For the alarm "tank": 1, 4, 6 to 13 are the ten, and 14 is cut.
    CHECK(sendEmailAlert("Subject", "Message", "tank") == 1);
    CHECK_TEXT(gEmails.empty() ? "" : gEmails.back().to,
               "p1@example.com,p4@example.com,p6@example.com,p7@example.com,p8@example.com,p9@example.com,"
               "p10@example.com,p11@example.com,p12@example.com,p13@example.com");
    CHECK(gSerial.find("WARNING: email recipient cap reached - extra recipients skipped\n") != npos);
    CHECK(!gTransmissions.empty() && gTransmissions.back().detail.rfind("10 recipient(s): ", 0) == 0);
    // Without an alarm's name the fifth takes it too, and 13 is the first that is cut.
    gEmails.clear();
    CHECK(sendEmailAlert("Subject", "Message") == 1);
    CHECK(!gEmails.empty() && gEmails.back().to.find("p5@example.com") != npos &&
          gEmails.back().to.find("p12@example.com") != npos && gEmails.back().to.find("p13@example.com") == npos);
  }

  // The note's request (the same round): note-c adds the file's name, the sync and the body to it,
  // and without memory for one of them the request goes without it, and nothing says so. Without
  // its file the Notecard takes the note into its default file, where no email route looks,
  // and answers without an error: the email counted as sent. Now such a request is not handed
  // over. The second try makes it anew.
  freshServer();
  for (int *part : {&gFileAddsToFail, &gSyncAddsToFail, &gBodyAddsToFail}) {
    int &toFail = *part;
    gEmails.clear();
    gCardRequests = 0;
    gNotesMisfiled = 0;
    toFail = 1;
    failed = true;
    CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 1 && !failed);
    CHECK(toFail == 0 && gEmails.size() == 1 && gCardRequests == 1 && gNotesMisfiled == 0 && gLiveJ == 0);
    // Both tries: not sent, told as a failure, and nothing reached the Notecard.
    gEmails.clear();
    gCardRequests = 0;
    toFail = 2;
    failed = false;
    CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 0 && failed);
    CHECK(toFail == 0 && gEmails.empty() && gCardRequests == 0 && gNotesMisfiled == 0 && gLiveJ == 0);
    toFail = 2;
    CHECK(sendEmailAlert("Subject", "Message") == 0);  // nobody asks: no different
    CHECK(toFail == 0 && gEmails.empty() && gCardRequests == 0 && gNotesMisfiled == 0 && gLiveJ == 0);
    // The first try's request is refused by the Notecard, and the second cannot be made.
    gCardReplies = {CARD_ERR};
    toFail = 0;
    gNewRequestsToFail = 0;
    failed = false;
    CHECK(sendEmailAlert("Subject", "Message", nullptr, &failed) == 1 && !failed && gCardRequests == 2);
    gEmails.clear();
    gCardRequests = 0;
  }
  // A panel's alert whose request cannot be made stays owed, and goes five minutes later.
  freshServer();
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
  gFileAddsToFail = 1;
  gBodyAddsToFail = 1;
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gFileAddsToFail == 0 && gBodyAddsToFail == 0);
  CHECK(gEmails.empty() && gCardRequests == 0 && gNotesMisfiled == 0 && panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK(fileText().rfind(kSilasHead + "1,", 0) == 0);
  gMillis += 300000;
  loopPanels();
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0 && gNotesMisfiled == 0 && gLiveJ == 0);
}

// ---------------------------------------------------------------------------------------------
// The daily email's lines
// ---------------------------------------------------------------------------------------------
// A daily email as sendDailyEmail() has it before the panels' lines, with one level and `pad`
// more characters.
static void fillEmail(JsonDocument &doc, size_t pad) {
  doc.clear();
  doc["to"] = "ops@example.com";
  doc["id"] = "srv-1796371200-1";
  JsonObject sensor = doc["sensors"].to<JsonArray>().add<JsonObject>();
  sensor["client"] = "dev:1";
  sensor["site"] = "North";
  sensor["levelInches"] = 43.8;
  sensor["label"] = std::string(pad, 'x');
}

static void testEmailLines() {
  freshServer();
  // Four clients: a healthy one, one with its alarm on, one with a day without sun, one silent
  // for three days with its alarm on.
  for (int d = 0; d < 3; ++d) dailyReport("dev:1", "North", kDay0 + (uint32_t)d * kDaySec, 700);
  for (int d = 0; d < 3; ++d) dailyReport("dev:2", "East", kDay0 + (uint32_t)d * kDaySec, d == 2 ? 0 : 700, 1440, d == 2 ? ",\"dark\":30" : "");
  for (int d = 0; d < 3; ++d) dailyReport("dev:3", "", kDay0 + (uint32_t)d * kDaySec, d == 2 ? 12 : 700);
  dailyReport("dev:4", "West", kDay0 - kDaySec, 0, 1440, ",\"dark\":40");
  const double now = (double)(kDay0 + 2UL * kDaySec) + 3600.0;
  CHECK_TEXT(emailLines(now),
             "{\"panels\":[{\"client\":\"dev:2\",\"text\":\"no steady sun on the solar panel for 30 h\"},"
             "{\"client\":\"dev:3\",\"text\":\"only 12 min of sun on the solar panel in the last day (it read 19.2 V at most)\"}]}");
  // An hour less of silence and dev:4 is in it; a server without a clock leaves no one out.
  CHECK(emailLines((double)(kDay0 - kDaySec) + 48.0 * 3600.0).find("\"client\":\"dev:4\"") != std::string::npos);
  CHECK(emailLines((double)(kDay0 - kDaySec) + 48.0 * 3600.0 + 1.0).find("\"client\":\"dev:4\"") == std::string::npos);
  CHECK(emailLines(0.0).find("\"client\":\"dev:4\"") != std::string::npos);

  // In the email's body, after the levels. The sizes are exact: a body is sent when it fits the
  // buffer with its end mark, and what is left out, in turn, is its id and then the panels' lines,
  // after which the id goes back in where the body then fits with it.
  char body[MAX_EMAIL_BUFFER];
  JsonDocument probe;
  fillEmail(probe, 0);
  addPanelsToDailyEmail(probe, now);
  const size_t full = measureJson(probe);
  probe.remove("id");
  const size_t noId = measureJson(probe);
  probe.remove("panels");
  const size_t bare = measureJson(probe);
  CHECK(bare < noId && noId < full && full < MAX_EMAIL_BUFFER - 1);
  const size_t kLimit = MAX_EMAIL_BUFFER - 1;  // the longest body that is sent
  struct Case {
    size_t pad;        // characters added to the body
    bool id, panels;   // what the body sent still has
    size_t length;     // of the body sent; 0: none is
  };
  const Case kCases[] = {
      {0, true, true, full},
      {kLimit - full, true, true, kLimit},              // fits, to the character
      {kLimit - full + 1, false, true, kLimit + 1 - (full - noId)},   // one more: without its id
      {kLimit - noId, false, true, kLimit},             // fits without its id, to the character
      {kLimit - noId + 1, true, false, kLimit + 1 - (noId - bare) + (full - noId)},  // one more: without the
                                                                                    // panels' lines, with its id
      {kLimit - bare, false, false, kLimit},            // the levels alone, to the character
      {kLimit - bare + 1, false, false, 0},             // one more: nothing is sent
      {kLimit - bare + 400, false, false, 0},
  };
  for (const Case &c : kCases) {
    JsonDocument doc;
    fillEmail(doc, c.pad);
    gSerial.clear();
    memset(body, '#', sizeof(body));
    const size_t len = dailyEmailBody(doc, now, body, sizeof(body));
    CHECK(len == c.length);
    if (len != c.length) printf("  pad %zu: length %zu, want %zu\n", c.pad, len, c.length);
    CHECK((gSerial.find("Daily email too large with its message id - retrying without it") != std::string::npos) ==
          !(c.id && c.panels));
    CHECK((gSerial.find("Daily email fits without its solar panel lines - sending it with its message id") !=
           std::string::npos) == (c.id && !c.panels));
    CHECK((gSerial.find("Daily email too large with its solar panel lines - retrying without them") != std::string::npos) ==
          (!c.panels));
    CHECK((gSerial.find("Daily email payload too large") != std::string::npos) == (c.length == 0));
    CHECK(gSerial.find("overflowed") == std::string::npos);
    if (c.length == 0 || len != c.length) continue;
    CHECK(strlen(body) == len);
    CHECK((strstr(body, "\"id\":\"srv-1796371200-1\"") != nullptr) == c.id);
    CHECK((strstr(body, "\"panels\":[{\"client\":\"dev:2\",\"text\":\"no steady sun on the solar panel for 30 h "
                        "(as of 8:00 AM UTC on Dec 6)\"},{\"client\":\"dev:3\"") != nullptr) == c.panels);
    CHECK(strstr(body, "\"to\":\"ops@example.com\"") != nullptr);
    CHECK(strstr(body, "\"levelInches\":43.8") != nullptr);
    // The panels' lines come after the levels.
    if (c.panels) CHECK(strstr(body, "\"panels\"") > strstr(body, "\"sensors\""));
  }

  // No panel needs a look (a month on, none is fresh): the body is as it was before the panels'
  // lines, and one too large says so once.
  const double later = now + 30.0 * 86400.0;
  CHECK_TEXT(emailLines(later), "null");
  {
    JsonDocument doc;
    fillEmail(doc, kLimit - bare - (full - noId));
    gSerial.clear();
    CHECK(dailyEmailBody(doc, later, body, sizeof(body)) == kLimit);
    CHECK(gSerial.empty());
    CHECK(strstr(body, "\"panels\"") == nullptr && strstr(body, "\"id\"") != nullptr);
    fillEmail(doc, kLimit - bare);
    gSerial.clear();
    CHECK(dailyEmailBody(doc, later, body, sizeof(body)) == kLimit);
    CHECK(gSerial.find("retrying without it") != std::string::npos);
    CHECK(gSerial.find("solar panel lines") == std::string::npos);
    fillEmail(doc, kLimit - bare + 1);
    gSerial.clear();
    CHECK(dailyEmailBody(doc, later, body, sizeof(body)) == 0);
    CHECK(gSerial.find("solar panel lines") == std::string::npos);
    CHECK(gSerial.find("Daily email payload too large") != std::string::npos);
  }

  // The heap runs out while the panels' lines are added (the review's sixth round): they must
  // not cost the levels. The email goes without them, as it was before they were added, to the
  // character: with its recipients, its id and its levels, and with no part of the lines.
  // Before, no email went at all that day.
  std::string levelsOnly;
  {
    PlainJsonDocument plain;
    plain["to"] = "ops@example.com";
    plain["id"] = "srv-1796371200-1";
    JsonObject sensor = plain["sensors"].to<JsonArray>().add<JsonObject>();
    sensor["client"] = "dev:1";
    sensor["site"] = "North";
    sensor["levelInches"] = 43.8;
    sensor["label"] = "";
    serializeJson(plain, levelsOnly);
  }
  CHECK(levelsOnly.size() == bare + (full - noId));
  int wholeBodies = 0;
  int withoutLines = 0;
  for (long left = 0; left < 200 && wholeBodies < 3; ++left) {
    JsonDocument doc;
    fillEmail(doc, 0);
    CHECK(!doc.overflowed());
    gSerial.clear();
    memset(body, '#', sizeof(body));
    heapLeft(left);
    const size_t len = dailyEmailBody(doc, now, body, sizeof(body));
    const long failed = gAlloc.failed;
    heapLeft(-1);
    if (failed > 0) {
      ++withoutLines;
      CHECK(len == levelsOnly.size());
      CHECK_TEXT(std::string(body, strnlen(body, sizeof(body))), levelsOnly);
      CHECK_TEXT(gSerial, "Daily email: no memory for its solar panel lines - sending it without them\n");
      CHECK(wholeBodies == 0);  // once the memory suffices it keeps sufficing
    } else {
      CHECK(len == full);
      CHECK(strstr(body, "\"panels\":[{\"client\":\"dev:2\"") != nullptr);
      CHECK(gSerial.empty());
      ++wholeBodies;
    }
  }
  CHECK(wholeBodies == 3 && withoutLines >= 2);
  printf("  (the daily email out of memory in its panel lines: %d runs, each sent with its levels and without the lines)\n",
         withoutLines);
  // The same with a body that fits only without its id: the id goes as well, and that is said.
  {
    JsonDocument doc;
    fillEmail(doc, kLimit - bare - (full - noId) + 1);  // the levels and the id are one character too many
    gSerial.clear();
    heapLeft(0);
    const size_t len = dailyEmailBody(doc, now, body, sizeof(body));
    heapLeft(-1);
    CHECK(len == kLimit + 1 - (full - noId));
    CHECK(strstr(body, "\"panels\"") == nullptr && strstr(body, "\"id\"") == nullptr);
    CHECK(strstr(body, "\"levelInches\":43.8") != nullptr);
    CHECK(gSerial.find("no memory for its solar panel lines") != std::string::npos);
    CHECK(gSerial.find("Daily email too large with its message id - retrying without it") != std::string::npos);
    CHECK(gSerial.find("too large with its solar panel lines") == std::string::npos);  // they are gone already
  }
  // A document that had no memory for all of its levels is not sent, as before: the panels'
  // lines are not tried then, and nothing is said of them.
  {
    JsonDocument doc;
    heapLeft(0);
    fillEmail(doc, 0);
    heapLeft(-1);
    CHECK(doc.overflowed());
    gSerial.clear();
    memset(body, '#', sizeof(body));
    CHECK(dailyEmailBody(doc, now, body, sizeof(body)) == 0);
    CHECK_TEXT(gSerial, "Daily email JSON document overflowed\n");
    CHECK(body[0] == '#');
  }
  // No panel needs a look and the heap is gone: nothing is added, so nothing is missed, and the
  // email goes as it is.
  {
    JsonDocument doc;
    fillEmail(doc, 0);
    gSerial.clear();
    heapLeft(0);
    const size_t len = dailyEmailBody(doc, later, body, sizeof(body));
    const long failed = gAlloc.failed;
    heapLeft(-1);
    CHECK(failed == 0 && len == levelsOnly.size() && gSerial.empty());
    CHECK_TEXT(std::string(body, strnlen(body, sizeof(body))), levelsOnly);
  }
}

// ---------------------------------------------------------------------------------------------
// The file of panel days
// ---------------------------------------------------------------------------------------------
// Figure by figure: a DayMark has two bytes of padding at its end (44 bytes for 42 of figures),
// which a day read from a report and the same day read back from the file need not share.
static bool samePanel(const panelday::ClientPanel &a, const panelday::ClientPanel &b) {
  if (a.saidAt != b.saidAt || a.darkHours != b.darkHours || a.usualSunMin != b.usualSunMin || a.dropAt != b.dropAt ||
      a.owed != b.owed || a.verdicts != b.verdicts || memcmp(a.verdictAt, b.verdictAt, sizeof(a.verdictAt)) != 0 ||
      a.labelW != b.labelW || a.batteryAh != b.batteryAh || a.batteryType != b.batteryType ||
      a.nominalV != b.nominalV || a.raisedAt != b.raisedAt || a.shadeKept() != b.shadeKept() ||
      memcmp(a.shadeShoulders, b.shadeShoulders, sizeof(a.shadeShoulders)) != 0 || a.strip.size() != b.strip.size()) {
    return false;
  }
  for (uint8_t i = 0; i < a.strip.size(); ++i) {
    const panelday::DayMark &x = a.strip.at(i);
    const panelday::DayMark &y = b.strip.at(i);
    if (x.end != y.end || x.seenMin != y.seenMin || x.sunMin != y.sunMin || x.maxVTenths != y.maxVTenths ||
        x.bestWTenths != y.bestWTenths || x.peakWTenths != y.peakWTenths || x.wattHours != y.wattHours ||
        x.useWh != y.useWh || memcmp(x.prof, y.prof, sizeof(x.prof)) != 0) {
      return false;
    }
  }
  return true;
}

// A client that has a configuration and no sensor record is in the client list all the same,
// and its panel's badge with it: a panel alarm that is on must show on its card.
static void testPageOfClientWithoutSensors() {
  freshServer();
  gNow = 1796371290.0;
  gClientConfigCount = 1;
  memset(gClientConfigs, 0, sizeof(gClientConfigs));
  strcpy(gClientConfigs[0].uid, kSilas);
  strcpy(gClientConfigs[0].site, "Silas Config");
  // Nothing heard of it: in the list, without a badge.
  CHECK_TEXT(configOnlyJson(), "[{\"c\":\"dev:860000000000001\",\"s\":\"Silas Config\",\"a\":false,\"u\":0,\"tc\":0}]");
  // Its panel alarm, and still no sensor record; the alarm is when it was last heard ("lh").
  alarmNote(kDarkNote, 1796371260.0);
  CHECK(gSensorRecordCount == 0 && findClientMetadata(kSilas) != nullptr);
  CHECK_TEXT(configOnlyJson(),
             "[{\"c\":\"dev:860000000000001\",\"s\":\"Silas Config\",\"a\":false,\"u\":0,\"lh\":1796371260,"
             "\"tc\":0,\"pan\":{\"st\":\"noSun\",\"at\":1796371200,\"h\":26}}]");
  // The same status as for a client with sensor records.
  CHECK(configOnlyJson().find(pageJson(kSilas).substr(1, pageJson(kSilas).size() - 2)) != std::string::npos);
  // Asked for alone, and not when another client is asked for.
  CHECK(configOnlyJson(kSilas).find("\"pan\":{\"st\":\"noSun\"") != std::string::npos);
  CHECK_TEXT(configOnlyJson("dev:2"), "[]");
  // A client the sensor records already put in the list is not there twice, and has its badge
  // from the same pass.
  CHECK_TEXT(configOnlyJson("", {kSilas}),
             "[{\"c\":\"dev:860000000000001\",\"pan\":{\"st\":\"noSun\",\"at\":1796371200,\"h\":26}}]");

  // Its days: a day without sun, then dropping out, then all is well.
  freshServer();
  gClientConfigCount = 3;
  memset(gClientConfigs, 0, sizeof(gClientConfigs));
  strcpy(gClientConfigs[0].uid, "dev:1");  // heard of, with no panel: metadata alone
  strcpy(gClientConfigs[0].site, "One");
  strcpy(gClientConfigs[2].uid, kSilas);   // [1] is a slot that is not in use
  strcpy(gClientConfigs[2].site, "Silas Config");
  CHECK(findOrCreateClientMetadata("dev:1") != nullptr);
  for (int day = 0; day < 7; ++day) dailyReport(kSilas, "Silas", 1796000400UL + (uint32_t)day * 86400UL, 829);
  const std::string one = "{\"c\":\"dev:1\",\"s\":\"One\",\"a\":false,\"u\":0,\"tc\":0}";
  CHECK_TEXT(configOnlyJson(),
             "[" + one + ",{\"c\":\"dev:860000000000001\",\"s\":\"Silas Config\",\"a\":false,\"u\":0,"
             "\"v\":12.9,\"ve\":1796518830,\"tc\":0,\"pan\":{\"st\":\"ok\",\"at\":1796518800,\"day\":1796518800,"
             "\"sun\":829,\"v\":19.2,\"w\":54.9,\"usual\":829}}]");
  dailyReport(kSilas, "Silas", 1796000400UL + 7UL * 86400UL, 266);
  dailyReport(kSilas, "Silas", 1796000400UL + 8UL * 86400UL, 266);
  CHECK(gSensorRecordCount == 0);
  CHECK(configOnlyJson().find("\"tc\":0,\"pan\":{\"st\":\"drop\",\"at\":1796691600,\"day\":1796691600,"
                              "\"sun\":266,") != std::string::npos);
  CHECK(configOnlyJson().find("\"usual\":829}}]") != std::string::npos);
  dailyReport(kSilas, "Silas", 1796000400UL + 9UL * 86400UL, 0);
  CHECK(configOnlyJson().find("\"pan\":{\"st\":\"darkDay\",") != std::string::npos);
  CHECK(configOnlyJson().find(one) != std::string::npos);
  // Removed, it is gone from the list's panels as well.
  CHECK(removeClientMetadata(kSilas));
  CHECK_TEXT(configOnlyJson(),
             "[" + one + ",{\"c\":\"dev:860000000000001\",\"s\":\"Silas Config\",\"a\":false,\"u\":0,\"tc\":0}]");
}

// The client list without its panels' badges: what the sketch sends when the memory gave out on
// them. (A badge holds no object of its own, so it ends at the first closing brace.)
static std::string withoutBadges(std::string text) {
  for (;;) {
    const std::string::size_type at = text.find(",\"pan\":{");
    if (at == std::string::npos) return text;
    const std::string::size_type end = text.find('}', at);
    if (end == std::string::npos) return text;
    text.erase(at, end + 1 - at);
  }
}

// The end of the client list (sendClientDataJson()): the panels' badges are added last of all,
// once the list is known to be whole, and they do not cost it. (The independent reading before
// the sixth round's push: they were added while the list was built, before the check that the
// document had not run out of memory. A server whose memory gave out on a badge answered 500
// "Client data too large", and the dashboard and the site page showed no client at all.) When
// the memory gives out on them, all of them are taken out again, and the list goes without.
static void testClientListEnd() {
  const std::string::size_type npos = std::string::npos;
  const char *const kNoBadges = "[ERROR] No memory for the solar panel badges - client list sent without them\n";
  freshServer();
  gClientConfigCount = 1;
  memset(gClientConfigs, 0, sizeof(gClientConfigs));
  strcpy(gClientConfigs[0].uid, kSilas);
  strcpy(gClientConfigs[0].site, "Silas Config");
  strcpy(gClientConfigs[0].payload, "{\"site\":\"Silas Config\"}");
  // Nineteen clients that the sensor records put in the list, with a day of their panels each;
  // one more that the server heard nothing of; and one with a configuration alone, whose panel
  // alarm is on.
  std::vector<std::string> listed;
  for (int c = 1; c < MAX_CLIENT_METADATA; ++c) {
    char uid[16];
    snprintf(uid, sizeof(uid), "dev:%d", c);
    dailyReport(uid, "Site", kDay0 + (uint32_t)c, 600U + (unsigned)c);
    listed.push_back(uid);
  }
  listed.push_back("dev:40");
  gNow = 1796371290.0;
  alarmNote(kDarkNote, 1796371260.0);
  CHECK(gPanelClientCount == MAX_CLIENT_METADATA && gSensorRecordCount == 0);

  // The summary. A badge is the last thing in its client's entry, and a client without a panel
  // has none.
  gSerial.clear();
  clientList(true, listed);
  CHECK(gPageStatus == 200 && gSerial.find(kNoBadges) == npos);
  const std::string summary = gPageBody;
  const std::string head =
      "{\"srv\":{\"n\":\"Server\"},\"cs\":[{\"c\":\"dev:1\",\"tc\":1,"
      "\"pan\":{\"st\":\"ok\",\"at\":1796371201,\"day\":1796371201,\"sun\":601,\"v\":19.2,\"w\":54.9}},{\"c\":\"dev:2\",\"tc\":1,\"pan\":{";
  const std::string tail =
      ",{\"c\":\"dev:40\",\"tc\":1},{\"c\":\"dev:860000000000001\",\"s\":\"Silas Config\",\"a\":false,\"u\":0,"
      "\"lh\":1796371260,\"tc\":0,\"pan\":{\"st\":\"noSun\",\"at\":1796371200,\"h\":26}}]}";
  CHECK_TEXT(summary.substr(0, head.size()), head);
  CHECK_TEXT(summary.size() >= tail.size() ? summary.substr(summary.size() - tail.size()) : summary, tail);
  {
    int badges = 0;
    for (std::string::size_type at = summary.find("\"pan\":{"); at != npos; at = summary.find("\"pan\":{", at + 1)) ++badges;
    CHECK(badges == MAX_CLIENT_METADATA);
  }
  CHECK(summary.find("\"cfgs\"") == npos);
  // The whole answer: the same list, and then the configurations.
  gSerial.clear();
  clientList(false, listed);
  CHECK(gPageStatus == 200 && gSerial.find(kNoBadges) == npos);
  const std::string whole = gPageBody;
  CHECK_TEXT(whole, summary.substr(0, summary.size() - 1) +
                        ",\"cfgs\":[{\"c\":\"dev:860000000000001\",\"s\":\"Silas Config\","
                        "\"cj\":\"{\\\"site\\\":\\\"Silas Config\\\"}\",\"pd\":false}]}");
  // Without its badges it is the same list.
  CHECK(withoutBadges(summary).find("\"pan\"") == npos);
  CHECK(withoutBadges(summary).find("{\"srv\":{\"n\":\"Server\"},\"cs\":[{\"c\":\"dev:1\",\"tc\":1},{\"c\":\"dev:2\",\"tc\":1},{\"c\":\"dev:3\",") == 0);
  CHECK(withoutBadges(summary).find(",{\"c\":\"dev:40\",\"tc\":1},{\"c\":\"dev:860000000000001\",\"s\":\"Silas Config\",\"a\":false,"
                                    "\"u\":0,\"lh\":1796371260,\"tc\":0}]}") != npos);

  // The document ran out of memory while the list was built: the answer is the error, as before
  // this pull request, and the badges are not gone into.
  for (int full = 0; full < 2; ++full) {
    gSerial.clear();
    clientList(full == 0, listed, -1, true);
    CHECK(gPageStatus == 500);
    CHECK_TEXT(gPageBody, "Client data too large");
    CHECK(gSerial.find(full == 0 ? "[ERROR] Client summary JSON overflowed\n" : "[ERROR] Client data JSON document overflowed\n") != npos);
    CHECK(gSerial.find(kNoBadges) == npos && gSerial.find("\"pan\"") == npos);
  }

  // The memory gives out once the end begins, at each allocation in turn. In the summary every
  // allocation of the end is one for a badge: the answer is always the list, with every badge or
  // with none, and never with some of them or with half of one. The whole answer first makes
  // room for the configurations: without it the answer is the error, as before; after that it
  // is the same.
  for (int full = 0; full < 2; ++full) {
    const std::string &want = full != 0 ? whole : summary;
    const std::string none = withoutBadges(want);
    CHECK(none != want);
    int errors = 0;
    int without = 0;
    int with = 0;
    int stage = 0;  // 0: the error; 1: the list without badges; 2: the list with them
    for (long left = 0; left < 60; ++left) {
      gSerial.clear();
      clientList(full == 0, listed, left);
      const bool said = gSerial.find(kNoBadges) != npos;
      if (gPageStatus == 500) {
        CHECK(full != 0 && stage == 0 && !said);
        CHECK_TEXT(gPageBody, "Client data too large");
        ++errors;
      } else if (gPageBody == none) {
        CHECK(gPageStatus == 200 && stage <= 1 && said);
        stage = 1;
        ++without;
      } else {
        CHECK(gPageStatus == 200 && !said);
        CHECK_TEXT(gPageBody, want);
        stage = 2;
        ++with;
      }
    }
    // More than one allocation of the pass was made to fail: the first badge's, and a later one's
    // with badges before it that were whole.
    CHECK(without >= 2 && with >= 1 && (errors >= 1) == (full != 0));
    printf("  (client list, %s: memory out at the end's allocations 0 to 59: the error %d times, the list without "
           "badges %d times, whole %d times)\n",
           full != 0 ? "whole answer" : "summary", errors, without, with);
  }
  CHECK(gAlloc.left == -1);
}

static void testFileAndRestart() {
  freshServer();
  // A server that never had a panel: nothing marks the file for writing, and none is made. A
  // client without panel days (one without a SunSaver) changes nothing in that, nor does its
  // removal, nor the removal of a client the server does not know.
  CHECK(findOrCreateClientMetadata("dev:3") != nullptr);
  gMillis += 900000;
  loopPanels();
  CHECK(removeClientMetadata("dev:3"));
  CHECK(!removeClientMetadata("dev:9"));
  dfuPanels();
  CHECK(!gPanelDaysDirty);
  CHECK_TEXT(fileText(), "(no file)");
  CHECK(gWrites == 0 && gMallocs == 0);
  // A start without the file: settled at once, with nothing said.
  restartServer({});
  CHECK(gSerial.empty());
  CHECK(gMallocs == 0);
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 0 && gPanelClientCount == 0);
  // A file that is marked for writing while the table holds no panel is written, with nothing
  // in it (the review's sixth round): that is how the last client's line goes. Whether a file
  // is there is not asked first. (The sketch asks that by opening the file, so a file that is
  // there and does not open just then is "none".)
  gExistsToFail = 5;
  gPanelDaysDirty = true;
  savePanelDaysIfDirty(true);
  CHECK(!gPanelDaysDirty);
  CHECK_TEXT(fileText(), "");
  CHECK(gWrites == 1 && gExistsAsked == 0);
  gExistsToFail = 0;
  // A start reads the empty file as no panels, and has nothing to write.
  restartServer({});
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 0 && gPanelClientCount == 0 && !gPanelDaysDirty);
  CHECK(gSerial.find("WARNING") == std::string::npos && gSerial.find("ERROR") == std::string::npos);
  gMillis += 900000;
  loopPanels();
  CHECK(gWrites == 1);
  CHECK_TEXT(fileText(), "");

  for (int d = 0; d < 9; ++d) dailyReport("dev:1", "North", kDay0 + (uint32_t)d * kDaySec, d < 7 ? 829 : 260);
  for (int d = 0; d < 3; ++d) dailyReport("dev:2", "East", kDay0 + (uint32_t)d * kDaySec, 700);
  CHECK(findOrCreateClientMetadata("dev:3") != nullptr);  // a client without a SunSaver
  gNow = (double)(kDay0 + 9UL * kDaySec);
  alarmNote("{\"c\":\"dev:4\",\"s\":\"West\",\"y\":\"solar\",\"t\":1797148800,\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0.3,"
            "\"bv\":12.6}",
            gNow);
  const std::string file = fileText();
  CHECK(linesIn(file) == 3);  // dev:3 has no line
  CHECK(gPanelClientCount == 3);
  CHECK_TEXT(pageJson("dev:3"), "{}");  // ... and no badge
  CHECK_TEXT(pageJson("dev:9"), "{}");
  CHECK(file.find("\"c\":\"dev:3\"") == std::string::npos);
  const panelday::ClientPanel one = panelOf("dev:1");
  const panelday::ClientPanel two = panelOf("dev:2");
  const panelday::ClientPanel four = panelOf("dev:4");
  CHECK(one.usualSunMin == 829 && one.strip.size() == 9);
  CHECK(gEmails.size() == 1);

  // A restart: every client has its days again.
  int writes = gWrites;
  restartServer({"dev:1", "dev:2", "dev:3", "dev:4"});
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 0 && gPanelClientCount == 3);
  CHECK(samePanel(panelOf("dev:1"), one));
  CHECK(samePanel(panelOf("dev:2"), two));
  CHECK(panelday::empty(panelOf("dev:3")));
  CHECK(samePanel(panelOf("dev:4"), four));
  CHECK(panelOf("dev:1").status() == panelday::STATUS_DROPPING);
  CHECK(panelOf("dev:4").status() == panelday::STATUS_NO_SUN);
  CHECK(gSerial.find("Panel days taken up for clients: 3\n") != std::string::npos);
  CHECK(gSerial.find("WARNING") == std::string::npos && gSerial.find("ERROR") == std::string::npos);
  CHECK(!gPanelDaysDirty);
  // Taking the file up writes nothing, and loop() finds nothing to do.
  gMillis += 900000;
  loopPanels();
  CHECK_TEXT(fileText(), file);
  CHECK(gWrites == writes);

  // A start at which the metadata cache holds only some of the clients, or none (it did not
  // load, or a client is newer than its last write): every line of the file is taken up all the
  // same, shows on the site page, and is still in the file after the next write. Before the
  // review's fourth round a line whose client the cache did not hold was passed over, and the
  // next write lost it.
  for (int which = 0; which < 2; ++which) {
    restartServer(which == 0 ? std::vector<std::string>{"dev:1", "dev:4"} : std::vector<std::string>{});
    CHECK(gClientMetadataCount == (which == 0 ? 2 : 0));
    CHECK(gPanelClientCount == 3);
    CHECK(samePanel(panelOf("dev:1"), one) && samePanel(panelOf("dev:2"), two) && samePanel(panelOf("dev:4"), four));
    CHECK(gSerial.find("Panel days taken up for clients: 3\n") != std::string::npos);
    CHECK(pageJson("dev:2").find("\"pan\":{\"st\":\"ok\"") != std::string::npos);
    CHECK(emailLines(0.0).find("\"client\":\"dev:4\",\"text\":\"no steady sun on the solar panel for 26 h\"") != std::string::npos);
    // dev:1's last report again, which the Notecard still had: the day replaces itself, and the
    // file is written as it was, with every line.
    dailyReport("dev:1", "North", kDay0 + 8UL * kDaySec, 260);
    CHECK_TEXT(fileText(), file);
    CHECK(gEmails.size() == 1);
  }

  // Lines that are not one are counted, and the others are read: such lines do not keep the
  // file from being settled.
  writeFileText(file + "not a line\n\n{\"c\":\"dev:5\",\"pd\":[9,0,0,0,0,0]}\n" + std::string(2000, 'x') + "\n" +
                "{\"c\":\"dev:6\",\"pd\":[1,0,26,1797148800,0,0]}");
  restartServer({});
  CHECK(samePanel(panelOf("dev:1"), one));
  CHECK(samePanel(panelOf("dev:2"), two));
  CHECK(panelday::empty(panelOf("dev:5")));
  CHECK(panelOf("dev:6").darkHours == 26);
  CHECK(gSerial.find("Panel days taken up for clients: 4\n") != std::string::npos);
  CHECK(gSerial.find("WARNING: Panel day lines not read: 3\n") != std::string::npos);
  CHECK(gSerial.find("ERROR") == std::string::npos);
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 0 && !gPanelDaysDirty);
  // One such line is said as well, and a file without one says nothing of them.
  writeFileText(file + "not a line\n");
  restartServer({});
  CHECK(gSerial.find("Panel days taken up for clients: 3\n") != std::string::npos);
  CHECK(gSerial.find("WARNING: Panel day lines not read: 1\n") != std::string::npos);
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 0 && !gPanelDaysDirty);
  writeFileText(file);
  restartServer({});
  CHECK(gSerial.find("Panel days taken up for clients: 3\n") != std::string::npos);
  CHECK(gSerial.find("lines not read") == std::string::npos);
  // A line with an id that is not a client's is passed over.
  writeFileText(file + "{\"c\":\"860000000000009\",\"pd\":[1,0,26,1797148800,0,0]}\n");
  restartServer({});
  CHECK(gPanelDaysTaken && gPanelClientCount == 3);
  CHECK(findPanelClient("860000000000009") == nullptr);
  CHECK(gSerial.find("Panel days taken up for clients: 3\n") != std::string::npos);

  // No file system: nothing is read or tried again, and a save says it failed.
  writeFileText(file);
  mbedFS = nullptr;
  gOpens = 0;
  restartServer({"dev:1"});
  CHECK(panelday::empty(panelOf("dev:1")));
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 0 && gOpens == 0);
  CHECK(!savePanelDays());
  mbedFS = &gMbedFsObject;
}

static void testRemovedClient() {
  freshServer();
  dailyReport("dev:1", "North", kDay0, 700);
  dailyReport("dev:2", "East", kDay0, 700);
  dailyReport("dev:3", "South", kDay0, 700);
  CHECK(findOrCreateClientMetadata("dev:4") != nullptr);
  CHECK(linesIn(fileText()) == 3);
  int writes = gWrites;
  // A client with days: its line goes at once, and the others keep theirs, in RAM and in the file.
  gClientMetadataDirty = false;
  CHECK(removeClientMetadata("dev:2"));
  CHECK(gClientMetadataCount == 3 && gClientMetadataDirty);
  CHECK(findClientMetadata("dev:2") == nullptr);
  CHECK(findPanelClient("dev:2") == nullptr && gPanelClientCount == 2);
  CHECK(gWrites == writes + 1 && !gPanelDaysDirty);
  CHECK(linesIn(fileText()) == 2);
  CHECK(fileText().find("\"c\":\"dev:2\"") == std::string::npos);
  CHECK(panelOf("dev:1").strip.size() == 1 && panelOf("dev:3").strip.size() == 1);
  CHECK(fileText().find("\"c\":\"dev:1\"") != std::string::npos && fileText().find("\"c\":\"dev:3\"") != std::string::npos);
  // A client without days: the file is left alone.
  writes = gWrites;
  CHECK(removeClientMetadata("dev:4"));
  CHECK(gWrites == writes);
  // A client the server does not know.
  CHECK(!removeClientMetadata("dev:9"));
  CHECK(gWrites == writes && gPanelClientCount == 2);
  // A client whose panel the server holds without metadata of it (the metadata's table was full
  // and gave its place away, or its cache did not load): removed all the same, with its line.
  memset(gClientMetadata, 0, sizeof(gClientMetadata));
  gClientMetadataCount = 0;
  CHECK(removeClientMetadata("dev:3"));
  CHECK(gWrites == writes + 1 && gPanelClientCount == 1);
  CHECK(linesIn(fileText()) == 1 && fileText().find("\"c\":\"dev:1\"") != std::string::npos);
  // The last client with days: an empty file stays, and a start reads it as nothing.
  CHECK(removeClientMetadata("dev:1"));
  CHECK_TEXT(fileText(), "");
  restartServer({});
  CHECK(gSerial.find("Panel days taken up for clients: 0\n") != std::string::npos);
  CHECK(gSerial.find("WARNING") == std::string::npos && gSerial.find("ERROR") == std::string::npos);
  CHECK(gPanelDaysTaken && gPanelClientCount == 0);

  // The last client with days is removed, and the file would not open just then (the review's
  // sixth round). Before, the server asked whether a file was there by opening it, took "it did
  // not open" for "there is none", and wrote nothing: the line stayed, and the next start
  // brought the panel back, with the alert it still owed. Now the file is written without
  // asking.
  for (int exists = 0; exists < 2; ++exists) {
    freshServer();
    for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
    dailyReport(kSilas, "Silas", kDay0 + 7UL * kDaySec, 266);
    gCardReplies = {CARD_ERR, CARD_ERR};  // the alert is not taken: it stays owed, in the file too
    dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
    CHECK(gEmails.empty() && panelOf(kSilas).owed == panelday::OWED_DROP);
    CHECK(fileText().rfind(kSilasHead + "1,", 0) == 0);
    writes = gWrites;
    gExistsToFail = exists == 0 ? 5 : 0;
    CHECK(removeClientMetadata(kSilas));
    CHECK(gPanelClientCount == 0 && !gPanelDaysDirty && gWrites == writes + 1);
    CHECK_TEXT(fileText(), "");
    CHECK(gExistsAsked == 0);
    // The next start: no panel, and no alert of a client that is gone.
    restartServer({});
    CHECK(gPanelDaysTaken && gPanelClientCount == 0 && findPanelClient(kSilas) == nullptr);
    gMillis += 900000;
    loopPanels();
    CHECK(gEmails.empty() && gCardRequests == 2);
    CHECK_TEXT(pageJson(kSilas), "{}");
    CHECK_TEXT(emailLines(0.0), "null");
  }
  // The write of the empty file fails: the removal stays to be written, and loop() writes it.
  freshServer();
  dailyReport("dev:1", "North", kDay0, 700);
  const std::string oneLine = fileText();
  gWritesToFail = 1;
  gMillis = 100000;
  CHECK(removeClientMetadata("dev:1"));
  CHECK(gPanelClientCount == 0 && gPanelDaysDirty);
  CHECK_TEXT(fileText(), oneLine);
  gMillis += 299999;
  loopPanels();
  CHECK_TEXT(fileText(), oneLine);
  gMillis += 1;
  loopPanels();
  CHECK(!gPanelDaysDirty);
  CHECK_TEXT(fileText(), "");
  // No memory for the write's buffer (a byte, for a table without panels): the same.
  freshServer();
  dailyReport("dev:1", "North", kDay0, 700);
  gMallocsToFail = 1;
  gMillis = 100000;
  CHECK(removeClientMetadata("dev:1"));
  CHECK(gPanelDaysDirty && gMallocsToFail == 0);
  CHECK_TEXT(fileText(), oneLine);
  gMillis += 300000;
  loopPanels();
  CHECK(!gPanelDaysDirty);
  CHECK_TEXT(fileText(), "");
}

static void testWriteFailsAndRetries() {
  freshServer();
  dailyReport("dev:1", "North", kDay0, 700);
  const std::string first = fileText();
  // The write of the second day fails: the file keeps the first, and the day stays in RAM.
  gWritesToFail = 3;
  gMillis = 100000;
  gSerial.clear();
  dailyReport("dev:1", "North", kDay0 + kDaySec, 710);
  CHECK(gPanelDaysDirty);
  CHECK_TEXT(fileText(), first);
  CHECK(panelOf("dev:1").strip.size() == 2);
  CHECK(gSerial.find("ERROR: Panel days not saved, trying again in 5 minutes") != std::string::npos);
  int writes = gWrites;
  // loop() tries again five minutes later, not before ...
  gMillis += 299999;
  loopPanels();
  CHECK(gWrites == writes);
  gMillis += 1;
  loopPanels();
  CHECK(gWrites == writes + 1 && gPanelDaysDirty);
  // ... and five minutes after that try, not after the first.
  gMillis += 299999;
  loopPanels();
  CHECK(gWrites == writes + 1);
  // Something new to keep does not wait.
  dailyReport("dev:1", "North", kDay0 + 2UL * kDaySec, 720);
  CHECK(gWrites == writes + 2 && gPanelDaysDirty);
  CHECK_TEXT(fileText(), first);
  // Once a write works the file has every day, and loop() leaves it alone.
  gMillis += 300000;
  loopPanels();
  CHECK(gWrites == writes + 3 && !gPanelDaysDirty);
  CHECK(fileText().find("1796371200,1440,700,192,549,0,0,\"\",0,1796457600,1440,710,192,549,0,0,\"\",0,"
                       "1796544000,1440,720,192,549,0,0,\"\",0]") != std::string::npos);
  gMillis += 900000;
  loopPanels();
  CHECK(gWrites == writes + 3);
  // The clock of millis() wraps between a failed write and its retry.
  gWritesToFail = 1;
  gMillis = 0xFFFFFFFFUL - 1000;
  dailyReport("dev:1", "North", kDay0 + 3UL * kDaySec, 730);
  CHECK(gPanelDaysDirty);
  writes = gWrites;
  gMillis += 200000;  // wraps
  loopPanels();
  CHECK(gWrites == writes);
  gMillis += 100000;
  loopPanels();
  CHECK(gWrites == writes + 1 && !gPanelDaysDirty);
}

// The heap runs out at each allocation in turn while a day is taken and the file written: the
// file is then either as it was or whole, never a file that lost a client, and what could not be
// written is written by the retry.
static void testOutOfMemory() {
  int wholeRuns = 0;
  for (long left = 0; left < 400; ++left) {
    freshServer();
    for (int c = 0; c < 6; ++c) {
      char uid[16];
      snprintf(uid, sizeof(uid), "dev:%d", c + 1);
      for (int d = 0; d < 14; ++d) dailyReport(uid, "Site", kDay0 + (uint32_t)d * kDaySec, 700);
    }
    const std::string before = fileText();
    CHECK(linesIn(before) == 6);
    panelday::ClientPanel held[6];
    for (int c = 0; c < 6; ++c) held[c] = gPanelClients[c].panel;

    // The save alone.
    gPanelDaysDirty = true;
    heapLeft(left);
    savePanelDaysIfDirty(true);
    const long failed = gAlloc.failed;
    heapLeft(-1);
    const std::string after = fileText();
    if (failed > 0) {
      CHECK(gPanelDaysDirty);
      CHECK_TEXT(after, before);
    } else {
      CHECK(!gPanelDaysDirty);
      CHECK_TEXT(after, before);
      ++wholeRuns;
    }
    for (int c = 0; c < 6; ++c) CHECK(samePanel(gPanelClients[c].panel, held[c]));
    // The retry, with memory again.
    gMillis += 300000;
    savePanelDaysIfDirty(false);
    CHECK(!gPanelDaysDirty);
    CHECK_TEXT(fileText(), before);
    if (failed == 0 && wholeRuns > 3) break;
  }
  CHECK(wholeRuns > 0);

  // The load: a line that there was no memory to read leaves the file to be read again. What
  // was read stays, nothing is half read or written meanwhile, and the next try, with memory,
  // has every client.
  freshServer();
  for (int c = 0; c < 6; ++c) {
    char uid[16];
    snprintf(uid, sizeof(uid), "dev:%d", c + 1);
    for (int d = 0; d < 14; ++d) dailyReport(uid, "Site", kDay0 + (uint32_t)d * kDaySec, 700 + (unsigned)c);
  }
  const std::string sixFile = fileText();
  panelday::ClientPanel held[6];
  for (int c = 0; c < 6; ++c) held[c] = gPanelClients[c].panel;
  int cleanLoads = 0;
  int shortLoads = 0;
  for (long left = 0; left < 400 && cleanLoads < 3; ++left) {
    loseRam({});
    gWrites = 0;
    heapLeft(left);
    loadPanelDays();
    const long failed = gAlloc.failed;
    heapLeft(-1);
    CHECK(gOpenFiles == 0);
    int loaded = 0;
    for (int c = 0; c < 6; ++c) {
      char uid[16];
      snprintf(uid, sizeof(uid), "dev:%d", c + 1);
      const bool isEmpty = panelday::empty(panelOf(uid));
      CHECK(isEmpty || samePanel(panelOf(uid), held[c]));
      loaded += isEmpty ? 0 : 1;
    }
    if (failed == 0) {
      CHECK(loaded == 6 && gPanelDaysTaken);
      ++cleanLoads;
      continue;
    }
    ++shortLoads;
    CHECK(loaded < 6 && !gPanelDaysTaken);
    CHECK(gSerial.find("ERROR: Panel days file not read whole (a read error, or no memory for a line)") != std::string::npos);
    CHECK(gSerial.find("WARNING: Panel day lines not read") == std::string::npos);  // they are not bad lines
    gPanelDaysDirty = true;
    savePanelDaysIfDirty(true);
    CHECK(gWrites == 0);
    gMillis += 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gPanelClientCount == 6);
    for (int c = 0; c < 6; ++c) CHECK(samePanel(gPanelClients[c].panel, held[c]));
    CHECK(gWrites == 1);
    CHECK_TEXT(fileText(), sixFile);
  }
  CHECK(cleanLoads > 0 && shortLoads > 0);
}

// No memory for the buffer the file is written from, or the one it is read into.
static void testNoBuffer() {
  freshServer();
  dailyReport("dev:1", "North", kDay0, 700);
  dailyReport("dev:2", "East", kDay0, 710);
  const std::string first = fileText();
  // The save: it fails, says so, and is tried again; the file is as it was.
  gMallocsToFail = 1;
  gSerial.clear();
  int writes = gWrites;
  dailyReport("dev:1", "North", kDay0 + kDaySec, 720);
  CHECK(gSerial.find("ERROR: Cannot allocate panel day save buffer") != std::string::npos);
  CHECK(gSerial.find("ERROR: Panel days not saved, trying again in 5 minutes") != std::string::npos);
  CHECK(gPanelDaysDirty && gWrites == writes);
  CHECK_TEXT(fileText(), first);
  gMillis += 300000;
  savePanelDaysIfDirty(false);
  CHECK(!gPanelDaysDirty && gWrites == writes + 1);
  const std::string second = fileText();
  CHECK(second != first && linesIn(second) == 2);
  const panelday::ClientPanel one = panelOf("dev:1");

  // The load: nothing is read and it says so; the file is closed, left as it was, and read at
  // the next try.
  loseRam({});
  gMallocsToFail = 1;
  loadPanelDays();
  CHECK(gMallocsToFail == 0);
  CHECK(gSerial.find("ERROR: Cannot allocate panel day load buffer") != std::string::npos);
  CHECK(gSerial.find("Panel days taken up") == std::string::npos);
  CHECK(panelday::empty(panelOf("dev:1")) && panelday::empty(panelOf("dev:2")));
  CHECK(!gPanelDaysTaken && gPanelDaysLoadTries == 1);
  CHECK(gOpenFiles == 0);
  CHECK_TEXT(fileText(), second);
  // With memory again it is all there.
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken);
  CHECK(samePanel(panelOf("dev:1"), one));
  CHECK(gOpenFiles == 0);
  // A file that is there but cannot be opened: said, nothing read, and no memory asked for.
  loseRam({});
  gOpensToFail = 1;
  const int mallocs = gMallocs;
  loadPanelDays();
  CHECK(gOpensToFail == 0 && gOpenFiles == 0 && gMallocs == mallocs);
  CHECK(panelday::empty(panelOf("dev:1")));
  CHECK(gSerial.find("posix error fopen /fs/panel_days.ndjson") != std::string::npos);
  CHECK(gSerial.find("ERROR: Panel days file did not open, or could not be looked for") != std::string::npos);
  CHECK(gSerial.find("Panel days taken up") == std::string::npos);
  CHECK(!gPanelDaysTaken && gPanelDaysLoadTries == 1);
  CHECK_TEXT(fileText(), second);
}

// The table of panels is full: a client it does not hold gets an entry only in place of a
// panel that the server has not heard of for two days, which then goes with its line of the
// file. While every panel in the table still reports, nothing of the newcomer's panel is kept,
// and the others keep their days. The table is the panels' own, apart from the clients'
// metadata, which has its own rule for a full table (the voltage heard of longest ago).
static void testFullTable() {
  freshServer();
  for (int c = 0; c < MAX_CLIENT_METADATA; ++c) {
    char uid[16];
    snprintf(uid, sizeof(uid), "dev:%d", c + 1);
    dailyReport(uid, "Site", kDay0 + (uint32_t)c, 700);
  }
  CHECK(gClientMetadataCount == MAX_CLIENT_METADATA && gPanelClientCount == MAX_CLIENT_METADATA);
  CHECK(linesIn(fileText()) == MAX_CLIENT_METADATA);
  // The file of 20 clients with one day each; with 14 days each it is still one line a client.
  for (int d = 1; d < 14; ++d) {
    for (int c = 0; c < MAX_CLIENT_METADATA; ++c) {
      char uid[16];
      snprintf(uid, sizeof(uid), "dev:%d", c + 1);
      dailyReport(uid, "Site", kDay0 + (uint32_t)d * kDaySec + (uint32_t)c, 700);
    }
  }
  const std::string full = fileText();
  CHECK(linesIn(full) == MAX_CLIENT_METADATA);
  printf("  (20 clients with 14 days each: a file of %zu bytes)\n", full.size());
  // dev:1 says something of its alarm after its last day: its panel is now the one heard of
  // latest, while its metadata still has the oldest voltage.
  gNow = (double)(kDay0 + 14UL * kDaySec);
  alarmNote("{\"c\":\"dev:1\",\"s\":\"Site\",\"y\":\"solar\",\"t\":1797580800,\"alert\":\"panel_ok\",\"h\":27,\"bv\":12.9,"
            "\"av\":18.4}",
            gNow);
  CHECK(panelOf("dev:1").saidAt == 1797580800UL);
  // A 21st client. The panel heard of longest ago is dev:2's, a day before: it still reports,
  // and does not give way. Nothing of the newcomer's panel is kept, nothing is written, and the
  // log says so. Of the metadata, which has its own rule, dev:1's goes.
  {
    const std::string before = fileText();
    const int writes = gWrites;
    gSerial.clear();
    gLog.clear();
    dailyReport("dev:21", "Site", kDay0 + 14UL * kDaySec, 650);
    CHECK(gClientMetadataCount == MAX_CLIENT_METADATA && gPanelClientCount == MAX_CLIENT_METADATA);
    CHECK(findClientMetadata("dev:1") == nullptr && findClientMetadata("dev:2") != nullptr);
    CHECK(findPanelClient("dev:21") == nullptr && findPanelClient("dev:2") != nullptr && findPanelClient("dev:1") != nullptr);
    CHECK(gSerial.find("WARNING: Panel days full (20) - those of dev:21 are not kept\n") != std::string::npos);
    CHECK(gSerial.find("dropping those of") == std::string::npos);
    CHECK(logHas("Panel days not kept for a client (table full)", "warn"));
    CHECK(!logHas("Panel days dropped for a client (table full)", "warn"));
    CHECK(gSerial.find("Panel day from dev:21: sun for") == std::string::npos);
    CHECK(gWrites == writes && !gPanelDaysDirty);
    CHECK_TEXT(fileText(), before);
    CHECK(gEmails.empty());
    // The site page has no badge for it, and still has the panel of the client whose metadata went.
    CHECK_TEXT(pageJson("dev:21"), "{}");
    CHECK(pageJson("dev:1").find("\"pan\":{\"st\":\"ok\"") != std::string::npos);
    // Its panel alarm is not kept either. Its text message and its email do not depend on that,
    // and go out.
    gSerial.clear();
    const size_t texts = gSms.size();
    gNow = (double)(kDay0 + 14UL * kDaySec) + 7200.0;
    alarmNote("{\"c\":\"dev:21\",\"s\":\"Site\",\"y\":\"solar\",\"t\":1797588000,\"alert\":\"panel_dark\",\"h\":26,"
              "\"avMax\":0.3,\"bv\":12.6,\"av\":0.2,\"se\":true}",
              gNow);
    CHECK(findPanelClient("dev:21") == nullptr && gPanelClientCount == MAX_CLIENT_METADATA);
    CHECK(gSerial.find("WARNING: Panel days full (20) - those of dev:21 are not kept\n") != std::string::npos);
    CHECK(gWrites == writes && !gPanelDaysDirty);
    CHECK_TEXT(fileText(), before);
    CHECK(gSms.size() == texts + 1 && gEmails.size() == 1);
    CHECK_TEXT(gSms.empty() ? "" : gSms.back(),
               "Site: no sun on the solar panel for 26 h: it read 0.3V at most (battery 12.6V). Check its fuse, breaker "
               "and cable.");
    CHECK_TEXT(gEmails.empty() ? "" : gEmails.back().message, gSms.empty() ? "" : gSms.back());
    CHECK(logHas("Solar panel of dev:21: no steady sun for 26 h (it read 0.3 V at most)", "warn"));
  }
  // Two more days in which all 21 report, each at its second of the day: the 20 in the table
  // keep their two weeks, day by day, and the 21st is never one of them. (Were the panel heard
  // of longest ago to give way to it whatever its age, dev:21's report would take dev:2's
  // place, dev:2's report the next morning dev:3's, and so on: in a day all 20 would have lost
  // their days, and from then on each would hold one day.)
  for (int d = 14; d < 16; ++d) {
    gSerial.clear();
    for (int c = 0; c < MAX_CLIENT_METADATA + 1; ++c) {
      char uid[16];
      snprintf(uid, sizeof(uid), "dev:%d", c + 1);
      dailyReport(uid, "Site", kDay0 + (uint32_t)d * kDaySec + (uint32_t)c + (c == MAX_CLIENT_METADATA ? 3600UL : 0UL), 700);
    }
    CHECK(gPanelClientCount == MAX_CLIENT_METADATA && findPanelClient("dev:21") == nullptr);
    CHECK(gSerial.find("dropping those of") == std::string::npos);
    for (int c = 0; c < MAX_CLIENT_METADATA; ++c) {
      char uid[16];
      snprintf(uid, sizeof(uid), "dev:%d", c + 1);
      const panelday::ClientPanel &panel = panelOf(uid);
      CHECK(panel.strip.size() == 14);
      CHECK(panel.strip.size() == 14 && panel.strip.newest()->end == kDay0 + (uint32_t)d * kDaySec + (uint32_t)c);
      CHECK(panel.strip.size() == 14 && panel.strip.at(0).end == kDay0 + (uint32_t)(d - 13) * kDaySec + (uint32_t)c);
    }
    CHECK(linesIn(fileText()) == MAX_CLIENT_METADATA && fileText().find("\"c\":\"dev:21\"") == std::string::npos);
  }
  // dev:5 goes quiet. A day later it is still the others' equal ...
  for (int d = 16; d < 18; ++d) {
    gSerial.clear();
    gLog.clear();
    for (int c = 0; c < MAX_CLIENT_METADATA + 1; ++c) {
      if (c == 4) continue;
      char uid[16];
      snprintf(uid, sizeof(uid), "dev:%d", c + 1);
      if (c == MAX_CLIENT_METADATA && d == 17) {
        // ... and two days and a second after its last report it gives way: to the day, not
        // yet (48 hours exactly), ...
        dailyReport(uid, "Site", kDay0 + 17UL * kDaySec + 4UL, 700);
        CHECK(findPanelClient("dev:21") == nullptr && findPanelClient("dev:5") != nullptr);
        CHECK(gSerial.find("dropping those of") == std::string::npos);
      }
      dailyReport(uid, "Site", kDay0 + (uint32_t)d * kDaySec + (uint32_t)c + (c == MAX_CLIENT_METADATA ? 3600UL : 0UL), 700);
    }
    if (d == 16) {
      CHECK(findPanelClient("dev:21") == nullptr && panelOf("dev:5").strip.size() == 14);
      CHECK(gSerial.find("dropping those of") == std::string::npos);
    }
  }
  // ... and then it does, with its line of the file.
  CHECK(gPanelClientCount == MAX_CLIENT_METADATA);
  CHECK(findPanelClient("dev:5") == nullptr && panelOf("dev:21").strip.size() == 1);
  CHECK(gSerial.find("WARNING: Panel days full (20) - dropping those of dev:5\n") != std::string::npos);
  CHECK(logHas("Panel days dropped for a client (table full)", "warn"));
  CHECK(linesIn(fileText()) == MAX_CLIENT_METADATA && !gPanelDaysDirty);
  CHECK(fileText().find("\"c\":\"dev:5\"") == std::string::npos && fileText().find("\"c\":\"dev:21\"") != std::string::npos);
  CHECK(panelOf("dev:1").strip.size() == 14 && panelOf("dev:20").strip.size() == 14);
  // When dev:5 reports again the table is full of panels that still report, and it is the one
  // that is not kept.
  gSerial.clear();
  dailyReport("dev:5", "Site", kDay0 + 18UL * kDaySec + 4UL, 700);
  CHECK(findPanelClient("dev:5") == nullptr && gPanelClientCount == MAX_CLIENT_METADATA);
  CHECK(gSerial.find("WARNING: Panel days full (20) - those of dev:5 are not kept\n") != std::string::npos);
  CHECK(panelOf("dev:21").strip.size() == 1);
  // A note of a client that the table does not hold gives way to nobody when its own time is
  // from before the panels were last heard of: one that arrives late, or with a clock far behind.
  gSerial.clear();
  dailyReport("dev:30", "Site", kDay0 - 30UL * kDaySec, 700);
  CHECK(findPanelClient("dev:30") == nullptr && gPanelClientCount == MAX_CLIENT_METADATA);
  CHECK(gSerial.find("WARNING: Panel days full (20) - those of dev:30 are not kept\n") != std::string::npos);
  // dev:1 for dev:5 again in what follows.
  CHECK(removeClientMetadata("dev:21"));
  dailyReport("dev:5", "Site", kDay0 + 18UL * kDaySec + 4UL, 700);
  CHECK(panelOf("dev:5").strip.size() == 1 && gPanelClientCount == MAX_CLIENT_METADATA);
  restartServer({});
  CHECK(gSerial.find("Panel days taken up for clients: 20\n") != std::string::npos);
  CHECK(panelOf("dev:20").strip.size() == 14 && panelOf("dev:5").strip.size() == 1 && panelOf("dev:1").strip.size() == 14);
  // A panel that is removed makes room: the next new client drops nobody's days.
  CHECK(removeClientMetadata("dev:1"));
  CHECK(gPanelClientCount == MAX_CLIENT_METADATA - 1);
  gSerial.clear();
  dailyReport("dev:22", "Site", kDay0 + 15UL * kDaySec, 650);
  CHECK(gPanelClientCount == MAX_CLIENT_METADATA);
  CHECK(gSerial.find("Panel days full") == std::string::npos);
  CHECK(linesIn(fileText()) == MAX_CLIENT_METADATA);
  CHECK(panelOf("dev:22").strip.size() == 1);  // its place held another panel's days before
  // No id is no client.
  CHECK(findPanelClient(nullptr) == nullptr && findPanelClient("") == nullptr);
  CHECK(findOrCreatePanelClient("", kDay0) == nullptr && findOrCreatePanelClient(nullptr, kDay0) == nullptr);
  CHECK(gPanelClientCount == MAX_CLIENT_METADATA);
  // Neither is an id that is not a device's: handleDaily() lets none through, and notePanelDay()
  // itself keeps nothing for one and drops nobody's days for it.
  {
    JsonDocument dayDoc;
    CHECK(!deserializeJson(dayDoc, "{\"seen\":1440,\"sun\":700,\"vMax\":19.2,\"wMax\":54.9}"));
    const std::string before = fileText();
    const int writes = gWrites;
    gSerial.clear();
    notePanelDay("860000000000030", dayDoc.as<JsonObjectConst>(), kDay0 + 16UL * kDaySec, kDirectReport, kOwnTime);
    CHECK(gPanelClientCount == MAX_CLIENT_METADATA && findPanelClient("860000000000030") == nullptr);
    CHECK(gWrites == writes && !gPanelDaysDirty);
    CHECK(gSerial.find("Panel days full") == std::string::npos && gSerial.find("Panel day from") == std::string::npos);
    CHECK_TEXT(fileText(), before);
  }

  // A file with more lines than the table holds (it cannot write one): the panels heard of
  // longest ago give way as the lines are read, and the file follows at loop()'s next write.
  std::string many;
  for (int c = 0; c < MAX_CLIENT_METADATA + 2; ++c) {
    char line[96];
    snprintf(line, sizeof(line), "{\"c\":\"dev:%d\",\"pd\":[1,0,0,%lu,0,0]}\n", c + 1,
             (unsigned long)(kDay0 + (c == 5 ? 0UL : 1000UL + (unsigned long)c)));
    many += line;
  }
  writeFileText(many);
  restartServer({});
  CHECK(gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA);
  CHECK(findPanelClient("dev:6") == nullptr);   // the oldest: it gave way to the 21st line
  CHECK(findPanelClient("dev:1") == nullptr);   // the next oldest: to the 22nd
  CHECK(findPanelClient("dev:21") != nullptr && findPanelClient("dev:22") != nullptr);
  CHECK(gSerial.find("Panel days taken up for clients: 22\n") != std::string::npos);
  CHECK(gPanelDaysDirty);
  int writes = gWrites;
  gMillis += 300000;
  loopPanels();
  CHECK(gWrites == writes + 1 && !gPanelDaysDirty);
  CHECK(linesIn(fileText()) == MAX_CLIENT_METADATA);
  CHECK(fileText().find("\"c\":\"dev:6\"") == std::string::npos && fileText().find("\"c\":\"dev:1\"") == std::string::npos);
  // ... also when the panel heard of longest ago is the last of the table.
  many.clear();
  for (int c = 0; c < MAX_CLIENT_METADATA + 1; ++c) {
    char line[96];
    snprintf(line, sizeof(line), "{\"c\":\"dev:%d\",\"pd\":[1,0,0,%lu,0,0]}\n", c + 1,
             (unsigned long)(kDay0 + (c == MAX_CLIENT_METADATA - 1 ? 0UL : 1000UL + (unsigned long)c)));
    many += line;
  }
  writeFileText(many);
  restartServer({});
  CHECK(gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA);
  CHECK(findPanelClient("dev:20") == nullptr && findPanelClient("dev:1") != nullptr);
  CHECK(findPanelClient("dev:21") != nullptr);
}

// ---------------------------------------------------------------------------------------------
// The file of panel days, read late
// ---------------------------------------------------------------------------------------------
// A client's alarm note about its panel, of the time `at`: no sun for `hours`, or, with 0, the
// sun is back. `text`: the client asks for a text message.
static void panelNote(const char *uid, uint32_t at, unsigned hours, bool text = false) {
  char note[256];
  snprintf(note, sizeof(note),
           "{\"c\":\"%s\",\"s\":\"Site\",\"y\":\"solar\",\"t\":%lu,\"alert\":\"%s\",\"h\":%u,\"avMax\":0.3,\"bv\":12.6%s}",
           uid, (unsigned long)at, hours > 0 ? "panel_dark" : "panel_ok", hours > 0 ? hours : 30U,
           text ? ",\"se\":true" : "");
  gNow = (double)at + 100.0;
  alarmNote(note, (double)at + 90.0);
}

static std::vector<std::string> sortedLines(const std::string &text) {
  std::vector<std::string> lines;
  size_t from = 0;
  while (from < text.size()) {
    size_t to = text.find('\n', from);
    if (to == std::string::npos) to = text.size();
    lines.push_back(text.substr(from, to - from));
    from = to + 1;
  }
  std::sort(lines.begin(), lines.end());
  return lines;
}

// What a server holds of the panels and has in its file.
struct Outcome {
  std::vector<std::string> lines;  // the file's lines, sorted: their order is the table's, which a late read changes
  std::vector<std::string> uids;   // the table's clients, sorted
  std::vector<panelday::ClientPanel> panels;  // ... and their panels
  size_t emails;                   // the emails that went out
};
static Outcome outcomeNow() {
  Outcome now;
  now.lines = sortedLines(fileText());
  for (uint8_t i = 0; i < gPanelClientCount; ++i) now.uids.push_back(gPanelClients[i].clientUid);
  std::sort(now.uids.begin(), now.uids.end());
  for (const std::string &uid : now.uids) now.panels.push_back(panelOf(uid.c_str()));
  now.emails = gEmails.size();
  return now;
}
// The same table and the same file. (The emails are compared where they are to be the same.)
static bool sameOutcome(const Outcome &a, const Outcome &b) {
  if (a.lines != b.lines || a.uids != b.uids) return false;
  for (size_t i = 0; i < a.panels.size(); ++i) {
    if (!samePanel(a.panels[i], b.panels[i])) return false;
  }
  return true;
}

// What arrives at a server, a note after the other.
typedef std::vector<std::function<void()>> Notes;

// A server starts with `file` as its file of panel days, `notes` arrive, and loop() runs five
// minutes after the start. With `late` the file does not open at the start: the notes arrive
// while it is still to be read, and that pass of loop() reads it.
static Outcome serverAfter(const std::string &file, const Notes &notes, bool late) {
  writeFileText(file);
  loseRam({});
  gEmails.clear();
  gOpensToFail = late ? 1 : 0;
  loadPanelDays();
  CHECK(gPanelDaysTaken == !late);
  for (const auto &note : notes) note();
  CHECK(gPanelDaysTaken == !late);
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gOpenFiles == 0 && !gPanelDaysDirty && gPanelWaiting.size() == 0);
  for (uint8_t i = 0; i < gPanelClientCount; ++i) CHECK(gPanelClients[i].panel.owed == 0);
  return outcomeNow();
}

// The file of panel days is there and cannot be read whole just now (the review's fourth
// round). It is kept as it is and not written, and loop() reads it five minutes later. The days
// and alarms that arrive meanwhile wait, and are taken once the file is read, in the order they
// arrived: each then does what it does at a server that read the file first (the fifth round;
// before, they went into a table without the file's days, and the two were put together later).
static void testFileNotReadYet() {
  const std::string::size_type npos = std::string::npos;
  const char *const kKept = "WARNING: Panel days file kept as it is, trying again in 5 minutes";
  const char *const kNotWhole = "ERROR: Panel days file not read whole (a read error, or no memory for a line)";
  const char *const kNotOpen = "ERROR: Panel days file did not open, or could not be looked for";
  const char *const kUnreadLog = "Stored panel days file could not be read: the next save moves it aside and starts a new one";
  const char *const kFirstLog = "Panel days file not read whole, trying again";
  const char *const kGivenUpLog = "Panel days file could not be read, given up";
  const char *const kTaken = "Panel days, alarms and removals that waited for the file, now taken: ";
  // Two clients. The first drops out, and its alert went out.
  freshServer();
  for (int d = 0; d < 9; ++d) dailyReport("dev:1", "North", kDay0 + (uint32_t)d * kDaySec, d < 7 ? 829 : 260);
  for (int d = 0; d < 3; ++d) dailyReport("dev:2", "East", kDay0 + (uint32_t)d * kDaySec, 700);
  CHECK(gEmails.size() == 1);
  const std::string file = fileText();
  CHECK(linesIn(file) == 2);
  const size_t firstLine = file.find('\n') + 1;
  const panelday::ClientPanel one = panelOf("dev:1");
  const panelday::ClientPanel two = panelOf("dev:2");
  CHECK(one.usualSunMin == 829 && one.owed == 0);
  const std::string pageTwo = pageJson("dev:2");
  CHECK(pageTwo.find("\"pan\":{") != npos);
  // What arrives below: a day of the first client, an alarm of the second, and a client that is new.
  const uint32_t day9 = kDay0 + 9UL * kDaySec;
  const Notes arrive = {
      [day9] { dailyReport("dev:1", "North", day9, 250); },
      [day9] { panelNote("dev:2", day9 + 600UL, 26); },
      [day9] { dailyReport("dev:3", "South", day9, 640); },
  };
  // What the server holds when it reads the file first and then hears that ...
  uint16_t changes = 0;
  panelday::ClientPanel wantOne = one;
  CHECK(wantOne.addDay(dayMark(day9, 250), 0, &changes) && changes == 0);
  panelday::ClientPanel wantTwo = two;
  CHECK(wantTwo.say(day9 + 600UL, 26));
  panelday::ClientPanel wantThree;
  memset(&wantThree, 0, sizeof(wantThree));
  CHECK(wantThree.addDay(dayMark(day9, 640), 0, &changes));
  // ... as such a server has it.
  const Outcome first = serverAfter(file, arrive, false);
  CHECK(first.uids.size() == 3 && first.lines.size() == 3 && first.emails == 0);
  CHECK(samePanel(panelOf("dev:1"), wantOne) && samePanel(panelOf("dev:2"), wantTwo) &&
        samePanel(panelOf("dev:3"), wantThree));

  // The ways a read fails for a reason that may pass.
  for (int way = 0; way < 6; ++way) {
    writeFileText(file);
    loseRam({"dev:1", "dev:2"});
    gEmails.clear();
    gLog.clear();
    gWrites = 0;
    gOpens = 0;
    gStats = 0;
    const char *said = kNotWhole;
    bool firstTaken = false;   // dev:1's line was read at the first try
    bool secondTaken = false;  // dev:2's
    if (way == 0) {            // it is there, and did not open
      gOpensToFail = 1;
      said = kNotOpen;
    } else if (way == 1) {     // ... and fopen() did not say why: stat() finds it there
      gOpensToFail = 1;
      gOpenErrno = 0;
      errno = ENOENT;          // an older one, which is not about this file
      said = kNotOpen;
    } else if (way == 2) {     // no memory for the line it is read into
      gMallocsToFail = 1;
      said = "ERROR: Cannot allocate panel day load buffer";
    } else if (way == 3) {     // a read error before any line
      gReadsToFail = 1;
      gReadFailAfter = 0;
    } else if (way == 4) {     // a read error after the first line
      gReadsToFail = 1;
      gReadFailAfter = (long)firstLine;
      firstTaken = true;
    } else {                   // no memory for the first line's JSON; the second is read
      heapLeft(0, 1);
      secondTaken = true;
    }
    const bool anyTaken = firstTaken || secondTaken;
    loadPanelDays();  // setup()
    heapLeft(-1);
    CHECK(!gPanelDaysTaken && gPanelDaysLoadTries == 1);
    CHECK(gOpens == 1 && gOpenFiles == 0);
    // A look before the open (tankalarm_posix_fopen_stored()), and one after the try that did not
    // read (storeNoteLoad()).
    CHECK(gStats == 2);
    CHECK(gSerial.find(said) != npos);
    CHECK(gSerial.find(kKept) != npos);
    CHECK(gSerial.find("WARNING: Panel day lines not read") == npos);  // a line without memory is no bad line
    if (way >= 3) {
      CHECK(gSerial.find(std::string("Panel days taken up for clients: ") + (anyTaken ? "1\n" : "0\n")) != npos);
    } else {
      CHECK(gSerial.find("Panel days taken up") == npos);
    }
    CHECK(gSerial.find(kTaken) == npos);  // nothing is taken before the file is settled
    CHECK(gLog.size() == 2 && logHas(kFirstLog, "warn") && storeLogHas(kUnreadLog, "error"));
    CHECK(gStored[STORE_PANEL_DAYS] == TANKALARM_STORED_UNREAD);
    // What was read is in the table, and nothing else.
    CHECK(firstTaken ? samePanel(panelOf("dev:1"), one) : panelday::empty(panelOf("dev:1")));
    CHECK(secondTaken ? samePanel(panelOf("dev:2"), two) : panelday::empty(panelOf("dev:2")));
    CHECK(gPanelClientCount == (anyTaken ? 1 : 0));

    // Meanwhile the file is not written, whoever asks: the table may lack what it holds.
    gPanelDaysDirty = true;
    savePanelDaysIfDirty(true);
    CHECK(gWrites == 0 && gPanelDaysDirty);
    // A day, an alarm and a client that is new arrive. They wait: the table stays as the try
    // left it, and the file as it was.
    for (const auto &note : arrive) note();
    CHECK(gWrites == 0 && gPanelDaysDirty && !gPanelDaysTaken);
    CHECK_TEXT(fileText(), file);
    CHECK(gPanelWaiting.size() == 3 && gPanelWaiting.dropped() == 0);
    CHECK(gPanelClientCount == (anyTaken ? 1 : 0));
    CHECK(firstTaken ? samePanel(panelOf("dev:1"), one) : panelday::empty(panelOf("dev:1")));
    CHECK(secondTaken ? samePanel(panelOf("dev:2"), two) : panelday::empty(panelOf("dev:2")));
    CHECK(findPanelClient("dev:3") == nullptr);
    CHECK(gSerial.find("Panel day from dev:1 waits for the file of panel days\n") != npos);
    CHECK(gSerial.find("Panel alarm from dev:2 waits for the file of panel days\n") != npos);
    CHECK(gSerial.find("Panel day from dev:3 waits for the file of panel days\n") != npos);
    CHECK(gSerial.find("Too many wait") == npos && gSerial.find("Panel day from dev:1: sun for") == npos);
    CHECK(gEmails.empty());
    // The site page shows a panel as its line has it, once that was read, and nothing before.
    CHECK_TEXT(pageJson("dev:2"), secondTaken ? pageTwo : "{}");
    CHECK_TEXT(pageJson("dev:3"), "{}");

    // loop() leaves the file alone until five minutes after the try ...
    const int opens = gOpens;
    gMillis = 1000 + 299999;
    loopPanels();
    CHECK(gOpens == opens && !gPanelDaysTaken && gWrites == 0 && gPanelWaiting.size() == 3);
    // ... and then reads it, and takes what waited. Each panel is what it is at the server that
    // read the file first.
    gSerial.clear();
    gMillis = 1000 + 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 1);
    CHECK(gOpens == opens + 1 && gOpenFiles == 0);
    // (A line that the first try took up is passed over.)
    CHECK(gSerial.find(std::string("Panel days taken up for clients: ") + (anyTaken ? "1\n" : "2\n")) != npos);
    CHECK(gSerial.find(std::string(kTaken) + "3\n") != npos);
    CHECK(gSerial.find("Panel day from dev:1: sun for 250 of 1440 min, 19.2 V at most, 54.9 W at best\n") != npos);
    CHECK(gSerial.find("ERROR") == npos && gSerial.find("WARNING") == npos);
    CHECK(gPanelWaiting.size() == 0);
    CHECK(samePanel(panelOf("dev:1"), wantOne));
    CHECK(samePanel(panelOf("dev:2"), wantTwo));
    CHECK(samePanel(panelOf("dev:3"), wantThree));
    CHECK(gPanelClientCount == 3);
    CHECK(!logHas(kGivenUpLog, "error"));
    // The same pass of loop() writes the file, with all of it: the lines of the server that
    // read it first.
    CHECK(gWrites == 1 && !gPanelDaysDirty);
    const std::string merged = fileText();
    CHECK(linesIn(merged) == 3 && merged != file);
    CHECK(sameOutcome(outcomeNow(), first));
    CHECK(pageJson("dev:2").find("\"pan\":{\"st\":\"noSun\"") != npos);
    // No alert a second time: the one for dev:1 went out before the restart.
    CHECK(gEmails.empty());
    // loop() has nothing more to read or to write.
    gMillis += 900000;
    loopPanels();
    CHECK(gOpens == opens + 1 && gWrites == 1);
    // A restart reads the same back.
    restartServer({});
    CHECK(samePanel(panelOf("dev:1"), wantOne) && samePanel(panelOf("dev:2"), wantTwo) &&
          samePanel(panelOf("dev:3"), wantThree));
    CHECK_TEXT(fileText(), merged);
  }

  // A file that never reads whole is given up at the sixth try: the one at the start and five
  // of loop()'s, five minutes apart. What was read of it and what waited is then all there is,
  // and the next write takes the file's place.
  writeFileText(file);
  loseRam({});
  gLog.clear();
  gWrites = 0;
  gOpens = 0;
  gReadsToFail = 100;
  gReadFailAfter = (long)firstLine;  // every try reads dev:1's line, and no further
  loadPanelDays();
  CHECK(samePanel(panelOf("dev:1"), one) && panelday::empty(panelOf("dev:2")));
  dailyReport("dev:3", "South", day9, 640);
  CHECK(gPanelClientCount == 1 && gPanelWaiting.size() == 1);
  for (int n = 2; n <= 5; ++n) {
    gMillis += 300000;
    gSerial.clear();
    loopPanels();
    CHECK(gPanelDaysLoadTries == n && !gPanelDaysTaken && gWrites == 0);
    CHECK(gOpens == n && gOpenFiles == 0);
    CHECK(gSerial.find("Panel days taken up for clients: 0\n") != npos);  // dev:1's is passed over
    CHECK(gSerial.find(kKept) != npos);
    CHECK(gPanelClientCount == 1 && gPanelWaiting.size() == 1 && gSerial.find(kTaken) == npos);
  }
  {
    int said = 0;
    for (const LogLine &l : gLog) said += l.message == kFirstLog ? 1 : 0;
    CHECK(said == 1);  // in the server's log once, not at every try
  }
  CHECK(!logHas(kGivenUpLog, "error"));
  CHECK_TEXT(fileText(), file);
  gMillis += 299999;
  loopPanels();
  CHECK(gPanelDaysLoadTries == 5 && gOpens == 5);
  gMillis += 1;
  gSerial.clear();
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 6 && gOpens == 6);
  CHECK(gSerial.find("ERROR: Panel days file given up: the days it holds that could not be read are lost") != npos);
  CHECK(gSerial.find(kKept) == npos);
  CHECK(logHas(kGivenUpLog, "error"));
  // dev:1 was read and dev:3 waited: both are written. dev:2's line is lost.
  CHECK(gSerial.find(std::string(kTaken) + "1\n") != npos && gPanelWaiting.size() == 0);
  CHECK(gWrites == 1 && !gPanelDaysDirty && gPanelClientCount == 2);
  CHECK(samePanel(panelOf("dev:1"), one) && samePanel(panelOf("dev:3"), wantThree));
  CHECK(linesIn(fileText()) == 2 && fileText().find("\"c\":\"dev:2\"") == npos);
  CHECK(fileText().find("\"c\":\"dev:1\"") != npos && fileText().find("\"c\":\"dev:3\"") != npos);
  // loop() tries no more.
  gMillis += 900000;
  loopPanels();
  CHECK(gOpens == 6 && gWrites == 1);
  noFaults();
  // One reason after another, and the fourth try reads it: nothing is given up.
  writeFileText(file);
  loseRam({});
  gLog.clear();
  gOpensToFail = 1;
  loadPanelDays();
  gMillis += 300000;
  gMallocsToFail = 1;
  loopPanels();
  gMillis += 300000;
  gReadsToFail = 1;
  gReadFailAfter = (long)firstLine;
  loopPanels();
  CHECK(!gPanelDaysTaken && gPanelDaysLoadTries == 3 && gPanelClientCount == 1);
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 3);
  CHECK(samePanel(panelOf("dev:1"), one) && samePanel(panelOf("dev:2"), two));
  CHECK(!logHas(kGivenUpLog, "error"));
  CHECK_TEXT(fileText(), file);

  // An alarm note that arrives while the file is still to be read: its text message and its
  // email go out at once, and what it says of the alarm waits for the file.
  writeFileText(file);
  loseRam({"dev:2"});
  gSms.clear();
  gEmails.clear();
  gLog.clear();
  gOpensToFail = 1;
  loadPanelDays();
  panelNote("dev:2", day9 + 600UL, 26, true);
  CHECK(gSms.size() == 1 && gEmails.size() == 1);
  CHECK(!gSms.empty() && gSms[0].find("no sun on the solar panel for 26 h") != npos);
  CHECK(logHas("Solar panel of dev:2: no steady sun for 26 h (it read 0.3 V at most)", "warn"));
  CHECK(panelday::empty(panelOf("dev:2")) && gPanelWaiting.size() == 1 && gPanelClientCount == 0);
  CHECK_TEXT(emailLines(0.0), "null");
  gMillis += 300000;
  loopPanels();
  CHECK(samePanel(panelOf("dev:2"), wantTwo) && gSms.size() == 1 && gEmails.size() == 1);
  CHECK(pageJson("dev:2").find("\"pan\":{\"st\":\"noSun\"") != npos);
  CHECK(emailLines(0.0).find("\"client\":\"dev:2\"") != npos);
  CHECK(fileText().find("\"c\":\"dev:2\",\"pd\":[2,0,26,") != npos);
  gSms.clear();

  // The day that begins a dropping out arrives while the file is still to be read. The server
  // cannot tell then (the week it is held against is in the file), and tells when the file is
  // read: the alert is owed from there, in the file too, and goes out in the same pass of
  // loop().
  freshServer();
  for (int d = 0; d < 8; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, d < 7 ? 829 : 266);
  CHECK(gEmails.empty());
  const std::string eightDays = fileText();
  loseRam({kSilas});
  gLog.clear();
  gWrites = 0;
  gOpensToFail = 1;
  loadPanelDays();
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  CHECK(gEmails.empty() && panelday::empty(panelOf(kSilas)) && gPanelWaiting.size() == 1);
  CHECK(!logHas("is dropping out", "warn"));
  CHECK_TEXT(pageJson(kSilas), "{}");
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken);
  CHECK(panelOf(kSilas).usualSunMin == 829 && panelOf(kSilas).strip.size() == 9);
  CHECK(logHas("Solar panel of dev:860000000000001 is dropping out: sun for much less of the day than is usual", "warn"));
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0);
  if (!gEmails.empty()) {
    CHECK(gEmails[0].message.rfind("dev:860000000000001: the solar panel is dropping out.", 0) == 0);
    // When the email went out the file had the alert as owed: a restart between the two sends
    // it a second time, and does not lose it.
    CHECK(gEmails[0].fileThen.rfind(kSilasHead + "1,", 0) == 0);
  }
  CHECK(gWrites == 2 && !gPanelDaysDirty);
  CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);
  CHECK(pageJson(kSilas).find("\"st\":\"drop\"") != npos);
  // The Notecard does not take the email in that pass: owed, in the file, and sent five minutes
  // later.
  writeFileText(eightDays);
  loseRam({kSilas});
  gEmails.clear();
  gWrites = 0;
  gOpensToFail = 1;
  loadPanelDays();
  dailyReport(kSilas, "Silas", kDay0 + 8UL * kDaySec, 250);
  gCardReplies = {CARD_ERR, CARD_SILENT};
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gEmails.empty() && panelOf(kSilas).owed == panelday::OWED_DROP);
  CHECK(gWrites == 1 && !gPanelDaysDirty && fileText().rfind(kSilasHead + "1,", 0) == 0);
  gMillis += 299999;
  loopPanels();
  CHECK(gEmails.empty());
  gMillis += 1;
  loopPanels();
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0 && gWrites == 2);
  CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);
  // Days that wait and, taken, begin a dropping out: told once, when the file is read, and not
  // again.
  freshServer();
  for (int d = 0; d < 3; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  loseRam({kSilas});
  gOpensToFail = 1;
  loadPanelDays();
  for (int d = 3; d < 12; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, d < 10 ? 829 : 250);
  CHECK(gEmails.empty() && panelday::empty(panelOf(kSilas)) && gPanelWaiting.size() == 9);
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && panelOf(kSilas).strip.size() == 12 && panelOf(kSilas).usualSunMin == 829);
  CHECK(gEmails.size() == 1 && panelOf(kSilas).owed == 0);
  gMillis += 300000;
  loopPanels();
  CHECK(gEmails.size() == 1);

  // A client removed while the file is still to be read may have a line there. The removal
  // waits its turn among what arrives, and nothing is touched meanwhile; when the file is read
  // it is carried out, and the line goes with the write that follows. (Before the sixth round an
  // entry with nothing in it stood for the client, which a full table could not hold.)
  const char *const kGoneWaits = "Removal of the panel days of dev:2 waits for the file of panel days\n";
  writeFileText(file);
  loseRam({"dev:1", "dev:2"});
  gWrites = 0;
  gOpensToFail = 1;
  loadPanelDays();
  gSerial.clear();
  CHECK(removeClientMetadata("dev:2"));  // its metadata went
  CHECK(findClientMetadata("dev:2") == nullptr);
  CHECK(gPanelClientCount == 0 && findPanelClient("dev:2") == nullptr);
  CHECK(gPanelWaiting.size() == 1 && gPanelWaiting.at(0).kind == panelday::ARRIVAL_GONE &&
        strcmp(gPanelWaiting.at(0).uid, "dev:2") == 0);
  CHECK(gSerial.find(kGoneWaits) != npos);
  CHECK(gWrites == 0 && gPanelDaysDirty == false);
  CHECK_TEXT(fileText(), file);
  CHECK_TEXT(pageJson("dev:2"), "{}");
  CHECK_TEXT(emailLines(0.0), "null");
  gSerial.clear();
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelClientCount == 1);
  CHECK(findPanelClient("dev:2") == nullptr && samePanel(panelOf("dev:1"), one));
  CHECK(gSerial.find("Panel days taken up for clients: 2\n") != npos);  // both lines are read, ...
  CHECK(gSerial.find(std::string(kTaken) + "1\n") != npos);             // ... and then the removal is taken
  CHECK(gPanelWaiting.size() == 0);
  CHECK(gWrites == 1 && !gPanelDaysDirty && linesIn(fileText()) == 1 && fileText().find("\"c\":\"dev:2\"") == npos);
  // A restart: the client stays gone.
  restartServer({});
  CHECK(gPanelClientCount == 1 && findPanelClient("dev:2") == nullptr && samePanel(panelOf("dev:1"), one));
  // Removed when its line was read already (the first try got that far): its panel stays in the
  // table as the line has it until the file is read to its end, and goes then.
  writeFileText(file);
  loseRam({});
  gWrites = 0;
  gReadsToFail = 1;
  gReadFailAfter = (long)firstLine;
  loadPanelDays();
  CHECK(samePanel(panelOf("dev:1"), one));
  CHECK(removeClientMetadata("dev:1"));  // for its panel: the server holds no metadata here
  CHECK(gPanelClientCount == 1 && samePanel(panelOf("dev:1"), one) && gPanelWaiting.size() == 1);
  CHECK(!removeClientMetadata("dev:1"));  // a second time: its removal waits already
  CHECK(gPanelWaiting.size() == 1);
  CHECK_TEXT(fileText(), file);
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelClientCount == 1 && findPanelClient("dev:1") == nullptr);
  CHECK(samePanel(panelOf("dev:2"), two));
  CHECK(gWrites == 1 && linesIn(fileText()) == 1 && fileText().find("\"c\":\"dev:1\"") == npos);
  // Removed after it reported since the start: what arrived of it before the removal goes with
  // its panel, and what waits of the others stays. It reports again before the file is read: a
  // new panel, which neither the file's line nor what arrived before the removal comes back
  // into. The server that reads the file at its start and hears the same holds the same.
  {
    const Notes removed = {
        [day9] { panelNote("dev:2", day9 + 600UL, 26); },
        [day9] { dailyReport("dev:3", "South", day9, 640); },
        [day9] { dailyReport("dev:2", "East", day9, 700); },
        [] { removeClientMetadata("dev:2"); },
        [] { removeClientMetadata("dev:2"); },
        [day9] { dailyReport("dev:2", "East", day9 + kDaySec, 710); },
    };
    const Outcome early = serverAfter(file, removed, false);
    CHECK(early.uids.size() == 3 && early.lines.size() == 3);
    writeFileText(file);
    loseRam({});
    gWrites = 0;
    gOpensToFail = 1;
    loadPanelDays();
    removed[0]();
    removed[1]();
    removed[2]();
    CHECK(gPanelWaiting.size() == 3 && gPanelClientCount == 0);
    gSerial.clear();
    CHECK(removeClientMetadata("dev:2"));  // for what waits of it: the server holds no metadata of it, and no entry
    CHECK(gSerial.find(kGoneWaits) != npos);
    CHECK(gPanelWaiting.size() == 4 && gPanelWaiting.at(3).kind == panelday::ARRIVAL_GONE);
    CHECK(gPanelWaiting.at(0).kind == panelday::ARRIVAL_SAID && gPanelWaiting.at(2).kind == panelday::ARRIVAL_DAY);
    CHECK(gPanelClientCount == 0);
    gSerial.clear();
    CHECK(!removeClientMetadata("dev:2"));  // a second time: its removal waits, and nothing of it arrived since
    CHECK(gPanelWaiting.size() == 4 && gSerial.find("waits for the file") == npos);
    // Another report of dev:2's day (removed[5] itself, which comes below, would be known when it
    // came again, and would bring no day then).
    dailyReport("dev:2", "East", day9 + kDaySec, 705);
    CHECK(gPanelWaiting.size() == 5 && gPanelClientCount == 0 && gWrites == 0);
    CHECK(removeClientMetadata("dev:2") && gPanelWaiting.size() == 6);  // ... and now something did
    CHECK(!removeClientMetadata("dev:2") && gPanelWaiting.size() == 6);
    removed[5]();
    CHECK(gPanelWaiting.size() == 7);
    gSerial.clear();
    gMillis += 300000;
    loopPanels();
    CHECK(gSerial.find(std::string(kTaken) + "7\n") != npos);
    CHECK(gPanelDaysTaken && gPanelClientCount == 3 && gPanelWaiting.size() == 0);
    CHECK(panelOf("dev:2").strip.size() == 1 && panelOf("dev:2").strip.newest()->end == day9 + kDaySec);
    CHECK(panelOf("dev:2").darkHours == 0 && panelOf("dev:2").saidAt == day9 + kDaySec);
    CHECK(samePanel(panelOf("dev:1"), one) && samePanel(panelOf("dev:3"), wantThree));
    CHECK(gWrites == 1 && !gPanelDaysDirty);
    CHECK(sameOutcome(outcomeNow(), early));
  }
  // A client the server never heard of: nothing is known to remove, and the answer is no. Its
  // removal waits all the same, since the file may have a line of it, and is taken with nothing
  // to do. An id that is no client's does not wait.
  writeFileText(file);
  loseRam({});
  gWrites = 0;
  gOpensToFail = 1;
  loadPanelDays();
  CHECK(!removeClientMetadata("dev:9"));
  CHECK(gPanelWaiting.size() == 1 && gPanelWaiting.at(0).kind == panelday::ARRIVAL_GONE);
  CHECK(!removeClientMetadata("860000000000009"));
  CHECK(!removeClientMetadata(""));
  CHECK(gPanelWaiting.size() == 1 && gPanelClientCount == 0);
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelClientCount == 2 && findPanelClient("dev:9") == nullptr);
  CHECK(samePanel(panelOf("dev:1"), one) && samePanel(panelOf("dev:2"), two));
  CHECK(gWrites == 0 && !gPanelDaysDirty);  // nothing went, so nothing is written
  CHECK_TEXT(fileText(), file);
  // A client whose line the file has and of which the server knew nothing when it was removed
  // (no metadata, and its line not read yet): the answer is no, and its line goes all the same.
  writeFileText(file);
  loseRam({});
  gWrites = 0;
  gOpensToFail = 1;
  loadPanelDays();
  CHECK(!removeClientMetadata("dev:1"));
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelClientCount == 1 && findPanelClient("dev:1") == nullptr);
  CHECK(gWrites == 1 && linesIn(fileText()) == 1 && fileText().find("\"c\":\"dev:1\"") == npos);
  // The file is given up with a removal waiting: it is carried out on what was read.
  writeFileText(file);
  loseRam({});
  gWrites = 0;
  gReadsToFail = 100;
  gReadFailAfter = (long)firstLine;  // every try reads dev:1's line, and no further
  loadPanelDays();
  CHECK(removeClientMetadata("dev:1") && !removeClientMetadata("dev:2"));
  CHECK(gPanelWaiting.size() == 2 && gPanelClientCount == 1);
  for (int n = 2; n <= 6; ++n) {
    gMillis += 300000;
    loopPanels();
  }
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 6 && gPanelClientCount == 0 && gPanelWaiting.size() == 0);
  CHECK(gWrites == 1 && !gPanelDaysDirty);
  CHECK_TEXT(fileText(), "");
  noFaults();
  // A restart while a removal waits loses it, as it loses a day that waits: the file is as it
  // was, and the panel is back with its line.
  writeFileText(file);
  loseRam({});
  gOpensToFail = 1;
  loadPanelDays();
  CHECK(!removeClientMetadata("dev:2") && gPanelWaiting.size() == 1);
  restartServer({});
  CHECK(gPanelDaysTaken && gPanelWaiting.size() == 0 && samePanel(panelOf("dev:2"), two));
  CHECK_TEXT(fileText(), file);

  // An entry with nothing in it is no line of the file, shows no badge and gets no line in the
  // daily email, with a clock or without one. (No handler leaves such an entry: one is made for
  // a day, for what an alarm note said, or for a line of the file, which holds one of the two,
  // and a removal takes the entry out. The places that go through the table pass one over all
  // the same.) Its removal says that nothing of the client was held, and takes the entry out.
  writeFileText(file);
  restartServer({});
  CHECK(findOrCreatePanelClient("dev:9", kDay0) != nullptr && gPanelClientCount == 3 && panelday::empty(panelOf("dev:9")));
  CHECK(savePanelDays());
  CHECK_TEXT(fileText(), file);
  CHECK_TEXT(pageJson("dev:9"), "{}");
  CHECK(pageJson("dev:1") != "{}" && pageJson("dev:2") != "{}");
  CHECK(emailLines(0.0).find("dev:9") == npos && emailLines((double)kDay0).find("dev:9") == npos);
  CHECK(!removePanelClient("dev:9") && gPanelClientCount == 2 && findPanelClient("dev:9") == nullptr);
  CHECK(findPanelClient("dev:1") != nullptr && findPanelClient("dev:2") != nullptr);
  savePanelDaysIfDirty(true);
  CHECK_TEXT(fileText(), file);

  // An id that is no client's does not wait. (The handlers pass none on; this is the panel
  // code's own look at it.)
  writeFileText(file);
  loseRam({});
  gOpensToFail = 1;
  loadPanelDays();
  {
    PlainJsonDocument day;
    deserializeJson(day, "{\"seen\":1440,\"sun\":700,\"vMax\":19.2,\"wMax\":54.9}");
    gSerial.clear();
    notePanelDay("860000000000009", day.as<JsonObjectConst>(), day9, kDirectReport, kOwnTime);
    CHECK(gPanelWaiting.size() == 0 && gSerial.find("waits for the file") == npos);
    notePanelDay("dev:9", day.as<JsonObjectConst>(), day9, kDirectReport, kOwnTime);
    CHECK(gPanelWaiting.size() == 1 && gSerial.find("Panel day from dev:9 waits for the file of panel days\n") != npos);
    // ... nor does one too long to be kept under, here or once the file is read.
    const std::string longId = "dev:" + std::string(44, '7');
    notePanelDay(longId.c_str(), day.as<JsonObjectConst>(), day9, kDirectReport, kOwnTime);
    CHECK(gPanelWaiting.size() == 1);
    gMillis += 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gPanelClientCount == 3 && panelOf("dev:9").strip.size() == 1);
    const int writes = gWrites;
    notePanelDay(longId.c_str(), day.as<JsonObjectConst>(), day9, kDirectReport, kOwnTime);
    CHECK(gPanelClientCount == 3 && gWrites == writes);
    notePanelDay("860000000000009", day.as<JsonObjectConst>(), day9, kDirectReport, kOwnTime);
    CHECK(gPanelClientCount == 3 && gWrites == writes);
  }

  // The clock of millis() wraps between a try and the next (it is 32 bits here, as on the Opta).
  writeFileText(file);
  loseRam({});
  gOpens = 0;
  gMillis = 0xFFFFFFFFUL - 1000;
  gOpensToFail = 1;
  loadPanelDays();
  gMillis += 500;
  loopPanels();
  CHECK(gOpens == 1);
  gMillis += 199500;  // wraps
  CHECK(gMillis == 198999);
  loopPanels();
  CHECK(gOpens == 1);
  gMillis += 99999;
  loopPanels();
  CHECK(gOpens == 1 && !gPanelDaysTaken);
  gMillis += 1;
  loopPanels();
  CHECK(gOpens == 2 && gPanelDaysTaken && gPanelClientCount == 2);

  // A firmware update while the file is still to be read: a last try at it, then what waited
  // is taken and the file written.
  writeFileText(file);
  loseRam({});
  gWrites = 0;
  gOpensToFail = 1;
  loadPanelDays();
  dailyReport("dev:3", "South", day9, 640);
  dfuPanels();
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 1 && gWrites == 1 && linesIn(fileText()) == 3);
  CHECK(gPanelWaiting.size() == 0 && fileText().find("\"c\":\"dev:3\"") != npos);
  // ... with a removal among what waited: carried out, and the line gone from the file.
  writeFileText(file);
  loseRam({});
  gWrites = 0;
  gOpensToFail = 1;
  loadPanelDays();
  CHECK(!removeClientMetadata("dev:2"));
  dailyReport("dev:3", "South", day9, 640);
  dfuPanels();
  CHECK(gPanelDaysTaken && gWrites == 1 && linesIn(fileText()) == 2 && gPanelWaiting.size() == 0);
  CHECK(fileText().find("\"c\":\"dev:2\"") == npos && fileText().find("\"c\":\"dev:3\"") != npos);
  // ... and when it still does not read it is not written: it stays for the next start,
  // without what waits, which goes with the restart. The update's try is not one of the six.
  writeFileText(file);
  loseRam({});
  gWrites = 0;
  gOpens = 0;
  gOpensToFail = 2;
  loadPanelDays();
  dailyReport("dev:3", "South", day9, 640);
  gSerial.clear();
  gLog.clear();
  dfuPanels();
  CHECK(!gPanelDaysTaken && gPanelDaysLoadTries == 1 && gWrites == 0 && gOpens == 2);
  CHECK(gPanelWaiting.size() == 1 && gPanelClientCount == 0);
  CHECK_TEXT(fileText(), file);
  CHECK(gSerial.find("given up") == npos && gLog.empty());
  // The update comes when five tries have failed (the review of the fifth round). Its try fails
  // too, and the file is not given up for that: given up, the table would be written over it,
  // without the lines not read, and they are two weeks of a client's days. The server that
  // starts next has all its tries at the file.
  for (int readsFirst = 0; readsFirst < 2; ++readsFirst) {
    writeFileText(file);
    loseRam({});
    gWrites = 0;
    gOpens = 0;
    gLog.clear();
    if (readsFirst == 1) {
      gReadsToFail = 100;
      gReadFailAfter = (long)firstLine;  // every try reads dev:1's line, and no further
    } else {
      gOpensToFail = 100;
    }
    loadPanelDays();
    dailyReport("dev:3", "South", day9, 640);
    for (int n = 2; n <= 5; ++n) {
      gMillis += 300000;
      loopPanels();
    }
    CHECK(!gPanelDaysTaken && gPanelDaysLoadTries == 5 && gOpens == 5);
    gSerial.clear();
    dfuPanels();
    CHECK(!gPanelDaysTaken && gPanelDaysLoadTries == 5 && gOpens == 6 && gOpenFiles == 0);
    CHECK(gWrites == 0 && gPanelDaysDirty == false);
    CHECK_TEXT(fileText(), file);
    CHECK(gSerial.find("given up") == npos && !logHas(kGivenUpLog, "error"));
    CHECK(gPanelWaiting.size() == 1 && gPanelClientCount == (readsFirst == 1 ? 1 : 0));
    // The server that starts next reads the file whole: both clients have their days.
    noFaults();
    restartServer({});
    CHECK(gPanelDaysTaken && gPanelClientCount == 2);
    CHECK(samePanel(panelOf("dev:1"), one) && samePanel(panelOf("dev:2"), two));
  }
  // The update's try reads the file at last, after five that failed: nothing is given up.
  writeFileText(file);
  loseRam({});
  gWrites = 0;
  gLog.clear();
  gOpensToFail = 5;
  loadPanelDays();
  dailyReport("dev:3", "South", day9, 640);
  for (int n = 2; n <= 5; ++n) {
    gMillis += 300000;
    loopPanels();
  }
  CHECK(!gPanelDaysTaken && gPanelDaysLoadTries == 5 && gOpensToFail == 0);
  dfuPanels();
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 5 && gWrites == 1 && linesIn(fileText()) == 3);
  CHECK(samePanel(panelOf("dev:1"), one) && samePanel(panelOf("dev:2"), two) && samePanel(panelOf("dev:3"), wantThree));
  CHECK(!logHas(kGivenUpLog, "error"));
  // Taken up already: the update's try reads nothing, and neither does the start's own when it
  // is called again.
  restartServer({});
  gOpens = 0;
  gSerial.clear();
  dfuPanels();
  CHECK(gOpens == 0);
  loadPanelDays();
  CHECK(gOpens == 0 && gPanelDaysTaken && gPanelDaysLoadTries == 0 && gSerial.empty());
  // That matters when the file holds more than the table: a client removed since, whose write
  // failed, has its line there until the write works. Read again, the file would bring it back.
  CHECK(gPanelClientCount == 3 && linesIn(fileText()) == 3);
  gWritesToFail = 1;
  CHECK(removeClientMetadata("dev:2"));
  CHECK(gPanelDaysDirty && gPanelClientCount == 2 && linesIn(fileText()) == 3);
  gOpens = 0;
  loadPanelDays();
  dfuPanels();
  CHECK(gOpens == 0 && gPanelClientCount == 2 && findPanelClient("dev:2") == nullptr);
  gMillis += 300000;
  loopPanels();
  CHECK(!gPanelDaysDirty && linesIn(fileText()) == 2 && fileText().find("\"c\":\"dev:2\"") == npos);

  // A file that is not there is no file: settled at once, with nothing said and nothing tried
  // again, and the first report makes the file. The look finds no file, the open after it says
  // "not there", and so does the open of its .tmp after a second look
  // (tankalarm_posix_fopen_saved()).
  freshServer();
  loseRam({});
  gOpens = 0;
  gStats = 0;
  loadPanelDays();
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 0);
  CHECK_TEXT(gSerial, "");
  CHECK(gOpens == 2 && gStats == 2 && gStored[STORE_PANEL_DAYS] == TANKALARM_STORED_NONE);
  dailyReport("dev:1", "North", kDay0, 700);
  CHECK(linesIn(fileText()) == 1 && gPanelWaiting.size() == 0 && gRenames == 0);
  // Whether a file is there cannot be told: the look finds none and the open after it fails
  // without saying "not there" (one of the two answers is wrong), or the look itself fails and
  // nothing is opened. Then the file is not read: nothing is written, what arrives waits, and the
  // next try, five minutes on, finds no file and settles it.
  for (int way = 0; way < 4; ++way) {
    freshServer();
    loseRam({});
    gOpens = 0;
    gStats = 0;
    if (way == 0) {         // fopen() does not say why
      gOpensToFail = 1;
      gOpenErrno = 0;
    } else if (way == 1) {  // fopen() says something else
      gOpensToFail = 1;
    } else {                // the look fails, and says why, or does not
      gStatErrno = way == 2 ? EIO : 0;
      errno = ENOENT;       // an older one, which the look did not set
    }
    loadPanelDays();
    CHECK(!gPanelDaysTaken && gPanelDaysLoadTries == 1);
    CHECK(gOpens == (way < 2 ? 1 : 0) && gOpensToFail == 0 && gStats == 2);
    CHECK(gSerial.find("ERROR: Panel days file did not open, or could not be looked for") != npos);
    CHECK(gStored[STORE_PANEL_DAYS] == TANKALARM_STORED_UNREAD);
    noFaults();
    dailyReport("dev:1", "North", kDay0, 700);
    CHECK(gPanelWaiting.size() == 1 && fileText() == "(no file)" && gWrites == 0);
    gMillis += 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 1 && gPanelWaiting.size() == 0);
    CHECK(linesIn(fileText()) == 1 && gRenames == 0);  // nothing was there to move aside
    CHECK(gStored[STORE_PANEL_DAYS] == TANKALARM_STORED_READ);
  }
  noFaults();
}

// The file of panel days under master's rules for stored files (kServerStores, PR 344): a file
// that was given up is not written over, the next write moves it aside to .unread first; one of
// which no line is a client's panel is damaged, settled at once, and moved aside to .bad by the
// next write; and once a move aside failed, nothing is written to the file until a restart.
// ---------------------------------------------------------------------------------------------
// The marks of the files that were started anew, over a restart (takeUpStoresStartedAnew(),
// settleStoresStartedAnew()): the sketch's two functions on the Common library's own look at a
// path and its own move aside, with files of the PC. What the backups do with the marks is
// tested in tests/host/ftp_transfer, on stand-ins for the two.
// ---------------------------------------------------------------------------------------------
static bool hostHas(const std::string &path) {
  struct stat st;
  return stat(hostPath(path.c_str()).c_str(), &st) == 0;
}
static void writeHostText(const std::string &path, const std::string &text) {
  FILE *fp = fopen(hostPath(path.c_str()).c_str(), "wb");
  if (!fp || fwrite(text.data(), 1, text.size(), fp) != text.size() || fclose(fp) != 0) {
    printf("cannot write %s\n", path.c_str());
    exit(2);
  }
}
static void removeHost(const std::string &path) { remove(hostPath(path.c_str()).c_str()); }
// What stands beside the stores' files in the cases below
static const char *const kBesideAStore[] = {".bad", ".unread", ".bad.old", ".bad.tmp", ".tmp", ".bad.old.tmp", ".bad2"};
static void nothingBesideTheStores() {
  for (uint8_t store = 0; store < STORE_COUNT; ++store) {
    for (const char *beside : kBesideAStore) {
      removeHost(std::string(kServerStores[store].path) + beside);
    }
  }
}
static unsigned storeLogLines(const std::string &message, const char *level) {
  unsigned n = 0;
  for (const LogLine &l : gLog) {
    n += (l.message == message && l.level == level && l.source == "storage") ? 1 : 0;
  }
  return n;
}
static std::string takenUpLine(uint8_t store) {
  return std::string("Stored ") + kServerStores[store].name +
         " file was started anew before this start: no automatic backup sends it until Backup Now or Restore Now";
}
static std::string notPutAwayLine(uint8_t store) {
  return std::string("Stored ") + kServerStores[store].name +
         " file: its .bad could not be put away, so after a restart no automatic backup sends the file until Backup Now";
}

static void testStartedAnewOverRestart() {
  const size_t npos = std::string::npos;
  freshServer();
  mkdir(hostPath("/fs/history").c_str(), 0700);  // the hot tier's folder
  // What a person set: the four, by the sketch's own table
  static const uint8_t kPersonSet[] = {STORE_HISTORY_SETTINGS, STORE_CLIENT_CONFIGS, STORE_CALIBRATION, STORE_CONTACTS};
  uint16_t personSet = 0;
  for (uint8_t store : kPersonSet) {
    personSet |= startedAnew(store);
  }
  for (uint8_t store = 0; store < STORE_COUNT; ++store) {
    CHECK(kServerStores[store].refilled == ((personSet & startedAnew(store)) == 0));
    CHECK(takenUpLine(store).size() < 160 && notPutAwayLine(store).size() < 160);
  }
  CHECK(std::string(kServerStores[STORE_CONTACTS].path) == kContactsFile);

  // A start with nothing beside the files: no mark and no line. One look whose answer is not
  // used, and one for each of the four.
  nothingBesideTheStores();
  noFaults();
  storesAtStart();
  gLog.clear();
  gSerial.clear();
  int stats = gStats;
  int renames = gRenames, removes = gRemoves;
  takeUpStoresStartedAnew();
  CHECK(gStoresStartedAnew == 0 && gLog.empty() && gSerial.empty());
  CHECK(gStats - stats == 5 && gRenames == renames && gRemoves == removes);

  // A start takes up the .bad of a file that a person set, and nothing else: not the .unread or
  // the .bad of a file that the clients fill again, not a .bad that was put away, not what a cut
  // save left. Whether the file itself is there makes no difference. Nothing is changed.
  for (uint8_t store = 0; store < STORE_COUNT; ++store) {
    const std::string path = kServerStores[store].path;
    for (const char *beside : kBesideAStore) {
      for (int withFile = 0; withFile < 2; ++withFile) {
        nothingBesideTheStores();
        const std::string own = hostText(path);
        if (!withFile) {
          removeHost(path);
        }
        writeHostText(path + beside, "what was moved aside");
        storesAtStart();
        gLog.clear();
        gSerial.clear();
        stats = gStats;
        renames = gRenames;
        removes = gRemoves;
        takeUpStoresStartedAnew();
        const bool taken = (personSet & startedAnew(store)) != 0 && strcmp(beside, ".bad") == 0;
        CHECK(gStoresStartedAnew == (taken ? startedAnew(store) : 0));
        CHECK(gLog.size() == (taken ? 1u : 0u) && storeLogLines(takenUpLine(store), "warn") == (taken ? 1u : 0u));
        CHECK((gSerial.find(takenUpLine(store) + "\n") != npos) == taken);
        CHECK(gStats - stats == 5 && gRenames == renames && gRemoves == removes);
        CHECK(hostText(path + beside) == "what was moved aside" && hostHas(path) == (withFile && own != "(no file)"));
        if (!withFile && own != "(no file)") {
          writeHostText(path, own);
        }
      }
    }
  }
  nothingBesideTheStores();

  // Every file has a .bad and a .unread beside it: the four marks, and a line for each
  for (uint8_t store = 0; store < STORE_COUNT; ++store) {
    writeHostText(std::string(kServerStores[store].path) + ".bad", "damaged");
    writeHostText(std::string(kServerStores[store].path) + ".unread", "not read");
  }
  storesAtStart();
  gLog.clear();
  takeUpStoresStartedAnew();
  CHECK(gStoresStartedAnew == personSet && gLog.size() == 4);
  for (uint8_t store : kPersonSet) {
    CHECK(storeLogLines(takenUpLine(store), "warn") == 1);
  }
  // A server without FTP makes no backup: it takes the marks up with the same looks and says
  // nothing, at this start and at the next. With FTP on again the lines come.
  gConfig.ftpEnabled = false;
  for (int start = 0; start < 2; ++start) {
    storesAtStart();
    gLog.clear();
    gSerial.clear();
    stats = gStats;
    renames = gRenames;
    removes = gRemoves;
    takeUpStoresStartedAnew();
    CHECK(gStoresStartedAnew == personSet && gLog.empty() && gSerial.empty());
    CHECK(gStats - stats == 5 && gRenames == renames && gRemoves == removes);
  }
  gConfig.ftpEnabled = true;
  storesAtStart();
  gLog.clear();
  takeUpStoresStartedAnew();
  CHECK(gStoresStartedAnew == personSet && gLog.size() == 4);
  // A mark that is up by then stays (a save can come before, in a load of the start itself)
  storesAtStart();
  gStoresStartedAnew = startedAnew(STORE_PANEL_DAYS);
  takeUpStoresStartedAnew();
  CHECK(gStoresStartedAnew == (uint16_t)(personSet | startedAnew(STORE_PANEL_DAYS)));
  // A look that cannot tell takes no mark up: the file is backed up as it was before this rule
  storesAtStart();
  gLog.clear();
  gStatErrno = EIO;
  takeUpStoresStartedAnew();
  CHECK(gStoresStartedAnew == 0 && gLog.empty());
  gStatErrno = ENOENT;
  takeUpStoresStartedAnew();
  CHECK(gStoresStartedAnew == 0 && gLog.empty());
  noFaults();

  // A person's word (Backup Now has sent the files, or a restore has taken them): the marks of
  // these stores go, and no other. The .bad of what a person set is put away as .bad.old. What
  // stands beside a file that the clients fill again is not touched, nor is the .unread.
  storesAtStart();
  gStoresStartedAnew = 0xFFFF;
  gLog.clear();
  gSerial.clear();
  renames = gRenames;
  removes = gRemoves;
  const uint16_t some = (uint16_t)(startedAnew(STORE_CONTACTS) | startedAnew(STORE_CALIBRATION) | startedAnew(STORE_REGISTRY) |
                                   startedAnew(STORE_PANEL_ESTIMATES));
  settleStoresStartedAnew(some);
  CHECK(gStoresStartedAnew == (uint16_t)(0xFFFF & ~some) && gLog.empty());
  CHECK(gRenames - renames == 2 && gRemoves == removes);
  for (uint8_t store = 0; store < STORE_COUNT; ++store) {
    const std::string path = kServerStores[store].path;
    const bool putAway = store == STORE_CONTACTS || store == STORE_CALIBRATION;
    CHECK(hostHas(path + ".bad") == !putAway && hostHas(path + ".bad.old") == putAway);
    CHECK(hostText(path + ".unread") == "not read");
    CHECK(!putAway || hostText(path + ".bad.old") == "damaged");
  }
  CHECK(gSerial.find(std::string(kContactsFile) + ".bad.old") != npos);
  // The next start takes up the two that are left
  storesAtStart();
  takeUpStoresStartedAnew();
  CHECK(gStoresStartedAnew == (uint16_t)(startedAnew(STORE_HISTORY_SETTINGS) | startedAnew(STORE_CLIENT_CONFIGS)));
  // No store named: nothing is done
  renames = gRenames;
  stats = gStats;
  settleStoresStartedAnew(0);
  CHECK(gRenames == renames && gStats == stats);
  CHECK(gStoresStartedAnew == (uint16_t)(startedAnew(STORE_HISTORY_SETTINGS) | startedAnew(STORE_CLIENT_CONFIGS)));
  // A second time: the newer .bad takes the place of the .bad.old (one is kept)
  writeHostText(std::string(kContactsFile) + ".bad", "damaged the second time");
  storesAtStart();
  takeUpStoresStartedAnew();
  CHECK((gStoresStartedAnew & startedAnew(STORE_CONTACTS)) != 0);
  settleStoresStartedAnew(startedAnew(STORE_CONTACTS));
  CHECK(!hostHas(std::string(kContactsFile) + ".bad"));
  CHECK(hostText(std::string(kContactsFile) + ".bad.old") == "damaged the second time");
  // The mark is up and nothing is beside the file: it goes, without a move and without a word
  nothingBesideTheStores();
  storesAtStart();
  gStoresStartedAnew = personSet;
  gLog.clear();
  renames = gRenames;
  settleStoresStartedAnew(personSet);
  CHECK(gStoresStartedAnew == 0 && gLog.empty() && gRenames == renames);

  // The .bad cannot be put away (the rename fails): the mark is down for this run of the server,
  // the log says what the next start will do, and that start takes the mark up again. The next
  // word of a person puts the .bad away.
  for (uint8_t store : kPersonSet) {
    const std::string path = kServerStores[store].path;
    nothingBesideTheStores();
    writeHostText(path + ".bad", "damaged");
    storesAtStart();
    takeUpStoresStartedAnew();
    CHECK(gStoresStartedAnew == startedAnew(store));
    gLog.clear();
    gSerial.clear();
    gRenamesToFail = 1;
    renames = gRenames;
    settleStoresStartedAnew(startedAnew(store));
    CHECK(gStoresStartedAnew == 0 && gRenames - renames == 1 && gRenamesToFail == 0);
    CHECK(hostText(path + ".bad") == "damaged" && !hostHas(path + ".bad.old"));
    CHECK(gLog.size() == 1 && storeLogLines(notPutAwayLine(store), "warn") == 1);
    CHECK(gSerial.find(notPutAwayLine(store) + "\n") != npos);
    storesAtStart();
    takeUpStoresStartedAnew();
    CHECK(gStoresStartedAnew == startedAnew(store));
    gLog.clear();
    settleStoresStartedAnew(startedAnew(store));
    CHECK(gStoresStartedAnew == 0 && gLog.empty());
    CHECK(!hostHas(path + ".bad") && hostText(path + ".bad.old") == "damaged");
    // ... and so where the folder cannot be looked at when the .bad is to be put away
    writeHostText(path + ".bad", "damaged again");
    storesAtStart();
    gStoresStartedAnew = startedAnew(store);
    gLog.clear();
    gStatErrno = EIO;
    renames = gRenames;
    settleStoresStartedAnew(startedAnew(store));
    noFaults();
    CHECK(gStoresStartedAnew == 0 && gRenames == renames && storeLogLines(notPutAwayLine(store), "warn") == 1);
    CHECK(hostText(path + ".bad") == "damaged again" && hostText(path + ".bad.old") == "damaged");
  }
  nothingBesideTheStores();

  // The whole way, with the sketch's own rule for a save: the contacts are damaged, a save moves
  // them aside and marks the file, the server restarts and has the mark again, and a person's
  // word ends it for every start after that.
  setContacts("{\"contacts\":[");
  storesAtStart();
  gLog.clear();
  gStored[STORE_CONTACTS] = TANKALARM_STORED_DAMAGED;
  gStoresStartedAnew = startedAnew(STORE_PANEL_DAYS);  // another file's mark of this run, which stays
  CHECK(storeMaySave(STORE_CONTACTS));
  CHECK(gStoresStartedAnew == (uint16_t)(startedAnew(STORE_CONTACTS) | startedAnew(STORE_PANEL_DAYS)));
  CHECK(gStored[STORE_CONTACTS] == TANKALARM_STORED_NONE);
  CHECK(!hostHas(kContactsFile) && hostText(std::string(kContactsFile) + ".bad") == "{\"contacts\":[");
  setContacts(kContactsOne);  // the save's new file
  storesAtStart();
  takeUpStoresStartedAnew();
  CHECK(gStoresStartedAnew == startedAnew(STORE_CONTACTS));
  storesAtStart();
  takeUpStoresStartedAnew();
  CHECK(gStoresStartedAnew == startedAnew(STORE_CONTACTS));
  settleStoresStartedAnew(startedAnew(STORE_CONTACTS));
  CHECK(gStoresStartedAnew == 0 && hostText(kContactsFile) == kContactsOne);
  CHECK(!hostHas(std::string(kContactsFile) + ".bad") && hostText(std::string(kContactsFile) + ".bad.old") == "{\"contacts\":[");
  storesAtStart();
  takeUpStoresStartedAnew();
  CHECK(gStoresStartedAnew == 0);
  nothingBesideTheStores();
  freshServer();
}

static void testPanelDaysStoreRules() {
  const size_t npos = std::string::npos;
  // Two clients' lines, as a server wrote them.
  freshServer();
  dailyReport("dev:1", "North", kDay0, 700);
  dailyReport("dev:2", "South", kDay0, 640);
  const std::string file = fileText();
  CHECK(linesIn(file) == 2);
  const std::string unreadPath = std::string(kDaysFile) + ".unread";
  const std::string badPath = std::string(kDaysFile) + ".bad";

  // Given up: every try fails at once. The report that waited is taken at the sixth try, and the
  // write that follows moves the file aside, whole, before it writes the new one.
  loseRam({});
  gLog.clear();
  gReadsToFail = 100;
  gReadFailAfter = 0;
  loadPanelDays();
  dailyReport("dev:3", "West", kDay0 + kDaySec, 600);
  for (int n = 2; n <= 6; ++n) {
    gMillis += 300000;
    loopPanels();
  }
  noFaults();
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 6 && gPanelWaiting.size() == 0);
  CHECK(logHas("Panel days file could not be read, given up", "error"));
  CHECK(gRenames == 1 && hostText(unreadPath) == file);
  CHECK(storeLogHas("Stored panel days file could not be read: kept as .unread, a new file is started", "error"));
  CHECK(gSerial.find("Moved aside, a new file is started in its place: /fs/panel_days.ndjson.unread") != npos);
  CHECK(gStoresStartedAnew == startedAnew(STORE_PANEL_DAYS));
  CHECK(linesIn(fileText()) == 1 && fileText().find("\"c\":\"dev:3\"") != npos && !gPanelDaysDirty);
  CHECK(gStored[STORE_PANEL_DAYS] == TANKALARM_STORED_READ);
  // The next write is a plain one.
  dailyReport("dev:3", "West", kDay0 + 2UL * kDaySec, 610);
  CHECK(gRenames == 1 && hostText(unreadPath) == file && linesIn(fileText()) == 1);
  // A file that a later try reads is not moved: "read after all".
  writeFileText(file);
  loseRam({});
  gLog.clear();
  gRenames = 0;
  gOpensToFail = 1;
  loadPanelDays();
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 1 && gPanelClientCount == 2);
  CHECK(storeLogHas("Stored panel days file read after all", "info"));
  dailyReport("dev:1", "North", kDay0 + kDaySec, 700);
  CHECK(gRenames == 0 && linesIn(fileText()) == 2);

  // Damaged: no line of it is a client's panel. There is nothing to try again for: settled at
  // once, and the next write moves it aside to .bad.
  const std::string junk = "not a line\n{}\n";
  writeFileText(junk);
  loseRam({});
  gLog.clear();
  gRenames = 0;
  loadPanelDays();
  CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 0 && gPanelClientCount == 0);
  CHECK(gStored[STORE_PANEL_DAYS] == TANKALARM_STORED_DAMAGED);
  CHECK(gSerial.find("WARNING: Panel day lines not read: 2\n") != npos);
  CHECK(storeLogHas("Stored panel days file is damaged: the next save moves it aside as .bad", "error"));
  CHECK_TEXT(fileText(), junk);
  CHECK(gStoresStartedAnew == 0);  // not before the file has given way to a new one
  dailyReport("dev:1", "North", kDay0, 700);
  CHECK(gRenames == 1 && hostText(badPath) == junk && linesIn(fileText()) == 1);
  CHECK(storeLogHas("Stored panel days file was damaged: kept as .bad, a new file is started", "error"));
  CHECK(gStored[STORE_PANEL_DAYS] == TANKALARM_STORED_READ);
  CHECK(gStoresStartedAnew == startedAnew(STORE_PANEL_DAYS));
  // A file with one line that is a panel's and one that is not is read: the line that is not is
  // lost at the next write, as before.
  writeFileText(junk + fileText());
  loseRam({});
  gRenames = 0;
  loadPanelDays();
  CHECK(gStored[STORE_PANEL_DAYS] == TANKALARM_STORED_READ && gPanelClientCount == 1);
  dailyReport("dev:1", "North", kDay0 + kDaySec, 700);
  CHECK(gRenames == 0 && linesIn(fileText()) == 1);
  CHECK(gStoresStartedAnew == 0);

  // The move aside fails: nothing is written to the file until a restart, however often loop()
  // tries, and the file stays as it is. What changed is lost at the restart (it was never
  // written); the next start reads the file again, and its first write moves it.
  writeFileText(junk);
  loseRam({});
  gLog.clear();
  gRenames = 0;
  loadPanelDays();
  gRenamesToFail = 1;
  gSerial.clear();
  dailyReport("dev:1", "North", kDay0, 700);
  CHECK(gRenames == 1 && gRenamesToFail == 0 && gStoreMoveFailed[STORE_PANEL_DAYS]);
  CHECK(gPanelDaysDirty && fileText() == junk && hostText(badPath) == junk);
  CHECK(gStoresStartedAnew == 0);  // no new file was started
  CHECK(storeLogHas("Not saved: the stored panel days file could not be moved aside, and nothing is saved to it until a restart", "error"));
  CHECK(gSerial.find("ERROR: Panel days not saved, trying again in 5 minutes") != npos);
  const int writes = gWrites;
  for (int n = 0; n < 3; ++n) {
    gMillis += 300000;
    loopPanels();
  }
  CHECK(gWrites == writes && gRenames == 1 && gPanelDaysDirty && fileText() == junk);
  remove(hostPath(badPath.c_str()).c_str());
  restartServer({});
  CHECK(gStored[STORE_PANEL_DAYS] == TANKALARM_STORED_DAMAGED && !gStoreMoveFailed[STORE_PANEL_DAYS]);
  CHECK(gStoresStartedAnew == 0);
  dailyReport("dev:1", "North", kDay0 + kDaySec, 700);
  CHECK(gRenames == 2 && hostText(badPath) == junk && linesIn(fileText()) == 1 && !gPanelDaysDirty);
  CHECK(gStoresStartedAnew == startedAnew(STORE_PANEL_DAYS));

  // A file whose only line reads as one, but whose id is not a client's (isValidClientUid()), as
  // in Copilot's review: no line of it is a client's panel either. It is damaged and kept as .bad
  // by the next write, not read and written over, and its line is counted with those not read.
  {
    const std::string own = fileText();  // dev:1's line alone
    CHECK(linesIn(own) == 1 && own.find("\"c\":\"dev:1\"") != npos);
    std::string notId = own;
    notId.replace(notId.find("\"c\":\"dev:1\""), strlen("\"c\":\"dev:1\""), "\"c\":\"bad\"");
    writeFileText(notId);
    loseRam({});
    gLog.clear();
    gSerial.clear();
    gRenames = 0;
    loadPanelDays();
    CHECK(gPanelDaysTaken && gPanelDaysLoadTries == 0 && gPanelClientCount == 0);
    CHECK(gStored[STORE_PANEL_DAYS] == TANKALARM_STORED_DAMAGED);
    CHECK(gSerial.find("WARNING: Panel day lines not read: 1\n") != npos);
    CHECK(storeLogHas("Stored panel days file is damaged: the next save moves it aside as .bad", "error"));
    CHECK_TEXT(fileText(), notId);
    dailyReport("dev:1", "North", kDay0 + 2UL * kDaySec, 700);
    CHECK(gRenames == 1 && hostText(badPath) == notId && linesIn(fileText()) == 1);
    CHECK(fileText().find("\"c\":\"dev:1\"") != npos && !gPanelDaysDirty);
    // Beside a line of a client's, the file is read: that line is taken, and the other is counted
    // among those not read and is lost at the next write, as a line that does not read is.
    writeFileText(notId + fileText());
    loseRam({});
    gSerial.clear();
    gRenames = 0;
    loadPanelDays();
    CHECK(gStored[STORE_PANEL_DAYS] == TANKALARM_STORED_READ && gPanelClientCount == 1);
    CHECK(gSerial.find("WARNING: Panel day lines not read: 1\n") != npos);
    dailyReport("dev:1", "North", kDay0 + 3UL * kDaySec, 700);
    CHECK(gRenames == 0 && linesIn(fileText()) == 1 && fileText().find("\"c\":\"bad\"") == npos);
  }

  // A firmware update while the file is still to be read: its one more try reads it, and the
  // file is written before the restart with what waited, nothing moved aside.
  writeFileText(file);
  loseRam({});
  gRenames = 0;
  gOpensToFail = 1;
  loadPanelDays();
  dailyReport("dev:3", "West", kDay0 + kDaySec, 600);
  CHECK(!gPanelDaysTaken && gPanelWaiting.size() == 1);
  dfuPanels();
  CHECK(gPanelDaysTaken && gRenames == 0 && linesIn(fileText()) == 3);
  CHECK(gStored[STORE_PANEL_DAYS] == TANKALARM_STORED_READ);
  // ... and when it still does not read, nothing is written or moved: the next start has its tries.
  remove(hostPath(unreadPath.c_str()).c_str());
  writeFileText(file);
  loseRam({});
  gRenames = 0;
  gReadsToFail = 2;
  gReadFailAfter = 0;
  loadPanelDays();
  dailyReport("dev:3", "West", kDay0 + kDaySec, 600);
  dfuPanels();
  CHECK(!gPanelDaysTaken && gRenames == 0 && fileText() == file && hostText(unreadPath) == "(no file)");
  CHECK(gStored[STORE_PANEL_DAYS] == TANKALARM_STORED_UNREAD);
  noFaults();
  remove(hostPath(unreadPath.c_str()).c_str());
  remove(hostPath(badPath.c_str()).c_str());
}

// The file of panel estimates (PR 348) under the stored files' rules (kServerStores), as the
// panel days are (testPanelDaysStoreRules()): given up after its tries, it is moved aside to
// .unread by its first write after that, which starts a new file; a damaged one (lines, and none
// of them a client's estimate, as a file of another version) is settled at once and moved aside to
// .bad in the same way; after a move aside that failed nothing is written to it until a restart.
// A file that a later try reads, or that a restore brings, is not moved.
static void writeEstimatesText(const std::string &text) {
  FILE *fp = fopen(hostPath(kEstimatesFile).c_str(), "wb");
  fwrite(text.data(), 1, text.size(), fp);
  fclose(fp);
}
static void testEstimatesStoreRules() {
  const size_t npos = std::string::npos;
  const std::string unreadPath = std::string(kEstimatesFile) + ".unread";
  const std::string badPath = std::string(kEstimatesFile) + ".bad";
  // Two clients' estimates, as a server wrote them before a firmware update.
  freshServer();
  // (No file and no .tmp: the look finds none, the file is opened all the same, and on "no such
  // file" looked for again, and its .tmp opened, as tankalarm_posix_fopen_stored() does.)
  CHECK(gPanelEstimatesTaken && gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_NONE);
  CHECK(gEstimateOpens == 2 && gEstimateStats == 2);
  for (uint32_t d = 0; d < 3; ++d) {
    dailyReport("dev:1", "North", kDay0 + d * kDaySec, 700);
    dailyReport("dev:2", "South", kDay0 + d * kDaySec, 640);
  }
  CHECK(gPanelEstimatesDirty && gEstimateWrites == 0);
  dfuPanels();
  const std::string file = hostText(kEstimatesFile);
  CHECK(linesIn(file) == 3 && file.find("\"c\":\"dev:1\"") != npos && file.find("\"c\":\"dev:2\"") != npos);
  CHECK(gEstimateWrites == 1 && gRenames == 0 && gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_READ);

  // Given up: every try fails at once (a read error). The file stays as it is through the tries,
  // and the first write after them moves it aside, whole, before it writes the new one. That write
  // comes with the sixth try's loop(): the days fold again into the records that the start lost,
  // and the head of a file that was not read gives no time, so the daily write is due.
  loseRam({});
  gLog.clear();
  gRenames = 0;
  gEstimateWrites = 0;
  gEstimateOpens = 0;
  gEstimateReadsToFail = 100;
  gEstimateReadFailAfter = 0;
  loadPanelDays();
  CHECK(gPanelDaysTaken && !gPanelEstimatesTaken && gPanelEstimatesLoadTries == 1);
  CHECK(gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_UNREAD);
  CHECK(logHas("Panel estimates file not read whole, trying again", "warn"));
  CHECK(storeLogHas("Stored panel estimates file could not be read: the next save moves it aside and starts a new one",
                    "error"));
  for (int n = 2; n <= 5; ++n) {
    gMillis += 300000;
    loopEstimates();
  }
  CHECK(!gPanelEstimatesTaken && gPanelEstimatesLoadTries == 5 && gEstimateOpens == 5 && gEstimateWrites == 0);
  CHECK(hostText(kEstimatesFile) == file && gRenames == 0);
  gMillis += 300000;
  loopEstimates();
  CHECK(gPanelEstimatesTaken && gPanelEstimatesLoadTries == 6 && gEstimateOpens == 6);
  noFaults();
  CHECK(logHas("Panel estimates file could not be read, given up", "error"));
  CHECK(gRenames == 1 && hostText(unreadPath) == file);
  CHECK(storeLogHas("Stored panel estimates file could not be read: kept as .unread, a new file is started", "error"));
  CHECK(gSerial.find("Moved aside, a new file is started in its place: /fs/panel_estimates.ndjson.unread") != npos);
  CHECK(gStoresStartedAnew == startedAnew(STORE_PANEL_ESTIMATES));
  CHECK(gEstimateWrites == 1 && !gPanelEstimatesDirty && gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_READ);
  const std::string rewritten = hostText(kEstimatesFile);
  CHECK(linesIn(rewritten) == 3 && rewritten.find("\"c\":\"dev:1\"") != npos && rewritten.find("\"c\":\"dev:2\"") != npos);
  // The next write is a plain one.
  gPanelEstimatesDirty = true;
  dfuPanels();
  CHECK(gRenames == 1 && gEstimateWrites == 2 && hostText(unreadPath) == file);

  // A file that a later try reads is not moved: "read after all".
  remove(hostPath(unreadPath.c_str()).c_str());
  writeEstimatesText(file);
  loseRam({});
  gLog.clear();
  gRenames = 0;
  gEstimateWrites = 0;
  gEstimateOpens = 0;
  gEstimateStats = 0;
  gEstimateOpensToFail = 1;  // the look finds it, and it does not open
  loadPanelDays();
  CHECK(!gPanelEstimatesTaken && gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_UNREAD);
  CHECK(gEstimateOpens == 1 && gEstimateStats >= 1);
  CHECK(gSerial.find("ERROR: Panel estimates file did not open, or could not be looked for") != npos);
  gMillis += 300000;
  loopEstimates();
  CHECK(gPanelEstimatesTaken && gPanelEstimatesLoadTries == 1);
  CHECK(gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_READ);
  CHECK(storeLogHas("Stored panel estimates file read after all", "info"));
  gPanelEstimatesDirty = true;
  dfuPanels();
  CHECK(gRenames == 0 && gEstimateWrites == 1 && hostText(unreadPath) == "(no file)");
  // So with a look into the folder that fails: whether the file is there cannot be told.
  writeEstimatesText(file);
  loseRam({});
  gRenames = 0;
  gEstimateOpens = 0;
  gEstimateStatErrno = EIO;
  loadPanelDays();
  CHECK(!gPanelEstimatesTaken && gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_UNREAD && gEstimateOpens == 0);
  noFaults();
  gMillis += 300000;
  loopEstimates();
  CHECK(gPanelEstimatesTaken && gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_READ && gRenames == 0);
  // No file at all: nothing to read, and nothing tried again.
  removeEstimatesFiles();
  loseRam({});
  gLog.clear();
  loadPanelDays();
  CHECK(gPanelEstimatesTaken && gPanelEstimatesLoadTries == 0 && gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_NONE);
  CHECK(gLog.empty());

  // Damaged: a file of another version, whose head is not one of version 1, and all of whose lines
  // are passed over. There is nothing to try again for: settled at once, and the next write moves it
  // aside to .bad.
  const std::string other = "{\"v\":2,\"t\":1796371240}\n{\"c\":\"dev:1\",\"x\":[1]}\n";
  writeEstimatesText(other);
  loseRam({});
  gLog.clear();
  gRenames = 0;
  gEstimateWrites = 0;
  loadPanelDays();
  CHECK(gPanelEstimatesTaken && gPanelEstimatesLoadTries == 0);
  CHECK(gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_DAMAGED);
  CHECK(gSerial.find("WARNING: Panel estimates lines not read: 2\n") != npos);
  CHECK(storeLogHas("Stored panel estimates file is damaged: the next save moves it aside as .bad", "error"));
  CHECK(hostText(kEstimatesFile) == other && gPanelEstimatesDirty);
  CHECK(gStoresStartedAnew == 0);
  dfuPanels();
  CHECK(gRenames == 1 && hostText(badPath) == other && gEstimateWrites == 1 && !gPanelEstimatesDirty);
  CHECK(storeLogHas("Stored panel estimates file was damaged: kept as .bad, a new file is started", "error"));
  CHECK(gStoresStartedAnew == startedAnew(STORE_PANEL_ESTIMATES));
  CHECK(gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_READ && linesIn(hostText(kEstimatesFile)) == 3);
  // A head of version 1 alone is a file without a record, and an empty file is one as well: read.
  for (const char *text : {"{\"v\":1,\"t\":1796371240}\n", ""}) {
    writeEstimatesText(text);
    loseRam({});
    loadPanelDays();
    CHECK(gPanelEstimatesTaken && gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_READ);
  }
  // A file with a record and a line that is not one is read: the line that is not is lost at the
  // next write, as before.
  writeEstimatesText(file + "not a line\n");
  loseRam({});
  gRenames = 0;
  loadPanelDays();
  CHECK(gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_READ);
  CHECK(gSerial.find("WARNING: Panel estimates lines not read: 1\n") != npos);
  gPanelEstimatesDirty = true;
  dfuPanels();
  CHECK(gRenames == 0 && linesIn(hostText(kEstimatesFile)) == 3);
  // A file whose only record reads as one, but whose id is not a client's (isValidClientUid()),
  // as with the file of panel days: no line of it is a client's estimate either. It is damaged and
  // kept as .bad by the next write, not read and written over, and its line is counted with those
  // not read.
  {
    const size_t headEnd = file.find('\n') + 1;
    const size_t oneAt = file.find("{\"c\":\"dev:1\"");
    CHECK(headEnd > 0 && oneAt != npos && oneAt >= headEnd);
    std::string notOne = file.substr(oneAt, file.find('\n', oneAt) + 1 - oneAt);
    notOne.replace(0, strlen("{\"c\":\"dev:1\""), "{\"c\":\"bad\"");
    const std::string notId = file.substr(0, headEnd) + notOne;
    removeEstimatesFiles();
    writeEstimatesText(notId);
    loseRam({});
    gLog.clear();
    gRenames = 0;
    gEstimateWrites = 0;
    loadPanelDays();
    CHECK(gPanelEstimatesTaken && gPanelEstimatesLoadTries == 0);
    CHECK(gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_DAMAGED);
    CHECK(gSerial.find("WARNING: Panel estimates lines not read: 1\n") != npos);
    CHECK(gSerial.find("Panel estimates taken up for clients: 0\n") != npos);
    CHECK(storeLogHas("Stored panel estimates file is damaged: the next save moves it aside as .bad", "error"));
    CHECK(hostText(kEstimatesFile) == notId && gPanelEstimatesDirty);
    dfuPanels();
    CHECK(gRenames == 1 && hostText(badPath) == notId && gEstimateWrites == 1 && !gPanelEstimatesDirty);
    CHECK(gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_READ && linesIn(hostText(kEstimatesFile)) == 3);
    CHECK(hostText(kEstimatesFile).find("\"c\":\"bad\"") == npos);
    // Beside the lines of clients, the file is read: those lines are taken, and the other is
    // counted among those not read and is lost at the next write, as a line that does not read is.
    removeEstimatesFiles();
    writeEstimatesText(file + notOne);
    loseRam({});
    gRenames = 0;
    gEstimateWrites = 0;
    loadPanelDays();
    CHECK(gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_READ);
    CHECK(gSerial.find("WARNING: Panel estimates lines not read: 1\n") != npos);
    CHECK(gSerial.find("Panel estimates taken up for clients: 2\n") != npos);
    gPanelEstimatesDirty = true;
    dfuPanels();
    CHECK(gRenames == 0 && gEstimateWrites == 1 && linesIn(hostText(kEstimatesFile)) == 3);
    CHECK(hostText(kEstimatesFile).find("\"c\":\"bad\"") == npos && hostText(badPath) == "(no file)");
  }

  // The move aside fails: nothing is written to the file until a restart, however often loop()
  // tries, and the file stays as it is. The next start reads it again, and its first write moves
  // it.
  removeEstimatesFiles();
  writeEstimatesText(other);
  loseRam({});
  gLog.clear();
  gRenames = 0;
  gEstimateWrites = 0;
  loadPanelDays();
  gRenamesToFail = 1;
  gSerial.clear();
  dfuPanels();
  CHECK(gRenames == 1 && gRenamesToFail == 0 && gStoreMoveFailed[STORE_PANEL_ESTIMATES]);
  CHECK(gStoresStartedAnew == 0);  // no new file was started
  CHECK(gEstimateWrites == 0 && gPanelEstimatesDirty && gPanelEstimatesFailed && hostText(kEstimatesFile) == other);
  CHECK(storeLogHas("Not saved: the stored panel estimates file could not be moved aside, and nothing is saved to it "
                    "until a restart", "error"));
  CHECK(gSerial.find("ERROR: Panel estimates not saved, trying again in 5 minutes") != npos);
  for (int n = 0; n < 3; ++n) {
    gMillis += 300000;
    loopEstimates();
  }
  CHECK(gEstimateWrites == 0 && gRenames == 1 && gPanelEstimatesDirty && hostText(kEstimatesFile) == other);
  restartServer({});
  CHECK(gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_DAMAGED && !gStoreMoveFailed[STORE_PANEL_ESTIMATES]);
  dfuPanels();
  CHECK(gRenames == 2 && hostText(badPath) == other && gEstimateWrites == 1 && !gPanelEstimatesDirty);
  CHECK(gStoresStartedAnew == startedAnew(STORE_PANEL_ESTIMATES));

  // A restore that brings the file while it is still to be read: the restored file is read at
  // once, merged, and written without a move (it is not the file that was not read, which the
  // restore wrote over, as it writes over any stored file).
  removeEstimatesFiles();
  writeEstimatesText(file);
  loseRam({});
  gRenames = 0;
  gEstimateWrites = 0;
  gEstimateReadsToFail = 1;
  gEstimateReadFailAfter = 0;
  loadPanelDays();
  CHECK(!gPanelEstimatesTaken && gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_UNREAD);
  noFaults();
  writeEstimatesText(file);  // performFtpRestoreDetailed()'s write of it
  gPanelEstimatesRestored = true;
  takeUpRestoredPanelEstimates();
  CHECK(gPanelEstimatesTaken && gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_READ);
  CHECK(gRenames == 0 && gEstimateWrites == 1 && hostText(unreadPath) == "(no file)");
  CHECK(linesIn(hostText(kEstimatesFile)) == 3);
  removeEstimatesFiles();
}

// The sixth round: an alarm note and the daily report of one minute, the alarm note handled
// first, as pollNotecard() takes the alarm file before the daily one. The client built the
// report as that minute began and made the alarm note at a poll after it, so the note's word of
// the alarm is the later one, and stands. (Before, the report's stood: what is handled last.)
static void testAlarmNoteBeforeReportOfItsMinute() {
  // The alarm comes on in the report's minute. The report has no "dark" in it.
  freshServer();
  for (uint32_t d = 0; d < 6; ++d) {
    dailyReport(kSilas, "Silas", kDay0 + d * kDaySec, 600);
  }
  const uint32_t minute = kDay0 + 6UL * kDaySec;
  panelNote(kSilas, minute, 26);
  CHECK(panelOf(kSilas).darkHours == 26 && panelOf(kSilas).saidAt == minute);
  dailyReport(kSilas, "Silas", minute, 0);
  CHECK(panelOf(kSilas).darkHours == 26 && panelOf(kSilas).saidAt == minute);
  CHECK(panelOf(kSilas).strip.size() == 7 && panelOf(kSilas).strip.newest()->end == minute);
  CHECK(panelOf(kSilas).strip.newest()->sunMin == 0);  // the day is kept all the same
  CHECK(panelOf(kSilas).status() == panelday::STATUS_NO_SUN);
  CHECK(pageJson(kSilas).find("\"pan\":{\"st\":\"noSun\"") != std::string::npos);
  CHECK_TEXT(emailLines((double)minute + 100.0),
             "{\"panels\":[{\"client\":\"dev:860000000000001\",\"text\":\"no steady sun on the solar panel for 26 h\"}]}");
  CHECK(gPanelDaysDirty == false);
  const std::string on = fileText();
  // A restart has it from the file.
  restartServer({});
  CHECK(panelOf(kSilas).darkHours == 26 && panelOf(kSilas).saidAt == minute);
  // The report a second time, as after a restart of the server before the Notecard gave it up.
  dailyReport(kSilas, "Silas", minute, 0);
  CHECK(panelOf(kSilas).darkHours == 26 && fileText() == on);

  // The sun is back in the report's minute, a day later. The report still says 52 hours.
  const uint32_t next = minute + kDaySec;
  panelNote(kSilas, next, 0);
  CHECK(panelOf(kSilas).darkHours == 0 && panelOf(kSilas).saidAt == next);
  dailyReport(kSilas, "Silas", next, 5, 1440, ",\"dark\":52");
  CHECK(panelOf(kSilas).darkHours == 0 && panelOf(kSilas).saidAt == next);
  CHECK(panelOf(kSilas).strip.size() == 8);
  CHECK(pageJson(kSilas).find("noSun") == std::string::npos);
  CHECK(emailLines((double)next + 100.0).find("for 52 h") == std::string::npos);

  // A report of a later minute is the later word, and one that says the same of the alarm as the
  // note of its minute leaves it as it is.
  panelNote(kSilas, next + kDaySec, 26);
  dailyReport(kSilas, "Silas", next + kDaySec + 60UL, 0, 1440, ",\"dark\":27");
  CHECK(panelOf(kSilas).darkHours == 27 && panelOf(kSilas).saidAt == next + kDaySec + 60UL);
  panelNote(kSilas, next + 2UL * kDaySec, 50);
  dailyReport(kSilas, "Silas", next + 2UL * kDaySec, 0, 1440, ",\"dark\":51");
  CHECK(panelOf(kSilas).darkHours == 50 && panelOf(kSilas).saidAt == next + 2UL * kDaySec);

  // Both wait for the file, and are taken in their order: the same at either server.
  const Notes both = {[=] { panelNote(kSilas, minute, 26); }, [=] { dailyReport(kSilas, "Silas", minute, 0); }};
  std::string week;
  {
    freshServer();
    for (uint32_t d = 0; d < 6; ++d) {
      dailyReport(kSilas, "Silas", kDay0 + d * kDaySec, 600);
    }
    week = fileText();
  }
  Outcome got[2];
  for (int late = 0; late < 2; ++late) {
    got[late] = serverAfter(week, both, late == 1);
    CHECK(panelOf(kSilas).darkHours == 26 && panelOf(kSilas).saidAt == minute);
    CHECK(panelOf(kSilas).strip.size() == 7);
    CHECK(pageJson(kSilas).find("\"pan\":{\"st\":\"noSun\"") != std::string::npos);
  }
  CHECK(sameOutcome(got[0], got[1]));
  // The alarm note alone was in the file when the server restarted, and the report comes after.
  {
    freshServer();
    for (uint32_t d = 0; d < 6; ++d) {
      dailyReport(kSilas, "Silas", kDay0 + d * kDaySec, 600);
    }
    panelNote(kSilas, minute, 26);
    const std::string withNote = fileText();
    const Notes report = {[=] { dailyReport(kSilas, "Silas", minute, 0); }};
    for (int late = 0; late < 2; ++late) {
      got[late] = serverAfter(withNote, report, late == 1);
      CHECK(panelOf(kSilas).darkHours == 26 && panelOf(kSilas).strip.size() == 7);
    }
    CHECK(sameOutcome(got[0], got[1]));
  }
}

// Each line of a panel ends with the time that it stands for: a client that went quiet has its last
// line in the emails of two days, and nothing else there tells that it is an old one. (On Dec 24, 2026
// the email of 4:00 AM gave the hours without sun that a client had told at 10:33 AM of the day
// before. The client had said nothing since.)
static void testEmailLinesSayWhen() {
  const auto lines = [](double now) {
    JsonDocument doc;
    addPanelsToDailyEmail(doc, now);
    std::string text;
    for (JsonObjectConst line : doc["panels"].as<JsonArrayConst>()) text += (line["text"] | "") + std::string("; ");
    return text;
  };
  const uint32_t third = kDay0 + 2UL * kDaySec;  // the end of the third day, Dec 6, 8:00 AM UTC
  freshServer();
  for (int d = 0; d < 3; ++d) {
    dailyReport("dev:1", "North", kDay0 + (uint32_t)d * kDaySec, d == 2 ? 12 : 700);
    dailyReport("dev:2", "East", kDay0 + (uint32_t)d * kDaySec, d == 2 ? 0 : 700, 1440, d == 2 ? ",\"dark\":30" : "");
  }
  const std::string dayLine = "only 12 min of sun on the solar panel in the last day (it read 19.2 V at most)";
  const std::string said = dayLine + " (as of 8:00 AM UTC on Dec 6); no steady sun on the solar panel for 30 h (as of 8:00 AM UTC on Dec 6); ";
  CHECK_TEXT(lines(third + 7200.0), said);
  // The next email, with no word from either client since
  CHECK_TEXT(lines(third + 7200.0 + kDaySec), said);
  // On the server's clock, as the emails of the client's power have it
  gConfig.dailyTzOffsetMinutes = -360;
  CHECK_TEXT(lines(third + 7200.0),
             dayLine + " (as of 2:00 AM on Dec 6); no steady sun on the solar panel for 30 h (as of 2:00 AM on Dec 6); ");
  gConfig.dailyDstMode = localclock::AHEAD_ALL_YEAR;
  CHECK_TEXT(lines(third + 7200.0),
             dayLine + " (as of 3:00 AM on Dec 6); no steady sun on the solar panel for 30 h (as of 3:00 AM on Dec 6); ");
  gConfig.dailyDstMode = localclock::STANDARD_ALL_YEAR;
  gConfig.dailyTzOffsetMinutes = -600;
  CHECK(lines(third + 7200.0).find("at most) (as of 10:00 PM on Dec 5); ") != std::string::npos);
  gConfig.dailyTzOffsetMinutes = -360;
  // An alarm that is on is as old as the client's last word of it, a day's line as old as the day: a
  // panel_ok after the day makes that no newer.
  panelNote("dev:2", third + 9000UL, 33);
  panelNote("dev:1", third + 9000UL, 0);
  CHECK_TEXT(lines(third + 10800.0),
             dayLine + " (as of 2:00 AM on Dec 6); no steady sun on the solar panel for 33 h (as of 4:30 AM on Dec 6); ");
  gConfig.dailyTzOffsetMinutes = 0;
  // The time takes 31 characters at the most, for which a line's buffer has room behind any text
  CHECK(strlen(" (as of 12:59 PM UTC on Dec 23)") == 31);
  CHECK(panelday::ATTENTION_TEXT_MAX - 1 + 31 < panelday::ATTENTION_TEXT_MAX + 32);
  // A day that ended before the clock was put an hour ahead, in the email that goes out after it: the
  // time is by the clock as it was at the day's end
  freshServer();
  gConfig.dailyTzOffsetMinutes = -360;
  gConfig.dailyDstMode = localclock::US_DATES;
  const uint32_t change = 1805011200UL;  // 2027-03-14, 2:00 AM in Tulsa, which is then 3:00 AM
  for (uint32_t d = 0; d < 3; ++d) {
    dailyReport("dev:1", "North", change - 1800UL - (2UL - d) * kDaySec, d == 2 ? 12 : 700);
  }
  gNow = change + 3600.0;
  CHECK_TEXT(lines(gNow), dayLine + " (as of 1:30 AM on Mar 14); ");
  dailyReport("dev:1", "North", change + 1800UL + kDaySec, 12);
  gNow += kDaySec;
  CHECK_TEXT(lines(gNow), dayLine + " (as of 3:30 AM on Mar 15); ");
}


// A server that reads its file of panel days late holds, once it has read it, what a server
// that read the file at its start holds, whatever arrived meanwhile and in whatever order (the
// review's fifth round). Each case runs at both.
static void testLateReadAsFirst() {
  const uint32_t day7 = kDay0 + 7UL * kDaySec;
  const uint32_t day8 = kDay0 + 8UL * kDaySec;
  const uint32_t day9 = kDay0 + 9UL * kDaySec;
  const uint32_t day10 = kDay0 + 10UL * kDaySec;
  // A week of the usual sun, in the file.
  freshServer();
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  const std::string week = fileText();

  // The day after next arrives, short, and then the day before it, short as well and late. The
  // late day is looked at as a new one is (the review's twenty-second round): with it two of the
  // last three days are short, and the dropping out begins, at either server. The next day's
  // report tells nothing more.
  {
    const Notes lateDay = {
        [=] { dailyReport(kSilas, "Silas", day8, 250); },
        [=] { dailyReport(kSilas, "Silas", day7, 266); },
    };
    Outcome got[2];
    for (int late = 0; late < 2; ++late) {
      got[late] = serverAfter(week, lateDay, late == 1);
      CHECK(got[late].emails == 1);
      CHECK(panelOf(kSilas).strip.size() == 9 && panelOf(kSilas).usualSunMin == 829);
      CHECK(pageJson(kSilas).find("\"st\":\"drop\"") != std::string::npos);
      CHECK(fileText().find(",\"pd\":[2,829,0,1797062400,0,") != std::string::npos);
      CHECK(gEmails.size() == 1 && gEmails[0].message.find("(4.2 h in the last day)") != std::string::npos);
      dailyReport(kSilas, "Silas", day9, 240);
      CHECK(gEmails.size() == 1 && panelOf(kSilas).usualSunMin == 829 && panelOf(kSilas).owed == 0);
    }
    CHECK(sameOutcome(got[0], got[1]));
    // In the order of their days the second of them begins it, at either server.
    const Notes inOrder = {lateDay[1], lateDay[0]};
    for (int late = 0; late < 2; ++late) {
      got[late] = serverAfter(week, inOrder, late == 1);
      CHECK(got[late].emails == 1 && panelOf(kSilas).usualSunMin == 829);
    }
    CHECK(sameOutcome(got[0], got[1]));
  }

  // A day's report and, in the same minute, the alarm: both are in the file, and the alarm is
  // on. The report arrives a second time. A day that is held says nothing a second time, so the
  // alarm stays on. (Taken into a table without the file's line, the day was a new one and said
  // that the alarm was off, at the alarm note's own time: that then stood.)
  {
    freshServer();
    dailyReport(kSilas, "Silas", kDay0, 300);
    panelNote(kSilas, kDay0, 26);
    CHECK(panelOf(kSilas).darkHours == 26 && panelOf(kSilas).saidAt == kDay0);
    const std::string sameMinute = fileText();
    const Notes again = {[=] { dailyReport(kSilas, "Silas", kDay0, 300); }};
    Outcome got[2];
    for (int late = 0; late < 2; ++late) {
      got[late] = serverAfter(sameMinute, again, late == 1);
      CHECK(panelOf(kSilas).darkHours == 26 && panelOf(kSilas).strip.size() == 1);
      CHECK(pageJson(kSilas).find("\"pan\":{\"st\":\"noSun\"") != std::string::npos);
    }
    CHECK(sameOutcome(got[0], got[1]));
    // An alarm note of that minute is the later word: the sun is back, at either server.
    const Notes back = {again[0], [=] { panelNote(kSilas, kDay0, 0); }};
    for (int late = 0; late < 2; ++late) {
      got[late] = serverAfter(sameMinute, back, late == 1);
      CHECK(panelOf(kSilas).darkHours == 0 && panelOf(kSilas).saidAt == kDay0);
      CHECK(pageJson(kSilas).find("noSun") == std::string::npos);
    }
    CHECK(sameOutcome(got[0], got[1]));
    // ... and one of before that minute is not.
    const Notes before = {[=] { panelNote(kSilas, kDay0 - 60UL, 0); }};
    for (int late = 0; late < 2; ++late) {
      got[late] = serverAfter(sameMinute, before, late == 1);
      CHECK(panelOf(kSilas).darkHours == 26);
    }
    CHECK(sameOutcome(got[0], got[1]));
  }

  // The emails. A dropping out that begins among the days that wait, and is still on when the
  // file is read, is told once, as at the server that read the file first.
  {
    const Notes begins = {
        [=] { dailyReport(kSilas, "Silas", day7, 266); },
        [=] { dailyReport(kSilas, "Silas", day8, 250); },
        [=] { dailyReport(kSilas, "Silas", day9, 240); },
    };
    const Outcome first = serverAfter(week, begins, false);
    const std::string firstText = gEmails.size() == 1 ? gEmails[0].message : "?";
    const Outcome late = serverAfter(week, begins, true);
    CHECK(first.emails == 1 && late.emails == 1 && sameOutcome(first, late));
    // The first server wrote at day 8, from loop() once that report was handled. The late one
    // writes when all three are taken, with the last of them as the last day. Both name the
    // client: neither knows a site.
    CHECK(firstText.rfind("dev:860000000000001: the solar panel is dropping out. On 2 of the last 3 days", 0) == 0);
    CHECK(firstText.find("(4.2 h in the last day)") != std::string::npos);
    CHECK(gEmails.size() == 1 &&
          gEmails[0].message.rfind("dev:860000000000001: the solar panel is dropping out. On 2 of the last 3 days", 0) == 0);
    CHECK(gEmails.size() == 1 && gEmails[0].message.find("(4.0 h in the last day)") != std::string::npos);
  }
  // One that begins and ends among them is over when the file is read, and is not told. The
  // server that read the file first told it when it began. A limit: the table and the file are
  // the same, the emails are those of what still holds.
  {
    const Notes over = {
        [=] { dailyReport(kSilas, "Silas", day7, 266); },
        [=] { dailyReport(kSilas, "Silas", day8, 250); },
        [=] { dailyReport(kSilas, "Silas", day9, 829); },
        [=] { dailyReport(kSilas, "Silas", day10, 829); },
    };
    const Outcome first = serverAfter(week, over, false);
    gLog.clear();
    const Outcome late = serverAfter(week, over, true);
    CHECK(first.emails == 1 && late.emails == 0 && sameOutcome(first, late));
    CHECK(panelOf(kSilas).usualSunMin == 0 && panelOf(kSilas).owed == 0);
    // The server's log has both, at either.
    CHECK(logHas("Solar panel of dev:860000000000001 is dropping out", "warn"));
    CHECK(logHas("Solar panel of dev:860000000000001 shows its usual sun again", "info"));
  }
  // An alert that was owed when the server went down (the Notecard had not taken it) is in the
  // file. While the file is still to be read, loop() sends none, also not for a line that a try
  // has read already: a day that waits may end the dropping out.
  {
    freshServer();
    for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
    dailyReport(kSilas, "Silas", day7, 266);
    gCardReplies = {CARD_ERR, CARD_SILENT};
    dailyReport(kSilas, "Silas", day8, 250);
    CHECK(gEmails.empty() && panelOf(kSilas).owed == panelday::OWED_DROP);
    const std::string owedFile = fileText();
    CHECK(owedFile.rfind(kSilasHead + "1,", 0) == 0);
    // Two tries read the line and then fail; the third reads the file whole.
    writeFileText(owedFile);
    loseRam({});
    gEmails.clear();
    gCardRequests = 0;
    gWrites = 0;
    gReadsToFail = 2;
    gReadFailAfter = (long)owedFile.size();
    loadPanelDays();
    CHECK(!gPanelDaysTaken && panelOf(kSilas).owed == panelday::OWED_DROP);
    gMillis += 300000;  // five minutes since the start: the time at which an owed alert is tried
    loopPanels();
    CHECK(!gPanelDaysTaken && gPanelDaysLoadTries == 2 && gEmails.empty() && gCardRequests == 0);
    retryOwedPanelAlerts();
    CHECK(gEmails.empty() && gCardRequests == 0);
    gMillis += 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gEmails.size() == 1 && panelOf(kSilas).owed == 0 && gWrites == 1);
    CHECK(fileText().rfind(kSilasHead + "0,", 0) == 0);
    // With two days that end it waiting: nothing is told any more.
    writeFileText(owedFile);
    loseRam({});
    gEmails.clear();
    gReadsToFail = 2;
    gReadFailAfter = (long)owedFile.size();
    loadPanelDays();
    dailyReport(kSilas, "Silas", day9, 829);
    dailyReport(kSilas, "Silas", day10, 829);
    gMillis += 300000;
    loopPanels();
    CHECK(!gPanelDaysTaken && gEmails.empty() && panelOf(kSilas).owed == panelday::OWED_DROP);
    gMillis += 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gEmails.empty() && panelOf(kSilas).owed == 0 && panelOf(kSilas).usualSunMin == 0);
    gMillis += 300000;
    loopPanels();
    CHECK(gEmails.empty());
    const Outcome late = outcomeNow();
    // (The server that read the file at its start sent it with the first of those days.)
    writeFileText(owedFile);
    loseRam({});
    loadPanelDays();
    dailyReport(kSilas, "Silas", day9, 829);
    CHECK(gEmails.size() == 1);
    dailyReport(kSilas, "Silas", day10, 829);
    CHECK(gEmails.size() == 1 && sameOutcome(outcomeNow(), late));
  }

  // Many made-up runs: four clients with days and alarms from before the start in the file,
  // then up to 30 notes: days in and out of order and a second time, alarm notes of a day's own
  // minute and of others, clients removed. The late server ends with the first one's table and
  // file, and sends no email that the first one did not send.
  uint32_t seed = 20261205UL;
  auto next = [&seed]() {
    seed = seed * 1664525UL + 1013904223UL;
    return (unsigned)(seed >> 8);
  };
  static const char *const kUids[4] = {"dev:1", "dev:2", "dev:3", "dev:4"};
  unsigned ran = 0, told = 0, fewer = 0, removals = 0, lateDays = 0, said = 0, repeats = 0, dropping = 0, alarmOn = 0;
  for (int round = 0; round < 80; ++round) {
    freshServer();
    const int before = 1 + (int)(next() % 11U);
    for (int d = 0; d < before; ++d) {
      for (int c = 0; c < 4; ++c) {
        if (next() % 5U == 0) continue;
        dailyReport(kUids[c], "Site", kDay0 + (uint32_t)d * kDaySec, next() % 4U == 0 ? 200U + next() % 100U : 800U + next() % 60U);
        if (next() % 9U == 0) panelNote(kUids[c], kDay0 + (uint32_t)d * kDaySec + (next() % 2U) * 900UL, next() % 2U ? 26U : 0U);
      }
    }
    const std::string base = fileText();
    if (base == "(no file)") continue;  // nothing to read late
    Notes notes;
    const int count = 1 + (int)(next() % 30U);
    for (int i = 0; i < count; ++i) {
      const char *const uid = kUids[next() % 4U];
      const unsigned what = next() % 20U;
      const bool isLate = next() % 4U == 0;
      int index = before + i / 3 - (isLate ? 1 + (int)(next() % 4U) : 0);
      if (index < 0) index = 0;
      const uint32_t day = kDay0 + (uint32_t)index * kDaySec;
      if (what < 12) {
        const unsigned sun = next() % 3U == 0 ? 200U + next() % 100U : 800U + next() % 60U;
        notes.push_back([=] { dailyReport(uid, "Site", day, sun); });
        lateDays += isLate ? 1 : 0;
      } else if (what < 16) {
        const unsigned hours = next() % 2U ? 26U + next() % 48U : 0U;
        const uint32_t at = day + (next() % 3U == 0 ? 0UL : (uint32_t)(next() % 3000U));
        notes.push_back([=] { panelNote(uid, at, hours); });
        ++said;
      } else if (what < 17) {
        notes.push_back([=] { removeClientMetadata(uid); });
        ++removals;
      } else if (!notes.empty()) {
        const std::function<void()> again = notes[next() % notes.size()];
        notes.push_back(again);
        ++repeats;
      }
    }
    const Outcome first = serverAfter(base, notes, false);
    const Outcome late = serverAfter(base, notes, true);
    CHECK(sameOutcome(first, late));
    CHECK(late.emails <= first.emails);
    if (!sameOutcome(first, late)) {
      printf("  round %d: %d notes, %zu and %zu lines\n", round, count, first.lines.size(), late.lines.size());
    }
    ++ran;
    told += late.emails > 0 ? 1 : 0;
    fewer += late.emails < first.emails ? 1 : 0;
    for (const panelday::ClientPanel &panel : late.panels) {
      dropping += panel.usualSunMin > 0 ? 1 : 0;
      alarmOn += panel.darkHours > 0 ? 1 : 0;
    }
  }
  // The runs had what they are about.
  CHECK(ran >= 75 && told >= 10 && removals >= 20 && lateDays >= 100 && said >= 100 && repeats >= 50);
  CHECK(dropping >= 10 && alarmOn >= 20);
  printf("  (late read against first read: %u runs, %u with an email, %u with fewer emails late, %u removals, %u late days, "
         "%u alarm notes, %u notes a second time; at the end %u panels dropping out and %u alarms on)\n",
         ran, told, fewer, removals, lateDays, said, repeats, dropping, alarmOn);
  if (!(ran >= 75 && told >= 10 && removals >= 20 && lateDays >= 100 && said >= 100 && repeats >= 50 && dropping >= 10 &&
        alarmOn >= 20)) {
    printf("  runs %u, told %u, fewer %u, removals %u, late days %u, said %u, repeats %u, dropping %u, alarm on %u\n", ran,
           told, fewer, removals, lateDays, said, repeats, dropping, alarmOn);
  }
}

// More arrive while the file is still to be read than can wait (ARRIVALS_MAX): the oldest give
// way, as notes that never came. The server then holds what a server that read the file first
// holds when only the others came.
static void testTooManyWait() {
  const std::string::size_type npos = std::string::npos;
  const char *const kTooMany = "WARNING: Too many wait for the file of panel days - the oldest is dropped\n";
  const char *const kTooManyLog = "Panel days waiting for their file: the oldest dropped (too many)";
  freshServer();
  for (int d = 0; d < 3; ++d) dailyReport("dev:1", "North", kDay0 + (uint32_t)d * kDaySec, 700);
  const std::string file = fileText();
  // 45 notes of five clients: a day each in turn, and now and then an alarm note.
  Notes all;
  for (int i = 0; i < panelday::ARRIVALS_MAX + 5; ++i) {
    all.push_back([i] {
      char uid[16];
      snprintf(uid, sizeof(uid), "dev:%d", 1 + i % 5);
      const uint32_t day = kDay0 + (uint32_t)(3 + i / 5) * kDaySec;
      if (i % 9 == 4) {
        panelNote(uid, day + 1800UL, 26U + (unsigned)i);
      } else {
        dailyReport(uid, "Site", day, 700U + (unsigned)i);
      }
    });
  }
  const Notes last(all.begin() + 5, all.end());
  CHECK(last.size() == panelday::ARRIVALS_MAX);
  const Outcome firstOfAll = serverAfter(file, all, false);
  const Outcome firstOfLast = serverAfter(file, last, false);
  CHECK(!sameOutcome(firstOfAll, firstOfLast));  // the first five are not without effect
  // As many as can wait: none gives way.
  gLog.clear();
  CHECK(sameOutcome(serverAfter(file, last, true), firstOfLast));
  CHECK(gSerial.find("Too many wait") == npos && !logHas(kTooManyLog, "warn"));
  // Five more.
  writeFileText(file);
  loseRam({});
  gLog.clear();
  gOpensToFail = 1;
  loadPanelDays();
  for (int i = 0; i < panelday::ARRIVALS_MAX; ++i) all[(size_t)i]();
  CHECK(gPanelWaiting.size() == panelday::ARRIVALS_MAX && gPanelWaiting.dropped() == 0);
  CHECK(gSerial.find("Too many wait") == npos && !logHas(kTooManyLog, "warn"));
  for (int i = panelday::ARRIVALS_MAX; i < panelday::ARRIVALS_MAX + 5; ++i) {
    gSerial.clear();
    all[(size_t)i]();
    CHECK(gPanelWaiting.size() == panelday::ARRIVALS_MAX && gPanelWaiting.dropped() == i - panelday::ARRIVALS_MAX + 1);
    CHECK(gSerial.find(kTooMany) != npos);
    int logged = 0;
    for (const LogLine &l : gLog) logged += l.message == kTooManyLog ? 1 : 0;
    CHECK(logged == 1);  // in the server's log once, from the first that gave way on
  }
  CHECK(gPanelClientCount == 0 && !gPanelDaysTaken);
  gSerial.clear();
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelWaiting.size() == 0 && gPanelWaiting.dropped() == 0);
  CHECK(gSerial.find("Panel days, alarms and removals that waited for the file, now taken: 40\n") != npos);
  CHECK(sameOutcome(outcomeNow(), firstOfLast));
  CHECK(!sameOutcome(outcomeNow(), firstOfAll));
  // The next time the file is read late, the log says it again.
  writeFileText(file);
  loseRam({});
  gLog.clear();
  gOpensToFail = 1;
  loadPanelDays();
  for (const auto &note : all) note();
  CHECK(logHas(kTooManyLog, "warn") && gPanelWaiting.dropped() == 5);

  // A client is removed first of all, and then more arrive than can wait: its removal does not
  // give way, the oldest days do. (Nothing would say the removal again, and its panel would be
  // back with the file's line.) The server then holds what a server that read the file first
  // holds when the removal and only the later notes came.
  Notes removedFirst = {[] { removeClientMetadata("dev:1"); }};
  removedFirst.insert(removedFirst.end(), all.begin(), all.end());
  Notes removedLast = {[] { removeClientMetadata("dev:1"); }};
  removedLast.insert(removedLast.end(), all.begin() + 6, all.end());
  CHECK(removedLast.size() == panelday::ARRIVALS_MAX);
  const Outcome wantRemoved = serverAfter(file, removedLast, false);
  CHECK(!sameOutcome(wantRemoved, firstOfLast));
  writeFileText(file);
  loseRam({});
  gOpensToFail = 1;
  loadPanelDays();
  for (const auto &note : removedFirst) note();
  CHECK(gPanelWaiting.size() == panelday::ARRIVALS_MAX && gPanelWaiting.dropped() == 6);
  CHECK(gPanelWaiting.at(0).kind == panelday::ARRIVAL_GONE && strcmp(gPanelWaiting.at(0).uid, "dev:1") == 0);
  for (uint8_t i = 1; i < gPanelWaiting.size(); ++i) CHECK(gPanelWaiting.at(i).kind != panelday::ARRIVAL_GONE);
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelWaiting.size() == 0);
  CHECK(sameOutcome(outcomeNow(), wantRemoved));
  // dev:1's days from before its removal are gone: what it has, it reported after.
  CHECK(panelOf("dev:1").strip.size() > 0 && panelOf("dev:1").strip.at(0).end >= kDay0 + 4UL * kDaySec);
}

// The file is read late, and more clients reported meanwhile than the table has room for
// beside the file's. As at a server that read the file first, an arrival of a client without
// an entry has the panel that the server heard of longest ago give way when that panel is more
// than two days behind it, and is not kept otherwise.
static void testLateReadIntoFullTable() {
  const std::string::size_type npos = std::string::npos;
  freshServer();
  dailyReport("dev:90", "Older", kDay0 - 10UL * kDaySec, 700);
  dailyReport("dev:91", "Old", kDay0 - 3UL * kDaySec, 700);
  dailyReport("dev:92", "Newer", kDay0 + 20UL * kDaySec, 700);
  const std::string file = fileText();
  CHECK(linesIn(file) == 3);
  Notes reports;
  for (int c = 0; c < MAX_CLIENT_METADATA; ++c) {
    reports.push_back([c] {
      char uid[16];
      snprintf(uid, sizeof(uid), "dev:%d", c + 1);
      dailyReport(uid, "Site", kDay0 + (uint32_t)c, 700);  // dev:1 is the stalest of them, heard of at kDay0
    });
  }
  const Outcome first = serverAfter(file, reports, false);
  CHECK(first.uids.size() == (size_t)MAX_CLIENT_METADATA && findPanelClient("dev:92") != nullptr);
  // The 18th and the 19th of them each find a panel that is days behind them, which gives way.
  // The 20th finds none: the one heard of longest ago is then dev:1's, 19 seconds before it.
  CHECK(findPanelClient("dev:90") == nullptr && findPanelClient("dev:91") == nullptr);
  CHECK(findPanelClient("dev:1") != nullptr && findPanelClient("dev:19") != nullptr && findPanelClient("dev:20") == nullptr);

  writeFileText(file);
  loseRam({});
  gOpensToFail = 1;
  loadPanelDays();
  for (const auto &report : reports) report();
  // They wait: the table is as the try left it.
  CHECK(gPanelClientCount == 0 && gPanelWaiting.size() == MAX_CLIENT_METADATA && !gPanelDaysTaken);
  CHECK_TEXT(fileText(), file);
  gSerial.clear();
  gLog.clear();
  gWrites = 0;
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA);
  CHECK(gSerial.find("Panel days taken up for clients: 3\n") != npos);
  CHECK(gSerial.find("Panel days, alarms and removals that waited for the file, now taken: 20\n") != npos);
  CHECK(findPanelClient("dev:90") == nullptr);  // heard of longest ago: gives way to the 18th of them
  CHECK(findPanelClient("dev:91") == nullptr);  // three days behind the 19th: gives way to it
  CHECK(findPanelClient("dev:1") != nullptr && findPanelClient("dev:2") != nullptr);  // 19 seconds behind the 20th: stays
  CHECK(findPanelClient("dev:19") != nullptr && findPanelClient("dev:20") == nullptr);
  CHECK(panelOf("dev:92").strip.size() == 1 && panelOf("dev:1").strip.size() == 1);
  CHECK(gSerial.find("WARNING: Panel days full (20) - dropping those of dev:90\n") != npos);
  CHECK(gSerial.find("WARNING: Panel days full (20) - dropping those of dev:91\n") != npos);
  CHECK(gSerial.find("WARNING: Panel days full (20) - those of dev:20 are not kept\n") != npos);
  CHECK(gSerial.find("dropping those of dev:1\n") == npos && gSerial.find("those of dev:19 are not kept") == npos);
  {
    int dropped = 0;
    int notKept = 0;
    for (const LogLine &l : gLog) {
      dropped += l.message == "Panel days dropped for a client (table full)" ? 1 : 0;
      notKept += l.message == "Panel days not kept for a client (table full)" ? 1 : 0;
    }
    CHECK(dropped == 2 && notKept == 1);
  }
  // The file follows in the same pass of loop().
  CHECK(gWrites == 1 && !gPanelDaysDirty);
  const std::string after = fileText();
  CHECK(linesIn(after) == MAX_CLIENT_METADATA);
  CHECK(after.find("\"c\":\"dev:90\"") == npos && after.find("\"c\":\"dev:91\"") == npos);
  CHECK(after.find("\"c\":\"dev:20\"") == npos && after.find("\"c\":\"dev:1\"") != npos);
  CHECK(after.find("\"c\":\"dev:92\"") != npos);
  CHECK(sameOutcome(outcomeNow(), first));

  // Every panel of the file still reports, and the table is full with them: of three clients
  // more that report while the file is still to be read, nothing is kept once it is read, as at
  // the server that read it first. Nothing changed, and nothing is written.
  {
    std::string twenty;
    for (int c = 0; c < MAX_CLIENT_METADATA; ++c) {
      char line[96];
      snprintf(line, sizeof(line), "{\"c\":\"dev:%d\",\"pd\":[1,0,0,%lu,0,0]}\n",
               c + 1, (unsigned long)(kDay0 + (unsigned long)c));
      twenty += line;
    }
    const Notes more = {
        [] { dailyReport("dev:30", "New", kDay0 + kDaySec, 700); },
        [] { panelNote("dev:31", kDay0 + kDaySec + 60UL, 26); },
        [] { dailyReport("dev:32", "New", kDay0 + 2UL * kDaySec, 700); },  // 48 hours after dev:1 to the second: not yet
    };
    const Outcome full = serverAfter(twenty, more, false);
    CHECK(full.uids.size() == (size_t)MAX_CLIENT_METADATA);
    CHECK(findPanelClient("dev:30") == nullptr && findPanelClient("dev:31") == nullptr && findPanelClient("dev:32") == nullptr);
    CHECK(findPanelClient("dev:1") != nullptr && findPanelClient("dev:20") != nullptr);
    CHECK_TEXT(fileText(), twenty);
    writeFileText(twenty);
    loseRam({});
    gOpensToFail = 1;
    loadPanelDays();
    for (const auto &note : more) note();
    CHECK(gPanelClientCount == 0 && gPanelWaiting.size() == 3 && !gPanelDaysTaken);
    gSerial.clear();
    gLog.clear();
    gWrites = 0;
    gMillis += 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA && gPanelWaiting.size() == 0);
    CHECK(gSerial.find("Panel days taken up for clients: 20\n") != npos);
    CHECK(gSerial.find("Panel days, alarms and removals that waited for the file, now taken: 3\n") != npos);
    CHECK(gSerial.find("WARNING: Panel days full (20) - those of dev:30 are not kept\n") != npos);
    CHECK(gSerial.find("WARNING: Panel days full (20) - those of dev:31 are not kept\n") != npos);
    CHECK(gSerial.find("WARNING: Panel days full (20) - those of dev:32 are not kept\n") != npos);
    CHECK(gSerial.find("dropping those of") == npos);
    CHECK(gWrites == 0 && !gPanelDaysDirty);
    CHECK_TEXT(fileText(), twenty);
    CHECK(sameOutcome(outcomeNow(), full));
    // A second later dev:1's panel is two days and a second behind, and gives way.
    const Notes later = {[] { dailyReport("dev:33", "New", kDay0 + 2UL * kDaySec + 1UL, 700); }};
    const Outcome gaveWay = serverAfter(twenty, later, false);
    CHECK(findPanelClient("dev:33") != nullptr && findPanelClient("dev:1") == nullptr && gPanelClientCount == MAX_CLIENT_METADATA);
    CHECK(sameOutcome(serverAfter(twenty, later, true), gaveWay));
    CHECK(findPanelClient("dev:33") != nullptr && findPanelClient("dev:1") == nullptr);
  }

  // A file with more lines than the table holds (the server writes none such: one put there by
  // hand, or from a server with a larger table), read as far as its 20th line: the table is
  // full while the file is still to be read.
  std::string many;
  size_t lastLine = 0;
  for (int c = 0; c < MAX_CLIENT_METADATA + 1; ++c) {
    char line[96];
    snprintf(line, sizeof(line), "{\"c\":\"dev:%d\",\"pd\":[1,0,0,%lu,0,0]}\n",
             c + 1, (unsigned long)(kDay0 + 1000UL + (unsigned long)c));
    lastLine = many.size();
    many += line;
  }
  writeFileText(many);
  loseRam({});
  gReadsToFail = 1;
  gReadFailAfter = (long)lastLine;
  loadPanelDays();
  CHECK(!gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA && findPanelClient("dev:21") == nullptr);
  // A client with an entry is removed, and then the client of the line that is not read yet,
  // after a day of it arrived. Nothing is touched: the removals wait their turn, the second
  // behind the day. (Before the sixth round the table itself had to note a removal, and a full
  // one could not: the line of the second client came back when the file was read.)
  const Notes gone = {
      [] { removeClientMetadata("dev:5"); },
      [] { dailyReport("dev:21", "Last", kDay0 + kDaySec, 700); },
      [] { removeClientMetadata("dev:21"); },
      [] { removeClientMetadata("dev:21"); },
  };
  const panelday::ClientPanel five = panelOf("dev:5");
  CHECK(removeClientMetadata("dev:5"));  // for its line, which the table has
  CHECK(gPanelClientCount == MAX_CLIENT_METADATA && samePanel(panelOf("dev:5"), five) && gPanelWaiting.size() == 1);
  gone[1]();
  CHECK(gPanelWaiting.size() == 2);
  CHECK(removeClientMetadata("dev:21"));  // for the day that waits
  CHECK(gPanelWaiting.size() == 3 && gPanelClientCount == MAX_CLIENT_METADATA && findPanelClient("dev:21") == nullptr);
  CHECK(gPanelWaiting.at(0).kind == panelday::ARRIVAL_GONE && gPanelWaiting.at(1).kind == panelday::ARRIVAL_DAY &&
        gPanelWaiting.at(2).kind == panelday::ARRIVAL_GONE);
  CHECK(!removeClientMetadata("dev:21"));
  CHECK(gPanelWaiting.size() == 3);
  CHECK(findPanelClient("dev:1") != nullptr && findPanelClient("dev:20") != nullptr);
  // The file is read. The 21st line takes the place of the stalest panel, as it does at a server
  // that reads the file whole at its start; then the removals are carried out. Nothing of the
  // two clients is left, in the table or in the file.
  gSerial.clear();
  gWrites = 0;
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA - 2 && gPanelWaiting.size() == 0);
  CHECK(findPanelClient("dev:5") == nullptr && findPanelClient("dev:21") == nullptr && findPanelClient("dev:1") == nullptr);
  CHECK(gSerial.find("Panel days taken up for clients: 1\n") != npos);
  CHECK(gSerial.find("WARNING: Panel days full (20) - dropping those of dev:1\n") != npos);
  CHECK(gSerial.find("Panel days, alarms and removals that waited for the file, now taken: 3\n") != npos);
  CHECK(gWrites == 1 && !gPanelDaysDirty && linesIn(fileText()) == MAX_CLIENT_METADATA - 2);
  CHECK(fileText().find("\"c\":\"dev:5\"") == npos && fileText().find("\"c\":\"dev:21\"") == npos);
  const Outcome late = outcomeNow();
  // The server that read the file whole at its start and heard the same holds the same.
  CHECK(sameOutcome(serverAfter(many, gone, false), late));
  CHECK(gPanelClientCount == MAX_CLIENT_METADATA - 2);
  // A restart: the two stay gone.
  restartServer({});
  CHECK(gPanelClientCount == MAX_CLIENT_METADATA - 2 && findPanelClient("dev:5") == nullptr &&
        findPanelClient("dev:21") == nullptr);
}

// A file with more lines than the table holds, read whole: at the start, and late. The server
// writes none such (one put there by hand, or restored from a server with a larger table). A
// line that comes when the table is full is one of those among which one gives way: the one
// heard of longest ago, and of several of the same second the one with the lowest id. That may
// be the line's own panel, which then gets no entry. Either way a line goes from the file with
// its next write. The panels that are kept are therefore the same in whatever order the lines
// are read, and so after a file that took two tries (the sixth round's own review: a line as old
// as the stalest in the table always gave way itself, whatever its id, and a file read in two
// tries kept another client's days than the same file read at the start).
static void testFileWithMoreLinesThanTheTable() {
  const std::string::size_type npos = std::string::npos;
  auto lineOf = [](int client, unsigned long saidAt) {
    char line[96];
    snprintf(line, sizeof(line), "{\"c\":\"dev:%d\",\"pd\":[1,0,0,%lu,0,0]}\n", client, saidAt);
    return std::string(line);
  };
  std::vector<std::string> lines;
  for (int c = 1; c <= MAX_CLIENT_METADATA; ++c) {
    lines.push_back(lineOf(c, (unsigned long)kDay0 + 1000UL + (unsigned long)c));  // dev:1 is the stalest of them
  }
  lines.push_back(lineOf(21, (unsigned long)kDay0 + 500UL));   // heard of before every one in the table: itself dropped
  lines.push_back(lineOf(22, (unsigned long)kDay0 + 1001UL));  // as long ago as the stalest (dev:1), higher id: dev:1 gives way
  lines.push_back(lineOf(23, (unsigned long)kDay0 + 5000UL));  // heard of later: the stalest gives way, now dev:22
  lines.push_back(lineOf(0, (unsigned long)kDay0 + 1002UL));   // as long ago as the stalest now (dev:2), lower id: itself dropped
  lines.push_back(lineOf(24, (unsigned long)kDay0 + 1002UL));  // as long ago as dev:2 too, higher id: dev:2 gives way
  std::string many;
  for (const std::string &line : lines) many += line;
  CHECK(linesIn(many) == MAX_CLIENT_METADATA + 5);
  // The panels that are kept: the twenty heard of latest, and of those of one second the higher ids.
  std::vector<std::string> kept;
  for (int c = 3; c <= MAX_CLIENT_METADATA; ++c) kept.push_back("dev:" + std::to_string(c));
  kept.push_back("dev:23");
  kept.push_back("dev:24");
  std::sort(kept.begin(), kept.end());
  for (int late = 0; late < 2; ++late) {
    writeFileText(many);
    loseRam({});
    gLog.clear();
    gWrites = 0;
    if (late != 0) {
      gOpensToFail = 1;
    }
    loadPanelDays();
    if (late != 0) {
      CHECK(!gPanelDaysTaken && gPanelClientCount == 0);
      gSerial.clear();
      gLog.clear();
      gMillis += 300000;
      loopPanels();
    }
    CHECK(gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA && gPanelWaiting.size() == 0);
    CHECK(findPanelClient("dev:1") == nullptr && findPanelClient("dev:2") == nullptr &&
          findPanelClient("dev:3") != nullptr && findPanelClient("dev:20") != nullptr);
    CHECK(findPanelClient("dev:21") == nullptr && findPanelClient("dev:22") == nullptr &&
          findPanelClient("dev:0") == nullptr);
    CHECK(findPanelClient("dev:23") != nullptr && findPanelClient("dev:24") != nullptr);
    CHECK(outcomeNow().uids == kept);
    if (findPanelClient("dev:23") != nullptr && findPanelClient("dev:24") != nullptr) {
      CHECK(panelOf("dev:23").saidAt == kDay0 + 5000UL && panelOf("dev:24").saidAt == kDay0 + 1002UL);
      CHECK(findPanelClient("dev:23") == &gPanelClients[0]);  // in the place of dev:1, which dev:22 had between
      CHECK(findPanelClient("dev:24") == &gPanelClients[1]);  // in the place of dev:2
    }
    // Each is said, with the client whose days go.
    CHECK(gSerial.find("WARNING: Panel days full (20) - dropping those of dev:21\n") != npos);
    CHECK(gSerial.find("WARNING: Panel days full (20) - dropping those of dev:1\n") != npos);
    CHECK(gSerial.find("WARNING: Panel days full (20) - dropping those of dev:22\n") != npos);
    CHECK(gSerial.find("WARNING: Panel days full (20) - dropping those of dev:2\n") != npos);
    CHECK(gSerial.find("WARNING: Panel days full (20) - dropping those of dev:0\n") != npos);
    CHECK(gSerial.find("dropping those of dev:3\n") == npos && gSerial.find("dropping those of dev:23\n") == npos &&
          gSerial.find("dropping those of dev:24\n") == npos);
    CHECK(gSerial.find("Panel days taken up for clients: 23\n") != npos);
    {
      int dropped = 0;
      for (const LogLine &l : gLog) dropped += l.message == "Panel days dropped for a client (table full)" ? 1 : 0;
      CHECK(dropped == 5);
    }
    // The file follows: with the next pass of loop() that is due after a start, and in the pass
    // that read it late.
    if (late == 0) {
      CHECK(gWrites == 0 && gPanelDaysDirty);
      CHECK_TEXT(fileText(), many);
      gMillis += 300000;
      loopPanels();
    }
    CHECK(gWrites == 1 && !gPanelDaysDirty);
    const std::string after = fileText();
    CHECK(linesIn(after) == MAX_CLIENT_METADATA);
    CHECK(after.find("\"c\":\"dev:1\"") == npos && after.find("\"c\":\"dev:2\"") == npos &&
          after.find("\"c\":\"dev:21\"") == npos && after.find("\"c\":\"dev:22\"") == npos &&
          after.find("\"c\":\"dev:0\"") == npos);
    CHECK(after.find("\"c\":\"dev:3\"") != npos && after.find("\"c\":\"dev:20\"") != npos &&
          after.find("\"c\":\"dev:23\"") != npos && after.find("\"c\":\"dev:24\"") != npos);
    CHECK(gOpenFiles == 0);
  }
  const Outcome first = serverAfter(many, {}, false);
  CHECK(first.uids == kept);

  // The same lines in other orders: backwards, and shuffled forty ways. The same panels are kept.
  auto textOf = [](const std::vector<std::string> &order) {
    std::string text;
    for (const std::string &line : order) text += line;
    return text;
  };
  std::vector<std::string> order(lines.rbegin(), lines.rend());
  CHECK(sameOutcome(serverAfter(textOf(order), {}, false), first));
  CHECK(sameOutcome(serverAfter(textOf(order), {}, true), first));
  uint32_t seed = 12345;
  for (int run = 0; run < 40; ++run) {
    for (size_t k = order.size() - 1; k > 0; --k) {
      seed = seed * 1664525UL + 1013904223UL;
      std::swap(order[k], order[(seed >> 8) % (k + 1)]);
    }
    const Outcome shuffled = serverAfter(textOf(order), {}, run % 2 != 0);
    CHECK(sameOutcome(shuffled, first));
    CHECK(shuffled.uids == kept);
  }

  // Read in two tries: the first has no memory for the first line and takes the others, so that
  // line comes last, at the second try, with those that the first try left without an entry.
  for (int which = 0; which < 4; ++which) {
    // The file as above; the file backwards; and the two of the finding: the two oldest lines
    // are of one second, one first in the file and one last; and every line is of one second.
    std::string file = which == 0 ? many : textOf(std::vector<std::string>(lines.rbegin(), lines.rend()));
    std::vector<std::string> want = kept;
    if (which == 2) {
      file = lineOf(5, (unsigned long)kDay0 + 1000UL);
      for (int c = 0; c < MAX_CLIENT_METADATA - 1; ++c) file += lineOf(100 + c, (unsigned long)kDay0 + 2000UL + (unsigned long)c);
      file += lineOf(6, (unsigned long)kDay0 + 1000UL);
      want.clear();
      for (int c = 0; c < MAX_CLIENT_METADATA - 1; ++c) want.push_back("dev:" + std::to_string(100 + c));
      want.push_back("dev:6");  // of dev:5 and dev:6 the lower id gives way
      std::sort(want.begin(), want.end());
    } else if (which == 3) {
      file.clear();
      want.clear();
      for (int c = 1; c <= MAX_CLIENT_METADATA + 1; ++c) {
        file += lineOf(c, (unsigned long)kDay0 + 1000UL);
        if (c != 1) want.push_back("dev:" + std::to_string(c));  // dev:1 is the lowest id, as strcmp() has them
      }
      std::sort(want.begin(), want.end());
    }
    const Outcome atStart = serverAfter(file, {}, false);
    CHECK(atStart.uids == want);
    writeFileText(file);
    loseRam({});
    gWrites = 0;
    heapLeft(0, 1);
    loadPanelDays();
    heapLeft(-1);
    CHECK(!gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA && gWrites == 0);
    CHECK_TEXT(fileText(), file);
    gMillis += 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA && !gPanelDaysDirty);
    CHECK(sameOutcome(outcomeNow(), atStart));
    CHECK(outcomeNow().uids == want);
    CHECK(gOpenFiles == 0);
  }
}

// Panels that the server heard of at the same second, in a full table (clients whose reports
// come at the same minute), and has not heard of for more than two days since: the one with the
// lowest id gives way to a client that is new. Which one it is must not depend on the order of
// the table, and that order is another after a file that was read in more than one try (the
// review of the fifth round's own finding: before, the first of them in the table gave way, and
// the late server dropped another client's days than the server that read the file at its
// start).
static void testSameAgeGivesWayById() {
  static const int kOrder[MAX_CLIENT_METADATA] = {15, 7, 1, 20, 3, 12, 9, 18, 2, 11, 6, 14, 4, 19, 8, 13, 5, 17, 10, 16};
  std::string file;
  for (int i = 0; i < MAX_CLIENT_METADATA; ++i) {
    char line[96];
    snprintf(line, sizeof(line), "{\"c\":\"dev:%d\",\"pd\":[1,0,0,%lu,0,0]}\n",
             kOrder[i], (unsigned long)kDay0 + 1000UL);
    file += line;
  }
  const Notes notes = {
      [] { dailyReport("dev:30", "New", kDay0 + 3UL * kDaySec, 700); },
      [] { dailyReport("dev:31", "New", kDay0 + 3UL * kDaySec + 60UL, 700); },
      [] { dailyReport("dev:32", "New", kDay0 + 3UL * kDaySec + 120UL, 700); },
  };
  // The server that reads the file whole at its start: its table is in the file's order.
  const Outcome first = serverAfter(file, notes, false);
  CHECK(first.uids.size() == (size_t)MAX_CLIENT_METADATA);
  // The three lowest ids, as strcmp() has them, gave way: not the three at the table's start.
  CHECK(findPanelClient("dev:1") == nullptr && findPanelClient("dev:10") == nullptr && findPanelClient("dev:11") == nullptr);
  CHECK(findPanelClient("dev:15") != nullptr && findPanelClient("dev:7") != nullptr && findPanelClient("dev:12") != nullptr);
  CHECK(findPanelClient("dev:2") != nullptr && findPanelClient("dev:30") != nullptr && findPanelClient("dev:32") != nullptr);
  // The server whose first try had no memory for the first line and read the others: its table
  // begins with the second line's client, and the first line's comes last, at the second try.
  writeFileText(file);
  loseRam({});
  gEmails.clear();
  heapLeft(0, 1);
  loadPanelDays();
  heapLeft(-1);
  CHECK(!gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA - 1);
  CHECK_TEXT(gPanelClients[0].clientUid, "dev:7");
  for (const auto &note : notes) note();
  CHECK(gPanelWaiting.size() == 3 && gPanelClientCount == MAX_CLIENT_METADATA - 1);
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA && gPanelWaiting.size() == 0);
  CHECK(findPanelClient("dev:15") != nullptr && findPanelClient("dev:7") != nullptr && findPanelClient("dev:20") != nullptr);
  CHECK(findPanelClient("dev:1") == nullptr && findPanelClient("dev:10") == nullptr && findPanelClient("dev:11") == nullptr);
  CHECK(sameOutcome(outcomeNow(), first));
  // One heard of earlier than those of the same second still goes before them, whatever its id.
  std::string older = file;
  const std::string was =
      "{\"c\":\"dev:9\",\"pd\":[1,0,0," + std::to_string((unsigned long)kDay0 + 1000UL) + ",0,0]}\n";
  const std::string now = "{\"c\":\"dev:9\",\"pd\":[1,0,0," + std::to_string((unsigned long)kDay0 + 999UL) + ",0,0]}\n";
  CHECK(older.find(was) != std::string::npos);
  older.replace(older.find(was), was.size(), now);
  const Notes one = {[] { dailyReport("dev:30", "New", kDay0 + 3UL * kDaySec, 700); }};
  serverAfter(older, one, false);
  CHECK(findPanelClient("dev:9") == nullptr && findPanelClient("dev:1") != nullptr && gPanelClientCount == MAX_CLIENT_METADATA);
  CHECK(findPanelClient("dev:30") != nullptr);
  serverAfter(older, one, true);
  CHECK(findPanelClient("dev:9") == nullptr && findPanelClient("dev:1") != nullptr && gPanelClientCount == MAX_CLIENT_METADATA);
  CHECK(findPanelClient("dev:30") != nullptr);
  // A day after them none gives way, in either order of the table: the three are not kept.
  const Notes soon = {
      [] { dailyReport("dev:30", "New", kDay0 + kDaySec, 700); },
      [] { dailyReport("dev:31", "New", kDay0 + kDaySec + 60UL, 700); },
      [] { dailyReport("dev:32", "New", kDay0 + kDaySec + 120UL, 700); },
  };
  const Outcome kept = serverAfter(file, soon, false);
  CHECK(kept.uids.size() == (size_t)MAX_CLIENT_METADATA);
  CHECK(findPanelClient("dev:30") == nullptr && findPanelClient("dev:31") == nullptr && findPanelClient("dev:32") == nullptr);
  CHECK(findPanelClient("dev:1") != nullptr && findPanelClient("dev:10") != nullptr && findPanelClient("dev:11") != nullptr);
  writeFileText(file);
  loseRam({});
  heapLeft(0, 1);
  loadPanelDays();
  heapLeft(-1);
  CHECK(!gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA - 1);
  for (const auto &note : soon) note();
  gWrites = 0;
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA && gPanelWaiting.size() == 0);
  CHECK(findPanelClient("dev:30") == nullptr && findPanelClient("dev:1") != nullptr && findPanelClient("dev:15") != nullptr);
  CHECK(sameOutcome(outcomeNow(), kept));
  CHECK(gWrites == 0 && !gPanelDaysDirty);  // the file has the same lines, in another order than the table
  CHECK(gOpenFiles == 0);
}

// The server was off, or without a link, for a day and a half (the second reading). What waited
// at Notehub then arrives together, and pollNotecard() takes the alarm notes before the daily
// reports: the alarm note of a 21st client, made in the last hour, is taken while the table
// still has panels as they were two days ago. None of them gives way to it: their reports wait
// behind it. (Before, the panel heard of longest ago gave way to the alarm note,
// and with the table full of panels that report, its client's days were never kept again.) Only
// a day has a panel give way: one whose client did go quiet gives way to the newcomer's next
// daily report, which says the same of the alarm.
static void testAlarmNoteAheadOfTheReportsThatWait() {
  const std::string::size_type npos = std::string::npos;
  const auto uidOf = [](int c) {
    char uid[16];
    snprintf(uid, sizeof(uid), "dev:%d", c + 1);
    return std::string(uid);
  };
  // Two weeks of 20 clients, each at its second of the day, and of day 14 the reports that
  // came before the server went off: those of dev:6 to dev:20.
  freshServer();
  for (int d = 0; d < 15; ++d) {
    for (int c = d < 14 ? 0 : 5; c < MAX_CLIENT_METADATA; ++c) {
      dailyReport(uidOf(c).c_str(), "Site", kDay0 + (uint32_t)d * kDaySec + (uint32_t)c, 700);
    }
  }
  const std::string twoWeeks = fileText();
  CHECK(linesIn(twoWeeks) == MAX_CLIENT_METADATA);
  CHECK(panelOf("dev:5").strip.newest()->end == kDay0 + 13UL * kDaySec + 4UL);
  CHECK(panelOf("dev:6").strip.newest()->end == kDay0 + 14UL * kDaySec + 5UL);
  // The 21st client's panel is dark. Its alarm note comes 2 days and 10 minutes after the last
  // day that the table holds of dev:1 to dev:5 ...
  const uint32_t alarmAt = kDay0 + 15UL * kDaySec + 600UL;
  const std::function<void()> alarm = [=] { panelNote("dev:21", alarmAt, 26, true); };
  // ... and these are the reports that waited at Notehub meanwhile, in the order they reached
  // it: of day 14 those still to come, and of day 15 those of all 21. The 21st reports an hour
  // after the others, without sun, and on day 15 with its alarm on. (28 notes with the alarm
  // note: the 40 that can wait for a file that is read late hold them all.)
  const auto waited = [](int d, int c) { return d == 15 || c < 5 || c == MAX_CLIENT_METADATA; };
  const auto report = [=](int d, int c) -> std::function<void()> {
    const std::string uid = uidOf(c);
    const bool newcomer = c == MAX_CLIENT_METADATA;
    const uint32_t end = kDay0 + (uint32_t)d * kDaySec + (uint32_t)c + (newcomer ? 3600UL : 0UL);
    if (!newcomer) {
      return [=] { dailyReport(uid.c_str(), "Site", end, 700); };
    }
    return [=] { dailyReport(uid.c_str(), "Site", end, 0, 1440, d == 15 ? ",\"dark\":26" : ""); };
  };
  // The server that was never off took them as they came: the alarm note in its turn. The
  // server that was off takes the alarm note first, and the reports after it.
  Notes asTheyCame, afterTheGap;
  afterTheGap.push_back(alarm);
  for (int d = 14; d < 16; ++d) {
    for (int c = 0; c < MAX_CLIENT_METADATA + 1; ++c) {
      if (!waited(d, c)) {
        continue;
      }
      if (d == 15 && c == MAX_CLIENT_METADATA) {
        asTheyCame.push_back(alarm);
      }
      asTheyCame.push_back(report(d, c));
      afterTheGap.push_back(report(d, c));
    }
  }
  CHECK(afterTheGap.size() == 28 && afterTheGap.size() <= (size_t)panelday::ARRIVALS_MAX);
  const size_t texts = gSms.size();
  const Outcome never = serverAfter(twoWeeks, asTheyCame, false);
  CHECK(gSms.size() == texts + 1 && never.emails == 1);
  CHECK(never.uids.size() == (size_t)MAX_CLIENT_METADATA && findPanelClient("dev:21") == nullptr);
  for (int late = 0; late < 2; ++late) {
    gSerial.clear();
    gLog.clear();
    const size_t before = gSms.size();
    const Outcome off = serverAfter(twoWeeks, afterTheGap, late == 1);
    // All 20 have their two weeks up to day 15, and the newcomer has no place among panels
    // that all report: the same table and the same file as at the server that was never off.
    CHECK(gPanelClientCount == MAX_CLIENT_METADATA && findPanelClient("dev:21") == nullptr);
    for (int c = 0; c < MAX_CLIENT_METADATA; ++c) {
      const panelday::ClientPanel &panel = panelOf(uidOf(c).c_str());
      CHECK(panel.strip.size() == 14);
      CHECK(panel.strip.size() == 14 && panel.strip.newest()->end == kDay0 + 15UL * kDaySec + (uint32_t)c);
      CHECK(panel.strip.size() == 14 && panel.strip.at(0).end == kDay0 + 2UL * kDaySec + (uint32_t)c);
    }
    CHECK(sameOutcome(off, never));
    CHECK(gSerial.find("dropping those of") == npos);
    CHECK(gSerial.find("WARNING: Panel days full (20) - those of dev:21 are not kept\n") != npos);
    CHECK(logHas("Panel days not kept for a client (table full)", "warn"));
    CHECK(!logHas("Panel days dropped for a client (table full)", "warn"));
    CHECK(fileText().find("\"c\":\"dev:21\"") == npos && fileText().find("\"c\":\"dev:1\"") != npos);
    // The alarm's text message and its email went out all the same.
    CHECK(gSms.size() == before + 1 && off.emails == 1);
    CHECK_TEXT(gSms.empty() ? "" : gSms.back(),
               "Site: no sun on the solar panel for 26 h: it read 0.3V at most (battery 12.6V). Check its fuse, breaker "
               "and cable.");
  }

  // At the server that read its file, note by note: the alarm note changes nothing and writes
  // nothing, whatever the age of the panels in the table.
  serverAfter(twoWeeks, {}, false);
  {
    const int writes = gWrites;
    gSerial.clear();
    alarm();
    CHECK(findPanelClient("dev:21") == nullptr && gPanelClientCount == MAX_CLIENT_METADATA);
    CHECK(findPanelClient("dev:1") != nullptr && panelOf("dev:1").strip.size() == 14);
    CHECK(gSerial.find("WARNING: Panel days full (20) - those of dev:21 are not kept\n") != npos);
    CHECK(gSerial.find("dropping those of") == npos);
    CHECK(gWrites == writes && !gPanelDaysDirty);
    CHECK_TEXT(fileText(), twoWeeks);
    CHECK_TEXT(pageJson("dev:21"), "{}");
  }
  // dev:5 did go quiet after day 13. The alarm note, which came first here too, took no place.
  // The newcomer's report of day 14 takes none either: it ends a day and an hour after dev:5's
  // last.
  for (int c = 0; c < MAX_CLIENT_METADATA + 1; ++c) {
    if (c != 4 && waited(14, c)) {
      report(14, c)();
    }
  }
  CHECK(findPanelClient("dev:21") == nullptr && panelOf("dev:5").strip.size() == 14);
  // Its report of day 15 is two days and an hour after: dev:5's panel gives way to it, and the
  // report says the same of the alarm as the note that was not kept.
  gSerial.clear();
  gLog.clear();
  for (int c = 0; c < MAX_CLIENT_METADATA; ++c) {
    if (c != 4) {
      report(15, c)();
    }
  }
  CHECK(findPanelClient("dev:21") == nullptr && findPanelClient("dev:5") != nullptr);
  CHECK(gSerial.find("dropping those of") == npos);
  report(15, MAX_CLIENT_METADATA)();
  CHECK(gPanelClientCount == MAX_CLIENT_METADATA && findPanelClient("dev:5") == nullptr);
  CHECK(gSerial.find("WARNING: Panel days full (20) - dropping those of dev:5\n") != npos);
  CHECK(logHas("Panel days dropped for a client (table full)", "warn"));
  CHECK(panelOf("dev:21").strip.size() == 1 && panelOf("dev:21").darkHours == 26);
  CHECK(panelOf("dev:21").saidAt == kDay0 + 15UL * kDaySec + 3600UL + (uint32_t)MAX_CLIENT_METADATA);
  CHECK(pageJson("dev:21").find("\"pan\":{\"st\":\"noSun\"") != npos);
  CHECK(fileText().find("\"c\":\"dev:5\"") == npos && fileText().find("\"c\":\"dev:21\"") != npos);
  CHECK(linesIn(fileText()) == MAX_CLIENT_METADATA && !gPanelDaysDirty);
  // In a table with room an alarm note of a client without an entry is kept, as before.
  freshServer();
  dailyReport("dev:1", "Site", kDay0, 700);
  panelNote("dev:2", kDay0 + 3UL * kDaySec, 26);
  CHECK(gPanelClientCount == 2 && panelOf("dev:2").darkHours == 26 && panelOf("dev:2").saidAt == kDay0 + 3UL * kDaySec);
  CHECK(fileText().find("\"c\":\"dev:2\"") != npos);
  CHECK(gOpenFiles == 0);
}

// More reports waited for a file that is read late than can (ARRIVALS_MAX, 40): the oldest of
// them gave way, and the table that the rest is taken into lacks reports of its own panels. It
// then shows a panel as not heard of for two days whose client reported on both, and that panel
// would give way to a client beyond the 20. So once any that waited was dropped, no panel gives
// way to a day that ends within two days of what the server had heard by then: not to a day
// that waited, and not to one that arrives after. (Before, dev:1 below lost its two weeks and
// dev:2 its place.)
static void testMoreWaitedThanCan() {
  const std::string::size_type npos = std::string::npos;
  const auto uidOf = [](int c) {
    char uid[16];
    snprintf(uid, sizeof(uid), "dev:%d", c + 1);
    return std::string(uid);
  };
  const auto report = [=](int d, int c, uint32_t late = 0, unsigned sun = 700) -> std::function<void()> {
    const std::string uid = uidOf(c);
    const uint32_t end = kDay0 + (uint32_t)d * kDaySec + (uint32_t)c + (c == MAX_CLIENT_METADATA ? 3600UL : 0UL) + late;
    return [=] { dailyReport(uid.c_str(), "Site", end, sun); };
  };
  // Two weeks of 20 clients, each at its second of the day.
  freshServer();
  for (int d = 0; d < 14; ++d) {
    for (int c = 0; c < MAX_CLIENT_METADATA; ++c) {
      report(d, c)();
    }
  }
  const std::string twoWeeks = fileText();
  CHECK(linesIn(twoWeeks) == MAX_CLIENT_METADATA && gPanelDaysLackUntil == 0);
  // The server is off for three days, and at its start the file does not open. The reports of
  // days 14, 15 and 16 of 21 clients (the 21st an hour after the others) arrive meanwhile: 63,
  // of which the last 40 wait. Day 14 is gone whole, and day 15 of dev:1 and dev:2.
  Notes threeDays;
  for (int d = 14; d < 17; ++d) {
    for (int c = 0; c < MAX_CLIENT_METADATA + 1; ++c) {
      threeDays.push_back(report(d, c));
    }
  }
  CHECK(threeDays.size() == 63);
  writeFileText(twoWeeks);
  loseRam({});
  gOpensToFail = 1;
  loadPanelDays();
  CHECK(!gPanelDaysTaken);
  gSerial.clear();
  gLog.clear();
  for (const auto &note : threeDays) note();
  CHECK(gPanelWaiting.size() == panelday::ARRIVALS_MAX && gPanelWaiting.dropped() == 23);
  CHECK(logHas("Panel days waiting for their file: the oldest dropped (too many)", "warn"));
  CHECK(gPanelDaysLackUntil == 0);
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelWaiting.size() == 0 && gPanelWaiting.dropped() == 0);
  // When the newcomer's day 15 is taken, the table has dev:1 and dev:2 at day 13, two days and
  // an hour before it. Neither gives way: all 20 have their place, with the days that waited.
  CHECK(gPanelClientCount == MAX_CLIENT_METADATA && findPanelClient("dev:21") == nullptr);
  for (int c = 0; c < MAX_CLIENT_METADATA; ++c) {
    const panelday::ClientPanel &panel = panelOf(uidOf(c).c_str());
    CHECK(panel.strip.size() == 14);
    CHECK(panel.strip.size() == 14 && panel.strip.newest()->end == kDay0 + 16UL * kDaySec + (uint32_t)c);
    CHECK(panel.strip.size() == 14 && panel.strip.at(0).end == kDay0 + (c < 2 ? 1UL : 2UL) * kDaySec + (uint32_t)c);
  }
  CHECK(gSerial.find("dropping those of") == npos);
  CHECK(gSerial.find("WARNING: Panel days full (20) - those of dev:21 are not kept\n") != npos);
  CHECK(logHas("Panel days not kept for a client (table full)", "warn"));
  CHECK(!logHas("Panel days dropped for a client (table full)", "warn"));
  CHECK(linesIn(fileText()) == MAX_CLIENT_METADATA && !gPanelDaysDirty);
  CHECK(fileText().find("\"c\":\"dev:21\"") == npos && fileText().find("\"c\":\"dev:1\"") != npos);
  CHECK(fileText().find("\"c\":\"dev:2\"") != npos);
  // The table may lack reports until two days after what the server had heard by then. The
  // newest that waited ended 40 seconds before the server's clock, and a client's clock may be
  // ten minutes ahead of it.
  {
    const uint32_t lackUntil =
        kDay0 + 16UL * kDaySec + (uint32_t)MAX_CLIENT_METADATA + 3600UL + 40UL + 600UL + panelday::FRESH_SEC;
    CHECK(gPanelDaysLackUntil == lackUntil);
    // dev:1 goes quiet from day 17 on. By the rule alone, a report of the newcomer that ends
    // more than two days after dev:1's last takes its place. One that ends by that time does
    // not, to the second, and one that ends after it does.
    for (int d = 17; d < 19; ++d) {
      for (int c = 1; c < MAX_CLIENT_METADATA; ++c) {
        report(d, c)();
      }
    }
    report(17, MAX_CLIENT_METADATA)();
    CHECK(findPanelClient("dev:21") == nullptr && gPanelClientCount == MAX_CLIENT_METADATA);
    CHECK(findPanelClient("dev:1") != nullptr && panelday::givesWayTo(panelOf("dev:1"), lackUntil));
    dailyReport("dev:21", "Site", lackUntil, 700);
    CHECK(findPanelClient("dev:21") == nullptr && findPanelClient("dev:1") != nullptr);
    dailyReport("dev:21", "Site", lackUntil + 1UL, 700);
    CHECK(findPanelClient("dev:21") != nullptr && findPanelClient("dev:1") == nullptr);
    CHECK(gPanelClientCount == MAX_CLIENT_METADATA && gPanelDaysLackUntil == lackUntil);
  }

  // One that was dropped is enough for the table to mislead. Of 41 that wait, the oldest is
  // dev:1's report of day 14, and on day 15 dev:1 reports two hours late, after the newcomer.
  // When the newcomer's day is taken the table has dev:1 at day 13, two days and an hour
  // before: dev:1 keeps its place, and its own day 15 follows.
  for (int waits = 41; waits >= 40; --waits) {
    Notes oneDay;
    for (int c = 0; c < MAX_CLIENT_METADATA; ++c) {
      oneDay.push_back(report(14, c));
    }
    for (int c = 1; c < (waits == 41 ? MAX_CLIENT_METADATA : MAX_CLIENT_METADATA - 1); ++c) {
      oneDay.push_back(report(15, c));
    }
    oneDay.push_back(report(15, MAX_CLIENT_METADATA));
    oneDay.push_back(report(15, 0, 7200UL));
    CHECK(oneDay.size() == (size_t)waits);
    writeFileText(twoWeeks);
    loseRam({});
    gOpensToFail = 1;
    loadPanelDays();
    gSerial.clear();
    for (const auto &note : oneDay) note();
    // With 40 nothing is dropped, the table has dev:1's day 14 when the newcomer's day is
    // taken, and the rule itself keeps dev:1: the same end either way.
    CHECK(gPanelWaiting.size() == panelday::ARRIVALS_MAX && gPanelWaiting.dropped() == (waits == 41 ? 1 : 0));
    gMillis += 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA);
    CHECK((gPanelDaysLackUntil != 0) == (waits == 41));
    CHECK(findPanelClient("dev:21") == nullptr && findPanelClient("dev:1") != nullptr);
    CHECK(gSerial.find("dropping those of") == npos);
    CHECK(gSerial.find("WARNING: Panel days full (20) - those of dev:21 are not kept\n") != npos);
    if (findPanelClient("dev:1") != nullptr) {
      const panelday::ClientPanel &panel = panelOf("dev:1");
      CHECK(panel.strip.size() == 14 && panel.strip.newest()->end == kDay0 + 15UL * kDaySec + 7200UL);
      CHECK(panel.strip.size() == 14 && panel.strip.at(0).end == kDay0 + (waits == 41 ? 1UL : 2UL) * kDaySec);
    }
    CHECK(fileText().find("\"c\":\"dev:21\"") == npos && linesIn(fileText()) == MAX_CLIENT_METADATA);
  }
  // Nor does it help the newcomer's day to be the last that waited: the table is no more whole
  // for that. Here 41 wait, the newcomer's days among them, and dev:1's report of day 14 is the
  // one dropped. dev:1's report of day 15 comes two hours late, after the file is settled.
  {
    Notes oneDay;
    for (int c = 0; c < MAX_CLIENT_METADATA + 1; ++c) {
      oneDay.push_back(report(14, c));
    }
    for (int c = 1; c < MAX_CLIENT_METADATA + 1; ++c) {
      oneDay.push_back(report(15, c));
    }
    CHECK(oneDay.size() == 41);
    writeFileText(twoWeeks);
    loseRam({});
    gOpensToFail = 1;
    loadPanelDays();
    gSerial.clear();
    for (const auto &note : oneDay) note();
    CHECK(gPanelWaiting.size() == panelday::ARRIVALS_MAX && gPanelWaiting.dropped() == 1);
    CHECK(gPanelWaiting.size() == panelday::ARRIVALS_MAX &&
          strcmp(gPanelWaiting.at((uint8_t)(panelday::ARRIVALS_MAX - 1)).uid, "dev:21") == 0);
    gMillis += 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA);
    CHECK(findPanelClient("dev:21") == nullptr && findPanelClient("dev:1") != nullptr);
    CHECK(gSerial.find("dropping those of") == npos);
    report(15, 0, 7200UL)();
    CHECK(findPanelClient("dev:21") == nullptr && findPanelClient("dev:1") != nullptr);
    if (findPanelClient("dev:1") != nullptr) {
      const panelday::ClientPanel &panel = panelOf("dev:1");
      CHECK(panel.strip.size() == 14 && panel.strip.newest()->end == kDay0 + 15UL * kDaySec + 7200UL);
      CHECK(panel.strip.size() == 14 && panel.strip.at(0).end == kDay0 + 1UL * kDaySec);
    }
    CHECK(fileText().find("\"c\":\"dev:21\"") == npos && linesIn(fileText()) == MAX_CLIENT_METADATA);
  }
  // A report that arrives after the file is settled finds the same table. Of 41 that wait, the
  // oldest is dev:1's report of day 14 again (dev:2 has two reports of day 15 among the others:
  // one report twice would be known the second time, and would not wait), and this time
  // the newcomer's report of day 15 comes once the file is settled, before dev:1's own. The
  // table has dev:1 at day 13, two days and an hour before it, and dev:1 keeps its place.
  // The server's clock is not set as the file is settled: the time then goes by the newest
  // that waited.
  const auto waited41 = [&]() {
    Notes oneDay;
    for (int c = 0; c < MAX_CLIENT_METADATA + 1; ++c) {
      oneDay.push_back(report(14, c));
    }
    oneDay.push_back(report(15, 1, 0, 699));
    for (int c = 1; c < MAX_CLIENT_METADATA; ++c) {
      oneDay.push_back(report(15, c));
    }
    CHECK(oneDay.size() == 41);
    writeFileText(twoWeeks);
    loseRam({});
    gOpensToFail = 1;
    loadPanelDays();
    gSerial.clear();
    for (const auto &note : oneDay) note();
    CHECK(gPanelWaiting.size() == panelday::ARRIVALS_MAX && gPanelWaiting.dropped() == 1);
    // The newest of what waits is the last of it, and no other ends with it.
    for (uint8_t i = 0; i + 1 < gPanelWaiting.size(); ++i) {
      CHECK(gPanelWaiting.at(i).day.end < gPanelWaiting.at((uint8_t)(gPanelWaiting.size() - 1)).day.end);
    }
    CHECK(gPanelDaysLackUntil == 0);
  };
  const uint32_t newestWaited = kDay0 + 15UL * kDaySec + (uint32_t)(MAX_CLIENT_METADATA - 1);
  {
    waited41();
    gNow = 0.0;
    gMillis += 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gPanelDaysLackUntil == newestWaited + panelday::FRESH_SEC);
    CHECK(findPanelClient("dev:21") == nullptr && findPanelClient("dev:1") != nullptr);
    CHECK(findPanelClient("dev:1") != nullptr &&
          panelday::givesWayTo(panelOf("dev:1"), kDay0 + 15UL * kDaySec + (uint32_t)MAX_CLIENT_METADATA + 3600UL));
    report(15, MAX_CLIENT_METADATA)();
    CHECK(findPanelClient("dev:21") == nullptr && findPanelClient("dev:1") != nullptr);
    CHECK(gSerial.find("dropping those of") == npos);
    CHECK(gSerial.find("WARNING: Panel days full (20) - those of dev:21 are not kept\n") != npos);
    report(15, 0, 7200UL)();
    if (findPanelClient("dev:1") != nullptr) {
      const panelday::ClientPanel &panel = panelOf("dev:1");
      CHECK(panel.strip.size() == 14 && panel.strip.newest()->end == kDay0 + 15UL * kDaySec + 7200UL);
      CHECK(panel.strip.size() == 14 && panel.strip.at(0).end == kDay0 + 1UL * kDaySec);
    }
    CHECK(fileText().find("\"c\":\"dev:21\"") == npos && linesIn(fileText()) == MAX_CLIENT_METADATA);
    // Two days on the table is whole again: dev:1, quiet from day 16 on, gives way on day 18.
    for (int d = 16; d < 19; ++d) {
      for (int c = 1; c < MAX_CLIENT_METADATA; ++c) {
        report(d, c)();
      }
      report(d, MAX_CLIENT_METADATA)();
      CHECK((findPanelClient("dev:21") != nullptr) == (d == 18));
      CHECK((findPanelClient("dev:1") == nullptr) == (d == 18));
    }
  }
  // With the server's clock set, and half an hour on from the newest that waited (the file read
  // at a later try), the time goes by the clock and the ten minutes that a client's clock may be
  // ahead of it. dev:1 stays quiet here, and a report of the newcomer takes its place only
  // when it ends after that time.
  {
    waited41();
    gNow = (double)newestWaited + 1800.0;
    gMillis += 300000;
    loopPanels();
    const uint32_t lackUntil = newestWaited + 1800UL + 600UL + panelday::FRESH_SEC;
    CHECK(gPanelDaysTaken && gPanelDaysLackUntil == lackUntil);
    for (int d = 16; d < 18; ++d) {
      for (int c = 1; c < MAX_CLIENT_METADATA; ++c) {
        report(d, c)();
      }
    }
    CHECK(findPanelClient("dev:1") != nullptr && panelday::givesWayTo(panelOf("dev:1"), lackUntil - 300UL));
    dailyReport("dev:21", "Site", lackUntil - 300UL, 700);
    CHECK(findPanelClient("dev:21") == nullptr && findPanelClient("dev:1") != nullptr);
    dailyReport("dev:21", "Site", lackUntil, 700);
    CHECK(findPanelClient("dev:21") == nullptr && findPanelClient("dev:1") != nullptr);
    dailyReport("dev:21", "Site", lackUntil + 1UL, 700);
    CHECK(findPanelClient("dev:21") != nullptr && findPanelClient("dev:1") == nullptr);
    CHECK(gSerial.find("WARNING: Panel days full (20) - dropping those of dev:1\n") != npos);
  }
  // The newest of what still waits may be the first of it: a report on time, and after it the
  // late reports of clients that were away. With the server's clock not set the time goes by
  // that first one. (dev:1's report of day 14 is the one dropped once more. dev:19 has two reports
  // of day 15 among them: one report twice would be known the second time, and would not wait.)
  {
    Notes oneDay;
    oneDay.push_back(report(14, 0));
    oneDay.push_back(report(15, MAX_CLIENT_METADATA - 1, 7200UL));
    for (int c = 1; c < MAX_CLIENT_METADATA + 1; ++c) {
      if (c != MAX_CLIENT_METADATA - 1) oneDay.push_back(report(14, c));
    }
    for (int c = 1; c < MAX_CLIENT_METADATA - 1; ++c) {
      oneDay.push_back(report(15, c));
    }
    oneDay.push_back(report(15, MAX_CLIENT_METADATA));
    oneDay.push_back(report(15, MAX_CLIENT_METADATA - 2, 0, 699));
    CHECK(oneDay.size() == 41);
    writeFileText(twoWeeks);
    loseRam({});
    gOpensToFail = 1;
    loadPanelDays();
    for (const auto &note : oneDay) note();
    CHECK(gPanelWaiting.size() == panelday::ARRIVALS_MAX && gPanelWaiting.dropped() == 1);
    const uint32_t firstWaited = kDay0 + 15UL * kDaySec + (uint32_t)(MAX_CLIENT_METADATA - 1) + 7200UL;
    CHECK(gPanelWaiting.size() == panelday::ARRIVALS_MAX && gPanelWaiting.at(0).day.end == firstWaited);
    for (uint8_t i = 1; i < gPanelWaiting.size(); ++i) {
      CHECK(gPanelWaiting.at(i).day.end < firstWaited);
    }
    gNow = 0.0;
    gMillis += 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gPanelDaysLackUntil == firstWaited + panelday::FRESH_SEC);
    CHECK(findPanelClient("dev:21") == nullptr && findPanelClient("dev:1") != nullptr);
  }
  // A server clock that is no time (far ahead here) counts as one that is not set: the time
  // goes by the newest that waited.
  {
    waited41();
    gNow = 5.0e9;
    gMillis += 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gPanelDaysLackUntil == newestWaited + panelday::FRESH_SEC);
    CHECK(findPanelClient("dev:21") == nullptr && findPanelClient("dev:1") != nullptr);
  }
  // With as many as can wait and none dropped, a day that waited is taken by the rule as ever:
  // it is being dropped that counts, not how many wait. dev:1 is quiet from day 14 on, and the
  // newcomer's report of day 16, the last of the 40, comes three days and an hour after dev:1's
  // last: it takes dev:1's place.
  {
    Notes full;
    for (int d = 14; d < 16; ++d) {
      for (int c = 1; c < MAX_CLIENT_METADATA; ++c) {
        full.push_back(report(d, c));
      }
    }
    full.push_back(report(16, 1));
    full.push_back(report(16, MAX_CLIENT_METADATA));
    CHECK(full.size() == (size_t)panelday::ARRIVALS_MAX);
    writeFileText(twoWeeks);
    loseRam({});
    gOpensToFail = 1;
    loadPanelDays();
    gSerial.clear();
    gLog.clear();
    for (const auto &note : full) note();
    CHECK(gPanelWaiting.size() == panelday::ARRIVALS_MAX && gPanelWaiting.dropped() == 0);
    CHECK(!logHas("Panel days waiting for their file: the oldest dropped (too many)", "warn"));
    gMillis += 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gPanelWaiting.size() == 0 && gPanelClientCount == MAX_CLIENT_METADATA);
    CHECK(gPanelDaysLackUntil == 0);
    CHECK(findPanelClient("dev:21") != nullptr && findPanelClient("dev:1") == nullptr);
    CHECK(gSerial.find("WARNING: Panel days full (20) - dropping those of dev:1\n") != npos);
    CHECK(gSerial.find("are not kept") == npos);
    if (findPanelClient("dev:21") != nullptr) {
      const panelday::ClientPanel &panel = panelOf("dev:21");
      CHECK(panel.strip.size() == 1);
      CHECK(panel.strip.size() == 1 &&
            panel.strip.newest()->end == kDay0 + 16UL * kDaySec + (uint32_t)MAX_CLIENT_METADATA + 3600UL);
    }
    CHECK(panelOf("dev:2").strip.size() == 14 && panelOf("dev:2").strip.newest()->end == kDay0 + 16UL * kDaySec + 1UL);
    CHECK(fileText().find("\"c\":\"dev:21\"") != npos && fileText().find("\"c\":\"dev:1\"") == npos);
    CHECK(linesIn(fileText()) == MAX_CLIENT_METADATA && !gPanelDaysDirty);
  }
  // (That a day which waited takes the place of a panel that went quiet with fewer waiting is
  // in testSameAgeGivesWayById(): the file read late, and dev:30's day.)
  CHECK(gOpenFiles == 0);
}

// What removePanelClient() itself answers while the file is still to be read: whether the
// server holds anything of the client's panel that the removal takes away, in the table or
// among what waits. Whether the file has a line of the client is not known then, so the removal
// waits whatever the answer; one that waits already is not put there a second time.
// (removeClientData() also answers for the client's metadata, which every client has that a
// handler heard of, so the cases of testFileNotReadYet() do not show this answer alone.)
static void testRemovalAnswer() {
  freshServer();
  dailyReport("dev:1", "North", kDay0, 700);
  const std::string file = fileText();
  PlainJsonDocument day;
  deserializeJson(day, "{\"seen\":1440,\"sun\":700,\"vMax\":19.2,\"wMax\":54.9}");
  writeFileText(file);
  loseRam({});
  gWrites = 0;
  gOpensToFail = 1;
  loadPanelDays();
  CHECK(!gPanelDaysTaken && gPanelClientCount == 0);
  // Nothing of it: no. Its removal waits, once.
  CHECK(!removePanelClient("dev:7"));
  CHECK(gPanelClientCount == 0 && gPanelWaiting.size() == 1 && gPanelWaiting.at(0).kind == panelday::ARRIVAL_GONE);
  CHECK(!removePanelClient("dev:7"));
  CHECK(gPanelWaiting.size() == 1);
  // A day of it arrives after that: yes, and then no.
  notePanelDay("dev:7", day.as<JsonObjectConst>(), kDay0 + kDaySec, kDirectReport, kOwnTime);
  CHECK(gPanelWaiting.size() == 2);
  CHECK(removePanelClient("dev:7"));
  CHECK(gPanelWaiting.size() == 3 && gPanelWaiting.at(2).kind == panelday::ARRIVAL_GONE);
  CHECK(!removePanelClient("dev:7"));
  CHECK(gPanelWaiting.size() == 3);
  // Something waits of a client of which no removal waits: yes, and then no.
  notePanelDay("dev:8", day.as<JsonObjectConst>(), kDay0 + kDaySec, kDirectReport, kOwnTime);
  CHECK(gPanelWaiting.size() == 4 && findPanelClient("dev:8") == nullptr);
  CHECK(removePanelClient("dev:8"));
  CHECK(gPanelWaiting.size() == 5 && findPanelClient("dev:8") == nullptr);
  CHECK(!removePanelClient("dev:8"));
  CHECK(gPanelWaiting.size() == 5);
  // An id that is no client's, or none: no, and no removal waits for it.
  CHECK(!removePanelClient("860000000000009") && !removePanelClient(""));
  CHECK(gPanelWaiting.size() == 5 && gPanelClientCount == 0 && gWrites == 0 && !gPanelDaysDirty);
  // The file is read: its line is there, and nothing of the two clients is.
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelClientCount == 1 && findPanelClient("dev:1") != nullptr);
  CHECK(findPanelClient("dev:7") == nullptr && findPanelClient("dev:8") == nullptr && gPanelWaiting.size() == 0);
  CHECK_TEXT(fileText(), file);
  // With the file read: yes for a client with days, no for one without an entry.
  CHECK(!removePanelClient("dev:7"));
  CHECK(removePanelClient("dev:1"));
  CHECK(!removePanelClient("dev:1"));
  CHECK(gPanelClientCount == 0);

  // The client's line was read by a try that then stopped: yes for the panel the table has, and
  // then no. The panel stays as it is until the file is settled.
  writeFileText(file + file.substr(0, 10));  // the line, and the start of one more
  loseRam({});
  gWrites = 0;
  gReadsToFail = 1;
  gReadFailAfter = (long)file.size();
  loadPanelDays();
  CHECK(!gPanelDaysTaken && gPanelClientCount == 1 && panelOf("dev:1").strip.size() == 1);
  CHECK(removePanelClient("dev:1"));
  CHECK(gPanelClientCount == 1 && panelOf("dev:1").strip.size() == 1 && gPanelWaiting.size() == 1);
  CHECK(!removePanelClient("dev:1"));
  CHECK(gPanelWaiting.size() == 1);
  // A day of it arrives, and it is removed once more: yes again, for the day.
  notePanelDay("dev:1", day.as<JsonObjectConst>(), kDay0 + kDaySec, kDirectReport, kOwnTime);
  CHECK(removePanelClient("dev:1") && gPanelWaiting.size() == 3);
  CHECK(!removePanelClient("dev:1") && gPanelWaiting.size() == 3);
  writeFileText(file);
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelClientCount == 0 && gPanelWaiting.size() == 0);
  CHECK(gWrites == 1 && !gPanelDaysDirty);
  CHECK_TEXT(fileText(), "");
  CHECK(gOpenFiles == 0);
}

// A panel's alarm note without the panel's voltage ("av": the poll whose readings the note gives
// did not read it; the review's fifth round). The text goes without it, and so does that of a note whose
// "av" is no number. Before, the server put 0.0 V in its place.
static void testAlarmWithoutPanelVoltage() {
  const char *const kShort = "Silas: sun on the solar panel again after 38 h (battery 13.4V).";
  const char *const avs[] = {"", ",\"av\":null", ",\"av\":\"18.4\"", ",\"av\":true"};
  for (const char *av : avs) {
    freshServer();
    gNow = 1796389290.0;
    char note[320];
    snprintf(note, sizeof(note),
             "{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796389200,\"alert\":\"panel_ok\","
             "\"h\":38,\"bv\":13.41%s,\"ic\":1.8,\"se\":true}",
             av);
    alarmNote(note, 1796389260.0);
    CHECK(gSms.size() == 1 && gEmails.size() == 1);
    CHECK_TEXT(gSms.empty() ? "" : gSms[0], kShort);
    CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].message, kShort);
    CHECK(panelOf(kSilas).darkHours == 0 && panelOf(kSilas).saidAt == 1796389200UL);
    CHECK(logHas("Solar panel of dev:860000000000001: sun again after 38 h", "info"));
  }
  // A panel voltage of 0.0 is one that was read.
  freshServer();
  gNow = 1796389290.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796389200,\"alert\":\"panel_ok\","
            "\"h\":38,\"bv\":13.41,\"av\":0,\"ic\":1.8,\"se\":true}",
            1796389260.0);
  CHECK(gSms.size() == 1);
  CHECK_TEXT(gSms.empty() ? "" : gSms[0], "Silas: sun on the solar panel again after 38 h (panel 0.0V, battery 13.4V).");
  // No sun, and no poll of the day read a panel voltage, only the charge current: the note has
  // no highest ("avMax") and no "av". As the client writes it (the client harness has this
  // note). The text names no voltage, nor what one would tell of the panel's input (the
  // review's 21st round): 0 V there read as an input with nothing behind it.
  freshServer();
  gNow = 1796371290.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\","
            "\"h\":26,\"bv\":12.6,\"ic\":0,\"se\":true}",
            1796371260.0);
  CHECK(gSms.size() == 1 && gEmails.size() == 1);
  CHECK_TEXT(gSms.empty() ? "" : gSms[0],
             "Silas: no sun on the solar panel for 26 h (battery 12.6V). Its voltage was not read, only its charge "
             "current.");
  CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].message, gSms.empty() ? "?" : gSms[0]);
  CHECK(panelOf(kSilas).darkHours == 26 && panelOf(kSilas).saidAt == 1796371200UL);
  CHECK(logHas("Solar panel of dev:860000000000001: no steady sun for 26 h (its voltage was not read)", "warn"));
  CHECK(gSerial.find("V at most") == std::string::npos);
  CHECK_TEXT(fileText(),
             "{\"c\":\"dev:860000000000001\",\"pd\":[2,0,26,1796371200,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]}\n");
  // A highest of 0.0 is a voltage that a poll read: an input with nothing behind it.
  freshServer();
  gNow = 1796371290.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\","
            "\"h\":26,\"avMax\":0,\"bv\":12.6,\"av\":0,\"ic\":0,\"se\":true}",
            1796371260.0);
  CHECK(gSms.size() == 1);
  CHECK_TEXT(gSms.empty() ? "" : gSms[0],
             "Silas: no sun on the solar panel for 26 h: it read 0.0V at most (battery 12.6V). Check its fuse, "
             "breaker and cable.");
  CHECK(logHas("Solar panel of dev:860000000000001: no steady sun for 26 h (it read 0.0 V at most)", "warn"));
  // A highest that is no voltage leaves the note unread, as before.
  freshServer();
  gNow = 1796371290.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\","
            "\"h\":26,\"avMax\":\"0\",\"bv\":12.6,\"ic\":0,\"se\":true}",
            1796371260.0);
  CHECK(gSerial.find("Solar panel alarm from dev:860000000000001 is not in a layout this server reads") !=
        std::string::npos);
  CHECK(panelOf(kSilas).darkHours == 0);
}

// An alarm note that says something older than what the server holds is kept nowhere, and so
// nothing is written for it: not when it is taken as it comes, and not when it waited for the
// file. (A write of the file is five erases of the folder's two blocks.)
static void testOldAlarmWritesNothing() {
  freshServer();
  panelNote("dev:1", kDay0 + 5000UL, 26);
  const std::string file = fileText();
  CHECK(linesIn(file) == 1 && panelOf("dev:1").darkHours == 26 && panelOf("dev:1").saidAt == kDay0 + 5000UL);
  const int writes = gWrites;
  panelNote("dev:1", kDay0 + 4000UL, 0);  // the sun is back, said before that
  CHECK(gWrites == writes && !gPanelDaysDirty);
  CHECK(panelOf("dev:1").darkHours == 26 && panelOf("dev:1").saidAt == kDay0 + 5000UL);
  CHECK_TEXT(fileText(), file);
  // It waited for the file.
  writeFileText(file);
  loseRam({});
  gWrites = 0;
  gOpensToFail = 1;
  loadPanelDays();
  CHECK(!gPanelDaysTaken && gPanelClientCount == 0);
  panelNote("dev:1", kDay0 + 4000UL, 0);
  CHECK(gPanelWaiting.size() == 1 && gWrites == 0);
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelWaiting.size() == 0);
  CHECK(gSerial.find("Panel days, alarms and removals that waited for the file, now taken: 1\n") != std::string::npos);
  CHECK(!gPanelDaysDirty && gWrites == 0);
  CHECK(panelOf("dev:1").darkHours == 26 && panelOf("dev:1").saidAt == kDay0 + 5000UL);
  CHECK_TEXT(fileText(), file);
  CHECK(gOpenFiles == 0);
}

// notePanelDay() for an id that is none, or longer than a client's. (handleDaily() lets neither
// through, so this is the function's own answer.) Nothing of the day is kept, nothing waits,
// and nothing is written.
static void testDayOfNoClient() {
  PlainJsonDocument day;
  deserializeJson(day, "{\"seen\":1440,\"sun\":700,\"vMax\":19.2,\"wMax\":54.9}");
  const std::string longId = "dev:" + std::string(60, '8');
  freshServer();
  notePanelDay("dev:1", day.as<JsonObjectConst>(), kDay0, kDirectReport, kOwnTime);
  CHECK(gPanelClientCount == 1 && panelOf("dev:1").strip.size() == 1);
  const int writes = gWrites;
  const std::string file = fileText();
  notePanelDay(longId.c_str(), day.as<JsonObjectConst>(), kDay0 + kDaySec, kDirectReport, kOwnTime);
  CHECK(gWrites == writes && gPanelClientCount == 1 && panelOf("dev:1").strip.size() == 1);
  notePanelDay("", day.as<JsonObjectConst>(), kDay0 + kDaySec, kDirectReport, kOwnTime);
  CHECK(gWrites == writes && gPanelClientCount == 1 && panelOf("dev:1").strip.size() == 1);
  CHECK(gEmails.empty());
  CHECK_TEXT(fileText(), file);
  // While the file is still to be read.
  writeFileText(file);
  loseRam({});
  gOpensToFail = 1;
  loadPanelDays();
  CHECK(!gPanelDaysTaken);
  notePanelDay("dev:1", day.as<JsonObjectConst>(), kDay0 + kDaySec, kDirectReport, kOwnTime);
  CHECK(gPanelWaiting.size() == 1);
  notePanelDay(longId.c_str(), day.as<JsonObjectConst>(), kDay0 + 2 * kDaySec, kDirectReport, kOwnTime);
  CHECK(gPanelWaiting.size() == 1);
  notePanelDay("", day.as<JsonObjectConst>(), kDay0 + 2 * kDaySec, kDirectReport, kOwnTime);
  CHECK(gPanelWaiting.size() == 1);
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelClientCount == 1 && panelOf("dev:1").strip.size() == 2);
  CHECK(gOpenFiles == 0);
}

// A client is removed while the file is still to be read and the table is full (a read that
// stopped after 20 lines of a longer file). The removal takes no room in the table: it waits
// with what arrived, and once the file is read nothing of the client is there. So with the
// client whose line was not read yet: before the sixth round nothing could stand for its
// removal in a full table, and its line came back.
static void testRemovalFromFullTableNotReadYet() {
  std::string many;
  std::string::size_type twenty = 0;
  for (int c = 1; c <= MAX_CLIENT_METADATA + 1; ++c) {
    char line[96];
    snprintf(line, sizeof(line), "{\"c\":\"dev:%d\",\"pd\":[1,0,0,%lu,0,0]}\n",
             c, (unsigned long)kDay0 + 1000UL + (unsigned long)c);
    many += line;
    if (c == MAX_CLIENT_METADATA) twenty = many.size();
  }
  PlainJsonDocument day;
  deserializeJson(day, "{\"seen\":1440,\"sun\":700,\"vMax\":19.2,\"wMax\":54.9}");
  // The day of a client that is new comes twice here: three days after the file's panels were
  // heard of, when the stalest of them gives way to it, and two and a half hours after them,
  // when nothing of it is kept.
  for (int soon = 0; soon < 2; ++soon) {
    const uint32_t dayEnd = soon != 0 ? kDay0 + 9000UL : kDay0 + 3UL * kDaySec;
    const Notes notes = {
        [&day, dayEnd] { notePanelDay("dev:30", day.as<JsonObjectConst>(), dayEnd, kDirectReport, kOwnTime); },
        [] { removePanelClient("dev:30"); savePanelDaysIfDirty(true); },
        [] { removePanelClient("dev:30"); savePanelDaysIfDirty(true); },
        [] { removePanelClient("dev:21"); savePanelDaysIfDirty(true); },
    };
    // The server that reads the file whole at its start and hears the same. The 21st line has
    // dev:1's panel give way; the day of dev:30 that of dev:2, unless it is not kept; then dev:30
    // and dev:21 are removed.
    const size_t left = (size_t)MAX_CLIENT_METADATA - (soon != 0 ? 1U : 2U);
    const Outcome first = serverAfter(many, notes, false);
    CHECK(first.uids.size() == left);
    CHECK(findPanelClient("dev:30") == nullptr && findPanelClient("dev:21") == nullptr && findPanelClient("dev:1") == nullptr);
    CHECK((findPanelClient("dev:2") != nullptr) == (soon != 0));

    writeFileText(many);
    loseRam({});
    gWrites = 0;
    gReadsToFail = 1;
    gReadFailAfter = (long)twenty;
    loadPanelDays();
    CHECK(!gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA && findPanelClient("dev:21") == nullptr);
    notePanelDay("dev:30", day.as<JsonObjectConst>(), dayEnd, kDirectReport, kOwnTime);
    CHECK(gPanelWaiting.size() == 1 && findPanelClient("dev:30") == nullptr);
    CHECK(removePanelClient("dev:30"));
    CHECK(gPanelWaiting.size() == 2 && gPanelClientCount == MAX_CLIENT_METADATA && findPanelClient("dev:30") == nullptr);
    CHECK(!removePanelClient("dev:30"));
    CHECK(gPanelWaiting.size() == 2 && gPanelClientCount == MAX_CLIENT_METADATA && gWrites == 0);
    // The client of the line that is not read yet: the server knows nothing of it, and its
    // removal waits.
    CHECK(!removePanelClient("dev:21"));
    CHECK(gPanelWaiting.size() == 3 && gPanelClientCount == MAX_CLIENT_METADATA);
    // The file is read: nothing of either client is there, and the table and the file are those
    // of the server that read the file at its start.
    gMillis += 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gPanelWaiting.size() == 0);
    CHECK(findPanelClient("dev:30") == nullptr && findPanelClient("dev:21") == nullptr);
    CHECK(fileText().find("\"c\":\"dev:30\"") == std::string::npos && fileText().find("\"c\":\"dev:21\"") == std::string::npos);
    CHECK(gWrites == 1 && !gPanelDaysDirty);
    CHECK(sameOutcome(outcomeNow(), first));
    CHECK((findPanelClient("dev:2") != nullptr) == (soon != 0) && findPanelClient("dev:1") == nullptr);
    CHECK(gOpenFiles == 0);
    restartServer({});
    CHECK(findPanelClient("dev:30") == nullptr && findPanelClient("dev:21") == nullptr);
    CHECK(gPanelClientCount == left);
  }
}

// The panel's newest day is old while the client's last word of its alarm is recent (the review's
// fourteenth round): its daily reports stopped bringing the panel's day three weeks ago, and an
// alarm note came since, then the sun's return. The day's status and figures are not given as the
// panel's present ones: the daily email has no line of that day, and the page gets the day's end
// ("day") beside the time of the last word ("at"), so that its badge shows the day as old
// (tests/host/panel_badge). The alarm itself is told while it is on.
static void testOldDayAfterAlarmNotes() {
  freshServer();
  dailyReport(kSilas, "Silas", kDay0, 700);
  dailyReport(kSilas, "Silas", kDay0 + kDaySec, 12);  // a day without sun
  const uint32_t last = kDay0 + kDaySec;
  const char *const kDayLine =
      "{\"panels\":[{\"client\":\"dev:860000000000001\",\"text\":\"only 12 min of sun on the solar panel in the last "
      "day (it read 19.2 V at most)\"}]}";
  // The email tells of that day for two days after it, and not after that.
  CHECK_TEXT(emailLines((double)last + 48.0 * 3600.0), kDayLine);
  CHECK_TEXT(emailLines((double)last + 48.0 * 3600.0 + 1.0), "null");
  CHECK_TEXT(pageJson(kSilas),
             "{\"pan\":{\"st\":\"darkDay\",\"at\":1796457600,\"day\":1796457600,\"sun\":12,\"v\":19.2,\"w\":54.9}}");
  // Three weeks later, the alarm: it is told, and the page gets the day's end with its figures.
  const uint32_t T = last + 21UL * kDaySec;
  panelAlarm(true, T, 26, T + 90.0);
  CHECK_TEXT(emailLines(T + 3600.0),
             "{\"panels\":[{\"client\":\"dev:860000000000001\",\"text\":\"no steady sun on the solar panel for 26 h\"}]}");
  CHECK_TEXT(pageJson(kSilas), "{\"pan\":{\"st\":\"noSun\",\"at\":1798272000,\"h\":26,\"day\":1796457600,\"sun\":12,"
                               "\"v\":19.2,\"w\":54.9}}");
  // The sun's return: what is left is the old day's, which the email does not tell of as the
  // last day, however recent the return.
  panelAlarm(false, T + 3600, 27, T + 3690.0);
  CHECK(panelOf(kSilas).darkHours == 0 && panelOf(kSilas).saidAt == T + 3600);
  CHECK_TEXT(emailLines(T + 7200.0), "null");
  CHECK_TEXT(emailLines(0.0), kDayLine);  // a server without a clock leaves no one out
  CHECK_TEXT(pageJson(kSilas),
             "{\"pan\":{\"st\":\"darkDay\",\"at\":1798275600,\"day\":1796457600,\"sun\":12,\"v\":19.2,\"w\":54.9}}");
  // A new day is the panel's present again.
  dailyReport(kSilas, "Silas", T + 7200, 12);
  CHECK_TEXT(emailLines(T + 7200.0 + 60.0), kDayLine);
  CHECK_TEXT(pageJson(kSilas),
             "{\"pan\":{\"st\":\"darkDay\",\"at\":1798279200,\"day\":1798279200,\"sun\":12,\"v\":19.2,\"w\":54.9}}");
  // And a dropping out is not told from an old day either: days that drop out, then only the
  // alarm's notes for two days and more.
  freshServer();
  for (int d = 0; d < 5; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  dailyReport(kSilas, "Silas", kDay0 + 5UL * kDaySec, 250);
  dailyReport(kSilas, "Silas", kDay0 + 6UL * kDaySec, 250);
  const uint32_t dropDay = kDay0 + 6UL * kDaySec;
  CHECK(panelOf(kSilas).status() == panelday::STATUS_DROPPING);
  CHECK(emailLines((double)dropDay + 3600.0).find("the solar panel drops out") != std::string::npos);
  panelAlarm(true, dropDay + 47UL * 3600UL, 26, dropDay + 47.0 * 3600.0 + 90.0);
  panelAlarm(false, dropDay + 48UL * 3600UL, 27, dropDay + 48.0 * 3600.0 + 90.0);
  CHECK(emailLines((double)dropDay + 48.0 * 3600.0).find("the solar panel drops out") != std::string::npos);
  CHECK_TEXT(emailLines((double)dropDay + 48.0 * 3600.0 + 1.0), "null");
}

// ---------------------------------------------------------------------------------------------
// What the profiles say (the second panel pull request): the label from the settings, the
// verdicts' owed emails and their turn, the shaded hours on the server's clock, and the file's
// lines with profiles
// ---------------------------------------------------------------------------------------------
// The profiles of the header's suite (tests/host/panel_day): a clear day's hill, and the same hill
// with a dip from 11:00 to 12:00 UTC.
static const char *const kHillProf = "................0123456789876543210.............";
static const char *const kNotchProf = "................0123452289876543210.............";
// Settings with a panel's label of 70 W: two panels of 35 W.
static const char *const kLabel70 = "{\"site\":\"North\",\"solarPanel\":{\"model\":\"SP-35\",\"watts\":35,\"count\":2}}";

// The settings that the server holds of a client (its config snapshot), in the place `at`. The
// snapshot has no site, so that the panel's emails name the client.
static void setSettings(uint8_t at, const char *uid, const char *payload) {
  ClientConfigSnapshot &config = gClientConfigs[at];
  memset(&config, 0, sizeof(config));
  snprintf(config.uid, sizeof(config.uid), "%s", uid);
  snprintf(config.payload, sizeof(config.payload), "%s", payload);
  if (gClientConfigCount <= at) gClientConfigCount = (uint8_t)(at + 1);
}

// The daily report of day `d` after kDay0, with a profile: its half hours `prof`, its best half
// hour `pk` (W) and its energy `wh` (Wh).
static void profileReport(const char *uid, int d, const char *prof, const char *pk, unsigned wh, unsigned sunMin = 829) {
  char more[128];
  snprintf(more, sizeof(more), ",\"pk\":%s,\"wh\":%u,\"prof\":\"%s\"", pk, wh, prof);
  dailyReport(uid, "", kDay0 + (uint32_t)d * kDaySec, sunMin, 1440, more);
}

// The kind of a panel alert email by its words: drop, weak, small, shade, and of the battery big
// (too big for the panel), margin (a panel that barely keeps up) and backup (few days of it), with
// their figures or without them.
static const char *alertKindOf(const std::string &m) {
  const auto has = [&m](const char *words) { return m.find(words) != std::string::npos; };
  if (has("is dropping out")) return "drop";
  if (has("looks weak")) return "weak";
  if (has("looks too small")) return "small";
  if (has("looks shaded")) return "shade";
  if (has("too big for the solar panel")) return "big";
  if (has("covered only") || has("barely keeps up")) return "margin";
  if (has("lasts only") || has("holds few days")) return "backup";
  return "other";
}
// The panel alert emails tried since the Notecard's record held `from` notes, as "<who> <kind>":
// whom the email names, and its kind (alertKindOf()). One that the Notecard refused counts once
// (it is asked for twice in a row).
static std::string alertsTriedSince(size_t from) {
  std::string tried;
  for (size_t i = from; i < gEmailTries.size(); ++i) {
    if (i > from && gEmailTries[i] == gEmailTries[i - 1]) continue;
    const std::string &m = gEmailTries[i];
    tried += (tried.empty() ? "" : ", ") + m.substr(0, m.find(": ")) + " " + alertKindOf(m);
  }
  return tried;
}
// The panel alert emails sent, in the same words.
static std::string alertsSent() {
  std::string sent;
  for (const Email &email : gEmails) {
    const std::string &m = email.message;
    sent += (sent.empty() ? "" : ", ") + m.substr(0, m.find(": ")) + " " + alertKindOf(m);
  }
  return sent;
}
// What the file of panel days holds of a client's owed emails (OWED_...): 0xFF without its line.
static uint8_t fileOwed(const char *uid) {
  const std::string text = fileText();
  size_t at = 0;
  while (at < text.size()) {
    const size_t end = text.find('\n', at);
    const std::string line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
    char id[panelday::CLIENT_ID_MAX + 1];
    panelday::ClientPanel panel;
    if (panelday::readClientLine(line.c_str(), id, sizeof(id), &panel) && strcmp(id, uid) == 0) return panel.owed;
    if (end == std::string::npos) break;
    at = end + 1;
  }
  return 0xFF;
}
static size_t countOf(const std::string &text, const char *needle) {
  size_t n = 0;
  for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) ++n;
  return n;
}

// (a) A client owes emails of two kinds, and the first of them cannot be sent, again and again:
// the heap has no block for its long text (the weak panel's email, of about 400 characters),
// while the other (the shade's, of about 260) can be sent. The other goes out on the next passes,
// by the second pass after the report that made it owed. The first stays owed, in the file too,
// is tried once in each pass (a report makes it due at once, for the pass after it), and goes out
// once there is memory for it. That is what is promised, whatever the order in which a client's
// emails are tried; the second half of the case follows this sketch's order.
static void owedWeakAndShade() {
  freshServer();
  setSettings(0, "dev:1", kLabel70);
  heapRefusesSizes(330, 4000);  // a document's block of slots, 4096 bytes here, is not refused
  gMillis = 1000000;
  for (int d = 0; d < 4; ++d) profileReport("dev:1", d, kNotchProf, "18.1", 100);
  CHECK(panelOf("dev:1").verdicts == (panelday::VERDICT_WEAK | panelday::VERDICT_SHADE));
}
static void testOwedEmailRefusedAgainAndAgain() {
  owedWeakAndShade();
  // The pass after the report of day 2, which made the weak panel's email owed; the report of day 3
  // comes in the pause after that refusal, and no pass follows it.
  CHECK(countOf(gSerial, "ERROR: out of memory for an email alert - not sent") == 1);
  for (int pass = 0; pass < 2; ++pass) {
    gMillis += 300000;  // 5 minutes after the try before, whose refusal holds the passes back that long
    retryOwedPanelAlerts();
  }
  CHECK_TEXT(alertsSent(), "dev:1 shade");
  CHECK(panelOf("dev:1").owed == panelday::OWED_WEAK && fileOwed("dev:1") == panelday::OWED_WEAK);
  CHECK(countOf(gSerial, "out of memory for an email alert") == 3);  // and once in each of the two passes
  // Again and again: one try in each pass, and nothing more is sent.
  for (int pass = 0; pass < 3; ++pass) {
    gMillis += 300000;
    gSerial.clear();
    retryOwedPanelAlerts();
    CHECK(countOf(gSerial, "out of memory for an email alert") == 1 && gEmails.size() == 1);
  }
  // A report meanwhile: the pass after it tries it as well, and sends nothing else.
  gMillis += 300000;
  gSerial.clear();
  profileReport("dev:1", 4, kNotchProf, "18.1", 100);
  CHECK(countOf(gSerial, "out of memory for an email alert") == 1 && gEmails.size() == 1);
  // Memory again: the next pass sends it.
  heapRefusesSizes(0, 0);
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK_TEXT(alertsSent(), "dev:1 shade, dev:1 weak");
  CHECK(panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0);
  CHECK(!gEmails.empty() && gEmails.back().message.find("looks weak: its best half hour in 5 days gave 18.1 W, under "
                                                       "half its rated 70 W") != std::string::npos);
  CHECK(gLiveJ == 0);

  // In this sketch's order: the pass after the report of day 2 is refused at the weak panel's
  // email, as every pass stops at a refused email, and moves the turn past it. The next pass, 5
  // minutes later, begins with the shade's email, owed since the report of day 3, sends it, and is
  // refused at the weak panel's again, at its end, which leaves the turn where it was.
  owedWeakAndShade();
  CHECK(gEmails.empty());  // the pass after day 2's report stopped at the weak panel's email
  CHECK(panelOf("dev:1").owed == (panelday::OWED_WEAK | panelday::OWED_SHADE));
  CHECK(fileOwed("dev:1") == (panelday::OWED_WEAK | panelday::OWED_SHADE));
  CHECK(countOf(gSerial, "out of memory for an email alert") == 1);
  CHECK(turnAt(0, 2));
  gMillis += 299999;
  retryOwedPanelAlerts();  // the pause after the refusal
  CHECK(gEmails.empty() && countOf(gSerial, "out of memory for an email alert") == 1);
  gMillis += 1;
  gSerial.clear();
  retryOwedPanelAlerts();  // the shade's email, then the weak panel's again at the end
  CHECK_TEXT(alertsSent(), "dev:1 shade");
  CHECK(countOf(gSerial, "out of memory for an email alert") == 1);
  CHECK(turnAt(0, 2));
  heapRefusesSizes(0, 0);
}

// (b) 340's turns with several clients that owe several emails each. The Notecard refuses every
// panel email: dev:1 owes three (dropping out, weak, shaded), dev:2 and dev:3 one each (dropping
// out). Each pass is refused at its first email, no pass follows for 5 minutes, also for the
// emails of other clients that are due, and the turn goes past the refused email: the passes take
// the five emails in turn, from where the pass after dev:1's report of day 2 left the turn (past
// its weak email, refused there), and each is tried within five passes, as many as there are
// emails owed. (With a turn that went on to the client after the refused one, each of dev:1's
// passes would begin with its first email: here its weak and shaded emails would not be tried in
// these six passes, behind its dropping-out email, refused each time.) Then the Notecard refuses
// dev:1's dropping-out email only: the next pass sends the emails from the turn on and is refused
// at it, at the end of its round, and the pass after it sends dev:1's two others.
static void testOwedEmailsTakeTurns() {
  freshServer();
  setSettings(0, "dev:1", kLabel70);
  gCardRefusing = "the solar panel";  // in every panel email
  gMillis = 1000000;
  for (int d = 0; d < 7; ++d) profileReport("dev:1", d, kNotchProf, "18.1", 100);
  dailyReport("dev:1", "", kDay0 + 7UL * kDaySec, 266);
  dailyReport("dev:1", "", kDay0 + 8UL * kDaySec, 250);
  dropBegins("dev:2", "");
  dropBegins("dev:3", "");
  CHECK(panelOf("dev:1").owed == (panelday::OWED_DROP | panelday::OWED_WEAK | panelday::OWED_SHADE));
  CHECK(panelOf("dev:2").owed == panelday::OWED_DROP && panelOf("dev:3").owed == panelday::OWED_DROP);
  CHECK(gEmails.empty() && turnAt(0, 2));  // the pass after day 2's report tried dev:1's weak email
  const char *const kTurns[] = {"dev:1 shade", "dev:2 drop", "dev:3 drop", "dev:1 drop", "dev:1 weak", "dev:1 shade"};
  std::vector<std::string> triedBy;  // what each pass tried
  for (int pass = 0; pass < 6; ++pass) {
    gMillis += 300000;
    const size_t from = gEmailTries.size();
    retryOwedPanelAlerts();
    triedBy.push_back(alertsTriedSince(from));
    CHECK_TEXT(triedBy.back(), kTurns[pass]);
    // The pause: a pass a minute later tries nothing, though the other emails are due.
    const size_t before = gEmailTries.size();
    gMillis += 60000;
    retryOwedPanelAlerts();
    gMillis -= 60000;
    CHECK(gEmailTries.size() == before);
  }
  for (const char *alert : {"dev:1 drop", "dev:1 weak", "dev:1 shade", "dev:2 drop", "dev:3 drop"}) {
    int first = 0;
    for (int pass = 0; pass < 5 && first == 0; ++pass) {
      if (triedBy[pass] == alert) first = pass + 1;
    }
    CHECK(first >= 1 && first <= 5);
    if (first == 0) printf("  %s not tried in the first five passes\n", alert);
  }
  CHECK(gEmails.empty() && turnAt(0, 4));
  // Only dev:1's dropping-out email is refused now: the next pass goes on from the turn, past
  // dev:1's shaded email, and is refused at dev:1's dropping-out email, at the end of its round.
  gCardRefusing = "dev:1: the solar panel is dropping out";
  gMillis += 300000;
  size_t from = gEmailTries.size();
  retryOwedPanelAlerts();
  CHECK_TEXT(alertsTriedSince(from), "dev:2 drop, dev:3 drop, dev:1 drop");
  CHECK(panelOf("dev:2").owed == 0 && panelOf("dev:3").owed == 0 && fileOwed("dev:2") == 0 && turnAt(0, 1));
  // That pass sent emails and was refused: it holds the passes back as well. The next begins after
  // the refused email: dev:1's two others, and the refused one again at its end.
  from = gEmailTries.size();
  gMillis += 299999;
  retryOwedPanelAlerts();
  CHECK(gEmailTries.size() == from);
  gMillis += 1;
  retryOwedPanelAlerts();
  CHECK_TEXT(alertsTriedSince(from), "dev:1 weak, dev:1 shade, dev:1 drop");
  CHECK_TEXT(alertsSent(), "dev:2 drop, dev:3 drop, dev:1 weak, dev:1 shade");
  CHECK(panelOf("dev:1").owed == panelday::OWED_DROP && fileOwed("dev:1") == panelday::OWED_DROP && turnAt(0, 1));

  // A refusal moves the turn to the kind after the refused email: here dev:1's shaded email (it
  // owes no other) is refused at the pass after the report that made it owed, the turn is at
  // dev:1's next kind (a battery too big for its panel), which it does not owe, and the next pass
  // begins with dev:2. (A refusal of a client's last kind, the battery's backup, moves it on to the
  // next client's first: testBatteryEmailTurns().)
  freshServer();
  setSettings(0, "dev:1", "{}");
  gCardRefusing = "the solar panel";
  gMillis = 1000000;
  from = gEmailTries.size();
  for (int d = 0; d < 4; ++d) profileReport("dev:1", d, kNotchProf, "55.5", 300);
  CHECK_TEXT(alertsTriedSince(from), "dev:1 shade");
  dropBegins("dev:2", "");
  CHECK(panelOf("dev:1").owed == panelday::OWED_SHADE && panelOf("dev:2").owed == panelday::OWED_DROP);
  CHECK(turnAt(0, 4));
  gMillis += 300000;
  from = gEmailTries.size();
  retryOwedPanelAlerts();
  CHECK_TEXT(alertsTriedSince(from), "dev:2 drop");

  // A removal of the client that holds the turn hands it to the client after it, from that one's
  // first email on: dev:1's weak email is refused at the pass after the report that made it owed
  // (the turn is at its next kind), dev:1 is removed, and the next pass begins with dev:2's
  // dropping-out email, not with its weak one or dev:3's.
  freshServer();
  setSettings(0, "dev:1", kLabel70);
  setSettings(1, "dev:2", kLabel70);
  gCardRefusing = "the solar panel";
  gMillis = 1000000;
  for (int d = 0; d < 3; ++d) profileReport("dev:1", d, kHillProf, "18.1", 111);
  for (int d = 0; d < 7; ++d) profileReport("dev:2", d, kHillProf, "18.1", 111);
  dailyReport("dev:2", "", kDay0 + 7UL * kDaySec, 266);
  dailyReport("dev:2", "", kDay0 + 8UL * kDaySec, 250);
  dropBegins("dev:3", "");
  CHECK(panelOf("dev:1").owed == panelday::OWED_WEAK);
  CHECK(panelOf("dev:2").owed == (panelday::OWED_DROP | panelday::OWED_WEAK));
  CHECK_TEXT(alertsTriedSince(0), "dev:1 weak");
  CHECK(turnAt(0, 2));
  CHECK(removePanelClient("dev:1") && findPanelClient("dev:2") == &gPanelClients[0] && turnAt(0, 0));
  gMillis += 300000;
  from = gEmailTries.size();
  retryOwedPanelAlerts();
  CHECK_TEXT(alertsTriedSince(from), "dev:2 drop");
  CHECK(gLiveJ == 0);
}

// (b) at random: tables of 1 to 20 clients, each owing some of the four kinds of email (weak and
// too small never both), all of which the Notecard refuses. Each pass then tries one email, the
// next owed after the one that the pass before it was refused at, so the passes take the emails
// in turn, and each is tried within as many passes as there are emails owed. (With a turn that
// went on to the client after the refused one, a client that owed three emails had its last
// tried only after two rounds of the clients.)
static void testOwedEmailsTakeTurnsAtRandom() {
  uint32_t seed = 20261208u;
  auto random = [&seed](uint32_t n) {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 8) % n;
  };
  int tables = 0, emails = 0, late = 0;
  for (int table = 0; table < 400; ++table) {
    freshServer();
    gCardRefusing = "the solar panel";
    gMillis = 1000000;
    const int clients = 1 + (int)random(20);
    std::vector<std::string> owed;  // "<who> <kind>" of each email owed, in the order of the table
    for (int c = 0; c < clients; ++c) {
      char uid[16];
      snprintf(uid, sizeof(uid), "dev:%d", c + 1);
      PanelClient *held = findOrCreatePanelClient(uid, 0, nullptr);
      CHECK(held != nullptr);
      if (held == nullptr) continue;
      panelday::ClientPanel &panel = held->panel;
      panel.saidAt = kDay0;
      const uint32_t which = random(16);
      if ((which & 1) != 0) {
        panel.owed |= panelday::OWED_DROP;
        panel.usualSunMin = 829;
        owed.push_back(std::string(uid) + " drop");
      }
      if ((which & 2) != 0) {
        const bool small = (which & 4) != 0;
        panel.owed |= small ? panelday::OWED_SMALL : panelday::OWED_WEAK;
        panel.verdicts |= small ? panelday::VERDICT_SMALL : panelday::VERDICT_WEAK;
        panel.labelW = 70;
        owed.push_back(std::string(uid) + (small ? " small" : " weak"));
      }
      if ((which & 8) != 0) {
        panel.owed |= panelday::OWED_SHADE;
        panel.verdicts |= panelday::VERDICT_SHADE;
        owed.push_back(std::string(uid) + " shade");
      }
    }
    if (owed.empty()) continue;
    ++tables;
    emails += (int)owed.size();
    std::vector<std::string> tried;  // what each pass tried
    for (size_t pass = 0; pass < owed.size(); ++pass) {
      gMillis += 300000;
      const size_t from = gEmailTries.size();
      retryOwedPanelAlerts();
      tried.push_back(alertsTriedSince(from));
      CHECK(!tried.back().empty() && tried.back().find(", ") == std::string::npos);  // one email
    }
    bool allTried = true;
    for (const std::string &email : owed) {
      allTried = allTried && std::find(tried.begin(), tried.end(), email) != tried.end();
    }
    CHECK(allTried);
    late += allTried ? 0 : 1;
    CHECK(gEmails.empty() && gLiveJ == 0);
  }
  printf("  (owed emails at random: %d tables, %d emails, %d tables with an email not tried in as many passes as "
         "were owed)\n", tables, emails, late);
}

// (c) A verdict that ends before its email is sent: the email is no longer owed, and none goes
// out, at the report that ends it or later (panelday::ClientPanel::verdictStep()). Way 0: the weak
// panel's email is refused at its report, and the next day's best half hour is WEAK_END_PERCENT of
// the rated power (38.5 W of 70 W).
// Way 1: the label is taken out of the settings before the next day. Way 2: the shade's email is
// refused at its report, and a clear day without the dip ends it at once.
static void testVerdictEndsBeforeItsEmail() {
  for (int way = 0; way < 3; ++way) {
    freshServer();
    setSettings(0, "dev:1", way == 2 ? "{}" : kLabel70);
    gCardRefusing = "the solar panel";
    gMillis = 1000000;
    int days = 0;
    if (way < 2) {
      for (; days < 3; ++days) profileReport("dev:1", days, kHillProf, "18.1", 111);
      CHECK(panelOf("dev:1").owed == panelday::OWED_WEAK && fileOwed("dev:1") == panelday::OWED_WEAK);
    } else {
      for (; days < 4; ++days) profileReport("dev:1", days, kNotchProf, "55.5", 300);
      CHECK(panelOf("dev:1").owed == panelday::OWED_SHADE && fileOwed("dev:1") == panelday::OWED_SHADE);
    }
    CHECK(gEmails.empty() && !gEmailTries.empty());
    // The Notecard would take the email now.
    gCardRefusing.clear();
    const size_t from = gEmailTries.size();
    if (way == 0) {
      profileReport("dev:1", days, kHillProf, "38.5", 200);
    } else if (way == 1) {
      setSettings(0, "dev:1", "{\"site\":\"North\"}");
      profileReport("dev:1", days, kHillProf, "18.1", 111);
    } else {
      profileReport("dev:1", days, kHillProf, "55.5", 353);
    }
    CHECK(logHas(way < 2 ? "Solar panel of dev:1 no longer looks weak" : "Solar panel of dev:1 no longer looks shaded",
                 "info"));
    CHECK(panelOf("dev:1").verdicts == 0 && panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0);
    CHECK(panelOf("dev:1").labelW == (way == 0 ? 70 : 0));
    for (int pass = 0; pass < 3; ++pass) {
      gMillis += 300000;
      retryOwedPanelAlerts();
    }
    CHECK(gEmails.empty() && gEmailTries.size() == from);
  }
}

// (d) The label's power comes from the client's settings as the server holds them (their
// "solarPanel": two panels of 35 W, so 70 W), and stays as it was when they cannot be read: no
// settings held (the server never set the client up, or gave them up to make room for another
// client's), settings that are not a JSON object (empty, cut off, not JSON, or JSON of another
// kind), or no memory to read them. Read as 0, the label would end the weak panel's verdict, and
// it would begin again on the third work day after the label was read again, with a second email.
// (Before, settings that are JSON of another kind, or some words that are not JSON, read as no
// label: through the filter they read as nothing, with no error.)
static void testLabelFromSettings() {
  freshServer();
  setSettings(0, "dev:1", kLabel70);
  for (int d = 0; d < 3; ++d) profileReport("dev:1", d, kHillProf, "18.1", 111);
  CHECK(panelOf("dev:1").labelW == 70 && panelOf("dev:1").verdicts == panelday::VERDICT_WEAK);
  CHECK_TEXT(alertsSent(), "dev:1 weak");
  CHECK(!gEmails.empty() && gEmails[0].message.find("under half its rated 70 W") != std::string::npos);
  int day = 3;
  const char *const kUnread[] = {nullptr, "", "{\"solarPanel\":{\"watts\":35,", "not JSON", "solarPanel: 35 W",
                                 "[{\"solarPanel\":{\"watts\":35,\"count\":2}}]", "\"70 W\""};
  for (const char *payload : kUnread) {
    if (payload == nullptr) {
      gClientConfigCount = 0;  // none held
    } else {
      setSettings(0, "dev:1", payload);
    }
    gLog.clear();
    profileReport("dev:1", day++, kHillProf, "18.1", 111);
    CHECK(panelOf("dev:1").labelW == 70 && panelOf("dev:1").verdicts == panelday::VERDICT_WEAK);
    CHECK(!logHas("no longer looks weak", "info"));
  }
  // The settings are back, with no label: that is 0, and the verdict ends.
  setSettings(0, "dev:1", "{\"site\":\"North\"}");
  profileReport("dev:1", day++, kHillProf, "18.1", 111);
  CHECK(panelOf("dev:1").labelW == 0 && panelOf("dev:1").verdicts == 0);
  CHECK(logHas("Solar panel of dev:1 no longer looks weak", "info"));
  CHECK_TEXT(alertsSent(), "dev:1 weak");
  // No memory to read them: the read gives the label it was given to keep (55 here), and never 0,
  // wherever the memory runs out; with memory it gives the settings' 100 W.
  setSettings(0, "dev:1", "{\"site\":\"North\",\"solarPanel\":{\"model\":\"SP-50\",\"watts\":50,\"count\":2}}");
  panelday::ClientPanel held55;
  memset(&held55, 0, sizeof(held55));
  held55.labelW = 55;
  int kept = 0;
  for (long works = 0; works < 40; ++works) {
    heapLeft(works, 1);
    const uint16_t label = panelSettingsFor("dev:1", held55).labelW;
    const bool ranOut = gAlloc.failed > 0;
    heapLeft(-1);
    CHECK(label == (ranOut ? 55 : 100));
    kept += ranOut ? 1 : 0;
  }
  CHECK(kept >= 2 && panelSettingsFor("dev:1", held55).labelW == 100);
  // ... and so at a day: the first allocation of the read fails, and the day is judged against
  // the label held (here 0, since the last day), then the next with the 100 W read.
  {
    char json[512];
    snprintf(json, sizeof(json),
             "{\"c\":\"dev:1\",\"s\":\"\",\"t\":%lu,\"p\":0,\"v\":12.9,\"vs\":\"mppt\","
             "\"solar\":{\"bv\":12.9,\"av\":0.3,\"panel\":{\"seen\":1440,\"sun\":829,\"vMax\":19.2,\"wMax\":54.9,"
             "\"pk\":18.1,\"wh\":111,\"prof\":\"%s\"}},"
             "\"sensors\":[],\"m\":false}",
             (unsigned long)(kDay0 + (uint32_t)day * kDaySec), kHillProf);
    JsonDocument doc;
    CHECK(deserializeJson(doc, json) == DeserializationError::Ok);
    gNow = (double)(kDay0 + (uint32_t)day * kDaySec) + 40.0;
    const uint8_t daysBefore = panelOf("dev:1").strip.size();
    heapLeft(0, 1);
    handleDaily(doc, gNow - 10.0);
    CHECK(gAlloc.failed == 1);
    heapLeft(-1);
    ++day;
    CHECK(panelOf("dev:1").labelW == 0 && panelOf("dev:1").strip.size() == daysBefore + 1);
  }
  // Entered again after none, the rated power marks the days held as a higher one does (they may
  // be of another panel): weak is said again on the third work day after it.
  profileReport("dev:1", day++, kHillProf, "18.1", 111);
  CHECK(panelOf("dev:1").labelW == 100 && panelOf("dev:1").verdicts == 0 && gEmails.size() == 1);
  profileReport("dev:1", day++, kHillProf, "18.1", 111);
  profileReport("dev:1", day++, kHillProf, "18.1", 111);
  CHECK(panelOf("dev:1").labelW == 100 && panelOf("dev:1").verdicts == panelday::VERDICT_WEAK);
  CHECK(fileOwed("dev:1") == 0 && gEmails.size() == 2);
  CHECK(!gEmails.empty() && gEmails.back().message.find("under half its rated 100 W") != std::string::npos);
}

// A report whose own time the server does not take, as it is more than CLOCK_AHEAD_SEC ahead of
// when its note reached Notehub (panelday::noteTime()): its day ends at the note's time, with its
// other figures, and without its profile. The profile's half hours are of the client's clock,
// turned to the report's own time (Watch::turnTo()), and the server places them from the day's
// end (panelday::heldHalf()): from the note's time, those of a report stamped an hour and a half
// ahead would stand in part for the day before. A report at most CLOCK_AHEAD_SEC ahead keeps its
// own time and its profile, and so does one whose note has no time at Notehub, held against the
// server's clock.
static void testNoProfileAtTheNotesTime() {
  freshServer();
  const auto report = [](double own, double atNotehub, double serverNow, bool withProfile) {
    char more[128] = "";
    if (withProfile) {
      snprintf(more, sizeof(more), ",\"pk\":18.1,\"wh\":111,\"prof\":\"%s\"", kHillProf);
    }
    gNow = serverNow;
    char json[512];
    snprintf(json, sizeof(json),
             "{\"c\":\"dev:1\",\"s\":\"\",\"t\":%.0f,\"p\":0,\"v\":12.9,\"vs\":\"mppt\","
             "\"solar\":{\"bv\":12.9,\"av\":0.3,\"panel\":{\"seen\":1440,\"sun\":600,\"vMax\":19.2,\"wMax\":54.9%s}},"
             "\"sensors\":[],\"m\":false}",
             own, more);
    dailyNote(json, atNotehub);
  };
  const auto figuresKept = [](const panelday::DayMark *day, uint32_t end) {
    return day != nullptr && day->end == end && day->seenMin == 1440 && day->sunMin == 600 &&
           day->maxVTenths == 192 && day->bestWTenths == 549;
  };
  const auto withProfile = [](const panelday::DayMark *day) {
    return day != nullptr && panelday::hasProfile(*day) && day->peakWTenths == 181 && day->wattHours == 111;
  };
  const auto without = [](const panelday::DayMark *day) {
    return day != nullptr && !panelday::hasProfile(*day) && day->peakWTenths == 0 && day->wattHours == 0;
  };
  const char *const kLeftOut =
      "Panel day from dev:1 ends at its note's time, not the report's: its profile is left out";
  // The report's own time, the same as the note's: kept, with its profile.
  uint32_t end = kDay0 + kDaySec;
  gSerial.clear();
  report((double)end, (double)end, (double)end + 40.0, true);
  CHECK(figuresKept(panelOf("dev:1").strip.newest(), end) && withProfile(panelOf("dev:1").strip.newest()));
  // CLOCK_AHEAD_SEC ahead of the note: the same.
  end = kDay0 + 2UL * kDaySec;
  report((double)end, (double)end - 600.0, (double)end + 40.0, true);
  CHECK(figuresKept(panelOf("dev:1").strip.newest(), end) && withProfile(panelOf("dev:1").strip.newest()));
  CHECK(gSerial.find(kLeftOut) == std::string::npos);
  // A second more: the note's time, the day's other figures, and no profile, which is said.
  end = kDay0 + 3UL * kDaySec;
  report((double)end + 601.0, (double)end, (double)end + 40.0, true);
  CHECK(figuresKept(panelOf("dev:1").strip.newest(), end) && without(panelOf("dev:1").strip.newest()));
  CHECK(gSerial.find(kLeftOut) != std::string::npos);
  // Stamped an hour and a half ahead.
  end = kDay0 + 4UL * kDaySec;
  report((double)end + 5400.0, (double)end, (double)end + 40.0, true);
  CHECK(figuresKept(panelOf("dev:1").strip.newest(), end) && without(panelOf("dev:1").strip.newest()));
  // No time of the report's own (a client whose clock is not set sends no profile: one that came
  // with such a report would be left out all the same).
  end = kDay0 + 5UL * kDaySec;
  report(0.0, (double)end, (double)end + 40.0, true);
  CHECK(figuresKept(panelOf("dev:1").strip.newest(), end) && without(panelOf("dev:1").strip.newest()));
  // A report ahead without a profile: nothing is left out, and nothing said.
  end = kDay0 + 6UL * kDaySec;
  gSerial.clear();
  report((double)end + 5400.0, (double)end, (double)end + 40.0, false);
  CHECK(figuresKept(panelOf("dev:1").strip.newest(), end) && without(panelOf("dev:1").strip.newest()));
  CHECK(gSerial.find(kLeftOut) == std::string::npos);
  // A note without a time at Notehub: the report's time is held against the server's clock, and
  // taken with its profile up to CLOCK_AHEAD_SEC ahead of it ...
  end = kDay0 + 7UL * kDaySec;
  report((double)end + 600.0, 0.0, (double)end, true);
  CHECK(figuresKept(panelOf("dev:1").strip.newest(), end + 600) && withProfile(panelOf("dev:1").strip.newest()));
  // ... while further ahead the day has no time, and is not kept (testDailyReport()).
  report((double)end + 86400.0 + 601.0, 0.0, (double)end + 86400.0, true);
  CHECK(panelOf("dev:1").strip.newest() && panelOf("dev:1").strip.newest()->end == end + 600);
  CHECK(panelOf("dev:1").strip.size() == 7);
  // The days without their profiles are written so, and read back so after a restart.
  CHECK(!gPanelDaysDirty);
  restartServer({"dev:1"});
  const panelday::Strip &strip = panelOf("dev:1").strip;
  CHECK(strip.size() == 7 && withProfile(&strip.at(0)) && withProfile(&strip.at(1)) && without(&strip.at(2)) &&
        without(&strip.at(3)) && without(&strip.at(4)) && without(&strip.at(5)) && withProfile(&strip.at(6)));
}

// (e) The shaded hours are told on the server's clock: its time zone setting, which the daily
// email's schedule goes by, with an hour more while daylight saving time is set
// (panelOffsetMinutes()). The dip is from 11:00 to 12:00 UTC: 05:00 to 06:00 at 6 hours behind
// UTC, 06:00 to 07:00 with daylight saving time, 16:30 to 17:30 at 5.5 hours ahead, and in UTC
// when no zone is set. The email, the serial log's line, the daily email's line and the site
// page's badge all say the same. The daily email has the line while the newest day is recent,
// for 48 hours after its end (panelday::fresh()). An email that was owed goes out with the hours
// on the clock that the server has when it is sent.
static void testShadedHoursOnServerClock() {
  struct Zone {
    int16_t offset;
    uint8_t daylight;
    const char *hours;
  };
  const Zone kZones[] = {{-360, localclock::STANDARD_ALL_YEAR, "05:00 to 06:00 (server time)"},
                         {-360, localclock::AHEAD_ALL_YEAR, "06:00 to 07:00 (server time)"},
                         {-360, localclock::US_DATES, "05:00 to 06:00 (server time)"},  // it is December
                         {330, localclock::STANDARD_ALL_YEAR, "16:30 to 17:30 (server time)"},
                         {0, localclock::STANDARD_ALL_YEAR, "11:00 to 12:00 (UTC)"}};
  for (const Zone &zone : kZones) {
    freshServer();
    gConfig.dailyTzOffsetMinutes = zone.offset;
    gConfig.dailyDstMode = zone.daylight;
    setSettings(0, "dev:1", "{}");
    for (int d = 0; d < 4; ++d) profileReport("dev:1", d, kNotchProf, "55.5", 300);
    CHECK_TEXT(alertsSent(), "dev:1 shade");
    CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].message,
               std::string("dev:1: the solar panel looks shaded from ") + zone.hours +
                   ". At that time it gave half or less of what it gave before and after, on at least 4 of the "
                   "last 4 days. Cloud does not keep to the clock: look for a pole, a tank, a tree or a building in "
                   "the sun's path.");
    CHECK(logHas((std::string("Solar panel of dev:1 looks shaded from ") + zone.hours).c_str(), "warn"));
    const double end = (double)(kDay0 + 3UL * kDaySec);
    CHECK_TEXT(emailLines(end + 48.0 * 3600.0),
               std::string("{\"panels\":[{\"client\":\"dev:1\",\"text\":\"the solar panel looks shaded from ") +
                   zone.hours + "\"}]}");
    CHECK_TEXT(emailLines(end + 48.0 * 3600.0 + 1.0), "null");
    CHECK(pageJson("dev:1").find(std::string("\"txt\":\"the solar panel looks shaded from ") + zone.hours + "\"") !=
          std::string::npos);
  }
  // Owed while the clock was UTC, sent once the server is 6 hours behind it.
  freshServer();
  setSettings(0, "dev:1", "{}");
  gCardRefusing = "the solar panel";
  gMillis = 1000000;
  for (int d = 0; d < 4; ++d) profileReport("dev:1", d, kNotchProf, "55.5", 300);
  CHECK(gEmails.empty() && !gEmailTries.empty());
  CHECK(!gEmailTries.empty() && gEmailTries.back().find("from 11:00 to 12:00 (UTC)") != std::string::npos);
  gCardRefusing.clear();
  gConfig.dailyTzOffsetMinutes = -360;
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 1);
  const std::string sent = gEmails.empty() ? "" : gEmails[0].message;
  CHECK(sent.find("looks shaded from 05:00 to 06:00 (server time)") != std::string::npos);
  gConfig = {0, localclock::STANDARD_ALL_YEAR};
}

// The shade that was said is held through days that cannot show it (a grey fortnight leaves no
// day that shows the dip), and the half hours that hold it are kept in the file of panel days
// with their shoulder: a restart of the server during the hold reads them back, so the shade
// stays said, the page tells its half hours, and the notch that shows again on days with sun is
// not said again (no second email). A clear day that gives those half hours lit, with sun enough
// before and after them to have shown the dip, ends it, and a restart then reads none.
static size_t panelLogCount(const char *needle, const char *level) {
  size_t n = 0;
  for (const LogLine &l : gLog) {
    if (l.message.find(needle) != std::string::npos && l.level == level && l.source == "panel") ++n;
  }
  return n;
}
static void testShadeHeldOverRestart() {
  const std::string held = "," + std::to_string(panelday::VERDICT_SHADE) + ",0,0,0,0,0,12582912,305,";
  for (int removed = 0; removed < 2; ++removed) {
    freshServer();
    setSettings(0, "dev:1", "{}");
    for (int d = 0; d < 4; ++d) profileReport("dev:1", d, kNotchProf, "55.5", 300);
    CHECK_TEXT(alertsSent(), "dev:1 shade");
    // 11:00 to 12:00 UTC, and the lower shoulder of its days: 5 of 9 at 55.5 W, 30.5 W.
    CHECK(panelOf("dev:1").shadeKept() == (3ULL << 22) && panelOf("dev:1").shadeShoulders[0] == 305);
    // Fourteen grey days, 10 W at best: the days of the notch leave the strip, and none of these
    // can show the dip or its half hours lit.
    for (int d = 4; d < 18; ++d) profileReport("dev:1", d, kHillProf, "10.0", 60);
    CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_SHADE && panelOf("dev:1").owed == 0);
    CHECK(panelday::shadeSlotsToTell(panelOf("dev:1").strip) == 0 && panelOf("dev:1").strip.size() == 14);
    CHECK(panelLogCount("no longer looks shaded", "info") == 0);
    CHECK(fileText().find(held) != std::string::npos);
    restartServer({});
    CHECK(gPanelDaysTaken && panelOf("dev:1").verdicts == panelday::VERDICT_SHADE &&
          panelOf("dev:1").strip.size() == 14);
    CHECK(panelOf("dev:1").shadeKept() == (3ULL << 22) && panelOf("dev:1").shadeShoulders[0] == 305);
    CHECK(pageJson("dev:1").find("\"txt\":\"the solar panel looks shaded from 11:00 to 12:00 (UTC)\"") !=
          std::string::npos);
    for (int d = 18; d < 21; ++d) profileReport("dev:1", d, kHillProf, "10.0", 60);
    CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_SHADE && fileText().find(held) != std::string::npos);
    if (removed == 0) {
      // The obstacle is still there: the notch shows again on days with sun, and is not said again.
      for (int d = 21; d < 25; ++d) profileReport("dev:1", d, kNotchProf, "55.5", 300);
      CHECK_TEXT(alertsSent(), "dev:1 shade");
      CHECK(panelLogCount("looks shaded from", "warn") == 1 && panelLogCount("no longer looks shaded", "info") == 0);
      CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_SHADE && panelOf("dev:1").shadeKept() == (3ULL << 22));
    } else {
      // It was taken away: the first clear day gives its half hours lit, and ends it.
      profileReport("dev:1", 21, kHillProf, "55.5", 300);
      CHECK(panelLogCount("no longer looks shaded", "info") == 1);
      CHECK(panelOf("dev:1").verdicts == 0 && panelOf("dev:1").shadeKept() == 0 &&
            panelOf("dev:1").shadeShoulders[0] == 0);
      restartServer({});
      CHECK(panelOf("dev:1").verdicts == 0 && panelOf("dev:1").shadeKept() == 0 &&
            panelOf("dev:1").strip.size() == 14);
      CHECK_TEXT(alertsSent(), "dev:1 shade");
    }
  }
}

// Two shadows, from 11:00 to 12:00 and from 14:00 to 15:00 UTC, are said of dev:1 and held by
// their half hours through fourteen grey days. A clear day shows the first dip and not the second:
// the half hours of the second go, the first's still hold shade with no second email, the site page
// names the first alone, and the file keeps it so, also over a restart (shadeSlotsGone()). A clear
// day without either dip ends it.
static void testTwoShadesHeldOverRestart() {
  static const char *const kTwoDipsProf = "................0123452289871143210.............";
  const std::string head = "," + std::to_string(panelday::VERDICT_SHADE) + ",0,0,0,0,0,";
  freshServer();
  setSettings(0, "dev:1", "{}");
  for (int d = 0; d < 4; ++d) profileReport("dev:1", d, kTwoDipsProf, "55.5", 300);
  CHECK_TEXT(alertsSent(), "dev:1 shade");
  for (int d = 4; d < 18; ++d) profileReport("dev:1", d, kHillProf, "10.0", 60);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_SHADE && panelOf("dev:1").shadeKept() == 0x30C00000ULL);
  CHECK(fileText().find(head + std::to_string(0x30C00000ULL) + ",16384305,") != std::string::npos);
  CHECK(pageJson("dev:1").find("\"txt\":\"the solar panel looks shaded from 11:00 to 12:00 and 14:00 to 15:00 (UTC)\"") !=
        std::string::npos);
  profileReport("dev:1", 18, kNotchProf, "55.5", 300);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_SHADE && panelOf("dev:1").shadeKept() == (3ULL << 22) &&
        panelOf("dev:1").shadeShoulders[0] == 305 && panelOf("dev:1").shadeShoulders[1] == 0);
  CHECK_TEXT(alertsSent(), "dev:1 shade");
  CHECK(panelLogCount("no longer looks shaded", "info") == 0);
  CHECK(fileText().find(head + "12582912,305,") != std::string::npos);
  restartServer({});
  CHECK(gPanelDaysTaken && panelOf("dev:1").verdicts == panelday::VERDICT_SHADE &&
        panelOf("dev:1").shadeKept() == (3ULL << 22));
  CHECK(pageJson("dev:1").find("\"txt\":\"the solar panel looks shaded from 11:00 to 12:00 (UTC)\"") != std::string::npos);
  profileReport("dev:1", 19, kHillProf, "55.5", 300);
  CHECK(panelOf("dev:1").verdicts == 0 && panelOf("dev:1").shadeKept() == 0);
  CHECK(panelLogCount("no longer looks shaded", "info") == 1);
  CHECK_TEXT(alertsSent(), "dev:1 shade");
}

// Two shadows of dev:1 said with one email, then six days of clear mornings and cloud from 13:30
// (the first dip shows; the second's time is neither dipped nor lit), then fourteen grey days. The
// second shadow's days leave the two weeks while the first's still show it: its half hours stay
// kept beside the first's, in the file too, and the page names both. After a restart, clear days
// without the first dip and with the second hold shade with the second, with no "no longer looks
// shaded" log and no second email. (Before, the half hours kept became the first shadow's alone:
// the first such day ended shade, and the fourth said it again, with a second email.)
static void testTwoShadesKeptApartOverRestart() {
  static const char *const kTwoDipsProf = "................0123452289871143210.............";
  static const char *const kCloudFrom1330Prof = "................0123452289821111110.............";
  static const char *const kSecondDipProf = "................0123456789871143210.............";
  const std::string head = "," + std::to_string(panelday::VERDICT_SHADE) + ",0,0,0,0,0,";
  freshServer();
  setSettings(0, "dev:1", "{}");
  for (int d = 0; d < 4; ++d) profileReport("dev:1", d, kTwoDipsProf, "55.5", 300);
  CHECK_TEXT(alertsSent(), "dev:1 shade");
  for (int d = 4; d < 10; ++d) profileReport("dev:1", d, kCloudFrom1330Prof, "55.5", 250);
  for (int d = 10; d < 16; ++d) profileReport("dev:1", d, kHillProf, "10.0", 60);
  // The first's days still show it, and the second's no longer do: the page names both.
  CHECK(pageJson("dev:1").find("\"txt\":\"the solar panel looks shaded from 11:00 to 12:00 and 14:00 to 15:00 (UTC)\"") !=
        std::string::npos);
  for (int d = 16; d < 24; ++d) profileReport("dev:1", d, kHillProf, "10.0", 60);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_SHADE && panelOf("dev:1").shadeKept() == 0x30C00000ULL);
  CHECK(fileText().find(head + std::to_string(0x30C00000ULL) + ",16384305,") != std::string::npos);
  restartServer({});
  CHECK(gPanelDaysTaken && panelOf("dev:1").verdicts == panelday::VERDICT_SHADE &&
        panelOf("dev:1").shadeKept() == 0x30C00000ULL);
  CHECK(panelOf("dev:1").shadeShoulders[0] == 305 && panelOf("dev:1").shadeShoulders[1] == 250);
  CHECK(pageJson("dev:1").find("\"txt\":\"the solar panel looks shaded from 11:00 to 12:00 and 14:00 to 15:00 (UTC)\"") !=
        std::string::npos);
  bool held = true;
  for (int d = 24; d < 30; ++d) {
    profileReport("dev:1", d, kSecondDipProf, "55.5", 300);
    held = held && panelOf("dev:1").verdicts == panelday::VERDICT_SHADE && panelOf("dev:1").shadeKept() == 0x30000000ULL;
  }
  CHECK(held);
  CHECK(panelLogCount("no longer looks shaded", "info") == 0);
  CHECK_TEXT(alertsSent(), "dev:1 shade");
  CHECK(pageJson("dev:1").find("\"txt\":\"the solar panel looks shaded from 14:00 to 15:00 (UTC)\"") != std::string::npos);
}

// Each of two shadows held is kept in the file with its own shoulder, and after a restart a day as
// bright as each one's own days shows it gone: a clear day of 38.0 W, a little dimmer after 13:30,
// gives 11:00 lit at over three quarters of the first's 30.5 W and 14:00 at over three quarters
// of the second's 25.0 W, and ends shade, with a "no longer looks shaded" log and no second
// email. (Held both to the higher shoulder, 14:00 at 20.9 W kept shade said.)
static void testEachShadowItsOwnShoulderOverRestart() {
  static const char *const kTwoDipsProf = "................0123452289871143210.............";
  static const char *const kDimAfternoonProf = "................0123456789875543210.............";
  freshServer();
  setSettings(0, "dev:1", "{}");
  for (int d = 0; d < 4; ++d) profileReport("dev:1", d, kTwoDipsProf, "55.5", 300);
  CHECK_TEXT(alertsSent(), "dev:1 shade");
  for (int d = 4; d < 18; ++d) profileReport("dev:1", d, kHillProf, "10.0", 60);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_SHADE && panelOf("dev:1").shadeKept() == 0x30C00000ULL);
  CHECK(fileText().find("," + std::to_string(0x30C00000ULL) + ",16384305,") != std::string::npos);
  restartServer({});
  CHECK(gPanelDaysTaken && panelOf("dev:1").verdicts == panelday::VERDICT_SHADE);
  CHECK(panelOf("dev:1").shadeShoulders[0] == 305 && panelOf("dev:1").shadeShoulders[1] == 250);
  profileReport("dev:1", 18, kDimAfternoonProf, "38.0", 230);
  CHECK(panelOf("dev:1").verdicts == 0 && panelOf("dev:1").shadeKept() == 0);
  CHECK(panelLogCount("no longer looks shaded", "info") == 1);
  CHECK_TEXT(alertsSent(), "dev:1 shade");
}

// Too small is said of dev:1 (two panels of 35 W, the battery taking all they give), then 13 or 14
// daily reports come with snow on the panel, then the same hungry days again. Days that show
// nothing of the battery neither begin too small nor end it, however many come (the header's top
// comment): it is held through the snow, also once no day held is read (the fourteenth report),
// the site page keeps its words and the file its line, and its email goes out once. (Before, the
// fourteenth such report ended it, the hungry days after showed a panel that was OK for four days,
// and a second email said it again.)
// The report of a day under snow, as the client writes it: every half hour known and none with
// sun (writeProfile(): pk 0, wh 0, '.' throughout), the panel a couple of volts, the alarm on.
static void verifierSnowDay(const char *uid, int d, unsigned darkHours) {
  const uint32_t end = kDay0 + (uint32_t)d * kDaySec;
  char json[640];
  snprintf(json, sizeof(json),
           "{\"c\":\"%s\",\"s\":\"\",\"t\":%lu,\"p\":0,\"v\":12.4,\"vs\":\"mppt\","
           "\"solar\":{\"bv\":12.4,\"av\":2.1,\"panel\":{\"seen\":1440,\"sun\":0,\"vMax\":2.1,\"wMax\":0,"
           "\"dark\":%u,\"wh\":0,\"pk\":0,\"prof\":\"................................................\"}},"
           "\"sensors\":[],\"m\":false}",
           uid, (unsigned long)end, darkHours);
  gNow = (double)end + 40.0;
  dailyNote(json, (double)end + 30.0);
}

static void testVerifierSnowFortnight() {
  for (int snow : {13, 14}) {
    freshServer();
    setSettings(0, "dev:1", kLabel70);
    int d = 0;
    for (; d < 10; ++d) profileReport("dev:1", d, kHillProf, "55.5", 353, 600);
    CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_SMALL);
    CHECK_TEXT(alertsSent(), "dev:1 small");
    gLog.clear();
    bool held = true;
    for (int i = 0; i < snow; ++i, ++d) {
      verifierSnowDay("dev:1", d, 24u * (unsigned)i + 26u);
      held = held && panelOf("dev:1").verdicts == panelday::VERDICT_SMALL;
    }
    CHECK(held && !logHas("no longer looks too small", "info"));
    CHECK(panelday::readDays(panelOf("dev:1").strip, 70).profiledDays == (snow == 14 ? 0 : 1));
    // The site page: no steady sun, with the words of what is held; the best only while a day
    // held gives one.
    const std::string page = pageJson("dev:1");
    CHECK(page.find("\"st\":\"noSun\"") != std::string::npos && page.find("\"vd\":2,") != std::string::npos);
    CHECK(page.find("\"txt\":\"the solar panel looks too small for this site: the battery took all it gave on most "
                    "days of a week, and too few days since have shown it filling\"") != std::string::npos);
    CHECK((page.find("\"pk\":") != std::string::npos) == (snow == 13));
    // The file's line is read back after a restart.
    restartServer({"dev:1"});
    CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_SMALL && panelOf("dev:1").owed == 0);
    for (int i = 0; i < 6; ++i, ++d) {
      profileReport("dev:1", d, kHillProf, "55.5", 353, 600);
      held = held && panelOf("dev:1").verdicts == panelday::VERDICT_SMALL &&
             pageJson("dev:1").find("\"st\":\"small\"") != std::string::npos;
    }
    CHECK(held);
    CHECK_TEXT(alertsSent(), "dev:1 small");
    CHECK(!logHas("no longer looks too small", "info") && !logHas("looks too small for this site", "warn"));
  }
}

// The file of panel days with the profiles' days and the battery's figures (version 2): its widest
// line, 1597 characters with the newline, for an id of 47 characters, the battery's widest figures,
// as much said and owed at once as a line can hold, three shadows held in 15 digits of half hours,
// each with the highest shoulder, fourteen days with profiles of their own and the site's use at
// the largest figures there are, and the most usual sun a line read from the file can give (the
// header's suite measures 1596 with what a server can work out itself, 1440 minutes). A table of
// twenty such clients is written and read back whole through the server's own buffers (one of
// CLIENT_LINE_MAX for each client to write, and one of CLIENT_LINE_MAX + 1 to read a line). A line
// that is cut off (the file ends in it) is not read and is counted, and the other lines are; so is
// a line too long for the buffer that reads it. A file of 340's lines (version 1) is read whole:
// its owed email goes out, and the file is written again in version 2.
static panelday::ClientPanel widestPanel() {
  panelday::ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  panel.usualSunMin = 65535;
  panel.dropAt = 4294967295UL;
  panel.darkHours = 65535;
  panel.saidAt = 4294967295UL;
  // Weak and too small are never said both, nor too big and on the big side, and the margin is
  // never said with too small or weak. Each verdict with an alert has the day that began it.
  panel.owed = panelday::OWED_DROP | panelday::OWED_SHADE | panelday::OWED_BIG | panelday::OWED_MARGIN |
               panelday::OWED_BACKUP;
  panel.verdicts =
      panelday::VERDICT_SHADE | panelday::VERDICT_BIG | panelday::VERDICT_MARGIN | panelday::VERDICT_BACKUP;
  for (uint8_t kind = 1; kind < panelday::ALERT_KINDS; ++kind) {
    if ((panel.verdicts & panelday::VERDICT_OF_ALERT[kind]) != 0) panel.verdictAt[kind - 1] = 4294967295UL;
  }
  panel.labelW = 65535;
  panel.batteryAh = panelday::BATTERY_AH_MAX;
  panel.batteryType = BATTERY_TYPE_AGM;
  panel.nominalV = 24;
  panel.raisedAt = 4000000013UL;  // the newest day's end: a later one is not read back
  // Three runs of half hours (from 00:00, from 01:00, and from 02:00 to 23:30), each with a
  // shoulder of its own at the highest there is: 15 digits each.
  uint16_t highest[panelday::SHADE_SHOULDERS];
  for (uint8_t k = 0; k < panelday::SHADE_SHOULDERS; ++k) highest[k] = panelday::SHADE_SHOULDER_MAX;
  panel.keepShade(0x7FFFFFFFFFF5ULL, highest);
  for (uint8_t i = 0; i < panelday::STRIP_DAYS; ++i) {
    panelday::DayMark m;
    memset(&m, 0, sizeof(m));
    m.end = 4000000000UL + i;
    m.seenMin = 65535;
    m.sunMin = 65535;
    m.maxVTenths = 2000;
    m.bestWTenths = 65535;
    // A profile of its own for each day, as a panel's days have: the JSON documents keep one copy
    // of a text that comes more than once, and would take less memory than they can.
    char prof[panelday::SLOTS + 1];
    memcpy(prof, kHillProf, sizeof(prof));
    prof[i] = '-';
    CHECK(panelday::setProfile(&m, prof, 65535, 65535));
    m.useWh = 65535;
    CHECK(panel.strip.add(m));
  }
  return panel;
}
static const size_t kWidestLine = 1656;  // with the newline
static void testFileWithProfiles() {
  freshServer();
  const panelday::ClientPanel widest = widestPanel();
  std::vector<std::string> ids;
  for (int c = 0; c < MAX_CLIENT_METADATA; ++c) {
    char id[64];
    snprintf(id, sizeof(id), "dev:86000000000000100000000000000000000000000%02d", c);
    CHECK(strlen(id) == panelday::CLIENT_ID_MAX);
    ids.push_back(id);
    PanelClient *held = findOrCreatePanelClient(id, 0, &widest);
    CHECK(held != nullptr);
    if (held != nullptr) held->panel = widest;
  }
  CHECK(gPanelClientCount == MAX_CLIENT_METADATA);
  gPanelDaysDirty = true;
  savePanelDaysIfDirty(true);
  CHECK(!gPanelDaysDirty);
  const std::string file = fileText();
  CHECK(linesIn(file) == MAX_CLIENT_METADATA && file.size() == (size_t)MAX_CLIENT_METADATA * kWidestLine);
  CHECK(file.find('\n') == kWidestLine - 1 && kWidestLine < panelday::CLIENT_LINE_MAX);
  restartServer({});
  CHECK(gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA);
  CHECK(gSerial.find("Panel days taken up for clients: 20\n") != std::string::npos);
  CHECK(gSerial.find("lines not read") == std::string::npos && gSerial.find("ERROR") == std::string::npos);
  for (const std::string &id : ids) CHECK(samePanel(panelOf(id.c_str()), widest));
  gPanelDaysDirty = true;
  savePanelDaysIfDirty(true);
  CHECK_TEXT(fileText(), file);
  // The JSON documents of the widest line take their memory from the heap while the line is
  // written and while it is read: this much at the most on this PC, whose slots and string
  // heads are twice the size of the Opta's.
  {
    char line[panelday::CLIENT_LINE_MAX + 1];
    gAlloc.peak = gAlloc.live;
    const size_t base = gAlloc.live;
    const size_t len = panelday::writeClientLine(ids[0].c_str(), widest, line, sizeof(line));
    const size_t toWrite = gAlloc.peak - base;
    char id[panelday::CLIENT_ID_MAX + 1];
    panelday::ClientPanel back;
    gAlloc.peak = gAlloc.live;
    CHECK(len == kWidestLine && panelday::readClientLine(line, id, sizeof(id), &back) && samePanel(back, widest));
    const size_t toRead = gAlloc.peak - base;
    CHECK(gAlloc.live == base);
    printf("  (the widest line, %zu characters: its JSON takes %zu bytes of heap at the most to write and %zu to "
           "read, on this PC)\n", len, toWrite, toRead);
  }
  // The last line cut off: it is not read, and the others are.
  writeFileText(file.substr(0, file.size() - 700));
  restartServer({});
  CHECK(gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA - 1);
  CHECK(gSerial.find("WARNING: Panel day lines not read: 1\n") != std::string::npos);
  CHECK(panelday::empty(panelOf(ids.back().c_str())) && samePanel(panelOf(ids[0].c_str()), widest));
  // A line longer than the buffer that reads it (the widest with spaces in it): not read either.
  CHECK(kWidestLine + 20 > panelday::CLIENT_LINE_MAX);
  writeFileText(file.substr(0, kWidestLine - 1) + std::string(20, ' ') + file.substr(kWidestLine - 1));
  restartServer({});
  CHECK(gPanelClientCount == MAX_CLIENT_METADATA - 1);
  CHECK(gSerial.find("WARNING: Panel day lines not read: 1\n") != std::string::npos);
  CHECK(panelday::empty(panelOf(ids[0].c_str())) && samePanel(panelOf(ids[1].c_str()), widest));

  // 340's file: a client that drops out with its email owed, with the day that began it, and one
  // with its alarm on.
  freshServer();
  const std::string began = std::to_string((unsigned long)(kDay0 + 8UL * kDaySec));
  std::string v1 = "{\"c\":\"dev:1\",\"pd\":[1,829,0," + began + ",1," + began;
  for (int d = 0; d < 9; ++d) {
    v1 += "," + std::to_string((unsigned long)(kDay0 + (uint32_t)d * kDaySec)) + ",1440," +
          (d < 7 ? "829" : (d == 7 ? "266" : "250")) + ",192,549";
  }
  v1 += "]}\n{\"c\":\"dev:2\",\"pd\":[1,0,26,1797148800,0,0]}\n";
  writeFileText(v1);
  restartServer({});
  CHECK(gSerial.find("Panel days taken up for clients: 2\n") != std::string::npos);
  CHECK(gSerial.find("lines not read") == std::string::npos);
  CHECK(panelOf("dev:1").usualSunMin == 829 && panelOf("dev:1").owed == panelday::OWED_DROP);
  CHECK(panelOf("dev:1").dropAt == kDay0 + 8UL * kDaySec);
  CHECK(panelOf("dev:1").strip.size() == 9 && panelOf("dev:1").verdicts == 0 && panelOf("dev:1").labelW == 0);
  CHECK(panelOf("dev:2").darkHours == 26 && panelOf("dev:2").saidAt == 1797148800UL);
  CHECK_TEXT(fileText(), v1);  // taking it up writes nothing
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK_TEXT(alertsSent(), "dev:1 drop");
  // Its id is the one that 340 gives it: an email that it owed keeps its id over the update.
  CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].id, std::string(kServerUid) + "-drop-dev:1-" + began);
  std::string v2 = "{\"c\":\"dev:1\",\"pd\":[2,829,0," + began + ",0," + began + ",0,0,0,0,0,0,0,0,0,0,0,0,0,0";
  for (int d = 0; d < 9; ++d) {
    v2 += "," + std::to_string((unsigned long)(kDay0 + (uint32_t)d * kDaySec)) + ",1440," +
          (d < 7 ? "829" : (d == 7 ? "266" : "250")) + ",192,549,0,0,\"\",0";
  }
  v2 += "]}\n{\"c\":\"dev:2\",\"pd\":[2,0,26,1797148800,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]}\n";
  CHECK_TEXT(fileText(), v2);
  restartServer({});
  CHECK(panelOf("dev:1").usualSunMin == 829 && panelOf("dev:1").owed == 0 && panelOf("dev:1").strip.size() == 9);
  CHECK(panelOf("dev:2").darkHours == 26);
}

// ---------------------------------------------------------------------------------------------
// The battery's settings (the battery's pull request): what the server reads of them, the three
// kinds of alert email that they add, with their subjects and turns, the daily email's lines, the
// site page's figures, the serial log's lines, the answer to settings too large to keep, and the
// sizes that grew with them
// ---------------------------------------------------------------------------------------------
// The field's settings as the config page saves them: a KC70 (70 W) on a YELLOWTOP D31T, 75 Ah of
// AGM at 12 V. Its battery is on the big side for the panel, the quiet note, which is no alert.
static const char *const kFieldSettings =
    "{\"site\":\"North\",\"solarPanel\":{\"model\":\"Kyocera KC70\",\"watts\":70,\"count\":1},"
    "\"batteryConfig\":{\"enabled\":true,\"batteryType\":1,\"nominalVoltage\":12,\"capacityAh\":75,"
    "\"model\":\"YELLOWTOP D31T\"}}";
// The same panel on 150 Ah of AGM at 12 V: about 3.7 A at a clear noon, C/40, too big.
static const char *const kBigSettings =
    "{\"solarPanel\":{\"watts\":70},\"batteryConfig\":{\"batteryType\":1,\"nominalVoltage\":12,\"capacityAh\":150}}";
// A day on which the battery was full by mid-morning (the header's suite's table): the battery did
// not take all that the panel gave.
static const char *const kTableProf = "..............299997555555555555552.............";

// The daily report of day `d` after kDay0 with a profile, as profileReport() gives it, and the
// site's use that day: `use` Wh from the charger's LOAD output.
static void useReport(const char *uid, int d, const char *prof, const char *pk, unsigned wh, unsigned use,
                      unsigned sunMin = 829) {
  char more[160];
  snprintf(more, sizeof(more), ",\"pk\":%s,\"wh\":%u,\"prof\":\"%s\",\"use\":%u", pk, wh, prof, use);
  dailyReport(uid, "", kDay0 + (uint32_t)d * kDaySec, sunMin, 1440, more);
}
static bool isSettings(const panelday::Settings &s, uint16_t labelW, uint16_t ah, uint8_t type, uint8_t volts) {
  return s.labelW == labelW && s.batteryAh == ah && s.batteryType == type && s.nominalV == volts;
}
static std::string settingsText(const panelday::Settings &s) {
  char text[64];
  snprintf(text, sizeof(text), "%u W, %u Ah, kind %u, %u V", (unsigned)s.labelW, (unsigned)s.batteryAh,
           (unsigned)s.batteryType, (unsigned)s.nominalV);
  return text;
}
// The verdict of the alert of kind `kind` said by hand, with the day that began it, kDay0 as the
// file needs (panelday::readClient()).
static void sayByHand(panelday::ClientPanel &panel, uint8_t kind) {
  if (kind == 0) {
    panel.usualSunMin = 829;
    panel.dropAt = kDay0;
  } else if (kind < panelday::ALERT_KINDS) {
    panel.verdicts |= panelday::VERDICT_OF_ALERT[kind];
    panel.verdictAt[kind - 1] = kDay0;
  }
}
// A client whose panel owes the emails `owed` and says the verdicts `verdicts`, set by hand, with
// a label of 70 W and 150 Ah of AGM at 12 V, the figures that the file needs for the battery's
// verdicts. The margin and the backup are told without their figures, which need days that the
// panel does not have.
static void owes(const char *uid, uint8_t owed, uint8_t verdicts) {
  PanelClient *held = findOrCreatePanelClient(uid, 0, nullptr);
  CHECK(held != nullptr);
  if (held == nullptr) return;
  held->panel.saidAt = kDay0;
  held->panel.labelW = 70;
  held->panel.batteryAh = 150;
  held->panel.batteryType = BATTERY_TYPE_AGM;
  held->panel.nominalV = 12;
  held->panel.owed = owed;
  held->panel.verdicts = 0;
  memset(held->panel.verdictAt, 0, sizeof(held->panel.verdictAt));
  for (uint8_t kind = 0; kind < panelday::ALERT_KINDS; ++kind) {
    if (kind == 0 || (verdicts & panelday::VERDICT_OF_ALERT[kind]) != 0) sayByHand(held->panel, kind);
  }
  held->panel.verdicts = verdicts;  // and the quiet note, which has no alert
}
static std::string subjectsSent() {
  std::string subjects;
  for (const Email &email : gEmails) subjects += (subjects.empty() ? "" : ", ") + email.subject;
  return subjects;
}
static bool startsWith(const std::string &text, const std::string &start) { return text.rfind(start, 0) == 0; }

// (f) The battery's figures come from the client's settings as the server holds them, with the
// label's power (panelSettingsFor()): its capacity, its kind and its voltage, as the header reads
// them (panelday::readSettings()). All four stay as they were when the settings cannot be read:
// none held, settings that are not a JSON object (empty, cut off, not JSON, or JSON of another
// kind), or no memory to read them. Read as none, they would end the battery's verdicts, and the
// next day read with them would begin them again, each with a second email. (Before, the server
// read the label alone, and nothing of the battery.)
static void testBatterySettingsFromSettings() {
  freshServer();
  panelday::ClientPanel held;
  memset(&held, 0, sizeof(held));
  held.labelW = 55;
  held.batteryAh = 120;
  held.batteryType = BATTERY_TYPE_FLOODED;
  held.nominalV = 24;
  struct Read {
    const char *payload;
    uint16_t labelW, ah;
    uint8_t type, volts;
  };
  const Read kReads[] = {
      {kFieldSettings, 70, 75, BATTERY_TYPE_AGM, 12},
      {kBigSettings, 70, 150, BATTERY_TYPE_AGM, 12},
      // A battery that is not watched has no kind; its other figures are kept.
      {"{\"solarPanel\":{\"watts\":35,\"count\":2},\"batteryConfig\":{\"enabled\":false,\"batteryType\":2,"
       "\"nominalVoltage\":24,\"capacityAh\":75}}",
       70, 75, 0, 24},
      // An empty block: AGM at 12 V, as the client takes it, and no capacity.
      {"{\"batteryConfig\":{}}", 0, 0, BATTERY_TYPE_AGM, 12},
      {"{\"batteryConfig\":{\"batteryType\":2,\"nominalVoltage\":24,\"capacityAh\":5000}}", 0, 5000,
       BATTERY_TYPE_FLOODED, 24},
      // Figures that are none: a kind past the last, a voltage other than 12 or 24, more than 5000 Ah.
      {"{\"batteryConfig\":{\"batteryType\":9,\"nominalVoltage\":36,\"capacityAh\":5001}}", 0, 0, 0, 0},
      // No battery block: no battery, and the label as ever.
      {"{\"site\":\"North\",\"solarPanel\":{\"watts\":70}}", 70, 0, 0, 0},
      {"{}", 0, 0, 0, 0},
  };
  for (const Read &r : kReads) {
    setSettings(0, "dev:1", r.payload);
    const panelday::Settings s = panelSettingsFor("dev:1", held);
    CHECK(isSettings(s, r.labelW, r.ah, r.type, r.volts));
    if (!isSettings(s, r.labelW, r.ah, r.type, r.volts)) printf("  %s: %s\n", r.payload, settingsText(s).c_str());
  }
  const char *const kUnread[] = {nullptr,
                                 "",
                                 "{\"batteryConfig\":{\"capacityAh\":75,",
                                 "not JSON",
                                 "batteryConfig: 75 Ah",
                                 "[{\"batteryConfig\":{\"capacityAh\":75}}]",
                                 "\"75 Ah\"",
                                 "75",
                                 "null"};
  for (const char *payload : kUnread) {
    if (payload == nullptr) {
      gClientConfigCount = 0;  // none held
    } else {
      setSettings(0, "dev:1", payload);
    }
    const panelday::Settings s = panelSettingsFor("dev:1", held);
    CHECK(isSettings(s, 55, 120, BATTERY_TYPE_FLOODED, 24));
    if (!isSettings(s, 55, 120, BATTERY_TYPE_FLOODED, 24)) {
      printf("  %s: %s\n", payload == nullptr ? "(none)" : payload, settingsText(s).c_str());
    }
  }
  // Another client's settings are not this one's.
  setSettings(0, "dev:2", kFieldSettings);
  CHECK(isSettings(panelSettingsFor("dev:1", held), 55, 120, BATTERY_TYPE_FLOODED, 24));
  // No memory to read them: the read gives the four it was given to keep, wherever the memory
  // runs out, and with memory the settings' own.
  setSettings(0, "dev:1", kFieldSettings);
  int kept = 0;
  for (long works = 0; works < 40; ++works) {
    heapLeft(works, 1);
    const panelday::Settings s = panelSettingsFor("dev:1", held);
    const bool ranOut = gAlloc.failed > 0;
    heapLeft(-1);
    CHECK(ranOut ? isSettings(s, 55, 120, BATTERY_TYPE_FLOODED, 24) : isSettings(s, 70, 75, BATTERY_TYPE_AGM, 12));
    kept += ranOut ? 1 : 0;
  }
  CHECK(kept >= 2 && isSettings(panelSettingsFor("dev:1", held), 70, 75, BATTERY_TYPE_AGM, 12));

  // At a day: judged against the settings read, too big, with its email ...
  freshServer();
  setSettings(0, "dev:1", kBigSettings);
  profileReport("dev:1", 0, kTableProf, "55.5", 75);
  CHECK(isSettings(panelOf("dev:1").settings(), 70, 150, BATTERY_TYPE_AGM, 12));
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_BIG);
  CHECK_TEXT(alertsSent(), "dev:1 big");
  // ... and against the figures held while the settings cannot be read: still too big, and no
  // second email.
  int day = 1;
  for (const char *payload : kUnread) {
    if (payload == nullptr) {
      gClientConfigCount = 0;
    } else {
      setSettings(0, "dev:1", payload);
    }
    gLog.clear();
    profileReport("dev:1", day++, kTableProf, "55.5", 75);
    CHECK(isSettings(panelOf("dev:1").settings(), 70, 150, BATTERY_TYPE_AGM, 12));
    CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_BIG && !logHas("no longer looks too big", "info"));
  }
  CHECK_TEXT(alertsSent(), "dev:1 big");
  // An alarm note reads nothing: with the field's settings back, the note leaves the panel with
  // 150 Ah, and the next day takes the 75: too big ends, and the battery is on the big side.
  setSettings(0, "dev:1", kFieldSettings);
  panelNote("dev:1", kDay0 + (uint32_t)(day - 1) * kDaySec + 3600U, 27);
  CHECK(isSettings(panelOf("dev:1").settings(), 70, 150, BATTERY_TYPE_AGM, 12));
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_BIG);
  profileReport("dev:1", day++, kTableProf, "55.5", 75);
  CHECK(isSettings(panelOf("dev:1").settings(), 70, 75, BATTERY_TYPE_AGM, 12));
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_BIG_NEAR && panelOf("dev:1").owed == 0);
  CHECK(logHas("Battery of dev:1 no longer looks too big for its solar panel", "info"));
  CHECK_TEXT(alertsSent(), "dev:1 big");
  CHECK(fileOwed("dev:1") == 0 && gLiveJ == 0);
}

// (g) The seven kinds of alert email, each with its subject, in their order: a client's in the
// order of kPanelAlertOwed[] (dropping out, weak, too small, shaded, too big, barely keeps up, few
// days of backup), the battery's two with the battery's subject and the others with the solar
// panel's, the panel that barely keeps up too. Three clients owe the seven kinds between them, set
// by hand (weak and too small are never said both, nor either of them with the margin, which the
// file of panel days would not read back), and one pass sends them all.
static void testBatteryEmailKinds() {
  freshServer();
  gMillis = 1000000;
  owes("dev:1",
       panelday::OWED_DROP | panelday::OWED_WEAK | panelday::OWED_SHADE | panelday::OWED_BIG | panelday::OWED_BACKUP,
       panelday::VERDICT_WEAK | panelday::VERDICT_SHADE | panelday::VERDICT_BIG | panelday::VERDICT_BACKUP);
  owes("dev:2", panelday::OWED_SMALL | panelday::OWED_BIG | panelday::OWED_BACKUP,
       panelday::VERDICT_SMALL | panelday::VERDICT_BIG | panelday::VERDICT_BACKUP);
  owes("dev:3", panelday::OWED_BIG | panelday::OWED_MARGIN | panelday::OWED_BACKUP,
       panelday::VERDICT_BIG | panelday::VERDICT_MARGIN | panelday::VERDICT_BACKUP);
  // A day of its own for each kind of each client, so that each email's id shows whose it took.
  for (uint8_t c = 0; c < 3; ++c) {
    PanelClient *held = findPanelClient(c == 0 ? "dev:1" : (c == 1 ? "dev:2" : "dev:3"));
    for (uint8_t kind = 0; held != nullptr && kind < panelday::ALERT_KINDS; ++kind) {
      uint32_t &at = kind == 0 ? held->panel.dropAt : held->panel.verdictAt[kind - 1];
      at = at == 0 ? 0 : kDay0 + (uint32_t)(10 * c + kind) * kDaySec;
    }
  }
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK_TEXT(alertsSent(), "dev:1 drop, dev:1 weak, dev:1 shade, dev:1 big, dev:1 backup, dev:2 small, dev:2 big, "
                           "dev:2 backup, dev:3 big, dev:3 margin, dev:3 backup");
  // Each with its id: the server's, the kind's word, the client and the day that began it.
  std::string ids;
  for (const Email &email : gEmails) ids += (ids.empty() ? "" : " ") + email.id;
  std::string want;
  const struct {
    const char *word;
    int client, kind;
  } kIds[] = {{"drop", 0, 0},  {"weak", 0, 1}, {"shade", 0, 3}, {"big", 0, 4},    {"backup", 0, 6}, {"small", 1, 2},
              {"big", 1, 4},   {"backup", 1, 6}, {"big", 2, 4}, {"margin", 2, 5}, {"backup", 2, 6}};
  for (const auto &id : kIds) {
    want += (want.empty() ? "" : " ") + std::string(kServerUid) + "-" + id.word + "-dev:" +
            std::to_string(id.client + 1) + "-" +
            std::to_string((unsigned long)(kDay0 + (uint32_t)(10 * id.client + id.kind) * kDaySec));
  }
  CHECK_TEXT(ids, want);
  CHECK_TEXT(subjectsSent(), "TankAlarm Solar Panel, TankAlarm Solar Panel, TankAlarm Solar Panel, TankAlarm Battery, "
                             "TankAlarm Battery, TankAlarm Solar Panel, TankAlarm Battery, TankAlarm Battery, "
                             "TankAlarm Battery, TankAlarm Solar Panel, TankAlarm Battery");
  // The battery's words: too big with the figures of the settings, the others without theirs.
  CHECK(gEmails.size() == 11);
  if (gEmails.size() == 11) {
    CHECK(startsWith(gEmails[3].message, "dev:1: the battery (150 Ah) is too big for the solar panel (rated 70 W): "
                                         "about 3.7 A at a clear noon, C/40, "));
    CHECK_TEXT(gEmails[9].message, "dev:3: the solar panel barely keeps up with the site's use");
    CHECK_TEXT(gEmails[4].message, "dev:1: the battery holds few days of the site's use");
  }
  CHECK(panelOf("dev:1").owed == 0 && panelOf("dev:2").owed == 0 && panelOf("dev:3").owed == 0);
  CHECK(fileOwed("dev:1") == 0 && fileOwed("dev:2") == 0 && fileOwed("dev:3") == 0);
  CHECK(PANEL_ALERT_KINDS == 7 && gLiveJ == 0);
}

// An alert email of a verdict keeps one id over its tries and over a restart, as that of the
// dropping out does (testOwedAlertKeepsItsId()): the server's id, the kind's word, the client and
// the end of the day that began the verdict (panelday::ClientPanel::alertAt()), which the file of
// panel days holds. A verdict that ends and begins again is another alert, with the day that began
// it again. (Before, a verdict's email had no id of its own, and the bridge sent again an email
// whose note the Notecard took when the answer was lost.)
static void testVerdictAlertKeepsItsId() {
  const std::string want = std::string(kServerUid) + "-big-dev:1-" + std::to_string((unsigned long)kDay0);
  // Too big from the first day. Both tries of the note.add reach the Notecard and neither answer
  // comes back: owed, and the retry five minutes on has the same id. The next day keeps the day
  // that began it.
  freshServer();
  gMillis = 500000;
  setSettings(0, "dev:1", kBigSettings);
  gCardReplies = {CARD_LOST, CARD_LOST};
  profileReport("dev:1", 0, kTableProf, "55.5", 75);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_BIG && panelOf("dev:1").owed == panelday::OWED_BIG);
  CHECK(panelOf("dev:1").alertAt(4) == kDay0);
  CHECK(gEmails.size() == 2 && gEmails[0].id == want && gEmails[1].id == want);
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 3 && panelOf("dev:1").owed == 0 && gEmails[2].id == want);
  profileReport("dev:1", 1, kTableProf, "55.5", 75);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_BIG && panelOf("dev:1").alertAt(4) == kDay0);
  // The field's 75 Ah end it (on the big side, a quiet note), and the 150 Ah begin it again: another
  // email, with the day that began it again.
  setSettings(0, "dev:1", kFieldSettings);
  profileReport("dev:1", 2, kTableProf, "55.5", 75);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_BIG_NEAR && panelOf("dev:1").alertAt(4) == 0);
  setSettings(0, "dev:1", kBigSettings);
  profileReport("dev:1", 3, kTableProf, "55.5", 75);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_BIG && panelOf("dev:1").alertAt(4) == kDay0 + 3UL * kDaySec);
  CHECK(gEmails.size() == 4 && gEmails[3].id == std::string(kServerUid) + "-big-dev:1-" +
                                                    std::to_string((unsigned long)(kDay0 + 3UL * kDaySec)));
  CHECK_TEXT(alertsSent(), "dev:1 big, dev:1 big, dev:1 big, dev:1 big");  // the two lost tries among them

  // A restart while the email is owed, after the Notecard took a try and lost its answer: the
  // file has the day that began the verdict, and the retry after the restart has the same id.
  freshServer();
  gMillis = 500000;
  setSettings(0, "dev:1", kBigSettings);
  gCardReplies = {CARD_LOST, CARD_ERR};
  profileReport("dev:1", 0, kTableProf, "55.5", 75);
  CHECK(gEmails.size() == 1 && panelOf("dev:1").owed == panelday::OWED_BIG);
  restartServer({"dev:1"});
  CHECK(panelOf("dev:1").owed == panelday::OWED_BIG && panelOf("dev:1").alertAt(4) == kDay0);
  gMillis = 300000;
  retryOwedPanelAlerts();
  CHECK(gEmails.size() == 2 && panelOf("dev:1").owed == 0);
  CHECK(gEmails.size() == 2 && gEmails[1].id == gEmails[0].id && gEmails[1].id == want);

  // Weak from real reports, at the third day read: its own word and day.
  freshServer();
  setSettings(0, "dev:1", kLabel70);
  for (int d = 0; d < 3; ++d) profileReport("dev:1", d, kHillProf, "18.1", 111);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_WEAK && panelOf("dev:1").alertAt(1) == kDay0 + 2UL * kDaySec);
  CHECK(gEmails.size() == 1 && gEmails[0].id == std::string(kServerUid) + "-weak-dev:1-" +
                                                    std::to_string((unsigned long)(kDay0 + 2UL * kDaySec)));

  // The longest ids the server keeps, of 47 characters each, the longest words (the margin's and
  // the backup's) and a day's end of 10 digits: the id has them whole, 113 characters.
  freshServer();
  gMillis = 1000000;
  strcpy(gServerUid, "dev:8600000000009990000000000000000000000000000");
  const char *const longest = "dev:8600000000000010000000000000000000000000000";
  CHECK(strlen(gServerUid) == 47 && strlen(longest) == 47);
  owes(longest, panelday::OWED_MARGIN | panelday::OWED_BACKUP,
       panelday::VERDICT_BIG | panelday::VERDICT_MARGIN | panelday::VERDICT_BACKUP);
  gMillis += 300000;
  retryOwedPanelAlerts();
  const std::string day = std::to_string((unsigned long)kDay0);
  CHECK_TEXT(alertsSent(), std::string(longest) + " margin, " + longest + " backup");
  CHECK(gEmails.size() == 2 && gEmails[0].id == std::string(gServerUid) + "-margin-" + longest + "-" + day);
  CHECK(gEmails.size() == 2 && gEmails[1].id == std::string(gServerUid) + "-backup-" + longest + "-" + day);
  CHECK(gEmails.size() == 2 && gEmails[0].id.size() == 113 && gEmails[1].id.size() == 113);
}

// Every kind of alert email waits for the server's device UID, as the dropping-out one does
// (testOwedAlertWaitsForServerUid()): while the server has none, the first email that a try would
// send has the Notecard asked again, and waits as one that was not sent, as the email refused. Its
// id never has "server" in the UID's place. (Before, an email tried while the server had no UID had
// "server" in its id, and a try after a restart that had the UID another id: the bridge would send
// the email again.)
static void testVerdictAlertWaitsForServerUid() {
  // A battery's email at the pass after its report, on a server that started without the UID: it
  // waits, with the battery's serial line, and stays owed, in the file of panel days too. The try
  // holds the client's emails back 5 minutes, and the wait holds the passes back as a refusal does.
  freshServer();
  gServerUid[0] = '\0';
  gHubDevice.clear();
  gVersionDevice.clear();
  gMillis = 1000000;
  setSettings(0, "dev:1", kBigSettings);
  gSerial.clear();
  profileReport("dev:1", 0, kTableProf, "55.5", 75);
  CHECK(panelOf("dev:1").owed == panelday::OWED_BIG && fileOwed("dev:1") == panelday::OWED_BIG);
  CHECK(gEmailTries.empty() && gUidLookups == 2 && gServerUid[0] == '\0');
  CHECK(countOf(gSerial, "Battery alert for dev:1 waits for this server's device UID, trying again in 5 minutes\n") ==
        1);
  CHECK(findPanelClient("dev:1") != nullptr && findPanelClient("dev:1")->alertTryMillis == 1000000);
  // A pass 5 minutes on asks again and waits again, and no pass follows for 5 minutes. Then
  // card.version gives the UID (hub.get still none): the pass 5 minutes on sends the email, with
  // the UID in its id. Each lookup kicks the watchdog before each request and after the last, as
  // the dropping-out email's does, and each email is followed by a kick
  // (testWatchdogKickedAfterAlertEmail()).
  gMillis += 300000;
  gCardTrace.clear();
  retryOwedPanelAlerts();
  CHECK(gEmailTries.empty() && gUidLookups == 4 && gPanelAlertRefused);
  CHECK_TEXT(gCardTrace, "kick hub.get kick card.version kick ");
  gVersionDevice = kServerUid;
  gMillis += 299999;
  retryOwedPanelAlerts();
  CHECK(gEmailTries.empty() && gUidLookups == 4);
  gMillis += 1;
  gCardTrace.clear();
  retryOwedPanelAlerts();
  CHECK(gUidLookups == 6 && strcmp(gServerUid, kServerUid) == 0);
  CHECK_TEXT(gCardTrace, "kick hub.get kick card.version kick kick note.add kick ");
  CHECK(gEmails.size() == 1 &&
        gEmails[0].id == std::string(kServerUid) + "-big-dev:1-" + std::to_string((unsigned long)kDay0));
  CHECK(panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0);

  // A pass's wait, at dev:1's too big email, the first in its turn, moves the turn to the email
  // after it, as a refusal does: the pass tries none of dev:2's two emails, though they are due.
  // Once hub.get gives the UID, one lookup serves the whole pass: dev:2's two emails, then dev:1's.
  freshServer();
  gMillis = 2000000;
  owes("dev:1", panelday::OWED_BIG, panelday::VERDICT_BIG);
  owes("dev:2", panelday::OWED_DROP | panelday::OWED_WEAK, panelday::VERDICT_WEAK);
  gServerUid[0] = '\0';
  gHubDevice.clear();
  gVersionDevice.clear();
  gSerial.clear();
  gCardTrace.clear();
  retryOwedPanelAlerts();
  CHECK_TEXT(gCardTrace, "kick hub.get kick card.version kick ");
  CHECK(gEmailTries.empty() && gUidLookups == 2 && gPanelAlertRefused && turnAt(0, 5));
  CHECK(countOf(gSerial, "Battery alert for dev:1 waits for this server's device UID, trying again in 5 minutes\n") ==
        1);
  CHECK(gSerial.find("dev:2") == std::string::npos);
  CHECK(findPanelClient("dev:1") != nullptr && findPanelClient("dev:1")->alertTryMillis == gMillis);
  gHubDevice = kServerUid;
  gMillis += 300000;
  gCardTrace.clear();
  retryOwedPanelAlerts();
  CHECK(gUidLookups == 3 && strcmp(gServerUid, kServerUid) == 0);
  CHECK_TEXT(alertsSent(), "dev:2 drop, dev:2 weak, dev:1 big");
  CHECK_TEXT(gCardTrace, "kick hub.get kick kick note.add kick kick note.add kick kick note.add kick ");
  std::string ids;
  for (const Email &email : gEmails) ids += (ids.empty() ? "" : " ") + email.id.substr(0, email.id.rfind('-'));
  CHECK_TEXT(ids, std::string(kServerUid) + "-drop-dev:2 " + kServerUid + "-weak-dev:2 " + kServerUid + "-big-dev:1");
  CHECK(panelOf("dev:1").owed == 0 && panelOf("dev:2").owed == 0 && gLiveJ == 0);

  // An email that waits for its client's next day, as a figure that its verdict reads has changed
  // (testOwedEmailWaitsForChangedSettings()), is not one that a try would send: the Notecard is not
  // asked, and the pass is no refusal. dev:1 owes the battery's too big email with 150 Ah, and its
  // settings have the field's 75 Ah now.
  freshServer();
  gMillis = 1000000;
  owes("dev:1", panelday::OWED_BIG, panelday::VERDICT_BIG);
  setSettings(0, "dev:1", kFieldSettings);
  gServerUid[0] = '\0';
  gHubDevice.clear();
  gVersionDevice.clear();
  gMillis += 300000;
  gCardTrace.clear();
  retryOwedPanelAlerts();
  CHECK(gEmailTries.empty() && gUidLookups == 0 && !gPanelAlertRefused && panelOf("dev:1").owed == panelday::OWED_BIG);
  CHECK_TEXT(gCardTrace, "");
}

// (h) The turns over the battery's kinds: a refusal moves the turn to the kind after the refused
// email, at kinds 4 and 5 to the same client's next kind, and at its last kind, 6, to the next
// client's first. dev:1 owes the battery's three (too big, barely keeps up, few days of backup)
// and dev:2 its dropping-out email; the Notecard refuses one of dev:1's. The pass after the
// refusal begins after it and ends with it. The serial line names a battery's alert as the
// battery's, and the panel that barely keeps up as the solar panel's.
static void testBatteryEmailTurns() {
  struct Way {
    const char *refusing;                // the words of the email that the Notecard refuses
    uint8_t refused;                     // its OWED_ bit
    const char *firstPass, *secondPass;  // what each pass tried
    const char *sent;                    // what was sent after the two
    uint8_t turnClient, turnKind;        // the turn after each
    const char *serial;                  // the line of the refusal
  };
  const Way kWays[] = {
      {"dev:1: the battery (150 Ah) is too big", panelday::OWED_BIG, "dev:1 big",
       "dev:1 margin, dev:1 backup, dev:2 drop, dev:1 big", "dev:1 margin, dev:1 backup, dev:2 drop", 0, 5,
       "Battery alert for dev:1 not sent, trying again in 5 minutes\n"},
      {"dev:1: the solar panel barely keeps up", panelday::OWED_MARGIN, "dev:1 big, dev:1 margin",
       "dev:1 backup, dev:2 drop, dev:1 margin", "dev:1 big, dev:1 backup, dev:2 drop", 0, 6,
       "Solar panel alert for dev:1 not sent, trying again in 5 minutes\n"},
      {"dev:1: the battery holds few days", panelday::OWED_BACKUP, "dev:1 big, dev:1 margin, dev:1 backup",
       "dev:2 drop, dev:1 backup", "dev:1 big, dev:1 margin, dev:2 drop", 1, 0,
       "Battery alert for dev:1 not sent, trying again in 5 minutes\n"},
  };
  for (const Way &way : kWays) {
    freshServer();
    gMillis = 1000000;
    owes("dev:1", panelday::OWED_BIG | panelday::OWED_MARGIN | panelday::OWED_BACKUP,
         panelday::VERDICT_BIG | panelday::VERDICT_MARGIN | panelday::VERDICT_BACKUP);
    owes("dev:2", panelday::OWED_DROP, 0);
    gCardRefusing = way.refusing;
    gMillis += 300000;
    size_t from = gEmailTries.size();
    gSerial.clear();
    retryOwedPanelAlerts();
    CHECK_TEXT(alertsTriedSince(from), way.firstPass);
    CHECK(turnAt(way.turnClient, way.turnKind));
    CHECK(countOf(gSerial, way.serial) == 1 && countOf(gSerial, " not sent, trying again") == 1);
    gMillis += 300000;
    from = gEmailTries.size();
    retryOwedPanelAlerts();
    CHECK_TEXT(alertsTriedSince(from), way.secondPass);
    CHECK(turnAt(way.turnClient, way.turnKind));
    CHECK_TEXT(alertsSent(), way.sent);
    CHECK(panelOf("dev:1").owed == way.refused && fileOwed("dev:1") == way.refused);
    CHECK(panelOf("dev:2").owed == 0 && fileOwed("dev:2") == 0);
  }
  // dev:2's last kind refused: the turn is one past the end of the table, which is the first
  // client's first email.
  freshServer();
  gMillis = 1000000;
  owes("dev:1", panelday::OWED_DROP, 0);
  owes("dev:2", panelday::OWED_BACKUP, panelday::VERDICT_BACKUP);
  gCardRefusing = "dev:2: the battery holds few days";
  gMillis += 300000;
  size_t from = gEmailTries.size();
  retryOwedPanelAlerts();
  CHECK_TEXT(alertsTriedSince(from), "dev:1 drop, dev:2 backup");
  CHECK(turnAt(2, 0));
  owes("dev:1", panelday::OWED_WEAK, panelday::VERDICT_WEAK);
  gMillis += 300000;
  from = gEmailTries.size();
  retryOwedPanelAlerts();
  CHECK_TEXT(alertsTriedSince(from), "dev:1 weak, dev:2 backup");
  CHECK(turnAt(2, 0) && gLiveJ == 0);
}

// (i) The battery's alerts from real reports: the KC70 (70 W) on 150 Ah of AGM at 12 V, at a site
// that takes 300 Wh a day from the charger's LOAD output. Too big from the first day (C/40); from
// the third day measured, the panel's best sunny day on which the battery took all it gave, 99 Wh,
// covers 0.3 days of the site's use (its 300 Wh and the charger's own 10), and the battery's 900
// usable Wh last 2.9 days of it. The serial log tells each as it begins, and the day's line gives
// the LOAD's energy. The Notecard refuses every email: the three stay owed, in the file too, over
// a restart, and go out with their subjects and figures once it takes them. The site page's badge
// gives the battery's capacity, the site's use and the days the battery lasts. The battery block
// then goes from the settings: the three end, each with its line.
static void testBatteryAlertsFromReports() {
  freshServer();
  setSettings(0, "dev:1", kBigSettings);
  gCardRefusing = "TankAlarm";  // in every email's subject
  gMillis = 1000000;
  useReport("dev:1", 0, kHillProf, "55.5", 99, 300);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_BIG && panelOf("dev:1").owed == panelday::OWED_BIG);
  CHECK(logHas("Battery of dev:1 looks too big for its solar panel: about 3.7 A at a clear noon, C/40", "warn"));
  CHECK(gSerial.find("Panel day from dev:1: sun for 829 of 1440 min, 19.2 V at most, 54.9 W at best, LOAD 300 Wh\n") !=
        std::string::npos);
  useReport("dev:1", 1, kHillProf, "55.5", 99, 300);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_BIG);
  useReport("dev:1", 2, kHillProf, "55.5", 99, 300);
  const uint8_t kThree = panelday::OWED_BIG | panelday::OWED_MARGIN | panelday::OWED_BACKUP;
  CHECK(panelOf("dev:1").verdicts == (panelday::VERDICT_BIG | panelday::VERDICT_MARGIN | panelday::VERDICT_BACKUP));
  CHECK(panelOf("dev:1").owed == kThree && fileOwed("dev:1") == kThree);
  CHECK(logHas("Solar panel of dev:1 barely keeps up: its best sunny day on which the battery took all it gave covered "
               "0.3 days' use",
               "warn"));
  CHECK(logHas("Battery of dev:1 lasts only 2.9 days of the site's use", "warn"));
  // The pass after the first report tried its email, and was refused: the reports after it came in
  // the pause after that refusal, in which no pass tries any.
  CHECK(countOf(gSerial, "Battery alert for dev:1 not sent, trying again in 5 minutes\n") == 1);
  CHECK(gEmails.empty());
  // The badge: the backup is the status, with its words and figures.
  const std::string page = pageJson("dev:1");
  CHECK(page.find("\"st\":\"backup\"") != std::string::npos && page.find("\"vd\":104,") != std::string::npos);
  CHECK(page.find("\"pk\":55.5,\"lbl\":70,\"bah\":150,\"use\":310,\"bk\":2.9}") != std::string::npos);
  if (page.find("\"bah\":150,\"use\":310,\"bk\":2.9}") == std::string::npos) printf("  page: %s\n", page.c_str());
  // Over a restart.
  const panelday::ClientPanel before = panelOf("dev:1");
  restartServer({});
  CHECK(samePanel(panelOf("dev:1"), before) && panelOf("dev:1").owed == kThree);
  gCardRefusing.clear();
  gMillis += 300000;
  retryOwedPanelAlerts();
  CHECK_TEXT(alertsSent(), "dev:1 big, dev:1 margin, dev:1 backup");
  CHECK_TEXT(subjectsSent(), "TankAlarm Battery, TankAlarm Solar Panel, TankAlarm Battery");
  CHECK(gEmails.size() == 3);
  if (gEmails.size() == 3) {
    CHECK(startsWith(gEmails[0].message,
                     "dev:1: the battery (150 Ah) is too big for the solar panel (rated 70 W): about 3.7 A at a clear "
                     "noon, C/40, under the C/20 a lead-acid battery needs to fill. "));
    CHECK(startsWith(gEmails[1].message,
                     "dev:1: the panel's best sunny day of the last two weeks on which the battery took all it gave "
                     "covered only 0.3 days of the site's use: 99 Wh, against 310 Wh a day. On 3 of the 3 sunny days"));
    CHECK(startsWith(gEmails[2].message, "dev:1: the battery (150 Ah) lasts only 2.9 days of the site's use (310 Wh a "
                                         "day) on half its charge. "));
  }
  CHECK(panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0);
  // The battery block goes from the settings: no battery, and the three end at the next day.
  setSettings(0, "dev:1", "{\"solarPanel\":{\"watts\":70}}");
  gLog.clear();
  useReport("dev:1", 3, kHillProf, "55.5", 99, 300);
  CHECK(panelOf("dev:1").verdicts == 0 && panelOf("dev:1").owed == 0);
  CHECK(logHas("Battery of dev:1 no longer looks too big for its solar panel", "info"));
  CHECK(logHas("Solar panel of dev:1 is no longer said to barely keep up", "info"));
  CHECK(logHas("Battery of dev:1 no longer looks short of backup", "info"));
  CHECK(gLog.size() == 3);
  // Without a voltage the use is not reckoned: the badge has the label alone.
  CHECK(pageJson("dev:1").find("\"lbl\":70}") != std::string::npos);
  // A day without the LOAD's figure has none in its line. (A day on which the battery was full by
  // mid-morning: a fifth day of the last week on which it took all the panel gave would say that
  // the panel looks too small, against its label.)
  gSerial.clear();
  profileReport("dev:1", 4, kTableProf, "55.5", 75);
  CHECK(gSerial.find("Panel day from dev:1: sun for 829 of 1440 min, 19.2 V at most, 54.9 W at best\n") !=
        std::string::npos);
  CHECK_TEXT(alertsSent(), "dev:1 big, dev:1 margin, dev:1 backup");
  CHECK(gLiveJ == 0);
}

// (A1) The margin of an unchanged site through days that show nothing of its harvest (the second
// reading's flap): the field's settings, 60 Wh a day on the LOAD output (70 with the charger's
// own), and clear days on which the battery took all the panel gave (150 Wh: 2.1 days of the
// use), with overcast days between (20 W at best: no sunny day). The figure never moves, so the
// margin is said once, with one email and one line in the serial log, however the clear days fall:
// on days 0, 1, 14 and 16, where day 15 holds a single harvest day, and on days 0 and 1 alone,
// where from day 15 none is held. Then the site page, the daily email and the email that is still
// owed say it without a figure, never one of 0.0 days. Days on which the battery filled end it,
// once. (Before, the margin ended at day 15 and began again at day 16, with a second email, or
// ended at day 14 where no clear day followed.)
static const char *const kOvercastProf = "................0111234589854321110.............";
static void testVerifierMarginFlap() {
  const char *const kBegan =
      "Solar panel of dev:1 barely keeps up: its best sunny day on which the battery took all it gave covered "
      "2.1 days' use";
  const char *const kEnded = "Solar panel of dev:1 is no longer said to barely keep up";
  const char *const kNote =
      "the battery (75 Ah) is on the big side for the solar panel (rated 70 W): about 3.7 A at a clear noon, C/20; a "
      "lead-acid battery fills well with C/12 (6.3 A) or more";
  const char *const kWords = "the solar panel barely keeps up with the site's use";
  const char *const kFigure =
      "the panel's best sunny day of the last two weeks on which the battery took all it gave covered only 2.1 days "
      "of the site's use: 150 Wh, against 70 Wh a day";
  for (int run = 0; run < 2; ++run) {
    freshServer();
    setSettings(0, "dev:1", kFieldSettings);
    gMillis = 1000000;
    // In the second run the Notecard takes no email until day 15's report is in: the margin's
    // email is still owed then, and is built while no harvest day is held.
    gCardRefusing = run == 1 ? "TankAlarm" : "";
    size_t began = 0;
    size_t ended = 0;
    for (int d = 0; d < 20; ++d) {
      gLog.clear();
      const bool clear = d < 2 || (run == 0 && (d == 14 || d == 16));
      if (clear) {
        useReport("dev:1", d, kHillProf, "55.5", 150, 60);
      } else {
        useReport("dev:1", d, kOvercastProf, "20.0", 50, 60, 638);
      }
      began += logHas(kBegan, "warn") ? 1U : 0U;
      ended += logHas(kEnded, "info") ? 1U : 0U;
      const panelday::ClientPanel &panel = panelOf("dev:1");
      CHECK(panel.verdicts == (d >= 2 ? (panelday::VERDICT_BIG_NEAR | panelday::VERDICT_MARGIN)
                                      : panelday::VERDICT_BIG_NEAR));
      const std::string page = pageJson("dev:1");
      CHECK(page.find(d >= 2 ? "{\"pan\":{\"st\":\"margin\"," : "{\"pan\":{\"st\":\"ok\",") == 0);
      CHECK(page.find("0.0 days") == std::string::npos);
      if (d == 15) {
        const panelday::Reading r = panelday::readDays(panel.strip, panel.labelW);
        CHECK(r.harvestDays == (run == 0 ? 1U : 0U) && r.sunnyDays == (run == 0 ? 1U : 0U));
        const std::string text = std::string(run == 0 ? kFigure : kWords);
        // The best half hour of the days held: day 14's. Of overcast days alone, none of them a
        // working day, none.
        const std::string best = run == 0 ? ",\"pk\":55.5" : "";
        CHECK(page.find("\"vd\":48,\"txt\":\"" + std::string(kNote) + "; " + text + "\"" + best +
                        ",\"lbl\":70,\"bah\":75,\"use\":70,\"bk\":6.4}}") != std::string::npos);
        if (page.find(text) == std::string::npos) printf("  page: %s\n", page.c_str());
        const double now = (double)(kDay0 + 15UL * kDaySec) + 3600.0;
        CHECK_TEXT(emailLines(now), "{\"panels\":[{\"client\":\"dev:1\",\"text\":\"" + text + "\"}]}");
      }
      if (run == 1 && d == 15) {
        CHECK(gEmails.empty() && panel.owed == panelday::OWED_MARGIN && fileOwed("dev:1") == panelday::OWED_MARGIN);
        gCardRefusing.clear();
        gMillis += 300000;
        retryOwedPanelAlerts();
        CHECK(gEmails.size() == 1);
        if (gEmails.size() == 1) CHECK_TEXT(gEmails[0].message, "dev:1: " + std::string(kWords));
        CHECK(panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0);
      }
      gMillis += 86400000UL;
    }
    CHECK_TEXT(subjectsSent(), "TankAlarm Solar Panel");
    CHECK_TEXT(alertsSent(), "dev:1 margin");
    if (run == 0 && gEmails.size() == 1) {
      CHECK(startsWith(gEmails[0].message, "dev:1: " + std::string(kFigure) + ". On 2 of the 2 sunny days"));
    }
    CHECK(began == 1 && ended == 0);
    if (began != 1 || ended != 0) printf("  run %d: began %zu, ended %zu\n", run, began, ended);
    // Then the battery fills on sunny days. The margin ends once its harvest days make up less than
    // a quarter of the sunny days, with two or more on which the battery filled: at the seventh such
    // day in the first run, as days 14 and 16 are still held (2 of 9), and at the second in the
    // second (none of 2). The first day leaves it as it was.
    const int last = run == 0 ? 26 : 21;
    for (int d = 20; d <= last; ++d) {
      gLog.clear();
      useReport("dev:1", d, kTableProf, "55.5", 75, 60);
      ended += logHas(kEnded, "info") ? 1U : 0U;
      CHECK(panelOf("dev:1").verdicts ==
            (d < last ? (panelday::VERDICT_BIG_NEAR | panelday::VERDICT_MARGIN) : panelday::VERDICT_BIG_NEAR));
    }
    CHECK(ended == 1 && gLog.size() == 1 && panelOf("dev:1").owed == 0);
    CHECK(pageJson("dev:1").find("{\"pan\":{\"st\":\"ok\",") == 0);
    CHECK_TEXT(emailLines((double)(kDay0 + (uint32_t)last * kDaySec) + 3600.0), "null");
    CHECK_TEXT(alertsSent(), "dev:1 margin");
  }
  CHECK(gLiveJ == 0);
}

// (A2) The backup at the charger's low voltage disconnect (the second reading's R02): the field's
// panel and battery (70 W on 75 Ah of AGM at 12 V), with 150 Wh a day from the LOAD output, 160
// with the charger's own: 2.8 days of backup. From day 3 the disconnect cuts the client off every
// night, and each report covers 14 hours, with 84 Wh in them (144 a day: 2.9 days), too short to
// judge. The backup stays said through three weeks of them, with its badge and the daily email's
// line, and once the battery is back nothing begins anew: one "TankAlarm Battery" email, and one
// line in the serial log as it begins, none as it ends. (Before, it ended at day 9, when no whole
// day was left in the week, and began again at day 26 with a second email.) From day 9 the days
// cut short hold it alone, without judging it: the page gives their use without the days of
// backup, and the daily email's line the backup's words without a figure.
static void testVerifierBackupAtDisconnect() {
  const char *const kBegan = "Battery of dev:1 lasts only 2.8 days of the site's use";
  const char *const kEnded = "Battery of dev:1 no longer looks short of backup";
  freshServer();
  setSettings(0, "dev:1", kFieldSettings);
  gMillis = 1000000;
  size_t began = 0;
  size_t ended = 0;
  for (int d = 0; d < 28; ++d) {
    gLog.clear();
    const bool cut = d >= 3 && d < 24;
    const uint32_t end = kDay0 + (uint32_t)d * kDaySec;
    dailyReport("dev:1", "", end, cut ? 350 : 600, cut ? 840 : 1440, cut ? ",\"use\":84" : ",\"use\":150");
    began += logHas(kBegan, "warn") ? 1U : 0U;
    ended += logHas(kEnded, "info") ? 1U : 0U;
    const panelday::ClientPanel &panel = panelOf("dev:1");
    CHECK(panel.verdicts == (d >= 2 ? (panelday::VERDICT_BIG_NEAR | panelday::VERDICT_BACKUP)
                                    : panelday::VERDICT_BIG_NEAR));
    if (d < 2) {
      gMillis += 86400000UL;
      continue;
    }
    // The whole days give the figure while the week holds one of them.
    const bool whole = d < 9 || d >= 24;
    const std::string page = pageJson("dev:1");
    CHECK(page.find("{\"pan\":{\"st\":\"backup\",") == 0);
    const char *const figures = whole ? "\"lbl\":70,\"bah\":75,\"use\":160,\"bk\":2.8}}"
                                      : "\"lbl\":70,\"bah\":75,\"use\":154}}";
    CHECK(page.find(figures) != std::string::npos);
    if (page.find(figures) == std::string::npos) printf("  day %d: %s\n", d, page.c_str());
    CHECK_TEXT(emailLines((double)end + 3600.0),
               std::string("{\"panels\":[{\"client\":\"dev:1\",\"text\":\"the battery ") +
                   (whole ? "(75 Ah) lasts only 2.8 days of the site's use (160 Wh a day) on half its charge"
                          : "holds few days of the site's use") +
                   "\"}]}");
    gMillis += 86400000UL;
  }
  CHECK(began == 1 && ended == 0);
  if (began != 1 || ended != 0) printf("  began %zu, ended %zu\n", began, ended);
  CHECK_TEXT(subjectsSent(), "TankAlarm Battery");
  CHECK_TEXT(alertsSent(), "dev:1 backup");
  CHECK(panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0);
  CHECK(gLiveJ == 0);
}

// (E3) The same with a light on the LOAD output that draws most at night, which the days cut
// short leave out: their 14 hours carry 50 Wh (86 a day, 96 with the charger's own: 4.6 days, over
// the backup's line and its band). Read from them alone, that use would end the backup while the
// battery is flat, and the whole days after it would begin it again with a second email. They
// hold it and never end it: one "TankAlarm Battery" email, one line in the serial log as it
// begins and none as it ends, and while they hold it alone the page gives their use without days
// of backup, and the daily email's line the backup's words without a figure. (Before, it ended at
// day 9, and began again at day 26 with a second email.)
static void testVerifierBackupAtLowNights() {
  const char *const kBegan = "Battery of dev:1 lasts only 2.8 days of the site's use";
  const char *const kEnded = "Battery of dev:1 no longer looks short of backup";
  freshServer();
  setSettings(0, "dev:1", kFieldSettings);
  gMillis = 1000000;
  size_t began = 0;
  size_t ended = 0;
  bool held = true;
  for (int d = 0; d < 28; ++d) {
    gLog.clear();
    const bool cut = d >= 3 && d < 24;
    const uint32_t end = kDay0 + (uint32_t)d * kDaySec;
    dailyReport("dev:1", "", end, cut ? 350 : 600, cut ? 840 : 1440, cut ? ",\"use\":50" : ",\"use\":150");
    began += logHas(kBegan, "warn") ? 1U : 0U;
    ended += logHas(kEnded, "info") ? 1U : 0U;
    held = held && panelOf("dev:1").verdicts == (d >= 2 ? (panelday::VERDICT_BIG_NEAR | panelday::VERDICT_BACKUP)
                                                         : panelday::VERDICT_BIG_NEAR);
    if (d >= 9 && d < 24) {
      const std::string page = pageJson("dev:1");
      CHECK(page.find("{\"pan\":{\"st\":\"backup\",") == 0 &&
            page.find("\"lbl\":70,\"bah\":75,\"use\":96}}") != std::string::npos);
      if (page.find("\"use\":96}}") == std::string::npos) printf("  day %d: %s\n", d, page.c_str());
      CHECK_TEXT(emailLines((double)end + 3600.0),
                 "{\"panels\":[{\"client\":\"dev:1\",\"text\":\"the battery holds few days of the site's use\"}]}");
    }
    gMillis += 86400000UL;
  }
  CHECK(held && began == 1 && ended == 0);
  if (!held || began != 1 || ended != 0) printf("  low nights: held %d, began %zu, ended %zu\n", held, began, ended);
  CHECK(pageJson("dev:1").find("\"lbl\":70,\"bah\":75,\"use\":160,\"bk\":2.8}}") != std::string::npos);
  CHECK_TEXT(subjectsSent(), "TankAlarm Battery");
  CHECK_TEXT(alertsSent(), "dev:1 backup");
  CHECK(panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0);
  CHECK(gLiveJ == 0);
}

// (E3) Weak held through a fortnight of snow, as testVerifierSnowFortnight() holds too small:
// three days at 18.1 W at their best against the rated 70 W say that the panel looks weak, then
// fourteen daily reports come with snow on the panel, so that no day held is read, then the same
// weak days again. Days with nothing to read neither begin weak nor end it: it is held through
// the snow, the site page gives its words without a figure of no day (no 0.0 W in 0 days, and no
// best half hour), the file keeps its line, and its email goes out once. (Before, the fourteenth
// report of snow ended it, and the third weak day after said it again, with a second email.)
static void testVerifierWeakSnowFortnight() {
  freshServer();
  setSettings(0, "dev:1", kLabel70);
  int d = 0;
  for (; d < 3; ++d) profileReport("dev:1", d, kHillProf, "18.1", 111, 600);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_WEAK);
  CHECK(logHas("Solar panel of dev:1 looks weak: its best half hour in 3 days gave 18.1 W, under half its rated 70 W",
               "warn"));
  CHECK_TEXT(alertsSent(), "dev:1 weak");
  gLog.clear();
  bool held = true;
  for (int i = 0; i < 14; ++i, ++d) {
    verifierSnowDay("dev:1", d, 24u * (unsigned)i + 26u);
    held = held && panelOf("dev:1").verdicts == panelday::VERDICT_WEAK;
  }
  CHECK(held && !logHas("no longer looks weak", "info"));
  CHECK(panelday::readDays(panelOf("dev:1").strip, 70).profiledDays == 0);
  // The site page: no steady sun, with the words of what is held, and no best half hour.
  const std::string page = pageJson("dev:1");
  CHECK(page.find("\"st\":\"noSun\"") != std::string::npos && page.find("\"vd\":1,") != std::string::npos);
  CHECK(page.find("\"txt\":\"the solar panel looks weak: its best half hour was about half its rated 70 W or less "
                  "when last seen, and no day since has shown half of it\"") != std::string::npos);
  CHECK(page.find("\"pk\":") == std::string::npos && page.find("0.0 W") == std::string::npos);
  if (page.find("\"vd\":1,") == std::string::npos) printf("  page: %s\n", page.c_str());
  // The file's line is read back after a restart.
  restartServer({"dev:1"});
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_WEAK && panelOf("dev:1").owed == 0);
  for (int i = 0; i < 6; ++i, ++d) {
    profileReport("dev:1", d, kHillProf, "18.1", 111, 600);
    held = held && panelOf("dev:1").verdicts == panelday::VERDICT_WEAK &&
           pageJson("dev:1").find("\"st\":\"weak\"") != std::string::npos;
  }
  CHECK(held);
  CHECK_TEXT(alertsSent(), "dev:1 weak");
  CHECK_TEXT(subjectsSent(), "TankAlarm Solar Panel");
  CHECK(!logHas("no longer looks weak", "info") && !logHas("looks weak", "warn"));
  // The figure is back with the days read.
  CHECK(pageJson("dev:1").find("\"txt\":\"the solar panel looks weak: its best half hour in 6 days gave 18.1 W, under "
                               "half its rated 70 W\",\"pk\":18.1,\"lbl\":70}") != std::string::npos);
}

// (E3) Weak owed through a fortnight of snow (its email refused), and the rated power changed in
// the settings meanwhile, as the weak email asks a person to check it. With no day read, nothing
// judges the panel against a lower rated power: one panel of 35 W in the place of two, of which
// the panel's 18.1 W is over half. The email waits for the next report (the second reading's R12),
// which takes weak back: no email, and the serial log's line that it no longer looks weak. A
// higher rated power keeps it said, as what the days showed is less of it: four panels of 35 W,
// and its email goes out at that report with the new figure (what days read of new panels do to
// it: testWeakSaidBeforeAddedPanel()). (Before, 35 W kept it said too, and the email went out to
// say that the panel gave under half of 35 W.)
static void testVerifierWeakRatedPowerChangedInSnow() {
  for (int way = 0; way < 2; ++way) {
    freshServer();
    setSettings(0, "dev:1", kLabel70);
    gMillis = 1000000;
    gCardRefusing = "the solar panel";
    int d = 0;
    for (; d < 3; ++d) profileReport("dev:1", d, kHillProf, "18.1", 111, 600);
    for (int i = 0; i < 14; ++i, ++d) verifierSnowDay("dev:1", d, 24u * (unsigned)i + 26u);
    CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_WEAK && panelOf("dev:1").owed == panelday::OWED_WEAK);
    CHECK(panelday::readDays(panelOf("dev:1").strip, 70).profiledDays == 0 && gEmails.empty());
    setSettings(0, "dev:1",
                way == 0 ? "{\"site\":\"North\",\"solarPanel\":{\"model\":\"SP-35\",\"watts\":35,\"count\":1}}"
                         : "{\"site\":\"North\",\"solarPanel\":{\"model\":\"SP-35\",\"watts\":35,\"count\":4}}");
    gCardRefusing.clear();
    for (int i = 0; i < 3; ++i) {  // three passes of the owed emails, as passesOf() makes them
      gMillis += 300000;
      retryOwedPanelAlerts();
    }
    CHECK(gEmails.empty() && panelOf("dev:1").owed == panelday::OWED_WEAK);
    gLog.clear();
    verifierSnowDay("dev:1", d, 24u * 14u + 26u);
    const panelday::ClientPanel &panel = panelOf("dev:1");
    if (way == 0) {
      CHECK(panel.verdicts == 0 && panel.owed == 0 && fileOwed("dev:1") == 0 && panel.labelW == 35);
      CHECK(logHas("Solar panel of dev:1 no longer looks weak", "info"));
      CHECK(gEmails.empty() && pageJson("dev:1").find("weak") == std::string::npos);
    } else {
      CHECK(panel.verdicts == panelday::VERDICT_WEAK && panel.owed == 0 && fileOwed("dev:1") == 0);
      CHECK(panel.labelW == 140 && !logHas("no longer looks weak", "info"));
      CHECK_TEXT(subjectsSent(), "TankAlarm Solar Panel");
      CHECK(gEmails.size() == 1 &&
            gEmails[0].message == "dev:1: the solar panel looks weak: its best half hour was about half its rated "
                                  "140 W or less when last seen, and no day since has shown half of it. Look for "
                                  "dirt or damage on the panel, a failed bypass diode or a poor connection, and "
                                  "check the label figures in the client's settings.");
    }
    for (const Email &e : gEmails) {
      if (e.message.find("rated 140 W") == std::string::npos) printf("  way %d: %s\n", way, e.message.c_str());
    }
    CHECK(gLiveJ == 0);
  }
}

// (L4) A second panel: the rated power raised from 70 W to 140 W (count 1 to 2). The 14 days held
// are the single panel's, 55.4 W at their best on clear days while the battery took all it gave
// (too small is said, with its email). The first report after the change is of an overcast day of
// the two panels (29.7 W at best), and the next days are clear, of the two panels (90.4 W), then
// of a battery that fills every morning (56.2 W, its charger holding the power). The days held
// before the rise begin no weak: no email of it, nothing on the page, and the file keeps when the
// rated power rose. (Before, weak began at the first report after the change, with an email that
// the panel looked weak.)
static const char *const kHungryClearProf = "..............013457899999988654210.............";
static const char *const kHungryBrokenProf = "..............001356779978432244110.............";
static const char *const kOvercast2xProf = "..............012456789999987654210.............";
static const char *const kClear2xProf = "..............013567899999998765310.............";
static const char *const kFull2xProf = "...........023589765433322222222222222210.......";
static void singlePanelFortnight() {
  freshServer();
  setSettings(0, "dev:1", "{\"site\":\"North\",\"solarPanel\":{\"model\":\"KC70\",\"watts\":70,\"count\":1}}");
  gMillis = 1000000;
  for (int d = 0; d < 14; ++d) {
    const bool broken = d == 2 || d == 6 || d == 10;
    profileReport("dev:1", d, broken ? kHungryBrokenProf : kHungryClearProf, broken ? "50.2" : "55.4",
                  broken ? 233 : 353, 626);
  }
  CHECK(panelOf("dev:1").labelW == 70 && panelOf("dev:1").verdicts == panelday::VERDICT_SMALL);
  CHECK_TEXT(alertsSent(), "dev:1 small");
  setSettings(0, "dev:1", "{\"site\":\"North\",\"solarPanel\":{\"model\":\"KC70\",\"watts\":70,\"count\":2}}");
}
static void testVerifierAddedPanel() {
  singlePanelFortnight();
  profileReport("dev:1", 14, kOvercast2xProf, "29.7", 184, 624);
  const panelday::ClientPanel &panel = panelOf("dev:1");
  CHECK(panel.labelW == 140 && (panel.verdicts & panelday::VERDICT_WEAK) == 0 &&
        panel.raisedAt == kDay0 + 13UL * kDaySec);
  CHECK(fileText().find(",140,0,0,0," + std::to_string((unsigned long)(kDay0 + 13UL * kDaySec)) + ",") !=
        std::string::npos);
  profileReport("dev:1", 15, kClear2xProf, "90.4", 615, 628);
  for (int d = 16; d < 30; ++d) profileReport("dev:1", d, kFull2xProf, "56.2", 303, 640);
  CHECK((panelOf("dev:1").verdicts & panelday::VERDICT_WEAK) == 0 && !logHas("looks weak", "warn"));
  CHECK(pageJson("dev:1").find("weak") == std::string::npos);
  CHECK_TEXT(alertsSent(), "dev:1 small");
  CHECK(gLiveJ == 0);
}

// (L4) The same, with a restart the day after the rise: RAM is lost, and the file brings back when
// the rated power rose, so the days before it still begin no weak. (A file without it would have
// weak said at the next report, with its email.)
static void testRaisedRatedPowerOverARestart() {
  singlePanelFortnight();
  profileReport("dev:1", 14, kOvercast2xProf, "29.7", 184, 624);
  CHECK(panelOf("dev:1").raisedAt == kDay0 + 13UL * kDaySec);
  restartServer({});
  CHECK(panelOf("dev:1").raisedAt == kDay0 + 13UL * kDaySec && panelOf("dev:1").labelW == 140);
  gMillis = 1000000;
  for (int d = 15; d < 29; ++d) profileReport("dev:1", d, kFull2xProf, "56.2", 303, 640);
  CHECK((panelOf("dev:1").verdicts & panelday::VERDICT_WEAK) == 0 && !logHas("looks weak", "warn"));
  CHECK_TEXT(alertsSent(), "dev:1 small");
  CHECK(gLiveJ == 0);
}

// (L4) A panel whose best sits at half its rated power, 34.9 W of 70 W, with one day a little
// over half (35.1 W): weak is said once, with one email, and held by that day, whose words then
// say that the best half hour gave about half the rated power; too small never begins, and weak
// gets no second email as that day leaves the two weeks. (Before, the day at 35.1 W ended weak and
// began too small, with an email, and weak came back with a second email two weeks later.)
static void testVerifierWeakAtItsLine() {
  freshServer();
  setSettings(0, "dev:1", kLabel70);
  gMillis = 1000000;
  for (int d = 0; d < 21; ++d) {
    gLog.clear();
    profileReport("dev:1", d, kHillProf, d == 6 ? "35.1" : "34.9", 250, 600);
    CHECK(panelOf("dev:1").verdicts == (d < 2 ? 0 : panelday::VERDICT_WEAK));
    CHECK(!logHas("no longer looks weak", "info") && !logHas("looks too small", "warn"));
    if (d == 10) {
      CHECK(pageJson("dev:1").find("\"txt\":\"the solar panel looks weak: its best half hour in 11 days gave 35.1 W, "
                                   "about half its rated 70 W\",\"pk\":35.1,\"lbl\":70}") != std::string::npos);
    }
  }
  CHECK(pageJson("dev:1").find("\"txt\":\"the solar panel looks weak: its best half hour in 14 days gave 34.9 W, "
                               "under half its rated 70 W\"") != std::string::npos);
  CHECK_TEXT(alertsSent(), "dev:1 weak");
  CHECK(gLiveJ == 0);
}

// (L4b) Weak held by days a little over half its rated power (36.0 W of 70 W), its email refused,
// then a fortnight of snow: the site page says that its best half hour was about half its rated
// power or less when last seen, and so does the email that goes out once the Notecard takes it.
// (Before, both said that it gave under half its rated 70 W at its best.)
static void testWeakOverHalfThenSnow() {
  freshServer();
  setSettings(0, "dev:1", kLabel70);
  gMillis = 1000000;
  gCardRefusing = "the solar panel";
  int d = 0;
  for (; d < 6; ++d) profileReport("dev:1", d, kHillProf, d < 3 ? "34.9" : "36.0", 250, 600);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_WEAK && panelOf("dev:1").owed == panelday::OWED_WEAK);
  CHECK(pageJson("dev:1").find("\"txt\":\"the solar panel looks weak: its best half hour in 6 days gave 36.0 W, about "
                               "half its rated 70 W\"") != std::string::npos);
  for (int i = 0; i < 14; ++i, ++d) verifierSnowDay("dev:1", d, 24u * (unsigned)i + 26u);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_WEAK && panelOf("dev:1").owed == panelday::OWED_WEAK);
  CHECK(panelday::readDays(panelOf("dev:1").strip, 70).profiledDays == 0 && gEmails.empty());
  const std::string page = pageJson("dev:1");
  CHECK(page.find("\"txt\":\"the solar panel looks weak: its best half hour was about half its rated 70 W or less "
                  "when last seen, and no day since has shown half of it\"") != std::string::npos);
  CHECK(page.find("under half") == std::string::npos);
  gCardRefusing.clear();
  for (int i = 0; i < 3; ++i) {  // passes of the owed emails, as passesOf() makes them
    gMillis += 300000;
    retryOwedPanelAlerts();
  }
  CHECK(panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0);
  CHECK(gEmails.size() == 1 &&
        gEmails[0].message == "dev:1: the solar panel looks weak: its best half hour was about half its rated 70 W or "
                              "less when last seen, and no day since has shown half of it. Look for dirt or damage "
                              "on the panel, a failed bypass diode or a poor connection, and check the label "
                              "figures in the client's settings.");
  for (const Email &e : gEmails) {
    if (e.message.find("about half its rated 70 W or less") == std::string::npos) printf("  %s\n", e.message.c_str());
  }
  CHECK(gLiveJ == 0);
}

// (L4b) Weak said of a single panel (30.0 W of 70 W), then a second panel fitted and 140 W entered
// (count 1 to 2). Days of the two panels on which the battery fills every morning (56.2 W at best,
// the charger holding the power) are under WEAK_END_PERCENT of 140 W and keep it said; a clear day
// on which the battery took all the two panels gave (90.4 W) ends it, with the serial log's line,
// and no second email follows. An email of it that was refused before the rise waits for the first
// report after it, and then goes out with the new rated power.
static void testWeakSaidBeforeAddedPanel() {
  for (int way = 0; way < 2; ++way) {
    freshServer();
    setSettings(0, "dev:1", "{\"site\":\"North\",\"solarPanel\":{\"model\":\"KC70\",\"watts\":70,\"count\":1}}");
    gMillis = 1000000;
    if (way == 1) gCardRefusing = "the solar panel";
    int d = 0;
    for (; d < 14; ++d) profileReport("dev:1", d, kHillProf, "30.0", 200, 600);
    CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_WEAK);
    CHECK(panelOf("dev:1").owed == (way == 1 ? panelday::OWED_WEAK : 0));
    CHECK(gEmails.size() == (way == 1 ? 0U : 1U));
    setSettings(0, "dev:1", "{\"site\":\"North\",\"solarPanel\":{\"model\":\"KC70\",\"watts\":70,\"count\":2}}");
    gCardRefusing.clear();
    for (int i = 0; i < 3; ++i) {  // passes of the owed emails before the next report: it waits
      gMillis += 300000;
      retryOwedPanelAlerts();
    }
    CHECK(gEmails.size() == (way == 1 ? 0U : 1U));
    bool held = true;
    for (; d < 18; ++d) {
      profileReport("dev:1", d, kFull2xProf, "56.2", 303, 640);
      held = held && (panelOf("dev:1").verdicts & panelday::VERDICT_WEAK) != 0;
    }
    CHECK(held && panelOf("dev:1").labelW == 140 && panelOf("dev:1").owed == 0);
    // Sent before the rise, of 70 W; or held to the first report after it, of 140 W.
    CHECK(gEmails.size() == 1 &&
          gEmails[0].message.find(way == 1 ? "rated 140 W" : "rated 70 W") != std::string::npos);
    gLog.clear();
    profileReport("dev:1", d, kClear2xProf, "90.4", 615, 628);
    CHECK((panelOf("dev:1").verdicts & panelday::VERDICT_WEAK) == 0);
    CHECK(logHas("Solar panel of dev:1 no longer looks weak", "info"));
    CHECK(pageJson("dev:1").find("weak") == std::string::npos);
    CHECK_TEXT(alertsSent(), "dev:1 weak");
    CHECK(gLiveJ == 0);
  }
}

// (L4b) The second panel of testVerifierAddedPanel() at a site whose rated power was never entered:
// the single panel's fortnight is judged against none, and 140 W is the first rated power, entered
// with the second panel. A first rated power marks the days held as a higher one does: no weak
// email, nothing on the page, and the file keeps the mark. (Before, weak began at the first report
// with 140 W, with an email that gave the single panel's 55.4 W as the best against 140 W, and it
// was held on the days the battery filled.)
static void testFirstRatedPowerWithAddedPanel() {
  freshServer();
  setSettings(0, "dev:1", "{\"site\":\"North\"}");
  gMillis = 1000000;
  for (int d = 0; d < 14; ++d) profileReport("dev:1", d, kHungryClearProf, "55.4", 353, 626);
  CHECK(panelOf("dev:1").labelW == 0 && panelOf("dev:1").verdicts == 0 && gEmails.empty());
  setSettings(0, "dev:1", "{\"site\":\"North\",\"solarPanel\":{\"model\":\"KC70\",\"watts\":70,\"count\":2}}");
  profileReport("dev:1", 14, kOvercast2xProf, "29.7", 184, 624);
  CHECK(panelOf("dev:1").labelW == 140 && panelOf("dev:1").verdicts == 0 &&
        panelOf("dev:1").raisedAt == kDay0 + 13UL * kDaySec);
  CHECK(fileText().find(",140,0,0,0," + std::to_string((unsigned long)(kDay0 + 13UL * kDaySec)) + ",") !=
        std::string::npos);
  for (int d = 15; d < 29; ++d) profileReport("dev:1", d, kFull2xProf, "56.2", 303, 640);
  CHECK((panelOf("dev:1").verdicts & panelday::VERDICT_WEAK) == 0 && !logHas("looks weak", "warn"));
  CHECK(pageJson("dev:1").find("weak") == std::string::npos);
  CHECK_TEXT(alertsSent(), "");
  CHECK(gLiveJ == 0);
}

// (V5) Weak's words in each case at the server, beside the polls that the site page and the serial
// log give, and the same in every place: the serial log's line when weak begins, the site page,
// the daily email's line and the email. Each report's best poll is 54.9 W, over half the rated
// 70 W (dailyReport()): beside days read whose best half hour is under half, by a working day or a
// full battery, or about half, the words name the half hours, which a poll does not contradict.
// Only once no day held is read, after a fortnight of snow whose polls gave nothing, do they say
// that no day since has shown half the rated power. (Before, the serial log's line said "18.1 W
// at its best" right after the day's "54.9 W at best"; the page said that no day since had shown
// half of it, and later "its best in 5 days was about half its rated 70 W", beside 54.9 W.)
static void testWeakWordsBesidePolls() {
  freshServer();
  setSettings(0, "dev:1", kLabel70);
  gMillis = 1000000;
  const auto clause = [](const std::string &words) { return "the solar panel looks weak: " + words; };
  const auto pageHas = [](const std::string &words, const char *pk, const char *poll) {
    const std::string page = pageJson("dev:1");
    const bool has = page.find("\"txt\":\"the solar panel looks weak: " + words + "\"," + pk + "\"lbl\":70}") !=
                         std::string::npos &&
                     page.find(poll) != std::string::npos;
    if (!has) printf("  page: %s\n", page.c_str());
    return has;
  };
  int d = 0;
  gSerial.clear();
  for (; d < 3; ++d) profileReport("dev:1", d, kHillProf, "18.1", 111, 600);
  // Begun by working days under half: the day's poll in the serial log, then weak's words.
  const std::string under = "its best half hour in 3 days gave 18.1 W, under half its rated 70 W";
  CHECK(logHas(("Solar panel of dev:1 looks weak: " + under).c_str(), "warn"));
  CHECK(countOf(gSerial, "Panel day from dev:1: sun for 600 of 1440 min, 19.2 V at most, 54.9 W at best") == 3);
  CHECK(pageHas(under, "\"pk\":18.1,", "\"w\":54.9,"));
  CHECK_TEXT(emailLines((double)(kDay0 + 2UL * kDaySec) + 3600.0),
             "{\"panels\":[{\"client\":\"dev:1\",\"text\":\"" + clause(under) + "\"}]}");
  CHECK_TEXT(alertsSent(), "dev:1 weak");
  CHECK(!gEmails.empty() && gEmails[0].message.find("dev:1: " + clause(under) + ". On 3 of those days") == 0);
  // A full battery's best under half (a table at 34.9 W): no figure, and no "no day since".
  profileReport("dev:1", d++, kTableProf, "34.9", 200, 600);
  const std::string full = "its best half hour in 4 days gave under half its rated 70 W";
  CHECK(pageHas(full, "", "\"w\":54.9,"));
  // ... and a little over half (a table at 36.0 W, under WEAK_END_PERCENT): about half.
  profileReport("dev:1", d++, kTableProf, "36.0", 200, 600);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_WEAK);
  const std::string about = "its best half hour in 5 days gave about half its rated 70 W";
  CHECK(pageHas(about, "", "\"w\":54.9,"));
  CHECK_TEXT(emailLines((double)(kDay0 + 4UL * kDaySec) + 3600.0),
             "{\"panels\":[{\"client\":\"dev:1\",\"text\":\"" + clause(about) + "\"}]}");
  // A fortnight of snow: no day held is read, and no poll gave half.
  for (int i = 0; i < 14; ++i, ++d) verifierSnowDay("dev:1", d, 24u * (unsigned)i + 26u);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_WEAK);
  CHECK(panelday::readDays(panelOf("dev:1").strip, 70).profiledDays == 0);
  CHECK(pageHas("its best half hour was about half its rated 70 W or less when last seen, and no day since has shown "
                "half of it",
                "", "\"w\":0,"));
  CHECK_TEXT(alertsSent(), "dev:1 weak");
  CHECK(gLiveJ == 0);
}

// (E3) Weak held through days without a profile (a client whose clock was lost), whose polls
// still give the panel's power: 54.9 W at their best, more than half the rated 70 W. While the
// weak days are held they are read, and keep it said; once the last of them leaves the strip no
// day held is read, and the polls show half the rated power: weak ends, with the serial log's line
// that it no longer looks weak, and the page no longer says so. One email, as it began. (Before,
// it was held with no end while no profile came, and the page said that no day had shown its
// power beside the day's 54.9 W at best.)
static void testVerifierWeakEndsOnPollsWithoutProfile() {
  freshServer();
  setSettings(0, "dev:1", kLabel70);
  gMillis = 1000000;
  int d = 0;
  for (; d < 3; ++d) profileReport("dev:1", d, kHillProf, "18.1", 111, 600);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_WEAK);
  CHECK_TEXT(alertsSent(), "dev:1 weak");
  int endedOn = -1;
  for (; d < 17; ++d) {
    gLog.clear();
    dailyReport("dev:1", "", kDay0 + (uint32_t)d * kDaySec, 600);
    if (logHas("Solar panel of dev:1 no longer looks weak", "info")) endedOn = d;
    CHECK(panelOf("dev:1").verdicts == (d < 16 ? panelday::VERDICT_WEAK : 0));
    gMillis += 86400000UL;
  }
  CHECK(endedOn == 16);
  if (endedOn != 16) printf("  weak ended on day %d\n", endedOn);
  CHECK(panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0);
  const std::string page = pageJson("dev:1");
  CHECK(page.find("weak") == std::string::npos && page.find("\"w\":54.9") != std::string::npos);
  if (page.find("weak") != std::string::npos) printf("  page: %s\n", page.c_str());
  CHECK_TEXT(alertsSent(), "dev:1 weak");
  CHECK_TEXT(subjectsSent(), "TankAlarm Solar Panel");
  CHECK(gLiveJ == 0);
}

// (P4) Weak said of a healthy panel at a light load by two weeks of heavy overcast, whose hills the
// battery took: a hungry clear day, a week of clear days on which the battery was full at the best
// and the charger held the power, the overcast fortnight, and then such clear days again. Weak is
// said on the last overcast day, with the serial log's line and the email, which give the overcast
// days' best: a working day's, which the panel set. Their best then stays under half the rated
// power, so no day read takes weak back: it is held while the battery stays full (the gap that the
// header's top comment names). From the first clear day on, a full battery set the best of the
// days held, and the page and the daily email's line give no figure, only the share of the rated
// power that the best half hour of the days read gave, and no best half hour. Beside them the
// site page gives the day's best poll, 54.9 W, over half the rated power: a poll, not a half hour.
// (Before, they gave the full battery's 8.5 W as the panel's best, and then said that no day since
// had shown half of the rated power, beside that poll.)
static void testVerifierWeakHeldOnFullBatteryDays() {
  freshServer();
  setSettings(0, "dev:1", kLabel70);
  gMillis = 1000000;
  int beganOn = -1;
  bool ended = false;
  const std::string words = "the solar panel looks weak: its best half hour in 14 days gave under half its rated 70 W";
  for (int d = 0; d < 40; ++d) {
    gLog.clear();
    if (d == 0) {
      profileReport("dev:1", d, "..............013467896432111111110.............", "53.3", 195, 626);
    } else if (d < 8 || d >= 22) {
      profileReport("dev:1", d, "..............299996555555555555552.............", "8.5", 52, 626);
    } else {
      profileReport("dev:1", d, "..............012346789999987643210.............", "6.7", 39, 605);
    }
    if (logHas("Solar panel of dev:1 looks weak: its best half hour in 14 days gave 6.7 W, under half its rated 70 W",
               "warn")) {
      beganOn = d;
    }
    if (logHas("no longer looks weak", "info")) ended = true;
    CHECK(panelOf("dev:1").verdicts == (d >= 21 ? panelday::VERDICT_WEAK : 0));
    if (d >= 22) {
      const std::string page = pageJson("dev:1");
      CHECK(page.find("\"st\":\"weak\"") != std::string::npos && page.find("\"txt\":\"" + words + "\",\"lbl\":70}") !=
            std::string::npos && page.find("\"pk\"") == std::string::npos);
      CHECK(page.find("\"w\":54.9,") != std::string::npos);
      if (page.find("\"pk\"") != std::string::npos) printf("  day %d page: %s\n", d, page.c_str());
      const double end = (double)(kDay0 + (uint32_t)d * kDaySec);
      CHECK_TEXT(emailLines(end + 3600.0), "{\"panels\":[{\"client\":\"dev:1\",\"text\":\"" + words + "\"}]}");
    }
    gMillis += 86400000UL;
  }
  CHECK(beganOn == 21 && !ended);
  if (beganOn != 21 || ended) printf("  weak began on day %d, ended: %d\n", beganOn, (int)ended);
  CHECK_TEXT(alertsSent(), "dev:1 weak");
  CHECK(!gEmails.empty() &&
        gEmails[0].message.find("dev:1: the solar panel looks weak: its best half hour in 14 days gave 6.7 W, under "
                                "half its rated 70 W. On 14 of those days the battery took all the panel gave through "
                                "the middle of the day, so the panel set that figure and not the battery.") == 0);
  CHECK(panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0);
  CHECK(gLiveJ == 0);
}

// (P4) Weak said where a full battery set the best of the days held: the days before a false weak of
// the simulated seasons (a healthy panel of 70 W, 100 Ah, a load of 0.25 A cut to 0.1 A, in
// winter). Three working days at 14.1 to 14.8 W say it, beside days on which the battery was full
// and the charger set the power, one of which gave 16.5 W. The serial log's line, the email, the
// page and the daily email's line give no figure, only the share of the rated power that the best
// half hour gave, in the same words. (Before, each gave 16.5 W, and the email said that the panel
// set it.)
static void testVerifierWeakBegunBesideAFullBattery() {
  struct Day {
    const char *prof;
    const char *pk;
    unsigned wh;
    unsigned sunMin;
  };
  static const Day kDays[17] = {
      {"..............01489987655454444420..............", "21.2", 110, 575},
      {"..............04999876665555555540..............", "17.3", 102, 577},
      {"..............05999876666555555540..............", "15.7", 95, 579},
      {"..............01247999986666664210..............", "14.1", 79, 576},
      {"..............01246899987666664210..............", "14.8", 82, 577},
      {"..............02998876666555543510..............", "16.3", 92, 585},
      {"..............01246899987666664210..............", "14.8", 82, 581},
      {"..............15998866665555432100..............", "16.5", 86, 584},
      {"..............01235678999987653210..............", "6.6", 37, 577},
      {"..............01235688999987653210..............", "6.7", 38, 579},
      {"..............01699786655555444420..............", "16.0", 86, 593},
      {"..............28799977666665555530..............", "10.0", 63, 596},
      {"..............02998977666666666661..............", "8.7", 57, 598},
      {"..............28999876666666666662..............", "8.8", 61, 601},
      {"..............27999876666666666651..............", "8.9", 59, 602},
      {"..............49999766666666666663..............", "8.9", 62, 605},
      {".............049999766666666666663..............", "8.9", 62, 608},
  };
  freshServer();
  setSettings(0, "dev:1", kLabel70);
  gMillis = 1000000;
  for (int d = 0; d < 17; ++d) {
    gLog.clear();
    profileReport("dev:1", d, kDays[d].prof, kDays[d].pk, kDays[d].wh, kDays[d].sunMin);
    CHECK(panelOf("dev:1").verdicts == (d == 16 ? panelday::VERDICT_WEAK : 0));
    gMillis += 86400000UL;
  }
  CHECK(logHas("Solar panel of dev:1 looks weak: its best half hour in 14 days gave under half its rated 70 W",
               "warn"));
  CHECK(!logHas("16.5", "warn"));
  const std::string words = "the solar panel looks weak: its best half hour in 14 days gave under half its rated 70 W";
  CHECK_TEXT(alertsSent(), "dev:1 weak");
  CHECK(!gEmails.empty() &&
        gEmails[0].message == "dev:1: " + words + ". Look for dirt or damage on the panel, a failed bypass diode or "
                                                  "a poor connection, and check the label figures in the client's "
                                                  "settings.");
  const std::string page = pageJson("dev:1");
  CHECK(page.find("\"txt\":\"" + words + "\",\"lbl\":70}") != std::string::npos &&
        page.find("\"pk\"") == std::string::npos);
  if (page.find("\"pk\"") != std::string::npos) printf("  page: %s\n", page.c_str());
  const double end = (double)(kDay0 + 16UL * kDaySec);
  CHECK_TEXT(emailLines(end + 3600.0), "{\"panels\":[{\"client\":\"dev:1\",\"text\":\"" + words + "\"}]}");
  CHECK(gLiveJ == 0);
  // The serial log's line keeps within its 160 characters for an id of CLIENT_ID_MAX (47)
  // characters and the widest rated power, as the one with the figure does (testWordsOfTwoPanels()).
  freshServer();
  const char *const uid = "dev:8600000000000010000000000000000000000000001";
  CHECK(strlen(uid) == panelday::CLIENT_ID_MAX);
  setSettings(0, uid, "{\"solarPanel\":{\"watts\":20000}}");
  gLog.clear();
  for (int d = 0; d < 17; ++d) profileReport(uid, d, kDays[d].prof, kDays[d].pk, kDays[d].wh, kDays[d].sunMin);
  CHECK(panelOf(uid).labelW == 20000 && panelOf(uid).verdicts == panelday::VERDICT_WEAK);
  const std::string line = std::string("Solar panel of ") + uid +
                           " looks weak: its best half hour in 14 days gave under half its rated 20000 W";
  CHECK(line.size() < 160 && logHas(line.c_str(), "warn"));
  CHECK(gLiveJ == 0);
}

// (E3) A short backup owed (its email refused) while days cut short at the disconnect hold it
// alone, and the battery's capacity changed in the settings meanwhile. A bigger battery has the
// backup judged on the use of those days at the next report (the email waits for it): 400 Ah ends
// it, its email goes nowhere, and the battery too big for its panel begins, with its own email. A
// smaller battery only makes it more true: held, and its email goes out at that report with the new
// capacity, and without a figure of the days cut short. (Before, 400 Ah kept the backup said, and
// two emails went out: that the battery of 400 Ah was too big for its panel, and that it held few
// days of the site's use.)
static void testVerifierBackupCapacityChangedAtDisconnect() {
  for (int way = 0; way < 2; ++way) {
    freshServer();
    setSettings(0, "dev:1", kFieldSettings);
    gMillis = 1000000;
    gCardRefusing = "battery";
    for (int d = 0; d < 12; ++d) {
      const bool cut = d >= 3;
      dailyReport("dev:1", "", kDay0 + (uint32_t)d * kDaySec, cut ? 350 : 600, cut ? 840 : 1440,
                  cut ? ",\"use\":84" : ",\"use\":150");
      gMillis += 86400000UL;
    }
    CHECK(panelOf("dev:1").verdicts == (panelday::VERDICT_BIG_NEAR | panelday::VERDICT_BACKUP));
    CHECK(panelOf("dev:1").owed == panelday::OWED_BACKUP && gEmails.empty());
    setSettings(0, "dev:1",
                way == 0 ? "{\"solarPanel\":{\"watts\":70},\"batteryConfig\":{\"batteryType\":1,\"nominalVoltage\":12,"
                           "\"capacityAh\":400}}"
                         : "{\"solarPanel\":{\"watts\":70},\"batteryConfig\":{\"batteryType\":1,\"nominalVoltage\":12,"
                           "\"capacityAh\":60}}");
    gCardRefusing.clear();
    for (int i = 0; i < 3; ++i) {  // three passes of the owed emails, as passesOf() makes them
      gMillis += 300000;
      retryOwedPanelAlerts();
    }
    CHECK(gEmails.empty() && panelOf("dev:1").owed == panelday::OWED_BACKUP);
    gLog.clear();
    dailyReport("dev:1", "", kDay0 + 12u * kDaySec, 350, 840, ",\"use\":84");
    const panelday::ClientPanel &panel = panelOf("dev:1");
    const std::string page = pageJson("dev:1");
    if (way == 0) {
      CHECK(panel.verdicts == panelday::VERDICT_BIG && panel.owed == 0 && fileOwed("dev:1") == 0);
      CHECK(logHas("Battery of dev:1 no longer looks short of backup", "info"));
      CHECK(logHas("Battery of dev:1 looks too big for its solar panel", "warn"));
      CHECK_TEXT(alertsSent(), "dev:1 big");
      CHECK(page.find("{\"pan\":{\"st\":\"bigBattery\",") == 0 && page.find("few days") == std::string::npos);
      if (page.find("few days") != std::string::npos) printf("  page: %s\n", page.c_str());
    } else {
      CHECK(panel.verdicts == (panelday::VERDICT_BIG_NEAR | panelday::VERDICT_BACKUP) && panel.owed == 0);
      CHECK(!logHas("no longer looks short of backup", "info") && fileOwed("dev:1") == 0);
      CHECK_TEXT(alertsSent(), "dev:1 backup");
      CHECK(gEmails.size() == 1 &&
            gEmails[0].message.find("dev:1: the battery (60 Ah) is on the big side") == std::string::npos &&
            gEmails[0].message.find("dev:1: the battery holds few days of the site's use. A 12 V battery of 60 Ah "
                                    "holds about 720 Wh, and a lead-acid battery should give no more than half of it "
                                    "(360 Wh) to last.") == 0);
      for (const Email &e : gEmails) {
        if (e.message.find("60 Ah") == std::string::npos) printf("  way %d: %s\n", way, e.message.c_str());
      }
      CHECK(page.find("{\"pan\":{\"st\":\"backup\",") == 0 &&
            page.find("\"lbl\":70,\"bah\":60,\"use\":154}}") != std::string::npos);
      if (page.find("\"bah\":60,\"use\":154}}") == std::string::npos) printf("  page: %s\n", page.c_str());
    }
    CHECK_TEXT(subjectsSent(), "TankAlarm Battery");
    CHECK(gLiveJ == 0);
  }
}

// (B4) A week at the disconnect that shows nothing of the use: days that polls covered for 4 hours
// (the client reports a few hours after the disconnect lets it back on in the morning, and is cut
// off again before its next flash copy), 24 Wh in each. While the margin or the backup is said,
// such a week begins nothing, and does not end it for want of a use: one email as it begins, one
// line in the serial log and none as it ends, also over a restart of the server, whose file holds
// it (what else still ends them is in tests/host/panel_day, testDaysThatShowNothingOfTheUse()).
// Meanwhile the page has no use and no days of backup, and the daily email's line the words
// without a figure.
// (Before, both ended on day 9, when the week held no whole day, and began again with a second
// email once three whole days were back.) The backup with the field's settings, and the margin
// alone: 150 Ah of AGM, no label, clear days of 300 Wh on which the battery took all the panel
// gave, against 141 Wh a day from the LOAD output (151 with the charger's own: 1.9 days).
static void testVerifierWeekThatShowsNothingOfTheUse() {
  for (int run = 0; run < 2; ++run) {
    const bool backup = run == 0;
    const char *const began = backup ? "Battery of dev:1 lasts only 2.8 days of the site's use" : "barely keeps up";
    const char *const ended = backup ? "no longer looks short of backup" : "no longer said to barely keep up";
    const int cutFrom = 3;
    const int cutTo = backup ? 16 : 12;  // the first whole day back
    const int last = cutTo + 2;
    freshServer();
    setSettings(0, "dev:1",
                backup ? kFieldSettings
                       : "{\"batteryConfig\":{\"batteryType\":1,\"nominalVoltage\":12,\"capacityAh\":150}}");
    gMillis = 1000000;
    size_t begins = 0;
    size_t ends = 0;
    for (int d = 0; d <= last; ++d) {
      gLog.clear();
      const uint32_t end = kDay0 + (uint32_t)d * kDaySec;
      const bool cut = d >= cutFrom && d < cutTo;
      if (cut) {
        dailyReport("dev:1", "", end, 200, 240, ",\"use\":24");
      } else if (backup) {
        dailyReport("dev:1", "", end, 600, 1440, ",\"use\":150");
      } else {
        useReport("dev:1", d, kHillProf, "55.5", 300, 141);
      }
      begins += logHas(began, "warn") ? 1U : 0U;
      ends += logHas(ended, "info") ? 1U : 0U;
      const panelday::ClientPanel &panel = panelOf("dev:1");
      const uint8_t said = backup ? (uint8_t)(panelday::VERDICT_BIG_NEAR | panelday::VERDICT_BACKUP)
                                  : panelday::VERDICT_MARGIN;
      CHECK(panel.verdicts == (d >= 2 ? said : (backup ? panelday::VERDICT_BIG_NEAR : 0)));
      if (d < 2) {
        gMillis += 86400000UL;
        continue;
      }
      // The whole days give the figure while the week holds one of them (and the margin's page the
      // days of backup with three of them).
      const bool whole = d < 9 || d >= cutTo;
      const std::string page = pageJson("dev:1");
      CHECK(page.find(backup ? "{\"pan\":{\"st\":\"backup\"," : "{\"pan\":{\"st\":\"margin\",") == 0);
      const char *const figures =
          backup ? (whole ? "\"lbl\":70,\"bah\":75,\"use\":160,\"bk\":2.8}}" : "\"lbl\":70,\"bah\":75}}")
                 : (whole ? "covered only 1.9 days of the site's use: 300 Wh, against 151 Wh a day\",\"pk\":55.5,"
                            "\"bah\":150,\"use\":151"
                          : "\"txt\":\"the solar panel barely keeps up with the site's use\",\"pk\":55.5,\"bah\":150}}");
      CHECK(page.find(figures) != std::string::npos);
      if (page.find(figures) == std::string::npos) printf("  run %d, day %d: %s\n", run, d, page.c_str());
      const char *const words =
          backup ? (whole ? "the battery (75 Ah) lasts only 2.8 days of the site's use (160 Wh a day) on half its charge"
                          : "the battery holds few days of the site's use")
                 : (whole ? "the panel's best sunny day of the last two weeks on which the battery took all it gave "
                            "covered only 1.9 days of the site's use: 300 Wh, against 151 Wh a day"
                          : "the solar panel barely keeps up with the site's use");
      CHECK_TEXT(emailLines((double)end + 3600.0),
                 std::string("{\"panels\":[{\"client\":\"dev:1\",\"text\":\"") + words + "\"}]}");
      gMillis += 86400000UL;
      // The server restarts while the week shows nothing of the use: its file holds what is said.
      if (d == 10) {
        restartServer({"dev:1"});
        CHECK(panelOf("dev:1").verdicts == said && panelOf("dev:1").owed == 0);
      }
    }
    CHECK(begins == 1 && ends == 0);
    if (begins != 1 || ends != 0) printf("  run %d: began %zu, ended %zu\n", run, begins, ends);
    CHECK_TEXT(subjectsSent(), backup ? "TankAlarm Battery" : "TankAlarm Solar Panel");
    CHECK_TEXT(alertsSent(), backup ? "dev:1 backup" : "dev:1 margin");
    CHECK(panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0);
    CHECK(gLiveJ == 0);
  }
}

// (B4) The margin through broken cloud and around four sunny days (the third reading's
// battery-holds:1 and seasons:1), through the server: one email, one line in the serial log as it
// begins and none as it ends. First the field's settings, 60 Wh a day on the LOAD output: clear
// days 0 and 1 on which the battery took all the panel gave (2.1 days of the use: the margin from
// day 2), overcast days, broken cloud on days 8 and 11 (sunny, but the power came back after the
// best: the battery did not fill), and clear days again from day 16. (Before, the two days of
// broken cloud ended it on day 15, once the clear days had left the strip, and the clear days
// began it again on day 17, with a second email.) Then, with no label or capacity and 30 Wh a day,
// the days of testMarginHeldOnceSaid() in tests/host/panel_day whose first harvest day leaves the
// two weeks while they hold four sunny days: a hill (H), a fill in the afternoon (F), H, F, F, ten
// overcast days, H. (Before, with one harvest day in three, it ended on day 14 and began again on
// day 15, with a second email.)
static void testVerifierMarginThroughBrokenCloud() {
  const char *const kBrokenA = "................0125296389537941210.............";
  const char *const kBrokenB = "................0136294179358296310.............";
  const char *const kFillProf = "................0123456789873222110.............";
  for (int run = 0; run < 2; ++run) {
    freshServer();
    setSettings(0, "dev:1",
                run == 0 ? kFieldSettings : "{\"batteryConfig\":{\"batteryType\":1,\"nominalVoltage\":12}}");
    gMillis = 1000000;
    size_t began = 0;
    size_t ended = 0;
    const char *const days = run == 0 ? "HHdddddddBddBddddHHHH" : "HFHFFddddddddddH";
    for (int d = 0; days[d] != '\0'; ++d) {
      gLog.clear();
      const char c = days[d];
      const unsigned use = run == 0 ? 60 : 30;
      if (c == 'H') {
        useReport("dev:1", d, kHillProf, "55.5", run == 0 ? 150 : 80, use);
      } else if (c == 'F') {
        useReport("dev:1", d, kFillProf, "55.5", 60, use);
      } else if (c == 'B') {
        useReport("dev:1", d, d == 8 ? kBrokenA : kBrokenB, "52.0", 100, use);
      } else if (run == 0) {
        useReport("dev:1", d, kOvercastProf, "20.0", 50, use, 638);
      } else {
        useReport("dev:1", d, kHillProf, "20.0", 30, use);
      }
      began += logHas("barely keeps up", "warn") ? 1U : 0U;
      ended += logHas("no longer said to barely keep up", "info") ? 1U : 0U;
      const panelday::ClientPanel &panel = panelOf("dev:1");
      CHECK(((panel.verdicts & panelday::VERDICT_MARGIN) != 0) == (d >= 2));
      if (run == 0 && d == 15) {
        const panelday::Reading r = panelday::readDays(panel.strip, panel.labelW);
        CHECK(r.sunnyDays == 2 && r.harvestDays == 0 && r.filledDays == 0 && !panelday::harvestKeepsUp(r));
        CHECK(pageJson("dev:1").find("\"txt\":\"the battery (75 Ah) is on the big side for the solar panel (rated "
                                     "70 W): about 3.7 A at a clear noon, C/20; a lead-acid battery fills well with "
                                     "C/12 (6.3 A) or more; the solar panel barely keeps up with the site's use\"") !=
              std::string::npos);
      }
      if (run == 1 && d == 14) {
        const panelday::Reading r = panelday::readDays(panel.strip, panel.labelW);
        CHECK(r.sunnyDays == 4 && r.harvestDays == 1 && r.filledDays == 3 && panelday::harvestOf(r, true) == 80);
      }
      gMillis += 86400000UL;
    }
    CHECK(began == 1 && ended == 0);
    if (began != 1 || ended != 0) printf("  run %d: began %zu, ended %zu\n", run, began, ended);
    CHECK_TEXT(subjectsSent(), "TankAlarm Solar Panel");
    CHECK_TEXT(alertsSent(), "dev:1 margin");
    CHECK(panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0);
    CHECK(gLiveJ == 0);
  }
}

// (E3) The backup's days on the site page ("bk") with the margin alone (the second reading's R03),
// as testBackupDaysWithTheMarginAlone() in tests/host/panel_day has them: 70 W on 40 Ah of AGM at
// 12 V (240 Wh usable), 60 Wh a day on the LOAD output (70 with the charger's own: 3.4 days of
// backup), clear days of 150 Wh on which the battery took all (2.1 days of the use: the margin
// from the third day measured) and grey days between them. From day 5 some reports carry no use,
// and day 9 has 120 Wh. On days 10 to 12 the last week has one or two days with the use (100, 130
// and 100 Wh a day), which keep the margin said, and whose 2.4, 1.8 and 2.4 days of backup are
// under the backup's line: the backup cannot judge a use of so few days, and the page gives the
// use without them, so that days under the line never come without the backup's warning.
static void testVerifierBackupDaysWithTheMarginAlone() {
  freshServer();
  setSettings(0, "dev:1",
              "{\"solarPanel\":{\"watts\":70},\"batteryConfig\":{\"batteryType\":1,\"nominalVoltage\":12,"
              "\"capacityAh\":40}}");
  struct Plan {
    bool clear;
    unsigned use;  // 0: the report has none
  };
  const Plan kPlan[] = {{true, 60},  {false, 60}, {true, 60}, {false, 60}, {true, 60},  {false, 0}, {false, 0},
                        {true, 0},   {false, 0},  {true, 120}, {false, 0}, {false, 0}, {true, 60}, {false, 60}};
  // The use that the page gives (the margin's), and the backup's days, "" where none are given.
  const unsigned kUse[] = {0, 0, 70, 70, 70, 70, 70, 70, 70, 70, 100, 130, 100, 70};
  const char *const kBk[] = {"", "", "3.4", "3.4", "3.4", "3.4", "3.4", "3.4", "3.4", "3.4", "", "", "", "3.4"};
  for (int d = 0; d < (int)(sizeof(kPlan) / sizeof(kPlan[0])); ++d) {
    const char *const pk = kPlan[d].clear ? "55.5" : "20.0";
    const unsigned wh = kPlan[d].clear ? 150 : 60;
    if (kPlan[d].use > 0) {
      useReport("dev:1", d, kHillProf, pk, wh, kPlan[d].use, 600);
    } else {
      profileReport("dev:1", d, kHillProf, pk, wh, 600);
    }
    CHECK(panelOf("dev:1").verdicts == (d >= 2 ? panelday::VERDICT_MARGIN : 0));
    const std::string page = pageJson("dev:1");
    std::string figures = "\"lbl\":70,\"bah\":40";
    if (kUse[d] > 0) figures += ",\"use\":" + std::to_string(kUse[d]);
    if (kBk[d][0] != '\0') figures += ",\"bk\":" + std::string(kBk[d]);
    figures += "}}";
    CHECK(page.find(figures) != std::string::npos);
    if (page.find(figures) == std::string::npos) printf("  day %d: %s\n", d, page.c_str());
    if (d == 11) {
      CHECK(page.find("\"vd\":32,\"txt\":\"the panel's best sunny day of the last two weeks on which the battery "
                      "took all it gave covered only 1.1 days of the site's use: 150 Wh, against 130 Wh a "
                      "day\",\"pk\":55.5,\"lbl\":70,\"bah\":40,\"use\":130}}") != std::string::npos);
    }
  }
  CHECK_TEXT(subjectsSent(), "TankAlarm Solar Panel");
  CHECK_TEXT(alertsSent(), "dev:1 margin");
  CHECK(gLiveJ == 0);
}

// (j) The daily email's lines of the battery: one for a battery too big for its panel, one for a
// panel that barely keeps up, and one for a battery of few days of backup, in the order of the
// table; none for a battery on the big side alone, the quiet note, which the site page shows. All
// are left out once the newest day ended more than 48 hours before (panelday::fresh()), and the
// email's guard holds with them: a body too large with them goes without them, with its levels.
// Then each of the three ends alone, with its own line in the serial log and no other.
static void testBatteryDailyEmailAndPage() {
  freshServer();
  setSettings(0, "dev:1", "{\"solarPanel\":{\"watts\":70},\"batteryConfig\":{\"capacityAh\":150}}");
  setSettings(1, "dev:2", kFieldSettings);
  setSettings(2, "dev:3", "{\"batteryConfig\":{\"batteryType\":1,\"nominalVoltage\":12,\"capacityAh\":75}}");
  setSettings(3, "dev:4", "{\"batteryConfig\":{\"batteryType\":1,\"nominalVoltage\":12}}");
  for (int d = 0; d < 3; ++d) {
    profileReport("dev:1", d, kTableProf, "55.5", 75);
    useReport("dev:2", d, kTableProf, "55.5", 75, 29);
    useReport("dev:3", d, kTableProf, "55.5", 75, 150);
    useReport("dev:4", d, kHillProf, "55.5", 110, 42);
  }
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_BIG);
  CHECK(panelOf("dev:2").verdicts == panelday::VERDICT_BIG_NEAR && panelOf("dev:2").owed == 0);
  CHECK(panelOf("dev:3").verdicts == panelday::VERDICT_BACKUP);
  CHECK(panelOf("dev:4").verdicts == panelday::VERDICT_MARGIN);
  CHECK_TEXT(alertsSent(), "dev:1 big, dev:3 backup, dev:4 margin");
  CHECK(gSerial.find("Panel day from dev:2: sun for 829 of 1440 min, 19.2 V at most, 54.9 W at best, LOAD 29 Wh\n") !=
        std::string::npos);
  // The serial log's lines, with figures of a day and more.
  CHECK(logHas("Battery of dev:1 looks too big for its solar panel: about 3.7 A at a clear noon, C/40", "warn"));
  CHECK(logHas("Battery of dev:3 lasts only 2.8 days of the site's use", "warn"));
  CHECK(logHas("Solar panel of dev:4 barely keeps up: its best sunny day on which the battery took all it gave covered "
               "2.1 days' use",
               "warn"));
  CHECK(!logHas("Battery of dev:2", "warn") && gLog.size() == 3);
  const double end = (double)(kDay0 + 2UL * kDaySec);
  const std::string lines =
      "{\"panels\":[{\"client\":\"dev:1\",\"text\":\"the battery (150 Ah) is too big for the solar panel (rated 70 W): "
      "about 3.7 A at a clear noon, C/40, under the C/20 a lead-acid battery needs to fill\"},"
      "{\"client\":\"dev:3\",\"text\":\"the battery (75 Ah) lasts only 2.8 days of the site's use (160 Wh a day) on "
      "half its charge\"},"
      "{\"client\":\"dev:4\",\"text\":\"the panel's best sunny day of the last two weeks on which the battery took all "
      "it gave covered only 2.1 days of the site's use: 110 Wh, against 52 Wh a day\"}]}";
  CHECK_TEXT(emailLines(end + 3600.0), lines);
  CHECK_TEXT(emailLines(end + 48.0 * 3600.0), lines);
  CHECK_TEXT(emailLines(end + 48.0 * 3600.0 + 1.0), "null");
  // The site page: each status with its words and the battery's figures where they are known. The
  // best half hour only of dev:4's hills: the days of the others are tables, on which the battery
  // was full by mid-morning, and their best is the full battery's.
  std::string page = pageJson("dev:1");
  CHECK(page.find("{\"pan\":{\"st\":\"bigBattery\",") == 0 && page.find("\"vd\":8,") != std::string::npos);
  CHECK(page.find("\"txt\":\"the battery (150 Ah) is too big for the solar panel (rated 70 W)") != std::string::npos);
  CHECK(page.find(",\"lbl\":70,\"bah\":150}}") != std::string::npos && page.find("\"pk\"") == std::string::npos);
  page = pageJson("dev:2");
  CHECK(page.find("{\"pan\":{\"st\":\"ok\",") == 0 && page.find("\"vd\":16,") != std::string::npos);
  CHECK(page.find("\"txt\":\"the battery (75 Ah) is on the big side for the solar panel (rated 70 W): about 3.7 A "
                  "at a clear noon, C/20; a lead-acid battery fills well with C/12 (6.3 A) or more\"") !=
        std::string::npos);
  CHECK(page.find(",\"lbl\":70,\"bah\":75,\"use\":39,\"bk\":11.5}}") != std::string::npos &&
        page.find("\"pk\"") == std::string::npos);
  page = pageJson("dev:3");
  CHECK(page.find("{\"pan\":{\"st\":\"backup\",") == 0 && page.find("\"vd\":64,") != std::string::npos);
  CHECK(page.find(",\"bah\":75,\"use\":160,\"bk\":2.8}}") != std::string::npos &&
        page.find("\"pk\"") == std::string::npos);
  page = pageJson("dev:4");
  CHECK(page.find("{\"pan\":{\"st\":\"margin\",") == 0 && page.find("\"vd\":32,") != std::string::npos);
  CHECK(page.find("\"pk\":55.5,\"use\":52}}") != std::string::npos);
  // The guard: with 200 characters more, the body fits only without the lines, and with them out
  // its id fits again.
  JsonDocument doc;
  fillEmail(doc, 200);
  char body[MAX_EMAIL_BUFFER];
  gSerial.clear();
  const size_t len = dailyEmailBody(doc, end + 3600.0, body, sizeof(body));
  CHECK(len > 0 && len < sizeof(body) && strstr(body, "\"panels\"") == nullptr);
  CHECK(strstr(body, "\"levelInches\":43.8") != nullptr && strstr(body, "\"id\":\"srv-1796371200-1\"") != nullptr);
  CHECK(gSerial.find("Daily email too large with its solar panel lines - retrying without them") != std::string::npos);
  // ... and without it, with the lines.
  fillEmail(doc, 0);
  gSerial.clear();
  CHECK(dailyEmailBody(doc, end + 3600.0, body, sizeof(body)) > 0 && gSerial.empty());
  CHECK(strstr(body, "\"panels\":[{\"client\":\"dev:1\",\"text\":\"the battery (150 Ah) is too big") != nullptr);
  // Each ends alone: dev:1's battery back to 75 Ah (on the big side, which is no alert), dev:3's
  // capacity taken out of its settings, and dev:4's panel with a best sunny day of 200 Wh, on
  // which the battery took all it gave: 3.8 days of the site's use.
  setSettings(0, "dev:1", "{\"solarPanel\":{\"watts\":70},\"batteryConfig\":{\"capacityAh\":75}}");
  setSettings(2, "dev:3", "{\"batteryConfig\":{\"batteryType\":1,\"nominalVoltage\":12}}");
  gLog.clear();
  profileReport("dev:1", 3, kTableProf, "55.5", 75);
  useReport("dev:3", 3, kTableProf, "55.5", 75, 150);
  useReport("dev:4", 3, kHillProf, "55.5", 200, 42);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_BIG_NEAR);
  CHECK(panelOf("dev:3").verdicts == 0 && panelOf("dev:4").verdicts == 0);
  CHECK(logHas("Battery of dev:1 no longer looks too big for its solar panel", "info"));
  CHECK(logHas("Battery of dev:3 no longer looks short of backup", "info"));
  CHECK(logHas("Solar panel of dev:4 is no longer said to barely keep up", "info"));
  CHECK(gLog.size() == 3);
  CHECK_TEXT(emailLines(end + kDaySec + 3600.0), "null");
  CHECK_TEXT(alertsSent(), "dev:1 big, dev:3 backup, dev:4 margin");
  CHECK(gLiveJ == 0);
}

// (k) The battery's lines in the serial log, and the day's line with the LOAD's energy, for an id
// of CLIENT_ID_MAX (47) characters: whole, within the serial log's 160 characters with the end.
// The margin's line is the longest: its figure, under 2.5 days as it begins, has three characters.
// The day's line is given at its widest figures: the most minutes a day keeps, the most volts and
// watts a report may give, and the most Wh of use a day keeps.
static void testBatteryLinesOfLongestId() {
  freshServer();
  const char *const uid = "dev:8600000000000010000000000000000000000000001";
  CHECK(strlen(uid) == panelday::CLIENT_ID_MAX);
  setSettings(0, uid, kBigSettings);
  for (int d = 0; d < 3; ++d) useReport(uid, d, kHillProf, "55.5", 99, 300);
  const std::string big =
      std::string("Battery of ") + uid + " looks too big for its solar panel: about 3.7 A at a clear noon, C/40";
  const std::string margin = std::string("Solar panel of ") + uid +
                             " barely keeps up: its best sunny day on which the battery took all it gave covered 0.3 "
                             "days' use";
  const std::string backup = std::string("Battery of ") + uid + " lasts only 2.9 days of the site's use";
  for (const std::string &line : {big, margin, backup}) {
    CHECK(line.size() < 160 && logHas(line.c_str(), "warn"));
  }
  printf("  (the margin's line in the serial log for an id of 47 characters: %zu characters of 159)\n", margin.size());
  // The day's line at its widest figures.
  gSerial.clear();
  char json[512];
  snprintf(json, sizeof(json),
           "{\"c\":\"%s\",\"s\":\"\",\"t\":%lu,\"p\":0,\"v\":12.9,\"vs\":\"mppt\",\"solar\":{\"bv\":12.9,\"av\":0.3,"
           "\"panel\":{\"seen\":65535,\"sun\":65535,\"vMax\":200.0,\"wMax\":20000,\"use\":65535}},\"sensors\":[],"
           "\"m\":false}",
           uid, (unsigned long)(kDay0 + 3UL * kDaySec));
  gNow = (double)(kDay0 + 3UL * kDaySec) + 40.0;
  dailyNote(json, gNow - 10.0);
  const std::string line = std::string("Panel day from ") + uid +
                           ": sun for 65535 of 65535 min, 200.0 V at most, 6553.5 W at best, LOAD 65535 Wh";
  CHECK(line.size() < 160 && gSerial.find(line + "\n") != std::string::npos);
  printf("  (the day's line at its widest for an id of 47 characters: %zu characters of 159)\n", line.size());
}

// (l) Settings too large for the server to keep are answered with 413, in words that give the
// most it keeps (CLIENT_CONFIG_SNAPSHOT_PAYLOAD_MAX without the end) and what may be left out: a
// battery's model and the panel's figures can push a full config over. Other outcomes are not
// answered here.
static void testConfigTooLargeAnswer() {
  EthernetClient client;
  gPageStatus = 0;
  gPageBody.clear();
  answerConfigDispatch(client, ConfigDispatchStatus::PayloadTooLarge);
  CHECK(gPageStatus == 413);
  CHECK_TEXT(gPageBody, "Config payload too large: the server keeps at most 4,095 bytes of a client's settings. Leave "
                        "out what is not needed: the battery's model, the solar panel's model and its figures other "
                        "than the rated power, or optional sensor settings.");
  CHECK(CLIENT_CONFIG_SNAPSHOT_PAYLOAD_MAX - 1 == 4095);
  for (ConfigDispatchStatus status : {ConfigDispatchStatus::Ok, ConfigDispatchStatus::OkWithPurge,
                                      ConfigDispatchStatus::NotecardFailure, ConfigDispatchStatus::CachedOnly}) {
    gPageStatus = 0;
    gPageBody.clear();
    answerConfigDispatch(client, status);
    CHECK(gPageStatus == 0 && gPageBody.empty());
  }
}

// (m) The sizes that grew with the battery, on this harness's 32-bit layout (the lifted code's
// longs are 32 bits here, as the Opta's are): a day (two bytes of padding at its end), a panel,
// an entry of the table of panels and the table, and what waits for the file. The comment above
// struct PanelClient gives them. An entry holds its panel's estimate as well (PR 348): 20 bytes.
static void testBatterySizes() {
  CHECK(sizeof(panelday::DayMark) == 44 && sizeof(panelday::ClientPanel) == 680);
  CHECK(sizeof(panelday::Estimate) == 20);
  CHECK(sizeof(PanelClient) == 752 && sizeof(gPanelClients) == 15040 && MAX_CLIENT_METADATA == 20);
  CHECK(sizeof(panelday::Arrival) == 100 && sizeof(panelday::Arrivals) == 4004);
  printf("  (an entry of the table of panels: %zu bytes, the table %zu, what waits for the file %zu)\n",
         sizeof(PanelClient), sizeof(gPanelClients), sizeof(panelday::Arrivals));
}

// The longest message id that the server gives an email: that of a panel's or its battery's
// alert, with the longest ids that the server keeps (47 characters), the longest kind's word and a
// day's end of 10 digits, 113 characters (testVerdictAlertKeepsItsId()). An id that the sketch
// makes (buildEmailMessageId()) has 79 at the most, and goes with an email of 159 at the most.
static const std::string kLongestAlertId = std::string("dev:8600000000009990000000000000000000000000000-margin-") +
                                           "dev:8600000000000010000000000000000000000000000-4294967295";

// (n) The email alert's buffer, 2304 bytes: room for the longest alert of a panel or its battery
// (751 characters, panelday::VERDICT_ALERT_TEXT_MAX less its end) with the longest subject, its id
// at its longest (113 characters, kLongestAlertId) and ten recipients of 120 characters each,
// 2,152 bytes of JSON, and 151 more for characters that the JSON escapes (a quote takes two): with
// its id. One more goes without the id, as the sketch has it. (With the 2048 bytes before, the
// longest alert went without its id.)
static void testLongestAlertWithId() {
  freshServer();
  std::string contacts = "{\"contacts\":[";
  std::string ids;
  std::string all;
  for (int i = 0; i < MAX_EMAIL_ALERT_RECIPIENTS; ++i) {
    const std::string address = std::to_string(i) + std::string(107, 'a') + "@example.com";
    CHECK(address.size() == 120);
    contacts += std::string(i == 0 ? "" : ",") + "{\"id\":\"c" + std::to_string(i) + "\",";
    contacts += "\"email\":\"" + address + "\"}";
    ids += std::string(i == 0 ? "" : ",") + "\"c" + std::to_string(i) + "\"";
    all += (all.empty() ? "" : ",") + address;
  }
  contacts += "],\"emailAlertRecipients\":[" + ids + "]}";
  setContacts(contacts.c_str());
  CHECK(kLongestAlertId.size() == 113);
  for (size_t quotes : {(size_t)0, (size_t)151, (size_t)152}) {
    std::string message(panelday::VERDICT_ALERT_TEXT_MAX - 1, 'x');
    for (size_t q = 0; q < quotes; ++q) message[q] = '"';
    gEmails.clear();
    gSerial.clear();
    bool failed = true;
    CHECK(sendEmailAlert("TankAlarm Solar Panel", message.c_str(), nullptr, &failed, kLongestAlertId.c_str()) == 1 &&
          !failed);
    CHECK(gEmails.size() == 1);
    if (gEmails.size() != 1) continue;
    const Email &sent = gEmails[0];
    CHECK(sent.message == message && sent.to == all && sent.subject == "TankAlarm Solar Panel");
    const bool withId = quotes <= 151;
    CHECK((gSerial.find("Email alert too large with its message id - retrying without it") == std::string::npos) ==
          withId);
    CHECK(sent.id == (withId ? kLongestAlertId : std::string()));
    CHECK(sent.bodyLength == (withId ? 2152U + quotes : 2152U + quotes - 121U));
    printf("  (the longest alert with %zu quotes: %zu bytes of JSON%s)\n", quotes, sent.bodyLength,
           withId ? " with its id" : ", without its id");
  }
  setContacts(kContactsOne);
  CHECK(gLiveJ == 0);
}

// (o) Two panels of 35 W (kLabel70): 70 W in all, a figure that no label shows, as the label of
// each panel says 35 W. The serial log's line, the email, the daily email's line and the site
// page's words give it as the panel's rated power, as the header's words do (tests/host/panel_day,
// testRatedPowerOfTwoPanels()). The weak panel's line keeps within the serial log's 160
// characters, whole, for an id of CLIENT_ID_MAX (47) characters at its widest, 148 characters:
// weak begun with 14 days read, as when a better day leaves the two weeks, a best of 4999.9 W
// against a rated 10000 W, as many characters as the most there can be (6553.5 W, the most that a
// day holds, and 20000 W, the most that the settings may give).
static void testWordsOfTwoPanels() {
  const auto logged = [](const std::string &message) {
    for (const LogLine &l : gLog) {
      if (l.message == message && l.level == "warn" && l.source == "panel") return true;
    }
    return false;
  };
  freshServer();
  setSettings(0, "dev:1", kLabel70);
  for (int d = 0; d < 3; ++d) profileReport("dev:1", d, kHillProf, "18.1", 111);
  CHECK(panelOf("dev:1").labelW == 70 && panelOf("dev:1").verdicts == panelday::VERDICT_WEAK);
  CHECK(logged("Solar panel of dev:1 looks weak: its best half hour in 3 days gave 18.1 W, under half its rated 70 W"));
  const std::string words =
      "the solar panel looks weak: its best half hour in 3 days gave 18.1 W, under half its rated 70 W";
  CHECK_TEXT(alertsSent(), "dev:1 weak");
  CHECK(!gEmails.empty() && gEmails[0].message.find("dev:1: " + words + ". On 3 of those days") == 0);
  // "Label" is said only of the figures of one panel, which the email asks to check.
  CHECK(!gEmails.empty() && countOf(gEmails[0].message, "label") == 1 &&
        gEmails[0].message.find("check the label figures in the client's settings.") != std::string::npos);
  const double end = (double)(kDay0 + 2UL * kDaySec);
  CHECK_TEXT(emailLines(end + 3600.0), "{\"panels\":[{\"client\":\"dev:1\",\"text\":\"" + words + "\"}]}");
  CHECK(pageJson("dev:1").find("\"txt\":\"" + words + "\",\"pk\":18.1,\"lbl\":70}") != std::string::npos);

  freshServer();
  const char *const uid = "dev:8600000000000010000000000000000000000000001";
  CHECK(strlen(uid) == panelday::CLIENT_ID_MAX);
  setSettings(0, uid, "{\"solarPanel\":{\"watts\":10000}}");
  profileReport(uid, 0, kHillProf, "6000.0", 60000);
  for (int d = 1; d < 14; ++d) profileReport(uid, d, kHillProf, "4999.9", 60000);
  CHECK((panelOf(uid).verdicts & panelday::VERDICT_WEAK) == 0);
  gLog.clear();
  profileReport(uid, 14, kHillProf, "4999.9", 60000);
  CHECK(panelOf(uid).labelW == 10000 && panelOf(uid).verdicts == panelday::VERDICT_WEAK);
  const std::string line = std::string("Solar panel of ") + uid +
                           " looks weak: its best half hour in 14 days gave 4999.9 W, under half its rated 10000 W";
  CHECK(line.size() == 148 && logged(line));
  printf("  (the weak panel's line in the serial log for an id of 47 characters: %zu characters of 159)\n",
         line.size());
  CHECK(gLiveJ == 0);
}

// (p) A daily report tries none of its client's emails (the review's thirty-first round): it makes
// every email that its client owes due at once (notePanelDay()), whatever its day changed, and the
// pass of loop() after it tries them in the turn's order, with the other clients' that are due
// (retryOwedPanelAlerts()). Three ways:
//   - dev:2's report comes in the pause after a refused pass: nothing is tried until the pause is
//     over, and that pass begins at the turn, with dev:2's weak email, not with its dropping-out
//     email, the first of its two;
//   - dev:2's third day, a minute after the pass that sent its battery's too big email, makes its
//     margin's email and its backup's owed: the pass right after the report sends both, though the
//     client's emails were tried a minute before;
//   - the same with the margin's email refused: that pass stops there, as at any refusal, and the
//     next, 5 minutes later, begins with the backup's, the email after it, and ends with the
//     margin's.
static void testReportMakesEmailsDue() {
  // Every panel email is refused. dev:1 owes its dropping-out email, dev:2 its dropping-out email
  // and its weak panel's. The pass after dev:1's report of day 8 is refused at its email, and
  // dev:2's reports come in the pause after that refusal; then the passes, 5 minutes apart, take
  // the three emails in turn.
  freshServer();
  setSettings(0, "dev:2", kLabel70);
  gCardRefusing = "the solar panel";  // in every panel email
  gMillis = 1000000;
  dropBegins("dev:1", "");
  for (int d = 0; d < 7; ++d) profileReport("dev:2", d, kHillProf, "18.1", 111);
  dailyReport("dev:2", "", kDay0 + 7UL * kDaySec, 266);
  dailyReport("dev:2", "", kDay0 + 8UL * kDaySec, 250);
  CHECK_TEXT(alertsTriedSince(0), "dev:1 drop");
  CHECK(panelOf("dev:1").owed == panelday::OWED_DROP);
  CHECK(panelOf("dev:2").owed == (panelday::OWED_DROP | panelday::OWED_WEAK));
  size_t from = 0;
  for (const char *tried : {"dev:2 drop", "dev:2 weak", "dev:1 drop", "dev:2 drop"}) {
    gMillis += 300000;
    from = gEmailTries.size();
    retryOwedPanelAlerts();
    CHECK_TEXT(alertsTriedSince(from), tried);
  }
  CHECK(turnAt(1, 1));
  // dev:2's next report, a minute after that pass, comes in the pause after its refusal: nothing is
  // tried. The pass 4 minutes after the report, the first after the pause, begins at the turn, with
  // dev:2's weak email.
  gMillis += 60000;
  from = gEmailTries.size();
  gSerial.clear();
  dailyReport("dev:2", "", kDay0 + 9UL * kDaySec, 250);
  CHECK(gEmailTries.size() == from && gSerial.find(" not sent") == std::string::npos);
  CHECK(panelOf("dev:2").owed == (panelday::OWED_DROP | panelday::OWED_WEAK) && turnAt(1, 1));
  gMillis += 239999;
  retryOwedPanelAlerts();
  CHECK(gEmailTries.size() == from);
  gMillis += 1;
  retryOwedPanelAlerts();
  CHECK_TEXT(alertsTriedSince(from), "dev:2 weak");
  CHECK(turnAt(1, 2));
  // Then on in turn, as the passes go without reports.
  for (const char *tried : {"dev:1 drop", "dev:2 drop", "dev:2 weak"}) {
    gMillis += 300000;
    from = gEmailTries.size();
    retryOwedPanelAlerts();
    CHECK_TEXT(alertsTriedSince(from), tried);
  }
  CHECK(gEmails.empty() && gLiveJ == 0);

  // dev:2 (kBigSettings) takes 300 Wh a day from the charger's LOAD output. Its first day owes the
  // battery's too big email, which the pass after its report cannot send, and a pass 5 minutes on
  // sends it. Its third day, a minute after that pass, owes the margin's email and the backup's:
  // the pass right after the report sends both (way 0), or is refused at the margin's, and the next
  // pass, 5 minutes later, sends the backup's and then the margin's (way 1).
  for (int way = 0; way < 2; ++way) {
    freshServer();
    setSettings(0, "dev:2", kBigSettings);
    gCardRefusing = "TankAlarm";  // in every email's subject
    gMillis = 1000000;
    useReport("dev:2", 0, kHillProf, "55.5", 99, 300);
    useReport("dev:2", 1, kHillProf, "55.5", 99, 300);
    CHECK_TEXT(alertsTriedSince(0), "dev:2 big");
    CHECK(panelOf("dev:2").owed == panelday::OWED_BIG);
    gCardRefusing.clear();
    gMillis += 300000;
    retryOwedPanelAlerts();
    CHECK_TEXT(alertsSent(), "dev:2 big");
    gMillis += 60000;
    if (way == 1) gCardRefusing = "the panel's best sunny day";  // in the margin's email
    from = gEmailTries.size();
    useReport("dev:2", 2, kHillProf, "55.5", 99, 300);
    if (way == 0) {
      CHECK_TEXT(alertsTriedSince(from), "dev:2 margin, dev:2 backup");
    } else {
      CHECK_TEXT(alertsTriedSince(from), "dev:2 margin");
      CHECK(panelOf("dev:2").owed == (panelday::OWED_MARGIN | panelday::OWED_BACKUP));
      CHECK(fileOwed("dev:2") == (panelday::OWED_MARGIN | panelday::OWED_BACKUP) && turnAt(0, 6));
      gCardRefusing.clear();
      from = gEmailTries.size();
      gMillis += 299999;
      retryOwedPanelAlerts();
      CHECK(gEmailTries.size() == from);
      gMillis += 1;
      retryOwedPanelAlerts();
      CHECK_TEXT(alertsTriedSince(from), "dev:2 backup, dev:2 margin");
    }
    CHECK_TEXT(alertsSent(), way == 0 ? "dev:2 big, dev:2 margin, dev:2 backup"
                                      : "dev:2 big, dev:2 backup, dev:2 margin");
    CHECK(panelOf("dev:2").owed == 0 && fileOwed("dev:2") == 0 && gLiveJ == 0);
  }
}

// (p) at random: tables of 2 to 8 clients, each owing some of the seven kinds of email (weak, too
// small and the margin never two of them), all of which the Notecard refuses, over ten hours of
// loop()'s passes, one a minute. The clients' daily reports come at random minutes, half of them
// with an email newly owed, and each makes its client's emails due at once, as notePanelDay()
// does; the minute's pass is the one after it. Each email that is owed and due is tried by a pass
// within as many passes as there are emails owed while it waits (retryOwedPanelAlerts()), counted
// from its last try: the passes that no refusal held back in which it was owed and its client
// due, against the emails owed at any of them. (A report that held its client's emails back for 5
// minutes instead, as a try does, would let a pass in that time move the turn past them: here 511
// of 11,994 waits took more passes than there were emails owed.)
static std::vector<std::string> listItems(const std::string &list) {
  std::vector<std::string> items;
  for (size_t at = 0; at < list.size();) {
    const size_t end = list.find(", ", at);
    items.push_back(list.substr(at, end == std::string::npos ? std::string::npos : end - at));
    if (end == std::string::npos) break;
    at = end + 2;
  }
  return items;
}
static void testReportMakesEmailsDueAtRandom() {
  static const char *const kKinds[PANEL_ALERT_KINDS] = {"drop", "weak", "small", "shade", "big", "margin", "backup"};
  uint32_t seed = 20261208u;
  auto random = [&seed](uint32_t n) {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 8) % n;
  };
  // An email newly owed, with its verdict (the margin's and the backup's are told without their
  // figures, which need days that the panel does not have: see owes()).
  const auto owe = [](PanelClient &held, uint8_t kind) {
    panelday::ClientPanel &panel = held.panel;
    const uint8_t oneOf = panelday::VERDICT_WEAK | panelday::VERDICT_SMALL | panelday::VERDICT_MARGIN;
    if ((kPanelAlertVerdict[kind] & oneOf) != 0 && (panel.verdicts & oneOf) != 0) return;
    panel.owed |= kPanelAlertOwed[kind];
    if ((panel.verdicts & kPanelAlertVerdict[kind]) == 0) sayByHand(panel, kind);  // the dropping out too
  };
  struct Wait {
    int duePasses = 0;
    std::set<std::string> owedSeen;
  };
  long reports = 0, waits = 0, late = 0;
  for (int table = 0; table < 100; ++table) {
    freshServer();
    gCardRefusing = "TankAlarm";  // in every email's subject
    gMillis = 1000000 + random(300000);
    const int clients = 2 + (int)random(7);
    for (int c = 0; c < clients; ++c) {
      char uid[16];
      snprintf(uid, sizeof(uid), "dev:%d", c + 1);
      owes(uid, 0, 0);
      PanelClient *held = findPanelClient(uid);
      if (held == nullptr) continue;
      for (uint8_t kind = 0; kind < PANEL_ALERT_KINDS; ++kind) {
        if (random(3) == 0) owe(*held, kind);
      }
      held->alertTryMillis = gMillis;  // as if they had just been tried
    }
    std::map<std::string, Wait> waiting;  // by "<who> <kind>"
    long lateHere = 0;
    for (int minute = 0; minute < 600; ++minute) {
      gMillis += 60000;
      if (random(40) == 0) {
        PanelClient &held = gPanelClients[random(gPanelClientCount)];
        if (random(2) == 0) owe(held, (uint8_t)random(PANEL_ALERT_KINDS));
        if (held.panel.owed != 0) held.alertTryMillis = (uint32_t)(gMillis - PANEL_ALERT_RETRY_MS);  // notePanelDay()
        ++reports;
      }
      std::vector<std::string> owed;
      for (uint8_t i = 0; i < gPanelClientCount; ++i) {
        for (uint8_t kind = 0; kind < PANEL_ALERT_KINDS; ++kind) {
          if ((gPanelClients[i].panel.owed & kPanelAlertOwed[kind]) != 0) {
            owed.push_back(std::string(gPanelClients[i].clientUid) + " " + kKinds[kind]);
          }
        }
      }
      if (!gPanelAlertRefused || (uint32_t)(millis() - gPanelAlertRefusedMillis) >= PANEL_ALERT_RETRY_MS) {
        for (const std::string &email : owed) {
          Wait &wait = waiting[email];
          const PanelClient *held = findPanelClient(email.substr(0, email.find(' ')).c_str());
          if (held != nullptr && (uint32_t)(millis() - held->alertTryMillis) >= PANEL_ALERT_RETRY_MS) ++wait.duePasses;
          wait.owedSeen.insert(owed.begin(), owed.end());
        }
      }
      const size_t from = gEmailTries.size();
      retryOwedPanelAlerts();
      for (const std::string &email : listItems(alertsTriedSince(from))) {
        const auto it = waiting.find(email);
        if (it == waiting.end()) continue;
        ++waits;
        if (it->second.duePasses > (int)it->second.owedSeen.size()) ++lateHere;
        waiting.erase(it);
      }
    }
    CHECK(lateHere == 0);
    CHECK(gEmails.empty() && gLiveJ == 0);
    late += lateHere;
  }
  printf("  (owed emails with reports at random: %ld reports, %ld waits ended by a try, %ld of them with more passes "
         "than emails owed)\n", reports, waits, late);
}

// (q) Nothing holds the addresses of the email alert's recipients to the 120 characters that its
// buffer has room for (sendEmailAlert()). For the longest alert (751 characters, with the panel's
// subject, the longest id, kLongestAlertId, and nothing to escape), ten addresses of up to 135
// characters each leave room for its id, and of up to 147 for the alert without it. Longer still,
// it is dropped: the serial log and the transmission log say so, and sendEmailAlert() gives 0 and
// leaves `failed` false, as for an email that another try would not change. A panel's or a
// battery's alert dropped so counts as told (sendOwedPanelAlerts()): it is no longer owed, in the
// file of panel days too, and no pass tries it again, while the site page and the daily email
// still say what it would have told. An alert of 159 characters, the longest of the others, goes
// to the same ten addresses.
static std::string tenRecipients(size_t length) {
  std::string contacts = "{\"contacts\":[";
  std::string ids;
  for (int i = 0; i < 10; ++i) {
    const std::string address = std::to_string(i) + std::string(length - 13, 'a') + "@example.com";
    contacts += std::string(i == 0 ? "" : ",") + "{\"id\":\"c" + std::to_string(i) + "\",";
    contacts += "\"email\":\"" + address + "\"}";
    ids += std::string(i == 0 ? "" : ",") + "\"c" + std::to_string(i) + "\"";
  }
  return contacts + "],\"emailAlertRecipients\":[" + ids + "]}";
}
static void testAddressesLongerThanTheBufferHolds() {
  const auto dropped = []() {
    for (const Transmission &t : gTransmissions) {
      if (t.type == "email" && t.status == "error" && t.detail == "Alert payload too large") return true;
    }
    return false;
  };
  freshServer();
  CHECK(MAX_EMAIL_ALERT_RECIPIENTS == 10);
  const std::string longest(panelday::VERDICT_ALERT_TEXT_MAX - 1, 'x');
  struct Way {
    size_t length;  // of each of the ten addresses
    int sent;       // 1 with the id, 0 without it, -1 dropped
    size_t bodyLength;
  };
  for (const Way &way : {Way{135, 1, 2302}, Way{136, 0, 2191}, Way{147, 0, 2301}, Way{148, -1, 0}}) {
    setContacts(tenRecipients(way.length).c_str());
    gEmails.clear();
    gSerial.clear();
    gTransmissions.clear();
    const size_t tries = gEmailTries.size();
    bool failed = true;
    CHECK(sendEmailAlert("TankAlarm Solar Panel", longest.c_str(), nullptr, &failed, kLongestAlertId.c_str()) ==
          (way.sent >= 0 ? 1 : 0));
    CHECK(!failed);
    CHECK((gSerial.find("Email alert too large with its message id - retrying without it") != std::string::npos) ==
          (way.sent <= 0));
    CHECK((gSerial.find("ERROR: email alert payload exceeds buffer - dropped") != std::string::npos) == (way.sent < 0));
    CHECK(dropped() == (way.sent < 0));
    CHECK(gEmails.size() == (way.sent >= 0 ? 1U : 0U));
    CHECK(gEmailTries.size() == tries + (way.sent >= 0 ? 1U : 0U));  // a dropped one never reaches the Notecard
    if (gEmails.size() != 1) continue;
    CHECK(gEmails[0].message == longest && gEmails[0].id == (way.sent == 1 ? kLongestAlertId : std::string()));
    CHECK(gEmails[0].bodyLength == way.bodyLength);
    if (gEmails[0].bodyLength != way.bodyLength) printf("  %zu bytes of JSON\n", gEmails[0].bodyLength);
  }

  // Ten addresses of 200 characters: the weak panel's alert of dev:1 and the battery's too big
  // alert of dev:2 are dropped at the reports that make them owed, and count as told.
  freshServer();
  setContacts(tenRecipients(200).c_str());
  setSettings(0, "dev:1", kLabel70);
  setSettings(1, "dev:2", kBigSettings);
  gMillis = 1000000;
  for (int d = 0; d < 3; ++d) profileReport("dev:1", d, kHillProf, "18.1", 111);
  profileReport("dev:2", 2, kHillProf, "55.5", 99);
  CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_WEAK && panelOf("dev:2").verdicts == panelday::VERDICT_BIG);
  CHECK(panelOf("dev:1").owed == 0 && panelOf("dev:2").owed == 0);
  CHECK(fileOwed("dev:1") == 0 && fileOwed("dev:2") == 0);
  CHECK(countOf(gSerial, "ERROR: email alert payload exceeds buffer - dropped\n") == 2);
  CHECK(countOf(gSerial, " not sent, trying again") == 0);
  CHECK(gEmails.empty() && gEmailTries.empty() && dropped());
  for (int pass = 0; pass < 3; ++pass) {
    gMillis += 300000;
    retryOwedPanelAlerts();
  }
  CHECK(gEmailTries.empty() && countOf(gSerial, "exceeds buffer") == 2);
  // The site page and the daily email still say both.
  CHECK(pageJson("dev:1").find("\"st\":\"weak\"") != std::string::npos);
  CHECK(pageJson("dev:2").find("\"st\":\"bigBattery\"") != std::string::npos);
  const std::string lines = emailLines((double)(kDay0 + 2UL * kDaySec) + 3600.0);
  CHECK(lines.find("the solar panel looks weak") != std::string::npos);
  CHECK(lines.find("is too big for the solar panel") != std::string::npos);
  // The longest of the other alerts goes to the same ten addresses, with its id.
  const std::string other(159, 'y');
  bool failed = true;
  CHECK(sendEmailAlert("TankAlarm Alert", other.c_str(), nullptr, &failed) == 1 && !failed);
  CHECK(gEmails.size() == 1 && !gEmails[0].id.empty());
  setContacts(kContactsOne);
  CHECK(gLiveJ == 0);
}

// ---------------------------------------------------------------------------------------------
// An owed email and settings that changed after the client's last day; the daily email's id
// ---------------------------------------------------------------------------------------------
// Passes of the owed emails, each PANEL_ALERT_RETRY_MS after the one before.
static void passesOf(int n) {
  for (int i = 0; i < n; ++i) {
    gMillis += 300000;
    retryOwedPanelAlerts();
  }
}
// The daily report of day `d` as profileReport() sends it, taken while the first allocation of
// the lifted code fails, and the others work: the server's read of the settings at the day
// (panelSettingsFor()), which then gives the settings held.
static void profileReportFirstReadFails(const char *uid, int d, const char *prof, const char *pk, unsigned wh) {
  char json[512];
  snprintf(json, sizeof(json),
           "{\"c\":\"%s\",\"s\":\"\",\"t\":%lu,\"p\":0,\"v\":12.9,\"vs\":\"mppt\","
           "\"solar\":{\"bv\":12.9,\"av\":0.3,\"panel\":{\"seen\":1440,\"sun\":829,\"vMax\":19.2,\"wMax\":54.9,"
           "\"pk\":%s,\"wh\":%u,\"prof\":\"%s\"}},\"sensors\":[],\"m\":false}",
           uid, (unsigned long)(kDay0 + (uint32_t)d * kDaySec), pk, wh, prof);
  JsonDocument doc;
  CHECK(deserializeJson(doc, json) == DeserializationError::Ok);
  gNow = (double)(kDay0 + (uint32_t)d * kDaySec) + 40.0;
  heapLeft(0, 1);
  handleDaily(doc, gNow - 10.0);
  CHECK(gAlloc.failed == 1);
  heapLeft(-1);
}
// The settings of kBigSettings with the capacity corrected to 75 Ah.
static const char *const kBig75Settings =
    "{\"solarPanel\":{\"watts\":70},\"batteryConfig\":{\"batteryType\":1,\"nominalVoltage\":12,\"capacityAh\":75}}";

// (r) An owed email whose verdict reads a figure of the client's settings that a person changed
// after the client's last day (kPanelAlertReads[]: the rated power, the battery's capacity, or its
// type and voltage) is not sent with the old figure: it waits for the client's next day, which
// judges the days with the new figures and takes it back, or sends it with them. It stays owed
// meanwhile, in the file too, and over a restart. An email whose verdict reads none of the changed
// figures goes out as before. Settings that cannot be read hold nothing back. (Before, a pass sent
// "the battery (150 Ah) is too big ..." after the capacity was corrected to 75 Ah.)
// Way 0: the weak panel's email is refused at the pass after its report, the rated power is taken
// out, and the Notecard takes emails again before the next report: no email, and the next day takes
// it back. Way 1: 150 Ah of AGM on 70 W with 300 Wh a day, all three battery emails owed (the
// Notecard refuses them: the pass after the first report is refused at the too big email, and the
// turn is past it), the capacity corrected to 75 Ah: the margin's email (which reads no capacity)
// goes out at the next pass, the two that read the capacity wait; the next report takes back the
// battery that is too big, and sends the backup's email with 75 Ah. Way 2: only figures that are
// not judged change (the models, the site, and the rated power written as two panels of 35 W): all
// three go out at the next pass. Way 3: the shade's email, which reads no setting, goes out at the
// next pass after the rated power is taken out. Way 4: the battery's type changes (AGM to LiFePO4)
// with the capacity as it was: all three wait, the settings are read again only when the client's
// emails are next due, and the next report takes back the two that no longer hold and sends the
// margin's with the lithium figures. Way 5: as way 1, with a restart while the two wait: they are
// read back from the file and still wait. Way 6: as way 1, but the server no longer holds the
// client's settings: nothing waits, and all three go out with the figures they were judged with.
// Way 7: as way 1, but the pass's first read of the settings, for the margin's email, gets no
// memory: that one and the backup's go out with the figures they were judged with, and the too big
// email, which the pass comes to at the end of its round, has them read again, and waits. Way 8:
// the server's read of the settings at a day gets no memory, so the day is judged with the rated
// power held (70 W) where the settings have 30 W now, and the weak panel's verdict begins: its
// email waits from the first pass after that very report, and the next day, judged with 30 W, takes
// it back.
static void testOwedEmailWaitsForChangedSettings() {
  for (int way = 0; way < 9; ++way) {
    freshServer();
    gMillis = 1000000;
    int days = 0;
    if (way == 0 || way == 3) {
      setSettings(0, "dev:1", kLabel70);
      gCardRefusing = "the solar panel";
      const int n = way == 0 ? 3 : 4;
      for (; days < n; ++days) {
        profileReport("dev:1", days, way == 0 ? kHillProf : kNotchProf, way == 0 ? "18.1" : "55.5", way == 0 ? 111 : 300);
      }
      CHECK(panelOf("dev:1").owed == (way == 0 ? panelday::OWED_WEAK : panelday::OWED_SHADE));
      setSettings(0, "dev:1", "{\"site\":\"North\"}");
    } else if (way == 8) {
      setSettings(0, "dev:1", kLabel70);
      for (; days < 2; ++days) profileReport("dev:1", days, kHillProf, "18.1", 111);
      CHECK(panelOf("dev:1").verdicts == 0 && panelOf("dev:1").labelW == 70);
      setSettings(0, "dev:1", "{\"solarPanel\":{\"watts\":30}}");
      gLog.clear();
      profileReportFirstReadFails("dev:1", days++, kHillProf, "18.1", 111);
      CHECK(logHas("Solar panel of dev:1 looks weak: its best half hour in 3 days gave 18.1 W, under half its "
                   "rated 70 W",
                   "warn"));
      CHECK(panelOf("dev:1").verdicts == panelday::VERDICT_WEAK && panelOf("dev:1").labelW == 70);
      CHECK(panelOf("dev:1").owed == panelday::OWED_WEAK && fileOwed("dev:1") == panelday::OWED_WEAK);
    } else {
      setSettings(0, "dev:1", kBigSettings);
      gCardRefusing = "TankAlarm";
      for (; days < 3; ++days) useReport("dev:1", days, kHillProf, "55.5", 99, 300);
      CHECK(panelOf("dev:1").owed == (panelday::OWED_BIG | panelday::OWED_MARGIN | panelday::OWED_BACKUP));
      setSettings(0, "dev:1",
                  way == 2   ? "{\"site\":\"South\",\"solarPanel\":{\"model\":\"KC35\",\"watts\":35,\"count\":2},"
                               "\"batteryConfig\":{\"batteryType\":1,\"nominalVoltage\":12,\"capacityAh\":150,"
                               "\"model\":\"D31T\"}}"
                  : way == 4 ? "{\"solarPanel\":{\"watts\":70},\"batteryConfig\":{\"batteryType\":5,\"nominalVoltage\":12,"
                               "\"capacityAh\":150}}"
                             : kBig75Settings);
      if (way == 5) {
        restartServer({"dev:1"});
        gMillis = 1000000;
        CHECK(panelOf("dev:1").owed == (panelday::OWED_BIG | panelday::OWED_MARGIN | panelday::OWED_BACKUP));
        CHECK(panelOf("dev:1").batteryAh == 150);
      } else if (way == 6) {
        gClientConfigCount = 0;  // none held
      }
    }
    CHECK(gEmails.empty());
    gCardRefusing.clear();
    if (way == 7) {
      heapLeft(0, 1);  // the first allocation of the pass, the read's, fails
      passesOf(1);
      CHECK(gAlloc.failed == 1);
      heapLeft(-1);
      passesOf(2);
    } else {
      passesOf(3);
    }
    const char *const kAtPass[] = {"",
                                   "dev:1 margin",
                                   "dev:1 margin, dev:1 backup, dev:1 big",
                                   "dev:1 shade",
                                   "",
                                   "dev:1 margin",
                                   "dev:1 margin, dev:1 backup, dev:1 big",
                                   "dev:1 margin, dev:1 backup",
                                   ""};
    const uint8_t kOwedAfter[] = {panelday::OWED_WEAK,
                                  panelday::OWED_BIG | panelday::OWED_BACKUP,
                                  0,
                                  0,
                                  panelday::OWED_BIG | panelday::OWED_MARGIN | panelday::OWED_BACKUP,
                                  panelday::OWED_BIG | panelday::OWED_BACKUP,
                                  0,
                                  panelday::OWED_BIG,
                                  panelday::OWED_WEAK};
    CHECK_TEXT(alertsSent(), kAtPass[way]);
    CHECK(panelOf("dev:1").owed == kOwedAfter[way] && fileOwed("dev:1") == kOwedAfter[way]);
    if (panelOf("dev:1").owed != kOwedAfter[way]) printf("  way %d: owed 0x%02x after the passes\n", way, panelOf("dev:1").owed);
    for (const Email &e : gEmails) {
      // With the capacity corrected, no email gives the old one: those that would wait.
      CHECK((way != 1 && way != 5) || e.message.find("150 Ah") == std::string::npos);
    }
    if (way == 6) {
      // Settings that the server does not hold: the emails go out with the figures they were judged
      // with.
      CHECK(gEmails.size() == 3 && gEmails[2].message.find("the battery (150 Ah) is too big") != std::string::npos);
    } else if (way == 7) {
      // Settings whose read got no memory: so do the emails that it was made for.
      CHECK(gEmails.size() == 2 && gEmails[1].message.find("the battery (150 Ah) lasts only") != std::string::npos);
    }
    if (way == 4) {
      // The settings are read again only when the client's emails are next due: not at each of the
      // passes of loop() in between, which make no allocation at all, and then once.
      heapLeft(1000000);
      for (int i = 0; i < 50; ++i) retryOwedPanelAlerts();
      gMillis += 299999;
      retryOwedPanelAlerts();
      CHECK(gAlloc.left == 1000000 && gAlloc.failed == 0);
      gMillis += 1;
      retryOwedPanelAlerts();
      const long reads = 1000000 - gAlloc.left;
      CHECK(reads > 0 && gAlloc.failed == 0);
      for (int i = 0; i < 50; ++i) retryOwedPanelAlerts();
      CHECK(1000000 - gAlloc.left == reads);
      heapLeft(-1);
      CHECK(gEmails.empty() && panelOf("dev:1").owed == kOwedAfter[way]);
    }
    gEmails.clear();
    gLog.clear();
    if (way == 0 || way == 8) {
      profileReport("dev:1", days, kHillProf, "18.1", 111);
      CHECK(logHas("Solar panel of dev:1 no longer looks weak", "info"));
      CHECK(panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0 && panelOf("dev:1").verdicts == 0);
      passesOf(3);
      CHECK_TEXT(alertsSent(), "");
    } else if (way == 1 || way == 5) {
      useReport("dev:1", days, kHillProf, "55.5", 99, 300);
      CHECK(logHas("Battery of dev:1 no longer looks too big for its solar panel", "info"));
      CHECK_TEXT(alertsSent(), "dev:1 backup");
      CHECK(gEmails.size() == 1 && gEmails[0].message.find("the battery (75 Ah) lasts only 1.4 days") != std::string::npos);
      CHECK(panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0);
    } else if (way == 4) {
      useReport("dev:1", days, kHillProf, "55.5", 99, 300);
      CHECK(logHas("Battery of dev:1 no longer looks too big for its solar panel", "info"));
      CHECK(logHas("Battery of dev:1 no longer looks short of backup", "info"));
      // Lithium: no rate rule, its own margin and usable share. The margin still holds, and its
      // email gives the lithium figures.
      CHECK_TEXT(alertsSent(), "dev:1 margin");
      CHECK(gEmails.size() == 1 &&
            gEmails[0].message.find("A lithium battery gives back about 95% of the charge it takes") != std::string::npos);
      CHECK(panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0 && panelOf("dev:1").verdicts == panelday::VERDICT_MARGIN);
    }
  }
}

// (s) An email that waits for its client's next day keeps nothing else back: two clients owe the
// battery's three emails, which the Notecard refused (the pass after the first one's first report,
// at its too big email: the turn is past that), and the first one's capacity is corrected to 75 Ah.
// At the next pass the first one's margin email goes out and its two others wait, the second one's
// emails go in turn until its margin email is refused, and the turn moves past that one alone. At
// the pass after, the second one's last two go out, the first one's two still wait, and the turn
// stays where it was: an email that waits is not a refusal. The first one's next report takes back
// its battery that is too big, and sends the backup's email with 75 Ah.
static void testWaitingEmailHoldsNothingBack() {
  freshServer();
  setSettings(0, "dev:1", kBigSettings);
  setSettings(1, "dev:2", kBigSettings);
  gMillis = 1000000;
  gCardRefusing = "TankAlarm";
  for (int d = 0; d < 3; ++d) {
    useReport("dev:1", d, kHillProf, "55.5", 99, 300);
    useReport("dev:2", d, kHillProf, "55.5", 99, 300);
  }
  const uint8_t all = panelday::OWED_BIG | panelday::OWED_MARGIN | panelday::OWED_BACKUP;
  CHECK(panelOf("dev:1").owed == all && panelOf("dev:2").owed == all && gEmails.empty());
  CHECK_TEXT(alertsTriedSince(0), "dev:1 big");
  CHECK(turnAt(0, 5));
  setSettings(0, "dev:1", kBig75Settings);
  gCardRefusing = "dev:2: the panel's best";  // the second client's margin email
  passesOf(1);
  CHECK_TEXT(alertsSent(), "dev:1 margin, dev:2 big");
  CHECK(panelOf("dev:1").owed == (panelday::OWED_BIG | panelday::OWED_BACKUP));
  CHECK(panelOf("dev:2").owed == (panelday::OWED_MARGIN | panelday::OWED_BACKUP));
  CHECK(turnAt(1, 6) && gPanelAlertRefused);
  CHECK(fileOwed("dev:1") == (panelday::OWED_BIG | panelday::OWED_BACKUP));
  gEmails.clear();
  gCardRefusing.clear();
  passesOf(1);
  CHECK_TEXT(alertsSent(), "dev:2 backup, dev:2 margin");
  CHECK(panelOf("dev:1").owed == (panelday::OWED_BIG | panelday::OWED_BACKUP) && panelOf("dev:2").owed == 0);
  CHECK(turnAt(1, 6) && !gPanelAlertRefused);
  CHECK(fileOwed("dev:1") == (panelday::OWED_BIG | panelday::OWED_BACKUP) && fileOwed("dev:2") == 0);
  gEmails.clear();
  passesOf(3);
  CHECK(gEmails.empty());
  useReport("dev:1", 3, kHillProf, "55.5", 99, 300);
  CHECK(logHas("Battery of dev:1 no longer looks too big for its solar panel", "info"));
  CHECK_TEXT(alertsSent(), "dev:1 backup");
  CHECK(gEmails.size() == 1 && gEmails[0].message.find("the battery (75 Ah) lasts only 1.4 days") != std::string::npos);
  CHECK(panelOf("dev:1").owed == 0 && fileOwed("dev:1") == 0);
  CHECK(gLiveJ == 0);
}

// (u) A daily report that reaches the server twice (the review's eighteenth round). Notehub's
// route from the clients passes the body of a client's note on, as it is, into a note of the
// server's own. When it repeats a call that did not answer in time but had added the note, or the
// call is sent again by hand from the route's log, the server gets a second note of the report,
// with another time. A report whose time the server takes gives its day the same end in both,
// and the day replaces itself. Before, one without (the client's clock not set, or ahead of the
// note by more than ten minutes) had its day kept once at each note's time, and a short day so
// counted twice or more toward the dropping out: here it began the dropping out on its own.
static void reportNote(const char *uid, double t, double noteEpoch, unsigned sunMin, const char *volts = "12.9") {
  char json[512];
  snprintf(json, sizeof(json),
           "{\"c\":\"%s\",\"s\":\"Silas\",\"t\":%.0f,\"p\":0,\"v\":%s,\"vs\":\"mppt\","
           "\"solar\":{\"bv\":%s,\"av\":0.3,\"panel\":{\"seen\":1440,\"sun\":%u,\"vMax\":19.2,\"wMax\":54.9}},"
           "\"sensors\":[],\"m\":false}",
           uid, t, volts, volts, sunMin);
  gNow = noteEpoch + 10.0;
  dailyNote(json, noteEpoch);
}
static void testReportArrivesTwice() {
  const std::string::size_type npos = std::string::npos;
  const char *const kAgain = "Daily report from dev:860000000000001 arrived again: its panel day was taken the first time\n";
  // A client whose clock is not set ("t" 0): seven good days of its own time before, then a short
  // day that ends at its note's time. Notehub repeats the call 30 s, a minute and 5 minutes on.
  freshServer();
  for (int d = 0; d < 7; ++d) dailyReport(kSilas, "Silas", kDay0 + (uint32_t)d * kDaySec, 829);
  const double first = (double)(kDay0 + 7UL * kDaySec) + 30.0;
  gSerial.clear();
  reportNote(kSilas, 0.0, first, 266);
  CHECK(panelOf(kSilas).strip.size() == 8 && gSerial.find("arrived again") == npos);
  reportNote(kSilas, 0.0, first + 30.0, 266);
  reportNote(kSilas, 0.0, first + 90.0, 266);
  reportNote(kSilas, 0.0, first + 390.0, 266);
  // One day, the first note's; nothing begins; the file has it once.
  CHECK(panelOf(kSilas).strip.size() == 8);
  CHECK(panelOf(kSilas).strip.newest() != nullptr && panelOf(kSilas).strip.newest()->end == (uint32_t)first);
  CHECK(panelOf(kSilas).usualSunMin == 0 && gEmails.empty());
  CHECK(countOf(gSerial, kAgain) == 3);
  CHECK(fileText().find(std::to_string((uint32_t)first + 30U)) == npos);
  CHECK(fileText().find(std::to_string((uint32_t)first + 90U)) == npos);
  CHECK(fileText().find(std::to_string((uint32_t)first + 390U)) == npos);
  // The next day's report, another short day, is a report of its own: 2 of the last 3 days
  // short, and the email goes out, once, also when that report comes twice.
  reportNote(kSilas, 0.0, first + kDaySec, 250);
  CHECK(panelOf(kSilas).strip.size() == 9 && panelOf(kSilas).usualSunMin == 829 && gEmails.size() == 1);
  reportNote(kSilas, 0.0, first + kDaySec + 60.0, 250);
  CHECK(panelOf(kSilas).strip.size() == 9 && gEmails.size() == 1);
  CHECK(countOf(gSerial, kAgain) == 4);

  // A clock more than ten minutes ahead of both notes: each note's time, before.
  freshServer();
  const double note = (double)kDay0 + 30.0;
  reportNote(kSilas, note + 1200.0, note, 600);
  reportNote(kSilas, note + 1200.0, note + 60.0, 600);
  CHECK(panelOf(kSilas).strip.size() == 1 && panelOf(kSilas).strip.newest()->end == (uint32_t)note);
  // Ahead of the first note by more than ten minutes, and of the repeat by less: the first has
  // the note's time, the repeat its own.
  freshServer();
  reportNote(kSilas, note + 700.0, note, 600);
  reportNote(kSilas, note + 700.0, note + 300.0, 600);
  CHECK(panelOf(kSilas).strip.size() == 1 && panelOf(kSilas).strip.newest()->end == (uint32_t)note);

  // A report with a time of its own the server takes: one day before as now, whether the second
  // note is a repeat of the route's or the same note handled again.
  freshServer();
  dailyReport(kSilas, "Silas", kDay0, 600);
  dailyReport(kSilas, "Silas", kDay0, 600);
  reportNote(kSilas, (double)kDay0, (double)kDay0 + 300.0, 600);
  CHECK(panelOf(kSilas).strip.size() == 1 && panelOf(kSilas).strip.newest()->end == kDay0);

  // Reports that differ are a day each, also when they come seconds apart (a Notecard that sends
  // two days' reports at once after a time without a link), and also when no more than the
  // battery's voltage differs.
  freshServer();
  reportNote(kSilas, 0.0, note, 600);
  reportNote(kSilas, 0.0, note + 5.0, 610);
  reportNote(kSilas, 0.0, note + 10.0, 610, "12.8");
  CHECK(panelOf(kSilas).strip.size() == 3);
  CHECK(gSerial.find("arrived again") == npos);
  // A report is known by the whole of its body, not by its solar block: two days of a client
  // whose clock is set, with the same figures in that block, are two days.
  freshServer();
  reportNote(kSilas, (double)kDay0, (double)kDay0 + 30.0, 600);
  reportNote(kSilas, (double)(kDay0 + kDaySec), (double)(kDay0 + kDaySec) + 30.0, 600);
  CHECK(panelOf(kSilas).strip.size() == 2 && gSerial.find("arrived again") == npos);

  // While the file of panel days is still to be taken up, the repeat does not wait: the day of
  // the first note does, and the repeat is known by it.
  freshServer();
  gPanelDaysTaken = false;
  reportNote(kSilas, 0.0, note, 600);
  reportNote(kSilas, 0.0, note + 30.0, 600);
  CHECK(gPanelWaiting.size() == 1);
  CHECK(countOf(gSerial, "Daily report from dev:860000000000001 arrived again: its panel day waits for the file of "
                         "panel days\n") == 1);
  CHECK(gSerial.find(kAgain) == npos);
  gPanelDaysTaken = true;

  // How far back it knows a report: among the last REPORTS_TAKEN_MAX that brought a day. Here
  // the other client's reports, one a day, come between the first note and the repeat. (A limit
  // named in the description: a repeat after more is a day of its own.)
  freshServer();
  reportNote(kSilas, 0.0, note, 600);
  for (uint32_t d = 0; d + 1 < panelday::REPORTS_TAKEN_MAX; ++d) {
    dailyReport("dev:2", "East", kDay0 + 3600U + d * kDaySec, 700);
  }
  reportNote(kSilas, 0.0, note + 60.0, 600);
  CHECK(panelOf(kSilas).strip.size() == 1 && countOf(gSerial, kAgain) == 1);
  dailyReport("dev:2", "East", kDay0 + 3600U + (panelday::REPORTS_TAKEN_MAX - 1U) * kDaySec, 700);
  reportNote(kSilas, 0.0, note + 120.0, 600);
  CHECK(panelOf(kSilas).strip.size() == 2 && countOf(gSerial, kAgain) == 1);

  // Nor after a restart, which loses what RAM held (a limit named in the description).
  freshServer();
  reportNote(kSilas, 0.0, note, 600);
  restartServer({kSilas});
  reportNote(kSilas, 0.0, note + 60.0, 600);
  CHECK(panelOf(kSilas).strip.size() == 2 && gSerial.find("arrived again") == npos);
}

// (v) A daily report whose day waited for the file of panel days and was not taken in its turn
// (the review's twentieth round). A report is known by its hash once its day is taken into the
// table; while the day waits, the repeat finds it among what waits. Before, the hash was kept as
// the day began to wait. A day that the full table then had no place for, or one that gave way
// among more than wait, so left its report known: sent again once there was room, it brought no
// day, though a report whose day the table had no place for is to be handled again when it comes
// again (notePanelDay()), as at a server that read the file at its start.
static void testReportOfADayNotTaken() {
  const std::string::size_type npos = std::string::npos;
  const char *const kAgain = "Daily report from dev:30 arrived again: its panel day was taken the first time\n";
  const char *const kWaits = "Daily report from dev:30 arrived again: its panel day waits for the file of panel days\n";
  // A table full of panels heard of within two days of the report's day, from a file that does
  // not open at the start.
  std::string twenty;
  for (int c = 0; c < MAX_CLIENT_METADATA; ++c) {
    char line[96];
    snprintf(line, sizeof(line), "{\"c\":\"dev:%d\",\"pd\":[1,0,0,%lu,0,0]}\n",
             c + 1, (unsigned long)(kDay0 + (unsigned long)c));
    twenty += line;
  }
  const double end = (double)(kDay0 + kDaySec);
  freshServer();
  writeFileText(twenty);
  loseRam({});
  gOpensToFail = 1;
  loadPanelDays();
  CHECK(!gPanelDaysTaken && gPanelClientCount == 0);
  // dev:30's report, with a time of its own, waits; the route's repeat of it finds it waiting.
  reportNote("dev:30", end, end + 30.0, 700);
  reportNote("dev:30", end, end + 60.0, 700);
  CHECK(gPanelWaiting.size() == 1 && countOf(gSerial, kWaits) == 1 && gSerial.find(kAgain) == npos);
  // The file is read: its twenty panels were all heard of within two days of the day, and none
  // gives way to it.
  gSerial.clear();
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && gPanelClientCount == MAX_CLIENT_METADATA && findPanelClient("dev:30") == nullptr);
  CHECK(gSerial.find("WARNING: Panel days full (20) - those of dev:30 are not kept\n") != npos);
  // Sent again while the table is full, the report is handled again, and not kept again.
  gSerial.clear();
  reportNote("dev:30", end, end + 90.0, 700);
  CHECK(gSerial.find("arrived again") == npos);
  CHECK(gSerial.find("WARNING: Panel days full (20) - those of dev:30 are not kept\n") != npos);
  CHECK(findPanelClient("dev:30") == nullptr);
  // A client is removed, which makes room: sent again, the report brings its day.
  CHECK(removeClientMetadata("dev:5"));
  gSerial.clear();
  reportNote("dev:30", end, end + 120.0, 700);
  CHECK(gSerial.find("arrived again") == npos);
  CHECK(panelOf("dev:30").strip.size() == 1 && panelOf("dev:30").strip.newest() != nullptr &&
        panelOf("dev:30").strip.newest()->end == (uint32_t)end);
  // Its day is taken now, and the next repeat brings none.
  reportNote("dev:30", end, end + 150.0, 700);
  CHECK(countOf(gSerial, kAgain) == 1 && panelOf("dev:30").strip.size() == 1);

  // A day that gives way among more than wait (ARRIVALS_MAX): its report is not known either,
  // and sent again after the file is read it brings its day.
  const std::string one = "{\"c\":\"dev:1\",\"pd\":[1,0,0," + std::to_string(kDay0) + ",0,0]}\n";
  freshServer();
  writeFileText(one);
  loseRam({});
  gOpensToFail = 1;
  loadPanelDays();
  reportNote("dev:30", end, end + 30.0, 700);
  for (uint32_t i = 0; i < panelday::ARRIVALS_MAX; ++i) {
    panelNote("dev:2", (uint32_t)end + 3600U + i * 60U, 26);
  }
  CHECK(gPanelWaiting.size() == panelday::ARRIVALS_MAX && gPanelWaiting.dropped() == 1);
  CHECK(gPanelWaiting.lastOf("dev:30") == 0);  // the oldest: dev:30's day gave way
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && findPanelClient("dev:30") == nullptr && findPanelClient("dev:2") != nullptr);
  gSerial.clear();
  reportNote("dev:30", end, end + 60.0, 700);
  CHECK(gSerial.find("arrived again") == npos);
  CHECK(panelOf("dev:30").strip.size() == 1 && panelOf("dev:30").strip.newest() != nullptr &&
        panelOf("dev:30").strip.newest()->end == (uint32_t)end);

  // A day that waits and is taken in its turn: from then on its report is known, also that of a
  // client whose clock is not set, whose repeat would be a day of its own.
  freshServer();
  writeFileText(one);
  loseRam({});
  gOpensToFail = 1;
  loadPanelDays();
  reportNote("dev:30", 0.0, end + 30.0, 700);
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && panelOf("dev:30").strip.size() == 1);
  gSerial.clear();
  reportNote("dev:30", 0.0, end + 90.0, 700);
  CHECK(countOf(gSerial, kAgain) == 1 && panelOf("dev:30").strip.size() == 1);
  // And so is the report of a day that is taken in its turn and then removed with its client, as
  // at the server that read the file first.
  freshServer();
  writeFileText(one);
  loseRam({});
  gOpensToFail = 1;
  loadPanelDays();
  reportNote("dev:30", 0.0, end + 30.0, 700);
  CHECK(removeClientMetadata("dev:30") && gPanelWaiting.size() == 2);  // the removal waits behind the day
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && findPanelClient("dev:30") == nullptr && gPanelWaiting.size() == 0);
  gSerial.clear();
  reportNote("dev:30", 0.0, end + 90.0, 700);
  CHECK(countOf(gSerial, kAgain) == 1 && findPanelClient("dev:30") == nullptr);

  // A day older than all the days that its client's panel keeps is not taken either, here or in
  // its turn after it waited: sent again, its report does what it did the first time.
  const char *const kOld = "Panel day from dev:30 is older than the days this server keeps: not kept\n";
  const double late = (double)(kDay0 + 16UL * kDaySec);
  freshServer();
  for (uint32_t d = 1; d <= panelday::STRIP_DAYS; ++d) dailyReport("dev:30", "Thirty", kDay0 + d * kDaySec, 700);
  CHECK(panelOf("dev:30").strip.size() == panelday::STRIP_DAYS);
  gSerial.clear();
  reportNote("dev:30", (double)kDay0, late, 700);
  reportNote("dev:30", (double)kDay0, late + 30.0, 700);
  CHECK(countOf(gSerial, kOld) == 2 && gSerial.find("arrived again") == npos);
  loseRam({});
  gOpensToFail = 1;
  loadPanelDays();
  gSerial.clear();
  reportNote("dev:30", (double)kDay0, late + 60.0, 700);
  reportNote("dev:30", (double)kDay0, late + 90.0, 700);
  CHECK(!gPanelDaysTaken && gPanelWaiting.size() == 1 && countOf(gSerial, kWaits) == 1);
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && panelOf("dev:30").strip.size() == panelday::STRIP_DAYS && countOf(gSerial, kOld) == 1);
  reportNote("dev:30", (double)kDay0, late + 120.0, 700);
  CHECK(countOf(gSerial, kOld) == 2 && gSerial.find(kAgain) == npos);
}

// (t) The daily email that is too large leaves out its id, and then its solar panel lines. Once the
// lines are out, the id may fit again: it then goes back in, so that the bridge can still tell the
// server's own retry of the note.add from a second email. A report that fits with everything is as
// it was, and one that fits only without both goes without both. The id goes back in only where
// there is memory for it, and never as a null. (Before, a report that lost its lines never got its
// id back.)
static void testDailyEmailIdBackWithoutTheLines() {
  freshServer();
  for (int d = 0; d < 3; ++d) dailyReport("dev:2", "East", kDay0 + (uint32_t)d * kDaySec, d == 2 ? 0 : 700, 1440, d == 2 ? ",\"dark\":30" : "");
  for (int d = 0; d < 3; ++d) dailyReport("dev:3", "", kDay0 + (uint32_t)d * kDaySec, d == 2 ? 12 : 700);
  const double now = (double)(kDay0 + 2UL * kDaySec) + 3600.0;
  JsonDocument probe;
  fillEmail(probe, 0);
  addPanelsToDailyEmail(probe, now);
  std::string whole;
  serializeJson(probe, whole);
  const size_t full = measureJson(probe);
  probe.remove("id");
  const size_t noId = measureJson(probe);
  probe.remove("panels");
  const size_t bare = measureJson(probe);
  const size_t idLength = full - noId;    // the id with its name, quotes and comma
  const size_t linesLength = noId - bare; // the panels' lines, the same
  CHECK(whole.size() == full && linesLength > idLength + 1);
  const size_t kLimit = MAX_EMAIL_BUFFER - 1;  // the longest body that is sent
  const std::string kIdOut = "Daily email too large with its message id - retrying without it\n";
  const std::string kLinesOut = "Daily email too large with its solar panel lines - retrying without them\n";
  const std::string kIdBack = "Daily email fits without its solar panel lines - sending it with its message id\n";
  char body[MAX_EMAIL_BUFFER];
  struct Case {
    size_t pad;          // characters added to the body
    bool id, panels;     // what the body sent still has
    size_t length;       // of the body sent; 0: none is
    const char *serial;  // what the serial log says: the lines above, as i (id out), l (lines out), b (id back)
  };
  const Case kCases[] = {
      {0, true, true, full, ""},                                                // fits with everything: as it was
      {kLimit - noId + 1, true, false, bare + idLength + kLimit - noId + 1, "ilb"},  // fits with its id only without the lines
      {kLimit - bare - idLength, true, false, kLimit, "ilb"},                  // ... to the character
      {kLimit - bare - idLength + 1, false, false, kLimit + 1 - idLength, "il"},  // one more: without both
      {kLimit - bare, false, false, kLimit, "il"},                             // without both, to the character
  };
  for (const Case &c : kCases) {
    JsonDocument doc;
    fillEmail(doc, c.pad);
    gSerial.clear();
    memset(body, '#', sizeof(body));
    const size_t len = dailyEmailBody(doc, now, body, sizeof(body));
    CHECK(len == c.length);
    if (len != c.length) printf("  pad %zu: length %zu, want %zu\n", c.pad, len, c.length);
    std::string said;
    for (const char *s = c.serial; *s != '\0'; ++s) said += *s == 'i' ? kIdOut : *s == 'l' ? kLinesOut : kIdBack;
    CHECK_TEXT(gSerial, said);
    if (len != c.length) continue;
    CHECK(strlen(body) == len);
    CHECK(countOf(body, "\"id\":\"srv-1796371200-1\"") == (c.id ? 1U : 0U) && countOf(body, "\"id\"") == (c.id ? 1U : 0U));
    CHECK((strstr(body, "\"panels\"") != nullptr) == c.panels);
    CHECK(strstr(body, "null") == nullptr);
    CHECK(strstr(body, "\"to\":\"ops@example.com\"") != nullptr && strstr(body, "\"levelInches\":43.8") != nullptr);
    if (c.pad == 0) CHECK_TEXT(std::string(body), whole);
  }
  // The heap runs out as the id goes back in: the email goes without both, and with no "id" of null.
  // (The id's text is the last allocation of the body: the lines' strings come before it.)
  {
    const size_t pad = kLimit - noId + 1;
    JsonDocument doc;
    fillEmail(doc, pad);
    heapLeft(1000000);
    CHECK(dailyEmailBody(doc, now, body, sizeof(body)) == bare + idLength + pad);
    const long used = 1000000 - gAlloc.left;
    heapLeft(-1);
    CHECK(used > 1);
    fillEmail(doc, pad);
    gSerial.clear();
    memset(body, '#', sizeof(body));
    heapLeft(used - 1);
    const size_t len = dailyEmailBody(doc, now, body, sizeof(body));
    const long failed = gAlloc.failed;
    heapLeft(-1);
    CHECK(failed == 1);
    CHECK(len == bare + pad);
    CHECK(strlen(body) == len && strstr(body, "\"id\"") == nullptr && strstr(body, "null") == nullptr);
    CHECK(strstr(body, "\"panels\"") == nullptr && strstr(body, "\"levelInches\":43.8") != nullptr);
    CHECK_TEXT(gSerial, kIdOut + kLinesOut);
  }
}

// ---------------------------------------------------------------------------------------------
// The panel estimates while the saved client settings are there and not read (Copilot's review
// of the master merge: STORE_CLIENT_CONFIGS unread, memory holding none of them)
// ---------------------------------------------------------------------------------------------
// A file's text without the lines of the client `uid`.
static std::string withoutClientLines(const std::string &text, const char *uid) {
  const std::string key = std::string("\"c\":\"") + uid + "\"";
  std::string out;
  size_t at = 0;
  while (at < text.size()) {
    size_t end = text.find('\n', at);
    end = end == std::string::npos ? text.size() : end + 1;
    const std::string line = text.substr(at, end - at);
    if (line.find(key) == std::string::npos) out += line;
    at = end;
  }
  return out;
}
// The estimate that the table holds of the client `uid` (an empty one when it has no entry).
static panelday::Estimate estimateOf(const char *uid) {
  panelday::Estimate none;
  memset(&none, 0, sizeof(none));
  const PanelClient *held = findPanelClient(uid);
  return held ? held->estimate : none;
}
static bool sameEstimate(const panelday::Estimate &a, const panelday::Estimate &b) {
  return a.lastEnd == b.lastEnd && memcmp(a.pkTenths, b.pkTenths, sizeof(a.pkTenths)) == 0 &&
         memcmp(a.vocTenths, b.vocTenths, sizeof(a.vocTenths)) == 0 &&
         memcmp(a.harvestDays, b.harvestDays, sizeof(a.harvestDays)) == 0 &&
         memcmp(a.fillDays, b.fillDays, sizeof(a.fillDays)) == 0 && a.count == b.count && a.entered == b.entered &&
         a.volts == b.volts;
}
static const char *const kTwoPanels = "{\"solarPanel\":{\"count\":2}}";
static const char *const kThreePanels = "{\"solarPanel\":{\"count\":3}}";
static const char *const kOnePanel = "{\"solarPanel\":{\"count\":1}}";
// The saved client settings could not be read (loadClientConfigSnapshots()): memory holds none.
static void settingsUnread() {
  gClientConfigCount = 0;
  memset(gClientConfigs, 0, sizeof(gClientConfigs));
  gStored[STORE_CLIENT_CONFIGS] = TANKALARM_STORED_UNREAD;
}

// The file of estimates is not taken up while the settings are unread: its read would drop the
// line of a client that has settings and no entry in the table of panels (its days file lost
// it), as a removed client's (readPanelEstimates()). It waits, no try of its own is counted, it is
// neither read nor written, and the days that arrive wait in their strips; once the settings read,
// the next try takes it up with every line, and the days that waited fold. So after a restore
// that brings the file and whose reload of the settings failed.
static void testEstimatesWaitForUnreadSettings() {
  const size_t npos = std::string::npos;
  freshServer();
  setSettings(0, "dev:1", kTwoPanels);
  setSettings(1, "dev:2", kOnePanel);
  for (int d = 0; d < 3; ++d) {
    profileReport("dev:1", d, kHillProf, "18.1", 111);
    profileReport("dev:2", d, kHillProf, "18.1", 111);
  }
  gMillis += 300000;
  loopEstimates();  // the pass reads both records' settings
  dfuPanels();
  const std::string estimates = hostText(kEstimatesFile);
  CHECK(linesIn(estimates) == 3 && estimates.find("\"c\":\"dev:1\"") != npos &&
        estimates.find("\"c\":\"dev:2\"") != npos);
  const panelday::Estimate kept1 = estimateOf("dev:1");
  const panelday::Estimate kept2 = estimateOf("dev:2");
  CHECK(kept2.lastEnd == kDay0 + 2 * kDaySec && kept2.count == 1 && kept2.known == 1);
  CHECK(kept1.lastEnd == kDay0 + 2 * kDaySec && kept1.count == 2);
  // The file of panel days without dev:2 (a file given up after its tries, say): its estimate is
  // in the file of estimates alone.
  writeFileText(withoutClientLines(fileText(), "dev:2"));

  // A start with the settings unread.
  loseRam({});
  settingsUnread();
  gLog.clear();
  gRenames = 0;
  gEstimateOpens = 0;
  gEstimateWrites = 0;
  loadPanelDays();
  CHECK(gPanelDaysTaken && findPanelClient("dev:1") != nullptr && findPanelClient("dev:2") == nullptr);
  CHECK(!gPanelEstimatesTaken && gPanelEstimatesLoadTries == 0 && gEstimateOpens == 0);
  CHECK(gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_NONE);  // no try taken down
  CHECK(gSerial.find("Panel estimates wait for the saved client settings to be read, trying again in 5 minutes\n") !=
        npos);
  CHECK(gLog.empty());
  // Two hours of tries while they stay unread, and a day of dev:1 among them.
  profileReport("dev:1", 3, kHillProf, "18.1", 111);
  for (int n = 0; n < 24; ++n) {
    gMillis += 300000;
    loopEstimates();
  }
  dfuPanels();  // and a firmware update: nothing to write
  CHECK(!gPanelEstimatesTaken && gPanelEstimatesLoadTries == 0 && gEstimateOpens == 0 && gEstimateWrites == 0);
  CHECK(gRenames == 0 && hostText(kEstimatesFile) == estimates);
  CHECK(estimateOf("dev:1").lastEnd == 0 && panelOf("dev:1").strip.size() == 4);  // the day waits in the strip
  // They read (serviceStoredFiles()): the next try takes the file up, a try sooner is not made.
  setSettings(0, "dev:1", kTwoPanels);
  setSettings(1, "dev:2", kOnePanel);
  gStored[STORE_CLIENT_CONFIGS] = TANKALARM_STORED_READ;
  gMillis += 60000;
  loopEstimates();
  CHECK(!gPanelEstimatesTaken && gEstimateOpens == 0);
  gMillis += 240000;
  loopEstimates();
  CHECK(gPanelEstimatesTaken && gPanelEstimatesLoadTries == 0 && gStored[STORE_PANEL_ESTIMATES] == TANKALARM_STORED_READ);
  CHECK(findPanelClient("dev:2") != nullptr && sameEstimate(estimateOf("dev:2"), kept2));
  CHECK(estimateOf("dev:1").lastEnd == kDay0 + 3 * kDaySec);  // the day that waited, folded
  CHECK(estimateOf("dev:1").known == 1 && estimateOf("dev:2").known == 1);
  dfuPanels();
  const std::string after = hostText(kEstimatesFile);
  CHECK(linesIn(after) == 3 && after.find("\"c\":\"dev:1\"") != npos && after.find("\"c\":\"dev:2\"") != npos);
  CHECK(gRenames == 0);

  // A restore that brings the file of estimates, and whose reload of the settings fails.
  writeEstimatesText(estimates);  // performFtpRestoreDetailed()'s write of it
  settingsUnread();
  gEstimateOpens = 0;
  gEstimateWrites = 0;
  gSerial.clear();
  gPanelEstimatesRestored = true;
  takeUpRestoredPanelEstimates();
  CHECK(!gPanelEstimatesTaken && gPanelEstimatesLoadTries == 0 && gEstimateOpens == 0 && gEstimateWrites == 0);
  CHECK(gSerial.find("Panel estimates wait for the saved client settings to be read") != npos);
  for (int n = 0; n < 3; ++n) {
    gMillis += 300000;
    loopEstimates();
  }
  CHECK(!gPanelEstimatesTaken && gEstimateOpens == 0 && gEstimateWrites == 0 && hostText(kEstimatesFile) == estimates);
  setSettings(0, "dev:1", kTwoPanels);
  setSettings(1, "dev:2", kOnePanel);
  gStored[STORE_CLIENT_CONFIGS] = TANKALARM_STORED_READ;
  gMillis += 300000;
  loopEstimates();
  CHECK(gPanelEstimatesTaken && gEstimateOpens >= 1 && gEstimateWrites == 1);  // merged, and written at once
  const std::string merged = hostText(kEstimatesFile);
  CHECK(linesIn(merged) == 3 && merged.find("\"c\":\"dev:2\"") != npos);
  CHECK(estimateOf("dev:1").known == 1 && estimateOf("dev:2").known == 1);
  removeEstimatesFiles();
  gStored[STORE_CLIENT_CONFIGS] = TANKALARM_STORED_NONE;
}

// A record's settings are not taken as none while they are unread: after a restore whose reload
// of them failed, a record that holds a count of panels does not fold the day that arrives (it
// waits in its strip), loop()'s pass reads nothing and tries again PANEL_DAYS_RETRY_MS later, and
// the page shows no estimate. Once they read, the pass takes the restored count, which clears the
// record (another count of panels), and the day that waited folds into the cleared record. A
// record without a count folds its day, and its settings are read once they can be.
static void testEstimateSettingsWaitWhileUnread() {
  freshServer();
  setSettings(0, "dev:1", kTwoPanels);
  setSettings(1, "dev:2", "{}");
  for (int d = 0; d < 4; ++d) {
    profileReport("dev:1", d, kHillProf, "18.1", 111);
    profileReport("dev:2", d, kHillProf, "18.1", 111);
  }
  gMillis += 300000;
  loopEstimates();
  const panelday::Estimate before = estimateOf("dev:1");
  CHECK(before.known == 1 && before.count == 2 && before.lastEnd == kDay0 + 3 * kDaySec);
  CHECK(before.harvestDays[0] + before.harvestDays[1] > 0);
  CHECK(estimateOf("dev:2").known == 1 && estimateOf("dev:2").count == 0);
  CHECK(pageJson("dev:1").find("\"pe\"") != std::string::npos);
  // A restore whose settings enter three panels, and whose reload of them fails. It brings no file
  // of estimates: every record's settings are to be read again.
  settingsUnread();
  takeUpRestoredPanelEstimates();
  CHECK(estimateOf("dev:1").known == 0 && estimateOf("dev:2").known == 0);
  gPanelEstimateInputsRefused = false;
  profileReport("dev:1", 4, kHillProf, "18.1", 111);
  CHECK(gPanelEstimateInputsRefused);
  CHECK(sameEstimate(estimateOf("dev:1"), before) && estimateOf("dev:1").known == 0);  // the day waits
  CHECK(panelOf("dev:1").strip.size() == 5);
  profileReport("dev:2", 4, kHillProf, "18.1", 111);
  CHECK(estimateOf("dev:2").lastEnd == kDay0 + 4 * kDaySec && estimateOf("dev:2").known == 0);  // no count: folded
  CHECK(pageJson("dev:1").find("\"pe\"") == std::string::npos);
  for (int n = 0; n < 12; ++n) {
    gMillis += 300000;
    loopEstimates();
  }
  CHECK(sameEstimate(estimateOf("dev:1"), before) && estimateOf("dev:1").known == 0);
  CHECK(estimateOf("dev:2").known == 0);
  // They read: the next pass takes the three panels, clears the record, folds the day that waited.
  setSettings(0, "dev:1", kThreePanels);
  setSettings(1, "dev:2", "{}");
  gStored[STORE_CLIENT_CONFIGS] = TANKALARM_STORED_READ;
  gMillis += 300000;
  loopEstimates();
  const panelday::Estimate after = estimateOf("dev:1");
  CHECK(after.known == 1 && after.count == 3 && after.lastEnd == kDay0 + 4 * kDaySec);
  CHECK(after.harvestDays[0] + after.harvestDays[1] <= 1);  // cleared: the day that waited at the most
  CHECK(estimateOf("dev:2").known == 1);
  CHECK(!gPanelEstimateInputsRefused);
  gStored[STORE_CLIENT_CONFIGS] = TANKALARM_STORED_NONE;
  removeEstimatesFiles();
}

// ---------------------------------------------------------------------------------------------
// A client removed while the file of panel estimates waits to be read (Copilot's review 5 of PR
// 348). A removal finds no estimate of the client in memory then (no day folds before the file is
// taken up), so it marks nothing for the file, and the read that takes the file up later found the
// client's line: it merged it into an entry of the client that a daily report had made since, or
// made an entry for the client's settings, read since where they were unread at the removal, and
// merged it there. The old panels' power, Voc and day counts were back. The read drops the line of
// a client removed while the file waited, whatever the table holds of it by then, and the file is
// written without it.
// ---------------------------------------------------------------------------------------------
// removeClientData()'s removal of the client's settings (its config snapshot), which
// removeClientMetadata() leaves out: memory holds them no more.
static void dropSettings(const char *uid) {
  for (uint8_t i = 0; i < gClientConfigCount; ++i) {
    if (strcmp(gClientConfigs[i].uid, uid) == 0) {
      for (uint8_t j = i; j + 1 < gClientConfigCount; ++j) gClientConfigs[j] = gClientConfigs[j + 1];
      --gClientConfigCount;
      memset(&gClientConfigs[gClientConfigCount], 0, sizeof(gClientConfigs[0]));
      return;
    }
  }
}
// The line of the client `uid` in a file of estimates, with its id taken out ("" for none).
static std::string estimateLineOf(const std::string &text, const char *uid) {
  const std::string key = std::string("\"c\":\"") + uid + "\"";
  const size_t at = text.find(key);
  if (at == std::string::npos) return "";
  const size_t begin = text.rfind('\n', at) + 1;
  const size_t end = text.find('\n', at);
  std::string line = text.substr(begin, end - begin);
  line.replace(line.find(key), key.size(), "\"c\":\"\"");
  return line;
}
// After the try that takes the file up: dev:1, removed while the file waited and back since with
// day 3, has the record of a client that is new with that day (dev:3), its line in the file is
// dev:3's but for the id, and dev:2 kept its record.
static void checkRemovedComesBackNew(const panelday::Estimate &kept2, const char *part) {
  const unsigned long before = gFailures;
  const panelday::Estimate back = estimateOf("dev:1");
  CHECK(gPanelEstimatesTaken && findPanelClient("dev:1") != nullptr && findPanelClient("dev:3") != nullptr);
  CHECK(sameEstimate(back, estimateOf("dev:3")));
  CHECK(back.lastEnd == kDay0 + 3 * kDaySec && back.count == 0 && back.harvestDays[0] + back.harvestDays[1] <= 1);
  CHECK(sameEstimate(estimateOf("dev:2"), kept2));
  const std::string file = hostText(kEstimatesFile);
  CHECK(linesIn(file) == 4 && estimateLineOf(file, "dev:1") != "");
  CHECK(estimateLineOf(file, "dev:1") == estimateLineOf(file, "dev:3"));
  if (gFailures != before) printf("  (in: %s)\n", part);
}
static void testRemovedWhileEstimatesUnread() {
  const size_t npos = std::string::npos;
  // Two clients' estimates in their file, and their days in theirs.
  freshServer();
  setSettings(0, "dev:1", kTwoPanels);
  setSettings(1, "dev:2", kOnePanel);
  for (int d = 0; d < 3; ++d) {
    profileReport("dev:1", d, kHillProf, "18.1", 111);
    profileReport("dev:2", d, kHillProf, "18.1", 111);
  }
  gMillis += 300000;
  loopEstimates();  // the pass reads both records' settings
  dfuPanels();
  const std::string estimates = hostText(kEstimatesFile);
  const std::string days = fileText();
  const panelday::Estimate kept1 = estimateOf("dev:1");
  const panelday::Estimate kept2 = estimateOf("dev:2");
  CHECK(linesIn(estimates) == 3 && linesIn(days) == 2 && kept1.count == 2 && kept2.count == 1);
  CHECK(kept1.lastEnd == kDay0 + 2 * kDaySec && kept1.harvestDays[0] + kept1.harvestDays[1] > 1);

  // (1) A start whose read of the estimates fails: the panel days are taken up, the estimates wait
  // for loop()'s next try. dev:1 is removed with its settings, and reports again before the try, as
  // a new client, dev:3, does with the same day.
  loseRam({});
  gEstimateOpensToFail = 1;  // the look finds the file, and it does not open
  gEstimateWrites = 0;
  loadPanelDays();
  CHECK(gPanelDaysTaken && !gPanelEstimatesTaken && findPanelClient("dev:1") != nullptr);
  CHECK(estimateOf("dev:1").lastEnd == 0);  // nothing folds before the file is taken up
  CHECK(removeClientMetadata("dev:1"));
  dropSettings("dev:1");
  CHECK(findPanelClient("dev:1") == nullptr && gEstimateWrites == 0 && hostText(kEstimatesFile) == estimates);
  CHECK(fileText().find("\"c\":\"dev:1\"") == npos);  // the panel days are written at once
  profileReport("dev:1", 3, kHillProf, "18.1", 111);
  profileReport("dev:3", 3, kHillProf, "18.1", 111);
  CHECK(findPanelClient("dev:1") != nullptr && estimateOf("dev:1").lastEnd == 0);
  gMillis += 300000;
  loopEstimates();
  checkRemovedComesBackNew(kept2, "removed after the start's read failed");

  // (2) The removal waits for the file of panel days (their read failed at the start), and the
  // estimates' read fails as the days are taken up at loop()'s next try: the removal is carried out
  // then, with the estimates still to be read.
  writeFileText(days);
  writeEstimatesText(estimates);
  setSettings(0, "dev:1", kTwoPanels);
  setSettings(1, "dev:2", kOnePanel);
  loseRam({});
  gOpensToFail = 1;
  loadPanelDays();
  CHECK(!gPanelDaysTaken && !gPanelEstimatesTaken);
  removeClientMetadata("dev:1");  // it waits
  dropSettings("dev:1");
  CHECK(gPanelWaiting.size() == 1 && gPanelWaiting.at(0).kind == panelday::ARRIVAL_GONE);
  gEstimateOpensToFail = 1;
  gMillis += 300000;
  loopPanels();
  CHECK(gPanelDaysTaken && !gPanelEstimatesTaken && gPanelEstimatesLoadTries == 1);
  CHECK(findPanelClient("dev:1") == nullptr && gPanelWaiting.size() == 0);
  profileReport("dev:1", 3, kHillProf, "18.1", 111);
  profileReport("dev:3", 3, kHillProf, "18.1", 111);
  gMillis += 300000;
  loopEstimates();
  checkRemovedComesBackNew(kept2, "the removal waited for the panel days");

  // (3) The removal while the saved client settings are unread: memory holds none to remove, so
  // dev:1's stay in their file (removeClientData()), and are back when it reads, before the
  // estimates' read. The file is not read while the settings are unread (loadPanelEstimates()).
  writeFileText(days);
  writeEstimatesText(estimates);
  loseRam({});
  settingsUnread();
  loadPanelDays();
  CHECK(gPanelDaysTaken && !gPanelEstimatesTaken && findPanelClient("dev:1") != nullptr);
  CHECK(removeClientMetadata("dev:1"));
  CHECK(findPanelClient("dev:1") == nullptr);
  setSettings(0, "dev:1", kTwoPanels);
  setSettings(1, "dev:2", kOnePanel);
  gStored[STORE_CLIENT_CONFIGS] = TANKALARM_STORED_READ;
  gEstimateWrites = 0;
  gMillis += 300000;
  loopEstimates();
  CHECK(gPanelEstimatesTaken && findPanelClient("dev:1") == nullptr);
  CHECK(sameEstimate(estimateOf("dev:2"), kept2));
  const std::string after = hostText(kEstimatesFile);
  CHECK(gEstimateWrites == 1 && linesIn(after) == 2 && after.find("\"c\":\"dev:1\"") == npos);
  CHECK(estimateLineOf(after, "dev:2") == estimateLineOf(estimates, "dev:2"));
  gStored[STORE_CLIENT_CONFIGS] = TANKALARM_STORED_NONE;

  // (4) The marks (gPanelEstimatesGone): emptied once the file is taken up; one for each client
  // however often it is removed; none for an id longer than a line's; and with more removals than
  // they hold, the oldest gives way, said on the serial line and in the server log.
  CHECK(gPanelEstimatesGoneCount == 0);  // after (3)'s take-up
  writeFileText(days);
  writeEstimatesText(estimates);
  setSettings(0, "dev:1", kTwoPanels);
  setSettings(1, "dev:2", kOnePanel);
  loseRam({});
  gEstimateOpensToFail = 1;
  loadPanelDays();
  CHECK(!gPanelEstimatesTaken && gPanelEstimatesGoneCount == 0);
  gLog.clear();
  gSerial.clear();
  char uid[24];
  for (int i = 0; i < PANEL_ESTIMATES_GONE_MAX; ++i) {
    snprintf(uid, sizeof(uid), "dev:%d", 100 + i);
    CHECK(!removeClientMetadata(uid));  // nothing of it here: its line, if any, goes at the read
  }
  CHECK(!removeClientMetadata("dev:101"));
  CHECK(!removeClientMetadata("dev:12345678901234567890123456789012345678901234"));  // 48 characters
  CHECK(gPanelEstimatesGoneCount == PANEL_ESTIMATES_GONE_MAX && panelEstimateGone("dev:100"));
  CHECK(gSerial.find("WARNING: Panel estimates") == npos && gLog.empty());
  const char *const longest = "dev:1234567890123456789012345678901234567890123";  // 47 characters, as a line's
  CHECK(!removeClientMetadata(longest));
  CHECK(gPanelEstimatesGoneCount == PANEL_ESTIMATES_GONE_MAX && !panelEstimateGone("dev:100"));
  CHECK(panelEstimateGone("dev:101") && panelEstimateGone(longest));
  CHECK(gSerial == "WARNING: Panel estimates: more clients removed than are kept while their file waits, this one's "
                   "line may come back: dev:100\n");
  CHECK(logHas("Panel estimates: a removed client's line may come back (too many removals while the file waits)",
               "warn"));
  gMillis += 300000;
  loopEstimates();
  CHECK(gPanelEstimatesTaken && gPanelEstimatesGoneCount == 0);
  CHECK(sameEstimate(estimateOf("dev:1"), kept1) && sameEstimate(estimateOf("dev:2"), kept2));  // read as written
  // A removal once the file is taken up marks nothing: its own write takes the line out
  // (testEstimateSavesAtOnce()).
  CHECK(removeClientMetadata("dev:2"));
  CHECK(gPanelEstimatesGoneCount == 0 && hostText(kEstimatesFile).find("\"c\":\"dev:2\"") == npos);
  removeEstimatesFiles();
}

// The writes of the estimates that do not wait for the daily one (Copilot's review 6 of PR 348): a
// save of the settings with another count of panels (notePanelEstimateConfig()) writes the cleared
// record at once, its lastEnd moved on to a day past the end of the save's half hour (review 7:
// testEstimateSaveRoundsToTheHalfHour()), and a write that fails is tried
// again by loop() PANEL_DAYS_RETRY_MS later; the same count changes nothing and writes nothing;
// while the file is still to be read nothing is written, and the record takes the count when the
// file is taken up. The removal of a client with an estimate (removeClientData()) writes the file at
// once without its line; that of a client whose record holds no day writes nothing.
static void testEstimateSavesAtOnce() {
  const size_t npos = std::string::npos;
  const auto noteSettings = [](const char *uid, const char *payload) {
    JsonDocument doc;
    CHECK(deserializeJson(doc, payload) == DeserializationError::Ok);
    notePanelEstimateConfig(uid, doc.as<JsonVariantConst>());
  };
  freshServer();
  setSettings(0, "dev:1", kTwoPanels);
  setSettings(1, "dev:2", kOnePanel);
  for (int d = 0; d < 3; ++d) {
    profileReport("dev:1", d, kHillProf, "18.1", 111);
    profileReport("dev:2", d, kHillProf, "18.1", 111);
  }
  gMillis += 300000;
  loopEstimates();
  dfuPanels();
  const panelday::Estimate kept1 = estimateOf("dev:1");
  CHECK(linesIn(hostText(kEstimatesFile)) == 3 && kept1.count == 2 && kept1.harvestDays[0] + kept1.harvestDays[1] > 1);
  CHECK(!gPanelEstimatesDirty);

  // Three panels, saved an hour after the last report, at 09:00:40 UTC: written at once, whatever
  // the file's daily time, and a restart takes up the record as it was written. lastEnd is a day
  // past 09:30, the end of the save's half hour.
  gNow += 3600.0;
  gMillis += 60000;
  gEstimateWrites = 0;
  setSettings(0, "dev:1", kThreePanels);
  noteSettings("dev:1", kThreePanels);
  const panelday::Estimate three = estimateOf("dev:1");
  CHECK(gEstimateWrites == 1 && !gPanelEstimatesDirty && !gPanelEstimatesSaveSoon && !gPanelEstimatesFailed);
  CHECK(three.count == 3 && three.lastEnd == kDay0 + 3 * kDaySec + 3UL * 1800UL);
  CHECK(three.pkTenths[0] == 0 && three.pkTenths[1] == 0 && three.vocTenths[0] == 0 && three.vocTenths[1] == 0);
  CHECK(three.harvestDays[0] + three.harvestDays[1] == 0 && three.fillDays[0] + three.fillDays[1] == 0);
  loseRam({});
  loadPanelDays();
  CHECK(gPanelEstimatesTaken && sameEstimate(estimateOf("dev:1"), three));
  // The same count again: nothing changes, nothing is written.
  noteSettings("dev:1", kThreePanels);
  CHECK(gEstimateWrites == 1 && !gPanelEstimatesDirty && sameEstimate(estimateOf("dev:1"), three));
  // Two panels an hour later (10:00:40, the half hour ends at 10:30), and the write fails: loop()
  // tries it again PANEL_DAYS_RETRY_MS after the try, not sooner, and the record waits in memory
  // meanwhile.
  gNow += 3600.0;
  setSettings(0, "dev:1", kTwoPanels);
  gEstimateWritesToFail = 1;
  gSerial.clear();
  noteSettings("dev:1", kTwoPanels);
  const panelday::Estimate two = estimateOf("dev:1");
  CHECK(gEstimateWrites == 2 && gPanelEstimatesDirty && gPanelEstimatesFailed);
  CHECK(gSerial.find("ERROR: Panel estimates not saved, trying again in 5 minutes\n") != npos);
  CHECK(two.count == 2 && two.lastEnd == kDay0 + 3 * kDaySec + 5UL * 1800UL);
  gMillis += 299999;
  loopEstimates();
  CHECK(gEstimateWrites == 2 && gPanelEstimatesDirty);
  gMillis += 1;
  loopEstimates();
  CHECK(gEstimateWrites == 3 && !gPanelEstimatesDirty && !gPanelEstimatesFailed && !gPanelEstimatesSaveSoon);
  loseRam({});
  loadPanelDays();
  CHECK(sameEstimate(estimateOf("dev:1"), two));

  // While the file is still to be read a save of another count changes nothing and writes nothing;
  // the record reads the settings when the file is taken up (foldPanelEstimates()), and that clear
  // asks for the write, which loop() makes.
  loseRam({});
  gEstimateOpensToFail = 1;
  loadPanelDays();
  CHECK(!gPanelEstimatesTaken);
  gEstimateWrites = 0;
  setSettings(0, "dev:1", kOnePanel);
  noteSettings("dev:1", kOnePanel);
  CHECK(gEstimateWrites == 0 && estimateOf("dev:1").lastEnd == 0 && estimateOf("dev:1").count == 0);
  gMillis += 300000;
  loopEstimates();
  const panelday::Estimate one = estimateOf("dev:1");
  CHECK(gPanelEstimatesTaken && gEstimateWrites == 1 && !gPanelEstimatesDirty);
  CHECK(one.count == 1 && one.lastEnd == two.lastEnd && one.harvestDays[0] + one.harvestDays[1] == 0);

  // The removal of a client with an estimate: the file is written at once, without its line.
  gEstimateWrites = 0;
  CHECK(removeClientMetadata("dev:2"));
  dropSettings("dev:2");
  const std::string without = hostText(kEstimatesFile);
  CHECK(gEstimateWrites == 1 && !gPanelEstimatesDirty && !gPanelEstimatesSaveSoon);
  CHECK(linesIn(without) == 2 && without.find("\"c\":\"dev:2\"") == npos && estimateLineOf(without, "dev:1") != "");
  // That of a client whose record holds no day (an entry made by its alarm note): no write of the
  // estimates, and the panel days' at once.
  panelNote("dev:4", (uint32_t)gNow, 26);
  CHECK(findPanelClient("dev:4") != nullptr && estimateOf("dev:4").lastEnd == 0);
  gWrites = 0;
  CHECK(removeClientMetadata("dev:4"));
  CHECK(gEstimateWrites == 1 && gWrites == 1 && hostText(kEstimatesFile) == without);
  CHECK(fileText().find("\"c\":\"dev:4\"") == npos);
  removeEstimatesFiles();
}

// A save of another count of panels moves lastEnd on to a day past the end of the half hour that
// the save falls in by a clock CLOCK_AHEAD_SEC (ten minutes) ahead of the server's, as a client's
// clock can be (Copilot's reviews 7 and 15 of PR 348; testEstimateSaveWithClientClockAhead()). A
// day's profile holds the SLOTS whole half hours before the one its report went out in
// (panelday::heldHalf()), so after a save at 12:49:00, 12:59:00 by such a clock, a report at
// 12:59:30 a day later still holds the half hour of 12:30, which the old panels gave for 19
// minutes of it: it is not folded, and neither raises the figures nor is counted. (Before review
// 7, lastEnd was a day past the save itself, and that report raised the power to the old panels'
// best.) After a save at 12:50:00, 13:00:00 by such a clock, no half hour of the old panels is in a
// report that ends past 13:00 a day later, and one at 13:00:30 folds, as a day close after lastEnd:
// it raises the figures and is not counted. The clock's fraction of a second counts (Copilot's
// review 8): a save at 12:50:00.5 falls in the half hour of 13:00 by a clock ten minutes ahead, and
// the report at 13:00:30.5 a day later is not folded either, though by a clock that is right it
// holds none of the old panels' half hours (the cost of the ten minutes). (Before review 15 that
// save fell in the half hour of 12:30, and that report raised the power to the old panels' best.)
static void testEstimateSaveRoundsToTheHalfHour() {
  const auto noteSettings = [](const char *uid, const char *payload) {
    JsonDocument doc;
    CHECK(deserializeJson(doc, payload) == DeserializationError::Ok);
    notePanelEstimateConfig(uid, doc.as<JsonVariantConst>());
  };
  // 13:00 UTC on the day of the third report: the end of the half hour of 12:30, the old panels'
  // best (kHillProf's highest level).
  const uint32_t halfEnd = kDay0 + 2UL * kDaySec + 5UL * 3600UL;
  char more[128];
  snprintf(more, sizeof(more), ",\"pk\":18.1,\"wh\":111,\"prof\":\"%s\"", kHillProf);
  for (int way = 0; way < 3; ++way) {
    freshServer();
    setSettings(0, "dev:1", kTwoPanels);
    for (int d = 0; d < 3; ++d) profileReport("dev:1", d, kHillProf, "18.1", 111);
    gMillis += 300000;
    loopEstimates();
    const panelday::Estimate kept = estimateOf("dev:1");
    CHECK(gPanelEstimatesTaken && kept.count == 2 && kept.lastEnd == kDay0 + 2UL * kDaySec);
    CHECK(kept.pkTenths[0] == 181 && kept.harvestDays[0] + kept.harvestDays[1] > 1);
    // One panel, saved at 12:49:00 (way 0), 12:50:00 (way 1) or 12:50:00.5 (way 2): `fast` is the
    // save's time by a clock ten minutes ahead, a minute before 13:00, at 13:00 or half a second
    // after it, by which the save of way 2 falls in the half hour that ends at 13:30.
    const double fast = way == 0 ? halfEnd - 60.0 : (way == 1 ? (double)halfEnd : halfEnd + 0.5);
    const double save = fast - panelday::CLOCK_AHEAD_SEC;
    gNow = save;
    setSettings(0, "dev:1", kOnePanel);
    noteSettings("dev:1", kOnePanel);
    const panelday::Estimate one = estimateOf("dev:1");
    CHECK(one.count == 1 && one.lastEnd == halfEnd + (way == 2 ? 1800UL : 0UL) + kDaySec);
    CHECK(one.pkTenths[0] == 0 && one.pkTenths[1] == 0 && one.harvestDays[0] + one.harvestDays[1] == 0);
    // The report 30 seconds past a day after `fast`, from a clock that is right, whose best half
    // hour is the old panels'.
    const uint32_t end = (uint32_t)(fast + kDaySec + 30.0);
    CHECK(panelday::heldHalf(end, 25) == (halfEnd - 1800UL) / 1800UL + (way == 0 ? 0UL : 48UL));
    dailyReport("dev:1", "", end, 829, 1440, more);
    CHECK(panelOf("dev:1").strip.size() == 4);  // the day is taken
    const panelday::Estimate after = estimateOf("dev:1");
    if (way != 1) {
      CHECK(after.lastEnd == one.lastEnd && after.pkTenths[0] == 0 && after.pkTenths[1] == 0);
    } else {
      CHECK(after.lastEnd == end && after.pkTenths[0] == 181);
    }
    CHECK(after.harvestDays[0] + after.harvestDays[1] == 0 && after.count == 1);
  }
}

// A client whose clock runs ahead of the server's, after a save of another count of panels
// (Copilot's review 15 of PR 348). The server takes a report's time from the client's clock where
// that is no more than CLOCK_AHEAD_SEC (ten minutes) ahead of the time its note reached Notehub
// (panelday::noteTime()), and the report's half hours are by the client's clock too, so lastEnd
// moves on to a day past the end of the half hour that the save falls in by a clock that much
// ahead of the server's. A clock two minutes ahead, and a save at 13:29:00 by the server's clock
// (13:39:00 by one ten minutes ahead): the report at 13:31 a day later by the client's clock holds
// its half hour of 13:30 on the day of the save, which began at 13:28 by the server's, before the
// save, and is not folded; the report a day after it is. (Before, lastEnd was a day past 13:30, and
// that report raised the power to the old panels' best.) A clock ten minutes ahead, the most that
// the server takes: after a save at 13:19:59 the report at 13:30:30 a day later by that clock,
// whose oldest half hour began a second after the save, folds, as a day close after lastEnd; after
// a save at 13:20:00.5 it is not folded, as that half hour began half a second before the save. A
// clock fifteen minutes ahead: the server takes the time that its note reached Notehub in place of
// the client's own, and keeps the day without its profile (notePanelDay()), so the report at
// 13:45:40 a day after a save at 13:19:00, 13:31:10 by the server's clock, whose oldest half hour
// began at 13:15, before the save, raises nothing, and nor does the report a day after it: their
// days move lastEnd on as days of no kind. (Before PR 347 kept such a day's profile out, that
// report folded, a limit.)
static void testEstimateSaveWithClientClockAhead() {
  const auto noteSettings = [](const char *uid, const char *payload) {
    JsonDocument doc;
    CHECK(deserializeJson(doc, payload) == DeserializationError::Ok);
    notePanelEstimateConfig(uid, doc.as<JsonVariantConst>());
  };
  // dev:1's report of a day that ends at `t` by its own clock, from a clock `ahead` seconds ahead
  // of the server's: it went out at t - ahead by the server's clock and reached Notehub 30 seconds
  // later. Its best half hour is the old panels' (kHillProf's highest level, at 12:30 UTC).
  const auto report = [](uint32_t t, double ahead) {
    char json[512];
    snprintf(json, sizeof(json),
             "{\"c\":\"dev:1\",\"s\":\"\",\"t\":%lu,\"p\":0,\"v\":12.9,\"vs\":\"mppt\",\"solar\":{\"bv\":12.9,"
             "\"av\":0.3,\"panel\":{\"seen\":1440,\"sun\":829,\"vMax\":19.2,\"wMax\":54.9,\"pk\":18.1,\"wh\":111,"
             "\"prof\":\"%s\"}},\"sensors\":[],\"m\":false}",
             (unsigned long)t, kHillProf);
    gNow = (double)t - ahead + 40.0;
    dailyNote(json, (double)t - ahead + 30.0);
  };
  // 13:00 UTC on the day of the third report, and the ways: how far the client's clock is ahead,
  // the save by the server's clock, the report a day later by the client's clock, and whether it
  // folds.
  const uint32_t at13 = kDay0 + 2UL * kDaySec + 5UL * 3600UL;
  struct Way {
    double ahead;
    double save;
    uint32_t t;
    bool folds;
  };
  const Way ways[] = {
      {120.0, at13 + 29.0 * 60.0, at13 + kDaySec + 31UL * 60UL, false},
      {600.0, at13 + 19.0 * 60.0 + 59.0, at13 + kDaySec + 30UL * 60UL + 30UL, true},
      {600.0, at13 + 20.0 * 60.0 + 0.5, at13 + kDaySec + 30UL * 60UL + 30UL, false},
      {900.0, at13 + 19.0 * 60.0, at13 + kDaySec + 45UL * 60UL + 40UL, false},
  };
  for (const Way &w : ways) {
    freshServer();
    setSettings(0, "dev:1", kTwoPanels);
    for (int d = 0; d < 3; ++d) profileReport("dev:1", d, kHillProf, "18.1", 111);
    gMillis += 300000;
    loopEstimates();
    const panelday::Estimate kept = estimateOf("dev:1");
    CHECK(gPanelEstimatesTaken && kept.count == 2 && kept.lastEnd == kDay0 + 2UL * kDaySec);
    CHECK(kept.pkTenths[0] == 181 && kept.harvestDays[0] + kept.harvestDays[1] > 1);
    gNow = w.save;
    setSettings(0, "dev:1", kOnePanel);
    noteSettings("dev:1", kOnePanel);
    // A day past 13:30, or past 14:00 where the save is later than 13:20 by the server's clock
    // (13:30 by one ten minutes ahead).
    const panelday::Estimate one = estimateOf("dev:1");
    const uint32_t cut = at13 + (w.save - at13 <= 20.0 * 60.0 ? 1800UL : 3600UL) + kDaySec;
    CHECK(one.count == 1 && one.lastEnd == cut && one.pkTenths[0] == 0 && one.pkTenths[1] == 0);
    // The report's oldest half hour, 13:30 on the day of the save by the client's clock, and when
    // it began by the server's.
    const double oldest = (double)panelday::heldHalf(w.t, 27) * panelday::SLOT_SEC - w.ahead;
    CHECK(panelday::heldHalf(w.t, 27) == (at13 + 1800UL) / 1800UL);
    report(w.t, w.ahead);
    // The day is taken, and ends at the client's time, or (fifteen minutes ahead) at the note's,
    // without its profile.
    const bool ownTime = w.ahead <= panelday::CLOCK_AHEAD_SEC;
    const uint32_t end = ownTime ? w.t : (uint32_t)((double)w.t - w.ahead + 30.0);
    CHECK(panelOf("dev:1").strip.size() == 4 && panelOf("dev:1").strip.newest()->end == end &&
          panelday::hasProfile(*panelOf("dev:1").strip.newest()) == ownTime);
    CHECK(ownTime ? (oldest < w.save) != w.folds : (oldest < w.save && !w.folds));
    const panelday::Estimate after = estimateOf("dev:1");
    if (w.folds) {
      CHECK(after.lastEnd == end && after.pkTenths[0] == 181);
    } else {
      // Not folded: lastEnd stays, or (fifteen minutes ahead) moves on to the day, of no kind.
      CHECK(after.lastEnd == (ownTime ? one.lastEnd : end) && after.pkTenths[0] == 0 && after.pkTenths[1] == 0);
    }
    CHECK(after.harvestDays[0] + after.harvestDays[1] == 0 && after.count == 1);
    if (!w.folds) {
      // The report a day later holds none of the old panels' half hours, and folds; fifteen
      // minutes ahead it has no profile either, and raises nothing.
      report(w.t + kDaySec, w.ahead);
      const panelday::Estimate next = estimateOf("dev:1");
      CHECK(next.lastEnd == end + kDaySec && next.pkTenths[0] == (ownTime ? 181 : 0) && next.count == 1);
    }
  }
}

// An entry that holds an estimate alone takes its client's first day or alarm (Copilot's review 16
// of PR 348): it moves to the end of the table, where a new entry goes (findOrCreatePanelClient()),
// so that the file of panel days and the turn of the owed emails are as on a server without
// estimates, also where owed emails lie on both sides of it and the turn is before it, at it, after
// it or past the table's end. Each way is run twice, with the estimate and without, and the two
// must agree.
// ---------------------------------------------------------------------------------------------
// The ids of a file's lines, in their order.
static std::string idsOfLines(const std::string &text) {
  std::string ids;
  size_t at = 0;
  while (at < text.size()) {
    size_t end = text.find('\n', at);
    end = end == std::string::npos ? text.size() : end;
    if (text.compare(at, 6, "{\"c\":\"") == 0) {
      const size_t from = at + 6;
      ids += (ids.empty() ? "" : " ") + text.substr(from, text.find('"', from) - from);
    }
    at = end + 1;
  }
  return ids;
}
// The ids of the table of panels, in its order.
static std::string tableIds() {
  std::string ids;
  for (uint8_t i = 0; i < gPanelClientCount; ++i) {
    ids += (i == 0 ? "" : " ") + std::string(gPanelClients[i].clientUid);
  }
  return ids;
}
// Whose email the next pass of the owed emails begins with: the client's id and the email's kind
// (turnAt()), or "end" for one past the end of the table.
static std::string turnText() {
  if (gPanelAlertFirst >= gPanelClientCount) return "end";
  return std::string(gPanelClients[gPanelAlertFirst].clientUid) + " " + std::to_string(gPanelAlertFirstKind);
}
struct EstimateOnlyRun {
  std::string before;  // the table before dev:2's first day or alarm
  std::string table;   // ... and after it
  std::string turn;    // the turn after it
  std::string file;    // the file of panel days after it
  std::string tried;   // what each of the next five passes of the owed emails tried, a line each
  panelday::Estimate kept, after;  // dev:2's estimate before and after it
};
// dev:1 begins dropping out, and owes its email, which the file of panel days keeps over a restart.
// dev:2 has three days with profiles, and so an estimate. After a restart the file of panel days
// lacks dev:2 (its line damaged, say, and so not read): with `estimate`, the server takes dev:2's
// estimate up from its own file, into an entry that holds it alone, after dev:1's; without, there
// is no file of estimates, and dev:2 has no entry. Then dev:3 and dev:4 begin dropping out. The
// Notecard refuses every panel email, so each pass of the owed emails tries one: the pass after
// dev:3's report tries dev:1's (dev:4's report comes in the 5 minutes after it), and `passes` more
// move the turn on. `turnTo` (when not null) then puts it at a client's email of the kind
// `turnKind` (by the client's id), or one past the end of the table ("end"). Then dev:2's first day
// is handled (`byAlarm`: its first alarm instead), and the turn is read before loop()'s passes
// after it.
static EstimateOnlyRun estimateOnlyRun(bool estimate, int passes, const char *turnTo, uint8_t turnKind, bool byAlarm) {
  EstimateOnlyRun run;
  freshServer();
  setSettings(0, "dev:1", kOnePanel);
  setSettings(1, "dev:2", kOnePanel);
  setSettings(2, "dev:3", kOnePanel);
  setSettings(3, "dev:4", kOnePanel);
  gCardRefusing = "the solar panel";  // in every panel email
  gMillis = 1000000;
  dropBegins("dev:1", "");
  for (int d = 0; d < 3; ++d) profileReport("dev:2", d, kHillProf, "18.1", 111);
  gMillis += 300000;
  loopEstimates();
  dfuPanels();
  CHECK(estimateOf("dev:2").lastEnd == kDay0 + 2 * kDaySec);
  writeFileText(withoutClientLines(fileText(), "dev:2"));
  if (!estimate) removeEstimatesFiles();
  restartServer({});
  gCardRefusing = "the solar panel";
  for (int n = 0; n < 2; ++n) {
    gMillis += 300000;
    loopEstimates();  // takes the file of estimates up
  }
  CHECK(gPanelEstimatesTaken && (findPanelClient("dev:2") != nullptr) == estimate);
  dropBegins("dev:3", "");
  dropBegins("dev:4", "");
  CHECK(panelOf("dev:1").owed == panelday::OWED_DROP && panelOf("dev:3").owed == panelday::OWED_DROP &&
        panelOf("dev:4").owed == panelday::OWED_DROP);
  for (int n = 0; n < passes; ++n) {
    gMillis += 300000;
    retryOwedPanelAlerts();
  }
  if (turnTo != nullptr) {
    const PanelClient *at = findPanelClient(turnTo);
    CHECK(at != nullptr || strcmp(turnTo, "end") == 0);
    gPanelAlertFirst = at != nullptr ? (uint8_t)(at - gPanelClients) : gPanelClientCount;
    gPanelAlertFirstKind = turnKind;
  }
  run.before = tableIds();
  run.kept = estimateOf("dev:2");
  gMillis += 300000;
  if (byAlarm) {
    char note[256];
    snprintf(note, sizeof(note),
             "{\"c\":\"dev:2\",\"s\":\"\",\"y\":\"solar\",\"t\":%lu,\"alert\":\"panel_dark\",\"h\":26,\"avMax\":0.3,"
             "\"bv\":12.64,\"av\":0.21,\"ic\":0,\"se\":true}",
             (unsigned long)(kDay0 + 9 * kDaySec));
    gNow = (double)(kDay0 + 9 * kDaySec) + 40.0;
    alarmNote(note, (double)(kDay0 + 9 * kDaySec) + 30.0);
  } else {
    reportHandled("dev:2", "", kDay0 + 9 * kDaySec, 829);
  }
  run.table = tableIds();
  run.turn = turnText();
  run.after = estimateOf("dev:2");
  dfuPanels();
  run.file = idsOfLines(fileText());
  for (int n = 0; n < 5; ++n) {
    gMillis += 300000;
    const size_t from = gEmailTries.size();
    retryOwedPanelAlerts();
    run.tried += alertsTriedSince(from) + "\n";
  }
  CHECK(gLiveJ == 0);
  removeEstimatesFiles();
  return run;
}
static void testEstimateOnlyEntryTakesItsFirstDay() {
  // Where the turn is: where the passes leave it (none: at dev:1's next kind, as the pass after
  // dev:3's report tried dev:1's email; one and two: at dev:3's and dev:4's next kind), or put at
  // dev:1's first email, at dev:2 itself at a later kind (it owes nothing, so the pass would begin
  // with dev:3's first email: on the server without it, the turn is put there), at dev:4's first
  // email, or one past the end.
  struct Way {
    int passes;
    const char *with;
    uint8_t withKind;     // where the turn is put on the server with the estimate ...
    const char *without;  // ... and on the one without (at the first kind)
    const char *turn;     // the turn after dev:2's first day or alarm
  };
  const Way kWays[] = {
      {0, nullptr, 0, nullptr, "dev:1 1"},  {1, nullptr, 0, nullptr, "dev:3 1"}, {2, nullptr, 0, nullptr, "dev:4 1"},
      {0, "dev:1", 0, "dev:1", "dev:1 0"},  {0, "dev:2", 3, "dev:3", "dev:3 0"}, {0, "dev:4", 0, "dev:4", "dev:4 0"},
      {0, "end", 0, "end", "dev:2 0"},
  };
  for (int byAlarm = 0; byAlarm < 2; ++byAlarm) {
    for (const Way &way : kWays) {
      const EstimateOnlyRun with = estimateOnlyRun(true, way.passes, way.with, way.withKind, byAlarm != 0);
      const EstimateOnlyRun without = estimateOnlyRun(false, way.passes, way.without, 0, byAlarm != 0);
      CHECK_TEXT(with.before, "dev:1 dev:2 dev:3 dev:4");
      CHECK_TEXT(without.before, "dev:1 dev:3 dev:4");
      CHECK_TEXT(with.table, "dev:1 dev:3 dev:4 dev:2");
      CHECK_TEXT(without.table, "dev:1 dev:3 dev:4 dev:2");
      CHECK_TEXT(with.turn, way.turn);
      CHECK_TEXT(without.turn, way.turn);
      CHECK_TEXT(with.file, "dev:1 dev:3 dev:4 dev:2");
      CHECK_TEXT(without.file, with.file);
      CHECK_TEXT(with.tried, without.tried);
      // The estimate goes with the entry: kept whole at an alarm, and with the day folded in at a
      // day of the same count of panels.
      CHECK(with.kept.lastEnd == kDay0 + 2 * kDaySec);
      if (byAlarm) {
        CHECK(sameEstimate(with.after, with.kept));
      } else {
        CHECK(with.after.lastEnd == kDay0 + 9 * kDaySec && with.after.count == with.kept.count &&
              memcmp(with.after.pkTenths, with.kept.pkTenths, sizeof(with.kept.pkTenths)) == 0);
      }
    }
  }
  // One way in full: one pass leaves the turn at dev:3's next kind, and dev:2's first day arrives.
  // The passes after it go on with dev:4's email, pass dev:2, which owes none, and go round to
  // dev:1's and dev:3's.
  const EstimateOnlyRun with = estimateOnlyRun(true, 1, nullptr, 0, false);
  CHECK_TEXT(with.tried, "dev:4 drop\ndev:1 drop\ndev:3 drop\ndev:4 drop\ndev:1 drop\n");
}

// A day longer than the 24 hours of its profile, after a save of another count of panels
// (Copilot's review 11 of PR 348). A report carries the panel's highest voltage of all the polls
// since the report before it, and its half hours of the 24 hours before it; a report that could
// not carry the panel's day leaves it to the next one, which carries 48 hours of polls as one day.
// After a save an hour past a report, the day that the next report but one carries ends past
// lastEnd (a day past the end of the save's half hour), and its half hours are the new panel's,
// but its highest voltage is the old panels', from the hour before the save. It gives no Voc and
// is not counted as a fill day (panelday::foldPanel()), as the day before it in the strip ended
// before the save's half hour did; the next day gives the new panel's. (Before, that day's 44.0 V
// of two panels in series became the Voc of the one panel, the half-year's highest from then on.)
static void testHeldOverDayAfterCountChange() {
  const auto noteSettings = [](const char *uid, const char *payload) {
    JsonDocument doc;
    CHECK(deserializeJson(doc, payload) == DeserializationError::Ok);
    notePanelEstimateConfig(uid, doc.as<JsonVariantConst>());
  };
  // dev:1's report of the day that ends `d` days after kDay0, covered for `seenMin` minutes with
  // `sunMin` of sun, its highest panel voltage `vMax` (V) and its half hours `prof` at 18.1 W at
  // best.
  const auto report = [](int d, const char *prof, const char *vMax, unsigned seenMin, unsigned sunMin) {
    char json[512];
    snprintf(json, sizeof(json),
             "{\"c\":\"dev:1\",\"s\":\"\",\"t\":%lu,\"p\":0,\"v\":12.9,\"vs\":\"mppt\",\"solar\":{\"bv\":12.9,"
             "\"av\":0.3,\"panel\":{\"seen\":%u,\"sun\":%u,\"vMax\":%s,\"wMax\":54.9,\"pk\":18.1,\"wh\":111,"
             "\"prof\":\"%s\"}},\"sensors\":[],\"m\":false}",
             (unsigned long)(kDay0 + (uint32_t)d * kDaySec), seenMin, sunMin, vMax, prof);
    gNow = (double)(kDay0 + (uint32_t)d * kDaySec) + 40.0;
    dailyNote(json, gNow - 10.0);
  };
  freshServer();
  setSettings(0, "dev:1", kTwoPanels);
  // Two panels in series, 44.0 V at the most: a clear day, then two sunny days on which the
  // battery fills.
  report(0, kHillProf, "44.0", 1440, 829);
  report(1, kTableProf, "44.0", 1440, 829);
  report(2, kTableProf, "44.0", 1440, 829);
  gMillis += 300000;
  loopEstimates();
  const panelday::Estimate two = estimateOf("dev:1");
  CHECK(gPanelEstimatesTaken && two.count == 2 && two.lastEnd == kDay0 + 2 * kDaySec);
  CHECK(two.vocTenths[0] == 440 && two.fillDays[0] == 2 && two.harvestDays[0] == 1);
  // One panel of 22.0 V, saved an hour after the last report, at 09:00:40 UTC: lastEnd is a day
  // past 09:30.
  gNow += 3600.0;
  setSettings(0, "dev:1", kOnePanel);
  noteSettings("dev:1", kOnePanel);
  const panelday::Estimate one = estimateOf("dev:1");
  CHECK(one.count == 1 && one.lastEnd == kDay0 + 3 * kDaySec + 3UL * 1800UL);
  CHECK(one.vocTenths[0] == 0 && one.fillDays[0] == 0 && one.harvestDays[0] == 0);
  // Day 3's report could not carry the panel's day; day 4's carries 48 hours from day 2's report
  // on, with 44.0 V from before the save.
  report(4, kTableProf, "44.0", 2880, 1658);
  CHECK(panelOf("dev:1").strip.size() == 4 && panelOf("dev:1").strip.newest()->seenMin == 2880);
  const panelday::Estimate held = estimateOf("dev:1");
  CHECK(held.lastEnd == kDay0 + 4 * kDaySec && held.vocTenths[0] == 0 && held.vocTenths[1] == 0);
  CHECK(held.fillDays[0] == 0 && held.fillDays[1] == 0 && held.harvestDays[0] == 0 && held.count == 1);
  // Day 5, 24 hours of the new panel: its Voc, counted.
  report(5, kTableProf, "22.0", 1440, 829);
  const panelday::Estimate next = estimateOf("dev:1");
  CHECK(next.lastEnd == kDay0 + 5 * kDaySec && next.vocTenths[0] == 220 && next.fillDays[0] == 1);
  CHECK(next.vocTenths[1] == 0 && next.fillDays[1] == 0 && next.harvestDays[0] == 0 && next.count == 1);
}

// ---------------------------------------------------------------------------------------------
// The solar charger (TankAlarm_ChargerWatch.h; its rules are tested in tests/host/charger_watch):
// when handleAlarm() sends a text and an email for its alarms, and what handleDaily(), a restart
// and the client list make of its readings
// ---------------------------------------------------------------------------------------------
static const char *const kMetadataFile = "/fs/client_metadata.json";

// A note of the charger's, `at` seconds after kDay0, as the client writes it.
static std::string chargerNote(uint32_t at, const char *alert, const char *more = "", bool se = true) {
  char json[320];
  snprintf(json, sizeof(json), "{\"c\":\"%s\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":%lu,\"alert\":\"%s\"%s,\"bv\":11.68%s}", kSilas,
           (unsigned long)(kDay0 + at), alert, more, se ? ",\"se\":true" : "");
  return json;
}
// That note as it reaches the server, `later` seconds after its time.
static void chargerAlarm(uint32_t at, const char *alert, const char *more = "", bool se = true, uint32_t later = 30) {
  gNow = (double)kDay0 + at + later;
  alarmNote(chargerNote(at, alert, more, se).c_str(), gNow - 10.0);
}
// The client's entry in the client list: its charger, "" for none. The list's last pass adds it
// (addChargersToClientList()), and the fields of the client's metadata have none of it.
static std::string chargerJson(const char *uid = kSilas) {
  JsonDocument doc;
  JsonArray clients = doc.to<JsonArray>();
  JsonObject entry = clients.add<JsonObject>();
  addClientMetadataFields(entry, findClientMetadata(uid));
  CHECK(entry["chg"].isNull());
  entry["c"] = uid;
  addChargersToClientList(doc, clients);
  CHECK(!doc.overflowed());
  std::string text;
  if (!entry["chg"].isNull()) {
    serializeJson(entry["chg"], text);
  }
  return text;
}
// The texts sent since the last call, each held against the email that went out beside it.
static std::string newTexts() {
  std::string all;
  CHECK(gSms.size() == gEmails.size());
  for (size_t i = 0; i < gSms.size(); ++i) {
    all += gSms[i] + "\n";
    if (i < gEmails.size()) {
      CHECK_TEXT(gEmails[i].message, gSms[i]);
      CHECK_TEXT(gEmails[i].subject, "TankAlarm Alert");
    }
  }
  gSms.clear();
  gEmails.clear();
  return all;
}
static const char *const kNearText =
    "Silas: battery 11.7V; at 11.5V the solar charger switches its LOAD output off, and this TankAlarm with it if LOAD feeds it.\n";
static const char *const kNotToldLine = "Solar charger alarm text and email not sent: told lately, or a newer note came before it";

static void testChargerAlarms() {
  freshServer();
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
  CHECK_TEXT(newTexts(), kNearText);
  CHECK_TEXT(chargerJson(), "{\"at\":1796371200,\"ls\":1,\"cut\":1,\"lvd\":11.5}");
  const ClientMetadata *meta = findClientMetadata(kSilas);
  CHECK(meta != nullptr);
  if (!meta) return;
  // A system alarm like the others, and none of the panel's or of a sensor.
  CHECK_TEXT(meta->lastSystemAlarmType, "solar");
  CHECK(meta->lastHeardEpoch > 0.0 && gClientMetadataDirty);
  CHECK(gPanelClientCount == 0 && sensorAlarms == 0);
  CHECK(meta->lastPanelSmsEpoch == 0.0 && meta->lastSystemSmsEpoch == 0.0);

  // What follows it is told at once, each its own way.
  chargerAlarm(60, "load_cut", ",\"lvd\":11.5");
  CHECK_TEXT(newTexts(), "Silas: the solar charger switched its LOAD output off (battery 11.7V, cut-off 11.5V).\n");
  CHECK_TEXT(chargerJson(), "{\"at\":1796371260,\"ls\":3,\"cut\":2,\"lvd\":11.5}");
  chargerAlarm(7200, "load_on", ",\"lvd\":11.5");
  CHECK_TEXT(newTexts(), "Silas: the solar charger's LOAD output is on again (battery 11.7V).\n");
  chargerAlarm(7260, "load_cut_near", ",\"lvd\":11.5");
  chargerAlarm(9300, "load_cut_clear", ",\"lvd\":11.5");
  CHECK_TEXT(newTexts(), std::string(kNearText) + "Silas: battery 11.7V, clear of the solar charger's LOAD cut-off at 11.5V again.\n");
  chargerAlarm(9360, "charger_fault", ",\"flt\":[0,2,33]");
  CHECK_TEXT(newTexts(), "Silas: the solar charger reports: overload on LOAD (battery 11.7V).\n");
  // The page has it with the mark that there may be others, until a report has read all of them.
  CHECK_TEXT(chargerJson(), "{\"at\":1796380560,\"ls\":1,\"lvd\":11.5,\"flt\":\"overload on LOAD, charger hot\",\"al\":1,\"fltp\":1}");
  CHECK(gSerial.find(kNotToldLine) == std::string::npos);

  // A note without the site's name: by the client's id.
  freshServer();
  gNow = (double)kDay0 + 30.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"load_on\",\"se\":true}", gNow - 10.0);
  CHECK_TEXT(newTexts(), "dev:860000000000001: the solar charger's LOAD output is on again.\n");
  // The charger's older alarms are told as they were.
  gNow += 600.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371800,\"alert\":\"battery_critical\",\"bv\":11.4,\"se\":true}",
            gNow - 10.0);
  CHECK_TEXT(newTexts(), "Silas Solar: battery_critical (11.4V)\n");
  CHECK(findClientMetadata(kSilas) != nullptr && findClientMetadata(kSilas)->lastSystemSmsEpoch == gNow);
  // One of no client says nothing.
  freshServer();
  gNow = (double)kDay0 + 30.0;
  alarmNote("{\"c\":\"nobody\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"load_cut\",\"se\":true}", gNow);
  CHECK_TEXT(newTexts(), "");
  CHECK(gClientMetadataCount == 0);
}

// The charger's alarms and the five minutes of the client's other system alarms: neither holds the
// other back.
static void testChargerAlarmOwnLimit() {
  freshServer();
  gNow = (double)kDay0 + 30.0;
  alarmNote(kBatteryNote, gNow - 10.0);
  CHECK_TEXT(newTexts(), "Silas Battery: critical (11.4V)\n");
  chargerAlarm(20, "load_cut_near", ",\"lvd\":11.5");
  chargerAlarm(40, "charger_fault", ",\"flt\":[0,1,0]");
  CHECK_TEXT(newTexts(), std::string(kNearText) + "Silas: the solar charger reports: short circuit on LOAD (battery 11.7V).\n");
  const ClientMetadata *meta = findClientMetadata(kSilas);
  CHECK(meta != nullptr && meta->lastSystemSmsEpoch == (double)kDay0 + 30.0);
  gNow = (double)kDay0 + 100.0;
  alarmNote(kBatteryNote, gNow - 10.0);
  CHECK_TEXT(newTexts(), "");  // within its own five minutes, as before
  alarmNote(kPowerNote, gNow - 10.0);
  CHECK_TEXT(newTexts(), kPowerText);
  gNow = (double)kDay0 + 331.0;
  chargerAlarm(310, "load_cut", ",\"lvd\":11.5", true, 21);
  alarmNote(kBatteryNote, gNow - 10.0);
  CHECK_TEXT(newTexts(), "Silas: the solar charger switched its LOAD output off (battery 11.7V, cut-off 11.5V).\nSilas Battery: critical (11.4V)\n");
}

static void testChargerAlarmsTwice() {
  freshServer();
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
  CHECK_TEXT(newTexts(), kNearText);
  // The same note again, and the note of a client that restarted an hour later.
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5", true, 35);
  chargerAlarm(3600, "load_cut_near", ",\"lvd\":11.6");
  CHECK_TEXT(newTexts(), "");
  CHECK(gSerial.find(kNotToldLine) != std::string::npos);
  CHECK_TEXT(chargerJson(), "{\"at\":1796374800,\"ls\":1,\"cut\":1,\"lvd\":11.6}");  // kept all the same
  chargerAlarm(12 * 3600 - 1, "load_cut_near", ",\"lvd\":11.5");
  CHECK_TEXT(newTexts(), "");
  chargerAlarm(12 * 3600, "load_cut_near", ",\"lvd\":11.5");
  CHECK_TEXT(newTexts(), kNearText);

  // Out of order: the warning arrives after the cut that it was of. The site page says off, and no
  // text says that it is about to be.
  freshServer();
  chargerAlarm(600, "load_cut", ",\"lvd\":11.5");
  newTexts();
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5", true, 640);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), "{\"at\":1796371800,\"ls\":3,\"cut\":2,\"lvd\":11.5}");

  // Without "se", which is a setting of the client's, the page has it and nobody is told; nor
  // does it count as told.
  freshServer();
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5", false);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), "{\"at\":1796371200,\"ls\":1,\"cut\":1,\"lvd\":11.5}");
  chargerAlarm(60, "load_cut_near", ",\"lvd\":11.5");
  CHECK_TEXT(newTexts(), kNearText);

  // A server whose clock is not set tells of no system alarm, and does not take this one as told.
  freshServer();
  gNow = 0.0;
  alarmNote(chargerNote(0, "load_cut_near", ",\"lvd\":11.5").c_str(), 0.0);
  CHECK_TEXT(newTexts(), "");
  chargerAlarm(60, "load_cut_near", ",\"lvd\":11.5");
  CHECK_TEXT(newTexts(), kNearText);

  // Two clients: each its own.
  freshServer();
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
  gNow += 1.0;
  alarmNote("{\"c\":\"dev:860000000000002\",\"s\":\"Farm\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"load_cut_near\",\"lvd\":11.5,"
            "\"bv\":11.68,\"se\":true}",
            gNow - 10.0);
  CHECK(gSms.size() == 2 && gSms[1].rfind("Farm: battery 11.7V;", 0) == 0);
}

// A daily report with the charger's block, of the client `uid` with the time `t`, that reaches
// Notehub `at` seconds after kDay0, and the server 10 seconds later.
static void chargerReport(uint32_t t, uint32_t at, const std::string &chg, const char *solar = "\"bv\":12.9,\"av\":0.3",
                          const char *uid = kSilas) {
  gNow = (double)kDay0 + at + 10.0;
  const std::string json = std::string("{\"c\":\"") + uid + "\",\"s\":\"Silas\",\"t\":" + std::to_string(t) +
                           ",\"p\":0,\"v\":12.9,\"vs\":\"mppt\",\"solar\":{" + solar + (chg.empty() ? "" : ",\"chg\":" + chg) +
                           "},\"sensors\":[],\"m\":false}";
  dailyHandled(json.c_str(), gNow - 10.0);
}
// That of Silas for the day that ends `day` days after kDay0.
static void chargerDay(uint32_t day, const std::string &chg, const char *solar = "\"bv\":12.9,\"av\":0.3") {
  chargerReport(kDay0 + day * kDaySec, day * kDaySec + 30, chg, solar);
}

// A pass of loop(), `ms` after the last one or the last note.
static void passAfter(unsigned long ms) {
  gMillis += ms;
  gNow += (double)ms / 1000.0;
  loopPanels();
}
// ... and those that follow it, as long as each of them tries something: a pass tries one text or email.
static void passesAfter(unsigned long ms) {
  for (size_t before = (size_t)-1, tries = gSmsTries + gEmailTries.size(); tries != before; tries = gSmsTries + gEmailTries.size()) {
    before = tries;
    passAfter(ms);
    ms = 100;
  }
}
static const char *const kChargerFault = "Silas: the solar charger reports: short circuit on LOAD (battery 11.7V).\n";
static const char *const kPanelTooHigh = "panel voltage too high (battery 11.7V).\n";
static const char *const kSecondClient = "dev:860000000000002";
// The server knows a site of the client by itself, by one of its sensors: the one that a text names
// where no note of the client's charger gave any (testChargerAlarmNamesItsNotesSite()).
static void siteKnown(const char *uid, const char *site) {
  SensorRecord &record = gSensorRecords[gSensorRecordCount++];
  strcpy(record.clientUid, uid);
  strcpy(record.site, site);
}
// What is owed of a client's charger: each alarm with ":t" for the text, ":e" for the email, ":te" for both.
static std::string chargerOwed(const char *uid = kSilas) {
  const ClientMetadata *meta = findClientMetadata(uid);
  std::string all;
  const auto add = [&all](const charger::Owed &owed, const char *ways) {
    if (owed.alert.event != charger::EVENT_NONE) {
      all += std::string(all.empty() ? "" : " ") + charger::EVENT_NAMES[owed.alert.event] + ways;
    }
  };
  if (meta != nullptr) {
    for (const auto &owed : meta->solarCharger.owed) {
      const bool same = owed[charger::BY_TEXT].alert.event == owed[charger::BY_EMAIL].alert.event;
      add(owed[charger::BY_TEXT], same ? ":te" : ":t");
      if (!same) add(owed[charger::BY_EMAIL], ":e");
    }
  }
  return all;
}

// The note of an alarm with a time of its own is that alarm whenever it comes again: the Notecard of
// a client can send one a second time much later. So also after the twelve hours, when the same from
// a client that found it anew is told once more: that one has another time. Of LOAD, and of a fault
// that still stands.
static void testChargerAlarmsWithATimeAgain() {
  static const char *const kAgainLine = "Solar charger alarm of dev:860000000000001 came a second time and is left out\n";
  for (const bool fault : {false, true}) {
    const char *const alert = fault ? "charger_fault" : "load_cut_near";
    const char *const more = fault ? ",\"flt\":[0,1,0]" : ",\"lvd\":11.5";
    const std::string text = fault ? "Silas: the solar charger reports: short circuit on LOAD (battery 11.7V).\n" : kNearText;
    for (const uint32_t later : {35UL, 3600UL, 12UL * 3600 - 31, 12UL * 3600, 13UL * 3600, 30UL * 3600}) {
      freshServer();
      chargerAlarm(0, alert, more);
      CHECK_TEXT(newTexts(), text);
      gNow = (double)kDay0 + later;
      const std::string page = chargerJson();
      gSerial.clear();
      chargerAlarm(0, alert, more, true, later);
      CHECK_TEXT(newTexts(), "");
      CHECK_TEXT(chargerJson(), page);
      CHECK_TEXT(chargerOwed(), "");
      CHECK(gSerial.find(kAgainLine) != std::string::npos);
      CHECK(gSerial.find(kNotToldLine) == std::string::npos);
      // The client's own word again, half a minute after that: told where the twelve hours are over.
      gSerial.clear();
      chargerAlarm(later + 30, alert, more);
      CHECK_TEXT(newTexts(), later + 30 >= 12UL * 3600 ? text : "");
      CHECK(gSerial.find(kAgainLine) == std::string::npos);
    }
  }
  // It is known among the last 32 such alarms (panelday::REPORTS_TAKEN_MAX): after as many others it
  // is taken as the client's word, which is told again once the twelve hours are over.
  for (const int others : {(int)panelday::REPORTS_TAKEN_MAX - 1, (int)panelday::REPORTS_TAKEN_MAX}) {
    freshServer();
    chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
    for (int i = 0; i < others; ++i) {
      chargerAlarm(60 + (uint32_t)i, "load_cut_near", ",\"lvd\":11.5", false);
    }
    newTexts();
    gSerial.clear();
    chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5", true, 13UL * 3600);
    const bool known = others < (int)panelday::REPORTS_TAKEN_MAX;
    CHECK_TEXT(newTexts(), known ? "" : kNearText);
    CHECK((gSerial.find(kAgainLine) != std::string::npos) == known);
  }
}

// An alarm of a client whose clock is not set has no time of its own, and goes by its note's. When
// Notehub brings that note a second time (its route can), it is no newer alarm: what came between the
// two stands on the site page, and nobody is told again. A note with the same body half a day later
// is the client's own word again.
static void testChargerAlarmsWithoutATimeTwice() {
  static const char *const kOffText = "Silas: the solar charger switched its LOAD output off (battery 11.7V, cut-off 11.5V).\n";
  static const char *const kAgainLine = "Solar charger alarm of dev:860000000000001 came a second time and is left out";
  const std::string warning = chargerNote(0U - kDay0, "load_cut_near", ",\"lvd\":11.5");
  CHECK(warning.find("\"t\":0,") != std::string::npos);
  const auto comes = [](const std::string &note, uint32_t at) {
    gNow = (double)kDay0 + at + 10.0;
    alarmNote(note.c_str(), gNow - 10.0);
  };
  for (const bool cutHasATime : {true, false}) {
    freshServer();
    comes(warning, 100);
    CHECK_TEXT(newTexts(), kNearText);
    CHECK_TEXT(chargerJson(), "{\"at\":1796371300,\"ls\":1,\"cut\":1,\"lvd\":11.5}");
    // LOAD goes off an hour later, ...
    if (cutHasATime) {
      chargerAlarm(3600, "load_cut", ",\"lvd\":11.5");
    } else {
      comes(chargerNote(0U - kDay0, "load_cut", ",\"lvd\":11.5"), 3630);
    }
    const std::string off =
        std::string("{\"at\":") + (cutHasATime ? "1796374800" : "1796374830") + ",\"ls\":3,\"cut\":2,\"lvd\":11.5}";
    CHECK_TEXT(newTexts(), kOffText);
    CHECK_TEXT(chargerJson(), off);
    // ... and after it the warning's note comes again: LOAD is still off, and no text says that it
    // is about to be.
    gSerial.clear();
    comes(warning, 7300);
    CHECK_TEXT(newTexts(), "");
    CHECK_TEXT(chargerJson(), off);
    CHECK_TEXT(chargerOwed(), "");
    CHECK(gSerial.find(std::string(kAgainLine) + ": it went by its note's time, not by one of its own\n") != std::string::npos);
    // So up to twelve hours after the first, by the notes' times. From then on it is a warning that
    // the client gives again, and its own second note is known in turn.
    comes(warning, 100 + 12 * 3600 - 1);
    CHECK_TEXT(newTexts(), "");
    CHECK_TEXT(chargerJson(), off);
    gSerial.clear();
    comes(warning, 100 + 12 * 3600);
    CHECK_TEXT(newTexts(), kNearText);
    CHECK_TEXT(chargerJson(), "{\"at\":1796414500,\"ls\":1,\"cut\":1,\"lvd\":11.5}");
    CHECK(gSerial.find(kAgainLine) == std::string::npos);
    comes(warning, 100 + 12 * 3600 + 300);
    CHECK_TEXT(newTexts(), "");
    CHECK_TEXT(chargerJson(), "{\"at\":1796414500,\"ls\":1,\"cut\":1,\"lvd\":11.5}");
    CHECK(gSerial.find(kAgainLine) != std::string::npos);
  }

  // A fault that a daily report has as over is not back by the second note of its alarm: of one without
  // a time, and of one with a time that the server did not take, as it was more than ten minutes ahead
  // of its note's. That one is the first again also where its second note comes so much later that
  // its own time is within the ten minutes, and would be taken. The twelve hours are between the two
  // notes, whatever the alarm's own time is.
  struct Again { uint32_t t, at; };
  for (const Again again : {Again{0U - kDay0, 7 * 3600}, Again{10 * 3600, 7 * 3600}, Again{7 * 3600 + 500, 7 * 3600},
                            Again{12 * 3600 + 400, 12 * 3600}}) {
    freshServer();
    const std::string fault = chargerNote(again.t, "charger_fault", ",\"flt\":[0,1,0]");
    comes(fault, 100);
    CHECK_TEXT(newTexts(), "Silas: the solar charger reports: short circuit on LOAD (battery 11.7V).\n");
    CHECK_TEXT(chargerJson(), "{\"at\":1796371300,\"flt\":\"short circuit on LOAD\",\"al\":1,\"fltp\":1}");
    chargerReport(kDay0 + 6 * 3600, 6 * 3600, "{\"ls\":1,\"flt\":[0,0,0]}");
    const std::string over = "{\"at\":1796392800,\"ls\":1,\"flt\":\"\"}";
    CHECK_TEXT(chargerJson(), over);
    gSerial.clear();
    comes(fault, again.at);
    CHECK_TEXT(newTexts(), "");
    CHECK_TEXT(chargerJson(), over);
    CHECK(gSerial.find(kAgainLine) != std::string::npos);
  }

  // What the client says again a day later is its word of that day, and is taken. The note of the
  // first can still come a second time after that, and then the second one's, from after LOAD went
  // off: each is known by its own note's time, and neither puts the warning back.
  freshServer();
  const uint32_t kDay = 24 * 3600;
  comes(warning, 100);
  CHECK_TEXT(newTexts(), kNearText);
  comes(warning, kDay + 100);
  CHECK_TEXT(newTexts(), kNearText);
  chargerAlarm(kDay + 3700, "load_cut", ",\"lvd\":11.5");
  CHECK_TEXT(newTexts(), kOffText);
  const std::string offAgain = "{\"at\":" + std::to_string(kDay0 + kDay + 3700) + ",\"ls\":3,\"cut\":2,\"lvd\":11.5}";
  CHECK_TEXT(chargerJson(), offAgain);
  for (const uint32_t reached : {(uint32_t)160, kDay + 100 + 7200}) {
    gSerial.clear();
    gNow = (double)kDay0 + kDay + 100 + 7200 + 10.0;
    alarmNote(warning.c_str(), (double)kDay0 + reached);
    CHECK_TEXT(newTexts(), "");
    CHECK_TEXT(chargerJson(), offAgain);
    CHECK_TEXT(chargerOwed(), "");
    CHECK(gSerial.find(kAgainLine) != std::string::npos);
  }

  // A client without a clock says in its alarm how long it had run when its poll showed it ("up", in
  // seconds). So what it finds a second time is another note than the first, also at the same voltages
  // and within the twelve hours: a warning, the all-clear, and the warning again. (The review's
  // nineteenth round: without it the third was the first one's body, and the server left it out as that
  // note come a second time, with the page at "clear" and no text.) Each note a second time is still
  // known, and so is the old client's, which says nothing of its running time.
  static const char *const kClearText = "Silas: battery 11.7V, clear of the solar charger's LOAD cut-off at 11.5V again.\n";
  for (const bool saysUp : {true, false}) {
    const auto undated = [saysUp](const char *alert, uint32_t up) {
      std::string note = chargerNote(0U - kDay0, alert, ",\"lvd\":11.5");
      if (saysUp) {
        note.insert(note.find(",\"alert\""), ",\"up\":" + std::to_string(up));
      }
      return note;
    };
    const std::string first = undated("load_cut_near", 2160), clear = undated("load_cut_clear", 5820);
    const std::string again = undated("load_cut_near", 9480);
    CHECK((first == again) == !saysUp);
    CHECK(!saysUp || first.find("\"t\":0,\"up\":2160,\"alert\":\"load_cut_near\"") != std::string::npos);
    freshServer();
    comes(first, 100);
    CHECK_TEXT(newTexts(), kNearText);
    comes(clear, 3760);
    CHECK_TEXT(newTexts(), kClearText);
    const std::string cleared = "{\"at\":1796374960,\"ls\":1,\"lvd\":11.5}";
    CHECK_TEXT(chargerJson(), cleared);
    gSerial.clear();
    comes(again, 7420);
    CHECK_TEXT(newTexts(), saysUp ? kNearText : "");
    const std::string warned = "{\"at\":1796378620,\"ls\":1,\"cut\":1,\"lvd\":11.5}";
    CHECK_TEXT(chargerJson(), saysUp ? warned : cleared);
    CHECK((gSerial.find(kAgainLine) == std::string::npos) == saysUp);
    // Each of the three a second time, in any order.
    uint32_t at = 7500;
    for (const std::string *note : {&again, &first, &clear, &first, &again, &clear}) {
      gSerial.clear();
      comes(*note, at += 60);
      CHECK_TEXT(newTexts(), "");
      CHECK_TEXT(chargerJson(), saysUp ? warned : cleared);
      CHECK_TEXT(chargerOwed(), "");
      CHECK(gSerial.find(std::string(kAgainLine) + ": it went by its note's time, not by one of its own\n") != std::string::npos);
    }
    // LOAD goes off at last: the one alarm of the kind that this client sent.
    comes(undated("load_cut", 13140), 11080);
    CHECK_TEXT(newTexts(), kOffText);
  }

  // The running time starts over with the client, and one that runs from LOAD starts again after a
  // cut-off. Still without a clock, it can find the warning again at the same second of its run and
  // at the same voltages. Its note has the mark of its run ("run"), which is another than the first
  // run's: another note, and told as the warning that it is. (The review's twentieth round: with the
  // running time alone it was the first run's note, word for word, and left out.) Two runs with the
  // same mark still are one note. A note of either run that comes a second time is known.
  for (const bool otherMark : {true, false}) {
    const auto ofRun = [](const char *alert, uint32_t up, uint32_t run) {
      std::string note = chargerNote(0U - kDay0, alert, ",\"lvd\":11.5");
      note.insert(note.find(",\"alert\""), ",\"up\":" + std::to_string(up) + ",\"run\":" + std::to_string(run));
      return note;
    };
    const std::string first = ofRun("load_cut_near", 5, 5300251), clear = ofRun("load_cut_clear", 3665, 5300251);
    const std::string again = ofRun("load_cut_near", 5, otherMark ? 5300253 : 5300251);
    CHECK(first.find("\"t\":0,\"up\":5,\"run\":5300251,\"alert\":\"load_cut_near\"") != std::string::npos);
    CHECK((first == again) == !otherMark);
    freshServer();
    comes(first, 100);
    CHECK_TEXT(newTexts(), kNearText);
    comes(clear, 3760);
    CHECK_TEXT(newTexts(), kClearText);
    const std::string cleared = "{\"at\":1796374960,\"ls\":1,\"lvd\":11.5}";
    const std::string warned = "{\"at\":1796378620,\"ls\":1,\"cut\":1,\"lvd\":11.5}";
    gSerial.clear();
    comes(again, 7420);
    CHECK_TEXT(newTexts(), otherMark ? kNearText : "");
    CHECK_TEXT(chargerJson(), otherMark ? warned : cleared);
    CHECK((gSerial.find(kAgainLine) == std::string::npos) == otherMark);
    uint32_t at = 7500;
    for (const std::string *note : {&again, &first, &clear, &first, &again, &clear}) {
      gSerial.clear();
      comes(*note, at += 60);
      CHECK_TEXT(newTexts(), "");
      CHECK_TEXT(chargerJson(), otherMark ? warned : cleared);
      CHECK_TEXT(chargerOwed(), "");
      CHECK(gSerial.find(std::string(kAgainLine) + ": it went by its note's time, not by one of its own\n") != std::string::npos);
    }
  }

  // An alarm with a time of its own is not held against these: it is another note, and so is another
  // client's. (Its own note a second time is known by its body alone: testChargerAlarmsTwice().)
  freshServer();
  comes(warning, 100);
  newTexts();
  gSerial.clear();
  chargerAlarm(200, "load_cut_near", ",\"lvd\":11.5");
  std::string other = warning;
  other.replace(other.find(kSilas), strlen(kSilas), kSecondClient);
  comes(other, 500);
  CHECK(gSerial.find("came a second time") == std::string::npos);
  CHECK(gSms.size() == 1 && gSms[0].rfind("Silas: battery 11.7V;", 0) == 0);
  CHECK_TEXT(chargerJson(kSecondClient), "{\"at\":1796371700,\"ls\":1,\"cut\":1,\"lvd\":11.5}");
  chargerAlarm(200, "load_cut_near", ",\"lvd\":11.5", true, 400);
  CHECK(gSerial.find(std::string(kAgainLine) + "\n") != std::string::npos);
  CHECK(gSerial.find(std::string(kAgainLine) + ": it went by its note's time") == std::string::npos);
}

// The alarms of one run of a client: the server takes them in the order in which the client found
// them, by how long its run had gone ("up"), whichever note reached Notehub last and whichever of them
// has a time of its own (charger::runTime()). A note that the client could not hand to its Notecard
// waits in its flash, and goes out after a newer one that the Notecard took at once. (The review's
// twenty-first round: the warning that came after the all-clear was the newer word of the two, with a
// text and on the site page. Its twenty-second: so it was after an all-clear with a time of its own,
// and where an alarm of another run came in between.) For a client that names no run, the alarms'
// times are the order, as before.
static void testChargerAlarmsOfOneRun() {
  static const char *const kClearText = "Silas: battery 11.7V, clear of the solar charger's LOAD cut-off at 11.5V again.\n";
  static const char *const kOffText = "Silas: the solar charger switched its LOAD output off (battery 11.7V, cut-off 11.5V).\n";
  static const char *const kAgainLine = "Solar charger alarm of dev:860000000000001 came a second time and is left out";
  static const uint32_t kRun = 5300251;
  // An alarm without a time: with how long the run had gone and its mark, with the first alone (a
  // client of before the mark; run 0), or with neither (up -1).
  const auto ofRun = [](const char *alert, long up, uint32_t run, const char *more = ",\"lvd\":11.5") {
    std::string note = chargerNote(0U - kDay0, alert, more);
    if (up >= 0) {
      note.insert(note.find(",\"alert\""), ",\"up\":" + std::to_string(up) + (run != 0 ? ",\"run\":" + std::to_string(run) : ""));
    }
    return note;
  };
  // One with a time of its own, `t` seconds after kDay0.
  const auto ofRunAt = [](const char *alert, uint32_t t, uint32_t up, uint32_t run, const char *more = ",\"lvd\":11.5") {
    std::string note = chargerNote(t, alert, more);
    note.insert(note.find(",\"alert\""), ",\"up\":" + std::to_string(up) + ",\"run\":" + std::to_string(run));
    return note;
  };
  // Its note reaches Notehub `at` seconds after kDay0, and the server at `seen` (10 seconds later).
  const auto comes = [](const std::string &note, uint32_t at, uint32_t seen = 0) {
    gNow = (double)kDay0 + (seen != 0 ? seen : at + 10);
    alarmNote(note.c_str(), (double)kDay0 + at);
  };
  const auto pageAt = [](uint32_t at, const char *rest) { return "{\"at\":" + std::to_string(kDay0 + at) + rest; };

  // The all-clear, which the Notecard took at once, and two seconds after it the warning of an hour
  // before, out of the client's flash: it is the older of the two. No text says that LOAD is about
  // to be switched off, and the page stays at clear.
  const std::string clear = ofRun("load_cut_clear", 3665, kRun), warning = ofRun("load_cut_near", 5, kRun);
  CHECK(warning.find("\"t\":0,\"up\":5,\"run\":5300251,\"alert\":\"load_cut_near\"") != std::string::npos);
  freshServer();
  comes(clear, 3760);
  CHECK_TEXT(newTexts(), kClearText);
  CHECK_TEXT(chargerJson(), pageAt(3760, ",\"ls\":1,\"lvd\":11.5}"));
  gSerial.clear();
  comes(warning, 3762);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), pageAt(3760, ",\"ls\":1,\"lvd\":11.5}"));
  CHECK_TEXT(chargerOwed(), "");
  CHECK(gSerial.find(kNotToldLine) != std::string::npos && gSerial.find(kAgainLine) == std::string::npos);
  // It went by the time of an hour and a minute before the all-clear's: 3660 seconds, as their polls
  // were apart.
  const ClientMetadata *silas = findClientMetadata(kSilas);
  CHECK(silas != nullptr && silas->solarCharger.cutAt[charger::CUT_NEAR] == kDay0 + 100 &&
        silas->solarCharger.cutAt[charger::CUT_NONE] == kDay0 + 3760);
  // Its note a second time is known as that, by the time at which it reached Notehub.
  gSerial.clear();
  comes(warning, 3900);
  CHECK_TEXT(newTexts(), "");
  CHECK(gSerial.find(kAgainLine) != std::string::npos);
  CHECK_TEXT(chargerJson(), pageAt(3760, ",\"ls\":1,\"lvd\":11.5}"));
  // The run goes on: a warning that the client finds later is the news that it is. It goes by the time
  // of its poll: the run began 95 seconds after kDay0 at the latest, by the all-clear's note.
  comes(ofRun("load_cut_near", 7300, kRun), 7400);
  CHECK_TEXT(newTexts(), kNearText);
  CHECK_TEXT(chargerJson(), pageAt(7395, ",\"ls\":1,\"cut\":1,\"lvd\":11.5}"));

  // The same with LOAD switched off: the warning from before it comes after it, and LOAD stays off
  // on the page. Several that waited come in the order in which they were kept.
  freshServer();
  comes(ofRun("load_cut", 900, kRun), 1000);
  CHECK_TEXT(newTexts(), kOffText);
  comes(ofRun("load_cut_near", 120, kRun), 1001);
  comes(ofRun("load_cut_clear", 480, kRun), 1002);
  comes(ofRun("load_cut_near", 840, kRun), 1003);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), pageAt(1000, ",\"ls\":3,\"cut\":2,\"lvd\":11.5}"));
  CHECK_TEXT(chargerOwed(), "");
  silas = findClientMetadata(kSilas);
  CHECK(silas != nullptr && silas->solarCharger.cutAt[charger::CUT_NEAR] == kDay0 + 940 &&
        silas->solarCharger.cutAt[charger::CUT_NONE] == kDay0 + 580 && silas->solarCharger.cutAt[charger::CUT_OFF] == kDay0 + 1000);

  // The other way about: the warning's note reached Notehub last and the server first. The all-clear
  // that the client found after it is the newer word, by a second.
  freshServer();
  comes(warning, 5000);
  CHECK_TEXT(newTexts(), kNearText);
  comes(clear, 4500, 5100);
  CHECK_TEXT(newTexts(), kClearText);
  CHECK_TEXT(chargerJson(), pageAt(5001, ",\"ls\":1,\"lvd\":11.5}"));

  // In the order in which the client found them, the notes' times stand.
  freshServer();
  comes(warning, 100);
  CHECK_TEXT(newTexts(), kNearText);
  CHECK_TEXT(chargerJson(), pageAt(100, ",\"ls\":1,\"cut\":1,\"lvd\":11.5}"));
  comes(clear, 3760);
  CHECK_TEXT(newTexts(), kClearText);
  CHECK_TEXT(chargerJson(), pageAt(3760, ",\"ls\":1,\"lvd\":11.5}"));

  // The all-clear has a time of its own, 3700 seconds after kDay0, as the client's clock was set before
  // it: the warning from before that, out of the client's flash, is the older of the two as well. It
  // goes by the time of its poll, 3660 seconds before the all-clear's.
  const std::string clearAt = ofRunAt("load_cut_clear", 3700, 3665, kRun);
  CHECK(clearAt.find("\"t\":" + std::to_string(kDay0 + 3700) + ",\"up\":3665,\"run\":5300251,\"alert\":\"load_cut_clear\"") != std::string::npos);
  freshServer();
  comes(clearAt, 3760);
  CHECK_TEXT(newTexts(), kClearText);
  CHECK_TEXT(chargerJson(), pageAt(3700, ",\"ls\":1,\"lvd\":11.5}"));
  gSerial.clear();
  comes(warning, 3762);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), pageAt(3700, ",\"ls\":1,\"lvd\":11.5}"));
  CHECK_TEXT(chargerOwed(), "");
  CHECK(gSerial.find(kNotToldLine) != std::string::npos);
  silas = findClientMetadata(kSilas);
  CHECK(silas != nullptr && silas->solarCharger.cutAt[charger::CUT_NEAR] == kDay0 + 40 &&
        silas->solarCharger.cutAt[charger::CUT_NONE] == kDay0 + 3700);
  // Both waited, and the warning's note comes first, at a time after the all-clear's own: the
  // all-clear is the newer word all the same, by a second.
  freshServer();
  comes(warning, 5000);
  CHECK_TEXT(newTexts(), kNearText);
  comes(clearAt, 5001);
  CHECK_TEXT(newTexts(), kClearText);
  CHECK_TEXT(chargerJson(), pageAt(5001, ",\"ls\":1,\"lvd\":11.5}"));
  // Its note a second time is known by its body, whatever time it went by.
  gSerial.clear();
  comes(clearAt, 5200);
  CHECK_TEXT(newTexts(), "");
  CHECK(gSerial.find(kAgainLine) != std::string::npos);
  // Two with times of their own, the older one out of the flash: by those times, as before.
  freshServer();
  comes(clearAt, 3760);
  CHECK_TEXT(newTexts(), kClearText);
  comes(ofRunAt("load_cut_near", 40, 5, kRun), 3762);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), pageAt(3700, ",\"ls\":1,\"lvd\":11.5}"));
  // An alarm's own time stands also where the run's beginning, by a note that came at once, would have
  // its poll 40 seconds earlier: the client's clock and Notehub's need not agree.
  freshServer();
  comes(warning, 100);
  CHECK_TEXT(newTexts(), kNearText);
  comes(ofRunAt("load_cut_clear", 3800, 3665, kRun), 3810);
  CHECK_TEXT(newTexts(), kClearText);
  CHECK_TEXT(chargerJson(), pageAt(3800, ",\"ls\":1,\"lvd\":11.5}"));
  // A client whose clock is two hours ahead: the server does not take its time, and its alarm goes as
  // one without a time does, by the run's beginning and its own running time, though its note waited.
  // That note a second time is known as one that went by its note's time.
  freshServer();
  comes(warning, 100);
  CHECK_TEXT(newTexts(), kNearText);
  const std::string ahead = ofRunAt("load_cut_clear", 5000 + 7200, 3665, kRun);
  comes(ahead, 5000);
  CHECK_TEXT(newTexts(), kClearText);
  CHECK_TEXT(chargerJson(), pageAt(3760, ",\"ls\":1,\"lvd\":11.5}"));
  gSerial.clear();
  comes(ahead, 5100);
  CHECK_TEXT(newTexts(), "");
  CHECK(gSerial.find(std::string(kAgainLine) + ": it went by its note's time, not by one of its own") != std::string::npos);

  // An alarm of another run in between, a fault that the client found after it started again: the
  // warning of the run before, out of the flash, is still the older word of its own run.
  static const char *const kFaultText = "Silas: the solar charger reports: short circuit on LOAD (battery 11.7V).\n";
  freshServer();
  comes(clear, 3760);
  CHECK_TEXT(newTexts(), kClearText);
  comes(ofRun("charger_fault", 40, kRun + 2, ",\"flt\":[0,1,0]"), 7300);
  CHECK_TEXT(newTexts(), kFaultText);
  const std::string faultPage = chargerJson();
  CHECK(faultPage.find("\"ls\":1,\"lvd\":11.5,\"flt\":\"short circuit on LOAD\"") != std::string::npos);
  gSerial.clear();
  comes(warning, 7302);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), faultPage);
  CHECK_TEXT(chargerOwed(), "");
  CHECK(gSerial.find(kNotToldLine) != std::string::npos);
  silas = findClientMetadata(kSilas);
  CHECK(silas != nullptr && silas->solarCharger.cutAt[charger::CUT_NEAR] == kDay0 + 100 &&
        silas->solarCharger.cutAt[charger::CUT_NONE] == kDay0 + 3760);
  // The all-clear of the run before, which comes after the next run's warning, does not end that one:
  // it goes by the time of its poll, an hour after its own run's warning. No text says that the
  // battery is clear, and the page stays at the warning. What it does show is that the next run's
  // warning was news, which was not told as one told two and a half hours before: that is told now.
  freshServer();
  comes(warning, 100);
  CHECK_TEXT(newTexts(), kNearText);
  comes(ofRun("load_cut_near", 30, kRun + 2), 9000);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), pageAt(9000, ",\"ls\":1,\"cut\":1,\"lvd\":11.5}"));
  comes(clear, 9002);
  CHECK_TEXT(newTexts(), kNearText);
  CHECK_TEXT(chargerJson(), pageAt(9000, ",\"ls\":1,\"cut\":1,\"lvd\":11.5}"));
  silas = findClientMetadata(kSilas);
  CHECK(silas != nullptr && silas->solarCharger.cutAt[charger::CUT_NONE] == kDay0 + 3760);
  // The order of three runs is kept: after alarms of two later runs the warning is still the older
  // word of its own, and after those of three it goes by its note's time, as one of a run that the
  // server knows nothing of.
  for (const uint32_t later : {(uint32_t)2, (uint32_t)3}) {
    freshServer();
    comes(clear, 3760);
    for (uint32_t run = 1; run <= later; ++run) {
      comes(ofRun("charger_fault", 40, kRun + 2 * run, ",\"flt\":[0,1,0]"), 7300 + run);
    }
    newTexts();
    comes(warning, 7400);
    CHECK_TEXT(newTexts(), later == 2 ? "" : kNearText);
    silas = findClientMetadata(kSilas);
    CHECK(silas != nullptr && silas->solarCharger.cutAt[charger::CUT_NEAR] == kDay0 + (later == 2 ? 100 : 7400));
  }

  // No order is told, and the warning that comes last is the newer word as it was before: of a client
  // that names no run, with or without its running time, of the all-clear's run where either of the
  // two names none, and after an all-clear with a time of its own that names none. So it is for one of
  // another run than the all-clear's, which the server has heard nothing of before.
  struct Unordered {
    std::string first, second;
  };
  for (const Unordered &notes :
       {Unordered{clear, ofRun("load_cut_near", 5, kRun + 2)}, Unordered{clear, ofRun("load_cut_near", 5, 0)},
        Unordered{clear, ofRun("load_cut_near", -1, 0)}, Unordered{ofRun("load_cut_clear", 3665, 0), warning},
        Unordered{ofRun("load_cut_clear", 3665, 0), ofRun("load_cut_near", 5, 0)},
        Unordered{ofRun("load_cut_clear", -1, 0), ofRun("load_cut_near", -1, 0)},
        Unordered{chargerNote(3700, "load_cut_clear", ",\"lvd\":11.5"), warning}}) {
    freshServer();
    comes(notes.first, 3760);
    CHECK_TEXT(newTexts(), kClearText);
    comes(notes.second, 3762);
    CHECK_TEXT(newTexts(), kNearText);
    CHECK_TEXT(chargerJson(), pageAt(3762, ",\"ls\":1,\"cut\":1,\"lvd\":11.5}"));
  }
  // A run or a running time that is no whole number says nothing either.
  for (const char *odd : {",\"up\":5,\"run\":\"5300251\"", ",\"up\":5.5,\"run\":5300251", ",\"up\":-5,\"run\":5300251",
                          ",\"up\":5,\"run\":-1", ",\"up\":\"5\",\"run\":5300251", ",\"up\":5,\"run\":4294967296"}) {
    std::string note = chargerNote(0U - kDay0, "load_cut_near", ",\"lvd\":11.5");
    note.insert(note.find(",\"alert\""), odd);
    freshServer();
    comes(clear, 3760);
    newTexts();
    comes(note, 3762);
    CHECK_TEXT(newTexts(), kNearText);
    CHECK_TEXT(chargerJson(), pageAt(3762, ",\"ls\":1,\"cut\":1,\"lvd\":11.5}"));
  }
  // What the server keeps of the run: when it began at the latest, and its newest alarms with the times
  // by which they went.
  freshServer();
  comes(clear, 3760);
  comes(warning, 3762);
  comes(ofRunAt("load_cut_near", 7400, 7300, kRun), 7450);
  newTexts();
  silas = findClientMetadata(kSilas);
  CHECK(silas != nullptr && silas->solarCharger.runs.runs[0].run == kRun && silas->solarCharger.runs.runs[0].began == kDay0 + 95 &&
        silas->solarCharger.runs.runs[0].count == 3 && silas->solarCharger.runs.runs[1].run == 0);
  CHECK(silas != nullptr && silas->solarCharger.runs.runs[0].ups[0] == 5 && silas->solarCharger.runs.runs[0].ats[0] == kDay0 + 100 &&
        silas->solarCharger.runs.runs[0].ups[1] == 3665 && silas->solarCharger.runs.runs[0].ats[1] == kDay0 + 3760 &&
        silas->solarCharger.runs.runs[0].ups[2] == 7300 && silas->solarCharger.runs.runs[0].ats[2] == kDay0 + 7400);

  // One client's run is not another's: the same mark from a second client orders nothing of the first.
  freshServer();
  comes(clear, 3760);
  newTexts();
  std::string other = warning;
  other.replace(other.find(kSilas), strlen(kSilas), kSecondClient);
  comes(other, 3762);
  CHECK(gSms.size() == 1 && gSms[0].rfind("Silas: battery 11.7V;", 0) == 0);
  newTexts();
  CHECK_TEXT(chargerJson(kSecondClient), pageAt(3762, ",\"ls\":1,\"cut\":1,\"lvd\":11.5}"));
  CHECK_TEXT(chargerJson(), pageAt(3760, ",\"ls\":1,\"lvd\":11.5}"));

  // A week back at the most: a warning from six days before the all-clear, whose note comes a day
  // after it, is the older one; a second later it goes by its note's time, and is the news of that day.
  for (const uint32_t late : {(uint32_t)86400, (uint32_t)86401}) {
    freshServer();
    comes(ofRun("load_cut_clear", 10 * 86400, kRun), 3760);
    CHECK_TEXT(newTexts(), kClearText);
    comes(ofRun("load_cut_near", 4 * 86400, kRun), 3760 + late);
    CHECK_TEXT(newTexts(), late == 86400 ? "" : kNearText);
    CHECK_TEXT(chargerJson(), late == 86400 ? pageAt(3760, ",\"ls\":1,\"lvd\":11.5}")
                                            : pageAt(3760 + late, ",\"ls\":1,\"cut\":1,\"lvd\":11.5}"));
  }

  // A fault goes by its run's order as well: one that a daily report has as over is not back by the
  // alarm of before that report, whose note comes after it.
  freshServer();
  comes(clear, 3760);
  newTexts();
  chargerReport(kDay0 + 3800, 3830, "{\"ls\":1,\"flt\":[0,0,0]}");
  const std::string over = chargerJson();
  CHECK(over.find("\"flt\":\"\"") != std::string::npos);
  gSerial.clear();
  comes(ofRun("charger_fault", 5, kRun, ",\"flt\":[0,1,0]"), 3900);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), over);
  CHECK(gSerial.find(kNotToldLine) != std::string::npos);
  // (Of another run it is a fault of after the report: told, and on the page.)
  comes(ofRun("charger_fault", 5, kRun + 2, ",\"flt\":[0,1,0]"), 3910);
  CHECK_TEXT(newTexts(), "Silas: the solar charger reports: short circuit on LOAD (battery 11.7V).\n");
  CHECK(chargerJson().find("\"flt\":\"short circuit on LOAD\"") != std::string::npos);
}

// A daily report's part on the charger in the order of its run. The report says of which run of its
// client it is and how long that run had gone, as the charger's alarms do, and has its place among them
// by that (charger::runTime()), whichever note reached Notehub last. (The review's twenty-third round:
// a warning without a time, out of the client's flash, went by its note's time and was the newer word
// after a daily report that the client had made later and that showed LOAD clear of its cut-off, with
// a text and on the site page. And an all-clear that was put after such a warning stood against a
// report of later that had LOAD switched off, because that report went by its own, earlier time.)
static void testChargerReportsInTheRunsOrder() {
  static const char *const kClearText = "Silas: battery 11.7V, clear of the solar charger's LOAD cut-off at 11.5V again.\n";
  static const char *const kOffText = "Silas: the solar charger switched its LOAD output off (battery 11.7V, cut-off 11.5V).\n";
  static const uint32_t kRun = 5300251;
  static const char *const kOn = "{\"ls\":1,\"lvd\":11.5,\"flt\":[0,0,0]}";
  static const char *const kOff = "{\"ls\":3,\"cut\":2,\"lvd\":11.5,\"flt\":[0,0,0]}";
  // An alarm of the run, without a time or with one, `t` seconds after kDay0.
  const auto alarmOfRun = [](const char *alert, long t, uint32_t up, uint32_t run) {
    std::string note = chargerNote(t >= 0 ? (uint32_t)t : 0U - kDay0, alert, ",\"lvd\":11.5");
    note.insert(note.find(",\"alert\""), ",\"up\":" + std::to_string(up) + ",\"run\":" + std::to_string(run));
    return note;
  };
  const auto alarmOf = [&alarmOfRun](const char *alert, long t, uint32_t up) { return alarmOfRun(alert, t, up, kRun); };
  const auto comes = [](const std::string &note, uint32_t at) {
    gNow = (double)kDay0 + at + 10;
    alarmNote(note.c_str(), (double)kDay0 + at);
  };
  // A daily report whose solar block has the charger's part `chg`, its time `t` seconds after kDay0 (none:
  // the client's clock is not set) and what `ran` says of its run. Its note reaches Notehub `at` seconds
  // after kDay0, and the server 10 seconds later. It is Silas's, or the client's that is named.
  const auto reportComes = [](long t, const std::string &ran, const char *chg, uint32_t at, const char *uid = kSilas) {
    gNow = (double)kDay0 + at + 10;
    const std::string json = std::string("{\"c\":\"") + uid + "\",\"s\":\"Silas\",\"t\":" +
                             std::to_string(t >= 0 ? (kDay0 + (uint32_t)t) / 60 * 60 : 0) +
                             ",\"p\":0,\"v\":12.9,\"vs\":\"mppt\",\"solar\":{\"bv\":12.9,\"av\":0.3,\"chg\":" + chg +
                             (t >= 0 ? ",\"at\":" + std::to_string(kDay0 + (uint32_t)t) : "") + ran + "},\"sensors\":[],\"m\":false}";
    dailyHandled(json.c_str(), (double)kDay0 + at);
  };
  const auto ranOf = [](uint32_t up, uint32_t run) { return ",\"up\":" + std::to_string(up) + ",\"run\":" + std::to_string(run); };
  const auto ranFor = [&ranOf](uint32_t up) { return ranOf(up, kRun); };
  const auto pageAt = [](uint32_t at, const char *rest) { return "{\"at\":" + std::to_string(kDay0 + at) + rest; };
  const auto cutAt = [](charger::Cut cut) {
    const ClientMetadata *silas = findClientMetadata(kSilas);
    return silas != nullptr ? (long)silas->solarCharger.cutAt[cut] - (long)kDay0 : -1L;
  };
  static const char *const kOnPage = ",\"ls\":1,\"lvd\":11.5,\"flt\":\"\"}";
  static const char *const kOffPage = ",\"ls\":3,\"cut\":2,\"lvd\":11.5,\"flt\":\"\"}";

  // The client started 100 seconds after kDay0. An hour into its run the battery was close to the
  // cut-off: its clock was not set, the Notecard did not take the note, and the note waited. Two hours
  // into the run the clock is set and the daily report goes out, with LOAD on and clear; the Notecard
  // takes it, and the warning's note follows it out of the flash. The warning is the older word: no
  // text, and the page stays as the report has it. It went by the time of its poll.
  const std::string warning = alarmOf("load_cut_near", -1, 3600);
  freshServer();
  reportComes(7300, ranFor(7200), kOn, 7310);
  CHECK_TEXT(chargerJson(), pageAt(7300, kOnPage));
  gSerial.clear();
  comes(warning, 7312);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), pageAt(7300, kOnPage));
  CHECK_TEXT(chargerOwed(), "");
  CHECK(gSerial.find(kNotToldLine) != std::string::npos);
  CHECK(cutAt(charger::CUT_NEAR) == 3700);
  // What the server keeps of the run: its beginning by the report, and the two with their times.
  const ClientMetadata *silas = findClientMetadata(kSilas);
  CHECK(silas != nullptr && silas->solarCharger.runs.runs[0].run == kRun && silas->solarCharger.runs.runs[0].began == kDay0 + 100 &&
        silas->solarCharger.runs.runs[0].count == 2 && silas->solarCharger.runs.runs[0].ups[0] == 3600 &&
        silas->solarCharger.runs.runs[0].ats[0] == kDay0 + 3700 && silas->solarCharger.runs.runs[0].ups[1] == 7200 &&
        silas->solarCharger.runs.runs[0].ats[1] == kDay0 + 7300);
  // A warning that the client finds after the report is the news that it is.
  comes(alarmOf("load_cut_near", 9000, 8900), 9010);
  CHECK_TEXT(newTexts(), kNearText);
  CHECK(cutAt(charger::CUT_NEAR) == 9000);
  // All of that with a mark in the upper half of its 32 bits, which half of all runs have: the warning
  // from before the report is the older word.
  freshServer();
  reportComes(7300, ranOf(7200, 4294967281UL), kOn, 7310);
  comes(alarmOfRun("load_cut_near", -1, 3600, 4294967281UL), 7312);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), pageAt(7300, kOnPage));
  CHECK(cutAt(charger::CUT_NEAR) == 3700);

  // A report that names no run puts nothing in order, as before: the warning goes by its note's time,
  // and is the newer word. So it is where the report is of another run, or where what it says of its
  // run is no whole number.
  for (const std::string &ran : {std::string(), ranOf(7200, kRun + 2), std::string(",\"up\":7200"), std::string(",\"run\":5300251"),
                                 std::string(",\"up\":\"7200\",\"run\":5300251"), std::string(",\"up\":7200,\"run\":5300251.5"),
                                 std::string(",\"up\":-7200,\"run\":5300251"), std::string(",\"up\":7200,\"run\":0")}) {
    freshServer();
    reportComes(7300, ran, kOn, 7310);
    comes(warning, 7312);
    CHECK_TEXT(newTexts(), kNearText);
    CHECK_TEXT(chargerJson(), pageAt(7312, ",\"ls\":1,\"cut\":1,\"lvd\":11.5,\"flt\":\"\"}"));
  }

  // A report without a time of its own, of a client whose clock is not set yet: it goes by its note's,
  // and the warning from before it by where the two stand in the run.
  freshServer();
  reportComes(-1, ranFor(7200), kOn, 7310);
  CHECK_TEXT(chargerJson(), pageAt(7310, kOnPage));
  comes(warning, 7312);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), pageAt(7310, kOnPage));
  CHECK(cutAt(charger::CUT_NEAR) == 3710);

  // The other way about. The warning's note came out of the flash late, three hours and a half after
  // kDay0, and went by that time: the first that the server heard of the run. The all-clear that the
  // client found after it, with a time of its own two hours after kDay0, is the newer word, by a second.
  // The daily report of half an hour after that all-clear has LOAD switched off at the low battery, and
  // is the newest word of the three: the page has LOAD off. (By its own time it was older than the
  // all-clear as that was put, and the page stayed at clear.)
  const std::string clearAt = alarmOf("load_cut_clear", 7300, 7200);
  freshServer();
  comes(warning, 12600);
  CHECK_TEXT(newTexts(), kNearText);
  comes(clearAt, 12601);
  CHECK_TEXT(newTexts(), kClearText);
  CHECK_TEXT(chargerJson(), pageAt(12601, ",\"ls\":1,\"lvd\":11.5}"));
  reportComes(9100, ranFor(9000), kOff, 12602);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), pageAt(12602, kOffPage));
  CHECK(cutAt(charger::CUT_OFF) == 12602);
  // What the client finds next goes on from there: LOAD is on again an hour later.
  comes(alarmOf("load_on", 12800, 12700), 12810);
  CHECK(newTexts().find("LOAD") != std::string::npos);
  CHECK(chargerJson().find(pageAt(12800, ",\"ls\":1,")) == 0);
  // With the report first, the two alarms from before it are older words: no text, and LOAD stays off.
  freshServer();
  reportComes(9100, ranFor(9000), kOff, 9110);
  CHECK_TEXT(chargerJson(), pageAt(9100, kOffPage));
  comes(warning, 12600);
  comes(clearAt, 12601);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), pageAt(9100, kOffPage));
  CHECK(cutAt(charger::CUT_NEAR) == 3700);
  CHECK(cutAt(charger::CUT_NONE) == 7300);

  // A report's own time stands where the run's beginning, as a warning before it told it, would have
  // it earlier: the client's clock was set on by 100 seconds between the two.
  const std::string early = alarmOf("load_cut_near", 1000, 900);
  freshServer();
  comes(early, 1010);
  reportComes(7400, ranFor(7200), kOn, 7410);
  CHECK_TEXT(chargerJson(), pageAt(7400, kOnPage));
  // A report whose time the server does not take, of a clock that is two hours ahead, goes as one
  // without a time does: by that beginning and its own running time.
  freshServer();
  comes(early, 1010);
  reportComes(7300 + 7200, ranFor(7200), kOn, 7310);
  CHECK_TEXT(chargerJson(), pageAt(7300, kOnPage));
  // And one without a time that the client made before its clock was set, with LOAD still on, and
  // that comes out of the flash an hour after the cut-off's alarm: it is the older word of the two, of
  // the tenth minute of the run and not of the second before the alarm.
  freshServer();
  comes(alarmOf("load_cut", 1000, 900), 1010);
  CHECK_TEXT(newTexts(), kOffText);
  reportComes(-1, ranFor(600), kOn, 4600);
  CHECK(chargerJson().find(pageAt(1000, ",\"ls\":3,\"cut\":2,")) == 0);
  silas = findClientMetadata(kSilas);
  CHECK(silas != nullptr && silas->solarCharger.runs.runs[0].count == 2 && silas->solarCharger.runs.runs[0].ups[0] == 600 &&
        silas->solarCharger.runs.runs[0].ats[0] == kDay0 + 700 && silas->solarCharger.runs.runs[0].ats[1] == kDay0 + 1000);

  // Each client has its runs to itself: where two came to the same mark, a report of the one from an
  // hour into its run is not put before the other's of two hours into its own.
  for (const bool silasFirst : {true, false}) {
    freshServer();
    reportComes(7300, ranFor(7200), kOn, 7310, silasFirst ? kSilas : kSecondClient);
    reportComes(9000, ranFor(3600), kOn, 9010, silasFirst ? kSecondClient : kSilas);
    CHECK_TEXT(chargerJson(silasFirst ? kSecondClient : kSilas), pageAt(9000, kOnPage));
    CHECK_TEXT(chargerJson(silasFirst ? kSilas : kSecondClient), pageAt(7300, kOnPage));
  }

  // A report and an alarm of one second of the run go by one time, and the one that comes later says
  // how it is: LOAD went off at the poll after which the report was made.
  freshServer();
  reportComes(7300, ranFor(7200), kOn, 7310);
  comes(alarmOf("load_cut", 7300, 7200), 7312);
  CHECK_TEXT(newTexts(), kOffText);
  CHECK_TEXT(chargerJson(), pageAt(7300, ",\"ls\":3,\"cut\":2,\"lvd\":11.5,\"flt\":\"\"}"));

  // A report that comes a second time is taken once, in the run's order too.
  freshServer();
  reportComes(7300, ranFor(7200), kOn, 7310);
  reportComes(7300, ranFor(7200), kOn, 7400);
  silas = findClientMetadata(kSilas);
  CHECK(silas != nullptr && silas->solarCharger.runs.runs[0].count == 1 && silas->solarCharger.runs.runs[0].ats[0] == kDay0 + 7300);

  // A client that runs for longer than 49.7 days, after which its millis() starts over: how long it had
  // run counts on, and LOAD that goes off right after that, with a time of its own, is the newer word
  // beside the warning from right before it, whichever of the two notes comes first. (With a figure
  // that started over, the cut went by the second before the warning's time, and got no text.)
  for (const bool cutFirst : {false, true}) {
    const uint32_t t0 = 4300000;  // the client started at kDay0
    const std::string warned = alarmOf("load_cut_near", t0 + 4294900 - 4300000, 4294900), cut = alarmOf("load_cut", t0 + 4295000 - 4300000, 4295000);
    freshServer();
    comes(cutFirst ? cut : warned, t0 + 5);
    CHECK_TEXT(newTexts(), cutFirst ? kOffText : kNearText);
    comes(cutFirst ? warned : cut, t0 + 6);
    CHECK_TEXT(newTexts(), cutFirst ? "" : kOffText);
    CHECK_TEXT(chargerJson(), pageAt(t0 + 4295000 - 4300000, ",\"ls\":3,\"cut\":2,\"lvd\":11.5}"));
  }
}

// A client's runs in their order (the review's thirtieth round). A client that starts again leaves what
// its Notecard did not take in its flash, and the new run's first note goes out before those. A warning
// of the run before, from before the clock was set, came after the new run's daily report, and the
// server, which had never heard of that run, took it by its note's time: the newer word, with its text,
// and on the site page until the next report. Each alarm and each report's part on the charger says its
// run's number in the client's count of its runs ("rn"), and all that a run said is older than what a
// later run says (charger::runTime(), charger::ranBefore()).
static void testChargerRunsInTheirOrder() {
  static const uint32_t kOld = 5300251, kNew = 2654435761UL;
  static const char *const kOldNumber = "727449640", *const kNewNumber = "727449641";  // 0x2B5C0028 and the next
  static const char *const kOn = "{\"ls\":1,\"lvd\":11.5,\"flt\":[0,0,0]}";
  static const char *const kOff = "{\"ls\":3,\"cut\":2,\"lvd\":11.5,\"flt\":[0,0,0]}";
  static const char *const kOnPage = ",\"ls\":1,\"lvd\":11.5,\"flt\":\"\"}";
  static const char *const kNearPage = ",\"ls\":1,\"cut\":1,\"lvd\":11.5,\"flt\":\"\"}";
  static const char *const kOffPage = ",\"ls\":3,\"cut\":2,\"lvd\":11.5,\"flt\":\"\"}";
  // What a note says of its run: how long it had gone, its mark and, but for "", its number as written.
  const auto ranOf = [](uint32_t up, uint32_t run, const std::string &number) {
    return ",\"up\":" + std::to_string(up) + ",\"run\":" + std::to_string(run) + (number.empty() ? "" : ",\"rn\":" + number);
  };
  // An alarm, without a time or with one, `t` seconds after kDay0, as it reaches Notehub `at` seconds
  // after kDay0 and the server 10 seconds later.
  const auto alarmComes = [](const char *alert, long t, const std::string &ran, uint32_t at) {
    std::string note = chargerNote(t >= 0 ? (uint32_t)t : 0U - kDay0, alert, ",\"lvd\":11.5");
    note.insert(note.find(",\"alert\""), ran);
    gNow = (double)kDay0 + at + 10;
    alarmNote(note.c_str(), (double)kDay0 + at);
  };
  // A daily report with the charger's part `chg`, likewise.
  const auto reportComes = [](long t, const std::string &ran, const char *chg, uint32_t at) {
    gNow = (double)kDay0 + at + 10;
    const std::string json = std::string("{\"c\":\"") + kSilas + "\",\"s\":\"Silas\",\"t\":" +
                             std::to_string(t >= 0 ? (kDay0 + (uint32_t)t) / 60 * 60 : 0) +
                             ",\"p\":0,\"v\":12.9,\"vs\":\"mppt\",\"solar\":{\"bv\":12.9,\"av\":0.3,\"chg\":" + chg +
                             (t >= 0 ? ",\"at\":" + std::to_string(kDay0 + (uint32_t)t) : "") + ran + "},\"sensors\":[],\"m\":false}";
    dailyHandled(json.c_str(), (double)kDay0 + at);
  };
  const auto pageAt = [](uint32_t at, const char *rest) { return "{\"at\":" + std::to_string(kDay0 + at) + rest; };
  const auto cutAt = [](charger::Cut cut) {
    const ClientMetadata *silas = findClientMetadata(kSilas);
    return silas != nullptr ? (long)silas->solarCharger.cutAt[cut] - (long)kDay0 : -1L;
  };

  // The client started 100 seconds after kDay0. An hour into that run the battery was close to the
  // cut-off: the clock was not set, the Notecard did not take the note, and the note waited. The client
  // started again, 7000 seconds after kDay0. Five minutes into the new run its clock is set and its
  // daily report goes out, with LOAD on and clear; the Notecard takes it, and the warning's note
  // follows it out of the flash. The warning is the older word: no text, and the page stays as the
  // report has it. It goes by the second before the new run began.
  freshServer();
  reportComes(7300, ranOf(300, kNew, kNewNumber), kOn, 7310);
  CHECK_TEXT(chargerJson(), pageAt(7300, kOnPage));
  gSerial.clear();
  alarmComes("load_cut_near", -1, ranOf(3600, kOld, kOldNumber), 7312);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), pageAt(7300, kOnPage));
  CHECK_TEXT(chargerOwed(), "");
  CHECK(gSerial.find(kNotToldLine) != std::string::npos);
  CHECK(cutAt(charger::CUT_NEAR) == 6999);
  // What the server keeps of the two runs: each with its number, the new one's beginning by its
  // report, and the old one's no later than its warning allows.
  const ClientMetadata *silas = findClientMetadata(kSilas);
  CHECK(silas != nullptr);
  if (silas != nullptr) {
    const charger::RunClock &older = silas->solarCharger.runs.runs[0], &newer = silas->solarCharger.runs.runs[1];
    CHECK(older.run == kOld && older.number == 0x2B5C0028UL && older.began == kDay0 + 3399 && older.count == 1 && older.ups[0] == 3600 &&
          older.ats[0] == kDay0 + 6999);
    CHECK(newer.run == kNew && newer.number == 0x2B5C0029UL && newer.began == kDay0 + 7000 && newer.count == 1 && newer.ups[0] == 300 &&
          newer.ats[0] == kDay0 + 7300);
    CHECK(silas->solarCharger.runs.runs[2].run == 0);
  }
  // A warning that the new run finds after its report is the news that it is.
  alarmComes("load_cut_near", 9000, ranOf(2000, kNew, kNewNumber), 9010);
  CHECK_TEXT(newTexts(), kNearText);
  CHECK(cutAt(charger::CUT_NEAR) == 9000);

  // Without the numbers, as it was, nothing says which run came first: the warning goes by its note's
  // time and is the newer word, with its text and on the page. So it is where one of the two notes has
  // no number, as with a client whose firmware is older or a board that keeps no count; where the
  // numbers are of two countings; where a number is none (no whole number of 32 bits, 0, or a count
  // without the tag of its counting); and where the warning's run is the later one by the numbers.
  struct Pair {
    const char *reports, *warnings;
  };
  for (const Pair &pair : {Pair{"", ""}, Pair{kNewNumber, ""}, Pair{"", kOldNumber}, Pair{kNewNumber, "2004287528"},
                           Pair{kNewNumber, "\"727449640\""}, Pair{kNewNumber, "727449640.5"}, Pair{kNewNumber, "-727449640"},
                           Pair{kNewNumber, "4294967296"}, Pair{kNewNumber, "0"}, Pair{kNewNumber, "40"}, Pair{kNewNumber, "true"},
                           Pair{"\"727449641\"", kOldNumber}, Pair{"727449641.5", kOldNumber}, Pair{"41", kOldNumber}, Pair{"41", "40"},
                           Pair{kOldNumber, kNewNumber}, Pair{kNewNumber, kNewNumber}}) {
    freshServer();
    reportComes(7300, ranOf(300, kNew, pair.reports), kOn, 7310);
    alarmComes("load_cut_near", -1, ranOf(3600, kOld, pair.warnings), 7312);
    CHECK_TEXT(newTexts(), kNearText);
    CHECK_TEXT(chargerJson(), pageAt(7312, kNearPage));
  }

  // The other way about: the warning's note is read first, as the server reads alarms before the reports
  // that came with them. It is all that the server knows by then, and has its text. The report of the
  // run after it, with its own time from twelve seconds before the warning's note, is the newer word, by
  // a second: the page has LOAD on and clear. (By its own time, as it was, the report was the older
  // word, and the warning stood on the page until the next report.)
  for (const bool numbered : {true, false}) {
    freshServer();
    alarmComes("load_cut_near", -1, ranOf(3600, kOld, numbered ? kOldNumber : ""), 7312);
    CHECK_TEXT(newTexts(), kNearText);
    CHECK_TEXT(chargerJson(), pageAt(7312, ",\"ls\":1,\"cut\":1,\"lvd\":11.5}"));
    reportComes(7300, ranOf(300, kNew, numbered ? kNewNumber : ""), kOn, 7314);
    CHECK_TEXT(newTexts(), "");
    CHECK_TEXT(chargerJson(), numbered ? pageAt(7313, kOnPage) : pageAt(7312, kNearPage));
  }

  // A report is put in its run's place as an alarm is. The old run's last report, from before the clock
  // was set, had LOAD switched off and waited in the flash; the new run found LOAD on, with a time, and
  // said so; then the report's note comes. LOAD stays on.
  for (const bool numbered : {true, false}) {
    freshServer();
    alarmComes("load_on", 7300, ranOf(300, kNew, numbered ? kNewNumber : ""), 7310);
    CHECK(newTexts().find("LOAD") != std::string::npos);
    CHECK(chargerJson().find(pageAt(7300, ",\"ls\":1,")) == 0);
    reportComes(-1, ranOf(3600, kOld, numbered ? kOldNumber : ""), kOff, 7312);
    CHECK_TEXT(newTexts(), "");
    if (numbered) {
      // (The faults are the report's, the only note that has them.)
      CHECK_TEXT(chargerJson(), pageAt(7300, kOnPage));
      CHECK(cutAt(charger::CUT_OFF) == 6999);
    } else {
      CHECK_TEXT(chargerJson(), pageAt(7312, kOffPage));
    }
  }

  // A client that started again five times, each time with the controller's warning in the reading of
  // its start, five seconds into the run, without a clock and without a Notecard that took the note.
  // The sixth run's report goes out, and the five warnings after it. None has a text, and the page
  // stays as the report has it: the run that goes on keeps its place among the three whose order the
  // server keeps. (As it was, the first of the five had its text and all were on the page in turn.
  // With the numbers and a place that goes to whichever run was heard of longest ago, the third
  // took the place of the run that goes on, and was the newer word.)
  for (const bool numbered : {true, false}) {
    freshServer();
    reportComes(7300, ranOf(300, kNew, numbered ? "727449645" : ""), kOn, 7310);
    std::string texts;
    for (uint32_t run = 0; run < 5; ++run) {
      alarmComes("load_cut_near", -1, ranOf(5, kOld + 2 * run, numbered ? std::to_string(727449640UL + run) : ""), 7312 + run);
      texts += newTexts();
      CHECK_TEXT(chargerJson(), numbered ? pageAt(7300, kOnPage) : pageAt(7312 + run, kNearPage));
      CHECK(cutAt(charger::CUT_NEAR) == (numbered ? 6999 : 7312 + (long)run));
    }
    CHECK_TEXT(texts, numbered ? "" : kNearText);
    silas = findClientMetadata(kSilas);
    CHECK(silas != nullptr);
    if (silas != nullptr && numbered) {
      const charger::RunClocks &runs = silas->solarCharger.runs;
      CHECK(runs.runs[0].run == kOld + 8 && runs.runs[1].run == kOld + 6 && runs.runs[2].run == kNew && runs.runs[2].began == kDay0 + 7000);
    }
  }
}

// The cut-off of a warning and of a daily report that are of one second of the client's run (the review's
// twenty-ninth round). The charger's own warning goes out before its cut-off is read, and names none
// where the client had none that stands; a report that the client makes in the same second, after that
// read, names it. The two go by one time (charger::runTime()), and the site page has the cut-off
// whichever of the notes comes last: the warning's, coming after the report's, took it off the page
// until the next report.
static void testChargerCutoffOfOneSecond() {
  static const uint32_t kRun = 5300251, kUp = 7200;
  static const char *const kNear = "{\"ls\":2,\"cut\":1,\"lvd\":11.5,\"flt\":[0,0,0]}";
  static const char *const kNoCutoffText =
      "Silas: battery 11.7V; the solar charger is about to switch its LOAD output off, and this TankAlarm with it if LOAD feeds it.\n";
  const std::string ran = ",\"up\":" + std::to_string(kUp) + ",\"run\":" + std::to_string(kRun);
  // The warning, with its time `t` seconds after kDay0 or without one, as it reaches Notehub `at` seconds
  // after kDay0 and the server 10 seconds later.
  const auto warningComes = [&ran](long t, uint32_t at) {
    std::string note = chargerNote(t >= 0 ? (uint32_t)t : 0U - kDay0, "load_cut_near");
    note.insert(note.find(",\"alert\""), ran);
    gNow = (double)kDay0 + at + 10;
    alarmNote(note.c_str(), (double)kDay0 + at);
  };
  const auto reportComes = [&ran](long t, uint32_t at) {
    gNow = (double)kDay0 + at + 10;
    const std::string json = std::string("{\"c\":\"") + kSilas + "\",\"s\":\"Silas\",\"t\":" +
                             std::to_string(t >= 0 ? (kDay0 + (uint32_t)t) / 60 * 60 : 0) +
                             ",\"p\":0,\"v\":11.7,\"vs\":\"mppt\",\"solar\":{\"bv\":11.7,\"av\":0.3,\"chg\":" + kNear +
                             (t >= 0 ? ",\"at\":" + std::to_string(kDay0 + (uint32_t)t) : "") + ran + "},\"sensors\":[],\"m\":false}";
    dailyHandled(json.c_str(), (double)kDay0 + at);
  };
  for (bool reportLast : {false, true}) {
    for (bool own : {true, false}) {       // whether the client's clock was set
      for (long second : {7300L, 7301L}) {  // the report's, by the client's clock: the warning's, or the next
        freshServer();
        for (bool report : {!reportLast, reportLast}) {
          const uint32_t at = report == reportLast ? 7312 : 7310;
          if (report) {
            reportComes(own ? second : -1, at);
          } else {
            warningComes(own ? 7300 : -1, at);
          }
        }
        // The warning is told, once. The page has LOAD near its cut-off by both, and the cut-off.
        CHECK_TEXT(newTexts(), kNoCutoffText);
        const uint32_t time = own ? (uint32_t)second : 7310;
        CHECK_TEXT(chargerJson(), "{\"at\":" + std::to_string(kDay0 + time) + (reportLast ? ",\"ls\":2" : ",\"ls\":1") +
                                      ",\"cut\":1,\"lvd\":11.5,\"flt\":\"\"}");
        const ClientMetadata *silas = findClientMetadata(kSilas);
        CHECK(silas != nullptr && silas->solarCharger.cutoffVolts == 11.5f && silas->solarCharger.cutoffAt == kDay0 + time);
        CHECK_TEXT(chargerOwed(), "");
        CHECK(gLiveJ == 0 && gOpenFiles == 0);
      }
    }
  }
  // A warning of a later poll that names none is the newer word, and the page has none then.
  freshServer();
  reportComes(7300, 7310);
  warningComes(7300, 7312);
  CHECK_TEXT(newTexts(), kNoCutoffText);
  std::string later = chargerNote(7360, "load_cut_near");
  later.insert(later.find(",\"alert\""), ",\"up\":" + std::to_string(kUp + 60) + ",\"run\":" + std::to_string(kRun));
  gNow = (double)kDay0 + 7380;
  alarmNote(later.c_str(), gNow - 10.0);
  CHECK_TEXT(chargerJson(), "{\"at\":" + std::to_string(kDay0 + 7360) + ",\"ls\":1,\"cut\":1,\"flt\":\"\"}");
}

// The same at random: 500 runs of a client, each with two to four things said of LOAD, an alarm or a
// daily report, the first of them from before the client's clock was set or all with a time. Their
// notes reach the server in every order, each some seconds to ten minutes after the one before, and
// after the last of them the site page has LOAD as the client found it last.
static void testChargerRunsAtRandom() {
  uint32_t seed = 23;
  const auto random = [&seed](uint32_t below) {
    seed = seed * 1664525UL + 1013904223UL;
    return (seed >> 8) % below;
  };
  struct Said {
    bool report;
    int load;     // 0: on and clear of the cut-off, 1: close to it, 2: switched off at it
    uint32_t up;  // how long the run had gone
    long t;       // its time in seconds after kDay0, or -1: the clock was not set yet
  };
  static const char *const kAlerts[] = {"load_cut_clear", "load_cut_near", "load_cut"};
  static const char *const kDays[] = {"{\"ls\":1,\"lvd\":11.5}", "{\"ls\":1,\"cut\":1,\"lvd\":11.5}", "{\"ls\":3,\"cut\":2,\"lvd\":11.5}"};
  static const char *const kPages[] = {",\"ls\":1,\"lvd\":11.5", ",\"ls\":1,\"cut\":1,\"lvd\":11.5", ",\"ls\":3,\"cut\":2,\"lvd\":11.5"};
  unsigned long orders = 0, reports = 0, undated = 0, lastIsReport = 0, upperMarks = 0;
  for (int run = 0; run < 500; ++run) {
    // The mark is any odd number of 32 bits.
    const uint32_t mark = (uint32_t)(random(0x7FFFFFFFUL) * 2654435761ULL) | 1UL, began = 100 + random(3000);
    const size_t count = 2 + random(3);
    upperMarks += mark >= 0x80000000UL ? 1 : 0;
    // The clock is set before the first of them, or before a later one, or not at all.
    const size_t clockFrom = random(3) == 0 ? 0 : random((uint32_t)count + 1);
    std::vector<Said> said;
    uint32_t up = 30 + random(600);
    for (size_t i = 0; i < count; ++i) {
      said.push_back({random(3) == 0, (int)random(3), up, i >= clockFrom ? (long)(began + up) : -1L});
      up += 60 + random(7200);
      reports += said.back().report ? 1 : 0;
      undated += said.back().t < 0 ? 1 : 0;
    }
    lastIsReport += said.back().report ? 1 : 0;
    std::vector<size_t> order;
    for (size_t i = 0; i < count; ++i) {
      order.push_back(i);
    }
    do {
      ++orders;
      freshServer();
      // The first note comes when the client has found them all, the others after it.
      uint32_t at = began + said.back().up + 5 + random(4000);
      for (const size_t i : order) {
        const Said &one = said[i];
        const std::string ran = ",\"up\":" + std::to_string(one.up) + ",\"run\":" + std::to_string(mark);
        gNow = (double)kDay0 + at + 10;
        if (one.report) {
          const std::string json = std::string("{\"c\":\"") + kSilas + "\",\"s\":\"Silas\",\"t\":" +
                                   std::to_string(one.t >= 0 ? (kDay0 + (uint32_t)one.t) / 60 * 60 : 0) +
                                   ",\"p\":0,\"v\":12.9,\"vs\":\"mppt\",\"solar\":{\"bv\":12.9,\"av\":0.3,\"chg\":" + kDays[one.load] +
                                   (one.t >= 0 ? ",\"at\":" + std::to_string(kDay0 + (uint32_t)one.t) : "") + ran +
                                   "},\"sensors\":[],\"m\":false}";
          dailyHandled(json.c_str(), (double)kDay0 + at);
        } else {
          std::string note = chargerNote(one.t >= 0 ? (uint32_t)one.t : 0U - kDay0, kAlerts[one.load], ",\"lvd\":11.5");
          note.insert(note.find(",\"alert\""), ran);
          alarmNote(note.c_str(), (double)kDay0 + at);
        }
        at += 1 + random(600);
      }
      const std::string page = chargerJson();
      const bool right = page.find(kPages[said.back().load]) != std::string::npos &&
                         (said.back().load != 0 || page.find("\"cut\"") == std::string::npos);
      CHECK(right);
      if (!right) {
        printf("  run %d: the page is %s, and the last of %u was %s\n", run, page.c_str(), (unsigned)count, kDays[said.back().load]);
      }
    } while (std::next_permutation(order.begin(), order.end()));
  }
  printf("  (%lu orders of arrival; of the 500 runs' alarms and reports %lu were reports and %lu had no time; %lu runs ended with a report; %lu had a mark in the upper half)\n",
         orders, reports, undated, lastIsReport, upperMarks);
  CHECK(orders > 5000 && reports > 300 && undated > 300 && lastIsReport > 100 && upperMarks > 150);
}

// The same in 300 random histories of a client's alarms and daily reports. Where some of the alarms
// reach the server a second or a third time, the site page and the texts are at every note those of a
// server that each note reaches once: those that go by their notes' times less than twelve hours
// after the first, and those with a time of their own whenever they come, up to a day and a half
// later.
static void testChargerAlarmsWithoutATimeTwiceAtRandom() {
  static const char *const kAlerts[] = {"load_cut_near", "load_cut", "load_cut_clear", "load_on", "charger_fault"};
  static const char *const kFaults[] = {"[0,1,0]", "[16,0,0]", "[16,1,0]", "[0,2,0]", "[0,0,0]"};
  uint32_t seed = 367;
  const auto random = [&seed](uint32_t below) {
    seed = seed * 1664525UL + 1013904223UL;
    return (seed >> 8) % below;
  };
  struct Arrival {
    std::string note;  // an alarm's note, or the charger's block of a daily report
    uint32_t at;       // when it reaches Notehub, in seconds after kDay0
    bool report;
    bool byItsNote;    // an alarm that goes by that time, for want of one of its own that the server takes
    bool again;
  };
  // The note reaches the server. What the site page and the texts are after it.
  const auto comes = [](const Arrival &arrival) {
    if (arrival.report) {
      chargerReport(kDay0 + arrival.at - 20, arrival.at, arrival.note);
    } else {
      gNow = (double)kDay0 + arrival.at + 10.0;
      alarmNote(arrival.note.c_str(), gNow - 10.0);
    }
    return chargerJson() + "\n" + newTexts() + chargerOwed();
  };
  unsigned long agains = 0, texts = 0, ownTimeTaken = 0, lateAgains = 0;
  for (int history = 0; history < 300; ++history) {
    std::vector<Arrival> once;
    uint32_t at = 100;
    const uint32_t count = 4 + random(9);
    for (uint32_t i = 0; i < count; ++i) {
      at += 60 + random(3 * 3600);
      const uint32_t kind = random(20);
      if (kind < 5) {
        const char *load = random(3) == 0 ? "3" : "1";
        const std::string block = std::string("{\"ls\":") + load + ",\"lvd\":11.5,\"flt\":" + kFaults[random(5)] + "}";
        once.push_back({block, at, true, false, false});
        continue;
      }
      // An alarm's own time: none, one that is more than ten minutes ahead of its note's, which the
      // server does not take, or that of its poll. No two alarms of a history have the same body.
      const uint32_t t = kind < 10 ? 0 : kind < 13 ? kDay0 + at + 601 + random(2 * 3600) : kDay0 + at - 20;
      const char *alert = kAlerts[random(5)];
      const bool fault = strcmp(alert, "charger_fault") == 0;
      char json[320];
      snprintf(json, sizeof(json),
               "{\"c\":\"%s\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":%lu,\"alert\":\"%s\",\"%s\":%s,\"bv\":11.%u,\"se\":true}", kSilas,
               (unsigned long)t, alert, fault ? "flt" : "lvd", fault ? kFaults[random(4)] : "11.5", (unsigned)(40 + i));
      once.push_back({json, at, false, kind < 13, false});
    }
    // Every second of the alarms comes again, and a third of these a third time.
    std::vector<Arrival> twice = once;
    for (const Arrival &arrival : once) {
      uint32_t more = arrival.report ? 0 : random(2);
      if (more != 0 && random(3) == 0) {
        ++more;
      }
      for (; more > 0; --more) {
        const uint32_t later = 1 + random(arrival.byItsNote ? 12 * 3600 - 1 : 36 * 3600);
        twice.push_back({arrival.note, arrival.at + later, false, arrival.byItsNote, true});
        lateAgains += !arrival.byItsNote && later >= 12 * 3600;
      }
    }
    std::stable_sort(twice.begin(), twice.end(), [](const Arrival &a, const Arrival &b) { return a.at < b.at; });

    freshServer();
    std::vector<std::string> want;
    for (const Arrival &arrival : once) {
      want.push_back(comes(arrival));
      texts += want.back().find("\nSilas: ") != std::string::npos;
    }
    freshServer();
    size_t taken = 0;
    for (const Arrival &arrival : twice) {
      if (!arrival.again) {
        CHECK(taken < want.size());
        if (taken < want.size()) {
          CHECK_TEXT(comes(arrival), want[taken]);
        }
        ++taken;
        continue;
      }
      ++agains;
      JsonDocument doc;
      deserializeJson(doc, arrival.note);
      ownTimeTaken += arrival.byItsNote && (doc["t"] | 0.0) > 0.0 && (doc["t"] | 0.0) <= (double)kDay0 + arrival.at + 600.0;
      gNow = (double)kDay0 + arrival.at + 10.0;
      const std::string before = chargerJson() + "\n";
      gSerial.clear();
      CHECK_TEXT(comes(arrival), before);
      CHECK(gSerial.find(" came a second time and is left out") != std::string::npos);
    }
    CHECK(taken == want.size());
  }
  // The histories have what they are about: notes that come again, some of those that went by their
  // notes' times late enough for the server to take the time of their own, some of those with a time
  // of their own after the twelve hours, and texts.
  CHECK(agains > 600 && ownTimeTaken > 100 && lateAgains > 200 && texts > 600);
  if (agains <= 600 || ownTimeTaken <= 100 || lateAgains <= 200 || texts <= 600) {
    printf("histories: %lu again, %lu with their own time taken, %lu late, %lu texts\n", agains, ownTimeTaken, lateAgains, texts);
  }
}

// What the Notecard refuses of the charger's alarms is owed, and loop() tries it again
// (retryOwedChargerAlarms()): the text, the email, or both; of LOAD's alarms and of the faults.
static void testChargerAlarmsRefused() {
  for (int way = 1; way <= 3; ++way) {
    for (bool fault : {false, true}) {
      const bool noText = (way & 1) != 0, noEmail = (way & 2) != 0;
      const char *const name = fault ? "charger_fault" : "load_cut_near";
      const char *const more = fault ? ",\"flt\":[0,1,0]" : ",\"lvd\":11.5";
      const std::string text = fault ? kChargerFault : kNearText;
      const std::string owes = std::string(name) + ":" + (noText ? "t" : "") + (noEmail ? "e" : "");
      const auto linesAreTrue = [noText, noEmail]() {
        const std::string head = "Solar charger alarm of dev:860000000000001: ", tail = " not sent, trying again in 5 minutes\n";
        CHECK((gSerial.find(head + "text" + tail) != std::string::npos) == noText);
        CHECK((gSerial.find(head + "email" + tail) != std::string::npos) == noEmail);
        gSerial.clear();
      };
      // Every try at the text is one, and of the email two notes in a row, unless the first is taken.
      const auto tries = [noText, noEmail](int texts, size_t emails) {
        CHECK(gSmsTries == (noText ? texts : 1) && gEmailTries.size() == (noEmail ? emails : 1U));
      };
      freshServer();
      gSmsRefused = noText;
      gCardRefusing = noEmail ? "Silas" : "";
      gCardTrace.clear();
      chargerAlarm(0, name, more);
      CHECK(gSms.size() == (noText ? 0U : 1U) && gEmails.size() == (noEmail ? 0U : 1U));
      tries(1, 2);
      CHECK_TEXT(chargerOwed(), owes);
      linesAreTrue();
      // The watchdog is kicked after the last answer of the Notecard's, to the text and to the email.
      CHECK_TEXT(gCardTrace, noEmail ? "kick kick note.add kick note.add kick " : "kick kick note.add kick ");

      // Not before five minutes are over; then what is owed alone, one of the two in a pass, and as long
      // again after a try that was refused.
      passAfter(299999);
      tries(1, 2);
      passAfter(1);
      tries(2, noText ? 2 : 4);
      passAfter(0);
      tries(2, 4);
      passAfter(0);
      tries(2, 4);
      CHECK_TEXT(chargerOwed(), owes);
      linesAreTrue();
      gSmsRefused = false;
      gCardRefusing.clear();
      passAfter(299999);
      CHECK_TEXT(chargerOwed(), owes);
      passAfter(1);
      CHECK_TEXT(chargerOwed(), noText && noEmail ? std::string(name) + ":e" : "");
      passAfter(0);
      CHECK_TEXT(chargerOwed(), "");
      CHECK(gSerial.find("not sent") == std::string::npos);
      tries(3, 5);
      // Every try at the email had the same id: the bridge sends one that went out unanswered once.
      CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].id,
                 std::string("dev:860000000099999-") + name + "-dev:860000000000001-1796371200-" + (fault ? "1" : "0"));
      CHECK_TEXT(newTexts(), text);
      // Told once, and nothing more is owed.
      passesAfter(600000);
      CHECK_TEXT(newTexts(), "");
      // Told now: a client that restarted and found the same gets no other for twelve hours.
      chargerAlarm(1800, name, more);
      CHECK_TEXT(newTexts(), "");
      CHECK_TEXT(chargerOwed(), "");
      CHECK(gLiveJ == 0 && gOpenFiles == 0);
    }
  }

  // The Notecard took the email, and its answer was lost: a second note with the first one's id.
  freshServer();
  gCardReplies = {CARD_LOST, CARD_SILENT};
  chargerAlarm(0, "load_cut", ",\"lvd\":11.5");
  CHECK_TEXT(chargerOwed(), "load_cut:e");
  passAfter(300000);
  CHECK_TEXT(chargerOwed(), "");
  CHECK(gEmails.size() == 2 && gEmails[0].id == gEmails[1].id && gEmails[0].message == gEmails[1].message);
}

// The note of an alarm comes a second time while its text and its email are still to go out: it changes
// nothing, and the next try comes when it would have come.
static void testChargerAlarmTwiceWhileOwed() {
  for (bool fault : {false, true}) {
    const char *const name = fault ? "charger_fault" : "load_cut_near";
    const char *const more = fault ? ",\"flt\":[0,1,0]" : ",\"lvd\":11.5";
    freshServer();
    gSmsRefused = true;
    gCardRefusing = "Silas";
    chargerAlarm(0, name, more);
    CHECK(gSmsTries == 1 && gEmailTries.size() == 2);
    gMillis += 240000;
    chargerAlarm(0, name, more, true, 270);
    CHECK(gSmsTries == 1 && gEmailTries.size() == 2);
    CHECK_TEXT(chargerOwed(), std::string(name) + ":te");
    passAfter(59999);
    CHECK(gSmsTries == 1 && gEmailTries.size() == 2);
    passAfter(1);
    passAfter(0);
    CHECK(gSmsTries == 2 && gEmailTries.size() == 4);
    // Another alarm is tried at once.
    chargerAlarm(600, name, more);
    CHECK(gSmsTries == 3 && gEmailTries.size() == 6);
    gSmsRefused = false;
    gCardRefusing.clear();
    passesAfter(300000);
    CHECK_TEXT(newTexts(), fault ? kChargerFault : kNearText);
    CHECK_TEXT(chargerOwed(), "");
  }
}

// A new client, where the table of clients is full, takes the place of the one whose voltage is the
// oldest. One that has a text or an email of its charger's still to go out keeps its place, unless all have.
static void testChargerAlarmsInAFullTable() {
  const auto uidOf = [](unsigned i) { return "dev:" + std::to_string(860000000001000ULL + i); };
  const auto fill = [&uidOf](const std::function<double(unsigned)> &voltageAt) {
    freshServer();
    gClientMetadataCount = 0;
    for (unsigned i = 0; i < MAX_CLIENT_METADATA; ++i) {
      ClientMetadata *meta = findOrCreateClientMetadata(uidOf(i).c_str());
      CHECK(meta != nullptr);
      meta->vinVoltageEpoch = voltageAt(i);
    }
    CHECK(gClientMetadataCount == MAX_CLIENT_METADATA);
  };
  // The warning of a client that never told of a voltage is refused, and another new client is heard of.
  fill([](unsigned i) { return i == 7 ? 0.0 : (double)kDay0 + i; });
  gSmsRefused = true;
  gNow = (double)kDay0 + 30.0;
  const auto warns = [&uidOf](unsigned i) {
    alarmNote(("{\"c\":\"" + uidOf(i) + "\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":" + std::to_string(kDay0) +
               ",\"alert\":\"load_cut_near\",\"lvd\":11.5,\"bv\":11.68,\"se\":true}").c_str(),
              gNow - 10.0);
  };
  warns(7);
  CHECK_TEXT(chargerOwed(uidOf(7).c_str()), "load_cut_near:t");
  ClientMetadata *added = findOrCreateClientMetadata(uidOf(20).c_str());
  CHECK(added != nullptr);
  added->vinVoltageEpoch = gNow;
  CHECK_TEXT(chargerOwed(uidOf(7).c_str()), "load_cut_near:t");
  CHECK(findClientMetadata(uidOf(0).c_str()) == nullptr && gClientMetadataCount == MAX_CLIENT_METADATA);
  gSmsRefused = false;
  passesAfter(300000);
  CHECK_TEXT(newTexts(), kNearText);
  // Told, it is the one that goes.
  CHECK(findOrCreateClientMetadata(uidOf(21).c_str()) != nullptr);
  CHECK(findClientMetadata(uidOf(7).c_str()) == nullptr && findClientMetadata(uidOf(20).c_str()) == added);

  // Voltages of any times, and any of the clients with something owed: in either way, of each kind.
  uint32_t random = 12345;
  const auto next = [&random](uint32_t n) {
    random = random * 1103515245UL + 12345UL;
    return (random >> 16) % n;
  };
  for (int round = 0; round < 400; ++round) {
    fill([&next](unsigned) { return (double)kDay0 + next(1000); });
    const uint32_t oneIn = next(4);  // 0: all of them
    for (ClientMetadata &meta : gClientMetadata) {
      if (oneIn == 0 || next(oneIn + 1) == 0) {
        meta.solarCharger.owed[next(charger::KINDS)][next(charger::WAYS)].alert.event = charger::EVENT_FAULT;
      }
    }
    const ClientMetadata *goes = nullptr;
    for (bool owes : {false, true}) {
      for (const ClientMetadata &meta : gClientMetadata) {
        if (charger::owesAny(meta.solarCharger) == owes && (goes == nullptr || meta.vinVoltageEpoch < goes->vinVoltageEpoch)) {
          goes = &meta;
        }
      }
      if (goes != nullptr) {
        break;
      }
    }
    const std::string gone = goes->clientUid;
    CHECK(findOrCreateClientMetadata(uidOf(20).c_str()) == goes);
    CHECK(findClientMetadata(gone.c_str()) == nullptr && !charger::owesAny(goes->solarCharger));
  }
}

// An alarm that nobody was told of is not taken as told: the same from a client that restarted is told
// at once, and takes its place.
static void testChargerAlarmsOwedAndNewer() {
  freshServer();
  gSmsRefused = true;
  gCardRefusing = "Silas";
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
  chargerAlarm(20, "charger_fault", ",\"flt\":[0,1,0]");
  CHECK_TEXT(chargerOwed(), "load_cut_near:te charger_fault:te");
  gSmsRefused = false;
  gCardRefusing.clear();
  chargerAlarm(60, "load_cut_near", ",\"lvd\":11.6");
  CHECK_TEXT(newTexts(), "Silas: battery 11.7V; at 11.6V the solar charger switches its LOAD output off, and this TankAlarm with it if LOAD feeds it.\n");
  CHECK_TEXT(chargerOwed(), "charger_fault:te");
  passesAfter(300000);
  CHECK_TEXT(newTexts(), kChargerFault);
  CHECK_TEXT(chargerOwed(), "");

  // The text is owed and the email went out: that is told, and the text still follows.
  freshServer();
  gSmsRefused = true;
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
  gSmsRefused = false;
  chargerAlarm(60, "load_cut_near", ",\"lvd\":11.5");
  CHECK(gSms.empty() && gEmails.size() == 1 && gSerial.find(kNotToldLine) != std::string::npos);
  CHECK_TEXT(chargerOwed(), "load_cut_near:t");
  passAfter(300000);
  CHECK_TEXT(newTexts(), kNearText);

  // What came to pass meanwhile is told, and the warning of it no more. The same where the newer alarm
  // asks for no text, and where a daily report says otherwise (a pass of loop() follows the report).
  for (int way = 0; way < 3; ++way) {
    freshServer();
    gSmsRefused = true;
    gCardRefusing = "Silas";
    chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
    CHECK_TEXT(chargerOwed(), "load_cut_near:te");
    gSmsRefused = false;
    gCardRefusing.clear();
    if (way < 2) {
      chargerAlarm(60, "load_cut", ",\"lvd\":11.5", way == 0);
    } else {
      gNow = (double)kDay0 + 100.0;
      dailyNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"t\":1796371290,\"p\":0,\"m\":false,"
                "\"solar\":{\"bv\":12.9,\"av\":0.3,\"chg\":{\"ls\":1,\"lvd\":11.5,\"flt\":[0,0,0]}},\"sensors\":[]}",
                gNow - 10.0);
    }
    CHECK_TEXT(newTexts(), way == 0 ? "Silas: the solar charger switched its LOAD output off (battery 11.7V, cut-off 11.5V).\n" : "");
    CHECK_TEXT(chargerOwed(), way == 1 ? "load_cut_near:te" : "");
    passesAfter(300000);
    CHECK_TEXT(newTexts(), "");
    CHECK_TEXT(chargerOwed(), "");
    CHECK(gSmsTries == (way == 0 ? 2 : 1) && gEmailTries.size() == (way == 0 ? 3U : 2U));
  }
  // A report says nothing of the battery where the controller is starting up, or has LOAD off after a
  // fault or by a command: the warning is told all the same.
  for (const char *load : {"0", "4", "5"}) {
    freshServer();
    gSmsRefused = true;
    gCardRefusing = "Silas";
    chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
    gSmsRefused = false;
    gCardRefusing.clear();
    chargerReport(kDay0 + 120, 130, std::string("{\"ls\":") + load + ",\"lvd\":11.5,\"flt\":[0,0,0]}");
    CHECK_TEXT(newTexts(), "");
    CHECK_TEXT(chargerOwed(), "load_cut_near:te");
    passesAfter(300000);
    CHECK_TEXT(newTexts(), kNearText);
    CHECK_TEXT(chargerOwed(), "");
  }

  // The text of one fault is owed, and its email went out: the text of the next one names both, and its
  // email the new one alone. A report between the two that had read that the first is over takes it out
  // of the text.
  for (bool over : {false, true}) {
    freshServer();
    gSmsRefused = true;
    chargerAlarm(0, "charger_fault", ",\"flt\":[0,1,0]");
    CHECK_TEXT(chargerOwed(), "charger_fault:t");
    gSmsRefused = false;
    if (over) {
      chargerReport(kDay0 + 100, 130, "{\"ls\":1,\"flt\":[0,0,0]}");
    }
    chargerAlarm(200, "charger_fault", ",\"flt\":[16,0,0]");
    CHECK(gSms.size() == 1 && gEmails.size() == 2);
    CHECK_TEXT(gSms[0] + "\n", std::string("Silas: the solar charger reports: ") + (over ? "" : "short circuit on LOAD, ") + kPanelTooHigh);
    CHECK_TEXT(gEmails[1].message + "\n", std::string("Silas: the solar charger reports: ") + kPanelTooHigh);
    CHECK_TEXT(chargerOwed(), "");
  }
  // Both are owed, and a report dated between the two had read all the faults and found none: the older
  // one is over, and the newer one is told alone. In whatever order the three arrive.
  int arrival[3] = {0, 1, 2};
  do {
    freshServer();
    gSmsRefused = true;
    gCardRefusing = "Silas";
    for (int i = 0; i < 3; ++i) {
      const uint32_t arrives = 300 + 20 * (uint32_t)i;
      if (arrival[i] == 0) {
        chargerAlarm(0, "charger_fault", ",\"flt\":[0,1,0]", true, arrives);
      } else if (arrival[i] == 1) {
        chargerReport(kDay0 + 100, arrives, "{\"ls\":1,\"flt\":[0,0,0]}");
      } else {
        chargerAlarm(200, "charger_fault", ",\"flt\":[16,0,0]", true, arrives - 200);
      }
    }
    gSmsRefused = false;
    gCardRefusing.clear();
    CHECK(gSms.empty() && gEmails.empty());
    CHECK_TEXT(chargerOwed(), "charger_fault:te");
    passesAfter(300000);
    CHECK_TEXT(newTexts(), std::string("Silas: the solar charger reports: ") + kPanelTooHigh);
    CHECK_TEXT(chargerOwed(), "");
  } while (std::next_permutation(arrival, arrival + 3));

  // Two faults of one alarm are owed. By the next report one of them is over, and by the one after that it
  // is back, which is another alarm's: this one's text has the other fault alone.
  freshServer();
  gSmsRefused = true;
  gCardRefusing = "Silas";
  chargerAlarm(0, "charger_fault", ",\"flt\":[16,1,0]");
  chargerReport(kDay0 + 100, 100, "{\"ls\":1,\"flt\":[16,0,0]}");
  chargerReport(kDay0 + 200, 200, "{\"ls\":1,\"flt\":[16,1,0]}");
  gSmsRefused = false;
  gCardRefusing.clear();
  passesAfter(300000);
  CHECK_TEXT(newTexts(), std::string("Silas: the solar charger reports: ") + kPanelTooHigh);
  chargerAlarm(190, "charger_fault", ",\"flt\":[0,1,0]", true, 600);
  CHECK_TEXT(newTexts(), kChargerFault);

  // Two alarms, each of a fault, go out by one text, and then the report of between them comes: the first
  // fault was over by that, and is news when it is back. The other one is not.
  freshServer();
  gSmsRefused = true;
  gCardRefusing = "Silas";
  chargerAlarm(0, "charger_fault", ",\"flt\":[0,1,0]");
  chargerAlarm(200, "charger_fault", ",\"flt\":[16,0,0]");
  gSmsRefused = false;
  gCardRefusing.clear();
  passesAfter(300000);
  CHECK_TEXT(newTexts(), std::string("Silas: the solar charger reports: short circuit on LOAD, ") + kPanelTooHigh);
  chargerReport(kDay0 + 100, 700, "{\"ls\":1,\"flt\":[0,0,0]}");
  chargerAlarm(800, "charger_fault", ",\"flt\":[16,1,0]");
  CHECK_TEXT(newTexts(), kChargerFault);

  // The Notecard took a fault's email, and its answer was lost; an older fault, whose note is late, joins
  // it. The next email names both and has the newer one's time: by an id of its own, as the bridge would
  // take one with the first one's id for the same email, and drop it.
  freshServer();
  gCardReplies = {CARD_LOST, CARD_SILENT};
  chargerAlarm(200, "charger_fault", ",\"flt\":[16,0,0]");
  CHECK_TEXT(chargerOwed(), "charger_fault:e");
  chargerAlarm(100, "charger_fault", ",\"flt\":[0,1,0]", true, 160);
  CHECK_TEXT(chargerOwed(), "");
  CHECK(gSms.size() == 2 && gEmails.size() == 2);
  CHECK_TEXT(gSms[1] + "\n", kChargerFault);
  CHECK_TEXT(gEmails[0].id, "dev:860000000099999-charger_fault-dev:860000000000001-1796371400-10");
  CHECK_TEXT(gEmails[1].id, "dev:860000000099999-charger_fault-dev:860000000000001-1796371400-11");
  CHECK_TEXT(gEmails[1].message + "\n", std::string("Silas: the solar charger reports: short circuit on LOAD, ") + kPanelTooHigh);

  // The same fault again, by a newer alarm, while that email waits and no text went out either: the
  // email says what the first try said, and has its id, by which the bridge sends one of the two. With
  // another fault beside it, it is another email, by the newer alarm's time.
  for (bool other : {false, true}) {
    freshServer();
    gSmsRefused = true;
    gCardReplies = {CARD_LOST, CARD_SILENT};
    chargerAlarm(0, "charger_fault", ",\"flt\":[16,0,0]");
    CHECK_TEXT(chargerOwed(), "charger_fault:te");
    CHECK(gEmails.size() == 1);
    chargerAlarm(200, "charger_fault", other ? ",\"flt\":[16,1,0]" : ",\"flt\":[16,0,0]");
    CHECK_TEXT(chargerOwed(), "charger_fault:t");
    CHECK(gSms.empty() && gEmails.size() == 2);
    if (gEmails.size() == 2) {
      CHECK_TEXT(gEmails[0].id, "dev:860000000099999-charger_fault-dev:860000000000001-1796371200-10");
      CHECK_TEXT(gEmails[1].id, other ? "dev:860000000099999-charger_fault-dev:860000000000001-1796371400-11"
                                      : "dev:860000000099999-charger_fault-dev:860000000000001-1796371200-10");
      CHECK_TEXT(gEmails[1].message + "\n", std::string("Silas: the solar charger reports: ") + (other ? "short circuit on LOAD, " : "") + kPanelTooHigh);
    }
    // And once more after it went out: that is told, and an alarm of the same fault is no news.
    chargerAlarm(400, "charger_fault", other ? ",\"flt\":[16,1,0]" : ",\"flt\":[16,0,0]");
    CHECK(gEmails.size() == 2);
  }
  // So with an alarm of LOAD's that says the same again, and not with one that says something else.
  for (bool other : {false, true}) {
    freshServer();
    gSmsRefused = true;
    gCardReplies = {CARD_LOST, CARD_SILENT};
    chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
    CHECK_TEXT(chargerOwed(), "load_cut_near:te");
    CHECK(gEmails.size() == 1);
    chargerAlarm(200, other ? "load_cut" : "load_cut_near", ",\"lvd\":11.5");
    CHECK_TEXT(chargerOwed(), other ? "load_cut:t" : "load_cut_near:t");
    CHECK(gSms.empty() && gEmails.size() == 2);
    if (gEmails.size() == 2) {
      CHECK_TEXT(gEmails[0].id, "dev:860000000099999-load_cut_near-dev:860000000000001-1796371200-0");
      CHECK_TEXT(gEmails[1].id, other ? "dev:860000000099999-load_cut-dev:860000000000001-1796371400-0"
                                      : "dev:860000000099999-load_cut_near-dev:860000000000001-1796371200-0");
    }
  }

  // An email of two faults waits like that, and a daily report of after it has one of them over. Then an
  // alarm says that it is back, before the email's next try: the email names both again, and is another
  // one, by the report's time. (The review's eighteenth round: with the first one's id the bridge dropped
  // it where the Notecard had taken the first, and nobody heard that the fault came back, as they do where
  // the first email went out.) Not where the report has both on still, or there is none.
  for (int report = 0; report < 3; ++report) {  // none, one that has both on, one that has the panel's over
    freshServer();
    gSmsRefused = true;
    gCardReplies = {CARD_LOST, CARD_SILENT};
    chargerAlarm(0, "charger_fault", ",\"flt\":[16,1,0]");
    CHECK_TEXT(chargerOwed(), "charger_fault:te");
    if (report != 0) {
      chargerReport(kDay0 + 100, 100, report == 2 ? "{\"ls\":1,\"flt\":[0,1,0]}" : "{\"ls\":1,\"flt\":[16,1,0]}");
    }
    CHECK(gEmails.size() == 1);
    chargerAlarm(200, "charger_fault", ",\"flt\":[16,0,0]");
    CHECK_TEXT(chargerOwed(), "charger_fault:t");
    CHECK(gSms.empty() && gEmails.size() == 2);
    if (gEmails.size() == 2) {
      CHECK_TEXT(gEmails[0].id, "dev:860000000099999-charger_fault-dev:860000000000001-1796371200-11");
      CHECK_TEXT(gEmails[1].id, report == 2 ? "dev:860000000099999-charger_fault-dev:860000000000001-1796371300-11"
                                            : "dev:860000000099999-charger_fault-dev:860000000000001-1796371200-11");
      CHECK_TEXT(gEmails[1].message + "\n", std::string("Silas: the solar charger reports: short circuit on LOAD, ") + kPanelTooHigh);
    }
  }
  // The same where the report comes after the alarm that has the fault again, late, while the email still
  // waits: its next tries have the id of the email that it is by then, each of them the same one.
  for (bool late : {true, false}) {
    freshServer();
    gSmsRefused = true;
    gCardReplies = {CARD_LOST, CARD_SILENT, CARD_ERR, CARD_ERR};
    chargerAlarm(0, "charger_fault", ",\"flt\":[16,1,0]");
    chargerAlarm(200, "charger_fault", ",\"flt\":[16,0,0]");
    CHECK_TEXT(chargerOwed(), "charger_fault:te");
    CHECK(gEmails.size() == 1 && gCardReplies.empty());
    if (late) {
      chargerReport(kDay0 + 100, 260, "{\"ls\":1,\"flt\":[0,1,0]}");
    }
    gCardReplies = {CARD_LOST, CARD_SILENT};
    passesAfter(300000);
    passesAfter(300000);
    CHECK_TEXT(chargerOwed(), "charger_fault:t");
    CHECK(gSms.empty() && gEmails.size() == 3);
    if (gEmails.size() == 3) {
      const char *const id = late ? "dev:860000000099999-charger_fault-dev:860000000000001-1796371300-11"
                                  : "dev:860000000099999-charger_fault-dev:860000000000001-1796371200-11";
      CHECK_TEXT(gEmails[0].id, "dev:860000000099999-charger_fault-dev:860000000000001-1796371200-11");
      CHECK_TEXT(gEmails[1].id, id);
      CHECK_TEXT(gEmails[2].id, id);
      CHECK_TEXT(gEmails[2].message + "\n", std::string("Silas: the solar charger reports: short circuit on LOAD, ") + kPanelTooHigh);
    }
  }
  // And a warning: a report of after it has LOAD on without one, and then the client warns again. That
  // is another warning. Where the report has the warning still, it is the one of before.
  for (bool over : {true, false}) {
    freshServer();
    gSmsRefused = true;
    gCardReplies = {CARD_LOST, CARD_SILENT};
    chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
    CHECK_TEXT(chargerOwed(), "load_cut_near:te");
    chargerReport(kDay0 + 100, 100, over ? "{\"ls\":1,\"lvd\":11.5}" : "{\"ls\":1,\"cut\":1,\"lvd\":11.5}");
    CHECK(gEmails.size() == 1);
    chargerAlarm(200, "load_cut_near", ",\"lvd\":11.5");
    CHECK_TEXT(chargerOwed(), "load_cut_near:t");
    CHECK(gSms.empty() && gEmails.size() == 2);
    if (gEmails.size() == 2) {
      CHECK_TEXT(gEmails[0].id, "dev:860000000099999-load_cut_near-dev:860000000000001-1796371200-0");
      CHECK_TEXT(gEmails[1].id, over ? "dev:860000000099999-load_cut_near-dev:860000000000001-1796371300-0"
                                     : "dev:860000000099999-load_cut_near-dev:860000000000001-1796371200-0");
    }
  }

  // An alarm of LOAD's that is owed in one way only: the next one is told in both, and replaces it.
  for (bool byText : {true, false}) {
    freshServer();
    gSmsRefused = byText;
    gCardRefusing = byText ? "" : "Silas";
    chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
    CHECK_TEXT(chargerOwed(), byText ? "load_cut_near:t" : "load_cut_near:e");
    chargerAlarm(60, "load_cut", ",\"lvd\":11.5");
    CHECK_TEXT(chargerOwed(), byText ? "load_cut:t" : "load_cut:e");
    // One that is older than it, and late, is not told: what it says is over.
    gSmsRefused = false;
    gCardRefusing.clear();
    gSms.clear();
    gEmails.clear();
    chargerAlarm(30, "load_cut_near", ",\"lvd\":11.5", true, 60);
    CHECK(gSms.empty() && gEmails.empty());
    passesAfter(300000);
    CHECK(gSms.size() == (byText ? 1U : 0U) && gEmails.size() == (byText ? 0U : 1U));
    CHECK_TEXT(byText ? gSms[0] : gEmails[0].message, "Silas: the solar charger switched its LOAD output off (battery 11.7V, cut-off 11.5V).");
    CHECK_TEXT(chargerOwed(), "");
  }

  // A client that asks for no text has none owed.
  freshServer();
  gSmsRefused = true;
  gCardRefusing = "Silas";
  chargerAlarm(0, "load_cut", ",\"lvd\":11.5", false);
  CHECK(gSmsTries == 0 && gEmailTries.empty());
  CHECK_TEXT(chargerOwed(), "");
}

// Each fault is told once in twelve hours, whatever others are told meanwhile. A client that restarted
// names all that it finds: the text and the email have those of them that are news, and the page all.
static void testChargerFaultsEachByItself() {
  const std::string head = "Silas: the solar charger reports: ";
  freshServer();
  chargerAlarm(0, "charger_fault", ",\"flt\":[0,1,0]");
  CHECK_TEXT(newTexts(), kChargerFault);
  chargerAlarm(11 * 3600, "charger_fault", ",\"flt\":[16,1,0]");
  CHECK_TEXT(newTexts(), head + kPanelTooHigh);
  CHECK_TEXT(chargerJson(), "{\"at\":1796410800,\"flt\":\"short circuit on LOAD, panel voltage too high\",\"al\":1,\"fltp\":1}");
  chargerReport(kDay0 + 12 * 3600, 12 * 3600 + 30, "{\"ls\":1,\"flt\":[16,1,0]}");
  CHECK_TEXT(chargerJson(), "{\"at\":1796414400,\"ls\":1,\"flt\":\"short circuit on LOAD, panel voltage too high\",\"al\":1}");
  chargerAlarm(13 * 3600, "charger_fault", ",\"flt\":[16,1,0]");
  CHECK_TEXT(newTexts(), kChargerFault);
  chargerAlarm(22 * 3600, "charger_fault", ",\"flt\":[16,1,0]");
  CHECK_TEXT(newTexts(), "");
  CHECK(gSerial.find(kNotToldLine) != std::string::npos);
  chargerAlarm(23 * 3600 + 60, "charger_fault", ",\"flt\":[16,1,0]");
  CHECK_TEXT(newTexts(), head + kPanelTooHigh);
  chargerAlarm(48 * 3600, "charger_fault", ",\"flt\":[16,1,0]");
  CHECK_TEXT(newTexts(), head + "short circuit on LOAD, " + kPanelTooHigh);

  // The text of a fault went out and its email did not: the restarted client's note names it again,
  // with another one. The text has the other one alone, and the email that is still owed both.
  freshServer();
  gCardRefusing = "Silas";
  chargerAlarm(0, "charger_fault", ",\"flt\":[0,1,0]");
  CHECK_TEXT(chargerOwed(), "charger_fault:e");
  gCardRefusing.clear();
  chargerAlarm(200, "charger_fault", ",\"flt\":[16,1,0]");
  CHECK_TEXT(chargerOwed(), "");
  CHECK(gSms.size() == 2 && gEmails.size() == 1);
  CHECK_TEXT(gSms[1] + "\n", head + kPanelTooHigh);
  CHECK_TEXT(gEmails[0].message + "\n", head + "short circuit on LOAD, " + kPanelTooHigh);
}

// Within the twelve hours, what was told is news again where a newer note said otherwise in between,
// whether or not anybody was told of that. So one who gets emails alone, or texts, does not go without a
// warning because the first one reached the others.
static void testChargerAlarmsAreNewsAgain() {
  const char *const kLvd = ",\"lvd\":11.5", *const kShort = ",\"flt\":[0,1,0]";
  const std::string allIsWell = "{\"ls\":1,\"lvd\":11.5,\"flt\":[0,0,0]}";
  // A daily report between the two warnings, and between two alarms of a fault: one by which all is well,
  // one by which it is as before, one that could not read it, and one that has nothing of the charger.
  struct Case {
    const char *alert, *more;
    std::string text, chg;
    bool news;
  };
  const Case cases[] = {
      {"load_cut_near", kLvd, kNearText, allIsWell, true},
      {"load_cut_near", kLvd, kNearText, "{\"ls\":1,\"cut\":1,\"lvd\":11.5,\"flt\":[0,0,0]}", false},
      {"load_cut_near", kLvd, kNearText, "{\"lvd\":11.5,\"flt\":[0,0,0]}", false},
      {"load_cut_near", kLvd, kNearText, "{}", false},
      {"load_cut_near", kLvd, kNearText, "", false},
      {"charger_fault", kShort, kChargerFault, allIsWell, true},
      {"charger_fault", kShort, kChargerFault, "{\"ls\":1,\"flt\":[0,1,0]}", false},
      {"charger_fault", kShort, kChargerFault, "{\"ls\":1}", false},
      {"charger_fault", kShort, kChargerFault, "{}", false},
      {"charger_fault", kShort, kChargerFault, "", false},
  };
  for (const Case &c : cases) {
    freshServer();
    chargerAlarm(0, c.alert, c.more);
    CHECK_TEXT(newTexts(), c.text);
    chargerReport(kDay0 + 3600, 3630, c.chg);
    chargerAlarm(7200, c.alert, c.more);
    CHECK_TEXT(newTexts(), c.news ? c.text : "");
    chargerAlarm(10800, c.alert, c.more);
    CHECK_TEXT(newTexts(), "");
  }

  // The text of the first alarm goes out and its email is refused, or the other way round. What ends it
  // is refused in both ways, or comes by a report. The second alarm goes out in both.
  for (bool byText : {true, false}) {
    for (bool fault : {false, true}) {
      const char *const alert = fault ? "charger_fault" : "load_cut_near", *const more = fault ? kShort : kLvd;
      freshServer();
      gSmsRefused = !byText;
      gCardRefusing = byText ? "Silas" : "";
      chargerAlarm(0, alert, more);
      CHECK_TEXT(chargerOwed(), std::string(alert) + (byText ? ":e" : ":t"));
      gSmsRefused = true;
      gCardRefusing = "Silas";
      if (fault) {
        chargerReport(kDay0 + 3600, 3630, allIsWell);
      } else {
        chargerAlarm(3600, "load_cut_clear", kLvd);
        CHECK_TEXT(chargerOwed(), "load_cut_clear:te");
      }
      gSmsRefused = false;
      gCardRefusing.clear();
      gSms.clear();
      gEmails.clear();
      chargerAlarm(7200, alert, more);
      CHECK_TEXT(newTexts(), fault ? kChargerFault : kNearText);
      CHECK_TEXT(chargerOwed(), "");
      passesAfter(300000);
      CHECK_TEXT(newTexts(), "");
    }
  }
}

// A warning that says what the last text said is held back, and told after all once a note of between the
// two comes, late: a daily report or an alarm, also one that asks for no text.
static void testChargerWarningHeldBack() {
  const char *const kLvd = ",\"lvd\":11.5";
  const uint32_t HOUR = 3600;
  for (int way = 0; way < 3; ++way) {
    const bool byReport = way == 0;
    const auto comesLate = [&](uint32_t later) {
      if (byReport) {
        chargerReport(kDay0 + 3 * HOUR, 3 * HOUR + later, "{\"ls\":1,\"lvd\":11.5}");
      } else {
        chargerAlarm(3 * HOUR, "load_cut_clear", kLvd, way == 1, later);
      }
    };
    for (bool asked : {true, false}) {  // whether the second warning asks for a text and an email
      freshServer();
      chargerAlarm(0, "load_cut_near", kLvd);
      CHECK_TEXT(newTexts(), kNearText);
      chargerAlarm(6 * HOUR, "load_cut_near", ",\"lvd\":11.6", asked);
      CHECK_TEXT(newTexts(), "");
      CHECK((gSerial.find(kNotToldLine) != std::string::npos) == asked);
      gSmsRefused = true;
      comesLate(4 * HOUR);
      // As any other: what is not taken is tried again. The email's id has the warning's own time.
      CHECK_TEXT(chargerOwed(), asked ? "load_cut_near:t" : "");
      CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].id, asked ? "dev:860000000099999-load_cut_near-dev:860000000000001-1796392800-0" : "");
      CHECK_TEXT(chargerJson(), "{\"at\":1796392800,\"ls\":1,\"cut\":1,\"lvd\":11.6}");
      gSmsRefused = false;
      passesAfter(300000);
      std::string second = kNearText;
      second.replace(second.find("11.5V"), 5, "11.6V");
      CHECK_TEXT(newTexts(), asked ? second : "");
      // Once: the note a second time brings nothing.
      comesLate(4 * HOUR + 600);
      chargerAlarm(8 * HOUR, "load_cut_near", kLvd);
      CHECK_TEXT(newTexts(), asked ? "" : kNearText);
      CHECK(gLiveJ == 0 && gOpenFiles == 0);
    }
  }

  // The first warning's text and email go out at the second try. By a note of before that, and of after
  // the warning, it was over: the next warning is news.
  freshServer();
  gSmsRefused = true;
  gCardRefusing = "Silas";
  chargerAlarm(0, "load_cut_near", kLvd);
  gSmsRefused = false;
  gCardRefusing.clear();
  passesAfter(300000);
  CHECK_TEXT(newTexts(), kNearText);
  chargerAlarm(60, "load_cut_clear", kLvd, false, 600);
  chargerAlarm(1200, "load_cut_near", kLvd);
  CHECK_TEXT(newTexts(), kNearText);
}

// The same of a fault: the notes of two days come together, the report of the second last. By that the
// fault was over between its two alarms.
static void testChargerFaultHeldBack() {
  const uint32_t HOUR = 3600, comes = 40 * HOUR;
  const std::string none = "{\"ls\":1,\"flt\":[0,0,0]}", shortToo = "{\"ls\":1,\"flt\":[0,1,0]}";
  // An alarm, or a report, of `at` seconds after kDay0, that comes `later` seconds after `comes`.
  const auto alarm = [&](uint32_t at, uint32_t later, const char *alert, const char *more, bool se = true) {
    chargerAlarm(at, alert, more, se, comes + later - at);
  };
  const auto report = [&](uint32_t at, uint32_t later, const std::string &chg) { chargerReport(kDay0 + at, comes + later, chg); };
  for (bool asked : {true, false}) {  // whether the second alarm asks for a text and an email
    freshServer();
    alarm(0, 0, "charger_fault", ",\"flt\":[0,1,0]");
    report(HOUR, 20, shortToo);
    CHECK_TEXT(newTexts(), kChargerFault);
    alarm(30 * HOUR, 40, "charger_fault", ",\"flt\":[0,1,0]", asked);
    CHECK_TEXT(newTexts(), "");
    CHECK((gSerial.find(kNotToldLine) != std::string::npos) == asked);
    gSmsRefused = true;
    report(25 * HOUR, 60, none);
    // As any other: what is not taken is tried again. The email's id has the second alarm's time.
    CHECK_TEXT(chargerOwed(), asked ? "charger_fault:t" : "");
    CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].id, asked ? "dev:860000000099999-charger_fault-dev:860000000000001-1796479200-1" : "");
    gSmsRefused = false;
    passesAfter(300000);
    CHECK_TEXT(newTexts(), asked ? kChargerFault : "");
    // Once: the report a second time brings nothing, nor does a report of the hour after it.
    report(25 * HOUR, 500, none);
    report(26 * HOUR, 520, none);
    CHECK_TEXT(newTexts(), "");
    CHECK_TEXT(chargerJson(), "{\"at\":1796479200,\"ls\":1,\"flt\":\"short circuit on LOAD\",\"al\":1}");
    CHECK(gLiveJ == 0 && gOpenFiles == 0);
  }

  // Two alarms that are held back, each of another fault, from the client under two names and at two
  // voltages, in whichever order they come. A late report shows only one of the two faults to have been
  // over in between: its text has the site and the voltage of that fault's own alarm, also where that is
  // the older of the two. (The review's twenty-ninth round: one voltage and one site were kept for all
  // the held alarms of the faults, the newest one's.)
  const auto alarmAs = [&](uint32_t at, uint32_t later, const char *flt, const char *site, const char *volts) {
    std::string note = chargerNote(at, "charger_fault", flt);
    note.replace(note.find("\"s\":\"Silas\""), strlen("\"s\":\"Silas\""), std::string("\"s\":\"") + site + "\"");
    note.replace(note.find("\"bv\":11.68"), strlen("\"bv\":11.68"), std::string("\"bv\":") + volts);
    gNow = (double)kDay0 + comes + later;
    alarmNote(note.c_str(), gNow - 10.0);
  };
  for (bool newerFirst : {false, true}) {
    for (bool olderIsNews : {true, false}) {
      freshServer();
      alarm(0, 0, "charger_fault", ",\"flt\":[16,1,0]");
      CHECK_TEXT(newTexts(), "Silas: the solar charger reports: short circuit on LOAD, panel voltage too high (battery 11.7V).\n");
      for (bool newer : {newerFirst, !newerFirst}) {
        if (newer) {
          alarmAs(30 * HOUR, 40, ",\"flt\":[16,0,0]", "Silas north", "12.94");
        } else {
          alarmAs(27 * HOUR, 30, ",\"flt\":[0,1,0]", "Silas west", "12.31");
        }
      }
      CHECK_TEXT(newTexts(), "");
      const std::string older = "Silas west: the solar charger reports: short circuit on LOAD (battery 12.3V).\n";
      const std::string newer = "Silas north: the solar charger reports: panel voltage too high (battery 12.9V).\n";
      report(25 * HOUR, 60, olderIsNews ? "{\"ls\":1,\"flt\":[16,0,0]}" : shortToo);
      CHECK_TEXT(newTexts(), olderIsNews ? older : newer);
      report(26 * HOUR, 80, none);
      CHECK_TEXT(newTexts(), olderIsNews ? newer : older);
      CHECK_TEXT(chargerOwed(), "");
      CHECK(gLiveJ == 0 && gOpenFiles == 0);
    }
  }

  // An alarm that is news in one fault and not in the other, and one of LOAD's: the one report brings a
  // text of either kind.
  freshServer();
  alarm(0, 0, "charger_fault", ",\"flt\":[0,1,0]");
  alarm(60, 20, "load_cut_near", ",\"lvd\":11.5");
  CHECK_TEXT(newTexts(), std::string(kChargerFault) + kNearText);
  alarm(30 * HOUR, 40, "charger_fault", ",\"flt\":[16,1,0]");
  CHECK_TEXT(newTexts(), std::string("Silas: the solar charger reports: ") + kPanelTooHigh);
  alarm(31 * HOUR, 60, "load_cut_near", ",\"lvd\":11.5");
  CHECK_TEXT(newTexts(), "");
  report(25 * HOUR, 80, none);
  CHECK_TEXT(newTexts(), std::string(kNearText) + kChargerFault);
  CHECK_TEXT(chargerOwed(), "");
  // Neither is told in a try that is refused, and each is owed.
  freshServer();
  alarm(0, 0, "charger_fault", ",\"flt\":[0,1,0]");
  alarm(60, 20, "load_cut_near", ",\"lvd\":11.5");
  alarm(30 * HOUR, 40, "charger_fault", ",\"flt\":[0,1,0]");
  alarm(31 * HOUR, 60, "load_cut_near", ",\"lvd\":11.5");
  CHECK_TEXT(newTexts(), std::string(kChargerFault) + kNearText);
  gSmsRefused = true;
  gCardRefusing = "Silas";
  report(25 * HOUR, 80, none);
  CHECK_TEXT(chargerOwed(), "load_cut_near:te charger_fault:te");
  gSmsRefused = false;
  gCardRefusing.clear();
  passesAfter(300000);
  CHECK_TEXT(chargerOwed(), "");
  CHECK(gSms.size() == 2 && gEmails.size() == 2);
}

// The email's id begins with the server's own device UID, which its Notecard may not have given yet. The
// email waits for that, as the panel's do: the bridge drops a second one with the same id, and could not
// know one that was tried before by another. The text has no id, and does not wait.
static void testChargerEmailWaitsForServerUid() {
  const std::string waits =
      "Solar charger alarm of dev:860000000000001: email waits for this server's device UID, trying again in 5 minutes\n";
  const std::string id = "dev:860000000099999-load_cut_near-dev:860000000000001-1796371200-0";
  freshServer();
  gServerUid[0] = '\0';
  gHubDevice.clear();
  gVersionDevice.clear();
  gCardTrace.clear();
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
  CHECK(gSms.size() == 1 && gEmailTries.empty() && gUidLookups == 2);
  CHECK_TEXT(chargerOwed(), "load_cut_near:e");
  // The watchdog is kicked after the text, before each of the two requests and after the last.
  CHECK_TEXT(gCardTrace, "kick kick hub.get kick card.version kick ");
  CHECK(gSerial.find(waits) != std::string::npos && gSerial.find("not sent") == std::string::npos);
  // As after a refusal, not again for five minutes.
  passAfter(299999);
  CHECK(gUidLookups == 2);
  gSerial.clear();
  passAfter(1);
  CHECK(gUidLookups == 4 && gEmailTries.empty() && gSerial.find(waits) != std::string::npos);
  CHECK_TEXT(chargerOwed(), "load_cut_near:e");
  // The Notecard gives it now, takes the email, and its answers are lost: the next try has the same id.
  gHubDevice = kServerUid;
  gCardReplies = {CARD_OK, CARD_LOST, CARD_SILENT};
  gCardTrace.clear();
  passAfter(300000);
  CHECK_TEXT(gCardTrace, "kick hub.get kick kick note.add kick note.add kick ");
  CHECK(strcmp(gServerUid, kServerUid) == 0 && gUidLookups == 5 && gEmails.size() == 1);
  CHECK_TEXT(chargerOwed(), "load_cut_near:e");
  passAfter(300000);
  CHECK_TEXT(chargerOwed(), "");
  CHECK(gUidLookups == 5 && gEmails.size() == 2 && gEmails[0].id == id && gEmails[1].id == id);
  CHECK(gSms.size() == 1 && gLiveJ == 0);

  // Without the clock nothing is asked for. An alarm without a time of its own, as of a client whose
  // clock is not set either, then has the time of its first try in the id, and keeps that one: the
  // Notecard's answers to the first are lost here.
  for (bool dated : {true, false}) {
    freshServer();
    gServerUid[0] = '\0';
    gNow = 0.0;
    alarmNote(chargerNote(dated ? 0 : 0U - kDay0, "load_cut_near", ",\"lvd\":11.5").c_str(), 0.0);
    CHECK_TEXT(chargerOwed(), "load_cut_near:te");
    CHECK(gUidLookups == 0);
    gNow = (double)kDay0 + 400.0;
    gCardReplies = {CARD_OK, CARD_LOST, CARD_SILENT};
    passesAfter(300000);
    CHECK_TEXT(chargerOwed(), "load_cut_near:e");
    CHECK(gUidLookups == 1 && gEmails.size() == 1);
    passAfter(300000);
    CHECK_TEXT(chargerOwed(), "");
    const std::string its = dated ? id : "dev:860000000099999-load_cut_near-dev:860000000000001-1796371900-0";
    CHECK(gUidLookups == 1 && gEmails.size() == 2);
    for (const Email &email : gEmails) {
      CHECK_TEXT(email.id, its);
    }
  }
}

// When a pass tries what is owed, and in which order.
static void testChargerAlarmPasses() {
  // Not while the server is paused, without its Notecard, or without its clock.
  for (int way = 0; way < 3; ++way) {
    freshServer();
    gSmsRefused = true;
    chargerAlarm(0, "load_cut", ",\"lvd\":11.5");
    gSmsRefused = false;
    const double was = gNow;
    gPaused = way == 0;
    gNotecardAvailable = way != 1;
    gMillis += 300000;
    if (way == 2) gNow = 0.0;
    loopPanels();
    CHECK(gSmsTries == 1);
    CHECK_TEXT(chargerOwed(), "load_cut:t");
    gPaused = false;
    gNotecardAvailable = true;
    gNow = was + 300.0;
    loopPanels();
    CHECK_TEXT(newTexts(), "Silas: the solar charger switched its LOAD output off (battery 11.7V, cut-off 11.5V).\n");
  }

  // An alarm that comes while the clock is not set goes out once it is: with its own time in the
  // email's id, or, of a client whose clock was not set either, with the time of this try.
  for (bool dated : {true, false}) {
    freshServer();
    gNow = 0.0;
    alarmNote(chargerNote(dated ? 0 : 0U - kDay0, "load_cut", ",\"lvd\":11.5").c_str(), 0.0);
    CHECK(gSmsTries == 0 && gEmailTries.empty());
    CHECK_TEXT(chargerOwed(), "load_cut:te");
    gMillis += 300000;
    loopPanels();
    CHECK(gSmsTries == 0 && gEmailTries.empty());
    gNow = (double)kDay0 + 400.0;
    passesAfter(0);
    CHECK(gEmails.size() == 1);
    CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].id,
               std::string("dev:860000000099999-load_cut-dev:860000000000001-") + (dated ? "1796371200-0" : "1796371600-0"));
    CHECK_TEXT(newTexts(), "Silas: the solar charger switched its LOAD output off (battery 11.7V, cut-off 11.5V).\n");
    CHECK_TEXT(chargerOwed(), "");
  }

  // Each goes by its own last try: here the emails of the first client's warning, of its fault ten
  // seconds later, and of the second client's warning ten seconds after that. Each names the site that
  // its client's note gave: the first client's, of which the server knows no site by itself, and the
  // second one's, which the server knows by another name.
  const auto farmAlarm = [](uint32_t at, const char *alert) {
    gNow = (double)kDay0 + at + 30.0;
    alarmNote((std::string("{\"c\":\"") + kSecondClient + "\",\"s\":\"Farm\",\"y\":\"solar\",\"t\":" + std::to_string(kDay0 + at) +
               ",\"alert\":\"" + alert + "\",\"lvd\":12.1,\"bv\":12.21,\"se\":true}").c_str(), gNow - 10.0);
  };
  static const char *const kOwed[] = {"Silas: battery 11.7V", "Silas: the solar charger reports", "Farm: battery 12.2V"};
  const auto tried = [](int which) {  // nothing was, or this one, in the email's two tries
    const bool so = which < 0 ? gEmailTries.empty()
                              : gEmailTries.size() == 2 && gEmailTries[0].rfind(kOwed[which], 0) == 0 && gEmailTries[1] == gEmailTries[0];
    gEmailTries.clear();
    return so;
  };
  for (uint32_t start : {1000u, 0xFFFFFFFFu - 400000u}) {  // also where millis() starts over in between
    freshServer();
    siteKnown(kSecondClient, "North farm");
    gMillis = start;
    gCardRefusing = "battery";
    chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
    gMillis += 10000;
    chargerAlarm(10, "charger_fault", ",\"flt\":[0,1,0]");
    gMillis += 10000;
    farmAlarm(20, "load_cut_near");
    CHECK(chargerOwed() == "load_cut_near:e charger_fault:e" && chargerOwed(kSecondClient) == "load_cut_near:e");
    CHECK(gSms.size() == 3 && gEmails.empty());
    gEmailTries.clear();
    passAfter(279999);
    CHECK(tried(-1));
    for (int round = 0; round < 3; ++round) {
      passAfter(round == 0 ? 1 : 280000);
      CHECK(tried(0));
      passAfter(9999);
      CHECK(tried(-1));
      passAfter(1);
      CHECK(tried(1));
      passAfter(9999);
      CHECK(tried(-1));
      passAfter(1);
      CHECK(tried(2));
      passAfter(0);
      CHECK(tried(-1));
    }
    // All of them due at once, as after a time without the Notecard: one in a pass, the one that has
    // waited the longest first.
    passAfter(600000);
    CHECK(tried(0));
    passAfter(1000);
    CHECK(tried(1));
    passAfter(1000);
    CHECK(tried(2));
    passAfter(1000);
    CHECK(tried(-1));
    // Taken now: each once more, and then none.
    gCardRefusing.clear();
    gEmails.clear();
    passesAfter(300000);
    CHECK(gEmails.size() == 3 && chargerOwed().empty() && chargerOwed(kSecondClient).empty());
    for (size_t i = 0; i < gEmails.size(); ++i) {
      CHECK(gEmails[i].message.rfind(kOwed[i], 0) == 0);
    }
  }

  // Alarms of another client that keep failing, each less than five minutes after the last: the warning
  // that is owed has its turn all the same.
  freshServer();
  gCardRefusing = "battery";
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
  gCardRefusing = "Farm";
  static const char *const kOthers[] = {"load_cut_near", "load_cut", "load_on"};
  for (uint32_t i = 0; i < 3; ++i) {
    gMillis += 90000;
    farmAlarm(90 * (i + 1), kOthers[i]);
    CHECK(chargerOwed(kSecondClient) == std::string(kOthers[i]) + ":e" && gEmails.empty());
  }
  CHECK_TEXT(chargerOwed(), "load_cut_near:e");
  passAfter(29999);
  CHECK(gEmails.empty());
  passAfter(1);
  CHECK(gEmails.size() == 1 && chargerOwed().empty());
  CHECK_TEXT(gEmails.empty() ? "" : gEmails[0].message + "\n", kNearText);

  // No client at all.
  freshServer();
  passAfter(300000);
  CHECK(gSmsTries == 0 && gEmailTries.empty());
}

// A text and an email of a client's charger name the site that their own note gave, as the texts of
// the client's other system alarms do, and at every try. The first try has the note, and the later
// ones what the server kept of it with each text and each email that is still to go out, and with an
// alarm that it holds back: a newer note of another kind, of the client under another name, changes
// none of them. By itself the server knows a site only of a client whose settings it holds or that
// has a sensor: a client with neither, as one without monitors that was set up elsewhere, would be
// named by its device UID at a later try, and one that the server knows by another name by that name.
static void testChargerAlarmNamesItsNotesSite() {
  const char *const kLvd = ",\"lvd\":11.5";
  const char *const kNearTail = kNearText + strlen("Silas");
  const char *const kFaultTail = kChargerFault + strlen("Silas");
  static const char *const kCutTail = ": the solar charger switched its LOAD output off (battery 11.7V, cut-off 11.5V).";
  // A note as chargerNote() writes it, of another site, or of none: no "s" at all for nullptr.
  const auto noteOf = [](uint32_t at, const char *alert, const char *more, const char *site) {
    std::string note = chargerNote(at, alert, more);
    const std::string was = "\"s\":\"Silas\",";
    note.replace(note.find(was), was.size(), site == nullptr ? std::string() : std::string("\"s\":\"") + site + "\",");
    return note;
  };
  const auto comes = [](uint32_t at, const std::string &note) {
    gNow = (double)kDay0 + at + 30.0;
    alarmNote(note.c_str(), gNow - 10.0);
  };
  for (const char *known : {"", "Silas", "Yard"}) {  // the site that the server knows the client by, by itself
    // The first try fails: the Notecard takes neither the text nor the email, or the server's clock
    // is not set.
    for (bool refused : {true, false}) {
      freshServer();
      if (known[0] != '\0') {
        siteKnown(kSilas, known);
      }
      if (refused) {
        gSmsRefused = true;
        gCardRefusing = "battery";
        chargerAlarm(0, "load_cut_near", kLvd);
        // What was refused named the note's site, as what goes out later does.
        CHECK(gSmsTries == 1 && gEmailTries.size() == 2 && gEmailTries[0] + "\n" == kNearText && gEmailTries[1] == gEmailTries[0]);
        gSmsRefused = false;
        gCardRefusing.clear();
      } else {
        gNow = 0.0;
        alarmNote(chargerNote(0, "load_cut_near", kLvd).c_str(), 0.0);
        CHECK(gSmsTries == 0 && gEmailTries.empty());
        gNow = (double)kDay0 + 400.0;
      }
      CHECK(gSms.empty() && gEmails.empty());
      CHECK_TEXT(chargerOwed(), "load_cut_near:te");
      passesAfter(300000);
      CHECK_TEXT(newTexts(), kNearText);
      CHECK_TEXT(chargerOwed(), "");
    }

    // A note that gives no site, without the member or with an empty one: the site that the server
    // knows by itself, at the first try as at a later one, and the client's device UID where it
    // knows none.
    const std::string named = std::string(known[0] != '\0' ? known : kSilas) + kNearTail;
    for (const char *none : {(const char *)nullptr, ""}) {
      for (bool atOnce : {true, false}) {
        freshServer();
        if (known[0] != '\0') {
          siteKnown(kSilas, known);
        }
        gSmsRefused = !atOnce;
        gCardRefusing = atOnce ? "" : "battery";
        comes(0, noteOf(0, "load_cut_near", kLvd, none));
        CHECK(atOnce || (gEmailTries.size() == 2 && gEmailTries[0] + "\n" == named));
        gSmsRefused = false;
        gCardRefusing.clear();
        if (!atOnce) {
          CHECK(gSms.empty() && gEmails.empty());
          passesAfter(300000);
        }
        CHECK_TEXT(newTexts(), named);
        CHECK_TEXT(chargerOwed(), "");
      }
    }
  }

  // What is still to go out keeps the site of its own note. Here LOAD's email is owed when a fault's
  // note comes, after the client got another name: the email of LOAD names the site that its note
  // gave, and the fault's text and email the new one.
  freshServer();
  siteKnown(kSilas, "Yard");
  gCardRefusing = "battery";  // every email
  chargerAlarm(0, "load_cut_near", kLvd);
  comes(100, noteOf(100, "charger_fault", ",\"flt\":[0,1,0]", "Silas west"));
  CHECK_TEXT(chargerOwed(), "load_cut_near:e charger_fault:e");
  CHECK(gSms.size() == 2 && gEmails.empty());
  if (gSms.size() == 2) {
    CHECK_TEXT(gSms[0] + "\n", kNearText);
    CHECK_TEXT(gSms[1] + "\n", std::string("Silas west") + kFaultTail);
  }
  gCardRefusing.clear();
  passesAfter(300000);
  CHECK(gEmails.size() == 2);
  if (gEmails.size() == 2) {
    CHECK_TEXT(gEmails[0].message + "\n", kNearText);
    CHECK_TEXT(gEmails[1].message + "\n", std::string("Silas west") + kFaultTail);
  }
  CHECK_TEXT(chargerOwed(), "");

  // A newer note of the same kind takes the place of what is owed, with its own site: a shorter one
  // as any other, and where it gives none, the site that the server knows by itself, not the one of
  // the note before. The other kind's email keeps its own through all of it.
  freshServer();
  siteKnown(kSilas, "Yard");
  gCardRefusing = "battery";
  comes(0, noteOf(0, "load_cut_near", kLvd, "Silas west"));
  comes(100, noteOf(100, "charger_fault", ",\"flt\":[0,1,0]", "Silas north"));
  comes(200, noteOf(200, "load_cut", kLvd, "Pit"));
  CHECK_TEXT(chargerOwed(), "load_cut:e charger_fault:e");
  CHECK(gSms.size() == 3 && gEmails.empty());
  if (gSms.size() == 3) {
    CHECK_TEXT(gSms[0] + "\n", std::string("Silas west") + kNearTail);
    CHECK_TEXT(gSms[1] + "\n", std::string("Silas north") + kFaultTail);
    CHECK_TEXT(gSms[2], std::string("Pit") + kCutTail);
  }
  // The emails that were tried and refused, each once however many addresses it has.
  const auto triedEmails = []() {
    std::string all;
    for (size_t i = 0; i < gEmailTries.size(); ++i) {
      if (i == 0 || gEmailTries[i] != gEmailTries[i - 1]) {
        all += gEmailTries[i] + "\n";
      }
    }
    gEmailTries.clear();
    return all;
  };
  triedEmails();
  passesAfter(300000);
  CHECK_TEXT(triedEmails(), std::string("Pit") + kCutTail + "\n" + "Silas north" + kFaultTail);
  comes(4000, noteOf(4000, "load_on", "", nullptr));
  CHECK_TEXT(chargerOwed(), "load_on:e charger_fault:e");
  CHECK(gSms.size() == 4 && gSms[3] == "Yard: the solar charger's LOAD output is on again (battery 11.7V).");
  gCardRefusing.clear();
  passesAfter(300000);
  CHECK(gEmails.size() == 2);
  if (gEmails.size() == 2) {
    CHECK_TEXT(gEmails[0].message + "\n", std::string("Silas north") + kFaultTail);
    CHECK_TEXT(gEmails[1].message, "Yard: the solar charger's LOAD output is on again (battery 11.7V).");
  }
  CHECK_TEXT(chargerOwed(), "");
  // Another client's alarms name that client's own site.
  gSms.clear();
  gEmails.clear();
  gSmsRefused = true;
  std::string other = noteOf(5000, "load_cut", kLvd, "Farm");
  other.replace(other.find(kSilas), strlen(kSilas), kSecondClient);
  comes(5000, other);
  gMillis += 10000;  // the one that has waited longer is tried first
  comes(9000, noteOf(9000, "load_cut_near", kLvd, "Silas south"));
  gSmsRefused = false;
  passesAfter(300000);
  CHECK(gSms.size() == 2 && gEmails.size() == 2);
  if (gSms.size() == 2) {
    CHECK_TEXT(gSms[0], std::string("Farm") + kCutTail);
    CHECK_TEXT(gSms[1] + "\n", std::string("Silas south") + kNearTail);
  }

  // The site that the server knows by itself is that of the client that the alarm is of, whichever
  // place that client has in the server's table.
  freshServer();
  siteKnown(kSilas, "Yard");
  siteKnown(kSecondClient, "North farm");
  chargerAlarm(0, "load_cut_near", kLvd);
  CHECK_TEXT(newTexts(), kNearText);
  std::string unnamed = noteOf(100, "load_cut", kLvd, nullptr);
  unnamed.replace(unnamed.find(kSilas), strlen(kSilas), kSecondClient);
  gSmsRefused = true;
  gCardRefusing = "battery";
  gEmailTries.clear();
  comes(100, unnamed);
  CHECK(findClientMetadata(kSecondClient) == &gClientMetadata[1]);
  CHECK(gEmailTries.size() == 2 && gEmailTries[0] == std::string("North farm") + kCutTail);
  gSmsRefused = false;
  gCardRefusing.clear();
  passesAfter(300000);
  CHECK_TEXT(newTexts(), std::string("North farm") + kCutTail + "\n");

  // A warning that was held back, as told lately, and that a late daily report shows to be news: the
  // site is the one that the warning's own note gave, which is neither that of the first warning nor
  // the one that this report gives. Where its note gave none, it is the one that the server knows.
  for (const char *held : {"Silas north", (const char *)nullptr}) {
    freshServer();
    siteKnown(kSilas, "Yard");
    chargerAlarm(0, "load_cut_near", kLvd);
    CHECK_TEXT(newTexts(), kNearText);
    comes(6 * 3600, noteOf(6 * 3600, "load_cut_near", ",\"lvd\":11.6", held));
    CHECK_TEXT(newTexts(), "");
    const std::string text = std::string(held != nullptr ? held : "Yard") +
                             ": battery 11.7V; at 11.6V the solar charger switches its LOAD output off, and this "
                             "TankAlarm with it if LOAD feeds it.";
    gSmsRefused = true;
    gNow = (double)kDay0 + 7.0 * 3600.0 + 10.0;
    dailyHandled((std::string("{\"c\":\"") + kSilas + "\",\"s\":\"Silas east\",\"t\":" + std::to_string(kDay0 + 3 * 3600) +
                  ",\"p\":0,\"v\":12.9,\"vs\":\"mppt\",\"solar\":{\"bv\":12.9,\"av\":0.3,\"chg\":{\"ls\":1,\"lvd\":11.5}},\"sensors\":[],\"m\":false}")
                     .c_str(),
                 gNow - 10.0);
    // The email goes out with the report, and the text, which was refused, five minutes later.
    CHECK_TEXT(chargerOwed(), "load_cut_near:t");
    CHECK(gSms.empty() && gEmails.size() == 1 && gEmails[0].message == text);
    gSmsRefused = false;
    passesAfter(300000);
    CHECK(gSms.size() == 1 && gSms[0] == text);
    CHECK(gEmails.size() == 1);
  }

  // A site of 31 characters, the most that a client's settings hold, is named whole at every try. A
  // longer one, which no client of ours gives, is named by its first 31 at every try, the first too.
  for (size_t length : {(size_t)31, (size_t)32, (size_t)47}) {
    std::string site;
    for (size_t i = 0; i < length; ++i) {
      site += (char)('a' + i % 26);
    }
    const std::string text = site.substr(0, 31) + kCutTail;
    freshServer();
    gCardRefusing = "battery";
    comes(0, noteOf(0, "load_cut", kLvd, site.c_str()));
    CHECK(gSms.size() == 1 && gSms[0] == text);
    CHECK(gEmailTries.size() == 2 && gEmailTries[0] == text);
    CHECK(strlen(findClientMetadata(kSilas)->solarCharger.owed[charger::OF_LOAD][charger::BY_EMAIL].site) == 31);
    gCardRefusing.clear();
    passesAfter(300000);
    CHECK(gEmails.size() == 1 && gEmails[0].message == text);
  }
  // A client's record that takes the place of another's has nothing of that one's sites.
  freshServer();
  chargerAlarm(0, "load_cut_near", kLvd);
  chargerAlarm(3600, "load_cut_near", kLvd);
  CHECK_TEXT(findClientMetadata(kSilas)->solarCharger.owed[charger::OF_LOAD][charger::BY_TEXT].site, "Silas");
  CHECK_TEXT(findClientMetadata(kSilas)->solarCharger.owed[charger::OF_LOAD][charger::BY_EMAIL].site, "Silas");
  CHECK_TEXT(findClientMetadata(kSilas)->solarCharger.heldSite, "Silas");
  chargerAlarm(7200, "charger_fault", ",\"flt\":[0,1,0]");
  chargerAlarm(10800, "charger_fault", ",\"flt\":[0,1,0]");
  const charger::HeldNote &ofFault = findClientMetadata(kSilas)->solarCharger.faultHeld[0];
  CHECK(ofFault.at == kDay0 + 10800 && fabsf(ofFault.batteryVolts - 11.68f) < 0.001f && strcmp(ofFault.site, "Silas") == 0);
  gClientMetadataCount = 0;
  ClientMetadata *next = findOrCreateClientMetadata(kSecondClient);
  CHECK(next == &gClientMetadata[0] && next->solarCharger.heldSite[0] == '\0');
  for (const charger::HeldNote &note : next->solarCharger.faultHeld) {
    CHECK(note.at == 0 && note.batteryVolts == 0.0f && note.site[0] == '\0');
  }
  for (const auto &kind : next->solarCharger.owed) {
    for (const charger::Owed &owed : kind) {
      CHECK(owed.site[0] == '\0');
    }
  }
  CHECK(gLiveJ == 0 && gOpenFiles == 0);
}

// The sketch's own sendSmsAlert(): whether a text that not everybody got is worth another try
// ("failed"), as sendEmailAlert() says it of an email; and an alarm of the charger's through it.
static void testTextFailed() {
  static const char *const kTwoNumbers =
      "{\"contacts\":[{\"id\":\"c1\",\"phone\":\"+15550000001\"},{\"id\":\"c2\",\"phone\":\"+15550000002\"}],"
      "\"smsAlertRecipients\":[\"c1\",\"c2\"]}";
  freshServer();
  gSmsSketch = true;
  setContacts(kTwoNumbers);
  bool failed = true;
  CHECK(sendSmsAlert("Message", nullptr, "smsAlertRecipients", &failed) == 2 && !failed);
  CHECK(gSmsTo == (std::vector<std::string>{"+15550000001", "+15550000002"}));
  CHECK(sendSmsAlert("Message") == 2);
  // Not taken by the Notecard, at two tries each: for one of the two numbers, and for both.
  for (const char *refused : {"+15550000001", "+15550000002"}) {
    gCardRefusing = refused;
    failed = false;
    CHECK(sendSmsAlert("Message", nullptr, "smsAlertRecipients", &failed) == 1 && failed);
    CHECK(gSmsTo.back() != refused);
  }
  gCardRefusing.clear();
  gCardReplies = {CARD_ERR, CARD_SILENT, CARD_SILENT, CARD_ERR};
  failed = false;
  CHECK(sendSmsAlert("Message", nullptr, "smsAlertRecipients", &failed) == 0 && failed);
  gCardReplies = {CARD_ERR, CARD_ERR, CARD_ERR, CARD_ERR};
  CHECK(sendSmsAlert("Message") == 0);  // nobody asks
  CHECK(gCardReplies.empty());
  // No answer for the first number: the second is asked all the same. (Only a text that keeps its
  // numbers for a later try ends there: testChargerTextWithoutAnAnswer().)
  for (const CardReply first : {CARD_SILENT, CARD_NULL}) {
    for (const CardReply second : {CARD_SILENT, CARD_NULL, CARD_ERR}) {
      gCardReplies = {first, second, CARD_OK};
      gSmsTo.clear();
      failed = false;
      CHECK(sendSmsAlert("Message", nullptr, "smsAlertRecipients", &failed) == 1 && failed);
      CHECK(gCardReplies.empty() && gSmsTo == (std::vector<std::string>{"+15550000002"}));
    }
  }
  // Nothing to say, and nobody to say it to: not worth another try.
  static const char *const kNobody[] = {"", "{}", "{\"contacts\":[{\"id\":\"c1\",\"phone\":\"+15550000001\"}],\"smsAlertRecipients\":[\"c9\"]}",
                                        "{\"contacts\":[{\"id\":\"c1\",\"phone\":\"\"}],\"smsAlertRecipients\":[\"c1\"]}",
                                        "{\"contacts\":[{\"id\":\"c1\",\"phone\":\"+15550000001\"}],\"smsAlertRecipients\":[\"c1\"],"
                                        "\"smsOptOut\":[\"+15550000001\"]}"};
  // Nor is a number that makes the note too large for its buffer, alone or beside one that gets it.
  const std::string tooLong = "{\"contacts\":[{\"id\":\"c1\",\"phone\":\"+" + std::string(500, '1') +
                              "\"},{\"id\":\"c2\",\"phone\":\"+15550000002\"}],\"smsAlertRecipients\":[\"c1\"";
  for (const uint8_t others : {(uint8_t)0, (uint8_t)1}) {
    setContacts((tooLong + (others == 1 ? ",\"c2\"]}" : "]}")).c_str());
    gCardRequests = 0;
    gSerial.clear();
    failed = true;
    CHECK(sendSmsAlert("Message", nullptr, "smsAlertRecipients", &failed) == others && !failed && gCardRequests == others);
    CHECK(gSerial.find("SMS payload exceeds buffer") != std::string::npos);
  }
  gCardRequests = 0;
  for (const char *message : {(const char *)nullptr, ""}) {
    failed = true;
    CHECK(sendSmsAlert(message, nullptr, "smsAlertRecipients", &failed) == 0 && !failed);
  }
  for (const char *contacts : kNobody) {
    setContacts(contacts);
    failed = true;
    CHECK(sendSmsAlert("Message", nullptr, "smsAlertRecipients", &failed) == 0 && !failed);
  }
  CHECK(gCardRequests == 0);
  // Contacts that were not read, or do not parse: who gets the text is not known. A number of the
  // server's own settings gets it then, and once the contacts are read, so do theirs.
  for (const char *own : {"", "+15550000003"}) {
    strcpy(gConfig.smsPrimary, own);
    const uint8_t atOnce = own[0] != '\0' ? 1 : 0;
    for (int way = 0; way < 4; ++way) {
      setContacts(kTwoNumbers);
      if (way == 0) gOpensToFail = 1;
      if (way == 1) gReadsToFail = 1, gReadFailAfter = 5;
      if (way == 2) gMallocsToFail = 1;
      if (way == 3) setContacts("{\"contacts\":[{\"id\":\"c1\",");
      charger::Texted texted = {};
      gSmsTo.clear();
      gCardRequests = 0;
      failed = false;
      CHECK(sendSmsAlert("Message", nullptr, "smsAlertRecipients", &failed, &texted) == atOnce && failed);
      CHECK(gCardRequests == atOnce && gOpenFiles == 0);
      noFaults();
      if (way == 3) {  // the same at every try, until they are saved again
        failed = false;
        CHECK(sendSmsAlert("Message", nullptr, "smsAlertRecipients", &failed, &texted) == 0 && failed);
        CHECK(gCardRequests == atOnce);
        setContacts(kTwoNumbers);
      }
      CHECK(sendSmsAlert("Message", nullptr, "smsAlertRecipients", &failed, &texted) == 2 && !failed);
      std::vector<std::string> everybody = {"+15550000001", "+15550000002"};
      if (atOnce != 0) everybody.insert(everybody.begin(), own);
      CHECK(gSmsTo == everybody && texted.count == everybody.size() && gLiveJ == 0);
    }
  }
  // No memory for a part of the note: the Notecard is not asked with what there is of it, and the second
  // try is a whole one; without memory for that one either the text counts as not sent.
  setContacts("{\"contacts\":[{\"id\":\"c1\",\"phone\":\"+15550000001\"}],\"smsAlertRecipients\":[\"c1\"]}");
  for (int *toFail : {&gNewRequestsToFail, &gFileAddsToFail, &gSyncAddsToFail, &gBodyAddsToFail}) {
    for (int times : {1, 2}) {
      *toFail = times;
      gCardRequests = 0;
      gNotesMisfiled = 0;
      gSms.clear();
      failed = times == 1;
      CHECK(sendSmsAlert("Message", nullptr, "smsAlertRecipients", &failed) == (times == 1 ? 1 : 0) && failed == (times == 2));
      CHECK(*toFail == 0 && gCardRequests == (times == 1 ? 1 : 0) && gNotesMisfiled == 0 && gLiveJ == 0);
      CHECK(gSms.size() == (times == 1 ? 1U : 0U));
      *toFail = 0;
    }
  }
  // ... nor where the memory runs out before: at each allocation in turn, the text goes out whole or not
  // at all, and what did not go out is told as a failure.
  gConfig.smsPrimary[0] = '\0';
  int whole = 0, none = 0;
  for (long left = 0; left < 100; ++left) {
    gSms.clear();
    gSmsTo.clear();
    heapLeft(left);
    failed = false;
    const uint8_t queued = sendSmsAlert("Message of the alarm", nullptr, "smsAlertRecipients", &failed);
    heapLeft(-1);
    if (queued == 1) {
      ++whole;
      CHECK(!failed && gSms.size() == 1 && gSms[0] == "Message of the alarm" && gSmsTo[0] == "+15550000001");
    } else {
      ++none;
      CHECK(failed && gSms.empty() && whole == 0);
    }
  }
  CHECK(whole > 20 && none > 3 && gLiveJ == 0);

  // The charger's alarm: contacts that cannot be read owe both, and those of a contact without an
  // address the text alone; nobody at all is owed nothing.
  freshServer();
  gSmsSketch = true;
  setContacts("{\"contacts\":[{\"id\":\"c1\",");
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
  CHECK_TEXT(chargerOwed(), "load_cut_near:te");
  setContacts(kTwoNumbers);
  gCardReplies = {CARD_ERR, CARD_ERR, CARD_ERR, CARD_ERR};
  passesAfter(300000);
  CHECK_TEXT(chargerOwed(), "load_cut_near:t");
  passesAfter(300000);
  CHECK_TEXT(chargerOwed(), "");
  CHECK(gSms.size() == 2 && gEmails.empty() && gSms[0].rfind("Silas: battery 11.7V; at 11.5V", 0) == 0);
  setContacts("");
  chargerAlarm(1000, "load_cut", ",\"lvd\":11.5");
  CHECK_TEXT(chargerOwed(), "");
  CHECK(gSms.size() == 2 && gEmails.empty() && gLiveJ == 0 && gOpenFiles == 0);
}

// While the text is refused for one number, the contacts change from one try to the next. It goes to as many
// numbers as are kept of those that have it, and to nobody after that, who would get it again at every try.
static void testChargerTextWhileTheContactsChange() {
  const auto numberOf = [](unsigned n) { return "+1555000" + std::to_string(1000 + n); };
  const auto contacts = [&numberOf](unsigned from, unsigned count, bool refused) {
    std::string json = "{\"contacts\":[{\"id\":\"r\",\"phone\":\"+15559999999\"}", ids = refused ? ",\"r\"" : "";
    for (unsigned n = from; n < from + count; ++n) {
      json += ",{\"id\":\"" + std::to_string(n) + "\",\"phone\":\"" + numberOf(n) + "\"}";
      ids += ",\"" + std::to_string(n) + "\"";
    }
    setContacts((json + "],\"smsAlertRecipients\":[" + ids.substr(1) + "]}").c_str());
  };
  for (unsigned each : {1U, 4U, 5U, 9U}) {
    freshServer();
    gSmsSketch = true;
    gCardRefusing = "+15559999999";
    std::vector<std::string> has;
    unsigned first = 0;
    const auto next = [&]() {
      contacts(first, each, true);
      for (unsigned n = first; n < first + each && has.size() < 12; ++n) {
        has.push_back(numberOf(n));
      }
      first += each;
    };
    next();
    chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
    CHECK(gSmsTo == has);
    while (has.size() < 12) {
      CHECK_TEXT(chargerOwed(), "load_cut_near:t");
      next();
      passAfter(300000);
      CHECK(gSmsTo == has);
    }
    // Nobody else, also none of those that had no text of it yet, and then it is owed no more.
    for (int more = 0; more < 3; ++more) {
      contacts(first + 10 * (unsigned)more, each, true);
      passAfter(300000);
      CHECK(gSmsTo == has);
    }
    CHECK_TEXT(chargerOwed(), "");
    // The next alarm goes to all of them.
    gCardRefusing.clear();
    gSmsTo.clear();
    contacts(0, 10, false);
    chargerAlarm(4000, "load_cut", ",\"lvd\":11.5");
    CHECK(gSmsTo.size() == 10);
    CHECK_TEXT(chargerOwed(), "");
  }
}

// A text that the Notecard takes for some of its numbers alone: the others are owed it, and each has it
// once in the end.
static void testChargerTextToSomeNumbers() {
  static const char *const kNumbers[] = {"+15550000001", "+15550000002", "+15550000003"};
  const auto contacts = [](std::initializer_list<const char *> listed) {
    std::string json = "{\"contacts\":[{\"id\":\"m\",\"email\":\"ops@example.com\"}", ids;
    for (const char *number : listed) {
      json += std::string(",{\"id\":\"") + number + "\",\"phone\":\"" + number + "\"}";
      ids += std::string(ids.empty() ? "\"" : ",\"") + number + "\"";
    }
    setContacts((json + "],\"smsAlertRecipients\":[" + ids + "],\"emailAlertRecipients\":[\"m\"]}").c_str());
  };
  const auto threeNumbers = [&]() {
    freshServer();
    gSmsSketch = true;
    contacts({kNumbers[0], kNumbers[1], kNumbers[2]});
  };
  // Every set of numbers that is refused at the first try, with every set of those left at the second.
  for (unsigned first = 0; first < 8; ++first) {
    for (unsigned second = 0; second < 8; ++second) {
      threeNumbers();
      unsigned missing = 7;
      std::vector<std::string> has;
      const auto refuse = [&](unsigned set) {
        gCardReplies.clear();
        for (unsigned n = 0; n < 3; ++n) {
          if (((missing >> n) & 1u) == 0) continue;
          if (((set >> n) & 1u) != 0) {
            gCardReplies.insert(gCardReplies.end(), {CARD_SILENT, CARD_ERR});  // the last word is an answer: on to the next number
          } else {
            gCardReplies.push_back(CARD_OK);
            has.push_back(kNumbers[n]);
          }
        }
      };
      const auto tried = [&](unsigned set) {
        const unsigned lack = missing & set;
        const bool some = lack != 7;
        CHECK(gSmsTo == has && gCardReplies.empty() && gEmails.size() == 1);
        CHECK_TEXT(chargerOwed(), lack != 0 ? "load_cut_near:t" : "");
        CHECK((gSerial.find("text not sent to all of its numbers, trying again in 5 minutes\n") != std::string::npos) ==
              (lack != 0 && some));
        CHECK((gSerial.find("text not sent, trying again in 5 minutes\n") != std::string::npos) == (lack != 0 && !some));
        gSerial.clear();
        missing = lack;
      };
      refuse(first);
      chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
      tried(first);
      // The same from a client that restarted: told already, by the text or by the email.
      chargerAlarm(120, "load_cut_near", ",\"lvd\":11.5");
      CHECK(gSmsTo == has && gEmails.size() == 1 && gSerial.find(kNotToldLine) != std::string::npos);
      gSerial.clear();
      passAfter(299999);
      CHECK(gSmsTo == has);
      if (missing != 0) {
        refuse(second);
        passAfter(1);
        tried(second);
      }
      if (missing != 0) {
        passAfter(299999);
        CHECK(gSmsTo == has);
        refuse(0);
        passAfter(1);
        tried(0);
      }
      const int requests = gCardRequests;
      passesAfter(600000);
      CHECK(gCardRequests == requests && has.size() == 3 && gSms.size() == 3 && gLiveJ == 0 && gOpenFiles == 0);
      for (const std::string &text : gSms) {
        CHECK_TEXT(text + "\n", kNearText);
      }
    }
  }

  // The contacts change in between: one that is new on the list gets the text too, and nobody else ...
  threeNumbers();
  gCardRefusing = kNumbers[0];
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
  contacts({kNumbers[2], "+15550000004", kNumbers[0]});
  gCardRefusing.clear();
  passesAfter(300000);
  CHECK(gSmsTo == (std::vector<std::string>{kNumbers[1], kNumbers[2], "+15550000004", kNumbers[0]}));
  CHECK_TEXT(chargerOwed(), "");
  // ... and once the one that lacks it is not on it any more, nothing is owed.
  threeNumbers();
  gCardRefusing = kNumbers[0];
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
  contacts({kNumbers[1], kNumbers[2]});
  gCardRequests = 0;
  passAfter(300000);
  CHECK(gCardRequests == 0 && gSmsTo.size() == 2 && chargerOwed().empty());

  // The next alarm of LOAD's is news to everybody, and takes the place of the one that is owed.
  threeNumbers();
  gCardRefusing = kNumbers[1];
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
  gSmsTo.clear();
  chargerAlarm(200, "load_cut", ",\"lvd\":11.5");
  CHECK(gSmsTo == (std::vector<std::string>{kNumbers[0], kNumbers[2]}));
  CHECK_TEXT(chargerOwed(), "load_cut:t");
  gCardRefusing.clear();
  passesAfter(300000);
  CHECK(gSmsTo.size() == 3 && gSmsTo[2] == kNumbers[1] && gSms.size() == 5 && gEmails.size() == 2);
  CHECK(gSms[4] == gSms[2] && gSms[4].find("switched its LOAD output off") != std::string::npos);

  // Another fault is too, and the text of the one before it is still for those who lack it: each number is
  // told once of either, by two texts or by one that joins them, whichever of two numbers are refused
  // each of the first three times.
  const std::string head = "Silas: the solar charger reports: ", tail = " (battery 11.7V).";
  for (unsigned refused = 0; refused < 64; ++refused) {
    threeNumbers();
    contacts({kNumbers[0], kNumbers[1]});
    const auto refuse = [refused](int time) {
      static const char *const REFUSED[] = {"", "+15550000001", "+15550000002", "+1555000000"};
      gCardRefusing = REFUSED[(refused >> (2 * time)) & 3u];
    };
    refuse(0);
    chargerAlarm(0, "charger_fault", ",\"flt\":[0,1,0]");
    refuse(1);
    chargerAlarm(200, "charger_fault", ",\"flt\":[0,2,0]");
    const unsigned first = refused & 3u, second = (refused >> 2) & 3u;
    const std::string owed = second != 0 ? "charger_fault:t" : "";
    CHECK_TEXT(chargerOwed(), first == 0 || first == 3 ? owed : owed + (second != 0 ? " " : "") + "charger_fault:t");
    refuse(2);
    passesAfter(300000);
    gCardRefusing.clear();
    passesAfter(300000);
    CHECK_TEXT(chargerOwed(), "");
    CHECK(gSms.size() == gSmsTo.size());
    for (int n = 0; n < 2; ++n) {
      std::string all;
      for (size_t i = 0; i < gSms.size(); ++i) {
        all += gSmsTo[i] == kNumbers[n] ? gSms[i].substr(head.size(), gSms[i].size() - head.size() - tail.size()) + "; " : "";
      }
      CHECK(first == 3 ? all == "short circuit on LOAD, overload on LOAD; "
                       : all == "short circuit on LOAD; overload on LOAD; " || all == "overload on LOAD; short circuit on LOAD; ");
    }
    CHECK(gLiveJ == 0 && gOpenFiles == 0);
  }

  // Three faults, with any of the two numbers refused at each of the first four times: each number is told
  // of each fault, by texts of which each has something new for it, and of none twice where the same
  // numbers were refused each time.
  for (unsigned refused = 0; refused < 256; ++refused) {
    static const char *const FAULT_NAMES[] = {"short circuit on LOAD", "overload on LOAD", "panel voltage too high"};
    threeNumbers();
    contacts({kNumbers[0], kNumbers[1]});
    const auto refuse = [refused](int time) {
      static const char *const REFUSED[] = {"", "+15550000001", "+15550000002", "+1555000000"};
      gCardRefusing = REFUSED[(refused >> (2 * time)) & 3u];
    };
    refuse(0);
    chargerAlarm(0, "charger_fault", ",\"flt\":[0,1,0]");
    refuse(1);
    chargerAlarm(100, "charger_fault", ",\"flt\":[0,2,0]");
    refuse(2);
    chargerAlarm(200, "charger_fault", ",\"flt\":[16,0,0]");
    refuse(3);
    passesAfter(300000);
    gCardRefusing.clear();
    passesAfter(300000);
    CHECK_TEXT(chargerOwed(), "");
    const unsigned first = refused & 3u;
    const bool same = ((refused >> 2) & 3u) == first && ((refused >> 4) & 3u) == first;
    for (int n = 0; n < 2; ++n) {
      int times[3] = {0, 0, 0};
      for (size_t i = 0; i < gSms.size(); ++i) {
        if (gSmsTo[i] != kNumbers[n]) continue;
        bool news = false;
        for (int f = 0; f < 3; ++f) {
          if (gSms[i].find(FAULT_NAMES[f]) != std::string::npos) {
            news = news || times[f] == 0;
            ++times[f];
          }
        }
        CHECK(news);
      }
      CHECK(times[0] > 0 && times[1] > 0 && times[2] > 0);
      CHECK(!same || (times[0] == 1 && times[1] == 1 && times[2] == 1));
    }
    const int requests = gCardRequests;
    passesAfter(600000);
    CHECK(gCardRequests == requests && gLiveJ == 0 && gOpenFiles == 0);
  }

  // A fault that is news again while its first text still waits for one of the numbers: that one gets it
  // once, with the newer alarm, and by itself what else waited and is not over.
  const uint32_t HOUR = 3600, comes = 40 * HOUR;
  const auto textsOf = [&](const char *number) {
    std::string all;
    for (size_t i = 0; i < gSms.size(); ++i) {
      all += gSmsTo[i] == number ? gSms[i].substr(head.size(), gSms[i].size() - head.size() - tail.size()) + "; " : "";
    }
    return all;
  };
  for (bool two : {false, true}) {
    threeNumbers();
    contacts({kNumbers[0], kNumbers[1]});
    gCardRefusing = kNumbers[1];
    chargerAlarm(0, "charger_fault", two ? ",\"flt\":[16,1,0]" : ",\"flt\":[0,1,0]", true, comes);
    chargerAlarm(30 * HOUR, "charger_fault", ",\"flt\":[0,1,0]", true, comes + 100 - 30 * HOUR);
    CHECK(gSms.size() == 1);
    chargerReport(kDay0 + 25 * HOUR, comes + 200, two ? "{\"ls\":1,\"flt\":[16,0,0]}" : "{\"ls\":1,\"flt\":[0,0,0]}");
    CHECK_TEXT(chargerOwed(), two ? "charger_fault:t charger_fault:t" : "charger_fault:t");
    gCardRefusing.clear();
    passesAfter(300000);
    CHECK_TEXT(chargerOwed(), "");
    CHECK_TEXT(textsOf(kNumbers[0]), two ? "short circuit on LOAD, panel voltage too high; short circuit on LOAD; "
                                         : "short circuit on LOAD; short circuit on LOAD; ");
    CHECK_TEXT(textsOf(kNumbers[1]), two ? "short circuit on LOAD; panel voltage too high; " : "short circuit on LOAD; ");
  }
  // Not where that alarm is of a time before a report that says that the fault was over: it is no news
  // then, and the one that waits came after that report, however long ago it was told to the others.
  threeNumbers();
  contacts({kNumbers[0], kNumbers[1]});
  gCardRefusing = kNumbers[1];
  chargerReport(kDay0 + HOUR, comes, "{\"ls\":1,\"flt\":[16,0,0]}");
  chargerAlarm(2 * HOUR, "charger_fault", ",\"flt\":[0,1,0]", true, comes + 100 - 2 * HOUR);
  chargerAlarm(0, "charger_fault", ",\"flt\":[16,1,0]", true, comes + 13 * HOUR);
  CHECK_TEXT(chargerOwed(), "charger_fault:t charger_fault:t");
  gCardRefusing.clear();
  passesAfter(300000);
  CHECK_TEXT(textsOf(kNumbers[0]), "short circuit on LOAD; panel voltage too high; ");
  CHECK_TEXT(textsOf(kNumbers[1]), "panel voltage too high; short circuit on LOAD; ");

  // As many as a text goes to at most, of a longer list: the one that lacks it alone.
  threeNumbers();
  contacts({"+15550000010", "+15550000011", "+15550000012", "+15550000013", "+15550000014", "+15550000015", "+15550000016",
            "+15550000017", "+15550000018", "+15550000019", "+15550000020", "+15550000021"});
  gCardRefusing = "+15550000014";
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
  CHECK(gSmsTo.size() == 9 && gSmsTo.back() == "+15550000019");
  passAfter(300000);
  CHECK(gSmsTo.size() == 9);
  gCardRefusing.clear();
  passesAfter(300000);
  CHECK(gSmsTo.size() == 10 && gSmsTo.back() == "+15550000014" && chargerOwed().empty());

  // The most that a text can go to: the server's own two numbers while the contacts cannot be read, and
  // ten contacts once they are. The one that is refused then does not bring it to any of them twice.
  threeNumbers();
  strcpy(gConfig.smsPrimary, kNumbers[0]);
  strcpy(gConfig.smsSecondary, kNumbers[1]);
  setContacts("{\"contacts\":[{\"id\":\"m\",");
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
  CHECK(gSmsTo == (std::vector<std::string>{kNumbers[0], kNumbers[1]}));
  CHECK_TEXT(chargerOwed(), "load_cut_near:te");
  CHECK(gSerial.find("text not sent to all of its numbers, trying again in 5 minutes\n") != std::string::npos);
  passesAfter(300000);  // still not
  CHECK(gSmsTo.size() == 2 && gCardRequests == 2);
  contacts({"+15550000010", "+15550000011", "+15550000012", "+15550000013", "+15550000014", "+15550000015", "+15550000016",
            "+15550000017", "+15550000018", "+15550000019"});
  gCardRefusing = "+15550000010";
  passesAfter(300000);
  CHECK(gSmsTo.size() == 11 && gSmsTo.back() == "+15550000019" && gEmails.size() == 1);
  passesAfter(300000);
  CHECK(gSmsTo.size() == 11);
  gCardRefusing.clear();
  passesAfter(300000);
  CHECK(gSmsTo.size() == 12 && gSmsTo.back() == "+15550000010" && chargerOwed().empty());
  gConfig.smsPrimary[0] = gConfig.smsSecondary[0] = '\0';
}

// A Notecard that gives no answer for a number, at both of the two requests or at the second: the
// text's try ends with that number, and those after it get the text at the next try, five minutes
// later. Each of them would else hold the server for as long as the Notecard's library takes to give
// two requests up, up to twenty requests in one pass of loop(). Each number has the text once in the
// end. No answer is what the library makes of it: an answer of its own with "{io}" in its error
// (CARD_SILENT), or none at all where it has no memory (CARD_NULL). (What the Notecard itself refuses
// is an answer: the next number is tried at once, see testChargerTextToSomeNumbers().)
static void testChargerTextWithoutAnAnswer() {
  static const char *const kNoAnswerLine = "SMS: no answer from the Notecard - the numbers that are left get the text at the next try\n";
  const auto numberOf = [](unsigned n) { return "+1555000" + std::to_string(1000 + n); };
  const auto listed = [&numberOf](unsigned count) {
    std::string json = "{\"contacts\":[{\"id\":\"m\",\"email\":\"ops@example.com\"}", ids;
    for (unsigned n = 0; n < count; ++n) {
      json += ",{\"id\":\"" + std::to_string(n) + "\",\"phone\":\"" + numberOf(n) + "\"}";
      ids += std::string(ids.empty() ? "\"" : ",\"") + std::to_string(n) + "\"";
    }
    setContacts((json + "],\"smsAlertRecipients\":[" + ids + "],\"emailAlertRecipients\":[\"m\"]}").c_str());
  };
  struct Way {
    CardReply first, second;
    bool ends;  // the try, at this number
  };
  static const Way kWays[] = {{CARD_SILENT, CARD_SILENT, true}, {CARD_ERR, CARD_SILENT, true}, {CARD_NULL, CARD_SILENT, true},
                              {CARD_SILENT, CARD_NULL, true},   {CARD_ERR, CARD_NULL, true},   {CARD_NULL, CARD_NULL, true},
                              {CARD_SILENT, CARD_ERR, false},   {CARD_NULL, CARD_ERR, false},  {CARD_ERR, CARD_ERR, false}};
  for (const Way &way : kWays) {
    for (unsigned silent = 0; silent < 4; ++silent) {
      freshServer();
      gSmsSketch = true;
      listed(4);
      gCardReplies.assign(silent, CARD_OK);
      gCardReplies.insert(gCardReplies.end(), {way.first, way.second});
      gCardRequests = 0;
      gSerial.clear();
      chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
      // The numbers before it have the text. Where the try ended, nothing was asked for those after
      // it: the next request is the email's.
      std::vector<std::string> has;
      for (unsigned n = 0; n < 4; ++n) {
        if (n < silent || (n > silent && !way.ends)) has.push_back(numberOf(n));
      }
      CHECK(gSmsTo == has && gCardReplies.empty() && gEmails.size() == 1);
      CHECK(gCardRequests == (int)((way.ends ? silent + 2 : 5) + 1));
      CHECK((gSerial.find(kNoAnswerLine) != std::string::npos) == way.ends);
      CHECK_TEXT(chargerOwed(), "load_cut_near:t");
      // Five minutes later the Notecard answers: the numbers that lack the text get it, and nobody
      // else.
      passAfter(299999);
      CHECK(gSmsTo == has);
      gCardRequests = 0;
      passAfter(1);
      for (unsigned n = silent; n < 4; ++n) {
        if (n == silent || way.ends) has.push_back(numberOf(n));
      }
      CHECK(gSmsTo == has && has.size() == 4 && gEmails.size() == 1);
      CHECK(gCardRequests == (int)(way.ends ? 4 - silent : 1));
      CHECK_TEXT(chargerOwed(), "");
      passesAfter(600000);
      CHECK(gSms.size() == 4 && gLiveJ == 0 && gOpenFiles == 0);
      for (const std::string &text : gSms) {
        CHECK_TEXT(text + "\n", kNearText);
      }
    }
  }

  // No answer to a number's first request, and no memory for its second: the last request that was
  // made got no answer, and the try ends there as well.
  for (const CardReply none : {CARD_SILENT, CARD_NULL}) {
    freshServer();
    gSmsSketch = true;
    listed(3);
    gCardReplies = {none};
    gNewRequestsFirst = 1;
    gNewRequestsToFail = 1;
    gCardRequests = 0;
    gSerial.clear();
    chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
    CHECK(gSmsTo.empty() && gCardRequests == 2 && gEmails.size() == 1 && gNewRequestsToFail == 0 && gCardReplies.empty());
    CHECK(gSerial.find(kNoAnswerLine) != std::string::npos);
    CHECK_TEXT(chargerOwed(), "load_cut_near:t");
    passesAfter(300000);
    CHECK(gSmsTo.size() == 3 && gSmsTo[0] == numberOf(0) && gSmsTo[2] == numberOf(2) && chargerOwed().empty() && gLiveJ == 0);
  }

  // No memory for either of a number's requests is no silence of the Notecard's: nothing was asked of
  // it, and the next number is.
  freshServer();
  gSmsSketch = true;
  listed(3);
  gNewRequestsToFail = 2;
  gSerial.clear();
  chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
  CHECK(gSmsTo == (std::vector<std::string>{numberOf(1), numberOf(2)}) && gEmails.size() == 1 && gNewRequestsToFail == 0);
  CHECK(gSerial.find(kNoAnswerLine) == std::string::npos);
  CHECK_TEXT(chargerOwed(), "load_cut_near:t");
  passesAfter(300000);
  CHECK(gSmsTo.size() == 3 && gSmsTo[2] == numberOf(0) && chargerOwed().empty() && gLiveJ == 0);

  // A Notecard that answers nothing for as long as it takes: ten numbers are owed the text, and each
  // try asks for the first of them twice and for nobody else. (Twenty requests before, at every try.)
  for (const CardReply none : {CARD_SILENT, CARD_NULL}) {
    freshServer();
    gSmsSketch = true;
    listed(10);
    gCardReplies.assign(200, none);
    gCardRequests = 0;
    chargerAlarm(0, "load_cut_near", ",\"lvd\":11.5");
    CHECK(gCardRequests == (int)(4));  // the text's two, and the email's two
    CHECK_TEXT(chargerOwed(), "load_cut_near:te");
    for (int pass = 1; pass <= 6; ++pass) {
      const int before = gCardRequests;
      passAfter(pass == 1 ? 300000 : 100);
      CHECK(gCardRequests - before <= 2);
    }
    CHECK(gCardRequests == (int)(8));  // both of them once more, each in a pass of its own
    passAfter(300000);
    passAfter(100);
    CHECK(gCardRequests == (int)(12));
    CHECK(gSms.empty() && gEmails.empty());
    // It answers again: all ten get the text, in the order of the list, and the email goes out.
    gCardReplies.clear();
    passesAfter(300000);
    CHECK(gSmsTo.size() == 10 && gSmsTo[0] == numberOf(0) && gSmsTo[9] == numberOf(9) && gEmails.size() == 1);
    CHECK_TEXT(chargerOwed(), "");
    CHECK(gLiveJ == 0 && gOpenFiles == 0);
  }
}

// An alarm of many faults at once: the text message names those that fit into its 160 characters and
// counts the others, and the email names them all (charger::ALERT_TEXT_MAX). The email is the only word
// of a fault that is over before the next daily report. An email that is owed says the same when it is
// tried again. Where all fits, the two say the same.
static void testChargerEmailNamesEveryFault() {
  char all[80];
  snprintf(all, sizeof(all), ",\"flt\":[%u,%u,%lu]", (unsigned)SS_ARRAY_FAULT_KNOWN, (unsigned)SS_LOAD_FAULT_KNOWN,
           (unsigned long)SS_ALARM_KNOWN);
  static const char *const kEveryFault =
      "short circuit on LOAD, overload on LOAD, charger overheated, battery voltage too high, panel voltage too high, "
      "charge current too high, charging transistor shorted, LOAD transistor shorted, charger transistor open, charger miswired, "
      "charger software fault, charger temperature sensor failed, battery temperature sensor lost, "
      "battery temperature sensor miswired (battery 11.7V).";
  for (const bool named : {true, false}) {
    // The client's id stands for a site that has no name, and can have 47 characters.
    const std::string id = named ? kSilas : "dev:" + std::string(43, '8');
    const std::string site = named ? "Silas" : id;
    const auto noteOf = [&](uint32_t at, const char *alert, const char *more) {
      std::string note = chargerNote(at, alert, more);
      note.replace(note.find(kSilas), strlen(kSilas), id);
      if (!named) {
        note.replace(note.find("\"s\":\"Silas\""), strlen("\"s\":\"Silas\""), "\"s\":\"\"");
      }
      return note;
    };
    std::string note = noteOf(0, "charger_fault", all);
    freshServer();
    gNow = (double)kDay0 + 30;
    alarmNote(note.c_str(), gNow - 10.0);
    CHECK(gSms.size() == 1 && gEmails.size() == 1);
    if (gSms.size() != 1 || gEmails.size() != 1) {
      return;
    }
    CHECK(gSms[0].size() < 160 && gSms[0].find(site + ": the solar charger reports: short circuit on LOAD") == 0);
    CHECK(gSms[0].find(named ? ", battery voltage too high, +10 more (battery 11.7V)." : ", overload on LOAD, +12 more (battery 11.7V).") !=
          std::string::npos);
    CHECK_TEXT(gEmails[0].message, site + ": the solar charger reports: " + kEveryFault);
    CHECK(gEmails[0].message.size() > 400 && gEmails[0].message.size() < charger::ALERT_TEXT_MAX);
    CHECK_TEXT(gEmails[0].subject, "TankAlarm Alert");
    // And so does the client list, for the site page's badge, with those that raise no alarm: all
    // eighteen, where it named those that fit into 200 characters and counted the others.
    const std::string every = std::string(kEveryFault).substr(0, strlen(kEveryFault) - strlen(" (battery 11.7V).")) +
                              ", charger hot, restart due for new settings, not calibrated, current reading off";
    CHECK(every.size() == charger::CONDITION_NAMES_MAX - 1);
    CHECK_TEXT(chargerJson(id.c_str()), "{\"at\":" + std::to_string(kDay0) + ",\"flt\":\"" + every + "\",\"al\":1,\"fltp\":1}");

    // Refused, and tried again: the same words.
    freshServer();
    gCardRefusing = "TankAlarm";  // in every email's subject
    gNow = (double)kDay0 + 30;
    alarmNote(note.c_str(), gNow - 10.0);
    CHECK(gSms.size() == 1 && gEmails.empty());
    CHECK_TEXT(chargerOwed(id.c_str()), "charger_fault:e");
    CHECK(gEmailTries.size() == 2 && gEmailTries[0] == site + ": the solar charger reports: " + kEveryFault);
    gCardRefusing.clear();
    passesAfter(300000);
    CHECK(gSms.size() == 1 && gEmails.size() == 1);
    CHECK(gEmails.size() == 1 && gEmails[0].message == site + ": the solar charger reports: " + kEveryFault);
    CHECK_TEXT(chargerOwed(id.c_str()), "");

    // A warning of the cut-off has its long sentence in the email where the text message has room for
    // the short one alone: with an id of 47 characters.
    freshServer();
    note = noteOf(4000, "load_cut_near", ",\"lvd\":11.5");
    gNow = (double)kDay0 + 4030;
    alarmNote(note.c_str(), gNow - 10.0);
    CHECK(gSms.size() == 1 && gEmails.size() == 1);
    const std::string sentence = site + ": battery 11.7V; at 11.5V the solar charger switches its LOAD output off, and this TankAlarm with it "
                                        "if LOAD feeds it.";
    CHECK(gEmails.size() == 1 && gEmails[0].message == sentence);
    CHECK(gSms.size() == 1 && gSms[0] == (named ? sentence : site + ": the solar charger is close to switching its LOAD output off (battery 11.7V)."));
    CHECK(gSms.size() == 1 && gSms[0].size() < 160);
  }
  // Two faults have room in either.
  freshServer();
  chargerAlarm(0, "charger_fault", ",\"flt\":[0,3,0]");
  CHECK_TEXT(newTexts(), "Silas: the solar charger reports: short circuit on LOAD, overload on LOAD (battery 11.7V).\n");
  CHECK(gLiveJ == 0 && gOpenFiles == 0);
}

static void testChargerInDailyReports() {
  freshServer();
  chargerDay(0, "");  // a client from before the charger's block
  CHECK_TEXT(chargerJson(), "");
  chargerDay(1, "{\"ls\":1,\"lvd\":11.12,\"flt\":[0,0,1],\"pm\":49,\"vmp\":17.1,\"voc\":21.3,\"ta\":[-10,4],\"th\":23}");
  CHECK_TEXT(chargerJson(), "{\"at\":1796457600,\"ls\":1,\"lvd\":11.12,\"flt\":\"\",\"pm\":49,\"vmp\":17.1,\"voc\":21.3,\"ta\":[-10,4],\"th\":23}");
  chargerDay(2, "{\"ls\":1,\"lvd\":11.12,\"flt\":[0,0,1],\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":23}");
  const std::string second = "{\"at\":1796544000,\"ls\":1,\"lvd\":11.12,\"flt\":\"\",\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":23}";
  CHECK_TEXT(chargerJson(), second);
  // The report a second time, and one from before: nothing of them is taken.
  chargerDay(2, "{\"ls\":1,\"lvd\":11.12,\"flt\":[0,0,1],\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":23}");
  chargerDay(1, "{\"ls\":3,\"cut\":2,\"lvd\":11.12,\"flt\":[0,0,1],\"ai\":70,\"aih\":24,\"ao\":17,\"aoh\":24}");
  CHECK_TEXT(chargerJson(), second);

  // An alarm, and the reports after it: the day it was in still has it.
  chargerAlarm(2 * kDaySec + 3600, "load_cut_near", ",\"lvd\":11.12");
  chargerDay(3, "{\"ls\":1,\"cut\":1,\"lvd\":11.12,\"flt\":[0,0,0],\"ai\":0,\"aih\":24,\"ao\":18,\"aoh\":24}");
  CHECK_TEXT(chargerJson(), "{\"at\":1796630400,\"ls\":1,\"cut\":1,\"lvd\":11.12,\"flt\":\"\",\"ai\":0,\"aih\":24,\"ao\":18,\"aoh\":24}");
  // A link that is down as the report is made: what the day brought, and nothing of LOAD, nor its
  // cut-off, which goes by LOAD's current. The fault that it brought has the client's mark that there
  // may have been others.
  chargerDay(4, "{\"flt\":[0,2,0],\"fltp\":1,\"ai\":12,\"aih\":5,\"th\":20}", "\"scOk\":0,\"scOkEver\":1");
  CHECK_TEXT(chargerJson(), "{\"at\":1796716800,\"flt\":\"overload on LOAD\",\"al\":1,\"fltp\":1,\"ai\":12,\"aih\":5,\"th\":20}");
  // Without the link all day the block is empty: nothing is known of the charger from then on.
  chargerDay(5, "{}", "\"scOk\":0,\"scOkEver\":1");
  CHECK_TEXT(chargerJson(), "{\"at\":1796803200}");
  // The amp hours of the days in between, once the client reads the totals again.
  chargerDay(6, "{\"ls\":1,\"lvd\":11.12,\"flt\":[0,0,0],\"ai\":289,\"aih\":72,\"ao\":54,\"aoh\":72}");
  CHECK_TEXT(chargerJson(), "{\"at\":1796889600,\"ls\":1,\"lvd\":11.12,\"flt\":\"\",\"ai\":289,\"aih\":72,\"ao\":54,\"aoh\":72}");

  // Beside the panel's day in the same block.
  freshServer();
  chargerDay(1, "{\"ls\":1,\"flt\":[0,0,0]}", "\"bv\":12.9,\"av\":0.3,\"panel\":{\"seen\":1440,\"sun\":400,\"vMax\":19.2,\"wMax\":54.9}");
  CHECK_TEXT(chargerJson(), "{\"at\":1796457600,\"ls\":1,\"flt\":\"\"}");
  CHECK(pageJson(kSilas).find("\"sun\":400") != std::string::npos);
  // Something else under its name is no word on the charger, as a block without it is none
  // (testChargerReportWithoutItsPart()).
  chargerDay(2, "7");
  CHECK_TEXT(chargerJson(), "{\"at\":1796457600,\"ls\":1,\"flt\":\"\"}");
  chargerReport(kDay0 + kDaySec + 7200, kDaySec + 7230, "[1,2]");
  CHECK_TEXT(chargerJson(), "{\"at\":1796457600,\"ls\":1,\"flt\":\"\"}");
  // Of a client that is removed, nothing is left.
  CHECK(removeClientMetadata(kSilas));
  CHECK_TEXT(chargerJson(), "");

  // The cut-off is the one that the client knew when it wrote the note. One that it did not know any
  // more, as LOAD's current was another by then, is shown no more, and a late note does not bring it
  // back. An alarm of the faults has none to tell, and leaves it.
  freshServer();
  chargerDay(1, "{\"ls\":1,\"lvd\":11.5,\"flt\":[0,0,0]}");
  chargerAlarm(kDaySec + 3600, "charger_fault", ",\"flt\":[0,1,0]");
  CHECK_TEXT(chargerJson(), "{\"at\":1796461200,\"ls\":1,\"lvd\":11.5,\"flt\":\"short circuit on LOAD\",\"al\":1}");
  chargerAlarm(kDaySec + 7200, "load_cut_near");
  const std::string without = "{\"at\":1796464800,\"ls\":1,\"cut\":1,\"flt\":\"short circuit on LOAD\",\"al\":1}";
  CHECK_TEXT(chargerJson(), without);
  chargerAlarm(kDaySec + 5400, "load_on", ",\"lvd\":11.5", true, 2400);
  CHECK_TEXT(chargerJson(), without);
  chargerDay(2, "{\"ls\":1,\"lvd\":11.4,\"flt\":[0,0,0]}");
  CHECK_TEXT(chargerJson(), "{\"at\":1796544000,\"ls\":1,\"lvd\":11.4,\"flt\":\"\"}");
  chargerDay(3, "{\"ls\":1,\"flt\":[0,0,0]}");
  CHECK_TEXT(chargerJson(), "{\"at\":1796630400,\"ls\":1,\"flt\":\"\"}");

  // Where the reports stay away, an alarm does not make how things are now of what the last one said more
  // than two days ago.
  chargerDay(4, "{\"ls\":1,\"lvd\":11.5,\"flt\":[0,0,0],\"ai\":85,\"aih\":24}");
  chargerAlarm(6 * kDaySec - 60, "charger_fault", ",\"flt\":[0,1,0]");
  CHECK_TEXT(chargerJson(), "{\"at\":1796889540,\"ls\":1,\"lvd\":11.5,\"flt\":\"short circuit on LOAD\",\"al\":1,\"ai\":85,\"aih\":24}");
  gNow += 31.0;
  CHECK_TEXT(chargerJson(), "{\"at\":1796889540,\"flt\":\"short circuit on LOAD\",\"al\":1,\"fltp\":1}");
}

// The client list without its chargers' readings: what the sketch sends when the memory gave out on
// them. (Such an entry holds lists and no object of its own, so it ends at the first closing brace.)
static std::string withoutChargers(std::string text) {
  for (;;) {
    const std::string::size_type at = text.find(",\"chg\":{");
    if (at == std::string::npos) return text;
    const std::string::size_type end = text.find('}', at);
    if (end == std::string::npos) return text;
    text.erase(at, end + 1 - at);
  }
}
// And without the panels' estimates.
static std::string withoutEstimates(std::string text) {
  for (;;) {
    const std::string::size_type at = text.find(",\"pe\":{");
    if (at == std::string::npos) return text;
    const std::string::size_type end = text.find('}', at);
    if (end == std::string::npos) return text;
    text.erase(at, end + 1 - at);
  }
}

// The solar chargers' readings in the client list (addChargersToClientList()): they are added after
// the panels' badges and estimates, at the list's end, and like those they do not cost the list, nor
// the badges, nor the estimates. (The
// review's eighteenth round: they were written with each client's other fields while the list was
// built, before the check that the document had not run out of memory. A server whose memory gave out
// on them answered 500 "Client data too large", where the list itself had room, and the dashboard and
// the site page showed no client at all.) Whatever memory there is: the answer is the one that the
// same server gives without any word of a charger, the error where that is one, and beside it the
// readings of every charger or of none.
static void testClientListChargers() {
  const std::string::size_type npos = std::string::npos;
  const char *const kNoBadges = "[ERROR] No memory for the solar panel badges - client list sent without them\n";
  const char *const kNoEstimates = "[ERROR] No memory for the panel estimates - client list sent without them\n";
  const char *const kNoChargers = "[ERROR] No memory for the solar chargers' readings - client list sent without them\n";
  const char *const kWithPanel = "\"bv\":12.9,\"av\":0.3,\"panel\":{\"seen\":1440,\"sun\":600,\"vMax\":19.2,\"wMax\":54.9}";
  freshServer();
  // Eleven clients that the sensor records put in the list, each with a day of its panel and of its
  // charger, every third with a fault, and one that the server heard nothing of. And four with a
  // configuration and no sensor record, whose entries the sketch's loop fills: one with a panel and a
  // charger, one with a charger alone, whose LOAD is off after a fault, one with a panel and a charger
  // that has a fault, and one with neither. Each panel has its estimate, after loop()'s pass for them.
  static const char *const kConfigured[] = {"dev:31", "dev:32", "dev:33", "dev:34"};
  gClientConfigCount = 4;
  memset(gClientConfigs, 0, sizeof(gClientConfigs));
  for (int i = 0; i < 4; ++i) {
    strcpy(gClientConfigs[i].uid, kConfigured[i]);
    strcpy(gClientConfigs[i].site, "Site");
    strcpy(gClientConfigs[i].payload, "{\"site\":\"Site\"}");
  }
  const std::string figures = ",\"ai\":212,\"aih\":24,\"ao\":17,\"aoh\":24,\"pm\":51.5,\"vmp\":17.2,\"voc\":20.9,\"ta\":[-3,14],\"th\":31,\"tb\":[-2,12]}";
  const auto dayOf = [&figures](bool fault) { return std::string("{\"ls\":1,\"lvd\":11.5,\"flt\":") + (fault ? "[16,0,0]" : "[0,0,0]") + figures; };
  std::vector<std::string> listed;
  for (int c = 1; c <= 11; ++c) {
    const std::string uid = "dev:" + std::to_string(c);
    chargerReport(kDay0 + 10 * (uint32_t)c, 10 * (uint32_t)c, dayOf(c % 3 == 0), kWithPanel, uid.c_str());
    listed.push_back(uid);
  }
  listed.push_back("dev:40");
  chargerReport(kDay0 + 310, 310, dayOf(false), kWithPanel, "dev:31");
  chargerReport(kDay0 + 320, 320, "{\"ls\":3,\"cut\":2,\"lvd\":11.5,\"flt\":[16,0,0]}", "\"bv\":11.4,\"av\":0.0", "dev:32");
  chargerReport(kDay0 + 330, 330, dayOf(true), kWithPanel, "dev:33");
  gNow = (double)kDay0 + 400.0;
  gMillis += 300000;
  loopEstimates();
  CHECK(gSensorRecordCount == 0 && gClientMetadataCount == 14 && gPanelEstimatesTaken);

  // The list as sendClientDataJson() makes it from its clients that have a configuration on, with
  // `left` allocations that still work (-1: all of them) from where that begins, or from its end. Its
  // first entry has `more` members more.
  struct Answer {
    int status;
    std::string body, said;
  };
  static const int kMores = 128;
  std::vector<std::string> names;
  for (int n = 0; n < kMores; ++n) {
    names.push_back("x" + std::to_string(n));
  }
  const auto answer = [&listed, &names](bool summaryOnly, long left, bool atTheEnd, int more = 0) {
    JsonDocument doc;
    doc["srv"]["n"] = "Server";
    JsonArray clients = doc["cs"].to<JsonArray>();
    for (const std::string &uid : listed) {
      JsonObject entry = clients.add<JsonObject>();
      entry["c"] = uid;
      entry["tc"] = 1;
      for (; more > 0; --more) {
        entry[names[(size_t)more - 1]] = 1;
      }
    }
    gSerial.clear();
    gPageStatus = 0;
    gPageBody.clear();
    EthernetClient client;
    if (!atTheEnd) {
      heapLeft(left);
    }
    pageConfigOnlyClients(clients, String(""));
    if (atTheEnd) {
      heapLeft(left);
    }
    pageTail(client, doc, clients, String(""), summaryOnly);
    heapLeft(-1);
    return Answer{gPageStatus, gPageBody, gSerial};
  };

  // With all the memory: every charger's readings, the last thing in its client's entry, after its
  // panel's badge and estimate. None for a client that told nothing of a charger.
  const Answer summary = answer(true, -1, false), whole = answer(false, -1, false);
  CHECK(summary.status == 200 && whole.status == 200 && summary.said.empty() && whole.said.empty());
  const auto panelAt = [](uint32_t at) {
    return "\"pan\":{\"st\":\"ok\",\"at\":" + std::to_string(at) + ",\"day\":" + std::to_string(at) +
           ",\"sun\":600,\"v\":19.2,\"w\":54.9},\"pe\":{\"wp\":\"n\",\"wo\":\"n\"}";
  };
  // (Its readings end its client's entry.)
  const auto chargerAt = [&figures](uint32_t at, const char *faults) {
    return "\"chg\":{\"at\":" + std::to_string(at) + ",\"ls\":1,\"lvd\":11.5," + faults + figures + "}";
  };
  const std::string head = "{\"srv\":{\"n\":\"Server\"},\"cs\":[{\"c\":\"dev:1\",\"tc\":1," + panelAt(kDay0 + 10) + "," + chargerAt(kDay0 + 10, "\"flt\":\"\"") +
                           ",{\"c\":\"dev:2\",\"tc\":1," + panelAt(kDay0 + 20) + "," + chargerAt(kDay0 + 20, "\"flt\":\"\"") +
                           ",{\"c\":\"dev:3\",\"tc\":1," + panelAt(kDay0 + 30) + "," +
                           chargerAt(kDay0 + 30, "\"flt\":\"panel voltage too high\",\"al\":1") + ",{\"c\":\"dev:4\",";
  const char *const kFault = "\"flt\":\"panel voltage too high\",\"al\":1";
  const std::string configured = "\"s\":\"Site\",\"a\":false,\"u\":0,";
  const std::string tail = ",{\"c\":\"dev:40\",\"tc\":1},"
                           "{\"c\":\"dev:31\"," + configured + "\"v\":12.9,\"ve\":1796371510,\"tc\":0," + panelAt(kDay0 + 310) + "," +
                           chargerAt(kDay0 + 310, "\"flt\":\"\"") +
                           ",{\"c\":\"dev:32\"," + configured + "\"v\":11.4,\"ve\":1796371520,\"tc\":0,"
                           "\"chg\":{\"at\":1796371520,\"ls\":3,\"cut\":2,\"lvd\":11.5," + kFault + "}}"
                           ",{\"c\":\"dev:33\"," + configured + "\"v\":12.9,\"ve\":1796371530,\"tc\":0," + panelAt(kDay0 + 330) + "," + chargerAt(kDay0 + 330, kFault) +
                           ",{\"c\":\"dev:34\"," + configured + "\"tc\":0}]}";
  CHECK_TEXT(summary.body.substr(0, head.size()), head);
  CHECK_TEXT(summary.body.size() >= tail.size() ? summary.body.substr(summary.body.size() - tail.size()) : summary.body, tail);
  {
    int badges = 0, estimates = 0, chargers = 0;
    for (std::string::size_type at = summary.body.find("\"pan\":{"); at != npos; at = summary.body.find("\"pan\":{", at + 1)) ++badges;
    for (std::string::size_type at = summary.body.find("\"pe\":{"); at != npos; at = summary.body.find("\"pe\":{", at + 1)) ++estimates;
    for (std::string::size_type at = summary.body.find("\"chg\":{"); at != npos; at = summary.body.find("\"chg\":{", at + 1)) ++chargers;
    CHECK(badges == 13 && estimates == 13 && chargers == 14);
  }
  CHECK(whole.body.find(summary.body.substr(0, summary.body.size() - 1) + ",\"cfgs\":[{\"c\":\"dev:31\",") == 0);
  // Without them it is the same list, with its badges and estimates.
  CHECK(withoutChargers(summary.body).find("\"chg\"") == npos && withoutChargers(summary.body).find(",{\"c\":\"dev:3\",\"tc\":1," + panelAt(kDay0 + 30) + "},") != npos);
  CHECK(withoutChargers(withoutEstimates(withoutBadges(summary.body))).find("{\"srv\":{\"n\":\"Server\"},\"cs\":[{\"c\":\"dev:1\",\"tc\":1},{\"c\":\"dev:2\",\"tc\":1},{\"c\":\"dev:3\",") == 0);
  CHECK(withoutChargers(withoutEstimates(withoutBadges(summary.body)))
            .find(",{\"c\":\"dev:40\",\"tc\":1},{\"c\":\"dev:31\"," + configured + "\"v\":12.9,\"ve\":1796371510,\"tc\":0},"
                  "{\"c\":\"dev:32\"," + configured + "\"v\":11.4,\"ve\":1796371520,\"tc\":0},{\"c\":\"dev:33\",") != npos);

  // A list whose memory gave out before the chargers' turn, on the panels' estimates, say, which are
  // then taken out again: the chargers are not gone into, as nothing would tell whether they fitted.
  {
    JsonDocument doc;
    JsonArray clients = doc["cs"].to<JsonArray>();
    clients.add<JsonObject>()["c"] = "dev:31";
    heapLeft(0);
    doc["lost"] = std::string(2000, 'x');
    heapLeft(-1);
    CHECK(doc.overflowed());
    gSerial.clear();
    addChargersToClientList(doc, clients);
    CHECK(clients[0]["chg"].isNull() && clients[0].size() == 1 && gSerial.empty());
    // (With room it gets them.)
    JsonDocument roomy;
    JsonArray again = roomy["cs"].to<JsonArray>();
    again.add<JsonObject>()["c"] = "dev:31";
    addChargersToClientList(roomy, again);
    CHECK(again[0]["chg"]["at"] == kDay0 + 310 && !roomy.overflowed() && gSerial.empty());
  }

  // The memory gives out at each allocation in turn, from where the list's clients are gone through, and
  // from its end. First with the chargers, then on the same server without a word of one.
  static const long kLefts = 120;
  std::vector<Answer> with;
  for (int mode = 0; mode < 4; ++mode) {
    for (long left = 0; left < kLefts; ++left) {
      with.push_back(answer(mode % 2 == 0, left, mode >= 2));
    }
  }
  // And from its end with a first entry that is longer by 0 to 127 members, which moves the place where
  // the document needs its next block of memory through the three passes: at some lengths that is in the
  // estimates' pass.
  static const long kFew = 8;
  std::vector<Answer> longer, longerAll;
  for (int more = 0; more < kMores; ++more) {
    longerAll.push_back(answer(true, -1, true, more));
    for (long left = 0; left < kFew; ++left) {
      longer.push_back(answer(true, left, true, more));
    }
  }
  for (uint8_t i = 0; i < gClientMetadataCount; ++i) {
    memset(&gClientMetadata[i].solarCharger, 0, sizeof(gClientMetadata[i].solarCharger));
  }
  CHECK(answer(true, -1, false).body == withoutChargers(summary.body) && answer(false, -1, false).body == withoutChargers(whole.body));
  // What an answer is, held against the one that the same server gives without the chargers at the same
  // memory (`bare`), and against the answer with all the memory (`all`). 0: the error; 1: the list without
  // badges; 2: with them and without the estimates; 3: with those and without the chargers; 4: whole.
  const auto stageOf = [&](const Answer &got, const Answer &bare, const std::string &all) {
    // The chargers cost nothing but themselves: not the list, not a badge and not an estimate.
    CHECK(got.status == bare.status);
    CHECK_TEXT(withoutChargers(got.body), bare.body);
    const bool saidBadges = got.said.find(kNoBadges) != npos, saidEstimates = got.said.find(kNoEstimates) != npos,
               saidChargers = got.said.find(kNoChargers) != npos;
    CHECK(saidBadges == (bare.said.find(kNoBadges) != npos) && saidEstimates == (bare.said.find(kNoEstimates) != npos) &&
          bare.said.find(kNoChargers) == npos);
    if (got.status == 500) {
      CHECK(!saidBadges && !saidEstimates && !saidChargers);
      CHECK_TEXT(got.body, "Client data too large");
      return 0;
    }
    CHECK(got.status == 200);
    if (saidBadges) {
      // Where the panels' badges did not fit, neither the estimates nor the chargers are gone into.
      CHECK(!saidEstimates && !saidChargers);
      CHECK_TEXT(got.body, withoutChargers(withoutEstimates(withoutBadges(all))));
      return 1;
    }
    if (saidEstimates) {
      // Nor the chargers where the estimates did not.
      CHECK(!saidChargers);
      CHECK_TEXT(got.body, withoutChargers(withoutEstimates(all)));
      return 2;
    }
    if (saidChargers) {
      // With every badge and estimate, and without any of the chargers' readings: never with some, or
      // half of one.
      CHECK_TEXT(got.body, withoutChargers(all));
      return 3;
    }
    CHECK_TEXT(got.body, all);
    return 4;
  };
  for (int mode = 0; mode < 4; ++mode) {
    int count[5] = {0, 0, 0, 0, 0};
    int stage = 0;
    for (long left = 0; left < kLefts; ++left) {
      const int now = stageOf(with[(size_t)(mode * kLefts + left)], answer(mode % 2 == 0, left, mode >= 2), mode % 2 == 0 ? summary.body : whole.body);
      CHECK(now >= stage);  // more memory never gives less
      stage = now;
      ++count[now];
    }
    // More than one allocation of the chargers' pass was made to fail: the first one's, and a later one's
    // with readings before it that were whole.
    CHECK(count[3] >= 2 && count[4] >= 1 && (mode < 2 || count[1] >= 1) && (mode != 2 || count[0] == 0) && (mode % 2 == 0 || count[0] >= 1));
    printf("  (client list with chargers, %s, memory out at allocations 0 to %ld %s: the error %d times, without badges %d "
           "times, without estimates %d times, without the chargers' readings %d times, whole %d times)\n",
           mode % 2 == 0 ? "summary" : "whole answer", kLefts - 1, mode >= 2 ? "of its end" : "from its clients on", count[0], count[1],
           count[2], count[3], count[4]);
  }
  {
    int count[5] = {0, 0, 0, 0, 0};
    for (int more = 0; more < kMores; ++more) {
      const Answer &all = longerAll[(size_t)more];
      int members = 0;
      for (std::string::size_type at = all.body.find(",\"x"); at != npos; at = all.body.find(",\"x", at + 1)) ++members;
      CHECK(all.status == 200 && all.said.empty() && members == more);
      CHECK(more == 0 || (all.body.find("{\"c\":\"dev:1\",\"tc\":1,\"x" + std::to_string(more - 1) + "\":1,") != npos &&
                          all.body.find(",\"x0\":1,\"pan\":{") != npos));
      CHECK(withoutChargers(all.body) == answer(true, -1, true, more).body && all.body.find("\"chg\":{") != npos);
      int stage = 0;
      for (long left = 0; left < kFew; ++left) {
        const int now = stageOf(longer[(size_t)(more * kFew + left)], answer(true, left, true, more), all.body);
        CHECK(now >= stage && now != 0);  // the list itself was whole
        stage = now;
        ++count[now];
      }
      CHECK(stage == 4);
    }
    // Each pass was the one in which the memory gave out, at some length.
    CHECK(count[1] >= 1 && count[2] >= 1 && count[3] >= 1);
    printf("  (client list with chargers and a first entry longer by 0 to %d members, memory out at allocations 0 to %ld of its end: "
           "without badges %d times, without estimates %d times, without the chargers' readings %d times, whole %d times)\n",
           kMores - 1, kFew - 1, count[1], count[2], count[3], count[4]);
  }
  CHECK(gAlloc.left == -1);
}

// A client that can read nothing of its charger sends "chg" without anything in it: from then on nothing
// is known of LOAD, as the page says. What is owed still goes out. (A report without "chg" is no such
// word: testChargerReportWithoutItsPart().)
static void testChargerThatIsSilent() {
  static const char *const kLinkIsDown = "\"commOk\":0,\"scInit\":1,\"scOkEver\":1";
  const char *const nothing = "{}";
  freshServer();
  gCardRefusing = "battery";
  chargerDay(1, "{\"ls\":1,\"lvd\":11.5,\"flt\":[0,0,0],\"ai\":85,\"aih\":24}");
  chargerAlarm(kDaySec + 3600, "load_cut_near", ",\"lvd\":11.5");
  CHECK_TEXT(chargerOwed(), "load_cut_near:e");
  chargerDay(2, nothing, kLinkIsDown);
  CHECK_TEXT(chargerJson(), "{\"at\":1796544000}");
  chargerDay(3, nothing, "\"commOk\":0,\"scInit\":0");
  CHECK_TEXT(chargerJson(), "{\"at\":1796630400}");
  CHECK_TEXT(chargerOwed(), "load_cut_near:e");
  gCardRefusing.clear();
  passesAfter(300000);
  CHECK_TEXT(newTexts(), kNearText);
  // An alarm after it says how LOAD is, and that report, when it comes a second time, does not take
  // that back: this one has no time of its own.
  chargerReport(0, 4 * kDaySec, nothing, kLinkIsDown);
  CHECK_TEXT(chargerJson(), "{\"at\":1796716800}");
  chargerAlarm(4 * kDaySec + 60, "load_cut", ",\"lvd\":11.5");
  const std::string off = "{\"at\":1796716860,\"ls\":3,\"cut\":2,\"lvd\":11.5}";
  CHECK_TEXT(chargerJson(), off);
  chargerReport(0, 4 * kDaySec + 120, nothing, kLinkIsDown);
  CHECK_TEXT(chargerJson(), off);
  // A report without a solar block is no word on the charger: the first part of the report has it.
  dailyHandled((std::string("{\"c\":\"") + kSilas + "\",\"s\":\"Silas\",\"t\":1796803200,\"p\":1,\"sensors\":[],\"m\":false}").c_str(), gNow);
  CHECK_TEXT(chargerJson(), off);

  // The first report that tells of a charger makes it known, also with nothing read and no voltage
  // in it.
  freshServer();
  const uint8_t entries = gClientMetadataCount;
  chargerDay(1, nothing, kLinkIsDown);
  CHECK(gClientMetadataCount == entries + 1);  // Silas, with a voltage
  CHECK_TEXT(chargerJson(), "{\"at\":1796457600}");
  const auto second = [](const std::string &chg) {
    dailyHandled((std::string("{\"c\":\"") + kSecondClient + "\",\"s\":\"Farm\",\"t\":1796457600,\"p\":0,\"solar\":{" + kLinkIsDown +
                  (chg.empty() ? "" : ",\"chg\":" + chg) + "},\"sensors\":[],\"m\":false}").c_str(), gNow);
  };
  second(nothing);
  CHECK(findClientMetadata(kSecondClient) != nullptr && gClientMetadataCount == entries + 2);
  CHECK_TEXT(chargerJson(kSecondClient), "{\"at\":1796457600}");
  second("{\"flt\":[0,1,0],\"fltp\":1}");
  CHECK_TEXT(chargerJson(kSecondClient), "{\"at\":1796457600,\"flt\":\"short circuit on LOAD\",\"al\":1,\"fltp\":1}");

  // After a restart of the server nothing was heard of a charger, until the client tells of it again.
  freshServer();
  const std::string day = "{\"ls\":1,\"lvd\":11.12,\"flt\":[0,0,1],\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":24}";
  chargerDay(1, day);
  CHECK(!chargerJson().empty());
  saveClientMetadataCache();
  loseRam({});
  loadClientMetadataCache();
  CHECK_TEXT(chargerJson(), "");
  chargerDay(2, nothing, kLinkIsDown);
  CHECK_TEXT(chargerJson(), "{\"at\":1796544000}");
  // One from before that report, which was held up on its way, shows that there is a charger, and
  // nothing of how it is: the report that said nothing of it is the newer word.
  chargerReport(kDay0 + kDaySec + 3600, 2 * kDaySec + 600, day);
  CHECK_TEXT(chargerJson(), "{\"at\":1796544000}");
  chargerDay(3, day);
  CHECK_TEXT(chargerJson(), "{\"at\":1796630400,\"ls\":1,\"lvd\":11.12,\"flt\":\"\",\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":24}");
  // And where an alarm of a fault is the first that it hears, there may be other faults.
  saveClientMetadataCache();
  loseRam({});
  loadClientMetadataCache();
  chargerAlarm(3 * kDaySec + 3600, "charger_fault", ",\"flt\":[0,1,0]");
  CHECK_TEXT(chargerJson(), "{\"at\":1796634000,\"flt\":\"short circuit on LOAD\",\"al\":1,\"fltp\":1}");
  chargerDay(4, nothing, kLinkIsDown);
  CHECK_TEXT(chargerJson(), "{\"at\":1796716800}");
  remove(hostPath(kMetadataFile).c_str());
}

// A daily report whose solar block has no "chg" says nothing of the charger. (The review's nineteenth
// round: it hid what the server had of the charger from then on, as a report with an empty "chg" does,
// by which the client could read nothing.) It comes of a client's firmware of before these readings, of
// a client that had no memory for the charger's part and holds its day over to the next report, or of a
// client that went by its device label where that spells another client's id. None of them says that
// the charger could not be read: what the server has stays as it is, on the site page and in what is
// owed, each part by its own time, and the next report with the part is taken as it would have been.
static void testChargerReportWithoutItsPart() {
  static const char *const kLinkIsDown = "\"commOk\":0,\"scInit\":1,\"scOkEver\":1";
  const std::string day = "{\"ls\":1,\"lvd\":11.5,\"flt\":[0,2,0],\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":24}";
  const std::string rest = "\"flt\":\"overload on LOAD\",\"al\":1,\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":24}";
  const std::string next = "{\"ls\":1,\"lvd\":11.4,\"flt\":[0,0,0],\"ai\":170,\"aih\":48,\"ao\":36,\"aoh\":48}";

  // The day of a report with the part, a warning an hour later whose email is refused, and then reports
  // without the part: the next day's, one without a time, one of before, and the next day's a second
  // time. With them and without, the page, what is owed and the texts are the same.
  std::string pages[2], texts[2];
  for (const bool between : {false, true}) {
    std::string &page = pages[between ? 1 : 0], &told = texts[between ? 1 : 0];
    freshServer();
    chargerDay(1, day);
    CHECK_TEXT(chargerJson(), "{\"at\":1796457600,\"ls\":1,\"lvd\":11.5," + rest);
    gCardRefusing = "battery";
    chargerAlarm(kDaySec + 3600, "load_cut_near", ",\"lvd\":11.5");
    const std::string warned = "{\"at\":1796461200,\"ls\":1,\"cut\":1,\"lvd\":11.5," + rest;
    CHECK_TEXT(chargerJson(), warned);
    CHECK_TEXT(chargerOwed(), "load_cut_near:e");
    if (between) {
      const uint8_t entries = gClientMetadataCount;
      chargerDay(2, "");
      CHECK_TEXT(chargerJson(), warned);
      chargerReport(0, 2 * kDaySec + 600, "", kLinkIsDown);
      CHECK_TEXT(chargerJson(), warned);
      chargerReport(kDay0 + 3600, 2 * kDaySec + 900, "");
      CHECK_TEXT(chargerJson(), warned);
      chargerDay(2, "");
      chargerReport(kDay0 + 2 * kDaySec, 2 * kDaySec + 1200, "", "\"commOk\":0,\"scInit\":0");
      CHECK_TEXT(chargerJson(), warned);
      CHECK_TEXT(chargerOwed(), "load_cut_near:e");
      CHECK(gClientMetadataCount == entries);
    }
    page = chargerJson() + "|" + chargerOwed();
    gCardRefusing.clear();
    gNow = (double)kDay0 + 2 * kDaySec + 1300.0;
    passesAfter(300000);
    told = newTexts();
    CHECK_TEXT(told, kNearText);
    page += "|" + chargerJson() + "|" + chargerOwed();
    // The all-clear, and the warning again: news, as nothing in between said that it was not over.
    chargerAlarm(2 * kDaySec + 7200, "load_cut_clear", ",\"lvd\":11.5");
    if (between) {
      chargerReport(kDay0 + 2 * kDaySec + 9000, 2 * kDaySec + 9000, "");
    }
    chargerAlarm(2 * kDaySec + 10800, "load_cut_near", ",\"lvd\":11.5");
    told += newTexts();
    page += "|" + chargerJson();
    chargerDay(3, next);
    page += "|" + chargerJson();
    CHECK_TEXT(chargerJson(), "{\"at\":1796630400,\"ls\":1,\"lvd\":11.4,\"flt\":\"\",\"ai\":170,\"aih\":48,\"ao\":36,\"aoh\":48}");
  }
  CHECK_TEXT(pages[1], pages[0]);
  CHECK_TEXT(texts[1], texts[0]);
  CHECK_TEXT(texts[0], std::string(kNearText) + "Silas: battery 11.7V, clear of the solar charger's LOAD cut-off at 11.5V again.\n" + kNearText);

  // A client that never got its device id sends its reports under its label. Where that spells another
  // client's id, the server takes them for that client's. They have nothing of the charger (the client
  // writes none under a label), and that client's charger stays as its own reports have it.
  freshServer();
  const char *const kOwn = "\"bv\":12.9,\"av\":0.3", *const kOther = "\"bv\":13.4,\"av\":0.1";
  chargerReport(kDay0 + kDaySec, kDaySec + 30, day, kOwn, kSecondClient);
  const std::string own = chargerJson(kSecondClient);
  CHECK_TEXT(own, "{\"at\":1796457600,\"ls\":1,\"lvd\":11.5," + rest);
  for (uint32_t hour = 1; hour <= 20; ++hour) {
    chargerReport(kDay0 + kDaySec + hour * 3600, kDaySec + hour * 3600 + 30, "", kOther, kSecondClient);
    CHECK_TEXT(chargerJson(kSecondClient), own);
  }
  chargerReport(kDay0 + 2 * kDaySec, 2 * kDaySec + 30, next, kOwn, kSecondClient);
  const std::string ownNext = "{\"at\":1796544000,\"ls\":1,\"lvd\":11.4,\"flt\":\"\",\"ai\":170,\"aih\":48,\"ao\":36,\"aoh\":48}";
  CHECK_TEXT(chargerJson(kSecondClient), ownNext);
  chargerReport(kDay0 + 2 * kDaySec + 3600, 2 * kDaySec + 3630, "", kOther, kSecondClient);
  CHECK_TEXT(chargerJson(kSecondClient), ownNext);
  CHECK_TEXT(chargerJson(), "");  // and Silas, of which nothing was heard, has none

  // Of a client that never told of a charger there is nothing to say: the entry that its daily report
  // makes, for the time of its word on the signal (noteClientSignal()), has nothing of one, however
  // many of its reports come.
  freshServer();
  const uint8_t entries = gClientMetadataCount;
  for (uint32_t d = 1; d <= 3; ++d) {
    chargerDay(d, "", d == 2 ? kLinkIsDown : kOwn);
    CHECK(gClientMetadataCount == entries + 1);
    CHECK_TEXT(chargerJson(), "");
  }

  // Such reports take no place among those that the server knows again when they come a second time
  // (panelday::ReportsTaken, the last 32 of them). After as many, a report without a time of its own
  // is still the one that it was when its note comes again, and no newer word; and one of them that
  // comes again is as little a word as it was.
  freshServer();
  chargerReport(0, kDaySec, day);
  const std::string once = chargerJson();
  CHECK_TEXT(once, "{\"at\":1796457600,\"ls\":1,\"lvd\":11.5," + rest);
  for (uint32_t i = 1; i <= panelday::REPORTS_TAKEN_MAX; ++i) {
    chargerReport(kDay0 + kDaySec + 60 * i, kDaySec + 60 * i + 30, "");
    chargerReport(kDay0 + kDaySec + 60 * i, kDaySec + 60 * i + 45, "");
  }
  chargerReport(0, kDaySec + 4000, day);
  CHECK_TEXT(chargerJson(), once);

  // The first that a server hears of a client after its restart, where the client held its charger's
  // day over: nothing of a charger. A report from before it that comes later is then the newest word
  // that there is. (After one with an empty part it is the older one: testChargerThatIsSilent().)
  freshServer();
  chargerDay(1, day);
  CHECK(!chargerJson().empty());
  saveClientMetadataCache();
  loseRam({});
  loadClientMetadataCache();
  CHECK_TEXT(chargerJson(), "");
  chargerDay(3, "");
  CHECK_TEXT(chargerJson(), "");
  chargerReport(kDay0 + 2 * kDaySec, 3 * kDaySec + 600, day);
  CHECK_TEXT(chargerJson(), "{\"at\":1796544000,\"ls\":1,\"lvd\":11.5," + rest);
  remove(hostPath(kMetadataFile).c_str());
}

// Notes that arrive after a newer one: whether an alarm is still told, and what the page has then.
static void testChargerLateNotes() {
  const uint32_t before = kDaySec - 1800;  // half an hour before the report of day 1

  // The warning was held up on its way, and the report that overtook it could not read how LOAD
  // stands: nothing says otherwise, so it is told. The page goes by the report: LOAD not known.
  freshServer();
  chargerDay(1, "{\"lvd\":11.4,\"flt\":[0,0,0]}");
  chargerAlarm(before, "load_cut_near", ",\"lvd\":11.5", true, 1900);
  CHECK_TEXT(newTexts(), kNearText);
  CHECK_TEXT(chargerJson(), "{\"at\":1796457600,\"lvd\":11.4,\"flt\":\"\"}");
  // The report says that LOAD is on, and nothing near: not told, and the page stays as it is.
  freshServer();
  chargerDay(1, "{\"ls\":1,\"lvd\":11.4,\"flt\":[0,0,0]}");
  chargerAlarm(before, "load_cut_near", ",\"lvd\":11.5", true, 1900);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), "{\"at\":1796457600,\"ls\":1,\"lvd\":11.4,\"flt\":\"\"}");

  // LOAD on again after the battery's cut-off, and then off for a fault: the late alarm of the first is not
  // told, also where a newer report has LOAD on by then.
  for (bool on : {false, true}) {
    freshServer();
    chargerDay(1, "{\"ls\":4,\"lvd\":11.5,\"flt\":[0,1,0]}");
    if (on) {
      chargerDay(2, "{\"ls\":1,\"lvd\":11.5,\"flt\":[0,0,0]}");
    }
    chargerAlarm(before, "load_on", ",\"lvd\":11.5", true, on ? kDaySec + 1900 : 1900);
    CHECK_TEXT(newTexts(), "");
    CHECK(gSerial.find(kNotToldLine) != std::string::npos);
    // One of after it is.
    chargerAlarm(kDaySec + 60, "load_on", ",\"lvd\":11.5", true, on ? kDaySec + 60 : 60);
    CHECK_TEXT(newTexts(), "Silas: the solar charger's LOAD output is on again (battery 11.7V).\n");
  }

  // A fault: the report has the faults of the time up to it. Told where that one is among them, or
  // where the report could not read them, or not all of them; not told where the report says that
  // there were none, or others alone.
  freshServer();
  chargerDay(1, "{\"ls\":1,\"flt\":[0,1,0]}");
  chargerAlarm(before, "charger_fault", ",\"flt\":[0,1,0]", true, 1900);
  CHECK_TEXT(newTexts(), "Silas: the solar charger reports: short circuit on LOAD (battery 11.7V).\n");
  freshServer();
  chargerDay(1, "{\"ls\":1}");
  chargerAlarm(before, "charger_fault", ",\"flt\":[0,1,0]", true, 1900);
  CHECK_TEXT(newTexts(), "Silas: the solar charger reports: short circuit on LOAD (battery 11.7V).\n");
  CHECK_TEXT(chargerJson(), "{\"at\":1796457600,\"ls\":1}");
  freshServer();
  chargerDay(1, "{\"ls\":1,\"flt\":[0,2,0],\"fltp\":1}");
  chargerAlarm(before, "charger_fault", ",\"flt\":[0,1,0]", true, 1900);
  CHECK_TEXT(newTexts(), "Silas: the solar charger reports: short circuit on LOAD (battery 11.7V).\n");
  CHECK_TEXT(chargerJson(), "{\"at\":1796457600,\"ls\":1,\"flt\":\"overload on LOAD\",\"al\":1,\"fltp\":1}");
  freshServer();
  chargerDay(1, "{\"ls\":1,\"flt\":[0,2,0]}");
  chargerAlarm(before, "charger_fault", ",\"flt\":[0,1,0]", true, 1900);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), "{\"at\":1796457600,\"ls\":1,\"flt\":\"overload on LOAD\",\"al\":1}");
  freshServer();
  chargerDay(1, "{\"ls\":1,\"flt\":[0,0,0]}");
  chargerAlarm(before, "charger_fault", ",\"flt\":[0,1,0]", true, 1900);
  CHECK_TEXT(newTexts(), "");
  CHECK_TEXT(chargerJson(), "{\"at\":1796457600,\"ls\":1,\"flt\":\"\"}");

  // The report comes after an alarm that is newer than it: LOAD, its cut-off and the alarm's fault
  // stay the alarms', beside what only the report has.
  freshServer();
  chargerAlarm(kDaySec + 5, "load_cut", ",\"lvd\":11.5");
  chargerAlarm(kDaySec + 6, "charger_fault", ",\"flt\":[0,1,0]");
  chargerDay(1, "{\"ls\":1,\"cut\":1,\"lvd\":11.4,\"flt\":[0,2,0],\"th\":23}");
  CHECK_TEXT(chargerJson(), "{\"at\":1796457606,\"ls\":3,\"cut\":2,\"lvd\":11.5,\"flt\":\"short circuit on LOAD, overload on LOAD\",\"al\":1,\"th\":23}");
}

// A report's `t` is cut to the minute, and "at" of its solar block has the second (from v2.5.0 on): so an
// alarm of that minute is from before the report or after it.
static void testChargerReportToTheSecond() {
  const uint32_t minute = kDaySec, made = minute + 40;
  const std::string on = "{\"ls\":1,\"lvd\":11.4,\"flt\":[0,0,0]}";
  const auto report = [&](const std::string &chg, const std::string &at) {
    chargerReport(kDay0 + minute, made + 5, chg, ("\"bv\":12.9,\"av\":0.3" + (at.empty() ? "" : ",\"at\":" + at)).c_str());
  };
  const std::string second = std::to_string(kDay0 + made);
  // By the time that the report has: to the second, or (an older client's, or none that is a number) `t`.
  for (const std::string &at : {second, std::string(), std::string("\"soon\""), std::string("null")}) {
    const bool exact = at == second;
    const std::string reported = "{\"at\":" + std::to_string(kDay0 + (exact ? made : minute));
    const std::string fine = reported + ",\"ls\":1,\"lvd\":11.4,\"flt\":\"\"}";
    for (const bool late : {false, true}) {  // which of the two notes comes first
      // Half a minute before the report: it is what the report says that stands, and an alarm that
      // comes after it is not told. By `t`, the alarm seems to be the newer one.
      freshServer();
      if (late) report(on, at);
      chargerAlarm(minute + 10, "load_cut_near", ",\"lvd\":11.5", true, 60);
      if (!late) report(on, at);
      CHECK_TEXT(newTexts(), late && exact ? "" : kNearText);
      CHECK_TEXT(chargerJson(), exact ? fine : "{\"at\":1796457610,\"ls\":1,\"cut\":1,\"lvd\":11.5,\"flt\":\"\"}");
      freshServer();
      if (late) report(on, at);
      chargerAlarm(minute + 10, "charger_fault", ",\"flt\":[0,1,0]", true, 60);
      if (!late) report(on, at);
      CHECK_TEXT(newTexts(), late && exact ? "" : kChargerFault);
      CHECK_TEXT(chargerJson(), exact ? fine : "{\"at\":1796457610,\"ls\":1,\"lvd\":11.4,\"flt\":\"short circuit on LOAD\",\"al\":1}");
      // A report by which nothing could be read of the charger, too: LOAD is not known from then on.
      freshServer();
      if (late) report("{}", at);
      chargerAlarm(minute + 10, "load_cut_near", ",\"lvd\":11.5", true, 60);
      if (!late) report("{}", at);
      CHECK_TEXT(newTexts(), kNearText);
      CHECK_TEXT(chargerJson(), exact ? reported + "}" : "{\"at\":1796457610,\"ls\":1,\"cut\":1,\"lvd\":11.5}");
      // One without the charger's part has no word against the alarm, by either time.
      freshServer();
      if (late) report("", at);
      chargerAlarm(minute + 10, "load_cut_near", ",\"lvd\":11.5", true, 60);
      if (!late) report("", at);
      CHECK_TEXT(newTexts(), kNearText);
      CHECK_TEXT(chargerJson(), "{\"at\":1796457610,\"ls\":1,\"cut\":1,\"lvd\":11.5}");
      // Ten seconds after the report: the alarm's word stands, by either time.
      freshServer();
      if (late) report(on, at);
      chargerAlarm(minute + 50, "load_cut", ",\"lvd\":11.5", true, 60);
      if (!late) report(on, at);
      CHECK(gSms.size() == 1 && gEmails.size() == 1);
      CHECK_TEXT(chargerJson(), "{\"at\":1796457650,\"ls\":3,\"cut\":2,\"lvd\":11.5,\"flt\":\"\"}");
    }
  }
  // That time is the charger's alone: the panel's day goes by `t`, as before.
  freshServer();
  chargerReport(kDay0 + minute, made + 5, on,
                ("\"bv\":12.9,\"av\":0.3,\"at\":" + second + ",\"panel\":{\"seen\":1440,\"sun\":400,\"vMax\":19.2,\"wMax\":54.9}").c_str());
  CHECK_TEXT(chargerJson(), "{\"at\":1796457640,\"ls\":1,\"lvd\":11.4,\"flt\":\"\"}");
  const std::string page = pageJson(kSilas);
  CHECK(page.find("\"at\":1796457600,\"day\":1796457600,\"sun\":400") != std::string::npos);
}

// A daily report that reaches the server a second time, in a note with another time at Notehub
// (panelday::ReportsTaken). One from a client whose clock is not set, or runs ahead, goes by the time
// of each note: the second is no newer word on the charger.
static void testChargerReportTwice() {
  const uint32_t yearsAhead = 2000000000UL;
  for (const uint32_t t : {(uint32_t)0, yearsAhead}) {
    const std::string first = "{\"ls\":1,\"lvd\":11.5,\"flt\":[0,0,0],\"ai\":70,\"aih\":24,\"ao\":17,\"aoh\":24}";
    const std::string second = "{\"ls\":1,\"lvd\":11.6,\"flt\":[0,0,0],\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":24,\"th\":23}";
    freshServer();
    chargerReport(t, kDaySec, first);
    chargerReport(t, 2 * kDaySec, second);
    const std::string told = "{\"at\":1796544000,\"ls\":1,\"lvd\":11.6,\"flt\":\"\",\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":24,\"th\":23}";
    CHECK_TEXT(chargerJson(), told);
    // The last one again at once, and both again an hour and more later.
    chargerReport(t, 2 * kDaySec + 25, second);
    chargerReport(t, 2 * kDaySec + 4000, second);
    chargerReport(t, 2 * kDaySec + 4100, first);
    CHECK_TEXT(chargerJson(), told);
    // LOAD went off and a fault came on since: they stay.
    chargerAlarm(2 * kDaySec + 7200, "load_cut", ",\"lvd\":11.5");
    chargerAlarm(2 * kDaySec + 7201, "charger_fault", ",\"flt\":[0,2,0]");
    const std::string off = "{\"at\":1796551201,\"ls\":3,\"cut\":2,\"lvd\":11.5,\"flt\":\"overload on LOAD\",\"al\":1,"
                            "\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":24,\"th\":23}";
    CHECK_TEXT(chargerJson(), off);
    chargerReport(t, 2 * kDaySec + 7300, second);
    CHECK_TEXT(chargerJson(), off);
    // The next day's is another one.
    chargerReport(t, 3 * kDaySec, "{\"ls\":1,\"lvd\":11.6,\"flt\":[0,0,0],\"ai\":89,\"aih\":24,\"ao\":18,\"aoh\":24}");
    CHECK_TEXT(chargerJson(), "{\"at\":1796630400,\"ls\":1,\"lvd\":11.6,\"flt\":\"\",\"ai\":89,\"aih\":24,\"ao\":18,\"aoh\":24}");
    // And so is that of another client, with the same figures.
    chargerReport(t, 3 * kDaySec + 60, second, "\"bv\":12.9,\"av\":0.3", "dev:860000000000002");
    CHECK_TEXT(chargerJson("dev:860000000000002"), "{\"at\":1796630460,\"ls\":1,\"lvd\":11.6,\"flt\":\"\",\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":24,\"th\":23}");
  }
}

// ---------------------------------------------------------------------------------------------
// The log that a solar charger keeps of its own days (TankAlarm_ChargerLog.h)
// ---------------------------------------------------------------------------------------------
// Its notes come in the daily reports' file, and the daily email has a line of it after days without a
// daily report. (The records, the table of the logs, the requests and what the site page is answered are
// tested in tests/host/charger_log.)

// The charger's hourmeter as the report of day 0 is made.
static const uint32_t kLogHours0 = 20000;
// The record of the day before the report of day `day`: it ends an hour before the report. Its battery was
// between 12.0 V less a tenth for each day and 13.0 V and a tenth more for each, `day` + 10 Ah went into it
// and 20 Ah out of LOAD.
static std::string logRecord(int day) {
  chargerlog::Record r;
  memset(&r, 0, sizeof(r));
  const uint32_t hours = kLogHours0 + (uint32_t)day * 24 - 1;
  const auto raw = [](double v) { return (uint16_t)lround(v * 32768.0 / 100.0); };
  r.w[0] = (uint16_t)hours;
  r.w[1] = (uint16_t)((hours >> 16) & 0xFFu);
  r.w[3] = raw(12.0 - 0.1 * day);
  r.w[4] = raw(13.0 + 0.1 * day);
  r.w[5] = (uint16_t)(100 + 10 * day);
  r.w[6] = 200;
  char text[chargerlog::TEXT_LENGTH + 1];
  chargerlog::textOf(r, text);
  return text;
}
// A note's "log" with the records of the days `first` to `last`, each day at the place of its number, as
// the client sends it with the report of day `last`; `all`: as all that the log has. Where it is not that, the
// note names the client's last one before it, which was written at `before` (seconds after the report of day 0).
static std::string logJson(int first, int last, bool all, uint32_t before = 0) {
  uint32_t places = 0;
  std::string records;
  for (int day = first; day <= last; ++day) {
    places |= 1u << day;
    records += (records.empty() ? "\"" : ",\"") + logRecord(day) + "\"";
  }
  return "{\"h\":" + std::to_string(kLogHours0 + (uint32_t)last * 24) + ",\"ago\":0" +
         (all ? ",\"all\":1" : ",\"prev\":" + std::to_string(kDay0 + before)) + ",\"n\":" + std::to_string(places) +
         ",\"b\":[" + records + "]}";
}
// The note, with `more` in it, written at `at` (seconds after the report of day 0).
static void logNote(const std::string &log, uint32_t at, const char *uid = kSilas, const char *more = "",
                    const char *type = "chglog") {
  const std::string json = std::string("{\"c\":\"") + uid + "\",\"s\":\"Silas\",\"y\":\"" + type +
                           "\",\"t\":" + std::to_string(kDay0 + at) + ",\"p\":8,\"m\":true,\"log\":" + log + more +
                           ",\"_sv\":1,\"fv\":\"2.5.0\"}";
  if (gNow > 0.0) gNow = (double)kDay0 + at + 40.0;
  dailyNote(json.c_str(), (double)kDay0 + at + 30.0);
}
// Which days' records the server has of a client's log: "3 4 5", with "all" before them where that is all of it,
// and "none" of a client without an entry.
static std::string logDays(const char *uid = kSilas) {
  const ChargerLog *log = findChargerLog(uid);
  if (log == nullptr) return "none";
  PlainJsonDocument page;
  log->copy.writePage(page.to<JsonObject>());
  std::string text = page["whole"].as<bool>() ? "all" : "";
  JsonArrayConst days = page["days"];
  for (size_t i = days.size(); i-- > 0;) {
    text += (text.empty() ? "" : " ") + std::to_string((days[i]["h"].as<uint32_t>() + 1 - kLogHours0) / 24);
  }
  return text;
}

// A note of the log is no daily report: nothing of it is taken but the log and the firmware's version.
static void testChargerLogIsNoReport() {
  const char *const asReport =
      ",\"v\":12.9,\"vs\":\"mppt\",\"sig\":{\"bars\":2},\"link\":{\"gap\":90000},"
      "\"solar\":{\"bv\":12.9,\"av\":0.3,\"panel\":{\"seen\":1440,\"sun\":400,\"vMax\":19.2,\"wMax\":54.9},"
      "\"chg\":{\"ls\":3,\"cut\":2,\"lvd\":11.5,\"flt\":[0,2,0]}},\"sensors\":[]";
  for (const char *more : {"", asReport}) {
    freshServer();
    gNow = kDay0;
    logNote(logJson(1, 5, true), 5 * kDaySec, kSilas, more);
    CHECK_TEXT(logDays(), "all 1 2 3 4 5");
    CHECK(gFirmwareNotes == 1);
    CHECK(gClientMetadataCount == 0 && !gClientMetadataDirty && gPanelClientCount == 0 && gPanelWaiting.size() == 0);
    CHECK(gWrites == 0 && gEstimateWrites == 0 && gSmsTries == 0 && gEmailTries.empty() && gCardRequests == 0);
    CHECK_TEXT(pageJson(kSilas), "{}");
    CHECK(gRequests.empty());
    CHECK_TEXT(gSerial, std::string("Solar charger's log from ") + kSilas + ": taken\n");
    // The daily report that comes with it is taken as ever, whichever of the two is first.
    chargerDay(5, "{\"ls\":1,\"flt\":[0,0,0]}", "\"bv\":12.9,\"av\":0.3,\"panel\":{\"seen\":1440,\"sun\":400,\"vMax\":19.2,\"wMax\":54.9}");
    CHECK_TEXT(chargerJson(), "{\"at\":1796803200,\"ls\":1,\"flt\":\"\"}");
    CHECK(gPanelClientCount == 1 && panelOf(kSilas).strip.size() == 1 && gFirmwareNotes == 2);
    const std::string page = pageJson(kSilas);
    logNote(logJson(5, 5, false, 5 * kDaySec), 5 * kDaySec + 60, kSilas, more);
    CHECK_TEXT(logDays(), "all 1 2 3 4 5");
    CHECK_TEXT(pageJson(kSilas), page);
    CHECK_TEXT(chargerJson(), "{\"at\":1796803200,\"ls\":1,\"flt\":\"\"}");
    CHECK(gPanelClientCount == 1 && panelOf(kSilas).strip.size() == 1 && gSmsTries == 0 && gEmailTries.empty());
  }
  // Of an id that is no client's nothing is taken, nor of a note whose log is none.
  freshServer();
  gNow = kDay0;
  for (const char *uid : {"", "Silas", "dev:<b>"}) {
    logNote(logJson(1, 5, true), 5 * kDaySec, uid);
    CHECK_TEXT(logDays(uid), "none");
  }
  CHECK(gFirmwareNotes == 0 && gSerial.find("Solar charger's log") == std::string::npos);
  for (const char *log : {"null", "7", "[]", "{}", "{\"n\":1,\"b\":[]}", "{\"n\":1,\"b\":[\"AAAA\"]}"}) {
    gSerial.clear();
    logNote(log, 5 * kDaySec);
    CHECK_TEXT(logDays(), "");
    CHECK_TEXT(gSerial, std::string("Solar charger's log from ") + kSilas + ": not one that this server reads\n");
  }
  CHECK(gRequests.empty());

  // A server without this code, up to v2.4.0, takes such a note for the ninth part of a daily report: it
  // finds nothing in it. (The same code, for a note with another name.)
  freshServer();
  gNow = kDay0;
  logNote(logJson(1, 5, true), 5 * kDaySec, kSilas, "", "another");
  CHECK_TEXT(logDays(), "none");
  CHECK(gClientMetadataCount == 0 && gPanelClientCount == 0 && gPanelWaiting.size() == 0);
  CHECK(gWrites == 0 && gSmsTries == 0 && gEmailTries.empty() && gRequests.empty());
  CHECK_TEXT(pageJson(kSilas), "{}");
}

// A part of a log of which the server does not have the rest: it was started since the client sent that, or a
// note before this one did not come. It asks the client for all of it, once in 24 hours until it has it.
static void testChargerLogAskedForWhereAPartIsMissing() {
  const std::string asked = std::string(kSilas) + ": charger_log";
  freshServer();
  gNow = kDay0;
  logNote(logJson(1, 4, true), 4 * kDaySec);
  logNote(logJson(5, 5, false, 4 * kDaySec), 5 * kDaySec);
  CHECK_TEXT(logDays(), "all 1 2 3 4 5");
  CHECK(gRequests.empty());

  restartServer({kSilas});
  CHECK_TEXT(logDays(), "none");
  logNote(logJson(6, 6, false, 5 * kDaySec), 6 * kDaySec);
  CHECK_TEXT(logDays(), "6");
  CHECK(gRequests == std::vector<std::string>({asked}));
  CHECK(findChargerLog(kSilas)->open && findChargerLog(kSilas)->askedAt == kDay0 + 6 * kDaySec + 40);
  // Not again within 24 hours, whatever comes. (The report of the next day is made 24 hours later: the
  // moment is one of its own here.)
  logNote(logJson(6, 6, false, 6 * kDaySec), 6 * kDaySec + 3600);
  logNote(logJson(7, 7, false, 6 * kDaySec + 3600), 7 * kDaySec - 1);
  CHECK(gRequests.size() == 1);
  logNote(logJson(7, 7, false, 7 * kDaySec - 1), 7 * kDaySec);
  CHECK(gRequests.size() == 2);
  // What it asked for: it asks no more.
  logNote(logJson(1, 7, true), 7 * kDaySec + 7200);
  CHECK_TEXT(logDays(), "all 1 2 3 4 5 6 7");
  CHECK(!findChargerLog(kSilas)->open);
  logNote(logJson(8, 8, false, 7 * kDaySec + 7200), 8 * kDaySec + 7200);
  logNote(logJson(9, 9, false, 8 * kDaySec + 7200), 9 * kDaySec + 7200);
  CHECK(gRequests.size() == 2);
  CHECK_TEXT(logDays(), "all 1 2 3 4 5 6 7 8 9");
  // The note of day 10 is lost, and the next one shows it.
  logNote(logJson(11, 11, false, 10 * kDaySec + 7200), 11 * kDaySec + 7200);
  CHECK(gRequests.size() == 3);
  CHECK_TEXT(logDays(), "1 2 3 4 5 6 7 8 9 11");
  logNote(logJson(1, 11, true), 11 * kDaySec + 14400);
  CHECK_TEXT(logDays(), "all 1 2 3 4 5 6 7 8 9 10 11");

  // A whole log from before the server's start that comes after it: the server had days since, and has them no
  // more. The next note shows that too.
  restartServer({kSilas});
  logNote(logJson(1, 7, true), 7 * kDaySec + 7200);
  CHECK_TEXT(logDays(), "all 1 2 3 4 5 6 7");
  CHECK(gRequests.size() == 3);
  logNote(logJson(12, 12, false, 11 * kDaySec + 14400), 12 * kDaySec + 7200);
  CHECK(gRequests.size() == 4 && findChargerLog(kSilas)->open);
  CHECK_TEXT(logDays(), "1 2 3 4 5 6 7 12");

  // A request that did not go out is tried again at the next note.
  restartServer({kSilas});
  gRequests.clear();
  gRequestRefused = true;
  logNote(logJson(10, 10, false, 9 * kDaySec), 10 * kDaySec);
  CHECK(gRequests.empty() && !findChargerLog(kSilas)->open && findChargerLog(kSilas)->askedAt == 0);
  gRequestRefused = false;
  logNote(logJson(11, 11, false, 10 * kDaySec), 10 * kDaySec + 60);
  CHECK(gRequests.size() == 1 && findChargerLog(kSilas)->open);
  // The client has no log to send: that is an answer too, and the next part is asked about a day later.
  logNote("{\"no\":2}", 10 * kDaySec + 7200);
  CHECK(!findChargerLog(kSilas)->open && findChargerLog(kSilas)->copy.no() == chargerlog::NO_LOG_SILENT);
  CHECK_TEXT(logDays(), "10 11");

  // Without a clock the server does not ask: it could not tell when it did.
  restartServer({kSilas});
  gRequests.clear();
  gNow = 0.0;
  logNote(logJson(12, 12, false, 11 * kDaySec), 12 * kDaySec);
  CHECK_TEXT(logDays(), "12");
  CHECK(gRequests.empty());
  // Each client by itself.
  gNow = kDay0;
  logNote(logJson(12, 12, false, 12 * kDaySec), 12 * kDaySec + 60);
  logNote(logJson(12, 12, false, 11 * kDaySec), 12 * kDaySec + 70, "dev:860000000000002");
  CHECK(gRequests == std::vector<std::string>({asked, "dev:860000000000002: charger_log"}));
}

// A client that is removed takes its log along, also one of which the server has nothing else.
static void testChargerLogOfARemovedClient() {
  const char *const other = "dev:860000000000002";
  freshServer();
  gNow = kDay0;
  logNote(logJson(1, 5, true), 5 * kDaySec);
  logNote(logJson(2, 5, true), 5 * kDaySec, other);
  CHECK(!removeClientMetadata("dev:860000000000003"));
  CHECK(removeClientMetadata(kSilas));
  CHECK_TEXT(logDays(), "none");
  CHECK_TEXT(logDays(other), "all 2 3 4 5");
  CHECK(!removeClientMetadata(kSilas));
  chargerDay(5, "{\"ls\":1}");
  logNote(logJson(1, 5, true), 5 * kDaySec);
  CHECK(removeClientMetadata(kSilas));
  CHECK_TEXT(logDays(), "none");
  CHECK_TEXT(chargerJson(), "");
}

// What the daily email has from the chargers' logs at `now`.
static std::string logEmailLines(double now) {
  JsonDocument doc;
  addChargerLogsToDailyEmail(doc, now);
  std::string text;
  serializeJson(doc, text);
  return text;
}

static void testChargerLogInDailyEmail() {
  const char *const other = "dev:860000000000002";
  const auto line = [](const char *uid, const std::string &text) {
    return std::string("{\"client\":\"") + uid + "\",\"text\":\"" + text + "\"}";
  };
  // kDay0 is the 4th of December, 08:00 UTC.
  const std::string fourDays =
      "no daily report told of the solar charger between Dec 6 and Dec 10. By the charger's own log (4 days) the battery "
      "was between 11.40 and 13.60 V in that time, 58.0 Ah went into it and 80.0 Ah out of LOAD";
  const double sixth = (double)(kDay0 + 6 * kDaySec);

  // Reports of three days, then none for three, and the next one with the log.
  freshServer();
  for (int day = 0; day < 3; ++day) dailyReport(kSilas, "", kDay0 + (uint32_t)day * kDaySec, 700);
  logNote(logJson(0, 2, true), 2 * kDaySec);
  CHECK_TEXT(logEmailLines((double)(kDay0 + 2 * kDaySec) + 3600.0), "null");
  // While the client is away there is nothing to tell, whatever the log would say.
  CHECK_TEXT(logEmailLines((double)(kDay0 + 3 * kDaySec) + 3600.0), "null");
  dailyReport(kSilas, "", kDay0 + 6 * kDaySec, 700);
  CHECK_TEXT(logEmailLines(sixth + 3600.0), "null");  // the log has not come yet
  logNote(logJson(3, 6, false, 2 * kDaySec), 6 * kDaySec);
  CHECK_TEXT(logEmailLines(sixth + 3600.0), "{\"panels\":[" + line(kSilas, fourDays) + "]}");
  // On the clock of the server's settings, and without a clock.
  gConfig.dailyTzOffsetMinutes = -9 * 60;
  CHECK(logEmailLines(sixth + 3600.0).find("between Dec 5 and Dec 9.") != std::string::npos);
  gConfig.dailyTzOffsetMinutes = 0;
  CHECK_TEXT(logEmailLines(0.0), "{\"panels\":[" + line(kSilas, fourDays) + "]}");
  // A report of two days ago is no news.
  CHECK(logEmailLines(sixth + 48.0 * 3600.0) != "null");
  CHECK_TEXT(logEmailLines(sixth + 48.0 * 3600.0 + 1.0), "null");
  // The next report does not take it out of an email that comes after it.
  dailyReport(kSilas, "", kDay0 + 7 * kDaySec, 700);
  CHECK_TEXT(logEmailLines((double)(kDay0 + 7 * kDaySec) + 3600.0), "{\"panels\":[" + line(kSilas, fourDays) + "]}");
  CHECK_TEXT(logEmailLines((double)(kDay0 + 8 * kDaySec) + 3600.0), "null");

  // One report that did not come is a day of which nothing was told; with the site's name, by the server's
  // records of its sensors.
  freshServer();
  gSensorRecordCount = 1;
  strcpy(gSensorRecords[0].clientUid, kSilas);
  strcpy(gSensorRecords[0].site, "Silas");
  dailyReport(kSilas, "Silas", kDay0, 700);
  dailyReport(kSilas, "Silas", kDay0 + 2 * kDaySec, 700);
  logNote(logJson(1, 2, true), 2 * kDaySec);
  CHECK_TEXT(logEmailLines((double)(kDay0 + 2 * kDaySec) + 60.0),
             std::string("{\"panels\":[{\"client\":\"") + kSilas + "\",\"site\":\"Silas\",\"text\":\"no daily report told of "
             "the solar charger between Dec 4 and Dec 6. By the charger's own log (2 days) the battery was between 11.80 and "
             "13.20 V in that time, 23.0 Ah went into it and 40.0 Ah out of LOAD\"}]}");
  // The first report of a client has none before it, and a log alone, without a report, tells no line.
  freshServer();
  dailyReport(kSilas, "", kDay0 + 6 * kDaySec, 700);
  logNote(logJson(1, 6, true), 6 * kDaySec);
  logNote(logJson(1, 6, true), 6 * kDaySec, other);
  CHECK_TEXT(logEmailLines(sixth + 3600.0), "null");

  // In the email: after the lines of the panels, and it goes with them where the email has no room.
  freshServer();
  for (int day = 0; day < 3; ++day) {
    dailyReport(kSilas, "", kDay0 + (uint32_t)day * kDaySec, 700);
    dailyReport(other, "", kDay0 + (uint32_t)(day + 4) * kDaySec, day == 2 ? 0 : 700, 1440, day == 2 ? ",\"dark\":30" : "");
  }
  dailyReport(kSilas, "", kDay0 + 6 * kDaySec, 700);
  logNote(logJson(1, 6, true), 6 * kDaySec);
  const std::string lines = "\"panels\":[" + line(other, "no steady sun on the solar panel for 30 h (as of 8:00 AM UTC on Dec 10)") +
                            "," + line(kSilas, fourDays) + "]";
  char body[MAX_EMAIL_BUFFER];
  size_t full = 0;
  {
    JsonDocument doc;
    fillEmail(doc, 0);
    full = dailyEmailBody(doc, sixth + 3600.0, body, sizeof(body));
    CHECK(full > 0 && strstr(body, lines.c_str()) != nullptr);
  }
  for (const size_t pad : {(size_t)MAX_EMAIL_BUFFER - 1 - full, (size_t)MAX_EMAIL_BUFFER - full + 60}) {
    JsonDocument doc;
    fillEmail(doc, pad);
    CHECK(dailyEmailBody(doc, sixth + 3600.0, body, sizeof(body)) > 0);
    const bool fits = pad == (size_t)MAX_EMAIL_BUFFER - 1 - full;
    CHECK((strstr(body, lines.c_str()) != nullptr) == fits);
    CHECK((strstr(body, "\"panels\"") != nullptr) == fits);
    CHECK(strstr(body, "\"levelInches\":43.8") != nullptr);
  }
  // Nor does it cost the levels where the memory gives out on it: the email has all of the lines, or none.
  int withLines = 0;
  int withoutLines = 0;
  for (long left = 0; left < 200 && withLines < 3; ++left) {
    JsonDocument doc;
    fillEmail(doc, 0);
    heapLeft(left);
    const size_t len = dailyEmailBody(doc, sixth + 3600.0, body, sizeof(body));
    const long failed = gAlloc.failed;
    heapLeft(-1);
    CHECK(len > 0 && strstr(body, "\"levelInches\":43.8") != nullptr);
    CHECK((strstr(body, lines.c_str()) != nullptr) == (failed == 0));
    CHECK((strstr(body, "\"panels\"") != nullptr) == (failed == 0));
    ++(failed == 0 ? withLines : withoutLines);
  }
  CHECK(withLines == 3 && withoutLines > 3);
}

// The daily email `hours` after the report of day `day`, as sendDailyEmail() makes it: the days without a report
// that it tells of, as "Silas Dec 6 and Dec 10; ", and which other lines it has under "Solar panels:". `out`:
// whether the Notecard takes the email; `pad`: as fillEmail() has it.
static std::string outagesTold(int day, int hours, bool out = true, size_t pad = 0) {
  static char body[MAX_EMAIL_BUFFER];
  const double now = (double)(kDay0 + (uint32_t)day * kDaySec) + hours * 3600.0;
  JsonDocument doc;
  fillEmail(doc, pad);
  CHECK(dailyEmailBody(doc, now, body, sizeof(body)) > 0);
  gLastDailyEmailSentEpoch = 1.0;
  dailyEmailSent(doc, now, out);
  CHECK(gLastDailyEmailSentEpoch == (out ? now : 1.0));
  PlainJsonDocument sent;
  CHECK(!deserializeJson(sent, (const char *)body));
  std::string told;
  for (JsonObjectConst line : sent["panels"].as<JsonArrayConst>()) {
    const std::string text = line["text"] | "";
    const char *const between = "no daily report told of the solar charger between ";
    told += strcmp(line["client"] | "", kSilas) == 0 ? "Silas " : "other ";
    // (A panel's line without its end, the time that it stands for.)
    told += (text.rfind(between, 0) == 0 ? text.substr(strlen(between), text.find(". By") - strlen(between))
                                         : text.substr(0, text.find(" (as of "))) + "; ";
  }
  return told;
}

// Days without a report are told of once: in the first daily email that goes out with the line.
static void testChargerLogLineComesOnce() {
  const char *const other = "dev:860000000000002";
  const auto backAfterThreeDays = [] {
    freshServer();
    for (int day = 0; day < 3; ++day) dailyReport(kSilas, "", kDay0 + (uint32_t)day * kDaySec, 700);
    dailyReport(kSilas, "", kDay0 + 6 * kDaySec, 700);
    logNote(logJson(0, 6, true), 6 * kDaySec);
  };
  // The client is back for one report, and silent again: the day after, that report is its newest still, and no
  // two days old.
  backAfterThreeDays();
  CHECK_TEXT(outagesTold(6, 1), "Silas Dec 6 and Dec 10; ");
  CHECK_TEXT(outagesTold(6, 2), "");
  CHECK_TEXT(outagesTold(6, 25), "");
  // A report from in between that comes late does not make it news again, ...
  dailyReport(kSilas, "", kDay0 + 4 * kDaySec, 700);
  CHECK_TEXT(outagesTold(6, 26), "");
  // ... but the next days without a report are.
  dailyReport(kSilas, "", kDay0 + 9 * kDaySec, 700);
  logNote(logJson(7, 9, false, 6 * kDaySec), 9 * kDaySec);
  CHECK_TEXT(outagesTold(9, 1), "Silas Dec 10 and Dec 13; ");
  CHECK_TEXT(outagesTold(9, 25), "");

  // An email that the Notecard did not take told nobody: the next one has the line.
  backAfterThreeDays();
  CHECK_TEXT(outagesTold(6, 1, false), "Silas Dec 6 and Dec 10; ");
  CHECK_TEXT(outagesTold(6, 25), "Silas Dec 6 and Dec 10; ");
  CHECK_TEXT(outagesTold(6, 26), "");
  // Nor did one that had no room for the panels' lines.
  backAfterThreeDays();
  CHECK_TEXT(outagesTold(6, 1, true, MAX_EMAIL_BUFFER - 300), "");
  CHECK_TEXT(outagesTold(6, 25), "Silas Dec 6 and Dec 10; ");
  CHECK_TEXT(outagesTold(6, 26), "");
  // ... also where the client's next report is there by then, or comes before the log.
  backAfterThreeDays();
  CHECK_TEXT(outagesTold(6, 1, false), "Silas Dec 6 and Dec 10; ");
  dailyReport(kSilas, "", kDay0 + 7 * kDaySec, 700);
  CHECK_TEXT(outagesTold(7, 1), "Silas Dec 6 and Dec 10; ");
  CHECK_TEXT(outagesTold(7, 2), "");
  freshServer();
  dailyReport(kSilas, "", kDay0 + 2 * kDaySec, 700);
  dailyReport(kSilas, "", kDay0 + 6 * kDaySec, 700);
  CHECK_TEXT(outagesTold(6, 1), "");
  dailyReport(kSilas, "", kDay0 + 7 * kDaySec, 700);
  logNote(logJson(0, 7, true), 7 * kDaySec);
  CHECK_TEXT(outagesTold(7, 1), "Silas Dec 6 and Dec 10; ");
  dailyReport(kSilas, "", kDay0 + 8 * kDaySec, 700);
  CHECK_TEXT(outagesTold(7, 25), "");
  // Two such times within two days, each with a day of the log in it, are told in one email, and once too.
  freshServer();
  for (const uint32_t hours : {24, 61, 98}) dailyReport(kSilas, "", kDay0 + hours * 3600, 700);
  logNote(logJson(0, 4, true), 98 * 3600);
  CHECK_TEXT(outagesTold(4, 3), "Silas Dec 5 and Dec 6; Silas Dec 6 and Dec 8; ");
  CHECK_TEXT(outagesTold(4, 4), "");
  // Each has its own first email where the log's days of one come later than those of the other, whichever of the
  // two that is, and an email that did not go out told nobody of either.
  for (const bool laterFirst : {true, false}) {
    for (const bool out : {true, false}) {
      const char *const later = "Silas Dec 6 and Dec 8; ", *const earlier = "Silas Dec 5 and Dec 6; ";
      freshServer();
      for (const uint32_t hours : {24, 61, 98}) dailyReport(kSilas, "", kDay0 + hours * 3600, 700);
      laterFirst ? logNote(logJson(3, 4, true), 98 * 3600) : logNote(logJson(1, 2, true), 50 * 3600);
      CHECK_TEXT(outagesTold(4, 3), laterFirst ? later : earlier);
      CHECK_TEXT(outagesTold(4, 4), "");
      logNote(logJson(0, 4, true), 100 * 3600 + 1800);
      CHECK_TEXT(outagesTold(4, 5, out), laterFirst ? earlier : later);
      CHECK_TEXT(outagesTold(4, 6), out ? "" : laterFirst ? earlier : later);
      CHECK_TEXT(outagesTold(4, 7), "");
      CHECK_TEXT(outagesTold(4, 25), "");
    }
  }
  // So has one that shows only when a report from before it comes late.
  freshServer();
  for (const uint32_t hours : {61, 98}) dailyReport(kSilas, "", kDay0 + hours * 3600, 700);
  logNote(logJson(0, 4, true), 98 * 3600);
  CHECK_TEXT(outagesTold(4, 3), "Silas Dec 6 and Dec 8; ");
  dailyReport(kSilas, "", kDay0 + 24 * 3600, 700);
  CHECK_TEXT(outagesTold(4, 4), "Silas Dec 5 and Dec 6; ");
  CHECK_TEXT(outagesTold(4, 5), "");
  // The server has as many days of the client as it keeps.
  freshServer();
  for (int day = 0; day < 20; ++day) dailyReport(kSilas, "", kDay0 + (uint32_t)day * kDaySec, 700);
  dailyReport(kSilas, "", kDay0 + 23 * kDaySec, 700);
  logNote(logJson(0, 23, true), 23 * kDaySec);
  CHECK(findPanelClient(kSilas)->panel.strip.size() == panelday::STRIP_DAYS);
  CHECK_TEXT(outagesTold(23, 1), "Silas Dec 23 and Dec 27; ");
  // What was in an email that did not go out does not count as told with the next one that does.
  backAfterThreeDays();
  CHECK_TEXT(outagesTold(6, 1, false), "Silas Dec 6 and Dec 10; ");
  dailyReport(kSilas, "", kDay0 + 7 * kDaySec, 0, 1440, ",\"dark\":30");
  logNote(logJson(0, 0, true), 7 * kDaySec);
  CHECK_TEXT(outagesTold(7, 1), "Silas no steady sun on the solar panel for 30 h; ");
  logNote(logJson(0, 7, true), 7 * kDaySec + 7200);
  CHECK_TEXT(outagesTold(7, 3), "Silas no steady sun on the solar panel for 30 h; Silas Dec 6 and Dec 10; ");
  CHECK_TEXT(outagesTold(7, 4), "Silas no steady sun on the solar panel for 30 h; ");

  // Each client by itself, beside the lines of the panels.
  backAfterThreeDays();
  dailyReport(other, "", kDay0 + 5 * kDaySec, 700);
  CHECK_TEXT(outagesTold(6, 1), "Silas Dec 6 and Dec 10; ");
  dailyReport(other, "", kDay0 + 7 * kDaySec, 0, 1440, ",\"dark\":30");
  logNote(logJson(1, 7, true), 7 * kDaySec, other);
  CHECK_TEXT(outagesTold(7, 1), "other no steady sun on the solar panel for 30 h; other Dec 9 and Dec 11; ");
  // An email without a line of a client's log leaves its mark as it is.
  CHECK_TEXT(outagesTold(7, 2), "other no steady sun on the solar panel for 30 h; ");
  CHECK_TEXT(outagesTold(7, 25), "other no steady sun on the solar panel for 30 h; ");
}

int main() {
  const char *const tmp = getenv("TMPDIR");
  snprintf(gDir, sizeof(gDir), "%s/panelharnessXXXXXX", (tmp != nullptr && tmp[0] != '\0') ? tmp : "/tmp");
  if (mkdtemp(gDir) == nullptr) {
    printf("no folder for the files\n");
    return 2;
  }
  // As the sketch starts, the file of panel days is still to be taken up, no try has been made
  // and the table is empty. (freshServer() and loseRam() set these for the cases below, so the
  // sketch's own first values are looked at here.)
  CHECK(!gPanelDaysTaken && gPanelDaysLoadTries == 0 && gPanelClientCount == 0 && !gPanelDaysDirty);
  CHECK(gPanelWaiting.size() == 0 && gPanelWaiting.dropped() == 0 && gPanelDaysLackUntil == 0);
  testDarkAlarm();
  testAlarmWeather();
  testAlarmWithoutText();
  testAlarmOddNotes();
  testPanelAlarmOwnLimit();
  testSystemAlarmsEachTold();
  testPowerAlarmWords();
  testPanelAlarmRules();
  testOldNoteAfterNewerWord();
  testDailyReport();
  testAlarmSeenInDailyReport();
  testAlarmNoteBeforeReportOfItsMinute();
  testDroppingOut();
  testOwedAlertEmail();
  testOwedAlertKeepsItsId();
  testOwedAlertWaitsForServerUid();
  testWatchdogKickedAfterAlertEmail();
  testOwedAlertOwnTime();
  testContactsRead();
  testEmailAlertResult();
  testEmailAlertList();
  testSignalOfALateReport();
  testEmailAlertId();
  testEmailRecipients();
  testEmailLines();
  testEmailLinesSayWhen();
  testPageOfClientWithoutSensors();
  testClientListEnd();
  testFileAndRestart();
  testRemovedClient();
  testWriteFailsAndRetries();
  testOutOfMemory();
  testNoBuffer();
  testFullTable();
  testFileNotReadYet();
  testPanelDaysStoreRules();
  testEstimatesStoreRules();
  testStartedAnewOverRestart();
  testEstimatesWaitForUnreadSettings();
  testEstimateSettingsWaitWhileUnread();
  testRemovedWhileEstimatesUnread();
  testEstimateSavesAtOnce();
  testEstimateSaveRoundsToTheHalfHour();
  testEstimateSaveWithClientClockAhead();
  testEstimateOnlyEntryTakesItsFirstDay();
  testHeldOverDayAfterCountChange();
  testLateReadAsFirst();
  testTooManyWait();
  testLateReadIntoFullTable();
  testFileWithMoreLinesThanTheTable();
  testSameAgeGivesWayById();
  testAlarmNoteAheadOfTheReportsThatWait();
  testMoreWaitedThanCan();
  testRemovalAnswer();
  testAlarmWithoutPanelVoltage();
  testOldAlarmWritesNothing();
  testDayOfNoClient();
  testRemovalFromFullTableNotReadYet();
  testOldDayAfterAlarmNotes();
  testOwedEmailRefusedAgainAndAgain();
  testOwedEmailsTakeTurns();
  testOwedEmailsTakeTurnsAtRandom();
  testVerdictEndsBeforeItsEmail();
  testLabelFromSettings();
  testShadedHoursOnServerClock();
  testTwoShadesHeldOverRestart();
  testTwoShadesKeptApartOverRestart();
  testEachShadowItsOwnShoulderOverRestart();
  testShadeHeldOverRestart();
  testVerifierSnowFortnight();
  testFileWithProfiles();
  testNoProfileAtTheNotesTime();
  testBatterySettingsFromSettings();
  testBatteryEmailKinds();
  testVerdictAlertKeepsItsId();
  testVerdictAlertWaitsForServerUid();
  testBatteryEmailTurns();
  testBatteryAlertsFromReports();
  testVerifierMarginFlap();
  testVerifierBackupAtDisconnect();
  testVerifierWeakSnowFortnight();
  testVerifierBackupDaysWithTheMarginAlone();
  testVerifierBackupAtLowNights();
  testVerifierWeakRatedPowerChangedInSnow();
  testVerifierAddedPanel();
  testRaisedRatedPowerOverARestart();
  testVerifierWeakAtItsLine();
  testWeakOverHalfThenSnow();
  testWeakSaidBeforeAddedPanel();
  testFirstRatedPowerWithAddedPanel();
  testWeakWordsBesidePolls();
  testVerifierWeakEndsOnPollsWithoutProfile();
  testVerifierWeakHeldOnFullBatteryDays();
  testVerifierWeakBegunBesideAFullBattery();
  testVerifierBackupCapacityChangedAtDisconnect();
  testVerifierWeekThatShowsNothingOfTheUse();
  testVerifierMarginThroughBrokenCloud();
  testBatteryDailyEmailAndPage();
  testBatteryLinesOfLongestId();
  testConfigTooLargeAnswer();
  testBatterySizes();
  testLongestAlertWithId();
  testWordsOfTwoPanels();
  testReportMakesEmailsDue();
  testReportMakesEmailsDueAtRandom();
  testAddressesLongerThanTheBufferHolds();
  testOwedEmailWaitsForChangedSettings();
  testWaitingEmailHoldsNothingBack();
  testDailyEmailIdBackWithoutTheLines();
  testReportArrivesTwice();
  testReportOfADayNotTaken();
  testChargerAlarms();
  testChargerAlarmOwnLimit();
  testChargerAlarmsTwice();
  testChargerAlarmsWithATimeAgain();
  testChargerAlarmsWithoutATimeTwice();
  testChargerAlarmsOfOneRun();
  testChargerReportsInTheRunsOrder();
  testChargerRunsInTheirOrder();
  testChargerCutoffOfOneSecond();
  testChargerRunsAtRandom();
  testChargerAlarmsWithoutATimeTwiceAtRandom();
  testChargerAlarmsRefused();
  testChargerAlarmTwiceWhileOwed();
  testChargerAlarmsInAFullTable();
  testChargerAlarmsOwedAndNewer();
  testChargerFaultsEachByItself();
  testChargerAlarmsAreNewsAgain();
  testChargerWarningHeldBack();
  testChargerFaultHeldBack();
  testChargerEmailWaitsForServerUid();
  testChargerAlarmPasses();
  testChargerAlarmNamesItsNotesSite();
  testTextFailed();
  testChargerTextWhileTheContactsChange();
  testChargerTextToSomeNumbers();
  testChargerTextWithoutAnAnswer();
  testChargerEmailNamesEveryFault();
  testChargerInDailyReports();
  testClientListChargers();
  testChargerThatIsSilent();
  testChargerReportWithoutItsPart();
  testChargerLateNotes();
  testChargerReportToTheSecond();
  testChargerReportTwice();
  testChargerLogIsNoReport();
  testChargerLogAskedForWhereAPartIsMissing();
  testChargerLogOfARemovedClient();
  testChargerLogInDailyEmail();
  testChargerLogLineComesOnce();
  chargerLogsAtStart();
  CHECK(gOpenFiles == 0);
  remove(hostPath(kDaysFile).c_str());
  remove((hostPath(kDaysFile) + ".tmp").c_str());
  remove(hostPath(kContactsFile).c_str());
  rmdir(gDir);
  printf("panel server harness: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
