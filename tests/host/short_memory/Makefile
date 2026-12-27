# Host tests for what the server stores, sends and answers when its memory runs out: its own
# settings file and the heartbeat, a request with a body, the answers that a page saves back (the
# contacts, the daily report's format), the texts, a client's configuration, and a sensor's
# calibration with what its client is told of it. Each request for memory is refused in turn.
# Also what the settings file gives back: each setting as it was saved, and for one that an older
# firmware did not write (the daylight time's kind, the daily backup's switch and time of day) the
# value that stands for it, as do a server's first settings (createDefaultConfig()).
#
#   make -C tests/host/short_memory test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
#        ARDUINO_HOST_DIR=/path/to/arduino-host
#
# The code under test stays in the sketch: ../tools/lift_from_sketch.py and
# ../ftp_transfer/lift_blocks.py (python3) copy what is named below into the build folder, where the
# test includes it from. Builds the test twice and runs both builds: with AddressSanitizer and
# UndefinedBehaviorSanitizer at -O1, and plain at -O2. SERVER= takes another sketch (another
# branch's, for a trial).
#
# The Strings are the board's own (ArduinoCore-API 1.5.2), and they grow on the test's memory, as in
# viewer_notes, whose Arduino.h this suite uses too. ARDUINO_HOST_DIR is the folder that holds that
# repository; ../README.md has the command for it.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
SERVER    ?= $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino
UTILS_H   ?= $(REPO_ROOT)/TankAlarm-112025-Common/src/TankAlarm_Utils.h
BUILD_DIR ?= $(SUITE_DIR)/build
# What the lifted code includes beside it: the calibration log's header, and the shared limits
HEADERS   := $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta $(REPO_ROOT)/TankAlarm-112025-Common/src

ARDUINOJSON_DIR  ?=
ARDUINO_HOST_DIR ?=
API_DIR := $(abspath $(ARDUINO_HOST_DIR))/ArduinoCore-API/api
STRING_PREFIX := $(SUITE_DIR)/../panel_server/string_prefix.h
STUB := $(SUITE_DIR)/../viewer_notes/stub

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place.
CPPFLAGS  = -DARDUINO_OPTA -DARDUINOJSON_ENABLE_ARDUINO_STRING=1 -DARDUINO_STRING_H='"$(API_DIR)/String.h"' \
            -I$(STUB) -I$(BUILD_DIR) $(addprefix -I,$(HEADERS)) -isystem $(ARDUINOJSON_DIR)
# Only the plain build uses -Werror, as in config_time: the sanitizers' instrumentation makes GCC
# warn falsely in ArduinoJson (maybe-uninitialized), which that build leaves out.
SANITIZE := -O1 -g -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all \
            -fno-omit-frame-pointer -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

# What is lifted, by name. When one of these is renamed, split or moved into a header, the lifting
# stops the build and names it: these lists then follow the sketch.
SERVER_DEFINES   := MAX_HTTP_BODY_BYTES MAX_EMAIL_FORMAT_SIZE MAX_SMS_RECIPIENTS_PER_ALERT \
                    MAX_CALIBRATION_SENSORS MAX_CALIBRATION_ENTRIES TEMPERATURE_UNAVAILABLE \
                    STORED_NUMBER_ROOM MAX_CLIENT_CONFIG_SNAPSHOTS CLIENT_CONFIG_SNAPSHOT_PAYLOAD_MAX \
                    DAILY_EMAIL_HOUR_DEFAULT DAILY_EMAIL_MINUTE_DEFAULT FTP_PORT_DEFAULT \
                    FTP_DAILY_BACKUP_HOUR_DEFAULT FTP_DAILY_BACKUP_MINUTE_DEFAULT \
                    DEFAULT_SERVER_PRODUCT_UID FTP_PATH_DEFAULT \
                    DFU_SOURCE_GITHUB_DIRECT UPDATE_POLICY_DISABLED UPDATE_POLICY_ALERT_GITHUB \
                    UPDATE_POLICY_AUTO_GITHUB UPDATE_POLICY_AUTO_DFU
SERVER_STRUCTS   := ServerConfig SensorCalibration CalibrationPoint ClientConfigSnapshot
SERVER_VARIABLES := TEMP_REFERENCE_F MIN_TEMP_ENTRIES_FOR_COMPENSATION gSensorCalibrations \
                    gSensorCalibrationCount gClientConfigs gClientConfigCount gLastConfigPurgeCount
SERVER_FUNCTIONS := isValidPin buildFtpCredentialKey ftpCredentialHexDigit ftpCredentialHexValue \
                    encodeFtpCredential decodeFtpCredential createDefaultConfig loadConfig \
                    writeConfigFile saveServerHeartbeatEpoch extractCookieValue readHttpRequest \
                    handleContactsGet loadEmailFormat saveEmailFormat handleEmailFormatGet \
                    handleEmailFormatPost isRealPhoneNumber phoneDigits samePhoneNumber \
                    isSmsOptedOut sendSingleSms fnv1a32 sendSmsAlert isValidClientUid storedField \
                    loopCurrentIsReading findClientConfigSnapshot cacheClientConfigFromBuffer \
                    findSensorCalibration freeSensorCalibration findOrCreateSensorCalibration \
                    injectCalibrationIntoConfig nextConfigDispatchEpoch dispatchClientConfig \
                    handleConfigPost \
                    recalculateCalibration clientConfigHasCalibration clientConfigAnswered clientHasTakenConfig \
                    redispatchConfigWithCalibration saveCalibrationEntry readCalibrationData \
                    saveCalibrationData calibrationCanChange handleCalibrationPost \
                    handleCalibrationDelete
# ... and out of the Common library's TankAlarm_Utils.h, which itself needs Arduino.
UTILS_FUNCTIONS  := tankalarm_signalIsWeak

LIFT        := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFT_BLOCKS := $(SUITE_DIR)/../ftp_transfer/lift_blocks.py
BLOCKS      := $(BUILD_DIR)/short_memory_blocks.inc
LIFTED      := $(BUILD_DIR)/short_memory_server.inc
UTILS       := $(BUILD_DIR)/short_memory_utils.inc
SRC         := $(SUITE_DIR)/short_memory_test.cpp
# (The charger's header is the test's own include, for charger::Texted, and has TankAlarm_Solar.h
# in it: a change of either builds the test anew.)
COMMON_DIR  := $(REPO_ROOT)/TankAlarm-112025-Common/src
DEPS        := $(SRC) $(BLOCKS) $(LIFTED) $(UTILS) $(STUB)/Arduino.h \
               $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm_LocalClock.h \
               $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm_SensorNumbers.h \
               $(COMMON_DIR)/TankAlarm_ChargerWatch.h $(COMMON_DIR)/TankAlarm_Solar.h

STRING_SAN := $(BUILD_DIR)/String_san.o
STRING_O2  := $(BUILD_DIR)/String_o2.o
TEST_SAN := $(BUILD_DIR)/short_memory_test_san
TEST_O2  := $(BUILD_DIR)/short_memory_test_o2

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
# struct stands behind the numbers it is sized by.
$(BLOCKS): $(SERVER) $(LIFT) $(LIFT_BLOCKS) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --define ,$(SERVER_DEFINES))
	$(PYTHON) $(LIFT_BLOCKS) $(SERVER) $@.structs $(addprefix --struct ,$(SERVER_STRUCTS))
	cat $@.structs >> $@.part
	rm $@.structs
	mv $@.part $@

$(LIFTED): $(SERVER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --variable ,$(SERVER_VARIABLES)) \
	  $(addprefix --function ,$(SERVER_FUNCTIONS))
	mv $@.part $@

$(UTILS): $(UTILS_H) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(UTILS_H) $@.part $(addprefix --function ,$(UTILS_FUNCTIONS))
	mv $@.part $@

$(TEST_SAN): $(DEPS) $(STRING_SAN) | check-libraries
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) $(STRING_SAN) -o $@

$(TEST_O2): $(DEPS) $(STRING_O2) | check-libraries
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) $(STRING_O2) -o $@

clean:
	rm -rf $(BUILD_DIR)
