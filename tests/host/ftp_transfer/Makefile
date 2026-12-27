# Host tests for the server's FTP and FTPS file transfers: an upload that takes the file's name
# only when the server holds all of it (ftpUploadFile()), a download compared with the server's
# size (ftpDownloadFile()), a restore that looks at a file before it lets it replace the local one
# (ftpRestoredFileUsable()), folders made level by level (ftpMakeDirs()), a plain FTP session that
# ends where a reply is lost (ftpSendCommand()), the watchdog's guard and the listener's pause
# while an FTP job runs (ftpJobBegin(), ftpJobEnd()), the automatic backup's wait after a save
# (armFtpAutoBackup(), runFtpAutoBackupIfDue()), the backup once a day at its time of day
# (serviceDailyFtpBackup()), a backup that leaves the FTP server's copy of a damaged file alone
# (performFtpBackupDetailed()), and what is archived on the FTP server: a month
# (archiveMonthToFtp()) and a removed client (archiveClientToFtp()). See README.md.
#
#   make -C tests/host/ftp_transfer test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
#
# The code under test stays in the sketch: ../tools/lift_from_sketch.py (python3) lifts what is
# named below into the build folder, and the test includes it from there. Builds the test twice
# and runs both builds: with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and plain at
# -O2. SERVER= takes another sketch (another branch's, for a trial).
#
# loop() calls serviceDailyFtpBackup() and runFtpAutoBackupIfDue(), and setup() calls
# takeUpStoresStartedAnew(), which the test calls itself: loop_pins.py checks that the sketch's
# loop() and setup() make these calls.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
SERVER    ?= $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino
# The folder of WarmTierStore.h, whose rows and readings the archives are made of.
WARM_DIR  ?= $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta
# TankAlarm_ChargerWatch.h: a client's record has what is known of its solar charger.
# TankAlarm_PanelDay.h: TankAlarm_PanelWeather.h, whose record a client's entry holds too, includes it.
COMMON_DIR := $(REPO_ROOT)/TankAlarm-112025-Common/src
UTILS_H   ?= $(COMMON_DIR)/TankAlarm_Utils.h
BUILD_DIR ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place.
CPPFLAGS  = -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -I$(WARM_DIR) -I$(COMMON_DIR) -isystem $(ARDUINOJSON_DIR)
# Only the plain build uses -Werror, as in warm_store: the sanitizers' instrumentation makes GCC
# warn falsely in ArduinoJson (maybe-uninitialized), which that build leaves out.
SANITIZE := -O1 -g -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all \
            -fno-omit-frame-pointer -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

# What is lifted out of the sketch, by name. When one of these is renamed, split or moved into a
# header, the lifting stops the build and names it: these lists then follow the sketch. The
# #defines go into a file of their own, which the test includes before the sketch's structs
# (those have sizes that the #defines give). The structs and the table of the backup's files are
# lifted by this suite's lift_blocks.py: lift_from_sketch.py takes neither.
DEFINES   := FTP_PATH_DEFAULT FTP_TIMEOUT_MS FTP_MAX_FILE_BYTES FTP_UPLOAD_PART_SUFFIX \
             FTP_UPLOAD_PREV_SUFFIX FTP_REMOTE_PATH_MAX FTP_COMMAND_LINE_BYTES \
             FTP_GUARD_TICK_SECONDS FTP_GUARD_KICKS \
             FTP_SIZE_KNOWN FTP_SIZE_UNKNOWN FTP_SIZE_SESSION_LOST \
             FTP_DOWNLOAD_OK FTP_DOWNLOAD_NONE FTP_DOWNLOAD_CUT \
             FTP_BACKUP_DISABLE_WATCHDOG_KICK_DIAG FTP_BACKUP_FTPS_RECONNECT_PER_FILE_DIAG \
             FTP_BACKUP_FORCE_PLAIN_FTP_DIAG FTP_BACKUP_PER_FILE_MAX_ATTEMPTS \
             FTP_BACKUP_MAX_CONSECUTIVE_FAIL_FILES FTP_BACKUP_RETRY_BACKOFF_1_MS \
             FTP_BACKUP_RETRY_BACKOFF_2_MS FTP_BACKUP_INTER_FILE_DELAY_MS FTP_AUTO_BACKUP_DELAY_MS \
             FTP_DAILY_BACKUP_HOUR_DEFAULT FTP_DAILY_BACKUP_MINUTE_DEFAULT FTP_DAILY_BACKUP_LOOK_MS \
             FTP_BACKUP_MARKER_PATH \
             FTP_BACKUP_TEST_FORCE_ONE_RETRY FTP_BACKUP_TEST_FORCE_ONE_RETRY_TARGET \
             MAX_CLIENT_CONFIG_SNAPSHOTS CLIENT_CONFIG_SNAPSHOT_PAYLOAD_MAX CLIENT_CONFIG_CACHE_LINE_MAX \
             SERVER_CONFIG_PATH CONTACTS_CONFIG_PATH CLIENT_CONFIG_CACHE_PATH CALIBRATION_LOG_PATH \
             SENSOR_REGISTRY_PATH CLIENT_METADATA_CACHE_PATH PANEL_ESTIMATES_PATH \
             MAX_CLIENT_METADATA TEMPERATURE_UNAVAILABLE SENSOR_HASH_TABLE_SIZE SENSOR_HASH_EMPTY \
             PANEL_WEATHER_SAME_DEGREES \
             MAX_SMS_OPTOUT_ENTRIES MAX_EMAIL_OPTOUT_ENTRIES \
             CONTACTS_NOT_KEPT CONTACTS_IN_MEMORY CONTACTS_WRITTEN STORE_RETRY_INTERVAL_MS \
             MAX_ALARM_LOG_ENTRIES MAX_HOURLY_HISTORY_PER_SENSOR MAX_HISTORY_SENSORS MIN_ARCHIVE_AGE_SECONDS
VARIABLES := gFtpFileBuffer gFtpStoreNotTaken gFtpGuardKicksLeft gFtpGuardDepth gFtpGuardTicking \
             gBackupInProgress gClientConfigs gClientConfigCount gPanelEstimatesRestored \
             gPendingFtpBackup gPendingFtpBackupSinceMs \
             gDailyFtpBackupSeenEpoch gDailyFtpBackupLookMs gPendingFtpBackupIsDaily gFtpBackupSinceDailyLook \
             gFtpBackupMarkerOff \
             gFtpBackupUnattended gStoresStartedAnew \
             gStoreNoMemory gStoreRetryMillis gStoreRetried \
             gContactsCache gContactsCacheValid gSensorRecords gSensorRecordCount gSensorHashTable \
             gSensorRegistryDirty gClientMetadata gClientMetadataCount gClientMetadataDirty \
             gClientMetadataLoaded \
             gHistorySettingsLastHash gLastDailyRollupDate \
             alarmLog alarmLogCount alarmLogWriteIndex gSensorHistory gSensorHistoryCount
FUNCTIONS := safeSleep \
             ftpReadResponse ftpSendCommand ftpConnectAndLogin ftpEnterPassive ftpSafeUid buildRemoteBaseDir \
             buildRemotePath clientConfigRemotePath ftpMakeDir ftpStoreBuffer ftpRetrieveBuffer ftpQuit \
             ftpGuardKickWatchdog ftpGuardTick serviceTransferWatchdog ftpGuardTickerRun ftpGuardStart \
             ftpGuardStop transferGuardBegin transferGuardEnd ftpJobBegin ftpJobEnd \
             writeFtpBackupMarker \
             ftpsProgressKick ftpsErrorName ftpsSessionLikelyDead ftpsAppendDiagnostics \
             ftpsConnectAndLogin ftpsStoreBuffer ftpsRetrieveBuffer ftpsQuit \
             ftpRemoteSessionLost ftpRemoteStore ftpRemoteStoreNotTaken ftpRemoteRetrieve \
             ftpParseSizeReply ftpRemoteSize ftpRemoteRename ftpRemoteDelete ftpRemoteMakeDir \
             ftpMakeDirs ftpPathWithSuffix ftpUploadPartPath ftpPutUploadInPlace ftpUploadFile \
             ftpDownloadFile ftpIsWholeJson ftpIsOneLineField ftpRestoredFileUsable \
             findClientConfigSnapshot formatClientConfigLine ftpBackupClientConfigs \
             isValidClientUid \
             phoneDigits samePhoneNumber sameEmailAddress editSmsOptOutList editEmailOptOutList \
             readRestoredText putRestoredText writeRestoredFile takeRestoredFile \
             loadStoreJson storeUsable \
             readContactsConfig storeContactsConfig keepOptOuts restoreContacts \
             fnv1a32 populateHistorySettingsJson applyHistorySettingsFromJson \
             saveHistorySettings loadHistorySettings restoreHistorySettings \
             hashSensorKey initSensorHashTable insertSensorIntoHash rebuildSensorHashTable \
             findSensorByHash sensorHeardEpoch upsertSensorRecord saveSensorRegistry fillSensorRegistry \
             loadSensorRegistry \
             restoreSensorRegistry \
             findClientMetadata findOrCreateClientMetadata saveClientMetadataCache fillClientMetadata \
             loadClientMetadataCache \
             takeLaterClientMetadata restoreClientMetadata panelSiteName noteClientSignal \
             ftpRestoreClientConfigs storeOfBackupFile takeUpStoresStartedAnew settleStoresStartedAnew \
             performFtpBackupDetailed performFtpRestoreDetailed \
             armFtpAutoBackup ftpAutoBackupDue serviceDailyFtpBackup noteFtpAutoBackupResult \
             runFtpAutoBackupIfDue \
             warmBuildSeries addMonthSensors archiveMonthToFtp archiveClientToFtp
# ... and out of the Common library's TankAlarm_Utils.h, which itself needs Arduino.
UTILS_FUNCTIONS := tankalarm_signalIsWeak

STRUCTS   := ClientConfigSnapshot FtpSession FtpResult BackupFileEntry SensorRecord ClientMetadata HistorySettings \
             AlarmLogEntry SensorHourlyHistory
TABLES    := kBackupFiles
# After the table, which it does not need: it calls ftpJobBegin() and ftpJobEnd().
STRUCTS_AFTER := FtpJobScope

LIFT        := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFT_BLOCKS := $(SUITE_DIR)/lift_blocks.py
DEFINED := $(BUILD_DIR)/ftp_transfer_defines.inc
BLOCKS  := $(BUILD_DIR)/ftp_transfer_blocks.inc
LIFTED  := $(BUILD_DIR)/ftp_transfer_lifted.inc
UTILS   := $(BUILD_DIR)/ftp_transfer_utils.inc
SRC     := $(SUITE_DIR)/ftp_transfer_test.cpp
DEPS    := $(SRC) $(DEFINED) $(BLOCKS) $(LIFTED) $(UTILS) $(SUITE_DIR)/stub/Arduino.h $(SUITE_DIR)/stub/FtpsErrors.h \
           $(WARM_DIR)/WarmTierStore.h $(COMMON_DIR)/TankAlarm_ChargerWatch.h $(COMMON_DIR)/TankAlarm_Solar.h \
           $(WARM_DIR)/TankAlarm_PanelWeather.h $(WARM_DIR)/NwsHttp.h $(COMMON_DIR)/TankAlarm_PanelDay.h \
           $(WARM_DIR)/TankAlarm_LocalClock.h

PINS     := $(BUILD_DIR)/ftp_transfer_loop_pins.stamp
TEST_SAN := $(BUILD_DIR)/ftp_transfer_test_san
TEST_O2  := $(BUILD_DIR)/ftp_transfer_test_o2

.PHONY: test all clean

all: $(PINS) $(TEST_SAN) $(TEST_O2)

test: $(PINS) $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)

# The stamp is written only when every check holds: a sketch whose loop() or setup() no longer
# makes its calls stops the build until it does again.
$(PINS): $(SERVER) $(SUITE_DIR)/loop_pins.py $(LIFT)
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(SUITE_DIR)/loop_pins.py $(SERVER) $@

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(DEFINED): $(SERVER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --define ,$(DEFINES))
	mv $@.part $@

$(BLOCKS): $(SERVER) $(LIFT) $(LIFT_BLOCKS) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT_BLOCKS) $(SERVER) $@.part $(addprefix --struct ,$(STRUCTS)) \
	  $(addprefix --table ,$(TABLES)) $(addprefix --struct ,$(STRUCTS_AFTER))
	mv $@.part $@

$(LIFTED): $(SERVER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --variable ,$(VARIABLES)) \
	  $(addprefix --function ,$(FUNCTIONS))
	mv $@.part $@

$(UTILS): $(UTILS_H) $(LIFT) $(SUITE_DIR)/Makefile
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
