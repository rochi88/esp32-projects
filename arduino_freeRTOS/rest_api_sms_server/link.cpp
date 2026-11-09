// Master copy in arduino_freeRTOS/shared/: edit it there, then run shared/sync.sh.
#include "link.h"

#include <atomic>

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

#include "sensor.h"

static const UBaseType_t COMMAND_QUEUE_LENGTH = 8;
static const uint32_t SEND_ACK_TIMEOUT_MS = 100;

static uint8_t peerAddress[ESP_NOW_ETH_ALEN];
static QueueHandle_t commandQueue;
static SemaphoreHandle_t sendLock; // one send in flight at a time
static SemaphoreHandle_t sendDone; // given by the send callback
static volatile bool lastSendOk = false;
static volatile LinkForeignHandler foreignHandler = nullptr;

// Written by the WiFi task in onReceive, read by any task.
static portMUX_TYPE peerLock = portMUX_INITIALIZER_UNLOCKED;
static LinkStatus peerStatus;
static uint32_t peerStatusCount = 0;
static uint32_t peerStatusMs = 0;

static std::atomic<uint32_t> statSent{0};
static std::atomic<uint32_t> statSendFailed{0};
static std::atomic<uint32_t> statReceived{0};
static std::atomic<uint32_t> statDropped{0};

static void fillHeader(LinkHeader &header, LinkMsgType type)
{
    header.magic = LINK_MAGIC;
    header.version = LINK_VERSION;
    header.type = type;
}

// Runs in the WiFi task: copy the data out and return quickly.
static void onReceive(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    if (memcmp(info->src_addr, peerAddress, ESP_NOW_ETH_ALEN) != 0) {
        LinkForeignHandler handler = foreignHandler;
        if (handler) {
            handler(info->src_addr, info->rx_ctrl ? info->rx_ctrl->rssi : 0, data, len);
        } else {
            statDropped++;
        }
        return;
    }
    if (len < (int)sizeof(LinkHeader)) {
        statDropped++;
        return;
    }
    const LinkHeader *header = (const LinkHeader *)data;
    if (header->magic != LINK_MAGIC || header->version != LINK_VERSION) {
        statDropped++;
        return;
    }

    if (header->type == LINK_MSG_STATUS && len == sizeof(LinkStatus)) {
        portENTER_CRITICAL(&peerLock);
        memcpy(&peerStatus, data, sizeof(LinkStatus));
        peerStatusCount++;
        peerStatusMs = millis();
        portEXIT_CRITICAL(&peerLock);
        statReceived++;
    } else if (header->type == LINK_MSG_COMMAND && len == sizeof(LinkCommand)) {
        LinkCommand command;
        memcpy(&command, data, sizeof(command));
        if (xQueueSend(commandQueue, &command, 0) == pdTRUE) {
            statReceived++;
        } else {
            statDropped++;
        }
    } else {
        statDropped++;
    }
}

static void onSent(const esp_now_send_info_t *info, esp_now_send_status_t status)
{
    // Sends to other devices (weather nodes) don't take part in sendToPeer's handshake.
    if (info && info->des_addr && memcmp(info->des_addr, peerAddress, ESP_NOW_ETH_ALEN) != 0) {
        return;
    }
    lastSendOk = (status == ESP_NOW_SEND_SUCCESS);
    xSemaphoreGive(sendDone);
}

static bool sendToPeer(const void *data, size_t len)
{
    xSemaphoreTake(sendLock, portMAX_DELAY);
    xSemaphoreTake(sendDone, 0); // clear a late callback from an earlier timed-out send
    bool ok = esp_now_send(peerAddress, (const uint8_t *)data, len) == ESP_OK &&
              xSemaphoreTake(sendDone, pdMS_TO_TICKS(SEND_ACK_TIMEOUT_MS)) == pdTRUE && lastSendOk;
    xSemaphoreGive(sendLock);

    (ok ? statSent : statSendFailed)++;
    return ok;
}

bool linkBegin(const uint8_t peerMac[6], const char *key)
{
    memcpy(peerAddress, peerMac, ESP_NOW_ETH_ALEN);
    commandQueue = xQueueCreate(COMMAND_QUEUE_LENGTH, sizeof(LinkCommand));
    sendLock = xSemaphoreCreateMutex();
    sendDone = xSemaphoreCreateBinary();

    Serial.printf("ESP-NOW: this board %s, peer %02X:%02X:%02X:%02X:%02X:%02X, channel %d\n",
                  linkLocalMac().c_str(), peerMac[0], peerMac[1], peerMac[2], peerMac[3], peerMac[4],
                  peerMac[5], (int)WiFi.channel());

    // WiFi modem sleep makes the radio miss ESP-NOW frames between beacons.
    WiFi.setSleep(false);

    if (esp_now_init() != ESP_OK) {
        Serial.println("ESP-NOW: init failed");
        return false;
    }
    esp_now_register_recv_cb(onReceive);
    esp_now_register_send_cb(onSent);

    static const uint8_t unsetMac[ESP_NOW_ETH_ALEN] = {};
    if (memcmp(peerMac, unsetMac, ESP_NOW_ETH_ALEN) == 0) {
        Serial.println("ESP-NOW: set peerMac in secrets.h to the other board's MAC");
        return false;
    }
    if (strlen(key) != LINK_KEY_LEN) {
        Serial.printf("ESP-NOW: espnowKey in secrets.h must be %u characters\n", (unsigned)LINK_KEY_LEN);
        return false;
    }
    esp_now_set_pmk((const uint8_t *)key);

    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, peerMac, ESP_NOW_ETH_ALEN);
    peer.channel = 0; // follow the channel WiFi is on
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = true;
    memcpy(peer.lmk, key, ESP_NOW_KEY_LEN);
    if (esp_now_add_peer(&peer) != ESP_OK) {
        Serial.println("ESP-NOW: could not add peer, check peerMac in secrets.h");
        return false;
    }
    return true;
}

bool linkSendStatus(uint8_t relayCount, uint8_t relayMask)
{
    SensorReading reading = sensorRead();

    LinkStatus status = {};
    fillHeader(status.header, LINK_MSG_STATUS);
    status.uptimeS = millis() / 1000;
    status.relayCount = relayCount;
    status.relayMask = relayMask;
    status.sensorOk = reading.ok;
    if (reading.ok) {
        status.temperatureC10 = (int16_t)lroundf(reading.temperatureC * 10);
        status.humidity10 = (uint16_t)lroundf(reading.humidity * 10);
    }
    return sendToPeer(&status, sizeof(status));
}

bool linkSendCommand(uint8_t relay, LinkAction action, uint32_t pulseMs)
{
    LinkCommand command = {};
    fillHeader(command.header, LINK_MSG_COMMAND);
    command.relay = relay;
    command.action = action;
    command.pulseMs = pulseMs;
    return sendToPeer(&command, sizeof(command));
}

bool linkReceiveCommand(LinkCommand *out, uint32_t waitMs)
{
    return xQueueReceive(commandQueue, out, pdMS_TO_TICKS(waitMs)) == pdTRUE;
}

PeerStatus linkPeerStatus()
{
    LinkStatus raw;
    uint32_t count;
    uint32_t receivedMs;
    portENTER_CRITICAL(&peerLock);
    raw = peerStatus;
    count = peerStatusCount;
    receivedMs = peerStatusMs;
    portEXIT_CRITICAL(&peerLock);

    PeerStatus status = {};
    status.count = count;
    if (count == 0) {
        return status;
    }
    status.ageMs = millis() - receivedMs;
    status.online = status.ageMs < LINK_PEER_TIMEOUT_MS;
    status.uptimeS = raw.uptimeS;
    status.relayCount = raw.relayCount;
    status.relayMask = raw.relayMask;
    status.sensorOk = raw.sensorOk;
    status.temperatureC = raw.temperatureC10 / 10.0f;
    status.humidity = raw.humidity10 / 10.0f;
    return status;
}

LinkStats linkStats()
{
    return {statSent.load(), statSendFailed.load(), statReceived.load(), statDropped.load()};
}

void linkSetForeignHandler(LinkForeignHandler handler)
{
    foreignHandler = handler;
}

String linkLocalMac()
{
    return WiFi.macAddress();
}
