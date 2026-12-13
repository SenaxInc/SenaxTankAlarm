// Stands in for the Opta's Arduino.h in the sunsaver_port host tests: ArduinoCore-API as the
// Opta's core has it (Stream, Print, String, HardwareSerial), and the little of the board that
// TankAlarm_Solar.cpp and ArduinoRS485 name: the UART class, Serial2 and the pins of the RS-485
// port, and USART3's status register. The test program defines what stands behind them: the
// clock (millis(), micros(), delay(), delayMicroseconds()), the pins, the two serial ports and
// what USART3's status register reads.
#ifndef SUNSAVER_PORT_TEST_ARDUINO_H
#define SUNSAVER_PORT_TEST_ARDUINO_H

#include "api/ArduinoAPI.h"

// The pins of the Opta's RS-485 port, with the numbers Mbed OS gives them (PinNames.h).
enum HostPinName { PB_10 = 0x1A, PB_13 = 0x1D, PB_14 = 0x1E };

// As the Opta's variant has them (variants/OPTA/pins_arduino.h): ArduinoRS485 builds its own
// RS485 object on these.
#define RS485_SERIAL_PORT Serial2
#define RS485_DEFAULT_TX_PIN PB_10
#define RS485_DEFAULT_DE_PIN PB_14
#define RS485_DEFAULT_RE_PIN PB_13

#ifdef __cplusplus
#include "api/HardwareSerial.h"

namespace arduino {

// The Opta core's UART as far as ArduinoRS485 uses it: built for the Opta, the library starts the
// RS-485 port with begin(baud, config, no_rx_pullup).
class UART : public HardwareSerial {
 public:
  using HardwareSerial::begin;
  virtual void begin(unsigned long baudrate, uint16_t config, bool noRxPullup) = 0;
};

}  // namespace arduino

using namespace arduino;

// The USB serial port that the client logs to.
extern arduino::Print &Serial;

// The UART behind the RS-485 port (USART3 on the Opta).
extern arduino::UART &Serial2;

// USART3 as far as the code reads it: its interrupt and status register, ISR. A read of it asks
// the test program what the register holds at that moment (hostUsart3Isr()); nothing writes it.
uint32_t hostUsart3Isr();
struct HostStatusRegister {
  operator uint32_t() const { return hostUsart3Isr(); }
};
struct HostUsart {
  HostStatusRegister ISR;
};
extern HostUsart gHostUsart3;
#define USART3 (&gHostUsart3)
#define USART_ISR_BUSY (1UL << 16)  // RM0399, USART_ISR: a byte is coming in
// Another flag of that register, so that code that reads it in place of BUSY builds here as it
// does for the Opta: a byte is whole and unread. The Opta's serial driver reads each byte as it
// comes, and the register here never shows the flag.
#define USART_ISR_RXNE_RXFNE (1UL << 5)
#endif

#endif
