# Host tests for TankAlarm-112025-Server-BluesOpta/TankAlarm_FlashSave.h: the one-step save,
# the wait of a periodic save and the wait after a failed one. And a check of the server
# sketch's text: the fields its two save functions write against the fields its two key
# hashes read.
#
#   make -C tests/host/flash_save test      # the checks
#   make -C tests/host/flash_save report    # erases per save and per day, as a table
#
# The one-step save runs against LittleFS version 1 itself (littlefs1/, unchanged from
# Mbed OS 6.17.0) on a flash chip in RAM. A second, small test (flash_save_posix_test.cpp)
# runs it through the header's own I/O macros, as the Opta build has them, on files of this
# PC. A third (flash_save_fields_test.cpp) reads the sketch and fails for a saved field that
# is neither read by its file's key hash nor named there as a reading. Builds each test twice,
# with ASan/UBSan at -O1 and plain at -O2, and runs all six; the sanitizer build makes a
# shorter long run. The header needs no ArduinoJson; ARDUINOJSON_DIR is accepted (CI passes
# it to every suite) but unused.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
SERVER_DIR := $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta
LFS_DIR    := $(SUITE_DIR)/littlefs1
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CC       ?= gcc
CXX      ?= g++
CXXFLAGS := -std=gnu++17 -Wall -Wextra -Werror
CPPFLAGS := -I$(SERVER_DIR) -I$(LFS_DIR)
# LittleFS as the library builds it, without its messages (the tests break the chip on
# purpose, and it says so each time). Its assertions stay on.
LFS_CFLAGS := -std=c99 -DLFS_NO_DEBUG -DLFS_NO_WARN -DLFS_NO_ERROR -I$(LFS_DIR)
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
OPTIMIZE := -O2
# The long run of power cuts: shorter under the sanitizers, which are several times slower
SAN_DEFS := -DFLASH_SAVE_TEST_LONG_RUN=1300 -DFLASH_SAVE_TEST_READ_STRIDE=5

SRC      := $(SUITE_DIR)/flash_save_test.cpp
LFS_SRC  := $(LFS_DIR)/lfs.c $(LFS_DIR)/lfs_util.c
DEPS     := $(SRC) $(SUITE_DIR)/lfs1_chip.h $(SERVER_DIR)/TankAlarm_FlashSave.h $(LFS_SRC) $(LFS_DIR)/lfs.h $(LFS_DIR)/lfs_util.h

POSIX_SRC  := $(SUITE_DIR)/flash_save_posix_test.cpp
POSIX_DEPS := $(POSIX_SRC) $(SERVER_DIR)/TankAlarm_FlashSave.h

# The sketch is read when the test runs, not when it is built: its path is compiled in.
FIELDS_SRC  := $(SUITE_DIR)/flash_save_fields_test.cpp
SKETCH      := $(SERVER_DIR)/TankAlarm-112025-Server-BluesOpta.ino
FIELDS_DEFS := -DSERVER_SKETCH='"$(SKETCH)"'
# The reading goes through the sketch's text by index. Its sanitizer build has the standard
# library's own checks on as well: a read outside of a text or of a list stops the test there,
# also where ASan sees none (inside the storage of a short text, or of one with room left).
FIELDS_SAN_DEFS := -D_GLIBCXX_DEBUG

TEST_SAN := $(BUILD_DIR)/flash_save_test_san
TEST_O2  := $(BUILD_DIR)/flash_save_test_o2
POSIX_SAN := $(BUILD_DIR)/flash_save_posix_test_san
POSIX_O2  := $(BUILD_DIR)/flash_save_posix_test_o2
FIELDS_SAN := $(BUILD_DIR)/flash_save_fields_test_san
FIELDS_O2  := $(BUILD_DIR)/flash_save_fields_test_o2

.PHONY: test report all clean

all: $(FIELDS_SAN) $(FIELDS_O2) $(POSIX_SAN) $(POSIX_O2) $(TEST_SAN) $(TEST_O2)

test: $(FIELDS_SAN) $(FIELDS_O2) $(POSIX_SAN) $(POSIX_O2) $(TEST_SAN) $(TEST_O2)
	$(FIELDS_SAN)
	$(FIELDS_O2)
	$(POSIX_SAN)
	$(POSIX_O2)
	$(TEST_SAN)
	$(TEST_O2)

report: $(TEST_O2)
	$(TEST_O2) report

$(FIELDS_SAN): $(FIELDS_SRC)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(FIELDS_SAN_DEFS) $(FIELDS_DEFS) $(FIELDS_SRC) -o $@

$(FIELDS_O2): $(FIELDS_SRC)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(FIELDS_DEFS) $(FIELDS_SRC) -o $@

$(POSIX_SAN): $(POSIX_DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) -I$(SERVER_DIR) $(POSIX_SRC) -o $@

$(POSIX_O2): $(POSIX_DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) -I$(SERVER_DIR) $(POSIX_SRC) -o $@

$(TEST_SAN): $(DEPS)
	@mkdir -p $(BUILD_DIR)/san
	$(CC) $(LFS_CFLAGS) $(SANITIZE) -c $(LFS_DIR)/lfs.c -o $(BUILD_DIR)/san/lfs.o
	$(CC) $(LFS_CFLAGS) $(SANITIZE) -c $(LFS_DIR)/lfs_util.c -o $(BUILD_DIR)/san/lfs_util.o
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(SAN_DEFS) $(CPPFLAGS) $(SRC) $(BUILD_DIR)/san/lfs.o $(BUILD_DIR)/san/lfs_util.o -o $@

$(TEST_O2): $(DEPS)
	@mkdir -p $(BUILD_DIR)/o2
	$(CC) $(LFS_CFLAGS) $(OPTIMIZE) -c $(LFS_DIR)/lfs.c -o $(BUILD_DIR)/o2/lfs.o
	$(CC) $(LFS_CFLAGS) $(OPTIMIZE) -c $(LFS_DIR)/lfs_util.c -o $(BUILD_DIR)/o2/lfs_util.o
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) $(BUILD_DIR)/o2/lfs.o $(BUILD_DIR)/o2/lfs_util.o -o $@

clean:
	rm -rf $(BUILD_DIR)
