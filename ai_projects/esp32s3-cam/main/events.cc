#include "events.h"

#include <cstdlib>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace {

struct Slot {
  AlertInfo info;
  uint8_t* jpg;
};

SemaphoreHandle_t s_lock;
Slot s_ring[kMaxEvents];
size_t s_count = 0;
size_t s_head = 0;  // next write position
uint32_t s_next_id = 1;

uint8_t* s_frame = nullptr;
size_t s_frame_len = 0;
uint32_t s_frame_seq = 0;

uint8_t* dup_psram(const uint8_t* src, size_t len) {
  auto* p = static_cast<uint8_t*>(heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (p) std::memcpy(p, src, len);
  return p;
}

}  // namespace

void events_init() { s_lock = xSemaphoreCreateMutex(); }

uint32_t events_add(float score, uint8_t* jpg, size_t len) {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  Slot& slot = s_ring[s_head];
  if (s_count == kMaxEvents) free(slot.jpg);  // overwrite oldest
  time_t now = time(nullptr);
  slot.info.id = s_next_id++;
  slot.info.epoch = now > 1700000000 ? now : 0;  // unsynced clock starts at 1970
  slot.info.uptime_s = static_cast<uint32_t>(esp_timer_get_time() / 1000000);
  slot.info.score = score;
  slot.info.jpeg_len = len;
  slot.jpg = jpg;
  s_head = (s_head + 1) % kMaxEvents;
  if (s_count < kMaxEvents) ++s_count;
  const uint32_t id = slot.info.id;
  xSemaphoreGive(s_lock);
  return id;
}

size_t events_list(AlertInfo* out, size_t max) {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  size_t n = 0;
  for (size_t i = 0; i < s_count && n < max; ++i) {
    const size_t idx = (s_head + kMaxEvents - 1 - i) % kMaxEvents;
    out[n++] = s_ring[idx].info;
  }
  xSemaphoreGive(s_lock);
  return n;
}

bool events_copy_jpeg(uint32_t id, uint8_t** out, size_t* len, AlertInfo* info) {
  bool found = false;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  for (size_t i = 0; i < s_count; ++i) {
    if (s_ring[i].info.id == id && s_ring[i].jpg) {
      *out = dup_psram(s_ring[i].jpg, s_ring[i].info.jpeg_len);
      *len = s_ring[i].info.jpeg_len;
      if (info) *info = s_ring[i].info;
      found = *out != nullptr;
      break;
    }
  }
  xSemaphoreGive(s_lock);
  return found;
}

void frame_publish(uint8_t* jpg, size_t len) {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  uint8_t* old = s_frame;
  s_frame = jpg;
  s_frame_len = len;
  ++s_frame_seq;
  xSemaphoreGive(s_lock);
  free(old);
}

bool frame_copy_if_new(uint32_t* seq, uint8_t** out, size_t* len) {
  bool ok = false;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  if (s_frame && s_frame_seq != *seq) {
    *out = dup_psram(s_frame, s_frame_len);
    *len = s_frame_len;
    *seq = s_frame_seq;
    ok = *out != nullptr;
  }
  xSemaphoreGive(s_lock);
  return ok;
}
