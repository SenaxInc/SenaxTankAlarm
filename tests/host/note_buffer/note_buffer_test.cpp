// Host tests for the client's note buffer, in the client sketch: bufferNoteForRetry(),
// flushBufferedNotes() with loop()'s flush once a wait is over or the retry is due
// (flushBufferedNotesAfterWait(), and the retry's helpers), and pruneNoteBufferIfNeeded(), with
// the request that a note goes out in (fillNoteRequest(), noteTextBroken()) and what a start does
// for the buffer (recoverOrphanedTmpFiles()). See README.md.
//
// The code under test is the sketch's own text: ../tools/lift_from_sketch.py copies it, by name,
// into the build folder, and this file includes that copy with the Common library's
// TankAlarm_Platform.h.
// A folder on the PC stands for "/cfg": the files are real, and each file call can be made to fail
// in the ways LittleFS on the Opta fails. The Notecard is faked: it takes so many notes, then
// refuses (or refuses every note to one file). millis() is the test's to set.
//
// Two files: pending_notes.log (the buffer) and pending_notes.tmp (what a flush or a prune
// rewrites the buffer through, and what takes the buffer's place in one rename). Besides its
// cases, the test watches every file call for what the firmware must never do with these files
// (bad()), and says so at its end.
//
//   note_buffer_test <folder>     writes its files into <folder>, which it makes

#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "Arduino.h"  // the suite's stub: F(), a Serial that keeps what is printed, millis()
#include <ArduinoJson.h>
#include "../panel_client/failing_alloc.h"

#define P_LOG "/cfg/pending_notes.log"
#define P_TMP "/cfg/pending_notes.tmp"

// "/cfg/..." is the folder's.
static std::string gDir;
static std::string mapped(const char *path) { return gDir + "/" + (path + 5); }
static bool realExists(const char *path) {
  struct stat st;
  return stat(mapped(path).c_str(), &st) == 0;
}
static long realSize(const char *path) {
  struct stat st;
  return stat(mapped(path).c_str(), &st) == 0 ? (long)st.st_size : -1;
}
static std::string realContents(const char *path) {
  std::string t;
  FILE *f = fopen(mapped(path).c_str(), "rb");
  if (!f) return t;
  char b[512];
  size_t n;
  while ((n = fread(b, 1, sizeof(b), f)) > 0) t.append(b, n);
  fclose(f);
  return t;
}
static bool is(const char *path, const char *which) { return strcmp(path, which) == 0; }
static bool isNoteFile(const char *path) { return is(path, P_LOG) || is(path, P_TMP); }
// Any other name that begins like the note buffer's: the firmware has no such file.
static bool isStrayNoteFile(const char *path) {
  return strncmp(path, "/cfg/pending_notes", 18) == 0 && !isNoteFile(path);
}

// What the firmware must never do.
static std::vector<std::string> gBad;
static const char *gCase = "";
static void bad(const std::string &what) { gBad.push_back(std::string(gCase) + ": " + what); }
static bool gInStart = false;  // recoverOrphanedTmpFiles() is running
// Every file the code under test uses is on "/cfg". Another path is not opened on the PC.
static bool outside(const char *call, const char *path) {
  if (strncmp(path, "/cfg/", 5) == 0) return false;
  bad(std::string(call) + " of a path that is not on /cfg: " + path);
  errno = ENOENT;
  return true;
}

static int gFileCalls = 0;  // fopen(), stat(), rename() and remove() calls, whatever they answered
// The last of those calls failed, for another reason than "no such file" (which is an answer), or
// the close of a rewrite or of a note's append did (it reads the folder to write the file's entry
// there), or a write of a rewrite (LittleFS reads the folders when it looks for a free block), or
// a read of the buffer. The call that follows it must not be one that changes the folder (a
// rename, a removal, an open that writes, the close of a rewrite), nor an open of the buffer to
// read it, which is always to write it back: after a read of the folder that failed, LittleFS can
// show the next call the folder as it was one change earlier, and a change made from there, or a
// rewrite of what was read there, writes that earlier state back. A look that goes through (a
// stat()) comes first.
static bool gLastFileCallFailed = false;
// ... and that call was a stat(): a look that failed. A rewrite that is open is closed all the
// same once a write of it has failed or something was written to it (its stream has to be freed,
// and the close of one that holds bytes reads the folder anew), so that close is let through
// after it. Nothing else that changes is.
static bool gLastFailedCallWasALook = false;
// ... or it was a read of the buffer. That one goes through the file's own cache on LittleFS and
// leaves the folder's view alone. The firmware relies on it in one place: a rewrite that nothing
// was written to is closed right after it, with no look between, because a look that failed there
// would be the one call that close must not follow (see h_fclose()). For every other change it is
// held to the rule.
static bool gLastFailedCallWasABufferRead = false;
// The folder as it was one change earlier: what the next file call is shown after the close of a
// note's append failed with the note on the flash (see gAppendCloseFails), or, where a case sets
// it, after a look that failed. Any file call that does not fail uses it up.
static bool gOlderViewNext = false;  // the next file call is shown it
static bool gOlderViewNow = false;   // this one is
// The buffer in that view: there or not (to a look also when it has been taken away since), ...
static bool gOlderLogThere = false;
static std::string gOlderLog;        // ... and what it held
static int gOlderOpens = 0;          // opens of the buffer that were given the older one
static void fileCall(bool changes, const std::string &what) {
  ++gFileCalls;
  if (changes && gLastFileCallFailed) bad("right after a file call that failed: " + what);
  gLastFileCallFailed = false;
  gOlderViewNow = gOlderViewNext;
  gOlderViewNext = false;
}
static void fileCallFailed(bool look = false) {
  if (errno != ENOENT) {
    gLastFileCallFailed = true;
    gLastFailedCallWasALook = look;
    gLastFailedCallWasABufferRead = false;
    gOlderViewNext = gOlderViewNow;  // a call that failed has used nothing up
  }
}
// A write or the close of a rewrite failed, or (bufferRead) a read of the buffer.
static void dataCallFailed(bool bufferRead = false) {
  gLastFileCallFailed = true;
  gLastFailedCallWasALook = false;
  gLastFailedCallWasABufferRead = bufferRead;
}
static bool gRenamesFail = false;
static bool gRenamesMoveThenFail = false;  // the data is under the new name, and the call says no
static int gRenames = 0;
static std::string gFopenFails;  // fopen() of this "/cfg/..." path fails with EIO
static std::string gStatFails;   // stat() of this "/cfg/..." path fails with EIO, ...
static int gStatFailsTimes = -1;  // ... so many times, then it goes through again (-1: every time)
static int gStatFailsAfter = 0;  // ... after so many looks at that path that still go through
static int gStats = 0;  // stat() calls: the looks at the folder
static bool gAppendsFail = false;  // fopen(..., "a") fails with EIO
static bool gAppendWritesFail = false;  // a write to the buffer (a note's append) fails for no room
static size_t gAppendPart = 0;  // ... after so many bytes of the note, which the close puts on the flash
// The close of a note's append says no after the note reached the flash: LittleFS wrote the
// buffer's entry in the folder, and its read of what it wrote failed. The next file call is then
// shown the folder as it was before (gOlderViewNext): to it the buffer is without that note.
static bool gAppendCloseFails = false;
static bool gLookAfterAppendCloseFails = false;  // ... and so does the stat() of the buffer after it
// ... or that call is shown the folder ending after its first file: the buffer is "not there" to
// it, although it was there before the note. (On LittleFS's own code that view was seen after an
// append whose open or write had failed, with the note not on the flash, and not after this
// close. The stub shows it here because it asks the same of the prune and of the flush: the look
// uses the view up whatever it answers, and the buffer is then read as it is.)
static bool gOlderViewIsWithoutTheBuffer = false;
static FILE *gAppendHandle = nullptr;
static bool gLogWasThereBeforeAppend = false;
static std::string gLogBeforeAppend;
static bool gRemovesFail = false;
// The removal of the buffer is on the flash, and the call says no: LittleFS v1 wrote the folder
// block without the file, and its read of what it wrote failed. With gLogRemoveOlderView the
// next file call is shown the folder as it was before, with the buffer.
static bool gLogRemoveTakesEffectThenFails = false;
static bool gLogRemoveOlderView = false;
static int gRemoves = 0;
static int gTmpRemovesFail = 0;  // so many removals of pending_notes.tmp fail, then they work
static int gTmpRemoves = 0;      // removals of pending_notes.tmp that were asked for
static std::set<FILE *> gOpen;   // the files the firmware has open
// pending_notes.tmp, open to write: a rewrite of the buffer by a flush or a prune. What LittleFS
// has of it on the flash is what the close put there. Where the close says no, or a write failed
// (the close then leaves the file's entry alone, and says nothing), the .tmp is what it was before
// it was opened, and one that was not there is there with nothing in it.
static bool gTmpCloseFails = false;
static bool gLookAfterCloseFails = false;  // ... and so does the stat() of the buffer after it
static bool gTmpWritesFail = false;  // writes to it fail; its close does not
static int gTmpWritesFailTimes = -1;  // ... so many of them, then they go through (-1: every one)
static int gTmpWritesGoThroughFirst = 0;  // ... after so many that went through
static int gTmpWriteErrno = ENOSPC;  // ... for no room, or with EIO (a read of the folder failed)
static bool gLookAfterWriteFails = false;  // ... and so does the stat() of the buffer after it
static bool gTmpWriteError = false;  // a write to it failed: ferror() says so
static bool gTmpGotBytes = false;    // something was written to it since it was opened
static int gRewriteOpens = 0;
static int gStatsAtRewriteClose = -1;  // the looks that had been made when the rewrite was closed
static FILE *gTmpWriteHandle = nullptr;
static bool gTmpWasThere = false;
static std::string gTmpBefore;
static std::set<FILE *> gTmpReadHandles;
// The buffer, open to read.
static int gLogReadsFailAfter = -1;  // fgets()/fread() of the buffer fail once so many went through
static bool gLookAfterReadFails = false;  // ... and so does the stat() of the buffer after it
// The reads of the buffer come to an end before the size that was told of it, with no error: so
// many go through first. No file system does that; a prune does not rest on it.
static int gLogEndsAfterReads = -1;
// ... or at a place in it: a read across that place brings the part before it, and the reads from
// there on bring nothing.
static long gLogEndsAt = -1;
static int gLogReadCalls = 0;  // fread() of the buffer, as often as it was called
// The read that fails hands on a part of what was asked, as the Opta's C library does: see
// h_fgets().
static bool gLogFailedReadGivesAPart = false;
// A seek in the buffer says 0 and leaves a read error behind: see h_fseek().
static bool gLogSeekToEndLeavesError = false;
static bool gLogSeekToPlaceLeavesError = false;
static bool gLogSeekToPlaceFails = false;  // such a seek says no itself, and ferror() says nothing
static FILE *gLogHandle = nullptr;
static bool gLogReadError = false;
static int gLogReads = 0;  // times the buffer was opened to be read

static void putBack(const char *path, bool wasThere, const std::string &before) {
  FILE *f = fopen(mapped(path).c_str(), "wb");
  if (f) {
    if (wasThere) fwrite(before.data(), 1, before.size(), f);
    fclose(f);
  }
}

static FILE *h_fopen(const char *path, const char *mode) {
  const bool writes = (mode[0] != 'r' || strchr(mode, '+') != nullptr);
  const bool gLastFileCallFailedBefore = gLastFileCallFailed;
  fileCall(writes, std::string("opens to write ") + path);
  if (outside("fopen()", path)) return nullptr;
  const bool rewrite = is(path, P_TMP) && writes;
  if (isStrayNoteFile(path)) bad(std::string("opens ") + path);
  // Whether a .tmp holds anything is what stat() says of its size: it is never opened to be read.
  if (is(path, P_TMP) && !writes) bad("pending_notes.tmp is opened to be read");
  if (gInStart && is(path, P_LOG)) bad("a start opens the buffer");
  if (gInStart && isNoteFile(path) && writes) bad(std::string("a start opens to write: ") + path);
  // The buffer is read to be written back (by a flush or a prune): right after a call that failed
  // such an open could read the buffer as it was one change earlier.
  if (is(path, P_LOG) && !writes && gLastFileCallFailedBefore) {
    bad("right after a file call that failed: opens the buffer to read it");
  }
  if (rewrite) {
    if (mode[0] != 'w') bad("pending_notes.tmp is opened to be added to");
    // A rewrite is started only beside a buffer: a .tmp that is all there is must not be
    // written over.
    if (!realExists(P_LOG)) bad("pending_notes.tmp is opened to be written while there is no buffer");
    if (gLogHandle == nullptr) {
      bad("pending_notes.tmp is opened to be written while the buffer is not open");
    }
  }
  // A note starts a buffer where there is none. Not beside a .tmp that is all there is: the next
  // start would take the new buffer for the buffer, and remove the .tmp with its notes. The try is
  // what is judged, so an open that is made to fail below is held to it as well.
  const bool append = is(path, P_LOG) && mode[0] == 'a';
  if (append && !realExists(path) && realSize(P_TMP) > 0) {
    bad("a note starts a new buffer beside a pending_notes.tmp that is all there is");
  }
  if (!gFopenFails.empty() && gFopenFails == path) {
    errno = EIO;
    fileCallFailed();
    return nullptr;
  }
  if (gAppendsFail && mode[0] == 'a') {
    errno = EIO;
    fileCallFailed();
    return nullptr;
  }
  if (rewrite) {
    gTmpWasThere = realExists(path);
    gTmpBefore = realContents(path);
  }
  if (append) {
    gLogWasThereBeforeAppend = realExists(path);
    gLogBeforeAppend = realContents(path);
  }
  // The buffer as it was one change earlier, to the open that is shown it: a copy of it is opened
  // in the buffer's stead, or there is "no such file".
  const bool older = gOlderViewNow && is(path, P_LOG) && !writes;
  if (older) {
    ++gOlderOpens;
    if (!gOlderLogThere) {
      errno = ENOENT;
      return nullptr;
    }
    FILE *copy = fopen((gDir + "/older_view_of_the_buffer").c_str(), "wb");
    if (copy) {
      fwrite(gOlderLog.data(), 1, gOlderLog.size(), copy);
      fclose(copy);
    }
  }
  FILE *fp = fopen(older ? (gDir + "/older_view_of_the_buffer").c_str() : mapped(path).c_str(), mode);
  if (!fp) {
    fileCallFailed();
    return nullptr;
  }
  gOpen.insert(fp);
  if (append) gAppendHandle = fp;
  if (rewrite) {
    ++gRewriteOpens;
    gTmpWriteHandle = fp;
    gTmpWriteError = false;
    gTmpGotBytes = false;
  } else if (is(path, P_TMP)) {
    gTmpReadHandles.insert(fp);
  }
  if (is(path, P_LOG) && mode[0] == 'r') {
    gLogHandle = fp;
    gLogReadError = false;
    ++gLogReads;
  }
  return fp;
}
static int h_fclose(FILE *fp) {
  gOpen.erase(fp);
  if (fp == gLogHandle) gLogHandle = nullptr;
  gTmpReadHandles.erase(fp);
  if (fp == gAppendHandle) {
    gAppendHandle = nullptr;
    if (gAppendCloseFails) {
      fclose(fp);  // the note is on the flash
      errno = EIO;
      dataCallFailed();
      gOlderViewNext = true;
      gOlderLogThere = gLogWasThereBeforeAppend && !gOlderViewIsWithoutTheBuffer;
      gOlderLog = gLogBeforeAppend;
      if (gLookAfterAppendCloseFails) gStatFails = P_LOG;
      return EOF;
    }
  }
  if (fp == gTmpWriteHandle) {
    gTmpWriteHandle = nullptr;
    gStatsAtRewriteClose = gStats;
    // The close of a rewrite writes the file's entry in the folder (also after a write that
    // failed, once a later one went through): it does not follow a write that failed without a
    // look between.
    if (gLastFileCallFailed && !gLastFailedCallWasALook && !gLastFailedCallWasABufferRead) {
      bad("right after a write that failed: closes the rewrite");
    }
    // After a read of the buffer that failed (and no write that did), what comes next goes by the
    // rewrite. One that nothing was written to is closed at once: its close writes no data, and
    // the file's entry where a .tmp with bytes was there before the pass (nothing at all where the
    // .tmp is new or was empty). A look made in between can fail, and that close right after a
    // look that failed is what LittleFS answers by writing the folder back one change (the note
    // queued last would be gone).
    if (gLastFileCallFailed && gLastFailedCallWasALook && !gTmpWriteError && !gTmpGotBytes) {
      bad("right after a look that failed, with nothing written to the rewrite: closes the rewrite");
    }
    // One that holds notes is closed after a look at the folder. Its close begins by writing them
    // out, for which LittleFS reads the folder anew whatever a look left behind, so a look that
    // failed does no harm there; and the look takes the next read of the flash that fails, which
    // would otherwise fall into that write's search for a free block.
    if (gLastFileCallFailed && gLastFailedCallWasABufferRead && gTmpGotBytes) {
      bad("right after a read of the buffer that failed, with notes written to the rewrite: closes the rewrite");
    }
    if (gTmpWriteError || gTmpCloseFails) {
      fclose(fp);
      putBack(P_TMP, gTmpWasThere, gTmpBefore);
      // After a write that failed, the close itself says nothing. Here it reads no folder either:
      // a look that failed before it still stands.
      if (!gTmpCloseFails) return 0;
      errno = EIO;
      dataCallFailed();
      if (gLookAfterCloseFails) gStatFails = P_LOG;
      return EOF;
    }
    gLastFileCallFailed = false;  // a close that went through read the folder
  }
  return fclose(fp);
}
static bool tmpWriteFails(FILE *fp) {
  if (fp != gTmpWriteHandle || !gTmpWritesFail) return false;
  if (gTmpWritesGoThroughFirst > 0) {
    --gTmpWritesGoThroughFirst;
    return false;
  }
  if (gTmpWritesFailTimes == 0) return false;
  if (gTmpWritesFailTimes > 0) --gTmpWritesFailTimes;
  gTmpWriteError = true;
  errno = gTmpWriteErrno;
  dataCallFailed();
  if (gLookAfterWriteFails) gStatFails = P_LOG;
  return true;
}
__attribute__((format(printf, 2, 3))) static int h_fprintf(FILE *fp, const char *format, ...) {
  if (tmpWriteFails(fp)) return -1;
  va_list args;
  va_start(args, format);
  if (fp == gAppendHandle && gAppendWritesFail) {
    char *text = nullptr;
    if (vasprintf(&text, format, args) >= 0) {
      fwrite(text, 1, std::min(gAppendPart, strlen(text)), fp);
      free(text);
    }
    va_end(args);
    errno = ENOSPC;
    dataCallFailed();
    return -1;
  }
  const int n = vfprintf(fp, format, args);
  va_end(args);
  if (fp == gTmpWriteHandle && n > 0) gTmpGotBytes = true;
  return n;
}
static size_t h_fwrite(const void *data, size_t size, size_t count, FILE *fp) {
  if (tmpWriteFails(fp)) return 0;
  const size_t n = fwrite(data, size, count, fp);
  if (fp == gTmpWriteHandle && n > 0) gTmpGotBytes = true;
  return n;
}
static bool logReadFails(FILE *fp) {
  if (fp != gLogHandle || gLogReadsFailAfter < 0) return false;
  if (gLogReadsFailAfter > 0) {
    --gLogReadsFailAfter;
    return false;
  }
  gLogReadError = true;
  errno = EIO;
  dataCallFailed(true);
  if (gLookAfterReadFails) gStatFails = P_LOG;
  return true;
}
// The firmware reads the buffer, and nothing else of the note buffer's: nothing of a .tmp is read
// (the open already says so: see h_fopen()).
static void watchRead(FILE *fp, const char *call) {
  if (gTmpReadHandles.count(fp) != 0) {
    bad(std::string("pending_notes.tmp is read with ") + call);
  }
}
// Once a read of the buffer has failed, the buffer is not read again and no place is sought in it
// until it is opened anew: LittleFS keeps what the failed read left in the file's cache as if it
// were the block's bytes.
static void watchLogRead(FILE *fp, const char *call) {
  if (fp == gLogHandle && gLogReadError) {
    bad(std::string(call) + "() of the buffer after a read of it failed");
  }
}
static char *h_fgets(char *buf, int size, FILE *fp) {
  watchRead(fp, "fgets");
  watchLogRead(fp, "fgets");
  if (!logReadFails(fp)) return fgets(buf, size, fp);
  // The Opta's C library (newlib) hands on the part of the line it had when its read of the next
  // block failed, and only ferror() tells. Here that part is the line without its end, which
  // reads like a whole note.
  if (gLogFailedReadGivesAPart && fgets(buf, size, fp) != nullptr) {
    const size_t n = strlen(buf);
    if (n > 0 && buf[n - 1] == '\n') buf[n - 1] = '\0';
    return buf;
  }
  return nullptr;
}
static size_t h_fread(void *buf, size_t size, size_t n, FILE *fp) {
  watchRead(fp, "fread");
  watchLogRead(fp, "fread");
  if (fp == gLogHandle) ++gLogReadCalls;
  if (fp == gLogHandle && gLogEndsAfterReads >= 0) {
    if (gLogEndsAfterReads == 0) return 0;
    --gLogEndsAfterReads;
  }
  if (fp == gLogHandle && gLogEndsAt >= 0) {
    const long at = ftell(fp);
    const long left = at < gLogEndsAt ? gLogEndsAt - at : 0;
    if ((long)(size * n) > left) n = (size_t)left / size;
    if (n == 0) return 0;
  }
  if (!logReadFails(fp)) return fread(buf, size, n, fp);
  return gLogFailedReadGivesAPart ? fread(buf, size, n / 2, fp) : 0;  // the bytes it had
}
static int h_fgetc(FILE *fp) {
  watchRead(fp, "fgetc");
  watchLogRead(fp, "fgetc");
  return logReadFails(fp) ? EOF : fgetc(fp);
}
// The C library reads the file to make a seek (it fills its buffer from the block the new place
// is in). When that read fails the seek still says 0, and only ferror() tells. A seek that the
// file system itself refuses says so, and leaves the stream without an error.
static int h_fseek(FILE *fp, long offset, int whence) {
  watchLogRead(fp, "fseek");
  if (fp == gLogHandle && gLogSeekToPlaceFails && whence == SEEK_SET && offset != 0) {
    errno = EIO;
    dataCallFailed(true);
    return -1;
  }
  const int rc = fseek(fp, offset, whence);
  if (fp == gLogHandle && rc == 0 &&
      ((gLogSeekToEndLeavesError && whence == SEEK_END) ||
       (gLogSeekToPlaceLeavesError && whence == SEEK_SET && offset != 0))) {
    gLogReadError = true;
    errno = EIO;
    dataCallFailed(true);
  }
  return rc;
}
static int h_ferror(FILE *fp) {
  if (fp == gLogHandle && gLogReadError) return 1;
  if (fp == gTmpWriteHandle && gTmpWriteError) return 1;
  return ferror(fp);
}
static int h_rename(const char *from, const char *to) {
  fileCall(true, std::string("renames ") + from);
  ++gRenames;
  if (outside("rename()", from) || outside("rename()", to)) return -1;
  if (isStrayNoteFile(from) || isStrayNoteFile(to)) bad(std::string("renames ") + from + " to " + to);
  // The one rename there is: the .tmp into the buffer's place.
  if (isNoteFile(from) || isNoteFile(to)) {
    if (!is(from, P_TMP) || !is(to, P_LOG)) bad(std::string("renames ") + from + " to " + to);
  }
  if (gInStart && is(to, P_LOG) && realExists(P_LOG)) {
    bad("a start renames over a buffer that is there");
  }
  if (gTmpWriteHandle != nullptr || !gTmpReadHandles.empty()) {
    bad("pending_notes.tmp renamed while it is open");
  }
  if (gLogHandle != nullptr && is(to, P_LOG)) bad("the buffer renamed over while it is open");
  if (gRenamesFail) {
    errno = EIO;
    fileCallFailed();
    return -1;
  }
  int rc = rename(mapped(from).c_str(), mapped(to).c_str());
  if (rc == 0 && gRenamesMoveThenFail) {
    errno = EIO;
    rc = -1;
  }
  if (rc != 0) fileCallFailed();
  return rc;
}
static int h_remove(const char *path) {
  fileCall(true, std::string("removes ") + path);
  ++gRemoves;
  if (outside("remove()", path)) return -1;
  if (isStrayNoteFile(path)) bad(std::string("removes ") + path);
  if (gInStart && is(path, P_LOG)) bad("a start removes the buffer");
  // At a start a .tmp is removed when it lies beside the buffer, or holds nothing: one that is
  // the only copy of something is not.
  if (gInStart && is(path, P_TMP) && !realExists(P_LOG) && realSize(P_TMP) > 0) {
    bad("a start removes a pending_notes.tmp that is all there is");
  }
  if (gLogHandle != nullptr && is(path, P_LOG)) bad("the buffer removed while it is open");
  if (is(path, P_TMP) && (gTmpWriteHandle != nullptr || !gTmpReadHandles.empty())) {
    bad("pending_notes.tmp removed while it is open");
  }
  if (is(path, P_TMP)) ++gTmpRemoves;
  if (gRemovesFail) {
    errno = EIO;
    fileCallFailed();
    return -1;
  }
  if (gLogRemoveTakesEffectThenFails && is(path, P_LOG)) {
    const std::string before = realContents(path);
    if (remove(mapped(path).c_str()) != 0) bad("the buffer to be removed is not there");
    errno = EIO;
    fileCallFailed();
    if (gLogRemoveOlderView) {
      gOlderViewNext = true;
      gOlderLogThere = true;
      gOlderLog = before;
    }
    return -1;
  }
  if (gTmpRemovesFail > 0 && is(path, P_TMP)) {
    --gTmpRemovesFail;
    errno = EIO;
    fileCallFailed();
    return -1;
  }
  const int rc = remove(mapped(path).c_str());
  if (rc != 0) fileCallFailed();
  return rc;
}
static int h_stat(const char *path, struct stat *st) {
  fileCall(false, "");
  ++gStats;
  if (outside("stat()", path)) return -1;
  if (!gStatFails.empty() && gStatFails == path && gStatFailsAfter > 0) {
    --gStatFailsAfter;  // this one still goes through
  } else if (!gStatFails.empty() && gStatFails == path) {
    if (gStatFailsTimes > 0 && --gStatFailsTimes == 0) {
      gStatFails.clear();  // this was the last one that fails
      gStatFailsTimes = -1;
    }
    errno = EIO;
    fileCallFailed(true);
    return -1;
  }
  int rc = stat(mapped(path).c_str(), st);
  if (gOlderViewNow && is(path, P_LOG)) {  // the buffer as it was one change earlier
    if (!gOlderLogThere) {
      errno = ENOENT;
      return -1;
    }
    if (rc != 0 && errno == ENOENT) {  // taken away by the folder's last change: there, to this look
      memset(st, 0, sizeof(*st));
      st->st_mode = S_IFREG | 0644;
      rc = 0;
    }
    if (rc == 0) st->st_size = (off_t)gOlderLog.size();
  }
  if (rc != 0) fileCallFailed(true);
  return rc;
}

// The Notecard: it takes `accept` notes. After that each note.add gets no answer (as when the I2C
// bus fails), or an answer that names an error; or there is no memory for the request, or for a part
// of it: its file, its sync, its body, or the body's place in it.
struct J {
  std::map<std::string, std::string> s;
  bool sync = false;
  J *body = nullptr;
  std::string text;
  ~J() { delete body; }
};
struct FakeNotecard {
  enum Refusal { NO_ANSWER, ERROR_ANSWER, NO_REQUEST, NO_FILE, NO_SYNC, NO_PARSE, NO_BODY };
  std::vector<std::string> sent;  // "file body", with " sync" after it for a note sent with sync
  int accept = 1000000;
  Refusal refusal = NO_ANSWER;
  std::string refusedFile;  // where named: every note to this file is refused
  bool lacks(Refusal part) const { return accept <= 0 && refusal == part; }
  J *newRequest(const char *) {
    if (lacks(NO_REQUEST)) return nullptr;
    return new J;
  }
  J *requestAndResponse(J *req) {
    // The Notecard may answer a request that lacks a part as if all were well.
    if (req->s["file"].empty() || !req->body) bad("a request goes out without its file or its body");
    J *rsp = nullptr;
    if ((accept > 0 || refusal >= NO_REQUEST) && req->s["file"] != refusedFile) {
      --accept;
      sent.push_back(req->s["file"] + " " + (req->body ? req->body->text : "") +
                     (req->sync ? " sync" : ""));
      rsp = new J;
    } else if (refusal == ERROR_ANSWER) {
      rsp = new J;
      rsp->s["err"] = "note-add failed {io}";
    }
    delete req;
    return rsp;
  }
  void deleteResponse(J *rsp) { delete rsp; }
} notecard;
static const FakeNotecard::Refusal REFUSALS[] = {FakeNotecard::NO_ANSWER, FakeNotecard::ERROR_ANSWER, FakeNotecard::NO_REQUEST,
                                                 FakeNotecard::NO_FILE,   FakeNotecard::NO_SYNC,      FakeNotecard::NO_PARSE,
                                                 FakeNotecard::NO_BODY};
// What the firmware uses of note-c for a request, each with note-c's own type of result: what was
// parsed or added (here the object it went into), or nullptr. JAddItemToObject() gives nothing back,
// and frees an item that it has no memory to add.
static J *JParse(const char *text) {
  JsonDocument doc;
  if (notecard.lacks(FakeNotecard::NO_PARSE) || deserializeJson(doc, text)) return nullptr;
  J *j = new J;
  j->text = text;
  return j;
}
static J *JAddStringToObject(J *j, const char *k, const char *v) {
  if (notecard.lacks(FakeNotecard::NO_FILE)) return nullptr;
  j->s[k] = v;
  return j;
}
static J *JAddBoolToObject(J *j, const char *k, bool v) {
  if (notecard.lacks(FakeNotecard::NO_SYNC)) return nullptr;
  if (strcmp(k, "sync") == 0) j->sync = v;
  return j;
}
static void JDelete(J *j) { delete j; }
static void JAddItemToObject(J *j, const char *, J *item) {
  if (notecard.lacks(FakeNotecard::NO_BODY)) {
    JDelete(item);
    return;
  }
  delete j->body;
  j->body = item;
}
static J *JGetObjectItem(J *j, const char *k) { return strcmp(k, "body") == 0 ? j->body : nullptr; }
static const char *JGetString(J *j, const char *k) {
  auto it = j->s.find(k);
  return it == j->s.end() ? "" : it->second.c_str();
}

// The code under test, with the file calls it makes sent through the wrappers above. The sketch's
// own names that it uses and that are not lifted with it are these few.
static bool gNotecardAvailable = true;
static int gFsToken;
static int *mbedFS = &gFsToken;
#define FILESYSTEM_AVAILABLE
#define TANKALARM_POSIX_FILE_IO_AVAILABLE
// The solar state file, which is on the start's list (recoverOrphanedTmpFiles()). The sketch has
// two definitions of the name, one for each kind of file system, and the lifting takes a name that
// is defined once: this is the Opta's, written out (tests/host/solar_state builds the sketch's
// own, and runs the start's list with it).
#define SOLAR_STATE_FILE "/cfg/solar_state.json"

#define fopen h_fopen
#define fclose h_fclose
#define fprintf h_fprintf
#define fwrite h_fwrite
#define fgets h_fgets
#define fgetc h_fgetc
#define fread h_fread
#define fseek h_fseek
#define ferror h_ferror
#define rename h_rename
#define remove h_remove
#define stat(path, st) h_stat(path, st)
#include "TankAlarm_Platform.h"
#define ARDUINO_ARCH_MBED  // the Opta's branch of each function; after the header, which then
                           // looks for no Mbed watchdog
#define JsonDocument TestJsonDocument  // whose memory can run out
#include <note_buffer_lifted.inc>  // made by ../tools/lift_from_sketch.py, in the build folder
#undef JsonDocument
#undef fopen
#undef fclose
#undef fprintf
#undef fwrite
#undef fgets
#undef fgetc
#undef fread
#undef fseek
#undef ferror
#undef rename
#undef remove
#undef stat

static int failures = 0, checks = 0;
#define CHECK(cond)                                                              \
  do {                                                                           \
    ++checks;                                                                    \
    if (!(cond)) {                                                               \
      ++failures;                                                                \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);  \
    }                                                                            \
  } while (0)

static std::string LOG, TMP;
static bool exists(const std::string &p) {
  struct stat st;
  return stat(p.c_str(), &st) == 0;
}
static const std::string NONE = "(none)";
static std::string contents(const std::string &p) {
  FILE *f = fopen(p.c_str(), "rb");
  if (!f) return NONE;
  std::string t;
  char b[512];
  size_t n;
  while ((n = fread(b, 1, sizeof(b), f)) > 0) t.append(b, n);
  fclose(f);
  return t;
}
static void put(const std::string &p, const std::string &t) {
  FILE *f = fopen(p.c_str(), "wb");
  if (!f) {
    fprintf(stderr, "cannot write %s\n", p.c_str());
    exit(2);
  }
  fwrite(t.data(), 1, t.size(), f);
  fclose(f);
}
// No other file of the folder begins like the note buffer's.
static bool noStrayFiles() {
  bool none = true;
  DIR *d = opendir(gDir.c_str());
  if (!d) return false;
  while (struct dirent *e = readdir(d)) {
    const std::string name = e->d_name;
    if (name.compare(0, 13, "pending_notes") == 0 && name != "pending_notes.log" &&
        name != "pending_notes.tmp") {
      fprintf(stderr, "  stray file: %s\n", name.c_str());
      none = false;
    }
  }
  closedir(d);
  return none;
}
// Time goes on by so many milliseconds.
static void later(unsigned long ms) { hostMillis += ms; }
static void clean(const char *name) {
  remove(LOG.c_str());
  remove(TMP.c_str());
  remove((gDir + "/fw_marker.json").c_str());
  remove((gDir + "/fw_marker.json.tmp").c_str());
  remove((gDir + "/client_config.json").c_str());
  remove((gDir + "/client_config.json.tmp").c_str());
  remove((gDir + "/solar_state.json").c_str());
  remove((gDir + "/solar_state.json.tmp").c_str());
  remove((gDir + "/older_view_of_the_buffer").c_str());
  gRenamesFail = false;
  gRenamesMoveThenFail = false;
  gTmpCloseFails = false;
  gLookAfterCloseFails = false;
  gTmpWritesFail = false;
  gTmpWritesFailTimes = -1;
  gTmpWritesGoThroughFirst = 0;
  gTmpWriteErrno = ENOSPC;
  gLookAfterWriteFails = false;
  gLookAfterReadFails = false;
  gAppendsFail = false;
  gAppendWritesFail = false;
  gAppendPart = 0;
  gAppendCloseFails = false;
  gLookAfterAppendCloseFails = false;
  gOlderViewIsWithoutTheBuffer = false;
  gOlderViewNext = false;
  gOlderViewNow = false;
  gOlderLogThere = false;
  gOlderLog.clear();
  gOlderOpens = 0;
  gStatsAtRewriteClose = -1;
  gTmpGotBytes = false;
  gRemovesFail = false;
  gLogRemoveTakesEffectThenFails = false;
  gLogRemoveOlderView = false;
  gTmpRemovesFail = 0;
  gFopenFails.clear();
  gStatFails.clear();
  gStatFailsTimes = -1;
  gStatFailsAfter = 0;
  gLastFileCallFailed = false;
  gLastFailedCallWasALook = false;
  gLastFailedCallWasABufferRead = false;
  gLogReadsFailAfter = -1;
  gLogFailedReadGivesAPart = false;
  gLogSeekToEndLeavesError = false;
  gLogEndsAfterReads = -1;
  gLogEndsAt = -1;
  gLogReadCalls = 0;
  gLogSeekToPlaceLeavesError = false;
  gLogSeekToPlaceFails = false;
  notecard.sent.clear();
  notecard.accept = 1000000;
  notecard.refusal = FakeNotecard::NO_ANSWER;
  notecard.refusedFile.clear();
  gNotecardAvailable = true;
  gCase = name;
  gRenames = 0;
  gRemoves = 0;
  gTmpRemoves = 0;
  gRewriteOpens = 0;
  gLogReads = 0;
  gStats = 0;
  Serial.printed.clear();
  // No wait or retry is left over from the case before (a client that has run for a while with no
  // note waiting, so that a note brings a pass forward), and each case has a time of its own.
  gNoteFlushFailedMillis = 0;
  gNoteFlushHoldMs = 0;
  gNoteFlushRetryFromMillis = 0;
  gNoteFlushRetryMs = 0;
  gNoteFlushRetryMovedByNote = false;
  gNoteFlushRetrySoonPaused = false;
  gNoteBufferEndsWhole = true;  // ... and the last it had went in whole
  later(1000);
}
static std::string line(int i) { return "alarm.qo\t1\t{\"n\":" + std::to_string(i) + "}\n"; }
// A buffered note of `size` bytes, its line end among them, with `i` in it.
static std::string noteOfSize(int i, size_t size) {
  const std::string head = "alarm.qo\t1\t{\"n\":" + std::to_string(i) + ",\"p\":\"";
  const std::string tail = "\"}\n";
  return head + std::string(size - head.size() - tail.size(), 'x') + tail;
}
// A buffered note that its sender asked the buffer to keep before others (publishNote()'s `keep`,
// as an alarm of the solar charger asks): the mark follows the sync flag.
static std::string keptLine(int i) { return "alarm.qo\t1k\t{\"n\":" + std::to_string(i) + "}\n"; }
// ... one of `size` bytes, its line end among them, with `i` in it.
static std::string keptOfSize(int i, size_t size) {
  const std::string head = "alarm.qo\t1k\t{\"n\":" + std::to_string(i) + ",\"p\":\"";
  const std::string tail = "\"}\n";
  return head + std::string(size - head.size() - tail.size(), 'x') + tail;
}
static std::string sent(int i) { return "alarm.qo {\"n\":" + std::to_string(i) + "} sync"; }
static std::string payload(int i) { return "{\"n\":" + std::to_string(i) + "}"; }
// A call of the firmware's has ended: it has closed what it opened.
static void noneOpen(const char *call) {
  if (gOpen.empty()) return;
  bad(std::string("a file is left open by ") + call);
  for (FILE *fp : gOpen) fclose(fp);
  gOpen.clear();
  gLogHandle = nullptr;
  gTmpWriteHandle = nullptr;
  gTmpReadHandles.clear();
}
static bool endsWith(const std::string &text, const std::string &end) {
  return text.size() >= end.size() && text.compare(text.size() - end.size(), std::string::npos, end) == 0;
}
// Its caller is told that the note is in the buffer only where it is, as the newest one; and that it
// is lost where it is not, or where its write or the close after it failed.
static bool note(int i) {
  const bool buffered = bufferNoteForRetry("alarm.qo", payload(i).c_str(), true, false);
  noneOpen("a note");
  const bool there = endsWith(contents(LOG), line(i));
  CHECK(buffered ? there : !there || gAppendWritesFail || gAppendCloseFails);
  return buffered;
}
// A note that asks the buffer to keep it, and how the buffer holds it.
static bool keptNote(int i) {
  const bool buffered = bufferNoteForRetry("alarm.qo", payload(i).c_str(), true, true);
  noneOpen("a note");
  CHECK(buffered == endsWith(contents(LOG), keptLine(i)));
  return buffered;
}
// A note the Notecard refuses for ever, and how the buffer holds it.
static void refusedNote(int i) {
  notecard.refusedFile = "refused.qo";
  bufferNoteForRetry("refused.qo", payload(i).c_str(), true, false);
  noneOpen("a note");
}
static std::string refusedLine(int i) { return "refused.qo\t1\t{\"n\":" + std::to_string(i) + "}\n"; }
static void flush() {
  flushBufferedNotes();
  noneOpen("a flush");
}
// What loop() makes of the flush at every pass (flushBufferedNotesAfterWait()).
static void loopPass() {
  flushBufferedNotesAfterWait();
  noneOpen("loop()'s flush");
}
static void prune() {
  pruneNoteBufferIfNeeded();
  noneOpen("a prune");
}
// A note is added to the buffer by an append whose close says no after the note reached the flash
// (see gAppendCloseFails), with lookFailsOnce the stat() of the buffer after it as well, once. The
// append is made here with the wrappers themselves: what a case then asks of the prune or of the
// flush does not rest on what bufferNoteForRetry() does after such a close.
static void appendWhoseCloseFails(int i, bool lookFailsOnce = false) {
  gAppendCloseFails = true;
  gLookAfterAppendCloseFails = lookFailsOnce;
  if (lookFailsOnce) gStatFailsTimes = 1;
  FILE *fp = h_fopen(P_LOG, "a");
  if (fp) {
    h_fprintf(fp, "%s", line(i).c_str());
    h_fclose(fp);
  } else {
    bad("the buffer cannot be opened to be added to");
  }
  gAppendCloseFails = false;
  gLookAfterAppendCloseFails = false;
}
// What a start is for the note buffer: the client's memory is new, so no wait is left, and
// recoverOrphanedTmpFiles() runs.
static void start() {
  gNoteFlushFailedMillis = 0;
  gNoteFlushHoldMs = 0;
  // The retry a start makes for notes buffered before it (the sketch's own first values, which
  // main() asks for before any case runs): due NOTE_FLUSH_RETRY_START_MS after the start, which is
  // when millis() is 0 on the client.
  gNoteFlushRetryFromMillis = hostMillis;
  gNoteFlushRetryMs = NOTE_FLUSH_RETRY_START_MS;
  gNoteFlushRetryMovedByNote = false;
  gNoteFlushRetrySoonPaused = true;  // notes bring no pass forward until a pass sends one, or no note waits
  gNoteBufferEndsWhole = false;  // how the buffer ends is not known: a start does not read it
  gInStart = true;
  recoverOrphanedTmpFiles();
  gInStart = false;
  noneOpen("a start");
}
static int sentTimes(int i) {
  int n = 0;
  for (const std::string &s : notecard.sent) n += (s == sent(i));
  return n;
}
static bool sentOnce(int i) { return sentTimes(i) == 1; }
// The notes that went out, in the order they went: "1 2 3".
static std::string order() {
  std::string t;
  for (const std::string &s : notecard.sent) {
    const size_t a = s.find("{\"n\":");
    const size_t b = s.find_first_of(",}", a);
    if (!t.empty()) t += ' ';
    t += (a == std::string::npos) ? "?" : s.substr(a + 5, b - a - 5);
  }
  return t;
}
static bool printed(const std::string &what) {
  return Serial.printed.find(what) != std::string::npos;
}
// The files as they are.
static bool files(const std::string &log, const std::string &tmp) {
  const bool ok = contents(LOG) == log && contents(TMP) == tmp;
  if (!ok) {
    fprintf(stderr, "  files are: log=[%s] tmp=[%s]\n", contents(LOG).c_str(), contents(TMP).c_str());
  }
  return ok;
}
// The wait after one more pass of the flush that left the notes it sent in the buffer, and what
// the client prints of it.
static unsigned long nextWait(unsigned long wait) {
  if (wait == 0) return NOTE_FLUSH_RETRY_MS;
  return (wait <= NOTE_FLUSH_RETRY_MAX_MS / 2) ? wait * 2 : NOTE_FLUSH_RETRY_MAX_MS;
}
static std::string nextFlushIn(unsigned long wait) {
  return "next flush in " + std::to_string(wait / 60000UL) + " min";
}
// The passes that end in a wait, one after the other, until the wait is at its longest.
static int passesUntilLongestWait() {
  int passes = 0;
  for (unsigned long wait = 0; wait < NOTE_FLUSH_RETRY_MAX_MS; wait = nextWait(wait)) ++passes;
  return passes;
}
// Three notes are queued, and the renames fail (every rewrite whole, no note taken) until the wait
// is at its longest: the pass that comes next is one at the longest wait. Renames work again.
static void threeNotesAtTheLongestWait() {
  for (int i = 1; i <= 3; ++i) note(i);
  gRenamesFail = true;
  unsigned long wait = 0;
  for (int pass = 1; pass <= passesUntilLongestWait(); ++pass) {
    notecard.accept = 0;
    flush();
    wait = nextWait(wait);
    later(wait);
  }
  CHECK(wait == NOTE_FLUSH_RETRY_MAX_MS && notecard.sent.empty() && !printed("given up") &&
        !printed("buffer kept"));
  // `wait` is this test's own arithmetic: the firmware's wait is asked as well.
  CHECK(gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MAX_MS);
  CHECK(contents(LOG) == line(1) + line(2) + line(3));
  gRenamesFail = false;
}

// A note's write failed, and left the first part of its line in the buffer: the next note begins on
// a line of its own, so that it is not lost with that one.
static void notesAfterAPartOfALine() {
  // However long the part is. It is no note, and a flush passes over it, or sends it where it lacks
  // its line end alone (its caller was told that it is lost: twice rather than never).
  for (size_t part = 0; part <= line(2).size(); ++part) {
    clean("1 a note's write fails partway");
    CHECK(note(1));
    gAppendWritesFail = true;
    gAppendPart = part;
    CHECK(!note(2) && files(line(1) + line(2).substr(0, part), NONE));
    gAppendWritesFail = false;
    CHECK(note(3) && note(4));
    CHECK(files(line(1) + line(2).substr(0, part) + "\n" + line(3) + line(4), NONE));
    flush();
    CHECK(order() == (part + 1 >= line(2).size() ? "1 2 3 4" : "1 3 4") && files(NONE, NONE));
  }
  // Two of them in a row.
  clean("1 two notes' writes fail partway");
  CHECK(note(1));
  gAppendWritesFail = true;
  gAppendPart = 12;
  CHECK(!note(2) && !note(3));
  gAppendWritesFail = false;
  CHECK(note(4));
  CHECK(files(line(1) + line(2).substr(0, 12) + "\n" + line(3).substr(0, 11) + "\n" + line(4), NONE));
  flush();
  CHECK(order() == "1 4" && files(NONE, NONE));
  // The client started in between: a start does not read how the buffer ends. (Where it ended with a
  // whole note, that is one empty line, which a flush passes over.)
  for (bool fails : {true, false}) {
    clean(fails ? "1 a note's write fails partway, then a start" : "1 the first notes after a start");
    CHECK(note(1));
    gAppendWritesFail = fails;
    gAppendPart = 12;
    if (fails) CHECK(!note(2));
    gAppendWritesFail = false;
    start();
    CHECK(note(3) && note(4));
    CHECK(files(line(1) + (fails ? line(2).substr(0, 12) : "") + "\n" + line(3) + line(4), NONE));
    flush();
    CHECK(order() == "1 3 4" && files(NONE, NONE));
  }
}

// Which texts are known to be broken (noteTextBroken()): one that a failed write cut short is, wherever
// the cut is. A whole one never is, however little memory there is to look at it.
static void whichTextsAreBroken() {
  clean("2 which texts are broken");
  const std::string alarm =
      "{\"c\":\"dev:860000000000001\",\"s\":\"Site \\\"A\\\" \\u00e9\",\"t\":1798000342,\"flt\":[0,-64,null],\"bv\":11.68,\"se\":true,\"e\":{}}";
  const std::string report = "{\"p\":0,\"x\":\"" + std::string(3000, 'x') + "\",\"n\":1}";
  for (const std::string &whole : {std::string("{}"), payload(1), alarm, report}) {
    for (size_t part = 0; part < whole.size(); ++part) {
      CHECK(noteTextBroken(whole.substr(0, part).c_str()));
    }
    long memory = 0;
    do {
      heapLeft(memory);
      CHECK(!noteTextBroken(whole.c_str()));
    } while (gAlloc.failed != 0 && ++memory < 100);
    CHECK(gAlloc.failed == 0);
    heapLeft(-1);
  }
  for (const char *text : {"not json", "{\"n\":1]", "{\"n\" 1}", "{\"n\":1alarm.qo", "}", " "}) {
    CHECK(noteTextBroken(text));
  }
  // Deeper than it looks: not known to be broken.
  CHECK(!noteTextBroken("{\"a\":[[[[[[[[[[[[1]]]]]]]]]]]]}"));
}

// Where there is not the memory for a note's request, or for a part of it, the note stays: none goes
// out without one of its parts (13), and it goes out once there is memory again.
static void notesWithoutMemoryForTheirRequest() {
  for (int lack = FakeNotecard::NO_REQUEST; lack <= FakeNotecard::NO_BODY; ++lack) {
    clean("2 a note for whose request there is no memory");
    for (int i = 1; i <= 3; ++i) note(i);
    notecard.accept = 1;
    notecard.refusal = (FakeNotecard::Refusal)lack;
    flush();
    CHECK(order() == "1" && files(line(2) + line(3), NONE));
    notecard.accept = 2;
    flush();
    CHECK(order() == "1 2 3" && files(NONE, NONE));
  }
  // ... (one that was queued without "sync" needs no memory for it).
  clean("2 a note without sync, and no memory for one");
  CHECK(bufferNoteForRetry("daily.qo", "{\"d\":1}", false, false));
  notecard.accept = 0;
  notecard.refusal = FakeNotecard::NO_SYNC;
  flush();
  CHECK(notecard.sent.size() == 1 && notecard.sent[0] == "daily.qo {\"d\":1}" && files(NONE, NONE));
}

// A line that is no note is dropped while no note can go out, too, and the notes beside it stay.
static void linesThatAreNoNotesWhileNoneGoesOut() {
  for (FakeNotecard::Refusal refusal : REFUSALS) {
    for (const char *body : {"not json", "{\"n\":7,\"p\":\"abc", ""}) {
      clean("2 a line that is no note, while the notes are refused");
      put(LOG, line(1) + "alarm.qo\t1\t" + body + "\n" + line(2));
      notecard.accept = 0;
      notecard.refusal = refusal;
      flush();
      CHECK(notecard.sent.empty() && files(line(1) + line(2), NONE));
    }
  }
  // ... but not without the memory to see that it is none: it stays then, until a flush that has it.
  clean("2 a line that is no note, and no memory to see it");
  put(LOG, line(1) + "alarm.qo\t1\t{\"n\":7,\n" + line(2));
  notecard.accept = 0;
  notecard.refusal = FakeNotecard::NO_PARSE;
  heapLeft(0);
  flush();
  CHECK(gAlloc.failed == 3 && notecard.sent.empty());
  CHECK(files(line(1) + "alarm.qo\t1\t{\"n\":7,\n" + line(2), NONE));
  heapLeft(-1);
  notecard.accept = 1000000;
  flush();
  CHECK(order() == "1 2" && files(NONE, NONE));
}

// ---------------------------------------------------------------------------------------------
// 11b. Notes that the buffer is asked to keep before others (NOTE_BUFFER_KEEP_MARK)
// ---------------------------------------------------------------------------------------------

// The lines of a buffer, each with its end; a last one that has none is the last of them.
static std::vector<std::string> linesOf(const std::string &buffer) {
  std::vector<std::string> lines;
  for (size_t at = 0; at < buffer.size();) {
    const size_t end = buffer.find('\n', at);
    const size_t next = end == std::string::npos ? buffer.size() : end + 1;
    lines.push_back(buffer.substr(at, next - at));
    at = next;
  }
  return lines;
}
// Whether a line of the buffer is one that a prune keeps before others: the mark right after the
// sync flag, which follows the line's first tab, and nothing more in that field; a whole line; and
// no longer than all the room there is for such notes.
static bool lineIsKept(const std::string &l) {
  const size_t tab = l.find('\t');
  return tab != std::string::npos && l.size() > tab + 4 && l[tab + 2] == NOTE_BUFFER_KEEP_MARK &&
         l[tab + 3] == '\t' && l.back() == '\n' && l.size() <= (size_t)NOTE_BUFFER_KEPT_BYTES;
}
// What a prune leaves of a buffer, worked out another way than the client does it (which reads the
// buffer once, a byte at a time, and lets the oldest kept note go as soon as a newer one takes its
// room): the lines as a list, and for each number of lines that go, from none, what stays with it.
static std::string prunedAsWorkedOut(const std::string &buffer) {
  if (buffer.size() <= NOTE_BUFFER_MAX_BYTES) return buffer;
  const size_t room = NOTE_BUFFER_MAX_BYTES - NOTE_BUFFER_MIN_HEADROOM;
  const std::vector<std::string> lines = linesOf(buffer);
  for (size_t gone = 0;; ++gone) {
    // Of the lines that go, the newest kept ones stay after all, as many as there is room for.
    std::vector<std::string> kept;
    size_t keptBytes = 0;
    for (size_t i = gone; i-- > 0;) {
      if (!lineIsKept(lines[i])) continue;
      if (kept.size() == NOTE_BUFFER_KEPT_NOTES) break;
      if (keptBytes + lines[i].size() > NOTE_BUFFER_KEPT_BYTES) break;
      kept.insert(kept.begin(), lines[i]);
      keptBytes += lines[i].size();
    }
    size_t rest = 0;
    for (size_t i = gone; i < lines.size(); ++i) rest += lines[i].size();
    if (rest + keptBytes <= room || gone == lines.size()) {
      std::string left;
      for (const std::string &k : kept) left += k;
      for (size_t i = gone; i < lines.size(); ++i) left += lines[i];
      return left;
    }
  }
}
// Numbers for the buffers of any kind: the same at every run.
static uint32_t gDice = 2463534242u;
static uint32_t dice(uint32_t sides) {
  gDice ^= gDice << 13;
  gDice ^= gDice >> 17;
  gDice ^= gDice << 5;
  return gDice % sides;
}
// A line for a buffer of any kind: a note, of which so many in a hundred ask to be kept, or now and
// then a line that is no note, whose mark is not in its place, or that is too long to be kept.
static std::string anyLine(int i, uint32_t keptOf100, bool large) {
  static const char *const odd[] = {"\n", "no tab in it\n", "alarm.qo\tk\t{}\n", "alarm.qo\t1kk\t{}\n",
                                    "alarm.qo\t1k\n", "alarm.qo\t1\tk\t{}\n", "alarm.qo\t1K\t{}\n",
                                    "\t1k\t{}\n", "a\t\tk\t{}\n", "k\t1\t{}\n", "alarm.qo\t1k\t\n",
                                    "alarm.qo\t1\n", "\t\n", "\t\t\n", "\t\tk\n", "\t\tk\t\n", "k\n",
                                    "daily.qo\t0\tx\t1k\t{}\n", "1k\t{}\n", "alarm.qo\t1\t1k\t{}\n"};
  const uint32_t kind = dice(100);
  if (kind < 3) return odd[dice(sizeof(odd) / sizeof(odd[0]))];
  if (kind == 3) return keptOfSize(i, NOTE_BUFFER_KEPT_BYTES - 2 + dice(5));  // about all the room
  const size_t size = 40 + dice(large ? 2200 : 360);
  return dice(100) < keptOf100 ? keptOfSize(i, size) : noteOfSize(i, size);
}

static void testKeptNotes() {
  const size_t ROOM = NOTE_BUFFER_MAX_BYTES - NOTE_BUFFER_MIN_HEADROOM;  // what a prune leaves, at most
  CHECK(NOTE_BUFFER_MAX_BYTES == 16 * 1024 && ROOM == 14 * 1024);  // as these cases take them,
  CHECK(NOTE_BUFFER_KEPT_BYTES == 4096 && NOTE_BUFFER_KEPT_NOTES == 16 && NOTE_BUFFER_KEEP_MARK == 'k');
  // ... and every note that a flush can read back (NOTE_REPLAY_LINE_MAX) has room among the kept.
  CHECK(NOTE_BUFFER_KEPT_BYTES >= NOTE_REPLAY_LINE_MAX && NOTE_BUFFER_KEPT_BYTES * 2 <= (int)ROOM);
  CHECK(keptLine(100).size() == 22 && line(100).size() == 21);
  std::string notes;  // 17 notes of 1024 bytes
  std::vector<std::string> n;
  for (int i = 0; i < 17; ++i) {
    n.push_back(noteOfSize(i, 1024));
    notes += n.back();
  }
  auto from = [&](int first) { return notes.substr(first * 1024); };

  // The note is written with the mark after its sync flag, and nothing else of the line changes:
  // with `sync` and without, and on a new line after a note that went in broken.
  clean("11b a kept note's line");
  CHECK(bufferNoteForRetry("alarm.qo", "{\"a\":1}", true, true));
  CHECK(bufferNoteForRetry("daily.qo", "{\"d\":2}", false, true));
  CHECK(bufferNoteForRetry("alarm.qo", "{\"a\":3}", true, false));
  const std::string three = "alarm.qo\t1k\t{\"a\":1}\ndaily.qo\t0k\t{\"d\":2}\nalarm.qo\t1\t{\"a\":3}\n";
  CHECK(files(three, NONE));
  gNoteBufferEndsWhole = false;
  CHECK(keptNote(4));
  CHECK(files(three + "\n" + keptLine(4), NONE));
  // A flush sends it as any other note, to its file, with its sync, and without the mark,
  flush();
  CHECK(notecard.sent.size() == 4 && notecard.sent[0] == "alarm.qo {\"a\":1} sync" &&
        notecard.sent[1] == "daily.qo {\"d\":2}" && notecard.sent[2] == "alarm.qo {\"a\":3} sync" &&
        notecard.sent[3] == sent(4));
  CHECK(files(NONE, NONE));
  // ... and one that the Notecard does not take stays in the buffer with its mark,
  clean("11b a kept note that the Notecard does not take");
  CHECK(keptNote(1) && note(2) && keptNote(3));
  notecard.accept = 0;
  flush();
  CHECK(notecard.sent.empty() && contents(LOG) == keptLine(1) + line(2) + keptLine(3));
  later(NOTE_FLUSH_RETRY_MAX_MS);
  notecard.accept = 1;
  flush();
  CHECK(order() == "1" && contents(LOG) == line(2) + keptLine(3));
  // ... also where a pass stops at its limit of 20 notes and copies the rest as it is.
  clean("11b kept notes past a pass's limit");
  for (int i = 1; i <= 23; ++i) CHECK(keptNote(i));
  flush();
  CHECK(notecard.sent.size() == 20 && contents(LOG) == keptLine(21) + keptLine(22) + keptLine(23));
  later(NOTE_FLUSH_RETRY_MAX_MS);
  flush();
  CHECK(notecard.sent.size() == 23 && notecard.sent[22] == sent(23) && files(NONE, NONE));

  // A kept note stays where newer notes fill the buffer. Without the mark it goes with the three
  // oldest: 21 + 17 * 1024 bytes less 14 KiB is 21 + 3 * 1024, the first byte of the fourth note.
  clean("11b a note that is not kept goes with the oldest");
  put(LOG, line(100) + notes);
  prune();
  CHECK(files(from(3), NONE) && printed("Note buffer pruned"));
  // With it, it stays, before the others, and the newest notes give up its room: one more of them
  // goes, as 22 + 14 * 1024 bytes are more than a prune leaves.
  clean("11b a kept note stays");
  put(LOG, keptLine(100) + notes);
  gStats = 0;
  prune();
  CHECK(files(keptLine(100) + from(4), NONE) && printed("Note buffer pruned") && gRenames == 1);
  CHECK(gStats == 1 && gLogReads == 1 && gRewriteOpens == 1);  // one look, one open of each file
  // ... and no more than its room: where the newest notes and the kept one are just what a prune
  // leaves, they all stay (the fourth note 22 bytes shorter), and with one byte more the fourth goes.
  clean("11b a kept note and the newest notes are just what a prune leaves");
  put(LOG, keptLine(100) + notes.substr(0, 3 * 1024) + noteOfSize(3, 1002) + from(4));
  prune();
  CHECK(files(keptLine(100) + noteOfSize(3, 1002) + from(4), NONE) && contents(LOG).size() == ROOM);
  clean("11b a kept note and the newest notes are a byte more than a prune leaves");
  put(LOG, keptLine(100) + notes.substr(0, 3 * 1024) + noteOfSize(3, 1003) + from(4));
  prune();
  CHECK(files(keptLine(100) + from(4), NONE));
  // A kept note among the newest stays where it is, once,
  clean("11b a kept note among the newest");
  put(LOG, notes.substr(0, 8 * 1024) + keptLine(100) + from(8));
  gLogSeekToPlaceFails = true;  // (no note is carried forward, so no place is sought: see below)
  prune();
  CHECK(files(notes.substr(4 * 1024, 4 * 1024) + keptLine(100) + from(8), NONE));
  // ... also as the first of them: the note before it is the last that goes.
  clean("11b a kept note that is the first of the newest");
  put(LOG, notes.substr(0, 4 * 1024) + keptLine(100) + from(4));
  gLogSeekToPlaceFails = true;
  prune();
  CHECK(files(keptLine(100) + from(4), NONE));
  // A buffer with no kept note is pruned without a seek as well, so that nothing a seek can do
  // comes between such a buffer and its prune.
  clean("11b no kept note, no seek");
  put(LOG, line(100) + notes);
  gLogSeekToPlaceFails = true;
  gLogSeekToPlaceLeavesError = true;
  prune();
  CHECK(files(from(3), NONE) && printed("Note buffer pruned"));

  // Several of them stay in their order, and the notes between them go.
  clean("11b kept notes between others");
  put(LOG, keptLine(101) + n[0] + n[1] + keptLine(102) + n[2] + keptLine(103) + from(3));
  prune();
  CHECK(files(keptLine(101) + keptLine(102) + keptLine(103) + from(4), NONE));
  // ... each time a prune comes: a second and a third one find them at the buffer's start.
  for (int more = 0; more < 2; ++more) {
    const std::string before = contents(LOG);
    std::string added;
    for (int i = 0; i < 3; ++i) added += noteOfSize(50 + 3 * more + i, 1024);
    put(LOG, before + added);
    prune();
    CHECK(files(before.substr(0, 3 * 22) + (before + added).substr(3 * 22 + 3 * 1024), NONE));
  }

  // Their room is NOTE_BUFFER_KEPT_BYTES: of six kept notes of 1000 bytes the newest four stay,
  // and ten of the sixteen others (4000 + 10 * 1024 bytes).
  clean("11b more kept notes than their room");
  std::string six;
  for (int i = 0; i < 6; ++i) six += keptOfSize(100 + i, 1000);
  put(LOG, six + notes.substr(0, 16 * 1024));
  prune();
  CHECK(files(six.substr(2 * 1000) + notes.substr(6 * 1024, 10 * 1024), NONE));
  // Four of 1024 bytes are just their room, and all stay, with ten others: just what a prune leaves.
  clean("11b kept notes of just their room");
  std::string four;
  for (int i = 0; i < 4; ++i) four += keptOfSize(100 + i, 1024);
  put(LOG, four + notes.substr(0, 16 * 1024));
  prune();
  CHECK(files(four + notes.substr(6 * 1024, 10 * 1024), NONE) && contents(LOG).size() == ROOM);
  // ... and with a byte more in the oldest of them, that one goes: eleven others have room then.
  clean("11b kept notes of a byte more than their room");
  put(LOG, keptOfSize(100, 1025) + four.substr(1024) + notes.substr(0, 16 * 1024));
  prune();
  CHECK(files(four.substr(1024) + notes.substr(5 * 1024, 11 * 1024), NONE));
  // ... or NOTE_BUFFER_KEPT_NOTES of them: sixteen short ones all stay,
  clean("11b sixteen kept notes");
  std::string twenty;
  for (int i = 0; i < 20; ++i) twenty += keptLine(100 + i);
  put(LOG, twenty.substr(4 * 22) + notes);
  prune();
  CHECK(files(twenty.substr(4 * 22) + from(4), NONE));
  // ... and of twenty the newest sixteen.
  clean("11b twenty kept notes");
  put(LOG, twenty + notes);
  prune();
  CHECK(files(twenty.substr(4 * 22) + from(4), NONE));
  // The oldest kept note goes for a newer one, and with that the newest notes fit: the last kept
  // note is the last byte before them. (Two notes, seventeen kept ones, and 13972 bytes of others:
  // with sixteen kept notes of 22 bytes that is 14324 bytes, and with seventeen it is 14346.)
  clean("11b the last kept note right before the newest");
  put(LOG, n[0] + n[1] + twenty.substr(0, 17 * 22) + noteOfSize(3, 660) + from(4));
  prune();
  CHECK(files(twenty.substr(22, 16 * 22) + noteOfSize(3, 660) + from(4), NONE));

  // The mark counts in its place alone: right after the sync flag, which follows the line's first
  // tab, with the field's end after it. Of these lines, the four at the end are kept. (The first
  // has the letter as the buffer's second byte, before any tab.)
  clean("11b where the mark counts");
  std::string noMark, marked;
  for (const char *one :
       {"1k\t\n", "alarm.qo\tk\t{\"n\":1}\n", "alarm.qo\t1kk\t{\"n\":2}\n", "alarm.qo\t1k\n", "alarm.qo\t1\tk\t{\"n\":3}\n",
        "alarm.qo\t1x\t{\"n\":4}\n", "alarm.qo\t1K\t{\"n\":5}\n", "k\t1\t{\"n\":6}\n", "alarm.qok\t1\t{\"n\":7}\n",
        "daily.qo\t0\tx\t1k\t{}\n", "1k\t{\"n\":8}\n", "k\n", "kkkk\n", "\n", "alarm.qo\t1\t1k\t{}\n", "\tk\t{}\n",
        "alarm.qo\t11k\t{}\n", "alarm.qo\t1\n", "alarm.qo\n"}) {
    noMark += one;
  }
  for (const char *one :
       {"alarm.qo\t1k\t{\"n\":9}\n", "daily.qo\t0k\t{\"n\":10}\n", "\t1k\t{}\n", "a\t\tk\t{}\n"}) {
    marked += one;
  }
  put(LOG, noMark + marked + notes);
  prune();
  CHECK(files(marked + from(4), NONE));
  // ... in whatever order they come.
  clean("11b where the mark counts, the kept lines first");
  put(LOG, marked + noMark + notes);
  prune();
  CHECK(files(marked + from(4), NONE));
  // A kept note that went in broken (its write was cut short, and the next note began on a new
  // line) is kept like a whole one, and the flush drops it as it drops any broken note.
  clean("11b a kept note that went in broken");
  put(LOG, std::string("alarm.qo\t1k\t{\"n\":7,\"p\":\"xx\n") + keptLine(8) + notes);
  prune();
  CHECK(files(std::string("alarm.qo\t1k\t{\"n\":7,\"p\":\"xx\n") + keptLine(8) + from(4), NONE));
  notecard.accept = 1;
  flush();
  CHECK(order() == "8");
  // A line that is longer than all their room is none of them, and pushes none out: the kept notes
  // before it and after it stay. (No note is that long: a flush reads back NOTE_REPLAY_LINE_MAX.)
  clean("11b a marked line longer than the room");
  put(LOG, keptLine(101) + keptOfSize(102, NOTE_BUFFER_KEPT_BYTES + 1) + keptLine(103) + notes);
  prune();
  CHECK(files(keptLine(101) + keptLine(103) + from(4), NONE));
  // ... one of just their room is one, and takes all of it.
  clean("11b a kept note of all the room");
  put(LOG, keptLine(101) + keptOfSize(102, NOTE_BUFFER_KEPT_BYTES) + notes);
  prune();
  CHECK(files(keptOfSize(102, NOTE_BUFFER_KEPT_BYTES) + from(7), NONE) && contents(LOG).size() == ROOM);
  // A last line with no end is no kept note either: where it is all that could stay, and is longer
  // than that, the kept notes before it are what is left.
  clean("11b a last line without its end");
  put(LOG, keptLine(101) + n[0] + "alarm.qo\t1k\t{\"n\":5,\"p\":\"" + std::string(16000, 'x'));
  prune();
  CHECK(files(keptLine(101), NONE) && printed("Note buffer pruned"));
  // The read that finds the buffer's end there fails: the buffer stays as it is, and no place is
  // sought in it after that read (the watch on the file calls holds every case to that).
  clean("11b a last line without its end, and the read at the buffer's end fails");
  put(LOG, keptLine(101) + n[0] + "alarm.qo\t1k\t{\"n\":5,\"p\":\"" + std::string(16000, 'x'));
  gLogReadsFailAfter = 22 + 1024 + 24 + 16000;
  prune();
  CHECK(contents(LOG).size() == 22 + 1024 + 24 + 16000 && !exists(TMP) && gRewriteOpens == 0 &&
        printed("Failed to copy note buffer"));
  CHECK(gLogReadsFailAfter == 0 && gLogReadCalls == 22 + 1024 + 24 + 16000 + 1);  // it was that read
  // ... or the buffer ends, with no error, where the kept note is read again to be copied: in the
  // note, or after it in what goes. The kept notes are all that stays here, and the rewrite is
  // no more whole for that: the buffer stays as it is.
  for (int through : {10, 22 + 500}) {
    clean("11b a last line without its end, and the buffer ends before it in the copy");
    put(LOG, keptLine(101) + n[0] + "alarm.qo\t1k\t{\"n\":5,\"p\":\"" + std::string(16000, 'x'));
    gLogEndsAfterReads = 22 + 1024 + 24 + 16000 + 1 + through;
    prune();
    CHECK(contents(LOG).size() == 22 + 1024 + 24 + 16000 && !exists(TMP) && gRenames == 0 &&
          gRemoves == 1 && printed("Failed to copy note buffer"));
    gLogEndsAfterReads = -1;
  }
  // ... and one that has room stays as the last of the newest, as it did before.
  clean("11b a last line without its end that has room");
  put(LOG, keptLine(101) + notes + "alarm.qo\t1k\t{\"n\":5");
  prune();
  CHECK(files(keptLine(101) + from(4) + "alarm.qo\t1k\t{\"n\":5", NONE));

  // The charger's alarms of a first day, and readings for days after it while the Notecard is
  // away: the alarms are there after every prune, first and in their order, and go out first once
  // the Notecard is back.
  clean("11b alarms, and readings for days");
  std::string alarms;
  for (int i = 1; i <= 5; ++i) {
    CHECK(keptNote(i));
    alarms += keptLine(i);
  }
  int prunes = 0;
  std::string reading;
  for (int i = 6; i <= 2000; ++i) {
    reading = "{\"n\":" + std::to_string(i) + ",\"p\":\"" + std::string(100 + i % 50, 'x') + "\"}";
    Serial.printed.clear();
    CHECK(bufferNoteForRetry("telemetry.qo", reading.c_str(), false, false));
    noneOpen("a note");
    prunes += printed("Note buffer pruned");
    const std::string now = contents(LOG);
    CHECK(now.compare(0, alarms.size(), alarms) == 0 && now.size() <= NOTE_BUFFER_MAX_BYTES &&
          endsWith(now, "telemetry.qo\t0\t" + reading + "\n"));
    CHECK(now.find("alarm.qo", alarms.size()) == std::string::npos);  // each of them once
  }
  CHECK(prunes > 100 && !exists(TMP));
  // (as many prunes as without them: each leaves the buffer at what a prune leaves, or less)
  flush();  // (a pass reads twenty lines, of which one or two are the empty ones that follow a prune)
  CHECK(notecard.sent.size() >= 15 && order().compare(0, 10, "1 2 3 4 5 ") == 0);
  // The same with notes that do not ask for it: they are gone, as an alarm of the charger was.
  clean("11b notes that are not kept, and readings for days");
  for (int i = 1; i <= 5; ++i) CHECK(note(i));
  for (int i = 6; i <= 2000; ++i) {
    reading = "{\"n\":" + std::to_string(i) + ",\"p\":\"" + std::string(100 + i % 50, 'x') + "\"}";
    CHECK(bufferNoteForRetry("telemetry.qo", reading.c_str(), false, false));
    noneOpen("a note");
  }
  CHECK(contents(LOG).find("alarm.qo") == std::string::npos);
  CHECK(contents(LOG).size() <= NOTE_BUFFER_MAX_BYTES && contents(LOG).size() > NOTE_BUFFER_MAX_BYTES / 2);

  // What can fail in a prune that carries a kept note forward. The buffer: twelve notes of 1526
  // and 1527 bytes, and a kept one after the first of them. The prune reads the buffer from its
  // start to the first note that stays, a byte at a time (4600 bytes: three notes and the kept
  // one), goes back to the kept note (at 1526), reads on from there to the same place (3074
  // bytes), of which it writes the kept note's 22, and copies the rest in larger reads.
  std::string big;
  for (int i = 0; i < 12; ++i) {
    big += "alarm.qo\t1\t{\"n\":" + std::to_string(i) + ",\"p\":\"" + std::string(1500, 'x') + "\"}\n";
  }
  const std::string bigKept = big.substr(0, 1526) + keptLine(100) + big.substr(1526);
  const std::string bigLeft = keptLine(100) + big.substr(3 * 1526);
  const int toTheSeek = 3 * 1526 + 22, toTheCopy = toTheSeek + 2 * 1526 + 22;
  clean("11b a prune with a kept note");
  put(LOG, bigKept);
  prune();
  CHECK(files(bigLeft, NONE) && printed("Note buffer pruned"));
  // A read that fails while the first note that stays is looked for, in the kept note or after it:
  // the buffer stays as it is, and no rewrite is begun.
  clean("11b a prune with a kept note: a read fails before the seek");
  put(LOG, bigKept);
  for (int through : {0, 1526, 1526 + 10, 1526 + 22, toTheSeek - 1}) {
    gLogReadsFailAfter = through;
    Serial.printed.clear();
    prune();
    CHECK(files(bigKept, NONE) && gRewriteOpens == 0 && gRemoves == 0 && gRenames == 0 &&
          printed("Failed to copy note buffer"));
  }
  gLogReadsFailAfter = -1;
  // ... so it is where the buffer ends before the size that was told of it, with no error,
  for (int through : {0, 1526 + 10, toTheSeek - 1}) {
    gLogEndsAfterReads = through;
    Serial.printed.clear();
    prune();
    CHECK(files(bigKept, NONE) && gRewriteOpens == 0 && gRemoves == 0 && gRenames == 0 &&
          printed("Failed to copy note buffer"));
  }
  gLogEndsAfterReads = -1;
  // ... where the seek back to the kept note leaves an error behind (the C library reads the
  // block of the new place, and says 0 when that read fails),
  gLogSeekToPlaceLeavesError = true;
  Serial.printed.clear();
  prune();
  CHECK(files(bigKept, NONE) && gRewriteOpens == 0 && gRemoves == 0 && gRenames == 0 &&
        printed("Failed to copy note buffer"));
  gLogSeekToPlaceLeavesError = false;
  // ... and where that seek says no itself, and ferror() says nothing.
  gLogSeekToPlaceFails = true;
  Serial.printed.clear();
  prune();
  CHECK(files(bigKept, NONE) && gRewriteOpens == 0 && gRemoves == 0 && gRenames == 0 &&
        printed("Failed to copy note buffer"));
  gLogSeekToPlaceFails = false;
  // The rewrite cannot be made: the buffer stays.
  gFopenFails = P_TMP;
  prune();
  CHECK(files(bigKept, NONE) && gRenames == 0);
  gFopenFails.clear();
  // The first read after the seek fails: nothing is copied yet, so the rewrite is closed at once,
  // and the folder is looked at after the close, before the .tmp is removed (as in 11).
  clean("11b a prune with a kept note: the first read after the seek fails");
  put(LOG, bigKept);
  gLogReadsFailAfter = toTheSeek;
  gStats = 0;
  prune();
  CHECK(files(bigKept, NONE) && gRenames == 0 && printed("Failed to copy note buffer"));
  CHECK(gRewriteOpens == 1 && gStatsAtRewriteClose == 1 && gStats == 2 && gRemoves == 1);
  // A read fails in the kept note, with a part of it copied, or after it among the notes that go:
  // the folder is looked at before the close, and the .tmp is removed with no further look.
  for (int more : {1, 10, 21, 22, 1000, 2 * 1526 + 22 - 1}) {
    const int through = toTheSeek + more;
    clean("11b a prune with a kept note: a later read after the seek fails");
    put(LOG, bigKept);
    gLogReadsFailAfter = through;
    gStats = 0;
    prune();
    CHECK(files(bigKept, NONE) && gRenames == 0 && printed("Failed to copy note buffer"));
    CHECK(gStatsAtRewriteClose == 2 && gStats == 2 && gRemoves == 1);
    // Where the looks fail too, the .tmp stays as the close left it: the kept note as far as it
    // was copied, and nothing of the newest notes behind such a part.
    gLogReadsFailAfter = through;
    gLookAfterReadFails = true;
    gStatFailsTimes = -1;
    gRemoves = 0;
    prune();
    CHECK(contents(LOG) == bigKept && gRemoves == 0 && gRenames == 0 &&
          contents(TMP) == keptLine(100).substr(0, std::min(through - toTheSeek, 22)));
    gLookAfterReadFails = false;
    gStatFails.clear();
    gStatFailsTimes = -1;
    gLogReadsFailAfter = -1;
  }
  // The buffer ends there before its size, with no error: it stays as it is as well, and the
  // newest notes are not copied behind what was read.
  for (int through : {toTheSeek, toTheSeek + 10, toTheSeek + 22, toTheCopy - 1}) {
    clean("11b a prune with a kept note: the buffer ends after the seek");
    put(LOG, bigKept);
    gLogEndsAfterReads = through;
    prune();
    CHECK(files(bigKept, NONE) && gRenames == 0 && gRemoves == 1 && printed("Failed to copy note buffer"));
    gLogEndsAfterReads = -1;
  }
  // The copy of the newest notes behind the kept one: its first read fails, or a later one.
  for (int through : {toTheCopy, toTheCopy + 10}) {
    clean("11b a prune with a kept note: a read of the copy fails");
    put(LOG, bigKept);
    gLogReadsFailAfter = through;
    gStats = 0;
    prune();
    CHECK(files(bigKept, NONE) && gRenames == 0 && printed("Failed to copy note buffer"));
    CHECK(gStatsAtRewriteClose == 2 && gStats == 2 && gRemoves == 1);
    gLogReadsFailAfter = -1;
  }
  // The buffer ends in that copy before the size that was told of it, with no error: at the
  // copy's first read, when the rewrite has the kept note alone, or at a later one, down to its
  // last. The rewrite would lack the buffer's end, which is the newest notes, and among them the
  // one that was just called safe: it does not take the buffer's place. (Something was copied
  // each time, so the folder is looked at before the rewrite's close, as after a read that
  // failed.) Nothing is read after such an end.
  const int copyReads = (int)((bigKept.size() - (3 * 1526 + 22) + 255) / 256);  // those that bring bytes
  for (int through : {toTheCopy, toTheCopy + 1, toTheCopy + 10, toTheCopy + copyReads - 1}) {
    clean("11b a prune with a kept note: the buffer ends in the copy");
    put(LOG, bigKept);
    gLogEndsAfterReads = through;
    gStats = 0;
    prune();
    CHECK(files(bigKept, NONE) && gRenames == 0 && printed("Failed to copy note buffer"));
    CHECK(gStatsAtRewriteClose == 2 && gStats == 2 && gRemoves == 1);
    CHECK(gLogReadCalls == through + 1);
    gLogEndsAfterReads = -1;
  }
  // ... and the read after all of them, which brings nothing, is the buffer's end as its size
  // said: the prune is made.
  clean("11b a prune with a kept note: the buffer ends where its size says");
  put(LOG, bigKept);
  gLogEndsAfterReads = toTheCopy + copyReads;
  prune();
  CHECK(files(bigLeft, NONE) && printed("Note buffer pruned"));
  CHECK(gLogReadCalls == toTheCopy + copyReads + 1);
  gLogEndsAfterReads = -1;
  // Where all that the rewrite would lack is the buffer's last byte, the buffer stays too: with
  // a note of 89 bytes more, the copy's last read is one of a single byte, and it is that read
  // which brings nothing.
  clean("11b a prune with a kept note: the buffer ends a byte early");
  const std::string byteMore = bigKept + noteOfSize(77, 89);
  CHECK((byteMore.size() - (3 * 1526 + 22)) % 256 == 1);
  put(LOG, byteMore);
  gLogEndsAfterReads = toTheCopy + copyReads;
  prune();
  CHECK(files(byteMore, NONE) && gRenames == 0 && printed("Failed to copy note buffer"));
  gLogEndsAfterReads = -1;
  prune();
  CHECK(files(keptLine(100) + byteMore.substr(3 * 1526 + 22), NONE));
  // The same by the place where the buffer ends, and not by the count of its reads: a read
  // across that place brings the part before it, and the reads from there on bring nothing.
  // Wherever the buffer ends short of its size, it stays as it is: before the first note that
  // stays (the reads that look for it end there, and no rewrite is begun), or in the copy, at its
  // start, in the middle of one of its reads or a byte before the end.
  const long keepFromPlace = 3 * 1526 + 22;
  std::vector<long> ends = {keepFromPlace - 1, keepFromPlace};
  for (long end = 0; end < (long)bigKept.size(); end += 127) ends.push_back(end);
  for (long lacks = 3; lacks >= 1; --lacks) ends.push_back((long)bigKept.size() - lacks);
  for (long end : ends) {
    clean("11b a prune with a kept note: the buffer ends at a place");
    put(LOG, bigKept);
    gLogEndsAt = end;
    prune();
    CHECK(files(bigKept, NONE) && gRenames == 0 && printed("Failed to copy note buffer"));
    CHECK(gRewriteOpens == (end < keepFromPlace ? 0 : 1));
    gLogEndsAt = -1;
  }
  // ... and at its size the prune is made.
  clean("11b a prune with a kept note: the buffer ends at its size");
  put(LOG, bigKept);
  gLogEndsAt = (long)bigKept.size();
  prune();
  CHECK(files(bigLeft, NONE) && printed("Note buffer pruned"));
  gLogEndsAt = -1;
  // The read that would find the buffer's end fails, after all of the buffer was read and copied:
  // a buffer whose read failed is not held to be whole, as before.
  clean("11b a prune with a kept note: the read at the buffer's end fails");
  put(LOG, bigKept);
  gLogReadsFailAfter = toTheCopy + copyReads;
  prune();
  CHECK(files(bigKept, NONE) && gRenames == 0 && printed("Failed to copy note buffer"));
  CHECK(gLogReadsFailAfter == 0 && gLogReadCalls == toTheCopy + copyReads + 1);  // it was that read
  gLogReadsFailAfter = -1;
  // A write of the kept note fails, the first or a later one, or a write of the copy behind it:
  // the folder is looked at before the close, as after any write that failed, and the buffer stays.
  for (int through : {0, 1, 10, 21, 22, 25}) {
    clean("11b a prune with a kept note: a write fails");
    put(LOG, bigKept);
    gTmpWritesFail = true;
    gTmpWriteErrno = EIO;
    gTmpWritesGoThroughFirst = through;
    gStats = 0;
    prune();
    CHECK(files(bigKept, NONE) && gRemoves == 1 && gRenames == 0 && printed("Failed to copy note buffer"));
    CHECK(gStatsAtRewriteClose == 2 && gStats == 2);
    // ... and nothing more is read of the buffer after it: a byte at a write for the kept note,
    // and after its 22 the notes that go and a read of 256 at a write for the copy.
    CHECK(gLogReadCalls == (through < 22 ? toTheSeek + through + 1 : toTheCopy + through - 22 + 1));
    // Where every look fails as well, the .tmp stays as the close left it.
    gTmpWritesGoThroughFirst = through;
    gLookAfterWriteFails = true;
    gStatFailsTimes = -1;
    gRemoves = 0;
    prune();
    CHECK(files(bigKept, "") && gRemoves == 0 && gRenames == 0);
    gStatFails.clear();
  }
  // The rewrite's close fails, or the rename: the buffer stays, with its kept note where it was.
  clean("11b a prune with a kept note: the close of the rewrite fails");
  put(LOG, bigKept);
  gTmpCloseFails = true;
  prune();
  CHECK(files(bigKept, NONE) && gRenames == 0 && printed("Failed to copy note buffer"));
  gTmpCloseFails = false;
  gRenamesFail = true;
  prune();
  CHECK(contents(LOG) == bigKept && contents(TMP) == bigLeft && printed("note prune rename failed"));
  gRenamesFail = false;
  prune();
  CHECK(files(bigLeft, NONE));

  // Buffers of any kind, each held against what was worked out for it the other way: notes of
  // which none, a few, many or all ask to be kept, short and long, lines that are no notes, and a
  // last line without its end; from a little under the buffer's size to far over it.
  clean("11b buffers of any kind");
  static const uint32_t keptOf100[] = {0, 2, 10, 50, 100};
  int pruned = 0, carried = 0, wentForRoom = 0;
  for (int round = 0; round < 3000; ++round) {
    const uint32_t share = keptOf100[dice(5)];
    const bool large = dice(3) == 0;
    const size_t size = NOTE_BUFFER_MAX_BYTES - 200 + dice(dice(4) == 0 ? 30000 : 3000);
    std::string buffer;
    for (int i = 0; buffer.size() < size; ++i) buffer += anyLine(i, share, large);
    if (dice(8) == 0) buffer.erase(buffer.size() - 1 - dice(20));  // the last note's write was cut short
    put(LOG, buffer);
    Serial.printed.clear();
    prune();
    const std::string left = contents(LOG), want = prunedAsWorkedOut(buffer);
    CHECK(left == want);
    if (left != want) {
      fprintf(stderr, "  round %d: a buffer of %zu bytes, %zu left, %zu worked out\n", round, buffer.size(),
              left.size(), want.size());
    }
    CHECK(!exists(TMP));
    if (buffer.size() <= NOTE_BUFFER_MAX_BYTES) {
      CHECK(left == buffer && !printed("Note buffer pruned"));
      continue;
    }
    ++pruned;
    CHECK(left.size() <= ROOM && printed("Note buffer pruned"));
    // What is left is lines of the buffer, in their order: kept notes first, and then the buffer's
    // end from the start of a line on. The newest note that asked to be kept is among them, and no
    // kept note went while a note that did not ask stayed before it.
    const std::vector<std::string> was = linesOf(buffer), is = linesOf(left);
    size_t tail = 0;  // lines at the end of both
    while (tail < is.size() && tail < was.size() &&
           is[is.size() - 1 - tail] == was[was.size() - 1 - tail]) {
      ++tail;
    }
    // ... and the lines before those: each a kept one of the buffer, later there than the one before
    size_t at = 0, head = 0;
    for (; head < is.size() - tail; ++head) {
      while (at < was.size() - tail && was[at] != is[head]) ++at;
      if (at == was.size() - tail || !lineIsKept(is[head])) break;
      ++at;
    }
    CHECK(head == is.size() - tail);
    carried += head > 0;
    int newest = -1;
    for (size_t i = 0; i < was.size(); ++i) {
      if (lineIsKept(was[i])) newest = (int)i;
    }
    if (newest >= 0) {
      bool there = false;
      for (const std::string &l : is) there = there || l == was[newest];
      CHECK(there);
    }
    // (how often a kept note went because the room for them was full)
    size_t keptWas = 0, keptIs = 0;
    for (const std::string &l : was) keptWas += lineIsKept(l);
    for (const std::string &l : is) keptIs += lineIsKept(l);
    wentForRoom += keptIs < keptWas;
  }
  CHECK(pruned > 2500 && carried > 1000 && wentForRoom > 500 && pruned - carried > 500);

  // ... and an outage that goes on: notes come one by one, a few of them ask to be kept, and each
  // is buffered and pruned by the client's own calls. After each one the buffer is what was worked
  // out for it.
  clean("11b notes of any kind, one by one");
  for (int i = 0, prunesNow = 0; i < 4000; ++i) {
    const bool keep = dice(100) < (i < 2000 ? 3u : 30u);
    const std::string body = "{\"n\":" + std::to_string(i) + ",\"p\":\"" +
                             std::string(dice(dice(10) == 0 ? 1500 : 300), 'x') + "\"}";
    const std::string before = exists(LOG) ? contents(LOG) : "";
    const std::string added = std::string(gNoteBufferEndsWhole ? "" : "\n") +
                              (keep ? "alarm.qo\t1k\t" : "telemetry.qo\t0\t") + body + "\n";
    Serial.printed.clear();
    CHECK(bufferNoteForRetry(keep ? "alarm.qo" : "telemetry.qo", body.c_str(), keep, keep));
    noneOpen("a note");
    prunesNow += printed("Note buffer pruned");
    CHECK(contents(LOG) == prunedAsWorkedOut(before + added) && !exists(TMP));
    if (i == 3999) CHECK(prunesNow > 150);
  }
}

int main(int argc, char **argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: note_buffer_test <folder>\n");
    return 2;
  }
  gDir = argv[1];
  mkdir(gDir.c_str(), 0755);
  LOG = gDir + "/pending_notes.log";
  TMP = gDir + "/pending_notes.tmp";

  // As the sketch starts, the flush waits for nothing, and loop() makes a pass
  // NOTE_FLUSH_RETRY_START_MS after the start (millis() is 0 then), for notes buffered before it.
  // Notes bring no pass forward until a pass sends one, or no note waits.
  CHECK(gNoteFlushHoldMs == 0);
  CHECK(gNoteFlushRetryMs == NOTE_FLUSH_RETRY_START_MS && gNoteFlushRetryFromMillis == 0);
  CHECK(gNoteFlushRetrySoonPaused && !gNoteFlushRetryMovedByNote);
  // ... and the first note begins on a new line, as a start does not read how the buffer ends.
  CHECK(!gNoteBufferEndsWhole);

  // 1. Notes go into the buffer, and a flush sends them and leaves no file.
  clean("1 notes buffered and sent");
  for (int i = 1; i <= 3; ++i) note(i);
  CHECK(files(line(1) + line(2) + line(3), NONE));
  CHECK(gRewriteOpens == 0);  // a buffer under its size is not rewritten by the prune
  CHECK(printed("Note buffered for retry") && !printed("dropping payload"));
  gStats = 0;
  flush();
  CHECK(order() == "1 2 3");
  CHECK(files(NONE, NONE));
  CHECK(gRewriteOpens == 1 && gRenames == 0);
  // ... with two looks at the folder, which find the buffer in its place (the first can be the
  // call right after one that failed, so "there" is asked once more): the looks that follow a
  // call that failed (10) are not made where none did.
  CHECK(gStats == 2);
  // ... a note goes out to the file it was for, and with "sync" only when it was queued so.
  clean("1 a note's file and sync");
  CHECK(bufferNoteForRetry("daily.qo", "{\"d\":1}", false, false));
  CHECK(bufferNoteForRetry("alarm.qo", "{\"a\":2}", true, false));
  CHECK(files("daily.qo\t0\t{\"d\":1}\nalarm.qo\t1\t{\"a\":2}\n", NONE));
  flush();
  CHECK(notecard.sent.size() == 2 && notecard.sent[0] == "daily.qo {\"d\":1}" &&
        notecard.sent[1] == "alarm.qo {\"a\":2} sync");

  // ... and who buffers a note is told whether it is there, as an alarm that is told once goes by
  // it (publishNote()): a long note is, by the size of the C library's own buffer and beyond it,
  clean("1 a note is in the buffer");
  CHECK(note(1));
  for (size_t size : {1000u, 1024u, 1025u, 2100u}) {
    const std::string body = "{\"p\":\"" + std::string(size, 'x') + "\"}";
    CHECK(bufferNoteForRetry("daily.qo", body.c_str(), true, false));
    CHECK(endsWith(contents(LOG), "daily.qo\t1\t" + body + "\n"));
  }
  // ... one whose write fails is not, nor does it hide the notes before it,
  clean("1 a note's write fails");
  CHECK(note(1));
  Serial.printed.clear();
  gAppendWritesFail = true;
  CHECK(!note(2) && files(line(1), NONE));
  CHECK(printed("Note buffer failed to take the payload") && !printed("Note buffered for retry"));
  gAppendWritesFail = false;
  CHECK(note(3) && files(line(1) + "\n" + line(3), NONE));
  // ... nor the notes after it, where the write left the first part of its line in the buffer,
  notesAfterAPartOfALine();
  // ... one whose close fails counts as lost, though it can be there: its caller then sends it
  // twice, and not never; and the next note begins on a line of its own,
  clean("1 a note's close fails");
  gAppendCloseFails = true;
  CHECK(!note(1) && files(line(1), NONE));
  CHECK(printed("Note buffer failed to take the payload") && !printed("Note buffered for retry"));
  gAppendCloseFails = false;
  CHECK(note(2) && files(line(1) + "\n" + line(2), NONE));
  flush();
  CHECK(order() == "1 2" && files(NONE, NONE));
  // ... and so does one for which the buffer does not open, or is not to be written now.
  clean("1 a note's buffer does not open");
  gAppendsFail = true;
  CHECK(!note(1) && files(NONE, NONE) && printed("Failed to open note buffer; dropping payload"));
  clean("1 a note's buffer cannot be written now");
  put(TMP, line(1));
  gRenamesFail = true;
  CHECK(!note(2) && files(NONE, line(1)));

  // 2. A flush that sends some keeps the rest. Its rewrite goes through pending_notes.tmp, which
  //    takes the buffer's place in one rename.
  clean("2 flush keeps the rest");
  for (int i = 1; i <= 4; ++i) note(i);
  notecard.accept = 2;
  gStats = 0;
  flush();
  CHECK(order() == "1 2");
  CHECK(files(line(3) + line(4), NONE));
  CHECK(gRewriteOpens == 1 && gRenames == 1 && gStats == 2);
  // ... whichever way the Notecard refuses a note: with an answer that names an error,
  clean("2 a note answered with an error");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 1;
  notecard.refusal = FakeNotecard::ERROR_ANSWER;
  flush();
  CHECK(order() == "1" && files(line(2) + line(3), NONE));
  // ... or when there is not the memory for its request, or for a part of it.
  notesWithoutMemoryForTheirRequest();
  // ... a flush with no buffer does nothing, and writes nothing.
  clean("2 flush with no buffer");
  flush();
  prune();
  CHECK(files(NONE, NONE) && gRewriteOpens == 0 && gRenames == 0 && gRemoves == 0);
  // ... and one while the Notecard is not there does not touch the buffer.
  clean("2 flush without the Notecard");
  note(1);
  gLogReads = 0;  // the note's prune looked at the buffer's size
  gNotecardAvailable = false;
  flush();
  gNotecardAvailable = true;
  CHECK(notecard.sent.empty() && files(line(1), NONE) && gRewriteOpens == 0 && gLogReads == 0);
  // ... a line that is no note (no tabs, or a body that does not parse) is passed over, and is
  // not kept.
  clean("2 lines that are no notes");
  put(LOG, line(1) + "no tabs here\n" + "alarm.qo\t1\tnot json\n" + "\n" + line(2));
  flush();
  CHECK(order() == "1 2" && files(NONE, NONE));
  // ... also while no note can go out, so that it does not wait for ever.
  whichTextsAreBroken();
  linesThatAreNoNotesWhileNoneGoesOut();

  // ... a line too long to be a note is passed over to its end, and the notes after it are sent.
  clean("2 a line too long to be a note");
  put(LOG, line(1) + std::string(NOTE_REPLAY_LINE_MAX + 50, 'z') + "\n" + line(2));
  flush();
  CHECK(order() == "1 2" && files(NONE, NONE));
  // ... to its end also where the end of that line reads like a note (a line that lost its
  // newline, with a note after it): what is left of it is not sent as a note.
  clean("2 a line too long whose end reads like a note");
  put(LOG, line(1) + std::string(NOTE_REPLAY_LINE_MAX + 50, 'z') + line(99) + line(2));
  flush();
  CHECK(order() == "1 2" && files(NONE, NONE));

  // 3. The buffer only in pending_notes.tmp (its rename failed while the buffer was not there, or
  //    firmware before this lost the buffer after a rewrite). Renames work: the next note puts
  //    the .tmp in place first, then joins it.
  clean("3 buffer only in the .tmp, a note");
  put(TMP, line(1) + line(2));
  note(3);
  CHECK(files(line(1) + line(2) + line(3), NONE));
  CHECK(gRenames == 1 && gRewriteOpens == 0);  // by one rename: nothing is written for it
  CHECK(printed("Put its .tmp in its place"));
  flush();
  CHECK(order() == "1 2 3");

  // ... and a flush that comes first puts it in place, and sends it.
  clean("3 buffer only in the .tmp, a flush");
  put(TMP, line(1) + line(2));
  flush();
  CHECK(order() == "1 2");
  CHECK(files(NONE, NONE) && gRenames == 1);
  // ... a flush that sends a part of it keeps the rest, as for any buffer.
  clean("3 buffer only in the .tmp, a flush that sends a part");
  put(TMP, line(1) + line(2) + line(3));
  notecard.accept = 1;
  flush();
  CHECK(order() == "1" && files(line(2) + line(3), NONE) && gRenames == 2);
  // ... a prune finds no buffer, and leaves the .tmp alone (it runs after a note was added to the
  // buffer, so the buffer is there whenever the firmware calls it).
  clean("3 buffer only in the .tmp, a prune");
  put(TMP, line(1) + line(2));
  prune();
  CHECK(files(NONE, line(1) + line(2)) && gRenames == 0 && gRewriteOpens == 0 && gRemoves == 0);

  // 4. The same while renames fail: the .tmp is still the only copy. A flush leaves the notes
  //    there and sends nothing. A new note is dropped, and said to be: a buffer started beside the
  //    .tmp would leave the .tmp to be written over by the next flush, or removed at the next
  //    start, and the notes in it are older and more.
  clean("4 renames fail");
  put(TMP, line(1) + line(2));
  gRenamesFail = true;
  flush();
  CHECK(notecard.sent.empty() && files(NONE, line(1) + line(2)));
  CHECK(gRewriteOpens == 0 && gLogReads == 0 && gRemoves == 0);
  note(3);
  CHECK(files(NONE, line(1) + line(2)));
  CHECK(printed("Only in its .tmp, which could not be renamed") &&
        printed("Note buffer cannot be written now; dropping payload") &&
        !printed("Note buffered for retry"));
  for (int i = 0; i < 5; ++i) {
    flush();
    note(10 + i);
  }
  CHECK(notecard.sent.empty() && files(NONE, line(1) + line(2)) && gRewriteOpens == 0 &&
        gRemoves == 0);
  // ... once the rename works, the next note puts the .tmp in place and joins it, and the notes
  // go out in the order they were queued. No pass of the flush above began a wait: each one left
  // before it sent anything.
  gRenamesFail = false;
  note(4);
  CHECK(files(line(1) + line(2) + line(4), NONE));
  flush();
  CHECK(order() == "1 2 4" && files(NONE, NONE));

  // ... a rename that put the .tmp in the buffer's place and then said that it failed: the buffer
  // is there, and the note joins it.
  clean("4 the rename moves, then says no");
  put(TMP, line(1) + line(2));
  gRenamesMoveThenFail = true;
  note(3);
  CHECK(files(line(1) + line(2) + line(3), NONE) && !printed("dropping payload"));
  gRenamesMoveThenFail = false;
  flush();
  CHECK(order() == "1 2 3");
  clean("4 the rename moves, then says no, a flush");
  put(TMP, line(1) + line(2));
  gRenamesMoveThenFail = true;
  notecard.accept = 0;
  flush();  // nothing is sent: its own rewrite's rename moves and says no as well
  CHECK(files(line(1) + line(2), NONE));
  gRenamesMoveThenFail = false;
  notecard.accept = 100;
  later(NOTE_FLUSH_RETRY_MS);  // the pass was told that its rewrite is not the buffer: see 7
  flush();
  CHECK(order() == "1 2" && files(NONE, NONE));

  // ... where it cannot be told whether the buffer is there, the .tmp may be its only copy: no
  // note starts a buffer, no flush sends or writes, however often.
  clean("4 the buffer cannot be told");
  put(TMP, line(1) + line(2));
  gStatFails = P_LOG;
  for (int i = 0; i < 3; ++i) {
    note(3 + i);
    flush();
  }
  CHECK(notecard.sent.empty() && files(NONE, line(1) + line(2)) && gRenames == 0 &&
        gRewriteOpens == 0);
  CHECK(printed("Cannot tell whether only its .tmp holds it") &&
        printed("Note buffer cannot be written now; dropping payload"));
  gStatFails.clear();
  flush();
  CHECK(order() == "1 2");
  // ... a look that fails once does not cost the note. After a call that failed, LittleFS can
  // fail the next one with the flash at rest, and has then read the flash anew: the buffer is
  // asked for once more, and the note goes in,
  clean("4 the buffer's look fails once");
  put(LOG, line(1));
  gStatFails = P_LOG;
  gStatFailsTimes = 1;
  gStats = 0;
  note(2);
  // (three looks before the note goes in: "the buffer is there" from the look after the one
  // that failed is asked once more; then the one the prune makes before it opens the buffer)
  CHECK(files(line(1) + line(2), NONE) && gStatFails.empty() && gStats == 4);
  CHECK(printed("Note buffered for retry") && !printed("dropping payload") && !printed("Cannot tell"));
  // ... into a buffer that it starts,
  clean("4 the buffer's look fails once, no buffer yet");
  gStatFails = P_LOG;
  gStatFailsTimes = 1;
  note(1);
  CHECK(files(line(1), NONE) && gStatFails.empty() && !printed("dropping payload"));
  // ... or behind the notes of a .tmp that is all there is, which goes into the buffer's place
  // first, as it does after a look that went through,
  clean("4 the buffer's look fails once, only a .tmp");
  put(TMP, line(1) + line(2));
  gStatFails = P_LOG;
  gStatFailsTimes = 1;
  note(3);
  CHECK(files(line(1) + line(2) + line(3), NONE) && gRenames == 1 && !printed("dropping payload"));
  // ... and a flush whose first look fails once sends, where it waited for the next pass before.
  clean("4 the buffer's look fails once, at a flush");
  put(LOG, line(1) + line(2));
  gStatFails = P_LOG;
  gStatFailsTimes = 1;
  flush();
  CHECK(order() == "1 2" && files(NONE, NONE) && gStatFails.empty());
  // Two looks that fail are as before: the note is dropped, and nothing is written.
  clean("4 the buffer's look fails twice");
  put(LOG, line(1));
  gStatFails = P_LOG;
  gStatFailsTimes = 2;
  gStats = 0;
  note(2);
  CHECK(files(line(1), NONE) && gStatFails.empty() && gStats == 2);
  CHECK(printed("Cannot tell whether only its .tmp holds it") &&
        printed("Note buffer cannot be written now; dropping payload"));
  // A look that fails after one that went through is not made once more, as the next would
  // follow a call that failed in its turn: the note is dropped after that one look, and nothing
  // is written,
  clean("4 the buffer is there, and the look made once more fails");
  put(LOG, line(1));
  gStatFails = P_LOG;
  gStatFailsAfter = 1;
  gStatFailsTimes = 1;
  gStats = 0;
  note(2);
  CHECK(files(line(1), NONE) && gStatFails.empty() && gStats == 2);
  CHECK(printed("Cannot tell whether only its .tmp holds it") &&
        printed("Note buffer cannot be written now; dropping payload"));
  // ... and a flush sends nothing in that pass and sets no wait: the next one sends.
  clean("4 the buffer is there, and the look made once more fails, at a flush");
  put(LOG, line(1) + line(2));
  gStatFails = P_LOG;
  gStatFailsAfter = 1;
  gStatFailsTimes = 1;
  gStats = 0;
  flush();
  CHECK(notecard.sent.empty() && files(line(1) + line(2), NONE) && gStatFails.empty() && gStats == 2);
  CHECK(gLogReads == 0 && gNoteFlushHoldMs == 0);
  flush();
  CHECK(order() == "1 2" && files(NONE, NONE));
  // A note that is dropped so leaves a look that failed behind it, and the next note's first
  // look is then the call right after one that failed: it can be told of the folder as it was
  // one change earlier, that the buffer is there, where the folder's last change took it away
  // and a .tmp is all there is. "The buffer is there" is therefore asked once more after every
  // first look: the .tmp goes into the buffer's place, and the note behind its notes. (Taken as
  // it came, the note would start a new buffer beside the .tmp, and the next start would remove
  // the .tmp with the earlier notes.)
  clean("4 a note right after one that was dropped, told of a buffer that is gone");
  put(TMP, line(1) + line(2));
  gStatFails = P_LOG;
  gStatFailsTimes = 2;
  note(3);
  CHECK(files(NONE, line(1) + line(2)) && gStatFails.empty() && printed("dropping payload"));
  gOlderViewNext = true;  // what the call after the look that failed is shown: ...
  gOlderLogThere = true;  // ... the buffer that the folder's last change took away
  gOlderLog = line(9);
  gStats = 0;
  Serial.printed.clear();
  note(4);
  CHECK(files(line(1) + line(2) + line(4), NONE) && gRenames == 1 && !printed("dropping payload"));
  // (the two looks at the buffer, the one at the .tmp, the buffer once more before the rename,
  // and the look the prune makes before it opens the buffer)
  CHECK(gStats == 5);
  start();
  flush();
  CHECK(order() == "1 2 4" && files(NONE, NONE));
  // ... the same at a flush: nothing is sent from a buffer that is not there, and the .tmp's
  // notes go out.
  clean("4 a flush right after a dropped note, told of a buffer that is gone");
  put(TMP, line(1) + line(2));
  gStatFails = P_LOG;
  gStatFailsTimes = 2;
  note(3);
  gOlderViewNext = true;
  gOlderLogThere = true;
  gOlderLog = line(9);
  gStats = 0;
  flush();
  CHECK(order() == "1 2" && files(NONE, NONE) && gRenames == 1);
  // (the two looks at the buffer, the one at the .tmp and the buffer once more before the
  // rename: the count holds that the flush's first look was shown the buffer that is gone)
  CHECK(gStats == 4);
  // A note into a buffer that is there makes three looks (the helper's two, and the prune's), and
  // says nothing.
  clean("4 a note, the looks it makes");
  put(LOG, line(1));
  gStats = 0;
  note(2);
  CHECK(files(line(1) + line(2), NONE) && gStats == 3 && !printed("Cannot tell"));
  // ... also where the buffer is there after all: while that cannot be told, nothing is sent and
  // the .tmp is not written over.
  clean("4 the buffer cannot be told, and is there");
  put(LOG, line(3));
  put(TMP, line(1) + line(2));
  gStatFails = P_LOG;
  flush();
  note(4);
  CHECK(notecard.sent.empty() && files(line(3), line(1) + line(2)) && gRewriteOpens == 0 &&
        gLogReads == 0);
  gStatFails.clear();
  // ... the same where it cannot be told whether a .tmp is there, and the buffer is not.
  clean("4 the .tmp cannot be told");
  put(TMP, line(1) + line(2));
  gStatFails = P_TMP;
  note(3);
  flush();
  CHECK(notecard.sent.empty() && files(NONE, line(1) + line(2)) && gRenames == 0 &&
        gRewriteOpens == 0);
  gStatFails.clear();
  flush();
  CHECK(order() == "1 2");
  // ... with a buffer that is there, neither question matters: the buffer is the buffer.
  clean("4 the .tmp cannot be told, beside a buffer");
  put(LOG, line(1));
  gStatFails = P_TMP;
  note(2);
  flush();
  CHECK(order() == "1 2" && files(NONE, NONE));

  // ... a note that cannot be added to the buffer (the buffer does not open) is dropped, as it
  // always was.
  clean("4 the buffer cannot be added to");
  put(LOG, line(1));
  gAppendsFail = true;
  note(2);
  CHECK(files(line(1), NONE) && printed("Failed to open note buffer; dropping payload"));

  // 5. A start. A .tmp that is all there is goes into the buffer's place, by one rename and
  //    without being read.
  clean("5 start, a .tmp alone");
  put(TMP, line(1) + line(2));
  start();
  CHECK(files(line(1) + line(2), NONE) && gRenames == 1 && gRemoves == 0);
  flush();
  CHECK(order() == "1 2");
  // ... where that rename fails it stays, start after start, and is sent once it can be renamed.
  clean("5 start, a .tmp alone, renames fail");
  put(TMP, line(1) + line(2));
  gRenamesFail = true;
  start();
  flush();
  start();
  CHECK(notecard.sent.empty() && files(NONE, line(1) + line(2)) && gRemoves == 0);
  gRenamesFail = false;
  start();
  CHECK(files(line(1) + line(2), NONE));
  note(4);
  flush();
  CHECK(order() == "1 2 4" && files(NONE, NONE));

  // ... a .tmp beside the buffer is a rewrite that never took the buffer's place (the power went,
  // or its rename failed): the buffer holds all it does, and it is removed without being read.
  clean("5 start, a .tmp beside the buffer");
  put(LOG, line(1) + line(2) + line(3));
  put(TMP, line(3));
  start();
  CHECK(files(line(1) + line(2) + line(3), NONE) && gRenames == 0 && gTmpRemoves == 1);
  CHECK(printed("removed orphan"));
  // ... also one that is half a note: nothing of it is looked at.
  put(TMP, line(2) + "alarm.qo\t1\t{\"n\":");
  start();
  CHECK(files(line(1) + line(2) + line(3), NONE));
  // ... and also where it holds notes that the buffer lacks. Firmware before this could start a
  // buffer beside a .tmp that was the only copy, and wrote over that .tmp at its next flush. This
  // start cannot tell such a .tmp from a rewrite without reading it, and does not read it: those
  // notes go with it. (Reading a file that a failed write left is what stops LittleFS for good.)
  clean("5 start, a .tmp with notes the buffer lacks");
  put(LOG, line(4) + line(5));
  put(TMP, line(1) + line(2));
  start();
  CHECK(files(line(4) + line(5), NONE));
  flush();
  CHECK(order() == "4 5" && files(NONE, NONE));
  // ... a flush that comes before a start writes its rewrite over that .tmp, as it does over any
  // .tmp beside the buffer.
  clean("5 a flush, a .tmp with notes the buffer lacks");
  put(LOG, line(4) + line(5));
  put(TMP, line(1) + line(2));
  notecard.accept = 1;
  flush();
  CHECK(order() == "4" && files(line(5), NONE));
  // ... and so does a note's prune of a buffer over its size.
  clean("5 a prune, a .tmp beside the buffer");
  std::string over;
  for (int i = 0; i < 12; ++i) {
    over += "alarm.qo\t1\t{\"n\":" + std::to_string(100 + i) + ",\"p\":\"" + std::string(1500, 'x') +
            "\"}\n";
  }
  put(LOG, over);
  put(TMP, line(1) + line(2));
  prune();
  const std::string kept = contents(LOG);
  CHECK(!exists(TMP) && kept.size() <= NOTE_BUFFER_MAX_BYTES && kept.size() > 8000 &&
        gRewriteOpens == 1 && gRenames == 1);
  CHECK(over.compare(over.size() - kept.size(), std::string::npos, kept) == 0);

  // ... a .tmp beside the buffer that cannot be removed at the start stays, and the next rewrite
  // writes over it.
  clean("5 start, a .tmp that cannot be removed");
  put(LOG, line(1) + line(2));
  put(TMP, line(2));
  gTmpRemovesFail = 1;
  start();
  CHECK(files(line(1) + line(2), line(2)) && gTmpRemoves == 1 && !printed("removed orphan"));
  notecard.accept = 1;
  flush();
  CHECK(order() == "1" && files(line(2), NONE));

  // ... with nothing there, nothing is renamed or removed.
  clean("5 start, nothing there");
  start();
  CHECK(gRemoves == 0 && gRenames == 0);
  put(LOG, line(1));
  start();
  CHECK(gRemoves == 0 && gRenames == 0 && files(line(1), NONE));

  // ... where it cannot be told whether the buffer is there, a start leaves both as they are: a
  // buffer that fails to be found must not pass for none, or the .tmp of an older flush would be
  // renamed over the notes queued since. Nor is the .tmp removed: it may be the only copy.
  clean("5 start, the buffer cannot be told");
  put(LOG, line(1) + line(2) + line(3) + line(4));
  put(TMP, line(2) + line(3));
  gStatFails = P_LOG;
  start();
  CHECK(files(line(1) + line(2) + line(3) + line(4), line(2) + line(3)) && gRenames == 0 &&
        gRemoves == 0);
  CHECK(printed("cannot tell whether it or its .tmp is there"));
  gStatFails = P_TMP;
  start();
  CHECK(files(line(1) + line(2) + line(3) + line(4), line(2) + line(3)) && gRenames == 0 &&
        gRemoves == 0);
  gStatFails.clear();
  // ... a buffer that is there and fails to open (an I/O error, not ENOENT) is not taken for no
  // buffer either: nothing is renamed over it, and nothing is sent or written.
  clean("5 a buffer that fails to open");
  put(LOG, line(1) + line(2) + line(3) + line(4));
  gFopenFails = P_LOG;
  start();
  flush();
  prune();
  CHECK(notecard.sent.empty() && gRenames == 0 && gRewriteOpens == 0 && gRemoves == 0);
  CHECK(files(line(1) + line(2) + line(3) + line(4), NONE));
  gFopenFails.clear();
  flush();
  CHECK(order() == "1 2 3 4" && files(NONE, NONE));

  // 6. A flush while the Notecard fails again partway, with a rename that fails: the buffer keeps
  //    every note (some go twice). The rewrite stays as pending_notes.tmp beside the buffer, and
  //    is removed, unread, by the next start, or written over by the next rewrite.
  clean("6 rename fails, then a start");
  for (int i = 1; i <= 4; ++i) note(i);
  notecard.accept = 2;
  gRenamesFail = true;
  flush();
  CHECK(printed("note buffer rename failed"));
  CHECK(files(line(1) + line(2) + line(3) + line(4), line(3) + line(4)));
  gRenamesFail = false;
  start();
  CHECK(files(line(1) + line(2) + line(3) + line(4), NONE));
  notecard.accept = 100;
  flush();
  CHECK(order() == "1 2 1 2 3 4" && files(NONE, NONE));
  clean("6 rename fails, then a flush");
  for (int i = 1; i <= 4; ++i) note(i);
  notecard.accept = 2;
  gRenamesFail = true;
  flush();
  CHECK(files(line(1) + line(2) + line(3) + line(4), line(3) + line(4)));
  notecard.accept = 1;
  later(NOTE_FLUSH_RETRY_MS);  // the pass before left the notes it sent in the buffer: see 7
  flush();  // renames still fail: the next rewrite stays behind in its turn
  CHECK(order() == "1 2 1" && gRewriteOpens == 2);
  CHECK(files(line(1) + line(2) + line(3) + line(4), line(2) + line(3) + line(4)));
  gRenamesFail = false;
  note(5);  // joins the buffer, on a new line after a flush; the .tmp beside it is no part of this
  CHECK(files(line(1) + line(2) + line(3) + line(4) + "\n" + line(5), line(2) + line(3) + line(4)));
  notecard.accept = 100;
  later(2 * NOTE_FLUSH_RETRY_MS);
  flush();
  CHECK(order() == "1 2 1 1 2 3 4 5" && files(NONE, NONE));
  // ... a rename that put the rewrite in the buffer's place and then said that it failed: the
  // buffer is the rewrite, and nothing goes twice.
  clean("6 rename moves, then says no");
  for (int i = 1; i <= 4; ++i) note(i);
  notecard.accept = 2;
  gRenamesMoveThenFail = true;
  flush();
  CHECK(files(line(3) + line(4), NONE));
  gRenamesMoveThenFail = false;
  notecard.accept = 100;
  later(NOTE_FLUSH_RETRY_MS);
  flush();
  CHECK(order() == "1 2 3 4" && files(NONE, NONE));
  // ... more notes than one flush sends: the rest is kept in its order, and goes with the next.
  clean("6 more than one flush sends");
  for (int i = 1; i <= 25; ++i) note(i);
  flush();
  CHECK(notecard.sent.size() == 20 &&
        contents(LOG) == line(21) + line(22) + line(23) + line(24) + line(25));
  flush();
  CHECK(notecard.sent.size() == 25 && sentOnce(1) && sentOnce(20) && sentOnce(21) && sentOnce(25));
  CHECK(files(NONE, NONE));
  // ... a note as long as a note can be is kept and sent like the others.
  clean("6 a note as long as can be");
  const std::string longNote = "daily.qo\t0\t{\"p\":\"" + std::string(2000, 'y') + "\"}\n";
  put(LOG, line(1) + longNote + line(2));
  notecard.accept = 1;
  flush();
  CHECK(files(longNote + line(2), NONE));
  notecard.accept = 100;
  flush();
  CHECK(notecard.sent.size() == 3 && notecard.sent[1].compare(0, 9, "daily.qo ") == 0 &&
        files(NONE, NONE));

  // 7. The wait. A pass of the flush that could not take the notes it sent out of the buffer
  //    leaves them to go out again with the next pass. So that a fault that stays does not send
  //    them again at every publish, the flush then waits: NOTE_FLUSH_RETRY_MS after the first such
  //    pass, twice as long after each one that follows, NOTE_FLUSH_RETRY_MAX_MS at most.
  CHECK(NOTE_FLUSH_RETRY_MS == 5UL * 60UL * 1000UL);              // 5 minutes
  CHECK(NOTE_FLUSH_RETRY_MAX_MS == 24UL * 60UL * 60UL * 1000UL);  // 24 hours
  clean("7 the wait after a rewrite that failed");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 1;
  gTmpCloseFails = true;
  flush();
  CHECK(order() == "1" && files(line(1) + line(2) + line(3), NONE));
  CHECK(printed(nextFlushIn(NOTE_FLUSH_RETRY_MS)));
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  // ... until it is over, a flush sends nothing and asks the file system nothing,
  {
    const int callsBefore = gFileCalls;
    flush();
    later(NOTE_FLUSH_RETRY_MS - 1);
    flush();
    CHECK(order() == "1" && gFileCalls == callsBefore);
  }
  // ... a note is buffered meanwhile as ever,
  note(4);
  CHECK(files(line(1) + line(2) + line(3) + "\n" + line(4), NONE));
  // ... and when it is over the notes go out, the one that went before a second time.
  later(1);
  flush();
  CHECK(order() == "1 1 2 3 4" && files(NONE, NONE));
  // That pass took its notes out of the buffer, which ends the wait: the next one is made at once.
  note(5);
  flush();
  CHECK(order() == "1 1 2 3 4 5" && files(NONE, NONE));

  // ... each further pass that leaves its notes in the buffer doubles the wait, up to the longest,
  // and a pass is made when the wait is over and not a millisecond before. Here every rewrite is
  // whole and cannot take the buffer's place, and the Notecard takes one note a pass.
  clean("7 the wait doubles");
  for (int i = 1; i <= 3; ++i) note(i);
  gRenamesFail = true;
  notecard.accept = 1;
  flush();
  CHECK(order() == "1" && printed("note buffer rename failed"));
  CHECK(printed(nextFlushIn(NOTE_FLUSH_RETRY_MS)));
  {
    unsigned long wait = NOTE_FLUSH_RETRY_MS;
    bool onTime = true;
    for (int pass = 2; pass <= passesUntilLongestWait() + 3; ++pass) {
      gLogReads = 0;
      later(wait - 1);
      flush();
      if (gLogReads != 0) {
        fprintf(stderr, "  pass %d was made before its wait of %lu ms was over\n", pass, wait);
        onTime = false;
      }
      later(1);
      notecard.accept = 1;
      Serial.printed.clear();
      flush();
      const unsigned long waited = wait;
      wait = nextWait(wait);
      if (gLogReads != 1 || !printed(nextFlushIn(wait))) {
        fprintf(stderr, "  pass %d after a wait of %lu ms: %d passes, printed [%s]\n", pass, waited,
                gLogReads, Serial.printed.c_str());
        onTime = false;
      }
    }
    CHECK(onTime);
    CHECK(wait == NOTE_FLUSH_RETRY_MAX_MS);  // it was reached, and three passes stayed at it
    CHECK(sentTimes(1) == passesUntilLongestWait() + 3 &&
          (int)notecard.sent.size() == passesUntilLongestWait() + 3);
    CHECK(files(line(1) + line(2) + line(3), line(2) + line(3)));
    // ... nothing was lost meanwhile: once the rename works, the pass after the wait takes the
    // notes out of the buffer.
    gRenamesFail = false;
    notecard.accept = 1000000;
    later(wait);
    flush();
    CHECK(sentOnce(2) && sentOnce(3) && files(NONE, NONE));
    // A rewrite that is whole lacks no note, however long the wait has grown: nothing was given up.
    CHECK(!printed("given up"));
  }

  // ... a pass that works ends the doubling too: the next pass that fails waits the first wait.
  clean("7 a pass that works ends the wait");
  for (int i = 1; i <= 4; ++i) note(i);
  gRenamesFail = true;
  notecard.accept = 1;
  flush();
  later(NOTE_FLUSH_RETRY_MS);
  notecard.accept = 1;
  flush();
  CHECK(order() == "1 1" && printed(nextFlushIn(2 * NOTE_FLUSH_RETRY_MS)));
  gRenamesFail = false;
  later(2 * NOTE_FLUSH_RETRY_MS);
  notecard.accept = 1;
  flush();  // the rewrite takes the buffer's place: the notes this pass sent are out of it
  CHECK(order() == "1 1 1" && files(line(2) + line(3) + line(4), NONE));
  notecard.accept = 1;
  flush();  // at once
  CHECK(order() == "1 1 1 2" && files(line(3) + line(4), NONE));
  Serial.printed.clear();
  gRenamesFail = true;
  notecard.accept = 1;
  flush();
  CHECK(order() == "1 1 1 2 3");
  CHECK(printed(nextFlushIn(NOTE_FLUSH_RETRY_MS)) && !printed(nextFlushIn(2 * NOTE_FLUSH_RETRY_MS)));

  // ... a buffer that was all sent and cannot be removed is such a pass as well.
  clean("7 a buffer that cannot be removed");
  note(1);
  note(2);
  gRemovesFail = true;
  flush();
  CHECK(order() == "1 2" && files(line(1) + line(2), ""));
  CHECK(printed(nextFlushIn(NOTE_FLUSH_RETRY_MS)));
  gRemovesFail = false;
  flush();
  CHECK(order() == "1 2");
  later(NOTE_FLUSH_RETRY_MS);
  flush();
  CHECK(order() == "1 2 1 2" && files(NONE, NONE));
  // ... but not a buffer that was all sent and is gone, also where the .tmp that the pass wrote
  // cannot be removed after it: the buffer goes first, and the pass has taken its notes out once
  // it is gone. The .tmp stays, with nothing in it, and no wait begins.
  clean("7 all sent, the .tmp cannot be removed");
  note(1);
  note(2);
  gTmpRemovesFail = 1;
  flush();
  CHECK(order() == "1 2" && files(NONE, "") && gTmpRemoves == 1);
  CHECK(!printed("next flush"));
  note(3);
  flush();  // at once
  CHECK(order() == "1 2 3" && files(NONE, NONE));

  // ... the wait is counted from the pass that failed, across the wrap of millis().
  clean("7 the wait across the wrap of millis()");
  hostMillis = ~0UL - 1000UL;
  note(1);
  note(2);
  notecard.accept = 1;
  gTmpCloseFails = true;
  flush();
  CHECK(order() == "1");
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  later(500);
  CHECK(millis() > ~0UL - 1000UL);  // not yet wrapped: the end of the wait, as a sum, already has
  flush();
  CHECK(order() == "1");
  later(1500);
  CHECK(millis() < 1000UL);  // the clock has wrapped
  flush();
  later(NOTE_FLUSH_RETRY_MS - 2001);
  flush();
  CHECK(order() == "1");
  later(1);
  flush();
  CHECK(order() == "1 1 2" && files(NONE, NONE));

  // A read or a write that keeps failing does not hold the notes for ever. Once the wait has grown
  // to its longest, a rewrite that lacks notes takes the buffer's place, as every rewrite did
  // before there was a wait, and the notes that it lacks go with it. Here the buffer is never read
  // past its first note: the passes keep it until the wait is at its longest, and the next one
  // gives it up.
  clean("7 a buffer that is never read to its end");
  for (int i = 1; i <= 3; ++i) note(i);
  {
    unsigned long wait = 0;
    int passes = 0;
    bool saidEarly = false;
    while (passes < 100) {
      gLogReadsFailAfter = 1;  // the first note is read, the next read fails
      flush();
      ++passes;
      if (contents(LOG) != line(1) + line(2) + line(3)) break;
      saidEarly = saidEarly || printed("given up");
      wait = nextWait(wait);
      later(wait);
    }
    CHECK(passes == passesUntilLongestWait() + 1);
    CHECK(passes == 11);  // with 5 minutes and 24 hours: after 2 days and 18 hours
    CHECK(sentTimes(1) == passes && (int)notecard.sent.size() == passes);
    CHECK(files(NONE, NONE));
    // ... the serial log says so, at that pass and at none before.
    CHECK(printed("the notes it lacks are given up") && !saidEarly);
    // ... and nothing is left of the wait: the next note is sent at once.
    gLogReadsFailAfter = -1;
    note(9);
    flush();
    CHECK(sentOnce(9) && files(NONE, NONE));
  }
  // ... and here no rewrite can be written, and the Notecard takes one note a pass: at the longest
  // wait the rewrite that took nothing is put in the buffer's place.
  clean("7 a rewrite that can never be written");
  for (int i = 1; i <= 3; ++i) note(i);
  gTmpWritesFail = true;
  {
    unsigned long wait = 0;
    int passes = 0;
    while (passes < 100) {
      notecard.accept = 1;
      flush();
      ++passes;
      if (contents(LOG) != line(1) + line(2) + line(3)) break;
      wait = nextWait(wait);
      later(wait);
    }
    CHECK(passes == passesUntilLongestWait() + 1);
    CHECK(sentTimes(1) == passes && (int)notecard.sent.size() == passes);
    CHECK(files("", NONE) && printed("the notes it lacks are given up"));
    // ... the next flush, made at once, finds nothing in the buffer and removes it.
    gTmpWritesFail = false;
    flush();
    CHECK((int)notecard.sent.size() == passes && files(NONE, NONE));
  }

  // ... the same where it is the rewrite's close that says no at every pass: the flash then has
  // nothing of the rewrite, and at the longest wait that takes the buffer's place.
  clean("7 a rewrite that can never be closed");
  for (int i = 1; i <= 3; ++i) note(i);
  gTmpCloseFails = true;
  {
    unsigned long wait = 0;
    int passes = 0;
    while (passes < 100) {
      notecard.accept = 1;
      flush();
      ++passes;
      if (contents(LOG) != line(1) + line(2) + line(3)) break;
      wait = nextWait(wait);
      later(wait);
    }
    CHECK(passes == passesUntilLongestWait() + 1);
    CHECK(files("", NONE) && printed("the notes it lacks are given up"));
  }
  // ... but not while the look at the folder that follows a failed close fails too (see 10): such
  // a pass changes nothing, however long the wait has grown, and gives nothing up.
  clean("7 a rewrite that can never be closed, and no look after it");
  for (int i = 1; i <= 3; ++i) note(i);
  gTmpCloseFails = true;
  gLookAfterCloseFails = true;
  {
    unsigned long wait = 0;
    for (int pass = 1; pass <= passesUntilLongestWait() + 3; ++pass) {
      notecard.accept = 1;
      gStatFails.clear();  // the pass's own first looks go through
      flush();
      wait = nextWait(wait);
      later(wait);
    }
    CHECK(wait == NOTE_FLUSH_RETRY_MAX_MS);
    CHECK(sentTimes(1) == passesUntilLongestWait() + 3);
    CHECK(files(line(1) + line(2) + line(3), "") && gRenames == 0 && gRemoves == 0 &&
          !printed("given up"));
    // Once that look goes through, the pass at the longest wait gives the buffer up.
    gLookAfterCloseFails = false;
    gStatFails.clear();
    notecard.accept = 1;
    flush();
    CHECK(files("", NONE) && printed("the notes it lacks are given up"));
  }

  // The give-up is said once it is done, and not before. At the longest wait a rename that fails
  // leaves the buffer whole: nothing is said of a give-up, and the pass after it, whose rename
  // works, says it.
  clean("7 a give-up whose rename fails");
  for (int i = 1; i <= 3; ++i) note(i);
  gTmpWritesFail = true;
  {
    unsigned long wait = 0;
    for (int pass = 1; pass <= passesUntilLongestWait(); ++pass) {
      notecard.accept = 1;
      flush();
      wait = nextWait(wait);
      later(wait);
    }
    CHECK(wait == NOTE_FLUSH_RETRY_MAX_MS && files(line(1) + line(2) + line(3), NONE) &&
          !printed("given up"));
    Serial.printed.clear();
    gRenamesFail = true;
    gRenames = 0;
    notecard.accept = 1;
    flush();
    CHECK(gRenames == 1 && files(line(1) + line(2) + line(3), "") &&
          printed("note buffer rename failed") && !printed("given up"));
    CHECK(printed(nextFlushIn(NOTE_FLUSH_RETRY_MAX_MS)));
    // ... the wait stays at its longest, and the next pass gives the notes up and says so.
    gRenamesFail = false;
    later(NOTE_FLUSH_RETRY_MAX_MS - 1);
    flush();
    CHECK(files(line(1) + line(2) + line(3), "") && !printed("given up"));
    later(1);
    notecard.accept = 1;
    flush();
    CHECK(files("", NONE) && printed("the notes it lacks are given up"));
  }
  // ... the same where the give-up is a removal: every note that was read went out, so there is
  // no rewrite to put in the buffer's place, and the notes behind the place that does not read go
  // with the buffer.
  clean("7 a give-up whose removal fails");
  for (int i = 1; i <= 3; ++i) note(i);
  {
    unsigned long wait = 0;
    for (int pass = 1; pass <= passesUntilLongestWait(); ++pass) {
      gLogReadsFailAfter = 1;
      flush();
      wait = nextWait(wait);
      later(wait);
    }
    CHECK(wait == NOTE_FLUSH_RETRY_MAX_MS && files(line(1) + line(2) + line(3), NONE) &&
          !printed("given up"));
    Serial.printed.clear();
    gRemovesFail = true;
    gLogReadsFailAfter = 1;
    flush();
    CHECK(files(line(1) + line(2) + line(3), "") && !printed("given up"));
    CHECK(printed(nextFlushIn(NOTE_FLUSH_RETRY_MAX_MS)));
    gRemovesFail = false;
    later(NOTE_FLUSH_RETRY_MAX_MS);
    gLogReadsFailAfter = 1;
    flush();
    CHECK(files(NONE, NONE) && printed("the notes it lacks are given up"));
  }
  // The wait tells how long the passes have left their notes in the buffer, not why. After
  // renames that failed until the wait was at its longest (every rewrite whole), the first
  // rewrite that lacks notes is taken too: one read that fails then costs the notes behind it.
  clean("7 a first failed read at the longest wait");
  threeNotesAtTheLongestWait();
  notecard.accept = 1000000;
  gLogReadsFailAfter = 1;
  flush();
  CHECK(order() == "1" && files(NONE, NONE) && printed("the notes it lacks are given up"));
  CHECK(gNoteFlushHoldMs == 0);  // the wait ends with the give-up
  // ... with the first note kept in the rewrite (the Notecard takes none), the rewrite takes the
  // buffer's place without the notes that were not read.
  clean("7 a first failed read at the longest wait, with a note in the rewrite");
  threeNotesAtTheLongestWait();
  notecard.accept = 0;
  gLogReadsFailAfter = 1;
  flush();
  CHECK(files(line(1), NONE) && printed("the notes it lacks are given up"));
  CHECK(gNoteFlushHoldMs == 0);  // the note that was kept does not wait a day more
  // ... the close of a rewrite that nothing was written to fails: the look after it goes
  // through, and the give-up is the same.
  clean("7 a failed read at the longest wait, and the rewrite's close fails");
  threeNotesAtTheLongestWait();
  notecard.accept = 1000000;
  gLogReadsFailAfter = 1;
  gTmpCloseFails = true;
  gStats = 0;
  flush();
  CHECK(order() == "1" && files(NONE, NONE) && printed("the notes it lacks are given up"));
  CHECK(gStatsAtRewriteClose == 2 && gStats == 3);
  CHECK(gNoteFlushHoldMs == 0);
  // Nothing is given up without a look that went through, at the longest wait as before it: where
  // the look after the close fails, the buffer stays with every note in it,
  clean("7 a failed read at the longest wait, and the look after the close fails");
  threeNotesAtTheLongestWait();
  notecard.accept = 1000000;
  gLogReadsFailAfter = 1;
  gLookAfterReadFails = true;
  gStatFailsTimes = 1;
  gStats = 0;
  {
    const int removesBefore = gRemoves;
    flush();
    CHECK(order() == "1" && files(line(1) + line(2) + line(3), "") && gRemoves == removesBefore);
    CHECK(!printed("given up") && printed("buffer kept"));
    CHECK(gStatsAtRewriteClose == 2 && gStats == 3);
    // The wait stays at its longest: the next pass is the give-up, if its looks go through.
    CHECK(gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MAX_MS);
    // And it begins anew with this pass: a flush made at once makes no file call.
    const int callsBefore = gFileCalls;
    flush();
    CHECK(gFileCalls == callsBefore);
  }
  // ... also after a close that failed (the .tmp is then the older rewrite still).
  clean("7 a failed read at the longest wait, the rewrite's close fails, and the look after it");
  threeNotesAtTheLongestWait();
  notecard.accept = 1000000;
  gLogReadsFailAfter = 1;
  gTmpCloseFails = true;
  gLookAfterCloseFails = true;
  gStats = 0;
  {
    const int removesBefore = gRemoves;
    const std::string all = line(1) + line(2) + line(3);
    flush();
    CHECK(order() == "1" && files(all, all) && gRemoves == removesBefore);
    CHECK(!printed("given up") && printed("buffer kept"));
    CHECK(gStatsAtRewriteClose == 2 && gStats == 3);
    CHECK(gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MAX_MS);
    const int callsBefore = gFileCalls;
    flush();
    CHECK(gFileCalls == callsBefore);  // the wait began anew here as well
  }
  gStatFails.clear();
  // A whole rewrite is no give-up at any wait: it takes the buffer's place, and nothing is said.
  clean("7 a whole rewrite at the longest wait");
  threeNotesAtTheLongestWait();
  notecard.accept = 0;
  Serial.printed.clear();
  {
    const int renamesBefore = gRenames;
    flush();
    CHECK(notecard.sent.empty() && files(line(1) + line(2) + line(3), NONE) &&
          gRenames == renamesBefore + 1);
    CHECK(!printed("given up") && !printed("buffer kept") && !printed("next flush"));
  }

  // The wait holds back the flushes that a publish and the Notecard's return make, and neither
  // comes again by itself when it is over: loop() then makes the pass (flushBufferedNotesAfterWait()),
  // or a client that publishes nothing for a long time keeps the notes.
  clean("7 loop() makes the pass when the wait is over");
  for (int i = 1; i <= 3; ++i) note(i);
  {
    // With no wait, loop() makes no pass before the retry for the notes is due (see 12), and asks
    // the file system nothing: a publish flushes them.
    const int callsBefore = gFileCalls;
    loopPass();
    CHECK(notecard.sent.empty() && gFileCalls == callsBefore);
  }
  notecard.accept = 1;
  gTmpCloseFails = true;
  flush();
  CHECK(order() == "1" && printed(nextFlushIn(NOTE_FLUSH_RETRY_MS)));
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  {
    // ... nor while the wait is not over,
    const int callsBefore = gFileCalls;
    loopPass();
    later(NOTE_FLUSH_RETRY_MS - 1);
    loopPass();
    CHECK(order() == "1" && gFileCalls == callsBefore);
  }
  // ... and when it is over the notes go out, with no publish,
  later(1);
  loopPass();
  CHECK(order() == "1 1 2 3" && files(NONE, NONE) && gNoteFlushHoldMs == 0);
  {
    // ... once: that pass ended the wait and sent every note, and the next pass of loop() makes
    // none (the retry for a note buffered now is not due yet).
    note(4);
    const int callsBefore = gFileCalls;
    loopPass();
    CHECK(order() == "1 1 2 3" && gFileCalls == callsBefore);
    flush();
    CHECK(order() == "1 1 2 3 4" && files(NONE, NONE));
  }

  // ... a pass of loop()'s that leaves its notes in the buffer again doubles the wait, as any does.
  clean("7 loop()'s pass fails again");
  note(1);
  note(2);
  notecard.accept = 1;
  gTmpCloseFails = true;
  flush();
  later(NOTE_FLUSH_RETRY_MS);
  notecard.accept = 1;
  loopPass();
  CHECK(order() == "1 1" && gNoteFlushHoldMs == 2 * NOTE_FLUSH_RETRY_MS &&
        printed(nextFlushIn(2 * NOTE_FLUSH_RETRY_MS)));
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  later(2 * NOTE_FLUSH_RETRY_MS - 1);
  loopPass();
  CHECK(order() == "1 1");
  later(1);
  loopPass();
  CHECK(order() == "1 1 1 2" && files(NONE, NONE));

  // ... without the Notecard loop() makes no pass, and the wait does not begin again: the pass is
  // made as soon as it is back, by the flush that its return makes or by loop().
  clean("7 the wait is over, and the Notecard is away");
  note(1);
  note(2);
  notecard.accept = 1;
  gTmpCloseFails = true;
  flush();
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  later(NOTE_FLUSH_RETRY_MS);
  gNotecardAvailable = false;
  {
    const int callsBefore = gFileCalls;
    loopPass();
    later(3 * NOTE_FLUSH_RETRY_MS);
    loopPass();
    CHECK(order() == "1" && gFileCalls == callsBefore && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS);
  }
  gNotecardAvailable = true;
  loopPass();
  CHECK(order() == "1 1 2" && files(NONE, NONE));
  clean("7 the wait is over, and the Notecard comes back");
  note(1);
  notecard.accept = 0;
  gTmpCloseFails = true;
  flush();
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  later(NOTE_FLUSH_RETRY_MS);
  gNotecardAvailable = false;
  loopPass();
  later(NOTE_FLUSH_RETRY_MS);
  gNotecardAvailable = true;
  flush();  // the flush that the Notecard's return makes
  CHECK(order() == "1" && files(NONE, NONE));

  // ... where no pass could start, the wait begins again, as long as before: loop() does not try
  // at each of its passes. Here the buffer does not open,
  clean("7 the wait is over, and the buffer does not open");
  note(1);
  note(2);
  notecard.accept = 1;
  gTmpCloseFails = true;
  flush();
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  later(NOTE_FLUSH_RETRY_MS);
  gFopenFails = P_LOG;
  loopPass();
  CHECK(order() == "1" && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS && !printed(nextFlushIn(2 * NOTE_FLUSH_RETRY_MS)));
  gFopenFails.clear();
  {
    const int callsBefore = gFileCalls;
    later(NOTE_FLUSH_RETRY_MS - 1);
    loopPass();
    CHECK(order() == "1" && gFileCalls == callsBefore);
  }
  later(1);
  loopPass();
  CHECK(order() == "1 1 2" && files(NONE, NONE));
  // ... and here the look at the buffer before the pass fails, twice (see
  // tankalarm_posix_put_tmp_in_place()).
  clean("7 the wait is over, and the look at the buffer fails");
  note(1);
  note(2);
  notecard.accept = 1;
  gTmpCloseFails = true;
  flush();
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  later(NOTE_FLUSH_RETRY_MS);
  gStatFails = P_LOG;
  gStatFailsTimes = 2;
  loopPass();
  CHECK(order() == "1" && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS && gStatFails.empty());
  {
    const int callsBefore = gFileCalls;
    later(NOTE_FLUSH_RETRY_MS - 1);
    loopPass();
    CHECK(order() == "1" && gFileCalls == callsBefore);
  }
  later(1);
  loopPass();
  CHECK(order() == "1 1 2" && files(NONE, NONE));
  // ... and here the rewrite does not open.
  clean("7 the wait is over, and the rewrite does not open");
  note(1);
  note(2);
  notecard.accept = 1;
  gTmpCloseFails = true;
  flush();
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  later(NOTE_FLUSH_RETRY_MS);
  gFopenFails = P_TMP;
  loopPass();
  gFopenFails.clear();
  CHECK(order() == "1" && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS && !printed(nextFlushIn(2 * NOTE_FLUSH_RETRY_MS)));
  {
    const int callsBefore = gFileCalls;
    later(NOTE_FLUSH_RETRY_MS - 1);
    loopPass();
    CHECK(order() == "1" && gFileCalls == callsBefore);
  }
  later(1);
  loopPass();
  CHECK(order() == "1 1 2" && files(NONE, NONE));

  // Where no buffer is left, the pass that finds none ends the wait: a note that is buffered later
  // is not held back by it, and loop() asks nothing more. Here a pass sent every note, and its
  // removal of the buffer took effect and then said no: the wait was set with no buffer left. It
  // is so with the folder shown one change earlier after that removal, and for the pass at the
  // longest wait that gives the notes it could not read up.
  for (int olderView = 0; olderView <= 1; ++olderView) {
    clean(olderView ? "7 no buffer is left, and the folder is shown one change earlier" : "7 no buffer is left");
    note(1);
    note(2);
    gLogRemoveTakesEffectThenFails = true;
    gLogRemoveOlderView = (olderView != 0);
    flush();
    gLogRemoveTakesEffectThenFails = false;
    CHECK(order() == "1 2" && !exists(LOG) && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS);
    later(NOTE_FLUSH_RETRY_MS);
    loopPass();
    CHECK(order() == "1 2" && !exists(LOG) && gNoteFlushHoldMs == 0);
    {
      const int callsBefore = gFileCalls;
      later(NOTE_FLUSH_RETRY_MS);
      loopPass();
      CHECK(gFileCalls == callsBefore);
    }
    // A note buffered while the Notecard is away goes out at its return.
    gNotecardAvailable = false;
    note(3);
    gNotecardAvailable = true;
    flush();
    CHECK(order() == "1 2 3" && files(NONE, NONE));
  }
  clean("7 no buffer is left after the pass at the longest wait");
  threeNotesAtTheLongestWait();
  notecard.accept = 1000000;
  gLogReadsFailAfter = 1;
  gLogRemoveTakesEffectThenFails = true;
  flush();
  gLogRemoveTakesEffectThenFails = false;
  gLogReadsFailAfter = -1;
  CHECK(order() == "1" && !exists(LOG) && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MAX_MS);
  later(NOTE_FLUSH_RETRY_MAX_MS);
  loopPass();
  CHECK(gNoteFlushHoldMs == 0);
  later(60UL * 60UL * 1000UL);
  gNotecardAvailable = false;
  note(7);
  gNotecardAvailable = true;
  flush();
  CHECK(order() == "1 7" && files(NONE, NONE));

  // loop()'s pass counts the wait across the wrap of millis() as well: here the wait was over just
  // before the wrap, and the Notecard came back after it, by a way that makes no flush of its own.
  clean("7 loop()'s pass after the wrap of millis(), the wait over before it");
  note(1);
  note(2);
  hostMillis = ~0UL - 2 * NOTE_FLUSH_RETRY_MS;
  notecard.accept = 1;
  gTmpCloseFails = true;
  flush();
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  gNotecardAvailable = false;
  later(3 * NOTE_FLUSH_RETRY_MS);
  CHECK(millis() < NOTE_FLUSH_RETRY_MS);  // the clock has wrapped
  gNotecardAvailable = true;
  loopPass();
  CHECK(order() == "1 1 2" && files(NONE, NONE));
  // ... and where that pass could not start, the wait starts again across the wrap as well.
  clean("7 loop()'s pass after the wrap of millis(), and the buffer does not open");
  note(1);
  note(2);
  hostMillis = ~0UL - 2 * NOTE_FLUSH_RETRY_MS;
  notecard.accept = 1;
  gTmpCloseFails = true;
  flush();
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  gNotecardAvailable = false;
  later(3 * NOTE_FLUSH_RETRY_MS);
  gNotecardAvailable = true;
  gFopenFails = P_LOG;
  loopPass();
  gFopenFails.clear();
  {
    const int callsBefore = gFileCalls;
    later(NOTE_FLUSH_RETRY_MS - 1);
    loopPass();
    CHECK(order() == "1" && gFileCalls == callsBefore);
  }
  later(1);
  loopPass();
  CHECK(order() == "1 1 2" && files(NONE, NONE));

  // 8. A .tmp with nothing in it is no copy of the buffer (a flush that sent everything was cut
  //    short between its two removals, or a rewrite was cut short before its .tmp was closed): no
  //    buffer is made of it, and it holds nothing back.
  clean("8 an empty .tmp, a start");
  put(TMP, "");
  start();
  CHECK(files(NONE, NONE) && gRenames == 0 && gTmpRemoves == 1 && printed("removed empty"));
  clean("8 an empty .tmp, a flush");
  put(TMP, "");
  flush();
  CHECK(files(NONE, "") && gRenames == 0 && notecard.sent.empty() && gRewriteOpens == 0);
  // ... also while renames fail: a note starts the buffer beside it, and is sent.
  gRenamesFail = true;
  note(1);
  CHECK(files(line(1), "") && !printed("dropping payload"));
  gRenamesFail = false;
  flush();
  CHECK(order() == "1" && files(NONE, NONE) && gRenames == 0);
  // ... that it is empty is what stat() says of its size. It is not opened to find out (the
  // watch in h_fopen() says so for every case here): one that would not open is told just the
  // same, the empty one and the one that holds the buffer.
  clean("8 a .tmp that would not open");
  put(TMP, "");
  gFopenFails = P_TMP;
  note(1);
  CHECK(files(line(1), "") && gRenames == 0);
  clean("8 a .tmp that would not open, with notes in it");
  put(TMP, line(1));
  gFopenFails = P_TMP;
  note(2);
  CHECK(files(line(1) + line(2), NONE) && gRenames == 1);

  // 9. The firmware marker, the config and the solar state are recovered at the start as well.
  clean("9 the other files at a start");
  put(gDir + "/fw_marker.json.tmp", "{\"seq\":7}");
  start();
  CHECK(contents(gDir + "/fw_marker.json") == "{\"seq\":7}" && !exists(gDir + "/fw_marker.json.tmp"));
  put(gDir + "/fw_marker.json.tmp", "{\"seq\":8}");
  start();
  CHECK(contents(gDir + "/fw_marker.json") == "{\"seq\":7}" && !exists(gDir + "/fw_marker.json.tmp"));
  remove((gDir + "/fw_marker.json").c_str());
  put(gDir + "/fw_marker.json.tmp", "");
  start();
  CHECK(!exists(gDir + "/fw_marker.json") && !exists(gDir + "/fw_marker.json.tmp"));
  put(gDir + "/client_config.json.tmp", "{\"site\":\"A\"}");
  start();
  CHECK(contents(gDir + "/client_config.json") == "{\"site\":\"A\"}" &&
        !exists(gDir + "/client_config.json.tmp"));
  put(gDir + "/client_config.json.tmp", "{\"site\":\"B\"}");
  start();
  CHECK(contents(gDir + "/client_config.json") == "{\"site\":\"A\"}" &&
        !exists(gDir + "/client_config.json.tmp"));
  put(gDir + "/solar_state.json.tmp", "{\"bootCount\":1}");
  start();
  CHECK(contents(gDir + "/solar_state.json") == "{\"bootCount\":1}" &&
        !exists(gDir + "/solar_state.json.tmp"));
  put(gDir + "/solar_state.json.tmp", "{\"bootCount\":2}");
  start();
  CHECK(contents(gDir + "/solar_state.json") == "{\"bootCount\":1}" &&
        !exists(gDir + "/solar_state.json.tmp"));
  remove((gDir + "/solar_state.json").c_str());
  put(gDir + "/solar_state.json.tmp", "");
  start();
  CHECK(!exists(gDir + "/solar_state.json") && !exists(gDir + "/solar_state.json.tmp"));

  // 10. A flush whose rewrite did not take the notes that were not sent. In the buffer's place
  //     it would lose them: the buffer stays as it is, and a later flush sends them.
  clean("10 the rewrite's close fails");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 1;
  gTmpCloseFails = true;  // the close says no: what was written did not reach the flash
  flush();
  CHECK(order() == "1");
  CHECK(files(line(1) + line(2) + line(3), NONE) && gRenames == 0);
  CHECK(printed("buffer kept"));
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  later(NOTE_FLUSH_RETRY_MS);
  flush();
  CHECK(order() == "1 1 2 3");  // the first went out twice
  CHECK(files(NONE, NONE));
  // ... the same when its writes fail and its close does not,
  clean("10 the rewrite's writes fail");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 1;
  gTmpWritesFail = true;
  gStats = 0;
  flush();
  CHECK(order() == "1" && files(line(1) + line(2) + line(3), NONE) && gRenames == 0 &&
        printed("buffer kept"));
  CHECK(gStats == 3);  // the pass's first two looks, and one before the close: none again after it
  gTmpWritesFail = false;
  notecard.accept = 1000000;
  later(NOTE_FLUSH_RETRY_MS);
  flush();
  CHECK(order() == "1 1 2 3" && files(NONE, NONE));
  // A write of the rewrite can fail on a read of the folder (LittleFS reads the folders when it
  // looks for a free block), and the close after it says nothing, or, once a later write went
  // through, writes the file's entry. So the folder is looked at before that close: the watch on
  // the file calls holds every case here to it. One write that fails, with those after it going
  // through:
  clean("10 one write of the rewrite fails with an I/O error");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 1;
  gTmpWritesFail = true;
  gTmpWritesFailTimes = 1;
  gTmpWriteErrno = EIO;
  flush();
  CHECK(order() == "1" && files(line(1) + line(2) + line(3), NONE) && gRenames == 0 &&
        gTmpRemoves == 1 && printed("buffer kept"));
  // ... where the look before the close fails, the look comes again after it, and the .tmp is
  // removed once that one goes through,
  clean("10 a write of the rewrite fails, and the first look after it");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 1;
  gTmpWritesFail = true;
  gTmpWriteErrno = EIO;
  gLookAfterWriteFails = true;
  gStatFailsTimes = 1;
  flush();
  CHECK(order() == "1" && files(line(1) + line(2) + line(3), NONE) && gRenames == 0 &&
        gTmpRemoves == 1 && printed("buffer kept"));
  // ... and where that one fails too, the pass changes nothing more: the .tmp stays as the close
  // left it, here with nothing in it, and the next pass writes over it.
  clean("10 a write of the rewrite fails, and every look after it");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 1;
  gTmpWritesFail = true;
  gTmpWriteErrno = EIO;
  gLookAfterWriteFails = true;
  flush();
  CHECK(order() == "1" && files(line(1) + line(2) + line(3), "") && gRemoves == 0 && gRenames == 0);
  CHECK(printed("buffer kept") && printed(nextFlushIn(NOTE_FLUSH_RETRY_MS)));
  gTmpWritesFail = false;
  gLookAfterWriteFails = false;
  gStatFails.clear();
  notecard.accept = 1000000;
  later(NOTE_FLUSH_RETRY_MS);
  flush();
  CHECK(order() == "1 1 2 3" && files(NONE, NONE));
  // A write that fails and a close that fails in one pass: the look before the close went
  // through, and one more comes after the close before the .tmp is removed,
  clean("10 the rewrite's writes fail, and its close");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 1;
  gTmpWritesFail = true;
  gTmpWriteErrno = EIO;
  gTmpCloseFails = true;
  gStats = 0;
  flush();
  CHECK(order() == "1" && files(line(1) + line(2) + line(3), NONE) && gTmpRemoves == 1 &&
        gRenames == 0 && printed("buffer kept"));
  CHECK(gStatsAtRewriteClose == 3 && gStats == 4);
  // ... and the .tmp stays where that one fails.
  clean("10 the rewrite's writes fail, its close, and the look after it");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 1;
  gTmpWritesFail = true;
  gTmpWriteErrno = EIO;
  gTmpCloseFails = true;
  gLookAfterCloseFails = true;
  gStats = 0;
  flush();
  CHECK(order() == "1" && files(line(1) + line(2) + line(3), "") && gRemoves == 0 &&
        gRenames == 0 && printed("buffer kept"));
  CHECK(gStatsAtRewriteClose == 3 && gStats == 4);
  gStatFails.clear();
  // ... and when the buffer was not read to its end: the notes after that are in neither file.
  clean("10 the buffer is not read to its end");
  for (int i = 1; i <= 3; ++i) note(i);
  gLogReadsFailAfter = 1;  // the first note is read, the next read fails
  gStats = 0;
  flush();
  CHECK(order() == "1");
  CHECK(files(line(1) + line(2) + line(3), NONE) && gRenames == 0 && printed("buffer kept"));
  // After a read of the buffer that failed, a rewrite that nothing was written to (the note that
  // was read was sent) is closed at once: no look at the folder comes between (one that failed
  // there would have the close write the folder back one change: see h_fclose()). The look comes
  // after the close, once, before the .tmp is removed.
  CHECK(gStatsAtRewriteClose == 2 && gStats == 3 && gTmpRemoves == 1);
  gLogReadsFailAfter = -1;
  later(NOTE_FLUSH_RETRY_MS);
  flush();
  CHECK(order() == "1 1 2 3" && files(NONE, NONE));
  // ... also when every note that was read was sent: the buffer is not removed for it.
  clean("10 the buffer is not read to its end, all sent");
  for (int i = 1; i <= 3; ++i) note(i);
  gLogReadsFailAfter = 2;
  notecard.accept = 100;
  flush();
  CHECK(order() == "1 2" && files(line(1) + line(2) + line(3), NONE) && printed("buffer kept"));
  // ... where the look after that close fails, the pass changes nothing more: the .tmp stays, here
  // with nothing in it, beside the buffer that still holds every note. One look that fails is
  // enough for that: the folder is not asked a second time.
  clean("10 the buffer is not read to its end, and the look after the close fails once");
  for (int i = 1; i <= 3; ++i) note(i);
  gLogReadsFailAfter = 1;
  gLookAfterReadFails = true;
  gStatFailsTimes = 1;
  gStats = 0;
  flush();
  CHECK(order() == "1" && files(line(1) + line(2) + line(3), "") && gRemoves == 0 &&
        gRenames == 0 && printed("buffer kept"));
  CHECK(gStatsAtRewriteClose == 2 && gStats == 3 && gStatFails.empty());
  // A rewrite that holds notes (the note that was read was refused, and written to it) is closed
  // after a look at the folder: its close writes the notes out first, and the look takes the next
  // read that fails, which would otherwise fall into that write (see h_fclose()). Where the look
  // and the close go through, the .tmp is removed with no second look.
  clean("10 the buffer is not read to its end, with a note in the rewrite");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 0;  // the note that is read is kept: the rewrite holds it
  gLogReadsFailAfter = 1;
  gStats = 0;
  flush();
  CHECK(notecard.sent.empty() && files(line(1) + line(2) + line(3), NONE) && gTmpRemoves == 1 &&
        gRenames == 0 && printed("buffer kept"));
  CHECK(gStatsAtRewriteClose == 3 && gStats == 3);
  // ... where that look fails, the rewrite is closed all the same, and the folder is looked at
  // again before the .tmp is removed,
  clean("10 the buffer is not read to its end, with a note in the rewrite, and the look fails once");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 0;
  gLogReadsFailAfter = 1;
  gLookAfterReadFails = true;
  gStatFailsTimes = 1;
  gStats = 0;
  flush();
  CHECK(notecard.sent.empty() && files(line(1) + line(2) + line(3), NONE) && gTmpRemoves == 1 &&
        gRenames == 0 && printed("buffer kept"));
  CHECK(gStatsAtRewriteClose == 3 && gStats == 4 && gStatFails.empty());
  // ... and where that one fails too, the pass changes nothing more: the .tmp stays, with the note
  // the rewrite took, beside the buffer that still holds them all. The next pass writes over it.
  clean("10 the buffer is not read to its end, and every look after it fails");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 0;
  gLogReadsFailAfter = 1;
  gLookAfterReadFails = true;
  flush();
  CHECK(notecard.sent.empty() && files(line(1) + line(2) + line(3), line(1)) && gRemoves == 0 &&
        gRenames == 0 && printed("buffer kept"));
  gLogReadsFailAfter = -1;
  gLookAfterReadFails = false;
  gStatFails.clear();
  notecard.accept = 1000000;
  later(NOTE_FLUSH_RETRY_MS);
  flush();
  CHECK(order() == "1 2 3" && files(NONE, NONE));
  // ... a close of the rewrite that fails after such a read is followed by a look of its own, and
  // the .tmp is removed once that one went through,
  clean("10 the buffer is not read to its end, and the rewrite's close fails");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 0;
  gLogReadsFailAfter = 1;
  gTmpCloseFails = true;
  gStats = 0;
  flush();
  CHECK(notecard.sent.empty() && files(line(1) + line(2) + line(3), NONE) && gTmpRemoves == 1 &&
        gRenames == 0 && printed("buffer kept"));
  CHECK(gStatsAtRewriteClose == 3 && gStats == 4);
  // (the same with nothing written to the rewrite: closed first, then the look)
  clean("10 the buffer is not read to its end, nothing in the rewrite, and its close fails");
  for (int i = 1; i <= 3; ++i) note(i);
  gLogReadsFailAfter = 1;
  gTmpCloseFails = true;
  gStats = 0;
  flush();
  CHECK(order() == "1" && files(line(1) + line(2) + line(3), NONE) && gTmpRemoves == 1 &&
        gRenames == 0 && printed("buffer kept"));
  CHECK(gStatsAtRewriteClose == 2 && gStats == 3);
  // ... or stays where that look fails too.
  clean("10 the buffer is not read to its end, the rewrite's close fails, and the look after it");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 0;
  gLogReadsFailAfter = 1;
  gTmpCloseFails = true;
  gLookAfterCloseFails = true;
  flush();
  CHECK(notecard.sent.empty() && files(line(1) + line(2) + line(3), "") && gRemoves == 0 &&
        gRenames == 0 && printed("buffer kept"));
  gStatFails.clear();
  // (the same with nothing written to the rewrite: its close, the one look after it, and no more)
  clean("10 the buffer is not read to its end, nothing in the rewrite, its close fails, and the look after it");
  for (int i = 1; i <= 3; ++i) note(i);
  gLogReadsFailAfter = 1;
  gTmpCloseFails = true;
  gLookAfterCloseFails = true;
  gStats = 0;
  flush();
  CHECK(order() == "1" && files(line(1) + line(2) + line(3), "") && gRemoves == 0 &&
        gRenames == 0 && printed("buffer kept"));
  CHECK(gStatsAtRewriteClose == 2 && gStats == 3);
  gStatFails.clear();
  // A read that failed and a write that failed in one pass: the look comes before the close, as
  // after any write that failed, and where it and the close go through the .tmp is removed with
  // no second look.
  clean("10 the buffer is not read to its end, and a write of the rewrite fails");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 0;
  gLogReadsFailAfter = 2;
  gTmpWritesFail = true;
  gTmpWriteErrno = EIO;
  gStats = 0;
  flush();
  CHECK(notecard.sent.empty() && files(line(1) + line(2) + line(3), NONE) && gTmpRemoves == 1 &&
        gRenames == 0 && printed("buffer kept"));
  CHECK(gStatsAtRewriteClose == 3 && gStats == 3);
  // ... a read that fails as the Opta's C library has it: fgets() hands on the part of the line
  // it had, which here reads like a whole note, and only ferror() tells. The part is no note: it
  // is not sent, and the buffer is not read again after it.
  clean("10 a read that fails hands on a part of a note");
  for (int i = 1; i <= 3; ++i) note(i);
  gLogReadsFailAfter = 1;
  gLogFailedReadGivesAPart = true;
  flush();
  CHECK(order() == "1");
  CHECK(files(line(1) + line(2) + line(3), NONE) && printed("buffer kept"));
  gLogReadsFailAfter = -1;
  later(NOTE_FLUSH_RETRY_MS);
  flush();
  CHECK(order() == "1 1 2 3" && files(NONE, NONE));
  // ... a read that fails while the rest of a line too long to be a note is passed over ends the
  // pass as well: the notes after that line are not looked for.
  clean("10 a read fails in a line that is too long");
  {
    const std::string buffer =
        line(1) + std::string(NOTE_REPLAY_LINE_MAX + 50, 'z') + "\n" + line(2);
    put(LOG, buffer);
    gLogReadsFailAfter = 12;  // the note, the line's start, ten of the bytes after it
    flush();
    CHECK(order() == "1" && files(buffer, NONE) && printed("buffer kept"));
    gLogReadsFailAfter = -1;
    later(NOTE_FLUSH_RETRY_MS);
    flush();
    CHECK(order() == "1 1 2" && files(NONE, NONE));
  }
  // ... and so does one while the notes past the twenty that a pass sends are copied.
  clean("10 a read fails in the copy of the rest");
  {
    std::string buffer;
    for (int i = 1; i <= 25; ++i) {
      note(i);
      buffer += line(i);
    }
    gLogReadsFailAfter = 22;  // twenty notes sent, two copied
    gLogFailedReadGivesAPart = true;
    flush();
    CHECK(notecard.sent.size() == 20 && files(buffer, NONE) && printed("buffer kept"));
  }
  // ... a rewrite that failed leaves no .tmp that a start could take for the buffer: with an
  // older rewrite still beside the buffer (its rename failed), the .tmp on the flash is that
  // older one once the close fails, and it is removed.
  clean("10 the rewrite's close fails over an older rewrite");
  put(LOG, line(1) + line(2) + line(3));
  put(TMP, line(2) + line(3));
  notecard.accept = 1;
  gTmpCloseFails = true;
  flush();
  CHECK(files(line(1) + line(2) + line(3), NONE) && printed("buffer kept") && gTmpRemoves == 1);
  // ... where that removal fails too, the .tmp stays beside the buffer, where it is a rewrite
  // that never took the buffer's place.
  clean("10 the rewrite's close fails, and its removal");
  put(LOG, line(1) + line(2) + line(3));
  put(TMP, line(2) + line(3));
  notecard.accept = 1;
  gTmpCloseFails = true;
  gTmpRemovesFail = 1;
  flush();
  CHECK(files(line(1) + line(2) + line(3), line(2) + line(3)) && printed("buffer kept"));
  gTmpCloseFails = false;
  notecard.accept = 100;
  later(NOTE_FLUSH_RETRY_MS);
  flush();
  CHECK(order() == "1 1 2 3" && files(NONE, NONE));
  // A call that failed is not followed at once by one that changes the folder: after a close that
  // failed, the folder is looked at first (the watch on the file calls says so for every case
  // here: the .tmp's removal above came after a stat() that went through). Where that look fails
  // too, the pass changes nothing: the .tmp stays as the failed close left it, here with nothing
  // in it, and the next pass writes over it.
  clean("10 the rewrite's close fails, and the look after it");
  for (int i = 1; i <= 3; ++i) note(i);
  notecard.accept = 1;
  gTmpCloseFails = true;
  gLookAfterCloseFails = true;
  flush();
  CHECK(order() == "1" && files(line(1) + line(2) + line(3), "") && gRemoves == 0 && gRenames == 0);
  CHECK(printed("buffer kept") && printed(nextFlushIn(NOTE_FLUSH_RETRY_MS)));
  gTmpCloseFails = false;
  gLookAfterCloseFails = false;
  gStatFails.clear();
  notecard.accept = 1000000;
  later(NOTE_FLUSH_RETRY_MS);
  flush();
  CHECK(order() == "1 1 2 3" && files(NONE, NONE));
  // All sent: the rewrite holds nothing by design, so a close of it that fails loses nothing, and
  // the pass took its notes out of the buffer.
  clean("10 all sent, and the close fails");
  for (int i = 1; i <= 2; ++i) note(i);
  gTmpCloseFails = true;
  flush();
  CHECK(order() == "1 2" && files(NONE, NONE) && !printed("buffer kept") && !printed("next flush"));
  // ... unless the look after that close fails too: the buffer then stays, and its notes go out
  // again with the next pass.
  clean("10 all sent, the close fails, and the look after it");
  for (int i = 1; i <= 2; ++i) note(i);
  gTmpCloseFails = true;
  gLookAfterCloseFails = true;
  flush();
  CHECK(order() == "1 2" && files(line(1) + line(2), "") && gRemoves == 0 && printed("buffer kept"));
  CHECK(printed(nextFlushIn(NOTE_FLUSH_RETRY_MS)));
  gTmpCloseFails = false;
  gLookAfterCloseFails = false;
  gStatFails.clear();
  later(NOTE_FLUSH_RETRY_MS);
  flush();
  CHECK(order() == "1 2 1 2" && files(NONE, NONE));
  // The rewrite cannot be made at all: nothing is sent (a note sent would stay in the buffer), so
  // there is nothing to wait for, and the next flush is made at once.
  clean("10 the rewrite cannot be made");
  for (int i = 1; i <= 2; ++i) note(i);
  gFopenFails = P_TMP;
  flush();
  CHECK(notecard.sent.empty() && files(line(1) + line(2), NONE) && !printed("next flush"));
  gFopenFails.clear();
  flush();
  CHECK(order() == "1 2" && files(NONE, NONE));

  // 11. A prune whose rewrite did not take the notes it keeps: the buffer stays as it is.
  clean("11 a prune's rewrite");
  std::string big;
  for (int i = 0; i < 12; ++i) {
    big += "alarm.qo\t1\t{\"n\":" + std::to_string(i) + ",\"p\":\"" + std::string(1500, 'x') + "\"}\n";
  }
  put(LOG, big);  // more than the buffer may hold
  // A prune reads the buffer from its start, a byte at a time, as far as the first note that stays
  // (on its way it finds the notes that are kept before others: see 11b), and copies the rest in
  // larger reads. The cut falls into the third of these twelve notes of 1526 and 1527 bytes, so
  // the copy's first read is the one after 3 * 1526 of them.
  const int toTheCopy = 3 * 1526;
  gTmpCloseFails = true;
  prune();
  CHECK(files(big, NONE) && gRenames == 0 && printed("Failed to copy note buffer"));
  // ... its .tmp is removed after a look at the folder that went through, as in a flush (10):
  // where that look fails too, the .tmp is left as the failed close left it.
  gLookAfterCloseFails = true;
  gRemoves = 0;
  Serial.printed.clear();
  prune();
  CHECK(files(big, "") && gRemoves == 0 && gRenames == 0 && printed("Failed to copy note buffer"));
  gLookAfterCloseFails = false;
  gStatFails.clear();
  gTmpCloseFails = false;
  gTmpWritesFail = true;
  gStats = 0;
  Serial.printed.clear();
  prune();
  CHECK(files(big, NONE) && gRenames == 0 && printed("Failed to copy note buffer"));
  // The look before the buffer is opened, and one before the close: none is made again after a
  // close that went through.
  CHECK(gStats == 2 && gStatsAtRewriteClose == 2);
  gTmpWritesFail = false;
  // Past the reads that find the first note that stays, into the copy.
  gLogReadsFailAfter = toTheCopy + 10;
  gStats = 0;
  gRemoves = 0;
  Serial.printed.clear();
  prune();
  CHECK(files(big, NONE) && gRenames == 0 && printed("Failed to copy note buffer"));
  // As in a flush (10), after a read of the buffer that failed a rewrite that something was copied
  // to is closed after a look at the folder (the look before the buffer is opened, and this one),
  // and the .tmp is removed with no further look where both went through.
  CHECK(gStatsAtRewriteClose == 2 && gStats == 2 && gRemoves == 1);
  // A rewrite that nothing was copied to (the copy's first read fails) is closed at once, and the
  // folder is looked at after the close, before the .tmp is removed.
  gLogReadsFailAfter = toTheCopy;
  gStats = 0;
  gRemoves = 0;
  Serial.printed.clear();
  prune();
  CHECK(files(big, NONE) && gRenames == 0 && printed("Failed to copy note buffer"));
  CHECK(gStatsAtRewriteClose == 1 && gStats == 2 && gRemoves == 1);
  gLogReadsFailAfter = -1;
  // ... also when that read hands on a part of what was asked: the part is the last that is read.
  gLogReadsFailAfter = toTheCopy + 10;
  gLogFailedReadGivesAPart = true;
  Serial.printed.clear();
  prune();
  CHECK(files(big, NONE) && gRenames == 0 && printed("Failed to copy note buffer"));
  gLogReadsFailAfter = -1;
  gLogFailedReadGivesAPart = false;
  // The buffer ends in the copy before the size that was told of it, with no error (11b has the
  // same with a kept note): the rewrite would lack the buffer's end, the newest notes, and does
  // not take the buffer's place. After a part was copied the folder is looked at before the
  // rewrite's close, and where nothing was, the rewrite is closed at once and the folder is
  // looked at after it: as after a read that failed.
  gLogEndsAfterReads = toTheCopy + 10;
  gStats = 0;
  gRemoves = 0;
  Serial.printed.clear();
  prune();
  CHECK(files(big, NONE) && gRenames == 0 && printed("Failed to copy note buffer"));
  CHECK(gStatsAtRewriteClose == 2 && gStats == 2 && gRemoves == 1);
  gLogEndsAfterReads = toTheCopy;
  gStats = 0;
  gRemoves = 0;
  Serial.printed.clear();
  prune();
  CHECK(files(big, NONE) && gRenames == 0 && printed("Failed to copy note buffer"));
  CHECK(gStatsAtRewriteClose == 1 && gStats == 2 && gRemoves == 1);
  gLogEndsAfterReads = -1;
  // ... or by the place where the buffer ends: in the copy's first read, in a later one, or a byte
  // before the size.
  for (long end : {3 * 1526L + 1, 3 * 1526L + 300, (long)big.size() - 1}) {
    gLogEndsAt = end;
    gRemoves = 0;
    Serial.printed.clear();
    prune();
    CHECK(files(big, NONE) && gRenames == 0 && gRemoves == 1 && printed("Failed to copy note buffer"));
    gLogEndsAt = -1;
  }
  // As in a flush (10), the folder is looked at before the rewrite's close after a write that
  // failed (the watch on the file calls holds the cases above to it). Where that look fails and
  // the one after the close goes through, the .tmp is removed,
  gTmpWritesFail = true;
  gTmpWriteErrno = EIO;
  gLookAfterWriteFails = true;
  gStatFailsTimes = 1;
  gRemoves = 0;
  Serial.printed.clear();
  prune();
  CHECK(files(big, NONE) && gRemoves == 1 && gRenames == 0 && printed("Failed to copy note buffer"));
  // ... and where both fail it stays, as the close left it.
  gStatFailsTimes = -1;
  gRemoves = 0;
  Serial.printed.clear();
  prune();
  CHECK(files(big, "") && gRemoves == 0 && gRenames == 0 && printed("Failed to copy note buffer"));
  gTmpWritesFail = false;
  gTmpWriteErrno = ENOSPC;
  gLookAfterWriteFails = false;
  gStatFails.clear();
  // ... after a read that failed in the copy, with a part copied: where the look before the close
  // fails, the rewrite is closed all the same, and the .tmp is removed after a second look,
  gLogReadsFailAfter = toTheCopy + 10;
  gLookAfterReadFails = true;
  gStatFailsTimes = 1;
  gRemoves = 0;
  gStats = 0;
  Serial.printed.clear();
  prune();
  CHECK(files(big, NONE) && gRemoves == 1 && gRenames == 0 && printed("Failed to copy note buffer"));
  CHECK(gStatsAtRewriteClose == 2 && gStats == 3 && gStatFails.empty());
  // ... and stays where that one fails too: the close went through, and the .tmp holds the part
  // that was copied.
  gLogReadsFailAfter = toTheCopy + 10;
  gStatFailsTimes = -1;
  gRemoves = 0;
  gStats = 0;
  Serial.printed.clear();
  prune();
  CHECK(contents(LOG) == big && exists(TMP) && contents(TMP).size() > 0 && gRemoves == 0 &&
        gRenames == 0 && printed("Failed to copy note buffer"));
  CHECK(gStatsAtRewriteClose == 2 && gStats == 3);
  gStatFails.clear();
  // With nothing copied, the .tmp stays where the look after the close fails. One look that fails
  // is enough for that,
  gLogReadsFailAfter = toTheCopy;
  gStatFailsTimes = 1;
  gRemoves = 0;
  gStats = 0;
  Serial.printed.clear();
  prune();
  CHECK(contents(LOG) == big && exists(TMP) && gRemoves == 0 && gRenames == 0 &&
        printed("Failed to copy note buffer"));
  CHECK(gStatsAtRewriteClose == 1 && gStats == 2 && gStatFails.empty());
  // ... and the next prune writes over it, and removes it once its own look goes through.
  gLookAfterReadFails = false;
  gLogReadsFailAfter = toTheCopy + 10;
  Serial.printed.clear();
  prune();
  CHECK(files(big, NONE) && gRemoves == 1 && gRenames == 0 && printed("Failed to copy note buffer"));
  gLogReadsFailAfter = -1;
  gStatFails.clear();
  gStatFailsTimes = -1;
  // A read that fails before the copy leaves the buffer as it is too, and no rewrite is begun: in
  // the look at the buffer's size (the C library reads the buffer's last block to seek to its
  // end; when that read fails the seek says 0, and ferror() tells),
  gRewriteOpens = 0;
  gRemoves = 0;
  gLogSeekToEndLeavesError = true;
  prune();
  CHECK(files(big, NONE) && gRewriteOpens == 0 && gRemoves == 0 && gRenames == 0);
  gLogSeekToEndLeavesError = false;
  // ... or while the first note that stays is looked for: in the first of those reads, a later
  // one, or the last. (The buffer was removed there, with every note in it.)
  for (int through : {0, 5, toTheCopy - 1}) {
    gLogReadsFailAfter = through;
    Serial.printed.clear();
    prune();
    CHECK(files(big, NONE) && gRewriteOpens == 0 && gRemoves == 0 && gRenames == 0 &&
          printed("Failed to copy note buffer"));
  }
  gLogReadsFailAfter = -1;
  // (A prune seeks only where it carries a kept note forward: 11b has that seek, and how it fails.)
  gFopenFails = P_TMP;  // the rewrite cannot be made
  prune();
  CHECK(files(big, NONE) && gRenames == 0);
  gFopenFails.clear();
  gRenamesFail = true;  // the rewrite is whole, and cannot take the buffer's place
  prune();
  CHECK(contents(LOG) == big && exists(TMP) && printed("note prune rename failed"));
  gRenamesFail = false;
  gStats = 0;
  prune();  // once it can be done, it is: the newest notes stay
  const std::string pruned = contents(LOG);
  CHECK(!pruned.empty() && pruned.size() <= NOTE_BUFFER_MAX_BYTES && !exists(TMP));
  // A prune in which nothing failed looks at the folder once, before it opens the buffer.
  CHECK(gStats == 1 && gLogReads >= 1);
  CHECK(pruned.size() < big.size() &&
        big.compare(big.size() - pruned.size(), std::string::npos, pruned) == 0);
  CHECK(pruned.compare(0, 9, "alarm.qo\t") == 0);  // from the start of a note
  CHECK(printed("Note buffer pruned"));
  // The notes that stay are those that begin at the cut or after it: the cut is the buffer's size
  // less what a prune keeps (NOTE_BUFFER_MAX_BYTES less NOTE_BUFFER_MIN_HEADROOM, 14 KiB as these
  // cases take it). With 17 notes of 1024 bytes it falls on the first byte of the fourth note,
  // which stays,
  CHECK(NOTE_BUFFER_MAX_BYTES - NOTE_BUFFER_MIN_HEADROOM == 14 * 1024);
  // A note that is added to a buffer over its size, where the prune that follows cannot find the
  // notes that stay: the note is in the buffer, its sender is told so, and the buffer is whole.
  // (The buffer was removed there, with the note whose sender had just been told that it is safe:
  // an alarm of the solar charger is not tried again after that.) After a read that failed,
  clean("11 a note whose prune cannot read");
  put(LOG, big);
  gLogReadsFailAfter = 5;
  CHECK(note(1));
  CHECK(files(big + line(1), NONE) && gRemoves == 0 && gRenames == 0 && gRewriteOpens == 0 &&
        printed("Failed to copy note buffer"));
  gLogReadsFailAfter = -1;
  // The next note's prune can: it trims the buffer, and both notes are among those that stay (the
  // cut falls into the third of the buffer's twelve notes of 1526 and 1527 bytes).
  CHECK(note(2));
  CHECK(files(big.substr(3 * 1526) + line(1) + line(2), NONE) && gRemoves == 0 && gRenames == 1 &&
        printed("Note buffer pruned"));
  // ... and after a seek that says no. A prune seeks where it carries a kept note forward (11b):
  // back to that note, here the buffer's second, once it has found the first of the others that
  // stays.
  clean("11 a note whose prune cannot seek");
  put(LOG, big.substr(0, 1526) + keptLine(100) + big.substr(1526));
  gLogSeekToPlaceFails = true;
  CHECK(note(1));
  CHECK(files(big.substr(0, 1526) + keptLine(100) + big.substr(1526) + line(1), NONE) && gRemoves == 0 &&
        gRenames == 0 && gRewriteOpens == 0 && printed("Failed to copy note buffer"));
  gLogSeekToPlaceFails = false;
  CHECK(note(2));
  CHECK(files(keptLine(100) + big.substr(3 * 1526) + line(1) + line(2), NONE) && gRemoves == 0 &&
        gRenames == 1 && printed("Note buffer pruned"));
  std::string notes;
  for (int i = 0; i < 16; ++i) notes += noteOfSize(i, 1024);
  clean("11 a prune: the cut on a note's first byte");
  put(LOG, notes + noteOfSize(16, 1024));
  prune();
  CHECK(files((notes + noteOfSize(16, 1024)).substr(3 * 1024), NONE) && printed("Note buffer pruned"));
  // ... and so does the fourth where the cut falls on the third's line end (the last note a byte
  // shorter),
  clean("11 a prune: the cut on a note's line end");
  put(LOG, notes + noteOfSize(16, 1023));
  prune();
  CHECK(files((notes + noteOfSize(16, 1023)).substr(3 * 1024), NONE) && printed("Note buffer pruned"));
  // ... but not where it falls on the fourth's second byte (the last note a byte longer).
  clean("11 a prune: the cut on a note's second byte");
  put(LOG, notes + noteOfSize(16, 1025));
  prune();
  CHECK(files((notes + noteOfSize(16, 1025)).substr(4 * 1024), NONE) && printed("Note buffer pruned"));
  // A copy whose first read fails, so that nothing is copied, and the close of the rewrite fails
  // as well: the look comes after the close, and the .tmp is removed once it went through,
  clean("11 a prune's rewrite: nothing copied, and its close fails");
  put(LOG, big);
  gLogReadsFailAfter = toTheCopy;
  gTmpCloseFails = true;
  gStats = 0;
  prune();
  CHECK(files(big, NONE) && gRemoves == 1 && gRenames == 0 && printed("Failed to copy note buffer"));
  CHECK(gStatsAtRewriteClose == 1 && gStats == 2);
  // ... and stays where that look fails.
  gLogReadsFailAfter = toTheCopy;
  gLookAfterCloseFails = true;
  gRemoves = 0;
  gStats = 0;
  Serial.printed.clear();
  prune();
  CHECK(files(big, "") && gRemoves == 0 && gRenames == 0 && printed("Failed to copy note buffer"));
  CHECK(gStatsAtRewriteClose == 1 && gStats == 2);
  gStatFails.clear();
  // A write of the copy fails, the look before the close goes through, and the close fails: one
  // more look comes before the .tmp is removed.
  clean("11 a prune's rewrite: a write fails, and the close");
  put(LOG, big);
  gTmpWritesFail = true;
  gTmpWriteErrno = EIO;
  gTmpCloseFails = true;
  gStats = 0;
  prune();
  CHECK(files(big, NONE) && gRemoves == 1 && gRenames == 0 && printed("Failed to copy note buffer"));
  CHECK(gStatsAtRewriteClose == 2 && gStats == 3);
  // ... and the .tmp stays where that look fails: a removal would follow a call that failed.
  gLookAfterCloseFails = true;
  gRemoves = 0;
  gStats = 0;
  Serial.printed.clear();
  prune();
  CHECK(files(big, "") && gRemoves == 0 && gRenames == 0 && printed("Failed to copy note buffer"));
  CHECK(gStatsAtRewriteClose == 2 && gStats == 3);
  gStatFails.clear();
  // A read of the copy fails and hands on a part of a note, and the write of that part fails: the
  // folder is looked at before the close, as after any write that failed.
  clean("11 a prune's rewrite: a read hands on a part, and its write fails");
  put(LOG, big);
  gLogReadsFailAfter = toTheCopy;
  gLogFailedReadGivesAPart = true;
  gTmpWritesFail = true;
  gTmpWriteErrno = EIO;
  gStats = 0;
  prune();
  CHECK(files(big, NONE) && gRemoves == 1 && gRenames == 0 && printed("Failed to copy note buffer"));
  CHECK(gStatsAtRewriteClose == 2 && gStats == 2);
  // ... and a write that fails once a part of the copy went through: the look comes before the
  // close then as well. With every read of the buffer going through,
  clean("11 a prune's rewrite: a write fails after a part was copied");
  put(LOG, big);
  gTmpWritesFail = true;
  gTmpWriteErrno = EIO;
  gTmpWritesGoThroughFirst = 3;
  gStats = 0;
  prune();
  CHECK(files(big, NONE) && gRemoves == 1 && gRenames == 0 && printed("Failed to copy note buffer"));
  CHECK(gStatsAtRewriteClose == 2 && gStats == 2);
  // ... and with a read that fails and hands on a part, whose write is the one that fails.
  clean("11 a prune's rewrite: after a part was copied a read hands on a part, and its write fails");
  put(LOG, big);
  gLogReadsFailAfter = toTheCopy + 10;
  gLogFailedReadGivesAPart = true;
  gTmpWritesFail = true;
  gTmpWriteErrno = EIO;
  gTmpWritesGoThroughFirst = 10;
  gStats = 0;
  prune();
  CHECK(files(big, NONE) && gRemoves == 1 && gRenames == 0 && printed("Failed to copy note buffer"));
  CHECK(gStatsAtRewriteClose == 2 && gStats == 2);
  // ... a note that takes the buffer over its size is pruned with it, and the newest notes stay.
  clean("11 a note's prune");
  put(LOG, big);
  note(777);
  const std::string after = contents(LOG);
  CHECK(after.size() <= NOTE_BUFFER_MAX_BYTES && after.size() > 8000 && !exists(TMP));
  CHECK(after.size() >= line(777).size() &&
        after.compare(after.size() - line(777).size(), std::string::npos, line(777)) == 0);
  // ... and the note after a prune begins on a new line.
  CHECK(note(778) && files(after + "\n" + line(778), NONE));
  // The close of a note's append can fail after the note reached the flash (see
  // gAppendCloseFails). On LittleFS the file call right after it is then shown the folder as it
  // was one change earlier: an open of the buffer would read it without that note, with no error,
  // and a prune made from there would put the older buffer's newest notes in the buffer's place
  // (the note gone, with "Note buffer pruned" on the serial port). The prune looks at the folder
  // before it opens the buffer, which uses that view up: the note stays, as the newest of those
  // that are kept.
  clean("11 an append's close fails, and the buffer is over its size");
  put(LOG, big);
  appendWhoseCloseFails(779);
  CHECK(files(big + line(779), NONE) && gStats == 0);
  prune();
  {
    const std::string kept = contents(LOG);
    CHECK(gOlderOpens == 0 && gLogReads == 1);
    CHECK(gStats == 1);  // the prune's look, before it opens the buffer
    CHECK(kept.size() <= NOTE_BUFFER_MAX_BYTES && kept.size() > 8000 && !exists(TMP));
    CHECK(endsWith(kept, line(779)));
    CHECK(printed("Note buffer pruned"));
  }
  // ... the same through bufferNoteForRetry(), whose own prune is the call after that close: the
  // note is in the buffer and no open was given the older buffer, and after a prune (its own, or
  // the one made here) the note is the newest of those that are kept.
  clean("11 a note's close fails, and the buffer is over its size");
  put(LOG, big);
  gAppendCloseFails = true;
  note(779);
  gAppendCloseFails = false;
  CHECK(gOlderOpens == 0 && !exists(TMP) && endsWith(contents(LOG), line(779)));
  prune();
  {
    const std::string kept = contents(LOG);
    CHECK(gOlderOpens == 0);
    CHECK(kept.size() <= NOTE_BUFFER_MAX_BYTES && kept.size() > 8000 && !exists(TMP));
    CHECK(endsWith(kept, line(779)));
    CHECK(printed("Note buffer pruned"));
  }
  // ... where that look fails too, the prune opens nothing and rewrites nothing: the buffer stays
  // over its size, with the note in it, for the next note's prune.
  clean("11 an append's close fails, and the prune's look");
  put(LOG, big);
  appendWhoseCloseFails(780, true);
  prune();
  CHECK(files(big + line(780), NONE) && gStats == 1 && gLogReads == 0 && gRewriteOpens == 0 &&
        gRenames == 0 && gOlderOpens == 0 && !printed("Note buffer pruned"));
  note(781);
  {
    const std::string kept = contents(LOG);
    CHECK(kept.size() <= NOTE_BUFFER_MAX_BYTES && kept.size() > 8000 && !exists(TMP) &&
          gOlderOpens == 0);
    CHECK(endsWith(kept, line(780) + line(781)));
  }
  // ... the look can also be told that there is no buffer while one is there (the earlier folder
  // in its other form, ending after its first file: LittleFS gave it after an append whose open
  // or write had failed, see gOlderViewIsWithoutTheBuffer). It has used that view up all the same:
  // the prune goes on, and its open reads the buffer as it is.
  clean("11 an append's close fails, and the look is told of no buffer");
  put(LOG, big);
  gOlderViewIsWithoutTheBuffer = true;
  appendWhoseCloseFails(782);
  prune();
  {
    const std::string kept = contents(LOG);
    CHECK(gOlderOpens == 0 && gStats == 1 && gLogReads == 1);
    CHECK(kept.size() <= NOTE_BUFFER_MAX_BYTES && kept.size() > 8000 && !exists(TMP));
    CHECK(endsWith(kept, line(782)) && printed("Note buffer pruned"));
  }
  // ... the very first note. The stub shows the look after it a folder with no buffer. (LittleFS
  // gave that view after a first note's write that had failed; after a close that failed with the
  // note on the flash its next look found the buffer, empty or with the note, or failed.) The
  // prune tells only a look that failed apart, so the answers lead the same way: the buffer is
  // opened, and it is as it should be after it.
  clean("11 a first note's close fails");
  gAppendCloseFails = true;
  note(1);
  CHECK(files(line(1), NONE) && gOlderOpens == 0 && gRewriteOpens == 0);
  gAppendCloseFails = false;
  flush();
  CHECK(order() == "1" && files(NONE, NONE));
  // (The same with the append made by hand, so that the prune's own calls can be counted: "not
  // there" from its look does not end the prune, and the buffer is opened and read as it is.)
  clean("11 a first append's close fails, then a prune");
  appendWhoseCloseFails(1);
  prune();
  CHECK(files(line(1), NONE) && gOlderOpens == 0 && gRewriteOpens == 0);
  CHECK(gStats == 1 && gLogReads == 1);
  // ... and a flush that is the next to use the files after such a close begins with a look as
  // well, the one that finds the buffer in its place: it reads the buffer as it is, where an open
  // as its first call would have sent the older buffer's notes and removed the buffer with the
  // newest one in it. With the flush as the very next file call,
  clean("11 an append's close fails, then a flush");
  note(1);
  appendWhoseCloseFails(2);
  flush();
  CHECK(order() == "1 2" && files(NONE, NONE) && gOlderOpens == 0);
  // ... the same where its look is told of no buffer,
  clean("11 an append's close fails, the look is told of no buffer, then a flush");
  note(1);
  gOlderViewIsWithoutTheBuffer = true;
  appendWhoseCloseFails(2);
  flush();
  CHECK(order() == "1 2" && files(NONE, NONE) && gOlderOpens == 0);
  // ... and after a prune whose own look failed, which opened nothing.
  clean("11 an append's close fails, and the prune's look, then a flush");
  note(1);
  {
    const int reads = gLogReads;
    appendWhoseCloseFails(2, true);
    prune();
    CHECK(files(line(1) + line(2), NONE) && gLogReads == reads && gRewriteOpens == 0);
  }
  flush();
  CHECK(order() == "1 2" && files(NONE, NONE) && gOlderOpens == 0);
  // ... a wait of the flush's holds no prune back.
  clean("11 a prune during a wait");
  note(1);
  notecard.accept = 0;
  gRenamesFail = true;
  flush();
  CHECK(printed(nextFlushIn(NOTE_FLUSH_RETRY_MS)));
  gRenamesFail = false;
  put(LOG, big);
  note(778);
  CHECK(contents(LOG).size() <= NOTE_BUFFER_MAX_BYTES && contents(LOG).size() > 8000 &&
        !exists(TMP));

  // With no file system (the mount failed at the start) a note is dropped with a line that says
  // so, and neither a flush nor a prune makes a file call.
  clean("11 no file system");
  put(LOG, line(1));
  mbedFS = nullptr;
  {
    const int callsBefore = gFileCalls;
    CHECK(!note(2));
    flush();
    prune();
    CHECK(gFileCalls == callsBefore && files(line(1), NONE) && notecard.sent.empty());
    CHECK(printed("Filesystem not available; note dropped") && !printed("Note buffered for retry"));
  }
  mbedFS = &gFsToken;
  flush();
  CHECK(order() == "1" && files(NONE, NONE));

  // 11b. Notes that the buffer is asked to keep before others.
  testKeptNotes();

  // 12. The retry. Notes also wait where no pass failed: a note was buffered, a pass left some (more
  //     than one pass sends, or the Notecard refused them), a flush could not make its pass, or
  //     the client started. loop() then makes the next pass as well: NOTE_FLUSH_RETRY_START_MS
  //     after a start, and otherwise twice as long as the time before, NOTE_FLUSH_RETRY_MAX_MS at
  //     most. A pass that sent notes and stopped at its limit brings the next to
  //     NOTE_FLUSH_RETRY_MS from then, and so does a note that is buffered, at the latest; neither
  //     changes the time the next doubles from. A note does not bring it forward after a start,
  //     nor where the next pass after a note brought it forward sent none, until a pass sends one
  //     or no note waits (a pass that fails, and a flush that could not make its pass, change
  //     neither).
  clean("12 a note waits, and loop() makes the pass");
  note(1);
  CHECK(gNoteFlushRetryMs == NOTE_FLUSH_RETRY_MS && gNoteFlushHoldMs == 0);
  {
    const int callsBefore = gFileCalls;
    loopPass();
    later(NOTE_FLUSH_RETRY_MS - 1);
    loopPass();
    CHECK(notecard.sent.empty() && gFileCalls == callsBefore);
  }
  later(1);
  loopPass();
  CHECK(order() == "1" && files(NONE, NONE) && gNoteFlushRetryMs == 0 && gNoteFlushHoldMs == 0);
  {
    // ... once: no note waits, and loop() asks nothing more.
    const int callsBefore = gFileCalls;
    later(NOTE_FLUSH_RETRY_MAX_MS);
    loopPass();
    CHECK(gFileCalls == callsBefore && order() == "1");
  }
  // ... where a publish has flushed them first, loop() has nothing to do,
  clean("12 a publish flushes the notes first");
  note(1);
  flush();
  CHECK(order() == "1" && files(NONE, NONE) && gNoteFlushRetryMs == 0);
  {
    const int callsBefore = gFileCalls;
    later(NOTE_FLUSH_RETRY_MS);
    loopPass();
    CHECK(gFileCalls == callsBefore && order() == "1");
  }
  // ... and a note that comes while a pass is due sooner leaves it where it is: notes that come
  // often do not put it off.
  clean("12 a second note leaves the retry as it is");
  note(1);
  later(NOTE_FLUSH_RETRY_MS - 1);
  note(2);
  loopPass();
  CHECK(notecard.sent.empty());
  later(1);
  loopPass();
  CHECK(order() == "1 2" && files(NONE, NONE));
  // A note brings a pass that is due later to NOTE_FLUSH_RETRY_MS after it, and leaves the time the
  // next pass doubles from as it is: a note costs one pass at most.
  clean("12 a note brings a later pass forward");
  refusedNote(1);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(2 * NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(gRenames == 2 && notecard.sent.empty() && gNoteFlushRetryMs == 4 * NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS);
  note(2);  // the pass was due 3 * NOTE_FLUSH_RETRY_MS from now
  CHECK(gNoteFlushRetryMs == 4 * NOTE_FLUSH_RETRY_MS);
  {
    const int callsBefore = gFileCalls;
    later(NOTE_FLUSH_RETRY_MS - 1);
    loopPass();
    CHECK(gFileCalls == callsBefore && notecard.sent.empty());
  }
  later(1);
  loopPass();
  CHECK(order() == "2" && gRenames == 3 && files(refusedLine(1), NONE) &&
        gNoteFlushRetryMs == 8 * NOTE_FLUSH_RETRY_MS);
  // ... and a pass due sooner stays where it is.
  later(8 * NOTE_FLUSH_RETRY_MS - NOTE_FLUSH_RETRY_MS / 2);
  note(3);
  later(NOTE_FLUSH_RETRY_MS / 2 - 1);
  loopPass();
  CHECK(order() == "2" && gRenames == 3);
  later(1);
  loopPass();
  CHECK(order() == "2 3" && gRenames == 4 && files(refusedLine(1), NONE) &&
        gNoteFlushRetryMs == 16 * NOTE_FLUSH_RETRY_MS);
  // ... and a pass that no note brought forward and that sends none leaves notes to bring the next
  // forward.
  later(16 * NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(order() == "2 3" && gRenames == 5 && gNoteFlushRetryMs == 32 * NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS);
  note(4);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(order() == "2 3 4" && gRenames == 6);
  // So does a pass that a note did not bring forward (it was due sooner) and that sends none.
  clean("12 a pass that a note did not bring forward sends none");
  refusedNote(1);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(2 * NOTE_FLUSH_RETRY_MS - NOTE_FLUSH_RETRY_MS / 2);
  notecard.accept = 0;
  note(2);  // the pass is due NOTE_FLUSH_RETRY_MS / 2 from now
  later(NOTE_FLUSH_RETRY_MS / 2);
  loopPass();
  CHECK(gRenames == 2 && notecard.sent.empty() && gNoteFlushRetryMs == 4 * NOTE_FLUSH_RETRY_MS);
  notecard.accept = 1000000;
  later(NOTE_FLUSH_RETRY_MS);
  note(3);  // the pass was due 3 * NOTE_FLUSH_RETRY_MS from now
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(order() == "2 3" && gRenames == 3);
  // A note when the pass is due NOTE_FLUSH_RETRY_MS from then brings nothing forward either: where
  // that pass sends none, notes still bring passes forward.
  clean("12 a note NOTE_FLUSH_RETRY_MS before the pass brings none forward");
  refusedNote(1);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(2 * NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(3 * NOTE_FLUSH_RETRY_MS);
  refusedNote(2);  // the pass is due NOTE_FLUSH_RETRY_MS from now
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(gRenames == 3 && notecard.sent.empty() && gNoteFlushRetryMs == 8 * NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS);
  note(3);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(order() == "3" && gRenames == 4);
  // A pass that a note brought forward and that sent none: the Notecard refuses notes as they come,
  // and each would bring a pass that rewrites the buffer. Notes bring passes forward no more, and
  // the passes go on doubling,
  clean("12 a pass that a note brought forward sends none");
  refusedNote(1);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(2 * NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(gRenames == 2 && gNoteFlushRetryMs == 4 * NOTE_FLUSH_RETRY_MS);
  notecard.accept = 0;
  later(NOTE_FLUSH_RETRY_MS);
  note(2);  // the pass was due 3 * NOTE_FLUSH_RETRY_MS from now
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(gRenames == 3 && notecard.sent.empty() && gNoteFlushRetryMs == 8 * NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS);
  note(3);
  {
    const int callsBefore = gFileCalls;
    later(7 * NOTE_FLUSH_RETRY_MS - 1);
    loopPass();
    CHECK(gRenames == 3 && gFileCalls == callsBefore);
  }
  // ... until a pass sends a note: then they do again.
  notecard.accept = 1000000;
  later(1);
  loopPass();
  CHECK(order() == "2 3" && gRenames == 4 && files(refusedLine(1), NONE) &&
        gNoteFlushRetryMs == 16 * NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS);
  note(4);
  later(NOTE_FLUSH_RETRY_MS - 1);
  loopPass();
  CHECK(order() == "2 3" && gRenames == 4);
  later(1);
  loopPass();
  CHECK(order() == "2 3 4" && gRenames == 5 && gNoteFlushRetryMs == 32 * NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS);
  note(5);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(order() == "2 3 4 5" && gRenames == 6);
  // A note's pass that leaves no note, or finds no buffer (here one taken away), ends what the note
  // brought forward: a later note's first pass that sends none does not stop notes from bringing
  // passes forward.
  for (int how = 0; how < 2; ++how) {
    clean(how == 0 ? "12 a note's pass that leaves no note"
                   : "12 a note's pass that finds no buffer");
    notecard.accept = 0;
    note(1);
    later(NOTE_FLUSH_RETRY_MS);
    loopPass();
    later(2 * NOTE_FLUSH_RETRY_MS);
    loopPass();
    CHECK(gRenames == 2 && gNoteFlushRetryMs == 4 * NOTE_FLUSH_RETRY_MS);
    notecard.accept = 1000000;
    later(NOTE_FLUSH_RETRY_MS);
    note(2);  // the pass was due 3 * NOTE_FLUSH_RETRY_MS from now
    if (how == 1) remove(LOG.c_str());
    later(NOTE_FLUSH_RETRY_MS);
    loopPass();
    CHECK(order() == (how == 0 ? "1 2" : "") && files(NONE, NONE) && gNoteFlushRetryMs == 0);
    notecard.sent.clear();
    notecard.accept = 0;
    note(3);
    later(NOTE_FLUSH_RETRY_MS);
    loopPass();
    later(2 * NOTE_FLUSH_RETRY_MS);
    loopPass();
    CHECK(notecard.sent.empty() && gNoteFlushRetryMs == 4 * NOTE_FLUSH_RETRY_MS);
    notecard.accept = 1000000;
    later(NOTE_FLUSH_RETRY_MS);
    note(4);  // the pass was due 3 * NOTE_FLUSH_RETRY_MS from now
    later(NOTE_FLUSH_RETRY_MS);
    loopPass();
    CHECK(order() == "3 4" && files(NONE, NONE));
  }
  // ... and so does a note's pass that cannot be made (here the buffer does not open): the pass
  // after it, which no note brought forward and which sends none, does not stop notes from
  // bringing passes forward.
  clean("12 a note's pass that cannot be made");
  refusedNote(1);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(2 * NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(NOTE_FLUSH_RETRY_MS);
  refusedNote(2);  // the pass was due 3 * NOTE_FLUSH_RETRY_MS from now
  later(NOTE_FLUSH_RETRY_MS);
  gFopenFails = P_LOG;
  loopPass();
  gFopenFails.clear();
  CHECK(gRenames == 2 && gNoteFlushHoldMs == 0 && gNoteFlushRetryMs == 8 * NOTE_FLUSH_RETRY_MS);
  later(8 * NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(gRenames == 3 && notecard.sent.empty() && gNoteFlushRetryMs == 16 * NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS);
  note(3);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(order() == "3" && gRenames == 4 && files(refusedLine(1) + refusedLine(2), NONE));
  // A note while a pass is due and not made yet (here the Notecard is away) leaves it due.
  clean("12 a note while a pass is overdue leaves it due");
  note(1);
  gNotecardAvailable = false;
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(1000);
  note(2);
  gNotecardAvailable = true;
  loopPass();
  CHECK(order() == "1 2" && files(NONE, NONE) && gNoteFlushRetryMs == 0);

  // A note that cannot be added: the notes that were there wait (here in a .tmp that was all there
  // was, and cannot go into the buffer's place while renames fail).
  clean("12 a note that cannot be added: the notes in the .tmp wait");
  put(TMP, line(1) + line(2));
  gRenamesFail = true;
  note(3);
  CHECK(files(NONE, line(1) + line(2)) && gNoteFlushRetryMs == NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  // ... the .tmp still cannot go into place: no pass is made, and the next is due twice as long after.
  CHECK(notecard.sent.empty() && files(NONE, line(1) + line(2)) && gNoteFlushHoldMs == 0 &&
        gNoteFlushRetryMs == 2 * NOTE_FLUSH_RETRY_MS && !printed("next flush"));
  gRenamesFail = false;
  {
    const int callsBefore = gFileCalls;
    later(2 * NOTE_FLUSH_RETRY_MS - 1);
    loopPass();
    CHECK(notecard.sent.empty() && gFileCalls == callsBefore);
  }
  later(1);
  loopPass();
  CHECK(order() == "1 2" && files(NONE, NONE) && gNoteFlushRetryMs == 0);

  // More notes than one pass sends: a pass every NOTE_FLUSH_RETRY_MS until they have all gone,
  clean("12 more notes than one pass sends");
  for (int i = 1; i <= 45; ++i) note(i);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(notecard.sent.size() == 20 && gNoteFlushRetryMs == NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS - 1);
  loopPass();
  CHECK(notecard.sent.size() == 20);
  later(1);
  loopPass();
  CHECK(notecard.sent.size() == 40);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  {
    std::string all;
    for (int i = 1; i <= 45; ++i) all += (i > 1 ? " " : "") + std::to_string(i);
    CHECK(order() == all && files(NONE, NONE) && gNoteFlushRetryMs == 0 && gRenames == 2);
  }
  // ... but where the Notecard took none of them, whichever way it refused them, the pass sent none:
  // the next is due twice as long after (the notes it did not get to are no note that went),
  for (FakeNotecard::Refusal refusal : REFUSALS) {
    clean("12 more notes than one pass sends, none taken");
    for (int i = 1; i <= 25; ++i) note(i);
    notecard.accept = 0;
    notecard.refusal = refusal;
    later(NOTE_FLUSH_RETRY_MS);
    loopPass();
    CHECK(gRenames == 1 && notecard.sent.empty() && gNoteFlushRetryMs == 2 * NOTE_FLUSH_RETRY_MS);
  }
  // ... and where it took some, the next is due NOTE_FLUSH_RETRY_MS after, and the time it doubles
  // from stays as it is (here a note it refuses is the first, and the retry has grown; the empty
  // line that the first note after a pass begins with is one of the 20 lines that a pass takes).
  clean("12 a pass that sends notes and stops at its limit");
  refusedNote(1);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(2 * NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(gRenames == 2 && gNoteFlushRetryMs == 4 * NOTE_FLUSH_RETRY_MS);
  for (int i = 2; i <= 26; ++i) note(i);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  {
    std::string first;
    for (int i = 2; i <= 19; ++i) first += (i > 2 ? " " : "") + std::to_string(i);
    CHECK(order() == first && gRenames == 3 && gNoteFlushRetryMs == 4 * NOTE_FLUSH_RETRY_MS &&
          millis() - gNoteFlushRetryFromMillis == 3 * NOTE_FLUSH_RETRY_MS);
  }
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  {
    std::string all;
    for (int i = 2; i <= 26; ++i) all += (i > 2 ? " " : "") + std::to_string(i);
    CHECK(order() == all && gRenames == 4 && files(refusedLine(1), NONE) &&
          gNoteFlushRetryMs == 8 * NOTE_FLUSH_RETRY_MS);
  }

  // A note the Notecard keeps refusing: each pass that sends none makes the next due twice as long
  // after, up to NOTE_FLUSH_RETRY_MAX_MS. No pass failed: there is no wait, nothing is given up,
  // and nothing is printed of a next flush.
  clean("12 a note the Notecard keeps refusing");
  note(1);
  notecard.accept = 0;
  {
    unsigned long retry = NOTE_FLUSH_RETRY_MS;
    for (int pass = 1; pass <= 12; ++pass) {
      later(retry - 1);
      loopPass();
      CHECK(gRenames == pass - 1);
      later(1);
      loopPass();
      CHECK(gRenames == pass && notecard.sent.empty());
      retry = nextWait(retry);
      CHECK(gNoteFlushRetryMs == retry);
    }
    CHECK(retry == NOTE_FLUSH_RETRY_MAX_MS);
  }
  CHECK(files(line(1), NONE) && gNoteFlushHoldMs == 0);
  CHECK(!printed("next flush") && !printed("given up") && !printed("buffer kept"));
  // ... a note that comes leaves the retry at its longest, and a publish flushes all the same: the
  // retry holds no flush back,
  later(NOTE_FLUSH_RETRY_MAX_MS / 2);
  note(2);
  CHECK(gNoteFlushRetryMs == NOTE_FLUSH_RETRY_MAX_MS);
  flush();
  CHECK(gRenames == 13 && notecard.sent.empty() && files(line(1) + line(2), NONE));
  later(NOTE_FLUSH_RETRY_MAX_MS - 1);
  loopPass();
  CHECK(gRenames == 13);
  // ... a pass that fails then starts the wait at NOTE_FLUSH_RETRY_MS and gives nothing up: the
  // time the retry has reached tells of no pass that failed,
  later(1);
  notecard.accept = 1000000;
  gLogReadsFailAfter = 0;
  loopPass();
  gLogReadsFailAfter = -1;
  CHECK(notecard.sent.empty() && gRenames == 13 && files(line(1) + line(2), NONE));
  CHECK(gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS && printed(nextFlushIn(NOTE_FLUSH_RETRY_MS)) &&
        printed("buffer kept") && !printed("given up"));
  // ... the pass after the wait, which sends none, leaves the retry at its longest,
  later(NOTE_FLUSH_RETRY_MS);
  notecard.accept = 0;
  loopPass();
  CHECK(gRenames == 14 && notecard.sent.empty() && files(line(1) + line(2), NONE) && gNoteFlushHoldMs == 0 &&
        gNoteFlushRetryMs == NOTE_FLUSH_RETRY_MAX_MS);
  // ... and so does a pass that sends a note and leaves one the Notecard refused: the note that is
  // left is a refused one.
  later(NOTE_FLUSH_RETRY_MAX_MS);
  notecard.accept = 1;
  loopPass();
  CHECK(order() == "1" && files(line(2), NONE) && gNoteFlushHoldMs == 0 &&
        gNoteFlushRetryMs == NOTE_FLUSH_RETRY_MAX_MS);
  notecard.accept = 1000000;
  later(NOTE_FLUSH_RETRY_MAX_MS - 1);
  loopPass();
  CHECK(order() == "1");
  later(1);
  loopPass();
  CHECK(order() == "1 2" && files(NONE, NONE) && gNoteFlushRetryMs == 0);
  // A note is refused in its other ways as well (an answer that names an error, or no memory for its
  // request): the next pass is due twice as long after, as for a note with no answer.
  for (FakeNotecard::Refusal refusal : REFUSALS) {
    clean("12 a note refused again and again");
    note(1);
    notecard.accept = 0;
    notecard.refusal = refusal;
    later(NOTE_FLUSH_RETRY_MS);
    loopPass();
    CHECK(gRenames == 1 && notecard.sent.empty() && gNoteFlushRetryMs == 2 * NOTE_FLUSH_RETRY_MS);
    later(2 * NOTE_FLUSH_RETRY_MS - 1);
    loopPass();
    CHECK(gRenames == 1);
    later(1);
    loopPass();
    CHECK(gRenames == 2 && notecard.sent.empty() && files(line(1), NONE) &&
          gNoteFlushRetryMs == 4 * NOTE_FLUSH_RETRY_MS);
  }
  // A pass that fails leaves the retry as it was: the pass after the wait, which sends none, makes
  // the next due twice as long as the time before the failure.
  clean("12 a pass that fails leaves the retry as it was");
  note(1);
  note(2);
  notecard.accept = 0;
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(gRenames == 1 && gNoteFlushRetryMs == 2 * NOTE_FLUSH_RETRY_MS);
  gTmpCloseFails = true;
  flush();
  gTmpCloseFails = false;
  CHECK(gRenames == 1 && printed("buffer kept") && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS &&
        gNoteFlushRetryMs == 2 * NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(gRenames == 2 && gNoteFlushHoldMs == 0 && gNoteFlushRetryMs == 4 * NOTE_FLUSH_RETRY_MS);
  notecard.accept = 1000000;
  later(4 * NOTE_FLUSH_RETRY_MS - 1);
  loopPass();
  CHECK(notecard.sent.empty());
  later(1);
  loopPass();
  CHECK(order() == "1 2" && files(NONE, NONE));
  // ... and so do a pass that failed and a flush after its wait that could not make its pass: here
  // the retry stays due NOTE_FLUSH_RETRY_MS after the notes.
  clean("12 a failed pass and a flush that made none leave the retry as it was");
  note(1);
  note(2);
  {
    const unsigned long notedAt = hostMillis;
    notecard.accept = 1;
    gTmpCloseFails = true;
    flush();
    gTmpCloseFails = false;
    notecard.accept = 1000000;
    CHECK(order() == "1" && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS &&
          gNoteFlushRetryMs == NOTE_FLUSH_RETRY_MS && gNoteFlushRetryFromMillis == notedAt);
    later(NOTE_FLUSH_RETRY_MS);
    gFopenFails = P_LOG;
    flush();
    gFopenFails.clear();
    CHECK(order() == "1" && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS &&
          gNoteFlushRetryMs == NOTE_FLUSH_RETRY_MS && gNoteFlushRetryFromMillis == notedAt);
  }
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(order() == "1 1 2" && files(NONE, NONE) && gNoteFlushHoldMs == 0 && gNoteFlushRetryMs == 0);
  // ... and what a note brought forward: the pass after the wait is the pass after the note, and
  // where it sends none, notes bring passes forward no more,
  clean("12 a failed pass and a flush that made none leave what a note brought forward");
  refusedNote(1);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(2 * NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(NOTE_FLUSH_RETRY_MS);
  refusedNote(2);  // the pass was due 3 * NOTE_FLUSH_RETRY_MS from now
  later(NOTE_FLUSH_RETRY_MS);
  gTmpCloseFails = true;
  loopPass();
  gTmpCloseFails = false;
  CHECK(gRenames == 2 && printed("buffer kept") && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS);
  gFopenFails = P_LOG;
  loopPass();
  gFopenFails.clear();
  CHECK(gRenames == 2 && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(gRenames == 3 && gNoteFlushHoldMs == 0 && notecard.sent.empty() &&
        gNoteFlushRetryMs == 8 * NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS);
  note(3);
  {
    const int callsBefore = gFileCalls;
    later(7 * NOTE_FLUSH_RETRY_MS - 1);
    loopPass();
    CHECK(gFileCalls == callsBefore && notecard.sent.empty());
  }
  later(1);
  loopPass();
  CHECK(order() == "3" && gRenames == 4);
  // ... and a pass that fails after it sent a note does not end the pause: here after a start,
  // where the pass after its wait sends none.
  clean("12 a pass that fails after it sent a note leaves the pause as it was");
  start();
  note(1);
  later(NOTE_FLUSH_RETRY_START_MS);
  gRemovesFail = true;
  loopPass();
  gRemovesFail = false;
  CHECK(order() == "1" && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS &&
        gNoteFlushRetryMs == NOTE_FLUSH_RETRY_START_MS);
  notecard.accept = 0;
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(order() == "1" && gRenames == 1 && gNoteFlushHoldMs == 0 &&
        gNoteFlushRetryMs == 2 * NOTE_FLUSH_RETRY_START_MS);
  notecard.accept = 1000000;
  later(NOTE_FLUSH_RETRY_MS);
  note(2);
  {
    const int callsBefore = gFileCalls;
    later(2 * NOTE_FLUSH_RETRY_START_MS - NOTE_FLUSH_RETRY_MS - 1);
    loopPass();
    CHECK(gFileCalls == callsBefore && order() == "1");
  }
  later(1);
  loopPass();
  CHECK(order() == "1 1 2" && files(NONE, NONE));
  // Over ten days loop() rewrites the buffer for such a note 17 times (passes at 5, 15, 35, 75,
  // 155, 315, 635, 1275 and 2555 minutes, then once a day): every rewrite wears the flash.
  clean("12 ten days of a note the Notecard refuses");
  note(1);
  notecard.accept = 0;
  for (int minute = 1; minute <= 10 * 24 * 60; ++minute) {
    later(60000UL);
    loopPass();
  }
  CHECK(gRenames == 17 && notecard.sent.empty() && files(line(1), NONE) && gNoteFlushHoldMs == 0);
  // ... and as often where the Notecard refuses every note as it comes (here with an answer that
  // names an error, while it is still taken to be there), a note every 30 minutes.
  clean("12 ten days of notes the Notecard refuses as they come");
  notecard.accept = 0;
  notecard.refusal = FakeNotecard::ERROR_ANSWER;
  note(0);
  for (int minute = 1; minute <= 10 * 24 * 60; ++minute) {
    later(60000UL);
    if (minute % 30 == 0) note(minute / 30);
    loopPass();
  }
  CHECK(gRenames == 17 && notecard.sent.empty() && gNoteFlushHoldMs == 0 &&
        gNoteFlushRetryMs == NOTE_FLUSH_RETRY_MAX_MS);
  // ... and 13 times where it is buffered in the hour after a start: its passes double from
  // NOTE_FLUSH_RETRY_START_MS.
  clean("12 ten days of a note the Notecard refuses, buffered in the hour after a start");
  start();
  later(10 * 60000UL);
  notecard.accept = 0;
  note(1);
  for (int minute = 1; minute <= 10 * 24 * 60; ++minute) {
    later(60000UL);
    loopPass();
  }
  CHECK(gRenames == 13 && notecard.sent.empty() && files(line(1), NONE));
  // A give-up at the longest wait that keeps a note (the Notecard refused it): the note waits for
  // loop()'s retry, which comes with no publish.
  clean("12 a give-up that keeps a note: loop() sends it");
  threeNotesAtTheLongestWait();
  notecard.accept = 0;
  gLogReadsFailAfter = 1;
  flush();
  gLogReadsFailAfter = -1;
  CHECK(files(line(1), NONE) && printed("the notes it lacks are given up") && gNoteFlushHoldMs == 0);
  CHECK(gNoteFlushRetryMs == 2 * NOTE_FLUSH_RETRY_MS);
  notecard.accept = 1000000;
  later(2 * NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(order() == "1" && files(NONE, NONE) && gNoteFlushRetryMs == 0);

  // A flush that could not make its pass, with no wait: the next pass is due as after one that
  // sent no note, and loop() asks nothing before. Here the buffer does not open, the rewrite does
  // not open, or the look at the buffer fails twice (see tankalarm_posix_put_tmp_in_place()).
  for (int how = 0; how < 3; ++how) {
    clean(how == 0 ? "12 no pass: the buffer does not open"
                   : how == 1 ? "12 no pass: the rewrite does not open" : "12 no pass: the look at the buffer fails");
    note(1);
    later(NOTE_FLUSH_RETRY_MS);
    if (how == 0) gFopenFails = P_LOG;
    if (how == 1) gFopenFails = P_TMP;
    if (how == 2) {
      gStatFails = P_LOG;
      gStatFailsTimes = 2;
    }
    loopPass();
    gFopenFails.clear();
    CHECK(gStatFails.empty() && notecard.sent.empty() && files(line(1), NONE));
    CHECK(gNoteFlushHoldMs == 0 && gNoteFlushRetryMs == 2 * NOTE_FLUSH_RETRY_MS && !printed("next flush"));
    {
      const int callsBefore = gFileCalls;
      later(2 * NOTE_FLUSH_RETRY_MS - 1);
      loopPass();
      CHECK(notecard.sent.empty() && gFileCalls == callsBefore);
    }
    later(1);
    loopPass();
    CHECK(order() == "1" && files(NONE, NONE) && gNoteFlushRetryMs == 0);
  }
  // ... where none was due (here a buffer that was there all along, which an open had said was not,
  // so that the client knew of no note), the next is due NOTE_FLUSH_RETRY_MS after it,
  clean("12 no pass where no retry was due");
  put(LOG, line(1));
  gFopenFails = P_LOG;
  flush();
  gFopenFails.clear();
  CHECK(notecard.sent.empty() && gNoteFlushHoldMs == 0 && gNoteFlushRetryMs == NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS - 1);
  loopPass();
  CHECK(notecard.sent.empty());
  later(1);
  loopPass();
  CHECK(order() == "1" && files(NONE, NONE) && gNoteFlushRetryMs == 0);
  // ... as it is where no note waits and a publish's flush cannot look at the buffer,
  clean("12 no pass where no note waits: the look at the buffer fails");
  gStatFails = P_LOG;
  gStatFailsTimes = 2;
  flush();
  CHECK(gStatFails.empty() && notecard.sent.empty() && files(NONE, NONE));
  CHECK(gNoteFlushRetryMs == NOTE_FLUSH_RETRY_MS && gNoteFlushHoldMs == 0 &&
        gNoteFlushRetryFromMillis == hostMillis);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(gNoteFlushRetryMs == 0 && gNoteFlushHoldMs == 0 && files(NONE, NONE));
  // ... and where the wait after a pass that failed is over, a flush that could not make its pass
  // starts that wait again, as long as before: the flush a publish makes as well as loop()'s,
  clean("12 a publish flush after the wait, and the buffer does not open");
  note(1);
  note(2);
  notecard.accept = 1;
  gTmpCloseFails = true;
  flush();
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  later(NOTE_FLUSH_RETRY_MS);
  gFopenFails = P_LOG;
  flush();
  gFopenFails.clear();
  CHECK(order() == "1" && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS && !printed(nextFlushIn(2 * NOTE_FLUSH_RETRY_MS)));
  {
    const int callsBefore = gFileCalls;
    later(NOTE_FLUSH_RETRY_MS - 1);
    loopPass();
    CHECK(order() == "1" && gFileCalls == callsBefore);
  }
  later(1);
  loopPass();
  CHECK(order() == "1 1 2" && files(NONE, NONE) && gNoteFlushHoldMs == 0 && gNoteFlushRetryMs == 0);
  // ... and at the longest wait as well: it starts again as long as before, the longest.
  clean("12 the longest wait, and the buffer does not open");
  threeNotesAtTheLongestWait();
  notecard.accept = 1000000;
  gFopenFails = P_LOG;
  loopPass();
  gFopenFails.clear();
  CHECK(notecard.sent.empty() && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MAX_MS);
  later(NOTE_FLUSH_RETRY_MAX_MS - 1);
  loopPass();
  CHECK(notecard.sent.empty());
  later(1);
  loopPass();
  CHECK(order() == "1 2 3" && files(NONE, NONE));
  // A flush that could not make its pass leaves notes as they were: after a start they bring no
  // pass forward,
  clean("12 no pass after a start: notes still bring no pass forward");
  start();
  note(1);
  later(NOTE_FLUSH_RETRY_START_MS);
  gFopenFails = P_LOG;
  loopPass();
  gFopenFails.clear();
  CHECK(notecard.sent.empty() && gNoteFlushRetryMs == 2 * NOTE_FLUSH_RETRY_START_MS);
  later(NOTE_FLUSH_RETRY_MS);
  note(2);
  {
    const int callsBefore = gFileCalls;
    later(2 * NOTE_FLUSH_RETRY_START_MS - NOTE_FLUSH_RETRY_MS - 1);
    loopPass();
    CHECK(notecard.sent.empty() && gFileCalls == callsBefore);
  }
  later(1);
  loopPass();
  CHECK(order() == "1 2" && files(NONE, NONE));
  // ... and where they bring passes forward, they still do.
  clean("12 no pass where notes bring passes forward: they still do");
  refusedNote(1);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(2 * NOTE_FLUSH_RETRY_MS);
  loopPass();
  gFopenFails = P_LOG;
  flush();
  gFopenFails.clear();
  CHECK(gRenames == 2 && gNoteFlushHoldMs == 0 && gNoteFlushRetryMs == 8 * NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS);
  note(2);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(order() == "2" && gRenames == 3);

  // The wait after a pass that failed holds the retry back: here the retry for the notes is due
  // half way through it.
  clean("12 the wait after a pass that failed holds the retry back");
  note(1);
  note(2);
  later(NOTE_FLUSH_RETRY_MS / 2);
  notecard.accept = 1;
  gTmpCloseFails = true;
  flush();
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  CHECK(order() == "1" && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS);
  {
    const int callsBefore = gFileCalls;
    later(NOTE_FLUSH_RETRY_MS / 2);
    loopPass();
    later(NOTE_FLUSH_RETRY_MS / 2 - 1);
    loopPass();
    CHECK(order() == "1" && gFileCalls == callsBefore);
  }
  later(1);
  loopPass();
  CHECK(order() == "1 1 2" && files(NONE, NONE) && gNoteFlushHoldMs == 0 && gNoteFlushRetryMs == 0);

  // A start: nothing in memory tells of notes buffered before it, so loop() makes a pass
  // NOTE_FLUSH_RETRY_START_MS after it, an hour,
  clean("12 a start with notes buffered before it");
  CHECK(NOTE_FLUSH_RETRY_START_MS == 60UL * 60UL * 1000UL);
  note(1);
  note(2);
  start();
  {
    const int callsBefore = gFileCalls;
    later(NOTE_FLUSH_RETRY_START_MS - 1);
    loopPass();
    CHECK(notecard.sent.empty() && gFileCalls == callsBefore);
  }
  later(1);
  loopPass();
  CHECK(order() == "1 2" && files(NONE, NONE) && gNoteFlushRetryMs == 0);
  // ... where there are none, that pass finds no buffer, and loop() asks nothing more,
  clean("12 a start with no note buffered");
  start();
  later(NOTE_FLUSH_RETRY_START_MS);
  {
    const int callsBefore = gFileCalls;
    loopPass();
    CHECK(gFileCalls > callsBefore && gNoteFlushRetryMs == 0 && gNoteFlushHoldMs == 0);
  }
  {
    const int callsBefore = gFileCalls;
    later(NOTE_FLUSH_RETRY_MAX_MS);
    loopPass();
    CHECK(gFileCalls == callsBefore && notecard.sent.empty() && files(NONE, NONE));
  }
  // ... nor where the client has no file system (its mount failed at the start): the pass due then
  // ends the retry, and loop() asks nothing more,
  clean("12 a start with no file system");
  start();
  mbedFS = nullptr;
  later(NOTE_FLUSH_RETRY_START_MS);
  {
    const int callsBefore = gFileCalls;
    loopPass();
    CHECK(gFileCalls == callsBefore && gNoteFlushRetryMs == 0 && gNoteFlushHoldMs == 0);
  }
  mbedFS = &gFsToken;
  // ... and a client that restarts more often makes no such pass: here a note the Notecard refuses,
  // and a start every 59 minutes for a day.
  clean("12 a client that keeps restarting");
  refusedNote(1);
  start();
  for (int minute = 1; minute <= 24 * 60; ++minute) {
    later(60000UL);
    if (minute % 59 == 0) start();
    loopPass();
  }
  CHECK(gRenames == 0 && notecard.sent.empty() && files(refusedLine(1), NONE));
  // ... nor one that buffers a note at each start that the Notecard refuses: notes bring no pass
  // forward after a start, until a pass sends one or no note waits,
  clean("12 a client that keeps restarting, with a note at each start that is refused");
  notecard.accept = 0;
  start();
  note(0);
  for (int minute = 1; minute <= 24 * 60; ++minute) {
    later(60000UL);
    if (minute % 59 == 0) {
      start();
      note(minute / 59);
    }
    loopPass();
  }
  CHECK(gRenames == 0 && notecard.sent.empty());
  // ... and where it restarts less often, it makes the pass each start makes, and no other: once an
  // hour at most.
  clean("12 a client that restarts every 61 minutes, with a note at each start that is refused");
  notecard.accept = 0;
  start();
  note(0);
  for (int minute = 1; minute <= 24 * 60; ++minute) {
    later(60000UL);
    if (minute % 61 == 0) {
      start();
      note(minute / 61);
    }
    loopPass();
  }
  CHECK(gRenames == 23 && notecard.sent.empty());
  // Where no note waits, notes bring passes forward again: here after a start whose pass finds no
  // buffer, or leaves no note (the buffer held only a line that is no note).
  for (int how = 0; how < 2; ++how) {
    clean(how == 0 ? "12 a start whose pass finds no buffer: notes bring passes forward again"
                   : "12 a start whose pass leaves no note: notes bring passes forward again");
    start();
    if (how == 1) put(LOG, "no note\n");
    later(NOTE_FLUSH_RETRY_START_MS);
    loopPass();
    CHECK(files(NONE, NONE) && notecard.sent.empty() && gNoteFlushRetryMs == 0);
    refusedNote(1);
    later(NOTE_FLUSH_RETRY_MS);
    loopPass();
    later(2 * NOTE_FLUSH_RETRY_MS);
    loopPass();
    CHECK(gRenames == 2 && gNoteFlushRetryMs == 4 * NOTE_FLUSH_RETRY_MS);
    later(NOTE_FLUSH_RETRY_MS);
    note(2);  // the pass was due 3 * NOTE_FLUSH_RETRY_MS from now
    later(NOTE_FLUSH_RETRY_MS);
    loopPass();
    CHECK(order() == "2" && gRenames == 3 && files(refusedLine(1), NONE));
  }
  // So they do after a pass that sends notes: here one that stops at its limit (of 20 lines, the
  // first of them the empty one that a note begins with after a start), also where the pass after
  // it sends none.
  clean("12 a start whose pass stops at its limit: notes bring passes forward again");
  start();
  for (int i = 1; i <= 25; ++i) note(i);
  later(NOTE_FLUSH_RETRY_START_MS);
  loopPass();
  CHECK(notecard.sent.size() == 19 && gNoteFlushRetryMs == NOTE_FLUSH_RETRY_START_MS);
  notecard.accept = 0;
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(notecard.sent.size() == 19 && gNoteFlushRetryMs == 2 * NOTE_FLUSH_RETRY_START_MS);
  notecard.accept = 1000000;
  later(NOTE_FLUSH_RETRY_MS);
  note(26);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(notecard.sent.size() == 26 && files(NONE, NONE));

  // The retry counts its time across the wrap of millis() as well,
  clean("12 the retry across the wrap of millis()");
  hostMillis = ~0UL - NOTE_FLUSH_RETRY_MS / 2;
  note(1);
  loopPass();
  later(NOTE_FLUSH_RETRY_MS - 1);
  CHECK(millis() < NOTE_FLUSH_RETRY_MS);  // the clock has wrapped
  loopPass();
  CHECK(notecard.sent.empty());
  later(1);
  loopPass();
  CHECK(order() == "1" && files(NONE, NONE));
  // ... and so does a note that brings the pass forward.
  clean("12 a note brings the pass forward across the wrap of millis()");
  hostMillis = ~0UL - 10 * NOTE_FLUSH_RETRY_MS;
  refusedNote(1);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(2 * NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(4 * NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(gRenames == 3 && gNoteFlushRetryMs == 8 * NOTE_FLUSH_RETRY_MS);
  later(4 * NOTE_FLUSH_RETRY_MS);
  CHECK(millis() < NOTE_FLUSH_RETRY_MS);  // the clock has wrapped
  note(2);
  later(NOTE_FLUSH_RETRY_MS - 1);
  loopPass();
  CHECK(gRenames == 3 && notecard.sent.empty());
  later(1);
  loopPass();
  CHECK(order() == "2" && gRenames == 4 && files(refusedLine(1), NONE));
  // ... and a note that comes before the wrap brings forward a pass that is due after it.
  clean("12 a note before the wrap of millis() brings forward a pass due after it");
  hostMillis = ~0UL - 10 * NOTE_FLUSH_RETRY_MS;
  refusedNote(1);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(2 * NOTE_FLUSH_RETRY_MS);
  loopPass();
  later(4 * NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(gRenames == 3 && gNoteFlushRetryMs == 8 * NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS);
  CHECK(millis() > ~0UL - 3 * NOTE_FLUSH_RETRY_MS);  // the clock has not wrapped; the pass is due after it has
  note(2);
  later(NOTE_FLUSH_RETRY_MS - 1);
  loopPass();
  CHECK(gRenames == 3 && notecard.sent.empty());
  later(1);
  loopPass();
  CHECK(order() == "2" && gRenames == 4 && files(refusedLine(1), NONE));

  // Without the Notecard loop() makes no pass, and the pass stays due however long the Notecard is
  // away: the time since the retry was set grows no further (on the client millis() starts again
  // from 0 after 49.7 days, and a pass due for longer would seem to wait again). It is made as soon
  // as the Notecard is back.
  clean("12 the retry while the Notecard is away");
  note(1);
  gNotecardAvailable = false;
  {
    const int callsBefore = gFileCalls;
    later(NOTE_FLUSH_RETRY_MS);
    loopPass();
    later(NOTE_FLUSH_RETRY_MAX_MS);
    loopPass();
    CHECK(notecard.sent.empty() && gFileCalls == callsBefore && gNoteFlushRetryMs == NOTE_FLUSH_RETRY_MS);
    CHECK(millis() - gNoteFlushRetryFromMillis == NOTE_FLUSH_RETRY_MS);
  }
  gNotecardAvailable = true;
  loopPass();
  CHECK(order() == "1" && files(NONE, NONE));
  // ... while one that is not due yet when the Notecard goes away keeps its time: the Notecard's
  // return (here by a way that makes no flush) brings it no nearer.
  clean("12 a retry not due yet while the Notecard is away");
  refusedNote(1);
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  CHECK(gRenames == 1 && notecard.sent.empty() && gNoteFlushRetryMs == 2 * NOTE_FLUSH_RETRY_MS);
  gNotecardAvailable = false;
  later(NOTE_FLUSH_RETRY_MS);
  loopPass();
  gNotecardAvailable = true;
  loopPass();
  later(NOTE_FLUSH_RETRY_MS - 1);
  loopPass();
  CHECK(gRenames == 1);
  later(1);
  loopPass();
  CHECK(gRenames == 2 && gNoteFlushRetryMs == 4 * NOTE_FLUSH_RETRY_MS);
  // So does a wait after a pass that failed, once it is over: the flush the Notecard's return makes
  // is not held back either.
  clean("12 a wait that ends while the Notecard is away stays over");
  note(1);
  note(2);
  notecard.accept = 1;
  gTmpCloseFails = true;
  flush();
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  CHECK(order() == "1" && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS);
  gNotecardAvailable = false;
  {
    const int callsBefore = gFileCalls;
    later(NOTE_FLUSH_RETRY_MS);
    loopPass();
    later(NOTE_FLUSH_RETRY_MAX_MS);
    loopPass();
    CHECK(order() == "1" && gFileCalls == callsBefore && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS);
    CHECK(millis() - gNoteFlushFailedMillis == NOTE_FLUSH_RETRY_MS);
  }
  gNotecardAvailable = true;
  flush();
  CHECK(order() == "1 1 2" && files(NONE, NONE) && gNoteFlushHoldMs == 0 && gNoteFlushRetryMs == 0);
  // ... while one that is not over yet when the Notecard goes away runs on: it holds back the flush
  // that the Notecard's return makes.
  clean("12 a wait not over yet while the Notecard is away");
  note(1);
  note(2);
  notecard.accept = 1;
  gTmpCloseFails = true;
  flush();
  gTmpCloseFails = false;
  notecard.accept = 1000000;
  CHECK(order() == "1" && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS);
  gNotecardAvailable = false;
  later(NOTE_FLUSH_RETRY_MS / 2);
  loopPass();
  gNotecardAvailable = true;
  flush();
  CHECK(order() == "1" && gNoteFlushHoldMs == NOTE_FLUSH_RETRY_MS);
  later(NOTE_FLUSH_RETRY_MS / 2 - 1);
  loopPass();
  CHECK(order() == "1");
  later(1);
  loopPass();
  CHECK(order() == "1 1 2" && files(NONE, NONE));

  // 13. Whatever happened above, the firmware never read a pending_notes.tmp, never wrote one
  //     while there was no buffer beside it, started no new buffer beside a .tmp that was all
  //     there was, renamed nothing but the .tmp into the buffer's place,
  //     a start opened no buffer and removed no .tmp that was all there was, no call read the
  //     buffer again after a read of it had failed or left a file open, none changed the folder
  //     or opened the buffer to read it right after a file call that failed (but for the close of
  //     a rewrite, which is held to what the rewrite holds: see h_fclose()), and no other file was
  //     made for the note buffer.
  clean("end");
  CHECK(gBad.empty());
  for (const std::string &b : gBad) fprintf(stderr, "  never: %s\n", b.c_str());
  CHECK(noStrayFiles());

  if (failures) {
    fprintf(stderr, "note_buffer: %d of %d checks failed\n", failures, checks);
    return 1;
  }
  printf("note_buffer: all %d checks passed\n", checks);
  return 0;
}
