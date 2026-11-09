#include "status_led.h"

#include <WiFi.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "modem.h"

static const uint32_t TICK_MS = 50;
static const uint32_t SLOW_BLINK_TICKS = 10;
static const uint32_t FLASH_TICKS = 3;
static const uint32_t LED_STACK_BYTES = 2048;
static const BaseType_t LED_TASK_CORE = 1;

static volatile bool modemBusy = false;
static volatile bool flashRequested = false;

static void ledTask(void *)
{
    uint32_t tick = 0;
    uint32_t flashTicksLeft = 0;

    for (;;) {
        tick++;
        if (flashRequested) {
            flashRequested = false;
            flashTicksLeft = FLASH_TICKS;
        }

        bool on;
        if (modemBusy) {
            on = tick % 2;
        } else if (WiFi.status() != WL_CONNECTED) {
            on = (tick / SLOW_BLINK_TICKS) % 2;
        } else if (flashTicksLeft > 0) {
            flashTicksLeft--;
            on = true;
        } else {
            on = false;
        }
        boardLedWrite(on);

        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
    }
}

void statusLedBegin()
{
    boardLedBegin();
    xTaskCreatePinnedToCore(ledTask, "Status LED", LED_STACK_BYTES, nullptr, 1, nullptr, LED_TASK_CORE);
}

void statusLedFlash()
{
    flashRequested = true;
}

void statusLedSetBusy(bool busy)
{
    modemBusy = busy;
}
