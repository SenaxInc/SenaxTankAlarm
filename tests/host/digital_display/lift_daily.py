#!/usr/bin/env python3
"""Copies parts of the server sketch's note handlers out of it, each as a function of its own that
daily_alarms_test.cpp calls.

    lift_daily.py <sketch .ino> <output file>

Of handleDaily():
  takeAlarmList(doc, epoch, clientUid, isFirstPart)
      what the report's list of latched alarms does: from the line that reads "alarms" to the end
      of `if (runAlarmReconcile) { ... }`
  takeReadings(doc, epoch, clientUid, vinAccepted, vinVoltage, reportVinEpoch)
      what its readings do: from the line that reads the site to the end of the loop over "sensors"
Of handleTelemetry():
  takeTelemetryType(rec, doc)
      what telemetry says of its sensor's type ("st")
  endStuckAlarm(rec, clientUid, sensorIndex)
      the block that ends a "sensor-stuck" alarm which the sensor's configuration has no use for
Of handleAlarm():
  takeNoteType(rec, doc)
      what an alarm note says of its sensor's type ("st")
Of handleUnload():
  nameByUnload(rec, siteName, noteLabel)
      what an unload names a sensor's record

The handlers' other parts (of handleDaily() the voltage, the signal, the solar panel and its charger,
lost parts) are not lifted: they do not touch what is tested here, and other pull requests change them.

The sketch is read as ../tools/lift_from_sketch.py reads it. A line or a block that is not found
exactly once in its handler stops the script, and with it the build.
"""
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, "tools"))
from lift_from_sketch import closing_brace, code_in_place  # noqa: E402

TOOL = "lift_daily.py"

# the handler; the test's function; the line that the part starts with; the line that opens its last
# block
PARTS = [
    ("handleDaily",
     "static void takeAlarmList(JsonDocument &doc, double epoch, const char *clientUid, bool isFirstPart)",
     '  JsonArray dailyAlarms = doc["alarms"];\n', "  if (runAlarmReconcile) {\n"),
    ("handleDaily",
     "static void takeReadings(JsonDocument &doc, double epoch, const char *clientUid, bool vinAccepted,\n"
     "                         float vinVoltage, double reportVinEpoch)",
     '  const char *siteName = doc["s"] | "";\n', "  for (JsonObject t : sensors) {\n"),
    ("handleTelemetry",
     "static void takeTelemetryType(SensorRecord *rec, JsonDocument &doc)",
     '  const char *sensorType = doc["st"] | "";\n', "  if (sensorType && strlen(sensorType) > 0) {\n"),
    ("handleTelemetry",
     "static void endStuckAlarm(SensorRecord *rec, const char *clientUid, uint8_t sensorIndex)",
     '  if (rec->alarmActive && strcmp(rec->alarmType, "sensor-stuck") == 0) {\n',
     '  if (rec->alarmActive && strcmp(rec->alarmType, "sensor-stuck") == 0) {\n'),
    ("handleAlarm",
     "static void takeNoteType(SensorRecord *rec, JsonDocument &doc)",
     '  const char *stField = doc["st"] | "";\n', "  if (stField && stField[0] != '\\0') {\n"),
    ("handleUnload",
     "static void nameByUnload(SensorRecord *rec, const char *siteName, const char *noteLabel)",
     "    if (rec->site[0] == '\\0') {\n", "    if (rec->label[0] == '\\0') {\n"),
]


def fail(message):
    sys.stderr.write(TOOL + ": " + message + "\n")
    sys.exit(1)


def body_of(code, handler):
    """Where the handler's body begins and ends."""
    found = list(re.finditer(r"^static void " + handler + r"\([^;{}]*\)\s*\{", code, re.M))
    if len(found) != 1:
        fail("%s: found %d definitions, expected one" % (handler, len(found)))
    begin = found[0].end() - 1
    end = closing_brace(code, begin)
    if end < 0:
        fail("%s: no closing brace found" % handler)
    return begin, end


def main():
    if len(sys.argv) != 3:
        fail("usage: %s <sketch .ino> <output file>" % TOOL)
    with open(sys.argv[1], encoding="utf-8") as sketch:
        src = sketch.read()
    code = code_in_place(src)

    out = []
    for handler, function, first, last in PARTS:
        begin, end = body_of(code, handler)
        for line in (first, last):
            count = src.count(line, begin, end)
            if count != 1:
                fail("%s has `%s` %d times, expected once" % (handler, line.strip(), count))
        start = src.index(first, begin, end)
        opening = src.index(last, begin, end) + len(last) - 2
        if opening < start or code[opening] != "{":
            fail("%s: `%s` does not come after `%s`" % (handler, last.strip(), first.strip()))
        close = closing_brace(code, opening)
        if close < 0 or close > end:
            fail("%s: `%s` has no closing brace" % (handler, last.strip()))
        out.append("// from %s()\n%s {\n%s\n}\n" % (handler, function, src[start:close + 1]))
    with open(sys.argv[2], "w", encoding="utf-8") as lifted:
        lifted.write("\n".join(out))


if __name__ == "__main__":
    main()
