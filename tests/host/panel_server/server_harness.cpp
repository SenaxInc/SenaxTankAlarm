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
#include <string>
#include <vector>

#include <ArduinoJson.h>
#include "failing_alloc.h"
// A document on the harness's own memory, which never runs out.
typedef ArduinoJson::JsonDocument PlainJsonDocument;
// The documents of the lifted code, and of TankAlarm_PanelDay.h, take their memory from gAlloc.
#define JsonDocument TestJsonDocument
#include <TankAlarm_PanelDay.h>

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
#define MAX_EMAIL_BUFFER 700
#define FILESYSTEM_AVAILABLE
#define ARDUINO_OPTA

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
  bool idInBody = false;  // whether the body has an "id" at all (null or not)
};
static std::vector<Email> gEmails;
static uint8_t sendSmsAlert(const char *message, const char *alarmId = nullptr, const char *listKey = "smsAlertRecipients") {
  (void)alarmId;
  (void)listKey;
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
// error, not answered at all, or taken with its answer lost on the way back (CARD_LOST: the email
// goes out, and the sketch hears nothing of it). hub.get and card.version, which the server asks
// for its own device UID (learnServerUid()), give gHubDevice and gVersionDevice, where they answer
// without an error: an empty one is a Notecard that gives none.
struct J {
  std::string text;
  std::string file;
  std::string err;
  std::string name;    // a request's: "note.add", "hub.get", ...
  std::string device;  // a response's "device"
  J *body = nullptr;
};
enum CardReply { CARD_OK, CARD_ERR, CARD_SILENT, CARD_LOST };
static std::vector<CardReply> gCardReplies;  // for the next requests, in order; CARD_OK after them
static std::string gCardRefusing;  // a note whose body has this text is refused (CARD_ERR), always
static int gCardRequests = 0;
static int gNewRequestsToFail = 0;
static int gParsesToFail = 0;
static int gFileAddsToFail = 0;  // the next so many JAddStringToObject() have no memory for what they add
static int gBodyAddsToFail = 0;  // the next so many JAddItemToObject() have none for the item's name
static int gNotesMisfiled = 0;   // requests the Notecard took without an error that are no email: no file, or no body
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
static void JAddBoolToObject(J *, const char *, bool) {}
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
    if (gNewRequestsToFail > 0) {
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
    } else if (taken && req->file == "email.qo" && req->body != nullptr) {
      PlainJsonDocument note;  // the harness's own memory, not the lifted code's
      if (deserializeJson(note, req->body->text) == DeserializationError::Ok) {
        Email email;
        email.subject = note["subject"] | "";
        email.message = note["message"] | "";
        email.fileThen = fileText();
        email.to = note["to"] | "";
        email.id = note["id"] | "";
        email.idInBody = req->body->text.find("\"id\":") != std::string::npos;
        gEmails.push_back(email);
      }
    } else if (taken) {
      // A note without a file goes into the Notecard's default file, where the email route does
      // not look. One without a body is taken here as well: the worse of what the Notecard may do.
      ++gNotesMisfiled;
    }
    JDelete(req);
    if (reply == CARD_SILENT || reply == CARD_LOST) {
      return nullptr;
    }
    ++gLiveJ;
    J *rsp = new J;
    if (reply == CARD_ERR) {
      rsp->err = "card is busy {io}";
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
// shorter here than the sketch's.
struct ClientConfigSnapshot {
  char uid[48];
  char site[32];
  char payload[64];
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
static FILE *harnessFopen(const char *path, const char *mode) {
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
  ++gWrites;
  if (gWritesToFail > 0) {
    --gWritesToFail;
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
}

// The server as it is after a start with empty flash.
static void freshServer() {
  remove(hostPath(kDaysFile).c_str());
  remove((hostPath(kDaysFile) + ".tmp").c_str());
  memset(gClientMetadata, 0, sizeof(gClientMetadata));
  gClientMetadataCount = 0;
  gClientMetadataDirty = false;
  memset(gPanelClients, 0, sizeof(gPanelClients));
  gPanelClientCount = 0;
  memset((void *)&gPanelWaiting, 0, sizeof(gPanelWaiting));  // nothing waits: as the sketch starts
  memset((void *)&gPanelReportsTaken, 0, sizeof(gPanelReportsTaken));  // no report taken yet
  gPanelDaysTaken = false;
  gPanelDaysLoadTries = 0;
  gPanelDaysLoadMillis = 0;
  gPanelDaysLackUntil = 0;
  gPanelDaysDirty = false;
  gPanelDaysTryMillis = 0;
  gClientConfigCount = 0;
  gSensorRecordCount = 0;
  gSms.clear();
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
  gCardRequests = 0;
  strcpy(gServerUid, kServerUid);
  gHubDevice = kServerUid;
  gVersionDevice = kServerUid;
  gUidLookups = 0;
  gCardTrace.clear();
  gNewRequestsToFail = 0;
  gParsesToFail = 0;
  gFileAddsToFail = 0;
  gBodyAddsToFail = 0;
  gNotesMisfiled = 0;
  gExistsToFail = 0;
  gExistsAsked = 0;
  gTransmissions.clear();
  gPanelAlertRefused = false;
  gPanelAlertRefusedMillis = 0;
  gPanelAlertFirst = 0;
  gWritesToFail = 0;
  gWrites = 0;
  gMallocsToFail = 0;
  gMallocs = 0;
  noFaults();
  gOpens = 0;
  gStats = 0;
  sensorAlarms = 0;
  gFirmwareNotes = 0;
  mbedFS = &gMbedFsObject;
  heapLeft(-1);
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
  memset(gClientMetadata, 0, sizeof(gClientMetadata));
  gClientMetadataCount = 0;
  memset(gPanelClients, 0, sizeof(gPanelClients));
  gPanelClientCount = 0;
  memset((void *)&gPanelWaiting, 0, sizeof(gPanelWaiting));  // nothing waits: as the sketch starts
  memset((void *)&gPanelReportsTaken, 0, sizeof(gPanelReportsTaken));  // no report taken yet
  gPanelDaysTaken = false;
  gPanelDaysLoadTries = 0;
  gPanelDaysLoadMillis = 0;
  gPanelDaysLackUntil = 0;
  gPanelDaysDirty = false;
  gPanelDaysTryMillis = 0;
  gPanelAlertRefused = false;
  gPanelAlertRefusedMillis = 0;
  gPanelAlertFirst = 0;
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
static std::string emailLines(double now) {
  JsonDocument doc;
  addPanelsToDailyEmail(doc, now);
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
static const panelday::ClientPanel &panelOf(const char *uid) {
  static panelday::ClientPanel none;
  const PanelClient *held = findPanelClient(uid);
  return held ? held->panel : none;
}
// The hash of a report that the tests give notePanelDay() when they call it themselves, where
// handleDaily() gives the hash of the report's body: none of their reports reaches the server twice.
static const uint32_t kDirectReport = 0;
// The day that a report of dailyReport() carries, as the server keeps it.
static panelday::DayMark dayMark(uint32_t end, unsigned sunMin, unsigned seenMin = 1440) {
  panelday::DayMark mark;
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
             "Silas: no sun on the solar panel for 26 h: it read 0.3V at most (battery 12.6V). Check for snow, then "
             "its fuse, breaker and cable.");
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
  CHECK_TEXT(fileText(), "{\"c\":\"dev:860000000000001\",\"pd\":[1,0,26,1796371200,0,0]}\n");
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
             "Silas: no sun on the solar panel for 50 h: it read 10.4V at most (battery 12.2V). Part of it may have "
             "failed, or snow covers it.");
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
  CHECK_TEXT(fileText(), "{\"c\":\"dev:860000000000001\",\"pd\":[1,0,0,1796562000,0,0]}\n");
  CHECK_TEXT(pageJson(kSilas), "{\"pan\":{\"st\":\"none\",\"at\":1796562000}}");
  CHECK_TEXT(emailLines(gNow), "null");
}

// ---------------------------------------------------------------------------------------------
// Round 9: the panel's alarm has a five-minute limit of its own, apart from the one that the
// client's other system alarms share, as each tank alarm has its own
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
  // Another system alarm within five minutes of the battery's: held back by the limit that the two
  // share, text and email, as before.
  gNow = 1796371350.0;
  alarmNote(kPowerNote, 1796371320.0);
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
  // A solar alarm that is not the panel's ("low_battery" of the charger) goes by the shared limit.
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
  CHECK(fileText().find("\"pd\":[1,0,26,1796371200,0,0]") != std::string::npos);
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
  // ... and a battery alarm by the limit it shares with the others.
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
  CHECK_TEXT(fileText(), "{\"c\":\"dev:860000000000001\",\"pd\":[1,0,0,1796371200,0,0,1796371200,1437,612,192,549]}\n");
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
static const std::string kSilasHead = "{\"c\":\"dev:860000000000001\",\"pd\":[1,829,0,1797062400,";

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
  CHECK(fileText().rfind("{\"c\":\"dev:860000000000001\",\"pd\":[1,0,0,1797235200,0,", 0) == 0);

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
  // (owed, then the day that began the dropping out, then the first day)
  CHECK(fileText().find(",0,1797062400,1796371200,") != std::string::npos &&
        fileText().find(",1,1797062400,1796371200,") != std::string::npos);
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
    CHECK(text.find("{\"c\":\"dev:1\",\"pd\":[1,829,0,1797062400,0,") != std::string::npos);
    CHECK(text.find("{\"c\":\"dev:2\",\"pd\":[1,829,0,1797062400,1,") != std::string::npos);
    CHECK(text.find("{\"c\":\"dev:3\",\"pd\":[1,829,0,1797062400,1,") != std::string::npos);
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
    CHECK(text.find("{\"c\":\"dev:1\",\"pd\":[1,829,0,1797062400,1,") != std::string::npos);
    CHECK(text.find("{\"c\":\"dev:2\",\"pd\":[1,829,0,1797062400,0,") != std::string::npos);
    CHECK(text.find("{\"c\":\"dev:3\",\"pd\":[1,829,0,1797062400,0,") != std::string::npos);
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
  retryOwedPanelAlerts();  // dev:1 refused: the pause, and the turn is dev:2's
  CHECK(gCardRequests == 2 && gPanelAlertFirst == 1);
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
  retryOwedPanelAlerts();  // dev:1 refused: the turn is dev:2's
  CHECK(gCardRequests == 2 && gPanelAlertFirst == 1);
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
  CHECK(gCardRequests == 1 && gEmails.size() == 1 && panelOf("dev:2").owed == 0 && gPanelAlertFirst == 0);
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
  // Where a pass passes a client over and is refused at one after it, the turn goes to the client
  // after the refused one: the client passed over comes after the clients that the pass did not
  // reach. Here the pass after dev:2's report at 2 minutes passes dev:1 over and is refused at
  // dev:2, and the pass at 7 minutes begins with dev:3, then dev:1 and dev:2.
  freshServer();
  gMillis = 1000000;
  dropsBegun({"dev:1", "dev:2", "dev:3"});
  restartServer({});
  gMillis = 120000;
  gCardReplies = {CARD_ERR, CARD_ERR};
  dailyReport("dev:2", "", kDay0 + 9UL * kDaySec, 240);
  CHECK(gCardRequests == 2 && gEmails.empty() && gPanelAlertFirst == 2);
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
    CHECK(gCardRequests == 2 && gPanelAlertFirst == 1);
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
  CHECK(gCardRequests == 3 && gEmails.size() == 1 && gPanelAlertFirst == 2);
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
  // whether that place is before the turn, at it or after it: the next pass still begins with the
  // client after the refused one. Here dev:3's email is refused (the turn is dev:4's), and dev:21
  // takes the place of dev:1, dev:4 or dev:6, quiet for nine days.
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
    retryOwedPanelAlerts();  // dev:3 refused: the turn is dev:4's
    CHECK(gCardRequests == 2 && gPanelAlertFirst == 3);
    dailyReport("dev:21", "", kDay0 + 9UL * kDaySec, 829);
    CHECK(gPanelClientCount == 20 && findPanelClient("dev:21") == &gPanelClients[at]);
    CHECK(gPanelAlertFirst == 3);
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
  // Too large for the buffer: another try would not change that.
  setContacts(kContactsOne);
  const std::string huge(1100, 'x');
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

  // The note's request (the same round): note-c adds the file's name and the body to it, and
  // without memory for one of them the request goes without it, and nothing says so. Without
  // its file the Notecard takes the note into its default file, where no email route looks,
  // and answers without an error: the email counted as sent. Now such a request is not handed
  // over. The second try makes it anew.
  freshServer();
  for (int what = 0; what < 2; ++what) {
    int &toFail = what == 0 ? gFileAddsToFail : gBodyAddsToFail;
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
    gFileAddsToFail = 0;
    gBodyAddsToFail = 0;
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
    CHECK((strstr(body, "\"panels\":[{\"client\":\"dev:2\",\"text\":\"no steady sun on the solar panel for 30 h\"},"
                        "{\"client\":\"dev:3\"") != nullptr) == c.panels);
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
static bool samePanel(const panelday::ClientPanel &a, const panelday::ClientPanel &b) {
  if (a.saidAt != b.saidAt || a.darkHours != b.darkHours || a.usualSunMin != b.usualSunMin || a.dropAt != b.dropAt ||
      a.owed != b.owed || a.strip.size() != b.strip.size()) {
    return false;
  }
  for (uint8_t i = 0; i < a.strip.size(); ++i) {
    if (memcmp(&a.strip.at(i), &b.strip.at(i), sizeof(panelday::DayMark)) != 0) return false;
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
             "\"v\":12.9,\"ve\":1.79651883e9,\"tc\":0,\"pan\":{\"st\":\"ok\",\"at\":1796518800,\"day\":1796518800,"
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
  CHECK(fileText().find("1796371200,1440,700,192,549,1796457600,1440,710,192,549,1796544000,1440,720,192,549") != std::string::npos);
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
               "Site: no sun on the solar panel for 26 h: it read 0.3V at most (battery 12.6V). Check for snow, then its "
               "fuse, breaker and cable.");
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
    notePanelDay("860000000000030", dayDoc.as<JsonObjectConst>(), kDay0 + 16UL * kDaySec, kDirectReport);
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
  uint8_t changes = 0;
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
  CHECK(fileText().find("\"c\":\"dev:2\",\"pd\":[1,0,26,") != npos);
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
    notePanelDay("860000000000009", day.as<JsonObjectConst>(), day9, kDirectReport);
    CHECK(gPanelWaiting.size() == 0 && gSerial.find("waits for the file") == npos);
    notePanelDay("dev:9", day.as<JsonObjectConst>(), day9, kDirectReport);
    CHECK(gPanelWaiting.size() == 1 && gSerial.find("Panel day from dev:9 waits for the file of panel days\n") != npos);
    // ... nor does one too long to be kept under, here or once the file is read.
    const std::string longId = "dev:" + std::string(44, '7');
    notePanelDay(longId.c_str(), day.as<JsonObjectConst>(), day9, kDirectReport);
    CHECK(gPanelWaiting.size() == 1);
    gMillis += 300000;
    loopPanels();
    CHECK(gPanelDaysTaken && gPanelClientCount == 3 && panelOf("dev:9").strip.size() == 1);
    const int writes = gWrites;
    notePanelDay(longId.c_str(), day.as<JsonObjectConst>(), day9, kDirectReport);
    CHECK(gPanelClientCount == 3 && gWrites == writes);
    notePanelDay("860000000000009", day.as<JsonObjectConst>(), day9, kDirectReport);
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
  dailyReport("dev:1", "North", kDay0, 700);
  CHECK(gRenames == 1 && hostText(badPath) == junk && linesIn(fileText()) == 1);
  CHECK(storeLogHas("Stored panel days file was damaged: kept as .bad, a new file is started", "error"));
  CHECK(gStored[STORE_PANEL_DAYS] == TANKALARM_STORED_READ);
  // A file with one line that is a panel's and one that is not is read: the line that is not is
  // lost at the next write, as before.
  writeFileText(junk + fileText());
  loseRam({});
  gRenames = 0;
  loadPanelDays();
  CHECK(gStored[STORE_PANEL_DAYS] == TANKALARM_STORED_READ && gPanelClientCount == 1);
  dailyReport("dev:1", "North", kDay0 + kDaySec, 700);
  CHECK(gRenames == 0 && linesIn(fileText()) == 1);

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
  dailyReport("dev:1", "North", kDay0 + kDaySec, 700);
  CHECK(gRenames == 2 && hostText(badPath) == junk && linesIn(fileText()) == 1 && !gPanelDaysDirty);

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
      CHECK(fileText().find(",\"pd\":[1,829,0,1797062400,0,") != std::string::npos);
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
               "Site: no sun on the solar panel for 26 h: it read 0.3V at most (battery 12.6V). Check for snow, then its "
               "fuse, breaker and cable.");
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
  notePanelDay("dev:7", day.as<JsonObjectConst>(), kDay0 + kDaySec, kDirectReport);
  CHECK(gPanelWaiting.size() == 2);
  CHECK(removePanelClient("dev:7"));
  CHECK(gPanelWaiting.size() == 3 && gPanelWaiting.at(2).kind == panelday::ARRIVAL_GONE);
  CHECK(!removePanelClient("dev:7"));
  CHECK(gPanelWaiting.size() == 3);
  // Something waits of a client of which no removal waits: yes, and then no.
  notePanelDay("dev:8", day.as<JsonObjectConst>(), kDay0 + kDaySec, kDirectReport);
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
  notePanelDay("dev:1", day.as<JsonObjectConst>(), kDay0 + kDaySec, kDirectReport);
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
  CHECK_TEXT(fileText(), "{\"c\":\"dev:860000000000001\",\"pd\":[1,0,26,1796371200,0,0]}\n");
  // A highest of 0.0 is a voltage that a poll read: an input with nothing behind it.
  freshServer();
  gNow = 1796371290.0;
  alarmNote("{\"c\":\"dev:860000000000001\",\"s\":\"Silas\",\"y\":\"solar\",\"t\":1796371200,\"alert\":\"panel_dark\","
            "\"h\":26,\"avMax\":0,\"bv\":12.6,\"av\":0,\"ic\":0,\"se\":true}",
            1796371260.0);
  CHECK(gSms.size() == 1);
  CHECK_TEXT(gSms.empty() ? "" : gSms[0],
             "Silas: no sun on the solar panel for 26 h: it read 0.0V at most (battery 12.6V). Check for snow, then "
             "its fuse, breaker and cable.");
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
  notePanelDay("dev:1", day.as<JsonObjectConst>(), kDay0, kDirectReport);
  CHECK(gPanelClientCount == 1 && panelOf("dev:1").strip.size() == 1);
  const int writes = gWrites;
  const std::string file = fileText();
  notePanelDay(longId.c_str(), day.as<JsonObjectConst>(), kDay0 + kDaySec, kDirectReport);
  CHECK(gWrites == writes && gPanelClientCount == 1 && panelOf("dev:1").strip.size() == 1);
  notePanelDay("", day.as<JsonObjectConst>(), kDay0 + kDaySec, kDirectReport);
  CHECK(gWrites == writes && gPanelClientCount == 1 && panelOf("dev:1").strip.size() == 1);
  CHECK(gEmails.empty());
  CHECK_TEXT(fileText(), file);
  // While the file is still to be read.
  writeFileText(file);
  loseRam({});
  gOpensToFail = 1;
  loadPanelDays();
  CHECK(!gPanelDaysTaken);
  notePanelDay("dev:1", day.as<JsonObjectConst>(), kDay0 + kDaySec, kDirectReport);
  CHECK(gPanelWaiting.size() == 1);
  notePanelDay(longId.c_str(), day.as<JsonObjectConst>(), kDay0 + 2 * kDaySec, kDirectReport);
  CHECK(gPanelWaiting.size() == 1);
  notePanelDay("", day.as<JsonObjectConst>(), kDay0 + 2 * kDaySec, kDirectReport);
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
        [&day, dayEnd] { notePanelDay("dev:30", day.as<JsonObjectConst>(), dayEnd, kDirectReport); },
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
    notePanelDay("dev:30", day.as<JsonObjectConst>(), dayEnd, kDirectReport);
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

static size_t countOf(const std::string &text, const char *needle) {
  size_t n = 0;
  for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) ++n;
  return n;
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
  testAlarmWithoutText();
  testAlarmOddNotes();
  testPanelAlarmOwnLimit();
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
  testEmailAlertId();
  testEmailRecipients();
  testEmailLines();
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
  testDailyEmailIdBackWithoutTheLines();
  testReportArrivesTwice();
  testReportOfADayNotTaken();
  CHECK(gOpenFiles == 0);
  remove(hostPath(kDaysFile).c_str());
  remove((hostPath(kDaysFile) + ".tmp").c_str());
  remove(hostPath(kContactsFile).c_str());
  rmdir(gDir);
  printf("panel server harness: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
