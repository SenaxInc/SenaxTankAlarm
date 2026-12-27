// Host tests for a file left only in its .tmp, in TankAlarm-112025-Common/src/TankAlarm_Platform.h:
// tankalarm_posix_fopen_saved(), tankalarm_posix_read_whole(), tankalarm_posix_put_tmp_in_place(),
// and what tankalarm_posix_write_file_atomic() and the boot's recovery
// (tankalarm_posix_recover_tmp(), through tankalarm_posix_cleanup_tmp_files()) do with such a
// file; with tankalarm_posix_file_size(), through which they look at a file's size. And for two
// functions of the server sketch that have rules of their own on top of these helpers:
// readFileToBuffer(), which reads the files that the FTP backup uploads, and
// clearFtpBackupMarker(), which removes that backup's marker and its .tmp. They are the sketch's
// own text, lifted by name into the build folder (see the Makefile).
//
// The writer writes <file>.tmp and renames it over <file>. When that rename fails while <file> is
// not there, the .tmp is the file's only copy, and the boot's .tmp recovery may fail to rename it
// too. Before these helpers the loaders then found no file, and the client or server started with
// its defaults and wrote them over that .tmp: the saved config was lost. Now such a .tmp is read as
// the file, and a write puts it in the file's place first, or writes nothing.
//
// A .tmp with nothing in it (made, and never closed with anything written) is no copy of anything:
// it is not read as the file and not put in its place. Where a .tmp is to be renamed or removed,
// its size is the one stat() gives: it is not opened for that.
//
// stat(), fopen(), fseek(), rename() and remove() go through the wrappers below, which
// can make them fail for one path, or every rename or remove fail; so do the reads (fgetc() and
// fread(), with ferror()) and malloc(), and ftell(), which can tell a file's size short of what
// the file holds. fclose() goes through a wrapper that counts the files left open, and cannot be
// made to fail: no check here sees the writer after a close that failed. rename() and remove()
// also count the files that are still
// open on a path they move or take away: LittleFS guards no file that is open twice, and a reader
// goes on reading blocks that are no longer the file's. The reads and seeks count the calls made
// on a file after a read of it failed: LittleFS keeps what a failed read left in the file's cache
// as if it were the block's bytes, so such a file is closed, and not read again. And the calls
// that change the folder (a rename, a removal, an open that writes) count those made right after
// a call that failed: after a read of the folder that failed, LittleFS can show the next call the
// folder as it was one change earlier, and a change made from there writes that earlier state
// back. A look made right after such a call can be answered from that earlier folder too: stat()
// can be made to say then that a file holds nothing, as LittleFS says of a file whose close was
// the folder's last change, that a file is there which has been taken away since, or (as an
// fopen() that reads can too) that a file which is there is not. It can also
// be made to tell no kind and no bytes of a file, as LittleFS does of one whose rename stopped
// half way, and a rename can be made to leave the old name behind when it has moved the file and
// reports that it failed. The files themselves are real, in a folder of the test's own.
//
//   file_in_tmp_test <folder>     writes its files into <folder>, which it makes

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>

#include "Arduino.h"

namespace fault {

std::string statPath;   // stat() of this path fails with statErrno, ...
int statErrno = 0;
int statsToPass = 0;    // ... after so many that went through, ...
int statsToFail = -1;   // ... this many times (-1: every time)
int statAlsoFailsAt = 0; // ... and the stat() of that path with this number as well (from 1; 0: none)
int statsOfPath = 0;    // stat()s of that path so far
// A stat() made right after a call that failed says of a file that is there that it holds nothing
// (the folder as it was one change earlier, before the file was closed), ...
bool lookAfterFailedCallIsStale = false;
// ... and of this path, when it is not there, that it is, with nothing in it (the folder before it
// was taken away)
std::string staleLookSeesPath;
// ... and of this path, which is there, that it is not: to a stat(), and to an fopen() that reads
// (the folder before the file came, or another folder's block that passed for this one's)
std::string staleLookMissesPath;
// stat() of this path tells no kind of file and no bytes, whatever the file holds
std::string statSaysNoKindPath;
int stats = 0;          // stat()s made
std::string fopenPath;  // fopen() of this path fails with fopenErrno, ...
int fopenErrno = 0;
int fopensToPass = 0;   // ... after so many that were not failed here
bool renamesFail = false;       // every rename fails with EIO, and leaves the files as they were
bool renameMovesThenFails = false;  // a rename moves the file, and then reports EIO: ...
int renamesToMoveThenFail = -1;     // ... this many times (-1: every time), ...
// ... and leaves the old name behind: with a byte in it, ...
bool movedFileKeepsItsOldName = false;
bool oldNameIsLeftEmpty = false;    // ... or with none, ...
// ... and from then on stat() tells no kind of it and no bytes. (That is how LittleFS shows the
// old name when a rename stops in its last step: before that rename it was a plain file.)
bool oldNameIsLeftOfNoKind = false;
int renames = 0;                // renames tried
bool removesFail = false;       // every remove fails with removeErrno, and leaves the file
std::string removeFailsPath;    // remove() of this path fails with removeErrno, and leaves the file
int removeErrno = EIO;          // the error of a removal that is made to fail
int removes = 0;                // removals tried
std::string removed;            // the paths that were removed, in order, a blank after each
int opensToWrite = 0;           // fopen()s that write
std::string opened;             // the last path fopen() opened
bool seeksToEndFail = false;    // fseek(..., SEEK_END) fails
std::string seekToStartFailsPath;  // fseek(..., 0, SEEK_SET) of this path fails with seekErrno, ...
int seeksToStartToFail = -1;    // ... this many times (-1: every time), ...
int seeksToStartToPass = 0;     // ... after so many that went through
int seekErrno = EIO;
std::string readsFailPath;      // fgetc() of this path fails, and ferror() says so
// A seek of this path says 0 and leaves a read error behind, as when the C library read the
// file's block for the seek and that read failed: to the end, ...
std::string seekToEndLeavesErrorPath;
std::string seekToStartLeavesErrorPath;  // ... or to the start, ...
int seeksToStartBeforeTheError = 0;      // ... after so many seeks to the start that left none
std::string freadShortPath;     // fread() of this path hands on half of what was asked, ...
bool freadShortIsAnError = true;  // ... with a read error, or without (the file ended early)
std::string freadFullWithErrorPath;  // fread() of this path hands on all, and leaves a read error
std::string measuresShortPath;  // ftell() of this path says no more than measuresAtMost: the file ...
long measuresAtMost = 0;        // ... then measures less than it holds
std::string measuresLongPath;   // ftell() of this path, past its start, says measuresExtra more: the ...
long measuresExtra = 0;         // ... file then measures more than it holds
bool mallocFails = false;       // malloc() has no memory
int filesOpen = 0;              // fopen()s not yet fclose()d
int openOnMoved = 0;            // files open on a path as it was renamed, renamed over or removed
int afterReadError = 0;         // reads and seeks of a file after a read of it had failed
int fopens = 0;                 // fopen()s tried, to read or to write
bool lastCallFailed = false;    // the last stat(), fopen(), rename() or remove() failed (not ENOENT)
int changesAfterFailedCall = 0; // renames, removals and opens to write made right after such a call
// Opens to write of a path that stat() shows as no kind of file. On LittleFS that open works, and
// the close of the file stops the device (an assertion): the helpers take such a .tmp away first.
int opensOfNoKind = 0;
std::map<FILE *, std::string> paths;  // the path of each open file
std::set<FILE *> readErrors;    // files whose read was made to fail

void reset() {
  statPath.clear();
  statErrno = 0;
  statsToPass = 0;
  statsToFail = -1;
  statAlsoFailsAt = 0;
  statsOfPath = 0;
  lookAfterFailedCallIsStale = false;
  staleLookSeesPath.clear();
  staleLookMissesPath.clear();
  statSaysNoKindPath.clear();
  stats = 0;
  fopenPath.clear();
  fopenErrno = 0;
  fopensToPass = 0;
  renamesFail = false;
  renameMovesThenFails = false;
  renamesToMoveThenFail = -1;
  movedFileKeepsItsOldName = false;
  oldNameIsLeftEmpty = false;
  oldNameIsLeftOfNoKind = false;
  renames = 0;
  removesFail = false;
  removeFailsPath.clear();
  removeErrno = EIO;
  removes = 0;
  removed.clear();
  opensToWrite = 0;
  opened.clear();
  seeksToEndFail = false;
  seekToStartFailsPath.clear();
  seeksToStartToFail = -1;
  seeksToStartToPass = 0;
  seekErrno = EIO;
  readsFailPath.clear();
  seekToEndLeavesErrorPath.clear();
  seekToStartLeavesErrorPath.clear();
  seeksToStartBeforeTheError = 0;
  freadShortPath.clear();
  freadShortIsAnError = true;
  freadFullWithErrorPath.clear();
  measuresShortPath.clear();
  measuresAtMost = 0;
  measuresLongPath.clear();
  measuresExtra = 0;
  mallocFails = false;
  lastCallFailed = false;
}

// Called by every stat(), fopen(), rename() and remove() as it starts: `changes` says whether the
// call changes the folder. noteFailure() is called by one that failed: "no such file" is an
// answer, and no failure.
static void noteCall(bool changes) {
  if (changes && lastCallFailed) {
    ++changesAfterFailedCall;
  }
  lastCallFailed = false;
}
static void noteFailure() {
  if (errno != ENOENT) {
    lastCallFailed = true;
  }
}

static bool isOpenOn(FILE *fp, const std::string &path) {
  const auto it = paths.find(fp);
  return !path.empty() && it != paths.end() && it->second == path;
}

static void countOpenOn(const char *path) {
  for (const auto &open : paths) {
    if (open.second == path) {
      ++openOnMoved;
    }
  }
}

static void countAfterReadError(FILE *fp) {
  if (readErrors.count(fp) != 0) {
    ++afterReadError;
  }
}

}  // namespace fault

// A path that the sketch's own text names is "/fs/" and a name (clearFtpBackupMarker()): here
// that file is in the folder the test works from. Every other path is taken as it is, also one
// of a folder handed to the test that itself begins with "/fs/".
static const char *local(const char *path) {
  return (strncmp(path, "/fs/", 4) == 0 && strchr(path + 4, '/') == nullptr) ? path + 4 : path;
}

static int test_stat(const char *path, struct stat *st) {
  path = local(path);
  const bool afterFailedCall = fault::lastCallFailed;
  ++fault::stats;
  fault::noteCall(false);
  if (!fault::statPath.empty() && fault::statPath == path && ++fault::statsOfPath == fault::statAlsoFailsAt) {
    errno = fault::statErrno;
    fault::noteFailure();
    return -1;
  }
  if (!fault::statPath.empty() && fault::statPath == path && fault::statsToFail != 0) {
    if (fault::statsToPass > 0) {
      --fault::statsToPass;
    } else {
      if (fault::statsToFail > 0) {
        --fault::statsToFail;
      }
      errno = fault::statErrno;
      fault::noteFailure();
      return -1;
    }
  }
  if (afterFailedCall && !fault::staleLookMissesPath.empty() && fault::staleLookMissesPath == path) {
    errno = ENOENT;  // an answer, and no failure: the look after it is told of the folder as it is
    return -1;
  }
  const int rc = stat(path, st);
  if (rc != 0) {
    if (errno == ENOENT && afterFailedCall && fault::staleLookSeesPath == path) {
      memset(st, 0, sizeof(*st));
      st->st_mode = S_IFREG | 0644;
      return 0;
    }
    fault::noteFailure();
  } else if (fault::statSaysNoKindPath == path) {
    st->st_mode = 0;
    st->st_size = 0;
  } else if (afterFailedCall && fault::lookAfterFailedCallIsStale) {
    st->st_size = 0;
  }
  return rc;
}

static FILE *test_fopen(const char *path, const char *mode) {
  path = local(path);
  const bool writes = strchr(mode, 'w') != nullptr || strchr(mode, 'a') != nullptr;
  const bool afterFailedCall = fault::lastCallFailed;
  ++fault::fopens;
  fault::noteCall(writes);
  if (!fault::fopenPath.empty() && fault::fopenPath == path) {
    if (fault::fopensToPass > 0) {
      --fault::fopensToPass;
    } else {
      errno = fault::fopenErrno;
      fault::noteFailure();
      return nullptr;
    }
  }
  if (!writes && afterFailedCall && !fault::staleLookMissesPath.empty() &&
      fault::staleLookMissesPath == path) {
    errno = ENOENT;
    return nullptr;
  }
  if (writes) {
    ++fault::opensToWrite;
    struct stat real;
    if (!fault::statSaysNoKindPath.empty() && fault::statSaysNoKindPath == path &&
        stat(path, &real) == 0) {
      ++fault::opensOfNoKind;
    }
  }
  FILE *fp = fopen(path, mode);
  if (fp != nullptr) {
    fault::opened = path;
    ++fault::filesOpen;
    fault::paths[fp] = path;
  } else {
    fault::noteFailure();
  }
  return fp;
}

static int test_fclose(FILE *fp) {
  --fault::filesOpen;
  fault::paths.erase(fp);
  fault::readErrors.erase(fp);
  return fclose(fp);
}

static int test_fseek(FILE *fp, long offset, int whence) {
  fault::countAfterReadError(fp);
  if (fault::seeksToEndFail && whence == SEEK_END) {
    errno = EIO;
    return -1;
  }
  if (whence == SEEK_SET && offset == 0 && fault::isOpenOn(fp, fault::seekToStartFailsPath) &&
      fault::seeksToStartToFail != 0) {
    if (fault::seeksToStartToPass > 0) {
      --fault::seeksToStartToPass;
    } else {
      if (fault::seeksToStartToFail > 0) {
        --fault::seeksToStartToFail;
      }
      errno = fault::seekErrno;
      return -1;
    }
  }
  const int sought = fseek(fp, offset, whence);
  if (sought != 0) {
    return sought;
  }
  if (whence == SEEK_END && fault::isOpenOn(fp, fault::seekToEndLeavesErrorPath)) {
    fault::readErrors.insert(fp);
    errno = EIO;
  }
  if (whence == SEEK_SET && offset == 0 && fault::isOpenOn(fp, fault::seekToStartLeavesErrorPath)) {
    if (fault::seeksToStartBeforeTheError > 0) {
      --fault::seeksToStartBeforeTheError;
    } else {
      fault::readErrors.insert(fp);
      errno = EIO;
    }
  }
  return 0;
}

// A read that fails leaves the file where it is, and ferror() tells it from the end of the file.
static int test_fgetc(FILE *fp) {
  fault::countAfterReadError(fp);
  if (!fault::isOpenOn(fp, fault::readsFailPath)) {
    return fgetc(fp);
  }
  fault::readErrors.insert(fp);
  errno = EIO;
  return EOF;
}

static size_t test_fread(void *buf, size_t size, size_t count, FILE *fp) {
  fault::countAfterReadError(fp);
  if (fault::isOpenOn(fp, fault::freadFullWithErrorPath)) {
    const size_t got = fread(buf, size, count, fp);
    fault::readErrors.insert(fp);
    errno = EIO;
    return got;
  }
  if (!fault::isOpenOn(fp, fault::freadShortPath)) {
    return fread(buf, size, count, fp);
  }
  if (fault::freadShortIsAnError) {
    fault::readErrors.insert(fp);
    errno = EIO;
  }
  return fread(buf, size, count / 2, fp);
}

// A place that is told short of where the file is: its size, when asked for at its end.
static long test_ftell(FILE *fp) {
  const long at = ftell(fp);
  if (at > fault::measuresAtMost && fault::isOpenOn(fp, fault::measuresShortPath)) {
    return fault::measuresAtMost;
  }
  if (at > 0 && fault::isOpenOn(fp, fault::measuresLongPath)) {
    return at + fault::measuresExtra;
  }
  return at;
}

static void *test_malloc(size_t size) {
  if (fault::mallocFails) {
    errno = ENOMEM;
    return nullptr;
  }
  return malloc(size);
}

static int test_ferror(FILE *fp) {
  return (fault::readErrors.count(fp) != 0 || ferror(fp) != 0) ? 1 : 0;
}

static int test_rename(const char *from, const char *to) {
  from = local(from);
  to = local(to);
  ++fault::renames;
  fault::noteCall(true);
  fault::countOpenOn(from);
  fault::countOpenOn(to);
  if (fault::renamesFail) {
    errno = EIO;
    fault::noteFailure();
    return -1;
  }
  int renamed = rename(from, to);
  if (renamed == 0 && fault::renameMovesThenFails && fault::renamesToMoveThenFail != 0) {
    if (fault::renamesToMoveThenFail > 0) {
      --fault::renamesToMoveThenFail;
    }
    if (fault::movedFileKeepsItsOldName) {
      FILE *left = fopen(from, "wb");
      if (left == nullptr) {
        perror(from);
        exit(2);
      }
      if (!fault::oldNameIsLeftEmpty) {
        fputc('x', left);
      }
      fclose(left);
      if (fault::oldNameIsLeftOfNoKind) {
        fault::statSaysNoKindPath = from;
      }
    }
    errno = EIO;
    renamed = -1;
  }
  if (renamed != 0) {
    fault::noteFailure();
  }
  return renamed;
}

static int test_remove(const char *path) {
  path = local(path);
  ++fault::removes;
  fault::noteCall(true);
  fault::countOpenOn(path);
  if (fault::removesFail || (!fault::removeFailsPath.empty() && fault::removeFailsPath == path)) {
    errno = fault::removeErrno;
    fault::noteFailure();
    return -1;
  }
  const int removed = remove(path);
  if (removed != 0) {
    fault::noteFailure();
  } else {
    fault::removed += std::string(path) + " ";
    if (fault::statSaysNoKindPath == path) {
      fault::statSaysNoKindPath.clear();  // the entry of no kind went with it
    }
  }
  return removed;
}

// Only calls are replaced: "struct stat" stays as it is. The system headers are in already.
#define stat(path, st) test_stat(path, st)
#define fopen test_fopen
#define fclose test_fclose
#define fseek test_fseek
#define ftell test_ftell
#define fgetc test_fgetc
#define fread test_fread
#define ferror test_ferror
#define rename test_rename
#define remove test_remove
#define malloc test_malloc
#define TANKALARM_POSIX_FILE_IO_AVAILABLE
#include "TankAlarm_Platform.h"

// The server's reader for its FTP backup and the clear of that backup's marker, lifted from the
// sketch (see the Makefile): their file calls go through the same wrappers. The sketch's
// buildLocalPath() puts "/fs" before a path; here the files are in the folder that the test
// works from. The clear asks only whether a file system is mounted: mbedFS stands for it.
static void buildLocalPath(const char *relativePath, char *out, size_t outSize) {
  snprintf(out, outSize, "%s", (relativePath[0] == '/') ? relativePath + 1 : relativePath);
}
static int gMountedFs = 0;
static void *mbedFS = &gMountedFs;
#define FILESYSTEM_AVAILABLE
#define ARDUINO_ARCH_MBED  // the branch that the Opta builds
#include <file_in_tmp_lifted.inc>
#undef stat
#undef fopen
#undef fclose
#undef fseek
#undef ftell
#undef fgetc
#undef fread
#undef ferror
#undef rename
#undef remove
#undef malloc

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                     \
  do {                                                                  \
    ++checks;                                                           \
    if (!(cond)) {                                                      \
      ++failures;                                                       \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
    }                                                                   \
  } while (0)

static bool exists(const std::string &path) {
  struct stat st;
  return stat(path.c_str(), &st) == 0;
}

static std::string contents(const std::string &path) {
  std::string text;
  FILE *fp = fopen(path.c_str(), "rb");
  if (fp == nullptr) {
    return "(none)";
  }
  char buf[256];
  size_t got;
  while ((got = fread(buf, 1, sizeof(buf), fp)) > 0) {
    text.append(buf, got);
  }
  fclose(fp);
  return text;
}

static void put(const std::string &path, const std::string &text) {
  FILE *fp = fopen(path.c_str(), "wb");
  if (fp == nullptr) {
    perror(path.c_str());
    exit(2);
  }
  fwrite(text.data(), 1, text.size(), fp);
  fclose(fp);
}

static void clear(const std::string &path) {
  remove(path.c_str());
  remove((path + ".tmp").c_str());
}

// What tankalarm_posix_fopen_saved() opens, read to the end: "(none)" when it opens nothing.
static std::string readSaved(const std::string &path, int *err = nullptr) {
  Serial.printed.clear();
  FILE *fp = tankalarm_posix_fopen_saved(path.c_str(), "r");
  if (err != nullptr) {
    *err = (fp == nullptr) ? errno : 0;
  }
  if (fp == nullptr) {
    return "(none)";
  }
  std::string text;
  char buf[256];
  size_t got;
  while ((got = fread(buf, 1, sizeof(buf), fp)) > 0) {
    text.append(buf, got);
  }
  test_fclose(fp);  // opened through the helper, so through test_fopen()
  return text;
}

static bool write(const std::string &path, const std::string &text) {
  Serial.printed.clear();
  return tankalarm_posix_write_file_atomic(path.c_str(), text.data(), text.size());
}

static bool printedHas(const char *text) { return Serial.printed.find(text) != std::string::npos; }

// A path of exactly `length` characters for a file in the folder of `path`: the folder's own path
// is made longer with "./".
static std::string pathOfLength(const std::string &path, size_t length) {
  std::string padded = path.substr(0, path.rfind('/') + 1);
  if (padded.size() + 1 > length) {
    fprintf(stderr, "the test's folder has too long a path for this test\n");
    exit(2);
  }
  while (padded.size() + 2 < length) {
    padded += "./";
  }
  padded += std::string(length - padded.size(), 'f');
  return padded;
}

// The boot's recovery, as the client and the server call it for their files.
static void bootCleanup(const std::string &path) {
  const char *paths[] = {path.c_str()};
  Serial.printed.clear();
  tankalarm_posix_cleanup_tmp_files(paths, 1);
}

static void testFopenSaved(const std::string &path, const std::string &tmp) {
  fault::reset();
  clear(path);
  int err = 0;

  // Neither is there: nothing opens, and errno says so.
  CHECK(readSaved(path, &err) == "(none)");
  CHECK(err == ENOENT);
  CHECK(Serial.printed.empty());

  // The file alone, and the file with a .tmp beside it (a save that never took its place): the
  // file is read, never the .tmp.
  put(path, "file");
  CHECK(readSaved(path) == "file");
  CHECK(Serial.printed.empty());
  put(tmp, "newer save that never took the file's place");
  CHECK(readSaved(path) == "file");
  CHECK(fault::opened == path);
  CHECK(Serial.printed.empty());

  // The .tmp alone is the file, as the rename would have made it, and the serial log says so.
  remove(path.c_str());
  CHECK(readSaved(path) == "newer save that never took the file's place");
  CHECK(fault::opened == tmp);
  CHECK(printedHas("Only in its .tmp"));
  CHECK(exists(tmp) && !exists(path));  // reading moves nothing
  CHECK(fault::renames == 0);

  // A file that is there and does not open is not "not there": its .tmp is not read for it.
  put(path, "file");
  fault::fopenPath = path;
  fault::fopenErrno = EIO;
  CHECK(readSaved(path, &err) == "(none)");
  CHECK(err == EIO);
  fault::reset();
  // ... whatever the open's error, and also where a look at the folder would say that the file is
  // not there. A look made here would follow the open that failed, and can be told of the folder
  // as it was one change earlier: the .tmp beside the file would then be read for it. The open's
  // own error is the answer, and nothing more is opened.
  fault::fopenPath = path;
  fault::fopenErrno = EACCES;
  fault::staleLookMissesPath = path;
  fault::fopens = 0;
  CHECK(readSaved(path, &err) == "(none)" && err == EACCES);
  CHECK(fault::fopens == 1);
  fault::reset();

  // "Not there" is asked a second time before the .tmp is read for the file. An open made right
  // after a call that failed can be told of the folder as it was one change earlier, where the
  // file is not. The file is there all the same, the look that follows the open says so, and it
  // is the file that is read, not the .tmp beside it.
  const std::string other = path + ".other";
  fault::staleLookMissesPath = path;
  fault::statPath = other;
  fault::statErrno = EIO;
  CHECK(tankalarm_posix_path_state(other.c_str()) == -1);  // a call that fails, just before
  fault::fopens = 0;
  CHECK(readSaved(path, &err) == "file" && err == 0);
  CHECK(fault::opened == path && fault::fopens == 2);
  CHECK(Serial.printed.empty());
  fault::reset();
  // A file that this look finds and that still does not open is there and not read: never
  // ENOENT, and never its .tmp.
  fault::fopenPath = path;
  fault::fopenErrno = ENOENT;
  fault::fopens = 0;
  CHECK(readSaved(path, &err) == "(none)" && err == EIO);
  CHECK(fault::fopens == 2 && fault::opened.empty());
  fault::reset();
  // ... the error of that second open is the one handed on, where it names one,
  put(path, "file");
  fault::staleLookMissesPath = path;
  fault::statPath = other;
  fault::statErrno = EIO;
  CHECK(tankalarm_posix_path_state(other.c_str()) == -1);  // a call that fails, just before
  fault::fopenPath = path;
  fault::fopenErrno = EACCES;
  fault::fopensToPass = 1;  // the first open is told "not there"; the second fails
  fault::fopens = 0;
  CHECK(readSaved(path, &err) == "(none)" && err == EACCES);
  CHECK(fault::fopens == 2 && fault::opened.empty());
  fault::reset();
  // ... and where it names none, the caller is still told one: never 0.
  fault::staleLookMissesPath = path;
  fault::statPath = other;
  fault::statErrno = EIO;
  CHECK(tankalarm_posix_path_state(other.c_str()) == -1);  // a call that fails, just before
  fault::fopenPath = path;
  fault::fopenErrno = 0;
  fault::fopensToPass = 1;  // the first open is told "not there"; the second fails, with no error
  fault::fopens = 0;
  err = -1;
  CHECK(readSaved(path, &err) == "(none)" && err == EIO);
  CHECK(fault::fopens == 2 && fault::opened.empty());
  fault::reset();
  // Where the look cannot tell, nothing more is opened: the .tmp may not be the file.
  remove(path.c_str());
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::fopens = 0;
  CHECK(readSaved(path, &err) == "(none)" && err == EIO);
  CHECK(fault::fopens == 1);
  fault::reset();
  // ... also where that look fails and names no error: the caller is still told one, never 0
  // and never ENOENT, which would pass for "nothing is saved".
  fault::statPath = path;
  fault::statErrno = 0;
  err = -1;
  CHECK(readSaved(path, &err) == "(none)" && err == EIO);
  fault::reset();
  // ... and where it names one, that error is the one handed on, as the second open's is.
  fault::statPath = path;
  fault::statErrno = EACCES;
  CHECK(readSaved(path, &err) == "(none)" && err == EACCES);
  fault::reset();

  // The file is not there and its .tmp does not open: that error, not ENOENT, so that a caller
  // does not take it for a file that was never saved.
  remove(path.c_str());
  fault::fopenPath = tmp;
  fault::fopenErrno = EIO;
  CHECK(readSaved(path, &err) == "(none)");
  CHECK(err == EIO);
  fault::reset();

  // A path too long for a .tmp (the writer refuses those) has none: the path is all that is
  // tried, and no .tmp is looked for. The same for no path at all, and for a path whose .tmp
  // would have no room in the opener's own buffer.
  const std::string longPath = std::string(251, 'a');
  fault::fopens = 0;
  CHECK(readSaved(longPath, &err) == "(none)");
  CHECK(err == ENOENT);
  CHECK(fault::fopens == 1);
  fault::fopens = 0;
  CHECK(readSaved("", &err) == "(none)" && err == ENOENT);
  CHECK(fault::fopens == 1);
  fault::fopens = 0;
  CHECK(readSaved(std::string(253, 'a'), &err) == "(none)" && err == ENOENT);
  CHECK(fault::fopens == 1);
  // The longest path that the writer takes can have a .tmp, and it is looked for,
  fault::fopens = 0;
  CHECK(readSaved(std::string(250, 'a'), &err) == "(none)" && err == ENOENT);
  CHECK(fault::fopens == 2);
  // ... read as the file, and put in the file's place by the next save. One character more, and
  // the writer writes nothing.
  const std::string longest = pathOfLength(path, 250);
  clear(longest);
  put(longest + ".tmp", "saved");
  CHECK(longest.size() == 250 && readSaved(longest, &err) == "saved" && err == 0);
  fault::reset();
  CHECK(write(longest, "new") && contents(longest) == "new" && !exists(longest + ".tmp"));
  CHECK(fault::renames == 2);
  clear(longest);
  const std::string tooLong = pathOfLength(path, 251);
  fault::reset();
  CHECK(!write(tooLong, "new") && !exists(tooLong) && fault::opensToWrite == 0);
  CHECK(printedHas("path too long"));
  fault::reset();
  clear(path);
}

static void testPutTmpInPlace(const std::string &path, const std::string &tmp) {
  // Nothing to put in place: neither is there, the file alone, or the file with a .tmp beside it.
  fault::reset();
  fault::fopens = 0;
  clear(path);
  Serial.printed.clear();
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  put(path, "file");
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  put(tmp, "stale");
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "file" && contents(tmp) == "stale");
  CHECK(fault::renames == 0);
  CHECK(Serial.printed.empty());

  // The .tmp alone goes into the file's place. It is not opened for that: it would go there just
  // the same if it did not open.
  remove(path.c_str());
  fault::fopenPath = tmp;
  fault::fopenErrno = EIO;
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "stale" && !exists(tmp));
  CHECK(fault::renames == 1);
  CHECK(fault::fopens == 0);
  CHECK(printedHas("Put its .tmp in its place"));
  fault::reset();

  // Its rename fails: false, and both stay as they were.
  clear(path);
  put(tmp, "only copy");
  fault::renamesFail = true;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(tmp) == "only copy" && !exists(path));
  CHECK(printedHas("could not be renamed"));
  fault::reset();
  // The look right after that rename can be told of the folder as it was one change earlier: that
  // the file is there, where the folder's last change had taken it away. So the file is asked
  // for twice, and the second answer counts: nothing may be written over the only copy.
  clear(path);
  put(tmp, "only copy");
  fault::renamesFail = true;
  fault::staleLookSeesPath = path;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(tmp) == "only copy" && !exists(path) && fault::stats == 5);
  CHECK(printedHas("could not be renamed"));
  fault::reset();
  clear(path);
  put(tmp, "only copy");
  fault::renamesFail = true;
  fault::staleLookSeesPath = path;
  CHECK(!write(path, "new") && fault::opensToWrite == 0 && contents(tmp) == "only copy");
  CHECK(fault::changesAfterFailedCall == 0);
  fault::reset();
  // The look right after that rename can also fail in its turn, and the look after it is then
  // the one that follows a call that failed: "the file is there" from it is the earlier folder's
  // as well. The answer that counts follows a look that went through: a third one here.
  clear(path);
  put(tmp, "only copy");
  fault::renamesFail = true;
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 2;  // the two looks at the file before the rename go through
  fault::statsToFail = 1;  // the look right after the rename fails
  fault::staleLookSeesPath = path;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(tmp) == "only copy" && !exists(path) && fault::stats == 6);
  CHECK(printedHas("could not be renamed") && fault::changesAfterFailedCall == 0);
  fault::reset();
  clear(path);
  put(tmp, "only copy");
  fault::renamesFail = true;
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 2;
  fault::statsToFail = 1;
  fault::staleLookSeesPath = path;
  CHECK(!write(path, "new") && fault::opensToWrite == 0 && contents(tmp) == "only copy");
  CHECK(fault::changesAfterFailedCall == 0);
  fault::reset();
  // Where the look after the one that failed fails too, there is no third: nothing may be
  // written. Whether the rename left the file in its place is then not known, and what is
  // printed does not say that it did not. (A third look would be told "there" here, and the
  // place would be written.)
  clear(path);
  put(tmp, "only copy");
  fault::renamesFail = true;
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 2;
  fault::statsToFail = 2;
  fault::staleLookSeesPath = path;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(tmp) == "only copy" && !exists(path) && fault::stats == 5 && fault::statsToFail == 0);
  CHECK(printedHas("Cannot tell") && !printedHas("could not be renamed"));
  fault::reset();
  // The same where the look after the one that went through fails: three looks, and no answer.
  clear(path);
  put(tmp, "only copy");
  fault::renamesFail = true;
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 2;
  fault::statsToFail = 1;
  fault::statAlsoFailsAt = 5;  // the path's fifth look: the third after the rename
  fault::staleLookSeesPath = path;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(tmp) == "only copy" && !exists(path) && fault::stats == 6);
  CHECK(printedHas("Cannot tell") && !printedHas("could not be renamed"));
  CHECK(fault::changesAfterFailedCall == 0);
  fault::reset();
  // The look right after that rename goes through and is told of the earlier folder ("there"),
  // and the look whose answer counts fails: no answer, and nothing may be written.
  clear(path);
  put(tmp, "only copy");
  fault::renamesFail = true;
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 3;  // the two looks before the rename, and the one right after it
  fault::statsToFail = 1;  // the look whose answer counts
  fault::staleLookSeesPath = path;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(tmp) == "only copy" && !exists(path) && fault::stats == 5 && fault::statsToFail == 0);
  // (one line, which names the file)
  CHECK(Serial.printed == "Cannot tell whether only its .tmp holds it, so nothing is written: " + path + "\n");
  CHECK(fault::changesAfterFailedCall == 0);
  fault::reset();
  // The same where that look says "not there", which is true here: with the look after it
  // failing there is no answer either, and what is printed does not say that the file is only
  // in its .tmp.
  clear(path);
  put(tmp, "only copy");
  fault::renamesFail = true;
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 3;
  fault::statsToFail = 1;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(tmp) == "only copy" && !exists(path) && fault::stats == 5 && fault::statsToFail == 0);
  CHECK(printedHas("Cannot tell") && !printedHas("could not be renamed"));
  fault::reset();
  clear(path);
  put(tmp, "only copy");
  fault::renamesFail = true;
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 3;
  fault::statsToFail = 1;
  fault::staleLookSeesPath = path;
  CHECK(!write(path, "new") && fault::opensToWrite == 0 && contents(tmp) == "only copy");
  CHECK(fault::changesAfterFailedCall == 0);
  fault::reset();
  // The look right after that rename fails, and the next says that the file is not there: that
  // look followed one that failed, so the third is still made. It says the same here, and
  // nothing may be written.
  clear(path);
  put(tmp, "only copy");
  fault::renamesFail = true;
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 2;
  fault::statsToFail = 1;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(tmp) == "only copy" && !exists(path) && fault::stats == 6 && fault::statsToFail == 0);
  // (one line, which names the file)
  CHECK(Serial.printed == "Only in its .tmp, which could not be renamed, so nothing is written: " + path + "\n");
  CHECK(fault::changesAfterFailedCall == 0);
  fault::reset();
  clear(path);
  put(tmp, "only copy");
  fault::renamesFail = true;
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 2;
  fault::statsToFail = 1;
  CHECK(!write(path, "new") && fault::opensToWrite == 0 && contents(tmp) == "only copy");
  fault::reset();
  // ... and where that third look fails, there is no answer.
  clear(path);
  put(tmp, "only copy");
  fault::renamesFail = true;
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 2;
  fault::statsToFail = 1;
  fault::statAlsoFailsAt = 5;  // the path's fifth look: the third after the rename
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(tmp) == "only copy" && !exists(path) && fault::stats == 6);
  CHECK(printedHas("Cannot tell") && !printedHas("could not be renamed"));
  fault::reset();

  // A rename that put the data in the file's place and failed after it: the place may be written.
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && !exists(tmp));
  fault::reset();
  // ... also where the look right after it is told that the file is not there (the folder as it
  // was before the rename put it there), ...
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  fault::staleLookMissesPath = path;
  Serial.printed.clear();
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && !exists(tmp) && fault::stats == 6);
  CHECK(!printedHas("so nothing is written"));
  fault::reset();
  // ... or fails in its turn, as LittleFS can with the flash at rest: the file is asked for
  // twice more (the look after the one that failed, and the one whose answer counts).
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  fault::statPath = path;
  fault::statErrno = EILSEQ;
  fault::statsToPass = 2;  // the two looks at the file before the rename go through
  fault::statsToFail = 1;
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && !exists(tmp) && fault::stats == 7);
  CHECK(fault::statsToFail == 0 && fault::changesAfterFailedCall == 0);
  fault::reset();
  // ... and where the look after the one that failed is told that the file is not there (the
  // folder before the rename): "not there" does not end the looks either. The third finds the
  // file, and the place may be written.
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 2;
  fault::statsToFail = 1;
  fault::staleLookMissesPath = path;
  Serial.printed.clear();
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && !exists(tmp) && fault::stats == 7);
  CHECK(!printedHas("so nothing is written") && fault::changesAfterFailedCall == 0);
  fault::reset();
  // Where the second look fails as well, nothing may be written. The file is in its place here,
  // and what is printed does not say that it is only in its .tmp.
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 2;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && fault::stats == 5);
  CHECK(printedHas("Cannot tell") && !printedHas("could not be renamed"));
  fault::reset();
  // That is the rename which can leave the .tmp's old name to be seen, as no plain file:
  // LittleFS does when a rename stops at its last look for the old name, and a save that opened
  // that .tmp would stop the device as it closed it. So the .tmp is looked at once more, after
  // the looks at the file, and such a one is taken away. Nothing is said: the save goes on. (What
  // the look before the rename told of the .tmp, a plain file with its bytes, is not what counts.)
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  fault::renamesToMoveThenFail = 1;
  fault::movedFileKeepsItsOldName = true;
  fault::oldNameIsLeftOfNoKind = true;
  Serial.printed.clear();
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && !exists(tmp) && fault::renames == 1);
  CHECK(fault::stats == 6 && fault::changesAfterFailedCall == 0 && Serial.printed.empty());
  fault::reset();
  // The looks right after the rename that failed are the ones at the file. The .tmp is looked at
  // after a look that went through: a look at the .tmp made right after the failed rename could
  // miss it (the folder seen as ending after its first file) or be shown it as the plain file it
  // was (the folder as it was one change earlier), and the .tmp of no kind would stay for the
  // writer to open.
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  fault::renamesToMoveThenFail = 1;
  fault::movedFileKeepsItsOldName = true;
  fault::oldNameIsLeftOfNoKind = true;
  fault::staleLookMissesPath = tmp;
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && !exists(tmp));
  fault::reset();
  // ... and the writer, whose first step this is, saves into a .tmp of its own.
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  fault::renamesToMoveThenFail = 1;
  fault::movedFileKeepsItsOldName = true;
  fault::oldNameIsLeftOfNoKind = true;
  CHECK(write(path, "new") && contents(path) == "new" && !exists(tmp) && fault::renames == 2);
  CHECK(fault::changesAfterFailedCall == 0);
  fault::reset();
  // Where it cannot be taken away, nothing is written: the writer opens nothing.
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  fault::movedFileKeepsItsOldName = true;
  fault::oldNameIsLeftOfNoKind = true;
  fault::removesFail = true;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && exists(tmp) && printedHas("no plain file"));
  fault::reset();
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  fault::movedFileKeepsItsOldName = true;
  fault::oldNameIsLeftOfNoKind = true;
  fault::removesFail = true;
  CHECK(!write(path, "new") && fault::opensToWrite == 0 && contents(path) == "only copy");
  fault::reset();
  // Nor is anything written where the .tmp cannot be looked at after that rename: the writer's
  // open would follow a call that failed.
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  fault::statPath = tmp;
  fault::statErrno = EIO;
  fault::statsToPass = 1;  // the look at the .tmp before the rename goes through
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && fault::stats == 6);
  CHECK(printedHas("Cannot look at its .tmp"));
  fault::reset();
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  fault::statPath = tmp;
  fault::statErrno = EIO;
  fault::statsToPass = 1;
  CHECK(!write(path, "new") && fault::opensToWrite == 0 && contents(path) == "only copy");
  CHECK(fault::changesAfterFailedCall == 0);
  fault::reset();
  // The .tmp that was no plain file before that rename, and is gone after it, is not asked to be
  // removed: there is none.
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  fault::statSaysNoKindPath = tmp;
  Serial.printed.clear();
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && !exists(tmp) && Serial.printed.empty());
  CHECK(fault::changesAfterFailedCall == 0);
  fault::reset();
  // A plain .tmp that such a rename left beside the file stays where it is, whatever it holds:
  // it is one more save that never took the file's place, and the writer writes over it.
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  fault::renamesToMoveThenFail = 1;
  fault::movedFileKeepsItsOldName = true;
  Serial.printed.clear();
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && contents(tmp) == "x" && Serial.printed.empty());
  CHECK(write(path, "new") && contents(path) == "new" && !exists(tmp));
  fault::reset();
  // So does one with nothing in it: it is a plain file, and the writer may open it.
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  fault::renamesToMoveThenFail = 1;
  fault::movedFileKeepsItsOldName = true;
  fault::oldNameIsLeftEmpty = true;
  Serial.printed.clear();
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && exists(tmp) && contents(tmp).empty());
  CHECK(Serial.printed.empty() && fault::changesAfterFailedCall == 0);
  CHECK(write(path, "new") && contents(path) == "new" && !exists(tmp));
  fault::reset();

  // Its rename fails, and the look after it cannot tell whether the file is there now: false.
  // The .tmp may still be the only copy.
  clear(path);
  put(tmp, "only copy");
  fault::renamesFail = true;
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 2;  // the two looks before the rename go through
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::renames == 1 && contents(tmp) == "only copy" && !exists(path));
  CHECK(printedHas("Cannot tell") && !printedHas("could not be renamed"));
  fault::reset();
  // ... and the writer, whose first step this is, then opens nothing to write.
  fault::renamesFail = true;
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 2;
  CHECK(!write(path, "defaults"));
  CHECK(fault::opensToWrite == 0 && contents(tmp) == "only copy" && !exists(path));
  fault::reset();

  // Whether the .tmp is empty is not taken from the look that follows a call that failed:
  // LittleFS can answer that look from the folder as it was one change earlier, where a .tmp
  // whose save was just closed is there with nothing in it yet. The file is looked at first, so
  // the look at the .tmp is never that one, and the only copy goes into the file's place.
  clear(path);
  put(tmp, "only copy");
  const std::string other = path + ".other";
  fault::lookAfterFailedCallIsStale = true;
  fault::statPath = other;
  fault::statErrno = EIO;
  CHECK(tankalarm_posix_path_state(other.c_str()) == -1);  // a call that fails, just before
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && !exists(tmp));
  fault::reset();

  // Nor is "the file is not there" taken from that look. The file is there, with a .tmp beside
  // it that never took its place, and the look that follows a failed call says that the file is
  // not: the .tmp is not renamed over it. Where the look at the .tmp finds one, the file is
  // asked for again, and that look follows one that went through.
  clear(path);
  put(path, "file");
  put(tmp, "stale");
  fault::staleLookMissesPath = path;
  fault::statPath = other;
  fault::statErrno = EIO;
  CHECK(tankalarm_posix_path_state(other.c_str()) == -1);  // a call that fails, just before
  fault::stats = 0;
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "file" && contents(tmp) == "stale" && fault::renames == 0);
  CHECK(fault::stats == 3);
  // ... and the writer, whose first step this is, then writes its .tmp over that one, and puts
  // the new save in the file's place.
  CHECK(tankalarm_posix_path_state(other.c_str()) == -1);
  CHECK(write(path, "new") && contents(path) == "new" && !exists(tmp));
  CHECK(fault::renames == 1);
  // With no .tmp there is nothing that could go over the file, and no third look.
  CHECK(tankalarm_posix_path_state(other.c_str()) == -1);
  fault::stats = 0;
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::stats == 2 && contents(path) == "new" && fault::renames == 1);
  fault::reset();
  // An empty .tmp found beside the file in that way stays as well.
  put(tmp, "");
  fault::staleLookMissesPath = path;
  fault::statPath = other;
  fault::statErrno = EIO;
  CHECK(tankalarm_posix_path_state(other.c_str()) == -1);
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "new" && contents(tmp) == "" && fault::renames == 0);
  fault::reset();

  // But a .tmp found beside the file in that way which stat() shows as no plain file is taken
  // away before the writer is let through. LittleFS shows a .tmp so when its rename stopped half
  // way, until a later rename or a restart clears it, and a save that opened it would stop the
  // device as it closed it. The removal follows three looks that went through.
  clear(path);
  put(path, "file");
  put(tmp, "x");
  fault::staleLookMissesPath = path;
  fault::statSaysNoKindPath = tmp;
  fault::statPath = other;
  fault::statErrno = EIO;
  CHECK(tankalarm_posix_path_state(other.c_str()) == -1);  // a call that fails, just before
  fault::stats = 0;
  Serial.printed.clear();
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "file" && !exists(tmp) && fault::renames == 0);
  CHECK(fault::stats == 3 && fault::changesAfterFailedCall == 0 && Serial.printed.empty());
  // ... and the writer, whose first step this is, saves into a .tmp of its own.
  put(tmp, "x");
  CHECK(tankalarm_posix_path_state(other.c_str()) == -1);
  CHECK(write(path, "new") && contents(path) == "new" && !exists(tmp));
  CHECK(fault::changesAfterFailedCall == 0);
  fault::reset();
  // Where it cannot be taken away, nothing is written: the writer opens nothing.
  put(tmp, "x");
  fault::staleLookMissesPath = path;
  fault::statSaysNoKindPath = tmp;
  fault::removesFail = true;
  fault::statPath = other;
  fault::statErrno = EIO;
  CHECK(tankalarm_posix_path_state(other.c_str()) == -1);
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "new" && contents(tmp) == "x" && printedHas("no plain file"));
  CHECK(tankalarm_posix_path_state(other.c_str()) == -1);
  CHECK(!write(path, "newer") && fault::opensToWrite == 0 && contents(path) == "new");
  fault::reset();

  // The file is not there, a .tmp is, and the second look at the file cannot tell: false, and
  // nothing is renamed.
  clear(path);
  put(tmp, "only copy");
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 1;  // the first look at the file goes through
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::renames == 0 && contents(tmp) == "only copy" && !exists(path));
  CHECK(printedHas("Cannot tell"));
  fault::reset();

  // It cannot be told whether the file is there, and a .tmp is: false, and nothing is renamed.
  // The file is asked for twice. The .tmp is not looked at: that look would follow a call that
  // failed.
  clear(path);
  put(tmp, "only copy");
  fault::statPath = path;
  fault::statErrno = EIO;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::renames == 0 && contents(tmp) == "only copy");
  CHECK(printedHas("Cannot tell") && fault::stats == 2);
  // ... and the same with no .tmp: "there is none" would be the answer of such a look, and a
  // .tmp that is the only copy could be written over on its word.
  remove(tmp.c_str());
  fault::stats = 0;
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::stats == 2);
  // The writer then opens nothing to write, and says that nothing was saved.
  CHECK(!write(path, "defaults") && fault::opensToWrite == 0 && !exists(path) && !exists(tmp));
  fault::reset();

  // A first look that fails is made once more. After a call that failed, LittleFS can fail the
  // next one with the flash at rest (EILSEQ: it took what the failed read left for the folder,
  // and the folder's other block held no whole copy), and has then read the flash anew. A save
  // is not given up for that: the file is there, and nothing is said. (Three looks: "there"
  // from the second is asked once more, see below.)
  clear(path);
  put(path, "file");
  fault::statPath = path;
  fault::statErrno = EILSEQ;
  fault::statsToFail = 1;
  Serial.printed.clear();
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::stats == 3 && fault::statsToFail == 0 && Serial.printed.empty());
  // ... and the writer, whose first step this is, saves.
  fault::statsToFail = 1;
  CHECK(write(path, "new") && contents(path) == "new" && !exists(tmp));
  CHECK(fault::statsToFail == 0 && fault::changesAfterFailedCall == 0);
  fault::reset();
  // With no file and no .tmp the save goes on as well: the second look and the one at the .tmp.
  clear(path);
  fault::statPath = path;
  fault::statErrno = EILSEQ;
  fault::statsToFail = 1;
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::stats == 3 && Serial.printed.empty());
  fault::statsToFail = 1;
  CHECK(write(path, "first save") && contents(path) == "first save" && !exists(tmp));
  CHECK(fault::changesAfterFailedCall == 0);
  fault::reset();
  // The .tmp alone still goes into the file's place first: the second look says "not there",
  // the .tmp is found, and the file is asked for a third time before the rename.
  clear(path);
  put(tmp, "only copy");
  fault::statPath = path;
  fault::statErrno = EILSEQ;
  fault::statsToFail = 1;
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::stats == 4 && fault::renames == 1);
  CHECK(contents(path) == "only copy" && !exists(tmp) && printedHas("Put its .tmp in its place"));
  CHECK(fault::changesAfterFailedCall == 0);
  fault::reset();

  // The second look is one right after a call that failed. "The file is there" from it can be
  // the earlier folder's, of a file that the folder's last change took away, and its .tmp would
  // then be written over as a save that never took the file's place. So that answer is asked
  // once more, after the look that went through: the file is not there, and the only copy goes
  // into its place.
  clear(path);
  put(tmp, "only copy");
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToFail = 1;
  fault::staleLookSeesPath = path;
  Serial.printed.clear();
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::stats == 5 && fault::renames == 1 && fault::changesAfterFailedCall == 0);
  CHECK(contents(path) == "only copy" && !exists(tmp) && printedHas("Put its .tmp in its place"));
  fault::reset();
  // ... and where that rename fails, nothing is written over the only copy.
  clear(path);
  put(tmp, "only copy");
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToFail = 1;
  fault::staleLookSeesPath = path;
  fault::renamesFail = true;
  CHECK(!write(path, "new") && fault::opensToWrite == 0 && !exists(path) && contents(tmp) == "only copy");
  CHECK(fault::changesAfterFailedCall == 0);
  fault::reset();
  // A third look that fails ends it: false, and the .tmp is not looked at.
  clear(path);
  put(path, "file");
  put(tmp, "stale");
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToFail = 1;
  fault::statAlsoFailsAt = 3;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::stats == 3 && fault::renames == 0 && printedHas("Cannot tell"));
  CHECK(contents(path) == "file" && contents(tmp) == "stale");
  fault::reset();

  // A first look can be the call right after one that failed too: the caller's last call. So
  // "the file is there" is asked once more after a first look as well, and the answer that
  // counts follows a look that went through: the file is not there, and the only copy goes into
  // its place.
  clear(path);
  put(tmp, "only copy");
  fault::staleLookSeesPath = path;
  fault::statPath = other;
  fault::statErrno = EIO;
  CHECK(tankalarm_posix_path_state(other.c_str()) == -1);  // a call that fails, just before
  fault::stats = 0;
  Serial.printed.clear();
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::stats == 4 && fault::renames == 1 && fault::changesAfterFailedCall == 0);
  CHECK(contents(path) == "only copy" && !exists(tmp) && printedHas("Put its .tmp in its place"));
  fault::reset();
  // ... and where that rename fails, nothing is written over the only copy.
  clear(path);
  put(tmp, "only copy");
  fault::staleLookSeesPath = path;
  fault::statPath = other;
  fault::statErrno = EIO;
  fault::renamesFail = true;
  CHECK(tankalarm_posix_path_state(other.c_str()) == -1);
  CHECK(!write(path, "new") && fault::opensToWrite == 0 && !exists(path) && contents(tmp) == "only copy");
  // (the caller's look; then "there", "not there", the .tmp, the file, and two after the rename:
  // the count holds that the first look was shown the earlier folder)
  CHECK(fault::stats == 7);
  fault::reset();
  // That call can be this helper's own look, in a save that it refused because its looks
  // failed: the same save made again at once puts the only copy in place first, and then saves.
  clear(path);
  put(tmp, "only copy");
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToFail = 2;
  fault::staleLookSeesPath = path;
  CHECK(!write(path, "new") && fault::stats == 2 && fault::opensToWrite == 0);
  CHECK(write(path, "new") && fault::stats == 6 && fault::renames == 2);
  CHECK(contents(path) == "new" && !exists(tmp) && fault::changesAfterFailedCall == 0);
  fault::reset();
  // An appender (the client's note buffer, the server's calibration log) asks before it opens
  // the file to add to it. One entry is refused, and the next is added at once: it goes behind
  // the entries that were only in the .tmp, not into a new file beside them (the next start
  // would take that one for the file, and remove the .tmp with the earlier entries).
  clear(path);
  put(tmp, "entry 1\nentry 2\n");
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToFail = 2;
  fault::staleLookSeesPath = path;
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));  // entry 3 is not added
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  // (two looks that failed; then "there" from the earlier folder, "not there", the .tmp, the file)
  CHECK(fault::stats == 6 && fault::renames == 1);
  {
    FILE *log = test_fopen(path.c_str(), "a");
    CHECK(log != nullptr);
    if (log != nullptr) {
      fputs("entry 4\n", log);
      test_fclose(log);
    }
  }
  CHECK(fault::changesAfterFailedCall == 0);
  fault::reset();
  bootCleanup(path);
  CHECK(contents(path) == "entry 1\nentry 2\nentry 4\n" && !exists(tmp));
  fault::reset();
  // "The file is there" that is true costs one look more, and nothing is said.
  clear(path);
  put(path, "file");
  put(tmp, "stale");
  Serial.printed.clear();
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::stats == 2 && fault::renames == 0 && Serial.printed.empty());
  CHECK(contents(path) == "file" && contents(tmp) == "stale");
  fault::reset();
  // Where that second look fails, nothing may be written: the next would follow a call that
  // failed. The .tmp is not looked at.
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statAlsoFailsAt = 2;
  fault::statsToFail = 0;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::stats == 2 && fault::renames == 0 && printedHas("Cannot tell"));
  fault::statsOfPath = 0;
  CHECK(!write(path, "new") && fault::opensToWrite == 0);
  CHECK(contents(path) == "file" && contents(tmp) == "stale");
  fault::reset();

  // What the second look says goes no further than a first look's either. "The file is not
  // there" from it is asked again: the .tmp beside the file is not renamed over it.
  clear(path);
  put(path, "file");
  put(tmp, "stale");
  fault::staleLookMissesPath = path;
  fault::statPath = path;
  fault::statErrno = EILSEQ;
  fault::statsToFail = 1;
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::stats == 4 && fault::renames == 0);
  CHECK(contents(path) == "file" && contents(tmp) == "stale");
  fault::reset();
  // Nor is the .tmp's size taken from a look right after the one that failed: the look at the
  // .tmp comes after the second look at the file, which went through, and the only copy goes
  // into the file's place. (Looked at right after the failed one, it would pass for a .tmp with
  // nothing in it, and the save would write over it.)
  clear(path);
  put(tmp, "only copy");
  fault::lookAfterFailedCallIsStale = true;
  fault::statPath = path;
  fault::statErrno = EILSEQ;
  fault::statsToFail = 1;
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && !exists(tmp) && fault::renames == 1);
  fault::reset();

  // A second look that fails too ends it: false, whatever a third would say, and the .tmp is
  // not looked at.
  clear(path);
  put(tmp, "only copy");
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToFail = 2;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::stats == 2 && fault::statsToFail == 0 && fault::renames == 0);
  CHECK(contents(tmp) == "only copy" && !exists(path) && printedHas("Cannot tell"));
  fault::reset();

  // The file is not there, its .tmp is the only copy, and the look at the .tmp fails: false, and
  // the file is not asked for again. That look would follow a call that failed: told "there",
  // it would have the .tmp, whose size was never read, taken away as one of no kind.
  clear(path);
  put(tmp, "only copy");
  fault::statPath = tmp;
  fault::statErrno = EIO;
  fault::staleLookSeesPath = path;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::stats == 2 && fault::renames == 0 && fault::removes == 0);
  CHECK(contents(tmp) == "only copy" && !exists(path) && printedHas("Cannot tell"));
  fault::reset();
  remove(tmp.c_str());

  // The file is not there, and it cannot be told whether the .tmp is: false.
  clear(path);
  fault::statPath = tmp;
  fault::statErrno = EIO;
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::renames == 0);
  fault::reset();
  clear(path);
}

static void testWriter(const std::string &path, const std::string &tmp) {
  fault::reset();
  clear(path);

  // As before: a file that is not there yet, one that is replaced, and a stale .tmp beside the file
  // (it is written over). Nothing is printed, and no .tmp is left.
  CHECK(write(path, "one"));
  CHECK(contents(path) == "one" && !exists(tmp));
  CHECK(write(path, "two"));
  CHECK(contents(path) == "two" && !exists(tmp));
  put(tmp, "stale");
  CHECK(write(path, "three"));
  CHECK(contents(path) == "three" && !exists(tmp));
  CHECK(Serial.printed.empty());

  // As before: a rename that fails beside the file leaves the file as it was, and the .tmp.
  fault::renamesFail = true;
  CHECK(!write(path, "four"));
  CHECK(contents(path) == "three" && contents(tmp) == "four");
  fault::reset();
  CHECK(write(path, "four"));
  CHECK(contents(path) == "four" && !exists(tmp));

  // As before: a .tmp that does not open to be written leaves the file as it was, and says so.
  fault::fopenPath = tmp;
  fault::fopenErrno = EIO;
  Serial.printed.clear();
  CHECK(!write(path, "five") && contents(path) == "four" && !exists(tmp));
  CHECK(printedHas("atomic write failed (fopen)"));
  fault::reset();
  Serial.printed.clear();

  // The .tmp alone is put in place before the new data is written: no copy is lost on the way.
  clear(path);
  put(tmp, "saved");
  fault::reset();
  CHECK(write(path, "new"));
  CHECK(contents(path) == "new" && !exists(tmp));
  CHECK(fault::renames == 2);  // the .tmp into place, then the new data over it

  // The .tmp alone, and renames fail: nothing is written, not even opened to write, and the .tmp
  // is as it was, to be read again.
  clear(path);
  put(tmp, "saved");
  fault::reset();
  fault::renamesFail = true;
  CHECK(!write(path, "defaults"));
  CHECK(fault::opensToWrite == 0);
  CHECK(contents(tmp) == "saved" && !exists(path));
  CHECK(printedHas("could not be renamed"));
  fault::renamesFail = false;
  CHECK(readSaved(path) == "saved");

  // It cannot be told whether the file is there, beside a .tmp: nothing is written.
  fault::reset();
  fault::statPath = path;
  fault::statErrno = EIO;
  CHECK(!write(path, "defaults"));
  CHECK(fault::opensToWrite == 0 && contents(tmp) == "saved");
  fault::reset();
  clear(path);
}

// The boot's recovery: both there, the .tmp goes; the .tmp alone takes the file's place; and when
// that rename fails the .tmp stays, as the file's only copy.
static void testBootCleanup(const std::string &path, const std::string &tmp) {
  fault::reset();
  fault::fopens = 0;
  clear(path);
  put(path, "file");
  put(tmp, "stale");
  bootCleanup(path);
  CHECK(contents(path) == "file" && !exists(tmp));
  put(tmp, "saved");
  remove(path.c_str());
  bootCleanup(path);
  CHECK(contents(path) == "saved" && !exists(tmp));
  remove(path.c_str());
  put(tmp, "saved");
  fault::renamesFail = true;
  bootCleanup(path);
  CHECK(contents(tmp) == "saved" && !exists(path));
  CHECK(printedHas("rename failed"));
  fault::reset();

  // With no .tmp, nothing is done or said.
  clear(path);
  put(path, "file");
  bootCleanup(path);
  CHECK(contents(path) == "file" && fault::renames == 0 && Serial.printed.empty());
  // A start has opened no file so far: it looks with stat() alone.
  CHECK(fault::fopens == 0);

  // A file that is there but fails to open is not taken for one that is not: the .tmp beside it
  // (an older or empty save) goes, and is not renamed over it.
  fault::reset();
  put(tmp, "stale");
  fault::fopenPath = path;
  fault::fopenErrno = EIO;
  bootCleanup(path);
  CHECK(contents(path) == "file" && !exists(tmp) && fault::renames == 0);

  // A file that cannot be told to be there or not leaves both as they are, the .tmp beside it...
  fault::reset();
  put(tmp, "stale");
  fault::statPath = path;
  fault::statErrno = EIO;
  bootCleanup(path);
  CHECK(contents(path) == "file" && contents(tmp) == "stale" && fault::renames == 0);
  CHECK(printedHas("cannot tell"));

  // ... and a .tmp alone, which may be its only copy.
  remove(path.c_str());
  bootCleanup(path);
  CHECK(contents(tmp) == "stale" && !exists(path) && fault::renames == 0);
  CHECK(printedHas("cannot tell"));

  // A .tmp that cannot be told to be there or not is left as it is, beside the file or alone.
  fault::reset();
  fault::statPath = tmp;
  fault::statErrno = EIO;
  bootCleanup(path);
  CHECK(contents(tmp) == "stale" && !exists(path) && fault::renames == 0);
  CHECK(printedHas("cannot tell"));
  put(path, "file");
  bootCleanup(path);
  CHECK(contents(path) == "file" && contents(tmp) == "stale");
  CHECK(printedHas("cannot tell"));

  // Once both can be looked at, the next start does as above.
  fault::reset();
  bootCleanup(path);
  CHECK(contents(path) == "file" && !exists(tmp));

  // A .tmp alone is looked at a second time, after the look at the file: what is done with it
  // goes by that look (see testBootCleanupOfAList()). Where that one cannot tell, both are left.
  fault::reset();
  clear(path);
  put(tmp, "saved");
  fault::statPath = tmp;
  fault::statErrno = EIO;
  fault::statsToPass = 1;
  bootCleanup(path);
  CHECK(contents(tmp) == "saved" && !exists(path) && fault::renames == 0);
  CHECK(printedHas("cannot tell"));
  CHECK(fault::stats == 3);

  // The looks a start makes for one file: one where there is no .tmp (every file, at nearly every
  // start), two for a .tmp beside its file, three for a .tmp alone.
  fault::reset();
  bootCleanup(path);
  CHECK(fault::stats == 3 && contents(path) == "saved" && !exists(tmp));
  fault::reset();
  bootCleanup(path);
  CHECK(fault::stats == 1);
  clear(path);
  fault::reset();
  bootCleanup(path);
  CHECK(fault::stats == 1 && Serial.printed.empty());
  put(path, "file");
  put(tmp, "stale");
  fault::reset();
  bootCleanup(path);
  CHECK(fault::stats == 2 && contents(path) == "file" && !exists(tmp));
  CHECK(printedHas("removed orphan") && !printedHas("cannot tell"));
  fault::reset();
  clear(path);
}

// The boot's recovery with a list of files, as the server calls it: each file's .tmp is that
// file's own, whatever the files before it in the list were found to be.
static void testBootCleanupOfAList(const std::string &folder) {
  const std::string contacts = folder + "/contacts_config.json";
  const std::string config = folder + "/server_config.json";
  const std::string registry = folder + "/sensor_registry.json";
  fault::reset();
  clear(contacts);
  clear(config);
  clear(registry);

  // The first and the last are only in their .tmp; the one between them has a stale .tmp beside
  // it.
  put(contacts + ".tmp", "contacts");
  put(config, "config");
  put(config + ".tmp", "stale");
  put(registry + ".tmp", "registry");
  const char *paths[] = {contacts.c_str(), config.c_str(), registry.c_str()};
  Serial.printed.clear();
  tankalarm_posix_cleanup_tmp_files(paths, 3);
  CHECK(contents(contacts) == "contacts" && !exists(contacts + ".tmp"));
  CHECK(contents(config) == "config" && !exists(config + ".tmp"));
  CHECK(contents(registry) == "registry" && !exists(registry + ".tmp"));
  CHECK(fault::renames == 2);
  clear(contacts);
  clear(config);
  clear(registry);

  // A path that is empty or too long for a .tmp is passed over, and the rest of the list is done.
  const std::string tooLong(253, 'a');
  put(registry + ".tmp", "registry");
  const char *odd[] = {"", tooLong.c_str(), registry.c_str()};
  fault::reset();
  tankalarm_posix_cleanup_tmp_files(odd, 3);
  CHECK(contents(registry) == "registry" && !exists(registry + ".tmp"));
  CHECK(fault::stats == 3 && fault::renames == 1);
  clear(registry);

  // The look at the first file's .tmp fails. The second file is only in its .tmp, whose save was
  // closed by the folder's last change, and LittleFS can answer the look that follows the failed
  // one from the folder as it was before that close: the .tmp is then said to hold nothing. It is
  // the second file's only copy all the same. Whether it is empty is asked again after the look
  // at the file, which went through, and it goes into the file's place.
  const char *two[] = {config.c_str(), contacts.c_str()};
  put(config, "config");
  put(contacts + ".tmp", "contacts");
  fault::reset();
  fault::lookAfterFailedCallIsStale = true;
  fault::statPath = config + ".tmp";
  fault::statErrno = EIO;
  Serial.printed.clear();
  tankalarm_posix_cleanup_tmp_files(two, 2);
  CHECK(contents(contacts) == "contacts" && !exists(contacts + ".tmp"));
  CHECK(!printedHas("removed empty") && printedHas("recovered"));
  CHECK(contents(config) == "config");
  // The same after any other call of the entry before that failed: its look at the file,
  clear(contacts);
  put(config + ".tmp", "stale");
  put(contacts + ".tmp", "contacts");
  fault::reset();
  fault::lookAfterFailedCallIsStale = true;
  fault::statPath = config;
  fault::statErrno = EIO;
  Serial.printed.clear();
  tankalarm_posix_cleanup_tmp_files(two, 2);
  CHECK(contents(contacts) == "contacts" && !exists(contacts + ".tmp"));
  CHECK(contents(config) == "config" && contents(config + ".tmp") == "stale");
  CHECK(!printedHas("removed empty"));
  // ... or its removal of a .tmp beside the file.
  clear(contacts);
  put(contacts + ".tmp", "contacts");
  fault::reset();
  fault::lookAfterFailedCallIsStale = true;
  fault::removesFail = true;
  Serial.printed.clear();
  tankalarm_posix_cleanup_tmp_files(two, 2);
  CHECK(contents(contacts) == "contacts" && !exists(contacts + ".tmp"));
  CHECK(contents(config) == "config" && contents(config + ".tmp") == "stale");
  CHECK(!printedHas("removed empty"));
  // A .tmp that is empty is still removed there: the second look says so too.
  clear(contacts);
  put(contacts + ".tmp", "");
  fault::reset();
  fault::lookAfterFailedCallIsStale = true;
  fault::statPath = config;
  fault::statErrno = EIO;
  Serial.printed.clear();
  tankalarm_posix_cleanup_tmp_files(two, 2);
  CHECK(!exists(contacts) && !exists(contacts + ".tmp") && printedHas("removed empty"));

  // That look can also be told of a .tmp that has been taken away since. The looks after it find
  // none: nothing is done, and nothing is said of the file,
  clear(config);
  put(config, "config");
  fault::reset();
  fault::statPath = config + ".tmp";
  fault::statErrno = EIO;
  fault::staleLookSeesPath = contacts + ".tmp";
  Serial.printed.clear();
  tankalarm_posix_cleanup_tmp_files(two, 2);
  CHECK(fault::stats == 4 && fault::renames == 0);
  CHECK(!exists(contacts) && !exists(contacts + ".tmp"));
  CHECK(Serial.printed.find(contacts) == std::string::npos && printedHas("cannot tell"));
  // ... also where the file is there.
  put(contacts, "contacts");
  fault::reset();
  fault::statPath = config + ".tmp";
  fault::statErrno = EIO;
  fault::staleLookSeesPath = contacts + ".tmp";
  Serial.printed.clear();
  tankalarm_posix_cleanup_tmp_files(two, 2);
  CHECK(fault::stats == 3 && fault::renames == 0);
  CHECK(contents(contacts) == "contacts" && !exists(contacts + ".tmp"));
  CHECK(Serial.printed.find(contacts) == std::string::npos);
  fault::reset();
  clear(contacts);
  clear(config);
}

// A .tmp that is not its file's path + ".tmp" (the client's note buffer), through that recovery.
static void testRecoverNamedTmp(const std::string &folder) {
  const std::string log = folder + "/pending_notes.log";
  const std::string tmp = folder + "/pending_notes.tmp";
  fault::reset();
  remove(log.c_str());
  remove(tmp.c_str());

  // A flush whose rename failed left its .tmp (the notes not yet sent) beside the buffer, which
  // has had notes added since. A start whose open of the buffer fails keeps them.
  put(log, "1\n2\n3\n");
  put(tmp, "2\n");
  fault::fopenPath = log;
  fault::fopenErrno = EIO;
  Serial.printed.clear();
  tankalarm_posix_recover_tmp(log.c_str(), tmp.c_str());
  CHECK(contents(log) == "1\n2\n3\n" && !exists(tmp) && fault::renames == 0);

  // Its .tmp alone takes its place.
  fault::reset();
  remove(log.c_str());
  put(tmp, "2\n");
  tankalarm_posix_recover_tmp(log.c_str(), tmp.c_str());
  CHECK(contents(log) == "2\n" && !exists(tmp) && fault::renames == 1);
  remove(log.c_str());
}

// What the client and the server do with their config, start after start. A save whose rename
// failed while there was no config left it only in its .tmp, and the boot cannot rename it:
//  - Before: the loader found no config, the defaults were written over the .tmp, and the config
//    was lost.
//  - Now: the loader reads the .tmp, a save while renames fail writes nothing, and once a rename
//    works the next start or save puts the .tmp in place.
// `load` is the loader's open: tankalarm_posix_fopen_saved(), or a plain fopen() as a loader that
// was not changed would do (the writer must keep the .tmp from that one too).
static std::string startOnce(const std::string &path, bool saved) {
  bootCleanup(path);
  std::string config;
  if (saved) {
    config = readSaved(path);
  } else {
    config = contents(path);
  }
  if (config == "(none)") {
    // ensureConfigLoaded(): no config, so the defaults are written.
    (void)write(path, "defaults");
    config = "defaults";
  }
  return config;
}

static void testStartsInARow(const std::string &path, const std::string &tmp) {
  const std::string customer = "{\"site\":\"North tank\",\"monitors\":3}";

  for (int saved = 1; saved >= 0; --saved) {
    fault::reset();
    clear(path);

    // The first start: no config, the defaults go in.
    CHECK(startOnce(path, saved != 0) == "defaults");
    CHECK(contents(path) == "defaults");

    // The config is lost from flash, and its next save cannot rename: it is only in its .tmp.
    remove(path.c_str());
    fault::renamesFail = true;
    CHECK(!write(path, customer));
    CHECK(contents(tmp) == customer && !exists(path));

    // Starts while renames fail.
    for (int start = 0; start < 3; ++start) {
      const std::string loaded = startOnce(path, saved != 0);
      if (saved) {
        CHECK(loaded == customer);  // read from the .tmp
      } else {
        CHECK(loaded == "defaults");  // a loader that was not changed finds none...
      }
      CHECK(contents(tmp) == customer && !exists(path));  // ... and the .tmp is kept all the same
      // A save meanwhile (a new config from the server) is refused, and keeps it too.
      CHECK(!write(path, customer + " v2"));
      CHECK(contents(tmp) == customer && !exists(path));
    }

    // Renames work again: the next start puts it in place, and saves go through.
    fault::renamesFail = false;
    CHECK(startOnce(path, saved != 0) == customer);
    CHECK(contents(path) == customer && !exists(tmp));
    CHECK(write(path, customer + " v2"));
    CHECK(contents(path) == customer + " v2" && !exists(tmp));

    // Renames work again between starts, and a save comes first: it puts the .tmp in place, then
    // writes.
    remove(path.c_str());
    fault::renamesFail = true;
    CHECK(!write(path, customer));
    fault::renamesFail = false;
    CHECK(write(path, customer + " v3"));
    CHECK(contents(path) == customer + " v3" && !exists(tmp));
    clear(path);
  }
}


// The opener hands on a lone .tmp at its start, whatever its look at the .tmp's size left behind.
static void testOpenerStartsAtTheStart(const std::string &path, const std::string &tmp) {
  fault::reset();
  clear(path);
  put(tmp, "saved in the .tmp");
  int err = 0;

  // The seek back after the size was taken fails once, and the place is left at the end (the .tmp
  // was then read as empty): no size is told for it, and it is not handed on. That is not "no such
  // file", and nothing is left open. The next call, with nothing in the way, reads it whole.
  fault::seekToStartFailsPath = tmp;
  fault::seeksToStartToFail = 1;
  CHECK(readSaved(path, &err) == "(none)");
  CHECK(err == EIO);
  CHECK(fault::filesOpen == 0);
  CHECK(Serial.printed.empty());  // nothing is said to be read from there
  CHECK(readSaved(path, &err) == "saved in the .tmp");
  CHECK(err == 0);
  fault::reset();

  // The look at the size goes through, and the opener's own seek to the start fails: the same.
  fault::seekToStartFailsPath = tmp;
  fault::seeksToStartToPass = 1;
  CHECK(readSaved(path, &err) == "(none)");
  CHECK(err == EIO);
  CHECK(fault::filesOpen == 0);
  CHECK(Serial.printed.empty());
  fault::reset();

  // No seek to the start works: the .tmp is there, and cannot be read from its start.
  fault::seekToStartFailsPath = tmp;
  CHECK(readSaved(path, &err) == "(none)");
  CHECK(err == EIO);
  CHECK(fault::filesOpen == 0);
  CHECK(exists(tmp) && !exists(path));
  CHECK(Serial.printed.empty());
  // ... whatever the seek that failed left in errno: its own error is handed on, and "no such
  // file" or nothing is not.
  fault::seekErrno = EACCES;
  CHECK(readSaved(path, &err) == "(none)" && err == EACCES);
  fault::seekErrno = ENOENT;
  CHECK(readSaved(path, &err) == "(none)" && err == EIO);
  fault::seekErrno = 0;
  CHECK(readSaved(path, &err) == "(none)" && err == EIO);
  CHECK(fault::filesOpen == 0);

  // A .tmp that measures empty and holds something after all: the opener's look for its end read
  // a byte of it, and it is handed on at its start all the same.
  fault::reset();
  fault::measuresShortPath = tmp;  // it measures 0 bytes
  CHECK(readSaved(path, &err) == "saved in the .tmp" && err == 0);
  CHECK(printedHas("Only in its .tmp"));

  // The file itself is opened as it always was: no look at its size, no seek.
  fault::reset();
  put(path, "saved in the file");
  fault::seekToStartFailsPath = path;
  CHECK(readSaved(path, &err) == "saved in the file" && err == 0);
  fault::reset();
  clear(path);
}

// A .tmp with nothing in it: made, and never closed with anything written (the power went during
// the file's first save). LittleFS records what a file holds when the file is closed, so such a
// .tmp is empty, and one that was closed holds all of its save. An empty .tmp is no copy.
static void testEmptyTmp(const std::string &path, const std::string &tmp) {
  fault::reset();
  clear(path);
  int err = 0;

  // Its size is what stat() says of it, with the answer that it is there.
  long size = -7;
  CHECK(tankalarm_posix_path_state(tmp.c_str(), &size) == 0 && size == -7);  // not there: no size
  put(tmp, "x");
  CHECK(tankalarm_posix_path_state(tmp.c_str(), &size) == 1 && size == 1);
  put(tmp, "");
  CHECK(tankalarm_posix_path_state(tmp.c_str(), &size) == 1 && size == 0);
  CHECK(tankalarm_posix_path_state(tmp.c_str()) == 1);  // the size need not be asked
  fault::statPath = tmp;
  fault::statErrno = EIO;
  size = -7;
  CHECK(tankalarm_posix_path_state(tmp.c_str(), &size) == -1 && size == -7);
  fault::reset();
  // tankalarm_posix_file_exists() goes by the same look, and opens nothing: a file that is there
  // and does not open is there. Of one that cannot be looked at it does not say that it is.
  fault::fopenPath = tmp;
  fault::fopenErrno = EIO;
  fault::fopens = 0;
  CHECK(tankalarm_posix_file_exists(tmp.c_str()) && fault::fopens == 0);
  CHECK(!tankalarm_posix_file_exists(path.c_str()));
  fault::reset();
  fault::statPath = tmp;
  fault::statErrno = EIO;
  CHECK(!tankalarm_posix_file_exists(tmp.c_str()));
  fault::reset();

  // The reader is the one that opens it. A read of it that fails is no end of the file: the .tmp
  // is there, so it is not "no such file", and it is not handed on to be read again.
  fault::readsFailPath = tmp;
  CHECK(readSaved(path, &err) == "(none)" && err == EIO);
  CHECK(fault::filesOpen == 0 && Serial.printed.empty());
  fault::reset();

  // Alone, it is not read as the file: there is no file, and errno says so. It stays.
  CHECK(readSaved(path, &err) == "(none)");
  CHECK(err == ENOENT);
  CHECK(Serial.printed.empty());
  CHECK(exists(tmp) && !exists(path));

  // It is not put in the file's place (an empty file would pass for a saved one), and the place
  // may be written. That it is empty is taken from stat(): it is not opened to find out.
  Serial.printed.clear();
  fault::fopens = 0;
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::renames == 0 && exists(tmp) && !exists(path));
  CHECK(fault::fopens == 0);
  CHECK(Serial.printed.empty());
  // ... also while renames fail, where a .tmp that holds something stops the write.
  fault::renamesFail = true;
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::renames == 0);
  fault::reset();
  // But not while it cannot be told whether the file is there: nothing may be written then,
  // whatever the .tmp is said to hold.
  fault::statPath = path;
  fault::statErrno = EIO;
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(exists(tmp) && !exists(path));
  fault::reset();
  // ... also where it is the second look at the file that cannot tell, the one that is made
  // because a .tmp was found: an empty .tmp is asked about like any other.
  fault::statPath = path;
  fault::statErrno = EIO;
  fault::statsToPass = 1;  // the first look at the file goes through
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(exists(tmp) && !exists(path) && fault::stats == 3);
  fault::reset();

  // The writer writes over it.
  CHECK(write(path, "first save"));
  CHECK(contents(path) == "first save" && !exists(tmp));

  // The boot's recovery removes it, and makes no file of it. It opens nothing for that.
  clear(path);
  put(tmp, "");
  fault::reset();
  fault::fopens = 0;
  bootCleanup(path);
  CHECK(!exists(tmp) && !exists(path));
  CHECK(fault::renames == 0);
  CHECK(fault::fopens == 0);
  CHECK(printedHas("removed empty"));
  // Where it cannot be removed it stays as it is: it is still not made the file.
  put(tmp, "");
  fault::reset();
  fault::removesFail = true;
  Serial.printed.clear();
  bootCleanup(path);
  CHECK(exists(tmp) && !exists(path));
  CHECK(fault::renames == 0);
  CHECK(!printedHas("removed empty"));
  fault::reset();
  // Nor is it removed while it cannot be told whether the file is there: both are left as they
  // are, as with any other .tmp, and nothing is changed right after the look that failed.
  fault::statPath = path;
  fault::statErrno = EIO;
  bootCleanup(path);
  CHECK(exists(tmp) && !exists(path));
  CHECK(printedHas("cannot tell"));
  fault::reset();
  remove(tmp.c_str());

  // One that holds something goes into the file's place as before, also where it would not open:
  // the start does not open it.
  put(tmp, "saved");
  fault::fopenPath = tmp;
  fault::fopenErrno = EIO;
  bootCleanup(path);
  fault::reset();
  CHECK(contents(path) == "saved" && !exists(tmp));

  // Beside the file an empty .tmp is like any other: not read, and removed at the start.
  put(path, "file");
  put(tmp, "");
  CHECK(readSaved(path) == "file");
  bootCleanup(path);
  CHECK(contents(path) == "file" && !exists(tmp));
  // ... and one that cannot be removed is left beside the file, which stays the file.
  put(tmp, "stale");
  fault::removesFail = true;
  Serial.printed.clear();
  bootCleanup(path);
  CHECK(contents(path) == "file" && contents(tmp) == "stale" && fault::renames == 0);
  CHECK(!printedHas("removed orphan"));
  fault::reset();
  remove(tmp.c_str());

  // The rule is the .tmp's. An empty file is opened as it is: what it means is its loader's.
  put(path, "");
  CHECK(readSaved(path, &err) == "" && err == 0);
  clear(path);

  // Empty is no bytes at all. A .tmp of one byte is a save: a start puts it in the file's place,
  put(tmp, "x");
  fault::reset();
  bootCleanup(path);
  CHECK(contents(path) == "x" && !exists(tmp) && !printedHas("removed empty"));
  // ... and so does a save, before it writes.
  clear(path);
  put(tmp, "x");
  fault::reset();
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "x" && !exists(tmp) && fault::renames == 1);
  clear(path);
  put(tmp, "x");
  fault::reset();
  CHECK(write(path, "new") && contents(path) == "new" && fault::renames == 2);

  // A .tmp of which stat() tells no kind and no bytes is not taken for an empty one: its size is
  // then not known. (LittleFS answers so for a file whose rename stopped half way, for as long as
  // a later rename that failed keeps it from looking at such entries. That file holds a whole
  // save.) It goes into the file's place, at a save and at a start.
  clear(path);
  put(tmp, "only copy");
  fault::reset();
  fault::statSaysNoKindPath = tmp;
  size = -7;
  CHECK(tankalarm_posix_path_state(tmp.c_str(), &size) == 1 && size == -1);
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && !exists(tmp) && fault::renames == 1);
  clear(path);
  put(tmp, "only copy");
  fault::reset();
  fault::statSaysNoKindPath = tmp;
  bootCleanup(path);
  CHECK(contents(path) == "only copy" && !exists(tmp) && !printedHas("removed empty"));
  fault::reset();
  clear(path);
}

// The size of an open file. The C library reads the file to make a seek (it fills its buffer from
// the block the new place is in); when that read fails the seek still says 0, and only ferror()
// tells. The size is then not known, and nothing more is asked of the file.
static void testFileSize(const std::string &path) {
  fault::reset();
  clear(path);
  CHECK(tankalarm_posix_file_size(nullptr) == -1);

  // The size, with the place left where it was: at the start, or two bytes in.
  put(path, "12345");
  FILE *fp = test_fopen(path.c_str(), "rb");
  CHECK(tankalarm_posix_file_size(fp) == 5);
  CHECK(fgetc(fp) == '1' && fgetc(fp) == '2');
  CHECK(tankalarm_posix_file_size(fp) == 5);
  CHECK(fgetc(fp) == '3');
  test_fclose(fp);
  put(path, "");
  fp = test_fopen(path.c_str(), "rb");
  CHECK(tankalarm_posix_file_size(fp) == 0);
  test_fclose(fp);

  // A seek to the end that says it failed.
  put(path, "12345");
  fault::seeksToEndFail = true;
  fp = test_fopen(path.c_str(), "rb");
  CHECK(tankalarm_posix_file_size(fp) == -1);
  test_fclose(fp);
  fault::reset();

  // A seek to the end that says 0 and left a read error: no size, and no seek back after it.
  fault::seekToEndLeavesErrorPath = path;
  fp = test_fopen(path.c_str(), "rb");
  const int before = fault::afterReadError;
  CHECK(tankalarm_posix_file_size(fp) == -1);
  CHECK(fault::afterReadError == before);
  test_fclose(fp);
  fault::reset();

  // The seek back left one.
  fault::seekToStartLeavesErrorPath = path;
  fp = test_fopen(path.c_str(), "rb");
  CHECK(tankalarm_posix_file_size(fp) == -1);
  test_fclose(fp);
  fault::reset();

  // The seek back says it failed: the place is not where it was, and no size is told.
  fault::seekToStartFailsPath = path;
  fp = test_fopen(path.c_str(), "rb");
  CHECK(tankalarm_posix_file_size(fp) == -1);
  test_fclose(fp);
  fault::reset();
  clear(path);
}

// A lone .tmp that the opener cannot measure is there, and is not handed on: it might be the
// empty one that is no copy of anything, and a file whose read failed is not read again.
static void testOpenerRefusesWhatItCannotMeasure(const std::string &path, const std::string &tmp) {
  fault::reset();
  clear(path);
  put(tmp, "saved in the .tmp");
  int err = 0;

  // Its size cannot be told: an error that is not "no such file", nothing left open, nothing said
  // to be read from there, and the .tmp as it was.
  fault::seeksToEndFail = true;
  CHECK(readSaved(path, &err) == "(none)" && err == EIO);
  CHECK(fault::filesOpen == 0 && Serial.printed.empty());
  CHECK(contents(tmp) == "saved in the .tmp" && !exists(path));
  fault::reset();

  // The look at its size left a read error behind,
  fault::seekToEndLeavesErrorPath = tmp;
  CHECK(readSaved(path, &err) == "(none)" && err == EIO);
  CHECK(fault::filesOpen == 0 && Serial.printed.empty());
  fault::reset();
  // ... or the opener's own seek to the start did, after the look went through.
  fault::seekToStartLeavesErrorPath = tmp;
  fault::seeksToStartBeforeTheError = 1;
  CHECK(readSaved(path, &err) == "(none)" && err == EIO);
  CHECK(fault::filesOpen == 0 && Serial.printed.empty());
  fault::reset();

  // With nothing in the way it is the file.
  CHECK(readSaved(path, &err) == "saved in the .tmp" && err == 0);
  clear(path);
}

struct Whole {
  bool got;
  std::string text;
  bool unread;
};

// tankalarm_posix_read_whole(), called twice, with *unread set either way before the call: the
// answer is the call's own, and the same both times.
static Whole readWhole(const std::string &path, long maxBytes) {
  Whole result[2];
  for (int i = 0; i < 2; ++i) {
    bool unread = (i == 0);
    Serial.printed.clear();
    char *text = tankalarm_posix_read_whole(path.c_str(), maxBytes, &unread);
    result[i].got = (text != nullptr);
    result[i].text = (text != nullptr) ? text : "";
    result[i].unread = unread;
    free(text);
  }
  CHECK(result[0].got == result[1].got && result[0].text == result[1].text &&
        result[0].unread == result[1].unread);
  return result[1];
}

static bool isText(const Whole &whole, const std::string &text) {
  return whole.got && whole.text == text && !whole.unread;
}
static bool isNothingSaved(const Whole &whole) { return !whole.got && !whole.unread; }
static bool isUnread(const Whole &whole) { return !whole.got && whole.unread; }

// The reader of a whole saved file, for a loader whose owner saves defaults when nothing is saved.
// It tells "nothing is saved" from "something is saved and could not be read": the first lets the
// defaults be saved, the second must not, or they would be written over a file that is there.
static void testReadWhole(const std::string &path, const std::string &tmp) {
  const std::string config = "{\"site\":\"North tank\",\"monitors\":3}";
  // Reading writes nothing, renames nothing and leaves nothing open, whatever it finds.
  auto quiet = [&]() {
    const bool ok = fault::opensToWrite == 0 && fault::renames == 0 && fault::filesOpen == 0;
    fault::reset();
    return ok;
  };
  fault::reset();
  clear(path);

  // Neither is there: nothing is saved.
  CHECK(isNothingSaved(readWhole(path, 100)));
  CHECK(Serial.printed.empty());

  // The file, whole, with a 0 after its last byte. A .tmp beside it is not read.
  put(path, config);
  CHECK(isText(readWhole(path, 100), config));
  CHECK(Serial.printed.empty());
  put(tmp, "a save that never took the file's place");
  CHECK(isText(readWhole(path, 100), config));
  CHECK(quiet());

  // The .tmp alone is the file.
  remove(path.c_str());
  put(tmp, config);
  CHECK(isText(readWhole(path, 100), config));
  CHECK(printedHas("Only in its .tmp"));
  CHECK(contents(tmp) == config && !exists(path));
  CHECK(quiet());

  // Made and never written, the file or its .tmp alone: nothing is saved in it.
  clear(path);
  put(path, "");
  CHECK(isNothingSaved(readWhole(path, 100)));
  clear(path);
  put(tmp, "");
  CHECK(isNothingSaved(readWhole(path, 100)));
  CHECK(quiet());

  // As long as may be read, and one byte longer: the longer one is there, and is not read.
  clear(path);
  put(path, std::string(100, 'x'));
  CHECK(isText(readWhole(path, 100), std::string(100, 'x')));
  put(path, std::string(101, 'x'));
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(quiet());

  // Something is there and does not open: the file,
  put(path, config);
  fault::fopenPath = path;
  fault::fopenErrno = EIO;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(quiet());
  // ... or its .tmp, when the file is not there.
  clear(path);
  put(tmp, config);
  fault::fopenPath = tmp;
  fault::fopenErrno = EIO;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(quiet());

  // The folder is looked at before anything is opened, and "nothing is saved" is believed only
  // after a look that went through: after a call that failed, the file system can show the next
  // one the folder as it was one change earlier, and the look uses that up. Where the look fails,
  // nothing is opened and the file counts as there: one that is there,
  clear(path);
  put(path, config);
  fault::statPath = path;
  fault::statErrno = EIO;
  int opensBefore = fault::fopens;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(fault::fopens == opensBefore);
  CHECK(quiet());
  // ... one that is only in its .tmp,
  clear(path);
  put(tmp, config);
  fault::statPath = path;
  fault::statErrno = EIO;
  opensBefore = fault::fopens;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(fault::fopens == opensBefore);
  CHECK(quiet());
  // ... and a path where nothing is saved: that cannot be told then.
  clear(path);
  fault::statPath = path;
  fault::statErrno = EIO;
  opensBefore = fault::fopens;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(fault::fopens == opensBefore);
  CHECK(quiet());
  CHECK(isNothingSaved(readWhole(path, 100)));
  // A file that the look found and that then is not there is not taken for absent either.
  put(path, config);
  fault::fopenPath = path;
  fault::fopenErrno = ENOENT;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(quiet());
  // ... also with a .tmp beside it, a save that never took its place: that is not read for the
  // file, whether it holds something or nothing (an empty one would pass for "nothing is saved",
  // and the defaults would go over the file).
  put(tmp, "a save that never took the file's place");
  fault::fopenPath = path;
  fault::fopenErrno = ENOENT;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(fault::opened.empty());
  CHECK(quiet());
  put(tmp, "");
  fault::fopenPath = path;
  fault::fopenErrno = ENOENT;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(fault::opened.empty());
  CHECK(quiet());
  remove(tmp.c_str());
  // The look is a look: it changes nothing, and a look that says "not there" opens the .tmp.
  CHECK(isText(readWhole(path, 100), config));
  remove(path.c_str());
  // The look can be the call right after one that failed, and be told of a file that has been
  // taken away since. The open and the opener's own look then find nothing, and no .tmp: what
  // the look found still counts, and this is not "nothing is saved".
  {
    const std::string other = path + ".other";
    clear(path);
    fault::reset();
    fault::staleLookSeesPath = path;
    fault::statPath = other;
    fault::statErrno = EIO;
    CHECK(tankalarm_posix_path_state(other.c_str()) == -1);  // a call that fails, just before
    bool unread = false;
    char *text = tankalarm_posix_read_whole(path.c_str(), 100, &unread);
    CHECK(text == nullptr && unread);
    free(text);
    CHECK(fault::opened.empty());
    fault::reset();
  }
  put(tmp, config);
  CHECK(isText(readWhole(path, 100), config) && fault::opened == tmp);
  CHECK(quiet());

  // Its size cannot be told: by a seek that says so, or by one that left a read error behind.
  clear(path);
  put(path, config);
  fault::seeksToEndFail = true;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(quiet());
  fault::seekToEndLeavesErrorPath = path;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(quiet());

  // No memory for it.
  fault::mallocFails = true;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(quiet());

  // The read stops short, with an error or without one: a part of the file is not the file.
  fault::freadShortPath = path;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(printedHas("Could not read all of"));
  CHECK(quiet());
  fault::freadShortPath = path;
  fault::freadShortIsAnError = false;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(printedHas("Could not read all of"));
  CHECK(quiet());
  // ... or it hands on all that was asked for and leaves a read error: it is not the file either,
  // and no read for the end follows the one that failed.
  fault::freadFullWithErrorPath = path;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(printedHas("Could not read all of"));
  CHECK(fault::afterReadError == 0);
  CHECK(quiet());

  // The size is not taken at its word: the file's end is read for. A file that holds more than
  // its size said is there and is not read, because the bytes that were measured are a part of it;
  CHECK(config.size() > 10);
  fault::measuresShortPath = path;
  fault::measuresAtMost = 10;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(printedHas("Could not read all of"));
  CHECK(quiet());
  // ... one that says it is empty and holds something is there too, and no defaults go over it;
  fault::measuresShortPath = path;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(quiet());
  // ... so is one that holds less than its size said: its read stops at its end, short, with no
  // error (the short reads above stop inside the file, where the read for the end finds a byte);
  fault::measuresLongPath = path;
  fault::measuresExtra = 3;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(printedHas("Could not read all of"));
  CHECK(quiet());
  // ... and so is one whose end cannot be read, after all of its bytes
  fault::readsFailPath = path;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(printedHas("Could not read all of"));
  CHECK(fault::afterReadError == 0);
  CHECK(quiet());
  // After each of these the file is as it was.
  CHECK(contents(path) == config && !exists(tmp));
  // ... or where it says that it is empty.
  put(path, "");
  fault::readsFailPath = path;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(fault::afterReadError == 0);
  CHECK(quiet());
  // The same for a .tmp that is the file's only copy.
  clear(path);
  put(tmp, config);
  fault::measuresShortPath = tmp;
  fault::measuresAtMost = 10;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(quiet());
  fault::measuresShortPath = tmp;
  CHECK(isUnread(readWhole(path, 100)));
  CHECK(quiet());
  CHECK(contents(tmp) == config && !exists(path));

  // The file reads once nothing is in the way.
  clear(path);
  put(path, config);
  CHECK(isText(readWhole(path, 100), config));

  // Without a place for the reason, the answer is the same.
  char *text = tankalarm_posix_read_whole(path.c_str(), 100, nullptr);
  CHECK(text != nullptr && config == text);
  free(text);
  // ... nothing where the look fails, and nothing is opened then,
  fault::statPath = path;
  fault::statErrno = EIO;
  opensBefore = fault::fopens;
  text = tankalarm_posix_read_whole(path.c_str(), 100, nullptr);
  CHECK(text == nullptr && fault::fopens == opensBefore);
  free(text);
  CHECK(quiet());
  fault::fopenPath = path;
  fault::fopenErrno = EIO;
  CHECK(tankalarm_posix_read_whole(path.c_str(), 100, nullptr) == nullptr);
  CHECK(quiet());
  // ... also where nothing is saved: a file that was made and never written, or none.
  put(path, "");
  CHECK(tankalarm_posix_read_whole(path.c_str(), 100, nullptr) == nullptr);
  clear(path);
  CHECK(tankalarm_posix_read_whole(path.c_str(), 100, nullptr) == nullptr);
  CHECK(quiet());
}

// A start that follows the reader: it writes the defaults only where nothing is saved. A config
// that is there and does not read stays as it is, start after start, and is the config again once
// it reads.
static void testStartsWithAnUnreadConfig(const std::string &path, const std::string &tmp) {
  const std::string customer = "{\"site\":\"North tank\",\"monitors\":3}";
  auto start = [&]() {
    bootCleanup(path);
    const Whole saved = readWhole(path, 8192);
    if (saved.got) {
      return saved.text;
    }
    if (!saved.unread) {
      (void)write(path, "defaults");
    }
    return std::string("defaults");
  };
  fault::reset();
  clear(path);

  // A first start: nothing is saved, and the defaults go in.
  CHECK(start() == "defaults" && contents(path) == "defaults");
  CHECK(write(path, customer));

  // Starts while the config does not open: the defaults run, and are not written.
  fault::reset();
  fault::fopenPath = path;
  fault::fopenErrno = EIO;
  for (int i = 0; i < 3; ++i) {
    CHECK(start() == "defaults");
    CHECK(fault::opensToWrite == 0);
  }
  fault::reset();
  CHECK(contents(path) == customer && !exists(tmp));
  CHECK(start() == customer);

  // The same while its read stops short.
  fault::freadShortPath = path;
  CHECK(start() == "defaults");
  CHECK(fault::opensToWrite == 0);
  fault::reset();
  CHECK(start() == customer && contents(path) == customer);
  clear(path);
}

// One call of readFileToBuffer() into a buffer of outMax bytes that has guard bytes around it and
// is filled with 'Z' before the call.
struct BackupRead {
  bool ok = false;
  bool readFailed = false;
  bool tooLarge = false;
  size_t len = 0;
  std::string text;        // the outLen bytes that were handed on
  bool ended = false;      // a 0 stands after them
  bool guards = false;     // nothing was written outside the buffer
  bool untouched = false;  // the buffer is as it was before the call
};
static const size_t LEN_BEFORE = 12345;  // what the caller had in outLen before the call

// (tooLargeBefore: what the caller's flag for a file that does not fit held before the call.)
static BackupRead readForBackup(const char *relativePath, size_t outMax, bool tooLargeBefore = true) {
  static const size_t GUARD = 16;
  std::string room(GUARD + outMax + GUARD, 'G');
  char *out = &room[GUARD];
  memset(out, 'Z', outMax);
  BackupRead r;
  size_t len = LEN_BEFORE;
  bool readFailed = true;  // the function is to set it either way
  bool tooLarge = tooLargeBefore;  // and this one
  Serial.printed.clear();
  r.ok = readFileToBuffer(relativePath, out, outMax, len, readFailed, tooLarge);
  r.readFailed = readFailed;
  r.tooLarge = tooLarge;
  r.len = len;
  r.guards = room.compare(0, GUARD, std::string(GUARD, 'G')) == 0 &&
             room.compare(GUARD + outMax, GUARD, std::string(GUARD, 'G')) == 0;
  r.untouched = (std::string(out, outMax) == std::string(outMax, 'Z'));
  if (len < outMax) {
    r.text.assign(out, len);
    r.ended = (out[len] == '\0');
  }
  return r;
}
static bool isWholeFile(const BackupRead &r, const std::string &text) {
  return r.ok && !r.readFailed && !r.tooLarge && r.len == text.size() && r.text == text && r.ended && r.guards;
}
// Not read, and nothing of it handed on: the caller's length is 0, with an empty text in the
// buffer, or it is as it was, with the buffer as it was.
static bool nothingHandedOn(const BackupRead &r) {
  return !r.ok && r.guards &&
         ((r.len == 0 && r.ended && r.text.empty()) || (r.len == LEN_BEFORE && r.untouched));
}
static bool isNotThere(const BackupRead &r) { return nothingHandedOn(r) && !r.readFailed && !r.tooLarge; }
static bool isTooLarge(const BackupRead &r) { return nothingHandedOn(r) && !r.readFailed && r.tooLarge; }
static bool isReadFailed(const BackupRead &r) { return nothingHandedOn(r) && r.readFailed && !r.tooLarge; }

// The reader of the files that the FTP backup uploads. What it hands on takes the place of the
// last good backup on the FTP server, so it is the whole file or nothing, and it tells a file that
// is there and could not be read (the backup then says so) from one that is not there or does not
// fit (which the backup passes over), and of those two the one that does not fit (which ends the
// mark of a file that was started anew, where someone started the backup).
static void testBackupReader(const std::string &folder) {
  // The function's own path has 96 bytes, so the test works from inside its folder.
  char wasIn[4096];
  if (getcwd(wasIn, sizeof(wasIn)) == nullptr || chdir(folder.c_str()) != 0) {
    perror(folder.c_str());
    exit(2);
  }
  const char *rel = "/server_config.json";  // as the sketch's list names its files
  const std::string path = "server_config.json";
  const std::string tmp = path + ".tmp";
  const std::string config = "{\"serverName\":\"Tank Alarm Server\",\"ftpEnabled\":true}";
  const size_t MAX = 64;  // room for 63 bytes and the 0
  // Reading writes nothing, renames nothing and leaves nothing open, whatever it finds.
  auto quiet = [&]() {
    const bool ok = fault::opensToWrite == 0 && fault::renames == 0 && fault::filesOpen == 0;
    fault::reset();
    return ok;
  };
  fault::reset();
  clear(path);

  // Not there: not read, and that is no failed read.
  CHECK(isNotThere(readForBackup(rel, MAX)));
  CHECK(printedHas("fopen failed") && printedHas("errno=2"));
  CHECK(quiet());

  // The file, whole, with a 0 after it. A .tmp beside it is not read.
  put(path, config);
  CHECK(config.size() < MAX - 1);
  CHECK(isWholeFile(readForBackup(rel, MAX), config));
  CHECK(Serial.printed.empty());
  put(tmp, "a save that never took the file's place");
  CHECK(isWholeFile(readForBackup(rel, MAX), config));
  CHECK(quiet());
  // ... nor is it where the file's open is told, right after a call that failed, that the file is
  // not there: the look that follows finds the file, and the file is what is uploaded.
  const std::string other = path + ".other";
  fault::staleLookMissesPath = path;
  fault::statPath = other;
  fault::statErrno = EIO;
  CHECK(tankalarm_posix_path_state(other.c_str()) == -1);  // a call that fails, just before
  CHECK(isWholeFile(readForBackup(rel, MAX), config));
  CHECK(quiet());

  // An empty file is read as it is: no bytes (the FTP store functions refuse those).
  clear(path);
  put(path, "");
  CHECK(isWholeFile(readForBackup(rel, MAX), ""));
  CHECK(quiet());

  // As long as fits (outMax - 1 bytes, and the 0); one byte longer does not fit: not read, the
  // buffer is not written, and that is no failed read. It is told as a file that is there and
  // too large, whatever the caller's flag held, which a file that fits or is not there is not.
  put(path, std::string(MAX - 1, 'x'));
  CHECK(isWholeFile(readForBackup(rel, MAX), std::string(MAX - 1, 'x')));
  CHECK(isWholeFile(readForBackup(rel, MAX, false), std::string(MAX - 1, 'x')));
  put(path, std::string(MAX - 2, 'x'));
  CHECK(isWholeFile(readForBackup(rel, MAX), std::string(MAX - 2, 'x')));
  put(path, std::string(MAX, 'x'));
  BackupRead r = readForBackup(rel, MAX, false);
  CHECK(isTooLarge(r) && r.untouched);
  r = readForBackup(rel, MAX, true);
  CHECK(isTooLarge(r) && r.untouched);
  put(path, std::string(MAX + 40, 'x'));
  r = readForBackup(rel, MAX, false);
  CHECK(isTooLarge(r) && r.untouched);
  CHECK(quiet());
  // ... and so is one that is only in its .tmp
  clear(path);
  put(tmp, std::string(MAX, 'x'));
  r = readForBackup(rel, MAX, false);
  CHECK(isTooLarge(r) && r.untouched);
  CHECK(quiet());
  clear(path);
  CHECK(isNotThere(readForBackup(rel, MAX, false)) && isNotThere(readForBackup(rel, MAX, true)));
  fault::reset();

  // The file only in its .tmp is the file; an empty lone .tmp is nothing.
  clear(path);
  put(tmp, config);
  CHECK(isWholeFile(readForBackup(rel, MAX), config));
  CHECK(printedHas("Only in its .tmp"));
  put(tmp, "");
  CHECK(isNotThere(readForBackup(rel, MAX)));
  CHECK(quiet());

  // Something is there and does not open: the file, or its lone .tmp.
  clear(path);
  put(path, config);
  fault::fopenPath = path;
  fault::fopenErrno = EIO;
  r = readForBackup(rel, MAX);
  CHECK(isReadFailed(r) && r.untouched);
  CHECK(printedHas("errno=5"));
  CHECK(quiet());
  clear(path);
  put(tmp, config);
  fault::fopenPath = tmp;
  fault::fopenErrno = EIO;
  CHECK(isReadFailed(readForBackup(rel, MAX)));
  CHECK(quiet());

  // Its size cannot be told: a failed read, nothing is read after it, and nothing is written
  // into the buffer, whatever the file's length.
  clear(path);
  put(path, config);
  fault::seeksToEndFail = true;
  r = readForBackup(rel, MAX);
  CHECK(isReadFailed(r) && r.untouched);
  CHECK(quiet());
  fault::seekToEndLeavesErrorPath = path;
  r = readForBackup(rel, MAX);
  CHECK(isReadFailed(r) && r.untouched);
  CHECK(fault::afterReadError == 0);
  CHECK(quiet());
  put(path, std::string(MAX + 40, 'x'));
  fault::seeksToEndFail = true;
  r = readForBackup(rel, MAX);
  CHECK(isReadFailed(r) && r.untouched);
  CHECK(quiet());
  put(path, config);

  // The read stops short, with an error or without: a part is not handed on, and no read
  // follows the one that failed.
  fault::freadShortPath = path;
  r = readForBackup(rel, MAX);
  CHECK(isReadFailed(r) && r.len == 0);
  CHECK(printedHas("could not read all of"));
  CHECK(fault::afterReadError == 0);
  CHECK(quiet());
  fault::freadShortPath = path;
  fault::freadShortIsAnError = false;
  r = readForBackup(rel, MAX);
  CHECK(isReadFailed(r) && r.len == 0);
  CHECK(quiet());
  // ... or it hands on all that was asked for and leaves a read error: no read for the end then.
  fault::freadFullWithErrorPath = path;
  r = readForBackup(rel, MAX);
  CHECK(isReadFailed(r) && r.len == 0);
  CHECK(fault::afterReadError == 0);
  CHECK(quiet());

  // The size is not taken at its word: the file's end is read for. A file that holds more than
  // its size said is not uploaded as the bytes that were measured,
  fault::measuresShortPath = path;
  fault::measuresAtMost = 10;
  r = readForBackup(rel, MAX);
  CHECK(isReadFailed(r) && r.len == 0);
  CHECK(printedHas("could not read all of"));
  CHECK(quiet());
  // ... nor is one that says it is empty and holds something,
  fault::measuresShortPath = path;
  r = readForBackup(rel, MAX);
  CHECK(isReadFailed(r) && r.len == 0);
  CHECK(quiet());
  // ... one whose end cannot be read, after all of its bytes,
  fault::readsFailPath = path;
  r = readForBackup(rel, MAX);
  CHECK(isReadFailed(r) && r.len == 0);
  CHECK(fault::afterReadError == 0);
  CHECK(quiet());
  // ... or where it says that it is empty,
  put(path, "");
  fault::readsFailPath = path;
  r = readForBackup(rel, MAX);
  CHECK(isReadFailed(r) && r.len == 0);
  CHECK(fault::afterReadError == 0);
  CHECK(quiet());
  // ... and one that holds less than its size said (the read then stops short at its end).
  put(path, config);
  fault::measuresLongPath = path;
  fault::measuresExtra = 3;
  r = readForBackup(rel, MAX);
  CHECK(isReadFailed(r) && r.len == 0);
  CHECK(quiet());
  // The same for a .tmp that is the file's only copy.
  clear(path);
  put(tmp, config);
  fault::measuresShortPath = tmp;
  fault::measuresAtMost = 10;
  CHECK(isReadFailed(readForBackup(rel, MAX)));
  CHECK(quiet());
  fault::readsFailPath = tmp;
  CHECK(isReadFailed(readForBackup(rel, MAX)));
  CHECK(quiet());
  CHECK(contents(tmp) == config && !exists(path));

  // After each of these the file reads once nothing is in the way.
  clear(path);
  put(path, config);
  CHECK(isWholeFile(readForBackup(rel, MAX), config));
  CHECK(quiet());
  CHECK(fault::afterReadError == 0);

  clear(path);
  if (chdir(wasIn) != 0) {
    perror(wasIn);
    exit(2);
  }
}

// The clear of the FTP backup's marker. The marker is saved through the writer, so the .tmp of a
// save that failed can lie beside it, and alone such a .tmp would be read as the marker: of a
// stage that the backup has left behind. So the .tmp goes first, and nothing is removed while the
// folder cannot be looked at (the clear can follow a marker's save that failed, whose result is
// not kept).
static void testBackupMarkerClear(const std::string &folder) {
  char wasIn[4096];
  if (getcwd(wasIn, sizeof(wasIn)) == nullptr || chdir(folder.c_str()) != 0) {
    perror(folder.c_str());
    exit(2);
  }
  // The sketch's own name for the marker, which local() finds in the test's folder.
  CHECK(strncmp("/fs" FTP_BACKUP_MARKER_PATH, "/fs/", 4) == 0);
  const std::string marker = local("/fs" FTP_BACKUP_MARKER_PATH);
  const std::string tmp = marker + ".tmp";
  fault::reset();
  clear(marker);

  // No file system: no file call.
  put(marker, "1200:upload");
  put(tmp, "900:connect");
  mbedFS = nullptr;
  clearFtpBackupMarker();
  CHECK(fault::stats == 0 && fault::removes == 0 && exists(marker) && exists(tmp));
  mbedFS = &gMountedFs;

  // The marker and its .tmp go, the .tmp first, after one look.
  clearFtpBackupMarker();
  CHECK(!exists(marker) && !exists(tmp) && fault::removed == tmp + " " + marker + " ");
  CHECK(fault::stats == 1 && fault::changesAfterFailedCall == 0);
  fault::reset();
  // The marker alone: that there is no .tmp is asked twice (below), and the marker goes.
  put(marker, "1200:upload");
  clearFtpBackupMarker();
  CHECK(!exists(marker) && fault::stats == 2 && fault::removed == marker + " ");
  // One removal is tried, the marker's: a .tmp that the looks did not find is not asked to go.
  CHECK(fault::removes == 1);
  fault::reset();
  // Neither is there: nothing to do, and nothing left behind. The one removal tried is again
  // the marker's.
  clearFtpBackupMarker();
  CHECK(!exists(marker) && !exists(tmp) && fault::changesAfterFailedCall == 0);
  CHECK(fault::stats == 2 && fault::removes == 1);
  fault::reset();
  // A .tmp alone, left by a marker's save whose rename failed, goes too.
  put(tmp, "900:connect");
  clearFtpBackupMarker();
  CHECK(!exists(marker) && !exists(tmp));
  fault::reset();

  // The look fails: nothing is removed.
  put(marker, "1200:upload");
  put(tmp, "900:connect");
  fault::statPath = tmp;
  fault::statErrno = EIO;
  clearFtpBackupMarker();
  CHECK(fault::stats == 1 && fault::removes == 0 && exists(marker) && exists(tmp));
  fault::reset();
  // The .tmp's removal fails: the marker stays beside it, and is still what is read.
  fault::removeFailsPath = tmp;
  clearFtpBackupMarker();
  CHECK(fault::removes == 1 && contents(marker) == "1200:upload" && exists(tmp));
  fault::reset();
  // ... whatever its error is, but for "no such file" (below): LittleFS has others than EIO.
  fault::removeFailsPath = tmp;
  fault::removeErrno = EILSEQ;
  clearFtpBackupMarker();
  CHECK(fault::removes == 1 && contents(marker) == "1200:upload" && exists(tmp));
  fault::reset();

  // Right after a call that failed, the look can be told that the .tmp is not there (the folder
  // as it was one change earlier, or cut short): the marker alone would then go, and the .tmp
  // be read in its place. That answer is asked for once more, and the .tmp goes first.
  fault::staleLookMissesPath = tmp;
  fault::lastCallFailed = true;  // as after the marker's save that failed
  clearFtpBackupMarker();
  CHECK(!exists(marker) && !exists(tmp) && fault::removed == tmp + " " + marker + " ");
  CHECK(fault::stats == 2 && fault::changesAfterFailedCall == 0);
  fault::reset();
  // Where that second look fails, nothing is removed.
  put(marker, "1200:upload");
  put(tmp, "900:connect");
  fault::staleLookMissesPath = tmp;
  fault::statPath = tmp;
  fault::statErrno = EIO;
  fault::statsToPass = 1;
  fault::lastCallFailed = true;
  clearFtpBackupMarker();
  CHECK(fault::stats == 2 && fault::removes == 0 && exists(marker) && exists(tmp));
  fault::reset();
  // The other way round, it can be told of a .tmp that has gone since: that one's removal finds
  // nothing, which is no failure, and the marker goes.
  clear(marker);
  put(marker, "1200:upload");
  fault::staleLookSeesPath = tmp;
  fault::lastCallFailed = true;
  clearFtpBackupMarker();
  CHECK(!exists(marker) && !exists(tmp) && fault::removes == 2);
  CHECK(fault::changesAfterFailedCall == 0);
  fault::reset();

  clear(marker);
  if (chdir(wasIn) != 0) {
    perror(wasIn);
    exit(2);
  }
}

int main(int argc, char **argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: %s <folder>\n", argv[0]);
    return 2;
  }
  const std::string folder = argv[1];
  // The helpers take a path of 250 characters at the most, and the longest name the cases make
  // in the folder has 50: in a folder with a longer path they would fail one by one, with
  // nothing to say why.
  if (folder.size() > 200) {
    fprintf(stderr, "the test's folder has too long a path for this test (%zu characters, 200 at the most): %s\n",
            folder.size(), folder.c_str());
    return 2;
  }
  if (mkdir(folder.c_str(), 0755) != 0 && errno != EEXIST) {
    perror(folder.c_str());
    return 2;
  }
  const std::string path = folder + "/client_config.json";
  const std::string tmp = path + ".tmp";

  testFopenSaved(path, tmp);
  testPutTmpInPlace(path, tmp);
  testWriter(path, tmp);
  testBootCleanup(path, tmp);
  testBootCleanupOfAList(folder);
  testRecoverNamedTmp(folder);
  testStartsInARow(path, tmp);
  testEmptyTmp(path, tmp);
  testOpenerStartsAtTheStart(path, tmp);
  testFileSize(path);
  testOpenerRefusesWhatItCannotMeasure(path, tmp);
  testReadWhole(path, tmp);
  testStartsWithAnUnreadConfig(path, tmp);
  testBackupReader(folder);
  testBackupMarkerClear(folder);

  // Every helper closed what it opened, none renamed or removed a file while it had it open,
  // none read a file, or sought a place in it, after a read of that file had failed, none
  // changed the folder right after a call that had failed, and none opened to write a .tmp that
  // stat() showed as no kind of file.
  CHECK(fault::filesOpen == 0);
  CHECK(fault::openOnMoved == 0);
  CHECK(fault::afterReadError == 0);
  CHECK(fault::changesAfterFailedCall == 0);
  CHECK(fault::opensOfNoKind == 0);

  clear(path);
  if (failures != 0) {
    fprintf(stderr, "file_in_tmp: %d of %d checks failed\n", failures, checks);
    return 1;
  }
  printf("file_in_tmp: all %d checks passed\n", checks);
  return 0;
}
