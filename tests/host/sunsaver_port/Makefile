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

SRC  := $(SUITE_DIR)/sunsaver_port_test.cpp
# Every file of this repository that the test includes, directly or through another.
DEPS := $(SRC) \
        $(SUITE_DIR)/stub/Arduino.h \
        $(SUITE_DIR)/stub/mbed.h \
        $(SUITE_DIR)/stub/LittleFileSystem.h \
        $(SUITE_DIR)/stub/BlockDevice.h \
        $(COMMON_DIR)/TankAlarm_Solar.cpp \
        $(COMMON_DIR)/TankAlarm_Solar.h \
        $(COMMON_DIR)/TankAlarm_Common.h \
        $(COMMON_DIR)/TankAlarm_Platform.h \
        $(COMMON_DIR)/TankAlarm_Config.h \
        $(COMMON_DIR)/TankAlarm_Utils.h \
        $(COMMON_DIR)/TankAlarm_Battery.h \
        $(COMMON_DIR)/TankAlarm_SunSaverSettings.h \
        $(COMMON_DIR)/TankAlarm_SunSaverProgram.h \
        $(SIM_DIR)/sim_sunsaver.h \
        $(OPTAVIEW_DIR)/OptaViewModbus.h

TESTS := $(BUILD_DIR)/san/sunsaver_port_test_p1 $(BUILD_DIR)/o2/sunsaver_port_test_p1 \
         $(BUILD_DIR)/san/sunsaver_port_test_p0 $(BUILD_DIR)/o2/sunsaver_port_test_p0

.PHONY: test clean check-arduino-host
# Kept between runs: make would take them for intermediate files and delete them.
.SECONDARY: $(BUILD_DIR)/san/libraries.built $(BUILD_DIR)/o2/libraries.built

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

# The libraries, once for each kind of build. The objects go into the build's own folder, named
# after their sources.
$(BUILD_DIR)/%/libraries.built: | check-arduino-host
	@mkdir -p $(@D)
	cd $(@D) && $(CC) -std=gnu11 $(FLAGS_$*) -w $(DEFINES) $(INCLUDES) -c $(LIB_C)
	cd $(@D) && $(CXX) -std=gnu++14 $(FLAGS_$*) -w $(DEFINES) $(INCLUDES) -c $(LIB_CXX)
	@touch $@

$(BUILD_DIR)/san/sunsaver_port_test_p%: $(DEPS) $(BUILD_DIR)/san/libraries.built
	$(CXX) -std=gnu++14 $(WARNINGS) $(TEST_FLAGS_san) $(DEFINES) -DTANKALARM_SUNSAVER_PROGRAMMING=$* $(INCLUDES) \
	  $(SRC) $(BUILD_DIR)/san/*.o -o $@

$(BUILD_DIR)/o2/sunsaver_port_test_p%: $(DEPS) $(BUILD_DIR)/o2/libraries.built
	$(CXX) -std=gnu++14 $(WARNINGS) $(TEST_FLAGS_o2) $(DEFINES) -DTANKALARM_SUNSAVER_PROGRAMMING=$* $(INCLUDES) \
	  $(SRC) $(BUILD_DIR)/o2/*.o -o $@

clean:
	rm -rf $(BUILD_DIR)
