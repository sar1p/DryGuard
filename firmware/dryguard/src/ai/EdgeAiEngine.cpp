#include "EdgeAiEngine.h"

#include <math.h>

#include "model_edge_ai.h"

namespace dryguard {
namespace {

float clamp01(float v) {
  if (v < 0.0f) return 0.0f;
  if (v > 1.0f) return 1.0f;
  return v;
}

}  // namespace

EdgeAiEngine::EdgeAiEngine() { reset(); }

void EdgeAiEngine::reset() {
  head_ = 0;
  count_ = 0;
  lastTrendAtMs_ = 0;
  hasTrendSample_ = false;
  committedClass_ = 3;  // Safe retracted state
  pendingClass_ = 3;
  pendingCount_ = 0;
}

float EdgeAiEngine::normalizeRainAdc(int rainRaw, int adcDry, int adcWet, float deadband) {
  if (adcDry <= adcWet) return 0.0f;
  const float norm = clamp01(static_cast<float>(adcDry - rainRaw) /
                             static_cast<float>(adcDry - adcWet));
  return norm < deadband ? 0.0f : norm;
}

float EdgeAiEngine::normalizeLdrAdc(int ldrRaw, int adcDark, int adcBright) {
  if (adcDark <= adcBright) return 0.0f;
  return clamp01(static_cast<float>(adcDark - ldrRaw) /
                 static_cast<float>(adcDark - adcBright));
}

void EdgeAiEngine::recordTrendSample(float tempC, float rhPct, float ldrNorm, uint32_t nowMs) {
  if (hasTrendSample_ &&
      static_cast<uint32_t>(nowMs - lastTrendAtMs_) < config::kTrendSampleIntervalMs) {
    return;
  }
  ring_[head_] = {tempC, rhPct, ldrNorm};
  head_ = (head_ + 1) % config::kTrendWindowSamples;
  if (count_ < config::kTrendWindowSamples) ++count_;
  lastTrendAtMs_ = nowMs;
  hasTrendSample_ = true;
}

float EdgeAiEngine::deltaTemp10m() const {
  if (count_ < 2) return 0.0f;
  const size_t newest = (head_ + config::kTrendWindowSamples - 1) % config::kTrendWindowSamples;
  const size_t oldest = (head_ + config::kTrendWindowSamples - count_) % config::kTrendWindowSamples;
  return ring_[newest].tempC - ring_[oldest].tempC;
}

float EdgeAiEngine::deltaRh10m() const {
  if (count_ < 2) return 0.0f;
  const size_t newest = (head_ + config::kTrendWindowSamples - 1) % config::kTrendWindowSamples;
  const size_t oldest = (head_ + config::kTrendWindowSamples - count_) % config::kTrendWindowSamples;
  return ring_[newest].rhPct - ring_[oldest].rhPct;
}

float EdgeAiEngine::deltaLdr10m() const {
  if (count_ < 2) return 0.0f;
  const size_t newest = (head_ + config::kTrendWindowSamples - 1) % config::kTrendWindowSamples;
  const size_t oldest = (head_ + config::kTrendWindowSamples - count_) % config::kTrendWindowSamples;
  return ring_[newest].ldrNorm - ring_[oldest].ldrNorm;
}

void EdgeAiEngine::buildFeatures(const SensorReadings& sensors,
                                 const WeatherConsensusSnapshot& weather,
                                 bool weatherFresh,
                                 float outFeatures[10]) const {
  // If DHT11 temporarily fails, fall back to fresh 3-API consensus temp/RH if available.
  const float tempC = sensors.dhtValid ? sensors.tempC : (weatherFresh ? weather.tempC : 25.0f);
  const float rhPct = sensors.dhtValid ? sensors.rhPct : (weatherFresh ? weather.rhPct : 85.0f);
  outFeatures[0] = tempC;
  outFeatures[1] = rhPct;
  outFeatures[2] = compute_dew_point_spread(tempC, rhPct);
  outFeatures[3] = sensors.ldrNorm;
  outFeatures[4] = sensors.rainNorm;
  outFeatures[5] = deltaTemp10m();
  outFeatures[6] = deltaRh10m();
  outFeatures[7] = deltaLdr10m();
  outFeatures[8] = weatherFresh ? weather.rainRisk : 0.0f;
  outFeatures[9] = weatherFresh ? weather.cloudNorm : 0.0f;
}

AiDecision EdgeAiEngine::evaluate(const SensorReadings& sensors,
                                  const WeatherConsensusSnapshot& weather,
                                  uint32_t nowMs) {
  AiDecision decision{};
  const bool weatherFresh =
      weather.valid && weather.apiOkCount > 0 &&
      static_cast<uint32_t>(nowMs - weather.updatedAtMs) <= config::kWeatherStaleMs;

  if (!sensors.valid) {
    committedClass_ = 2;
    pendingClass_ = 2;
    pendingCount_ = config::kAiHysteresisCount;
    decision.rawClass = 2;
    decision.committedClass = 2;
    decision.confidence = 1.0f;
    decision.safetyOverride = true;
    decision.hysteresisCount = config::kAiHysteresisCount;
    return decision;
  }

  // Immediate emergency rain safety override (bypasses hysteresis).
  if (sensors.rainNorm >= config::kRainOverrideNorm) {
    committedClass_ = 2;
    pendingClass_ = 2;
    pendingCount_ = config::kAiHysteresisCount;
    decision.rawClass = 2;
    decision.committedClass = 2;
    decision.confidence = 1.0f;
    decision.safetyOverride = true;
    decision.hysteresisCount = config::kAiHysteresisCount;
    return decision;
  }

  float features[10];
  buildFeatures(sensors, weather, weatherFresh, features);
  float conf = 1.0f;
  const int rawCls = weatherFresh ? predict_clothesline_hybrid(features, &conf)
                                  : predict_clothesline_with_conf(features, &conf);

  // Also allow immediate emergency transition if AI predicts rain class 2 directly.
  if (rawCls == 2) {
    committedClass_ = 2;
    pendingClass_ = 2;
    pendingCount_ = config::kAiHysteresisCount;
  } else if (rawCls == committedClass_) {
    pendingClass_ = rawCls;
    pendingCount_ = config::kAiHysteresisCount;
  } else if (rawCls == pendingClass_) {
    if (pendingCount_ < config::kAiHysteresisCount) ++pendingCount_;
    if (pendingCount_ >= config::kAiHysteresisCount) {
      committedClass_ = rawCls;
    }
  } else {
    pendingClass_ = rawCls;
    pendingCount_ = 1;
  }

  decision.rawClass = rawCls;
  decision.committedClass = committedClass_;
  decision.confidence = conf;
  decision.usedHybrid = weatherFresh;
  decision.safetyOverride = false;
  decision.hysteresisCount = pendingCount_;
  return decision;
}

}  // namespace dryguard
