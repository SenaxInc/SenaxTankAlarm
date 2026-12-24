# Host tests for the weather at the solar sites, which the server names in a solar panel alarm.
# Two tests:
#  - panel_weather_test.cpp: TankAlarm-112025-Server-BluesOpta/TankAlarm_PanelWeather.h, what the
#    weather forecast said for a site, kept period by period, and what of it goes into the text of
#    the site's alarm;
#  - weather_service_test.cpp: the server sketch's requests to the weather service
#    (nwsHttpsRequest()), which one is made when (servicePanelWeather()), and what of them is
#    saved. See ../README.md.
#
#   make -C tests/host/panel_weather test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # v7.4.3
#
# Builds each test twice and runs both builds: with AddressSanitizer and UndefinedBehaviorSanitizer
# at -O1, and plain at -O2. Only the plain build has -Werror: the sanitizers' instrumentation
# makes GCC warn of uninitialized members inside ArduinoJson that are not.
#
# The sketch's code stays in the sketch: ../tools/lift_from_sketch.py and
# ../ftp_transfer/lift_blocks.py (python3) lift what is named below into the build folder, and
# weather_service_test.cpp includes it from there. SERVER= takes another sketch.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
SERVER_DIR := $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta
COMMON_DIR := $(REPO_ROOT)/TankAlarm-112025-Common/src
SERVER     ?= $(SERVER_DIR)/TankAlarm-112025-Server-BluesOpta.ino
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra
CPPFLAGS  = -isystem $(ARDUINOJSON_DIR) -I$(BUILD_DIR) -I$(SERVER_DIR) -I$(COMMON_DIR)
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
            -D_GLIBCXX_ASSERTIONS -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

HEADERS := $(SERVER_DIR)/TankAlarm_PanelWeather.h $(SERVER_DIR)/NwsHttp.h \
           $(COMMON_DIR)/TankAlarm_PanelDay.h $(COMMON_DIR)/TankAlarm_Battery.h \
           $(COMMON_DIR)/TankAlarm_ChargerWatch.h $(COMMON_DIR)/TankAlarm_Solar.h

# What is lifted out of the sketch, by name. When one of these is renamed, split or moved into a
# header, the lifting stops the build and names it: these lists then follow the sketch.
DEFINES   := MAX_CLIENT_METADATA CLIENT_METADATA_CACHE_PATH TEMPERATURE_UNAVAILABLE \
             PANEL_WEATHER_ENABLED PANEL_WEATHER_START_MS PANEL_WEATHER_STEP_MS PANEL_WEATHER_QUIET_MS \
             PANEL_WEATHER_QUIET_WAIT_MS PANEL_WEATHER_EVERY_MS PANEL_WEATHER_RETRY_MS \
             PANEL_WEATHER_RETRY_MAX_MS PANEL_WEATHER_HEARD_SECONDS PANEL_WEATHER_PLACE_SECONDS \
             PANEL_WEATHER_ASK_SECONDS PANEL_WEATHER_SAME_DEGREES PANEL_WEATHER_MARK_REGISTER \
             PANEL_WEATHER_MARK NWS_USER_AGENT NWS_REQUEST_BUDGET_MS
VARIABLES := gLastWebRequestMs gFtpGuardDepth gPanelWeatherMarkSought gPanelWeatherStepMs \
             gPanelWeatherWaitMs gPanelWeatherRetryMs gPanelWeatherFirst gPanelWeatherDueMs \
             gPanelWeatherAskFailedMs NWS_GET_NETWORK NWS_GET_BAD_RESPONSE gNwsLastRequestMs \
             gClientMetadataLoaded
FUNCTIONS := transferGuardBegin transferGuardEnd findClientMetadata handleLocationResponse \
             saveClientMetadataCache fillClientMetadata loadClientMetadataCache \
             nwsLog nwsTimeLeft nwsTlsRead nwsHttpsRequest nwsHttpsGetJson panelWeatherMarkRead \
             panelWeatherMarkWrite askPanelWeather servicePanelWeather
STRUCTS   := ClientMetadata PanelClient NwsConnection NwsTlsRead

LIFT        := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFT_BLOCKS := $(SUITE_DIR)/../ftp_transfer/lift_blocks.py
DEFINED := $(BUILD_DIR)/weather_service_defines.inc
BLOCKS  := $(BUILD_DIR)/weather_service_blocks.inc
LIFTED  := $(BUILD_DIR)/weather_service_lifted.inc

TESTS    := panel_weather_test weather_service_test
PROGRAMS := $(foreach test,$(TESTS),$(BUILD_DIR)/$(test)_san $(BUILD_DIR)/$(test)_o2)

.PHONY: test all clean check-arduinojson

all: $(PROGRAMS)

test: $(PROGRAMS)
	@set -e; for program in $(PROGRAMS); do echo $$program; $$program; done

check-arduinojson:
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(DEFINED): $(SERVER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --define ,$(DEFINES))
	mv $@.part $@

$(BLOCKS): $(SERVER) $(LIFT) $(LIFT_BLOCKS) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT_BLOCKS) $(SERVER) $@.part $(addprefix --struct ,$(STRUCTS))
	mv $@.part $@

$(LIFTED): $(SERVER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --variable ,$(VARIABLES)) \
	  $(addprefix --function ,$(FUNCTIONS))
	mv $@.part $@

$(BUILD_DIR)/weather_service_test_san $(BUILD_DIR)/weather_service_test_o2: $(DEFINED) $(BLOCKS) $(LIFTED)

$(BUILD_DIR)/%_san: $(SUITE_DIR)/%.cpp $(HEADERS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $< -o $@

$(BUILD_DIR)/%_o2: $(SUITE_DIR)/%.cpp $(HEADERS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $< -o $@

clean:
	rm -rf $(BUILD_DIR)
