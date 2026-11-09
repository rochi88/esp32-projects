// Board model: utilities.h has the pins and power setup for each one.
#define SIM800L_IP5306_VERSION_20190610
// #define SIM800L_AXP192_VERSION_20200327
// #define SIM800C_AXP192_VERSION_20200609
// #define SIM800L_IP5306_VERSION_20200811

// Print AT commands, including phone numbers, to the serial console.
#define DUMP_AT_COMMANDS

#define SerialMon Serial // Debug console
#define SerialAT Serial1 // AT commands to the modem

// TinyGSM reads these when it is included
#define TINY_GSM_DEBUG SerialMon
#define TINY_GSM_MODEM_SIM800
#define TINY_GSM_RX_BUFFER 1024
// Its default of 0 keeps the CPU spinning while it waits for the modem.
#define TINY_GSM_YIELD_MS 2

#include "modem.h"

#include <atomic>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "status_led.h"
#include "utilities.h"

#include <TinyGsmClient.h>

#ifdef DUMP_AT_COMMANDS
#include <StreamDebugger.h>
static StreamDebugger debugger(SerialAT, SerialMon);
static TinyGsm modem(debugger);
#else
static TinyGsm modem(SerialAT);
#endif

static const uint32_t MODEM_BAUD = 115200;
static const uint32_t NETWORK_TIMEOUT_MS = 30000;
static const uint32_t MODEM_CHECK_TIMEOUT_MS = 2000;
static const uint32_t MAINTAIN_INTERVAL_MS = 60000;

// Core 0 runs WiFi and TCP/IP and resets the board if a task keeps its idle
// task from running for 5 s, so the slow modem work stays on core 1.
static const BaseType_t MODEM_TASK_CORE = 1;
static const uint32_t MODEM_TASK_STACK_BYTES = 8192;
static const UBaseType_t SMS_QUEUE_LENGTH = 8;
static const size_t PHONE_NUMBER_BYTES = 17; // + and 15 digits and the terminator

// An empty text means "Hello from <IMEI>", which only the modem task knows.
struct SmsItem {
    char phoneNumber[PHONE_NUMBER_BYTES];
    char text[SMS_TEXT_MAX + 1];
};

static QueueHandle_t smsQueue;
static std::atomic<uint32_t> smsSent{0};
static std::atomic<uint32_t> smsFailed{0};

// Only modemTask touches these and the modem itself, so they need no locking.
static bool modemReady = false;
static String modemImei;

static bool connectToNetwork()
{
    if (!modemReady) {
        SerialMon.println("Initializing modem...");
        modemReady = modem.init();
        if (!modemReady) {
            SerialMon.println("Modem did not respond");
            return false;
        }
        modemImei = modem.getIMEI();
        DBG("IMEI:", modemImei);
    }

    if (modem.isNetworkConnected()) {
        return true;
    }
    SerialMon.println("Waiting for network...");
    if (modem.waitForNetwork(NETWORK_TIMEOUT_MS)) {
        return true;
    }

    // Tell a modem that has gone silent, often from a power dip, from one that
    // is running but can't register. A silent modem is set up again next time.
    if (!modem.testAT(MODEM_CHECK_TIMEOUT_MS)) {
        SerialMon.println("Modem stopped responding: check its power supply");
        modemReady = false;
        return false;
    }
    SerialMon.printf("No network. SIM status: %d (1 = ready), signal: %d (0-31, 99 = unknown)\n",
                     (int)modem.getSimStatus(), (int)modem.getSignalQuality());
    return false;
}

static void sendSms(const SmsItem &item)
{
    statusLedSetBusy(true);
    bool sent = connectToNetwork() &&
                modem.sendSMS(item.phoneNumber, item.text[0] ? String(item.text) : String("Hello from ") + modemImei);
    statusLedSetBusy(false);

    (sent ? smsSent : smsFailed)++;
    DBG("SMS:", sent ? "OK" : "fail");
}

static void modemTask(void *)
{
    SmsItem item;

    for (;;) {
        if (xQueueReceive(smsQueue, &item, pdMS_TO_TICKS(MAINTAIN_INTERVAL_MS)) == pdTRUE) {
            sendSms(item);
        } else if (modemReady) {
            modem.maintain();
        }
    }
}

void boardLedBegin()
{
    pinMode(LED_GPIO, OUTPUT);
}

void boardLedWrite(bool on)
{
    digitalWrite(LED_GPIO, on ? LED_ON : LED_OFF);
}

void modemBegin()
{
    smsQueue = xQueueCreate(SMS_QUEUE_LENGTH, sizeof(SmsItem));

    setupModem();
    SerialAT.begin(MODEM_BAUD, SERIAL_8N1, MODEM_RX, MODEM_TX);

    xTaskCreatePinnedToCore(modemTask, "Modem", MODEM_TASK_STACK_BYTES, nullptr, 1, nullptr,
                            MODEM_TASK_CORE);
}

bool modemIsValidNumber(const char *number)
{
    const char *digits = (*number == '+') ? number + 1 : number;
    size_t length = strlen(digits);
    if (length < 3 || length > PHONE_NUMBER_BYTES - 2) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (!isDigit(digits[i])) {
            return false;
        }
    }
    return true;
}

bool modemQueueSms(const char *phoneNumber, const char *text)
{
    SmsItem item;
    strlcpy(item.phoneNumber, phoneNumber, sizeof(item.phoneNumber));
    strlcpy(item.text, text, sizeof(item.text));
    return xQueueSend(smsQueue, &item, 0) == pdTRUE;
}

bool modemQueueHello(const char *phoneNumber)
{
    return modemQueueSms(phoneNumber, "");
}

ModemStats modemStats()
{
    return {(uint32_t)uxQueueMessagesWaiting(smsQueue), smsSent.load(), smsFailed.load()};
}
