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
lifter.STRUCTS = ['MonitorConfig', 'ClientConfig', 'MonitorRuntime']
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
    'batteryIs24V',
    'powerStateLimit',
    'updatePowerState',
    'clFaultReasonString',
    'assessLoopClipping',
    'readCurrentLoopSensor',
    'readMonitorSensor',
    'allCurrentLoopsFailOnBus',
    'buildSensorObject',
]


def check_a_configuration_starts_over(sketch):
    """The test does not run applyConfigUpdate(), which sets up the hardware, and starts the count of
    a 24 V battery's readings over in its place: here is looked up that every configuration does."""
    start = lifter.one(r'^static void applyConfigUpdate\(const JsonDocument &doc\) \{', sketch,
                       'applyConfigUpdate()').start()
    body = sketch[start:lifter.block_end(sketch, start)]
    lifter.one(r'^  gBattery24VReads = 0;$', body, 'applyConfigUpdate(): "gBattery24VReads = 0;", under no condition')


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
