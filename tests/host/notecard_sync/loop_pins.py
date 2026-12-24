#!/usr/bin/env python3
"""Checks that the client's loop() makes the step that the suite tests, where the suite's test
cannot see it: the test calls followPowerStateWithNotecard() itself.

    loop_pins.py <client sketch .ino> <stamp file>

loop() calls followPowerStateWithNotecard(now) once, right after updatePowerState(), its only call
of that: the step goes by the power state that the pass has just worked out. The sketch is read as
GCC reads it (code_in_place() of ../tools/lift_from_sketch.py), so a call left in a comment, a
literal or an #if 0 branch does not count. Writes the stamp file when every check holds; stops the
build otherwise, and says which check failed.
"""
import os
import re
import sys

# The reading of what is code (../tools/lift_from_sketch.py).
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, "tools"))
from lift_from_sketch import closing_brace, code_in_place  # noqa: E402


def fail(message):
    sys.stderr.write("loop_pins.py: %s\n" % message)
    sys.exit(1)


def main():
    if len(sys.argv) != 3:
        fail("usage: loop_pins.py <client sketch .ino> <stamp file>")
    sketch, stamp = sys.argv[1], sys.argv[2]
    with open(sketch, encoding="utf-8") as f:
        src = f.read()
    code = code_in_place(src)

    starts = list(re.finditer(r"^void loop\(\) \{", code, re.M))
    if len(starts) != 1:
        fail("loop(): found %d definitions, expected one" % len(starts))
    opening = starts[0].end() - 1
    end = closing_brace(code, opening)
    if end < 0:
        fail("loop(): no closing brace found")
    loop = code[opening:end + 1]

    if loop.count("updatePowerState();") != 1:
        fail("loop() calls updatePowerState() %d times, expected once" % loop.count("updatePowerState();"))
    calls = len(re.findall(r"\bfollowPowerStateWithNotecard\s*\(", loop))
    if calls != 1:
        fail("loop() calls followPowerStateWithNotecard() %d times, expected once" % calls)
    if not re.search(r"\bupdatePowerState\(\);\s*followPowerStateWithNotecard\(now\);", loop):
        fail("loop() does not call followPowerStateWithNotecard(now) right after updatePowerState()")

    with open(stamp, "w", encoding="utf-8") as f:
        f.write("loop() calls followPowerStateWithNotecard(now) right after updatePowerState()\n")


if __name__ == "__main__":
    main()
