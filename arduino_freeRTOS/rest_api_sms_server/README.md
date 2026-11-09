# Rest API SMS Server

ESP32 firmware (Arduino + FreeRTOS) that sends an SMS through a SIM800 modem when it gets an HTTP request on port 80.

It is also the controller for the other boards, over ESP-NOW:

- [relay_board_api_server](../relay_board_api_server/): it switches the relays, runs temperature/humidity rules on them, and sends SMS alerts. Setup of the two boards together: **[espnow_relay_sms.md](../espnow_relay_sms.md)**.
- [esp32c3_supermini_weather_node](../esp32c3_supermini_weather_node/): up to 16 DHT22 + NH3 sensor nodes. It keeps a registry of each node's ID and location, and sends SMS alerts that say where the problem is. See [Weather nodes](#weather-nodes).

This board and the relay board each have a DHT22 / AM2302 temperature/humidity sensor too.

## Hardware

- Module: **ESP32-WROVER-B** (ESP32-D0WD, 4MB flash, 8MB PSRAM)
- Arduino IDE board: **ESP32 Wrover Module**, Partition Scheme **Custom**
- Sensor: **DHT22 / AM2302** temperature/humidity module (3 pins: VCC, DATA, GND)

## DHT22 connection

| DHT22 pin  | T-Call pin | Notes                                     |
|------------|------------|-------------------------------------------|
| VCC (+)    | 3V3        | 3.3V, not 5V                              |
| DATA (out) | GPIO 18    | `SENSOR_PIN` in `rest_api_sms_server.ino` |
| GND (−)    | GND        |                                           |

```text
 DHT22 module           LilyGo T-Call
 ┌──────────┐
 │      VCC ├──────────── 3V3
 │     DATA ├──────────── IO18
 │      GND ├──────────── GND
 └──────────┘
```

- 3-pin modules have a pull-up resistor on board, so no other parts are needed.
- A bare 4-pin sensor (no module board) needs a 10 kΩ resistor from DATA to 3.3V. Its pin 3 stays unconnected.
- Keep the wire under about 1 m. Longer runs need a stronger pull-up (4.7 kΩ).
- To use another pin, change `SENSOR_PIN`. Don't use the pins this board already uses: modem 4, 5, 23, 26, 27, I2C 21, 22 (power chip), LED 13, PSRAM 16, 17. Avoid the input-only pins 34-39 too, because the DHT22 data line is driven both ways.

At boot the serial monitor shows `DHT22: 26.9 C, 58.0 %RH` once readings work, or `DHT22: read failed, check wiring (VCC 3.3V, DATA, GND)` if they don't. `make sensors IP=<ip>` shows the reading over HTTP.

## Setup

1. Copy `secrets.h.example` to `secrets.h` and fill in your WiFi network, the relay board link settings (see [ESP-NOW link](#esp-now-link)) and `nodeKey` for weather nodes (see [Weather nodes](#weather-nodes)).
2. Select your board model at the top of `modem.cpp`.
3. Run `make setup-env` to install the toolchain and libraries.
4. Run `make deploy-clean` for the first upload, then `make flash` to upload and watch the serial monitor.

Run `make help` for the other targets. The relay shortcuts take this board's IP:

```sh
make status IP=<ip>              # SMS counts + ESP-NOW link
make relays IP=<ip>              # relay states reported by the relay board
make relay-on IP=<ip> ID=2       # also relay-off, relay-toggle
make relay-pulse IP=<ip> ID=3 MS=500
make all-off IP=<ip>
make sensors IP=<ip>             # both boards' DHT22
make rules IP=<ip>
make alerts IP=<ip>
make nodes IP=<ip>               # weather nodes: ID, location, last reading
make node IP=<ip> NODE=246f28aabbcc
make check-shared                # shared files match arduino_freeRTOS/shared/
```

## Status LED

The board's LED (GPIO 13 on the T-Call V1.3) shows network activity:

| LED | Meaning |
| --- | ------- |
| Slow blink | WiFi not connected |
| Off | WiFi connected, idle |
| Short flash | Request received |
| Fast blink | SMS being sent |

This is separate from the modem's own network LED, which the firmware doesn't control.

## ESP-NOW link

This board and `relay_board_api_server` talk over encrypted ESP-NOW. Each one sends the other a status every 5 s, with its sensor reading (and, from the relay board, its relay states). The relay board also sends one right after any relay change. The relay board counts as offline after 16 s without a status.

1. Connect both boards to the **same WiFi network**. ESP-NOW shares the radio with WiFi, so both must be on the same channel.
2. Flash both boards and read each board's MAC from its serial monitor: `ESP-NOW: this board AA:BB:CC:DD:EE:FF, ...`.
3. In each board's `secrets.h`, set `peerMac` to the **other** board's MAC.
4. Set the same 16-character `espnowKey` on both, then flash both again.

No serial cable handy? The MAC ESP-NOW uses is the board's WiFi MAC. This board shows its own in `GET /status` (`espnow.mac`). For either board, `ip neigh` on a PC on the same network lists the MAC next to its IP, after you've sent it one request (e.g. `curl http://<ip>/relays`).

`make status IP=<ip>` then shows `"relay_board_online": true`. If it doesn't, see [Troubleshooting](../espnow_relay_sms.md#troubleshooting). Both boards must be flashed after `secrets.h` changes: until then they still run with the old settings.

`link.h/.cpp`, `sensor.h/.cpp` and `node_protocol.h/.cpp` are copies of the files in [../shared/](../shared/). Edit them there and run `../shared/sync.sh`. `make check-shared` checks the copies match.

## Switching relays

Send an HTTP request to **this board**. It passes the command to the relay board over ESP-NOW, waits for the relay board to report back (up to 0.5 s), and answers with the relays' real states.

```text
your PC ──HTTP──► SMS board ──ESP-NOW──► relay board ──► relay
        ◄─JSON──            ◄─status───
```

### With curl

```bash
IP=<this-board-ip>                 # e.g. 192.168.1.124
J='Content-Type: application/json'

# One relay (id 1-4)
curl -X POST http://$IP/relay -H "$J" -d '{"id": 1, "state": "on"}'
curl -X POST http://$IP/relay -H "$J" -d '{"id": 1, "state": "off"}'
curl -X POST http://$IP/relay -H "$J" -d '{"id": 1, "state": "toggle"}'

# On for 2 seconds, then off by itself (1-600000 ms)
curl -X POST http://$IP/relay -H "$J" -d '{"id": 3, "pulse_ms": 2000}'

# All relays at once
curl -X POST http://$IP/relays -H "$J" -d '{"state": "on"}'
curl -X POST http://$IP/relays -H "$J" -d '{"state": "off"}'

# Current states, without changing anything
curl http://$IP/relays
```

The `Content-Type: application/json` header is required. Without it, `curl -d` sends a form and the board answers `missing JSON body`. `state` may also be `true` or `false`.

### With make

```bash
make relay-on     IP=<ip> ID=1
make relay-off    IP=<ip> ID=1
make relay-toggle IP=<ip> ID=1
make relay-pulse  IP=<ip> ID=3 MS=2000
make all-off      IP=<ip>
make relays       IP=<ip>
```

To skip `IP=` every time, set `IP ?= <this-board-ip>` near the top of the Makefile.

### The answer

```json
{"online": true, "age_ms": 0, "relays": [
  {"id": 1, "state": "on",  "rule": false},
  {"id": 2, "state": "off", "rule": false},
  {"id": 3, "state": "off", "rule": false},
  {"id": 4, "state": "off", "rule": false}]}
```

| Status | Meaning | What to do |
|--------|---------|------------|
| 200 | Done. `relays` shows the new states | – |
| 400 | Bad input: `id` not 1-4, `state` misspelled, `pulse_ms` out of range | Fix the request |
| 409 | The relay is controlled by a [rule](#relay-rules) (`"rule": true`) | `POST /rule {"relay": N, "enabled": false}` first |
| 504 | The relay board didn't answer over ESP-NOW | Check `GET /status`: `relay_board_online` should be `true`. If not, see [ESP-NOW link](#esp-now-link) |

`GET /relays` shows what the relay board last reported. It reports every 5 s and right after every change, including changes made on its own API. The relay board's own API (`http://<relay-board-ip>/relay`) still works too, but goes over WiFi directly instead of through this board.

## Relay rules

Each relay can have one rule that switches it from a temperature or humidity reading, with hysteresis. `sensor` is `local` (this board's DHT22) or `relay_board`.

```bash
# Fan on relay 1: on at 30 C or more, off at 28 C or less, from the relay board's sensor
curl -X POST http://<ip>/rule -H 'Content-Type: application/json' \
  -d '{"relay": 1, "enabled": true, "sensor": "relay_board", "metric": "temperature", "on_above": 30, "off_below": 28}'

# Heater on relay 2: on at 18 C or less, off at 20 C or more, from this board's sensor
curl -X POST http://<ip>/rule -H 'Content-Type: application/json' \
  -d '{"relay": 2, "enabled": true, "sensor": "local", "metric": "temperature", "on_below": 18, "off_above": 20}'

# Dehumidifier on relay 3: on at 70 %RH or more, off at 60 %RH or less
curl -X POST http://<ip>/rule -H 'Content-Type: application/json' \
  -d '{"relay": 3, "enabled": true, "metric": "humidity", "on_above": 70, "off_below": 60}'

# Turn a rule off; its settings are kept, and {"relay": 1, "enabled": true} turns it back on
curl -X POST http://<ip>/rule -H 'Content-Type: application/json' -d '{"relay": 1, "enabled": false}'
```

How rules behave:

- Rules run every second and are saved in NVS, so they survive a reboot.
- A relay with an enabled rule belongs to the rule. `POST /relay` and `POST /relays` return `409` for it, and a change made on the relay board's own API is switched back within a few seconds.
- If the rule's sensor has no good reading for 15 s, or the relay board is offline (for `relay_board` rules), the rule turns the relay **off**.
- A newly enabled rule starts from the relay's current state, so a reading between the two thresholds doesn't switch it.
- Disabling a rule leaves the relay as it is.
- After this board reboots, rules wait for the relay board's first status and start from the relay states it reports.

`GET /rules`:

```json
{"rules": [
  {"relay": 1, "enabled": true, "sensor": "relay_board", "metric": "temperature", "on_above": 30, "off_below": 28, "wants": "off"},
  {"relay": 2, "enabled": false, "sensor": "local", "metric": "temperature", "on_below": 18, "off_above": 20},
  {"relay": 3, "enabled": false},
  {"relay": 4, "enabled": false}]}
```

`wants` is the state the rule wants for the relay now. `POST /rule` answers with the same list, or `400` with an `error` explaining what's wrong.

## SMS alerts

One phone number gets an SMS when:

- the relay board stops answering over ESP-NOW (and again when it is back), or never answers in the first minute after boot
- either board's temperature reaches `temp_high` or `temp_low`. The alert clears 1 °C back inside the limit

The same alert sends at most one SMS every 15 minutes. Settings are saved in NVS. Keys you leave out keep their value, and `null` removes a limit.

```bash
curl -X POST http://<ip>/alerts -H 'Content-Type: application/json' \
  -d '{"phone": "+8801700000000", "temp_high": 40, "temp_low": 5, "offline": true}'
curl -X POST http://<ip>/alerts -H 'Content-Type: application/json' -d '{"temp_low": null}'
curl -X POST http://<ip>/alerts -H 'Content-Type: application/json' -d '{"phone": ""}'   # SMS alerts off
```

`GET /alerts`, and the answer to `POST /alerts`:

```json
{"phone": "+8801700000000", "temp_high": 40, "temp_low": 5, "offline": true, "active": ["relay_board_temp_high"]}
```

`active` can hold `relay_board_offline`, `local_temp_high`, `local_temp_low`, `relay_board_temp_high` and `relay_board_temp_low`.

## Weather nodes

[esp32c3_supermini_weather_node](../esp32c3_supermini_weather_node/) boards send a DHT22 + NH3 reading every 10 s. They find this board by broadcasting a `HELLO` over ESP-NOW on each WiFi channel until this board answers. They then send signed readings straight to it. There's nothing to pair: just set the same `nodeKey` on this board and every node.

```c
// secrets.h, here and on every node: at least 16 characters
const char nodeKey[] = "a-long-random-key-for-all-nodes";
```

At boot this board prints `Nodes: listening for weather nodes, this board's ID ...`.

### IDs and locations

Every node has a **unique ID**: its chip's factory MAC, e.g. `246f28aabbcc`. The node prints it at boot, and `make id` in the node's folder reads it over USB. A node shows up in `GET /nodes` with `"registered": false` the first time it joins. Register it to give the ID a name and a location. The registry is saved in NVS, so after that the location can be looked up from the ID at any time.

```bash
# Register or update a node. Keys you leave out keep their value; null clears a number
curl -X POST http://<ip>/node -H 'Content-Type: application/json' -d '{
  "id": "246f28aabbcc", "name": "Shed 2", "location": "Poultry shed 2, north wall",
  "lat": 23.810331, "lon": 90.412521, "nh3_high": 25, "offline_alert": true}'

# Where is node 246f28aabbcc, and what did it last report?
curl "http://<ip>/node?id=246f28aabbcc"

# All nodes: registered ones (seen or not), then unregistered ones heard since boot
curl http://<ip>/nodes

# Remove a node from the registry
curl -X POST http://<ip>/node -H 'Content-Type: application/json' -d '{"id": "246f28aabbcc", "remove": true}'
```

| Field | Meaning |
|-------|---------|
| `id` | 12 hex digits. `24:6F:28:AA:BB:CC` is accepted too |
| `name` | Short name, up to 31 characters |
| `location` | Where it is, up to 63 characters |
| `lat`, `lon` | Optional coordinates, decimal degrees |
| `nh3_high` | SMS when NH3 reaches this many ppm, `null` = no NH3 alert |
| `offline_alert` | SMS when the node stops reporting (default `true`) |

Up to 16 nodes. `GET /node?id=...` returns `404` for an ID that is neither registered nor heard since boot. The node's README has an example response.

### Node alerts

Alerts go to the phone number in [/alerts](#sms-alerts), only for registered nodes, and each one names the node and its location:

| Alert | Raised when | Cleared when |
|-------|-------------|--------------|
| NH3 high | A warmed-up, calibrated reading reaches `nh3_high` | NH3 falls below 90% of `nh3_high` |
| Node offline | No reading for 3 intervals plus 5 s (35 s), or none in the first 2 minutes after boot | A reading arrives. If the offline SMS was sent, an "OK: ... reporting again" SMS follows |

```text
Alert: NH3 31.5 ppm at Shed 2 (Poultry shed 2, north wall), limit 25.0 ppm
Alert: weather node Shed 2 (Poultry shed 2, north wall) stopped reporting
```

As with the other alerts, the same alert sends at most one SMS every 15 minutes.

### Message checks

ESP-NOW encryption is limited to 7 peers, so node messages are signed instead. Each carries an HMAC-SHA256 tag made with `nodeKey`, and anything with a wrong tag is ignored. Readings must carry the session this board gave the node and a rising sequence number, so a recorded reading can't be replayed. After this board restarts it doesn't know any sessions: it answers the next reading with `REJOIN`, and the node joins again within one interval. Details are in [node_protocol.h](node_protocol.h).

## Partitions

`partitions.csv` targets the module's **4MB flash**:

| Name     | Type | SubType  | Offset   | Size    |
| -------- | ---- | -------- | -------- | ------- |
| nvs      | data | nvs      | 0x9000   | 20 KB   |
| factory  | app  | factory  | 0x10000  | 3968 KB |
| coredump | data | coredump | 0x3F0000 | 64 KB   |

There is no OTA or filesystem, so nearly all the flash is available to the app. Changing the table requires a full erase (`make deploy-clean`), which also wipes data saved on the board.

## Checking the PSRAM

`esptool` can't see PSRAM, so the firmware prints it at boot. Run `make monitor` and reset the board:

```text
PSRAM: 8192 KB (heap 3840 KB + himem 4352 KB), free heap 3837 KB
```

The first number is the chip size, so an 8MB chip shows 8192 KB. The ESP32 only maps about 4MB at a time, so `ESP.getPsramSize()` shows about 4MB even on an 8MB chip, and the rest is bank-switched (himem). `PSRAM: not found` means the chip wasn't detected, or the firmware wasn't built for the Wrover board. GPIO 16 and 17 are used by the PSRAM and aren't available for other wiring.

## Used library

- [ArduinoJSON](https://github.com/bblanchon/ArduinoJson) 7
- [TinyGSM](https://github.com/vshymanskyy/TinyGSM)
- [StreamDebugger](https://github.com/vshymanskyy/StreamDebugger)
- [DHT sensor library](https://github.com/adafruit/DHT-sensor-library) (Adafruit)
- [AXP202X_Library](https://github.com/lewisxhe/AXP202X_Library) (AXP192 boards only)

## API

### `POST /data`

Sends `Hello from <IMEI>` to the phone number in `sensor`: an optional `+` and 3 to 15 digits.

```bash
curl -X POST http://<device-ip>/data -H 'Content-Type: application/json' -d '{"sensor": "+8801700000000"}'
```

The `Content-Type` header is required: without it, `curl` sends a form and the request is rejected as a missing JSON body.

| Status | Body | Meaning |
| -------- | ------ | --------- |
| 202 | `{"status": "queued"}` | SMS queued. It hasn't been sent yet |
| 400 | `{"error": "..."}` | Missing body, invalid JSON or invalid phone number |
| 503 | `{"error": "SMS queue full"}` | 8 SMS already waiting, try again later |

The API has no authentication, so anyone on the network can send SMS through it, switch the relays, change rules and edit the node registry.

### `GET /status`

Counts since boot, because a queued SMS can still fail, and the ESP-NOW link:

```json
{"queued": 0, "sent": 3, "failed": 1,
 "espnow": {"mac": "AA:BB:CC:DD:EE:FF", "relay_board_online": true, "sent": 120, "send_failed": 0, "received": 118, "dropped": 0}}
```

### Relay board and weather node endpoints

| Method | Endpoint   | Body                                            | Description |
|--------|------------|-------------------------------------------------|-------------|
| GET    | `/relays`  | –                                               | Relay states last reported by the relay board |
| POST   | `/relay`   | `{"id": N, "state": "on" \| "off" \| "toggle"}` | Switch one relay (`state` may also be `true`/`false`) |
| POST   | `/relay`   | `{"id": N, "pulse_ms": 500}`                    | Relay on, then off after `pulse_ms` (1–600000) |
| POST   | `/relays`  | `{"state": "on" \| "off" \| "toggle"}`          | Switch all relays |
| GET    | `/sensors` | –                                               | DHT22 readings from both boards |
| GET    | `/rules`   | –                                               | Rules for relays 1–4, with `wants` = the state each enabled rule wants |
| POST   | `/rule`    | see [Relay rules](#relay-rules)                 | Set or disable one relay's rule |
| GET    | `/alerts`  | –                                               | Alert settings, and the alerts active now |
| POST   | `/alerts`  | see [SMS alerts](#sms-alerts)                   | Change alert settings |
| GET    | `/nodes`   | –                                               | Weather nodes: ID, name, location, online, last reading |
| GET    | `/node?id=ID` | –                                            | One weather node, looked up by its ID |
| POST   | `/node`    | see [Weather nodes](#weather-nodes)             | Register, update or remove a node's location and alerts |

`POST /relay` and `POST /relays` wait for the relay board's status after the command (up to 0.5 s), and answer with the relay states it reports:

```json
{"online": true, "age_ms": 0, "relays": [
  {"id": 1, "state": "on", "rule": false}, {"id": 2, "state": "off", "rule": true},
  {"id": 3, "state": "off", "rule": false}, {"id": 4, "state": "off", "rule": false}]}
```

| Status | Meaning |
| -------- | --------- |
| 200 | Done. The body shows the new relay states |
| 400 | Invalid input |
| 409 | The relay has an enabled rule |
| 504 | The relay board didn't answer: offline, on another WiFi channel, or a wrong `peerMac` / `espnowKey` |

`GET /sensors` (`temperature` in °C, `humidity` in %RH, `age_ms` = time since the last good reading):

```json
{"local": {"ok": true, "temperature": 26.9, "humidity": 58.0, "age_ms": 900},
 "relay_board": {"online": true, "ok": true, "temperature": 27.4, "humidity": 61.2, "age_ms": 2100}}
```

## Cores

| Core | Runs |
| ---- | ---- |
| 0 | WiFi and TCP/IP (set by the ESP32 core) |
| 1 | HTTP server, modem task, LED task, sensor task, control task (rules, alerts, ESP-NOW status), nodes task (weather node messages and alerts) |

The modem task sends queued SMS one at a time, so the HTTP server stays responsive during a send. It stays off core 0, where a task that keeps the CPU busy for 5 s resets the board.

## Files

| File | Purpose |
| ------ | --------- |
| `rest_api_sms_server.ino` | WiFi, PSRAM report, HTTP routes (SMS, relays, sensors, rules, alerts) and request validation |
| `modem.h`, `modem.cpp` | Modem start-up, SMS queue and the task that owns the modem |
| `status_led.h`, `status_led.cpp` | Network activity on the board's LED |
| `utilities.h` | Pins and power setup for each board model |
| `control.h`, `control.cpp` | Relay rules, SMS alerts, their NVS storage |
| `link.h`, `link.cpp` | ESP-NOW messages to and from the relay board (shared) |
| `sensor.h`, `sensor.cpp` | DHT22 reading task (shared) |
| `nodes.h`, `nodes.cpp` | Weather nodes: answering HELLOs, checking readings, the ID → location registry, node alerts |
| `node_protocol.h`, `node_protocol.cpp` | Weather node message formats, signing, IDs (shared) |
