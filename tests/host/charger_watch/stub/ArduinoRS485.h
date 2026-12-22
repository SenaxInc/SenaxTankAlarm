// The RS-485 port as TankAlarm_Solar.cpp uses it, for the charger_watch host suite: what is read
// from it are the replies that came after their requests were given up.
#ifndef CHARGER_WATCH_TEST_ARDUINO_RS485_H
#define CHARGER_WATCH_TEST_ARDUINO_RS485_H

#include "sunsaver_wire.h"

struct HostUart {};
static HostUart Serial2;
enum { PB_10, PB_13, PB_14 };
static const uint16_t SERIAL_8N2 = 0x82;

class RS485Class {
 public:
  RS485Class(HostUart &, int, int, int) {}
  void setDelays(int preMicros, int postMicros) {
    preDelayUs = preMicros;
    postDelayUs = postMicros;
  }
  int available() {
    for (const SunSaverWire::Reply &reply : gWire.underWay) {
      if (reply.arrivesMs <= hostMillis) {
        return 1;
      }
    }
    return 0;
  }
  int read() {
    SunSaverWire::Reply reply;
    return gWire.take(hostMillis, &reply) ? reply.word & 0xFF : -1;
  }
  int preDelayUs = -1, postDelayUs = -1;
};

#endif
