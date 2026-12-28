#pragma once

#include <stddef.h>
#include <stdint.h>

namespace dryguard {

enum class Mode : uint8_t { Idle = 0, Automatic = 1, Manual = 2 };

struct Settings {
  int32_t insidePosition;
  int32_t outsidePosition;
  int rainThreshold;
  int darkThreshold;
  int hysteresis;
};

struct SavedState {
  int32_t position;
  int32_t target;
  Mode mode;
  bool enabled;
  bool motionRequested;
};

struct SensorReadings {
  int rainRaw;
  int lightRaw;
  bool raining;
  bool dark;
  bool valid;
  // Extended Edge AI + DHT11 fields (default-initialized for backward compatibility)
  float tempC;
  float rhPct;
  bool dhtValid;
  float ldrNorm;
  float rainNorm;
  float dewPointSpread;
  float dryingIndex;
};

struct WeatherApiResult {
  bool ok;
  float rainRisk;
  float cloudNorm;
  float tempC;
  float rhPct;
  int weatherCode;
  char desc[24];
};

struct WeatherConsensusSnapshot {
  uint8_t apiOkCount;
  bool bmkgOk;
  bool openMeteoOk;
  bool metNoOk;
  bool valid;
  float rainRisk;
  float cloudNorm;
  float tempC;
  float rhPct;
  uint32_t updatedAtMs;
  char bmkgDesc[24];
};

struct AiDecision {
  int rawClass;
  int committedClass;
  float confidence;
  bool usedHybrid;
  bool safetyOverride;
  uint8_t hysteresisCount;
};

struct MotionRequest {
  bool move;
  int32_t target;
};

struct MotorSnapshot {
  int32_t position;
  int32_t target;
  bool moving;
  uint32_t commandSequence;
};

inline bool sameState(const SavedState& a, const SavedState& b) {
  return a.position == b.position && a.target == b.target && a.mode == b.mode &&
         a.enabled == b.enabled && a.motionRequested == b.motionRequested;
}

inline bool sameRequest(const MotionRequest& a, const MotionRequest& b) {
  // A hold request stops at the motor task's actual position, not a stale snapshot.
  return a.move == b.move && (!a.move || a.target == b.target);
}

inline const char* aiClassLabel(int cls) {
  switch (cls) {
    case 0: return "JEMUR_OPTIMAL";
    case 1: return "WASPADA_PROAKTIF";
    case 2: return "HUJAN_DARURAT";
    case 3: return "MALAM_LEMBAB";
    default: return "UNKNOWN";
  }
}

}  // namespace dryguard
