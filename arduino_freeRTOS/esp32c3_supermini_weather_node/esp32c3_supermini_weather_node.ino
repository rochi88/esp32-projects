// Weather node: ESP32-C3 SuperMini with a DHT22 (temperature, humidity) and
// an MQ-137 (ammonia). It sends a reading every 10 s over ESP-NOW to
// rest_api_sms_server, which stores it under this chip's unique ID and looks
// up the node's location from that ID. See README.md.

#include <Arduino.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "secrets.h" // nodeKey, shared with rest_api_sms_server

#include "nh3.h"
#include "node_link.h"
#include "node_protocol.h" // shared file
#include "sensor.h"        // DHT22, shared file

// Pin assignment (see README.md)
#define PIN_LED 8  // on-board blue LED, lit when LOW
#define PIN_DHT 10 // DHT22 DATA
#define PIN_NH3 3  // MQ-137 AO through the divider (ADC1 channel 3)

// MQ-137 module powered from 5V; AO -> 20k -> GPIO 3 -> 10k -> GND
static const uint16_t NH3_SUPPLY_MV = 5000;
static const float NH3_DIVIDER = (20.0f + 10.0f) / 10.0f;

static const uint16_t SEND_INTERVAL_S = 10;
static const uint32_t REJOIN_INTERVAL_MS = 10 * 60 * 1000; // refresh the session now and then
static const uint32_t JOIN_RETRY_MS = 5000;

static volatile bool flashLed = false;

// LED: fast blink while searching for the controller, a short flash for
// each reading the controller received, off otherwise.
void led_task(void *)
{
    for (uint32_t tick = 0;; tick++) {
        bool on;
        if (!nodeLinkJoined()) {
            on = tick % 2;
        } else if (flashLed) {
            flashLed = false;
            on = true;
        } else {
            on = false;
        }
        digitalWrite(PIN_LED, on ? LOW : HIGH);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void fill_reading(NodeReading &reading)
{
    memset(&reading, 0, sizeof(reading));
    reading.uptimeS = millis() / 1000;

    SensorReading dht = sensorRead();
    if (dht.ok) {
        reading.flags |= NODE_FLAG_DHT_OK;
        reading.temperatureC10 = (int16_t)lroundf(dht.temperatureC * 10);
        reading.humidity10 = (uint16_t)lroundf(dht.humidity * 10);
    }

    Nh3Reading nh3 = nh3Read();
    reading.nh3Mv = nh3.sensorMv;
    if (nh3.ok) {
        reading.flags |= NODE_FLAG_NH3_OK;
    }
    if (nh3.warming) {
        reading.flags |= NODE_FLAG_NH3_WARMING;
    }
    if (nh3.ok && nh3.calibrated) {
        reading.flags |= NODE_FLAG_NH3_CALIBRATED;
        reading.nh3Ppm10 = (uint16_t)lroundf(constrain(nh3.ppm, 0.0f, 6500.0f) * 10);
        reading.nh3Ratio1000 = (uint16_t)lroundf(constrain(nh3.ratio, 0.0f, 65.0f) * 1000);
    }
}

void print_info()
{
    uint8_t id[NODE_ID_LEN];
    nodeLocalId(id);
    NodeLinkStatus link = nodeLinkStatus();
    SensorReading dht = sensorRead();
    Nh3Reading nh3 = nh3Read();

    Serial.printf("ID:         %s\n", nodeIdToString(id).c_str());
    if (link.joined) {
        Serial.printf("Controller: %s, channel %u\n", nodeIdToString(link.controllerId).c_str(), link.channel);
    } else {
        Serial.println("Controller: searching");
    }
    Serial.printf("Sent:       %u ok, %u failed, %u joins\n", (unsigned)link.sent, (unsigned)link.failed,
                  (unsigned)link.joins);
    if (dht.ok) {
        Serial.printf("DHT22:      %.1f C, %.1f %%RH\n", dht.temperatureC, dht.humidity);
    } else {
        Serial.println("DHT22:      no reading");
    }
    Serial.printf("NH3:        %u mV%s%s", nh3.sensorMv, nh3.ok ? "" : " (out of range)", nh3.warming ? " (warming up)" : "");
    if (nh3.ok && nh3.calibrated) {
        Serial.printf(", Rs/R0 %.2f, %.1f ppm\n", nh3.ratio, nh3.ppm);
    } else {
        Serial.println(nh3.calibrated ? "" : ", not calibrated");
    }
}

// Commands on the USB serial port (115200 baud, newline-terminated).
void handle_serial()
{
    static String line;
    while (Serial.available()) {
        char c = Serial.read();
        if (c != '\n' && c != '\r') {
            if (line.length() < 32) {
                line += c;
            }
            continue;
        }
        line.trim();
        if (line == "info") {
            print_info();
        } else if (line == "calibrate") {
            float r0;
            if (nh3Read().warming) {
                Serial.println("NH3: still warming up, try again in a few minutes");
            } else if (nh3Calibrate(r0)) {
                Serial.printf("NH3: calibrated, R0 = %.3f (saved)\n", r0);
            } else {
                Serial.println("NH3: sensor output out of range, not calibrated");
            }
        } else if (line == "uncalibrate") {
            nh3ClearCalibration();
            Serial.println("NH3: calibration cleared");
        } else if (line == "rejoin") {
            nodeLinkLeave();
        } else if (line.length() > 0) {
            Serial.println("Commands: info, calibrate (in clean air), uncalibrate, rejoin");
        }
        line = "";
    }
}

void setup()
{
    Serial.begin(115200);
    delay(1500); // USB CDC: give the host a moment to open the port

    pinMode(PIN_LED, OUTPUT);
    digitalWrite(PIN_LED, HIGH);

    uint8_t id[NODE_ID_LEN];
    nodeLocalId(id);
    Serial.println();
    Serial.println("=== Weather node (ESP32-C3 SuperMini) ===");
    Serial.printf("ID: %s  <- register this node's location on the SMS board with POST /node\n",
                  nodeIdToString(id).c_str());

    if (strlen(nodeKey) < NODE_KEY_MIN_LEN) {
        for (;;) {
            Serial.printf("nodeKey in secrets.h must be at least %u characters\n", (unsigned)NODE_KEY_MIN_LEN);
            delay(5000);
        }
    }

    sensorBegin(PIN_DHT);
    nh3Begin(PIN_NH3, NH3_SUPPLY_MV, NH3_DIVIDER);
    nodeLinkBegin(nodeKey, SEND_INTERVAL_S);
    xTaskCreate(led_task, "LED", 2048, nullptr, 1, nullptr);
}

void loop()
{
    static uint32_t lastJoin = 0;
    static uint32_t lastJoinAttempt = 0;
    static uint32_t lastSend = 0;
    static bool everJoined = false;

    handle_serial();
    nodeLinkPoll();

    if (nodeLinkJoined() && millis() - lastJoin >= REJOIN_INTERVAL_MS) {
        nodeLinkLeave();
    }

    if (!nodeLinkJoined()) {
        bool firstTry = !everJoined && lastJoinAttempt == 0;
        if (firstTry || millis() - lastJoinAttempt >= JOIN_RETRY_MS) {
            lastJoinAttempt = millis();
            if (nodeLinkJoin()) {
                everJoined = true;
                lastJoin = millis();
                lastSend = millis() - SEND_INTERVAL_S * 1000UL; // send right away
            } else {
                Serial.println("ESP-NOW: no controller on any channel, retrying in 5 s");
            }
        }
    } else if (millis() - lastSend >= SEND_INTERVAL_S * 1000UL) {
        lastSend = millis();
        NodeReading reading;
        fill_reading(reading);
        if (nodeLinkSendReading(reading)) {
            flashLed = true;
        }
    }

    delay(20);
}
