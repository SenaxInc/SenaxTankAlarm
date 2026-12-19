# Host tests for the units of the server's History page: what each sensor's readings measure, in
# the page's data (addHistorySensorDisplay(), which sendHistoryJson() calls for each sensor of
# /api/history) and on the page (HISTORICAL_DATA_HTML's cards, level chart, CSV export and the
# chart of an archived client). See README.md.
#
#   make -C tests/host/history_units test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
#
# The code under test stays in the sketch: ../tools/lift_from_sketch.py (python3) lifts what is
# named below into the build folder, and the test includes it from there. Builds the C++ test
# twice and runs both builds: with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and
# plain at -O2. Then runs the page's test under node (18 or later), which reads the page out of
# the sketch itself. SERVER= takes another sketch (another branch's, for a trial).
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
SERVER    ?= $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino
COMMON_H  ?= $(REPO_ROOT)/TankAlarm-112025-Common/src/TankAlarm_Common.h
BUILD_DIR ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
NODE     ?= node
CXXFLAGS := -std=gnu++14 -Wall -Wextra
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place.
CPPFLAGS  = -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -isystem $(ARDUINOJSON_DIR)
# Only the plain build uses -Werror, as in config_time: the sanitizers' instrumentation makes GCC
# warn falsely in ArduinoJson (maybe-uninitialized), which that build leaves out.
SANITIZE := -O1 -g -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all \
            -fno-omit-frame-pointer -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

# What is lifted out of the sketch, by name. When one of these is renamed, split or moved into a
# header, the lifting stops the build and names it: these lists then follow the sketch.
SERVER_DEFINES   := MAX_CLIENT_CONFIG_SNAPSHOTS SENSOR_HASH_TABLE_SIZE SENSOR_HASH_EMPTY
SERVER_VARIABLES := gSensorRecords gSensorRecordCount gSensorHashTable gClientConfigs \
                    gClientConfigCount
SERVER_FUNCTIONS := hashSensorKey initSensorHashTable insertSensorIntoHash findSensorByHash \
                    findClientConfigSnapshot getConfiguredSensorDisplay addHistorySensorDisplay
# The size of the server's table of sensors is in the shared header.
COMMON_DEFINES   := MAX_SENSOR_RECORDS

LIFT          := $(SUITE_DIR)/../tools/lift_from_sketch.py
SERVER_LIFTED := $(BUILD_DIR)/history_units_lifted.inc
COMMON_LIFTED := $(BUILD_DIR)/history_units_common.inc
SRC           := $(SUITE_DIR)/history_units_test.cpp
DEPS          := $(SRC) $(SERVER_LIFTED) $(COMMON_LIFTED) $(SUITE_DIR)/stub/Arduino.h
PAGE_TEST     := $(SUITE_DIR)/history_page_test.js

TEST_SAN := $(BUILD_DIR)/history_units_test_san
TEST_O2  := $(BUILD_DIR)/history_units_test_o2

.PHONY: test all page clean

all: $(TEST_SAN) $(TEST_O2)

test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)
	$(NODE) $(PAGE_TEST) $(SERVER)

page:
	$(NODE) $(PAGE_TEST) $(SERVER)

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(SERVER_LIFTED): $(SERVER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --define ,$(SERVER_DEFINES)) \
	  $(addprefix --variable ,$(SERVER_VARIABLES)) $(addprefix --function ,$(SERVER_FUNCTIONS))
	mv $@.part $@

$(COMMON_LIFTED): $(COMMON_H) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(COMMON_H) $@.part $(addprefix --define ,$(COMMON_DEFINES))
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
