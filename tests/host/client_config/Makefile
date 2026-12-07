# Host tests for the client's config file: saveConfigToFlash() and loadConfigFromFlash() in
# TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino, with the functions
# that make a config. See ../README.md.
#
#   make -C tests/host/client_config test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # v7.4.3
#
# The code under test stays in the sketch: lift_config_code.py (python3) lifts it into the
# build folder, and the test includes it from there. Builds the test twice and runs both
# builds: with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and plain at -O2. Only
# the plain build has -Werror: the sanitizers' instrumentation makes GCC warn of uninitialized
# members inside ArduinoJson that are not.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
COMMON_DIR := $(REPO_ROOT)/TankAlarm-112025-Common/src
SKETCH     := $(REPO_ROOT)/TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place.
CPPFLAGS  = -isystem $(ARDUINOJSON_DIR) -I$(SUITE_DIR)/stub -I$(COMMON_DIR) -I$(BUILD_DIR)
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
            -D_GLIBCXX_ASSERTIONS -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

LIFT   := $(SUITE_DIR)/lift_config_code.py
LIFTED := $(BUILD_DIR)/client_config_lifted.inc
SRC    := $(SUITE_DIR)/client_config_test.cpp
DEPS   := $(SRC) $(LIFTED) $(SUITE_DIR)/stub/Arduino.h $(COMMON_DIR)/TankAlarm_Platform.h \
          $(COMMON_DIR)/TankAlarm_Config.h $(COMMON_DIR)/TankAlarm_Solar.h $(COMMON_DIR)/TankAlarm_Battery.h

TEST_SAN := $(BUILD_DIR)/client_config_test_san
TEST_O2  := $(BUILD_DIR)/client_config_test_o2

.PHONY: test all clean check-arduinojson

all: $(TEST_SAN) $(TEST_O2)

# Each run writes its files into a folder of its own under the build folder.
test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN) $(BUILD_DIR)/files_san
	$(TEST_O2) $(BUILD_DIR)/files_o2

check-arduinojson:
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(LIFTED): $(SKETCH) $(LIFT)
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
