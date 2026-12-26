# Host tests for the text that a client is silent ("Client stale: ..."), over restarts of the
# server, and for what a SNOOZE that answers that text is told. See README.md.
#
#   make test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # ArduinoJson v7.4.3
#
# The code under test stays in the sketch: ../tools/lift_from_sketch.py copies the functions,
# variables and #defines named below into the build folder, and ../ftp_transfer/lift_blocks.py the
# structs (python3). SERVER= takes another sketch.
#
# Builds the test twice and runs both builds: with AddressSanitizer and UndefinedBehaviorSanitizer
# at -O1, and plain at -O2. Only the plain build uses -Werror (the sanitizers' instrumentation
# causes false-positive warnings). The language flags are the Opta core's (gnu++14, no RTTI,
# unsigned char).

CXX ?= g++
PYTHON ?= python3
SERVER_DIR := ../../../TankAlarm-112025-Server-BluesOpta
SERVER ?= $(SERVER_DIR)/TankAlarm-112025-Server-BluesOpta.ino
COMMON_DIR ?= ../../../TankAlarm-112025-Common/src
BUILD := build

WARNINGS := -std=gnu++14 -fno-rtti -funsigned-char -Wall -Wextra
INCLUDES = -isystem $(ARDUINOJSON_DIR) -I$(SERVER_DIR) -I$(COMMON_DIR) -I$(STUB) -I$(BUILD)
DEFINES = -DSERVER_SKETCH='"$(abspath $(SERVER))"'
SAN_FLAGS := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
             -D_GLIBCXX_ASSERTIONS -Wno-maybe-uninitialized
OPT_FLAGS := -O2 -Werror
# (The texts for the log are cut where they are too long, which is meant.)
QUIET := -Wno-format-truncation

# What the test lifts, by name. When one of these is renamed, split or moved into a header, the
# lifting stops the build and names it: these lists then follow the sketch.
LIFTED_DEFINES   := SENSOR_REGISTRY_PATH CLIENT_METADATA_CACHE_PATH FLASH_REGISTRY_BEHIND_MAX_SECONDS \
                    SENSOR_HASH_TABLE_SIZE SENSOR_HASH_EMPTY MAX_CLIENT_METADATA TEMPERATURE_UNAVAILABLE \
                    STALE_CLIENT_THRESHOLD_SECONDS ORPHAN_SENSOR_PRUNE_SECONDS STALE_CLIENT_PRUNE_SECONDS \
                    STALE_CHECK_INTERVAL_MS STALE_TEXT_TRIES \
                    REGISTRY_SAVE_INTERVAL_MS FLASH_METADATA_READINGS_SAVE_MS FLASH_SAVE_LOOK_MS \
                    SMS_WELCOME_MESSAGE OPTOUT_NOT_RECORDED
LIFTED_VARIABLES := gSensorRecords gSensorRecordCount gSensorHashTable gSensorRegistryDirty \
                    gClientMetadata gClientMetadataCount gClientMetadataDirty gRegistrySaveGate gMetadataSaveGate \
                    gLastStaleCheckMillis gNotecardAvailable gClientMetadataLoaded
LIFTED_STRUCTS   := SensorRecord ClientMetadata
LIFTED_FUNCTIONS := isValidClientUid \
                    hashSensorKey initSensorHashTable insertSensorIntoHash rebuildSensorHashTable \
                    findSensorByHash sensorHeardEpoch upsertSensorRecord \
                    saveSensorRegistry fillSensorRegistry loadSensorRegistry \
                    sensorRegistryKeyHash \
                    findClientMetadata findOrCreateClientMetadata \
                    clientMetadataKeyHash flashMetadataSaveDue flashNoteRamImageSaved \
                    saveClientMetadataCache fillClientMetadata loadClientMetadataCache \
                    deduplicateSensorRecordsLinear pruneStaleOrphanSensors \
                    sendServerSmsAlert staleSweepTextOut staleSweepTextOwedNoMore staleSweepTextGivenUp \
                    staleSweepTextOutNow \
                    checkStaleClients \
                    phoneDigits samePhoneNumber isRealPhoneNumber isSmsOptedOut \
                    resolveContactName isKnownContactPhone phoneReceivesAlarm phoneReceivesServerTexts \
                    applyReminderSnooze silentClientTextStands answerWithoutAlarm handleSmsInbound
# ... and out of the Common library's headers.
COMMON_DEFINES   := MAX_SENSOR_RECORDS
STORED_DEFINES   := TANKALARM_STORED_LOAD_ATTEMPTS
LIFT        := ../tools/lift_from_sketch.py
LIFT_BLOCKS := ../ftp_transfer/lift_blocks.py
STUB        := ../day_change/stub
SRC  := silent_client_test.cpp
INC  := $(BUILD)/silent_client_blocks.inc $(BUILD)/silent_client_lifted.inc
DEPS := $(SRC) $(INC) $(STUB)/Arduino.h $(SERVER_DIR)/TankAlarm_FlashSave.h $(SERVER_DIR)/TankAlarm_PanelWeather.h \
        $(SERVER_DIR)/NwsHttp.h $(SERVER_DIR)/WarmTierStore.h $(COMMON_DIR)/TankAlarm_PanelDay.h \
        $(COMMON_DIR)/TankAlarm_ChargerWatch.h $(COMMON_DIR)/TankAlarm_Solar.h

TESTS := $(BUILD)/silent_client_test_san $(BUILD)/silent_client_test_o2

.PHONY: test clean check-arduinojson

test: $(TESTS)
	./$(BUILD)/silent_client_test_san
	./$(BUILD)/silent_client_test_o2

check-arduinojson:
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }

# Written under another name first: a run that stops part way leaves no lifted file behind. The
# structs stand behind the numbers.
$(BUILD)/silent_client_blocks.inc: $(SERVER) $(COMMON_DIR)/TankAlarm_Common.h $(COMMON_DIR)/TankAlarm_StoredFile.h \
                                   $(LIFT) $(LIFT_BLOCKS) Makefile
	@mkdir -p $(BUILD)
	$(PYTHON) $(LIFT) $(COMMON_DIR)/TankAlarm_Common.h $@.part $(addprefix --define ,$(COMMON_DEFINES))
	$(PYTHON) $(LIFT) $(COMMON_DIR)/TankAlarm_StoredFile.h $@.stored $(addprefix --define ,$(STORED_DEFINES))
	$(PYTHON) $(LIFT) $(SERVER) $@.defines $(addprefix --define ,$(LIFTED_DEFINES))
	$(PYTHON) $(LIFT_BLOCKS) $(SERVER) $@.structs $(addprefix --struct ,$(LIFTED_STRUCTS))
	cat $@.stored $@.defines $@.structs >> $@.part
	rm $@.stored $@.defines $@.structs
	mv $@.part $@

$(BUILD)/silent_client_lifted.inc: $(SERVER) $(LIFT) Makefile
	@mkdir -p $(BUILD)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --variable ,$(LIFTED_VARIABLES)) \
	  $(addprefix --function ,$(LIFTED_FUNCTIONS))
	mv $@.part $@

$(BUILD)/silent_client_test_san: $(DEPS) | check-arduinojson
	$(CXX) $(WARNINGS) $(SAN_FLAGS) $(INCLUDES) $(DEFINES) $(QUIET) $(SRC) -o $@

$(BUILD)/silent_client_test_o2: $(DEPS) | check-arduinojson
	$(CXX) $(WARNINGS) $(OPT_FLAGS) $(INCLUDES) $(DEFINES) $(QUIET) $(SRC) -o $@

clean:
	rm -rf $(BUILD)
