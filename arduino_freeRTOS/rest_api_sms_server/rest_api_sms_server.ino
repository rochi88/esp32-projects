#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoJson.h>
#include <esp_psram.h>
#include <esp32/himem.h>

#include "secrets.h" // add WLAN Credentials in here.

#include "control.h"
#include "link.h"   // ESP-NOW link to relay_board_api_server (shared file)
#include "modem.h"
#include "nodes.h"  // weather nodes over ESP-NOW
#include "sensor.h" // DHT22 temperature / humidity (shared file)
#include "status_led.h"

// DHT22 / AM2302 data pin: free on every T-Call model in utilities.h
static const uint8_t SENSOR_PIN = 18;

static const uint32_t PULSE_MAX_MS = 600000;
static const uint32_t RELAY_REPLY_TIMEOUT_MS = 500;

WebServer server(80);

void sendError(int status, const char *message)
{
    String body = String("{\"error\":\"") + message + "\"}";
    server.send(status, "application/json", body);
}

// POST /data {"sensor": "<phone number>"}
void handleSendSms()
{
    Serial.println("Received POST request");
    statusLedFlash();

    if (!server.hasArg("plain")) {
        sendError(400, "missing JSON body");
        return;
    }

    JsonDocument request;
    if (deserializeJson(request, server.arg("plain"))) {
        sendError(400, "invalid JSON");
        return;
    }

    const char *phoneNumber = request["sensor"];
    if (phoneNumber == nullptr || !modemIsValidNumber(phoneNumber)) {
        sendError(400, "sensor must be a phone number");
        return;
    }

    if (!modemQueueHello(phoneNumber)) {
        sendError(503, "SMS queue full");
        return;
    }

    server.send(202, "application/json", "{\"status\":\"queued\"}");
}

void sendJson(int status, const JsonDocument &doc)
{
    String body;
    serializeJson(doc, body);
    server.send(status, "application/json", body);
}

// Parses the JSON body, or sends an error and returns false.
bool readJsonBody(JsonDocument &request)
{
    if (!server.hasArg("plain")) {
        sendError(400, "missing JSON body (send Content-Type: application/json)");
        return false;
    }
    if (deserializeJson(request, server.arg("plain")) || !request.is<JsonObject>()) {
        sendError(400, "invalid JSON");
        return false;
    }
    return true;
}

// GET /status
void handleStatus()
{
    ModemStats stats = modemStats();
    LinkStats link = linkStats();
    PeerStatus peer = linkPeerStatus();
    JsonDocument response;
    response["queued"] = stats.queued;
    response["sent"] = stats.sent;
    response["failed"] = stats.failed;

    JsonObject espnow = response["espnow"].to<JsonObject>();
    espnow["mac"] = linkLocalMac();
    espnow["relay_board_online"] = peer.online;
    espnow["sent"] = link.sent;
    espnow["send_failed"] = link.sendFailed;
    espnow["received"] = link.received;
    espnow["dropped"] = link.dropped;
    sendJson(200, response);
}

// ---------------------------------------------------------------------------
// Relay board, over ESP-NOW
// ---------------------------------------------------------------------------

void addSensor(JsonObject obj, bool ok, float temperature, float humidity, uint32_t ageMs)
{
    obj["ok"] = ok;
    if (ok) {
        obj["temperature"] = serialized(String(temperature, 1));
        obj["humidity"] = serialized(String(humidity, 1));
    }
    obj["age_ms"] = ageMs;
}

void addRelays(JsonDocument &response, const PeerStatus &peer)
{
    response["online"] = peer.online;
    if (peer.count == 0) {
        response["relays"].to<JsonArray>();
        return;
    }
    response["age_ms"] = peer.ageMs;
    JsonArray relays = response["relays"].to<JsonArray>();
    for (uint8_t i = 0; i < peer.relayCount; i++) {
        JsonObject relay = relays.add<JsonObject>();
        relay["id"] = i + 1;
        relay["state"] = (peer.relayMask & (1 << i)) ? "on" : "off";
        relay["rule"] = controlRelayHasRule(i + 1);
    }
}

// GET /relays  last state the relay board reported (it reports every 5 s)
void handleGetRelays()
{
    JsonDocument response;
    addRelays(response, linkPeerStatus());
    sendJson(200, response);
}

// Sends a command and waits for the relay board's status reply, so the
// response shows the relays as they really are.
void sendRelayCommand(uint8_t relay, LinkAction action, uint32_t pulseMs)
{
    uint32_t before = linkPeerStatus().count;
    if (!linkSendCommand(relay, action, pulseMs)) {
        sendError(504, "relay board did not acknowledge (offline or wrong channel/key?)");
        return;
    }

    uint32_t start = millis();
    PeerStatus peer = linkPeerStatus();
    while (peer.count == before && millis() - start < RELAY_REPLY_TIMEOUT_MS) {
        delay(10);
        peer = linkPeerStatus();
    }
    if (peer.count == before) {
        sendError(504, "relay board acknowledged but sent no status");
        return;
    }

    JsonDocument response;
    addRelays(response, peer);
    sendJson(200, response);
}

bool parseAction(JsonVariantConst state, LinkAction &action)
{
    if (state.is<bool>()) {
        action = state.as<bool>() ? LINK_ON : LINK_OFF;
        return true;
    }
    const char *s = state | "";
    if (strcasecmp(s, "on") == 0) {
        action = LINK_ON;
    } else if (strcasecmp(s, "off") == 0) {
        action = LINK_OFF;
    } else if (strcasecmp(s, "toggle") == 0) {
        action = LINK_TOGGLE;
    } else {
        return false;
    }
    return true;
}

// POST /relay  {"id": 1, "state": "on" | "off" | "toggle"}  or  {"id": 1, "pulse_ms": 500}
void handlePostRelay()
{
    statusLedFlash();
    JsonDocument request;
    if (!readJsonBody(request)) {
        return;
    }

    int id = request["id"] | 0;
    if (id < 1 || id > CONTROL_RELAY_COUNT) {
        sendError(400, "id must be 1-4");
        return;
    }
    if (controlRelayHasRule(id)) {
        sendError(409, "relay is controlled by a rule: disable it with POST /rule first");
        return;
    }

    if (request["pulse_ms"].is<uint32_t>()) {
        uint32_t ms = request["pulse_ms"];
        if (ms == 0 || ms > PULSE_MAX_MS) {
            sendError(400, "pulse_ms must be 1-600000");
            return;
        }
        sendRelayCommand(id, LINK_PULSE, ms);
        return;
    }

    LinkAction action;
    if (!parseAction(request["state"], action)) {
        sendError(400, "state must be on, off, toggle or a boolean");
        return;
    }
    sendRelayCommand(id, action, 0);
}

// POST /relays  {"state": "on" | "off" | "toggle"}
void handlePostRelays()
{
    statusLedFlash();
    JsonDocument request;
    if (!readJsonBody(request)) {
        return;
    }

    for (uint8_t id = 1; id <= CONTROL_RELAY_COUNT; id++) {
        if (controlRelayHasRule(id)) {
            sendError(409, "a relay is controlled by a rule: disable it with POST /rule first");
            return;
        }
    }

    LinkAction action;
    if (!parseAction(request["state"], action)) {
        sendError(400, "state must be on, off, toggle or a boolean");
        return;
    }
    sendRelayCommand(0, action, 0);
}

// GET /sensors  this board's DHT22 and the relay board's
void handleGetSensors()
{
    JsonDocument response;
    SensorReading local = sensorRead();
    addSensor(response["local"].to<JsonObject>(), local.ok, local.temperatureC, local.humidity, local.ageMs);

    PeerStatus peer = linkPeerStatus();
    JsonObject remote = response["relay_board"].to<JsonObject>();
    remote["online"] = peer.online;
    if (peer.count > 0) {
        addSensor(remote, peer.sensorOk, peer.temperatureC, peer.humidity, peer.ageMs);
    }
    sendJson(200, response);
}

// ---------------------------------------------------------------------------
// Weather nodes (nodes.cpp)
// ---------------------------------------------------------------------------

// GET /nodes  every registered node, plus unregistered nodes heard since boot
void handleGetNodes()
{
    JsonDocument response;
    nodesToJson(response["nodes"].to<JsonArray>());
    sendJson(200, response);
}

// GET /node?id=246f28aabbcc  one node: where it is and what it last reported
void handleGetNode()
{
    JsonDocument response;
    if (!nodeToJson(server.arg("id").c_str(), response.to<JsonObject>())) {
        sendError(404, "unknown node id");
        return;
    }
    sendJson(200, response);
}

// POST /node  register / update a node's location and alerts, or remove it
void handlePostNode()
{
    JsonDocument request;
    if (!readJsonBody(request)) {
        return;
    }
    const char *error = nodesUpdate(request.as<JsonObjectConst>());
    if (error) {
        sendError(400, error);
        return;
    }
    JsonDocument response;
    if (!nodeToJson(request["id"] | "", response.to<JsonObject>())) {
        response["status"] = "removed";
    }
    sendJson(200, response);
}

// ---------------------------------------------------------------------------
// Rules and alerts (control.cpp)
// ---------------------------------------------------------------------------

// GET /rules
void handleGetRules()
{
    JsonDocument response;
    controlRulesToJson(response["rules"].to<JsonArray>());
    sendJson(200, response);
}

// POST /rule
void handlePostRule()
{
    JsonDocument request;
    if (!readJsonBody(request)) {
        return;
    }
    const char *error = controlSetRule(request.as<JsonObjectConst>());
    if (error) {
        sendError(400, error);
        return;
    }
    handleGetRules();
}

// GET /alerts
void handleGetAlerts()
{
    JsonDocument response;
    controlAlertsToJson(response.to<JsonObject>());
    sendJson(200, response);
}

// POST /alerts
void handlePostAlerts()
{
    JsonDocument request;
    if (!readJsonBody(request)) {
        return;
    }
    const char *error = controlSetAlerts(request.as<JsonObjectConst>());
    if (error) {
        sendError(400, error);
        return;
    }
    handleGetAlerts();
}

void connectToWifi()
{
    WiFi.begin(ssid, password);
    Serial.println("Connecting");
    while (WiFi.status() != WL_CONNECTED) {
        delay(500);
        Serial.print(".");
    }
    Serial.println("");
    Serial.print("Connected to WiFi network with IP Address: ");
    Serial.println(WiFi.localIP());
}

// The ESP32 can only map 4 MB of PSRAM at once. On an 8 MB chip the rest is
// bank-switched (himem), so ESP.getPsramSize() alone shows about 4 MB.
void printPsramInfo()
{
    if (!esp_psram_is_initialized()) {
        Serial.println("PSRAM: not found");
        return;
    }
    Serial.printf("PSRAM: %u KB (heap %u KB + himem %u KB), free heap %u KB\n",
                  esp_psram_get_size() / 1024, ESP.getPsramSize() / 1024,
                  esp_himem_get_phys_size() / 1024, ESP.getFreePsram() / 1024);
}

void setup()
{
    Serial.begin(115200);
    delay(10);

    printPsramInfo();
    statusLedBegin();
    connectToWifi();
    modemBegin();
    sensorBegin(SENSOR_PIN);
    if (!linkBegin(peerMac, espnowKey)) {
        Serial.println("ESP-NOW is off: relay control and offline alerts won't work");
    }
    controlBegin();
    nodesBegin(nodeKey);

    server.on("/data", HTTP_POST, handleSendSms);
    server.on("/status", HTTP_GET, handleStatus);
    server.on("/relays", HTTP_GET, handleGetRelays);
    server.on("/relays", HTTP_POST, handlePostRelays);
    server.on("/relay", HTTP_POST, handlePostRelay);
    server.on("/sensors", HTTP_GET, handleGetSensors);
    server.on("/rules", HTTP_GET, handleGetRules);
    server.on("/rule", HTTP_POST, handlePostRule);
    server.on("/alerts", HTTP_GET, handleGetAlerts);
    server.on("/alerts", HTTP_POST, handlePostAlerts);
    server.on("/nodes", HTTP_GET, handleGetNodes);
    server.on("/node", HTTP_GET, handleGetNode);
    server.on("/node", HTTP_POST, handlePostNode);
    server.begin();
}

void loop()
{
    server.handleClient();
}
