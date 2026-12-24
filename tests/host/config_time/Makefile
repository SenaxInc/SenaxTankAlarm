# Host tests for the time a config is sent with ("_ts") and for the server's handling of config
# ACKs (S-T03): pollForConfigUpdates() and sendConfigAck() in the client sketch;
# nextConfigDispatchEpoch(), dispatchClientConfig(), sendConfigViaNotecard(),
# dispatchPendingConfigs(), handleConfigAck(), clientConfigAnswered() and addEpochSeconds() in the
# server sketch. See README.md.
#
#   make -C tests/host/config_time test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
#
# The code under test stays in the sketches: ../tools/lift_from_sketch.py (python3) lifts what is
# named below into the build folder, and the test includes it from there. Builds the test twice
# and runs both builds: with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and plain at
# -O2. CLIENT= and SERVER= take other sketches (another branch's, for a trial).
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
CLIENT    ?= $(REPO_ROOT)/TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino
SERVER    ?= $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino
UTILS_H   ?= $(REPO_ROOT)/TankAlarm-112025-Common/src/TankAlarm_Utils.h
BUILD_DIR ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place.
CPPFLAGS  = -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -isystem $(ARDUINOJSON_DIR)
# Only the plain build uses -Werror, as in warm_store: the sanitizers' instrumentation makes GCC
# warn falsely in ArduinoJson (maybe-uninitialized), which that build leaves out. The sanitizers
# include float-cast-overflow, which -fsanitize=undefined leaves out: a double out of the range of
# the integer it is turned into gives 0 on a PC, and the highest value on the Opta's ARM core.
SANITIZE := -O1 -g -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all \
            -fno-omit-frame-pointer -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

# What is lifted out of each sketch, by name. When one of these is renamed, split or moved into a
# header, the lifting stops the build and names it: these lists then follow the sketch. A variable
# whose value has braces cannot be lifted: the test defines it (gPendingConfigAckVersion).
CLIENT_DEFINES   := NOTECARD_RETRY_INTERVAL
CLIENT_VARIABLES := gConfigDirty gPendingConfigAck gPendingConfigAckSuccess \
                    gPendingConfigAckMessage gPendingConfigAckRetryAt gPendingConfigAckRetryDelayMs \
                    gLastSuccessfulNotecardComm gNotecardFailureCount gNotecardAvailable
CLIENT_FUNCTIONS := sendConfigAck pollForConfigUpdates
SERVER_DEFINES   := MAX_CLIENT_CONFIG_SNAPSHOTS MAX_CONFIG_DISPATCH_RETRIES
SERVER_VARIABLES := gLastConfigPurgeCount gClientConfigs gClientConfigCount gSensorRegistryDirty
SERVER_FUNCTIONS := serialPrintUntrusted findClientConfigSnapshot cacheClientConfigFromBuffer \
                    nextConfigDispatchEpoch sendConfigViaNotecard dispatchClientConfig \
                    dispatchPendingConfigs handleConfigAck clientConfigAnswered addEpochSeconds
# ... and out of the Common library's TankAlarm_Utils.h, which itself needs Arduino.
UTILS_FUNCTIONS  := tankalarm_signalIsWeak

LIFT          := $(SUITE_DIR)/../tools/lift_from_sketch.py
CLIENT_LIFTED := $(BUILD_DIR)/client_time_lifted.inc
SERVER_LIFTED := $(BUILD_DIR)/server_time_lifted.inc
UTILS_LIFTED  := $(BUILD_DIR)/utils_time_lifted.inc
SRC           := $(SUITE_DIR)/config_time_test.cpp
DEPS          := $(SRC) $(CLIENT_LIFTED) $(SERVER_LIFTED) $(UTILS_LIFTED) $(SUITE_DIR)/stub/Arduino.h

TEST_SAN := $(BUILD_DIR)/config_time_test_san
TEST_O2  := $(BUILD_DIR)/config_time_test_o2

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
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --define ,$(SERVER_DEFINES)) \
	  $(addprefix --variable ,$(SERVER_VARIABLES)) $(addprefix --function ,$(SERVER_FUNCTIONS))
	mv $@.part $@

$(UTILS_LIFTED): $(UTILS_H) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(UTILS_H) $@.part $(addprefix --function ,$(UTILS_FUNCTIONS))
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
