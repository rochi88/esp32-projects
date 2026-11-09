#include "nh3.h"

#include <Preferences.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const uint32_t SAMPLE_INTERVAL_MS = 1000;
static const int SAMPLES_PER_READ = 32;
static const float SMOOTHING = 0.2f;    // weight of each new reading
static const uint16_t MIN_SENSOR_MV = 50; // below: AO not connected or heater off
static const uint32_t NH3_STACK_BYTES = 3072;
static const char *NVS_NAMESPACE = "nh3";

static uint8_t pin;
static uint16_t supply;
static float divider;

static portMUX_TYPE readingLock = portMUX_INITIALIZER_UNLOCKED;
static float smoothedMv = NAN;
static float r0 = NAN; // Rs in clean air / NH3_CLEAN_AIR_RATIO, in RL units

// Rs in units of RL, from the AO voltage.
static float rsFromMv(float sensorMv)
{
    return (supply - sensorMv) / sensorMv;
}

static bool inRange(float sensorMv)
{
    return !isnan(sensorMv) && sensorMv >= MIN_SENSOR_MV && sensorMv < supply - 20;
}

static void nh3Task(void *)
{
    bool wasOk = true;
    for (;;) {
        uint32_t sum = 0;
        for (int i = 0; i < SAMPLES_PER_READ; i++) {
            sum += analogReadMilliVolts(pin); // uses the chip's ADC calibration
        }
        float mv = (float)sum / SAMPLES_PER_READ * divider;

        portENTER_CRITICAL(&readingLock);
        smoothedMv = isnan(smoothedMv) ? mv : smoothedMv + SMOOTHING * (mv - smoothedMv);
        float current = smoothedMv;
        portEXIT_CRITICAL(&readingLock);

        bool ok = inRange(current);
        if (ok != wasOk) {
            wasOk = ok;
            Serial.printf(ok ? "NH3: sensor output %.0f mV\n" : "NH3: sensor output %.0f mV out of range, check wiring\n",
                          current);
        }
        vTaskDelay(pdMS_TO_TICKS(SAMPLE_INTERVAL_MS));
    }
}

void nh3Begin(uint8_t adcPin, uint16_t supplyMv, float dividerRatio)
{
    pin = adcPin;
    supply = supplyMv;
    divider = dividerRatio;
    analogReadResolution(12);
    analogSetPinAttenuation(pin, ADC_11db); // 0 - about 2.5 V on the ESP32-C3

    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, true);
    r0 = prefs.getFloat("r0", NAN);
    prefs.end();
    if (isnan(r0)) {
        Serial.println("NH3: not calibrated, send 'calibrate' in clean air to report ppm");
    } else {
        Serial.printf("NH3: R0 = %.3f\n", r0);
    }

    xTaskCreate(nh3Task, "NH3", NH3_STACK_BYTES, nullptr, 1, nullptr);
}

Nh3Reading nh3Read()
{
    portENTER_CRITICAL(&readingLock);
    float mv = smoothedMv;
    float savedR0 = r0;
    portEXIT_CRITICAL(&readingLock);

    Nh3Reading reading = {};
    reading.ok = inRange(mv);
    reading.warming = millis() < NH3_WARMUP_MS;
    reading.sensorMv = isnan(mv) ? 0 : (uint16_t)lroundf(mv);
    reading.calibrated = !isnan(savedR0) && savedR0 > 0;
    if (reading.ok && reading.calibrated) {
        reading.ratio = rsFromMv(mv) / savedR0;
        reading.ppm = NH3_CURVE_A * powf(reading.ratio, NH3_CURVE_B);
    }
    return reading;
}

bool nh3Calibrate(float &newR0)
{
    portENTER_CRITICAL(&readingLock);
    float mv = smoothedMv;
    portEXIT_CRITICAL(&readingLock);
    if (!inRange(mv)) {
        return false;
    }

    newR0 = rsFromMv(mv) / NH3_CLEAN_AIR_RATIO;
    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    prefs.putFloat("r0", newR0);
    prefs.end();

    portENTER_CRITICAL(&readingLock);
    r0 = newR0;
    portEXIT_CRITICAL(&readingLock);
    return true;
}

void nh3ClearCalibration()
{
    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    prefs.remove("r0");
    prefs.end();

    portENTER_CRITICAL(&readingLock);
    r0 = NAN;
    portEXIT_CRITICAL(&readingLock);
}
