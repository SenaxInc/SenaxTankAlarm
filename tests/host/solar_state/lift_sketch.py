#!/usr/bin/env python3
"""Lifts the client sketch's own solar state code into a file that a PC compiler can take.

    lift_sketch.py <client sketch .ino> <output file>

solar_state_sketch_test.cpp includes the output, so that the test runs the lines the firmware
runs: the state's file name, the solar-only variables, the functions that load and save the
state, the places in setup(), loop(), the configuration handler and updatePowerState() that use
them, and what a start does first for the files that are saved through a .tmp
(recoverOrphanedTmpFiles(), with the firmware marker's file name, which its list uses). A piece
inside a larger function is lifted from its first line to its closing brace and wrapped in a
function of its own.

loop()'s lines from the daily report to the sunset check are one piece, which runs from the
first block to the closing brace of the second with every line between them: what the report
saves depends on which of the two comes first, so the test takes their order from the sketch
too. The two functions that set the time of the next scheduled report come with it.

Every piece must be found exactly once. If the sketch changes so that one is not, this stops with
the piece's name, and the lists below are what to bring up to date. A lifted piece that begins to
use something else of the sketch needs a stand-in for it in solar_state_sketch_test.cpp.
"""
import re
import sys

# Variables, as the sketch declares and first sets them.
GLOBALS = [
    'gVinVoltage',
    'gSolarOnlyStartupComplete',
    'gSolarOnlySensorsReady',
    'gSolarOnlySunsetActive',
    'gSolarOnlySunsetStart',
    'gSolarOnlyLastVin',
    'gSolarOnlyLastReportEpoch',
    'gSolarOnlyBootCount',
    'gSolarOnlyBatteryFailed',
    'gSolarOnlyBatFailCount',
    'gSolarOnlyBatFailLastIncrMillis',
    'gSolarOnlyStateSaved',
    'gSolarStateOnFlash',
    'gSolarStateOnFlashKnown',
    'gPowerState',
    'gNextDailyReportEpoch',
    'gNotecardAvailable',
    # loop()'s report lines: a daily report that was not sent for lack of memory.
    'gDailyReportGivenUp',
    'gDailyReportGivenUpMillis',
    'gDailyReportTries',
]

# Whole functions, by name.
FUNCTIONS = [
    'recoverOrphanedTmpFiles',
    'isSolarOnlyActive',
    'readSolarStateFile',
    'loadSolarStateFromFlash',
    'takeStoredSolarCounters',
    'saveSolarStateToFlash',
    'isSensorVoltageGateOpen',
    'checkSolarOnlySunsetProtocol',
    'scheduleNextDailyReport',
    'updateDailyScheduleIfNeeded',
]

# Pieces of larger functions: (the wrapper's first line, the wrapper's last lines, the text the
# piece begins with, whether the "else" parts that follow its closing brace belong to it, and,
# for a piece that runs on to a later block of the same function, the text that block begins
# with: the piece then ends at that block's closing brace and holds every line between the two).
BLOCKS = [
    # setup(): a start in solar-only mode.
    ('static void liftedStartBlock() {', '}',
     'if (isSolarOnlyActive()) {\n    loadSolarStateFromFlash();', True, None),
    # loop(): is the daily report due, by the solar-only rule?
    ('static bool liftedReportDueBlock() {\n  bool reportDue = false;', '  return reportDue;\n}',
     'if (isSolarOnlyActive()) {\n      // Opportunistic reporting', False, None),
    # loop(): the daily report when it is due, then the sunset check, in loop()'s own order.
    ('static void liftedReportAndSunsetBlock(unsigned long now) {', '}',
     'if (gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {\n    ensureTimeSync();', False,
     'if (isSolarOnlyActive() && gSolarOnlyStartupComplete) {\n    checkSolarOnlySunsetProtocol(now);'),
    # applyConfigUpdate(): solar-only switched on or off while the client runs.
    ('static void liftedSolarOnlySwitchedBlock(bool wasEnabled) {', '}',
     'if (gConfig.solarOnlyConfig.enabled && !wasEnabled) {', True, None),
    # updatePowerState(): the battery-failure fallback.
    ('static void liftedBatteryFallbackBlock(float voltage) {', '}',
     'if (gConfig.solarOnlyConfig.batteryFailureFallback && !gConfig.solarOnlyConfig.enabled) {',
     False, None),
]


def fail(what):
    sys.stderr.write('lift_sketch.py: ' + what + '\n'
                     'The solar_state host tests copy this piece out of the client sketch. If it was '
                     'renamed, moved or reworded there, bring the lists at the top of '
                     'tests/host/solar_state/lift_sketch.py up to date.\n')
    sys.exit(1)


def braces(text, start, stop):
    """The braces of text[start:stop], each as (its index, the brace), in their order. Braces in
    strings, character constants and comments do not count."""
    i = start
    while i < stop:
        c = text[i]
        two = text[i:i + 2]
        if two == '//':
            i = text.find('\n', i)
            if i < 0:
                break
        elif two == '/*':
            i = text.find('*/', i + 2)
            if i < 0:
                break
            i += 2
        elif c == '"' or c == "'":
            i += 1
            while i < stop and text[i] != c:
                i += 2 if text[i] == '\\' else 1
            i += 1
        else:
            if c == '{' or c == '}':
                yield i, c
            i += 1


def after_brace(text, start):
    """text[start] is '{': returns the index after the '}' that closes it."""
    assert text[start] == '{'
    depth = 0
    for i, c in braces(text, start, len(text)):
        depth += 1 if c == '{' else -1
        if depth == 0:
            return i + 1
    fail('a brace opened at character %d is not closed' % start)


def same_block(text, start, stop):
    """Whether text[start:stop] neither leaves the block it begins in nor ends inside another:
    what stands at start and what stands at stop are then lines of one block."""
    depth = 0
    for _, c in braces(text, start, stop):
        depth += 1 if c == '{' else -1
        if depth < 0:
            return False
    return depth == 0


def only(text, pattern, name, flags=re.M):
    found = list(re.finditer(pattern, text, flags))
    if len(found) != 1:
        fail('%s: found %d times, not once' % (name, len(found)))
    return found[0]


def line_of(text, index):
    return text.count('\n', 0, index) + 1


def main():
    if len(sys.argv) != 3:
        fail('usage: lift_sketch.py <client sketch .ino> <output file>')
    sketch_path, out_path = sys.argv[1], sys.argv[2]
    with open(sketch_path, encoding='utf-8') as f:
        text = f.read()
    sketch_name = sketch_path.replace('\\', '/').split('/')[-1]
    out = ['// Lifted from %s by lift_sketch.py. Not to be edited: change the sketch.' % sketch_name]

    def piece(index, body):
        # Compiler messages for the lifted lines then name the sketch's own lines.
        out.append('#line %d "%s"\n%s' % (line_of(text, index), sketch_name, body))

    # The mount's name and the state file's, with the sketch's compile-time check of the two.
    found = only(text, r'^[ \t]*#define POSIX_FS_PREFIX "[^"\n]*"[ \t]*$', 'POSIX_FS_PREFIX')
    piece(found.start(), found.group(0).strip())
    found = only(text, r'^#if defined\(POSIX_FILE_IO_AVAILABLE\)\n[ \t]*#define SOLAR_STATE_FILE\b.*?^#endif[^\n]*$',
                 'SOLAR_STATE_FILE', re.M | re.S)
    piece(found.start(), found.group(0))
    found = only(text, r'^#ifndef SOLAR_BAT_FAIL_DECAY_MS\n.*?^#endif[^\n]*$', 'SOLAR_BAT_FAIL_DECAY_MS',
                 re.M | re.S)
    piece(found.start(), found.group(0))
    # Another file on the start's list of files to recover: the lifted list names it.
    found = only(text, r'^#ifndef FIRMWARE_MARKER_FILE\n#define FIRMWARE_MARKER_FILE "[^"\n]*"[ \t]*\n#endif[^\n]*$',
                 'FIRMWARE_MARKER_FILE')
    piece(found.start(), found.group(0))
    found = only(text, r'^enum PowerState\b[^{;]*\{[^}]*\};', 'enum PowerState')
    piece(found.start(), found.group(0))
    # The retry of a daily report that was not sent: loop()'s report lines use both.
    for name in ('DAILY_REPORT_RETRY_MS', 'DAILY_REPORT_TRIES'):
        found = only(text, r'^#define %s [^\n]*$' % name, name)
        piece(found.start(), found.group(0))

    resets = []
    for name in GLOBALS:
        found = only(text, r'^static ([A-Za-z_][\w:]*(?: [A-Za-z_][\w:]*)*) (%s)(?: = ([^;\n]+))?;' % name,
                     'the variable ' + name)
        piece(found.start(), found.group(0))
        first = found.group(3) if found.group(3) is not None else found.group(1) + '()'
        resets.append('  %s = %s;' % (name, first))
    # A restart of the client, for the test: every lifted variable as the sketch first sets it.
    out.append('static void liftedRestartRam() {\n' + '\n'.join(resets) + '\n}')

    bodies = []
    for name in FUNCTIONS:
        found = only(text, r'^static [^\n;{}()]*\b%s\([^;{}]*\)\s*\{' % name, 'the function ' + name)
        end = after_brace(text, found.end() - 1)
        if text[end - 2:end] != '\n}':
            fail('the function %s does not end with a brace at the start of a line' % name)
        out.append(text[found.start():found.end() - 1].strip() + ';')
        bodies.append((found.start(), text[found.start():end]))
    for index, body in bodies:
        piece(index, body)

    for first, last, begins, with_else, through in BLOCKS:
        at = text.find(begins)
        if at < 0 or text.find(begins, at + 1) >= 0:
            fail('the piece that begins "%s": found %d times, not once'
                 % (begins.split('\n')[0], text.count(begins)))
        end = after_brace(text, text.index('{', at))
        while with_else:
            more = re.compile(r'\s*else\b[^{;]*\{').match(text, end)
            if more is None:
                break
            end = after_brace(text, more.end() - 1)
        if through is not None:
            # The piece runs on to a later block. That block must follow the first one in the
            # same block of the sketch, so that the lines between the two are whole statements.
            ends = 'the piece that begins "%s" runs on to the block that begins "%s": ' % (
                begins.split('\n')[0], through.split('\n')[0])
            if text.count(through) != 1:
                fail(ends + 'that block was found %d times, not once' % text.count(through))
            to = text.find(through, end)
            if to < 0:
                fail(ends + 'that block no longer comes after the first one in the sketch. The '
                     'tests take the order of the two from the sketch '
                     '(liftedReportAndSunsetBlock() in solar_state_sketch_test.cpp), and their '
                     'counts of saves go with it')
            if not same_block(text, end, to):
                fail(ends + 'the two are no longer lines of the same block of the sketch')
            end = after_brace(text, text.index('{', to))
        out.append(first)
        piece(at, text[at:end])
        out.append(last)

    with open(out_path, 'w', encoding='utf-8') as f:
        f.write('\n'.join(out) + '\n')


main()
