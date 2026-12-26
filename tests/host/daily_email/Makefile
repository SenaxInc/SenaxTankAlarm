# Host tests for the server's daily email, as far as it says when its readings were taken, and for
# the reminder of an alarm that goes on, which says the same of its value.
#
#   make -C tests/host/daily_email test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
#        ARDUINO_HOST_DIR=/path/to/arduino-host
#
# The code under test stays in the sketch: ../tools/lift_from_sketch.py and
# ../ftp_transfer/lift_blocks.py (python3) copy what is named below into the build folder, where the
# test includes it from. Builds the test twice and runs both builds: with AddressSanitizer and
# UndefinedBehaviorSanitizer at -O1, and plain at -O2. SERVER= takes another sketch (another
# branch's, for a trial).
#
# The Strings are the board's own (ArduinoCore-API 1.5.2), as in viewer_notes, whose Arduino.h this
# suite uses too. ARDUINO_HOST_DIR is the folder that holds that repository; ../README.md has the
# command for it.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
SERVER    ?= $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino
UTILS_H   ?= $(REPO_ROOT)/TankAlarm-112025-Common/src/TankAlarm_Utils.h
COMMON_H  ?= $(REPO_ROOT)/TankAlarm-112025-Common/src/TankAlarm_Common.h
BUILD_DIR ?= $(SUITE_DIR)/build
# The words for a time and for how long, TankAlarm_ClientPower.h, for a float switch's state,
# TankAlarm_DigitalDisplay.h, and for a sensor's name, TankAlarm_SensorName.h, which the sketch
# takes them from
HEADERS   := $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta

ARDUINOJSON_DIR  ?=
ARDUINO_HOST_DIR ?=
API_DIR := $(abspath $(ARDUINO_HOST_DIR))/ArduinoCore-API/api
STRING_PREFIX := $(SUITE_DIR)/../panel_server/string_prefix.h
STUB := $(SUITE_DIR)/../viewer_notes/stub

CXX      ?= g++
PYTHON   ?= python3
# (-Wno-format-truncation: GCC does not know that a date's month and day have two digits)
CXXFLAGS := -std=gnu++14 -Wall -Wextra -Wno-format-truncation
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place.
CPPFLAGS  = -DARDUINO_OPTA -DARDUINOJSON_ENABLE_ARDUINO_STRING=1 -DARDUINO_STRING_H='"$(API_DIR)/String.h"' \
            -I$(STUB) -I$(BUILD_DIR) -I$(HEADERS) -isystem $(ARDUINOJSON_DIR)
# Only the plain build uses -Werror, as in config_time: the sanitizers' instrumentation makes GCC
# warn falsely in ArduinoJson (maybe-uninitialized), which that build leaves out.
SANITIZE := -O1 -g -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all \
            -fno-omit-frame-pointer -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

# What is lifted, by name. When one of these is renamed, split or moved into a header, the lifting
# stops the build and names it: these lists then follow the sketch.
SERVER_DEFINES   := OLD_READINGS_MARK_SIZE MAX_EMAIL_BUFFER OLD_READING_SECONDS \
                    MIN_DAILY_EMAIL_INTERVAL_SECONDS
SERVER_STRUCTS   := SensorRecord
SERVER_VARIABLES := gSensorRecords gSensorRecordCount gLastDailyEmailSentEpoch
SERVER_FUNCTIONS := roundTo isRealEmailAddress emailListHas addToEmailList localOffsetMinutes \
                    panelOffsetMinutes noNewReadingFor oldReadingsMark dropReadingTimes sendDailyEmail \
                    checkAlarmReminders
COMMON_DEFINES   := MAX_SENSOR_RECORDS
# ... and out of the Common library's TankAlarm_Utils.h, which itself needs Arduino.
UTILS_FUNCTIONS  := tankalarm_roundTo

LIFT        := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFT_BLOCKS := $(SUITE_DIR)/../ftp_transfer/lift_blocks.py
BLOCKS      := $(BUILD_DIR)/daily_email_blocks.inc
LIFTED      := $(BUILD_DIR)/daily_email_server.inc
SRC         := $(SUITE_DIR)/daily_email_test.cpp
DEPS        := $(SRC) $(BLOCKS) $(LIFTED) $(STUB)/Arduino.h $(HEADERS)/TankAlarm_ClientPower.h \
               $(HEADERS)/TankAlarm_DigitalDisplay.h $(HEADERS)/TankAlarm_LocalClock.h \
               $(HEADERS)/TankAlarm_SensorName.h

STRING_SAN := $(BUILD_DIR)/String_san.o
STRING_O2  := $(BUILD_DIR)/String_o2.o
TEST_SAN := $(BUILD_DIR)/daily_email_test_san
TEST_O2  := $(BUILD_DIR)/daily_email_test_o2

.PHONY: test all clean check-libraries

all: $(TEST_SAN) $(TEST_O2)

test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)

check-libraries:
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }
	@[ -f "$(API_DIR)/String.cpp" ] || { echo "Set ARDUINO_HOST_DIR to a folder that holds ArduinoCore-API 1.5.2"; exit 1; }

# String.cpp, which is not this repository's, is built without the warnings.
$(STRING_SAN): $(STRING_PREFIX) | check-libraries
	@mkdir -p $(BUILD_DIR)
	$(CXX) -std=gnu++14 $(SANITIZE) -include $(STRING_PREFIX) -I$(API_DIR) -c $(API_DIR)/String.cpp -o $@

$(STRING_O2): $(STRING_PREFIX) | check-libraries
	@mkdir -p $(BUILD_DIR)
	$(CXX) -std=gnu++14 -O2 -include $(STRING_PREFIX) -I$(API_DIR) -c $(API_DIR)/String.cpp -o $@

# Written under another name first: a run that stops part way leaves no lifted file behind. The
# struct stands behind the numbers.
$(BLOCKS): $(SERVER) $(COMMON_H) $(LIFT) $(LIFT_BLOCKS) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(COMMON_H) $@.part $(addprefix --define ,$(COMMON_DEFINES))
	$(PYTHON) $(LIFT) $(SERVER) $@.defines $(addprefix --define ,$(SERVER_DEFINES))
	$(PYTHON) $(LIFT_BLOCKS) $(SERVER) $@.structs $(addprefix --struct ,$(SERVER_STRUCTS))
	cat $@.defines $@.structs >> $@.part
	rm $@.defines $@.structs
	mv $@.part $@

$(LIFTED): $(SERVER) $(UTILS_H) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(UTILS_H) $@.part $(addprefix --function ,$(UTILS_FUNCTIONS))
	$(PYTHON) $(LIFT) $(SERVER) $@.sketch $(addprefix --variable ,$(SERVER_VARIABLES)) \
	  $(addprefix --function ,$(SERVER_FUNCTIONS))
	cat $@.sketch >> $@.part
	rm $@.sketch
	mv $@.part $@

$(TEST_SAN): $(DEPS) $(STRING_SAN) | check-libraries
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) $(STRING_SAN) -o $@

$(TEST_O2): $(DEPS) $(STRING_O2) | check-libraries
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) $(STRING_O2) -o $@

clean:
	rm -rf $(BUILD_DIR)
