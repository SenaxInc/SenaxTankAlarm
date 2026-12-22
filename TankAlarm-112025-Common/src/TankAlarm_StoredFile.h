/**
 * TankAlarm_StoredFile.h
 *
 * Loading a stored file so that "nothing was saved" is never mixed up with
 * "it is there and was not read", and mounting a file system so that only a
 * device that holds none is formatted.
 *
 * The rule: a file that is there and was not read whole is never written over.
 *
 * Before this, a loader answered a file that failed to open, to be measured,
 * to fit in memory or to be read in the same way as a file that was never
 * saved: it left its data empty, and the next save wrote the empty data over
 * the file. The same went for the file system as a whole: a mount that failed
 * for any reason was answered with a format.
 *
 * Copyright (c) 2025 Senax Inc. All rights reserved.
 */

#ifndef TANKALARM_STORED_FILE_H
#define TANKALARM_STORED_FILE_H

#include <Arduino.h>
#include "TankAlarm_Platform.h"

// ============================================================================
// What a load found
// ============================================================================

enum TankAlarmStored : uint8_t {
  // Nothing was saved: neither the file nor its .tmp is there, or the file is
  // empty. A save may start the file.
  TANKALARM_STORED_NONE = 0,
  // Read whole, and what it holds was taken up. A save may replace it.
  TANKALARM_STORED_READ = 1,
  // There, and not read whole this time: it did not open, its size could not be
  // told, it is larger than the loader reads, there was no memory for it, a read
  // failed, or it holds more than it measured. Another try may read it. Nothing
  // may be written over it.
  TANKALARM_STORED_UNREAD = 2,
  // Read whole, and what it holds cannot be used (it does not parse). Another
  // try reads the same bytes. It is moved aside before a save starts a new file.
  TANKALARM_STORED_DAMAGED = 3
};

/** A word for a load's answer, for logs and status pages. */
static inline const char *tankalarm_stored_name(TankAlarmStored stored) {
  switch (stored) {
    case TANKALARM_STORED_NONE:    return "none";
    case TANKALARM_STORED_READ:    return "read";
    case TANKALARM_STORED_UNREAD:  return "unread";
    case TANKALARM_STORED_DAMAGED: return "damaged";
  }
  return "unread";
}

// A load of a file that the device fills again by itself is tried this many
// times at the start, this far apart, before the file counts as unread.
#ifndef TANKALARM_STORED_LOAD_ATTEMPTS
#define TANKALARM_STORED_LOAD_ATTEMPTS 3
#endif
#ifndef TANKALARM_STORED_LOAD_RETRY_MS
#define TANKALARM_STORED_LOAD_RETRY_MS 100UL
#endif

#ifdef TANKALARM_POSIX_FILE_IO_AVAILABLE

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>

// ============================================================================
// Opening a stored file to read it
// ============================================================================

/**
 * Opens a stored file for a loader, after a look at the file with stat(): the
 * file when the look found it, and otherwise what tankalarm_posix_fopen_saved()
 * opens (the file, or its .tmp when the file is not there).
 *
 * Why the look: LittleFS v1, the Opta's file system, notes which bytes of the
 * flash its read buffer holds before it reads them, and keeps the note when
 * the read fails. The call that met the failure answers with its error. The
 * next call that looks into the folder can then take the buffer's old bytes
 * for the start of the folder's first block, and it answers, with no error,
 * from the folder as it was one change earlier, or from a folder that ends
 * after its first file. In such an answer a file that is there is "not there"
 * (ENOENT), or is what it was one save earlier. That call reads the flash
 * anew on its way, so the call after it is answered from the folder as it is.
 *
 * A loader that took such a "not there" for "nothing was saved" would let the
 * next save write over the file. So the open that a loader goes by is never
 * the first look into the folder after a call that may have failed: a look
 * comes before it. When the look itself fails, nothing is opened (the open
 * would be that first look), and the file counts as not read.
 *
 * (Found by running LittleFS's own code on a PC, with a read of the flash
 * failing at each place in turn. Not seen on a board.)
 *
 * When the look found the file, the file alone is opened. A .tmp beside a file
 * is a save that never took the file's place: it can be cut short, or empty.
 * Should the open then say "not there", one of the two answers is wrong, and
 * the file counts as not read: its .tmp is not read in its place.
 *
 * @param path  The file's path (e.g., "/fs/contacts_config.json")
 * @param mode  An fopen() mode that reads ("r" or "rb")
 * @return The open file, or nullptr. errno is then ENOENT only when neither
 *         the file nor its .tmp is there. With any other value it cannot be
 *         told whether the file is there, or it is there and did not open:
 *         the file was not read.
 */
static inline FILE *tankalarm_posix_fopen_stored(const char *path, const char *mode) {
  const int seen = tankalarm_posix_path_state(path);
  if (seen < 0) {
    return nullptr;  // with the look's error in errno, which is not ENOENT
  }
  if (seen == 0) {
    // Not there, by a look: the file after all, or its .tmp when that is its only copy.
    return tankalarm_posix_fopen_saved(path, mode);
  }
  // The look found the file. tankalarm_posix_fopen_saved() reads the .tmp where its open, and a
  // look after it, say "not there", and a .tmp beside a file is not the file.
  FILE *fp = fopen(path, mode);
  if (fp == nullptr && errno == ENOENT) {
    // The look found the file and the open did not: one of the two answers is wrong.
    errno = EIO;
  }
  return fp;
}

// ============================================================================
// Reading a stored file whole
// ============================================================================

/**
 * Reads a file that tankalarm_posix_write_file_atomic() writes (the file, or
 * its .tmp when the file is not there) whole into memory. It is opened with
 * tankalarm_posix_fopen_stored().
 *
 * @param path      The file's path (e.g., "/fs/contacts_config.json")
 * @param maxBytes  The most the caller takes. A larger file is not read.
 * @param outText   Set to the file's bytes with a '\0' after them, from
 *                  malloc(): the caller free()s it. nullptr unless the answer
 *                  is TANKALARM_STORED_READ.
 * @param outLen    Set to the number of bytes, without the '\0'
 * @param noMemory  If given, set to true when the file was not read for want
 *                  of memory alone, and to false in every other case. Nothing is
 *                  wrong with such a file, as far as this call saw: it can read
 *                  the next time.
 * @return TANKALARM_STORED_NONE, TANKALARM_STORED_READ or
 *         TANKALARM_STORED_UNREAD. (Whether the bytes can be used is the
 *         caller's to tell: it answers TANKALARM_STORED_DAMAGED for bytes that
 *         were read whole and do not parse.)
 */
static inline TankAlarmStored tankalarm_posix_read_saved(const char *path, size_t maxBytes,
                                                          char **outText, size_t *outLen,
                                                          bool *noMemory = nullptr) {
  *outText = nullptr;
  *outLen = 0;
  if (noMemory != nullptr) {
    *noMemory = false;
  }

  FILE *fp = tankalarm_posix_fopen_stored(path, "rb");
  if (fp == nullptr) {
    if (errno == ENOENT) {
      return TANKALARM_STORED_NONE;  // neither the file nor its .tmp is there
    }
    if (noMemory != nullptr) {
      *noMemory = (errno == ENOMEM);  // for the open file itself, which has a buffer of its own
    }
    tankalarm_posix_log_error("read_saved:fopen", path);
    Serial.print(F("Stored file did not open, or could not be looked for; left as it is: "));
    Serial.println(path);
    return TANKALARM_STORED_UNREAD;
  }

  const char *why = nullptr;
  char *text = nullptr;
  // -1 also where the place could not be put back at the start, or a read inside the look failed:
  // the file is then not read from anywhere (tankalarm_posix_file_size()).
  const long size = tankalarm_posix_file_size(fp);
  if (size < 0) {
    why = "its size cannot be told";
  } else if (size == 0) {
    // An empty file holds nothing that a save could lose. A read confirms that it is empty.
    const bool empty = (fgetc(fp) == EOF) && !ferror(fp);
    fclose(fp);
    if (empty) {
      return TANKALARM_STORED_NONE;
    }
    Serial.print(F("Stored file measures 0 bytes and does not read as empty; left as it is: "));
    Serial.println(path);
    return TANKALARM_STORED_UNREAD;
  } else if ((unsigned long)size > (unsigned long)maxBytes) {
    why = "it is larger than this firmware reads";
  } else {
    text = (char *)malloc((size_t)size + 1);
    if (text == nullptr) {
      why = "no memory to read it";
      if (noMemory != nullptr) {
        *noMemory = true;
      }
    } else {
      const size_t got = fread(text, 1, (size_t)size, fp);
      if (got != (size_t)size || ferror(fp)) {
        why = "a read failed";
      } else if (fgetc(fp) != EOF) {
        // The bytes that were measured are a part of the file, not the file: taken for it,
        // they would parse as damaged, or as a shorter file that the next save writes.
        why = "it holds more than it measured";
      } else if (ferror(fp)) {
        why = "its end could not be read";
      }
    }
  }
  fclose(fp);

  if (why != nullptr) {
    free(text);
    Serial.print(F("Stored file not read ("));
    Serial.print(why);
    Serial.print(F("); left as it is: "));
    Serial.println(path);
    return TANKALARM_STORED_UNREAD;
  }
  text[size] = '\0';
  *outText = text;
  *outLen = (size_t)size;
  return TANKALARM_STORED_READ;
}

// ============================================================================
// Moving a file that cannot be used out of the way
// ============================================================================

/**
 * Moves a stored file aside, to <path><suffix>, so that a new file can be
 * started at <path> while the old bytes stay on the flash. An older file at
 * <path><suffix> is replaced: one copy is kept, the newest.
 *
 * What is moved is what a load reads: the file, or its .tmp when the file is
 * not there. A .tmp beside the file is a save that never took the file's
 * place: it is removed first, because with the file gone it would pass for the
 * file's only copy and be read as the file.
 *
 * A rename that failed is never taken for a move, whatever a look says after
 * it. On LittleFS v1 a rename that fails in its last step has made the new name
 * and left the old one marked: no look finds the old name then, and a save made
 * in its place says it was written and is not found by its name (the load says
 * "nothing saved"), until a restart puts the folder right. A rename that fails
 * sooner has left the file where it was, or shows it with no kind. So after a
 * failed rename nothing may be written to the file until a restart.
 *
 * @param path          The file's path
 * @param suffix        What is added to the path, e.g. ".bad" (1 to 10 characters)
 * @param renameFailed  Set to true when the rename was made and failed (left as
 *                      it is otherwise): the caller then writes nothing to the
 *                      file until a restart. tankalarm_stored_may_save() keeps that.
 * @return true when neither the file nor its .tmp is there any more, so that a
 *         save starts a new file. false when either may still be there (it
 *         cannot be told, or a remove or the rename failed): nothing may be
 *         written then.
 */
static inline bool tankalarm_posix_set_aside(const char *path, const char *suffix,
                                             bool *renameFailed = nullptr) {
  const size_t pathLen = strlen(path);
  const size_t suffixLen = strlen(suffix);
  if (pathLen == 0 || pathLen > 240 || suffixLen == 0 || suffixLen > 10) {
    return false;
  }
  char tmpPath[256];
  memcpy(tmpPath, path, pathLen);
  memcpy(tmpPath + pathLen, ".tmp", 5);  // includes null terminator
  char asidePath[256];
  memcpy(asidePath, path, pathLen);
  memcpy(asidePath + pathLen, suffix, suffixLen + 1);

  // What the two looks below say is acted on (a file that is "not there" is written anew, a
  // .tmp beside the file is removed), and the first look into the folder after a call that
  // failed can be wrong: see tankalarm_posix_fopen_stored(). So a look whose own answer is
  // not used comes first.
  const int looked = tankalarm_posix_path_state(asidePath);
  const int file = (looked >= 0) ? tankalarm_posix_path_state(path) : -1;
  const int tmp = (file >= 0) ? tankalarm_posix_path_state(tmpPath) : -1;
  if (file < 0 || tmp < 0) {
    Serial.print(F("Cannot tell whether it or its .tmp is there, so it is not moved aside: "));
    Serial.println(path);
    return false;
  }
  if (file == 0 && tmp == 0) {
    return true;  // nothing is there
  }

  const char *from = path;
  if (file == 1) {
    if (tmp == 1 && remove(tmpPath) != 0) {
      tankalarm_posix_log_error("set_aside:remove", tmpPath);
      Serial.print(F("Its .tmp could not be removed, so it is not moved aside: "));
      Serial.println(path);
      return false;
    }
  } else {
    from = tmpPath;  // the file's only copy, which the load read as the file
  }

  if (rename(from, asidePath) != 0) {
    tankalarm_posix_log_error("set_aside:rename", from);
    // Not taken for a move, whatever a look says now (see above): a file that the rename hid
    // looks like one that it moved. One look is made, and its answer is not used: the first look
    // after a call that failed can be wrong, and what runs next then does not get that one.
    if (renameFailed != nullptr) {
      *renameFailed = true;
    }
    (void)tankalarm_posix_path_state(asidePath);
    Serial.print(F("Could not be moved aside, so nothing is written to it until a restart: "));
    Serial.println(path);
    return false;
  }
  Serial.print(F("Moved aside, a new file is started in its place: "));
  Serial.println(asidePath);
  return true;
}

/**
 * Whether a save may write a stored file, going by what its load found. Call it
 * before anything is written to the file or to its .tmp.
 *
 * @param path        The file's path
 * @param stored      What the load found. Set to TANKALARM_STORED_NONE once the
 *                    file has been moved aside.
 * @param refilled    true for a file that the device fills again by itself (what
 *                    the clients report): one that was not read is moved aside
 *                    to <path>.unread, and the save starts a new file. false for
 *                    a file that holds what a person set: nothing is saved until
 *                    a load has read it.
 * @param moveFailed  The caller's flag for this file, false at a start. Set when
 *                    a rename that moves the file aside fails; while it is set,
 *                    nothing is saved to the file, whatever a load found since,
 *                    until a restart (see tankalarm_posix_set_aside()).
 * @return true when the save may write. A damaged file is moved aside to
 *         <path>.bad first, for either kind of file. false when the file was
 *         not read and must stay, or could not be moved aside, or a move of it
 *         failed before.
 */
static inline bool tankalarm_stored_may_save(const char *path, TankAlarmStored *stored,
                                             bool refilled, bool *moveFailed) {
  if (moveFailed == nullptr || *moveFailed) {
    return false;
  }
  switch (*stored) {
    case TANKALARM_STORED_NONE:
    case TANKALARM_STORED_READ:
      return true;
    case TANKALARM_STORED_DAMAGED:
      if (tankalarm_posix_set_aside(path, ".bad", moveFailed)) {
        *stored = TANKALARM_STORED_NONE;
        return true;
      }
      return false;
    case TANKALARM_STORED_UNREAD:
      if (refilled && tankalarm_posix_set_aside(path, ".unread", moveFailed)) {
        *stored = TANKALARM_STORED_NONE;
        return true;
      }
      return false;
  }
  return false;
}

// ============================================================================
// Mounting a file system without formatting one that is there
// ============================================================================

enum TankAlarmMount : uint8_t {
  TANKALARM_MOUNT_FAILED = 0,        // not mounted; the device was left as it is
  TANKALARM_MOUNT_MOUNTED = 1,       // the file system that was there
  TANKALARM_MOUNT_FORMATTED = 2,     // the device held none: a new, empty one
  TANKALARM_MOUNT_FORMAT_FAILED = 3  // the device held none, and a new one could not be made
};

// What mbed's LittleFileSystem::mount() answers when LittleFS finds no valid
// superblock in the device's first two blocks, with reads that worked:
// lfs_mount() returns LFS_ERR_CORRUPT, which the class hands on as -EILSEQ.
// (A device that fails to start or to be read answers something else: the
// block device's own error, -EIO, -ENOMEM, -EINVAL.)
#ifndef TANKALARM_FS_ERR_NO_FILESYSTEM
#define TANKALARM_FS_ERR_NO_FILESYSTEM (-EILSEQ)
#endif
#ifndef TANKALARM_FS_MOUNT_ATTEMPTS
#define TANKALARM_FS_MOUNT_ATTEMPTS 3
#endif
#ifndef TANKALARM_FS_MOUNT_RETRY_MS
#define TANKALARM_FS_MOUNT_RETRY_MS 250UL
#endif

/**
 * Mounts a file system, and formats the device only when it holds none.
 *
 * A mount can fail while the files are all there: the flash did not answer in
 * time, a read failed, there was no memory. A format answers that with the loss
 * of every file. So the mount is tried TANKALARM_FS_MOUNT_ATTEMPTS times, and
 * the device is formatted only when every try said that no file system is
 * there (a new board, or a superblock that is gone for good). Any other answer
 * leaves the device as it is: there is no storage until the next start.
 *
 * @param fs         An mbed file system (mount() and reformat() take the device)
 * @param device     The block device or partition
 * @param lastError  0 when mounted or formatted. TANKALARM_MOUNT_FAILED: the
 *                   last answer of mount() that was not "no file system".
 *                   TANKALARM_MOUNT_FORMAT_FAILED: the answer of reformat().
 */
template <typename FileSystemT, typename DeviceT>
static inline TankAlarmMount tankalarm_mount_or_format(FileSystemT &fs, DeviceT *device,
                                                       int *lastError) {
  int otherError = 0;  // an answer other than "no file system", when there was one
  for (uint8_t attempt = 0; attempt < TANKALARM_FS_MOUNT_ATTEMPTS; ++attempt) {
    if (attempt > 0) {
      delay(TANKALARM_FS_MOUNT_RETRY_MS);
    }
    const int err = fs.mount(device);
    if (err == 0) {
      *lastError = 0;
      return TANKALARM_MOUNT_MOUNTED;
    }
    if (err != TANKALARM_FS_ERR_NO_FILESYSTEM) {
      otherError = err;
    }
  }
  if (otherError != 0) {
    *lastError = otherError;
    return TANKALARM_MOUNT_FAILED;
  }
  const int formatError = fs.reformat(device);
  *lastError = formatError;
  return (formatError == 0) ? TANKALARM_MOUNT_FORMATTED : TANKALARM_MOUNT_FORMAT_FAILED;
}

#endif // TANKALARM_POSIX_FILE_IO_AVAILABLE

#endif // TANKALARM_STORED_FILE_H
