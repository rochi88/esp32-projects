// In-memory (PSRAM) stores: the latest JPEG frame for the live stream, and a
// small ring of recent alert snapshots for the web UI and the webhook.
#pragma once

#include <cstddef>
#include <cstdint>
#include <ctime>

constexpr size_t kMaxEvents = 8;

struct AlertInfo {
  uint32_t id;
  time_t epoch;         // 0 if wall-clock time wasn't synced yet
  uint32_t uptime_s;
  float score;
  size_t jpeg_len;
};

void events_init();

// Takes ownership of jpg (malloc'd). Returns the new alert id (1-based).
uint32_t events_add(float score, uint8_t* jpg, size_t len);
// Newest first. Returns count written.
size_t events_list(AlertInfo* out, size_t max);
// Copies the snapshot of alert `id` into a new malloc'd buffer (caller frees).
bool events_copy_jpeg(uint32_t id, uint8_t** out, size_t* len, AlertInfo* info);

// Latest live frame. frame_publish takes ownership of jpg.
void frame_publish(uint8_t* jpg, size_t len);
// Copies the latest frame if its sequence number differs from *seq.
bool frame_copy_if_new(uint32_t* seq, uint8_t** out, size_t* len);
