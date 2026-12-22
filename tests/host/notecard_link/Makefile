# Host tests for the client's look at whether its Notecard gets through to Notehub, and for the
# cellular signal that goes into its daily report only when it is weak: the rules in
# TankAlarm-112025-Client-BluesOpta/TankAlarm_NotecardLink.h, and checkNotecardLink(),
# readWeakSignal() and askNotecard() in the client sketch. See README.md.
#
#   make -C tests/host/notecard_link test
#
# The rules are in a header, which the test includes as it is. The functions stay in the sketch:
# ../tools/lift_from_sketch.py (python3) lifts what is named below into the build folder, and the
# test includes it from there. loop_pins.py checks that loop() makes the look, which the test
# cannot see. Builds the test twice and runs both builds: with AddressSanitizer and
# UndefinedBehaviorSanitizer at -O1, and plain at -O2. The suite needs no ArduinoJson;
# ARDUINOJSON_DIR is accepted (CI passes it to every suite) but unused.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
CLIENT    := $(REPO_ROOT)/TankAlarm-112025-Client-BluesOpta
SKETCH    := $(CLIENT)/TankAlarm-112025-Client-BluesOpta.ino
RULES_H   := $(CLIENT)/TankAlarm_NotecardLink.h
COMMON    := $(REPO_ROOT)/TankAlarm-112025-Common/src
CONFIG_H  := $(COMMON)/TankAlarm_Config.h
UTILS_H   := $(COMMON)/TankAlarm_Utils.h
BUILD_DIR ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra -Werror
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place. The rules are included the same way, from the
# folder that RULES_H stands in.
CPPFLAGS  = -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -I$(patsubst %/,%,$(dir $(abspath $(RULES_H))))
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
OPTIMIZE := -O2

# What is lifted, by name: from the client sketch, and from two headers of the Common library
# (TankAlarm_Utils.h itself needs Arduino). When one of these is renamed, split or moved, the
# lifting stops the build and names it: these lists then follow the sketch.
LIFT_DEFINES   := NOTECARD_LINK_CHECK_MS AWAITING_CONFIG_SOLAR_INBOUND_MINUTES \
                  POWER_ECO_INBOUND_MULTIPLIER POWER_LOW_INBOUND_MULTIPLIER
LIFT_VARIABLES := gNotecardLinkMillis gNotecardInboundMinutes
LIFT_FUNCTIONS := awaitingConfiguration notecardInboundMinutes askNotecard checkNotecardLink \
                  readWeakSignal
CONFIG_DEFINES := SOLAR_INBOUND_INTERVAL_MINUTES
UTILS_FUNCTIONS := tankalarm_signalIsWeak

LIFT          := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFTED        := $(BUILD_DIR)/notecard_link_lifted.inc
CONFIG_LIFTED := $(BUILD_DIR)/notecard_link_config.inc
UTILS_LIFTED  := $(BUILD_DIR)/notecard_link_utils.inc
PINS          := $(BUILD_DIR)/loop_pins.ok
SRC           := $(SUITE_DIR)/notecard_link_test.cpp
DEPS          := $(SRC) $(LIFTED) $(CONFIG_LIFTED) $(UTILS_LIFTED) $(RULES_H) $(SUITE_DIR)/stub/Arduino.h

TEST_SAN := $(BUILD_DIR)/notecard_link_test_san
TEST_O2  := $(BUILD_DIR)/notecard_link_test_o2

.PHONY: test all clean

all: $(PINS) $(TEST_SAN) $(TEST_O2)

test: $(PINS) $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)

# The stamp is written only when every check holds: a sketch whose loop() no longer makes the look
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

$(UTILS_LIFTED): $(UTILS_H) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(UTILS_H) $@.part $(addprefix --function ,$(UTILS_FUNCTIONS))
	mv $@.part $@

$(TEST_SAN): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
