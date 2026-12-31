// NwsTemperature.h - outdoor temperature for the History page's VIN Voltage History chart (server)
//
// For each client whose location is known (the Notecard's cell-tower fix, from the
// location_request/location_response round trip), the server asks api.weather.gov:
//   1. GET /points/{lat},{lon}            -> properties.observationStations (a URL)
//   2. GET <that path>?limit=2            -> the two nearest observation stations
//   3. GET /stations/{id}/observations?start=<t - 60 min>&end=<t + 60 min>
//                                         -> the observation nearest reading time t
// and keeps one sample per reading: the observation's own time and temperature.
//
// History rules (S-D03): a sample comes only from an observation taken within
// NWS_OBS_MATCH_SEC of a real reading, and is stored at the observation's time.
// Nothing is interpolated, carried forward or estimated; a reading NWS has no
// observation for stays without a temperature. NWS keeps about seven days of
// observations, so a reading can be matched only while it is younger than
// NWS_OBS_MAX_AGE_SEC; readings from before that never get a temperature.
//
// The request's text, the reader of the answer and the service's dates are NwsHttp.h's, which
// the solar panel's weather check (TankAlarm_PanelWeather.h) uses as well. Like that one, this
// header has no Arduino or mbed dependency: tests/host/nws_temp drives it with canned answers.

#ifndef TANKALARM_NWS_TEMPERATURE_H
#define TANKALARM_NWS_TEMPERATURE_H

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <ArduinoJson.h>

#include "NwsHttp.h"  // NWS_HOST, nwsBuildGet(), NwsHttpReader, nwsParseIso8601()

// ============================================================================
// Limits
// ============================================================================
#ifndef NWS_TEMP_MAX_CLIENTS
#define NWS_TEMP_MAX_CLIENTS 20
#endif
#ifndef NWS_TEMP_SAMPLES
#define NWS_TEMP_SAMPLES 90            // per client; the hot tier keeps 90 readings per sensor
#endif
#define NWS_UID_MAX 48                 // as SensorRecord::clientUid
#define NWS_STATION_ID_MAX 12          // ICAO ids are 4 characters; some networks use up to 11
#define NWS_STATIONS 2                 // nearest first; the second is asked when the first has no report
#ifndef NWS_SETTLED_MARKS
#define NWS_SETTLED_MARKS 16           // per client: readings NWS had nothing for (see NwsClientTemp)
#endif
#define NWS_PATH_MAX 128

// ============================================================================
// Timing (seconds, UTC epochs)
// ============================================================================
#ifndef NWS_OBS_MATCH_SEC
// An observation this close to a reading matches it, and a reading this close to a stored
// sample needs no lookup of its own. Also the query half-window. One value for all three,
// so a reading that has been matched is always covered and is never asked about again.
#define NWS_OBS_MATCH_SEC 3600.0
#endif
#ifndef NWS_OBS_SETTLE_SEC
#define NWS_OBS_SETTLE_SEC 1200.0      // wait this long after a reading: observations are published late
#endif
#ifndef NWS_SETTLED_COVER_SEC
#define NWS_SETTLED_COVER_SEC 1800.0   // a reading this close to one NWS had nothing for is not asked about
#endif
#ifndef NWS_OBS_EMPTY_RETRY_SEC
#define NWS_OBS_EMPTY_RETRY_SEC 10800.0  // a reading younger than this with no observation yet is asked again
#endif
#ifndef NWS_OBS_EMPTY_WAIT_SEC
#define NWS_OBS_EMPTY_WAIT_SEC 1800.0  // ... after this long
#endif
#ifndef NWS_OBS_MAX_AGE_SEC
#define NWS_OBS_MAX_AGE_SEC 561600.0   // 6.5 days: NWS keeps about seven days of observations
#endif
#ifndef NWS_STATION_REFRESH_SEC
#define NWS_STATION_REFRESH_SEC 2592000.0  // look the stations up again after 30 days
#endif
#ifndef NWS_LOCATION_REQUEST_SEC
#define NWS_LOCATION_REQUEST_SEC 86400.0   // ask a client without a location at most once a day
#endif
#ifndef NWS_RETRY_BASE_SEC
#define NWS_RETRY_BASE_SEC 600.0       // first retry after a failed request; doubles per failure
#endif
#ifndef NWS_RETRY_MAX_SEC
#define NWS_RETRY_MAX_SEC 21600.0
#endif
#ifndef NWS_UNCOVERED_RETRY_SEC
#define NWS_UNCOVERED_RETRY_SEC 604800.0   // NWS does not cover the location (outside the US): ask weekly
#endif
#define NWS_MIN_VALID_EPOCH 1704067200.0   // 2024-01-01Z: below this the clock is not set
#define NWS_MAX_VALID_EPOCH 4102444800.0   // 2100-01-01Z
#define NWS_LOCATION_SAME_DEG 0.005f       // stations found for a location this close still apply
#define NWS_TEMP_MIN_F -80.0
#define NWS_TEMP_MAX_F 140.0

// ============================================================================
// Dates (UTC, no mktime/TZ dependence): the parsing is NwsHttp.h's
// ============================================================================

// UTC epoch -> "YYYY-MM-DDTHH:MM:SSZ" (20 characters). Needs cap >= 21.
static inline bool nwsFormatIso8601(double epoch, char *out, size_t cap) {
  if (!out || cap < 21 || !(epoch >= 0.0 && epoch < NWS_MAX_VALID_EPOCH)) return false;
  const double whole = floor(epoch);
  const int32_t dn = (int32_t)floor(whole / 86400.0);
  const int32_t sod = (int32_t)(whole - (double)dn * 86400.0);
  int y, m, d;
  nwsCivilFromDays(dn, &y, &m, &d);
  const int n = snprintf(out, cap, "%04d-%02d-%02dT%02d:%02d:%02dZ", y, m, d, (int)(sod / 3600),
                         (int)((sod / 60) % 60), (int)(sod % 60));
  return n == 20;
}

// ============================================================================
// Values
// ============================================================================

// NWS quantities carry a WMO unit code ("wmoUnit:degC"). Returns false for an
// unknown unit, a non-finite value or a temperature outside NWS_TEMP_MIN_F..MAX_F.
static inline bool nwsTemperatureF(double value, const char *unitCode, float *outF) {
  if (!unitCode || !outF || !isfinite(value)) return false;
  const char *u = strrchr(unitCode, ':');
  u = u ? u + 1 : unitCode;
  double f;
  if (strcmp(u, "degC") == 0) {
    f = value * 9.0 / 5.0 + 32.0;
  } else if (strcmp(u, "degF") == 0) {
    f = value;
  } else if (strcmp(u, "K") == 0) {
    f = (value - 273.15) * 9.0 / 5.0 + 32.0;
  } else {
    return false;
  }
  if (!(f >= NWS_TEMP_MIN_F && f <= NWS_TEMP_MAX_F)) return false;
  *outF = (float)f;
  return true;
}

// NWS quality-control flags: X = rejected, B = judged bad. Every other flag
// (Z, C, S, V, Q, G, T) and a missing flag are accepted.
static inline bool nwsQualityUsable(const char *qc) {
  if (!qc || qc[0] == '\0' || qc[1] != '\0') return true;
  return qc[0] != 'X' && qc[0] != 'B';
}

static inline int16_t nwsTenths(float tempF) {
  return (int16_t)lround((double)tempF * 10.0);
}

static inline bool nwsValidStationId(const char *s) {
  if (!s) return false;
  size_t n = 0;
  for (; s[n] != '\0'; ++n) {
    const char c = s[n];
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
    if (n + 1 >= NWS_STATION_ID_MAX) return false;
  }
  return n >= 3;
}

// Client UIDs are written into the saved file without escaping, so only these characters are kept
static inline bool nwsValidUid(const char *s) {
  if (!s || s[0] == '\0') return false;
  for (size_t n = 0; s[n] != '\0'; ++n) {
    const char c = s[n];
    if (n + 1 >= NWS_UID_MAX) return false;
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ':' ||
          c == '-' || c == '_' || c == '.')) {
      return false;
    }
  }
  return true;
}

// ============================================================================
// Request paths
// ============================================================================

// NWS answers coordinates with more than 4 decimals with a 301, so exactly 4 are sent
static inline bool nwsPointsPath(char *out, size_t cap, float lat, float lon) {
  if (!out || !(lat >= -90.0f && lat <= 90.0f && lon >= -180.0f && lon <= 180.0f)) return false;
  if (lat == 0.0f && lon == 0.0f) return false;
  const int n = snprintf(out, cap, "/points/%.4f,%.4f", (double)lat, (double)lon);
  return n > 0 && (size_t)n < cap;
}

// "https://api.weather.gov/gridpoints/LWX/97,71/stations" -> "/gridpoints/LWX/97,71/stations?limit=2".
// Only a path on NWS_HOST made of [A-Za-z0-9/,._-] (no "..") is accepted.
static inline bool nwsStationsPathFromUrl(const char *url, char *out, size_t cap) {
  static const char kOrigin[] = "https://" NWS_HOST;
  if (!url || !out || strncmp(url, kOrigin, sizeof(kOrigin) - 1) != 0) return false;
  const char *path = url + sizeof(kOrigin) - 1;
  if (path[0] != '/' || strstr(path, "..") != nullptr) return false;  // also rejects "api.weather.gov.example"
  for (const char *p = path; *p; ++p) {
    const char c = *p;
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '/' ||
          c == ',' || c == '.' || c == '_' || c == '-')) {
      return false;
    }
  }
  const int n = snprintf(out, cap, "%s?limit=%d", path, NWS_STATIONS);
  return n > 0 && (size_t)n < cap;
}

static inline bool nwsObservationsPath(char *out, size_t cap, const char *station, double start, double end) {
  char s[24], e[24];
  if (!out || !nwsValidStationId(station) || !(end >= start)) return false;
  if (!nwsFormatIso8601(start, s, sizeof(s)) || !nwsFormatIso8601(end, e, sizeof(e))) return false;
  const int n = snprintf(out, cap, "/stations/%s/observations?start=%s&end=%s", station, s, e);
  return n > 0 && (size_t)n < cap;
}

// ============================================================================
// NWS responses (parsed with these filters so only the needed fields are kept)
// ============================================================================

static inline void nwsPointsFilter(JsonDocument &f) {
  f.clear();
  f["properties"]["observationStations"] = true;
}

static inline bool nwsParsePoints(JsonVariantConst root, char *stationsPath, size_t cap) {
  const char *url = root["properties"]["observationStations"].as<const char *>();
  return nwsStationsPathFromUrl(url, stationsPath, cap);
}

static inline void nwsStationsFilter(JsonDocument &f) {
  f.clear();
  f["features"][0]["properties"]["stationIdentifier"] = true;
}

// Copies up to max valid station ids, in the order NWS lists them (nearest first)
static inline uint8_t nwsParseStations(JsonVariantConst root, char out[][NWS_STATION_ID_MAX], uint8_t max) {
  uint8_t n = 0;
  JsonArrayConst features = root["features"].as<JsonArrayConst>();
  for (JsonVariantConst f : features) {
    if (n >= max) break;
    const char *id = f["properties"]["stationIdentifier"].as<const char *>();
    if (!nwsValidStationId(id)) continue;
    bool dup = false;
    for (uint8_t i = 0; i < n; ++i) dup = dup || strcmp(out[i], id) == 0;
    if (dup) continue;
    snprintf(out[n], NWS_STATION_ID_MAX, "%s", id);
    n++;
  }
  return n;
}

static inline void nwsObservationsFilter(JsonDocument &f) {
  f.clear();
  JsonObject p = f["features"][0]["properties"].to<JsonObject>();
  p["timestamp"] = true;
  JsonObject t = p["temperature"].to<JsonObject>();
  t["value"] = true;
  t["unitCode"] = true;
  t["qualityControl"] = true;
}

// The usable observation nearest target, at most maxDiff seconds away (the earlier one on a tie).
static inline bool nwsNearestObservation(JsonVariantConst root, double target, double maxDiff, float *tempF,
                                         double *obsEpoch) {
  bool found = false;
  double bestDiff = 0.0, bestTs = 0.0;
  float bestF = 0.0f;
  JsonArrayConst features = root["features"].as<JsonArrayConst>();
  for (JsonVariantConst f : features) {
    JsonVariantConst p = f["properties"];
    double ts;
    if (!nwsParseIso8601(p["timestamp"].as<const char *>(), &ts)) continue;
    const double diff = fabs(ts - target);
    if (!(diff <= maxDiff)) continue;
    JsonVariantConst t = p["temperature"];
    if (!t["value"].is<double>() || !nwsQualityUsable(t["qualityControl"].as<const char *>())) continue;
    float value;
    if (!nwsTemperatureF(t["value"].as<double>(), t["unitCode"].as<const char *>(), &value)) continue;
    if (!found || diff < bestDiff || (diff == bestDiff && ts < bestTs)) {
      found = true;
      bestDiff = diff;
      bestTs = ts;
      bestF = value;
    }
  }
  if (found) {
    if (tempF) *tempF = bestF;
    if (obsEpoch) *obsEpoch = bestTs;
  }
  return found;
}

// ============================================================================
// Per-client store
// ============================================================================

struct NwsClientTemp {
  char uid[NWS_UID_MAX];
  char stations[NWS_STATIONS][NWS_STATION_ID_MAX];  // nearest first; "" = not looked up
  float stationsLat, stationsLon;                   // the location they were found for
  uint32_t stationsEpoch;                           // when they were found
  uint16_t count;                                   // samples, oldest first
  uint32_t sampleEpoch[NWS_TEMP_SAMPLES];           // observation time
  int16_t sampleTenthsF[NWS_TEMP_SAMPLES];          // tenths of a degree F
  // Readings that need no more lookups: NWS had no observation for them, or their
  // sample could not be kept. Each mark settles the readings within
  // NWS_SETTLED_COVER_SEC of it, so a reading that arrives late (older than ones
  // already settled) is still looked up. When the marks are full the oldest one is
  // folded into settledThrough, which settles every reading at or before the end of
  // its window; that takes more than NWS_SETTLED_MARKS unmatched readings within
  // NWS's seven days.
  uint32_t settled[NWS_SETTLED_MARKS];  // 0 = free
  uint32_t settledThrough;
  // When the client last reported a move from a location it had reported before (0 =
  // never). Readings before it are settled, and samples before it cover no reading after it.
  uint32_t movedAt;
  uint32_t lastLocationRequest;  // when the client was last asked for its location
  uint32_t retryAfter;           // no request for this client before this epoch
  bool uncovered;                // /points answered 404: NWS does not cover the location
  uint8_t failStreak;            // RAM only; the others are saved (retryAfter only while uncovered)
};

struct NwsTempStore {
  NwsClientTemp clients[NWS_TEMP_MAX_CLIENTS];
  uint8_t count;
};

static inline NwsClientTemp *nwsFindClient(NwsTempStore &s, const char *uid) {
  if (!uid) return nullptr;
  for (uint8_t i = 0; i < s.count; ++i) {
    if (strcmp(s.clients[i].uid, uid) == 0) return &s.clients[i];
  }
  return nullptr;
}

static inline const NwsClientTemp *nwsFindClient(const NwsTempStore &s, const char *uid) {
  return nwsFindClient(const_cast<NwsTempStore &>(s), uid);
}

static inline NwsClientTemp *nwsFindOrAddClient(NwsTempStore &s, const char *uid) {
  NwsClientTemp *c = nwsFindClient(s, uid);
  if (c || !nwsValidUid(uid) || s.count >= NWS_TEMP_MAX_CLIENTS) return c;
  c = &s.clients[s.count++];
  memset(c, 0, sizeof(*c));
  snprintf(c->uid, sizeof(c->uid), "%s", uid);
  return c;
}

static inline bool nwsForgetClient(NwsTempStore &s, const char *uid) {
  for (uint8_t i = 0; i < s.count; ++i) {
    if (strcmp(s.clients[i].uid, uid) != 0) continue;
    for (uint8_t j = i; j + 1 < s.count; ++j) memcpy(&s.clients[j], &s.clients[j + 1], sizeof(NwsClientTemp));
    s.count--;
    memset(&s.clients[s.count], 0, sizeof(NwsClientTemp));
    return true;
  }
  return false;
}

static inline uint8_t nwsStationCount(const NwsClientTemp &c) {
  uint8_t n = 0;
  while (n < NWS_STATIONS && c.stations[n][0] != '\0') n++;
  return n;
}

static inline void nwsClearStations(NwsClientTemp &c) {
  memset(c.stations, 0, sizeof(c.stations));
  c.stationsLat = c.stationsLon = 0.0f;
  c.stationsEpoch = 0;
}

static inline void nwsSetStations(NwsClientTemp &c, char ids[][NWS_STATION_ID_MAX], uint8_t n, float lat, float lon,
                                  double now) {
  nwsClearStations(c);
  for (uint8_t i = 0; i < n && i < NWS_STATIONS; ++i) snprintf(c.stations[i], NWS_STATION_ID_MAX, "%s", ids[i]);
  c.stationsLat = lat;
  c.stationsLon = lon;
  c.stationsEpoch = (uint32_t)now;
}

// Stations are known, were found for (about) this location, and are not due for a refresh
static inline bool nwsStationsCurrent(const NwsClientTemp &c, float lat, float lon, double now) {
  if (c.stations[0][0] == '\0' || c.stationsEpoch == 0) return false;
  if (!(fabsf(lat - c.stationsLat) <= NWS_LOCATION_SAME_DEG && fabsf(lon - c.stationsLon) <= NWS_LOCATION_SAME_DEG)) {
    return false;
  }
  const double age = now - (double)c.stationsEpoch;
  return age >= -3600.0 && age < NWS_STATION_REFRESH_SEC;
}

// Inserts in time order; an equal epoch replaces its value. When full, the
// oldest sample makes room, and a sample older than all of them is dropped.
// Returns true when the store changed.
static inline bool nwsAddSample(NwsClientTemp &c, uint32_t epoch, float tempF) {
  if (!((double)epoch >= NWS_MIN_VALID_EPOCH && (double)epoch < NWS_MAX_VALID_EPOCH)) return false;
  if (!((double)tempF >= NWS_TEMP_MIN_F && (double)tempF <= NWS_TEMP_MAX_F)) return false;
  const int16_t tenths = nwsTenths(tempF);
  uint16_t i = c.count;
  while (i > 0 && c.sampleEpoch[i - 1] > epoch) i--;
  if (i > 0 && c.sampleEpoch[i - 1] == epoch) {
    if (c.sampleTenthsF[i - 1] == tenths) return false;
    c.sampleTenthsF[i - 1] = tenths;
    return true;
  }
  if (c.count >= NWS_TEMP_SAMPLES) {
    if (i == 0) return false;  // older than everything kept
    memmove(&c.sampleEpoch[0], &c.sampleEpoch[1], (size_t)(i - 1) * sizeof(c.sampleEpoch[0]));
    memmove(&c.sampleTenthsF[0], &c.sampleTenthsF[1], (size_t)(i - 1) * sizeof(c.sampleTenthsF[0]));
    i--;
  } else {
    memmove(&c.sampleEpoch[i + 1], &c.sampleEpoch[i], (size_t)(c.count - i) * sizeof(c.sampleEpoch[0]));
    memmove(&c.sampleTenthsF[i + 1], &c.sampleTenthsF[i], (size_t)(c.count - i) * sizeof(c.sampleTenthsF[0]));
    c.count++;
  }
  c.sampleEpoch[i] = epoch;
  c.sampleTenthsF[i] = tenths;
  return true;
}

static inline bool nwsSampleNear(const NwsClientTemp &c, double t, double within) {
  for (uint16_t i = 0; i < c.count; ++i) {
    if (fabs((double)c.sampleEpoch[i] - t) <= within) return true;
  }
  return false;
}

// A stored sample covers reading time t: one is within NWS_OBS_MATCH_SEC of it and from
// the same location. Samples from before the client moved cover no reading after the move.
static inline bool nwsSampleCovers(const NwsClientTemp &c, double t) {
  const bool afterMove = c.movedAt != 0 && t >= (double)c.movedAt;
  for (uint16_t i = 0; i < c.count; ++i) {
    if (afterMove && c.sampleEpoch[i] < c.movedAt) continue;
    if (fabs((double)c.sampleEpoch[i] - t) <= NWS_OBS_MATCH_SEC) return true;
  }
  return false;
}

static inline bool nwsIsSettled(const NwsClientTemp &c, double t) {
  if (t <= (double)c.settledThrough) return true;
  for (uint8_t i = 0; i < NWS_SETTLED_MARKS; ++i) {
    if (c.settled[i] != 0 && fabs((double)c.settled[i] - t) <= NWS_SETTLED_COVER_SEC) return true;
  }
  return false;
}

// Marks reading time t as needing no more lookups. A mark older than NWS keeps
// observations, or whose whole window is under the watermark, is reused first;
// otherwise, when all are taken, the oldest mark is folded into settledThrough,
// which then covers that mark's whole window.
static inline void nwsSettle(NwsClientTemp &c, double t, double now) {
  if (!(t >= NWS_MIN_VALID_EPOCH && t < NWS_MAX_VALID_EPOCH) || nwsIsSettled(c, t)) return;
  uint8_t slot = NWS_SETTLED_MARKS;
  uint8_t oldest = 0;
  for (uint8_t i = 0; i < NWS_SETTLED_MARKS; ++i) {
    const uint32_t m = c.settled[i];
    if (m == 0 || (double)m + NWS_SETTLED_COVER_SEC <= (double)c.settledThrough ||
        now - (double)m > NWS_OBS_MAX_AGE_SEC + NWS_SETTLED_COVER_SEC) {
      slot = i;  // free, already under the watermark, or too old to matter
      break;
    }
    if (m < c.settled[oldest]) oldest = i;
  }
  if (slot == NWS_SETTLED_MARKS) {
    const double through = (double)c.settled[oldest] + NWS_SETTLED_COVER_SEC;
    if (through > (double)c.settledThrough) c.settledThrough = (uint32_t)through;
    slot = oldest;
  }
  c.settled[slot] = (uint32_t)t;
}

// A reading at time t should be matched now: observations for it have had time to
// be published, NWS still keeps them, no stored sample covers it, and it is not settled.
static inline bool nwsReadingNeedsTemp(const NwsClientTemp &c, double t, double now) {
  if (!(t >= NWS_MIN_VALID_EPOCH && t < NWS_MAX_VALID_EPOCH) || !(now >= NWS_MIN_VALID_EPOCH)) return false;
  const double age = now - t;
  if (!(age >= NWS_OBS_SETTLE_SEC && age <= NWS_OBS_MAX_AGE_SEC)) return false;
  return !nwsIsSettled(c, t) && !nwsSampleCovers(c, t);
}

// Where an observation request for reading time t starts: NWS_OBS_MATCH_SEC before it,
// but not before the client's move when t is after it (those are the old location's).
static inline double nwsObservationStart(const NwsClientTemp &c, double t) {
  const double start = t - NWS_OBS_MATCH_SEC;
  if (c.movedAt != 0 && t >= (double)c.movedAt && start < (double)c.movedAt) return (double)c.movedAt;
  return start;
}

// ============================================================================
// Scheduling
// ============================================================================

enum NwsAction : uint8_t {
  NWS_ACT_NONE = 0,
  NWS_ACT_REQUEST_LOCATION,  // ask the client for its location (a Notecard note, not a web request)
  NWS_ACT_FIND_STATIONS,     // /points, then the stations list
  NWS_ACT_FETCH_OBS          // observations around the oldest reading that needs a temperature
};

static inline NwsAction nwsPlan(const NwsClientTemp &c, bool hasLocation, float lat, float lon, bool readingWaiting,
                                double now) {
  if (!readingWaiting || !(now >= NWS_MIN_VALID_EPOCH)) return NWS_ACT_NONE;
  if (now < (double)c.retryAfter) return NWS_ACT_NONE;
  if (!hasLocation) {
    // Once a day; a request time more than an hour ahead means the clock was wrong then
    const double since = now - (double)c.lastLocationRequest;
    const bool due = c.lastLocationRequest == 0 || since >= NWS_LOCATION_REQUEST_SEC || since < -3600.0;
    return due ? NWS_ACT_REQUEST_LOCATION : NWS_ACT_NONE;
  }
  if (!nwsStationsCurrent(c, lat, lon, now)) return NWS_ACT_FIND_STATIONS;
  return NWS_ACT_FETCH_OBS;
}

static inline double nwsRetryDelay(uint8_t failStreak) {
  double d = NWS_RETRY_BASE_SEC;
  for (uint8_t i = 1; i < failStreak && d < NWS_RETRY_MAX_SEC; ++i) d *= 2.0;
  return d < NWS_RETRY_MAX_SEC ? d : NWS_RETRY_MAX_SEC;
}

static inline void nwsNoteFailure(NwsClientTemp &c, double now) {
  if (c.failStreak < 255) c.failStreak++;
  c.retryAfter = (uint32_t)(now + nwsRetryDelay(c.failStreak));
}

static inline void nwsNoteSuccess(NwsClientTemp &c) {
  c.failStreak = 0;
  c.retryAfter = 0;
}

static inline void nwsNoteUncovered(NwsClientTemp &c, double now) {
  c.uncovered = true;
  nwsClearStations(c);
  c.failStreak = 0;
  c.retryAfter = (uint32_t)(now + NWS_UNCOVERED_RETRY_SEC);
}

// The client reported a new location (or its first): find its stations again, at once
static inline void nwsNoteLocationChanged(NwsClientTemp &c) {
  nwsClearStations(c);
  c.uncovered = false;
  c.failStreak = 0;
  c.retryAfter = 0;
}

// The client moved, at now, from a location it had reported before. Its stations are
// found again; the readings before the move are settled (the old stations are gone and
// the new ones are elsewhere), and its samples from before the move, which stay on the
// chart, cover no reading after it.
static inline void nwsNoteMoved(NwsClientTemp &c, double now) {
  nwsNoteLocationChanged(c);
  if (!(now >= NWS_MIN_VALID_EPOCH && now < NWS_MAX_VALID_EPOCH)) return;
  c.movedAt = (uint32_t)now;
  if (c.movedAt > c.settledThrough) c.settledThrough = c.movedAt;
  memset(c.settled, 0, sizeof(c.settled));  // a mark's window may reach past the move
}

// The observation at obsEpoch matched reading time t. Returns true when the store
// changed. A sample the store cannot keep (full of newer ones, or from before the
// client moved while t is after) settles t instead, so it is not asked about again.
static inline bool nwsNoteMatched(NwsClientTemp &c, double t, uint32_t obsEpoch, float tempF, double now) {
  c.failStreak = 0;
  c.retryAfter = 0;
  const bool oldLocation = c.movedAt != 0 && obsEpoch < c.movedAt && t >= (double)c.movedAt;
  bool changed = !oldLocation && nwsAddSample(c, obsEpoch, tempF);
  if (!nwsSampleCovers(c, t) && !nwsIsSettled(c, t)) {
    nwsSettle(c, t, now);
    changed = true;
  }
  return changed;
}

// The observations came back but none matched reading time t. A young reading
// is asked again later (observations are published late); an older one is left
// without a temperature. Returns true when t was settled (the store changed).
static inline bool nwsNoteNoMatch(NwsClientTemp &c, double t, double now) {
  c.failStreak = 0;
  if (now - t < NWS_OBS_EMPTY_RETRY_SEC) {
    c.retryAfter = (uint32_t)(now + NWS_OBS_EMPTY_WAIT_SEC);
    return false;
  }
  c.retryAfter = 0;
  nwsSettle(c, t, now);
  return true;
}

// ============================================================================
// Saved file:
//   [{"c":uid,"st":["KDCA","KCGS"],"sl":[lat,lon],"se":epoch,"sb":epoch,"sd":[epoch,...],
//     "mv":epoch,"lr":epoch,"ux":epoch,"t":[[epoch,tenthsF],...]},...]
// st/sl/se: the stations, the location they were found for and when; sb: settledThrough;
// sd: the settled marks; mv: movedAt; lr: lastLocationRequest; ux: present while NWS does
// not cover the location, when to ask again; t: the samples, oldest first.
// ============================================================================

struct NwsOut {
  char *buf;
  size_t cap, len;
  void putf(const char *fmt, ...) __attribute__((format(printf, 2, 3))) {
    va_list ap;
    va_start(ap, fmt);
    char *dst = (buf && len < cap) ? buf + len : nullptr;
    const size_t room = dst ? cap - len : 0;
    const int n = vsnprintf(dst, room, fmt, ap);
    va_end(ap);
    if (n > 0) len += (size_t)n;
  }
};

// Writes the store as JSON into out (NUL-terminated when cap > 0) and returns the
// full length, as snprintf does; call with out = nullptr to measure. Clients with
// nothing to keep (no stations, samples, settled readings, move, location request or
// uncovered status) are left out.
static inline size_t nwsSerializeStore(const NwsTempStore &s, char *out, size_t cap) {
  NwsOut o = {out, cap, 0};
  if (out && cap > 0) out[0] = '\0';
  o.putf("[");
  bool first = true;
  for (uint8_t i = 0; i < s.count; ++i) {
    const NwsClientTemp &c = s.clients[i];
    const uint8_t ns = nwsStationCount(c);
    uint8_t marks = 0;
    for (uint8_t k = 0; k < NWS_SETTLED_MARKS; ++k) marks += (c.settled[k] != 0) ? 1 : 0;
    const bool uncovered = c.uncovered && c.retryAfter != 0;
    if (!nwsValidUid(c.uid) || (ns == 0 && c.count == 0 && c.settledThrough == 0 && marks == 0 && c.movedAt == 0 &&
                                c.lastLocationRequest == 0 && !uncovered)) {
      continue;
    }
    o.putf("%s{\"c\":\"%s\"", first ? "" : ",", c.uid);
    first = false;
    if (ns > 0) {
      o.putf(",\"st\":[");
      for (uint8_t k = 0; k < ns; ++k) o.putf("%s\"%s\"", k ? "," : "", c.stations[k]);
      o.putf("],\"sl\":[%.4f,%.4f],\"se\":%lu", (double)c.stationsLat, (double)c.stationsLon,
             (unsigned long)c.stationsEpoch);
    }
    if (c.settledThrough != 0) o.putf(",\"sb\":%lu", (unsigned long)c.settledThrough);
    if (marks > 0) {
      o.putf(",\"sd\":[");
      bool firstMark = true;
      for (uint8_t k = 0; k < NWS_SETTLED_MARKS; ++k) {
        if (c.settled[k] == 0) continue;
        o.putf("%s%lu", firstMark ? "" : ",", (unsigned long)c.settled[k]);
        firstMark = false;
      }
      o.putf("]");
    }
    if (c.movedAt != 0) o.putf(",\"mv\":%lu", (unsigned long)c.movedAt);
    if (c.lastLocationRequest != 0) o.putf(",\"lr\":%lu", (unsigned long)c.lastLocationRequest);
    if (uncovered) o.putf(",\"ux\":%lu", (unsigned long)c.retryAfter);
    o.putf(",\"t\":[");
    for (uint16_t k = 0; k < c.count; ++k) {
      o.putf("%s[%lu,%d]", k ? "," : "", (unsigned long)c.sampleEpoch[k], (int)c.sampleTenthsF[k]);
    }
    o.putf("]}");
  }
  o.putf("]");
  return o.len;
}

// A saved epoch is usable: in range, and at most `ahead` seconds after now (now <= 0: no check)
static inline bool nwsSavedEpochOk(double v, double now, double ahead) {
  return v >= NWS_MIN_VALID_EPOCH && v < NWS_MAX_VALID_EPOCH && !(now > 0.0 && v > now + ahead);
}

// Replaces the store with the clients in arr. Bad entries and values are
// skipped; times later than now + 1 h are dropped (now <= 0: no check), and an
// uncovered client's next request no later than now + NWS_UNCOVERED_RETRY_SEC.
static inline uint8_t nwsLoadStore(NwsTempStore &s, JsonArrayConst arr, double now) {
  memset(&s, 0, sizeof(s));
  for (JsonVariantConst e : arr) {
    const char *uid = e["c"].as<const char *>();
    if (!nwsValidUid(uid) || nwsFindClient(s, uid)) continue;
    NwsClientTemp *c = nwsFindOrAddClient(s, uid);
    if (!c) break;
    char ids[NWS_STATIONS][NWS_STATION_ID_MAX];
    uint8_t n = 0;
    for (JsonVariantConst id : e["st"].as<JsonArrayConst>()) {
      if (n >= NWS_STATIONS) break;
      const char *v = id.as<const char *>();
      if (nwsValidStationId(v)) snprintf(ids[n++], NWS_STATION_ID_MAX, "%s", v);
    }
    const float lat = e["sl"][0] | 0.0f;
    const float lon = e["sl"][1] | 0.0f;
    const double se = e["se"] | 0.0;
    if (n > 0 && se >= NWS_MIN_VALID_EPOCH && se < NWS_MAX_VALID_EPOCH && (lat != 0.0f || lon != 0.0f)) {
      nwsSetStations(*c, ids, n, lat, lon, se);
    }
    const double sb = e["sb"] | 0.0;
    if (nwsSavedEpochOk(sb, now, 3600.0)) c->settledThrough = (uint32_t)sb;
    const double mv = e["mv"] | 0.0;
    if (nwsSavedEpochOk(mv, now, 3600.0)) c->movedAt = (uint32_t)mv;
    const double lr = e["lr"] | 0.0;
    if (nwsSavedEpochOk(lr, now, 3600.0)) c->lastLocationRequest = (uint32_t)lr;
    const double ux = e["ux"] | 0.0;
    if (nwsSavedEpochOk(ux, now, NWS_UNCOVERED_RETRY_SEC)) {
      c->uncovered = true;
      c->retryAfter = (uint32_t)ux;
    }
    uint8_t marks = 0;
    for (JsonVariantConst m : e["sd"].as<JsonArrayConst>()) {
      if (marks >= NWS_SETTLED_MARKS) break;
      if (!m.is<uint32_t>()) continue;
      const double v = (double)m.as<uint32_t>();
      if (v >= NWS_MIN_VALID_EPOCH && v < NWS_MAX_VALID_EPOCH && !(now > 0.0 && v > now + 3600.0)) {
        c->settled[marks++] = (uint32_t)v;
      }
    }
    for (JsonVariantConst p : e["t"].as<JsonArrayConst>()) {
      if (!p[0].is<uint32_t>() || !p[1].is<int>()) continue;
      const uint32_t ts = p[0].as<uint32_t>();
      if (now > 0.0 && (double)ts > now + 3600.0) continue;
      const int tenths = p[1].as<int>();
      nwsAddSample(*c, ts, (float)tenths / 10.0f);
    }
  }
  return s.count;
}

// stdio reader for deserializeJson (ArduinoJson custom-reader contract)
struct NwsFileReader {
  FILE *f;
  int read() {
    const int c = fgetc(f);
    return c == EOF ? -1 : c;
  }
  size_t readBytes(char *dst, size_t n) { return fread(dst, 1, n, f); }
};

#endif  // TANKALARM_NWS_TEMPERATURE_H
