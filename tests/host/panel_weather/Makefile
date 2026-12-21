# Host tests for TankAlarm-112025-Server-BluesOpta/TankAlarm_PanelWeather.h: what the weather
# forecast said for a solar site, kept period by period, and what of it goes into the text of the
# site's solar panel alarm.
#
#   make -C tests/host/panel_weather test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # v7.4.3
#
# Builds the test twice and runs both builds: with AddressSanitizer and UndefinedBehaviorSanitizer
# at -O1, and plain at -O2. Only the plain build has -Werror: the sanitizers' instrumentation
# makes GCC warn of uninitialized members inside ArduinoJson that are not.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
SERVER_DIR := $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta
COMMON_DIR := $(REPO_ROOT)/TankAlarm-112025-Common/src
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
CXXFLAGS := -std=gnu++14 -Wall -Wextra
CPPFLAGS  = -isystem $(ARDUINOJSON_DIR) -I$(SERVER_DIR) -I$(COMMON_DIR)
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
            -D_GLIBCXX_ASSERTIONS -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

SRC  := $(SUITE_DIR)/panel_weather_test.cpp
DEPS := $(SRC) $(SERVER_DIR)/TankAlarm_PanelWeather.h $(SERVER_DIR)/NwsHttp.h \
        $(COMMON_DIR)/TankAlarm_PanelDay.h $(COMMON_DIR)/TankAlarm_Battery.h

TEST_SAN := $(BUILD_DIR)/panel_weather_test_san
TEST_O2  := $(BUILD_DIR)/panel_weather_test_o2

.PHONY: test all clean check-arduinojson

all: $(TEST_SAN) $(TEST_O2)

test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)

check-arduinojson:
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }

$(TEST_SAN): $(DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
