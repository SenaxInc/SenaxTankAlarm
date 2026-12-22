# Host tests for the Viewer daily report value and status lines:
# TankAlarm-112025-Viewer-BluesOpta/TankAlarm_ViewerPrint.h
# and for the print job itself, sendDailyPrintJob() with what loop() and the connect do around it,
# in TankAlarm-112025-Viewer-BluesOpta/TankAlarm-112025-Viewer-BluesOpta.ino (print_job_test.cpp).
#
#   make -C tests/host/viewer_print test
#
# Builds the tests twice, with ASan/UBSan at -O1 and plain at -O2, and runs both. Then
# parity_test.js (node 18 or later) checks the header against the dashboard's own
# formatters in VIEWER_DASHBOARD_HTML through parity_driver. The print job is lifted out of the
# sketch by name (../tools/lift_from_sketch.py and ../ftp_transfer/lift_blocks.py, python3) when the
# suite is built. None of it needs ArduinoJson; ARDUINOJSON_DIR is accepted (CI passes it to every
# suite) but unused.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
VIEWER_DIR := $(REPO_ROOT)/TankAlarm-112025-Viewer-BluesOpta
VIEWER     ?= $(VIEWER_DIR)/TankAlarm-112025-Viewer-BluesOpta.ino
COMMON     := $(REPO_ROOT)/TankAlarm-112025-Common/src
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
NODE     ?= node
CXXFLAGS := -std=gnu++17 -Wall -Wextra -Werror
CPPFLAGS := -I$(VIEWER_DIR)
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
OPTIMIZE := -O2

SRC  := $(SUITE_DIR)/viewer_print_test.cpp
DEPS := $(SRC) $(VIEWER_DIR)/TankAlarm_ViewerPrint.h
PARITY_SRC := $(SUITE_DIR)/parity_driver.cpp

TEST_SAN := $(BUILD_DIR)/viewer_print_test_san
TEST_O2  := $(BUILD_DIR)/viewer_print_test_o2
PARITY   := $(BUILD_DIR)/parity_driver

# What the print job's test lifts out of the sketch, and out of the shared header. A variable that
# joins the list joins start() in the test.
JOB_DEFINES    := PRINT_RETRY_INTERVAL_MS PRINT_GUARD_TICK_SECONDS PRINT_GUARD_KICKS
JOB_STRUCTS    := ViewerConfig SensorRecord
JOB_VARIABLES  := gSensorRecords gSensorRecordCount gLastPrintDay gLastPrintAttemptDay \
                  gLastPrintAttemptMs gPrintGuardKicksLeft
JOB_FUNCTIONS  := dfuKickWatchdog safeSleep epochToDateStr checkDailyPrint printGuardTick \
                  connectPrinter sendDailyPrintJob
COMMON_DEFINES := FIRMWARE_VERSION MAX_SENSOR_RECORDS WATCHDOG_TIMEOUT_SECONDS

LIFT        := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFT_BLOCKS := $(SUITE_DIR)/../ftp_transfer/lift_blocks.py
JOB_LIFTED  := $(BUILD_DIR)/print_job_lifted.inc
JOB_BLOCKS  := $(BUILD_DIR)/print_job_blocks.inc
JOB_COMMON  := $(BUILD_DIR)/print_job_common.inc
JOB_SRC     := $(SUITE_DIR)/print_job_test.cpp
JOB_DEPS    := $(JOB_SRC) $(JOB_LIFTED) $(JOB_BLOCKS) $(JOB_COMMON) \
               $(VIEWER_DIR)/TankAlarm_ViewerPrint.h $(COMMON)/TankAlarm_WebAnswer.h
# GCC cannot know that a year has four digits (epochToDateStr()).
JOB_CPPFLAGS := -I$(BUILD_DIR) -I$(COMMON) -I$(SUITE_DIR)/../web_answer/stub -Wno-format-truncation
JOB_SAN     := $(BUILD_DIR)/print_job_test_san
JOB_O2      := $(BUILD_DIR)/print_job_test_o2

.PHONY: test all clean

all: $(TEST_SAN) $(TEST_O2) $(JOB_SAN) $(JOB_O2) $(PARITY)

test: $(TEST_SAN) $(TEST_O2) $(JOB_SAN) $(JOB_O2) $(PARITY)
	$(TEST_SAN)
	$(TEST_O2)
	$(JOB_SAN)
	$(JOB_O2)
	$(NODE) $(SUITE_DIR)/parity_test.js $(PARITY)

$(TEST_SAN): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(JOB_LIFTED): $(VIEWER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(VIEWER) $@.part $(addprefix --define ,$(JOB_DEFINES)) \
	  $(addprefix --variable ,$(JOB_VARIABLES)) $(addprefix --function ,$(JOB_FUNCTIONS))
	mv $@.part $@

$(JOB_BLOCKS): $(VIEWER) $(LIFT) $(LIFT_BLOCKS) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT_BLOCKS) $(VIEWER) $@.part $(addprefix --struct ,$(JOB_STRUCTS) PrinterText)
	mv $@.part $@

$(JOB_COMMON): $(COMMON)/TankAlarm_Common.h $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(COMMON)/TankAlarm_Common.h $@.part $(addprefix --define ,$(COMMON_DEFINES))
	mv $@.part $@

$(JOB_SAN): $(JOB_DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(JOB_CPPFLAGS) $(JOB_SRC) -o $@

$(JOB_O2): $(JOB_DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(JOB_CPPFLAGS) $(JOB_SRC) -o $@

$(PARITY): $(PARITY_SRC) $(VIEWER_DIR)/TankAlarm_ViewerPrint.h
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(PARITY_SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
