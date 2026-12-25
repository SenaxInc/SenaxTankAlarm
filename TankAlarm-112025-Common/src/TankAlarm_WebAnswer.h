/**
 * TankAlarm_WebAnswer.h
 *
 * The text of an answer to a browser, for the web pages of the server and the viewer: it goes out
 * in blocks, and no further once the browser takes nothing any more. And before it, whether there is
 * a request to answer at all: tankalarm_webRequestComes().
 *
 * A write waits until the network has room for it, on the Opta 1.5 s at most (SOCKET_TIMEOUT in the
 * core's MbedClient.cpp). Then it comes back with what was taken, perhaps nothing, and the
 * connection still counts as open, for more than a minute. When a browser goes silent in the middle
 * of an answer (a laptop that is closed, a phone that leaves the Wi-Fi), a sender that goes on waits
 * as long for every further piece. loop() stands still meanwhile, and after 30 s the watchdog
 * restarts the device. So a block is offered TANKALARM_WEB_ANSWER_TRIES times (a packet that got
 * lost on the way is sent again by then), nothing is sent after one that was not taken, and no
 * answer takes much longer than TANKALARM_WEB_ANSWER_MAX_MS.
 *
 * It takes a JSON document's text as well: serializeJson() hands that over character by character,
 * and straight into the connection each character would be a send of its own.
 */
#ifndef TANKALARM_WEB_ANSWER_H
#define TANKALARM_WEB_ANSWER_H

#include <Arduino.h>
#include <string.h>

// With what loop() did before the answer, and one more write, this must stay below the watchdog's
// 30 s.
#ifndef TANKALARM_WEB_ANSWER_MAX_MS
#define TANKALARM_WEB_ANSWER_MAX_MS 20000UL
#endif
// Writes in a row that take nothing before the browser is given up: 6 s on the Opta.
#ifndef TANKALARM_WEB_ANSWER_TRIES
#define TANKALARM_WEB_ANSWER_TRIES 4
#endif
// How long the browser has for a request, headers included, from the start of the connection on.
#ifndef TANKALARM_WEB_REQUEST_MAX_MS
#define TANKALARM_WEB_REQUEST_MAX_MS 5000UL
#endif
// How long it has at the least once the request has begun: on a spare connection one can begin late.
#ifndef TANKALARM_WEB_REQUEST_LEAST_MS
#define TANKALARM_WEB_REQUEST_LEAST_MS 1000UL
#endif

// Waits for the request on a new connection. Returns how many ms it may still take until its headers
// are whole, or 0 where none has begun. A browser opens a spare connection beside the one that it
// needs, to have it at hand, and may send nothing on it for as long as the page is open. The caller
// closes such a one without a word. An answer would lie there when the browser takes the connection
// for its next request, and it would read that one as the answer to it (a page that was open for more
// than 5 s then got "404 Not Found" for the first thing it asked). A connection that is closed it
// leaves aside, and opens another.
// `wait` waits so many ms and keeps the watchdog quiet meanwhile.
template <typename Client>
unsigned long tankalarm_webRequestComes(Client &client, void (*wait)(unsigned long)) {
  const unsigned long sinceMs = millis();
  while (client.available() <= 0) {
    if (!client.connected() || millis() - sinceMs >= TANKALARM_WEB_REQUEST_MAX_MS) {
      return 0;
    }
    wait(1);
  }
  const unsigned long waitedMs = millis() - sinceMs;
  return waitedMs + TANKALARM_WEB_REQUEST_LEAST_MS < TANKALARM_WEB_REQUEST_MAX_MS
             ? TANKALARM_WEB_REQUEST_MAX_MS - waitedMs
             : TANKALARM_WEB_REQUEST_LEAST_MS;
}

// Client is the connection's class (EthernetClient). One object for the whole of an answer: it
// keeps in mind whether the browser still takes what is sent.
template <typename Client>
class TankAlarmWebAnswer {
 public:
  explicit TankAlarmWebAnswer(Client &client) : client_(client), startedMs_(millis()), held_(0), taken_(true) {}

  // The names and types that ArduinoJson looks for. What is written here is sent once the block is
  // full, or with end().
  size_t write(uint8_t c) {
    if (held_ == sizeof(block_)) {
      send();
    }
    block_[held_++] = c;
    return 1;
  }
  size_t write(const uint8_t *data, size_t length) {
    size_t done = 0;
    while (done < length && taken_) {
      if (held_ == sizeof(block_)) {
        send();
      }
      size_t part = sizeof(block_) - held_;
      if (part > length - done) {
        part = length - done;
      }
      memcpy(block_ + held_, data + done, part);
      held_ += part;
      done += part;
    }
    return length;
  }

  // A text, also one in PROGMEM: the Opta reads its flash like any other memory.
  void text(const char *text, size_t length) { write(reinterpret_cast<const uint8_t *>(text), length); }
  void text(const char *text) { this->text(text, strlen(text)); }

  // Sends the rest. False when the browser did not take everything: there is no point in sending it
  // anything more.
  bool end() {
    send();
    return taken_;
  }

 private:
  void send() {
    size_t sent = 0;
    uint8_t tries = 0;
    while (taken_ && sent < held_) {
      if (tries == TANKALARM_WEB_ANSWER_TRIES || millis() - startedMs_ >= TANKALARM_WEB_ANSWER_MAX_MS) {
        taken_ = false;
        break;
      }
      const size_t part = client_.write(block_ + sent, held_ - sent);
      sent += part;
      tries = part > 0 ? 0 : tries + 1;
    }
    held_ = 0;
  }

  Client &client_;
  const unsigned long startedMs_;
  uint8_t block_[512];
  size_t held_;
  bool taken_;
};

#endif  // TANKALARM_WEB_ANSWER_H
