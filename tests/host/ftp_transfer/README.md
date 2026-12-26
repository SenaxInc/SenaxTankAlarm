# ftp_transfer: the server's FTP and FTPS transfers (backup, restore, archives)

The server keeps a backup of its files on an FTP or FTPS server, restores them from there, and
stores a month's history and a removed client's records there. Until this suite's change:

- An upload went straight onto the file's name (`STOR`). One that was cut on its way left a short
  or an empty file in the place of the last good backup, and counted as failed at best.
- A restore wrote whatever it retrieved over the server's own file, without a look at it, so the
  empty file of a cut upload replaced a good local file.
- A restore read each file into 2,048 bytes of its own while a backup uploads up to
  `FTP_MAX_FILE_BYTES` (24,576): a larger file was backed up and never restored. The loader of a
  month's history had 16,384 bytes, the one of a removed client's archive 8,192.
- A client's configuration that the server did not take was passed over without a word, and the
  backup told of success.
- A folder path was made with one `MKD`, which a server refuses while the levels above the last
  are not there: the first backup onto a server that was never used stored nothing.
- A plain FTP command whose reply did not come in time left the session open, and the late reply
  was read as the next command's.
- A connect to an FTP host that is off returns when the network stack gives up, after up to 31 s
  with nothing of the sketch running. The watchdog's 30 s end before that.
- The restore, the month's archive, a removed client's archive and the page that reads the
  archive left the web server listening, which takes one of the Opta's four sockets.
- The backup that a save asks for ("Auto-backup on save") began in the pass of `loop()` that
  answered the save, with the listener closed for all of it, so the request that a page sends
  right after a save was turned away. The settings page's Test Connection saves the form, then
  asks for the test, and showed "Failed to fetch" whenever the switch was on.

This suite tests the code that now does it:

- **`ftpUploadFile()`, `ftpPutUploadInPlace()`, `ftpUploadPartPath()`, `ftpPathWithSuffix()`**: a
  file goes to `<name>.part`, the server is asked for its size (`SIZE`), and `RNFR`/`RNTO` give it
  the name. A size other than what was sent ends the upload with the old file still under the
  name. A server that does not rename onto a file that is there has the old file renamed to
  `<name>.prev`, the new one renamed to the name, and the old one removed: the file under the name
  is never deleted. A server that renames nothing gets the file straight onto its name as before,
  is asked for its size after that, and the `.part` copy is deleted. What an earlier upload left
  is cleared away where it is in the way: a `.part` file on a server that takes no `STOR` onto a
  file that is there (the upload is then made once more), and an older `.prev` copy, that one only
  after the server has told the size of the file under the name. With the name free that copy is
  the one copy of the old file (an upload lost its connection between its two renames), and two
  refused renames do not say which it is: a server that tells no size keeps the copy and gets the
  file straight onto the name.
- **`ftpDownloadFile()`**: what a download brought is compared with the size the server tells.
  It answers whether all of the file came (`FTP_DOWNLOAD_OK`), nothing did (`FTP_DOWNLOAD_NONE`),
  or something came that is not known to be all of it (`FTP_DOWNLOAD_CUT`).
- **`ftpRestoredFileUsable()`, `ftpIsWholeJson()`**: a restore does not take an empty file, nor a
  file with a 0 byte in it (no file of the backup has one, and the loaders take a line, or all of
  the text, to end at such a byte), nor a `.json` file that is not one whole JSON object or array
  with nothing but blanks after it. (The check looks for the text's end. It is no judge of every
  rule of JSON.)
- **`ftpMakeDirs()`**: each level of a folder path is asked for in turn.
- **`ftpSendCommand()`, `ftpStoreBuffer()`, `ftpRetrieveBuffer()`, `ftpConnectAndLogin()`** (plain
  FTP): a step that fails has either ended the session or left it with no reply owed, and a
  session that has ended answers at once.
- **`ftpRemoteSize()`, `ftpRemoteRename()`, `ftpRemoteDelete()`, `ftpRemoteMakeDir()`,
  `ftpRemoteSessionLost()`, `ftpParseSizeReply()`**: one step each, over either way.
- **`buildRemotePath()`**: a path that does not fit its buffer is no path (empty), where it used to
  be cut to fit, which is the name of another file.
- **`performFtpBackupDetailed()`, `ftpBackupClientConfigs()`**: every file through its `.part`
  name, the folders level by level, each client's configuration and the list of clients counted
  when stored and counted and named when not, and nothing more tried after the connection is lost.
- **`performFtpRestoreDetailed()`, `ftpRestoreClientConfigs()`**: only a file that came whole and
  is usable replaces the local one, the largest file of a backup comes back, a list of clients
  that came short, or has a 0 byte in it, leaves the cache as it is, and a client's configuration
  that is cut, has a line break, a tab or a 0 byte in it (`ftpIsOneLineField()`, over all of what
  came and not up to the first 0), or is longer than a snapshot holds does not take a line of the
  cache. What the server itself writes for a configuration has none of them, whatever a text in
  it holds, and is taken.
- **`ftpSafeUid()`, `clientConfigRemotePath()`**: a client's configuration is stored under its UID
  with `_` for the `:`, which a Windows server refuses. A backup of older firmware has the `:`: such
  a file is taken where the server has none of the new name, and not where that one is there and did
  not come.
- **`takeRestoredFile()`, `restoreContacts()`, `restoreHistorySettings()`,
  `restoreSensorRegistry()`, `restoreClientMetadata()`**: what memory holds of a restored file is
  brought up to it, where the next save used to write the old copy back over the file. The sketch's
  own loaders and savers run here on files in memory: a server on a new board that has heard one
  client, a server that has gone on for days since its backup (its later readings, opt-outs, last
  archive), lists of opt-outs that are full, a file that does not come, one of another kind, own
  contacts that do not read, own sensors and clients that do not read, and more sensors than the
  registry holds. What was forecast for a client's site goes with its place: the server's own
  forecasts stay for a place that it keeps, the backup's come with a later place more than a quarter
  of a degree away, or where the server has none. Each file is written once, with what the server
  knows better already in it, so a restart right after the restore finds what memory had. A file is
  taken whole or not at all: the restore runs once for each request for memory that it makes, with
  that one refused, and once more with all those after it refused too, and once for each file that
  cannot be written. A file that is named as failed has then left the server's own file and what
  memory holds as they were.
- **`noteClientSignal()`** beside it: a weak signal in the backup, or in a daily report that comes
  late, is no news to a server that has a later report of the client, whatever that one said, and
  also when the server has restarted since.
- **The mark that a client's silence was told of** (`staleAlertSent`) beside it: the server's own
  mark stays for a client that it knows, whichever way the backup's says, and the backup's is
  taken for a client that only the backup knows; what the restore saved says the same after a
  restart (`../silent_client` has what the mark is for).
- **`ftpJobBegin()`, `ftpJobEnd()`, `serviceTransferWatchdog()`, `ftpGuardTick()`** and the rest of
  the guard: while an FTP job runs the web server's listener is closed and a ticker kicks the
  watchdog, `FTP_GUARD_KICKS` times at most after the sketch's own last kick. A connect that is
  held for 31 s is carried whenever in the ticker's turn it begins, and a call that never returns
  is still ended, 65 to 70 s after the sketch last ran.
- **`armFtpAutoBackup()`, `ftpAutoBackupDue()`, `runFtpAutoBackupIfDue()`**: the backup that a save
  asks for begins `FTP_AUTO_BACKUP_DELAY_MS` (10 s) after the last save that asked for it, and the
  listener stays open until then; saves in a row give one backup, of what the last one left; a
  backup that runs in the wait (Backup Now, `performFtpBackupDetailed()`) takes its place, also
  one that ends before it sends anything; one that fails says so on the serial line and is not
  tried again. The test calls these as the settings handler and `loop()` do.

## How it runs

The code under test is the server sketch's own text: `../tools/lift_from_sketch.py` copies what
the `Makefile` names out of the `.ino` file into the build folder, and the test includes it. A name
that is no longer found stops the build. That script takes functions, `#define`s and one-line
variables. The suite's own `lift_blocks.py`, which reads the sketch as that script does, takes the
rest the same way: the structs (`ClientConfigSnapshot`, `FtpSession`, `FtpResult`,
`BackupFileEntry`, `FtpJobScope`) and the table of the backup's files, `kBackupFiles[]`. So a file
that is added to the table is in the test's backups and restores at the next build, and
`FtpJobScope` and `FtpResult::addFailedFile()` are tested as the sketch has them. The `#define`s
are lifted into a file of their own, which the test includes before the structs, since those take
their sizes from them. Only `ServerConfig` is the test's own, with the FTP fields alone (the
sketch's has many more): a field that the lifted code comes to use and the test does not have
fails the build.

What the lifted code talks to is in the test:

- **One FTP server in memory**: its files and folders, and what kind of server it is (whether it
  tells sizes, renames, renames onto a file that is there, deletes, takes a `STOR` onto a file
  that is there: 32 kinds). It can lose any one reply in four ways (the connection goes before the
  command is done, or after it; the reply never comes; the reply comes late), cut any transfer
  after a part (saying 226 or 426, with the client's write taking all bytes or not, or saying
  nothing more), refuse a data connection, a `STOR` or a rename onto a name that is free, be off
  (with the connect held for a time), and it keeps the story of one file's name: every state the
  name was in, whether the file under it was asked to be deleted, and whether it was moved aside
  or written straight onto before the server had refused to rename.
- **Two ways to it.** A stand-in for `EthernetClient`, byte by byte, which the sketch's plain FTP
  code drives. And a stand-in for the FTPS library's `FtpsClient` with the calls the sketch makes,
  which keeps the rule the library gives: a call that fails has either closed the session
  (`ftpsIsSessionDead(lastError())`) or left it open with every reply read. It can fail a download
  that fills the room it is given, as library 0.3.0 does.
- **A clock** that only the test moves (nothing sleeps), with a watchdog of 30 s and the
  `mbed::Ticker` that the guard uses, both run by that clock.

The upload test runs `ftpUploadFile()` over both ways, against each of the 32 kinds of server, with
and without an old file under the name, and with and without what earlier uploads left under the
two other names, with each reply lost in each of the four ways, each transfer cut, each data
connection, each `STOR` and the renames onto the name refused, and with each reply lost again
while a rename onto the name is refused. (A leftover that changes nothing of what is sent is run
once, without the faults.) After every run it checks what the name holds: on
success the new file, all of it; on failure what it held, or the new file, or, between the two
renames on a server that does not rename onto a file, nothing, with the old file under `.prev` and
all of the new one under `.part`. It checks that the file under the name was never asked to be
deleted, that it was moved aside only after the server had refused the rename and while it held
all of the new file, that an older `.prev` copy was asked to be removed only after the server had
told the client that the name holds a file (on every kind of server, also one that tells no size),
that with the name free the copy under `.prev` stayed as it was whatever became of the upload, that
nothing but the rename touched the name on a server that renames, that the session is open and in
step or ended, and that a lost reply was waited for once. Whether an upload ends well when nothing
is lost is compared with the test's own account of what each kind of server lets be done. One more
test sends every command of an upload and of a download with the longest path it can have, and
compares what the server was sent line by line: a path that is cut on its way is the name of
another file. The download test runs `ftpDownloadFile()` over both
ways against a server that tells sizes and one that does not: each reply lost in each way, the
transfer cut after a part (with the server saying 226, 426, or nothing more), no such file, no data
connection, and files around the end of the room that was given. After every run it checks that
the buffer holds all of the file or the length is 0, and that nothing was written past the room.
The backup and the restore run whole, over both ways, against a server that was never used, one
that holds the backup before, one that does not rename onto a file, one that takes no file over
another and holds what cut backups left, one that loses the connection in the middle, and one that
is off.

`archiveMonthToFtp()` and `archiveClientToFtp()` run whole too, with a month's readings and a
client's records of the test's own. A sensor whose readings of the month are no longer all in
memory is summed up from its daily summaries, and so are those of sensors that were replaced in the
month, up to the 255 that have a place. An archive that is due and cannot be stored is told, with
the reason in the server's log; one that is not due (FTP off, a client heard for less than 30 days)
is no failure.

The last sensor or client that is removed leaves an empty registry behind: its file is written
with no records, so that a restart does not bring the removed ones back.

The server's own files (`readFileToBuffer()`, `writeBufferToFile()`, `serverWriteFileAtomic()`)
are a map in the test, which can refuse a write or a read.

    make -C tests/host/ftp_transfer test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3

It builds twice and runs both: with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and
plain with `-Werror` at -O2. `SERVER=` takes another sketch, and `BUILD_DIR=` another build folder,
to run the suite on another branch's code.

Not covered: a real FTP server, a real network and an Opta (the suite shows what the sketch asks
for and how it takes each answer, not how a given server answers). The FTPS library itself: its
stand-in keeps the rule the library gives, which library 0.3.0 breaks in places (a reply that
comes late is read by the next command) and 0.4.0 keeps. `loadArchivedMonth()`, the handlers of the
web pages and `loop()` are not lifted, as they need much of the sketch around them; they call the
functions tested here. The 65 s wait between the files of an FTPS backup only passes on the test's
clock.
