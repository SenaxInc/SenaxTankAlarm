# Host unit tests

These tests compile hardware-free firmware logic with the PC's C++ compiler and run it, so behaviour that is hard to reproduce on an Opta (millis() wrap-around, truncated files, allocation failure, long outages) is checked on every pull request.

Each suite lives in its own folder, `tests/host/<suite>/`, with a `Makefile` that has a `test` target. The `host-tests` job in `.github/workflows/arduino-ci-112025.yml` runs `make -C tests/host/<suite> test` for every suite and fails the workflow if any test fails. `build-firmware` waits for this job.

Suites that need ArduinoJson receive its `src` folder as `ARDUINOJSON_DIR`. The host tests pin ArduinoJson v7.4.3, which CI clones; the firmware jobs install the latest release.

A suite may use another tool the Ubuntu runner provides. `email_bridge` runs the Google Apps Script email bridge from the server's `/email-setup` page under node (18 or later), with stubs for the Apps Script services; run it with `node tests/host/email_bridge/email_bridge_test.js`.

`panel_day` tests the watch on the solar panel that the client and the server share, `TankAlarm-112025-Common/src/TankAlarm_PanelDay.h`. For the client: the test that tells sun on the panel from one poll of the SunSaver MPPT, the figures of a day (minutes with sun, the panel's highest voltage, the best charging power) with polls that come late, stop for a while or cross the wrap of `millis()`, polls that lack the panel's voltage or the charge current (a reading the solar reader did not take), sun at polls that stand for no time or come under a second apart, the day that holds nothing (which the client goes by while its charger is not polled, and when its flash copy reads only after a daily report), the alarm after 26 hours of polls without steady sun, its repeat and its end, one reading with sun that is not steady sun, the end of a long time without steady sun, for which the client writes its flash copy when the copy still holds that time, the event that is owed until the client has made its note, and the state that is kept across a restart. For the server: the days it keeps for each client, the rule that tells a panel that drops out, the two weeks that what is usual for a panel is taken from, the short days that count toward a usual figure (half an hour of sun or more) and those that do not, the alert that is owed until the server has sent it, the file of panel days with a line for each client, the days and alarm notes that arrive while that file could not be read yet, which wait and are taken in the order they arrived (`Arrivals`, `takeArrival()`), with the same result as at a server that read the file first, the panel that gives way in a table that is full and the one that does not (none does at the time 0, which the server gives for an alarm note: only a day has a panel give way), the time a note stands for, and the wording of the text message (with and without a panel voltage), the emails and the site page. The JSON documents take their memory from a heap that the tests can make run out, and the file is read from a stream that they can make fail, so the suite also checks that a flash copy or a line that could not be read for lack of memory is told from a damaged one, and that `readClientLines()` says when it did not read the file whole. It builds twice, with the sanitizers and plain with `-Werror`.

`panel_badge` runs `panelBadge()`, the function of the server's site page that makes a badge of each client's panel, under node: it takes the function out of the page in the server sketch, as `email_bridge` takes the bridge script, and checks the badge and its tooltip for each state the server reports.

To run a suite locally (Linux, macOS or WSL, with g++ or clang++):

```bash
git clone --depth 1 --branch v7.4.3 https://github.com/bblanchon/ArduinoJson.git /tmp/ArduinoJson
make -C tests/host/<suite> test ARDUINOJSON_DIR=/tmp/ArduinoJson/src
```

C++ suites can test only headers with no Arduino or mbed dependencies: the code under test lives in small sketch-local headers that the sketch includes, so the tests exercise the same source the firmware compiles. Other suites test code embedded in the sketch directly; `email_bridge` extracts the Apps Script from the `/email-setup` page in the server sketch.
