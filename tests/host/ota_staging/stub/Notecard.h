// note-c's JSON objects, as far as TankAlarm_DFU.h uses them, and a Notecard that holds a firmware.
#ifndef OTA_STAGING_TEST_NOTECARD_H
#define OTA_STAGING_TEST_NOTECARD_H

#include <ArduinoJson.h>

#include <vector>

struct J {
  JsonDocument doc;
  std::vector<J *> parts;  // those that JGetObject() gave out: they go with this one
  J() {}
  J(const J &) = delete;
  J &operator=(const J &) = delete;
  ~J() {
    for (J *part : parts) delete part;
  }
};

inline void JAddStringToObject(J *object, const char *name, const char *value) { object->doc[name] = value; }
inline void JAddBoolToObject(J *object, const char *name, bool value) { object->doc[name] = value; }
inline void JAddNumberToObject(J *object, const char *name, double value) { object->doc[name] = value; }
inline const char *JGetString(J *object, const char *name) { return object->doc[name] | ""; }
inline double JGetNumber(J *object, const char *name) { return object->doc[name] | 0.0; }
inline J *JGetObject(J *object, const char *name) {
  if (!object->doc[name].is<JsonObject>()) return nullptr;
  J *part = new J();
  part->doc.set(object->doc[name]);
  object->parts.push_back(part);
  return part;
}

class Notecard {
public:
  J *newRequest(const char *request) {
    J *req = new J();
    req->doc["req"] = request;
    return req;
  }
  J *requestAndResponse(J *req);  // in the test
  void deleteResponse(J *rsp) { delete rsp; }
};

#endif
