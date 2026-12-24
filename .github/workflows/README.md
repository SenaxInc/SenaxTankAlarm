# GitHub Actions Workflows

What runs on GitHub for this repository, when, and how to run the same thing on your own computer.

| Workflow | File | Runs on | What it does |
|---|---|---|---|
| Arduino CI & Firmware Build | `arduino-ci-112025.yml` | Pull requests and pushes to `master` that touch a sketch, the shared library, OptaView or the host tests; by hand | Compiles the sketches, checks the web pages, runs the host tests. After a version change on `master` it also stores the new firmware files |
| Auto-tag on version bump | `auto-tag-on-version-bump.yml` | Push to `master` that touches `TankAlarm_Common.h`; by hand | Tags a new `FIRMWARE_VERSION` and starts the release |
| Release Firmware | `release-firmware-112025.yml` | A `v*` tag; by hand | Builds the four firmware files and publishes the release |
| Update Website Screenshots | `update-screenshots.yml` | Push to `master` that touches the Server or Viewer sketch or the picture script; Mondays 2:00 UTC; by hand | Takes the pictures of the web pages with sample data |
| Package Common Library | `package-tankalarm-common.yml` | Push to **any** branch that touches `TankAlarm-112025-Common/` | Rebuilds `TankAlarm-112025-Common.zip` and commits it if it changed |
| Deploy GitHub Pages | `deploy-gh-pages.yml` | Push to `master`; by hand | Builds the site with Jekyll and publishes it |

**A new `FIRMWARE_VERSION` on `master` publishes a release.** No other step is needed: see [VERSION_LOCATIONS.md](../../CODE%20REVIEW/VERSION_LOCATIONS.md) for what to change with it.

**Workflows push commits.** The package, screenshot and firmware jobs commit to the branch that they ran on, as `github-actions[bot]`. After a push that touched the shared library, fetch and merge before you push again.

---

## Arduino CI & Firmware Build

| Job | What it checks |
|---|---|
| `compile-check` | Compiles the Client (with `-DTANKALARM_DFU_MCUBOOT`), Server, Viewer and FTPS test sketches. Opens an issue when one fails |
| `check-web-pages` | `check_web_pages.py`: the script syntax of every page, and that each button's function can be reached |
| `host-tests` | Builds and runs every suite with a `Makefile` under `tests/host/`: see the [host tests' README](../../tests/host/README.md). About 14 minutes |
| `compile-optaview` | Compiles the bench tool OptaView, with all warnings |
| `optaview-page` | Uses OptaView's web page in a browser, with a simulated solar charger behind it |
| `check-version` | Pushes only: has `FIRMWARE_VERSION` changed? |
| `build-firmware` | Pushes only, and only after a version change and when the first three jobs passed. Builds the Client, Server, Viewer and FTPS test firmware and commits the files to `firmware/112025/` |

The two OptaView jobs never hold up `build-firmware`.

Not compiled here: the utility and test sketches (`TankAlarm-112025-I2C_Utility`, `TankAlarm-112025-Sensor_Utility`, `TankAlarm-112025-KeyProvisioning`, `A0602_*`, `P1_Transistor_Gating_Test`).

### Versions of what is used

| Fixed | Not fixed: the newest at that moment |
|---|---|
| Arduino CLI 1.4.1 | Arduino core `arduino:mbed_opta` |
| ArduinoJson 7.4.3 and ArduinoCore-API 1.5.2, for the host tests | ArduinoJson, Blues Wireless Notecard, ArduinoRS485, ArduinoModbus, Arduino_Opta_Blueprint, for the firmware |
| Playwright 1.63.0 | The FTPS library [FTPSclientOPTA](https://github.com/dorkmo/FTPSclientOPTA): its `main` branch |

So a firmware built next month can hold a newer library than one built today from the same commit.

### When a sketch does not compile

The job `compile-check` opens an issue with the labels `arduino`, `compilation-error`, `bug` and `112025`. While that issue is open, further failures are added to it as comments. Close it when the fault is gone.

### Compile on your own computer

```bash
arduino-cli core update-index
arduino-cli core install arduino:mbed_opta
arduino-cli lib install "ArduinoJson" "Blues Wireless Notecard" "ArduinoRS485" \
  "ArduinoModbus" "Arduino_Opta_Blueprint"

# Client
arduino-cli compile --fqbn arduino:mbed_opta:opta \
  --build-property "build.extra_flags=-DTANKALARM_DFU_MCUBOOT" \
  --library TankAlarm-112025-Common \
  TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino

# Viewer
arduino-cli compile --fqbn arduino:mbed_opta:opta \
  --library TankAlarm-112025-Common \
  TankAlarm-112025-Viewer-BluesOpta/TankAlarm-112025-Viewer-BluesOpta.ino

# Server: needs the FTPS library beside this repository
git clone https://github.com/dorkmo/FTPSclientOPTA ../FTPSclientOPTA
arduino-cli compile --fqbn arduino:mbed_opta:opta \
  --library TankAlarm-112025-Common --library ../FTPSclientOPTA \
  TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino
```

Without a `ClientConfig.h` the firmware has no Product UID and reaches no Notehub project. That is enough for a compile check. To build firmware for a device, follow [Part 3 of the Firmware Update Guide](../../Tutorials/Tutorials-112025/FIRMWARE_UPDATE_GUIDE.md#part-3-build-it-yourself).

### Run the other checks on your own computer

```bash
python3 TankAlarm-112025-Server-BluesOpta/check_web_pages.py
make -C tests/host/config_time test ARDUINOJSON_DIR=/path/to/ArduinoJson/src
```

---

## Release Firmware

1. Reads `FIRMWARE_VERSION`, and stops when the tag does not match it.
2. Writes the three config headers with the Product UID from the repository secret `BLUES_PRODUCT_UID`.
3. Builds four files:

   | File | For |
   |---|---|
   | `TankAlarm-Client-secure-v<version>.slot.bin` | Client, over the air through Notehub. Built with the core's option `security=sien` |
   | `TankAlarm-Client-v<version>.bin` | Client, over USB, on a board that was never prepared for updates over the air |
   | `TankAlarm-Server-v<version>.bin` | Server, over USB |
   | `TankAlarm-Viewer-v<version>.bin` | Viewer, over USB |

4. Checks that the `.slot.bin` starts with the bootloader's mark (`3d b8 f3 96`), and stops when it does not.
5. Publishes the release "TankAlarm Beta v\<version\>". The text comes from `release-notes/v<version>.md`, followed by GitHub's list of changes. Without that file the release gets a one-line text.

Started by hand on a branch, it builds the files but publishes nothing.

The FTPS test sketch is a bench tool and is not part of a release.

---

## Auto-tag on Version Bump

Reads `FIRMWARE_VERSION` from `TankAlarm_Common.h`. If there is no tag `v<version>` yet, it makes one and starts the release workflow on it. It has to start it itself: a tag that a workflow pushes does not trigger another workflow.

It does not wait for the CI on `master`, so merge a version change only when the pull request's checks are green.

---

## Update Website Screenshots

Runs `.github/scripts/page_screenshots.js`. The script reads the pages out of the two sketches, serves them on the runner together with the sample answers from `.github/scripts/sample_fleet.js`, and takes the pictures in Chromium. The fleet is invented, and the clock stands still, so an unchanged page gives an unchanged picture.

The job fails when the program of a page stops with an error, or when a page asks for an address that has no sample answer. It commits only when a picture has changed, and then also sets the date in the two `WEBSITE_PREVIEW.md` files.

```bash
# In a folder outside the repository
npm install playwright@1.63.0 && npx playwright install chromium
export NODE_PATH=$PWD/node_modules

# In the repository: take the pictures into another folder
node .github/scripts/page_screenshots.js --out /tmp/shots

# Or look at the pages in your own browser: Server on port 8080, Viewer on 8081
node .github/scripts/page_screenshots.js --serve
```

**After a change to a page,** look at it with `--serve`. If the page asks for something new, add a sample answer to `sample_fleet.js`.

---

## Package Common Library

Rebuilds `TankAlarm-112025-Common.zip`, which the Arduino IDE can import, whenever the library changes on any branch. A pull request that changes the library therefore gets an extra commit from the bot.

The same files always make the same ZIP, byte for byte. So a branch that only takes up `master` ends with the ZIP of `master`, and a merge stops at the ZIP only when both sides changed the library. Take either one then: the bot replaces it after the push.

---

## Deploy GitHub Pages

Builds the whole repository with Jekyll. Every Markdown file must be valid UTF-8: one byte that is not stops the build.

---

## When a Workflow Fails

| What you see | Where to look |
|---|---|
| A sketch does not compile, but nobody changed it | A newer core or library: compare the versions in the log with those of the last good run |
| A job cannot push | The branch is protected, or somebody pushed meanwhile. Run it again |
| `Tag version … does not match firmware version` | The tag was made by hand. Delete it, and let the auto-tag workflow make it |
| `does not start with the MCUboot image magic` | The Client was built without `security=sien` |
| The screenshot job fails | Its log names the page and the error. The page would fail in a real browser too |
| Pages: `invalid byte sequence in UTF-8` | The file that the log names holds a character in another encoding |
