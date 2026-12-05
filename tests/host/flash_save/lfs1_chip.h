// lfs1_chip.h - a flash chip in RAM under LittleFS version 1, for tests/host/flash_save
//
// The file system is the library's own code (littlefs1/, unchanged from Mbed OS 6.17.0, the
// code behind mbed::LittleFileSystem). The chip behaves like NOR flash: an erase sets a
// block to 0xFF, a program can only clear bits. It counts every erase of every block, and it
// can go wrong at any one of its operations:
//   - the power is cut there (the operation is not done, half done, or leaves garbage), and
//     what is on the chip at that moment is mounted afresh;
//   - the operation reports an error (done or not; once, or it and all after it);
//   - the operation goes wrong and the chip does not say so.
//
// The three I/O calls of TankAlarm_FlashSave.h are mapped onto LittleFS here exactly as
// mbed's open(), write() and close() map them (mbed_retarget.cpp, File.cpp,
// LittleFileSystem.cpp): one LittleFS call each, the same flags, -1 and errno on an error.

#ifndef FLASH_SAVE_TEST_LFS1_CHIP_H
#define FLASH_SAVE_TEST_LFS1_CHIP_H

extern "C" {
#include "lfs.h"
}

#include <errno.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

namespace chip {

static const uint32_t BLOCK_SIZE = 4096;

static uint32_t gBlockCount = 0;
static std::vector<uint8_t> gFlash;
static std::vector<uint32_t> gErases;  // per block, since the chip was made or forgetErases()

// Operations since resetCounts()
static long gProgs = 0;
static long gEraseOps = 0;
static long gReads = 0;

static inline void resetCounts() {
  gProgs = 0;
  gEraseOps = 0;
  gReads = 0;
}
static inline void forgetErases() { std::fill(gErases.begin(), gErases.end(), 0u); }

// ----------------------------------------------------------------------------
// What goes wrong
// ----------------------------------------------------------------------------
enum FaultKind {
  FAULT_NONE = 0,
  FAULT_CUT,     // the power goes at this operation
  FAULT_ERROR,   // the operation reports an error
  FAULT_SILENT   // the operation goes wrong and reports success
};
// How much of an operation reaches the chip
enum Reach {
  REACH_NONE = 0,     // nothing of it
  REACH_HALF = 1,     // its first half
  REACH_GARBAGE = 2,  // the bytes it covers are left in between: random
  REACH_ALL = 3       // all of it (no fault)
};
struct Fault {
  FaultKind kind;
  long at;        // the at-th counted operation (1 = the first)
  bool onReads;   // count reads (FAULT_ERROR only); otherwise programs and erases
  Reach reach;    // FAULT_CUT, FAULT_SILENT
  bool done;      // FAULT_ERROR on a program or erase: it is done all the same
  bool forGood;   // FAULT_ERROR: every later counted operation fails too
  int err;        // FAULT_ERROR: what is reported (LFS_ERR_IO, LFS_ERR_CORRUPT)
  long seen;
  bool fired;
};
static Fault gFault = {FAULT_NONE, 0, false, REACH_NONE, false, false, 0, 0, false};
static jmp_buf gCutJmp;

static inline void disarm() {
  gFault.kind = FAULT_NONE;
  gFault.seen = 0;
  gFault.fired = false;
}
static inline void armCut(long at, Reach reach) {
  gFault = {FAULT_CUT, at, false, reach, false, false, 0, 0, false};
}
static inline void armError(long at, bool onReads, bool done, bool forGood, int err) {
  gFault = {FAULT_ERROR, at, onReads, REACH_NONE, done, forGood, err, 0, false};
}
static inline void armSilent(long at, Reach reach) {
  gFault = {FAULT_SILENT, at, false, reach, false, false, 0, 0, false};
}

// True when the counted operation that is running now is one that goes wrong
static inline bool faultHits() {
  ++gFault.seen;
  if (gFault.fired) {
    return gFault.kind == FAULT_ERROR && gFault.forGood;
  }
  if (gFault.seen == gFault.at) {
    gFault.fired = true;
    return true;
  }
  return false;
}

static uint32_t gRandom = 1;
static inline uint8_t randomByte() {
  gRandom ^= gRandom << 13;
  gRandom ^= gRandom >> 17;
  gRandom ^= gRandom << 5;
  return (uint8_t)(gRandom >> 11);
}

// ----------------------------------------------------------------------------
// Going back to an earlier moment (the chip and the file system's memory)
// ----------------------------------------------------------------------------
struct SavedBlock {
  uint32_t block;
  uint32_t erases;
  uint8_t data[BLOCK_SIZE];
};
static bool gJournalOn = false;
static std::vector<int32_t> gJournalAt;  // per block: its place in gJournal, or -1
static std::vector<SavedBlock> gJournal;

static inline void journal(uint32_t block) {
  if (!gJournalOn || gJournalAt[block] >= 0) {
    return;
  }
  gJournalAt[block] = (int32_t)gJournal.size();
  gJournal.emplace_back();
  SavedBlock &saved = gJournal.back();
  saved.block = block;
  saved.erases = gErases[block];
  memcpy(saved.data, &gFlash[(size_t)block * BLOCK_SIZE], BLOCK_SIZE);
}

// ----------------------------------------------------------------------------
// The chip
// ----------------------------------------------------------------------------
static inline int bdRead(const struct lfs_config *, lfs_block_t block, lfs_off_t off, void *buffer, lfs_size_t size) {
  ++gReads;
  if (gFault.kind == FAULT_ERROR && gFault.onReads && faultHits()) {
    return gFault.err;
  }
  memcpy(buffer, &gFlash[(size_t)block * BLOCK_SIZE + off], size);
  return 0;
}

// NOR flash: a program only clears bits
static inline void program(uint8_t *at, const uint8_t *from, lfs_size_t size, Reach reach) {
  if (reach == REACH_NONE) {
    return;
  }
  const lfs_size_t count = (reach == REACH_HALF) ? size / 2 : size;
  for (lfs_size_t i = 0; i < count; ++i) {
    at[i] &= (reach == REACH_GARBAGE) ? (uint8_t)(from[i] | randomByte()) : from[i];
  }
}

static inline void erase(uint8_t *at, Reach reach) {
  if (reach == REACH_ALL) {
    memset(at, 0xFF, BLOCK_SIZE);
  } else if (reach == REACH_HALF) {
    memset(at, 0xFF, BLOCK_SIZE / 2);
  } else if (reach == REACH_GARBAGE) {
    for (uint32_t i = 0; i < BLOCK_SIZE; ++i) {
      at[i] = randomByte();
    }
  }
}

static inline int bdProg(const struct lfs_config *, lfs_block_t block, lfs_off_t off, const void *buffer, lfs_size_t size) {
  ++gProgs;
  journal(block);
  uint8_t *at = &gFlash[(size_t)block * BLOCK_SIZE + off];
  const uint8_t *from = (const uint8_t *)buffer;
  if (gFault.kind != FAULT_NONE && !gFault.onReads && faultHits()) {
    if (gFault.kind == FAULT_ERROR) {
      program(at, from, size, gFault.done ? REACH_ALL : REACH_NONE);
      return gFault.err;
    }
    program(at, from, size, gFault.reach);
    if (gFault.kind == FAULT_CUT) {
      longjmp(gCutJmp, 1);
    }
    return 0;  // FAULT_SILENT
  }
  program(at, from, size, REACH_ALL);
  return 0;
}

static inline int bdErase(const struct lfs_config *, lfs_block_t block) {
  ++gEraseOps;
  journal(block);
  ++gErases[block];
  uint8_t *at = &gFlash[(size_t)block * BLOCK_SIZE];
  if (gFault.kind != FAULT_NONE && !gFault.onReads && faultHits()) {
    if (gFault.kind == FAULT_ERROR) {
      erase(at, gFault.done ? REACH_ALL : REACH_NONE);
      return gFault.err;
    }
    erase(at, gFault.reach);
    if (gFault.kind == FAULT_CUT) {
      longjmp(gCutJmp, 1);
    }
    return 0;  // FAULT_SILENT
  }
  erase(at, REACH_ALL);
  return 0;
}

static inline int bdSync(const struct lfs_config *) { return 0; }

// ----------------------------------------------------------------------------
// The file system on it
// ----------------------------------------------------------------------------
static lfs_t gLfs;
static struct lfs_config gCfg;
// The file system's buffers are ours, so that its whole memory can be saved and put back
static std::vector<uint8_t> gReadBuf, gProgBuf, gFileBuf;
static std::vector<uint32_t> gLookBuf;

static inline void die(const char *what, int err) {
  fprintf(stderr, "FAILED: %s (%d)\n", what, err);
  exit(2);
}

// Mounts what is on the chip, as a start of the server does. 0, or LittleFS's error.
static inline int mountFresh() {
  memset(&gLfs, 0, sizeof(gLfs));
  return lfs_mount(&gLfs, &gCfg);
}

// A chip of `megabytes`, formatted and mounted as mbed::LittleFileSystem sets it up on the
// Opta: blocks of 4096 bytes, read and program in units of 64 bytes, a lookahead of 512
// blocks (MBED_LFS_READ_SIZE, MBED_LFS_PROG_SIZE and MBED_LFS_LOOKAHEAD in the Opta core's
// mbed_config.h).
static inline void newChip(uint32_t megabytes) {
  gBlockCount = megabytes * 1024u * 1024u / BLOCK_SIZE;
  gFlash.assign((size_t)gBlockCount * BLOCK_SIZE, 0xFF);
  gErases.assign(gBlockCount, 0u);
  gJournalAt.assign(gBlockCount, -1);
  gJournal.clear();
  gJournalOn = false;
  disarm();
  resetCounts();
  memset(&gCfg, 0, sizeof(gCfg));
  gCfg.read = bdRead;
  gCfg.prog = bdProg;
  gCfg.erase = bdErase;
  gCfg.sync = bdSync;
  gCfg.read_size = 64;
  gCfg.prog_size = 64;
  gCfg.block_size = BLOCK_SIZE;
  gCfg.block_count = gBlockCount;
  gCfg.lookahead = 512;
  gReadBuf.assign(gCfg.read_size, 0);
  gProgBuf.assign(gCfg.prog_size, 0);
  gFileBuf.assign(gCfg.prog_size, 0);
  gLookBuf.assign(gCfg.lookahead / 32, 0);
  gCfg.read_buffer = gReadBuf.data();
  gCfg.prog_buffer = gProgBuf.data();
  gCfg.file_buffer = gFileBuf.data();
  gCfg.lookahead_buffer = gLookBuf.data();
  memset(&gLfs, 0, sizeof(gLfs));
  int err = lfs_format(&gLfs, &gCfg);
  if (err) die("format", err);
  err = mountFresh();
  if (err) die("mount", err);
}

struct Moment {
  lfs_t lfs;
  std::vector<uint8_t> readBuf, progBuf, fileBuf;
  std::vector<uint32_t> lookBuf;
  long progs, eraseOps, reads;
};
static Moment gMoment;

// Remembers this moment. No file may be open.
static inline void checkpoint() {
  gMoment.lfs = gLfs;
  gMoment.readBuf = gReadBuf;
  gMoment.progBuf = gProgBuf;
  gMoment.fileBuf = gFileBuf;
  gMoment.lookBuf = gLookBuf;
  gMoment.progs = gProgs;
  gMoment.eraseOps = gEraseOps;
  gMoment.reads = gReads;
  for (const SavedBlock &saved : gJournal) {
    gJournalAt[saved.block] = -1;
  }
  gJournal.clear();
  gJournalOn = true;
}

// Puts the chip, its erase counts and the file system's memory back to that moment.
static inline void rollback() {
  for (const SavedBlock &saved : gJournal) {
    memcpy(&gFlash[(size_t)saved.block * BLOCK_SIZE], saved.data, BLOCK_SIZE);
    gErases[saved.block] = saved.erases;
    gJournalAt[saved.block] = -1;
  }
  gJournal.clear();
  gJournalOn = false;
  gLfs = gMoment.lfs;
  memcpy(gReadBuf.data(), gMoment.readBuf.data(), gReadBuf.size());
  memcpy(gProgBuf.data(), gMoment.progBuf.data(), gProgBuf.size());
  memcpy(gFileBuf.data(), gMoment.fileBuf.data(), gFileBuf.size());
  memcpy(gLookBuf.data(), gMoment.lookBuf.data(), gLookBuf.size() * sizeof(uint32_t));
  gProgs = gMoment.progs;
  gEraseOps = gMoment.eraseOps;
  gReads = gMoment.reads;
  disarm();
}

// The two blocks a folder is in ("" or "/" for the root)
static inline void dirBlocks(const char *path, lfs_block_t pair[2]) {
  lfs_dir_t dir;
  const int err = lfs_dir_open(&gLfs, &dir, path);
  if (err) die("dir open", err);
  pair[0] = dir.pair[0];
  pair[1] = dir.pair[1];
  lfs_dir_close(&gLfs, &dir);
}

// ----------------------------------------------------------------------------
// open(), write() and close() as mbed maps them onto LittleFS
// ----------------------------------------------------------------------------
// LittleFileSystem.cpp, lfs_toerror()
static inline int toErrno(int err) {
  switch (err) {
    case LFS_ERR_IO: return EIO;
    case LFS_ERR_NOENT: return ENOENT;
    case LFS_ERR_EXIST: return EEXIST;
    case LFS_ERR_NOTDIR: return ENOTDIR;
    case LFS_ERR_ISDIR: return EISDIR;
    case LFS_ERR_INVAL: return EINVAL;
    case LFS_ERR_NOSPC: return ENOSPC;
    case LFS_ERR_NOMEM: return ENOMEM;
    case LFS_ERR_CORRUPT: return EILSEQ;
    default: return -err;
  }
}

// The file system is mounted at /fs, as on the server. Null for a path that is not below it.
static inline const char *below(const char *path) {
  if (path == nullptr || strncmp(path, "/fs/", 4) != 0 || path[4] == '\0') {
    return nullptr;
  }
  return path + 4;
}

static const int SHIM_FD = 3;
static lfs_file_t gShimFile;
static bool gShimOpen = false;
static long gShimOpens = 0, gShimWrites = 0, gShimCloses = 0;

// open(path, O_WRONLY | O_TRUNC)
static inline int shimOpenExisting(const char *path) {
  ++gShimOpens;
  const char *name = below(path);
  if (name == nullptr) {
    errno = ENODEV;
    return -1;
  }
  if (gShimOpen) {
    errno = EMFILE;
    return -1;
  }
  const int err = lfs_file_open(&gLfs, &gShimFile, name, LFS_O_WRONLY | LFS_O_TRUNC);
  if (err) {
    errno = toErrno(err);
    return -1;
  }
  gShimOpen = true;
  return SHIM_FD;
}

static inline long shimWrite(int fd, const void *data, size_t len) {
  ++gShimWrites;
  if (fd != SHIM_FD || !gShimOpen) {
    errno = EBADF;
    return -1;
  }
  const lfs_ssize_t res = lfs_file_write(&gLfs, &gShimFile, data, (lfs_size_t)len);
  if (res < 0) {
    errno = toErrno(res);
    return -1;
  }
  return (long)res;
}

static inline int shimClose(int fd) {
  ++gShimCloses;
  if (fd != SHIM_FD || !gShimOpen) {
    errno = EBADF;
    return -1;
  }
  gShimOpen = false;
  const int err = lfs_file_close(&gLfs, &gShimFile);
  if (err < 0) {
    errno = toErrno(err);
    return -1;
  }
  return 0;
}

// After a power cut: the handle went with the power
static inline void shimForget() { gShimOpen = false; }

}  // namespace chip

#endif  // FLASH_SAVE_TEST_LFS1_CHIP_H
