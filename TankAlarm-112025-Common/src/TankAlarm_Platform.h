/**
 * TankAlarm_Platform.h
 * 
 * Platform detection and abstractions for TankAlarm 112025.
 * Handles differences between AVR, STM32, and Mbed OS platforms.
 * 
 * Copyright (c) 2025 Senax Inc. All rights reserved.
 */

#ifndef TANKALARM_PLATFORM_H
#define TANKALARM_PLATFORM_H

#include <Arduino.h>

// ============================================================================
// Platform Detection and PROGMEM Support
// ============================================================================

#if defined(ARDUINO_ARCH_AVR)
  #include <avr/pgmspace.h>
#else
  #ifndef PROGMEM
    #define PROGMEM
  #endif
  #ifndef pgm_read_byte_near
    #define pgm_read_byte_near(addr) (*(const uint8_t *)(addr))
  #endif
#endif

// ============================================================================
// Filesystem Support Detection
// ============================================================================
#if defined(ARDUINO_ARCH_STM32) && !defined(ARDUINO_ARCH_MBED)
  #include <LittleFS.h>
  #include <IWatchdog.h>
  #define TANKALARM_FILESYSTEM_AVAILABLE
  #define TANKALARM_WATCHDOG_AVAILABLE
#elif defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
  #include <LittleFileSystem.h>
  #include <BlockDevice.h>
  #include <mbed.h>
  // Bring specific mbed types into global namespace
  using mbed::LittleFileSystem;
  using mbed::BlockDevice;
  using mbed::Watchdog;
  // Bring arduino types into global namespace for library compatibility
  using arduino::Stream;
  using arduino::Print;
  #define TANKALARM_FILESYSTEM_AVAILABLE
  #define TANKALARM_WATCHDOG_AVAILABLE
  #define TANKALARM_POSIX_FILE_IO_AVAILABLE
  #define TANKALARM_POSIX_FS_PREFIX "/fs"
#endif

// ============================================================================
// Watchdog Helper Class (Mbed OS)
// ============================================================================
#if defined(TANKALARM_WATCHDOG_AVAILABLE) && (defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED))
class MbedWatchdogHelper {
public:
  bool start(uint32_t timeoutMs) {
    mbed::Watchdog &watchdog = mbed::Watchdog::get_instance();
    return watchdog.start(timeoutMs);
  }
  
  void kick() {
    mbed::Watchdog &watchdog = mbed::Watchdog::get_instance();
    watchdog.kick();
  }
  
  uint32_t get_timeout() const {
    mbed::Watchdog &watchdog = mbed::Watchdog::get_instance();
    return watchdog.get_timeout();
  }
};
#endif

// ============================================================================
// Watchdog Macros (platform-agnostic)
// ============================================================================
#ifdef TANKALARM_WATCHDOG_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    #define TANKALARM_WATCHDOG_KICK(watchdog) (watchdog).kick()
    #define TANKALARM_WATCHDOG_START(watchdog, ms) (watchdog).start(ms)
  #else
    #define TANKALARM_WATCHDOG_KICK(watchdog) IWatchdog.reload()
    #define TANKALARM_WATCHDOG_START(watchdog, ms) IWatchdog.begin((ms) * 1000UL)
  #endif
#else
  #define TANKALARM_WATCHDOG_KICK(watchdog) ((void)0)
  #define TANKALARM_WATCHDOG_START(watchdog, ms) ((void)0)
#endif

// ============================================================================
// POSIX File I/O Helpers
// ============================================================================
#ifdef TANKALARM_POSIX_FILE_IO_AVAILABLE

#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <sys/stat.h>

/**
 * Get file size using POSIX file operations
 * @param fp Open file pointer
 * @return File size in bytes, with the file's place as it was; or -1 on error.
 *         After -1 the file is to be closed, not read: see below.
 */
static inline long tankalarm_posix_file_size(FILE *fp) {
  if (!fp) return -1;
  long currentPos = ftell(fp);
  if (currentPos < 0) return -1;
  // The C library reads the file to make a seek (it fills its buffer from the
  // block the new place is in). When that read fails the seek still reports
  // success, and only the stream's error flag tells. A file whose read failed
  // is not read again, nor is a place sought in it: LittleFS keeps what that
  // read left in the file's cache as if it were the block's bytes, and its next
  // read can return them, or stop the device. Opened anew, the file starts with
  // an empty cache.
  if (fseek(fp, 0, SEEK_END) != 0 || ferror(fp)) return -1;
  long size = ftell(fp);
  // A seek back that fails leaves the place at the file's end, where a read
  // would find nothing: the caller is not handed a size for a file that it
  // would then read as an empty one.
  if (fseek(fp, currentPos, SEEK_SET) != 0 || ferror(fp)) return -1;
  return size;
}

/**
 * Log POSIX error for debugging
 * @param operation Operation name
 * @param path File path
 */
static inline void tankalarm_posix_log_error(const char *operation, const char *path) {
#ifdef DEBUG_MODE
  Serial.print(F("POSIX error in "));
  Serial.print(operation);
  Serial.print(F(" for "));
  Serial.print(path);
  Serial.print(F(": errno="));
  Serial.println(errno);
#else
  (void)operation;
  (void)path;
#endif
}

// ----------------------------------------------------------------------------
// A file left only in its .tmp
// ----------------------------------------------------------------------------
// tankalarm_posix_write_file_atomic() writes path.tmp and renames it over path.
// When that rename fails while path is not there (the file's first save, or a
// file that was lost), the .tmp is the file's only copy, and the boot's .tmp
// recovery may fail to rename it too. Such a .tmp is read as the file, as the
// rename would have made it (tankalarm_posix_fopen_saved()), and is put in the
// file's place before anything writes to it again
// (tankalarm_posix_put_tmp_in_place(), which the writer calls first). A .tmp
// beside the file is a save that never took the file's place, and is not read.
//
// A .tmp with nothing in it is no copy of anything. LittleFS records what a
// file holds in its folder when the file is closed: a .tmp that was made and
// never closed (the power went during the file's first save, or its write
// failed) is there with no bytes, and one that was closed holds all that was
// written. So an empty .tmp is not read as the file, not put in its place, and
// may be written over.
//
// Where a .tmp is to be renamed or removed, its size is the one stat() gives
// with the answer that it is there. It is not opened to find out: a call that
// fails must not be followed at once by one that changes the folder. After a
// read of the folder that failed, LittleFS can show the next call the folder as
// it was one change earlier, and a rename or removal made from there writes
// that earlier state back, without the save that came last. Or it shows that
// call the folder as ending after its first file or two (where its read buffer
// held a whole small folder block: the superblock's, /fs/history's, or the last
// block of a folder that fills more than one): every other file is then "not
// there" to it, and a change made from there loses them all.
// (Where a change has to follow a call that failed, a stat() that goes through
// comes in between.) And a start then reads no file that it does not have to.
//
// That next call can be a stat() itself, and its answer can then be the earlier
// folder's: of a .tmp that was closed by the folder's last change, that it is
// there with no bytes; of a file, that it is not there. So a "not there" or an
// "empty" from a look that may follow a failed call is not acted on: such a
// look is taken for no more than "something may be there", and is asked again
// after one that went through before a .tmp is taken for an empty one, or for
// the only copy of a file that the first look did not find. Nor does a save
// go by "the file is there" from such a look: that is wrong where the folder's
// last change took the file away, and the file's .tmp can then be its only
// copy. tankalarm_posix_put_tmp_in_place() asks for the file once more after
// a look that says so, and goes by an answer that follows a look that went
// through, where a save begins and after a rename of its own that failed
// (three looks at the most each time: where two fail in a row, or the look
// after one that went through fails, nothing is written). An open that says
// "not there" is asked again in the same way before the file's .tmp is read
// in its place.
//
// Or that next call is an open to read, which then opens the file as it was
// one change earlier, with no error: a file that is added to in place (the
// client's note buffer, the server's calibration log) without its last entry.
// Where what is read is written back, the folder is therefore looked at before
// the file is opened. (A read of a file's bytes that fails is no read of the
// folder: LittleFS reads them through the file's own buffer, and the call
// after it sees the folder as it is.)
//
// Or that next call fails in its turn, with the flash at rest: where the
// folder's other block holds no whole copy either (a change that stopped half
// way had begun to write it), LittleFS finds no folder at all and says so
// (EILSEQ). It has read the flash for that, and the call after it is not told
// from what the failed read left. A save's first look is therefore made once
// more when it fails (tankalarm_posix_put_tmp_in_place()). A look can fail on
// a read of the flash as well, and the one after it can then be told of the
// earlier folder: so what that second look says goes no further than a first
// look's, and "the file is there" from it is asked once more as well.
//
// A file that is there is the file, also when it is empty: a .tmp beside it is
// then still a save that never took the file's place, and whoever made that
// save was told that it failed.
//
// One .tmp beside its file is not written to as it is: the one that stat()
// shows as no plain file. LittleFS shows a .tmp so, with no bytes, when its
// rename stopped half way in the running firmware: the old name stays to be
// seen until a later rename that gets as far, or a restart, clears it. A save
// that opened that .tmp would stop the device when it closed it (an assertion
// of LittleFS).
// tankalarm_posix_put_tmp_in_place() takes it away where it comes upon it: by
// the looks it makes when it did not find the file at first, and after a
// rename of its own that failed. That is not every .tmp a failed rename
// leaves. A save that finds the file where it begins does not look at the
// .tmp. And LittleFS marks a file on the flash before it moves it: a .tmp
// whose rename failed after that is shown as a plain file, and a save that
// writes it anew stops at its close all the same. Both are as they were before
// these helpers, and a restart clears both: before its first change of a folder
// after a start, LittleFS takes the mark off such a .tmp, or takes the .tmp
// away where the file has its contents already (where a read fails inside that
// cleanup, it is not made again before the next restart). (That taking away has
// a fault of its own in LittleFS v1: where other files were first saved behind
// such a .tmp in the same session, it can clear a bit in the entry of one of
// them: in its size, in the number of the block it names, or in both. That too
// is as it was before these helpers.)

/**
 * Whether a path is there: 1 it is, 0 it is not (ENOENT), -1 it cannot be told.
 * Where it is there, *size (when given) is how many bytes it holds, or -1 when
 * stat() does not say: it says it of a plain file only.
 *
 * Right after a call that failed, the answer can be the one the folder gave one
 * change earlier (see above).
 */
static inline int tankalarm_posix_path_state(const char *path, long *size = nullptr) {
  struct stat st;
  errno = 0;
  if (stat(path, &st) == 0) {
    // What is no plain file has no size to go by, and is not taken for an empty .tmp. LittleFS
    // v1 answers so, with 0 bytes, for a file whose rename stopped half way: from a rename that
    // failed at its last look for the old name (the file's own, or a later one) until a rename
    // that gets past that look, or a restart, has it look at such entries again.
    if (size) *size = S_ISREG(st.st_mode) ? (long)st.st_size : -1;
    return 1;
  }
  return (errno == ENOENT) ? 0 : -1;
}

/**
 * Check if file exists using POSIX file operations
 * @param path File path
 * @return true if stat() finds it. false is "not there" or "it cannot be told",
 *         and so no ground for writing the file anew: where that matters, ask
 *         tankalarm_posix_path_state(), which tells the two apart. (It is asked
 *         with stat(), not by opening the file: a file that is there and does
 *         not open is there.)
 */
static inline bool tankalarm_posix_file_exists(const char *path) {
  return tankalarm_posix_path_state(path) == 1;
}

/**
 * Opens a file that tankalarm_posix_write_file_atomic() writes, to read it:
 * the file, or its .tmp when the file is not there (see above).
 *
 * @param path  The file's path (e.g., "/cfg/client_config.json")
 * @param mode  An fopen() mode that reads ("r" or "rb")
 * @return The open file, at its start, or nullptr. errno is then ENOENT when
 *         neither is there (an empty .tmp is not: nothing was saved in it), or
 *         else the error that kept the file from opening (or, when the file is
 *         not there, kept its .tmp from opening or from being read from its
 *         start): never ENOENT for one that is there. That goes by what the
 *         file system answers, and right after a call that failed its answer
 *         can be the folder as it was one change earlier (see above): an open
 *         that says "not there" is followed by a look at the file, and a file
 *         that is there after all is opened, not its .tmp. Where "nothing is
 *         saved" leads to a save, as for a configuration,
 *         tankalarm_posix_read_whole() also looks at the folder first. An open
 *         that goes through can be the earlier folder's too, and is then the
 *         file as it was one change earlier: a caller that writes back what it
 *         reads here looks at the folder before it calls this (see above).
 */
static inline FILE *tankalarm_posix_fopen_saved(const char *path, const char *mode) {
  errno = 0;
  FILE *fp = fopen(path, mode);
  if (fp != nullptr || errno != ENOENT) {
    return fp;
  }
  // "Not there" is asked a second time before the .tmp is read for the file: this open can be
  // the call right after one that failed, and its answer then the earlier folder's. It went
  // through, so the look that follows is told of the folder as it is. A file that is there after
  // all is opened: a .tmp beside it is a save that never took its place, and is not the file.
  const int file = tankalarm_posix_path_state(path);
  if (file == -1) {
    if (errno == 0 || errno == ENOENT) {
      errno = EIO;
    }
    return nullptr;
  }
  if (file == 1) {
    errno = 0;
    fp = fopen(path, mode);
    if (fp == nullptr && (errno == 0 || errno == ENOENT)) {
      errno = EIO;  // never ENOENT for one that is there
    }
    return fp;
  }
  const size_t pathLen = strlen(path);
  if (pathLen == 0 || pathLen > 250) {
    errno = ENOENT;  // no .tmp could have been written for it
    return nullptr;
  }
  char tmpPath[256];
  memcpy(tmpPath, path, pathLen);
  memcpy(tmpPath + pathLen, ".tmp", 5);  // includes null terminator
  errno = 0;
  fp = fopen(tmpPath, mode);
  if (fp != nullptr) {
    errno = 0;
    const long tmpSize = tankalarm_posix_file_size(fp);
    if (tmpSize == 0 && fgetc(fp) == EOF && !ferror(fp)) {
      // Made and never written: the file's first save was cut short, and nothing was saved.
      fclose(fp);
      errno = ENOENT;
      return nullptr;
    }
    // A .tmp whose size cannot be told, or whose read failed, is there and is not handed on: it
    // might be the empty one after all, and a file whose read failed is not read again (see
    // tankalarm_posix_file_size()). The look at its size may also have left the place anywhere
    // (a byte that was read after all): the caller reads from the start, or is told that it
    // cannot.
    if (tmpSize < 0 || ferror(fp) || fseek(fp, 0, SEEK_SET) != 0 || ferror(fp)) {
      const int readErr = (errno != 0 && errno != ENOENT) ? errno : EIO;
      fclose(fp);
      errno = readErr;  // never ENOENT: the .tmp is there
      return nullptr;
    }
    Serial.print(F("Only in its .tmp, which could not be renamed; read from there: "));
    Serial.println(path);
  }
  return fp;
}

/**
 * Reads a file that tankalarm_posix_write_file_atomic() writes, whole, as
 * text: the file, or its .tmp when the file is not there
 * (tankalarm_posix_fopen_saved()). For a loader whose owner saves defaults
 * when nothing is saved: it tells "nothing is saved" from "something is saved
 * and could not be read just now", so that the defaults are not written over a
 * file that is there.
 *
 * @param path      The file's path
 * @param maxBytes  The longest file that is read
 * @param unread    Where it is told, when given, why nullptr is returned.
 *                  false: nothing is saved (neither the file nor its .tmp is
 *                  there, or the file was made and never written). true:
 *                  something is there and was not read (the folder cannot be
 *                  looked at, the file does not open, its size cannot be told
 *                  or is over maxBytes, there is no memory for it, its read
 *                  stopped short or left an error, the read for its end
 *                  failed, or it holds more than its size said). false when
 *                  the file is returned.
 * @return The file's bytes with a 0 after them, in memory that the caller
 *         frees with free(); or nullptr. Never a part of the file.
 */
static inline char *tankalarm_posix_read_whole(const char *path, long maxBytes, bool *unread) {
  // "Nothing is saved" is believed only of a folder that was looked at just before. LittleFS can
  // show the call that follows one that failed the folder as it was one change earlier (see
  // above): after a first save that the power cut short, a folder without this file. The look
  // uses that up, whatever it answers. Where the look fails too, nothing is opened, and where
  // it found the file and the file then is not there, the file is not taken for absent.
  const int there = tankalarm_posix_path_state(path);
  if (there == -1) {
    if (unread) *unread = true;
    return nullptr;
  }
  if (unread) *unread = false;
  FILE *fp = tankalarm_posix_fopen_saved(path, "r");
  if (fp == nullptr) {
    // Only "no such file", for it and for its .tmp, is a file that is not there.
    if (unread) *unread = (errno != ENOENT) || (there == 1);
    return nullptr;
  }
  // -1 when the size cannot be told: 0 is then no guess.
  const long size = tankalarm_posix_file_size(fp);
  if (size == 0) {
    // Made and never written: nothing was saved in it. The size is not taken at its word: the
    // file's end is read for, here and below (at a file's end that read needs no flash). A file
    // that holds a byte past the size it gave is there, and what it holds is not known.
    const bool empty = (fgetc(fp) == EOF) && !ferror(fp);
    fclose(fp);
    if (unread) *unread = !empty;
    return nullptr;
  }
  // From here on a failure is a file that is there.
  if (unread) *unread = true;
  if (size < 0 || size > maxBytes) {
    fclose(fp);
    return nullptr;
  }
  char *text = (char *)malloc((size_t)size + 1);
  if (text == nullptr) {
    fclose(fp);
    return nullptr;
  }
  const size_t got = fread(text, 1, (size_t)size, fp);
  // A part of the file is not the file: parsing it would report bad contents. A read that
  // stopped short, or that handed on all it was asked for and left an error all the same, is not
  // followed by another. (newlib's fread() comes back with all only when no read failed; the
  // test does not lean on that. The fgetc() above, for a size of 0, follows
  // tankalarm_posix_file_size(), which answers -1 when it leaves an error.)
  const bool whole = (got == (size_t)size) && !ferror(fp) && (fgetc(fp) == EOF) && !ferror(fp);
  fclose(fp);
  if (!whole) {
    free(text);
    Serial.print(F("Could not read all of: "));
    Serial.println(path);
    return nullptr;
  }
  text[got] = '\0';
  if (unread) *unread = false;
  return text;
}

/**
 * For tankalarm_posix_put_tmp_in_place(): takes away a .tmp that stat() shows
 * as no plain file, beside a file that is there (see above), so that a save
 * opens a new one. Call it only after a look that went through.
 *
 * @return false when it could not be taken away. Nothing may be written then.
 */
static inline bool tankalarm_posix_remove_tmp_of_no_kind(const char *path, const char *tmpPath) {
  if (remove(tmpPath) == 0) {
    return true;
  }
  tankalarm_posix_log_error("remove", tmpPath);
  Serial.print(F("Its .tmp is no plain file and could not be removed, so nothing is written: "));
  Serial.println(path);
  return false;
}

/**
 * Puts a file's .tmp in the file's place when it is the file's only copy (see
 * above). Call it before anything writes to the .tmp, or starts a new file
 * beside it.
 *
 * @param path     The file's path
 * @param tmpPath  Its .tmp (path + ".tmp" for tankalarm_posix_write_file_atomic())
 * @return true when the .tmp may be written: the file is there (a .tmp beside
 *         it is a save that never took its place), there is no .tmp, the .tmp
 *         is empty (no copy of anything, and left where it is), or the .tmp
 *         was renamed into the file's place. false when the .tmp may be
 *         the only copy and is still there: its rename failed, or it cannot be
 *         told whether the file or the .tmp is there. Nothing may be written
 *         then: the .tmp stays as it is, and is read again. false also where
 *         the file was found only after a look that did not find it, or after
 *         a rename here that failed, and the .tmp beside it is no plain file
 *         and could not be taken away (or, after that rename, could not be
 *         looked at).
 */
static inline bool tankalarm_posix_put_tmp_in_place(const char *path, const char *tmpPath) {
  int file = tankalarm_posix_path_state(path);
  if (file == -1) {
    // A look can fail for what the call before it left behind, with the flash at rest (see
    // above), and has then read the flash anew: the file is asked for once more, or a save would
    // be given up that nothing stands against.
    file = tankalarm_posix_path_state(path);
  }
  if (file == 1) {
    // The look that said so can be the call right after one that failed: the caller's last
    // call, this helper's own last look in a save that it refused, or the look above. "There"
    // can then be the earlier folder's answer (see above), of a file that the folder's last
    // change took away, and its .tmp, the only copy, would be written over as a save that never
    // took the file's place. That look went through, so the file is asked for once more, and
    // this answer is the one that counts.
    file = tankalarm_posix_path_state(path);
  }
  if (file == 1) {
    return true;
  }
  // "Not there" can be the earlier folder's answer in the same way: the .tmp of a file that is
  // there, a save that never took its place, would be renamed over it. So nothing goes by that
  // answer alone either. The look at the .tmp follows one that went through, and where it finds
  // a .tmp the file is asked for again. Where the file's look failed twice, or failed after
  // one that went through, the next would follow a call that failed in its turn: nothing is
  // looked at further, and nothing may be written.
  long tmpSize = -1;
  int tmp = -1;
  if (file == 0) {
    tmp = tankalarm_posix_path_state(tmpPath, &tmpSize);
    if (tmp == 0) {
      return true;
    }
    if (tmp == 1) {
      file = tankalarm_posix_path_state(path);
      if (file == 1) {
        // The look that did not find the file was told of the earlier folder, and the file is
        // there. A .tmp that is no plain file is taken away before the writer opens it (see
        // above): the looks before this went through.
        return tmpSize >= 0 || tankalarm_posix_remove_tmp_of_no_kind(path, tmpPath);
      }
    }
  }
  if (file == 0 && tmp == 1) {
    if (tmpSize == 0) {
      return true;  // made and never written (see above)
    }
    if (rename(tmpPath, path) == 0) {
      Serial.print(F("Put its .tmp in its place: "));
      Serial.println(path);
      return true;
    }
    tankalarm_posix_log_error("rename", tmpPath);
    // A rename that went as far as the file's new name and failed after it left the data there.
    // That is the rename which can leave the .tmp's name to be seen as no plain file (see
    // above), so the .tmp is looked at once more, and such a one is taken away before the writer
    // opens it. The file is asked for before that, and the answer that counts is one that
    // follows a look that went through: the look right after the rename that failed can be told
    // of the folder as it was one change earlier ("there" of a file that the folder's last
    // change took away, "not there" of the one this rename put in place), or fail in its turn
    // (with the flash at rest: see above), and the look after one that failed can be told of
    // the earlier folder as well. So the file is asked for twice, or three times when the first
    // of them fails. Where the second fails too, or the last one fails after one that went
    // through, nothing may be written.
    int fileAfter = tankalarm_posix_path_state(path);
    if (fileAfter == -1) {
      fileAfter = tankalarm_posix_path_state(path);
    }
    if (fileAfter != -1) {
      fileAfter = tankalarm_posix_path_state(path);
    }
    if (fileAfter == 1) {
      tmp = tankalarm_posix_path_state(tmpPath, &tmpSize);
      if (tmp == -1) {
        // The writer's open would follow a call that failed.
        Serial.print(F("Cannot look at its .tmp, so nothing is written: "));
        Serial.println(path);
        return false;
      }
      return tmp == 0 || tmpSize >= 0 || tankalarm_posix_remove_tmp_of_no_kind(path, tmpPath);
    }
    if (fileAfter == 0) {
      Serial.print(F("Only in its .tmp, which could not be renamed, so nothing is written: "));
      Serial.println(path);
      return false;
    }
    // No answer: whether that rename left the file in its place is not known.
  }
  Serial.print(F("Cannot tell whether only its .tmp holds it, so nothing is written: "));
  Serial.println(path);
  return false;
}

/**
 * Atomic file write using write-to-temp-then-rename pattern.
 * Prevents data loss if power fails during a save operation.
 *
 * On LittleFS (Mbed OS), rename() atomically replaces the target file.
 * If power fails during fwrite(), the original file is untouched.
 * If power fails during rename(), LittleFS recovers to old or new state.
 *
 * Binary-safe: opens temp file in "wb" mode.  Text callers can pass
 * string bytes directly — the only difference on this platform is that
 * no newline translation occurs (LittleFS has none anyway).
 *
 * A .tmp that is the file's only copy (its rename failed while the file was
 * not there) is put in the file's place before anything is written, or
 * nothing is: see tankalarm_posix_put_tmp_in_place().
 *
 * @param path   Target file path (e.g., "/fs/server_config.json")
 * @param data   Data buffer to write (text or binary)
 * @param len    Number of bytes to write
 * @return true on success, false on any error (original file preserved, and
 *         a .tmp that is its only copy kept)
 */
static inline bool tankalarm_posix_write_file_atomic(const char *path,
                                                      const char *data,
                                                      size_t len)
{
    // Build temp path: append ".tmp" suffix
    size_t pathLen = strlen(path);
    if (pathLen == 0 || pathLen > 250) {  // 250 + 4 (.tmp) + 1 (null) = 255
        Serial.println(F("atomic write: path too long or empty"));
        return false;
    }
    char tmpPath[256];
    memcpy(tmpPath, path, pathLen);
    memcpy(tmpPath + pathLen, ".tmp", 5);  // includes null terminator

    // Step 0: a .tmp that is the file's only copy goes into the file's place
    // first. Step 1 writes over that .tmp, and would take the copy away before
    // the new data took the file's place; nothing is written while it stays.
    if (!tankalarm_posix_put_tmp_in_place(path, tmpPath)) {
        return false;
    }

    // Step 1: Write data to temporary file
    FILE *fp = fopen(tmpPath, "wb");
    if (!fp) {
        tankalarm_posix_log_error("atomic:fopen", tmpPath);
        Serial.print(F("atomic write failed (fopen): "));
        Serial.println(path);
        return false;
    }

    size_t written = fwrite(data, 1, len, fp);
    int writeErr = ferror(fp);

    // fclose() on Mbed OS flushes all buffers and syncs to storage.
    // No separate fsync() needed on this platform.
    fclose(fp);

    if (writeErr || written != len) {
        tankalarm_posix_log_error("atomic:fwrite", tmpPath);
        Serial.print(F("atomic write failed (fwrite): "));
        Serial.println(path);
        remove(tmpPath);  // Clean up partial temp file to free flash space
        return false;
    }

    // Step 2: Atomic rename — replaces target in one operation.
    // LittleFS rename() atomically handles overwriting an existing target.
    // Do NOT call remove(path) first — that creates a data-loss window.
    if (rename(tmpPath, path) != 0) {
        tankalarm_posix_log_error("atomic:rename", path);
        Serial.print(F("atomic write failed (rename): "));
        Serial.println(path);
        // Leave tmpPath on disk — recovery code can complete the rename on boot.
        // Where the file is not there, tankalarm_posix_fopen_saved() reads it.
        return false;
    }

    return true;
}

/**
 * Boot-time recovery of one file's .tmp, left by an interrupted atomic write:
 *  - If both the .tmp and the file are there → remove the .tmp (the file is
 *    intact; the .tmp is a save that never took its place: an older one, or an
 *    empty one)
 *  - If only the .tmp is there → complete the rename (only copy of data). When
 *    that fails the .tmp stays: tankalarm_posix_fopen_saved() reads it as the
 *    file, and the next write puts it in place first. An empty .tmp is removed
 *    instead: the file's first save was cut short before anything was in it,
 *    and an empty file in the file's place would pass for a saved one.
 *  - If either cannot be told to be there or not → leave both as they are.
 *
 * Both are looked at with stat(), not with fopen(): a file that is there but
 * fails to open must not pass for one that is not, or its .tmp would be renamed
 * over it.
 *
 * @param path     The file's path (e.g., "/fs/server_config.json")
 * @param tmpPath  Its .tmp (path + ".tmp" for tankalarm_posix_write_file_atomic())
 */
static inline void tankalarm_posix_recover_tmp(const char *path, const char *tmpPath) {
    // This look can be the call right after one that failed (the entry before this one in a
    // start's list), and its answer then the earlier folder's (see above). It is taken for no
    // more than "there may be a .tmp": what is done goes by the looks that follow it.
    int tmp = tankalarm_posix_path_state(tmpPath);
    if (tmp == 0) {
        return;
    }
    const int file = (tmp == 1) ? tankalarm_posix_path_state(path) : -1;
    if (file == 1) {
        if (remove(tmpPath) == 0) {
            Serial.print(F("tmp cleanup: removed orphan "));
            Serial.println(tmpPath);
        } else {
            tankalarm_posix_log_error("remove", tmpPath);
        }
        return;
    }
    long tmpSize = -1;
    if (file == 0) {
        // The .tmp is the file's only copy unless it is empty, and whether it is empty is asked
        // now, after the look at the file went through: the first look may have been told of a
        // .tmp with nothing in it yet, as it was before its save was closed.
        tmp = tankalarm_posix_path_state(tmpPath, &tmpSize);
        if (tmp == 0) {
            return;
        }
    }
    if (file != 0 || tmp != 1) {
        Serial.print(F("tmp cleanup: cannot tell whether it or its .tmp is there; both left as they are: "));
        Serial.println(path);
        return;
    }
    if (tmpSize == 0) {
        if (remove(tmpPath) == 0) {
            Serial.print(F("tmp cleanup: removed empty "));
            Serial.println(tmpPath);
        } else {
            tankalarm_posix_log_error("remove", tmpPath);
        }
        return;
    }
    if (rename(tmpPath, path) == 0) {
        Serial.print(F("tmp cleanup: recovered "));
    } else {
        tankalarm_posix_log_error("rename", tmpPath);
        Serial.print(F("tmp cleanup: rename failed, read from its .tmp: "));
    }
    Serial.println(path);
}

/**
 * Boot-time cleanup for orphaned .tmp files left by interrupted atomic writes:
 * tankalarm_posix_recover_tmp() for each path in the list and its path.tmp.
 *
 * Call once during setup(), after the filesystem is mounted.
 *
 * @param paths      Array of canonical file paths (e.g., "/fs/server_config.json")
 * @param pathCount  Number of entries in the array
 */
static inline void tankalarm_posix_cleanup_tmp_files(const char * const paths[],
                                                      size_t pathCount)
{
    for (size_t i = 0; i < pathCount; i++) {
        size_t pathLen = strlen(paths[i]);
        if (pathLen == 0 || pathLen > 250) continue;

        char tmpPath[256];
        memcpy(tmpPath, paths[i], pathLen);
        memcpy(tmpPath + pathLen, ".tmp", 5);
        tankalarm_posix_recover_tmp(paths[i], tmpPath);
    }
}

#endif // TANKALARM_POSIX_FILE_IO_AVAILABLE

// ============================================================================
// LittleFS Atomic File Write (non-POSIX STM32duino builds)
// ============================================================================
#if defined(TANKALARM_FILESYSTEM_AVAILABLE) && !defined(TANKALARM_POSIX_FILE_IO_AVAILABLE)

/**
 * Atomic file write for Arduino LittleFS (STM32duino).
 * Same write-to-temp-then-rename pattern as the POSIX version.
 *
 * @param path   Target file path (e.g., "/client_config.json")
 * @param data   Data buffer to write
 * @param len    Number of bytes to write
 * @return true on success, false on any error (original file preserved)
 */
static bool tankalarm_littlefs_write_file_atomic(const char *path,
                                                  const uint8_t *data,
                                                  size_t len)
{
    String tmpPath = String(path) + ".tmp";

    File tmp = LittleFS.open(tmpPath.c_str(), "w");
    if (!tmp) {
        Serial.print(F("atomic write failed (open): "));
        Serial.println(path);
        return false;
    }

    size_t written = tmp.write(data, len);
    tmp.close();

    if (written != len) {
        Serial.print(F("atomic write failed (write): "));
        Serial.println(path);
        LittleFS.remove(tmpPath.c_str());
        return false;
    }

    // LittleFS.rename() atomically overwrites existing target on STM32.
    // Do NOT call LittleFS.remove(path) first.
    if (!LittleFS.rename(tmpPath.c_str(), path)) {
        Serial.print(F("atomic write failed (rename): "));
        Serial.println(path);
        return false;
    }

    return true;
}

/**
 * Boot-time cleanup for orphaned .tmp files (LittleFS variant).
 * Same logic as the POSIX version — see tankalarm_posix_cleanup_tmp_files().
 */
static void tankalarm_littlefs_cleanup_tmp_files(const char * const paths[],
                                                  size_t pathCount)
{
    for (size_t i = 0; i < pathCount; i++) {
        String tmpPath = String(paths[i]) + ".tmp";
        if (!LittleFS.exists(tmpPath.c_str())) continue;

        if (LittleFS.exists(paths[i])) {
            LittleFS.remove(tmpPath.c_str());
            Serial.print(F("tmp cleanup: removed orphan "));
            Serial.println(tmpPath);
        } else {
            if (LittleFS.rename(tmpPath.c_str(), paths[i])) {
                Serial.print(F("tmp cleanup: recovered "));
                Serial.println(paths[i]);
            } else {
                Serial.print(F("tmp cleanup: rename failed "));
                Serial.println(paths[i]);
            }
        }
    }
}

#endif // TANKALARM_FILESYSTEM_AVAILABLE && !TANKALARM_POSIX_FILE_IO_AVAILABLE

#endif // TANKALARM_PLATFORM_H
