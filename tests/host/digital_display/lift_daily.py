#!/usr/bin/env python3
"""Copies two parts of the server sketch's handleDaily() out of it, each as a function of its own
that daily_alarms_test.cpp calls.

    lift_daily.py <sketch .ino> <output file>

  takeAlarmList(doc, epoch, clientUid, isFirstPart)
      what the report's list of latched alarms does: from the line that reads "alarms" to the end
      of `if (runAlarmReconcile) { ... }`
  takeReadings(doc, epoch, clientUid, vinAccepted, vinVoltage, reportVinEpoch)
      what its readings do: from the line that reads the site to the end of the loop over "sensors"

The handler's other parts (the voltage, the signal, the solar panel and its charger, lost parts) are
not lifted: they do not touch a sensor's record, and other pull requests change them.

The sketch is read as ../tools/lift_from_sketch.py reads it. A line or a block that is not found
exactly once in handleDaily() stops the script, and with it the build.
"""
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, "tools"))
from lift_from_sketch import closing_brace, code_in_place  # noqa: E402

TOOL = "lift_daily.py"

# the test's function; the line that the part starts with; the line that opens its last block
PARTS = [
    ("static void takeAlarmList(JsonDocument &doc, double epoch, const char *clientUid, bool isFirstPart)",
     '  JsonArray dailyAlarms = doc["alarms"];\n', "  if (runAlarmReconcile) {\n"),
    ("static void takeReadings(JsonDocument &doc, double epoch, const char *clientUid, bool vinAccepted,\n"
     "                         float vinVoltage, double reportVinEpoch)",
     '  const char *siteName = doc["s"] | "";\n', "  for (JsonObject t : sensors) {\n"),
]


def fail(message):
    sys.stderr.write(TOOL + ": " + message + "\n")
    sys.exit(1)


def main():
    if len(sys.argv) != 3:
        fail("usage: %s <sketch .ino> <output file>" % TOOL)
    with open(sys.argv[1], encoding="utf-8") as sketch:
        src = sketch.read()
    code = code_in_place(src)
    found = list(re.finditer(r"^static void handleDaily\([^;{}]*\)\s*\{", code, re.M))
    if len(found) != 1:
        fail("handleDaily: found %d definitions, expected one" % len(found))
    begin = found[0].end() - 1
    end = closing_brace(code, begin)
    if end < 0:
        fail("handleDaily: no closing brace found")

    out = []
    for function, first, last in PARTS:
        for line in (first, last):
            count = src.count(line, begin, end)
            if count != 1:
                fail("handleDaily has `%s` %d times, expected once" % (line.strip(), count))
        start = src.index(first, begin, end)
        opening = src.index(last, begin, end) + len(last) - 2
        if opening < start or code[opening] != "{":
            fail("handleDaily: `%s` does not come after `%s`" % (last.strip(), first.strip()))
        close = closing_brace(code, opening)
        if close < 0 or close > end:
            fail("handleDaily: `%s` has no closing brace" % last.strip())
        out.append(function + " {\n" + src[start:close + 1] + "\n}\n")
    with open(sys.argv[2], "w", encoding="utf-8") as lifted:
        lifted.write("\n".join(out))


if __name__ == "__main__":
    main()
