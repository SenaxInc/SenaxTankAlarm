#!/usr/bin/env python3
"""Lifts what the client makes of a sensor's reading out of its sketch, for
client_readings_test.cpp.

    lift_readings_code.py <client sketch .ino> <out file>

The client_config suite's lifter copies the pieces; the lists below say which. See
../client_config/lift_config_code.py for how a piece is found and what a build error means.
"""
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, 'client_config'))
import lift_config_code as lifter  # noqa: E402  (found through the line above)

lifter.DEFINES = [
    'MAX_MONITORS',
    'MAX_ALARMS_PER_HOUR',
    'SENSOR_STUCK_THRESHOLD',
    'SENSOR_FAILURE_THRESHOLD',
    'UNLOAD_DEFAULT_DROP_PERCENT',
    'UNLOAD_DEFAULT_EMPTY_HEIGHT',
    'UNLOAD_MIN_PEAK_HEIGHT',
    'UNLOAD_DEBOUNCE_COUNT',
    'DIGITAL_SWITCH_THRESHOLD',
    'DIGITAL_SENSOR_ACTIVATED_VALUE',
    'DIGITAL_SENSOR_NOT_ACTIVATED_VALUE',
    'ALARM_PENDING_NONE',
    'ALARM_PENDING_HIGH',
    'ALARM_PENDING_LOW',
    'ALARM_PENDING_TRIGGERED',
    'ALARM_PENDING_NOT_TRIGGERED',
    'POWER_ECO_ENTER_VOLTAGE',
    'POWER_LOW_ENTER_VOLTAGE',
    'POWER_CRITICAL_ENTER_VOLTAGE',
    'POWER_CRITICAL_EXIT_VOLTAGE',
    'POWER_LOW_EXIT_VOLTAGE',
    'POWER_ECO_EXIT_VOLTAGE',
    'POWER_STATE_DEBOUNCE_COUNT',
    'POWER_STATE_AFRESH_READINGS',
    'POWER_STATE_PERIODIC_LOG_MS',
    'POWER_STATE_TRANSITION_LOG_MIN_MS',
    'SOLAR_BAT_FAIL_DECAY_MS',
    'CURRENT_LOOP_I2C_ADDRESS',
    'LOOP_POWER_MODE_PWM',
]
lifter.ADJUSTABLE = []
lifter.ENUMS = [
    'ObjectType',
    'FluidType',
    'SensorInterface',
    'CurrentLoopSensorType',
    'HallEffectSensorType',
    'HallEffectDetectionMethod',
    'RelayTrigger',
    'RelayMode',
    'PowerState',
    'ClFaultReason',
]
lifter.STRUCTS = ['MonitorConfig', 'ClientConfig', 'MonitorRuntime', 'PowerSettings']
lifter.FUNCTIONS = []

# The functions use the config and the monitors' states, which the test defines between the two.
READING_FUNCTIONS = [
    'getPresetSpecificGravity',
    'getEffectiveSpecificGravity',
    'digitalAlarmCondition',
    'linearMap',
    'loopCurrentToReading',
    'validateSensorReading',
    'readAnalogSensor',
    'measureVinDividerVoltage',
    'evaluateUnload',
    'roundTo',
    'checkBatteryAlerts',
    'getPowerStateDescription',
    'sendPowerStateChange',
    'inThousandths',
    'powerSettingsNow',
    'startBatteryWatchOver',
    'batteryReadAnew',
    'batteryIs24V',
    'powerStateLimit',
    'changePowerState',
    'updatePowerState',
    'clFaultReasonString',
    'assessLoopClipping',
    'readCurrentLoopSensor',
    'readMonitorSensor',
    'allCurrentLoopsFailOnBus',
    'buildSensorObject',
]


def check_a_configuration_starts_over(sketch):
    """The test does not run applyConfigUpdate(), which sets up the hardware. It runs the two
    functions that applyConfigUpdate() has for the watch on the battery, around its own change of
    the settings: here is looked up that every configuration calls them, the first before it takes
    any setting and the second after it has taken the last, and that none changes the power state
    itself, which only changePowerState() does. And it does itself what applyConfigUpdate() does
    for a configuration that names the sensors (aConfigurationNamesTheSensors()): they are set up
    anew at once, or that is left owed where the client is in CRITICAL_HIBERNATE. Here is looked up
    that applyConfigUpdate() has these lines."""
    start = lifter.one(r'^static void applyConfigUpdate\(const JsonDocument &doc\) \{', sketch,
                       'applyConfigUpdate()').start()
    # (comments are not code, here and below)
    body = re.sub(r'//[^\n]*', '', sketch[start:lifter.block_end(sketch, start)])
    mark = lifter.one(r'^  const PowerSettings powerSettingsBefore = powerSettingsNow\(\);$', body,
                      'applyConfigUpdate(): "const PowerSettings powerSettingsBefore = powerSettingsNow();", '
                      'under no condition')
    over = lifter.one(r'^  startBatteryWatchOver\(powerSettingsBefore\);$', body,
                      'applyConfigUpdate(): "startBatteryWatchOver(powerSettingsBefore);", under no condition')
    if re.search(r'\bgConfig\b', body[:mark.start()]):
        lifter.fail('applyConfigUpdate() names gConfig before it takes the power settings as they were')
    late = re.findall(r'^.*\bgConfig\b[^\n;=]*(?:(?<![<>!])=(?!=)|\+\+|--).*$', body[over.end():], re.MULTILINE)
    if late:
        lifter.fail('applyConfigUpdate() changes a setting after startBatteryWatchOver(): %r' % late)
    code = re.sub(r'//[^\n]*', '', sketch)
    # The two functions are named where the test expects them: declared, defined, and called by
    # applyConfigUpdate(), and the settings are taken once more by startBatteryWatchOver().
    for name, times in (('powerSettingsNow', 4), ('startBatteryWatchOver', 3)):
        if len(re.findall(r'\b%s\(' % name, code)) != times:
            lifter.fail('%s() is named %d times, expected %d'
                        % (name, len(re.findall(r'\b%s\(' % name, code)), times))
    # A line that sets the state, in applyConfigUpdate() or anywhere else in the sketch but in
    # changePowerState() and where the variable is defined.
    setters = re.findall(r'^.*\bgPowerState\s*=(?!=).*$', code, re.MULTILINE)
    expected = ['static PowerState gPowerState = POWER_STATE_NORMAL;', '  gPowerState = newState;']
    if [line.rstrip() for line in setters] != expected:
        lifter.fail('gPowerState is set where the test does not expect it: %r' % setters)
    # ... and changePowerState() is called by updatePowerState() alone, which the test runs: once
    # for a client without a voltage, once for the readings.
    start = lifter.one(r'^static void updatePowerState\(\) \{', sketch, 'updatePowerState()').start()
    update = re.sub(r'//[^\n]*', '', sketch[start:lifter.block_end(sketch, start)])
    if update.count('changePowerState(') != 2 or code.count('changePowerState(') != 4:
        lifter.fail('changePowerState() is called %d times in updatePowerState() and named %d times in all: '
                    'expected 2, and 4 with its declaration and its definition'
                    % (update.count('changePowerState('), code.count('changePowerState(')))
    # What a configuration that names the sensors does: the test's aConfigurationNamesTheSensors()
    # says the same. (Lines that held a comment alone are left out.)
    lines = '\n'.join(line.rstrip() for line in body.split('\n') if line.strip())
    branch = ('  if (hardwareChanged && gPowerState == POWER_STATE_CRITICAL_HIBERNATE) {\n'
              '    gSensorSetupOwed = true;\n'
              '    configureNotecardHubMode(true);\n'
              '  } else if (hardwareChanged) {\n'
              '    reinitializeHardware();\n'
              '    resetTelemetryBaselines();\n'
              '  } else if (awaitingConfiguration() != wasAwaiting) {\n')
    if lines.count(branch) != 1 or lines.index(branch) < lines.index('  startBatteryWatchOver(powerSettingsBefore);'):
        lifter.fail('applyConfigUpdate() does not set the sensors up as the test expects: at once, or '
                    'after CRITICAL_HIBERNATE where the client is in that state (%d times)' % lines.count(branch))
    # ... and nothing else sets them up but changePowerState(), which the test runs, for what a
    # configuration left owed: each of the two functions is defined, and called twice.
    for name in ('reinitializeHardware', 'resetTelemetryBaselines'):
        if len(re.findall(r'\b%s\(' % name, code)) != 3:
            lifter.fail('%s() is named %d times, expected 3' % (name, len(re.findall(r'\b%s\(' % name, code))))
    # The count of the readings that are judged afresh, and whether the sensors' set-up is owed:
    # the test has its own copies of the two variables, so nothing but the functions that it runs
    # may use them, and the line of applyConfigUpdate() above.
    start = lifter.one(r'^static void changePowerState\(PowerState newState, float voltage\) \{', sketch,
                       'changePowerState()').start()
    change = re.sub(r'//[^\n]*', '', sketch[start:lifter.block_end(sketch, start)])
    start = lifter.one(r'^static void startBatteryWatchOver\(const PowerSettings &before\) \{', sketch,
                       'startBatteryWatchOver()').start()
    watch = re.sub(r'//[^\n]*', '', sketch[start:lifter.block_end(sketch, start)])
    for name, users in (('gPowerStateAfresh', update + watch + change), ('gSensorSetupOwed', change + branch)):
        named = len(re.findall(r'\b%s\b' % name, code))
        if named != len(re.findall(r'\b%s\b' % name, users)) + 1:
            lifter.fail('%s is named %d times in the sketch: expected only where it is defined and in the '
                        'functions that the test runs' % (name, named))


def main():
    if len(sys.argv) != 3:
        lifter.fail('usage: lift_readings_code.py <client sketch .ino> <out file>')
    with open(sys.argv[1], encoding='utf-8') as source:
        sketch = source.read()
    check_a_configuration_starts_over(sketch)
    types = lifter.lift(sketch)
    lifter.DEFINES = lifter.ENUMS = lifter.STRUCTS = []
    lifter.FUNCTIONS = READING_FUNCTIONS
    functions = lifter.lift(sketch)
    with open(sys.argv[2], 'w', encoding='utf-8') as out:
        out.write('// Lifted from the client sketch by lift_readings_code.py. Do not edit.\n')
        out.write('#ifdef LIFTED_TYPES\n' + types + '#endif\n')
        out.write('#ifdef LIFTED_FUNCTIONS\n' + functions + '#endif\n')


if __name__ == '__main__':
    main()
