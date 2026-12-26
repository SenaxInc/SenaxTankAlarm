# Host tests for how the server shows digital (float switch) sensors, and for what a daily report's
# alarms do to its sensor registry (S3, C-A04 B4-B8). The viewer's card of a float is tested in
# ../viewer_dashboard.
#
#   make test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # ArduinoJson v7.4.3
#
# digital_display_test.cpp tests TankAlarm-112025-Server-BluesOpta/TankAlarm_DigitalDisplay.h and
# reads the sketch's text. daily_alarms_test.cpp runs the sketch's own code, which stays in the
# sketch: lift_daily.py copies parts of the note handlers into the build folder,
# ../tools/lift_from_sketch.py the functions, variables and #defines named below, and
# ../ftp_transfer/lift_blocks.py the structs (python3). SERVER= takes another sketch.
#
# Builds each test twice and runs both builds: with AddressSanitizer and
# UndefinedBehaviorSanitizer at -O1, and plain at -O2. Only the plain build uses
# -Werror (the sanitizers' instrumentation causes false-positive warnings). The
# language flags are the Opta core's (gnu++14, no RTTI, unsigned char).

CXX ?= g++
PYTHON ?= python3
SERVER_DIR := ../../../TankAlarm-112025-Server-BluesOpta
SERVER ?= $(SERVER_DIR)/TankAlarm-112025-Server-BluesOpta.ino
COMMON_DIR ?= ../../../TankAlarm-112025-Common/src
BUILD := build

WARNINGS := -std=gnu++14 -fno-rtti -funsigned-char -Wall -Wextra
INCLUDES = -isystem $(ARDUINOJSON_DIR) -I$(SERVER_DIR)
DEFINES = -DSERVER_SKETCH='"$(abspath $(SERVER))"'
SAN_FLAGS := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
             -D_GLIBCXX_ASSERTIONS -Wno-maybe-uninitialized
OPT_FLAGS := -O2 -Werror

SOURCES := digital_display_test.cpp
HEADERS := $(SERVER_DIR)/TankAlarm_DigitalDisplay.h

# What daily_alarms_test.cpp lifts, by name. When one of these is renamed, split or moved into a
# header, the lifting stops the build and names it: these lists then follow the sketch.
LIFTED_DEFINES   := SENSOR_REGISTRY_PATH CLIENT_METADATA_CACHE_PATH FLASH_REGISTRY_BEHIND_MAX_SECONDS \
                    SENSOR_HASH_TABLE_SIZE SENSOR_HASH_EMPTY MAX_CLIENT_METADATA \
                    STALE_CLIENT_THRESHOLD_SECONDS ORPHAN_SENSOR_PRUNE_SECONDS STALE_CLIENT_PRUNE_SECONDS \
                    STALE_TEXT_TRIES
LIFTED_VARIABLES := gSensorRecords gSensorRecordCount gSensorHashTable gSensorRegistryDirty \
                    gClientMetadata gClientMetadataCount gClientMetadataDirty gRegistrySaveGate gMetadataSaveGate \
                    gNotecardAvailable
LIFTED_STRUCTS   := SensorRecord ConfiguredSensorDisplay
LIFTED_FUNCTIONS := isValidClientUid isValidMeasurementUnit readingUnit dailyReadingEndsFault \
                    configSensorAndTriggerFor getConfiguredSensorDisplay nameFloatAlarm noteWrittenAt \
                    clientConfigAnswered clientHasTakenConfig clientHasSensorNoMore \
                    loopCurrentIsReading \
                    hashSensorKey initSensorHashTable insertSensorIntoHash rebuildSensorHashTable \
                    findSensorByHash sensorHeardEpoch upsertSensorRecord takeNoteDisplayNumber takeNoteNames \
                    saveSensorRegistry fillSensorRegistry \
                    sensorRegistryKeyHash sensorRegistryBehind flashNoteRamImageSaved \
                    deduplicateSensorRecordsLinear pruneStaleOrphanSensors \
                    staleSweepTextOut staleSweepTextOwedNoMore staleSweepTextGivenUp staleSweepTextOutNow \
                    checkStaleClients
# ... and out of the Common library's headers. TankAlarm_PanelDay.h is included as it stands.
COMMON_DEFINES   := MAX_SENSOR_RECORDS
CONFIG_DEFINES   := CURRENT_LOOP_FAULT_MA CURRENT_LOOP_OVER_RANGE_MA
LIFT        := ../tools/lift_from_sketch.py
LIFT_BLOCKS := ../ftp_transfer/lift_blocks.py
LIFT_DAILY  := lift_daily.py
STUB        := ../day_change/stub
ALARMS_SRC  := daily_alarms_test.cpp
ALARMS_INC  := $(BUILD)/daily_alarms_blocks.inc $(BUILD)/daily_alarms_lifted.inc $(BUILD)/daily_alarms_parts.inc
ALARMS_DEPS := $(ALARMS_SRC) $(ALARMS_INC) $(HEADERS) $(SERVER_DIR)/TankAlarm_SensorName.h \
               $(SERVER_DIR)/WarmTierStore.h $(SERVER_DIR)/TankAlarm_FlashSave.h $(STUB)/Arduino.h \
               $(COMMON_DIR)/TankAlarm_PanelDay.h $(COMMON_DIR)/TankAlarm_Battery.h

# (handleDaily() asks containsKey(), which ArduinoJson 7 still has and calls deprecated. The texts
# for the log are cut where they are too long, which is meant.)
ALARMS_FLAGS := -Wno-deprecated-declarations -Wno-format-truncation -I$(STUB) -I$(BUILD) -I$(COMMON_DIR)

TESTS := $(BUILD)/digital_display_test_san $(BUILD)/digital_display_test_o2 \
         $(BUILD)/daily_alarms_test_san $(BUILD)/daily_alarms_test_o2

.PHONY: test clean check-arduinojson

test: $(TESTS)
	./$(BUILD)/digital_display_test_san
	./$(BUILD)/digital_display_test_o2
	./$(BUILD)/daily_alarms_test_san
	./$(BUILD)/daily_alarms_test_o2

check-arduinojson:
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }

$(BUILD)/digital_display_test_san: $(SOURCES) $(HEADERS) | check-arduinojson
	@mkdir -p $(BUILD)
	$(CXX) $(WARNINGS) $(SAN_FLAGS) $(INCLUDES) $(DEFINES) $(SOURCES) -o $@

$(BUILD)/digital_display_test_o2: $(SOURCES) $(HEADERS) | check-arduinojson
	@mkdir -p $(BUILD)
	$(CXX) $(WARNINGS) $(OPT_FLAGS) $(INCLUDES) $(DEFINES) $(SOURCES) -o $@

# Written under another name first: a run that stops part way leaves no lifted file behind. The
# structs stand behind the numbers.
$(BUILD)/daily_alarms_blocks.inc: $(SERVER) $(COMMON_DIR)/TankAlarm_Common.h $(COMMON_DIR)/TankAlarm_Config.h \
                                  $(LIFT) $(LIFT_BLOCKS) Makefile
	@mkdir -p $(BUILD)
	$(PYTHON) $(LIFT) $(COMMON_DIR)/TankAlarm_Common.h $@.part $(addprefix --define ,$(COMMON_DEFINES))
	$(PYTHON) $(LIFT) $(COMMON_DIR)/TankAlarm_Config.h $@.config $(addprefix --define ,$(CONFIG_DEFINES))
	$(PYTHON) $(LIFT) $(SERVER) $@.defines $(addprefix --define ,$(LIFTED_DEFINES))
	$(PYTHON) $(LIFT_BLOCKS) $(SERVER) $@.structs $(addprefix --struct ,$(LIFTED_STRUCTS))
	cat $@.config $@.defines $@.structs >> $@.part
	rm $@.config $@.defines $@.structs
	mv $@.part $@

$(BUILD)/daily_alarms_lifted.inc: $(SERVER) $(LIFT) Makefile
	@mkdir -p $(BUILD)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --variable ,$(LIFTED_VARIABLES)) \
	  $(addprefix --function ,$(LIFTED_FUNCTIONS))
	mv $@.part $@

$(BUILD)/daily_alarms_parts.inc: $(SERVER) $(LIFT) $(LIFT_DAILY)
	@mkdir -p $(BUILD)
	$(PYTHON) $(LIFT_DAILY) $(SERVER) $@.part
	mv $@.part $@

$(BUILD)/daily_alarms_test_san: $(ALARMS_DEPS) | check-arduinojson
	$(CXX) $(WARNINGS) $(SAN_FLAGS) $(INCLUDES) $(ALARMS_FLAGS) $(ALARMS_SRC) -o $@

$(BUILD)/daily_alarms_test_o2: $(ALARMS_DEPS) | check-arduinojson
	$(CXX) $(WARNINGS) $(OPT_FLAGS) $(INCLUDES) $(ALARMS_FLAGS) $(ALARMS_SRC) -o $@

clean:
	rm -rf $(BUILD)
