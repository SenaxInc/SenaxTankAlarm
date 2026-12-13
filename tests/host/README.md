# Host unit tests

These tests compile hardware-free firmware logic with the PC's C++ compiler and run it, so behaviour that is hard to reproduce on an Opta (millis() wrap-around, truncated files, allocation failure, long outages) is checked on every pull request.

Where that logic is in a sketch and in no header, a suite builds it from the sketch's own text: `tools/lift_from_sketch.py` (python3) copies the functions, `#define`s and variables that the suite's `Makefile` names out of the `.ino` file when the suite is built, and stops the build when one of them is no longer found there. `note_buffer` and `config_start` are built that way (each says in its `README.md` what it lifts), and `file_in_tmp` for the FTP backup's reader and the clearing of its marker. The script has checks of its own, `tools/lift_from_sketch_test.py`, which `tools/Makefile` runs like a suite (python3 alone): they lift from small sketches made for each case, with braces in comments and in literals, line splices, and old copies of a definition left in a comment, a literal or an `#if 0` branch, among them. (The paragraph below that begins "Most C++ suites" is about the suites that test headers. `client_config` lifts with a script of its own: see the last paragraph.)

Each suite lives in its own folder, `tests/host/<suite>/`, with a `Makefile` that has a `test` target. The `host-tests` job in `.github/workflows/arduino-ci-112025.yml` runs `make -C tests/host/<suite> test` for every suite and fails the workflow if any test fails. `build-firmware` waits for this job.

Suites that need ArduinoJson receive its `src` folder as `ARDUINOJSON_DIR`. The host tests pin ArduinoJson v7.4.3, which CI clones; the firmware jobs install the latest release.

A suite may use another tool the Ubuntu runner provides. `email_bridge` runs the Google Apps Script email bridge from the server's `/email-setup` page under node (18 or later), with stubs for the Apps Script services; run it with `node tests/host/email_bridge/email_bridge_test.js`.

To run a suite locally (Linux, macOS or WSL, with g++ or clang++):

```bash
git clone --depth 1 --branch v7.4.3 https://github.com/bblanchon/ArduinoJson.git /tmp/ArduinoJson
make -C tests/host/<suite> test ARDUINOJSON_DIR=/tmp/ArduinoJson/src
```

Most C++ suites test headers with no Arduino or mbed dependencies: the code under test lives in small sketch-local headers that the sketch includes, so the tests exercise the same source the firmware compiles. Other suites test code that lives in a sketch: those that `tools/lift_from_sketch.py` builds (above); `email_bridge`, which extracts the Apps Script from the `/email-setup` page in the server sketch; and `client_config`, which lifts the client's config functions out of the client sketch with a script of its own (below).

`client_config` tests the client's config file, `/cfg/client_config.json`: `saveConfigToFlash()` and `loadConfigFromFlash()` in the client sketch. Those functions are in no header, so `lift_config_code.py` (python3) copies them by name out of the sketch into the suite's `build` folder when the suite is built, with the `#define`s, enums, structs and functions they use, and the test compiles that copy on a stub of the little of `Arduino.h` it needs (`stub/Arduino.h`), with the file calls sent to a folder on the PC. The suite saves a config of each number of monitors from 1 to `MAX_MONITORS`, of three kinds (the firmware's defaults, a site as it is set up, and one with every text and number at its longest), and checks that each file is whole, is no larger than a start loads (`CLIENT_CONFIG_MAX_BYTES`) and loads back as the same config; it prints the sizes. It also checks that nothing is written and the file from before stays when the text is longer than that limit, when the document or the text's buffer gets no memory, when the write fails and when there is no file system, and that a file cut off after any number of bytes (as the save left it before it wrote the text whole) is not loaded. Such a file, and one over the limit, is not loaded and is a config that is there all the same: the loader tells a start so, and the start does not save the defaults over it. When the lifted code comes to use a name that is not lifted, the build stops at that name: add it to the lists at the top of `lift_config_code.py`. It builds twice, with the sanitizers and plain with `-Werror`.
