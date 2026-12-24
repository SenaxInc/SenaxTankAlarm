// TankAlarm_SolarState.h - the solar-only state the client keeps on flash: its fields, its JSON
// text, what a client that is already running may take from a stored copy, and how long ago the
// last daily report went.
//
// Includes only <stddef.h>, <stdint.h> and <ArduinoJson.h>: no Arduino, mbed or Notecard
// dependencies, so tests/host/solar_state compiles this exact file with a PC compiler. It lives in
// the client sketch folder, not Common, because only the client uses it.
//
// The file is named by the sketch (SOLAR_STATE_FILE), beside the mount it is on. It used to be
// named in Common as "/fs/solar_state.json". On the client "/fs" is the update partition's FAT
// volume, which the MCUboot core mounts, and FAT's rename() does not replace a file: only the
// first save took the file's place, and every later one failed. pathIsUnder() below lets the
// sketch refuse, at compile time, a path that is not under its own mount.

#ifndef TANKALARM_SOLAR_STATE_H
#define TANKALARM_SOLAR_STATE_H

#include <stddef.h>
#include <stdint.h>

#include <ArduinoJson.h>

namespace solarstate {

// What a power cycle must not lose in solar-only mode.
struct State {
  double lastReportEpoch;  // when the last daily report went (UTC seconds); 0 = none known
  uint32_t bootCount;      // starts counted in solar-only mode
  bool batteryFailed;      // the battery-failure fallback was active
  bool sunsetActive;       // the sunset protocol had begun
};

inline State none() {
  State state;
  state.lastReportEpoch = 0.0;
  state.bootCount = 0;
  state.batteryFailed = false;
  state.sunsetActive = false;
  return state;
}

// Room for the file's text with its terminator. The longest text this firmware writes is 96
// characters; an older firmware's, whose report time is a double written in full, is some 110.
const size_t kTextSize = 256;

// The report time as the file holds it: whole seconds, 0 for none. An integer, never a double:
// ArduinoJson keeps a double that a float holds exactly as a float and prints 7 significant
// digits of it (1780086400 came out as 1.780086e9, 400 s early). A time that is not finite, is
// below one second or does not fit 32 bits is none; the comparison is false for a NaN.
inline uint32_t reportSeconds(double epoch) {
  if (!(epoch >= 1.0 && epoch < 4294967296.0)) {
    return 0;
  }
  return (uint32_t)epoch;
}

// True when both would be written as the same text, so that a save can be skipped: every save
// wears the flash, whatever its size.
inline bool same(const State &a, const State &b) {
  return reportSeconds(a.lastReportEpoch) == reportSeconds(b.lastReportEpoch) &&
         a.bootCount == b.bootCount && a.batteryFailed == b.batteryFailed &&
         a.sunsetActive == b.sunsetActive;
}

// Reads a state from the file's text. False when the text is not a JSON object (cut off, empty,
// some other value, or no memory to read it): *out is then left as it was. A key that is missing
// or of the wrong type reads as 0 or false, as it always did, and keys this firmware does not
// know are passed over, so a file from an older or a newer firmware still loads. The document is
// the caller's so that a test can give one whose memory runs out; decode() is the one to call.
inline bool decodeWith(JsonDocument &doc, const char *text, State *out) {
  if (text == nullptr || out == nullptr) {
    return false;
  }
  if (deserializeJson(doc, text) != DeserializationError::Ok) {
    return false;
  }
  JsonObjectConst in = doc.as<JsonObjectConst>();
  if (in.isNull()) {
    return false;
  }
  State state = none();
  JsonVariantConst when = in["lastReportEpoch"];
  if (when.is<double>()) {
    // An older firmware wrote a double here, fraction and all; it is kept as read.
    const double epoch = when.as<double>();
    if (reportSeconds(epoch) != 0) {
      state.lastReportEpoch = epoch;
    }
  }
  JsonVariantConst boots = in["bootCount"];
  if (boots.is<uint32_t>()) {
    state.bootCount = boots.as<uint32_t>();
  }
  JsonVariantConst battery = in["batteryFailed"];
  state.batteryFailed = battery.is<bool>() && battery.as<bool>();
  JsonVariantConst sunset = in["sunsetActive"];
  state.sunsetActive = sunset.is<bool>() && sunset.as<bool>();
  *out = state;
  return true;
}

inline bool decode(const char *text, State *out) {
  JsonDocument doc;
  return decodeWith(doc, text, out);
}

// Writes the state's text into buf, with its terminator, and returns its length. Returns 0, and
// an empty text, when it cannot be written whole: the document ran out of memory (serializeJson()
// would write what there is of it, and that would load back as a state with fields missing) or
// buf is too small. A caller saves nothing then. The keys and their order are the ones the file
// always had. The document is the caller's for the same reason as in decodeWith().
inline size_t encodeWith(JsonDocument &doc, const State &state, char *buf, size_t size) {
  if (buf == nullptr || size == 0) {
    return 0;
  }
  buf[0] = '\0';
  doc.clear();
  doc["lastReportEpoch"] = reportSeconds(state.lastReportEpoch);
  doc["bootCount"] = state.bootCount;
  doc["batteryFailed"] = state.batteryFailed;
  doc["sunsetActive"] = state.sunsetActive;
  if (doc.overflowed()) {
    return 0;
  }
  const size_t need = measureJson(doc);
  if (need == 0 || need >= size) {
    return 0;
  }
  return serializeJson(doc, buf, size);
}

inline size_t encode(const State &state, char *buf, size_t size) {
  JsonDocument doc;
  return encodeWith(doc, state, buf, size);
}

// What a client that is already running takes from the stored state when solar-only behaviour
// begins without a restart (the battery-failure fallback, or solar-only switched on by a new
// configuration): the boot count when the stored one is higher, and the report time when the
// stored one is later. It is given nothing else to change. The running client has just set its
// own flags, and a stored flag describes how an earlier spell ended: taking the whole state at
// those two places put the stored batteryFailed back over the flag the fallback had just raised,
// so every pass raised it and sent its alarm again.
inline void takeStoredCounters(const State &stored, double *lastReportEpoch, uint32_t *bootCount) {
  if (reportSeconds(stored.lastReportEpoch) > reportSeconds(*lastReportEpoch)) {
    *lastReportEpoch = stored.lastReportEpoch;
  }
  if (stored.bootCount > *bootCount) {
    *bootCount = stored.bootCount;
  }
}

// The opportunistic rule's question: how many hours ago did the last daily report go?
// kReportNeverHours when no report time is known. The same when the time is more than a day ahead
// of the clock: that can only come from a clock that was wrong when the time was saved, or is
// wrong now, and taken at its word it would hold the daily report back until the clock had passed
// it, across every restart now that the time is really stored. A time up to a day ahead is
// believed (the answer is then negative, "not due"): the clock steps back a little at a time
// sync, and that must not send a second report.
const double kReportNeverHours = 9999.0;
const double kReportAheadLimitSeconds = 86400.0;

inline double hoursSinceReport(double nowEpoch, double lastReportEpoch) {
  if (!(lastReportEpoch > 0.0)) {
    return kReportNeverHours;
  }
  if (lastReportEpoch - nowEpoch > kReportAheadLimitSeconds) {
    return kReportNeverHours;
  }
  return (nowEpoch - lastReportEpoch) / 3600.0;
}

// True when `path` names something inside `mount`: the mount's name, a '/', then at least one
// more character ("/cfg/x" is under "/cfg"; "/cfg", "/cfg/", "/cfgx/y" and "/fs/x" are not).
// A constant expression, for a static_assert beside the #define of a path.
constexpr bool pathIsUnder(const char *path, const char *mount) {
  return (*mount == '\0') ? (path[0] == '/' && path[1] != '\0')
                          : (*path == *mount && pathIsUnder(path + 1, mount + 1));
}

}  // namespace solarstate

#endif  // TANKALARM_SOLAR_STATE_H
