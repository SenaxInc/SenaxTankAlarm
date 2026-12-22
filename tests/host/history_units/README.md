# history_units: each sensor's unit on the server's History page

The History page (`/historical`) showed every sensor as a tank's level: a card in feet and inches
with its change in inches, a chart titled "Level (inches)", a CSV with a column "Level (inches)".
A wellhead's pressure of 32.9 psi read `2' 8.9"`. The page could not do otherwise: `/api/history`
gave each sensor's site, label and readings, and nothing of what the readings measure.

`sendHistoryJson()` now gives each sensor's object type (`"objectType"`) and measurement unit
(`"measurementUnit"`), and the page shows each sensor in its unit, named as the dashboard names it.
This suite tests both halves:

- **Server** (`history_units_test.cpp`): `addHistorySensorDisplay()`, which `sendHistoryJson()`
  calls for each sensor's entry. It resolves the two as `sendSensorJson()` and
  `sendClientDataJson()` do for the dashboard: the operator's configuration first (the client's
  cached config, by the sensor's number), then what the client last reported (its sensor record),
  each of the two by itself, so what the config leaves open the report fills. A key is left out
  when neither says. A config that names other sensors or cannot be read says nothing; each
  sensor of each client gets its own, also in a full table of sensors; and the document keeps its
  own copies of the texts (it is written out after the function has returned).
- **Page** (`history_page_test.js`): the page's own script, run whole on made-up answers of
  `/api/history` and `/api/history/archived`.
  - *Sites & Sensors*: a sensor in inches (also one the server says nothing of, as every sensor
    was before) keeps its card, `5' 3.0"` and `+2.5" 24h`. Any other unit shows the reading and
    the change with the unit, `32.9 psi` and `-1.6 psi 24h`: by the unit configured (in any case of
    letters, and as it was typed when the page has no short name for it), else by the type (gas in
    psi, rpm, flow in gpm). A unit is written into the markup escaped. A reading that is no
    number shows `--`. A sensor for which the server sends no change (it leaves `change24h` out
    where the history cannot say what the level was a day earlier) has no figure on its card,
    and nothing of the figure's markup; a change of 0 is a figure, `+0.0" 24h`. The page printed
    `+0.0` for both.
  - *Level Trends*: the y axis is titled by the unit of the sensors drawn ("Level (inches)" as
    before, "Reading (psi)"), and "Reading (mixed units)" when they have more than one; each
    line's name then ends with its unit. It goes by the sensors in the chart's legend (the site
    filter; the first eight): also one with no reading in the chosen range, whose line's name
    the legend still lists.
  - *The filters* keep the site and the sensor that were chosen when the data is loaded again.
    They fell back to "All" at each load, and choosing a sensor loads the data: so it never did
    anything. A sensor is known by its client and number, not by its place in the list; a site's
    list has its own sensors only.
  - *Without the internet* the chart library does not come. The page stopped there and showed
    nothing at all; now it says so in each chart's place, and the cards, the filters and the file
    work. The same goes for the library without its part for dates.
  - *The line under the summary* says which readings the page shows, and what the server keeps
    besides: it named the flash and the FTP server among the sources of a chart that has the
    readings in memory only.
  - *Export CSV*: the file as it was, column for column, while every reading in it is in inches;
    else `Site,Sensor,Timestamp,Value,Unit` with each reading's unit, quoted. A sensor with no
    reading in the chosen range has no line in the file and no say in its layout (the layout and
    the lines go by one test of the range, its first and its last second included); a file with
    no line at all has the old heading.
  - *Archived Clients*: the chart of a removed client goes by the units its archive names for its
    sensors (`archiveClientToFtp()` writes them), matched by the sensors' numbers; an archive that
    names none, or nothing that can be read, is drawn as before.
  - `unitLabel()` on this page is the dashboard's and the site page's, to the letter: a unit the
    dashboard learns to name has to be named here too.
  - `sendHistoryJson()` calls `addHistorySensorDisplay()` once, for the sensor whose entry it
    writes (read from the sketch's text: the function itself is not run here).

The C++ test runs the sketch's own text: `../tools/lift_from_sketch.py` copies what the `Makefile`
names out of the `.ino` file (and `MAX_SENSOR_RECORDS` out of `TankAlarm_Common.h`) into the build
folder, and the test includes it. A name that is no longer found stops the build. The structs the
lifted code uses are written out in the test with the fields it reads; a field it comes to use and
the test does not have fails the build.

The page's test reads the page out of the sketch, as `check_web_pages.py` does, and runs its script
in a node `vm` context with a stand-in for the browser: the elements the page's markup has by id,
which keep what the script writes into them (a select holds its options as a browser's does), a
fetch that answers with the test's data, a `Chart` that keeps what it is asked to draw, a `Blob`
that keeps the exported file. Nothing is added to the script: the test reads the cards' markup, the
charts' titles and labels and the file, and works the page by its filters' change events, its
export function and an archive's Load Data button. The page logs a warning and shows no data when
drawing the data fails, so the test takes any warning or error the page logs for a failure. The
cards are read from the markup `renderSites()` writes (the classes `tank-name`, `sensor-level` and
`tank-change`): when that markup changes, `page.cards()` in the test follows.

    make -C tests/host/history_units test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
    make -C tests/host/history_units page    # the page alone: node (18 or later), no compiler

`test` builds the C++ test twice and runs both, with AddressSanitizer and UndefinedBehaviorSanitizer
at -O1 and plain with `-Werror` at -O2, then runs the page's test. `SERVER=` takes another sketch,
and `BUILD_DIR=` another build folder, to run the suite on another branch's code.

Not covered: the page in a real browser and what Chart.js draws; the rest of `sendHistoryJson()`
(the readings, the 24 hour change, the alarms and voltages); float switches, which the page still
shows as a level; and the page's other wording ("Tanks" in a site's count, `tank_history.csv`),
which is as it was.
