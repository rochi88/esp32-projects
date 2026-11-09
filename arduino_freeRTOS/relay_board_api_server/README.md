# Relay board API server

ESP32 firmware (Arduino + FreeRTOS) that exposes a 4-channel relay board over a JSON REST API on port 80.

It also reads a DHT22 / AM2302 temperature/humidity sensor, and takes relay commands over ESP-NOW from [rest_api_sms_server](../rest_api_sms_server/), which can switch the relays from temperature/humidity rules. For setup of the two boards together, see **[espnow_relay_sms.md](../espnow_relay_sms.md)**.

## Hardware

- Module: **ESP32-WROOM-32E** (ESP32-D0WD-V3, rev v3.1, 4MB flash)
- Arduino IDE board: **ESP32 Dev Module**, Flash Size **4MB (32Mb)**

## Pin assignment

| Function   | GPIO | Define       |
|------------|------|--------------|
| Relay 1    | 32   | `PIN_RELAY1` |
| Relay 2    | 33   | `PIN_RELAY2` |
| Relay 3    | 25   | `PIN_RELAY3` |
| Relay 4    | 26   | `PIN_RELAY4` |
| Status LED | 23   | `PIN_LED`    |
| DHT22 DATA | 27   | `PIN_SENSOR` |

DHT22 / AM2302 module: VCC to 3.3V, DATA to GPIO 27, GND to GND. 3-pin modules have a pull-up on board. A bare 4-pin sensor needs 10 kΩ from DATA to 3.3V, and its pin 3 stays unconnected.

Relays are driven active HIGH by default. If your board switches on a LOW signal, change `RELAY_ACTIVE_LEVEL` in the sketch.

Status LED: blinks while WiFi is connecting or reconnecting, stays on once connected.

## Behaviour

- All relays are forced OFF at boot, before WiFi starts.
- A pulse (`pulse_ms`) uses a per-relay FreeRTOS one-shot timer; any later on/off/toggle on that relay cancels it.
- If WiFi drops, the board retries every 10 s. Relay states are kept.
- The DHT22 is read every 3 s by a background task.
- Over ESP-NOW, the board takes relay commands from `rest_api_sms_server` and reports its relay states and sensor reading every 5 s and right after any change, whether the change came from HTTP, ESP-NOW or a pulse ending. See [ESP-NOW link](#esp-now-link).

## ESP-NOW link

This board and `rest_api_sms_server` talk over encrypted ESP-NOW. The SMS board is the controller: it switches the relays and can run temperature/humidity rules on them. [espnow_relay_sms.md](../espnow_relay_sms.md) covers the whole system, including what happens when a board fails and troubleshooting.

1. Connect both boards to the **same WiFi network**. ESP-NOW shares the radio with WiFi, so both must be on the same channel.
2. Flash both boards and read each board's MAC from its serial monitor: `ESP-NOW: this board AA:BB:CC:DD:EE:FF, ...`.
3. In this board's `secrets.h`, set `peerMac` to the SMS board's MAC. In the SMS board's `secrets.h`, set it to this board's MAC.
4. Set the same 16-character `espnowKey` on both, then flash both again.

`GET /sensor` shows `"controller": {"online": true, ...}` once the link works. Relays with a rule on the SMS board are switched back by that rule if you change them here.

If the SMS board goes offline, the relays stay as they are. This board has no failsafe of its own.

`link.h/.cpp` and `sensor.h/.cpp` are copies of the files in [../shared/](../shared/). Edit them there and run `../shared/sync.sh`. `make check-shared` checks the copies match.

## Partitions

`partitions.csv` in the sketch folder replaces the board's default table (Arduino-ESP32 core 2.x+ picks it up automatically). It targets the module's **4MB flash**:

| Name     | Type | SubType  | Offset   | Size   |
|----------|------|----------|----------|--------|
| nvs      | data | nvs      | 0x9000   | 20 KB  |
| factory  | app  | factory  | 0x10000  | 2 MB   |
| spiffs   | data | spiffs   | 0x210000 | 1.9 MB |
| coredump | data | coredump | 0x3F0000 | 64 KB  |

No OTA: a single factory app and no `otadata`, so the bootloader always boots `factory`. `spiffs` can hold either SPIFFS or LittleFS. Changing the table requires a full erase (`make deploy-clean`), which also wipes NVS.

## Setup

1. Copy `secrets.h.example` to `secrets.h` and fill in your WiFi credentials and the ESP-NOW settings (`secrets.h` is gitignored).
2. Install the **ArduinoJson** library (v6 or v7) and the **DHT sensor library** (Adafruit).
3. Select **ESP32 Dev Module** with Flash Size **4MB**, then upload.
4. Read the IP address from the serial monitor (115200 baud).

### Flashing mode (IO0 jumper)

The board has no auto-reset circuit; boot mode is set by a jumper from GPIO0 to GND.

| Jumper IO0–GND | Boot message                         | Mode                      |
|----------------|--------------------------------------|---------------------------|
| On             | `boot:0x3 (DOWNLOAD_BOOT ...)`       | Waits for upload          |
| Off            | `boot:0x13 (SPI_FAST_FLASH_BOOT)`    | Runs the firmware         |

1. Fit the jumper, power-cycle, run `make deploy`.
2. Remove the jumper, power-cycle (or press EN/RST).

Power the board from its own supply input, not the USB-TTL adapter's 3.3V pin, otherwise the brownout detector resets it at boot (`E BOD: Brownout detector was triggered`). Connect only TX, RX and GND to the adapter.

### Command line (arduino-cli)

Same layout as `esp32-bdshare`: `scripts/setup_env.sh` checks and installs the toolchain, `scripts/deploy.sh` compiles and flashes, and the Makefile wraps both.

```sh
cp secrets.h.example secrets.h   # then fill in WiFi and ESP-NOW details
make setup-env                   # install arduino-cli (~/.local/bin), esp32 core, ArduinoJson, DHT library
make check-env                   # same checks, install nothing
make compile                     # build into build/
make deploy                      # compile + upload (first /dev/ttyUSB*, or PORT=...)
make flash                       # deploy + serial monitor
make flash-id                    # chip type + flash size
make erase                       # wipe flash (after changing partitions.csv)

make status                      # GET /relays (IP defaults to 192.168.1.245)
make relay-on ID=2               # also relay-off, relay-toggle, relay ID=2
make relay-pulse ID=3 MS=500     # on, then off after 500 ms
make all-off                     # also all-on, all-toggle
make status IP=192.168.1.50      # other board address
make sensor                      # GET /sensor: this board's DHT22 + the SMS board's
make check-shared                # shared files match arduino_freeRTOS/shared/
```

## API

| Method | Endpoint      | Body / Query                                    | Description                                          |
|--------|---------------|-------------------------------------------------|------------------------------------------------------|
| GET    | `/relays`     | –                                               | State of all relays                                  |
| POST   | `/relays`     | `{"state": "on" \| "off" \| "toggle"}`          | Set all relays                                       |
| GET    | `/relay?id=N` | `id` = 1–4                                      | State of one relay                                   |
| POST   | `/relay`      | `{"id": N, "state": "on" \| "off" \| "toggle"}` | Set one relay (`state` may also be `true`/`false`)   |
| POST   | `/relay`      | `{"id": N, "pulse_ms": 500}`                    | Turn relay on, then off after `pulse_ms` (1–600000)  |
| GET    | `/sensor`     | –                                               | This board's DHT22 and the controller's, over ESP-NOW |

Errors return `400` (bad input) or `404` (unknown path) with a JSON `error` field.

### Examples

```sh
curl http://<ip>/relays
curl "http://<ip>/relay?id=2"
curl -X POST http://<ip>/relay  -H 'Content-Type: application/json' -d '{"id": 1, "state": "on"}'
curl -X POST http://<ip>/relay  -H 'Content-Type: application/json' -d '{"id": 3, "pulse_ms": 1000}'
curl -X POST http://<ip>/relays -H 'Content-Type: application/json' -d '{"state": "off"}'

# form / query fields work too (no JSON header needed)
curl -X POST http://<ip>/relay -d 'id=1&state=on'
curl -X POST "http://<ip>/relay?id=2&pulse_ms=500"
```

Without `-H 'Content-Type: application/json'`, `curl -d` sends the body as a form, and the ESP32 WebServer drops a JSON body sent that way.

### Responses

Single relay:

```json
{"id": 1, "pin": 32, "state": "on"}
```

All relays:

```json
{"relays": [
  {"id": 1, "pin": 32, "state": "on"},
  {"id": 2, "pin": 33, "state": "off"},
  {"id": 3, "pin": 25, "state": "off"},
  {"id": 4, "pin": 26, "state": "off"}
]}
```

Sensor (`temperature` in °C, `humidity` in %RH; `age_ms` is the time since the last good reading):

```json
{"local": {"ok": true, "temperature": 27.4, "humidity": 61.2, "age_ms": 1200},
 "controller": {"online": true, "ok": true, "temperature": 26.9, "humidity": 58.0, "age_ms": 3100}}
```

Error:

```json
{"error": "id must be 1-4"}
```

The API has no authentication, so anyone on the network can switch the relays.

## Tasks

| Task | Core | Does |
|------|------|------|
| Arduino `loop()` | 1 | HTTP server |
| WiFi status | any | Status LED, WiFi reconnect |
| ESP-NOW link | 1 | Applies commands from the SMS board, sends this board's status |
| Sensor | 1 | Reads the DHT22 every 3 s |
| Timer service | any | Ends relay pulses |

## Files

| File | Purpose |
|------|---------|
| `relay_board_api_server.ino` | Relays, pulses, HTTP API, ESP-NOW command handling, WiFi |
| `link.h`, `link.cpp` | ESP-NOW messages to and from the SMS board (shared) |
| `sensor.h`, `sensor.cpp` | DHT22 reading task (shared) |
| `secrets.h` | WiFi and ESP-NOW settings (gitignored; copy from `secrets.h.example`) |
| `partitions.csv` | Flash layout |
| `scripts/`, `Makefile` | Toolchain setup, build, flash, API shortcuts |
