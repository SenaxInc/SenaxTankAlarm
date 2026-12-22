// Host tests for the figure that a loop current stands for. It is worked out twice: by the client
// for its alarms (loopCurrentToReading()), and by the server for the dashboard, the history, the
// daily email and the viewer from the current that the client sends (resolveLevel(),
// convertMaToLevelWithTemp()). The two have to agree for every sensor that the configuration page
// can make, or the dashboard shows one level while the client alarms on another.
//
// Neither is copied into this file: both are lifted out of the sketches when the suite is built,
// the client's with its reading of the configuration. The server reads the same text, which stands
// in a snapshot below, as the page sent it.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include <ArduinoJson.h>

#include "Arduino.h"

#include "TankAlarm_Config.h"
#include "TankAlarm_Utils.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                          \
  do {                                                       \
    ++checks;                                                \
    if (!(cond)) {                                           \
      ++failures;                                            \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    }                                                        \
  } while (0)

// The client -----------------------------------------------------------------------------------
namespace client {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include <client_level_lifted.inc>
#pragma GCC diagnostic pop

// What the client reads at `milliamps` with this sensor of a configuration.
static float reading(JsonObjectConst sensor, float milliamps) {
  MonitorConfig mon;
  initMonitorDefaults(mon, 0);
  parseMonitorFromJson(mon, sensor, 0);
  return loopCurrentToReading(mon, milliamps);
}
}  // namespace client

// The server -----------------------------------------------------------------------------------
namespace server {
#define TEMPERATURE_UNAVAILABLE -999.0f
static const float TEMP_REFERENCE_F = 70.0f;

// Its records, of the one client and sensor that the tests have.
struct SensorCalibration {
  float learnedSlope;
  float learnedOffset;
  float learnedTempCoef;
  bool hasLearnedCalibration;
  bool hasTempCompensation;
  double lastCalibrationEpoch;
};
struct ClientConfigSnapshot {
  char payload[4096];
};
static SensorCalibration gCalibration;
static ClientConfigSnapshot gSnapshot;
static bool gCalibrationThere = false;
static bool gSnapshotThere = false;
static float gTemperature = TEMPERATURE_UNAVAILABLE;
static SensorCalibration *findSensorCalibration(const char *, uint8_t) {
  return gCalibrationThere ? &gCalibration : nullptr;
}
static ClientConfigSnapshot *findClientConfigSnapshot(const char *) { return gSnapshotThere ? &gSnapshot : nullptr; }
static float getCachedTemperature(const char *) { return gTemperature; }

#include <server_level_lifted.inc>
}  // namespace server

static const char *const kUid = "dev:000000000000001";

// The level the server shows for a note of the client with this current.
static float shown(float milliamps, uint32_t calibrationVersion = 0) {
  JsonDocument note;
  note["ma"] = milliamps;
  if (calibrationVersion != 0) {
    note["cv"] = calibrationVersion;
  }
  return server::resolveLevel(kUid, 1, "currentLoop", note.as<JsonObjectConst>());
}

// A configuration of one sensor, as the page sends it: what the server keeps and the client gets.
static void configure(JsonDocument &config, const char *sensorKeys) {
  const std::string text =
      std::string("{\"sensors\":[{\"id\":\"A\",\"name\":\"North\",\"number\":1,\"sensor\":\"currentLoop\","
                  "\"loopChannel\":0,") + sensorKeys + "}]}";
  const DeserializationError error = deserializeJson(config, text);
  CHECK(!error);
  CHECK(text.size() < sizeof(server::gSnapshot.payload));
  strlcpy(server::gSnapshot.payload, text.c_str(), sizeof(server::gSnapshot.payload));
  server::gSnapshotThere = true;
  server::gCalibrationThere = false;
  server::gTemperature = TEMPERATURE_UNAVAILABLE;
}

// Whether the two agree, and with the figure expected where there is one (not NAN).
static bool agree(const char *what, float milliamps, float onClient, float onServer, float expected) {
  const float off = 0.001f + fabsf(onServer) * 1e-5f;
  if (fabsf(onClient - onServer) <= off && (isnan(expected) || fabsf(onServer - expected) <= off)) {
    return true;
  }
  printf("  %s at %.2f mA: the client has %.3f, the server shows %.3f, expected %.3f\n", what, milliamps,
         onClient, onServer, expected);
  return false;
}

// ---------------------------------------------------------------------------------------------
// Every sensor that the page can make
// ---------------------------------------------------------------------------------------------
static const float kCurrents[] = {3.6f, 3.8f, 4.0f, 4.01f, 7.3f, 12.0f, 16.5f, 19.99f, 20.0f, 20.4f, 21.0f};

static void clientAndServerAgree() {
  const char *const units[] = {"PSI", "bar", "kPa", "mbar", "inH2O", "m", "cm", "ft", "in", "furlong"};
  const char *const fluids[] = {"water", "diesel", "gasoline", "heatingOil", "propane", "lpg", "brine", "crudeOil",
                                "usedOil", "glycol50", "def", "adblue", "ethanol", "nectar"};
  char keys[400];
  int compared = 0;
  for (const char *monitorType : {"tank", "gas"}) {
    for (const char *loopType : {"pressure", "ultrasonic"}) {
      for (const char *unit : units) {
        for (const char *fluid : fluids) {
          for (float mount : {0.0f, 1.5f, 120.0f}) {
            for (float lowest : {0.0f, 0.5f, -14.7f}) {
              snprintf(keys, sizeof(keys),
                       "\"monitorType\":\"%s\",\"currentLoopType\":\"%s\",\"sensorRangeUnit\":\"%s\",\"fluidType\":\"%s\","
                       "\"sensorMountHeight\":%.1f,\"sensorRangeMin\":%.1f,\"sensorRangeMax\":10",
                       monitorType, loopType, unit, fluid, mount, lowest);
              JsonDocument config;
              configure(config, keys);
              const JsonObjectConst sensor = config["sensors"][0].as<JsonObjectConst>();
              for (float milliamps : kCurrents) {
                CHECK(agree(keys, milliamps, client::reading(sensor, milliamps), shown(milliamps), NAN));
                ++compared;
              }
            }
          }
        }
      }
    }
  }
  printf("  %d readings compared\n", compared);
}

// Figures worked out by hand, so that the two cannot be wrong together.
static void theFiguresAreRight() {
  const struct {
    const char *what;
    const char *keys;
    float milliamps;
    float expected;
  } cases[] = {
      {"0-5 PSI on water, half", "\"monitorType\":\"tank\",\"sensorRangeMax\":5,\"sensorRangeUnit\":\"PSI\"", 12.0f, 69.2f},
      {"the same 2 in above the bottom",
       "\"monitorType\":\"tank\",\"sensorRangeMax\":5,\"sensorRangeUnit\":\"PSI\",\"sensorMountHeight\":2", 12.0f, 71.2f},
      {"diesel stands higher", "\"monitorType\":\"tank\",\"sensorRangeMax\":5,\"sensorRangeUnit\":\"PSI\",\"fluidType\":\"diesel\"",
       12.0f, 81.4118f},
      {"a fluid's own gravity",
       "\"monitorType\":\"tank\",\"sensorRangeMax\":5,\"sensorRangeUnit\":\"PSI\",\"fluidType\":\"custom\","
       "\"fluidSpecificGravity\":0.8", 12.0f, 86.5f},
      {"a level probe of 0-10 m", "\"monitorType\":\"tank\",\"sensorRangeMax\":10,\"sensorRangeUnit\":\"m\"", 12.0f, 196.85f},
      {"a level probe of 0-15 ft", "\"monitorType\":\"tank\",\"sensorRangeMax\":15,\"sensorRangeUnit\":\"ft\"", 20.0f, 180.0f},
      {"ultrasonic 0-10 m, 120 in above the bottom, 1 m away",
       "\"monitorType\":\"tank\",\"currentLoopType\":\"ultrasonic\",\"sensorMountHeight\":120,\"sensorRangeMax\":10,"
       "\"sensorRangeUnit\":\"m\"", 5.6f, 80.63f},
      {"ultrasonic 0-10 ft", "\"monitorType\":\"tank\",\"currentLoopType\":\"ultrasonic\",\"sensorMountHeight\":120,"
       "\"sensorRangeMax\":10,\"sensorRangeUnit\":\"ft\"", 12.0f, 60.0f},
      {"ultrasonic 0-100 in", "\"monitorType\":\"tank\",\"currentLoopType\":\"ultrasonic\",\"sensorMountHeight\":120,"
       "\"sensorRangeMax\":100,\"sensorRangeUnit\":\"in\"", 12.0f, 70.0f},
      {"a wellhead's pressure", "\"monitorType\":\"gas\",\"sensorRangeMax\":50,\"sensorRangeUnit\":\"PSI\"", 14.17f, 31.7813f},
      {"a pressure in bar stays in bar", "\"monitorType\":\"gas\",\"sensorRangeMax\":10,\"sensorRangeUnit\":\"bar\"", 12.0f, 5.0f},
      // A little past an end of the range counts as that end.
      {"over the range: full", "\"monitorType\":\"tank\",\"sensorRangeMax\":5,\"sensorRangeUnit\":\"PSI\"", 20.4f, 138.4f},
      {"under the range: empty", "\"monitorType\":\"tank\",\"sensorRangeMax\":5,\"sensorRangeUnit\":\"PSI\",\"sensorMountHeight\":2",
       3.8f, 2.0f},
      {"ultrasonic under the range: full",
       "\"monitorType\":\"tank\",\"currentLoopType\":\"ultrasonic\",\"sensorMountHeight\":120,\"sensorRangeMax\":10,"
       "\"sensorRangeUnit\":\"ft\"", 3.8f, 120.0f},
  };
  for (const auto &c : cases) {
    JsonDocument config;
    configure(config, c.keys);
    const JsonObjectConst sensor = config["sensors"][0].as<JsonObjectConst>();
    CHECK(agree(c.what, c.milliamps, client::reading(sensor, c.milliamps), shown(c.milliamps), c.expected));
  }
}

// A learned calibration replaces the range, on both sides and for every kind of sensor.
static void aLearnedCalibrationIsUsedByBoth() {
  for (const char *monitorType : {"tank", "gas"}) {
    char keys[500];
    snprintf(keys, sizeof(keys),
             "\"monitorType\":\"%s\",\"sensorRangeMax\":50,\"sensorRangeUnit\":\"PSI\",\"calHasCal\":true,"
             "\"calSlope\":3.25,\"calOffset\":-12.5,\"calVersion\":1796515200", monitorType);
    JsonDocument config;
    configure(config, keys);
    server::gCalibration = {3.25f, -12.5f, 0.0f, true, false, 1796515200.0};
    server::gCalibrationThere = true;
    const JsonObjectConst sensor = config["sensors"][0].as<JsonObjectConst>();
    for (float milliamps : kCurrents) {
      const float expected = fmaxf(0.0f, 3.25f * milliamps - 12.5f);
      CHECK(agree(monitorType, milliamps, client::reading(sensor, milliamps), shown(milliamps, 1796515200), expected));
    }
  }
}

// A current that is no reading gives no level, and a sensor without its configuration the share
// of its range.
static void currentsThatAreNoReading() {
  JsonDocument config;
  configure(config, "\"monitorType\":\"tank\",\"sensorRangeMax\":5,\"sensorMountHeight\":2");
  for (float milliamps : {0.0f, 2.0f, 3.59f, 21.01f, 25.0f, -1.0f, (float)NAN}) {
    CHECK(shown(milliamps) == 0.0f);
  }
  server::gSnapshotThere = false;
  CHECK(fabsf(shown(12.0f) - 50.0f) < 0.001f);
  CHECK(fabsf(shown(20.5f) - 100.0f) < 0.001f);
  CHECK(fabsf(shown(3.7f)) < 0.001f);
}

// A tank's level is in inches, whatever unit its sensor's range is in and whatever unit an older
// client sends with it. Any other reading keeps the unit that came, if it is one.
static void aTanksLevelIsInInches() {
  for (const char *unit : {"", "inches", "psi", "bar", "m", "nonsense"}) {
    CHECK(strcmp(server::readingUnit("tank", unit), "inches") == 0);
  }
  for (const char *objectType : {"gas", "engine", "flow", "pump", ""}) {
    CHECK(strcmp(server::readingUnit(objectType, "bar"), "bar") == 0);
    CHECK(strcmp(server::readingUnit(objectType, "rpm"), "rpm") == 0);
    CHECK(strcmp(server::readingUnit(objectType, "nonsense"), "") == 0);
    CHECK(strcmp(server::readingUnit(objectType, ""), "") == 0);
  }
}

int main() {
  clientAndServerAgree();
  theFiguresAreRight();
  aLearnedCalibrationIsUsedByBoth();
  currentsThatAreNoReading();
  aTanksLevelIsInInches();

  if (failures != 0) {
    printf("loop_levels: %d of %d checks FAILED\n", failures, checks);
    return 1;
  }
  printf("loop_levels: all %d checks passed\n", checks);
  return 0;
}
