#pragma once

// ESP-NOW link between relay_board_api_server and rest_api_sms_server.
// The master copy is in arduino_freeRTOS/shared/: edit it there, then run shared/sync.sh.
//
// Both boards send a LinkStatus to each other every LINK_STATUS_INTERVAL_MS
// (the relay board also sends one right after any relay change). The
// controller (rest_api_sms_server) sends LinkCommand to switch relays.
//
// ESP-NOW shares the radio with WiFi, so both boards must be on the same
// WiFi channel: connect them to the same access point.

#include <Arduino.h>

static const uint8_t LINK_MAGIC = 0xA7;
static const uint8_t LINK_VERSION = 1;
static const uint32_t LINK_STATUS_INTERVAL_MS = 5000;
static const uint32_t LINK_PEER_TIMEOUT_MS = 3 * LINK_STATUS_INTERVAL_MS + 1000;
static const size_t LINK_KEY_LEN = 16;

enum LinkMsgType : uint8_t {
    LINK_MSG_STATUS = 1,  // either board -> peer
    LINK_MSG_COMMAND = 2, // controller -> relay board
};

enum LinkAction : uint8_t {
    LINK_OFF = 0,
    LINK_ON = 1,
    LINK_TOGGLE = 2,
    LINK_PULSE = 3,
};

struct __attribute__((packed)) LinkHeader {
    uint8_t magic;
    uint8_t version;
    uint8_t type;
};

struct __attribute__((packed)) LinkStatus {
    LinkHeader header;
    uint32_t uptimeS;
    uint8_t relayCount;     // 0 on the controller
    uint8_t relayMask;      // bit 0 = relay 1
    uint8_t sensorOk;
    int16_t temperatureC10; // 0.1 C
    uint16_t humidity10;    // 0.1 %RH
};

struct __attribute__((packed)) LinkCommand {
    LinkHeader header;
    uint8_t relay;   // 1..relayCount, 0 = all relays
    uint8_t action;  // LinkAction
    uint32_t pulseMs; // LINK_PULSE only
};

// Latest status received from the peer.
struct PeerStatus {
    bool online;      // a status arrived within LINK_PEER_TIMEOUT_MS
    uint32_t count;   // statuses received since boot (0 = never heard)
    uint32_t ageMs;   // since the last status
    uint32_t uptimeS;
    uint8_t relayCount;
    uint8_t relayMask;
    bool sensorOk;
    float temperatureC;
    float humidity;
};

struct LinkStats {
    uint32_t sent;
    uint32_t sendFailed;
    uint32_t received;
    uint32_t dropped;
};

// Start ESP-NOW with an encrypted peer. Call after WiFi is connected.
// key must be LINK_KEY_LEN characters and the same on both boards.
// ESP-NOW starts even if the peer settings are invalid (it returns false
// then), so other ESP-NOW users such as weather nodes keep working.
bool linkBegin(const uint8_t peerMac[6], const char *key);

// Called in the WiFi task for each ESP-NOW frame that doesn't come from the
// peer, such as a weather node's. It must return quickly: copy and queue.
typedef void (*LinkForeignHandler)(const uint8_t *mac, int rssi, const uint8_t *data, int len);
void linkSetForeignHandler(LinkForeignHandler handler);

// Send this board's status, with the latest local sensor reading.
// Returns true if the peer's radio acknowledged it.
bool linkSendStatus(uint8_t relayCount, uint8_t relayMask);

// Send a relay command (controller only).
bool linkSendCommand(uint8_t relay, LinkAction action, uint32_t pulseMs);

// Wait up to waitMs for a command from the peer (relay board only).
bool linkReceiveCommand(LinkCommand *out, uint32_t waitMs);

PeerStatus linkPeerStatus();
LinkStats linkStats();

// "AA:BB:CC:DD:EE:FF" of this board's station interface, which ESP-NOW uses.
String linkLocalMac();
