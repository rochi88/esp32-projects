#include "detector.h"

#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/micro/schema/schema_generated.h"

static const char* TAG = "detector";

extern const uint8_t model_start[] asm("_binary_person_detect_tflite_start");
extern const uint8_t model_end[] asm("_binary_person_detect_tflite_end");

namespace {
constexpr int kPersonIndex = 1;  // output: [no_person, person]
// 100 KB activations + room for esp-nn's optimized-kernel scratch buffers.
constexpr size_t kArenaSize = 160 * 1024;
}  // namespace

struct PersonDetector::Impl {
  tflite::MicroMutableOpResolver<5> resolver;
  tflite::MicroInterpreter* interpreter = nullptr;
  TfLiteTensor* in = nullptr;
  TfLiteTensor* out = nullptr;
};

bool PersonDetector::init() {
  // EMBED_FILES gives no alignment guarantee; flatbuffers want 8-byte
  // alignment, so copy the model into an aligned PSRAM buffer once.
  const size_t len = model_end - model_start;
  auto* model_buf = static_cast<uint8_t*>(
      heap_caps_aligned_alloc(16, len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  // Arena in internal RAM when possible: activations are hot, PSRAM is slow.
  auto* arena = static_cast<uint8_t*>(heap_caps_aligned_alloc(
      16, kArenaSize, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  if (!arena) {
    ESP_LOGW(TAG, "arena falls back to PSRAM (slower inference)");
    arena = static_cast<uint8_t*>(
        heap_caps_aligned_alloc(16, kArenaSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  }
  if (!model_buf || !arena) {
    ESP_LOGE(TAG, "out of memory for model/arena");
    return false;
  }
  std::memcpy(model_buf, model_start, len);

  const tflite::Model* model = tflite::GetModel(model_buf);
  if (model->version() != TFLITE_SCHEMA_VERSION) {
    ESP_LOGE(TAG, "model schema %lu != supported %d",
             static_cast<unsigned long>(model->version()), TFLITE_SCHEMA_VERSION);
    return false;
  }

  impl_ = new Impl();
  impl_->resolver.AddAveragePool2D();
  impl_->resolver.AddConv2D();
  impl_->resolver.AddDepthwiseConv2D();
  impl_->resolver.AddReshape();
  impl_->resolver.AddSoftmax();
  impl_->interpreter =
      new tflite::MicroInterpreter(model, impl_->resolver, arena, kArenaSize);
  if (impl_->interpreter->AllocateTensors() != kTfLiteOk) {
    ESP_LOGE(TAG, "AllocateTensors failed");
    return false;
  }
  impl_->in = impl_->interpreter->input(0);
  impl_->out = impl_->interpreter->output(0);

  if (impl_->in->type != kTfLiteInt8 ||
      impl_->in->bytes != static_cast<size_t>(kModelSize * kModelSize) ||
      impl_->out->type != kTfLiteInt8) {
    ESP_LOGE(TAG, "unexpected model I/O (want int8 %dx%dx1 in, int8 out)", kModelSize,
             kModelSize);
    return false;
  }
  ESP_LOGI(TAG, "model %u bytes, arena used %u of %u", static_cast<unsigned>(len),
           static_cast<unsigned>(impl_->interpreter->arena_used_bytes()),
           static_cast<unsigned>(kArenaSize));
  return true;
}

int8_t* PersonDetector::input() { return impl_->in->data.int8; }

float PersonDetector::run() {
  if (impl_->interpreter->Invoke() != kTfLiteOk) return -1.0f;
  const int8_t q = impl_->out->data.int8[kPersonIndex];
  float p = (q - impl_->out->params.zero_point) * impl_->out->params.scale;
  if (p < 0) p = 0;
  if (p > 1) p = 1;
  return p;
}
