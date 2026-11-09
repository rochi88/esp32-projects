// Master copy in arduino_freeRTOS/shared/: edit it there, then run shared/sync.sh.
#include "sensor.h"

#include <DHT.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const uint32_t SENSOR_STACK_BYTES = 3072;
// The DHT22 read times pulses with interrupts off for about 5 ms. On a
// dual-core ESP32, core 1 keeps that away from WiFi on core 0. Single-core
// chips such as the ESP32-C3 have no core 1.
#if CONFIG_FREERTOS_UNICORE
static const BaseType_t SENSOR_TASK_CORE = tskNO_AFFINITY;
#else
static const BaseType_t SENSOR_TASK_CORE = 1;
#endif

static DHT *dht = nullptr;

static portMUX_TYPE readingLock = portMUX_INITIALIZER_UNLOCKED;
static float lastTemperature = NAN;
static float lastHumidity = NAN;
static uint32_t lastGoodMs = 0;
static bool everGood = false;

static void sensorTask(void *)
{
    bool failing = false;
    for (;;) {
        // Only this task uses the sensor. force=true reads it now instead of
        // returning the library's cached value; the humidity call then reuses
        // the same read.
        float temperature = dht->readTemperature(false, true);
        float humidity = dht->readHumidity();
        bool good = !isnan(temperature) && !isnan(humidity);

        if (good) {
            portENTER_CRITICAL(&readingLock);
            lastTemperature = temperature;
            lastHumidity = humidity;
            lastGoodMs = millis();
            everGood = true;
            portEXIT_CRITICAL(&readingLock);
        }
        if (good == failing) { // log changes only
            failing = !good;
            if (failing) {
                Serial.println("DHT22: read failed, check wiring (VCC 3.3V, DATA, GND)");
            } else {
                Serial.printf("DHT22: %.1f C, %.1f %%RH\n", temperature, humidity);
            }
        }

        vTaskDelay(pdMS_TO_TICKS(SENSOR_INTERVAL_MS));
    }
}

void sensorBegin(uint8_t dataPin)
{
    dht = new DHT(dataPin, DHT22);
    dht->begin(); // also turns on the pin's internal pull-up
    xTaskCreatePinnedToCore(sensorTask, "Sensor", SENSOR_STACK_BYTES, nullptr, 1, nullptr, SENSOR_TASK_CORE);
}

SensorReading sensorRead()
{
    SensorReading reading;
    portENTER_CRITICAL(&readingLock);
    reading.temperatureC = lastTemperature;
    reading.humidity = lastHumidity;
    reading.ageMs = millis() - lastGoodMs;
    bool good = everGood;
    portEXIT_CRITICAL(&readingLock);

    reading.ok = good && reading.ageMs < SENSOR_STALE_MS;
    if (!good) {
        reading.ageMs = 0;
    }
    return reading;
}
