#!/usr/bin/env python3
"""Lifts the client's config code out of its sketch, for client_config_test.cpp.

    lift_config_code.py <client sketch .ino> <out file>

The config's types, its constants and the functions that make, save and load it are copied
as they stand, each found by its name, so the test runs the lines the firmware compiles.
Every piece must be found exactly once: a change to the sketch that renames or splits one
stops the build here, instead of testing something else. A piece the lifted code newly needs
(a constant, a type, a function) shows as a compile error in the test: add its name below.
"""
import re
import sys

# Constants the config code uses that the sketch defines itself (the others come from the
# Common library's headers, which the test includes).
DEFINES = [
    'MAX_MONITORS',
    'DEFAULT_SAMPLE_SECONDS',
    'CURRENT_LOOP_I2C_ADDRESS',
    'LOOP_POWER_MODE_DAC',
    'LOOP_POWER_MODE_PWM',
    'CONFIG_SCHEMA_VERSION',
    'UNLOAD_DEFAULT_DROP_PERCENT',
    'UNLOAD_DEFAULT_EMPTY_HEIGHT',
    'RPM_SAMPLE_DURATION_MS',
]
# Constants the test sets as it runs, to put a text exactly at a limit and one byte over it.
# The sketch's own figure is copied under the name SKETCH_<name>; the test defines <name>
# itself before it includes the lifted code.
ADJUSTABLE = [
    'CLIENT_CONFIG_MAX_BYTES',
]
ENUMS = [
    'ObjectType',
    'FluidType',
    'SensorInterface',
    'CurrentLoopSensorType',
    'HallEffectSensorType',
    'HallEffectDetectionMethod',
    'RelayTrigger',
    'RelayMode',
]
STRUCTS = ['MonitorConfig', 'ClientConfig']
FUNCTIONS = [
    'parseFluidTypeName',
    'fluidTypeName',
    'createDefaultConfig',
    'initMonitorDefaults',
    'resetMonitorForUpdate',
    'parseMonitorFromJson',
    'sanitizeSolarConfig',
    'loadConfigFromFlash',
    'saveConfigToFlash',
]


def fail(message):
    sys.exit('lift_config_code.py: ' + message)


def block_end(text, start):
    """The index just past the '}' that closes the first '{' at or after start.

    Braces in comments, strings and character literals do not count.
    """
    depth = 0
    try:
        i = text.index('{', start)
        n = len(text)
        while i < n:
            c = text[i]
            if c == '/' and text.startswith('//', i):
                i = text.index('\n', i)
                continue
            if c == '/' and text.startswith('/*', i):
                i = text.index('*/', i) + 2
                continue
            if c == '"' or c == "'":
                i += 1
                while text[i] != c:
                    i += 2 if text[i] == '\\' else 1
                i += 1
                continue
            if c == '{':
                depth += 1
            elif c == '}':
                depth -= 1
                if depth == 0:
                    return i + 1
            i += 1
    except (ValueError, IndexError):
        pass  # a comment or a text that runs to the end of the sketch
    fail('the block that starts at line %d does not end' % (text.count('\n', 0, start) + 1))


def one(pattern, text, what):
    found = list(re.finditer(pattern, text, re.M))
    if len(found) != 1:
        fail('%s: found %d times, expected once' % (what, len(found)))
    return found[0]


def define_line(sketch, name):
    line = one(r'^#define ' + name + r'\b[^\n]*$', sketch, '#define ' + name).group(0)
    if line.rstrip().endswith('\\'):
        fail('#define %s goes on to a second line' % name)
    return line


def lift(sketch):
    parts = []
    for name in DEFINES:
        parts.append(define_line(sketch, name) + '\n')
    for name in ADJUSTABLE:
        value = define_line(sketch, name)[len('#define ' + name):].split('//')[0].strip()
        if not value:
            fail('#define %s has no value' % name)
        parts.append('#define SKETCH_%s %s\n' % (name, value))
    for name in ENUMS:
        start = one(r'^enum ' + name + r'\b[^\n;{]*\{', sketch, 'enum ' + name).start()
        end = block_end(sketch, start)
        if sketch[end] != ';':
            fail('enum %s does not end with "};"' % name)
        parts.append(sketch[start:end + 1] + '\n')
    for name in STRUCTS:
        start = one(r'^struct ' + name + r'\s*\{', sketch, 'struct ' + name).start()
        end = block_end(sketch, start)
        if sketch[end] != ';':
            fail('struct %s does not end with "};"' % name)
        parts.append(sketch[start:end + 1] + '\n')
    for name in FUNCTIONS:
        start = one(r'^static [^\n;{}()]*\b' + name + r'\s*\([^;{}]*\)\s*\{', sketch,
                    'the definition of %s()' % name).start()
        parts.append(sketch[start:block_end(sketch, start)] + '\n')
    return '\n'.join(parts)


def main():
    if len(sys.argv) != 3:
        fail('usage: lift_config_code.py <client sketch .ino> <out file>')
    with open(sys.argv[1], encoding='utf-8') as source:
        sketch = source.read()
    lifted = lift(sketch)
    with open(sys.argv[2], 'w', encoding='utf-8') as out:
        out.write('// Lifted from the client sketch by lift_config_code.py. Do not edit.\n')
        out.write(lifted)


if __name__ == '__main__':
    main()
