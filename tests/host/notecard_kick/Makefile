# Host tests for the client's watchdog start, startWatchdog() in
# TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino, which has the Notecard
# library kick the watchdog before and right after each of its requests once the watchdog runs,
# with safeSleep() and dfuKickWatchdog(). See README.md.
#
#   make -C tests/host/notecard_kick test
#
# The code under test stays in the sketch: ../tools/lift_from_sketch.py (python3) lifts what is
# named below into the build folder, and the test includes it from there. Builds the test twice
# and runs both builds: with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and plain at
# -O2. The suite needs no ArduinoJson; ARDUINOJSON_DIR is accepted (CI passes it to every suite)
# but unused.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
SKETCH    := $(REPO_ROOT)/TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino
COMMON_H  := $(REPO_ROOT)/TankAlarm-112025-Common/src/TankAlarm_Common.h
BUILD_DIR ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra -Werror
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place.
CPPFLAGS  = -I$(SUITE_DIR)/stub -I$(BUILD_DIR)
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
OPTIMIZE := -O2

# What is lifted, by name: from the client sketch, and the watchdog's timeout from the Common
# library's TankAlarm_Common.h. When one of these is renamed, split or moved, the lifting stops
# the build and names it: these lists then follow the sketch.
LIFT_DEFINES   := POWER_NORMAL_SLEEP_MS POWER_ECO_SLEEP_MS POWER_LOW_SLEEP_MS POWER_CRITICAL_SLEEP_MS
LIFT_VARIABLES := notecard
LIFT_FUNCTIONS := dfuKickWatchdog startWatchdog safeSleep
COMMON_DEFINES := WATCHDOG_TIMEOUT_SECONDS

LIFT          := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFTED        := $(BUILD_DIR)/notecard_kick_lifted.inc
COMMON_LIFTED := $(BUILD_DIR)/notecard_kick_common.inc
SRC           := $(SUITE_DIR)/notecard_kick_test.cpp
DEPS          := $(SRC) $(LIFTED) $(COMMON_LIFTED) $(SUITE_DIR)/stub/Arduino.h

TEST_SAN := $(BUILD_DIR)/notecard_kick_test_san
TEST_O2  := $(BUILD_DIR)/notecard_kick_test_o2

.PHONY: test all clean

all: $(TEST_SAN) $(TEST_O2)

test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(LIFTED): $(SKETCH) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SKETCH) $@.part $(addprefix --define ,$(LIFT_DEFINES)) \
	  $(addprefix --variable ,$(LIFT_VARIABLES)) $(addprefix --function ,$(LIFT_FUNCTIONS))
	mv $@.part $@

$(COMMON_LIFTED): $(COMMON_H) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(COMMON_H) $@.part $(addprefix --define ,$(COMMON_DEFINES))
	mv $@.part $@

$(TEST_SAN): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
