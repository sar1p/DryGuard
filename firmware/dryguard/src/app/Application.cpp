#include "Application.h"

#include <Arduino.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../ai/model_edge_ai.h"
#include "../config/HardwareConfig.h"
#include "../diagnostics/Diagnostics.h"

namespace dryguard {
namespace {

constexpr size_t kCalibrationSamples = 20;

}  // namespace

Application::Application() : controller_(config::kSettings), buttons_(config::kButtonDebounceMs) {}

bool Application::begin() {
  if (!store_.begin()) {
    Serial.println("[FATAL] Could not open NVS storage");
    return false;
  }
  const SavedState restored = store_.load();
  controller_.restore(restored);
  snapshot_.position = restored.position;
  snapshot_.target = restored.position;
  lastSavedPosition_ = restored.position;
  Serial.printf("[STATE] estimate=%ld target=%ld power=%d mode=%d\n",
      static_cast<long>(restored.position), static_cast<long>(restored.target),
      controller_.state().enabled, static_cast<int>(restored.mode));
  Serial.println("[STATE] Startup OFF; send 'mode auto' or Blynk V9=0 to enable");
  Serial.println("[CLI] Type 'help' for status, parity, cal, weather, mode commands");

  sensors_.begin();
  Serial.println("[M_INIT] start");
  Serial.flush();
  if (!motor_.begin(restored.position)) {
    Serial.println("[FATAL] Could not start motor task/queues");
    return false;
  }
  // Pin App to Core 1 so Core 0 remains dedicated to Wi-Fi/lwIP/TLS stack.
  return xTaskCreatePinnedToCore(taskEntry, "DryGuardApp", config::kApplicationStackSize,
                                 this, 1, &task_, 1) == pdPASS;
}

void Application::taskEntry(void* instance) {
  static_cast<Application*>(instance)->taskLoop();
}

void Application::noteStateChange(const SavedState& before) {
  if (!sameState(before, controller_.state())) saveRequested_ = true;
}

void Application::handleCommand(CommandType type, int value) {
  const SavedState before = controller_.state();
  switch (type) {
    case CommandType::Power: controller_.setEnabled(value == 1); break;
    case CommandType::Automatic: controller_.setAutomatic(value == 1, snapshot_.position); break;
    case CommandType::Manual: controller_.setManual(value == 1, snapshot_.position); break;
    case CommandType::Inside:
    case CommandType::Outside:
      if (value != 1 || !controller_.state().enabled || !buttons_.accept(millis())) return;
      if (type == CommandType::Inside) controller_.moveInside();
      else controller_.moveOutside();
      break;
  }
  noteStateChange(before);
}

void Application::printStatus() const {
  Serial.printf("[STATUS] power=%d mode=%d pos=%ld target=%ld moving=%d\n",
                controller_.state().enabled, static_cast<int>(controller_.state().mode),
                static_cast<long>(snapshot_.position), static_cast<long>(snapshot_.target),
                snapshot_.moving);
  Serial.printf("[SENSOR] rainRaw=%d rainNorm=%.3f ldrRaw=%d ldrNorm=%.3f ahtOk=%d T=%.1fC RH=%.1f%% dTd=%.2f dryIdx=%.1f\n",
                readings_.rainRaw, readings_.rainNorm,
                readings_.lightRaw, readings_.ldrNorm,
                readings_.dhtValid ? 1 : 0, readings_.tempC, readings_.rhPct,
                readings_.dewPointSpread, readings_.dryingIndex);
  Serial.printf("[WEATHER] ok=%u/3 bmkg=%d om=%d met=%d risk=%.2f cloud=%.2f T=%.1f RH=%.1f %s\n",
                static_cast<unsigned>(weatherSnap_.apiOkCount),
                weatherSnap_.bmkgOk ? 1 : 0, weatherSnap_.openMeteoOk ? 1 : 0, weatherSnap_.metNoOk ? 1 : 0,
                weatherSnap_.rainRisk, weatherSnap_.cloudNorm, weatherSnap_.tempC, weatherSnap_.rhPct,
                weatherSnap_.bmkgOk ? "Sumber:BMKG" : "OFFLINE");
  Serial.printf("[AI] raw=%d (%s) commit=%d (%s) conf=%.1f%% hybrid=%d override=%d hyst=%u/%u trendN=%u\n",
                aiDecision_.rawClass, aiClassLabel(aiDecision_.rawClass),
                aiDecision_.committedClass, aiClassLabel(aiDecision_.committedClass),
                aiDecision_.confidence * 100.0f, aiDecision_.usedHybrid ? 1 : 0,
                aiDecision_.safetyOverride ? 1 : 0,
                static_cast<unsigned>(aiDecision_.hysteresisCount),
                static_cast<unsigned>(config::kAiHysteresisCount),
                static_cast<unsigned>(ai_.trendCount()));
  printMemoryDiagnostics();
}

void Application::runCalibration(const char* target) {
  if (!target || target[0] == '\0') {
    Serial.println("[CAL] Usage: cal rain_dry | rain_wet | ldr_dark | ldr_bright | aht");
    return;
  }
  const bool isTempRh = strcmp(target, "aht") == 0 || strcmp(target, "dht") == 0;
  const bool isRain = strcmp(target, "rain_dry") == 0 || strcmp(target, "rain_wet") == 0;
  const bool isLdr = strcmp(target, "ldr_dark") == 0 || strcmp(target, "ldr_bright") == 0;
  if (!isTempRh && !isRain && !isLdr) {
    Serial.printf("[CAL] Unknown target '%s'\n", target);
    return;
  }

  Serial.printf("[CAL] Capturing %u samples for '%s'...\n",
                static_cast<unsigned>(kCalibrationSamples), target);

  if (isTempRh) {
    float tSum = 0.0f, hSum = 0.0f, tMin = 100.0f, tMax = -100.0f, hMin = 200.0f, hMax = -1.0f;
    size_t okCount = 0;
    for (size_t i = 0; i < kCalibrationSamples; ++i) {
      int rRaw = 0, lRaw = 0;
      float t = 0.0f, h = 0.0f;
      bool ok = false;
      sensors_.readRawCalibrationSample(rRaw, lRaw, t, h, ok);
      if (ok) {
        ++okCount;
        tSum += t; hSum += h;
        if (t < tMin) tMin = t;
        if (t > tMax) tMax = t;
        if (h < hMin) hMin = h;
        if (h > hMax) hMax = h;
      }
      Serial.printf("  [%u/%u] ok=%d T=%.1fC RH=%.1f%% rain=%d ldr=%d\n",
                    static_cast<unsigned>(i + 1), static_cast<unsigned>(kCalibrationSamples),
                    ok ? 1 : 0, ok ? t : -99.0f, ok ? h : -1.0f, rRaw, lRaw);
      vTaskDelay(pdMS_TO_TICKS(1500));
    }
    if (okCount > 0) {
      Serial.printf("[CAL_SUMMARY] aht ok=%u/%u T_mean=%.2f (min=%.1f max=%.1f) RH_mean=%.2f (min=%.1f max=%.1f)\n",
                    static_cast<unsigned>(okCount), static_cast<unsigned>(kCalibrationSamples),
                    tSum / okCount, tMin, tMax, hSum / okCount, hMin, hMax);
    } else {
      Serial.printf("[CAL_SUMMARY] aht ok=0/20 CHECK WIRING SDA=%u/SCL=%u/3V3/GND\n",
                    static_cast<unsigned>(config::kI2cSdaPin),
                    static_cast<unsigned>(config::kI2cSclPin));
    }
    return;
  }

  double sum = 0.0, sumSq = 0.0;
  int minVal = 4096, maxVal = -1;
  for (size_t i = 0; i < kCalibrationSamples; ++i) {
    int rRaw = 0, lRaw = 0;
    float t = 0.0f, h = 0.0f;
    bool ok = false;
    sensors_.readRawCalibrationSample(rRaw, lRaw, t, h, ok);
    const int val = isRain ? rRaw : lRaw;
    sum += val;
    sumSq += static_cast<double>(val) * val;
    if (val < minVal) minVal = val;
    if (val > maxVal) maxVal = val;
    Serial.printf("  [%u/%u] %s=%d\n",
                  static_cast<unsigned>(i + 1), static_cast<unsigned>(kCalibrationSamples),
                  target, val);
    vTaskDelay(pdMS_TO_TICKS(200));
  }
  const double mean = sum / kCalibrationSamples;
  const double var = (sumSq / kCalibrationSamples) - (mean * mean);
  const double stddev = var > 0.0 ? sqrt(var) : 0.0;
  Serial.printf("[CAL_SUMMARY] %s n=%u mean=%.1f std=%.2f min=%d max=%d\n",
                target, static_cast<unsigned>(kCalibrationSamples),
                mean, stddev, minVal, maxVal);
}

void Application::runParityAndBenchmark() {
  struct Vec8 { const char* id; float f[8]; int cls; float conf; };
  struct Vec10 { const char* id; float f[10]; int cls; float conf; };

  const Vec8 localVecs[4] = {
    {"V0", {28.4f, 44.0f, 13.423f, 0.8989f, 0.0f, 0.25f, -0.8333f, 0.0361f}, 0, 0.8490f},
    {"V1", {28.7f, 63.0f, 7.738f, 0.6067f, 0.0f, -0.0167f, 0.1667f, -0.0213f}, 1, 0.5183f},
    {"V2", {24.5f, 83.0f, 3.0777f, 0.1011f, 0.1248f, -0.15f, 1.0f, -0.0426f}, 2, 1.0000f},
    {"V3", {22.6f, 88.0f, 2.0893f, 0.1522f, 0.0f, 0.3167f, -1.1667f, 0.0243f}, 3, 0.7593f},
  };
  const Vec10 hybridVecs[4] = {
    {"H0", {28.2f, 55.0f, 9.8934f, 0.8911f, 0.0f, 0.2667f, -1.5f, 0.0385f, 0.04f, 0.135f}, 0, 0.8660f},
    {"H1", {31.3f, 43.0f, 14.0681f, 0.6944f, 0.0f, -0.0667f, 0.1667f, -0.0374f, 0.98f, 0.735f}, 1, 0.8850f},
    {"H2", {24.5f, 83.0f, 3.0777f, 0.1011f, 0.1248f, -0.15f, 1.0f, -0.0426f, 0.99f, 0.985f}, 2, 1.0000f},
    {"H3", {22.6f, 88.0f, 2.0893f, 0.1522f, 0.0f, 0.3167f, -1.1667f, 0.0243f, 0.39f, 0.075f}, 3, 0.7993f},
  };

  int passed = 0;
  for (const auto& v : localVecs) {
    float conf = 0.0f;
    const int got = predict_clothesline_with_conf(v.f, &conf);
    const bool ok = (got == v.cls) && (fabsf(conf - v.conf) < 0.001f);
    if (ok) ++passed;
    Serial.printf("[PARITY] %s got=%d exp=%d conf=%.4f expConf=%.4f %s\n",
                  v.id, got, v.cls, conf, v.conf, ok ? "PASS" : "FAIL");
  }
  for (const auto& v : hybridVecs) {
    float conf = 0.0f;
    const int got = predict_clothesline_hybrid(v.f, &conf);
    const bool ok = (got == v.cls) && (fabsf(conf - v.conf) < 0.001f);
    if (ok) ++passed;
    Serial.printf("[PARITY] %s got=%d exp=%d conf=%.4f expConf=%.4f %s\n",
                  v.id, got, v.cls, conf, v.conf, ok ? "PASS" : "FAIL");
  }

  volatile int sinkCls = 0;
  float conf = 0.0f;
  const uint32_t t0 = micros();
  for (int i = 0; i < 1000; ++i) {
    sinkCls = predict_clothesline_with_conf(localVecs[1].f, &conf);
  }
  const uint32_t dtLocalUs = micros() - t0;

  const uint32_t t1 = micros();
  for (int i = 0; i < 1000; ++i) {
    sinkCls = predict_clothesline_hybrid(hybridVecs[1].f, &conf);
  }
  const uint32_t dtHybridUs = micros() - t1;
  (void)sinkCls;

  Serial.printf("[PARITY_SUMMARY] %d/8 vectors PASS\n", passed);
  Serial.printf("[BENCH] Local_8feat=%.3f us/call | Hybrid_10feat=%.3f us/call\n",
                dtLocalUs / 1000.0f, dtHybridUs / 1000.0f);
  printMemoryDiagnostics();
}

void Application::handleSerialCommands() {
  while (Serial.available()) {
    const char c = static_cast<char>(Serial.read());
    if (c == '\r') continue;
    if (c == '\n') {
      cliBuf_[cliLen_] = '\0';
      if (cliLen_ > 0) {
        if (strcmp(cliBuf_, "help") == 0) {
          Serial.println("[CLI] Commands: help | status | parity | weather | diag i2c | cal <rain_dry|rain_wet|ldr_dark|ldr_bright|aht> | mode <auto|extend|retract|off>");
        } else if (strcmp(cliBuf_, "diag i2c") == 0 || strcmp(cliBuf_, "diag dht") == 0) {
          sensors_.diagI2cAndAht();
        } else if (strcmp(cliBuf_, "status") == 0) {
          printStatus();
        } else if (strcmp(cliBuf_, "parity") == 0) {
          runParityAndBenchmark();
        } else if (strcmp(cliBuf_, "weather") == 0) {
          weather_.requestRefresh();
          Serial.println("[API] Manual 3-API weather refresh requested");
        } else if (strncmp(cliBuf_, "cal ", 4) == 0) {
          runCalibration(cliBuf_ + 4);
        } else if (strcmp(cliBuf_, "mode auto") == 0) {
          handleCommand(CommandType::Power, 1);
          handleCommand(CommandType::Automatic, 1);
          Serial.println("[MODE] AUTO enabled");
        } else if (strcmp(cliBuf_, "mode extend") == 0) {
          handleCommand(CommandType::Power, 1);
          handleCommand(CommandType::Outside, 1);
          Serial.println("[MODE] MANUAL EXTEND");
        } else if (strcmp(cliBuf_, "mode retract") == 0) {
          handleCommand(CommandType::Power, 1);
          handleCommand(CommandType::Inside, 1);
          Serial.println("[MODE] MANUAL RETRACT");
        } else if (strcmp(cliBuf_, "mode off") == 0) {
          handleCommand(CommandType::Power, 0);
          Serial.println("[MODE] OFF");
        } else {
          Serial.printf("[CLI] Unknown command: '%s'\n", cliBuf_);
        }
      }
      cliLen_ = 0;
    } else if (cliLen_ < sizeof(cliBuf_) - 1) {
      cliBuf_[cliLen_++] = c;
    }
  }
}

bool Application::publishMotion() {
  const MotionRequest desired = controller_.motionRequest();
  if (requestPublished_ && sameRequest(desired, lastRequest_)) return true;
  const uint32_t nextSequence = commandSequence_ + 1;
  if (!motor_.request(desired, nextSequence)) {
    Serial.println("[ERROR] Motor command could not be queued");
    return false;
  }
  commandSequence_ = nextSequence;
  lastRequest_ = desired;
  requestPublished_ = true;
  saveRequested_ = true;
  return true;
}

void Application::saveCheckpoint(uint32_t now) {
  if (!requestPublished_ || snapshot_.commandSequence != commandSequence_) return;
  if (previouslyMoving_ && !snapshot_.moving) saveRequested_ = true;
  previouslyMoving_ = snapshot_.moving;
  const bool periodic = static_cast<uint32_t>(now - lastSavedAt_) >= config::kCheckpointIntervalMs &&
      labs(static_cast<long>(snapshot_.position - lastSavedPosition_)) >= config::kCheckpointStepDelta;
  if (!saveRequested_ && !periodic) return;
  if (retrySave_ && static_cast<uint32_t>(now - lastSaveAttempt_) < 1000) return;
  lastSaveAttempt_ = now;
  if (store_.save(controller_.checkpoint(snapshot_.position))) {
    saveRequested_ = false;
    retrySave_ = false;
    lastSavedAt_ = now;
    lastSavedPosition_ = snapshot_.position;
  } else {
    retrySave_ = true;
    Serial.println("[NVS] Checkpoint write failed; retry in 1 second");
  }
}

void Application::taskLoop() {
  Serial.println("[BOOT] App loop started");
  Serial.flush();
  readings_ = sensors_.sample(millis());
  lastSensorRead_ = millis();
  network_.begin(*this);
  // Start WeatherService AFTER WiFi.mode(WIFI_STA) is initialized by network_.begin().
  if (!weather_.begin()) {
    Serial.println("[WARN] Weather task failed to start; running local AI fallback");
  }
  for (;;) {
    const uint32_t now = millis();
    handleSerialCommands();
    motor_.snapshot(snapshot_);
    weather_.latest(weatherSnap_);

    if (static_cast<uint32_t>(now - lastSensorRead_) >= config::kSensorIntervalMs) {
      readings_ = sensors_.sample(now);
      lastSensorRead_ = now;
      if (readings_.dhtValid) {
        ai_.recordTrendSample(readings_.tempC, readings_.rhPct, readings_.ldrNorm, now);
      }
      aiDecision_ = ai_.evaluate(readings_, weatherSnap_, now);
    }

    network_.poll(now);
    const SavedState before = controller_.state();
    controller_.updateAiDecision(aiDecision_, readings_.valid);
    noteStateChange(before);

    if (publishMotion()) saveCheckpoint(millis());
    const DashboardState dashboard = {
        controller_.state(), readings_, snapshot_, weatherSnap_, aiDecision_};
    network_.publish(dashboard, millis());

    if (static_cast<uint32_t>(now - lastDiagnostics_) >= config::kDiagnosticsIntervalMs) {
      printStatus();
      lastDiagnostics_ = now;
    }
    vTaskDelay(pdMS_TO_TICKS(10) > 0 ? pdMS_TO_TICKS(10) : 1);
  }
}

}  // namespace dryguard
