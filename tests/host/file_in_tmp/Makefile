# Host tests for a file left only in its .tmp: tankalarm_posix_fopen_saved(),
# tankalarm_posix_read_whole(), tankalarm_posix_put_tmp_in_place(), and what
# tankalarm_posix_write_file_atomic() and tankalarm_posix_cleanup_tmp_files() do with such a file,
# with tankalarm_posix_file_size(), in TankAlarm-112025-Common/src/TankAlarm_Platform.h; and for
# two functions of the server sketch that go by them: the reader of the FTP backup,
# readFileToBuffer(), and the clear of that backup's marker, clearFtpBackupMarker().
#
#   make -C tests/host/file_in_tmp test
#
# Builds the test twice, with ASan/UBSan at -O1 and plain at -O2, and runs both. The header
# needs no ArduinoJson; ARDUINOJSON_DIR is accepted (CI passes it to every suite) but unused.
# stub/Arduino.h stands in for the little of Arduino.h that the header and those two use.
# They stay in the sketch: ../tools/lift_from_sketch.py (python3) lifts them by name into the
# build folder, and the test includes them from there.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
COMMON_DIR := $(REPO_ROOT)/TankAlarm-112025-Common/src
SERVER     := $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++17 -Wall -Wextra -Werror
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place.
CPPFLAGS  = -I$(SUITE_DIR)/stub -I$(COMMON_DIR) -I$(BUILD_DIR)
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
OPTIMIZE := -O2

# What is lifted out of the server sketch, by name. When it is renamed, split or moved into a
# header, the lifting stops the build and names it: this list then follows the sketch.
SERVER_DEFINES   := FTP_BACKUP_MARKER_PATH
SERVER_FUNCTIONS := readFileToBuffer clearFtpBackupMarker

LIFT   := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFTED := $(BUILD_DIR)/file_in_tmp_lifted.inc
SRC    := $(SUITE_DIR)/file_in_tmp_test.cpp
DEPS   := $(SRC) $(LIFTED) $(SUITE_DIR)/stub/Arduino.h $(COMMON_DIR)/TankAlarm_Platform.h

TEST_SAN := $(BUILD_DIR)/file_in_tmp_test_san
TEST_O2  := $(BUILD_DIR)/file_in_tmp_test_o2

.PHONY: test all clean

all: $(TEST_SAN) $(TEST_O2)

# Each run writes its files into a folder of its own under the build folder.
test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN) $(BUILD_DIR)/files_san
	$(TEST_O2) $(BUILD_DIR)/files_o2

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(LIFTED): $(SERVER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --define ,$(SERVER_DEFINES)) \
	    $(addprefix --function ,$(SERVER_FUNCTIONS))
	mv $@.part $@

$(TEST_SAN): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
