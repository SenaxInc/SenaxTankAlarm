#!/usr/bin/env python3
"""Copies the starts of two note handlers out of the server sketch, for the monitorless_client
suite.

    lift_starts.py <sketch .ino> <output file>

The suite runs the parts of them that take a client without monitors, and nothing after those
parts, which other branches change (a sensor's number, a reading's time, the solar panel's alarm),
so it needs no stand-in for any of that:

- handleTelemetry(), from its first line to the end of the "if (takeRegistrationNote(doc, epoch)) {"
  block, which takes a client's check-in, as handleTelemetryStart(). A note that is no check-in
  then goes on to telemetryGoesOn(clientUid, doc, epoch), which the test defines in place of the
  rest of handleTelemetry() (a reading's sensor record).
- handleAlarm(), from its first line to the end of the "if (meta) {" block of its
  "if (isSystemAlarm) {" branch, which keeps a client's own alarm (solar, battery, power, ...) on
  its metadata, as handleAlarmStart(), closed after the block as that branch ends ("return;"). The
  alarm's text and email, and the sensors' alarms, are not run.

../tools/lift_from_sketch.py lifts whole functions only. A line this script looks for and does not
find stops it, and the build: each function's first line, once in the sketch; then the lines named
above, at the indents they have, before the function's closing brace.
"""
import sys

sketch, out = sys.argv[1], sys.argv[2]
text = open(sketch, encoding='utf-8', newline='').read()


def fail(what):
    sys.exit('lift_starts.py: %s not found in %s' % (what, sketch))


def function(name):
    """Where the body of the handler `name` starts, and where its closing brace is."""
    first = 'static void %s(JsonDocument &doc, double epoch) {\n' % name
    if text.count(first) != 1:
        fail("%s()'s first line, once," % name)
    start = text.index(first) + len(first)
    end = text.find('\n}\n', start)  # the closing brace, at the start of its line
    if end < 0:
        fail("%s()'s closing brace" % name)
    return start, end


def find(line, at, end, name):
    """Where `line` (with the line end before it) is, from `at` on, in the handler `name`."""
    i = text.find(line, at, end)
    if i < 0:
        fail('"%s" in %s()' % (line.strip('\n'), name))
    return i


start, end = function('handleTelemetry')
take = find('\n  if (takeRegistrationNote(doc, epoch)) {\n', start - 1, end, 'handleTelemetry')
taken = find('\n  }\n', take + 1, end, 'handleTelemetry') + len('\n  }\n')
telemetry = text[start:taken]

start, end = function('handleAlarm')
branch = find('\n  if (isSystemAlarm) {\n', start - 1, end, 'handleAlarm')
block = find('\n    if (meta) {\n', branch, end, 'handleAlarm')
kept = find('\n    }\n', block + 1, end, 'handleAlarm') + len('\n    }\n')
alarm = text[start:kept]

with open(out, 'w', encoding='utf-8', newline='') as f:
    f.write('// The starts of handleTelemetry() and handleAlarm() in the server sketch, copied by\n'
            '// lift_starts.py.\n')
    f.write('static void handleTelemetryStart(JsonDocument &doc, double epoch) {\n' + telemetry)
    f.write('  telemetryGoesOn(clientUid, doc, epoch);\n}\n\n')
    f.write('static void handleAlarmStart(JsonDocument &doc, double epoch) {\n' + alarm)
    f.write('    return;\n  }\n}\n')
