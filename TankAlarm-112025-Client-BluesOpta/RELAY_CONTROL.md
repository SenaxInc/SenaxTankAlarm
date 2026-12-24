# Relay Commands

**The messages and the API behind relay control, for firmware v2.3.1**

How relay control is set up, what the modes do and how a load is wired is in the [Relay Control Guide](../Tutorials/Tutorials-112025/RELAY_CONTROL_GUIDE.md).

> ⚠️ **Up to v2.5.0 the relay contacts do not switch**, although the commands arrive and are logged. See [Known limitation](../Tutorials/Tutorials-112025/RELAY_CONTROL_GUIDE.md#known-limitation).

---

## Settings in the Client's Configuration

They stand with each sensor, in the configuration of the Client that has the *sensor*:

```json
{
  "sensors": [{
    "id": "A",
    "name": "Tank A",
    "highAlarm": 100.0,
    "relayTargetClient": "dev:864475000000000",
    "relayMask": 3,
    "relayTrigger": "high",
    "relayMode": "momentary",
    "relayMomentaryDurations": [600, 0, 0, 0],
    "relayMaxOnSeconds": 0
  }]
}
```

| Key | Values | Meaning |
|-----|--------|---------|
| `relayTargetClient` | Device UID | The Client whose relays are switched. Empty: none |
| `relayMask` | 0-15 | Relay 1 = 1, relay 2 = 2, relay 3 = 4, relay 4 = 8, added together. 3 = relays 1 and 2 |
| `relayTrigger` | `any`, `high`, `low` | Which alarm switches. A float switch's alarm matches only `any` |
| `relayMode` | `momentary`, `until_clear`, `manual_reset` | When the relay goes off again |
| `relayMomentaryDurations` | 4 numbers, 0-65535 s | For `momentary`, one per relay. 0 = 1800 s |
| `relayMaxOnSeconds` | 0-604800 s | For `manual_reset`. 0 = no limit |

---

## Messages

| File | From → to | Body |
|------|-----------|------|
| `relay_forward.qo` → `relay_forward.qi` | Client with the sensor → Server | `target`, `client`, `relay` (1-4), `state` (true/false), `source` (`client-alarm`) |
| `command.qo` → `relay.qi` | Server → Client with the relays | `_target`, `_type` = `relay`, `relay`, `state`, `source`, `_sv` |
| `command.qo` → `relay.qi` | Server → Client with the sensor, for **Clear Relay** | `_target`, `_type` = `relay`, `relay_reset_sensor` (place of the sensor in the Client's list, from 0), `source`, `_sv` |

The two routes that carry them are described in [Notehub Routes](../Tutorials/Tutorials-112025/NOTEHUB_ROUTES_SETUP.md).

What the Client does with a note in `relay.qi`:

- It looks every 10 minutes on grid power, every hour on solar, not at all in HIBERNATE, and takes one note each time.
- It ignores a note whose `target` is another device, one from a newer message format (`_sv`), and one that comes less than 5 seconds after the last.
- `duration` (seconds) in a command that switches a relay on makes the Client switch it off by itself after that time. The Server never sends it: neither the API nor a forwarded alarm command carries a duration.
- It deletes the note afterwards and sends no answer.

Log lines: `Relay command received from <source>: Relay 1 -> ON`, then `Relay 1 (D0) set to ON`.

---

## Switching a Relay From a Program

```
POST /api/relay
{ "clientUid": "dev:864475000000000", "relay": 1, "state": true }
```

| Answer | Meaning |
|--------|---------|
| 200 `OK` | The command is with the Server's Notecard. It says nothing about the relay |
| 400 | `clientUid` missing or not a UID, or `relay` not 1 to 4 |
| 401 | Not logged in |
| 500 | The Notecard did not take the command |

`POST /api/relay/clear` with `clientUid` and `sensorIdx` (from 0) is what the dashboard's **Clear Relay** sends.

Both need a session, which a program gets with `POST /api/login`. The Server keeps one session at a time: a program that logs in ends the session of whoever is at the dashboard. See [Web Pages and API](../TankAlarm-112025-Server-BluesOpta/README.md#web-pages-and-api).

A relay switched on this way stays on until an OFF command comes. There is no page that shows it.

**One exception:** a sensor of the *same* Client has this relay in its own relay settings (`relayMask`, whatever the target is). The Client then counts the relay as that sensor's, and switches it off after the sensor's time in the `momentary` mode (30 minutes when none is set), and in every mode after `relayMaxOnSeconds`, if that is set. The first such sensor counts. The same holds for a relay that another Client's alarm switched on.

---

## Limits

- 4 relays per Client. Expansion modules with relays are not supported.
- No feedback: the Server knows what it sent, not what the relay does.
- The state of a relay is not stored. After a loss of power all relays are open.
- A command that waits in Notehub or in the Notecard is carried out when it arrives, even if the alarm is over by then.
