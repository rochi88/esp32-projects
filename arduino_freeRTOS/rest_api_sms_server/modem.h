#pragma once

#include <Arduino.h>

struct ModemStats {
    uint32_t queued;
    uint32_t sent;
    uint32_t failed;
};

// The board's LED. The pin and polarity depend on the board model selected in modem.cpp.
void boardLedBegin();
void boardLedWrite(bool on);

// Power up the modem and start the task that owns it. Call once from setup().
void modemBegin();

// True for an optional + and 3 to 15 digits. The number goes into an AT
// command, so nothing else is allowed.
bool modemIsValidNumber(const char *number);

// Queue "Hello from <IMEI>" for a phone number and return at once, without
// waiting for the modem. Returns false if the queue is full.
bool modemQueueHello(const char *phoneNumber);

// Queue an SMS with any text (up to SMS_TEXT_MAX characters, longer is cut).
// Returns false if the queue is full.
static const size_t SMS_TEXT_MAX = 160;
bool modemQueueSms(const char *phoneNumber, const char *text);

// Counts since boot, safe to read from any task.
ModemStats modemStats();
