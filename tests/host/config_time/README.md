# config_time: the time a config is sent with, and the server's config ACKs

The server stamps each config it sends a client with a time, `_ts`, and the client sets aside a
config whose time is not later than that of the config it holds (`configEpoch`, saved in the
client's config file with the config). That keeps a config that is delivered late from replacing a
newer one. Until S-T03 (CODE REVIEW/TODO.md; review notes H-01 and M-42) the server sent its clock
with a fraction of a second, which the client read as 0, so no config was ever set aside. The
server also took any config ACK as an answer for the config it holds, so an ACK for an older
config could mark a newer pending one failed or applied.

This suite tests the code that now does it:

- **Client** (`pollForConfigUpdates()`, `sendConfigAck()`): `_ts` is read in whole seconds whether
  it comes whole or with a fraction (a server before S-T03), in any form a JSON number takes; no
  `_ts`, or one below 1 or above what `configEpoch` holds, is no time and the config is applied. A
  config whose second is not later than the one held is set aside and answered as before, and its
  note stays in `config.qi` until that answer is queued (the next poll takes it again; a newer note
  behind it waits). While the config held is not saved (`gConfigDirty`), one set aside is not
  answered, since an "applied" would end the server's sending of a config that a restart would
  lose; its note goes, and a newer one behind it is taken. An applied config's time is kept in
  `configEpoch` with the config marked to be saved.
- **Server** (`nextConfigDispatchEpoch()`, `dispatchClientConfig()` with
  `cacheClientConfigFromBuffer()`, `sendConfigViaNotecard()`, `dispatchPendingConfigs()`,
  `handleConfigAck()`): each config sent to a client goes with a whole second, at least a second
  after the one before, also when two leave within one second, the clock went back, or the clock
  is not set (after a restart); with no time (0) only while the clock is not set and the client
  has had no config with a time. The time is in the cache file before its note goes (the test's
  `saveClientConfigSnapshots()` keeps what a restart would bring back), so a config sent after a
  restart goes after the last one sent. The Notecard writes a whole number as an integer, which a
  client before S-T03 reads too (checked on the note's text). An ACK changes the server's record
  of the config only when it names the version the server holds: one for another version, or for
  none, is logged and changes nothing (no status, no time, no prune, no save, no entry on the
  Transmission Log). One that counts is on the Transmission Log as "applied", or as "failed" with
  what the client says of it. `/api/clients`
  gives the time as an integer (`addEpochSeconds()`): ArduinoJson would write a whole time that a
  float holds exactly, one in 128, with 7 digits. A new config goes to the cache file in one save,
  with its version, pending flag and time: its payload is not saved alone before them. It is kept
  and sent whole or not at all: each request for memory is refused in turn, once alone and once
  with all that follow, and the config before it then stays as it was. (A client takes a sensor
  that is missing from its config for one that was removed.)
- **Both**: the server's notes, as the Notecard writes them, go into the client's inbox: two configs
  sent within one second are both applied, in order, and the first one delivered again late is set
  aside, and its ACK does not touch the server's record of the newer one. The config a client holds
  and has not saved, sent again as it is, gets no answer, and the server keeps it pending. Configs
  sent after a restart, before the clock is set, and after a clock that comes back behind a time
  sent before, are all applied, in order. After a restart right after any save made for a new
  config, the client gets it when the server sends it again: by the hourly retry, alone or after
  the page's retry, whose answer reaches the server first.

The code under test is the sketches' own text: `../tools/lift_from_sketch.py` copies what the
`Makefile` names out of the two `.ino` files into the build folder, and the test includes it. A
name that is no longer found stops the build. What the lifted code calls is faked in the test: the
Notecard (its `config.qi` inbox, and a `note.add` that can answer an error, nothing, or not be
made), the J functions, the clock, and the server's helpers, which count their calls.
`ClientConfigSnapshot` and the few types the server code uses are written out in the test as the
sketch has them; a field the lifted code comes to use and the test does not have fails the build.

    make -C tests/host/config_time test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3

It builds twice and runs both: with AddressSanitizer, UndefinedBehaviorSanitizer and
float-cast-overflow at -O1 (a double out of the range of a `uint32_t` gives 0 on a PC and the
highest value on the Opta's ARM core; the sanitizer stops at it), and plain with `-Werror` at -O2.
`CLIENT=` and `SERVER=` take other sketches, and `BUILD_DIR=` another build folder, to run the
suite on another branch's code.
