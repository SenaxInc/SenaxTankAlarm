// TankAlarm_FlashSave.h - fewer flash erases for the files the TankAlarm 112025 server
// saves on its own schedule
//
// Why. The server's file system is LittleFS version 1 (mbed::LittleFileSystem). There a
// folder is kept in two flash blocks, and every change of the folder erases one of the two
// and writes it again: nothing spreads that wear, the same two blocks take it for as long as
// they hold. All files directly in /fs share one such pair. What a file contains goes to a
// fresh block at every save, so only the folder's two blocks are worn by saving often.
//
// Measured with the library's own code against a flash chip in RAM that counts erases
// (tests/host/flash_save):
//  - a save by .tmp and rename (tankalarm_posix_write_file_atomic) changes the folder
//    5 times: 2.5 erases on each of its two blocks, whatever the file's size;
//  - opening the file that is already there, writing it whole and closing it changes the
//    folder once.
//
// What is here:
//  - rewriteInPlace(): that one-step save. LittleFS writes the new contents to free blocks
//    and names them in the folder only when the file is closed, in one update of the
//    folder. With the power lost at any moment before that, the file still has its old
//    contents, whole; after it, the new ones. When the write fails, the close leaves the
//    folder alone and the old contents stay. When the close itself reports an error, the
//    file has the old contents or the new ones, and which is not known (UNSURE). The file
//    is never created here: one that is not there yet is saved by .tmp and rename as
//    before, so no empty file is ever seen.
//  - SaveGate: lets a periodic save wait when nothing changed but readings (levels,
//    voltages, times of reports). What must be right after a restart (a new sensor or
//    client, an alarm, a name) is still saved at the next 5-minute save, and so is a
//    reading that the caller says may not wait (a report that ends a long silence).
//  - Retry: after a save that failed, the next try waits, where the sketch used to try
//    again at every pass of loop().
//
// This header has no Arduino or mbed dependency, so tests/host/flash_save builds it with
// the PC compiler. The tests define FLASHSAVE_IO_OVERRIDE and supply the three I/O macros
// themselves: there they call LittleFS as mbed's own open(), write() and close() do.

#ifndef TANKALARM_FLASH_SAVE_H
#define TANKALARM_FLASH_SAVE_H

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// ============================================================================
// I/O indirection
// ============================================================================
// open(), write() and close() and not fopen(), fwrite() and fclose(): each of these is one
// call of LittleFS on the Opta (mbed_retarget.cpp, LittleFileSystem.cpp), with no buffer of
// the C library in between that could hand the file system a second write after a first
// one failed. LittleFS drops a file's "a write failed" mark at the next write that works,
// and would then put the half-written file in place at the close.
//
// The file is opened without O_CREAT: a file that is not there is not opened, and errno
// is ENOENT then (mbed's open() sets it from LittleFS's answer).
#ifndef FLASHSAVE_IO_OVERRIDE
#include <fcntl.h>
#if !defined(ARDUINO_OPTA) && !defined(ARDUINO_ARCH_MBED)
#include <unistd.h>  // on the Opta the three come with the core (mbed_retarget.h)
#endif
#define FLASHSAVE_OPEN_EXISTING(path) ::open((path), O_WRONLY | O_TRUNC)
#define FLASHSAVE_WRITE(fd, data, len) ::write((fd), (data), (len))
#define FLASHSAVE_CLOSE(fd) ::close(fd)
#endif

namespace flashsave {

// ============================================================================
// The one-step save
// ============================================================================

enum Result : uint8_t {
  SAVED = 0,      // the file has the new contents
  NOT_THERE = 1,  // there is no such file yet (ENOENT): nothing was touched; the caller
                  // saves it by .tmp and rename
  FAILED = 2,     // the open or the write failed: the file has its old contents, and its
                  // folder was not changed
  UNSURE = 3      // the write went through and the close reported an error: the file has
                  // its old contents or the new ones, and its folder may have changed. (The
                  // close is where the new contents take the old ones' place, and the
                  // error can come before that, in it or after it.)
};

// How often a save changes its folder (each change is one erase on one of the folder's two
// blocks), for the counters in /api/system-status. For a save that worked these are
// measured. For a save that failed:
//  - a one-step save whose open or write failed has changed nothing in the folder
//    (measured too);
//  - one whose close failed has changed the folder or not: it is counted as a change, so
//    that the count of a one-step save never comes out too low (dirUpdatesOneStep);
//  - a save by .tmp and rename that fails for lack of space has made the .tmp and removed
//    it again by then: two changes. One that fails elsewhere is counted the same, though
//    it can have changed the folder up to five times: for it the count is an estimate.
static const uint8_t DIR_UPDATES_ONE_STEP = 1;
static const uint8_t DIR_UPDATES_TMP_RENAME = 5;
static const uint8_t DIR_UPDATES_TMP_RENAME_FAILED = 2;

// Writes `len` bytes over the file at `path`, which must be there already.
//
// One write only, and nothing after a write that failed (see the I/O note above). LittleFS
// takes all the bytes or reports an error. Any other answer of the write (a part of the
// bytes, which the close then puts in place) is UNSURE: what the file holds is not known.
static inline Result rewriteInPlace(const char *path, const char *data, size_t len) {
  if (path == nullptr || path[0] == '\0' || (data == nullptr && len > 0)) {
    return FAILED;
  }
  errno = 0;
  const int fd = FLASHSAVE_OPEN_EXISTING(path);
  if (fd < 0) {
    // Only "no such file" sends the caller on to the other way of saving. After any other
    // failure (a read error, no free handle) nothing more is tried on the chip here.
    return errno == ENOENT ? NOT_THERE : FAILED;
  }
  long wrote = 0;
  if (len > 0) {
    wrote = (long)FLASHSAVE_WRITE(fd, data, len);
  }
  // The close is where the new contents take the old ones' place, so its answer counts.
  // It is called after a failed write as well: it frees the handle, and LittleFS then
  // leaves the folder as it was.
  const int closed = FLASHSAVE_CLOSE(fd);
  if (wrote < 0) {
    return FAILED;  // whatever the close answered: after a write that failed it changes nothing
  }
  if ((size_t)wrote != len) {
    return UNSURE;
  }
  return closed == 0 ? SAVED : UNSURE;
}

// How often a one-step save with this result is counted as having changed its folder
// (see DIR_UPDATES_ONE_STEP above).
static inline uint8_t dirUpdatesOneStep(Result r) {
  return (r == SAVED || r == UNSURE) ? DIR_UPDATES_ONE_STEP : 0;
}

// True when `path` is one of `list` (which ends with a null pointer), letter for letter.
static inline bool inList(const char *path, const char *const *list) {
  if (path == nullptr || list == nullptr) {
    return false;
  }
  for (size_t i = 0; list[i] != nullptr; ++i) {
    if (strcmp(path, list[i]) == 0) {
      return true;
    }
  }
  return false;
}

// True when `path` is in the folder `dir` itself or below it ("/fs/history" for
// "/fs/history/hot_tier.json", not for "/fs/history_settings.json").
static inline bool inFolder(const char *path, const char *dir) {
  if (path == nullptr || dir == nullptr) {
    return false;
  }
  const size_t n = strlen(dir);
  return n > 0 && strncmp(path, dir, n) == 0 && path[n] == '/';
}

// True when `path` is a file of the folder `dir` itself, not of a folder below it
// ("/fs" for "/fs/server_config.json", not for "/fs/history/hot_tier.json").
static inline bool directlyIn(const char *path, const char *dir) {
  if (!inFolder(path, dir)) {
    return false;
  }
  const char *name = path + strlen(dir) + 1;
  return name[0] != '\0' && strchr(name, '/') == nullptr;
}

// ============================================================================
// A hash of the fields that decide (FNV-1a, 32 bits)
// ============================================================================

struct Hash {
  uint32_t value;
  Hash() : value(2166136261u) {}
  void bytes(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; ++i) {
      value ^= p[i];
      value *= 16777619u;
    }
  }
  // With its end, so that "ab","c" and "a","bc" differ
  void text(const char *s) {
    if (s != nullptr) {
      bytes(s, strlen(s));
    }
    const uint8_t end = 0;
    bytes(&end, 1);
  }
  void flag(bool b) {
    const uint8_t v = b ? 1 : 0;
    bytes(&v, 1);
  }
  // A number, by its bytes
  template <typename T>
  void number(const T &v) {
    bytes(&v, sizeof(v));
  }
};

// ============================================================================
// The wait of a periodic save that only brings newer readings
// ============================================================================
// The sketch marks a file "dirty" at every note of a client, and a periodic block in
// loop() saves the dirty ones every 5 minutes. With clients that report often that is up
// to 288 saves a day for each file. The gate looks at what is waiting:
//  - something that must be right after a restart changed (the "key" hash differs from
//    the one taken when the file was last written): no wait, beyond `keyMs` since the
//    file's last write;
//  - only readings changed: the save waits until `settleMs` after the first of them
//    arrived (so the parts of one report are saved together) and until `readingsMs` after
//    the file's last write;
//  - only readings changed, and the caller's `mayNotWait` says that one of them may not
//    wait that long: `settleMs` after the first of them, and no longer. The sketch says so
//    for a report that ends a long silence (FLASH_REGISTRY_BEHIND_MAX_SECONDS there): the
//    file would otherwise show the sensor as silent since the report before, and after a
//    restart the sketch alerts for what seems silent for two days and removes it after
//    three.
// Until the file has been written once since the start, nothing is held: what the file
// holds is not known then.
//
// The periodic save asks the gate. Every other save (the flush before a firmware update,
// a removal, a snooze) writes at once as before, and tells the gate with gateSaved(). Two
// rules for such a save:
//  - When it worked, it lowers the file's dirty flag: nothing is unsaved then. A flag left
//    up begins a wait for a change that is not there. The periodic save then writes the
//    same contents once more when that wait ends, and a report that comes just before
//    that end is saved without its later parts.
//  - It needs a reason of its own. The dirty flag is none: it stays up for as long as
//    readings wait, so a routine that runs on a schedule and saved whenever it found the
//    flag up would save the readings at its own pace, past the gate. The sketch's hourly
//    check for silent clients did. It now saves what it changed itself, and what the gate
//    would let the periodic save write at that moment (gateHolds() answers false).
//
// The times are millis(). The waits are minutes or hours: they must be shorter than 24 days,
// and the gate must be asked more often than that (loop() asks at every pass), so that a
// wait that is over is seen before the clock is halfway round.

struct GateTimes {
  uint32_t keyMs;       // least time between a write and a periodic save for a key change
  uint32_t readingsMs;  // least time between a write and a periodic save of readings alone
  uint32_t settleMs;    // a save of readings waits this long after the first of them
  uint32_t lookMs;      // how often the key hash is taken while a change waits
};

struct SaveGate {
  bool saved;           // the file was written since the start
  uint32_t keyAtSave;   // the key hash at that write
  uint32_t savedMs;     // millis() of that write
  bool keyOld;          // that write is `keyMs` ago (kept once seen, so millis() may wrap)
  bool readingsOld;     // that write is `readingsMs` ago (kept once seen)
  bool pending;         // a change is waiting
  // Of the change that waits, and set anew when one begins to wait:
  uint32_t pendingMs;   // millis() when it began to wait
  bool settled;         // it has waited `settleMs` (kept once seen)
  bool looked;          // `held` is the answer of a look at `lookedMs`
  uint32_t lookedMs;
  bool held;
  SaveGate()
      : saved(false), keyAtSave(0), savedMs(0), keyOld(false), readingsOld(false), pending(false),
        pendingMs(0), settled(false), looked(false), lookedMs(0), held(false) {}
};

// The file was written: `keyHash` is the hash of what it now holds. What is dirty after
// this is a new change, with a wait of its own.
static inline void gateSaved(SaveGate &g, uint32_t keyHash, uint32_t nowMs) {
  g.saved = true;
  g.keyAtSave = keyHash;
  g.savedMs = nowMs;
  g.keyOld = false;
  g.readingsOld = false;
  g.pending = false;
}

// True when the periodic save of a dirty file should wait. To be called at every pass of
// loop() with the file's dirty flag; `keyHash` and `mayNotWait` are called at most once per
// `lookMs`. `mayNotWait` (optional) answers true while a reading is unsaved that must not
// wait for `readingsMs`.
static inline bool gateHolds(SaveGate &g, bool dirty, uint32_t nowMs, uint32_t (*keyHash)(), const GateTimes &t,
                             bool (*mayNotWait)() = nullptr) {
  if (g.saved) {
    // A `nowMs` from before the write (a clock value that was read earlier in the pass than
    // a handler saved the file) gives an age of nearly the clock's whole range: that is no
    // age yet, not 49 days.
    const uint32_t age = nowMs - g.savedMs;
    if (age < 0x80000000u) {
      if (age >= t.keyMs) g.keyOld = true;
      if (age >= t.readingsMs) g.readingsOld = true;
    }
  }
  if (!dirty) {
    g.pending = false;
    return false;
  }
  if (!g.pending) {
    g.pending = true;
    g.pendingMs = nowMs;
    g.settled = false;
    g.looked = false;
  }
  if ((uint32_t)(nowMs - g.pendingMs) >= t.settleMs) g.settled = true;
  if (!g.saved || keyHash == nullptr) {
    return false;
  }
  if (g.looked && (uint32_t)(nowMs - g.lookedMs) < t.lookMs) {
    return g.held;
  }
  g.looked = true;
  g.lookedMs = nowMs;
  const bool keyChanged = keyHash() != g.keyAtSave;
  if (keyChanged) {
    g.held = !g.keyOld;
  } else {
    const bool waitOver = g.readingsOld || (mayNotWait != nullptr && mayNotWait());
    g.held = !(waitOver && g.settled);
  }
  return g.held;
}

// For a `mayNotWait`: true when the time the file holds is more than `maxSeconds` behind
// the time in RAM, that is, when a report came more than that after the last one the file
// knows of. No time in RAM (0) is never ahead; no time on file (0) is behind any report.
static inline bool behindBy(double ramEpoch, double fileEpoch, uint32_t maxSeconds) {
  return ramEpoch > 0.0 && (ramEpoch - fileEpoch) > (double)maxSeconds;
}

// For the periodic block in loop(): lowers `dirty` when its save should wait, and says so.
// The caller raises the flag again right after the block, so that nothing else ever sees
// a flag that is down while a change waits:
//
//   const bool held = flashsave::holdFlag(gate, dirtyFlag, now, keyHash, times);
//   ... the periodic block, which saves what is dirty ...
//   if (held) dirtyFlag = true;
static inline bool holdFlag(SaveGate &g, bool &dirty, uint32_t nowMs, uint32_t (*keyHash)(), const GateTimes &t,
                            bool (*mayNotWait)() = nullptr) {
  if (!gateHolds(g, dirty, nowMs, keyHash, t, mayNotWait)) {
    return false;
  }
  dirty = false;
  return true;
}

// ============================================================================
// The wait after a save that failed
// ============================================================================
// A save that fails is tried again, but not at every pass of loop(): each try of a save by
// .tmp and rename changes the folder (the .tmp is made, then removed), so a disk that is
// full or a chip that began to fail would be worn out by the retries themselves.

struct Retry {
  bool failed;        // the last try failed
  uint32_t failedMs;  // millis() of that try
  bool waited;        // `waitMs` have passed since (kept once seen, so millis() may wrap)
  Retry() : failed(false), failedMs(0), waited(false) {}
};

// True when a save may be tried now. To be called at every pass of loop() while the save
// is wanted.
static inline bool retryDue(Retry &r, uint32_t nowMs, uint32_t waitMs) {
  if (!r.failed) {
    return true;
  }
  if ((uint32_t)(nowMs - r.failedMs) >= waitMs) r.waited = true;
  return r.waited;
}

// Takes the outcome of a try and hands it back, so that it can stand in a condition.
static inline bool retryResult(Retry &r, bool ok, uint32_t nowMs) {
  r.failed = !ok;
  r.failedMs = nowMs;
  r.waited = false;
  return ok;
}

}  // namespace flashsave

#endif  // TANKALARM_FLASH_SAVE_H
