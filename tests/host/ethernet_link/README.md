# ethernet_link

Host tests for the server's Ethernet start and link watch: `ethernetBegin()`, `initializeEthernet()` and `serviceEthernetLink()` in the server sketch, `TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino`, with the three functions that read, write and take the mark of a restart in an RTC backup register.

Why: a server whose network was away restarted every six minutes, for as long as the network stayed away. `loop()` ran `initializeEthernet()` again for a link that stayed down, and the Ethernet library's `begin()` waits 60 seconds for the interface to come up, in steps that kick no watchdog, under a watchdog of 30 seconds. Now no `Ethernet.begin()` waits: `ethernetBegin()` asks the stack and does the waiting itself, in pieces that kick the watchdog. `loop()` asks the stack again four times at most for one time down, waiting for nothing. And a server whose link has not come up five minutes after its start restarts itself once, which is what brought the link back after a USB flash, where the watchdog's restart did it before.

`../tools/lift_from_sketch.py` (python3) copies those functions out of the sketch by name when the suite is built, with `dfuKickWatchdog()` and `safeSleep()`, the `ETH_*` values and the link watch's variables, and `WATCHDOG_TIMEOUT_SECONDS` out of the Common library's `TankAlarm_Common.h`. The names are listed in the suite's `Makefile`. The test builds that copy as the Opta's build is made (mbed, with the watchdog), with the Opta's 32-bit `long`, on a stub of the little of `Arduino.h` that it needs (`stub/Arduino.h`), with stand-ins for:

- the clock, which the test moves on, and on whose way what falls due happens: the link comes up, the DHCP lease arrives, the test's own events (a cable pulled, a DHCP server back, a reset by hand), and a watchdog that was not kicked for 30 seconds restarts the server;
- the watchdog, which keeps the longest time it went without a kick;
- the Ethernet library and the network stack under it, as the sketch meets them (below);
- the RTC backup registers, which keep their values through a restart, take a write only while their write protection is off, hold other values in the registers that are not the mark's, and count their reads;
- the web server's listener, which counts a `begin()` on a listener that was not ended (it leaves a LISTEN PCB behind on the Opta);
- `NVIC_SystemReset()`, which ends the start, as does the watchdog. The test then runs the next start: `setup()` as far as the network goes (`initializeEthernet()`, the listener, the watchdog's start), then passes of `loop()`, each with the kick at its start and `serviceEthernetLink()`.

## The stack's stand-in

It follows the code of the Opta core's Ethernet library and of mbed OS's LWIP interface (core 4.6.0, with the core's patches). It was read, not measured on a board:

- The first `Ethernet.begin()` of a start makes the interface, which starts its hardware and resets the PHY. Where that fails, no interface is there, and the next `begin()` tries again.
- `begin()` asks for a bring-up. With one already under way (waiting for the link or for DHCP) the ask changes nothing, the mode included, and with the interface up it changes nothing either.
- The stack carries a bring-up through by itself: when the link comes up it starts DHCP, or takes the static address, and the interface is up once it has an address. When the link goes down the interface is "connecting" again, and it comes back with the link.
- `Ethernet.linkStatus()` is `LinkON` only while the interface is up and has had an address since its bring-up.
- `begin()` waits for that itself, as long as it is told (60 s when it is not told), in steps of 10 ms that kick no watchdog.
- A call of `begin()` takes time of its own: a start of the interface's hardware takes seconds, and in the cases that set it any other call takes some milliseconds, in which the link can come up.

A PHY that brings no link up until the server restarts stands for what a USB flash often leaves for the first start after it.

## What it checks

- A start with the network there: one call, up within a tenth of a second of the interface, nothing else done, the link looked at every 5 s and the mark looked for once.
- A start with the cable out, and out for a week: `setup()` takes 82 s for the network (it took 5 minutes), `loop()` asks four times and is held by none of them, the server restarts once after 5 minutes, and the start after it stays up. When the cable is back the interface comes up with no further call, the listener is started afresh once, and the return is told as the restart's once.
- The first start after a USB flash: the restart after 5 minutes brings the network back.
- A link that comes up just before the 5 minutes are over, which the link's own look has not seen yet, brings no restart, and one that comes a second too late does.
- A `setup()` that takes six minutes: with no link the restart comes at the first pass of `loop()`, and with the network nothing is restarted.
- The cable pulled while the server runs, for three days: the reset for a link that worked (as since v1.9.22), one restart of the start after it, and the third start stays up. "The network stack goes on waiting" is said by the two starts that go on, and not before the reset. Pulled again after the link was back, the same again.
- The cable out for 15 s (nothing asked, the listener stays), for 70 s (two asks, the listener started afresh), and twice in one start (the asks counted anew).
- A link that comes back while the sketch is in its last ask: no reset for a link that is there, and no line that says it is still down.
- A DHCP server that is away at the start and for two days: one restart, and the lease is taken with no call when it is back.
- The mark speaks of one start. It is taken as the start after the restart starts its Ethernet, so a flash or a reset by hand begins a start that restarts once again, whether it comes days after the server came to rest, two minutes after its restart, at the end of that start's `setup()` or while it is still starting its Ethernet. Only a reset in the first seconds of the start after the restart, before its Ethernet is started, leaves the mark to the start after it. The link's watch looks for the mark itself where the Ethernet's start has not. Another value in the mark's register is not the mark.
- A register that does not keep the mark: no restart at all.
- The interface's hardware start failing two times (the third try of `setup()` makes it) and six times (an ask of `loop()` makes it).
- Static settings: the calls use them, and the fallback is DHCP.
- `ethernetBegin()`'s wait kicks the watchdog, a hardware start of 29 s still ends in time, and with no wait the answer is what the interface is at that moment.
- The clock's wrap after 49.7 days, with the link down all that time and with a link that drops right after it.
- A walk by a fixed pseudo-random sequence through what a network and a person can do (the cable, the DHCP server, resets by hand and flashes at any moment, `setup()` included, calls of `begin()` that take up to 30 ms, passes of `loop()` from 10 ms to 20 s), 40 times over four days each.

At the end of every case: no `Ethernet.begin()` was told to wait, the watchdog never restarted the server and never went 30 s without a kick, the link's watch held no pass of `loop()` for longer than a call of `begin()` takes, no listener was begun without its end, of the backup registers only the mark's was written, and no pass of `loop()` left the mark in it.

On the code as it was (the same test built against the sketch before this change, with its `loop()` block as the watch), 113 checks fail: the server restarts 1,676 times in the week with the cable out, 718 times in the three days with the cable pulled and 479 times in the two days without a DHCP server, each time by the watchdog.

When the suite was written, 104 bugs were planted in the lifted code one at a time (a kick left out, a wait given to the library, the mark not taken or not read back, a rule's condition dropped, a constant changed) and the suite was run against each: it failed for 103. The one it passed compares the time since the start with the grace time by `>=` in place of `>`, which differs only for a pass of `loop()` that falls exactly 120,000 ms after the start with the reset due.

## Running

```bash
make -C tests/host/ethernet_link test
```

The `Makefile` builds the test twice, with AddressSanitizer and UndefinedBehaviorSanitizer at -O1 and plain at -O2, and runs both. It needs no ArduinoJson.
