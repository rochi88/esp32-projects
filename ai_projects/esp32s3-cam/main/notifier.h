// Sends alerts to the configured webhook from a background task, so a slow
// network never stalls the camera pipeline.
#pragma once

#include <cstdint>

void notifier_start();
void notifier_post(uint32_t alert_id);  // non-blocking; drops if the queue is full
