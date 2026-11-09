#pragma once

// DHT22 / AM2302 temperature / humidity sensor on one data wire
// (module pins VCC, DATA, GND). The master copy is in arduino_freeRTOS/shared/:
// edit it there, then run shared/sync.sh.
//
// A background task reads the sensor every SENSOR_INTERVAL_MS; sensorRead()
// returns the cached value and never touches the pin, so any task can call it.

#include <Arduino.h>

static const uint32_t SENSOR_INTERVAL_MS = 3000; // the DHT22 needs >= 2 s between reads
static const uint32_t SENSOR_STALE_MS = 15000;   // ok turns false after this long without a good read

struct SensorReading {
    bool ok;            // a good reading within SENSOR_STALE_MS
    float temperatureC; // last good value
    float humidity;     // last good value, %RH
    uint32_t ageMs;     // since the last good reading
};

// Start the sensor task. Call once from setup().
void sensorBegin(uint8_t dataPin);

SensorReading sensorRead();
