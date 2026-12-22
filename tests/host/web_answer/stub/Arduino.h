// The little of Arduino.h that TankAlarm_WebAnswer.h and the page senders of the server and viewer
// sketches use: F(), millis(), which the test moves, and the types they are written with.
#ifndef WEB_ANSWER_TEST_ARDUINO_H
#define WEB_ANSWER_TEST_ARDUINO_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

class __FlashStringHelper;
#define F(text) (reinterpret_cast<const __FlashStringHelper *>(text))
#define strlen_P strlen

unsigned long millis();

#endif
