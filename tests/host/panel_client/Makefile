# Host tests of the client sketch's own panel code (the sun test on the solar panel), lifted out of
# the sketch and run on a PC against stand-ins for the rest of it.
#
#   make -C tests/host/panel_client test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # v7.4.3
#
# Two programs, each built from the client sketch's own functions, which extract.py and
# daily_extract.py copy out of the .ino (and of TankAlarm_Solar.cpp) by their text, with python3:
#   client_harness  the panel's watch as the sketch feeds it at its solar polls: polls that fail,
#                   come late, take long or lack a reading, a loop pass that takes long, the poll
#                   interval and the power state that change, a 32-bit millis() that wraps, the
#                   reading that the solar reader takes as it starts, the flash copy of the day
#                   (written every 6 hours, at the day's end and for the sun's return; a copy that
#                   does not open or read at a start, a look at the folder that fails, the answer
#                   LittleFS can give right after a file call that failed, a copy only in its .tmp,
#                   writes that fail), the alarm notes (no memory to make one, one told late, one
#                   owed across a restart), the firmware update's write, the half hours of the
#                   day's profile (the half hour of each poll's read, the hours after the polls
#                   stopped when the charger's link went down, the half hour that is on at the
#                   daily report), the LOAD current and the day's use (a poll that did not read the
#                   current gives none; the use in the daily report and in the flash copy, a copy
#                   from before the use, the copy at its longest), and 36,000 random histories
#                   held against the rule for how far apart the polls come.
#   daily_harness   the daily report whole (sendDailyReport() with what it calls, the rule in
#                   loop() by which a report is due, the battery's sampling after a report, the
#                   solar reader's daily low and high, the config update's block for the Vin
#                   divider): a client with no monitor in the report, a first part that runs out of
#                   memory at each allocation in turn, the report's nine tries and the day it is
#                   given up, the panel's day held over, the profile of the 24 hours before the
#                   report's own time (also when the clock passes into the next half hour while
#                   the report is made), and the alarm summary that it carries.
# The scripts find each piece by a marker that has to be there exactly once, so a change to the
# sketch that renames or moves a lifted piece stops the build with its name instead of testing
# something else: bring the script up to date. A lifted piece that begins to use another name of
# the sketch needs a stand-in in the harness, or to be lifted too.
#
# Each program is built twice and both builds are run: with AddressSanitizer and
# UndefinedBehaviorSanitizer at -O1, and plain at -O2. The daily report's is also built with
# ArduinoJson's memory pools 8 and 5 slots large (256 on a PC, 128 on the Opta), so that a report
# asks for memory many more times, and each of those asks is a place where the memory runs out.
# Only the plain builds have -Werror: the sanitizers' instrumentation makes GCC warn of
# uninitialized members inside ArduinoJson that are not. The suite is compiled as C++14, which is
# what the Opta's toolchain speaks. -Wno-type-limits: the sketch's sanitizeSolarConfig() compares
# its 16-bit baud rate with 115200, which that cannot hold. Each run makes the folder that stands
# for the client's flash under the build folder. stub/Arduino.h stands in for the little of
# Arduino.h that the Common headers take.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
CLIENT_DIR := $(REPO_ROOT)/TankAlarm-112025-Client-BluesOpta
COMMON_DIR := $(REPO_ROOT)/TankAlarm-112025-Common/src
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra -Wno-unused-function -Wno-unused-variable -Wno-type-limits
CPPFLAGS  = -isystem $(ARDUINOJSON_DIR) -I$(SUITE_DIR) -I$(SUITE_DIR)/stub -I$(BUILD_DIR) \
            -I$(COMMON_DIR) -I$(CLIENT_DIR)
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
            -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

SKETCH  := $(CLIENT_DIR)/TankAlarm-112025-Client-BluesOpta.ino
COMMON  := $(wildcard $(COMMON_DIR)/*.h) $(COMMON_DIR)/TankAlarm_Solar.cpp
LIFTED  := $(BUILD_DIR)/lifted.inc
DAILY_TYPES := $(BUILD_DIR)/lifted_types.inc
DAILY_CODE  := $(BUILD_DIR)/lifted_code.inc
# Both scripts read the sketch as this one does (its code_in_place()).
READER      := $(SUITE_DIR)/../tools/lift_from_sketch.py

CLIENT_SRC  := $(SUITE_DIR)/client_harness.cpp
CLIENT_DEPS := $(CLIENT_SRC) $(LIFTED) $(COMMON) $(SUITE_DIR)/failing_alloc.h $(SUITE_DIR)/stub/Arduino.h
DAILY_SRC   := $(SUITE_DIR)/daily_harness.cpp
DAILY_DEPS  := $(DAILY_SRC) $(DAILY_TYPES) $(DAILY_CODE) $(COMMON) $(wildcard $(CLIENT_DIR)/*.h) \
               $(SUITE_DIR)/failing_alloc.h $(SUITE_DIR)/stub/Arduino.h

CLIENT_SAN := $(BUILD_DIR)/client_harness_san
CLIENT_O2  := $(BUILD_DIR)/client_harness_o2
DAILY_SAN  := $(BUILD_DIR)/daily_harness_san
DAILY_O2   := $(BUILD_DIR)/daily_harness_o2
DAILY_POOL8 := $(BUILD_DIR)/daily_harness_san_pool8
DAILY_POOL5 := $(BUILD_DIR)/daily_harness_san_pool5

.PHONY: test all clean check-arduinojson FORCE

all: $(CLIENT_SAN) $(CLIENT_O2) $(DAILY_SAN) $(DAILY_O2) $(DAILY_POOL8) $(DAILY_POOL5)

test: all
	TMPDIR=$(BUILD_DIR) $(CLIENT_SAN)
	TMPDIR=$(BUILD_DIR) $(CLIENT_O2)
	TMPDIR=$(BUILD_DIR) $(DAILY_SAN)
	TMPDIR=$(BUILD_DIR) $(DAILY_O2)
	TMPDIR=$(BUILD_DIR) $(DAILY_POOL8)
	TMPDIR=$(BUILD_DIR) $(DAILY_POOL5)

check-arduinojson:
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }

$(LIFTED): $(SKETCH) $(COMMON_DIR)/TankAlarm_Solar.cpp $(COMMON_DIR)/TankAlarm_Solar.h $(SUITE_DIR)/extract.py $(READER)
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(SUITE_DIR)/extract.py $(REPO_ROOT) $@ > /dev/null

# daily_extract.py writes both files at once, from this one rule. With the types' file gone (the
# code's still there), the rule runs all the same: FORCE, which is never up to date, is then a
# prerequisite of it. (Not a grouped target, "&:", which GNU make has only from 4.3 on: macOS
# comes with 3.81.)
$(DAILY_CODE): $(SKETCH) $(COMMON) $(SUITE_DIR)/daily_extract.py $(READER) $(if $(wildcard $(DAILY_TYPES)),,FORCE)
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(SUITE_DIR)/daily_extract.py $(REPO_ROOT) $(DAILY_TYPES) $(DAILY_CODE) > /dev/null
$(DAILY_TYPES): $(DAILY_CODE)

FORCE:

$(CLIENT_SAN): $(CLIENT_DEPS) | check-arduinojson
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(CLIENT_SRC) -o $@

$(CLIENT_O2): $(CLIENT_DEPS) | check-arduinojson
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(CLIENT_SRC) -o $@

$(DAILY_SAN): $(DAILY_DEPS) | check-arduinojson
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(DAILY_SRC) -o $@

$(DAILY_O2): $(DAILY_DEPS) | check-arduinojson
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(DAILY_SRC) -o $@

$(DAILY_POOL8): $(DAILY_DEPS) | check-arduinojson
	$(CXX) $(CXXFLAGS) $(SANITIZE) -DARDUINOJSON_POOL_CAPACITY=8 $(CPPFLAGS) $(DAILY_SRC) -o $@

$(DAILY_POOL5): $(DAILY_DEPS) | check-arduinojson
	$(CXX) $(CXXFLAGS) $(SANITIZE) -DARDUINOJSON_POOL_CAPACITY=5 $(CPPFLAGS) $(DAILY_SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
