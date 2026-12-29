# Host tests of what the client and the server make of the SunSaver MPPT's own registers:
# TankAlarm-112025-Common/src/TankAlarm_ChargerWatch.h.
#
#   make -C tests/host/charger_watch test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # v7.4.3
#
# Two programs:
#   charger_watch_test   the header by itself: which registers are read and when, the warning
#                        before LOAD is switched off, the faults, the daily report's block, the
#                        alarms' texts and the server's record. It holds the registers and bits of
#                        TankAlarm_Solar.h against OptaView's profile of the controller.
#   charger_client_test  the reader, TankAlarm_Solar.cpp as it is built for the Opta, and the client
#                        sketch's functions from noteChargerPoll() to publishNote(), with the sleep
#                        at the end of loop() and the power state, which
#                        ../tools/lift_from_sketch.py (python3) lifts out of the sketch, on a
#                        simulated SunSaver whose replies can be late or lost (stub/sunsaver_wire.h).
#                        stub/ has stand-ins for the little of the Arduino, RS-485 and Modbus
#                        libraries that they use; the Modbus one has no call that writes.
#
# Each is built twice and both builds are run: with AddressSanitizer and
# UndefinedBehaviorSanitizer at -O1, and plain at -O2. Only the plain builds have -Werror: the
# sanitizers' instrumentation makes GCC warn of uninitialized members inside ArduinoJson that are
# not. The suite is compiled as C++14, which is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
COMMON_DIR := $(REPO_ROOT)/TankAlarm-112025-Common/src
SKETCH     := $(REPO_ROOT)/TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino
PROFILE    := $(REPO_ROOT)/OptaView/profiles/sunsaver-mppt.json
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra
CPPFLAGS  = -isystem $(ARDUINOJSON_DIR) -I$(COMMON_DIR)
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
            -D_GLIBCXX_ASSERTIONS -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

# What is lifted out of the client sketch. When one of these is renamed, split or moved, the
# lifting stops the build and names it: this list then follows the sketch.
LIFT_DEFINES   := POWER_NORMAL_SLEEP_MS POWER_ECO_SLEEP_MS POWER_LOW_SLEEP_MS POWER_CRITICAL_SLEEP_MS \
                  POWER_ECO_ENTER_VOLTAGE POWER_LOW_ENTER_VOLTAGE POWER_CRITICAL_ENTER_VOLTAGE \
                  POWER_ECO_EXIT_VOLTAGE POWER_LOW_EXIT_VOLTAGE POWER_CRITICAL_EXIT_VOLTAGE \
                  POWER_STATE_DEBOUNCE_COUNT POWER_STATE_TRANSITION_LOG_MIN_MS POWER_STATE_PERIODIC_LOG_MS \
                  SOLAR_BAT_FAIL_DECAY_MS CHARGER_RUN_COUNT_REGISTER \
                  CHARGER_LOG_ANSWER_MS TELEMETRY_REQUEST_COOLDOWN_MS TELEMETRY_REQUESTS_PER_POLL \
                  SOLAR_ALARM_MIN_INTERVAL_MS SOLAR_ALERT_KINDS
LIFT_VARIABLES := gChargerReadMillis gChargerRun gChargerRunNumber gRunLookMillis gRunMs \
                  gChargerLogNoteTime gChargerLogAsked gChargerLogAskedMillis gLastTelemetryRequestHandledMillis \
                  gPowerState gPreviousPowerState gEffectiveBatteryVoltage gPowerStateDebounce \
                  gPowerStateAskedFor gPowerStateLastRead gPowerStateAfresh gSensorSetupOwed \
                  gBattery24VReads gBattery24VLastRead \
                  gPowerStateChangeMillis gLastPowerStateLogMillis gLastPowerStateTransitionLogMillis \
                  gSolarOnlyBatteryFailed gSolarOnlyBatFailCount gSolarOnlyBatFailLastIncrMillis \
                  gSolarOnlyStartupComplete gSolarOnlySensorsReady \
                  gSolarAlarmSent gSolarAlarmMillis gSolarCriticalTold
LIFT_FUNCTIONS := chargerBattery noteChargerPoll noteChargerStartRead sendOwedChargerAlarms sendChargerAlarm \
                  chargerRunNumber chargerRun noteChargerRun runMillis haveDeviceUid lookUpDeviceUid panelEpochAgo publishNote fillNoteRequest \
                  sendChargerLog sendChargerLogNews answerChargerLogRequest printChargerLog solarBlockInDailyReport \
                  pollForTelemetryRequests takeTelemetryRequest \
                  loopSleepMs getPowerStateSleepMs getPowerStateDescription batteryReadAnew batteryIs24V \
                  powerStateLimit changePowerState updatePowerState \
                  noteSolarAlert sendSolarAlarm

LIFT   := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFTED := $(BUILD_DIR)/charger_client_lifted.inc

HEADERS := $(COMMON_DIR)/TankAlarm_ChargerWatch.h $(COMMON_DIR)/TankAlarm_ChargerLog.h $(COMMON_DIR)/TankAlarm_Solar.h
WATCH_SRC   := $(SUITE_DIR)/charger_watch_test.cpp
WATCH_DEPS  := $(WATCH_SRC) $(HEADERS)
WATCH_FLAGS := -DPROFILE='"$(PROFILE)"' -DSOLAR_HEADER='"$(COMMON_DIR)/TankAlarm_Solar.h"'
# stub/ comes first, for its Arduino.h.
CLIENT_SRC   := $(SUITE_DIR)/charger_client_test.cpp
CLIENT_DEPS  := $(CLIENT_SRC) $(LIFTED) $(HEADERS) $(COMMON_DIR)/TankAlarm_Solar.cpp $(COMMON_DIR)/TankAlarm_Battery.h \
                $(COMMON_DIR)/TankAlarm_PanelDay.h $(SUITE_DIR)/../panel_client/failing_alloc.h \
                $(wildcard $(SUITE_DIR)/stub/*.h)
CLIENT_FLAGS := -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -DCLIENT_SKETCH='"$(SKETCH)"'

WATCH_SAN  := $(BUILD_DIR)/charger_watch_test_san
WATCH_O2   := $(BUILD_DIR)/charger_watch_test_o2
CLIENT_SAN := $(BUILD_DIR)/charger_client_test_san
CLIENT_O2  := $(BUILD_DIR)/charger_client_test_o2

.PHONY: test all clean check-arduinojson

all: $(WATCH_SAN) $(WATCH_O2) $(CLIENT_SAN) $(CLIENT_O2)

# The programs read the profile and the sketch as they run.
test: all $(PROFILE) $(SKETCH)
	$(WATCH_SAN)
	$(WATCH_O2)
	$(CLIENT_SAN)
	$(CLIENT_O2)

check-arduinojson:
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(LIFTED): $(SKETCH) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SKETCH) $@.part $(addprefix --define ,$(LIFT_DEFINES)) \
	  $(addprefix --variable ,$(LIFT_VARIABLES)) $(addprefix --function ,$(LIFT_FUNCTIONS))
	mv $@.part $@

$(WATCH_SAN): $(WATCH_DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(WATCH_FLAGS) $(WATCH_SRC) -o $@

$(WATCH_O2): $(WATCH_DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(WATCH_FLAGS) $(WATCH_SRC) -o $@

$(CLIENT_SAN): $(CLIENT_DEPS) | check-arduinojson
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CLIENT_FLAGS) $(CPPFLAGS) $(CLIENT_SRC) -o $@

$(CLIENT_O2): $(CLIENT_DEPS) | check-arduinojson
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CLIENT_FLAGS) $(CPPFLAGS) $(CLIENT_SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
