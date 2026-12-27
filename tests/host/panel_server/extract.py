#!/usr/bin/env python3
"""Lifts the server sketch's panel code out of the sketch, for server_harness.cpp.

    extract.py <repo> <out file>

Whole functions by name, the per-client record (with the solar charger's), the table of panels, and
the parts of loop(),
enableDfuMode(), handleAlarm(), handleDaily(), removeClientData(), sendDailyEmail(), the site
page's JSON and handleConfigPost() (its answer to settings too large to keep) that the panel work
touches, each wrapped in a function of its own. Every marker must be found exactly once, so a
change to the sketch that moves one stops the build instead of testing something else.
"""
import functools, os, re, sys
# The reading of what is code (../tools/lift_from_sketch.py).
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, 'tools'))
from lift_from_sketch import code_in_place
# PANEL_EXTRACT_LOOSE=1: for sketches with a planted mistake (mutate_server.py), which may lack
# what the asserts below look for.
LOOSE = os.environ.get('PANEL_EXTRACT_LOOSE') == '1'
repo, out_path = sys.argv[1], sys.argv[2]
s = open(repo + '/TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino', encoding='utf-8').read()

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
    found = list(re.finditer(r'\nstatic [^\n;]*\b' + name + r'\([^;{]*\)\s*\{', as_code(s)))
    assert len(found) == 1, (name, len(found))
    start = found[0].start() + 1
    return s[start:body_end(start)]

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

def between(first, last, keep_last=False):
    assert s.count(first) == 1, (first[:60], s.count(first))
    i = s.index(first)
    j = s.index(last, i)
    assert s.count(last, i) >= 1, last[:60]
    return s[i:j + (len(last) if keep_last else 0)]

parts = []
# The per-client record.
i = s.index('\nstruct ClientMetadata {') + 1
parts.append(s[i:s.index('\n};\n', i) + 4])
parts.append('static ClientMetadata gClientMetadata[MAX_CLIENT_METADATA];\nstatic uint8_t gClientMetadataCount = 0;\n')
# (Its comments may name panelday's functions: what it must not hold is a panel's type.)
assert 'panelday::' not in re.sub(r'//[^\n]*', '', parts[0]), 'the client metadata holds a panel again'
# The table of panels, which is not part of the metadata.
# ... with what waits for the file, which is declared right after it.
parts.append(between('struct PanelClient {\n', 'static panelday::Arrivals gPanelWaiting;\n', True))
assert parts[-1].count('static uint8_t gPanelClientCount = 0;\n') == 1
# What came of the solar chargers' own logs, and how long an asking for one stands.
parts.append(between('struct ChargerLog {\n', 'static const uint32_t CHARGER_LOG_ASK_AGAIN_SEC = 24UL * 3600UL;\n', True))
# The panel's globals, whole: the file's state, its tries, and the alert emails' retry and turn.
# (up to the end of the lines that hold the turn, whatever they set the retry to: the harness tests
# the time)
assert s.count('static bool gPanelDaysDirty = false;\n') == 1 and s.count('\nstatic uint8_t gPanelAlertFirst = 0;\n') == 1
_i = s.index('static bool gPanelDaysDirty = false;\n')
_j = s.index('\nstatic uint8_t gPanelAlertFirst = 0;\n', _i) + len('\nstatic uint8_t gPanelAlertFirst = 0;\n')
# The turn's kind of email, which follows the turn's client. A sketch from before the turn went by
# emails (to run the cases on it that are new with that) has none: a stand-in that it never reads.
KIND_TURN = 'static uint8_t gPanelAlertFirstKind = 0;\n'
if s.startswith(KIND_TURN, _j):
    parts.append(s[_i:_j + len(KIND_TURN)])
else:
    assert s.count('gPanelAlertFirstKind') == 0
    parts.append(s[_i:_j] + KIND_TURN)
_panel_globals = parts[-1]
# What the retry of the solar chargers' alarms goes by, which follows them.
parts.append(between('#define CHARGER_ALARM_RETRY_MS ', '\n', True))
for name in ['gPanelDaysTryMillis', 'PANEL_DAYS_RETRY_MS', 'gPanelDaysTaken', 'gPanelDaysLoadTries', 'gPanelDaysLoadMillis',
             'PANEL_DAYS_LOAD_TRIES', 'gPanelAlertRefused', 'gPanelAlertRefusedMillis', 'PANEL_ALERT_RETRY_MS',
             'gPanelDaysLackUntil']:
    assert name in _panel_globals, name
parts.append(between('#ifndef PANEL_DAYS_PATH\n', '#endif\n', True))
# The file of panel estimates (PR 348), beside it.
parts.append(between('#ifndef PANEL_ESTIMATES_PATH\n', '#endif\n', True))
# The stored files (PR 344, on master since 2026-12-13): the paths its table names, the table with
# the file of panel days in it, what each load found, and the functions that a load, a save and the
# contacts' reader go through. The table is lifted whole, so a file added to it is built here too.
for name in ['SENSOR_REGISTRY_PATH', 'CLIENT_METADATA_CACHE_PATH', 'CLIENT_CONFIG_CACHE_PATH', 'CONTACTS_CONFIG_PATH',
             'MAX_HISTORY_SETTINGS_FILE_SIZE']:
    found = re.findall(r'\n#define ' + name + r' ("[^"\n]*"|[^\s/]+)[ \t]*(?://[^\n]*)?\n', s)
    assert len(found) == 1, (name, found)
    parts.append('#define %s %s\n' % (name, found[0]))
stores = between('enum ServerStoreId : uint8_t {\n', '#define STORE_RETRY_INTERVAL_MS 60000UL\n', True)
assert LOOSE or stores.count('{ "/fs" PANEL_DAYS_PATH,            "panel days",            0UL,     true  }') == 1
assert LOOSE or stores.count('{ "/fs" PANEL_ESTIMATES_PATH,       "panel estimates",       0UL,     true  }') == 1
parts.append(stores)
parts.append('static void storeNoteLoad(uint8_t store, TankAlarmStored found);\n'
             'static bool storeMaySave(uint8_t store);\n'
             'static bool learnServerUid(bool kickWatchdog);\n'
             'static bool loadStoreJson(uint8_t store, JsonDocument &doc, uint8_t attempts, bool wantArray);\n'
             'static TankAlarmStored readContactsConfig(JsonDocument &doc);\n')
protos = between('static const char *panelSiteName(const char *clientUid);\n', 'static void retryPanelDaysLoad();\n', True)
parts.append('static ClientMetadata *findClientMetadata(const char *clientUid);\n'
             'static ClientMetadata *findOrCreateClientMetadata(const char *clientUid);\n' + protos)
parts.append(between('static ChargerLog *findChargerLog(const char *clientUid);\n',
                     'static void handleChargerLogNote(JsonDocument &doc, double epoch);\n', True) +
             'static void addChargerLogsToDailyEmail(JsonDocument &doc, double now);\n')
# The contacts, as the email alert reads them (readContactsConfig(), master's since PR 344): the
# declaration of the reader for callers that only read, and the functions themselves further down.
parts.append(between('static bool loadContactsConfig(JsonDocument &doc);\n', '\n', True))
# Whether a file that did not open is not there.
parts.append(function('posix_no_such_file'))
# The email alert, whole: its declaration with the default arguments, its recipient cap, itself.
parts.append(between('static uint8_t sendEmailAlert(const char *subject, const char *message, const char *alarmId = nullptr,\n',
                     'const char *listKey = "emailAlertRecipients");\n', True))
parts.append(between('#ifndef MAX_EMAIL_ALERT_RECIPIENTS\n', '#endif\n', True))
# The text of an alarm, whole, under a name of its own: the harness's sendSmsAlert() stands in for it,
# but for the cases of a text that is not taken.
parts.append(between('#ifndef MAX_SMS_RECIPIENTS_PER_ALERT\n', '"a text that is owed must know everybody who has it");\n', True))
assert s.count('static uint8_t sendSmsAlert(const char *message, const char *alarmId = nullptr, '
               'const char *listKey = "smsAlertRecipients",\n'
               '                            bool *failed = nullptr, charger::Texted *texted = nullptr);\n') == 1, \
    'the prototype of sendSmsAlert()'
texts = function('sendSmsAlert')
assert texts.startswith('static uint8_t sendSmsAlert(')
# The Common library's rule for a weak signal (TankAlarm_Utils.h, which itself needs Arduino), by which
# the signal is kept from a daily report and given to the pages.
weak = re.findall(r'\nstatic inline bool tankalarm_signalIsWeak\(int bars\) \{\n(?:  [^\n]*\n)*\}\n',
                  open(repo + '/TankAlarm-112025-Common/src/TankAlarm_Utils.h', encoding='utf-8').read())
assert len(weak) == 1, 'the rule for a weak signal'
parts.append(weak[0])
# The kinds of alert email a panel can owe, in the order they are tried, with what each tells of.
parts.append(between('static const uint8_t kPanelAlertOwed[PANEL_ALERT_KINDS] = {\n',
                     '"sendOwedPanelAlerts() writes both kinds of email into one buffer");\n', True))
for name in ['isValidClientUid', 'fnv1a32', 'findClientMetadata', 'findOrCreateClientMetadata', 'findPanelClient',
             'findOrCreatePanelClient', 'panelEstimateGone', 'notePanelEstimateGone', 'removePanelClient',
             'panelSiteName', 'panelSettingsFor',
             'localOffsetMinutes', 'panelOffsetMinutes', 'notePanelDay', 'holdPanelArrival',
             'takePanelArrival', 'sendOwedPanelAlerts',
             'learnServerUid', 'retryOwedPanelAlerts', 'notePanelAlarm', 'panelSaidOtherwiseSince',
             'noteChargerAlarm', 'tellNewChargerAlarm', 'tellHeldChargerAlarms', 'tellChargerAlarm',
             'retryOwedChargerAlarms',
             'addPanelsToDailyEmail', 'addPanelLine', 'savePanelDays', 'savePanelDaysIfDirty',
             # What a daily email that is too large leaves out first (tests/host/daily_email has its cases).
             'dropReadingTimes',
             # The chargers' own logs: their notes, which come among the daily reports, and their line in
             # the daily email. (tests/host/charger_log has the rest of them.)
             'findChargerLog', 'findOrCreateChargerLog', 'removeChargerLog', 'askForChargerLog',
             'handleChargerLogNote', 'addChargerLogsToDailyEmail', 'chargerLogLinesTold',
             'readPanelDays', 'settlePanelDays', 'loadPanelDays', 'retryPanelDaysLoad', 'storeNoteLoad', 'storeMaySave',
             # The marks of the files that were started anew, over a restart (tests/host/ftp_transfer has
             # what the backups do with them).
             'takeUpStoresStartedAnew', 'settleStoresStartedAnew',
             'loadStoreJson', 'readContactsConfig', 'loadContactsConfig',
             'emailListHas', 'addToEmailList', 'sendEmailAlert', 'addPanelStatus', 'addPanelsToClientList',
             'addChargersToClientList',
             'addEpochSeconds',  # (master's, since PR 345: the list's configurations give their times with it)
             # What the list writes for a client known only from its configuration
             # (master's, since the PR on clients without monitors): its metadata, its
             # number of monitors, when it was heard; and noteClientHeard(), which
             # handleAlarm()'s system alarms call since that PR.
             'addClientMetadataFields', 'configuredMonitorCount', 'configuredOnSolar', 'addConfigOnlyClientFields',
             'noteClientHeard',
             # The clients' metadata as flash keeps it, for a restart of the server.
             'saveClientMetadataCache', 'fillClientMetadata', 'loadClientMetadataCache',
             # Whether two texts are one phone number, for the recipients of an alarm's text.
             'phoneDigits', 'samePhoneNumber',
             # What a daily report says of the client's signal and of its Notecard's link.
             'noteWrittenAt', 'noteClientSignal', 'logClientLinkGap',
             # The panel estimates (PR 348), whole.
             'unlinkPanelClient', 'foldPanelEstimates', 'notePanelEstimateInputs', 'notePanelEstimateInputsDue',
             'notePanelEstimateConfig', 'addPanelEstimateStatus', 'savePanelEstimates', 'savePanelEstimatesIfDue',
             'readPanelEstimates', 'settlePanelEstimates', 'loadPanelEstimates', 'retryPanelEstimatesLoad',
             'takeUpRestoredPanelEstimates']:
    parts.append(function(name))

parts.append(texts.replace('static uint8_t sendSmsAlert(', 'static uint8_t sketchSendSmsAlert(', 1))

# The answer to a client's settings that are too large to keep (handleConfigPost()), with the
# kinds of outcome of their dispatch and the size that the answer's words give.
parts.append(between('enum class ConfigDispatchStatus {\n', '};\n', True))
parts.append(between('#define CLIENT_CONFIG_SNAPSHOT_PAYLOAD_MAX ', '\n', True))
too_large = between('      if (status == ConfigDispatchStatus::PayloadTooLarge) {\n', '        return;\n      }\n',
                    True)
assert LOOSE or 'respondStatus(client, 413,' in too_large
parts.append('static void answerConfigDispatch(EthernetClient &client, ConfigDispatchStatus status) {\n' + too_large +
             '}\n')

# The start asks the Notecard for the server's device UID through learnServerUid(), the function
# that sendOwedPanelAlerts() asks again with while the server has none: before the watchdog is
# started, so without kicking it.
assert LOOSE or function('initializeNotecard').count('\n  learnServerUid(false);\n') == 1

# setup() takes up the file of panel days, once.
_i = s.index('\nvoid setup() {') + 1
assert LOOSE or re.findall(r'\bloadPanelDays\(', code_of(s[_i:body_end(_i)])) == ['loadPanelDays(']
# loop(): the file when it is still to be taken up, then its write, then the owed alerts, the
# panels' and the solar chargers'. (all
# that lies between master's stale client check and its save of the config, so that the comments
# and empty lines among them can change, and a planted mistake in one of them is still lifted,
# and run)
stale_end = '    checkStaleClients();\n  }\n'
assert s.count(stale_end) == 1, s.count(stale_end)
_i = s.index(stale_end) + len(stale_end)
_end = s.index('  if (gConfigDirty) {\n', _i)
# The passes of the panel estimates (PR 348) follow those in that stretch: they begin on the line
# after retryOwedChargerAlarms().
_owed = '  retryOwedChargerAlarms();\n'
assert s.count(_owed, _i, _end) == 1, s.count(_owed, _i, _end)
_mid = s.index(_owed, _i, _end) + len(_owed)
passes = s[_i:_mid]
assert LOOSE or code_of(passes) == ('  retryPanelDaysLoad();\n'
                                    '  savePanelDaysIfDirty(false);\n'
                                    '  retryOwedPanelAlerts();\n'
                                    '  retryOwedChargerAlarms();\n'), passes
assert s.index('\nvoid loop() {') < s.index(passes)
parts.append('static void loopPanels() {\n' + passes + '}\n')
est_passes = s[_mid:_end]
assert LOOSE or code_of(est_passes) == ('  retryPanelEstimatesLoad();\n'
                                        '  notePanelEstimateInputsDue();\n'
                                        '  savePanelEstimatesIfDue(false);\n'), est_passes
parts.append('static void loopEstimates() {\n' + est_passes + '}\n')
# enableDfuMode(): a last try at the file, then its write, before the firmware update restarts.
# (the lines between the save before them and the update itself)
dfu_fn = function('enableDfuMode')
assert dfu_fn.count('  saveHistorySettings();\n') == 1 and dfu_fn.count('\n\n#if defined(TANKALARM_DFU_MCUBOOT)\n  bool success') == 1
_i = dfu_fn.index('  saveHistorySettings();\n') + len('  saveHistorySettings();\n')
dfu = dfu_fn[_i:dfu_fn.index('\n#if defined(TANKALARM_DFU_MCUBOOT)\n  bool success', _i)]
assert LOOSE or code_of(dfu) == ('  if (!gPanelDaysTaken) {\n'
                                 '    const TankAlarmStored panelDaysFound = readPanelDays();\n'
                                 '    storeNoteLoad(STORE_PANEL_DAYS, panelDaysFound);\n'
                                 '    if (panelDaysFound != TANKALARM_STORED_UNREAD) {\n'
                                 '      settlePanelDays();\n'
                                 '    }\n'
                                 '  }\n'
                                 '  savePanelDaysIfDirty(true);\n'
                                 '  savePanelEstimatesIfDue(true);\n'), dfu
parts.append('static void dfuPanels() {\n' + dfu + '}\n')

# handleAlarm(): the system alarms, up to where the sensor alarms begin.
alarm = between('static void handleAlarm(JsonDocument &doc, double epoch) {\n',
                '  JsonVariantConst kv = doc["k"];\n  const uint8_t sensorIndex = noteSensorNumber(')
parts.append(alarm + '  sensorAlarms++;\n}\n')

# handleDaily(): up to the alarm summary.
daily = between('static void handleDaily(JsonDocument &doc, double epoch) {\n',
                '  JsonArray dailyAlarms = doc["alarms"];\n')
assert LOOSE or 'notePanelDay(clientUid' in daily
parts.append(daily + '}\n')

# removeClientData(): the metadata's removal and the panel's, which follows it. The sensor
# records' removal before the two is left out.
# (From master's loop over the metadata to its removal of the configuration that follows.)
whole = function('removeClientData')
first = '  for (uint8_t i = 0; i < gClientMetadataCount; ++i) {\n'
last = '  if (!storeUsable(STORE_CLIENT_CONFIGS)) {\n'
assert whole.count(first) == 1 and whole.count(last) == 1 and whole.index(first) < whole.index(last)
removal = whole[whole.index(first):whole.index(last)]
assert LOOSE or ('removePanelClient(clientUid)' in removal and 'savePanelDaysIfDirty(true);' in removal and
                 'removeChargerLog(clientUid)' in removal)
parts.append('static bool removeClientMetadata(const char *clientUid) {\n  bool removedAny = false;\n' + removal +
             '  return removedAny;\n}\n')

# The client list's JSON (sendClientDataJson()): its clients that have a configuration and no
# sensor record, the whole loop ...
page_fn = function('sendClientDataJson')
first = ('  for (uint8_t i = 0; i < gClientConfigCount; ++i) {\n'
         '    const ClientConfigSnapshot &snap = gClientConfigs[i];\n')
last = '  if (summaryOnly) {\n'
assert page_fn.count(first) == 1 and page_fn.count(last) == 1 and page_fn.index(first) < page_fn.index(last)
only = page_fn[page_fn.index(first):page_fn.index(last)]
parts.append('static void pageConfigOnlyClients(JsonArray clientsArr, const String &clientFilter) {\n' + only + '}\n')
# ... and its end, from there to the function's last line: the check that the list is whole, the
# panels' badges, the answer, for the summary and for the list with the configurations.
tail_at = page_fn.index(last)
tail = page_fn[tail_at:]
assert tail.endswith('}')
parts.append('#define MAX_CONFIG_DISPATCH_RETRIES ' +
             re.search(r'\n#define MAX_CONFIG_DISPATCH_RETRIES (\d+)\n', s).group(1) + '\n'
             'static void pageTail(EthernetClient &client, JsonDocument &doc, JsonArray clientsArr, const String &clientFilter,\n'
             '                     const bool summaryOnly) {\n' + tail + '\n')
# The badges are added by the pass alone, and the pass comes after each check that the list is
# whole and right before its answer: twice, once for the summary and once for the full list.
code = '\n'.join(line for line in s.split('\n') if not line.lstrip().startswith('//'))
if not LOOSE:
    assert code.count('addPanelStatus(') == 3, code.count('addPanelStatus(')            # prototype, definition, the pass
    assert code.count('addPanelsToClientList(') == 4, code.count('addPanelsToClientList(')  # prototype, definition, two calls
    assert page_fn.count('addPanelsToClientList(doc, clientsArr);') == 2
    assert tail.count('addPanelsToClientList(doc, clientsArr);') == 2 and tail.count('doc.overflowed()') == 2
    assert tail.count('respondJson(client, doc);') == 2 and page_fn.count('respondJson(client, doc);') == 2
    for which in (str.index, str.rindex):
        check_at = which(tail, 'doc.overflowed()')
        pass_at = which(tail, 'addPanelsToClientList(doc, clientsArr);')
        answer_at = which(tail, 'respondJson(client, doc);')
        assert check_at < pass_at < answer_at, 'the badges are not added between the check and the answer'
        between_them = [line.strip() for line in tail[pass_at:answer_at].split('\n')[1:] if line.strip()]
        assert between_them == [], ('something stands between the badges and the answer', between_them)
    # Nothing is added to a client's entry before the check any more.
    assert 'pan' not in re.findall(r'clientObj\["(\w+)"\]', page_fn), 'a "pan" is written outside the pass'
    # Nor are the chargers' readings: the pass calls the one function that writes them, at its end.
    assert code.count('charger::writePage(') == 1 and function('addChargersToClientList').count('charger::writePage(') == 1
    assert code.count('addChargersToClientList(') == 3, code.count('addChargersToClientList(')  # prototype, definition, the call
    assert function('addPanelsToClientList').rstrip().endswith('addChargersToClientList(doc, clientsArr);\n}')
    assert function('addChargersToClientList').count('doc.overflowed()') == 2  # not gone into after one, and its own

# sendDailyEmail(): from the check of the document that holds the levels, over the panels' lines,
# to what is left out when the email is too large.
lines = between('  if (doc.overflowed()) {\n    Serial.println(F("Daily email JSON document overflowed"));\n',
                '  buffer[len] = \'\\0\';\n\n  J *req = notecard.newRequest("note.add");\n')
assert LOOSE or (lines.count('doc.remove("panels");') == 2 and 'doc.remove("id");' in lines and
                 lines.count('addPanelsToDailyEmail(doc, now);\n  addChargerLogsToDailyEmail(doc, now);') == 1 and
                 lines.count('doc.overflowed()') == 2)
# The levels' check comes before the panels' lines, and the panels' own after them.
assert LOOSE or lines.index('doc.overflowed()') < lines.index('addPanelsToDailyEmail(doc, now);') < lines.rindex('doc.overflowed()')
lines = lines.replace('    return;\n', '    return 0;\n')
assert LOOSE or lines.count('return 0;') == 2
# The message id that the sketch sets the document's id from (and puts back in where the body fits
# with it once the panels' lines are out): here, the id that the document comes in with.
assert LOOSE or function('sendDailyEmail').count(
    '  char messageId[80];\n  buildEmailMessageId(messageId, sizeof(messageId));\n  doc["id"] = messageId;') == 1
parts.append('static size_t dailyEmailBody(JsonDocument &doc, double now, char *out, size_t outSize) {\n'
             '  char messageId[80];\n'
             '  snprintf(messageId, sizeof(messageId), "%s", doc["id"] | "");\n' + lines +
             '  buffer[len] = \'\\0\';\n  if (len < outSize) memcpy(out, buffer, len + 1);\n  return len;\n}\n')
# And its end, with the document as the above left it: what the server notes once the Notecard has the email.
ending = between('  if (emailSent) {\n    gLastDailyEmailSentEpoch = now;\n', '}\n\nstatic void publishViewerSummary() {\n')
assert LOOSE or function('sendDailyEmail').rstrip().endswith(ending + '}')
parts.append('static double gLastDailyEmailSentEpoch = 0.0;\n'
             'static void dailyEmailSent(JsonDocument &doc, double now, bool emailSent) {\n' + ending + '}\n')

# The contacts' copy in memory is a std::string here (server_harness.cpp), which a String() is not.
for i, part in enumerate(parts):
    if part.startswith('static TankAlarmStored readContactsConfig(JsonDocument &doc) {'):
        assert part.count('    gContactsCache = String();\n') == 1
        parts[i] = part.replace('    gContactsCache = String();\n', '    gContactsCache = std::string();\n')

# The Opta's unsigned long is 32 bits, and so is a constant written with UL there: here the lifted
# code's longs are 32 bits (server_harness.cpp), and its UL constants are written with U, so that
# a sum with one wraps here as it does there.
LONG_CONSTANT = r'\b(0[xX][0-9A-Fa-f]+|0[bB][01]+|\d+)'
text = re.sub(LONG_CONSTANT + r'UL\b', r'\1U', '\n'.join(parts))
assert not re.search(LONG_CONSTANT + r'[uU]?[lL]+[uU]?\b', text), 'a long constant that the harness does not make 32 bits'
open(out_path, 'w', encoding='utf-8').write(text)
print('lifted', len(parts), 'parts')
