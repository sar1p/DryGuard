#pragma once

#include <stddef.h>
#include <stdint.h>

#include "../config/HardwareConfig.h"
#include "../core/Types.h"

namespace dryguard {

struct TrendSample {
  float tempC;
  float rhPct;
  float ldrNorm;
};

// Pure C++11 Edge AI engine (zero Arduino dependencies -> fully host unit-testable).
class EdgeAiEngine {
 public:
  EdgeAiEngine();

  static float normalizeRainAdc(int rainRaw,
                                int adcDry = config::kRainAdcDry,
                                int adcWet = config::kRainAdcWet,
                                float deadband = config::kRainDeadband);
  static float normalizeLdrAdc(int ldrRaw,
                               int adcDark = config::kLdrAdcDark,
                               int adcBright = config::kLdrAdcBright);

  void recordTrendSample(float tempC, float rhPct, float ldrNorm, uint32_t nowMs);
  void reset();

  void buildFeatures(const SensorReadings& sensors,
                     const WeatherConsensusSnapshot& weather,
                     bool weatherFresh,
                     float outFeatures[10]) const;

  AiDecision evaluate(const SensorReadings& sensors,
                      const WeatherConsensusSnapshot& weather,
                      uint32_t nowMs);

  float deltaTemp10m() const;
  float deltaRh10m() const;
  float deltaLdr10m() const;
  size_t trendCount() const { return count_; }
  int committedClass() const { return committedClass_; }

 private:
  TrendSample ring_[config::kTrendWindowSamples]{};
  size_t head_ = 0;
  size_t count_ = 0;
  uint32_t lastTrendAtMs_ = 0;
  bool hasTrendSample_ = false;

  int committedClass_ = 3;  // Safe default: MALAM_LEMBAB (retracted)
  int pendingClass_ = 3;
  uint8_t pendingCount_ = 0;
};

}  // namespace dryguard
