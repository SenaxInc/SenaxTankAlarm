# Unload Tracking Guide

**A message when a tank that is filled slowly and emptied in one go has been emptied**

For firmware v2.3.1 (December 2026).

---

## What It Does

The Client remembers the highest level of a tank. When the level then falls by half (or by what you set), it reports an **unload**: when the tank was fullest, when it was emptied, and how much was taken out. The Server can send this as a text and as an email, and keeps a list.

> **State of this function up to v2.6.0:** the detection, the texts and the emails work, but no page has a switch for it. You turn it on through the Server's API (below). The list of unloads has an address of its own, `/api/unloads`, and is not shown on a page.

| Fits | Does not fit |
|------|--------------|
| Milk tanks, collected every day or two | A fuel tank that a truck **fills** and that is used up slowly. A delivery raises the level, and that is no unload |
| Used oil, waste water, produced water | Tanks with flow in and out all the time |
| Any tank that a truck comes to empty | Tanks lower than about 2 feet |

It works for level sensors on tanks. Do not use it for gas pressure or RPM.

---

## How an Unload Is Recognized

1. Tracking starts at the first reading of **12 inches** or more.
2. The highest reading from then on is the **peak**.
3. When **3 readings in a row** are at or below the trigger level, the Client reports the unload. The trigger level is the peak less 50%.
4. Tracking starts again at the next reading of 12 inches or more.

What follows from this:

- **The report comes late.** With a reading every 30 minutes it comes 60 to 90 minutes after the tank was emptied.
- **A quick refill hides an unload.** If the level is above the trigger level again before the third reading, nothing is reported. For a tank like that, read more often.
- **The peak is kept in memory only.** After a restart of the Client (power cut, firmware update) tracking begins again with the level it finds.
- **A low alarm goes off too**, if the tank has one and is emptied below its limit. Set the limit below the usual level left, or do without it.

---

## The Settings

Each sensor has its own. The names are those of the sensor's entry in the configuration.

| Name | Default | Meaning |
|------|---------|---------|
| `trackUnloads` | `false` | Turns the tracking on |
| `unloadDropPercent` | `50` | How far the level must fall, in percent of the peak. 10 to 95 |
| `unloadDropThreshold` | `0` | How far it must fall **at least**, in inches. 0 means no such limit. If both are set, both must be met |
| `unloadEmptyHeight` | `2` | Level to report when the reading is at or below the sensor's mount height, where a pressure sensor cannot measure. 0 counts as 2 |
| `unloadAlarmSms` | `false` | Send a text |
| `unloadAlarmEmail` | `true` | Send an email |

Fixed in the firmware are the 12 inches and the 3 readings. If you build the Client yourself, you can set other values for `UNLOAD_MIN_PEAK_HEIGHT` and `UNLOAD_DEBOUNCE_COUNT`: [values for your own build](ADVANCED_CONFIGURATION_GUIDE.md#values-for-your-own-build).

### Examples

| Tank | Settings |
|------|----------|
| Milk tank, 80 in, always emptied completely | `unloadDropPercent` 75 |
| Waste tank, 100 in, half full or full when the truck comes | `unloadDropPercent` 50, `unloadDropThreshold` 30 |
| Tank of 36 in | `unloadDropPercent` 40 |
| Tank that keeps a rest of 20 in | `unloadDropPercent` 60. The rest is above 12 inches, so tracking goes on at once with the rest as the new peak. That does no harm |

---

## Turning It On

Configure the Client on its configuration page first and wait until it has confirmed. Then:

1. Log in to the dashboard in a browser on a computer. Stay on the dashboard and open the browser's console (F12, **Console**).
2. Paste this, with the UID of your Client and the right sensor. `sensors[0]` is the first sensor on the configuration page, `sensors[1]` the second:

   ```js
   const uid = 'dev:864475044123456';
   const { config } = await (await fetch('/api/client?uid=' + encodeURIComponent(uid))).json();
   Object.assign(config.sensors[0], {
     trackUnloads: true, unloadDropPercent: 50, unloadAlarmSms: true, unloadAlarmEmail: true
   });
   await (await fetch('/api/config', {
     method: 'POST', headers: { 'Content-Type': 'application/json' },
     body: JSON.stringify({ client: uid, config })
   })).text();
   ```

3. The answer is `OK`. The Client takes the settings over the next time it looks for a configuration: within 10 minutes on grid power, up to 2 hours on solar.

> ⚠️ **The configuration page does not know these settings.** When you save the page later, the Client keeps them, but the Server's copy no longer has them. So a new or reset Client does not get them back: repeat the steps above after replacing one. The Client also keeps them for a place in its list of sensors, not for a sensor: when you remove one that is not the last, the ones after it move up, so repeat the steps then, too. To turn the tracking off, send `trackUnloads: false` in the same way.

More on this method: [settings without a field](ADVANCED_CONFIGURATION_GUIDE.md#settings-without-a-field).

---

## What You Get

**Text and email**, to the people who get this sensor's alarms under **Contacts**:

```
North Farm Diesel Fuel Tank unloaded: 68.5 in delivered (peak 74.0, now 5.5)
```

"Delivered" is the amount taken out of the tank. The sensor is named by its site and label, and by its Display Number when it has one: `North Farm Diesel Fuel Tank #7 unloaded: ...`. Up to v2.5.0 the text has the site and the sensor's internal number instead: `North Farm #1 unloaded: ...`. The email comes at once, with the subject "TankAlarm Unload Report". Unloads are not part of the daily email.

**The list:** open `http://<server>/api/unloads` in the browser in which you are logged in. It has the last 50 unloads, newest first. They are held in memory: a restart of the Server clears the list.

| Field | Meaning |
|-------|---------|
| `t`, `pt` | Time of the unload and of the peak, in seconds since 1970 (UTC) |
| `s`, `c`, `k` | Site, Client UID, the sensor's internal number |
| `n`, `un` | The sensor's label and Display Number (`un` is left out when it has none). Up to v2.5.0 `n` is always `Tank` and there is no `un` |
| `pk`, `em`, `dl` | Peak, level left, difference |
| `pma`, `ema` | The sensor's current in mA at the peak and at the end |
| `mu` | Unit |

**From inches to gallons:** multiply by the tank's gallons per inch. For an upright cylinder that is 0.0034 × diameter × diameter (in inches): a tank of 72 inches has 17.6 gallons per inch, so 68.5 inches are about 1,207 gallons. For lying cylinders use the tank's strapping chart. Compare a few unloads with the truck's ticket before you rely on it, and do not use it for billing: this is no certified meter.

---

## When It Does Not Work

| What you see | What to check |
|--------------|---------------|
| No unload reported | Was the level at 12 inches or more before? Did it fall by the percentage **and** by the amount set? Did it stay low for 3 readings? Did the Client restart in between? |
| | The Client's log (**Serial Monitor**) has "Unload:" with the figures when one was reported. If the line is there, look at the Server: [Troubleshooting](TROUBLESHOOTING_GUIDE.md) |
| Unloads that were none | Raise `unloadDropPercent`, or set `unloadDropThreshold`. Check the wiring if the level jumps |
| The level left is always 2.0 | With an ultrasonic sensor, firmware up to v2.3.1 reports `unloadEmptyHeight` whatever is left. With a pressure sensor it means the level is below the sensor |
| No text | `unloadAlarmSms` must be `true`, and somebody must get this sensor's alarms by text under **Contacts** |
| The settings are gone | The Client was replaced or reset: see "Turning it on" |

---

## See Also

- [Client Installation Guide](CLIENT_INSTALLATION_GUIDE.md)
- [Sensor Calibration Guide](SENSOR_CALIBRATION_GUIDE.md)
- [Format of the unload note](../../TankAlarm-112025-Client-BluesOpta/UNLOAD_TRACKING.md)
