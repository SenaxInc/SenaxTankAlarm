#!/usr/bin/env python3
"""Copies out of the server sketch what the day_change suite needs and ../tools/lift_from_sketch.py
does not lift: two structs, the few lines of each of four functions that put a sensor's 24 hour
change into the JSON they send, the line of handleDaily() that lets a healthy reading end a
fault, and the statements that give a sensor's record the time at which its level was measured,
and its 4-20 mA current with the time at which that was read.

    lift_parts.py <sketch .ino> --structs <output file>
    lift_parts.py <sketch .ino> --writers <output file>
    lift_parts.py <sketch .ino> --calls <output file>
    lift_parts.py <sketch .ino> --times <output file>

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

--calls writes the statement of handleDaily() that calls dailyReadingEndsFault(), as a function
of its own that the test calls, dailyEntryFault(rec, t): the handler's own line decides whose
fault a reading ends and which reading it is asked of. The handler's other lines are not lifted.
The script stops when
- the call is not there exactly once, or is part of another statement (after an if or an else
  without braces, inside an expression): it must be a statement of its own;
- it does not stand in the same block as `rec->lastUpdateEpoch = now;`, the statement that
  every reading of a report comes by: a block of its own around the call could have a condition;
- a way out of the loop's turn (continue, break, return, goto) stands between the two: then a
  reading could come by the one and not by the other.

--times writes the statements that give a record's readingEpoch its value, the time at which
the record's level (currentValue) was measured, each as a function of its own that the test
calls:

  function             the statement's function in the test
  handleTelemetry      telemetryValueTime(rec, doc)
  handleAlarm          alarmValueTime(rec, doc)
  handleDaily          dailyValueTime(rec, t), with the statement that reads the entry's time
  handleUnload         unloadValueTime(rec, doc)
  fillSensorRegistry   loadedValueTime(rec, obj), and loadedAgainValueTime(existing, obj) for a
                       record that the file holds twice
  upsertSensorRecord   newRecordValueTime(rec): of a record that is new and has no level yet
  saveSensorRegistry   savedValueTime(obj, rec): the statement that writes the time to the file

The sketch's own lines decide which time a level gets and what a restart keeps of it. A level
and its time go together, so the script stops when
- one of these functions gives a record a level anywhere but once (twice in the loader, once for
  each of the two records there), or the sketch writes a level or its time in any other function
  (`.currentValue` or `.readingEpoch`, after `.` or `->`, with any assignment operator): a level
  that comes without a time would keep the time of the level before it;
- the time is not given exactly once for each level, as a statement of its own in the block in
  which the level is given: in a block of its own it could have a condition that the level has
  not, and the other way round;
- a way out (continue, break, return, goto) stands between the two;
- the loader's two statements differ in what they read from the file;
- the statement that writes the time to the file is not there once, as one statement that
  begins `if (rec.readingEpoch > 0.0)`.
What it does not see: a level or a time written through a reference or a pointer to the member
itself, and a whole record copied over another (which keeps the two together).

An alarm note can come without a reading, and then gives neither. That is up to the condition that
handleAlarm() has around the two, so the whole `if` is lifted as well, as alarmLevel(rec, doc,
level). The script stops when it is not there exactly once, is part of another statement, has an
else, or does not hold the statements that give the level and its time.

After them it writes the statements that give a record its 4-20 mA current (sensorMa) and the
time at which that was read (sensorMaEpoch): all of a handler's as one function that the test
calls, with the statements that they read.

  function             its statements' function in the test
  handleTelemetry      telemetryCurrent(rec, doc)
  handleAlarm          alarmCurrent(rec, doc)
  handleDaily          dailyCurrent(rec, t)

A current must not come by without its time, so the script stops when
- one of these functions gives the record no current, or the current's time anywhere but once;
- one of these statements does not stand in the block of `float mA = ...`, the note's current;
- a way out stands between the first of them and the last;
- the sketch writes either of the two in any other function. Only the registry's loader gives a
  record a current without a time: the file has none.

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


# function, the function it calls, a statement of the function in whose block the call has to
# stand, and the test's function for the call
CALLS = [
    ("handleDaily", "dailyReadingEndsFault", "rec->lastUpdateEpoch = now;",
     "static void dailyEntryFault(SensorRecord *rec, JsonObject t)"),
]

# what lets a turn of a loop end before its last statement
WAY_OUT = re.compile(r"\b(continue|break|return|goto)\b")
# what goes on with the statement after a block has closed
GOES_ON = re.compile(r"\s*(else\b|;)")

# function; for each record that it gives a level: how the record is named there and the test's
# function for the statement that gives it the level's time; statements of the function that
# such a statement reads (each found by how it begins)
TIMES = [
    ("handleTelemetry",
     [("rec->", "static void telemetryValueTime(SensorRecord *rec, JsonDocument &doc)")], []),
    ("handleAlarm",
     [("rec->", "static void alarmValueTime(SensorRecord *rec, JsonDocument &doc)")], []),
    ("handleDaily",
     [("rec->", "static void dailyValueTime(SensorRecord *rec, JsonObject t)")], ["double sensorEpoch ="]),
    ("handleUnload",
     [("rec->", "static void unloadValueTime(SensorRecord *rec, JsonDocument &doc)")], []),
    ("fillSensorRegistry",
     [("rec.", "static void loadedValueTime(SensorRecord &rec, JsonObject obj)"),
      ("existing->", "static void loadedAgainValueTime(SensorRecord *existing, JsonObject obj)")], []),
    ("upsertSensorRecord",
     [("rec.", "static void newRecordValueTime(SensorRecord &rec)")], []),
]
# the function that gives a record a level and its time under a condition, how the `if` begins, and
# the test's function for all of it
GUARDED = ("handleAlarm", "if (alarmNoteCarriesValue(",
           "static void alarmLevel(SensorRecord *rec, JsonDocument &doc, float level)")
# the function that writes the time to the file, how its statement begins, and the test's
# function for it
TIME_SAVED = ("saveSensorRegistry", "if (rec.readingEpoch > 0.0)",
              "static void savedValueTime(JsonObject obj, const SensorRecord &rec)")
# a statement that gives something a level, and one that gives it the level's time: the name of
# what it is given to comes first, up to its `.` or `->`
GIVES_LEVEL = re.compile(r"(?<![\w>.])((?:\w+(?:->|\.))+)currentValue\s*=(?!=)")
GIVES_TIME = re.compile(r"(?<![\w>.])((?:\w+(?:->|\.))+)readingEpoch\s*=(?!=)")

# function; how the record is named there; the test's function for the statements that give it a
# current and the current's time; the statements of the function that those read (each found by
# how it begins): the first is the one in whose block all of them stand
CURRENTS = [
    ("handleTelemetry", "rec->", "static void telemetryCurrent(SensorRecord *rec, JsonDocument &doc)",
     ["float mA ="]),
    ("handleAlarm", "rec->", "static void alarmCurrent(SensorRecord *rec, JsonDocument &doc)", ["float mA ="]),
    ("handleDaily", "rec->", "static void dailyCurrent(SensorRecord *rec, JsonObject t)",
     ["float mA =", "double sensorEpoch ="]),
]
# the function that gives a record a current without a time
CURRENT_LOADED = "fillSensorRegistry"
GIVES_CURRENT = re.compile(r"(?<![\w>.])((?:\w+(?:->|\.))+)sensorMa\s*=(?!=)")
GIVES_CURRENT_TIME = re.compile(r"(?<![\w>.])((?:\w+(?:->|\.))+)sensorMaEpoch\s*=(?!=)")

# any write of these members, however what it is written to is spelled and whatever the
# operator: each has to be one that the expressions above read, in one of the functions named;
# then what goes together, and the table in which a new function is named
ANY_WRITE = {
    "currentValue": (re.compile(r"(?:->|\.)\s*currentValue\s*(?:[-+*/%&|^]|<<|>>)?=(?!=)"), GIVES_LEVEL,
                     [name for name, _, _ in TIMES], "a level and its time (currentValue, readingEpoch)", "TIMES"),
    "readingEpoch": (re.compile(r"(?:->|\.)\s*readingEpoch\s*(?:[-+*/%&|^]|<<|>>)?=(?!=)"), GIVES_TIME,
                     [name for name, _, _ in TIMES], "a level and its time (currentValue, readingEpoch)", "TIMES"),
    "sensorMa": (re.compile(r"(?:->|\.)\s*sensorMa\s*(?:[-+*/%&|^]|<<|>>)?=(?!=)"), GIVES_CURRENT,
                 [name for name, _, _, _ in CURRENTS] + [CURRENT_LOADED],
                 "a current and its time (sensorMa, sensorMaEpoch)", "CURRENTS"),
    "sensorMaEpoch": (re.compile(r"(?:->|\.)\s*sensorMaEpoch\s*(?:[-+*/%&|^]|<<|>>)?=(?!=)"), GIVES_CURRENT_TIME,
                      [name for name, _, _, _ in CURRENTS],
                      "a current and its time (sensorMa, sensorMaEpoch)", "CURRENTS"),
}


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


def lift_call(src, code, name, call, beside, signature):
    opening, end = function_body(code, name)
    calls = list(re.finditer(r"\b" + call + r"\s*\(", code[opening:end]))
    if len(calls) != 1:
        fail("%s(): %d calls of %s(), expected one" % (name, len(calls), call))
    at = opening + calls[0].start()
    before = code[opening:at].rstrip()
    if before[-1] not in ";{}":
        fail("%s(): its call of %s() is part of another statement: it has to be a statement of "
             "its own" % (name, call))
    stop = code.find(";", at)
    if stop < 0 or stop > end:
        fail("%s(): the statement that calls %s() does not end" % (name, call))
    anchors = [found.start() for found in re.finditer(r"(?<![\w>.])" + re.escape(beside), code[opening:end])]
    if len(anchors) != 1:
        fail('%s(): "%s" found %d times, expected once' % (name, beside, len(anchors)))
    anchor = opening + anchors[0]
    if block_around(code, opening, at) != block_around(code, opening, anchor):
        fail('%s(): its call of %s() does not stand in the block of "%s": a block of its own '
             "could have a condition" % (name, call, beside))
    if WAY_OUT.search(code, min(at, anchor), max(at, anchor)):
        fail('%s(): a continue, break, return or goto stands between its call of %s() and "%s": '
             "a reading could come by the one and not by the other" % (name, call, beside))
    return "// from %s()\n%s {\n  %s\n}\n\n" % (name, signature, src[at:stop + 1])


def statement_end(code, at, end, what):
    stop = code.find(";", at)
    if stop < 0 or stop > end:
        fail("%s does not end" % what)
    return stop


def lift_times(src, code, name, records, statements):
    """The statements of the function that give a record the time of its level."""
    opening, end = function_body(code, name)
    levels = {found.group(1): [] for found in GIVES_LEVEL.finditer(code, opening, end)}
    for found in GIVES_LEVEL.finditer(code, opening, end):
        levels[found.group(1)].append(found.start())
    times = {}
    for found in GIVES_TIME.finditer(code, opening, end):
        times.setdefault(found.group(1), []).append(found.start())
    named = [record for record, _ in records]
    if sorted(levels) != sorted(named):
        fail("%s(): a level (currentValue) is given to %s, expected to %s"
             % (name, ", ".join(sorted(levels)) or "nothing", ", ".join(sorted(named))))
    if sorted(times) != sorted(named):
        fail("%s(): a level's time (readingEpoch) is given to %s, expected to %s"
             % (name, ", ".join(sorted(times)) or "nothing", ", ".join(sorted(named))))
    lifted = []
    reads = []
    for record, signature in records:
        if len(levels[record]) != 1 or len(times[record]) != 1:
            fail("%s(): %scurrentValue is given %d times and %sreadingEpoch %d times, expected once each"
                 % (name, record, len(levels[record]), record, len(times[record])))
        level, at = levels[record][0], times[record][0]
        before = code[opening:at].rstrip()
        if before[-1] not in ";{}":
            fail("%s(): the statement that gives %sreadingEpoch is part of another statement: it "
                 "has to be a statement of its own" % (name, record))
        if block_around(code, opening, at) != block_around(code, opening, level):
            fail("%s(): %sreadingEpoch is not given in the block in which %scurrentValue is: one "
                 "of the two could have a condition that the other has not" % (name, record, record))
        if WAY_OUT.search(code, min(at, level), max(at, level)):
            fail("%s(): a continue, break, return or goto stands between the statements that give "
                 "%scurrentValue and %sreadingEpoch" % (name, record, record))
        stop = statement_end(code, at, end, "%s(): the statement that gives %sreadingEpoch" % (name, record))
        lines = []
        for begins in statements:
            found = [i for i in range(opening, at) if code.startswith(begins, i)]
            if len(found) != 1:
                fail('%s(): "%s" found %d times before the statement that gives %sreadingEpoch, '
                     "expected once" % (name, begins, len(found), record))
            ends = statement_end(code, found[0], at, '%s(): the statement that begins "%s"' % (name, begins))
            lines.append("  " + src[found[0]:ends + 1] + "\n")
        reads.append(src[code.index("=", at) + 1:stop].strip())
        lifted.append("// from %s()\n%s {\n%s  %s\n}\n\n" % (name, signature, "".join(lines), src[at:stop + 1]))
    if len(set(reads)) != 1:
        fail("%s(): its records get their level's time from different things: %s" % (name, " and ".join(reads)))
    return "".join(lifted)


def lift_guarded(src, code, name, begins, signature):
    """The `if` of the function that gives a record a level and its time, or neither."""
    opening, end = function_body(code, name)
    found = [at for at in range(opening, end) if code.startswith(begins, at)]
    if len(found) != 1:
        fail('%s(): "%s" found %d times, expected once' % (name, begins, len(found)))
    at = found[0]
    if code[opening:at].rstrip()[-1] not in ";{}":
        fail('%s(): "%s" is part of another statement: it has to be a statement of its own' % (name, begins))
    brace = code.find("{", at)
    stop = lift.closing_brace(code, brace) if 0 <= brace < end else -1
    if stop < 0 or ";" in code[at:brace] or GOES_ON.match(code, stop + 1):
        fail('%s(): "%s" has to have a block, and no else' % (name, begins))
    for what in (GIVES_LEVEL, GIVES_TIME):
        if not all(brace < given.start() < stop for given in what.finditer(code, opening, end)):
            fail('%s(): the level or its time is given outside of "%s"' % (name, begins))
    return "// from %s()\n%s {\n  %s\n}\n\n" % (name, signature, src[at:stop + 1])


def lift_time_saved(src, code, name, begins, signature):
    """The statement of the function that writes a level's time to the file."""
    opening, end = function_body(code, name)
    found = [at for at in range(opening, end) if code.startswith(begins, at)]
    if len(found) != 1:
        fail('%s(): "%s" found %d times, expected once' % (name, begins, len(found)))
    before = code[opening:found[0]].rstrip()
    if before[-1] not in ";{}":
        fail('%s(): "%s" is part of another statement: it has to be a statement of its own' % (name, begins))
    stop = statement_end(code, found[0], end, '%s(): the statement that begins "%s"' % (name, begins))
    if lift.BRACE.search(code, found[0], stop):
        fail('%s(): the statement that begins "%s" has a block: it has to be one statement, the '
             "condition and what it writes" % (name, begins))
    return "// from %s()\n%s {\n  %s\n}\n\n" % (name, signature, src[found[0]:stop + 1])


def statements_of(code, opening):
    """Where each statement of the block that opens at `opening` begins and ends. An if goes on to
    the end of its last else."""
    statements = []
    start = None
    depth = 0
    for at in range(opening + 1, lift.closing_brace(code, opening)):
        if start is None:
            if code[at].isspace():
                continue
            start = at
        if code[at] in "([{":
            depth += 1
        elif code[at] in ")]}":
            depth -= 1
        if depth == 0 and (code[at] == ";" or (code[at] == "}" and not GOES_ON.match(code, at + 1))):
            statements.append((start, at + 1))
            start = None
    return statements


def lift_currents(src, code, name, record, signature, reads):
    """The statements of the function that give its record a current and the current's time."""
    opening, end = function_body(code, name)
    block = None
    for begins in reads:
        found = [at for at in range(opening, end) if code.startswith(begins, at)]
        if len(found) != 1:
            fail('%s(): "%s" found %d times, expected once' % (name, begins, len(found)))
        if block is None:
            block = block_around(code, opening, found[0])
    currents = [found for found in GIVES_CURRENT.finditer(code, opening, end)]
    times = [found for found in GIVES_CURRENT_TIME.finditer(code, opening, end)]
    if not currents or len(times) != 1:
        fail("%s(): %ssensorMa is given %d times and %ssensorMaEpoch %d times, expected the time once"
             % (name, record, len(currents), record, len(times)))
    for found in currents + times:
        if found.group(1) != record:
            fail("%s(): a current or its time is given to %s, expected to %s" % (name, found.group(1), record))
    lifted = [(start, stop) for start, stop in statements_of(code, block)
              if any(start <= found.start() < stop for found in currents + times)
              or any(code.startswith(begins, start) for begins in reads)]
    for found in currents + times:
        if not any(start <= found.start() < stop for start, stop in lifted):
            fail('%s(): a current or its time is not given in the block of "%s"' % (name, reads[0]))
    if WAY_OUT.search(code, lifted[0][0], lifted[-1][1]):
        fail("%s(): a continue, break, return or goto stands between the statements that give the "
             "record its current and the current's time" % name)
    return "// from %s()\n%s {\n%s}\n\n" % (
        name, signature, "".join("  " + src[start:stop] + "\n" for start, stop in lifted))


def writes_elsewhere(src, code):
    """The functions named in ANY_WRITE are the only ones that write a level, a current or the
    time of either, and each write is one that this script reads."""
    for member, (any_write, read_write, functions, together, table) in ANY_WRITE.items():
        inside = [function_body(code, name) for name in functions]
        read = set(found.end() for found in read_write.finditer(code))
        for found in any_write.finditer(code):
            line = src.count("\n", 0, found.start()) + 1
            if not any(opening < found.start() < end for opening, end in inside):
                fail("line %d writes a record's %s in a function that this suite does not know: %s "
                     "are given together, and the function is named in %s" % (line, member, together, table))
            if found.end() not in read:
                fail("line %d writes a record's %s in a form that this script does not read: "
                     "`<name>->%s = ...;` or `<name>.%s = ...;`" % (line, member, member, member))


def main():
    if len(sys.argv) != 4 or sys.argv[2] not in ("--structs", "--writers", "--calls", "--times"):
        fail("usage: lift_parts.py <sketch .ino> --structs|--writers|--calls|--times <output file>")
    sketch, what, out = sys.argv[1:]
    with open(sketch, encoding="utf-8", newline="") as f:
        src = f.read()
    code = lift.code_in_place(src)
    if len(code) != len(src):
        fail("the sketch's code was not read in place")
    if what == "--structs":
        lifted = "".join(lift_struct(src, code, name) + "\n" for name in STRUCTS)
    elif what == "--writers":
        lifted = "".join(lift_writer(src, code, *writer) for writer in WRITERS)
    elif what == "--calls":
        lifted = "".join(lift_call(src, code, *call) for call in CALLS)
    else:
        writes_elsewhere(src, code)
        lifted = "".join(lift_times(src, code, *times) for times in TIMES)
        lifted += lift_guarded(src, code, *GUARDED)
        lifted += lift_time_saved(src, code, *TIME_SAVED)
        lifted += "".join(lift_currents(src, code, *currents) for currents in CURRENTS)
    with open(out, "w", encoding="utf-8", newline="") as f:
        f.write(lifted)


if __name__ == "__main__":
    main()
