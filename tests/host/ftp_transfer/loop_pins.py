#!/usr/bin/env python3
"""Checks that the server's loop() runs the automatic backups and that its setup() takes up the
marks of the files that were started anew, where the suite's test cannot see it: the test calls
serviceDailyFtpBackup(), runFtpAutoBackupIfDue() and takeUpStoresStartedAnew() itself.

    loop_pins.py <server sketch .ino> <stamp file>

loop() calls serviceDailyFtpBackup() once and, after it, runFtpAutoBackupIfDue() once, each as a
statement of its own block and in no branch of an #if, and returns nowhere before them: the daily
backup is made whatever else the pass found to do, also on a server that is paused.

setup() calls takeUpStoresStartedAnew() once, the same way, and before the restore that a start
can make (performFtpRestore()): a restore ends the marks of the files that it took, so the marks
are up by then.

The sketch is read as GCC reads it (code_in_place() of ../tools/lift_from_sketch.py), so a call
left in a comment, a literal or an #if 0 branch does not count. Writes the stamp file when every
check holds; stops the build otherwise, and says which check failed.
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


def own_statement(loop, name, of="loop"):
    """Where loop() (or the function `of`) calls name() as a statement of its own block, which it
    does once."""
    calls = [m.start() for m in re.finditer(r"\b%s\s*\(" % name, loop)]
    if len(calls) != 1:
        fail("%s() calls %s() %d times, expected once" % (of, name, len(calls)))
    before = loop[:calls[0]]
    # Not in a branch of the build's either: every #if before it has its #endif.
    lines = re.findall(r"^[ \t]*#[ \t]*(if|ifdef|ifndef|endif)\b", before, re.M)
    if len(lines) != 2 * lines.count("endif"):
        fail("%s() calls %s() in a branch of an #if" % (of, name))
    before = re.sub(r"^[ \t]*#.*$", "", before, flags=re.M)
    if before.count("{") - before.count("}") != 1 or not re.search(r"[;{}]\s*$", before):
        fail("%s() calls %s() under a condition" % (of, name))
    if not re.match(r"%s\(\);" % name, loop[calls[0]:]):
        fail("%s() does not call %s() as a statement of its own" % (of, name))
    return calls[0]


def body_of(code, name):
    """The body of the sketch's void name(), braces included."""
    starts = list(re.finditer(r"^void %s\(\) \{" % name, code, re.M))
    if len(starts) != 1:
        fail("%s(): found %d definitions, expected one" % (name, len(starts)))
    opening = starts[0].end() - 1
    end = closing_brace(code, opening)
    if end < 0:
        fail("%s(): no closing brace found" % name)
    return code[opening:end + 1]


def main():
    if len(sys.argv) != 3:
        fail("usage: loop_pins.py <server sketch .ino> <stamp file>")
    sketch, stamp = sys.argv[1], sys.argv[2]
    with open(sketch, encoding="utf-8") as f:
        src = f.read()
    code = code_in_place(src)

    loop = body_of(code, "loop")

    daily = own_statement(loop, "serviceDailyFtpBackup")
    backup = own_statement(loop, "runFtpAutoBackupIfDue")
    if daily > backup:
        fail("loop() calls serviceDailyFtpBackup() after runFtpAutoBackupIfDue()")
    if re.search(r"\breturn\b", loop[:backup]):
        fail("loop() returns before it has called runFtpAutoBackupIfDue()")

    setup = body_of(code, "setup")
    taken_up = own_statement(setup, "takeUpStoresStartedAnew", "setup")
    if re.search(r"\breturn\b", setup[:taken_up]):
        fail("setup() returns before it has called takeUpStoresStartedAnew()")
    restores = [m.start() for m in re.finditer(r"\bperformFtpRestore\w*\s*\(", setup)]
    if not restores:
        fail("setup() makes no restore any more: the pin on its order is to be looked at")
    if taken_up > restores[0]:
        fail("setup() calls takeUpStoresStartedAnew() after a restore")

    with open(stamp, "w", encoding="utf-8") as f:
        f.write("loop() calls serviceDailyFtpBackup() and then runFtpAutoBackupIfDue(), once each, "
                "under no condition and behind no return\n"
                "setup() calls takeUpStoresStartedAnew() once, under no condition, behind no return "
                "and before a restore\n")


if __name__ == "__main__":
    main()
