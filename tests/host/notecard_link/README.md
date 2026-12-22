# notecard_link: whether the client's Notecard gets through to Notehub, and a weak signal

A note that the Notecard has taken is a note in its queue, no more. Before this check the client took
each such note for one that was sent, so its look for a stuck modem (a restart of the Notecard after
26 hours without one, 4 up to v2.3.1) could not see a Notecard that takes notes and gets none of them
out. The daily report's cellular signal was missing as well: it was read only after the Notecard had
failed to answer, and its bars from a place in the answer where they do not stand.

This suite tests the code that now does both:

- **The rules** (`TankAlarm_NotecardLink.h`, `notecardlink::Watch`): a session with Notehub is known
  by what the Notecard has received from it in all (`card.usage.get`), which is counted at the end of
  each session, or by a session that is open (`hub.status`). Without one for twice the longest wait
  between two of its check-ins and an hour more, three hours at least, the Notecard is late: it is
  asked for a sync that also takes it out of a penalty box, again every six hours, and is restarted
  after a day. The suite checks the hours of each step for every interval that a client gives its
  Notecard; that one missed check-in asks for nothing; that a silence that was late is told once,
  after its end, with the restarts it took and the reason that was given in it, and of two the longer
  one; a count that goes back or is not given; check-ins that change meanwhile, by the longer of which
  it is late no more without having got through; looks that could not be made, whose time the next one
  makes up for; and the wrap of the clock.
- **The codes for why** (`notecardlink::statusCodes()`): the words in braces of the Notecard's status,
  each once and whole. Of several answers in one silence the newest that had any is told; one without
  codes leaves them as they are.
- **The client** (`checkNotecardLink()`, `askNotecard()`): a look every hour, which costs no radio
  time, and none while the Notecard does not answer, an update is staged or the battery is critical.
  What is asked of the Notecard and in which order, what the serial log says, and the watchdog's kicks
  before and after each request. A connection that failed, which `hub.status` gives as an error, is a
  silence like any other, and so is a `hub.status` without an answer; without the count nothing is
  known unless a session is open. No answer at all is an error `{io}` of the Notecard library's own.
- **The signal** (`readWeakSignal()`): only one bar, the fewest a signal gets, is weak. No bars are no
  reading.

The rules are in a header, which the test includes as it is. The functions are the client sketch's own
text: `../tools/lift_from_sketch.py` copies what the `Makefile` names out of the `.ino` file into the
build folder, and `tankalarm_signalIsWeak()` out of the Common library. A name that is no longer found
stops the build. `loop_pins.py` checks that `loop()` makes the look, once and after its health check.
What the lifted code calls is faked in the test: the Notecard (its answers, one that does not come,
and no memory for a request), the serial log, and the clock.

    make -C tests/host/notecard_link test

It builds twice and runs both: with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and plain
at -O2. How the daily report carries the signal and the time without contact is tested by
`panel_client`, and what the server makes of them by `client_power`.

Not covered: a real Notecard. That its count goes up at the end of each session, also of one in which
Notehub has nothing for it, is taken from Blues' documentation.
