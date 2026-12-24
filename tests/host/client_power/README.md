# client_power: the emails about a client's power, and its weak signal

When the 12 V supply of a client goes, the Notecard goes on for a while on the capacitor of its
expansion and writes a note of its own to `_health.qo`. Notehub's route PowerToServerRelay brings such
notes to the server (`power.qi`; Route #6 in `NOTEHUB_ROUTES_SETUP.md`), and the server sends an email to
the contacts that are ticked under "Admin Email Recipients" on its Server Settings page, and to nobody
else. This suite tests what the server makes of them:

- **The rules** (`TankAlarm_ClientPower.h`): what a note's text says (`clientpower::saidIn()`), and
  when that is worth an email (`clientpower::Supply`). An email waits two minutes for the notes that
  come with it: the capacitor may not last until the note of a loss is sent, which then comes with the
  note of the return, in either order, and makes one email of the whole outage. A supply that keeps
  coming and going gets two emails in three hours, and then one with how often it went. A return whose
  loss was never told, a start after a brown-out, two starts close together (each of an outage of its
  own, while the note of the supply right before a start is of the same return), an email that the
  Notecard did not take, one that there was nobody to send to (it counts for none of the two, and the
  next one tells of its outage too; also in 3,000 random histories in which somebody is ticked at
  times), the wrap of the server's clock and the time of old emails that it shows again after 49.7
  days, the words of the email and of its times.
- **Notes out of their order.** Notehub sends on each note by itself, so they may come in any order. The
  server holds a client's newest 16 and reads them in the order in which they were written. In 30,000
  random histories, with some notes missing, some twice and most of them late, the email has the same
  text as when they come in their own order. In 30,000 more the test writes the text itself: every
  outage counts once, whether it left the note of its loss, of the start after it, or both. In 20,000
  more, whose notes come late while emails go out, the server knows in the end whether the power is
  there, its last email says the same, and no three emails go out within three hours.
- **The server** (`handlePowerNote()`, `clientPowerOf()`, `sendOwedPowerEmails()`): only the notes of a
  client that the server knows count, as its own Notecard and a viewer's write such notes too. The time
  that a note stands for, the logs, the list of contacts that the email goes to, its id (the same for
  each try, so that the email bridge skips a second one when the first did go out, and never that of an
  email about another outage, also one in the same minute, whose text can be the same), the wait while
  the server does not know its own device UID, which the id begins with, and after an email that was not
  taken, nobody ticked, a full table of clients, and the longest texts. A client that is removed takes
  the email that still waits with it (`forgetClientPower()`).
- **The daily report** (`noteClientSignal()`, `logClientLinkGap()`): a weak signal is kept and logged,
  a report without one ends it, and an older client's good signal or 0 bars are not kept. Of the
  reports of three days, in every order, the newest counts. The longest time that the client's
  Notecard was out of contact with Notehub goes into the logs.
- **The pages** (`power_pages_test.js`): on Server Settings, the list of contacts with an email address
  and a tick for each, which is saved at once and alone, and is as it was when the server refuses it.
  Until the server has answered, no other tick can be set. On the dashboard and the client console,
  "Weak signal" for a client whose signal is weak, also for one without monitors, and not a word of
  the signal for any other.

The rules are in a header, which the test includes as it is. The functions are the server sketch's own
text: `../tools/lift_from_sketch.py` copies what the `Makefile` names out of the `.ino` file into the
build folder. A name that is no longer found stops the build. `sketch_pins.py` checks what the test
cannot see: that the server reads `power.qi`, that `loop()` sends the emails in every pass, that the
removal of a client takes its power along, and that the list of "Admin Email Recipients" is kept where
the contacts are saved without it, from the Contacts page and by a viewer. What the lifted code calls is faked in the test: the email, which can be refused, the
clocks, the logs, and the clients that the server knows. The pages' test reads the pages out of the
sketch and runs their scripts in a node `vm` context with a small stand-in for the browser, as
`monitorless_client` does.

    make -C tests/host/client_power test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3
    make -C tests/host/client_power pages    # the pages alone: node (18 or later), no compiler

`test` builds the C++ test twice and runs both, with AddressSanitizer and UndefinedBehaviorSanitizer
at -O1 and plain with `-Werror` at -O2, then runs the pages' test. That an email to this list goes to
the contacts ticked in it alone is tested by `panel_server`, with the sketch's own `sendEmailAlert()`.

Not covered: a real Notecard on its capacitor, and Notehub's route. What a client's Notecard writes to
`_health.qo` is taken from Blues' documentation and, for the start after a brown-out, from what a
Notecard in the field has sent.
