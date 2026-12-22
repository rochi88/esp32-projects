// On-device person detection: TFLite Micro running the 96x96 grayscale
// MobileNet person/no-person classifier (model/person_detect.tflite).
#pragma once

#include <cstdint>

constexpr int kModelSize = 96;  // model input is kModelSize x kModelSize x 1

class PersonDetector {
 public:
  bool init();
  // Fill with kModelSize*kModelSize int8 pixels before run().
  int8_t* input();
  // Returns P(person) in 0..1, or -1 on failure.
  float run();

 private:
  struct Impl;
  Impl* impl_ = nullptr;
};
