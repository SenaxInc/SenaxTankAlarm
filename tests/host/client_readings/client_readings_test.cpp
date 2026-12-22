// Host tests for what the client makes of a sensor's reading, in
// TankAlarm-112025-Client-BluesOpta.ino: validateSensorReading(), which tells a failed sensor
// from a good one, readAnalogSensor() and measureVinDividerVoltage(), which turn the counts of
// the Opta's own inputs into a level and a battery voltage, evaluateUnload(), and what follows
// from the battery's voltage: checkBatteryAlerts() and updatePowerState().
//
// The code under test is not copied into this file: lift_readings_code.py lifts it out of the
// sketch when the suite is built. What it calls and does not test stands below: the notes to the
// server are written down by their type, and the inputs give the counts a check sets.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include <ArduinoJson.h>

#include "Arduino.h"

#include "TankAlarm_Config.h"
#include "TankAlarm_Utils.h"
#include "TankAlarm_Solar.h"
#include "TankAlarm_Battery.h"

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

// Whether a figure is the expected one to within `off`; prints both when it is not.
static bool near(double got, double expected, double off) {
  if (fabs(got - expected) <= off) {
    return true;
  }
  printf("  got %.5f, expected %.5f\n", got, expected);
  return false;
}

// ---------------------------------------------------------------------------------------------
// What stands around the code under test
// ---------------------------------------------------------------------------------------------
#define LIFTED_TYPES
#include <client_readings_lifted.inc>
#undef LIFTED_TYPES

static ClientConfig gConfig;
static MonitorRuntime gMonitorState[MAX_MONITORS];
static uint8_t gUnloadDebounceCount[MAX_MONITORS];
static char gDeviceUID[48] = "dev:000000000000001";
#define ALARM_FILE "alarm.qo"

// The notes to the server, by their type ("y").
static std::vector<std::string> gNotes;
static void publishNote(const char *file, JsonDocument &doc, bool syncNow) {
  CHECK(strcmp(file, ALARM_FILE) == 0);
  CHECK(syncNow);
  gNotes.push_back(doc["y"].as<const char *>());
}
static unsigned long gMillis;
static unsigned long millis() { return gMillis; }

// The battery: its alarms, and the client's power state with the changes that the server is told.
static BatteryAlertType gLastBatteryAlert;
static float gLastBatteryAlertVoltage;
static unsigned long gLastBatteryAlarmMillis;
static std::vector<BatteryAlertType> gBatteryAlarms;
static void sendBatteryAlarm(BatteryAlertType alert, float) { gBatteryAlarms.push_back(alert); }
static float gBatteryVolts;
static float getEffectiveBatteryVoltage() { return gBatteryVolts; }
static PowerState gPowerState, gPreviousPowerState;
static float gEffectiveBatteryVoltage;
static uint8_t gPowerStateDebounce;
static unsigned long gPowerStateChangeMillis, gLastPowerStateLogMillis, gLastPowerStateTransitionLogMillis;
static std::vector<PowerState> gPowerStatesSent;
static void sendPowerStateChange(PowerState, PowerState to, float) { gPowerStatesSent.push_back(to); }
static const char *getPowerStateDescription(PowerState) { return ""; }
static unsigned long getPowerStateSleepMs(PowerState) { return 0; }
static void addSerialLog(const char *) {}
// Its battery-failure fallback has the solar_state suite to itself.
static bool gSolarOnlyBatteryFailed, gSolarOnlyStartupComplete, gSolarOnlySensorsReady;
static uint8_t gSolarOnlyBatFailCount;
static unsigned long gSolarOnlyBatFailLastIncrMillis;
static void takeStoredSolarCounters() {}
static void saveSolarStateToFlash() {}
// No sensor here has a relay.
#define MAX_RELAYS 4
#define RELAY_SRC_ALARM 1
static void setRelayState(uint8_t, bool on) { CHECK(!on); }
static bool isMonitorRelayActive(uint8_t) { return false; }
static void triggerRemoteRelays(const char *, uint8_t, bool) {}
static void activateRelayForMonitor(uint8_t, uint8_t, int, unsigned long) {}

static bool checkAlarmRateLimit(uint8_t, const char *) { return true; }
static double currentEpoch() { return 1796515200.0; }
static uint32_t noteEpochMinute(double epoch) { return (uint32_t)epoch; }

// The unloads that were reported.
struct Unload {
  float peak;
  float empty;
};
static std::vector<Unload> gUnloads;
static void sendUnloadEvent(uint8_t, float peak, float empty, double) { gUnloads.push_back({peak, empty}); }

// The inputs I1 to I8: the counts of a 12-bit reading.
static int gInputCounts[8];
static int analogRead(int pin) { return (pin >= 0 && pin < 8) ? gInputCounts[pin] : 0; }
static void delay(unsigned long) {}

#define LIFTED_FUNCTIONS
#include <client_readings_lifted.inc>
#undef LIFTED_FUNCTIONS

// ---------------------------------------------------------------------------------------------
// The client a check starts with: one monitor, nothing read yet
// ---------------------------------------------------------------------------------------------
static MonitorConfig &oneMonitor(SensorInterface sensorInterface, ObjectType objectType) {
  memset((void *)&gConfig, 0, sizeof(gConfig));
  memset((void *)gMonitorState, 0, sizeof(gMonitorState));
  memset(gUnloadDebounceCount, 0, sizeof(gUnloadDebounceCount));
  memset(gInputCounts, 0, sizeof(gInputCounts));
  gNotes.clear();
  gUnloads.clear();
  Serial.printed.clear();
  gConfig.monitorCount = 1;
  MonitorConfig &mon = gConfig.monitors[0];
  strlcpy(mon.name, "Tank", sizeof(mon.name));
  mon.sensorIndex = 1;
  mon.objectType = objectType;
  mon.sensorInterface = sensorInterface;
  mon.primaryPin = 0;
  mon.alarmsEnabled = true;
  mon.highAlarmThreshold = 1e9f;
  mon.lowAlarmThreshold = -1e9f;
  mon.sensorRangeMin = 0.0f;
  mon.sensorRangeMax = 5.0f;
  strlcpy(mon.sensorRangeUnit, "PSI", sizeof(mon.sensorRangeUnit));
  mon.analogVoltageMin = 0.0f;
  mon.analogVoltageMax = 10.0f;
  mon.stuckDetectionEnabled = true;
  mon.unloadDropPercent = 50.0f;
  mon.unloadEmptyHeight = 2.0f;
  return mon;
}

// The same reading `times` times in a row: how often it was taken as a good one.
static int readTimes(float reading, int times) {
  int good = 0;
  for (int i = 0; i < times; ++i) {
    good += validateSensorReading(0, reading) ? 1 : 0;
  }
  return good;
}

static int notesOf(const char *type) {
  int count = 0;
  for (const std::string &note : gNotes) {
    count += note == type ? 1 : 0;
  }
  return count;
}

// ---------------------------------------------------------------------------------------------
// A failed sensor and a good one
// ---------------------------------------------------------------------------------------------
// A level that does not move by 0.05 for ten samples is a stuck sensor, once told to the server.
static void aLevelThatStandsStillIsStuck() {
  oneMonitor(SENSOR_CURRENT_LOOP, OBJECT_TANK);
  CHECK(readTimes(40.0f, 50) == SENSOR_STUCK_THRESHOLD);
  CHECK(gMonitorState[0].sensorFailed);
  CHECK(notesOf("sensor-stuck") == 1);
  CHECK(gNotes.size() == 1);
}

// A float switch reads 0 or 1 and stays there for months: no sample of it is stuck, whether
// the box for it is ticked or not, and its change is a good reading at once.
static void aSwitchThatStandsStillIsNotStuck() {
  oneMonitor(SENSOR_DIGITAL, OBJECT_TANK);
  CHECK(readTimes(0.0f, 1000) == 1000);
  CHECK(readTimes(1.0f, 1000) == 1000);
  CHECK(!gMonitorState[0].sensorFailed);
  CHECK(gNotes.empty());
}

// An engine that runs far above its high limit is what the alarm is for: the reading is good.
static void aCountFarAboveTheHighLimitIsAReading() {
  MonitorConfig &mon = oneMonitor(SENSOR_PULSE, OBJECT_ENGINE);
  mon.highAlarmThreshold = 1800.0f;
  mon.stuckDetectionEnabled = false;
  CHECK(readTimes(4000.0f, 20) == 20);
  mon.highAlarmThreshold = 1e9f;  // no high limit
  CHECK(readTimes(4000.0f, 20) == 20);
  // With a limit of 0 (an alarm on any pulse at all) as well.
  mon.highAlarmThreshold = 0.0f;
  CHECK(readTimes(60.0f, 20) == 20);
  CHECK(gNotes.empty());
  // A count below zero is none.
  CHECK(readTimes(-10.0f, SENSOR_FAILURE_THRESHOLD) == 0);
  CHECK(notesOf("sensor-fault") == 1);
}

// A learned line that runs past the range that was entered: 5 PSI on water are 138.4 in, but the
// tank holds diesel, which stands at 162.8 in under the same pressure. A full tank is a reading,
// and its high alarm is what has to come.
static void aLearnedLinePastTheRangeIsAReading() {
  MonitorConfig &mon = oneMonitor(SENSOR_CURRENT_LOOP, OBJECT_TANK);
  mon.stuckDetectionEnabled = false;
  CHECK(readTimes(160.0f, 1) == 0);
  mon.hasLearnedCalibration = true;
  mon.calSlope = 162.8f / 16.0f;
  mon.calOffset = -mon.calSlope * 4.0f;
  CHECK(readTimes(loopCurrentToReading(mon, 19.8f), 20) == 20);
  CHECK(readTimes(loopCurrentToReading(mon, CURRENT_LOOP_OVER_RANGE_MA), 20) == 20);
  CHECK(readTimes(400.0f, 1) == 0);
  // A line that falls (an ultrasonic sensor) has its highest level at the lowest current.
  mon.currentLoopType = CURRENT_LOOP_ULTRASONIC;
  mon.sensorMountHeight = 100.0f;
  mon.calSlope = -10.0f;
  mon.calOffset = 200.0f;
  CHECK(readTimes(loopCurrentToReading(mon, CURRENT_LOOP_FAULT_MA), 20) == 20);
  CHECK(gNotes.empty());
}

// Three good readings in a row end a failure. One between two failed ones does not add up with
// the next: a loose wire would be "recovered" every few samples.
static void aRecoveryTakesGoodReadingsInARow() {
  const float outOfRange = 1000.0f;
  for (float failed : {outOfRange, (float)NAN}) {
    oneMonitor(SENSOR_CURRENT_LOOP, OBJECT_TANK);
    CHECK(readTimes(failed, SENSOR_FAILURE_THRESHOLD) == 0);
    CHECK(gMonitorState[0].sensorFailed);
    CHECK(notesOf("sensor-fault") == 1);
    for (int i = 0; i < 10; ++i) {
      validateSensorReading(0, 40.0f + (float)i);
      validateSensorReading(0, failed);
    }
    CHECK(gMonitorState[0].sensorFailed);
    CHECK(notesOf("sensor-recovered") == 0);
    validateSensorReading(0, 60.0f);
    validateSensorReading(0, 61.0f);
    CHECK(gMonitorState[0].sensorFailed);
    validateSensorReading(0, 62.0f);
    CHECK(!gMonitorState[0].sensorFailed);
    CHECK(notesOf("sensor-recovered") == 1);
  }
}

// ---------------------------------------------------------------------------------------------
// The Opta's own inputs
// ---------------------------------------------------------------------------------------------
// The counts of a voltage at the terminal of an input. The board divides it by 0.3034 and
// measures it against 3.3 V (Arduino's figures for the Opta).
static int countsOf(double volts) { return (int)lround(volts * 0.3034 / 3.3 * 4095.0); }

static void aVoltageAtAnInputIsReadRight() {
  MonitorConfig &mon = oneMonitor(SENSOR_ANALOG, OBJECT_GAS);
  mon.primaryPin = 3;
  mon.sensorRangeMax = 100.0f;  // 0-100 psi on 0-10 V
  for (double volts : {0.0, 1.0, 2.5, 5.0, 7.75, 10.0}) {
    gInputCounts[3] = countsOf(volts);
    CHECK(near(readAnalogSensor(mon, 0), volts * 10.0, 0.05));
    CHECK(near(gMonitorState[0].currentSensorVoltage, volts, 0.005));
  }
  // 1-5 V: a sensor without power is a fault, not an empty tank.
  mon.analogVoltageMin = 1.0f;
  mon.analogVoltageMax = 5.0f;
  gInputCounts[3] = countsOf(3.0);
  CHECK(near(readAnalogSensor(mon, 0), 50.0, 0.05));
  gInputCounts[3] = 0;
  CHECK(isnan(readAnalogSensor(mon, 0)));
}

// What stands at an input behind a divider: the input's own 8.9 kOhm are beside R2.
static double atTheInput(double battery, double r1, double r2) {
  const double lower = 1.0 / (1.0 / r2 + 1.0 / 8.9);
  return battery * lower / (r1 + lower);
}

static void aBatteryBehindADividerIsReadRight() {
  oneMonitor(SENSOR_CURRENT_LOOP, OBJECT_TANK);
  gConfig.vinMonitor.enabled = true;
  gConfig.vinMonitor.analogPin = 7;
  const struct {
    float r1, r2;
    double highest;  // the battery voltage that the highest count stands for
  } dividers[] = {
      {22.0f, 47.0f, 42.86},  // the defaults
      {1.0f, 2.2f, 17.04},
      {68.0f, 10.0f, 167.9},
  };
  for (const auto &divider : dividers) {
    gConfig.vinMonitor.r1Kohm = divider.r1;
    gConfig.vinMonitor.r2Kohm = divider.r2;
    const double count = divider.highest / 4095.0;
    for (double battery : {10.5, 12.0, 12.6, 14.4, 16.0}) {
      gInputCounts[7] = countsOf(atTheInput(battery, divider.r1, divider.r2));
      CHECK(near(measureVinDividerVoltage(), battery, count));
    }
    gInputCounts[7] = 4095;
    CHECK(near(measureVinDividerVoltage(), divider.highest, 0.05));
  }
  // Measured by a user of the Opta: 24 V over 68 kOhm and 10 kOhm are 3.08 V without the input
  // and 1.54 V with it.
  CHECK(near(atTheInput(24.0, 68.0, 10.0), 1.54, 0.02));
  // Resistors that make no divider read as none.
  for (float r2 : {0.0f, -47.0f}) {
    gConfig.vinMonitor.r1Kohm = 22.0f;
    gConfig.vinMonitor.r2Kohm = r2;
    CHECK(measureVinDividerVoltage() == 0.0f);
  }
}

// ---------------------------------------------------------------------------------------------
// Unloads
// ---------------------------------------------------------------------------------------------
static void levels(std::initializer_list<float> readings) {
  for (float level : readings) {
    gMonitorState[0].currentValue = level;
    evaluateUnload(0);
  }
}

// A pressure sensor at the bottom of the tank sees nothing below its own height: there the
// configured empty height is reported, above it the level.
static void anUnloadToTheSensorReportsTheEmptyHeight() {
  MonitorConfig &mon = oneMonitor(SENSOR_CURRENT_LOOP, OBJECT_TANK);
  mon.currentLoopType = CURRENT_LOOP_PRESSURE;
  mon.trackUnloads = true;
  mon.sensorMountHeight = 6.0f;
  mon.unloadEmptyHeight = 3.0f;
  levels({80.0f, 90.0f, 6.0f, 6.0f, 6.0f});
  CHECK(gUnloads.size() == 1 && gUnloads[0].peak == 90.0f && gUnloads[0].empty == 3.0f);
  levels({90.0f, 20.0f, 20.0f, 20.0f});
  CHECK(gUnloads.size() == 2 && gUnloads[1].empty == 20.0f);
}

// An ultrasonic sensor hangs above the tank: its mount height is above every level.
static void anUnloadUnderAnUltrasonicSensorReportsTheLevel() {
  MonitorConfig &mon = oneMonitor(SENSOR_CURRENT_LOOP, OBJECT_TANK);
  mon.currentLoopType = CURRENT_LOOP_ULTRASONIC;
  mon.trackUnloads = true;
  mon.sensorMountHeight = 120.0f;
  levels({100.0f, 25.0f, 25.0f, 25.0f});
  CHECK(gUnloads.size() == 1 && gUnloads[0].peak == 100.0f && gUnloads[0].empty == 25.0f);
}

// Of the two thresholds the larger drop counts.
static void theLargerDropCounts() {
  MonitorConfig &mon = oneMonitor(SENSOR_CURRENT_LOOP, OBJECT_TANK);
  mon.trackUnloads = true;
  mon.unloadDropPercent = 50.0f;
  mon.unloadDropThreshold = 70.0f;
  levels({100.0f, 40.0f, 40.0f, 40.0f, 40.0f});
  CHECK(gUnloads.empty());
  levels({30.0f, 30.0f, 30.0f});
  CHECK(gUnloads.size() == 1);
  mon.unloadDropThreshold = 10.0f;
  levels({100.0f, 60.0f, 60.0f, 60.0f, 60.0f});
  CHECK(gUnloads.size() == 1);
  levels({50.0f, 50.0f, 50.0f});
  CHECK(gUnloads.size() == 2);
}

// ---------------------------------------------------------------------------------------------
// The battery's voltage: its alarms and the power states
// ---------------------------------------------------------------------------------------------

// The alarms of a battery that is read every 5 minutes and has these voltages, one after the other.
static std::vector<BatteryAlertType> alarmsOf(std::initializer_list<float> readings) {
  BatteryConfig config;
  initBatteryConfig(&config, BATTERY_TYPE_AGM, 12);  // low 12.0, critical 11.8, high 14.8
  BatteryData battery = {};
  battery.valid = true;
  strcpy(battery.mode, "vin-divider");
  gLastBatteryAlert = BATTERY_ALERT_NONE;
  gBatteryAlarms.clear();
  gMillis = 1000;
  for (float volts : readings) {
    gMillis += 5UL * 60UL * 1000UL;
    battery.voltage = volts;
    checkBatteryAlerts(battery, config);
  }
  return gBatteryAlarms;
}

// Up to v2.3.1 a critical battery sent its alarm, with a text to people's phones, at every look
// at it. Each one also starts the modem, on a battery that is nearly empty.
static void aCriticalBatteryAlarmsAtOnceAndThenOnceAnHour() {
  typedef std::vector<BatteryAlertType> Alarms;
  const BatteryAlertType low = BATTERY_ALERT_LOW, critical = BATTERY_ALERT_CRITICAL;
  CHECK(alarmsOf({11.7f}) == Alarms({critical}));
  CHECK(alarmsOf({11.7f, 11.7f, 11.7f, 11.7f, 11.7f, 11.7f, 11.7f, 11.7f, 11.7f, 11.7f, 11.7f, 11.7f}) ==
        Alarms({critical}));
  CHECK(alarmsOf({11.7f, 11.7f, 11.7f, 11.7f, 11.7f, 11.7f, 11.7f, 11.7f, 11.7f, 11.7f, 11.7f, 11.7f, 11.7f}) ==
        Alarms({critical, critical}));
  // Worse is told at once, better is not.
  CHECK(alarmsOf({12.3f, 11.9f, 11.7f}) == Alarms({low, critical}));
  CHECK(alarmsOf({11.7f, 11.9f, 11.7f, 11.9f, 11.7f}) == Alarms({critical}));
  // Good again (12.2 V) ends it: the next one is new.
  CHECK(alarmsOf({11.9f, 12.1f, 11.9f}) == Alarms({low}));
  CHECK(alarmsOf({11.9f, 12.3f, 11.9f}) == Alarms({low, low}));
  CHECK(alarmsOf({11.7f, 12.3f, 11.7f}) == Alarms({critical, critical}));
  CHECK(alarmsOf({11.9f, 15.0f, 15.0f}) == Alarms({low, BATTERY_ALERT_HIGH}));
}

// The state in the log is that of the alarms.
static void theBatterysStateInAWord() {
  BatteryConfig config;
  initBatteryConfig(&config, BATTERY_TYPE_AGM, 12);
  const struct { float volts; const char *word; } kStates[] = {
      {15.0f, "charging/high"}, {14.7f, "good"}, {12.1f, "good"}, {12.0f, "low"},
      {11.9f, "low"}, {11.8f, "critical"}, {10.0f, "critical"}};
  for (const auto &state : kStates) {
    CHECK(strcmp(getBatteryStateDescription(state.volts, &config), state.word) == 0);
  }
}

// The state that the client is in once the battery has had this voltage for a while.
static PowerState stateAt(float volts) {
  gBatteryVolts = volts;
  for (int i = 0; i < 4 * POWER_STATE_DEBOUNCE_COUNT; ++i) {
    gMillis += 100;
    updatePowerState();
  }
  return gPowerState;
}

static void theClientSavesPowerOn12And24Volts() {
  memset(&gConfig, 0, sizeof(gConfig));
  // No battery is chosen (0), a 12 V one, a 24 V one.
  for (int nominal : {0, 12, 24}) {
    gConfig.batteryMonitor.nominalVoltage = (uint8_t)nominal;
    const float times = nominal == 24 ? 2.0f : 1.0f;
    gPowerState = POWER_STATE_NORMAL;
    gPowerStatesSent.clear();
    CHECK(stateAt(12.05f * times) == POWER_STATE_NORMAL);
    CHECK(stateAt(11.95f * times) == POWER_STATE_ECO);
    CHECK(stateAt(12.35f * times) == POWER_STATE_ECO);
    CHECK(stateAt(12.45f * times) == POWER_STATE_NORMAL);
    CHECK(stateAt(11.75f * times) == POWER_STATE_LOW_POWER);
    CHECK(stateAt(12.25f * times) == POWER_STATE_LOW_POWER);
    CHECK(stateAt(11.45f * times) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(stateAt(12.15f * times) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(stateAt(12.21f * times) == POWER_STATE_LOW_POWER);
    CHECK(stateAt(12.35f * times) == POWER_STATE_ECO);
    CHECK(stateAt(13.00f * times) == POWER_STATE_NORMAL);
    CHECK(gPowerStatesSent.size() == 7);
  }

  // 24 V chosen for a 12 V battery: awake, to take the configuration that puts it right.
  for (float volts : {10.0f, 12.6f, 14.8f}) {
    gPowerState = POWER_STATE_NORMAL;
    CHECK((stateAt(volts) == POWER_STATE_NORMAL) == (volts > 12.0f));
  }

  // Limits of the configuration's own are taken as they are.
  gConfig.powerEcoEnterV = 25.0f;
  gConfig.powerEcoExitV = 25.5f;
  gPowerState = POWER_STATE_NORMAL;
  CHECK(stateAt(25.1f) == POWER_STATE_NORMAL);
  CHECK(stateAt(24.9f) == POWER_STATE_ECO);

  // Without a voltage there is no state to save power by.
  CHECK(stateAt(0.0f) == POWER_STATE_NORMAL);
}

int main() {
  aLevelThatStandsStillIsStuck();
  aSwitchThatStandsStillIsNotStuck();
  aCountFarAboveTheHighLimitIsAReading();
  aLearnedLinePastTheRangeIsAReading();
  aRecoveryTakesGoodReadingsInARow();
  aVoltageAtAnInputIsReadRight();
  aBatteryBehindADividerIsReadRight();
  anUnloadToTheSensorReportsTheEmptyHeight();
  anUnloadUnderAnUltrasonicSensorReportsTheLevel();
  theLargerDropCounts();
  aCriticalBatteryAlarmsAtOnceAndThenOnceAnHour();
  theBatterysStateInAWord();
  theClientSavesPowerOn12And24Volts();

  if (failures != 0) {
    printf("client_readings: %d of %d checks FAILED\n", failures, checks);
    return 1;
  }
  printf("client_readings: all %d checks passed\n", checks);
  return 0;
}
