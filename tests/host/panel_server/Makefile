# Host tests of the server sketch's own panel code (the sun test on the solar panel), lifted out of
# the sketch and run on a PC against stand-ins for the rest of it.
#
#   make -C tests/host/panel_server test ARDUINOJSON_DIR=/path/to/ArduinoJson/src \
#        ARDUINO_HOST_DIR=/path/to/arduino-host
#
# On Linux or WSL only, with glibc: the harness makes the files whose reads or seeks fail with
# fopencookie(), which macOS does not have.
#
# server_harness is built from the server sketch's own functions, which extract.py copies out of the
# .ino by their text (python3): the panel's alarm notes and their texts, those of the client's other
# system alarms (none holds back another's), the days the server keeps for each client and the drop
# email, a daily report that reaches the server twice, the email that
# is owed when the Notecard does not take it and its retries (each client's by the time of its own
# last try, the turn after a refusal and after a removal, the email sent from loop() once the report
# is handled, a restart on the way to it, which sends it once), the file of panel days (written with
# the email owed before it goes out, a file that cannot be read yet and what arrives meanwhile, a
# file with more lines than the table, a table that is full, removals, writes that fail), the daily
# email's lines, the site page's data and what the profiles say (the label from the client's
# settings; the emails owed for a weak panel, a shade and the battery, and their turns, one refused
# again and again for its length, one that waits for settings that changed; a shade's hours on the
# server's clock and shades held over a restart; the file's lines with profiles; the battery's
# settings, emails and lines; fortnights of days through the sketch's own calls; the longest alert,
# addresses longer than the buffer holds), the file of panel estimates (under the stored files'
# rules, its wait for the saved client settings while they are unread, the writes at once after
# another count of panels and after a removal, and the lines of clients removed while it waited,
# which its read drops), with memory, Strings and reads of the file that fail, a 32-bit clock that
# wraps and a Notecard that refuses; and what the same functions make of the solar charger's own
# alarms and daily figures (TankAlarm_ChargerWatch.h): when a text and an email go out, the amp
# hours of a day also over a restart, and the client's entry for the site page's badge.
#
# It runs the sketch's own sendEmailAlert() and loadContactsConfig() on Arduino's own String: the
# String.h and String.cpp of ArduinoCore-API, which the Opta's core is built on, with String.cpp
# built unchanged (string_prefix.h is put in front of it, so that its realloc() is the harness's,
# which can refuse). ARDUINO_HOST_DIR is a folder that holds that repository at the release the
# suite is pinned to, which CI clones into it:
#
#   git clone --depth 1 --branch 1.5.2 https://github.com/arduino/ArduinoCore-API.git
#
# (Its String.h and String.cpp are the ones that the Opta's core brings.)
# extract.py finds each piece by a marker that has to be there exactly once, so a change to the
# sketch that renames or moves a lifted piece stops the build with its name instead of testing
# something else: bring the script up to date. A lifted piece that begins to use another name of
# the sketch needs a stand-in in the harness, or to be lifted too.
#
# Built twice and both builds are run: with AddressSanitizer and UndefinedBehaviorSanitizer at
# -O1, and plain at -O2. Only the plain build has -Werror: the sanitizers' instrumentation makes
# GCC warn of uninitialized members inside ArduinoJson that are not. String.cpp, which is not this
# repository's, is built without the warnings. The suite is compiled as C++14, which is what the
# Opta's toolchain speaks. Each run makes the folder that stands for the server's flash under the
# build folder. stub/Arduino.h stands in for the little of Arduino.h that the Common headers take.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
SERVER_DIR := $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta
COMMON_DIR := $(REPO_ROOT)/TankAlarm-112025-Common/src
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR  ?=
ARDUINO_HOST_DIR ?=
API_DIR := $(abspath $(ARDUINO_HOST_DIR))/ArduinoCore-API/api

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra -Wno-unused-function -Wno-unused-variable
CPPFLAGS  = -isystem $(ARDUINOJSON_DIR) -I$(SUITE_DIR) -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -I$(COMMON_DIR) \
            -DARDUINO_STRING_H='"$(API_DIR)/String.h"'
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
            -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

SKETCH := $(SERVER_DIR)/TankAlarm-112025-Server-BluesOpta.ino
COMMON := $(wildcard $(COMMON_DIR)/*.h)
LIFTED := $(BUILD_DIR)/lifted.inc
# extract.py reads the sketch as this script does (its code_in_place()).
READER := $(SUITE_DIR)/../tools/lift_from_sketch.py

SRC  := $(SUITE_DIR)/server_harness.cpp
DEPS := $(SRC) $(LIFTED) $(COMMON) $(SUITE_DIR)/failing_alloc.h $(SUITE_DIR)/stub/Arduino.h \
        $(SERVER_DIR)/TankAlarm_DailyParts.h $(SERVER_DIR)/TankAlarm_LocalClock.h \
        $(SERVER_DIR)/TankAlarm_PanelWeather.h $(SERVER_DIR)/NwsHttp.h

STRING_SAN := $(BUILD_DIR)/String_san.o
STRING_O2  := $(BUILD_DIR)/String_o2.o
STUBS_SAN  := $(BUILD_DIR)/arduino_stubs_san.o
STUBS_O2   := $(BUILD_DIR)/arduino_stubs_o2.o
TEST_SAN   := $(BUILD_DIR)/server_harness_san
TEST_O2    := $(BUILD_DIR)/server_harness_o2

.PHONY: test all clean check-libraries

all: $(TEST_SAN) $(TEST_O2)

test: all
	TMPDIR=$(BUILD_DIR) $(TEST_SAN)
	TMPDIR=$(BUILD_DIR) $(TEST_O2)

check-libraries:
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }
	@[ -f "$(API_DIR)/String.cpp" ] || { echo "Set ARDUINO_HOST_DIR to a folder that holds ArduinoCore-API 1.5.2"; exit 1; }

$(LIFTED): $(SKETCH) $(SUITE_DIR)/extract.py $(READER)
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(SUITE_DIR)/extract.py $(REPO_ROOT) $@ > /dev/null

$(STRING_SAN): $(SUITE_DIR)/string_prefix.h | check-libraries
	@mkdir -p $(BUILD_DIR)
	$(CXX) -std=gnu++14 $(SANITIZE) -include $(SUITE_DIR)/string_prefix.h -I$(API_DIR) -c $(API_DIR)/String.cpp -o $@

$(STRING_O2): $(SUITE_DIR)/string_prefix.h | check-libraries
	@mkdir -p $(BUILD_DIR)
	$(CXX) -std=gnu++14 -O2 -include $(SUITE_DIR)/string_prefix.h -I$(API_DIR) -c $(API_DIR)/String.cpp -o $@

$(STUBS_SAN): $(SUITE_DIR)/arduino_stubs.cpp | check-libraries
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) -c $< -o $@

$(STUBS_O2): $(SUITE_DIR)/arduino_stubs.cpp | check-libraries
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) -c $< -o $@

$(TEST_SAN): $(DEPS) $(STRING_SAN) $(STUBS_SAN) | check-libraries
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) $(STRING_SAN) $(STUBS_SAN) -o $@

$(TEST_O2): $(DEPS) $(STRING_O2) $(STUBS_O2) | check-libraries
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) $(STRING_O2) $(STUBS_O2) -o $@

clean:
	rm -rf $(BUILD_DIR)
