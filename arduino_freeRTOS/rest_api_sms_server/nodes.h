#pragma once

// Weather nodes (esp32c3_supermini_weather_node) over ESP-NOW.
//
// Every node is known by its ID: the chip's factory MAC, e.g. "246f28aabbcc".
// A node that sends a valid HELLO is accepted and shows up in GET /nodes,
// even before it is registered. Registering an ID (POST /node) gives it a
// name, a location, optional coordinates and alert settings. These are saved
// in NVS, so a node's location can always be looked up from its ID.
//
// Alerts (SMS to the number in /alerts) for registered nodes:
//   NH3 at or above the node's nh3_high, cleared below 90% of it
//   the node stops reporting (3 missed readings), if offline_alert is on

#include <ArduinoJson.h>

static const uint8_t NODES_MAX = 16;

// Start handling node messages. Call after linkBegin(). key: nodeKey from secrets.h.
void nodesBegin(const char *key);

// HTTP helpers.
void nodesToJson(JsonArray out);
// false if the ID isn't valid, or the node is neither registered nor seen.
bool nodeToJson(const char *id, JsonObject out);
// Register, update or remove a node. Returns nullptr on success, or an error message.
const char *nodesUpdate(JsonObjectConst in);
