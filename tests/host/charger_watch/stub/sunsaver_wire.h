// A simulated SunSaver MPPT at the far end of the RS-485 line, for the charger_watch host suite.
//
// It answers reads of its registers, one at a time or several, with function 3, function 4 or
// both, and refuses an address that it does not have, or says nothing. Each reply takes its time,
// or never comes. It can be one that does not hear a request which follows its own reply too soon
// (deafMs), as the one at the Silas site is by all that the client sent from there.
// A Modbus RTU reply says which function it answers, not which register: one that arrives after
// its request was given up is the answer to the next request of that function, as it is with the
// library on the Opta.
//
// It cannot be written to: the client's code has nothing here to write with.
#ifndef CHARGER_WATCH_TEST_SUNSAVER_WIRE_H
#define CHARGER_WATCH_TEST_SUNSAVER_WIRE_H

#include <Arduino.h>

#include <map>
#include <set>
#include <vector>

struct SunSaverWire {
  static const uint32_t NEVER = 0xFFFFFFFFul;

  struct Request {
    int slave, function, address, count;
    uint32_t atMs;
    bool givenUp;         // it got no answer in time, or one that was no answer to it, ...
    uint32_t givenUpMs;   // ... and when that was
    uint32_t endedMs;     // when the library was done with it, whatever came of it
  };
  struct Reply {
    uint32_t sentMs;      // when its request went out, by millis(), ...
    uint32_t takesMs;     // ... and how long after that it arrives
    int function;
    const char *refusal;  // the library's text for it; nullptr: it has the word
    uint16_t word;

    // When it arrives, whether it has by a time, and how long before that. By the time since its
    // request, as the client counts its own waits: millis() starts over every 49.7 days, and by the
    // bare figures a reply from right before that would never arrive after it, and one that arrives
    // right after it would lie on the line before it came. (The times asked about are none from before
    // the request.)
    uint32_t arrivesMs() const { return sentMs + takesMs; }
    bool arrivedBy(uint32_t ms) const { return (uint32_t)(ms - sentMs) >= takesMs; }
    uint32_t arrivedBefore(uint32_t ms) const { return (uint32_t)(ms - sentMs) - takesMs; }
  };

  std::map<uint16_t, uint16_t> registers;  // what it holds
  int slave = 1;
  bool holding = true, input = false;      // whether it knows functions 3 and 4
  bool ignores = false;                    // a function that it does not know gets no answer, not a refusal
  const char *refusal = "Illegal data address";  // what the library says of an address it does not have
  std::set<uint16_t> silent;               // addresses that it never answers for
  uint32_t replyMs = 60;                   // how long a reply takes
  uint32_t deafMs = 0;                     // a request sooner than this after its last reply left it is not heard
  bool replied = false;                    // it has sent a reply, ...
  uint32_t repliedMs = 0;                  // ... the last one then
  unsigned unheard = 0;                    // the requests that it did not hear for that
  std::map<size_t, uint32_t> replyMsOf;    // ... the reply to a request, by its number in `requests`
  std::vector<Request> requests;
  std::vector<Reply> underWay;             // replies that have not been taken from the line

  void send(const Request &request) {
    const size_t number = requests.size();
    requests.push_back(request);
    const uint32_t takes = replyMsOf.count(number) ? replyMsOf[number] : replyMs;
    const bool known = request.function == 3 ? holding : input;
    if (request.slave != slave || takes == NEVER || silent.count((uint16_t)request.address) || (!known && ignores)) {
      return;
    }
    if (replied && (uint32_t)(request.atMs - repliedMs) < deafMs) {
      ++unheard;
      return;
    }
    replied = true;
    repliedMs = request.atMs + takes;
    Reply reply = {request.atMs, takes, request.function, nullptr, 0};
    if (!known) {
      reply.refusal = "Illegal function";
    } else if (registers.count((uint16_t)request.address) == 0) {
      reply.refusal = refusal;
    } else {
      reply.word = registers[(uint16_t)request.address];
    }
    underWay.push_back(reply);
  }

  // The first reply to arrive up to a time, taken from the line. False: none.
  bool take(uint32_t upToMs, Reply *out) {
    size_t first = underWay.size();
    for (size_t i = 0; i < underWay.size(); ++i) {
      if (underWay[i].arrivedBy(upToMs) &&
          (first == underWay.size() || underWay[i].arrivedBefore(upToMs) > underWay[first].arrivedBefore(upToMs))) {
        first = i;
      }
    }
    if (first == underWay.size()) {
      return false;
    }
    *out = underWay[first];
    underWay.erase(underWay.begin() + (long)first);
    return true;
  }
};
static SunSaverWire gWire;

#endif
