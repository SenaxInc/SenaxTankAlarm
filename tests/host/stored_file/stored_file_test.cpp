// Host tests for TankAlarm-112025-Common/src/TankAlarm_StoredFile.h.
//
// The rule under test: a stored file that is there and was not read whole is never written over.
// Before it, a loader answered a file that failed to open, to be measured, to fit in memory or to
// be read like a file that was never saved, and the next save wrote empty data over the file. A
// mount that failed for any reason was answered with a format.
//
//   tankalarm_posix_read_saved()   tells "nothing was saved" from "there, and not read"
//   tankalarm_posix_set_aside()    moves a file that cannot be used out of the way, bytes kept
//   tankalarm_stored_may_save()    what a save may do, going by what the load found
//   tankalarm_mount_or_format()    formats only a device that holds no file system
//
// stat(), fopen(), fread(), fgetc(), ferror(), ftell(), fseek(), malloc(), remove() and rename()
// go through the wrappers below, which can make them fail. The files themselves are real, in a folder of the
// test's own.
//
// After every failure they make, the wrappers also do what the Opta's file system (LittleFS v1)
// can do after a failed read: the next look into the folder, by stat() or by an open, says "not
// there", whatever is there (fault::lookLies). The code under test has to stand that everywhere:
// no test asks for it. A file opened to read on such a look, and a remove, a rename or an open
// to write made on one (on LittleFS it would be made from a stale folder, and could undo the
// change before it), are counted, and the counts must stay 0 (see main()).
//
//   stored_file_test <folder>     writes its files into <folder>, which it makes

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "Arduino.h"

namespace fault {

std::string statPath;    // stat() of this path fails with statErrno
int statErrno = 0;
int statFailsAfter = 0;  // ... once this many stat() calls have been made (0: from the first)
std::string fopenPath;   // fopen() of this path fails with fopenErrno
int fopenErrno = 0;
bool freadShort = false;     // every fread() returns one byte less than was asked for
bool ftellFails = false;     // every ftell() fails
bool ftellSaysZero = false;  // every ftell() answers 0
long ftellShortBy = 0;       // every ftell() past this many bytes answers so many less
bool fseekFails = false;     // every fseek() fails
int fseekFailAt = 0;         // this fseek() fails, counted from 1 (0: none)
int fseeks = 0;              // fseek() calls made
bool fgetcFails = false;     // every fgetc() answers EOF for a read error, which ferror() then tells
bool fgetcFailed = false;    // ... one did
int fgetcs = 0;              // fgetc() calls made
bool mallocFails = false;    // every malloc() fails
bool removesFail = false;    // every remove() fails with EIO, and leaves the file
bool renamesFail = false;    // every rename() fails with EIO, and leaves the files as they were
bool renameMovesThenFails = false;  // every rename() moves the file, and then reports EIO
int stats = 0;           // calls counted, so that "nothing was touched" can be checked
int removes = 0;
int renames = 0;
int opensToWrite = 0;
int opensToRead = 0;
bool lookLies = false;   // the next stat() or open answers "not there" (ENOENT), whatever is there
int looksLied = 0;       // ... so many did, since reset()
std::vector<std::string> calls;  // "stat <path>", "open <path>", "remove <path>", "rename <path>", in order
// Never reset: what must not happen in any test.
int opensOnALie = 0;     // a file opened to read as the first look after a failed call
int changesOnALie = 0;   // a remove, a rename or an open to write as the first look after a failed call

// A call was made to fail: the folder's next answer is not to be trusted.
void failed() { lookLies = true; }

void reset() {
  statPath.clear();
  statErrno = 0;
  statFailsAfter = 0;
  fopenPath.clear();
  fopenErrno = 0;
  freadShort = false;
  ftellFails = false;
  ftellSaysZero = false;
  ftellShortBy = 0;
  fseekFails = false;
  fseekFailAt = 0;
  fseeks = 0;
  fgetcFails = false;
  fgetcFailed = false;
  fgetcs = 0;
  mallocFails = false;
  removesFail = false;
  renamesFail = false;
  renameMovesThenFails = false;
  stats = 0;
  removes = 0;
  renames = 0;
  opensToWrite = 0;
  opensToRead = 0;
  lookLies = false;
  looksLied = 0;
  calls.clear();
}

}  // namespace fault

static int test_stat(const char *path, struct stat *st) {
  ++fault::stats;
  fault::calls.push_back(std::string("stat ") + path);
  if (!fault::statPath.empty() && fault::statPath == path && fault::stats > fault::statFailsAfter) {
    errno = fault::statErrno;
    if (errno != ENOENT) {
      fault::failed();
    }
    return -1;
  }
  if (fault::lookLies) {
    fault::lookLies = false;
    ++fault::looksLied;
    errno = ENOENT;
    return -1;
  }
  return stat(path, st);
}

static FILE *test_fopen(const char *path, const char *mode) {
  const bool writing = strchr(mode, 'w') != nullptr || strchr(mode, 'a') != nullptr || strchr(mode, '+') != nullptr;
  fault::calls.push_back(std::string("open ") + path);
  if (!fault::fopenPath.empty() && fault::fopenPath == path) {
    errno = fault::fopenErrno;
    if (errno != ENOENT) {
      fault::failed();
    }
    return nullptr;
  }
  if (writing) {
    ++fault::opensToWrite;
    if (fault::lookLies) {
      fault::lookLies = false;
      ++fault::changesOnALie;
    }
    return fopen(path, mode);
  }
  ++fault::opensToRead;
  if (fault::lookLies) {
    fault::lookLies = false;
    ++fault::looksLied;
    ++fault::opensOnALie;
    errno = ENOENT;
    return nullptr;
  }
  return fopen(path, mode);
}

static size_t test_fread(void *buf, size_t size, size_t count, FILE *fp) {
  const size_t got = fread(buf, size, count, fp);
  if (fault::freadShort && got > 0) {
    fault::failed();
    return got - 1;
  }
  return got;
}

static long test_ftell(FILE *fp) {
  if (fault::ftellFails) {
    errno = EIO;
    fault::failed();
    return -1;
  }
  if (fault::ftellSaysZero) {
    return 0;
  }
  const long at = ftell(fp);
  return (fault::ftellShortBy > 0 && at > fault::ftellShortBy) ? at - fault::ftellShortBy : at;
}

static int test_fseek(FILE *fp, long offset, int whence) {
  ++fault::fseeks;
  if (fault::fseekFails || fault::fseeks == fault::fseekFailAt) {
    errno = EIO;
    fault::failed();
    return -1;
  }
  return fseek(fp, offset, whence);
}

static int test_fgetc(FILE *fp) {
  ++fault::fgetcs;
  if (fault::fgetcFails) {
    fault::fgetcFailed = true;
    errno = EIO;
    fault::failed();
    return EOF;
  }
  return fgetc(fp);
}

static int test_ferror(FILE *fp) { return fault::fgetcFailed ? 1 : ferror(fp); }

static void *test_malloc(size_t size) { return fault::mallocFails ? nullptr : malloc(size); }

static int test_remove(const char *path) {
  ++fault::removes;
  fault::calls.push_back(std::string("remove ") + path);
  if (fault::removesFail) {
    errno = EIO;
    fault::failed();
    return -1;
  }
  if (fault::lookLies) {
    fault::lookLies = false;
    ++fault::changesOnALie;
  }
  return remove(path);
}

static int test_rename(const char *from, const char *to) {
  ++fault::renames;
  fault::calls.push_back(std::string("rename ") + from);
  if (fault::renamesFail) {
    errno = EIO;
    fault::failed();
    return -1;
  }
  if (fault::lookLies) {
    fault::lookLies = false;
    ++fault::changesOnALie;
  }
  const int renamed = rename(from, to);
  if (renamed == 0 && fault::renameMovesThenFails) {
    errno = EIO;
    fault::failed();
    return -1;
  }
  return renamed;
}

// Only calls are replaced: "struct stat" stays as it is. The system headers are in already.
#define stat(path, st) test_stat(path, st)
#define fopen test_fopen
#define fread test_fread
#define fgetc test_fgetc
#define ferror test_ferror
#define ftell test_ftell
#define fseek test_fseek
#define malloc test_malloc
#define remove test_remove
#define rename test_rename
#define TANKALARM_POSIX_FILE_IO_AVAILABLE
#include "TankAlarm_Platform.h"
#include "TankAlarm_StoredFile.h"
#undef stat
#undef fopen
#undef fread
#undef fgetc
#undef ferror
#undef ftell
#undef fseek
#undef malloc
#undef remove
#undef rename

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
  if (!text.empty() && fwrite(text.data(), 1, text.size(), fp) != text.size()) {
    perror(path.c_str());
    exit(2);
  }
  fclose(fp);
}

// A clean slate for one case: the file, its .tmp and the two names a file is moved aside to.
static void clear(const std::string &path) {
  fault::reset();
  Serial.printed.clear();
  gDelays.clear();
  unlink(path.c_str());
  unlink((path + ".tmp").c_str());
  unlink((path + ".bad").c_str());
  unlink((path + ".unread").c_str());
}

// What the reader answered, with the text it handed out (freed here). Each time it must also tell
// whether the file was unread for want of memory alone.
struct Loaded {
  TankAlarmStored stored;
  bool gaveText;
  std::string text;
  size_t len;
};

static Loaded load(const std::string &path, size_t maxBytes) {
  char *text = (char *)0x1;  // must be set by the reader, also when it has nothing
  size_t len = 12345;
  bool noMemory = !fault::mallocFails;  // must be set too
  Loaded out;
  out.stored = tankalarm_posix_read_saved(path.c_str(), maxBytes, &text, &len, &noMemory);
  CHECK(noMemory == (out.stored == TANKALARM_STORED_UNREAD &&
                     (fault::mallocFails || fault::fopenErrno == ENOMEM || fault::statErrno == ENOMEM)));
  out.gaveText = (text != nullptr);
  out.len = len;
  if (text != nullptr) {
    out.text.assign(text, len);
    CHECK(text[len] == '\0');
    free(text);
  }
  return out;
}

// --- tankalarm_posix_read_saved() ------------------------------------------------------------

static void testReadNothingSaved(const std::string &path) {
  clear(path);
  Loaded got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_NONE);
  CHECK(!got.gaveText);
  CHECK(got.len == 0);
  CHECK(!exists(path));
  CHECK(!exists(path + ".tmp"));
  CHECK(fault::opensToWrite == 0);
}

static void testReadWhole(const std::string &path) {
  clear(path);
  put(path, "{\"contacts\":[1,2,3]}");
  Loaded got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_READ);
  CHECK(got.gaveText);
  CHECK(got.text == "{\"contacts\":[1,2,3]}");
  CHECK(got.len == 20);
  CHECK(contents(path) == "{\"contacts\":[1,2,3]}");
  CHECK(fault::opensToWrite == 0);

  // Bytes are handed out as they are, a '\0' among them too.
  clear(path);
  put(path, std::string("ab\0cd", 5));
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_READ);
  CHECK(got.len == 5);
  CHECK(got.text == std::string("ab\0cd", 5));
}

static void testReadSizeLimit(const std::string &path) {
  // Exactly the most the caller takes is read.
  clear(path);
  put(path, std::string(64, 'x'));
  Loaded got = load(path, 64);
  CHECK(got.stored == TANKALARM_STORED_READ);
  CHECK(got.len == 64);

  // One byte more is there and is not read: unread, never "nothing saved".
  clear(path);
  put(path, std::string(65, 'x'));
  got = load(path, 64);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  CHECK(!got.gaveText);
  CHECK(got.len == 0);
  CHECK(contents(path) == std::string(65, 'x'));
  CHECK(Serial.printed.find("larger than this firmware reads") != std::string::npos);
  CHECK(fault::opensToWrite == 0);
}

static void testReadEmptyFile(const std::string &path) {
  // An empty file holds nothing that a save could lose.
  clear(path);
  put(path, "");
  Loaded got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_NONE);
  CHECK(!got.gaveText);
  CHECK(exists(path));

  // A file that measures 0 bytes and then hands out a byte is not empty.
  clear(path);
  put(path, "data");
  fault::ftellSaysZero = true;
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  CHECK(!got.gaveText);
  fault::reset();
  CHECK(contents(path) == "data");

  // A file that measures 0 bytes and whose one read fails is not known to be empty.
  clear(path);
  put(path, "");
  fault::fgetcFails = true;
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  CHECK(!got.gaveText);
  CHECK(Serial.printed.find("measures 0 bytes and does not read as empty") != std::string::npos);
  fault::reset();
}

static void testReadMeasuredShort(const std::string &path) {
  // A file that measures less than it holds: the bytes that were measured are a part of it.
  // The part can look whole by itself (here, short by 12, it is the first of two lines):
  // read as the file, it would be what the next save writes.
  const std::string whole = "first line\nsecond line\n";
  for (const long shortBy : {1L, 2L, 12L, 22L}) {
    clear(path);
    put(path, whole);
    fault::ftellShortBy = shortBy;
    Loaded got = load(path, 100);
    CHECK(got.stored == TANKALARM_STORED_UNREAD);
    CHECK(!got.gaveText);
    CHECK(got.len == 0);
    CHECK(Serial.printed.find("it holds more than it measured") != std::string::npos);
    CHECK(fault::opensToWrite == 0);
    fault::reset();
    CHECK(contents(path) == whole);
  }
  // ... and so within the size the caller takes: the limit is not what tells.
  clear(path);
  put(path, whole);
  fault::ftellShortBy = 12;
  Loaded got = load(path, whole.size() - 12);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  CHECK(!got.gaveText);
  CHECK(Serial.printed.find("it holds more than it measured") != std::string::npos);
  fault::reset();

  // The look past the measured bytes fails: the end is not known, so neither is the file.
  clear(path);
  put(path, whole);
  fault::fgetcFails = true;
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  CHECK(!got.gaveText);
  CHECK(Serial.printed.find("its end could not be read") != std::string::npos);
  fault::reset();

  // A file that measures what it holds is read with one look past its end, and no more.
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_READ);
  CHECK(got.text == whole);
  CHECK(fault::fgetcs == 1);
  // The same from its .tmp, when only that is there.
  clear(path);
  put(path + ".tmp", whole);
  fault::ftellShortBy = 1;
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  CHECK(!got.gaveText);
  fault::reset();
  CHECK(contents(path + ".tmp") == whole);
}

static void testReadFromLoneTmp(const std::string &path) {
  // Only its .tmp is there (its rename failed): that is the file.
  clear(path);
  put(path + ".tmp", "only copy");
  Loaded got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_READ);
  CHECK(got.text == "only copy");
  CHECK(!exists(path));
  CHECK(contents(path + ".tmp") == "only copy");

  // An empty .tmp alone: nothing was saved.
  clear(path);
  put(path + ".tmp", "");
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_NONE);

  // A .tmp beside the file is a save that never took its place: the file is read.
  clear(path);
  put(path, "the file");
  put(path + ".tmp", "half a sa");
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_READ);
  CHECK(got.text == "the file");
  CHECK(contents(path + ".tmp") == "half a sa");
}

static void testReadDoesNotOpen(const std::string &path) {
  // The file is there and does not open: unread, whatever the error.
  const int errors[] = {EIO, ENOMEM, ENODEV, EACCES, EMFILE, 0};
  for (int err : errors) {
    clear(path);
    put(path, "kept");
    fault::fopenPath = path;
    fault::fopenErrno = err;
    Loaded got = load(path, 100);
    CHECK(got.stored == TANKALARM_STORED_UNREAD);
    CHECK(!got.gaveText);
    CHECK(got.len == 0);
    CHECK(fault::opensToWrite == 0);
    fault::reset();
    CHECK(contents(path) == "kept");
  }

  // Only its .tmp is there, and that does not open.
  clear(path);
  put(path + ".tmp", "kept");
  fault::fopenPath = path + ".tmp";
  fault::fopenErrno = EIO;
  Loaded got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  fault::reset();
  CHECK(contents(path + ".tmp") == "kept");
}

static void testReadFails(const std::string &path) {
  // Its size cannot be told.
  clear(path);
  put(path, "kept");
  fault::ftellFails = true;
  Loaded got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  CHECK(!got.gaveText);
  CHECK(Serial.printed.find("its size cannot be told") != std::string::npos);

  clear(path);
  put(path, "kept");
  fault::fseekFails = true;
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  CHECK(!got.gaveText);

  // The look at the size seeks to the end, and back. Where the way back fails, the size is not
  // told (tankalarm_posix_file_size() answers -1: the place would be at the file's end, where a
  // read finds nothing), and nothing more is asked of the file: it counts as not read.
  clear(path);
  put(path, "kept");
  fault::fseekFailAt = 2;
  got = load(path, 100);
  CHECK(fault::fseeks == 2);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  CHECK(!got.gaveText);
  // ... and where the way there fails.
  clear(path);
  put(path, "kept");
  fault::fseekFailAt = 1;
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  CHECK(!got.gaveText);

  // No memory for it.
  clear(path);
  put(path, "kept");
  fault::mallocFails = true;
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  CHECK(!got.gaveText);
  CHECK(Serial.printed.find("no memory to read it") != std::string::npos);

  // A read that hands out less than the file holds.
  clear(path);
  put(path, "kept");
  fault::freadShort = true;
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  CHECK(!got.gaveText);
  CHECK(got.len == 0);
  CHECK(Serial.printed.find("a read failed") != std::string::npos);

  CHECK(fault::opensToWrite == 0);
  fault::reset();
  CHECK(contents(path) == "kept");

  // The same file reads once the trouble is over, with the place where the look at the size put
  // it back: two seeks in all.
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_READ);
  CHECK(got.text == "kept");
  CHECK(fault::fseeks == 2);
}

static void testReadLooksFirst(const std::string &path) {
  // The file is looked at before it is opened, and its .tmp is tried when it is not there.
  clear(path);
  put(path, "kept");
  Loaded got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_READ);
  CHECK(fault::calls.size() == 2);
  CHECK(fault::calls[0] == "stat " + path);
  CHECK(fault::calls[1] == "open " + path);

  // (tankalarm_posix_fopen_saved() asks for the file once more before it opens the .tmp.)
  clear(path);
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_NONE);
  CHECK(fault::calls.size() == 4);
  CHECK(fault::calls[0] == "stat " + path);
  CHECK(fault::calls[1] == "open " + path);
  CHECK(fault::calls[2] == "stat " + path);
  CHECK(fault::calls[3] == "open " + path + ".tmp");

  // The look fails: nothing is opened (that open would be the first look after a failed call,
  // which the file system can answer with "not there"), and the file counts as not read.
  // Whatever the error, and with none told too.
  const int errors[] = {EIO, ENODEV, ENOMEM, EACCES, 0};
  for (int err : errors) {
    clear(path);
    put(path, "kept");
    fault::statPath = path;
    fault::statErrno = err;
    got = load(path, 100);
    CHECK(got.stored == TANKALARM_STORED_UNREAD);
    CHECK(!got.gaveText);
    CHECK(got.len == 0);
    CHECK(fault::stats == 1);
    CHECK(fault::opensToRead == 0);
    CHECK(fault::opensToWrite == 0);
    CHECK(Serial.printed.find("did not open, or could not be looked for") != std::string::npos);
    fault::reset();
    CHECK(contents(path) == "kept");
  }
  // ... also where nothing is saved: that is not known then.
  clear(path);
  fault::statPath = path;
  fault::statErrno = EIO;
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  CHECK(fault::opensToRead == 0);
  fault::reset();

  // The look found the file, and the open says it is not there: one of the two is wrong, so
  // this is not "nothing was saved". The .tmp is not asked: beside a file it is a save that
  // never took the file's place.
  clear(path);
  put(path, "kept");
  fault::fopenPath = path;
  fault::fopenErrno = ENOENT;
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  CHECK(!got.gaveText);
  CHECK(fault::calls.size() == 2);
  CHECK(fault::calls[0] == "stat " + path);
  CHECK(fault::calls[1] == "open " + path);
  CHECK(Serial.printed.find("did not open, or could not be looked for") != std::string::npos);
  fault::reset();
  CHECK(contents(path) == "kept");
  // ... with such a .tmp beside it: a save cut short, a whole one, an empty one. None of them
  // is read for the file. (The empty one would be "nothing was saved", and the next save
  // would write over the file.)
  const char *const leftovers[] = {"half a sa", "a whole save that never took its place", ""};
  for (const char *leftover : leftovers) {
    clear(path);
    put(path, "kept");
    put(path + ".tmp", leftover);
    fault::fopenPath = path;
    fault::fopenErrno = ENOENT;
    got = load(path, 100);
    CHECK(got.stored == TANKALARM_STORED_UNREAD);
    CHECK(!got.gaveText);
    CHECK(got.len == 0);
    CHECK(fault::calls.size() == 2);
    CHECK(fault::opensToRead == 0);  // the one open that was tried is the one made to fail
    CHECK(fault::opensToWrite == 0);
    fault::reset();
    CHECK(contents(path) == "kept");
    CHECK(contents(path + ".tmp") == leftover);
    // The same file reads once the open answers again, and the .tmp stays out of it.
    got = load(path, 100);
    CHECK(got.stored == TANKALARM_STORED_READ);
    CHECK(got.text == "kept");
  }
  // Any other error of that open: unread too, and the .tmp is not asked either.
  clear(path);
  put(path, "kept");
  put(path + ".tmp", "half a sa");
  fault::fopenPath = path;
  fault::fopenErrno = EIO;
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  CHECK(fault::calls.size() == 2);
  fault::reset();
  // The look found no file and the open finds none, nor a .tmp: nothing was saved.
  clear(path);
  fault::fopenPath = path;
  fault::fopenErrno = ENOENT;
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_NONE);
  fault::reset();
}

static void testReadAfterFailedCall(const std::string &path) {
  // A call before this one failed, so the folder's next answer is "not there", whatever is
  // there. The reader's look takes that answer, and the reader does not go by it.
  clear(path);
  put(path, "kept");
  fault::failed();
  Loaded got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_READ);
  CHECK(got.text == "kept");
  CHECK(fault::looksLied == 1);
  CHECK(fault::opensToRead == 1);

  clear(path);
  put(path + ".tmp", "only copy");
  fault::failed();
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_READ);
  CHECK(got.text == "only copy");

  // The look says "not there" of a file that has a .tmp beside it: the file is read, since it
  // is asked for before its .tmp.
  clear(path);
  put(path, "kept");
  put(path + ".tmp", "half a sa");
  fault::failed();
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_READ);
  CHECK(got.text == "kept");
  CHECK(fault::looksLied == 1);
  CHECK(fault::calls.size() == 2);
  CHECK(fault::calls[1] == "open " + path);

  clear(path);
  fault::failed();
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_NONE);
  CHECK(fault::looksLied == 1);

  // A try that failed, and the next try: it reads the file. ("Nothing was saved" there would
  // let the next save write over it.) Whichever call of the first try it was that failed.
  for (int which = 0; which < 6; ++which) {
    clear(path);
    put(path, "kept");
    switch (which) {
      case 0: fault::statPath = path; fault::statErrno = EIO; break;
      case 1: fault::fopenPath = path; fault::fopenErrno = EIO; break;
      case 2: fault::ftellFails = true; break;
      case 3: fault::fseekFails = true; break;
      case 4: fault::freadShort = true; break;
      default: fault::fgetcFails = true; break;
    }
    got = load(path, 100);
    CHECK(got.stored == TANKALARM_STORED_UNREAD);
    CHECK(fault::lookLies);
    // The trouble is over; what it left behind in the file system is not.
    fault::statPath.clear();
    fault::fopenPath.clear();
    fault::ftellFails = false;
    fault::fseekFails = false;
    fault::freadShort = false;
    fault::fgetcFails = false;
    fault::fgetcFailed = false;
    got = load(path, 100);
    CHECK(got.stored == TANKALARM_STORED_READ);
    CHECK(got.text == "kept");
    CHECK(fault::looksLied == 1);
    CHECK(!fault::lookLies);
  }

  // The same for a file that is only in its .tmp.
  clear(path);
  put(path + ".tmp", "only copy");
  fault::fopenPath = path + ".tmp";
  fault::fopenErrno = EIO;
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_UNREAD);
  fault::fopenPath.clear();
  got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_READ);
  CHECK(got.text == "only copy");
}

// --- tankalarm_posix_set_aside() --------------------------------------------------------------

static void testSetAsideFile(const std::string &path) {
  clear(path);
  put(path, "old bytes");
  CHECK(tankalarm_posix_set_aside(path.c_str(), ".bad"));
  CHECK(!exists(path));
  CHECK(!exists(path + ".tmp"));
  CHECK(contents(path + ".bad") == "old bytes");
  CHECK(fault::opensToWrite == 0);

  // A load now finds nothing, and a save starts a new file. The old bytes stay.
  Loaded got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_NONE);
  CHECK(tankalarm_posix_write_file_atomic(path.c_str(), "new", 3));
  CHECK(contents(path) == "new");
  CHECK(contents(path + ".bad") == "old bytes");
}

static void testSetAsideFileWithTmp(const std::string &path) {
  // The .tmp beside the file goes first: with the file gone it would pass for the file.
  clear(path);
  put(path, "old bytes");
  put(path + ".tmp", "half a sa");
  CHECK(tankalarm_posix_set_aside(path.c_str(), ".unread"));
  CHECK(!exists(path));
  CHECK(!exists(path + ".tmp"));
  CHECK(contents(path + ".unread") == "old bytes");
  Loaded got = load(path, 100);
  CHECK(got.stored == TANKALARM_STORED_NONE);

  // When that .tmp cannot be removed, nothing is moved.
  clear(path);
  put(path, "old bytes");
  put(path + ".tmp", "half a sa");
  fault::removesFail = true;
  CHECK(!tankalarm_posix_set_aside(path.c_str(), ".unread"));
  CHECK(fault::renames == 0);
  fault::reset();
  CHECK(contents(path) == "old bytes");
  CHECK(contents(path + ".tmp") == "half a sa");
  CHECK(!exists(path + ".unread"));
}

static void testSetAsideLoneTmp(const std::string &path) {
  // Only its .tmp is there: that is what a load reads, and what is moved.
  clear(path);
  put(path + ".tmp", "only copy");
  CHECK(tankalarm_posix_set_aside(path.c_str(), ".bad"));
  CHECK(!exists(path));
  CHECK(!exists(path + ".tmp"));
  CHECK(contents(path + ".bad") == "only copy");
  CHECK(fault::removes == 0);
}

static void testSetAsideNothingThere(const std::string &path) {
  clear(path);
  CHECK(tankalarm_posix_set_aside(path.c_str(), ".bad"));
  CHECK(!exists(path + ".bad"));
  CHECK(fault::renames == 0);
  CHECK(fault::removes == 0);
}

static void testSetAsideCannotTell(const std::string &path) {
  // The look that comes before the two that count fails: the first of those would be the one
  // that cannot be trusted, so nothing is looked at further, and nothing is moved.
  clear(path);
  put(path, "old bytes");
  fault::statPath = path + ".bad";
  fault::statErrno = EIO;
  CHECK(!tankalarm_posix_set_aside(path.c_str(), ".bad"));
  CHECK(fault::stats == 1);
  CHECK(fault::renames == 0);
  CHECK(fault::removes == 0);
  fault::reset();
  CHECK(contents(path) == "old bytes");
  CHECK(!exists(path + ".bad"));

  // Whether the file is there cannot be told.
  clear(path);
  put(path, "old bytes");
  fault::statPath = path;
  fault::statErrno = EIO;
  CHECK(!tankalarm_posix_set_aside(path.c_str(), ".bad"));
  CHECK(fault::renames == 0);
  CHECK(fault::removes == 0);
  fault::reset();
  CHECK(contents(path) == "old bytes");
  CHECK(!exists(path + ".bad"));

  // Whether its .tmp is there cannot be told.
  clear(path);
  put(path, "old bytes");
  put(path + ".tmp", "half a sa");
  fault::statPath = path + ".tmp";
  fault::statErrno = EIO;
  CHECK(!tankalarm_posix_set_aside(path.c_str(), ".bad"));
  CHECK(fault::renames == 0);
  CHECK(fault::removes == 0);
  fault::reset();
  CHECK(contents(path) == "old bytes");
  CHECK(contents(path + ".tmp") == "half a sa");

  // No file system at all (every path answers ENODEV).
  clear(path);
  fault::statPath = path;
  fault::statErrno = ENODEV;
  CHECK(!tankalarm_posix_set_aside(path.c_str(), ".unread"));
  CHECK(fault::renames == 0);
}

static void testSetAsideRenameFails(const std::string &path) {
  clear(path);
  put(path, "old bytes");
  fault::renamesFail = true;
  bool renameFailed = false;
  CHECK(!tankalarm_posix_set_aside(path.c_str(), ".bad", &renameFailed));
  CHECK(renameFailed);
  fault::reset();
  CHECK(contents(path) == "old bytes");
  CHECK(!exists(path + ".bad"));

  clear(path);
  put(path + ".tmp", "only copy");
  fault::renamesFail = true;
  renameFailed = false;
  CHECK(!tankalarm_posix_set_aside(path.c_str(), ".bad", &renameFailed));
  CHECK(renameFailed);
  fault::reset();
  CHECK(contents(path + ".tmp") == "only copy");

  // A rename that moved the file and failed after that is not taken for a move either: on
  // LittleFS v1 such a rename can leave the file hidden from every look, so that a save made
  // in its place is not found by its name until a restart. Nothing is written until then.
  clear(path);
  put(path, "old bytes");
  fault::renameMovesThenFails = true;
  renameFailed = false;
  CHECK(!tankalarm_posix_set_aside(path.c_str(), ".bad", &renameFailed));
  CHECK(renameFailed);
  fault::reset();
  CHECK(!exists(path));
  CHECK(contents(path + ".bad") == "old bytes");
  // ... and without a flag to set, the answer is the same.
  clear(path);
  put(path, "old bytes");
  fault::renameMovesThenFails = true;
  CHECK(!tankalarm_posix_set_aside(path.c_str(), ".bad"));
  fault::reset();

  // After the failed rename one look is made, and what it says is not used: it takes the
  // answer that can be wrong, so that what runs next does not get it.
  clear(path);
  put(path, "old bytes");
  fault::renamesFail = true;
  CHECK(!tankalarm_posix_set_aside(path.c_str(), ".bad"));
  CHECK(fault::looksLied == 1);
  CHECK(fault::calls.size() == 5);
  CHECK(fault::calls[3] == "rename " + path);
  CHECK(fault::calls[4] == "stat " + path + ".bad");
  CHECK(fault::stats == 4);
  fault::reset();
  CHECK(contents(path) == "old bytes");
  // ... the same when that look fails too.
  clear(path);
  put(path, "old bytes");
  fault::renamesFail = true;
  fault::statPath = path + ".bad";
  fault::statErrno = EIO;
  fault::statFailsAfter = 3;  // the looks before the rename work; the one after it does not
  renameFailed = false;
  CHECK(!tankalarm_posix_set_aside(path.c_str(), ".bad", &renameFailed));
  CHECK(renameFailed);
  CHECK(fault::renames == 1);
  CHECK(fault::stats == 4);
  fault::reset();
  CHECK(contents(path) == "old bytes");

  // The flag is set by a failed rename only: a move that was not tried, or that worked, leaves
  // it as it was.
  clear(path);
  put(path, "old bytes");
  put(path + ".tmp", "half a sa");
  fault::removesFail = true;
  renameFailed = false;
  CHECK(!tankalarm_posix_set_aside(path.c_str(), ".bad", &renameFailed));
  CHECK(!renameFailed);
  fault::reset();
  clear(path);
  put(path, "old bytes");
  fault::statPath = path;
  fault::statErrno = EIO;
  CHECK(!tankalarm_posix_set_aside(path.c_str(), ".bad", &renameFailed));
  CHECK(!renameFailed);
  fault::reset();
  CHECK(tankalarm_posix_set_aside(path.c_str(), ".bad", &renameFailed));
  CHECK(!renameFailed);
  CHECK(contents(path + ".bad") == "old bytes");
  CHECK(tankalarm_posix_set_aside(path.c_str(), ".bad", &renameFailed));  // nothing is there
  CHECK(!renameFailed);
}

static void testSetAsideAfterFailedCall(const std::string &path) {
  // A call before this one failed, so the folder's next answer is "not there", whatever is
  // there. The helper's first look takes that answer, and does not go by it: the file is moved
  // (taken for "nothing is there", it would stay, and the next save would write over it).
  clear(path);
  put(path, "old bytes");
  fault::failed();
  CHECK(tankalarm_posix_set_aside(path.c_str(), ".unread"));
  CHECK(fault::looksLied == 1);
  CHECK(fault::calls.size() == 4);
  CHECK(fault::calls[0] == "stat " + path + ".unread");
  CHECK(fault::calls[1] == "stat " + path);
  CHECK(fault::calls[2] == "stat " + path + ".tmp");
  CHECK(fault::calls[3] == "rename " + path);
  CHECK(!exists(path));
  CHECK(contents(path + ".unread") == "old bytes");

  // The same with a .tmp beside the file, and with the .tmp alone.
  clear(path);
  put(path, "old bytes");
  put(path + ".tmp", "half a sa");
  fault::failed();
  CHECK(tankalarm_posix_set_aside(path.c_str(), ".bad"));
  CHECK(!exists(path));
  CHECK(!exists(path + ".tmp"));
  CHECK(contents(path + ".bad") == "old bytes");

  clear(path);
  put(path + ".tmp", "only copy");
  fault::failed();
  CHECK(tankalarm_posix_set_aside(path.c_str(), ".bad"));
  CHECK(!exists(path + ".tmp"));
  CHECK(contents(path + ".bad") == "only copy");
  CHECK(fault::removes == 0);

  // Nothing is there: so it says, after the look that does not count.
  clear(path);
  fault::failed();
  CHECK(tankalarm_posix_set_aside(path.c_str(), ".bad"));
  CHECK(fault::stats == 3);
  CHECK(fault::renames == 0);
  CHECK(fault::removes == 0);

  // An older copy that was moved aside before is no reason not to look: it is replaced.
  clear(path);
  put(path + ".unread", "older");
  put(path, "newer");
  fault::failed();
  CHECK(tankalarm_posix_set_aside(path.c_str(), ".unread"));
  CHECK(contents(path + ".unread") == "newer");
  CHECK(!exists(path));
}

static void testSetAsideReplacesOlder(const std::string &path) {
  // One copy is kept, the newest.
  clear(path);
  put(path + ".bad", "older");
  put(path, "newer");
  CHECK(tankalarm_posix_set_aside(path.c_str(), ".bad"));
  CHECK(contents(path + ".bad") == "newer");
  CHECK(!exists(path));
}

static void testSetAsideBadNames(const std::string &path) {
  clear(path);
  put(path, "old bytes");
  CHECK(!tankalarm_posix_set_aside(path.c_str(), ""));
  CHECK(!tankalarm_posix_set_aside(path.c_str(), ".12345678901"));
  CHECK(!tankalarm_posix_set_aside("", ".bad"));
  const std::string longPath = path + std::string(241, 'x');
  CHECK(!tankalarm_posix_set_aside(longPath.c_str(), ".bad"));
  CHECK(fault::renames == 0);
  CHECK(contents(path) == "old bytes");
}

// --- tankalarm_stored_may_save() --------------------------------------------------------------

static void testMaySaveNoneAndRead(const std::string &path) {
  for (int refilled = 0; refilled < 2; ++refilled) {
    clear(path);
    put(path, "old bytes");
    bool moveFailed = false;
    TankAlarmStored stored = TANKALARM_STORED_NONE;
    CHECK(tankalarm_stored_may_save(path.c_str(), &stored, refilled != 0, &moveFailed));
    CHECK(stored == TANKALARM_STORED_NONE);
    stored = TANKALARM_STORED_READ;
    CHECK(tankalarm_stored_may_save(path.c_str(), &stored, refilled != 0, &moveFailed));
    CHECK(stored == TANKALARM_STORED_READ);
    CHECK(!moveFailed);
    // The file is not looked at, and not touched.
    CHECK(fault::stats == 0);
    CHECK(fault::renames == 0);
    CHECK(fault::removes == 0);
    CHECK(contents(path) == "old bytes");
  }
}

static void testMaySaveDamaged(const std::string &path) {
  // Read whole and of no use: moved aside as .bad, for either kind of file.
  for (int refilled = 0; refilled < 2; ++refilled) {
    clear(path);
    put(path, "not json");
    bool moveFailed = false;
    TankAlarmStored stored = TANKALARM_STORED_DAMAGED;
    CHECK(tankalarm_stored_may_save(path.c_str(), &stored, refilled != 0, &moveFailed));
    CHECK(stored == TANKALARM_STORED_NONE);
    CHECK(!moveFailed);
    CHECK(!exists(path));
    CHECK(contents(path + ".bad") == "not json");
    CHECK(!exists(path + ".unread"));

    // The rename fails: no save, it stays damaged, and nothing is saved to the file until a
    // restart, though the trouble is over: the file is not even looked at.
    clear(path);
    put(path, "not json");
    fault::renamesFail = true;
    stored = TANKALARM_STORED_DAMAGED;
    CHECK(!tankalarm_stored_may_save(path.c_str(), &stored, refilled != 0, &moveFailed));
    CHECK(stored == TANKALARM_STORED_DAMAGED);
    CHECK(moveFailed);
    fault::reset();
    CHECK(contents(path) == "not json");
    CHECK(!tankalarm_stored_may_save(path.c_str(), &stored, refilled != 0, &moveFailed));
    CHECK(stored == TANKALARM_STORED_DAMAGED);
    CHECK(fault::calls.empty());
    // A restart: the flag starts false, and the move is made.
    moveFailed = false;
    CHECK(tankalarm_stored_may_save(path.c_str(), &stored, refilled != 0, &moveFailed));
    CHECK(stored == TANKALARM_STORED_NONE);
    CHECK(contents(path + ".bad") == "not json");

    // Not moved for another reason (whether a .tmp is there cannot be told): the next try moves it.
    clear(path);
    put(path, "not json");
    fault::statPath = path + ".tmp";
    fault::statErrno = EIO;
    moveFailed = false;
    stored = TANKALARM_STORED_DAMAGED;
    CHECK(!tankalarm_stored_may_save(path.c_str(), &stored, refilled != 0, &moveFailed));
    CHECK(stored == TANKALARM_STORED_DAMAGED);
    CHECK(!moveFailed);
    fault::reset();
    CHECK(tankalarm_stored_may_save(path.c_str(), &stored, refilled != 0, &moveFailed));
    CHECK(stored == TANKALARM_STORED_NONE);
    CHECK(contents(path + ".bad") == "not json");
  }
}

static void testMaySaveUnreadPersonSet(const std::string &path) {
  // What a person set and was not read: nothing is saved, and nothing is touched.
  clear(path);
  put(path, "what a person set");
  put(path + ".tmp", "half a sa");
  bool moveFailed = false;
  TankAlarmStored stored = TANKALARM_STORED_UNREAD;
  CHECK(!tankalarm_stored_may_save(path.c_str(), &stored, false, &moveFailed));
  CHECK(stored == TANKALARM_STORED_UNREAD);
  CHECK(!moveFailed);
  CHECK(fault::stats == 0);
  CHECK(fault::renames == 0);
  CHECK(fault::removes == 0);
  CHECK(fault::opensToWrite == 0);
  CHECK(contents(path) == "what a person set");
  CHECK(contents(path + ".tmp") == "half a sa");
  CHECK(!exists(path + ".unread"));
  CHECK(!exists(path + ".bad"));
}

static void testMaySaveUnreadRefilled(const std::string &path) {
  // What the device fills again by itself: moved aside as .unread, and a new file may start.
  clear(path);
  put(path, "what the clients reported");
  bool moveFailed = false;
  TankAlarmStored stored = TANKALARM_STORED_UNREAD;
  CHECK(tankalarm_stored_may_save(path.c_str(), &stored, true, &moveFailed));
  CHECK(stored == TANKALARM_STORED_NONE);
  CHECK(!moveFailed);
  CHECK(!exists(path));
  CHECK(contents(path + ".unread") == "what the clients reported");
  CHECK(!exists(path + ".bad"));

  // Could not be moved: no save, until a restart.
  clear(path);
  put(path, "what the clients reported");
  fault::renamesFail = true;
  stored = TANKALARM_STORED_UNREAD;
  CHECK(!tankalarm_stored_may_save(path.c_str(), &stored, true, &moveFailed));
  CHECK(stored == TANKALARM_STORED_UNREAD);
  CHECK(moveFailed);
  fault::reset();
  CHECK(contents(path) == "what the clients reported");
  CHECK(!tankalarm_stored_may_save(path.c_str(), &stored, true, &moveFailed));
  CHECK(fault::calls.empty());

  // No file system: it cannot be told what is there, so no save; and no rename was made.
  clear(path);
  fault::statPath = path;
  fault::statErrno = ENODEV;
  moveFailed = false;
  stored = TANKALARM_STORED_UNREAD;
  CHECK(!tankalarm_stored_may_save(path.c_str(), &stored, true, &moveFailed));
  CHECK(stored == TANKALARM_STORED_UNREAD);
  CHECK(!moveFailed);
}

static void testMaySaveAfterMoveFailed(const std::string &path) {
  // Once a move of the file failed, nothing is saved to it until a restart, whatever a load
  // found since: a file hidden by the rename is "nothing saved" to the loads, and a save would
  // not be found by its name. Nothing is looked at, moved or removed.
  for (int refilled = 0; refilled < 2; ++refilled) {
    for (TankAlarmStored was : {TANKALARM_STORED_NONE, TANKALARM_STORED_READ, TANKALARM_STORED_UNREAD,
                                TANKALARM_STORED_DAMAGED}) {
      clear(path);
      put(path, "old bytes");
      bool moveFailed = true;
      TankAlarmStored stored = was;
      CHECK(!tankalarm_stored_may_save(path.c_str(), &stored, refilled != 0, &moveFailed));
      CHECK(stored == was);
      CHECK(moveFailed);
      CHECK(fault::calls.empty());
      CHECK(contents(path) == "old bytes");
      // No flag to keep: no save either.
      CHECK(!tankalarm_stored_may_save(path.c_str(), &stored, refilled != 0, nullptr));
      CHECK(stored == was);
      CHECK(fault::calls.empty());
    }
  }
}

// --- A loader and a saver that follow the rule, as the sketches use the helpers -----------------

struct Store {
  std::string path;
  bool refilled;
  TankAlarmStored stored = TANKALARM_STORED_NONE;
  bool moveFailed = false;  // false at a start
  std::string memory;  // what the device holds in RAM

  void loadOnce() {
    char *text = nullptr;
    size_t len = 0;
    stored = tankalarm_posix_read_saved(path.c_str(), 64, &text, &len);
    if (stored != TANKALARM_STORED_READ) {
      return;
    }
    const std::string got(text, len);
    free(text);
    if (got.empty() || got[0] != '{') {
      stored = TANKALARM_STORED_DAMAGED;  // read whole, and does not parse
      return;
    }
    memory = got;
  }

  bool save() {
    if (!tankalarm_stored_may_save(path.c_str(), &stored, refilled, &moveFailed)) {
      return false;
    }
    if (!tankalarm_posix_write_file_atomic(path.c_str(), memory.data(), memory.size())) {
      return false;
    }
    stored = TANKALARM_STORED_READ;
    return true;
  }
};

static void testStorePersonSet(const std::string &path) {
  // The bug this fixes: the file does not open at the start, and a save follows.
  clear(path);
  put(path, "{contacts and opt-outs}");
  Store store;
  store.path = path;
  store.refilled = false;
  fault::fopenPath = path;
  fault::fopenErrno = EIO;
  store.loadOnce();
  CHECK(store.stored == TANKALARM_STORED_UNREAD);
  CHECK(store.memory.empty());
  fault::fopenPath.clear();  // the trouble is over; the save itself would work
  store.memory = "{one opt-out}";
  CHECK(!store.save());
  CHECK(contents(path) == "{contacts and opt-outs}");
  CHECK(!exists(path + ".tmp"));
  CHECK(!exists(path + ".unread"));
  CHECK(fault::opensToWrite == 0);

  // Once a load has read it, a save replaces it.
  store.memory.clear();
  store.loadOnce();
  CHECK(store.stored == TANKALARM_STORED_READ);
  CHECK(store.memory == "{contacts and opt-outs}");
  store.memory = "{contacts and one more opt-out}";
  CHECK(store.save());
  CHECK(contents(path) == "{contacts and one more opt-out}");

  // Nothing was ever saved: the first save starts the file.
  clear(path);
  Store fresh;
  fresh.path = path;
  fresh.refilled = false;
  fresh.loadOnce();
  CHECK(fresh.stored == TANKALARM_STORED_NONE);
  fresh.memory = "{first}";
  CHECK(fresh.save());
  CHECK(contents(path) == "{first}");

  // Read whole and of no use: kept as .bad, and a new file starts.
  clear(path);
  put(path, "garbage");
  Store damaged;
  damaged.path = path;
  damaged.refilled = false;
  damaged.loadOnce();
  CHECK(damaged.stored == TANKALARM_STORED_DAMAGED);
  damaged.memory = "{new}";
  CHECK(damaged.save());
  CHECK(contents(path) == "{new}");
  CHECK(contents(path + ".bad") == "garbage");
}

static void testStoreRefilled(const std::string &path) {
  clear(path);
  put(path, "{last week's readings}");
  Store store;
  store.path = path;
  store.refilled = true;
  fault::mallocFails = true;
  for (int attempt = 0; attempt < TANKALARM_STORED_LOAD_ATTEMPTS; ++attempt) {
    store.loadOnce();
  }
  CHECK(store.stored == TANKALARM_STORED_UNREAD);
  fault::mallocFails = false;
  store.memory = "{today's readings}";
  CHECK(store.save());
  CHECK(contents(path) == "{today's readings}");
  CHECK(contents(path + ".unread") == "{last week's readings}");
  CHECK(store.stored == TANKALARM_STORED_READ);

  // The next save replaces the new file as usual, and leaves the copy alone.
  store.memory = "{tomorrow's readings}";
  CHECK(store.save());
  CHECK(contents(path) == "{tomorrow's readings}");
  CHECK(contents(path + ".unread") == "{last week's readings}");
}

static void testStoreMoveFailed(const std::string &path) {
  // The rename that moves the unread file aside moves it, and then fails, as one that fails in
  // its last step on LittleFS v1, where the file's own name is then hidden from every look. The
  // loads that follow find nothing saved, and still no save is made in this session: one made
  // in the hidden file's place would not be found by its name.
  clear(path);
  put(path, "{last week's readings}");
  Store store;
  store.path = path;
  store.refilled = true;
  fault::mallocFails = true;
  store.loadOnce();
  CHECK(store.stored == TANKALARM_STORED_UNREAD);
  fault::reset();
  fault::renameMovesThenFails = true;
  store.memory = "{today's readings}";
  CHECK(!store.save());
  CHECK(store.moveFailed);
  fault::reset();
  CHECK(contents(path + ".unread") == "{last week's readings}");
  store.loadOnce();
  CHECK(store.stored == TANKALARM_STORED_NONE);
  CHECK(!store.save());
  CHECK(!exists(path));
  CHECK(!exists(path + ".tmp"));
  CHECK(fault::opensToWrite == 0);
  CHECK(fault::renames == 0);

  // A restart: the flag starts false, and the first save starts the new file.
  Store started;
  started.path = path;
  started.refilled = true;
  started.loadOnce();
  CHECK(started.stored == TANKALARM_STORED_NONE);
  started.memory = "{today's readings}";
  CHECK(started.save());
  CHECK(contents(path) == "{today's readings}");
  CHECK(contents(path + ".unread") == "{last week's readings}");

  // What a person set, damaged, the same way.
  clear(path);
  put(path, "garbage");
  Store damaged;
  damaged.path = path;
  damaged.refilled = false;
  damaged.loadOnce();
  CHECK(damaged.stored == TANKALARM_STORED_DAMAGED);
  fault::renameMovesThenFails = true;
  damaged.memory = "{new}";
  CHECK(!damaged.save());
  fault::reset();
  damaged.loadOnce();
  CHECK(damaged.stored == TANKALARM_STORED_NONE);
  CHECK(!damaged.save());
  CHECK(!exists(path));
  CHECK(contents(path + ".bad") == "garbage");
}

// --- tankalarm_mount_or_format() ----------------------------------------------------------------

struct FakeDevice {};

struct FakeFileSystem {
  std::vector<int> mountAnswers;  // one for each try; the last one again after that
  int reformatAnswer = 0;
  int mounts = 0;
  int reformats = 0;
  FakeDevice *mounted = nullptr;

  int mount(FakeDevice *device) {
    const size_t at = (size_t)mounts < mountAnswers.size() ? (size_t)mounts : mountAnswers.size() - 1;
    ++mounts;
    if (mountAnswers[at] == 0) {
      mounted = device;
    }
    return mountAnswers[at];
  }
  int reformat(FakeDevice *device) {
    ++reformats;
    if (reformatAnswer == 0) {
      mounted = device;
    }
    return reformatAnswer;
  }
};

static TankAlarmMount mountWith(FakeFileSystem &fs, int *err) {
  static FakeDevice device;
  gDelays.clear();
  *err = 777;
  return tankalarm_mount_or_format(fs, &device, err);
}

static void testMount() {
  const int NO_FS = TANKALARM_FS_ERR_NO_FILESYSTEM;
  CHECK(NO_FS == -EILSEQ);
  int err = 0;

  // The file system that is there, at the first try.
  {
    FakeFileSystem fs;
    fs.mountAnswers = {0};
    CHECK(mountWith(fs, &err) == TANKALARM_MOUNT_MOUNTED);
    CHECK(err == 0);
    CHECK(fs.mounts == 1);
    CHECK(fs.reformats == 0);
    CHECK(gDelays.empty());
  }
  // A mount that fails once and then works: never a format.
  for (int first : {-EIO, -ENOMEM, -4001, NO_FS}) {
    FakeFileSystem fs;
    fs.mountAnswers = {first, 0};
    CHECK(mountWith(fs, &err) == TANKALARM_MOUNT_MOUNTED);
    CHECK(err == 0);
    CHECK(fs.mounts == 2);
    CHECK(fs.reformats == 0);
    CHECK(gDelays.size() == 1 && gDelays[0] == TANKALARM_FS_MOUNT_RETRY_MS);
  }
  // Works at the last try.
  {
    FakeFileSystem fs;
    fs.mountAnswers = {NO_FS, NO_FS, 0};
    CHECK(mountWith(fs, &err) == TANKALARM_MOUNT_MOUNTED);
    CHECK(fs.mounts == TANKALARM_FS_MOUNT_ATTEMPTS);
    CHECK(fs.reformats == 0);
  }
  // Every try says that no file system is there: a new board, formatted once.
  {
    FakeFileSystem fs;
    fs.mountAnswers = {NO_FS};
    CHECK(mountWith(fs, &err) == TANKALARM_MOUNT_FORMATTED);
    CHECK(err == 0);
    CHECK(fs.mounts == TANKALARM_FS_MOUNT_ATTEMPTS);
    CHECK(fs.reformats == 1);
    CHECK(gDelays.size() == TANKALARM_FS_MOUNT_ATTEMPTS - 1);
  }
  // ... and the format fails.
  {
    FakeFileSystem fs;
    fs.mountAnswers = {NO_FS};
    fs.reformatAnswer = -EIO;
    CHECK(mountWith(fs, &err) == TANKALARM_MOUNT_FORMAT_FAILED);
    CHECK(err == -EIO);
    CHECK(fs.reformats == 1);
    CHECK(fs.mounted == nullptr);
  }
  // Any other answer, at every try: the device is left as it is.
  for (int answer : {-EIO, -ENOMEM, -EINVAL, -ENODEV, -4001, -4002, 1, -52}) {
    FakeFileSystem fs;
    fs.mountAnswers = {answer};
    CHECK(mountWith(fs, &err) == TANKALARM_MOUNT_FAILED);
    CHECK(err == answer);
    CHECK(fs.mounts == TANKALARM_FS_MOUNT_ATTEMPTS);
    CHECK(fs.reformats == 0);
    CHECK(fs.mounted == nullptr);
  }
  // One other answer among the tries is enough to leave the device as it is, and that
  // answer is the one reported: "no file system" is not why it was left.
  const std::vector<std::vector<int>> mixed = {
      {-EIO, NO_FS, NO_FS}, {NO_FS, -EIO, NO_FS}, {NO_FS, NO_FS, -EIO}, {-4001, NO_FS, NO_FS}};
  for (const std::vector<int> &answers : mixed) {
    FakeFileSystem fs;
    fs.mountAnswers = answers;
    CHECK(mountWith(fs, &err) == TANKALARM_MOUNT_FAILED);
    int other = 0;
    for (int answer : answers) {
      if (answer != NO_FS) other = answer;
    }
    CHECK(err == other);
    CHECK(fs.mounts == TANKALARM_FS_MOUNT_ATTEMPTS);
    CHECK(fs.reformats == 0);
    CHECK(fs.mounted == nullptr);
  }
  // Two different other answers: the later one is reported.
  {
    FakeFileSystem fs;
    fs.mountAnswers = {-EIO, -ENOMEM, NO_FS};
    CHECK(mountWith(fs, &err) == TANKALARM_MOUNT_FAILED);
    CHECK(err == -ENOMEM);
    CHECK(fs.reformats == 0);
  }
}

static void testNames() {
  CHECK(strcmp(tankalarm_stored_name(TANKALARM_STORED_NONE), "none") == 0);
  CHECK(strcmp(tankalarm_stored_name(TANKALARM_STORED_READ), "read") == 0);
  CHECK(strcmp(tankalarm_stored_name(TANKALARM_STORED_UNREAD), "unread") == 0);
  CHECK(strcmp(tankalarm_stored_name(TANKALARM_STORED_DAMAGED), "damaged") == 0);
  CHECK(strcmp(tankalarm_stored_name((TankAlarmStored)9), "unread") == 0);
}

int main(int argc, char **argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: %s <folder>\n", argv[0]);
    return 2;
  }
  const std::string folder = argv[1];
  mkdir(folder.c_str(), 0777);
  const std::string path = folder + "/stored.json";

  testReadNothingSaved(path);
  testReadWhole(path);
  testReadSizeLimit(path);
  testReadEmptyFile(path);
  testReadMeasuredShort(path);
  testReadFromLoneTmp(path);
  testReadDoesNotOpen(path);
  testReadFails(path);
  testReadLooksFirst(path);
  testReadAfterFailedCall(path);

  testSetAsideFile(path);
  testSetAsideFileWithTmp(path);
  testSetAsideLoneTmp(path);
  testSetAsideNothingThere(path);
  testSetAsideCannotTell(path);
  testSetAsideRenameFails(path);
  testSetAsideAfterFailedCall(path);
  testSetAsideReplacesOlder(path);
  testSetAsideBadNames(path);

  testMaySaveNoneAndRead(path);
  testMaySaveDamaged(path);
  testMaySaveUnreadPersonSet(path);
  testMaySaveUnreadRefilled(path);
  testMaySaveAfterMoveFailed(path);

  testStorePersonSet(path);
  testStoreRefilled(path);
  testStoreMoveFailed(path);

  testMount();
  testNames();

  // In no test above was a file opened to read, or the folder changed, as the first look after
  // a call that had failed: a look came in between every time.
  CHECK(fault::opensOnALie == 0);
  CHECK(fault::changesOnALie == 0);

  clear(path);
  if (failures != 0) {
    fprintf(stderr, "stored_file_test: %d of %d checks FAILED\n", failures, checks);
    return 1;
  }
  printf("stored_file_test: %d checks passed\n", checks);
  return 0;
}
