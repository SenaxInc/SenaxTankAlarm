# Firmware Communication Guide

Every message that the Clients, the Server and the Viewer send each other through Blues Notehub, with its fields. For people who change the firmware, read the events in Notehub, or want to use the data somewhere else.

You do not need this guide to install a system. To set the routes up, see the [Notehub Routes Setup Guide](NOTEHUB_ROUTES_SETUP.md). As of firmware v2.3.1, note format 1.

- [How a message travels](#how-a-message-travels)
- [Rules for notefiles](#rules-for-notefiles)
- [From a Client to the Server](#from-a-client-to-the-server)
- [From the Server to a Client](#from-the-server-to-a-client)
- [Between the Server and a Viewer](#between-the-server-and-a-viewer)
- [Texts and emails](#texts-and-emails)
- [How a note is sent](#how-a-note-is-sent)
- [How a note is read](#how-a-note-is-read)
- [Adding a message of your own](#adding-a-message-of-your-own)
- [Finding a message that does not arrive](#finding-a-message-that-does-not-arrive)

## How a message travels

The devices never talk to each other directly. A device puts a **note** (a small JSON text) into a **notefile** of its own Notecard. The Notecard sends it to Notehub. A **route** in Notehub copies it into a notefile of the other device, and that device reads it from its Notecard.

```
Client                         Notehub                              Server
note.add "telemetry.qo"  ──>   route ClientToServerRelay      ──>   note.get "telemetry.qi"

Server                         Notehub                              Client
note.add "command.qo"    ──>   route ServerToClientRelay      ──>   note.get "config.qi", "relay.qi", ...
  "_target": which Client
  "_type":   which notefile there
```

Without the routes, nothing arrives. Fleets do not carry notes: they only tell Notehub which devices a route or an update is for.

How long it takes depends on the Client. On mains power its Notecard keeps the connection open, and a note is in Notehub within seconds. On solar the Notecard connects about once an hour to fetch notes and every six hours to send those that can wait, and less often on a low battery: see [On a battery](CLIENT_INSTALLATION_GUIDE.md#on-a-battery).

## Rules for notefiles

| Ending | Direction | Request |
|--------|-----------|---------|
| `.qo` | from the device to Notehub | `note.add` |
| `.qi` | from Notehub to the device | `note.get` |

- `note.get` cannot read a `.qo` file, and `note.add` cannot write a `.qi` file.
- A name holds no colon. Older firmware used names such as `fleet:tankalarm-server:telemetry.qi`; the Notecard refuses them.
- The names are constants in `TankAlarm-112025-Common/src/TankAlarm_Common.h` (`TELEMETRY_OUTBOX_FILE` for the sender, `TELEMETRY_INBOX_FILE` for the receiver, and so on). Use the constants, not the text.

Two fields are in most notes:

| Field | Meaning |
|-------|---------|
| `_sv` | The version of the note format, now 1. The Server sets aside a note with a higher number, because it cannot know what the fields mean. |
| `fv` | The firmware version of the Client that sent the note. |

Times are seconds since 1970 (UTC). In a Client's notes they are cut to the whole minute.

## From a Client to the Server

The route **ClientToServerRelay** copies each of these files into the file with the same name and the ending `.qi` on the Server.

| File | When | Sent at once? |
|------|------|---------------|
| `telemetry.qo` | A reading: the first one after a start or a new configuration, one that moved by the sensor's report threshold, and one that somebody asked for (**Update** on the dashboard) | Only when asked for |
| `alarm.qo` | An alarm begins or ends, a sensor fails or works again, something is wrong with the battery, the charger or the solar panel | Yes |
| `daily.qo` | The daily report, in one or more parts. From v2.5.0 on also the log that a SunSaver keeps of its days ([below](#the-solar-chargers-own-log)) | With the last part; the log when the Server asked for it |
| `unload.qo` | A tank was emptied (only with [unload tracking](UNLOAD_TRACKING_GUIDE.md)) | Yes |
| `config_ack.qo` | The answer to a configuration, and the result of a firmware update | Yes |
| `relay_forward.qo` | An alarm here should switch a relay of another Client | Yes |
| `serial_log.qo`, `serial_ack.qo` | The answer to a request for the log | Yes |
| `location_response.qo` | The answer to a request for the position | Yes |

"Sent at once" means that the note asks the Notecard to connect now. Any other note waits for the Notecard's next connection.

### The reading of a sensor

Telemetry, alarms and the entries of the daily report describe a sensor in the same way:

| Field | Meaning |
|-------|---------|
| `k` | The sensor's internal number: `number` in its configuration. The configuration page gives each new sensor the next number that the Client never had (up to v2.5.0: its place on the page) |
| `un` | The number the user gave it (**Display Number**); left out without one |
| `n` | Its name (not in `alarm.qo`) |
| `ot` | What it watches: `tank`, `engine`, `pump`, `gas`, `flow` |
| `mu` | The unit of its level or value |
| `st` | How it is connected: `currentLoop`, `analog`, `digital`, `pulse` |
| `ma` | A good reading of a 4-20 mA sensor, in mA. **There is no level beside it**: the Server works it out from the sensor's range in the configuration. |
| `fault`, `ma_raw` | Instead of `ma`, when the reading failed: a short reason ([the list](TROUBLESHOOTING_GUIDE.md#6-readings-are-wrong)), and what the input gave. Do not use `ma_raw` as a reading. |
| `vt`, `fl`, `rm` | The reading of an analog sensor in V, of a digital one (1 or 0), of a pulse sensor in its unit |
| `lvl`, `cap` | The value and its full scale, for all but 4-20 mA sensors |
| `pg`, `vsup`, `clip`, `lv` | About the loop supply of a 4-20 mA sensor: it switched on (1), its voltage, the reading is as high as the supply allows (1), the supply is too low for a full reading (1) |
| `cv` | The number of the calibration that the Client uses |
| `sf` | 1 while the sensor counts as failed |
| `ru` | 1 when the value is an older one |

`t` is the time of the reading, not of the note. It is left out before the first good reading.

### telemetry.qo

```json
{"c": "dev:860000000000001", "s": "North Lease", "k": 1, "n": "Crude Tank", "un": 1,
 "ot": "tank", "mu": "inches", "st": "currentLoop", "pg": 1, "ma": 11.02, "vsup": 13.0,
 "r": "sample", "t": 1781535480, "v": 12.98, "vs": "mppt", "scInit": 1, "scOk": 1,
 "scLast": 1, "scSpv": 1, "scOkEver": 1, "_sv": 1, "fv": "2.3.1"}
```

| Field | Meaning |
|-------|---------|
| `c`, `s` | Device UID and site name of the Client |
| `r` | Why it was sent: `sample` or `ondemand`; `boot` and `heartbeat` in a registration (below) |
| `v`, `vs` | Supply voltage, and where it was read: `mppt` (over the charger's RS-485 line) or `vin-divider`. Left out when the Client reads neither. |
| `scInit`, `scOk`, `scLast`, `scSpv`, `scOkEver` | With a SunSaver set up, 1 or 0: the RS-485 port works, the charger answers, the last poll was answered, its settings were read (`scSpv` is gone from v2.5.0 on: they were read at wrong register numbers, and the Server's pages do not show it any more), it has answered since the start |
| `scGap` | From v2.7.1 on, and only where it has grown: how long the Client lets the RS-485 line rest before each request to the SunSaver, in ms (200, 800 or 1000; it is built with 50). It grows when requests that followed an answer bring nothing back (each one until the Client has read the charger once after its start, three in a row from then on), and stays until the Client's next start. From 800 on the Client reads less of the charger beside the battery's values |
| `scErr`, `scResMs`, `scMaddr`, `scLastOkS`, `scImpl` | Only while it does not answer: kind of error (`to` no answer, `crc`, `ida`, `ifu`, `?`), time of the last answer in ms, register, seconds since the last good poll, 1 when it answered with values that cannot be |

**Registration.** A Client without any sensor sends a short note into the same file, at its start and every six hours: `c`, `s`, `r`, `t`, and `"mc": 0`. It has no `k`. The Server then lists the Client.

### alarm.qo

For a sensor, `y` is one of:

| `y` | Meaning |
|-----|---------|
| `high`, `low` | The level crossed a limit |
| `triggered`, `not_triggered` | A digital sensor changed to its alarm state |
| `clear` | The alarm is over |
| `relay_timeout` | A relay that this sensor switched on ran into its time limit |
| `sensor-fault`, `sensor-stuck`, `sensor-recovered` | The sensor stopped working, does not move, works again |

The first six come with `c`, `s`, the reading of the sensor, both limits (`th`, `tl`), `t`, and `"se": true` when the sensor may send texts. The last row, and a `clear` after a new configuration, come with `c`, `s`, `k`, `t` and `rd` (0 or the reading) only.

For the Client as a whole there is no `k`:

| `y` | Other fields |
|-----|--------------|
| `solar` | `alert` (`battery_low`, `battery_critical`, `battery_high`, `no_charge`, `comm_fail`, `panel_dark`, `panel_ok`), and the charger's voltages and current (`bv`, `av`, `ic`) |
| `solar` (from v2.5.0 on) | `alert` (`load_cut_near`, `load_cut`, `load_cut_clear`, `load_on`, `charger_fault`), the battery's voltage `bv`, and `lvd`, the voltage at which the charger switches its LOAD output off (where the Client knows it), or for `charger_fault` the faults that are new, `flt`. Also `up`, the seconds that the Client had run when it found the alarm (counted on where its `millis()` starts over after 49.7 days), and `run`, a mark of that run of the Client (made of the microseconds that it had run when it first said it, in an alarm of the charger or in a daily report, of its clock's second then where the clock was set, and of the run's number in the Client's count of its runs), and `rn`, that number itself where the Client keeps a count (the count in its lower 16 bits, a tag of the counting in its upper 16): of one run the Server takes the alarm with the greater `up` as the newer, whichever note reached it last and whether or not the Client's clock was set (`t` is 0 where it was not), and of two runs with numbers of one counting it takes all that the earlier one said as older than what the later one says |
| `battery` | `alert` (`low`, `critical`, `high`, `declining`, `recovered`), `v` |
| `battery_failure` | The battery stays empty, and the Client goes on as one without a battery: `v`, `failCount` |
| `power` | A new power state: `from`, `to` (`NORMAL`, `ECO`, `LOW_POWER`, `CRITICAL_HIBERNATE`), `v`, `dur` (seconds in the old state). There is no `v` when the Client has lost its battery reading and goes to `NORMAL` for that: this note starts no connection of its own and goes with the Notecard's next one. Up to v2.6.0 the Client sends no note then |
| `solar_sunset` | A Client that runs only by day goes to sleep |
| `i2c-error-rate` | Many errors on the way to the expansion module: `errs`, `recs`, `ok`, `or` |

The last five of the solar alerts are the charger's own. Their `t` is to the second, as one of them can follow another within a minute; that of the Client's other alarms is of the full minute. When each is sent, and the three numbers of `flt`, are in the [Client's README](../../TankAlarm-112025-Client-BluesOpta/README.md#the-chargers-own-alarms-and-figures). An alarm with `"se": true` asks for a text and an email. Of the changes of the power state only the one into `CRITICAL_HIBERNATE` does.

### daily.qo

```json
{"c": "dev:860000000000001", "s": "North Lease", "t": 1781506800, "p": 0, "m": false,
 "v": 12.98, "vs": "mppt",
 "solar": {"commOk": 1, "scInit": 1, "bv": 12.98, "av": 17.4, "ic": 1.22, "bvMin": 12.61, "bvMax": 14.32},
 "battery": {"v": 12.98, "src": "mppt", "vMin": 12.61, "vMax": 14.32},
 "alarms": [],
 "sensors": [{"n": "Crude Tank", "k": 1, "un": 1, "ot": "tank", "mu": "inches",
              "st": "currentLoop", "pg": 1, "ma": 11.02, "vsup": 13.0, "t": 1781506080}],
 "_sv": 1, "fv": "2.3.1"}
```

| Field | Meaning |
|-------|---------|
| `p`, `m` | The part of the report, from 0, and whether more follow. A part is at most 960 bytes; the sensors that do not fit go into the next one. |
| `solar` | The charger, with `panel`: the solar panel's day (its fields are described at the top of `TankAlarm_PanelDay.h`). While the charger does not answer it holds `"commOk": 0` and error counts. From v2.5.0 on also `chg`, what the charger says of itself ([its fields](../../TankAlarm-112025-Client-BluesOpta/README.md#the-chargers-own-alarms-and-figures)), and with it `at`, the report's time to the second, `up`, the seconds that the Client had run at that time, `run`, the mark of that run, and `rn`, the run's number where the Client counts its runs, as the charger's alarms have them: by `run` and `up` the Server gives the report its place among the alarms of that run, and by `rn` among the Client's runs. A block without `chg` says nothing of the charger: a Client that had no memory for it sends the day's figures with its next report. |
| `battery` | Voltage now, and the lowest and highest since the last report |
| `power` | Only outside the state `NORMAL`: `state`, `v`, `sleepMs`, `stateDurSec` |
| `sig` | From v2.4.0 on, and only while the cellular signal is very weak (1 of 4 bars): `bars`, `rssi`, `rsrp`, `rsrq` and `rat` from the Notecard's `card.wireless`. A report without it means that the signal is better, or not known. |
| `link` | From v2.4.0 on, and only when the Notecard was out of contact with Notehub for hours since the last report: `gap` (the longest such time, in minutes, at least), `rst` (how often the Client restarted it in that time), `why` (its own codes for the reason, such as `{network}`) |
| `alarms` | The sensors with an alarm: `k`, `hi`, `lo`. An empty list means none; the Server ends what it still shows. |
| `sensors` | The readings, as above |

All but `c`, `s`, `t`, `p`, `m` and `sensors` are in part 0 only.

#### The solar charger's own log

From v2.5.0 on a Client that reads a SunSaver MPPT also sends the log that the charger keeps by itself, about one record for each of its last 30 days. The records come in this file, in notes of their own that are no part of a report:

```json
{"c": "dev:860000000000001", "s": "North Lease", "y": "chglog", "t": 1781506791, "p": 8, "m": true,
 "log": {"h": 20345, "ago": 620, "prev": 1781420391, "n": 16, "b": ["T3MAAAAAEJQTCwCwAKsAAAAAGwMAXAAAAIwAAAAAAAA"]},
 "_sv": 1, "fv": "2.4.1"}
```

| Field | Meaning |
|-------|---------|
| `y` | `chglog` marks the note. A daily report has no `y` |
| `t` | The time of the note, to the second, and later than that of the one before it, also where the Client makes two within a second. The Server puts these notes in the order of their times, whenever they come, so the Client makes none before its clock is set |
| `log.h`, `log.ago` | The charger's hourmeter, and how many seconds before `t` the Client read it. With the two the Server gives the records their dates |
| `log.n` | Which of the log's 32 places the records are from: a bit for each, place 0 the lowest |
| `log.b` | Those records, in the order of the bits: the 16 registers of each as the charger gave them, the higher byte of each first, in base64 |
| `log.all` | 1 when these are all the records that the log has |
| `log.prev` | When they are not: the `t` of the Client's last note with records before this one, if there was one since its start. Where the Server does not have that one, it asks for all of the log |
| `log.no` | In place of `n` and `b`, when the Server asked and the Client has no log to send: 1 the charger answers that it has none, 2 the charger does not answer, or the Client does not read one |
| `p`, `m` | Always 8 and `true`. A Server with firmware up to v2.4.0 takes such a note for a late part of a daily report. It finds nothing in it, and changes nothing |

All of the log goes out once after a start of the Client (about 1.6 KB), when the Client finds that the log was cleared (with no record in it, if none is left), and when the Server asks for it (`telemetry_request`, below). A Client up to v2.8.0 also takes the log for cleared where the charger has only emptied the place of its oldest record, as the one at the Silas site did when it wrote a day's record into the place before; after v2.8.0 nothing goes out for that. With each daily report goes what is new or has changed since, as a rule one or two records (about 200 bytes). What the registers of a record mean is in `TankAlarm_ChargerLog.h`: the Client makes nothing of them, the Server does. A Server up to v2.7.1 takes the hours of a real charger's record from the wrong bytes and so gives its days no dates; the notes themselves are the same before and after.

### unload.qo

`c`, `s`, `k`, the highest and the lowest level (`pk`, `em`) with the unit `mu`, the time of the peak (`pt`) and of the note (`t`), both readings in mA for a 4-20 mA sensor (`pma`, `ema`), and `"sms": true`, `"email": true` as switched on.

### config_ack.qo

| Field | Meaning |
|-------|---------|
| `c` | Device UID |
| `st` | `applied` or `failed` |
| `cv` | The version of the configuration, as it came in `_cv`. The Server ignores an answer for another version. |
| `message`, `epoch` | A line for people, and the time |

The result of a firmware update comes in the same file, so that it needs no route of its own: `st` is `ota-applied`, `ota-reverted` or `ota-stage-failed`, with `target_v`, `from_v` and `reason`.

### The other files

| File | Fields |
|------|--------|
| `relay_forward.qo` | `target` (the other Client's UID), `client` (the sender), `relay` (1 to 4), `state`, `source` |
| `serial_ack.qo` | `client`, `status` (`processing`, then `complete`) |
| `serial_log.qo` | `client`, `logs`: up to 20 entries with `timestamp` and `message` |
| `location_response.qo` | `client`, `valid`, `lat`, `lon`, or `error` |

### power.qi, from the Client's Notecard itself

The Notecard keeps a file of its own, `_health.qo`. It writes a note there when its supply goes, on the capacitor of the Blues expansion, and when the supply is back. The Client turns this on at every start (`card.voltage` with `usb`, `alert` and `sync`; from v2.4.0 on). The route **PowerToServerRelay** ([Step 8](NOTEHUB_ROUTES_SETUP.md#step-8-create-route-6--powertoserverrelay-optional)) makes a note in the Server's `power.qi` of it:

| Field | Meaning |
|-------|---------|
| `c`, `t` | The Client's device UID, and the time of the Notecard's note (of its arrival in Notehub, when the Notecard did not know the time yet) |
| `x` | The Notecard's text. The Server goes by three words in it: `{usb-disabled}` (the supply is gone), `{usb-enabled}` (it is back) and `brown-out` (the Notecard has started after a power loss) |
| `v` | The Notecard's own voltage, about 5V. It is not the battery's |

### Files without a route

Two files have no route and stay in Notehub, for you to read there: `diag.qo` (the Client had to restart its I2C bus) and `health.qo` (memory, uptime and error counts every six hours; only in a build with `TANKALARM_HEALTH_TELEMETRY_ENABLED`).

## From the Server to a Client

The Server writes every command into one file, `command.qo`. Two fields in the body tell the route **ServerToClientRelay** where it goes:

| Field | Meaning |
|-------|---------|
| `_target` | The Client's device UID |
| `_type` | The file on the Client, without its ending |

| `_type` | File there | Other fields | Sent when |
|---------|-----------|--------------|-----------|
| `config` | `config.qi` | The whole configuration, `_cv` (its version) and `_ts` (the time it was sent) | **Save to Device**; again every hour, up to 5 times, until the Client answers |
| `relay` | `relay.qi` | `relay` (1 to 4), `state`, `source`; or `relay_reset_sensor` (the sensor's place, from 0) | A relay forwarded for another Client, `POST /api/relay`, **Clear Relay Alarm** |
| `telemetry_request` | `telemetry_request.qi` | `request: "telemetry"`, or from v2.5.0 on `"charger_log"` for the solar charger's own log | **Update** on a dashboard card; **Read charger log** on the site page. The Server also asks for the log by itself, once a day at most, while it has only a part of it, as after its own restart |
| `sync_request` | `sync_request.qi` | `request: "sync"` | **Request Client Sync** |
| `serial_request` | `serial_request.qi` | `request: "send_logs"` | The **Serial Monitor** page |
| `location_request` | `location_request.qi` | `request: "get_location"` | The temperature for a calibration |

**Order of configurations.** A Client keeps the time of the configuration it holds and sets aside one that is not newer. The Server also deletes an unsent configuration for the same Client before it adds a new one.

**A relay of another Client.** The Client with the alarm writes `relay_forward.qo`. The Server reads it, logs it and writes a `relay` command for the target. One note switches one relay. The present firmware does not yet move the Opta's own relay contacts: see [Known limitation](RELAY_CONTROL_GUIDE.md#known-limitation).

## Between the Server and a Viewer

| File | From | Content |
|------|------|---------|
| `viewer_summary.qo` | Server, at 0, 6, 12 and 18 h UTC and when a Viewer asks (once a minute at most); from v2.4.0 on also when somebody changes the Viewers' contacts on the Server, and once more every half hour while it could not be sent | `sn`, `si` (name and UID of the Server), `ge` (the time), `rs`, `bh` (interval and first hour), `net` (the Viewer's network settings, if set on the Server), `vc` (the contacts that Viewers added; from v2.4.0 on also when there are none, and `vcu` in its place while the Server cannot read them), `sensors` |
| `viewer_contacts.qo` | Viewer, when somebody saves its **Contacts** page | `vi` (UID of the Viewer), `t`, `contacts`: always the whole list, each with `id`, `name`, `phone`, `email` |
| `viewer_request.qo` | Viewer, **Request Update** | `vi`, `t` |

An entry of `sensors` has `c`, `s`, `n`, `k`, `un`, `ot`, `st`, `mu`, `ct` (contents), `l` (the level), `ma` or `vt`, `flt` (a fault), `d` (change over 24 hours), `a` and `at` (alarm and its kind), `sz` (reminders off until), `u` (when the last note about it came) and `v` (the Client's supply voltage).

The summary goes over the route **ServerToViewerRelay**, the Viewer's two files over **ClientToServerRelay**.

## Texts and emails

- **`sms.qo`**: `message` and `to`, one note for each number.
- **`email.qo`**: `to`, `subject`, `message`, `type: "alarm"` and `id` for an alert. The daily report has `sensors` instead of a message, from v2.5.0 on each with the time at which it was read. The formats are in the [routes guide](NOTEHUB_ROUTES_SETUP.md#what-the-server-sends-1).
- **`sms_inbound.qi`**, **`email_inbound.qi`**: an answer to a text or an email, `from` and `body`. Twilio or the Apps Script writes them to the Server through the Notehub API, so there is no `.qo` file for them.

## How a note is sent

`publishNote()` in the Client writes nearly all of its notes:

1. It adds `_sv` and `fv`, and writes the JSON text.
2. It asks the Notecard to add the note (`note.add`), with `"sync": true` for one that should go at once.
3. If the Notecard does not answer or refuses, it keeps the note in flash (`/cfg/pending_notes.log`, up to 16 KB) and tries again later. So an alarm is not lost while the Notecard is stuck. When that file is full, the oldest notes go first. The solar charger's alarms stay before the others then (up to 4 KB and 16 of them), as each is sent only once.

The answers to the Server's requests and `relay_forward.qo` are not kept: when the Notecard does not take one, it is lost. A configuration's answer is tried again.

The Server gives each text and email two tries. It keeps an alert about a solar panel or its battery until the Notecard has it, tries the text that a Client is silent, and the one that it reports again, at up to three hourly looks until the Notecard has taken it for somebody, and sends a configuration again until the Client answers. Its other commands get one try; the page says when it failed.

## How a note is read

All three devices read in the same way. `processNotefile()` in the Server is the example:

1. `note.get` **without** `delete`: look at the oldest note.
2. Work on it.
3. `note.get` with `"delete": true`: take it away.

So a restart in the middle loses nothing; the note is worked on again after the start. The Server takes a note that is no valid JSON away after three tries, and one with a higher `_sv` at once, so that neither blocks the ones behind it.

| Device | Looks into its files |
|--------|----------------------|
| Server | Every 5 seconds, at most 10 notes of a file each time |
| Client on mains power | Every 10 minutes |
| Client on solar | Every hour. In the lowest power state it looks only into `config.qi`; up to v2.6.0 it looks into no file there. Up to v2.3.1 only every 4 hours in `ECO` and every 12 in `LOW_POWER`. |
| Viewer | Every 30 seconds. Up to v2.3.1 only at 0, 6, 12 and 18 h UTC, which is the moment the Server sends its summary, so the Viewer shows the one before it; and every 30 seconds for 5 minutes after **Request Update**. |

A Client takes one configuration and one relay command at each look.

## Adding a message of your own

1. Add the names of the file, one with `.qo` and one with `.qi`, to `TankAlarm_Common.h`.
2. From a Client: fill a `JsonDocument` and call `publishNote()`. From the Server to a Client: write into `command.qo` with your own `_type`; then the route needs no change.
3. In the receiver, write a handler. In the Server, add a line to `pollNotecard()`. Check the fields before you use them: the note may come from an older firmware.
4. In Notehub, add the new `.qo` file to the notefiles of the route **ClientToServerRelay** ([Event filters](NOTEHUB_ROUTES_SETUP.md#3d-configure-event-filters)). Without that the note stays in Notehub.
5. Keep the note small. A field may be added at any time. Raise `NOTEFILE_SCHEMA_VERSION` only when an existing field gets another meaning, and update the Server first: an older one throws such notes away.

## Finding a message that does not arrive

Follow it from its start:

1. **Notehub, Events:** is there an event from the sending device with that `.qo` file? If not, the fault is at the device: read its serial output, and look at its last contact under **Devices**.
2. **The event's route log:** did the route run, and what did it get back? If it did not run, the file is missing in the route's filter, or the device is in the wrong fleet. An answer such as 401 or 404 is explained in the [routes guide](NOTEHUB_ROUTES_SETUP.md#troubleshooting).
3. **Events of the receiving device:** a note that waits there for the device is listed until the device fetches it. A solar Client can take up to two hours.
4. **The receiving device's log:** the Server's **Serial Monitor** page and its **Transmission Log** show what it read and wrote.
