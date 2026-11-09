#include "control.h"

#include <atomic>

#include <Preferences.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "link.h"
#include "modem.h"
#include "sensor.h"

static const uint32_t CONTROL_TICK_MS = 1000;
static const uint32_t COMMAND_RETRY_MS = 3000;       // resend if the relay board hasn't switched yet
static const uint32_t OFFLINE_GRACE_MS = 60000;      // after boot, before "never heard" counts as offline
static const uint32_t ALERT_REPEAT_MS = 15 * 60000;  // at most one SMS per alert in this time
static const float TEMP_HYSTERESIS_C = 1.0f;         // an alert clears this far back inside its limit
static const uint32_t CONTROL_STACK_BYTES = 6144;
static const BaseType_t CONTROL_TASK_CORE = 1;

static const uint8_t SETTINGS_VERSION = 1;
static const char *NVS_NAMESPACE = "control";
static const char *NVS_KEY = "settings";

enum Source : uint8_t { SOURCE_LOCAL = 0, SOURCE_RELAY_BOARD = 1 };
enum Metric : uint8_t { METRIC_TEMPERATURE = 0, METRIC_HUMIDITY = 1 };

struct Rule {
    uint8_t configured;
    uint8_t enabled;
    uint8_t source;  // Source
    uint8_t metric;  // Metric
    uint8_t onAbove; // 1: on at >= onAt, off at <= offAt (fan). 0: on at <= onAt, off at >= offAt (heater)
    float onAt;
    float offAt;
};

struct Alerts {
    char phone[18];  // empty = alerts off
    float tempHigh;  // NAN = no limit
    float tempLow;   // NAN = no limit
    uint8_t offline; // SMS when the relay board stops answering
};

struct Settings {
    uint8_t version;
    Rule rules[CONTROL_RELAY_COUNT];
    Alerts alerts;
};

// Shared by the HTTP handlers and the control task.
static SemaphoreHandle_t settingsLock;
static Settings settings;

// Only the control task writes these.
static std::atomic<uint8_t> ruleWantsMask{0};

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------

static void defaultSettings(Settings &s)
{
    memset(&s, 0, sizeof(s));
    s.version = SETTINGS_VERSION;
    s.alerts.tempHigh = NAN;
    s.alerts.tempLow = NAN;
    s.alerts.offline = 1;
}

static void loadSettings()
{
    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, true);
    bool loaded = prefs.getBytesLength(NVS_KEY) == sizeof(Settings) &&
                  prefs.getBytes(NVS_KEY, &settings, sizeof(Settings)) == sizeof(Settings) &&
                  settings.version == SETTINGS_VERSION;
    prefs.end();
    if (!loaded) {
        defaultSettings(settings);
    }
}

// Call with settingsLock held.
static void saveSettings()
{
    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    prefs.putBytes(NVS_KEY, &settings, sizeof(Settings));
    prefs.end();
}

static Settings copySettings()
{
    xSemaphoreTake(settingsLock, portMAX_DELAY);
    Settings copy = settings;
    xSemaphoreGive(settingsLock);
    return copy;
}

// ---------------------------------------------------------------------------
// Rules
// ---------------------------------------------------------------------------

static const char *sourceName(uint8_t source)
{
    return source == SOURCE_RELAY_BOARD ? "relay_board" : "local";
}

static const char *metricName(uint8_t metric)
{
    return metric == METRIC_HUMIDITY ? "humidity" : "temperature";
}

// The value a rule reads, or false if it isn't available.
static bool ruleInput(const Rule &rule, const SensorReading &local, const PeerStatus &peer, float &value)
{
    if (rule.source == SOURCE_LOCAL) {
        if (!local.ok) {
            return false;
        }
        value = rule.metric == METRIC_HUMIDITY ? local.humidity : local.temperatureC;
        return true;
    }
    if (!peer.online || !peer.sensorOk) {
        return false;
    }
    value = rule.metric == METRIC_HUMIDITY ? peer.humidity : peer.temperatureC;
    return true;
}

static void runRules(const Settings &s, const SensorReading &local, const PeerStatus &peer)
{
    static bool wants[CONTROL_RELAY_COUNT];
    static bool wasEnabled[CONTROL_RELAY_COUNT];
    static bool inputMissing[CONTROL_RELAY_COUNT];
    static uint32_t lastCommandMs[CONTROL_RELAY_COUNT];

    uint8_t mask = 0;
    for (uint8_t i = 0; i < CONTROL_RELAY_COUNT; i++) {
        const Rule &rule = s.rules[i];
        if (!rule.enabled) {
            wasEnabled[i] = false;
            continue;
        }
        if (!wasEnabled[i]) {
            // Newly enabled, or just booted: start from the relay's current
            // state, so a value between the two thresholds doesn't switch it.
            // Until the relay board has reported in, that state is unknown.
            if (peer.count == 0) {
                continue;
            }
            wasEnabled[i] = true;
            wants[i] = peer.relayMask & (1 << i);
            lastCommandMs[i] = millis() - COMMAND_RETRY_MS;
        }

        float value;
        if (ruleInput(rule, local, peer, value)) {
            if (inputMissing[i]) {
                inputMissing[i] = false;
                Serial.printf("Rule %d: %s %s back\n", i + 1, sourceName(rule.source), metricName(rule.metric));
            }
            bool on = rule.onAbove ? value >= rule.onAt : value <= rule.onAt;
            bool off = rule.onAbove ? value <= rule.offAt : value >= rule.offAt;
            if (on && !wants[i]) {
                Serial.printf("Rule %d: %s %.1f -> relay on\n", i + 1, metricName(rule.metric), value);
                wants[i] = true;
            } else if (off && wants[i]) {
                Serial.printf("Rule %d: %s %.1f -> relay off\n", i + 1, metricName(rule.metric), value);
                wants[i] = false;
            }
        } else {
            if (!inputMissing[i]) {
                inputMissing[i] = true;
                Serial.printf("Rule %d: no %s %s reading, relay off\n", i + 1, sourceName(rule.source),
                              metricName(rule.metric));
            }
            wants[i] = false; // fail safe
        }
        if (wants[i]) {
            mask |= 1 << i;
        }

        // Switch the relay if it disagrees, which also undoes a manual change on the relay board.
        bool isOn = peer.relayMask & (1 << i);
        if (peer.online && isOn != wants[i] && millis() - lastCommandMs[i] >= COMMAND_RETRY_MS) {
            lastCommandMs[i] = millis();
            bool sent = linkSendCommand(i + 1, wants[i] ? LINK_ON : LINK_OFF, 0);
            Serial.printf("Rule %d: relay %s %s\n", i + 1, wants[i] ? "on" : "off", sent ? "sent" : "not acknowledged");
        }
    }
    ruleWantsMask = mask;
}

// ---------------------------------------------------------------------------
// Alerts
// ---------------------------------------------------------------------------

struct AlertState {
    bool active;
    uint32_t lastSmsMs;
    bool everSent;
};

enum AlertId { ALERT_OFFLINE, ALERT_LOCAL_HIGH, ALERT_LOCAL_LOW, ALERT_REMOTE_HIGH, ALERT_REMOTE_LOW, ALERT_COUNT };
static AlertState alertStates[ALERT_COUNT];
static std::atomic<uint8_t> activeAlertMask{0};
static const char *ALERT_NAMES[ALERT_COUNT] = {"relay_board_offline", "local_temp_high", "local_temp_low",
                                               "relay_board_temp_high", "relay_board_temp_low"};

static void sendAlert(const Alerts &alerts, AlertState &state, const char *text)
{
    Serial.printf("Alert: %s\n", text);
    if (alerts.phone[0] == '\0') {
        return;
    }
    if (state.everSent && millis() - state.lastSmsMs < ALERT_REPEAT_MS) {
        Serial.println("Alert: SMS skipped, sent one recently");
        return;
    }
    if (modemQueueSms(alerts.phone, text)) {
        state.everSent = true;
        state.lastSmsMs = millis();
    } else {
        Serial.println("Alert: SMS queue full");
    }
}

// Raise or clear one alert. Returns true when it was raised just now.
static bool updateAlert(AlertId id, bool raise, bool clear)
{
    AlertState &state = alertStates[id];
    if (!state.active && raise) {
        state.active = true;
        return true;
    }
    if (state.active && clear) {
        state.active = false;
    }
    return false;
}

static void checkTemperature(const Alerts &alerts, const char *where, bool ok, float t, AlertId high, AlertId low)
{
    char text[SMS_TEXT_MAX + 1];
    if (!ok) {
        return; // keep the alert as it was until there is a reading again
    }
    bool hasHigh = !isnan(alerts.tempHigh);
    if (updateAlert(high, hasHigh && t >= alerts.tempHigh, !hasHigh || t <= alerts.tempHigh - TEMP_HYSTERESIS_C)) {
        snprintf(text, sizeof(text), "Alert: %s temperature %.1f C, above %.1f C", where, t, alerts.tempHigh);
        sendAlert(alerts, alertStates[high], text);
    }
    bool hasLow = !isnan(alerts.tempLow);
    if (updateAlert(low, hasLow && t <= alerts.tempLow, !hasLow || t >= alerts.tempLow + TEMP_HYSTERESIS_C)) {
        snprintf(text, sizeof(text), "Alert: %s temperature %.1f C, below %.1f C", where, t, alerts.tempLow);
        sendAlert(alerts, alertStates[low], text);
    }
}

static void runAlerts(const Alerts &alerts, const SensorReading &local, const PeerStatus &peer)
{
    bool offline = peer.count > 0 ? !peer.online : millis() > OFFLINE_GRACE_MS;
    bool wasOffline = alertStates[ALERT_OFFLINE].active;
    if (updateAlert(ALERT_OFFLINE, alerts.offline && offline, !alerts.offline || !offline)) {
        sendAlert(alerts, alertStates[ALERT_OFFLINE],
                  peer.count > 0 ? "Alert: relay board stopped answering over ESP-NOW"
                                 : "Alert: no answer from the relay board over ESP-NOW since boot");
    } else if (wasOffline && !offline) {
        Serial.println("Alert: relay board back online");
        if (alerts.phone[0] != '\0' && alertStates[ALERT_OFFLINE].everSent) {
            modemQueueSms(alerts.phone, "OK: relay board back online");
        }
    }

    checkTemperature(alerts, "controller", local.ok, local.temperatureC, ALERT_LOCAL_HIGH, ALERT_LOCAL_LOW);
    checkTemperature(alerts, "relay board", peer.online && peer.sensorOk, peer.temperatureC, ALERT_REMOTE_HIGH,
                     ALERT_REMOTE_LOW);

    uint8_t mask = 0;
    for (uint8_t i = 0; i < ALERT_COUNT; i++) {
        if (alertStates[i].active) {
            mask |= 1 << i;
        }
    }
    activeAlertMask = mask;
}

// ---------------------------------------------------------------------------
// Task
// ---------------------------------------------------------------------------

static void controlTask(void *)
{
    uint32_t lastStatusMs = millis() - LINK_STATUS_INTERVAL_MS;
    for (;;) {
        if (millis() - lastStatusMs >= LINK_STATUS_INTERVAL_MS) {
            lastStatusMs = millis();
            linkSendStatus(0, 0); // the relay board shows our sensor and knows we're alive
        }

        Settings s = copySettings();
        SensorReading local = sensorRead();
        PeerStatus peer = linkPeerStatus();
        runRules(s, local, peer);
        runAlerts(s.alerts, local, peer);

        vTaskDelay(pdMS_TO_TICKS(CONTROL_TICK_MS));
    }
}

void controlBegin()
{
    settingsLock = xSemaphoreCreateMutex();
    loadSettings();
    xTaskCreatePinnedToCore(controlTask, "Control", CONTROL_STACK_BYTES, nullptr, 1, nullptr, CONTROL_TASK_CORE);
}

String controlAlertPhone()
{
    return String(copySettings().alerts.phone);
}

bool controlRelayHasRule(uint8_t relay)
{
    if (relay < 1 || relay > CONTROL_RELAY_COUNT) {
        return false;
    }
    xSemaphoreTake(settingsLock, portMAX_DELAY);
    bool enabled = settings.rules[relay - 1].enabled;
    xSemaphoreGive(settingsLock);
    return enabled;
}

// ---------------------------------------------------------------------------
// JSON
// ---------------------------------------------------------------------------

void controlRulesToJson(JsonArray out)
{
    Settings s = copySettings();
    uint8_t wants = ruleWantsMask;
    for (uint8_t i = 0; i < CONTROL_RELAY_COUNT; i++) {
        const Rule &rule = s.rules[i];
        JsonObject obj = out.add<JsonObject>();
        obj["relay"] = i + 1;
        obj["enabled"] = (bool)rule.enabled;
        if (!rule.configured) {
            continue;
        }
        obj["sensor"] = sourceName(rule.source);
        obj["metric"] = metricName(rule.metric);
        obj[rule.onAbove ? "on_above" : "on_below"] = rule.onAt;
        obj[rule.onAbove ? "off_below" : "off_above"] = rule.offAt;
        if (rule.enabled) {
            obj["wants"] = (wants & (1 << i)) ? "on" : "off";
        }
    }
}

// {"relay": 1, "enabled": true, "sensor": "local" | "relay_board", "metric": "temperature" | "humidity",
//  "on_above": 30, "off_below": 28}   or   "on_below": 18, "off_above": 20
// {"relay": 1, "enabled": false} turns a rule off and keeps its settings.
const char *controlSetRule(JsonObjectConst in)
{
    int relay = in["relay"] | 0;
    if (relay < 1 || relay > CONTROL_RELAY_COUNT) {
        return "relay must be 1-4";
    }
    if (!in["enabled"].is<bool>()) {
        return "enabled must be true or false";
    }
    bool enabled = in["enabled"];

    xSemaphoreTake(settingsLock, portMAX_DELAY);
    Rule rule = settings.rules[relay - 1];
    xSemaphoreGive(settingsLock);

    bool hasThresholds = in["on_above"].is<float>() || in["on_below"].is<float>();
    if (hasThresholds || in["sensor"].is<const char *>() || in["metric"].is<const char *>()) {
        const char *source = in["sensor"] | "local";
        const char *metric = in["metric"] | "temperature";
        if (strcmp(source, "local") == 0) {
            rule.source = SOURCE_LOCAL;
        } else if (strcmp(source, "relay_board") == 0) {
            rule.source = SOURCE_RELAY_BOARD;
        } else {
            return "sensor must be local or relay_board";
        }
        if (strcmp(metric, "temperature") == 0) {
            rule.metric = METRIC_TEMPERATURE;
        } else if (strcmp(metric, "humidity") == 0) {
            rule.metric = METRIC_HUMIDITY;
        } else {
            return "metric must be temperature or humidity";
        }

        if (in["on_above"].is<float>() && in["off_below"].is<float>()) {
            rule.onAbove = 1;
            rule.onAt = in["on_above"];
            rule.offAt = in["off_below"];
            if (rule.offAt >= rule.onAt) {
                return "off_below must be lower than on_above";
            }
        } else if (in["on_below"].is<float>() && in["off_above"].is<float>()) {
            rule.onAbove = 0;
            rule.onAt = in["on_below"];
            rule.offAt = in["off_above"];
            if (rule.offAt <= rule.onAt) {
                return "off_above must be higher than on_below";
            }
        } else {
            return "give on_above + off_below, or on_below + off_above";
        }

        float low = rule.metric == METRIC_HUMIDITY ? 0 : -40;
        float high = rule.metric == METRIC_HUMIDITY ? 100 : 80;
        if (rule.onAt < low || rule.onAt > high || rule.offAt < low || rule.offAt > high) {
            return rule.metric == METRIC_HUMIDITY ? "thresholds must be 0-100 %RH" : "thresholds must be -40 to 80 C";
        }
        rule.configured = 1;
    } else if (enabled && !rule.configured) {
        return "relay has no rule yet: give sensor, metric and thresholds";
    }
    rule.enabled = enabled;

    xSemaphoreTake(settingsLock, portMAX_DELAY);
    settings.rules[relay - 1] = rule;
    saveSettings();
    xSemaphoreGive(settingsLock);
    return nullptr;
}

static void limitToJson(JsonObject out, const char *key, float value)
{
    if (isnan(value)) {
        out[key] = nullptr;
    } else {
        out[key] = value;
    }
}

void controlAlertsToJson(JsonObject out)
{
    Settings s = copySettings();
    out["phone"] = s.alerts.phone;
    limitToJson(out, "temp_high", s.alerts.tempHigh);
    limitToJson(out, "temp_low", s.alerts.tempLow);
    out["offline"] = (bool)s.alerts.offline;

    JsonArray active = out["active"].to<JsonArray>();
    uint8_t mask = activeAlertMask;
    for (uint8_t i = 0; i < ALERT_COUNT; i++) {
        if (mask & (1 << i)) {
            active.add(ALERT_NAMES[i]);
        }
    }
}

// Reads an optional limit: absent keeps it, null clears it.
static const char *readLimit(JsonObjectConst in, const char *key, float &value)
{
    if (!in[key].isUnbound() && in[key].isNull()) {
        value = NAN;
    } else if (in[key].is<float>()) {
        value = in[key];
        if (value < -40 || value > 80) {
            return "temperature limits must be -40 to 80 C";
        }
    } else if (!in[key].isUnbound()) {
        return "temperature limits must be numbers or null";
    }
    return nullptr;
}

// Any of {"phone": "+880..." | "", "temp_high": 40 | null, "temp_low": 5 | null, "offline": true}.
// Keys left out keep their value.
const char *controlSetAlerts(JsonObjectConst in)
{
    Alerts alerts = copySettings().alerts;

    if (!in["phone"].isUnbound()) {
        const char *phone = in["phone"] | "";
        if (phone[0] != '\0' && !modemIsValidNumber(phone)) {
            return "phone must be + and 3-15 digits, or empty to turn SMS alerts off";
        }
        strlcpy(alerts.phone, phone, sizeof(alerts.phone));
    }
    const char *error = readLimit(in, "temp_high", alerts.tempHigh);
    if (!error) {
        error = readLimit(in, "temp_low", alerts.tempLow);
    }
    if (error) {
        return error;
    }
    if (!isnan(alerts.tempHigh) && !isnan(alerts.tempLow) && alerts.tempLow >= alerts.tempHigh) {
        return "temp_low must be lower than temp_high";
    }
    if (!in["offline"].isUnbound()) {
        if (!in["offline"].is<bool>()) {
            return "offline must be true or false";
        }
        alerts.offline = in["offline"];
    }

    xSemaphoreTake(settingsLock, portMAX_DELAY);
    settings.alerts = alerts;
    saveSettings();
    xSemaphoreGive(settingsLock);
    return nullptr;
}
