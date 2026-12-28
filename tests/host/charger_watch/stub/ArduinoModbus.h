// The ArduinoModbus library as TankAlarm_Solar.cpp uses it, for the charger_watch host suite. It
// has no call that writes: code that would write to the charger does not build here.
#ifndef CHARGER_WATCH_TEST_ARDUINO_MODBUS_H
#define CHARGER_WATCH_TEST_ARDUINO_MODBUS_H

#include <ArduinoRS485.h>

enum { COILS, DISCRETE_INPUTS, HOLDING_REGISTERS, INPUT_REGISTERS };

class HostModbusClient {
 public:
  bool begin(RS485Class &, unsigned long baud, uint16_t format) {
    baudRate = baud;
    lineFormat = format;
    return true;
  }
  void end() {}
  void setTimeout(unsigned long ms) { timeoutMs = (uint32_t)ms; }

  int requestFrom(int id, int type, int address, int count) {
    have = 0;
    const int function = type == HOLDING_REGISTERS ? 3 : type == INPUT_REGISTERS ? 4 : 0;
    gWire.send({id, function, address, count, hostMillis, false, 0, 0});
    SunSaverWire::Reply reply;
    if (!gWire.take(hostMillis + timeoutMs, &reply)) {
      hostMillis += timeoutMs;
      gWire.requests.back().givenUp = true;
      gWire.requests.back().givenUpMs = gWire.requests.back().endedMs = hostMillis;
      error = "Connection timed out";
      return 0;
    }
    // The time goes on to the reply's arrival. One that lay on the line takes none.
    if (!reply.arrivedBy(hostMillis)) {
      hostMillis = reply.arrivesMs();
    }
    gWire.requests.back().endedMs = hostMillis;
    if (reply.function != function) {
      gWire.requests.back().givenUp = true;
      gWire.requests.back().givenUpMs = hostMillis;
      error = "Invalid data";
      return 0;
    }
    if (reply.refusal != nullptr) {
      error = reply.refusal;
      return 0;
    }
    word = reply.word;
    have = 1;
    return 1;
  }
  int available() const { return have; }
  long read() {
    if (have == 0) {
      return -1;
    }
    --have;
    return word;
  }
  const char *lastError() const { return error; }  // stays after a request that worked, as errno does

  unsigned long baudRate = 0;
  uint16_t lineFormat = 0;

 private:
  uint32_t timeoutMs = 1000;
  int have = 0;
  uint16_t word = 0;
  const char *error = nullptr;
};
static HostModbusClient ModbusRTUClient;

#endif
