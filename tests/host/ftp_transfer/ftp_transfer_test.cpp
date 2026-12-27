// Host tests for the server's FTP and FTPS file transfers: the backup, the restore and what they
// are built from. See README.md.
//
// An upload used to go straight onto the file's name, so one that was cut left a short or an
// empty file where the last good backup had been, and a restore wrote what it found over the
// server's own file without a look at it. Now an upload goes to "<name>.part" and takes the name
// once the server holds all of it (ftpUploadFile()), a download is compared with the size the
// server tells (ftpDownloadFile()), a restore looks at a file before it lets it replace the local
// one (ftpRestoredFileUsable()), the folders are made level by level (ftpMakeDirs()), a plain FTP
// step that loses its reply ends the session (ftpSendCommand()), and while an FTP job runs a
// ticker keeps the watchdog from ending a connect that the network stack holds for 31 s
// (ftpJobBegin(), ftpJobEnd()).
//
// The code under test is the server sketch's own text: ../tools/lift_from_sketch.py copies it, by
// name, into the build folder, and lift_blocks.py the structs and the table of the backup's files
// that go with it. What it talks to is here: one FTP server in memory (its files and
// folders, what kind of server it is, and what goes wrong and when), reached two ways: byte by
// byte through a stand-in for EthernetClient, which the sketch's plain FTP code drives, and
// through a stand-in for the FTPS library's FtpsClient, which keeps the rule that the library
// gives: a call that fails has either closed the session or left it open with no reply owed. The
// clock is the test's (nothing sleeps), and it carries a watchdog of 30 s and the ticker.

#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <string>
#include <vector>

// The memory that the code under test asks for, its JSON documents' too (ArduinoJson's allocator
// takes it through these two): the test can refuse one request for it, or every one from there on.
// A block that is held can still be made smaller, as on the board.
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

#include "Arduino.h"     // the suite's stub: F(), a Serial that keeps what is printed, String, IPAddress
#include "FtpsErrors.h"  // the suite's stand-in for the FTPS library's error codes
#include <WarmTierStore.h>  // the server's own: the readings kept in memory, and the daily summaries' rows
#include <TankAlarm_ChargerWatch.h>  // and what a client's record has of its solar charger
#include <TankAlarm_PanelWeather.h>  // the server's own: the forecasts that a client's entry holds
#include <TankAlarm_LocalClock.h>  // the server's own: the time of day that the daily backup goes by

static int failures = 0, checks = 0;
static std::string gScenario;  // the run that is under way, for a failed check's line
#define CHECK(cond)                                                                     \
  do {                                                                                  \
    ++checks;                                                                           \
    if (!(cond)) {                                                                      \
      ++failures;                                                                       \
      if (failures <= 40) {                                                             \
        fprintf(stderr, "%s:%d: CHECK failed: %s%s%s\n", __FILE__, __LINE__, #cond,     \
                gScenario.empty() ? "" : "\n    in: ", gScenario.c_str());              \
      }                                                                                 \
    }                                                                                   \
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
#define strlcpy hostStrlcpy
// ... and strlcat() neither.
static size_t hostStrlcat(char *dst, const char *src, size_t size) {
  const size_t held = strnlen(dst, size);
  return held == size ? size + strlen(src) : held + hostStrlcpy(dst + held, src, size - held);
}
#define strlcat hostStrlcat

static bool isPrefix(const std::string &part, const std::string &whole) {
  return part.size() <= whole.size() && whole.compare(0, part.size(), part) == 0;
}

static void replaceAll(std::string &text, const std::string &what, const std::string &with) {
  for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + with.size())) {
    text.replace(at, what.size(), with);
  }
}

// A text of a given length that no cut of it could be taken for.
static std::string pattern(size_t bytes, char mark) {
  std::string text;
  text.reserve(bytes + 8);
  for (unsigned n = 0; text.size() < bytes; ++n) {
    char word[16];
    snprintf(word, sizeof(word), "%c%05u ", mark, n);
    text += word;
  }
  text.resize(bytes);
  return text;
}

// ============================================================================
// The clock, the watchdog and the ticker
// ============================================================================
// Time passes only where the code under test waits (delay(), and so safeSleep()), where a
// connect holds its caller, and where a test lets it pass. While it passes, the ticker's
// function is called at its times, as its interrupt would be, and the watchdog bites when
// nothing has kicked it for its time. A bite is kept, and the test looks for it.
static unsigned long hostNowMs = 1000;

struct HostWatchdog {
  bool running;
  unsigned long timeoutMs;
  unsigned long lastKickMs;
  unsigned long kicks;
  bool bitten;
  unsigned long bittenAtMs;
};
static HostWatchdog hostDog = {false, 0, 0, 0, false, 0};

struct HostTicker {
  bool attached;
  unsigned long everyMs;
  unsigned long nextMs;
  void (*fn)();
  unsigned attaches;
  unsigned detaches;
};
static HostTicker hostTicker = {false, 0, 0, nullptr, 0, 0};

static void hostPass(unsigned long ms) {
  const unsigned long end = hostNowMs + ms;
  for (;;) {
    const unsigned long dogAt = hostDog.lastKickMs + hostDog.timeoutMs;
    const bool dogDue = hostDog.running && !hostDog.bitten && dogAt <= end;
    const bool tickDue = hostTicker.attached && hostTicker.nextMs <= end;
    // Where both fall on one millisecond the watchdog is first: the worse case for the guard.
    if (dogDue && (!tickDue || dogAt <= hostTicker.nextMs)) {
      hostNowMs = dogAt;
      hostDog.bitten = true;
      hostDog.bittenAtMs = dogAt;
      continue;
    }
    if (tickDue) {
      hostNowMs = hostTicker.nextMs;
      hostTicker.nextMs += hostTicker.everyMs;
      hostTicker.fn();
      continue;
    }
    break;
  }
  hostNowMs = end;
}

unsigned long millis() { return hostNowMs; }
void delay(unsigned long ms) { hostPass(ms); }

static void startWatchdog() {
  hostDog.running = true;
  hostDog.timeoutMs = 30000;
  hostDog.lastKickMs = hostNowMs;
  hostDog.kicks = 0;
  hostDog.bitten = false;
  hostDog.bittenAtMs = 0;
}

// As much of Mbed OS as the guard uses.
namespace mbed {
class Watchdog {
 public:
  static Watchdog &get_instance() {
    static Watchdog dog;
    return dog;
  }
  // Nothing while the watchdog has not been started, as Mbed's.
  void kick() {
    if (hostDog.running && !hostDog.bitten) {
      hostDog.lastKickMs = hostNowMs;
      ++hostDog.kicks;
    }
  }
  bool is_running() const { return hostDog.running; }
};

typedef void (*TickFunction)();
inline TickFunction callback(TickFunction fn) { return fn; }

class Ticker {
 public:
  void attach(TickFunction fn, std::chrono::microseconds every) {
    hostTicker.attached = true;
    hostTicker.fn = fn;
    hostTicker.everyMs = (unsigned long)(every.count() / 1000);
    hostTicker.nextMs = hostNowMs + hostTicker.everyMs;
    ++hostTicker.attaches;
  }
  void detach() {
    hostTicker.attached = false;
    ++hostTicker.detaches;
  }
};
}  // namespace mbed

// As TankAlarm_Platform.h has it.
struct MbedWatchdogHelper {
  void kick() { mbed::Watchdog::get_instance().kick(); }
};
static MbedWatchdogHelper mbedWatchdog;

// ============================================================================
// The FTP server
// ============================================================================
// What can go wrong with a reply that the server owes (its banner, a command's reply, the reply
// that ends a transfer). The replies are counted from where a test arms the fault.
enum Fault {
  NO_FAULT = 0,
  DROP_BEFORE,  // the connection is lost before the server reads the command: nothing is done
  DROP_AFTER,   // the server does what was asked, and the connection is lost before its reply
  SILENT,       // the server does what was asked and never answers; the connection stays
  LATE          // the server does what was asked and answers after the client has given up
};
static const char *const kFaultNames[] = {"none", "drop-before", "drop-after", "silent", "late"};

static unsigned long gNextPipeId = 1;

// The longest command line that the sketch's plain FTP code has room for, without the line end
// (FTP_COMMAND_LINE_BYTES less the 0; checked against the sketch's own figure further down).
static const size_t kLongestCommandLine = 191;

// One connection, as its client end sees it.
struct Pipe {
  unsigned long id = 0;     // 0: none
  bool open = false;        // the client's end is open
  bool peerClosed = false;  // the server closed its end, or the connection was lost
  std::string in;           // what came for the client
  size_t readAt = 0;
  struct Later {
    unsigned long atMs;
    std::string bytes;
  };
  std::vector<Later> later;  // what comes after a while

  int available() {
    if (!open) {
      return 0;
    }
    for (size_t i = 0; i < later.size();) {
      if (later[i].atMs <= hostNowMs) {
        in += later[i].bytes;
        later.erase(later.begin() + (long)i);
      } else {
        ++i;
      }
    }
    return (int)(in.size() - readAt);
  }
  int read() {
    if (available() <= 0) {
      return -1;
    }
    return (unsigned char)in[readAt++];
  }
  // As the Opta's client tells it: open, or with something left to read.
  bool connected() { return open && (!peerClosed || available() > 0); }
};

struct FakeFtpServer {
  // What it holds.
  std::map<std::string, std::string> files;
  std::set<std::string> dirs;  // the root, and the folder of the login, are there without a name

  // What kind of server it is.
  bool tellsSize = true;        // SIZE is answered (213, or 550 for no such file); else 502
  bool renames = true;          // RNFR is taken; else 550
  bool renamesOntoFile = true;  // RNTO onto a file that is there is done; else 550
  bool deletes = true;          // DELE is done; else 550
  bool storsOntoFile = true;    // STOR onto a file that is there is taken; else 550 (ProFTPD, "AllowOverwrite off")
  std::string banner = "220 Service ready";
  std::string mkdExistsReply = "550 Create directory operation failed.";
  std::set<std::string> refusesStor;  // names it takes no upload for (550)
  std::set<std::string> refusesRetr;  // files it has and does not send (450)
  std::set<int> refusesRntoNameNo;    // which RNTO onto the watched name it refuses (1 is the next), free or not

  // Where it cannot be reached.
  bool reachable = true;              // a connect to it is answered
  unsigned long connectBlocksMs = 0;  // how long a connect that is not answered holds its caller
  int refuseDataConnectNo = 0;        // which data connect is not answered (1 is the next); -1: none is
  unsigned long dataConnectBlocksMs = 0;

  // What goes wrong.
  int faultAtStep = 0;
  Fault fault = NO_FAULT;
  unsigned long lateMs = 9000;
  int cutTransfer = 0;         // which transfer is cut (1 is the next that the server takes)
  size_t cutKeeps = 0;         // how much of it arrives
  int cutReply = 226;          // what the server says at its end: 226 (it did not notice) or 426
  bool cutShortWrite = false;  // an upload: the client's write tells that it was short
  bool cutStalls = false;      // a download: nothing more comes and the connection stays open

  // What it counted.
  int steps = 0;         // replies owed
  int transfers = 0;     // STOR and RETR taken
  int dataConnects = 0;  // data connects tried
  int ctrlConnects = 0;
  std::vector<std::string> log;  // each command with its reply's code, and each transfer's end
  bool longLine = false;         // a command longer than the plain FTP code's buffer came

  // One file's story, for what must hold of an upload (the test names the file and its new text).
  std::string watch;
  std::string watchNew;
  std::vector<std::string> history;        // what the name held, change by change
  int storsOntoName = 0;                   // uploads taken straight onto the name
  int rntosOntoName = 0;                   // RNTO onto the name that came
  bool renameRefused = false;              // the rename of "<name>.part" onto the name was refused, and the client told
  bool deleAsked = false;                  // DELE of the name came
  bool asideAskedBeforeRefusal = false;    // RNFR of the name came before that refusal
  bool movedAside = false;                 // the name's file was renamed to "<name>.prev"
  bool asideWithoutWholePart = false;      // ...while "<name>.part" did not hold the new text
  bool prevDeletedWithoutName = false;     // "<name>.prev" was deleted while the name held no file
  bool nameSaidHeld = false;               // the client was told that the name holds a file: SIZE 213, or RNTO onto it 250
  bool prevDeleteUnconfirmed = false;      // DELE of "<name>.prev" came, and the client had not been told that
  bool directStorBeforeRefusal = false;    // STOR of the name came before that refusal

  // The session.
  Pipe ctrl;
  Pipe data;
  std::string lineIn;
  std::string renameFrom;
  bool passiveOpen = false;
  bool storingActive = false;
  std::string storing;
  bool thisCut = false;
  bool retrStalled = false;
  std::string afterReply;
  bool quitting = false;

  static std::string parentOf(const std::string &path) {
    std::string p = path;
    while (p.size() > 1 && p.back() == '/') {
      p.pop_back();
    }
    const size_t slash = p.rfind('/');
    if (slash == std::string::npos || slash == 0) {
      return std::string();
    }
    return p.substr(0, slash);
  }
  bool dirThere(const std::string &dir) const { return dir.empty() || dirs.count(dir) > 0; }

  std::string watchState() const {
    const std::map<std::string, std::string>::const_iterator it = files.find(watch);
    return it == files.end() ? std::string("(absent)") : "=" + it->second;
  }
  void changed() {
    if (watch.empty()) {
      return;
    }
    const std::string now = watchState();
    if (history.empty() || history.back() != now) {
      history.push_back(now);
    }
  }
  bool partWhole() const {
    const std::map<std::string, std::string>::const_iterator it = files.find(watch + ".part");
    return it != files.end() && it->second == watchNew;
  }

  // Counts from here: the next reply owed is step 1, the next transfer is transfer 1.
  void arm(int step, Fault kind) {
    steps = 0;
    transfers = 0;
    dataConnects = 0;
    faultAtStep = step;
    fault = kind;
    log.clear();
    history.clear();
    changed();
  }

  Fault nextFault() {
    ++steps;
    return (steps == faultAtStep) ? fault : NO_FAULT;
  }

  void drop() {
    ctrl.peerClosed = true;
    ctrl.later.clear();
    data.peerClosed = true;
    storingActive = false;
    retrStalled = false;
    passiveOpen = false;
    renameFrom.clear();
    afterReply.clear();
  }

  void deliver(Fault f, const std::string &reply) {
    if (!ctrl.open || ctrl.peerClosed) {
      return;
    }
    switch (f) {
      case NO_FAULT:
        ctrl.in += reply + "\r\n";
        break;
      case DROP_BEFORE:
      case DROP_AFTER:
        drop();
        break;
      case SILENT:
        break;
      case LATE: {
        Pipe::Later later = {hostNowMs + lateMs, reply + "\r\n"};
        ctrl.later.push_back(later);
        break;
      }
    }
  }

  static std::string faultMark(Fault f) {
    return f == NO_FAULT ? std::string() : std::string(" [") + kFaultNames[f] + "]";
  }

  // A reply that no command asks for at this moment: the banner, a transfer's end.
  void owe(const std::string &reply, const char *what) {
    const Fault f = nextFault();
    log.push_back(std::string(what) + " -> " + reply.substr(0, 3) + faultMark(f));
    deliver(f, reply);
  }

  std::string execute(const std::string &line) {
    const size_t space = line.find(' ');
    const std::string verb = line.substr(0, space);
    const std::string arg = (space == std::string::npos) ? std::string() : line.substr(space + 1);
    const std::string from = renameFrom;
    renameFrom.clear();  // RNFR holds for the one command after it
    if (verb == "USER") return "331 Password required";
    if (verb == "PASS") return "230 Logged in";
    if (verb == "TYPE") return "200 Type set";
    if (verb == "ECHO") return "299 " + arg;  // the test's own: is the session in step?
    if (verb == "QUIT") {
      quitting = true;
      return "221 Goodbye";
    }
    if (verb == "PASV") {
      passiveOpen = true;
      return "227 Entering Passive Mode (192,168,77,1,12,34)";
    }
    if (verb == "SIZE") {
      if (!tellsSize) return "502 SIZE not implemented";
      const std::map<std::string, std::string>::const_iterator it = files.find(arg);
      if (it == files.end()) return "550 Could not get file size";
      if (!watch.empty() && arg == watch) {
        nameSaidHeld = true;
      }
      return "213 " + std::to_string(it->second.size());
    }
    if (verb == "MKD") {
      std::string dir = arg;
      replaceAll(dir, "//", "/");  // as a server reads a path
      while (dir.size() > 1 && dir.back() == '/') {
        dir.pop_back();
      }
      if (dirs.count(dir)) return mkdExistsReply;
      if (!dirThere(parentOf(dir))) return "550 No such file or directory";
      dirs.insert(dir);
      return "257 \"" + dir + "\" created";
    }
    if (verb == "RNFR") {
      const bool ofPart = !watch.empty() && arg == watch + ".part";
      if (!watch.empty() && arg == watch && !renameRefused) {
        asideAskedBeforeRefusal = true;
      }
      if (!renames) {
        if (ofPart) renameRefused = true;
        return "550 Permission denied";
      }
      if (!files.count(arg)) {
        if (ofPart) renameRefused = true;
        return "550 No such file or directory";
      }
      renameFrom = arg;
      return "350 Ready for RNTO";
    }
    if (verb == "RNTO") {
      if (from.empty()) return "503 Bad sequence of commands";
      const bool ontoName = !watch.empty() && arg == watch;
      const bool ofPart = !watch.empty() && from == watch + ".part";
      if (ontoName && refusesRntoNameNo.count(++rntosOntoName)) {
        if (ofPart) renameRefused = true;
        return "550 Rename failed (" + std::to_string(rntosOntoName) + ")";  // which one, for the error's text
      }
      if (files.count(arg) && !renamesOntoFile) {
        if (ontoName && ofPart) renameRefused = true;
        return "550 Rename failed: the target exists";
      }
      if (!dirThere(parentOf(arg))) return "550 No such file or directory";
      if (!watch.empty() && from == watch && arg == watch + ".prev") {
        movedAside = true;
        if (!partWhole()) asideWithoutWholePart = true;
      }
      const std::string content = files[from];
      files.erase(from);
      files[arg] = content;
      if (!watch.empty() && from == watch) {
        nameSaidHeld = false;  // the name's file went elsewhere
      }
      if (ontoName) {
        nameSaidHeld = true;
      }
      changed();
      return "250 Rename successful";
    }
    if (verb == "DELE") {
      if (!watch.empty() && arg == watch) {
        deleAsked = true;
      }
      if (!watch.empty() && arg == watch + ".prev" && !nameSaidHeld) {
        prevDeleteUnconfirmed = true;  // asked for, whether or not this server deletes
      }
      if (!deletes) return "550 Permission denied";
      if (!files.count(arg)) return "550 No such file or directory";
      files.erase(arg);
      if (!watch.empty() && arg == watch + ".prev" && !files.count(watch)) {
        prevDeletedWithoutName = true;
      }
      changed();
      return "250 Deleted";
    }
    if (verb == "STOR") {
      if (!data.open || data.peerClosed) return "425 Use PASV first";
      if (refusesStor.count(arg) || !dirThere(parentOf(arg)) || (!storsOntoFile && files.count(arg))) {
        data.peerClosed = true;
        return "550 Permission denied";
      }
      ++transfers;
      // As a server does: the name holds nothing from here on, and then what arrives.
      files[arg] = std::string();
      if (!watch.empty() && arg == watch) {
        ++storsOntoName;
        if (!renameRefused) directStorBeforeRefusal = true;
      }
      storing = arg;
      storingActive = true;
      thisCut = (transfers == cutTransfer);
      changed();
      return "150 Ok to send data";
    }
    if (verb == "RETR") {
      if (!data.open || data.peerClosed) return "425 Use PASV first";
      const std::map<std::string, std::string>::const_iterator it = files.find(arg);
      if (it == files.end()) {
        data.peerClosed = true;
        return "550 No such file";
      }
      if (refusesRetr.count(arg)) {
        data.peerClosed = true;
        return "450 File busy";
      }
      ++transfers;
      const bool cut = (transfers == cutTransfer);
      std::string content = it->second;
      if (cut && cutKeeps < content.size()) {
        content.resize(cutKeeps);
      }
      data.in += content;
      if (cut && cutStalls) {
        retrStalled = true;  // nothing more comes, and the connection stays open
      } else {
        data.peerClosed = true;
        afterReply = (cut && cutReply != 226) ? "426 Connection closed; transfer aborted" : "226 Transfer complete";
      }
      return "150 Opening data connection";
    }
    return "500 Unknown command";
  }

  void handleLine(const std::string &line) {
    if (line.size() > kLongestCommandLine) {
      longLine = true;
    }
    const Fault f = nextFault();
    if (f == DROP_BEFORE) {
      log.push_back(line + " -> (not read)" + faultMark(f));
      drop();
      return;
    }
    afterReply.clear();
    quitting = false;
    const bool refusedBefore = renameRefused;
    const bool saidHeldBefore = nameSaidHeld;
    const std::string reply = execute(line);
    if (f != NO_FAULT) {
      renameRefused = refusedBefore;  // refused by this command, and the client was not told
      nameSaidHeld = saidHeldBefore;  // nor of what this command's reply would have said
    }
    log.push_back(line + " -> " + reply.substr(0, 3) + faultMark(f));
    deliver(f, reply);
    if (quitting) {
      ctrl.peerClosed = true;  // after its goodbye, which the client can still read
    }
    if (!afterReply.empty() && ctrl.open && !ctrl.peerClosed) {
      const std::string after = afterReply;
      afterReply.clear();
      owe(after, "end");
    }
  }

  // ---- the control connection -------------------------------------------------------------
  unsigned long ctrlConnect() {
    ++ctrlConnects;
    if (!reachable) {
      hostPass(connectBlocksMs);  // inside the network stack: nothing of the sketch runs
      return 0;
    }
    ctrl = Pipe();
    data = Pipe();
    lineIn.clear();
    renameFrom.clear();
    passiveOpen = false;
    storingActive = false;
    retrStalled = false;
    ctrl.open = true;
    ctrl.id = gNextPipeId++;
    owe(banner, "banner");
    return ctrl.id;
  }
  void ctrlFromClient(unsigned long id, const std::string &bytes) {
    if (id == 0 || id != ctrl.id || !ctrl.open || ctrl.peerClosed) {
      return;
    }
    lineIn += bytes;
    for (size_t end = lineIn.find("\r\n"); end != std::string::npos; end = lineIn.find("\r\n")) {
      const std::string line = lineIn.substr(0, end);
      lineIn.erase(0, end + 2);
      handleLine(line);
      if (ctrl.peerClosed) {
        lineIn.clear();
        break;
      }
    }
  }
  void ctrlClientStopped(unsigned long id) {
    if (id == 0 || id != ctrl.id || !ctrl.open) {
      return;
    }
    ctrl.open = false;
    data.peerClosed = true;
    storingActive = false;
    retrStalled = false;
    passiveOpen = false;
  }

  // ---- the data connection ----------------------------------------------------------------
  unsigned long dataConnect() {
    ++dataConnects;
    if (!passiveOpen) {
      return 0;
    }
    passiveOpen = false;
    if (refuseDataConnectNo == -1 || refuseDataConnectNo == dataConnects) {
      hostPass(dataConnectBlocksMs);
      return 0;
    }
    data = Pipe();
    data.open = true;
    data.id = gNextPipeId++;
    return data.id;
  }
  // What the client's write answers.
  size_t dataFromClient(unsigned long id, const uint8_t *bytes, size_t len) {
    if (id == 0 || id != data.id || !data.open) {
      return 0;
    }
    if (!storingActive) {
      return len;
    }
    size_t takes = len;
    size_t reports = len;
    if (thisCut) {
      const size_t have = files[storing].size();
      const size_t room = (cutKeeps > have) ? cutKeeps - have : 0;
      if (takes > room) {
        takes = room;
      }
      if (cutShortWrite) {
        reports = takes;
      }
    }
    files[storing].append((const char *)bytes, takes);
    changed();
    return reports;
  }
  void dataClientStopped(unsigned long id) {
    if (id == 0 || id != data.id || !data.open) {
      return;
    }
    data.open = false;
    if (storingActive) {
      storingActive = false;
      owe((thisCut && cutReply != 226) ? "426 Failure reading network stream." : "226 Transfer complete", "end");
    } else if (retrStalled) {
      retrStalled = false;
      owe("426 Connection closed; transfer aborted", "end");
    }
  }
};

static FakeFtpServer server;

// ============================================================================
// Plain FTP's way to the server: EthernetClient
// ============================================================================
struct IPAddressAndPort {};  // (the passive address is not looked at: there is one server)

class EthernetClient {
 public:
  EthernetClient() : role_(NONE), id_(0) {}
  ~EthernetClient() { stop(); }  // as the Opta's client: the socket goes with the object
  EthernetClient(const EthernetClient &) = delete;
  EthernetClient &operator=(const EthernetClient &) = delete;

  // The control connection.
  int connect(const char *, uint16_t) {
    stop();
    id_ = server.ctrlConnect();
    role_ = id_ ? CTRL : NONE;
    return id_ ? 1 : 0;
  }
  // A data connection, to the address that PASV told.
  int connect(IPAddress, uint16_t) {
    stop();
    id_ = server.dataConnect();
    role_ = id_ ? DATA : NONE;
    return id_ ? 1 : 0;
  }
  size_t print(const char *text) {
    if (role_ == CTRL) {
      server.ctrlFromClient(id_, text);
    }
    return strlen(text);
  }
  size_t write(const uint8_t *bytes, size_t len) {
    return role_ == DATA ? server.dataFromClient(id_, bytes, len) : 0;
  }
  int available() {
    Pipe *p = pipe();
    return p ? p->available() : 0;
  }
  int read() {
    Pipe *p = pipe();
    return p ? p->read() : -1;
  }
  uint8_t connected() {
    Pipe *p = pipe();
    return (p && p->connected()) ? 1 : 0;
  }
  void stop() {
    if (role_ == CTRL) {
      server.ctrlClientStopped(id_);
    } else if (role_ == DATA) {
      server.dataClientStopped(id_);
    }
    role_ = NONE;
    id_ = 0;
  }

 private:
  enum Role { NONE, CTRL, DATA };
  Role role_;
  unsigned long id_;
  Pipe *pipe() {
    if (role_ == CTRL && server.ctrl.id == id_) return &server.ctrl;
    if (role_ == DATA && server.data.id == id_) return &server.data;
    return nullptr;
  }
};

// The web server's listener, which an FTP job closes for its time.
struct EthernetServer {
  bool listening = true;
  unsigned begins = 0;
  unsigned ends = 0;
  void begin() {
    listening = true;
    ++begins;
  }
  void end() {
    listening = false;
    ++ends;
  }
};
static EthernetServer gWebServer;

class NetworkInterface {};
struct HostEthernet {
  NetworkInterface net;
  bool up = true;
  NetworkInterface *getNetwork() { return up ? &net : nullptr; }
};
static HostEthernet Ethernet;

// ============================================================================
// FTPS's way to the server: a stand-in for the library's FtpsClient
// ============================================================================
// It speaks to the same server over the same control and data connections, and keeps what the
// library promises of each call: true, or false with lastError(), and a call that fails has
// either closed the session (an error that ftpsIsSessionDead() knows) or left it open with every
// reply read. A reply that does not come in 15 s closes the session. Each call on a closed
// session fails at once with ConnectionFailed. (Library 0.3.0 breaks that rule in places, 0.4.0
// keeps it: the sketch cannot make up for a library that reads a late reply as the next
// command's.)
enum class FtpsTrustMode : uint8_t { Fingerprint = 0, ImportedCert = 1 };
struct FtpsServerConfig {
  const char *host = nullptr;
  uint16_t port = 21;
  const char *user = nullptr;
  const char *password = nullptr;
  const char *tlsServerName = nullptr;
  FtpsTrustMode trustMode = FtpsTrustMode::Fingerprint;
  const char *fingerprint = nullptr;
  const char *rootCaPem = nullptr;
  bool validateServerCert = true;
};
typedef void (*FtpsTraceCallback)(const char *phase);
typedef void (*FtpsProgressCallback)();
static FtpsProgressCallback gFtpsProgressHook = nullptr;
static void setFtpsClientProgressHook(FtpsProgressCallback hook) { gFtpsProgressHook = hook; }
static void setFtpsTransportTraceHook(FtpsTraceCallback) {}

class FtpsClient {
 public:
  // The test's switches.
  bool exactFitFails = false;   // as library 0.3.0: a download that fills its room to the last byte fails
  bool pulses = true;           // the progress hook is called while a reply is waited for
  int dataRefusalNsapi = -3005; // what lastNsapiError() tells after a data connect that failed
  unsigned long replyLimitMs = 15000;
  std::string user;             // what connect() was given

  void reset() {
    closeSession();
    exactFitFails = false;
    pulses = true;
    dataRefusalNsapi = -3005;
    lastError_ = FtpsError::None;
    nsapi_ = 0;
    phase_ = "idle";
    user.clear();
  }
  bool isOpen() const { return open_; }

  bool begin(NetworkInterface *network, char *error, size_t errorSize) {
    if (!network) {
      return fail(FtpsError::NetworkNotInitialized, error, errorSize, "begin() needs a network.");
    }
    lastError_ = FtpsError::None;
    return true;
  }
  void setTraceCallback(FtpsTraceCallback) {}
  void setReconnectBetweenStores(bool) {}

  bool connect(const FtpsServerConfig &config, char *error, size_t errorSize) {
    closeSession();
    nsapi_ = 0;
    user = config.user ? config.user : "";
    phase_ = "connect:tcp";
    id_ = server.ctrlConnect();
    if (!id_) {
      nsapi_ = -3008;
      return fail(FtpsError::ConnectionFailed, error, errorSize, "TCP connect failed.");
    }
    open_ = true;
    std::string text;
    int code = readReply(text);
    if (code < 0 || code >= 400) {
      closeSession();
      return fail(FtpsError::BannerReadFailed, error, errorSize, "No banner.");
    }
    if (!command("USER " + user, code, text, error, errorSize)) return false;
    if (code == 331 &&
        !command(std::string("PASS ") + (config.password ? config.password : ""), code, text, error, errorSize)) {
      return false;
    }
    if (code != 230) {
      closeSession();
      return fail(FtpsError::LoginRejected, error, errorSize, text.c_str());
    }
    if (!command("TYPE I", code, text, error, errorSize)) return false;
    if (code >= 400) {
      closeSession();
      return fail(FtpsError::TypeRejected, error, errorSize, text.c_str());
    }
    lastError_ = FtpsError::None;
    return true;
  }

  bool mkd(const char *remoteDir, char *error, size_t errorSize) {
    if (!ready("mkd", error, errorSize)) return false;
    int code = 0;
    std::string text;
    if (!command(std::string("MKD ") + remoteDir, code, text, error, errorSize)) return false;
    std::string lower = text;
    for (size_t i = 0; i < lower.size(); ++i) lower[i] = (char)tolower((unsigned char)lower[i]);
    const bool looksThere = lower.find("exist") != std::string::npos || lower.find("already") != std::string::npos;
    if (code == 257 || code == 250 || code == 521 || (code == 550 && looksThere)) {
      lastError_ = FtpsError::None;
      return true;
    }
    return fail(FtpsError::DirectoryCreateFailed, error, errorSize, text.c_str());
  }

  bool size(const char *remotePath, size_t &remoteBytes, char *error, size_t errorSize) {
    remoteBytes = 0;
    if (!ready("size", error, errorSize)) return false;
    int code = 0;
    std::string text;
    if (!command(std::string("SIZE ") + remotePath, code, text, error, errorSize)) return false;
    if (code != 213) {
      return fail(FtpsError::SizeQueryFailed, error, errorSize, text.c_str());
    }
    remoteBytes = (size_t)strtoul(text.c_str() + 3, nullptr, 10);
    lastError_ = FtpsError::None;
    return true;
  }

  bool dele(const char *remotePath, char *error, size_t errorSize) {
    if (!ready("dele", error, errorSize)) return false;
    int code = 0;
    std::string text;
    if (!command(std::string("DELE ") + remotePath, code, text, error, errorSize)) return false;
    if (code != 250) {
      return fail(FtpsError::DeleteFailed, error, errorSize, text.c_str());
    }
    lastError_ = FtpsError::None;
    return true;
  }

  bool rename(const char *fromPath, const char *toPath, char *error, size_t errorSize) {
    if (!ready("rename", error, errorSize)) return false;
    int code = 0;
    std::string text;
    if (!command(std::string("RNFR ") + fromPath, code, text, error, errorSize)) return false;
    if (code != 350) {
      return fail(FtpsError::RenameFailed, error, errorSize, text.c_str());
    }
    if (!command(std::string("RNTO ") + toPath, code, text, error, errorSize)) return false;
    if (code != 250) {
      return fail(FtpsError::RenameFailed, error, errorSize, text.c_str());
    }
    lastError_ = FtpsError::None;
    return true;
  }

  bool store(const char *remotePath, const uint8_t *bytes, size_t length, char *error, size_t errorSize) {
    if (!ready("store", error, errorSize)) return false;
    if (!remotePath || !remotePath[0] || !bytes || length == 0) {
      return fail(FtpsError::TransferFailed, error, errorSize, "Nothing to store.");
    }
    int code = 0;
    std::string text;
    phase_ = "store:pasv";
    if (!command("PASV", code, text, error, errorSize)) return false;
    if (code != 227) {
      return fail(FtpsError::PassiveModeRejected, error, errorSize, text.c_str());
    }
    phase_ = "store:data-connect";
    const unsigned long dataId = server.dataConnect();
    if (!dataId) {
      nsapi_ = dataRefusalNsapi;
      return fail(FtpsError::DataConnectionFailed, error, errorSize, "Data connection failed.");
    }
    phase_ = "store:stor";
    if (!command(std::string("STOR ") + remotePath, code, text, error, errorSize)) return false;
    if (code != 150 && code != 125) {
      server.dataClientStopped(dataId);
      return fail(FtpsError::TransferFailed, error, errorSize, text.c_str());
    }
    phase_ = "store:write";
    const size_t taken = server.dataFromClient(dataId, bytes, length);
    server.dataClientStopped(dataId);
    phase_ = "store:final-reply";
    code = readReply(text);  // the reply that the transfer owes is read whatever became of the data
    if (code < 0) {
      return lost(error, errorSize, "Control connection lost before the final reply.");
    }
    if (taken != length) {
      return fail(FtpsError::TransferFailed, error, errorSize, "Short write.");
    }
    if (code != 226 && code != 250) {
      return fail(FtpsError::FinalReplyFailed, error, errorSize, text.c_str());
    }
    lastError_ = FtpsError::None;
    return true;
  }

  bool retrieve(const char *remotePath, uint8_t *buffer, size_t bufferSize, size_t &bytesRead, char *error,
                size_t errorSize) {
    bytesRead = 0;
    if (!ready("retrieve", error, errorSize)) return false;
    int code = 0;
    std::string text;
    phase_ = "retrieve:pasv";
    if (!command("PASV", code, text, error, errorSize)) return false;
    if (code != 227) {
      return fail(FtpsError::PassiveModeRejected, error, errorSize, text.c_str());
    }
    phase_ = "retrieve:data-connect";
    const unsigned long dataId = server.dataConnect();
    if (!dataId) {
      nsapi_ = dataRefusalNsapi;
      return fail(FtpsError::DataConnectionFailed, error, errorSize, "Data connection failed.");
    }
    phase_ = "retrieve:retr";
    if (!command(std::string("RETR ") + remotePath, code, text, error, errorSize)) return false;
    if (code != 150 && code != 125) {
      server.dataClientStopped(dataId);
      return fail(FtpsError::TransferFailed, error, errorSize, text.c_str());
    }
    phase_ = "retrieve:read";
    std::string got;
    bool tooLarge = false;
    bool stalled = false;
    for (unsigned long quiet = 0;;) {
      while (server.data.id == dataId && server.data.available() > 0) {
        const int c = server.data.read();
        if (got.size() < bufferSize) {
          got += (char)c;
        } else {
          tooLarge = true;
        }
        quiet = 0;
      }
      if (server.data.id != dataId || !server.data.connected()) {
        break;
      }
      if (quiet >= replyLimitMs) {
        stalled = true;
        break;
      }
      pulse();
      hostPass(50);
      quiet += 50;
    }
    server.dataClientStopped(dataId);
    phase_ = "retrieve:final-reply";
    code = readReply(text);
    if (code < 0) {
      return lost(error, errorSize, "Control connection lost before the final reply.");
    }
    if (tooLarge || (exactFitFails && got.size() == bufferSize)) {
      return fail(FtpsError::TransferFailed, error, errorSize, "The file does not fit the buffer.");
    }
    if (stalled) {
      return fail(FtpsError::TransferFailed, error, errorSize, "The transfer stalled.");
    }
    if (code != 226 && code != 250) {
      return fail(FtpsError::FinalReplyFailed, error, errorSize, text.c_str());
    }
    memcpy(buffer, got.data(), got.size());
    bytesRead = got.size();
    lastError_ = FtpsError::None;
    return true;
  }

  void quit() {
    if (open_) {
      int code = 0;
      std::string text;
      char unused[64];  // room for the words of a lost connection, which nobody reads here
      (void)command("QUIT", code, text, unused, sizeof(unused));
    }
    closeSession();
  }

  FtpsError lastError() const { return lastError_; }
  int lastNsapiError() const { return nsapi_; }
  const char *lastPhase() const { return phase_; }

 private:
  bool open_ = false;
  unsigned long id_ = 0;
  FtpsError lastError_ = FtpsError::None;
  int nsapi_ = 0;
  const char *phase_ = "idle";

  void pulse() {
    if (pulses && gFtpsProgressHook) {
      gFtpsProgressHook();
    }
  }
  void closeSession() {
    if (id_) {
      server.ctrlClientStopped(id_);
    }
    id_ = 0;
    open_ = false;
  }
  bool fail(FtpsError code, char *error, size_t errorSize, const char *text) {
    lastError_ = code;
    if (error && errorSize > 0) {
      snprintf(error, errorSize, "%s", text);
    }
    return false;
  }
  bool lost(char *error, size_t errorSize, const char *text) {
    closeSession();
    return fail(FtpsError::ConnectionFailed, error, errorSize, text);
  }
  bool ready(const char *call, char *error, size_t errorSize) {
    nsapi_ = 0;
    if (error && errorSize > 0) {
      error[0] = '\0';
    }
    if (!open_) {
      phase_ = call;
      return fail(FtpsError::ConnectionFailed, error, errorSize, "Call connect() first.");
    }
    return true;
  }
  // -1 when the connection is gone or the reply does not come in time.
  int readReply(std::string &text) {
    std::string line;
    for (unsigned long waited = 0;;) {
      while (server.ctrl.id == id_ && server.ctrl.available() > 0) {
        const char c = (char)server.ctrl.read();
        if (c == '\r') {
          continue;
        }
        if (c != '\n') {
          line += c;
          continue;
        }
        if (line.size() >= 3 && (line.size() == 3 || line[3] == ' ')) {
          text = line;
          return atoi(line.substr(0, 3).c_str());
        }
        line.clear();  // a line of a reply of several
      }
      if (server.ctrl.id != id_ || !server.ctrl.connected() || waited >= replyLimitMs) {
        return -1;
      }
      pulse();
      hostPass(50);
      waited += 50;
    }
  }
  bool command(const std::string &line, int &code, std::string &text, char *error, size_t errorSize) {
    server.ctrlFromClient(id_, line + "\r\n");
    code = readReply(text);
    if (code < 0) {
      return lost(error, errorSize, "Control connection lost.");
    }
    return true;
  }
};

// ============================================================================
// The sketch, as far as the lifted code reaches into it
// ============================================================================
#include <ftp_transfer_defines.inc>  // the sketch's #defines, made by lift_from_sketch.py in the build folder

#define TANKALARM_WATCHDOG_AVAILABLE  // TankAlarm_Platform.h, for the Opta
#define ARDUINO_ARCH_MBED
#define WATCHDOG_TIMEOUT_SECONDS 30   // TankAlarm_Common.h
#define MAX_SENSOR_RECORDS 64         // TankAlarm_Common.h
#define FILESYSTEM_AVAILABLE

// The server's settings, as far as the lifted code reads them: the sketch's struct has many more
// fields, so this one is the test's. The build fails where the lifted code comes to use a field
// that it does not have.
struct ServerConfig {
  bool ftpEnabled;
  bool ftpPassive;
  uint16_t ftpPort;
  char ftpHost[64];
  char ftpUser[32];
  char ftpPass[32];
  char ftpPath[64];
  bool ftpsEnabled;
  uint8_t ftpsTrustMode;
  char ftpsFingerprint[65];
  char ftpsTlsServerName[128];
  // The daily backup: its switch and time of day, and the server's time zone
  bool ftpBackupDaily;
  uint8_t ftpBackupDailyHour;
  uint8_t ftpBackupDailyMinute;
  int16_t dailyTzOffsetMinutes;
  uint8_t dailyDstMode;
  // What the daily backup does not go by: the switch of the backup after a save, and the daily
  // email's time of day. They stand here with other values than the daily backup's, so that code
  // which came to read them in its place is found out by a check.
  bool ftpBackupOnChange;
  uint8_t dailyHour;
  uint8_t dailyMinute;
};
static ServerConfig gConfig;
static bool gPaused = false;  // "Pause Server": the daily backup waits it out
static char gServerUid[48] = {0};
static FtpsClient gFtpsClient;

// The sketch's own structs and its table of the backup's files, lifted by lift_blocks.py: the
// client configuration's snapshot, the FTP session and its result, the table with its entry's
// struct, and the scope that stands in every function that opens an FTP session (what it does is
// in ftpJobBegin() and ftpJobEnd(), which are lifted with the functions below).
static bool ftpJobBegin();
static void ftpJobEnd(bool pausedListener);
#include <ftp_transfer_blocks.inc>
static const size_t kBackupFileCount = sizeof(kBackupFiles) / sizeof(kBackupFiles[0]);

// What a load of a stored file found (TankAlarm_StoredFile.h), as far as the restore asks.
enum TankAlarmStored : uint8_t {
  TANKALARM_STORED_NONE = 0,
  TANKALARM_STORED_READ = 1,
  TANKALARM_STORED_UNREAD = 2,
  TANKALARM_STORED_DAMAGED = 3
};
enum ServerStoreId : uint8_t {
  STORE_CLIENT_CONFIGS = 0,
  STORE_REGISTRY,
  STORE_METADATA,
  STORE_HISTORY_SETTINGS,
  STORE_CALIBRATION,
  STORE_CONTACTS,
  STORE_PANEL_ESTIMATES,
  STORE_COUNT
};
static TankAlarmStored gStored[STORE_COUNT];
#define TANKALARM_STORED_LOAD_ATTEMPTS 3
#define TANKALARM_STORED_LOAD_RETRY_MS 100UL

// The server's own files, by the path the sketch names them with.
static std::map<std::string, std::string> localFiles;
static std::set<std::string> localUnreadable;  // there, and a read of them fails
static std::vector<std::string> localWrites;   // what was written, in its order
static std::map<std::string, std::string> restoredFiles;  // ... and what was written there first
static bool localWriteFails = false;
static std::string localWriteFailsAt;  // of this file alone
static std::string localMoveFailsAt;   // this file cannot be moved aside
static std::string localAsideFailsAt;  // this file, which was moved aside, cannot be put away
static bool writeLocal(const std::string &name, const std::string &text) {
  if (localWriteFails || name == localWriteFailsAt) {
    return false;
  }
  localFiles[name] = text;
  localWrites.push_back(name);
  restoredFiles.insert(std::make_pair(name, text));
  return true;
}
static unsigned markerWrites = 0;

static bool readFileToBuffer(const char *relativePath, char *out, size_t outMax, size_t &outLen, bool &readFailed,
                             bool &tooLarge) {
  readFailed = false;
  tooLarge = false;
  outLen = 0;
  if (localUnreadable.count(relativePath)) {
    readFailed = true;
    return false;
  }
  const std::map<std::string, std::string>::const_iterator it = localFiles.find(relativePath);
  if (it == localFiles.end()) {
    return false;  // not there
  }
  if (it->second.size() >= outMax) {
    tooLarge = true;  // there, and it does not fit
    return false;
  }
  memcpy(out, it->second.data(), it->second.size());
  outLen = it->second.size();
  out[outLen] = 0;
  return true;
}

static bool writeBufferToFile(const char *relativePath, const uint8_t *data, size_t len) {
  return data && len <= FTP_MAX_FILE_BYTES && writeLocal(relativePath, std::string((const char *)data, len));
}

// (The rebuilt cache of client configurations keeps the name that it is written with: the tests
// tell it by that from the file of the same name that the backup holds.)
static const char *localName(const char *fullPath) {
  return strcmp(fullPath, "/fs" CLIENT_CONFIG_CACHE_PATH) != 0 ? fullPath + 3 : fullPath;
}
static bool serverWriteFileAtomic(const char *fullPath, const char *data, size_t len) {
  if (strcmp(fullPath, "/fs" FTP_BACKUP_MARKER_PATH) == 0) {
    // The backup's marker (the sketch's writeFtpBackupMarker()): counted, and kept out of the
    // files that the tests look at.
    ++markerWrites;
    return true;
  }
  return writeLocal(localName(fullPath), std::string(data, len));
}
static void noteSaved(const char *path);
static bool posix_write_file(const char *path, const char *data, size_t len) {
  const bool ok = serverWriteFileAtomic(path, data, len);
  if (ok) noteSaved(path);
  return ok;
}

// The stored files' rules (../stored_file) as the loaders and savers here ask for them.
static void storeNoteLoad(uint8_t store, TankAlarmStored found) { gStored[store] = found; }
struct ServerStoreDef {
  const char *path;
  const char *name;
  uint32_t maxBytes;
  bool refilled;  // true: the clients fill it again. false: a person set it.
};
// (The paths are the sketch's, by which a backup finds a file's store: storeOfBackupFile(), and so
// is which of them a person set: takeUpStoresStartedAnew(). The client configurations, the
// calibration data and the panel estimates are read elsewhere.)
static const ServerStoreDef kServerStores[STORE_COUNT] = {
  {"/fs" CLIENT_CONFIG_CACHE_PATH, "client configurations", 0, false},
  {"/fs" SENSOR_REGISTRY_PATH, "sensor registry", 32768, true},
  {"/fs" CLIENT_METADATA_CACHE_PATH, "client metadata", 16384, true},
  {"/fs/history_settings.json", "history settings", 2048, false},
  {"/fs/calibration_data.txt", "calibration data", 0, false},
  {"/fs" CONTACTS_CONFIG_PATH, "contacts", 32768, false},
  {"/fs" PANEL_ESTIMATES_PATH, "panel estimates", 0, true},
};
static bool storeFits(uint8_t store, size_t bytes) { return bytes <= kServerStores[store].maxBytes; }
// The sketch's mark that a file was started anew (gStoresStartedAnew, among its variables below).
static void markStartedAnew(uint8_t store);
// The sensors' and the clients' file, which the clients fill again, is moved aside when it was not
// read or is damaged. Others that were not read stay, and one of them that is damaged is moved
// aside as .bad. As the sketch's own, it marks a file that gave way to a new one.
static bool storeMaySave(uint8_t store) {
  if (gStored[store] != TANKALARM_STORED_UNREAD && gStored[store] != TANKALARM_STORED_DAMAGED) {
    return true;
  }
  if (store != STORE_REGISTRY && store != STORE_METADATA) {
    if (gStored[store] == TANKALARM_STORED_DAMAGED) {
      // (By the name that the backup reads the file with, which for the cache of the clients'
      // configurations is not the one that localName() gives: see there.)
      const std::string own = kServerStores[store].path + 3;
      if (localFiles.count(own)) {
        localFiles[own + ".bad"] = localFiles[own];
        localFiles.erase(own);
      }
      gStored[store] = TANKALARM_STORED_NONE;
      markStartedAnew(store);
      return true;
    }
    return false;
  }
  const std::string name = localName(kServerStores[store].path);
  if (name == localMoveFailsAt) {
    return false;
  }
  localFiles[name + (gStored[store] == TANKALARM_STORED_DAMAGED ? ".bad" : ".unread")] = localFiles[name];
  localFiles.erase(name);
  localUnreadable.erase(name);
  gStored[store] = TANKALARM_STORED_NONE;
  markStartedAnew(store);
  return true;
}
static void loadClientConfigSnapshots() {}
static void loadCalibrationData() {}
#define POSIX_FILE_IO_AVAILABLE
// The Common library's look at a path and its move aside (TankAlarm_Platform.h,
// TankAlarm_StoredFile.h), on the test's files: by them the sketch finds at a start what was
// moved aside before it, and puts that away (takeUpStoresStartedAnew(), settleStoresStartedAnew()).
// ../panel_server runs the two on the library's own.
static unsigned pathLooks = 0;
static int tankalarm_posix_path_state(const char *path) {
  ++pathLooks;
  return localFiles.count(localName(path)) ? 1 : 0;
}
static std::vector<std::string> putAway;  // what was moved aside, as "<file> <suffix>"
static bool tankalarm_posix_set_aside(const char *path, const char *suffix) {
  const std::string name = localName(path);
  putAway.push_back(name + " " + suffix);
  if (name == localAsideFailsAt) {
    return false;
  }
  if (localFiles.count(name)) {
    localFiles[name + suffix] = localFiles[name];
    localFiles.erase(name);
  }
  return true;
}
static TankAlarmStored tankalarm_posix_read_saved(const char *path, size_t maxBytes, char **outText, size_t *outLen,
                                                  bool *noMemory) {
  *outText = nullptr;
  *outLen = 0;
  *noMemory = false;
  const std::map<std::string, std::string>::const_iterator it = localFiles.find(localName(path));
  if (it == localFiles.end()) {
    return TANKALARM_STORED_NONE;
  }
  if (localUnreadable.count(it->first) || it->second.size() > maxBytes) {
    return TANKALARM_STORED_UNREAD;
  }
  *outText = (char *)hostMalloc(it->second.size() + 1);
  if (!*outText) {
    *noMemory = true;
    return TANKALARM_STORED_UNREAD;
  }
  memcpy(*outText, it->second.c_str(), it->second.size() + 1);
  *outLen = it->second.size();
  return TANKALARM_STORED_READ;
}

// What else the registry's, the client data's and the contacts' code calls
static int hostFileSystem;
static int *mbedFS = &hostFileSystem;
static double hostEpoch = 1766360000.0;  // 2025-12-21
// The server's clock stands still in most tests. Those of the daily backup let it run (setClock()):
// it then goes on from hostEpoch as millis() does.
static bool hostClockRuns = false;
static unsigned long hostClockSetMs = 0;
static double currentEpoch() {
  return hostClockRuns ? hostEpoch + (double)(hostNowMs - hostClockSetMs) / 1000.0 : hostEpoch;
}
static void serialPrintUntrusted(const char *text) { Serial.print(text); }
// The dashboard's log: the test prints each line (printed(), timesPrinted()) and keeps its level
// and its source beside it (levelOf()).
struct DashboardLine {
  std::string message, level, source;
};
static std::vector<DashboardLine> dashboardLog;
static void addServerSerialLog(const char *message, const char *level, const char *source) {
  dashboardLog.push_back(DashboardLine{message ? message : "", level ? level : "", source ? source : ""});
  Serial.println(message);
}

// The level of the dashboard's lines that begin with these words: all of them at one level and
// from this part of the sketch (the FTP code, unless another is named), or "" (also where there
// is no such line).
static std::string levelOf(const std::string &begins, const char *source = "ftp") {
  std::string level;
  bool any = false;
  for (const DashboardLine &line : dashboardLog) {
    if (line.message.compare(0, begins.size(), begins) != 0) {
      continue;
    }
    if (line.source != source || (any && line.level != level)) {
      return "";
    }
    level = line.level;
    any = true;
  }
  return level;
}
static uint32_t gFlashWritesSkippedHash = 0;
static HistorySettings gHistorySettings;
// The backup's look at which of its files are there, for its log alone
static FILE *tankalarm_posix_fopen_saved(const char *fullPath, const char *) {
  return localFiles.count(localName(fullPath)) ? fopen("/dev/null", "rb") : nullptr;
}
static void buildLocalPath(const char *relativePath, char *out, size_t outSize) {
  snprintf(out, outSize, "/fs%s", relativePath);
}

// What the archives are made of, beside the readings in memory: the month's daily summaries as the
// test gives them (a file that fails part way has given its first rows by then), and the list that
// the History page opens an archived client from.
static std::string warmMonthText;  // empty: there is no file of that month
static WarmStatus warmMonthStatus = WARM_OK;
static size_t warmMonthRowsRead = 0;  // of a file that fails
static WarmStatus warmScanMonth(uint16_t, uint8_t, WarmRowVisitor visit, void *ctx, uint32_t *) {
  if (warmMonthText.empty()) {
    return WARM_ABSENT;
  }
  JsonDocument rows;
  CHECK(!deserializeJson(rows, warmMonthText));
  size_t read = 0;
  for (JsonObjectConst row : rows.as<JsonArrayConst>()) {
    if (warmMonthStatus != WARM_OK && read++ == warmMonthRowsRead) {
      break;
    }
    visit(row, nullptr, 0, ctx);
  }
  return warmMonthStatus;
}
static std::vector<std::string> listedArchives;
static bool archiveListFails = false;
static bool appendArchiveManifestEntry(const char *uid, const char *, const char *label, double, double,
                                       const char *ftpFile, uint8_t sensors) {
  if (!archiveListFails) {
    listedArchives.push_back(std::string(uid) + " " + label + " " + ftpFile + " " + std::to_string(sensors));
  }
  return !archiveListFails;
}
static void logTransmission(const char *, const char *, const char *, const char *, const char *) {}
static float roundTo(float value, int decimals) {
  const float multiplier = pow(10, decimals);
  return round(value * multiplier) / multiplier;
}

// The outdoor temperature's store (NwsTemperature.h, tests/host/nws_temp), which is not in a
// backup: a client's entry that findOrCreateClientMetadata() gives to another client takes the
// first one's samples with it.
struct NwsTempStore {
  std::vector<std::string> forgotten;
};
static NwsTempStore gNwsTemp;
static bool gNwsTempDirty = false;
static bool nwsForgetClient(NwsTempStore &store, const char *uid) {
  store.forgotten.push_back(uid);
  return false;  // none of this suite's clients has samples
}

static bool prepareLocalBackupFilesForFtp(FtpResult &) { return true; }
static void ftpsTraceCallback(const char *) {}

#include <ftp_transfer_utils.inc>  // tankalarm_signalIsWeak() of the Common library, made the same way

// As the sketch declares it: a caller that does not ask whether the record is new leaves that out
static SensorRecord *upsertSensorRecord(const char *clientUid, uint8_t sensorIndex, bool *created = nullptr);

// The memory that the sketch itself asks for
static bool sketchHasMemory = true;
static void *sketchMalloc(size_t size) { return sketchHasMemory ? hostMalloc(size) : nullptr; }
#define malloc sketchMalloc
#include <ftp_transfer_lifted.inc>  // the sketch's variables and functions, made the same way

static void markStartedAnew(uint8_t store) {
  gStoresStartedAnew |= (uint16_t)(1u << store);
}
#undef malloc

// As the sketch's flashNoteRamImageSaved(), which ../flash_save tests: the file holds what memory
// holds, and nothing of it is left to save.
static void noteSaved(const char *path) {
  if (strcmp(path, "/fs" SENSOR_REGISTRY_PATH) == 0) {
    gSensorRegistryDirty = false;
  } else if (strcmp(path, "/fs" CLIENT_METADATA_CACHE_PATH) == 0) {
    gClientMetadataDirty = false;
  }
}

static_assert(kLongestCommandLine == FTP_COMMAND_LINE_BYTES - 1, "the server's longest line is the sketch's");

// ============================================================================
// What the tests share
// ============================================================================
static const char *const kUid = "dev:860322068012345";
static const std::string kBase = "/tankalarm/server/dev_860322068012345";

static void resetWorld() {
  gFtpsClient.reset();  // closes a session that a test left open, on the server it was made on
  server = FakeFtpServer();
  Serial.printed.clear();
  dashboardLog.clear();
  localFiles.clear();
  localUnreadable.clear();
  localWrites.clear();
  restoredFiles.clear();
  localWriteFails = false;
  localWriteFailsAt.clear();
  localMoveFailsAt.clear();
  localAsideFailsAt.clear();
  putAway.clear();
  pathLooks = 0;
  markerWrites = 0;
  gWebServer = EthernetServer();
  Ethernet.up = true;
  hostTicker.attached = false;
  hostTicker.attaches = 0;
  hostTicker.detaches = 0;
  startWatchdog();

  memset(&gConfig, 0, sizeof(gConfig));
  gConfig.ftpEnabled = true;
  gConfig.ftpPassive = true;
  gConfig.ftpPort = 21;
  strlcpy(gConfig.ftpHost, "192.168.77.1", sizeof(gConfig.ftpHost));
  strlcpy(gConfig.ftpUser, "ftptest", sizeof(gConfig.ftpUser));
  strlcpy(gConfig.ftpPass, "secret", sizeof(gConfig.ftpPass));
  strlcpy(gConfig.ftpPath, "/tankalarm/server", sizeof(gConfig.ftpPath));
  strlcpy(gConfig.ftpsFingerprint, "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff",
          sizeof(gConfig.ftpsFingerprint));
  strlcpy(gServerUid, kUid, sizeof(gServerUid));

  gClientConfigCount = 0;
  memset(gClientConfigs, 0, sizeof(gClientConfigs));
  for (int store = 0; store < STORE_COUNT; ++store) {
    gStored[store] = TANKALARM_STORED_READ;
    gStoreNoMemory[store] = gStoreRetried[store] = false;
    gStoreRetryMillis[store] = 0;
  }
  gPanelEstimatesRestored = false;
  gContactsCache = String();
  gContactsCacheValid = false;
  gSensorRecordCount = 0;
  initSensorHashTable();
  gClientMetadataCount = 0;
  gHistorySettings = HistorySettings{90, 24, true, 3, 0.0, 0.0, 0};
  gHistorySettingsLastHash = 0;
  gLastDailyRollupDate = 0;
  gSensorHistoryCount = 0;
  alarmLogCount = alarmLogWriteIndex = 0;
  warmMonthText.clear();
  warmMonthStatus = WARM_OK;
  listedArchives.clear();
  archiveListFails = false;
  hostEpoch = 1766360000.0;
  hostClockRuns = false;
  gSensorRegistryDirty = false;
  gClientMetadataDirty = false;
  gBackupInProgress = false;
  gPendingFtpBackup = false;
  gPendingFtpBackupSinceMs = 0;
  // The daily backup: off, as in a server's first settings, and the server has just started
  gConfig.ftpBackupDailyHour = FTP_DAILY_BACKUP_HOUR_DEFAULT;
  gConfig.ftpBackupDailyMinute = FTP_DAILY_BACKUP_MINUTE_DEFAULT;
  gConfig.dailyHour = 6;  // the daily email's, another time of day
  gConfig.dailyMinute = 30;
  gDailyFtpBackupSeenEpoch = 0.0;
  gDailyFtpBackupLookMs = hostNowMs;
  gPendingFtpBackupIsDaily = false;
  gFtpBackupSinceDailyLook = false;
  gFtpBackupMarkerOff = false;
  gFtpBackupUnattended = false;
  gStoresStartedAnew = 0;
  gPaused = false;
  memset(gFtpFileBuffer, '#', sizeof(gFtpFileBuffer));
}

// How many commands the server took that start with this.
static unsigned logged(const std::string &start) {
  unsigned count = 0;
  for (size_t i = 0; i < server.log.size(); ++i) {
    count += server.log[i].compare(0, start.size(), start) == 0 ? 1 : 0;
  }
  return count;
}

// Nothing of a job is left behind: the guard is off and the listener is as it was found.
static void checkNoJobLeft() {
  CHECK(gFtpGuardDepth == 0);
  CHECK(!gFtpGuardTicking);
  CHECK(gFtpGuardKicksLeft == 0);
  CHECK(!hostTicker.attached);
  CHECK(hostTicker.attaches == hostTicker.detaches);
  CHECK(!gBackupInProgress);
  CHECK(gWebServer.listening);
  CHECK(gWebServer.begins == gWebServer.ends);
}

static bool login(bool useFtps, FtpSession &session) {
  char err[128];
  err[0] = '\0';
  return useFtps ? ftpsConnectAndLogin(err, sizeof(err)) : ftpConnectAndLogin(session, err, sizeof(err));
}

static void logout(bool useFtps, FtpSession &session) {
  if (useFtps) {
    ftpsQuit();
  } else {
    ftpQuit(session);
  }
}

// The log of the server with the three names of an upload made short: P for "<name>.part", V for
// "<name>.prev", N for the name. "STOR P 150|end 226|..."
static std::string story(const std::string &name) {
  std::string out;
  for (size_t i = 0; i < server.log.size(); ++i) {
    std::string entry = server.log[i];
    replaceAll(entry, name + ".part", "P");
    replaceAll(entry, name + ".prev", "V");
    replaceAll(entry, name, "N");
    replaceAll(entry, " -> ", " ");
    if (!out.empty()) {
      out += "|";
    }
    out += entry;
  }
  return out;
}

// Is a plain FTP session in step: does a command get its own reply, and not one that an earlier
// command left behind?
static unsigned gProbeNo = 0;
static bool plainInStep(FtpSession &session) {
  char cmd[40];
  char want[40];
  ++gProbeNo;
  snprintf(cmd, sizeof(cmd), "ECHO probe%u", gProbeNo);
  snprintf(want, sizeof(want), "299 probe%u", gProbeNo);
  int code = 0;
  char msg[64];
  if (!ftpSendCommand(session, cmd, code, msg, sizeof(msg))) {
    return false;
  }
  return code == 299 && strcmp(msg, want) == 0;
}

// After a step, whatever it answered: the session is open and in step, or it has ended and what
// is asked of it next costs neither a command nor time.
static void checkSessionAfter(bool useFtps, FtpSession &session, bool stepFailed) {
  if (useFtps) {
    // What the sketch reads of the session after a failed step is what became of it.
    if (stepFailed) {
      CHECK(ftpRemoteSessionLost(session, true) == !gFtpsClient.isOpen());
    }
    if (!gFtpsClient.isOpen()) {
      const unsigned long at = hostNowMs;
      const size_t logged = server.log.size();
      size_t bytes = 0;
      CHECK(ftpRemoteSize(session, true, "/any", bytes) == FTP_SIZE_SESSION_LOST);
      CHECK(hostNowMs == at && server.log.size() == logged);
    }
    return;
  }
  hostPass(2 * server.lateMs);  // a reply that was late has come by now, if it can still come
  if (session.ctrl.connected()) {
    CHECK(plainInStep(session));
    CHECK(plainInStep(session));
  } else {
    const unsigned long at = hostNowMs;
    const size_t logged = server.log.size();
    CHECK(ftpRemoteSessionLost(session, false));
    int code = 0;
    char msg[32];
    CHECK(!ftpSendCommand(session, "ECHO after", code, msg, sizeof(msg)));
    size_t bytes = 0;
    CHECK(ftpRemoteSize(session, false, "/any", bytes) == FTP_SIZE_SESSION_LOST);
    CHECK(hostNowMs == at && server.log.size() == logged);
  }
}

// ============================================================================
// The plain FTP helpers
// ============================================================================
static void testPlainSession() {
  resetWorld();
  server.dirs.insert("/b");
  server.banner = "220-Welcome\r\n220-to the test's server\r\n220 Ready";
  FtpSession session;
  char err[128];
  err[0] = '\0';
  CHECK(ftpConnectAndLogin(session, err, sizeof(err)));
  CHECK(server.log.size() == 4 && server.log[1] == "USER ftptest -> 331" && server.log[2] == "PASS secret -> 230" &&
        server.log[3] == "TYPE I -> 200");
  CHECK(plainInStep(session));  // the banner's three lines were one reply

  // A file there and back.
  const std::string text = "0123456789";
  CHECK(ftpStoreBuffer(session, "/b/a.txt", (const uint8_t *)text.data(), text.size(), err, sizeof(err)));
  CHECK(server.files["/b/a.txt"] == text);
  CHECK(!ftpRemoteStoreNotTaken(session, false));
  char out[32];
  size_t outLen = 99;
  CHECK(ftpRetrieveBuffer(session, "/b/a.txt", out, 11, outLen, err, sizeof(err)));
  CHECK(outLen == 10 && text == out);
  CHECK(plainInStep(session));

  // A file that does not fit: refused, and the transfer's reply is read, so the session goes on.
  memset(out, '#', sizeof(out));
  CHECK(!ftpRetrieveBuffer(session, "/b/a.txt", out, 10, outLen, err, sizeof(err)));
  CHECK(strcmp(err, "File too large") == 0);
  CHECK(out[10] == '#');  // nothing past the room
  CHECK(session.ctrl.connected() && plainInStep(session));

  // No such file, and a folder that is not there: refused by the server, the session goes on.
  CHECK(!ftpRetrieveBuffer(session, "/b/none.txt", out, sizeof(out), outLen, err, sizeof(err)));
  CHECK(strcmp(err, "RETR rejected") == 0 && plainInStep(session));
  CHECK(!ftpStoreBuffer(session, "/nowhere/a.txt", (const uint8_t *)text.data(), text.size(), err, sizeof(err)));
  CHECK(strcmp(err, "STOR rejected: 550 Permission denied") == 0);  // with the server's words
  CHECK(ftpRemoteStoreNotTaken(session, false));                    // refused, and the session goes on
  CHECK(plainInStep(session));
  CHECK(server.files.count("/nowhere/a.txt") == 0);
  // Nothing to store is no STOR, and no STOR that the server did not take.
  CHECK(!ftpStoreBuffer(session, "/b/a.txt", (const uint8_t *)text.data(), 0, err, sizeof(err)));
  CHECK(strcmp(err, "No data to upload") == 0 && !ftpRemoteStoreNotTaken(session, false));

  // A write that was short: the server's reply to what came is read all the same.
  server.arm(0, NO_FAULT);
  server.cutTransfer = 1;
  server.cutKeeps = 4;
  server.cutReply = 426;
  server.cutShortWrite = true;
  CHECK(!ftpStoreBuffer(session, "/b/short.txt", (const uint8_t *)text.data(), text.size(), err, sizeof(err)));
  CHECK(strcmp(err, "Short write") == 0);
  CHECK(server.files["/b/short.txt"] == "0123");
  CHECK(ftpRemoteStoreNotTaken(session, false));
  CHECK(session.ctrl.connected() && plainInStep(session));
  // The same where the server answers 226 for the part that came.
  server.arm(0, NO_FAULT);
  server.cutReply = 226;
  CHECK(!ftpStoreBuffer(session, "/b/short.txt", (const uint8_t *)text.data(), text.size(), err, sizeof(err)));
  CHECK(strcmp(err, "Short write") == 0 && session.ctrl.connected() && plainInStep(session));
  CHECK(ftpRemoteStoreNotTaken(session, false));
  // A file that came whole as far as the write tells, and the server says that it did not: the
  // server may hold all of it, so this is not an upload that it did not take.
  server.arm(0, NO_FAULT);
  server.cutReply = 426;
  server.cutShortWrite = false;
  CHECK(!ftpStoreBuffer(session, "/b/short.txt", (const uint8_t *)text.data(), text.size(), err, sizeof(err)));
  CHECK(strcmp(err, "STOR completion failed") == 0 && session.ctrl.connected() && plainInStep(session));
  CHECK(!ftpRemoteStoreNotTaken(session, false));
  server.cutTransfer = 0;

  // The data connection is not answered: nothing is owed, the session goes on.
  server.arm(0, NO_FAULT);
  server.refuseDataConnectNo = 1;
  CHECK(!ftpStoreBuffer(session, "/b/a.txt", (const uint8_t *)"new", 3, err, sizeof(err)));
  CHECK(strcmp(err, "Data connect failed") == 0 && plainInStep(session));
  CHECK(server.files["/b/a.txt"] == text);
  CHECK(!ftpRemoteStoreNotTaken(session, false));  // it tells nothing of the server's file
  server.refuseDataConnectNo = 0;

  // MKD: made, there already, and under a folder that is not there.
  CHECK(ftpMakeDir(session, "/b/c", err, sizeof(err)) && server.dirs.count("/b/c") == 1);
  CHECK(!ftpMakeDir(session, "/b/c", err, sizeof(err)) && strncmp(err, "MKD 550", 7) == 0);
  CHECK(!ftpMakeDir(session, "/x/y", err, sizeof(err)) && server.dirs.count("/x/y") == 0);
  CHECK(!ftpMakeDir(session, "", err, sizeof(err)) && strcmp(err, "MKD: empty dir") == 0);
  CHECK(plainInStep(session));

  // A reply that comes late. The command gives up after FTP_TIMEOUT_MS and the session ends
  // there: the reply, when it comes, is no command's. (It used to be read as the next one's.)
  server.lateMs = FTP_TIMEOUT_MS + 700;
  server.arm(1, LATE);
  int code = 0;
  char msg[64];
  unsigned long at = hostNowMs;
  CHECK(!ftpSendCommand(session, "ECHO one", code, msg, sizeof(msg)));
  CHECK(hostNowMs - at >= FTP_TIMEOUT_MS && hostNowMs - at < FTP_TIMEOUT_MS + 100);
  CHECK(!session.ctrl.connected());
  hostPass(2000);
  at = hostNowMs;
  CHECK(!ftpSendCommand(session, "ECHO two", code, msg, sizeof(msg)) && msg[0] == '\0');
  CHECK(hostNowMs == at);  // asked of an ended session: no command, no wait
  CHECK(server.log.size() == 1);
  ftpQuit(session);
  CHECK(server.log.size() == 1);  // and no QUIT

  // A transfer whose last reply does not come ends the session too.
  CHECK(ftpConnectAndLogin(session, err, sizeof(err)));
  server.arm(3, SILENT);  // PASV, STOR's 150, and the reply at the transfer's end
  CHECK(!ftpStoreBuffer(session, "/b/a.txt", (const uint8_t *)"new text", 8, err, sizeof(err)));
  CHECK(strcmp(err, "STOR completion failed") == 0 && !session.ctrl.connected());
  CHECK(!ftpRemoteStoreNotTaken(session, false));
  // So does a STOR whose own reply does not come, and a short write whose reply does not.
  CHECK(ftpConnectAndLogin(session, err, sizeof(err)));
  server.arm(2, SILENT);
  CHECK(!ftpStoreBuffer(session, "/b/a.txt", (const uint8_t *)"new text", 8, err, sizeof(err)));
  CHECK(strcmp(err, "STOR rejected") == 0 && !session.ctrl.connected());
  CHECK(!ftpRemoteStoreNotTaken(session, false));
  CHECK(ftpConnectAndLogin(session, err, sizeof(err)));
  server.arm(3, SILENT);
  server.cutTransfer = 1;
  server.cutKeeps = 4;
  server.cutShortWrite = true;
  CHECK(!ftpStoreBuffer(session, "/b/a.txt", (const uint8_t *)"new text", 8, err, sizeof(err)));
  CHECK(strcmp(err, "Short write") == 0 && !session.ctrl.connected());
  CHECK(!ftpRemoteStoreNotTaken(session, false));
  server.cutTransfer = 0;
  server.cutShortWrite = false;
  server.files["/b/a.txt"] = text;
  CHECK(ftpConnectAndLogin(session, err, sizeof(err)));
  server.arm(3, SILENT);
  CHECK(!ftpRetrieveBuffer(session, "/b/a.txt", out, sizeof(out), outLen, err, sizeof(err)));
  CHECK(strcmp(err, "RETR completion failed") == 0 && !session.ctrl.connected());

  // No banner: the connection is closed, not left half open.
  server.arm(1, SILENT);
  CHECK(!ftpConnectAndLogin(session, err, sizeof(err)));
  CHECK(strcmp(err, "No welcome banner") == 0 && !session.ctrl.connected());

  // A host that does not answer.
  server.reachable = false;
  CHECK(!ftpConnectAndLogin(session, err, sizeof(err)) && strcmp(err, "FTP connect failed") == 0);
  server.reachable = true;

  // QUIT says goodbye and closes.
  CHECK(ftpConnectAndLogin(session, err, sizeof(err)));
  server.arm(0, NO_FAULT);
  ftpQuit(session);
  CHECK(server.log.size() == 1 && server.log[0] == "QUIT -> 221" && !session.ctrl.connected());
  CHECK(!hostDog.bitten);
}

// ============================================================================
// The small parts
// ============================================================================
static void testSizeReply() {
  size_t bytes = 77;
  CHECK(ftpParseSizeReply("213 1036", bytes) && bytes == 1036);
  CHECK(ftpParseSizeReply("213 0", bytes) && bytes == 0);
  CHECK(ftpParseSizeReply("213  24576", bytes) && bytes == 24576);
  CHECK(ftpParseSizeReply("213 1036 bytes", bytes) && bytes == 1036);
  CHECK(ftpParseSizeReply("213 4294967295", bytes) && bytes == 4294967295UL);
  CHECK(!ftpParseSizeReply("213 4294967296", bytes) && bytes == 0);    // more than 32 bits count
  CHECK(!ftpParseSizeReply("213 99999999999999999999", bytes) && bytes == 0);
  bytes = 77;
  CHECK(!ftpParseSizeReply("213", bytes) && bytes == 0);
  CHECK(!ftpParseSizeReply("213 ", bytes));
  CHECK(!ftpParseSizeReply("213 -5", bytes));
  CHECK(!ftpParseSizeReply("213 size 5", bytes));
  CHECK(!ftpParseSizeReply("213-File status\n213 5", bytes));  // a reply of several lines is none to SIZE
  CHECK(!ftpParseSizeReply("550 No such file", bytes));
  CHECK(!ftpParseSizeReply("", bytes));
  CHECK(!ftpParseSizeReply(nullptr, bytes));
}

static void testPartPath() {
  char out[FTP_REMOTE_PATH_MAX + 1];
  CHECK(ftpUploadPartPath("/a/b.json", out, sizeof(out)) && strcmp(out, "/a/b.json.part") == 0);
  CHECK(!ftpUploadPartPath("", out, sizeof(out)));
  CHECK(!ftpUploadPartPath(nullptr, out, sizeof(out)));
  CHECK(!ftpUploadPartPath("/a/b.json", nullptr, sizeof(out)));
  // The longest: with the suffix on it fills the longest path a command is sent for.
  const size_t suffix = strlen(FTP_UPLOAD_PART_SUFFIX);
  const std::string longest = "/" + std::string(FTP_REMOTE_PATH_MAX - suffix - 1, 'p');
  CHECK(ftpUploadPartPath(longest.c_str(), out, sizeof(out)) && strlen(out) == FTP_REMOTE_PATH_MAX);
  CHECK(std::string(out) == longest + FTP_UPLOAD_PART_SUFFIX);
  const std::string tooLong = longest + "p";
  CHECK(!ftpUploadPartPath(tooLong.c_str(), out, sizeof(out)));
  char small[12];
  CHECK(!ftpUploadPartPath("/a/b.json", small, sizeof(small)));  // 14 characters and the 0 do not fit 12
  char room[32];
  memset(room, '#', sizeof(room));
  CHECK(!ftpUploadPartPath("/a/b.json", room, 14) && room[0] == '#');  // nor 14: the 0 needs the 15th
  CHECK(ftpUploadPartPath("/a/b.json", room, 15) && strcmp(room, "/a/b.json.part") == 0 && room[15] == '#');
  char roomy[FTP_REMOTE_PATH_MAX + 16];
  CHECK(ftpUploadPartPath(longest.c_str(), roomy, sizeof(roomy)));
  CHECK(!ftpUploadPartPath(tooLong.c_str(), roomy, sizeof(roomy)));  // the limit is the command's, not the room's
  // The other suffix, by the function both are made with.
  CHECK(ftpPathWithSuffix("/a/b.json", FTP_UPLOAD_PREV_SUFFIX, out, sizeof(out)) && strcmp(out, "/a/b.json.prev") == 0);
  CHECK(ftpPathWithSuffix(longest.c_str(), FTP_UPLOAD_PREV_SUFFIX, out, sizeof(out)));
  CHECK(!ftpPathWithSuffix(tooLong.c_str(), FTP_UPLOAD_PREV_SUFFIX, out, sizeof(out)));
  CHECK(ftpPathWithSuffix(tooLong.c_str(), "", out, sizeof(out)) && tooLong == out);
  memset(out, '#', sizeof(out));
  CHECK(!ftpPathWithSuffix(tooLong.c_str(), ".prevs", out, sizeof(out)) && out[0] == '#');  // nothing is written
  CHECK(strlen(FTP_UPLOAD_PREV_SUFFIX) <= suffix);
  // A four-letter command, a blank and the longest path fill the plain FTP code's command line,
  // and that is as long as the FTPS library's (192 bytes with the 0 at the end).
  CHECK(strlen("STOR ") + FTP_REMOTE_PATH_MAX + 1 == FTP_COMMAND_LINE_BYTES);
  CHECK(FTP_COMMAND_LINE_BYTES == 192);
  // The longest path that the server builds for an upload has room for the suffix: a removed
  // client's archive, with an FTP path as long as the settings take (63), a Notecard's id (19)
  // and a site name of 23 characters (the review's case: 157 with the suffix on).
  const std::string archive = "/" + std::string(62, 'b') + "/dev_860322068012345/archived_clients/" + std::string(23, 's') +
                              "_202601-202612_68012345.json";
  CHECK(archive.size() == 152);
  CHECK(ftpUploadPartPath(archive.c_str(), out, sizeof(out)) && strlen(out) == 157);
}

static void testWholeJson() {
  const std::string object = "{\"server\":{\"name\":\"Tank \\\"A\\\" {1}\",\"ports\":[80,21,{\"x\":null}],\"on\":true},\"n\":-1.5e3}";
  const std::string array = "[{\"c\":\"dev:1\",\"k\":0,\"l\":\"North [2]\"},{\"c\":\"dev:2\",\"k\":1,\"l\":\"\"}]";
  CHECK(ftpIsWholeJson(object.data(), object.size()));
  CHECK(ftpIsWholeJson(array.data(), array.size()));
  // Every cut of them is not whole: that is what a cut upload, or a cut download, leaves.
  for (size_t cut = 0; cut < object.size(); ++cut) {
    CHECK(!ftpIsWholeJson(object.data(), cut));
  }
  for (size_t cut = 0; cut < array.size(); ++cut) {
    CHECK(!ftpIsWholeJson(array.data(), cut));
  }
  // Blanks around it, as a file may have.
  const std::string spaced = " \r\n\t" + object + "\n";
  CHECK(ftpIsWholeJson(spaced.data(), spaced.size()));
  // Bytes over 0x7F are a text's own (a site's name in UTF-8), and no end of what is read.
  const std::string accents = "{\"site\":\"M\xc3\xbcller Hof \xe2\x84\x96 3\",\"raw\":\"\xff\x80\"}";
  CHECK(ftpIsWholeJson(accents.data(), accents.size()));
  for (size_t cut = 0; cut < accents.size(); ++cut) {
    CHECK(!ftpIsWholeJson(accents.data(), cut));
  }
  // Not a file of the backup: a bare value, a text, nothing.
  CHECK(!ftpIsWholeJson("", 0));
  CHECK(!ftpIsWholeJson("   ", 3));
  CHECK(!ftpIsWholeJson("12", 2));
  CHECK(!ftpIsWholeJson("null", 4));
  CHECK(!ftpIsWholeJson("\"text\"", 6));
  CHECK(!ftpIsWholeJson("uid\tsite\n", 9));
  CHECK(!ftpIsWholeJson("{\"a\":1]", 7));
  CHECK(!ftpIsWholeJson("{\"a\" 1}", 7));
  CHECK(!ftpIsWholeJson("[1,2", 4));
  // The length counts, not a 0: the buffer holds the file before's text behind this one's.
  const std::string behind = "{\"a\":1}{\"left\":\"over";
  CHECK(ftpIsWholeJson(behind.data(), 7));
  // One text, and nothing after it but blanks: a second text, or the start of one, is what two
  // uploads leave in one file.
  for (size_t len = 8; len <= behind.size(); ++len) {
    CHECK(!ftpIsWholeJson(behind.data(), len));
  }
  CHECK(!ftpIsWholeJson("{\"a\":1}{\"b\":2}", 14));
  CHECK(!ftpIsWholeJson("{\"a\":1} x", 9));
  CHECK(!ftpIsWholeJson("{\"a\":1}}", 8));
  CHECK(!ftpIsWholeJson("[1,2]]", 6));
  CHECK(!ftpIsWholeJson("[1,2],", 6));
  CHECK(!ftpIsWholeJson("[1,2]\n[3]", 9));
  CHECK(!ftpIsWholeJson("{\"a\":1}\n0", 9));
  CHECK(ftpIsWholeJson("{\"a\":1}\r\n\t \n", 12));
  CHECK(ftpIsWholeJson("[1,2] ", 6));
  const std::string zeroBehind("{\"a\":1}\0", 8);  // a 0 is no blank
  CHECK(zeroBehind.size() == 8 && !ftpIsWholeJson(zeroBehind.data(), zeroBehind.size()));
  // A 0 byte ends what ArduinoJson reads, wherever it stands: between two texts, before the
  // first, in a name, in a value. No text with one in it is whole.
  for (size_t at = 0; at <= object.size(); ++at) {
    std::string zeroIn = object;
    zeroIn.insert(at, 1, '\0');
    CHECK(!ftpIsWholeJson(zeroIn.data(), zeroIn.size()));
    if (at < object.size()) {
      zeroIn = object;
      zeroIn[at] = '\0';
      CHECK(!ftpIsWholeJson(zeroIn.data(), zeroIn.size()));
    }
  }
  // ...also behind a text that is as large as the reader takes at a time, and larger.
  for (size_t fill = 1; fill <= 700; fill += 233) {
    const std::string big = "{\"k\":\"" + std::string(fill, 'x') + "\"}";
    CHECK(ftpIsWholeJson(big.data(), big.size()));
    const std::string bigAndMore = big + "{";
    CHECK(!ftpIsWholeJson(bigAndMore.data(), bigAndMore.size()));
    const std::string bigAndBlank = big + "\n";
    CHECK(ftpIsWholeJson(bigAndBlank.data(), bigAndBlank.size()));
  }
  // As deep as the server's own loaders read (ArduinoJson's 10 levels), and no deeper.
  const std::string deep10 = std::string(10, '[') + std::string(10, ']');
  const std::string deep11 = std::string(11, '[') + std::string(11, ']');
  CHECK(ftpIsWholeJson(deep10.data(), deep10.size()));
  CHECK(!ftpIsWholeJson(deep11.data(), deep11.size()));
  // A file as large as a backup's largest is read without memory for what it holds.
  std::string large = "[";
  while (large.size() < FTP_MAX_FILE_BYTES - 64) {
    large += "{\"c\":\"dev:860322068012345\",\"k\":3,\"l\":\"Tank\",\"v\":12.5},";
  }
  large += "{}]";
  CHECK(ftpIsWholeJson(large.data(), large.size()));
  CHECK(!ftpIsWholeJson(large.data(), large.size() - 1));
  CHECK(!ftpIsWholeJson(large.data(), large.size() / 2));
  large += "[";
  CHECK(!ftpIsWholeJson(large.data(), large.size()));
}

// A text that ends at its 0, as one field of a line.
static bool oneLineField(const std::string &text) {
  return ftpIsOneLineField(text.data(), text.size());
}

static void testOneLineField() {
  CHECK(oneLineField(""));
  CHECK(oneLineField("{\"site\":\"North Tank\",\"n\":1.5}"));
  CHECK(oneLineField("caf\xc3\xa9 \x7f"));  // bytes over 0x7F are a text's own, and DEL breaks no line
  CHECK(!oneLineField("{\"site\":\t\"North\"}"));
  CHECK(!oneLineField("{\"site\":\"North\"}\n"));
  CHECK(!oneLineField("\r{}"));
  CHECK(oneLineField("{ }"));
  // The tab, the two line ends and the 0 byte, wherever they stand, and no other character. What
  // else is below 0x20 the server writes into a text as it is (below), and a line of the cache
  // holds it.
  for (int c = 0; c < 0x100; ++c) {
    const bool breaks = c == '\t' || c == '\n' || c == '\r' || c == '\0';
    const char within[3] = {'{', (char)c, '}'};
    const char first[2] = {(char)c, '}'};
    const char last[2] = {'{', (char)c};
    CHECK(ftpIsOneLineField(within, sizeof(within)) == !breaks);
    CHECK(ftpIsOneLineField(first, sizeof(first)) == !breaks);
    CHECK(ftpIsOneLineField(last, sizeof(last)) == !breaks);
  }
  // The length counts, and no 0: what stands behind a 0 byte is looked at as far as the length
  // goes, and nothing behind the length is.
  const std::string hidden = std::string("{\"site\":\"new\"}") + '\0' + "{\"cut\":";
  CHECK(hidden.size() == 22 && strlen(hidden.c_str()) == 14);
  CHECK(ftpIsOneLineField(hidden.data(), 14));
  for (size_t len = 15; len <= hidden.size(); ++len) {
    CHECK(!ftpIsOneLineField(hidden.data(), len));
  }
  CHECK(ftpIsOneLineField("{}\t\n", 2));
  CHECK(ftpIsOneLineField("\t", 0));
  // What the server writes for a configuration is such a field, and one whole JSON text,
  // whatever a text in it holds: a restore takes back what a backup stored. (serializeJson()
  // is what writes a configuration, in dispatchClientConfig(). A 0 byte in a text it writes
  // as \u0000, so that no text of the server's own has the byte itself.)
  for (int c = 0; c < 0x100; ++c) {
    const std::string held = std::string("a") + (char)c + "b";
    JsonDocument doc;
    doc["site"] = held;
    doc["monitors"].to<JsonArray>().add(held);
    std::string text;
    serializeJson(doc, text);
    CHECK(text.size() >= 30);
    CHECK(text.find('\0') == std::string::npos);
    CHECK(ftpIsOneLineField(text.data(), text.size()));
    CHECK(ftpIsWholeJson(text.data(), text.size()));
    JsonDocument back;
    CHECK(deserializeJson(back, text) == DeserializationError::Ok && back["site"].as<std::string>() == held);
  }
}

static void testRestoredFileUsable() {
  char why[48];
  why[0] = '\0';
  CHECK(!ftpRestoredFileUsable("server_config.json", "", 0, why, sizeof(why)));
  CHECK(strcmp(why, "empty on the server") == 0);
  CHECK(!ftpRestoredFileUsable("calibration_log.txt", "", 0, why, sizeof(why)));
  CHECK(ftpRestoredFileUsable("server_config.json", "{\"a\":1}", 7, why, sizeof(why)));
  CHECK(!ftpRestoredFileUsable("server_config.json", "{\"a\":1", 6, why, sizeof(why)));
  CHECK(strcmp(why, "not a whole JSON file") == 0);
  CHECK(ftpRestoredFileUsable("sensor_registry.json", "[{\"a\":1}]", 9, why, sizeof(why)));
  CHECK(!ftpRestoredFileUsable("sensor_registry.json", "[{\"a\":1}", 8, why, sizeof(why)));
  // The files of lines have no end that their text could tell: taken when not empty.
  CHECK(ftpRestoredFileUsable("calibration_log.txt", "a line\nhalf a li", 16, why, sizeof(why)));
  CHECK(ftpRestoredFileUsable("panel_estimates.ndjson", "{\"a\":1}\n{\"a\":", 13, why, sizeof(why)));
  CHECK(ftpRestoredFileUsable("json", "x", 1, why, sizeof(why)));
  CHECK(!ftpRestoredFileUsable(".json", "x", 1, why, sizeof(why)));
  // Every file of the backup that is named .json is checked as one.
  unsigned jsonFiles = 0;
  for (size_t i = 0; i < kBackupFileCount; ++i) {
    const std::string name = kBackupFiles[i].remoteName;
    const bool json = name.size() > 5 && name.compare(name.size() - 5, 5, ".json") == 0;
    jsonFiles += json ? 1 : 0;
    CHECK(ftpRestoredFileUsable(name.c_str(), "{\"cut\":", 7, why, sizeof(why)) == !json);
  }
  CHECK(jsonFiles == 6);
  // A 0 byte is in no file that this server wrote. With one in it, wherever it stands, a file is
  // not taken, a file of lines no more than a JSON file, and the byte is the reason given.
  for (size_t i = 0; i < kBackupFileCount; ++i) {
    const std::string name = kBackupFiles[i].remoteName;
    const bool json = name.size() > 5 && name.compare(name.size() - 5, 5, ".json") == 0;
    const std::string good = json ? "{\"a\":[1,2]}" : "dev:1\tline one\nline two\n";
    CHECK(ftpRestoredFileUsable(name.c_str(), good.data(), good.size(), why, sizeof(why)));
    for (size_t at = 0; at <= good.size(); ++at) {
      std::string bad = good;
      bad.insert(at, 1, '\0');
      why[0] = '\0';
      CHECK(!ftpRestoredFileUsable(name.c_str(), bad.data(), bad.size(), why, sizeof(why)));
      CHECK(strcmp(why, "a 0 byte in the file") == 0);
      if (at < good.size()) {
        bad = good;
        bad[at] = '\0';
        CHECK(!ftpRestoredFileUsable(name.c_str(), bad.data(), bad.size(), why, sizeof(why)));
      }
    }
  }
  // What stands before the byte can be a whole text, and what stands behind it anything.
  const std::string hidden = std::string("{\"site\":\"new\"}") + '\0' + "{\"cut\":";
  CHECK(ftpRestoredFileUsable("server_config.json", hidden.data(), 14, why, sizeof(why)));
  CHECK(!ftpRestoredFileUsable("server_config.json", hidden.data(), hidden.size(), why, sizeof(why)));
  CHECK(!ftpRestoredFileUsable("client_config_cache.txt", hidden.data(), hidden.size(), why, sizeof(why)));
  // The length counts: a 0 behind it is the buffer's, not the file's.
  CHECK(ftpRestoredFileUsable("calibration_log.txt", "a line\n\0", 7, why, sizeof(why)));
}

// ============================================================================
// Folders, level by level
// ============================================================================
static void testMakeDirs() {
  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    gScenario = useFtps ? "ftpMakeDirs over FTPS" : "ftpMakeDirs over plain FTP";
    resetWorld();
    FtpSession session;
    CHECK(login(useFtps, session));
    char err[128];
    err[0] = '\0';

    // A server that never had the path: one MKD for all of it is refused, level by level it is made.
    server.arm(0, NO_FAULT);
    CHECK(ftpMakeDirs(session, useFtps, kBase.c_str(), err, sizeof(err)));
    CHECK(server.dirs.count("/tankalarm") && server.dirs.count("/tankalarm/server") && server.dirs.count(kBase));
    CHECK(story("(no file)") == "MKD /tankalarm 257|MKD /tankalarm/server 257|MKD " + kBase + " 257");

    // All of it is there: the server refuses each level, which is no fault. What the last level's
    // answer makes of it is the caller's to log (plain FTP tells the refusal, the FTPS library
    // takes "exists" for done where the server's words say so).
    server.arm(0, NO_FAULT);
    const bool again = ftpMakeDirs(session, useFtps, kBase.c_str(), err, sizeof(err));
    CHECK(server.log.size() == 3);
    CHECK(!again && err[0] != '\0');
    if (useFtps) {
      server.mkdExistsReply = "550 File exists";
      CHECK(ftpMakeDirs(session, useFtps, kBase.c_str(), err, sizeof(err)));
      server.mkdExistsReply = "521 Directory already exists";
      CHECK(ftpMakeDirs(session, useFtps, kBase.c_str(), err, sizeof(err)));
    }

    // One level more under what is there, a slash at the end, a relative path, doubled slashes.
    server.arm(0, NO_FAULT);
    CHECK(ftpMakeDirs(session, useFtps, (kBase + "/history").c_str(), err, sizeof(err)));
    CHECK(server.dirs.count(kBase + "/history") == 1 && server.log.size() == 4);
    server.arm(0, NO_FAULT);
    CHECK(ftpMakeDirs(session, useFtps, "/x/y/", err, sizeof(err)));
    CHECK(server.dirs.count("/x") && server.dirs.count("/x/y") && server.log.size() == 2);
    server.arm(0, NO_FAULT);
    CHECK(ftpMakeDirs(session, useFtps, "backups/site/7", err, sizeof(err)));
    CHECK(server.dirs.count("backups") && server.dirs.count("backups/site") && server.dirs.count("backups/site/7"));
    server.arm(0, NO_FAULT);
    CHECK(ftpMakeDirs(session, useFtps, "/p//q", err, sizeof(err)));
    CHECK(server.dirs.count("/p") && server.log.size() == 2);
    server.arm(0, NO_FAULT);
    CHECK(ftpMakeDirs(session, useFtps, "single", err, sizeof(err)));
    CHECK(server.dirs.count("single") && server.log.size() == 1);

    // Nothing is sent for no path, and for one longer than a command is sent for.
    server.arm(0, NO_FAULT);
    CHECK(!ftpMakeDirs(session, useFtps, "", err, sizeof(err)) && strcmp(err, "MKD: empty dir") == 0);
    CHECK(!ftpMakeDirs(session, useFtps, nullptr, err, sizeof(err)));
    const std::string longest = "/" + std::string(FTP_REMOTE_PATH_MAX - 1, 'd');
    CHECK(ftpMakeDirs(session, useFtps, longest.c_str(), err, sizeof(err)) && server.dirs.count(longest) == 1);
    const std::string tooLong = longest + "d";
    const size_t logged = server.log.size();
    CHECK(!ftpMakeDirs(session, useFtps, tooLong.c_str(), err, sizeof(err)));
    CHECK(strcmp(err, "Remote folder path too long") == 0 && server.log.size() == logged);
    CHECK(!server.longLine);

    // The connection is lost at a level: no level after it is asked for.
    for (int f = DROP_BEFORE; f <= LATE; ++f) {
      server.lateMs = useFtps ? 15700 : FTP_TIMEOUT_MS + 700;
      server.arm(2, (Fault)f);
      CHECK(!ftpMakeDirs(session, useFtps, "/m/n/o/p", err, sizeof(err)));
      CHECK(strcmp(err, "Connection lost while making the remote folders") == 0);
      CHECK(server.log.size() == 2 && server.dirs.count("/m/n/o") == 0);
      checkSessionAfter(useFtps, session, true);
      logout(useFtps, session);
      server.dirs.erase("/m");
      server.dirs.erase("/m/n");
      CHECK(login(useFtps, session));
    }
    logout(useFtps, session);
    CHECK(!hostDog.bitten);
  }
  gScenario.clear();
}

// ============================================================================
// Uploads
// ============================================================================
static const std::string kName = "/b/server_config.json";
static const std::string kPart = kName + ".part";
static const std::string kPrev = kName + ".prev";
static const std::string kOld = pattern(700, 'o');       // the last good backup of the file
static const std::string kNew = pattern(1036, 'n');      // what is uploaded now
static const std::string kLeftPart = pattern(300, 'p');  // what a cut upload left under the ".part" name
static const std::string kLeftPrev = pattern(500, 'v');  // an older copy, left under the ".prev" name

// The kinds of server, as bits of UploadRun::kind.
enum { SIZE = 1, RENAME = 2, ONTO = 4, DELETE = 8, STRICT = 16, SERVER_KINDS = 32 };

struct UploadRun {
  bool useFtps;
  int kind;        // SIZE: the server tells sizes, RENAME: it renames, ONTO: also onto a file that is there,
                   // DELETE: it deletes, STRICT: it takes no STOR onto a file that is there
  bool oldThere;   // the name holds the last backup's file
  bool partThere;  // "<name>.part" holds what a cut upload left
  bool prevThere;  // "<name>.prev" holds an older copy
  int faultStep;
  Fault fault;
  int cutTransfer;
  size_t cutKeeps;
  int cutReply;
  bool cutShortWrite;
  int refuseDataConnectNo;
  int refuseStorOf;    // 0: neither, 1: "<name>.part", 2: the name
  int refuseRntoMask;  // bit 0: the first RNTO onto the name is refused, bit 1: the second, bit 2: the third
};

struct UploadSeen {
  bool ok;
  int steps;
  int transfers;
  int dataConnects;
  std::string story;
  std::string error;
};

static unsigned gUploadRuns = 0;

static std::string describe(const UploadRun &run) {
  char text[400];
  snprintf(text, sizeof(text),
           "upload over %s, server: size=%d rename=%d onto=%d delete=%d strict=%d, there: old=%d part=%d prev=%d, "
           "fault %s at reply %d, cut of transfer %d keeps %lu says %d%s, data connect %d refused, "
           "STOR refused for %d, RNTO onto the name refused: mask %d",
           run.useFtps ? "FTPS" : "plain FTP", run.kind & 1, (run.kind >> 1) & 1, (run.kind >> 2) & 1, (run.kind >> 3) & 1,
           (run.kind >> 4) & 1, run.oldThere ? 1 : 0, run.partThere ? 1 : 0, run.prevThere ? 1 : 0,
           kFaultNames[run.fault], run.faultStep, run.cutTransfer, (unsigned long)run.cutKeeps, run.cutReply,
           run.cutShortWrite ? " (short write)" : "", run.refuseDataConnectNo, run.refuseStorOf, run.refuseRntoMask);
  return text;
}

static bool startsWith(const std::string &text, const std::string &start) {
  return text.compare(0, start.size(), start) == 0;
}

// One upload of kNew onto kName, with what must hold after it whatever went wrong:
//  - true: the name holds the new file, all of it;
//  - false: the name holds what it held, or the new file (its last reply was lost). Only a server
//    that refused the rename sees anything else: the name is then empty of a file between the two
//    renames, with the old file under "<name>.prev" and all of the new one under "<name>.part",
//    or it is written straight onto, as every upload used to be;
//  - the name's file is never deleted, and it is moved aside only after the server refused the
//    rename onto it, and only while the server holds all of the new file;
//  - an older copy under "<name>.prev" is removed only after the server has said that the name
//    holds a file (its size, or the new file's rename onto it), on every kind of server: with
//    the name free, what the side name holds is the one copy of the old file, and it stays as it
//    is whatever becomes of the upload;
//  - the session is open and in step, or ended.
static UploadSeen runUpload(const UploadRun &run) {
  ++gUploadRuns;
  gScenario = describe(run);
  resetWorld();
  server.tellsSize = (run.kind & SIZE) != 0;
  server.renames = (run.kind & RENAME) != 0;
  server.renamesOntoFile = (run.kind & ONTO) != 0;
  server.deletes = (run.kind & DELETE) != 0;
  server.storsOntoFile = (run.kind & STRICT) == 0;
  server.dirs.insert("/b");
  if (run.oldThere) {
    server.files[kName] = kOld;
  }
  if (run.partThere) {
    server.files[kPart] = kLeftPart;
  }
  if (run.prevThere) {
    server.files[kPrev] = kLeftPrev;
  }
  server.watch = kName;
  server.watchNew = kNew;
  server.lateMs = run.useFtps ? 15700 : FTP_TIMEOUT_MS + 700;
  const std::string oldState = server.watchState();

  UploadSeen seen;
  {
    FtpSession session;
    CHECK(login(run.useFtps, session));
    server.arm(run.faultStep, run.fault);
    server.cutTransfer = run.cutTransfer;
    server.cutKeeps = run.cutKeeps;
    server.cutReply = run.cutReply;
    server.cutShortWrite = run.cutShortWrite;
    server.refuseDataConnectNo = run.refuseDataConnectNo;
    if (run.refuseStorOf == 1) server.refusesStor.insert(kPart);
    if (run.refuseStorOf == 2) server.refusesStor.insert(kName);
    for (int no = 1; no <= 3; ++no) {
      if (run.refuseRntoMask & (1 << (no - 1))) server.refusesRntoNameNo.insert(no);
    }

    char err[128];
    err[0] = '\0';
    const unsigned long started = hostNowMs;
    seen.ok = ftpUploadFile(session, run.useFtps, kName.c_str(), (const uint8_t *)kNew.data(), kNew.size(), err,
                            sizeof(err));
    const unsigned long took = hostNowMs - started;
    seen.steps = server.steps;
    seen.transfers = server.transfers;
    seen.dataConnects = server.dataConnects;
    seen.story = story(kName);
    seen.error = err;

    const bool nameThere = server.files.count(kName) > 0;
    const std::string nameNow = nameThere ? server.files[kName] : std::string();
    const bool partThere = server.files.count(kPart) > 0;
    const std::string partNow = partThere ? server.files[kPart] : std::string();
    const bool prevThere = server.files.count(kPrev) > 0;
    const std::string prevNow = prevThere ? server.files[kPrev] : std::string();
    const std::string newState = "=" + kNew;
    // A cut that nothing told the client of: the write took every byte and the server said 226.
    // A server that tells no size is then taken at its word for the STOR it confirmed, and what
    // it holds of the new file counts as the new file.
    const bool silentCut =
        run.cutTransfer != 0 && run.cutReply == 226 && !run.cutShortWrite && run.cutKeeps < kNew.size();
    const bool shortCounts = !server.tellsSize && silentCut;

    if (seen.ok) {
      CHECK(nameThere);
      if (!shortCounts) {
        CHECK(nameNow == kNew);
      } else {
        CHECK(isPrefix(nameNow, kNew));
      }
    } else {
      CHECK(err[0] != '\0');
      if (server.storsOntoName > 0) {
        CHECK(nameThere && isPrefix(nameNow, kNew));
      } else if (run.oldThere && !nameThere) {
        // Between the two renames: the old file under the side name, the new one under ".part".
        CHECK(server.movedAside);
        CHECK(prevThere && prevNow == kOld);
        CHECK(partThere && (partNow == kNew || (shortCounts && isPrefix(partNow, kNew))));
      } else {
        CHECK(server.watchState() == oldState || server.watchState() == newState);
      }
    }
    // The name's story: the old file or the new one, until the server refused to rename.
    CHECK(!server.deleAsked);
    CHECK(!server.directStorBeforeRefusal);
    CHECK(!server.asideAskedBeforeRefusal);
    CHECK(!server.asideWithoutWholePart || shortCounts);
    CHECK(!server.prevDeletedWithoutName);
    CHECK(!server.prevDeleteUnconfirmed);
    if (run.prevThere && !run.oldThere) {
      CHECK(prevThere && prevNow == kLeftPrev);  // the one copy of the old file
    }
    if (server.storsOntoName == 0) {
      for (size_t i = 0; i < server.history.size(); ++i) {
        const std::string &state = server.history[i];
        // (The one more: a server that tells no size, and a cut that nothing told of.)
        CHECK(state == oldState || state == newState || (server.movedAside && state == "(absent)") ||
              (shortCounts && state[0] == '=' && isPrefix(state.substr(1), kNew)));
      }
    }
    if (server.renames && (server.renamesOntoFile || !run.oldThere) && run.refuseRntoMask == 0) {
      // A server that renames: nothing but the rename ever touches the name.
      CHECK(server.storsOntoName == 0 && !server.movedAside);
    }
    if (seen.ok && run.fault == NO_FAULT) {
      // Nothing of the upload is left behind where the server lets it be cleared away.
      CHECK(!partThere || (server.storsOntoName > 0 && !server.deletes));
      CHECK(!prevThere || !server.movedAside || !server.deletes);
    }
    if (run.prevThere && prevThere && !server.movedAside) {
      CHECK(prevNow == kLeftPrev);  // not this upload's to change
    }
    // Where the connection went with a reply, the upload says itself at which point.
    bool storOfName = false;
    for (size_t i = 0; i < server.log.size(); ++i) {
      const std::string &entry = server.log[i];
      if (startsWith(entry, "STOR " + kName + " ")) {
        storOfName = true;
      }
      if (entry.find(" [") == std::string::npos) {
        continue;
      }
      const bool sizeOfName = startsWith(entry, "SIZE " + kName + " ");
      const bool afterRnfrOfPrev = i > 0 && startsWith(server.log[i - 1], "RNFR " + kPrev + " ");
      const bool afterRnfrOfPart = i > 0 && startsWith(server.log[i - 1], "RNFR " + kPart + " ");
      if (startsWith(entry, "SIZE " + kPart + " ") || (sizeOfName && storOfName)) {
        CHECK(seen.error == "Connection lost before the upload could be checked");
      } else if (sizeOfName || startsWith(entry, "RNFR " + kName + " ") || startsWith(entry, "RNTO " + kPrev + " ") ||
                 (!seen.ok && startsWith(entry, "DELE " + kPrev + " "))) {
        CHECK(seen.error == "Connection lost while the old file was moved aside");
      } else if (startsWith(entry, "RNFR " + kPrev + " ") || (afterRnfrOfPrev && startsWith(entry, "RNTO " + kName + " "))) {
        CHECK(seen.error == "Connection lost while the old file was put back");
      } else if (!seen.ok && startsWith(entry, "DELE " + kPart + " ")) {
        CHECK(seen.error == "Connection lost after the upload was refused");
      } else if (startsWith(entry, "RNFR " + kPart + " ") || (afterRnfrOfPart && startsWith(entry, "RNTO " + kName + " "))) {
        // The new file's own rename: no step for the old file is named.
        CHECK(seen.error.find("the old file") == std::string::npos);
      }
    }

    // What it cost: a reply that does not come is waited for once, and no step after it waits.
    const unsigned long oneWait = run.useFtps ? 15000UL : FTP_TIMEOUT_MS;
    if (run.fault == NO_FAULT) {
      CHECK(took < 1000);
    } else {
      CHECK(took <= oneWait + 1000);
    }
    checkSessionAfter(run.useFtps, session, !seen.ok);
    logout(run.useFtps, session);
  }
  CHECK(!server.longLine);
  CHECK(!hostDog.bitten);
  gScenario.clear();
  return seen;
}

static UploadRun plainUploadRun(bool useFtps, int kind, bool oldThere, bool partThere = false, bool prevThere = false) {
  UploadRun run = {useFtps, kind, oldThere, partThere, prevThere, 0, NO_FAULT, 0, 0, 226, false, 0, 0, 0};
  return run;
}

// Whether an upload ends well when nothing is lost on the way: the test's own account of what
// each kind of server lets be done, written from the servers' rules and not from the sketch's
// steps. refuseRntoMask as in UploadRun.
static bool expectUploadOk(const UploadRun &run) {
  const bool renames = (run.kind & RENAME) != 0, onto = (run.kind & ONTO) != 0;
  const bool deletes = (run.kind & DELETE) != 0, strict = (run.kind & STRICT) != 0;
  const bool size = (run.kind & SIZE) != 0;
  if (strict && run.partThere && !deletes) {
    return false;  // what is in the way of the upload cannot be removed
  }
  int rntos = 0;  // RNTO onto the name, counted as the server counts them
  // The new file onto the name.
  if (renames && !(run.refuseRntoMask & (1 << rntos++)) && (!run.oldThere || onto)) {
    return true;
  }
  // The old file to the side name, the new file onto the free name, and the old one back where
  // that is refused. An older copy under the side name has to go first, which takes a server
  // that deletes and that tells sizes: only such a one can say that the name holds a file, and
  // nothing is removed before that is said.
  if (renames && run.oldThere && (!run.prevThere || onto || (deletes && size))) {
    if (!(run.refuseRntoMask & (1 << rntos++))) {
      return true;
    }
    if (run.refuseRntoMask & (1 << rntos++)) {
      return false;  // the name stays empty
    }
  }
  // Straight onto the name.
  return !(strict && run.oldThere);
}

// What goes to each kind of server when nothing goes wrong.
static void testUploadStories() {
  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    // Every kind of server, whether the name held a file or not, with and without what earlier
    // uploads left: the file is taken wherever the server's rules let it be.
    for (int kind = 0; kind < SERVER_KINDS; ++kind) {
      for (int there = 0; there < 8; ++there) {
        const UploadRun run = plainUploadRun(useFtps, kind, (there & 1) != 0, (there & 2) != 0, (there & 4) != 0);
        const UploadSeen seen = runUpload(run);
        CHECK(seen.ok == expectUploadOk(run));
        if (!(kind & STRICT)) {
          // Only a server that takes no STOR onto a file can refuse an upload for good.
          CHECK(seen.ok);
        }
      }
    }
    const std::string stored = "PASV 227|STOR P 150|end 226|SIZE P 213|";
    const std::string storedNoSize = "PASV 227|STOR P 150|end 226|SIZE P 502|";
    const std::string swapped = "RNFR P 350|RNTO N 550|RNFR N 350|RNTO V 250|RNFR P 350|RNTO N 250|DELE V 250";
    const std::string direct = "PASV 227|STOR N 150|end 226|SIZE N 213|";
    const std::string directNoSize = "PASV 227|STOR N 150|end 226|SIZE N 502|";

    // The usual server: to the .part name, its size asked, renamed.
    UploadSeen seen = runUpload(plainUploadRun(useFtps, SIZE | RENAME | ONTO | DELETE, true));
    CHECK(seen.ok && seen.story == stored + "RNFR P 350|RNTO N 250");
    CHECK(server.files.size() == 1);
    // What a cut upload left under the .part name is written over.
    seen = runUpload(plainUploadRun(useFtps, SIZE | RENAME | ONTO | DELETE, true, true));
    CHECK(seen.ok && seen.story == stored + "RNFR P 350|RNTO N 250");
    CHECK(server.files.size() == 1);
    // A server that tells no size and renames: taken at its word for the STOR.
    seen = runUpload(plainUploadRun(useFtps, RENAME | ONTO | DELETE, true));
    CHECK(seen.ok && seen.story == storedNoSize + "RNFR P 350|RNTO N 250");

    // One that does not rename onto a file that is there (pyftpdlib on Windows): the old file is
    // renamed aside, the new one renamed onto the name, and the old one removed.
    seen = runUpload(plainUploadRun(useFtps, SIZE | RENAME | DELETE, true));
    CHECK(seen.ok && seen.story == stored + swapped);
    CHECK(server.files.size() == 1);
    // The same server where the name holds no file yet: as the usual one.
    seen = runUpload(plainUploadRun(useFtps, SIZE | RENAME | DELETE, false));
    CHECK(seen.ok && seen.story == stored + "RNFR P 350|RNTO N 250");
    // It tells no size either: the same renames. No file is deleted for them, so the STOR's word
    // is enough.
    seen = runUpload(plainUploadRun(useFtps, RENAME | DELETE, true));
    CHECK(seen.ok && seen.story == storedNoSize + swapped);
    CHECK(server.files.size() == 1);
    // It deletes nothing: the old file stays under the side name.
    seen = runUpload(plainUploadRun(useFtps, SIZE | RENAME, true));
    CHECK(seen.ok && seen.story == stored + "RNFR P 350|RNTO N 550|RNFR N 350|RNTO V 250|RNFR P 350|RNTO N 250|DELE V 550");
    CHECK(server.files.size() == 2 && server.files[kPrev] == kOld);
    // ...where it is in the way of the next upload's old file. It cannot be removed, so that
    // upload goes straight onto the name, as every upload used to.
    seen = runUpload(plainUploadRun(useFtps, SIZE | RENAME, true, false, true));
    CHECK(seen.ok && seen.story == stored + "RNFR P 350|RNTO N 550|RNFR N 350|RNTO V 550|SIZE N 213|DELE V 550|" +
                                       direct + "DELE P 550");
    CHECK(server.files.size() == 3 && server.files[kPrev] == kLeftPrev && server.files[kPart] == kNew);
    // An older copy in the way on a server that deletes (an upload lost its connection before it
    // could remove it): the name holds a file, so the copy is removed and the renames go on.
    seen = runUpload(plainUploadRun(useFtps, SIZE | RENAME | DELETE, true, false, true));
    CHECK(seen.ok &&
          seen.story == stored + "RNFR P 350|RNTO N 550|RNFR N 350|RNTO V 550|SIZE N 213|DELE V 250|RNFR N 350|RNTO V 250|"
                                 "RNFR P 350|RNTO N 250|DELE V 250");
    CHECK(server.files.size() == 1);
    // The same on a server that tells no size. It cannot say that the name holds a file, and two
    // refused renames do not say it either, so the older copy is not removed: the upload goes
    // straight onto the name, and the copy stays.
    seen = runUpload(plainUploadRun(useFtps, RENAME | DELETE, true, false, true));
    CHECK(seen.ok && seen.story == storedNoSize + "RNFR P 350|RNTO N 550|RNFR N 350|RNTO V 550|SIZE N 502|" +
                                       directNoSize + "DELE P 250");
    CHECK(server.files.size() == 2 && server.files[kName] == kNew && server.files[kPrev] == kLeftPrev);
    // An upload lost its connection between the two renames: the name is empty, the old file is
    // under the side name and that upload's file under ".part". The next upload takes the name,
    // and the side copy is not touched.
    seen = runUpload(plainUploadRun(useFtps, SIZE | RENAME | DELETE, false, true, true));
    CHECK(seen.ok && seen.story == stored + "RNFR P 350|RNTO N 250");
    CHECK(server.files.size() == 2 && server.files[kPrev] == kLeftPrev);

    // A server that takes no file over one that is there, by STOR or by rename (ProFTPD with
    // "AllowOverwrite off"): the same renames as on Windows.
    seen = runUpload(plainUploadRun(useFtps, SIZE | RENAME | DELETE | STRICT, true));
    CHECK(seen.ok && seen.story == stored + swapped);
    CHECK(server.files.size() == 1);
    // There a cut upload's part is in the way of the next upload: it is removed, and the upload
    // is made once more.
    seen = runUpload(plainUploadRun(useFtps, SIZE | RENAME | DELETE | STRICT, true, true));
    CHECK(seen.ok && seen.story == "PASV 227|STOR P 550|DELE P 250|" + stored + swapped);
    CHECK(server.files.size() == 1);
    // Where it cannot be removed, the upload ends with the server's words for the STOR.
    seen = runUpload(plainUploadRun(useFtps, SIZE | RENAME | STRICT, true, true));
    CHECK(!seen.ok && seen.story == "PASV 227|STOR P 550|DELE P 550");
    // (The server's words: over FTPS with the library's last phase behind them.)
    CHECK(startsWith(seen.error, useFtps ? "550 Permission denied" : "STOR rejected: 550 Permission denied"));
    CHECK(server.files[kName] == kOld && server.files[kPart] == kLeftPart);

    // A server that renames nothing: straight onto the name, and its size is asked after. The
    // old file is not deleted for it.
    seen = runUpload(plainUploadRun(useFtps, SIZE, true));
    CHECK(seen.ok && seen.story == stored + "RNFR P 550|RNFR N 550|SIZE N 213|DELE V 550|" + direct + "DELE P 550");
    CHECK(server.files[kName] == kNew && server.files[kPart] == kNew);  // it deletes nothing: the copy stays
    seen = runUpload(plainUploadRun(useFtps, SIZE | DELETE, false));
    CHECK(seen.ok && seen.story == stored + "RNFR P 550|RNFR N 550|SIZE N 550|" + direct + "DELE P 250");
    CHECK(server.files.size() == 1);
    // The name holds no file there, and the side name does: that copy is the old file, and stays.
    seen = runUpload(plainUploadRun(useFtps, SIZE | DELETE, false, false, true));
    CHECK(seen.ok && seen.story == stored + "RNFR P 550|RNFR N 550|SIZE N 550|" + direct + "DELE P 250");
    CHECK(server.files.size() == 2 && server.files[kPrev] == kLeftPrev);
    // And one that neither renames nor takes a STOR onto a file: the upload fails, as it failed
    // before there was a ".part" name, and the old file is still there.
    seen = runUpload(plainUploadRun(useFtps, SIZE | DELETE | STRICT, true));
    CHECK(!seen.ok && seen.story == stored + "RNFR P 550|RNFR N 550|SIZE N 213|DELE V 550|PASV 227|STOR N 550");
    CHECK(server.files[kName] == kOld);

    // The rename onto the free name refused all the same (a file in use, on Windows): the old
    // file takes its name back, and the upload goes straight onto it.
    UploadRun run = plainUploadRun(useFtps, SIZE | RENAME | DELETE, true);
    run.refuseRntoMask = 2;
    seen = runUpload(run);
    CHECK(seen.ok && seen.story == stored + "RNFR P 350|RNTO N 550|RNFR N 350|RNTO V 250|RNFR P 350|RNTO N 550|"
                                            "RNFR V 350|RNTO N 250|" + direct + "DELE P 250");
    CHECK(server.files.size() == 1);
    // And the old file's way back refused too: the upload ends there, with the old file under the
    // side name, the new one under ".part", and the server's words for the rename it refused.
    run.refuseRntoMask = 6;
    seen = runUpload(run);
    CHECK(!seen.ok && seen.story == stored + "RNFR P 350|RNTO N 550|RNFR N 350|RNTO V 250|RNFR P 350|RNTO N 550|"
                                             "RNFR V 350|RNTO N 550");
    // (The words are those for the new file's rename, the second onto the name: they tell why the
    // upload did not end well. The old file's way back, the third, is what was tried after.)
    CHECK(seen.error.find("Rename failed (2)") != std::string::npos);
    CHECK(server.files.size() == 2 && server.files[kPrev] == kOld && server.files[kPart] == kNew);
    // The next upload finds the name free, and the old file stays where it is.
    {
      FtpSession session;
      CHECK(login(useFtps, session));
      server.refusesRntoNameNo.clear();
      server.arm(0, NO_FAULT);
      char err[128];
      CHECK(ftpUploadFile(session, useFtps, kName.c_str(), (const uint8_t *)kNew.data(), kNew.size(), err, sizeof(err)));
      CHECK(story(kName) == stored + "RNFR P 350|RNTO N 250");
      CHECK(server.files.size() == 2 && server.files[kName] == kNew && server.files[kPrev] == kOld);
      logout(useFtps, session);
    }

    // The one copy of the old file. An upload lost its connection between its two renames: the
    // name is free, and the old file is under the side name. Where the next upload's rename onto
    // the free name is refused as well, the refusals read as they do with an older copy in the
    // way of the old file. On a server that tells no size nothing says which it is, and the side
    // copy is not removed: not when the upload then goes straight onto the name, and not when
    // that fails too.
    UploadRun lost = plainUploadRun(useFtps, RENAME | DELETE, false, true, true);
    lost.refuseRntoMask = 1;
    seen = runUpload(lost);
    CHECK(seen.ok && seen.story == storedNoSize + "RNFR P 350|RNTO N 550|RNFR N 550|SIZE N 502|" + directNoSize +
                                       "DELE P 250");
    CHECK(server.files.size() == 2 && server.files[kName] == kNew && server.files[kPrev] == kLeftPrev);
    lost.refuseStorOf = 2;
    seen = runUpload(lost);
    CHECK(!seen.ok && seen.story == storedNoSize + "RNFR P 350|RNTO N 550|RNFR N 550|SIZE N 502|PASV 227|STOR N 550");
    CHECK(server.files.size() == 2 && server.files[kPrev] == kLeftPrev && server.files[kPart] == kNew);
    // The same where the server renames nothing.
    lost = plainUploadRun(useFtps, DELETE, false, true, true);
    seen = runUpload(lost);
    CHECK(seen.ok && seen.story == storedNoSize + "RNFR P 550|RNFR N 550|SIZE N 502|" + directNoSize + "DELE P 250");
    CHECK(server.files.size() == 2 && server.files[kName] == kNew && server.files[kPrev] == kLeftPrev);
    lost.refuseStorOf = 2;
    seen = runUpload(lost);
    CHECK(!seen.ok && server.files.size() == 2 && server.files[kPrev] == kLeftPrev && server.files[kPart] == kNew);
    // And where the server tells sizes, it says that the name holds no file: the same.
    lost = plainUploadRun(useFtps, SIZE | RENAME | DELETE, false, true, true);
    lost.refuseRntoMask = 1;
    seen = runUpload(lost);
    CHECK(seen.ok && seen.story == stored + "RNFR P 350|RNTO N 550|RNFR N 550|SIZE N 550|" + direct + "DELE P 250");
    CHECK(server.files.size() == 2 && server.files[kName] == kNew && server.files[kPrev] == kLeftPrev);
  }
}

// Every reply lost in each of four ways, every transfer cut, every data connection, every STOR
// and the renames onto the name refused: for both ways to the server, the 32 kinds of server,
// with and without an old file, and with what earlier uploads left under the two other names.
// Each reply of an upload lost in each of the four ways. whole is the same upload with nothing
// lost.
static void loseEachReply(const UploadRun &base, const UploadSeen &whole) {
  // The last reply lost: where it is the reply to the clearing away of a file that is no longer
  // needed, the upload has ended well all the same. Any other lost reply fails it.
  const bool endsWithClearing = whole.ok && whole.story.rfind("|DELE ") != std::string::npos &&
                                whole.story.rfind("|DELE ") > whole.story.rfind("|RN") &&
                                whole.story.rfind("|DELE ") > whole.story.rfind("|SIZE ");
  for (int step = 1; step <= whole.steps; ++step) {
    for (int f = DROP_BEFORE; f <= LATE; ++f) {
      UploadRun run = base;
      run.faultStep = step;
      run.fault = (Fault)f;
      const UploadSeen seen = runUpload(run);
      CHECK(seen.ok == (endsWithClearing && step == whole.steps));
    }
  }
}

static void testUploadFaults() {
  const size_t keeps[] = {0, 1, kNew.size() / 2, kNew.size() - 1};
  const int rntoMasks[] = {1, 2, 3, 6, 7};
  unsigned bases = 0, refusedStories = 0;
  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    for (int kind = 0; kind < SERVER_KINDS; ++kind) {
      std::set<std::string> told;  // the stories of this kind of server that were gone through
      for (int there = 0; there < 8; ++there) {
        const bool old = (there & 1) != 0, part = (there & 2) != 0, prev = (there & 4) != 0;
        const UploadRun base = plainUploadRun(useFtps, kind, old, part, prev);
        const UploadSeen whole = runUpload(base);
        CHECK(whole.ok == expectUploadOk(base));
        CHECK(whole.steps >= 3);
        // What an earlier upload left changes nothing of an upload that sends the same commands
        // without it: such a one is gone through once.
        const std::string start = old ? "old:" : "new:";
        if (told.insert(start + whole.story).second) {
          ++bases;
          loseEachReply(base, whole);
          for (int transfer = 1; transfer <= whole.transfers; ++transfer) {
            for (size_t k = 0; k < sizeof(keeps) / sizeof(keeps[0]); ++k) {
              for (int reply = 0; reply < 2; ++reply) {
                for (int shortWrite = 0; shortWrite < 2; ++shortWrite) {
                  UploadRun run = base;
                  run.cutTransfer = transfer;
                  run.cutKeeps = keeps[k];
                  run.cutReply = reply ? 426 : 226;
                  run.cutShortWrite = shortWrite != 0;
                  const UploadSeen seen = runUpload(run);
                  // The first try of the ".part" name, and its write came short: where the server
                  // deletes, what it holds is removed and the upload is made once more.
                  const bool madeAgain = run.cutShortWrite && transfer == 1 && (kind & DELETE) &&
                                         !startsWith(whole.story, "PASV 227|STOR P 550");
                  if (madeAgain) {
                    CHECK(seen.ok == whole.ok);
                    CHECK(seen.transfers == whole.transfers + 1);
                  } else if (run.cutReply == 426 || run.cutShortWrite || (kind & SIZE)) {
                    // A cut that the server or the write told of fails the upload, and so does one
                    // that only the server's size tells.
                    CHECK(!seen.ok);
                  }
                  if (transfer == 1 && (kind & SIZE) && run.cutReply == 226 && !run.cutShortWrite) {
                    char want[96];
                    snprintf(want, sizeof(want), "Upload incomplete: the server holds %lu of %lu bytes",
                             (unsigned long)run.cutKeeps, (unsigned long)kNew.size());
                    CHECK(seen.error == want);
                  }
                }
              }
            }
          }
          for (int connect = 1; connect <= whole.dataConnects; ++connect) {
            UploadRun run = base;
            run.refuseDataConnectNo = connect;
            const UploadSeen seen = runUpload(run);
            CHECK(!seen.ok);
          }
          for (int refused = 1; refused <= 2; ++refused) {
            UploadRun run = base;
            run.refuseStorOf = refused;
            const UploadSeen seen = runUpload(run);
            if (refused == 1) {
              // PASV, the refusal and the DELE of what may be in the way. Where there was
              // something and it could be removed, PASV and the refusal once more, and no third
              // time.
              CHECK(!seen.ok && seen.steps == ((part && (kind & DELETE)) ? 5 : 3));
            }
          }
        }
        // The renames onto the name refused in turn (a file in use, on Windows): the old file's
        // way aside, the new file's rename with the name free, the old file's way back. And each
        // reply of such an upload lost, where its commands are not those of one gone through.
        for (size_t m = 0; m < sizeof(rntoMasks) / sizeof(rntoMasks[0]); ++m) {
          UploadRun refusing = base;
          refusing.refuseRntoMask = rntoMasks[m];
          const UploadSeen refused = runUpload(refusing);
          CHECK(refused.ok == expectUploadOk(refusing));
          if (told.insert(start + refused.story).second) {
            ++refusedStories;
            loseEachReply(refusing, refused);
          }
        }
      }
    }
  }
  CHECK(bases >= 2 * 100);  // (the stories that differ, of 2 x 32 x 8)
  CHECK(refusedStories >= 2 * 70);  // (and those that a refused rename adds)
}

// A name too long for a command is refused before anything is sent, and the longest one works.
static void testUploadPathLimit() {
  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    gScenario = useFtps ? "path limit over FTPS" : "path limit over plain FTP";
    resetWorld();
    server.dirs.insert("/b");
    FtpSession session;
    CHECK(login(useFtps, session));
    char err[128];
    const size_t suffix = strlen(FTP_UPLOAD_PART_SUFFIX);
    const std::string longest = "/b/" + std::string(FTP_REMOTE_PATH_MAX - suffix - 3, 'f');
    server.arm(0, NO_FAULT);
    CHECK(ftpUploadFile(session, useFtps, longest.c_str(), (const uint8_t *)"text", 4, err, sizeof(err)));
    CHECK(server.files.count(longest) == 1 && server.files[longest] == "text" && server.files.size() == 1);
    const std::string tooLong = longest + "f";
    server.arm(0, NO_FAULT);
    CHECK(!ftpUploadFile(session, useFtps, tooLong.c_str(), (const uint8_t *)"text", 4, err, sizeof(err)));
    CHECK(strcmp(err, "Remote path too long") == 0 && server.log.empty() && server.files.size() == 1);
    CHECK(!ftpPutUploadInPlace(session, useFtps, tooLong.c_str(), (const uint8_t *)"text", 4, err, sizeof(err)));
    CHECK(server.log.empty());
    // Nothing to upload is no upload: the old file stays, and no command is sent. Also right
    // after a store that the server refused: what that one left to be asked is not this upload's.
    server.files["/b/keep.json"] = "kept";
    server.refusesStor.insert("/b/refused.json");
    CHECK(!ftpRemoteStore(session, useFtps, "/b/refused.json", (const uint8_t *)"text", 4, err, sizeof(err)));
    CHECK(ftpRemoteStoreNotTaken(session, useFtps));
    server.arm(0, NO_FAULT);
    CHECK(!ftpUploadFile(session, useFtps, "/b/keep.json", (const uint8_t *)"", 0, err, sizeof(err)));
    CHECK(strcmp(err, "No data to upload") == 0 && server.log.empty());
    CHECK(!ftpUploadFile(session, useFtps, "/b/keep.json", nullptr, 4, err, sizeof(err)));
    CHECK(strcmp(err, "No data to upload") == 0 && server.log.empty());
    CHECK(server.files["/b/keep.json"] == "kept");
    CHECK(!server.longLine);
    checkSessionAfter(useFtps, session, true);
    logout(useFtps, session);
  }
  gScenario.clear();
}

// true when the server's log is these lines, in this order.
static bool loggedExactly(const std::vector<std::string> &want) {
  if (server.log != want) {
    for (size_t i = 0; i < server.log.size() || i < want.size(); ++i) {
      const std::string got = i < server.log.size() ? server.log[i] : "(nothing)";
      const std::string wanted = i < want.size() ? want[i] : "(nothing)";
      if (got != wanted) {
        fprintf(stderr, "  line %u of the log: got '%s', wanted '%s'\n", (unsigned)(i + 1), got.c_str(), wanted.c_str());
      }
    }
    return false;
  }
  return true;
}

// The longest path in each command an upload and a download send: none is cut on its way. (A cut
// path is the name of another file.) Over plain FTP the sketch builds the command lines itself.
static void testLongestPaths() {
  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    gScenario = useFtps ? "longest paths over FTPS" : "longest paths over plain FTP";
    resetWorld();
    // A server that takes no file over another, and holds what earlier uploads left: an upload
    // there sends every command an upload has, each with the longest path it can come with.
    server.renamesOntoFile = false;
    server.storsOntoFile = false;
    server.dirs.insert("/b");
    const std::string name = "/b/" + std::string(FTP_REMOTE_PATH_MAX - strlen(FTP_UPLOAD_PART_SUFFIX) - 3, 'n');
    const std::string part = name + FTP_UPLOAD_PART_SUFFIX;
    const std::string prev = name + FTP_UPLOAD_PREV_SUFFIX;
    CHECK(part.size() == FTP_REMOTE_PATH_MAX && prev.size() == FTP_REMOTE_PATH_MAX);
    server.files[name] = "old";
    server.files[part] = "left";
    server.files[prev] = "older";
    FtpSession session;
    CHECK(login(useFtps, session));
    char err[128];
    server.arm(0, NO_FAULT);
    CHECK(ftpUploadFile(session, useFtps, name.c_str(), (const uint8_t *)"text", 4, err, sizeof(err)));
    CHECK(server.files.size() == 1 && server.files[name] == "text");
    std::vector<std::string> want;
    want.push_back("PASV -> 227");
    want.push_back("STOR " + part + " -> 550");  // the part that was left is in the way
    want.push_back("DELE " + part + " -> 250");
    want.push_back("PASV -> 227");
    want.push_back("STOR " + part + " -> 150");
    want.push_back("end -> 226");
    want.push_back("SIZE " + part + " -> 213");
    want.push_back("RNFR " + part + " -> 350");
    want.push_back("RNTO " + name + " -> 550");  // the old file is in the way
    want.push_back("RNFR " + name + " -> 350");
    want.push_back("RNTO " + prev + " -> 550");  // and the older copy in the old file's
    want.push_back("SIZE " + name + " -> 213");
    want.push_back("DELE " + prev + " -> 250");
    want.push_back("RNFR " + name + " -> 350");
    want.push_back("RNTO " + prev + " -> 250");
    want.push_back("RNFR " + part + " -> 350");
    want.push_back("RNTO " + name + " -> 250");
    want.push_back("DELE " + prev + " -> 250");
    CHECK(loggedExactly(want));

    // A download of a file whose name is as long as a command takes, and of one that is longer.
    const std::string longest = "/b/" + std::string(FTP_REMOTE_PATH_MAX - 3, 'r');
    server.files[longest] = "what was stored";
    char out[64];
    size_t outLen = 0;
    server.arm(0, NO_FAULT);
    CHECK(ftpDownloadFile(session, useFtps, longest.c_str(), out, sizeof(out), outLen, err, sizeof(err)) ==
          FTP_DOWNLOAD_OK);
    CHECK(outLen == 15 && memcmp(out, "what was stored", 15) == 0);
    want.clear();
    want.push_back("PASV -> 227");
    want.push_back("RETR " + longest + " -> 150");
    want.push_back("end -> 226");
    want.push_back("SIZE " + longest + " -> 213");
    CHECK(loggedExactly(want));
    const std::string tooLong = longest + "r";
    server.files[tooLong] = "out of reach";
    server.arm(0, NO_FAULT);
    CHECK(ftpDownloadFile(session, useFtps, tooLong.c_str(), out, sizeof(out), outLen, err, sizeof(err)) ==
          FTP_DOWNLOAD_NONE);
    CHECK(outLen == 0 && strcmp(err, "Remote path too long") == 0 && server.log.empty());
    CHECK(!server.longLine);
    checkSessionAfter(useFtps, session, false);
    logout(useFtps, session);
  }
  gScenario.clear();
}

// ============================================================================
// Downloads
// ============================================================================
struct DownloadRun {
  bool useFtps;
  bool tellsSize;
  bool fileThere;
  size_t fileBytes;
  size_t room;  // the buffer that the download is given
  int faultStep;
  Fault fault;
  bool cut;
  size_t cutKeeps;
  int cutReply;
  bool cutStalls;
  bool refuseData;
  bool exactFitFails;
};

static unsigned gDownloadRuns = 0;

static std::string describe(const DownloadRun &run) {
  char text[240];
  snprintf(text, sizeof(text),
           "download over %s%s, server tells sizes: %d, file %s with %lu bytes into room for %lu, fault %s at reply "
           "%d, cut: %d keeps %lu says %d%s, data connect refused: %d",
           run.useFtps ? "FTPS" : "plain FTP", run.exactFitFails ? " (library 0.3.0's exact fit)" : "", run.tellsSize ? 1 : 0,
           run.fileThere ? "there" : "not there", (unsigned long)run.fileBytes, (unsigned long)run.room,
           kFaultNames[run.fault], run.faultStep, run.cut ? 1 : 0, (unsigned long)run.cutKeeps, run.cutReply,
           run.cutStalls ? " (stalls)" : "", run.refuseData ? 1 : 0);
  return text;
}

// One download, with what must hold after it whatever went wrong:
//  - FTP_DOWNLOAD_OK: the buffer holds the file, all of it where the server tells sizes, with a
//    0 after it;
//  - otherwise the length is 0, so that nothing of a part is used, and there is a reason;
//  - nothing is written past the room that was given;
//  - the session is open and in step, or ended.
// Returns what ftpDownloadFile() answered.
static int runDownload(const DownloadRun &run, int *stepsSeen) {
  ++gDownloadRuns;
  gScenario = describe(run);
  resetWorld();
  server.tellsSize = run.tellsSize;
  server.dirs.insert("/b");
  const std::string path = "/b/sensor_registry.json";
  const std::string content = pattern(run.fileBytes, 'r');
  if (run.fileThere) {
    server.files[path] = content;
  }
  server.lateMs = run.useFtps ? 15700 : FTP_TIMEOUT_MS + 700;
  gFtpsClient.exactFitFails = run.exactFitFails;

  int got = -1;
  {
    FtpSession session;
    CHECK(login(run.useFtps, session));
    server.arm(run.faultStep, run.fault);
    if (run.cut) {
      server.cutTransfer = 1;
      server.cutKeeps = run.cutKeeps;
      server.cutReply = run.cutReply;
      server.cutStalls = run.cutStalls;
    }
    server.refuseDataConnectNo = run.refuseData ? 1 : 0;

    std::vector<char> out(run.room + 16, '#');
    size_t outLen = 12345;
    char err[128];
    err[0] = '\0';
    const unsigned long started = hostNowMs;
    got = ftpDownloadFile(session, run.useFtps, path.c_str(), out.data(), run.room, outLen, err, sizeof(err));
    const unsigned long took = hostNowMs - started;
    if (stepsSeen) {
      *stepsSeen = server.steps;
    }

    for (size_t i = run.room; i < out.size(); ++i) {
      CHECK(out[i] == '#');
    }
    const bool realCut = run.cut && run.cutKeeps < run.fileBytes;
    CHECK(got == FTP_DOWNLOAD_OK || got == FTP_DOWNLOAD_NONE || got == FTP_DOWNLOAD_CUT);
    if (got == FTP_DOWNLOAD_OK) {
      CHECK(run.fileThere && outLen < run.room && out[outLen] == '\0');
      const std::string text(out.data(), outLen);
      if (run.tellsSize) {
        CHECK(text == content);
      } else {
        // No size to compare with: what the transfer called whole is taken.
        CHECK(text == content || (realCut && run.cutReply == 226 && text == content.substr(0, run.cutKeeps)));
      }
    } else {
      CHECK(outLen == 0);
      CHECK(err[0] != '\0');
    }

    // What it must answer where nothing was lost on the control connection.
    if (run.fault == NO_FAULT) {
      const bool fits = run.useFtps ? (run.fileBytes + 1 < run.room || (run.fileBytes + 1 == run.room && !run.exactFitFails))
                                    : (run.fileBytes + 1 <= run.room);
      int want = FTP_DOWNLOAD_OK;
      if (!run.fileThere || run.refuseData) {
        want = FTP_DOWNLOAD_NONE;
      } else if (run.cut && (run.cutStalls || run.cutReply != 226)) {
        want = FTP_DOWNLOAD_NONE;  // the transfer itself failed, however much of the file had come
      } else if (realCut) {
        want = run.tellsSize ? FTP_DOWNLOAD_CUT : FTP_DOWNLOAD_OK;
      } else if (!fits) {
        want = FTP_DOWNLOAD_NONE;
      }
      CHECK(got == want);
      if (got == FTP_DOWNLOAD_CUT) {
        char text[96];
        snprintf(text, sizeof(text), "Download incomplete: %lu of %lu bytes", (unsigned long)run.cutKeeps,
                 (unsigned long)run.fileBytes);
        CHECK(strcmp(err, text) == 0);
      }
    }

    // A wait for what does not come is made once for the data and once for a reply, at most.
    const unsigned long oneWait = run.useFtps ? 15000UL : FTP_TIMEOUT_MS;
    CHECK(took <= 2 * oneWait + 1000);
    if (run.fault == NO_FAULT && !(run.cut && run.cutStalls)) {
      CHECK(took < 1000);
    }
    checkSessionAfter(run.useFtps, session, got != FTP_DOWNLOAD_OK);
    logout(run.useFtps, session);
  }
  CHECK(!server.longLine);
  CHECK(!hostDog.bitten);
  gScenario.clear();
  return got;
}

static void testDownloads() {
  const size_t kFile = 3000;
  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    for (int size = 0; size < 2; ++size) {
      const DownloadRun base = {useFtps, size != 0, true, kFile, 4096, 0, NO_FAULT, false, 0, 226, false, false, false};
      int steps = 0;
      CHECK(runDownload(base, &steps) == FTP_DOWNLOAD_OK);
      CHECK(steps == 4);  // PASV, RETR's 150, the transfer's end, SIZE

      // Each reply lost in each way. Before the transfer's end: no download. The size's reply:
      // the file came and cannot be confirmed, which is a cut, not a file.
      for (int step = 1; step <= steps; ++step) {
        for (int f = DROP_BEFORE; f <= LATE; ++f) {
          DownloadRun run = base;
          run.faultStep = step;
          run.fault = (Fault)f;
          const int got = runDownload(run, nullptr);
          CHECK(got == (step < 4 ? FTP_DOWNLOAD_NONE : FTP_DOWNLOAD_CUT));
        }
      }

      // The transfer cut: with the server saying 226 or 426 after a part, or saying nothing more.
      const size_t keeps[] = {0, 1, kFile / 2, kFile - 1, kFile};
      for (size_t k = 0; k < sizeof(keeps) / sizeof(keeps[0]); ++k) {
        for (int how = 0; how < 3; ++how) {
          DownloadRun run = base;
          run.cut = true;
          run.cutKeeps = keeps[k];
          run.cutReply = (how == 1) ? 426 : 226;
          run.cutStalls = (how == 2);
          runDownload(run, nullptr);
          // ...and with the reply after the stalled transfer lost as well.
          if (how == 2 && keeps[k] < kFile) {
            run.faultStep = 3;
            run.fault = SILENT;
            CHECK(runDownload(run, nullptr) == FTP_DOWNLOAD_NONE);
          }
        }
      }

      // No such file, and no data connection.
      DownloadRun run = base;
      run.fileThere = false;
      CHECK(runDownload(run, &steps) == FTP_DOWNLOAD_NONE && steps == 2);
      for (int step = 1; step <= 2; ++step) {
        for (int f = DROP_BEFORE; f <= LATE; ++f) {
          DownloadRun lost = run;
          lost.faultStep = step;
          lost.fault = (Fault)f;
          CHECK(runDownload(lost, nullptr) == FTP_DOWNLOAD_NONE);
        }
      }
      run = base;
      run.refuseData = true;
      CHECK(runDownload(run, nullptr) == FTP_DOWNLOAD_NONE);

      // Around the room's end: a file that fills it to the last byte before the 0, and one more.
      for (size_t bytes = 4092; bytes <= 4098; ++bytes) {
        for (int exact = 0; exact < (useFtps ? 2 : 1); ++exact) {
          run = base;
          run.fileBytes = bytes;
          run.exactFitFails = exact != 0;
          runDownload(run, nullptr);  // what it must answer is worked out in runDownload()
        }
      }
      // An empty file is a download of nothing, which is no failure of the transfer.
      run = base;
      run.fileBytes = 0;
      CHECK(runDownload(run, nullptr) == FTP_DOWNLOAD_OK);
    }
  }

  // The shared buffer takes a file of FTP_MAX_FILE_BYTES bytes over either way, also with FTPS
  // library 0.3.0, which fails a download that fills the room it is given (the buffer has one
  // byte more for that, and one for the 0).
  for (int way = 0; way < 3; ++way) {
    resetWorld();
    server.dirs.insert("/b");
    server.files["/b/largest.txt"] = pattern(FTP_MAX_FILE_BYTES, 'L');
    server.files["/b/larger.txt"] = pattern(FTP_MAX_FILE_BYTES + 1, 'L');
    server.files["/b/small.txt"] = "small";
    const bool useFtps = way > 0;
    gFtpsClient.exactFitFails = (way == 2);
    FtpSession session;
    CHECK(login(useFtps, session));
    size_t outLen = 0;
    char err[128];
    CHECK(sizeof(gFtpFileBuffer) == FTP_MAX_FILE_BYTES + 2);
    CHECK(ftpDownloadFile(session, useFtps, "/b/largest.txt", gFtpFileBuffer, sizeof(gFtpFileBuffer), outLen, err,
                          sizeof(err)) == FTP_DOWNLOAD_OK);
    CHECK(outLen == FTP_MAX_FILE_BYTES && server.files["/b/largest.txt"] == gFtpFileBuffer);
    // One byte more than a backup uploads: with library 0.3.0's exact fit it is refused, the
    // other two take it. Either way the session goes on.
    const int larger = ftpDownloadFile(session, useFtps, "/b/larger.txt", gFtpFileBuffer, sizeof(gFtpFileBuffer),
                                       outLen, err, sizeof(err));
    CHECK(larger == (way == 2 ? FTP_DOWNLOAD_NONE : FTP_DOWNLOAD_OK));
    CHECK(ftpDownloadFile(session, useFtps, "/b/small.txt", gFtpFileBuffer, sizeof(gFtpFileBuffer), outLen, err,
                          sizeof(err)) == FTP_DOWNLOAD_OK);
    CHECK(outLen == 5 && strcmp(gFtpFileBuffer, "small") == 0);
    // A path too long for a command: nothing is sent.
    const std::string tooLong = "/b/" + std::string(FTP_REMOTE_PATH_MAX, 'f');
    server.arm(0, NO_FAULT);
    outLen = 5;
    CHECK(ftpDownloadFile(session, useFtps, tooLong.c_str(), gFtpFileBuffer, sizeof(gFtpFileBuffer), outLen, err,
                          sizeof(err)) == FTP_DOWNLOAD_NONE);
    CHECK(outLen == 0 && strcmp(err, "Remote path too long") == 0 && server.log.empty());
    // No path (one that did not fit where it was built, buildRemotePath()): the same.
    outLen = 5;
    err[0] = '\0';
    CHECK(ftpDownloadFile(session, useFtps, "", gFtpFileBuffer, sizeof(gFtpFileBuffer), outLen, err, sizeof(err)) ==
          FTP_DOWNLOAD_NONE);
    CHECK(outLen == 0 && err[0] != '\0' && server.log.empty());
    CHECK(ftpDownloadFile(session, useFtps, nullptr, gFtpFileBuffer, sizeof(gFtpFileBuffer), outLen, err,
                          sizeof(err)) == FTP_DOWNLOAD_NONE);
    CHECK(server.log.empty());
    logout(useFtps, session);
  }
}

// The paths that the backup and the restore ask for.
static void testRemotePaths() {
  resetWorld();
  char dir[128];
  buildRemoteBaseDir(dir, sizeof(dir));
  CHECK(kBase == dir);  // the colon of the server's id is no part of a file name on Windows
  char path[192];
  buildRemotePath(path, sizeof(path), "server_config.json");
  CHECK(kBase + "/server_config.json" == path);
  gConfig.ftpPath[0] = '\0';
  buildRemoteBaseDir(dir, sizeof(dir));
  CHECK(std::string(FTP_PATH_DEFAULT) + "/dev_860322068012345" == dir);
  strlcpy(gConfig.ftpPath, "backups/", sizeof(gConfig.ftpPath));
  gServerUid[0] = '\0';
  buildRemoteBaseDir(dir, sizeof(dir));
  CHECK(strcmp(dir, "backups/server") == 0);

  // A path that does not fit is no path, where it used to be cut to fit: a cut path is the name
  // of another file. The longest folder and server id that the settings hold leave room for
  // every file of the backup, and a name made too long for the test does not fit.
  memset(gConfig.ftpPath, 'p', sizeof(gConfig.ftpPath) - 1);
  gConfig.ftpPath[0] = '/';
  memset(gServerUid, 'u', sizeof(gServerUid) - 1);
  buildRemotePath(path, sizeof(path), "clients/dev_860322068012345.json");
  CHECK(strlen(path) == 63 + 1 + 47 + 1 + 32);
  const std::string longName(96, 'n');
  memset(path, '#', sizeof(path));
  buildRemotePath(path, sizeof(path), longName.c_str());
  CHECK(path[0] == '\0');
  char exact[32];
  strlcpy(gConfig.ftpPath, "/b", sizeof(gConfig.ftpPath));
  strlcpy(gServerUid, "id", sizeof(gServerUid));
  buildRemotePath(exact, 11, "file");  // "/b/id/file" is 10 characters: with the 0 it fills 11
  CHECK(strcmp(exact, "/b/id/file") == 0);
  buildRemotePath(exact, 10, "file");
  CHECK(exact[0] == '\0');
}

// ============================================================================
// The restore
// ============================================================================
// A backup as a server holds it: each file of the table with a text of its kind. The sensors and
// the clients are written as the server saves them, which it does again as it restores them.
static std::map<std::string, std::string> sampleBackup() {
  std::map<std::string, std::string> files;
  for (size_t i = 0; i < kBackupFileCount; ++i) {
    const std::string name = kBackupFiles[i].remoteName;
    std::string text;
    if (name == "sensor_registry.json") {
      // All that the registry holds. Larger than the 2,047 bytes that the restore's own buffer used to take.
      for (unsigned n = 0; n < MAX_SENSOR_RECORDS; ++n) {
        char row[320];
        snprintf(row, sizeof(row),
                 "%s{\"c\":\"dev:8603220680%05u\",\"k\":%u,\"un\":%u,\"s\":\"Site %u beside the county road\",\"n\":\"Tank %u\","
                 "\"cn\":\"Produced water\",\"ot\":\"tank\",\"st\":\"currentLoop\",\"mu\":\"inches\",\"l\":%u.5,\"ma\":12.25,"
                 "\"a\":false,\"u\":%u,\"re\":%u}",
                 n ? "," : "[", n / 8, n % 8 + 1, n + 1, n / 8, n, n, 1765400001 + n, 1765400000 + n);
        text += row;
      }
      text += "]";
    } else if (name == "client_metadata.json") {
      text = "[{\"c\":\"dev:860322068000001\",\"v\":12.5,\"ve\":1765400000}]";
    } else if (name.size() > 5 && name.compare(name.size() - 5, 5, ".json") == 0) {
      text = "{\"file\":\"" + name + "\",\"values\":[1,2,3],\"nested\":{\"on\":true}}";
    } else {
      text = "line one of " + name + "\nline two\nline three\n";
    }
    files[name] = text;
  }
  return files;
}

static void putBackupOnServer(const std::map<std::string, std::string> &backup) {
  server.dirs.insert("/tankalarm");
  server.dirs.insert("/tankalarm/server");
  server.dirs.insert(kBase);
  for (std::map<std::string, std::string>::const_iterator it = backup.begin(); it != backup.end(); ++it) {
    server.files[kBase + "/" + it->first] = it->second;
  }
}

// One of the server's own files, with a mark that tells where the text is from. A .json file is
// JSON, a list where the server's is one: a restore takes no other.
static std::string fileText(const char *mark, const std::string &remoteName) {
  if (remoteName == "sensor_registry.json") {
    return std::string("[{\"c\":\"dev:") + mark + "\",\"k\":1,\"s\":\"" + mark + "\",\"n\":\"\",\"l\":1,\"a\":false,\"u\":1765400001}]";
  }
  if (remoteName == "client_metadata.json") {
    return std::string("[{\"c\":\"dev:") + mark + "\",\"v\":12.5,\"ve\":1765400001}]";
  }
  if (remoteName.size() > 5 && remoteName.compare(remoteName.size() - 5, 5, ".json") == 0) {
    return std::string("{\"from\":\"") + mark + "\",\"file\":\"" + remoteName + "\"}";
  }
  return std::string(mark) + " " + remoteName + "\n";
}

static void putLocalFiles(const char *mark) {
  for (size_t i = 0; i < kBackupFileCount; ++i) {
    localFiles[kBackupFiles[i].localPath] = fileText(mark, kBackupFiles[i].remoteName);
  }
}

static bool failedHas(const FtpResult &result, const char *name) {
  return strstr(result.failedFiles, name) != nullptr;
}

// The local file that a file of the backup is restored to.
static const char *localPathOf(const char *remoteName) {
  for (size_t i = 0; i < kBackupFileCount; ++i) {
    if (strcmp(kBackupFiles[i].remoteName, remoteName) == 0) {
      return kBackupFiles[i].localPath;
    }
  }
  return "(no such file of the backup)";
}

static void testRestore() {
  const std::map<std::string, std::string> backup = sampleBackup();
  for (int way = 0; way < 3; ++way) {
    const bool useFtps = way > 0;
    gScenario = useFtps ? (way == 2 ? "restore over FTPS, library 0.3.0's exact fit" : "restore over FTPS")
                        : "restore over plain FTP";

    // A whole backup: every file takes the local file's place, also the one of 14 KB, and is
    // written once.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    gFtpsClient.exactFitFails = (way == 2);
    putBackupOnServer(backup);
    putLocalFiles("local");
    FtpResult result = performFtpRestoreDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount && result.filesFailed == 0);
    CHECK(result.errorMessage[0] == '\0' && result.failedFiles[0] == '\0');
    for (size_t i = 0; i < kBackupFileCount; ++i) {
      CHECK(restoredFiles[kBackupFiles[i].localPath] == backup.at(kBackupFiles[i].remoteName));
    }
    CHECK(localWrites.size() == kBackupFileCount);
    CHECK(gSensorRecordCount == MAX_SENSOR_RECORDS && gClientMetadataCount == 1);
    CHECK(gPanelEstimatesRestored);
    CHECK(gWebServer.ends == 1 && gWebServer.begins == 1);  // the listener was closed for the job
    CHECK(hostTicker.attaches == 1);                         // and the watchdog had its guard
    checkNoJobLeft();
    CHECK(!hostDog.bitten);
    if (useFtps) {
      CHECK(!gFtpsClient.isOpen() && gFtpsClient.user == "ftptest");
    }

    // What cut uploads used to leave under a file's name: nothing, or the file's first part. And
    // a file that is not on the server. None of them takes the local file's place.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    gFtpsClient.exactFitFails = (way == 2);
    putBackupOnServer(backup);
    putLocalFiles("local");
    server.files[kBase + "/server_config.json"] = "";
    server.files[kBase + "/contacts_config.json"] = backup.at("contacts_config.json").substr(0, 20);
    server.files[kBase + "/sensor_registry.json"] = backup.at("sensor_registry.json").substr(0, 8000);
    server.files[kBase + "/calibration_data.txt"] = "";
    server.files.erase(kBase + "/email_format.json");
    result = performFtpRestoreDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount - 5 && result.filesFailed == 5);
    CHECK(failedHas(result, "server_config.json") && failedHas(result, "contacts_config.json") &&
          failedHas(result, "sensor_registry.json") && failedHas(result, "calibration_data.txt") &&
          failedHas(result, "email_format.json"));
    CHECK(localFiles[SERVER_CONFIG_PATH] == fileText("local", "server_config.json"));
    CHECK(localFiles[CONTACTS_CONFIG_PATH] == fileText("local", "contacts_config.json"));
    CHECK(localFiles[SENSOR_REGISTRY_PATH] == fileText("local", "sensor_registry.json"));
    CHECK(localFiles["/calibration_data.txt"] == fileText("local", "calibration_data.txt"));
    CHECK(localFiles["/email_format.json"] == fileText("local", "email_format.json"));
    CHECK(localFiles[CALIBRATION_LOG_PATH] == backup.at("calibration_log.txt"));
    CHECK(restoredFiles["/history_settings.json"] == backup.at("history_settings.json"));
    CHECK(printed("FTP restore: not taken: server_config.json (empty on the server)"));
    CHECK(printed("FTP restore: not taken: contacts_config.json (not a whole JSON file)"));
    CHECK(printed("FTP restore: not taken: sensor_registry.json (not a whole JSON file)"));
    CHECK(strcmp(result.errorMessage, "5 files restored, 5 failed") == 0);
    checkNoJobLeft();

    // A download that is cut on its way (the server says 226 after a part): not taken, where the
    // server tells sizes. The file of lines has no end of its own that would tell.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(backup);
    putLocalFiles("local");
    server.cutTransfer = 5;  // calibration_log.txt
    server.cutKeeps = 9;
    result = performFtpRestoreDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount - 1 && result.filesFailed == 1);
    CHECK(failedHas(result, "calibration_log.txt"));
    CHECK(localFiles[CALIBRATION_LOG_PATH] == fileText("local", "calibration_log.txt"));
    char want[96];
    snprintf(want, sizeof(want), "not taken: calibration_log.txt (Download incomplete: 9 of %lu bytes)",
             (unsigned long)backup.at("calibration_log.txt").size());
    CHECK(printed(want));
    checkNoJobLeft();

    // A 0 byte in a file on the server, which no file that this server wrote has: the file is
    // not taken. Not a file of lines either, where what stands behind the byte on its line would
    // be lost to every reader of it: the cache of client configurations is such a file.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    gFtpsClient.exactFitFails = (way == 2);
    putBackupOnServer(backup);
    putLocalFiles("local");
    server.files[kBase + "/client_config_cache.txt"] =
        std::string("dev:111\t{\"site\":\"new\"}") + '\0' + "{\"cut\":\ndev:222\t{\"site\":\"South\"}\n";
    server.files[kBase + "/calibration_log.txt"] = std::string("line one\nli") + '\0' + "ne two\n";
    server.files[kBase + "/panel_estimates.ndjson"] = backup.at("panel_estimates.ndjson") + '\0';
    server.files[kBase + "/contacts_config.json"] = backup.at("contacts_config.json") + '\0' + "{\"cut\":";
    result = performFtpRestoreDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount - 4 && result.filesFailed == 4);
    CHECK(failedHas(result, "client_config_cache.txt") && failedHas(result, "calibration_log.txt") &&
          failedHas(result, "panel_estimates.ndjson") && failedHas(result, "contacts_config.json"));
    CHECK(localFiles[localPathOf("client_config_cache.txt")] == fileText("local", "client_config_cache.txt"));
    CHECK(localFiles[CALIBRATION_LOG_PATH] == fileText("local", "calibration_log.txt"));
    CHECK(localFiles[localPathOf("panel_estimates.ndjson")] == fileText("local", "panel_estimates.ndjson"));
    CHECK(localFiles[CONTACTS_CONFIG_PATH] == fileText("local", "contacts_config.json"));
    CHECK(localFiles["/calibration_data.txt"] == backup.at("calibration_data.txt"));
    CHECK(printed("FTP restore: not taken: client_config_cache.txt (a 0 byte in the file)"));
    CHECK(printed("FTP restore: not taken: calibration_log.txt (a 0 byte in the file)"));
    CHECK(printed("FTP restore: not taken: panel_estimates.ndjson (a 0 byte in the file)"));
    CHECK(printed("FTP restore: not taken: contacts_config.json (a 0 byte in the file)"));
    CHECK(!gPanelEstimatesRestored);
    CHECK(localWrites.size() == kBackupFileCount - 4);
    checkNoJobLeft();

    // The largest file a backup uploads comes back, and one that is larger than any is passed
    // over with the files after it still restored.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    gFtpsClient.exactFitFails = (way == 2);
    putBackupOnServer(backup);
    putLocalFiles("local");
    server.files[kBase + "/calibration_log.txt"] = pattern(FTP_MAX_FILE_BYTES, 'c');
    server.files[kBase + "/calibration_data.txt"] = pattern(FTP_MAX_FILE_BYTES + 2, 'd');
    server.files.erase(kBase + "/panel_estimates.ndjson");
    result = performFtpRestoreDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount - 2 && result.filesFailed == 2);
    CHECK(!gPanelEstimatesRestored);  // the file of estimates did not come: nothing of it to take up
    CHECK(localFiles[CALIBRATION_LOG_PATH] == pattern(FTP_MAX_FILE_BYTES, 'c'));
    CHECK(localFiles["/calibration_data.txt"] == fileText("local", "calibration_data.txt"));
    CHECK(restoredFiles["/history_settings.json"] == backup.at("history_settings.json"));
    checkNoJobLeft();

    // The connection is lost in the third file's transfer: the two before it are restored, and
    // none of the eight steps after it waits for anything.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(backup);
    putLocalFiles("local");
    server.faultAtStep = 4 + 2 * 4 + 3;  // the login's four replies, two files of four, and the third's end
    server.fault = DROP_AFTER;
    const unsigned long started = hostNowMs;
    result = performFtpRestoreDetailed();
    CHECK(result.success && result.filesProcessed == 2 && result.filesFailed == kBackupFileCount - 2 + 1);
    CHECK(failedHas(result, "email_format.json") && failedHas(result, "client configs"));
    CHECK(localFiles["/email_format.json"] == fileText("local", "email_format.json"));
    CHECK(localFiles["/history_settings.json"] == fileText("local", "history_settings.json"));
    CHECK(hostNowMs - started <= (useFtps ? 15000UL : FTP_TIMEOUT_MS) + 1000);
    CHECK(printed("FTP restore: client configs not restored: Connection lost before the client configs"));
    checkNoJobLeft();
    CHECK(!hostDog.bitten);

    // A local file that cannot be written is counted, and the restore goes on.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(backup);
    localWriteFails = true;
    result = performFtpRestoreDetailed();
    CHECK(!result.success && result.filesProcessed == 0 && result.filesFailed == kBackupFileCount);
    CHECK(strcmp(result.errorMessage, "No files restored") == 0 && !gPanelEstimatesRestored);
    checkNoJobLeft();

    // A host that is off, with the connect held in the stack for 31 s: the guard carries it.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    server.reachable = false;
    server.connectBlocksMs = 30800;
    result = performFtpRestoreDetailed();
    CHECK(!result.success && result.errorMessage[0] != '\0');
    CHECK(!hostDog.bitten);
    checkNoJobLeft();
  }

  // FTP is off: nothing is tried, and no job begins.
  resetWorld();
  gConfig.ftpEnabled = false;
  FtpResult off = performFtpRestoreDetailed();
  CHECK(!off.success && strcmp(off.errorMessage, "FTP disabled") == 0);
  CHECK(server.ctrlConnects == 0 && gWebServer.ends == 0);
  gScenario.clear();
}

// ============================================================================
// The client configurations of a restore
// ============================================================================
static void addSnapshot(const char *uid, const char *site, const char *payload) {
  ClientConfigSnapshot &snap = gClientConfigs[gClientConfigCount++];
  memset(&snap, 0, sizeof(snap));
  strlcpy(snap.uid, uid, sizeof(snap.uid));
  strlcpy(snap.site, site, sizeof(snap.site));
  strlcpy(snap.payload, payload, sizeof(snap.payload));
  strlcpy(snap.configVersion, "A1B2C3D4", sizeof(snap.configVersion));
}

static const char *const kCachePath = "/fs/client_config_cache.txt";

// A client's configuration as readClientConfigSnapshots() takes it from the cache: on the line
// that begins with the uid and a tab, what stands up to the next tab or the line's end.
static std::string cachedConfigOf(const std::string &cache, const std::string &uid) {
  for (size_t at = 0; at < cache.size();) {
    size_t end = cache.find('\n', at);
    if (end == std::string::npos) {
      end = cache.size();
    }
    const std::string line = cache.substr(at, end - at);
    if (line.compare(0, uid.size() + 1, uid + "\t") == 0) {
      const size_t from = uid.size() + 1;
      const size_t tab = line.find('\t', from);
      return line.substr(from, tab == std::string::npos ? std::string::npos : tab - from);
    }
    at = end + 1;
  }
  return "(no line)";
}

static void testClientConfigRestore() {
  const std::string cfgA = "{\"site\":\"North\",\"monitors\":[{\"n\":\"Tank 1\"},{\"n\":\"Tank 2\"}]}";
  const std::string cfgB = "{\"site\":\"South\",\"monitors\":[{\"n\":\"Well\"}]}";
  const std::string cfgC = "{\"site\":\"West\",\"monitors\":[]}";
  const std::string manifest = "dev:111\tNorth\ndev:222\tSouth\ndev:333\tWest\n";
  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    gScenario = useFtps ? "client configs over FTPS" : "client configs over plain FTP";
    char err[128];
    uint8_t restored = 99;
    uint16_t missing = 99;  // clients of the list that the rebuilt cache has no line for

    // The three of the list come whole: the cache is their three lines.
    resetWorld();
    server.dirs.insert("/tankalarm");
    server.dirs.insert("/tankalarm/server");
    server.dirs.insert(kBase);
    server.dirs.insert(kBase + "/clients");
    server.files[kBase + "/clients_manifest.txt"] = manifest;
    server.files[kBase + "/clients/dev_111.json"] = cfgA;
    server.files[kBase + "/clients/dev_222.json"] = cfgB + "\n";
    server.files[kBase + "/clients/dev_333.json"] = cfgC;
    {
      FtpSession session;
      CHECK(login(useFtps, session));
      err[0] = '\0';
      CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing));
      CHECK(restored == 3 && missing == 0);
      CHECK(localFiles[kCachePath] == "dev:111\t" + cfgA + "\ndev:222\t" + cfgB + "\ndev:333\t" + cfgC + "\n");
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:111") == cfgA);
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:222") == cfgB);
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:333") == cfgC);
      logout(useFtps, session);
    }

    // A backup of firmware up to v2.3.1 has the UID's ':' in the names: read as well. Where both
    // names are there, the new one's file is taken, and nothing else is asked for.
    localFiles.clear();
    server.files[kBase + "/clients/dev:222.json"] = "{\"site\":\"South, before the update\"}";
    server.files[kBase + "/clients/dev:333.json"] = cfgC;
    server.files.erase(kBase + "/clients/dev_333.json");
    {
      FtpSession session;
      CHECK(login(useFtps, session));
      server.log.clear();
      CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing));
      CHECK(restored == 3);
      CHECK(localFiles[kCachePath] == "dev:111\t" + cfgA + "\ndev:222\t" + cfgB + "\ndev:333\t" + cfgC + "\n");
      CHECK(printed("FTP restore client config: " + kBase + "/clients/dev:333.json"));
      CHECK(logged("RETR " + kBase + "/clients/dev:222.json") == 0);

      // The file of the new name is there and does not come this time: the one of the old name is
      // an older configuration, and is not taken in its place. The copy held here stays.
      addSnapshot("dev:222", "South", "{\"site\":\"South\",\"held\":true}");
      server.refusesRetr.insert(kBase + "/clients/dev_222.json");
      missing = 99;
      CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing) && restored == 2);
      CHECK(missing == 0);  // the copy held here has its line
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:222") == "{\"site\":\"South\",\"held\":true}");
      CHECK(logged("RETR " + kBase + "/clients/dev:222.json") == 0);
      server.refusesRetr.clear();
      gClientConfigCount = 0;
      logout(useFtps, session);
    }
    server.files.erase(kBase + "/clients/dev:222.json");
    server.files.erase(kBase + "/clients/dev:333.json");
    server.files[kBase + "/clients/dev_333.json"] = cfgC;

    // One was cut on the server by an upload, one has a line break in it, one is longer than a
    // snapshot holds: none of them takes a line of the cache. The copy that this server holds of
    // a client keeps its line, and a client that it holds no copy of has none.
    localFiles.clear();
    localWrites.clear();
    server.files[kBase + "/clients/dev_111.json"] = cfgA.substr(0, cfgA.size() - 3);
    server.files[kBase + "/clients/dev_222.json"] = "{\"site\":\"South\",\n\"monitors\":[]}";
    addSnapshot("dev:111", "North", "{\"site\":\"North\",\"held\":true}");
    {
      FtpSession session;
      CHECK(login(useFtps, session));
      CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing));
      CHECK(restored == 1 && missing == 1);  // dev:333 came, dev:111 is kept, dev:222 has no line
      char line[CLIENT_CONFIG_CACHE_LINE_MAX];
      CHECK(formatClientConfigLine(gClientConfigs[0], line, sizeof(line)) > 0);
      CHECK(localFiles[kCachePath] == std::string(line) + "dev:333\t" + cfgC + "\n");
      CHECK(printed("FTP restore: client config not retrieved, local copy kept: dev:111"));
      CHECK(printed("FTP restore: client config not retrieved: dev:222"));
      // The cache that was not read holds what memory does not: it stays where a client is missing.
      localFiles.clear();
      gStored[STORE_CLIENT_CONFIGS] = TANKALARM_STORED_UNREAD;
      missing = 99;
      CHECK(!ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing));
      CHECK(restored == 0 && missing == 0 && localFiles.count(kCachePath) == 0);  // (not rebuilt)
      CHECK(strcmp(err, "1 client config(s) not retrieved; cache left as it is") == 0);
      gStored[STORE_CLIENT_CONFIGS] = TANKALARM_STORED_READ;
      // As long as a snapshot's room, less the 0: taken, also by FTPS library 0.3.0, which fails
      // a download that fills its room (the shared buffer has room to spare). One byte more: not.
      gFtpsClient.exactFitFails = true;
      std::string longest = "{\"pad\":\"" + std::string(CLIENT_CONFIG_SNAPSHOT_PAYLOAD_MAX - 11, 'x') + "\"}";
      CHECK(longest.size() == CLIENT_CONFIG_SNAPSHOT_PAYLOAD_MAX - 1);
      server.files[kBase + "/clients/dev_222.json"] = longest;
      CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing) && restored == 2);
      CHECK(localFiles[kCachePath].find("dev:222\t" + longest + "\n") != std::string::npos);
      longest.insert(9, "x");
      server.files[kBase + "/clients/dev_222.json"] = longest;
      CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing) && restored == 1);
      CHECK(missing == 1 && localFiles[kCachePath].find("dev:222") == std::string::npos);

      // A tab in a configuration. A line of the cache is "uid<tab>config", and its reader takes a
      // config up to the first tab: a file with one between two of its values is JSON all the
      // same, and takes no line (it used to, and came back cut). A tab that is written out in a
      // text ("\t", as the server writes it) is none, and one at the file's end is a blank that
      // is dropped. Another control character in a text is the text's own, as the server writes
      // it too. A carriage return between two values is a line end, and counts as the tab does.
      Serial.printed.clear();
      const std::string ownText = "{\"site\":\"So\\tu\x1bth\"}";
      server.files[kBase + "/clients/dev_111.json"] = "{\"site\":\t\"North\",\"monitors\":[]}";
      server.files[kBase + "/clients/dev_222.json"] = ownText + "\t\r\n";
      server.files[kBase + "/clients/dev_333.json"] = "{\"site\":\"West\",\r\"monitors\":[]}";
      CHECK(ftpIsWholeJson(server.files[kBase + "/clients/dev_111.json"].data(), 31));  // what the JSON check lets by
      CHECK(ftpIsWholeJson(server.files[kBase + "/clients/dev_333.json"].data(), 30));
      CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing) && restored == 1);
      CHECK(localFiles[kCachePath] == std::string(line) + "dev:222\t" + ownText + "\n");
      CHECK(printed("FTP restore: client config not retrieved, local copy kept: dev:111"));
      CHECK(printed("FTP restore: client config not retrieved: dev:333"));
      // Read back as the cache is read, the config that was taken is the server's, whole.
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:222") == ownText);
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:111") == "{\"site\":\"North\",\"held\":true}");
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:333") == "(no line)");

      // A 0 byte in a configuration on the server. What stands before it can be one whole JSON
      // text and what stands behind it anything: read as a text that ends at its 0, such a file
      // passed every check and took the client's line with what stands before the byte. All of
      // what came is looked at, and the file takes no line; the copy this server holds is kept.
      Serial.printed.clear();
      const std::string hidden = std::string("{\"site\":\"new\"}") + '\0' + "{\"cut\":";
      CHECK(ftpIsWholeJson(hidden.data(), strlen(hidden.c_str())));  // what the checks saw of it
      server.files[kBase + "/clients/dev_111.json"] = hidden;
      server.files[kBase + "/clients/dev_222.json"] = ownText;
      server.files[kBase + "/clients/dev_333.json"] = cfgC + '\0';
      CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing) && restored == 1);
      CHECK(localFiles[kCachePath] == std::string(line) + "dev:222\t" + ownText + "\n");
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:111") == "{\"site\":\"North\",\"held\":true}");
      CHECK(printed("FTP restore: client config not retrieved, local copy kept: dev:111"));
      CHECK(printed("FTP restore: client config not retrieved: dev:333"));
      // Wherever the byte stands: before the text, in it, behind it, and among the blanks at the
      // file's ends, which are dropped only as far as the byte.
      for (size_t at = 0; at <= cfgC.size(); ++at) {
        std::string zeroIn = cfgC;
        zeroIn.insert(at, 1, '\0');
        server.files[kBase + "/clients/dev_333.json"] = zeroIn;
        CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing) && restored == 1);
        CHECK(cachedConfigOf(localFiles[kCachePath], "dev:333") == "(no line)");
        CHECK(localFiles[kCachePath].find('\0') == std::string::npos);
      }
      const std::string zeroAmongBlanks[] = {std::string(" ") + '\0' + " " + cfgC, cfgC + " " + '\0' + " \n",
                                             std::string(1, '\0'), std::string(" \n") + '\0'};
      for (size_t i = 0; i < sizeof(zeroAmongBlanks) / sizeof(zeroAmongBlanks[0]); ++i) {
        server.files[kBase + "/clients/dev_333.json"] = zeroAmongBlanks[i];
        CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing) && restored == 1);
        CHECK(cachedConfigOf(localFiles[kCachePath], "dev:333") == "(no line)");
      }
      // Without the byte the same text is taken, with the blanks at its ends dropped, and nothing
      // of the files before it is left in what is taken.
      server.files[kBase + "/clients/dev_333.json"] = "\n " + cfgC + " \r\n";
      CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing) && restored == 2);
      CHECK(localFiles[kCachePath] == std::string(line) + "dev:222\t" + ownText + "\ndev:333\t" + cfgC + "\n");
      // A file of blanks alone, and an empty one, take no line.
      server.files[kBase + "/clients/dev_333.json"] = " \r\n\t ";
      CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing) && restored == 1);
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:333") == "(no line)");
      server.files[kBase + "/clients/dev_333.json"] = "";
      CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing) && restored == 1);
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:333") == "(no line)");
      logout(useFtps, session);
    }

    // The list itself came short: the cache is built from it, so it is not built.
    localFiles.clear();
    localFiles[kCachePath] = "the cache as it was";
    server.files[kBase + "/clients/dev_111.json"] = cfgA;
    server.files[kBase + "/clients/dev_222.json"] = cfgB;
    {
      FtpSession session;
      CHECK(login(useFtps, session));
      server.arm(0, NO_FAULT);
      server.cutTransfer = 1;
      server.cutKeeps = 14;  // "dev:111\tNorth\n": one client of three
      err[0] = '\0';
      CHECK(!ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing));
      CHECK(restored == 0 && localFiles[kCachePath] == "the cache as it was");
      CHECK(strcmp(err, "Download incomplete: 14 of 41 bytes") == 0);
      CHECK(server.transfers == 1);  // no client's file was asked for
      server.cutTransfer = 0;

      // A 0 byte in the list. Its reader takes the list to end there, so the clients named behind
      // the byte would drop out of the cache that is rebuilt from it, as with a list that came
      // short: not rebuilt, and no client's file is asked for.
      const std::string zeroLists[] = {std::string("dev:111\tNorth\n") + '\0' + "dev:222\tSouth\ndev:333\tWest\n",
                                       std::string("dev:111\tNo") + '\0' + "rth\ndev:222\tSouth\ndev:333\tWest\n",
                                       std::string(1, '\0') + manifest, manifest + '\0'};
      for (size_t i = 0; i < sizeof(zeroLists) / sizeof(zeroLists[0]); ++i) {
        server.files[kBase + "/clients_manifest.txt"] = zeroLists[i];
        server.arm(0, NO_FAULT);
        err[0] = '\0';
        restored = 99;
        CHECK(!ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing));
        CHECK(restored == 0 && localFiles[kCachePath] == "the cache as it was");
        CHECK(strcmp(err, "The list of clients on the server is damaged") == 0);
        CHECK(server.transfers == 1);
      }
      // (The list as it was, on the same session: all three come.)
      server.files[kBase + "/clients_manifest.txt"] = manifest;
      server.files[kBase + "/clients/dev_333.json"] = cfgC;
      server.arm(0, NO_FAULT);
      missing = 99;
      CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing) && restored == 3);
      CHECK(missing == 0 && server.transfers == 4);
      localFiles[kCachePath] = "the cache as it was";

      // The list's size cannot be asked for any more: the same.
      server.arm(4, DROP_AFTER);
      CHECK(!ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing));
      CHECK(localFiles[kCachePath] == "the cache as it was");
      logout(useFtps, session);
    }

    // No list on the server (a backup without client configurations): nothing to do, no failure.
    server.files.erase(kBase + "/clients_manifest.txt");
    {
      FtpSession session;
      CHECK(login(useFtps, session));
      missing = 99;
      CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing) && restored == 0);
      CHECK(missing == 0 && localFiles[kCachePath] == "the cache as it was");
      // The same question on a session that has ended is a failure: nothing was looked at.
      logout(useFtps, session);
      err[0] = '\0';
      CHECK(!ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing));
      CHECK(strcmp(err, "Connection lost before the client configs") == 0);
    }

    // A line of the list that is longer than a client's file name can be (a damaged list): no
    // file is asked for under the name it would be cut to.
    {
      const std::string longUid(100, 'x');
      const std::string cutTo = "clients/" + longUid.substr(0, 87);  // what 96 bytes would hold of it
      server.files[kBase + "/clients_manifest.txt"] = longUid + "\tNowhere\ndev:333\tWest\n";
      server.files[kBase + "/" + cutTo] = "{\"not\":\"this client's\"}";
      server.files[kBase + "/clients/dev_333.json"] = cfgC;
      localFiles.clear();
      FtpSession session;
      CHECK(login(useFtps, session));
      server.arm(0, NO_FAULT);
      CHECK(ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing) && restored == 1);
      CHECK(localFiles[kCachePath] == "dev:333\t" + cfgC + "\n");
      for (size_t i = 0; i < server.log.size(); ++i) {
        CHECK(server.log[i].find("xxx") == std::string::npos);
      }
      logout(useFtps, session);
      server.files.erase(kBase + "/" + cutTo);
      localFiles[kCachePath] = "the cache as it was";
    }

    // None of the listed files comes: the cache stays.
    server.files[kBase + "/clients_manifest.txt"] = manifest;
    server.files.erase(kBase + "/clients/dev_111.json");
    server.files.erase(kBase + "/clients/dev_222.json");
    server.files.erase(kBase + "/clients/dev_333.json");
    {
      FtpSession session;
      CHECK(login(useFtps, session));
      missing = 99;
      CHECK(!ftpRestoreClientConfigs(session, useFtps, err, sizeof(err), restored, missing));
      CHECK(missing == 0);  // (the cache was not rebuilt)
      CHECK(strcmp(err, "No client config could be retrieved") == 0);
      CHECK(localFiles[kCachePath] == "the cache as it was");
      logout(useFtps, session);
    }
    CHECK(!hostDog.bitten);
  }
  gScenario.clear();
}

// ============================================================================
// What memory holds of the restored files
// ============================================================================
static SensorRecord &addSensor(const char *uid, uint8_t k, const char *site, float level, double updated,
                               double firstSeen) {
  SensorRecord *rec = upsertSensorRecord(uid, k);
  strlcpy(rec->site, site, sizeof(rec->site));
  rec->currentValue = level;
  rec->lastUpdateEpoch = updated;
  rec->readingEpoch = updated;
  rec->firstSeenEpoch = firstSeen;
  return *rec;
}

// The server starts again: memory has what the loaders make of the files.
static void restartServer() {
  memset((void *)gSensorRecords, 0, sizeof(gSensorRecords));
  gSensorRecordCount = 0;
  initSensorHashTable();
  memset((void *)gClientMetadata, 0, sizeof(gClientMetadata));
  gClientMetadataCount = 0;
  gSensorRegistryDirty = gClientMetadataDirty = false;
  gStored[STORE_REGISTRY] = gStored[STORE_METADATA] = TANKALARM_STORED_NONE;
  loadSensorRegistry();
  loadClientMetadataCache();
}

static double numberIn(const std::string &json, const char *uid, int k, const char *key) {
  JsonDocument doc;
  CHECK(!deserializeJson(doc, json));
  for (JsonObject entry : doc.as<JsonArray>()) {
    if (strcmp(entry["c"] | "", uid) == 0 && (k < 0 || (entry["k"] | -1) == k)) {
      return entry[key] | -1.0;
    }
  }
  return -2.0;  // no such entry
}

// The backup's own copies, as a server saved them on 2025-12-10
static std::map<std::string, std::string> recordsBackup() {
  std::map<std::string, std::string> files = sampleBackup();
  files["sensor_registry.json"] =
      "[{\"c\":\"dev:111\",\"k\":1,\"un\":7,\"s\":\"North\",\"n\":\"Oil\",\"l\":50.5,\"a\":false,\"u\":1765400000,\"fs\":1700000000},"
      "{\"c\":\"dev:111\",\"k\":2,\"s\":\"North\",\"n\":\"Water\",\"l\":12,\"a\":true,\"at\":\"high\",\"u\":1765400001,\"fs\":1700000001},"
      "{\"c\":\"dev:222\",\"k\":1,\"s\":\"South\",\"n\":\"Well\",\"l\":80,\"a\":false,\"u\":1765400002,\"fs\":1700000002}]";
  files["client_metadata.json"] =
      "[{\"c\":\"dev:111\",\"v\":12.5,\"ve\":1765400000,\"lat\":41.5,\"lon\":-88.25,\"le\":1765000000,\"go\":\"LOT\",\"gx\":10,"
      "\"gy\":20,\"fv\":\"2.3.0\",\"sb\":3,\"sr\":-80,\"sp\":-100,\"sq\":-9,\"sn\":\"lte\",\"se\":1765400000},"
      "{\"c\":\"dev:222\",\"v\":11.5,\"ve\":1765400002,\"lat\":40.5,\"lon\":-89.75,\"le\":1765000002,\"go\":\"ILX\",\"gx\":30,"
      "\"gy\":40,\"fv\":\"2.2.9\",\"sb\":1,\"sr\":-91,\"sp\":-114,\"sq\":-16,\"sn\":\"emtc\",\"se\":1765400002,"
      "\"sa\":\"solar\",\"sae\":1765300000}]";
  files["contacts_config.json"] =
      "{\"contacts\":[{\"id\":\"c1\",\"name\":\"A\"}],\"smsOptOut\":[\"+15550100001\"],\"smsAlertRecipients\":[\"c1\"]}";
  files["history_settings.json"] =
      "{\"hotDays\":60,\"warmMonths\":12,\"ftpArchive\":false,\"ftpHour\":5,\"lastSync\":1764600000,\"lastPrune\":1765300000,"
      "\"pruned\":9,\"lastRollup\":20251209}";
  return files;
}

static void testTakenUp() {
  const std::map<std::string, std::string> backup = recordsBackup();
  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    gScenario = useFtps ? "taken up after a restore over FTPS" : "taken up after a restore over plain FTP";

    // A server on a new board that has heard one of its clients since. Its next save used to write
    // that one alone over the restored registry and client data.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(backup);
    addSensor("dev:222", 1, "South", 81.5f, 1766359000.0, 1766359000.0);
    ClientMetadata *meta = findOrCreateClientMetadata("dev:222");
    meta->vinVoltage = 12.75f;
    meta->vinVoltageEpoch = 1766359000.0;
    strlcpy(meta->firmwareVersion, "2.3.1", sizeof(meta->firmwareVersion));
    meta->lastHeardEpoch = 1766359000.0;
    gSensorRegistryDirty = gClientMetadataDirty = false;
    FtpResult result = performFtpRestoreDetailed();
    CHECK(result.success && result.filesFailed == 0);
    CHECK(!printed("Contacts restored, without the opt-outs"));  // it had no contacts of its own
    // Nothing of it is left to save, and a restart right after the restore finds it all: with the
    // backup's own text in the files until the next save, it would be the old readings again.
    CHECK(!gSensorRegistryDirty && !gClientMetadataDirty && localWrites.size() == kBackupFileCount);
    CHECK(findClientMetadata("dev:222") && findClientMetadata("dev:222")->lastHeardEpoch == 1766359000.0);
    SensorRecord *rec = nullptr;
    for (int restarted = 0; restarted < 2; ++restarted) {
      if (restarted) restartServer();
      CHECK(gSensorRecordCount == 3 && gClientMetadataCount == 2);
      rec = findSensorByHash("dev:111", 1);
      CHECK(rec && strcmp(rec->label, "Oil") == 0 && rec->userNumber == 7 && rec->currentValue == 50.5f);
      rec = findSensorByHash("dev:111", 2);
      CHECK(rec && rec->alarmActive && strcmp(rec->alarmType, "high") == 0);
      rec = findSensorByHash("dev:222", 1);  // the later reading, and the earlier first day
      CHECK(rec && rec->currentValue == 81.5f && rec->lastUpdateEpoch == 1766359000.0);
      CHECK(rec && rec->firstSeenEpoch == 1700000002.0);
      meta = findClientMetadata("dev:222");  // each reading from where it is later
      CHECK(meta && meta->vinVoltage == 12.75f && meta->vinVoltageEpoch == 1766359000.0);
      CHECK(meta && meta->latitude == 40.5f && meta->nwsGridValid && strcmp(meta->nwsGridOffice, "ILX") == 0);
      CHECK(meta && strcmp(meta->firmwareVersion, "2.3.1") == 0 && meta->signalBars == 1);
      CHECK(meta && strcmp(meta->lastSystemAlarmType, "solar") == 0);
      meta = findClientMetadata("dev:111");
      CHECK(meta && meta->signalBars == 3 && meta->longitude == -88.25f && meta->nwsGridX == 10);
    }
    CHECK(numberIn(localFiles[SENSOR_REGISTRY_PATH], "dev:111", 1, "un") == 7.0);
    CHECK(numberIn(localFiles[SENSOR_REGISTRY_PATH], "dev:222", 1, "l") == 81.5);
    CHECK(numberIn(localFiles[CLIENT_METADATA_CACHE_PATH], "dev:111", -1, "lat") == 41.5);

    // The history settings are the backup's, also in memory, and stay so at the next save.
    CHECK(gHistorySettings.hotTierRetentionDays == 60 && gHistorySettings.warmTierRetentionMonths == 12);
    CHECK(!gHistorySettings.ftpArchiveEnabled && gHistorySettings.ftpSyncHour == 5);
    CHECK(gHistorySettings.lastFtpSyncEpoch == 1764600000.0 && gLastDailyRollupDate == 20251209);
    CHECK(saveHistorySettings());
    CHECK(localFiles["/history_settings.json"] == backup.at("history_settings.json"));

    // The same server, some days on: what was done since is not done again, and who opted out since
    // stays opted out. The contacts themselves are the backup's again, and so is what is read next.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(backup);
    gHistorySettings.lastFtpSyncEpoch = 1766300000.0;
    gHistorySettings.lastPruneEpoch = 1766310000.0;
    gHistorySettings.totalRecordsPruned = 21;
    gLastDailyRollupDate = 20251220;
    CHECK(saveHistorySettings());
    {
      JsonDocument now;
      deserializeJson(now, "{\"contacts\":[{\"id\":\"c2\",\"name\":\"B\"}],\"smsOptOut\":[\"+15550100002\"],"
                           "\"emailOptOut\":[\"b@example.com\"]}");
      CHECK(storeContactsConfig(now) == CONTACTS_WRITTEN && gContactsCacheValid);
    }
    addSensor("dev:333", 1, "West", 5.0f, 1766359000.0, 1766000000.0);  // set up since
    localWrites.clear();
    restoredFiles.clear();
    result = performFtpRestoreDetailed();
    CHECK(result.success && result.filesFailed == 0);
    // (It was in the text already when each file was written: a restart right after it loses none.)
    CHECK(localWrites.size() == kBackupFileCount && restoredFiles.size() == kBackupFileCount);
    CHECK(!printed("Contacts restored, without the opt-outs"));
    const HistorySettings merged = gHistorySettings;
    gHistorySettings = HistorySettings{90, 24, true, 3, 0.0, 0.0, 0};
    gLastDailyRollupDate = 0;
    loadHistorySettings();
    CHECK(gHistorySettings.lastFtpSyncEpoch == merged.lastFtpSyncEpoch && gLastDailyRollupDate == 20251220);
    CHECK(gHistorySettings.hotTierRetentionDays == 60 && !gHistorySettings.ftpArchiveEnabled);
    CHECK(gHistorySettings.lastFtpSyncEpoch == 1766300000.0 && gHistorySettings.lastPruneEpoch == 1766310000.0);
    CHECK(gHistorySettings.totalRecordsPruned == 21 && gLastDailyRollupDate == 20251220);
    CHECK(localFiles["/history_settings.json"].find("\"hotDays\":60,") != std::string::npos);
    CHECK(localFiles["/history_settings.json"].find("\"lastSync\":1766300000,") != std::string::npos);
    JsonDocument contacts;
    CHECK(readContactsConfig(contacts) == TANKALARM_STORED_READ);
    CHECK(strcmp(contacts["contacts"][0]["id"] | "", "c1") == 0 && contacts["contacts"].size() == 1);
    CHECK(contacts["smsOptOut"].size() == 2 && strcmp(contacts["smsOptOut"][1] | "", "+15550100002") == 0);
    CHECK(contacts["emailOptOut"].size() == 1);
    CHECK(localFiles[CONTACTS_CONFIG_PATH].find("b@example.com") != std::string::npos);
    CHECK(gSensorRecordCount == 4 && findSensorByHash("dev:333", 1) != nullptr);

    // Full lists, which drop their first entry for a new one. Everybody of this server's stays on
    // them, wherever they stand on the backup's (`turned`: in another order than here), and what
    // the backup alone has gives way.
    struct { int theirs, oursFrom, ours, both; } const lists[] = {
      {32, 0, 31, 31},   // and one more here: the backup's last one goes, not its first
      {32, 32, 32, 0},   // nobody is on both
      {32, 30, 4, 2},
      {31, 31, 1, 0},    // one place is left
      {5, 3, 32, 2},
    };
    static_assert(sizeof(lists) / sizeof(lists[0]) == 5, "ten runs");
    static_assert(MAX_SMS_OPTOUT_ENTRIES == 32 && MAX_EMAIL_OPTOUT_ENTRIES == 32, "the numbers above");
    for (int run = 0; run < 10; ++run) {
      const auto &list = lists[run / 2];
      const bool turned = (run % 2) != 0;
      auto person = [](int i, bool email) {
        char who[32];
        snprintf(who, sizeof(who), email ? "p%03d@example.com" : "+15550101%03d", i);
        return std::string(who);
      };
      const bool oneMore = list.ours == 31;
      JsonDocument theirs, ours;
      for (int email = 0; email < 2; ++email) {
        const char *key = email ? "emailOptOut" : "smsOptOut";
        for (int i = 0; i < list.theirs; ++i) theirs[key].add(person(i, email != 0));
        for (int i = 0; i < list.ours; ++i) {
          ours[key].add(person(list.oursFrom + (turned ? list.ours - 1 - i : i), email != 0));
        }
        if (oneMore) ours[key].add(person(900, email != 0));
      }
      theirs["contacts"].to<JsonArray>();
      ours["contacts"].to<JsonArray>();
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      std::map<std::string, std::string> files = backup;
      files["contacts_config.json"].clear();
      serializeJson(theirs, files["contacts_config.json"]);
      putBackupOnServer(files);
      CHECK(storeContactsConfig(ours) == CONTACTS_WRITTEN);
      result = performFtpRestoreDetailed();
      CHECK(result.success && result.filesFailed == 0);
      contacts.clear();
      CHECK(readContactsConfig(contacts) == TANKALARM_STORED_READ);
      for (int email = 0; email < 2; ++email) {
        const char *key = email ? "emailOptOut" : "smsOptOut";
        std::set<std::string> listed;
        for (JsonVariantConst v : contacts[key].as<JsonArrayConst>()) listed.insert(v.as<const char *>());
        const int everybody = list.theirs + list.ours - list.both + (oneMore ? 1 : 0);
        CHECK(listed.size() == contacts[key].size() && (int)listed.size() == std::min(everybody, 32));
        for (JsonVariantConst v : ours[key].as<JsonArrayConst>()) CHECK(listed.count(v.as<const char *>()) == 1);
        // Of the backup's, the first ones go.
        const int room = 32 - (int)ours[key].size();
        int kept = 0;
        for (int i = list.theirs - 1; i >= 0; --i) {
          const bool known = i >= list.oursFrom && i < list.oursFrom + list.ours;
          if (known) continue;
          CHECK(listed.count(person(i, email != 0)) == (kept < room ? 1u : 0u));
          ++kept;
        }
      }
    }

    // Somebody opted out of one of the two since, and nobody of the other.
    for (int email = 0; email < 2; ++email) {
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(backup);
      JsonDocument now;
      now["contacts"].to<JsonArray>();
      now[email ? "emailOptOut" : "smsOptOut"].add(email ? "b@example.com" : "+15550100002");
      CHECK(storeContactsConfig(now) == CONTACTS_WRITTEN);
      CHECK(performFtpRestoreDetailed().success);
      contacts.clear();
      CHECK(readContactsConfig(contacts) == TANKALARM_STORED_READ && contacts["contacts"].size() == 1);
      CHECK(contacts["smsOptOut"].size() == (email ? 1u : 2u) && contacts["emailOptOut"].size() == (email ? 1u : 0u));
    }

    // Nobody opted out since: the contacts are the backup's text, and are not written again. The
    // same goes for the history settings where nothing was done since. Set to what they were before
    // the restore, those are saved, though this server's own last save had the same text.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(backup);
    localFiles[CONTACTS_CONFIG_PATH] = "{\"contacts\":[],\"smsOptOut\":[\"+15550100001\"]}";
    const HistorySettings before = {90, 24, true, 3, 1764600000.0, 1765300000.0, 9};
    gHistorySettings = before;
    gLastDailyRollupDate = 20251209;
    CHECK(saveHistorySettings());
    localWrites.clear();
    restoredFiles.clear();
    result = performFtpRestoreDetailed();
    CHECK(result.success && localFiles[CONTACTS_CONFIG_PATH] == backup.at("contacts_config.json"));
    CHECK(gHistorySettings.hotTierRetentionDays == 60);
    CHECK(localWrites.size() == kBackupFileCount && restoredFiles.size() == kBackupFileCount);
    gHistorySettings = before;
    CHECK(saveHistorySettings());
    CHECK(localFiles["/history_settings.json"].find("\"hotDays\":90,") != std::string::npos);

    // A file that does not come leaves memory's copy as it is, whatever is on the flash.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(backup);
    server.files.erase(kBase + "/sensor_registry.json");
    server.files.erase(kBase + "/client_metadata.json");
    server.files.erase(kBase + "/contacts_config.json");
    server.files.erase(kBase + "/history_settings.json");
    localFiles[SENSOR_REGISTRY_PATH] = backup.at("sensor_registry.json");
    localFiles[CLIENT_METADATA_CACHE_PATH] = backup.at("client_metadata.json");
    localFiles["/history_settings.json"] = backup.at("history_settings.json");
    localWriteFails = true;
    {
      JsonDocument now;
      deserializeJson(now, "{\"contacts\":[],\"smsOptOut\":[\"+15550100003\"]}");
      CHECK(storeContactsConfig(now) == CONTACTS_IN_MEMORY);
    }
    localWriteFails = false;
    result = performFtpRestoreDetailed();
    CHECK(result.success && result.filesFailed == 4);
    CHECK(gSensorRecordCount == 0 && gClientMetadataCount == 0 && !gSensorRegistryDirty && !gClientMetadataDirty);
    CHECK(gHistorySettings.hotTierRetentionDays == 90 && localWrites.size() == kBackupFileCount - 4);
    contacts.clear();
    CHECK(readContactsConfig(contacts) == TANKALARM_STORED_READ && contacts["smsOptOut"].size() == 1);

    // A backup with as many sensors as the registry holds, and two here that it does not know: the
    // two that report now have their places, and the longest silent of the backup's give way.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    std::map<std::string, std::string> full = backup;
    std::string rows = "[";
    for (int i = 0; i < MAX_SENSOR_RECORDS; ++i) {
      char row[128];
      snprintf(row, sizeof(row), "%s{\"c\":\"dev:9%02d\",\"k\":1,\"l\":1,\"a\":false,\"u\":%d}", i ? "," : "", i, 1765000000 + i);
      rows += row;
    }
    full["sensor_registry.json"] = rows + "]";
    putBackupOnServer(full);
    addSensor("dev:222", 1, "South", 81.5f, 1766359000.0, 1766000000.0);
    addSensor("dev:222", 2, "South", 82.5f, 1766359001.0, 1766000000.0);
    result = performFtpRestoreDetailed();
    CHECK(result.success && gSensorRecordCount == MAX_SENSOR_RECORDS);
    CHECK(findSensorByHash("dev:222", 1) && findSensorByHash("dev:222", 2) && findSensorByHash("dev:963", 1));
    CHECK(!findSensorByHash("dev:900", 1) && !findSensorByHash("dev:901", 1) && findSensorByHash("dev:902", 1));
    rec = findSensorByHash("dev:222", 2);
    CHECK(rec && rec->currentValue == 82.5f && rec->lastUpdateEpoch == 1766359001.0);

    // This server's own contacts do not read, or are damaged. No memory is wanting: the restore puts
    // contacts in their place again, and says that nobody's opt-out since the backup is in them.
    for (int damaged = 0; damaged < 2; ++damaged) {
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(backup);
      localFiles[CONTACTS_CONFIG_PATH] = damaged ? "{\"contacts\":[],\"smsOptOut\":[\"+155501"
                                                 : "{\"contacts\":[],\"smsOptOut\":[\"+15550100004\"]}";
      if (!damaged) {
        localUnreadable.insert(CONTACTS_CONFIG_PATH);
      }
      result = performFtpRestoreDetailed();
      localUnreadable.clear();
      CHECK(result.success && result.filesFailed == 0);
      CHECK(localFiles[CONTACTS_CONFIG_PATH] == backup.at("contacts_config.json"));
      CHECK(gStored[STORE_CONTACTS] == TANKALARM_STORED_READ);
      CHECK(printed("Contacts restored, without the opt-outs since the backup"));
    }

    // The same for its history settings: there was no memory for them at the start, and now they do
    // not read at all.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(backup);
    localFiles["/history_settings.json"] = fileText("local", "history_settings.json");
    localUnreadable.insert("/history_settings.json");
    gStored[STORE_HISTORY_SETTINGS] = TANKALARM_STORED_UNREAD;
    gStoreNoMemory[STORE_HISTORY_SETTINGS] = true;
    result = performFtpRestoreDetailed();
    localUnreadable.clear();
    CHECK(result.success && result.filesFailed == 0);
    CHECK(gStored[STORE_HISTORY_SETTINGS] == TANKALARM_STORED_READ && gHistorySettings.hotTierRetentionDays == 60);

    // Whole JSON of another kind than the file holds, and JSON that is no more than whole: not
    // taken, and this server keeps what it has.
    const char *const others[2][2] = {{"{\"end\":true}", "[1,2]"}, {"[{\"c\":\"dev:1\",\"l\":1.2.3}]", "{\"hotDays\":1.2.3}"}};
    for (int kind = 0; kind < 2; ++kind) {
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      std::map<std::string, std::string> files = backup;
      files["sensor_registry.json"] = files["client_metadata.json"] = others[kind][0];
      files["contacts_config.json"] = files["history_settings.json"] = others[kind][1];
      putBackupOnServer(files);
      putLocalFiles("local");
      addSensor("dev:222", 1, "South", 81.5f, 1766359000.0, 1766000000.0);
      findOrCreateClientMetadata("dev:222");
      gSensorRegistryDirty = gClientMetadataDirty = false;
      result = performFtpRestoreDetailed();
      CHECK(result.success && result.filesFailed == 4);
      for (const char *name : {"sensor_registry.json", "client_metadata.json", "contacts_config.json", "history_settings.json"}) {
        CHECK(failedHas(result, name) && localFiles[localPathOf(name)] == fileText("local", name));
        CHECK(printed(std::string("not taken: ") + name + " (it does not parse: " +
                      (kind ? "InvalidInput" : "not the expected kind of document") + ")"));
      }
      CHECK(gSensorRecordCount == 1 && gClientMetadataCount == 1 && !gSensorRegistryDirty && !gClientMetadataDirty);
      CHECK(gHistorySettings.hotTierRetentionDays == 90);
    }

    // The largest file there can be, with an opt-out of this server's own: it has room for it, or
    // it is not taken. (One byte more than a file of the backup can have would not be written.)
    for (int tooLarge = 0; tooLarge < 2; ++tooLarge) {
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      const std::string optOut = ",\"smsOptOut\":[\"+15550100002\"]";
      std::string text = "{\"contacts\":[],\"pad\":\"";
      text += std::string(FTP_MAX_FILE_BYTES - text.size() - optOut.size() - 2 + tooLarge, 'x') + "\"}";
      std::map<std::string, std::string> files = backup;
      files["contacts_config.json"] = text;
      putBackupOnServer(files);
      JsonDocument now;
      now["contacts"].to<JsonArray>();
      now["smsOptOut"].add("+15550100002");
      CHECK(storeContactsConfig(now) == CONTACTS_WRITTEN);
      const std::string own = localFiles[CONTACTS_CONFIG_PATH];
      result = performFtpRestoreDetailed();
      CHECK(result.success && result.filesFailed == tooLarge);
      CHECK(localFiles[CONTACTS_CONFIG_PATH] == (tooLarge ? own : text.substr(0, text.size() - 1) + optOut + "}"));
      CHECK(tooLarge == (printed("contacts_config.json (no room for it with what this server has of its own)") ? 1 : 0));
      CHECK(gContactsCacheValid == (tooLarge != 0));
    }
    CHECK(!hostDog.bitten);
  }
  gScenario.clear();
}

// A client's daily reports say whether its signal is weak. Of one that is not, the server keeps the
// report's time alone: an older word of a weak signal is then no news, neither in a report that
// comes late nor in a backup, and also when the server has restarted since.
struct Signal {
  int bars, rssi, rsrp, rsrq;
  const char *rat;
};
static const Signal kNotWeak = {-1, 0, 0, 0, ""};
static const Signal kWeakOnes[] = {{1, -91, -114, -16, "emtc"},  // the backup's, of dev:222
                                   {1, -89, -112, -15, "gsm"},   // a report's own
                                   {1, -95, -118, -19, "lte"}};  // a late report's

// The report, as handleDaily() hands it on, and the save that loop() makes once something changed.
static void reportSignal(const Signal &signal, double at) {
  JsonDocument doc;
  if (signal.bars > 0) {
    JsonObject sig = doc["sig"].to<JsonObject>();
    sig["bars"] = signal.bars;
    sig["rssi"] = signal.rssi;
    sig["rsrp"] = signal.rsrp;
    sig["rsrq"] = signal.rsrq;
    sig["rat"] = signal.rat;
  }
  noteClientSignal("dev:222", doc["sig"], (uint32_t)at);
  if (gClientMetadataDirty) {
    saveClientMetadataCache();
    gClientMetadataDirty = false;
  }
}

static void checkSignal(const Signal &signal, double at) {
  const ClientMetadata *meta = findClientMetadata("dev:222");
  CHECK(meta && meta->signalBars == signal.bars && meta->signalEpoch == at);
  CHECK(meta && meta->signalRssi == signal.rssi && meta->signalRsrp == signal.rsrp && meta->signalRsrq == signal.rsrq);
  CHECK(meta && strcmp(meta->signalRat, signal.rat) == 0);
}

static void testSignalBesideTheBackup() {
  const std::map<std::string, std::string> backup = recordsBackup();
  const double THEN = 1765400002.0;  // the time of the backup's word on the signal
  const double DAY = 86400.0;
  struct Report {
    double after;  // seconds after the backup's word
    bool weak;
  };
  const std::vector<Report> cases[] = {
    {},
    {{-1.0, false}},
    {{0.0, false}},
    {{DAY, false}},
    {{DAY, true}},
    {{-DAY, false}, {DAY, false}},
    {{-DAY, true}, {DAY, false}},
    {{DAY, false}, {-DAY, true}},  // the second one came late
  };
  for (const std::vector<Report> &reports : cases) {
    for (int restarted = 0; restarted < 2; ++restarted) {
      gScenario = "a client's signal beside the backup's, " + std::string(restarted ? "after a restart, " : "") +
                  "with reports of";
      resetWorld();
      putBackupOnServer(backup);
      findOrCreateClientMetadata("dev:222");  // a client that the server knows, and has saved
      saveClientMetadataCache();
      gClientMetadataDirty = false;
      Signal known = kNotWeak;
      double at = 0.0;
      for (const Report &report : reports) {
        gScenario += " " + std::to_string((long)report.after) + (report.weak ? " s (weak)" : " s");
        reportSignal(report.weak ? kWeakOnes[1] : kNotWeak, THEN + report.after);
        if (THEN + report.after > at) {
          at = THEN + report.after;
          known = report.weak ? kWeakOnes[1] : kNotWeak;
        }
      }
      if (restarted) restartServer();
      checkSignal(known, at);
      if (!reports.empty()) {
        reportSignal(kWeakOnes[2], at - 60.0);  // late, and of the time before
        checkSignal(known, at);
      }
      CHECK(performFtpRestoreDetailed().success);
      if (THEN > at) {
        at = THEN;
        known = kWeakOnes[0];
      }
      checkSignal(known, at);
      restartServer();
      checkSignal(known, at);
      reportSignal(kWeakOnes[2], at - 60.0);
      checkSignal(known, at);
    }
  }
  gScenario.clear();
}

// Whether the text went out that a client is silent (ClientMetadata.staleAlertSent, "sas" in the
// file), beside the backup's word on it. For a client that the server knows, its own mark stays
// whichever way the backup's says: it is the server's word on a silence that it watches itself,
// whose text it has sent or has not. For a client that only the backup knows, the backup's mark
// is all there is: the server that made the backup told of that silence, so the text does not go
// out again, and the one that the client reports again follows when it does.
static void testSilenceMarkBesideTheBackup() {
  for (int backupMarks = 0; backupMarks < 2; ++backupMarks) {
    std::map<std::string, std::string> backup = recordsBackup();
    if (backupMarks) {
      std::string &clients = backup["client_metadata.json"];
      size_t entries = 0;
      for (size_t at = clients.find("{\"c\":"); at != std::string::npos; at = clients.find("{\"c\":", at + 1)) {
        clients.insert(at + 1, "\"sas\":true,");
        ++entries;
      }
      CHECK(entries == 2);
    }
    for (int ownMark = 0; ownMark < 2; ++ownMark) {
      for (int restarted = 0; restarted < 2; ++restarted) {
        gScenario = std::string("a client's mark that it is silent beside the backup's: the backup ") +
                    (backupMarks ? "has" : "has not") + ", the server " + (ownMark ? "has" : "has not") +
                    (restarted ? ", and has restarted" : "");
        resetWorld();
        putBackupOnServer(backup);
        ClientMetadata *meta = findOrCreateClientMetadata("dev:222");  // a client that the server knows
        CHECK(meta != nullptr);
        if (meta == nullptr) return;
        meta->staleAlertSent = ownMark != 0;
        saveClientMetadataCache();
        gClientMetadataDirty = false;
        if (restarted) restartServer();
        CHECK(performFtpRestoreDetailed().success);
        for (int again = 0; again < 2; ++again) {
          if (again) restartServer();  // ... and what the restore saved says the same
          meta = findClientMetadata("dev:222");
          CHECK(meta && meta->staleAlertSent == (ownMark != 0));
          meta = findClientMetadata("dev:111");  // only the backup knows this one
          CHECK(meta && meta->staleAlertSent == (backupMarks != 0));
        }
      }
    }
  }
  gScenario.clear();
}

// A server that has gone on since its backup, and knows more than it of each of the four files that
// memory has a copy of.
static const char *const kHeldFiles[] = {"contacts_config.json", "sensor_registry.json", "client_metadata.json",
                                         "history_settings.json"};
static void setUpGoneOn(const std::map<std::string, std::string> &backup) {
  resetWorld();
  putBackupOnServer(backup);
  addSensor("dev:222", 1, "South", 81.5f, 1766359000.0, 1766359000.0).smsAlertTimestamps[0] = 1766358000.0;
  addSensor("dev:333", 1, "West", 5.0f, 1766359000.0, 1766000000.0);
  ClientMetadata *meta = findOrCreateClientMetadata("dev:222");
  meta->vinVoltage = 12.75f;
  meta->vinVoltageEpoch = 1766359000.0;
  meta->lastHeardEpoch = 1766359000.0;
  findOrCreateClientMetadata("dev:333")->vinVoltageEpoch = 1766359000.0;
  saveSensorRegistry();
  saveClientMetadataCache();
  gSensorRegistryDirty = gClientMetadataDirty = false;
  gHistorySettings.lastFtpSyncEpoch = 1766300000.0;
  gHistorySettings.lastPruneEpoch = 1766310000.0;
  gHistorySettings.totalRecordsPruned = 21;
  gLastDailyRollupDate = 20251220;
  CHECK(saveHistorySettings());
  JsonDocument contacts;
  deserializeJson(contacts, "{\"contacts\":[{\"id\":\"c2\",\"name\":\"B\"}],\"smsOptOut\":[\"+15550100002\"],"
                            "\"emailOptOut\":[\"b@example.com\"]}");
  CHECK(storeContactsConfig(contacts) == CONTACTS_WRITTEN);
  Serial.printed.clear();
}

// What memory alone has of the sensors and the clients stays there, whatever becomes of a restore,
// and each sensor is found where it stands.
static bool memoryStays() {
  for (uint8_t i = 0; i < gSensorRecordCount; ++i) {
    if (findSensorByHash(gSensorRecords[i].clientUid, gSensorRecords[i].sensorIndex) != &gSensorRecords[i]) {
      return false;
    }
  }
  const SensorRecord *rec = findSensorByHash("dev:222", 1);
  const ClientMetadata *meta = findClientMetadata("dev:222");
  return rec && rec->smsAlertTimestamps[0] == 1766358000.0 && meta && meta->lastHeardEpoch == 1766359000.0;
}

// One of these files on the flash, and what memory has of it: the text that it would save.
static std::string fileAndMemory(const std::string &remoteName) {
  const std::string path = localPathOf(remoteName.c_str());
  const std::string file = localFiles[path];
  std::string held;
  JsonDocument doc;
  if (remoteName == "contacts_config.json") {
    CHECK(readContactsConfig(doc) == TANKALARM_STORED_READ);
    serializeJson(doc, held);
  } else if (remoteName == "history_settings.json") {
    populateHistorySettingsJson(doc);
    serializeJson(doc, held);
  } else {
    if (remoteName == "sensor_registry.json") {
      saveSensorRegistry();
    } else {
      saveClientMetadataCache();
    }
    held = localFiles[path];
    localFiles[path] = file;
  }
  return file + "\n" + held;
}

// Whether the two are the same in what fileAndMemory() gives.
static bool fileHoldsMemory(const std::string &both) {
  const size_t half = both.size() / 2;
  return both[half] == '\n' && both.substr(0, half) == both.substr(half + 1);
}

// A restore that does not get the memory it asks for: each request for it is refused once, and
// once with all those that come after it. A file is taken whole then, with what this server knows
// beyond the backup, or not at all: the server's own file is as it was, what memory holds too, and
// the restore names the file as one that failed. Without the memory to put its own sensors by, the
// restore used to write the backup's over the file and report that it had worked, with the old
// ones left in memory for the next save.
//
// `fromFlash`: a server that has just started and found little memory. What it knows beyond the
// backup of the contacts and the history settings is in its files alone. Unread for want of memory,
// they passed for files that do not read, and the backup's went over them.
static void leaveOnFlash() {
  gContactsCache = String();
  gContactsCacheValid = false;
  gHistorySettings = HistorySettings{90, 24, true, 3, 0.0, 0.0, 0};
  gLastDailyRollupDate = 0;
  gStored[STORE_HISTORY_SETTINGS] = TANKALARM_STORED_UNREAD;
  gStoreNoMemory[STORE_HISTORY_SETTINGS] = true;
}

// What was forecast for a client's site is the weather of its place (TankAlarm_PanelWeather.h): through
// a restore it goes with the place. The time that the server last asked a client for its place is
// the later of the two.
static void testTakenUpWeather() {
  // The backup's place for every client, and the server's own ones: near it, at the edge of what is
  // the same place (PANEL_WEATHER_SAME_DEGREES), just past that in one direction, and far away. (All
  // are numbers that a float holds exactly: ArduinoJson reads 40.6 back a bit off.)
  static const float kLatitude = 40.5f, kLongitude = -89.75f;
  static const float kNone[2] = {0.0f, 0.0f};
  static const float kNear[2] = {40.625f, -89.6875f};
  static const float kEdge[2] = {40.75f, -89.5f};
  static const float kNorth[2] = {40.875f, -89.75f};
  static const float kEast[2] = {40.5f, -89.375f};
  static const float kFar[2] = {36.125f, -96.0f};
  static const char *const kOwn = "81750:.3.T";     // the server's own forecasts,
  static const char *const kSaved = "81700:1D.0";   // and the backup's
  static const double kEarly = 1764000000.0, kLate = 1766000000.0;  // the backup's times lie between
  static const struct {
    const char *uid;
    // The server's own entry: its place (nullptr for a client that the backup alone knows) and when
    // it heard of it, its forecasts, when it asked the client for its place, and when it asked for a
    // forecast, which lives in memory alone
    const float *place;
    double locatedAt;
    const char *weather;
    double askedAt;
    unsigned long triedMs;
    // The backup's entry: when it heard of the place, its forecasts (nullptr for none) and when it asked
    double savedLocatedAt;
    const char *savedWeather;
    double savedAskedAt;
    // After the restore: whether the place is the backup's, the forecasts, and the two times
    bool placeTaken;
    const char *weatherAfter;
    double askedAfter;
    unsigned long triedAfter;
  } kClients[] = {
      // A client that the backup alone knows: its entry as it was saved.
      {"dev:111", nullptr, 0.0, "", 0.0, 0, 1765000001.0, kSaved, 1765000101.0, true, kSaved, 1765000101.0, 0},
      // One whose place the server does not know yet: place and forecasts are the backup's, and the
      // next forecast is due at once.
      {"dev:222", kNone, 0.0, "", 0.0, 5000, 1765000002.0, kSaved, 1765000102.0, true, kSaved, 1765000102.0, 0},
      // The same place: the server's own forecasts for it are the later ones, and stay,
      {"dev:331", kNear, kLate, kOwn, kLate, 5000, 1765000003.0, kSaved, 1765000103.0, false, kOwn, kLate, 5000},
      // ... also where the backup heard of the place later,
      {"dev:332", kNear, kEarly, kOwn, 0.0, 5000, 1765000004.0, kSaved, 1765000104.0, true, kOwn, 1765000104.0, 5000},
      // ... but a server that has none for it takes the backup's.
      {"dev:333", kNear, kLate, "", kLate, 5000, 1765000005.0, kSaved, 1765000105.0, false, kSaved, kLate, 5000},
      {"dev:334", kNear, kEarly, "", kEarly, 5000, 1765000006.0, kSaved, 0.0, true, kSaved, kEarly, 5000},
      // Another place that the server heard of later: nothing of the backup's place is taken.
      {"dev:441", kFar, kLate, kOwn, 0.0, 5000, 1765000007.0, kSaved, 0.0, false, kOwn, 0.0, 5000},
      {"dev:442", kFar, kLate, "", 0.0, 5000, 1765000008.0, kSaved, 0.0, false, "", 0.0, 5000},
      // ... nor at the same time (a place is taken where it is the later one).
      {"dev:443", kFar, 1765000009.0, kOwn, 0.0, 5000, 1765000009.0, kSaved, 0.0, false, kOwn, 0.0, 5000},
      // Another place that the backup heard of later: the server's forecasts were for the old one, and
      // go, also where the backup has none for the new one. The new one's forecast is due at once.
      {"dev:551", kFar, kEarly, kOwn, 0.0, 5000, 1765000010.0, kSaved, 0.0, true, kSaved, 0.0, 0},
      {"dev:552", kFar, kEarly, kOwn, 0.0, 5000, 1765000011.0, nullptr, 0.0, true, "", 0.0, 0},
      {"dev:553", kFar, kEarly, "", 0.0, 5000, 1765000012.0, kSaved, 0.0, true, kSaved, 0.0, 0},
      // A quarter of a degree away is the same place still, and more, to the north or to the east, is not.
      {"dev:661", kEdge, kEarly, kOwn, 0.0, 5000, 1765000013.0, kSaved, 0.0, true, kOwn, 0.0, 5000},
      {"dev:662", kNorth, kEarly, kOwn, 0.0, 5000, 1765000014.0, kSaved, 0.0, true, kSaved, 0.0, 0},
      {"dev:663", kEast, kEarly, kOwn, 0.0, 5000, 1765000015.0, kSaved, 0.0, true, kSaved, 0.0, 0},
  };
  gScenario = "a client's forecasts through a restore";
  std::map<std::string, std::string> backup = recordsBackup();
  std::string saved = "[";
  for (const auto &client : kClients) {
    char entry[160];
    snprintf(entry, sizeof(entry),  // (kLatitude, kLongitude)
             "%s{\"c\":\"%s\",\"lat\":40.5,\"lon\":-89.75,\"le\":%.0f,\"go\":\"ILX\",\"gx\":30,\"gy\":40",
             saved.size() > 1 ? "," : "", client.uid, client.savedLocatedAt);
    saved += entry;
    if (client.savedWeather) {
      saved += std::string(",\"wx\":\"") + client.savedWeather + "\"";
    }
    if (client.savedAskedAt > 0.0) {
      snprintf(entry, sizeof(entry), ",\"la\":%.0f", client.savedAskedAt);
      saved += entry;
    }
    saved += "}";
  }
  backup["client_metadata.json"] = saved + "]";

  resetWorld();
  putBackupOnServer(backup);
  for (const auto &client : kClients) {
    if (!client.place) {
      continue;
    }
    ClientMetadata *meta = findOrCreateClientMetadata(client.uid);
    CHECK(meta != nullptr);
    if (!meta) {
      return;
    }
    meta->latitude = client.place[0];
    meta->longitude = client.place[1];
    meta->locationEpoch = client.locatedAt;
    strlcpy(meta->weather, client.weather, sizeof(meta->weather));
    meta->locationAskedEpoch = client.askedAt;
    meta->weatherTriedMs = client.triedMs;
  }
  gSensorRegistryDirty = gClientMetadataDirty = false;
  const FtpResult result = performFtpRestoreDetailed();
  CHECK(result.success && result.filesFailed == 0 && !gClientMetadataDirty);
  for (int restarted = 0; restarted < 2; ++restarted) {
    if (restarted) restartServer();
    CHECK(gClientMetadataCount == sizeof(kClients) / sizeof(kClients[0]));
    for (const auto &client : kClients) {
      gScenario = std::string("the forecasts of ") + client.uid + (restarted ? " after a restart" : " after a restore");
      const ClientMetadata *meta = findClientMetadata(client.uid);
      CHECK(meta != nullptr);
      if (!meta) {
        continue;
      }
      CHECK(meta->latitude == (client.placeTaken ? kLatitude : client.place[0]));
      CHECK(meta->longitude == (client.placeTaken ? kLongitude : client.place[1]));
      CHECK(meta->locationEpoch == (client.placeTaken ? client.savedLocatedAt : client.locatedAt));
      CHECK(strcmp(meta->weather, client.weatherAfter) == 0);
      CHECK(meta->locationAskedEpoch == client.askedAfter);
      // (When a forecast was last asked for is not saved.)
      CHECK(meta->weatherTriedMs == (restarted ? 0 : client.triedAfter));
    }
  }
  gScenario.clear();
}

static void testTakenUpShortOfMemory(bool fromFlash) {
  const std::map<std::string, std::string> backup = recordsBackup();
  const std::string onFlash = fromFlash ? "from flash: " : "";
  std::string before[4], after[4];
  setUpGoneOn(backup);
  for (int f = 0; f < 4; ++f) before[f] = fileAndMemory(kHeldFiles[f]);
  if (fromFlash) leaveOnFlash();
  gScenario = onFlash + "a restore with all the memory it asks for";
  CHECK(performFtpRestoreDetailed().filesFailed == 0);
  for (int f = 0; f < 4; ++f) {
    after[f] = fileAndMemory(kHeldFiles[f]);
    CHECK(after[f] != before[f] && fileHoldsMemory(after[f]));
  }
  CHECK(after[0].find("b@example.com") != std::string::npos && after[3].find("\"lastSync\":1766300000,") != std::string::npos);

  unsigned long refusedRuns = 0;
  unsigned notTaken[4] = {0, 0, 0, 0};
  for (int fromThereOn = 0; fromThereOn < 2; ++fromThereOn) {
    for (unsigned long request = 1;; ++request) {
      gScenario = onFlash + "a restore with the memory refused at request " + std::to_string(request) +
                  (fromThereOn ? " and from there on" : "");
      setUpGoneOn(backup);
      if (fromFlash) leaveOnFlash();
      memoryAsked = 0;
      memoryRefusedFrom = request;
      memoryRefusedTo = fromThereOn ? ULONG_MAX : request;
      const FtpResult result = performFtpRestoreDetailed();
      memoryRefusedFrom = 0;
      const bool refused = memoryAsked >= request;
      unsigned named = 0;
      for (int f = 0; f < 4; ++f) {
        const bool failed = printed(std::string("FTP restore: not taken: ") + kHeldFiles[f] + " (");
        CHECK(failedHas(result, kHeldFiles[f]) == failed);
        if (failed && fromFlash && kHeldFiles[f] == std::string("history_settings.json")) {
          loadHistorySettings();  // as each minute, until they read
        }
        CHECK(fileAndMemory(kHeldFiles[f]) == (failed ? before[f] : after[f]));
        named += failed ? 1 : 0;
        notTaken[f] += failed ? 1 : 0;
      }
      CHECK(memoryStays());
      CHECK(result.filesFailed >= named && result.filesProcessed + result.filesFailed == kBackupFileCount);
      CHECK(refused || result.filesFailed == 0);
      if (!refused) {
        break;  // more requests than a restore makes: all of them have been refused by now
      }
      ++refusedRuns;
    }
  }
  CHECK(refusedRuns >= 60);
  for (int f = 0; f < 4; ++f) CHECK(notTaken[f] >= 10);

  // The history settings were tried again less than a minute ago, and are not tried now.
  if (fromFlash) {
    gScenario = onFlash + "the history settings tried again just before";
    setUpGoneOn(backup);
    leaveOnFlash();
    gStoreRetried[STORE_HISTORY_SETTINGS] = true;
    gStoreRetryMillis[STORE_HISTORY_SETTINGS] = millis();
    const FtpResult result = performFtpRestoreDetailed();
    CHECK(result.filesFailed == 1 && failedHas(result, "history_settings.json"));
    CHECK(printed("not taken: history_settings.json (no memory to read this server's own history settings)"));
    loadHistorySettings();
    CHECK(fileAndMemory("history_settings.json") == before[3]);
  }
  gScenario.clear();
}

// A restore that cannot write one of the files: that one is not taken, and the others are.
static void testTakenUpUnwritten() {
  const std::map<std::string, std::string> backup = recordsBackup();
  const char *const kWhy[] = {"it could not be written", "it could not be saved with this server's own sensors",
                              "it could not be saved with this server's own client data",
                              "it could not be written"};
  std::string before[4], after[4];
  setUpGoneOn(backup);
  for (int f = 0; f < 4; ++f) before[f] = fileAndMemory(kHeldFiles[f]);
  CHECK(performFtpRestoreDetailed().filesFailed == 0);
  for (int f = 0; f < 4; ++f) after[f] = fileAndMemory(kHeldFiles[f]);
  for (int failing = 0; failing < 4; ++failing) {
    gScenario = std::string("a restore that cannot write ") + kHeldFiles[failing];
    setUpGoneOn(backup);
    gHistorySettingsLastHash = 1;  // (of the text that was saved last)
    localWriteFailsAt = localPathOf(kHeldFiles[failing]);
    const FtpResult result = performFtpRestoreDetailed();
    localWriteFailsAt.clear();
    CHECK(result.filesFailed == 1 && failedHas(result, kHeldFiles[failing]));
    CHECK(printed(std::string("FTP restore: not taken: ") + kHeldFiles[failing] + " (" + kWhy[failing] + ")"));
    // This server's own is to be saved again: the file can hold either text after such a write.
    CHECK(gSensorRegistryDirty == (failing == 1) && gClientMetadataDirty == (failing == 2));
    CHECK(gHistorySettingsLastHash == 0);
    for (int f = 0; f < 4; ++f) CHECK(fileAndMemory(kHeldFiles[f]) == (f == failing ? before[f] : after[f]));
    CHECK(memoryStays());
  }

  // Nothing was known here before a restore that fails: nothing is after it.
  gScenario = "a restore that cannot write, on a new board";
  resetWorld();
  putBackupOnServer(backup);
  gStored[STORE_REGISTRY] = gStored[STORE_METADATA] = TANKALARM_STORED_NONE;
  localWriteFails = true;
  CHECK(performFtpRestoreDetailed().filesFailed == kBackupFileCount);
  CHECK(gSensorRecordCount == 0 && gClientMetadataCount == 0 && !findSensorByHash("dev:111", 1));
  gScenario.clear();
}

// The server's own file of sensors or of clients was not read at the start, or is damaged: the
// restore keeps it under another name, as the first save would, and starts the new one with what the
// backup and memory know. And lists in which nobody is.
static void testTakenUpBesideAnUnreadFile() {
  const std::map<std::string, std::string> backup = recordsBackup();
  for (TankAlarmStored own : {TANKALARM_STORED_UNREAD, TANKALARM_STORED_DAMAGED}) {
    gScenario = own == TANKALARM_STORED_UNREAD ? "own sensors and clients unread" : "own sensors and clients damaged";
    const std::string aside = own == TANKALARM_STORED_UNREAD ? ".unread" : ".bad";
    setUpGoneOn(backup);
    localFiles[SENSOR_REGISTRY_PATH] = localFiles[CLIENT_METADATA_CACHE_PATH] = "what is there";
    gStored[STORE_REGISTRY] = gStored[STORE_METADATA] = own;
    CHECK(performFtpRestoreDetailed().filesFailed == 0);
    CHECK(localFiles[SENSOR_REGISTRY_PATH + aside] == "what is there");
    CHECK(localFiles[CLIENT_METADATA_CACHE_PATH + aside] == "what is there");
    CHECK(gStored[STORE_REGISTRY] == TANKALARM_STORED_READ && gStored[STORE_METADATA] == TANKALARM_STORED_READ);
    CHECK(memoryStays());
    restartServer();
    CHECK(gSensorRecordCount == 4 && gClientMetadataCount == 3);
    const SensorRecord *rec = findSensorByHash("dev:222", 1);
    CHECK(rec && rec->currentValue == 81.5f && findSensorByHash("dev:333", 1) && findSensorByHash("dev:111", 2));
  }

  std::map<std::string, std::string> nobody = backup;
  nobody["sensor_registry.json"] = nobody["client_metadata.json"] = "[]";
  for (TankAlarmStored own : {TANKALARM_STORED_NONE, TANKALARM_STORED_READ}) {
    gScenario = "a backup without a sensor or a client";
    resetWorld();
    putBackupOnServer(nobody);
    gStored[STORE_REGISTRY] = gStored[STORE_METADATA] = own;
    if (own == TANKALARM_STORED_READ) {
      localFiles[SENSOR_REGISTRY_PATH] = localFiles[CLIENT_METADATA_CACHE_PATH] = "whoever was removed since";
    }
    CHECK(performFtpRestoreDetailed().filesFailed == 0);
    CHECK(localFiles[SENSOR_REGISTRY_PATH] == (own == TANKALARM_STORED_READ ? "[]" : ""));
    CHECK(localFiles[CLIENT_METADATA_CACHE_PATH] == (own == TANKALARM_STORED_READ ? "[]" : ""));
    if (own == TANKALARM_STORED_READ) {
      // Files that can have somebody are written, and that can fail.
      for (const char *name : {"sensor_registry.json", "client_metadata.json"}) {
        localWriteFailsAt = localPathOf(name);
        const FtpResult result = performFtpRestoreDetailed();
        CHECK(result.filesFailed == 1 && failedHas(result, name));
      }
    }
    // Where somebody is known here, they stay.
    setUpGoneOn(nobody);
    CHECK(performFtpRestoreDetailed().filesFailed == 0);
    CHECK(gSensorRecordCount == 2 && gClientMetadataCount == 2 && memoryStays());
  }

  // The server's own files were not read at the start, and nobody has reported since. Left where
  // they are, they could be read at a later start, and bring back whom the restore did not name.
  for (TankAlarmStored own : {TANKALARM_STORED_UNREAD, TANKALARM_STORED_DAMAGED}) {
    const std::string aside = own == TANKALARM_STORED_UNREAD ? ".unread" : ".bad";
    for (const std::string &failing : {std::string(), std::string(SENSOR_REGISTRY_PATH), std::string(CLIENT_METADATA_CACHE_PATH)}) {
      gScenario = "a backup without a sensor or a client, own ones unread";
      resetWorld();
      putBackupOnServer(nobody);
      localFiles[SENSOR_REGISTRY_PATH] = backup.at("sensor_registry.json");
      localFiles[CLIENT_METADATA_CACHE_PATH] = backup.at("client_metadata.json");
      gStored[STORE_REGISTRY] = gStored[STORE_METADATA] = own;
      localMoveFailsAt = failing;
      const FtpResult result = performFtpRestoreDetailed();
      const bool sensors = failing != SENSOR_REGISTRY_PATH, clients = failing != CLIENT_METADATA_CACHE_PATH;
      CHECK(result.filesFailed == (failing.empty() ? 0 : 1));
      CHECK(failedHas(result, "sensor_registry.json") == !sensors);
      CHECK(failedHas(result, "client_metadata.json") == !clients);
      CHECK(localFiles.count(SENSOR_REGISTRY_PATH + aside) == (sensors ? 1u : 0u));
      CHECK(localFiles.count(CLIENT_METADATA_CACHE_PATH + aside) == (clients ? 1u : 0u));
      CHECK(gSensorRecordCount == 0 && gClientMetadataCount == 0);
      restartServer();
      CHECK(gSensorRecordCount == (sensors ? 0 : 3) && gClientMetadataCount == (clients ? 0 : 2));
    }
  }
  gScenario.clear();
}

// ============================================================================
// The registry and the client data once their last record is removed
// ============================================================================
// The files say so then. Left as they were, they brought the removed sensor and client back at the
// next start.
static void testEmptied() {
  gScenario = "the last sensor and the last client removed";
  resetWorld();
  addSensor("dev:111", 1, "North", 50.5f, 1766359000.0, 1766000000.0);
  CHECK(findOrCreateClientMetadata("dev:111") != nullptr);
  saveSensorRegistry();
  saveClientMetadataCache();
  CHECK(localFiles[SENSOR_REGISTRY_PATH].find("dev:111") != std::string::npos);
  CHECK(localFiles[CLIENT_METADATA_CACHE_PATH].find("dev:111") != std::string::npos);
  gSensorRecordCount = 0;
  initSensorHashTable();
  gClientMetadataCount = 0;
  saveSensorRegistry();
  saveClientMetadataCache();
  CHECK(localFiles[SENSOR_REGISTRY_PATH] == "[]" && localFiles[CLIENT_METADATA_CACHE_PATH] == "[]");
  // The next start: nothing is known, and nothing is wrong with the files.
  gStored[STORE_REGISTRY] = gStored[STORE_METADATA] = TANKALARM_STORED_NONE;
  loadSensorRegistry();
  loadClientMetadataCache();
  CHECK(gSensorRecordCount == 0 && gClientMetadataCount == 0);
  CHECK(gStored[STORE_REGISTRY] == TANKALARM_STORED_READ && gStored[STORE_METADATA] == TANKALARM_STORED_READ);

  // Nothing in memory for any other reason: there was no file yet, or it could not be read, or it
  // was damaged. What is there stays as it is.
  const TankAlarmStored others[] = {TANKALARM_STORED_NONE, TANKALARM_STORED_UNREAD, TANKALARM_STORED_DAMAGED};
  for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); ++i) {
    resetWorld();
    gStored[STORE_REGISTRY] = gStored[STORE_METADATA] = others[i];
    if (others[i] != TANKALARM_STORED_NONE) {
      localFiles[SENSOR_REGISTRY_PATH] = localFiles[CLIENT_METADATA_CACHE_PATH] = "what is there";
    }
    const std::map<std::string, std::string> before = localFiles;
    saveSensorRegistry();
    saveClientMetadataCache();
    CHECK(localFiles == before && localWrites.empty());
  }
  gScenario.clear();
}

// ============================================================================
// The archives: a finished month, and a client that is removed
// ============================================================================
static SensorHourlyHistory &addHistory(const char *uid, uint8_t sensorIndex, const char *site, float height) {
  SensorHourlyHistory &hist = gSensorHistory[gSensorHistoryCount++];
  memset(&hist, 0, sizeof(hist));
  strlcpy(hist.clientUid, uid, sizeof(hist.clientUid));
  strlcpy(hist.siteName, site, sizeof(hist.siteName));
  hist.sensorIndex = sensorIndex;
  hist.heightInches = height;
  return hist;
}

static void addReading(SensorHourlyHistory &hist, double at, float level, float voltage) {
  hist.snapshots[hist.writeIndex] = TelemetrySnapshot{at, level, voltage};
  hist.writeIndex = (uint16_t)((hist.writeIndex + 1) % MAX_HOURLY_HISTORY_PER_SENSOR);
  if (hist.snapshotCount < MAX_HOURLY_HISTORY_PER_SENSOR) {
    hist.snapshotCount++;
  }
}

static void addAlarm(double at, const char *uid, bool isHigh, double clearedAt) {
  AlarmLogEntry &entry = alarmLog[alarmLogWriteIndex];
  memset(&entry, 0, sizeof(entry));
  entry.timestamp = at;
  strlcpy(entry.siteName, "North", sizeof(entry.siteName));
  strlcpy(entry.clientUid, uid, sizeof(entry.clientUid));
  entry.sensorIndex = 1;
  entry.isHigh = isHigh;
  entry.cleared = clearedAt > 0.0;
  entry.clearedTimestamp = clearedAt;
  alarmLogWriteIndex = (uint8_t)((alarmLogWriteIndex + 1) % MAX_ALARM_LOG_ENTRIES);
  alarmLogCount++;
}

static void testMonthArchive() {
  const double kSeptember = 1788220800.0, kOctober = 1790812800.0;  // 2026, their first midnights
  const std::string kMonth = "/tankalarm/server/history/202609_history.json";
  // A server on the 1st of October, at 3:00 UTC, some seconds into the hour.
  auto october = [&](bool useFtps, bool lastDayWaits) {
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    hostEpoch = kOctober + 3 * 3600.0 + 12.4;
    gHistorySettings.lastFtpSyncEpoch = kSeptember + 3 * 3600.0;  // August is stored
    // One sensor reports every hour, so memory holds the month's last days of it, and the first
    // hours of October. The other reports once a day. The last day of both has its summary, or
    // waits for it. A third sensor has reported in October alone, and of a fourth only the daily
    // summaries know.
    SensorHourlyHistory &hourly = addHistory("dev:111", 1, "North", 120.0f);
    for (int hour = 0; hour < 30 * 24 + 3; ++hour) {
      addReading(hourly, kSeptember + hour * 3600.0 + 60.0, 1.0f + (float)(hour / 24), 12.5f);
    }
    SensorHourlyHistory &daily = addHistory("dev:222", 2, "South", 0.0f);
    for (int day = 0; day < 30; ++day) {
      addReading(daily, kSeptember + day * 86400.0 + 7200.0, 50.0f + (float)day, 0.0f);
    }
    addReading(addHistory("dev:333", 1, "West", 60.0f), kOctober + 60.0, 7.0f, 0.0f);
    warmMonthText = "[";
    char row[160];
    for (int day = 1; day <= (lastDayWaits ? 29 : 30); ++day) {
      snprintf(row, sizeof(row), "{\"d\":202609%02d,\"c\":\"dev:111\",\"k\":1,\"mn\":%d,\"mx\":%d,\"av\":%d,\"vt\":12.5,\"n\":24},",
               day, day, day, day);
      warmMonthText += row;
      snprintf(row, sizeof(row), "{\"d\":202609%02d,\"c\":\"dev:222\",\"k\":2,\"mn\":%d,\"mx\":%d,\"av\":%d,\"n\":1},", day,
               49 + day, 49 + day, 49 + day);
      warmMonthText += row;
    }
    warmMonthText += "{\"d\":20260905,\"c\":\"dev:444\",\"k\":1,\"mn\":3,\"mx\":5,\"av\":4,\"n\":6}]";
    addAlarm(kSeptember - 60.0, "dev:111", true, 0.0);
    addAlarm(kSeptember + 4 * 86400.0, "dev:111", true, kSeptember + 5 * 86400.0);
    addAlarm(kOctober, "dev:111", false, 0.0);
  };

  for (int how = 0; how < 4; ++how) {
    const bool useFtps = (how & 1) != 0;
    const bool lastDayWaits = (how & 2) != 0;
    gScenario = useFtps ? "a month's archive over FTPS" : "a month's archive over plain FTP";
    october(useFtps, lastDayWaits);
    CHECK(archiveMonthToFtp(2026, 9));
    CHECK(server.files.count(kMonth) == 1);
    const std::string text = server.files[kMonth];
    JsonDocument month;
    CHECK(!deserializeJson(month, text));
    CHECK(month["year"] == 2026 && month["month"] == 9 && month["sensors"] == 3);
    JsonArrayConst sensors = month["sensorSummaries"];
    CHECK(sensors.size() == 3);
    // Every reading of the month: more than its last days, and those of the last one too.
    CHECK(strcmp(sensors[0]["clientUid"] | "", "dev:111") == 0 && sensors[0]["readings"] == 720);
    CHECK(sensors[0]["minLevel"] == 1.0f && sensors[0]["maxLevel"] == 30.0f && sensors[0]["avgLevel"] == 15.5f);
    CHECK(sensors[0]["avgVoltage"] == 12.5f && strcmp(sensors[0]["dataSource"] | "", "warm") == 0);
    CHECK(strcmp(sensors[0]["site"] | "", "North") == 0 && sensors[0]["heightInches"] == 120.0f);
    CHECK(strcmp(sensors[1]["clientUid"] | "", "dev:222") == 0 && sensors[1]["readings"] == 30);
    CHECK(sensors[1]["minLevel"] == 50.0f && sensors[1]["maxLevel"] == 79.0f && sensors[1]["avgLevel"] == 64.5f);
    CHECK(sensors[1]["avgVoltage"] == 0.0f && strcmp(sensors[1]["dataSource"] | "", "warm") == 0);
    CHECK(strcmp(sensors[1]["site"] | "", "South") == 0 && sensors[1]["heightInches"] == 0.0f);
    CHECK(strcmp(sensors[2]["clientUid"] | "", "dev:444") == 0 && sensors[2]["readings"] == 6);
    CHECK(sensors[2]["site"].isNull() && strcmp(sensors[2]["dataSource"] | "", "warm") == 0);
    // The month's alarms, to the second: a float holds a midnight, and ArduinoJson then writes 7
    // digits of it.
    CHECK(month["alarms"].size() == 1 && text.find("\"timestamp\":1788566400,") != std::string::npos);
    CHECK(text.find("\"clearedAt\":1788652800") != std::string::npos);
    CHECK(text.find("\"generated\":1790823612,") != std::string::npos);

    // It is done once: the time of the archive is kept, also over a restart.
    CHECK(gHistorySettings.lastFtpSyncEpoch == 1790823612.0);
    CHECK(localFiles["/history_settings.json"].find("\"lastSync\":1790823612,") != std::string::npos);
    server.log.clear();
    hostEpoch += 86400.0;
    CHECK(archiveMonthToFtp(2026, 9) && server.log.empty());
    // The next month is another archive.
    hostEpoch = kOctober + 31 * 86400.0 + 3 * 3600.0;
    warmMonthText.clear();
    CHECK(archiveMonthToFtp(2026, 10));
    CHECK(server.files.count("/tankalarm/server/history/202610_history.json") == 1);
    checkNoJobLeft();

    // Without a daily summary it is made of what memory holds.
    october(useFtps, lastDayWaits);
    warmMonthText.clear();
    CHECK(archiveMonthToFtp(2026, 9));
    month.clear();
    CHECK(!deserializeJson(month, server.files[kMonth]) && month["sensors"] == 2);
    CHECK(month["sensorSummaries"][0]["readings"] == MAX_HOURLY_HISTORY_PER_SENSOR - 3);
    CHECK(month["sensorSummaries"][0]["dataSource"].isNull());

    // Every sensor in memory is newer than the month, and those that the month had were replaced,
    // once or day after day: all of them are in the archive. 255 sensors have a place in its table,
    // and where one finds none the archive waits as for daily summaries that do not read to their
    // end (below).
    for (const int replaced : {20, 60, 235, 236}) {
      static_assert(MAX_HISTORY_SENSORS == 20, "the numbers above");
      october(useFtps, lastDayWaits);
      memset(gSensorHistory, 0, sizeof(gSensorHistory));
      gSensorHistoryCount = 0;
      for (int sensor = 0; sensor < MAX_HISTORY_SENSORS; ++sensor) {
        const std::string uid = "dev:new" + std::to_string(100 + sensor);
        addReading(addHistory(uid.c_str(), 1, "New", 0.0f), kOctober + 60.0, 7.0f, 0.0f);
      }
      warmMonthText = "[";
      for (int sensor = 0; sensor < replaced; ++sensor) {
        warmMonthText += std::string(sensor ? "," : "") + "{\"d\":" + std::to_string(20260905 + sensor / 20) +
                         ",\"c\":\"dev:old" + std::to_string(100 + sensor) +
                         "\",\"k\":1,\"mn\":3,\"mx\":5,\"av\":4,\"n\":6}";
      }
      warmMonthText += "]";
      const int stored = std::min(replaced, 255 - MAX_HISTORY_SENSORS);
      if (stored < replaced) {
        CHECK(!archiveMonthToFtp(2026, 9) && server.log.empty());
        CHECK(printed("Month archive 202609: daily summaries unreadable (too_big), tried again tomorrow"));
        hostEpoch += 7 * 86400.0;
      }
      CHECK(archiveMonthToFtp(2026, 9));
      CHECK(printed("daily summaries unreadable (too_big), stored without the rest of them") == (stored < replaced));
      month.clear();
      CHECK(!deserializeJson(month, server.files[kMonth]) && month["sensors"] == stored);
      CHECK((int)month["sensorSummaries"].size() == stored);
      for (int sensor = 0; sensor < stored; ++sensor) {
        const JsonObjectConst old = month["sensorSummaries"][sensor];
        CHECK(("dev:old" + std::to_string(100 + sensor)) == (old["clientUid"] | ""));
        CHECK(old["readings"] == 6 && old["avgLevel"] == 4.0f && old["site"].isNull());
      }
    }

    // No memory for the table: nothing is stored, and the next day it is tried again.
    october(useFtps, lastDayWaits);
    sketchHasMemory = false;
    CHECK(!archiveMonthToFtp(2026, 9) && server.log.empty());
    CHECK(printed("Month archive 202609: daily summaries unreadable (no_memory), tried again tomorrow"));
    sketchHasMemory = true;
    hostEpoch += 86400.0;
    CHECK(archiveMonthToFtp(2026, 9));
    month.clear();
    CHECK(!deserializeJson(month, server.files[kMonth]) && month["sensors"] == 3);

    // Daily summaries that do not read to their end: the archive waits for them, for a week.
    october(useFtps, lastDayWaits);
    warmMonthStatus = WARM_IO_ERROR;
    warmMonthRowsRead = 20;  // ten days of both sensors
    for (int day = 1; day <= 7; ++day) {
      CHECK(!archiveMonthToFtp(2026, 9) && server.log.empty());
      CHECK(printed("Month archive 202609: daily summaries unreadable (io_error), tried again tomorrow"));
      CHECK(gHistorySettings.lastFtpSyncEpoch == kSeptember + 3 * 3600.0);
      hostEpoch += 86400.0;
    }
    // They are read again: the whole month.
    warmMonthStatus = WARM_OK;
    CHECK(archiveMonthToFtp(2026, 9));
    month.clear();
    CHECK(!deserializeJson(month, server.files[kMonth]) && month["sensors"] == 3);
    CHECK(month["sensorSummaries"][0]["readings"] == 720 && month["sensorSummaries"][1]["readings"] == 30);
    // They are not: the days that were read, and those that memory holds.
    october(useFtps, lastDayWaits);
    warmMonthStatus = WARM_CORRUPT;
    warmMonthRowsRead = 20;
    hostEpoch += 7 * 86400.0;
    CHECK(archiveMonthToFtp(2026, 9));
    CHECK(printed("Month archive 202609: daily summaries unreadable (corrupt), stored without the rest of them"));
    month.clear();
    CHECK(!deserializeJson(month, server.files[kMonth]) && month["sensors"] == 2);
    CHECK(month["sensorSummaries"][0]["readings"] == 240 + MAX_HOURLY_HISTORY_PER_SENSOR - 3);
    CHECK(month["sensorSummaries"][0]["minLevel"] == 1.0f && month["sensorSummaries"][0]["maxLevel"] == 30.0f);
    CHECK(month["sensorSummaries"][1]["readings"] == 30);

    // An archive that does not arrive is tried again the next day.
    for (int fault = 0; fault < 2; ++fault) {
      october(useFtps, lastDayWaits);
      if (fault == 0) {
        server.reachable = false;
      } else {
        server.refusesStor.insert(kMonth);
        server.refusesStor.insert(kMonth + FTP_UPLOAD_PART_SUFFIX);
      }
      CHECK(!archiveMonthToFtp(2026, 9) && server.files.count(kMonth) == 0);
      CHECK(gHistorySettings.lastFtpSyncEpoch == kSeptember + 3 * 3600.0);
      server.reachable = true;
      server.refusesStor.clear();
      hostEpoch += 86400.0;
      CHECK(archiveMonthToFtp(2026, 9) && server.files.count(kMonth) == 1);
    }

    // Nothing to store, and a server that does not know what it has stored: no FTP session.
    october(useFtps, lastDayWaits);
    gSensorHistoryCount = 0;
    warmMonthText.clear();
    CHECK(!archiveMonthToFtp(2026, 9) && server.log.empty());
    october(useFtps, lastDayWaits);
    gStored[STORE_HISTORY_SETTINGS] = TANKALARM_STORED_UNREAD;
    CHECK(!archiveMonthToFtp(2026, 9) && server.log.empty());
  }
  gScenario.clear();
}

static void testClientArchive() {
  const std::string kArchive = kBase + "/archived_clients/North_Lease_202510-202512_dev_111.json";
  // A client with two sensors that was first heard in October 2025, and a second client.
  auto setUp = [&](bool useFtps) {
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    addSensor("dev:111", 1, "North Lease", 50.5f, 1766359000.0, 1760000000.0);
    addSensor("dev:111", 2, "North Lease", 12.0f, 1766350000.0, 1761000000.0);
    addSensor("dev:222", 1, "South", 81.5f, 1766359000.0, 1750000000.0);
    SensorHourlyHistory &hist = addHistory("dev:111", 1, "North Lease", 120.0f);
    addReading(hist, 1766188800.0, 49.0f, 12.5f);  // 2025-12-20 00:00
    addReading(hist, 1766359000.0, 50.5f, 12.4f);
    addReading(addHistory("dev:222", 1, "South", 0.0f), 1766359000.0, 81.5f, 0.0f);
  };
  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    gScenario = useFtps ? "a client's archive over FTPS" : "a client's archive over plain FTP";
    setUp(useFtps);
    CHECK(archiveClientToFtp("dev:111"));
    CHECK(server.files.count(kArchive) == 1);
    const std::string text = server.files[kArchive];
    JsonDocument archive;
    CHECK(!deserializeJson(archive, text));
    CHECK(archive["sensors"].size() == 2 && archive["history"].size() == 1);
    CHECK(archive["history"][0]["readings"].size() == 2);
    CHECK(text.find("[1766188800,49,12.5]") != std::string::npos);
    CHECK(text.find("dev:222") == std::string::npos);
    CHECK(listedArchives == std::vector<std::string>(1, "dev:111 North Lease (Oct 2025 - Dec 2025) " + kArchive + " 2"));
    CHECK(printed("Archived client dev:111 to FTP") && !printed(" failed: "));
    checkNoJobLeft();

    // None is due: without FTP, of a client that nothing is known of, and of one that was heard for
    // less than 30 days. The removal has nothing to tell then.
    for (int why = 0; why < 3; ++why) {
      setUp(useFtps);
      if (why == 0) {
        gConfig.ftpEnabled = false;
      } else if (why == 2) {
        gSensorRecords[0].firstSeenEpoch = gSensorRecords[1].firstSeenEpoch = 1766359000.0 - 29 * 86400.0;
      }
      CHECK(archiveClientToFtp(why == 1 ? "dev:999" : "dev:111"));
      CHECK(server.log.empty() && listedArchives.empty() && !printed(" failed: "));
    }

    // One is due and is not made: no FTP server, one that refuses the file, or no place in the list
    // that the History page opens it from.
    for (int why = 0; why < 3; ++why) {
      setUp(useFtps);
      if (why == 0) {
        server.reachable = false;
      } else if (why == 1) {
        server.refusesStor.insert(kArchive);
        server.refusesStor.insert(kArchive + FTP_UPLOAD_PART_SUFFIX);
      } else {
        archiveListFails = true;
      }
      CHECK(!archiveClientToFtp("dev:111"));
      CHECK(server.files.count(kArchive) == (why == 2 ? 1u : 0u) && listedArchives.empty());
      CHECK(printed("Archive of client dev:111 failed: ") == (why != 2));  // the list tells its own failure
      checkNoJobLeft();
    }
  }
  gScenario.clear();
}

// ============================================================================
// The backup
// ============================================================================
static void checkBackupOnServer(const char *mark, bool withClients) {
  for (size_t i = 0; i < kBackupFileCount; ++i) {
    const std::string path = kBase + "/" + kBackupFiles[i].remoteName;
    CHECK(server.files.count(path) == 1 && server.files[path] == fileText(mark, kBackupFiles[i].remoteName));
  }
  if (withClients) {
    CHECK(server.files[kBase + "/clients_manifest.txt"] == "dev:111\tNorth\ndev:222\tSouth\n");
    CHECK(server.files[kBase + "/clients/dev_111.json"] == "{\"site\":\"North\"}");
    CHECK(server.files[kBase + "/clients/dev_222.json"] == "{\"site\":\"South\"}");
  }
}

static bool endsWith(const std::string &text, const std::string &end) {
  return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
}

// The files that an upload left under its two other names: ".part" and ".prev".
static unsigned partFilesOnServer() {
  unsigned parts = 0;
  for (std::map<std::string, std::string>::const_iterator it = server.files.begin(); it != server.files.end(); ++it) {
    parts += (endsWith(it->first, ".part") || endsWith(it->first, ".prev")) ? 1 : 0;
  }
  return parts;
}

// Was a file asked to be deleted under its own name? (Only what an upload left is ever deleted.)
static bool anyDeleOfAName() {
  for (size_t i = 0; i < server.log.size(); ++i) {
    const std::string &entry = server.log[i];
    if (entry.compare(0, 5, "DELE ") == 0 && entry.find(".part -> ") == std::string::npos &&
        entry.find(".prev -> ") == std::string::npos) {
      return true;
    }
  }
  return false;
}

// Did any upload go straight onto a file's name?
static bool anyStorOntoAName() {
  for (size_t i = 0; i < server.log.size(); ++i) {
    const std::string &entry = server.log[i];
    if (entry.compare(0, 5, "STOR ") == 0 && entry.find(".part -> ") == std::string::npos) {
      return true;
    }
  }
  return false;
}

static void testBackup() {
  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    gScenario = useFtps ? "backup over FTPS" : "backup over plain FTP";

    // A server that was never used: no folder of the path is there. Every level is made, and
    // every file, the list of clients and each client's configuration arrive under their names.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putLocalFiles("new");
    addSnapshot("dev:111", "North", "{\"site\":\"North\"}");
    addSnapshot("dev:222", "South", "{\"site\":\"South\"}");
    FtpResult result = performFtpBackupDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount + 3 && result.filesFailed == 0);
    CHECK(result.errorMessage[0] == '\0' && result.failedFiles[0] == '\0');
    CHECK(server.dirs.count("/tankalarm") && server.dirs.count("/tankalarm/server") && server.dirs.count(kBase) &&
          server.dirs.count(kBase + "/clients"));
    checkBackupOnServer("new", true);
    CHECK(server.files.size() == kBackupFileCount + 3 && partFilesOnServer() == 0);
    CHECK(!anyStorOntoAName());
    CHECK(gWebServer.ends == 1 && gWebServer.begins == 1 && hostTicker.attaches == 1);
    checkNoJobLeft();
    CHECK(!hostDog.bitten);  // also through the 65 s that an FTPS backup waits between files
    CHECK(!server.longLine);

    // The next backup, onto the files of the one before, on a server that does not rename onto a
    // file that is there: each old file is renamed aside for the new one, and removed after. No
    // file is deleted under its own name.
    putLocalFiles("newer");
    server.renamesOntoFile = false;
    server.log.clear();
    result = performFtpBackupDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount + 3 && result.filesFailed == 0);
    checkBackupOnServer("newer", true);
    CHECK(server.files.size() == kBackupFileCount + 3 && partFilesOnServer() == 0);
    CHECK(!anyStorOntoAName() && !anyDeleOfAName());
    CHECK(logged("DELE ") == kBackupFileCount + 3);  // each old file, under its side name
    checkNoJobLeft();

    // A server that takes no file over one that is there, by STOR or by rename (ProFTPD with
    // "AllowOverwrite off"), with what earlier backups left on it when their connection was lost:
    // a part of one file, an older copy of another under its side name, and both of a third. The
    // backup replaces every file all the same. (The part used to be in the way of that file's
    // upload, backup after backup.)
    putLocalFiles("newest");
    server.storsOntoFile = false;
    server.files[kBase + "/server_config.json.part"] = "{\"from\":\"a backup that was cu";
    server.files[kBase + "/contacts_config.json.prev"] = fileText("oldest", "contacts_config.json");
    server.files[kBase + "/clients/dev_222.json.part"] = "{\"site\":";
    server.files[kBase + "/clients/dev_222.json.prev"] = "{\"site\":\"South, long ago\"}";
    server.log.clear();
    result = performFtpBackupDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount + 3 && result.filesFailed == 0);
    CHECK(result.errorMessage[0] == '\0' && result.failedFiles[0] == '\0');
    checkBackupOnServer("newest", true);
    CHECK(server.files.size() == kBackupFileCount + 3 && partFilesOnServer() == 0);
    CHECK(!anyStorOntoAName() && !anyDeleOfAName());
    // The two parts and the two older copies, and each old file under its side name.
    CHECK(logged("DELE ") == kBackupFileCount + 3 + 4);
    CHECK(logged("STOR ") == kBackupFileCount + 3 + 2);  // two were refused first
    checkNoJobLeft();
    CHECK(!hostDog.bitten && !server.longLine);

    // The connection is lost while the second file is on its way. The first file is the new one.
    // The second keeps the file of the backup before under its name (it used to be left empty or
    // short), and so does every file after it. Nothing after the loss waits for a reply.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(std::map<std::string, std::string>());
    for (size_t i = 0; i < kBackupFileCount; ++i) {
      server.files[kBase + "/" + kBackupFiles[i].remoteName] = fileText("old", kBackupFiles[i].remoteName);
    }
    putLocalFiles("new");
    addSnapshot("dev:111", "North", "{\"site\":\"North\"}");
    // The login's four replies, the base folder's three levels, the first file's six, then PASV,
    // STOR's 150 and the end of the second file's transfer.
    server.faultAtStep = 4 + 3 + 6 + 3;
    server.fault = DROP_AFTER;
    server.cutTransfer = 2;
    server.cutKeeps = 5;
    const unsigned long started = hostNowMs;
    result = performFtpBackupDetailed();
    CHECK(result.success && result.filesProcessed == 1 && result.filesFailed == 1);
    CHECK(failedHas(result, "contacts_config.json"));
    CHECK(strcmp(result.errorMessage, useFtps ? "FTPS control channel dropped; aborted remaining uploads"
                                              : "FTP control connection lost; aborted remaining uploads") == 0);
    CHECK(server.files[kBase + "/server_config.json"] == fileText("new", "server_config.json"));
    CHECK(server.files[kBase + "/contacts_config.json"] == fileText("old", "contacts_config.json"));
    CHECK(server.files[kBase + "/contacts_config.json.part"] == fileText("new", "contacts_config.json").substr(0, 5));
    for (size_t i = 2; i < kBackupFileCount; ++i) {
      CHECK(server.files[kBase + "/" + kBackupFiles[i].remoteName] == fileText("old", kBackupFiles[i].remoteName));
    }
    CHECK(server.files.count(kBase + "/clients_manifest.txt") == 0);
    // One wait for the lost reply, and for FTPS the 65 s before the second file: no more.
    CHECK(hostNowMs - started <= (useFtps ? 15000UL + FTP_BACKUP_INTER_FILE_DELAY_MS : FTP_TIMEOUT_MS) + 1000);
    checkNoJobLeft();
    CHECK(!hostDog.bitten);

    // A client's configuration that the server does not take is counted and named. It used to be
    // passed over without a word, and the backup told of success.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putLocalFiles("new");
    addSnapshot("dev:111", "North", "{\"site\":\"North\"}");
    addSnapshot("dev:222", "South", "{\"site\":\"South\"}");
    addSnapshot("dev:333", "West", "{\"site\":\"West\"}");
    server.refusesStor.insert(kBase + "/clients/dev_222.json.part");
    result = performFtpBackupDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount + 3 && result.filesFailed == 1);
    CHECK(strcmp(result.failedFiles, "clients/dev_222.json") == 0);
    char want[64];
    snprintf(want, sizeof(want), "%u files uploaded, 1 failed", (unsigned)(kBackupFileCount + 3));
    CHECK(strcmp(result.errorMessage, want) == 0);
    CHECK(server.files.count(kBase + "/clients/dev_222.json") == 0);
    CHECK(server.files[kBase + "/clients/dev_333.json"] == "{\"site\":\"West\"}");  // the one after it is stored
    checkNoJobLeft();

    // The list of clients itself is not taken: counted and named, and no client's file is sent
    // (a restore finds the clients by the list).
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putLocalFiles("new");
    addSnapshot("dev:111", "North", "{\"site\":\"North\"}");
    server.refusesStor.insert(kBase + "/clients_manifest.txt.part");
    result = performFtpBackupDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount && result.filesFailed == 1);
    CHECK(strcmp(result.failedFiles, "clients_manifest.txt") == 0);
    CHECK(server.files.count(kBase + "/clients/dev_111.json") == 0);
    checkNoJobLeft();

    // The largest file that a backup takes goes there and comes back, also with FTPS library
    // 0.3.0, which fails a download that fills its room. One byte more is not uploaded.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    gFtpsClient.exactFitFails = true;
    putLocalFiles("new");
    const std::string largest = pattern(FTP_MAX_FILE_BYTES, 'L');
    localFiles[CALIBRATION_LOG_PATH] = largest;
    localFiles["/calibration_data.txt"] = largest + "x";
    result = performFtpBackupDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount - 1 && result.filesFailed == 0);
    CHECK(server.files[kBase + "/calibration_log.txt"] == largest);
    CHECK(server.files.count(kBase + "/calibration_data.txt") == 0);
    CHECK(printed("FTP backup skip (not there, or too big): /calibration_data.txt"));
    putLocalFiles("local");
    gFtpsClient.exactFitFails = true;
    result = performFtpRestoreDetailed();
    CHECK(result.filesProcessed == kBackupFileCount - 1 && result.filesFailed == 1);
    CHECK(failedHas(result, "calibration_data.txt"));  // not on the server
    for (size_t i = 0; i < kBackupFileCount; ++i) {
      const std::string name = kBackupFiles[i].remoteName;
      const bool came = name != "calibration_data.txt";
      CHECK((came ? restoredFiles : localFiles)[kBackupFiles[i].localPath] ==
            (name == "calibration_log.txt" ? largest : fileText(came ? "new" : "local", name)));
    }
    checkNoJobLeft();

    // The connection is lost during the clients' configurations: said, and nothing more is tried.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(std::map<std::string, std::string>());
    server.dirs.insert(kBase + "/clients");
    addSnapshot("dev:111", "North", "{\"site\":\"North\"}");
    addSnapshot("dev:222", "South", "{\"site\":\"South\"}");
    localFiles[SERVER_CONFIG_PATH] = fileText("new", "server_config.json");
    // Login 4, base folder 3, the one local file 6, MKD clients 1, the list 6, then the first
    // client's PASV.
    server.faultAtStep = 4 + 3 + 6 + 1 + 6 + 1;
    server.fault = DROP_BEFORE;
    result = performFtpBackupDetailed();
    CHECK(result.success && result.filesProcessed == 2);
    CHECK(failedHas(result, "history_settings.json"));  // required, and not on this server
    CHECK(failedHas(result, "clients/dev_111.json") && !failedHas(result, "clients/dev_222.json"));
    CHECK(strcmp(result.errorMessage, "Connection lost during the client config uploads") == 0);
    checkNoJobLeft();

    // A host that is off, with the connect held in the stack for 31 s: the backup tells that it
    // could not connect, and the watchdog has not ended it.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putLocalFiles("new");
    server.reachable = false;
    server.connectBlocksMs = 30800;
    result = performFtpBackupDetailed();
    CHECK(!result.success && result.filesProcessed == 0 && result.errorMessage[0] != '\0');
    CHECK(!hostDog.bitten);
    CHECK(gWebServer.ends == 1 && gWebServer.begins == 1);
    checkNoJobLeft();

    // The handler that calls the backup has closed the listener itself: the job leaves it alone.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putLocalFiles("new");
    gBackupInProgress = true;
    gWebServer.end();
    result = performFtpBackupDetailed();
    CHECK(result.success);
    CHECK(gBackupInProgress && !gWebServer.listening && gWebServer.ends == 1 && gWebServer.begins == 0);
    CHECK(gFtpGuardDepth == 0 && !hostTicker.attached);
    gWebServer.begin();
    gBackupInProgress = false;
  }

  // FTPS: a data connection that finds no free socket is tried again after a wait, and the file
  // is stored by the second try, through its .part name as by the first.
  gScenario = "backup over FTPS, a data connection without a socket";
  resetWorld();
  gConfig.ftpsEnabled = true;
  putLocalFiles("new");
  server.refuseDataConnectNo = 3;
  FtpResult result = performFtpBackupDetailed();
  CHECK(result.success && result.filesProcessed == kBackupFileCount && result.filesFailed == 0);
  CHECK(result.retryAttemptsTotal == 1 && result.filesRecoveredByRetry == 1);
  checkBackupOnServer("new", false);
  CHECK(partFilesOnServer() == 0 && !anyStorOntoAName() && !hostDog.bitten);
  checkNoJobLeft();

  // FTPS without a network: said before anything is tried.
  resetWorld();
  gConfig.ftpsEnabled = true;
  putLocalFiles("new");
  Ethernet.up = false;
  result = performFtpBackupDetailed();
  CHECK(!result.success && strcmp(result.errorMessage, "FTPS network unavailable") == 0);
  checkNoJobLeft();

  // FTP is off: no job begins.
  resetWorld();
  gConfig.ftpEnabled = false;
  result = performFtpBackupDetailed();
  CHECK(!result.success && strcmp(result.errorMessage, "FTP disabled") == 0 && gWebServer.ends == 0);
  gScenario.clear();
}

// ============================================================================
// The automatic backup after a save ("Auto-backup on save")
// ============================================================================
// A save asks for it (armFtpAutoBackup()), and loop() runs it once FTP_AUTO_BACKUP_DELAY_MS have
// passed since the last save that asked (runFtpAutoBackupIfDue(), called at each pass). It used to
// begin in the pass of loop() that answered the save, with the listener closed for its whole
// length, and the request that the settings page sends right after a save was turned away: Test
// Connection saves the form and then asks for the test ("Failed to fetch").

// The rest of a pass of loop() after the web was served: loop() kicks the watchdog at its top.
static void restOfLoopPass() {
  mbedWatchdog.kick();
  runFtpAutoBackupIfDue();
}

static void testAutoBackupAfterSave() {
  FtpResult result;
  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    gScenario = useFtps ? "automatic backup over FTPS" : "automatic backup over plain FTP";

    // The save, then the rest of the pass that answered it: no backup begins there, and none up
    // to the end of the wait. The listener stays open for the page's next request.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putLocalFiles("saved");
    armFtpAutoBackup();
    restOfLoopPass();
    CHECK(gPendingFtpBackup && gWebServer.listening && gWebServer.ends == 0 && server.ctrlConnects == 0);
    hostPass(FTP_AUTO_BACKUP_DELAY_MS - 1);
    restOfLoopPass();
    CHECK(gPendingFtpBackup && gWebServer.listening && gWebServer.ends == 0 && server.ctrlConnects == 0);
    // At the end of the wait it runs, with the listener closed for its time, and once.
    hostPass(1);
    restOfLoopPass();
    CHECK(!gPendingFtpBackup && server.ctrlConnects == 1);
    CHECK(gWebServer.ends == 1 && gWebServer.begins == 1);
    checkBackupOnServer("saved", false);
    CHECK(partFilesOnServer() == 0 && !anyStorOntoAName());
    CHECK(Serial.printed.find("FTP auto-backup failed") == std::string::npos);
    // The dashboard's log has what it did (the test prints the log's lines)
    char told[64];
    snprintf(told, sizeof(told), "Backup after a save: %u files uploaded\n", (unsigned)kBackupFileCount);
    CHECK(printed(told) && !printed("Daily backup"));
    CHECK(!hostDog.bitten);
    checkNoJobLeft();
    hostPass(FTP_AUTO_BACKUP_DELAY_MS);
    restOfLoopPass();
    CHECK(server.ctrlConnects == 1 && gWebServer.ends == 1);

    // Saves in a row: each starts the wait again, and they give one backup, of the last.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putLocalFiles("first");
    armFtpAutoBackup();
    hostPass(FTP_AUTO_BACKUP_DELAY_MS - 100);
    restOfLoopPass();
    putLocalFiles("second");
    armFtpAutoBackup();
    hostPass(200);  // past the end of the first save's wait
    restOfLoopPass();
    CHECK(gPendingFtpBackup && gWebServer.ends == 0 && server.ctrlConnects == 0);
    hostPass(FTP_AUTO_BACKUP_DELAY_MS - 201);
    restOfLoopPass();
    CHECK(gPendingFtpBackup && gWebServer.ends == 0 && server.ctrlConnects == 0);
    hostPass(1);
    restOfLoopPass();
    CHECK(!gPendingFtpBackup && server.ctrlConnects == 1 && gWebServer.ends == 1);
    checkBackupOnServer("second", false);
    checkNoJobLeft();

    // Backup Now in the wait (/api/ftp-backup runs performFtpBackupDetailed()): the files are
    // sent by it, and not once more when the wait is over.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putLocalFiles("saved");
    armFtpAutoBackup();
    hostPass(500);
    restOfLoopPass();
    result = performFtpBackupDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount && result.filesFailed == 0);
    CHECK(!gPendingFtpBackup && server.ctrlConnects == 1);
    checkBackupOnServer("saved", false);
    hostPass(FTP_AUTO_BACKUP_DELAY_MS);
    restOfLoopPass();
    CHECK(server.ctrlConnects == 1 && gWebServer.ends == 1 && gWebServer.begins == 1);
    checkNoJobLeft();

    // A host that does not answer: the backup fails once, says so on the serial line, and is
    // not tried again at the next pass.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putLocalFiles("saved");
    server.reachable = false;
    armFtpAutoBackup();
    hostPass(FTP_AUTO_BACKUP_DELAY_MS);
    restOfLoopPass();
    const int connects = server.ctrlConnects;
    CHECK(!gPendingFtpBackup && connects >= 1);
    CHECK(Serial.printed.find("FTP auto-backup failed: ") != std::string::npos);
    CHECK(printed("Backup after a save failed: ") && !printed("files uploaded"));
    CHECK(levelOf("Backup after a save failed: ") == "error");
    CHECK(!hostDog.bitten);
    checkNoJobLeft();
    hostPass(FTP_AUTO_BACKUP_DELAY_MS);
    restOfLoopPass();
    CHECK(server.ctrlConnects == connects);

    // Restore Now in the wait: it takes what the FTP server holds, from before the save, and the
    // backup that waits sends the restored files back when its wait is over.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    std::map<std::string, std::string> older;
    for (size_t i = 0; i < kBackupFileCount; ++i) {
      older[kBackupFiles[i].remoteName] = fileText("older", kBackupFiles[i].remoteName);
    }
    putBackupOnServer(older);
    putLocalFiles("saved");
    armFtpAutoBackup();
    hostPass(500);
    restOfLoopPass();
    result = performFtpRestoreDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount && result.filesFailed == 0);
    for (size_t i = 0; i < kBackupFileCount; ++i) {
      CHECK(localFiles[kBackupFiles[i].localPath] == fileText("older", kBackupFiles[i].remoteName));
    }
    CHECK(gPendingFtpBackup && server.ctrlConnects == 1);
    hostPass(FTP_AUTO_BACKUP_DELAY_MS - 500);
    restOfLoopPass();
    CHECK(!gPendingFtpBackup && server.ctrlConnects == 2);
    checkBackupOnServer("older", false);
    CHECK(Serial.printed.find("FTP auto-backup failed") == std::string::npos);
    checkNoJobLeft();
  }

  // A Backup Now that ends before it sends anything (FTP was turned off) takes the place of the
  // automatic one as well: that one would end alike.
  gScenario = "automatic backup, FTP turned off in the wait";
  resetWorld();
  putLocalFiles("saved");
  armFtpAutoBackup();
  gConfig.ftpEnabled = false;
  result = performFtpBackupDetailed();
  CHECK(!result.success && strcmp(result.errorMessage, "FTP disabled") == 0 && !gPendingFtpBackup);
  hostPass(FTP_AUTO_BACKUP_DELAY_MS);
  restOfLoopPass();
  CHECK(server.ctrlConnects == 0 && gWebServer.ends == 0);
  CHECK(Serial.printed.find("FTP auto-backup failed") == std::string::npos);

  // FTP turned off in the wait by a later save, which asks for nothing: the backup that the
  // earlier save asked for still runs, and ends at "FTP disabled", once.
  gScenario = "automatic backup, FTP turned off by a later save";
  resetWorld();
  putLocalFiles("saved");
  armFtpAutoBackup();
  hostPass(500);
  restOfLoopPass();
  gConfig.ftpEnabled = false;
  hostPass(FTP_AUTO_BACKUP_DELAY_MS - 500);
  restOfLoopPass();
  CHECK(!gPendingFtpBackup && server.ctrlConnects == 0);
  CHECK(Serial.printed.find("FTP auto-backup failed: FTP disabled") != std::string::npos);
  checkNoJobLeft();
  const size_t printed = Serial.printed.size();
  hostPass(FTP_AUTO_BACKUP_DELAY_MS);
  restOfLoopPass();
  CHECK(Serial.printed.size() == printed && server.ctrlConnects == 0);
  gScenario.clear();
}

// ============================================================================
// The daily backup ("Daily backup")
// ============================================================================
// Once a day, at the time of day that the settings page has for it on the server's own clock,
// loop() asks for the automatic backup (serviceDailyFtpBackup(), called at each pass before
// runFtpAutoBackupIfDue()). Before, only a save of the server's settings or of its PIN asked for
// one: a changed Client configuration, contact or calibration was in no backup until someone
// pressed Backup Now.

// A time of the clock, UTC.
static double utc(int year, int month, int day, int hour, int minute, int second) {
  struct tm when;
  memset(&when, 0, sizeof(when));
  when.tm_year = year - 1900;
  when.tm_mon = month - 1;
  when.tm_mday = day;
  when.tm_hour = hour;
  when.tm_min = minute;
  when.tm_sec = second;
  return (double)timegm(&when);
}

// The clock is set to this time, and goes on from here as millis() does.
static void setClock(double epoch) {
  hostEpoch = epoch;
  hostClockSetMs = hostNowMs;
  hostClockRuns = true;
}

// A pass of loop() as far as the backups go, ten seconds after the one before.
static void backupPass() {
  hostPass(10000);
  mbedWatchdog.kick();
  serviceDailyFtpBackup();
  runFtpAutoBackupIfDue();
}

// Passes until the clock has reached this time: the last of them is made at it, or just after.
static void passUntil(double epoch) {
  while (currentEpoch() < epoch) {
    backupPass();
  }
}

// Passes for this long, where the clock is not set.
static void passFor(unsigned long seconds) {
  for (unsigned long passed = 0; passed < seconds; passed += 10) {
    backupPass();
  }
}

// How often the dashboard's log (which the test prints) has this.
static unsigned timesPrinted(const std::string &what) {
  unsigned count = 0;
  for (size_t at = Serial.printed.find(what); at != std::string::npos; at = Serial.printed.find(what, at + 1)) {
    ++count;
  }
  return count;
}

static void testDailyBackup() {
  const double kDay = 86400.0;
  const double two = utc(2026, 1, 15, 2, 0, 0);  // the time of day of a server's first settings
  // By this long after its time of day a backup has begun: the look comes once a minute, the
  // backup ten seconds after it, and the passes here are ten seconds apart.
  const double kBegun = 90.0;
  char line[96];

  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    gScenario = useFtps ? "daily backup over FTPS" : "daily backup over plain FTP";

    // The server runs with the switch on, and the time of day comes round: one backup, begun ten
    // seconds after the look that found the time, of every file and of the clients' configurations.
    // The pages are served up to then.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    gConfig.ftpBackupDaily = true;
    setClock(two - 600);
    putLocalFiles("day1");
    addSnapshot("dev:111", "North", "{\"site\":\"North\"}");
    addSnapshot("dev:222", "South", "{\"site\":\"South\"}");
    passUntil(two - 10);
    CHECK(gDailyFtpBackupSeenEpoch == two - 60);  // the look of 1:59:00
    CHECK(!gPendingFtpBackup && server.ctrlConnects == 0 && gWebServer.ends == 0);
    backupPass();  // 2:00:00
    CHECK(gPendingFtpBackup && gPendingFtpBackupIsDaily && server.ctrlConnects == 0 && gWebServer.listening);
    CHECK(gDailyFtpBackupSeenEpoch == two);
    backupPass();  // 2:00:10
    CHECK(!gPendingFtpBackup && !gPendingFtpBackupIsDaily && server.ctrlConnects == 1);
    CHECK(gWebServer.ends == 1 && gWebServer.begins == 1);
    checkBackupOnServer("day1", true);
    CHECK(partFilesOnServer() == 0 && !anyStorOntoAName());
    snprintf(line, sizeof(line), "Daily backup: %u files uploaded\n", (unsigned)(kBackupFileCount + 3));
    CHECK(timesPrinted(line) == 1 && levelOf("Daily backup: ") == "info");
    CHECK(!printed("FTP auto-backup failed") && !printed("Backup after a save"));
    // It keeps no marker of its steps on flash: over FTPS a backup saves one for the connection
    // and for every file, twice each, which a backup every night must not do.
    CHECK(markerWrites == 0 && !gFtpBackupMarkerOff && !gFtpBackupUnattended);
    CHECK(!hostDog.bitten);
    checkNoJobLeft();

    // No other that day, whatever is saved on the server meanwhile: the next day's backup has it.
    putLocalFiles("day2");
    passUntil(two + kDay - 10);
    CHECK(server.ctrlConnects == 1 && !gPendingFtpBackup);
    checkBackupOnServer("day1", true);
    passUntil(two + kDay + kBegun);
    CHECK(server.ctrlConnects == 2);
    checkBackupOnServer("day2", true);
    passUntil(two + 2 * kDay - 10);
    CHECK(server.ctrlConnects == 2);
    passUntil(two + 2 * kDay + kBegun);
    CHECK(server.ctrlConnects == 3 && gWebServer.ends == 3 && gWebServer.begins == 3);
    CHECK(timesPrinted("Daily backup: ") == 3 && markerWrites == 0);
    CHECK(!hostDog.bitten);
    checkNoJobLeft();

    // A backup after a save keeps the marker as before, and is told apart in the log.
    putLocalFiles("saved");
    armFtpAutoBackup();
    backupPass();
    CHECK(server.ctrlConnects == 4 && !gPendingFtpBackup);
    snprintf(line, sizeof(line), "Backup after a save: %u files uploaded\n", (unsigned)(kBackupFileCount + 3));
    CHECK(timesPrinted(line) == 1 && timesPrinted("Daily backup: ") == 3);
    CHECK(levelOf("Backup after a save: ") == "info" && levelOf("Daily backup: ") == "info");
    // Twice for the connection, and twice for each file, the list of clients and each client
    CHECK(markerWrites == (useFtps ? 2 + 2 * (kBackupFileCount + 3) : 0));
    checkNoJobLeft();

    // The FTP server does not answer at that time: the backup fails once, the log says so, and it
    // is not tried again that day. The next day's is made.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    gConfig.ftpBackupDaily = true;
    setClock(two - 600);
    putLocalFiles("day1");
    server.reachable = false;
    passUntil(two + 10);
    const int tries = server.ctrlConnects;
    CHECK(tries >= 1 && !gPendingFtpBackup && !gPendingFtpBackupIsDaily);
    CHECK(timesPrinted("Daily backup failed: ") == 1 && printed("FTP auto-backup failed: "));
    CHECK(levelOf("Daily backup failed: ") == "error" && levelOf("Daily backup: ").empty());
    CHECK(!gFtpBackupMarkerOff && !gFtpBackupUnattended && markerWrites == 0);
    CHECK(!hostDog.bitten);
    checkNoJobLeft();
    passUntil(two + kDay - 10);
    CHECK(server.ctrlConnects == tries && timesPrinted("Daily backup failed: ") == 1);
    server.reachable = true;
    passUntil(two + kDay + kBegun);
    CHECK(server.ctrlConnects == tries + 1);
    checkBackupOnServer("day1", false);
    snprintf(line, sizeof(line), "Daily backup: %u files uploaded\n", (unsigned)kBackupFileCount);
    CHECK(timesPrinted(line) == 1);
    checkNoJobLeft();

    // A file that could not be read: the others are sent, and the log names it.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    gConfig.ftpBackupDaily = true;
    setClock(two - 600);
    putLocalFiles("day1");
    localUnreadable.insert(CONTACTS_CONFIG_PATH);
    passUntil(two + 10);
    snprintf(line, sizeof(line), "Daily backup: %u files uploaded, 1 not: contacts_config.json\n",
             (unsigned)(kBackupFileCount - 1));
    CHECK(timesPrinted(line) == 1 && server.ctrlConnects == 1);
    CHECK(levelOf("Daily backup: ") == "warn" && levelOf("Daily backup failed").empty());
    CHECK(server.files.count(kBase + "/contacts_config.json") == 0);
    checkNoJobLeft();
  }

  // The switch is off, as in a server's first settings: no backup, whatever the time.
  gScenario = "daily backup, switched off";
  resetWorld();
  gConfig.ftpBackupOnChange = true;  // the backup after a save is another switch
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two + kDay + 600);
  CHECK(server.ctrlConnects == 0 && !gPendingFtpBackup && gDailyFtpBackupSeenEpoch == 0.0);
  // Switched on after the time of day: nothing is owed for it, and the next day's is the first.
  gConfig.ftpBackupDaily = true;
  passUntil(two + 2 * kDay - 10);
  CHECK(server.ctrlConnects == 0 && !gPendingFtpBackup && gDailyFtpBackupSeenEpoch == two + 2 * kDay - 60);
  passUntil(two + 2 * kDay + kBegun);
  CHECK(server.ctrlConnects == 1);
  checkBackupOnServer("day1", false);
  // Switched off again: no time is waited for any more.
  gConfig.ftpBackupDaily = false;
  passUntil(two + 3 * kDay + 600);
  CHECK(server.ctrlConnects == 1 && gDailyFtpBackupSeenEpoch == 0.0);
  // Off over the time of day and on again a minute after it: that day's is not made.
  gConfig.ftpBackupDaily = true;
  passUntil(two + 4 * kDay - 60);
  gConfig.ftpBackupDaily = false;
  passUntil(two + 4 * kDay + 60);
  gConfig.ftpBackupDaily = true;
  passUntil(two + 5 * kDay - 10);
  CHECK(server.ctrlConnects == 1 && !gPendingFtpBackup);
  passUntil(two + 5 * kDay + kBegun);
  CHECK(server.ctrlConnects == 2);
  checkNoJobLeft();

  // FTP itself is off: none, and none is owed when it is turned on.
  gScenario = "daily backup, FTP off";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  gConfig.ftpEnabled = false;
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two + 600);
  CHECK(server.ctrlConnects == 0 && !gPendingFtpBackup && gDailyFtpBackupSeenEpoch == 0.0);
  CHECK(Serial.printed.empty());
  gConfig.ftpEnabled = true;
  passUntil(two + kDay - 10);
  CHECK(server.ctrlConnects == 0 && gDailyFtpBackupSeenEpoch == two + kDay - 60);
  passUntil(two + kDay + kBegun);
  CHECK(server.ctrlConnects == 1);

  // A server that starts after the time of day makes no backup at its start: the next day's.
  gScenario = "daily backup, started after the time";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two + 30);
  putLocalFiles("day1");
  passUntil(two + kDay - 10);
  CHECK(server.ctrlConnects == 0 && gDailyFtpBackupSeenEpoch == two + kDay - 30);
  passUntil(two + kDay + kBegun);
  CHECK(server.ctrlConnects == 1);

  // The clock is not set (the Notecard has no time yet): no backup and no time that is due,
  // however long that lasts. Once it is set, the time of day is waited for as after a start.
  gScenario = "daily backup, clock not set";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  hostEpoch = 0.0;
  putLocalFiles("day1");
  passFor(2 * 86400UL);
  CHECK(server.ctrlConnects == 0 && !gPendingFtpBackup && gDailyFtpBackupSeenEpoch == 0.0);
  setClock(two - 90);
  passUntil(two - 10);
  CHECK(server.ctrlConnects == 0 && gDailyFtpBackupSeenEpoch == two - 30);  // its first look with a clock
  passUntil(two + kBegun);
  CHECK(server.ctrlConnects == 1);
  checkBackupOnServer("day1", false);
  // Set only after the time of day: that day's is not made
  resetWorld();
  gConfig.ftpBackupDaily = true;
  hostEpoch = 0.0;
  putLocalFiles("day1");
  passFor(600);
  setClock(two + 5);
  passUntil(two + kDay - 10);
  CHECK(server.ctrlConnects == 0 && !gPendingFtpBackup);
  passUntil(two + kDay + kBegun);
  CHECK(server.ctrlConnects == 1);

  // loop() looks once a minute: the passes between two looks do nothing, though the time has come.
  gScenario = "daily backup, the look";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 600 + 25);  // the looks fall on the 25th second of each minute
  putLocalFiles("day1");
  passUntil(two + 15);
  CHECK(!gPendingFtpBackup && server.ctrlConnects == 0 && gDailyFtpBackupSeenEpoch == two - 35);
  backupPass();  // 2:00:25
  CHECK(gPendingFtpBackup && gPendingFtpBackupIsDaily && gDailyFtpBackupSeenEpoch == two + 25);
  backupPass();
  CHECK(server.ctrlConnects == 1 && !gPendingFtpBackup);

  // Another time of day, set on the settings page while the server runs: followed at the next
  // look. One that is still to come is used that same day.
  gScenario = "daily backup, another time of day";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two + 10);
  CHECK(server.ctrlConnects == 1);
  passUntil(two + 8 * 3600);  // 10:00
  gConfig.ftpBackupDailyHour = 10;
  gConfig.ftpBackupDailyMinute = 5;
  passUntil(two + 8 * 3600 + 290);
  CHECK(server.ctrlConnects == 1 && !gPendingFtpBackup);
  passUntil(two + 8 * 3600 + 300 + kBegun);
  CHECK(server.ctrlConnects == 2);
  // ... and one that has passed that day waits for the next: not at 2:00 any more
  passUntil(two + kDay + 600);
  CHECK(server.ctrlConnects == 2 && !gPendingFtpBackup);
  gConfig.ftpBackupDailyHour = 9;
  gConfig.ftpBackupDailyMinute = 0;
  passUntil(two + kDay + 7 * 3600 - 10);
  CHECK(server.ctrlConnects == 2);
  passUntil(two + kDay + 7 * 3600 + kBegun);  // 9:00 of the second day, which was still to come
  CHECK(server.ctrlConnects == 3);
  gConfig.ftpBackupDailyHour = 3;  // 3:00 has passed
  passUntil(two + 2 * kDay + 3600 - 10);
  CHECK(server.ctrlConnects == 3);
  passUntil(two + 2 * kDay + 3600 + kBegun);
  CHECK(server.ctrlConnects == 4);
  CHECK(timesPrinted("Daily backup: ") == 4);
  checkNoJobLeft();
  // Changed in the last minute before it, after the look that was to be the last one before
  // the backup: the old time of day is not waited for any more. No backup at 2:00, one at 10:05.
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two - 20);  // 1:59:40: the look of 1:59:00 is made
  CHECK(gDailyFtpBackupSeenEpoch == two - 60);
  gConfig.ftpBackupDailyHour = 10;
  gConfig.ftpBackupDailyMinute = 5;
  passUntil(two + 8 * 3600 + 290);
  CHECK(server.ctrlConnects == 0 && !gPendingFtpBackup);
  passUntil(two + 8 * 3600 + 300 + kBegun);
  CHECK(server.ctrlConnects == 1);
  // ... the minute alone, the same way
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two - 20);
  gConfig.ftpBackupDailyMinute = 30;
  passUntil(two + 1800 - 10);
  CHECK(server.ctrlConnects == 0 && !gPendingFtpBackup);
  passUntil(two + 1800 + kBegun);
  CHECK(server.ctrlConnects == 1);
  // Set to the minute that comes next, as someone does who tries the daily backup out: made at it.
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(utc(2026, 1, 15, 14, 0, 0));
  putLocalFiles("day1");
  passUntil(utc(2026, 1, 15, 14, 6, 40));  // 14:06:40, after the look of 14:06:00
  gConfig.ftpBackupDailyHour = 14;
  gConfig.ftpBackupDailyMinute = 7;
  passUntil(utc(2026, 1, 15, 14, 6, 50));
  CHECK(server.ctrlConnects == 0 && !gPendingFtpBackup);
  backupPass();  // 14:07:00
  CHECK(gPendingFtpBackup && gPendingFtpBackupIsDaily);
  backupPass();
  CHECK(server.ctrlConnects == 1);
  // ... and to the minute that has just begun: that has passed, so the next day's is the first.
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(utc(2026, 1, 15, 14, 0, 0));
  putLocalFiles("day1");
  passUntil(utc(2026, 1, 15, 14, 6, 40));
  gConfig.ftpBackupDailyHour = 14;
  gConfig.ftpBackupDailyMinute = 6;
  passUntil(utc(2026, 1, 16, 14, 5, 50));
  CHECK(server.ctrlConnects == 0 && !gPendingFtpBackup);
  passUntil(utc(2026, 1, 16, 14, 6, 0) + kBegun);
  CHECK(server.ctrlConnects == 1);
  checkNoJobLeft();

  // The server is paused, as a new board is from its start and as one is for a restore: no
  // backup, whatever the time, and none is owed when it runs again.
  gScenario = "daily backup, paused";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  gPaused = true;
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two + kDay + 600);
  CHECK(server.ctrlConnects == 0 && !gPendingFtpBackup && gDailyFtpBackupSeenEpoch == 0.0);
  CHECK(Serial.printed.empty());
  gPaused = false;
  passUntil(two + 2 * kDay - 10);
  CHECK(server.ctrlConnects == 0 && !gPendingFtpBackup && gDailyFtpBackupSeenEpoch == two + 2 * kDay - 60);
  passUntil(two + 2 * kDay + kBegun);
  CHECK(server.ctrlConnects == 1);
  checkBackupOnServer("day1", false);
  // Paused a minute before the time of day and running again a minute after it: not made
  passUntil(two + 3 * kDay - 60);
  gPaused = true;
  passUntil(two + 3 * kDay + 60);
  gPaused = false;
  passUntil(two + 4 * kDay - 10);
  CHECK(server.ctrlConnects == 1 && !gPendingFtpBackup);
  passUntil(two + 4 * kDay + kBegun);
  CHECK(server.ctrlConnects == 2);
  // A backup after a save is the word of someone at a page, and is made while paused
  gPaused = true;
  armFtpAutoBackup();
  backupPass();
  CHECK(server.ctrlConnects == 3 && timesPrinted("Backup after a save: ") == 1);
  checkNoJobLeft();

  // The time of day is one of the server's own clock: the time zone of the Contacts page, with
  // its daylight saving time. 2:00 in US Central is 8:00 UTC in January and 7:00 UTC in July.
  gScenario = "daily backup, time zone";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  gConfig.dailyTzOffsetMinutes = -360;
  gConfig.dailyDstMode = localclock::US_DATES;
  setClock(utc(2026, 1, 15, 1, 50, 0));
  putLocalFiles("day1");
  passUntil(utc(2026, 1, 15, 7, 59, 50));
  CHECK(server.ctrlConnects == 0 && !gPendingFtpBackup && gDailyFtpBackupSeenEpoch == utc(2026, 1, 15, 7, 59, 0));
  passUntil(utc(2026, 1, 15, 8, 0, 0) + kBegun);
  CHECK(server.ctrlConnects == 1);
  passUntil(utc(2026, 1, 16, 7, 59, 50));
  CHECK(server.ctrlConnects == 1 && !gPendingFtpBackup);
  passUntil(utc(2026, 1, 16, 8, 0, 0) + kBegun);
  CHECK(server.ctrlConnects == 2);
  resetWorld();
  gConfig.ftpBackupDaily = true;
  gConfig.dailyTzOffsetMinutes = -360;
  gConfig.dailyDstMode = localclock::US_DATES;
  setClock(utc(2026, 7, 15, 6, 0, 0));
  putLocalFiles("day1");
  passUntil(utc(2026, 7, 15, 6, 59, 50));
  CHECK(server.ctrlConnects == 0 && !gPendingFtpBackup && gDailyFtpBackupSeenEpoch == utc(2026, 7, 15, 6, 59, 0));
  passUntil(utc(2026, 7, 15, 7, 0, 0) + kBegun);
  CHECK(server.ctrlConnects == 1);
  // Another time zone, set while the server runs, is followed at the next look: US Eastern
  gConfig.dailyTzOffsetMinutes = -300;
  passUntil(utc(2026, 7, 16, 5, 59, 50));
  CHECK(server.ctrlConnects == 1 && !gPendingFtpBackup);
  passUntil(utc(2026, 7, 16, 6, 0, 0) + kBegun);
  CHECK(server.ctrlConnects == 2);
  // ... and the kind of daylight time: without it, 2:00 in US Eastern is 7:00 UTC in July too,
  // which is still to come that day
  gConfig.dailyDstMode = localclock::STANDARD_ALL_YEAR;
  passUntil(utc(2026, 7, 16, 6, 59, 50));
  CHECK(server.ctrlConnects == 2 && !gPendingFtpBackup);
  passUntil(utc(2026, 7, 16, 7, 0, 0) + kBegun);
  CHECK(server.ctrlConnects == 3);
  passUntil(utc(2026, 7, 17, 6, 59, 50));
  CHECK(server.ctrlConnects == 3 && !gPendingFtpBackup);
  passUntil(utc(2026, 7, 17, 7, 0, 0) + kBegun);
  CHECK(server.ctrlConnects == 4);
  // A zone that is set in the last minute before the old zone's 2:00: that one is not waited for
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 600);  // UTC, as before a zone is set on the Contacts page
  putLocalFiles("day1");
  passUntil(two - 20);
  gConfig.dailyTzOffsetMinutes = -360;
  gConfig.dailyDstMode = localclock::US_DATES;
  passUntil(utc(2026, 1, 15, 7, 59, 50));
  CHECK(server.ctrlConnects == 0 && !gPendingFtpBackup);
  passUntil(utc(2026, 1, 15, 8, 0, 0) + kBegun);
  CHECK(server.ctrlConnects == 1);
  checkNoJobLeft();

  // The clock is put forward past the time of day (the Notecard's time corrects the server's):
  // the backup is made, once. Put back before it, the time of day is waited for again.
  gScenario = "daily backup, the clock is corrected";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 3600);
  putLocalFiles("day1");
  passUntil(two - 1800);
  CHECK(server.ctrlConnects == 0 && gDailyFtpBackupSeenEpoch == two - 1800);
  setClock(two + 1800);
  passUntil(two + 1800 + kBegun);
  CHECK(server.ctrlConnects == 1);
  passUntil(two + 3600);
  CHECK(server.ctrlConnects == 1 && !gPendingFtpBackup);
  setClock(two - 1800);
  passUntil(two - 10);
  CHECK(server.ctrlConnects == 1 && !gPendingFtpBackup);
  passUntil(two + kBegun);
  CHECK(server.ctrlConnects == 2);
  // Put forward by days: one backup, not one for each day that it passed
  setClock(two + 5 * kDay + 1800);
  passUntil(two + 5 * kDay + 3600);
  CHECK(server.ctrlConnects == 3 && !gPendingFtpBackup);
  passUntil(two + 6 * kDay - 10);
  CHECK(server.ctrlConnects == 3);
  passUntil(two + 6 * kDay + kBegun);
  CHECK(server.ctrlConnects == 4);
  checkNoJobLeft();

  // A save just before the time of day, whose backup still waits: the two give one backup.
  gScenario = "daily backup beside a save's";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two - 10);
  armFtpAutoBackup();
  backupPass();  // 2:00:00: the daily time asks too, and the wait starts again
  CHECK(gPendingFtpBackup && gPendingFtpBackupIsDaily && server.ctrlConnects == 0);
  backupPass();
  CHECK(server.ctrlConnects == 1 && !gPendingFtpBackup);
  passUntil(two + 600);
  CHECK(server.ctrlConnects == 1 && timesPrinted("Daily backup: ") == 1 && !printed("Backup after a save"));
  // ... and so do the daily time and a save just after it
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two);
  CHECK(gPendingFtpBackup && gPendingFtpBackupIsDaily);
  hostPass(5000);
  armFtpAutoBackup();
  hostPass(5000);
  mbedWatchdog.kick();
  runFtpAutoBackupIfDue();  // ten seconds after the daily time asked, five after the save
  CHECK(gPendingFtpBackup && server.ctrlConnects == 0);
  passUntil(two + 600);
  CHECK(server.ctrlConnects == 1 && timesPrinted("Daily backup: ") == 1 && !printed("Backup after a save"));
  checkNoJobLeft();

  // Backup Now in the wait of the daily one: the files are sent by it, and not once more. The
  // backup after the next save is that save's, not the daily one, and keeps its marker.
  gScenario = "daily backup, Backup Now in its wait";
  resetWorld();
  gConfig.ftpsEnabled = true;
  gConfig.ftpBackupDaily = true;
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two);
  CHECK(gPendingFtpBackup && gPendingFtpBackupIsDaily);
  FtpResult result = performFtpBackupDetailed();
  CHECK(result.success && result.filesProcessed == kBackupFileCount && result.filesFailed == 0);
  CHECK(!gPendingFtpBackup && !gPendingFtpBackupIsDaily && server.ctrlConnects == 1);
  CHECK(markerWrites == 2 + 2 * kBackupFileCount);
  passUntil(two + 600);
  CHECK(server.ctrlConnects == 1 && !printed("Daily backup"));
  markerWrites = 0;
  armFtpAutoBackup();
  backupPass();
  CHECK(server.ctrlConnects == 2 && timesPrinted("Backup after a save: ") == 1 && !printed("Daily backup"));
  CHECK(markerWrites == 2 + 2 * kBackupFileCount);
  checkNoJobLeft();

  // A backup that runs when the time of day comes is the day's: no second one is made right
  // after it. Over FTPS a backup takes about ten minutes, in which the pages are not served and
  // alarms wait, and the second one would send the same files. The log says that none was made.
  const std::string kNotMade = "Daily backup not made: another backup ran at its time of day and stands for it\n";
  for (int who = 0; who < 2; ++who) {
    gScenario = who == 0 ? "Backup Now runs over the daily backup's time, FTPS"
                         : "the backup after a save runs over the daily backup's time, FTPS";
    resetWorld();
    gConfig.ftpsEnabled = true;
    gConfig.ftpBackupDaily = true;
    setClock(two - 600);
    putLocalFiles("day1");
    passUntil(two - 300);
    CHECK(server.ctrlConnects == 0 && !gFtpBackupSinceDailyLook);
    if (who == 0) {
      result = performFtpBackupDetailed();
      CHECK(result.success && result.filesProcessed == kBackupFileCount && result.filesFailed == 0);
    } else {
      armFtpAutoBackup();
      backupPass();
      CHECK(timesPrinted("Backup after a save: ") == 1);
    }
    CHECK(server.ctrlConnects == 1 && currentEpoch() > two + 60 && currentEpoch() < two + 600);
    CHECK(gFtpBackupSinceDailyLook && !printed(kNotMade));
    putLocalFiles("day2");  // saved after that backup: the next day's has it
    backupPass();
    CHECK(!gFtpBackupSinceDailyLook && !gPendingFtpBackup && !gPendingFtpBackupIsDaily);
    CHECK(timesPrinted(kNotMade) == 1 && levelOf("Daily backup not made") == "info");
    passUntil(two + kDay - 10);
    CHECK(server.ctrlConnects == 1 && timesPrinted(kNotMade) == 1 && !printed("Daily backup: "));
    checkBackupOnServer("day1", false);
    passUntil(two + kDay + kBegun);
    CHECK(server.ctrlConnects == 2 && timesPrinted("Daily backup: ") == 1 && timesPrinted(kNotMade) == 1);
    checkBackupOnServer("day2", false);
    CHECK(!hostDog.bitten);
    checkNoJobLeft();
  }
  // Over plain FTP a backup takes seconds. One that was made since the last look, which is
  // within the minute before the time of day, is the day's as well...
  gScenario = "Backup Now within the minute before the daily backup's time";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two - 30);
  CHECK(gDailyFtpBackupSeenEpoch == two - 60);
  result = performFtpBackupDetailed();
  CHECK(result.success && server.ctrlConnects == 1 && gFtpBackupSinceDailyLook);
  passUntil(two + 600);
  CHECK(server.ctrlConnects == 1 && timesPrinted(kNotMade) == 1 && !printed("Daily backup: "));
  CHECK(!gFtpBackupSinceDailyLook && !gPendingFtpBackup);
  passUntil(two + kDay + kBegun);
  CHECK(server.ctrlConnects == 2 && timesPrinted("Daily backup: ") == 1 && timesPrinted(kNotMade) == 1);
  checkNoJobLeft();
  // ...and one that a look has come after is not: the daily one is made at its time.
  gScenario = "Backup Now more than a minute before the daily backup's time";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two - 90);
  result = performFtpBackupDetailed();
  CHECK(result.success && server.ctrlConnects == 1 && gFtpBackupSinceDailyLook);
  passUntil(two - 60);
  CHECK(!gFtpBackupSinceDailyLook);  // the look of 1:59:00
  passUntil(two + 600);
  CHECK(server.ctrlConnects == 2 && timesPrinted("Daily backup: ") == 1 && !printed(kNotMade));
  checkNoJobLeft();
  // A backup that sent nothing does not stand for the daily one, which is made and whose result
  // the log has: the FTP server did not answer Backup Now, and answers again at the time of day.
  gScenario = "Backup Now fails within the minute before the daily backup's time";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two - 30);
  server.reachable = false;
  result = performFtpBackupDetailed();
  CHECK(!result.success && !gFtpBackupSinceDailyLook);
  server.reachable = true;
  const int triesBefore = server.ctrlConnects;
  passUntil(two + 600);
  CHECK(server.ctrlConnects == triesBefore + 1 && timesPrinted("Daily backup: ") == 1 && !printed(kNotMade));
  checkBackupOnServer("day1", false);
  checkNoJobLeft();
  // The same where the FTP server answered and took no file: that backup ran to its end.
  gScenario = "Backup Now sends no file within the minute before the daily backup's time";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two - 30);
  for (size_t i = 0; i < kBackupFileCount; ++i) {
    server.refusesStor.insert(kBase + "/" + kBackupFiles[i].remoteName);
    server.refusesStor.insert(kBase + "/" + kBackupFiles[i].remoteName + FTP_UPLOAD_PART_SUFFIX);
  }
  result = performFtpBackupDetailed();
  CHECK(!result.success && result.filesFailed == kBackupFileCount && server.ctrlConnects == 1);
  CHECK(!gFtpBackupSinceDailyLook);
  server.refusesStor.clear();
  passUntil(two + 600);
  CHECK(server.ctrlConnects == 2 && timesPrinted("Daily backup: ") == 1 && !printed(kNotMade));
  checkBackupOnServer("day1", false);
  checkNoJobLeft();
  // Nor do the cases in which no file is there to send, or FTP is off: the look goes by the
  // clock alone after them.
  gScenario = "Backup Now with FTP off, then the daily backup's time";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two - 30);
  gConfig.ftpEnabled = false;
  result = performFtpBackupDetailed();
  CHECK(!result.success && !gFtpBackupSinceDailyLook && server.ctrlConnects == 0);
  gConfig.ftpEnabled = true;
  passUntil(two + 600);
  CHECK(server.ctrlConnects == 1 && timesPrinted("Daily backup: ") == 1 && !printed(kNotMade));
  checkNoJobLeft();
  // A restore is no backup: after one that ends within the minute before the time of day, the
  // daily backup is made (it sends the restored files back, as the backup after a save does
  // when a restore comes in its wait).
  gScenario = "a restore within the minute before the daily backup's time";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two - 300);
  result = performFtpBackupDetailed();
  CHECK(result.success && gFtpBackupSinceDailyLook);
  passUntil(two - 30);
  CHECK(!gFtpBackupSinceDailyLook && server.ctrlConnects == 1);
  result = performFtpRestoreDetailed();
  CHECK(result.success && result.filesProcessed == kBackupFileCount && !gFtpBackupSinceDailyLook);
  CHECK(server.ctrlConnects == 2);
  passUntil(two + 600);
  CHECK(server.ctrlConnects == 3 && timesPrinted("Daily backup: ") == 1 && !printed(kNotMade));
  checkNoJobLeft();
  // A backup that sent a part counts, as a daily one that sent a part is not made again that day.
  gScenario = "Backup Now sends a part within the minute before the daily backup's time";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 600);
  putLocalFiles("day1");
  localUnreadable.insert(CONTACTS_CONFIG_PATH);
  passUntil(two - 30);
  result = performFtpBackupDetailed();
  CHECK(result.success && result.filesFailed == 1 && gFtpBackupSinceDailyLook);
  passUntil(two + 600);
  CHECK(server.ctrlConnects == 1 && timesPrinted(kNotMade) == 1 && !printed("Daily backup: "));
  checkNoJobLeft();
  // The mark of a backup is read by the next look whatever that look finds: with the daily
  // backup off, with the clock not set, and at the first look of its kind it goes without a
  // word, and does not stand for a time of day of days later.
  for (int how = 0; how < 3; ++how) {
    static const char *const kLook[] = {"the daily backup is off", "the clock is not set", "the first look of its kind"};
    gScenario = std::string("a backup, and the next look finds that ") + kLook[how];
    resetWorld();
    putLocalFiles("day1");
    if (how == 0) {
      setClock(two - 600);
    } else if (how == 2) {
      gConfig.ftpBackupDaily = true;
      setClock(two - 600);
    }
    result = performFtpBackupDetailed();
    CHECK(result.success && gFtpBackupSinceDailyLook);
    if (how == 1) {
      gConfig.ftpBackupDaily = true;
      hostEpoch = 0.0;
      passFor(120);
      CHECK(!gFtpBackupSinceDailyLook && gDailyFtpBackupSeenEpoch == 0.0);
      setClock(two - 600);
    } else {
      passUntil(two - 480);
      CHECK(!gFtpBackupSinceDailyLook);
      gConfig.ftpBackupDaily = true;
    }
    passUntil(two + 600);
    CHECK(server.ctrlConnects == 2 && timesPrinted("Daily backup: ") == 1 && !printed(kNotMade));
    checkNoJobLeft();
  }

  // FTP is turned off in the ten seconds between the look and the backup: it ends at "FTP
  // disabled", once, and the marker's switch is not left on.
  gScenario = "daily backup, FTP turned off in its wait";
  resetWorld();
  gConfig.ftpBackupDaily = true;
  setClock(two - 600);
  putLocalFiles("day1");
  passUntil(two);
  CHECK(gPendingFtpBackup && gPendingFtpBackupIsDaily);
  gConfig.ftpEnabled = false;
  passUntil(two + 600);
  CHECK(server.ctrlConnects == 0 && !gPendingFtpBackup && !gPendingFtpBackupIsDaily && !gFtpBackupMarkerOff);
  CHECK(timesPrinted("Daily backup failed: FTP disabled\n") == 1);
  checkNoJobLeft();
  gScenario.clear();
}

// ============================================================================
// A backup leaves the FTP server's copy of a file that is damaged on the server's flash
// ============================================================================
// A restore refuses a file with a 0 byte in it, and a .json file that is not one whole JSON text
// (ftpRestoredFileUsable()). A backup used to send such a file over the last copy that a restore
// could use. With a backup every day that would be done within a day of the damage.
static void testBackupLeavesGoodCopy() {
  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    gScenario = useFtps ? "backup of a damaged file over FTPS" : "backup of a damaged file over plain FTP";

    // The contacts were cut on flash (a .json file that ends early), and the calibration log has a
    // 0 byte in it. Neither is sent: the FTP server keeps the copies of the backup before, with no
    // part beside them. Every other file is the new one. Both are counted and named.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    std::map<std::string, std::string> older;
    for (size_t i = 0; i < kBackupFileCount; ++i) {
      older[kBackupFiles[i].remoteName] = fileText("older", kBackupFiles[i].remoteName);
    }
    putBackupOnServer(older);
    putLocalFiles("new");
    const std::string contacts = fileText("new", "contacts_config.json");
    localFiles[CONTACTS_CONFIG_PATH] = contacts.substr(0, contacts.size() - 1);
    localFiles[CALIBRATION_LOG_PATH] = std::string("new cal", 7) + std::string(1, '\0') + "ibration\n";
    server.log.clear();
    FtpResult result = performFtpBackupDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount - 2 && result.filesFailed == 2);
    CHECK(strcmp(result.failedFiles, "contacts_config.json, calibration_log.txt") == 0);
    char want[64];
    snprintf(want, sizeof(want), "%u files uploaded, 2 failed", (unsigned)(kBackupFileCount - 2));
    CHECK(strcmp(result.errorMessage, want) == 0);
    for (size_t i = 0; i < kBackupFileCount; ++i) {
      const std::string name = kBackupFiles[i].remoteName;
      const bool kept = name == "contacts_config.json" || name == "calibration_log.txt";
      CHECK(server.files[kBase + "/" + name] == fileText(kept ? "older" : "new", name));
    }
    CHECK(server.files.size() == kBackupFileCount && partFilesOnServer() == 0);
    CHECK(logged("STOR ") == kBackupFileCount - 2 && !anyStorOntoAName() && !anyDeleOfAName());
    CHECK(printed("Backup: contacts_config.json is damaged (not a whole JSON file) and was not sent over the "
                  "FTP server's copy\n"));
    CHECK(printed("Backup: calibration_log.txt is damaged (a 0 byte in the file) and was not sent over the "
                  "FTP server's copy\n"));
    CHECK(levelOf("Backup: contacts_config.json is damaged") == "error");
    CHECK(levelOf("Backup: calibration_log.txt is damaged") == "error");
    checkNoJobLeft();
    CHECK(!hostDog.bitten);

    // What the FTP server holds after it is a backup that a restore takes whole: the two files
    // come back as they were before the damage.
    result = performFtpRestoreDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount && result.filesFailed == 0);
    CHECK(localFiles[CONTACTS_CONFIG_PATH] == fileText("older", "contacts_config.json"));
    CHECK(localFiles[CALIBRATION_LOG_PATH] == fileText("older", "calibration_log.txt"));
    checkNoJobLeft();

    // A file that must be in every backup (the server's settings) is no exception, and neither is
    // a .json file with something after its end.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(older);
    putLocalFiles("new");
    localFiles[SERVER_CONFIG_PATH] = fileText("new", "server_config.json") + "{\"from\":";
    result = performFtpBackupDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount - 1 && result.filesFailed == 1);
    CHECK(strcmp(result.failedFiles, "server_config.json") == 0);
    CHECK(server.files[kBase + "/server_config.json"] == fileText("older", "server_config.json"));
    CHECK(server.files[kBase + "/history_settings.json"] == fileText("new", "history_settings.json"));
    checkNoJobLeft();

    // Every file is damaged: nothing is sent, and the backup tells of failure.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(older);
    for (size_t i = 0; i < kBackupFileCount; ++i) {
      localFiles[kBackupFiles[i].localPath] = std::string("{\"cut\":", 7) + std::string(1, '\0');
    }
    server.log.clear();
    result = performFtpBackupDetailed();
    CHECK(!result.success && result.filesProcessed == 0 && result.filesFailed == kBackupFileCount);
    CHECK(result.errorMessage[0] != '\0' && logged("STOR ") == 0);
    for (size_t i = 0; i < kBackupFileCount; ++i) {
      CHECK(server.files[kBase + "/" + kBackupFiles[i].remoteName] == fileText("older", kBackupFiles[i].remoteName));
    }
    checkNoJobLeft();

    // An empty file is not sent either, as before (the upload refuses it).
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(older);
    putLocalFiles("new");
    localFiles["/email_format.json"] = "";
    result = performFtpBackupDetailed();
    CHECK(result.success && result.filesProcessed == kBackupFileCount - 1 && result.filesFailed == 1);
    CHECK(strcmp(result.failedFiles, "email_format.json") == 0 && !printed("is damaged"));
    CHECK(server.files[kBase + "/email_format.json"] == fileText("older", "email_format.json"));
    checkNoJobLeft();

    // The daily backup of such a server: the log names the file, night after night, and the FTP
    // server still has the copy from before the damage.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    gConfig.ftpBackupDaily = true;
    putBackupOnServer(older);
    putLocalFiles("new");
    localFiles[CONTACTS_CONFIG_PATH] = contacts.substr(0, contacts.size() - 1);
    const double two = utc(2026, 1, 15, 2, 0, 0);
    setClock(two - 600);
    passUntil(two + 86400.0 + 90);
    snprintf(want, sizeof(want), "Daily backup: %u files uploaded, 1 not: contacts_config.json\n",
             (unsigned)(kBackupFileCount - 1));
    CHECK(server.ctrlConnects == 2 && timesPrinted(want) == 2);
    CHECK(server.files[kBase + "/contacts_config.json"] == fileText("older", "contacts_config.json"));
    CHECK(server.files[kBase + "/server_config.json"] == fileText("new", "server_config.json"));
    checkNoJobLeft();
  }
  gScenario.clear();
}

// ============================================================================
// A backup that nobody started leaves the FTP server's copy of a file that this server started anew
// ============================================================================
// A stored file that is damaged, or one of the clients' that was not read, is moved aside at the
// next save, and a new file is started in its place (storeMaySave()). The new file holds what came
// after: of what stood in the old one, the FTP server's copy is the last that a restore can take.
// The daily backup and the backup after a save do not send the new file over it. Backup Now does,
// and a restore that takes the file ends it too.
static void testStartedAnew() {
  const double two = utc(2026, 1, 15, 2, 0, 0);
  struct Marked {
    uint8_t store;
    const char *remoteName;
  };
  static const Marked kMarked[] = {
      {STORE_CONTACTS, "contacts_config.json"},        {STORE_CLIENT_CONFIGS, "client_config_cache.txt"},
      {STORE_CALIBRATION, "calibration_data.txt"},     {STORE_REGISTRY, "sensor_registry.json"},
      {STORE_METADATA, "client_metadata.json"},        {STORE_HISTORY_SETTINGS, "history_settings.json"},
      {STORE_PANEL_ESTIMATES, "panel_estimates.ndjson"}};
  const size_t kMarkedCount = sizeof(kMarked) / sizeof(kMarked[0]);
  std::map<std::string, std::string> older;
  for (size_t i = 0; i < kBackupFileCount; ++i) {
    older[kBackupFiles[i].remoteName] = fileText("older", kBackupFiles[i].remoteName);
  }
  char line[224];

  // The table of the backup's files and the stores: each of these files is its store's, and the
  // server's settings, the daily email's layout and the calibration log have none.
  gScenario = "the store of a file of the backup";
  resetWorld();
  size_t withStore = 0;
  for (size_t i = 0; i < kBackupFileCount; ++i) {
    const int8_t store = storeOfBackupFile(kBackupFiles[i].localPath);
    bool marked = false;
    for (size_t m = 0; m < kMarkedCount; ++m) {
      if (strcmp(kMarked[m].remoteName, kBackupFiles[i].remoteName) == 0) {
        marked = true;
        CHECK(store == (int8_t)kMarked[m].store);
      }
    }
    CHECK(marked == (store >= 0));
    withStore += store >= 0 ? 1 : 0;
  }
  CHECK(withStore == kMarkedCount && kBackupFileCount == kMarkedCount + 3);
  CHECK(storeOfBackupFile(SERVER_CONFIG_PATH) == -1 && storeOfBackupFile("/email_format.json") == -1);
  CHECK(storeOfBackupFile(CALIBRATION_LOG_PATH) == -1 && storeOfBackupFile("") == -1);
  CHECK(storeOfBackupFile("/contacts_config.json.bad") == -1 && storeOfBackupFile("/fs") == -1);

  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    for (size_t m = 0; m < kMarkedCount; ++m) {
      const std::string name = kMarked[m].remoteName;
      const uint16_t bit = (uint16_t)(1u << kMarked[m].store);
      for (int daily = 0; daily < 2; ++daily) {
        gScenario = std::string(daily ? "daily backup" : "backup after a save") + " of a server that started " + name +
                    " anew" + (useFtps ? ", FTPS" : "");
        resetWorld();
        gConfig.ftpsEnabled = useFtps;
        gConfig.ftpBackupDaily = daily != 0;
        putBackupOnServer(older);
        putLocalFiles("new");
        gStoresStartedAnew = bit;
        setClock(two - 600);
        if (daily) {
          passUntil(two + 10);
        } else {
          armFtpAutoBackup();
          backupPass();
        }
        // The FTP server has its copy of that file as before, and the new one of every other
        CHECK(server.ctrlConnects == 1);
        for (size_t i = 0; i < kBackupFileCount; ++i) {
          const std::string file = kBackupFiles[i].remoteName;
          CHECK(server.files[kBase + "/" + file] == fileText(file == name ? "older" : "new", file.c_str()));
        }
        CHECK(server.files.size() == kBackupFileCount && partFilesOnServer() == 0);
        CHECK(logged("STOR ") == kBackupFileCount - 1 && !anyStorOntoAName() && !anyDeleOfAName());
        snprintf(line, sizeof(line),
                 "Backup: %s was started anew here, so it was not sent: the FTP server keeps its copy "
                 "(Restore Now takes it, Backup Now replaces it)\n",
                 name.c_str());
        CHECK(timesPrinted(line) == 1 && strlen(line) - 1 < 160);
        CHECK(levelOf("Backup: " + name + " was started anew") == "error");
        snprintf(line, sizeof(line), "%s: %u files uploaded, 1 not: %s\n", daily ? "Daily backup" : "Backup after a save",
                 (unsigned)(kBackupFileCount - 1), name.c_str());
        CHECK(timesPrinted(line) == 1 && levelOf(daily ? "Daily backup: " : "Backup after a save: ") == "warn");
        CHECK(gStoresStartedAnew == bit && !gFtpBackupUnattended);
        checkNoJobLeft();
        CHECK(!hostDog.bitten);

        // ... and so the next one, whatever asked for it. The restore takes the older copy.
        putLocalFiles("newer");
        armFtpAutoBackup();
        backupPass();
        CHECK(server.ctrlConnects == 2 && gStoresStartedAnew == bit);
        CHECK(server.files[kBase + "/" + name] == fileText("older", name.c_str()));
        CHECK(server.files[kBase + "/server_config.json"] == fileText("newer", "server_config.json"));

        // Backup Now sends the file: whoever presses it says that this server's files are the
        // ones to keep. From then on it is backed up as any other.
        putLocalFiles("kept");
        FtpResult result = performFtpBackupDetailed();
        CHECK(result.success && result.filesProcessed == kBackupFileCount && result.filesFailed == 0);
        CHECK(gStoresStartedAnew == 0);
        checkBackupOnServer("kept", false);
        putLocalFiles("after");
        armFtpAutoBackup();
        backupPass();
        checkBackupOnServer("after", false);
        CHECK(timesPrinted("was started anew") == 2);
        checkNoJobLeft();
      }

      // Backup Now that could not send the file leaves it marked: the FTP server has its copy still.
      gScenario = "Backup Now of a server that started " + name + " anew, the upload fails" + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      putLocalFiles("new");
      gStoresStartedAnew = bit;
      server.reachable = false;
      FtpResult result = performFtpBackupDetailed();
      CHECK(!result.success && gStoresStartedAnew == bit);
      server.reachable = true;
      armFtpAutoBackup();
      backupPass();
      CHECK(server.files[kBase + "/" + name] == fileText("older", name.c_str()) && gStoresStartedAnew == bit);
      checkNoJobLeft();
      // ... and so where the FTP server takes every file but this one
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      putLocalFiles("new");
      gStoresStartedAnew = (uint16_t)(bit | 0x8000);
      server.refusesStor.insert(kBase + "/" + name + FTP_UPLOAD_PART_SUFFIX);
      result = performFtpBackupDetailed();
      CHECK(result.success && result.filesFailed == 1 && failedHas(result, name.c_str()));
      CHECK(gStoresStartedAnew == (uint16_t)(bit | 0x8000));
      CHECK(server.files[kBase + "/" + name] == fileText("older", name.c_str()));
      server.refusesStor.clear();
      result = performFtpBackupDetailed();
      CHECK(result.success && result.filesFailed == 0 && gStoresStartedAnew == 0x8000);
      checkBackupOnServer("new", false);
      checkNoJobLeft();
    }

    // Every store is marked (also bits that are no store's): the files that have no store are
    // sent, and no other.
    gScenario = useFtps ? "every file started anew, FTPS" : "every file started anew";
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(older);
    putLocalFiles("new");
    gStoresStartedAnew = 0xFFFF;
    armFtpAutoBackup();
    backupPass();
    for (size_t i = 0; i < kBackupFileCount; ++i) {
      const std::string file = kBackupFiles[i].remoteName;
      const bool sent = storeOfBackupFile(kBackupFiles[i].localPath) < 0;
      CHECK(server.files[kBase + "/" + file] == fileText(sent ? "new" : "older", file.c_str()));
    }
    CHECK(logged("STOR ") == 3 && gStoresStartedAnew == 0xFFFF);
    snprintf(line, sizeof(line), "Backup after a save: 3 files uploaded, %u not: ", (unsigned)kMarkedCount);
    CHECK(timesPrinted(line) == 1 && timesPrinted("was started anew") == kMarkedCount);
    // Backup Now takes down the marks of the files that it sent, and no other bit
    FtpResult all = performFtpBackupDetailed();
    CHECK(all.success && all.filesFailed == 0);
    uint16_t stores = 0;
    for (size_t m = 0; m < kMarkedCount; ++m) {
      stores |= (uint16_t)(1u << kMarked[m].store);
    }
    CHECK(gStoresStartedAnew == (uint16_t)(0xFFFF & ~stores));
    checkBackupOnServer("new", false);
    checkNoJobLeft();

    // The cache of the clients' configurations was started anew, and one client has reported
    // since. The FTP server's list of the clients, which a restore rebuilds the cache from, names
    // them all: it stays, as do the clients' files. Without that, the restore would know one.
    gScenario = useFtps ? "the clients' configurations started anew, FTPS" : "the clients' configurations started anew";
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(older);
    server.dirs.insert(kBase + "/clients");
    server.files[kBase + "/clients_manifest.txt"] = "dev:111\tNorth\ndev:222\tSouth\n";
    server.files[kBase + "/clients/dev_111.json"] = "{\"site\":\"North\"}";
    server.files[kBase + "/clients/dev_222.json"] = "{\"site\":\"South\"}";
    putLocalFiles("new");
    addSnapshot("dev:222", "South", "{\"site\":\"South, as reported since\"}");
    gStoresStartedAnew = (uint16_t)(1u << STORE_CLIENT_CONFIGS);
    server.log.clear();
    armFtpAutoBackup();
    backupPass();
    CHECK(server.files[kBase + "/clients_manifest.txt"] == "dev:111\tNorth\ndev:222\tSouth\n");
    CHECK(server.files[kBase + "/clients/dev_111.json"] == "{\"site\":\"North\"}");
    CHECK(server.files[kBase + "/clients/dev_222.json"] == "{\"site\":\"South\"}");
    CHECK(server.files[kBase + "/client_config_cache.txt"] == fileText("older", "client_config_cache.txt"));
    CHECK(server.files[kBase + "/contacts_config.json"] == fileText("new", "contacts_config.json"));
    CHECK(logged("STOR ") == kBackupFileCount - 1 && partFilesOnServer() == 0);
    snprintf(line, sizeof(line),
             "Backup after a save: %u files uploaded, 2 not: client_config_cache.txt, clients_manifest.txt\n",
             (unsigned)(kBackupFileCount - 1));
    CHECK(timesPrinted(line) == 1);
    CHECK(gStoresStartedAnew == (uint16_t)(1u << STORE_CLIENT_CONFIGS));
    checkNoJobLeft();
    // With no client in memory there is no list to send, and none is counted
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(older);
    putLocalFiles("new");
    gStoresStartedAnew = (uint16_t)(1u << STORE_CLIENT_CONFIGS);
    armFtpAutoBackup();
    backupPass();
    snprintf(line, sizeof(line), "Backup after a save: %u files uploaded, 1 not: client_config_cache.txt\n",
             (unsigned)(kBackupFileCount - 1));
    CHECK(timesPrinted(line) == 1);
    // Another store's mark does not hold the clients' list and files back
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(older);
    putLocalFiles("new");
    addSnapshot("dev:111", "North", "{\"site\":\"North\"}");
    addSnapshot("dev:222", "South", "{\"site\":\"South\"}");
    gStoresStartedAnew = (uint16_t)(0xFFFF & ~(1u << STORE_CLIENT_CONFIGS));
    armFtpAutoBackup();
    backupPass();
    CHECK(server.files[kBase + "/clients_manifest.txt"] == "dev:111\tNorth\ndev:222\tSouth\n");
    CHECK(server.files[kBase + "/clients/dev_111.json"] == "{\"site\":\"North\"}");
    CHECK(server.files[kBase + "/client_config_cache.txt"] == fileText("new", "client_config_cache.txt"));
    // Backup Now sends the list and the clients' files with the cache
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(older);
    server.files[kBase + "/clients_manifest.txt"] = "dev:111\tNorth\ndev:222\tSouth\n";
    putLocalFiles("new");
    addSnapshot("dev:222", "South", "{\"site\":\"South, as reported since\"}");
    gStoresStartedAnew = (uint16_t)(1u << STORE_CLIENT_CONFIGS);
    FtpResult now = performFtpBackupDetailed();
    CHECK(now.success && now.filesFailed == 0 && now.filesProcessed == kBackupFileCount + 2);
    CHECK(server.files[kBase + "/clients_manifest.txt"] == "dev:222\tSouth\n" && gStoresStartedAnew == 0);
    CHECK(server.files[kBase + "/clients/dev_222.json"] == "{\"site\":\"South, as reported since\"}");
    checkNoJobLeft();

    // A restore that takes the file has brought the FTP server's copy back: its mark goes, and the
    // mark of a file that the restore did not take stays.
    gScenario = useFtps ? "a restore after a file was started anew, FTPS" : "a restore after a file was started anew";
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    std::map<std::string, std::string> backup = older;
    backup["calibration_data.txt"] = std::string("cal", 3) + std::string(1, '\0') + "ibration\n";  // no restore takes it
    putBackupOnServer(backup);
    putLocalFiles("new");
    const uint16_t contactsBit = (uint16_t)(1u << STORE_CONTACTS), calibrationBit = (uint16_t)(1u << STORE_CALIBRATION);
    const uint16_t settingsBit = (uint16_t)(1u << STORE_HISTORY_SETTINGS), cacheBit = (uint16_t)(1u << STORE_CLIENT_CONFIGS);
    gStoresStartedAnew = contactsBit | calibrationBit | settingsBit | cacheBit;
    FtpResult restored = performFtpRestoreDetailed();
    CHECK(restored.success && restored.filesFailed == 1 && failedHas(restored, "calibration_data.txt"));
    CHECK(gStoresStartedAnew == calibrationBit);
    CHECK(localFiles[CONTACTS_CONFIG_PATH] == fileText("older", "contacts_config.json"));
    // The next backup that nobody started sends what the restore took, and not the one file
    putLocalFiles("after");
    armFtpAutoBackup();
    backupPass();
    CHECK(server.files[kBase + "/contacts_config.json"] == fileText("after", "contacts_config.json"));
    CHECK(server.files[kBase + "/calibration_data.txt"] == backup["calibration_data.txt"]);
    checkNoJobLeft();

    // The server's own contacts are damaged when the restore comes: the taking moves them aside
    // and marks the file, and the restore, which has put the FTP server's copy there, ends that.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(older);
    putLocalFiles("new");
    gStored[STORE_CONTACTS] = TANKALARM_STORED_DAMAGED;
    restored = performFtpRestoreDetailed();
    CHECK(restored.success && restored.filesFailed == 0 && gStoresStartedAnew == 0);
    CHECK(localFiles[CONTACTS_CONFIG_PATH] == fileText("older", "contacts_config.json"));
    // ... and where the FTP server's copy is none that a restore takes, the mark is left up
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    backup = older;
    backup["contacts_config.json"] = "{\"contacts\":[";
    putBackupOnServer(backup);
    putLocalFiles("new");
    gStoresStartedAnew = contactsBit;
    restored = performFtpRestoreDetailed();
    CHECK(restored.filesFailed == 1 && failedHas(restored, "contacts_config.json") && gStoresStartedAnew == contactsBit);
    checkNoJobLeft();
  }
  gScenario.clear();
}

// ============================================================================
// A file that the server's own load found damaged is sent by no backup
// ============================================================================
struct StoreFile {
  uint8_t store;
  const char *remoteName;
};
// The files of the backup that have a store, with what a person set first
static const StoreFile kStoreFiles[] = {
    {STORE_CONTACTS, "contacts_config.json"},        {STORE_CLIENT_CONFIGS, "client_config_cache.txt"},
    {STORE_CALIBRATION, "calibration_data.txt"},     {STORE_HISTORY_SETTINGS, "history_settings.json"},
    {STORE_REGISTRY, "sensor_registry.json"},        {STORE_METADATA, "client_metadata.json"},
    {STORE_PANEL_ESTIMATES, "panel_estimates.ndjson"}};
static const size_t kStoreFileCount = sizeof(kStoreFiles) / sizeof(kStoreFiles[0]);
static const size_t kPersonSetCount = 4;

static void testDamagedStoreNotSent() {
  const double two = utc(2026, 1, 15, 2, 0, 0);
  std::map<std::string, std::string> older;
  for (size_t i = 0; i < kBackupFileCount; ++i) {
    older[kBackupFiles[i].remoteName] = fileText("older", kBackupFiles[i].remoteName);
  }
  char line[224];
  static const char *const kHow[] = {"Backup Now", "backup after a save", "daily backup"};

  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    for (size_t m = 0; m < kStoreFileCount; ++m) {
      const uint8_t store = kStoreFiles[m].store;
      const std::string name = kStoreFiles[m].remoteName;
      for (int how = 0; how < 3; ++how) {
        // The file reads, and a restore would take its text: only the server's own load, which
        // knows what the file is for, found it of no use. It stands in its place until a save.
        gScenario = std::string(kHow[how]) + " of a server whose load found " + name + " damaged" + (useFtps ? ", FTPS" : "");
        resetWorld();
        gConfig.ftpsEnabled = useFtps;
        gConfig.ftpBackupDaily = how == 2;
        putBackupOnServer(older);
        putLocalFiles("new");
        gStored[store] = TANKALARM_STORED_DAMAGED;
        setClock(two - 600);
        FtpResult result;
        if (how == 0) {
          result = performFtpBackupDetailed();
          CHECK(result.success && result.filesProcessed == kBackupFileCount - 1 && result.filesFailed == 1);
          CHECK(failedHas(result, name.c_str()));
        } else if (how == 1) {
          armFtpAutoBackup();
          backupPass();
        } else {
          passUntil(two + 10);
        }
        CHECK(server.ctrlConnects == 1);
        for (size_t i = 0; i < kBackupFileCount; ++i) {
          const std::string file = kBackupFiles[i].remoteName;
          CHECK(server.files[kBase + "/" + file] == fileText(file == name ? "older" : "new", file.c_str()));
        }
        CHECK(server.files.size() == kBackupFileCount && partFilesOnServer() == 0);
        CHECK(logged("STOR ") == kBackupFileCount - 1 && !anyStorOntoAName() && !anyDeleOfAName());
        snprintf(line, sizeof(line),
                 "Backup: %s is damaged (this server could not use it) and was not sent over the FTP server's copy\n",
                 name.c_str());
        CHECK(timesPrinted(line) == 1 && strlen(line) - 1 < 160);
        CHECK(levelOf("Backup: " + name + " is damaged") == "error");
        CHECK(timesPrinted("was started anew") == 0);
        if (how != 0) {
          snprintf(line, sizeof(line), "%s: %u files uploaded, 1 not: %s\n", how == 2 ? "Daily backup" : "Backup after a save",
                   (unsigned)(kBackupFileCount - 1), name.c_str());
          CHECK(timesPrinted(line) == 1 && levelOf(how == 2 ? "Daily backup: " : "Backup after a save: ") == "warn");
        }
        // Nothing of the server's is changed by it: the file, what the load found, the marks
        CHECK(localFiles[localPathOf(name.c_str())] == fileText("new", name.c_str()));
        CHECK(gStored[store] == TANKALARM_STORED_DAMAGED && gStoresStartedAnew == 0 && putAway.empty());
        checkNoJobLeft();
        CHECK(!hostDog.bitten);

        // Once the file is one that the server uses (a restore has put the FTP server's copy
        // there and the server has read it), every backup sends it again.
        gStored[store] = TANKALARM_STORED_READ;
        putLocalFiles("read");
        if (how == 0) {
          result = performFtpBackupDetailed();
          CHECK(result.success && result.filesFailed == 0);
        } else {
          armFtpAutoBackup();
          backupPass();
        }
        checkBackupOnServer("read", false);
        CHECK(timesPrinted("is damaged") == 1);
        checkNoJobLeft();
      }

      // Damaged, and marked as started anew at an earlier time (the mark of a start, from the
      // .bad of then): the file is damaged first of all, and Backup Now, which sends nothing of
      // it, leaves the mark up.
      gScenario = "a file that is damaged and marked: " + name + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      putLocalFiles("new");
      gStored[store] = TANKALARM_STORED_DAMAGED;
      const uint16_t bit = (uint16_t)(1u << store);
      gStoresStartedAnew = bit;
      FtpResult both = performFtpBackupDetailed();
      CHECK(both.success && both.filesFailed == 1 && failedHas(both, name.c_str()) && gStoresStartedAnew == bit);
      armFtpAutoBackup();
      backupPass();
      CHECK(server.files[kBase + "/" + name] == fileText("older", name.c_str()) && gStoresStartedAnew == bit);
      CHECK(timesPrinted("is damaged (this server could not use it)") == 2 && timesPrinted("was started anew") == 0);
      CHECK(putAway.empty());
      checkNoJobLeft();
    }

    // What a load found otherwise holds no file back: nothing saved yet (a file that a restore has
    // put there since), a file that was not read (it reads now, or the backup says that it does
    // not), a file that was read.
    static const TankAlarmStored kOther[] = {TANKALARM_STORED_NONE, TANKALARM_STORED_UNREAD, TANKALARM_STORED_READ};
    for (size_t state = 0; state < 3; ++state) {
      for (int now = 0; now < 2; ++now) {
        gScenario = std::string("no file is held back for a load that was not 'damaged', state ") + (char)('0' + kOther[state]) +
                    (useFtps ? ", FTPS" : "");
        resetWorld();
        gConfig.ftpsEnabled = useFtps;
        putBackupOnServer(older);
        putLocalFiles("new");
        for (int store = 0; store < STORE_COUNT; ++store) {
          gStored[store] = kOther[state];
        }
        if (now) {
          const FtpResult result = performFtpBackupDetailed();
          CHECK(result.success && result.filesFailed == 0 && result.filesProcessed == kBackupFileCount);
        } else {
          armFtpAutoBackup();
          backupPass();
        }
        checkBackupOnServer("new", false);
        CHECK(timesPrinted("is damaged") == 0 && timesPrinted("was started anew") == 0);
        checkNoJobLeft();
      }
    }

    // Every store's file is damaged: the three files that have no store are sent, by Backup Now
    // too. The clients' list stays with the cache, whatever was held back after the cache.
    gScenario = useFtps ? "every stored file damaged, FTPS" : "every stored file damaged";
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(older);
    putLocalFiles("new");
    addSnapshot("dev:222", "South", "{\"site\":\"South\"}");
    for (int store = 0; store < STORE_COUNT; ++store) {
      gStored[store] = TANKALARM_STORED_DAMAGED;
    }
    FtpResult all = performFtpBackupDetailed();
    CHECK(all.success && all.filesProcessed == 3 && all.filesFailed == kStoreFileCount + 1);
    CHECK(failedHas(all, "clients_manifest.txt") && server.files.count(kBase + "/clients_manifest.txt") == 0);
    for (size_t i = 0; i < kBackupFileCount; ++i) {
      const std::string file = kBackupFiles[i].remoteName;
      const bool sent = storeOfBackupFile(kBackupFiles[i].localPath) < 0;
      CHECK(server.files[kBase + "/" + file] == fileText(sent ? "new" : "older", file.c_str()));
      CHECK(failedHas(all, file.c_str()) == !sent);
    }
    CHECK(logged("STOR ") == 3 && timesPrinted("is damaged (this server could not use it)") == kStoreFileCount);
    checkNoJobLeft();

    // The cache of the clients' configurations is damaged, and memory has a client all the same
    // (one that was set since, where the save could not move the damaged file aside). The list of
    // the clients and their files go by memory: they stay on the FTP server as they are, in every
    // backup, as the cache does.
    for (int how = 0; how < 2; ++how) {
      gScenario = std::string(kHow[how]) + ": the clients' configurations are damaged" + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      server.dirs.insert(kBase + "/clients");
      server.files[kBase + "/clients_manifest.txt"] = "dev:111\tNorth\ndev:222\tSouth\n";
      server.files[kBase + "/clients/dev_111.json"] = "{\"site\":\"North\"}";
      server.files[kBase + "/clients/dev_222.json"] = "{\"site\":\"South\"}";
      putLocalFiles("new");
      addSnapshot("dev:222", "South", "{\"site\":\"South, as set since\"}");
      gStored[STORE_CLIENT_CONFIGS] = TANKALARM_STORED_DAMAGED;
      if (how == 0) {
        const FtpResult result = performFtpBackupDetailed();
        CHECK(result.success && result.filesProcessed == kBackupFileCount - 1 && result.filesFailed == 2);
        CHECK(failedHas(result, "client_config_cache.txt") && failedHas(result, "clients_manifest.txt"));
      } else {
        armFtpAutoBackup();
        backupPass();
        snprintf(line, sizeof(line),
                 "Backup after a save: %u files uploaded, 2 not: client_config_cache.txt, clients_manifest.txt\n",
                 (unsigned)(kBackupFileCount - 1));
        CHECK(timesPrinted(line) == 1);
      }
      CHECK(server.files[kBase + "/clients_manifest.txt"] == "dev:111\tNorth\ndev:222\tSouth\n");
      CHECK(server.files[kBase + "/clients/dev_111.json"] == "{\"site\":\"North\"}");
      CHECK(server.files[kBase + "/clients/dev_222.json"] == "{\"site\":\"South\"}");
      CHECK(server.files[kBase + "/client_config_cache.txt"] == fileText("older", "client_config_cache.txt"));
      CHECK(server.files[kBase + "/contacts_config.json"] == fileText("new", "contacts_config.json"));
      CHECK(logged("STOR ") == kBackupFileCount - 1 && partFilesOnServer() == 0);
      checkNoJobLeft();

      // With no client in memory, as a damaged cache leaves it, there is no list to send: none is counted
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      putLocalFiles("new");
      gStored[STORE_CLIENT_CONFIGS] = TANKALARM_STORED_DAMAGED;
      if (how == 0) {
        const FtpResult result = performFtpBackupDetailed();
        CHECK(result.success && result.filesFailed == 1 && !failedHas(result, "clients_manifest.txt"));
      } else {
        armFtpAutoBackup();
        backupPass();
        snprintf(line, sizeof(line), "Backup after a save: %u files uploaded, 1 not: client_config_cache.txt\n",
                 (unsigned)(kBackupFileCount - 1));
        CHECK(timesPrinted(line) == 1);
      }

      // Another file that is damaged does not hold the clients' list and files back
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      putLocalFiles("new");
      addSnapshot("dev:111", "North", "{\"site\":\"North\"}");
      addSnapshot("dev:222", "South", "{\"site\":\"South\"}");
      for (int store = 0; store < STORE_COUNT; ++store) {
        gStored[store] = store == STORE_CLIENT_CONFIGS ? TANKALARM_STORED_READ : TANKALARM_STORED_DAMAGED;
      }
      if (how == 0) {
        (void)performFtpBackupDetailed();
      } else {
        armFtpAutoBackup();
        backupPass();
      }
      CHECK(server.files[kBase + "/clients_manifest.txt"] == "dev:111\tNorth\ndev:222\tSouth\n");
      CHECK(server.files[kBase + "/clients/dev_111.json"] == "{\"site\":\"North\"}");
      CHECK(server.files[kBase + "/clients/dev_222.json"] == "{\"site\":\"South\"}");
      CHECK(server.files[kBase + "/client_config_cache.txt"] == fileText("new", "client_config_cache.txt"));
      checkNoJobLeft();
    }

    // Backup Now with the cache marked as started anew, and the FTP server refuses the cache's
    // file: nothing was held back on purpose, so the list and the clients' files are sent, as in
    // any backup that lost one file. The mark stays with the file that was not sent.
    gScenario = useFtps ? "Backup Now, the cache's upload is refused, FTPS" : "Backup Now, the cache's upload is refused";
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(older);
    server.files[kBase + "/clients_manifest.txt"] = "dev:111\tNorth\ndev:222\tSouth\n";
    putLocalFiles("new");
    addSnapshot("dev:222", "South", "{\"site\":\"South, as set since\"}");
    const uint16_t cacheBit = (uint16_t)(1u << STORE_CLIENT_CONFIGS);
    gStoresStartedAnew = cacheBit;
    server.refusesStor.insert(kBase + "/client_config_cache.txt" + FTP_UPLOAD_PART_SUFFIX);
    const FtpResult refused = performFtpBackupDetailed();
    CHECK(refused.success && refused.filesFailed == 1 && failedHas(refused, "client_config_cache.txt"));
    CHECK(!failedHas(refused, "clients_manifest.txt") && gStoresStartedAnew == cacheBit && putAway.empty());
    CHECK(server.files[kBase + "/clients_manifest.txt"] == "dev:222\tSouth\n");
    CHECK(server.files[kBase + "/clients/dev_222.json"] == "{\"site\":\"South, as set since\"}");
    CHECK(server.files[kBase + "/client_config_cache.txt"] == fileText("older", "client_config_cache.txt"));
    checkNoJobLeft();
  }
  gScenario.clear();
}

// ============================================================================
// What a person set and the server started anew: the mark lasts over a restart
// ============================================================================
// A start of the server, as far as the marks go: memory is new, and setup() takes up what the
// folder has (loop_pins.py holds setup() to that call).
static void startAgain() {
  gStoresStartedAnew = 0;
  gFtpBackupUnattended = false;
  takeUpStoresStartedAnew();
}

// A store's file as the backup reads it: the name in the test's files.
static std::string ownFile(uint8_t store) {
  return kServerStores[store].path + 3;
}

// How often the stored files' code said this: it prints each of its lines for the USB port and
// hands it to the dashboard's log, which this test prints as well.
static unsigned timesSaid(const std::string &what) {
  const unsigned printed = timesPrinted(what);
  CHECK(printed % 2 == 0);
  return printed / 2;
}

// The line of a start that took a mark up.
static std::string takenUpLine(uint8_t store) {
  return std::string("Stored ") + kServerStores[store].name +
         " file was started anew before this start: no automatic backup sends it until Backup Now or Restore Now\n";
}

// The line of a .bad that could not be put away.
static std::string notPutAwayLine(uint8_t store) {
  return std::string("Stored ") + kServerStores[store].name +
         " file: its .bad could not be put away, so after a restart no automatic backup sends the file until Backup Now\n";
}

static void testStartedAnewOverRestart() {
  const double two = utc(2026, 1, 15, 2, 0, 0);
  std::map<std::string, std::string> older;
  for (size_t i = 0; i < kBackupFileCount; ++i) {
    older[kBackupFiles[i].remoteName] = fileText("older", kBackupFiles[i].remoteName);
  }
  uint16_t personSet = 0;
  for (size_t m = 0; m < kPersonSetCount; ++m) {
    personSet |= (uint16_t)(1u << kStoreFiles[m].store);
  }

  // Which stores hold what a person set: the four, as the sketch's table has them
  gScenario = "the stores that a person set";
  for (size_t m = 0; m < kStoreFileCount; ++m) {
    CHECK(kServerStores[kStoreFiles[m].store].refilled == (m >= kPersonSetCount));
  }

  // What a start takes up: a .bad beside a file that a person set, and nothing else. Not the
  // .unread or the .bad of a file that the clients fill again, not a .bad that was put away, not
  // a save that was cut (.tmp).
  static const char *const kBeside[] = {".bad", ".unread", ".bad.old", ".bad.tmp", ".tmp", ".bad2", ".ba"};
  for (size_t m = 0; m < kStoreFileCount; ++m) {
    const uint8_t store = kStoreFiles[m].store;
    const uint16_t bit = (uint16_t)(1u << store);
    for (size_t b = 0; b < sizeof(kBeside) / sizeof(kBeside[0]); ++b) {
      for (int withFile = 0; withFile < 2; ++withFile) {
        gScenario = std::string("a start with ") + kStoreFiles[m].remoteName + kBeside[b] + (withFile ? "" : ", and no file of that name");
        resetWorld();
        if (withFile) {
          putLocalFiles("new");
        }
        localFiles[ownFile(store) + kBeside[b]] = "what was moved aside";
        const std::map<std::string, std::string> before = localFiles;
        gStoresStartedAnew = 0xFFFF;  // (memory is new at a start: the test's own startAgain() makes it so)
        startAgain();
        const bool taken = m < kPersonSetCount && b == 0;
        CHECK(gStoresStartedAnew == (taken ? bit : 0));
        CHECK(timesSaid(takenUpLine(store)) == (taken ? 1u : 0u) && timesSaid("was started anew before this start") == (taken ? 1u : 0u));
        CHECK(takenUpLine(store).size() - 1 < 160);
        CHECK(!taken || levelOf("Stored ", "storage") == "warn");
        CHECK(dashboardLog.size() == (taken ? 1u : 0u));
        // One look whose answer is not used, and one for each of the four files: nothing is changed
        CHECK(pathLooks == 1 + kPersonSetCount && localFiles == before && putAway.empty());
      }
    }
  }
  gScenario = "a start with nothing moved aside";
  resetWorld();
  putLocalFiles("new");
  startAgain();
  CHECK(gStoresStartedAnew == 0 && dashboardLog.empty() && pathLooks == 1 + kPersonSetCount);
  gScenario = "a start with every file moved aside";
  resetWorld();
  putLocalFiles("new");
  for (size_t m = 0; m < kStoreFileCount; ++m) {
    localFiles[ownFile(kStoreFiles[m].store) + ".bad"] = "damaged";
    localFiles[ownFile(kStoreFiles[m].store) + ".unread"] = "not read";
  }
  startAgain();
  CHECK(gStoresStartedAnew == personSet && dashboardLog.size() == kPersonSetCount);
  for (size_t m = 0; m < kStoreFileCount; ++m) {
    CHECK(timesSaid(takenUpLine(kStoreFiles[m].store)) == (m < kPersonSetCount ? 1u : 0u));
  }

  // A server that makes no backups (FTP is off) takes the marks up and says nothing: there is
  // nothing that anyone could do about the line, which would come at every start. Once FTP is
  // turned on, a backup that nobody started passes the file over and says so itself, and Backup
  // Now ends the mark as ever.
  for (size_t m = 0; m < kPersonSetCount; ++m) {
    const uint8_t store = kStoreFiles[m].store;
    const std::string name = kStoreFiles[m].remoteName;
    const uint16_t bit = (uint16_t)(1u << store);
    gScenario = "a start without FTP, and " + name + " was started anew before it";
    resetWorld();
    putBackupOnServer(older);
    putLocalFiles("new");
    localFiles[ownFile(store) + ".bad"] = "what was moved aside";
    gConfig.ftpEnabled = false;
    for (int start = 0; start < 3; ++start) {
      startAgain();
      CHECK(gStoresStartedAnew == bit && dashboardLog.empty() && Serial.printed.empty());
    }
    CHECK(putAway.empty() && localFiles.count(ownFile(store) + ".bad") == 1);
    gConfig.ftpEnabled = true;  // set on the settings page, in this run of the server
    armFtpAutoBackup();
    backupPass();
    CHECK(gStoresStartedAnew == bit && timesPrinted("Backup: " + name + " was started anew here") == 1);
    CHECK(server.files[kBase + "/" + name] == fileText("older", name.c_str()));
    CHECK(!printed("was started anew before this start"));
    // The next start has FTP on, and says it
    startAgain();
    CHECK(gStoresStartedAnew == bit && timesSaid(takenUpLine(store)) == 1);
    const FtpResult sent = performFtpBackupDetailed();
    CHECK(sent.success && sent.filesFailed == 0 && gStoresStartedAnew == 0 && putAway.size() == 1);
    CHECK(server.files[kBase + "/" + name] == fileText("new", name.c_str()));
    startAgain();
    CHECK(gStoresStartedAnew == 0 && timesSaid(takenUpLine(store)) == 1);
    checkNoJobLeft();
  }

  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;
    for (size_t m = 0; m < kStoreFileCount; ++m) {
      const uint8_t store = kStoreFiles[m].store;
      const std::string name = kStoreFiles[m].remoteName;
      const std::string own = ownFile(store);
      const uint16_t bit = (uint16_t)(1u << store);
      const bool aPersonSetIt = m < kPersonSetCount;
      for (int daily = 0; daily < 2; ++daily) {
        for (int restore = 0; restore < 2; ++restore) {
          gScenario = std::string(daily ? "daily backup" : "backup after a save") + ", restarts and " +
                      (restore ? "a restore" : "Backup Now") + " after " + name + " was started anew" + (useFtps ? ", FTPS" : "");
          resetWorld();
          gConfig.ftpsEnabled = useFtps;
          gConfig.ftpBackupDaily = daily != 0;
          putBackupOnServer(older);
          putLocalFiles("damaged");
          const std::string damaged = localFiles[own];
          // The load finds the file of no use, and the first save moves it aside and starts a
          // new one (the test's storeMaySave(), which does what the sketch's does).
          gStored[store] = TANKALARM_STORED_DAMAGED;
          CHECK(storeMaySave(store));
          CHECK(gStoresStartedAnew == bit && gStored[store] == TANKALARM_STORED_NONE);
          CHECK(localFiles.count(own) == 0 && localFiles[own + ".bad"] == damaged);
          putLocalFiles("new");
          gStored[store] = TANKALARM_STORED_READ;
          setClock(two - 600);
          if (daily) {
            passUntil(two + 10);
          } else {
            armFtpAutoBackup();
            backupPass();
          }
          CHECK(server.files[kBase + "/" + name] == fileText("older", name.c_str()));
          CHECK(server.files[kBase + "/server_config.json"] == fileText("new", "server_config.json"));
          CHECK(timesPrinted("was started anew here") == 1);

          // The server restarts. What a person set is still not sent by a backup that nobody
          // started: the .bad says so. What the clients fill again is sent.
          startAgain();
          CHECK(gStoresStartedAnew == (aPersonSetIt ? bit : 0));
          CHECK(timesSaid(takenUpLine(store)) == (aPersonSetIt ? 1u : 0u));
          putLocalFiles("later");
          armFtpAutoBackup();
          backupPass();
          CHECK(server.files[kBase + "/" + name] == fileText(aPersonSetIt ? "older" : "later", name.c_str()));
          CHECK(server.files[kBase + "/server_config.json"] == fileText("later", "server_config.json"));
          CHECK(timesPrinted("was started anew here") == (aPersonSetIt ? 2u : 1u));
          // ... and after one more restart, and a day
          startAgain();
          gConfig.ftpBackupDaily = true;
          setClock(two + 86400.0 - 600);
          passUntil(two + 86400.0 + 10);
          CHECK(server.files[kBase + "/" + name] == fileText(aPersonSetIt ? "older" : "later", name.c_str()));
          // No backup that nobody started has touched what was moved aside
          CHECK(putAway.empty() && localFiles[own + ".bad"] == damaged && localFiles.count(own + ".bad.old") == 0);
          CHECK(gStoresStartedAnew == (aPersonSetIt ? bit : 0));

          // A person's word: Backup Now sends the new file, or a restore takes the FTP server's
          // copy. The mark goes, and with it the .bad of what a person set, which is kept as
          // .bad.old: the next start takes no mark up.
          dashboardLog.clear();
          if (restore) {
            const FtpResult result = performFtpRestoreDetailed();
            CHECK(result.success && !failedHas(result, name.c_str()));
          } else {
            putLocalFiles("kept");
            const FtpResult result = performFtpBackupDetailed();
            CHECK(result.success && result.filesFailed == 0);
            CHECK(server.files[kBase + "/" + name] == fileText("kept", name.c_str()));
          }
          CHECK(gStoresStartedAnew == 0);
          if (aPersonSetIt) {
            CHECK(putAway.size() == 1 && putAway[0] == own + ".bad .old");
            CHECK(localFiles.count(own + ".bad") == 0 && localFiles[own + ".bad.old"] == damaged);
          } else {
            CHECK(putAway.empty() && localFiles[own + ".bad"] == damaged);
          }
          CHECK(timesSaid("could not be put away") == 0);
          startAgain();
          CHECK(gStoresStartedAnew == 0 && timesSaid("was started anew before this start") == (aPersonSetIt ? 2u : 0u));
          putLocalFiles("after");
          armFtpAutoBackup();
          backupPass();
          checkBackupOnServer("after", false);
          checkNoJobLeft();
          CHECK(!hostDog.bitten);
        }
      }
    }

    // The .bad cannot be put away. The person's word holds for this run of the server: the mark
    // is down, and the log says what the next start will do. That start takes the mark up again,
    // and the next Backup Now ends it for good.
    for (size_t m = 0; m < kPersonSetCount; ++m) {
      const uint8_t store = kStoreFiles[m].store;
      const std::string name = kStoreFiles[m].remoteName;
      const std::string own = ownFile(store);
      const uint16_t bit = (uint16_t)(1u << store);
      for (int restore = 0; restore < 2; ++restore) {
        gScenario = std::string(restore ? "a restore" : "Backup Now") + ", the .bad of " + name + " cannot be put away" +
                    (useFtps ? ", FTPS" : "");
        resetWorld();
        gConfig.ftpsEnabled = useFtps;
        putBackupOnServer(older);
        putLocalFiles("new");
        localFiles[own + ".bad"] = "damaged";
        startAgain();
        CHECK(gStoresStartedAnew == bit);
        localAsideFailsAt = own + ".bad";
        const FtpResult result = restore ? performFtpRestoreDetailed() : performFtpBackupDetailed();
        CHECK(result.success && !failedHas(result, name.c_str()));
        CHECK(gStoresStartedAnew == 0 && putAway.size() == 1 && localFiles[own + ".bad"] == "damaged");
        CHECK(localFiles.count(own + ".bad.old") == 0);
        CHECK(timesSaid(notPutAwayLine(store)) == 1 && timesSaid("could not be put away") == 1);
        CHECK(notPutAwayLine(store).size() - 1 < 160 && levelOf("Stored " + std::string(kServerStores[store].name) + " file: its .bad", "storage") == "warn");
        // In this run the automatic backups send the file
        putLocalFiles("sent");
        armFtpAutoBackup();
        backupPass();
        CHECK(server.files[kBase + "/" + name] == fileText("sent", name.c_str()));
        CHECK(putAway.size() == 1);  // (a backup that nobody started does not try it again)
        // After a restart they do not, until Backup Now, which can put the .bad away this time
        startAgain();
        CHECK(gStoresStartedAnew == bit);
        putLocalFiles("held");
        armFtpAutoBackup();
        backupPass();
        CHECK(server.files[kBase + "/" + name] == fileText("sent", name.c_str()));
        localAsideFailsAt.clear();
        const FtpResult again = performFtpBackupDetailed();
        CHECK(again.success && again.filesFailed == 0 && gStoresStartedAnew == 0);
        CHECK(localFiles.count(own + ".bad") == 0 && localFiles[own + ".bad.old"] == "damaged");
        CHECK(timesSaid("could not be put away") == 1);
        startAgain();
        CHECK(gStoresStartedAnew == 0);
        checkNoJobLeft();
      }

      // Backup Now that could not send the file settles nothing: the .bad stays, for this run
      // and for the next start. So where the FTP server is not reached at all.
      gScenario = "Backup Now cannot send " + name + ", which was started anew before this start" + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      putLocalFiles("new");
      localFiles[own + ".bad"] = "damaged";
      startAgain();
      server.refusesStor.insert(kBase + "/" + name + FTP_UPLOAD_PART_SUFFIX);
      FtpResult result = performFtpBackupDetailed();
      CHECK(result.success && result.filesFailed == 1 && failedHas(result, name.c_str()));
      CHECK(gStoresStartedAnew == bit && putAway.empty() && localFiles[own + ".bad"] == "damaged");
      server.refusesStor.clear();
      server.reachable = false;
      result = performFtpBackupDetailed();
      CHECK(!result.success && gStoresStartedAnew == bit && putAway.empty());
      result = performFtpRestoreDetailed();
      CHECK(!result.success && gStoresStartedAnew == bit && putAway.empty());
      server.reachable = true;
      startAgain();
      CHECK(gStoresStartedAnew == bit);
      checkNoJobLeft();

      // A restore that does not take the file (the FTP server's copy is none that it takes)
      // settles nothing either
      gScenario = "a restore does not take " + name + ", which was started anew before this start" + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      std::map<std::string, std::string> backup = older;
      backup[name] = std::string("cut", 3) + std::string(1, '\0');
      putBackupOnServer(backup);
      putLocalFiles("new");
      localFiles[own + ".bad"] = "damaged";
      startAgain();
      result = performFtpRestoreDetailed();
      CHECK(result.success && failedHas(result, name.c_str()));
      CHECK(gStoresStartedAnew == bit && putAway.empty() && localFiles[own + ".bad"] == "damaged");
      checkNoJobLeft();

      // The mark is up in memory and there is no .bad (the damaged file was gone when the save
      // came to move it): Backup Now ends it, and has nothing to put away and nothing to say
      gScenario = "a mark without a .bad: " + name + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      putLocalFiles("new");
      gStoresStartedAnew = bit;
      const std::map<std::string, std::string> files = localFiles;
      result = performFtpBackupDetailed();
      CHECK(result.success && result.filesFailed == 0 && gStoresStartedAnew == 0 && localFiles == files);
      CHECK(timesSaid("could not be put away") == 0 && dashboardLog.empty());
      startAgain();
      CHECK(gStoresStartedAnew == 0);

      // An older .bad.old gives way to the newer .bad: one is kept
      gScenario = "a second time: " + name + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      putLocalFiles("new");
      localFiles[own + ".bad"] = "damaged the second time";
      localFiles[own + ".bad.old"] = "damaged the first time";
      startAgain();
      CHECK(gStoresStartedAnew == bit);
      result = performFtpBackupDetailed();
      CHECK(result.success && gStoresStartedAnew == 0);
      CHECK(localFiles.count(own + ".bad") == 0 && localFiles[own + ".bad.old"] == "damaged the second time");
      checkNoJobLeft();
    }

    // Every file that a person set was started anew before this start, and the FTP server
    // refuses one of them: Backup Now settles the three that it sent, and not that one, nor a
    // file that the clients fill again (which has nothing to put away).
    for (size_t refusedOne = 0; refusedOne < kPersonSetCount; ++refusedOne) {
      gScenario = std::string("Backup Now sends all but ") + kStoreFiles[refusedOne].remoteName + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      putLocalFiles("new");
      for (size_t m = 0; m < kStoreFileCount; ++m) {
        localFiles[ownFile(kStoreFiles[m].store) + ".bad"] = std::string("damaged ") + kStoreFiles[m].remoteName;
      }
      startAgain();
      CHECK(gStoresStartedAnew == personSet);
      gStoresStartedAnew = 0xFFFF;  // ... and the others in this run
      server.refusesStor.insert(kBase + "/" + kStoreFiles[refusedOne].remoteName + FTP_UPLOAD_PART_SUFFIX);
      const FtpResult result = performFtpBackupDetailed();
      CHECK(result.success && result.filesFailed == 1);
      uint16_t stores = 0;
      for (size_t m = 0; m < kStoreFileCount; ++m) {
        stores |= (uint16_t)(1u << kStoreFiles[m].store);
      }
      const uint16_t refusedBit = (uint16_t)(1u << kStoreFiles[refusedOne].store);
      CHECK(gStoresStartedAnew == (uint16_t)((0xFFFF & ~stores) | refusedBit));
      CHECK(putAway.size() == kPersonSetCount - 1);
      for (size_t m = 0; m < kStoreFileCount; ++m) {
        const std::string own = ownFile(kStoreFiles[m].store);
        const bool settled = m < kPersonSetCount && m != refusedOne;
        CHECK(localFiles.count(own + ".bad") == (settled ? 0u : 1u));
        CHECK(localFiles.count(own + ".bad.old") == (settled ? 1u : 0u));
        CHECK(!settled || localFiles[own + ".bad.old"] == std::string("damaged ") + kStoreFiles[m].remoteName);
      }
      startAgain();
      CHECK(gStoresStartedAnew == refusedBit);
      checkNoJobLeft();
    }
  }
  gScenario.clear();
}

// ============================================================================
// A file that was started anew and that no backup can send, and the clients' list
// ============================================================================
// A backup sends no file of more than FTP_MAX_FILE_BYTES bytes. The cache of the client
// configurations of a server with many clients is such a file: the clients' list and files, which
// are sent from memory, carry what it holds. Backup Now ends the mark of a file that it sent. If
// that were all, the mark of a file that is too large could not be ended, and the backups that
// nobody started would pass the clients' list and files over for good. So Backup Now ends the
// mark of a file that is too large as well, and a restore that rebuilt the cache from the FTP
// server's list ends the cache's. A file that is not there, is empty, or could not be read keeps
// its mark. And a cache that a restore would refuse holds the clients' list and files back as a
// cache that the load found damaged does.
static void testMarkOfWhatIsNotSent() {
  std::map<std::string, std::string> older;
  for (size_t i = 0; i < kBackupFileCount; ++i) {
    older[kBackupFiles[i].remoteName] = fileText("older", kBackupFiles[i].remoteName);
  }
  char line[224];
  static const char *const kHow[] = {"Backup Now", "backup after a save", "daily backup"};
  const double two = utc(2026, 1, 15, 2, 0, 0);
  const std::string tooLarge(FTP_MAX_FILE_BYTES + 1, 'x');
  const std::string kList = "dev:111\tNorth\ndev:222\tSouth\n";
  const uint16_t cacheBit = (uint16_t)(1u << STORE_CLIENT_CONFIGS);
  const std::string cacheOwn = ownFile(STORE_CLIENT_CONFIGS);

  for (int ftps = 0; ftps < 2; ++ftps) {
    const bool useFtps = ftps != 0;

    // ---- A cache that a restore would refuse: the clients' list and files stay, in every backup
    for (int how = 0; how < 3; ++how) {
      gScenario = std::string(kHow[how]) + ": the cache of the client configurations has a 0 byte" + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      gConfig.ftpBackupDaily = how == 2;
      putBackupOnServer(older);
      server.dirs.insert(kBase + "/clients");
      server.files[kBase + "/clients_manifest.txt"] = kList;
      server.files[kBase + "/clients/dev_111.json"] = "{\"site\":\"North\"}";
      server.files[kBase + "/clients/dev_222.json"] = "{\"site\":\"South\"}";
      putLocalFiles("new");
      // The line of one client has a 0 byte in it, and memory holds that line as the load read
      // it: up to the byte.
      localFiles[cacheOwn] = std::string("dev:222\t{\"site\":\"So") + std::string(1, '\0') + "uth\"}\n";
      addSnapshot("dev:222", "", "{\"site\":\"So");
      const std::map<std::string, std::string> before = localFiles;
      setClock(two - 600);
      if (how == 0) {
        const FtpResult result = performFtpBackupDetailed();
        CHECK(result.success && result.filesProcessed == kBackupFileCount - 1 && result.filesFailed == 2);
        CHECK(strcmp(result.failedFiles, "client_config_cache.txt, clients_manifest.txt") == 0);
      } else {
        if (how == 1) {
          armFtpAutoBackup();
          backupPass();
        } else {
          passUntil(two + 10);
        }
        snprintf(line, sizeof(line), "%s: %u files uploaded, 2 not: client_config_cache.txt, clients_manifest.txt\n",
                 how == 2 ? "Daily backup" : "Backup after a save", (unsigned)(kBackupFileCount - 1));
        CHECK(timesPrinted(line) == 1);
      }
      CHECK(server.ctrlConnects == 1);
      CHECK(server.files[kBase + "/clients_manifest.txt"] == kList);
      CHECK(server.files[kBase + "/clients/dev_111.json"] == "{\"site\":\"North\"}");
      CHECK(server.files[kBase + "/clients/dev_222.json"] == "{\"site\":\"South\"}");
      CHECK(server.files[kBase + "/client_config_cache.txt"] == fileText("older", "client_config_cache.txt"));
      CHECK(server.files[kBase + "/contacts_config.json"] == fileText("new", "contacts_config.json"));
      CHECK(logged("STOR ") == kBackupFileCount - 1 && partFilesOnServer() == 0);
      CHECK(timesPrinted("Backup: client_config_cache.txt is damaged (a 0 byte in the file) and was not sent over the "
                         "FTP server's copy\n") == 1);
      CHECK(localFiles == before && gStoresStartedAnew == 0 && putAway.empty());
      checkNoJobLeft();

      // With no client in memory there is no list to send, and none is counted
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      gConfig.ftpBackupDaily = how == 2;
      putBackupOnServer(older);
      putLocalFiles("new");
      localFiles[cacheOwn] = std::string("dev:222\t{\"site\":\"So") + std::string(1, '\0') + "uth\"}\n";
      setClock(two - 600);
      if (how == 0) {
        const FtpResult result = performFtpBackupDetailed();
        CHECK(result.success && result.filesFailed == 1 && strcmp(result.failedFiles, "client_config_cache.txt") == 0);
      } else {
        if (how == 1) {
          armFtpAutoBackup();
          backupPass();
        } else {
          passUntil(two + 10);
        }
        snprintf(line, sizeof(line), "%s: %u files uploaded, 1 not: client_config_cache.txt\n",
                 how == 2 ? "Daily backup" : "Backup after a save", (unsigned)(kBackupFileCount - 1));
        CHECK(timesPrinted(line) == 1);
      }

      // Another file that a restore would refuse holds the clients' list and files back no more
      // than it did: each of the files that the check reads, one at a time.
      for (size_t i = 0; i < kBackupFileCount; ++i) {
        if (strcmp(kBackupFiles[i].remoteName, "client_config_cache.txt") == 0) {
          continue;
        }
        resetWorld();
        gConfig.ftpsEnabled = useFtps;
        gConfig.ftpBackupDaily = how == 2;
        putBackupOnServer(older);
        putLocalFiles("new");
        localFiles[kBackupFiles[i].localPath] = std::string("{\"cut\":", 7) + std::string(1, '\0');
        addSnapshot("dev:111", "North", "{\"site\":\"North\"}");
        addSnapshot("dev:222", "South", "{\"site\":\"South\"}");
        setClock(two - 600);
        if (how == 0) {
          const FtpResult result = performFtpBackupDetailed();
          CHECK(result.filesFailed == 1 && strcmp(result.failedFiles, kBackupFiles[i].remoteName) == 0);
        } else if (how == 1) {
          armFtpAutoBackup();
          backupPass();
        } else {
          passUntil(two + 10);
        }
        CHECK(server.files[kBase + "/clients_manifest.txt"] == kList);
        CHECK(server.files[kBase + "/clients/dev_111.json"] == "{\"site\":\"North\"}");
        CHECK(server.files[kBase + "/clients/dev_222.json"] == "{\"site\":\"South\"}");
        CHECK(server.files[kBase + "/client_config_cache.txt"] == fileText("new", "client_config_cache.txt"));
        checkNoJobLeft();
      }
    }
    // The cache is held back, and a file that the backup comes to after it is one that a restore
    // would refuse: the list and the clients' files stay all the same. So with a cache that has a
    // 0 byte, with one that the load found damaged, and with one that was started anew.
    for (int why = 0; why < 3; ++why) {
      static const char *const kWhy[] = {"has a 0 byte", "was found damaged by the load", "was started anew"};
      gScenario = std::string("the cache ") + kWhy[why] + ", and a later file has a 0 byte" + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      server.dirs.insert(kBase + "/clients");
      server.files[kBase + "/clients_manifest.txt"] = kList;
      server.files[kBase + "/clients/dev_111.json"] = "{\"site\":\"North\"}";
      server.files[kBase + "/clients/dev_222.json"] = "{\"site\":\"South\"}";
      putLocalFiles("new");
      addSnapshot("dev:222", "South", "{\"site\":\"South, as set since\"}");
      if (why == 0) {
        localFiles[cacheOwn] = std::string("dev:222\t{\"site\":\"So") + std::string(1, '\0') + "uth\"}\n";
      } else if (why == 1) {
        gStored[STORE_CLIENT_CONFIGS] = TANKALARM_STORED_DAMAGED;
      } else {
        gStoresStartedAnew = cacheBit;
      }
      localFiles["/calibration_data.txt"] = std::string("cal", 3) + std::string(1, '\0') + "ibration\n";
      localFiles["/history_settings.json"] = "{\"hotDays\":";
      armFtpAutoBackup();
      backupPass();
      snprintf(line, sizeof(line),
               "Backup after a save: %u files uploaded, 4 not: client_config_cache.txt, calibration_data.txt, "
               "history_settings.json, clients_manifest.txt\n",
               (unsigned)(kBackupFileCount - 3));
      CHECK(timesPrinted(line) == 1);
      CHECK(server.files[kBase + "/clients_manifest.txt"] == kList);
      CHECK(server.files[kBase + "/clients/dev_222.json"] == "{\"site\":\"South\"}");
      CHECK(server.files[kBase + "/client_config_cache.txt"] == fileText("older", "client_config_cache.txt"));
      CHECK(logged("STOR ") == kBackupFileCount - 3);
      checkNoJobLeft();
    }
    // Backup Now of a cache that was started anew and has a 0 byte: nothing of the clients' is
    // sent, and the mark stays.
    gScenario = useFtps ? "Backup Now: the cache started anew has a 0 byte, FTPS" : "Backup Now: the cache started anew has a 0 byte";
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(older);
    server.files[kBase + "/clients_manifest.txt"] = kList;
    putLocalFiles("new");
    localFiles[cacheOwn] = std::string("dev:222\t{\"site\":\"So") + std::string(1, '\0') + "uth\"}\n";
    localFiles[cacheOwn + ".bad"] = "what was moved aside";
    addSnapshot("dev:222", "", "{\"site\":\"So");
    gStoresStartedAnew = cacheBit;
    {
      const FtpResult result = performFtpBackupDetailed();
      CHECK(result.success && result.filesFailed == 2 && failedHas(result, "clients_manifest.txt"));
      CHECK(gStoresStartedAnew == cacheBit && putAway.empty());
      CHECK(server.files[kBase + "/clients_manifest.txt"] == kList && localFiles.count(cacheOwn + ".bad") == 1);
    }
    checkNoJobLeft();

    // ---- A file that was started anew and is too large for a backup to send
    for (size_t m = 0; m < kStoreFileCount; ++m) {
      const uint8_t store = kStoreFiles[m].store;
      const std::string name = kStoreFiles[m].remoteName;
      const std::string own = ownFile(store);
      const uint16_t bit = (uint16_t)(1u << store);
      const bool aPersonSetIt = m < kPersonSetCount;
      const bool required = name == "history_settings.json";  // a backup without it counts it as failed
      gScenario = name + " was started anew and is too large for a backup" + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      gConfig.ftpBackupDaily = true;
      putBackupOnServer(older);
      putLocalFiles("new");
      localFiles[own] = tooLarge;
      localFiles[own + ".bad"] = "what was moved aside";
      gStoresStartedAnew = (uint16_t)(bit | 0x8000);
      // The backups that nobody started pass it over as one that was started anew, and say so
      setClock(two - 600);
      passUntil(two + 10);
      armFtpAutoBackup();
      backupPass();
      CHECK(server.ctrlConnects == 2 && gStoresStartedAnew == (uint16_t)(bit | 0x8000) && putAway.empty());
      CHECK(server.files[kBase + "/" + name] == fileText("older", name.c_str()));
      snprintf(line, sizeof(line), "Backup: %s was started anew here, so it was not sent", name.c_str());
      CHECK(timesPrinted(line) == 2);
      snprintf(line, sizeof(line), "Daily backup: %u files uploaded, 1 not: %s\n", (unsigned)(kBackupFileCount - 1), name.c_str());
      CHECK(timesPrinted(line) == 1);
      // Backup Now cannot send it either. Its word ends the mark all the same, and the .bad of
      // what a person set is put away: no other bit goes.
      Serial.printed.clear();
      FtpResult result = performFtpBackupDetailed();
      CHECK(result.success && result.filesProcessed == kBackupFileCount - 1);
      CHECK(result.filesFailed == (required ? 1 : 0) && failedHas(result, name.c_str()) == required);
      CHECK(server.files[kBase + "/" + name] == fileText("older", name.c_str()));
      CHECK(gStoresStartedAnew == 0x8000);
      if (aPersonSetIt) {
        CHECK(putAway.size() == 1 && putAway[0] == own + ".bad .old");
        CHECK(localFiles.count(own + ".bad") == 0 && localFiles[own + ".bad.old"] == "what was moved aside");
      } else {
        CHECK(putAway.empty() && localFiles[own + ".bad"] == "what was moved aside");
      }
      CHECK(timesPrinted("was started anew") == 0 && timesPrinted("could not be put away") == 0);
      CHECK(localFiles[own] == tooLarge);
      // From then on the file is one that is too large, as before: passed over without a word in
      // the log, by the backups that nobody started too. A start takes no mark up.
      Serial.printed.clear();
      armFtpAutoBackup();
      backupPass();
      CHECK(timesPrinted("was started anew") == 0 && gStoresStartedAnew == 0x8000);
      snprintf(line, sizeof(line), "Backup after a save: %u files uploaded", (unsigned)(kBackupFileCount - 1));
      CHECK(timesPrinted(line) == 1);
      CHECK(timesPrinted(std::string(line) + ", 1 not: " + name + "\n") == (required ? 1u : 0u));
      dashboardLog.clear();
      startAgain();
      CHECK(gStoresStartedAnew == 0 && dashboardLog.empty());
      checkNoJobLeft();

      // One byte less and it is sent (where a restore takes such a text: not a .json file of x)
      if (name == "client_config_cache.txt" || name == "calibration_data.txt") {
        const std::string fits(FTP_MAX_FILE_BYTES, 'x');
        resetWorld();
        gConfig.ftpsEnabled = useFtps;
        putBackupOnServer(older);
        putLocalFiles("new");
        localFiles[own] = fits;
        localFiles[own + ".bad"] = "what was moved aside";
        gStoresStartedAnew = bit;
        result = performFtpBackupDetailed();
        CHECK(result.success && result.filesFailed == 0 && result.filesProcessed == kBackupFileCount);
        CHECK(server.files[kBase + "/" + name] == fits && gStoresStartedAnew == 0 && putAway.size() == 1);
        checkNoJobLeft();
      }

      // A file that is not there, one that is empty and one that could not be read keep their
      // marks through Backup Now: this server holds nothing of them to keep, or cannot tell.
      for (int what = 0; what < 3; ++what) {
        static const char *const kWhat[] = {"is not there", "is empty", "cannot be read"};
        gScenario = "Backup Now: " + name + " was started anew and " + kWhat[what] + (useFtps ? ", FTPS" : "");
        resetWorld();
        gConfig.ftpsEnabled = useFtps;
        putBackupOnServer(older);
        putLocalFiles("new");
        localFiles[own + ".bad"] = "what was moved aside";
        if (what == 0) {
          localFiles.erase(own);
        } else if (what == 1) {
          localFiles[own] = "";
        } else {
          localUnreadable.insert(own);
        }
        gStoresStartedAnew = bit;
        result = performFtpBackupDetailed();
        CHECK(result.success && result.filesProcessed == kBackupFileCount - 1);
        CHECK(result.filesFailed == ((what == 0 && !required) ? 0 : 1));
        CHECK(gStoresStartedAnew == bit && putAway.empty() && localFiles.count(own + ".bad") == 1);
        CHECK(server.files[kBase + "/" + name] == fileText("older", name.c_str()));
        checkNoJobLeft();
      }

      // A file that is too large and was not started anew: nothing is put away for it, and no
      // mark of another file goes.
      gScenario = "Backup Now: " + name + " is too large, and was not started anew" + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      putLocalFiles("new");
      localFiles[own] = tooLarge;
      localFiles[own + ".bad"] = "of another time";
      gStoresStartedAnew = 0x8000;
      result = performFtpBackupDetailed();
      CHECK(result.success && gStoresStartedAnew == 0x8000 && putAway.empty());
      CHECK(localFiles[own + ".bad"] == "of another time");
      checkNoJobLeft();
    }

    // ---- The server with many clients: the cache is too large, the list and the files carry it
    gScenario = useFtps ? "a cache too large for a backup, started anew, FTPS" : "a cache too large for a backup, started anew";
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(older);
    server.files.erase(kBase + "/client_config_cache.txt");  // no backup ever held it
    server.dirs.insert(kBase + "/clients");
    server.files[kBase + "/clients_manifest.txt"] = kList;
    server.files[kBase + "/clients/dev_111.json"] = "{\"site\":\"North\"}";
    server.files[kBase + "/clients/dev_222.json"] = "{\"site\":\"South\"}";
    putLocalFiles("new");
    localFiles[cacheOwn] = tooLarge;
    localFiles[cacheOwn + ".bad"] = "what was moved aside";
    addSnapshot("dev:222", "South", "{\"site\":\"South, as set since\"}");
    gStoresStartedAnew = cacheBit;
    // A backup that nobody started: the list and the clients' files stay, with what they held
    armFtpAutoBackup();
    backupPass();
    CHECK(server.files[kBase + "/clients_manifest.txt"] == kList);
    CHECK(server.files[kBase + "/clients/dev_111.json"] == "{\"site\":\"North\"}");
    CHECK(server.files[kBase + "/clients/dev_222.json"] == "{\"site\":\"South\"}");
    CHECK(server.files.count(kBase + "/client_config_cache.txt") == 0 && gStoresStartedAnew == cacheBit && putAway.empty());
    snprintf(line, sizeof(line),
             "Backup after a save: %u files uploaded, 2 not: client_config_cache.txt, clients_manifest.txt\n",
             (unsigned)(kBackupFileCount - 1));
    CHECK(timesPrinted(line) == 1);
    // Backup Now: the list and the files are this server's from now on, and the mark is ended
    {
      Serial.printed.clear();
      const FtpResult result = performFtpBackupDetailed();
      CHECK(result.success && result.filesFailed == 0 && result.filesProcessed == kBackupFileCount - 1 + 2);
      CHECK(server.files[kBase + "/clients_manifest.txt"] == "dev:222\tSouth\n");
      CHECK(server.files[kBase + "/clients/dev_222.json"] == "{\"site\":\"South, as set since\"}");
      CHECK(server.files.count(kBase + "/client_config_cache.txt") == 0);
      CHECK(gStoresStartedAnew == 0 && putAway.size() == 1 && putAway[0] == cacheOwn + ".bad .old");
      CHECK(localFiles.count(cacheOwn + ".bad") == 0 && localFiles.count(cacheOwn + ".bad.old") == 1);
      CHECK(timesPrinted("was started anew") == 0);
    }
    // ... so the next backup that nobody started sends what was set after it, and a start takes
    // no mark up
    strlcpy(gClientConfigs[0].payload, "{\"site\":\"South, set once more\"}", sizeof(gClientConfigs[0].payload));
    addSnapshot("dev:333", "East", "{\"site\":\"East\"}");
    Serial.printed.clear();
    armFtpAutoBackup();
    backupPass();
    CHECK(server.files[kBase + "/clients_manifest.txt"] == "dev:222\tSouth\ndev:333\tEast\n");
    CHECK(server.files[kBase + "/clients/dev_222.json"] == "{\"site\":\"South, set once more\"}");
    CHECK(server.files[kBase + "/clients/dev_333.json"] == "{\"site\":\"East\"}");
    snprintf(line, sizeof(line), "Backup after a save: %u files uploaded\n", (unsigned)(kBackupFileCount - 1 + 3));
    CHECK(timesPrinted(line) == 1 && timesPrinted("was started anew") == 0);
    dashboardLog.clear();
    startAgain();
    CHECK(gStoresStartedAnew == 0 && dashboardLog.empty());
    checkNoJobLeft();
    // Every file was started anew, and the cache is too large: Backup Now ends the mark of each,
    // of those that it sent before the cache and after it too, and no bit that is no store's.
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(older);
    putLocalFiles("new");
    localFiles[cacheOwn] = tooLarge;
    gStoresStartedAnew = 0xFFFF;
    {
      uint16_t stores = 0;
      for (size_t m = 0; m < kStoreFileCount; ++m) {
        stores |= (uint16_t)(1u << kStoreFiles[m].store);
      }
      const FtpResult result = performFtpBackupDetailed();
      CHECK(result.success && result.filesFailed == 0 && result.filesProcessed == kBackupFileCount - 1);
      CHECK(gStoresStartedAnew == (uint16_t)(0xFFFF & ~stores) && putAway.size() == kPersonSetCount);
    }
    checkNoJobLeft();

    // ---- A restore that rebuilds the cache from the FTP server's list of the clients
    for (int withCacheFile = 0; withCacheFile < 2; ++withCacheFile) {
      gScenario = std::string("a restore of the clients' list after the cache was started anew") +
                  (withCacheFile ? ", the cache's file is refused" : ", no file of the cache in the backup") +
                  (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      std::map<std::string, std::string> backup = older;
      backup["calibration_data.txt"] = std::string("cal", 3) + std::string(1, '\0') + "ibration\n";  // no restore takes it
      putBackupOnServer(backup);
      if (withCacheFile) {
        server.files[kBase + "/client_config_cache.txt"] = std::string("dev:1", 5) + std::string(1, '\0') + "11\t{}\n";
      } else {
        server.files.erase(kBase + "/client_config_cache.txt");
      }
      server.dirs.insert(kBase + "/clients");
      server.files[kBase + "/clients_manifest.txt"] = kList;
      server.files[kBase + "/clients/dev_111.json"] = "{\"site\":\"North\"}";
      server.files[kBase + "/clients/dev_222.json"] = "{\"site\":\"South\"}";
      putLocalFiles("new");
      localFiles[cacheOwn + ".bad"] = "what was moved aside";
      addSnapshot("dev:222", "South", "{\"site\":\"South, as set since\"}");
      localFiles[ownFile(STORE_CONTACTS) + ".bad"] = "what was moved aside";
      const uint16_t calibrationBit = (uint16_t)(1u << STORE_CALIBRATION);
      const uint16_t contactsBit = (uint16_t)(1u << STORE_CONTACTS);
      gStoresStartedAnew = (uint16_t)(cacheBit | calibrationBit | contactsBit | 0x8000);
      FtpResult restored = performFtpRestoreDetailed();
      CHECK(restored.success && restored.filesFailed == 2);
      CHECK(failedHas(restored, "client_config_cache.txt") && failedHas(restored, "calibration_data.txt"));
      CHECK(restored.filesProcessed == kBackupFileCount - 2 + 2);
      // The cache is the FTP server's again, by its list: that mark goes, with the mark of the
      // contacts, whose file the restore took, and no other.
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:111") == "{\"site\":\"North\"}");
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:222") == "{\"site\":\"South\"}");
      CHECK(gStoresStartedAnew == (uint16_t)(calibrationBit | 0x8000));
      std::set<std::string> wantAway;
      wantAway.insert(cacheOwn + ".bad .old");
      wantAway.insert(ownFile(STORE_CONTACTS) + ".bad .old");
      CHECK(putAway.size() == 2 && std::set<std::string>(putAway.begin(), putAway.end()) == wantAway);
      CHECK(localFiles.count(cacheOwn + ".bad") == 0 && localFiles.count(cacheOwn + ".bad.old") == 1);
      checkNoJobLeft();

      // The list names clients, and none of their files comes: the cache is not rebuilt, and the
      // mark stays.
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      if (withCacheFile) {
        server.files[kBase + "/client_config_cache.txt"] = std::string("dev:1", 5) + std::string(1, '\0') + "11\t{}\n";
      } else {
        server.files.erase(kBase + "/client_config_cache.txt");
      }
      server.dirs.insert(kBase + "/clients");
      server.files[kBase + "/clients_manifest.txt"] = kList;
      putLocalFiles("new");
      localFiles[cacheOwn + ".bad"] = "what was moved aside";
      gStoresStartedAnew = cacheBit;
      restored = performFtpRestoreDetailed();
      CHECK(restored.success && failedHas(restored, "client configs") && failedHas(restored, "client_config_cache.txt"));
      CHECK(gStoresStartedAnew == cacheBit && putAway.empty() && localFiles.count(kCachePath) == 0);
      checkNoJobLeft();

      // No list in the backup: nothing of the clients' is restored, and the mark stays
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      if (withCacheFile) {
        server.files[kBase + "/client_config_cache.txt"] = std::string("dev:1", 5) + std::string(1, '\0') + "11\t{}\n";
      } else {
        server.files.erase(kBase + "/client_config_cache.txt");
      }
      putLocalFiles("new");
      localFiles[cacheOwn + ".bad"] = "what was moved aside";
      gStoresStartedAnew = cacheBit;
      restored = performFtpRestoreDetailed();
      CHECK(restored.success && restored.filesFailed == 1 && failedHas(restored, "client_config_cache.txt"));
      CHECK(gStoresStartedAnew == cacheBit && putAway.empty());
      checkNoJobLeft();
    }
    // The list names a client whose file does not come, and this server holds no copy of it:
    // the cache is rebuilt without that client, so it holds less than the FTP server's list
    // names. The mark of a cache that was started anew stays, with the cache's own file in the
    // backup (which the restore took just before, and the rebuilt cache replaced) and without.
    // The backups that nobody started go on leaving the list and the files as they are, and
    // the next restore, to which the file comes, ends the mark.
    for (int withCacheFile = 0; withCacheFile < 2; ++withCacheFile) {
      gScenario = std::string("a restore after the cache was started anew, and one client's file does not come") +
                  (withCacheFile ? ", the backup has the cache's file" : ", no file of the cache in the backup") +
                  (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      if (!withCacheFile) {
        server.files.erase(kBase + "/client_config_cache.txt");
      }
      server.dirs.insert(kBase + "/clients");
      server.files[kBase + "/clients_manifest.txt"] = kList;
      server.files[kBase + "/clients/dev_111.json"] = "{\"site\":\"North\"}";
      server.files[kBase + "/clients/dev_222.json"] = "{\"site\":\"South\"}";
      server.refusesRetr.insert(kBase + "/clients/dev_111.json");
      putLocalFiles("new");
      localFiles[cacheOwn + ".bad"] = "what was moved aside";
      localFiles[ownFile(STORE_CONTACTS) + ".bad"] = "what was moved aside";
      addSnapshot("dev:222", "South", "{\"site\":\"South, as set since\"}");
      const uint16_t contactsBit = (uint16_t)(1u << STORE_CONTACTS);
      gStoresStartedAnew = (uint16_t)(cacheBit | contactsBit | 0x8000);
      FtpResult restored = performFtpRestoreDetailed();
      CHECK(restored.success && restored.filesFailed == (withCacheFile ? 0 : 1));
      CHECK(restored.filesProcessed == kBackupFileCount - (withCacheFile ? 0 : 1) + 1);
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:111") == "(no line)");
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:222") == "{\"site\":\"South\"}");
      // The contacts' mark goes, whose file the restore took: the cache's stays, and its .bad
      CHECK(gStoresStartedAnew == (uint16_t)(cacheBit | 0x8000));
      CHECK(putAway.size() == 1 && putAway[0] == ownFile(STORE_CONTACTS) + ".bad .old");
      CHECK(localFiles.count(cacheOwn + ".bad") == 1 && localFiles.count(cacheOwn + ".bad.old") == 0);
      checkNoJobLeft();
      // After a restart the mark is up again, and a backup after a save leaves the FTP server's
      // list and files as they are
      startAgain();
      CHECK((gStoresStartedAnew & cacheBit) != 0);
      gClientConfigCount = 0;  // (the restore's caller reads the cache again)
      addSnapshot("dev:222", "South", "{\"site\":\"South\"}");
      Serial.printed.clear();
      armFtpAutoBackup();
      backupPass();
      CHECK(timesPrinted("Backup: client_config_cache.txt was started anew here") == 1);
      CHECK(printed("not: client_config_cache.txt, clients_manifest.txt\n"));
      CHECK(server.files[kBase + "/clients_manifest.txt"] == kList);
      CHECK(server.files[kBase + "/clients/dev_111.json"] == "{\"site\":\"North\"}");
      // The next restore gets the file: the cache has both clients, and the mark ends
      server.refusesRetr.clear();
      putAway.clear();
      restored = performFtpRestoreDetailed();
      CHECK(restored.success && restored.filesProcessed == kBackupFileCount - (withCacheFile ? 0 : 1) + 2);
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:111") == "{\"site\":\"North\"}");
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:222") == "{\"site\":\"South\"}");
      CHECK((gStoresStartedAnew & cacheBit) == 0 && putAway.size() == 1 && putAway[0] == cacheOwn + ".bad .old");
      checkNoJobLeft();

      // A client whose file does not come and whose copy this server holds keeps its line: the
      // cache has a line for every client of the list, and the mark ends.
      gScenario = std::string("a restore after the cache was started anew, and one client is kept from the copy held here") +
                  (withCacheFile ? ", the backup has the cache's file" : "") + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      if (!withCacheFile) {
        server.files.erase(kBase + "/client_config_cache.txt");
      }
      server.dirs.insert(kBase + "/clients");
      server.files[kBase + "/clients_manifest.txt"] = kList;
      server.files[kBase + "/clients/dev_111.json"] = "{\"site\":\"North\"}";
      server.files[kBase + "/clients/dev_222.json"] = "{\"site\":\"South\"}";
      server.refusesRetr.insert(kBase + "/clients/dev_111.json");
      putLocalFiles("new");
      localFiles[cacheOwn + ".bad"] = "what was moved aside";
      addSnapshot("dev:111", "North", "{\"site\":\"North, as set since\"}");
      gStoresStartedAnew = cacheBit;
      restored = performFtpRestoreDetailed();
      CHECK(restored.success && cachedConfigOf(localFiles[kCachePath], "dev:111") == "{\"site\":\"North, as set since\"}");
      CHECK(cachedConfigOf(localFiles[kCachePath], "dev:222") == "{\"site\":\"South\"}");
      CHECK(gStoresStartedAnew == 0 && putAway.size() == 1 && putAway[0] == cacheOwn + ".bad .old");
      checkNoJobLeft();

      // The same restore where nothing was started anew: no mark is set by it, and nothing is put
      // away (what a later backup does with such a cache is as it was before this rule).
      gScenario = std::string("a restore to which one client's file does not come, nothing started anew") + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      putBackupOnServer(older);
      if (!withCacheFile) {
        server.files.erase(kBase + "/client_config_cache.txt");
      }
      server.dirs.insert(kBase + "/clients");
      server.files[kBase + "/clients_manifest.txt"] = kList;
      server.files[kBase + "/clients/dev_222.json"] = "{\"site\":\"South\"}";
      putLocalFiles("new");
      localFiles[cacheOwn + ".bad"] = "of another time";
      gStoresStartedAnew = 0x8000;
      restored = performFtpRestoreDetailed();
      CHECK(restored.success && cachedConfigOf(localFiles[kCachePath], "dev:111") == "(no line)");
      CHECK(gStoresStartedAnew == 0x8000 && putAway.empty() && localFiles[cacheOwn + ".bad"] == "of another time");
      checkNoJobLeft();
    }

    // A cache that was started anew and is not there (its save had no memory, say), with
    // clients in memory: a backup that nobody started holds the cache by its mark, before it
    // looks for the file, and the clients' list and files with it.
    for (int daily = 0; daily < 2; ++daily) {
      gScenario = std::string(daily ? "daily backup" : "backup after a save") +
                  ": the cache was started anew and is not there" + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      gConfig.ftpBackupDaily = daily != 0;
      putBackupOnServer(older);
      server.dirs.insert(kBase + "/clients");
      server.files[kBase + "/clients_manifest.txt"] = kList;
      server.files[kBase + "/clients/dev_111.json"] = "{\"site\":\"North\"}";
      server.files[kBase + "/clients/dev_222.json"] = "{\"site\":\"South\"}";
      putLocalFiles("new");
      localFiles.erase(cacheOwn);
      localFiles[cacheOwn + ".bad"] = "what was moved aside";
      addSnapshot("dev:222", "South", "{\"site\":\"South, as set since\"}");
      gStoresStartedAnew = cacheBit;
      if (daily) {
        const double two = utc(2026, 1, 15, 2, 0, 0);
        setClock(two - 120);
        passUntil(two + 90);
      } else {
        armFtpAutoBackup();
        backupPass();
      }
      snprintf(line, sizeof(line), "%s: %u files uploaded, 2 not: client_config_cache.txt, clients_manifest.txt\n",
               daily ? "Daily backup" : "Backup after a save", (unsigned)(kBackupFileCount - 1));
      CHECK(timesPrinted(line) == 1);
      CHECK(timesPrinted("Backup: client_config_cache.txt was started anew here") == 1);
      CHECK(server.files[kBase + "/clients_manifest.txt"] == kList);
      CHECK(server.files[kBase + "/clients/dev_222.json"] == "{\"site\":\"South\"}");
      CHECK(server.files[kBase + "/client_config_cache.txt"] == fileText("older", "client_config_cache.txt"));
      CHECK(gStoresStartedAnew == cacheBit && putAway.empty());
      checkNoJobLeft();
    }

    // Which mark the rebuilt cache ends: its own, whatever the others are. With the cache's alone
    // up it goes; with another file's alone up (one that the restore does not take) nothing goes.
    for (int cacheMarked = 0; cacheMarked < 2; ++cacheMarked) {
      gScenario = std::string("a restore of the clients' list, ") + (cacheMarked ? "only the cache" : "only the calibration data") +
                  " started anew" + (useFtps ? ", FTPS" : "");
      resetWorld();
      gConfig.ftpsEnabled = useFtps;
      std::map<std::string, std::string> backup = older;
      backup["calibration_data.txt"] = std::string("cal", 3) + std::string(1, '\0') + "ibration\n";  // no restore takes it
      putBackupOnServer(backup);
      server.files.erase(kBase + "/client_config_cache.txt");
      server.dirs.insert(kBase + "/clients");
      server.files[kBase + "/clients_manifest.txt"] = kList;
      server.files[kBase + "/clients/dev_111.json"] = "{\"site\":\"North\"}";
      server.files[kBase + "/clients/dev_222.json"] = "{\"site\":\"South\"}";
      putLocalFiles("new");
      const uint16_t calibrationBit = (uint16_t)(1u << STORE_CALIBRATION);
      gStoresStartedAnew = cacheMarked ? cacheBit : calibrationBit;
      const FtpResult restored = performFtpRestoreDetailed();
      CHECK(restored.success && restored.filesFailed == 2);
      CHECK(gStoresStartedAnew == (cacheMarked ? 0 : calibrationBit));
      CHECK(putAway.size() == (cacheMarked ? 1u : 0u));
      checkNoJobLeft();
    }
    // The list is restored, and the cache was not started anew: nothing is put away
    gScenario = useFtps ? "a restore of the clients' list, nothing started anew, FTPS" : "a restore of the clients' list, nothing started anew";
    resetWorld();
    gConfig.ftpsEnabled = useFtps;
    putBackupOnServer(older);
    server.dirs.insert(kBase + "/clients");
    server.files[kBase + "/clients_manifest.txt"] = kList;
    server.files[kBase + "/clients/dev_111.json"] = "{\"site\":\"North\"}";
    server.files[kBase + "/clients/dev_222.json"] = "{\"site\":\"South\"}";
    putLocalFiles("new");
    localFiles[cacheOwn + ".bad"] = "of another time";
    gStoresStartedAnew = 0x8000;
    {
      const FtpResult restored = performFtpRestoreDetailed();
      CHECK(restored.success && restored.filesFailed == 0);
      CHECK(gStoresStartedAnew == 0x8000 && putAway.empty() && localFiles[cacheOwn + ".bad"] == "of another time");
    }
    checkNoJobLeft();
  }
  gScenario.clear();
}

// ============================================================================
// The watchdog's guard and the listener's pause
// ============================================================================
static void testGuard() {
  const unsigned long kTick = FTP_GUARD_TICK_SECONDS * 1000UL;
  const unsigned long kDog = WATCHDOG_TIMEOUT_SECONDS * 1000UL;
  CHECK(kTick < kDog);
  // What the guard is for: a connect that the stack holds for 31 s.
  CHECK(FTP_GUARD_KICKS * kTick >= 31000 + kTick);

  // No job: 30 s without the sketch end in a restart, as they must.
  resetWorld();
  serviceTransferWatchdog();
  unsigned long at = hostNowMs;
  hostPass(29999);
  CHECK(!hostDog.bitten);
  hostPass(2);
  CHECK(hostDog.bitten && hostDog.bittenAtMs == at + kDog);
  CHECK(gFtpGuardKicksLeft == 0 && hostTicker.attaches == 0);

  // A job: the sketch is held for 31 s, whenever in the ticker's turn that begins. No restart.
  for (unsigned long offset = 0; offset <= kTick; offset += 250) {
    resetWorld();
    const bool paused = ftpJobBegin();
    CHECK(paused && gFtpGuardTicking && hostTicker.attached && hostTicker.everyMs == kTick);
    CHECK(gFtpGuardKicksLeft == FTP_GUARD_KICKS);
    hostPass(offset);
    serviceTransferWatchdog();  // as before a connect
    hostPass(31000);            // the connect
    CHECK(!hostDog.bitten);
    serviceTransferWatchdog();  // the sketch runs again
    CHECK(gFtpGuardKicksLeft == FTP_GUARD_KICKS);
    hostPass(31000);  // and is held once more: carried again
    CHECK(!hostDog.bitten);
    ftpJobEnd(paused);
    checkNoJobLeft();
    // After the job the watchdog is the sketch's alone again.
    at = hostNowMs;
    hostPass(kDog + 1);
    CHECK(hostDog.bitten && hostDog.bittenAtMs == at + kDog);
  }

  // A job in which a call never returns: the ticker does not kick without end. The restart
  // comes 65 to 70 s after the sketch last ran.
  for (unsigned long offset = 0; offset <= kTick; offset += 250) {
    resetWorld();
    const bool paused = ftpJobBegin();
    hostPass(offset);
    serviceTransferWatchdog();
    at = hostNowMs;
    hostPass(200000);
    CHECK(hostDog.bitten);
    const unsigned long after = hostDog.bittenAtMs - at;
    CHECK(after > (FTP_GUARD_KICKS - 1) * kTick + kDog && after <= FTP_GUARD_KICKS * kTick + kDog);
    CHECK(after > 65000 && after <= 70000);
    CHECK(gFtpGuardKicksLeft == 0);
    ftpJobEnd(paused);
  }

  // The FTPS library's progress calls come to serviceTransferWatchdog() as well: a long transfer
  // that keeps calling is never cut, and one that stops calling is, as above.
  resetWorld();
  bool paused = ftpJobBegin();
  for (int i = 0; i < 6000; ++i) {  // ten minutes
    hostPass(100);
    ftpsProgressKick();
  }
  CHECK(!hostDog.bitten && gFtpGuardKicksLeft == FTP_GUARD_KICKS);
  ftpJobEnd(paused);
  checkNoJobLeft();

  // The watchdog has not been started (a restore at the start comes before it): no ticker, and
  // the job is a job all the same.
  resetWorld();
  hostDog.running = false;
  paused = ftpJobBegin();
  CHECK(paused && gFtpGuardDepth == 1 && !gFtpGuardTicking && hostTicker.attaches == 0);
  CHECK(gBackupInProgress && !gWebServer.listening);
  hostPass(100000);
  CHECK(!hostDog.bitten);
  ftpJobEnd(paused);
  checkNoJobLeft();
  CHECK(hostTicker.detaches == 0);

  // Jobs inside one another (a handler's and the backup's that it calls): one ticker from the
  // first begin to the last end, and the listener is the outer job's.
  resetWorld();
  const bool outer = ftpJobBegin();
  const bool inner = ftpJobBegin();
  CHECK(outer && !inner && gFtpGuardDepth == 2 && hostTicker.attaches == 1 && gWebServer.ends == 1);
  ftpJobEnd(inner);
  CHECK(gFtpGuardDepth == 1 && gFtpGuardTicking && hostTicker.attached && gBackupInProgress && !gWebServer.listening);
  CHECK(gWebServer.begins == 0);
  hostPass(31000);
  CHECK(!hostDog.bitten);  // the outer job still has the guard
  ftpJobEnd(outer);
  checkNoJobLeft();
  CHECK(hostTicker.attaches == 1 && hostTicker.detaches == 1 && gWebServer.begins == 1);

  // The scope that the sketch's functions use: the job ends with end(), once, or with the scope.
  resetWorld();
  {
    FtpJobScope job;
    CHECK(gFtpGuardDepth == 1 && !gWebServer.listening);
    job.end();
    CHECK(gFtpGuardDepth == 0 && gWebServer.listening && gWebServer.begins == 1);
    job.end();
    CHECK(gWebServer.begins == 1);
  }
  CHECK(gWebServer.begins == 1 && gFtpGuardDepth == 0);
  {
    FtpJobScope job;
    CHECK(gFtpGuardDepth == 1);
  }
  checkNoJobLeft();

  // An end without a begin does not turn the count over.
  resetWorld();
  ftpJobEnd(false);
  CHECK(gFtpGuardDepth == 0);
  checkNoJobLeft();
}

int main() {
  setenv("TZ", "UTC", 1);  // the Opta's: mktime() is asked for a month's first midnight
  tzset();
  testPlainSession();
  testSizeReply();
  testPartPath();
  testWholeJson();
  testOneLineField();
  testRestoredFileUsable();
  testMakeDirs();
  testUploadStories();
  testUploadFaults();
  testUploadPathLimit();
  testLongestPaths();
  testDownloads();
  testRemotePaths();
  testRestore();
  testClientConfigRestore();
  testTakenUp();
  testTakenUpWeather();
  testSignalBesideTheBackup();
  testSilenceMarkBesideTheBackup();
  testTakenUpShortOfMemory(false);
  testTakenUpShortOfMemory(true);
  testTakenUpUnwritten();
  testTakenUpBesideAnUnreadFile();
  testEmptied();
  testMonthArchive();
  testClientArchive();
  testBackup();
  testAutoBackupAfterSave();
  testDailyBackup();
  testBackupLeavesGoodCopy();
  testStartedAnew();
  testDamagedStoreNotSent();
  testStartedAnewOverRestart();
  testMarkOfWhatIsNotSent();
  testGuard();

  if (failures) {
    fprintf(stderr, "ftp_transfer: %d of %d checks FAILED\n", failures, checks);
    return 1;
  }
  printf("ftp_transfer: all %d checks passed (%u uploads and %u downloads run against the server in memory)\n",
         checks, gUploadRuns, gDownloadRuns);
  return 0;
}
