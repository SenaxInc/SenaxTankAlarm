# Notehub Routes Setup Guide — TankAlarm 112025

## Introduction

Welcome! In this tutorial you'll set up the **Notehub Routes** that allow your TankAlarm devices to talk to each other through the Blues cloud. By the end, your Clients, Server, and Viewer nodes will all be communicating reliably — no SSL certificates needed on your Opta hardware.

### What You'll Learn

- How Blues Notecard notefile routing works
- How to create the 6 Notehub Routes that power TankAlarm
- How to verify each route is working
- How to troubleshoot common issues

### What You'll Need

| Item | Notes |
|------|-------|
| Notehub account | Free at [notehub.io](https://notehub.io) |
| TankAlarm project | Already created in Notehub |
| Notehub Personal Access Token | Created from your profile menu → API Access (for route authentication) |
| All devices provisioned | Client, Server, and Viewer Notecards already connected to Notehub |

> **Time to complete:** ~30 minutes

---

## Background: How Blues Notecard Routing Works

Before we set up routes, let's understand the key rules of Blues Notecard communication:

### Notefile Naming Rules

| Extension | Direction | API | Example |
|-----------|-----------|-----|---------|
| `.qo` | **Outbound** (device → Notehub) | `note.add` | `telemetry.qo` |
| `.qi` | **Inbound** (Notehub → device) | `note.get` | `config.qi` |

**Critical rules:**
- `note.add` **only** accepts `.qo`, `.qos`, `.db`, `.dbs`, or `.dbx` as the `file` parameter
- `note.get` reads from `.qi`, `.qis`, `.db`, or `.dbx` files
- **Colons (`:`) are never allowed** in notefile names — they will cause firmware errors
- A device cannot directly write to another device's `.qi` file — that's what Routes are for!

### The Route Relay Pattern

Since devices can't write directly to each other, we use **Notehub Routes** as the relay:

```
┌─────────┐   note.add     ┌──────────┐   Route (HTTP)   ┌──────────┐   note.get
│  Client  │ ──────────────>│  Notehub │ ────────────────>│  Notehub │ ──────────>│  Server  │
│  Device  │  telemetry.qo  │  Cloud   │  Device API POST │  Cloud   │  telemetry.qi
└─────────┘                 └──────────┘                  └──────────┘
```

1. The **Client** calls `note.add` with `file: "telemetry.qo"`
2. The note syncs to **Notehub** cloud
3. A **Route** catches the event and uses the Notehub Device API to add a `.qi` note to the **Server** device
4. The **Server** calls `note.get` with `file: "telemetry.qi"` and reads the data

This is the "Route Relay" pattern — and it's the foundation of TankAlarm's communication.

---

## Architecture Overview

TankAlarm uses **6 routes** total. Every system needs #1 and #2, and one with a viewer #3. The others are optional:

| # | Route Name | Purpose | Trigger | Target |
|---|-----------|---------|---------|--------|
| 1 | **ClientToServerRelay** | Delivers client telemetry/alarms (and viewer requests) to server | 11 specific `.qo` notefiles | Server device `.qi` inbox |
| 2 | **ServerToClientRelay** | Delivers server commands to clients | `command.qo` from server device | Target client's `.qi` inbox |
| 3 | **ServerToViewerRelay** | Delivers viewer summary to viewer devices | `viewer_summary.qo` from server | Viewer device `.qi` inbox |
| 4 | **SMSRoute** | Sends SMS alerts | `sms.qo` from server device (one note per recipient) | Twilio, To = `[.body.to]` |
| 5 | **EmailRoute** | Sends email reports & alerts | `email.qo` from server device | General HTTP → email API (SendGrid) or Google Workspace Apps Script |
| 6 | **PowerToServerRelay** | Tells the server when a client loses its power, for an email to the admin | `_health.qo` of the clients | Server device `power.qi` |

### Notefile Flow Diagram

```
CLIENT DEVICE                    NOTEHUB                         SERVER DEVICE
─────────────                    ───────                         ─────────────
telemetry.qo  ──> Route #1 ──>  telemetry.qi  ──> note.get
alarm.qo      ──> Route #1 ──>  alarm.qi      ──> note.get
daily.qo      ──> Route #1 ──>  daily.qi      ──> note.get
unload.qo     ──> Route #1 ──>  unload.qi     ──> note.get
serial_log.qo ──> Route #1 ──>  serial_log.qi ──> note.get
serial_ack.qo ──> Route #1 ──>  serial_ack.qi ──> note.get
config_ack.qo ──> Route #1 ──>  config_ack.qi ──> note.get
location_response.qo ─> #1 ──>  location_response.qi ──> note.get
_health.qo    ──> Route #6 ──>  power.qi      ──> note.get   (written by the client's Notecard itself)
relay_forward.qo ──> #1 ──────> relay_forward.qi ──> handleRelayForward()
                                                        │
                                                        ▼
                                 command.qo    <── note.add (server re-issues)
                                     │               ▲
                                     │               │
                                     │         Also used directly for:
                                     │         config, relay,
                                     │         serial_request, location_request,
                                     │         telemetry_request, sync_request
                                     │
                                     └──> Route #2 reads body._target and body._type
                                          │
CLIENT DEVICE                             │
─────────────                             ▼
config.qi          <──────────────  Delivers to target client
relay.qi           <──────────────  based on _type field
serial_request.qi  <──────────────
location_request.qi <─────────────
telemetry_request.qi <────────────
sync_request.qi    <──────────────

VIEWER DEVICE                    NOTEHUB                         SERVER DEVICE
─────────────                    ───────                         ─────────────
viewer_summary.qi <── Route #3   viewer_summary.qo <── note.add (server)
viewer_contacts.qo ──> Route #1 ──> viewer_contacts.qi ──> handleViewerContacts()
viewer_request.qo  ──> Route #1 ──> viewer_request.qi  ──> publishViewerSummary()

                                 sms.qo   ──> Route #4 ──> Twilio SMS
                                 email.qo ──> Route #5 ──> Email API (SendGrid etc.)
```

### Relay Forwarding Flow (Client → Server → Client)

When a client alarm triggers relays on a remote client, the command flows through the server:

```
CLIENT A (alarm)                 SERVER                          CLIENT B (target)
────────────────                 ──────                          ────────────────
alarm triggers            relay_forward.qi                       relay.qi
relay_forward.qo ──>      handleRelayForward()                   pollForRelayCommands()
  Route #1          ──>     reads target, relay, state    ──>     activates relay
                            re-issues via command.qo
                              Route #2 delivers
```

This way every relay command passes through the server, which writes it to its log.

> **Relay outputs:** the routes and the commands work, but the current firmware does not yet switch the Opta's own relays when a command arrives. See "Known limitation" in the [Relay Control Guide](RELAY_CONTROL_GUIDE.md) before you rely on it.

---

## Step 1: Create a Personal Access Token

Routes #1, #2, #3 and #6 use the Notehub Device API to add notes to specific devices. This requires authentication via a **Personal Access Token (PAT)**.

1. Log in to [notehub.io](https://notehub.io)
2. Click your **profile icon** (top right) → **API Access**
3. Click **Create New Token**
4. Name it: `TankAlarm Route Relay`
5. Set the **expiration** to the longest available duration
6. Copy the token — you'll need it for the routes below

> **⚠️ Important: Do NOT use Programmatic API Access (OAuth).** The Client ID / Client Secret found under Project Settings → Programmatic API Access generates OAuth tokens that **expire every 30 minutes** — they are useless for routes that need to work 24/7. Always use a **Personal Access Token** for route authentication.

> **⚡ Tip:** Store this token securely. You can always regenerate it, but all routes using the old token will break. Set a calendar reminder before the token expires to create a replacement.

---

## Step 2: Note Your Device UIDs

You'll need the Notecard device UIDs for your Server and Viewer devices. Find them in Notehub:

1. Go to your **TankAlarm project** in Notehub
2. Click **Devices** in the left sidebar
3. Note the **Device UID** for each device (format: `dev:XXXXXXXXXXXX`)

> **⚠️ Case-sensitive:** Device UIDs must use lowercase `dev:` — not `Dev:` or `DEV:`. Notehub treats these as different devices. A route configured with `Dev:XXXXXXXXXXXX` will return a **404 "could not find device"** error even though `dev:XXXXXXXXXXXX` exists. Always copy-paste the UID directly from the Notehub Devices page to avoid capitalization mistakes.

Write them down:

| Role | Device UID | Fleet |
|------|-----------|-------|
| Server | `dev:_____________` | `tankalarm-server` |
| Viewer | `dev:_____________` | `tankalarm-viewer` |
| Client 1 | `dev:_____________` | `tankalarm-clients` (or your client fleet) |
| Client 2 | `dev:_____________` | `tankalarm-clients` (or your client fleet) |

> **⚡ Note:** A device does not join a fleet by itself: the firmware cannot do it, because fleets exist in Notehub only. Create the three fleets, then assign each device by hand: **Devices** → select the device → **Move** → choose the fleet → **Move**. A new device goes to the default fleet of its ProductUID (project **Settings** → edit the ProductUID → **Default Fleet**), so with many clients it is practical to make `tankalarm-clients` that default.

---

## Step 3: Create Route #1 — ClientToServerRelay

This route catches the `.qo` events of the clients (and the two that a viewer sends) and delivers them as `.qi` notes to the server.

### 3a. Navigate to Routes

1. In your Notehub project, click **Routes** in the left sidebar
2. Click **Create Route**
3. Select **General HTTP/HTTPS Request/Response**

### 3b. Configure the Route

| Setting | Value |
|---------|-------|
| **Route Name** | `ClientToServerRelay` |
| **URL** | `https://api.notefile.net/v1/projects/YOUR_PROJECT_UID/devices/YOUR_SERVER_DEVICE_UID/notes/[filebase].qi` |
| **Additional Headers** | Header Name: `X-SESSION-TOKEN`   Header Value: `YOUR_API_TOKEN` |

Replace the placeholders:
- `YOUR_PROJECT_UID` → Your Notehub project UID (found in project settings, format: `app:XXXX`)
- `YOUR_SERVER_DEVICE_UID` → The server's device UID (e.g., `dev:123456789012`)
- `YOUR_API_TOKEN` → The Personal Access Token from Step 1 (**paste the raw token only — do not include `Bearer `**)

> **Headers Tip:** Leave the Headers dropdown set to **Additional Headers**. The default `Content-Type: application/json` is sent automatically — you only need to add the `X-SESSION-TOKEN` header.

### 3c. Configure the Data Transform

In the **Data** section, select **JSONata Expression** from the **Transform Data** dropdown, then enter:

```jsonata
{
    "body": body
}
```

This passes the entire event body through to the server's `.qi` notefile.

### 3d. Configure Event Filters

| Setting | Value |
|---------|-------|
| **Fleets** | Select your **client fleet**, and your **viewer fleet** if you have a viewer |
| **Notefiles** | `telemetry.qo`, `alarm.qo`, `daily.qo`, `unload.qo`, `serial_log.qo`, `serial_ack.qo`, `config_ack.qo`, `location_response.qo`, `relay_forward.qo`, `viewer_contacts.qo`, `viewer_request.qo` |

> **Viewer notefiles (v2.2.0+):** `viewer_contacts.qo` (viewer-managed alarm contacts) and
> `viewer_request.qo` (dashboard "Request Update" button) originate from the **viewer**
> device, not a client. Without the `tankalarm-viewer` fleet in this route's filter they never
> reach the server: the viewer's "Request Update" button and its Contacts page then do nothing.

> **⚡ Tip:** The `[filebase]` placeholder variable is a reserved Blues Notehub string that strips the file extension and any characters after the first dot in the Notefile name. So `telemetry.qo` becomes `telemetry`, `relay_forward.qo` becomes `relay_forward`, and so on. The URL appends `.qi` — resulting in the note being added to (e.g.) `telemetry.qi` on the server. See the [Blues placeholder docs](https://dev.blues.io/notehub/notehub-walkthrough/#using-placeholder-variable-substitution-interpolation) for the full list of reserved placeholder strings.

> **⚡ Important:** Do not include `config.qo` — it does not exist. Config is delivered to clients via `command.qo` with `_type: config`, and clients acknowledge via `config_ack.qo`.

### 3e. Timeout and Retry Settings

Before saving, configure these two settings (they apply to **all TankAlarm routes**):

- **Timeout:** Leave at the default (30 seconds). Routes #1–3 and #6 target `api.notefile.net` (Blues' own infrastructure) and respond in under a second. Routes #4–5 (Twilio/SMTP) are equally fast under normal conditions; the Route #5 Apps Script bridge can take longer (see Step 7, Option B).
- **Automatic reroute on failure:** **Enable this** (check the box). If a route fails transiently (e.g., a brief 5XX from the server), Notehub will retry at 30-second, 1-minute, and 5-minute intervals (3 retries max). This prevents lost telemetry, dropped config pushes, or missed alarm SMS due to momentary glitches. The retry overhead is negligible at TankAlarm's event volume. A call that timed out may still have completed at the endpoint, so its retry repeats it; the Route #5 Apps Script bridge skips such a repeat once the email is sent (Step 7, Option B, "Retries and duplicates").

> **Note:** Automatic reroute only helps with transient failures (5XX, timeouts). It will **not** fix 4XX errors (bad API token, wrong device UID, malformed JSON) — those indicate a configuration problem. If you see 401 or 404 in Route Logs, fix the route settings rather than relying on retries.

### 3f. Save and Test

1. Click **Save Route**
2. Send a test telemetry note from a client device
3. Check the **Route Logs** to verify delivery
4. Check the server's **Events** page to see the `.qi` note appear

---

## Step 4: Create Route #2 — ServerToClientRelay

This is the most sophisticated route. The server sends ALL commands through a single `command.qo` notefile, and the route reads metadata in the body to determine which client and which `.qi` file to deliver to.

### 4a. Create the Route

1. Click **Routes** → **Create Route** → **General HTTP/HTTPS Request/Response**

| Setting | Value |
|---------|-------|
| **Route Name** | `ServerToClientRelay` |
| **URL** | See dynamic URL below |
| **Additional Headers** | Header Name: `X-SESSION-TOKEN`   Header Value: `YOUR_API_TOKEN` |

### 4b. Configure the Dynamic URL

The URL must be **dynamic** because each command targets a different client device and notefile. Notehub supports **placeholder variables** in the URL field — these are evaluated at route time using data from the event.

Paste this into the **URL** field:

```
https://api.notefile.net/v1/projects/YOUR_PROJECT_UID/devices/[.body._target]/notes/[.body._type].qi
```

Replace `YOUR_PROJECT_UID` with your actual project UID (e.g., `app:XXXXXXXXXXXX`).

**How it works:** The server firmware sets `_target` (device UID) and `_type` (command type) in every `command.qo` note. Notehub substitutes `[.body._target]` with the target device UID and `[.body._type]` with the command type, producing URLs like:
- `…/devices/dev:123456/notes/config.qi`
- `…/devices/dev:789012/notes/relay.qi`
- `…/devices/dev:123456/notes/serial_request.qi`

> **Placeholder syntax:** `[.body.fieldname]` reads a field from the event body. See the [Blues placeholder docs](https://dev.blues.io/notehub/notehub-walkthrough/#using-placeholder-variable-substitution-interpolation) for details.

### 4c. Configure the Data Transform

In the **Data** section, select **JSONata Expression** from the **Transform Data** dropdown. Use JSONata to strip the routing metadata and pass only the command payload:

```jsonata
{
    "body": $merge([body, {"_target": $nothing, "_type": $nothing}])
}
```

This removes `_target` and `_type` from the body before delivering to the client — the client doesn't need to see routing metadata.

### 4d. Configure Event Filters

| Setting | Value |
|---------|-------|
| **Fleets** | Select your **server fleet** only |
| **Notefiles** | `command.qo` |

### 4e. Save and Test

1. Click **Save Route**
2. From the server dashboard, send a config update to a client
3. Check **Route Logs** — you should see the dynamic URL targeting the correct client device
4. On the client, verify the `config.qi` note arrived

---

## Step 5: Create Route #3 — ServerToViewerRelay

This route delivers the viewer summary from the server to all viewer devices.

### 5a. Create the Route

| Setting | Value |
|---------|-------|
| **Route Name** | `ServerToViewerRelay` |
| **URL** | `https://api.notefile.net/v1/projects/YOUR_PROJECT_UID/devices/YOUR_VIEWER_DEVICE_UID/notes/viewer_summary.qi` |
| **Additional Headers** | Header Name: `X-SESSION-TOKEN`   Header Value: `YOUR_API_TOKEN` |

### 5b. Data Transform

In the **Data** section, select **JSONata Expression** from the **Transform Data** dropdown, then enter:

```jsonata
{
    "body": body
}
```

### 5c. Event Filters

| Setting | Value |
|---------|-------|
| **Fleets** | Select your **server fleet** only |
| **Notefiles** | `viewer_summary.qo` |

### 5d. Multiple Viewers

If you have multiple viewer devices, you need **one route per viewer** — duplicate this route for each viewer device UID, changing only the `YOUR_VIEWER_DEVICE_UID` in the URL.

> **Why not fleet-level delivery?** The Notehub Device API (`/v1/projects/{project}/devices/{device}/notes/{notefile}`) requires a specific device UID. There is no fleet-level broadcast endpoint. Each viewer needs its own route.

For most deployments (1–2 viewers), this is simple to manage. If you have many viewers, consider scripting route creation via the [Notehub API](https://dev.blues.io/api-reference/notehub-api/).

> **Fleet membership still matters:** Assign every viewer to the `tankalarm-viewer` fleet in Notehub. Route #1's filter needs it, and it groups the devices in the Notehub UI.

---

## Step 6: Create Route #4 — SMS Alerts (Optional)

If you're using SMS alerts, create a route for the `sms.qo` notefile using Notehub's **Twilio** route type.

### What the server sends

When an alarm warrants an SMS, the TankAlarm server (v2.1.6+) adds **one note per recipient**
to `sms.qo`, each with a scalar `to` field:

```json
{
  "message": "Silas Cox Wellhead high alarm 43.8 psi",
  "to": "+15551234567"
}
```

The message names the sensor by its site and label, and adds `#N` only when the sensor has a
**Display Number** (for example `Silas Cox Wellhead #7 high alarm 43.8 psi`). It never prints
the server's internal sensor number (servers up to v2.5.0 write `Silas Cox sensor 1` or
`Silas #1` there). Reminder, snooze, float, relay-timeout and unload texts use the same name.

Because each event carries exactly one destination, a **single Twilio route** using the
`[.body.to]` placeholder delivers to every recipient — the dashboard's Contacts → SMS Alert
Recipients list (and each contact's alarm associations) fully controls delivery. No
per-recipient routes are needed.

> **Upgrading from firmware older than v2.1.6?** Those versions sent a single note with a
> `numbers[]` array that a Twilio route cannot fan out over — delivery went only to the
> route's static To Number. Update the route to the configuration below when you update the
> server firmware.

### Route configuration

| Setting | Value |
|---------|-------|
| **Route Name** | `SMSRoute` |
| **Route Type** | **Twilio** |
| **Account SID** | Your Twilio Account SID |
| **Auth Token** | Your Twilio Auth Token |
| **From Number** | Your Twilio phone number (E.164, e.g. `+18005551212`) |
| **To Number** | `[.body.to]` — pulls the recipient from each note. **Required, and the leading dot matters:** `[body.to]` (no dot) is not a valid placeholder, so Notehub sends the literal text to Twilio, which fails with error 21265 ("'To' number cannot be a Short Code"). |
| **Message** | `[.body.message]` — pulls the alert text from each note. **Required.** |
| **Notefiles** | Selected Notefiles → `sms.qo` |
| **Automatic reroute on failure** | Enable (retries at 30 s / 1 min / 5 min) |

> **Twilio trial accounts:** every recipient number must be a Verified Caller ID in Twilio,
> and all numbers must be E.164 formatted (`+1...`).

### Recipient management (server side)

- Recipients are managed on the server dashboard: Contacts → **SMS Alert Recipients**.
- A contact with **alarm associations** configured receives only those alarms (plus
  fleet-wide alerts such as OTA/stale-client/server notices); a contact with **no**
  associations receives everything.
- The server de-duplicates numbers and caps sends at **10 recipients per alert** as a cost
  guard.

### Test it

Use the **Send Test SMS** button on the server's Settings page (next to the SMS recipient
list) — it queues a real `sms.qo` note to every configured recipient. Then confirm: the
events appear in Notehub → Events (one per recipient), the route log shows a 2xx response
for each, and every phone receives the text. Route errors (invalid number, unverified trial
recipient) appear when you click the event's error icon.

### Inbound STOP/START/HELP + welcome messages (v2.2.3+)

- Every **newly enrolled SMS recipient** automatically receives a welcome text:
  *"You are now receiving alerts from TankAlarm. For help, reply HELP. To opt-out, reply STOP."*
- **STOP replies:** Twilio blocks the number at the platform level automatically (later
  sends fail with error 21610). The server *additionally* tracks opt-outs — an **OPTED
  OUT** badge and an **SMS Opt-Out List** section appear on the `/contacts` page, and all
  SMS to those numbers is suppressed — once you wire the inbound webhook: a small **Twilio
  Function** forwards each reply through the Notehub API into `sms_inbound.qi` on the
  server device (no new Notehub route needed).
- **START replies** remove the number from the list and re-send the welcome message.
- **SNOOZE / UNSNOOZE replies** (v2.2.13+) pause and resume the reminders of an alarm.
  They come in the same way.
- **A Messaging Service can keep the replies.** If the Twilio number is a sender of a
  Messaging Service, that service's setting for inbound messages comes before the number's
  own. Set it to **Defer to sender's webhook**. On **Receive the message** Twilio takes each
  reply and calls no webhook: the Function never runs, and no STOP, START or SNOOZE reaches
  the server. See [Twilio's guide to Messaging Services](https://www.twilio.com/docs/messaging/services).
- **HELP replies** are answered by Twilio — set the text under Console → Messaging →
  Opt-out management.
- Full step-by-step including the Function code: server dashboard → **Server Settings →
  SMS Setup Guide** (`/sms-setup`).

---

## Step 7: Create Route #5 — Email Reports & Alerts (Optional)

> **Important:** Notehub has **no native SMTP/email route type**. Email is delivered by a
> **General HTTP/HTTPS route** that calls an HTTP endpoint. Two supported options:
> **Option A — SendGrid** (transactional email API) or **Option B — Google Workspace**
> (a free Apps Script bridge that sends from your real company mailbox). Mailgun, Postmark,
> or any HTTP email API works like Option A with a different URL/payload.

### What the server sends

The server publishes **two body shapes** to `email.qo`:

**Daily report** (scheduled, one note, all recipients comma-joined):

```json
{
  "to": "ops@example.com,owner@example.com",
  "id": "dev:860000000000000-1783497600-3",
  "subject": "Daily Sensor Summary - 2026-07-08",
  "serverName": "Tank Alarm Server",
  "sensors": [ { "client": "dev:...", "site": "Silas", "label": "Cox Wellhead",
                 "sensorIndex": 1, "userNumber": 7, "levelInches": 43.8, "sensorMa": 8.2,
                 "alarm": false, "alarmType": "clear", "readAt": "2:00 AM on Jul 8" } ],
  "fmt": { "groupBySite": true, "fieldLevelInches": true, "...": "..." }
}
```

Each `sensors[]` entry names the sensor by `site` and `label`. `userNumber` is the sensor's
**Display Number** (the "Display Number" box on the client config page) and is left out when
that box is blank; print it as `#N` after the name. `sensorIndex` is the server's internal
sensor number: it is still sent for the route templates and scripts of v2.5.0 and before, but
must not be printed (it shows `#1` for a sensor that has no Display Number). A float switch
also carries `"sensorType": "digital"`. `sensorMa` (the raw 4-20 mA reading) is sent only for a
current-loop sensor, where `0` means no valid reading at the last report; voltage, pulse and
float sensors leave it out.

The `subject` comes from the **/email-format** page (`{date}` token supported: from v2.5.0 on the
date on the clock of the server's settings, before in UTC), and the page's field/summary toggles
ride along in `fmt` so your route template can honor them.

`levelInches` is the last reading that came, also of a client that has gone quiet since. From
v2.5.0 on `readAt` says when it was read, on the clock of the server's settings ("an unknown time"
where no note told it). A reading of 24 hours or more also has `oldFor`, for how long there has
been no other ("26 h 45 min", "3 days"), and the subject names its site behind your own text,
whatever script or template lays out the email: "Daily Sensor Summary - 2026-07-08 - NO NEW
READING: Silas". The Apps Script bridge (Option B) and the SendGrid template (Option A) below
print both: "Silas Cox Wellhead #7: NO NEW READING for 26 h 45 min. Last: 43.8 (8.2 mA), read at
1:15 AM on Jul 7". A bridge script or a template installed before (one without the text `NO NEW
READING`) prints such a reading like a new one, and only the subject tells. For the script,
paste the current version from the server's `/email-setup` page and deploy it as a new version,
as "Retries and duplicates" under Option B says.

`levelInches` is `null`, and `readAt` is left out, for a sensor that has given no reading yet: one
whose alarm the server knows from the client's daily report alone. Both layouts print `no reading
yet` for it.

When a client's solar panel needs a look, the daily report also carries `panels`, with one
entry for each such panel and a line of text that is ready to print:

```json
"panels": [ { "client": "dev:...", "site": "Silas",
              "text": "no steady sun on the solar panel for 26 h (as of 2:00 AM on Jul 8)" } ]
```

(The time at the end, from v2.5.0 on, is the one that the line stands for: a client that has gone
quiet since has the same line in the emails of two days.)

A panel needs a look when its client's alarm is on (no steady sun for 26 hours), when its
last day had under half an hour of sun (for a day of which the client's polls covered 20
hours or more), or when it drops out (sun for much less of the day than is usual for it).
It also needs one when the server reads from the days' half-hourly profiles that it looks
weak (its best half hour under half its rated power; once said, under 55% of it), too small
for its site (the battery took all it gave on most days of the last week) or shaded for part
of the day, and when the battery's figures in the client's settings say that the battery is
too big for the panel (a lead-acid battery charged at C/21 or slower at a clear noon), that
the panel barely keeps up with the site's use (its best sunny day on which the battery took
all it gave put back under 2.5 days of it, 2.1 for lithium) or that the battery lasts under 3
days of that use. These come in the same `text`, joined with "; ", so `panels` has no new key;
a line about the alarm or a day with little sun leaves them out. The note of a battery on the
big side, which the site page shows, is not in the daily email.
A panel that the server has not heard of for more than two days is left out, and so is a line
about a panel's last day, its dropping out or what its days say once that day ended more than
two days ago, also when the client's alarm notes came since (its daily reports then bring no
day of the panel).
From v2.5.0 on `panels` can also have a line about days without a daily report: "no daily report
told of the solar charger between Dec 18 and Dec 21. By the charger's own log (3 days) the
battery was between 10.91 and 12.87 V in that time, 12.3 Ah went into it and 31.0 Ah out of
LOAD". It comes with the first email after a client with a SunSaver MPPT is back, once.
`panels` is left out when there is none of these lines, and `site` is left out when the server
knows none for the client. The Apps Script bridge (Option B) prints these lines under **Solar panels:**.
A bridge script installed before they came in (one with no `Solar panels:` line) prints none
of them, and emails a report that has panel lines and no `sensors` as its raw JSON: paste the
current version from the server's `/email-setup` page and deploy it as a new version, as
"Retries and duplicates" under Option B says, so that the `/exec` URL stays the same.
The SendGrid template of Option A below prints the `sensors` only: an email sent through it
does not show them unless you add `body.panels` to the template. Each site's page on the
server shows its panel's badge either way. A report that does not fit the server's buffer
even without its `id` (below) is sent without these lines.

**Alarm / unload / test alert** (event-driven, v2.2.1+, sent to contacts with the
**Email alerts** checkbox enabled on the /contacts page):

```json
{ "to": "ops@example.com", "subject": "TankAlarm Alert",
  "message": "Silas Cox Wellhead high alarm 43.8 psi", "type": "alarm",
  "id": "dev:860000000000000-1783501234-4" }
```

Use `body.type = "alarm"` in your template to distinguish the two shapes.

The email alerts about a solar panel and its battery have this shape too, `type` "alarm"
included, with the subject "TankAlarm Solar Panel" when a panel begins to drop out, to look
weak, too small for its site or shaded for part of the day, or to barely keep up with the
site's use, and "TankAlarm Battery" when its battery begins to look too big for it or to last
too few days of that use. They go to every contact with **Email alerts** enabled, whatever
alarms the contact is associated with.

Both shapes carry `id`, a message ID (`<server device UID>-<epoch seconds>-<counter>`) that is
unique per email and stays the same when the server retries its `note.add`. (`server` replaces
the UID if it is unknown, and `u<microseconds since boot>` replaces the epoch before the clock
is set.) The Apps Script bridge (Option B) uses it to skip repeats; other templates can
ignore the field. A note that would not fit the server's buffer with `id` (2,304 bytes for an
alert, with its recipients' addresses, and 16 KB for a daily report) is sent without it,
unless it is a daily report that does not fit without it either: its solar panel lines (above)
are then left out, and `id` goes back in where the report then fits with it. (From v2.5.0 on
`readAt` of the readings of the last day goes before all of these, and `readAt` and `oldFor` of
the old ones go last. The subject names their sites all the same.) Without `id` the
bridge still recognises Notehub's retries by event ID, but not the server's own `note.add`
retry. An alert that does not fit even then is not sent: the server's serial monitor and its
Transmission Log ("Alert payload too large") show it, and an alert about a solar panel or its
battery that is dropped so counts as sent, and is not tried again. Nothing limits the length
of an address, so very long ones can do this.

Each email alert about a solar panel or its battery has an id of its own,
`<server device UID>-<kind>-<client device UID>-<end of the day that began it, epoch seconds>`,
where the kind is `drop` (dropping out), `weak`, `small` (too small for its site), `shade`,
`big` (battery too big for the panel), `margin` (the panel barely keeps up) or `backup` (few
days of backup). The server tries such an email again every 5 minutes until the Notecard takes
its note, also after a restart, and every try has this id: where a try reached the Notecard and
its answer was lost, the bridge sends the email once (within the 6 hours that it remembers an
id). `server` never stands in for the UID here: while the server has no UID (its Notecard gave
none at the start), it asks the Notecard again at each try, and the email waits for it.

### Option A — Route configuration (SendGrid)

| Setting | Value |
|---------|-------|
| **Route Name** | `EmailRoute` |
| **Route Type** | **General HTTP/HTTPS Request/Response** |
| **URL** | `https://api.sendgrid.com/v3/mail/send` |
| **HTTP Headers** | `Authorization: Bearer YOUR_SENDGRID_API_KEY` and `Content-Type: application/json` |
| **Notefiles** | Selected Notefiles → `email.qo` |
| **Transform Data** | **JSONata Expression** (below) |
| **Automatic reroute on failure** | Enable |

**JSONata expression** — converts both body shapes into a SendGrid v3 payload (splits the
comma-joined `to` list and builds a plain-text body from either the alarm `message` or the
daily `sensors` array; a float switch, sent with `sensorType: "digital"`, prints ON or OFF):

```jsonata
{
  "personalizations": [{ "to": [$map($split(body.to, ","), function($e) { { "email": $trim($e) } })] }],
  "from": { "email": "alerts@yourdomain.com", "name": "TankAlarm" },
  "subject": body.subject,
  "content": [{
    "type": "text/plain",
    "value": body.type = "alarm"
      ? body.message
      : $join($map(body.sensors, function($s) {
          (
            $name := $join([$trim($s.site), $trim($s.label)][$ != ""], " ");
            ($name ? $name : "Sensor") &
            ($s.userNumber > 0 ? " #" & $string($s.userNumber) : "") & ": " &
            ($type($s.levelInches) != "number" ? "no reading yet" :
              ($s.oldFor ? "NO NEW READING for " & $s.oldFor & ". Last: " : "") &
              ($s.sensorType = "digital" ? ($s.levelInches > 0.5 ? "ON" : "OFF") : $string($s.levelInches)) &
              ($s.readAt ? ", read at " & $s.readAt : "")) &
            ($s.alarm ? "  ** ALARM: " & $s.alarmType & " **" : "")
          )
        }), "\n")
  }]
}
```

Each daily line is the site and label (each trimmed, a blank one left out, `Sensor` if both
are blank), then ` #N` only when the sensor has a Display Number (`userNumber` > 0), then the
reading and when it was taken: `Silas Cox Wellhead #7: 43.8, read at 2:00 AM on Jul 8` or
`Silas Cox Wellhead: 43.8, read at 2:00 AM on Jul 8`. It never prints `sensorIndex`.

> **An older expression in your route?** Put this one in its place. The one of v2.5.0 and before
> prints the internal number (`" #" & $string($s.sensorIndex)`), and one without `readAt` does not
> say when a reading was taken. The `[ ]` around `$map(...)` keeps `to` a list where there is a
> single address, as SendGrid asks for. Check the expression in Notehub's JSONata tester (the
> route's **Transform Data** panel) against a recent `email.qo` daily-report event before saving.

> **Provider notes:** the `from` address must be a verified sender in SendGrid. For richer
> formatting, point `content.type` at `text/html` and expand the template using the `fmt`
> toggles. Any other HTTP email API (Mailgun `/v3/<domain>/messages`, Postmark
> `/email`, etc.) works with the same pattern — swap the URL, auth header, and JSONata shape.

> **Retries:** SendGrid has no duplicate protection. If a call times out after SendGrid has
> accepted it, automatic reroute sends the email again. This is rare, because SendGrid
> answers well within the 30-second route timeout.

### Option B — Route configuration (Google Workspace via Apps Script)

Use this option to send alerts **from your real Google Workspace mailbox** (e.g.
`alerts@yourcompany.com`) with no third-party email account. A ~120-line Google Apps
Script deployed as a Web App receives the routed note and calls `MailApp.sendEmail()`.

> **Interactive version:** the server dashboard has a step-by-step guide with the full
> copy-paste script at **Server Settings → Email Setup Guide** (`/email-setup`, v2.2.2+).
> The steps below are the condensed reference.

**1. Create the Apps Script** — sign in at [script.google.com](https://script.google.com)
with the sending account, create a new project, and paste the bridge script (shown on the
server's `/email-setup` page). It authenticates requests with a `SECRET` query parameter,
parses the note `body`, handles both body shapes above (alarm `message` vs daily
`sensors[]`), skips Notehub retries of an email it has already sent, and sends via
`MailApp.sendEmail()`. Set `SECRET` to a long random string.

**2. Deploy as Web App** — Deploy → New deployment → type **Web app**, **Execute as: Me**,
**Who has access: Anyone**, authorize, and copy the `/exec` URL.

> To update the script later, use Deploy → **Manage deployments** → edit → **Version: New**
> so the URL is preserved. A brand-new deployment gets a *different* URL and breaks the route.

**3. Configure the route:**

| Setting | Value |
|---------|-------|
| **Route Name** | `EmailRoute` |
| **Route Type** | **General HTTP/HTTPS Request/Response** |
| **URL** | `https://script.google.com/macros/s/DEPLOYMENT_ID/exec?key=YOUR_SECRET` |
| **HTTP Headers** | none required |
| **Notefiles** | Selected Notefiles → `email.qo` |
| **Transform Data** | none — the script reads `.body` from the full event |
| **Automatic reroute on failure** | Enable |

**4. Expectations & limits:**

- The Notehub route log will show **HTTP 302** for successful deliveries — this is normal
  (Apps Script answers POSTs with a redirect). Real send results are in the Apps Script
  editor under **Executions**.
- Quotas: Workspace accounts ≈ 1,500 recipients/day via Apps Script (consumer Gmail: 100/day).
- **Retries and duplicates:** Notehub retries a call that has not answered within the route
  timeout (30 s by default), even while the script is still sending, and the server retries a
  `note.add` it could not confirm. The bridge remembers each email for 6 hours by Notehub event
  ID and the server's message `id` and skips a repeat of an email it has already sent (its
  run's log under **Executions** shows `duplicate, not sent`). A repeat that arrives while the
  email is still being sent waits up to 20 s for that send. If the send fails, the repeat sends
  the email. If the send is still running after 20 s, the repeat sends it too (its log shows
  `still sending elsewhere after 20 s, sent anyway`), because a rare duplicate beats a lost
  alert. A script installed before this check (no `CacheService` line) sends every repeat. To
  update it, paste the current version from `/email-setup` over the old `SECRET` line and
  `doPost` function (keep any other functions, such as `checkStopReplies`), set `SECRET` back
  to the `?key=` value in your route URL, save, and publish with Deploy → Manage deployments →
  edit → **Version: New version** → **Deploy** so the `/exec` URL stays the same. Then send a
  test email. Raising the route **Timeout** to 60 s avoids most retries.
- The daily report's `fmt` object (from the server's `/email-format` page) is available to
  the script if you want to expand the sample renderer.

### Recipient management (server side)

- **Daily report** recipients: Contacts page → daily report list (or the settings page).
- **Alarm/unload emails**: per-contact **Email alerts** checkbox on the /contacts page.
  Contacts with alarm associations only receive their selected alarms.
- **Emails about a client's power** (Route #6): **Admin Email Recipients** on the settings page.
- Use the **Send Test Email** button on the server settings page (`POST /api/email/test`)
  to verify the route end-to-end without waiting for a real alarm.
- **Opt-outs (v2.2.4+):** addresses on the /contacts **Email Opt-Out List** receive no
  email of any kind (including daily reports). Recipients can self-unsubscribe by replying
  STOP if you wire the optional Apps Script reply-forwarder documented on the server's
  `/email-setup` page (forwards replies into `email_inbound.qi` via the Notehub API — no
  new route needed).

---

## Step 8: Create Route #6 — PowerToServerRelay (Optional)

When the 12 V supply of a client goes, its Notecard goes on for a short time on the capacitor of the
Blues expansion. In that time it writes a note of its own into `_health.qo` and sends it, and another
one when the supply is back. This route brings those notes to the server. The server sends an email to
the contacts ticked under **Server Settings → Admin Email Recipients**, and to nobody else.

You need Route #5 for the email, and firmware v2.4.0 or newer on the client and on the server.

### 8a. Create the Route

1. Click **Routes** → **Create Route** → **General HTTP/HTTPS Request/Response**

| Setting | Value |
|---------|-------|
| **Route Name** | `PowerToServerRelay` |
| **URL** | `https://api.notefile.net/v1/projects/YOUR_PROJECT_UID/devices/YOUR_SERVER_DEVICE_UID/notes/power.qi` |
| **Additional Headers** | Header Name: `X-SESSION-TOKEN`   Header Value: `YOUR_API_TOKEN` |

The project, the server's device UID and the token are those of Route #1. The URL ends in `power.qi`,
with no placeholder.

### 8b. Configure the Data Transform

In the **Data** section, select **JSONata Expression** from the **Transform Data** dropdown, then enter:

```jsonata
($contains(body.text, "usb-") or $contains(body.text, "brown-out"))
    ? {"body": {"c": device, "t": when > 0 ? when : $floor(received), "x": body.text,
                "v": body.voltage}}
    : $doNotRoute()
```

The Notecard's note does not name its device, so the body gets the client's UID here (`c`). `t` is the
time at which the Notecard wrote the note, or at which Notehub got it, for a note written before the
Notecard knew the time. A note that Notehub sends twice so has the same time in both, and the server
takes it once. `_health.qo` also holds notes about other things, such as the modem or a restart:
`$doNotRoute()` keeps those from the server.

### 8c. Configure Event Filters

| Setting | Value |
|---------|-------|
| **Fleets** | Select your **client fleet** only |
| **Notefiles** | `_health.qo` |

Set the timeout and the reroute as in [step 3e](#3e-timeout-and-retry-settings), and click **Save Route**.

### 8d. Test

1. In Notehub, open **Events**, select a `_health.qo` event of a client, click **Transform** and choose
   this route. Notehub shows what the server would get and sends nothing. An event whose text has
   `brown-out` in it, a start after a power loss, gives a body with `c`, `t`, `x` and `v`. Others give
   none.
2. On the server, tick yourself under **Server Settings → Admin Email Recipients**.
3. Switch off the 12 V supply of a client, and on again after some minutes. The email "TankAlarm Client
   Power Lost" comes about two minutes after the server got the note, and "TankAlarm Client Power Back"
   about two minutes after the supply is back.

If no `_health.qo` event with `{usb-disabled}` comes from the client while its supply is off, the
capacitor was empty before the Notecard had a connection. The server then hears of it when the supply is
back, and sends one email with the times of the whole power loss. A supply that keeps going and coming
gets two emails in three hours at most, and then one that says how often it went. To test again within
that time, restart the server first: it then knows of no earlier email.

---

## Verification Checklist

After setting up all routes, verify each one works:

### Route #1: ClientToServerRelay
- [ ] Client sends telemetry → Server receives `telemetry.qi`
- [ ] Client sends alarm → Server receives `alarm.qi`
- [ ] Client sends daily report → Server receives `daily.qi`
- [ ] Client sends unload event → Server receives `unload.qi`
- [ ] Client sends config ACK → Server receives `config_ack.qi`
- [ ] Client sends serial logs → Server receives `serial_log.qi`
- [ ] Client sends serial ACK → Server receives `serial_ack.qi`
- [ ] Client sends location response → Server receives `location_response.qi`
- [ ] Client sends relay forward → Server receives `relay_forward.qi`
- [ ] Route logs show 200 OK responses

### Route #2: ServerToClientRelay
- [ ] Server sends config → Client receives `config.qi`
- [ ] Server sends relay command → Client receives `relay.qi`
- [ ] Server sends serial request → Client receives `serial_request.qi`
- [ ] Server sends location request → Client receives `location_request.qi`
- [ ] "Update" on a dashboard card → Client receives `telemetry_request.qi`
- [ ] Dynamic URL correctly targets different client devices
- [ ] Relay forward: Client A alarm → server `relay_forward.qi` → server re-issues via `command.qo` → Client B receives `relay.qi`

### Route #3: ServerToViewerRelay
- [ ] Server publishes viewer summary → Viewer receives `viewer_summary.qi`
- [ ] Viewer dashboard updates with the new readings
- [ ] Viewer "Request Update" button → server receives `viewer_request.qi` → fresh summary arrives within ~1 minute
- [ ] Viewer adds a contact → server receives `viewer_contacts.qi` → contact appears on the server's /contacts page with a VIEWER badge → echoed back to the viewer's Contacts page

### Route #4–5: SMS and Email
- [ ] Send Test SMS (server Settings page) → one `sms.qo` event per recipient, all routed 2xx
- [ ] SMS alerts arrive at every configured recipient's phone
- [ ] Send Test Email (server Settings page) → `email.qo` event routed 2xx, email arrives at every opted-in contact
- [ ] Daily report email arrives at configured addresses

### Route #6: PowerToServerRelay
- [ ] Client's 12 V supply switched off → `_health.qo` event with `{usb-disabled}` in Notehub → Server receives `power.qi`
- [ ] Both emails arrive at the contacts ticked under **Admin Email Recipients**, and at nobody else

---

## Troubleshooting

### "ClientToServerRelay failing after installing new firmware"

If `telemetry.qo` (and other client `.qo` files) appear in the Notehub event log but the ClientToServerRelay route fails for every event, the most likely cause is an **invalid URL placeholder** in the route configuration.

**Symptom:** Route logs show errors (4xx/5xx) for every client-originated event.

**Cause:** An earlier version of this guide used `notefile_base` in double curly braces as the URL placeholder. Notehub does **not** know that form: it uses square brackets (`[filebase]`). Text in curly braces stays in the URL as it is, so every route call goes to an address that does not exist.

**Fix:** Edit the ClientToServerRelay route URL so that it ends in `.../notes/[filebase].qi`.

Save the route and re-route a failed event from Route Logs to confirm the fix.

> **Why `[filebase]`?** It is a Blues-reserved placeholder that strips the file extension and any characters after the first dot. So `telemetry.qo` → `telemetry`, `relay_forward.qo` → `relay_forward`, `config_ack.qo` → `config_ack`, etc. See the [Blues placeholder docs](https://dev.blues.io/notehub/notehub-walkthrough/#using-placeholder-variable-substitution-interpolation) for the full list.

---

### "Route returned 4xx error"

| Error Code | Meaning | Fix |
|-----------|---------|-----|
| 401 | Unauthorized | Check your Personal Access Token is correct and not expired. Create PATs from your profile menu → API Access. Do **not** use OAuth tokens from Programmatic API Access (they expire every 30 minutes). For `X-SESSION-TOKEN`, paste the raw PAT only — **do not prefix with `Bearer `**. Also check that the header value has no extra whitespace. |
| 404 | Device not found | Verify the device UID is correct and the device exists in the project. Device UIDs are **case-sensitive** — `Dev:` ≠ `dev:` (must be lowercase). Also check that the URL placeholder is `[filebase]`, in square brackets. |
| 400 | Bad request | Check the request body format — must be valid JSON with a `body` field |

### "The same email arrives two or three times"

Notehub retried a Route #5 call that answered after the route timeout. Update the Apps Script
bridge to the current version and put your existing `SECRET` value back (Step 7, Option B,
"Retries and duplicates"); it skips a repeat of an email it has already sent. If a run's log
under **Executions** shows `still sending elsewhere after 20 s, sent anyway`, the repeat
arrived while the first call was sending and that call was still running 20 s later, so the
bridge sent the email rather than risk losing it. With SendGrid (Option A) it is rare; a
longer route timeout makes it rarer.

### "Notes not appearing on target device"

1. **Check Route Logs** in Notehub — do you see the route firing?
2. **Check fleet assignment** — is the source device in the correct fleet for the route filter?
3. **Check notefile filter** — does the route's notefile filter match the exact `.qo` filename?
4. **Check the target device** — is it set to `continuous` or `periodic` mode? The device must sync to receive notes.

### "notefile names may not include a : character"

This error means your firmware still has old `device:uid:file.qi` or `fleet:name:file.qi` patterns. Update to the latest firmware — see the [Firmware Update Guide](FIRMWARE_UPDATE_GUIDE.md).

### "note.add file must be .qo, .qos, .db, .dbs, or .dbx"

Your firmware is trying to `note.add` with a `.qi` filename. Only `.qo` extensions work for outbound notes. Check that your notefile `#define` values use `.qo` for outbound files.

---

## Understanding the command.qo Pattern

The server uses a **single consolidated outbox** (`command.qo`) for all outbound commands. Each note includes routing metadata in the body:

```json
{
    "_target": "dev:123456789012",
    "_type": "config",
    "site": "North Tank Farm",
    "sampleSeconds": 1800,
    "sensors": [...]
}
```

| Field | Purpose | Values |
|-------|---------|--------|
| `_target` | Device UID of the target client | `dev:XXXXXXXXXXXX` |
| `_type` | Command type — determines which `.qi` file to deliver to | `config`, `relay`, `serial_request`, `location_request`, `telemetry_request`, `sync_request` |

The ServerToClientRelay Route reads these fields to construct the correct API URL.

### Why a single command.qo?

- **Fewer routes** — one route handles all server→client communication
- **Simpler firmware** — server always writes to the same notefile
- **Easier debugging** — all commands are visible in one place in Notehub
- **Relay forwarding** — when a client alarm triggers relays on another client, the request flows through the server via `relay_forward.qo` → Route #1 → `relay_forward.qi` (server) → `handleRelayForward()` re-issues via `command.qo` → Route #2 → target client `relay.qi`. Every relay command so appears in the server's log.

### Serial Request/ACK Handshake

When the server requests serial logs from a client:

1. Server sends `serial_request` via `command.qo` → Route #2 → client `serial_request.qi`
2. Client receives request → sends `serial_ack.qo` with `{"status": "processing"}` → Route #1 → server `serial_ack.qi`
3. Client uploads logs via `serial_log.qo` → Route #1 → server `serial_log.qi`
4. Client sends `serial_ack.qo` with `{"status": "complete"}` → Route #1 → server `serial_ack.qi`

The server's Serial Monitor page (`/serial-monitor`) shows the ACK status beside the client's log, so you can see whether the client has received and processed the request.

### Config ACK Protocol

When the server pushes config to a client, a version-tracked ACK handshake ensures delivery:

1. Server generates a config version hash (e.g., `"A3F2B1C0"`) and injects it as `_cv` in the config payload
2. Server sends config via `command.qo` → Route #2 → client `config.qi`
3. Client applies config → sends `config_ack.qo` with `{"c": "dev:...", "st": "applied", "cv": "A3F2B1C0"}` → Route #1 → server `config_ack.qi`
4. Server matches `cv` against the stored version — if they match, `pendingDispatch` is cleared and retries stop

If the ACK version doesn't match (e.g., the client applied an older config), the server keeps the newer config pending and sends it again, once an hour. After 5 tries it gives up. Saving the configuration again starts over.

### Fleet Architecture

TankAlarm uses three fleets:

| Fleet | Devices |
|-------|---------|
| `tankalarm-server` | The server |
| `tankalarm-clients` | All clients |
| `tankalarm-viewer` | All viewers |

You assign the devices in Notehub (Step 2). The fleet names in the server's settings and in a client's configuration are for your own reference: the Notecard has no request that joins a fleet, so they change nothing in Notehub.

Fleet membership is used for:
- **Route source filtering** — Routes #1, #2, #3 and #6 fire only for events from specific fleets
- **DFU targeting** — a client firmware update can be deployed to the client fleet (the server and the viewer are updated over USB)
- **Device management** — Notehub UI groups devices by fleet
- **Route #3 scoping** — the server fleet filter ensures only server-originated viewer summaries are routed

---

## Cost and Data Usage

| Route | Events/Day (typical) | Data per Event | Daily Total |
|-------|---------------------|---------------|-------------|
| ClientToServerRelay | 1–5 per client: the daily report (one note, more with many sensors), plus alarms, unloads, config ACKs and answers to requests | ~200–1,000 bytes | ~1–3 KB/client |
| ServerToClientRelay | 0–5 (config, relay, serial, location, telemetry and sync requests) | ~500 bytes | ~2.5 KB |
| ServerToViewerRelay | 4 (every 6 hours) | ~2 KB | ~8 KB |
| SMS | 0–10 (alarm dependent) | ~160 bytes | ~1.6 KB |
| Email | 1 (daily report) | ~2 KB | ~2 KB |
| PowerToServerRelay | 0, and 2 for each power loss of a client | ~150 bytes | |

A client samples its sensors every 30 minutes by default but does not send each sample. It sends the daily report, alarms, and readings that were asked for. If you set a **report threshold** for a sensor, it also sends a reading each time the level has moved by that much, and the number of events goes up with it.

---

## Next Steps

- [Client Installation Guide](CLIENT_INSTALLATION_GUIDE.md) — Set up your field sensor nodes
- [Server Installation Guide](SERVER_INSTALLATION_GUIDE.md) — Set up your central server
- [Fleet Setup Guide](FLEET_SETUP_GUIDE.md) — Configure fleets and device groups
- [Dashboard Guide](DASHBOARD_GUIDE.md) — Use the web dashboard
- [Troubleshooting Guide](TROUBLESHOOTING_GUIDE.md) — Common issues and fixes

---

*TankAlarm 112025 — checked against firmware v2.3.1*
*Route Relay Architecture — No SSL certificates required on device hardware*
