# Host tests for a client without monitors: the server takes the note it checks in with, keeps
# when it last heard it (by that note and by its own alarms), and lists it with that time; the
# dashboard, the client console and the site page show it as such. takeRegistrationNote(), the
# starts of handleTelemetry() and handleAlarm(), noteClientHeard(),
# noteClientFirmwareAndReconcile(), addClientMetadataFields(), configuredMonitorCount() and
# addConfigOnlyClientFields() in the server sketch, and the three pages' scripts. See README.md.
#
#   make -C tests/host/monitorless_client test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
#
# The code under test stays in the sketch: ../tools/lift_from_sketch.py (python3) lifts what is
# named below into the build folder, and lift_starts.py the starts of handleTelemetry() and
# handleAlarm() (through the blocks that take a client's check-in and keep its own alarm); the
# test includes both from there. Builds the C++ test twice and runs both builds: with
# AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and plain at -O2. Then runs the pages'
# test under node (18 or later), which reads the pages out of the sketch itself. SERVER= takes
# another sketch (another branch's, for a trial).
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
SERVER    ?= $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino
COMMON_DIR := $(REPO_ROOT)/TankAlarm-112025-Common/src
UTILS_H   ?= $(COMMON_DIR)/TankAlarm_Utils.h
BUILD_DIR ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
NODE     ?= node
CXXFLAGS := -std=gnu++14 -Wall -Wextra
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place.
CPPFLAGS  = -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -I$(COMMON_DIR) -isystem $(ARDUINOJSON_DIR)
# Only the plain build uses -Werror, as in config_time: the sanitizers' instrumentation makes GCC
# warn falsely in ArduinoJson (maybe-uninitialized), which that build leaves out.
SANITIZE := -O1 -g -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all \
            -fno-omit-frame-pointer -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

# What is lifted out of the sketch, by name. When one of these is renamed, split or moved into a
# header, the lifting stops the build and names it: these lists then follow the sketch.
SERVER_DEFINES   := MAX_CLIENT_METADATA MAX_CLIENT_CONFIG_SNAPSHOTS TEMPERATURE_UNAVAILABLE
SERVER_VARIABLES := gClientMetadata gClientMetadataCount gClientConfigs gClientConfigCount \
                    gClientMetadataDirty
SERVER_FUNCTIONS := serialPrintUntrusted isValidClientUid findClientConfigSnapshot \
                    findClientMetadata findOrCreateClientMetadata noteClientHeard \
                    noteClientFirmwareAndReconcile takeRegistrationNote addEpochSeconds \
                    addClientMetadataFields configuredMonitorCount addConfigOnlyClientFields
# ... and out of the Common library's TankAlarm_Utils.h, which itself needs Arduino.
UTILS_FUNCTIONS  := tankalarm_signalIsWeak

LIFT          := $(SUITE_DIR)/../tools/lift_from_sketch.py
SERVER_LIFTED := $(BUILD_DIR)/monitorless_lifted.inc
UTILS_LIFTED  := $(BUILD_DIR)/monitorless_utils.inc
LIFT_STARTS   := $(SUITE_DIR)/lift_starts.py
STARTS        := $(BUILD_DIR)/monitorless_starts.inc
SRC           := $(SUITE_DIR)/monitorless_client_test.cpp
DEPS          := $(SRC) $(SERVER_LIFTED) $(UTILS_LIFTED) $(STARTS) $(SUITE_DIR)/stub/Arduino.h \
                 $(COMMON_DIR)/TankAlarm_ChargerWatch.h $(COMMON_DIR)/TankAlarm_Solar.h
PAGES_TEST    := $(SUITE_DIR)/monitorless_pages_test.js

TEST_SAN := $(BUILD_DIR)/monitorless_client_test_san
TEST_O2  := $(BUILD_DIR)/monitorless_client_test_o2

.PHONY: test all pages clean

all: $(TEST_SAN) $(TEST_O2)

test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)
	$(NODE) $(PAGES_TEST) $(SERVER)

pages:
	$(NODE) $(PAGES_TEST) $(SERVER)

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(SERVER_LIFTED): $(SERVER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --define ,$(SERVER_DEFINES)) \
	  $(addprefix --variable ,$(SERVER_VARIABLES)) $(addprefix --function ,$(SERVER_FUNCTIONS))
	mv $@.part $@

$(UTILS_LIFTED): $(UTILS_H) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(UTILS_H) $@.part $(addprefix --function ,$(UTILS_FUNCTIONS))
	mv $@.part $@

$(STARTS): $(SERVER) $(LIFT_STARTS) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT_STARTS) $(SERVER) $@.part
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
