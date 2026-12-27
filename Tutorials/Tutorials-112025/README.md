# TankAlarm Tutorials

Guides for setting up and running the TankAlarm system: Arduino Opta controllers with a Blues Notecard that watch tanks, gas pressure, pumps and engines, and a server with a web dashboard.

**New here?** Read the [Quick Start Guide](QUICK_START_GUIDE.md). It takes you from two boxed Optas to a level on the dashboard.

**Something does not work?** Read the [Troubleshooting Guide](TROUBLESHOOTING_GUIDE.md).

---

## How the Parts Fit Together

```
   At each site                       In the cloud                  In the office
┌──────────────────┐            ┌──────────────────────┐        ┌──────────────────┐
│ Client           │  cellular  │ Blues Notehub        │cellular│ Server           │
│ Opta + Notecard  │ ─────────► │ passes notes on by   │ ─────► │ Opta + Notecard  │
│ up to 8 sensors  │ ◄───────── │ its routes, sends    │ ◄───── │ + Ethernet       │
│ solar or grid    │            │ texts and emails     │        │ web dashboard    │
└──────────────────┘            └──────────┬───────────┘        └──────────────────┘
                                           │ cellular
                                           ▼
                                ┌──────────────────────┐
                                │ Viewer (optional)    │
                                │ read-only dashboard  │
                                │ in another building  │
                                └──────────────────────┘
```

One Server serves up to 20 Clients. The devices never talk to each other directly: every note goes through Notehub, and **without the Notehub routes nothing arrives**.

---

## All Guides

### Set It Up

| Guide | Read it to |
|---|---|
| [Quick Start](QUICK_START_GUIDE.md) | Get one Server and one Client running on the bench |
| [Notehub Routes](NOTEHUB_ROUTES_SETUP.md) | Create the routes that carry notes, texts and emails |
| [Server Installation](SERVER_INSTALLATION_GUIDE.md) | Install the Server, set the PIN, contacts and backup |
| [Client Installation](CLIENT_INSTALLATION_GUIDE.md) | Install a Client at a site. **Section 4 explains every field of the configuration page** |
| [Wiring](WIRING_DIAGRAM.md) | Connect supply, sensors, solar charger and relays |
| [Viewer](../../TankAlarm-112025-Viewer-BluesOpta/README.md) | Install the optional read-only dashboard |
| [Client Update Provisioning](CLIENT_MCUBOOT_PROVISIONING_GUIDE.md) | Prepare a Client once, over USB, for updates over the air |
| [Config Files](CONFIG_FILES_GUIDE.md) | Build your own Product UID and defaults into the firmware |

### Use It

| Guide | Read it to |
|---|---|
| [Dashboard](DASHBOARD_GUIDE.md) | Find your way around the Server's web pages |
| [Sensor Calibration](SENSOR_CALIBRATION_GUIDE.md) | Make the reading match the dipstick |
| [Relay Control](RELAY_CONTROL_GUIDE.md) | Understand the relay settings, and what present firmware does **not** switch |
| [Unload Tracking](UNLOAD_TRACKING_GUIDE.md) | Record when a tank was emptied |
| [Fleet Setup](FLEET_SETUP_GUIDE.md) | Add more Clients, and know the limits of one Server |

### Keep It Running

| Guide | Read it to |
|---|---|
| [Troubleshooting](TROUBLESHOOTING_GUIDE.md) | Find out where a reading, an alarm or a configuration got lost |
| [Firmware Update](FIRMWARE_UPDATE_GUIDE.md) | Update Clients over the air, and the Server and the Viewer over USB |
| [Backup and Recovery](BACKUP_RECOVERY_GUIDE.md) | Save the Server's settings, and replace a broken device |
| [I2C Utility](I2C_UTILITY_GUIDE.md) | Test a board and its Notecard on the bench |

### For Developers

| Guide | Read it to |
|---|---|
| [Firmware Communication](FIRMWARE_COMMUNICATION_GUIDE.md) | Look up every message between the devices |
| [Advanced Configuration](ADVANCED_CONFIGURATION_GUIDE.md) | Set what no page offers |
| [Compilation](../../CODE%20REVIEW/ARDUINO_COMPILATION_GUIDE.md) | Compile the sketches |
| [Host tests](../../tests/host/README.md), [Workflows](../../.github/workflows/README.md) | Test a change, and see what GitHub does with it |

`RELAY_CONTROL_UPDATE_020526.md` and `UI_UPDATE_FEBRUARY_2026.md` are release notes of February 2026. They describe the firmware of that time.

---

## In Which Order?

| You want to | Read |
|---|---|
| Try the system | Quick Start |
| Install the first real site | Quick Start → Notehub Routes → Server Installation → Wiring → Client Installation → Sensor Calibration |
| Add the next sites | Fleet Setup → Client Installation |
| Look after a running system | Dashboard → Backup and Recovery → Firmware Update → Troubleshooting |

**Start small.** Run the Server and one Client on the bench for some days, then one real site for some weeks, and only then add the others: [a sensible order](FLEET_SETUP_GUIDE.md#a-sensible-order).

---

## Quick Help

| Problem | Look here |
|---|---|
| The dashboard does not open | [The Server's pages do not open](TROUBLESHOOTING_GUIDE.md#10-the-servers-pages-do-not-open) |
| A Client does not appear, or no longer reports | [A Client does not report](TROUBLESHOOTING_GUIDE.md#3-a-client-does-not-report) |
| A reading is wrong | [Readings are wrong](TROUBLESHOOTING_GUIDE.md#6-readings-are-wrong), then [Sensor Calibration](SENSOR_CALIBRATION_GUIDE.md) |
| No connection to Notehub | [Notecard and cellular connection](TROUBLESHOOTING_GUIDE.md#4-notecard-and-cellular-connection) |
| An alarm, a text or an email is missing | [An alarm, a text or an email is missing](TROUBLESHOOTING_GUIDE.md#7-an-alarm-a-text-or-an-email-is-missing) |
| A configuration does not reach the Client | [A configuration does not arrive](TROUBLESHOOTING_GUIDE.md#9-a-configuration-does-not-arrive) |
| A relay does not switch | [Relay Control: known limitation](RELAY_CONTROL_GUIDE.md#known-limitation) |
| An update does not install | [Firmware Update: troubleshooting](FIRMWARE_UPDATE_GUIDE.md#troubleshooting) |

---

## A Little Maintenance

| How often | What |
|---|---|
| Every week | Look over the dashboard: is a sensor marked as stale or faulty? |
| Every month | Look at the data use in Notehub, and at the [releases](https://github.com/SenaxInc/SenaxTankAlarm/releases) |
| Every 3 months | Press **Backup Now** and look at the files, and at the daily backup's lines on the **Serial Monitor** page. Compare one level per tank with a dipstick |
| Every year | Check cables, seals, antennas and batteries at each site. [Test the backup](BACKUP_RECOVERY_GUIDE.md#8-test-the-backup) |

---

## Errors in These Guides

The guides were written for firmware v2.3.1 and brought along for **firmware v2.7.0** (December 2026): they say so where the two differ. If a guide and your device disagree, please [open an issue](https://github.com/SenaxInc/SenaxTankAlarm/issues).

- Arduino Opta: [documentation](https://docs.arduino.cc/hardware/opta), [forum](https://forum.arduino.cc/)
- Blues Notecard and Notehub: [documentation](https://dev.blues.io), [forum](https://discuss.blues.com)

The project's license is in [LICENSE](../../LICENSE).
