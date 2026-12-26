# silent_client: the text that a client is silent, over restarts of the server

Once an hour the server looks at when each client's sensors were last heard of
(`checkStaleClients()`, for the first time an hour after a start). A client that has been silent
for 49 hours brings one text to the recipients of the server's own events, `Client stale: <site>
(<uid>) - no data for <n> hours.`, and one more when it reports again, `Client recovered: ...`.
Whether the first one went out is a mark in the client's entry (`ClientMetadata.staleAlertSent`).

That mark was kept in memory alone. Every restart of the server took it back, and the first look
after the restart sent the text again for a silence that it had told of already: a client that
v2.5.0 reported silent at 49.9 hours was reported again at 81.0 hours, an hour after v2.6.0 was
installed. A client that reported again between a restart and the next look brought no `Client
recovered` text. And whoever answered the text with SNOOZE was told `No active alarms are
associated with this number.`, which says nothing of the text that was answered: SNOOZE pauses the
reminders of an alarm (`handleSmsInbound()`), and this text is no reminder.

The mark is saved now, as `"sas": true` in the client's entry of `/fs/client_metadata.json`, by the
sweep that sets or clears it. This suite tests that, and the answer to a SNOOZE:

- **One text for one silence.** Nothing before 49 hours have passed; one text at the first look
  after that, word for word; none in 200 more hours of the same silence; one text when the client
  reports again; and the next silence is a new one.
- **A restart repeats nothing.** The server restarts 0 minutes to 100 hours after the text, every
  seven hours for 17 days, and every half hour, so that no look falls between two restarts: one
  text in all, and the one that the client reports again still follows it. A restart here saves
  the registry and nothing else, then reads both files with the sketch's own loaders into memory
  that was overwritten: what comes back of a client's entry is what the file had.
- **The sweep saves the mark itself**, in the pass that sends the text, also when the file was
  saved a moment before, where the save's gate would make a change wait for five minutes. It
  saves once: no save more in four days of the silence, and one when it asks for the client's
  removal to be approved after seven days. The two marks are apart, and both come back.
- **The client reports again after a restart:** the text comes, once, and the sweep saves that the
  mark is gone, so the next restart does not bring it back. Also where the restart falls between
  the report and the look that sees it.
- **A file from before the mark** has none, and nothing says whether the text of a silence that is
  under way went out. It is not held back on a guess: it comes once more, an hour after the first
  start of a build that saves the mark, and never after that.
- **Each client's own mark**, in memory and in the file, with two clients of which one, then both,
  then the other is silent.
- **A mark whose save failed.** The mark is one of the fields that `clientMetadataKeyHash()` reads,
  so it does not wait with the readings for their save. The text is not sent again while the
  server runs on, and the mark is in the file at the first look after anything raises the file's
  flag again. (Until then a restart brings the text once more. The sweep lowers the flag after a
  save that failed, as it did before this change, for the removal mark too.)
- **A text that nobody got.** The mark says that the text is out. One that the Notecard took for
  no number is not: the mark stays as it was, in memory and in the file, and every sweep tries
  once more until the text is out, with the silence as long as it is by then, also after a
  restart. With the mark saved nothing else would bring such a text, where a restart used to. The
  same holds for the text that the client reports again, whose mark stays until it is out. Where
  nobody is there to send a text to, the mark is set at once, and a text that one of two numbers
  got is out: who got it is not kept (`staleSweepTextOut()`).
- **No text while the Notecard does not answer.** The sweep tries none: each try would hold
  `loop()` for as long as the Notecard's library takes to give its requests up, and a server
  whose Notecard is silent hears of no client, so every client's text would come due. Both kinds
  wait for the first sweep after the Notecard is back, and a client that is heard of before that
  sweep brings none.
- **One lost try in a sweep.** With two texts due, the second waits behind the first that
  reached nobody, whichever of the two kinds each is, and both go out in the first sweep whose
  first try is taken.
- **The list that the texts go to**, through the sketch's own `sendServerSmsAlert()`: the
  server's own where it has an entry, the alarms' otherwise, also where the contacts do not read.
- **A SNOOZE that answers the text.** While the text stands for one of the clients, a SNOOZE from
  a number that the server's own texts go to is told, after the words that no alarm is active,
  what that text is: sent once, with one more when the client reports again, so that it needs no
  snooze. That holds in whatever way the number or the word is written. Everything else is as
  before: an UNSNOOZE, a
  contact who gets the alarms' texts alone, and one who replied STOP are told that no alarm is
  active; a number that nobody entered gets no answer; other words bring none; with an alarm that
  texts the sender, SNOOZE pauses its reminders and tells its recipients. After a restart the
  answer is the same, and it ends when the client reports again. The numbers that the server's
  own texts go to are found as `sendServerSmsAlert()` finds them (`phoneReceivesServerTexts()`):
  the list for the server's events, the alarms' list where that one is empty, and the two numbers
  of the first settings where no contact is on a list.
- **A marked client that the look passes over.** The hourly look goes by a client's sensors, and
  passes a client over none of whose sensors is left in the registry with a time. The test fills
  the registry with another client's sensors until the silent client's only one makes room for
  one of them, and takes the time out of a record. Such a client's mark stays, over a restart
  too, and brings the text that it reports again once a sensor of it is heard. Until then a
  SNOOZE is answered as it is where nobody is silent, and for another client's text that stands
  behind such an entry it is answered as above. One sensor with a time is enough, whichever of
  the client's it is, and the time of a daily report that listed the sensor's alarm is one.
- **The answer's words:** one text message's worth, in characters that every phone shows. It
  begins with the whole answer of a reply that found no alarm: the server cannot tell which of
  its texts a SNOOZE answers, and that much is true of a SNOOZE that was meant for another one.
  The text is named as it names itself.
- **The sketch's text**, where the test takes something of it for granted: the times of the save's
  gate, which the test writes out; `loop()`'s lines for the sweep, which the test runs; that
  nothing else runs the sweep; that its texts go to the recipients of the server's own events;
  the sweep's line for the clients that it passes over, which the answer passes over as well;
  that nothing but `staleSweepTextOut()` sends the two texts; `sendSmsAlert()` as the test's
  stand-in declares it; and that nothing but the sweep and a start's load sets the mark.

The test runs the server sketch's own text: `../tools/lift_from_sketch.py` copies the functions,
variables and `#define`s that the `Makefile` names out of the `.ino` file into the build folder,
and `../ftp_transfer/lift_blocks.py` the two structs. A name that is no longer found stops the
build. What the lifted code talks to is in the test: the two files as the last save of each wrote
them (a save of the clients' entries can be made to fail), the server's clock, `sendSmsAlert()`
with what becomes of a text (out, taken for no number, for one of two, nobody to send it to),
whether the Notecard answers, and the stored contacts. `loop()`'s periodic saves are not run, so what a restart finds of
a client's entry is what the sweep itself saved, and no save of another kind can stand in for one
that the sweep owes. `../flash_save` has the cases of those saves, and its list of saved fields
holds the mark against the hash.

```bash
make -C tests/host/silent_client test ARDUINOJSON_DIR=/tmp/ArduinoJson/src
```

It builds twice, with AddressSanitizer and UndefinedBehaviorSanitizer at `-O1` and plain at `-O2`
with `-Werror`, and runs both.

Not tested here: the text on its way out behind `sendSmsAlert()`, which is a stand-in (its own
tries, and what it tells of them, have cases in `../panel_server` and `../short_memory`), and the
Twilio and Notehub side of a reply. What a restore from a backup does with the mark is in
`../ftp_transfer`.
