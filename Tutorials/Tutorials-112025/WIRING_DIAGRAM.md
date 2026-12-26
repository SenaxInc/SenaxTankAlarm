# TankAlarm 112025 Client: Wiring and Connections

**What goes on which terminal: power, 4-20mA sensors, 0-10V sensors, the solar charge controller, the inputs and the relays**

*Checked against firmware v2.3.1, December 2026*

---

> ⚠️ **Read this first.** In firmware up to v2.6.0:
>
> - **The relays R1-R4 do not switch.** Do not rely on them for a pump, a valve or a shutoff.
> - **Float switches, Hall RPM sensors and a clear button on I1-I8 are not read.**
>
> And in firmware up to v2.3.1:
>
> - **0-10V sensors on I1-I8 read about 8% too low.**
> - **Battery voltage over a resistor divider reads far too low** and can put a healthy Client to sleep. Leave that setting off there.
>
> 4-20mA sensors on the A0602 and the SunSaver MPPT over RS-485 are read correctly. More under [Known Limitations](../../README.md#-known-limitations) in the main README.

---

## Drawings

| Drawing | Shows |
|---------|-------|
| [Hardware lineup](images/wiring-04-hardware-lineup.svg) | The three modules side by side on the DIN rail |
| [System overview](images/wiring-01-system-overview.svg) | Where power, sensors and loads go |
| [4-20mA sensor, externally powered](images/wiring-02-4-20ma-sensor.svg) | A Dwyer 626 (CB option) with its own 24V supply |
| [0-10V input and relay output](images/wiring-03-digital-relay.svg) | One input and one relay in detail |

---

## 1. The Modules

![Hardware lineup](images/wiring-04-hardware-lineup.svg)

| Module | Task | Notes |
|--------|------|-------|
| **Arduino Opta** | Controller | Opta **RS485** (AFX00001) or **WiFi** (AFX00002) if the Client reads a SunSaver charge controller. The Opta **Lite** (AFX00003) has no RS-485 terminals |
| **Blues Wireless for Opta** | Cellular link | The Notecard is built in. Its SIM and data plan are included. Fit both LTE antennas |
| **Arduino Opta Ext A0602** (AFX00007) | 4-20mA inputs | Needed for every 4-20mA sensor |

The modules clip onto a 35 mm DIN rail and plug into each other at their side connectors. That connector carries the I2C bus. The addresses take care of themselves: the Notecard is at `0x17`, and the Client gives the A0602 its address (from `0x0B` up) at each start.

---

## 2. Power

![System overview](images/wiring-01-system-overview.svg)

| | Opta | A0602 | Blues Wireless for Opta |
|---|---|---|---|
| **Nominal supply** | 12-24V DC | 12-24V DC | 12-24V DC |
| **Permitted range** | 10.2-27.6V | 9.6-28.8V | see its datasheet |

- Wire the supply to the **+** and **-** terminals of the Opta **and to the supply terminals of the expansion modules**. The A0602 has its own supply terminals. The side connector does not power it.
- Use one common supply and one common minus for all modules.
- Fuse the supply (2A) close to the battery or power supply.
- Wire gauge: 18-22 AWG.

### Solar Sites

```
Solar panel ──► Charge controller ──► Battery (12V)
                     │
                     └── LOAD output ──► fuse ──► Opta, A0602, Blues Wireless (+ / -)
```

A 12V battery can feed the modules directly: no 24V converter is needed. Taking the supply from the controller's LOAD output lets the controller switch the site off before the battery is damaged. A Client that reads a SunSaver MPPT over RS-485 warns before that happens (from v2.5.0 on).

---

## 3. 4-20mA Sensors on the A0602

The configuration page offers six channels. The serial log and the JSON file count them from 0:

| On the configuration page | A0602 Ch1 | A0602 Ch2 | A0602 Ch3 | A0602 Ch4 | A0602 Ch5 | A0602 Ch6 |
|---|---|---|---|---|---|---|
| **Terminals on the A0602** | I1 | I2 | I3 | I4 | I5 | I6 |
| `loopChannel` in the JSON file, `CL ch` in the serial log | 0 | 1 | 2 | 3 | 4 | 5 |

Each has a **+** and a **-** terminal. The module's other two channels (O1, O2) are not offered.

There are three ways to power the sensor's loop. The wiring and the **Sensor Loop Power** setting on the Client's configuration page **must match**.

### A. From the Channel's Own Terminals (default)

Setting: **Enabled - DAC 11V from channel terminals**

```
A0602 I1 +  ──►  sensor +
A0602 I1 -  ◄──  sensor -
```

Two wires and nothing else. The Client switches about 11V onto the channel for each reading. The channel's yellow LED is lit while it does.

**Check your sensor's minimum supply voltage.** At 20mA only about 9V reaches the sensor. A sensor that needs 10V, such as the Dwyer 626, can therefore read too low near the top of its range. Use B or C for it, or make sure that its normal range stays well below 20mA.

### B. From an External Supply, Switched by the A0602 (P1-P4)

Setting: **Enabled - PWM switched external supply (P1-P4)**, with the same P terminal chosen under **PWM Power Output**

```
Supply + (12-24V) ──►  A0602 VPWM terminal (feeds P1-P4)
A0602 P1          ──►  sensor +
sensor -          ──►  A0602 I1 +
A0602 I1 -        ──►  supply -
```

The sensor gets nearly the full supply voltage (about 2V less at 20mA), and only during a reading. The P outputs may carry up to 100mA. This is the right choice for a battery site with a sensor that needs more than 9V.

### C. From an External Supply, Always On

Setting: **Disabled (Externally powered, always on)**

![4-20mA sensor with its own supply](images/wiring-02-4-20ma-sensor.svg)

```
Supply +    ──►  sensor +
sensor -    ──►  A0602 I1 +
A0602 I1 -  ──►  supply -
```

### Example: Dwyer 626-06-CB-P1-E5-S1 (0-5 PSI)

| Terminal | Label | Connect to (wiring C) |
|----------|-------|------------------------|
| #1 | VIN (10-35V DC) | Supply + |
| #2 | COM (4-20mA signal) | A0602 channel **+** |
| #3 | Vo | Leave open |
| #4 | SHIELD | Earth ground |

For wiring A, #1 goes to the channel's **+** and #2 to its **-**. For wiring B, #1 goes to the P terminal.

### What 4mA and 20mA Mean

| Sensor type | 4mA | 20mA |
|-------------|-----|------|
| **Pressure**, at the bottom of the tank | No pressure: empty above the sensor | Top of the sensor's range |
| **Ultrasonic**, at the top of the tank | Shortest distance: full | Longest distance: empty |

Below 3.6mA the Client reports a sensor fault (a broken wire or no loop power), and above 21mA as well.

---

## 4. 0-10V Sensors

0-10V sensors go to the **Opta's own inputs I1-I8**, not to the A0602.

![0-10V input and relay](images/wiring-03-digital-relay.svg)

```
Supply +       ──►  sensor +
Supply -       ──►  sensor GND  and  Opta -
sensor signal  ──►  Opta I1
```

- Choose the input on the configuration page: *Opta I1* to *Opta I8*.
- Set the **Sensor Voltage Range** as well (for example 1-5V, 0.5-4.5V or 2-10V).
- The inputs take 0-10V as analog signals. Each has a resistance of 8.9 kΩ to minus, so the sensor's output must be able to drive that: a potentiometer or a high-resistance divider reads too low.

> ⚠️ **Firmware up to v2.3.1 reads these inputs about 8% too low**: it takes the input's full scale as 10.0V, while it is 10.9V. A sensor at 10V is taken for 9.2V. From v2.4.0 on the firmware reads them right, so do not make up for it in the range you enter.

---

## 5. Battery Voltage

### Through the SunSaver MPPT (recommended)

The Client reads the battery, the panel and the load from a Morningstar SunSaver MPPT over RS-485. This needs an Opta RS485 or WiFi and Morningstar's **MRC-1** adapter.

```
Opta RS-485            MRC-1                    SunSaver MPPT
A  ─────────────────►  Terminal B (+)
B  ─────────────────►  Terminal A (-)           MeterBus (RJ-11)
GND ────────────────►  Terminal G      ◄──────  RJ-11 cable
                       [power switch: ON]
```

- **The A and B wires cross.** Morningstar names its terminals the other way round from the Opta. If there is no answer with this wiring, swap A and B at the Opta as a test.
- **The MRC-1's power switch must be ON.** With the switch off the adapter still shows a green light, but it passes no data. This is the most misleading fault here: the wiring is right, the light is green, and nothing is read.

| MRC-1 light | Meaning |
|-------------|---------|
| Off | No power: check the RJ-11 plug and the SunSaver |
| Steady green | Power, but no data. Normal when idle. While the Client asks, it means the switch is off |
| Green with amber or red flicker | Data on the line: healthy, flickers at each reading |
| Steady amber or orange | A and B are swapped |

Line settings: Modbus RTU, address 1, 9600 baud, 8N2. On the configuration page: **Voltage Monitor**, *RS485 (SunSaver Modbus)*.

### Over a Resistor Divider

> ⚠️ **Do not use the Voltage Divider setting with firmware up to v2.3.1.** The page suggests 22 kΩ and 47 kΩ. The Opta's input itself has 8.9 kΩ to minus, which the firmware does not count. A healthy 12.6V battery then reads about 4.3V, and the Client goes into CRITICAL_HIBERNATE: it stops reading its sensors, reports a critical battery, and takes no new configuration, so the dashboard cannot undo it.

```
Battery +  ──►  R1 (22 kΩ)  ──┬──►  Opta I1
                              │
                          R2 (47 kΩ)
                              │
Battery -  ───────────────────┴──►  Opta -
```

From v2.4.0 on the firmware counts the input's own resistance and can use this wiring. After connecting, and after every change of the resistor values or the input on the configuration page, compare the voltage on the dashboard with a multimeter **while somebody is at the site**. A reading that is far too low puts the Client to sleep.

**If the Client sleeps on a good battery:** correct the setting on the dashboard and save it. Then take the divider's wire off the input at the Client. Without a voltage there the Client goes back to its normal state within 15 minutes, and takes the corrected configuration at its next check (up to 2 hours on solar). Then connect the wire again.

---

## 6. Switch Inputs I1-I8

> ⚠️ **Not read by firmware up to v2.6.0.** The Client looks at the wrong pins for float switches, Hall RPM sensors and the clear button.

What to know for planning, from the Opta's datasheet:

- The inputs are made for 0-24V. They read low below 4V and high above 5.9V.
- They have no pull-up resistor. A switch therefore goes between **supply +** and the input, not between the input and minus.
- A sensor with a 3.3V or 5V output does not reach the high level.

The configuration page still says to connect a float switch between the input and GND. Wait for the firmware that supports these inputs before wiring them, and follow its release notes.

---

## 7. Relay Outputs R1-R4

> ⚠️ **Not switched by firmware up to v2.6.0.** A relay command lights a status LED and leaves the contact open.

| Property | Value |
|----------|-------|
| Contacts | 4 relays, normally open (one pair of terminals each) |
| Rating | 10A at 250V AC |
| State without power | Open |

Example: a pump on relay 1

```
Load supply (hot)  ──►  relay 1, first terminal
relay 1, second terminal  ──►  pump
pump  ──►  load supply (neutral)
```

Mains wiring belongs to a licensed electrician. Fuse the load by itself, and never let a relay of the Client be the only protection against an overfill or an overpressure.

---

## 8. Which Setting Belongs to Which Terminal

The names on the left are the fields in a Client's JSON configuration, as **Download JSON** writes them.

| Field | Values | Terminal |
|-------|--------|----------|
| `sensor` | `"current"` | A0602 |
| | `"analog"` | Opta I1-I8 |
| | `"digital"`, `"rpm"` | Opta I1-I8 (not read up to v2.6.0) |
| `loopChannel` | 0-5 | A0602 I1-I6 |
| `loopPowerEnabled`, `loopPowerMode` | `true` / `false`, `"dac"` / `"pwm"` | How the loop is powered (section 3) |
| `loopPowerPwmChannel` | 0-3 | A0602 P1-P4 |
| `primaryPin` | 0-7 | Opta I1-I8 (0 for a 4-20mA sensor, which uses `loopChannel`) |
| `vinMonitor.pin` | 0-7 | Opta I1-I8 |
| `relayMask` | 1, 2, 4, 8 added together | Relays 1-4 of the target Client |

---

## 9. Good Practice

1. Shield the sensor cables when they are longer than about 10 ft (3 m), and connect the shield to earth at one end only.
2. Use a twisted pair for RS-485.
3. Keep signal cables away from mains and pump cables.
4. Put the modules into an enclosure that suits the site: NEMA 4X or IP65 outdoors.
5. Lead the antenna cables out of a metal enclosure.
6. Label both ends of each wire with the terminal's name.
7. Before leaving the site, press **Update** on the dashboard and compare each reading with the real level.

---

## Related Documents

- [Client Installation Guide](CLIENT_INSTALLATION_GUIDE.md)
- [Sensor Calibration Guide](SENSOR_CALIBRATION_GUIDE.md)
- [Bill of Materials](../../TankAlarm-112025-BillOfMaterials.md)
- [Troubleshooting Guide](TROUBLESHOOTING_GUIDE.md)
