# Host tests for the length of the Notecard's sessions on the server and the viewer, which brings
# a Notecard that uses WiFi back to WiFi after an outage: TankAlarm_NotecardSession.h in the Common
# library, and serviceNotecardSession() in TankAlarm-112025-Server-BluesOpta.ino and in
# TankAlarm-112025-Viewer-BluesOpta.ino. See README.md.
#
#   make -C tests/host/notecard_session test
#
# The header is compiled as it stands, on a stand-in for the Notecard library (stub/Notecard.h).
# The two functions stay in their sketches: ../tools/lift_from_sketch.py (python3) lifts what is
# named below into the build folder, and the test includes it from there. sketch_pins.py checks
# what the test cannot see: that each sketch's loop() makes the call, and that the server's
# initializeNotecard() starts the question over. Builds the test four times and runs each build:
# with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, plain at -O2, plain at -O2 as a
# build that names another length (60 minutes), and with the sanitizers as a build that switches
# the length off (0 minutes). Builds with a length under the Notecard's 15 minutes (1 and 14)
# have to be refused by the header. The suite needs no ArduinoJson; ARDUINOJSON_DIR is accepted
# (CI passes it to every suite) but unused.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
SERVER    := $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino
VIEWER    := $(REPO_ROOT)/TankAlarm-112025-Viewer-BluesOpta/TankAlarm-112025-Viewer-BluesOpta.ino
COMMON    ?= $(REPO_ROOT)/TankAlarm-112025-Common/src
HEADER    := $(COMMON)/TankAlarm_NotecardSession.h
BUILD_DIR ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra -Werror
# The stand-ins come first; the lifted code is found in the build folder alone (the test includes
# it with <>), so a copy left beside the test cannot be built in its place.
CPPFLAGS  = -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -I$(COMMON)
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
OPTIMIZE := -O2
# The length that a build gives where it names none, and the one that the third build names.
DEFAULT_MINUTES := 240
OTHER_MINUTES   := 60

# What is lifted from each sketch, by name. When one of these is renamed, split or moved, the
# lifting stops the build and names it: these lists then follow the sketches.
LIFT_VARIABLES := gNotecardAvailable gNotecardSession
LIFT_FUNCTIONS := serviceNotecardSession

LIFT          := $(SUITE_DIR)/../tools/lift_from_sketch.py
SERVER_LIFTED := $(BUILD_DIR)/notecard_session_server.inc
VIEWER_LIFTED := $(BUILD_DIR)/notecard_session_viewer.inc
PINS          := $(BUILD_DIR)/sketch_pins.ok
TOO_SHORT     := $(BUILD_DIR)/too_short.ok
SRC           := $(SUITE_DIR)/notecard_session_test.cpp
DEPS          := $(SRC) $(HEADER) $(SERVER_LIFTED) $(VIEWER_LIFTED) $(SUITE_DIR)/stub/Arduino.h \
                 $(SUITE_DIR)/stub/Notecard.h

TEST_SAN   := $(BUILD_DIR)/notecard_session_test_san
TEST_O2    := $(BUILD_DIR)/notecard_session_test_o2
TEST_OTHER := $(BUILD_DIR)/notecard_session_test_other
TEST_OFF   := $(BUILD_DIR)/notecard_session_test_off

.PHONY: test all clean

all: $(PINS) $(TOO_SHORT) $(TEST_SAN) $(TEST_O2) $(TEST_OTHER) $(TEST_OFF)

test: $(PINS) $(TOO_SHORT) $(TEST_SAN) $(TEST_O2) $(TEST_OTHER) $(TEST_OFF)
	$(TEST_SAN)
	$(TEST_O2)
	$(TEST_OTHER)
	$(TEST_OFF)

# The stamp is written only when every check holds: a sketch that no longer makes one of the calls
# stops the build until it does again.
$(PINS): $(SERVER) $(VIEWER) $(SUITE_DIR)/sketch_pins.py $(LIFT)
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(SUITE_DIR)/sketch_pins.py $(SERVER) $(VIEWER) $@

# Written under another name first: a run that stops part way leaves no lifted file behind.
$(SERVER_LIFTED): $(SERVER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(SERVER) $@.part $(addprefix --variable ,$(LIFT_VARIABLES)) \
	  $(addprefix --function ,$(LIFT_FUNCTIONS))
	mv $@.part $@

$(VIEWER_LIFTED): $(VIEWER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(VIEWER) $@.part $(addprefix --variable ,$(LIFT_VARIABLES)) \
	  $(addprefix --function ,$(LIFT_FUNCTIONS))
	mv $@.part $@

$(TEST_SAN): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) -DEXPECT_MINUTES=$(DEFAULT_MINUTES) $(SRC) -o $@

$(TEST_O2): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) -DEXPECT_MINUTES=$(DEFAULT_MINUTES) $(SRC) -o $@

$(TEST_OTHER): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) -DTANKALARM_WIFI_SESSION_MINUTES=$(OTHER_MINUTES) \
	  -DEXPECT_MINUTES=$(OTHER_MINUTES) $(SRC) -o $@

# A build that names 0 minutes switches the length off: the Notecard is asked nothing.
$(TEST_OFF): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) -DTANKALARM_WIFI_SESSION_MINUTES=0 -DEXPECT_MINUTES=0 \
	  $(SRC) -o $@

# The Notecard takes no session length under 15 minutes: a build that names 1 or 14 is refused,
# and the compiler's words say why. Refused for any other reason, the stamp is not written.
$(TOO_SHORT): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	@for minutes in 1 14; do \
	  if $(CXX) $(CXXFLAGS) $(CPPFLAGS) -DTANKALARM_WIFI_SESSION_MINUTES=$$minutes \
	      -DEXPECT_MINUTES=$$minutes -fsyntax-only $(SRC) 2> $@.log; then \
	    echo "notecard_session: a build that names $$minutes for the session length was built, and the header has to refuse it"; \
	    exit 1; \
	  fi; \
	  if ! grep -q "no session length under 15 minutes" $@.log; then \
	    cat $@.log; \
	    echo "notecard_session: a build that names $$minutes for the session length was refused, but not by the header's check"; \
	    exit 1; \
	  fi; \
	  echo "a build that names $$minutes for the session length is refused by the header"; \
	done
	@touch $@

clean:
	rm -rf $(BUILD_DIR)
