# Host tests for what the client makes of a sensor's reading, in
# TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino: failed sensors, the
# Opta's own inputs, unloads, the battery's alarms and power states. See ../README.md.
#
#   make -C tests/host/client_readings test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # v7.4.3
#
# The code under test stays in the sketch: lift_readings_code.py (python3) lifts it into the
# build folder, and the test includes it from there. Builds the test twice and runs both
# builds: with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and plain at -O2.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
COMMON_DIR := $(REPO_ROOT)/TankAlarm-112025-Common/src
SKETCH     := $(REPO_ROOT)/TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino
# The client_config suite has the lifter and the stand-in for Arduino.h.
CONFIG_DIR := $(SUITE_DIR)/../client_config
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place.
CPPFLAGS  = -isystem $(ARDUINOJSON_DIR) -I$(CONFIG_DIR)/stub -I$(COMMON_DIR) -I$(BUILD_DIR)
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
            -D_GLIBCXX_ASSERTIONS -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

LIFT   := $(SUITE_DIR)/lift_readings_code.py
LIFTED := $(BUILD_DIR)/client_readings_lifted.inc
SRC    := $(SUITE_DIR)/client_readings_test.cpp
DEPS   := $(SRC) $(LIFTED) $(CONFIG_DIR)/stub/Arduino.h $(COMMON_DIR)/TankAlarm_Utils.h \
          $(COMMON_DIR)/TankAlarm_Config.h $(COMMON_DIR)/TankAlarm_Solar.h $(COMMON_DIR)/TankAlarm_Battery.h

TEST_SAN := $(BUILD_DIR)/client_readings_test_san
TEST_O2  := $(BUILD_DIR)/client_readings_test_o2

.PHONY: test all clean check-arduinojson

all: $(TEST_SAN) $(TEST_O2)

test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)

check-arduinojson:
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(LIFTED): $(SKETCH) $(LIFT) $(CONFIG_DIR)/lift_config_code.py
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SKETCH) $@.part
	mv $@.part $@

$(TEST_SAN): $(DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
