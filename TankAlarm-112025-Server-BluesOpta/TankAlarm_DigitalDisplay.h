// TankAlarm_DigitalDisplay.h - how the server shows digital (float switch) sensors (C-A04 B4-B8,
// relay/float project S3). Pure: ArduinoJson and C headers only, host-tested in
// tests/host/digital_display.
//
// A float's reading is 1.0 (activated) or 0.0 (not activated); the dashboard shows it as ON/OFF
// with the threshold of formatSwitch (value > 0.5). Its alarm types are "triggered" and
// "not_triggered", both carried on the client's high latch.

#ifndef TANKALARM_DIGITAL_DISPLAY_H
#define TANKALARM_DIGITAL_DISPLAY_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ArduinoJson.h>

static inline bool isDigitalSensorType(const char *sensorType) {
  return sensorType != nullptr && strcmp(sensorType, "digital") == 0;
}

// Same threshold as the dashboard's formatSwitch() (value > 0.5). For a value that is there: a
// missing one (NaN) would read as OFF, so the texts go through sensorValueText().
static inline const char *digitalStateText(float value) {
  return (value > 0.5f) ? "ON" : "OFF";
}

// What an SMS or an email says of a sensor's last value: "31.7 psi", a float's state ("ON" or
// "OFF"), or "no reading yet" where no note has brought one. The record then holds a NaN; the pages
// get it as null (ArduinoJson writes it so) and show '--'.
static inline void sensorValueText(const char *sensorType, float value, const char *unit, char *out,
                                   size_t size) {
  if (!isfinite(value)) {
    snprintf(out, size, "no reading yet");
  } else if (isDigitalSensorType(sensorType)) {
    snprintf(out, size, "%s", digitalStateText(value));
  } else {
    snprintf(out, size, "%.1f %s", value, (unit != nullptr && unit[0] != '\0') ? unit : "in");
  }
}

// Sensor type to classify a missed alarm with in the daily reconcile: the first non-empty of
// reportSt (the "st" of this report's sensors[] entry for the same k), configSensor (the sensor's
// "sensor" in the cached config) and recordType (the server's record, which can be empty or stale
// until the report's sensors[] loop refreshes it). Only its digital-ness is used: the config and
// "st" spell some analog types differently ("current" vs "currentLoop").
static inline const char *dailyReconcileSensorType(const char *reportSt, const char *configSensor,
                                                   const char *recordType) {
  if (reportSt != nullptr && reportSt[0] != '\0') return reportSt;
  if (configSensor != nullptr && configSensor[0] != '\0') return configSensor;
  return (recordType != nullptr) ? recordType : "";
}

// Alarm type to record when the daily report shows an alarm the server missed.
// 1. The note type ("y", added by CL-5) is trusted when the sensor type is digital or not known
//    yet, whichever channel latched: a conforming client sends "y" only on a float's alarms[]
//    entry, and a float latches only on the high channel (for "triggered" and "not_triggered"
//    alike), so "y" always comes with hi:true. Gating "y" on highLatched would only change the
//    impossible lo:true case, and would then record a float as "low". A stray float type on a
//    known non-digital sensor is ignored and falls through to high/low.
// 2. With no usable "y" (older clients), a digital sensor's high latch takes its type from
//    configTrigger, the sensor's "digitalTrigger" in the client's cached config: "not_activated"
//    gives "not_triggered", anything else (including an unknown config) "triggered", the client
//    default. This fallback needs highLatched because a lone low latch is never a float.
// 3. Anything else keeps high/low.
static inline const char *dailyReconcileAlarmType(const char *y, const char *sensorType, bool highLatched,
                                                  const char *configTrigger) {
  const bool typeUnknown = (sensorType == nullptr || sensorType[0] == '\0');
  if (y != nullptr && (strcmp(y, "triggered") == 0 || strcmp(y, "not_triggered") == 0) &&
      (typeUnknown || isDigitalSensorType(sensorType))) {
    return y;
  }
  if (highLatched && isDigitalSensorType(sensorType)) {
    return (configTrigger != nullptr && strcmp(configTrigger, "not_activated") == 0) ? "not_triggered"
                                                                                    : "triggered";
  }
  return highLatched ? "high" : "low";
}

// R03: whether a daily report's sensors[] entry is filed in history. The test is that a value is
// present, never the value itself: a real 0 (empty tank at 4.00 mA, 0 psi, float OFF, engine at
// 0 rpm) is data and is admitted; a missing reading is a gap and stays out (history is never
// filled). hasT: the entry carries its own acquisition time "t" (no fallback to the report time).
// trustLevel: handleDaily's Fix 8 check (not a faulted/reused current-loop value). A current-loop
// entry needs a raw mA ("ma"/"sensorMa") that is a reading, 3.6 to 21 mA (maInRange, from the
// sketch's loopCurrentIsReading(), as in handleTelemetry; a failed read carries "fault" and no
// "ma"); any other type needs "lvl", "fl" or "rm". Re-filing an old value
// is prevented by the per-sensor "t" and the history ring's acquisition-time dedupe.
static inline bool dailyReadingAdmissible(const char *sensorType, bool hasT, bool trustLevel,
                                          bool maPresent, bool maInRange, bool valuePresent) {
  if (!hasT || !trustLevel) return false;
  if (sensorType != nullptr && strcmp(sensorType, "currentLoop") == 0) return maPresent && maInRange;
  return valuePresent;
}

// R02: lastUpdateEpoch for a record the daily missed-alarm reconcile has just created (it holds
// only the server clock). sensorTime is this part's "t" for the alarm's k (0 when this part has
// no t for k: the client can send a metadata-only part 0 and put k in a later part); reportTime
// is the report time. Without a sensorTime the record holds reportTime and *pending is set, so
// the sensors[] loop for k writes the reading's own time even when older (dailyUpdateTimeWins).
static inline double dailyReconcileCreatedTime(double sensorTime, double reportTime, bool *pending) {
  const bool known = sensorTime > 0.0;
  if (pending != nullptr) *pending = !known;
  return known ? sensorTime : reportTime;
}

// R02: whether handleDaily's sensors[] loop writes a reading time `now` over a record's
// lastUpdateEpoch `last`. A reading time never moves the time back (a telemetry reply handled
// first can be newer, and going back would bring back an update request's badge), except over a
// time that is not a reading's: a record the loop's own upsert just made (created: server clock)
// or one the reconcile made without k's time (pending: report time).
static inline bool dailyUpdateTimeWins(bool created, bool pending, double now, double last) {
  return created || pending || now > last;
}

// True when an alarm note carries a reading. Diagnostic, sensor-recovered and config-push clear
// notes carry none; resolveLevel() returns 0 for them, which must not overwrite the last value.
static inline bool alarmNoteCarriesValue(JsonObjectConst note) {
  return !note["lvl"].isNull() || !note["fl"].isNull() || !note["rm"].isNull() ||
         !note["ma"].isNull() || !note["sensorMa"].isNull();
}

// For the stale "sensor-stuck" self-clear: whether stuck detection counts as disabled for this config
// sensor. A float's does (floats are exempt: a float that holds its state is normal), but only where
// the sensor reports as a float or names no type (reportedType): the stored configuration can be ahead
// of the client, and until a sensor that reports as analog has become the float, its alarm is a real
// one. Any other sensor's does when the flag is off; a missing flag keeps today's meaning (disabled).
static inline bool configSensorStuckDisabled(JsonObjectConst sensorCfg, const char *reportedType) {
  const char *sensor = sensorCfg["sensor"] | "";
  if (isDigitalSensorType(sensor)) {
    return reportedType == nullptr || reportedType[0] == '\0' || isDigitalSensorType(reportedType);
  }
  return !(sensorCfg["stuckDetection"] | false);
}

#endif  // TANKALARM_DIGITAL_DISPLAY_H
