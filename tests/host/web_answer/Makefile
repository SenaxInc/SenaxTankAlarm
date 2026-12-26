# Host tests for how the server and the viewer send an answer to a browser:
# TankAlarm-112025-Common/src/TankAlarm_WebAnswer.h, and the functions of the two sketches that send
# their pages, the stylesheet and the pieces of a CSV file with it. A browser that goes silent in the
# middle of an answer must not hold loop() until the watchdog restarts the device. And a connection on
# which a browser asks for nothing gets no answer: lift_request.py copies the start of each sketch's
# handleWebRequests() for that.
#
#   make -C tests/host/web_answer test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
#
# The sketches' functions stay in the sketches: ../tools/lift_from_sketch.py (python3) lifts them
# into the build folder, and the test includes them from there. Builds the test twice and runs both
# builds: with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and plain at -O2. SERVER= and
# VIEWER= take other sketches (another branch's, for a trial).
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
COMMON_DIR := $(REPO_ROOT)/TankAlarm-112025-Common/src
SERVER     ?= $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino
VIEWER     ?= $(REPO_ROOT)/TankAlarm-112025-Viewer-BluesOpta/TankAlarm-112025-Viewer-BluesOpta.ino
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place.
CPPFLAGS  = -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -I$(COMMON_DIR) -isystem $(ARDUINOJSON_DIR)
# Only the plain build uses -Werror, as in config_time: the sanitizers' instrumentation makes GCC
# warn falsely in ArduinoJson (maybe-uninitialized), which that build leaves out.
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
            -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

# What is lifted, by name. When one of these is renamed, split or moved into a header, the lifting
# stops the build and names it: these lists then follow the sketches.
SERVER_DEFINES   := PAGE_OVERLAY_MAX_BYTES
SERVER_FUNCTIONS := serveCss serveFile sendChunk endChunkedResponse
VIEWER_FUNCTIONS := sendHtmlPage

LIFT          := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFT_REQUEST  := $(SUITE_DIR)/lift_request.py
SERVER_LIFTED := $(BUILD_DIR)/web_answer_server.inc
VIEWER_LIFTED := $(BUILD_DIR)/web_answer_viewer.inc
SERVER_TAKES  := $(BUILD_DIR)/web_answer_server_takes.inc
VIEWER_TAKES  := $(BUILD_DIR)/web_answer_viewer_takes.inc
SRC  := $(SUITE_DIR)/web_answer_test.cpp
DEPS := $(SRC) $(SERVER_LIFTED) $(VIEWER_LIFTED) $(SERVER_TAKES) $(VIEWER_TAKES) $(SUITE_DIR)/stub/Arduino.h \
        $(COMMON_DIR)/TankAlarm_WebAnswer.h

TEST_SAN := $(BUILD_DIR)/web_answer_test_san
TEST_O2  := $(BUILD_DIR)/web_answer_test_o2

.PHONY: test all clean

all: $(TEST_SAN) $(TEST_O2)

test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(SERVER_LIFTED): $(SERVER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --define ,$(SERVER_DEFINES)) \
	  $(addprefix --function ,$(SERVER_FUNCTIONS))
	mv $@.part $@

$(VIEWER_LIFTED): $(VIEWER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(VIEWER) $@.part $(addprefix --function ,$(VIEWER_FUNCTIONS))
	mv $@.part $@

$(SERVER_TAKES): $(SERVER) $(LIFT_REQUEST) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT_REQUEST) $(SERVER) $@.part serverTakes
	mv $@.part $@

$(VIEWER_TAKES): $(VIEWER) $(LIFT_REQUEST) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT_REQUEST) $(VIEWER) $@.part viewerTakes
	mv $@.part $@

$(TEST_SAN): $(DEPS)
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS)
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
