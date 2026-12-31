# notecard_session

Host tests for the length of the Notecard's sessions with Notehub on the server and the viewer, which brings a Notecard that uses WiFi back to WiFi after an outage: `TankAlarm-112025-Common/src/TankAlarm_NotecardSession.h`, and `serviceNotecardSession()` in the server sketch (`TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino`) and in the viewer sketch (`TankAlarm-112025-Viewer-BluesOpta/TankAlarm-112025-Viewer-BluesOpta.ino`), which each `loop()` calls at every pass.

Why: the server and the viewer keep one session with Notehub open (`hub.set` with `mode` `continuous`). A Notecard Cell+WiFi uses WiFi first and falls back to cellular after one failed WiFi attempt. It tries WiFi again once an hour has passed since that failure, but only the next time it connects: in continuous mode it "doesn't drop a working cellular connection when the retry window passes" (Blues, [Connection Retry and Fallback Behaviors](https://dev.blues.io/support/connection-retry-and-fallback-behaviors/), read 2026-12-30), and the session had no time limit. On 2026-12-30 a server's network was away for three minutes after midnight, and its Notecard was still on cellular six hours later. Blues' answer is a session length, `hub.set` `duration` in minutes: when it has passed, the Notecard ends the session and starts a new one, and that one tries WiFi first.

The rules, which are all in the header:

- The length (`TANKALARM_WIFI_SESSION_MINUTES`, 240 minutes) is given only to a Notecard that uses WiFi. Each new session over cellular costs about 4 KB of data (Blues: a cellular Notecard in continuous mode connects over TLS, and "each TLS connection adds about 4KB of overhead"), and a Notecard without WiFi has nothing to go back to.
- Two signs say that a Notecard uses WiFi, and either is enough. `card.wifi` without arguments names an `ssid`: a network was set up by name. Or `card.status` says that the Notecard is on WiFi now: `connected` to Notehub, its WiFi radio on (`wifi`) and its modem off (no `cell`). The second sign is for networks given as a list (`card.wifi` with `text`, or Notehub's `_wifi` variable), which Blues stores "separately from the `ssid` and `password` arguments" and does not say `card.wifi` names; such a Notecard is seen as soon as it is on WiFi at one of the questions. The radio alone is no sign: it is also on while the Notecard offers its setup access point (`card.wifi` with `start`) or looks for the networks around it (`card.triangulate`), which a Notecard on cellular can do, and a length given then would stay.
- `hub.get` is asked first, and a Notecard that has the length is not given it again. Another length is replaced.
- The length goes alone in its `hub.set`, so the Notecard keeps its other hub settings.
- Nothing takes a length off a Notecard again (`hub.set` with `duration` -1 does): an answer read wrong would then end the way back for good. A Notecard that still names its network is given the length again at the next start.
- The Notecard is asked at the first pass after its settings were given and then every five minutes, until it uses WiFi and its sessions have their length. Not hourly: a Notecard with a list of networks is seen only while it is on WiFi, and one that was still connecting at the start would wait an hour, with no length if the WiFi failed in that hour. The watchdog is kicked before each request and after the last.
- A build that names 0 minutes switches all of it off: the Notecard is asked nothing and given nothing.

`../tools/lift_from_sketch.py` (python3) copies `serviceNotecardSession()` and the two variables it uses (`gNotecardAvailable`, `gNotecardSession`) out of each sketch by name when the suite is built. The test builds both copies, each in a namespace of its own, with the Opta's 32-bit `unsigned long` (`#define long int` around them), so that its clock wraps where the Opta's `millis()` does, against the header as it stands and a stand-in for the Notecard library (`stub/Notecard.h`). The stand-in's JSON reads as note-c's does (`JGetString()` gives `""` and never a null pointer, `JGetInt()` 0, `JGetBool()` false for a member that is not there; `JAddIntToObject()` a null pointer where it has no memory), its Notecard answers the four requests with Blues' sample answers, a Notecard that does not answer is the library's own answer with `{io}` in its `err`, and a null pointer is no memory. It keeps each request with everything it carries, and each kick, in the order they came.

The test calls `serviceNotecardSession()` itself, so `sketch_pins.py` checks what it cannot see: that each sketch includes the header once, after its own config header (`ServerConfig.h`, `ViewerConfig.h`, which can then name another length), that each `loop()` calls `serviceNotecardSession()` once, at its own level and with the pass's time, that nothing else calls it or asks the Notecard, and that the server's `initializeNotecard()` starts the question over (`gNotecardSession.startOver()`), which is how a Notecard whose settings were given anew is asked again. It reads the sketches as GCC does (`code_in_place()` of `../tools/lift_from_sketch.py`).

## What it checks

- A Notecard with a network set up by name is asked `card.wifi` and `hub.get` and given `hub.set` with `duration` 240 and nothing else, in that order, with a kick before each and one after; `card.status` is not asked, and what it would say makes no difference (on WiFi, on cellular, connected to nothing). At the next start it has the length and is given nothing. A Notecard with another length (15, 60, 239, 241, 1440) is given 240.
- A Notecard with no name to read back that is on WiFi is asked `card.status` too, and given the length. While it is on cellular at a later start it is given nothing, and keeps its length.
- Of the eight answers that `card.status` can give in `connected`, `cell` and `wifi`, each with what is not so left out and with it named `false`, only the one of a Notecard on WiFi leads to the length. A Notecard on cellular whose radio is on at every one of 48 questions (its setup access point left open, say) is never given one, and keeps one it has. One that is still trying WiFi at the first pass, connected to nothing, is seen at the next question.
- A Notecard with WiFi in it and no network (with `wifi` left out of `card.status`, and with it `false`), and one without WiFi at all (`card.wifi` answers with an error), are asked the two questions and no more. Over 48 questions a Notecard without WiFi that has a length, this one or another, keeps it: no `hub` request goes out.
- Over the whole run every `hub.set` carries the length and nothing beside it. None carries -1.
- A request that gets no answer, one with no memory for it and one with no memory for its answer, at each of the three or four requests: the outcome is "no answer", nothing is asked after it, the kicks are one before each request and one after, and every request and answer is freed. Five minutes later the Notecard is asked again and given the length; where it had taken the length and only the answer was lost, it is found to have it.
- No memory for the length itself: the `hub.set` is not sent without it (the Notecard would answer an empty one like one it took), the request is freed, and the Notecard is asked again five minutes later.
- An error that is no silence is not read as one: words that hold "io" without the braces, `card.wifi`'s error on a Notecard without WiFi. `hub.get` answered with an error leads to the length being given. `hub.set` answered with an error is a refusal, asked again every five minutes.
- When the Notecard is asked: at the first pass; five minutes after the last question and not a millisecond sooner; across the wrap of the 32-bit clock; never again once the length is there (60 days of passes, across the wrap), until the settings are given anew; at once after that, also right after a question.
- The words for the serial log, each outcome's text with the build's length in it, each no longer than the 159 characters the server's log keeps (also with a ten-digit length), cut and ended in a room too small, and nothing written into no room.
- The server's `serviceNotecardSession()`: asks at the first pass and logs the outcome once, to the serial port and to its log with the source `notecard`, as `info`, or as `warn` for no answer and a refusal; asks nothing in 60 days of passes after that; asks every five minutes while there is no WiFi and logs that once; logs again when the outcome changes; asks nothing while the Notecard is marked unavailable, and asks at the first pass after.
- The viewer's `serviceNotecardSession()`: the same, printed to the serial port.
- A build that names another length (60 minutes) gives that one, and says so in its words. A build that names 0 asks the Notecard nothing and logs nothing, whatever the Notecard is, in a day of passes of either sketch. A build that names 1 or 14 does not compile: the Notecard takes no length under 15 minutes.

142 mistakes planted one at a time in the header and the two sketches (each comparison, each request's name and member, each of the three parts of "on WiFi now" left out, turned round or misnamed, each early return, a kick left out, an answer or a request not freed, the five minutes, the off switch, the texts and their figures, the log's level and source, the calls in `loop()` and `initializeNotecard()`, the header included before the config header) stop the suite, all but one that changes nothing a Notecard can answer (a named network counted before the library's own no-answer, which never names one). The test's checks stop 120 of them, `sketch_pins.py` 16, a crash one (a kick that is a null pointer, called), and the builds that have to be refused or made the last four (a length of 14, or of 1 to 14, allowed; 0 refused).

## What it cannot check

The Notecard here is a stand-in written from Blues' documentation. No real Notecard has run this code yet. Four things only a Notecard can show:

- whether a length given while a session is open counts for that session, or only from the next one (if only from the next, the first return to WiFi after an install needs one restart of the Notecard, by a power cycle);
- what `card.wifi` answers on a Notecard whose networks were given as a list, and whether `card.status` then says `connected` and `wifi` and no `cell` while it is on WiFi;
- whether `hub.get` names the length (Blues' API reference says it does; if it did not, the length would be given again at every start, which changes nothing else);
- how the six session ends a day show in Notehub.

The serial log's line at a start says which case a server is in.

## Running

```bash
make -C tests/host/notecard_session test
```

The `Makefile` runs `sketch_pins.py`, checks that a length of 1 or 14 minutes is refused, then builds the test four times, with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, plain at -O2, plain at -O2 with a length of 60 minutes, and with the sanitizers and a length of 0, and runs each. It needs no ArduinoJson.
