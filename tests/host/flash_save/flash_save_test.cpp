// Host tests for TankAlarm-112025-Server-BluesOpta/TankAlarm_FlashSave.h
//
//   make -C tests/host/flash_save test       the checks
//   make -C tests/host/flash_save report     erases per save and per day, as a table
//
// The one-step save is run against LittleFS version 1 itself (littlefs1/, the code behind
// mbed::LittleFileSystem) on a flash chip in RAM (lfs1_chip.h) that counts erases and can
// lose its power, report an error or go wrong unnoticed at any one of its operations.

#include "lfs1_chip.h"

// The three I/O calls of the header under test go through pointers, so that a test can put
// LittleFS behind them (as on the Opta) or a fake that answers what the test says.
namespace testio {
static int (*open)(const char *) = chip::shimOpenExisting;
static long (*write)(int, const void *, size_t) = chip::shimWrite;
static int (*close)(int) = chip::shimClose;
}  // namespace testio

#define FLASHSAVE_IO_OVERRIDE
#define FLASHSAVE_OPEN_EXISTING(path) testio::open(path)
#define FLASHSAVE_WRITE(fd, data, len) testio::write((fd), (data), (len))
#define FLASHSAVE_CLOSE(fd) testio::close(fd)
#include "TankAlarm_FlashSave.h"

#include <stdarg.h>
#include <time.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

using flashsave::FAILED;
using flashsave::NOT_THERE;
using flashsave::Result;
using flashsave::SAVED;
using flashsave::UNSURE;

// ============================================================================
// Minimal test framework
// ============================================================================
static long gChecks = 0;
static long gFailures = 0;

static std::string fmtStr(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static std::string fmtStr(const char *fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  return std::string(buf);
}

static void reportFailure(const char *file, int line, const char *expr, const std::string &detail) {
  ++gFailures;
  if (gFailures <= 60) {
    fprintf(stderr, "%s:%d: CHECK failed: %s%s%s\n", file, line, expr, detail.empty() ? "" : "  -- ", detail.c_str());
  }
}

#define CHECK(cond)                                                       \
  do {                                                                    \
    ++gChecks;                                                            \
    if (!(cond)) reportFailure(__FILE__, __LINE__, #cond, std::string()); \
  } while (0)

#define CHECK_MSG(cond, ...)                                                    \
  do {                                                                          \
    ++gChecks;                                                                  \
    if (!(cond)) reportFailure(__FILE__, __LINE__, #cond, fmtStr(__VA_ARGS__)); \
  } while (0)

// ============================================================================
// What the files should hold
// ============================================================================
struct Content {
  size_t len;
  uint32_t seed;
};
static uint32_t gNextSeed = 1;
static Content fresh(size_t len) { return Content{len, gNextSeed++}; }

static void pattern(std::vector<uint8_t> &out, const Content &c) {
  out.resize(c.len);
  uint32_t x = c.seed * 2654435761u + 12345u;
  if (x == 0) x = 1;
  for (size_t i = 0; i < c.len; ++i) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    out[i] = (uint8_t)(x >> 7);
  }
}

// By LittleFS name ("server_config.json", "history/hot_tier.json")
static std::map<std::string, Content> gModel;

static bool readFile(const std::string &name, std::vector<uint8_t> &out) {
  lfs_file_t file;
  if (lfs_file_open(&chip::gLfs, &file, name.c_str(), LFS_O_RDONLY) != 0) {
    return false;
  }
  const lfs_soff_t size = lfs_file_size(&chip::gLfs, &file);
  bool ok = size >= 0;
  if (ok) {
    out.resize((size_t)size);
    if (size > 0) {
      ok = lfs_file_read(&chip::gLfs, &file, out.data(), (lfs_size_t)size) == size;
    }
  }
  return lfs_file_close(&chip::gLfs, &file) == 0 && ok;
}

static bool holds(const std::string &name, const Content &c) {
  std::vector<uint8_t> got, want;
  if (!readFile(name, got)) {
    return false;
  }
  pattern(want, c);
  return got == want;
}

static bool exists(const std::string &name) {
  struct lfs_info info;
  return lfs_stat(&chip::gLfs, name.c_str(), &info) == 0;
}

// Every file of the model but `skip` holds what the model says. With gCheckEvery above 1
// (a folder of many files, where finding one file reads the folder's whole chain of
// blocks), every gCheckEvery-th file is looked at, another set at each call.
static unsigned gCheckEvery = 1;
static unsigned gCheckTurn = 0;
static void checkOthers(const std::string &skip, const char *when) {
  unsigned i = gCheckTurn++;
  for (const auto &entry : gModel) {
    if (entry.first == skip) continue;
    if (gCheckEvery > 1 && ++i % gCheckEvery != 0) continue;
    CHECK_MSG(holds(entry.first, entry.second), "%s: %s does not hold what was saved", when, entry.first.c_str());
  }
}

// ============================================================================
// The two ways to save
// ============================================================================

// As tankalarm_posix_write_file_atomic() saves: the contents go to <name>.tmp, which is
// then renamed over the file. A .tmp whose write or close failed is removed. (Master's
// helper does not look at fclose(); a later change of the shared helper does.)
static int saveTmpRename(const std::string &name, const Content &c) {
  std::vector<uint8_t> data;
  pattern(data, c);
  const std::string tmp = name + ".tmp";
  lfs_file_t file;
  int err = lfs_file_open(&chip::gLfs, &file, tmp.c_str(), LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC);
  if (err) {
    return err;
  }
  const lfs_ssize_t wrote = lfs_file_write(&chip::gLfs, &file, data.data(), (lfs_size_t)data.size());
  err = lfs_file_close(&chip::gLfs, &file);
  if (wrote < 0 || err) {
    lfs_remove(&chip::gLfs, tmp.c_str());
    return wrote < 0 ? (int)wrote : err;
  }
  return lfs_rename(&chip::gLfs, tmp.c_str(), name.c_str());
}

// The one-step save of TankAlarm_FlashSave.h, by the path the server uses
static Result saveOneStep(const std::string &name, const Content &c) {
  std::vector<uint8_t> data;
  pattern(data, c);
  const std::string path = "/fs/" + name;
  return flashsave::rewriteInPlace(path.c_str(), (const char *)data.data(), data.size());
}

// Runs a one-step save that a power cut ends. False when the save came back: no cut.
// (No local variables: the chip leaves this function by longjmp().)
__attribute__((noinline)) static bool saveUntilCut(const char *path, const char *data, size_t len) {
  if (setjmp(chip::gCutJmp) != 0) {
    return true;
  }
  (void)flashsave::rewriteInPlace(path, data, len);
  return false;
}

// ============================================================================
// A chip that holds what a server's does
// ============================================================================
struct ServerFile {
  const char *name;
  size_t len;
};
// The files of the server sketch on master, at about the sizes they have there
static const ServerFile kServerFiles[] = {
    {"server_config.json", 2500},    {"contacts_config.json", 1200},  {"server_heartbeat.json", 22},
    {"client_config_cache.txt", 9000}, {"sensor_registry.json", 14000}, {"client_metadata.json", 5000},
    {"ftp_backup_marker.txt", 24},   {"calibration_log.txt", 3000},   {"calibration_data.txt", 1500},
    {"history_settings.json", 150},  {"email_format.json", 400},      {"archived_clients.json", 600},
};

static void newServerChip() {
  chip::newChip(16);
  gModel.clear();
  for (const ServerFile &f : kServerFiles) {
    const Content c = fresh(f.len);
    const int err = saveTmpRename(f.name, c);
    if (err) chip::die(f.name, err);
    gModel[f.name] = c;
  }
  int err = lfs_mkdir(&chip::gLfs, "history");
  if (err) chip::die("mkdir", err);
  for (const ServerFile &f : {ServerFile{"history/hot_tier.json", 45000}, ServerFile{"history/daily_202611.json", 76000}}) {
    const Content c = fresh(f.len);
    err = saveTmpRename(f.name, c);
    if (err) chip::die(f.name, err);
    gModel[f.name] = c;
  }
  chip::forgetErases();
  chip::resetCounts();
}

static uint32_t erasesOf(const lfs_block_t pair[2]) { return chip::gErases[pair[0]] + chip::gErases[pair[1]]; }

// ============================================================================
// The helper's own rules, with an I/O layer that answers what the test says
// ============================================================================
namespace fake {
static const long ALL = -1000;
static int openAnswer = 7;
static int openErrno = 0;
static long writeAnswer = ALL;
static int closeAnswer = 0;
static std::vector<std::string> calls;
static const void *wroteFrom = nullptr;
static int open(const char *path) {
  calls.push_back(std::string("open ") + path);
  if (openAnswer < 0 && openErrno != 0) errno = openErrno;  // 0: fails and sets none
  return openAnswer;
}
static long write(int fd, const void *data, size_t len) {
  calls.push_back(fmtStr("write %d %zu", fd, len));
  wroteFrom = data;
  return writeAnswer == ALL ? (long)len : writeAnswer;
}
static int close(int fd) {
  calls.push_back(fmtStr("close %d", fd));
  return closeAnswer;
}
static void use() {
  testio::open = open;
  testio::write = write;
  testio::close = close;
  openAnswer = 7;
  openErrno = ENOENT;
  writeAnswer = ALL;
  closeAnswer = 0;
  calls.clear();
  wroteFrom = nullptr;
}
static std::string said() {
  std::string all;
  for (const std::string &c : calls) {
    all += c + "; ";
  }
  return all;
}
}  // namespace fake

static void useLittleFs() {
  testio::open = chip::shimOpenExisting;
  testio::write = chip::shimWrite;
  testio::close = chip::shimClose;
}

static void testHelperRules() {
  static const char data[] = "0123456789";

  fake::use();
  CHECK(flashsave::rewriteInPlace("/fs/a.json", data, 10) == SAVED);
  CHECK_MSG(fake::said() == "open /fs/a.json; write 7 10; close 7; ", "%s", fake::said().c_str());
  CHECK(fake::wroteFrom == data);

  // Nothing to save to, or nothing to save from: no call at all
  fake::use();
  CHECK(flashsave::rewriteInPlace(nullptr, data, 10) == FAILED);
  CHECK(flashsave::rewriteInPlace("", data, 10) == FAILED);
  CHECK(flashsave::rewriteInPlace("/fs/a.json", nullptr, 10) == FAILED);
  CHECK(fake::calls.empty());

  // The file is not there: nothing else is called, and the caller is told so
  fake::use();
  fake::openAnswer = -1;
  errno = EIO;  // what an earlier call left behind does not count
  CHECK(flashsave::rewriteInPlace("/fs/a.json", data, 10) == NOT_THERE);
  CHECK_MSG(fake::said() == "open /fs/a.json; ", "%s", fake::said().c_str());

  // The open fails for another reason (a read error, no free handle, no answer at all):
  // a failure, and the caller must not go on to the other way of saving
  for (int why : {EIO, EMFILE, ENFILE, ENOMEM, EISDIR, ENODEV, EILSEQ, 0}) {
    fake::use();
    fake::openAnswer = -1;
    fake::openErrno = why;
    errno = ENOENT;  // what an earlier call left behind does not count
    CHECK_MSG(flashsave::rewriteInPlace("/fs/a.json", data, 10) == FAILED, "errno %d", why);
    CHECK_MSG(fake::said() == "open /fs/a.json; ", "%s", fake::said().c_str());
  }

  // The write fails: one write, no second one, and the handle is closed
  fake::use();
  fake::writeAnswer = -1;
  CHECK(flashsave::rewriteInPlace("/fs/a.json", data, 10) == FAILED);
  CHECK_MSG(fake::said() == "open /fs/a.json; write 7 10; close 7; ", "%s", fake::said().c_str());

  // A write that took only a part, or nothing, or claims more than it was given: again no
  // second write. The close then puts in place what was taken, so what the file holds is
  // not known, whatever the close answers
  for (long answer : {9L, 1L, 0L, 11L}) {
    for (int closeAnswer : {0, -1}) {
      fake::use();
      fake::writeAnswer = answer;
      fake::closeAnswer = closeAnswer;
      CHECK_MSG(flashsave::rewriteInPlace("/fs/a.json", data, 10) == UNSURE, "write answered %ld, close %d", answer,
                closeAnswer);
      CHECK_MSG(fake::said() == "open /fs/a.json; write 7 10; close 7; ", "%s", fake::said().c_str());
    }
  }

  // The close reports an error though the write went through: the new contents may be in
  // place or not. Only 0 is a close that worked
  for (int answer : {-1, -5, 1, 7}) {
    fake::use();
    fake::closeAnswer = answer;
    CHECK_MSG(flashsave::rewriteInPlace("/fs/a.json", data, 10) == UNSURE, "close answered %d", answer);
    CHECK_MSG(fake::said() == "open /fs/a.json; write 7 10; close 7; ", "%s", fake::said().c_str());
  }

  // The write and the close fail: the write decides. The close of a file whose write
  // failed changes nothing (on LittleFS: "chip errors" below)
  for (long answer : {-1L, -5L}) {
    fake::use();
    fake::writeAnswer = answer;
    fake::closeAnswer = -1;
    CHECK(flashsave::rewriteInPlace("/fs/a.json", data, 10) == FAILED);
    CHECK_MSG(fake::said() == "open /fs/a.json; write 7 10; close 7; ", "%s", fake::said().c_str());
  }

  // What each result counts as for the wear counters: a close that failed counts as a
  // change of the folder, a failed open or write as none
  CHECK(flashsave::dirUpdatesOneStep(SAVED) == 1);
  CHECK(flashsave::dirUpdatesOneStep(UNSURE) == 1);
  CHECK(flashsave::dirUpdatesOneStep(FAILED) == 0);
  CHECK(flashsave::dirUpdatesOneStep(NOT_THERE) == 0);
  CHECK(flashsave::DIR_UPDATES_ONE_STEP == 1 && flashsave::DIR_UPDATES_TMP_RENAME == 5);

  // No bytes: the file is opened and closed (it is then empty), nothing is written
  fake::use();
  CHECK(flashsave::rewriteInPlace("/fs/a.json", data, 0) == SAVED);
  CHECK(flashsave::rewriteInPlace("/fs/a.json", nullptr, 0) == SAVED);
  CHECK_MSG(fake::said() == "open /fs/a.json; close 7; open /fs/a.json; close 7; ", "%s", fake::said().c_str());

  // Handle 0 is a handle
  fake::use();
  fake::openAnswer = 0;
  CHECK(flashsave::rewriteInPlace("/fs/a.json", data, 10) == SAVED);
  CHECK_MSG(fake::said() == "open /fs/a.json; write 0 10; close 0; ", "%s", fake::said().c_str());

  useLittleFs();
}

static void testLists() {
  static const char *const list[] = {"/fs/server_heartbeat.json", "/fs/history/hot_tier.json", nullptr};
  static const char *const none[] = {nullptr};
  CHECK(flashsave::inList("/fs/server_heartbeat.json", list));
  CHECK(flashsave::inList("/fs/history/hot_tier.json", list));
  CHECK(!flashsave::inList("/fs/server_heartbeat.json.tmp", list));
  CHECK(!flashsave::inList("/fs/server_heartbeat.jso", list));
  CHECK(!flashsave::inList("/fs/server_config.json", list));
  CHECK(!flashsave::inList("server_heartbeat.json", list));
  CHECK(!flashsave::inList("", list));
  CHECK(!flashsave::inList(nullptr, list));
  CHECK(!flashsave::inList("/fs/server_heartbeat.json", none));
  CHECK(!flashsave::inList("/fs/server_heartbeat.json", nullptr));

  CHECK(flashsave::inFolder("/fs/history/hot_tier.json", "/fs/history"));
  CHECK(flashsave::inFolder("/fs/history/daily_202611.json.tmp", "/fs/history"));
  CHECK(!flashsave::inFolder("/fs/history_settings.json", "/fs/history"));
  CHECK(!flashsave::inFolder("/fs/history", "/fs/history"));
  CHECK(!flashsave::inFolder("/fs/server_config.json", "/fs/history"));
  CHECK(!flashsave::inFolder("/fx/history/hot_tier.json", "/fs/history"));  // a '/' in the right place is not enough
  CHECK(!flashsave::inFolder("/fs/historx/hot_tier.json", "/fs/history"));  // nor all letters but the last
  CHECK(!flashsave::inFolder("/fs/histor/hot_tier.json", "/fs/history"));
  CHECK(!flashsave::inFolder("/fs/history/x", ""));
  CHECK(!flashsave::inFolder(nullptr, "/fs/history"));
  CHECK(!flashsave::inFolder("/fs/history/x", nullptr));

  CHECK(flashsave::directlyIn("/fs/server_config.json", "/fs"));
  CHECK(flashsave::directlyIn("/fs/history_settings.json", "/fs"));
  CHECK(flashsave::directlyIn("/fs/server_config.json.tmp", "/fs"));
  CHECK(!flashsave::directlyIn("/fs/history/hot_tier.json", "/fs"));
  CHECK(flashsave::directlyIn("/fs/history/hot_tier.json", "/fs/history"));
  CHECK(!flashsave::directlyIn("/fs/history/2026/x.json", "/fs/history"));
  CHECK(!flashsave::directlyIn("/fs/", "/fs"));
  CHECK(!flashsave::directlyIn("/fs", "/fs"));
  CHECK(!flashsave::directlyIn("/fsx/a.json", "/fs"));
  CHECK(!flashsave::directlyIn("/fx/a.json", "/fs"));
  CHECK(!flashsave::directlyIn("/ab/a.json", "/fs"));
  CHECK(!flashsave::directlyIn("/fs/a.json", ""));
  CHECK(!flashsave::directlyIn(nullptr, "/fs"));
  CHECK(!flashsave::directlyIn("/fs/a.json", nullptr));
}

static void testHash() {
  flashsave::Hash a, b;
  CHECK(a.value == b.value);
  a.text("ab");
  a.text("c");
  b.text("a");
  b.text("bc");
  CHECK(a.value != b.value);

  flashsave::Hash c, d;
  c.text("");
  d.text(nullptr);
  CHECK(c.value == d.value);  // no text and an empty one are the same
  CHECK(c.value != flashsave::Hash().value);

  flashsave::Hash e, f;
  e.flag(true);
  f.flag(false);
  CHECK(e.value != f.value);

  flashsave::Hash g, h;
  g.number((uint8_t)1);
  g.number(2.5);
  h.number((uint8_t)1);
  h.number(2.5);
  CHECK(g.value == h.value);
  h.number((uint16_t)0);
  CHECK(g.value != h.value);

  // Every byte counts: texts that differ after their first letter or in their last, and
  // numbers that differ in any one of their bytes (2.5 and 3.5 share all but the last)
  {
    flashsave::Hash p, q, r;
    p.text("Tank 12");
    q.text("Tonk 12");
    r.text("Tank 13");
    CHECK(p.value != q.value && p.value != r.value && q.value != r.value);
    for (int byte = 0; byte < 4; ++byte) {
      flashsave::Hash zero, one;
      zero.number((uint32_t)0);
      one.number((uint32_t)1 << (8 * byte));
      CHECK_MSG(zero.value != one.value, "byte %d", byte);
    }
    flashsave::Hash x, y;
    x.number(2.5);
    y.number(3.5);
    CHECK(x.value != y.value);
    flashsave::Hash u, v;
    u.number((int64_t)1 << 40);
    v.number((int64_t)1 << 48);
    CHECK(u.value != v.value);
  }

  // FNV-1a, 32 bits: the published values for no bytes, "a" and "foobar"
  CHECK(flashsave::Hash().value == 0x811C9DC5u);
  flashsave::Hash k;
  k.bytes("a", 1);
  CHECK(k.value == 0xE40C292Cu);
  flashsave::Hash l;
  l.bytes("foobar", 6);
  CHECK(l.value == 0xBF9CF968u);
  // A text is its letters and its end
  flashsave::Hash m, n;
  m.text("foobar");
  n.bytes("foobar", 7);
  CHECK(m.value == n.value && m.value != l.value);
}

// ============================================================================
// The one-step save on LittleFS
// ============================================================================
static void testOnLittleFs() {
  newServerChip();
  const std::string name = "sensor_registry.json";

  // Every size, smaller and larger than what was there, at and around a block's end
  for (size_t len : {(size_t)1, (size_t)22, (size_t)160, (size_t)3000, (size_t)4095, (size_t)4096, (size_t)4097,
                     (size_t)8188, (size_t)20000, (size_t)60000, (size_t)5, (size_t)0, (size_t)14000}) {
    const Content c = fresh(len);
    CHECK_MSG(saveOneStep(name, c) == SAVED, "%zu bytes", len);
    CHECK_MSG(holds(name, c), "%zu bytes", len);
    gModel[name] = c;
    checkOthers(name, "after a one-step save");
  }

  // In a folder
  Content hot = fresh(45000);
  CHECK(saveOneStep("history/hot_tier.json", hot) == SAVED);
  gModel["history/hot_tier.json"] = hot;
  CHECK(holds("history/hot_tier.json", hot));
  checkOthers("", "after a one-step save in a folder");

  // A file that is not there is not made, and the chip is not touched
  chip::resetCounts();
  chip::forgetErases();
  CHECK(saveOneStep("not_there.json", fresh(100)) == NOT_THERE);
  CHECK(!exists("not_there.json"));
  CHECK(chip::gProgs == 0 && chip::gEraseOps == 0);
  CHECK(saveOneStep("no_folder/not_there.json", fresh(100)) == NOT_THERE);
  CHECK(chip::gProgs == 0 && chip::gEraseOps == 0);

  // A folder is not a file, and a path outside the file system is no file: failures
  CHECK(saveOneStep("history", fresh(100)) == FAILED);
  CHECK(flashsave::rewriteInPlace("/other/x.json", "abc", 3) == FAILED);
  CHECK(chip::gProgs == 0 && chip::gEraseOps == 0);
  checkOthers("", "after saves that could not open");

  // What was saved is there after a restart
  CHECK(chip::mountFresh() == 0);
  checkOthers("", "after a restart");
}

// ============================================================================
// Erases per save
// ============================================================================
static void testWear() {
  newServerChip();
  lfs_block_t root[2], history[2];
  chip::dirBlocks("/", root);
  chip::dirBlocks("history", history);
  CHECK(root[0] != history[0] && root[0] != history[1] && root[1] != history[0] && root[1] != history[1]);

  // One one-step save: one erase on the folder's pair, whatever the file's size
  for (size_t len : {(size_t)22, (size_t)3000, (size_t)14000, (size_t)60000}) {
    chip::forgetErases();
    const Content c = fresh(len);
    CHECK(saveOneStep("sensor_registry.json", c) == SAVED);
    gModel["sensor_registry.json"] = c;
    CHECK_MSG(erasesOf(root) == flashsave::DIR_UPDATES_ONE_STEP, "%zu bytes: %u erases on the folder's blocks", len,
              (unsigned)erasesOf(root));
    CHECK(erasesOf(history) == 0);
  }
  CHECK(flashsave::DIR_UPDATES_ONE_STEP == 1);

  // One save by .tmp and rename: five
  for (size_t len : {(size_t)22, (size_t)3000, (size_t)14000, (size_t)60000}) {
    chip::forgetErases();
    const Content c = fresh(len);
    CHECK(saveTmpRename("sensor_registry.json", c) == 0);
    gModel["sensor_registry.json"] = c;
    CHECK_MSG(erasesOf(root) == flashsave::DIR_UPDATES_TMP_RENAME, "%zu bytes: %u erases on the folder's blocks", len,
              (unsigned)erasesOf(root));
    CHECK(erasesOf(history) == 0);
  }
  CHECK(flashsave::DIR_UPDATES_TMP_RENAME == 5);

  // 1,000 one-step saves: 500 on each of the two blocks, which stay where they are, and
  // no other block is erased twice (the contents go round the free space)
  chip::forgetErases();
  for (int i = 0; i < 1000; ++i) {
    const Content c = fresh(22 + (size_t)(i % 7));
    CHECK(saveOneStep("server_heartbeat.json", c) == SAVED);
    gModel["server_heartbeat.json"] = c;
  }
  CHECK(chip::gErases[root[0]] == 500 && chip::gErases[root[1]] == 500);
  uint32_t most = 0, all = 0;
  for (uint32_t b = 0; b < chip::gBlockCount; ++b) {
    if (b == root[0] || b == root[1]) continue;
    most = std::max(most, chip::gErases[b]);
    all += chip::gErases[b];
  }
  CHECK_MSG(most == 1 && all == 1000, "most %u, all %u", (unsigned)most, (unsigned)all);
  lfs_block_t rootNow[2];
  chip::dirBlocks("/", rootNow);
  CHECK(std::min(rootNow[0], rootNow[1]) == std::min(root[0], root[1]) &&
        std::max(rootNow[0], rootNow[1]) == std::max(root[0], root[1]));

  // 1,000 saves by .tmp and rename: 2,500 on each
  chip::forgetErases();
  for (int i = 0; i < 1000; ++i) {
    const Content c = fresh(22 + (size_t)(i % 7));
    CHECK(saveTmpRename("server_heartbeat.json", c) == 0);
    gModel["server_heartbeat.json"] = c;
  }
  CHECK(chip::gErases[root[0]] == 2500 && chip::gErases[root[1]] == 2500);

  // A file in /fs/history wears that folder's pair and not the root's
  chip::forgetErases();
  for (int i = 0; i < 100; ++i) {
    const Content c = fresh(45000);
    CHECK(saveOneStep("history/hot_tier.json", c) == SAVED);
    gModel["history/hot_tier.json"] = c;
  }
  CHECK(erasesOf(history) == 100 && erasesOf(root) == 0);

  // What the sketch does around its saves and costs nothing: mkdir() of the folder that
  // is there, remove() of a file that is not, a one-step save that finds no file
  chip::forgetErases();
  chip::resetCounts();
  CHECK(lfs_mkdir(&chip::gLfs, "history") == LFS_ERR_EXIST);
  CHECK(lfs_remove(&chip::gLfs, "ftp_backup_marker.txt.tmp") == LFS_ERR_NOENT);
  CHECK(saveOneStep("never_saved.json", fresh(50)) == NOT_THERE);
  CHECK(chip::gProgs == 0 && chip::gEraseOps == 0);

  // The first save of a file goes by .tmp and rename, and what it costs is known
  chip::forgetErases();
  CHECK(saveTmpRename("first_time.json", fresh(300)) == 0);
  CHECK_MSG(erasesOf(root) == flashsave::DIR_UPDATES_TMP_RENAME, "%u erases for a first save", (unsigned)erasesOf(root));
  // A remove: one
  chip::forgetErases();
  CHECK(lfs_remove(&chip::gLfs, "first_time.json") == 0);
  CHECK(erasesOf(root) == 1);

  checkOthers("", "after the wear counts");
}

// ============================================================================
// The power is cut during a one-step save
// ============================================================================
struct CutCount {
  long cuts = 0;
  long keptOld = 0;
  long gotNew = 0;
  long saves = 0;
};

// What `name` holds: 0 = `before`, 1 = `after`, -1 = neither
static int which(const std::string &name, const Content &before, const Content &after) {
  if (holds(name, before)) return 0;
  if (holds(name, after)) return 1;
  return -1;
}

// After a save of `name` that went wrong one way or another: the file system goes on.
// A config is saved (the first write after a start also runs LittleFS's clean-up), the
// file itself is saved again, the server restarts, and everything holds what it should.
static void checkGoesOn(const std::string &name, int had, const Content &before, const Content &after, const char *when) {
  const std::string other = (name == "server_config.json") ? "contacts_config.json" : "server_config.json";
  const Content config = fresh(2600);
  CHECK_MSG(saveTmpRename(other, config) == 0, "%s: a config cannot be saved afterwards", when);
  CHECK_MSG(holds(other, config), "%s: the config saved afterwards", when);
  CHECK_MSG(which(name, before, after) == had, "%s: the file changed when another was saved", when);
  const Content again = fresh(before.len / 2 + 700);
  CHECK_MSG(saveOneStep(name, again) == SAVED, "%s: the file cannot be saved afterwards", when);
  CHECK_MSG(holds(name, again), "%s: the save afterwards", when);
  CHECK_MSG(chip::mountFresh() == 0, "%s: no mount after the saves that followed", when);
  CHECK_MSG(holds(name, again), "%s: the save afterwards, after a restart", when);
  CHECK_MSG(holds(other, config), "%s: the config saved afterwards, after a restart", when);
  // (`name` is skipped: it holds `again`; `other` does not hold the model's contents now)
  const Content otherWas = gModel[other];
  gModel[other] = config;
  checkOthers(name, when);
  gModel[other] = otherWas;
}

// One one-step save of `name`, with the power cut at each of its programs and erases in
// turn: before the operation reached the chip, half-way through it, with garbage left where
// it was working, and right after it. Then the save is done for good.
//
// The last program of a save is the one that completes the folder's update. Until it is
// whole, the file must hold the old contents; once it is, the new ones.
static void cutEverywhere(const std::string &name, const Content &after, CutCount &count) {
  const Content before = gModel[name];
  const std::string path = "/fs/" + name;
  std::vector<uint8_t> data;
  pattern(data, after);

  // How many programs and erases the save takes
  chip::checkpoint();
  const long opsBefore = chip::gProgs + chip::gEraseOps;
  CHECK(flashsave::rewriteInPlace(path.c_str(), (const char *)data.data(), data.size()) == SAVED);
  const long ops = chip::gProgs + chip::gEraseOps - opsBefore;
  chip::rollback();
  CHECK(ops >= 3);  // the contents' block (erase, program) and the folder's (erase, program)

  ++count.saves;
  for (long at = 1; at <= ops; ++at) {
    for (chip::Reach reach : {chip::REACH_NONE, chip::REACH_HALF, chip::REACH_GARBAGE, chip::REACH_ALL}) {
      const std::string when = fmtStr("%s, %zu to %zu bytes, cut at operation %ld of %ld (%d)", name.c_str(), before.len,
                                      after.len, at, ops, (int)reach);
      chip::checkpoint();
      chip::gRandom = (uint32_t)(at * 2654435761u) ^ (uint32_t)reach ^ after.seed;
      if (chip::gRandom == 0) chip::gRandom = 1;
      chip::armCut(at, reach);
      const bool cut = saveUntilCut(path.c_str(), (const char *)data.data(), data.size());
      chip::disarm();
      chip::shimForget();
      CHECK_MSG(cut, "%s: the save came back", when.c_str());

      // The server starts again
      CHECK_MSG(chip::mountFresh() == 0, "%s: no mount", when.c_str());
      const int had = which(name, before, after);
      CHECK_MSG(had == 0 || had == 1, "%s: the file holds neither the old nor the new contents", when.c_str());
      if (at < ops || reach == chip::REACH_NONE) {
        CHECK_MSG(had == 0, "%s: the new contents are in place before the folder's update was whole", when.c_str());
      } else if (reach == chip::REACH_ALL) {
        CHECK_MSG(had == 1, "%s: the old contents are still there after the folder's update", when.c_str());
      }
      ++count.cuts;
      if (had == 0) ++count.keptOld;
      if (had == 1) ++count.gotNew;
      checkOthers(name, when.c_str());
      if (had >= 0) {
        checkGoesOn(name, had, before, after, when.c_str());
      }
      chip::rollback();
    }
  }

  CHECK(flashsave::rewriteInPlace(path.c_str(), (const char *)data.data(), data.size()) == SAVED);
  gModel[name] = after;
}

static void testPowerCuts() {
  newServerChip();
  CutCount count;

  // Small and large, shrinking and growing, twice each (the folder is written to its two
  // blocks in turn), in /fs and in /fs/history
  const size_t sizes[][2] = {{22, 22},       {14000, 14000}, {14000, 160},   {160, 20000}, {20000, 3000},
                             {3000, 60000},  {60000, 60000}, {60000, 4096},  {4096, 4097}, {4097, 1},
                             {1, 8188}};
  for (const auto &pair : sizes) {
    for (int twice = 0; twice < 2; ++twice) {
      const Content from = fresh(pair[0]);
      CHECK(saveOneStep("sensor_registry.json", from) == SAVED);
      gModel["sensor_registry.json"] = from;
      cutEverywhere("sensor_registry.json", fresh(pair[1]), count);
    }
  }
  for (int twice = 0; twice < 2; ++twice) {
    cutEverywhere("history/hot_tier.json", fresh(45000), count);
    cutEverywhere("server_heartbeat.json", fresh(22), count);
    cutEverywhere("client_metadata.json", fresh(5200), count);
    cutEverywhere("ftp_backup_marker.txt", fresh(30), count);
  }
  CHECK(count.cuts > 500);
  // Both happen: the old contents (the cut came before the folder's update was whole) and
  // the new ones (after it)
  CHECK(count.keptOld > 0 && count.gotNew >= count.saves);
  printf("    %ld saves, %ld power cuts: %ld left the old contents, %ld the new\n", count.saves, count.cuts, count.keptOld,
         count.gotNew);
}

// Many saves in a row, so that LittleFS's search for free blocks moves on over the chip
// and comes round: every save where it searches anew is cut everywhere, and every 40th.
#ifndef FLASH_SAVE_TEST_LONG_RUN
#define FLASH_SAVE_TEST_LONG_RUN 4600
#endif
static void testPowerCutsLongRun() {
  newServerChip();
  CutCount count;
  long searched = 0;
  for (int i = 0; i < FLASH_SAVE_TEST_LONG_RUN; ++i) {
    const std::string name = (i % 3 == 0) ? "client_metadata.json" : "sensor_registry.json";
    const Content next = fresh(2000 + (size_t)(i % 5) * 1500);
    // Does this save make LittleFS search the chip for free blocks? (It looks ahead over
    // 512 blocks at a time; when those are used up it moves on and reads the whole file
    // system to see which of the next 512 are free.)
    chip::checkpoint();
    const lfs_block_t windowBefore = chip::gLfs.free.off;
    CHECK(saveOneStep(name, next) == SAVED);
    const bool searches = chip::gLfs.free.off != windowBefore;
    chip::rollback();
    if (searches) ++searched;
    if (searches || i % 40 == 0) {
      cutEverywhere(name, next, count);
    } else {
      CHECK(saveOneStep(name, next) == SAVED);
      gModel[name] = next;
    }
  }
  CHECK_MSG(searched >= FLASH_SAVE_TEST_LONG_RUN / 600, "%ld saves searched for free blocks", searched);
  CHECK(count.keptOld > 0 && count.gotNew >= count.saves);
  CHECK(chip::mountFresh() == 0);
  checkOthers("", "after the long run");
  printf("    %d saves in a row, %ld of them searched for free blocks; %ld saves cut, %ld power cuts\n",
         FLASH_SAVE_TEST_LONG_RUN, searched, count.saves, count.cuts);
}

// A folder with so many files that it takes more than one pair of blocks
static void testPowerCutsLongFolder() {
  newServerChip();
  for (int i = 0; i < 150; ++i) {
    const std::string name = fmtStr("client_config_dev_8603220680565%03d.json", i);
    const Content c = fresh(200 + (size_t)i);
    const int err = saveTmpRename(name, c);
    if (err) chip::die("fill the folder", err);
    gModel[name] = c;
  }
  // The folder's chain: more than one pair
  lfs_dir_t dir;
  CHECK(lfs_dir_open(&chip::gLfs, &dir, "/") == 0);
  struct lfs_info info;
  int entries = 0;
  lfs_block_t first[2] = {dir.pair[0], dir.pair[1]};
  bool moved = false;
  while (lfs_dir_read(&chip::gLfs, &dir, &info) > 0) {
    ++entries;
    if (dir.pair[0] != first[0] && dir.pair[0] != first[1]) moved = true;
  }
  lfs_dir_close(&chip::gLfs, &dir);
  CHECK(entries >= 150);
  CHECK_MSG(moved, "the folder still fits one pair of blocks");

  CutCount count;
  gCheckEvery = 19;
  for (const char *name : {"server_heartbeat.json", "client_config_dev_8603220680565000.json",
                           "client_config_dev_8603220680565075.json", "client_config_dev_8603220680565149.json"}) {
    cutEverywhere(name, fresh(900), count);
    cutEverywhere(name, fresh(5000), count);
  }
  gCheckEvery = 1;
  CHECK(count.keptOld > 0 && count.gotNew >= count.saves);
  CHECK(chip::mountFresh() == 0);
  checkOthers("", "after the cuts in a long folder");
  printf("    a folder of %d files in more than one pair of blocks: %ld saves, %ld power cuts\n", entries, count.saves,
         count.cuts);
}

// ============================================================================
// The chip reports an error, or goes wrong and reports none
// ============================================================================
struct ErrorCount {
  long tries = 0;
  long saved = 0;
  long failed = 0;          // FAILED: the open or the write
  long unsureOld = 0;       // UNSURE (the close) with the old contents
  long unsureNew = 0;       // UNSURE with the new ones
  long unsureNoErase = 0;   // UNSURE without an erase on the folder's two blocks
  uint32_t mostErases = 0;  // the most erases the folder's two blocks took in one save
  long notOpened = 0;
  long stops = 0;
};

#ifndef FLASH_SAVE_TEST_READ_STRIDE
#define FLASH_SAVE_TEST_READ_STRIDE 1  // every read of a save gets its error
#endif

// After a save during which the chip went wrong. `readFault`: it was a read that failed.
//
// LittleFS version 1 cannot go on after two of these faults, with any way of saving:
//  - A program that reports an error while a folder is updated stays in LittleFS's write
//    buffer, and the next write to another place stops on an assertion (lfs_cache_prog();
//    the Opta core's LittleFS is built with them). The firmware halts and the watchdog
//    starts it again.
//  - A read that reports an error leaves LittleFS's read buffer marked as holding the
//    place it could not read (lfs_cache_read() marks it before it reads), so the next
//    read of that place gets the bytes of another. Nothing restarts the server for that.
// The tests look at what is on the chip when the save comes back, which is what a restart
// finds: for these two faults they restart the server there.
//
// `dirErases`: the erases the two blocks of the file's folder took during the save.
static void afterFault(const std::string &name, Result r, const Content &before, const Content &after, ErrorCount &count,
                       bool readFault, uint32_t dirErases, const char *when) {
  chip::disarm();
  ++count.tries;
  if (readFault || chip::gLfs.pcache.block != 0xffffffff) {
    if (!readFault) {
      ++count.stops;
      CHECK_MSG(r != SAVED, "%s: the save reported success with a write still in the buffer", when);
    }
    CHECK_MSG(chip::mountFresh() == 0, "%s: no mount after the fault", when);
  }
  const int had = which(name, before, after);
  CHECK_MSG(had == 0 || had == 1, "%s: the file holds neither the old nor the new contents", when);
  count.mostErases = std::max(count.mostErases, dirErases);
  // Whatever went wrong, the save is counted as one change of the folder at most
  // (dirUpdatesOneStep): its two blocks never took more than that
  CHECK_MSG(dirErases <= flashsave::dirUpdatesOneStep(r), "%s: result %d, and the folder's blocks took %u erases", when,
            (int)r, (unsigned)dirErases);
  if (r == SAVED) {
    ++count.saved;
    CHECK_MSG(had == 1, "%s: the save reported success and the old contents are there", when);
  } else if (r == NOT_THERE) {
    ++count.notOpened;
    CHECK_MSG(had == 0, "%s: the file was not opened and has changed", when);
  } else if (r == FAILED) {
    // The open or the write failed: the old contents, and the folder was left alone
    ++count.failed;
    CHECK_MSG(had == 0, "%s: the open or the write failed and the new contents are there", when);
    CHECK_MSG(dirErases == 0, "%s: the open or the write failed and the folder's blocks took %u erases", when,
              (unsigned)dirErases);
  } else {
    // The close failed: the old contents or the new ones (checked above), with the folder
    // changed or not
    CHECK_MSG(r == UNSURE, "%s: result %d", when, (int)r);
    if (had == 0) ++count.unsureOld;
    if (had == 1) ++count.unsureNew;
    if (dirErases == 0) ++count.unsureNoErase;
  }
  checkOthers(name, when);
  if (had >= 0) {
    checkGoesOn(name, had, before, after, when);
  }
}

static void errorsEverywhere(const std::string &name, const Content &after, ErrorCount &count) {
  const Content before = gModel[name];
  const std::string path = "/fs/" + name;
  std::vector<uint8_t> data;
  pattern(data, after);

  // The two blocks of the file's folder. Every try below starts from this same moment.
  lfs_block_t dirPair[2];
  chip::dirBlocks(name.compare(0, 8, "history/") == 0 ? "/history" : "/", dirPair);
  const uint32_t erasesBefore = erasesOf(dirPair);

  chip::checkpoint();
  const long opsBefore = chip::gProgs + chip::gEraseOps;
  const long readsBefore = chip::gReads;
  CHECK(flashsave::rewriteInPlace(path.c_str(), (const char *)data.data(), data.size()) == SAVED);
  const long ops = chip::gProgs + chip::gEraseOps - opsBefore;
  const long reads = chip::gReads - readsBefore;
  CHECK_MSG(erasesOf(dirPair) - erasesBefore == 1, "%s: %u erases on the folder's blocks for a save without a fault",
            name.c_str(), (unsigned)(erasesOf(dirPair) - erasesBefore));
  chip::rollback();
  CHECK(erasesOf(dirPair) == erasesBefore);

  // A program or an erase reports an error: done or not, once or from then on, as an
  // I/O error or as "this block is bad"
  for (long at = 1; at <= ops; ++at) {
    for (int variant = 0; variant < 6; ++variant) {
      const bool done = (variant & 1) != 0;
      const bool forGood = variant == 2 || variant == 3;
      const int err = variant >= 4 ? LFS_ERR_CORRUPT : LFS_ERR_IO;
      const std::string when = fmtStr("%s, %zu to %zu bytes, error at operation %ld of %ld (variant %d)", name.c_str(),
                                      before.len, after.len, at, ops, variant);
      chip::checkpoint();
      chip::armError(at, false, done, forGood, err);
      const Result r = flashsave::rewriteInPlace(path.c_str(), (const char *)data.data(), data.size());
      afterFault(name, r, before, after, count, false, erasesOf(dirPair) - erasesBefore, when.c_str());
      chip::rollback();
    }
  }
  // A read reports an error: once, or from then on
  for (long at = 1; at <= reads; at += FLASH_SAVE_TEST_READ_STRIDE) {
    for (int forGood = 0; forGood < 2; ++forGood) {
      const std::string when = fmtStr("%s, %zu to %zu bytes, read error at read %ld of %ld (%d)", name.c_str(), before.len,
                                      after.len, at, reads, forGood);
      chip::checkpoint();
      chip::armError(at, true, false, forGood != 0, LFS_ERR_IO);
      const Result r = flashsave::rewriteInPlace(path.c_str(), (const char *)data.data(), data.size());
      afterFault(name, r, before, after, count, true, erasesOf(dirPair) - erasesBefore, when.c_str());
      chip::rollback();
    }
  }
  // A program or an erase goes wrong and the chip reports success: LittleFS reads back
  // what it wrote, finds it wrong and takes another block
  for (long at = 1; at <= ops; ++at) {
    for (chip::Reach reach : {chip::REACH_NONE, chip::REACH_HALF, chip::REACH_GARBAGE}) {
      const std::string when = fmtStr("%s, %zu to %zu bytes, unnoticed fault at operation %ld of %ld (%d)", name.c_str(),
                                      before.len, after.len, at, ops, (int)reach);
      chip::checkpoint();
      chip::gRandom = (uint32_t)(at * 40503u) ^ (uint32_t)reach ^ after.seed;
      if (chip::gRandom == 0) chip::gRandom = 1;
      chip::armSilent(at, reach);
      const Result r = flashsave::rewriteInPlace(path.c_str(), (const char *)data.data(), data.size());
      afterFault(name, r, before, after, count, false, erasesOf(dirPair) - erasesBefore, when.c_str());
      chip::rollback();
    }
  }

  CHECK(flashsave::rewriteInPlace(path.c_str(), (const char *)data.data(), data.size()) == SAVED);
  gModel[name] = after;
}

static void testChipErrors() {
  newServerChip();
  ErrorCount count;
  for (int twice = 0; twice < 2; ++twice) {
    errorsEverywhere("server_heartbeat.json", fresh(22), count);
    errorsEverywhere("sensor_registry.json", fresh(3000), count);
    errorsEverywhere("sensor_registry.json", fresh(14000), count);
    errorsEverywhere("client_metadata.json", fresh(200), count);
    errorsEverywhere("history/hot_tier.json", fresh(45000), count);
  }
  CHECK(count.tries > 1000);
  CHECK(count.saved > 0 && count.failed > 0);
  // Both outcomes of a close that failed are in the run, and so are both for the folder
  CHECK(count.unsureOld > 0 && count.unsureNew > 0);
  CHECK(count.unsureNoErase > 0 && count.unsureNoErase < count.unsureOld + count.unsureNew);
  CHECK(count.mostErases == 1);
  CHECK(count.notOpened == 0);  // the file was there every time
  printf("    %ld chip faults: %ld saves went through all the same; %ld failed at the open or the write\n"
         "      and left the old contents and the folder alone; %ld failed at the close, %ld of them with\n"
         "      the old contents and %ld with the new ones in place, %ld without an erase on the folder's\n"
         "      blocks. After %ld of the faults LittleFS would stop the firmware at its next write\n",
         count.tries, count.saved, count.failed, count.unsureOld + count.unsureNew, count.unsureOld, count.unsureNew,
         count.unsureNoErase, count.stops);
}

// ============================================================================
// The disk is full
// ============================================================================
static int countBlock(void *data, lfs_block_t) {
  ++*(long *)data;
  return 0;
}
static long usedBlocks() {
  long used = 0;
  const int err = lfs_traverse(&chip::gLfs, countBlock, &used);
  if (err) chip::die("traverse", err);
  return used;
}

static void testDiskFull() {
  newServerChip();
  lfs_block_t root[2];
  chip::dirBlocks("/", root);

  // Fill the chip until two blocks are free, with files in /fs/history as a server's
  // history would (the root folder keeps room for one more name)
  std::vector<std::string> fillers;
  for (int i = 0;; ++i) {
    const long freeBlocks = (long)chip::gBlockCount - usedBlocks();
    if (freeBlocks <= 2) break;
    const size_t len = freeBlocks > 400 ? 1000000 : (freeBlocks > 40 ? 100000 : (freeBlocks > 4 ? 6000 : 3000));
    const std::string name = fmtStr("history/filler_%04d.bin", i);
    const Content c = fresh(len);
    const int err = saveTmpRename(name, c);
    if (err) {
      CHECK_MSG(err == LFS_ERR_NOSPC, "filling: %d", err);
      break;
    }
    gModel[name] = c;
    fillers.push_back(name);
    if (i > 5000) chip::die("the chip does not fill", 0);
  }
  const long freeBlocks = (long)chip::gBlockCount - usedBlocks();
  CHECK_MSG(freeBlocks >= 0 && freeBlocks <= 2, "%ld blocks free", freeBlocks);

  // A one-step save that needs more: it fails, the old contents stay, and the folder's
  // blocks are not erased once
  const Content before = gModel["sensor_registry.json"];
  for (int i = 0; i < 20; ++i) {
    chip::forgetErases();
    CHECK(saveOneStep("sensor_registry.json", fresh(14000)) == FAILED);
    CHECK_MSG(erasesOf(root) == 0, "a one-step save that failed erased the folder's blocks %u times", (unsigned)erasesOf(root));
    CHECK(holds("sensor_registry.json", before));
  }
  checkOthers("", "after one-step saves on a full disk");

  // A file of a few bytes fails the same way once no block is free at all: LittleFS takes
  // a block for the new contents at the write, not at the close. So on a full disk the
  // result is FAILED and not UNSURE, and the count of folder changes (none) is exact.
  for (int i = 0; (long)chip::gBlockCount - usedBlocks() > 0; ++i) {
    const std::string name = fmtStr("history/last_%04d.bin", i);
    const Content c = fresh(100);
    const int err = saveTmpRename(name, c);
    if (err) {
      CHECK_MSG(err == LFS_ERR_NOSPC, "filling the last blocks: %d", err);
      break;
    }
    gModel[name] = c;
    fillers.push_back(name);
    if (i > 10) chip::die("the last blocks do not fill", 0);
  }
  CHECK_MSG((long)chip::gBlockCount - usedBlocks() == 0, "%ld blocks free", (long)chip::gBlockCount - usedBlocks());
  const Content beat = gModel["server_heartbeat.json"];
  for (int i = 0; i < 5; ++i) {
    chip::forgetErases();
    CHECK(saveOneStep("server_heartbeat.json", fresh(22)) == FAILED);
    CHECK_MSG(erasesOf(root) == 0, "a small one-step save that failed erased the folder's blocks %u times",
              (unsigned)erasesOf(root));
    CHECK(holds("server_heartbeat.json", beat));
  }
  checkOthers("", "after small one-step saves on a full disk");

  // The same save by .tmp and rename fails too, and each try erases the folder's blocks
  // twice (the .tmp is made, then removed): why a failed save must not be tried again at
  // every pass of loop()
  chip::forgetErases();
  CHECK(saveTmpRename("sensor_registry.json", fresh(14000)) == LFS_ERR_NOSPC);
  CHECK_MSG(erasesOf(root) == flashsave::DIR_UPDATES_TMP_RENAME_FAILED, "%u erases for a failed save by .tmp and rename",
            (unsigned)erasesOf(root));
  CHECK(flashsave::DIR_UPDATES_TMP_RENAME_FAILED == 2);
  CHECK(holds("sensor_registry.json", before));
  CHECK(!exists("sensor_registry.json.tmp"));

  // A restart in that state
  CHECK(chip::mountFresh() == 0);
  checkOthers("", "full disk, after a restart");

  // Room again: the save goes through
  while (!fillers.empty() && (long)chip::gBlockCount - usedBlocks() < 8) {
    CHECK(lfs_remove(&chip::gLfs, fillers.back().c_str()) == 0);
    gModel.erase(fillers.back());
    fillers.pop_back();
  }
  CHECK((long)chip::gBlockCount - usedBlocks() >= 8);
  const Content after = fresh(14000);
  CHECK(saveOneStep("sensor_registry.json", after) == SAVED);
  gModel["sensor_registry.json"] = after;
  checkOthers("", "after room was made");
}

// ============================================================================
// The wait of a periodic save
// ============================================================================
static uint32_t gKey = 0;
static long gKeyCalls = 0;
static uint32_t keyHash() {
  ++gKeyCalls;
  return gKey;
}

static bool gMayNotWait = false;
static long gMayNotWaitCalls = 0;
static bool mayNotWait() {
  ++gMayNotWaitCalls;
  return gMayNotWait;
}

static const uint32_t MIN = 60000u;
static const flashsave::GateTimes kTimes = {5 * MIN, 60 * MIN, 5 * MIN, 30000u};

static void testGate() {
  // Until the file was written once, nothing is held and the key is not even taken
  {
    flashsave::SaveGate g;
    gKey = 1;
    gKeyCalls = 0;
    for (uint32_t t = 0; t < 3 * 60 * MIN; t += 1000) {
      CHECK(!flashsave::gateHolds(g, true, t, keyHash, kTimes));
    }
    CHECK(gKeyCalls == 0);
    CHECK(!flashsave::gateHolds(g, false, 0, keyHash, kTimes));
  }

  // Not dirty: nothing to hold
  {
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 1, 0);
    gKey = 2;
    gKeyCalls = 0;
    CHECK(!flashsave::gateHolds(g, false, 10 * MIN, keyHash, kTimes));
    CHECK(gKeyCalls == 0);
  }

  // Readings alone, an hour and more after the last write: saved 5 minutes after the
  // first of them arrived
  {
    flashsave::SaveGate g;
    const uint32_t t0 = 1000;
    flashsave::gateSaved(g, 7, t0);
    gKey = 7;
    const uint32_t first = t0 + 200 * MIN;
    for (uint32_t t = t0; t < first; t += 1000) {
      CHECK(!flashsave::gateHolds(g, false, t, keyHash, kTimes));
    }
    uint32_t released = 0;
    for (uint32_t t = first; t < first + 20 * MIN; t += 1000) {
      if (!flashsave::gateHolds(g, true, t, keyHash, kTimes)) {
        released = t;
        break;
      }
    }
    CHECK_MSG(released >= first + 5 * MIN && released <= first + 5 * MIN + kTimes.lookMs, "released %u ms after the first",
              (unsigned)(released - first));
  }

  // Readings alone, soon after a write: held until an hour after that write
  {
    flashsave::SaveGate g;
    const uint32_t t0 = 5000;
    flashsave::gateSaved(g, 7, t0);
    gKey = 7;
    const uint32_t first = t0 + 2 * MIN;
    uint32_t released = 0;
    for (uint32_t t = first; t < t0 + 3 * 60 * MIN; t += 1000) {
      if (!flashsave::gateHolds(g, true, t, keyHash, kTimes)) {
        released = t;
        break;
      }
    }
    CHECK_MSG(released >= t0 + 60 * MIN && released <= t0 + 60 * MIN + kTimes.lookMs, "released %u ms after the write",
              (unsigned)(released - t0));
    // And it stays released until the save is done
    CHECK(!flashsave::gateHolds(g, true, released + 1000, keyHash, kTimes));
    CHECK(!flashsave::gateHolds(g, true, released + 10 * MIN, keyHash, kTimes));
  }

  // Readings that arrive 58 minutes after a write: both waits count (5 minutes after the
  // first of them is later than the hour)
  {
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 0);
    gKey = 7;
    const uint32_t first = 58 * MIN;
    uint32_t released = 0;
    for (uint32_t t = first; t < 3 * 60 * MIN; t += 1000) {
      if (!flashsave::gateHolds(g, true, t, keyHash, kTimes)) {
        released = t;
        break;
      }
    }
    CHECK_MSG(released >= 63 * MIN && released <= 63 * MIN + kTimes.lookMs, "released at %u ms", (unsigned)released);
  }

  // Something that matters changed: saved as soon as the last write is 5 minutes old
  {
    flashsave::SaveGate g;
    const uint32_t t0 = 9000;
    flashsave::gateSaved(g, 7, t0);
    gKey = 8;
    // more than 5 minutes after the write: at once
    CHECK(!flashsave::gateHolds(g, true, t0 + 6 * MIN, keyHash, kTimes));

    flashsave::gateSaved(g, 8, t0 + 6 * MIN);
    gKey = 9;
    uint32_t released = 0;
    for (uint32_t t = t0 + 7 * MIN; t < t0 + 60 * MIN; t += 1000) {
      if (!flashsave::gateHolds(g, true, t, keyHash, kTimes)) {
        released = t;
        break;
      }
    }
    CHECK_MSG(released >= t0 + 11 * MIN && released <= t0 + 11 * MIN + kTimes.lookMs, "released %u ms after the write",
              (unsigned)(released - (t0 + 6 * MIN)));
  }

  // Readings wait, then something that matters changes: no longer held at the next look
  {
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 0);
    gKey = 7;
    for (uint32_t t = 10 * MIN; t < 20 * MIN; t += 1000) {
      CHECK(flashsave::gateHolds(g, true, t, keyHash, kTimes));
    }
    gKey = 8;
    uint32_t released = 0;
    for (uint32_t t = 20 * MIN; t < 30 * MIN; t += 1000) {
      if (!flashsave::gateHolds(g, true, t, keyHash, kTimes)) {
        released = t;
        break;
      }
    }
    CHECK_MSG(released >= 20 * MIN && released <= 20 * MIN + kTimes.lookMs, "released at %u ms", (unsigned)released);
    // ... and changes back: held again at the next look
    gKey = 7;
    bool heldAgain = false;
    for (uint32_t t = released + 1000; t < released + 2 * MIN; t += 1000) {
      heldAgain = flashsave::gateHolds(g, true, t, keyHash, kTimes);
      if (heldAgain) break;
    }
    CHECK(heldAgain);
  }

  // The key is taken at most once in 30 seconds while something waits
  {
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 0);
    gKey = 7;
    gKeyCalls = 0;
    for (uint32_t t = MIN; t < 31 * MIN; t += 10) {
      (void)flashsave::gateHolds(g, true, t, keyHash, kTimes);
    }
    CHECK_MSG(gKeyCalls >= 59 && gKeyCalls <= 61, "%ld looks in 30 minutes", gKeyCalls);
  }

  // A write in between (any save of the file) starts the waits anew
  {
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 0);
    gKey = 7;
    CHECK(flashsave::gateHolds(g, true, 30 * MIN, keyHash, kTimes));
    flashsave::gateSaved(g, 7, 50 * MIN);
    for (uint32_t t = 50 * MIN + 1000; t < 110 * MIN; t += 1000) {
      CHECK(flashsave::gateHolds(g, true, t, keyHash, kTimes));
    }
    uint32_t released = 0;
    for (uint32_t t = 110 * MIN; t < 120 * MIN; t += 1000) {
      if (!flashsave::gateHolds(g, true, t, keyHash, kTimes)) {
        released = t;
        break;
      }
    }
    CHECK_MSG(released >= 110 * MIN && released <= 110 * MIN + kTimes.lookMs, "released at %u ms", (unsigned)released);
  }

  // The flag goes down (the periodic block saved, or dropped it) and comes up again: the
  // 5 minutes count from the new first change
  {
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 0);
    gKey = 7;
    for (uint32_t t = 100 * MIN; t < 104 * MIN; t += 1000) {
      CHECK(flashsave::gateHolds(g, true, t, keyHash, kTimes));
    }
    CHECK(!flashsave::gateHolds(g, false, 104 * MIN, keyHash, kTimes));
    for (uint32_t t = 104 * MIN + 1000; t < 109 * MIN; t += 1000) {
      CHECK(flashsave::gateHolds(g, true, t, keyHash, kTimes));
    }
    uint32_t released = 0;
    for (uint32_t t = 109 * MIN; t < 112 * MIN; t += 1000) {
      if (!flashsave::gateHolds(g, true, t, keyHash, kTimes)) {
        released = t;
        break;
      }
    }
    CHECK_MSG(released >= 109 * MIN + 1000 && released <= 109 * MIN + 1000 + kTimes.lookMs, "released at %u ms",
              (unsigned)released);
  }

  // millis() wraps between the write and the readings (the server has run for 50 days
  // and more): the write still counts as long ago
  {
    flashsave::SaveGate g;
    const uint32_t t0 = 4000000000u;
    flashsave::gateSaved(g, 7, t0);
    gKey = 7;
    uint32_t t = t0;
    // 49.7 days and 30 minutes of passes, 10 seconds apart, nothing to save: by the clock
    // alone the write then looks 30 minutes old
    for (long pass = 0; pass < 429677L; ++pass) {
      t += 10000;
      (void)flashsave::gateHolds(g, false, t, keyHash, kTimes);
    }
    CHECK((uint32_t)(t - t0) > 29 * MIN && (uint32_t)(t - t0) < 31 * MIN);
    const uint32_t first = t;
    uint32_t waited = 0;
    for (; waited < 60 * MIN; waited += 1000) {
      if (!flashsave::gateHolds(g, true, first + waited, keyHash, kTimes)) break;
    }
    CHECK_MSG(waited >= 5 * MIN && waited <= 5 * MIN + kTimes.lookMs, "released after %u ms", (unsigned)waited);
  }

  // millis() wraps while readings wait
  {
    flashsave::SaveGate g;
    const uint32_t t0 = 0xFFFFFFFFu - 20 * MIN;
    flashsave::gateSaved(g, 7, t0);
    gKey = 7;
    uint32_t waited = 0;
    for (; waited < 3 * 60 * MIN; waited += 1000) {
      if (!flashsave::gateHolds(g, true, t0 + 2 * MIN + waited, keyHash, kTimes)) break;
    }
    CHECK_MSG(waited >= 58 * MIN && waited <= 58 * MIN + kTimes.lookMs, "released after %u ms", (unsigned)waited);
  }

  // No way to take the key: nothing is held
  {
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 0);
    CHECK(!flashsave::gateHolds(g, true, MIN, nullptr, kTimes));
  }

  // The waits to the millisecond, with a look at every call. A wait is over when its
  // time has passed in full, not a millisecond later
  static const flashsave::GateTimes kExact = {100, 1000, 50, 0};
  {
    // something that matters, 99 and 100 ms after the write
    flashsave::SaveGate a, b;
    flashsave::gateSaved(a, 7, 5000);
    flashsave::gateSaved(b, 7, 5000);
    gKey = 8;
    CHECK(flashsave::gateHolds(a, true, 5099, keyHash, kExact));
    CHECK(!flashsave::gateHolds(b, true, 5100, keyHash, kExact));
    CHECK(!flashsave::gateHolds(a, true, 5100, keyHash, kExact));
  }
  {
    // readings, 999 and 1000 ms after the write (they arrived long before)
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 5000);
    gKey = 7;
    CHECK(flashsave::gateHolds(g, true, 5010, keyHash, kExact));
    CHECK(flashsave::gateHolds(g, true, 5100, keyHash, kExact));  // the key's wait is not theirs
    CHECK(flashsave::gateHolds(g, true, 5999, keyHash, kExact));
    CHECK(!flashsave::gateHolds(g, true, 6000, keyHash, kExact));
  }
  {
    // readings, 49 and 50 ms after the first of them (the write is long ago)
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 0);
    gKey = 7;
    CHECK(!flashsave::gateHolds(g, false, 5000, keyHash, kExact));
    CHECK(flashsave::gateHolds(g, true, 6000, keyHash, kExact));
    CHECK(flashsave::gateHolds(g, true, 6049, keyHash, kExact));
    CHECK(!flashsave::gateHolds(g, true, 6050, keyHash, kExact));
  }
  {
    // the 50 ms are the readings' own: something that matters does not wait for them
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 0);
    gKey = 8;
    CHECK(!flashsave::gateHolds(g, true, 6000, keyHash, kExact));
  }

  // A wait that is over stays over when millis() wraps. The times below are 49.7 days
  // apart where they go backwards
  {
    // the key's 100 ms
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 5000);
    gKey = 7;
    CHECK(!flashsave::gateHolds(g, false, 5100, keyHash, kExact));
    gKey = 8;
    CHECK(!flashsave::gateHolds(g, true, 5050, keyHash, kExact));
  }
  {
    // the readings' 1000 ms
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 5000);
    gKey = 7;
    CHECK(!flashsave::gateHolds(g, false, 6000, keyHash, kExact));
    CHECK(flashsave::gateHolds(g, true, 5500, keyHash, kExact));  // their own 50 ms begin
    CHECK(!flashsave::gateHolds(g, true, 5550, keyHash, kExact));
  }
  {
    // the 50 ms after the first of the readings
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 0);
    gKey = 7;
    CHECK(!flashsave::gateHolds(g, false, 5000, keyHash, kExact));
    CHECK(flashsave::gateHolds(g, true, 6000, keyHash, kExact));
    CHECK(!flashsave::gateHolds(g, true, 6050, keyHash, kExact));
    CHECK(!flashsave::gateHolds(g, true, 6010, keyHash, kExact));
  }

  // The clock value of a look can be older than the write: loop() reads millis() once
  // per pass, and a handler may save the file later in the same pass. That is an age of
  // nothing, not of 49 days: the waits begin at the write
  {
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 5000);
    gKey = 8;
    CHECK(flashsave::gateHolds(g, true, 4990, keyHash, kExact));
    CHECK(flashsave::gateHolds(g, true, 5000, keyHash, kExact));
    CHECK(flashsave::gateHolds(g, true, 5099, keyHash, kExact));
    CHECK(!flashsave::gateHolds(g, true, 5100, keyHash, kExact));
  }
  {
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 5000);
    gKey = 7;
    CHECK(flashsave::gateHolds(g, true, 4700, keyHash, kExact));  // 300 ms before the write
    CHECK(flashsave::gateHolds(g, true, 5999, keyHash, kExact));
    CHECK(!flashsave::gateHolds(g, true, 6000, keyHash, kExact));
  }
  {
    // ... also when nothing is dirty at that look, and across the clock's wrap
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 100);
    gKey = 7;
    CHECK(!flashsave::gateHolds(g, false, 0xFFFFFF00u, keyHash, kExact));  // 356 ms before the write
    gKey = 8;
    CHECK(flashsave::gateHolds(g, true, 150, keyHash, kExact));
    CHECK(!flashsave::gateHolds(g, true, 200, keyHash, kExact));
  }
  {
    // Half the clock's range is the limit: a write of 24 days ago and less is old
    flashsave::SaveGate a, b;
    flashsave::gateSaved(a, 7, 1000);
    flashsave::gateSaved(b, 7, 1000);
    gKey = 8;
    CHECK(!flashsave::gateHolds(a, true, 1000u + 0x7FFFFFFFu, keyHash, kExact));
    CHECK(flashsave::gateHolds(b, true, 1000u + 0x80000000u, keyHash, kExact));
  }

  // A write while a change waits (another save of the file): what is dirty after it is a
  // new change, and its 50 ms begin when it is first seen
  {
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 0);
    gKey = 7;
    CHECK(flashsave::gateHolds(g, true, 10, keyHash, kExact));
    flashsave::gateSaved(g, 7, 20);
    CHECK(flashsave::gateHolds(g, true, 1020, keyHash, kExact));  // the 1000 ms are over, the 50 are not
    CHECK(flashsave::gateHolds(g, true, 1069, keyHash, kExact));
    CHECK(!flashsave::gateHolds(g, true, 1070, keyHash, kExact));
  }

  // The 50 ms are each change's own: one that has waited them does not spare the next
  // one its wait, whether the flag went down in between or the file was written
  {
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 0);
    gKey = 7;
    CHECK(!flashsave::gateHolds(g, false, 5000, keyHash, kExact));
    CHECK(flashsave::gateHolds(g, true, 6000, keyHash, kExact));
    CHECK(!flashsave::gateHolds(g, true, 6050, keyHash, kExact));
    CHECK(!flashsave::gateHolds(g, false, 6051, keyHash, kExact));
    CHECK(flashsave::gateHolds(g, true, 7000, keyHash, kExact));
    CHECK(flashsave::gateHolds(g, true, 7049, keyHash, kExact));
    CHECK(!flashsave::gateHolds(g, true, 7050, keyHash, kExact));
    flashsave::gateSaved(g, 7, 7051);
    CHECK(flashsave::gateHolds(g, true, 8051, keyHash, kExact));  // the 1000 ms are over, the 50 are not
    CHECK(flashsave::gateHolds(g, true, 8100, keyHash, kExact));
    CHECK(!flashsave::gateHolds(g, true, 8101, keyHash, kExact));
  }

  // The looks: one when a change begins to wait, the next one 10 ms later and not before
  static const flashsave::GateTimes kLook = {100, 1000, 50, 10};
  {
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 0);
    gKey = 7;
    gKeyCalls = 0;
    CHECK(flashsave::gateHolds(g, true, 2000, keyHash, kLook));
    CHECK(gKeyCalls == 1);
    CHECK(flashsave::gateHolds(g, true, 2009, keyHash, kLook));
    CHECK(gKeyCalls == 1);
    CHECK(flashsave::gateHolds(g, true, 2010, keyHash, kLook));
    CHECK(gKeyCalls == 2);
    // between two looks the answer is the last look's, whatever changed since
    gKey = 8;
    CHECK(flashsave::gateHolds(g, true, 2019, keyHash, kLook));
    CHECK(gKeyCalls == 2);
    CHECK(!flashsave::gateHolds(g, true, 2020, keyHash, kLook));
    CHECK(gKeyCalls == 3);
    gKey = 7;
    CHECK(!flashsave::gateHolds(g, true, 2029, keyHash, kLook));
    CHECK(gKeyCalls == 3);
  }
  {
    // A look's answer is for the change that was waiting then. One that begins to wait
    // right after a save gets a look of its own, though the last look is not 10 ms ago:
    // the last answer here was "save", and readings alone must wait
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 0);
    gKey = 7;
    CHECK(flashsave::gateHolds(g, true, 2000, keyHash, kLook));
    CHECK(!flashsave::gateHolds(g, true, 2050, keyHash, kLook));
    flashsave::gateSaved(g, 7, 2051);
    gKeyCalls = 0;
    CHECK(flashsave::gateHolds(g, true, 2052, keyHash, kLook));
    CHECK(gKeyCalls == 1);
  }
  {
    // The same when the flag only went down in between (the periodic block dropped it)
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 0);
    gKey = 8;
    CHECK(!flashsave::gateHolds(g, true, 2000, keyHash, kLook));  // "save": the key changed
    CHECK(!flashsave::gateHolds(g, false, 2001, keyHash, kLook));
    gKey = 7;
    gKeyCalls = 0;
    CHECK(flashsave::gateHolds(g, true, 2002, keyHash, kLook));  // readings, 2 ms old
    CHECK(gKeyCalls == 1);
    // ... and their 50 ms begin at 2002, not at 2000
    CHECK(flashsave::gateHolds(g, true, 2051, keyHash, kLook));
    CHECK(!flashsave::gateHolds(g, true, 2061, keyHash, kLook));  // the next look
  }
}

// A reading that may not wait for the hour (the caller's `mayNotWait`: in the sketch, a
// report that ends a long silence). It waits its 5 minutes with the other parts of its
// report, and no longer.
static void testGateMayNotWait() {
  // Soon after a write: released 5 minutes after the first of the readings, not an hour
  // after the write
  {
    flashsave::SaveGate g;
    const uint32_t t0 = 5000;
    flashsave::gateSaved(g, 7, t0);
    gKey = 7;
    gMayNotWait = true;
    const uint32_t first = t0 + 2 * MIN;
    uint32_t released = 0;
    for (uint32_t t = first; t < t0 + 3 * 60 * MIN; t += 1000) {
      if (!flashsave::gateHolds(g, true, t, keyHash, kTimes, mayNotWait)) {
        released = t;
        break;
      }
    }
    CHECK_MSG(released >= first + 5 * MIN && released <= first + 5 * MIN + kTimes.lookMs, "released %u ms after the first",
              (unsigned)(released - first));
    // And it stays released until the save is done
    CHECK(!flashsave::gateHolds(g, true, released + 1000, keyHash, kTimes, mayNotWait));
    CHECK(!flashsave::gateHolds(g, true, released + 10 * MIN, keyHash, kTimes, mayNotWait));
    // The same readings without that word wait for the hour
    flashsave::SaveGate h;
    flashsave::gateSaved(h, 7, t0);
    gMayNotWait = false;
    released = 0;
    for (uint32_t t = first; t < t0 + 3 * 60 * MIN; t += 1000) {
      if (!flashsave::gateHolds(h, true, t, keyHash, kTimes, mayNotWait)) {
        released = t;
        break;
      }
    }
    CHECK_MSG(released >= t0 + 60 * MIN && released <= t0 + 60 * MIN + kTimes.lookMs, "released %u ms after the write",
              (unsigned)(released - t0));
  }

  // Readings have waited 20 minutes when one arrives that may not wait: released at the
  // next look, since their own 5 minutes are long over
  {
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 0);
    gKey = 7;
    gMayNotWait = false;
    for (uint32_t t = 2 * MIN; t < 22 * MIN; t += 1000) {
      CHECK(flashsave::gateHolds(g, true, t, keyHash, kTimes, mayNotWait));
    }
    gMayNotWait = true;
    uint32_t released = 0;
    for (uint32_t t = 22 * MIN; t < 60 * MIN; t += 1000) {
      if (!flashsave::gateHolds(g, true, t, keyHash, kTimes, mayNotWait)) {
        released = t;
        break;
      }
    }
    CHECK_MSG(released >= 22 * MIN && released <= 22 * MIN + kTimes.lookMs, "released at %u ms", (unsigned)released);
    // ... and when the caller takes the word back before a save, the readings wait again
    gMayNotWait = false;
    bool heldAgain = false;
    for (uint32_t t = released + 1000; t < released + 2 * MIN; t += 1000) {
      heldAgain = flashsave::gateHolds(g, true, t, keyHash, kTimes, mayNotWait);
      if (heldAgain) break;
    }
    CHECK(heldAgain);
  }

  // The caller is asked at a look and not between two, not while nothing is dirty, not
  // before the file's first write, and not when the key changed (that decides alone)
  {
    flashsave::SaveGate g;
    gKey = 7;
    gMayNotWait = true;
    gMayNotWaitCalls = 0;
    for (uint32_t t = 0; t < 10 * MIN; t += 1000) {
      CHECK(!flashsave::gateHolds(g, true, t, keyHash, kTimes, mayNotWait));  // never written: nothing waits
    }
    CHECK(gMayNotWaitCalls == 0);
    flashsave::gateSaved(g, 7, 10 * MIN);
    for (uint32_t t = 10 * MIN; t < 20 * MIN; t += 1000) {
      CHECK(!flashsave::gateHolds(g, false, t, keyHash, kTimes, mayNotWait));
    }
    CHECK(gMayNotWaitCalls == 0);
    gMayNotWait = false;
    gKeyCalls = 0;
    for (uint32_t t = 20 * MIN; t < 50 * MIN; t += 10) {
      (void)flashsave::gateHolds(g, true, t, keyHash, kTimes, mayNotWait);
    }
    CHECK_MSG(gMayNotWaitCalls >= 59 && gMayNotWaitCalls <= 61 && gMayNotWaitCalls == gKeyCalls, "%ld asks, %ld looks in 30 minutes",
              gMayNotWaitCalls, gKeyCalls);
    gKey = 8;
    gMayNotWaitCalls = 0;
    for (uint32_t t = 50 * MIN; t < 55 * MIN; t += 1000) {
      CHECK(!flashsave::gateHolds(g, true, t, keyHash, kTimes, mayNotWait));  // the key changed, the write is old
    }
    CHECK(gMayNotWaitCalls == 0);
  }

  // To the millisecond, with a look at every call
  static const flashsave::GateTimes kExact = {100, 1000, 50, 0};
  {
    // its 50 ms, soon after a write: 49 and 50 ms after the first of the readings
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 5000);
    gKey = 7;
    gMayNotWait = true;
    CHECK(flashsave::gateHolds(g, true, 5010, keyHash, kExact, mayNotWait));
    CHECK(flashsave::gateHolds(g, true, 5059, keyHash, kExact, mayNotWait));
    CHECK(!flashsave::gateHolds(g, true, 5060, keyHash, kExact, mayNotWait));
  }
  {
    // the key's 100 ms are not its own: it does not wait for them
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 5000);
    gKey = 7;
    gMayNotWait = true;
    CHECK(flashsave::gateHolds(g, true, 5000, keyHash, kExact, mayNotWait));
    CHECK(!flashsave::gateHolds(g, true, 5050, keyHash, kExact, mayNotWait));
  }
  {
    // something that matters changed as well: the key's rule, 100 ms after the write, and
    // not the 50 ms of the readings
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 5000);
    gKey = 8;
    gMayNotWait = true;
    CHECK(flashsave::gateHolds(g, true, 5010, keyHash, kExact, mayNotWait));
    CHECK(flashsave::gateHolds(g, true, 5099, keyHash, kExact, mayNotWait));
    CHECK(!flashsave::gateHolds(g, true, 5100, keyHash, kExact, mayNotWait));
  }
  {
    // after the save the next readings wait as usual, each wait its own
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 5000);
    gKey = 7;
    gMayNotWait = true;
    CHECK(flashsave::gateHolds(g, true, 5010, keyHash, kExact, mayNotWait));
    CHECK(!flashsave::gateHolds(g, true, 5060, keyHash, kExact, mayNotWait));
    flashsave::gateSaved(g, 7, 5061);
    gMayNotWait = false;
    CHECK(flashsave::gateHolds(g, true, 5070, keyHash, kExact, mayNotWait));
    CHECK(flashsave::gateHolds(g, true, 6060, keyHash, kExact, mayNotWait));
    CHECK(!flashsave::gateHolds(g, true, 6061, keyHash, kExact, mayNotWait));
  }
  {
    // holdFlag() passes the caller's word on
    flashsave::SaveGate g;
    flashsave::gateSaved(g, 7, 5000);
    gKey = 7;
    gMayNotWait = true;
    bool dirty = true;
    CHECK(flashsave::holdFlag(g, dirty, 5010, keyHash, kExact, mayNotWait) && !dirty);
    dirty = true;
    CHECK(!flashsave::holdFlag(g, dirty, 5060, keyHash, kExact, mayNotWait) && dirty);
    // and without one, readings wait for the 1000 ms
    flashsave::SaveGate h;
    flashsave::gateSaved(h, 7, 5000);
    dirty = true;
    CHECK(flashsave::holdFlag(h, dirty, 5010, keyHash, kExact) && !dirty);
    dirty = true;
    CHECK(flashsave::holdFlag(h, dirty, 5060, keyHash, kExact) && !dirty);
    dirty = true;
    CHECK(!flashsave::holdFlag(h, dirty, 6000, keyHash, kExact) && dirty);
  }
  gMayNotWait = false;

  // behindBy(): the file's time is more than the limit behind the time in RAM
  {
    const double day0 = 1796000000.0;  // 2026-11-30
    CHECK(!flashsave::behindBy(day0, day0, 21600));
    CHECK(!flashsave::behindBy(day0 + 21600.0, day0, 21600));  // six hours to the second: not more
    CHECK(flashsave::behindBy(day0 + 21601.0, day0, 21600));
    CHECK(flashsave::behindBy(day0 + 21600.5, day0, 21600));
    CHECK(!flashsave::behindBy(day0 + 21599.0, day0, 21600));
    CHECK(!flashsave::behindBy(day0, day0 + 86400.0, 21600));  // the file is ahead (a note with an older time)
    CHECK(flashsave::behindBy(day0, 0.0, 21600));              // the file has no time for it
    CHECK(!flashsave::behindBy(0.0, 0.0, 21600));              // no time in RAM (the clock is not set)
    CHECK(!flashsave::behindBy(0.0, day0, 21600));
    CHECK(!flashsave::behindBy(-5.0, -100000.0, 21600));       // nothing below 0 is a time
    CHECK(!flashsave::behindBy(0.0, -100000.0, 21600));        // and no time in RAM is ahead of none
    CHECK(flashsave::behindBy(1.0, 0.0, 0));
    CHECK(!flashsave::behindBy(day0 + 4000000000.0, day0, 4294967295u));  // the limit is not cut short
    CHECK(flashsave::behindBy(day0 + 4294967296.0, day0, 4294967295u));
  }
}

// ----------------------------------------------------------------------------
// The gate around the sketch's periodic block
// ----------------------------------------------------------------------------
// The block is a copy of the lines in loop() (master's, and the form pull request 331
// gives them: one deadline for both files), with the lines this change puts before and
// after it. The save functions stand for saveSensorRegistry() and
// saveClientMetadataCache(), which reach flashNoteRamImageSaved() through
// posix_write_file(): the gate is told, the file's dirty flag goes down, and the file is
// no longer behind any sensor's last report. `gLeaveFlagsUp` is the sketch before it
// lowered the flag there.
namespace sketch {
static const unsigned long REGISTRY_SAVE_INTERVAL_MS = 300000UL;
static const flashsave::GateTimes kRegistryTimes = {300000u, 3600000u, 300000u, 30000u};
static const flashsave::GateTimes kMetadataTimes = {300000u, 21600000u, 300000u, 30000u};
static bool gSensorRegistryDirty, gClientMetadataDirty;
static unsigned long gLastRegistrySaveMillis;
static flashsave::SaveGate gRegistryGate, gMetadataGate;
static uint32_t gRegistryKey, gMetadataKey;
static uint32_t gClock;
static std::vector<uint32_t> gRegistrySaves, gMetadataSaves;  // when
static bool gRegistryBehind;  // a report is unsaved that ends a long silence (sensorRegistryBehind())
static bool gLeaveFlagsUp;
static uint32_t registryKeyHash() { return gRegistryKey; }
static uint32_t metadataKeyHash() { return gMetadataKey; }
static bool registryBehind() { return gRegistryBehind; }
static void saveSensorRegistry() {
  gRegistrySaves.push_back(gClock);
  gRegistryBehind = false;
  flashsave::gateSaved(gRegistryGate, gRegistryKey, gClock);
  if (!gLeaveFlagsUp) gSensorRegistryDirty = false;
}
static void saveClientMetadataCache() {
  gMetadataSaves.push_back(gClock);
  flashsave::gateSaved(gMetadataGate, gMetadataKey, gClock);
  if (!gLeaveFlagsUp) gClientMetadataDirty = false;
}

static void loopPass(unsigned long now, bool as331) {
  gClock = (uint32_t)now;
  const bool registrySaveHeld = flashsave::holdFlag(gRegistryGate, gSensorRegistryDirty, (uint32_t)now, registryKeyHash,
                                                    kRegistryTimes, registryBehind);
  const bool metadataSaveHeld =
      flashsave::holdFlag(gMetadataGate, gClientMetadataDirty, (uint32_t)now, metadataKeyHash, kMetadataTimes);

  if (!as331) {
    // Periodic sensor registry save (when dirty, every 5 minutes)
    if (gSensorRegistryDirty && (now - gLastRegistrySaveMillis > REGISTRY_SAVE_INTERVAL_MS)) {
      gLastRegistrySaveMillis = now;
      saveSensorRegistry();
      gSensorRegistryDirty = false;
    }

    // Periodic client metadata save (when dirty, piggyback on same interval)
    if (gClientMetadataDirty && (now - gLastRegistrySaveMillis > REGISTRY_SAVE_INTERVAL_MS)) {
      saveClientMetadataCache();
      gClientMetadataDirty = false;
    }
  } else {
    if ((gSensorRegistryDirty || gClientMetadataDirty) && (now - gLastRegistrySaveMillis > REGISTRY_SAVE_INTERVAL_MS)) {
      gLastRegistrySaveMillis = now;
      if (gSensorRegistryDirty) {
        saveSensorRegistry();
        gSensorRegistryDirty = false;
      }
      if (gClientMetadataDirty) {
        saveClientMetadataCache();
        gClientMetadataDirty = false;
      }
    }
  }

  if (registrySaveHeld) gSensorRegistryDirty = true;
  if (metadataSaveHeld) gClientMetadataDirty = true;
}

static void reset() {
  gSensorRegistryDirty = gClientMetadataDirty = false;
  gLastRegistrySaveMillis = 0;
  gRegistryGate = flashsave::SaveGate();
  gMetadataGate = flashsave::SaveGate();
  gRegistryKey = gMetadataKey = 100;
  gClock = 0;
  gRegistrySaves.clear();
  gMetadataSaves.clear();
  gRegistryBehind = false;
  gLeaveFlagsUp = false;
}

// A save made at once, outside the periodic block (a snooze, the expected firmware
// version): the sketch raises the flag and saves.
static void eagerRegistrySave(unsigned long now) {
  gClock = (uint32_t)now;
  gSensorRegistryDirty = true;
  saveSensorRegistry();
}
static void eagerMetadataSave(unsigned long now) {
  gClock = (uint32_t)now;
  gClientMetadataDirty = true;
  saveClientMetadataCache();
}
}  // namespace sketch

static void testGateInLoop() {
  using namespace sketch;
  const unsigned long HOUR = 3600000UL, DAY = 24 * HOUR;

  for (int as331 = 0; as331 < 2; ++as331) {
    // A client that reports every 2 minutes, readings only, for a day: the registry is
    // saved about once an hour and the metadata about once in six, where both were saved
    // every 5 minutes; the flags are up whenever something waits
    reset();
    for (unsigned long now = 0; now < DAY; now += 500) {
      if (now % 120000UL == 0) {
        gSensorRegistryDirty = true;
        gClientMetadataDirty = true;
      }
      loopPass(now, as331 != 0);
      // After the block the flags tell the truth: up while a reading waits
      if (now % 120000UL == 0) {
        CHECK(gSensorRegistryDirty || (!gRegistrySaves.empty() && gRegistrySaves.back() == (uint32_t)now));
        CHECK(gClientMetadataDirty || (!gMetadataSaves.empty() && gMetadataSaves.back() == (uint32_t)now));
      }
    }
    CHECK_MSG(gRegistrySaves.size() >= 23 && gRegistrySaves.size() <= 25, "%zu registry saves in a day (form %d)",
              gRegistrySaves.size(), as331);
    CHECK_MSG(gMetadataSaves.size() >= 4 && gMetadataSaves.size() <= 6, "%zu metadata saves in a day (form %d)",
              gMetadataSaves.size(), as331);
    for (size_t i = 2; i < gRegistrySaves.size(); ++i) {
      CHECK(gRegistrySaves[i] - gRegistrySaves[i - 1] >= HOUR);
      CHECK(gRegistrySaves[i] - gRegistrySaves[i - 1] <= HOUR + 6 * 60000UL);
    }
    for (size_t i = 2; i < gMetadataSaves.size(); ++i) {
      CHECK(gMetadataSaves[i] - gMetadataSaves[i - 1] >= 6 * HOUR);
      CHECK(gMetadataSaves[i] - gMetadataSaves[i - 1] <= 6 * HOUR + 11 * 60000UL);
    }

    // One report a day (a quiet server): saved 5 minutes after it arrived, as before
    reset();
    for (unsigned long now = 0; now < 4 * DAY; now += 500) {
      if (now % DAY == 6 * HOUR) {
        gSensorRegistryDirty = true;
        gClientMetadataDirty = true;
      }
      loopPass(now, as331 != 0);
    }
    CHECK_MSG(gRegistrySaves.size() == 4, "%zu registry saves in 4 days (form %d)", gRegistrySaves.size(), as331);
    for (size_t i = 0; i < gRegistrySaves.size(); ++i) {
      const unsigned long arrived = (unsigned long)i * DAY + 6 * HOUR;
      CHECK_MSG(gRegistrySaves[i] >= arrived && gRegistrySaves[i] <= arrived + 6 * 60000UL, "day %zu: saved %lu ms after",
                i, (unsigned long)gRegistrySaves[i] - arrived);
    }
    CHECK_MSG(gMetadataSaves.size() == 4, "%zu metadata saves in 4 days (form %d)", gMetadataSaves.size(), as331);
    for (size_t i = 0; i < gMetadataSaves.size(); ++i) {
      const unsigned long arrived = (unsigned long)i * DAY + 6 * HOUR;
      CHECK_MSG(gMetadataSaves[i] >= arrived && gMetadataSaves[i] <= arrived + 11 * 60000UL, "day %zu: saved %lu ms after",
                i, (unsigned long)gMetadataSaves[i] - arrived);
    }

    // An alarm (something that matters) in the stream of readings: saved within the
    // block's own 5 minutes, although the hour is not over
    reset();
    unsigned long alarmAt = 0;
    for (unsigned long now = 0; now < 6 * HOUR; now += 500) {
      if (now % 120000UL == 0) {
        gSensorRegistryDirty = true;
        gClientMetadataDirty = true;
      }
      if (now == 3 * HOUR + 20 * 60000UL) {
        gRegistryKey = 101;
        gMetadataKey = 101;
        gSensorRegistryDirty = true;
        gClientMetadataDirty = true;
        alarmAt = now;
      }
      loopPass(now, as331 != 0);
    }
    bool registrySoon = false, metadataSoon = false;
    for (uint32_t t : gRegistrySaves) {
      if (t >= alarmAt && t <= alarmAt + 6 * 60000UL) registrySoon = true;
    }
    for (uint32_t t : gMetadataSaves) {
      if (t >= alarmAt && t <= alarmAt + 11 * 60000UL) metadataSoon = true;
    }
    CHECK_MSG(registrySoon, "the registry was not saved soon after the alarm (form %d)", as331);
    CHECK_MSG(metadataSoon, "the metadata was not saved soon after the alarm (form %d)", as331);

    // Whatever waits is saved in the end: marks stop, and an hour (six) later nothing waits
    reset();
    for (unsigned long now = 0; now < 2 * DAY; now += 500) {
      if (now < 3 * HOUR && now % 60000UL == 0) {
        gSensorRegistryDirty = true;
        gClientMetadataDirty = true;
      }
      loopPass(now, as331 != 0);
      if (now == 3 * HOUR + HOUR + 6 * 60000UL) CHECK(!gSensorRegistryDirty);
      if (now == 3 * HOUR + 6 * HOUR + 11 * 60000UL) CHECK(!gClientMetadataDirty);
    }
    CHECK(!gSensorRegistryDirty && !gClientMetadataDirty);

    // A save from elsewhere while the flag is held (a snooze, a removal: the sketch saves
    // at once): the periodic save then waits its hour again, with the flag left up after
    // that save (the sketch as it was) or lowered
    for (int leaveUp = 0; leaveUp < 2; ++leaveUp) {
      reset();
      gLeaveFlagsUp = leaveUp != 0;
      for (unsigned long now = 0; now < 10 * HOUR; now += 500) {
        if (now % 120000UL == 0) gSensorRegistryDirty = true;
        if (now == 5 * HOUR + 30 * 60000UL) {
          gClock = (uint32_t)now;
          saveSensorRegistry();  // eager
        }
        loopPass(now, as331 != 0);
      }
      bool eagerSeen = false;
      for (size_t i = 2; i < gRegistrySaves.size(); ++i) {
        const bool eager = gRegistrySaves[i] == 5 * HOUR + 30 * 60000UL;
        if (eager) eagerSeen = true;
        if (!eager) CHECK(gRegistrySaves[i] - gRegistrySaves[i - 1] >= HOUR);
      }
      CHECK(eagerSeen);
    }

    // A save made at once with nothing else waiting (a snooze on a quiet evening, the
    // expected firmware version): that is the only save. With the flag left up after it,
    // as the sketch did, the periodic save wrote the same contents once more, an hour
    // (six) later.
    for (int leaveUp = 0; leaveUp < 2; ++leaveUp) {
      reset();
      gLeaveFlagsUp = leaveUp != 0;
      // The server has run for a while and both files were saved once
      gSensorRegistryDirty = gClientMetadataDirty = true;
      for (unsigned long now = 0; now < HOUR; now += 500) loopPass(now, as331 != 0);
      CHECK(gRegistrySaves.size() == 1 && gMetadataSaves.size() == 1);
      CHECK(!gSensorRegistryDirty && !gClientMetadataDirty);
      const unsigned long at = HOUR + 17 * 60000UL;
      for (unsigned long now = HOUR; now < 12 * HOUR; now += 500) {
        if (now == at) {
          eagerRegistrySave(now);
          eagerMetadataSave(now);
          CHECK(gSensorRegistryDirty == (leaveUp != 0));
          CHECK(gClientMetadataDirty == (leaveUp != 0));
        }
        loopPass(now, as331 != 0);
      }
      if (leaveUp == 0) {
        CHECK_MSG(gRegistrySaves.size() == 2, "%zu registry saves (form %d)", gRegistrySaves.size(), as331);
        CHECK_MSG(gMetadataSaves.size() == 2, "%zu metadata saves (form %d)", gMetadataSaves.size(), as331);
      } else {
        CHECK_MSG(gRegistrySaves.size() == 3, "%zu registry saves, flag left up (form %d)", gRegistrySaves.size(), as331);
        CHECK_MSG(gMetadataSaves.size() == 3, "%zu metadata saves, flag left up (form %d)", gMetadataSaves.size(), as331);
        if (gRegistrySaves.size() == 3) {
          CHECK(gRegistrySaves[2] - at >= HOUR && gRegistrySaves[2] - at <= HOUR + 6 * 60000UL);
        }
        if (gMetadataSaves.size() == 3) {
          CHECK(gMetadataSaves[2] - at >= 6 * HOUR && gMetadataSaves[2] - at <= 6 * HOUR + 11 * 60000UL);
        }
      }
      CHECK(!gSensorRegistryDirty && !gClientMetadataDirty);
    }

    // A report in two parts that begins 10 seconds before the hour after a save made at
    // once is over: both parts go in one save, 5 minutes after the first. With the flag
    // left up after that save, the wait had begun with it: the first part was saved alone
    // as soon as the hour was over, and the second part waited an hour more.
    for (int leaveUp = 0; leaveUp < 2; ++leaveUp) {
      reset();
      gLeaveFlagsUp = leaveUp != 0;
      gSensorRegistryDirty = true;
      for (unsigned long now = 0; now < HOUR; now += 500) loopPass(now, as331 != 0);
      CHECK(gRegistrySaves.size() == 1);
      const unsigned long at = HOUR + 17 * 60000UL;
      const unsigned long part1 = at + HOUR - 10000UL, part2 = at + HOUR + 10000UL;
      for (unsigned long now = HOUR; now < 5 * HOUR; now += 500) {
        if (now == at) eagerRegistrySave(now);
        if (now == part1 || now == part2) gSensorRegistryDirty = true;
        loopPass(now, as331 != 0);
      }
      if (leaveUp == 0) {
        CHECK_MSG(gRegistrySaves.size() == 3, "%zu registry saves (form %d)", gRegistrySaves.size(), as331);
        if (gRegistrySaves.size() == 3) {
          CHECK_MSG(gRegistrySaves[2] >= part1 + 5 * 60000UL && gRegistrySaves[2] <= part1 + 5 * 60000UL + 31000UL,
                    "saved %lu ms after the first part (form %d)", (unsigned long)gRegistrySaves[2] - part1, as331);
          CHECK(gRegistrySaves[2] > part2);
        }
      } else {
        // the first part alone, within a look of the hour's end; then the second, an hour on
        CHECK_MSG(gRegistrySaves.size() == 4, "%zu registry saves, flag left up (form %d)", gRegistrySaves.size(), as331);
        if (gRegistrySaves.size() == 4) {
          CHECK(gRegistrySaves[2] >= at + HOUR && gRegistrySaves[2] <= at + HOUR + 31000UL);
          CHECK(gRegistrySaves[3] - gRegistrySaves[2] >= HOUR);
        }
      }
    }

    // A report that ends a long silence, one minute after a periodic save: on the chip 5
    // minutes after it came (and a look, and the block's own 5 minutes), where a reading
    // of a sensor that reports all day waits for the hour
    for (int behind = 0; behind < 2; ++behind) {
      reset();
      gSensorRegistryDirty = true;
      for (unsigned long now = 0; now < HOUR; now += 500) loopPass(now, as331 != 0);
      CHECK(gRegistrySaves.size() == 1);
      // readings of other sensors, saved by the periodic save at about 2 hours
      const unsigned long other = HOUR + 50 * 60000UL;
      unsigned long reportAt = 0;
      for (unsigned long now = HOUR; now < 6 * HOUR; now += 500) {
        if (now == other) gSensorRegistryDirty = true;
        if (reportAt == 0 && gRegistrySaves.size() == 2 && now >= gRegistrySaves[1] + 60000UL) {
          reportAt = now;
          gSensorRegistryDirty = true;
          gRegistryBehind = behind != 0;
        }
        loopPass(now, as331 != 0);
      }
      CHECK(reportAt != 0);
      CHECK_MSG(gRegistrySaves.size() == 3, "%zu registry saves (form %d, behind %d)", gRegistrySaves.size(), as331, behind);
      if (gRegistrySaves.size() == 3 && reportAt != 0) {
        const unsigned long waited = (unsigned long)gRegistrySaves[2] - reportAt;
        if (behind != 0) {
          CHECK_MSG(waited >= 5 * 60000UL && waited <= 5 * 60000UL + 31000UL, "waited %lu ms (form %d)", waited, as331);
        } else {
          CHECK_MSG(waited >= 59 * 60000UL && waited <= 59 * 60000UL + 31000UL, "waited %lu ms (form %d)", waited, as331);
        }
      }
      CHECK(!gSensorRegistryDirty && !gRegistryBehind);
    }

    // The same while readings of other sensors already wait: nothing more to settle, so
    // the report is on the chip within a look. Without it, those readings wait on.
    for (int behind = 0; behind < 2; ++behind) {
      reset();
      gSensorRegistryDirty = true;
      for (unsigned long now = 0; now < HOUR; now += 500) loopPass(now, as331 != 0);
      CHECK(gRegistrySaves.size() == 1);
      const unsigned long reportAt = HOUR + 40 * 60000UL;
      for (unsigned long now = HOUR; now < 3 * HOUR; now += 500) {
        if (now >= HOUR + 10 * 60000UL && now % 120000UL == 0) gSensorRegistryDirty = true;
        if (now == reportAt) {
          gSensorRegistryDirty = true;
          gRegistryBehind = behind != 0;
        }
        loopPass(now, as331 != 0);
      }
      // The first reading after the hour was saved at 1:15, so the next is due at 2:15
      CHECK(gRegistrySaves.size() >= 3);
      if (gRegistrySaves.size() >= 3) {
        CHECK(gRegistrySaves[1] < reportAt - 20 * 60000UL);
        const long after = (long)gRegistrySaves[2] - (long)reportAt;
        if (behind != 0) {
          CHECK_MSG(after >= 0 && after <= 31000L, "saved %ld ms after the report (form %d)", after, as331);
        } else {
          CHECK_MSG(after >= 30 * 60000L && after <= 36 * 60000L, "saved %ld ms after a plain reading (form %d)", after, as331);
        }
      }
    }
  }
}

// ============================================================================
// The wait after a save that failed
// ============================================================================
static void testRetry() {
  const uint32_t WAIT = 5 * MIN;
  flashsave::Retry r;
  // Nothing failed yet: a save may be tried at any time
  CHECK(flashsave::retryDue(r, 0, WAIT));
  CHECK(flashsave::retryDue(r, 123456, WAIT));

  // A try that works changes nothing
  CHECK(flashsave::retryResult(r, true, 1000));
  CHECK(flashsave::retryDue(r, 1001, WAIT));

  // A try that fails: no other for 5 minutes
  CHECK(!flashsave::retryResult(r, false, 2000));
  long tries = 0;
  for (uint32_t t = 2000; t < 2000 + WAIT; t += 100) {
    if (flashsave::retryDue(r, t, WAIT)) ++tries;
  }
  CHECK(tries == 0);
  CHECK(flashsave::retryDue(r, 2000 + WAIT, WAIT));
  CHECK(flashsave::retryDue(r, 2000 + WAIT + 100, WAIT));

  // It fails again: 5 minutes from that try
  CHECK(!flashsave::retryResult(r, false, 2000 + WAIT + 100));
  CHECK(!flashsave::retryDue(r, 2000 + WAIT + 200, WAIT));
  CHECK(!flashsave::retryDue(r, 2000 + 2 * WAIT, WAIT));
  CHECK(flashsave::retryDue(r, 2000 + 2 * WAIT + 100, WAIT));

  // It works: free again at once
  CHECK(flashsave::retryResult(r, true, 2000 + 2 * WAIT + 100));
  CHECK(flashsave::retryDue(r, 2000 + 2 * WAIT + 101, WAIT));

  // A save that keeps failing in a loop that passes every 10 ms: 12 tries an hour
  flashsave::Retry storm;
  tries = 0;
  for (uint32_t t = 0; t < 60 * MIN; t += 10) {
    if (flashsave::retryDue(storm, t, WAIT)) {
      ++tries;
      flashsave::retryResult(storm, false, t);
    }
  }
  CHECK_MSG(tries == 12, "%ld tries in an hour", tries);

  // millis() wraps during the wait
  flashsave::Retry w;
  const uint32_t t0 = 0xFFFFFFFFu - MIN;
  CHECK(!flashsave::retryResult(w, false, t0));
  CHECK(!flashsave::retryDue(w, t0 + 2 * MIN, WAIT));
  CHECK(flashsave::retryDue(w, t0 + WAIT, WAIT));

  // A wait that is over stays over, however long loop() then does not ask again... as
  // long as it asks at all: 60 days of passes after the wait ended
  flashsave::Retry old;
  CHECK(!flashsave::retryResult(old, false, 4000000000u));
  uint32_t t = 4000000000u;
  bool always = true;
  for (long pass = 0; pass < 60L * 8640; ++pass) {
    t += 10000;
    const bool due = flashsave::retryDue(old, t, WAIT);
    if (pass >= 30 && !due) always = false;
  }
  CHECK(always);
}

// ============================================================================
// The table (make report)
// ============================================================================
struct DayPlan {
  const char *what;
  int heartbeat, registry, metadata, settings, markers, hotTier, warm;
  bool oneStep;      // heartbeat, registry, metadata, hot tier and marker in one step
};

static void runSaves(const std::string &name, int count, size_t len, bool oneStep) {
  for (int i = 0; i < count; ++i) {
    const Content c = fresh(len + (size_t)(i % 5));
    if (oneStep) {
      const Result r = saveOneStep(name, c);
      if (r != SAVED) chip::die(name.c_str(), (int)r);
    } else {
      const int err = saveTmpRename(name, c);
      if (err) chip::die(name.c_str(), err);
    }
  }
}

static double yearsTo(uint32_t erasesInRun, int days) {
  if (erasesInRun == 0) return 0.0;
  return 100000.0 / ((double)erasesInRun / days) / 365.25;
}

static void report() {
  const int DAYS = 20;
  // What a server saves in a day. "Quiet" is the server in the field today: one client
  // that reports once a day. "Busy" is 20 clients that report all day long.
  const DayPlan plans[] = {
      {"up to v2.2.16, quiet", 24, 3, 3, 2, 0, 2, 2, false},
      {"since v2.3.0, quiet", 4, 3, 3, 2, 0, 2, 2, true},
      {"up to v2.2.16, busy", 24, 288, 288, 2, 0, 24, 3, false},
      {"since v2.3.0, busy", 4, 24, 4, 2, 0, 24, 3, true},
  };
  printf("Erases on a folder's two blocks, counted on the chip in RAM (%d days each):\n\n", DAYS);
  printf("| A day of saves | Updates of /fs a day | Erases a day on each of its two blocks | Years to 100,000 | "
         "The same for /fs/history |\n");
  printf("|---|---|---|---|---|\n");
  for (const DayPlan &plan : plans) {
    newServerChip();
    lfs_block_t root[2], history[2];
    chip::dirBlocks("/", root);
    chip::dirBlocks("history", history);
    for (int day = 0; day < DAYS; ++day) {
      runSaves("server_heartbeat.json", plan.heartbeat, 22, plan.oneStep);
      runSaves("sensor_registry.json", plan.registry, 14000, plan.oneStep);
      runSaves("client_metadata.json", plan.metadata, 5000, plan.oneStep);
      runSaves("history_settings.json", plan.settings, 150, false);
      runSaves("history/hot_tier.json", plan.hotTier, 45000, plan.oneStep);
      runSaves("history/daily_202611.json", plan.warm, 76000, false);
    }
    const uint32_t rootErases = erasesOf(root), historyErases = erasesOf(history);
    const uint32_t rootWorst = std::max(chip::gErases[root[0]], chip::gErases[root[1]]);
    const uint32_t historyWorst = std::max(chip::gErases[history[0]], chip::gErases[history[1]]);
    printf("| %s | %.0f | %.1f | %.1f | %.0f updates, %.1f years |\n", plan.what, (double)rootErases / DAYS,
           (double)rootWorst / DAYS, yearsTo(rootWorst, DAYS), (double)historyErases / DAYS, yearsTo(historyWorst, DAYS));
  }

  // One FTPS backup of 11 files. Up to v2.2.16 the server saved the marker at every step the
  // FTPS library reports (counted in its source: 12 for the connection, 34 for each file, 14
  // for the end) and at 5 stages of its own. Since v2.3.0 it saves it at the stages, the
  // connection and the start and end of each file.
  printf("\n| One FTPS backup of 11 files | Saves of the marker | Erases on each of /fs's two blocks |\n|---|---|---|\n");
  for (int now = 0; now < 2; ++now) {
    newServerChip();
    lfs_block_t root[2];
    chip::dirBlocks("/", root);
    CHECK(lfs_remove(&chip::gLfs, "ftp_backup_marker.txt") == 0);  // as the last backup left it
    chip::forgetErases();
    const int saves = now ? (5 + 2 + 2 * 11) : (5 + 12 + 34 * 11 + 14);
    for (int i = 0; i < saves; ++i) {
      const Content c = fresh(24 + (size_t)(i % 9));
      // The marker is not there at the first save: by .tmp and rename either way
      if (now && i > 0) {
        if (saveOneStep("ftp_backup_marker.txt", c) != SAVED) chip::die("marker", 0);
      } else {
        const int err = saveTmpRename("ftp_backup_marker.txt", c);
        if (err) chip::die("marker", err);
      }
    }
    CHECK(lfs_remove(&chip::gLfs, "ftp_backup_marker.txt") == 0);
    printf("| %s | %d | %.1f |\n", now ? "since v2.3.0" : "up to v2.2.16", saves, (double)erasesOf(root) / 2.0);
  }

  // A save that cannot work, tried again and again
  newServerChip();
  lfs_block_t root[2];
  chip::dirBlocks("/", root);
  for (int i = 0;; ++i) {
    const long freeBlocks = (long)chip::gBlockCount - usedBlocks();
    if (freeBlocks <= 2) break;
    const size_t len = freeBlocks > 400 ? 1000000 : (freeBlocks > 40 ? 100000 : (freeBlocks > 4 ? 6000 : 3000));
    if (saveTmpRename(fmtStr("history/filler_%04d.bin", i), fresh(len)) != 0) break;
  }
  chip::forgetErases();
  for (int i = 0; i < 100; ++i) {
    (void)saveTmpRename("sensor_registry.json", fresh(14000));
  }
  printf("\nA full disk: 100 tries of a save by .tmp and rename erase the folder's blocks %u times.\n", (unsigned)erasesOf(root));
  chip::forgetErases();
  for (int i = 0; i < 100; ++i) {
    (void)saveOneStep("sensor_registry.json", fresh(14000));
  }
  printf("A full disk: 100 tries of a one-step save erase them %u times.\n", (unsigned)erasesOf(root));
}

// ============================================================================
int main(int argc, char **argv) {
  if (argc > 1 && strcmp(argv[1], "report") == 0) {
    report();
    return gFailures == 0 ? 0 : 1;
  }

  struct Test {
    const char *name;
    void (*fn)();
  };
  const Test tests[] = {
      {"helper rules", testHelperRules},
      {"lists", testLists},
      {"hash", testHash},
      {"on LittleFS", testOnLittleFs},
      {"erases per save", testWear},
      {"power cuts", testPowerCuts},
      {"power cuts, long run", testPowerCutsLongRun},
      {"power cuts, long folder", testPowerCutsLongFolder},
      {"chip errors", testChipErrors},
      {"disk full", testDiskFull},
      {"gate", testGate},
      {"gate, may not wait", testGateMayNotWait},
      {"gate in loop()", testGateInLoop},
      {"retry", testRetry},
  };
  setvbuf(stdout, nullptr, _IOLBF, 0);  // a line is out before the next test runs
  const char *only = argc > 1 ? argv[1] : nullptr;
  for (const Test &t : tests) {
    if (only != nullptr && strstr(t.name, only) == nullptr) continue;
    const long before = gFailures;
    const clock_t began = clock();
    useLittleFs();
    t.fn();
    printf("%-24s %s  (%.1f s)\n", t.name, gFailures == before ? "ok" : "FAILED", (double)(clock() - began) / CLOCKS_PER_SEC);
  }
  printf("%ld checks, %ld failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
