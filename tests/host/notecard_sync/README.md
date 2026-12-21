# notecard_sync

Host tests for the client's Notecard intervals on solar power, which follow its power state: `notecardInboundMinutes()`, `notecardOutboundMinutes()` and `followPowerStateWithNotecard()` in the client sketch, `TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino`, with the three other places that set the intervals and keep what the Notecard was given: the hub settings (`configureNotecardHubMode()`), and the service window that a press of the USER button opens and its end closes (`openServiceWindow()`, `checkServiceWindowExpiry()`).

The Notecard checks in with Notehub for notes from the server every `inbound` minutes (`hub.set`), each time a session of its modem, and syncs the notes that were sent without a sync of their own every `outbound` minutes. On solar power those are an hour and 6 hours in NORMAL; 4 and 12 hours in ECO (`POWER_ECO_INBOUND_MULTIPLIER`, `POWER_ECO_OUTBOUND_MULTIPLIER`); 12 and 24 hours in LOW_POWER and CRITICAL_HIBERNATE (`POWER_LOW_*_MULTIPLIER`). While the client awaits its configuration its Notecard looks for it every 5 minutes in every state. `loop()` calls `followPowerStateWithNotecard(now)` right after `updatePowerState()`: once the state has asked for other intervals for 30 minutes (`NOTECARD_INTERVAL_HOLD_MS`), it gives the Notecard those in one `hub.set`, so that a state that comes and goes sooner (NORMAL while the charger's link is down, say) changes nothing on the Notecard. A request that fails is tried again 30 minutes later. The client's own reads of what the Notecard holds open no session, and keep their pace in every state but CRITICAL_HIBERNATE (the `panel_client` suite checks that pace): a note from the server is acted on within one Notecard interval and one read.

`../tools/lift_from_sketch.py` (python3) copies those functions, `awaitingConfiguration()`, the variables they keep (`gNotecard*`, `gServiceWindow*`) and their `#define`s out of the sketch by name when the suite is built, and `SOLAR_INBOUND_INTERVAL_MINUTES` and `SOLAR_OUTBOUND_INTERVAL_MINUTES` out of the Common library's `TankAlarm_Config.h`. The names are listed in the suite's `Makefile`. The test builds that copy with the Opta's 32-bit `unsigned long` (`#define long int` around it), so its clock wraps where the Opta's `millis()` does, on a stub of the little of `Arduino.h` that it needs (`stub/Arduino.h`), with stand-ins for the power states, the few fields of the configuration that the code reads, and the Notecard: it keeps each request with what it was given, and answers without an error, with one, not at all, or has no memory for a request. Its `sendRequest()` answers as note-c's does, true only for an answer without an error.

The test calls the step itself, so `loop_pins.py` checks what it cannot see: that `loop()` calls `followPowerStateWithNotecard(now)` once, right after `updatePowerState()`. It reads the sketch as GCC does (`code_in_place()` of `../tools/lift_from_sketch.py`), so a call left in a comment or an `#if 0` branch does not count, and it stops the build when the call is gone or moved.

## What it checks

- The intervals of each state, for a client with monitors and for one with only a solar charger (both configured), and 5 minutes and 6 hours for one that awaits its configuration.
- ECO reaches the Notecard at the first pass 30 minutes after it began, not one millisecond sooner, as `mode` periodic with ECO's two intervals, and with a line in the serial log; nothing more is sent in three days of ECO.
- A state shorter than the hold changes nothing: 48 two-minute spells of NORMAL in ECO, and NORMAL that ends a millisecond before the hold. NORMAL that lasts the hold gives the Notecard NORMAL's intervals, and ECO's come back a hold after ECO does. Another state within the hold starts the hold over (ECO for 20 minutes, then LOW_POWER: only LOW_POWER's are sent), CRITICAL_HIBERNATE sends nothing after LOW_POWER, and the way back up goes one held state at a time.
- A request answered with an error, one not answered, and one with no memory for it are each tried again a hold later, not sooner, and what the Notecard has is kept as it was until one succeeds.
- Nothing is sent on the grid, nor while the Notecard does not answer; once it answers again, the hold starts.
- A service window is left alone while it is open: when ECO comes meanwhile, and when a second press makes it longer than the hold while the Notecard's intervals are not known. Its end gives the intervals of the state as it is then, and the step sends nothing after. Where the end's request fails, the step sets periodic mode a hold later, so the Notecard is not left in continuous mode. In ECO no window opens.
- The hub settings give the state's intervals at once, with the product and the fleet, and keep them; answered with an error or not at all, they keep none, and the step gives the intervals a hold later. On the grid they set continuous mode and keep none.
- A client that awaits its configuration keeps its 5 minutes in every state; the configuration that arrives in ECO gives ECO's intervals at once.
- The hold across the wrap of the 32-bit clock.

36 mistakes planted one at a time in the new code (a state's interval, the hold's comparisons, each of the step's conditions, what is kept after a failed request, the requests' fields) each fail the test.

## Running

```bash
make -C tests/host/notecard_sync test
```

The `Makefile` runs `loop_pins.py`, then builds the test twice, with AddressSanitizer and UndefinedBehaviorSanitizer at -O1 and plain at -O2, and runs both. It needs no ArduinoJson.
