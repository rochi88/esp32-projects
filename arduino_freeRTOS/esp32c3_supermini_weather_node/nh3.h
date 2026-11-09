#pragma once

// MQ-137 ammonia (NH3) sensor module, analog output (AO) through a voltage divider.
//
// The sensor's resistance Rs falls as NH3 rises. The module turns that into a
// voltage across its load resistor RL: AO = Vcc * RL / (Rs + RL). From AO we
// get Rs in units of RL, so RL's value never matters: only the ratio Rs/R0 is
// used, and R0 is measured the same way during calibration.
//
//   ppm = NH3_CURVE_A * (Rs/R0) ^ NH3_CURVE_B
//
// R0 is Rs at a known point. Calibrate in clean outdoor air after the sensor
// has been powered for at least 24 hours: there Rs/R0 = NH3_CLEAN_AIR_RATIO.
// Uncalibrated, the node still reports the voltage, but no ppm.
//
// For an MQ-135, set A = 102.694, B = -2.488, clean air ratio = 3.6.
// Readings are estimates (roughly +/-30%): fine for "ammonia is rising", not
// for safety limits.

#include <Arduino.h>

static const float NH3_CURVE_A = 102.2f;   // MQ-137 datasheet curve fit
static const float NH3_CURVE_B = -2.473f;
static const float NH3_CLEAN_AIR_RATIO = 3.6f;
static const uint32_t NH3_WARMUP_MS = 3 * 60 * 1000; // after power-on, readings drift

struct Nh3Reading {
    bool ok;          // the output voltage is in range (sensor connected, heater on)
    bool warming;     // within NH3_WARMUP_MS of power-on
    bool calibrated;  // R0 is set, so ratio and ppm are valid
    float ppm;
    float ratio;      // Rs/R0
    uint16_t sensorMv; // AO voltage, before the divider
};

// Start the reading task. supplyMv: the module's VCC (5000). dividerRatio:
// AO volts per ADC volt, (Rtop + Rbottom) / Rbottom.
void nh3Begin(uint8_t adcPin, uint16_t supplyMv, float dividerRatio);

Nh3Reading nh3Read();

// Take the current reading as clean air and save R0 in flash. Returns false
// if the sensor output is out of range. r0 receives the new value (Rs/RL units).
bool nh3Calibrate(float &r0);

// Forget the saved R0.
void nh3ClearCalibration();
