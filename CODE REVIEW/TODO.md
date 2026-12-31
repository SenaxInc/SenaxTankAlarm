# TankAlarm Master TODO List

> **Current Version:** 2.8.0 (firmware build 311; December 29, 2026)  
> **Last Updated:** December 30, 2026 (PR #386: a client no longer sends all of the charger's log again where the charger only let its oldest record go, as the Silas site's did on December 29; entered at "The SunSaver's own log, on a real charger"). Before that, the same day (a Notecard that uses WiFi goes back to it after an outage, PR #387: entered at "The Notecard's session length, on a real Notecard" under Other Future Enhancements). Before that, December 29, 2026 (v2.8.0, which has PRs #383 and #384: their entries name it). Before that, the same day (the SunSaver's voltages are read on the document's scale, and the battery limits were gone through with it: entered at C-P02 and at "The SunSaver's own log, on a real charger"). Before that, the same day (what the Silas site showed in its first day and night on v2.7.1: entered at C-P02, at C-P06 and at "The SunSaver's own log, on a real charger"). Before that, December 28, 2026 (the first log that a real SunSaver gave, from the Silas site, and PR #383, which reads the hours and alarms of a record as that log has them: entered at "The SunSaver's own log, on a real charger" under Other Future Enhancements; and v2.7.1, PR #382: the client's SunSaver reader lets the line rest before each request, entered at C-P02). Before that, December 27, 2026 (what was merged from December 22 to 27 is entered at its item: PRs #353, #363, #364, #367 and #369 to #380, with the releases v2.4.0 to v2.7.0. v2.7.0 has the "Client stale" text of PR #378 (S-T05), the client's low-battery fixes of PR #379 (C-P03, C-P05) and the daily backup of PR #380 (S-O02)). Before that, December 22, 2026 (full review of code and documents: every item of the 2026-09 review below has the state that `master` and that review's fixes give it, and [2026-12 Full Review](#2026-12-full-review-v231) lists what the review found and left open). Earlier updates are in this file's history.  
> **Purpose:** Comprehensive tracker for all unimplemented changes identified in code reviews and logic reviews. Update after every new review or commit.

---

## Table of Contents

- [Legend](#legend)
- [2026-12 Full Review (v2.3.1)](#2026-12-full-review-v231)
- [2026-09 Repository Review (v2.2.14)](#2026-09-repository-review-v2214)
- [Critical Bugs — Fix Immediately](#critical-bugs--fix-immediately)
- [High-Priority Issues](#high-priority-issues)
- [Moderate-Priority Issues](#moderate-priority-issues)
- [Minor / Cosmetic Issues](#minor--cosmetic-issues)
- [Common Header Centralization](#common-header-centralization)
- [Future Work — Planned Enhancements](#future-work--planned-enhancements)
- [Deferred / Dropped Items](#deferred--dropped-items)
- [Completed Items (Archive)](#completed-items-archive)
- [Review Sources](#review-sources)

---

## Legend

| Symbol | Meaning |
|--------|---------|
| `[ ]` | Not started |
| `[~]` | In progress |
| `[x]` | Completed |
| `[D]` | Deferred to future release |
| `[X]` | Dropped / Won't fix |
| **(S)** | Server component |
| **(C)** | Client component |
| **(V)** | Viewer component |
| **(A)** | All / Common |

---

## 2026-12 Full Review (v2.3.1)

> A read of all code and documents in this repository and in FTPSclientOPTA, December 21, 2026. The documents were corrected in PR #366. What was fixed in the code is marked "full review, 2026-12-21" in the items of 2026-09 below, and the commits say the rest. This list holds what was found and is still open, apart from the open items below.

**For the owner to decide**

- [ ] **GitHub check and self-update (S)(V)** The check cannot work: GitHub's answer has about 25,000 bytes, a Notecard request takes 8,192, and it needs a route that nobody has set up. The code behind it (policies 2 to 4) would replace the running program in place with no way back; it is switched off in the released builds. Either a small file with the newest version, made by the release workflow and read through a route, or take the code out.
- [ ] **The PIN is stored as it is (S)** S-7 of the July 2026 review. A stored check value instead of the PIN needs a new cover for the FTP password as well, which is made from the PIN.
- [ ] **A forgotten PIN (S)** can only be read out of a backup. The USER button held at the start could reset it.
- [ ] **Old recipients (S)** see S-T05.
- [ ] **The server's own fixed address (S)** never takes the place of DHCP while the router does not answer (left as it was by PR #354). The viewer's way (V-T03) is a pattern.
- [ ] **The wait of 65 s between two files of an FTPS backup (S)** may not be needed any more. A run on the bench with `-DFTP_BACKUP_INTER_FILE_DELAY_MS=2000` would tell. Since the daily backup (S-O02) a server that backs up over FTPS makes this wait every night: about ten minutes in which its pages do not answer and alarms wait.

**Errors left open**

- [ ] **24 V battery with a SunSaver (C)** see C-P02.
- [ ] **A 0 byte in a line of the client configuration cache (S)** ends that line for the loader, which reads the cache line by line as text (`readClientConfigSnapshots()`): the client's configuration is taken up to the byte, cut short, the file counts as read, and the next save of the cache writes the cut line with no byte in it. Seen in the code during the review of the daily backup (2026-12-26), not tried on a board. While the byte is in the file, no backup sends the cache or the clients' list and files (S-O02), so the FTP server keeps the whole configuration. The loader should take such a file as damaged.
- [ ] **A restore to which a client's configuration does not come (S)** rebuilds the cache without that client where the server holds no copy of it, also over the cache's own file, which the same restore has just taken, and its message does not name the client (the USB line alone does). The next backup then sends the shorter list of clients. Seen in the code during the review of the daily backup (2026-12-26). Since then no automatic backup does so where the cache had been started anew (S-O02); in every other case it does, by the next Daily Backup Time. The restore should count such a client as failed and name it, and keep the cache's own file where the rebuilt one would be shorter.
- [ ] **A restored spare server (S)** texts "Client stale" for every client that has not reported since the backup was made. An hour of patience after a restore would do. (Since 2026-12-26 once for each such client, where it was once after every restart: S-T05.)
- [ ] **Contacts written back by an old page (S)** The Contacts page and the configuration page send whole lists of contacts, as they were when the page was opened. What somebody else or a viewer has added since is lost without a word. A mark of the list that was loaded, sent back with it, would let the server refuse such a save.
- [ ] **Reports and choices (S)** Most choices of the report editor (`/email-format`) are saved, but the script of `/email-setup` never looks at them. The page says so now.
- [ ] **The daily email's levels have no unit (S)** Still so after PRs #325, #326 and #374, which changed that part.
- [x] **One wrong battery reading is enough (C, H-10)** A change of the power state asked for three readings in a row, but counted the passes of `loop()`, which looks at one reading many times. So one wrong value (a dip while the modem sends, a late reply of the charger) put the client to sleep for about a quarter of an hour, with its relays off. **Done — 2026-12-27**: the readings are counted, see C-P03.
- [ ] **Two relays in one alarm (C)** make two notes, and the client reads one at each look.
- [ ] **A relay that is on when its client restarts (C)** is never switched off at another client, when the alarm has ended meanwhile (part of C-A02).
- [ ] **Shared folder (S)** Servers that save to the same FTP path write their monthly archives into one `history` folder.
- [ ] **A text that the Notecard does not take (S)** counts against the sensor's hourly limit and is not tried again: the next one is the reminder, 6 hours later. A client's battery, power and panel alarms that the server reads before its clock is set send none. (Only the "Client stale" text is tried again, since 2026-12-26: by the next hourly looks, three times at the most. S-T05.)
- [ ] **A save that failed (S)** is not tried again for the clients' configurations, nor for contacts that came from a viewer, a STOP or a START: a restart brings the older ones back, and the page does not say so. A new calibration is not saved again either, but there the page says so. The server's other files are saved again by themselves.
- [ ] **A removed client's calibrations stay (S)** and count at once when its UID is set up again, also with other sensors. The removal could ask whether they should go too. Until then the Dashboard Guide says to reset them.
- [ ] **`tankalarm_posix_write_file_atomic()` (A)** puts the new file in place also when closing it has failed. Cured in PRs #334 and #335.

**Improvements**

- [ ] Fields on the pages for settings that have none: texts on high, low and clear, the reminder's interval, unloads, hysteresis, the units kPa, mbar and inH2O.
- [ ] The daily summaries on the History page, for ranges behind the readings in memory (S-W04).
- [x] An automatic backup once a day, not only after a change of the server settings. **Done — 2026-12-27**: "Daily backup" and "Daily Backup Time" on the Server Settings page (S-O02).
- [ ] Older states of the backup on the FTP server itself, a week of them: the daily backup replaces the one copy, so a wrong save is in the only copy by the next morning. (A file that the server found damaged, or started anew after damage, is not sent over the FTP server's copy: S-O02.)
- [ ] The time and the result of the last backup on the Server Settings page, and a word to the admin when the daily backup has failed for some days, or has passed a file over for some days because it is damaged or was started anew. The Serial Monitor page alone has it now.
- [ ] The chart library served by the server itself, for a site without internet.
- [x] A client in CRITICAL_HIBERNATE that still reads its configuration (C-P05). **Done — 2026-12-27.**
- [ ] The viewer's firmware version on the server's page.
- [ ] A workflow that compiles the utility and bench sketches (X-R03; the Opta I/O bench sketch is compiled since PR #322), and fixed versions of the core and the libraries (X-R01).

---

## 2026-09 Repository Review (v2.2.14)

> Imported 2026-09-14 from `CODE_REVIEW_09092026_MASTER_REPOSITORY_REVIEW.md`, which consolidates the four 2026-09-08 reviews (FULL, COPILOT, INDEPENDENT, CLAUDE) against `master` at `4f30a7f` (firmware 2.2.14). IDs and priorities are the master review's; each row lists the source findings it consolidates, and the master review's Source Crosswalk maps every CLAUDE H-/M-/L- row. Status reflects `master` plus open pull requests where noted. P1 = physical/control correctness, missed or false alarms, lost durable state, or a security exposure; P2 = bounded defect or operator-facing error; P3 = documentation.

### Server — Website and Operator Workflows

- [x] **S-W01 (P1) (S)** Configuration Round-Trips Change Sensor and Alarm Meaning — _CLAUDE H-15, H-16, H-17_
  - **Done — PR #316 merged 2026-09-15 (`31a80bd`)**: `loadConfig()` restores the 4-20 mA subtype after the select is rebuilt (H-15), unchecks the threshold a config does not carry so one-sided and zero thresholds survive (H-16), and restores or derives the float-switch trigger (H-17). Browser round-trip of ultrasonic/pressure/digital sensors: no differences, second pass identical. The round-trip check is browser-driven, not a CI test.
- [x] **S-W02 (P1) (S)** Closure-Local Functions Make Six Controls Inoperative — _CLAUDE H-18, H-20, H-21, M-24; FULL/COPILOT F-19; INDEPENDENT R-16_
  - **Done — PR #315 merged 2026-09-15 (`2aaecf1`, three commits)**: the six controls carry their UID/key in HTML-escaped `data-*` attributes and are bound by delegated listeners inside the page IIFE (the old inline attributes spliced UIDs into JavaScript source), and `isValidClientUid()` restricts UIDs to letters, digits, `:`, `_`, `-`, `.` at ingestion and in `handleConfigPost`; `TankAlarm-112025-Server-BluesOpta/check_web_pages.py` (node --check per script block + inline-handler reachability, every call in an attribute) runs as the `check-web-pages` CI job and flagged exactly these six before the fix; after review it tokenises regex literals after keywords, matches any `on<event>` attribute, only counts `window.fn =` assignments that execute on load, fails closed on a missing node/sketch/page, carries a `--selftest`, and gates `build-firmware`. Also clamps Sample Minutes to 1092 and momentary relay durations to 65535 (client `uint16_t` limits, CLAUDE M-06/M-08). The dashboard and client-console controls (`requestUpdate`, `snoozeAlarm`, `clearRelays`, `deleteClient`, `approveDeletion`, the Edit Config links) got the same data-attribute treatment in the second commit; no page renders a client UID into JavaScript source any more. The third commit gives every page a quote-escaping `escapeHtml()` (six pages escaped only `& < >`), rejects the bare `dev:` prefix, and validates persisted UIDs (calibrations, history, FTP cache, config snapshots, metadata) when they load at boot.
- [x] **S-W03 (P1) (S)** Calibration Identity, Units, and Input Validation — _FULL/COPILOT F-03; INDEPENDENT R-07; CLAUDE H-19, M-60_
  - **Done — PR #316 merged 2026-09-15 (`31a80bd`)**: `parseSensorKey()` splits at the last colon with a 0–255 integer suffix at all three sites (submit used to POST `clientUid:"dev"` for a `dev:…:1` key); POST/DELETE `/api/calibration` use `is<uint8_t>()` / `is<float>()` presence checks so a verified level of 0 in is accepted (indexes are 1-based; 0 is rejected), require a finite non-negative level, and resolve the client/sensor pair before any work (404 otherwise). Review follow-ups (2026-09-14): blank calibration fields are no longer submitted as 0; an SMS Alerts checkbox makes `alarmSms` round-trip and `alarmsEnabled`/`digitalTrigger` open the alarm section on load.
- [~] **S-W04 (P2) (S)** History Selection, Units, Offline Rendering, and Scope — _FULL/COPILOT F-19, F-20, F-22; INDEPENDENT R-16; CLAUDE M-24, M-25, M-56_
  - **Merged — PR #355 (2026-12-20, v2.3.1)**: every sensor on the History page has its own unit.
  - **Done — full review, 2026-12-21**: the page shows its figures when the chart library cannot be loaded, says which readings a chart covers, keeps the chosen site and sensor, and says when readings could not be loaded. Open: ranges of up to two years are offered, but `/api/history` answers from the readings in memory only (90 for each sensor). The daily summaries on the flash hold more.
- [~] **S-W05 (P2) (S)** Responsive Layout, Contacts Grid, and Shared Styling — _FULL/COPILOT F-21; INDEPENDENT R-17; CLAUDE H-14, M-19, M-21, M-22, M-23, M-28, M-29, M-32, L-13, L-15, L-16, L-17, L-26, L-58_
  - **Merged — PR #314 (`1b516d9`, 2026-09-15)**: one header/nav on every page, missing `--card-bg`/`--accent`/`--chart-grid` tokens defined, rules for ~45 unstyled classes, toast hidden by opacity/visibility, wrapping tooltips, tables scroll inside cards on phones, contacts rendered as a real table, boxed checkbox fields matching input height, site-wide checkbox sizing, phone header as a scrolling strip (212px → 112px). Residual: ~60 inline status hex colours still bypass the new `--ok/--warn/--bad` tokens (CLAUDE L-26 partial); viewer stylesheet parity is tracked under V-W01.
- [~] **S-W06 (P2) (S)** Operator Status Can Be Misleading — _FULL/COPILOT F-23; INDEPENDENT R-24; CLAUDE M-30, M-31, M-41, L-25, L-51_
  - PR #314 renders the dashboard stale label from `STALE_MIN` (was a hard-coded ">25h").
  - **Merged — PR #317 (`2e2c97c`, 2026-09-15)**: float switches read ON/OFF on the dashboard and Site Config with no delta/sparkline and 0 in is a value (M-30); update requests expire after their window with a Retry Update button and polling drops back (M-31); `/api/clients` keeps the alarming sensor's `at` (M-41); Site Config maps `flt`/`ma` (L-25); the outdated count uses `compareFirmwareVersions()` (L-51); Client Console deletion confirms instead of prompting for a PIN. Residual: the 49 h stale policy itself is unchanged by design.
- [~] **S-W07 (P2) (S)** Logs, Save Feedback, and Secondary API Usability — _CLAUDE M-26, M-27, M-57, M-58, M-61, L-18, L-19, L-20, L-21, L-22, L-24, L-42, L-49; INDEPENDENT R-23/R-24_
  - PR #314 gives `/contacts` error toasts the shared `isError` colouring.
  - **Merged — PR #317 (`2e2c97c`, 2026-09-15)**: Transmission Log filters built from the emitted vocabulary and export sharing the table filter incl. detail search (M-26, M-27); `saved:false` shown as an error on Contacts and Server Settings (M-57); route alias / FTP user / FTP password rejected above 31 chars with `maxlength` on the inputs (M-58); `/api/location` URL-decodes `client=` (M-61); year-over-year key at the last colon (L-49); login shows the 429/400 reason (L-22/L-24); Config Generator commissioning path for an unknown UID, 8-sensor cap in page and `handleConfigPost`, no daily time from a guessed 05:00 UTC (L-19, L-20, L-21); single settings load (L-18). Residual: L-42 (SMS/email log entries without site/client, 47-char detail) is open.

- [x] **S-W09 (P3) (S)** Dashboard "24 h change" is computed across gaps in data — _owner discussion, 2026-09-23_
  - `sendHistoryJson` interpolates across multi-day gaps and falls back to an older snapshot, so a sensor whose last reading is days old still shows a change. Question to the owner is open.
  - **Merged — PR #356 (2026-12-20, v2.3.1)**: the change is the reading less the level that the stored history has for 24 hours before it. Where the history cannot say, there is no figure.

### Server — Data Ingestion and History

- [x] **S-D01 (P1) (S)** Registration Is Dropped Before Client Discovery — _CLAUDE H-25_
  - **Merged — PR #351 (2026-12-14, v2.3.0)**: a client without monitors is heard and shown as such.
  - **Done — full review, 2026-12-21**: the Client Console lists a new client under New Sites. Before, its first report put it under Active Sites.
- [ ] **S-D02 (P1) (S)** Freshness, Quality, and Event Ordering Need One Contract — _FULL/COPILOT F-11, F-12, F-29; CLAUDE M-45, M-46, M-48, M-49, L-37, L-38, L-39; related INDEPENDENT R-13_
  - **Merged — PR #325 (2026-12-24)**: `handleDaily` stores the raw mA (L-38; Copilot 2026-09-24 R11) and admits a real 0 into history through `dailyReadingAdmissible()` (R03); the part-0 missed-alarm reconcile creates a missing record (R10). Merged with #323 and #326 ahead of the relay/float release, for which they were held since 2026-09-24 (owner, 2026-12-24); #324 still waits for S5.
  - **Open, found at PR #326 (2026-12-24)**: the server orders notes by when Notehub passed them on. A note that waited in the client's flash while the Notecard was out of reach goes out behind the next new one (`publishNote()`, then `flushBufferedNotes()`), so its names (site, label, Display Number), its reading and its state count until the sensor's next note. No note says when the client made it: `t` is the reading's time in telemetry and alarm notes. Needs a creation stamp in the client's notes (firmware).
  - In #325 since 2026-12-24: the daily report takes a current of 3.6 to 21 mA as a reading (`loopCurrentIsReading()`), as telemetry and alarms do since the full review of 2026-12-21. A sensor that has given no reading yet shows `--`, and "no reading yet" in texts and emails, where it showed 0.
  - **Merged — PR #374 (2026-12-24, v2.5.0)**: the daily email says when each reading was taken, marks one that is a day old or more ("NO NEW READING for 2 days"), and names such sites in its subject. Before, it listed the last reading that had come as if it were the day's (owner report, 2026-12-24). The lines need the Apps Script of `/email-setup` as of v2.5.0 or later (S-T07). It took the place of PR #332, which is closed.
- [x] **S-D03 (P1) (S)** Warm History and Archive Manifests Lose Data at Size Boundaries — _CLAUDE H-23, M-54, M-55, L-29_
  - **Merged — PR #319 (`6706044`, 2026-09-23, v2.2.16)**: month files streamed and merged row by row, fail-closed with `.tmp` + rename and `.bad` salvage (H-23); missed days that have readings rolled up later, days without readings stay blank (L-29); archived-client manifest kept whole, salvaged, `?file=` limited to manifest entries (M-54/M-55). Owner rule applied: only fresh readings at their acquisition time enter history (see the review doc). Residuals: S-D04 items (retention, yoy, compare cost, 8 KB download buffer, `dev:` upload path); v2.2.15 hot-tier snapshots are charted but never rolled up, so days H-23 already wiped are not rebuilt; bench checks in the PR (LittleFS semantics, timing/heap self-test, power cut).
- [~] **S-D04 (P2) (S)** Retention, Monthly Completeness, and Peak Memory Are Overstated — _CLAUDE H-26, M-39, M-56; FULL/COPILOT F-20 and performance recommendations_
  - **Done — full review, 2026-12-21**: the monthly archive takes a day from the daily summaries where they know more than the readings in memory, and names the source (`dataSource`). Open: `/api/history/yoy` counts days where it says `monthsWithData`, and the lowest level of `/api/history/compare` starts at 9999.
- [ ] **S-D05 (P2) (S)** Calibration and Weather History Are Not Reliable Reference Data — _CLAUDE M-37, M-38, M-59, L-50_
  - Confirmed on 2026-12-21: the outdoor temperature never comes, so the "with temperature" part of a calibration never starts. The weather service answers over HTTPS only, and its grid answer is larger than the buffer. PR #331 takes the grid out; where the temperature should come from is the owner's decision. Since PR #364 (v2.5.0) the server does read a site's forecast from that service, over HTTPS, for the text of a panel alarm (`NwsHttp.h`); a calibration's temperature still asks the old way and gets no answer.
- [D] **S-D06 (P3) (S)(C)** Daily history assumes battery voltage is at most an hour old — _Copilot 2026-09-24 R04 (first Copilot review R2)_
  - `warmVinOnReadingDay()` assumes the voltage was measured within 3600 s of the note. The client allows `solarCharger.pollIntervalSec` up to 3600 s and keeps the last MPPT data through failed polls, and `vinMonitor.pollIntervalSec` has no upper limit, so with a hand-set interval of about 30 min or more yesterday's voltage can enter today's row. The defaults (MPPT 60 s, Vin 300 s) are safe, and levels are not affected.
  - Fix (client + server): the client sends the voltage's age next to `v`, and the server uses it in place of the fixed 3600 s when present. Do not just raise `WARM_VIN_MAX_AGE_SEC`. The Vin poll clamp (5–3600 s) goes in the CS-1 wave (see C-P01).
- [D] **S-D07 (P3) (S)** A late alarm cannot raise a day's alarm count once some of that day's readings have left the hot ring — _Copilot 2026-09-24 R05 (first Copilot review R3)_
  - `warmDecideVisitor()` keeps the stored row whenever its `n` is larger (`WarmTierStore.h:792`), so a recomputed row with a higher `al` is dropped, and a day with no readings left emits no row. Practically unreachable with default settings (about one history reading per day). Only the warm-history alarm count is affected; levels, emails and texts are not.
  - Fix: when the stored `n` is larger but the new `al` is higher, rewrite the stored row raising only `al`; allow an alarm-only raise on an existing row for a day with no readings left; never create a row (no fabricated levels). Tests with partial and empty rings; repeat delivery must be idempotent.
- [x] **S-D08 (P2) (S)** A later daily-report part can run the first-part alarm reconcile — _Copilot 2026-09-08 independent review R-01; re-checked in the #325 review of 2026-10-08_
  - `handleDaily` sets `isFirstPart = (part == 0 || part == 1)` (kept for old 1-based clients), and `runAlarmReconcile = isFirstPart && (dailyAlarms || dailySchema >= 2)`. Current clients number parts from 0, send `alarms[]` only in part 0 and stamp `_sv` = `NOTEFILE_SCHEMA_VERSION` = 1, so part 1 does not run the reconcile today and part 0's alarms survive. Dormant: it turns on as soon as the schema version is raised to 2, when part 1 would clear every high/low alarm part 0 just confirmed (and their snooze state).
  - Fix (server only, small): `isFirstPart = (dailySchema >= 1) ? (part == 0) : (part == 0 || part == 1)`, after checking which client versions stamp `_sv` and how they number parts. Host test: part 1 does not clear an alarm part 0 confirmed. Recommended before the relay/float release, and required before any schema bump.
  - **Merged — PR #328 (`c35576d`, 2026-12-17, v2.3.0)**: `dailyIsFirstPart(schemaVersion, part)` in the new `TankAlarm_DailyParts.h`: a note that carries `_sv` >= 1 has its first part at part 0 only; a note without one keeps the old rule. New host suite `tests/host/daily_parts`. Git history shows no client that both stamps `_sv` and numbers parts from 1 (parts became 0-based in `c7361ce`, 2025-12-22; `_sv` arrived in `d9d19d6`, v1.1.6). The bug was live in v1.8.0 to v1.8.4, which shipped schema 2, and has been dormant since v1.8.5 returned to schema 1.

### Server — Alarms, Delivery, and Remote Commands

- [ ] **S-T01 (P1) (S)** Stable Relay Identity Requires an Explicit Protocol Migration — _FULL/COPILOT F-02; INDEPENDENT R-02; CLAUDE prior F-02/R-02_
  - Includes S-T06 (same defect: Clear Relay sends the dashboard array position). Part of the relay/float project started 2026-09-23; P1 because relays are about to be deployed.
  - **S5 scope (release gate, 2026-09-24)**: client PR #324 (CL-4) ignores the legacy `relay_reset_sensor` key, so it ships only in the same release as S5, server first. S5 must have the dashboard post the sensor number `k`, not the card index (`data-idx` is the position in `/api/clients` `ts[]`); validate `k` in `handleRelayClearPost` before sending `relay_reset_sensor_number`; and word the success message so it does not claim delivery (200 means queued). _Copilot 2026-09-24 CR-1/R08; R08's legacy fallback is rejected because it restores the wrong-sensor clear._
- [ ] **S-T02 (P1) (S)** Notification Eligibility Must Belong to the Current Alarm Episode — _FULL/COPILOT F-09, F-15; INDEPENDENT R-10/R-13; CLAUDE M-51, M-52, L-45, L-47_
  - **Merged — PR #373 (2026-12-24, v2.5.0)**: a client's battery alarm, its change of power state and a battery failure each have a 5-minute limit of their own. They shared one, so the text that a client had gone into its lowest power state was dropped when it came within five minutes of the battery's text, as it does as a rule (owner's log of 2026-12-23). That text now says what follows: "<site>: battery too low (11.5V), no tank readings until it recovers."
  - **Merged — PRs #363 and #364 (2026-12-24, v2.5.0)**: a solar panel alarm says where to look, and names snow only where the site's forecast has had some since the panel last saw steady sun (`TankAlarm_PanelWeather.h`, issue #360).
- [~] **S-T03 (P1) (S)** Config Revision, ACK, and Retry Semantics Can Misreport Success — _FULL/COPILOT F-10; INDEPENDENT R-09; CLAUDE H-01, M-42, M-43_
  - **Merged — PR #345 (2026-12-13, v2.3.0)**: clients read the time of a configuration, and a confirmation of an older one no longer counts for the newer one (H-01, M-42).
  - **Done — full review, 2026-12-21**: the configuration page and the Transmission Log show whether the client has confirmed, and "retry all" sends only what waits. Open: the server sends an unanswered configuration again every hour and gives up after five times, but the Notecard of a client that saves power looks for notes only every 4 or 12 hours. Such a client can get up to five copies, and the server can say "delivery failed" too early (M-43).
- [~] **S-T04 (P2) (S)** Note Consumption Needs Idempotency and Observable Failure — _FULL/COPILOT F-24; INDEPENDENT R-19; CLAUDE M-47, L-35, L-36_
  - **Done — full review, 2026-12-21**: every inbound file has a place in the table that counts bad notes. Before, the thirteenth file had none, so a bad note there blocked that file for good. The senders of commands free what they took when they fail (L-35).
- [~] **S-T05 (P2) (S)** Contacts, Opt-Outs, and Delivery Metadata Need Consistent Rules — _CLAUDE M-50, M-53, L-40, L-41, L-42, L-43, L-44; earlier recipient/persistence recommendations_
  - **Done — full review, 2026-12-21**: phone numbers are compared by their digits (M-50), and a person with two entries gets one text and one daily email (L-43). Open: the lists of people who opted out drop the oldest at 32 (L-41); the old recipient fields `smsPrimary`, `smsSecondary` and `dailyEmail` still get messages when no contact is chosen, and no page shows or changes them.
  - **Merged — PR #378 (2026-12-26, v2.7.0)** (owner report: a second "Client stale" text for one silence, an hour after v2.6.0 was installed): whether that text went out is saved with the client's entry (`"sas"`), by the hourly look that sets or clears it (M-53). A restart of the server neither sends "Client stale" again nor loses "Client recovered". A SNOOZE that answers the text is told, after the words that no alarm is active, that this text is sent once and needs no snooze. `tests/host/silent_client`. A text that the Notecard took for nobody is not marked as out: the next hourly look tries again (`staleSweepTextOut()`, by `sendSmsAlert()`'s `failed`), one such try in a look at the most, and none while the Notecard is known not to answer. Three looks try a text at the most (`STALE_TEXT_TRIES`, `staleSweepTextOutNow()`). After the third that reaches nobody the text is given up until the server restarts, without a mark, so that no "Client recovered" follows a silence that nobody was told of; a "Client recovered" text that is given up takes its mark with it, so that the next silence has its text. A "Client stale" text that nobody is on the list to get stays owed without a mark and goes out with the first look that finds a recipient, where the mark used to be set with nobody told; a "Client recovered" text is owed no more then. The dashboard's log has the line of a client that is silent, or back, from the first look, whatever becomes of the text. Left as it was: a text that some of its recipients got is out, as nobody keeps who got it; and a mark whose save failed is saved once something else raises the file's flag again.
- [x] **S-T06 (P2) (S)** Dashboard Clear Relay targets the client monitor by dashboard array position — _Copilot review of #315 (2026-09-14)_ — **closed as a duplicate of S-T01** (2026-09-23)
  - `renderDataCard` sends `t.sensorIdx`, the position of the sensor in `/api/clients` `ts[]` (registry order), and the client applies `relay_reset_sensor` as its configured monitor-array index, so a client whose sensors report as `[2, 1]` can clear the wrong monitor. Pre-existing (the inline handler did the same); #315 only moved the value into a data attribute. Fix: send the persistent sensor identity (`sensorIndex`, 1-based) and resolve it to the monitor on the client, or have the server translate it.
- [x] **S-T07 (P2) (S)** Duplicate emails from Notehub route retries — _owner report, 2026-09-23_
  - **Merged — PR #320 (`e5442a2`, 2026-09-23, v2.2.16)**: `email.qo` bodies carry a message `id`; the Apps Script bridge on `/email-setup` skips repeats by Notehub event ID and message id (script lock + cache, `sending`/`sent`, 6 h) and waits for a send in progress; Notehub retry schedule in the docs corrected to 30 s / 1 min / 5 min. Operators must paste the new `doPost` and keep their `SECRET`. Residual (Copilot final pass): in a rare three-way retry race the bridge could send an extra copy (a per-execution claim token would close it); the race costs an extra copy, not a lost email. Delivery is still best-effort, not lossless: if both MailApp attempts fail (for example, the daily quota is used up), `doPost` answers `error: …`, but Apps Script still answers the POST with HTTP 302 (200 after the redirect) and Notehub reroutes only a 5XX or a timeout, so the email is lost unless a later repeat of the same event arrives (a timed-out Notehub retry or a server re-send). Only the Apps Script Executions log shows it (case (e) in `tests/host/email_bridge/email_bridge_test.js`). _Copilot 2026-10-01 on #327_
  - **Release gate (v2.6.0, the first server release that has #325 and #326)**: operators re-paste the Apps Script from `/email-setup` (first line `// TankAlarm email bridge, as of December 2026 (Display Number, float ON/OFF)`) and redeploy it as a new version of the same Web App; a server update does not replace a deployed script. The script carries this dedupe and #326's naming. Until then, the one-line Display Number edit in #326's PR text stops the daily email from printing the internal sensor number. _Copilot 2026-09-24, first review suggestion 2 and CR-8_
- [D] **S-T08 (P3) (S)(C)** Sensor-name and message residuals after #326 — _Copilot 2026-09-24 R14, CR-7, CR-10c; Copilot 2026-09-25 and 2026-10-01 on #326_
  - Alarm and snooze emails are built from the same `char message[160]` as the SMS (`handleAlarm`, `broadcastSnoozeChange`), so they are cut to SMS length. Decouple the email text from the SMS buffer later.
  - ~~`handleTelemetry` and `handleDaily` still write the placeholder `Tank` into an empty record label, so a sensor with a blank name reads `<site> Tank` in texts; #326 stopped only the unload path from doing this.~~ **Done in #326 (`abdd3ff`, 2026-10-07)**: both fallbacks are removed. A non-empty `"n"` is still copied, and an empty one never clears a stored label, so a sensor with no label is named by its site (and Display Number) alone. A stored `Tank` is not migrated: it cannot be told apart from the client and Config Generator (CR-3) default of the same text. The contacts manager's alarm list shows "Sensor" for a sensor with no label. A sketch-text pin in `tests/host/sensor_name` checks that no `strlcpy(rec->label, "Tank"` remains. _Copilot 2026-09-25 and 2026-10-01 on #326_
  - Display Number reads use `is<int32_t>()`, so a `7.0` is ignored and the stored number is kept; #324's `relayJsonUint` accepts it. No sender produces a double today. If a shared whole-number rule is added, apply it to the Display Number only: sensor-number reads must keep matching the client's `is<uint8_t>()`.
  - **Client: UTF-8-safe name copies (Copilot 2026-09-25 on #326)**: the client copies the sensor name and site with a byte-wise `strlcpy` (`master` Client `.ino` ~3051 `mon.name`, ~3460 `cfg.siteName`), so a long name can be cut inside a UTF-8 character. The server now drops an incomplete tail in the SMS name part (`84d2145`) and in the daily email's site and label (`9678cb1`), but the client is where the split happens. Add a UTF-8-safe copy for these strings in the relay/float client wave.
- [D] **S-T09 (P3) (S)** Optional warning for an unknown sensor number — _Copilot 2026-09-24 CR-6_
  - After #323 the registry accepts any `k` from 1 to 255 (the old `k < 64` bound is gone). Optional: log a warning when `k` is not in the client's cached config, and evict unknown-number records first. Do not drop such notes: that would lose real alarms from a client whose new config is still pending.
  - **Fixed in #323 (`a35b328`, 2026-09-25)**: the page reads the server's stored mark (`GET /api/client`) before numbering an imported file and uses it as a floor, so repairs made during the load also land above it; a send answered with 200, WARNING or 202 raises the page's mark; the mark is never lowered. Host tests in `tests/host/sensor_numbers/generator_numbers_test.js` (160 checks). _Copilot 2026-09-25 on #323_
  - **Retired numbers need confirmation (#323 `b09516e`, 2026-10-07)**: raising `snh` did not stop a post from bringing back a retired number (cached `[1,2,4]` with `snh:5`, posted `[1,2,3]`), and #3 would inherit the old sensor's history, alarm contacts and learned calibration. Owner decision (2026-10-07): a retired number may be reused only after the operator confirms a warning. `handleConfigPost` answers 409 "Sensor numbers already used: <list>" unless the top-level `reuseRetired` is true; the Config Generator asks for confirmation and resends with `reuseRetired:true`. No guard without a usable snapshot, so commissioning is unchanged. _Copilot 2026-10-01 on #323_
  - **A new sensor waits for the client's mark (#323, 2026-12-24)**: with a Device UID typed in, Add Sensor could be pressed before the server had said which numbers that client has used (the click that ends the typing is enough), and the new sensor took one that is in use: its history, contacts and calibration, with no warning, as only a retired number asks for one. The page now numbers a sensor only once it has the mark of the client in the box. A failed request is no longer read as "no configuration": only the server's words for it are, and the server answers 503 while its stored configurations are unread. _Copilot 2026-12-24 on #323_
  - **Two browser tabs (#323, 2026-12-24)**: two pages that had loaded the same configuration each gave their new sensor the same number, and the second save put its sensor in the place of the first one's, with that one's history, contacts and calibration. The page now names the numbers that it gave itself, to sensors it added or that a loaded list had no usable number for (`newNumbers`, beside `config`), and the server refuses one that its stored configuration has by then, in the same way as a removed sensor's. The same holds for a form that was filled in before its client's UID was typed. Everything else in a configuration still goes by the last save: a page that was loaded earlier takes back what another one has changed since (see S-T03). _Copilot 2026-12-24 on #323_
  - **Open, client half: settings and state go by the place in the list** (not new; Copilot 2026-12-24 on #323): the client keeps the settings that a configuration leaves out (`resetMonitorForUpdate()`: unload tracking, the Hall-effect sensor's), and what it has running for a sensor (`gMonitorState[i]`: latched alarms, counts, the unload's peak), by the sensor's index. With a sensor removed from the middle of the list, the next one takes over those of the removed one. Fix: carry both over by the sensor's number. It needs client firmware, so it belongs to the client wave. Until then the Unload Tracking Guide says to send the settings again.
  - ~~Import of an old file for a known client (review of #323, 2026-09-24): the Config Generator allocates new numbers from the loaded file's `snh`, so importing an older file (no `snh`, or a lower one) and then adding a sensor can hand out a retired number. #323's CR-5 fix only stops the server's stored mark from going down; it cannot undo a number the page already chose. Fix: when a config is loaded or imported for a client that has a cached snapshot, the page starts from max(file `snh`, cached mark) before allocating (for example, fetch the cached mark with the client's config).~~

### Server — Persistence, Scheduling, and Maintenance

- [~] **S-O01 (P1) (S)** Save Contracts Lose Empty State and Starve Metadata — _FULL/COPILOT F-08/F-14; INDEPENDENT R-05/R-12; CLAUDE M-35 and prior-item confirmations_
  - **Merged — PRs #341 and #344 (2026-12-13, v2.3.0)**: far fewer saves, each in one step, and no save over a file that could not be read. PR #349 holds the saved fields against those that a save looks at.
  - **Done — full review, 2026-12-21**: a list that has become empty is saved as empty, so removed sensors and clients stay removed after a restart. Open: a periodic save that fails is not tried again until something else changes (PR #331 rewrites that part).
- [~] **S-O02 (P1) (S)** Restore Is Partial, Capacity-Mismatched, and Not Coherently Activated — _FULL/COPILOT F-13; INDEPENDENT R-11; CLAUDE H-22, H-24, H-27_
  - **S6 scope (config storage, relay/float release; Copilot 2026-10-01 on #323)**: client config snapshots are capped at 20 (`MAX_CLIENT_CONFIG_SNAPSHOTS`, a 4096-byte payload each), and `cacheClientConfigFromBuffer` evicts the earliest-created non-pending snapshot when a 21st client UID is posted, with only a serial-log warning (pre-existing since v2.2.16). That silently drops the earliest client's whole config, including the sensor-number high mark `snh`, so `GET /api/client` answers 404 and the Config Generator would number that client from #1. Restoring an older FTP backup can also lower `snh` or drop clients. S6 must store configs without silent eviction: when storage is full, refuse the new client with a distinct "config storage full" status (not the 413 a failed cache maps to today). On FTP restore it must keep `snh` = max(restored, local) and must not drop clients missing from the backup. A client deleted on purpose (`DELETE /api/client`) forgets its mark, so a recommissioned device starts at #1 (owner, 2026-10-07: no tombstone). Host tests: a 21st UID is refused and the first client is intact; a restore with a lower `snh` keeps the higher one; `/api/client` still serves `snh` after a reboot. #323 (`b09516e`) notes these limits beside the cached-mark helper in `TankAlarm_SensorNumbers.h`. Field impact today: none (one client).
  - **Merged — PRs #339, #342, #344 (2026-12-13, v2.3.0) and #357 (2026-12-20, v2.3.1)**: a restore takes only whole files, and a client's configuration of any size.
  - **Done — full review, 2026-12-21**: what is restored is used at once (contacts, history settings, sensors, clients), also over what was known before, and the names of backup files hold no `:`, which some servers refuse. Files under the old names are still found. Open: S6 below.
  - **Merged — PR #380 (2026-12-27, v2.7.0; daily backup; improvement 2 of the full review)**: with "Daily backup" ticked the server backs up once a day, at the Daily Backup Time of the Server Settings page (02:00 unless set, on the server's clock with the time zone of the Contacts page). Before, only a save of the server's settings or of the PIN started a backup, so a changed client configuration, contact or calibration was in none until someone pressed Backup Now (`serviceDailyFtpBackup()`, from `loop()`). Only the clock of the last look is kept, in memory: a day on which the server was off or paused, its clock not set, or the box or FTP off is not made up for, a changed time of day counts from its save on, a backup that failed is not tried again before the next day, and a backup that is sending files when the time of day comes (Backup Now, or the one after a save) is the day's. A settings file of v2.6.0 or older gives the box the value of "Auto-backup on save" where the backup goes over plain FTP; over FTPS the box is off until it is ticked. Every automatic backup leaves its result in the dashboard's log, where a failed one was told on USB alone. No backup uploads a file that a restore would refuse (a 0 byte in it, or a `.json` file that is not whole) or that the server's own load found damaged, and no automatic backup uploads a file that the server started anew after it had moved the old one aside as `.bad` or `.unread`: the FTP server keeps its copy, and the file is counted and named as failed. For what a person set (contacts, client configurations, calibration data, history settings) that lasts over restarts, until Backup Now or a restore (the `.bad` beside the file stands for it, and is then put away as `.bad.old`); for what the clients fill again it ends with a restart. A restore ends it for the client configurations only where every client of the FTP server's list is in the rebuilt cache. Backup Now ends it also for a file that is too large for any backup to send, as the cache of the client configurations of a server with many clients is: the clients' list and files carry what it holds, and they are held back with the cache and sent again after that word. Over FTPS the daily backup writes no marker file, which would be about 30 flash saves a night. `tests/host/ftp_transfer`, `short_memory`, `server_pages`, `panel_server`. Open: a backup holds one state, so what the server has saved wrongly replaces the good copy within a day (the guide says to keep versions on the FTP server; an improvement of 2026-12 below would keep them itself); a file that is held back stays so until someone reads the log and presses a button, and nobody is told (same list); over FTPS the daily backup holds pages and alarms for about ten minutes (the wait of 65 s, in the list of 2026-12); and nobody is told of a daily backup that fails, except by the log (same list).
- [~] **S-O03 (P2) (S)** Cooperative Maintenance, Scheduling, and HTTP Budgets — _FULL/COPILOT F-07/F-17; INDEPENDENT R-08/R-20; CLAUDE M-34, M-40, M-44, L-27, L-30, L-31, L-32, L-33_
  - **Done — full review, 2026-12-21**: a browser that stops reading no longer restarts the server: an answer is given up after four tries or 20 seconds (`TankAlarm_WebAnswer.h`). Open: a connection that sends nothing holds the server up for 5 seconds. (Since 2026-12-25 it gets no "404 Not Found" at the end of them, which a browser could take for the answer to its next request.)
- [~] **S-O04 (P2) (S)** Settings Transactions and Administrative Security — _FULL/COPILOT F-28; INDEPENDENT R-18; CLAUDE M-20, M-33, M-36, L-14, L-23, L-28, L-34_
  - **Done — full review, 2026-12-21**: settings are taken all or not at all, by one function for both addresses, and the page says what was wrong (L-34); the page after a login can only be one of the server's own (L-23). Open: the wait after wrong PINs holds for everybody (M-20), `/api/serial-export` puts the client's name into a header (L-28), and how the PIN is stored (M-36, owner's decision).

### Client — Sensor Acquisition and Control

- [ ] **C-A01 (P1) (C)** Map Physical Outputs and Input Terminals Explicitly — _CLAUDE H-04, H-11, H-12_
  - **Merged — PR #322 (2026-12-24, v2.6.0)**: the pin tables and the input plan (`TankAlarm_OptaIo.h`), their host tests (`tests/host/opta_io`) and the bench sketch `TankAlarm-112025-OptaIO_Bench` (CL-1). The client does not use them yet: the relays and the Opta's own inputs are as they were up to v2.8.0, and bench stage 1 with that sketch comes first.
  - **CL-2 notes (2026-09-24, from the #322 review)**: `usedClass` stays sticky for the whole boot; firmware never calls `optaLegacyRelayPin` (bench sketch and host tests only); `OPTA_LED_ON_LEVEL` is a placeholder and is used in firmware only after bench A2 measures it. _Copilot 2026-09-24 CR-10d_
  - **CL-2 and C-A02: coil level before `pinMode` (Copilot 2026-10-01 and 2026-10-07 on #322 and #327; required)**: on the Opta core 4.6.0, `pinMode()` rebuilds the pin and sets only its direction, never its level, so a coil latched HIGH is driven HIGH again when the pin returns to OUTPUT. `master`'s client does not follow this rule yet. `initializeRelays()` runs `pinMode(..., OUTPUT)` before `digitalWrite(..., LOW)` (`master` client `.ino` :9291-9299); that is safe because it runs once at boot, when the output register is still 0. `activateLocalAlarm()` runs `pinMode(..., OUTPUT)` before `digitalWrite()` on every actuation (:6769-6795), and in v2.2.16 it drives the LED pins `LED_D0`-`LED_D3`, not the coils (see above). Required in CL-2 / C-A02: configure each coil pin once at boot with the level written first, and never call `pinMode` on a driven coil afterwards (`setRelayState` :9309 already only writes). The bench sketch's `p` command was fixed this way in #322 (`cf613fa`).
- [ ] **C-A02 (P1) (C)** Unify Relay Ownership, Modes, and Reconfiguration — _CLAUDE H-02, H-05, H-07; related FULL/COPILOT F-05 and S-T01_
  - **Remote OFF (Copilot 2026-09-24 CR-1; 2026-10-01 on #327; owner decision 2026-10-07)**: `resetRelayForMonitor` sends a remote OFF only for the RAM-tracked `activeMask`. That mask is 0 after a reboot that did not restore the relay, and it leaves out bits another monitor took over, so Clear Relay can leave a remote coil ON and log `none-active`. Sending the monitor's whole configured `relayMask` instead is not safe just because OFF is idempotent: overlapping masks are only warned about (`master` Client `.ino` :3609-3617), `activateRelayForMonitor` gives each bit a single owner, the last monitor to activate it (:9341-9351), and the target client turns a coil off on any OFF (`processRelayCommand` :9534-9537). So clearing monitor A's full mask can turn off a relay that monitor B still needs, and today B's clear can likewise turn off a bit that A still needs. Owner decision (2026-10-07): shared relay bits on the same Opta are allowed. In the C-A02 wave: track every owner of each bit; send a remote OFF for a bit only when no other monitor on this client that targets the same client still needs it (in alarm, or tracked active); log the bits that were kept, for example `OFF sent 0x1, kept 0x2 (monitor 1)`; restore the tracked owners after a reboot; and log "OFF sent (none tracked)" instead of `none-active`. Config validation (Config Generator and server, S6) refuses one coil shared by monitors on different clients, because neither sender can see the other's claim. Pre-existing, not from #324.
  - **Blank relay target (Copilot 2026-09-25 on #324)**: in CL-6b, convert the blank-target guards to `relayScopeOf` (rule R6: a blank target or the client's own UID is LOCAL, any other UID is REMOTE; "no relay" is `relayMask` 0). The guards in `master`'s client `.ino` are at 5282 (config push counts a cleared target as "relay removed"), 6293 (boot restore), 6824 (`sendAlarm`), 8318, 9658 and 9681 (`resetRelayForMonitor`). Update the `MonitorConfig` comment `relayTargetClient[48]; // ... (empty = none)` (`master` :714) to match. In the relay plan, strike R6's stale "the 2.2.17 generator emits the relay keys only when both target and mask are non-empty" in favour of CP-4's "mask always sent". #324 (`082bc24`) only rewrote the `relayScopeOf` comment; in CL-4 the scope labels the Clear Relay log line and nothing else.
  - **Remote release wording (Copilot 2026-09-25 on #324)**: #324 (`082bc24`) logs `off-requested` for a remote release (`relayClearLogWord`), and the `RELAY_CLEAR_RELEASED` comment says a remote OFF was only requested (queued to the server, not confirmed, not retried). When C-A02's OFF retry or C-T02's delivery confirmation adds a queue or confirmation status, update that log word and the `RELAY_CLEAR_RELEASED` comment (and the `.ino` comment above `logRelayClearOutcome`) to report it.
- [ ] **C-A03 (P1) (C)** Pulse Acquisition Must Observe the Whole Measurement Window — _FULL/COPILOT F-06; INDEPENDENT R-14; CLAUDE M-02 and prior-item evidence_
- [~] **C-A04 (P2) (C)** Sensor Failure and Recovery Need Fresh, Sensor-Specific Evidence — _CLAUDE H-03, M-09, M-11, L-06; FULL/COPILOT F-12_
  - **Done — full review, 2026-12-21**: a float switch that keeps its state is no failed sensor, a count above the high limit is a reading, a sensor has recovered after three good readings in a row, and each 4-20 mA sensor has the reason of its own fault (H-03, M-09, M-11). Open: an engine that stands still is still called stuck.
- [~] **C-A05 (P2) (C)** Analog Scale, Acquisition Delays, and I2C Timeout Assumptions — _CLAUDE M-10, L-07, L-56_
  - **Done — full review, 2026-12-21**: the Opta's inputs read 0 to 10.877 V, not 10 V, and the 8.9 kOhm of an input count in a voltage divider (M-10: levels were 8 % low, a battery behind the recommended divider read a third of its voltage). The watchdog is kicked between samples (L-07). To do: compare with a known voltage on a board. Open: L-56.

### Client — Alarm Evaluation and Delivery

- [x] **C-T01 (P1) (C)** Consecutive Debounce and Durable Notification-Pending State — _FULL/COPILOT F-04/F-05; INDEPENDENT R-03/R-04; CLAUDE H-06, M-12_
  - **Merged — PR #318 (`df7195e`, 2026-09-23, v2.2.16)**: strictly consecutive debounce (`TankAlarm_AlarmDebounce.h`, host-tested), invalid samples held, boot clamp removed, wrap-safe hourly prune, publish-only pending retry while the sample is in alarm, re-assertion after sensor-recovered, relay-restore notification, alarm `t` = reading time, whole-minute note times. Residuals: NEW-A config-push latch reset and the stuck-disable path without re-assertion (C-A02); I2C silent `sensorFailed` clear and non-consecutive `recoveryCount` (C-A04, M-09); pulse freshness (C-A03); pending state is RAM-only.
- [ ] **C-T04 (P3) (C)** Alarm rate limiter edge cases at the `millis()` wrap — _Copilot final pass on #318, 2026-09-23_
  - Near the first ~49.7-day wrap the synthetic "expired" boot stamp becomes recent again, so the first alarm of a type can be held 5 minutes (sensor-fault notes have no pending retry); on a long-quiet device a stamp older than one wrap can make a stale hourly budget look recent. Fix: explicit per-type "never sent" state, and age out stamps on a timer, not only when an alarm is checked.
- [ ] **C-T05 (P3) (C)** Float alarms skip the 5-minute minimum alarm spacing — _Copilot 2026-09-24 R07_
  - `checkAlarmRateLimit()` applies the 300 s spacing to `high`, `low`, `sensor-fault` and `sensor-stuck` only; `triggered`/`not_triggered` have just the hourly cap. With the 3-sample debounce and the page's 1-minute sample minimum, a float alarms at most once per 6 minutes. Add the float types to the spacing check when CL-5 changes float alarm timing. Pre-existing (same in v2.2.15).
  - **CL-5 host test (Copilot 2026-09-25 on #325)**: the server trusts a daily entry's `y` whichever channel latched, because a conforming client sends `y` only on high-latched float entries (floats latch only on the high channel). CL-5's host test must assert that every digital `alarms[]` entry the client builds has `hi:true`, `lo:false`.
- [ ] **C-T02 (P1) (C)** Remote Commands Need Delivery and Freshness Guarantees — _CLAUDE H-13, M-15, M-16; S-T01_
  - **Optional cooldown hardening (Copilot 2026-09-24 CR-9/R09)**: the 5 s relay command cooldown cannot fire in a field build (one `relay.qi` note per inbound poll, at least 60 s apart), so nothing is lost today. In the C-T02 wave, optionally: keep a note refused for cooldown instead of deleting it, exempt OFF/Clear from the cooldown, and guard the awaiting-config and solar inbound-interval overrides the way `GRID_INBOUND_INTERVAL_MS` is guarded (bench builds only).
- [ ] **C-T03 (P2) (C)** Replay Order and Capacity Must Match the Publisher — _FULL/COPILOT F-11/F-16; CLAUDE M-14; prior July reviews_

### Client — Configuration, Power, and OTA

- [~] **C-P01 (P1) (C)** Numeric Configuration Must Be Validated Before Narrowing — _CLAUDE H-01, M-06, M-08, M-42, L-19, L-57; FULL/COPILOT F-10_
  - **CS-1 wave (Copilot 2026-09-24 R07, R04)**: the client accepts any `sampleSeconds`, including 0 (the 1-minute floor exists only because the page sends `sampleMinutes*60`); add a client minimum, for example 60 s. `vinMonitor.pollIntervalSec` has no upper limit; clamp it to 5–3600 s like `solarCharger.pollIntervalSec` (see S-D06).
  - **Merged — PR #342 (2026-12-13, v2.3.0)**: a configuration is saved whole, however many monitors it has.
  - **Done — full review, 2026-12-21**: pulse limits and relay times that do not fit are cut to the largest that does, not to what is left of them (M-06), and what a new configuration leaves out is switched off. Open: the two limits of the CS-1 wave below.
- [~] **C-P02 (P1) (C)** Battery Alerts Can Repeat Without a Bounded Episode Policy — _CLAUDE H-08/H-09 (one issue), M-05, H-29, L-52_
  - **Done — full review, 2026-12-21**: a critical battery behind a divider is told at once and then once an hour, going to and fro between low and critical is not news, and the words in the log follow the alarms (H-08, H-09, L-52). The limits of the power states are doubled for a 24 V battery. Open: the same with a SunSaver (M-05), and its three alarm limits, which are for 12 V whatever the configuration says (H-29). PR #334 changes that code.
  - **Merged — PR #367 (2026-12-23, v2.5.0)**: the client reads the SunSaver's own faults and alarms, warns before the charger cuts LOAD off, and reports amp hours and the panel sweep. It only reads. The limits above are as they were. **PR #372 (2026-12-23, v2.5.0)**: the charger's own 30-day log, shown on the site page (its open points are under "Other Future Enhancements").
  - **PR #382 (2026-12-28, v2.7.1)**: the reader of PR #367 no longer asked a second time after a request without an answer, and every request went out the moment the reply before it was in, without the silence that Modbus RTU asks for between two frames. The SunSaver at the Silas site, behind its MRC-1, does not hear such a request: with v2.7.0 it had register 8 answered and got nothing for register 9 at every try, so no poll succeeded and the client had no battery voltage (v2.4.0's second request, a time-out later, had hidden it). Now the line rests for 50 ms before every request, and four times as long when requests that followed an answer bring nothing back, up to one second: at each such request until a poll has read the charger since the client started (a start's three tries so go out at 50, 200 and 800 ms), and after three of them in a row from then on; the telemetry's `scGap` tells of a rest that has grown (`tests/host/charger_watch`). It had not run against a SunSaver when it was released. **At the Silas site since 2026-12-28, 3:17 PM CST** (a SunSaver MPPT behind an MRC-1, over the air from v2.7.0): the charger was read at the first try of the start, with the rest at 50 ms (the first telemetry has the voltage and no `scGap`); the first pass through its log, 31 records and some 560 requests beside the polls, was over 35 minutes after the start; and the daily report of the first night has the charger in every half hour from the start on, with its faults, amp hours, sweep and temperatures, and the log's record of that day came with it: a rest of 800 ms or more would have left the sweep, the amp hours and the log out. So 50 ms is enough for that charger. No other has been tried. **Open:** the rest does not come back down while the client runs and is found anew at every start (7 to 15 seconds longer for a charger that needs more than 50 ms), so a line that loses three answers in a row for another reason, or one during a start, ends with a longer rest than it needs, and at 800 ms and more only three or four of the charger's other registers are read beside a poll (no sweep, no amp hours, no log): a request beside the poll that tries the shorter rest now and then could bring it back. The July 2026 link review's T-6 (the port's own delays of 3.5 characters before and after a frame, as the Opta tutorial sets them) was not taken up: the rest keeps the line still without driving it, and the delay after a frame is as it was.
  - **The SunSaver's voltage scale and the battery limits (PR #384, 2026-12-29, v2.8.0)**: every voltage of the SunSaver was read 3.3% too low: `SS_SCALE_VOLTAGE_12V` was 96.667, the document's figure for one register that nothing reads, and is 100 now, the document's for all that are read (what settled it is at "The SunSaver's own log, on a real charger"). The limits were gone through with it. (a) The six limits of the power states keep their numbers (12.0, 11.8 and 11.5 V down, 12.4, 12.3 and 12.2 V up), which are the battery's volts now; with a SunSaver they acted 0.4 V higher at the battery. A client that runs from LOAD is so switched off by the charger at its factory cut-off of 11.5 V, where `CRITICAL_HIBERNATE` would begin, and reads its tanks until then, a quarter as often under 11.8 V. That was the owner's choice on December 29, over limits 0.4 V higher, which would stop the readings two days before the cut-off as up to v2.7.1. (b) The charger's three alarm limits are 12.0, 11.8 and 15.2 V; they were 11.8, 11.5 and 14.8 V, and acted at 12.2, 11.9 and 15.3 V at the battery. The low and the critical one are a lead-acid battery's on a divider (`TankAlarm_Battery.h`), the critical one 0.3 V above the cut-off; the high one is above every voltage that the charger regulates to (15.0 V at most, by its manual) and under the 15.3 V at which it switches LOAD off. A client's file keeps them under other names than before (`lowV`, `criticalV`, `highV`), so that the old defaults in every file are not taken; a config update names them as before. (c) M-05 with a SunSaver: each kind of the charger's alarms goes out once an hour at most, also where the battery goes to and fro at a limit, and the text for a critical battery comes once, until a poll has read the battery at the low limit or above (`noteSolarAlert()`). The critical limit used to be the voltage of `CRITICAL_HIBERNATE`, which ended the alarms after one text; now it is above the voltage at which the client stops by a day or more, and the server sends a text for every note that asks for one. A note that could not be made whole for lack of memory, or that neither the Notecard nor the note buffer takes, has told nothing, and goes out after the next poll. Another charger (monitoring switched on, or another `slaveId` or `baudRate`) starts both over, as it does the charger's own alarms. (d) Unchanged, and right in the battery's volts now: the warning before LOAD goes off (0.2 V above the cut-off that the charger gives, 0.1 V for a lithium battery, clear at 0.5 V), the cut-off above which a battery of an unknown type is taken for a lithium one (12.3 V), the bank's limit (17 V), and the float voltage of the `no_charge` alarm (13.4 V, under the charger's 13.7 V; with the old scale it stood 0.04 V under the charger's float as the client read it). `tests/host/charger_watch` has the scale against the document's own example and Silas's figures, the alarms, and a battery that runs down as Silas's did; `tests/host/client_config` the limits in the file; `testRealLog` in `tests/host/charger_log` the real log's days on the new scale. What the server has stored from before the update (history, the panel's days, the estimates made of them) stays as it was read: the battery's line steps up by 3.4%, and watts and watt hours that are made of the battery's voltage with it. **Found with it and not changed, for the owner to decide:** (1) H-29 as before: the charger's three alarm limits are not doubled for a 24 V battery. (2) With a divider, a critical battery is told with a text every hour for as long as it lasts (`checkBatteryAlerts()`), where the charger's is told once now. (3) With a divider, the limit for an AGM, sealed or gel battery that is too high is 14.8 V, and a SunSaver charges an AGM battery to 14.3 V at 25 °C and 0.03 V more for each degree under that (15.0 V at most): from about 8 °C down the alarm comes in every hour of absorption. (4) Every hourly note of a battery alarm asks for a connection of its own, also in the lower power states, in which the Notecard otherwise connects every 4 or 12 hours. (5) The factory cut-off of 11.5 V leaves a battery nearly empty, and little margin for the days after: the 35 Ah battery of the Silas site fell from 12.4 V to it in five days without charge, by 0.2 V a day in the end, and was at 11.47 V on the morning on which the sun came back. The charger's DIP switch 2, or a custom setting, moves the cut-off; the firmware only reads it. (6) The client's day figures of the battery (`bvMin`, `bvMax`) and the server's history take a reading as it comes, so the days around the update have figures of both scales. (7) The server sends no text for a system alarm that reaches it while its clock is not set, in the first moments after its start, and it notes a text as sent whether or not the Notecard took it (`handleAlarm()`). The note of a critical battery asks for its text once, so that text is then not sent at all, as with the charger's own alarms, which are sent once too. A server that itself held a client's text back for the low spell, with a note of every hour asking, could try again; that was not built. What tells of the battery after it is the warning before LOAD goes off, 0.1 V lower with the factory's cut-off, or the text of `CRITICAL_HIBERNATE` for a client that runs from the battery itself. (8) Limits of the power states that a configuration gives a client (`powerEcoEnterV` and the five beside it) are kept as they are: where one was set by the SunSaver's old readings, it acts 0.4 V lower at the battery now. No client has one known, and the server's configuration page sends none of them, nor the three alarm limits.
- [x] **C-P03 (P2) (C)** Power Transitions Must Use Fresh Voltage and Complete Side Effects — _FULL/COPILOT F-18; INDEPENDENT R-15; CLAUDE H-10, M-13, L-05_
  - Checked on 2026-12-21: the failure flag is kept (M-13, PR #343). Still open: three looks at one reading count as three readings (H-10), and a new configuration sets the state to NORMAL without a word (L-05).
  - **Merged — PR #379 (2026-12-27, v2.7.0)**: the power states go by the battery's readings and not by the passes of `loop()` (H-10). A change takes three readings in a row that ask for one the same way, and goes to the state among those asked for that is nearest to the present one, so a single wrong reading neither makes a change nor takes one further. Each reading counts once, however often `loop()` looks at it, and for a client with a SunSaver and a divider however often the SunSaver's link comes and goes: the last reading of each of the two is remembered. The readings come at their usual times: a change takes 2 to 3 minutes with a SunSaver (10 to 15 in CRITICAL_HIBERNATE) and 10 to 15 with a divider (20 to 30 in LOW_POWER and below). The second read after a few seconds that the review asked for was left out: it would meet the same dip. Every change is made by `changePowerState()`, which tells the server and sees to the relays. A new configuration leaves the state to the readings (L-05). It starts the count over only where it changes a limit or the battery, so the copies that the server sends again of one, which a client takes one a poll, leave a count as it is. Where it changes a setting by which the client came into the state that it is in (the limit below which that state begins, the battery's voltage, what the battery is read with), the next nine readings are judged as those of a client in NORMAL are, up to the first change to a worse state, or until the client is in NORMAL: a client that slept by a wrong setting wakes by three readings once the setting is put right, also while its battery reads between the two limits of its state, and where the three do not agree it goes to the lowest state among those that they ask for, from where the readings that are left can take it on. The limit of another state, or one to leave a state, counts from the next reading on and wakes nobody. Only one that changes the battery among these (its voltage, what it is read with) has a 24 V battery looked at anew, so one that sank to 17 V or less sleeps on through every other configuration, a new limit too, and through the copies that the server sends again. The relays that CRITICAL_HIBERNATE switched off come back for the alarms that are latched, as before. A configuration that a client takes in that state leaves the sensors' set-up (`reinitializeHardware()`, which takes back every alarm that stands, at the server too) until the client is awake again, after the relays: asleep no reading raises an alarm again, and the server would show a tank in alarm as in order through the sleep. Left as it was: without a reading the client is in NORMAL at once, of which it now tells the server (a `power` note without `v`, which goes with the Notecard's next connection). A charger whose reader was started anew (new line settings, a firmware update that failed) has its five polls to answer before its reading counts as lost. `tests/host/client_readings`, `charger_watch`. Not run on an Opta yet.
  - **Costs that stay**: a battery that really is empty is taken for it after three readings, where one was enough: 2 to 3 minutes with a SunSaver, 10 to 15 with a divider, and three poll intervals where a configuration sets them longer. So after a restart the client is in NORMAL that long, on an empty battery too, and relays that the start puts back stay on that long. Reading again sooner while a change is pending would shorten it: not built, as a read a few seconds later meets the same dip, and the charger's polls are also what the solar panel's watch counts time by. The same three readings are needed after a battery reading was lost for a moment (a divider that read nothing once, a charger's link that came back): the client is in NORMAL at once, as before, and is back in its state after three readings where three looks at one were enough, with a divider after 15 minutes where it was 5. A client that sleeps takes each copy of a configuration that the server sent again while it could not be reached, one a poll (an hour apart on solar power), and answers each with a connection of its own: up to six within six hours on a battery below the limit, where before they came after the wake. An answer that waits for the Notecard's next connection would save them, and the server would hear of the configuration up to 12 hours later: not built. And a configuration that changes any setting of the battery, also of a reader whose reading is not the one in use, has the client's state looked at anew once: a client that sleeps between the two limits of its state wakes by three readings, and a 24 V battery at 17 V or less is taken for a 12 V one until it reads above 17 V again. So does a configuration that spells out, as the limit of the client's own state, the figure that the client ran by already as the firmware's own (11.5 V where none was set): the server's page sends no limits, so only a configuration made by hand does that.
  - **Open, for the owner of a site to say** (September's review of F-18: "Confirm relay safety policy with the installation owner before changing it"): a client that leaves CRITICAL_HIBERNATE because it has lost its battery reading (the charger's link is down and there is no divider) leaves its relays off, as it did before, since nothing says that the battery is better. They come back only when their alarm has ended and come again, or was taken back by a configuration and raised again by the next readings: a configuration that the client took in its sleep does that at such a wake too, as one that had waited through the sleep did before. The other choice is to switch them on again there. **Found on the way (2026-12-27), not changed**, in every power state: a configuration that names its sensors resets the alarms and leaves the relays as they are (`reinitializeHardware()`). A relay that waits for its alarm to clear, and whose alarm is over by then, stays on until it is cleared by hand or that alarm has come and gone once more. A configuration that a client takes in CRITICAL_HIBERNATE meets this where the alarm ended during the sleep: the relay comes back after it, as it did when the configuration was taken right after the wake.
- [x] **C-P04 (P1) (C)** Solar State Is Stored on the Wrong Logical Volume — _CLAUDE H-28/M-62 (one issue)_
  - **Merged — PR #343 (2026-12-13, v2.3.0)**: the state is kept under `/cfg`.
- [~] **C-P05 (P2) (C)** Recovery, Health Polling, and Energy Budgets — _CLAUDE M-03, M-04, M-07, L-02/L-03, L-04, L-08, L-09, L-10; working-tree W-03_
  - **Merged — PR #350 (2026-12-14, v2.3.0)**: the watchdog is kicked around every Notecard request. **PR #361 (2026-12-21)**: the Notecard checks in less often in ECO and below.
  - **PR #369 (December 2026)**: the check for a stuck modem goes by what the Notecard has received from Notehub, once an hour, and the signal is read for each daily report (M-03). Open of M-03: a Notecard that gave no device UID at the start is asked for it again only once it has failed.
  - **Open (found 2026-12-22, by reading and by a run of the Notecard library 1.8.5 on a dead bus)**: a request that gets no answer comes back from the library as an error object with `{io}` in it, not as null. `checkNotecardHealth()` takes that for a Notecard that answers ("I2C OK, wireless error"), and `pollForConfigUpdates()` and `pollForRelayCommands()` set the count of failures back to 0. So a Notecard that no longer answers over I2C is never taken for unavailable: no offline mode, no recovery of the I2C bus, no restart after a dual failure. Its notes are kept all the same (`publishNote()` reads the error). The server and the viewer do the same in `processNotefile()` and in the health check of their `loop()`. `askNotecard()` in the client tells the two apart.
  - **Merged — PR #379 (2026-12-27, v2.7.0)**: a client in CRITICAL_HIBERNATE looks for its configuration as often as in the other states, and for nothing else there (`loop()`), so a setting that put it to sleep by mistake can be put right from the server. It wakes by the readings that follow, which are judged anew where the configuration changed a power setting (C-P03). The Notecard checks in every 12 hours in that state, so the server can call the configuration failed before the client has it (M-43, in S-T03). `tests/host/panel_client`, `charger_watch`.
- [~] **C-P06 (P2) (C)** OTA Trial State, Health Confirmation, and Build Guarantees — _CLAUDE M-63, L-55; FULL/COPILOT W-04 and provisioning recommendations_
  - **Done — full review, 2026-12-21**: the client reads the staged image back before it restarts, and notes a version as tried only once the bootloader has its order (M-63): neither a damaged copy nor a power cut before that makes it refuse a good version any more. `tankalarm_performIapUpdate()` is gone (L-55).
  - **Merged — PR #353 (2026-12-23, v2.5.0)**: a press of the USER button makes the client look for a firmware update at once and then every minute for 30 minutes, in every power state, so that an update can be brought on at the box.
  - **Open (seen 2026-12-28 at the Silas site, v2.7.0 and v2.7.1): the client's hourly look comes just before the Notecard's hourly check-in.** On solar power the client looks once an hour at what the Notecard holds, for notes from the server (`pollForConfigUpdates()`) and for a firmware update (`checkForFirmwareUpdate()`), counted from its own start. The Notecard checks in with Notehub once an hour too (`hub.set` "inbound"), counted from the sync that the client asks for at its start, which is over a minute or two after the client's own count begins. So each look reads what the check-in of an hour before brought, and what a check-in brings waits most of an hour at the Notecard. After the restart of 10:57 AM the looks were due at :57:00 and the check-ins came at :57:48 and later; after the restart of 3:17 PM the looks were due at about :17 and the check-ins of that evening came at :19 to :21. v2.7.1 was applied in Notehub at 1:38 PM, the Notecard had the image at 2:01:39 PM, and the client took it up at its look of 2:57 PM: 55 of the 99 minutes from the apply to the restart were that wait. A press of **Update** on the dashboard waits the same way, one to two hours. The check-ins came 21 to 24 seconds later each hour, so the wait probably gets shorter while the client runs (by some nine minutes a day, if the looks keep their minute), and it is at its longest after each restart. A look that goes by the Notecard's last check-in (`hub.sync.status` tells how long ago it was) and comes a minute or two after it would take up at once what it brought, and costs no radio time. Not built.
- [x] **C-P07 (P1) (C)** Existing Working-Tree Regressions Are a Separate Release Gate — _FULL/COPILOT W-01..W-04; INDEPENDENT R-04/R-06; CLAUDE section 1_ — **closed 2026-09-22**: the stale copies were verified to hold nothing that is not in history and were discarded; the working tree has been clean since.
  - Working tree on the review machine held byte-identical late-June copies of the client sketch, two Common headers, `TankAlarm_Solar.cpp` and the CI workflow; nothing was committed from it. See CLAUDE review section 1.

### Viewer

- [x] **V-W01 (P2) (V)** Match Measurement Quality, Staleness, Units, and Status — _FULL/COPILOT F-12 and parity suggestions; CLAUDE L-46, L-58, L-59, L-62_
  - **Merged — PR #329 (2026-12-17, v2.3.0)**: the dashboard and the printed page state a reading as the server does.
- [x] **V-W02 (P2) (V)** Failed Contact Saves Leave Optimistic State Without Recovery — _CLAUDE L-60_
  - **Done — full review, 2026-12-21**: a save that fails is told, and the page shows what is stored.
- [ ] **V-T01 (P1) (V)** Viewer Writes Cross the Administrative Trust Boundary — _CLAUDE H-31/H-32 (one issue); FULL website/security recommendations_
  - Owner's decision: `POST /api/contacts` and `POST /api/request-update` still need no login. Since 2026-12-21 a save on the viewer no longer undoes what the server's admin has set for a contact.
- [x] **V-T02 (P2) (V)** Summary Schedules Can Stay Unarmed or Consistently Late — _INDEPENDENT R-08; CLAUDE M-65, M-66, L-61_
  - **Done — full review, 2026-12-21**: the viewer looks for a summary every 30 seconds, whatever its clock says.
- [x] **V-T03 (P2) (V)** Network Reconfiguration Needs Explicit Lifecycle and Recovery — _CLAUDE H-30, M-64_
  - **Done — full review, 2026-12-21**: without an address for 5 minutes the viewer takes its fallback, asks the router again after 5, 10, 20, 40 and 60 minutes, and uses a new network profile at once. Network hardware that did not start is started again. To do: try it on a board. The server's own fallback is in the list of 2026-12.
- [ ] **V-T04 (P2) (V)** GitHub Update Metadata Uses the Wrong Response Shape — _CLAUDE M-67_
  - Confirmed on 2026-12-21, on the server as well: see "GitHub check" in the list of 2026-12.

### Shared Platform and Repository Tooling

- [~] **X-R01 (P2) (A)** Reproducible Builds and Regression Tests — _FULL/COPILOT F-27; CLAUDE M-01, M-17, L-01, L-12, L-53, L-63, L-64_
  - v2.2.16 adds the `host-tests` CI job (C++ suites with ASan/UBSan and -O2, plus a node suite for the email bridge). Still open: the firmware jobs install the core and libraries unpinned (the host tests pin ArduinoJson 7.4.3).
  - Optional (Copilot 2026-09-24 R15, refuted as a failure): suites that read a sketch as text could strip CR first, so a CRLF copy made outside git cannot make their negative "must not contain" checks pass without testing anything. `*.ino text eol=lf` already keeps real checkouts LF.
  - December 2026: 51 suites (36 at the full review of 2026-12-21), each run by CI. A page's script is run with a small stand-in for a browser (`tests/host/server_pages/small_browser.js`). Still unpinned: the Opta core, the Arduino libraries, and FTPSclientOPTA, which the builds take from its `main`.
  - **Done — December 2026 (L-63)**: the same files of the shared library always make the same `TankAlarm-112025-Common.zip`. Before, `zip` stored the times of the checkout, so each branch that took up `master` got a ZIP of its own, and the next merge stopped at it.
- [~] **X-R02 (P3) (A)** Documentation, Published Artifacts, and Trust Model — _INDEPENDENT R-21/R-22; CLAUDE M-18, L-01, L-11, L-12, L-54; FULL documentation/security recommendations_
  - Also: the committed `firmware/112025/viewer/*.bin` dates from 2026-06-12 because `build-firmware` does not export the viewer (the release asset is current).
  - **Merged — PR #366 (2026-12-21)**: every document in use was checked against the code. The dated files in this folder stay as they were written.
  - **Done — full review, 2026-12-21**: `build-firmware` builds the viewer too. Open, for the owner to decide: about 90 old client images (45 MB) in `firmware/112025/client`, and text files with serial output in the root folder.
- [~] **X-R03 (P2) (A)** Provisioning and Diagnostic Utilities — _FULL/COPILOT F-25/F-26; CLAUDE prior appendix_
  - OptaView 0.2 covers the OptaView part (F-26): a reply is checked against its request (slave, function, length, echo) before it is decoded, an exception never counts as data or as a found controller, currents are signed, settings are written by name within limits with a confirmation and a read-back, and raw writes need `expert on`. Host tests are in `tests/host/optaview`. Not yet run on hardware. Key provisioning (F-25) and the FTPS test helper: below.
  - **Merged — PR #333 (2026-12-13, v2.3.0)**: OptaView 0.3.
  - **Done — full review, 2026-12-21**: key provisioning (F-25) says "provisioned" only when both keys and the partition are in place, and the FTPS test sketch never formats a flash. Open: that sketch's own update from GitHub cannot work, and no workflow compiles the utility and bench sketches. (Since PR #322, 2026-12-24, CI compiles the Opta I/O bench sketch. The others still have no workflow.)
- [ ] **X-R04 (open) (A)** Suggestions Requiring Measurement or Further Evidence — _CLAUDE section 9 and efficiency sections; other review recommendations_

---

## Critical Bugs — Fix Immediately

These items represent data loss, safety, or security risks.

### ~~C-5: UNTIL_CLEAR Relay Clear Unreachable **(C)** — SAFETY~~ ✅ FIXED
- [x] `sendAlarm()` now properly checks `cfg.relayMode == RELAY_MODE_UNTIL_CLEAR` and deactivates when the clearing alarm matches the trigger type. Logic corrected at Client line ~4591.
- **Source:** LOGICREVIEW-20260324 (multiple reviewers)
- **Verified:** March 24, 2026 — code inspection confirms fix in place.

### ~~C-6: Viewer DFU Enable Uses Wrong Notecard Request **(V)** — PROTOCOL~~ ✅ FIXED
- [x] `enableDfuMode()` now correctly sends `card.dfu` with `name:"stm32"` and `on:true` (matching Server pattern) instead of the status-check-only `dfu.status`. Function comment also corrected.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** June 9, 2026 — Viewer `enableDfuMode()` updated.

### ~~C-2: SMS Rate Limiting Fails Open **(S)** — SECURITY/COST~~ ✅ FIXED
- [x] `checkSmsRateLimit()` now returns `false` (deny SMS) when time sync is unavailable (`now <= 0.0`). Prevents unbounded SMS flooding before clock synchronization.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** June 9, 2026 — Server `checkSmsRateLimit()` updated.

### ~~C-3: Daily Email Shown as Local Time, Treated as UTC **(S)** — UX/LOGIC~~ ✅ FIXED
- [x] Web UI label now reads "Daily Email Time (HH:MM, UTC)" to clarify the timezone. Users are informed the time is UTC.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** June 9, 2026 — Server settings HTML updated.

### ~~C-1: Stuck Sensor Detection False Positives **(C)**~~ ✅ FIXED
- [x] `stuckDetectionEnabled` now defaults to `false` (opt-in via config). Prevents false positive stuck-sensor alerts on idle tanks before explicit configuration.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** June 9, 2026 — Client default config updated.

### ~~C-4: Viewer Ethernet Retry Near Watchdog Timeout **(V)** — WATCHDOG~~ ✅ FIXED
- [x] Ethernet retry `delay()` replaced with `safeSleep()` which feeds the watchdog in chunks. Prevents watchdog reset during 15-second retry delays.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** June 9, 2026 — Viewer `initializeEthernet()` updated.

### ~~H4: Non-Atomic File Writes **(S)(C)(V)** — DATA LOSS~~ ✅ FIXED
- [x] All core save functions and archive manifest now use atomic writes. Server `archived_clients.json` updated to write-to-temp-then-rename pattern.
- **Source:** H4_ATOMIC_WRITE_REFACTOR_RECOMMENDATION.md, CODE_REVIEW_FIX_IMPLEMENTATION_02202026.md
- **Fixed:** June 9, 2026 — archive manifest write now atomic.

### ~~C-7: UNTIL_CLEAR Relay Not Re-Latched After Reboot **(C)** — SAFETY~~ ✅ FIXED
- [x] The first valid post-boot alarm sample now restores `UNTIL_CLEAR` and `MANUAL_RESET` relay outputs immediately, without waiting through the debounce window. This closes the extended post-reboot relay outage path.
- **Source:** CODE_REVIEW_04132026_COMPREHENSIVE.md (CR-H5), LOGIC_REVIEW_04132026.md (LR-5)
- **Fixed:** April 13, 2026 — Client `evaluateAlarms()` now restores persistent relays on the first qualifying sample.

---

## High-Priority Issues

### ~~I-10: Delete-Before-Accept Message Pattern **(A)** — ERROR HANDLING~~ ✅ FIXED
- [x] All three components now use two-step get-then-delete: `note.get` without `delete:true` (peek), process body, then separate `note.get` with `delete:true` to consume. If the device crashes during processing, the note survives for retry on next boot.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** June 9, 2026 — Client `handleInboundConfig`, Server `processNotefile`, Viewer summary fetch all updated.

### ~~I-2: Viewer Summary Fetch Bootstrap Deadlock **(V)**~~ ✅ FIXED
- [x] `setup()` now calls `ensureTimeSync()` before `scheduleNextSummaryFetch()`, ensuring `gNextSummaryFetchEpoch` is set to a positive value. The bootstrap deadlock no longer occurs.
- **Source:** LOGICREVIEW-20260324
- **Verified:** March 24, 2026 — fix confirmed at Viewer lines ~246-250.

### I-5: Current-Loop Failures Return Previous Value **(C)** — DATA INTEGRITY — BY DESIGN
- [X] `readCurrentLoopSensor()` returns previous value on I2C failure. This is intentional: the stuck sensor detection system catches persistent failures (N identical readings → stuck alert). Single transient I2C failures are smoothed over, which is appropriate for slowly-changing tank levels. The `consecutiveFailures` counter and `communicationOk` flag provide visibility.
- **Source:** LOGICREVIEW-20260324
- **Reclassified:** June 9, 2026 — accepted as design choice; stuck detection is the backstop.

### ~~I-4: Solar Comm Failures Silently Suppressed **(C)**~~ ✅ CLARIFIED
- [x] `SolarManager::poll()` return value documented: returns `false` for both "not due" and "read failed". Callers should check `isCommunicationOk()` for failure state. The `consecutiveErrors` counter and `communicationOk` flag already surface failures internally and trigger alerts after threshold.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** June 9, 2026 — added clarifying comments to `poll()` return paths.

### ~~I-3: Viewer Never Validates Schema Version **(V)** — FORWARD COMPAT~~ ✅ FIXED
- [x] `handleViewerSummary()` now checks the `_sv` field and logs a warning if the schema version is not 1. Future schema changes will produce visible warnings.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** June 9, 2026 — Viewer `handleViewerSummary()` updated.

### ~~I-7: Server Overrides Per-Monitor SMS Intent **(S)(C)**~~ ✅ FIXED
- [x] SMS dispatch now requires BOTH client intent (`doc["se"]` flag) AND server policy (`smsOnHigh`/`smsOnLow`/`smsOnClear`). Previously server force-set `smsEnabled=true` for all sensor alarms, ignoring the client's per-monitor SMS preference.
- **Source:** LOGICREVIEW-20260324, CODE_REVIEW_04022026_COMPREHENSIVE.md (HIGH-7)
- **Fixed:** April 2, 2026 — Server `handleAlarm()` rewritten to use `clientWantsSms && smsAllowedByServer`.

### ~~I-12: Client Alarm Hourly Rate Limit Unsigned Underflow **(C)** — RATE LIMITING~~ ✅ FIXED
- [x] `checkAlarmRateLimit()`: Hourly pruning now guarded with `if (now >= 3600000UL)` for both per-monitor and global alarm budgets. When uptime < 1 hour, pruning is skipped (all timestamps are inherently recent).
- **Source:** CODE_REVIEW_04092026_COMPREHENSIVE.md (CR-H1)
- **Fixed:** April 9, 2026 — v1.6.2

### ~~I-13: `relay_timeout` Shares Rate Bucket With `sensor-fault` **(C)** — SAFETY~~ ✅ FIXED
- [x] Added explicit `relay_timeout` case in `checkAlarmRateLimit()` that returns `true` (always allowed). Safety timeout events are never rate-limited.
- **Source:** CODE_REVIEW_04092026_COMPREHENSIVE.md (CR-H2)
- **Fixed:** April 9, 2026 — v1.6.2

### ~~I-14: System Alarm SMS Not Rate-Limited **(S)** — COST/OPERATIONS~~ ✅ FIXED
- [x] Added `sLastSystemSmsSentEpoch` tracker to system alarm branch in `handleAlarm()`. Enforces `MIN_SMS_ALERT_INTERVAL_SECONDS` before sending system SMS.
- **Source:** CODE_REVIEW_04092026_COMPREHENSIVE.md (CR-H3), LOGIC_REVIEW_04092026.md (LR-4)
- **Fixed:** April 9, 2026 — v1.6.2

### ~~I-15: Server Settings POST Silently Ignores `false` / `0` Values **(S)** — CONFIG INTEGRITY~~ ✅ FIXED
- [x] `handleConfigPost()` now uses explicit field-presence checks for mutable numeric and boolean settings, so `false`, `0`, and midnight/top-of-hour values persist correctly instead of being treated as absent.
- **Source:** CODE_REVIEW_04132026_COPILOT.md (CR-M1), LOGIC_REVIEW_04132026_COPILOT.md (LR-M1)
- **Fixed:** April 13, 2026 — Server config POST path now honors explicit `false` / `0` payloads.

### ~~I-16: Sensor Alarm SMS Client-Intent Gate Regressed **(S)(C)** — NOTIFICATION POLICY~~ ✅ FIXED
- [x] Sensor alarm SMS now requires both the client-side intent flag and the server-side policy flag. The Server no longer force-enables SMS for sensor alarm categories.
- **Source:** CODE_REVIEW_04132026_COPILOT.md (CR-H2), LOGIC_REVIEW_04132026_COPILOT.md (LR-H1)
- **Fixed:** April 13, 2026 — Server `handleAlarm()` restored the dual-gate policy correctly.

### ~~I-17: Server Consumes Inbound Notes Even on Parse Failure **(S)** — DATA LOSS~~ ✅ FIXED
- [x] `processNotefile()` now peeks notes first, deletes only after successful parse/processing, and drops repeated poison notes after a bounded retry count instead of losing good data on first parse failure.
- **Source:** CODE_REVIEW_04132026_COPILOT.md (CR-H1), LOGIC_REVIEW_04132026_COPILOT.md (LR-C1)
- **Fixed:** April 13, 2026 — Server inbound note handling now uses delete-after-success semantics with poison-note cleanup.

### ~~I-18: Negative Hysteresis Value Not Validated **(C)** — INPUT VALIDATION~~ ✅ FIXED
- [x] Inbound monitor configs now clamp negative hysteresis to `0.0f`, preventing inverted clear thresholds and stuck alarm states from malformed payloads.
- **Source:** CODE_REVIEW_04132026_COMPREHENSIVE.md (CR-H1)
- **Fixed:** April 13, 2026 — Client config ingestion now floors hysteresis at zero.

### ~~I-19: FTP PASV Parser Corrupted by Status Line Digits **(S)** — CONNECTIVITY~~ ✅ FIXED
- [x] `ftpEnterPassive()` now starts parsing after the `(` in the FTP `227` response, so the passive IP and data port are assembled from the actual PASV tuple instead of the status code digits.
- **Source:** CODE_REVIEW_04132026_COMPREHENSIVE.md (CR-H2), LOGIC_REVIEW_04132026.md (LR-17)
- **Fixed:** April 13, 2026 — Server PASV parsing corrected.

### ~~I-20: FTP Credentials Stored and Transmitted in Plaintext **(S)** — SECURITY~~ ⚠ PARTIALLY FIXED / DEFERRED
- [D] FTP credentials are now obfuscated before being written to `server_config.json`, and legacy plaintext config files are auto-migrated on the next save. FTP control-channel transport is still plaintext on the wire because the current Ethernet/FTP stack does not yet implement FTPS.
- [D] The current secure-transport plan is **Explicit TLS FTPS only** for the Server backup/archive path. Implicit TLS is not part of the current implementation plan.
- [D] The wire-transport fix is tracked as **F-1 through F-13** under [FTPS Integration](#ftps-integration--migrate-server-ftp-to-explicit-ftps-resolves-i-20) in Future Work. The ArduinoOPTA-FTPS library now provides all required primitives (`connect`, `store`, `retrieve`, `mkd`, `size`, `quit`).
- **Source:** CODE_REVIEW_04132026_COMPREHENSIVE.md (CR-H4), FTPS_LIBRARY_INTEGRATION_STUDY_04152026.md
- **Fixed/Deferred:** April 13, 2026 — at-rest plaintext removed; secure transport upgrade tracked as F-1–F-13.

### ~~I-21: CRITICAL_HIBERNATE De-Energizes Relays Without Warning **(C)** — SAFETY~~ ✅ FIXED
- [x] The Client now publishes the power-state transition before de-energizing relays on entry to `CRITICAL_HIBERNATE`, so the Server receives an immediate critical-power event before pump/relay shutdown.
- **Source:** LOGIC_REVIEW_04132026.md (LR-10)
- **Fixed:** April 13, 2026 — `updatePowerState()` now sends the transition note before relay cutoff.

### ~~I-22: Sensor Registry Growth Not Bounded by Active Sensors **(S)** — PERFORMANCE~~
- [X] Current registry growth is already bounded by `MAX_SENSOR_RECORDS`, stale/orphan pruning, and stalest-record eviction. The intermittent-client scenario is operationally undesirable, but it is not a separate open defect worth tracking in the current implementation.
- **Source:** LOGIC_REVIEW_04132026.md (LR-13)
- **Validated:** April 13, 2026 - dropped after live-code audit.

### ~~I-23: Session Token Stored in localStorage — XSS-Accessible **(S)** — SECURITY~~ ✅ FIXED
- [x] The Server now sets the real session token in an `HttpOnly` cookie and request parsing prefers the cookie-backed session. The browser only retains a non-secret placeholder value for compatibility with existing page scripts.
- **Source:** LOGIC_REVIEW_04132026.md (LR-20)
- **Fixed:** April 13, 2026 — login/logout and request auth flow moved to cookie-backed sessions.

### ~~I-24: `applyConfigUpdate()` Ignores `solarCharger` Block **(C)** — CONFIG INTEGRITY~~ ✅ FIXED
- [x] `applyConfigUpdate()` now parses `doc["solarCharger"]` and re-initializes the `SolarManager` when `enabled`/`slaveId`/`baudRate`/`timeoutMs` change. Server-pushed solar charger settings now take effect at runtime instead of being silently dropped and overwritten on the next `saveConfigToFlash()`.
- **Source:** Self-audit during v1.6.12 bug review (April 23, 2026)
- **Fixed:** April 23, 2026 — v1.6.13.

### ~~I-25: `applyConfigUpdate()` Has No Save Path for `vinMonitor` **(C)** — DURABILITY~~ ✅ FIXED
- [x] `saveConfigToFlash()` now serializes the `vinMonitor` block (`enabled`/`pin`/`r1Kohm`/`r2Kohm`/`pollIntervalSec`/`includeInDaily`) so server-pushed Vin-divider config survives a reboot in offline-only deployments.
- **Source:** Self-audit during v1.6.12 bug review (April 23, 2026)
- **Fixed:** April 23, 2026 — v1.6.13.

### ~~I-26: `applyConfigUpdate()` Has No Save Path for `solarOnlyConfig` **(C)** — DURABILITY~~ ✅ FIXED
- [x] `saveConfigToFlash()` now serializes the `solarOnlyConfig` block so solar-only deployments retain their startup-debounce / sunset thresholds across a reboot when the server isn't around to re-push.
- **Source:** Self-audit during v1.6.12 bug review (April 23, 2026)
- **Fixed:** April 23, 2026 — v1.6.13.

### ~~I-6: Config Retry State Inconsistency **(S)** — STATE MACHINE~~ ✅ FIXED
- [x] Manual retry now keeps `pendingDispatch=true` and resets `dispatchAttempts=1` on successful Notecard send. ACK from client clears the pending flag (consistent with auto-retry behavior).
- **Source:** LOGICREVIEW-20260324
- **Fixed:** April 9, 2026 — v1.6.2 (also fixes M-10)

### ~~I-11: Config ACK Precedes Persistence Outcome **(C)** — DURABILITY~~ ✅ FIXED
- [x] Config ACK is now deferred until `persistConfigIfDirty()` completes. On success: ACK sent with "Config applied and persisted". On failure: ACK sent with "Flash persistence failed". Pending version tracked via `gPendingConfigAck` / `gPendingConfigAckVersion`.
- **Source:** LOGIC_REVIEW_04092026_COPILOT.md, CODE_REVIEW_04092026_COPILOT.md, LOGICREVIEW-20260324-1-GitHubCopilot-GPT5.3-Codex-v2.md
- **Fixed:** April 9, 2026 — v1.6.2

### ~~I-8: Missing Sensor Metadata in Alarms **(C)(S)**~~ ✅ FIXED
- [x] Alarm payloads now include object type (`ot`), measurement unit (`mu`), and sensor interface type (`st`) fields. Added at Client lines ~4330-4350.
- **Source:** LOGICREVIEW-20260324
- **Verified:** March 24, 2026 — all three metadata fields present in `sendAlarm()`.

### ~~I-9: Unbounded Viewer Cadence Inputs **(V)** — INPUT VALIDATION~~ ✅ FIXED
- [x] `refreshSeconds` clamped to 3600–86400 (1–24 hours). `baseHour` clamped to 0–23 (defaults to 6 if out of range). Prevents pathological fetch frequencies from malformed payloads.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** June 9, 2026 — Viewer `handleViewerSummary()` updated with bounds clamping.

### ~~I2C Bus Recovery Missing **(C)(V)**~~ ✅ FIXED
- [x] `TankAlarm_I2C.h` now provides `tankalarm_recoverI2CBus()` with Wire.end(), 16x SCL-toggle, STOP condition, and Wire.begin() reinit. Used by Client (line ~1490), Server (line ~2703), and Viewer (line ~314) with watchdog integration.
- **Source:** I2C_COMPREHENSIVE_ANALYSIS_02262026.md
- **Verified:** March 24, 2026 — TankAlarm_I2C.h lines ~69-118.

### ~~V-1: Tank Array Overflow **(V)**~~ ✅ FIXED
- [x] Bounds check added: `if (gSensorRecordCount >= MAX_SENSOR_RECORDS) break;` at Viewer line ~856. `MAX_SENSOR_RECORDS` = 64.
- **Source:** CODE_REVIEW_03122026_COMPREHENSIVE.md
- **Verified:** March 24, 2026.

### ~~DEFAULT_PRODUCT_UID Collision **(C)**~~ ✅ FIXED
- [x] Client now uses conditional `#include "ClientConfig.h"` before the `#ifndef DEFAULT_PRODUCT_UID` guard, allowing per-deployment override. ClientConfig.h defines the UID first; fallback only applies if not already defined.
- **Source:** COMMON_HEADER_AUDIT_02192026.md (C5)
- **Verified:** March 24, 2026 — Client lines ~104-109.

### ~~Config ACK Notefile Routing Mismatch **(C)(S)**~~ ✅ FIXED
- [x] Routing now uses separate notefile pair: Client sends ACKs on `config_ack.qo` (CONFIG_ACK_OUTBOX_FILE), Server reads from `config_ack.qi` (CONFIG_ACK_INBOX_FILE). Both constants centralized in TankAlarm_Common.h lines ~139-144.
- **Source:** COMMON_HEADER_AUDIT_02192026.md (D1)
- **Verified:** March 24, 2026.

---

## Moderate-Priority Issues

### ~~M-12: Stuck Detection Interferes With Unload Tracking **(C)**~~ ✅ FIXED
- [x] Stuck detection now skips when `cfg.trackUnloads && state.unloadTracking` is true. Slow-emptying tanks no longer trigger false `sensor-stuck` alarms during active unloads.
- **Source:** CODE_REVIEW_04092026_COMPREHENSIVE.md (CR-M1), LOGIC_REVIEW_04092026.md (LR-3)
- **Fixed:** April 9, 2026 — v1.6.2

### ~~M-13: First Alarm After Boot Suppressed by Rate Limiter **(C)**~~ ✅ FIXED
- [x] Per-type alarm timestamps now initialized to `millis() - (MIN_ALARM_INTERVAL_SECONDS * 1000UL + 1)` at boot, so the first alarm is not suppressed by the minimum-interval check.
- **Source:** CODE_REVIEW_04092026_COMPREHENSIVE.md (CR-M2)
- **Fixed:** April 9, 2026 — v1.6.2

### ~~M-14: Viewer `respondJson()` Double-Buffers Entire JSON on Heap **(V)**~~ ✅ FIXED
- [x] `sendSensorJson()` now uses `measureJson(doc)` for Content-Length, then streams directly to the EthernetClient via `serializeJson(doc, client)`. No intermediate `String` allocation.
- **Source:** CODE_REVIEW_04092026_COMPREHENSIVE.md (CR-H4)
- **Fixed:** April 9, 2026 — v1.6.2

### ~~M-15: Viewer `readHttpRequest()` No Header Count Limit **(V)** — HARDENING~~ ✅ FIXED
- [x] Added `headerCount` counter in `readHttpRequest()`. Requests with more than 32 headers are rejected (`return false`).
- **Source:** CODE_REVIEW_04092026_COMPREHENSIVE.md (CR-M7)
- **Fixed:** April 9, 2026 — v1.6.2

### ~~M-16: SMS Message Truncation Silently Drops Alarm Info **(S)**~~ ✅ FIXED
- [x] Site name pre-truncated to 24 chars (`shortSite[24]`) before SMS construction in `handleAlarm()`. Ensures alarm type, sensor number, and level always fit within 160-byte SMS.
- **Source:** CODE_REVIEW_04092026_COMPREHENSIVE.md (CR-M8)
- **Fixed:** April 9, 2026 — v1.6.2

### M-17: Delayed Relay Commands May Actuate After Alarm Clears **(C)(S)** — ARCHITECTURE
- [D] Cross-device relay commands traverse 3 Notecard hops (~2-4 min). A relay ON command delayed past the alarm clear results in a relay activating without an active alarm. The relay safety timeout is the backstop.
- **Source:** LOGIC_REVIEW_04092026.md (LR-5)
- **Fix (deferred):** Add epoch timestamp to relay commands, validate freshness on receiving Client. Requires protocol change.

### ~~M-5: No "Client Recovered" SMS Alert **(S)**~~ ✅ FIXED
- [x] `checkStaleClients()` now sends a recovery SMS when `staleAlertSent` transitions from true to false: "Client recovered: {site} ({uid}) - reporting again."
- **Source:** LOGICREVIEW-20260324
- **Fixed:** April 9, 2026 — v1.6.2

### ~~M-7: Sensor-Recovered Alarms Blocked from SMS **(S)**~~ ✅ FIXED
- [x] `sensor-recovered` is now routed to SMS with explicit `isRecovery` flag handling at Server lines ~8347-8348.
- **Source:** LOGICREVIEW-20260324
- **Verified:** March 24, 2026.

### ~~M-2: Sensor Recovery Not Rate-Limited **(C)**~~ ✅ FIXED
- [x] Sensor recovery notifications now go through `checkAlarmRateLimit()` instead of bypassing rate limits. Both the normal recovery path and the button-clear recovery path are rate-limited.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** June 9, 2026 — Client recovery paths updated.

### ~~M-3: Sensor Recovery Instantaneous (No Debounce) **(C)**~~ ✅ FIXED
- [x] Recovery now requires 3 consecutive valid readings before declaring sensor recovered (`recoveryCount` field added to `MonitorRuntime`). Prevents flaky sensors from rapidly toggling between failed/recovered states.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** June 9, 2026 — Client `validateReading()` updated with debounce counter.

### M-4: I2C Thresholds Loop-Count-Based **(C)** — PARTIALLY FIXED
- [~] Still uses loop counts (not elapsed time), but now has exponential backoff multiplier (`sensorRecoveryBackoff`) at Client line ~1532. Variance between NORMAL and CRITICAL power states remains (~3,000x).
- **Source:** LOGICREVIEW-20260324, I2C_COMPREHENSIVE_ANALYSIS_02262026.md
- **Fix:** Use elapsed-time thresholds instead of loop counts.
- **Verified:** March 24, 2026 — loop-count-based with backoff.

### ~~M-6: Power Thresholds Accepted Without Validation **(C)**~~ ✅ FIXED
- [x] After receiving power threshold config, hysteresis ordering is validated: exit voltage must be greater than enter voltage for each tier (eco, low, critical). If violated, exit voltage is corrected to enter + 0.2V with a warning logged.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** June 9, 2026 — Client `handleInboundConfig()` updated with cross-validation.

### ~~M-1: Current-Loop No Multi-Sample Averaging **(C)**~~ ✅ FIXED
- [x] `readCurrentLoopSensor()` now uses 4-sample averaging with 5ms inter-sample delay. Invalid (negative) samples are discarded. Falls back to previous reading if all samples fail.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** April 9, 2026 — v1.6.2

### ~~M-8: Calibration Singular Matrix Detection Weak **(S)**~~ — ACCEPTABLE
- [x] Uses `fabs(det) < 0.0001f` threshold with fallback to simple regression at Server line ~12376. While the absolute threshold could miss some ill-conditioned matrices, the fallback path provides safety. Acceptable for current use case.
- **Source:** LOGICREVIEW-20260324
- **Verified:** March 24, 2026.

### ~~M-9: 24h Change Tracking Frozen at High Frequency **(S)**~~ ✅ FIXED
- [x] 24h change now uses linear interpolation between the two snapshots bracketing the 24h-ago mark, instead of the first snapshot inside the window. Much more accurate when snapshot intervals are wide.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** April 9, 2026 — v1.6.2

### ~~M-10: Manual Config Retry Inconsistency **(S)**~~ ✅ FIXED
- [x] Unified with I-6 fix. Manual retry now keeps `pendingDispatch=true` and resets `dispatchAttempts=1`. ACK clears pending flag.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** April 9, 2026 — v1.6.2 (merged with I-6 fix)

### ~~M-11: Config Generator Hides Dispatch / ACK Status **(S)** — OPERATIONS~~ ✅ FIXED
- [x] `GET /api/client?uid=` now returns `dispatch` object with: `pending`, `attempts`, `lastDispatchEpoch`, `lastAckEpoch`, `lastAckStatus`, `configVersion`. Config Generator JS can now populate `#configStatus`.
- **Source:** CODE_REVIEW_04092026_COPILOT.md, LOGICREVIEW-20260402-GitHubCopilot-GPT54.md
- **Fixed:** April 9, 2026 — v1.6.2 (API side). The page shows it since the full review of 2026-12-21.

### ~~Config Buffer Mismatch **(S)**~~ ✅ FIXED
- [x] Buffer sizes aligned: payload buffer 1536 bytes (line ~880), dispatch uses 8192-byte static buffer (line ~7851). No mismatch risk.
- **Source:** CODE_REVIEW_03122026_COMPREHENSIVE.md (S-4)
- **Verified:** March 24, 2026.

### ~~Server `respondHtml()` Triple-Copy Memory Pattern **(S)**~~ ✅ FIXED
- [x] Now uses streaming with `sendStringRange()` at Server lines ~6449-6510. Calculates `Content-Length` upfront, then writes chunks instead of building a massive String in memory.
- **Source:** CODE_REVIEW_RECOMMENDATIONS_02262026.md
- **Verified:** March 24, 2026.

### JSON API Builders Using String Concatenation **(S)** — PARTIALLY FIXED / DEFERRED
- [D] Uses `+=` incremental concatenation (Server lines ~13228-13232) instead of single massive concat, reducing peak memory. However, still uses `String` class rather than streaming JSON. Heap fragmentation risk remains but is reduced. Full migration to ArduinoJson deferred — large refactor with low urgency since inputs are from controlled sources.
- **Source:** CODE_REVIEW_RECOMMENDATIONS_02262026.md, CODE_REVIEW_04022026_COMPREHENSIVE.md (MED-13)
- **Verified:** March 24, 2026. Deferred April 2, 2026.

### ~~M-18: Login Redirect Parameter Not Sanitized **(S)** — SECURITY~~ ✅ FIXED
- [x] The login page now sanitizes `redirect` targets and accepts only safe in-app relative paths. Absolute URLs, protocol-relative targets, and non-app schemes are rejected.
- **Source:** CODE_REVIEW_04132026_COPILOT.md (CR-H3), LOGIC_REVIEW_04132026_COPILOT.md (LR-H2)
- **Fixed:** April 13, 2026 — login redirect flow hardened.

### ~~M-19: Narrow Hysteresis Causes Alarm Oscillation and SMS Flood **(C)(S)** — OPERATIONS~~ ✅ DOCUMENTED
- [x] The Config Generator UI now adds analog-sensor guidance recommending at least 1.0 inch hysteresis and noting that generated configs default to 2.0 inches.
- **Source:** LOGIC_REVIEW_04132026.md (LR-1)
- **Fixed:** April 13, 2026 — Config Generator now documents safe hysteresis guidance for analog sensors.

### ~~M-20: Clear/Recovery SMS Rate-Limited May Delay Operator Notice **(S)** — NOTIFICATION~~ ✅ FIXED
- [x] Clear and recovery SMS now bypass the minimum-interval suppression path while leaving normal alarm rate limiting intact, so operators receive the recovery notification promptly.
- **Source:** LOGIC_REVIEW_04132026.md (LR-3)
- **Fixed:** April 13, 2026 — Server SMS rate limiting now exempts clear/recovery notices.

### ~~M-21: Relay Momentary Timeout Imprecision During Blocking I/O **(C)** — PRECISION~~ ✅ DOCUMENTED
- [x] The Config Generator UI now explains that momentary relays turn off on the next main-loop pass after expiry and advises adding a safety margin when tight pulse width matters.
- **Source:** LOGIC_REVIEW_04132026.md (LR-7)
- **Fixed:** April 13, 2026 — Config Generator now documents momentary timing precision limits.

### ~~M-22: Config Dispatch Timeout Missing **(S)** — STATE MANAGEMENT~~
- [X] The Server already auto-cancels pending config dispatch after `MAX_CONFIG_DISPATCH_RETRIES` (currently 5). This is not an indefinite pending state in the current code.
- **Source:** LOGIC_REVIEW_04132026.md (LR-8)
- **Validated:** April 13, 2026 - dropped after live-code audit.

### ~~M-23: Daily Summary Deduplication Uses Exact Epoch **(S)** — DATA INTEGRITY~~
- [X] The claimed exact-epoch duplicate path was not verified in the current daily report flow. The live code groups report parts within a 30-minute batch window, and the warm-tier daily rollup already deduplicates by date.
- **Source:** LOGIC_REVIEW_04132026.md (LR-14)
- **Validated:** April 13, 2026 - dropped after live-code audit.

### ~~M-24: Viewer Poison Note Counter Resets Across Reboots **(V)** — RELIABILITY~~ ✅ FIXED
- [x] The Viewer now deletes malformed summary notes on the first parse/OOM failure instead of relying on an in-RAM failure counter that resets after reboot.
- **Source:** LOGIC_REVIEW_04132026.md (LR-16)
- **Fixed:** April 13, 2026 — Viewer summary fetch now drops poison notes immediately.

### ~~M-25: Config ACK Not Retried on Notecard Failure **(C)** — RELIABILITY~~ ✅ FIXED
- [x] Pending config ACK state is now retained until a successful send, and failed ACK transmissions retry from later loops with bounded backoff instead of being dropped permanently.
- **Source:** CODE_REVIEW_04132026_COMPREHENSIVE.md (CR-M1)
- **Fixed:** April 13, 2026 — Client config ACK flow now retries transient Notecard failures.

### ~~M-26: Viewer Responses Omit `Connection: close` **(V)** — HTTP COMPLIANCE~~ ✅ FIXED
- [x] Core Viewer responses now emit `Connection: close`, matching the existing deterministic socket-close behavior and preventing compliant clients from waiting on persistent HTTP/1.1 connections.
- **Source:** CODE_REVIEW_04132026_COMPREHENSIVE.md (CR-M6)
- **Fixed:** April 13, 2026 — Viewer response helpers updated.

### ~~M-27: Server Settings API Returns FTP Password **(S)** — SECURITY~~
- [X] The live `/api/server-settings` response already returns only `ftp.pset` to indicate whether a password is configured. The plaintext `ftpPass` path observed during audit is the config-file save path, which remains separately tracked as `I-20` (at-rest plaintext credentials).
- **Source:** CODE_REVIEW_04132026_COMPREHENSIVE.md (CR-M7)
- **Validated:** April 13, 2026 — dropped after re-checking the actual settings API payload.

---

## Minor / Cosmetic Issues

### m-11: `linearMap()` Not in Common Headers **(C)**
- [ ] `linearMap()` is defined only in the Client sketch. If Server or Viewer ever need inline sensor conversion, function must be duplicated. Consider moving to `TankAlarm_Utils.h`.
- **Source:** CODE_REVIEW_04092026_COMPREHENSIVE.md (CR-L1)

### ~~m-12: `posix_read_file()` Silently Truncates Large Files **(S)**~~ ✅ FIXED
- [x] Files exceeding `bufSize - 1` are silently truncated with no error indication. Could corrupt JSON parsing for oversized `sensor_registry.json`.
- **Source:** CODE_REVIEW_04092026_COMPREHENSIVE.md (CR-L4)
- **Fixed:** PR #344 (2026-12-13, v2.3.0). The stored files are read by readers that take a file whole or not at all; `posix_read_file()` is left for the heartbeat file of 128 bytes.

### m-1: Stuck Tolerance Hard-Coded **(C)**
- [ ] `0.05` inches hard-coded threshold, not proportional to sensor range. High-resolution sensors (0–1 PSI) read within normal noise.
- **Source:** LOGICREVIEW-20260324

### m-5: No DFU Rollback on Crash-Loop **(C)**
- [ ] No boot-success flag to detect bad firmware. A bad DFU update causes permanent crash-loop.
- **Source:** LOGICREVIEW-20260324

### m-9: No Heartbeat in CRITICAL_HIBERNATE **(C)**
- [ ] Device sends zero telemetry in deepest sleep state. Server loses visibility entirely.
- **Source:** LOGICREVIEW-20260324

### ~~m-10: VinVoltage Not Rendered on Dashboard **(V)**~~ ✅ FIXED
- [x] Server dashboard and site/client views already render VIN voltage when it is present in telemetry metadata.
- **Source:** LOGICREVIEW-20260324
- **Verified:** April 9, 2026 — TODO entry was stale; current UI shows VIN voltage.

### ~~m-6: Negative Level Clamping Inconsistent **(S)**~~ ✅ FIXED
- [x] All fallback calculation paths in `convertMilliampsToLevel()` now clamp negative results to 0.0f. Previously only the calibrated path and one fallback had clamping.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** June 9, 2026 — Server fallback returns updated.

### ~~m-7: FTP Archive Manifest Not Atomic **(S)**~~ ✅ FIXED
- [x] Archive manifest write now uses atomic write-to-temp-then-rename pattern (`/fs/archived_clients.json.tmp` → `/fs/archived_clients.json`). Part of H4 completion.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** June 9, 2026 — merged with H4 fix.

### ~~m-8: Solar Alert Reports Stale Data **(C)**~~ ✅ FIXED
- [x] `SolarManager::checkAlerts()` now surfaces `SOLAR_ALERT_COMM_FAILURE` (or `NONE` if `alertOnCommFailure` is off) before any voltage/temp/fault branch when `_data.communicationOk` is false. Prevents stale `battery_critical`/`battery_low` alerts from firing on the last known voltage after the Modbus link drops mid-poll.
- **Source:** LOGICREVIEW-20260324
- **Fixed:** April 23, 2026 — v1.6.13 (`TankAlarm_Solar.cpp`).

### m-3: millis() Rollover at 49.7 Days **(C)**
- [ ] Rate limiter briefly fails at `millis()` rollover. Low risk; debounce catches on next cycle.
- **Source:** LOGICREVIEW-20260324

### m-2: Momentary Relay Duration Precedence Unclear **(C)**
- [ ] Multiple relays in mask with different durations: both deactivate at the minimum. Documented but unintuitive behavior.
- **Source:** LOGICREVIEW-20260324

### m-13: Config Changes Coalesce Without Audit Trail **(S)** — FORENSICS
- [ ] Rapid config changes between `persistConfig()` calls are coalesced — no log of which individual settings were changed. If a misconfiguration causes a missed alarm, forensic analysis cannot determine which change was responsible.
- **Source:** LOGIC_REVIEW_04132026.md (LR-9)
- **Fix:** Log each setting change (old → new value) to Serial output.

### m-14: Viewer Summary Fetch Misaligned After Large Time Correction **(V)** — TIMING
- [x] After a large NTP or Notecard time correction (e.g., +24 hours), `gNextSummaryFetchEpoch` is not recalculated. May trigger an immediate out-of-schedule fetch. **Done — full review, 2026-12-21**: the viewer looks every 30 seconds.
- **Source:** LOGIC_REVIEW_04132026.md (LR-15)
- **Fix:** After each time sync, validate that `gNextSummaryFetchEpoch` is still in the future; if not, reschedule.

### ~~Dead `#ifndef` Redefinitions **(S)(C)**~~ ✅ FIXED
- [x] All deprecated local redefinitions have been removed. Server and Client now reference Common.h definitions directly.
- **Source:** COMMON_HEADER_AUDIT_02192026.md (E1)
- **Verified:** March 24, 2026.

---

## Common Header Centralization

Items from the COMMON_HEADER_AUDIT_02192026.md that need cleanup.

### HIGH
- [x] **(A1)** ~~`CONFIG_ACK_OUTBOX_FILE` + `CONFIG_ACK_INBOX_FILE`~~ ✅ Now centralized in TankAlarm_Common.h lines ~139-144.
- [x] **(C5)** ~~`DEFAULT_PRODUCT_UID` collision~~ ✅ Fixed via ClientConfig.h conditional include — see High-Priority Issues above.
- [x] **(D1)** ~~Config ACK notefile routing~~ ✅ Separate .qo/.qi pair centralized — see High-Priority Issues above.

### MEDIUM
- [~] **(C1)** `DEFAULT_SAMPLE_SECONDS` — Client uses alias `#define DEFAULT_SAMPLE_SECONDS DEFAULT_SAMPLE_INTERVAL_SEC` (line ~187). Functionally correct but maintains dual naming.
- [~] **(C2)** `DEFAULT_LEVEL_CHANGE_THRESHOLD_INCHES` — Same alias pattern: `#define DEFAULT_LEVEL_CHANGE_THRESHOLD_INCHES DEFAULT_LEVEL_CHANGE_THRESHOLD` (line ~188).
- [x] **(A2)** ~~`MAX_RELAYS`~~ ✅ Centralized in TankAlarm_Common.h lines ~58-59. Local definitions removed.
- [x] **(A3)** ~~`CLIENT_SERIAL_BUFFER_SIZE`~~ ✅ Centralized in TankAlarm_Common.h lines ~65-66. Local definitions removed.
- [x] **(A7)** ~~`VIEWER_SUMMARY_INTERVAL_SECONDS` / `VIEWER_SUMMARY_BASE_HOUR`~~ ✅ Now centralized in TankAlarm_Common.h. Server local definitions removed; Viewer local aliases now reference Common.h constants.

### LOW
- [x] **(E1)** ~~Dead `#ifndef` redefinitions~~ ✅ All removed.
- [ ] **(E2)** Platform defines (`POSIX_FS_PREFIX` etc.) — TankAlarm_Platform.h uses `TANKALARM_POSIX_FS_PREFIX`, but Server/Client maintain local `POSIX_FS_PREFIX`. Parallel naming conventions coexist.
- [ ] **(E3)** Debug macros — Client has full `#ifdef DEBUG_MODE` macros (lines ~85-95); Server/Viewer only use inline `#ifdef` without no-op macro stubs.
- [x] **(A4)** ~~`DFU_CHECK_INTERVAL_MS`~~ ✅ Centralized in TankAlarm_Common.h lines ~238-239. Redundant local definitions removed.
- [ ] **(A6)** `MAX_TANKS_PER_CLIENT` — still Client-local only, not in Common.h.

---

## Future Work — Planned Enhancements

### Tier 1 — Foundation (P1, prerequisite for later work)

- [x] **3.1.1 — Notecard `begin()` Idempotency Audit** ✅ COMPLETED  
  `tankalarm_ensureNotecardBinding()` wrapper created in TankAlarm_Notecard.h (line ~108). Used across 20+ callsites in all components.

- [x] **3.1.2 — Extract I2C Operations to Shared Header** ✅ COMPLETED  
  TankAlarm_I2C.h created (~300 lines) with `tankalarm_recoverI2CBus()`, `tankalarm_scanI2CBus()`, and `tankalarm_readCurrentLoopMilliamps()` (removed in December 2026: `tankalarm_readCurrentAdcFramed()` took its place). All 4 sketches now use shared functions.

- [x] **3.1.3 — Server/Viewer I2C Hardening** ✅ COMPLETED  
  Server and Viewer both use shared I2C recovery + bus scan with watchdog integration. Error counters and exponential backoff implemented.

### Tier 2 — Diagnostics & Reliability (P2)

- [ ] **3.2.1 — I2C Transaction Timing Telemetry** (4–6 hrs)  
  Instrument I2C calls to report min/avg/max timing data. Deferred pending field data collection.

- [x] **3.2.3 — Notecard Health Check Backoff** — COMPLETED
- [x] **3.2.4 — I2C Recovery Event Logging** — COMPLETED
- [x] **3.2.5 — Startup Scan in Health Telemetry** — COMPLETED

### Tier 3 — Advanced / Deferred to v2.0+

- [D] **3.3.1 — I2C Mutex Guard** — DROPPED (dual-core not planned)
- [D] **3.3.2 — I2C Address Conflict Detection** — DROPPED (superseded by 3.2.5)
- [D] **3.3.3 — Wire Library Timeout Configuration** — DEFERRED (pending 3.2.1 baseline data)
- [D] **3.3.4 — Flash-Backed I2C Log** — DROPPED (superseded by 3.2.4)
- [D] **3.3.5 — Opta Blueprint Disposition** — DEFERRED housekeeping
- [D] **3.3.6 — Integration Test Suite** — DEFERRED to v2.0 (16–40 hrs estimated)
- [D] **Notecard Optimization Templates** — DEFERRED (schemas still evolving)

### FTPS Integration — Migrate Server FTP to Explicit FTPS (resolves I-20)

> **Library:** [dorkmo/FTPSclientOPTA](https://github.com/dorkmo/FTPSclientOPTA) (CC0-1.0; called ArduinoOPTA-FTPS at first)  
> **Study:** FTPS_LIBRARY_INTEGRATION_STUDY_04152026.md  
> **Prerequisite:** Library must be validated on real Opta hardware against at least one reference server before server-side integration begins.

> **STATUS UPDATE — April 17, 2026:** FTPS transport is integrated and
> end-to-end multi-file backup is **verified live** against a pyftpdlib
> FTPS server: **8 files uploaded, 0 failed** in a single session
> (`proc=8 failed=0`, ~656 s total). Two integrator-side workarounds
> were required to live within Opta's hard LWIP socket-pool limit
> (`MBED_CONF_LWIP_SOCKET_MAX = 4`, baked into the precompiled
> `libmbed.a`) and the absence of `SO_LINGER` support
> (every close goes through ~60 s `TIME_WAIT`):
> 1. Release the listening web-server socket during backup
>    (`gWebServer.end()` before, `gWebServer.begin()` after).
> 2. Pace inter-file uploads with a ~65 s wait so the previous data
>    socket's `TIME_WAIT` drains before opening the next.
>
> **New follow-up documents (this folder):**
> - [MULTI_FILE_BACKUP_FOLLOWUPS_04172026.md](MULTI_FILE_BACKUP_FOLLOWUPS_04172026.md) — 7 ranked optimization opportunities.
> - [OPTA_LWIP_BACKUP_RECIPE_04172026.md](OPTA_LWIP_BACKUP_RECIPE_04172026.md) — integrator recipe / known-good pattern.
> - [PER_FILE_RETRY_PLAN_04172026.md](PER_FILE_RETRY_PLAN_04172026.md) — bounded per-file retry plan for `-3005` failures.
> - [NIGHTLY_BACKUP_PLAN_04172026.md](NIGHTLY_BACKUP_PLAN_04172026.md) — scheduled nightly backup plan.
>
> **Built on 2026-12-27:** the nightly backup of that plan, as "Daily backup" (S-O02).
> As planned: a box and a time of day on the settings page (02:00), off in a
> server's first settings, a missed run is not made up for, and no text or email
> when one fails. Other than planned: the time goes by the server's clock with its
> time zone, not by UTC; a settings file without the box gives it the value of
> "Auto-backup on save" over plain FTP (over FTPS it stays off until ticked); a
> paused server makes none; the result is a line in the dashboard's log; over FTPS
> the run writes no marker file; and no backup sends a damaged file, nor an
> automatic one a file that the server started anew after damage (for what a
> person set, until Backup Now or a restore, also over restarts).
>
> **Checked against the code on 2026-12-21:** F-1, F-2, F-4 to F-11 and F-13
> are in it, without the imported certificate, which was never built (the
> settings page no longer offers it). F-3 is not needed: the server's
> settings do not travel over the Notecard. F-15 (pyftpdlib) is complete.
> F-12 and F-16 (a NAS, vsftpd, FileZilla Server) are outstanding.

#### Phase 1 — Config Schema & Persistence **(S)**
- [x] **F-1: Add FTPS fields to `ServerConfig`** — `ftpsTrustMode` (fingerprint / imported-cert), `ftpsFingerprint[65]`, `ftpsTlsServerName[128]`, `ftpsRootCaPem[4097]`, `ftpsEnabled` (bool, opt-in gate to avoid breaking existing plain-FTP users).
- [x] **F-2: Extend `server_config.json` schema** — Serialize/deserialize the new FTPS fields. Maintain backward compat: missing fields default to plain FTP (FTPS off).
- [X] **F-3: Extend Notecard config sync** — Add shortened keys for FTPS fields in the Notecard serialization paths so config can be pushed/pulled remotely.

#### Phase 2 — Transport Replacement **(S)**
- [x] **F-4: Add ArduinoOPTA-FTPS library dependency** — Add to `lib_deps` or local library checkout alongside existing dependencies.
- [x] **F-5: Replace FTP helpers with `FtpsClient`** — Replace `ftpConnectAndLogin()`, `ftpStoreBuffer()`, `ftpRetrieveBuffer()`, `ftpQuit()`, `ftpEnterPassive()` with `FtpsClient::begin()` / `connect()` / `store()` / `retrieve()` / `quit()`. Use `mkd()` to create remote paths and `size()` for download preflight.
- [x] **F-6: Remove redundant FTP helper code** — `ftpReadResponse()`, `ftpSendCommand()`, `ftpEnterPassive()`, `parsePasv()` can be removed once `FtpsClient` is the sole transport. Keep `FtpSession` struct or replace with `FtpsClient` instance.
- [x] **F-7: Feed watchdog between `FtpsClient` calls** — The server backup loop iterates 9 files. Feed watchdog between each `store()` / `retrieve()` call. Individual transfers (max 24KB, 15s library timeout) should complete within a single watchdog window.

#### Phase 3 — Web UI & REST API **(S)**
- [x] **F-8: Add FTPS settings to Web UI** — Add trust mode selector (Fingerprint / Imported Cert), fingerprint input, TLS server name input, PEM textarea, and FTPS enable toggle to the existing FTP settings form.
- [x] **F-9: Update REST API endpoints** — Add FTPS fields to `GET /api/server-settings` response and `POST` handler. Respect existing `pset`-style password masking; do not expose fingerprint or PEM in full over the API unless saving.
- [x] **F-10: Credential/cert obfuscation at rest** — Extend existing FTP credential obfuscation to cover the fingerprint and PEM fields in `server_config.json`.

#### Phase 4 — Validation & Cutover **(S)**
- [x] **F-11: Dual-mode transition support** — Keep plain FTP as the default. FTPS activates only when `ftpsEnabled == true` and trust config is present. Allows field upgrade without breaking existing deployments.
- [ ] **F-12: Test against reference servers** — Validate against WD My Cloud PR4100, vsftpd, and FileZilla Server. Confirm backup (9 files), restore, client config manifests, and monthly archive flows all work over FTPS.
- [x] **F-13: Error reporting integration** — Map `FtpsError` enum to existing FTP status UI (web dashboard, serial diagnostics). The library's `char* error` buffer provides human-readable messages at every call site.

#### Phase 5 — Execution Checklist (install + live validation) **(S)**
- [x] **F-14: Deploy latest Server firmware to Opta** — Install the updated `TankAlarm-112025-Server-BluesOpta.ino` build on the operational server hardware and confirm clean boot, Ethernet link, Notecard online status, and web settings page access.
- [x] **F-15: Validate against local Pyftpdlib FTPS test server**
  - [x] Configure Server FTPS settings for local host, explicit TLS, fingerprint trust mode, and test path.
  - [x] Run **Backup Now** and verify remote directory creation (base path, server UID folder, `clients/`, `history/` as needed).
  - [x] Verify expected files transfer: baseline backup files, `clients_manifest.txt`, per-client config JSON files, and monthly archive JSON when triggered.
  - [x] Run **Restore Now** and confirm restore path works without truncation/errors.
  - [x] Capture serial/web diagnostics for pass/fail evidence.
- [ ] **F-16: Validate against operational PR1400 NAS FTPS server**
  - [ ] Manually configure NAS FTPS service, account permissions, and target path for TankAlarm.
  - [ ] Enter NAS FTPS settings in Server UI (host, port, user, FTPS enabled, trust settings).
  - [ ] Execute backup and restore validation on NAS, confirming folder creation and file presence match Pyftpdlib results.
  - [ ] Confirm history/archive data writes correctly on NAS and remains readable for restore/inspection.
  - [ ] Record final go-live status and any NAS-specific deviations.

### Other Future Enhancements

- [ ] **Pump Off Control Implementation** — Review and implement pump-off control options per PUMP_OFF_CONTROL_OPTIONS_03202026.md.
- [ ] **Modularization** — Break monolithic `.ino` files into modular compilation units. Blocked by Arduino IDE constraints. Consider PlatformIO migration.
- [ ] **Power State Machine Test Automation** — Execute the 7 documented test scenarios (POWER_STATE_TEST_COVERAGE.md). Currently test procedures exist, but execution status is unknown.
- [ ] **Pre-LVD Emergency Save/Sync Path (Client)** — After hardware validation confirms baseline behavior, add an optional pre-LVD path that triggers one-time state save + telemetry sync when battery/load indicators show imminent disconnect risk. Keep this deferred until code-hardware validation is complete.
- [ ] **The Notecard's session length, on a real Notecard (S)(V)** Built by Blues' documentation alone (PR #387, 2026-12-30, in no release yet; `TankAlarm_NotecardSession.h`). A Notecard that was given a WiFi network uses it first and falls back to cellular when WiFi fails once. The server and the viewer keep one session with Notehub open, and up to v2.8.0 it had no time limit, so the Notecard stayed on cellular: it tries WiFi again only when it connects anew. Seen at the Tulsa server on 2026-12-30: the network was away for three minutes from 12:15 AM, and the Notecard was still on cellular at 6:49 AM. Now a Notecard that uses WiFi gets a session length of 240 minutes (`hub.set` with `duration`), so that the session ends by itself and the next one tries WiFi first; one that uses cellular alone is left as it is, as each new cellular session costs about 4 KB. The host tests (`tests/host/notecard_session`) run on a stand-in for the Notecard. At the first install on a server whose Notecard uses WiFi, look for:
  - (1) The line on the serial port and the Serial Monitor page after the start: `Notecard uses WiFi: its sessions now end after 240 minutes, ...`. If it says `Notecard has no WiFi network set up by name and is not on WiFi now` instead, the Notecard names no network to `card.wifi` (Blues keeps networks given as a list, by `text` or Notehub's `_wifi`, apart from one given by name, and does not say what `card.wifi` then answers) and was on cellular at that moment, or still connecting: if it is on cellular, switch the supply of server and expansion off and on, and the first line has to follow within five minutes of the Notecard being on WiFi. If it does not follow, `card.status` says something else on WiFi than the code reads (`connected` and `wifi` true, and no `cell`, as an answer on Blues' forum has it and no Notecard has shown here): its answer, asked from Blues' in-browser terminal, says what, and `{"req":"hub.set","duration":240}` from the same terminal gives that Notecard its length meanwhile.
  - (2) The same line after the next start, now without `now` (`its sessions end after 240 minutes`): the Notecard names its length to `hub.get`. With `now` again, it does not, and the length is given anew at every start, which changes nothing else.
  - (3) Whether the length counts for the session that is open when it is given, or only from the next one. Blues does not say. In Notehub the session that was open at the install then ends four hours after its own start, or runs on until something else ends it; if it runs on, one power cycle after the install starts the first session with a length.
  - (4) In Notehub, a new session of that Notecard every four hours from then on, and after an outage of the WiFi (the router's supply pulled for some minutes will do) a cellular session of four hours at the most, with a WiFi session after it.
  - (5) What the six session ends a day show in Notehub's lists, and whether a note that arrives while one session ends and the next begins waits longer than the few seconds of the change.
  - Beside it: `hub.set`'s `sync`, which both sketches send with `mode` `continuous`, is deprecated from Notecard firmware v11.5.1 on in favour of `mode` `live` (Blues' API reference, read 2026-12-30). Left as it is: on older Notecard firmware `sync` is the only way.
- [~] **The SunSaver's own log, on a real charger (S)(C)** Built in v2.5.0 by Morningstar's document alone (`TankAlarm_ChargerLog.h`). On the site page, hold the words of a few days under **Charger Log** against the daily reports of the same days: the last four figures stand at bytes 18, 20, 22 and 24 by the document's C structure, and at 18 to 21 by its table. If the figures are right, take the sentence that nobody has checked them out of the page and of the READMEs; if not, `chargerlog::dayOf()` on the server is the one place to change. Look too whether the log outlives a time in which the charger has no power.
  - **First real log: the Silas site, 2026-12-28 (client v2.7.1). PR #383, v2.8.0**: 31 records came, 35 minutes after the client's start. The hours of a record are in other bytes than the code had taken from the document: the controller keeps each figure's lowest byte first, so the hours are the first register as it is read, and the day's alarms begin in the upper half of the second. A server up to v2.7.1 reads the hours 256 times too high. It so gives no day of a real charger a date, has no line from the log for the daily email, and named a fault that was none on 23 of the 31 days. `chargerlog::hoursOf()` and the new `alarmsOf()` read both as the log has them. Beside it: the two unnamed bits that this log has in its alarms (below) no longer take a day's named faults away, the daily email's line leaves the amp hours out of LOAD out where the log has none, and the site page says which two columns that log did not confirm. The client's side needed no change, and that log is a test now (`testRealLog` in `tests/host/charger_log`). Seen beside it: the battery's highest voltage of December 27 is the same in the log and in the client's daily report (12.49 V); the hourmeter has its high word first, as the document's table has it and not its example; the records from before the battery was changed on December 17 were still there; that afternoon the log had 31 records, and none at the place after the newest.
  - **The day after (2026-12-29, 2:00 AM)**: the record of December 28 came alone, in a note before the daily report, from the place that had been empty, and the server took it. It has no bit in its alarms, the first such day (LOAD was on throughout), 15.7 Ah into the battery, 0.0 out of LOAD and 20.0 V from the panel at most. The 31 records before it had 20.8 Ah in all, 17.5 of them on December 27.
  - **Still open after it**: (1) the last four figures: the one that is read as minutes in absorption had up to 9 on days on which nothing went into the battery, and no day with a real absorption or float stage has been seen. (2) The amp hours out of LOAD are 0.0 on all 31 days, also on those on which the client ran from LOAD (under 0.1 A). The charger's running count says the same: it had not moved after 11 hours in which the client drew some 0.07 A (`chg.ao` in the daily report of December 29). (3) Bits 18 and 19 of a day's alarms, which the document only calls "Alarm 19" and "Alarm 20": bit 19 was set on each day with LOAD off for a low battery, bit 18 on the first day of the new battery. `dayOf()` now passes over these two, so the fault beside them on three of those days is named ("current reading off"); what they mean is not known. The client's live alarm words are still not taken when they have such a bit (`charger::keepKnown()`): whether the controller sets them there too has not been seen. (4) **Settled since, see the next entry.** What the log says of the voltage scale, which is not changed here: the battery's lowest voltage of December 25, in whose evening LOAD went off, and of the 26th is the same raw figure, 3767, which is 11.11 V on the scale that the client reads with (96.667 V) and one count under 11.50 V, the charger's factory cut-off, on the document's (100 V). The first reading after LOAD came back on December 27 was 12.16 V, which is 12.58 V on the document's scale, where the factory's reconnect is 12.60 V. And the daily report of December 29 has the cut-off that the charger goes by (`chg.lvd`) at 11.12 V, which is 11.50 V on the document's scale. All three speak for the document's scale, by which every voltage of the charger is shown 3.3% too low. Changing it moves each of them, and the limits that were set by them: for the owner to decide. (5) **Seen since, and changed: see the entry after the next.** The place for the next record, which the log did not have in the afternoon of December 28: the day's record came into it at dusk, and the passes of the night after found a record at every place.
  - **The voltage scale (PR #384, 2026-12-29, v2.8.0)**: the owner decided on December 29, 2026 to read the charger's voltages on the document's scale, with the limits gone through (C-P02 has what changed). The voltages in the entries above are as they were read then, 3.3% under the battery's: the 12.49 V of December 27 are 12.92 V. The server makes a day's figures of the log's records each time (`chargerlog::dayOf()`), so the days from before the update read right on the page and in the daily email's line once the server has the new scale. `testRealLog` holds that log's days on it: the three days without a daily report had the battery between 11.47 and 12.92 V, and the lowest of all is 5.93 V, on the last day of the old battery.
  - **The place that the charger empties (PR #386, 2026-12-30, after v2.8.0)**: at dusk of December 29 the controller wrote the day's record into place 18, over the oldest one, and place 19, with the oldest but one (November 28), read as empty from then on. The client (v2.8.0; every one since v2.5.0 does the same) took that for a log that was cleared and sent all that was left of it by itself at 6:19 PM: 31 records, 1,583 bytes, `"all":1,"n":4294443007`. The server took it, and the 2:00 AM report of December 30 had no note of the log before it. So this controller empties the place after the one that it writes: after places 16 and 18, not after 17, as if it kept two places together and emptied both to write the first. That is a reading of three dusks and is in no document. If it holds, a client up to v2.8.0 sends the whole log after every second dusk, about 1.4 KB more than the day's record alone, which is some 3% of a quiet day's cellular data on average, with no session of its own. **Changed, in the client alone:** a pass through the log settles what it owes when it is over (`chargerlog::Reader::end()`), and owes nothing where the controller itself let the oldest record go (`gaveWay()`): the pass came to every place, found one place empty whose record it held, that record was older than every one it holds now, and the newest of those stands at the place before. The pass also has to show that the log is still this controller's (`anewUpTo()`): what was taken anew are the newest days alone, one after the other in their places up to the place before the empty one, and at least one record is as it was. Besides those days, only the two records that every pass reads whole can be anew: each can have had its last figures since, also the older of them by itself. And "anew" counts from the last pass that came to every place (`State::fresh`): a pass that is given up on the way, or that the controller ends early, has a part of another controller's log and the pass after it the rest. The hours alone do not show that. The client is told of another controller only where it starts again or its solar settings change, and one that is put in while the client runs on, has run for more hours and has its newest record before an empty place has only records that are newer than the one which the client held from that place. While the server still has a day that gave way (`State::kept`: until the client takes a record at its place, which is where the controller's next day goes, or sends a note with all of the log), a pass owes all of the log where it has anything anew but the last figures of the two records that it reads whole. A note with all of the log that goes out inside a pass tells of the places that the pass found empty until then, so a place found empty after it is not forgiven (`State::goneTold`). The day's record then goes with the daily report, as on other days. Every other loss is a cleared log as before, and all that is left goes out once: two places or more, a place that did not hold the oldest record, one that does not follow the newest (a log that is not full), and a pass that did not come to every place (given up for silence, or ended by the controller before the last place). The server needs no change: it keeps the day that gave way until the next day's record comes, which is written to that place, and has the charger's days besides. `tests/host/charger_log` has those two days of Silas (`testOldestGivesWay`: the note of the night between them as it came, and the places of the one that the client then sent by itself; the record of December 29 is made up but for its hours), controllers that empty the place after every one and after every second one that they write, for ten weeks each and among the sites of the months' runs on both sides, and what is still a cleared log; `tests/host/charger_watch` has what the client sketch sends. The released reader fails the same tests: it owes all of the log, the places of that note (`"n":4294443007`). Another controller in this one's place is in `testAnotherController`, at the reader, and in `testLogOfAnotherCharger`, at the client sketch: with and without a note inside the pass, after a day gave way, with the kept place or another one empty, with a full log, put in inside a pass, before a pass that is given up or ended early, and 6,000 of any kind at any moment, one pass in four given up on the way, each held against what the server then has. **Reviewed in Copilot's place** (its allowance for December 2026 was used up; commits 0490e55b, b6cd0678 and the one after them had no automatic review): twice at medium before the pull request, once at high on the reader alone, and once at medium on the rule's second text. The high pass found the other controller (the rule's first text went by the hours alone: with a note inside that pass the server kept the old controller's record at the empty place, where v2.8.0 owed all), the note with all of the log inside a pass, and (f) below. The last pass found the pass that is given up on the way (the second text counted "anew" pass by pass, and the pass after such a one took the rest of another controller's log for new days) and the later figures in the older of the two newest records alone, which sent all of the log while a day was kept. Two of the mistakes planted after that were caught by no test: they changed up to which place the pass of a kept day looked for new days, which no log that a controller writes can show, as its next day goes to the kept place. So that rule asks for less now, as above. **Still open:** (a) Nobody has read Notehub since the morning of December 30. If the reading holds, the 2:00 AM report of December 31 has a note with one record before it (`"n":524288`, place 19), and a client still on v2.8.0 sends all of the log after the dusk of that day, without place 21. (b) Where the controller writes its record while a pass is between the two places, that pass has the oldest record of all still at the place before and the next place empty: all of the log goes out, once, and the new record with the next daily report. The pass looks at the two places within a second as a rule, and a poll interval apart where a poll's reads end between them. (c) On a line that loses notes the server asks for all of the log as before, whenever a part did not come. (d) A pass says what it owes when it is over, and no longer at the place where it finds a record gone. A daily report that falls into a pass so has what is new alone, and the whole log follows at the pass's end, where up to v2.8.0 it went with that report and, if the pass found more gone after it, again at the end. And a pass that stands still, as the charger answers no poll, tells of a cleared log only once it has gone on to its end, where up to v2.8.0 the next daily report told of it. (e) One other controller's log is still not told from this one's: it has run for more hours, and is put in while a pass is under way, right after the pass read the place that follows its newest record and that it has empty. The pass after it then takes its newest days anew, one after the other up to that place, and finds the place empty, as after a day that gave way. The server keeps the first controller's record of that place until the other writes its next day, which goes there: fewer than one in fifty of those that the test puts in inside a pass that goes on to its end (the test holds that bound), and every one is right a day later. A cure would know the controller itself, by its serial number or by an hourmeter that does not go on as the client's clock does, and begin anew; neither is read for that today. At Silas the client runs from the controller's LOAD output and starts again with any other one. (f) Before this change too: where the controller ends the log before its last place (`refused()`), the pass keeps what it held of the places that it did not come to, and every later note with all of the log has those records. v2.8.0 does the same; no controller was seen to do it. (g) While the server has a day that gave way, a record that a pass takes anew at another place than the kept one, but for the last figures of the two that it reads whole, sends all of the log, once. No controller is known to write such a one: the Silas controller writes a day's record once, at dusk, as far as its notes show. The days of a time without a pass do it where they go across the end of the log and a pass that is given up has the later ones alone (in `testAnotherController`).
- [ ] **What the SunSaver's log could still be used for** (from the plan of December 23, 2026; none of it is begun): a warning when less goes into the battery than out of LOAD for days on end, once a few weeks of real days are in; the charge state by the half hour beside the panel's profile, once register `0x0011` is proven; days without charge counted by the client itself, if a text at its start is wanted.

---

## Deferred / Dropped Items

| Item | Reason | Source |
|------|--------|--------|
| 3.2.2 Current Loop Caching | DROPPED — No current need | FUTURE_3.2.2 |
| 3.3.1 I2C Mutex Guard | DROPPED — Dual-core not planned | FUTURE_3.3.1 |
| 3.3.2 Address Conflict Detection | DROPPED — Superseded by 3.2.5 | FUTURE_3.3.2 |
| 3.3.4 Flash-Backed I2C Log | DROPPED — Superseded by 3.2.4 | FUTURE_3.3.4 |
| Notecard Templates | DEFERRED — Schemas still evolving | FUTURE_OPTIMIZATION_TEMPLATES |
| Integration Test Suite | DEFERRED to v2.0 — 16-40 hrs | FUTURE_3.3.6 |
| Monolithic file refactor | DEFERRED — Arduino IDE constraint | MODULARIZATION_DESIGN_NOTE |

---

## Completed Items (Archive)

Items moved here after implementation. Include version number and date.

### Completed in v1.6.13 (April 23, 2026)
- [x] **I-24:** `applyConfigUpdate()` now parses `doc["solarCharger"]` and re-inits the `SolarManager` when `enabled`/`slaveId`/`baudRate`/`timeoutMs` change. Same bug class as the v1.6.12 `batteryConfig` regression — server-pushed solar charger settings now actually take effect at runtime (Client)
- [x] **I-25:** `saveConfigToFlash()` now serializes the `vinMonitor` block (was previously loaded and applied but never written back to flash) (Client)
- [x] **I-26:** `saveConfigToFlash()` now serializes the `solarOnlyConfig` block (same gap as I-25; broke offline-only deployments) (Client)
- [x] **m-8:** `SolarManager::checkAlerts()` now surfaces `COMM_FAILURE` (or `NONE` if opted out) before any voltage/temp/fault branch when `communicationOk` is false. Stops stale `battery_critical`/`battery_low` alerts from firing on the last cached voltage after the Modbus link drops (Common/Solar)

### Completed in v1.6.12 (April 23, 2026)
- [x] **BUG (Critical):** `applyConfigUpdate()` ignored the `batteryConfig` block — server-pushed chemistry/nominal-voltage changes were silently dropped, then `saveConfigToFlash()` overwrote flash with the stale in-memory value, so reboots did not recover. Parser added; mirrors `loadConfigFromFlash()` (Client)
- [x] **BUG (Medium):** Chemistry-mismatch message buffer `chemMsg[96]` truncated the worst-case lithium MISMATCH warning (~124 chars). Bumped to 160 (Client)
- [x] **Cleanup:** Dropped redundant `batteryTypeName` field from `saveConfigToFlash()` (loader uses int enum) (Client)

### Completed in v1.6.11 (April 23, 2026)
- [x] **REGRESSION FIX:** `saveConfigToFlash()` was still emitting the legacy `batteryMonitor` JSON block after the v1.6.9 cleanup removed the loader. Now writes `batteryConfig` (enabled/batteryType/nominalVoltage) matching the server schema, so chemistry/voltage selections survive reboot (Client)

### Completed in v1.6.10 (April 22, 2026)
- [x] **Tightened lithium chemistry verification:** A default Sealed-DIP SunSaver under a "LiFePO4" UI selection now flags MISMATCH instead of passing. `verifyChemistry()` lithium ranges narrowed; active V_eq with a lithium selection escalates to DANGER (Common/Solar)

### Completed in v1.6.9 (April 22, 2026)
- [x] **SunSaver chemistry cross-check:** Best-effort 4-register burst at `SS_REG_V_REG`/`V_FLOAT`/`V_EQ` reads SunSaver active setpoints over Modbus. New `SolarManager::verifyChemistry()` warns when the configured battery chemistry doesn't match the SunSaver DIP-derived setpoints. One-shot serial log on first valid poll. Plausibility-gated (8..32V) so absent/garbled reads safe-fail (Common/Solar, Client)
- [x] **Back-compat removal (decoupled battery):** `BatteryType` enum renumbered to chemistry-only (NONE=0, AGM=1, FLOODED=2, GEL=3, SLA=4, LIFEPO4=5, LI_ION=6, LIPO=7, CUSTOM=8). Legacy `LEAD_ACID_12V`/`LIFEPO4_12V` aliases removed. `derivePowerSource()` JS helper removed from server. Server `loadConfig()` `revMap` and client loader updated; no legacy fallback (Common/Battery, Server, Client)
- [x] **Caveat documented:** SunSaver Modbus does NOT expose chemistry presets remotely — DIP switch only handles lead-acid, lithium MUST be loaded via MSView (USB MeterBus) custom EEPROM profile. `validatePowerCombination()` warns on Modbus-MPPT + lithium combo with explicit MSView instruction (Server)
- [x] **Setpoint registers (BENCH-UNVERIFIED):** `SS_REG_V_REG=0x0033`, `SS_REG_V_FLOAT=0x0035`, `SS_REG_V_EQ=0x0036` — addresses still need bench confirmation against a real SunSaver before relying on the verification path in production (Common/Solar)

### Completed in v1.6.8 (April 22, 2026)
- [x] **Decouple battery chemistry from power source UI:** Replaced single combined dropdown with 4 decoupled controls (power source, battery chemistry, nominal pack voltage, monitoring enable). New `batteryConfig` JSON block; `initBatteryConfig(BatteryConfig*, BatteryType, uint8_t nominalVoltage=0)` scales 12V baselines by `nominalVoltage/12`. `BatteryConfig.nominalVoltage` is `uint8_t` (0 sentinel for LiPo, else 12 or 24). New `batteryIsLeadAcid()`, `batterySupportsEqualize()` (FLOODED only), `batteryTypeLabel()` helpers (Common/Battery, Server, Client)

### Completed in v1.6.7 (April 21, 2026)
- [x] **30-minute service window after boot:** Client honors a service-mode window after boot for installers (Client)

### Completed in v1.6.1 Implementation Review Fixes (April 8, 2026)
- [x] **CRITICAL:** `relay_timeout` re-activation loop — `sendAlarm()` now excludes `relay_timeout` from `isAlarm`, preventing infinite timeout→activate→timeout cycle (Client)
- [x] **HIGH:** Server clears alarm state on `relay_timeout` — separated into own branch that preserves `alarmActive` and does not call `clearAlarmEvent()` (Server)
- [x] **MEDIUM:** Ownerless manual relay duration ignored — `checkRelayMomentaryTimeout()` now handles `RELAY_SRC_MANUAL` relays with `customDurationSec` even without an owning monitor (Client)
- [x] **MEDIUM:** Duplicate `setRelayState()` in `processRelayCommand()` — removed bare GPIO call; unified helpers already call it internally (Client)
- [x] **LOW:** Unused `b64Buf` in DFU — removed allocation, null-check, and all `free(b64Buf)` calls (Common/TankAlarm_DFU.h)
- [x] **LOW:** Missing DFU decoded length bounds check — added abort if `decoded > thisChunk || decoded > remaining` (Common/TankAlarm_DFU.h)
- [x] **LOW:** `clearAllRelayAlarms()` stale `gRelayRuntime[]` — fallback loop now checks `.active` and zeros runtime struct (Client)
- [x] **FALSE POSITIVE:** DFU CRC padding mismatch (Gemini claim) — verified readback uses `firmwareLength`, not page-aligned size; no fix needed
- [x] **DESIGN DECISION:** Relay overlap validation warn-only — preserved; `findMonitorForRelay()` uses first-match
- [x] **DEFERRED:** DFU erase-before-download — known Phase 2 limitation, deferred to A/B partitioning

### Completed in v1.6.0 Implementation (April 8, 2026)
- [x] **PR-1:** Relay Runtime + Safety Timeout — `RelayRuntime` struct, `gRelayRuntime[]`, `relayMaxOnSeconds` config field, helper functions (Client)
- [x] **PR-2:** Debounce Split — separate high/low debounce counters per monitor (Client)
- [x] **PR-4:** DFU CRC Verification — running download CRC + flash readback CRC comparison (Common/TankAlarm_DFU.h)
- [x] **PR-6:** Documentation — V1.6.0 release notes, CONFIG_SCHEMA_VERSION bump to 2

### Completed in Code Review Implementation (April 2, 2026)
- [x] **CRITICAL-1:** Session token PRNG → STM32 hardware RNG with LCG fallback (Server)
- [x] **CRITICAL-2:** Relay actuation decoupled from rate limiting — relays activate even when SMS is rate-limited (Client)
- [x] **CRITICAL-3:** UNTIL_CLEAR relay clearing — fixed comparison that always evaluated false (Client)
- [x] **HIGH-2:** Security headers (`X-Content-Type-Options: nosniff`, `X-Frame-Options: DENY`) on all HTTP responses (Server)
- [x] **HIGH-6:** PIN digit-only validation added to first-login path (Server)
- [x] **HIGH-7 / I-7:** SMS dispatch requires both client intent AND server policy (Server)
- [x] **HIGH-8:** Unload event payload now includes `sms`/`email` notification flags (Client)
- [x] **MED-12:** Rate limit per-monitor timestamp committed only after both per-monitor and global checks pass (Client)
- [x] **MED-15:** Relay state restored on recovery from CRITICAL_HIBERNATE (Client)
- [x] **MED-17:** Hot-tier analytics (MoM + YoY) now filter snapshots by target month/year via `gmtime()` (Server)

### Completed in Code Review Pass (June 9, 2026)
- [x] **C-6:** Viewer DFU — `dfu.status` → `card.dfu` with `name:"stm32"` (Viewer)
- [x] **C-2:** SMS rate limit — fails closed (deny) when no time sync (Server)
- [x] **C-3:** Daily email time label — added "(UTC)" indicator (Server)
- [x] **C-1:** Stuck sensor detection — default changed to disabled/opt-in (Client)
- [x] **C-4:** Ethernet retry — `delay()` → `safeSleep()` for watchdog safety (Viewer)
- [x] **H4:** Archive manifest — atomic write-to-temp-then-rename (Server)
- [x] **I-10:** Delete-before-parse — two-step get-then-delete in all 3 components
- [x] **I-3:** Schema version — `_sv` field check added to Viewer summary handler
- [x] **I-9:** Viewer cadence — `refreshSeconds` clamped 3600–86400, `baseHour` clamped 0–23
- [x] **I-4:** Solar poll — return semantics documented; `isCommunicationOk()` for failure state
- [x] **I-5:** Current-loop stale data — reclassified as by-design (stuck detection is backstop)
- [x] **m-6:** Negative level clamping — all fallback paths now clamp to ≥ 0.0f (Server)
- [x] **m-7:** Archive manifest — merged with H4 atomic write fix (Server)
- [x] **M-2:** Sensor recovery rate limiting — now goes through `checkAlarmRateLimit()` (Client)
- [x] **M-3:** Sensor recovery debounce — requires 3 consecutive good readings (Client)
- [x] **M-6:** Power threshold validation — hysteresis cross-check added (Client)
- [x] **A7:** Viewer summary constants — centralized in TankAlarm_Common.h; Server/Viewer deduplicated

### Completed in v1.1.8 (March 16, 2026)
- [x] Save all dirty data before DFU/reboot
- [x] Deduplicate daily summaries on reboot
- [x] Persist SMS rate-limit state across power cycles
- [x] Expand FTP backup to 9 files
- [x] Warm tier fallback in FTP monthly archives
- [x] Wire `ftpSyncHour` into maintenance check
- [x] 3-layer stale sensor auto-pruning
- [x] FTP archival system with API + UI

### Completed in v1.1.7 (March 15, 2026)
- [x] Sensor-centric naming refactor (`tankNumber` → `sensorIndex`)
- [x] `userNumber` field added
- [x] Backward-compatibility dual-key JSON removed
- [x] `saveConfigToFlash()` serialization fix
- [x] `serializeConfig()` correct `sensorIndex` emission

### Completed in v1.1.6 (March 13, 2026)
- [x] **S-1:** Remove PIN from browser localStorage
- [x] **S-2:** Remove session tokens from URL query strings (header-based auth)
- [x] **S-3:** Require PIN enrollment on fresh install
- [x] **C-1:** Relay command target-UID verification
- [x] Single-session login with server-generated tokens + constant-time comparison
- [x] **S-4:** Config dispatch/cache buffer partial fix
- [x] DFU auto-recovery
- [x] Tank registry deduplication
- [x] Per-monitor stuck sensor detection (configurable toggle)
- [x] Notefile schema versioning (`_sv` field)
- [x] Boot-time `.tmp` orphan cleanup
- [x] Viewer metadata enrichment + deterministic MAC + Ethernet retry
- [x] 5s relay command cooldown
- [x] I2C sensor recovery max attempts cap
- [x] Solar sunset state persistence

### Completed in v1.1.5 (March 10, 2026)
- [x] Measurement unit & object type metadata in payloads
- [x] Orphaned tank record pruning
- [x] Auto-DFU re-enabled in client main loop
- [x] External antenna documentation

### Verified Fixed (March 24, 2026 audit)
- [x] **C-5:** UNTIL_CLEAR relay clear logic (Client)
- [x] **I-2:** Viewer summary fetch bootstrap deadlock (Viewer)
- [x] **I-7:** Server SMS override — confirmed as intentional design choice
- [x] **I-8:** Sensor metadata (`ot`, `mu`, `st`) now in alarm payloads (Client)
- [x] **I2C Bus Recovery:** `tankalarm_recoverI2CBus()` in shared TankAlarm_I2C.h
- [x] **V-1:** Tank array bounds check (Viewer)
- [x] **DEFAULT_PRODUCT_UID:** ClientConfig.h conditional include fix
- [x] **Config ACK Routing:** Separate `config_ack.qo`/`.qi` pair centralized
- [x] **M-7:** Sensor-recovered alarms now SMS-eligible (Server)
- [x] **M-8:** Calibration singular matrix with fallback — acceptable
- [x] **Config Buffer:** Dispatch/cache buffer sizes aligned (Server)
- [x] **respondHtml():** Now streaming with `sendStringRange()` (Server)
- [x] **H4 (partial):** Core save functions use atomic writes; archive manifest still non-atomic
- [x] Common Header — **A1:** CONFIG_ACK files centralized
- [x] Common Header — **A2:** MAX_RELAYS centralized
- [x] Common Header — **A3:** CLIENT_SERIAL_BUFFER_SIZE centralized
- [x] Common Header — **A4:** DFU_CHECK_INTERVAL_MS centralized
- [x] Common Header — **E1:** Dead #ifndef redefinitions removed

### Verified Fixed (April 9, 2026 audit)
- [x] **m-10:** VinVoltage now renders in the dashboard/site-config UI (Server)

### Completed (FUTURE work items)
- [x] **3.1.1** — Notecard `begin()` Idempotency Audit
- [x] **3.1.2** — Extract I2C Operations to Shared Header (TankAlarm_I2C.h)
- [x] **3.1.3** — Server/Viewer I2C Hardening
- [x] **3.2.3** — Notecard Health Check Backoff
- [x] **3.2.4** — I2C Recovery Event Logging
- [x] **3.2.5** — Startup Scan in Health Telemetry

---

## Review Sources

This TODO was compiled from the following documents, sorted by date:

| Date | Document | Type |
|------|----------|------|
| 2026-09-24 | CODE_REVIEW_09242026_COPILOT_REVIEWS_RESPONSE_CLAUDE.md | Verdicts and actions for the three Copilot reviews below; owner decisions, release gates, open bench items |
| 2026-09-24 | CODE_REVIEW_09242026_PRS_318_321_COPILOT.md | Copilot review of PRs #318-#326 (R01-R15) |
| 2026-09-24 | CODE_REVIEW_09242026_PRS_322_326_COPILOT.md | Copilot review of open PRs #322-#326 (CR-1 to CR-10) |
| 2026-09-24 | CODE_REVIEW_09242026_PRS_318_321_HISTORY_COPILOT.md | Copilot review of PRs #318-#321 and history edge cases (R1-R4); restored from `a1a2c16` |
| 2026-09-23 | CODE_REVIEW_09232026_PRS_318_321_CLAUDE.md | PRs #318-#321 (v2.2.16): history, alarm debounce, duplicate emails, times to the minute; verification, review rounds, residuals |
| 2026-09-15 | CODE_REVIEW_09152026_WEBSITE_PRS_314_317_CLAUDE.md | Website PRs #314-#317: changes, verification, Copilot rounds, residuals |
| 2026-09-09 | CODE_REVIEW_09092026_MASTER_REPOSITORY_REVIEW.md | Consolidated master review of the four 2026-09-08 reviews; tracked above |
| 2026-09-08 | CODE_REVIEW_09082026_REPOSITORY_FULL_REVIEW.md | Full repository review |
| 2026-09-08 | CODE_REVIEW_09082026_REPOSITORY_INDEPENDENT_COPILOT.md | Independent repository review (Copilot) |
| 2026-09-08 | CODE_REVIEW_09082026_REPOSITORY_REVIEW_CLAUDE.md | Full repository review, multi-agent verified (163 findings, prior-item status) |
| 2026-09-08 | CODE_REVIEW_09082026_REPOSITORY_REVIEW_COPILOT.md | Full repository review (Copilot) |
| 2026-08-18 | FEATURE_PLAN_08182026_REMINDER_SNOOZE.md | Feature plan |
| 2026-07-21 | CODE_REVIEW_07212026_SERVER_FULL_REVIEW.md | Full server review at v2.2.12 (S-1 to S-17) |
| 2026-07-21 | CODE_REVIEW_07212026_SERVER_FULL_REVIEW_ADDENDUM_COPILOT.md | Copilot assessment of the full server review |
| 2026-07-21 | CODE_REVIEW_07212026_SERVER_INDEPENDENT_COPILOT.md | Independent server review at v2.2.12 (Copilot, IR-1 to IR-15) |
| 2026-07-20 | CODE_REVIEW_07202026_ISSUE_313_SERVER_WEBPAGE_BUGS.md | Server webpage bugs (issue #313) |
| 2026-07-08 | EMAIL_DELIVERY_OPTIONS_07082026.md | Email delivery options |
| 2026-07-06 | CODE_REVIEW_07062026_SMS_PIPELINE_END_TO_END.md | SMS pipeline end-to-end review |
| 2026-07-02 | CODE_REVIEW_07022026_POST_CONFIG_DIAG_BURST_AND_CONFIG_LOSS.md | Post-config diagnostics and config loss |
| 2026-07-02 | CODE_REVIEW_07022026_RS485_SUNSAVER_MRC1_LINK_INVESTIGATION.md | RS-485 / SunSaver MPPT |
| 2026-07-01 | CODE_REVIEW_07012026_CURRENT_LOOP_NO_SHUNT_MEASUREMENT_ARCHITECTURE.md | Current-loop sensor |
| 2026-07-01 | CODE_REVIEW_07012026_DAC_LOOP_POWER_INTEGRATION_PLAN.md | Review |
| 2026-07-01 | CODE_REVIEW_07012026_MOSFET_GATING_FAILURE_AND_SOFT_RAMP_PROOF.md | Review |
| 2026-06-30 | CODE_REVIEW_06302026_BENCH_TESTS_AND_STUCK_MA_PROOF.md | Bench tests |
| 2026-06-30 | CODE_REVIEW_06302026_CURRENT_LOOP_STUCK_MA_ROOT_CAUSE.md | Current-loop sensor |
| 2026-06-29 | CODE_REVIEW_06292026_CLIENT_TELEMETRY.md | Client telemetry review |
| 2026-06-29 | FTPSCLIENTOPTA_UPSTREAM_CHANGES_06292026.md | FTPSclientOPTA upstream changes |
| 2026-06-26 | CODE_REVIEW_06262026_CURRENT_LOOP_SIMPLIFICATION.md | Current-loop sensor |
| 2026-06-26 | CODE_REVIEW_06262026_DIAGNOSTICS_OPTAVIEW_AND_PRODUCTION_RESTORE.md | Diagnostics |
| 2026-06-25 | CODE_REVIEW_06252026_BATTERY_VOLTAGE_SAMPLING.md | Battery voltage sampling |
| 2026-06-25 | CODE_REVIEW_06252026_CURRENT_LOOP_SENSORS.md | Current-loop sensor |
| 2026-06-25 | CODE_REVIEW_06252026_POST_V2050_REMAINING_ISSUES.md | Post-v2.0.50 remaining issues |
| 2026-06-25 | CODE_REVIEW_06252026_RS485_SUNSAVER_COMMUNICATION.md | RS-485 / SunSaver MPPT |
| 2026-06-25 | CODE_REVIEW_06252026_RS485_TELEMETRY_FOLLOWUP.md | Review |
| 2026-06-24 | A0602_ADDRESSING_FINDINGS_AND_FIX_TEST_PLAN_06242026.md | A0602 expansion |
| 2026-06-24 | OPTA_A0602_USB_DIAGNOSTIC_PLAN_06242026.md | Diagnostics |
| 2026-06-24 | OPTA_I2C_BUS_SEPARATION_FEASIBILITY_06242026.md | I2C bus |
| 2026-06-24 | USB_ONLY_OPTA_CLIENT_COMMANDS_06242026.md | USB-only client diagnostics |
| 2026-06-24 | USB_ONLY_OPTA_CLIENT_DIAGNOSTIC_TODO_06242026.md | Diagnostics |
| 2026-06-24 | USB_ONLY_OPTA_CLIENT_RUN_LOG_06242026.md | USB-only client diagnostics |
| 2026-06-23 | CODE_REVIEW_06232026_FIELD_DIAGNOSTICS.md | Field diagnostics |
| 2026-06-23 | CODE_REVIEW_06232026_FIELD_DIAGNOSTICSv2.md | Field diagnostics |
| 2026-06-23 | OPTA_AUX_I2C_CONTENTION_REVIEW_06232026.md | I2C bus |
| 2026-06-23 | REMAINING_PROBLEMS_AND_ATTEMPTS_06232026.md | Remaining problems log |
| 2026-06-22 | CODE_REVIEW_06222026_DEFERRED_ITEMS.md | Deferred items |
| 2026-06-22 | CODE_REVIEW_06222026_VOLTAGE_ALARM.md | Voltage alarm |
| 2026-06-21 | CODE_REVIEW_06212026_OTA_V1930_TO_V1931_FAILURE.md | OTA update failure analysis |
| 2026-06-18 | CODE_REVIEW_06182026_OTA_V1934_TO_V1935_SWAP_FAILURE.md | OTA update failure analysis |
| 2026-06-16 | CODE_REVIEW_06162026_OTA_SILENT_CHECK_FAILURE.md | OTA update failure analysis |
| 2026-06-15 | CODE_REVIEW_06152026_CURRENT_LOOP_MA_READING.md | Current-loop sensor |
| 2026-06-15 | CODE_REVIEW_06152026_OPTA_POST_DFU_ETHERNET.md | Review |
| 2026-06-15 | CODE_REVIEW_06152026_OTA_VS_USB_UPDATE_FAILURE.md | OTA update failure analysis |
| 2026-06-11 | MCUBOOT_SERVER_VIEWER_SUGGESTIONS_06112026.md | MCUboot |
| 2026-06-10 | MCUBOOT_QSPI_STORAGE_CONFLICT_06102026.md | MCUboot |
| 2026-06-09 | CODE_REVIEW_06092026_ODFU_CLIENT_HANDSHAKE_COPILOT.md | ODFU / bootloader |
| 2026-06-09 | CODE_REVIEW_06092026_UPDATE_SYSTEM_v1.9.0_COPILOT.md | Update system review |
| 2026-06-09 | CODE_REVIEW_06092026_UPDATE_SYSTEM_v1.9.0_COPILOT_FINAL.md | Update system review |
| 2026-06-09 | CODE_REVIEW_06092026_UPDATE_SYSTEM_v1.9.0_COPILOT_v2.md | Update system review |
| 2026-06-09 | CODE_REVIEW_06092026_UPDATE_SYSTEM_v1.9.0_PROPOSED_FIXES.md | Proposed fixes |
| 2026-06-09 | CODE_REVIEW_DFU_IAP_ANALYSIS_06092026.md | DFU IAP analysis |
| 2026-06-09 | CODE_REVIEW_DUAL_BANK_AB_IMPLEMENTATION_PLAN_06092026.md | Implementation plan |
| 2026-06-09 | CODE_REVIEW_ODFU_BRICK_PROOF_IMPLEMENTATION_PLAN_06092026.md | Implementation plan |
| 2026-06-08 | CODE_REVIEW_06082026_CLIENT_RS485_SUNSAVER_MPPT_IMPLEMENTATION_PLAN.md | Implementation plan |
| 2026-06-08 | CODE_REVIEW_06082026_CLIENT_RS485_SUNSAVER_MPPT_v1.7.2.md | RS-485 / SunSaver MPPT |
| 2026-06-08 | CODE_REVIEW_06082026_CLIENT_RS485_SUNSAVER_MPPT_v1.7.2_COPILOT_v1.1.md | RS-485 / SunSaver MPPT |
| 2026-06-08 | CODE_REVIEW_06082026_CLIENT_RS485_SUNSAVER_MPPT_v1.7.2_COPILOT_v1.2.md | RS-485 / SunSaver MPPT |
| 2026-06-07 | CODE_REVIEW_06072026_SERVER_CLIENT_WIRELESS_SENSOR_v1.7.2_COPILOT_v1.1.md | Wireless sensor review |
| 2026-06-07 | CODE_REVIEW_06072026_SERVER_CLIENT_WIRELESS_SENSOR_v1.7.2_COPILOT_v1.2.md | Wireless sensor review |
| 2026-06-07 | CODE_REVIEW_06072026_SERVER_CLIENT_WIRELESS_SENSOR_v1.7.2_COPILOT_v1.3.md | Wireless sensor review |
| 2026-06-04 | CODE_REVIEW_06042026_SERVER_CLIENT_WIRELESS_SENSOR_v1.7.2_COPILOT.md | Wireless sensor review |
| 2026-06-04 | CODE_REVIEW_06042026_v1.6.15_COPILOT.md | Review (Copilot) |
| 2026-06-03 | CODE_REVIEW_06032026_IMPLEMENTATION_PLAN.md | Implementation plan |
| 2026-06-03 | CODE_REVIEW_06032026_SERVER_CLIENT_WIRELESS_SENSOR_v1.0_COPILOT.md | Wireless sensor review |
| 2026-06-03 | CODE_REVIEW_06032026_SERVER_CLIENT_WIRELESS_SENSOR_v1.1_COPILOT.md | Wireless sensor review |
| 2026-06-03 | CODE_REVIEW_06032026_SERVER_CLIENT_v1.6.14_COPILOT.md | Review (Copilot) |
| 2026-06-03 | CODE_REVIEW_06032026_v1.6.14_COPILOT.md | Review (Copilot) |
| 2026-05-14 | CODE_REVIEW_IMPROVEMENTS_ANALYSIS_05142026.md | Improvements analysis |
| 2026-04-23 | v1.6.13 implementation pass (this conversation) | Closed I-24/I-25/I-26 (applyConfigUpdate solarCharger parser; vinMonitor+solarOnlyConfig flash save) and m-8 (stale solar alert ordering); both client+server compile clean |
| 2026-04-23 | v1.6.12 self-audit (this conversation) | Bug audit of v1.6.7–v1.6.11 SunSaver/battery work; shipped applyConfigUpdate batteryConfig parser, chemMsg buffer bump; logged I-24/I-25/I-26 applyConfigUpdate parity gaps |
| 2026-04-22 | v1.6.8–v1.6.10 SunSaver chemistry work | Decoupled battery UI, chemistry verification via Modbus setpoint readback, lithium MISMATCH detection, legacy enum aliases removed |
| 2026-04-21 | v1.6.7 service window | 30-min service-mode window after boot |
| 2026-04-15 | FTPS_LIBRARY_INTEGRATION_STUDY_04152026.md | ArduinoOPTA-FTPS library integration feasibility study; server-side FTPS migration tasks F-1 through F-13 |
| 2026-04-13 | FTPS planning note/checklist update | Narrowed the future secure-transport plan to Explicit TLS FTPS only; left Implicit TLS out of the current implementation scope |
| 2026-04-13 | Validated April 13 implementation pass | Implemented C-7, I-15 thru I-19, I-21, I-23, M-18 thru M-21, M-24 thru M-26, and FTP credential obfuscation at rest; revalidated M-27 as already fixed in API output; deferred secure FTP transport follow-up |
| 2026-04-13 | Live-code validation audit of April 13 review set | Accuracy check against current code. Dropped I-22, M-22, M-23 as unsupported; softened M-24 wording; added M-25 thru M-27 |
| 2026-04-13 | CODE_REVIEW_04132026_COMPREHENSIVE.md, LOGIC_REVIEW_04132026.md | Comprehensive code + logic review (Claude Opus 4.6). New: C-7, I-18 thru I-23, M-19 thru M-24, m-13, m-14 |
| 2026-04-13 | CODE_REVIEW_04132026_COPILOT.md, LOGIC_REVIEW_04132026_COPILOT.md | Targeted code + logic review update. New: I-15, I-16, I-17, M-18 |
| 2026-04-09 | CODE_REVIEW_04092026_COMPREHENSIVE.md, LOGIC_REVIEW_04092026.md | Full codebase code + logic review (Claude Opus 4.6). New: I-12 thru I-14, M-12 thru M-17, m-11, m-12 |
| 2026-04-09 | CODE_REVIEW_04092026_COPILOT.md, LOGIC_REVIEW_04092026_COPILOT.md | Code + logic review update (new findings I-11, M-11; verified m-10 fixed) |
| 2026-04-08 | FUTURE_WORK_04082026.md §12-13 | v1.6.0 implementation reviews (GPT-5.3-Codex, Gemini 3.1 Pro, GPT-5.4) + v1.6.1 fixes |
| 2026-04-02 | CODE_REVIEW_04022026_COMPREHENSIVE.md | Comprehensive review with peer cross-validation |
| 2026-04-02 | IMPLEMENTATION_PLAN_04022026.md | Implementation plan (11 of 16 findings implemented) |
| 2026-03-24 | LOGICREVIEW-20260324-* (9 files) | Logic review — multiple AI reviewers |
| 2026-03-24 | CODE_REVIEW_VIEWER_DECISION_LOGIC_03242026.md | Viewer decision logic review |
| 2026-03-21 | CODE_REVIEW_PUMP_OFF_CONTROL_03212026.md | Pump off control review |
| 2026-03-20 | PUMP_OFF_CONTROL_OPTIONS_03202026.md | Design options |
| 2026-03-16 | V1.1.8_RELEASE_NOTES.md | Release notes |
| 2026-03-15 | V1.1.7_RELEASE_NOTES.md | Release notes |
| 2026-03-13 | V1.1.6_RELEASE_NOTES.md | Release notes |
| 2026-03-12 | CODE_REVIEW_03122026_*.md (3 files) | Comprehensive code review |
| 2026-03-10 | V1.1.5_RELEASE_NOTES.md | Release notes |
| 2026-02-26 | NEXT_PRIORITIES_02262026.md | Priority roadmap |
| 2026-02-26 | CODE_REVIEW_RECOMMENDATIONS_02262026.md | Recommendations |
| 2026-02-26 | I2C_COMPREHENSIVE_ANALYSIS_02262026.md | I2C deep dive |
| 2026-02-26 | WATCHDOG_STARVATION_AUDIT_02262026.md | Watchdog audit |
| 2026-02-26 | BUGFIX_WATCHDOG_STARVATION_02262026.md | Watchdog bugfix |
| 2026-02-19 | COMMON_HEADER_AUDIT_02192026.md | Common header review |
| 2026-02-19 | CODE_REVIEW_02192026_COMPREHENSIVE*.md | Comprehensive review |
| 2026-02-20 | CODE_REVIEW_FIX_IMPLEMENTATION_02202026.md | Fix implementation tracking |
| 2026-02-06 | SECURITY_FIXES_02062026.md | Security hardening |
| Various | FUTURE_3.x.x_*.md (15 files) | Future work items |
| Various | H4_ATOMIC_WRITE_REFACTOR_RECOMMENDATION.md | Architecture recommendation |

---

## Maintenance Notes

- **Update frequency:** After every code review, logic review, or release commit.
- **Workflow:** When an item is completed, move it to the [Completed Items](#completed-items-archive) section with the version number and date. Do not delete items — archive them.
- **New findings:** Add new items under the appropriate severity section. Include source document, affected component(s), and a clear description of the issue and fix.
- **Priority reassessment:** Re-evaluate priorities after each release. Items may be promoted or demoted based on field experience.
