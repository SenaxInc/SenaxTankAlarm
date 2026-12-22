# Host tests for the sketch that prepares a client for updates over the air:
# TankAlarm-112025-KeyProvisioning/TankAlarm-112025-KeyProvisioning.ino
#
#   make -C tests/host/key_provisioning test
#
# The whole sketch is built, with stand-ins for its four libraries (stub/). The internal flash is
# memory at its real address, 0x08000000, which needs Linux. Built twice, with ASan/UBSan at -O1
# and plain at -O2. No ArduinoJson is needed; ARDUINOJSON_DIR is accepted (CI passes it to every
# suite) but unused.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
SKETCH_DIR := $(REPO_ROOT)/TankAlarm-112025-KeyProvisioning
SKETCH     ?= $(SKETCH_DIR)/TankAlarm-112025-KeyProvisioning.ino
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR ?=

CXX      ?= g++
CXXFLAGS := -std=gnu++17 -Wall -Wextra -Werror
CPPFLAGS := -I$(SUITE_DIR)/stub -I$(SKETCH_DIR) -DCORE_CM7 -DSKETCH='"$(SKETCH)"'
SANITIZE := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
OPTIMIZE := -O2

SRC      := $(SUITE_DIR)/key_provisioning_test.cpp
DEPS     := $(SRC) $(SKETCH) $(wildcard $(SKETCH_DIR)/*.h) $(wildcard $(SUITE_DIR)/stub/*.h)
TEST_SAN := $(BUILD_DIR)/key_provisioning_test_san
TEST_O2  := $(BUILD_DIR)/key_provisioning_test_o2

.PHONY: all test clean

all: $(TEST_SAN) $(TEST_O2)

test: all
	$(TEST_SAN) $(BUILD_DIR)/disk_san
	$(TEST_O2) $(BUILD_DIR)/disk_o2

$(TEST_SAN): $(DEPS) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

clean:
	rm -rf $(BUILD_DIR)
