# Host tests for the RS-485 side of the TankAlarm client's solar charger code,
# TankAlarm-112025-Common/src/TankAlarm_Solar.cpp: the port (the time limit on a request, the wait
# for a quiet line before a request of charger programming, and how a request that failed is told
# apart as refused, unanswered or not sent) and the manager (when a poll is due, the charger
# check, and charger programming's turn, with whole runs onto a simulated SunSaver MPPT).
#
#   make test ARDUINO_HOST_DIR=/path/to/arduino-host
#
# The file is built as the Opta builds it, and so are the libraries it talks through, which run
# here unchanged over a fake serial line and clock. ARDUINO_HOST_DIR is a folder that holds them,
# each at the release the suite is pinned to:
#
#   git clone --depth 1 --branch 1.5.2 https://github.com/arduino/ArduinoCore-API.git
#   git clone --depth 1 --branch 1.1.1 https://github.com/arduino-libraries/ArduinoRS485.git
#   git clone --depth 1 --branch 1.0.9 https://github.com/arduino-libraries/ArduinoModbus.git
#
# Builds the test four times and runs each build: with charger programming built in
# (TANKALARM_SUNSAVER_PROGRAMMING=1) and without it (0, the firmware's default), each with
# AddressSanitizer and UndefinedBehaviorSanitizer at -O1 and plain at -O2. The plain builds
# compile the test and the code under test with -Werror (see ../optaview/Makefile for why only
# they have it); the libraries are compiled as they come, without warnings. The suite needs no
# ArduinoJson; ARDUINOJSON_DIR is accepted (CI passes it to every suite) but unused.
#
# The libraries are compiled once for each kind of build and kept in the build folder, and a later
# run builds only what is out of date. They are built again when a file of theirs, a stub they
# are compiled against or this Makefile is newer than they are, and when the commands that build
# them or the files they are built from are not the ones they were built with (another
# ARDUINO_HOST_DIR or compiler on the command line, a file of theirs that is gone). A test is
# built again after the libraries, and when a file it includes is newer than it is: the compiler
# lists those files as it builds the test.
#
# The suite is compiled as C++14 because that is what the Opta's toolchain speaks.

# Paths are resolved from this Makefile's location, so the suite runs from any directory.
SUITE_DIR  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_ROOT  := $(abspath $(SUITE_DIR)/../../..)
COMMON_DIR := $(REPO_ROOT)/TankAlarm-112025-Common/src
# The simulated SunSaver MPPT of the OptaView suite, and the header of OptaView it is written on.
SIM_DIR      := $(REPO_ROOT)/tests/host/optaview
OPTAVIEW_DIR := $(REPO_ROOT)/OptaView
BUILD_DIR  ?= $(SUITE_DIR)/build

ARDUINOJSON_DIR  ?=
ARDUINO_HOST_DIR ?=
HOST_DIR   := $(abspath $(ARDUINO_HOST_DIR))
API_DIR    := $(HOST_DIR)/ArduinoCore-API
RS485_DIR  := $(HOST_DIR)/ArduinoRS485
MODBUS_DIR := $(HOST_DIR)/ArduinoModbus

CC  ?= cc
CXX ?= g++

# The board, as arduino-cli names it for the Opta, and HOST, which ArduinoCore-API asks for when
# it is built on a PC.
DEFINES  := -DARDUINO=10607 -DARDUINO_OPTA -DARDUINO_ARCH_MBED_OPTA -DARDUINO_ARCH_MBED -DHOST
# The libraries' headers are system headers to the test: their warnings are not this suite's.
INCLUDES  = -I$(SUITE_DIR)/stub -I$(COMMON_DIR) -I$(SIM_DIR) -I$(OPTAVIEW_DIR) \
            -isystem $(API_DIR) -isystem $(API_DIR)/api/deprecated \
            -isystem $(RS485_DIR)/src -isystem $(MODBUS_DIR)/src -isystem $(MODBUS_DIR)/src/libmodbus
WARNINGS := -Wall -Wextra
SAN_FLAGS := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
OPT_FLAGS := -O2
FLAGS_san := $(SAN_FLAGS)
FLAGS_o2  := $(OPT_FLAGS)
TEST_FLAGS_san := $(SAN_FLAGS) -D_GLIBCXX_ASSERTIONS -Wno-maybe-uninitialized
TEST_FLAGS_o2  := $(OPT_FLAGS) -Werror

# What runs under the code under test: libmodbus and its Arduino port, ModbusClient and
# ModbusRTUClient, RS485Class, and Stream, Print and String with the two helpers that
# ArduinoCore-API's own host tests give String.
LIB_C   = $(MODBUS_DIR)/src/libmodbus/modbus.c $(MODBUS_DIR)/src/libmodbus/modbus-data.c
LIB_CXX = $(MODBUS_DIR)/src/libmodbus/modbus-rtu.cpp $(MODBUS_DIR)/src/ModbusClient.cpp \
          $(MODBUS_DIR)/src/ModbusRTUClient.cpp $(RS485_DIR)/src/RS485.cpp \
          $(API_DIR)/api/Stream.cpp $(API_DIR)/api/Print.cpp $(API_DIR)/api/String.cpp \
          $(API_DIR)/test/src/dtostrf.cpp $(API_DIR)/test/src/itoa.cpp

# What the libraries are built from besides those sources: every file of the folders their
# headers are in, whatever its name (test/src/dtostrf.cpp includes
# api/deprecated-avr-comp/avr/dtostrf.c.impl), and this suite's stubs, which stand in for the
# board's own headers (the libraries are compiled against stub/Arduino.h). Empty while
# ARDUINO_HOST_DIR names no such folders: check-arduino-host says so.
LIB_FILES := $(wildcard $(LIB_C) $(LIB_CXX)) \
             $(shell find $(API_DIR)/api $(RS485_DIR)/src $(MODBUS_DIR)/src -type f 2>/dev/null) \
             $(wildcard $(SUITE_DIR)/stub/*.h)
# The two commands that build them, for the kind of build $(1) (san or o2). They run in that
# build's folder, and the objects are left there, named after their sources.
lib_cc  = $(CC) -std=gnu11 $(FLAGS_$(1)) -w $(DEFINES) $(INCLUDES) -c $(LIB_C)
lib_cxx = $(CXX) -std=gnu++14 $(FLAGS_$(1)) -w $(DEFINES) $(INCLUDES) -c $(LIB_CXX)
# What a build's libraries.built holds once they are built: those commands, and the names of the
# files they were built from.
lib_how = $(strip $(call lib_cc,$(1)) && $(call lib_cxx,$(1)) from $(sort $(LIB_FILES)))
# $(1) between single quotes for the shell, whatever it holds.
quoted = '$(subst ','\'',$(1))'
LIB_STAMPS := $(BUILD_DIR)/san/libraries.built $(BUILD_DIR)/o2/libraries.built

SRC  := $(SUITE_DIR)/sunsaver_port_test.cpp

TESTS_san := $(BUILD_DIR)/san/sunsaver_port_test_p1 $(BUILD_DIR)/san/sunsaver_port_test_p0
TESTS_o2  := $(BUILD_DIR)/o2/sunsaver_port_test_p1 $(BUILD_DIR)/o2/sunsaver_port_test_p0
TESTS     := $(TESTS_san) $(TESTS_o2)

.PHONY: test clean check-arduino-host FORCE

test: $(TESTS)
	$(BUILD_DIR)/san/sunsaver_port_test_p1
	$(BUILD_DIR)/o2/sunsaver_port_test_p1
	$(BUILD_DIR)/san/sunsaver_port_test_p0
	$(BUILD_DIR)/o2/sunsaver_port_test_p0

check-arduino-host:
	@[ -f "$(API_DIR)/api/ArduinoAPI.h" ] && [ -f "$(RS485_DIR)/src/ArduinoRS485.h" ] && \
	 [ -f "$(MODBUS_DIR)/src/ArduinoModbus.h" ] || { \
	  echo "Set ARDUINO_HOST_DIR to a folder that holds ArduinoCore-API 1.5.2, ArduinoRS485 1.1.1 and"; \
	  echo "ArduinoModbus 1.0.9, each in a folder of its name (see the top of this Makefile)"; exit 1; }

# The libraries, once for each kind of build. They are built again when one of their files, a
# stub or this Makefile is newer than they are. What the build before left goes first: a test
# links every object of its build's folder, and none is to stay that these commands did not make;
# and libraries.built is not there again until both commands have run, so a build that stops
# part way is made again.
$(LIB_STAMPS): $(BUILD_DIR)/%/libraries.built: $(LIB_FILES) $(SUITE_DIR)/Makefile | check-arduino-host
	@mkdir -p $(@D)
	rm -f $@ $(@D)/*.o
	cd $(@D) && $(call lib_cc,$*)
	cd $(@D) && $(call lib_cxx,$*)
	@printf '%s\n' $(call quoted,$(call lib_how,$*)) > $@

# And when the commands that built them, or the files they were built from, are not the ones
# above: another ARDUINO_HOST_DIR, CC or CXX on the command line changes what they are built from
# or with, and no file's time shows it, nor does any show a file of theirs that is gone.
ifneq ($(call lib_how,san),$(strip $(shell cat $(BUILD_DIR)/san/libraries.built 2>/dev/null)))
$(BUILD_DIR)/san/libraries.built: FORCE
endif
ifneq ($(call lib_how,o2),$(strip $(shell cat $(BUILD_DIR)/o2/libraries.built 2>/dev/null)))
$(BUILD_DIR)/o2/libraries.built: FORCE
endif
FORCE:

# The tests. Each is built again after its libraries (and so after a change to this Makefile), and
# when a file of this repository that it includes, directly or through another, is newer than it
# is: the compiler writes the list of them beside the test as it builds it (-MMD; -MP lets a file
# of that list go away without stopping make). The libraries' headers are not in that list; a
# change to one builds the libraries again, and the test after them.
#
# The rules name their four targets (static pattern rules) and are no pattern rules: make looks
# for a way to make every file it includes, and "sunsaver_port_test_p%" would be one for the
# lists, which are named after the tests.
$(TESTS_san): $(BUILD_DIR)/san/sunsaver_port_test_p%: $(SRC) $(BUILD_DIR)/san/libraries.built
	$(CXX) -std=gnu++14 $(WARNINGS) $(TEST_FLAGS_san) $(DEFINES) -DTANKALARM_SUNSAVER_PROGRAMMING=$* $(INCLUDES) \
	  -MMD -MP -MF $@.d -MT $@ $(SRC) $(BUILD_DIR)/san/*.o -o $@

$(TESTS_o2): $(BUILD_DIR)/o2/sunsaver_port_test_p%: $(SRC) $(BUILD_DIR)/o2/libraries.built
	$(CXX) -std=gnu++14 $(WARNINGS) $(TEST_FLAGS_o2) $(DEFINES) -DTANKALARM_SUNSAVER_PROGRAMMING=$* $(INCLUDES) \
	  -MMD -MP -MF $@.d -MT $@ $(SRC) $(BUILD_DIR)/o2/*.o -o $@

# Not for `make clean`, which a list that a compiler was stopped in the middle of must not stop.
ifneq ($(MAKECMDGOALS),clean)
-include $(addsuffix .d,$(TESTS))
endif

clean:
	rm -rf $(BUILD_DIR)
