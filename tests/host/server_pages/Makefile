# Host tests for the server's web pages: the scripts of its dashboard, Transmission Log,
# configuration page, login, contacts, settings, calibration, Daily Report Editor and Serial
# Monitor, run as a person uses them (server_pages_test.js), what the server answers four of them,
# and what it does with the settings that it is sent (server_pages_test.cpp). See README.md.
#
#   make -C tests/host/server_pages test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
#
# The code under test stays in the sketch: the page test reads the pages out of it, and the lifting
# scripts (python3) copy what is named below into the build folder, where the C++ test includes it
# from. Builds the C++ test twice and runs both builds: with AddressSanitizer and
# UndefinedBehaviorSanitizer at -O1, and plain at -O2. SERVER= takes another sketch (another
# branch's, for a trial). `make page` runs the page test alone: it needs node (18 or later) only.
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
# The sketch's folder is for TankAlarm_SensorNumbers.h.
CPPFLAGS  = -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -I$(dir $(SERVER)) -isystem $(ARDUINOJSON_DIR)
# Only the plain build uses -Werror, as in config_time: the sanitizers' instrumentation makes GCC
# warn falsely in ArduinoJson (maybe-uninitialized), which that build leaves out.
SANITIZE := -O1 -g -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all \
            -fno-omit-frame-pointer -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

# What is lifted out of the sketch, by name. When one of these is renamed, split or moved into a
# header, the lifting stops the build and names it: these lists then follow the sketch.
SERVER_DEFINES   := MAX_CLIENT_CONFIG_SNAPSHOTS CLIENT_CONFIG_SNAPSHOT_PAYLOAD_MAX \
                    SERVER_SERIAL_BUFFER_SIZE MAX_CLIENT_SERIAL_LOGS \
                    SERIAL_DEFAULT_MAX_ENTRIES SERIAL_STALE_SECONDS FTP_PORT_DEFAULT \
                    UPDATE_POLICY_DISABLED UPDATE_POLICY_AUTO_DFU
SERVER_STRUCTS   := SensorRecord ClientConfigSnapshot GitHubFirmwareTargetState SerialLogEntry \
                    ServerSerialBuffer ClientSerialBuffer ServerConfig HistorySettings
SERVER_VARIABLES := gSensorRecords gSensorRecordCount gClientConfigs gClientConfigCount \
                    gServerSerial gClientSerialBuffers gClientSerialBufferCount \
                    gConfig gConfigDirty gConfigUnread gLastConfigPurgeCount
SERVER_FUNCTIONS := findClientConfigSnapshot configuredAlarmText addContactSite addContactAlarm \
                    addContactChoices compareFirmwareVersions newerFirmwareWaits \
                    buildUsbUpdateStatus addEpochSeconds buildSerialLogCsvLine \
                    serialLogsPassedOver handleSerialLogsGet handleSerialLogsDownload \
                    addServerSerialLog findOrCreateClientSerialBuffer addClientSerialLog \
                    handleSerialLog saveConfig saveConfigOverUnread parseDottedQuad \
                    takeSettingText settingSwitch settingNumber takeFingerprint takeViewerNetwork \
                    takeFtpSettings takeServerSettings useServerConfig setServerSettings \
                    handleServerSettingsPost handleConfigPost clientConfigAnswered \
                    handleClientConfigGet isValidPin pinMatches \
                    handleLoginPost phoneDigits samePhoneNumber sendSensorJson
# In the shared header.
COMMON_DEFINES   := MAX_SENSOR_RECORDS CLIENT_SERIAL_BUFFER_SIZE FIRMWARE_VERSION

LIFT          := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFT_BLOCKS   := $(SUITE_DIR)/../ftp_transfer/lift_blocks.py
SERVER_LIFTED := $(BUILD_DIR)/server_pages_lifted.inc
SERVER_BLOCKS := $(BUILD_DIR)/server_pages_blocks.inc
COMMON_LIFTED := $(BUILD_DIR)/server_pages_common.inc
SRC           := $(SUITE_DIR)/server_pages_test.cpp
DEPS          := $(SRC) $(SERVER_LIFTED) $(SERVER_BLOCKS) $(COMMON_LIFTED) $(SUITE_DIR)/stub/Arduino.h \
                 $(dir $(SERVER))TankAlarm_SensorNumbers.h
PAGE_TEST     := $(SUITE_DIR)/server_pages_test.js

TEST_SAN := $(BUILD_DIR)/server_pages_test_san
TEST_O2  := $(BUILD_DIR)/server_pages_test_o2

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
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --variable ,$(SERVER_VARIABLES)) \
	  $(addprefix --function ,$(SERVER_FUNCTIONS))
	mv $@.part $@

# The structs stand behind the numbers they are sized by.
$(SERVER_BLOCKS): $(SERVER) $(LIFT) $(LIFT_BLOCKS) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --define ,$(SERVER_DEFINES))
	$(PYTHON) $(LIFT_BLOCKS) $(SERVER) $@.structs $(addprefix --struct ,$(SERVER_STRUCTS))
	cat $@.structs >> $@.part
	rm $@.structs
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
