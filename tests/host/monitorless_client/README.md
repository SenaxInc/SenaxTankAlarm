# monitorless_client: a client without monitors, on the server and its pages

A client with no monitor configured (one that only watches a solar charger, say) sends no reading.
It checks in instead: at boot and every 6 hours it sends a note to the telemetry file that names no
sensor, `"mc": 0` and no `"k"` (`sendRegistration()` in the client sketch). Since #313-1a (v2.2.11)
the server dropped every telemetry note without `"k"`, so it never heard such a client (part of
S-D01 in CODE REVIEW/TODO.md, review note H-25). Its pages showed it as awaiting its first report
for good, and the site page made up a sensor for it: a row "Sensor" with no value in its card, and
"Normal" with 1 sensor in the table of ids.

This suite tests the code that now takes that note and shows such a client:

- **Server, the note** (`takeRegistrationNote()`, the start of `handleTelemetry()`,
  `noteClientFirmwareAndReconcile()`): the check-in of a client the server knows (it holds its
  config or its metadata) is taken, and goes no further. Its firmware version is kept, and the time
  it was heard (`lastHeardEpoch`: the latest of its notes' times, so a note that comes late leaves
  it; the time the server takes the note when it has none; kept in RAM alone, so no save waits for
  it), and no sensor record is made. The check-in of a device the server does not know takes no
  metadata slot, as before. A note with a sensor (`"mc"` 0 too), and one that names no sensor and is
  no check-in (`"mc"` other than the number 0), go on, untouched, to the rest of
  `handleTelemetry()`, as before; there a reading keeps the time its client was heard by
  `noteClientFirmwareAndReconcile()`, which the test calls itself.
- **Server, the alarms** (the start of `handleAlarm()`, `noteClientHeard()`): the client's own
  alarms (solar, battery, power, a failed battery, sunset, I2C errors), which name no sensor and
  which `handleAlarm()` keeps on its metadata and returns from before it looks for a sensor, keep
  the time it was heard too, by the same rule: the latest of the alarms' and other notes' times,
  and the time the server takes an alarm that has none. For a client without monitors they are,
  with its check-ins, the notes it sends. A sensor's alarm makes nothing there, nor does an alarm
  from an id that is no device's.
- **Server, the list** (`addConfigOnlyClientFields()`, `configuredMonitorCount()`,
  `addClientMetadataFields()`): the entry of `/api/clients` for a client known only from its config
  carries the number of monitors its config gives it (`"cm"`: the size of its `"sensors"` list,
  the only list a client takes from a config the server sends; left out when that is not known)
  and when it was last heard (`"lh"`, in whole seconds: the later of its last note and its last
  config ACK, which the config cache file keeps over a restart). It also carries the metadata a
  client with readings gets, which one function writes for both, every field as before.
- **Pages** (`monitorless_pages_test.js`): on the dashboard, a client whose config gives it no
  monitors and that has been heard has a card "No monitors" with when it was last heard, and a
  green dot while that is within 49 hours (the dashboard's stale limit), a yellow one and a
  "Stale" mark after. Its details say "No monitors" and when it was last heard. The client console
  says "No monitors" and when, and lists as new only a client that still reports the firmware's
  own site name or none. The site page makes up no sensor for a client known only from its
  config: its card, and its row of the table of ids (0 sensors), say "No monitors" and when it was
  last heard, or "Awaiting first report". A client whose config gives it monitors, one never
  heard, and one an older server lists without `"cm"` still await their first report. Clients
  with readings show as before, also an entry with a reading and no list of sensors, which the
  pages still show by its own fields.

The C++ test runs the server sketch's own text: `../tools/lift_from_sketch.py` copies what the
`Makefile` names out of the `.ino` file into the build folder, and the test includes it. A name that
is no longer found stops the build. That script lifts whole functions only: `lift_starts.py` copies
the starts of two note handlers, each from its first line to the end of a block, as a function of
its own. `handleTelemetryStart()` is `handleTelemetry()` to the end of the block that takes a
client's check-in; a note that goes on past it goes to `telemetryGoesOn()`, which the test defines
and which keeps it. `handleAlarmStart()` is `handleAlarm()` to the end of the block that keeps a
client's own alarm on its metadata. What comes after in each (a reading's sensor record; the alarm's
text and email, and the sensors' alarms), and what other branches change there (a sensor's number, a
reading's time, the solar panel's alarm), is not run, and needs no stand-in. A line it looks for and
does not find stops the build too. What the lifted code calls is faked in the test: the clock, and
the rest, which count their calls. The structs it uses are written out in the test as the sketch has
them; a field the lifted code comes to use and the test does not have fails the build.

The pages' test reads the three pages out of the sketch, as `check_web_pages.py` does, and runs the
script of each in a node `vm` context with a stand-in for the browser: elements that keep what the
script writes into them, a fetch that answers `/api/clients` with the test's list, and a clock the
test sets. It adds one line at the start of each script, so the test can call the script's own
functions once it has loaded.

    make -C tests/host/monitorless_client test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
    make -C tests/host/monitorless_client pages    # the pages alone: node (18 or later), no compiler

`test` builds the C++ test twice and runs both, with AddressSanitizer and UndefinedBehaviorSanitizer
at -O1 and plain with `-Werror` at -O2, then runs the pages' test. `SERVER=` takes another sketch,
and `BUILD_DIR=` another build folder, to run the suite on another branch's code.

Not covered: the client's side (the note is written as `sendRegistration()` writes it), the pages
in a real browser, and a device the server was never told of, whose check-in is still dropped (the
rest of S-D01: finding such a client and showing it for commissioning).
