#!/usr/bin/env python3
"""Copies out of the server sketch what the day_change suite needs and ../tools/lift_from_sketch.py
does not lift: two structs, and the few lines of each of four functions that put a sensor's 24 hour
change into the JSON they send.

    lift_parts.py <sketch .ino> --structs <output file>
    lift_parts.py <sketch .ino> --writers <output file>

--structs writes `struct SensorRecord` and `struct SensorHourlyHistory` as they stand in the
sketch, so that the lifted functions run on the sketch's own types.

--writers writes, for each of the four functions that send a 24 hour change, the block that does
it, as a function of its own that the test calls:

  function               sends                          the block's function in the test
  sendSensorJson         "d" (the sensors list)         sensorJsonChange(obj, i)
  sendClientDataJson     "d" (dashboard, site page)     clientDataChange(sensorObj, rec)
  publishViewerSummary   "d" (the Viewer's summary)     viewerSummaryChange(obj, i)
  sendHistoryJson        "change24h" (History page)     historyChange(sensorObj, hist)

In each function the block is the innermost { } around its one call of the function that works the
figure out (sensorChange24h(), or warmRingChangeOverDay() in sendHistoryJson()), and the test runs
it: the sketch's own lines decide what is sent. The function's other lines are not lifted (other
pull requests change them). For sendHistoryJson() the statement that says which snapshot is the
latest is lifted too, since the block reads it.

The script stops, and with it the build, when
- a struct or a function is not found exactly once, or the call is not there exactly once;
- the block is the body of an if, an else or a loop: it must be a statement of its own, so that
  no condition right before it decides whether the figure is looked for at all (the form that the
  lines had before: `if (rec.previousLevelEpoch > 0.0) { sensorObj["d"] = ...; }`);
- the function writes the key anywhere but once, inside the block: `["d"]` or `["change24h"]`,
  spelled so.
A condition further out, around the lines that the block stands among, is not looked at.

It reads the sketch as lift_from_sketch.py does (code_in_place()): a brace, a name or a key in a
comment, in another literal or in a branch of an #if that is never built counts for nothing.
"""
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, "tools"))
import lift_from_sketch as lift  # noqa: E402

TOOL = "lift_parts.py"

STRUCTS = ["SensorRecord", "SensorHourlyHistory"]

# function, the call its block is built around, the key it writes, the test's function for the
# block, and statements of the function that the block reads (each found by how it begins)
WRITERS = [
    ("sendSensorJson", "sensorChange24h", "d",
     "static void sensorJsonChange(JsonObject obj, uint8_t i)", []),
    ("sendClientDataJson", "sensorChange24h", "d",
     "static void clientDataChange(JsonObject sensorObj, const SensorRecord &rec)", []),
    ("publishViewerSummary", "sensorChange24h", "d",
     "static void viewerSummaryChange(JsonObject obj, uint8_t i)", []),
    ("sendHistoryJson", "warmRingChangeOverDay", "change24h",
     "static void historyChange(JsonObject sensorObj, SensorHourlyHistory &hist)",
     ["uint16_t latestIdx ="]),
]


def fail(message):
    sys.stderr.write(TOOL + ": " + message + "\n")
    sys.exit(1)


def lift_struct(src, code, name):
    found = list(re.finditer(r"^struct[ \t]+" + name + r"[ \t]*\{", code, re.M))
    if len(found) != 1:
        fail("struct %s: found %d definitions, expected one" % (name, len(found)))
    end = lift.closing_brace(code, found[0].end() - 1)
    if end < 0 or code[end + 1:end + 2] != ";":
        fail("struct %s: its closing brace and semicolon were not found" % name)
    return src[found[0].start():end + 2] + "\n"


def function_body(code, name):
    """Where the function's body opens and closes."""
    found = list(re.finditer(r"^static\b[^;{}()]*\b" + name + r"\s*\([^;{}]*\)\s*\{", code, re.M))
    if len(found) != 1:
        fail("function %s: found %d definitions, expected one" % (name, len(found)))
    opening = found[0].end() - 1
    end = lift.closing_brace(code, opening)
    if end < 0:
        fail("function %s: no closing brace found" % name)
    return opening, end


def block_around(code, opening, at):
    """Where the innermost block around `at` opens, inside the block that opens at `opening`."""
    stack = []
    for brace in lift.BRACE.finditer(code, opening, at):
        if brace.group() == "{":
            stack.append(brace.start())
        else:
            stack.pop()
    return stack[-1]


def key_writes(src, code, start, end, key):
    """Where `["key"]` stands in the code between start and end. The code has every literal
    filled, so the key is read from the sketch, where the code has a literal of its length."""
    text = '["%s"]' % key
    filled = "[" + lift.LITERAL_FILL * (len(key) + 2) + "]"
    return [at for at in range(start, end) if src.startswith(text, at) and code.startswith(filled, at)]


def lift_writer(src, code, name, call, key, signature, statements):
    opening, end = function_body(code, name)
    calls = list(re.finditer(r"\b" + call + r"\s*\(", code[opening:end]))
    if len(calls) != 1:
        fail("%s(): %d calls of %s(), expected one" % (name, len(calls), call))
    block = block_around(code, opening, opening + calls[0].start())
    if block == opening:
        fail("%s(): its call of %s() stands in no block of its own" % (name, call))
    block_end = lift.closing_brace(code, block)
    before = code[opening:block].rstrip()
    if before[-1] not in ";{}":
        fail("%s(): the block around its call of %s() is the body of an if, an else or a loop: "
             "it has to be a statement of its own" % (name, call))
    writes = key_writes(src, code, opening, end, key)
    if len(writes) != 1 or not block < writes[0] < block_end:
        fail('%s(): ["%s"] has to be written once, inside the block around its call of %s() '
             "(found %d times in the function)" % (name, key, call, len(writes)))
    lines = []
    for begins in statements:
        found = [at for at in range(opening, block) if code.startswith(begins, at)]
        if len(found) != 1:
            fail('%s(): "%s" found %d times before the block, expected once' % (name, begins, len(found)))
        stop = code.find(";", found[0])
        if stop < 0 or stop > block:
            fail('%s(): the statement that begins "%s" does not end before the block' % (name, begins))
        lines.append("  " + src[found[0]:stop + 1] + "\n")
    return "// from %s()\n%s {\n%s  %s\n}\n\n" % (name, signature, "".join(lines), src[block:block_end + 1])


def main():
    if len(sys.argv) != 4 or sys.argv[2] not in ("--structs", "--writers"):
        fail("usage: lift_parts.py <sketch .ino> --structs|--writers <output file>")
    sketch, what, out = sys.argv[1:]
    with open(sketch, encoding="utf-8", newline="") as f:
        src = f.read()
    code = lift.code_in_place(src)
    if len(code) != len(src):
        fail("the sketch's code was not read in place")
    if what == "--structs":
        lifted = "".join(lift_struct(src, code, name) + "\n" for name in STRUCTS)
    else:
        lifted = "".join(lift_writer(src, code, *writer) for writer in WRITERS)
    with open(out, "w", encoding="utf-8", newline="") as f:
        f.write(lifted)


if __name__ == "__main__":
    main()
