// Host tests for what the client makes of a sensor's reading, in
// TankAlarm-112025-Client-BluesOpta.ino: validateSensorReading(), which tells a failed sensor
// from a good one, readAnalogSensor() and measureVinDividerVoltage(), which turn the counts of
// the Opta's own inputs into a level and a battery voltage, readCurrentLoopSensor(), which reads
// the A0602's 4-20 mA inputs, with what buildSensorObject() then tells the server of a sensor,
// evaluateUnload(), and what follows from the battery's voltage: checkBatteryAlerts() and
// updatePowerState().
//
// The code under test is not copied into this file: lift_readings_code.py lifts it out of the
// sketch when the suite is built. What it calls and does not test stands below: the notes to the
// server are written down by their type, the inputs give the counts a check sets, and the A0602
// the loop currents.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <utility>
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

// The notes to the server, by their type ("y"), and those that tell of a change of the power state
// as they are sent.
static std::vector<std::string> gNotes;
static std::vector<std::string> gPowerNotes;
static std::vector<bool> gPowerNoteSynced;  // whether each of them went out at once
// What a change of the power state did, in its order: "note", "relay <sensor>" for a relay that
// came back, "sensors" and "baselines" for the sensors set up anew.
static std::vector<std::string> gSteps;
static void publishNote(const char *file, JsonDocument &doc, bool syncNow) {
  CHECK(strcmp(file, ALARM_FILE) == 0);
  gNotes.push_back(doc["y"].as<const char *>());
  if (gNotes.back() == "power") {
    std::string text;
    serializeJson(doc, text);
    gPowerNotes.push_back(text);
    gPowerNoteSynced.push_back(syncNow);
    gSteps.push_back("note");
  } else {
    CHECK(syncNow);
  }
}
static unsigned long gMillis;
static unsigned long millis() { return gMillis; }

// The battery: its alarms, and the client's power state with the changes that the server is told.
static BatteryAlertType gLastBatteryAlert;
static float gLastBatteryAlertVoltage;
static unsigned long gLastBatteryAlarmMillis;
static std::vector<BatteryAlertType> gBatteryAlarms;
static void sendBatteryAlarm(BatteryAlertType alert, float) { gBatteryAlarms.push_back(alert); }
// Its voltage, where that comes from, and which reading of the charger or the divider it is.
static float gBatteryVolts;
static float getEffectiveBatteryVoltage() { return gBatteryVolts; }
static const char *gEffectiveVoltageSource;
static uint32_t gVinReadCount;
struct ChargerReader {
  SolarData data;
  const SolarData &getData() const { return data; }
  bool isEnabled() const { return gConfig.solarCharger.enabled; }  // it runs where the configuration has a charger
};
static ChargerReader gSolarManager;
static PowerState gPowerState, gPreviousPowerState, gPowerStateAskedFor;
static float gEffectiveBatteryVoltage;
static uint8_t gPowerStateDebounce, gBattery24VReads, gPowerStateAfresh;
static uint32_t gPowerStateLastRead[2], gBattery24VLastRead[2];
static unsigned long gPowerStateChangeMillis, gLastPowerStateLogMillis, gLastPowerStateTransitionLogMillis;
static unsigned long getPowerStateSleepMs(PowerState) { return 0; }
static unsigned long loopSleepMs() { return 0; }  // no pass is a short one, as while the charger is polled
static void addSerialLog(const char *) {}
// Its battery-failure fallback has the solar_state suite to itself.
static bool gSolarOnlyBatteryFailed, gSolarOnlyStartupComplete, gSolarOnlySensorsReady;
static uint8_t gSolarOnlyBatFailCount;
static unsigned long gSolarOnlyBatFailLastIncrMillis;
static void takeStoredSolarCounters() {}
static void saveSolarStateToFlash() {}
// The relays, which only a change of the power state switches here: how many were switched off,
// the sensors that a relay is on for (gRelayOnFor, a bit each: the sketch's gRelayRuntime[], which
// stays as it is while CRITICAL_HIBERNATE has the relays off), and those whose relays came back.
#define MAX_RELAYS 4
#define RELAY_SRC_ALARM 1
static int gRelaysSwitchedOff;
static unsigned gRelayOnFor;
static std::vector<int> gRelaysBack;
static void setRelayState(uint8_t, bool on) {
  CHECK(!on);
  ++gRelaysSwitchedOff;
}
static bool isMonitorRelayActive(uint8_t monitor) { return ((gRelayOnFor >> monitor) & 1U) != 0; }
static void triggerRemoteRelays(const char *, uint8_t, bool on) { CHECK(on); }
static void activateRelayForMonitor(uint8_t monitor, uint8_t, int, unsigned long) {
  gRelaysBack.push_back(monitor);
  gSteps.push_back("relay " + std::to_string(monitor));
}
// The sensors set up anew for a configuration that names them, as reinitializeHardware() does it:
// every alarm that stands is taken back, at the server too, until the readings that follow raise
// it again. A client in CRITICAL_HIBERNATE leaves that owed until it is out of that state.
static bool gSensorSetupOwed;
static void reinitializeHardware() {
  gSteps.push_back("sensors");
  for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
    gMonitorState[i].highAlarmLatched = false;
    gMonitorState[i].lowAlarmLatched = false;
  }
}
static void resetTelemetryBaselines() { gSteps.push_back("baselines"); }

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
static uint32_t micros() { return 0; }

// The A0602: what each of its channels answers.
enum Answer { kAnswers, kRefusesConfig, kNoFrames };
struct Channel {
  Answer answer;
  float milliamps;
};
static Channel gChannels[8];
static bool gRefusesPwm;
#define NOTECARD_I2C_ADDRESS 0x17  // as TankAlarm_Common.h has it
static uint32_t gCurrentLoopI2cErrors, gCurrentLoopReadsOk, gCurrentLoopOverRange, gLastClBurstMicros;
static uint8_t gLastClFaultReason;
static void tankalarm_rampUpPwm(uint8_t, uint8_t) {}
static void tankalarm_rampDownPwm(uint8_t, uint8_t) {}
static bool tankalarm_setPwm(uint8_t, uint32_t, uint32_t, uint8_t) { return !gRefusesPwm; }
static bool tankalarm_setExpansionLeds(uint8_t, uint8_t) { return true; }
static bool tankalarm_configureCurrentAdcChannel(uint8_t channel, uint8_t) {
  return gChannels[channel].answer != kRefusesConfig;
}
static bool tankalarm_configureDacLoopPowered(uint8_t channel, uint8_t) {
  return gChannels[channel].answer != kRefusesConfig;
}
static bool tankalarm_disableDacLoopPowered(uint8_t, uint8_t) { return true; }
static float tankalarm_readCurrentAdcFramed(uint8_t channel, uint8_t) {
  return gChannels[channel].answer == kNoFrames ? -1.0f : gChannels[channel].milliamps;
}
static float tankalarm_readLoopPoweredCurrentAdcFramed(uint8_t channel, uint8_t address) {
  return tankalarm_readCurrentAdcFramed(channel, address);
}
// The other kinds of sensor that a client can have.
static float readDigitalSensor(const MonitorConfig &, uint8_t) { return DIGITAL_SENSOR_NOT_ACTIVATED_VALUE; }
static float readPulseSensor(const MonitorConfig &, uint8_t) { return 0.0f; }
static float getMonitorHeight(const MonitorConfig &) { return 120.0f; }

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

// One more 4-20 mA sensor on the client, on the A0602's channel of the same number.
static MonitorConfig &oneMoreLoop(Answer answer, float milliamps) {
  const uint8_t idx = gConfig.monitorCount++;
  MonitorConfig &mon = gConfig.monitors[idx];
  mon = gConfig.monitors[0];
  mon.sensorIndex = (uint8_t)(idx + 1);
  mon.sensorInterface = SENSOR_CURRENT_LOOP;
  mon.currentLoopChannel = idx;
  mon.stuckDetectionEnabled = false;
  gChannels[idx] = Channel{answer, milliamps};
  return mon;
}

// A client without a sensor yet, for the above.
static void noMonitor() {
  oneMonitor(SENSOR_CURRENT_LOOP, OBJECT_TANK);
  gConfig.monitorCount = 0;
  memset(gChannels, 0, sizeof(gChannels));
  gRefusesPwm = false;
  gLastClFaultReason = CL_FAULT_NONE;
}

// The sensors read and checked, as sampleMonitors() does.
static void sampleAll(int times = 1) {
  while (times-- > 0) {
    for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
      const float reading = readMonitorSensor(i);
      if (validateSensorReading(i, reading)) {
        gMonitorState[i].currentValue = reading;
      } else {
        gMonitorState[i].sampleReused = true;
      }
    }
  }
}

// What the server is told of a sensor: "12.00 mA", or its fault with what the input gave.
static std::string told(uint8_t idx) {
  JsonDocument doc;
  buildSensorObject(doc.to<JsonObject>(), idx);
  CHECK(doc["fault"].isNull() != doc["ma"].isNull() && doc["ma"].isNull() == !doc["ma_raw"].isNull());
  CHECK(doc["fault"].isNull() == doc["ru"].isNull() && doc["lvl"].isNull());
  char text[64];
  if (doc["fault"].isNull()) {
    snprintf(text, sizeof(text), "%.2f mA", doc["ma"].as<double>());
  } else {
    snprintf(text, sizeof(text), "%s %.2f", doc["fault"].as<const char *>(), doc["ma_raw"].as<double>());
  }
  return text;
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

// Each sensor's fault is told with its own reason, whatever the sensors read after it gave.
static void aFaultHasItsOwnReason() {
  noMonitor();
  oneMoreLoop(kAnswers, 12.0f);
  oneMoreLoop(kAnswers, 0.2f);
  oneMoreLoop(kAnswers, 23.5f);
  oneMoreLoop(kNoFrames, 12.0f);
  oneMoreLoop(kRefusesConfig, 12.0f);
  MonitorConfig &pwm = oneMoreLoop(kAnswers, 12.0f);
  pwm.loopPowerEnabled = true;
  pwm.loopPowerMode = LOOP_POWER_MODE_PWM;
  gRefusesPwm = true;
  oneMoreLoop(kAnswers, 12.0f).sensorRangeMax = 0.0f;  // 0 to 0 PSI
  oneMoreLoop(kAnswers, 8.0f);
  for (int pass = 0; pass < 2; ++pass) {
    sampleAll();
    CHECK(told(0) == "12.00 mA");
    CHECK(told(1) == "under_range 0.20");
    CHECK(told(2) == "over_range 0.00");
    CHECK(told(3) == "read_fail 0.00");
    CHECK(told(4) == "config_nack 0.00");
    CHECK(told(5) == "pwm_nack 0.00");
    CHECK(told(6) == "bad_range 0.00");
    CHECK(told(7) == "8.00 mA");
  }

  // The loop is closed again, and another one opens.
  gChannels[1].milliamps = 6.0f;
  gChannels[7].milliamps = 1.0f;
  sampleAll();
  CHECK(told(0) == "12.00 mA");
  CHECK(told(1) == "6.00 mA");
  CHECK(told(7) == "under_range 1.00");
}

// A current that came through is refused all the same: the level stands still, or there is none.
static void aRefusedReadingHasAReason() {
  noMonitor();
  oneMoreLoop(kAnswers, 12.0f).stuckDetectionEnabled = true;
  oneMoreLoop(kAnswers, 12.0f).sensorMountHeight = -200.0f;
  oneMoreLoop(kAnswers, 12.0f);
  sampleAll(SENSOR_STUCK_THRESHOLD);
  CHECK(told(0) == "12.00 mA");
  sampleAll();
  CHECK(told(0) == "stuck 12.00");
  CHECK(told(1) == "bad_range 12.00");
  CHECK(told(2) == "12.00 mA");
  gChannels[0].milliamps = 13.0f;
  sampleAll();
  CHECK(told(0) == "13.00 mA");
}

// The bus is recovered when nothing comes through it from any 4-20 mA sensor. One that says that
// its loop is open says that the bus works, whichever of them is read last.
static void theBusIsRecoveredForItsOwnFaults() {
  noMonitor();
  CHECK(!allCurrentLoopsFailOnBus());
  struct Case {
    Answer answer;
    float milliamps;
    bool onBus;
  };
  static const Case kCases[] = {{kNoFrames, 12.0f, true}, {kRefusesConfig, 12.0f, true}, {kAnswers, 0.2f, false},
                                {kAnswers, 23.5f, false}, {kAnswers, 12.0f, false}};
  for (const Case &first : kCases) {
    noMonitor();
    oneMoreLoop(first.answer, first.milliamps);
    sampleAll(SENSOR_FAILURE_THRESHOLD - 1);
    CHECK(!allCurrentLoopsFailOnBus());
    sampleAll();
    CHECK(allCurrentLoopsFailOnBus() == first.onBus);
    for (const Case &second : kCases) {
      noMonitor();
      oneMoreLoop(first.answer, first.milliamps);
      oneMoreLoop(kAnswers, 12.0f).sensorInterface = SENSOR_DIGITAL;  // does not count
      oneMoreLoop(second.answer, second.milliamps);
      sampleAll(SENSOR_FAILURE_THRESHOLD);
      CHECK(allCurrentLoopsFailOnBus() == (first.onBus && second.onBus));
    }
  }

  noMonitor();
  MonitorConfig &mon = oneMoreLoop(kAnswers, 12.0f);
  mon.loopPowerEnabled = true;
  mon.loopPowerMode = LOOP_POWER_MODE_PWM;
  gRefusesPwm = true;
  sampleAll(SENSOR_FAILURE_THRESHOLD);
  CHECK(allCurrentLoopsFailOnBus());
  // A range that was entered wrong is no fault of the bus either.
  gRefusesPwm = false;
  mon.sensorRangeMax = 0.0f;
  sampleAll(SENSOR_FAILURE_THRESHOLD);
  CHECK(told(0) == "bad_range 0.00" && !allCurrentLoopsFailOnBus());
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

// A client that starts, with a battery of `nominal` volts chosen (0: none), read by `source`: the
// charger ("mppt") or the divider, and the configuration has that one alone.
static void startClient(int nominal, const char *source) {
  memset(&gConfig, 0, sizeof(gConfig));
  memset(gMonitorState, 0, sizeof(gMonitorState));
  gConfig.batteryMonitor.nominalVoltage = (uint8_t)nominal;
  gConfig.solarCharger.enabled = strcmp(source, "mppt") == 0;
  gConfig.vinMonitor.enabled = !gConfig.solarCharger.enabled;
  gEffectiveVoltageSource = source;
  gSolarManager.data.communicationOk = true;
  gSolarManager.data.consecutiveErrors = 0;
  gPowerState = POWER_STATE_NORMAL;
  gPowerStateDebounce = 0;
  gPowerStateAfresh = 0;
  gSensorSetupOwed = false;
  gBattery24VReads = 0;
  gPowerNotes.clear();
  gPowerNoteSynced.clear();
  gSteps.clear();
  gRelaysSwitchedOff = 0;
  gRelayOnFor = 0;
  gRelaysBack.clear();
}

// loop() comes by `passes` times, and finds the reading that is there.
static void look(int passes) {
  for (int i = 0; i < passes; ++i) {
    gMillis += 100;
    updatePowerState();
  }
}

// One reading of the battery, the charger's or the divider's, and the state that the client is in
// after loop() has looked at it a dozen times.
static PowerState reading(float volts) {
  gMillis += 100;
  gBatteryVolts = volts;
  if (strcmp(gEffectiveVoltageSource, "mppt") == 0) {
    gSolarManager.data.lastReadMillis = (uint32_t)gMillis;
    gSolarManager.data.communicationOk = true;  // a poll that was answered
    gSolarManager.data.consecutiveErrors = 0;
  } else {
    ++gVinReadCount;
  }
  look(4 * POWER_STATE_DEBOUNCE_COUNT);
  return gPowerState;
}

// The client has no voltage to go by. With a divider that reads nothing there is no more to it.
// With a charger its reader says why: the link is down, after SOLAR_COMM_FAILURE_THRESHOLD polls
// in a row without an answer, or the reader was started anew and has had `unanswered` polls
// without one since (begin() takes the link for down until the first answer, and counts from 0).
static void noVoltage(uint8_t unanswered = SOLAR_COMM_FAILURE_THRESHOLD) {
  gBatteryVolts = 0.0f;
  gSolarManager.data.communicationOk = false;
  gSolarManager.data.consecutiveErrors = unanswered;
}

// The state that the client settles in while the battery reads `volts`: readings enough for three
// changes, one after the other.
static PowerState stateAt(float volts) {
  for (int i = 0; i < 3 * POWER_STATE_DEBOUNCE_COUNT; ++i) {
    reading(volts);
  }
  return gPowerState;
}

// The states that the server was told of, in the order of its notes.
typedef std::vector<std::string> States;
static States statesSent() {
  States states;
  for (const std::string &note : gPowerNotes) {
    JsonDocument doc;
    CHECK(!deserializeJson(doc, note));
    states.push_back(doc["to"] | "");
  }
  return states;
}

// A configuration from the server. applyConfigUpdate() keeps the settings that the power states
// go by as they are, then takes the configuration's settings (`change` here), and starts the watch
// on the battery over. (The lifter looks up that it does the three in this order for every
// configuration, and that it leaves the state itself alone.)
template <typename Change>
static void aConfigurationArrives(Change change) {
  const PowerSettings settingsBefore = powerSettingsNow();
  change();
  startBatteryWatchOver(settingsBefore);
}
// ... and one that changes none of these settings: another site name, say, or a copy of the last
// configuration, which the server sends again each hour until it has the client's answer.
static void aConfigurationArrives() {
  aConfigurationArrives([] {});
}
// A configuration that names its sensors, as nearly every one does. The client sets them up anew
// for it: at once while it is awake, and after the sleep where it is in CRITICAL_HIBERNATE.
// (applyConfigUpdate() again, and the lifter looks these lines up in it too.)
template <typename Change>
static void aConfigurationNamesTheSensors(Change change) {
  aConfigurationArrives(change);
  if (gPowerState == POWER_STATE_CRITICAL_HIBERNATE) {
    gSensorSetupOwed = true;
  } else {
    reinitializeHardware();
    resetTelemetryBaselines();
  }
}

static void theClientSavesPowerOn12And24Volts() {
  // No battery is chosen (0), a 12 V one, a 24 V one.
  for (int nominal : {0, 12, 24}) {
    startClient(nominal, "mppt");
    const float times = nominal == 24 ? 2.0f : 1.0f;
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
    CHECK(statesSent() ==
          States({"ECO", "NORMAL", "LOW_POWER", "CRITICAL_HIBERNATE", "LOW_POWER", "ECO", "NORMAL"}));
  }

  // Limits of the configuration's own are taken as they are.
  gConfig.powerEcoEnterV = 25.0f;
  gConfig.powerEcoExitV = 25.5f;
  CHECK(stateAt(25.1f) == POWER_STATE_NORMAL);
  CHECK(stateAt(24.9f) == POWER_STATE_ECO);

  // Without a voltage there is no state to save power by.
  noVoltage();
  look(50);
  CHECK(gPowerState == POWER_STATE_NORMAL);
}

// Up to v2.6.0 the passes of loop() were counted and not the readings: in NORMAL one reading below
// a limit, which loop() looks at three times in a third of a second, changed the state, and a
// client went into CRITICAL_HIBERNATE on a single wrong reading (H-10).
static void aReadingLookedAtOftenIsOneReading() {
  for (const char *source : {"mppt", "vin-divider"}) {
    startClient(12, source);
    CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
    CHECK(reading(11.0f) == POWER_STATE_NORMAL);
    look(50000);  // more than an hour: the charger does not answer, say, and its last reading stays
    CHECK(gPowerState == POWER_STATE_NORMAL);
    CHECK(gPowerStateDebounce == 1);
    CHECK(reading(11.0f) == POWER_STATE_NORMAL);
    CHECK(statesSent().empty());
    CHECK(gRelaysSwitchedOff == 0);
    CHECK(reading(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE"}));
    CHECK(gRelaysSwitchedOff == MAX_RELAYS);
    // The same on the way up, a state at a time.
    CHECK(reading(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    look(50000);
    CHECK(gPowerState == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.6f) == POWER_STATE_LOW_POWER);
    look(50000);
    CHECK(gPowerState == POWER_STATE_LOW_POWER);
    CHECK(reading(12.6f) == POWER_STATE_LOW_POWER);
    CHECK(reading(12.6f) == POWER_STATE_LOW_POWER);
    CHECK(reading(12.6f) == POWER_STATE_ECO);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "LOW_POWER", "ECO"}));
    CHECK(gRelaysSwitchedOff == MAX_RELAYS);
  }
}

// A reading that is wrong, or two, among good ones: the sag while the modem sends, a bad read.
// A client that has both readers goes by the charger, and by the divider while the charger's link
// is down. The last reading of each is one reading, however often the client comes back to it: a
// link that comes and goes does not have one reading of the divider counted each time. (With one
// memory for both readers it was: a dip that the divider read once, and one reading of the charger
// between, made three.)
static void aReadingThatTheClientComesBackToIsNoNewOne() {
  startClient(12, "vin-divider");
  gConfig.solarCharger.enabled = true;
  CHECK(reading(12.6f) == POWER_STATE_NORMAL);
  CHECK(reading(11.0f) == POWER_STATE_NORMAL);  // the divider, while the link is down
  CHECK(gPowerStateDebounce == 1);
  gEffectiveVoltageSource = "mppt";  // the link is back, and the charger reads low too
  CHECK(reading(11.0f) == POWER_STATE_NORMAL);
  CHECK(gPowerStateDebounce == 2);
  gEffectiveVoltageSource = "vin-divider";  // down again: the divider has not been read since
  look(50000);
  CHECK(gPowerState == POWER_STATE_NORMAL);
  CHECK(gPowerStateDebounce == 2);
  CHECK(gPowerNotes.empty());
  CHECK(reading(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);  // ... and now it has
  CHECK(statesSent() == States({"CRITICAL_HIBERNATE"}));

  // On the way up it is the same, however often the link comes and goes before one of the two
  // is read again. (The charger is read anew whenever its link is back: its last reading is kept
  // all the same.)
  CHECK(reading(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);  // the divider
  gEffectiveVoltageSource = "mppt";
  CHECK(reading(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
  CHECK(gPowerStateDebounce == 2);
  for (int i = 0; i < 6; ++i) {
    gEffectiveVoltageSource = "vin-divider";
    look(50000);
    gEffectiveVoltageSource = "mppt";
    look(50000);
    CHECK(gPowerState == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gPowerStateDebounce == 2);
  }
  CHECK(reading(12.6f) == POWER_STATE_LOW_POWER);
  CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "LOW_POWER"}));

  // The readings like a 24 V battery's are counted the same way.
  startClient(24, "vin-divider");
  gConfig.solarCharger.enabled = true;
  CHECK(reading(25.2f) == POWER_STATE_NORMAL);
  gEffectiveVoltageSource = "mppt";
  CHECK(reading(25.2f) == POWER_STATE_NORMAL);
  CHECK(gBattery24VReads == 2);
  gEffectiveVoltageSource = "vin-divider";
  look(50000);
  gEffectiveVoltageSource = "mppt";
  look(50000);
  CHECK(gBattery24VReads == 2);
  gEffectiveVoltageSource = "vin-divider";
  CHECK(reading(25.2f) == POWER_STATE_NORMAL);
  CHECK(gBattery24VReads == 3);
}

static void aWrongReadingOrTwoChangeNothing() {
  // A state, the voltage that takes the client there, one that keeps it there, and those that ask
  // for a worse and for a better state (0: there is none).
  const struct {
    PowerState state;
    float into, keeps, worse, better;
  } kCases[] = {
      {POWER_STATE_NORMAL, 12.6f, 12.6f, 9.0f, 0.0f},
      {POWER_STATE_ECO, 11.9f, 12.1f, 9.0f, 13.5f},
      {POWER_STATE_LOW_POWER, 11.7f, 12.0f, 9.0f, 13.5f},
      {POWER_STATE_CRITICAL_HIBERNATE, 11.0f, 11.8f, 0.0f, 13.5f},
  };
  for (const char *source : {"mppt", "vin-divider"}) {
    for (const auto &c : kCases) {
      for (float wrong : {c.worse, c.better}) {
        if (wrong == 0.0f) {
          continue;
        }
        startClient(12, source);
        CHECK(stateAt(c.into) == c.state);
        const size_t told = gPowerNotes.size();
        const int switchedOff = gRelaysSwitchedOff;
        for (int round = 0; round < 3; ++round) {
          CHECK(reading(c.keeps) == c.state);
          CHECK(reading(wrong) == c.state);
          CHECK(reading(c.keeps) == c.state);
          CHECK(reading(wrong) == c.state);
          CHECK(reading(wrong) == c.state);
        }
        CHECK(reading(c.keeps) == c.state);
        CHECK(gPowerStateDebounce == 0);
        CHECK(gPowerNotes.size() == told);
        CHECK(gRelaysSwitchedOff == switchedOff);
        // Three in a row are no mistake.
        CHECK(reading(wrong) == c.state);
        CHECK(reading(wrong) == c.state);
        CHECK(reading(wrong) != c.state);
        CHECK((gPowerState > c.state) == (wrong == c.worse));
        CHECK(gPowerNotes.size() == told + 1);
      }
    }
  }
}

// The readings of a row can ask for different states. The client goes to the nearest of them: the
// worst reading of three does not decide alone how far a change goes.
static void aChangeGoesNoFurtherThanEveryReadingAsks() {
  const struct {
    float volts[3];
    PowerState state;
  } kRows[] = {
      {{11.9f, 11.4f, 11.7f}, POWER_STATE_ECO},
      {{11.4f, 11.4f, 11.9f}, POWER_STATE_ECO},
      {{11.9f, 11.9f, 11.4f}, POWER_STATE_ECO},
      {{11.7f, 11.7f, 11.4f}, POWER_STATE_LOW_POWER},
      {{11.4f, 11.7f, 11.4f}, POWER_STATE_LOW_POWER},
      {{11.4f, 11.3f, 11.2f}, POWER_STATE_CRITICAL_HIBERNATE},
  };
  for (const char *source : {"mppt", "vin-divider"}) {
    for (const auto &row : kRows) {
      startClient(12, source);
      CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
      CHECK(reading(row.volts[0]) == POWER_STATE_NORMAL);
      CHECK(reading(row.volts[1]) == POWER_STATE_NORMAL);
      CHECK(reading(row.volts[2]) == row.state);
      CHECK(statesSent() == States({getPowerStateDescription(row.state)}));
    }

    // From ECO as from NORMAL. A battery that does sink is followed all the way, a state at a
    // time; the reading that took the client a state down is not counted again there.
    startClient(12, source);
    CHECK(stateAt(11.9f) == POWER_STATE_ECO);
    CHECK(reading(11.4f) == POWER_STATE_ECO);
    CHECK(reading(11.7f) == POWER_STATE_ECO);
    CHECK(reading(11.4f) == POWER_STATE_LOW_POWER);
    look(50000);
    CHECK(gPowerState == POWER_STATE_LOW_POWER);
    CHECK(gPowerStateDebounce == 0);
    CHECK(reading(11.4f) == POWER_STATE_LOW_POWER);
    CHECK(reading(11.4f) == POWER_STATE_LOW_POWER);
    CHECK(reading(11.4f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(statesSent() == States({"ECO", "LOW_POWER", "CRITICAL_HIBERNATE"}));
  }
}

// A row is of readings that ask for a change the same way. One that asks for the other way begins
// a row of its own, and one that the present state fits ends the row.
static void aRowOfReadingsAsksOneWay() {
  for (const char *source : {"mppt", "vin-divider"}) {
    startClient(12, source);
    CHECK(stateAt(11.9f) == POWER_STATE_ECO);
    for (int i = 0; i < 4; ++i) {
      CHECK(reading(11.7f) == POWER_STATE_ECO);  // asks for LOW_POWER
      CHECK(gPowerStateDebounce == 1);
      CHECK(reading(11.0f) == POWER_STATE_ECO);  // for CRITICAL_HIBERNATE: the same way
      CHECK(gPowerStateDebounce == 2);
      CHECK(reading(12.5f) == POWER_STATE_ECO);  // for NORMAL
      CHECK(gPowerStateDebounce == 1);
      CHECK(reading(12.5f) == POWER_STATE_ECO);
      CHECK(gPowerStateDebounce == 2);
    }
    CHECK(reading(11.7f) == POWER_STATE_ECO);
    CHECK(reading(11.7f) == POWER_STATE_ECO);
    CHECK(reading(12.1f) == POWER_STATE_ECO);  // as ECO has it
    CHECK(gPowerStateDebounce == 0);
    CHECK(reading(11.7f) == POWER_STATE_ECO);
    CHECK(reading(11.7f) == POWER_STATE_ECO);
    CHECK(statesSent() == States({"ECO"}));
    CHECK(reading(11.7f) == POWER_STATE_LOW_POWER);

    // The other way: two that ask for CRITICAL_HIBERNATE do not let the row for ECO end there.
    CHECK(reading(11.0f) == POWER_STATE_LOW_POWER);
    CHECK(reading(11.0f) == POWER_STATE_LOW_POWER);
    CHECK(reading(12.5f) == POWER_STATE_LOW_POWER);
    CHECK(reading(12.5f) == POWER_STATE_LOW_POWER);
    CHECK(reading(12.5f) == POWER_STATE_ECO);
    CHECK(statesSent() == States({"ECO", "LOW_POWER", "ECO"}));
  }

  // Two readings of the charger and one of the divider, which takes over when the charger's link
  // goes down, are three: the divider is read all along, and what it read last is a reading
  // that the client has not counted (aReadingThatTheClientComesBackToIsNoNewOne()).
  startClient(12, "mppt");
  CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
  CHECK(reading(11.0f) == POWER_STATE_NORMAL);
  CHECK(reading(11.0f) == POWER_STATE_NORMAL);
  ++gVinReadCount;
  gEffectiveVoltageSource = "vin-divider";
  look(50000);
  CHECK(gPowerState == POWER_STATE_CRITICAL_HIBERNATE);
}

// What the server is told of a change: from where to where, at which voltage and after how long,
// and that a text is asked for CRITICAL_HIBERNATE alone.
static void theServerIsToldOfAChange() {
  startClient(12, "mppt");
  strlcpy(gConfig.siteName, "North Yard", sizeof(gConfig.siteName));
  gPowerStateChangeMillis = 0;  // no state was entered yet
  CHECK(stateAt(11.9f) == POWER_STATE_ECO);
  const unsigned long ecoAt = gPowerStateChangeMillis;
  CHECK(gPreviousPowerState == POWER_STATE_NORMAL);
  CHECK(stateAt(11.04f) == POWER_STATE_CRITICAL_HIBERNATE);
  const unsigned long asleepAt = gPowerStateChangeMillis;
  CHECK(gPreviousPowerState == POWER_STATE_ECO);
  CHECK(reading(12.3f) == POWER_STATE_CRITICAL_HIBERNATE);
  CHECK(reading(12.3f) == POWER_STATE_CRITICAL_HIBERNATE);
  CHECK(reading(12.3f) == POWER_STATE_LOW_POWER);
  const unsigned long awakeAt = gPowerStateChangeMillis;
  CHECK(gPreviousPowerState == POWER_STATE_CRITICAL_HIBERNATE);
  CHECK(ecoAt != 0 && asleepAt >= ecoAt + 2000 && awakeAt >= asleepAt + 2000);
  CHECK(gPowerNotes.size() == 3);
  if (gPowerNotes.size() == 3) {
    JsonDocument first, second, third;
    CHECK(!deserializeJson(first, gPowerNotes[0]));
    CHECK(!deserializeJson(second, gPowerNotes[1]));
    CHECK(!deserializeJson(third, gPowerNotes[2]));
    CHECK(first["c"] == gDeviceUID && first["s"] == "North Yard" && first["y"] == "power");
    CHECK(first["t"] == 1796515200u);
    CHECK(first["from"] == "NORMAL" && first["to"] == "ECO");
    CHECK(near(first["v"] | 0.0, 11.9, 0.001));
    CHECK(first["dur"].isNull() && first["se"].isNull());
    CHECK(second["from"] == "ECO" && second["to"] == "CRITICAL_HIBERNATE");
    CHECK(near(second["v"] | 0.0, 11.04, 0.001));
    CHECK(second["se"] == true);
    CHECK(second["dur"] == (asleepAt - ecoAt) / 1000UL);  // sent by the pass that makes the change
    CHECK(third["from"] == "CRITICAL_HIBERNATE" && third["to"] == "LOW_POWER");
    CHECK(near(third["v"] | 0.0, 12.3, 0.001));
    CHECK(third["se"].isNull());
    CHECK(third["dur"] == (awakeAt - asleepAt) / 1000UL);
  }
  CHECK(Serial.printed.find("Power reduced: ECO -> CRITICAL_HIBERNATE (11.04V)") != std::string::npos);
  CHECK(Serial.printed.find("Power recovered: CRITICAL_HIBERNATE -> LOW_POWER (12.30V)") != std::string::npos);
  Serial.printed.clear();
  CHECK(gPowerNoteSynced == std::vector<bool>({true, true, true}));  // each goes out at once
}

// Without a voltage there is no state to save power by: the charger's link is down and there is
// no divider, or a configuration has ended the battery's monitoring. Up to v2.6.0 the client went
// to NORMAL without a word then, and the server kept the state before.
// The relays that CRITICAL_HIBERNATE switched off stay off where only the reading is lost, as they
// did up to v2.6.0: the battery was too low for them when it was last read. Where the
// configuration reads the battery no more, they come back.
static void aClientWithoutAVoltageIsInNormalAndSaysSo() {
  for (const char *source : {"mppt", "vin-divider"}) {
    for (PowerState state : {POWER_STATE_ECO, POWER_STATE_LOW_POWER, POWER_STATE_CRITICAL_HIBERNATE}) {
      for (bool stillRead : {true, false}) {
        startClient(12, source);
        // A sensor whose alarm holds a relay until the alarm clears.
        gConfig.monitorCount = 1;
        strlcpy(gConfig.monitors[0].relayTargetClient, "dev:000000000000002",
                sizeof(gConfig.monitors[0].relayTargetClient));
        gConfig.monitors[0].relayMask = 1;
        gConfig.monitors[0].relayMode = RELAY_MODE_UNTIL_CLEAR;
        gMonitorState[0].highAlarmLatched = true;
        gRelayOnFor = 1;
        const float into = state == POWER_STATE_ECO ? 11.9f : state == POWER_STATE_LOW_POWER ? 11.7f : 11.0f;
        CHECK(stateAt(into) == state);
        const bool asleep = state == POWER_STATE_CRITICAL_HIBERNATE;
        CHECK(gRelaysSwitchedOff == (asleep ? MAX_RELAYS : 0));
        CHECK(gRelaysBack.empty());
        CHECK(reading(12.6f) == state);  // two readings that ask for a better state: their row ends
        CHECK(reading(12.6f) == state);
        CHECK(gPowerStateDebounce == 2);

        if (!stillRead) {
          // A configuration that reads the battery no more, taken in every state.
          aConfigurationArrives([] {
            gConfig.solarCharger.enabled = false;
            gConfig.vinMonitor.enabled = false;
          });
        }
        noVoltage();
        look(1);
        CHECK(gPowerState == POWER_STATE_NORMAL);
        CHECK(gPreviousPowerState == state);
        CHECK(gPowerStateDebounce == 0);
        const bool relayBack = asleep && !stillRead;
        CHECK(gRelaysBack == (relayBack ? std::vector<int>({0}) : std::vector<int>()));
        CHECK(statesSent() == States({getPowerStateDescription(state), "NORMAL"}));
        JsonDocument note;
        CHECK(!deserializeJson(note, gPowerNotes.back()));
        CHECK(note["from"] == getPowerStateDescription(state) && note["to"] == "NORMAL");
        CHECK(note["v"].isNull());  // no reading decided
        CHECK(note["se"].isNull());
        CHECK(Serial.printed.find("(no battery reading)") != std::string::npos);
        Serial.printed.clear();
        // It starts no session of the modem, as the notes of the other changes do: it goes with
        // the next one. A charger's link that comes and goes makes such a note each time.
        CHECK(gPowerNoteSynced == std::vector<bool>({true, false}));

        // Said once, however long it lasts.
        look(50000);
        CHECK(gPowerState == POWER_STATE_NORMAL);
        CHECK(gPowerNotes.size() == 2);
        CHECK(gRelaysBack.size() == (relayBack ? 1u : 0u));

        // The voltage is back as low as it was (after the configuration that has it read again):
        // three readings again, and no fewer.
        if (!stillRead) {
          aConfigurationArrives([source] {
            gConfig.solarCharger.enabled = strcmp(source, "mppt") == 0;
            gConfig.vinMonitor.enabled = !gConfig.solarCharger.enabled;
          });
        }
        CHECK(reading(into) == POWER_STATE_NORMAL);
        CHECK(reading(into) == POWER_STATE_NORMAL);
        CHECK(reading(into) == state);
        CHECK(gPowerNotes.size() == 3);
        CHECK(gPowerNoteSynced == std::vector<bool>({true, false, true}));  // the way back is told at once

        // A relay that stayed off, as its client lost the reading, comes back when a later sleep
        // ends by the readings: its alarm stands all the while.
        if (asleep) {
          CHECK(gRelaysSwitchedOff == 2 * MAX_RELAYS);
          CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
          CHECK(gRelaysBack.size() == (relayBack ? 2u : 1u));
        }
      }
    }
  }

  // A client in NORMAL has nothing to say, and a row that was under way ends there too.
  startClient(12, "mppt");
  CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
  CHECK(reading(11.0f) == POWER_STATE_NORMAL);
  CHECK(reading(11.0f) == POWER_STATE_NORMAL);
  CHECK(gPowerStateDebounce == 2);
  noVoltage();
  look(50);
  CHECK(gPowerState == POWER_STATE_NORMAL);
  CHECK(gPowerStateDebounce == 0);
  CHECK(reading(11.0f) == POWER_STATE_NORMAL);
  CHECK(gPowerStateDebounce == 1);
  CHECK(gPowerNotes.empty());
}

// A charger whose reader was started anew, by a configuration that changes its line settings or
// after a firmware update that failed, has no voltage for the client until it answers a poll. It
// is not taken for one whose link is down before SOLAR_COMM_FAILURE_THRESHOLD polls in a row have
// gone without an answer, as with a reader that runs: until then the client stays in its state.
// One poll that is missed would else wake a client in CRITICAL_HIBERNATE, which takes its
// configuration there now, until the next readings put it back to sleep and it says so once more.
static void aChargerStartedAnewIsGivenItsPolls() {
  for (PowerState state : {POWER_STATE_ECO, POWER_STATE_LOW_POWER, POWER_STATE_CRITICAL_HIBERNATE}) {
    const float into = state == POWER_STATE_ECO ? 11.9f : state == POWER_STATE_LOW_POWER ? 11.7f : 11.0f;
    const PowerState next = state == POWER_STATE_ECO         ? POWER_STATE_NORMAL
                            : state == POWER_STATE_LOW_POWER ? POWER_STATE_ECO
                                                             : POWER_STATE_LOW_POWER;
    // Every count of polls short of the limit: the state stays, nothing is said, and the relays
    // that CRITICAL_HIBERNATE switched off stay off, however long the next poll takes ...
    for (uint8_t unanswered = 0; unanswered < SOLAR_COMM_FAILURE_THRESHOLD; ++unanswered) {
      startClient(12, "mppt");
      CHECK(stateAt(into) == state);
      aConfigurationArrives();  // the reader's time-out, say: none of the power states' settings
      noVoltage(unanswered);
      look(50000);
      CHECK(gPowerState == state);
      CHECK(gPowerNotes.size() == 1);
      CHECK(gRelaysBack.empty());
      // ... and when the charger answers, its readings count as ever.
      CHECK(stateAt(into) == state);
      CHECK(gPowerNotes.size() == 1);
      CHECK(reading(12.6f) == state);
      CHECK(reading(12.6f) == state);
      CHECK(reading(12.6f) == next);
      CHECK(gPowerNotes.size() == 2);
    }
    // From the limit on the link is down, and the client is in NORMAL at once.
    for (int unanswered : {(int)SOLAR_COMM_FAILURE_THRESHOLD, SOLAR_COMM_FAILURE_THRESHOLD + 1, 100, 255}) {
      startClient(12, "mppt");
      CHECK(stateAt(into) == state);
      aConfigurationArrives();
      noVoltage((uint8_t)unanswered);
      look(1);
      CHECK(gPowerState == POWER_STATE_NORMAL);
      CHECK(statesSent() == States({getPowerStateDescription(state), "NORMAL"}));
    }
  }

  // The polls go by one after the other: a client that sleeps stays asleep through four of them,
  // and is awake with the fifth.
  startClient(12, "mppt");
  CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
  for (uint8_t unanswered = 1; unanswered < SOLAR_COMM_FAILURE_THRESHOLD; ++unanswered) {
    noVoltage(unanswered);
    look(3000);
    CHECK(gPowerState == POWER_STATE_CRITICAL_HIBERNATE);
  }
  noVoltage(SOLAR_COMM_FAILURE_THRESHOLD);
  look(1);
  CHECK(gPowerState == POWER_STATE_NORMAL);
  CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "NORMAL"}));

  // Polls without an answer are no readings: a row that was under way goes on behind them (the
  // reader was started anew after a firmware update that failed, which comes with no
  // configuration).
  startClient(12, "mppt");
  CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
  CHECK(reading(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
  CHECK(reading(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
  noVoltage(2);
  look(50000);
  CHECK(gPowerState == POWER_STATE_CRITICAL_HIBERNATE);
  CHECK(gPowerStateDebounce == 2);
  CHECK(reading(12.6f) == POWER_STATE_LOW_POWER);

  // The wait is for a reader that has not answered. One that answers, and has no voltage to
  // tell, leaves the client without one at once, as ever ...
  startClient(12, "mppt");
  CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
  CHECK(reading(0.0f) == POWER_STATE_NORMAL);
  CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "NORMAL"}));
  // ... and a client without a charger waits for no reader, whatever one that never ran holds.
  startClient(12, "vin-divider");
  CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
  noVoltage(0);
  look(1);
  CHECK(gPowerState == POWER_STATE_NORMAL);
  CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "NORMAL"}));
}

// A configuration starts the row over, since the limits that its readings were judged by may be
// others now, and leaves the state where it is: only readings change it. Up to v2.6.0 it set the
// state to NORMAL without a word, and a client in CRITICAL_HIBERNATE took no configuration at all.
static void aConfigurationLeavesTheStateToTheReadings() {
  for (const char *source : {"mppt", "vin-divider"}) {
    // Two readings that ask for a change, then a configuration that changes none of the settings
    // by which they were judged: nothing changes without a new reading, however long that takes,
    // and the next reading is the third of the row.
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives();
    CHECK(gPowerStateAfresh == 0);
    look(50000);
    CHECK(gPowerState == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gPowerNotes.size() == 1);
    CHECK(reading(12.6f) == POWER_STATE_LOW_POWER);  // a state at a time, as ever
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "LOW_POWER"}));

    // The server sends a configuration again each hour until it has the client's answer, and the
    // client takes the copies one a poll: on mains power every ten minutes, which is as often as
    // a divider is read in CRITICAL_HIBERNATE. A copy before every reading leaves the row as it
    // is, on the way up and on the way down. (A row that started over with every configuration
    // held the client in its state for as long as they came.)
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    for (int copy = 0; copy < 3; ++copy) {
      aConfigurationArrives();
      CHECK(gPowerStateDebounce == copy);
      CHECK(reading(12.6f) == (copy < 2 ? POWER_STATE_CRITICAL_HIBERNATE : POWER_STATE_LOW_POWER));
    }
    startClient(12, source);
    for (int copy = 0; copy < 3; ++copy) {
      aConfigurationArrives();
      CHECK(gPowerStateDebounce == copy);
      CHECK(reading(11.0f) == (copy < 2 ? POWER_STATE_NORMAL : POWER_STATE_CRITICAL_HIBERNATE));
    }
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE"}));

    // A configuration that changes one of these settings starts the row over: the readings before
    // it were judged by settings that hold no more, and one reading by the new ones is no row.
    // So for a limit to leave a state, which wakes nobody by itself ...
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.3f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.3f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.powerCriticalExitV = 12.25f; });
    CHECK(gPowerStateAfresh == 0);
    CHECK(gPowerStateDebounce == 0);
    CHECK(reading(12.3f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.3f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.3f) == POWER_STATE_LOW_POWER);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "LOW_POWER"}));
    // ... and for a limit below which a state begins, in a client that is in no state by it.
    startClient(12, source);
    CHECK(reading(11.95f) == POWER_STATE_NORMAL);
    CHECK(reading(11.95f) == POWER_STATE_NORMAL);
    aConfigurationArrives([] { gConfig.powerEcoEnterV = 11.9f; });
    CHECK(gPowerStateAfresh == 0);
    CHECK(gPowerStateDebounce == 0);
    CHECK(reading(11.85f) == POWER_STATE_NORMAL);
    CHECK(reading(11.85f) == POWER_STATE_NORMAL);
    CHECK(reading(11.85f) == POWER_STATE_ECO);
    CHECK(statesSent() == States({"ECO"}));

    // A battery that is as low as the limits say stays asleep, and nothing more is said of it,
    // however many configurations arrive: the server sends one again each hour until it has the
    // client's answer.
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    for (int i = 0; i < 6; ++i) {
      aConfigurationArrives();
      CHECK(stateAt(11.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    }
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE"}));
    CHECK(gRelaysSwitchedOff == MAX_RELAYS);

    // In the states between it is the same: no change without the readings for it, and a battery
    // between the two limits of its state stays there.
    startClient(12, source);
    CHECK(stateAt(11.7f) == POWER_STATE_LOW_POWER);
    aConfigurationArrives();
    CHECK(stateAt(11.7f) == POWER_STATE_LOW_POWER);
    aConfigurationArrives();
    CHECK(stateAt(12.2f) == POWER_STATE_LOW_POWER);
    CHECK(statesSent() == States({"LOW_POWER"}));
  }
}

// A configuration that changes a setting by which the client came into the power state that it is
// in: the limit below which that state begins, the battery's voltage, what the battery is read
// with. The state was reached by the settings before, so the next nine readings are judged as
// those of a client in NORMAL are, by the limits below which the states begin alone. A client that
// the new settings would not have put where it is leaves that state by three readings in a row,
// also while its battery reads between the two limits of the state. Up to v2.6.0 such a client was
// woken by any configuration that named its sensors, without a reading, once it had the
// configuration: asleep it had none.
static void aChangedPowerSettingHasTheReadingsJudgedAfresh() {
  for (const char *source : {"mppt", "vin-divider"}) {
    // A limit typed wrong: the client sleeps at a voltage that is good.
    startClient(12, source);
    aConfigurationArrives([] {
      gConfig.powerCriticalEnterV = 12.9f;
      gConfig.powerCriticalExitV = 13.1f;
    });
    CHECK(stateAt(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gPowerStateAfresh == 0);
    CHECK(reading(13.2f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(13.2f) == POWER_STATE_CRITICAL_HIBERNATE);
    // The configuration that puts it right. The two readings before it do not count on, and
    // nothing changes without a new reading, however long that takes.
    aConfigurationArrives([] {
      gConfig.powerCriticalEnterV = 0.0f;
      gConfig.powerCriticalExitV = 0.0f;
    });
    CHECK(gPowerStateAfresh == POWER_STATE_AFRESH_READINGS);
    look(50000);
    CHECK(gPowerState == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gPowerStateAfresh == POWER_STATE_AFRESH_READINGS);
    CHECK(gPowerNotes.size() == 1);
    // 12.1 V is less than a client needs to leave CRITICAL_HIBERNATE (12.2 V) and more than one
    // in NORMAL needs to stay there (12.0 V).
    CHECK(reading(12.1f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.1f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.1f) == POWER_STATE_NORMAL);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "NORMAL"}));
    CHECK(stateAt(12.1f) == POWER_STATE_NORMAL);
    CHECK(gPowerStateAfresh == 0);
    CHECK(gPowerNotes.size() == 2);

    // The client goes where the readings would put one that is awake, to the state among those
    // that the three ask for which is nearest to its own, and stays there at that voltage: for
    // the rest of the nine readings and after them. (11.5 V, 11.8 V and 12.0 V are the limits.)
    const struct {
      float volts[3];
      PowerState state;
    } kRows[] = {
        {{12.1f, 12.1f, 12.1f}, POWER_STATE_NORMAL},
        {{11.9f, 11.9f, 11.9f}, POWER_STATE_ECO},
        {{11.7f, 11.7f, 11.7f}, POWER_STATE_LOW_POWER},
        {{12.6f, 11.9f, 12.1f}, POWER_STATE_ECO},
        {{11.9f, 12.6f, 12.1f}, POWER_STATE_ECO},
        {{11.7f, 12.6f, 11.9f}, POWER_STATE_LOW_POWER},
        {{12.6f, 12.6f, 11.7f}, POWER_STATE_LOW_POWER},
    };
    for (const auto &row : kRows) {
      startClient(12, source);
      CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
      aConfigurationArrives([] { gConfig.vinMonitor.r1Kohm = 47.0f; });  // the divider described anew
      CHECK(reading(row.volts[0]) == POWER_STATE_CRITICAL_HIBERNATE);
      CHECK(reading(row.volts[1]) == POWER_STATE_CRITICAL_HIBERNATE);
      CHECK(reading(row.volts[2]) == row.state);
      const float stays = row.state == POWER_STATE_NORMAL ? 12.1f : row.state == POWER_STATE_ECO ? 11.9f : 11.7f;
      CHECK(stateAt(stays) == row.state);
      CHECK(gPowerStateAfresh == 0);
      CHECK(stateAt(stays) == row.state);
      CHECK(statesSent() == States({"CRITICAL_HIBERNATE", getPowerStateDescription(row.state)}));
    }

    // Three in a row are needed, as ever, and nine readings leave room for a wrong one or two.
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.batteryMonitor.nominalVoltage = 0; });
    for (int round = 0; round < 2; ++round) {
      CHECK(reading(11.9f) == POWER_STATE_CRITICAL_HIBERNATE);
      CHECK(reading(11.9f) == POWER_STATE_CRITICAL_HIBERNATE);
      CHECK(gPowerStateDebounce == 2);
      CHECK(reading(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);  // as the state has it: the row ends
      CHECK(gPowerStateDebounce == 0);
    }
    CHECK(reading(11.9f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(11.9f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gPowerStateAfresh == 1);
    CHECK(reading(11.9f) == POWER_STATE_ECO);  // the ninth
    CHECK(gPowerStateAfresh == 0);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "ECO"}));

    // After the nine the client is judged by the state that it is in again: a row that the ninth
    // does not end is over, and a battery between the two limits of its state stays there ...
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.solarCharger.modbusSlaveId = 3; });
    for (int i = 0; i < 7; ++i) {
      CHECK(reading(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    }
    CHECK(gPowerStateAfresh == 2);
    CHECK(reading(11.9f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gPowerStateDebounce == 1);
    CHECK(reading(11.9f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gPowerStateAfresh == 0);
    CHECK(gPowerStateDebounce == 0);
    CHECK(stateAt(11.9f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE"}));
    // ... until it reads what that state asks for, and then a state at a time.
    CHECK(reading(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.6f) == POWER_STATE_LOW_POWER);
    // (Readings above that limit: the first two of a row may be of the nine, and the third takes
    // the client a state up.)
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.solarCharger.modbusSlaveId = 3; });
    for (int i = 0; i < 7; ++i) {
      CHECK(reading(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    }
    CHECK(reading(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gPowerStateAfresh == 0);
    CHECK(gPowerStateDebounce == 2);
    CHECK(reading(12.6f) == POWER_STATE_LOW_POWER);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "LOW_POWER"}));

    // A battery that is as low as the new settings say stays asleep, and nothing is said of it.
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.vinMonitor.r2Kohm = 4.7f; });
    CHECK(stateAt(11.4f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gPowerStateAfresh == 0);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE"}));
    CHECK(gRelaysSwitchedOff == MAX_RELAYS);
    CHECK(gRelaysBack.empty());

    // A battery that reads lower than the client's state has it is followed down as ever.
    startClient(12, source);
    CHECK(stateAt(11.9f) == POWER_STATE_ECO);
    aConfigurationArrives([] { gConfig.vinMonitor.analogPin = 3; });
    CHECK(reading(11.7f) == POWER_STATE_ECO);
    CHECK(reading(11.0f) == POWER_STATE_ECO);
    CHECK(reading(11.0f) == POWER_STATE_LOW_POWER);
    CHECK(reading(11.0f) == POWER_STATE_LOW_POWER);
    CHECK(reading(11.0f) == POWER_STATE_LOW_POWER);
    CHECK(reading(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(statesSent() == States({"ECO", "LOW_POWER", "CRITICAL_HIBERNATE"}));

    // The server sends a configuration again each hour until it has the client's answer. The
    // first copy changes the setting, the others change nothing: they start no nine readings of
    // their own, and a battery between the two limits sleeps on after the first nine.
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    for (int copy = 0; copy < 6; ++copy) {
      aConfigurationArrives([] { gConfig.solarCharger.modbusSlaveId = 2; });
      CHECK(gPowerStateAfresh == (copy == 0 ? POWER_STATE_AFRESH_READINGS : 0));
      CHECK(stateAt(11.4f) == POWER_STATE_CRITICAL_HIBERNATE);
      CHECK(stateAt(11.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    }
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE"}));

    // The copies can come as often as the readings: a client on mains power takes one every ten
    // minutes, and reads its divider as often in CRITICAL_HIBERNATE. They leave the row and the
    // nine readings as the first copy set them: a client that slept by a wrong limit wakes by its
    // three readings, with a copy before each of them and one before each that follows. (A row
    // that started over with every copy never came to three, and the nine readings were used up.)
    startClient(12, source);
    aConfigurationArrives([] {
      gConfig.powerCriticalEnterV = 12.9f;
      gConfig.powerCriticalExitV = 13.1f;
    });
    CHECK(stateAt(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    const auto putRight = [] {
      gConfig.powerCriticalEnterV = 0.0f;
      gConfig.powerCriticalExitV = 0.0f;
    };
    for (int copy = 0; copy < 3; ++copy) {
      aConfigurationArrives(putRight);
      CHECK(gPowerStateAfresh == POWER_STATE_AFRESH_READINGS - copy);
      CHECK(gPowerStateDebounce == copy);
      CHECK(reading(12.1f) == (copy < 2 ? POWER_STATE_CRITICAL_HIBERNATE : POWER_STATE_NORMAL));
    }
    for (int copy = 3; copy < 12; ++copy) {
      aConfigurationArrives(putRight);
      CHECK(reading(12.1f) == POWER_STATE_NORMAL);
    }
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "NORMAL"}));

    // A second such configuration while the nine are counted starts them over, and the row with
    // them: it adds no readings to those that are left.
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.powerCriticalEnterV = 11.45f; });
    CHECK(reading(11.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(11.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gPowerStateAfresh == POWER_STATE_AFRESH_READINGS - 2);
    aConfigurationArrives([] { gConfig.powerCriticalEnterV = 11.5f; });
    CHECK(gPowerStateAfresh == POWER_STATE_AFRESH_READINGS);
    CHECK(reading(11.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(11.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(11.6f) == POWER_STATE_LOW_POWER);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "LOW_POWER"}));

    // What it costs: a battery that sank below a limit and has stood between that state's two
    // limits since is judged as one that never sank, once for each such configuration.
    startClient(12, source);
    CHECK(stateAt(11.4f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(stateAt(11.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.solarCharger.modbusBaudRate = 19200; });
    CHECK(reading(11.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(11.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(11.6f) == POWER_STATE_LOW_POWER);
    CHECK(stateAt(11.6f) == POWER_STATE_LOW_POWER);
    CHECK(stateAt(11.6f) == POWER_STATE_LOW_POWER);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "LOW_POWER"}));

    // A change to a worse state ends such readings: the client is in the new state by the limit
    // below which it begins, and leaves it by the limit that the way back asks for. A battery
    // that stands at a limit would otherwise take the client to and fro across it for as long as
    // the nine last, with a note to the server each time: at the limit of CRITICAL_HIBERNATE
    // with the relays off, on and off again, and the text of it twice.
    startClient(12, source);
    CHECK(stateAt(11.7f) == POWER_STATE_LOW_POWER);
    aConfigurationArrives([] { gConfig.solarCharger.modbusSlaveId = 4; });
    CHECK(gPowerStateAfresh == POWER_STATE_AFRESH_READINGS);
    CHECK(reading(11.45f) == POWER_STATE_LOW_POWER);
    CHECK(reading(11.45f) == POWER_STATE_LOW_POWER);
    CHECK(reading(11.45f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gPowerStateAfresh == 0);
    CHECK(stateAt(11.55f) == POWER_STATE_CRITICAL_HIBERNATE);  // a client in NORMAL would be in LOW_POWER there
    CHECK(stateAt(11.45f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(statesSent() == States({"LOW_POWER", "CRITICAL_HIBERNATE"}));
    CHECK(gRelaysSwitchedOff == MAX_RELAYS);
    // (Every worse state ends them, not CRITICAL_HIBERNATE alone.)
    startClient(12, source);
    CHECK(stateAt(11.9f) == POWER_STATE_ECO);
    aConfigurationArrives([] { gConfig.solarCharger.modbusSlaveId = 4; });
    CHECK(reading(11.75f) == POWER_STATE_ECO);
    CHECK(reading(11.75f) == POWER_STATE_ECO);
    CHECK(reading(11.75f) == POWER_STATE_LOW_POWER);
    CHECK(gPowerStateAfresh == 0);
    CHECK(stateAt(11.85f) == POWER_STATE_LOW_POWER);  // a client in NORMAL would be in ECO there
    CHECK(statesSent() == States({"ECO", "LOW_POWER"}));
    // ... and so after a way up: across the limit and back once, and no more.
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.solarCharger.modbusSlaveId = 4; });
    CHECK(reading(11.55f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(11.55f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(11.55f) == POWER_STATE_LOW_POWER);
    CHECK(gPowerStateAfresh == POWER_STATE_AFRESH_READINGS - 3);
    CHECK(reading(11.45f) == POWER_STATE_LOW_POWER);
    CHECK(reading(11.45f) == POWER_STATE_LOW_POWER);
    CHECK(reading(11.45f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gPowerStateAfresh == 0);
    CHECK(stateAt(11.55f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(stateAt(12.1f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "LOW_POWER", "CRITICAL_HIBERNATE"}));
    CHECK(gRelaysSwitchedOff == 2 * MAX_RELAYS);
    // A change to a better state leaves what is left of the nine: three readings that did not
    // agree took the client to the lowest state among those that they asked for, and the next
    // ones can take it on. One that dipped among the first three, while the modem sent the
    // answer to the configuration, would otherwise leave a client with a good battery in
    // LOW_POWER until it reads the 12.3 V that the way back from there asks for.
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.solarCharger.modbusSlaveId = 4; });
    CHECK(reading(12.1f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.1f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(11.6f) == POWER_STATE_LOW_POWER);
    CHECK(gPowerStateAfresh == POWER_STATE_AFRESH_READINGS - 3);
    CHECK(reading(12.1f) == POWER_STATE_LOW_POWER);
    CHECK(reading(12.1f) == POWER_STATE_LOW_POWER);
    CHECK(reading(12.1f) == POWER_STATE_NORMAL);
    CHECK(gPowerStateAfresh == 0);  // in NORMAL nothing is left to judge afresh
    CHECK(stateAt(12.1f) == POWER_STATE_NORMAL);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "LOW_POWER", "NORMAL"}));
    // ... a state at a time where the readings rise, and by the usual limits once the nine are
    // over: the way back to NORMAL asks for 12.4 V again.
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.solarCharger.modbusSlaveId = 4; });
    CHECK(reading(11.7f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(11.7f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(11.7f) == POWER_STATE_LOW_POWER);
    CHECK(reading(11.97f) == POWER_STATE_LOW_POWER);
    CHECK(reading(11.97f) == POWER_STATE_LOW_POWER);
    CHECK(reading(11.97f) == POWER_STATE_ECO);
    CHECK(gPowerStateAfresh == POWER_STATE_AFRESH_READINGS - 6);
    CHECK(reading(12.03f) == POWER_STATE_ECO);
    CHECK(reading(12.03f) == POWER_STATE_ECO);
    CHECK(gPowerStateAfresh == 1);
    CHECK(reading(11.97f) == POWER_STATE_ECO);  // the ninth: as the state has it
    CHECK(gPowerStateAfresh == 0);
    CHECK(stateAt(12.03f) == POWER_STATE_ECO);
    CHECK(stateAt(12.35f) == POWER_STATE_ECO);
    CHECK(stateAt(12.4f) == POWER_STATE_NORMAL);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "LOW_POWER", "ECO", "NORMAL"}));
    // A client in NORMAL is in no state by a setting, and has nothing to be judged afresh: it
    // goes down by the readings, and back by the limit of the state that it went to.
    startClient(12, source);
    aConfigurationArrives([] { gConfig.vinMonitor.r1Kohm = 47.0f; });
    CHECK(gPowerStateAfresh == 0);
    CHECK(reading(11.97f) == POWER_STATE_NORMAL);
    CHECK(reading(11.97f) == POWER_STATE_NORMAL);
    CHECK(reading(11.97f) == POWER_STATE_ECO);
    CHECK(stateAt(12.03f) == POWER_STATE_ECO);
    CHECK(stateAt(11.97f) == POWER_STATE_ECO);
    CHECK(statesSent() == States({"ECO"}));
    // A client that has lost its battery reading is in NORMAL, and what was left of the nine
    // readings is over with that change too.
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.solarCharger.modbusSlaveId = 4; });
    CHECK(reading(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gPowerStateAfresh == POWER_STATE_AFRESH_READINGS - 1);
    noVoltage();
    look(1);
    CHECK(gPowerState == POWER_STATE_NORMAL);
    CHECK(gPowerStateAfresh == 0);

    // The limit of another state says nothing about the state that the client is in. The readings
    // go by it from the next one on and are judged as ever: a battery between the two limits of
    // its state sleeps on, where nine readings judged afresh would wake it and the load could
    // take it below the limit again ...
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.powerEcoEnterV = 12.1f; });
    CHECK(gPowerStateAfresh == 0);
    CHECK(stateAt(11.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.powerLowEnterV = 11.9f; });
    CHECK(gPowerStateAfresh == 0);
    CHECK(stateAt(11.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(stateAt(12.1f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE"}));
    // ... a client in ECO goes down by a new limit of LOW_POWER as by the old one ...
    startClient(12, source);
    CHECK(stateAt(11.95f) == POWER_STATE_ECO);
    aConfigurationArrives([] { gConfig.powerLowEnterV = 12.0f; });
    CHECK(gPowerStateAfresh == 0);
    CHECK(reading(11.95f) == POWER_STATE_ECO);
    CHECK(reading(11.95f) == POWER_STATE_ECO);
    CHECK(reading(11.95f) == POWER_STATE_LOW_POWER);
    // ... and stays in ECO between its two limits after a new limit of CRITICAL_HIBERNATE, while
    // its own new limit has it judged afresh: ECO begins below 11.9 V now, and 11.95 V is above.
    startClient(12, source);
    CHECK(stateAt(11.95f) == POWER_STATE_ECO);
    aConfigurationArrives([] { gConfig.powerCriticalEnterV = 11.4f; });
    CHECK(gPowerStateAfresh == 0);
    CHECK(stateAt(12.3f) == POWER_STATE_ECO);
    aConfigurationArrives([] { gConfig.powerEcoEnterV = 11.9f; });
    CHECK(gPowerStateAfresh == POWER_STATE_AFRESH_READINGS);
    CHECK(reading(11.95f) == POWER_STATE_ECO);
    CHECK(reading(11.95f) == POWER_STATE_ECO);
    CHECK(reading(11.95f) == POWER_STATE_NORMAL);
    CHECK(statesSent() == States({"ECO", "NORMAL"}));
    // A client in NORMAL is in no state by a limit.
    startClient(12, source);
    aConfigurationArrives([] {
      gConfig.powerEcoEnterV = 12.1f;
      gConfig.powerLowEnterV = 11.9f;
      gConfig.powerCriticalEnterV = 11.6f;
    });
    CHECK(gPowerStateAfresh == 0);

    // A limit to leave a state is none of these settings: no client is in a state by one. A new
    // one counts from the next reading on, for the state that the client is in, and a battery
    // between the two limits sleeps on.
    startClient(12, source);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.powerEcoExitV = 12.9f; });
    CHECK(gPowerStateAfresh == 0);
    CHECK(stateAt(11.9f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.powerCriticalExitV = 12.5f; });  // higher: 12.3 V wakes it no more
    CHECK(gPowerStateAfresh == 0);
    CHECK(stateAt(12.3f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.powerCriticalExitV = 11.7f; });  // lower: 11.7 V does, a state up
    CHECK(gPowerStateAfresh == 0);
    CHECK(stateAt(11.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(11.7f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(11.7f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(11.7f) == POWER_STATE_LOW_POWER);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "LOW_POWER"}));
  }

  // A 24 V battery is judged afresh by its own limits (twice those of a 12 V one).
  startClient(24, "mppt");
  CHECK(stateAt(25.2f) == POWER_STATE_NORMAL);
  CHECK(stateAt(22.0f) == POWER_STATE_CRITICAL_HIBERNATE);
  aConfigurationArrives([] { gConfig.vinMonitor.enabled = true; });
  CHECK(reading(23.8f) == POWER_STATE_CRITICAL_HIBERNATE);
  CHECK(reading(23.8f) == POWER_STATE_CRITICAL_HIBERNATE);
  CHECK(reading(23.8f) == POWER_STATE_ECO);
  CHECK(stateAt(23.8f) == POWER_STATE_ECO);
}

// The settings by which a client comes into a power state. A configuration that changes one by
// which the client came into the state that it is in has the next nine readings judged afresh:
// the limit below which that state begins, or the battery (its voltage, or what it is read with).
// Where it is the battery, the count for a 24 V battery starts over too; a limit alone leaves
// that count, as the battery is read as before. A configuration that changes another limit, of
// another state or one to leave a state, does neither: it starts the row of readings over, as
// these do, and no more. One that changes anything else leaves the row as well.
static void theSettingsThatThePowerStatesGoBy() {
  startClient(12, "mppt");
  gConfig.powerEcoEnterV = 12.0f;
  gConfig.powerLowEnterV = 11.8f;
  gConfig.powerCriticalEnterV = 11.5f;
  gConfig.powerEcoExitV = 12.4f;
  gConfig.powerLowExitV = 12.3f;
  gConfig.powerCriticalExitV = 12.2f;
  gConfig.vinMonitor.r1Kohm = 47.0f;
  gConfig.vinMonitor.r2Kohm = 10.0f;
  gConfig.vinMonitor.analogPin = 7;
  gConfig.solarCharger.modbusSlaveId = 1;
  gConfig.solarCharger.modbusBaudRate = 9600;
  const ClientConfig start = gConfig;
  // What a configuration that makes `change` to these settings is taken for by a client in
  // `state`: one that changes the battery (BATTERY), the limit of its state alone (LIMIT),
  // another limit (ROW: the row of readings starts over, and no more), or none of the settings
  // that the readings are judged by (NONE: the row goes on). It is taken in a row of readings,
  // two of them like a 24 V battery's.
  enum Kind { NONE, ROW, LIMIT, BATTERY };
  const auto kindOf = [&start](void (*change)(), PowerState state) {
    gConfig = start;
    gPowerState = state;
    gPowerStateAfresh = 0;
    gPowerStateDebounce = gBattery24VReads = 2;
    aConfigurationArrives(change);
    CHECK(gPowerState == state);
    CHECK(gPowerStateDebounce == 0 || gPowerStateDebounce == 2);
    CHECK(gPowerStateAfresh == 0 || gPowerStateAfresh == POWER_STATE_AFRESH_READINGS);
    // (A client in NORMAL has no readings to be judged afresh: they are judged so as it is.)
    CHECK(gBattery24VReads == 2 ||
          (gBattery24VReads == 0 && (gPowerStateAfresh != 0) == (state != POWER_STATE_NORMAL)));
    // The row goes on only where nothing else starts over.
    CHECK(gPowerStateDebounce == 0 || (gBattery24VReads == 2 && gPowerStateAfresh == 0));
    return gBattery24VReads == 0 ? BATTERY : gPowerStateAfresh != 0 ? LIMIT : gPowerStateDebounce == 0 ? ROW : NONE;
  };
  const PowerState ECO = POWER_STATE_ECO, LOW = POWER_STATE_LOW_POWER, CRITICAL = POWER_STATE_CRITICAL_HIBERNATE;
  for (PowerState state : {POWER_STATE_NORMAL, ECO, LOW, CRITICAL}) {
    CHECK(kindOf([] {}, state) == NONE);

    // A limit is one for the state that begins below it, and for no other. NORMAL has none.
    CHECK(kindOf([] { gConfig.powerEcoEnterV += 0.1f; }, state) == (state == ECO ? LIMIT : ROW));
    CHECK(kindOf([] { gConfig.powerLowEnterV += 0.1f; }, state) == (state == LOW ? LIMIT : ROW));
    CHECK(kindOf([] { gConfig.powerCriticalEnterV += 0.1f; }, state) == (state == CRITICAL ? LIMIT : ROW));
    CHECK(kindOf([] {
      gConfig.powerEcoEnterV = 12.1f;
      gConfig.powerLowEnterV = 11.9f;
      gConfig.powerCriticalEnterV = 11.6f;
    }, state) == (state == POWER_STATE_NORMAL ? ROW : LIMIT));
    // The battery is one in every state.
    CHECK(kindOf([] { gConfig.vinMonitor.r1Kohm += 0.1f; }, state) == BATTERY);
    CHECK(kindOf([] { gConfig.vinMonitor.r2Kohm += 0.1f; }, state) == BATTERY);
    CHECK(kindOf([] { gConfig.batteryMonitor.nominalVoltage = 24; }, state) == BATTERY);
    CHECK(kindOf([] { gConfig.vinMonitor.enabled = true; }, state) == BATTERY);
    CHECK(kindOf([] { gConfig.vinMonitor.analogPin = 6; }, state) == BATTERY);
    CHECK(kindOf([] { gConfig.solarCharger.enabled = false; }, state) == BATTERY);
    CHECK(kindOf([] { gConfig.solarCharger.modbusSlaveId = 2; }, state) == BATTERY);
    CHECK(kindOf([] { gConfig.solarCharger.modbusBaudRate = 19200; }, state) == BATTERY);
    // Two settings that change places are two changes, and a limit with the battery is the battery.
    CHECK(kindOf([] { std::swap(gConfig.powerEcoEnterV, gConfig.powerLowEnterV); }, state) ==
          (state == ECO || state == LOW ? LIMIT : ROW));
    CHECK(kindOf([] { std::swap(gConfig.powerLowEnterV, gConfig.powerCriticalEnterV); }, state) ==
          (state == LOW || state == CRITICAL ? LIMIT : ROW));
    CHECK(kindOf([] { std::swap(gConfig.vinMonitor.r1Kohm, gConfig.vinMonitor.r2Kohm); }, state) == BATTERY);
    CHECK(kindOf([] {
      gConfig.vinMonitor.analogPin = 1;
      gConfig.solarCharger.modbusSlaveId = 7;
    }, state) == BATTERY);
    CHECK(kindOf([] {
      gConfig.powerCriticalEnterV = 11.0f;
      gConfig.solarCharger.modbusSlaveId = 7;
    }, state) == BATTERY);
    // (A limit is no resistor: 47 as the limit of ECO and 12 kilohms are two changes.)
    CHECK(kindOf([] { std::swap(gConfig.powerEcoEnterV, gConfig.vinMonitor.r1Kohm); }, state) == BATTERY);

    // No client is in a state by a limit to leave one: these start the row over in every state,
    // one by one, all three, and where two of them change places ...
    CHECK(kindOf([] { gConfig.powerEcoExitV += 0.1f; }, state) == ROW);
    CHECK(kindOf([] { gConfig.powerLowExitV += 0.1f; }, state) == ROW);
    CHECK(kindOf([] { gConfig.powerCriticalExitV += 0.1f; }, state) == ROW);
    CHECK(kindOf([] {
      gConfig.powerEcoExitV = 0.0f;
      gConfig.powerLowExitV = 13.0f;
      gConfig.powerCriticalExitV = 14.0f;
    }, state) == ROW);
    CHECK(kindOf([] { std::swap(gConfig.powerEcoExitV, gConfig.powerLowExitV); }, state) == ROW);
    CHECK(kindOf([] { std::swap(gConfig.powerLowExitV, gConfig.powerCriticalExitV); }, state) == ROW);
    // (... and a limit to leave a state is none below which one begins: 12.4 V and 12.0 V that
    // change places are two changes for ECO, and for the others they are no more than a row.)
    CHECK(kindOf([] { std::swap(gConfig.powerEcoEnterV, gConfig.powerEcoExitV); }, state) ==
          (state == ECO ? LIMIT : ROW));
    // The readings are judged by nothing else: not by the site, the sensors, how often and how
    // long the charger is asked, the battery's kind, what the client is powered by.
    CHECK(kindOf([] {
      strlcpy(gConfig.siteName, "North Yard", sizeof(gConfig.siteName));
      gConfig.monitorCount = 3;
      gConfig.solarCharger.pollIntervalSec = 30;
      gConfig.solarCharger.modbusTimeoutMs = 900;
      gConfig.vinMonitor.pollIntervalSec = 30;
      gConfig.batteryMonitor.batteryType = BATTERY_TYPE_LIFEPO4;
      gConfig.solarPowered = !gConfig.solarPowered;
    }, state) == NONE);
  }

  // Volts and kilohms count to the thousandth: the float next to a value is that value, as is the
  // value that came through the text of a configuration and back.
  CHECK(kindOf([] { gConfig.powerCriticalEnterV = nextafterf(11.5f, 12.0f); }, CRITICAL) == NONE);
  CHECK(kindOf([] { gConfig.powerCriticalEnterV = nextafterf(11.5f, 0.0f); }, CRITICAL) == NONE);
  CHECK(kindOf([] { gConfig.powerCriticalEnterV = (float)strtod("11.5", nullptr); }, CRITICAL) == NONE);
  CHECK(kindOf([] { gConfig.powerCriticalEnterV = 11.5004f; }, CRITICAL) == NONE);
  CHECK(kindOf([] { gConfig.powerCriticalEnterV = 11.4996f; }, CRITICAL) == NONE);
  CHECK(kindOf([] { gConfig.powerCriticalEnterV = 11.5006f; }, CRITICAL) == LIMIT);
  CHECK(kindOf([] { gConfig.powerCriticalEnterV = 11.4994f; }, CRITICAL) == LIMIT);
  CHECK(kindOf([] { gConfig.powerCriticalEnterV = -11.5f; }, CRITICAL) == LIMIT);
  CHECK(kindOf([] { gConfig.powerCriticalEnterV = 999999.0f; }, CRITICAL) == LIMIT);
  CHECK(kindOf([] { gConfig.powerLowEnterV = 11.8004f; }, LOW) == NONE);
  CHECK(kindOf([] { gConfig.powerLowEnterV = 11.8006f; }, LOW) == LIMIT);
  CHECK(kindOf([] { gConfig.powerEcoEnterV = 12.0004f; }, ECO) == NONE);
  CHECK(kindOf([] { gConfig.powerEcoEnterV = 11.9994f; }, ECO) == LIMIT);
  CHECK(kindOf([] { gConfig.vinMonitor.r1Kohm = nextafterf(47.0f, 48.0f); }, CRITICAL) == NONE);
  CHECK(kindOf([] { gConfig.vinMonitor.r1Kohm = (float)strtod("47", nullptr); }, CRITICAL) == NONE);
  CHECK(kindOf([] { gConfig.vinMonitor.r2Kohm = 10.0004f; }, CRITICAL) == NONE);
  CHECK(kindOf([] { gConfig.vinMonitor.r2Kohm = 10.0006f; }, CRITICAL) == BATTERY);
  CHECK(kindOf([] { gConfig.vinMonitor.r2Kohm = 9.9994f; }, CRITICAL) == BATTERY);
  CHECK(kindOf([] { gConfig.powerEcoEnterV = 12.0004f; }, CRITICAL) == NONE);
  CHECK(kindOf([] { gConfig.powerEcoEnterV = 12.0006f; }, CRITICAL) == ROW);
  CHECK(kindOf([] { gConfig.powerCriticalExitV = nextafterf(12.2f, 13.0f); }, CRITICAL) == NONE);
  CHECK(kindOf([] { gConfig.powerCriticalExitV = (float)strtod("12.2", nullptr); }, CRITICAL) == NONE);
  CHECK(kindOf([] { gConfig.powerCriticalExitV = 12.2004f; }, CRITICAL) == NONE);
  CHECK(kindOf([] { gConfig.powerCriticalExitV = 12.2006f; }, CRITICAL) == ROW);
  CHECK(kindOf([] { gConfig.powerLowExitV = 12.2994f; }, POWER_STATE_NORMAL) == ROW);
  CHECK(kindOf([] { gConfig.powerEcoExitV = 12.3996f; }, LOW) == NONE);

  // A figure that is no voltage counts as none (0, where the limit is the firmware's own): no
  // number, or one beyond any battery. A limit that was not set stays unset by it.
  CHECK(kindOf([] { gConfig.powerCriticalEnterV = 0.0f; }, CRITICAL) == LIMIT);
  for (float figure : {NAN, INFINITY, -INFINITY, 1.0e6f, -1.0e6f, 3.0e38f, -3.0e38f}) {
    gConfig = start;
    gConfig.powerCriticalEnterV = figure;
    gConfig.powerCriticalExitV = figure;
    gConfig.vinMonitor.r1Kohm = figure;
    gPowerState = CRITICAL;
    gPowerStateAfresh = 0;
    gPowerStateDebounce = 2;
    aConfigurationArrives([] {
      gConfig.powerCriticalEnterV = 0.0f;
      gConfig.powerCriticalExitV = 0.0f;
      gConfig.vinMonitor.r1Kohm = 0.0f;
    });
    CHECK(gPowerStateAfresh == 0);
    CHECK(gPowerStateDebounce == 2);
  }
  gPowerStateDebounce = 0;
  gPowerState = POWER_STATE_NORMAL;
}

// The relays that CRITICAL_HIBERNATE switches off come back after it for the sensors whose alarm
// stands (MED-15). The alarms are those that stood when the client went to sleep: asleep it reads
// no sensor, and a configuration that it takes there leaves the sensors as they are until the
// sleep is over (theSensorsAreSetUpAfterTheSleep()).
static void aRelayThatAnAlarmHoldsComesBackAfterTheSleep() {
  for (const char *source : {"mppt", "vin-divider"}) {
    for (bool configuredAsleep : {false, true}) {
      startClient(12, source);
      // Five sensors with a relay each. Sensor 0: a high alarm holds its relay until it clears.
      // 1: an alarm, and a relay that is on for a moment. 2: no alarm, and no relay on. 3: no
      // alarm, and its relay is on (the server's command, say). 4: a low alarm holds its relay
      // until the server resets it.
      gConfig.monitorCount = 5;
      for (uint8_t i = 0; i < 5; ++i) {
        strlcpy(gConfig.monitors[i].relayTargetClient, "dev:000000000000002",
                sizeof(gConfig.monitors[i].relayTargetClient));
        gConfig.monitors[i].relayMask = (uint8_t)(1U << (i % MAX_RELAYS));
        gConfig.monitors[i].relayMode = RELAY_MODE_UNTIL_CLEAR;
      }
      gConfig.monitors[1].relayMode = RELAY_MODE_MOMENTARY;
      gConfig.monitors[4].relayMode = RELAY_MODE_MANUAL_RESET;
      gMonitorState[0].highAlarmLatched = true;
      gMonitorState[1].highAlarmLatched = true;
      gMonitorState[4].lowAlarmLatched = true;
      gRelayOnFor = 1U << 0 | 1U << 1 | 1U << 3 | 1U << 4;
      CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
      CHECK(gRelaysSwitchedOff == MAX_RELAYS);
      CHECK(gRelaysBack.empty());
      if (configuredAsleep) {
        aConfigurationNamesTheSensors([] {});
      }
      CHECK(stateAt(11.6f) == POWER_STATE_CRITICAL_HIBERNATE);
      CHECK(gRelaysBack.empty());
      CHECK(reading(12.3f) == POWER_STATE_CRITICAL_HIBERNATE);
      CHECK(reading(12.3f) == POWER_STATE_CRITICAL_HIBERNATE);
      CHECK(gRelaysBack.empty());
      CHECK(reading(12.3f) == POWER_STATE_LOW_POWER);
      CHECK(gRelaysBack == std::vector<int>({0, 4}));
      // Once: the states that follow switch nothing.
      CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
      CHECK(gRelaysBack.size() == 2);
      CHECK(gRelaysSwitchedOff == MAX_RELAYS);

      // The alarms have ended, and the relay that waits for the server's reset is still on. The
      // next sleep has nothing to bring back: no alarm stands.
      memset(gMonitorState, 0, sizeof(gMonitorState));
      gRelayOnFor = 1U << 4;
      CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
      CHECK(gRelaysSwitchedOff == 2 * MAX_RELAYS);
      CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
      CHECK(gRelaysBack.size() == 2);
    }

    // A configuration taken asleep can take the relay from a sensor (the client then switches it
    // off for good: applyConfigUpdate()), name no client for it, or end the sensor's alarms (it
    // takes the alarm back at once then). Such a relay does not come back, and neither does one
    // that is on no more for another reason.
    for (int taken = 0; taken < 4; ++taken) {
      startClient(12, source);
      gConfig.monitorCount = 2;
      for (uint8_t i = 0; i < 2; ++i) {
        strlcpy(gConfig.monitors[i].relayTargetClient, "dev:000000000000002",
                sizeof(gConfig.monitors[i].relayTargetClient));
        gConfig.monitors[i].relayMask = (uint8_t)(1U << i);
        gConfig.monitors[i].relayMode = RELAY_MODE_UNTIL_CLEAR;
        gMonitorState[i].highAlarmLatched = true;
      }
      gRelayOnFor = 3;
      CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
      aConfigurationNamesTheSensors([taken] {
        if (taken == 0) {
          gConfig.monitors[0].relayMask = 0;
        } else if (taken == 1) {
          gConfig.monitors[0].relayTargetClient[0] = '\0';
        } else if (taken == 2) {
          gMonitorState[0].highAlarmLatched = false;
        } else {
          gRelayOnFor = 2;
        }
      });
      CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
      CHECK(gRelaysBack == std::vector<int>({1}));
    }

    // A client that wakes as a changed setting has its readings judged afresh has its relays back
    // as one that wakes by the limit of its state.
    startClient(12, source);
    gConfig.monitorCount = 1;
    strlcpy(gConfig.monitors[0].relayTargetClient, "dev:000000000000002",
            sizeof(gConfig.monitors[0].relayTargetClient));
    gConfig.monitors[0].relayMask = 1;
    gConfig.monitors[0].relayMode = RELAY_MODE_UNTIL_CLEAR;
    gMonitorState[0].lowAlarmLatched = true;
    gRelayOnFor = 1;
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationNamesTheSensors([] { gConfig.powerCriticalEnterV = 10.5f; });
    CHECK(reading(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gRelaysBack.empty());
    CHECK(reading(11.0f) == POWER_STATE_LOW_POWER);
    CHECK(gRelaysBack == std::vector<int>({0}));
  }
}

// A configuration that a client takes in CRITICAL_HIBERNATE counts at once for its settings, and
// its part for the sensors waits until the client is out of that state: asleep it reads no sensor
// and says nothing of them. Setting the sensors up again takes back every alarm that stands, at
// the server too, until the readings that follow raise it again. Done in the sleep, the server
// would show a tank in alarm as in order for as long as the client sleeps, and no relay would
// come back after it. So it is done when the sleep ends, after the relays: the order that the two
// had up to v2.6.0, when the configuration itself waited for the end of the sleep.
static void theSensorsAreSetUpAfterTheSleep() {
  typedef std::vector<std::string> Steps;
  const auto oneSensorInAlarm = [] {
    gConfig.monitorCount = 1;
    strlcpy(gConfig.monitors[0].relayTargetClient, "dev:000000000000002",
            sizeof(gConfig.monitors[0].relayTargetClient));
    gConfig.monitors[0].relayMask = 1;
    gConfig.monitors[0].relayMode = RELAY_MODE_UNTIL_CLEAR;
    gMonitorState[0].highAlarmLatched = true;
    gRelayOnFor = 1;
  };
  for (const char *source : {"mppt", "vin-divider"}) {
    // Asleep nothing is set up, however many configurations come and however long it lasts: the
    // alarm stands.
    startClient(12, source);
    oneSensorInAlarm();
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gSteps == Steps({"note"}));
    for (int copy = 0; copy < 6; ++copy) {
      aConfigurationNamesTheSensors([] {});
      CHECK(gSensorSetupOwed);
      CHECK(stateAt(11.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    }
    CHECK(gSteps == Steps({"note"}));
    CHECK(gMonitorState[0].highAlarmLatched);
    // The sleep ends: the relay comes back by the alarm, the server is told of the change, and
    // then the sensors are set up, once.
    gSteps.clear();
    CHECK(reading(12.3f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.3f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(gSteps.empty());
    CHECK(reading(12.3f) == POWER_STATE_LOW_POWER);
    CHECK(gSteps == Steps({"relay 0", "note", "sensors", "baselines"}));
    CHECK(!gSensorSetupOwed);
    CHECK(!gMonitorState[0].highAlarmLatched);
    // The changes that follow set nothing up, and neither does the next sleep or its end.
    gSteps.clear();
    CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
    CHECK(gSteps == Steps({"note", "note", "note", "note", "note", "note"}));

    // A client that never had a configuration in its sleep sets nothing up after it.
    startClient(12, source);
    oneSensorInAlarm();
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    gSteps.clear();
    CHECK(reading(12.3f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.3f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.3f) == POWER_STATE_LOW_POWER);
    CHECK(gSteps == Steps({"relay 0", "note"}));
    CHECK(gMonitorState[0].highAlarmLatched);

    // A configuration that comes while the client is awake has the sensors set up at once, in
    // whichever state, and leaves nothing owed for a sleep that follows.
    for (float volts : {12.6f, 11.9f, 11.7f}) {
      startClient(12, source);
      oneSensorInAlarm();
      stateAt(volts);
      CHECK(gPowerState != POWER_STATE_CRITICAL_HIBERNATE);
      gSteps.clear();
      aConfigurationNamesTheSensors([] {});
      CHECK(gSteps == Steps({"sensors", "baselines"}));
      CHECK(!gSensorSetupOwed);
      CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
      CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
      CHECK(std::count(gSteps.begin(), gSteps.end(), "sensors") == 1);
    }

    // A sleep that ends because the battery's reading is lost: the relay stays off, as the
    // battery is still read by the configuration, and the sensors are set up all the same.
    startClient(12, source);
    oneSensorInAlarm();
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationNamesTheSensors([] {});
    gSteps.clear();
    noVoltage();
    look(1);
    CHECK(gPowerState == POWER_STATE_NORMAL);
    CHECK(gSteps == Steps({"note", "sensors", "baselines"}));
    CHECK(!gSensorSetupOwed);
    look(50000);
    CHECK(gSteps.size() == 3);
    // ... and one that ends because the configuration reads the battery no more: the relay is
    // back first.
    startClient(12, source);
    oneSensorInAlarm();
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationNamesTheSensors([] {
      gConfig.solarCharger.enabled = false;
      gConfig.vinMonitor.enabled = false;
    });
    gSteps.clear();
    noVoltage();
    look(1);
    CHECK(gPowerState == POWER_STATE_NORMAL);
    CHECK(gSteps == Steps({"relay 0", "note", "sensors", "baselines"}));

    // A sleep that ends as a changed setting has the readings judged afresh.
    startClient(12, source);
    oneSensorInAlarm();
    CHECK(stateAt(11.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationNamesTheSensors([] { gConfig.powerCriticalEnterV = 10.5f; });
    gSteps.clear();
    CHECK(stateAt(11.9f) == POWER_STATE_ECO);
    CHECK(gSteps == Steps({"relay 0", "note", "sensors", "baselines"}));
  }
}

// By a 12 V battery's limits the client would wake up while a 24 V battery gets worse.
static void a24VoltBatteryIsOneHoweverFarItSinks() {
  for (const char *source : {"mppt", "vin-divider"}) {
    startClient(24, source);
    CHECK(stateAt(25.2f) == POWER_STATE_NORMAL);
    CHECK(stateAt(23.9f) == POWER_STATE_ECO);
    CHECK(stateAt(23.5f) == POWER_STATE_LOW_POWER);
    for (float volts : {22.9f, 20.0f, 17.1f, 17.0f, 16.9f, 14.5f, 12.6f, 12.1f, 9.0f}) {
      CHECK(stateAt(volts) == POWER_STATE_CRITICAL_HIBERNATE);
    }
    // No voltage for a while: the charger does not answer.
    noVoltage();
    look(50);
    CHECK(gPowerState == POWER_STATE_NORMAL);
    CHECK(stateAt(13.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    // Charged again.
    CHECK(stateAt(17.5f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(stateAt(24.3f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(stateAt(24.5f) == POWER_STATE_LOW_POWER);
    CHECK(stateAt(24.7f) == POWER_STATE_ECO);
    CHECK(stateAt(24.9f) == POWER_STATE_NORMAL);

    // Nor does a configuration make a 12 V battery of it, unless it changes the battery's voltage
    // or what the battery is read with: the client takes its configuration in CRITICAL_HIBERNATE
    // too, and the server sends each one again every hour until it has the client's answer. By the
    // limits of a 12 V battery the client would wake at 16.5 V, and draw on a battery that is
    // nearly empty.
    startClient(24, source);
    CHECK(stateAt(25.2f) == POWER_STATE_NORMAL);
    CHECK(stateAt(22.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    for (int copy = 0; copy < 6; ++copy) {
      aConfigurationArrives();
      CHECK(stateAt(16.5f) == POWER_STATE_CRITICAL_HIBERNATE);
      CHECK(stateAt(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
      aConfigurationArrives([] { gConfig.powerLowExitV = 24.7f; });  // a limit to leave a state is no such setting
      CHECK(stateAt(16.5f) == POWER_STATE_CRITICAL_HIBERNATE);
    }
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE"}));
    // A new limit of the state that it sleeps in has the next readings judged afresh, and leaves
    // the battery what it was taken for: it is read as before. (The second configuration takes
    // the limit back: by a 12 V battery's own limits 16.5 V would wake the client.)
    for (float limit : {22.0f, 0.0f}) {
      aConfigurationArrives([limit] { gConfig.powerCriticalEnterV = limit; });
      CHECK(gPowerStateAfresh == POWER_STATE_AFRESH_READINGS);
      CHECK(gBattery24VReads == POWER_STATE_DEBOUNCE_COUNT);
      CHECK(stateAt(16.5f) == POWER_STATE_CRITICAL_HIBERNATE);
      CHECK(gPowerStateAfresh == 0);
    }
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE"}));
    // One that changes what the battery is read with has the battery looked at anew. Above
    // SOLAR_24V_SYSTEM_MIN_V it still reads as a 24 V battery, and sleeps on ...
    aConfigurationArrives([] { gConfig.vinMonitor.r1Kohm = 100.0f; });
    CHECK(stateAt(17.5f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(stateAt(16.5f) == POWER_STATE_CRITICAL_HIBERNATE);  // three such readings were enough again
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE"}));
    // ... and below it the client cannot tell the two batteries apart, as after a restart.
    aConfigurationArrives([] { gConfig.vinMonitor.r1Kohm = 47.0f; });
    CHECK(reading(16.5f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(16.5f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(16.5f) == POWER_STATE_NORMAL);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "NORMAL"}));
  }
}

// 24 V chosen for a 12 V battery by mistake: the client stays awake, to take the configuration
// that puts it right without the wait for the Notecard's check-in of a sleeping client, also after
// a wrong reading or two.
static void a12VoltBatteryIsNotTakenForA24VoltOne() {
  for (const char *source : {"mppt", "vin-divider"}) {
    startClient(24, source);
    CHECK(stateAt(14.8f) == POWER_STATE_NORMAL);
    CHECK(stateAt(17.0f) == POWER_STATE_NORMAL);
    CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
    CHECK(stateAt(11.9f) == POWER_STATE_ECO);
    CHECK(stateAt(10.0f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
    // Two readings like those of a 24 V battery do not make it one, twice over, and the client
    // does not go to sleep by them ...
    for (int i = 0; i < 2; ++i) {
      CHECK(reading(18.5f) == POWER_STATE_NORMAL);
      CHECK(reading(18.6f) == POWER_STATE_NORMAL);
      CHECK(gPowerStateDebounce == 2);
      CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
    }
    // ... three do, until a configuration changes what the battery is read with (the charger's
    // address was wrong, say, and another device answered) or the battery's voltage: the battery
    // is looked at anew then, and the client is awake after three readings. A configuration that
    // changes neither leaves the battery what it was taken for.
    CHECK(reading(25.0f) == POWER_STATE_NORMAL);
    CHECK(reading(25.1f) == POWER_STATE_NORMAL);
    CHECK(reading(25.2f) == POWER_STATE_NORMAL);
    CHECK(stateAt(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives();
    CHECK(stateAt(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.solarCharger.modbusSlaveId = 2; });
    CHECK(reading(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.6f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(12.6f) == POWER_STATE_NORMAL);
    CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
    CHECK(statesSent() == States({"ECO", "CRITICAL_HIBERNATE", "LOW_POWER", "ECO", "NORMAL", "CRITICAL_HIBERNATE",
                                  "NORMAL"}));

    // The divider was described wrong, say, and the configuration puts that right: the client is
    // awake after three readings, though 24.1 V is less than a 24 V battery needs to leave
    // CRITICAL_HIBERNATE (24.4 V).
    startClient(24, source);
    CHECK(stateAt(25.2f) == POWER_STATE_NORMAL);
    CHECK(stateAt(12.05f) == POWER_STATE_CRITICAL_HIBERNATE);
    aConfigurationArrives([] { gConfig.vinMonitor.r1Kohm = 100.0f; });
    CHECK(reading(24.1f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(24.1f) == POWER_STATE_CRITICAL_HIBERNATE);
    CHECK(reading(24.1f) == POWER_STATE_NORMAL);
    CHECK(statesSent() == States({"CRITICAL_HIBERNATE", "NORMAL"}));
  }

  // Another voltage chosen: its limits count at once.
  startClient(24, "mppt");
  CHECK(reading(25.0f) == POWER_STATE_NORMAL);
  CHECK(reading(25.1f) == POWER_STATE_NORMAL);
  CHECK(reading(25.2f) == POWER_STATE_NORMAL);
  gConfig.batteryMonitor.nominalVoltage = 12;
  CHECK(stateAt(12.6f) == POWER_STATE_NORMAL);
  CHECK(stateAt(11.9f) == POWER_STATE_ECO);

  // A client that starts on a 24 V battery at 16 V cannot tell either: it is awake until the
  // battery is charged a little.
  startClient(24, "mppt");
  CHECK(stateAt(16.0f) == POWER_STATE_NORMAL);
  CHECK(stateAt(17.1f) == POWER_STATE_CRITICAL_HIBERNATE);
}

int main() {
  aLevelThatStandsStillIsStuck();
  aSwitchThatStandsStillIsNotStuck();
  aCountFarAboveTheHighLimitIsAReading();
  aLearnedLinePastTheRangeIsAReading();
  aFaultHasItsOwnReason();
  aRefusedReadingHasAReason();
  theBusIsRecoveredForItsOwnFaults();
  aRecoveryTakesGoodReadingsInARow();
  aVoltageAtAnInputIsReadRight();
  aBatteryBehindADividerIsReadRight();
  anUnloadToTheSensorReportsTheEmptyHeight();
  anUnloadUnderAnUltrasonicSensorReportsTheLevel();
  theLargerDropCounts();
  aCriticalBatteryAlarmsAtOnceAndThenOnceAnHour();
  theBatterysStateInAWord();
  theClientSavesPowerOn12And24Volts();
  aReadingLookedAtOftenIsOneReading();
  aReadingThatTheClientComesBackToIsNoNewOne();
  aWrongReadingOrTwoChangeNothing();
  aChangeGoesNoFurtherThanEveryReadingAsks();
  aRowOfReadingsAsksOneWay();
  theServerIsToldOfAChange();
  aClientWithoutAVoltageIsInNormalAndSaysSo();
  aChargerStartedAnewIsGivenItsPolls();
  aConfigurationLeavesTheStateToTheReadings();
  aChangedPowerSettingHasTheReadingsJudgedAfresh();
  theSettingsThatThePowerStatesGoBy();
  aRelayThatAnAlarmHoldsComesBackAfterTheSleep();
  theSensorsAreSetUpAfterTheSleep();
  a24VoltBatteryIsOneHoweverFarItSinks();
  a12VoltBatteryIsNotTakenForA24VoltOne();

  if (failures != 0) {
    printf("client_readings: %d of %d checks FAILED\n", failures, checks);
    return 1;
  }
  printf("client_readings: all %d checks passed\n", checks);
  return 0;
}
