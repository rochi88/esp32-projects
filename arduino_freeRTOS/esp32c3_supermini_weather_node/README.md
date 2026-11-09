# ESP32-C3 SuperMini weather node

ESP32 firmware (Arduino + FreeRTOS) for a small sensor node. It measures temperature and humidity with a DHT22 and ammonia (NH3) with an MQ-137, and sends a reading every 10 s over ESP-NOW to [rest_api_sms_server](../rest_api_sms_server/). The SMS board can SMS you when NH3 gets too high or a node goes quiet.

- No WiFi network or IP address: the node only talks ESP-NOW, and finds the SMS board by itself.
- Each node is known by a **unique ID**, its chip's factory MAC. The SMS board keeps a registry that maps each ID to a name and a location.
- Up to 16 nodes per SMS board.

## Contents

- [Hardware](#hardware)
- [Wiring](#wiring)
- [Setup](#setup)
- [Node ID and location](#node-id-and-location)
- [How the node finds the SMS board](#how-the-node-finds-the-sms-board)
- [NH3 calibration](#nh3-calibration)
- [LED and serial commands](#led-and-serial-commands)
- [Troubleshooting](#troubleshooting)
- [Files](#files)

## Hardware

- Board: **ESP32-C3 SuperMini** (ESP32-C3, 4MB flash, native USB-C)
- Arduino board: **ESP32C3 Dev Module**, USB CDC On Boot **Enabled** (the Makefile sets both)
- **DHT22 / AM2302** module (3 pins: VCC, DATA, GND)
- **MQ-137** NH3 module (4 pins: VCC, GND, DO, AO), plus resistors of **20 kΩ** and **10 kΩ** (two 10 kΩ in series make the 20 kΩ)
- A **5V USB supply of at least 500 mA**. The MQ-137 heater draws about 150 mA all the time.

## Wiring

| Function   | GPIO | Define    |
|------------|------|-----------|
| DHT22 DATA | 10   | `PIN_DHT` |
| MQ-137 AO  | 3    | `PIN_NH3` (through the divider) |
| LED        | 8    | `PIN_LED` (on-board, lit when LOW) |

```text
 DHT22 module                 ESP32-C3 SuperMini
   VCC ─────────────────────── 3V3
   DATA ────────────────────── GPIO 10
   GND ─────────────────────── GND

 MQ-137 module
   VCC ─────────────────────── 5V
   GND ─────────────────────── GND
   DO   (not connected)
   AO ──── 20 kΩ ──┬────────── GPIO 3
                   │
                 10 kΩ
                   │
                  GND
```

- **The divider is required.** AO swings up to 5 V and the C3's pins take at most 3.3 V, with the ADC reading up to about 2.5 V. The 20k/10k divider scales AO to a third, at most 1.67 V. If you use other resistors, change `NH3_DIVIDER` in the sketch to (Rtop + Rbottom) / Rbottom.
- The MQ-137 heater runs from **5V**, the USB supply pin. The DHT22 runs from **3V3**.
- 3-pin DHT22 modules have a pull-up on board. A bare 4-pin sensor needs 10 kΩ from DATA to 3.3V.
- Avoid GPIO 2, 8 and 9 for other wiring: they are strapping pins (8 is also the LED, 9 the BOOT button). ADC readings only work on GPIO 0-4.

## Setup

1. **Toolchain:** `make setup-env` installs arduino-cli, the ESP32 core and the DHT library.
2. **Key:** copy `secrets.h.example` to `secrets.h` and set `nodeKey`. It must match `nodeKey` in the SMS board's `secrets.h`, and be at least 16 characters. It's the same key for every node.
3. **Flash:** `make flash` compiles, uploads and opens the serial monitor. If the upload can't connect, hold **BOOT** while plugging the board in, then try again.
4. **Note the ID** the node prints at boot (or run `make id`, which works without flashing):

   ```text
   === Weather node (ESP32-C3 SuperMini) ===
   ID: 246f28aabbcc  <- register this node's location on the SMS board with POST /node
   ESP-NOW: joined controller 7c9ebd112233 on channel 6
   ```

5. **Register its location** on the SMS board (next section).
6. **Calibrate NH3** once the sensor has run for a day ([NH3 calibration](#nh3-calibration)).

The SMS board must be running and connected to WiFi. The node finds its channel by itself.

## Node ID and location

### The ID

The node's ID is the chip's **factory MAC address**, read from eFuse: 12 hex digits such as `246f28aabbcc`.

- **Unique:** Espressif burns a different one into every chip.
- **Permanent:** it survives reflashing and `make erase`, and is the same whatever firmware runs.
- **Readable without the firmware:** `make id` reads it over USB. It's also the MAC address the node sends from.
- **Trusted:** the ID is inside the signed message, so a device without `nodeKey` can't pretend to be another node.

Write the ID on a label on the node's case: it's how you'll find the node in `GET /nodes`.

### The location

An ID says *which chip* it is, not *where it is*. Where it is is something you tell the SMS board once, and the SMS board keeps it in a registry: ID → name, location, coordinates, alert limits. From then on every reading, every `GET /nodes` entry and every SMS alert carries the location.

```bash
IP=<sms-board-ip>

# New nodes appear here with "registered": false as soon as they join
curl http://$IP/nodes

# Register one: name, location text, optional GPS coordinates and alert settings
curl -X POST http://$IP/node -H 'Content-Type: application/json' -d '{
  "id": "246f28aabbcc",
  "name": "Shed 2",
  "location": "Poultry shed 2, north wall",
  "lat": 23.810331, "lon": 90.412521,
  "nh3_high": 25,
  "offline_alert": true
}'

# Look up where a node is from its ID
curl "http://$IP/node?id=246f28aabbcc"
```

```json
{"id": "246f28aabbcc", "registered": true, "name": "Shed 2", "location": "Poultry shed 2, north wall",
 "lat": 23.810331, "lon": 90.412521, "nh3_high": 25, "offline_alert": true,
 "online": true, "mac": "24:6F:28:AA:BB:CC", "rssi": -61, "age_ms": 3200, "interval_s": 10, "joins": 1, "readings": 42,
 "uptime_s": 431, "temperature": 27.4, "humidity": 61.2,
 "nh3": {"state": "ok", "mv": 1840, "ppm": 8.6, "ratio": 1.912}, "alerts": []}
```

An SMS alert then reads: `Alert: NH3 31.5 ppm at Shed 2 (Poultry shed 2, north wall), limit 25.0 ppm`.

Moving a node just means updating its registry entry, with no reflash. Replacing a broken node means registering the new chip's ID with the same location, and removing the old one. The full API is in the [SMS board's README](../rest_api_sms_server/README.md#weather-nodes).

`rssi` is the signal strength at the SMS board, in dBm. It helps when placing a node (stronger than -80 dBm is comfortable), but it is not a position.

## How the node finds the SMS board

The relay board and the SMS board are paired by hand with each other's MAC. Weather nodes need no pairing: they **broadcast to find the SMS board**, then switch to unicast.

```text
 node                                         SMS board
  │── HELLO, broadcast on channel 1, 2, ... ──►│  signed with nodeKey, carries the node's ID
  │◄──────────────── HELLO_ACK, unicast ───────│  the SMS board's MAC, its channel, a new session
  │── READING, unicast, every 10 s ───────────►│  signed, session + rising sequence number
  │◄──────────────── REJOIN (only if needed) ──│  the SMS board doesn't know the session: it rebooted
```

1. **Discovery (broadcast).** The node doesn't know the SMS board's MAC or WiFi channel. It broadcasts a `HELLO` on the channel that worked last time, then on channels 1-13, waiting 150 ms on each, until the SMS board answers. A full sweep takes about 2 s. It repeats every 5 s until it finds the board, with the LED blinking fast.
2. **Readings (unicast).** After the answer, the node sends each reading straight to the SMS board's MAC. Unicast frames are acknowledged by the receiving radio, so the node knows whether each reading arrived. After 3 misses in a row it goes back to discovery.
3. **Refresh.** Every 10 minutes the node says `HELLO` again and gets a new session, and it rejoins right away if the SMS board sends `REJOIN` (after the SMS board restarts).

Why not broadcast everything: broadcasts can't be encrypted, get no acknowledgement, and reach every ESP-NOW device in range. Discovery is the only part that needs them.

### Security

ESP-NOW encryption is limited to 7 peers, too few for a fleet of nodes. Instead, every message carries an HMAC-SHA256 tag made with `nodeKey`, and the SMS board drops anything with a wrong tag. Each reading also carries the session from the last `HELLO_ACK` and a sequence number that must keep rising, so a recorded reading can't be replayed later. Readings aren't secret (anyone nearby can read them), but they can't be forged or replayed without the key.

All nodes share one `nodeKey`. Anyone who gets it from one node's flash can pose as any node, so treat it like a WiFi password and change it on every device if a node is lost.

## NH3 calibration

The MQ-137 measures NH3 as a change in its resistance (Rs). Converting that to ppm needs R0, the sensor's own reference resistance, so each sensor must be calibrated once. Until then the node reports the sensor voltage, with `"state": "uncalibrated"` and no ppm.

1. Power the node for at least **24 hours** the first time (a new MQ sensor's output drifts while it burns in), or at least **3 minutes** if it has been used before.
2. Put it in **clean air**: outdoors, away from animals, fertiliser and exhausts.
3. Open the serial monitor (`make monitor`) and type `calibrate`, then Enter:

   ```text
   NH3: calibrated, R0 = 3.412 (saved)
   ```

R0 is saved in the node's flash and survives reboots and reflashing, but `make deploy-clean` and `make erase` wipe it. `uncalibrate` clears it.

Readings are estimates (roughly ±30%) from the datasheet curve. They are good for "ammonia is rising, ventilate", not as a safety instrument. Humidity and temperature also shift the reading. For an MQ-135 instead of an MQ-137, change the curve constants in `nh3.h`.

The first 3 minutes after power-on are reported as `"state": "warming"`, and NH3 alerts ignore them.

## LED and serial commands

| LED | Meaning |
|-----|---------|
| Fast blink | Looking for the SMS board |
| Short flash every 10 s | Reading sent and received |
| Off | Joined, between readings |

Serial monitor (`make monitor`, 115200 baud), type a command and press Enter:

| Command | Does |
|---------|------|
| `info` | ID, SMS board, channel, send counts, current readings |
| `calibrate` | Take the current NH3 reading as clean air and save R0 |
| `uncalibrate` | Forget R0 |
| `rejoin` | Look for the SMS board again now |

## Troubleshooting

| Symptom | Likely cause | Fix |
|---------|--------------|-----|
| LED keeps blinking fast, `no controller on any channel` | SMS board off or out of range, different `nodeKey`, or the SMS board's `nodeKey` is too short | Check the SMS board's serial monitor shows `Nodes: listening for weather nodes`, and that both keys match |
| Joins, then `controller not answering, searching again` | Weak signal | Move the node closer, check `rssi` in `GET /nodes` |
| `nodeKey in secrets.h must be at least 16 characters` (node stops) | Key too short | Use a longer key on all devices |
| `DHT22: read failed` | Wiring, or a bare sensor without pull-up | VCC to 3V3, DATA to GPIO 10, GND |
| `NH3: sensor output ... out of range` | AO not connected, divider missing, or heater not powered | Check the 5V supply and the divider |
| `"nh3": {"state": "uncalibrated"}` | No R0 yet | [Calibrate](#nh3-calibration) |
| Upload fails, port missing | Board not in download mode | Hold BOOT while plugging in, then `make deploy` |
| No serial output | Monitor opened before USB came up | Reset the board, or type `info` |

## Files

| File | Purpose |
|------|---------|
| `esp32c3_supermini_weather_node.ino` | Pins, the send loop, LED, serial commands |
| `node_link.h`, `node_link.cpp` | Finding the SMS board (broadcast HELLO), sending signed readings |
| `nh3.h`, `nh3.cpp` | MQ-137 reading task, ppm conversion, calibration in NVS |
| `node_protocol.h`, `node_protocol.cpp` | Message formats, signing, the node ID (shared with `rest_api_sms_server`) |
| `sensor.h`, `sensor.cpp` | DHT22 reading task (shared) |
| `secrets.h` | `nodeKey` (gitignored; copy from `secrets.h.example`) |
| `scripts/`, `Makefile` | Toolchain setup, build, flash, `make id` |

Shared files are edited in [../shared/](../shared/) and copied in with `../shared/sync.sh`. `make check-shared` checks they match.
