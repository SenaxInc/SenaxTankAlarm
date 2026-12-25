# Host tests for the server's own clock: TankAlarm-112025-Server-BluesOpta/TankAlarm_LocalClock.h
#
#   make -C tests/host/local_clock test
#
# Builds the test twice, with ASan/UBSan at -O1 and plain at -O2, and runs both. Neither the header
# nor the test needs a library. (CI passes ARDUINOJSON_DIR to every suite; this one leaves it alone.)

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
SERVER_DIR ?= $(REPO_ROOT)/TankAlarm-112025-Server-BluesOpta
BUILD_DIR  ?= $(SUITE_DIR)/build

CXX      ?= g++
CXXFLAGS := -std=gnu++14 -Wall -Wextra
CPPFLAGS  = -I$(SERVER_DIR)
SANITIZE := -O1 -g -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all
OPTIMIZE := -O2 -Werror

SRC  := $(SUITE_DIR)/local_clock_test.cpp
DEPS := $(SRC) $(SERVER_DIR)/TankAlarm_LocalClock.h

TEST_SAN := $(BUILD_DIR)/local_clock_test_san
TEST_O2  := $(BUILD_DIR)/local_clock_test_o2

.PHONY: test all clean

all: $(TEST_SAN) $(TEST_O2)

test: $(TEST_SAN) $(TEST_O2)
	$(TEST_SAN)
	$(TEST_O2)

$(TEST_SAN): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $(CPPFLAGS) $(SRC) -o $@

$(TEST_O2): $(DEPS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OPTIMIZE) $(CPPFLAGS) $(SRC) -o $@

clean:
	rm -rf $(BUILD_DIR)
