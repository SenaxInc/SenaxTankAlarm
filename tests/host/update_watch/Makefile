# Host tests for the client's firmware update watch: a press of the USER button looks for a
# firmware update at once and then once a minute for 30 minutes, in any power state, and applies
# the first one it finds (checkUserButton(), startUpdateWatch() and runUpdateWatch() in
# TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino, with loop()'s hourly
# and daily checks). See README.md.
#
#   make -C tests/host/update_watch test
#
# The code under test stays in the sketch: ../tools/lift_from_sketch.py (python3) lifts what is
# named below into the build folder, extract.py lifts the PowerState enum and the part of loop()
# that runs the checks, and the test includes them from there. Builds the test twice and runs
# both builds: with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and plain at -O2. The
# suite needs no ArduinoJson; ARDUINOJSON_DIR is accepted (CI passes it to every suite) but unused.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
SKETCH    := $(REPO_ROOT)/TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino
CONFIG_H  := $(REPO_ROOT)/TankAlarm-112025-Common/src/TankAlarm_Config.h
SOLAR_H   := $(REPO_ROOT)/TankAlarm-112025-Common/src/TankAlarm_Solar.h
BUILD_DIR ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra -Werror
# The lifted code is found in the build folder alone (the test includes it with <>), so a copy
# left beside the test cannot be built in its place.
CPPFLAGS  = -I$(SUITE_DIR)/stub -I$(BUILD_DIR)
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
OPTIMIZE := -O2

# What is lifted, by name: from the client sketch, the solar client's inbound interval from the
# Common library's TankAlarm_Config.h, and how long a poll of the solar charger waits after a
# request without an answer from its TankAlarm_Solar.h. When one of these is renamed, split or
# moved, the lifting stops the build and names it: these lists then follow the sketch.
LIFT_DEFINES   := USER_BUTTON_DEBOUNCE_MS USER_BUTTON_SYNC_COOLDOWN_MS UPDATE_WATCH_MS \
                  UPDATE_WATCH_LOOK_MS DAILY_DFU_CHECK_INTERVAL_MS DAILY_DFU_BOOT_GRACE_MS \
                  POWER_NORMAL_SLEEP_MS POWER_ECO_SLEEP_MS POWER_LOW_SLEEP_MS POWER_CRITICAL_SLEEP_MS \
                  SERVICE_WINDOW_DURATION_MS
LIFT_VARIABLES := notecard gPowerState gNotecardAvailable gLastDfuCheckMillis \
                  gLastDailyDfuCheckMillis gDfuUpdateAvailable gDfuInProgress \
                  gUserButtonInitialized gUserButtonLastState gUserButtonChangeTime \
                  gUserButtonLastSyncTime gServiceWindowUntil gServiceWindowActive \
                  gUpdateWatchOn gUpdateWatchStart gUpdateWatchLastLook \
                  gNotecardInboundMinutes gNotecardOutboundMinutes
LIFT_FUNCTIONS := dfuKickWatchdog getPowerStateSleepMs loopSleepMs initializeUserButton checkUserButton \
                  startUpdateWatch runUpdateWatch openServiceWindow dfuRestoreHubMode
CONFIG_DEFINES := SOLAR_INBOUND_INTERVAL_MINUTES
SOLAR_DEFINES  := SOLAR_LATE_REPLY_MS

LIFT          := $(SUITE_DIR)/../tools/lift_from_sketch.py
EXTRACT       := $(SUITE_DIR)/extract.py
LIFTED        := $(BUILD_DIR)/update_watch_lifted.inc
CONFIG_LIFTED := $(BUILD_DIR)/update_watch_config.inc
SOLAR_LIFTED  := $(BUILD_DIR)/update_watch_solar.inc
ENUM          := $(BUILD_DIR)/update_watch_enum.inc
LOOP          := $(BUILD_DIR)/update_watch_loop.inc
SRC           := $(SUITE_DIR)/update_watch_test.cpp
DEPS          := $(SRC) $(LIFTED) $(CONFIG_LIFTED) $(SOLAR_LIFTED) $(ENUM) $(LOOP) \
                 $(SUITE_DIR)/stub/Arduino.h

TEST_SAN := $(BUILD_DIR)/update_watch_test_san
TEST_O2  := $(BUILD_DIR)/update_watch_test_o2

.PHONY: test all clean FORCE

all: $(TEST_SAN) $(TEST_O2)

test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(LIFTED): $(SKETCH) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SKETCH) $@.part $(addprefix --define ,$(LIFT_DEFINES)) \
	  $(addprefix --variable ,$(LIFT_VARIABLES)) $(addprefix --function ,$(LIFT_FUNCTIONS))
	mv $@.part $@

$(CONFIG_LIFTED): $(CONFIG_H) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(CONFIG_H) $@.part $(addprefix --define ,$(CONFIG_DEFINES))
	mv $@.part $@

$(SOLAR_LIFTED): $(SOLAR_H) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SOLAR_H) $@.part $(addprefix --define ,$(SOLAR_DEFINES))
	mv $@.part $@

# extract.py writes both files at once, from this one rule, each under another name first. With
# the enum's file gone (the loop's still there), the rule runs all the same: FORCE, which is never
# up to date, is then a prerequisite of it. (Not a grouped target, "&:", which GNU make has only
# from 4.3 on: macOS comes with 3.81.)
$(LOOP): $(SKETCH) $(EXTRACT) $(LIFT) $(SUITE_DIR)/Makefile $(if $(wildcard $(ENUM)),,FORCE)
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(EXTRACT) $(SKETCH) $(ENUM) $(LOOP)
$(ENUM): $(LOOP)

FORCE:

$(TEST_SAN): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
