# note_buffer

Host tests for the client's note buffer: the notes that could not be sent to the Notecard and wait on the flash, in `/cfg/pending_notes.log`, to be sent later.

The code under test is in the client sketch, `TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino`, in no header:

- `bufferNoteForRetry()` adds a note to the buffer,
- `flushBufferedNotes()` sends the buffered notes and rewrites the buffer with those that were not sent, reading the buffer line by line through `readNoteBufferLine()`,
- `pruneNoteBufferIfNeeded()` drops the oldest notes of a buffer that has grown past `NOTE_BUFFER_MAX_BYTES`,
- `recoverOrphanedTmpFiles()` is what a start does for the buffer, and for the client's configuration and firmware marker, which are written through a `.tmp` as well (the solar state, on the FAT volume, is left out on purpose: see the list in the function).

`../tools/lift_from_sketch.py` (python3) copies these functions out of the sketch by name when the suite is built, with the `#define`s and the two variables they use, into the suite's `build` folder. The names are listed in the suite's `Makefile`. The test compiles that copy with the Common library's `TankAlarm_Platform.h`, on a stub of the little of `Arduino.h` that the code needs (`stub/Arduino.h`). So the test builds the sketch's own text. When a function is renamed, split or moved into a header, the script stops the build and names what it did not find: the lists in the `Makefile` must then follow the sketch. A function that starts to call something new needs a stand-in for it in the test.

## What it checks

A flush or a prune rewrites the buffer through `/cfg/pending_notes.tmp`, which takes the buffer's place in one rename. The suite runs the functions against real files in a folder on the PC and makes each file call fail in the ways LittleFS on the Opta fails: an open, a read of the buffer partway (also one that hands on a part of a line, and a seek that leaves a read error behind, as the Opta's C library does), a write or the close of the rewrite (what the flash then holds of the rewrite is what it held before; a write fails for lack of room or with an I/O error, every time or once), the close of a note's append (the note is on the flash, and the next file call is shown the buffer as it was before the note: LittleFS's view of the folder one change earlier), a rename (also one that moves the file and then reports a failure), a removal, and a `stat()` that cannot tell whether a file is there. The Notecard is a fake that takes so many notes and then refuses, and `millis()` is the test's to set.

It checks that:

- notes are sent in the order they were queued, each to its file and with its `sync` flag, and a flush that sends a part keeps the rest;
- a buffer that is left only in its `.tmp` is put back in place and sent, and while that cannot be done no new buffer is started beside it and nothing is written over it;
- where the first look at the buffer fails, it is made once more before a note is dropped or a flush is put off (after a file call that failed, LittleFS can fail the next one with the flash at rest); where it fails twice, or where the look that is made once more after "the buffer is there" fails (next point), the note is dropped and nothing is written, and a flush is put off;
- "the buffer is there" is asked once more before a note or a flush goes by it: the look that says so can be the call right after one that failed (a note that was dropped just before), and can then be told of the folder as it was one change earlier, with a buffer that has been taken away since. A `.tmp` that is all there is then goes into the buffer's place first, and the note behind its notes;
- a start removes a `.tmp` that lies beside the buffer without reading it, puts one that is all there is in the buffer's place, and leaves both alone where it cannot tell which case it is;
- a `.tmp` with nothing in it is no copy of the buffer: it is told by the size `stat()` gives, removed at a start, and holds no note back;
- a rewrite that did not take every note it was meant to keep does not take the buffer's place (until the wait below is at its longest): the buffer stays, and the notes go out again with a later flush;
- a read of the buffer that fails ends the reading at once: what it left is not sent or kept as a note, and the buffer is not read or sought in again before it is closed;
- after a pass that left the notes it sent in the buffer, the flush waits before it tries again (`NOTE_FLUSH_RETRY_MS`, doubling up to `NOTE_FLUSH_RETRY_MAX_MS`), so that a fault that stays does not send the same notes at every publish, and once the wait is at its longest a rewrite that lacks notes takes the buffer's place, and a line on the serial port says so once that is done, so that a read or a write that keeps failing holds nothing for ever (a rename or a removal that keeps failing is not given up: the buffer then stays until a restart; and the wait tells how long the passes have left their notes in the buffer, not why, so after renames that failed for that long the first rewrite that lacks notes is taken as well);
- after a write of the rewrite that failed, the folder is looked at with `stat()` before the rewrite is closed (its close writes the file's entry in the folder);
- after a read of the buffer that failed, what comes next goes by the rewrite. One that nothing was written to in this pass is closed at once, and the folder is looked at after the close: a read of a file's bytes leaves LittleFS's view of the folder alone, that close writes no data, and the file's entry only where a `.tmp` with bytes was there before the pass (none where the `.tmp` is new or was empty), and where it writes the entry, a look that failed before it would have it write the folder back one change. One that notes were written to (in a prune: a part of the copy) is closed after a look at the folder: its close begins by writing them out, for which LittleFS reads the folder anew whatever a look left behind, and reads of the flash that fail tend to come together, so the look takes the next one, which would otherwise fall into that write's search for a free block;
- after a read or a close that failed, the folder is looked at before anything is removed or renamed, unless a look before the close and the close itself both went through; where the last of these looks fails too the pass changes nothing more: no removal, no rename, and nothing is given up; a flush in which nothing failed makes none of these looks;
- a prune looks at the folder before it opens the buffer, and opens nothing where that look fails: it reads the buffer to write it back, and right after a note's close that failed an open would read the buffer without that note and the rewrite would lose it; a flush that comes next begins with a look as well;
- a prune keeps the newest notes, from the start of a whole note, and keeps the buffer as it is when its copy fails.

Besides these cases, the test watches every file call for what the firmware must never do with the two files: open a `pending_notes.tmp` to read it, write one while there is no buffer beside it, start a new buffer beside one that is all there is, rename anything but the `.tmp` into the buffer's place, rename or remove a file that is open, read the buffer again after a read of it failed, change the folder (a rename, a removal, an open that writes, the close of a rewrite) or open the buffer to read it right after a call that failed (an open, a `stat()`, a rename, a removal, a read of the buffer, a write or the close of a rewrite, the close of a note's append), leave a file open, or make a third file. The close of a rewrite is held to this by what the rewrite holds, and nothing else that changes is let through after a call that failed. Right after a write that failed it is never let through. Right after a read of the buffer that failed it is let through only where nothing was written to the rewrite (there a look in between is what must not be made). Right after a `stat()` that failed it is let through only where something was written to the rewrite or a write of it had failed (the look was called for, and the stream has to be freed whatever the look answered).

## Running it

```bash
make -C tests/host/note_buffer test
```

The suite builds the test twice and runs both builds: with AddressSanitizer and UndefinedBehaviorSanitizer at `-O1`, and plain at `-O2`. It needs g++ or clang++ and python3, and no ArduinoJson. Each build ends with a line like `note_buffer: all 345 checks passed` (the number grows with the suite); a check that fails is printed with its line in `note_buffer_test.cpp`.

These are runs on a PC, with the file system's failures made by the test. They show what the code does with each answer a file call can give; they do not show which of those answers an Opta gives in the field.
