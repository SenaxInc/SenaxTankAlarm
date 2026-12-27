#!/usr/bin/env python3
"""Lifts sendDailyReport() whole out of the client sketch, with what it calls, for daily_harness.cpp.

    daily_extract.py <repo> <out types file> <out code file>

Types and globals go to the first file, functions to the second, so that the harness can put
its stand-ins between the two. Every marker must be found exactly once.
"""
import functools, os, re, sys
# The reading of what is code (../tools/lift_from_sketch.py).
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, 'tools'))
from lift_from_sketch import code_in_place
repo, types_path, code_path = sys.argv[1], sys.argv[2], sys.argv[3]
s = open(repo + '/TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino', encoding='utf-8').read()
common = open(repo + '/TankAlarm-112025-Common/src/TankAlarm_Common.h', encoding='utf-8').read()
config = open(repo + '/TankAlarm-112025-Common/src/TankAlarm_Config.h', encoding='utf-8').read()
solar = open(repo + '/TankAlarm-112025-Common/src/TankAlarm_Solar.cpp', encoding='utf-8').read()

@functools.lru_cache(maxsize=None)
def as_code(text):
    # `text` as GCC reads it, the same length: its comments, literals and dead #if branches blanked
    # (code_in_place() of ../tools/lift_from_sketch.py). A brace in one of them counts for nothing
    # where the end of a function or a block is looked for, and no function is found in one.
    return code_in_place(text)

def body_end(text, start):
    code = as_code(text)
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
    return s[start:body_end(s, start)] + '\n'

def line(prefix, text=None):
    text = s if text is None else text
    found = [l for l in text.split('\n') if l.startswith(prefix)]
    assert len(found) == 1, (prefix, len(found))
    return found[0] + '\n'

def enum(name):
    head = '\nenum ' + name + ' : uint8_t {\n'
    assert s.count(head) == 1, name
    i = s.index(head) + 1
    return s[i:s.index('\n};\n', i) + 4]

def struct(name):
    head = '\nstruct ' + name + ' {\n'
    assert s.count(head) == 1, name
    i = s.index(head) + 1
    return s[i:s.index('\n};\n', i) + 4]

def between(first, last):
    assert s.count(first) == 1, (first[:60], s.count(first))
    i = s.index(first)
    assert s.count('\n' + last) == 1, (last[:60], s.count('\n' + last))
    j = s.index('\n' + last, i) + 1
    return s[i:s.index('\n', j)] + '\n'

types = []
types.append(line('#define FIRMWARE_VERSION ', common))
types.append(line('#define NOTEFILE_SCHEMA_VERSION ', common))
types.append(line('#define I2C_ERROR_ALERT_THRESHOLD ', config))
for d in ['#define MAX_MONITORS ', '#define MAX_ALARMS_PER_HOUR ', '#define POWER_NORMAL_SLEEP_MS ', '#define POWER_ECO_SLEEP_MS ',
          '#define POWER_LOW_SLEEP_MS ', '#define POWER_CRITICAL_SLEEP_MS ']:
    types.append(line(d))
for e in ['PowerState', 'ObjectType', 'FluidType']:
    types.append(enum(e))
# The monitor's configuration, the client's, the monitor's state, gConfig and gMonitorState.
types.append(between('enum SensorInterface : uint8_t {\n', 'static MonitorRuntime gMonitorState[MAX_MONITORS];'))
for g in ['static SolarManager gSolarManager;', 'static BatteryData gBatteryData;', 'static float gVinVoltage = ',
          'static uint32_t gBatteryDayMpptRead = ', 'static uint32_t gBatteryDayVinRead = ',
          'static bool gBatteryDayFresh = ', 'static uint32_t gVinReadCount = ',
          'static double gSolarOnlyLastReportEpoch = ', 'static PowerState gPowerState = ',
          'static float gEffectiveBatteryVoltage = ', 'static const char *gEffectiveVoltageSource = ',
          'static unsigned long gPowerStateChangeMillis = ', 'static notecardlink::Watch gNotecardLink;',
          'uint32_t gCurrentLoopI2cErrors = ', 'uint32_t gI2cBusRecoveryCount = ', 'uint32_t gCurrentLoopReadsOk = ',
          'uint32_t gCurrentLoopOverRange = ', 'static const size_t DAILY_NOTE_PAYLOAD_LIMIT = ',
          'static double gNextDailyReportEpoch = ', 'static bool gSolarOnlyStartupComplete = ',
          'static bool gNotecardAvailable = ', 'static unsigned long gLastVinPollMillis = ']:
    types.append(line(g))
types.append(struct('SignalReading'))
types.append(enum('ClFaultReason'))
types.append(function('clFaultReasonString'))
types.append(line('uint8_t  gLastClFaultReason = '))
# The panel's watch's globals, and the charger's.
types.append(between('#ifndef PANEL_DAY_FILE\n', 'static uint8_t gDailyReportTries = '))
types.append(line('static charger::Watch gChargerWatch;'))
# The mark of the client's run, its number and how long it has run, which the charger's part of the
# report says.
for g in ['static uint32_t gChargerRun = ', 'static uint32_t gChargerRunNumber = ', 'static uint32_t gRunLookMillis = ',
          'static uint64_t gRunMs = ']:
    types.append(line(g))

code = []
protos = ('static void timeSolarPoll();\nstatic void notePanelStartRead();\nstatic void dropPanelStartRead();\n'
          'static uint32_t panelEpochAgo(uint32_t agoMs);\n'
          'static void notePanelPoll();\nstatic bool sendPanelAlarm(const panelday::Change &change);\n'
          'static bool solarBlockInDailyReport();\n'
          'static void appendPanelDayToDaily(JsonDocument &doc, uint32_t reportEpoch);\n'
          'static void finishPanelDay();\n'
          'static bool loadPanelDay();\nstatic bool panelDayReady();\nstatic bool savePanelDay();\n')
assert s.count('\n' + protos) == 1, 'the prototypes of the panel functions'
code.append(protos)
for proto in ['static void sendDailyReport();\n',
              'static bool appendDailyMonitor(JsonDocument &doc, JsonArray &array, uint8_t monitorIndex, size_t payloadLimit);\n',
              'static bool appendSolarDataToDaily(JsonDocument &doc);\n', 'static bool appendBatteryDataToDaily(JsonDocument &doc);\n',
              'static bool pollBatteryVoltage(BatteryData &data, const BatteryConfig &cfg);\n',
              'static bool lookUpDeviceUid();\n', 'static bool haveDeviceUid();\n',
              'static float getEffectiveBatteryVoltage();\n', 'static const char* getPowerStateDescription(PowerState state);\n',
              'static unsigned long getPowerStateSleepMs(PowerState state);\n']:
    assert s.count('\n' + proto) == 1, proto
    code.append(proto)
code.append('static void buildSensorObject(JsonObject o, uint8_t idx);\n')
for name in ['lookUpDeviceUid', 'haveDeviceUid', 'noteEpochMinute', 'getPowerStateSleepMs', 'solarPollSpacingMs', 'timeSolarPoll', 'panelPollSpacingMs',
             'notePanelStartRead', 'dropPanelStartRead', 'panelEpochAgo', 'notePanelPoll', 'sendPanelAlarm',
             'appendPanelDayToDaily', 'finishPanelDay', 'loadPanelDay', 'panelDayReady', 'savePanelDay',
             'measureVinDividerVoltage', 'readVinDividerVoltage', 'startBatteryDay', 'batteryReadSinceDayStart',
             'getEffectiveBatteryVoltage', 'pollBatteryVoltage', 'appendBatteryDataToDaily', 'solarBlockInDailyReport',
             'runMillis', 'chargerRunNumber', 'chargerRun', 'noteChargerRun', 'appendChargerDayToDaily', 'appendSolarDataToDaily', 'getPowerStateDescription', 'buildSensorObject', 'appendDailyMonitor',
             'sendDailyReport']:
    code.append(function(name))

# The real publishNote() stamps the schema and the firmware version into the note first: the
# harness's stand-in does the same.
pub = function('publishNote')
assert pub.count('  doc["_sv"] = NOTEFILE_SCHEMA_VERSION;\n  doc["fv"] = FIRMWARE_VERSION;\n') == 1

# The sizes of what a note goes through (testLargestFirstPartFits()): publishNote()'s own buffer,
# which a longer note leaves for memory from the heap, and the Opta's line in which
# flushBufferedNotes() reads back a note that waited in the note buffer, which skips a longer
# line. The line holds the file's name, the sync's flag and the note, with a tab after each of
# the first two and the line's end after the note (bufferNoteForRetry(), which can end the line
# before it first).
size = re.findall(r'\n  static char staticBuf\[(\d+)\];\n', pub)
assert len(size) == 1, "publishNote()'s buffer"
assert pub.count('\n  if (needed >= sizeof(staticBuf)) {\n') == 1
types.append('#define PUBLISH_NOTE_BUFFER ' + size[0] + '\n')
types.append(line('#define NOTE_REPLAY_LINE_MAX '))
flush = function('flushBufferedNotes')
assert flush.count('\n    char lineBuffer[NOTE_REPLAY_LINE_MAX];') == 1
# (since PR 339 the loop reads through readNoteBufferLine(), which is fgets() of the same size)
assert flush.count('\n    while (readNoteBufferLine(lineBuffer, sizeof(lineBuffer), src) != nullptr) {\n') == 1
assert function('readNoteBufferLine').count('fgets(line, (int)lineSize, src)') == 1
assert flush.count("\n      if (len == sizeof(lineBuffer) - 1 && lineBuffer[len - 1] != '\\n') {\n") == 1
put = function('bufferNoteForRetry')
assert put.count('fprintf(file, "%s%s\\t%c%s\\t%s\\n", gNoteBufferEndsWhole ? "" : "\\n", fileName,\n'
                 '                                 syncNow ? \'1\' : \'0\', mark, payload)') == 1
# (`mark` is one more character after the flag in a note whose sender asked the buffer to keep it
# before others, which no part of a daily report does: the report's publishNote() has no `keep`.)
assert put.count("\n    const char mark[2] = {keep ? NOTE_BUFFER_KEEP_MARK : '\\0', '\\0'};\n") == 1
assert function('sendDailyReport').count('publishNote(DAILY_FILE, doc, syncNow, &sent);') == 1

# The room of the reader's last Modbus error, which it copies from the library's text.
room = re.findall(r'\nstatic char\s+sSolarLastModbusError\[(\d+)\] = \{0\};\n', solar)
assert len(room) == 1, "the reader's last error"
types.append('#define SOLAR_ERROR_TEXT_ROOM ' + room[0] + '\n')

# loop(): what it does when the daily report is due, whole.
loop = function('loop')
# From the rule for a report that was given up (its mark makes it due, whatever `reportDue` says)
# to the end of the block of a report that is due: the rule is found by its code alone, so that its
# comment can be worded anew.
first = '    if (gDailyReportGivenUp) {\n      reportDue = '
block = '\n    if (reportDue) {\n'
assert loop.count(first) == 1 and loop.count(block) == 1
i = loop.index(first)
j = loop.index(block, i) + 1
due = loop[i:body_end(loop, j)] + '\n'
# The mark three times: in its rule, where a try that failed is counted, and where the try is left
# for the next one.
assert due.count('if (reportDue) {') == 1 and due.count('if (gDailyReportGivenUp) {') == 3
assert due.count('gDailyReportTries >= DAILY_REPORT_TRIES && !isSolarOnlyActive()') == 1
assert due.count('gDailyReportTries') == 4, due.count('gDailyReportTries')
assert 'sendDailyReport();' in due and 'finishPanelDay();' in due
assert 'scheduleNextDailyReport();' in due and 'saveSolarStateToFlash();' in due
# With the Opta's 32-bit clock ("long" is 32 bits there): the comparison of millis() with the time
# of the last try must come out as it does on the client when millis() has wrapped.
code.append('#define long int\nstatic void reportPass(bool reportDue) {\n' + due + '}\n#undef long\n')

# ... and the same with the rules by which a report is due before it: loop()'s whole block from
# `bool reportDue` to the end of the report. The fallback's own clock is a static of loop(): it
# becomes a global here, so that a test can start it over.
first = '    bool reportDue = false;\n    if (isSolarOnlyActive()) {\n'
assert loop.count(first) == 1
i = loop.index(first)
assert i < j
whole = loop[i:body_end(loop, j)] + '\n'
fallback = '        static unsigned long lastFallbackReportMillis = 0;\n'
assert whole.count(fallback) == 1
whole = whole.replace(fallback, '')
assert whole.count('lastFallbackReportMillis') == 4, whole.count('lastFallbackReportMillis')
# With #343 the solar-only rule asks solarstate::hoursSinceReport() how long ago the last report
# went, which names the report's time once where the old rule named it twice.
since = 'solarstate::hoursSinceReport(nowEpoch, gSolarOnlyLastReportEpoch)'
assert whole.count('gNextDailyReportEpoch') == 4
assert whole.count('gSolarOnlyLastReportEpoch') == (2 if since in whole else 3)
# The mode's conditions twice: in the mode's own rule, and in the rule of a report given up.
assert whole.count('currentEpoch() > 0.0 && gSolarOnlyStartupComplete && isSensorVoltageGateOpen()') == 1
assert whole.count('nowEpoch > 0.0 && gSolarOnlyStartupComplete && isSensorVoltageGateOpen()') == 1
assert whole.count('isSensorVoltageGateOpen()') == 2 and whole.count('gSolarOnlyStartupComplete') == 2
assert whole.endswith(due)
code.append('#define long int\nstatic unsigned long lastFallbackReportMillis = 0;\nstatic void duePass() {\n' + whole
            + '}\n#undef long\n')

# The schedule's own function, under another name: the harness's stand-in counts the calls and
# then calls this.
sched = function('scheduleNextDailyReport')
head = 'static void scheduleNextDailyReport() {\n'
assert sched.startswith(head)
code.append('static void scheduleNextDailyReportLifted() {\n' + sched[len(head):])

# The solar reader's reset of its day (the Opta branch of TankAlarm_Solar.cpp).
head = 'void SolarManager::resetDailyStats() {\n'
assert solar.count(head) == 1
i = solar.index(head)
code.append(solar[i:body_end(solar, i)] + '\n')

# The solar reader's lowest and highest battery voltage of the day, as a read that succeeded keeps
# them (SolarManager::readRegisters()): the harness's poll() runs it.
first = '  if (success) {\n    if (!nextData.dailyStatsSeeded) {\n'
assert solar.count(first) == 1, 'the reader\'s daily range'
i = solar.index(first)
block = solar[i:solar.index('\n\n  // Track no-charge alert ', i) + 1]
assert not any(l.startswith('#') for l in block.split('\n')), 'a directive in the reader\'s daily range'
head = 'bool SolarManager::readRegisters() {\n'
assert solar.count(head) == 1
rr = solar.index(head)
# In readRegisters(), on its copy of the data, before the copy is taken up for a poll that
# succeeded, and under no #if of the function's.
assert solar.index('  SolarData nextData = _data;\n', rr) < i < solar.index('  if (success) {\n    _data = nextData;\n', rr)
assert len(re.findall(r'\n\s*#if', solar[rr:i])) == len(re.findall(r'\n\s*#endif', solar[rr:i])), 'an #if around the reader\'s daily range'
code.append('static void readerKeepsDailyRange(SolarData &nextData) {\n  const bool success = true;\n' + block + '}\n')
# ... the one place that seeds it, and resetDailyStats(), which starts it over: nothing else sets it.
assert solar.count('dailyStatsSeeded') == 3, solar.count('dailyStatsSeeded')

# The config update's block for the Vin divider, whole, as a function of its own: the battery's
# day runs it (testBatteryDayAfterReport()).
first = '  if (!doc["vinMonitor"].isNull()) {\n'
assert s.count(first) == 1, s.count(first)
at = s.index(first)
vin = s[at:body_end(s, at)]
assert vin.count('gVinVoltage = 0.0f;') == 2 and vin.count('gVinVoltage') == 2, 'the config update\'s divider block'
code.append('static void vinConfigUpdate(const JsonDocument &doc) {\n' + vin + '\n}\n')

# Whether the client awaits its configuration (Copilot's twenty-third review), and what goes by it:
# setup()'s note at the start, loop()'s sample block with its heartbeat, loop()'s interval for
# inbound notes, the Notecard's hub settings and the end of a service window, each lifted as the
# sketch has it (testChargerOnlyIsConfigured()). A client without monitors is not taken for one
# that awaits its configuration anywhere else: the question is asked in one way, by its function.
code_only = '\n'.join(l for l in s.split('\n') if not l.lstrip().startswith('//'))
assert code_only.count('monitorCount == 0') == 1, code_only.count('monitorCount == 0')
def once_in(text, piece, where):
    assert text.count(piece) == 1, (where, piece[:60], text.count(piece))
once_in(function('awaitingConfiguration'), '  return gConfig.monitorCount == 0 && !gConfig.solarCharger.enabled;\n',
        'awaitingConfiguration()')
# The definition, setup(), the heartbeat, the inbound interval, the Notecard's two intervals (which
# the hub settings and the end of a service window go by), and the config update twice (below).
assert code_only.count('awaitingConfiguration()') == 8, code_only.count('awaitingConfiguration()')
for d in ['#define AWAITING_CONFIG_INBOUND_INTERVAL_MS ', '#define AWAITING_CONFIG_SOLAR_INBOUND_MINUTES ',
          '#define POWER_ECO_INBOUND_MULTIPLIER ', '#define POWER_LOW_INBOUND_MULTIPLIER ',
          '#define POWER_ECO_OUTBOUND_MULTIPLIER ', '#define POWER_LOW_OUTBOUND_MULTIPLIER ',
          '#define POWER_ECO_SAMPLE_MULTIPLIER ', '#define POWER_LOW_SAMPLE_MULTIPLIER ',
          '#define HEALTH_TELEMETRY_INTERVAL_MS ', '#define DEFAULT_PRODUCT_UID ']:
    types.append(line(d))
for d in ['#define SOLAR_INBOUND_INTERVAL_MINUTES ', '#define SOLAR_OUTBOUND_INTERVAL_MINUTES ']:
    types.append(line(d, config))
for g in ['static unsigned long gLastTelemetryMillis = ', 'static unsigned long gLastHeartbeatMillis = ',
          'static unsigned long gServiceWindowUntil = ', 'static bool gServiceWindowActive = ',
          'static int gNotecardInboundMinutes = ', 'static int gNotecardOutboundMinutes = ',
          'static unsigned long gLastConfigCheckMillis = ', 'static unsigned long gLastRelayCheckMillis = ',
          'static unsigned long gLastSerialRequestCheckMillis = ',
          'static unsigned long gLastLocationRequestCheckMillis = ',
          'static unsigned long gLastTelemetryRequestCheckMillis = ']:
    types.append(line(g))
code.append(function('awaitingConfiguration'))
code.append(function('notecardInboundMinutes'))
code.append(function('notecardOutboundMinutes'))
code.append(function('configureNotecardHubMode'))
code.append(function('checkServiceWindowExpiry'))
# setup(): the note at the start, from the first line of its if to the end of its else.
setup = function('setup')
first = '  if (gConfig.monitorCount > 0) {\n    if (!isSolarOnlyActive()) {\n'
last = '    sendRegistration("boot");\n  }\n'
assert setup.count(first) == 1 and setup.count(last) == 1 and setup.index(first) < setup.index(last)
code.append('static void bootPass() {\n' + setup[setup.index(first):setup.index(last) + len(last)] + '}\n')
assert setup.count('sendRegistration(') == 1, 'setup() registers in one place'
# loop(): the sample block with its heartbeat, from its first line of code to the end of the block
# that skips it in CRITICAL_HIBERNATE.
loop = function('loop')
first = '  unsigned long sampleInterval = (unsigned long)gConfig.sampleSeconds * 1000UL;\n'
assert loop.count(first) == 1
i = loop.index(first)
gate = '  if (gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {\n    if (now - gLastTelemetryMillis >= sampleInterval) {\n'
assert loop.count(gate) == 1 and loop.index(gate) > i
j = loop.index(gate)
code.append('static void samplePass(unsigned long now) {\n' + loop[i:body_end(loop, j)] + '\n}\n')
assert loop.count('sendRegistration(') == 1 and loop.count('sampleMonitors();') == 1
# loop(): the interval for inbound notes, from its first line of code to where the polls begin.
# The first poll is the configuration's, at loop()'s first level: made in every power state. The
# others follow it in the block that CRITICAL_HIBERNATE leaves out, with comments alone between.
first = '  unsigned long baseInboundInterval;\n'
config_poll = ('  if (now - gLastConfigCheckMillis >= inboundInterval) {\n    gLastConfigCheckMillis = now;\n'
               '    pollForConfigUpdates();\n  }\n')
last = '  if (gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {\n'
assert loop.count(first) == 1 and loop.count(config_poll) == 1 and last in loop[loop.index(first):]
config_at = loop.index(config_poll)
polls_at = loop.index(last, loop.index(first))
assert loop.index(first) < config_at < polls_at, 'the configuration is looked for before the block of the other polls'
interval = loop[loop.index(first):config_at]
assert interval.count('unsigned long inboundInterval = baseInboundInterval;\n') == 1
assert 'gPowerState' not in as_code(interval), 'the interval is the same in every power state'
code.append('static unsigned long inboundIntervalPass() {\n' + interval + '  return inboundInterval;\n}\n')
between_polls = loop[config_at + len(config_poll):polls_at]
assert all(l.strip() == '' or l.lstrip().startswith('//') for l in between_polls.split('\n')), between_polls
# The polls themselves: the harness counts them (testInboundPollsByPowerState()).
code.append('static void inboundPollsPass(unsigned long now) {\n' + loop[loop.index(first):body_end(loop, polls_at)] +
            '\n}\n')
after = loop[polls_at:]
# (relays, serial requests, location requests, telemetry requests)
assert after.count('inboundInterval') == 4 and 'baseInboundInterval' not in after, 'the polls go by the interval alone'
assert loop.count('pollForConfigUpdates(') == 1, 'loop() looks for the configuration in one place'
# The config update asks the Notecard for its hub settings again when the answer changes and the
# hardware did not (reinitializeHardware() does then): the solar charger alone turned on or off.
apply_code = '\n'.join(l for l in function('applyConfigUpdate').split('\n') if not l.lstrip().startswith('//'))
once_in(apply_code, 'static void applyConfigUpdate(const JsonDocument &doc) {\n  bool hardwareChanged = false;\n'
                    '  const bool wasAwaiting = awaitingConfiguration();\n', 'applyConfigUpdate()')
# (In CRITICAL_HIBERNATE the sensors' set-up waits for the end of the sleep, and the hub settings
# are asked for in its place.)
once_in(apply_code, '  if (hardwareChanged && gPowerState == POWER_STATE_CRITICAL_HIBERNATE) {\n'
                    '    gSensorSetupOwed = true;\n    configureNotecardHubMode(true);\n'
                    '  } else if (hardwareChanged) {\n    reinitializeHardware();\n', 'applyConfigUpdate()')
once_in(apply_code,
        '  } else if (awaitingConfiguration() != wasAwaiting) {\n    configureNotecardHubMode(true);\n  }\n',
        'applyConfigUpdate()')
assert apply_code.index('    reinitializeHardware();\n') < apply_code.index('  } else if (awaitingConfiguration() != wasAwaiting) {\n')
assert apply_code.count('return') == 0, 'applyConfigUpdate() returns before its end'
once_in(function('reinitializeHardware'), '  configureNotecardHubMode(true);\n', 'reinitializeHardware()')
# The hub settings kick the watchdog when asked for from loop() (Copilot's twenty-seventh review,
# testHubSettingsKickTheWatchdog()): every call but initializeNotecard()'s passes true, and setup()
# makes that one before it starts the watchdog, its only call. setup() starts the watchdog with
# startWatchdog() (master's, since PR 350), which nothing else calls; nothing else starts it.
assert code_only.count('configureNotecardHubMode(') == 8, code_only.count('configureNotecardHubMode(')
assert code_only.count('configureNotecardHubMode(true);') == 5
once_in(function('initializeNotecard'), '  configureNotecardHubMode(false);\n', 'initializeNotecard()')
assert function('checkNotecardHealth').count('configureNotecardHubMode(true);') == 2
assert code_only.count('initializeNotecard()') == 3, 'declared, defined, and called by setup() alone'
once_in(setup, '  initializeNotecard();\n', 'setup()')
once_in(setup, '  startWatchdog();\n', 'setup()')
assert setup.index('  initializeNotecard();\n') < setup.index('  startWatchdog();\n')
assert code_only.count('startWatchdog()') == 3, 'declared, defined, and called by setup() alone'
assert code_only.count('mbedWatchdog.start(') == 1 and code_only.count('IWatchdog.begin(') == 1
once_in(function('startWatchdog'), 'mbedWatchdog.start(', 'startWatchdog()')
once_in(function('startWatchdog'), 'IWatchdog.begin(', 'startWatchdog()')
# ... where only the monitors (the "sensors", which change the hardware) and the charger's
# setting change what the answer goes by.
assert apply_code.count('gConfig.monitorCount = ') == 1 and apply_code.count('gConfig.solarCharger.enabled = ') == 1
sensors = apply_code[apply_code.index('  if (!doc["sensors"].isNull()) {\n'):]
assert sensors.index('    hardwareChanged = true;') < sensors.index('gConfig.monitorCount = ')

open(types_path, 'w', encoding='utf-8').write('\n'.join(types))
open(code_path, 'w', encoding='utf-8').write('\n'.join(code))
print('lifted', len(types), 'type parts and', len(code), 'code parts')
