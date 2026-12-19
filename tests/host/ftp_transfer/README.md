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

This suite tests the code that now does it:

- **`ftpUploadFile()`, `ftpPutUploadInPlace()`, `ftpUploadPartPath()`**: a file goes to
  `<name>.part`, the server is asked for its size (`SIZE`), and `RNFR`/`RNTO` give it the name. A
  size other than what was sent ends the upload with the old file still under the name. A server
  that does not rename onto a file that is there is asked to delete the old file, only after it
  told that it holds all of the new one, and to rename again. A server that renames nothing, or
  that tells no size and does not rename onto a file, gets the file straight onto its name as
  before, is asked for its size after that, and the `.part` copy is deleted.
- **`ftpDownloadFile()`**: what a download brought is compared with the size the server tells.
  It answers whether all of the file came (`FTP_DOWNLOAD_OK`), nothing did (`FTP_DOWNLOAD_NONE`),
  or something came that is not known to be all of it (`FTP_DOWNLOAD_CUT`).
- **`ftpRestoredFileUsable()`, `ftpIsWholeJson()`**: a restore does not take an empty file, nor a
  `.json` file that is not one whole JSON object or array. (The check looks for the text's end. It
  is no judge of every rule of JSON.)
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
  that came short leaves the cache as it is, and a client's configuration that is cut, has a line
  break in it or is longer than a snapshot holds does not take a line of the cache.
- **`ftpJobBegin()`, `ftpJobEnd()`, `serviceTransferWatchdog()`, `ftpGuardTick()`** and the rest of
  the guard: while an FTP job runs the web server's listener is closed and a ticker kicks the
  watchdog, `FTP_GUARD_KICKS` times at most after the sketch's own last kick. A connect that is
  held for 31 s is carried whenever in the ticker's turn it begins, and a call that never returns
  is still ended, 65 to 70 s after the sketch last ran.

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
  tells sizes, renames, renames onto a file that is there, deletes: 16 kinds). It can lose any one
  reply in four ways (the connection goes before the command is done, or after it; the reply never
  comes; the reply comes late), cut any transfer after a part (saying 226 or 426, with the
  client's write taking all bytes or not, or saying nothing more), refuse a data connection or a
  `STOR`, be off (with the connect held for a time), and it keeps the story of one file's name:
  every state the name was in, and whether a delete or a direct `STOR` came before the server had
  refused to rename.
- **Two ways to it.** A stand-in for `EthernetClient`, byte by byte, which the sketch's plain FTP
  code drives. And a stand-in for the FTPS library's `FtpsClient` with the calls the sketch makes,
  which keeps the rule the library gives: a call that fails has either closed the session
  (`ftpsIsSessionDead(lastError())`) or left it open with every reply read. It can fail a download
  that fills the room it is given, as library 0.3.0 does.
- **A clock** that only the test moves (nothing sleeps), with a watchdog of 30 s and the
  `mbed::Ticker` that the guard uses, both run by that clock.

The upload test runs `ftpUploadFile()` over both ways, against each of the 16 kinds of server, with
and without an old file under the name, with each reply lost in each of the four ways, each
transfer cut, each data connection and each `STOR` refused. After every run it checks what the name
holds (on success the new file, all of it; on failure what it held, or the new file), that the old
file was deleted only after the server told that it holds all of the new one, that nothing but the
rename touched the name on a server that renames, that the session is open and in step or ended,
and that a lost reply was waited for once. The download test runs `ftpDownloadFile()` over both
ways against a server that tells sizes and one that does not: each reply lost in each way, the
transfer cut after a part (with the server saying 226, 426, or nothing more), no such file, no data
connection, and files around the end of the room that was given. After every run it checks that
the buffer holds all of the file or the length is 0, and that nothing was written past the room.
The backup and the restore run whole, over both ways, against a server that was never used, one
that holds the backup before, one that loses the connection in the middle, and one that is off.

The server's own files (`readFileToBuffer()`, `writeBufferToFile()`, `serverWriteFileAtomic()`)
are a map in the test, which can refuse a write or a read.

    make -C tests/host/ftp_transfer test ARDUINOJSON_DIR=/path/to/ArduinoJson/src   # v7.4.3

It builds twice and runs both: with AddressSanitizer and UndefinedBehaviorSanitizer at -O1, and
plain with `-Werror` at -O2. `SERVER=` takes another sketch, and `BUILD_DIR=` another build folder,
to run the suite on another branch's code.

Not covered: a real FTP server, a real network and an Opta (the suite shows what the sketch asks
for and how it takes each answer, not how a given server answers). The FTPS library itself: its
stand-in keeps the rule the library gives, which library 0.3.0 breaks in places (a reply that
comes late is read by the next command). `archiveMonthToFtp()`, `loadArchivedMonth()`,
`archiveClientToFtp()` and the handlers of the web pages are not lifted, as they need much of the
sketch around them; they call the functions tested here. The 65 s wait between the files of an
FTPS backup is unchanged and only passes on the test's clock.
