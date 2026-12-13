# Host tests for what the client and the server do with their saved configuration at a start, and
# for the rule that the defaults are not saved over a configuration that is there and could not be
# read: ensureConfigLoaded(), persistConfigIfDirty() and pollForConfigUpdates() (with
# isWholeClientConfig()) in the client sketch, ensureConfigLoaded(), saveConfig() and
# saveConfigOverUnread() in the server sketch. See README.md.
#
#   make -C tests/host/config_start test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
#
# The code under test stays in the sketches: ../tools/lift_from_sketch.py (python3) lifts what is
# named below into the build folder, and the test includes it from there. Builds the test twice
# and runs both builds: with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and plain at
# -O2. The client's configuration poll reads JSON with ArduinoJson, which CI passes to every suite.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
CLIENT    := $(REPO_ROOT)/TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino
SERVER    := $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino
BUILD_DIR ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra -Werror
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place. The test reads what the server's client
# config page sends from the server sketch itself, when it runs.
CPPFLAGS  = -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -isystem $(ARDUINOJSON_DIR) -DSERVER_SKETCH='"$(SERVER)"'
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
OPTIMIZE := -O2

# What is lifted out of each sketch, by name. When one of these is renamed, split or moved into a
# header, the lifting stops the build and names it: these lists then follow the sketch.
LIFT_DEFINES     := CONFIG_LOAD_ATTEMPTS CONFIG_LOAD_RETRY_MS
CLIENT_DEFINES   := $(LIFT_DEFINES) NOTECARD_RETRY_INTERVAL
CLIENT_VARIABLES := gConfigDirty gConfigUnread gNotecardAvailable gLastSuccessfulNotecardComm \
                    gNotecardFailureCount
CLIENT_FUNCTIONS := ensureConfigLoaded persistConfigIfDirty isWholeClientConfig pollForConfigUpdates
SERVER_VARIABLES := gConfigDirty gConfigUnread gPaused
SERVER_FUNCTIONS := ensureConfigLoaded saveConfig saveConfigOverUnread

LIFT          := $(SUITE_DIR)/../tools/lift_from_sketch.py
CLIENT_LIFTED := $(BUILD_DIR)/client_start_lifted.inc
SERVER_LIFTED := $(BUILD_DIR)/server_start_lifted.inc
SRC           := $(SUITE_DIR)/config_start_test.cpp
DEPS          := $(SRC) $(CLIENT_LIFTED) $(SERVER_LIFTED) $(SUITE_DIR)/stub/Arduino.h

TEST_SAN := $(BUILD_DIR)/config_start_test_san
TEST_O2  := $(BUILD_DIR)/config_start_test_o2

.PHONY: test all clean

all: $(TEST_SAN) $(TEST_O2)

test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(CLIENT_LIFTED): $(CLIENT) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(CLIENT) $@.part $(addprefix --define ,$(CLIENT_DEFINES)) \
	  $(addprefix --variable ,$(CLIENT_VARIABLES)) $(addprefix --function ,$(CLIENT_FUNCTIONS))
	mv $@.part $@

$(SERVER_LIFTED): $(SERVER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --define ,$(LIFT_DEFINES)) \
	  $(addprefix --variable ,$(SERVER_VARIABLES)) $(addprefix --function ,$(SERVER_FUNCTIONS))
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
