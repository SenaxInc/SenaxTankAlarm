# config_start

Host tests for what the client and the server do with their saved configuration at a start, and for the rule that follows from it: the defaults are not saved over a configuration that is there and could not be read.

The code under test is in the two sketches, in no header:

- in `TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino`, `ensureConfigLoaded()` (what a start does with the saved configuration) and `persistConfigIfDirty()` (the one place that saves the client's configuration);
- in `TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino`, `ensureConfigLoaded()`, `saveConfig()` (through which everything but the settings page saves the server's configuration) and `saveConfigOverUnread()` (the settings page's own save).

`../tools/lift_from_sketch.py` (python3) copies these functions out of each sketch by name when the suite is built, with the two `#define`s and the flags they use, into the suite's `build` folder. The names are listed in the suite's `Makefile`. So the test builds the sketches' own text. When a function is renamed, split or moved into a header, the script stops the build and names what it did not find: the lists in the `Makefile` must then follow the sketch. A function that starts to call something new needs a stand-in for it in the test.

What these functions call is faked in the test: the loaders answer what the test tells them (a configuration, none, or one that is there and could not be read), and the writers count their calls and can be made to fail. The two sketches use the same names, so each side has a namespace of its own. The loaders and the writers themselves are not run here: reading a saved file, and telling "nothing is saved" from "something is saved and was not read", is `tankalarm_posix_read_whole()` in the Common library, which `tests/host/file_in_tmp` tests. Two things are the loaders' own (`loadConfigFromFlash()` in the client, `loadConfig()` in the server): that they hand on what that reader says of a file it did not read, and that a file which was read whole and does not parse counts as unread too. No suite in this folder runs those lines.

## What it checks

A start that finds no configuration saves the defaults. A start whose configuration is there and could not be read (the file does not open, its read stops short, it does not parse) must not: the defaults would be written over a configuration that is still on the flash.

It checks that:

- a configuration that loads is used, and nothing is saved or said;
- where none is saved, the defaults are saved at once, and the client says truthfully whether that save went through;
- a configuration that could not be read is read again, `CONFIG_LOAD_ATTEMPTS` times in all with `CONFIG_LOAD_RETRY_MS` between the tries, and is used when a later try reads it;
- once a try has found one that it could not read, a later try that finds none is not believed: the defaults are still not saved;
- when no try reads it, the defaults run and are not saved, the flag `gConfigUnread` is up, and both the serial port and the device's own log say so;
- while that flag is up nothing saves: not a change that waits for its save on the client, and not `saveConfig()` on the server, whoever calls it;
- saving starts again once the flag is down. On the server a save lowers it only in `saveConfigOverUnread()`, and only when its write went through; a later load that reads the configuration (after a restore) lowers it too, and so does one whose first try finds none saved (the defaults are then saved). On the client it is `applyConfigUpdate()` that lowers it, for a configuration from the server: that function is not run here, the test lowers the flag as it does;
- the server starts paused whenever it runs on the defaults, and a later load that works does not lift that pause;
- the server drops a save that was still owed where the configuration turned out to be unread, and only there: it stays owed over a load that works and over one that finds none saved;
- the server does all of this again when the configuration is loaded a second time (after a restore).

## Running it

```bash
make -C tests/host/config_start test
```

The suite builds the test twice and runs both builds: with AddressSanitizer and UndefinedBehaviorSanitizer at `-O1`, and plain at `-O2`. It needs g++ or clang++ and python3, and no ArduinoJson. Each build ends with a line like `config_start: all 84 checks passed` (the number grows with the suite); a check that fails is printed with its line in `config_start_test.cpp`.

These are runs on a PC of the functions named above, with everything they call replaced. They show what a start does with each answer its loader can give. The handlers that call `saveConfig()` or `saveConfigOverUnread()` (the login, the PIN, the contacts page, the settings page, the backup) are not run here, and neither is the client's `applyConfigUpdate()`.
