# Historical Data Architecture - TankAlarm 112025 Server

How the Server stores past readings, how long it keeps them, and how they can be read.

*Checked against firmware v2.3.1, December 2026*

## Overview

| Tier | Where | Holds | Read by |
|------|-------|-------|---------|
| **Hot** | RAM, saved every hour to `/fs/history/hot_tier.json` | The last 90 readings of each sensor, for up to 20 sensors in all | The History page and the dashboard's small curves |
| **Warm** | `/fs/history/daily_YYYYMM.json` | One row per sensor and day: the current month and the 3 before it | `/api/history/compare` and `/api/history/yoy`, and the monthly archive |
| **Archive** | FTP server, `<path>/history/YYYYMM_history.json` | One summary per sensor and month (lowest, highest, average, number of readings) and the month's alarms, if FTP is set up | The same two addresses |

**What this means for the History page:** it draws the hot tier only. Its range list goes up to two years, but a chart never holds more than the last 90 readings of a sensor (`dataInfo.readingsPerSensor`), and the page says so above the charts. A Client that reports once a day fills that in three months, one that reports every half hour in two days. The daily summaries and the archives are there for longer looks, but no page shows them yet.

A Client does not send every sample. It reports at its start, after a configuration, on an alarm, on a change (if **Report on Change** is set), on request and once a day, and only what it reports can enter the history.

### Settings

`/fs/history_settings.json` keeps the retention: 90 days hot, 24 months for the daily summaries (limited to 4 months of files by `MAX_DAILY_SUMMARY_MONTHS`), and whether months go to the FTP server. The FTP switch is **Archive history to FTP** under **Server Settings**.

### Schedule

| When | What |
|------|------|
| Every hour | Roll finished days up into the daily summaries, remove what is too old, save the hot tier |
| From the 1st of the month, at 03:00 **UTC** | Archive the past month to the FTP server, if that is switched on. If it fails, it is tried again the next day |
| When a Client is removed | Archive its records to the FTP server, if FTP is set up |

## Storage in Detail

### Hot Tier

A ring of 90 snapshots per sensor in RAM. `/fs/history/hot_tier.json` is written once an hour, and only if something changed. After a power cut, the readings since the last save are missing from the charts.

### Warm Tier: Daily Summaries on Flash
Each month is one JSON array in `/fs/history/daily_YYYYMM.json` (UTC days). Each
row summarizes one sensor for one day, about 120 bytes:

```json
{"d":20260921,"c":"dev:864475...","k":1,"mn":41.2,"mx":44.0,"av":42.7,"op":41.2,"cl":44.0,"al":0,"vt":12.4,"n":24}
```

`d` date (YYYYMMDD), `c` client UID, `k` sensor index, `mn`/`mx`/`av` min/max/mean
level, `op`/`cl` level of the earliest/latest snapshot, `al` alarm count, `vt` mean
voltage (0 = none), `n` snapshots summarized. A row is identified by (`d`, `c`, `k`).
A full 20-sensor month is about 76 KB.

How it is maintained (S-D03, `WarmTierStore.h`; host tests in `tests/host/warm_store`):
- **Hourly rollup**, run before the hot-tier prune. It rolls every day the hot tier
  still holds that has not been rolled yet, up to yesterday, in batches of at most
  8 days within one month: at most 16 batches, 2 file rewrites and 8 s per hour.
  Days that have readings in the hot tier but were not rolled up yet (server off, or
  clock not set, at midnight) are rolled up later; days before the oldest hot-tier
  snapshot, before the retained months, or more than 92 days back are not. Days
  without readings stay blank. The hot-tier prune does not remove snapshots from a
  day the rollup has not processed yet (a backfill that takes several hours, or a
  month retried after errors); it removes them once the rollup has moved past it.
- **After a reboot** the first rollup re-checks the whole window. A day whose row is
  missing, or whose recomputed row has a larger `n`, is written; unchanged days are
  only read. A snapshot or alarm that arrives for a day already rolled up marks that
  day, and the next rollup re-rolls it.
- **Snapshots saved by v2.2.15 or earlier** (loaded from an older `hot_tier.json`) stay
  in the hot tier for the charts but never enter a daily row: that firmware also
  recorded reused, placeholder and alarm values and receive times, and the file does not
  say which. So the first boot after the update neither rewrites the rows that firmware
  wrote nor rebuilds days it lost (H-23) or had not rolled up yet (an update in the first
  hour after midnight), and the update day's row holds only readings received after the
  update. `hot_tier.json` keeps count of these snapshots (`lg`, the oldest entries of a
  sensor) until they leave the ring.
- **Merge rules**: files are read one row at a time through a small buffer, so memory
  use does not depend on the file size. A stored row is replaced only by a row with a
  larger `n`, or with the same `n` and a higher alarm count (an alarm that arrived after
  the day was rolled up); the higher alarm count is always kept. All other rows are
  copied byte for byte, including keys this firmware does not know. If nothing changes,
  nothing is written. A row too long to store (over 256 bytes, e.g. from an absurdly
  long client UID) is left out with an error and never replaces the stored row.
- **Failures never empty a file.** Only a missing file (ENOENT) starts a new one. A
  read, write or allocation failure leaves the file as it was and is retried the next
  hour. After 6 failed hours in a row (a batch that gets through, e.g. the month
  before, starts the count again) the rest of that month is skipped until the next
  restart (counted in `skippedDays`), so one bad file cannot hold up the days after
  it. A file that cannot be parsed is rebuilt from its readable rows plus the new
  rows, and the original is kept as `daily_YYYYMM.json.bad`. Writes go to
  `daily_YYYYMM.json.tmp` and are renamed over the file. A `.tmp` left by a power cut
  is dropped when the month file exists; when it does not (the month's first write, or
  a rebuild cut between moving the original to `.bad` and the rename), the `.tmp` is
  the only complete copy and is renamed into place if it reads completely.
- **Retention**: the current month and the 3 months before it
  (`MAX_DAILY_SUMMARY_MONTHS`). The hourly prune removes older month files with their
  `.tmp`/`.bad` files, handles a retained month's leftover `.tmp` as above, and sets
  `warmTierAvailable` (also checked at boot).
- **Readers** (`/api/history/compare`, `/api/history/yoy`, and the monthly FTP archive)
  stream the file and use a month only if it reads completely; otherwise they fall back
  as if it were missing.
- **Diagnostics**: `/api/system-status` has a `warmTier` block (last rollup, next day,
  writes, unchanged batches, I/O and memory errors, quarantined files, late-data marks,
  tick time). Failures are logged to the server serial log (source `history`). A bench
  build with `-DTANKALARM_WARM_SELFTEST` times a full 20-sensor month (merge, re-check
  and scan) once at boot and prints the heap it used; it is not for field units.

Downgrading to v2.2.15 or earlier brings back H-23 (month files of 8 KB or more are
reset to one day at the next rollup).

#### What Enters History
The hot tier, and so every daily row, holds only fresh readings, on the day they were
taken (S-D03):
- **Fresh readings only.** A telemetry value the client reused (`ru`) or sent for a
  failed sensor (`sf`), a faulted read (`fault`), and a current-loop value without a raw
  mA from 4 to 20 (telemetry or daily report) update the dashboard but are not recorded.
  The server has no level for a current-loop read outside 4-20 mA (the client sends
  3.6-21 mA as valid) and would record 0. The daily report is different: each sensor's
  value is its last valid reading and its `t` that reading's time (no `t` when there is
  none), so a sensor flagged `ru` or `sf` there brings that reading, which is recorded at
  its own time and only once (see below). A current-loop sensor flagged `ru` sends no mA.
- **No on-demand notes from clients older than v2.2.16.** Such a client answers an
  on-demand request (the dashboard's Update) for a sensor it has not sampled since boot,
  e.g. a solar-only client whose sensor voltage gate is closed, with its boot value (0,
  with no `ru` or `sf`) stamped with the send time. The note does not show this, so no
  on-demand note from such a client (or one without `fv`) is recorded; its readings
  still enter through sample telemetry and the daily report. From v2.2.16 (#318) the
  client leaves `t` out in that case.
- **No snapshots from alarm notes.** An alarm note's `t` can be when it was sent rather
  than when its value was read: seconds later on a current-loop client, hours later for a
  `relay_timeout` or for the `clear` sent when a config push turns alarms off. The note
  does not say which, so its value is not recorded; the reading enters history through
  telemetry or the daily report at its own time, and the alarm counts in `al`.
- **Stamped with the client's acquisition time, never a guessed one.** The time is the
  note's `t` (the per-sensor `t` in daily reports), stored in whole seconds. A reading
  without a valid `t` (before 2020, or more than 1 h ahead of the server clock) is left
  out rather than stamped with the time it was received. This leaves out readings taken
  before a client's first time sync, and daily-report readings from clients older than
  v2.0.56, which send no per-sensor `t`. From v2.2.16 (#318) every telemetry, daily-report
  and alarm `t` is a whole minute, truncated. An older client's `t` arrives in whole seconds, with telemetry and
  alarm `t` rounded, so a reading or alarm from the last half second of a UTC day may be
  filed on the next day.
- **Counted once.** The same reading arriving again (telemetry, then the daily report's
  copy, or an on-demand re-send) with the same minute (v2.2.16 and later) or within 1 s
  (older clients) is stored once. Only the time is compared: a current-loop level is
  recomputed on arrival, with the temperature of that moment. So from v2.2.16 a second
  reading of a sensor in the same minute, e.g. an on-demand one right after a sample, is
  left out of history; the live value still updates.
- **Voltage only from the reading's day.** `vt` uses the voltage sent in the same
  telemetry note, or the daily report's voltage when the reading was taken within an
  hour of the report on the same UTC day. The client's voltage is not measured with the
  reading: it is the last poll of the Vin divider (every 5 minutes by default, 10 in low
  power) or of the MPPT (every minute, keeping its last good value through up to 4 failed
  polls) when the note is built. The server allows it to be up to 1 hour old
  (`WARM_VIN_MAX_AGE_SEC`), and a telemetry note is built within 5 minutes of its
  reading, so a telemetry voltage is not used for a reading from the first hour or the
  last 5 minutes of a UTC day, and the report's voltage is not used when the report was
  built in the first hour of a day. An on-demand note can re-send an older reading (a
  solar-only client may skip the sample), so its voltage is also used only when the
  reading is from the same UTC day and within an hour of the note's arrival. A client
  configured to poll less often than that can still bring a voltage from the day before.
- **Alarms on the day they happened.** `al` counts alarms by the alarm note's `t`, not by
  when the server received it; an alarm without a valid `t` is not counted. Neither is an
  alarm raised on a reused or failed value or a faulted read (`ru`, `sf` or `fault` in the
  note; v2.2.15 clients can send these), which says nothing about the day it is sent on;
  it is still logged, shown and alerted. An alarm that arrives after its day was rolled
  up re-rolls that day, which raises its `al` while the hot tier still holds all of that
  day's readings. The alarm log is kept in RAM only, so if the server restarts before
  that re-roll (at most an hour), the alarm is not counted.
- **No fill-in.** A day with no readings for a sensor has no row. Nothing is interpolated
  or carried over from another day.
- **Exact times.** Snapshot timestamps are written as integers in `hot_tier.json`,
  `/api/history` and the client FTP archive. Older firmware saved doubles, which could
  reload up to 512 s off; on the first boot after the update, such a snapshot within
  512 s of a UTC midnight is dropped, since its day is not known.

### Outdoor Temperature (VIN chart)
The History page's VIN Voltage History chart shows one client at a time (a site picker;
clients that share a site name are told apart by the end of their device ID, and the
note under the chart names the client). It can show the outdoor air temperature on a
second axis (**Show outdoor temperature**). The server looks it up from the National Weather Service
(`api.weather.gov`, HTTPS, no key) and keeps it per client in
`/fs/history/outdoor_temp.json`; the code is `NwsTemperature.h`, host-tested in
`tests/host/nws_temp`.
- **Location.** The client's location comes from its Notecard (`card.location`, which
  gives the cell-tower fix while GPS is off). The server asks a client that has no
  location for it, at most once a day and only while it has readings that need a
  temperature (`location_request` / `location_response`).
- **Stations.** From the location the server asks NWS for the two nearest observation
  stations (`/points/{lat},{lon}`, then its station list), keeps them, and looks them up
  again after 30 days or when the location changes. A location NWS does not cover
  (outside the US) is asked again weekly.
- **Matching.** For each reading at least 20 minutes old, it asks the nearest station for
  its observations from an hour before to an hour after the reading and keeps the
  nearest one with a usable temperature (quality flag not `X` or `B`), at the
  observation's own time. When that station has none, it asks the second one. A reading
  within an hour of a kept sample needs no lookup of its own. With the default daily
  report that is one or two lookups per client per day.
- **No fill-in.** A reading NWS has no observation for within an hour stays without a
  temperature (after 3 hours of retrying); it is marked settled, and so are readings
  within 30 minutes of it. Each such reading is marked on its own, so an older reading
  that arrives later is still looked up; past 16 marks within NWS's seven days the oldest
  becomes a cutoff (the end of its 30-minute window) before which nothing is looked up. NWS keeps about seven days of
  observations, so readings from before the feature was installed, or older than 6.5
  days when first seen, never get one. Nothing is interpolated or estimated.
- **Moves.** When a client reports a location away from one it had reported before, the
  readings before the move are not looked up any more (the old stations are gone and
  the new ones are elsewhere). Its samples from before the move stay on the chart but
  cover no reading after it, and a reading after the move is matched only to
  observations after it. A client's first location starts no such period: its readings
  from the last 6.5 days are still looked up.
- **Saved.** The samples, stations, settled readings, the move time, the last location
  request and an uncovered location's weekly retry are saved hourly, on reboot, and at
  once when a client is removed, so a reboot neither asks again early nor brings a
  removed client back. When the client metadata does not load at boot, the saved
  temperatures of clients it does not list are kept (NWS cannot give them back); one
  is dropped only when a known client needs its slot. The file follows the stored-file
  rules (`kServerStores`, "outdoor temperature"): a file that is there and does not read
  is tried again at boot, then the store starts empty, and the first save moves the file
  aside instead of writing over it: to `outdoor_temp.json.unread` when it could not be
  read, or `.bad` when it was read whole but is not a JSON list. Its state shows in `/api/system-status` `storedFiles`.
- **Limits.** At most one api.weather.gov request every 30 s across all clients, and none
  within 30 s of the solar panel's weather check asking for a forecast: finding the
  stations (`/points`, then the station list) and asking the second station take one
  request each, 30 s apart. Both use the server's one client for the service, and the
  reader of its answers (`NwsHttp.h`). A response counts only when its JSON and its HTTP
  framing (Content-Length or last chunk) are both complete. A request blocks the server's
  main loop while it runs (about 1-2 s as a rule, and about 45 s at the most: the look-up of
  the service's name and the connect are not cut short), so it starts only at a quiet moment: right after a Notecard poll, with no web connection for
  10 s (after 10 minutes of waiting, web traffic no longer holds it up). Each request is
  logged (source `weather`) with its result and duration. Failed requests back off (5 minutes doubling to 6 hours). Up to 90 samples per client (about 14 KB of RAM for 20 clients; the file is
  at most about 33 KB).
- **API.** `/api/history` returns `temperature: [{client, status, stations, points: [[epoch, °F], ...]}]`
  for every client; `status` is `ok` (stations known), `finding`, `noLocation` or
  `uncovered`, so the page can say why a client has no temperature, and the VIN chart's
  client picker lists every client. The temperature is written to the socket after the
  rest of the response (it takes no room in the JSON document), and a response that runs
  out of memory while being built is a 500, not a partial history. Snapshots of one
  client at the same time list their VIN once; one voltage poll copied into readings
  taken at different times (a daily report's sensors) is still listed at each reading's
  time, because the snapshots do not keep the poll's own time. `/api/location` also
  returns `weatherStations`.
- **Retries.** When the second request of a step (the station list, or the second
  station) gets no answer, that step is kept and asked again after the network backoff.
  A location request counts toward the once-a-day limit only when it was sent; a failed
  send is retried after 10 minutes, doubling.
- **Not used for calibration** yet (S-D05): calibration still records no temperature.

### Archived Clients Manifest
When a client is removed, its records are stored as
`<path>/<server UID>/archived_clients/<site>_<first month>-<last month>_<end of UID>.json`, in the
folder of the server's backups (`_` for the `:` of the UID; firmware up to v2.3.1 kept the `:`,
which a Windows FTP server refuses). An entry (client UID, site, display label,
first/last seen, archive time, FTP path, sensor count) is added to
`/fs/archived_clients.json`, which the History page lists (`/api/history/archived`).
- A removal whose archive could not be stored still removes the client: the answer to
  `DELETE /api/client` says so, which the page shows, and the reason is in the server's log
  (source `archive`).
- The manifest is read without a size-limited buffer and rewritten through `.tmp` +
  rename. A re-archive of the same FTP path replaces its entry.
- It keeps at most 48 entries and stays under 32 KB; the oldest entries are dropped
  first, with a log line each. Their archive files stay on FTP.
- An unreadable manifest is salvaged entry by entry: the list endpoint returns the
  readable entries with `"manifestStatus":"degraded"`, and the next archive rewrites
  the manifest and keeps the original as `archived_clients.json.bad`.
- Failures to update it are logged (source `archive`) with the archive's FTP path and
  counted in `/api/system-status` (`warmTier.manifestAppendFailures`,
  `warmTier.manifestSalvages`); the archive then counts as failed. Removing a client
  does not depend on the archive (it works with FTP off or failing).

### FTP Archive

With FTP set up and **Archive history to FTP** on, each month's summary goes to `<path>/history/YYYYMM_history.json`.

- **How a file is stored**: under `<name>.part` first; it takes its name once the FTP
  server holds all of it, so an upload that is cut leaves the file of before in place
  (see "FTP Backup and Restore" in `README.md`). A month counts as archived only then.
- **A month's archive** (`{ftpPath}/history/YYYYMM_history.json`) of up to 24,576 bytes
  (`FTP_MAX_FILE_BYTES`) is loaded back for the History pages, whole or not at all. A
  larger one is stored as the month's record and cannot be loaded back, which the server
  logs (source `archive`) when it stores it.
- Each sensor's summary is added up day by day, from the day's summary or from the readings in the hot tier, whichever has more of that day. So a last day that is not summarized yet is in it. `"dataSource":"warm"` marks a sensor of which at least one day comes from the daily summaries.
- While the month's daily summaries cannot be read, the month is not archived: the Server tries again each day. After a week it stores the days that it can read. The Serial Monitor page says so (source `archive`).
- Firmware up to v2.3.1 took the hot tier alone as soon as it held one reading of the month. Of a sensor that reports often that is the month's last days only: an archive that it made covers no more of such a sensor, as its `readings` show.
- Two Servers that use the same FTP path write to the same month files. Give each Server its own path.

The Server itself keeps about 4 months of daily values. To keep every reading for longer, add a Notehub route that also sends `telemetry.qo` and `daily.qo` to a database of your own.

## Reading It Over the Web API

All of these need a session: see [Web Pages and API](README.md#web-pages-and-api).

### GET /api/history

| Parameter | |
|---|---|
| `days` | Only readings of the last N days |
| `sensor` | Only one sensor, as `<client UID>:<sensor index>`, for example `dev:864475044123456:1` |

The answer holds:

- `sensors[]`: `client`, `site`, `sensorIndex`, `label`, `currentLevel`, `change24h` (left out when it is not known), the readings, and `objectType` and `measurementUnit` where the Server knows them (a tank is shown in feet and inches, a wellhead in psi)
- `alarms[]`: `timestamp`, `site`, `clientUid`, `sensorIndex`, `type` (`HIGH` or `LOW`), `level`, `cleared`, `clearedAt`. The Server keeps the last 50 alarms in RAM, and they are gone after a restart
- `voltage[]`: `timestamp`, `voltage`, `client`
- `temperature[]`: the outdoor temperature for the VIN chart, per client (see Outdoor Temperature above)
- `settings` and `dataInfo`: retention, last archive, which tiers hold data, how many readings of each sensor there can be

### GET /api/history/compare

Compares two months: `?current=202612&previous=202611`. For each sensor it gives `currentStats` and `previousStats` with `min`, `max`, `avg`, `readings`, `available` and `dataSource` (`hot`, `warm` or `archive`), and `deltaAvg` if both months have data.

### GET /api/history/yoy

Compares years: `?years=3` (at most 5), and `&sensor=<client UID>:<sensor index>` for one sensor's months. Earlier years come from the FTP archive.

### GET /api/history/archived

Lists the removed Clients (above). `?file=...` loads one of their archive files.

## Limits

- 20 sensors in the history. A 21st sensor is shown on the dashboard but gets no history.
- An archive over 24,576 bytes is stored on the FTP server but cannot be loaded back.
- Times are UTC. A "day" in the summaries is a UTC day.
