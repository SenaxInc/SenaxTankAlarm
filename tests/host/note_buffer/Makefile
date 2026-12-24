# Host tests for the client's note buffer: bufferNoteForRetry(), flushBufferedNotes() with
# flushBufferedNotesAfterWait() (loop()'s flush once a wait is over or the retry is due, with the
# retry's helpers), and pruneNoteBufferIfNeeded() in
# TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino, with the request that a
# note goes out in (fillNoteRequest(), noteTextBroken()) and what a start does for the buffer
# (recoverOrphanedTmpFiles()). See README.md.
#
#   make -C tests/host/note_buffer test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # v7.4.3
#
# The code under test stays in the sketch: ../tools/lift_from_sketch.py (python3) lifts what is
# named below into the build folder, and the test includes it from there. Builds the test twice
# and runs both builds: with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and plain at
# -O2 with -Werror (the sanitizers' instrumentation can make GCC warn of uninitialized members
# inside ArduinoJson that are not).
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
COMMON_DIR := $(REPO_ROOT)/TankAlarm-112025-Common/src
SKETCH     := $(REPO_ROOT)/TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place.
CPPFLAGS  = -isystem $(ARDUINOJSON_DIR) -I$(SUITE_DIR)/stub -I$(COMMON_DIR) -I$(BUILD_DIR)
# (-g1: the lines for the sanitizers' reports. With -g GCC takes three times as long for main().)
SANITIZE := -O1 -g1 -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
            -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

# What is lifted out of the sketch, by name. When one of these is renamed, split or moved into a
# header, the lifting stops the build and names it: these lists then follow the sketch.
LIFT_DEFINES   := NOTE_BUFFER_MAX_BYTES NOTE_BUFFER_MIN_HEADROOM NOTE_BUFFER_KEEP_MARK \
                  NOTE_BUFFER_KEPT_BYTES NOTE_BUFFER_KEPT_NOTES NOTE_FLUSH_RETRY_MS \
                  NOTE_FLUSH_RETRY_MAX_MS NOTE_REPLAY_LINE_MAX FIRMWARE_MARKER_FILE \
                  NOTE_FLUSH_RETRY_START_MS
LIFT_VARIABLES := gNoteFlushFailedMillis gNoteFlushHoldMs gNoteFlushRetryFromMillis \
                  gNoteFlushRetryMs gNoteFlushRetryMovedByNote gNoteFlushRetrySoonPaused \
                  gNoteBufferEndsWhole
LIFT_FUNCTIONS := recoverOrphanedTmpFiles bufferNoteForRetry readNoteBufferLine flushBufferedNotes \
                  flushBufferedNotesAfterWait pruneNoteBufferIfNeeded \
                  scheduleNoteFlushRetry noteFlushRetrySoon noteFlushNotMade \
                  fillNoteRequest noteTextBroken

LIFT   := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFTED := $(BUILD_DIR)/note_buffer_lifted.inc
SRC    := $(SUITE_DIR)/note_buffer_test.cpp
DEPS   := $(SRC) $(LIFTED) $(SUITE_DIR)/stub/Arduino.h $(SUITE_DIR)/../panel_client/failing_alloc.h \
          $(COMMON_DIR)/TankAlarm_Platform.h

TEST_SAN := $(BUILD_DIR)/note_buffer_test_san
TEST_O2  := $(BUILD_DIR)/note_buffer_test_o2

.PHONY: test all clean check-arduinojson

all: $(TEST_SAN) $(TEST_O2)

# Each run writes its files into a folder of its own under the build folder.
test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN) $(BUILD_DIR)/files_san
	$(TEST_O2) $(BUILD_DIR)/files_o2

check-arduinojson:
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(LIFTED): $(SKETCH) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SKETCH) $@.part $(addprefix --define ,$(LIFT_DEFINES)) \
	  $(addprefix --variable ,$(LIFT_VARIABLES)) $(addprefix --function ,$(LIFT_FUNCTIONS))
	mv $@.part $@

$(TEST_SAN): $(DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
