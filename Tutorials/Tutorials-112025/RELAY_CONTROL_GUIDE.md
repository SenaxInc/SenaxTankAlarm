# Relay Control Guide

**Switching the Opta's relays by an alarm: how it is set up, what it needs, and what it cannot do**

For firmware v2.3.1 (December 2026).

> ⚠️ **Up to v2.8.0 the relay contacts do not switch.** Commands are sent, delivered and logged, but no contact moves. Read [Known limitation](#known-limitation) before you wire anything to a relay output.

---

## Known limitation

The Client drives its relays by the wrong pin numbers. When it switches "Relay 1", its log says `Relay 1 (D0) set to ON` and one of the status LEDs beside the relays may light, but the coil gets nothing and the contact stays open. The same error keeps the Client from reading float switches, Hall RPM sensors and a clear button on the inputs I1-I8.

What works today is everything up to that last step:

| Step | Up to v2.8.0 |
|------|-----------|
| An alarm asks for a relay (`relay_forward.qo`) | Works |
| The Server passes it on (`command.qo`) and logs it | Works |
| The target Client reads it (`relay.qi`) and logs it | Works |
| The relay contact closes | **Does not** |

The cure is prepared in [pull request 322](https://github.com/SenaxInc/SenaxTankAlarm/pull/322) and waits for a test on the bench. Two things to do until then:

- Do not connect a pump, a valve or a warning light that you count on.
- **Before you install the release that cures it, go through the relay settings of every Client.** A setting that does nothing today switches a real contact from that moment on.

The rest of this guide describes how relay control is set up and behaves in the firmware as it is, apart from the contact itself.

---

## How It Works

Each sensor can name one Client whose relays its alarm switches. That can be another Client, at another site, or the sensor's own Client. The way is always the same: through Notehub and the Server.

```
Client A (sensor)              Server                     Client B (relays)
alarm on sensor 1
relay_forward.qo  ──Notehub──► passes the command on
                               command.qo ──Notehub──►    relay.qi
                                                          switches relay 1
```

It takes a while:

| Target Client | The command arrives |
|---------------|---------------------|
| On grid power | Within about 10 minutes: it looks for commands every 10 minutes |
| On solar power | Within about 2 hours: its Notecard fetches notes once an hour, and the Client looks once an hour |

A Client takes **one** command each time it looks. An alarm that switches two relays sends two commands, so the second relay follows 10 minutes later (an hour later on solar). Use one relay per alarm where you can, and let that relay switch everything that belongs together.

Nothing reports back. The Server shows that it sent a command (**Server Settings → Transmission Log**), not that a relay switched.

---

## Setting It Up

Open the Client's configuration (**Client Console → Configure**) and press **+ Add Relay Control** on the sensor whose alarm shall switch relays.

| Field | Meaning |
|-------|---------|
| **Target Client UID** | The Client that has the relays, `dev:...`. The field suggests the Clients that the Server knows. **It must be filled in**, also for the sensor's own Client: without it the page does not save (up to v2.3.1 it saves the rest and drops the relay section without a word) |
| **Trigger On** | **Any Alarm**, **High Alarm Only** or **Low Alarm Only**. A float switch's alarm counts as neither high nor low: choose **Any Alarm** for it |
| **Relay Mode** | When the relay goes off again, see below |
| **Relay Outputs** | R1 to R4 of the target Client |
| **Momentary Duration per Relay** | Seconds, for the momentary mode. 0 means 30 minutes, the most is 65535 (18 hours) |
| **Safety Max ON Duration** | Seconds, for the manual reset mode. 0 means no limit, the most is 604800 (7 days) |

Press **Save Configuration to Device**. The settings belong to the Client with the *sensor*. The Client with the relays needs none.

### Relay modes

| Mode | The relay goes on | It goes off |
|------|-------------------|-------------|
| **Momentary** | When the alarm starts | After the set time |
| **Stay On Until Alarm Clears** | When the alarm starts | When the reading is back inside its limits |
| **Stay On Until Manual Server Reset** | When the alarm starts | When someone presses **Clear Relay** on the dashboard card, or after the safety time |

In every mode the Client with the *sensor* keeps the time and sends the OFF command. If it is without power or without signal when the relay should go off, the relay stays on.

Use a relay for one sensor only. If a sensor of the Client with the relays uses the same relay, that sensor's time ends the other Client's command too: see [Relay Commands](../../TankAlarm-112025-Client-BluesOpta/RELAY_CONTROL.md#switching-a-relay-from-a-program).

When the safety time switches a relay off, the Client reports it (`relay_timeout`). The dashboard card then shows that word in place of the alarm. A text goes out only if the Server sends texts for cleared alarms, which it does not as delivered.

### By hand

- **Clear Relay** on a dashboard card tells the sensor's Client to send the OFF commands for the relays that this sensor's alarm switched on.
- The web pages have no button that switches a relay on. A program can do it with `POST /api/relay`, see [Relay Commands](../../TankAlarm-112025-Client-BluesOpta/RELAY_CONTROL.md#switching-a-relay-from-a-program).

---

## What Happens When...

| Case | Result |
|------|--------|
| The Client with the relays loses power | All its relays open. They stay open after the restart until the next command |
| The Client with the sensor restarts while the relay is on | It has forgotten that it switched the relay on. If the alarm is still there, it sends the ON command again (in the momentary mode after three readings, and the time starts anew), and the OFF follows as usual. **If the alarm is over by then, nobody sends the OFF and the relay stays on** |
| The sensor's Client has no contact with its Notecard when the alarm starts | The relay command is not sent and not repeated |
| Several alarms use the same relay | The last command counts. One alarm's OFF opens a relay that another alarm still needs |
| The battery of the Client with the relays falls below 11.8V (LOW POWER) | Relays stay as they are |
| It falls below 11.5V (HIBERNATE) | All relays open, and the Client takes no commands until the battery is back at 12.2V. They then stay open until the next command, except those that an alarm of the Client's own sensors still holds: for these it switches the relay on and sends the ON command again (not in the momentary mode). A Client that leaves HIBERNATE because it can no longer read its battery leaves them open until an alarm is raised again: one that has ended and come back, or one that a new configuration took back (every configuration takes the Client's alarms back, one that it took in HIBERNATE does so when the Client wakes) |

---

## Electrical Limits

From the [Arduino Opta datasheet](https://docs.arduino.cc/resources/datasheets/AFX00001-AFX00002-AFX00003-datasheet.pdf):

| | |
|---|---|
| Contacts | 4 relays, one normally open contact each. No normally closed contact |
| AC, resistive load | 10A at 250VAC |
| AC, coils of contactors and valves (AC15) | 500VA at 230VAC |
| DC, resistive load | 10A at 24V, **4A at 30V, 0.3A at 110V** |
| Life under full load (10A, resistive) | 10,000 switchings |
| Time to switch | 6ms on, 4ms off |

A motor is not a resistive load: it takes several times its rated current when it starts. **Switch a pump through a contactor or a motor starter**, and let the relay switch only the contactor's coil.

### Rules for the wiring

⚠️ **The relays can switch mains voltage. Wiring of 120V and above belongs to a licensed electrician.**

1. Switch off and lock out every circuit before you work on it, and measure that it is dead.
2. Give each load its own fuse or breaker, sized for the load and the wire.
3. Use wire for the current and the place: 18 AWG up to 7A, 16 AWG up to 10A, 14 AWG up to 15A, 12 AWG up to 20A, if the local code does not ask for more.
4. Keep mains wiring away from the sensor and data lines, in an enclosure made for it.
5. Protect the contacts against the voltage spike of a coil, see below.

### Coils need a suppressor

A coil (contactor, solenoid valve, motor) makes a voltage spike when it is switched off. It wears out the contact and can disturb the Opta.

- **DC coil:** a diode across the coil, cathode (the ring) to plus. A 1N4007 does for coils up to 1A.
- **AC coil:** a varistor (MOV) or an RC snubber (0.1µF and 100Ω in series, made for mains) across the coil. For 120VAC use a varistor for 150VAC or more, for 230VAC one for 275VAC.

---

## Wiring Examples

### Pump through a contactor

```
Control voltage ──[Fuse]──► relay 1 ──► contactor coil ──► return
                                         └─ suppressor across the coil

Mains ──[Breaker]──► contactor contacts ──[Overload relay]──► pump
```

### 24V DC solenoid valve

```
+24V ──[Fuse 3A]──► relay 2 ──┬──► valve ──┬──► 0V
                              │            │
                              └──[Diode]───┘
                         cathode (ring) on the relay side
```

### Warning light

```
+24V ──[Fuse 3A]──► relay 3 ──► light ──► 0V
```

### Stopping something by an alarm

An alarm *closes* a contact. To stop a pump by an alarm you need a contact that *opens*: let the Opta's relay drive an auxiliary relay, and put that relay's normally closed contact into the pump's control circuit.

This stops the pump only while the Opta has power and signal. When the Opta is dead the pump runs on. That is one more reason for the next section.

---

## Not for Safety

**Never let TankAlarm be the only thing that prevents an overflow, an overpressure or a dry-running pump.** A command takes minutes to hours, passes through a cellular network and three devices, and nothing confirms it.

| Task | Use |
|------|-----|
| Emergency stop, overfill protection, overpressure | A hard-wired float or pressure switch, a safety relay or a PLC at the equipment |
| Telling somebody, switching on a light, starting a transfer pump that has its own protection | A TankAlarm relay |

---

## Testing

As soon as a firmware switches the relays, test in this order:

1. **Without a load.** Set an alarm limit that the present reading breaks, wait for the command, and listen for the relay. Check the contact with a continuity tester.
2. **With a small low-voltage lamp** in place of the load. Try the ON and the OFF of the chosen mode, and **Clear Relay**.
3. **With the real load**, with an electrician present.
4. **Failures.** Take the power from each of the two Clients in turn while the relay is on, and look whether the equipment ends up in a safe state.

Write down which relay of which Client switches what, and put a label on the enclosure.

---

## Troubleshooting

| What you see | What to check |
|--------------|---------------|
| The log of the target Client says `Relay 1 (D0) set to ON`, no click | Firmware up to v2.8.0 does not switch the contacts, see [Known limitation](#known-limitation) |
| Nothing in the Server's Transmission Log when the alarm comes | The relay section was not saved (up to v2.3.1 that happens when the **Target Client UID** is empty), **Trigger On** does not match the alarm, or a relay of this sensor is still on |
| The Transmission Log shows the command, the target Client does nothing | Wait for its next look (10 minutes, on solar up to 2 hours). Then check in Notehub that `command.qo` went through the route to that device's `relay.qi`, see [Notehub Routes](NOTEHUB_ROUTES_SETUP.md) |
| `Relay command not for this device` in the log | The UID in the command is that of another device |
| `Relay command rate-limited` | A second command came within 5 seconds. It is dropped |
| The relay does not go off | Press **Clear Relay**. If the sensor's Client restarted in the meantime it no longer knows of the relay: send OFF with `POST /api/relay`, or take the power from the target Client for a moment |
| The contact closes and the load does nothing | Fuse, breaker, terminals, and the load itself on its own supply |

The log lines are on the **Serial Monitor** page (**Request Logs** for a Client), or on USB at 115200 baud.

---

## See Also

- [Relay Commands](../../TankAlarm-112025-Client-BluesOpta/RELAY_CONTROL.md): the messages and the API
- [Wiring Diagram](WIRING_DIAGRAM.md)
- [Client Installation Guide, section 4](CLIENT_INSTALLATION_GUIDE.md#4-configure-it-from-the-dashboard): every field of the configuration page
- [Notehub Routes](NOTEHUB_ROUTES_SETUP.md)
