# Host unit tests

These tests compile hardware-free firmware logic with the PC's C++ compiler and run it, so behaviour that is hard to reproduce on an Opta (millis() wrap-around, truncated files, allocation failure, long outages) is checked on every pull request.

Where that logic is in a sketch and in no header, a suite builds it from the sketch's own text: `tools/lift_from_sketch.py` (python3) copies the functions, `#define`s and variables that the suite's `Makefile` names out of the `.ino` file when the suite is built, and stops the build when one of them is no longer found there. `note_buffer` and `config_start` are built that way (each says in its `README.md` what it lifts), and `file_in_tmp` for the FTP backup's reader and the clearing of its marker. The script has checks of its own, `tools/lift_from_sketch_test.py`, which `tools/Makefile` runs like a suite (python3 alone): they lift from small sketches made for each case, with braces in comments and in literals, line splices, and old copies of a definition left in a comment, a literal or an `#if 0` branch, among them. (The last paragraph below is about the suites that test headers.)

Each suite lives in its own folder, `tests/host/<suite>/`, with a `Makefile` that has a `test` target. The `host-tests` job in `.github/workflows/arduino-ci-112025.yml` runs `make -C tests/host/<suite> test` for every suite and fails the workflow if any test fails. `build-firmware` waits for this job.

Suites that need ArduinoJson receive its `src` folder as `ARDUINOJSON_DIR`. The host tests pin ArduinoJson v7.4.3, which CI clones; the firmware jobs install the latest release.

A suite may use another tool the Ubuntu runner provides. `email_bridge` runs the Google Apps Script email bridge from the server's `/email-setup` page under node (18 or later), with stubs for the Apps Script services; run it with `node tests/host/email_bridge/email_bridge_test.js`. `optaview` runs the OptaView headers against a simulated SunSaver MPPT in two test programs, one for the Modbus core and the console and one for the web server, and first uses python3 to lint the register profile and to check that the copies of the profile and of the web page that are embedded in the sketch are current. Its `browser-test` target drives OptaView's web page in Chromium and needs Node.js and Playwright, so it is not part of `test`: the `optaview-page` job of the same workflow runs it (see `OptaView/README.md`).

To run a suite locally (Linux, macOS or WSL, with g++ or clang++):

```bash
git clone --depth 1 --branch v7.4.3 https://github.com/bblanchon/ArduinoJson.git /tmp/ArduinoJson
make -C tests/host/<suite> test ARDUINOJSON_DIR=/tmp/ArduinoJson/src
```

C++ suites can test only headers with no Arduino or mbed dependencies: the code under test lives in small sketch-local headers that the sketch includes, so the tests exercise the same source the firmware compiles. Other suites test code embedded in the sketch directly; `email_bridge` extracts the Apps Script from the `/email-setup` page in the server sketch.
