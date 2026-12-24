# Unload Tracking: Reference

What the function does, its settings and how to turn it on: [Unload Tracking Guide](../Tutorials/Tutorials-112025/UNLOAD_TRACKING_GUIDE.md). This page has the formats, for work on the firmware or on a program of your own.

## Settings

Keys of an entry in the configuration's `sensors` array. A key that is left out leaves the Client's setting as it is.

| Key | Type | Default | Taken as |
|-----|------|---------|----------|
| `trackUnloads` | bool | `false` | When the key is there, tracking starts anew |
| `unloadDropPercent` | number | 50 | Limited to 10 to 95 |
| `unloadDropThreshold` | number | 0 | Negative counts as 0. 0: not used |
| `unloadEmptyHeight` | number | 2.0 | Negative counts as 0. 0: the default |
| `unloadAlarmSms` | bool | `false` | |
| `unloadAlarmEmail` | bool | `true` | |

Fixed at build time: `UNLOAD_MIN_PEAK_HEIGHT` (12.0) and `UNLOAD_DEBOUNCE_COUNT` (3). The code is in `evaluateUnload()` and `sendUnloadEvent()`.

## The Note

The Client adds one note to `unload.qo`. The Notehub route **ClientToServerRelay** delivers it to the Server as `unload.qi`.

```json
{
  "c": "dev:864475044123456",
  "s": "North Farm",
  "k": 1,
  "pk": 90.0,
  "em": 4.5,
  "pt": 1766300400,
  "t": 1766354400,
  "pma": 19.2,
  "ema": 4.3,
  "sms": true,
  "email": true
}
```

| Field | Meaning |
|-------|---------|
| `c`, `s`, `k` | Client UID, site, the sensor's internal number: `number` in its configuration, which the configuration page has in the sensor's heading. It is not the Display Number (`userNumber`) |
| `pk`, `em` | Peak and level left, in the sensor's unit |
| `pt`, `t` | Time of the peak and of the unload: seconds since 1970 (UTC), cut to whole minutes |
| `pma`, `ema` | The sensor's current at both times. Only from 4 mA up, so only with 4-20mA sensors |
| `mu` | Unit. Left out when the Client has none set; the Server then takes inches |
| `sms`, `email` | Only there when `true` |

If the Notecard cannot be reached, the note waits in the Client's buffer in flash and goes out later.

## The Server

`handleUnload()` writes the unload into a list of the last 50 (`MAX_UNLOAD_LOG_ENTRIES`, in memory), sends the text and the email, and sets the sensor's present level to `em`. A note whose `k` is not a whole number from 1 to 255 is dropped.

Text and email name the sensor by its site and label, with `#N` behind them only when it has a Display Number:

```
North Farm Fuel Tank #7 unloaded: 85.5 inches delivered (peak 90.0, now 4.5)
```

`GET /api/unloads` (needs a login) returns the list, newest first:

```json
{
  "count": 1,
  "unloads": [
    {
      "t": 1766354400, "pt": 1766300400,
      "s": "North Farm", "c": "dev:864475044123456", "n": "Fuel Tank", "k": 1, "un": 7,
      "pk": 90, "em": 4.5, "dl": 85.5,
      "pma": 19.2, "ema": 4.3,
      "mu": "inches",
      "sms": false
    }
  ]
}
```

`dl` is `pk` less `em`. The note carries no label and no Display Number, so `n` and `un` are what the Server knows of the sensor: `n` is empty when it has no label for it, and `un` is left out when the sensor has no Display Number. `sms` says that the Client asked for a text, not that one went out. Up to v2.5.0 `n` is always `Tank` and there is no `un`; up to v2.3.1 `sms` is always `false`.
