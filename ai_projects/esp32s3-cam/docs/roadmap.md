# Roadmap

Planned features. Nothing on this page is built yet.

## Radar on/off from the web UI

Today the web UI only shows the radar state. Whether the radar gates the AI is
fixed at build time by `WATCH_RADAR_REQUIRED`.

Plan:

- A Radar button next to the arm button, and `POST /radar?on=0|1`.
- Save the choice in NVS so it survives a reboot. `WATCH_RADAR_REQUIRED`
  becomes the default for a board with nothing saved.
- Radar off means the AI runs all the time and ignores the sensor. The board
  runs warmer and may raise more false alerts. To stop alerts, disarm instead.

## Person alerts over ESP-NOW

The camera sends alerts to
[rest_api_sms_server](../../../arduino_freeRTOS/rest_api_sms_server/), which
sends the SMS and switches a relay on
[relay_board_api_server](../../../arduino_freeRTOS/relay_board_api_server/):

```
camera ──ESP-NOW──► SMS board ──► SMS to your phone
                        └──ESP-NOW──► relay board ──► light / siren
```

The camera doesn't talk to the relay board directly, because that board only
accepts commands from its one paired peer, the SMS board.

| Board | Work |
|---|---|
| Camera | Port the node protocol (HELLO / HELLO_ACK / session / HMAC tag) from Arduino to ESP-IDF, and add `nodeKey` to the config |
| SMS board | New camera device type and "person detected" message; on receipt, send an SMS and optionally pulse a relay |
| Relay board | None |

The protocol's master copy is in `arduino_freeRTOS/shared/`. Edit it there and
run `shared/sync.sh`.

Limits:

- All boards must be on the same Wi-Fi channel, so connect them to the same
  access point. If the camera falls back to its own access point (channel 6),
  the link can drop.
- Only the alert is sent, not the photo. Snapshots stay in the web UI and the
  webhook.
- A temperature/humidity rule on the SMS board can switch its relay back, so use
  a relay without a rule.

Still to decide: which relay a person alert switches, and for how long.
Proposal: configurable on the SMS board, off by default.
