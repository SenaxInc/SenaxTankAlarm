// Host tests for a client's update over the air: TankAlarm_DFU.h, whole, as the client builds it.
//
//   - tankalarm_checkDfuStatus(): what the Notecard says about a firmware it holds.
//   - tankalarm_performMcubootUpdate(): the image goes from the Notecard into /fs/update.bin, is read
//     back, and only then is the bootloader told to swap and the board restarted. After any fault on
//     the way the client goes on with the firmware it has, the Notecard gets its hub mode back, and
//     nothing is left behind that the next start could take for an update.
//   - tankalarm_resolvePendingOta() and what follows from it, after the restart: "applied", or
//     "reverted", after which this version is refused.
//
// The last two belong together. The bootloader refuses an image that was damaged on its way into
// the flash and starts the old firmware again, which looks just like a new firmware that does not
// run: without the look at what was written, one bad write made a client refuse a good version for
// good. testDamageOnTheFlash() plays that through to the end, and testPowerCuts() a power cut at any
// step around the order to the bootloader.
//
// The files of the board's update partition are files of the PC, in the folder that the test gets
// as its argument.

#include <sys/stat.h>
#include <unistd.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "Arduino.h"  // the suite's stub
#include "Notecard.h"

static int failures = 0, checks = 0;
static const char *currentCase = "";
#define CHECK(cond)                                                                          \
  do {                                                                                       \
    ++checks;                                                                                \
    if (!(cond)) {                                                                           \
      ++failures;                                                                            \
      fprintf(stderr, "%s:%d (%s): CHECK failed: %s\n", __FILE__, __LINE__, currentCase, #cond); \
    }                                                                                        \
  } while (0)

// --- The clock and the watchdog, which restarts the board after 30 s without a kick ---

static unsigned long hostMillis = 0;
static unsigned long lastKick = 0;
static unsigned long longestWithoutKick = 0;
unsigned long millis() { return hostMillis; }
struct PowerCut {};
static long steps = 0;     // the clock's, and those on the flash that the next start can tell apart
static long cutAt = -1;    // the power fails at this one
static void powerMayFail() {
  if (++steps == cutAt) throw PowerCut();
}
void delay(unsigned long ms) {
  powerMayFail();
  hostMillis += ms;
  if (hostMillis - lastKick > longestWithoutKick) longestWithoutKick = hostMillis - lastKick;
}
static void kickWatchdog() {
  delay(0);
  lastKick = hostMillis;
}

SerialPort Serial;

struct Restart {};
void NVIC_SystemReset() { throw Restart(); }

// --- The update partition ---

static std::string disk;  // the folder

struct Faults {
  long writesUntilFull = -1;    // bytes that can still be written to update.bin; -1: all
  bool flushFails = false;      // fflush() of update.bin answers EOF
  bool closeFails = false;      // fclose() of update.bin answers EOF
  long damageAt = -1;           // this byte of update.bin comes out wrong
  long cutTo = -1;              // update.bin is this long after its fclose()
  bool noReadBack = false;      // update.bin cannot be opened for reading once it was written
  long recordWrites = -1;       // times that pending_ota.json can still be written; -1: always
  bool recordIsCut = false;     // its fclose() answers EOF, and it is empty
  bool noPartition = false;     // the board was never prepared
};
static Faults faults;

struct OpenFile {
  std::string name;
  bool writing;
};
static std::map<FILE *, OpenFile> openFiles;
static bool updateWritten = false;  // update.bin was open for writing and is closed again

static std::string onDisk(const char *path) {
  CHECK(strncmp(path, "/fs/", 4) == 0);
  return disk + "/" + (path + 4);
}

static FILE *boardFopen(const char *path, const char *mode) {
  const bool writing = strchr(mode, 'w') || strchr(mode, '+');
  const std::string name = path + 4;
  const bool record = name == "pending_ota.json" && writing;
  if (record && faults.recordWrites == 0) return nullptr;
  if (record && faults.recordWrites > 0) --faults.recordWrites;
  if (name == "update.bin" && !writing && faults.noReadBack && updateWritten) return nullptr;
  if (record) powerMayFail();
  FILE *file = fopen(onDisk(path).c_str(), mode);
  if (file) openFiles[file] = OpenFile{name, writing};
  if (record) powerMayFail();
  return file;
}

static size_t boardFwrite(const void *data, size_t size, size_t count, FILE *file) {
  if (openFiles[file].name == "update.bin" && faults.writesUntilFull >= 0) {
    if (faults.writesUntilFull < (long)(size * count)) return 0;
    faults.writesUntilFull -= (long)(size * count);
  }
  return fwrite(data, size, count, file);
}

// A slow flash: 2 ms for each part of update.bin that is read back.
static size_t boardFread(void *data, size_t size, size_t count, FILE *file) {
  if (openFiles[file].name == "update.bin") delay(2);
  return fread(data, size, count, file);
}

static int boardFflush(FILE *file) {
  const int answer = fflush(file);
  return openFiles[file].name == "update.bin" && faults.flushFails ? EOF : answer;
}

static int boardFclose(FILE *file) {
  const OpenFile was = openFiles[file];
  const bool record = was.name == "pending_ota.json" && was.writing;
  if (record) powerMayFail();
  openFiles.erase(file);
  int answer = fclose(file);
  if (record && faults.recordIsCut) {
    CHECK(truncate((disk + "/" + was.name).c_str(), 0) == 0);
    answer = EOF;
  }
  if (record) powerMayFail();
  if (was.name != "update.bin" || !was.writing) return answer;
  updateWritten = true;
  const std::string path = disk + "/update.bin";
  if (faults.damageAt >= 0) {
    FILE *f = fopen(path.c_str(), "r+b");
    fseek(f, faults.damageAt, SEEK_SET);
    const int byte = fgetc(f);
    fseek(f, faults.damageAt, SEEK_SET);
    fputc(byte ^ 0x10, f);
    fclose(f);
  }
  if (faults.cutTo >= 0) CHECK(truncate(path.c_str(), faults.cutTo) == 0);
  return faults.closeFails ? EOF : answer;
}

static int boardRemove(const char *path) { return remove(onDisk(path).c_str()); }

// What the FAT holds after a power cut: a file that was still open for writing is empty.
static void losePower() {
  for (const auto &open : openFiles) {
    fclose(open.first);
    if (open.second.writing) CHECK(truncate((disk + "/" + open.second.name).c_str(), 0) == 0);
  }
  openFiles.clear();
}

static std::string readFile(const char *name) {
  std::string text;
  FILE *f = fopen((disk + "/" + name).c_str(), "rb");
  if (!f) return "(no file)";
  char part[4096];
  size_t n;
  while ((n = fread(part, 1, sizeof(part), f)) > 0) text.append(part, n);
  fclose(f);
  return text;
}

static void writeFile(const char *name, const std::string &text) {
  FILE *f = fopen((disk + "/" + name).c_str(), "wb");
  CHECK(f && fwrite(text.data(), 1, text.size(), f) == text.size());
  if (f) fclose(f);
}

// --- The header under test, with the files above and a version that the test chooses ---

#include "FATFileSystem.h"

static mbed::FATFileSystem partition;
mbed::FATFileSystem *get_filesystem(void);

static const char *runningVersion = "2.3.1";
#define FIRMWARE_VERSION runningVersion

#include <ota_staging_common.inc>

#define fopen boardFopen
#define fwrite boardFwrite
#define fread boardFread
#define fflush boardFflush
#define fclose boardFclose
#define remove boardRemove
#include "TankAlarm_DFU.h"
#undef fopen
#undef fwrite
#undef fread
#undef fflush
#undef fclose
#undef remove

mbed::FATFileSystem *get_filesystem(void) { return faults.noPartition ? nullptr : &partition; }

static int confirmed = 0;
void MCUboot::confirmSketch() { ++confirmed; }

static int pendingAnswer = 0;
static int pendingCalls = 0;
static bool ordered = false;      // the bootloader swaps at the next start
static std::string updateAtSwap;  // what it would find
int boot_set_pending(int permanent) {
  CHECK(permanent == 0);
  powerMayFail();
  ++pendingCalls;
  updateAtSwap = readFile("update.bin");
  ordered = pendingAnswer == 0;
  powerMayFail();
  return pendingAnswer;
}

// --- The Notecard ---

struct Card {
  std::string image;
  std::string mode = "periodic";   // hub.set
  bool ready = true;               // it holds the image
  unsigned long dfuModeAfter = 3;  // looks until it is in DFU mode
  std::string stopStatus;          // what Notehub was told last
  std::string name = "TankAlarm-Client-secure-v2.4.0.slot$20261222010203.bin";
  std::string source = "TankAlarm-Client-secure-v2.4.0.slot.bin";
  std::string version;             // the Notecard names none for these images
  double crc = -1;                 // as Notehub worked it out; -1: the image's own
  // Asked before each chunk: true makes the Notecard answer with an error, empty or not at all.
  std::function<int(uint32_t offset)> trouble;
  std::vector<uint32_t> offsets;   // of the chunks that were handed out
  bool hubSetAnswers = true;
  unsigned long answerMs = 40;     // the time that it takes for each answer
};
static Card card;

static std::string base64(const std::string &bytes) {
  static const char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string text;
  for (size_t i = 0; i < bytes.size(); i += 3) {
    uint32_t group = 0;
    for (size_t k = 0; k < 3; ++k) group = (group << 8) | (i + k < bytes.size() ? (uint8_t)bytes[i + k] : 0);
    const size_t have = bytes.size() - i;
    text += kDigits[(group >> 18) & 63];
    text += kDigits[(group >> 12) & 63];
    text += have > 1 ? kDigits[(group >> 6) & 63] : '=';
    text += have > 2 ? kDigits[group & 63] : '=';
  }
  return text;
}

static uint32_t crcOf(const std::string &bytes) {
  return tankalarm_crc32((const uint8_t *)bytes.data(), bytes.size()) ^ 0xFFFFFFFF;
}

J *Notecard::requestAndResponse(J *req) {
  try {
    delay(card.answerMs);
  } catch (const PowerCut &) {
    delete req;
    throw;
  }
  const std::string name = req->doc["req"] | "";
  J *rsp = new J();
  if (name == "hub.set") {
    card.mode = req->doc["mode"] | "";
    if (!card.hubSetAnswers && card.mode == "dfu") {
      delete rsp;
      rsp = nullptr;
    }
  } else if (name == "dfu.status") {
    CHECK(std::string(req->doc["name"] | "") == "user");
    if (req->doc["stop"] | false) {
      card.ready = false;
      card.stopStatus = req->doc["status"] | "";
    }
    rsp->doc["mode"] = card.ready ? "ready" : "idle";
    if (!card.version.empty()) rsp->doc["version"] = card.version;
    if (card.ready) {
      JsonObject body = rsp->doc["body"].to<JsonObject>();
      body["length"] = card.image.size();
      body["crc32"] = card.crc < 0 ? (double)crcOf(card.image) : card.crc;
      if (!card.name.empty()) body["name"] = card.name;
      if (!card.source.empty()) body["source"] = card.source;
    }
  } else if (name == "dfu.get") {
    const uint32_t length = (uint32_t)(req->doc["length"] | 0.0);
    const uint32_t offset = (uint32_t)(req->doc["offset"] | 0.0);
    if (card.mode != "dfu" || card.dfuModeAfter > 0) {
      if (card.dfuModeAfter > 0) --card.dfuModeAfter;
      rsp->doc["err"] = "not in DFU mode";
    } else if (length > 0) {
      const int trouble = card.trouble ? card.trouble(offset) : 0;
      if (trouble == 1) {
        rsp->doc["err"] = "i2c error";
      } else if (trouble == 2) {
        rsp->doc["payload"] = "";
      } else if (trouble == 3) {
        delete rsp;
        rsp = nullptr;
      } else {
        const uint32_t more = trouble == 4 ? 8 : 0;  // more than was asked for
        rsp->doc["payload"] = base64(card.image.substr(offset, length + more));
        card.offsets.push_back(offset);
      }
    }
  } else {
    CHECK(!"a request that nobody expects");
  }
  delete req;
  return rsp;
}

// --- One update ---

static const size_t kSlot = 0x1E0000;
static const std::string kNoFile = "(no file)";

static std::string makeImage(size_t size) {
  std::string image("\x3d\xb8\xf3\x96", 4);  // MCUboot's magic number
  uint32_t x = 12345;
  while (image.size() < size) {
    x = x * 1103515245u + 12345u;
    image += (char)(x >> 16);
  }
  image.resize(size);
  return image;
}

// A client that was prepared and has had updates before: the slot holds an older, larger image.
static void freshClient(size_t imageSize) {
  faults = Faults();
  card = Card();
  card.image = makeImage(imageSize);
  runningVersion = "2.3.1";
  hostMillis = lastKick = longestWithoutKick = 0;
  steps = 0;
  cutAt = -1;
  pendingAnswer = pendingCalls = 0;
  ordered = false;
  updateAtSwap.clear();
  updateWritten = false;
  Serial.printed.clear();
  writeFile("update.bin", std::string(kSlot, (char)0x5A));
  writeFile("scratch.bin", std::string(0x20000, (char)0xFF));
  remove((disk + "/pending_ota.json").c_str());
  remove((disk + "/ota_reported.json").c_str());
}

enum Outcome { kRestarted, kWentOn };

// What the client does with an update that is ready. Checks what holds however it ends.
static Outcome update() {
  Notecard notecard;
  TankAlarmDfuStatus status;
  CHECK(tankalarm_checkDfuStatus(notecard, status));
  CHECK(status.updateAvailable);
  Outcome outcome = kWentOn;
  try {
    CHECK(!tankalarm_performMcubootUpdate(notecard, status, "periodic", TANKALARM_ROLE_CLIENT, kickWatchdog));
  } catch (const Restart &) {
    outcome = kRestarted;
  }
  CHECK(card.mode == "periodic");
  CHECK(!card.ready);
  CHECK(openFiles.empty());
  CHECK(longestWithoutKick < 10000 + card.answerMs);
  if (outcome == kRestarted) {
    CHECK(card.stopStatus == "staged for MCUboot");
    CHECK(pendingCalls == 1);
    CHECK(updateAtSwap.size() == kSlot);
    CHECK(updateAtSwap.compare(0, card.image.size(), card.image) == 0);
  } else {
    CHECK(card.stopStatus == "firmware update failed");
    CHECK(readFile("pending_ota.json") == kNoFile);
  }
  return outcome;
}

static std::string reportOf() {
  TankAlarmOtaReport report;
  if (!tankalarm_peekOtaReport(report)) return "";
  return std::string(report.status) + " " + report.targetV;
}

// The start after it, with the firmware that the bootloader chose.
static void startWith(const char *version) {
  Notecard notecard;
  runningVersion = version;
  tankalarm_resolvePendingOta(notecard);
}

static bool says(const char *text) { return Serial.printed.find(text) != std::string::npos; }

// The same version, sent again from Notehub, to a board that now does as it should.
static void goodUpdateAgain() {
  faults = Faults();
  updateWritten = false;
  pendingCalls = 0;
  card.ready = true;
  card.dfuModeAfter = 2;
  CHECK(update() == kRestarted);
  startWith("2.4.0");
  CHECK(reportOf() == "applied 2.4.0");
}

// --- The cases ---

static void testGoodUpdate() {
  // Sizes around the chunk of 128 bytes and the part of 256 that is read back, a real one, and one
  // that fills the slot.
  for (size_t size : {(size_t)4, (size_t)127, (size_t)128, (size_t)129, (size_t)256, (size_t)257,
                      (size_t)545445, kSlot}) {
    currentCase = "a good update";
    freshClient(size);
    CHECK(update() == kRestarted);
    CHECK(card.offsets.size() == (size + 127) / 128);
    CHECK(updateAtSwap.find_first_not_of((char)0xFF, size) == std::string::npos);
    CHECK(readFile("pending_ota.json") ==
          "{\"target_seq\":2004000,\"target_v\":\"2.4.0\",\"status\":\"trial\"}\n");
    CHECK(says("read back right"));

    currentCase = "the new firmware runs";
    startWith("2.4.0");
    CHECK(reportOf() == "applied 2.4.0");
    CHECK(!tankalarm_isVersionBlacklisted("2.4.0"));
    tankalarm_markOtaReported("2.4.0", "applied");
    CHECK(reportOf() == "");
    startWith("2.4.0");
    CHECK(reportOf() == "");
  }
}

static void testNewFirmwareDoesNotRun() {
  currentCase = "the new firmware does not run";
  freshClient(5000);
  CHECK(update() == kRestarted);
  card.stopStatus.clear();
  startWith("2.3.1");
  CHECK(card.stopStatus == "rollback detected - trial crashed - reverted to 2.3.1");
  CHECK(reportOf() == "reverted 2.4.0");
  CHECK(tankalarm_isVersionBlacklisted("2.4.0"));
  CHECK(!tankalarm_isVersionBlacklisted("2.4.1"));
  startWith("2.3.1");
  CHECK(tankalarm_isVersionBlacklisted("2.4.0"));
}

// The point of reading back: the client keeps its firmware, and takes the same version later.
static void damaged(const char *what, const std::function<void()> &fault, const char *message) {
  currentCase = what;
  freshClient(5000);
  fault();
  CHECK(update() == kWentOn);
  CHECK(pendingCalls == 0);
  CHECK(says(message));
  startWith("2.3.1");
  CHECK(reportOf() == "");
  CHECK(!tankalarm_isVersionBlacklisted("2.4.0"));
  goodUpdateAgain();
}

static void testDamageOnTheFlash() {
  const char *kReadBack = "/fs/update.bin does not hold what was downloaded";
  const char *kLastWrites = "the last writes to /fs/update.bin failed";
  damaged("the first byte is damaged", [] { faults.damageAt = 0; }, kReadBack);
  damaged("a byte in the middle is damaged", [] { faults.damageAt = 2600; }, kReadBack);
  damaged("the last byte is damaged", [] { faults.damageAt = 4999; }, kReadBack);
  damaged("the file is cut within the image", [] { faults.cutTo = 4999; }, kReadBack);
  damaged("the file is empty", [] { faults.cutTo = 0; }, kReadBack);
  damaged("the file cannot be read", [] { faults.noReadBack = true; }, kReadBack);
  damaged("the last writes fail at the flush", [] { faults.flushFails = true; }, kLastWrites);
  damaged("the last writes fail at the close", [] { faults.closeFails = true; }, kLastWrites);
  damaged("no room in the first chunk", [] { faults.writesUntilFull = 100; }, "FAILED");
  damaged("no room in a later chunk", [] { faults.writesUntilFull = 3000; }, "FAILED");
  damaged("no room for the padding", [] { faults.writesUntilFull = 6000; }, "padding write failed");

  currentCase = "damage behind the image does no harm";
  freshClient(5000);
  faults.damageAt = 5000;
  CHECK(update() == kRestarted);
}

// The power fails at any step between the last chunk and the restart, also while the record is
// written and the bootloader gets its order. Without the order the old firmware starts again: the
// version has not been tried and can be applied again. With it the new firmware starts.
static void testPowerCuts() {
  currentCase = "an update without a power cut";
  freshClient(5000);
  CHECK(update() == kRestarted);
  const long whole = steps;
  int cuts = 0;
  std::map<std::string, int> records;  // what the cuts left in pending_ota.json
  for (long at = whole; at > whole - 50; --at) {
    freshClient(5000);
    cutAt = at;
    Notecard notecard;
    TankAlarmDfuStatus status;
    CHECK(tankalarm_checkDfuStatus(notecard, status));
    try {
      tankalarm_performMcubootUpdate(notecard, status, "periodic", TANKALARM_ROLE_CLIENT, kickWatchdog);
    } catch (const PowerCut &) {
      ++cuts;
    } catch (const Restart &) {
    }
    losePower();
    cutAt = -1;
    const std::string record = readFile("pending_ota.json");
    ++records[(ordered ? "ordered, " : "no order, ") + record];
    card.stopStatus.clear();
    if (!ordered) {
      currentCase = "a power cut before the bootloader has its order";
      startWith("2.3.1");
      CHECK(card.stopStatus.empty());
      CHECK(reportOf() == "");
      CHECK(!tankalarm_isVersionBlacklisted("2.4.0"));
      CHECK(readFile("pending_ota.json") == kNoFile);
      goodUpdateAgain();
      continue;
    }
    currentCase = "a power cut after the bootloader has its order";
    startWith("2.4.0");
    CHECK(card.stopStatus.empty());
    CHECK(reportOf() == (record.empty() ? "" : "applied 2.4.0"));
    CHECK(!tankalarm_isVersionBlacklisted("2.4.0"));
    // Should the new firmware not run after all: refused, if the record was written to its end.
    writeFile("pending_ota.json", record);
    startWith("2.3.1");
    const bool trial = record.find("\"trial\"") != std::string::npos;
    CHECK(tankalarm_isVersionBlacklisted("2.4.0") == trial);
    CHECK(reportOf() == (trial ? "reverted 2.4.0" : ""));
  }
  CHECK(cuts == 50);
  // Each state that the next start can find was there.
  const std::string line = "{\"target_seq\":2004000,\"target_v\":\"2.4.0\",\"status\":";
  CHECK(records["no order, " + kNoFile] > 30);
  CHECK(records["no order, "] == 2);
  CHECK(records["no order, " + line + "\"staged\"}\n"] == 2);
  CHECK(records["ordered, " + line + "\"staged\"}\n"] == 2);
  CHECK(records["ordered, "] == 2);
  CHECK(records["ordered, " + line + "\"trial\"}\n"] == 3);
  CHECK(records.size() == 6);
}

static void testNotecardTrouble() {
  for (int kind = 1; kind <= 3; ++kind) {
    currentCase = "two bad answers in a row, now and then";
    freshClient(5000);
    std::map<uint32_t, int> tries;
    card.trouble = [&tries, kind](uint32_t offset) {
      return offset % 1280 == 0 && tries[offset]++ < 2 ? kind : 0;
    };
    CHECK(update() == kRestarted);
    CHECK(card.offsets.size() == 40);

    currentCase = "the Notecard stops answering half-way";
    freshClient(5000);
    card.trouble = [kind](uint32_t offset) { return offset >= 2560 ? kind : 0; };
    CHECK(update() == kWentOn);
    CHECK(card.offsets.size() == 20);
    CHECK(pendingCalls == 0);
  }

  currentCase = "more bytes than were asked for";
  freshClient(5000);
  card.trouble = [](uint32_t offset) { return offset == 256 ? 4 : 0; };
  CHECK(update() == kWentOn);

  currentCase = "it does not go into DFU mode";
  freshClient(5000);
  card.dfuModeAfter = 1000;
  CHECK(update() == kWentOn);
  CHECK(hostMillis > 60000 && hostMillis < 75000);

  // Two requests in a row without a kick between them would be too long for the watchdog.
  currentCase = "it takes 19 s for each answer";
  freshClient(600);
  card.dfuModeAfter = 0;
  card.answerMs = 19000;
  CHECK(update() == kRestarted);
  freshClient(600);
  card.dfuModeAfter = 0;
  card.answerMs = 19000;
  card.trouble = [](uint32_t) { return 1; };
  CHECK(update() == kWentOn);

  currentCase = "no answer to the request for DFU mode";
  freshClient(5000);
  card.hubSetAnswers = false;
  CHECK(update() == kWentOn);
}

static void testRefused() {
  currentCase = "another device's firmware";
  freshClient(5000);
  card.name = "TankAlarm-Server-v2.4.0.bin";
  card.source = "TankAlarm-Server-v2.4.0.bin";
  CHECK(update() == kWentOn);
  CHECK(says("does not match device role: Client"));
  CHECK(card.offsets.empty());

  currentCase = "a program that is not packed for the bootloader";
  freshClient(5000);
  card.image[0] = 0x00;
  CHECK(update() == kWentOn);
  CHECK(says("Invalid MCUboot magic"));

  currentCase = "too large for the slot";
  freshClient(kSlot + 1);
  CHECK(update() == kWentOn);
  CHECK(card.offsets.empty());

  currentCase = "empty";
  freshClient(5000);
  card.image.clear();
  CHECK(update() == kWentOn);

  currentCase = "not what Notehub sent";
  freshClient(5000);
  card.crc = 1234567;
  CHECK(update() == kWentOn);
  CHECK(says("CRC32 link integrity mismatch"));

  currentCase = "no checksum from Notehub: the flash is still read back";
  freshClient(5000);
  card.crc = 0;
  CHECK(update() == kRestarted);
  freshClient(5000);
  card.crc = 0;
  faults.damageAt = 700;
  CHECK(update() == kWentOn);
}

static void testBoardFaults() {
  currentCase = "a board that was never prepared";
  freshClient(5000);
  faults.noPartition = true;
  CHECK(update() == kWentOn);
  CHECK(says("Run Provisioning Sketch"));

  currentCase = "update.bin is missing";
  freshClient(5000);
  remove((disk + "/update.bin").c_str());
  CHECK(update() == kWentOn);
  CHECK(readFile("update.bin") == kNoFile);

  currentCase = "the record cannot be written";
  freshClient(5000);
  faults.recordWrites = 0;
  CHECK(update() == kWentOn);
  CHECK(pendingCalls == 0);
  goodUpdateAgain();

  currentCase = "the record does not reach the flash";
  freshClient(5000);
  faults.recordIsCut = true;
  CHECK(update() == kWentOn);
  CHECK(pendingCalls == 0);
  goodUpdateAgain();

  // The bootloader has its order by then: the update goes on.
  currentCase = "the record cannot be renewed";
  for (int runs = 0; runs < 2; ++runs) {
    freshClient(5000);
    faults.recordWrites = 1;
    CHECK(update() == kRestarted);
    CHECK(says("pending_ota.json not updated"));
    faults = Faults();
    startWith(runs ? "2.4.0" : "2.3.1");
    CHECK(reportOf() == (runs ? "applied 2.4.0" : ""));
    CHECK(!tankalarm_isVersionBlacklisted("2.4.0"));
  }

  currentCase = "the bootloader does not take the order";
  freshClient(5000);
  pendingAnswer = 1;
  CHECK(update() == kWentOn);
  CHECK(pendingCalls == 1);
  startWith("2.3.1");
  CHECK(!tankalarm_isVersionBlacklisted("2.4.0"));
  pendingAnswer = 0;
  goodUpdateAgain();
}

static void testStatus() {
  Notecard notecard;
  TankAlarmDfuStatus status;

  currentCase = "the version out of the file's name";
  freshClient(5000);
  CHECK(tankalarm_checkDfuStatus(notecard, status));
  CHECK(status.updateAvailable && !status.downloading && !status.error);
  CHECK(std::string(status.version) == "2.4.0");
  CHECK(status.firmwareLength == 5000);
  CHECK(status.firmwareCrc32 == crcOf(card.image));

  currentCase = "the version that the Notecard names";
  card.version = "2.5.10";
  CHECK(tankalarm_checkDfuStatus(notecard, status));
  CHECK(std::string(status.version) == "2.5.10");

  currentCase = "no update";
  card.ready = false;
  card.version.clear();
  CHECK(tankalarm_checkDfuStatus(notecard, status));
  CHECK(!status.updateAvailable && status.version[0] == '\0' && status.firmwareLength == 0);

  currentCase = "the order of versions";
  CHECK(tankalarm_versionToSeq("2.0.0") > tankalarm_versionToSeq("1.9.42"));
  CHECK(tankalarm_versionToSeq("v2.3.10") > tankalarm_versionToSeq("2.3.9"));
  CHECK(tankalarm_versionToSeq("2.3") == 0 && tankalarm_versionToSeq("") == 0);
}

static void testSelfCheck() {
  currentCase = "the look at the partition at each start";
  freshClient(5000);
  CHECK(tankalarm_otaSelfCheck());
  writeFile("scratch.bin", "short");
  CHECK(!tankalarm_otaSelfCheck());
  faults.noPartition = true;
  CHECK(!tankalarm_otaSelfCheck());
  CHECK(openFiles.empty());

  currentCase = "the firmware confirms itself once";
  tankalarm_markFirmwareHealthy();
  tankalarm_markFirmwareHealthy();
  CHECK(confirmed == 1);
}

int main(int argc, char **argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: %s <folder for the partition's files>\n", argv[0]);
    return 2;
  }
  disk = argv[1];
  mkdir(disk.c_str(), 0777);

  testStatus();
  testGoodUpdate();
  testNewFirmwareDoesNotRun();
  testDamageOnTheFlash();
  testPowerCuts();
  testNotecardTrouble();
  testRefused();
  testBoardFaults();
  testSelfCheck();

  for (const char *name : {"update.bin", "scratch.bin", "pending_ota.json", "ota_reported.json"}) {
    remove((disk + "/" + name).c_str());
  }
  printf("%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
