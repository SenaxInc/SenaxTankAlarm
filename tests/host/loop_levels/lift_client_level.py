#!/usr/bin/env python3
"""Lifts the client's way from a configuration and a loop current to a reading out of its sketch,
for loop_levels_test.cpp.

    lift_client_level.py <client sketch .ino> <out file>

The client_config suite's lifter copies the pieces; the lists below say which. See
../client_config/lift_config_code.py for how a piece is found and what a build error means.
"""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, 'client_config'))
import lift_config_code as lifter  # noqa: E402  (found through the line above)

lifter.DEFINES = [
    'MAX_MONITORS',
    'LOOP_POWER_MODE_DAC',
    'LOOP_POWER_MODE_PWM',
    'UNLOAD_DEFAULT_DROP_PERCENT',
    'UNLOAD_DEFAULT_EMPTY_HEIGHT',
    'RPM_SAMPLE_DURATION_MS',
]
lifter.ADJUSTABLE = []
lifter.STRUCTS = ['MonitorConfig']
lifter.FUNCTIONS = [
    'getPresetSpecificGravity',
    'parseFluidTypeName',
    'initMonitorDefaults',
    'parseMonitorFromJson',
    'getEffectiveSpecificGravity',
    'linearMap',
    'loopCurrentToReading',
]

if __name__ == '__main__':
    lifter.main()
