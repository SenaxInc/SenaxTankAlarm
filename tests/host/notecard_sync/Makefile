# Host tests for the client's Notecard intervals on solar power, which follow its power state:
# notecardInboundMinutes(), notecardOutboundMinutes() and followPowerStateWithNotecard() in
# TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino, with the hub settings
# and the service window, which set the intervals too and keep what the Notecard was given
# (configureNotecardHubMode(), openServiceWindow(), checkServiceWindowExpiry()). See README.md.
#
#   make -C tests/host/notecard_sync test
#
# The code under test stays in the sketch: ../tools/lift_from_sketch.py (python3) lifts what is
# named below into the build folder, and the test includes it from there. loop_pins.py checks that
# loop() calls followPowerStateWithNotecard(now) right after updatePowerState(), which the test
# cannot see. Builds the test twice and runs both builds: with AddressSanitizer and
# UndefinedBehaviorSanitizer at -O1, and plain at -O2. The suite needs no ArduinoJson; ARDUINOJSON_DIR is accepted (CI passes it to every suite)
# but unused.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
SKETCH    := $(REPO_ROOT)/TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino
CONFIG_H  := $(REPO_ROOT)/TankAlarm-112025-Common/src/TankAlarm_Config.h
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

# What is lifted, by name: from the client sketch, and the solar intervals from the Common
# library's TankAlarm_Config.h. When one of these is renamed, split or moved, the lifting stops the
# build and names it: these lists then follow the sketch.
LIFT_DEFINES   := AWAITING_CONFIG_SOLAR_INBOUND_MINUTES POWER_ECO_OUTBOUND_MULTIPLIER \
                  POWER_LOW_OUTBOUND_MULTIPLIER POWER_ECO_INBOUND_MULTIPLIER POWER_LOW_INBOUND_MULTIPLIER \
                  NOTECARD_INTERVAL_HOLD_MS SERVICE_WINDOW_DURATION_MS DEFAULT_PRODUCT_UID
LIFT_VARIABLES := gServiceWindowUntil gServiceWindowActive gNotecardInboundMinutes gNotecardOutboundMinutes \
                  gNotecardIntervalsWaiting gNotecardWaitingInbound gNotecardWaitingOutbound \
                  gNotecardWaitingSinceMillis
LIFT_FUNCTIONS := awaitingConfiguration notecardInboundMinutes notecardOutboundMinutes \
                  followPowerStateWithNotecard configureNotecardHubMode openServiceWindow \
                  checkServiceWindowExpiry
CONFIG_DEFINES := SOLAR_INBOUND_INTERVAL_MINUTES SOLAR_OUTBOUND_INTERVAL_MINUTES

LIFT          := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFTED        := $(BUILD_DIR)/notecard_sync_lifted.inc
CONFIG_LIFTED := $(BUILD_DIR)/notecard_sync_config.inc
PINS          := $(BUILD_DIR)/loop_pins.ok
SRC           := $(SUITE_DIR)/notecard_sync_test.cpp
DEPS          := $(SRC) $(LIFTED) $(CONFIG_LIFTED) $(SUITE_DIR)/stub/Arduino.h

TEST_SAN := $(BUILD_DIR)/notecard_sync_test_san
TEST_O2  := $(BUILD_DIR)/notecard_sync_test_o2

.PHONY: test all clean

all: $(PINS) $(TEST_SAN) $(TEST_O2)

test: $(PINS) $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)

# The stamp is written only when every check holds: a sketch whose loop() no longer makes the call
# stops the build until it does again.
$(PINS): $(SKETCH) $(SUITE_DIR)/loop_pins.py $(LIFT)
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(SUITE_DIR)/loop_pins.py $(SKETCH) $@

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(LIFTED): $(SKETCH) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SKETCH) $@.part $(addprefix --define ,$(LIFT_DEFINES)) \
	  $(addprefix --variable ,$(LIFT_VARIABLES)) $(addprefix --function ,$(LIFT_FUNCTIONS))
	mv $@.part $@

$(CONFIG_LIFTED): $(CONFIG_H) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(CONFIG_H) $@.part $(addprefix --define ,$(CONFIG_DEFINES))
	mv $@.part $@

$(TEST_SAN): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
