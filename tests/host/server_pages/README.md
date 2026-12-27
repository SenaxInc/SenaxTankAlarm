# server_pages: the server's web pages, used as a person uses them

The server's pages are scripts inside its sketch. `check_web_pages.py` looks whether they are valid
JavaScript; this suite runs them. It holds what a full review of the pages (December 2026) found
wrong and changed.

## The page test

`server_pages_test.js` reads each page out of the sketch and opens it in `small_browser.js`, a
small stand-in for a browser: it builds the page's elements from its markup, runs its scripts,
answers its requests, and lets time pass when the test says so. The test presses buttons, fills in
fields and looks at what the page then shows, sends and saves. The answers are those of
[`sample_fleet.js`](../../../.github/scripts/sample_fleet.js), the invented fleet of the website
pictures, where a test names none of its own.

| Page | What is held |
|------|--------------|
| Dashboard | The details under a status dot stay open when the page refreshes, one client at a time. A refresh that fails is told, with the time of the last good one, and the cards stay. A level of 95.96 inches is 8' 0.0", with no second unit behind it. A solar client may take an hour to answer **Update**, also one without a charge controller. The banner says that the server is updated over USB, and how many clients are older |
| Site page | **Charger Log** stands with a client whose solar charger is heard of, and shows the charger's days as the server gives them, the newest first; a figure that is left out is "--". **Read charger log** asks once and says what the server answered. An answer that comes after another log was opened changes nothing, nor does a refresh of the cards, and of the answers for one log the newest counts, in whatever order they come |
| Transmission Log | **Cancel** stands only beside a configuration that is still on its way. Every field of the CSV file is quoted |
| Client configuration | What became of the configuration: on its way (the page looks again each minute), confirmed, refused, given up. An answer to an older configuration does not count. A stored configuration that is loaded and saved again is the same one: that of the client in the website pictures, and one for each kind of sensor and of power. A sensor keeps its number when another one is removed, a new one gets a number that none had, and one that belonged to a removed sensor is used again only when that is confirmed |
| Login | The page goes on only to pages of this server, whatever stands behind `redirect=` |
| Contacts | A contact without a chosen alarm gets every alarm, and the filters show it so. Its last chosen alarm is asked for before it goes. A choice that the configuration no longer has is kept and named. Names and ids may hold quotes |
| Server Settings | A new recipient sends that list alone, not the contacts as they stood when the page was opened. **Discover** asks for the host on the page. A password that is too long is refused by the server and stays on the page: it is not cut. The update card offers an installation only on a server that can install one. The daily backup's box and time of day show what the server has, each beside the box of the backup after a save, and a time field that was emptied sends no time |
| Calibration | The note under the sensor says which current a measured level is paired with and how old that is, by the current's own time and not by the last message's. It says so when that time is not known, and when the sensor reports a fault. "Saved, but ..." is shown as a problem |
| Daily Report Editor | Nothing is saved over a format that could not be read, and a format that the server could not write is told |
| Serial Monitor | **Clear Display** lasts. Lines of another day carry their date. The box stays where the reader has scrolled it. A client's answer appears by itself |

`small_browser.js` knows what these pages use and no more: no layout, no styles, nothing drawn. A
page that starts to use something new stops the test with the name of what is missing.

## The C++ test

`server_pages_test.cpp` holds what the server answers four of these pages, and what it does with the
settings that it is sent. The functions are the
sketch's own text, copied by name into the build folder with `../tools/lift_from_sketch.py` and
`../ftp_transfer/lift_blocks.py`.

- **Contacts** (`addContactChoices()`, `configuredAlarmText()`): the sites and alarms to choose
  from are those of the stored configurations. Up to v2.3.1 the page offered only alarms that had
  already been raised once. A client without a stored configuration still offers those.
- **Calibration** (`sendSensorJson()`): `mt` is the time at which a sensor's current (`ma`) was read,
  and stays with it while newer messages (`u`) bring none. It is left out when it is not known. How
  a record gets it is held by [`day_change`](../day_change/README.md).
- **Server Settings** (`buildUsbUpdateStatus()`, `newerFirmwareWaits()`): what the update card says,
  and that the version that runs is no news, although the Notecard keeps its file after an update
  over USB.
- **Settings that come in** (`handleServerSettingsPost()`, `handleConfigPost()`,
  `setServerSettings()`): `POST /api/server-settings` and the `server` part of `POST /api/config`
  take the same settings by the same rules. All of a request is taken or nothing: a text that is too
  long or an address that is none is refused with the reason, and the settings in use stay as they
  were. What a request leaves out stays too. The answer says when the settings are in use and could
  not be saved. The switch for the monthly archive has a file of its own: one that was not saved is
  told as well, and is saved again by every later request until that has worked. Up to v2.3.1 a text
  was cut to its place, the settings before a refused one were already in use, and `/api/config`
  said OK before anything was saved.
- **Client configuration** (`handleConfigPost()`): one without its sensors, without a number for
  each, or with a number twice is refused, and so is the number of a sensor that was removed, until
  that is confirmed. The highest number that the client ever had is kept, whatever file comes in. No
  configuration is taken while the stored ones could not be read.
- **The first login** (`handleLoginPost()`): the PIN that is typed first on a new server becomes its
  PIN. Where the save fails, `loop()` tries again: after a restart anybody could set another.
- **Phone numbers** (`samePhoneNumber()`): `(555) 010-0001` and `+1 555 010 0001` are one phone. It
  gets one text, and an opt-out counts for both ways of writing.
- **Serial Monitor** (`handleSerialLogsGet()`, `handleSerialLogsDownload()`,
  `addClientSerialLog()`, `findOrCreateClientSerialBuffer()`): a request gets the newest lines, up
  to v2.3.1 the oldest. A client answers every request with its last lines, and each is kept once.
  With more clients than buffers, the one that was heard or asked longest ago gives its up.

## Run it

```
make -C tests/host/server_pages test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
```

It builds the C++ test twice, with the sanitizers and plain with `-Werror`, and then runs the page
test under node (18 or later). `make -C tests/host/server_pages page` runs the page test alone.
`SERVER=` takes another sketch.
