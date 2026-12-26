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
  no number is not: the mark stays as it was, in memory and in the file, and the next sweep tries
  once more. The text that then goes out has the silence as long as it is by then. A restart
  while a text waits loses nothing, and starts the count of its tries over. With the mark saved
  nothing else would bring such a text, where a restart used to. The same holds for the text that
  the client reports again, whose mark stays until it is out. A text that one of two numbers got
  is out: who got it is not kept (`staleSweepTextOut()`). Every number on the list is asked at
  every try, as for the server's other texts.
- **Nobody is there to get the text**: no number is on the list, or each of them opted out. The
  mark says that somebody was told, and nobody was, so the text that a client is silent stays
  owed without a mark, also over a restart. Every sweep looks whether somebody is there by now,
  which asks nothing of the Notecard: such a look is no try that counts, nothing waits behind
  it, and the tries that the text had before are kept. The first sweep that finds somebody
  sends the text, with the silence as long as it is by then, and sets the mark. A client that
  reports again before that brings no text of either kind. (The mark was set at once before,
  and saved since this change: the first number entered during the silence heard nothing of it,
  and was told later that the client reports again.) The text that a client reports again is
  for those who were told that it was silent: with none of them left on the list it is owed no
  more, its mark is taken back at the first look, and the client's next silence has its text.
- **Three sweeps try a text, and no more** (`STALE_TEXT_TRIES`, `staleSweepTextOutNow()`). After
  the third try that reaches nobody the text is given up for this run of the server: tried hour
  after hour without an end, a text would hold `loop()` at every sweep, and a try whose answer
  was lost may have gone out. A text that is given up leaves no mark, in memory or in the file:
  nobody was told. A SNOOZE is answered as where nobody is silent, no text follows when the
  client reports again, and a restart of the server tries anew, three sweeps at the most again,
  with the mark for the text that goes out. The text that a client reports again is given up
  after three tries as well, and its mark is taken back with the third, so that the client's
  next silence has its text. The count is the client's own and of the text that is owed: a
  second client's text has its three tries after the first one's, and each text begins at none.
  A sweep that tries nothing, while the Notecard is known not to answer, counts nothing.
- **The dashboard's log** has the line of a client that is silent, and of one that reports again,
  from the first sweep that finds it so: with the text where that goes out at once, and without
  it where the text reaches nobody, waits for the Notecard, or waits behind another client's.
  One line each, not one with every try, with the hours of that first sweep; one more says that
  a text was given up. After a restart the log, which is kept in memory, has no line of a silence
  whose text is out, and this run's own line of a text that is still owed.
- **A text that is owed no more.** A client that reports again while the text that it was silent
  waits: no text of either kind goes out, the log says that the client is back, and its next
  silence has a line and three tries of its own. A client that falls silent again while the text
  that it reports again waits (which takes 49 hours in which no sweep could try that text: a
  Notecard that is known not to answer, or other clients' texts before it): the text of the
  first silence stands, nothing more is owed, the log says that the client is silent again, and
  the text that it reports again follows when it does, with tries of its own.
- **No text while the Notecard is known not to answer.** The sweep tries none: each try would hold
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
  that nothing but `staleSweepTextOutNow()`, through `staleSweepTextOut()`, sends the two
  texts; `sendSmsAlert()` as the test's stand-in declares it; that nothing but the sweep and a
  start's load sets the mark; and that nothing but the sweep's own functions touches what is
  kept of a text that is owed.

The test runs the server sketch's own text: `../tools/lift_from_sketch.py` copies the functions,
variables and `#define`s that the `Makefile` names out of the `.ino` file into the build folder,
and `../ftp_transfer/lift_blocks.py` the two structs. A name that is no longer found stops the
build. What the lifted code talks to is in the test: the two files as the last save of each wrote
them (a save of the clients' entries can be made to fail), the server's clock, `sendSmsAlert()`
with what becomes of a text (out, taken for no number, for one of two, nobody to send it to),
whether the Notecard answers, the dashboard's log, and the stored contacts. `loop()`'s periodic saves are not run, so what a restart finds of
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
