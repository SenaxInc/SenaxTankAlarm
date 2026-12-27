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
- No backup was made by the clock. Only a save of the server's settings or of the PIN asked for
  one, so a changed client configuration, contact or calibration was in no backup until someone
  pressed Backup Now. An automatic backup that failed was told on the USB serial line alone.
- A backup uploaded each file as it stood, over the last copy that could be used: also one that
  a restore refuses (a 0 byte in it, a `.json` file that is cut), one that the server's own load
  had found damaged, and one that the server had just started anew after it had moved a damaged
  one aside.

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
- **`serviceDailyFtpBackup()`**: with "Daily backup" on, one backup a day at the time of day of the
  settings, begun ten seconds after the look that found the time (a look a minute), by the
  server's clock with its time zone and daylight time. None at a start, none for a time of day
  that passed while the switch or FTP was off, the server was paused or the clock was not set,
  none made up for after one that failed. A time of day, a zone or a kind of daylight time that
  is changed counts from the next look on: one that is still to come that day is used, also in
  the minute that comes next, and the time that was changed is not waited for any more, also in
  its last minute. A clock that is put forward past the time brings one backup, however many days
  it passed, and one that is put back waits for the time again. It is one backup with a save's
  that waits, whichever asked first, and Backup Now in the wait takes its place. Neither the
  switch of the backup after a save nor the daily email's time has a say, and a backup after a
  save is made while the server is paused.
- **A backup that runs at the daily backup's time** (`gFtpBackupSinceDailyLook`): over FTPS,
  Backup Now or the backup after a save that runs over the time of day is the day's, and the
  look after it asks for no second one and says so in the log; over plain FTP the same for a
  backup made since the last look, and not for one that a look has come after. A backup that
  sent a part counts. One that sent nothing does not (the FTP server not reached, every upload
  refused, FTP off), nor does a restore: the daily backup is then made. The mark of a backup is
  taken down by the next look whatever that look finds (the daily backup off, the clock not set,
  the first look of its kind), so it stands for no time of day of days later.
- **`writeFtpBackupMarker()`, `runFtpAutoBackupIfDue()`**: the daily backup saves no marker of its
  steps (the test counts the marker's saves: over FTPS two for the connection and two for each
  file in a backup that a save asked for, as before, and none in the daily one), and the marker is
  written again by the next backup that someone started.
- **`noteFtpAutoBackupResult()`**: each automatic backup's line in the dashboard's log, with its
  level: how many files went up, which did not, or why it failed, for the daily backup and for a
  save's by their own names.
- **The backup's look at each file** (`performFtpBackupDetailed()`, `ftpRestoredFileUsable()`): a
  file with a 0 byte in it, or a `.json` file that is not one whole JSON text, is not sent. It is
  counted and named as failed and the log says why, the FTP server's copy stays as it was, and a
  restore afterwards takes that copy. An empty file is refused by the upload, as before. Where
  the file is the cache of the client configurations, the clients' list and files, which a backup
  sends from memory, stay on the FTP server too (memory was read from that file, up to the 0
  byte of a line); another such file holds them back no more than it did.
- **A file that the server's own load found damaged** (`gStored[]`): no backup sends it, Backup
  Now neither, whatever its text looks like, and the log says so in its own words. Nothing of the
  server's is changed by that. A file that was not read, or of which nothing was saved, is sent
  as it reads. Where the cache of the client configurations is the damaged file, the clients'
  list and files stay on the FTP server too, in every backup; where the FTP server only refused
  the cache's upload, they are sent. (The sketch's backup saves the history settings and the
  panel estimates before it sends anything, which starts a damaged one of those two anew: it
  then goes by the next rule. That step, `prepareLocalBackupFilesForFtp()`, is a stand-in here
  that saves nothing, so each of the seven files is tested as one that stands damaged.)
- **A file that the server started anew** (`storeOfBackupFile()`, `gStoresStartedAnew`,
  `gFtpBackupUnattended`): for each file of the backup that has a store, with that store marked,
  the daily backup and the backup after a save leave the FTP server's copy as it is, count and
  name the file as failed, and say so in the log. Every other file is sent, also with every mark
  up. Where the store is the cache of the client configurations, the clients' list and files on
  the FTP server stay as well. Backup Now sends the file and takes its mark down, and no other;
  one that could not send it (the FTP server not reached, or that one upload refused) leaves the
  mark up. A restore takes down the mark of each file that it took, also of one whose own file
  was damaged when the restore came, and leaves the mark of a file that it did not take. The
  suite's stand-in for `storeMaySave()` sets the mark as the sketch's own does; that the sketch's
  own sets it, and when, is tested in `../panel_server`, which builds that function.
- **A file that was started anew and that no backup can send.** A backup sends no file of more
  than `FTP_MAX_FILE_BYTES` bytes, which the cache of the client configurations of a server with
  many clients is: the clients' list and files carry what it holds. With that cache marked, a
  backup that nobody started leaves the list and the files as they are. Backup Now sends them,
  passes the cache over as before, and ends the mark: if it did not, no Backup Now could, and the
  list would stay behind for good. That holds for each file with a store (one byte less, and the
  file is sent). A file that is not there, is empty or could not be read keeps its mark through
  Backup Now, and a file that is too large and was not started anew has nothing put away for it.
  A restore that rebuilt the cache from the FTP server's list of the clients ends the cache's
  mark, also where the backup has no file of the cache or one that it refuses; one that found no
  list, or none of the clients' files, leaves it. So does one to which the file of one client
  did not come while the server holds no copy of that client: the rebuilt cache has no line for
  it, the mark stays (also where the restore had taken the cache's own file), a backup after a
  save still leaves the list and the files, and the next restore, to which the file comes, ends
  the mark. A client that is kept from the copy held here has its line, and the mark ends. A
  cache that was started anew and is not there is held by its mark, with the list, in a backup
  that nobody started. (That a file is there and too large is what
  the sketch's `readFileToBuffer()` tells; this suite has a stand-in for it, and
  `../file_in_tmp` runs the sketch's own on files of the PC.)
- **The mark over a restart** (`takeUpStoresStartedAnew()`, `settleStoresStartedAnew()`): a start
  takes the mark up again for a file that holds what a person set (contacts, client
  configurations, calibration data, history settings) while its `.bad` is beside it, and says so
  in the log (a server with FTP off takes the mark up and says nothing, start after start; once
  FTP is on, the backup that passes the file over says it); not for a file that the clients fill
  again, and not from a `.unread`, a `.bad.old` or what a cut save left. So such a file stays out of the daily backup and the backup after a
  save over any number of restarts and days, and no such backup touches the `.bad`. Backup Now
  that sent the file, or a restore that took it, ends the mark and puts the `.bad` away as
  `.bad.old` (one is kept), and the next start takes no mark up. Neither does so for a file that
  it did not send or take. Where the `.bad` cannot be put away, the mark is down for this run,
  the log says what the next start will do, and that start takes it up once more. The two
  functions run here on stand-ins for the Common library's look at a path and its move aside;
  `../panel_server` runs them on the library's own, with files of the PC.

`loop_pins.py` reads the sketch's `loop()` and `setup()` for what the test cannot see, since it
makes the calls itself: in `loop()`, `serviceDailyFtpBackup()` and then `runFtpAutoBackupIfDue()`,
once each, as statements of `loop()`'s own block, in no branch of an `#if`, and behind no
`return`; in `setup()`, `takeUpStoresStartedAnew()` the same way, and before the restore that a
start can make. A sketch that no longer has them so stops the build.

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
functions tested here (`loop_pins.py` holds `loop()` to its two calls for the automatic backups,
and `setup()` to the one that takes the marks up).
The daily backup's switch and time of day in the settings file are tested in `../short_memory`,
and on the settings page and in what the server takes from it in `../server_pages`. The 65 s wait between the files of an FTPS backup only passes on the test's
clock.
