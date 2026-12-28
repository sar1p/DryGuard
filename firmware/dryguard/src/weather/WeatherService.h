#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include "../core/Types.h"

namespace dryguard {

// Runs on Core 0 at priority 0 (below Application=1 and Motor=2 on Core 1).
// Fetches BMKG + Open-Meteo + MET Norway sequentially using one TLS client at a time
// and early-exit stream reads (<3 KB buffer per API).
class WeatherService {
 public:
  bool begin();
  void requestRefresh();
  bool latest(WeatherConsensusSnapshot& out) const;

 private:
  static void taskEntry(void* instance);
  void taskLoop();
  bool ensureNtp();
  bool pollAll(uint32_t nowMs);

  QueueHandle_t snapshotQueue_ = nullptr;
  TaskHandle_t task_ = nullptr;
  volatile bool refreshRequested_ = false;
  bool ntpStarted_ = false;
  bool ntpSynced_ = false;
  char metIfModifiedSince_[48] = {};
  WeatherApiResult lastMetResult_{};
};

}  // namespace dryguard
