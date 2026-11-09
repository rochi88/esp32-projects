#pragma once

// Control logic for the relay board, run on this board over ESP-NOW:
//
// Rules   one per relay: switch it from a temperature or humidity reading,
//         with hysteresis, e.g. a fan on above 30 C and off below 28 C.
//         A relay with an enabled rule is owned by the rule: manual commands
//         are refused and changes made on the relay board are switched back.
//         If the reading is unavailable, the rule turns the relay off.
// Alerts  SMS to one number when the relay board stops answering over
//         ESP-NOW, or a temperature goes outside its limits.
//
// Both are saved in NVS and survive a reboot.

#include <ArduinoJson.h>

static const uint8_t CONTROL_RELAY_COUNT = 4;

// Load the settings and start the control task. Call after linkBegin() and modemBegin().
void controlBegin();

// The phone number alerts go to, or "" if SMS alerts are off. Also used by nodes.cpp.
String controlAlertPhone();

// True if relay (1-based) has an enabled rule.
bool controlRelayHasRule(uint8_t relay);

// HTTP helpers. The setters return nullptr on success, or an error message.
void controlRulesToJson(JsonArray out);
const char *controlSetRule(JsonObjectConst in);
void controlAlertsToJson(JsonObject out);
const char *controlSetAlerts(JsonObjectConst in);
