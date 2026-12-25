# ESP32-S3 CAM: AI person watcher

A self-contained security watcher. A 5.8 GHz radar wakes the camera when
something moves, an on-chip neural network decides whether it's a **person**,
and confirmed detections raise an alert: a snapshot in the web UI, a webhook
(phone push via ntfy.sh works out of the box), the LED, and a flashing banner
on the OLED. No cloud is needed for the AI; it all runs on the ESP32-S3.

```
 radar OUT ──► wake AI ──► camera 320x240 RGB565 ──► 96x96 gray ──► TFLite Micro
                                     │                               person model
                                     └──► JPEG ──► live stream :81        │
                                                                          ▼
     OLED status + dithered thumbnail ◄── score ── confirm 3 frames ── alert ──► snapshot ring (web UI)
                                                                          ├──► webhook (ntfy / JSON)
                                                                          └──► LED
```

## Hardware

| Part | Notes |
|---|---|
| ESP32-S3 N16R8 OV3660 camera board | 16 MB flash, 8 MB octal PSRAM. Camera pins default to the common "ESP32-S3-CAM / S3-EYE" layout |
| 5.8 GHz radar module | any module with a digital motion OUT pin |
| 1.3" I2C OLED | SH1106 128x64 (an SSD1306 works too: set column offset 0) |

### Wiring

| Module pin | ESP32-S3 pin | Kconfig |
|---|---|---|
| Radar VCC | 5V (or 3V3; check your module's range) | |
| Radar GND | GND | |
| Radar OUT | **GPIO 14** | `WATCH_RADAR_GPIO` |
| OLED VCC | 3V3 | |
| OLED GND | GND | |
| OLED SDA | **GPIO 41** | `WATCH_OLED_SDA` |
| OLED SCL | **GPIO 42** | `WATCH_OLED_SCL` |
| (on-board LED) | GPIO 2 | `WATCH_LED_GPIO` |
| (on-board RGB LED, WS2812) | GPIO 48 | `WATCH_RGB_GPIO` |

These GPIOs are unused by the camera (4–18) and the octal PSRAM (35–37). If
your board labels differ, change the pins in `idf.py menuconfig` → *Person
Watcher*. The radar output is 3.3 V logic on the common modules. If yours
outputs 5 V, put a divider (e.g. 10k/20k) in front of the GPIO.

Mount the radar so it faces the same area as the camera. Microwave radar
passes through thin plastic, wood and drywall, so it can also trigger on
motion behind a wall. The camera AI is what filters those false triggers out.

## Build and flash

Needs **ESP-IDF 5.4 or newer**. That version is required: from 5.4 the
camera's SCCB bus uses the new I2C driver, which the OLED driver shares.

```bash
idf.py set-target esp32s3       # first time only
idf.py menuconfig               # Person Watcher → Wi-Fi SSID/password, webhook, pins
idf.py -p /dev/ttyACM0 flash monitor
```

There's no local ESP-IDF install? Build with the official Docker image, then
flash with `esptool` or the browser flasher:

```bash
make docker-build               # espressif/idf:v5.4.1
```

Component dependencies (`esp32-camera`, `esp-tflite-micro`) are downloaded by
the IDF component manager on the first build.

`make test` runs the host unit tests (image preprocessing, detection
policy, OLED canvas) with only `g++`.

## Using it

- **Boot:** the OLED shows `http://<ip>` for a few seconds. Open it in a browser.
  With no SSID configured the board starts its own Wi-Fi network
  `esp32s3-watcher` (password `watch1234`). Browse to `http://192.168.4.1`.
- **Web UI** (port 80): live stream (port 81), person score, radar state, fps,
  arm/disarm button, and the last 8 alert snapshots with timestamps.
- **OLED:** left side shows status (`WATCH ARM`, radar, person score bar,
  alert count, fps, IP). Right side shows what the AI sees, as a dithered
  64×64 thumbnail. `zzz` means the AI is asleep waiting for radar motion.
- **RGB LED:** shows camera and Wi-Fi activity, see [below](#rgb-status-led).
- **Phone alerts:** set the webhook URL to `https://ntfy.sh/<some-unguessable-topic>`
  and subscribe to that topic in the ntfy app. Each alert arrives with the
  snapshot attached. Choose the *JSON summary* body instead to feed Home
  Assistant, Node-RED or your own server.

### RGB status LED

The steady colour is the camera, and short blips on top are Wi-Fi, so both show
at once. Rows are in priority order.

| LED | Meaning |
|---|---|
| Magenta, slow blink | Camera or AI model failed to start; restarts after 10 s |
| Red, fast blink | Person in view, armed |
| Red, steady | Person in view, disarmed |
| White, steady | Booting |
| Blue blip every second | Wi-Fi connecting or reconnecting |
| Orange blip every 2 s | Running its own access point |
| Blue, steady for 2 s | Wi-Fi just connected |
| Cyan, steady | Someone is watching the live stream |
| Green, steady | AI running (radar saw motion) |
| Off, faint blue blip every 5 s | Idle, Wi-Fi connected |

Pin, brightness (default 10 %) and colour order are in menuconfig → *Person
Watcher* → *On-board RGB LED*. If red and green are swapped, enable the
red-first option. Set the pin to -1 to turn the LED off.

### HTTP API

| Endpoint | |
|---|---|
| `GET /` | web UI |
| `GET :81/stream` | MJPEG live stream |
| `GET /status` | JSON: armed, radar, active, present, score, fps, infer_ms, alerts, uptime, events[] |
| `GET /event?id=N` | JPEG snapshot of alert N |
| `POST /arm?on=0\|1` | disable/enable alerting (detection keeps running) |

## Tuning (menuconfig → Person Watcher)

| Setting | Default | Effect |
|---|---|---|
| Threshold | 65 % | Lower catches more people at a distance but raises false alarms |
| Confirm frames | 3 | Consecutive hits needed, which filters one-frame glitches |
| Cooldown | 30 s | While someone stays in view, re-alert at most this often |
| Radar hold | 10 s | AI keeps running this long after the last motion |
| Radar required | yes | Off: AI runs continuously (radar shown but not used to gate) |

## How it works

- **Model:** the TensorFlow Lite Micro *person detection* model (MobileNet
  v1 0.25, 96×96 grayscale, int8, ~300 KB, Apache-2.0, from
  [espressif/esp-tflite-micro](https://github.com/espressif/esp-tflite-micro)).
  It's embedded from `model/person_detect.tflite`. It answers "is there a
  person in this picture?" and doesn't draw boxes. It works best when the
  person fills a reasonable part of the frame (roughly 3–8 m from the camera).
- **Speed:** with esp-nn optimized kernels the S3 runs inference in about
  100 ms. Expect 4–6 fps while active (JPEG encoding for the live stream
  costs extra).
- **Preprocess:** the centre 240×240 square of each QVGA frame is
  box-averaged to 96×96 BT.601 luma and shifted to int8.
- **Power:** the radar gates the AI, so with no motion the vision loop idles
  and no frames are processed. The camera sensor itself stays powered.

## Swapping the model

Any int8 `.tflite` with a 96×96×1 input and a `[no_person, person]` output
drops in. Replace `model/person_detect.tflite` and rebuild. If the new model
uses other ops, add them to the resolver in `main/detector.cc`.
`tools/extract_model.py` converts a TFLM C-array source (`*_model_data.cc`)
into a `.tflite`.

## Layout

```
main/
  main.cc          vision loop (core 1), OLED dashboard task, startup
  camera.cc        esp32-camera config (pins from Kconfig)
  detector.cc      TFLite Micro interpreter
  image_ops.cc     RGB565 → 96x96 gray (host-tested)
  watcher.cc       radar gating, confirm/clear hysteresis, cooldown (host-tested)
  gfx.cc           1-bit canvas, 5x7 font, Bayer dithering (host-tested)
  sh1106.cc        OLED driver
  radar.cc         radar GPIO
  status_light.cc  RGB LED colours and blink patterns (host-tested)
  rgb_led.cc       WS2812 driver and LED task
  events.cc        PSRAM ring of alert snapshots + latest stream frame
  web.cc           web UI + JSON + MJPEG stream
  net.cc           Wi-Fi STA / fallback AP, SNTP
  notifier.cc      webhook sender task
model/person_detect.tflite
test/host_test.cc
docs/roadmap.md    planned, not built yet: radar toggle, ESP-NOW alerts
```
