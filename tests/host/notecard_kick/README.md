# notecard_kick

Host tests for the client's watchdog start: `startWatchdog()` in the client sketch, `TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino`, which `setup()` calls once the Notecard has been set up. It starts the watchdog (30 seconds), and once the watchdog runs it has the Notecard library kick it before and right after each of its requests, answered or not: it hands `dfuKickWatchdog()` to the library as its Notecard lock and unlock (`notecard.setFnNoteMutex()`).

Why: the library (note-c) waits up to 30 seconds for the Notecard's answer to begin on each try. A pass of `loop()` that sends a note near its end then sleeps in `safeSleep()`, whose first kick comes after the first piece of its sleep: 5 s in ECO, 15 s in LOW_POWER and CRITICAL_HIBERNATE. A note kicked only before its request, as `publishNote()` kicks, and answered after 29 s, left the watchdog 34 or 44 seconds without a kick, and it restarted the client. Most requests had no kick of their own before them either.

`../tools/lift_from_sketch.py` (python3) copies `startWatchdog()`, `dfuKickWatchdog()` and `safeSleep()` out of the sketch by name when the suite is built, with the `notecard` variable and the power states' sleep times (`POWER_*_SLEEP_MS`), and `WATCHDOG_TIMEOUT_SECONDS` out of the Common library's `TankAlarm_Common.h`. The names are listed in the suite's `Makefile`. The test builds that copy as the Opta's build is made (mbed, with the watchdog), on a stub of the little of `Arduino.h` that it needs (`stub/Arduino.h`), with stand-ins for:

- the watchdog, which keeps the longest time it went without a kick while it ran, and counts a kick that comes before its start (mbed's `kick()` does not ask whether it was started; on the Opta such a kick refreshes a handle that only the start fills in);
- `rtos::ThisThread::sleep_for()`, which moves the test's clock on;
- the Notecard library, as far as the kick goes: it keeps the lock and unlock it is handed, and a request calls the lock before it and the unlock as its last step, as note-c does (in note-arduino 1.8.5, `_noteTransactionShouldLock()` in `n_request.c`) on every path out of a transaction: an answer, an error answer, no answer after its tries, a command that wants no answer.

## What it checks

- The requests that `setup()` makes before the watchdog starts kick nothing, and a start that fails sets no kick; once the start has worked, the library's lock and unlock are both `dfuKickWatchdog()`, and a request kicks as it starts and as it ends (a request answered after 29 s: at its start and 29 s later).
- A pass that sends a note near its end, kicked right before its request as `publishNote()` kicks it, answered after 29 s and followed by the pass's sleep in each power state (NORMAL, ECO, LOW_POWER, CRITICAL_HIBERNATE) and the next pass's kick, goes no longer than the request's 29 s without a kick.
- A request 10 s into a pass with no kick of its own before it, answered after 25 s, and two requests in a row each answered after 20 s, go no longer than one request without a kick.
- A Notecard that does not answer at all still makes the watchdog restart the client: note-c tries six times inside the one call (189 s in all), and no kick reaches the watchdog there. The call's own kick at its start gives the watchdog its whole 30 seconds before that.
- `safeSleep()` kicks after each piece of a long sleep, 15 s at most.

Without the kick (the start as it was before), 17 of the checks fail: the longest times without a kick are then 34 s in ECO and 44 s in LOW_POWER and CRITICAL_HIBERNATE, 40 s for the request after other work and 55 s for the two requests in a row.

## Running

```bash
make -C tests/host/notecard_kick test
```

The `Makefile` builds the test twice, with AddressSanitizer and UndefinedBehaviorSanitizer at -O1 and plain at -O2, and runs both. It needs no ArduinoJson.
