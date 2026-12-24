# Host tests of the SunSaver MPPT's own log, as the client reads and sends it and as the server keeps
# it: TankAlarm-112025-Common/src/TankAlarm_ChargerLog.h.
#
#   make -C tests/host/charger_log test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # v7.4.3
#
# Two programs:
#   charger_log_test         the header by itself, on a simulated controller
#   charger_log_server_test  the server sketch's functions around it: the table of the logs, the request to a
#                            client, and what the site page is answered. ../tools/lift_from_sketch.py and
#                            ../ftp_transfer/lift_blocks.py (python3) lift them out of the sketch.
# The client sketch's functions around it run in ../charger_watch (charger_client_test). How a note comes
# to the server among the daily reports, the daily email's line and a client's removal are in
# ../panel_server, and the site page itself is in ../server_pages.
#
# Each is built twice and both builds are run: with AddressSanitizer and UndefinedBehaviorSanitizer at
# -O1, and plain at -O2. Only the plain builds have -Werror: the sanitizers' instrumentation makes GCC
# warn of uninitialized members inside ArduinoJson that are not. The suite is compiled as C++14, which is
# what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
COMMON_DIR := $(REPO_ROOT)/TankAlarm-112025-Common/src
SERVER     := $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra
CPPFLAGS  = -isystem $(ARDUINOJSON_DIR) -I$(COMMON_DIR) -I$(BUILD_DIR)
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
            -D_GLIBCXX_ASSERTIONS -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

# What is lifted out of the server sketch. When one of these is renamed, split or moved, the lifting
# stops the build and names it: this list then follows the sketch.
SERVER_DEFINES   := MAX_CLIENT_METADATA
SERVER_VARIABLES := CHARGER_LOG_ASK_AGAIN_SEC CHARGER_LOG_ASKED_SEC UPDATE_REQUEST_COOLDOWN_S
SERVER_FUNCTIONS := isValidClientUid stampSchemaVersion sendTelemetryRequestCommand handleTelemetryRequestPost \
                    findChargerLog findOrCreateChargerLog removeChargerLog askForChargerLog \
                    handleChargerLogNote handleChargerLogGet handleChargerLogPost
COMMON_DEFINES   := COMMAND_OUTBOX_FILE NOTEFILE_SCHEMA_VERSION

LIFT          := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFT_BLOCKS   := $(SUITE_DIR)/../ftp_transfer/lift_blocks.py
SERVER_LIFTED := $(BUILD_DIR)/charger_log_lifted.inc
SERVER_BLOCKS := $(BUILD_DIR)/charger_log_blocks.inc
COMMON_LIFTED := $(BUILD_DIR)/charger_log_common.inc

HEADERS     := $(COMMON_DIR)/TankAlarm_ChargerLog.h $(COMMON_DIR)/TankAlarm_ChargerWatch.h $(COMMON_DIR)/TankAlarm_Solar.h
LOG_SRC     := $(SUITE_DIR)/charger_log_test.cpp
LOG_DEPS    := $(LOG_SRC) $(HEADERS)
SERVER_SRC  := $(SUITE_DIR)/charger_log_server_test.cpp
SERVER_DEPS := $(SERVER_SRC) $(SERVER_LIFTED) $(SERVER_BLOCKS) $(COMMON_LIFTED) $(HEADERS) \
               $(COMMON_DIR)/TankAlarm_PanelDay.h $(SUITE_DIR)/../panel_server/failing_alloc.h

LOG_SAN    := $(BUILD_DIR)/charger_log_test_san
LOG_O2     := $(BUILD_DIR)/charger_log_test_o2
SERVER_SAN := $(BUILD_DIR)/charger_log_server_test_san
SERVER_O2  := $(BUILD_DIR)/charger_log_server_test_o2

.PHONY: test all clean check-arduinojson

all: $(LOG_SAN) $(LOG_O2) $(SERVER_SAN) $(SERVER_O2)

test: all
	$(LOG_SAN)
	$(LOG_O2)
	$(SERVER_SAN)
	$(SERVER_O2)

check-arduinojson:
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(SERVER_LIFTED): $(SERVER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --define ,$(SERVER_DEFINES)) \
	  $(addprefix --variable ,$(SERVER_VARIABLES)) $(addprefix --function ,$(SERVER_FUNCTIONS))
	mv $@.part $@

$(SERVER_BLOCKS): $(SERVER) $(LIFT_BLOCKS) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT_BLOCKS) $(SERVER) $@.part --struct ChargerLog
	mv $@.part $@

$(COMMON_LIFTED): $(COMMON_DIR)/TankAlarm_Common.h $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(COMMON_DIR)/TankAlarm_Common.h $@.part $(addprefix --define ,$(COMMON_DEFINES))
	mv $@.part $@

$(LOG_SAN): $(LOG_DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(LOG_SRC) -o $@

$(LOG_O2): $(LOG_DEPS) | check-arduinojson
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(LOG_SRC) -o $@

$(SERVER_SAN): $(SERVER_DEPS) | check-arduinojson
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SERVER_SRC) -o $@

$(SERVER_O2): $(SERVER_DEPS) | check-arduinojson
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SERVER_SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
