# Host tests for what the viewer and the server send each other: the summary that the viewer shows,
# the contacts that people keep on the viewer's page, the viewer's network profile and its "Request
# Update" (viewer_notes_test.cpp), and the viewer's contacts page as a person uses it
# (viewer_contacts_test.js).
#
#   make -C tests/host/viewer_notes test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
#        ARDUINO_HOST_DIR=/path/to/arduino-host
#
# The code under test stays in the two sketches: ../tools/lift_from_sketch.py and
# ../ftp_transfer/lift_blocks.py (python3) copy what is named below into the build folder, where the
# test includes it from, each sketch in a namespace of its own. Builds the test twice and runs both
# builds: with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and plain at -O2. VIEWER= and
# SERVER= take another sketch (another branch's, for a trial). `make page` runs the page test alone:
# it needs node (18 or later) only.
#
# The Strings are the board's own (ArduinoCore-API 1.5.2, as in panel_server, whose string_prefix.h
# has them grow on the test's memory): what a String does when it finds none is a part of the test.
# ARDUINO_HOST_DIR is the folder that holds that repository; ../README.md has the command for it.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
VIEWER    ?= $(REPO_ROOT)/TankAlarm-112025-Viewer-BluesOpta/TankAlarm-112025-Viewer-BluesOpta.ino
SERVER    ?= $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino
COMMON    := $(REPO_ROOT)/TankAlarm-112025-Common/src
FLASHSAVE := $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm_FlashSave.h
CLOCK     := $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm_LocalClock.h
BUILD_DIR ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR  ?=
ARDUINO_HOST_DIR ?=
API_DIR := $(abspath $(ARDUINO_HOST_DIR))/ArduinoCore-API/api
STRING_PREFIX := $(SUITE_DIR)/../panel_server/string_prefix.h

CXX      ?= g++
PYTHON   ?= python3
NODE     ?= node
CXXFLAGS := -std=gnu++14 -Wall -Wextra
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place.
CPPFLAGS  = -DARDUINO_OPTA -DARDUINOJSON_ENABLE_ARDUINO_STRING=1 -DARDUINO_STRING_H='"$(API_DIR)/String.h"' \
            -DFLASHSAVE_H='"$(FLASHSAVE)"' -DLOCALCLOCK_H='"$(CLOCK)"' \
            -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -I$(COMMON) -isystem $(ARDUINOJSON_DIR)
# Only the plain build uses -Werror, as in config_time: the sanitizers' instrumentation makes GCC
# warn falsely in ArduinoJson (maybe-uninitialized), which that build leaves out.
SANITIZE := -O1 -g -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all \
            -fno-omit-frame-pointer -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

# What is lifted, by name. When one of these is renamed, split or moved into a header, the lifting
# stops the build and names it: these lists then follow the sketches. A variable that joins one of
# the lists joins startViewer() or startServer() in the test, which give it its first value anew.
VIEWER_DEFINES   := VIEWER_SUMMARY_FILE VIEWER_NAME SUMMARY_LOOK_INTERVAL_MS MAX_VIEWER_CONTACTS \
                    VIEWER_NET_CONFIG_PATH MAX_HTTP_BODY_BYTES
VIEWER_STRUCTS   := ViewerConfig SensorRecord
VIEWER_VARIABLES := gSensorRecords gSensorRecordCount \
                    gSourceRefreshSeconds gSourceBaseHour gLastSummaryGeneratedEpoch \
                    gLastSummaryFetchEpoch gLastSummaryLookMs gLastSyncedEpoch gNotecardAvailable \
                    gNotecardFailureCount gLastSuccessfulNotecardComm gViewerContacts \
                    gViewerContactsSyncedEpoch gViewerContactsKnown gNetCfgStorageOk gEthernetStarted
VIEWER_FUNCTIONS := nextSummaryEpoch serviceSummaryInbox fetchViewerSummary handleViewerSummary \
                    sendSensorJson readHttpRequest wholeText viewerSendNote handleContactsGet \
                    handleContactsPost \
                    handleRequestUpdatePost loadNetConfig saveNetConfig parseIpString \
                    applyServerNetConfig
SERVER_DEFINES   := VIEWER_SUMMARY_FILE CONTACTS_NOT_KEPT CONTACTS_IN_MEMORY CONTACTS_WRITTEN \
                    CONTACTS_CONFIG_PATH MAX_HELD_OPTOUTS MAX_SMS_OPTOUT_ENTRIES \
                    MAX_EMAIL_OPTOUT_ENTRIES SMS_WELCOME_MESSAGE MAX_WELCOME_SMS_PER_SAVE \
                    MIN_SMS_ALERT_INTERVAL_SECONDS MAX_SMS_ALERTS_PER_HOUR
SERVER_STRUCTS   := SensorRecord ConfiguredSensorDisplay ServerStoreDef HeldOptOut
SERVER_VARIABLES := gSensorRecords gSensorRecordCount gContactsCache gContactsCacheValid \
                    gHeldOptOuts gHeldOptOutCount gHeldViewerContacts gHeldViewerContactsEpoch \
                    gHeldViewerContactsTried gNextViewerSummaryEpoch gLastViewerSummaryEpoch \
                    gNextDailyEmailEpoch
SERVER_FUNCTIONS := checkSmsRateLimit scheduleNextDailyEmail serviceDailyEmail scheduleNextViewerSummary \
                    viewerSummaryWithin viewerSummarySoon serviceViewerSummary \
                    publishViewerSummary contactById \
                    viewerTextOrStored viewerContactsHash handleViewerContacts handleViewerRequest \
                    handleContactsPost collectEnrolledPhones phoneDigits samePhoneNumber \
                    sameEmailAddress isRealPhoneNumber isRealEmailAddress \
                    sendWelcomeSmsForNewEnrollments storeFits readContactsConfig \
                    storeContactsConfig holdOptOut heldOptOut isSmsOptedOut editSmsOptOutList \
                    editEmailOptOutList holdViewerContacts applyHeldContactChanges
# In the shared headers.
COMMON_DEFINES   := MAX_SENSOR_RECORDS NOTEFILE_SCHEMA_VERSION VIEWER_CONTACTS_OUTBOX_FILE \
                    VIEWER_REQUEST_OUTBOX_FILE VIEWER_SUMMARY_INBOX_FILE VIEWER_SUMMARY_OUTBOX_FILE \
                    VIEWER_SUMMARY_INTERVAL_SECONDS VIEWER_SUMMARY_BASE_HOUR
CONFIG_DEFINES   := NOTECARD_FAILURE_THRESHOLD
UTILS_FUNCTIONS  := tankalarm_computeNextAlignedEpoch

LIFT          := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFT_BLOCKS   := $(SUITE_DIR)/../ftp_transfer/lift_blocks.py
COMMON_LIFTED := $(BUILD_DIR)/viewer_notes_common.inc
LIFTED        := $(COMMON_LIFTED) $(BUILD_DIR)/viewer_notes_viewer_blocks.inc \
                 $(BUILD_DIR)/viewer_notes_viewer.inc $(BUILD_DIR)/viewer_notes_server_blocks.inc \
                 $(BUILD_DIR)/viewer_notes_server.inc
SRC           := $(SUITE_DIR)/viewer_notes_test.cpp
DEPS          := $(SRC) $(LIFTED) $(SUITE_DIR)/stub/Arduino.h $(COMMON)/TankAlarm_WebAnswer.h $(FLASHSAVE) $(CLOCK)

STRING_SAN := $(BUILD_DIR)/String_san.o
STRING_O2  := $(BUILD_DIR)/String_o2.o
TEST_SAN := $(BUILD_DIR)/viewer_notes_test_san
TEST_O2  := $(BUILD_DIR)/viewer_notes_test_o2
PAGE_TEST := $(SUITE_DIR)/viewer_contacts_test.js

.PHONY: test all page clean check-libraries

all: $(TEST_SAN) $(TEST_O2)

test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)
	$(NODE) $(PAGE_TEST) $(VIEWER)

page:
	$(NODE) $(PAGE_TEST) $(VIEWER)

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

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(COMMON_LIFTED): $(COMMON)/TankAlarm_Common.h $(COMMON)/TankAlarm_Config.h $(COMMON)/TankAlarm_Utils.h \
                  $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(COMMON)/TankAlarm_Common.h $@.part $(addprefix --define ,$(COMMON_DEFINES))
	$(PYTHON) $(LIFT) $(COMMON)/TankAlarm_Config.h $@.config $(addprefix --define ,$(CONFIG_DEFINES))
	$(PYTHON) $(LIFT) $(COMMON)/TankAlarm_Utils.h $@.utils $(addprefix --function ,$(UTILS_FUNCTIONS))
	cat $@.config $@.utils >> $@.part
	rm $@.config $@.utils
	mv $@.part $@

# The structs stand behind the numbers they are sized by.
$(BUILD_DIR)/viewer_notes_viewer_blocks.inc: $(VIEWER) $(LIFT) $(LIFT_BLOCKS) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(VIEWER) $@.part $(addprefix --define ,$(VIEWER_DEFINES))
	$(PYTHON) $(LIFT_BLOCKS) $(VIEWER) $@.structs $(addprefix --struct ,$(VIEWER_STRUCTS))
	cat $@.structs >> $@.part
	rm $@.structs
	mv $@.part $@

$(BUILD_DIR)/viewer_notes_server_blocks.inc: $(SERVER) $(LIFT) $(LIFT_BLOCKS) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --define ,$(SERVER_DEFINES))
	$(PYTHON) $(LIFT_BLOCKS) $(SERVER) $@.structs $(addprefix --struct ,$(SERVER_STRUCTS))
	cat $@.structs >> $@.part
	rm $@.structs
	mv $@.part $@

$(BUILD_DIR)/viewer_notes_viewer.inc: $(VIEWER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(VIEWER) $@.part $(addprefix --variable ,$(VIEWER_VARIABLES)) \
	  $(addprefix --function ,$(VIEWER_FUNCTIONS))
	mv $@.part $@

$(BUILD_DIR)/viewer_notes_server.inc: $(SERVER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --variable ,$(SERVER_VARIABLES)) \
	  $(addprefix --function ,$(SERVER_FUNCTIONS))
	mv $@.part $@

$(TEST_SAN): $(DEPS) $(STRING_SAN) | check-libraries
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) $(STRING_SAN) -o $@

$(TEST_O2): $(DEPS) $(STRING_O2) | check-libraries
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) $(STRING_O2) -o $@

clean:
	rm -rf $(BUILD_DIR)
