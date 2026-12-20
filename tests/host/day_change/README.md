# day_change

Host tests for a sensor's 24 hour change as the server gives it: `d` on the dashboard's and the site page's cards, in the sensors list and in the Viewer's summary, and `change24h` on the History page.

The dashboard's card showed "+10.3 psi/24h" for a wellhead whose pressure had risen 0.4 psi since the day before. The figure was the reading less the sensor record's "previous value", which moved on only when two readings came 22 hours or more apart. A reading asked for on demand, or a level change reported between two daily reports, left the comparison at a reading of days or weeks before, and a new sensor's first comparison was with the 0 its record was made with. The History page had a figure of its own, counted back from the server's clock, which shrank to nothing while a reading aged.

Both now come from the sensor's stored history: the reading shown less the history's level a day before that reading, and no figure where the history cannot say what that level was.

The day before a reading begins 24 hours before the time at which the reading was taken. The sensor's record keeps that time beside its level (`readingEpoch`), from the note that brought the level, where the note says it. The cards' figure was first counted back from the record's last update, which for a telemetry or an alarm note is the time at which the note reached the server: a note that came three hours after its reading showed seven eighths of the day's change, and a value that came, or was sent again, a day after it was read showed none. A level that no note dates has no figure.

The code under test:

- `warmRingChangeOverDay()` in `TankAlarm-112025-Server-BluesOpta/WarmTierStore.h`, which reads that level off a sensor's ring of snapshots. The test includes the header as it stands.
- In `TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino`: `sensorChange24h()`, which answers for a sensor's record, `findSensorHistory()`, which finds the record's history for it, and `dailyReadingEndsFault()`, which lets a healthy reading in a daily report end the fault that an earlier note left on the record (a faulted reading has no figure). `../tools/lift_from_sketch.py` (python3) copies them out of the sketch by name when the suite is built, with `findOrCreateSensorHistory()` and `recordTelemetrySnapshot()` (the server's own filing of a reading, so that the cases file a reading as the server does), `roundTo()`, and the variables and `#define`s they use. The names are listed in the suite's `Makefile`.
- The four places that send the figure: `sendSensorJson()` (the sensors list), `sendClientDataJson()` (the dashboard's and the site page's data), `publishViewerSummary()` (the Viewer's summary) and `sendHistoryJson()` (the History page's data). These functions write a whole answer and take most of the sketch with them, so `lift_parts.py` copies from each only the block that sends the figure, and makes a function of it that the test can call. It also copies `struct SensorRecord` and `struct SensorHourlyHistory`.
- The statement of `handleDaily()` that calls `dailyReadingEndsFault()`, which `lift_parts.py` copies in the same way: the handler's own line says whose fault a reading ends and which reading is asked.
- `noteValueEpoch()`, which says whether a telemetry or an alarm note dates the level it brings and with which time (lifted by name, with `compareFirmwareVersions()` and `CLIENT_EXACT_T_SINCE`), and the statements that give a record's `readingEpoch` its value: one in each of `handleTelemetry()`, `handleAlarm()`, `handleDaily()` and `handleUnload()`, two in `loadSensorRegistry()`, and the one of `saveSensorRegistry()` that writes it to the file. `lift_parts.py` copies each as a function that the test calls, so the sketch's own lines say which time a level gets and what a restart keeps of it.

So the test builds the sketch's own text. When one of these is renamed, split or moved into a header, the lifting stops the build and names what it did not find: the lists in the `Makefile`, or the table at the top of `lift_parts.py`, must then follow the sketch. `lift_parts.py` also stops the build when one of the four functions asks for the figure more than once or not at all, when the block around the call is the body of an `if`, an `else` or a loop (the condition would be lost), and when the function writes the key anywhere but once, inside that block. For `handleDaily()` it stops when the call is not there exactly once, is part of another statement, stands in another block than `rec->lastUpdateEpoch = now;` (the statement that every reading of a report comes by), or has a `continue`, `break`, `return` or `goto` between itself and that statement.

A level and its time go together, so `lift_parts.py` also stops the build when one of those six functions gives a record a level (`currentValue`) without giving it the level's time once, as a statement of its own in the same block and with no way out between the two; when the sketch writes a level or its time in any other function, or in a form the script does not read; when the loader's two statements differ; and when the statement that writes the time to the file is not one statement that begins `if (rec.readingEpoch > 0.0)`. A new function that gives a record a level is named in the table at the top of `lift_parts.py`, with a test function for its statement. The script does not see a level or a time that is written through a reference or a pointer to the member itself.

What these call is faked in the test: the server's clock, its log and `strlcpy()`. The note handlers (`handleTelemetry()`, `handleDaily()`, `handleAlarm()`, `handleUnload()`) are not run as a whole, only those statements of theirs: other pull requests change them, and they take most of the sketch with them. The test's `telemetryNote()`, `dailyEntry()`, `flaggedDaily()`, `alarmNoteOf()`, `unloadNote()` and the shorter forms built on them (`telemetry()`, `daily()`, `alarmNote()`, `shownNotFiled()`, `faultedTelemetry()`, `alarmWithoutAReading()`) do to a record and its history what each handler does with a note, and say so above each; each reads its note from the note's text and runs the handler's own statement for the time of the level. `restart()` writes a record's time to a file's text with the saver's statement and reads it back with the loader's.

`day_change_pages_test.js` then runs the scripts of the dashboard and of the site page under node (18 or later), read out of the sketch, in a stand-in for the browser (the one of `../monitorless_client`) and on a list of sensors made up for it.

## What it checks

For `warmRingChangeOverDay()`:

- a snapshot of the very second a day before the reading gives the level, whatever else the ring holds;
- otherwise the level is read off the line between the nearest snapshot before that time and the nearest reading after it, and the reading itself is the one after where the ring has none (the server shows readings that it does not file);
- the day is counted back from the reading, not from the clock;
- there is no figure when the ring has nothing at or before that time, and none when the two readings around that time are more than `WARM_DAY_GAP_MAX_SEC` (a day and a half) apart, to the second: after a daily report that never came the line would give half of what the level did in two days, so there is no figure for that day, and there is one again a day after the reading that did come. A reading that moves by hours from one day to the next (30 and 19 hours between two days' readings) keeps its figure;
- the ring is not taken to be in time order, is read wherever its write position stands and never outside of what it holds; a snapshot without a time or without a level is no reading; of two snapshots with one time the one filed first counts;
- a reading without a time or a level has no figure, the place for the answer is left alone whenever there is none, and nothing is read through a pointer that is not there;
- the entries that older firmware saved (the ring's `legacyCount` oldest, wherever its write position stands) are no readings, neither before that time nor after it: one of them can be a value sent again, a stand-in or filed at the time it arrived. Just those are left out, not one more and not one fewer, and a count of them beyond what the ring holds leaves no reading;
- 300,000 rings of 1 to 9 places with up to 24 snapshots filed in any order, in one ring of four some of the oldest entries older firmware's, against the same question answered another way from the list of what was filed. The walk has to come by each kind of answer many times (it prints how many).

For the sketch's code, with readings filed by the server's own `recordTelemetrySnapshot()`:

- the case that was reported (made-up names, levels near the ones seen): a sensor that was off for a month has no figure until a day after its first reading back, then the change against the day before, and never the change since before the silence;
- a sensor that reports once a day, one that reports every hour (also once its ring has started over), readings at odd times that arrive late and out of order;
- a silence of days, and one daily report that never came;
- a sensor at rest outside of what the history takes (a current loop under 4 mA, whose level shows as 0 and is not filed): the fall on the first day, then no figure, not one made up from the level of two days before;
- a reading that the history does not hold (an alarm note's level, at the time that reading was taken);
- a note that reaches the server long after its reading (35 seconds to 30 days: telemetry, an alarm note, a daily report) has the figure of a note that came at once; so has each of a queue of readings that arrive together, newest first, and a value that the client sends again a day later (`ru`), which showed no change at all;
- which note dates its level (`noteValueEpoch()`, asked directly with the notes' texts): from a client since v2.2.16 any note with a level, whichever key brings it, also one sent again, one of a sensor that has failed since and an answer on demand; from an older client only a telemetry note that is neither flagged nor an answer on demand, and no alarm note; from no client a read that failed (also one whose `fault` has no name) or a note without a level, such as the four alarm notes that a client sends without a reading. A time that is none (missing, before 2020, from 2100 on, more than an hour ahead of the server's clock) dates nothing, and a time is kept in whole seconds;
- each handler's own statement gives the time by its own rules (a telemetry note's, an alarm note's, a daily entry's own `t` with no falling back on the report's, an unload's event time and not its peak's) and changes nothing else of the record;
- a level that no note dates has no figure, whatever the history holds, and the sensor's next dated reading has one again: an alarm note without a reading (the record's level becomes 0, and the card showed the whole level as the day's fall), a read that failed after a restart (the fault is not saved, its missing time is), an older client's value that it flagged or sent on demand and its alarm note, an answer on demand without a time, a time before the client's clock was set, and a daily entry without a time of its own;
- a daily entry that the handler does not take leaves the record its level and that level's time, also when the record's last update moves on by a day and a half;
- through a restart the time is written in whole seconds and read back as it was, and the figure with it; a file that an older version saved has no time for the level (the time of the last update does not stand in), so there is no figure until the sensor's next note, and then at once; what the file has under `re` and is no time (0, a text, before 2020, from 2100 on) is none;
- an unload: the level that the tank was emptied to, at the event's time, and no figure for an event without a time;
- a faulted reading and a float switch have no figure, whatever their history holds, and every other kind of sensor has;
- a fault that a telemetry note left ends with the sensor's next healthy reading in a daily report, and the figure is back with it; an entry that the client flagged as failed (`sf`) or as sent again (`ru`), or that has a `fault` of its own, ends none and sets none. This is asked of `dailyReadingEndsFault()` and of the handler's own line, for the record that the entry is of and nothing else of it;
- a history that older firmware saved (the day after an update from it): no figure against one of its entries, such as the 0 it filed for a read that failed, and the first figure a day after the first reading that this firmware filed. The server's own filing counts those entries down as a full ring writes over them;
- a sensor that files more readings in a day than its ring holds (90) has no figure, and one at 72 a day has;
- a sensor without a history: a record that no reading has reached (asking makes no history for it), readings without a time of their own (which the record has no time for either), and a sensor past the `MAX_HISTORY_SENSORS` that the server keeps a history for;
- each sensor's figure comes from its own history, by client and by sensor number;
- a ring as the server leaves it after it has dropped old snapshots or read its saved copy;
- each of the three places that send `d` sends it where there is a figure (a figure of 0 too) and leaves the key out where there is none, the Viewer's rounded to tenths;
- the History page's `change24h` is of the history's latest reading, by the same lookup (older firmware's entries are no readings for it either), in tenths, and is left out where there is none (the page's card then shows no figure: `tests/host/history_units`).

For the pages:

- the dashboard's card and the site page's row show the figure with its sign and unit where the server sends one (a figure of 0 as "+0.0"), once;
- where it sends none (a first day, a faulted reading, a float switch) they show the reading and nothing in the figure's place: no "/24h", no "undefined" or "NaN";
- neither page logs an error.

## Running it

```bash
make -C tests/host/day_change test ARDUINOJSON_DIR=/path/to/ArduinoJson/src
```

The suite builds the C++ test twice and runs both builds: with AddressSanitizer and UndefinedBehaviorSanitizer at `-O1`, and plain at `-O2` with `-Werror`. It needs g++ or clang++, python3, node 18 or later, and ArduinoJson 7.4.3 (the `src` folder, as `ARDUINOJSON_DIR`; CI passes it to every suite). Each build prints its cases, each `ok` or `FAILED`, and ends with a line like `307684 checks, 0 failures`; a check that fails is printed with its line in `day_change_test.cpp`. `make -C tests/host/day_change pages` runs the pages' test alone.

`SERVER=` takes another sketch and `SERVER_DIR=` another folder for the header (another branch's, for a trial).

## What it does not show

These are runs on a PC. The note handlers are not run, but for the one line of `handleDaily()` and the statement of each that gives a level its time, so the suite does not show what else each of them leaves in a record and in the history for a given note (which level it reads, whether it files the reading): that is read from the sketch, and written down in the test's stand-ins. Nor does it run a client: what a client's note says of its reading's time, by firmware version, is read from the client sketch and written down beside `noteValueEpoch()`. The registry's save and load functions are not run as a whole, only their statements for the time. How the server comes to count a history's entries as older firmware's when it reads its saved copy (`loadHotTierSnapshot()`), and what is left of that count when it drops old snapshots (`pruneHotTierIfNeeded()`), is not run either: the test sets the count as those two leave it. The History page's own script is not run here (`tests/host/history_units` runs it). The Viewer's page and printout have their own suites (`viewer_dashboard`, `viewer_print`).
