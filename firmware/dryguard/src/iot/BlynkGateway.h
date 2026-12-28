#pragma once

#include "../core/Types.h"

namespace dryguard {

enum class CommandType { Power, Automatic, Manual, Inside, Outside };

class CommandSink {
 public:
  virtual ~CommandSink() = default;
  virtual void handleCommand(CommandType type, int value) = 0;
};

struct DashboardState {
  SavedState control;
  SensorReadings sensors;
  MotorSnapshot motor;
  WeatherConsensusSnapshot weather;
  AiDecision ai;
};

// Blynk Free-Tier Virtual Pin Map (V1..V10, 10 datastreams on template TMPL662RYRQiX):
//   V1: temp_c (double, deg C)
//   V2: rh_pct (double, %)
//   V3: ldr_norm (double, 0..1)
//   V4: rain_norm (double, 0..1)
//   V5: drying_index (double, 0..100%)
//   V6: ai_class (enum: 0=JEMUR_OPTIMAL, 1=WASPADA_PROAKTIF, 2=HUJAN_DARURAT, 3=MALAM_LEMBAB)
//   V7: ai_confidence (double, 0..100%)
//   V8: position_text (string)
//   V9: override_mode (enum: 0=AUTO, 1=EXTEND, 2=RETRACT, 3=OFF)
//   V10: weather_consensus (string: "3/3 API R:..% C:..% Sumber:BMKG")
class BlynkGateway {
 public:
  void begin(CommandSink& sink);
  void poll(uint32_t now);
  void publish(const DashboardState& state, uint32_t now);
  void receiveOverride(int value);
  void onConnected();
  bool wifiConnected() const { return wifiWasConnected_; }
  bool usingFallback() const { return usingFallback_; }

 private:
  void connectWifi(bool useFallback, uint32_t now);

  CommandSink* sink_ = nullptr;
  bool wifiConfigured_ = false;
  bool fallbackConfigured_ = false;
  bool wifiBeginCalled_ = false;
  bool usingFallback_ = false;
  bool blynkConfigured_ = false;
  bool wifiWasConnected_ = false;
  bool cacheValid_ = false;
  bool refreshOverride_ = false;
  bool hasPublished_ = false;
  uint32_t lastWifiAttempt_ = 0;
  uint32_t lastBlynkAttempt_ = 0;
  uint32_t lastPublish_ = 0;
  uint32_t lastAlertMs_ = 0;
  int lastAlertClass_ = -1;
  DashboardState cached_{};
  char lastApiText_[64] = {};
};

}  // namespace dryguard
