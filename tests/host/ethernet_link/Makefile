# Host tests for the server's Ethernet start and link watch, ethernetBegin(), initializeEthernet()
# and serviceEthernetLink() in
# TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino: a server whose network
# is away stays up, and a server whose link has not come up since its start restarts for it a few
# times and then comes to rest.
# And for the hardware (MAC) address that a start prints, ethernetHardwareAddress() in that sketch
# and in TankAlarm-112025-Viewer-BluesOpta/TankAlarm-112025-Viewer-BluesOpta.ino.
# And for the viewer's network address in that sketch, initializeEthernet(), beginEthernet() and
# serviceEthernet(): the router's, or the fallback address for as long as the router gives none.
# See README.md.
#
#   make -C tests/host/ethernet_link test
#
# The code under test stays in the sketch: ../tools/lift_from_sketch.py (python3) lifts what is
# named below into the build folder, and the test includes it from there. Builds the test twice
# and runs both builds: with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and plain at
# -O2. The suite needs no ArduinoJson; ARDUINOJSON_DIR is accepted (CI passes it to every suite)
# but unused.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
SKETCH    := $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino
VIEWER    := $(REPO_ROOT)/TankAlarm-112025-Viewer-BluesOpta/TankAlarm-112025-Viewer-BluesOpta.ino
COMMON_H  := $(REPO_ROOT)/TankAlarm-112025-Common/src/TankAlarm_Common.h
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

# What is lifted, by name: from the server sketch, and the watchdog's timeout from the Common
# library's TankAlarm_Common.h. When one of these is renamed, split or moved, the lifting stops
# the build and names it: these lists then follow the sketch. A variable that joins the list
# joins startRam() in the test as well, which gives each start of the server its values anew.
LIFT_DEFINES   := ETH_BEGIN_WAIT_MS ETH_BEGIN_POLL_MS ETH_START_ATTEMPTS ETH_RELINK_GRACE_MS \
                  ETH_RECOVER_INTERVAL_MS ETH_RECOVER_MAX_ATTEMPTS ETH_RECOVER_BOOT_GRACE_MS \
                  ETH_NO_LINK_RESTART_MS ETH_NO_LINK_RESTARTS ETH_RESTART_MARK_REGISTER \
                  ETH_RESTART_MARK_VALUE ETH_RESTART_MARK_COUNT_MASK
LIFT_VARIABLES := gLastLinkCheckMillis gLastLinkState gLinkDownSinceMs gEthRecoverAttempts \
                  gEverLinkedThisBoot gLastEthRecoverMs gEthRestartMarkTaken gEthRestartsBefore \
                  gNoLinkRestartSettled
LIFT_FUNCTIONS := dfuKickWatchdog safeSleep ethRestartMarkRead ethRestartMarkWrite ethRestartMarkTake \
                  ethernetBegin ethernetHardwareAddress initializeEthernet serviceEthernetLink
COMMON_DEFINES := WATCHDOG_TIMEOUT_SECONDS
# From the viewer sketch: its network address. (The test includes these in a namespace of their
# own: some of the names are the server's too.) A variable that joins the list joins the test's
# viewer::startRam().
VIEWER_DEFINES   := ETH_START_WAIT_MS ETH_POLL_MS ETH_LOOK_INTERVAL_MS ETH_ROUTER_PATIENCE_MS \
                    ETH_FALLBACK_LOOK_MS ETH_ROUTER_RETRY_MS ETH_ROUTER_RETRY_MAX_MS ETH_ROUTER_TRY_MS \
                    ETH_HARDWARE_RETRY_MS ETH_HARDWARE_RETRY_MAX_MS
VIEWER_VARIABLES := gEthernetAddress gEthernetAskedMs gRouterPatienceMs gRouterRetryMs \
                    gHardwareRetryMs gLastEthernetLookMs gEthernetTold
VIEWER_FUNCTIONS := dfuKickWatchdog ethernetHardwareAddress ethernetHasAddress ethernetInterfaceMade \
                    askForAddress beginEthernet printEthernetAddress initializeEthernet serviceEthernet

LIFT          := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFTED        := $(BUILD_DIR)/ethernet_link_lifted.inc
COMMON_LIFTED := $(BUILD_DIR)/ethernet_link_common.inc
VIEWER_LIFTED := $(BUILD_DIR)/ethernet_link_viewer_lifted.inc
SRC           := $(SUITE_DIR)/ethernet_link_test.cpp
DEPS          := $(SRC) $(LIFTED) $(COMMON_LIFTED) $(VIEWER_LIFTED) $(SUITE_DIR)/stub/Arduino.h

TEST_SAN := $(BUILD_DIR)/ethernet_link_test_san
TEST_O2  := $(BUILD_DIR)/ethernet_link_test_o2

.PHONY: test all clean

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

$(VIEWER_LIFTED): $(VIEWER) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(VIEWER) $@.part $(addprefix --define ,$(VIEWER_DEFINES)) \
	  $(addprefix --variable ,$(VIEWER_VARIABLES)) $(addprefix --function ,$(VIEWER_FUNCTIONS))
	mv $@.part $@

$(COMMON_LIFTED): $(COMMON_H) $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(COMMON_H) $@.part $(addprefix --define ,$(COMMON_DEFINES))
	mv $@.part $@

$(TEST_SAN): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
