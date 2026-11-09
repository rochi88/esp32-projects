#include "node_link.h"

#include <Preferences.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

static const uint8_t FIRST_CHANNEL = 1;
static const uint8_t LAST_CHANNEL = 13;
static const uint32_t ACK_WAIT_MS = 150;
static const uint32_t SEND_ACK_TIMEOUT_MS = 100;
static const uint8_t MAX_SEND_FAILURES = 3;
static const char *NVS_NAMESPACE = "nodelink";

static const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

struct AckItem {
    uint8_t mac[6];
    NodeHelloAck ack;
};

static const char *nodeKey;
static uint16_t sendIntervalS;
static uint8_t localId[NODE_ID_LEN];

static QueueHandle_t ackQueue;
static SemaphoreHandle_t sendDone;
static volatile bool lastSendOk = false;

// Only the loop task touches these.
static bool joined = false;
static uint32_t session = 0;
static uint32_t seq = 0;
static uint8_t channel = 0;
static uint8_t controllerMac[6];
static uint8_t controllerId[NODE_ID_LEN];
static uint8_t failuresInRow = 0;
static uint32_t joins = 0, sent = 0, failed = 0;

// Runs in the WiFi task: check and queue, nothing slow.
static void onReceive(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    if (len != sizeof(NodeHelloAck) || !nodeVerify(data, len, nodeKey)) {
        return;
    }
    AckItem item;
    memcpy(item.mac, info->src_addr, 6);
    memcpy(&item.ack, data, sizeof(item.ack));
    if ((item.ack.header.type != NODE_MSG_HELLO_ACK && item.ack.header.type != NODE_MSG_REJOIN) ||
        memcmp(item.ack.nodeId, localId, NODE_ID_LEN) != 0) {
        return;
    }
    xQueueSend(ackQueue, &item, 0);
}

static void onSent(const esp_now_send_info_t *, esp_now_send_status_t status)
{
    lastSendOk = (status == ESP_NOW_SEND_SUCCESS);
    xSemaphoreGive(sendDone);
}

static void setChannel(uint8_t ch)
{
    // Changing channel while not connected; promiscuous mode makes the
    // driver accept it on every IDF version.
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
    esp_wifi_set_promiscuous(false);
}

static void addPeer(const uint8_t mac[6])
{
    if (esp_now_is_peer_exist(mac)) {
        return;
    }
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, mac, 6);
    peer.channel = 0; // whatever channel the radio is on
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;
    esp_now_add_peer(&peer);
}

static bool sendAndWait(const uint8_t mac[6], const void *data, size_t len)
{
    xSemaphoreTake(sendDone, 0);
    return esp_now_send(mac, (const uint8_t *)data, len) == ESP_OK &&
           xSemaphoreTake(sendDone, pdMS_TO_TICKS(SEND_ACK_TIMEOUT_MS)) == pdTRUE && lastSendOk;
}

void nodeLinkBegin(const char *key, uint16_t intervalS)
{
    nodeKey = key;
    sendIntervalS = intervalS;
    nodeLocalId(localId);
    ackQueue = xQueueCreate(4, sizeof(AckItem));
    sendDone = xSemaphoreCreateBinary();

    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    esp_wifi_set_ps(WIFI_PS_NONE); // keep the receiver on for HELLO_ACK and REJOIN

    if (esp_now_init() != ESP_OK) {
        Serial.println("ESP-NOW: init failed");
        return;
    }
    esp_now_register_recv_cb(onReceive);
    esp_now_register_send_cb(onSent);
    addPeer(BROADCAST);

    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, true);
    channel = prefs.getUChar("channel", 0);
    prefs.end();
}

// Broadcast a HELLO on ch and wait for the controller's answer.
static bool tryChannel(uint8_t ch)
{
    setChannel(ch);
    xQueueReset(ackQueue);

    NodeHello hello = {};
    nodeFillHeader(hello.header, NODE_MSG_HELLO, NODE_DEVICE_WEATHER);
    hello.header.seq = esp_random(); // nonce: the answer must echo it
    hello.intervalS = sendIntervalS;
    nodeSign(&hello, sizeof(hello), nodeKey);
    esp_now_send(BROADCAST, (const uint8_t *)&hello, sizeof(hello));

    uint32_t start = millis();
    AckItem item;
    while (millis() - start < ACK_WAIT_MS) {
        if (xQueueReceive(ackQueue, &item, pdMS_TO_TICKS(10)) != pdTRUE) {
            continue;
        }
        if (item.ack.header.type != NODE_MSG_HELLO_ACK || item.ack.nonce != hello.header.seq ||
            item.ack.header.session == 0) {
            continue; // a stale or replayed answer
        }

        session = item.ack.header.session;
        seq = 0;
        channel = item.ack.channel ? item.ack.channel : ch;
        if (channel != ch) {
            setChannel(channel);
        }
        if (memcmp(controllerMac, item.mac, 6) != 0 && esp_now_is_peer_exist(controllerMac)) {
            esp_now_del_peer(controllerMac);
        }
        memcpy(controllerMac, item.mac, 6);
        memcpy(controllerId, item.ack.header.id, NODE_ID_LEN);
        addPeer(controllerMac);
        return true;
    }
    return false;
}

bool nodeLinkJoin()
{
    uint8_t remembered = channel;
    bool ok = remembered >= FIRST_CHANNEL && remembered <= LAST_CHANNEL && tryChannel(remembered);
    for (uint8_t ch = FIRST_CHANNEL; !ok && ch <= LAST_CHANNEL; ch++) {
        if (ch != remembered) {
            ok = tryChannel(ch);
        }
    }
    if (!ok) {
        return false;
    }

    joined = true;
    failuresInRow = 0;
    joins++;
    if (channel != remembered) {
        Preferences prefs;
        prefs.begin(NVS_NAMESPACE, false);
        prefs.putUChar("channel", channel);
        prefs.end();
    }
    Serial.printf("ESP-NOW: joined controller %s on channel %u\n", nodeIdToString(controllerId).c_str(), channel);
    return true;
}

bool nodeLinkJoined()
{
    return joined;
}

void nodeLinkLeave()
{
    joined = false;
    session = 0;
}

void nodeLinkPoll()
{
    AckItem item;
    while (xQueueReceive(ackQueue, &item, 0) == pdTRUE) {
        if (joined && item.ack.header.type == NODE_MSG_REJOIN && memcmp(item.mac, controllerMac, 6) == 0) {
            Serial.println("ESP-NOW: controller asked to rejoin (it probably restarted)");
            nodeLinkLeave();
        }
    }
}

bool nodeLinkSendReading(NodeReading &reading)
{
    if (!joined) {
        return false;
    }
    nodeFillHeader(reading.header, NODE_MSG_READING, NODE_DEVICE_WEATHER);
    reading.header.session = session;
    reading.header.seq = ++seq;
    reading.intervalS = sendIntervalS;
    nodeSign(&reading, sizeof(reading), nodeKey);

    if (sendAndWait(controllerMac, &reading, sizeof(reading))) {
        sent++;
        failuresInRow = 0;
        return true;
    }
    failed++;
    if (++failuresInRow >= MAX_SEND_FAILURES) {
        Serial.println("ESP-NOW: controller not answering, searching again");
        nodeLinkLeave();
    }
    return false;
}

NodeLinkStatus nodeLinkStatus()
{
    NodeLinkStatus status = {};
    status.joined = joined;
    status.channel = channel;
    memcpy(status.controllerMac, controllerMac, 6);
    memcpy(status.controllerId, controllerId, NODE_ID_LEN);
    status.joins = joins;
    status.sent = sent;
    status.failed = failed;
    return status;
}
