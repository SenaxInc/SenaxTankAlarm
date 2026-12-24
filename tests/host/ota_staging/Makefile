# Host tests for a client's update over the air, from the Notecard to the restart and what the
# client makes of it afterwards: TankAlarm-112025-Common/src/TankAlarm_DFU.h, built as the client
# is, with TANKALARM_DFU_MCUBOOT.
#
#   make -C tests/host/ota_staging test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
#
# Builds the test twice and runs both builds: with AddressSanitizer and
# UndefinedBehaviorSanitizer at -O1, and plain at -O2. COMMON= takes another copy of the shared
# library's src folder.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT := $(abspath $(SUITE_DIR)/../../..)
COMMON    ?= $(REPO_ROOT)/TankAlarm-112025-Common/src
BUILD_DIR ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS := -std=gnu++14 -Wall -Wextra -Wno-format-truncation
CPPFLAGS  = -DARDUINO_OPTA -DTANKALARM_DFU_MCUBOOT -I$(SUITE_DIR)/stub -I$(BUILD_DIR) -I$(COMMON) \
            -isystem $(ARDUINOJSON_DIR)
# Only the plain build uses -Werror, as in config_time: the sanitizers' instrumentation makes GCC
# warn falsely in ArduinoJson (maybe-uninitialized), which that build leaves out. A version number
# of eleven digits in a file's name is cut, and is meant to be.
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
            -fno-omit-frame-pointer -Wno-maybe-uninitialized
OPTIMIZE := -O2 -Werror

LIFT   := $(SUITE_DIR)/../tools/lift_from_sketch.py
LIFTED := $(BUILD_DIR)/ota_staging_common.inc
SRC    := $(SUITE_DIR)/ota_staging_test.cpp
DEPS   := $(SRC) $(LIFTED) $(COMMON)/TankAlarm_DFU.h $(COMMON)/TankAlarm_MCUbootConfig.h \
          $(wildcard $(SUITE_DIR)/stub/*.h) $(wildcard $(SUITE_DIR)/stub/bootutil/*.h)

TEST_SAN := $(BUILD_DIR)/ota_staging_test_san
TEST_O2  := $(BUILD_DIR)/ota_staging_test_o2

.PHONY: test all clean

all: $(TEST_SAN) $(TEST_O2)

test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN) $(BUILD_DIR)/disk_san
	$(TEST_O2) $(BUILD_DIR)/disk_o2

$(LIFTED): $(COMMON)/TankAlarm_Common.h $(LIFT) $(SUITE_DIR)/Makefile
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) $(LIFT) $(COMMON)/TankAlarm_Common.h $@.part --define TANKALARM_ROLE_CLIENT \
	  --define TANKALARM_ROLE_SERVER --define TANKALARM_ROLE_VIEWER --function tankalarm_roleToken
	mv $@.part $@

$(TEST_SAN): $(DEPS)
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS)
	@[ -f "$(ARDUINOJSON_DIR)/ArduinoJson.h" ] || { echo "Set ARDUINOJSON_DIR to the src folder of ArduinoJson v7.4.3"; exit 1; }
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
