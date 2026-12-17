# update_watch

Host tests for the client's firmware update watch, which a press of the front-panel USER button starts: `checkUserButton()`, `startUpdateWatch()` and `runUpdateWatch()` in the client sketch, `TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino`, with the part of `loop()` that runs the firmware update checks.

A press that the button takes (not within 30 s of the last one) forces a `hub.sync`, as it did before, and starts the watch: `loop()` then looks for a firmware update (`checkForFirmwareUpdate()`) at once, once a minute for 30 minutes, and once more in the first pass after they are up (its last look), in any power state, and applies the first one it finds (`enableDfuMode()`). The last look finds an update that the Notecard got ready after the look before: in CRITICAL_HIBERNATE, whose passes are 5 minutes apart and which the watch does not wake more often, it looks at each pass, so that can be minutes. The watch ends at the first update it finds, whether the staging works or not, so an update whose staging fails is not tried again each minute; another press tries it again. It ends at its last look too, and without it when the Notecard does not answer in that pass. A press while the Notecard does not answer starts the watch all the same, and the watch looks once the Notecard answers again. A look stands for the check that `loop()` makes in that power state, which counts its time from it: the hourly check in NORMAL and ECO, the daily one in LOW_POWER and CRITICAL_HIBERNATE. So that check does not look again in the pass in which the watch looked, which after a staging that failed would try the same update a second time, nor while the watch goes on.

Why: before, the press only synced, and the client looked for the update that the sync brought at its next hourly check (an hour after its start at the earliest), or its next daily one in LOW_POWER and CRITICAL_HIBERNATE.

`../tools/lift_from_sketch.py` (python3) copies `checkUserButton()`, `startUpdateWatch()`, `runUpdateWatch()`, `initializeUserButton()`, `dfuKickWatchdog()` and `getPowerStateSleepMs()` out of the sketch by name when the suite is built, with the variables and `#define`s that they and the part of `loop()` use, and `SOLAR_INBOUND_INTERVAL_MINUTES` out of the Common library's `TankAlarm_Config.h`. The names are listed in the suite's `Makefile`. `extract.py` (python3) copies the sketch's `PowerState` enum, and the part of `loop()` from its call of `runUpdateWatch()` to its call of `persistConfigIfDirty()` (the watch, then the hourly and the daily check) as the function `dfuPass(now)`. It also checks what the test goes by: `loop()` reads the button before that part, only `checkUserButton()` starts the watch and only `loop()` runs it. Each marker is looked for in the code alone and must be there exactly once, so a change to the sketch that moves one stops the build.

The test builds that code as the Opta's build is made (mbed, with the watchdog and `BTN_USER`), with the Opta's 32-bit `unsigned long` (so its times start over after 49.7 days as the client's do), on a stub of the little of `Arduino.h` that it needs (`stub/Arduino.h`: `F()`, a `Serial` that keeps what is printed, the button's pin and the time), with stand-ins for:

- the Notecard library, which keeps the names of the requests in order;
- `checkForFirmwareUpdate()`, which keeps the time of each look and sets `gDfuUpdateAvailable` as the sketch's does: an update that the Notecard has ready is available, one it is still downloading (until a time the test sets) or does not have is not;
- `enableDfuMode()`, which keeps the time of each try and restarts the client into the update, or fails, clears the flag and comes back, as the test says;
- `openServiceWindow()` and `addSerialLog()`, which count and keep what they are given, and the watchdog, which counts its kicks.

A pass of `loop()` in the test reads the button, runs `dfuPass(now)` and sleeps for its power state's time (the sketch's `getPowerStateSleepMs()`), after 40 ms of other work. A press holds the button down over two passes, as the button's debounce needs.

## What it checks

- An update that the Notecard has ready at the press is applied in the pass that takes the press, after the `hub.sync` and the service window; without a press nothing looks. What the client prints at its start and at the press says so.
- With no update, the watch looks at the press and then at the first pass a minute or more after its last look, 30 times in its 30 minutes, then once more in the first pass after them, and ends and says so once. The hourly check looks an hour after the watch's last look, and not before.
- An update that the Notecard is still downloading at the press is applied at the first look after the download is done, within a minute and a pass of it.
- A staging that fails ends the watch: in the next 20 minutes nothing looks or tries again. A second press tries again.
- An hourly check (NORMAL) that falls due in the pass that takes the press, and a daily check (LOW_POWER, none since the start) that falls due there, do not look again in that pass, nor try a second time after the staging failed. The daily check then comes a day after the watch's look.
- The watch runs in each power state, at that state's passes (5 s apart in ECO, 30 s in LOW_POWER, 5 min in CRITICAL_HIBERNATE): an update that is ready 3.5 minutes after the press is applied within a minute and a pass of that (or within a pass, where passes are more than a minute apart), and its looks stand for that state's check and leave the other check's time as it was.
- A press while the Notecard does not answer sends no `hub.sync` and starts the watch, which looks as soon as the Notecard answers again, and not before. No look while an update is being staged.
- A press within 30 s of the last one starts nothing over. One 10 minutes after the first starts the watch over with a look at once; the watch then looks past 30 minutes from the first press and ends 30 minutes after the second.
- A watch across the 49.7-day wrap of the client's clock looks once a minute and ends 30 minutes after the press, with its last look.
- An update that the Notecard gets ready 20 s before the 30 minutes are up, after the look before, is applied at the last look, in the first pass after them, in each power state; in CRITICAL_HIBERNATE one ready 26 minutes after the press too (the watch looked at 25), and that look stands for the daily check.
- When the Notecard does not answer in the first pass after the 30 minutes, the watch ends without its last look and says so, and does not look when the Notecard is back.

With the press not starting the watch (the button as it was before), 74 of the checks fail. Each of 21 other mistakes planted in the sketch's watch makes checks fail: no end after an apply, a look that stands for no check, for the hourly one alone or for both, a first look a minute after the press, an end 30 minutes after the last look, looks while the Notecard does not answer or while an update is staged, the watch started only when the Notecard answers, the watch run after the two checks, a throttled press that starts the watch over, no watch in LOW_POWER and CRITICAL_HIBERNATE, a look every 2 minutes, a watch of 10 minutes, no apply, an end that is not reckoned across the clock's wrap, no last look (17 checks fail for that in the two tests that check it, before the last look was written), a last look only a minute after the look before, no end after a last look that finds nothing, a watch that waits for the Notecard past its time, and a last look that stands for no check.

## Running

```bash
make -C tests/host/update_watch test
```

The `Makefile` builds the test twice, with AddressSanitizer and UndefinedBehaviorSanitizer at -O1 and plain at -O2, and runs both. It needs no ArduinoJson.
