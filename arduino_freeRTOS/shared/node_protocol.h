#pragma once

// ESP-NOW messages between sensor nodes (esp32c3_supermini_weather_node) and
// the controller (rest_api_sms_server).
// The master copy is in arduino_freeRTOS/shared/: edit it there, then run shared/sync.sh.
//
//   node                                   controller
//    |-- HELLO (broadcast, each channel) -->|   discovery: the node learns the
//    |<-------------- HELLO_ACK (unicast) --|   controller's MAC, channel and a session
//    |-- READING (unicast, every 10 s) ---->|
//    |<---------------- REJOIN (unicast) ---|   only if the controller doesn't know the
//                                               session (it rebooted): the node says HELLO again
//
// Frames aren't encrypted: ESP-NOW broadcasts can't be, and encrypted peers
// are limited to 7. Instead every message ends with an HMAC-SHA256 tag made
// with nodeKey (secrets.h), so only devices with the key are accepted.
// READINGs carry the session from HELLO_ACK and a rising sequence number,
// so a recorded message can't be replayed.

#include <Arduino.h>

static const uint8_t NODE_MAGIC = 0xB5;
static const uint8_t NODE_VERSION = 1;
static const size_t NODE_ID_LEN = 6;
static const size_t NODE_TAG_LEN = 8;
static const size_t NODE_KEY_MIN_LEN = 16;

enum NodeMsgType : uint8_t {
    NODE_MSG_HELLO = 1,     // node -> broadcast
    NODE_MSG_HELLO_ACK = 2, // controller -> node
    NODE_MSG_READING = 3,   // node -> controller
    NODE_MSG_REJOIN = 4,    // controller -> node
};

enum NodeDeviceType : uint8_t {
    NODE_DEVICE_CONTROLLER = 0,
    NODE_DEVICE_WEATHER = 1, // DHT22 + NH3
};

enum NodeReadingFlags : uint8_t {
    NODE_FLAG_DHT_OK = 1 << 0,
    NODE_FLAG_NH3_OK = 1 << 1,           // the sensor output is in range
    NODE_FLAG_NH3_WARMING = 1 << 2,      // heater still warming up after power-on
    NODE_FLAG_NH3_CALIBRATED = 1 << 3,   // R0 is set, so nh3Ppm10 is valid
};

struct __attribute__((packed)) NodeHeader {
    uint8_t magic;
    uint8_t version;
    uint8_t type;       // NodeMsgType
    uint8_t deviceType; // NodeDeviceType of the sender
    uint8_t id[NODE_ID_LEN]; // sender's factory MAC: its unique ID
    uint32_t session;   // 0 in HELLO; from HELLO_ACK afterwards
    uint32_t seq;       // HELLO: random nonce. READING: counts up within a session
};

struct __attribute__((packed)) NodeHello {
    NodeHeader header;
    uint16_t intervalS; // how often the node sends a READING
    uint8_t tag[NODE_TAG_LEN];
};

// Also used for NODE_MSG_REJOIN, with session 0.
struct __attribute__((packed)) NodeHelloAck {
    NodeHeader header;              // header.session = the node's new session
    uint8_t nodeId[NODE_ID_LEN];    // the node this answers
    uint32_t nonce;                 // the HELLO's seq (REJOIN: the READING's seq)
    uint8_t channel;                // the controller's WiFi channel
    uint8_t tag[NODE_TAG_LEN];
};

struct __attribute__((packed)) NodeReading {
    NodeHeader header;
    uint32_t uptimeS;
    uint16_t intervalS;
    uint8_t flags;          // NodeReadingFlags
    int16_t temperatureC10; // 0.1 C
    uint16_t humidity10;    // 0.1 %RH
    uint16_t nh3Ppm10;      // 0.1 ppm, when calibrated
    uint16_t nh3Ratio1000;  // Rs/R0 x 1000, when calibrated
    uint16_t nh3Mv;         // sensor output voltage, mV (before the divider)
    uint8_t tag[NODE_TAG_LEN];
};

// Sign / check a message in place. The tag is the last NODE_TAG_LEN bytes.
void nodeSign(void *message, size_t len, const char *key);
bool nodeVerify(const void *message, size_t len, const char *key);

// Fill in magic, version, type, deviceType and this chip's ID.
void nodeFillHeader(NodeHeader &header, NodeMsgType type, NodeDeviceType deviceType);

// This chip's factory MAC, from eFuse. Unique to the chip and survives a full flash erase.
void nodeLocalId(uint8_t id[NODE_ID_LEN]);

// "246f28aabbcc". Parsing also takes "24:6F:28:AA:BB:CC" or "24-6f-...".
String nodeIdToString(const uint8_t id[NODE_ID_LEN]);
bool nodeIdFromString(const char *text, uint8_t id[NODE_ID_LEN]);
