// The little of the Notecard library (note-arduino, with note-c's JSON) that
// TankAlarm_NotecardSession.h uses, for the notecard_session host suite, and a Notecard that
// answers the four requests as Blues describes them.
//
// The JSON reads as note-c's does (note-c 2.5.6, n_cjson_helpers.c): JGetString() gives "" for a
// member that is not there or is no string, never a null pointer; JGetInt() gives 0 for one that
// is not there or is no number; JGetBool() gives false for one that is not there or is no
// true/false. JAddIntToObject() gives a null pointer where it has no memory for the member, and
// leaves the object without it. requestAndResponse() takes the request with it, answered or not,
// as the library does; a request that is not sent is freed with JDelete(). A Notecard that does
// not answer is the library's own answer with "{io}" in its "err" (n_i2c.c: "timeout: no
// response from Notecard {io}"); a null pointer is no memory.
//
// The Notecard's answers are Blues' samples (https://github.com/blues/notecard-schema, read
// 2026-12-30): card.wifi names "ssid" and "security" for a network set up by name and only its
// transceiver's "version" without one; card.status says "connected": true while the Notecard is
// connected to Notehub, "cell": true while its modem is on and "wifi": true while its WiFi radio
// is on (Blues' sample, of a Notecard on cellular, has "connected" and "cell" and no "wifi": this
// one leaves out what is not so too, or says false where a test asks for that); hub.get names
// "duration" once one was given; hub.set answers {}. The words of the errors are this stand-in's
// own, the codes in braces are Blues'.
#ifndef NOTECARD_SESSION_TEST_NOTECARD_H
#define NOTECARD_SESSION_TEST_NOTECARD_H

#include <stdint.h>

#include <string>
#include <vector>

typedef int64_t JINTEGER;

// What happened, in order: "kick" for a kick of the watchdog, and each request as its name and
// what it carries, such as "hub.set {duration:240}". One list for every Notecard of a test.
inline std::vector<std::string> &hostTrace() {
  static std::vector<std::string> trace;
  return trace;
}

struct J {
  enum Kind { TEXT, WHOLE, FLAG };
  struct Member {
    std::string name;
    Kind kind;
    std::string text;
    JINTEGER whole;
    bool flag;
  };
  std::vector<Member> members;  // in the order they were added

  // How many are there now: a request or an answer that is never freed stays counted.
  static int &alive() {
    static int count = 0;
    return count;
  }
  // How many of the next members have no memory: JAddIntToObject() gives a null pointer for each.
  static int &membersWithoutMemory() {
    static int count = 0;
    return count;
  }
  J() { ++alive(); }
  ~J() { --alive(); }
  J(const J &) = delete;
  J &operator=(const J &) = delete;

  const Member *find(const char *name) const {
    for (const Member &member : members) {
      if (member.name == name) {
        return &member;
      }
    }
    return nullptr;
  }
  void text(const char *name, const char *value) { members.push_back({name, TEXT, value, 0, false}); }
  void whole(const char *name, JINTEGER value) { members.push_back({name, WHOLE, "", value, false}); }
  void flag(const char *name, bool value) { members.push_back({name, FLAG, "", 0, value}); }
};

inline char *JGetString(J *json, const char *field) {
  static char none[1] = {'\0'};
  const J::Member *member = json != nullptr ? json->find(field) : nullptr;
  if (member == nullptr || member->kind != J::TEXT) {
    return none;
  }
  return const_cast<char *>(member->text.c_str());
}

inline JINTEGER JGetInt(J *json, const char *field) {
  const J::Member *member = json != nullptr ? json->find(field) : nullptr;
  return (member != nullptr && member->kind == J::WHOLE) ? member->whole : 0;
}

inline bool JGetBool(J *json, const char *field) {
  const J::Member *member = json != nullptr ? json->find(field) : nullptr;
  return member != nullptr && member->kind == J::FLAG && member->flag;
}

inline J *JAddIntToObject(J *object, const char *name, JINTEGER integer) {
  if (object == nullptr) {
    return nullptr;
  }
  if (J::membersWithoutMemory() > 0) {
    --J::membersWithoutMemory();
    return nullptr;
  }
  object->whole(name, integer);
  return object;
}

inline void JDelete(J *json) { delete json; }

class Notecard {
 public:
  // ---- What this Notecard is. A test sets these; hub.set changes the session length.
  bool wifiHardware = true;     // a Notecard Cell+WiFi; false: no WiFi in it, card.wifi answers with an error
  std::string ssid;             // the WiFi network set up by name ("" for none)
  bool connected = true;        // it is connected to Notehub (as it starts here: over cellular)
  bool modemOn = true;          // its modem is on
  bool radioOn = false;         // its WiFi radio is on
  bool saidOff = false;         // card.status names what is not so as false instead of leaving it out
  bool hasDuration = false;     // its sessions have a length
  JINTEGER duration = 0;        // that length, in minutes

  // On WiFi: connected to Notehub by its WiFi radio, the modem off.
  void onWifi() {
    connected = true;
    radioOn = true;
    modemOn = false;
  }
  // On cellular: connected by its modem, the WiFi radio off.
  void onCellular() {
    connected = true;
    radioOn = false;
    modemOn = true;
  }

  // ---- What goes wrong. The requests of a Notecard are numbered from 0 as they begin.
  int silentAt = -1;            // this request gets no answer: the library's own answer, with {io}
  int noRequestAt = -1;         // no memory for this request: newRequest() gives a null pointer
  int noAnswerAt = -1;          // no memory for this request's answer: a null pointer
  std::string wifiError;        // card.wifi is answered with this error (and still names its network)
  std::string hubGetError;      // hub.get is answered with this error, and names nothing
  std::string hubSetError;      // hub.set is answered with this error, and changes nothing

  int begun = 0;                // requests begun so far

  J *newRequest(const char *request) {
    const int number = begun++;
    if (number == noRequestAt) {
      hostTrace().push_back(std::string(request) + " (no memory)");
      return nullptr;
    }
    J *req = new J();
    req->text("req", request);
    return req;
  }

  J *requestAndResponse(J *req) {
    const int number = begun - 1;
    const std::string name = JGetString(req, "req");
    hostTrace().push_back(written(req));
    J *rsp = new J();
    if (number == silentAt) {
      // The Notecard never took the request.
      rsp->text("err", "timeout: no response from Notecard {io}");
    } else {
      answer(name, req, rsp);
      if (number == noAnswerAt) {
        // The Notecard took the request and answered; the library had no memory for the answer.
        delete rsp;
        rsp = nullptr;
      }
    }
    delete req;  // the library's from here on, whatever came of it
    return rsp;
  }

  void deleteResponse(J *rsp) { delete rsp; }

 private:
  // A request as the trace keeps it: its name, then what it carries, in the order it was added.
  static std::string written(const J *req) {
    std::string out;
    std::string carried;
    for (const J::Member &member : req->members) {
      if (member.name == "req") {
        out = member.text;
        continue;
      }
      if (!carried.empty()) {
        carried += ",";
      }
      carried += member.name + ":";
      if (member.kind == J::TEXT) {
        carried += "\"" + member.text + "\"";
      } else if (member.kind == J::WHOLE) {
        carried += std::to_string(member.whole);
      } else {
        carried += member.flag ? "true" : "false";
      }
    }
    return out + " {" + carried + "}";
  }

  // A member of card.status: there while it is so, and left out (or false, with saidOff) while not.
  void said(J *rsp, const char *name, bool so) const {
    if (so || saidOff) {
      rsp->flag(name, so);
    }
  }

  void answer(const std::string &name, const J *req, J *rsp) {
    if (name == "card.wifi") {
      if (!wifiHardware) {
        rsp->text("err", "this Notecard has no WiFi {wifi-unavailable}");
        return;
      }
      if (!wifiError.empty()) {
        rsp->text("err", wifiError.c_str());
      }
      rsp->text("version", "3.12.3");
      if (!ssid.empty()) {
        rsp->text("ssid", ssid.c_str());
        rsp->text("security", "wpa2-psk");
      }
    } else if (name == "card.status") {
      rsp->text("status", "{normal}");
      rsp->whole("storage", 8);
      rsp->whole("time", 1599684765);
      said(rsp, "connected", connected);
      said(rsp, "cell", modemOn);
      said(rsp, "wifi", radioOn);
      rsp->flag("sync", true);
    } else if (name == "hub.get") {
      if (!hubGetError.empty()) {
        rsp->text("err", hubGetError.c_str());
        return;
      }
      rsp->text("device", "dev:000000000000000");
      rsp->text("product", "com.your-company.your-name:your_product");
      rsp->text("mode", "continuous");
      rsp->text("host", "a.notefile.net");
      rsp->flag("sync", true);
      if (hasDuration) {
        rsp->whole("duration", duration);
      }
    } else if (name == "hub.set") {
      if (!hubSetError.empty()) {
        rsp->text("err", hubSetError.c_str());
        return;
      }
      const J::Member *given = req->find("duration");
      if (given != nullptr && given->kind == J::WHOLE) {
        // -1 takes the length off again (Blues: "resets"); nothing under test may send it.
        hasDuration = given->whole != -1;
        duration = hasDuration ? given->whole : 0;
      }
    } else {
      rsp->text("err", "unknown request {not-supported}");
    }
  }
};

#endif
