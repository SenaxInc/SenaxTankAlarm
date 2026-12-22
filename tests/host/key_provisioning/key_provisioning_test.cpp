// Host tests for the sketch that prepares a client for updates over the air:
//   TankAlarm-112025-KeyProvisioning/TankAlarm-112025-KeyProvisioning.ino
//
// The whole sketch runs: what it prints is read as the person at the board reads it, and is held
// against what then really is in the flash. The question of every case is the same: does its last
// line say "System provisioned" when, and only when, the partition and both keys are in place?
//
// The internal flash of the board is memory at the same address here, 0x08000000. The stand-in for
// the flash driver keeps the chip's rule: a word of 32 bytes is written once; a second write
// without an erase between spoils it.

#include <Arduino.h>

#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

#include "FATFileSystem.h"
#include "FlashIAP.h"
#include "MBRBlockDevice.h"
#include "QSPIFBlockDevice.h"

static std::string gDisk;      // the folder that stands for partition 2
static long gDiskRoom = -1;    // bytes that may still be written to it; -1: no limit

// The sketch opens its two files by their path on the board.
static FILE *boardFopen(const char *path, const char *mode);
static size_t boardFwrite(const void *data, size_t size, size_t count, FILE *file);
// Its addresses are 32 bits wide, as the board's pointers are; they are below 4 GB here too.
#define fopen boardFopen
#define fwrite boardFwrite
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#include SKETCH
#pragma GCC diagnostic pop
#undef fopen
#undef fwrite

static int gChecks = 0;
static int gFailures = 0;

#define CHECK(condition)                                                              \
  do {                                                                                \
    ++gChecks;                                                                        \
    if (!(condition)) {                                                               \
      ++gFailures;                                                                    \
      printf("FAILED %s:%d (%s): %s\n", __FILE__, __LINE__, gCase, #condition);       \
    }                                                                                 \
  } while (0)
static const char *gCase = "";

SerialPort Serial;

void delay(unsigned long) {}

// ---------------------------------------------------------------- the internal flash

static const uint32_t kFlashStart = 0x08000000;
static const size_t kFlashSize = 128 * 1024;  // the bootloader's sector
static const size_t kWord = 32;

struct Flash {
  bool ready = false;          // init() was called and deinit() was not
  int initAnswer = 0;
  int programAnswer = 0;       // what program() answers
  bool programWrites = true;   // false: it answers, and writes nothing
  int flipByte = -1;           // the byte of a write that comes out wrong
  size_t programs = 0;
  size_t wordsWritten = 0;
  size_t wordsSpoilt = 0;
};
static Flash gFlash;

static uint8_t *flashAt(uint32_t address) {
  return reinterpret_cast<uint8_t *>(static_cast<uintptr_t>(address));
}

static bool flashMemory() {
  void *want = flashAt(kFlashStart);
  void *got = mmap(want, kFlashSize, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
  return got == want;
}

int mbed::FlashIAP::init() {
  if (gFlash.initAnswer != 0) return gFlash.initAnswer;
  gFlash.ready = true;
  return 0;
}

int mbed::FlashIAP::deinit() {
  gFlash.ready = false;
  return 0;
}

// As FlashIAP.cpp and the STM32H7's driver do it: whole words, the last one filled up with 0xFF.
int mbed::FlashIAP::program(const void *buffer, uint32_t addr, uint32_t size) {
  ++gFlash.programs;
  CHECK(gFlash.ready);
  if (addr % kWord != 0) return -1;
  if (gFlash.programAnswer != 0) return gFlash.programAnswer;
  if (!gFlash.programWrites) return 0;
  const uint8_t *from = static_cast<const uint8_t *>(buffer);
  for (uint32_t done = 0; done < size; done += kWord) {
    uint8_t word[kWord];
    memset(word, 0xFF, sizeof(word));
    memcpy(word, from + done, size - done < kWord ? size - done : kWord);
    if (gFlash.flipByte >= 0 && static_cast<uint32_t>(gFlash.flipByte) / kWord == done / kWord) {
      word[gFlash.flipByte % kWord] ^= 0x01;
    }
    uint8_t *place = flashAt(addr + done);
    bool erased = true;
    for (size_t i = 0; i < kWord; ++i) erased = erased && place[i] == 0xFF;
    if (!erased) ++gFlash.wordsSpoilt;
    for (size_t i = 0; i < kWord; ++i) place[i] &= word[i];
    ++gFlash.wordsWritten;
  }
  return 0;
}

// ---------------------------------------------------------------- the QSPI flash

struct Disk {
  bool hasPartition = false;   // partition 2 holds a FAT file system
  int initAnswer = 0;
  int eraseAnswer = 0;
  int partitionAnswer = 0;     // for partition 3
  int reformatAnswer = 0;
  int refuseFile = 0;          // 1: scratch.bin cannot be opened for writing, 2: update.bin
  int partitionsMade = 0;
  int formats = 0;
};
static Disk gQspi;

int QSPIFBlockDevice::init() { return gQspi.initAnswer; }

int QSPIFBlockDevice::erase(uint64_t, uint64_t) {
  if (gQspi.eraseAnswer == 0) gQspi.hasPartition = false;
  return gQspi.eraseAnswer;
}

int mbed::MBRBlockDevice::partition(QSPIFBlockDevice *, int part, uint8_t, uint64_t, uint64_t) {
  if (part == 3 && gQspi.partitionAnswer != 0) return gQspi.partitionAnswer;
  ++gQspi.partitionsMade;
  return 0;
}

int mbed::FATFileSystem::mount(MBRBlockDevice *device) {
  return device->part() == 2 && gQspi.hasPartition ? 0 : -1;
}

int mbed::FATFileSystem::unmount() { return 0; }

static std::string onDisk(const char *name) { return gDisk + "/" + name; }

static void emptyDisk() {
  remove(onDisk("update.bin").c_str());
  remove(onDisk("scratch.bin").c_str());
}

int mbed::FATFileSystem::reformat(MBRBlockDevice *device) {
  if (device->part() != 2 || gQspi.reformatAnswer != 0) return -1;
  ++gQspi.formats;
  gQspi.hasPartition = true;
  emptyDisk();
  return 0;
}

static FILE *boardFopen(const char *path, const char *mode) {
  static const char kMount[] = "/fs_ota/";
  CHECK(strncmp(path, kMount, strlen(kMount)) == 0);
  const char *name = path + strlen(kMount);
  if (mode[0] == 'w') {
    if (gQspi.refuseFile == 1 && strcmp(name, "scratch.bin") == 0) return nullptr;
    if (gQspi.refuseFile == 2 && strcmp(name, "update.bin") == 0) return nullptr;
  }
  return fopen(onDisk(name).c_str(), mode);
}

static size_t boardFwrite(const void *data, size_t size, size_t count, FILE *file) {
  if (gDiskRoom >= 0) {
    if (gDiskRoom < static_cast<long>(size * count)) return 0;
    gDiskRoom -= static_cast<long>(size * count);
  }
  return fwrite(data, size, count, file);
}

static long fileSize(const char *name) {
  struct stat info;
  return stat(onDisk(name).c_str(), &info) == 0 ? static_cast<long>(info.st_size) : -1;
}

// ---------------------------------------------------------------- the board

static const size_t kUpdateSize = 15 * 128 * 1024;
static const size_t kScratchSize = 128 * 1024;

static uint8_t *encryptionPlace() { return flashAt(0x08000400); }
static uint8_t *signingPlace() { return flashAt(0x08000300); }

// The bootloader as the core's STM32H747_manageBootloader puts it there: the key area erased.
static void freshBoard() {
  memset(flashAt(kFlashStart), 0xFF, kFlashSize);
  memcpy(flashAt(kFlashStart + 0x2F0), "MCUboot Arduino", 16);
  flashAt(kFlashStart + 0x1F000)[0] = 0xA0;
  flashAt(kFlashStart + 0x1F000)[1] = 25;
  gFlash = Flash();
  gQspi = Disk();
  gDiskRoom = -1;
  emptyDisk();
}

// A board that the sketch up to v2.3.1 has prepared: 256 bytes written from where each key begins,
// so that behind the key stands what came after it in that program's memory.
static void boardPreparedBefore() {
  freshBoard();
  memset(encryptionPlace(), 0x5A, 256);
  memcpy(encryptionPlace(), enc_priv_key, sizeof(enc_priv_key));
  memset(signingPlace(), 0xA5, 256);
  memcpy(signingPlace(), ecdsa_pub_key, sizeof(ecdsa_pub_key));
}

static bool keysInPlace() {
  return memcmp(encryptionPlace(), enc_priv_key, sizeof(enc_priv_key)) == 0 &&
         memcmp(signingPlace(), ecdsa_pub_key, sizeof(ecdsa_pub_key)) == 0;
}

static bool erased(const uint8_t *place, size_t size) {
  for (size_t i = 0; i < size; ++i) {
    if (place[i] != 0xFF) return false;
  }
  return true;
}

static bool filesReady() {
  return fileSize("update.bin") == static_cast<long>(kUpdateSize) &&
         fileSize("scratch.bin") == static_cast<long>(kScratchSize);
}

static bool says(const char *text) { return Serial.text.find(text) != std::string::npos; }

// One start of the sketch, with what the person types. Checks what holds for every run.
static void start(const char *typed) {
  Serial.text.clear();
  Serial.typed = typed;
  writeKeys = false;
  size_t spoiltBefore = gFlash.wordsSpoilt;
  setup();

  bool ready = keysInPlace() && gQspi.hasPartition && filesReady();
  bool asked = typed[strlen(typed) - 1] == 'y' || typed[strlen(typed) - 1] == 'Y';
  CHECK(says("System provisioned. It's now safe") == (asked && ready));
  CHECK(says("RESULT: System provisioned") == (asked && ready));
  CHECK(says("NOT provisioned: see the summary above.") == (asked && !ready));
  CHECK(says("DO NOT DEPLOY") == (asked && !ready));
  CHECK(says("Aborted.") == !asked);
  CHECK(gFlash.wordsSpoilt == spoiltBefore);
  CHECK(!gFlash.ready);
  // Nothing beside the two keys' places is touched.
  CHECK(erased(flashAt(kFlashStart), 0x2F0));
  CHECK(erased(flashAt(kFlashStart + 0x500), 0x1F000 - 0x500));
}

// ---------------------------------------------------------------- the cases

static void testFreshBoard() {
  gCase = "a fresh board";
  freshBoard();
  start("y");
  CHECK(keysInPlace());
  CHECK(filesReady());
  CHECK(gQspi.partitionsMade == 4);
  CHECK(gFlash.programs == 2);
  // 138 bytes are five words, 91 bytes are three; behind them the flash stays erased.
  CHECK(gFlash.wordsWritten == 8);
  CHECK(erased(encryptionPlace() + 138, 256 - 138));
  CHECK(erased(signingPlace() + 91, 256 - 91));
  CHECK(says("Encryption key: written, and read back right."));
  CHECK(says("Signing key: written, and read back right."));
  CHECK(says("MCUboot keys in place:          yes"));

  gCase = "the same board once more";
  start("Y");
  CHECK(gFlash.programs == 2);
  CHECK(gQspi.formats == 1);
  CHECK(says("Encryption key: already there."));
  CHECK(says("Signing key: already there."));
}

static void testPreparedBefore() {
  gCase = "a board prepared by the sketch up to v2.3.1";
  boardPreparedBefore();
  start("y");
  CHECK(gFlash.programs == 0);
  CHECK(says("Encryption key: already there."));
  CHECK(encryptionPlace()[138] == 0x5A);

  gCase = "such a board whose second key was never written";
  boardPreparedBefore();
  memset(signingPlace(), 0xFF, 256);
  start("y");
  CHECK(gFlash.programs == 1);
  CHECK(keysInPlace());
}

static void testNo() {
  gCase = "the person says no";
  freshBoard();
  start("n");
  CHECK(gFlash.programs == 0);
  CHECK(gQspi.formats == 0);
  CHECK(!keysInPlace());

  gCase = "other keys are waited out";
  freshBoard();
  start("\r\n y");
  CHECK(keysInPlace());
}

static void testOtherKey() {
  for (int which = 0; which < 2; ++which) {
    gCase = which == 0 ? "another encryption key" : "another signing key";
    // Its first byte, one in the middle, and the last byte of the last word that ours needs.
    const size_t lengths[] = {sizeof(enc_priv_key), sizeof(ecdsa_pub_key)};
    size_t last = (lengths[which] + kWord - 1) / kWord * kWord - 1;
    for (size_t at : {static_cast<size_t>(0), lengths[which] / 2, last}) {
      freshBoard();
      uint8_t *place = which == 0 ? encryptionPlace() : signingPlace();
      place[at] = 0x30;
      start("y");
      CHECK(!keysInPlace());
      CHECK(says("NOT written. Another key is in its place."));
      CHECK(says("MCUboot keys in place:          NO"));
      CHECK(place[at] == 0x30);
      CHECK(filesReady());
    }
  }

  gCase = "something behind the last word of the key";
  freshBoard();
  encryptionPlace()[160] = 0x00;
  start("y");
  CHECK(keysInPlace());
}

static void testFlashFaults() {
  gCase = "the flash driver does not start";
  freshBoard();
  gFlash.initAnswer = -1;
  start("y");
  CHECK(gFlash.programs == 0);
  CHECK(says("the internal flash cannot be written"));
  CHECK(says("MCUboot keys in place:          NO"));

  gCase = "the flash refuses a write";
  freshBoard();
  gFlash.programAnswer = -1;
  start("y");
  CHECK(says("Encryption key: NOT written. The flash answered error -1"));
  // With one key missing the other is not tried.
  CHECK(gFlash.programs == 1);

  gCase = "the flash says yes and writes nothing";
  freshBoard();
  gFlash.programWrites = false;
  start("y");
  CHECK(says("Encryption key: NOT in place. It was written, but reads back differently."));

  for (int byte : {0, 60, 90}) {
    gCase = "one byte comes out wrong";
    freshBoard();
    gFlash.flipByte = byte;
    start("y");
    CHECK(!keysInPlace());
    CHECK(says("NOT in place. It was written, but reads back differently."));
  }

  gCase = "after such a run, once more";
  gFlash.flipByte = -1;
  start("y");
  CHECK(says("NOT written. Another key is in its place."));
}

static void testPartitionFaults() {
  for (int fault = 0; fault < 8; ++fault) {
    static const char *const kNames[] = {
        "the QSPI does not start", "the QSPI is not erased", "a partition is not made",
        "partition 2 is not formatted", "scratch.bin cannot be opened",
        "update.bin cannot be opened", "scratch.bin is cut short", "update.bin is cut short"};
    gCase = kNames[fault];
    freshBoard();
    if (fault == 0) gQspi.initAnswer = -1;
    if (fault == 1) gQspi.eraseAnswer = -1;
    if (fault == 2) gQspi.partitionAnswer = -1;
    if (fault == 3) gQspi.reformatAnswer = -1;
    if (fault == 4) gQspi.refuseFile = 1;
    if (fault == 5) gQspi.refuseFile = 2;
    if (fault == 6) gDiskRoom = 1000;
    if (fault == 7) gDiskRoom = static_cast<long>(kScratchSize) + 100000;
    start("y");
    // A board without keys still starts this sketch as it is, so that it can be run again.
    CHECK(gFlash.programs == 0);
    CHECK(erased(encryptionPlace(), 256) && erased(signingPlace(), 256));
    CHECK(says("QSPI OTA partition (p2) ready:  NO"));
    CHECK(says("MCUboot keys in place:          not tried"));
    CHECK(says("so the keys were left alone"));

    // The fault gone, a second run does it all.
    gQspi.initAnswer = gQspi.eraseAnswer = gQspi.partitionAnswer = gQspi.reformatAnswer = 0;
    gQspi.refuseFile = 0;
    gDiskRoom = -1;
    start("y");
    CHECK(keysInPlace() && filesReady());
  }

  gCase = "an update.bin of the wrong size is made anew, the keys stay";
  freshBoard();
  start("y");
  CHECK(truncate(onDisk("update.bin").c_str(), 77) == 0);
  size_t programs = gFlash.programs;
  start("y");
  CHECK(filesReady());
  CHECK(gQspi.formats == 2);
  CHECK(gFlash.programs == programs);
}

int main(int argc, char **argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: %s <folder for the partition's files>\n", argv[0]);
    return 2;
  }
  gDisk = argv[1];
  mkdir(gDisk.c_str(), 0777);
  if (!flashMemory()) {
    fprintf(stderr, "no memory at 0x%08x on this computer\n", static_cast<unsigned>(kFlashStart));
    return 2;
  }

  testFreshBoard();
  testPreparedBefore();
  testNo();
  testOtherKey();
  testFlashFaults();
  testPartitionFaults();

  emptyDisk();
  printf("%d checks, %d failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
