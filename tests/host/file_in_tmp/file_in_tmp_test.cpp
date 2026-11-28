// Host tests for a file left only in its .tmp, in TankAlarm-112025-Common/src/TankAlarm_Platform.h:
// tankalarm_posix_fopen_saved(), tankalarm_posix_put_tmp_in_place(), and what
// tankalarm_posix_write_file_atomic() and the boot's recovery (tankalarm_posix_recover_tmp(),
// through tankalarm_posix_cleanup_tmp_files()) do with such a file.
//
// The writer writes <file>.tmp and renames it over <file>. When that rename fails while <file> is
// not there, the .tmp is the file's only copy, and the boot's .tmp recovery may fail to rename it
// too. Before these helpers the loaders then found no file, and the client or server started with
// its defaults and wrote them over that .tmp: the saved config was lost. Now such a .tmp is read as
// the file, and a write puts it in the file's place first, or writes nothing.
//
// stat(), fopen() and rename() go through the wrappers below, which can make them fail for one
// path, or every rename fail. The files themselves are real, in a folder of the test's own.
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
#include <string>

#include "Arduino.h"

namespace fault {

std::string statPath;   // stat() of this path fails with statErrno
int statErrno = 0;
std::string fopenPath;  // fopen() of this path fails with fopenErrno
int fopenErrno = 0;
bool renamesFail = false;       // every rename fails with EIO, and leaves the files as they were
bool renameMovesThenFails = false;  // every rename moves the file, and then reports EIO
int renames = 0;                // renames tried
int opensToWrite = 0;           // fopen()s that write
std::string opened;             // the last path fopen() opened

void reset() {
  statPath.clear();
  statErrno = 0;
  fopenPath.clear();
  fopenErrno = 0;
  renamesFail = false;
  renameMovesThenFails = false;
  renames = 0;
  opensToWrite = 0;
  opened.clear();
}

}  // namespace fault

static int test_stat(const char *path, struct stat *st) {
  if (!fault::statPath.empty() && fault::statPath == path) {
    errno = fault::statErrno;
    return -1;
  }
  return stat(path, st);
}

static FILE *test_fopen(const char *path, const char *mode) {
  if (!fault::fopenPath.empty() && fault::fopenPath == path) {
    errno = fault::fopenErrno;
    return nullptr;
  }
  if (strchr(mode, 'w') != nullptr || strchr(mode, 'a') != nullptr) {
    ++fault::opensToWrite;
  }
  FILE *fp = fopen(path, mode);
  if (fp != nullptr) {
    fault::opened = path;
  }
  return fp;
}

static int test_rename(const char *from, const char *to) {
  ++fault::renames;
  if (fault::renamesFail) {
    errno = EIO;
    return -1;
  }
  const int renamed = rename(from, to);
  if (renamed == 0 && fault::renameMovesThenFails) {
    errno = EIO;
    return -1;
  }
  return renamed;
}

// Only calls are replaced: "struct stat" stays as it is. The system headers are in already.
#define stat(path, st) test_stat(path, st)
#define fopen test_fopen
#define rename test_rename
#define TANKALARM_POSIX_FILE_IO_AVAILABLE
#include "TankAlarm_Platform.h"
#undef stat
#undef fopen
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
  fclose(fp);
  return text;
}

static bool write(const std::string &path, const std::string &text) {
  Serial.printed.clear();
  return tankalarm_posix_write_file_atomic(path.c_str(), text.data(), text.size());
}

static bool printedHas(const char *text) { return Serial.printed.find(text) != std::string::npos; }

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

  // The file is not there and its .tmp does not open: that error, not ENOENT, so that a caller
  // does not take it for a file that was never saved.
  remove(path.c_str());
  fault::fopenPath = tmp;
  fault::fopenErrno = EIO;
  CHECK(readSaved(path, &err) == "(none)");
  CHECK(err == EIO);
  fault::reset();

  // A path too long for a .tmp (the writer refuses those) has none.
  const std::string longPath = std::string(251, 'a');
  CHECK(readSaved(longPath, &err) == "(none)");
  CHECK(err == ENOENT);
  clear(path);
}

static void testPutTmpInPlace(const std::string &path, const std::string &tmp) {
  // Nothing to put in place: neither is there, the file alone, or the file with a .tmp beside it.
  fault::reset();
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

  // The .tmp alone goes into the file's place.
  remove(path.c_str());
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "stale" && !exists(tmp));
  CHECK(fault::renames == 1);
  CHECK(printedHas("Put its .tmp in its place"));

  // Its rename fails: false, and both stay as they were.
  clear(path);
  put(tmp, "only copy");
  fault::renamesFail = true;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(tmp) == "only copy" && !exists(path));
  CHECK(printedHas("could not be renamed"));
  fault::reset();

  // A rename that put the data in the file's place and failed after it: the place may be written.
  clear(path);
  put(tmp, "only copy");
  fault::renameMovesThenFails = true;
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(contents(path) == "only copy" && !exists(tmp));
  fault::reset();

  // It cannot be told whether the file is there, and a .tmp is: false, and nothing is renamed.
  clear(path);
  put(tmp, "only copy");
  fault::statPath = path;
  fault::statErrno = EIO;
  Serial.printed.clear();
  CHECK(!tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  CHECK(fault::renames == 0 && contents(tmp) == "only copy");
  CHECK(printedHas("Cannot tell"));
  // ... and with no .tmp there is nothing to lose: true.
  remove(tmp.c_str());
  CHECK(tankalarm_posix_put_tmp_in_place(path.c_str(), tmp.c_str()));
  fault::reset();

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

  // A file that is there but fails to open is not taken for one that is not: the .tmp beside it
  // (an older or half-written save) goes, and is not renamed over it.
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
  fault::reset();
  clear(path);
}

// The note buffer's own .tmp, which is not its path + ".tmp", through the same recovery.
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

int main(int argc, char **argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: %s <folder>\n", argv[0]);
    return 2;
  }
  const std::string folder = argv[1];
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
  testRecoverNamedTmp(folder);
  testStartsInARow(path, tmp);

  clear(path);
  if (failures != 0) {
    fprintf(stderr, "file_in_tmp: %d of %d checks failed\n", failures, checks);
    return 1;
  }
  printf("file_in_tmp: all %d checks passed\n", checks);
  return 0;
}
