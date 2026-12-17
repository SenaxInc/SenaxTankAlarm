// Host test for the three I/O macros of TankAlarm_FlashSave.h as the Opta build has them
//
// flash_save_test.cpp supplies its own macros to put LittleFS behind the header. This file
// leaves them as the header defines them (open() with O_WRONLY | O_TRUNC, write(), close())
// and runs the one-step save on real files of this PC, so that the flags are pinned too:
//  - a file that is there is written whole, also when the new contents are shorter;
//  - a file that is not there is not made, and the answer is NOT_THERE;
//  - any other failure of the open is FAILED, and nothing is touched.
//  - every handle is given back, after a save that failed too.
// What LittleFS makes of the same calls (old contents until the close) is the other file's
// business.

#include "TankAlarm_FlashSave.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

using flashsave::FAILED;
using flashsave::NOT_THERE;
using flashsave::SAVED;

static long gChecks = 0;
static long gFailures = 0;

#define CHECK(cond)                                                          \
  do {                                                                       \
    ++gChecks;                                                               \
    if (!(cond)) {                                                           \
      ++gFailures;                                                           \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
    }                                                                        \
  } while (0)

static bool putFile(const std::string &path, const std::string &contents) {
  FILE *f = fopen(path.c_str(), "wb");
  if (f == nullptr) return false;
  const bool wrote = fwrite(contents.data(), 1, contents.size(), f) == contents.size();
  return (fclose(f) == 0) && wrote;
}

// False when the file cannot be opened
static bool getFile(const std::string &path, std::string &contents) {
  contents.clear();
  FILE *f = fopen(path.c_str(), "rb");
  if (f == nullptr) return false;
  char buf[256];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) contents.append(buf, n);
  const bool ok = ferror(f) == 0;
  fclose(f);
  return ok;
}

static bool isThere(const std::string &path) {
  struct stat st;
  return stat(path.c_str(), &st) == 0;
}

static flashsave::Result save(const std::string &path, const std::string &contents) {
  return flashsave::rewriteInPlace(path.c_str(), contents.data(), contents.size());
}

// The number the next handle gets (the lowest one that is free): it goes up when a handle
// was not given back
static int nextHandle(const std::string &dir) {
  const int fd = open(dir.c_str(), O_RDONLY);
  if (fd >= 0) close(fd);
  return fd;
}

int main() {
  const char *base = getenv("TMPDIR");
  std::string dir = std::string(base != nullptr && base[0] != '\0' ? base : "/tmp") + "/flash_save_posix_XXXXXX";
  if (mkdtemp(&dir[0]) == nullptr) {
    perror("mkdtemp");
    return 1;
  }
  const std::string file = dir + "/registry.json";
  const std::string missing = dir + "/not_there.json";
  std::string got;
  const int handleBefore = nextHandle(dir);
  CHECK(handleBefore >= 0);

  // A file that is there: the new contents, whole
  const std::string first = "{\"v\":1,\"sensors\":[1,2,3,4,5,6,7,8,9,10,11,12]}";
  const std::string longer = first + first + first;
  const std::string shorter = "{\"v\":2}";
  CHECK(putFile(file, first));
  CHECK(save(file, longer) == SAVED);
  CHECK(getFile(file, got) && got == longer);
  // Shorter ones leave nothing of the old ones behind them
  CHECK(save(file, shorter) == SAVED);
  CHECK(getFile(file, got) && got == shorter);
  // The same length
  std::string same = shorter;
  same[5] = '3';
  CHECK(save(file, same) == SAVED);
  CHECK(getFile(file, got) && got == same);
  // Nothing at all: the file is there and empty
  CHECK(flashsave::rewriteInPlace(file.c_str(), nullptr, 0) == SAVED);
  CHECK(getFile(file, got) && got.empty());
  CHECK(save(file, first) == SAVED);
  CHECK(getFile(file, got) && got == first);
  // A zero byte is a byte like the others
  const std::string withZero("ab\0cd", 5);
  CHECK(save(file, withZero) == SAVED);
  CHECK(getFile(file, got) && got == withZero);

  // A file that is not there is not made
  CHECK(!isThere(missing));
  CHECK(save(missing, first) == NOT_THERE);
  CHECK(!isThere(missing));
  CHECK(flashsave::rewriteInPlace(missing.c_str(), nullptr, 0) == NOT_THERE);
  CHECK(!isThere(missing));
  // Nor is one in a folder that is not there
  CHECK(save(dir + "/no_folder/registry.json", first) == NOT_THERE);
  CHECK(!isThere(dir + "/no_folder"));

  // Any other failure of the open is a failure, not "not there": the caller must not go on
  // to save by .tmp and rename then. A folder cannot be opened for writing, and a file is
  // no folder to look into.
  CHECK(save(dir, first) == FAILED);
  CHECK(isThere(dir));
  CHECK(putFile(file, first));
  CHECK(save(file + "/below.json", shorter) == FAILED);
  CHECK(getFile(file, got) && got == first);

  // What the save refuses outright leaves the file alone
  CHECK(flashsave::rewriteInPlace(nullptr, first.data(), first.size()) == FAILED);
  CHECK(flashsave::rewriteInPlace("", first.data(), first.size()) == FAILED);
  CHECK(flashsave::rewriteInPlace(file.c_str(), nullptr, 5) == FAILED);
  CHECK(getFile(file, got) && got == first);

  // Every handle was given back: after the saves that worked, and after those that did not
  CHECK(nextHandle(dir) == handleBefore);

  remove(file.c_str());
  remove(dir.c_str());
  CHECK(!isThere(dir));

  printf("%-24s %s\n", "the Opta's I/O macros", gFailures == 0 ? "ok" : "FAILED");
  printf("%ld checks, %ld failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
