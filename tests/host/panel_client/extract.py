#!/usr/bin/env python3
"""Lifts the client sketch's panel code out of the sketch, for client_harness.cpp.

    extract.py <repo> <out file>

The watch's globals and whole functions by name. It also checks that the sketch still calls
them where it should: after a solar poll, at the start, with the daily report and after it.
Every marker must be found exactly once, so a change to the sketch that moves one stops the
build instead of testing something else.
"""
import functools, os, re, sys
# The reading of what is code (../tools/lift_from_sketch.py).
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, 'tools'))
from lift_from_sketch import code_in_place
repo, out_path = sys.argv[1], sys.argv[2]
s = open(repo + '/TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino', encoding='utf-8').read()

@functools.lru_cache(maxsize=None)
def as_code(text):
    # `text` as GCC reads it, the same length: its comments, literals and dead #if branches blanked
    # (code_in_place() of ../tools/lift_from_sketch.py). A brace in one of them counts for nothing
    # where the end of a function or a block is looked for, and no function is found in one.
    return code_in_place(text)

def body_end(start):
    code = as_code(s)
    depth = 0
    k = code.index('{', start)
    while True:
        c = code[k]
        if c == '{':
            depth += 1
        elif c == '}':
            depth -= 1
            if depth == 0:
                return k + 1
        k += 1

def function(name):
    found = list(re.finditer(r'\n(?:static [^\n;]*\b|void )' + name + r'\([^;{]*\)\s*\{', as_code(s)))
    assert len(found) == 1, (name, len(found))
    start = found[0].start() + 1
    return s[start:body_end(start)]

def between(first, last):
    # From the one place of 'first' to the end of the line that begins with 'last'.
    assert s.count(first) == 1, (first[:60], s.count(first))
    i = s.index(first)
    assert s.count('\n' + last) == 1, (last[:60], s.count('\n' + last))
    j = s.index('\n' + last, i) + 1
    return s[i:s.index('\n', j)]

def once(text, piece, where):
    assert text.count(piece) == 1, (where, piece[:60], text.count(piece))

def code_of(text):
    # `text` without its empty lines, the lines that hold nothing but a comment, and the comment
    # after the code of a line that holds no quote: the code that a check below looks at, so that a
    # comment of the sketch's can be worded anew. (A line with a quote keeps its comment: a string
    # can hold "//".)
    lines = []
    for line in text.split('\n'):
        if '"' not in line and "'" not in line:
            line = re.sub(r'\s*//.*$', '', line)
        if line.strip() and not line.lstrip().startswith('//'):
            lines.append(line + '\n')
    return ''.join(lines)

parts = []
# The watch's globals, up to the last of them (its comment is left behind).
parts.append(between('#ifndef PANEL_DAY_FILE\n', 'static uint8_t gDailyReportTries = ') + '\n')
for name in ['PANEL_DAY_SAVE_INTERVAL_MS', 'PANEL_DAY_LOAD_TRIES', 'PANEL_DAY_COPY_UNKNOWN', 'gPanelWatch',
             'gPanelDaySavedMillis', 'gPanelDayReady', 'gPanelDayLoadTries', 'gPanelDayReportPassed',
             'gPanelDayHeldOver', 'gPanelDayCopyDarkSec', '#define SOLAR_TRY_GAPS 3\n',
             '#define SOLAR_TRY_SPACING_MAX_MS 3600000UL\n', 'static bool gSolarTryTimed = false;',
             'static unsigned long gSolarTryAtMillis = 0;', 'static uint32_t gSolarTryGapsMs[SOLAR_TRY_GAPS] = {0, 0, 0};',
             'static bool gPanelReadNoted = false;', 'static unsigned long gPanelNotedReadMillis = 0;',
             '#define DAILY_REPORT_RETRY_MS 900000UL\n',
             'static bool gDailyReportGivenUp = false;', 'static unsigned long gDailyReportGivenUpMillis = 0;',
             '#define DAILY_REPORT_TRIES 9\n', 'static uint8_t gDailyReportTries = 0;']:
    assert name in parts[-1], name
protos = ('static void timeSolarPoll();\nstatic void notePanelStartRead();\nstatic void dropPanelStartRead();\n'
          'static uint32_t panelEpochAgo(uint32_t agoMs);\n'
          'static void notePanelPoll();\nstatic bool sendPanelAlarm(const panelday::Change &change);\n'
          'static bool solarBlockInDailyReport();\n'
          'static void appendPanelDayToDaily(JsonDocument &doc, uint32_t reportEpoch);\n'
          'static void finishPanelDay();\n'
          'static bool loadPanelDay();\nstatic bool panelDayReady();\nstatic bool savePanelDay();\n')
assert s.count('\n' + protos) == 1, 'the prototypes of the panel functions'
parts.append(protos)
# How far apart the polls come: the loop's sleep in each power state, and what the watch is told.
for define in ['#define POWER_NORMAL_SLEEP_MS ', '#define POWER_ECO_SLEEP_MS ', '#define POWER_LOW_SLEEP_MS ',
               '#define POWER_CRITICAL_SLEEP_MS ']:
    found = [line for line in s.split('\n') if line.startswith(define)]
    assert len(found) == 1, (define, len(found))
    parts.append(found[0] + '\n')
assert s.count('\nstatic unsigned long getPowerStateSleepMs(PowerState state);\n') == 1
for name in ['noteEpochMinute', 'getPowerStateSleepMs', 'solarPollSpacingMs', 'timeSolarPoll', 'panelPollSpacingMs',
             'notePanelStartRead', 'dropPanelStartRead', 'panelEpochAgo', 'notePanelPoll', 'sendPanelAlarm',
             'appendPanelDayToDaily', 'finishPanelDay', 'loadPanelDay', 'panelDayReady', 'savePanelDay',
             'dfuRestoreHubMode', 'enableDfuMode']:
    # With the Opta's 32-bit clock where the code compares or subtracts times of millis(): "long"
    # has 32 bits there and 64 on a PC, where a comparison that is wrong on the client would pass.
    if name in ('timeSolarPoll', 'panelPollSpacingMs', 'notePanelStartRead', 'dropPanelStartRead', 'notePanelPoll'):
        parts.append('#define long int\n' + function(name) + '\n#undef long\n')
    else:
        parts.append(function(name))
# enableDfuMode() is run whole (testFirmwareUpdate()): what the harness stands in for is declared
# in the sketch as the harness has it.
for line in ['static bool gDfuUpdateAvailable = false;', 'static char gDfuVersion[32] = {0};',
             'static bool gDfuInProgress = false;', 'static bool gConfigDirty = false;',
             'static uint32_t gDfuFirmwareLength = 0;', 'static TankAlarmDfuStatus gDfuStatus;',
             'static bool gServiceWindowActive = false;',
             'static void persistConfigIfDirty();', 'static void enableDfuMode();',
             'static bool sendOtaReportNote(const char *st, const char *targetV, const char *reason);',
             '#define DEVICE_ROLE TANKALARM_ROLE_CLIENT']:
    assert s.count('\n' + line + '\n') == 1, line
# ... and what it keeps of the Notecard's intervals, which a failed staging forgets.
for line in ['static int gNotecardInboundMinutes = 0;', 'static int gNotecardOutboundMinutes = 0;']:
    assert s.count('\n' + line + '\n') == 1, line
assert len([line for line in s.split('\n') if line.startswith('  bool solarPowered;')]) == 1, 'solarPowered'
# The power states as the harness has them are the sketch's.
enum_at = s.index('\nenum PowerState : uint8_t {\n')
enum_text = s[enum_at:s.index('\n};\n', enum_at)]
for state, value in [('POWER_STATE_NORMAL', 0), ('POWER_STATE_ECO', 1), ('POWER_STATE_LOW_POWER', 2),
                     ('POWER_STATE_CRITICAL_HIBERNATE', 3)]:
    assert re.search(r'\b' + state + r'\s*=\s*' + str(value) + r'\b', enum_text), state

# Where the sketch calls them.
setup = function('setup')
once(setup, '  panelDayReady();\n', 'setup()')
# setup() begins the solar reader, which takes its first reading, before it reads the flash copy,
# and gives the watch nothing itself (client_harness.cpp's setupAt() does it in that order).
once(setup, '  if (gConfig.solarCharger.enabled) {\n    if (gSolarManager.begin(gConfig.solarCharger)) {\n', 'setup()')
assert setup.index('gSolarManager.begin(') < setup.index('  panelDayReady();\n'), 'setup() reads the flash copy before the reader is begun'
for word in ['notePanelStartRead', 'notePanelPoll', 'timeSolarPoll', 'gSolarManager.poll']:
    assert word not in setup, (word, 'in setup()')
# The flash copy is read by panelDayReady() alone, which setup() and notePanelPoll() call, and
# finishPanelDay() while the charger is not polled.
code = '\n'.join(line for line in s.split('\n') if not line.lstrip().startswith('//'))
assert code.count('loadPanelDay()') == 3, code.count('loadPanelDay()')    # prototype, definition, the call
assert code.count('panelDayReady()') == 5, code.count('panelDayReady()')  # prototype, definition, three calls
# A day that its report could not carry (no memory) is held over: finishPanelDay() asks that
# first of all, takes the mark back, and does nothing else. The mark is set in two places: where
# sendDailyReport() gives a report up, and where appendPanelDayToDaily() takes the figures out.
# Every other daily report is marked as passed, before whatever else is done, and a copy that
# reads after one has its day ended where it reads: that mark is set in the one place and asked
# in the other.
once(function('finishPanelDay'), 'static void finishPanelDay() {\n  if (gPanelDayHeldOver) {\n    gPanelDayHeldOver = false;\n'
                                 '    return;\n  }\n  gPanelDayReportPassed = true;\n'
                                 '  if (!gSolarManager.isEnabled()) {\n    panelDayReady();\n', 'finishPanelDay()')
once(function('panelDayReady'), '  if (loadPanelDay()) {\n    gPanelDayReady = true;\n'
                                '    if (gPanelDayReportPassed && !panelday::empty(gPanelWatch.today())) {\n', 'panelDayReady()')
assert code.count('gPanelDayReportPassed') == 3, code.count('gPanelDayReportPassed')  # defined, set, asked
assert code.count('gPanelDayHeldOver') == 5, code.count('gPanelDayHeldOver')  # defined, set twice, asked, taken back
assert code.count('gPanelDayHeldOver = true;') == 2, code.count('gPanelDayHeldOver = true;')
assert code.count('gPanelDayHeldOver = false;') == 2, code.count('gPanelDayHeldOver = false;')  # the definition, and taken back
assert function('sendDailyReport').count('gPanelDayHeldOver = true;') == 1
assert function('appendPanelDayToDaily').count('gPanelDayHeldOver = true;') == 1
assert code.count('gPanelDayReportPassed = ') == 2, code.count('gPanelDayReportPassed = ')
assert code.count('gPanelWatch.finishDay((uint32_t)millis());') == 2, code.count('gPanelWatch.finishDay((uint32_t)millis());')
# notePanelPoll() notes the reading it was given before anything else, whether or not the watch
# can take it, and only a reading of a poll that succeeded; then the flash copy, then the poll.
note_code = '\n'.join(line for line in function('notePanelPoll').split('\n') if not line.lstrip().startswith('//'))
assert note_code.startswith('static void notePanelPoll() {\n  timeSolarPoll();\n  const SolarData &data = gSolarManager.getData();\n'
                            '  if (data.lastPollOk) {\n    gPanelReadNoted = true;\n'
                            '    gPanelNotedReadMillis = (unsigned long)data.lastReadMillis;\n  }\n'
                            '  if (!panelDayReady()) {\n    return;\n  }\n  if (!data.lastPollOk) {\n'
                            '    gPanelWatch.tried((uint32_t)millis());\n    return;\n  }\n'), \
    'how notePanelPoll() begins'
# The watch hears of a try that failed there alone (by the clock that times the tries, which is
# what timeSolarPoll() takes for a try that failed); of one that it passes over, from addPoll().
assert code.count('.tried(') == 1, code.count('.tried(')
# The watch is told how far apart the polls come, at every poll, before the poll is given to it.
note = function('notePanelPoll')
once(note, '  gPanelWatch.setPollInterval(panelPollSpacingMs());\n', 'notePanelPoll()')
# ... which is the settings' spacing or what the tries' times give: each asked in one place.
assert code.count('solarPollSpacingMs()') == 2, code.count('solarPollSpacingMs()')  # the definition, and panelPollSpacingMs()
assert code.count('panelPollSpacingMs()') == 2, code.count('panelPollSpacingMs()')  # the definition, and notePanelPoll()
once(function('panelPollSpacingMs'), '  uint32_t spacingMs = solarPollSpacingMs();\n', 'panelPollSpacingMs()')
# The tries' times are kept by timeSolarPoll() alone and read by panelPollSpacingMs() alone.
assert code.count('gSolarTryGapsMs') == 5, code.count('gSolarTryGapsMs')  # defined, three in timeSolarPoll(), one read
assert function('timeSolarPoll').count('gSolarTryGapsMs') == 3 and function('panelPollSpacingMs').count('gSolarTryGapsMs') == 1
assert code.count('gSolarTryTimed') == 3 and code.count('gSolarTryAtMillis') == 3
# A try is timed in two places: by notePanelPoll() as it begins, which loop() calls after every
# poll that it makes and notePanelStartRead() for a reading that the reader took as it started,
# and by notePanelStartRead() where it holds such a reading back for a flash copy that is still
# to be read. A reading is noted in the same two, and marked as noted, without a try's time or
# a word to the watch, where a start's reading is let go (dropPanelStartRead()).
assert code.count('timeSolarPoll();') == 3, code.count('timeSolarPoll();')  # the prototype and two calls
assert function('notePanelPoll').count('timeSolarPoll();') == 1 and function('notePanelStartRead').count('timeSolarPoll();') == 1
# notePanelStartRead() is called in two places: in every pass of loop() in which the charger is
# polled, before the poll (below), and by finishPanelDay() as a daily report ends the panel's day
# while the charger is polled, so that a reading that a firmware update which failed in the
# report's pass took, after the solar block, counts in the day in which it was taken.
assert code.count('notePanelStartRead();') == 3, code.count('notePanelStartRead();')  # the prototype and two calls
finish = function('finishPanelDay')
assert finish.count('notePanelStartRead();') == 1, finish.count('notePanelStartRead();')
once(finish, '  } else {\n', 'finishPanelDay()')
assert finish.index('  if (!gSolarManager.isEnabled()) {\n') < finish.index('  } else {\n') \
    < finish.index('    notePanelStartRead();\n  }\n  gPanelWatch.finishDay((uint32_t)millis());\n'), 'finishPanelDay(): the start\'s reading before the day ends'
assert code.count('notePanelPoll();') == 3, code.count('notePanelPoll();')  # the prototype and two calls
assert code.count('gPanelReadNoted = true;') == 3 and code.count('gPanelReadNoted') == 5, code.count('gPanelReadNoted')
assert code.count('gPanelNotedReadMillis') == 5, code.count('gPanelNotedReadMillis')
# The reading of a start that is still to go to the watch is let go in one place: where a config
# update sets the polls to another interval, after the watch was told (below). It is marked, and
# no more: no try is timed and the watch hears nothing of it.
drop = function('dropPanelStartRead')
once(drop, 'static void dropPanelStartRead() {\n  const SolarData &data = gSolarManager.getData();\n'
           '  if (data.lastPollOk) {\n    gPanelReadNoted = true;\n'
           '    gPanelNotedReadMillis = (unsigned long)data.lastReadMillis;\n  }\n}', 'dropPanelStartRead()')
assert code.count('dropPanelStartRead();') == 2, code.count('dropPanelStartRead();')  # the prototype and one call
for word in ['timeSolarPoll', 'notePanelPoll', 'gPanelWatch', 'panelDayReady', 'savePanelDay']:
    assert word not in drop, word
start_read = function('notePanelStartRead')
assert start_read.count('panelDayReady()') == 0, 'notePanelStartRead() makes a try at the flash copy'
once(start_read, '  if (!gPanelDayReady) {\n    timeSolarPoll();\n    gPanelReadNoted = true;\n'
                 '    gPanelNotedReadMillis = (unsigned long)data.lastReadMillis;\n    return;\n  }\n  notePanelPoll();\n}', 'notePanelStartRead()')
assert note.index('gPanelWatch.setPollInterval(') < note.index('gPanelWatch.addPoll('), 'the spacing is told after the poll'
assert code.count('setPollInterval(') == 1, code.count('setPollInterval(')
# The solar reader polls at the first pass that is an interval after the last, which is what
# solarPollSpacingMs() goes by.
loop = function('loop')
once(loop, '      notePanelPoll();\n', 'loop()')
# The charger is polled while SolarManager::isEnabled() and never else, which is what
# finishPanelDay() goes by. (What isEnabled() is, is looked at below, with the reader.)
solar_head = ('  if (gSolarManager.isEnabled()) {\n'
              '    if (gSolarManager.poll(now)) {\n')
once(loop, solar_head, 'loop()')
# loop() itself times no try and notes none: notePanelPoll() does, and notePanelStartRead().
for word in ['timeSolarPoll', 'gSolarTry', 'gPanelReadNoted', 'gPanelNotedReadMillis', 'panelPollSpacingMs']:
    assert word not in loop, (word, 'in loop()')
# loop() takes the time once, as a pass begins, and the sensors are sampled before the solar
# block: so the reader is asked whether a poll is due as of the pass's beginning, however long
# the pass took until then (client_harness.cpp's doStep()).
assert loop.startswith('void loop() {\n'), loop[:40]
loop_code = '\n'.join(line for line in loop.split('\n') if not line.lstrip().startswith('//'))
once(loop_code, 'unsigned long now = millis();', 'loop()')
assert re.search(r'[^a-zA-Z_.>]now\s*=[^=]', loop_code.replace('unsigned long now = millis();', '')) is None, 'loop() takes the time again'
once(loop_code, 'sampleMonitors();', 'loop()')
assert loop_code.index('unsigned long now = millis();') < loop_code.index('sampleMonitors();') < loop_code.index(solar_head.split('\n')[0]), 'loop() samples the sensors after the solar block'
assert code.count('gSolarManager.poll(') == 1, code.count('gSolarManager.poll(')
# The block is lifted as loop() has it, with what it does for the charger's other alarms left
# out (noteChargerPoll(), checkAlerts() and noteSolarAlert(), the serial snapshot): the poll,
# the call for the panel's watch, their order and their conditions are the sketch's. What is left
# out may not leave the block, nor touch anything of the panel's. (The pieces are looked for in
# loop()'s code without its comments, code_of(), so that those can be worded anew.)
solar_note = '      notePanelPoll();\n'
solar_tail = '      logSolarPollSnapshot(now, alert);\n    }\n  }\n'
once(code_of(loop), solar_note + solar_tail, 'loop()')
head_at = loop.index(solar_head)
note_at2 = loop.index(solar_note, head_at)
# (Read as code, as_code(): a word or a brace in a comment or a literal counts for nothing.)
left_code = as_code(loop)[head_at + len(solar_head):note_at2]
for word in ['return', 'continue', 'break', 'goto', 'gPanel', 'gSolarTry', 'notePanel', 'timeSolarPoll', 'panelPollSpacing',
             'gSolarManager.poll', 'gSolarManager.begin', 'gSolarManager.end', 'millis()']:
    assert word not in left_code, (word, 'in what the block does between the two calls')
assert left_code.count('{') == left_code.count('}'), 'what the block does between the two calls is not whole'
parts.append('// The solar block of loop(), with what it does for the charger\'s other alarms left out.\n'
             'static void solarPass(unsigned long now) {\n' + solar_head + solar_note + '    }\n  }\n}\n')
once(code_of(loop), '      sendChargerLogNews(true);\n      sendDailyReport();\n      finishPanelDay();\n', 'loop()')
# The poll goes to the watch inside the block of a poll that was made, whatever its condition is called.
poll_at = loop.index('gSolarManager.poll(now)')
note_at = loop.index('      notePanelPoll();\n')
assert poll_at < note_at < loop.index('      logSolarPollSnapshot(now, alert);\n', poll_at), 'notePanelPoll() is not in the poll block'
report = function('sendDailyReport')
once(report, '      appendPanelDayToDaily(doc, reportEpoch);\n', 'sendDailyReport()')
# ... with the report's own time, its "t", taken once for all of its parts before the first: the
# profile's half hours are turned to it (testProfileAtTheReportsTime() in daily_harness.cpp).
once(report, '  const uint32_t reportEpoch = noteEpochMinute(currentEpoch());\n', 'sendDailyReport()')
once(report, '    doc["t"] = reportEpoch;\n', 'sendDailyReport()')
assert as_code(report).count('reportEpoch') == 3, as_code(report).count('reportEpoch')  # taken, "t", the call
assert report.index('  const uint32_t reportEpoch = ') < report.index('  while (monitorCursor < eligibleCount || part == 0) {\n')
solar_at = report.index('appendSolarDataToDaily(doc)')
# In the first part: all that master builds, the list of latched alarms last; then the document
# is asked whether it ran out of memory, and a report that did is given up before anything is
# published; then the panel's day, and the charger's, neither of which the report waits for; then
# the sensors.
once(report, '        JsonArray alarmsArr = doc["alarms"].to<JsonArray>();\n', 'sendDailyReport()')
give_up = ('      if (doc.overflowed()) {\n'
           '        Serial.println(F("Daily report not sent: out of memory for its first part"));\n'
           '        if (!givenUpBefore) {\n'
           '          addSerialLog("Daily report not sent: out of memory, trying again");\n'
           '        }\n'
           '        gDailyReportGivenUp = true;\n'
           '        gPanelDayHeldOver = true;\n'
           '        return;\n'
           '      }\n')
once(report, give_up, 'sendDailyReport()')
# The document is asked twice: here, and where a monitor's entry found no memory in a part of
# its own (below).
assert report.count('doc.overflowed()') == 2, report.count('doc.overflowed()')
alarms_at = report.index('        JsonArray alarmsArr = doc["alarms"].to<JsonArray>();\n')
check_at = report.index(give_up)
panel_at = report.index('      appendPanelDayToDaily(doc, reportEpoch);\n')
once(report, '      chargerDayHeldOver = !appendChargerDayToDaily(doc, second, up);\n', 'sendDailyReport()')
charger_at = report.index('      chargerDayHeldOver = !appendChargerDayToDaily(doc, second, up);\n')
sensors_at = report.index('    JsonArray sensors = doc["sensors"].to<JsonArray>();\n')
assert solar_at < alarms_at < check_at < panel_at < charger_at < sensors_at, 'the order of the first part'
# The charger's day ("chg", with its time "at", and with the run's "up", "run" and "rn") is written in
# that one place and nowhere before the check: the solar block's own function has none of it, and the
# day of a report with a solar block ends only where it was carried. The time and the run's time are of
# one moment, taken together before the block is made.
assert code.count('appendChargerDayToDaily(') == 2, code.count('appendChargerDayToDaily(')  # the definition and the call
assert code.count('gChargerWatch.writeDay(') == 1 and 'gChargerWatch.writeDay(' in function('appendChargerDayToDaily')
assert code.count('["at"]') == 1 and code.count('solar["up"]') == 1 and code.count('    noteChargerRun(solar);\n') == 1
# The run's mark and, where the run has one, its number: written in one place, for the report and for
# the charger's alarms, and taken out of a report that had no memory for all of its charger's part.
assert code.count('noteChargerRun(') == 3, code.count('noteChargerRun(')  # the definition, the report, the alarms
assert code.count('["run"]') == 1 and code.count('["rn"]') == 1
once(function('noteChargerRun'), '  out["run"] = chargerRun();\n  if (gChargerRunNumber != 0) {\n    out["rn"] = gChargerRunNumber;\n  }\n',
     'noteChargerRun()')
once(function('appendChargerDayToDaily'), '    solar.remove("rn");\n    solar.remove("run");\n    solar.remove("up");\n    solar.remove("at");\n'
                                          '    solar.remove("chg");\n', 'appendChargerDayToDaily()')
once(code_of(report), '      const uint32_t second = panelEpochAgo(0);\n      const uint32_t up = (uint32_t)(runMillis() / 1000ULL);\n'
                      '      appendSolarDataToDaily(doc);\n', 'sendDailyReport()')
assert code.count('gChargerWatch.finishDay()') == 2, code.count('gChargerWatch.finishDay()')  # and of a report with nothing in it
# What a report said of LOAD counts only where the report carried it: the day is held over where the
# first part had no memory for it, whether it was written and taken out again or not tried, and where
# that part is lost or went out under the label (daily_harness.cpp runs all of them).
assert code.count('gChargerWatch.holdDayOver()') == 2, code.count('gChargerWatch.holdDayOver()')
once(function('appendChargerDayToDaily'),
     '    solar.remove("at");\n    solar.remove("chg");\n  }\n  gChargerWatch.holdDayOver();\n', 'appendChargerDayToDaily()')
# The day ends where the first part carried it under the UID, and where the report has no solar block
# that could carry it; "link" goes by the first of the two alone.
ending = ('  const bool taken = firstPartSafe && haveDeviceUid();\n  if (taken) {\n    gNotecardLink.gapTold();\n  }\n'
          '  if (!solarBlockInDailyReport() || (taken && !chargerDayHeldOver)) {\n    gChargerWatch.finishDay();\n'
          '  } else if (!taken) {\n    gChargerWatch.holdDayOver();\n  }\n}')
once(code_of(report), ending, 'sendDailyReport()')
assert code_of(report).rstrip().endswith(ending), 'the end of sendDailyReport()'
for earlier in ['      appendBatteryDataToDaily(doc);\n', '        JsonObject powerObj = doc["power"].to<JsonObject>();\n',
                '        JsonObject sigObj = doc["sig"].to<JsonObject>();\n',
                '        JsonObject linkObj = doc["link"].to<JsonObject>();\n', '    doc["p"] = part;',
                '    doc["m"] = false;\n']:
    once(report, earlier, 'sendDailyReport()')
    assert report.index(earlier) < check_at, earlier
# The mark of more parts has its place in every part before anything else of it, and is set in
# that place as the part goes out (daily_harness.cpp runs it with memory that fails).
assert report.index('    doc["p"] = part;') < report.index('    doc["m"] = false;\n') < solar_at
assert report.count('doc["m"] = ') == 2, report.count('doc["m"] = ')
# Between the check and the panel's day there is nothing but comment, and the two days are the last
# of the block, the charger's after the panel's: the block ends right after them, and the sensors
# follow.
between_them = report[check_at + len(give_up):panel_at]
assert all(line.lstrip().startswith('//') for line in between_them.split('\n') if line.strip()), between_them
once(report, '      appendPanelDayToDaily(doc, reportEpoch);\n      chargerDayHeldOver = !appendChargerDayToDaily(doc, second, up);\n'
             '    }\n\n    JsonArray sensors = doc["sensors"].to<JsonArray>();\n',
     'sendDailyReport()')
# Nothing is published, counted or started over before the check.
for later in ['    const bool safe = publishNote(DAILY_FILE, doc, syncNow, &sent);\n', '  gCurrentLoopI2cErrors = 0;\n',
              '  gSolarManager.resetModbusErrorStats();\n',
              '    publishNote(ALARM_FILE, doc, true);\n']:
    once(report, later, 'sendDailyReport()')
    assert report.index(later) > check_at, later
assert report.count('publishNote(') == 2, report.count('publishNote(')
# What pull request 328's suite looks for in this function (its daily_parts_test.cpp), the loop's
# first line aside: one list of alarms and one signal block in the whole sketch, the block's end
# followed by the sensors, and one place that publishes the report.
assert s.count('doc["alarms"].to<JsonArray>()') == 1 and s.count('doc["sig"].to<JsonObject>()') == 1
# (The other note in the reports' file is that of the charger's own log: tests/host/charger_watch.)
assert s.count('publishNote(DAILY_FILE, ') == 2 and function('sendChargerLog').count('publishNote(DAILY_FILE, ') == 1
assert report.index('\n    }\n\n    JsonArray sensors = doc["sensors"].to<JsonArray>();\n', alarms_at) > alarms_at
# The day's figures go in whole or not at all.
append = function('appendPanelDayToDaily')
once(append, '  if (day.seenSec == 0 || solar.isNull()) {\n    return;\n  }\n'
             '  if (!doc.overflowed()) {\n'
             '    JsonObject panel = solar["panel"].to<JsonObject>();\n'
             '    panelday::writeDay(day, gPanelWatch.alert(), gPanelWatch.darkSec(), panel);\n'
             '    if (gPanelWatch.turnTo(reportEpoch)) {\n'
             '      panelday::writeProfile(gPanelWatch.slots(), panel);\n'
             '    }\n'
             '    if (!doc.overflowed()) {\n      return;\n    }\n'
             '    solar.remove("panel");\n  }\n'
             '  gPanelDayHeldOver = true;\n', 'appendPanelDayToDaily()')
for call in ['  gSolarManager.resetDailyStats();\n', '  startBatteryDay();\n']:
    once(report, call, 'sendDailyReport()')
# The battery's day is started over there alone, and only pollBatteryVoltage() asks whether a
# reading is of it (daily_harness.cpp runs both).
# (In the sketch without its comments, of either kind.)
bare = '\n'.join(l for l in s.split('\n') if not l.lstrip().startswith(('//', '*', '/*')))
assert bare.count('startBatteryDay()') == 2, bare.count('startBatteryDay()')  # the definition, the call
assert bare.count('batteryReadSinceDayStart(') == 2, bare.count('batteryReadSinceDayStart(')
assert function('pollBatteryVoltage').count('batteryReadSinceDayStart(src)') == 1
assert bare.count('gBatteryDayFresh') == 5, bare.count('gBatteryDayFresh')  # its line, the day's start, 3 in the poll
assert bare.count('gBatteryData.voltageMin') == 3, bare.count('gBatteryData.voltageMin')  # the day's start, the report
assert bare.count('++gVinReadCount;') == 1 and function('readVinDividerVoltage').count('++gVinReadCount;') == 1
# The divider is measured only by readVinDividerVoltage(), which keeps the reading in gVinVoltage
# and counts it: a reading that the battery's day takes as new is always the one kept.
assert bare.count('measureVinDividerVoltage()') == 2, bare.count('measureVinDividerVoltage()')  # the definition, the call
assert function('readVinDividerVoltage').count('  gVinVoltage = measureVinDividerVoltage();\n  ++gVinReadCount;\n') == 1
# Every other write of gVinVoltage is a copy of what the reader returns (its three callers) or a 0
# (its line, and the config update's two, as the divider is turned on or off), which is never a
# source: a voltage that the battery takes from the divider is always a reading that was counted.
writes = re.findall(r'\bgVinVoltage = ([^;\n]*);', bare)
assert sorted(writes) == sorted(['0.0f'] * 3 + ['readVinDividerVoltage()'] * 3 + ['measureVinDividerVoltage()']), writes
_cfg = function('applyConfigUpdate')
_vin = _cfg[_cfg.index('  if (!doc["vinMonitor"].isNull()) {\n'):]
assert _vin[:_vin.index('\n  }\n')].count('gVinVoltage = 0.0f;') == 2, 'the config update\'s divider block'
# A report without a monitor in it is given up only when it has no solar block either, which ends
# the day of the charger's own watch all the same, and its first part is always made
# (daily_harness.cpp runs the function whole).
once(code_of(report), '  if (eligibleCount == 0 && !solarBlockInDailyReport()) {\n    gChargerWatch.finishDay();\n'
                      '    return;\n  }\n', 'sendDailyReport()')
once(report, '  while (monitorCursor < eligibleCount || part == 0) {\n', 'sendDailyReport()')
assert report.count('return;') == 2, report.count('return;')  # that, and a report given up for lack of memory
# A report that is given up says so (gDailyReportGivenUp), and every other call takes that back:
# first of all, before the return of a client that has nothing to report. loop() goes by it: a
# report that was given up moves nothing on (the time of the last report, its save to flash, the
# schedule), and its mark makes it due again DAILY_REPORT_RETRY_MS later and not at every pass,
# whatever the pass's own rules say by then, and in solar-only mode under that mode's conditions.
report_code = '\n'.join(line for line in report.split('\n') if not line.lstrip().startswith('//'))
assert report_code.startswith('static void sendDailyReport() {\n  const bool givenUpBefore = gDailyReportGivenUp;\n'
                              '  gDailyReportGivenUp = false;\n'), 'sendDailyReport() does not begin by taking the mark back'
assert len(re.findall(r'gDailyReportGivenUp\b', code)) == 8, len(re.findall(r'gDailyReportGivenUp\b', code))
assert code.count('gDailyReportGivenUp = true;') == 1 and report.count('gDailyReportGivenUp = true;') == 1
# Taken back where it is defined, at the start of every report, and by loop() after the last try.
assert code.count('gDailyReportGivenUp = false;') == 3 and report.count('gDailyReportGivenUp = false;') == 1
assert code.count('gDailyReportGivenUpMillis') == 3, code.count('gDailyReportGivenUpMillis')
# The count of the tries: defined, asked and counted up by a try that was not sent, asked
# against the limit, and set to nothing when the report is over.
assert code.count('gDailyReportTries') == 5, code.count('gDailyReportTries')
assert code.count('DAILY_REPORT_TRIES') == 2, code.count('DAILY_REPORT_TRIES')
due_block = ('    if (gDailyReportGivenUp) {\n'
             '      reportDue = (unsigned long)(millis() - gDailyReportGivenUpMillis) >= DAILY_REPORT_RETRY_MS &&\n'
             '                  (!isSolarOnlyActive() ||\n'
             '                   (currentEpoch() > 0.0 && gSolarOnlyStartupComplete && isSensorVoltageGateOpen()));\n'
             '    }\n'
             '\n'
             '    if (reportDue) {\n'
             '      sendChargerLogNews(true);\n'
             '      sendDailyReport();\n'
             '      finishPanelDay();\n'
             '      if (gDailyReportGivenUp) {\n'
             '        if (gDailyReportTries < 0xFF) {\n'
             '          ++gDailyReportTries;\n'
             '        }\n'
             '        if (gDailyReportTries >= DAILY_REPORT_TRIES && !isSolarOnlyActive()) {\n'
             '          gDailyReportGivenUp = false;\n'
             '          Serial.println(F("Daily report given up for today: out of memory"));\n'
             '          addSerialLog("Daily report given up for today: out of memory");\n'
             '        }\n'
             '      }\n'
             '      if (gDailyReportGivenUp) {\n'
             '        gDailyReportGivenUpMillis = millis();\n'
             '      } else {\n'
             '        gDailyReportTries = 0;\n'
             '        gSolarOnlyLastReportEpoch = currentEpoch();\n'
             '        if (isSolarOnlyActive()) {\n'
             '          saveSolarStateToFlash();\n'
             '        }\n'
             '        scheduleNextDailyReport();\n'
             '      }\n'
             '    }\n')
loop_code = '\n'.join(line for line in loop.split('\n') if not line.lstrip().startswith('//'))
once(code_of(loop), code_of(due_block), 'loop(): the report that is due')
assert code.count('sendDailyReport();') == 2, code.count('sendDailyReport();')  # the prototype and the one call
assert code.count('scheduleNextDailyReport();') == 5, code.count('scheduleNextDailyReport();')
assert loop.count('saveSolarStateToFlash();') == loop_code.count('saveSolarStateToFlash();')
# The block's function asks the same question first of all (its comment lines aside), and the
# question is asked nowhere else but in sendDailyReport(), three times: for a report with nothing in
# it, before the Notecard is asked for its UID (which a report without the block does not ask for),
# and where the charger's day ends; and for the notes of the charger's own log (sendChargerLogNews()).
# So the prototype, the definition and these five calls.
append_code = '\n'.join(line for line in function('appendSolarDataToDaily').split('\n') if not line.lstrip().startswith('//'))
assert append_code.startswith('static bool appendSolarDataToDaily(JsonDocument &doc) {\n  if (!solarBlockInDailyReport()) {\n    return false;\n  }\n'), \
    'appendSolarDataToDaily() does not begin with the question'
assert code.count('solarBlockInDailyReport()') == 7, code.count('solarBlockInDailyReport()')
assert code_of(report).count('solarBlockInDailyReport()') == 3, code_of(report).count('solarBlockInDailyReport()')
once(code_of(report), '  if (solarBlockInDailyReport() && !haveDeviceUid() && gNotecardAvailable) {\n    lookUpDeviceUid();\n  }\n'
                      '  const uint32_t reportEpoch = noteEpochMinute(currentEpoch());\n', 'sendDailyReport()')
assert code_of(report).count('lookUpDeviceUid()') == 1, code_of(report).count('lookUpDeviceUid()')
reads = re.findall(r'gConfig\.solarCharger\.includeInDailyReport(?! *=[^=])', code)
assert len(reads) == 1, ('the report flag is read in', len(reads), 'places')
once(function('solarBlockInDailyReport'), '  return gConfig.solarCharger.enabled && gConfig.solarCharger.includeInDailyReport;\n',
     'solarBlockInDailyReport()')
assert code.count('appendPanelDayToDaily(') == 3, code.count('appendPanelDayToDaily(')  # prototype, definition, call
# A monitor's entry that the document had no memory for is taken out again and not counted as
# sent; sendDailyReport() then tries it in a part of its own, and leaves it out when that has no
# memory either (daily_harness.cpp runs both whole).
monitor_code = '\n'.join(l for l in function('appendDailyMonitor').split('\n') if not l.lstrip().startswith('//'))
once(monitor_code, '  if (doc.overflowed() || measureJson(doc) > payloadLimit) {\n    if (!t.isNull()) {\n'
                   '      array.remove(array.size() - 1);\n    }\n    return false;\n  }\n\n'
                   '  state.lastDailySentValue = state.currentValue;\n  return true;\n}', 'appendDailyMonitor()')
assert monitor_code.count('return false;') == 2 and monitor_code.count('return true;') == 1
once(report_code, '        } else if (doc.overflowed()) {\n'
                  '          Serial.println(F("Daily report entry skipped; out of memory"));\n'
                  '          ++leftOutForMemory;\n          ++monitorCursor;\n        } else {\n', 'sendDailyReport()')
assert report_code.count('leftOutForMemory') == 4, report_code.count('leftOutForMemory')  # defined, counted, asked, told
# The report's last part asks the Notecard for the sync. Whether the Notecard took it, and so was
# asked, is kept at the one place that publishes a part, and looked at once, after the parts and before
# the report's end: when it did not, and has another part, the client asks for the sync by itself.
# The watchdog is kicked before that request and right after it, answered or not (Copilot's
# twenty-ninth review): the Notecard library waits up to 30 seconds for its answer, and the pass
# can then go on to safeSleep() with no other kick. Every kick of the report is dfuKickWatchdog(),
# which daily_harness.cpp traces (testSyncWhenTheLastIsLeftOut() runs the request slow).
once(report_code, '    bool syncNow = (monitorCursor >= eligibleCount);\n'
                  '    bool sent = false;\n'
                  '    const bool safe = publishNote(DAILY_FILE, doc, syncNow, &sent);\n'
                  '    if (part == 0) {\n      firstPartSafe = safe;\n    }\n'
                  '    queuedAny = queuedAny || safe;\n    sentAny = sentAny || sent;\n'
                  '    lastPartSynced = syncNow && sent;\n    ++part;\n  }\n', 'sendDailyReport()')
once(report_code, '  bool lastPartSynced = false;', 'sendDailyReport()')
assert report_code.count('lastPartSynced') == 3, report_code.count('lastPartSynced')  # defined, set, asked
sync_code = ('  if (sentAny && !lastPartSynced) {\n'
             '    dfuKickWatchdog();\n'
             '    J *syncReq = notecard.newRequest("hub.sync");\n'
             '    if (syncReq == nullptr || !notecard.sendRequest(syncReq)) {\n'
             '      Serial.println(F("Daily report: sync request failed; it goes with the Notecard\'s next sync"));\n'
             '    }\n'
             '    dfuKickWatchdog();\n'
             '  }\n')
once(report_code, sync_code, 'sendDailyReport()')
assert report_code.index('    lastPartSynced = syncNow && sent;\n') < report_code.index(sync_code) \
    < report_code.index('    publishNote(ALARM_FILE, doc, true);\n'), 'where the sync is asked for'
assert report_code.count('notecard.') == 2, report_code.count('notecard.')
assert report_code.count('dfuKickWatchdog();') == 2, report_code.count('dfuKickWatchdog();')
assert 'Watchdog.' not in report_code and 'WATCHDOG' not in report_code, 'a kick that the trace does not see'
# What is owed is told with the hours of its telling.
once(note, '  const panelday::Change owed = gPanelWatch.owedNow();\n'
           '  if (owed.event != panelday::EVENT_NONE && sendPanelAlarm(owed)) {\n    gPanelWatch.said();\n', 'notePanelPoll()')
assert code.count('gPanelWatch.owedNow()') == 1 and code.count('gPanelWatch.owed()') == 1
# Where the watch goes to flash: three places in notePanelPoll() (an event or the end of a long
# time without sun, the note made, the 6 hours), the day's end, before the restart into new
# firmware, and when a copy is given up unread or reads only after a daily report.
assert code.count('savePanelDay();') == 8, code.count('savePanelDay();')  # the prototype and seven calls
ready = function('panelDayReady')
assert ready.count('savePanelDay();') == 2, ready.count('savePanelDay();')
assert ready.index('  if (loadPanelDay()) {\n') < ready.index('      gPanelWatch.finishDay((uint32_t)millis());\n      savePanelDay();\n    }\n    return true;') \
    < ready.index('  ++gPanelDayLoadTries;\n'), 'the write of a copy that reads after a report'
assert ready.index('  if (gPanelDayLoadTries >= PANEL_DAY_LOAD_TRIES) {\n') < ready.index('    gPanelDayReady = true;\n    savePanelDay();') \
    < ready.index('  if (gPanelDayLoadTries == 1) {\n'), 'the write of a copy that is given up'
assert note.count('savePanelDay();') == 3, note.count('savePanelDay();')
once(note, '  const uint32_t readEpoch = panelEpochAgo((uint32_t)millis() - (uint32_t)data.lastReadMillis);\n'
           '  const uint32_t darkBefore = gPanelWatch.darkSec();\n'
           '  const panelday::Change change = gPanelWatch.addPoll((uint32_t)data.lastReadMillis, sample, readEpoch, loadAmps);\n',
     'notePanelPoll()')
# The clock goes to the watch in two places: the time of a poll's read, and the report's time
# that the half hours are turned to before the profile is written (the only call of each), which
# sendDailyReport() took (above), not a reading of the clock as the profile is made. (The charger's
# own alarms ask for the time of what they tell too, sendChargerAlarm(), the report for the second of
# its solar block, and the notes of the charger's own log for theirs, sendChargerLog(): those go to no
# watch.)
assert code.count('panelEpochAgo(') == 6, code.count('panelEpochAgo(')  # prototype, definition, the poll's, those three
for alone in ['sendChargerAlarm', 'sendChargerLog']:
    assert function(alone).count('panelEpochAgo(') == 1, alone
assert code.count('gPanelWatch.turnTo(') == 1 and code.count('writeProfile(') == 1 and code.count('gPanelWatch.slots()') == 1
assert code.count('gPanelWatch.addPoll(') == 1, code.count('gPanelWatch.addPoll(')
once(function('finishPanelDay'), '  gPanelWatch.finishDay((uint32_t)millis());\n  savePanelDay();\n', 'finishPanelDay()')
# The watch is told when the charger's polls stop or start over: in every pass of loop() that
# does not poll it, before the firmware update stops the reader (which a failed update starts
# again), where a config update starts the reader over, and where one sets the polls to another
# interval. Those are all the places that stop the reader: a new one stops the build here until
# someone has looked at it.
assert code.count('gPanelWatch.pollsStopped();') == 4, code.count('gPanelWatch.pollsStopped();')
assert code.count('gSolarManager.end();') == 3, code.count('gSolarManager.end();')
assert code.count('gSolarManager.begin(') == 3, code.count('gSolarManager.begin(')
# While it is polled, the reading that the reader took as it started goes to the watch at the
# same place: ahead of the poll's block, with nothing but that block's comment between the two.
# The charger's own watch gets it there too, and first (noteChargerStartRead()).
charger_first = '    noteChargerStartRead();\n'
stopped = ('  if (!gSolarManager.isEnabled()) {\n    gPanelWatch.pollsStopped();\n  } else {\n' + charger_first +
           '    notePanelStartRead();\n  }\n')
once(loop, stopped, 'loop()')
assert loop.index(stopped) < loop.index(solar_head), 'told after the poll'
between_the_two = loop[loop.index(stopped) + len(stopped):loop.index(solar_head)]
assert all(line.lstrip().startswith('//') for line in between_the_two.split('\n') if line.strip()), between_the_two
# ... lifted as loop() has it, with the charger's own watch left out (tests/host/charger_watch has
# that one): that code, with nothing but comments after it up to the poll's block.
parts.append('// What loop() does in every pass before it polls the charger, with the charger\'s own watch left out.\n'
             'static void passBeforePoll() {\n' + stopped.replace(charger_first, '') + '}\n')
dfu = function('enableDfuMode')
once(dfu, '  gPanelWatch.pollsStopped();\n', 'enableDfuMode()')
assert dfu.index('    savePanelDay();\n  }\n') < dfu.index('  gPanelWatch.pollsStopped();\n') < dfu.index('    gSolarManager.end();\n') \
    < dfu.index('      gSolarManager.begin(gConfig.solarCharger);\n'), 'enableDfuMode(): the watch is told before the reader stops'
# The config update's solar block, whole, as a function of its own (testConfigUpdate()).
first = '  if (!doc["solarCharger"].isNull()) {\n'
assert s.count(first) == 1, s.count(first)
block_at = s.index(first)
block = s[block_at:body_end(block_at)]
once(code_of(block), '      gSolarManager.end();\n      gPanelWatch.pollsStopped();\n'
                     '      if (gSolarManager.begin(gConfig.solarCharger)) {\n', 'the config update: the restart')
assert block.count('gSolarManager.end();') == 2 and block.count('gSolarManager.begin(') == 1, 'the config update\'s stops'
# There too, and nowhere else, the charger's own watch starts over (testChargerWatchStartsOver()).
for fresh in ['        gChargerWatch = charger::Watch();\n', '        gChargerRounds = charger::Rounds();\n',
              '        gChargerLog.reset();\n']:
    assert block.count(fresh) == 1 and code.count(fresh.strip()) == 1, fresh
# So do the battery's alarms by the charger's readings: which went out in the last hour, and the
# text of a critical battery (noteSolarAlert(), which tests/host/charger_watch runs).
for fresh in ['        gSolarAlarmSent = 0;\n', '        gSolarCriticalTold = false;\n']:
    assert block.count(fresh) == 1, fresh
assert block.index('        gChargerLog.reset();\n') < block.index('        gSolarAlarmSent = 0;\n') \
    < block.index('        gSolarCriticalTold = false;\n') < block.index('      gSolarManager.end();\n'), \
    'the config update: the battery alarms start over with the charger\'s watch'
# ... and where a config update sets the polls to another interval, without a stop of the reader.
block_code = '\n'.join(line for line in block.split('\n') if not line.lstrip().startswith('//'))
once(block_code, '      if (prevPoll != gConfig.solarCharger.pollIntervalSec) {\n        gSolarManager.forcePollSoon();\n'
                 '        gPanelWatch.pollsStopped();\n        dropPanelStartRead();\n      }\n', 'the config update: another interval')
assert block.count('dropPanelStartRead();') == 1, block.count('dropPanelStartRead();')
assert block.count('gPanelWatch.pollsStopped();') == 2, block.count('gPanelWatch.pollsStopped();')
# What the block calls to bring the new settings into range, as the sketch has it.
assert block.count('    sanitizeSolarConfig(gConfig.solarCharger);\n') == 1, 'the config update: sanitizeSolarConfig()'
parts.append(function('sanitizeSolarConfig') + '\n')
parts.append('// The solar block of the client\'s config update.\nstatic void solarConfigUpdate(JsonDocument &doc) {\n' + block + '\n}\n')
# With solar monitoring on, and the only save of the watch in it. When it comes, and what it
# writes, is for the harness to say, which runs the function whole (testFirmwareUpdate()).
once(dfu, '\n  if (gConfig.solarCharger.enabled) {\n    savePanelDay();\n  }\n', 'enableDfuMode()')
assert dfu.count('savePanelDay();') == 1, dfu.count('savePanelDay();')

# The solar reader (TankAlarm_Solar.cpp): what it makes of the four registers of a poll that read
# them all, so that the harness can give a poll as the charger's registers and the reader's own
# code decides which of its readings are the poll's own.
solar = open(repo + '/TankAlarm-112025-Common/src/TankAlarm_Solar.cpp', encoding='utf-8').read()
solar_h = open(repo + '/TankAlarm-112025-Common/src/TankAlarm_Solar.h', encoding='utf-8').read()
# What the harness's stand-in gives for isEnabled(), and that poll() makes none without it.
assert solar_h.count('  bool isEnabled() const { return _config.enabled && _initialized; }\n') == 1, 'SolarManager::isEnabled()'
assert solar.count('bool SolarManager::poll(unsigned long nowMillis) {\n  if (!_config.enabled || !_initialized) {\n    return false;') == 1, \
    'SolarManager::poll() and what it needs'
# When the reader polls: at the first call that is an interval after the last poll's, from which
# the next interval then counts. solarPollSpacingMs() in the sketch goes by this. (A poll that gets
# no answer goes on at a later call, SOLAR_LATE_REPLY_MS, 5 seconds, after that request or in the
# next pass, up to twice, and poll() says that there was one when it is over: timeSolarPoll() then
# times it.)
assert solar.count('  unsigned long intervalMs = (unsigned long)_config.pollIntervalSec * 1000UL;\n'
                   '  if (_pollTries == 0 && nowMillis - _lastPollMillis < intervalMs) {\n') == 1, 'SolarManager::poll() and its interval'
assert solar.count('  if (_pollTries == 0) {\n    _lastPollMillis = nowMillis;\n  }\n  return readRegisters();\n') == 1, \
    'SolarManager::poll() and its time'
# A pass ends with the power state's sleep, which solarPollSpacingMs() goes by, or with a shorter one
# while a poll waits for its next try.
once(loop, '  safeSleep(loopSleepMs());\n', 'loop()')
once(function('loopSleepMs'), '  const unsigned long sleepMs = getPowerStateSleepMs(gPowerState);\n'
     '  return gSolarManager.pollUnderWay() && sleepMs > SOLAR_LATE_REPLY_MS ? SOLAR_LATE_REPLY_MS : sleepMs;\n',
     'loopSleepMs()')
# What a read of the charger leaves (SolarManager::readRegisters()), which timeSolarPoll() and
# notePanelStartRead() go by: the time and the mark of a read that succeeded, the mark alone of
# one that failed. The reader reads in two places, as it starts and at a poll, and begin() reads
# only once its library has started.
solar_code = '\n'.join(line for line in solar.split('\n') if not line.lstrip().startswith('//'))
assert solar.count('  if (success) {\n    _data = nextData;\n    _data.communicationOk = true;\n'
                   '    _data.lastReadMillis = millis();\n') == 1, 'the time of a read that succeeded'
assert solar_code.count('    _data.lastPollOk = true;\n') == 1 and solar_code.count('    _data.lastPollOk = false;') == 1, 'lastPollOk'
assert solar_code.count('lastPollOk = ') == 2 and solar_code.count('lastReadMillis = ') == 1, 'who sets lastPollOk and lastReadMillis'
# ... and lastPollClean() and readExtra() alone read the mark there. noteChargerPoll(), which loop()
# calls between a poll, or a start's reading, and the panel's watch, goes by the first, and what it
# then reads (readExtra()) leaves the poll's data as they are: it looks at the mark and at nothing
# else of them.
once(solar_code, 'bool SolarManager::lastPollClean() const { return _data.lastPollOk && _pollTries == 0 && solarLineQuiet(); }\n',
     'the solar reader')
assert solar_code.count('  if (_data.lastPollOk) {\n    Serial.println(') == 1  # begin() says how its read went
assert solar_code.count('lastPollOk') == 5, solar_code.count('lastPollOk')
extra_at = solar_code.index('SolarManager::ExtraRead SolarManager::readExtra(uint16_t address, uint16_t *word, bool otherFunction) {\n')
extra_code = solar_code[extra_at:solar_code.index('\n}\n', extra_at)]
once(extra_code, '  if (!_initialized || !_data.lastPollOk || _pollTries != 0) {\n    return EXTRA_READ_NOT_ASKED;\n  }\n', 'readExtra()')
assert extra_code.count('_data') == 1, 'readExtra() touches the poll\'s data'
assert solar_code.count('    _data.firstReadMillis = _data.lastReadMillis;\n') == 1
assert solar_code.count('readRegisters()') == 4, solar_code.count('readRegisters()')  # two definitions (one a stub), two calls
assert solar_code.count('  } while (!readRegisters());\n') == 1 and solar_code.count('  return readRegisters();\n') == 1
# It leaves its data as they are, and says so, only while the poll has another try.
once(solar_code, '  if (!realtimeOk && _pollTries + 1 < maxTries) {\n    ++_pollTries;\n    return false;\n  }\n  _pollTries = 0;\n',
     'a try of a poll')
begin_at = solar.index('bool SolarManager::begin(const SolarConfig& config) {\n')
begin_text = solar[begin_at:solar.index('\nvoid SolarManager::end() {\n')]
assert begin_text.index('    _initialized = false;\n    return false;\n') < begin_text.index('  _initialized = true;\n') \
    < begin_text.index('  } while (!readRegisters());\n'), 'SolarManager::begin(): the read comes after the library has started'
assert begin_text.count('return false;') == 1, 'SolarManager::begin() fails in one place'
reader = []
for define in ['#define SS_SCALE_VOLTAGE_12V', '#define SS_SCALE_CURRENT_12V', '#define SS_SCALE_DIVISOR',
               '#define SOLAR_24V_SYSTEM_MIN_V', '#define SOLAR_DEFAULT_SLAVE_ID', '#define SOLAR_DEFAULT_BAUD_RATE',
               '#define BATTERY_VOLTAGE_CRITICAL', '#define BATTERY_VOLTAGE_LOW', '#define BATTERY_VOLTAGE_HIGH']:
    found = [line for line in solar_h.split('\n') if line.startswith(define + ' ')]
    assert len(found) == 1, (define, len(found))
    reader.append(found[0])
# The solar configuration as the harness's stand-in has it: every field, in the header's order.
config_at = solar_h.index('\nstruct SolarConfig {\n')
config_fields = re.findall(r'^  (\w+ \w+);', solar_h[config_at:solar_h.index('\n};\n', config_at)], re.M)
assert config_fields == ['bool enabled', 'uint8_t modbusSlaveId', 'uint16_t modbusBaudRate', 'uint16_t modbusTimeoutMs',
                         'uint16_t pollIntervalSec', 'float batteryLowVoltage', 'float batteryCriticalVoltage',
                         'float batteryHighVoltage', 'bool alertOnLowBattery', 'bool alertOnFault',
                         'bool alertOnCommFailure', 'bool includeInDailyReport'], config_fields
# What the stand-in's begin(), end(), setConfig() and forcePollSoon() do is the reader's.
assert code_of(solar).count('bool SolarManager::begin(const SolarConfig& config) {\n  if (!config.enabled) {\n'
                            '    _initialized = false;\n    return true;\n  }\n  setConfig(config);\n') == 1, \
    'SolarManager::begin()'
assert solar.count('void SolarManager::end() {\n  if (_initialized) {\n    ModbusRTUClient.end();\n    _initialized = false;\n  }\n}\n') == 1
assert solar.count('void SolarManager::setConfig(const SolarConfig& config) {\n  _config = config;\n}\n') == 1
assert solar_h.count('  void forcePollSoon() { _lastPollMillis = 0; }\n') == 1
assert solar_h.count('  const SolarConfig& getConfig() const { return _config; }\n') == 1
# The fields that the harness's stand-in for SolarData has, with their types.
for field in ['  float batteryVoltage;', '  float arrayVoltage;', '  float chargeCurrent;', '  float loadCurrent;',
              '  uint32_t lastReadMillis;', '  bool arrayVoltageRead;', '  bool chargeCurrentRead;',
              '  bool loadCurrentRead;', '  bool lastPollOk;',
              '  uint8_t systemNominalV;']:
    assert len([line for line in solar_h.split('\n') if line.startswith(field)]) == 1, field
for name in ['scaleVoltage', 'scaleCurrent']:
    head = 'float SolarManager::' + name + '(uint16_t raw) const {\n'
    assert solar.count(head) == 1, name
    i = solar.index(head)
    reader.append('static float ' + name + '(uint16_t raw) {\n' + solar[i + len(head):solar.index('\n}\n', i) + 3])
first = '    float battV = scaleVoltage(realtimeRegs[0]);\n'
last = '  } else {\n    sSolarLastReadImplausible = false;'
assert solar.count(first) == 1 and solar.count(last) == 1, 'the reader\'s block after its register reads'
block = solar[solar.index(first):solar.index(last)]
# readRegisters() works on a copy of its data, and takes it up only for a poll that succeeded.
assert solar.count('  SolarData nextData = _data;\n') == 1 and solar.count('  if (success) {\n    _data = nextData;\n') == 1
assert solar.index('  SolarData nextData = _data;\n') < solar.index(first) < solar.index('  if (success) {\n    _data = nextData;\n')
reader.append('// What SolarManager::readRegisters() makes of the four registers of a poll that read them all.\n'
              '// False when it rejects the poll.\n'
              'static bool readerTakes(const uint16_t realtimeRegs[4], SolarData &nextData) {\n'
              '  bool success = true;\n  {\n' + block + '  }\n  return success;\n}\n')

# The clock (currentEpoch()) across the wrap of millis(): its globals and its functions go into a
# namespace of their own with the Opta's 32-bit "long", beside client_harness.cpp's stand-ins there
# for millis() and the Notecard (testClockPastTheWrap()). The time since the sync is set to
# nothing by a sync, added to by keepClock() alone, and read by currentEpoch() and
# ensureTimeSync(), which look first: nothing else of the sketch touches it.
clock_globals = between('static unsigned long gLastConfigCheckMillis = 0;\n', 'static double gLastSyncedEpoch = 0.0;')
for line in ['static unsigned long gClockLookMillis = 0;\n', 'static uint64_t gSinceSyncMs = 0;\n',
             'static uint32_t gRunLookMillis = 0;\n', 'static uint64_t gRunMs = 0;\n']:
    once(clock_globals, line, 'the clock\'s globals')
assert code.count('gSinceSyncMs') == 5, code.count('gSinceSyncMs')  # defined, a sync, keepClock(), two reads
assert code.count('gClockLookMillis') == 4, code.count('gClockLookMillis')  # defined, a sync, two in keepClock()
assert code.count('gLastSyncedEpoch = ') == 2, code.count('gLastSyncedEpoch = ')  # defined, a sync
once(function('syncTimeFromNotecard'), '    gLastSyncedEpoch = time;\n    gClockLookMillis = millis();\n'
                                       '    gSinceSyncMs = 0;\n', 'syncTimeFromNotecard()')
assert function('keepClock').count('gSinceSyncMs') == 1 and function('keepClock').count('gClockLookMillis') == 2
# How long the client has run (runMillis()) is counted on by the same looks, and by its own where it
# is asked for: for the charger's alarms, its own log and the daily report. Nothing else touches it, a sync
# neither: defined, added to and returned; defined and twice in the look.
once(function('keepClock'), '  runMillis();\n', 'keepClock()')
assert code.count('gRunMs') == 3 and function('runMillis').count('gRunMs') == 2, code.count('gRunMs')
assert code.count('gRunLookMillis') == 3 and function('runMillis').count('gRunLookMillis') == 2, code.count('gRunLookMillis')
# The definition, the look, the alarm, the report, and the charger's own log: as it is read, and its notes.
assert code.count('runMillis()') == 6, code.count('runMillis()')
for name in ['currentEpoch', 'ensureTimeSync']:
    body = '\n'.join(l for l in function(name).split('\n') if not l.lstrip().startswith('//'))
    assert body.count('keepClock();') == 1 and body.index('keepClock();') < body.index('gSinceSyncMs'), name
# keepClock() is called there, in loop(), and nowhere else: the prototype, the definition, three calls.
assert code.count('keepClock()') == 5, code.count('keepClock()')
# loop() looks at the clock first of all in every pass, in every power state: right after it takes
# the time, before anything that can end the pass.
loop_code = '\n'.join(line for line in function('loop').split('\n') if not line.lstrip().startswith('//'))
once(loop_code, '  unsigned long now = millis();\n  keepClock();\n', 'loop()')
look_head = loop_code[:loop_code.index('  keepClock();\n')]
for word in ['return', 'gPowerState', 'ensureTimeSync', 'currentEpoch']:
    assert word not in look_head, (word, 'in loop() before its look at the clock')
parts.append('// The clock, in a namespace of its own (client_harness.cpp, testClockPastTheWrap()).\n'
             'namespace clockcase {\n#define long int\n' + clock_globals + '\n'
             + function('syncTimeFromNotecard') + '\n' + function('runMillis') + '\n' + function('keepClock') + '\n'
             + function('currentEpoch') + '\n'
             + function('ensureTimeSync') + '\n'
             + '// What loop() does first in every pass (above).\nstatic void loopLook() {\n  keepClock();\n}\n'
             + '#undef long\n}  // namespace clockcase\n')

open(out_path, 'w', encoding='utf-8').write('\n'.join(reader + parts))
print('lifted', len(parts), 'parts of the sketch and', len(reader), 'of the solar reader')
