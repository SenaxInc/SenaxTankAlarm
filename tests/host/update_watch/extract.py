#!/usr/bin/env python3
"""Lifts what update_watch_test.cpp needs of the client sketch that ../tools/lift_from_sketch.py
cannot lift by name.

    extract.py <sketch .ino> <enum out file> <loop out file>

The enum out file gets the sketch's PowerState enum as it stands. The loop out file gets the part
of loop() that runs the firmware update checks, as the function dfuPass(now): from the line that
calls runUpdateWatch() to the line before the call of persistConfigIfDirty() that follows it (the
watch, then the hourly and the daily check). The script also checks what the test goes by: loop()
reads the USER button (checkUserButton()) before that part, nothing else calls
startUpdateWatch() or runUpdateWatch(), and enableDfuMode() hands the staging the hub mode that
dfuRestoreHubMode() gives, to put back when it fails. Every marker is looked for in the code alone (not in a
comment or a literal) and must be found exactly once, so a change to the sketch that moves one
stops the build instead of testing something else.

Each file is written under another name first and then put in place, so a run that stops part
way leaves no file behind.
"""
import os
import re
import sys

# The reading of what is code (../tools/lift_from_sketch.py).
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, 'tools'))
from lift_from_sketch import code_in_place  # noqa: E402


def fail(message):
    sys.stderr.write('extract.py: ' + message + '\n')
    sys.exit(1)


if len(sys.argv) != 4:
    fail('usage: extract.py <sketch .ino> <enum out file> <loop out file>')
sketch_path, enum_path, loop_path = sys.argv[1:4]
with open(sketch_path, encoding='utf-8') as f:
    s = f.read()
# The sketch as GCC reads it, the same length: comments, literals and dead #if branches blanked.
code = code_in_place(s)


def once(text, piece, where, offset=0):
    """Where `piece` stands in `text` (plus `offset`), when it stands there exactly once."""
    n = text.count(piece)
    if n != 1:
        fail('%s: %r found %d times, expected once' % (where, piece, n))
    return offset + text.index(piece)


def block_end(start):
    """The index just after the brace that closes the block whose opening brace is the first one
    at or after `start` (braces in comments and literals count for nothing)."""
    depth = 0
    k = code.index('{', start)
    while k < len(code):
        if code[k] == '{':
            depth += 1
        elif code[k] == '}':
            depth -= 1
            if depth == 0:
                return k + 1
        k += 1
    fail('no closing brace after index %d' % start)


# The PowerState enum, as it stands.
enum_at = once(code, '\nenum PowerState : uint8_t {\n', 'the sketch') + 1
enum_end = code.index('\n};\n', enum_at) + 4
enum_text = s[enum_at:enum_end]

# loop(), and its firmware update checks.
loop_at = once(code, '\nvoid loop() {\n', 'the sketch') + 1
loop_end = block_end(loop_at)
loop_code = code[loop_at:loop_end]
first = '\n  runUpdateWatch(now);\n'
last = '\n  persistConfigIfDirty();\n'
start = once(loop_code, first, 'loop()', loop_at) + 1
end = once(loop_code, last, 'loop()', loop_at) + 1
if end < start:
    fail('loop() calls persistConfigIfDirty() before runUpdateWatch()')
part_code = code[start:end]
if part_code.count('{') != part_code.count('}'):
    fail('the part of loop() from runUpdateWatch() to persistConfigIfDirty() is not whole')
for word in ['return', 'continue', 'break', 'goto']:
    if re.search(r'\b' + word + r'\b', part_code):
        fail('the part of loop() from runUpdateWatch() to persistConfigIfDirty() has a ' + word)
# The test reads the button and then runs this part, in each pass.
button_at = once(loop_code, '\n  checkUserButton(now);\n', 'loop()', loop_at)
if button_at > start:
    fail('loop() reads the USER button after its firmware update checks')
# Only a press starts the watch, and only loop() runs it.
if len(re.findall(r'\bstartUpdateWatch\s*\(\s*now\s*\)\s*;', code)) != 1:
    fail('startUpdateWatch(now) is not called in exactly one place')
press_fn = re.search(r'\nstatic void checkUserButton\(unsigned long now\) \{', code)
if not press_fn:
    fail('checkUserButton() not found')
press_code = code[press_fn.start():block_end(press_fn.start())]
once(press_code, 'startUpdateWatch(now);', 'checkUserButton()')
# enableDfuMode() takes the hub mode that it puts back after a staging that fails from
# dfuRestoreHubMode(), which the test lifts and checks, and hands that to the staging.
stage_fn = re.search(r'\nstatic void enableDfuMode\(\) \{', code)
if not stage_fn:
    fail('enableDfuMode() not found')
stage_code = code[stage_fn.start():block_end(stage_fn.start())]
once(stage_code, 'const char *restoreMode = dfuRestoreHubMode();', 'enableDfuMode()')
once(stage_code, 'notecard, gDfuStatus, restoreMode, DEVICE_ROLE, dfuKickWatchdog);', 'enableDfuMode()')
calls = [m.start() for m in re.finditer(r'\brunUpdateWatch\s*\(', code)]
defs = [m.start() for m in re.finditer(r'\bstatic void runUpdateWatch\s*\(', code)]
if len(defs) != 2 or len(calls) != 3:  # its declaration, its definition and loop()'s call
    fail('runUpdateWatch(): %d declarations and definitions, %d places in all' % (len(defs), len(calls)))


def write(path, text):
    with open(path + '.part', 'w', encoding='utf-8') as f:
        f.write(text)
    os.replace(path + '.part', path)


header = '// Lifted from the client sketch by extract.py when the suite is built. Do not edit.\n'
write(enum_path, header + enum_text)
write(loop_path, header
      + '// loop()\'s firmware update checks: the USER button\'s update watch, then the hourly and the\n'
      + '// daily check, as loop() has them.\n'
      + 'static void dfuPass(unsigned long now) {\n' + s[start:end] + '}\n')
