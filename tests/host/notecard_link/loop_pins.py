#!/usr/bin/env python3
"""Checks that the client's loop() looks at whether the Notecard gets through to Notehub, where the
suite's test cannot see it: the test calls checkNotecardLink() itself.

    loop_pins.py <client sketch .ino> <stamp file>

loop() calls checkNotecardLink(now) once, after the health check, so that a look comes in the pass
in which a Notecard that did not answer is found to answer again. The sketch is read as GCC reads it
(code_in_place() of ../tools/lift_from_sketch.py), so a call left in a comment, a literal or an
#if 0 branch does not count. Writes the stamp file when every check holds; stops the build
otherwise, and says which check failed.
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

    calls = [m.start() for m in re.finditer(r"\bcheckNotecardLink\s*\(", loop)]
    if len(calls) != 1:
        fail("loop() calls checkNotecardLink() %d times, expected once" % len(calls))
    # A statement of loop()'s own block: one level of braces deep, not under a condition of another.
    before = loop[:calls[0]]
    if before.count("{") - before.count("}") != 1 or not re.search(r"[;{}]\s*$", before):
        fail("loop() calls checkNotecardLink() under a condition")
    if not re.match(r"checkNotecardLink\(now\);", loop[calls[0]:]):
        fail("loop() does not call checkNotecardLink(now)")
    health = [m.start() for m in re.finditer(r"\bcheckNotecardHealth\s*\(", loop)]
    if not health or max(health) > calls[0]:
        fail("loop() does not call checkNotecardLink() after checkNotecardHealth()")

    with open(stamp, "w", encoding="utf-8") as f:
        f.write("loop() calls checkNotecardLink(now) once, after checkNotecardHealth()\n")


if __name__ == "__main__":
    main()
