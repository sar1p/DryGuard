#pragma once

#include "../core/SensorPolicy.h"

namespace dryguard {

class SensorService {
 public:
  SensorService();
  void begin();
  SensorReadings sample(uint32_t nowMs);
  bool readRawCalibrationSample(int& rainRaw, int& ldrRaw, float& tempC, float& rhPct, bool& ahtOk);
  void diagI2cAndAht();

 private:
  static int medianRead(uint8_t pin);
  bool ensureAht25Ready();
  bool readAht25(float& tempC, float& rhPct, uint8_t* rawOut = nullptr);
  SensorPolicy policy_;
  bool i2cBusOk_ = false;
  bool ahtReady_ = false;
  bool hasValidAht_ = false;
  uint32_t lastAhtPollMs_ = 0;
  uint32_t lastAhtValidMs_ = 0;
  float cachedTempC_ = 0.0f;
  float cachedRhPct_ = 0.0f;
};

}  // namespace dryguard
