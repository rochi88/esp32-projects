#include "nodes.h"

#include <Preferences.h>
#include <WiFi.h>
#include <esp_now.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "control.h"
#include "link.h"
#include "modem.h"
#include "node_protocol.h"

static const UBaseType_t RX_QUEUE_LENGTH = 16;
static const size_t RX_MAX_LEN = 64;
static const uint32_t ALERT_CHECK_MS = 1000;
static const uint8_t OFFLINE_MISSED_READINGS = 3;
static const uint32_t OFFLINE_EXTRA_MS = 5000;
static const uint32_t BOOT_GRACE_MS = 2 * 60000;    // before "never reported" counts as offline
static const uint32_t ALERT_REPEAT_MS = 15 * 60000; // at most one SMS per alert in this time
static const float NH3_CLEAR_FACTOR = 0.9f;         // NH3 alert clears below 90% of the limit
static const uint32_t REJOIN_MIN_GAP_MS = 2000;
static const uint32_t NODES_STACK_BYTES = 6144;
static const BaseType_t NODES_TASK_CORE = 1;

static const uint8_t REGISTRY_VERSION = 1;
static const char *NVS_NAMESPACE = "nodes";
static const char *NVS_KEY = "registry";

static const size_t NODE_NAME_MAX = 31;
static const size_t NODE_LOCATION_MAX = 63;

struct RxItem {
    uint8_t mac[6];
    int8_t rssi;
    uint8_t len;
    uint8_t data[RX_MAX_LEN];
};

// What you register for a node; saved in NVS.
struct NodeEntry {
    uint8_t used;
    uint8_t id[NODE_ID_LEN];
    char name[NODE_NAME_MAX + 1];
    char location[NODE_LOCATION_MAX + 1];
    double lat;    // NAN = not set
    double lon;
    float nh3High; // ppm, NAN = no NH3 alert
    uint8_t offlineAlert;
};

struct Registry {
    uint8_t version;
    NodeEntry entries[NODES_MAX];
};

// What the node has told us since boot; RAM only.
struct NodeLive {
    bool used;
    uint8_t id[NODE_ID_LEN];
    uint8_t mac[6];
    uint8_t deviceType;
    uint32_t session;   // 0 until the node says HELLO
    uint32_t lastSeq;
    uint32_t lastMs;    // last accepted HELLO or READING, 0 = none
    uint32_t lastRejoinMs;
    int8_t rssi;
    uint16_t intervalS;
    uint32_t joins;
    uint32_t readings;
    bool hasReading;
    NodeReading reading;
};

struct AlertState {
    bool active;
    bool everSent;
    uint32_t lastSmsMs;
};

struct NodeAlerts {
    AlertState nh3;
    AlertState offline;
};

static const char *nodeKey;
static QueueHandle_t rxQueue;
static SemaphoreHandle_t lock; // registry and live
static Registry registry;
static NodeLive live[NODES_MAX];
static NodeAlerts alertStates[NODES_MAX]; // by registry index; only the nodes task writes it

// ---------------------------------------------------------------------------
// Lookups (call with lock held)
// ---------------------------------------------------------------------------

static NodeEntry *findEntry(const uint8_t id[NODE_ID_LEN])
{
    for (auto &entry : registry.entries) {
        if (entry.used && memcmp(entry.id, id, NODE_ID_LEN) == 0) {
            return &entry;
        }
    }
    return nullptr;
}

static NodeLive *findLive(const uint8_t id[NODE_ID_LEN])
{
    for (auto &node : live) {
        if (node.used && memcmp(node.id, id, NODE_ID_LEN) == 0) {
            return &node;
        }
    }
    return nullptr;
}

static void ensurePeer(const uint8_t mac[6])
{
    if (esp_now_is_peer_exist(mac)) {
        return;
    }
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, mac, 6);
    peer.channel = 0; // the channel WiFi is on
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false; // messages are signed instead, see node_protocol.h
    esp_now_add_peer(&peer);
}

// A free slot, or the one an unregistered node has left the longest.
static NodeLive *allocLive(const uint8_t id[NODE_ID_LEN])
{
    NodeLive *slot = nullptr;
    for (auto &node : live) {
        if (!node.used) {
            slot = &node;
            break;
        }
        if (!findEntry(node.id) && (!slot || node.lastMs < slot->lastMs)) {
            slot = &node;
        }
    }
    if (!slot) {
        return nullptr; // every slot belongs to a registered node
    }
    if (slot->used && esp_now_is_peer_exist(slot->mac)) {
        esp_now_del_peer(slot->mac);
    }
    memset(slot, 0, sizeof(*slot));
    slot->used = true;
    memcpy(slot->id, id, NODE_ID_LEN);
    return slot;
}

static bool isOnline(const NodeLive *node)
{
    if (!node || node->lastMs == 0) {
        return false;
    }
    uint32_t interval = node->intervalS ? node->intervalS : 10;
    return millis() - node->lastMs < OFFLINE_MISSED_READINGS * interval * 1000UL + OFFLINE_EXTRA_MS;
}

// "Shed 2 (Poultry shed 2, north wall)": the name, or the ID if there is
// none, then the location if there is one.
static String describe(const NodeEntry *entry, const uint8_t id[NODE_ID_LEN])
{
    String text = (entry && entry->name[0]) ? String(entry->name) : nodeIdToString(id);
    if (entry && entry->location[0]) {
        text += " (";
        text += entry->location;
        text += ")";
    }
    return text;
}

// ---------------------------------------------------------------------------
// Registry storage
// ---------------------------------------------------------------------------

static void loadRegistry()
{
    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, true);
    bool loaded = prefs.getBytesLength(NVS_KEY) == sizeof(Registry) &&
                  prefs.getBytes(NVS_KEY, &registry, sizeof(Registry)) == sizeof(Registry) &&
                  registry.version == REGISTRY_VERSION;
    prefs.end();
    if (!loaded) {
        memset(&registry, 0, sizeof(registry));
        registry.version = REGISTRY_VERSION;
    }
}

// Call with lock held.
static void saveRegistry()
{
    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    prefs.putBytes(NVS_KEY, &registry, sizeof(Registry));
    prefs.end();
}

// ---------------------------------------------------------------------------
// Messages from nodes
// ---------------------------------------------------------------------------

// Runs in the WiFi task (via link.cpp): copy and queue.
static void onForeignFrame(const uint8_t *mac, int rssi, const uint8_t *data, int len)
{
    if (len < (int)sizeof(NodeHeader) || len > (int)RX_MAX_LEN || data[0] != NODE_MAGIC) {
        return;
    }
    RxItem item;
    memcpy(item.mac, mac, 6);
    item.rssi = (int8_t)rssi;
    item.len = (uint8_t)len;
    memcpy(item.data, data, len);
    xQueueSend(rxQueue, &item, 0);
}

static void sendAck(const uint8_t mac[6], NodeMsgType type, const uint8_t nodeId[NODE_ID_LEN], uint32_t session,
                    uint32_t nonce)
{
    NodeHelloAck ack = {};
    nodeFillHeader(ack.header, type, NODE_DEVICE_CONTROLLER);
    ack.header.session = session;
    memcpy(ack.nodeId, nodeId, NODE_ID_LEN);
    ack.nonce = nonce;
    ack.channel = WiFi.channel();
    nodeSign(&ack, sizeof(ack), nodeKey);
    ensurePeer(mac);
    esp_now_send(mac, (const uint8_t *)&ack, sizeof(ack));
}

static void handleHello(const RxItem &item)
{
    if (item.len != sizeof(NodeHello) || !nodeVerify(item.data, item.len, nodeKey)) {
        return;
    }
    NodeHello hello;
    memcpy(&hello, item.data, sizeof(hello));

    xSemaphoreTake(lock, portMAX_DELAY);
    NodeLive *node = findLive(hello.header.id);
    if (!node) {
        node = allocLive(hello.header.id);
    }
    if (!node) {
        xSemaphoreGive(lock);
        Serial.printf("Nodes: no room for %s (%u registered nodes)\n", nodeIdToString(hello.header.id).c_str(),
                      NODES_MAX);
        return;
    }
    if (memcmp(node->mac, item.mac, 6) != 0 && esp_now_is_peer_exist(node->mac)) {
        esp_now_del_peer(node->mac);
    }
    memcpy(node->mac, item.mac, 6);
    node->deviceType = hello.header.deviceType;
    node->session = esp_random() | 1; // never 0
    node->lastSeq = 0;
    node->lastMs = millis();
    node->rssi = item.rssi;
    node->intervalS = hello.intervalS;
    node->joins++;
    uint32_t session = node->session;
    String who = describe(findEntry(hello.header.id), hello.header.id);
    bool registered = findEntry(hello.header.id) != nullptr;
    xSemaphoreGive(lock);

    sendAck(item.mac, NODE_MSG_HELLO_ACK, hello.header.id, session, hello.header.seq);
    Serial.printf("Nodes: weather node %s joined, RSSI %d dBm%s\n", who.c_str(), item.rssi,
                  registered ? "" : " (not registered: POST /node to set its location)");
}

static void handleReading(const RxItem &item)
{
    if (item.len != sizeof(NodeReading) || !nodeVerify(item.data, item.len, nodeKey)) {
        return;
    }
    NodeReading reading;
    memcpy(&reading, item.data, sizeof(reading));

    xSemaphoreTake(lock, portMAX_DELAY);
    NodeLive *node = findLive(reading.header.id);
    bool accepted = node && node->session != 0 && reading.header.session == node->session &&
                    reading.header.seq > node->lastSeq;
    if (accepted) {
        memcpy(node->mac, item.mac, 6);
        node->lastSeq = reading.header.seq;
        node->lastMs = millis();
        node->rssi = item.rssi;
        node->intervalS = reading.intervalS;
        node->readings++;
        node->hasReading = true;
        node->reading = reading;
        xSemaphoreGive(lock);
        return;
    }

    // A session we don't know: we rebooted, or the node is replaying old
    // data. Either way, ask it to say HELLO again.
    if (!node) {
        node = allocLive(reading.header.id);
    }
    bool rejoin = node && millis() - node->lastRejoinMs >= REJOIN_MIN_GAP_MS;
    if (rejoin) {
        node->lastRejoinMs = millis();
        memcpy(node->mac, item.mac, 6);
    }
    xSemaphoreGive(lock);

    if (rejoin) {
        sendAck(item.mac, NODE_MSG_REJOIN, reading.header.id, 0, reading.header.seq);
    }
}

// ---------------------------------------------------------------------------
// Alerts
// ---------------------------------------------------------------------------

static void sendAlert(const String &phone, AlertState &state, const String &text)
{
    Serial.printf("Alert: %s\n", text.c_str());
    if (phone.length() == 0) {
        return;
    }
    if (state.everSent && millis() - state.lastSmsMs < ALERT_REPEAT_MS) {
        Serial.println("Alert: SMS skipped, sent one recently");
        return;
    }
    if (modemQueueSms(phone.c_str(), text.c_str())) {
        state.everSent = true;
        state.lastSmsMs = millis();
    }
}

static void runAlerts()
{
    String phone = controlAlertPhone();

    for (uint8_t i = 0; i < NODES_MAX; i++) {
        xSemaphoreTake(lock, portMAX_DELAY);
        NodeEntry entry = registry.entries[i];
        NodeLive *found = entry.used ? findLive(entry.id) : nullptr;
        NodeLive node = found ? *found : NodeLive{};
        xSemaphoreGive(lock);

        NodeAlerts &state = alertStates[i];
        if (!entry.used) {
            state = {};
            continue;
        }
        String who = describe(&entry, entry.id);
        bool online = isOnline(found ? &node : nullptr);

        // Offline
        bool seen = node.lastMs != 0;
        bool offline = entry.offlineAlert && (seen ? !online : millis() > BOOT_GRACE_MS);
        if (offline && !state.offline.active) {
            state.offline.active = true;
            sendAlert(phone, state.offline,
                      "Alert: weather node " + who + (seen ? " stopped reporting" : " has not reported since the SMS board started"));
        } else if (!offline && state.offline.active) {
            state.offline.active = false;
            Serial.printf("Alert: weather node %s reporting again\n", who.c_str());
            if (phone.length() && state.offline.everSent && entry.offlineAlert) {
                modemQueueSms(phone.c_str(), ("OK: weather node " + who + " reporting again").c_str());
            }
        }

        // NH3: only from a warmed-up, calibrated sensor
        const uint8_t needed = NODE_FLAG_NH3_OK | NODE_FLAG_NH3_CALIBRATED;
        bool usable = online && node.hasReading && (node.reading.flags & needed) == needed &&
                      !(node.reading.flags & NODE_FLAG_NH3_WARMING);
        if (isnan(entry.nh3High)) {
            state.nh3.active = false;
        } else if (usable) {
            float ppm = node.reading.nh3Ppm10 / 10.0f;
            if (!state.nh3.active && ppm >= entry.nh3High) {
                state.nh3.active = true;
                char text[SMS_TEXT_MAX + 1];
                snprintf(text, sizeof(text), "Alert: NH3 %.1f ppm at %s, limit %.1f ppm", ppm, who.c_str(),
                         entry.nh3High);
                sendAlert(phone, state.nh3, text);
            } else if (state.nh3.active && ppm < entry.nh3High * NH3_CLEAR_FACTOR) {
                state.nh3.active = false;
            }
        }
    }
}

static void nodesTask(void *)
{
    uint32_t lastAlertCheck = 0;
    RxItem item;
    for (;;) {
        if (xQueueReceive(rxQueue, &item, pdMS_TO_TICKS(200)) == pdTRUE) {
            const NodeHeader *header = (const NodeHeader *)item.data;
            if (header->type == NODE_MSG_HELLO) {
                handleHello(item);
            } else if (header->type == NODE_MSG_READING) {
                handleReading(item);
            }
        }
        if (millis() - lastAlertCheck >= ALERT_CHECK_MS) {
            lastAlertCheck = millis();
            runAlerts();
        }
    }
}

void nodesBegin(const char *key)
{
    nodeKey = key;
    lock = xSemaphoreCreateMutex();
    rxQueue = xQueueCreate(RX_QUEUE_LENGTH, sizeof(RxItem));
    loadRegistry();

    uint8_t id[NODE_ID_LEN];
    nodeLocalId(id);
    if (strlen(key) < NODE_KEY_MIN_LEN) {
        Serial.printf("Nodes: nodeKey in secrets.h must be at least %u characters, weather nodes are off\n",
                      (unsigned)NODE_KEY_MIN_LEN);
        return;
    }
    Serial.printf("Nodes: listening for weather nodes, this board's ID %s\n", nodeIdToString(id).c_str());

    linkSetForeignHandler(onForeignFrame);
    xTaskCreatePinnedToCore(nodesTask, "Nodes", NODES_STACK_BYTES, nullptr, 1, nullptr, NODES_TASK_CORE);
}

// ---------------------------------------------------------------------------
// JSON
// ---------------------------------------------------------------------------

static void numberOrNull(JsonObject out, const char *key, double value)
{
    if (isnan(value)) {
        out[key] = nullptr;
    } else {
        out[key] = value;
    }
}

static const char *nh3State(uint8_t flags)
{
    if (!(flags & NODE_FLAG_NH3_OK)) {
        return "error";
    }
    if (flags & NODE_FLAG_NH3_WARMING) {
        return "warming";
    }
    if (!(flags & NODE_FLAG_NH3_CALIBRATED)) {
        return "uncalibrated";
    }
    return "ok";
}

// Call with lock held. entry and/or node may be null; index is entry's registry index.
static void nodeObject(JsonObject out, const uint8_t id[NODE_ID_LEN], const NodeEntry *entry, const NodeLive *node,
                       int index)
{
    out["id"] = nodeIdToString(id);
    out["registered"] = entry != nullptr;
    if (entry) {
        out["name"] = entry->name;
        out["location"] = entry->location;
        numberOrNull(out, "lat", entry->lat);
        numberOrNull(out, "lon", entry->lon);
        numberOrNull(out, "nh3_high", entry->nh3High);
        out["offline_alert"] = (bool)entry->offlineAlert;
    }

    out["online"] = isOnline(node);
    if (node && node->lastMs != 0) {
        char mac[18];
        snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", node->mac[0], node->mac[1], node->mac[2],
                 node->mac[3], node->mac[4], node->mac[5]);
        out["mac"] = mac;
        out["rssi"] = node->rssi;
        out["age_ms"] = millis() - node->lastMs;
        out["interval_s"] = node->intervalS;
        out["joins"] = node->joins;
        out["readings"] = node->readings;
    }

    if (node && node->hasReading) {
        const NodeReading &r = node->reading;
        out["uptime_s"] = r.uptimeS;
        if (r.flags & NODE_FLAG_DHT_OK) {
            out["temperature"] = serialized(String(r.temperatureC10 / 10.0f, 1));
            out["humidity"] = serialized(String(r.humidity10 / 10.0f, 1));
        } else {
            out["temperature"] = nullptr;
            out["humidity"] = nullptr;
        }
        JsonObject nh3 = out["nh3"].to<JsonObject>();
        nh3["state"] = nh3State(r.flags);
        nh3["mv"] = r.nh3Mv;
        if ((r.flags & NODE_FLAG_NH3_OK) && (r.flags & NODE_FLAG_NH3_CALIBRATED)) {
            nh3["ppm"] = serialized(String(r.nh3Ppm10 / 10.0f, 1));
            nh3["ratio"] = serialized(String(r.nh3Ratio1000 / 1000.0f, 3));
        }
    }

    if (index >= 0) {
        JsonArray active = out["alerts"].to<JsonArray>();
        if (alertStates[index].nh3.active) {
            active.add("nh3_high");
        }
        if (alertStates[index].offline.active) {
            active.add("offline");
        }
    }
}

void nodesToJson(JsonArray out)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = 0; i < NODES_MAX; i++) {
        const NodeEntry &entry = registry.entries[i];
        if (entry.used) {
            nodeObject(out.add<JsonObject>(), entry.id, &entry, findLive(entry.id), i);
        }
    }
    for (const auto &node : live) {
        if (node.used && node.lastMs != 0 && !findEntry(node.id)) {
            nodeObject(out.add<JsonObject>(), node.id, nullptr, &node, -1);
        }
    }
    xSemaphoreGive(lock);
}

bool nodeToJson(const char *idText, JsonObject out)
{
    uint8_t id[NODE_ID_LEN];
    if (!nodeIdFromString(idText, id)) {
        return false;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    NodeEntry *entry = findEntry(id);
    NodeLive *node = findLive(id);
    bool known = entry || (node && node->lastMs != 0);
    if (known) {
        nodeObject(out, id, entry, node, entry ? (int)(entry - registry.entries) : -1);
    }
    xSemaphoreGive(lock);
    return known;
}

// Optional number: absent keeps it, null clears it.
template <typename T>
static const char *readNumber(JsonObjectConst in, const char *key, T &value, double low, double high, const char *error)
{
    JsonVariantConst v = in[key];
    if (v.isUnbound()) {
        return nullptr;
    }
    if (v.isNull()) {
        value = NAN;
        return nullptr;
    }
    if (!v.is<double>() || v.as<double>() < low || v.as<double>() > high) {
        return error;
    }
    value = v.as<double>();
    return nullptr;
}

static const char *readText(JsonObjectConst in, const char *key, char *out, size_t size, const char *error)
{
    JsonVariantConst v = in[key];
    if (v.isUnbound()) {
        return nullptr;
    }
    if (!v.is<const char *>() || strlen(v.as<const char *>()) >= size) {
        return error;
    }
    strlcpy(out, v.as<const char *>(), size);
    return nullptr;
}

// {"id": "246f28aabbcc", "name": "...", "location": "...", "lat": 23.8, "lon": 90.4,
//  "nh3_high": 25, "offline_alert": true}   keys left out keep their value
// {"id": "246f28aabbcc", "remove": true}
const char *nodesUpdate(JsonObjectConst in)
{
    uint8_t id[NODE_ID_LEN];
    if (!nodeIdFromString(in["id"] | "", id)) {
        return "id must be the node's 12-digit hex ID, e.g. 246f28aabbcc";
    }

    xSemaphoreTake(lock, portMAX_DELAY);
    NodeEntry *existing = findEntry(id);

    if (in["remove"] | false) {
        if (!existing) {
            xSemaphoreGive(lock);
            return "node is not registered";
        }
        memset(existing, 0, sizeof(*existing));
        saveRegistry();
        xSemaphoreGive(lock);
        return nullptr;
    }

    NodeEntry entry;
    if (existing) {
        entry = *existing;
    } else {
        memset(&entry, 0, sizeof(entry));
        entry.used = 1;
        memcpy(entry.id, id, NODE_ID_LEN);
        entry.lat = NAN;
        entry.lon = NAN;
        entry.nh3High = NAN;
        entry.offlineAlert = 1;
    }
    xSemaphoreGive(lock);

    const char *error = readText(in, "name", entry.name, sizeof(entry.name), "name must be text, up to 31 characters");
    if (!error) {
        error = readText(in, "location", entry.location, sizeof(entry.location),
                         "location must be text, up to 63 characters");
    }
    if (!error) {
        error = readNumber(in, "lat", entry.lat, -90, 90, "lat must be -90 to 90, or null");
    }
    if (!error) {
        error = readNumber(in, "lon", entry.lon, -180, 180, "lon must be -180 to 180, or null");
    }
    if (!error) {
        error = readNumber(in, "nh3_high", entry.nh3High, 0.1, 1000, "nh3_high must be 0.1 to 1000 ppm, or null");
    }
    if (!error && !in["offline_alert"].isUnbound()) {
        if (in["offline_alert"].is<bool>()) {
            entry.offlineAlert = in["offline_alert"];
        } else {
            error = "offline_alert must be true or false";
        }
    }
    if (error) {
        return error;
    }

    xSemaphoreTake(lock, portMAX_DELAY);
    NodeEntry *slot = findEntry(id); // look again: the lock was released
    if (!slot) {
        for (auto &candidate : registry.entries) {
            if (!candidate.used) {
                slot = &candidate;
                alertStates[slot - registry.entries] = {};
                break;
            }
        }
    }
    if (!slot) {
        xSemaphoreGive(lock);
        return "registry is full (16 nodes): remove one first";
    }
    *slot = entry;
    saveRegistry();
    xSemaphoreGive(lock);
    return nullptr;
}
