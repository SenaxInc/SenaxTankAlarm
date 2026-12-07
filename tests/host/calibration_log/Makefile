# Host tests for the server's calibration log lines:
# TankAlarm-112025-Server-BluesOpta/TankAlarm_CalibrationLog.h
#
#   make -C tests/host/calibration_log test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # ArduinoJson v7.4.3
#
# Builds the test twice, with ASan/UBSan at -O1 and plain at -O2, and runs both. Only the plain
# build uses -Werror (the sanitizers' instrumentation causes false-positive warnings). The
# header needs no ArduinoJson; the test uses it to read a request's notes and time the way
# handleCalibrationPost() does. The test also reads the server sketch for the lines it relies on,
# and builds in the handler's own lines that take an entry's time (handler_time.awk copies them
# out of the sketch into build/handler_time.inc).

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
SERVER_DIR := $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

SERVER_SKETCH := $(SERVER_DIR)/TankAlarm-112025-Server-BluesOpta.ino

CXX      ?= g++
CXXFLAGS := -std=gnu++17 -Wall -Wextra
CPPFLAGS  = -isystem $(ARDUINOJSON_DIR) -I$(SERVER_DIR) -I$(BUILD_DIR) -DSERVER_SKETCH='"$(SERVER_SKETCH)"'
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
OPTIMIZE := -O2 -Werror

SRC  := $(SUITE_DIR)/calibration_log_test.cpp
HANDLER_TIME := $(BUILD_DIR)/handler_time.inc
DEPS := $(SRC) $(SERVER_DIR)/TankAlarm_CalibrationLog.h $(HANDLER_TIME)

TEST_SAN := $(BUILD_DIR)/calibration_log_test_san
TEST_O2  := $(BUILD_DIR)/calibration_log_test_o2

.PHONY: test all clean check-arduinojson

all: $(TEST_SAN) $(TEST_O2)

# The sketch is read when the test runs, and the handler's time lines are built in from it (the
# binaries are rebuilt when the sketch changes), so a run always checks the sketch as it is now.
test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)

check-arduinojson:
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }

$(HANDLER_TIME): $(SERVER_SKETCH) $(SUITE_DIR)/handler_time.awk
	@mkdir -p $(BUILD_DIR)
	awk -f $(SUITE_DIR)/handler_time.awk $(SERVER_SKETCH) > $@.tmp
	mv $@.tmp $@

$(TEST_SAN): $(DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
