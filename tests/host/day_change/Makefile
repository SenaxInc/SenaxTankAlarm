# Host tests for a sensor's 24 hour change as the server gives it: on the dashboard's and the
# site page's cards, in the sensors list, in the Viewer's summary ("d") and on the History page
# ("change24h"). The figure comes from the sensor's stored history: warmRingChangeOverDay() in
# TankAlarm-112025-Server-BluesOpta/WarmTierStore.h, and sensorChange24h() in the server sketch.
# See README.md.
#
#   make -C tests/host/day_change test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
#
# The code under test stays where it is. The header is included as it stands. Out of the sketch,
# ../tools/lift_from_sketch.py (python3) lifts the functions, variables and #defines that are
# named below, and lift_parts.py the two structs, from each of the four functions that send
# the figure the block that does it, from handleDaily() the line that lets a healthy
# reading end a fault, and from the four note handlers and the registry's two functions the
# statements that give a record the time of its level, keep it and read it back. All of it
# goes into the build folder, and the test includes it from
# there. Builds the test twice and runs both builds: with AddressSanitizer and
# UndefinedBehaviorSanitizer at -O1, and plain at -O2. Then runs the pages' test under node (18
# or later), which reads the dashboard and the site page out of the sketch itself. SERVER= takes
# another sketch and SERVER_DIR= another folder for the header (another branch's, for a trial).
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
SERVER_DIR ?= $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta
SERVER     ?= $(SERVER_DIR)/TankAlarm-112025-Server-BluesOpta.ino
COMMON_DIR ?= $(REPO_ROOT)/TankAlarm-112025-Common/src
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
NODE     ?= node
CXXFLAGS := -std=gnu++14 -Wall -Wextra
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place.
CPPFLAGS  = -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -I$(SERVER_DIR) -isystem $(ARDUINOJSON_DIR)
# Only the plain build uses -Werror, as in warm_store: the sanitizers' instrumentation makes GCC
# warn falsely in ArduinoJson (maybe-uninitialized), which that build leaves out.
SANITIZE := -O1 -g -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all \
            -fno-omit-frame-pointer -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

# What is lifted out of the sketch, by name. When one of these is renamed, split or moved into a
# header, the lifting stops the build and names it: these lists then follow the sketch. The
# #defines go into a file of their own, which the test includes before the structs.
SERVER_DEFINES   := MAX_HOURLY_HISTORY_PER_SENSOR MAX_HISTORY_SENSORS
SERVER_VARIABLES := gSensorRecords gSensorHistory gSensorHistoryCount gWarmState CLIENT_EXACT_T_SINCE
SERVER_FUNCTIONS := roundTo findOrCreateSensorHistory findSensorHistory sensorChange24h \
                    dailyReadingEndsFault recordTelemetrySnapshot compareFirmwareVersions \
                    noteValueEpoch
# From the shared library: the size of the server's table of sensors, and the rounding that the
# sketch's roundTo() hands on to.
COMMON_DEFINES   := MAX_SENSOR_RECORDS
UTILS_FUNCTIONS  := tankalarm_roundTo

LIFT           := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFT_PARTS     := $(SUITE_DIR)/lift_parts.py
DEFINES_LIFTED := $(BUILD_DIR)/day_change_defines.inc
SERVER_LIFTED  := $(BUILD_DIR)/day_change_lifted.inc
STRUCTS_LIFTED := $(BUILD_DIR)/day_change_structs.inc
WRITERS_LIFTED := $(BUILD_DIR)/day_change_writers.inc
CALLS_LIFTED   := $(BUILD_DIR)/day_change_calls.inc
TIMES_LIFTED   := $(BUILD_DIR)/day_change_times.inc
COMMON_LIFTED  := $(BUILD_DIR)/day_change_common.inc
UTILS_LIFTED   := $(BUILD_DIR)/day_change_utils.inc
SRC            := $(SUITE_DIR)/day_change_test.cpp
PAGES_TEST     := $(SUITE_DIR)/day_change_pages_test.js
DEPS           := $(SRC) $(DEFINES_LIFTED) $(SERVER_LIFTED) $(STRUCTS_LIFTED) $(WRITERS_LIFTED) \
                  $(CALLS_LIFTED) $(TIMES_LIFTED) $(COMMON_LIFTED) $(UTILS_LIFTED) \
                  $(SERVER_DIR)/WarmTierStore.h $(SERVER_DIR)/TankAlarm_DigitalDisplay.h \
                  $(SUITE_DIR)/stub/Arduino.h

TEST_SAN := $(BUILD_DIR)/day_change_test_san
TEST_O2  := $(BUILD_DIR)/day_change_test_o2

.PHONY: test all pages clean

all: $(TEST_SAN) $(TEST_O2)

test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)
	$(NODE) $(PAGES_TEST) $(SERVER)

pages:
	$(NODE) $(PAGES_TEST) $(SERVER)

# Each is written under another name first: a run that stops part way leaves no lifted file
# behind.
$(DEFINES_LIFTED): $(SERVER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --define ,$(SERVER_DEFINES))
	mv $@.part $@

$(SERVER_LIFTED): $(SERVER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --variable ,$(SERVER_VARIABLES)) \
	  $(addprefix --function ,$(SERVER_FUNCTIONS))
	mv $@.part $@

$(STRUCTS_LIFTED): $(SERVER) $(LIFT) $(LIFT_PARTS) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT_PARTS) $(SERVER) --structs $@.part
	mv $@.part $@

$(WRITERS_LIFTED): $(SERVER) $(LIFT) $(LIFT_PARTS) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT_PARTS) $(SERVER) --writers $@.part
	mv $@.part $@

$(CALLS_LIFTED): $(SERVER) $(LIFT) $(LIFT_PARTS) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT_PARTS) $(SERVER) --calls $@.part
	mv $@.part $@

$(TIMES_LIFTED): $(SERVER) $(LIFT) $(LIFT_PARTS) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT_PARTS) $(SERVER) --times $@.part
	mv $@.part $@

$(COMMON_LIFTED): $(COMMON_DIR)/TankAlarm_Common.h $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(COMMON_DIR)/TankAlarm_Common.h $@.part $(addprefix --define ,$(COMMON_DEFINES))
	mv $@.part $@

$(UTILS_LIFTED): $(COMMON_DIR)/TankAlarm_Utils.h $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(COMMON_DIR)/TankAlarm_Utils.h $@.part $(addprefix --function ,$(UTILS_FUNCTIONS))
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
