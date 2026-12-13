# Host tests for the client's solar-only state: the file a solar-only client keeps on flash so
# that a power cycle does not lose its last report time, boot count and flags.
#
#   make -C tests/host/solar_state test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # v7.4.3
#
# Two test programs:
#   solar_state_test         TankAlarm-112025-Client-BluesOpta/TankAlarm_SolarState.h, the header
#                            with the state's text and rules;
#   solar_state_sketch_test  the sketch's own lines that load and save the state and that use it
#                            (setup(), loop(), applyConfigUpdate(), updatePowerState()), and what
#                            a start does first for files left in their .tmp
#                            (recoverOrphanedTmpFiles()). They are copied out of the .ino by
#                            lift_sketch.py, which needs python3, and run with the repository's
#                            own writer, recovery and opener (TankAlarm_Platform.h,
#                            TankAlarm_StoredFile.h). If a lifted piece is renamed or moved in the
#                            sketch, the build stops with its name: bring the list in
#                            lift_sketch.py up to date. A lifted piece that begins to use
#                            another name of the sketch needs it lifted too, or a stand-in in the
#                            test.
#
# Each program is built twice and both builds are run: with AddressSanitizer and
# UndefinedBehaviorSanitizer at -O1, and plain at -O2. Only the plain build has -Werror: the
# sanitizers' instrumentation makes GCC warn of uninitialized members inside ArduinoJson that
# are not. The suite is compiled as C++14 because that is what the Opta's toolchain speaks.
# stub/Arduino.h stands in for the little of Arduino.h that the lifted lines use.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
CLIENT_DIR := $(REPO_ROOT)/TankAlarm-112025-Client-BluesOpta
COMMON_DIR := $(REPO_ROOT)/TankAlarm-112025-Common/src
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra
CPPFLAGS  = -isystem $(ARDUINOJSON_DIR) -I$(CLIENT_DIR)
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
            -D_GLIBCXX_ASSERTIONS -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

HEADER := $(CLIENT_DIR)/TankAlarm_SolarState.h
SKETCH := $(CLIENT_DIR)/TankAlarm-112025-Client-BluesOpta.ino
LIFTED := $(BUILD_DIR)/solar_state_lifted.inc

SRC  := $(SUITE_DIR)/solar_state_test.cpp
DEPS := $(SRC) $(HEADER)

SKETCH_SRC      := $(SUITE_DIR)/solar_state_sketch_test.cpp
SKETCH_CPPFLAGS  = $(CPPFLAGS) -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -I$(COMMON_DIR)
SKETCH_DEPS     := $(SKETCH_SRC) $(LIFTED) $(HEADER) $(SUITE_DIR)/stub/Arduino.h \
                   $(COMMON_DIR)/TankAlarm_Platform.h $(COMMON_DIR)/TankAlarm_StoredFile.h \
                   $(COMMON_DIR)/TankAlarm_Battery.h $(COMMON_DIR)/TankAlarm_Config.h

TEST_SAN        := $(BUILD_DIR)/solar_state_test_san
TEST_O2         := $(BUILD_DIR)/solar_state_test_o2
SKETCH_TEST_SAN := $(BUILD_DIR)/solar_state_sketch_test_san
SKETCH_TEST_O2  := $(BUILD_DIR)/solar_state_sketch_test_o2

.PHONY: test all clean check-arduinojson

all: $(TEST_SAN) $(TEST_O2) $(SKETCH_TEST_SAN) $(SKETCH_TEST_O2)

# Each run of the sketch test writes its files into a folder of its own under the build folder.
test: all
	$(TEST_SAN)
	$(TEST_O2)
	$(SKETCH_TEST_SAN) $(BUILD_DIR)/files_san
	$(SKETCH_TEST_O2) $(BUILD_DIR)/files_o2

check-arduinojson:
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }

$(LIFTED): $(SKETCH) $(SUITE_DIR)/lift_sketch.py
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(SUITE_DIR)/lift_sketch.py $(SKETCH) $@

$(TEST_SAN): $(DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

$(SKETCH_TEST_SAN): $(SKETCH_DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(SKETCH_CPPFLAGS) $(SKETCH_SRC) -o $@

$(SKETCH_TEST_O2): $(SKETCH_DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(SKETCH_CPPFLAGS) $(SKETCH_SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
