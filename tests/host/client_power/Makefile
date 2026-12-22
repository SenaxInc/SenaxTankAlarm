# Host tests for what a client's Notecard says of its power, and for the emails to the admin that
# this brings; and for what a daily report says of the client's cellular signal and of its Notecard's
# time without contact with Notehub: the rules in
# TankAlarm-112025-Server-BluesOpta/TankAlarm_ClientPower.h, the functions of the server sketch that
# go by them (named below), and what three of its pages show. See README.md.
#
#   make -C tests/host/client_power test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
#
# The rules are in a header, which the test includes as it is. The functions stay in the sketch:
# ../tools/lift_from_sketch.py (python3) lifts what is named below into the build folder, and the
# test includes it from there. sketch_pins.py checks what the test cannot see: that the server reads
# the notes, that loop() sends the emails, and that the list of who gets them is kept where the
# contacts are saved. Builds the test twice and runs both builds: with AddressSanitizer and
# UndefinedBehaviorSanitizer at -O1, and plain at -O2. Then runs the pages' test under node (18 or
# later), which reads the pages out of the sketch itself.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
SERVER    := $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta
SKETCH    := $(SERVER)/TankAlarm-112025-Server-BluesOpta.ino
RULES_H   := $(SERVER)/TankAlarm_ClientPower.h
COMMON    := $(REPO_ROOT)/TankAlarm-112025-Common/src
UTILS_H   := $(COMMON)/TankAlarm_Utils.h
COMMON_H  := $(COMMON)/TankAlarm_Common.h
PANEL_H   := $(COMMON)/TankAlarm_PanelDay.h
BUILD_DIR ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
NODE     ?= node
# (-Wno-format-truncation: GCC takes a UID in the table of clients for as long as the whole table, and
# warns that it may not fit. testLongestTexts() checks that the longest one does.)
CXXFLAGS := -std=gnu++14 -Wall -Wextra -Wno-format-truncation
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place. The rules are included the same way, from the
# folder that RULES_H stands in.
CPPFLAGS  = -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -I$(patsubst %/,%,$(dir $(abspath $(RULES_H)))) -I$(COMMON) \
            -isystem $(ARDUINOJSON_DIR)
# Only the plain build uses -Werror, as in config_time: the sanitizers' instrumentation makes GCC
# warn falsely in ArduinoJson (maybe-uninitialized), which that build leaves out.
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
            -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

# What is lifted, by name: from the server sketch, and from a header of the Common library
# (TankAlarm_Utils.h itself needs Arduino). When one of these is renamed, split or moved, the
# lifting stops the build and names it: these lists then follow the sketch.
LIFT_DEFINES    := MAX_CLIENT_METADATA
LIFT_VARIABLES  := gClientPower gClientPowerCount
LIFT_FUNCTIONS  := fnv1a32 clientPowerOf forgetClientPower noteWrittenAt handlePowerNote sendOwedPowerEmails \
                   noteClientSignal logClientLinkGap
UTILS_FUNCTIONS := tankalarm_signalIsWeak

LIFT         := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFTED       := $(BUILD_DIR)/client_power_lifted.inc
UTILS_LIFTED := $(BUILD_DIR)/client_power_utils.inc
PINS         := $(BUILD_DIR)/sketch_pins.ok
SRC          := $(SUITE_DIR)/client_power_test.cpp
DEPS         := $(SRC) $(LIFTED) $(UTILS_LIFTED) $(RULES_H) $(PANEL_H) $(SUITE_DIR)/stub/Arduino.h
PAGES_TEST   := $(SUITE_DIR)/power_pages_test.js

TEST_SAN := $(BUILD_DIR)/client_power_test_san
TEST_O2  := $(BUILD_DIR)/client_power_test_o2

.PHONY: test all pages clean

all: $(PINS) $(TEST_SAN) $(TEST_O2)

test: $(PINS) $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)
	$(NODE) $(PAGES_TEST) $(SKETCH)

pages:
	$(NODE) $(PAGES_TEST) $(SKETCH)

# The stamp is written only when every check holds: a sketch that no longer reads the notes, no
# longer sends the emails, or loses the list of who gets them, stops the build until that is mended.
$(PINS): $(SKETCH) $(COMMON_H) $(SUITE_DIR)/sketch_pins.py $(LIFT)
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(SUITE_DIR)/sketch_pins.py $(SKETCH) $(COMMON_H) $@

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(LIFTED): $(SKETCH) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SKETCH) $@.part $(addprefix --define ,$(LIFT_DEFINES)) \
	  $(addprefix --variable ,$(LIFT_VARIABLES)) $(addprefix --function ,$(LIFT_FUNCTIONS))
	mv $@.part $@

$(UTILS_LIFTED): $(UTILS_H) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(UTILS_H) $@.part $(addprefix --function ,$(UTILS_FUNCTIONS))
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
