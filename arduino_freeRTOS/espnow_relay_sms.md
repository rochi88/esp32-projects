# Relay board + SMS board over ESP-NOW

Two ESP32 boards that work as one system:

- [relay_board_api_server](relay_board_api_server/) drives 4 relays. It is the **relay board**.
- [rest_api_sms_server](rest_api_sms_server/) has a SIM800 modem. It is the **controller**: it switches the relays, runs temperature/humidity rules on them, and sends SMS alerts.

Each board has a DHT22 / AM2302 sensor. The boards talk to each other over encrypted ESP-NOW, and each still has its own HTTP API on your WiFi network.

The SMS board also collects readings from [weather nodes](esp32c3_supermini_weather_node/) (ESP32-C3, DHT22 + NH3). Those work differently from the relay board: they find the SMS board by broadcasting, need no pairing, and are tracked by ID and location. See the node's README. This page covers the relay board link.

This page covers the system as a whole: setup, how the link behaves, and what to do when something doesn't work. Each project's README has its full API.

```text
              your WiFi network (both boards on the same access point)
   ┌────────────────────────────────┐          ┌──────────────────────────────┐
   │ rest_api_sms_server            │ ESP-NOW  │ relay_board_api_server       │
   │ LilyGo T-Call (SIM800)         │◄────────►│ ESP32-WROOM-32E, 4 relays    │
   │                                │ encrypted│                              │
   │ HTTP: /data /status /relays    │          │ HTTP: /relays /relay /sensor │
   │       /relay /sensors /rules   │          │                              │
   │       /rule /alerts            │          │ Relays 1-4: GPIO 32 33 25 26 │
   │ DHT22: GPIO 18                 │          │ DHT22: GPIO 27               │
   │ SIM800 ──► SMS alerts          │          │                              │
   └────────────────────────────────┘          └──────────────────────────────┘
```

## Contents

- [Wiring](#wiring)
- [First-time setup](#first-time-setup)
- [Everyday use](#everyday-use)
- [How the link works](#how-the-link-works)
- [What happens when something fails](#what-happens-when-something-fails)
- [Troubleshooting](#troubleshooting)
- [Limits and security](#limits-and-security)
- [Changing the shared code](#changing-the-shared-code)

## Wiring

DHT22 / AM2302 module, 3 pins:

| Sensor pin | Relay board | SMS board (T-Call) |
|------------|-------------|--------------------|
| VCC        | 3.3V        | 3.3V               |
| DATA       | GPIO 27     | GPIO 18            |
| GND        | GND         | GND                |

3-pin modules have a pull-up on board. A bare 4-pin sensor needs 10 kΩ from DATA to 3.3V, and its pin 3 stays unconnected.

To use other pins, change `PIN_SENSOR` in `relay_board_api_server.ino` or `SENSOR_PIN` in `rest_api_sms_server.ino`. On the T-Call, avoid the modem pins (4, 5, 23, 26, 27), the I2C bus (21, 22), the PSRAM pins (16, 17) and the input-only pins (34-39).

## First-time setup

The boards learn each other's address from `secrets.h`, so each one needs the other's MAC address before the link works. Each board prints its own MAC at boot, so you flash both boards twice.

1. **Install the toolchain.** In each project folder, run `make setup-env`. This installs arduino-cli, the ESP32 core and the libraries, including the DHT sensor library.
2. **Fill in WiFi.** In each folder, copy `secrets.h.example` to `secrets.h` if it doesn't exist yet, and set `ssid` and `password`. Use **the same network on both boards**.
3. **Flash both boards once.** Use `make deploy-clean` on the SMS board (first upload) and `make deploy` on the relay board. The relay board needs its IO0 jumper fitted for the upload (see its README).
4. **Read each board's MAC address.** Run `make monitor` and reset the board. Look for this line:

   ```text
   ESP-NOW: this board 24:6F:28:AA:BB:CC, peer 00:00:00:00:00:00, channel 6
   ESP-NOW: set peerMac in secrets.h to the other board's MAC
   ```

5. **Pair the boards.** In each `secrets.h`, set `peerMac` to the **other** board's MAC, and set the same 16-character `espnowKey` on both:

   ```c
   // relay board's secrets.h: the SMS board's MAC
   const uint8_t peerMac[6] = {0x24, 0x6F, 0x28, 0x11, 0x22, 0x33};
   const char espnowKey[] = "k7#Qm2vX9pL4wR8z"; // exactly 16 characters, same on both boards
   ```

6. **Flash both boards again**, then check the link from the SMS board:

   ```bash
   cd rest_api_sms_server
   make status IP=<sms-board-ip>     # "relay_board_online": true
   make sensors IP=<sms-board-ip>    # readings from both boards
   ```

7. **Optional: set up rules and alerts.** See [Everyday use](#everyday-use).

## Everyday use

All of these go to the **SMS board's** IP. The relay board's own API keeps working too.

```bash
IP=<sms-board-ip>
J='Content-Type: application/json'

# Relays, through the SMS board
curl -X POST http://$IP/relay  -H "$J" -d '{"id": 1, "state": "on"}'
curl -X POST http://$IP/relay  -H "$J" -d '{"id": 3, "pulse_ms": 2000}'
curl -X POST http://$IP/relays -H "$J" -d '{"state": "off"}'
curl http://$IP/relays

# Sensors on both boards
curl http://$IP/sensors

# A fan on relay 1: on at 30 C, off at 28 C, using the relay board's sensor
curl -X POST http://$IP/rule -H "$J" \
  -d '{"relay": 1, "enabled": true, "sensor": "relay_board", "metric": "temperature", "on_above": 30, "off_below": 28}'
curl http://$IP/rules

# SMS alerts
curl -X POST http://$IP/alerts -H "$J" \
  -d '{"phone": "+8801700000000", "temp_high": 40, "temp_low": 5, "offline": true}'
curl http://$IP/alerts
```

The Makefile has shortcuts for most of these: `make relays`, `make relay-on ID=2`, `make relay-pulse ID=3 MS=500`, `make all-off`, `make sensors`, `make rules`, `make alerts`. All of them take `IP=<sms-board-ip>`.

### Rules

Each relay can have one rule. A rule reads one value (`temperature` or `humidity`) from one sensor (`local` = the SMS board, `relay_board` = the relay board), and switches the relay with a gap between the on and off points, so it doesn't flicker:

| Rule | Relay turns on at | Relay turns off at | Use |
|------|-------------------|--------------------|-----|
| `"on_above": 30, "off_below": 28` | 30 or more | 28 or less | fan, cooler, dehumidifier |
| `"on_below": 18, "off_above": 20` | 18 or less | 20 or more | heater, humidifier |

While a rule is enabled, it owns its relay:

- `POST /relay` and `POST /relays` on the SMS board return `409` for that relay.
- If the relay is switched on the relay board's own API, the rule switches it back within about 3 seconds.
- If the reading isn't available, because the sensor failed or the relay board is offline, the rule turns the relay **off**.

`{"relay": 1, "enabled": false}` turns a rule off and leaves the relay as it is. Rules and alert settings are stored in the SMS board's flash (NVS) and survive a reboot. `make deploy-clean` erases them.

### Alerts

Alerts go to one phone number:

| Alert | Raised when | Cleared when |
|-------|-------------|--------------|
| Relay board offline | No status from it for 16 s, or none in the first 60 s after boot | A status arrives. If the offline SMS was sent, an "OK: relay board back online" SMS follows |
| Temperature high | Either board reads `temp_high` or more | The reading is 1 °C below `temp_high` |
| Temperature low | Either board reads `temp_low` or less | The reading is 1 °C above `temp_low` |

The same alert sends at most one SMS every 15 minutes, so a value that hovers around a limit doesn't flood the phone. `GET /alerts` lists the alerts active now. With no phone number set, alerts are only printed on the serial monitor.

## How the link works

- **Addressing and encryption.** Each board adds the other as its only ESP-NOW peer, encrypted with `espnowKey`. Frames from any other device are dropped and counted as `dropped` in `GET /status`.
- **Channel.** ESP-NOW uses the radio on whatever channel WiFi is using. Two boards on the same access point are on the same channel.
- **Status messages.** Every 5 s, each board sends the other its sensor reading and uptime. The relay board also sends its relay states. It sends an extra status right after any relay change, whether the change came from HTTP, ESP-NOW or a pulse ending.
- **Commands.** The SMS board sends a relay command (on, off, toggle or pulse, for one relay or all). The relay board applies it and answers with a status. `POST /relay` on the SMS board waits up to 0.5 s for that status, so its response shows the relays as they really are.
- **Online.** A board counts its peer as online while statuses keep arriving. After 16 s with none (3 missed), the peer is offline.

### Timings

| What | Value | Where |
|------|-------|-------|
| Status interval | 5 s | `LINK_STATUS_INTERVAL_MS`, `link.h` |
| Peer offline after | 16 s | `LINK_PEER_TIMEOUT_MS`, `link.h` |
| Radio acknowledgement wait | 100 ms | `SEND_ACK_TIMEOUT_MS`, `link.cpp` |
| Sensor read interval | 3 s | `SENSOR_INTERVAL_MS`, `sensor.h` |
| Reading counts as missing after | 15 s | `SENSOR_STALE_MS`, `sensor.h` |
| Rules checked every | 1 s | `CONTROL_TICK_MS`, `control.cpp` |
| Rule resends a command after | 3 s | `COMMAND_RETRY_MS`, `control.cpp` |
| HTTP waits for the relay board's reply | 0.5 s | `RELAY_REPLY_TIMEOUT_MS`, `rest_api_sms_server.ino` |
| Same alert SMS at most every | 15 min | `ALERT_REPEAT_MS`, `control.cpp` |

### Message format

Packed little-endian structs, defined in `link.h`. Every message starts with a 3-byte header: magic `0xA7`, version `1`, type.

`LinkStatus` (type 1, 14 bytes), sent by both boards:

| Field | Type | Meaning |
|-------|------|---------|
| `uptimeS` | `uint32` | Seconds since boot |
| `relayCount` | `uint8` | 4 on the relay board, 0 on the SMS board |
| `relayMask` | `uint8` | Bit 0 = relay 1 on |
| `sensorOk` | `uint8` | 1 if the reading below is current |
| `temperatureC10` | `int16` | Temperature in 0.1 °C |
| `humidity10` | `uint16` | Humidity in 0.1 %RH |

`LinkCommand` (type 2, 9 bytes), sent by the SMS board only:

| Field | Type | Meaning |
|-------|------|---------|
| `relay` | `uint8` | 1-4, or 0 for all relays |
| `action` | `uint8` | 0 off, 1 on, 2 toggle, 3 pulse |
| `pulseMs` | `uint32` | Pulse length, 1-600000 ms (pulse only) |

If you change a struct, raise `LINK_VERSION` and flash both boards. A board drops messages with a different version.

## What happens when something fails

| Event | Relay board | SMS board |
|-------|-------------|-----------|
| Relay board reboots or loses power | All relays boot **off** | Marks it offline after 16 s, and sends the offline SMS. Once the board is back, rules switch their relays to the state they want |
| SMS board reboots or loses power | Relays **stay as they are**. `GET /sensor` shows the controller offline | Rules resume from the relay states the relay board reports, without switching anything until a threshold is crossed |
| A sensor fails or is unplugged | `ok: false` after 15 s | Rules using that sensor turn their relay off. Temperature alerts for it stay as they were until readings return |
| WiFi access point goes down | Retries every 10 s. Relays stay as they are | Rules keep running if the link still works. The link may drop if a board moves to another channel |
| Link lost (out of range, wrong key) | Relays stay as they are | Offline alert. `POST /relay` returns `504`. Rules can't switch anything until the link is back, then act on fresh readings |

The relay board has no failsafe of its own. If the SMS board dies while a rule has a heater on, the heater stays on until the SMS board returns or someone switches it on the relay board. For loads where that matters, add a hardware thermostat or a timer.

## Troubleshooting

Start with the serial monitor (`make monitor`) on both boards and `make status IP=<sms-board-ip>`.

| Symptom | Likely cause | Fix |
|---------|--------------|-----|
| `ESP-NOW: set peerMac in secrets.h ...` | `peerMac` is still all zeros | [Pair the boards](#first-time-setup) |
| `ESP-NOW: espnowKey in secrets.h must be 16 characters` | Key too short or too long | Use exactly 16 characters |
| `relay_board_online: false`, and `send_failed` keeps rising | The relay board isn't receiving: wrong `peerMac`, other channel, powered off or out of range | Check both `channel` values in the boot line match, and that each `peerMac` is the *other* board's MAC |
| `send_failed` stays low but `received` stays at 0 | The relay board's statuses don't reach this board: its `peerMac` is wrong, or the keys differ | Re-check the relay board's `peerMac` and set the same `espnowKey` on both |
| `dropped` rising | Frames from another device, or a firmware version mismatch | Flash both boards from the same code |
| `POST /relay` returns `504` | Relay board offline | As above |
| `POST /relay` returns `409` | The relay has an enabled rule | `POST /rule` with `{"relay": N, "enabled": false}` |
| `DHT22: read failed ...` | Wiring, wrong pin, or a bare sensor without a pull-up | Check VCC/DATA/GND and the pin in the sketch |
| A relay keeps switching back | A rule owns it | Disable the rule, or change it on the SMS board |
| No alert SMS | No phone set, the same alert sent one recently (15 min), or the modem has no network | `GET /alerts`, then `GET /status` for `failed`, and the modem logs on the serial monitor |

## Limits and security

- Neither HTTP API has authentication. Anyone on the WiFi network can switch relays, change rules and send SMS. Keep both boards on a trusted network.
- ESP-NOW frames are encrypted with `espnowKey` and accepted from one MAC only. Keep `secrets.h` out of git, and change the key if it leaks.
- Both boards must stay on the same WiFi channel. An access point that changes channel by itself, or a mesh network that moves one board to another node, can break the link.
- One relay board and one SMS board. Adding more boards would need more peers and a `relay board id` in the messages.
- Range is about the same as WiFi between the two boards. ESP-NOW doesn't go through the access point.

## Relay link vs weather nodes

| | Relay board | Weather nodes |
|---|---|---|
| How they find the SMS board | `peerMac` set by hand on both sides | Broadcast `HELLO` on each channel until the SMS board answers |
| Needs WiFi settings | Yes, same network as the SMS board | No |
| Protection | ESP-NOW encryption (`espnowKey`) | HMAC signature on every message (`nodeKey`), replay check |
| How many | One | Up to 16 |
| Identified by | Its MAC in `secrets.h` | Its factory MAC as an ID, mapped to a location in the SMS board's registry |

## Changing the shared code

`link.*` and `sensor.*` are used by both boards here (and `sensor.*` by the weather nodes too). Arduino only compiles files inside a sketch's folder, so each sketch has a copy. The master copies are in [shared/](shared/): edit them there, then run `shared/sync.sh` to update the sketches. See [shared/README.md](shared/README.md).

```bash
shared/sync.sh                                   # copy into the sketches
cd relay_board_api_server && make check-shared   # "shared files match"
```

| File | Purpose |
|------|---------|
| `link.h`, `link.cpp` | Message formats, encrypted peer setup, sending with acknowledgement, the latest status from the peer, the command queue |
| `sensor.h`, `sensor.cpp` | Background task that reads the DHT22 and caches the last good reading |
| `rest_api_sms_server/control.h`, `control.cpp` | Rules, alerts, NVS storage (SMS board only) |
