#if __has_include("../Secrets.h")
#include "../Secrets.h"
#else
#include "../Secrets.example.h"
#endif

#ifndef WIFI_FALLBACK_SSID
#define WIFI_FALLBACK_SSID ""
#endif
#ifndef WIFI_FALLBACK_PASSWORD
#define WIFI_FALLBACK_PASSWORD ""
#endif

#define BLYNK_PRINT Serial
#include <Arduino.h>
#include <WiFi.h>
#include <BlynkSimpleEsp32.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "BlynkGateway.h"
#include "../config/HardwareConfig.h"

namespace {
dryguard::BlynkGateway* gateway = nullptr;

const char* positionText(const dryguard::DashboardState& state) {
  if (!state.control.enabled) return "SYSTEM OFF";
  if (state.motor.moving) {
    return state.motor.target > state.motor.position ? "EXTENDING >>" : "<< RETRACTING";
  }
  if (state.motor.position <= dryguard::config::kSettings.insidePosition + 100) return "RETRACTED";
  if (state.motor.position >= dryguard::config::kSettings.outsidePosition - 100) return "EXTENDED";
  return "PARTIAL";
}

int overrideCode(const dryguard::DashboardState& state) {
  if (!state.control.enabled) return 3;  // OFF
  if (state.control.mode == dryguard::Mode::Automatic) return 0;  // AUTO
  if (state.control.target >= dryguard::config::kSettings.outsidePosition - 100) return 1;  // EXTEND
  return 2;  // RETRACT
}

bool floatChanged(float a, float b, float eps) {
  return fabsf(a - b) > eps;
}

void formatApiText(const dryguard::DashboardState& state, char* out, size_t outSize) {
  if (state.weather.apiOkCount == 0 || !state.weather.valid) {
    snprintf(out, outSize, "OFFLINE (LOCAL AI)");
    return;
  }
  const int rPct = static_cast<int>(state.weather.rainRisk * 100.0f + 0.5f);
  const int cPct = static_cast<int>(state.weather.cloudNorm * 100.0f + 0.5f);
  snprintf(out, outSize, "%u/3 API R:%d%% C:%d%% %s",
           static_cast<unsigned>(state.weather.apiOkCount),
           rPct, cPct,
           state.weather.bmkgOk ? "Sumber:BMKG" : "No-BMKG");
}

}  // namespace

namespace dryguard {

void BlynkGateway::connectWifi(bool useFallback, uint32_t now) {
  usingFallback_ = useFallback && fallbackConfigured_;
  const char* ssid = usingFallback_ ? WIFI_FALLBACK_SSID : WIFI_SSID;
  const char* pass = usingFallback_ ? WIFI_FALLBACK_PASSWORD : WIFI_PASSWORD;
  lastWifiAttempt_ = now;
  if (wifiBeginCalled_) {
    WiFi.disconnect(false);
  }
  wifiBeginCalled_ = true;
  WiFi.begin(ssid, pass);
  Serial.printf("[IOT] Connecting Wi-Fi (%s): %s\n",
                usingFallback_ ? "FALLBACK" : "PRIMARY", ssid);
#if defined(ESP32)
  Serial.flush();
#endif
}

void BlynkGateway::begin(CommandSink& sink) {
  sink_ = &sink;
  gateway = this;
  // Decouple Wi-Fi lifecycle from Blynk auth token so 3 Weather APIs work even without Blynk!
  wifiConfigured_ = WIFI_SSID[0] != '\0';
  fallbackConfigured_ = WIFI_FALLBACK_SSID[0] != '\0';
  blynkConfigured_ = wifiConfigured_ && BLYNK_AUTH_TOKEN[0] != '\0';
  if (!wifiConfigured_) {
    Serial.println("[IOT] Wi-Fi SSID empty: offline local AI mode");
    return;
  }
  WiFi.mode(WIFI_STA);
#if defined(ESP32)
  WiFi.setSleep(true);
  WiFi.setTxPower(WIFI_POWER_11dBm);
#endif
  WiFi.setAutoReconnect(false);  // Managed explicitly for priority PRIMARY -> FALLBACK failover.
  connectWifi(false, millis());
  if (blynkConfigured_) {
    Blynk.config(BLYNK_AUTH_TOKEN);
    lastBlynkAttempt_ = millis() - config::kBlynkRetryMs;
  } else {
    Serial.println("[IOT] Blynk token empty: Wi-Fi active for 3 Weather APIs only");
  }
}

void BlynkGateway::poll(uint32_t now) {
  if (!wifiConfigured_) return;
  const bool connected = WiFi.status() == WL_CONNECTED;
  if (connected != wifiWasConnected_) {
    if (connected) {
      Serial.printf("[IOT] Wi-Fi connected (%s): %s\n",
                    usingFallback_ ? "FALLBACK" : "PRIMARY",
                    usingFallback_ ? WIFI_FALLBACK_SSID : WIFI_SSID);
    } else {
      Serial.println("[IOT] Wi-Fi disconnected");
      // Reset attempt timer cleanly; if fallback dropped, prioritize PRIMARY immediately.
      if (usingFallback_) {
        wifiWasConnected_ = false;
        connectWifi(false, now);
        return;
      } else {
        lastWifiAttempt_ = now;
      }
    }
    wifiWasConnected_ = connected;
  }
  if (!connected) {
    if (static_cast<uint32_t>(now - lastWifiAttempt_) >= config::kWifiRetryMs) {
      const bool nextFallback = fallbackConfigured_ ? !usingFallback_ : false;
      connectWifi(nextFallback, now);
    }
    return;
  }
  if (!blynkConfigured_) return;
  if (Blynk.connected()) {
    Blynk.run();
  } else if (static_cast<uint32_t>(now - lastBlynkAttempt_) >= config::kBlynkRetryMs) {
    lastBlynkAttempt_ = now;
    Blynk.connect(config::kBlynkConnectTimeoutMs);
  }
}

void BlynkGateway::onConnected() {
  cacheValid_ = false;
  refreshOverride_ = true;
  Serial.println("[IOT] Blynk connected; V1..V10 dashboard will refresh");
}

void BlynkGateway::receiveOverride(int value) {
  if (!sink_ || value < 0 || value > 3) return;
  switch (value) {
    case 0:  // AUTO
      sink_->handleCommand(CommandType::Power, 1);
      sink_->handleCommand(CommandType::Automatic, 1);
      break;
    case 1:  // EXTEND
      sink_->handleCommand(CommandType::Power, 1);
      sink_->handleCommand(CommandType::Outside, 1);
      break;
    case 2:  // RETRACT
      sink_->handleCommand(CommandType::Power, 1);
      sink_->handleCommand(CommandType::Inside, 1);
      break;
    case 3:  // OFF
      sink_->handleCommand(CommandType::Power, 0);
      break;
    default:
      return;
  }
  refreshOverride_ = true;
}

void BlynkGateway::publish(const DashboardState& state, uint32_t now) {
  if (!blynkConfigured_ || !Blynk.connected()) return;
  if (hasPublished_ && static_cast<uint32_t>(now - lastPublish_) < config::kDashboardIntervalMs) return;

  const float tempC = state.sensors.dhtValid ? state.sensors.tempC
                                             : (state.weather.valid ? state.weather.tempC : 0.0f);
  const float rhPct = state.sensors.dhtValid ? state.sensors.rhPct
                                             : (state.weather.valid ? state.weather.rhPct : 0.0f);
  const float confPct = state.ai.confidence * 100.0f;

  auto paceBurst = [this]() {
#if defined(ESP32)
    if (!cacheValid_) {
      vTaskDelay(pdMS_TO_TICKS(70));
    }
#endif
  };

  if (!cacheValid_ || floatChanged(tempC, cached_.sensors.tempC, 0.05f)) {
    Blynk.virtualWrite(V1, tempC);
    paceBurst();
  }
  if (!cacheValid_ || floatChanged(rhPct, cached_.sensors.rhPct, 0.1f)) {
    Blynk.virtualWrite(V2, rhPct);
    paceBurst();
  }
  if (!cacheValid_ || floatChanged(state.sensors.ldrNorm, cached_.sensors.ldrNorm, 0.01f)) {
    Blynk.virtualWrite(V3, state.sensors.ldrNorm);
    paceBurst();
  }
  if (!cacheValid_ || floatChanged(state.sensors.rainNorm, cached_.sensors.rainNorm, 0.01f)) {
    Blynk.virtualWrite(V4, state.sensors.rainNorm);
    paceBurst();
  }
  if (!cacheValid_ || floatChanged(state.sensors.dryingIndex, cached_.sensors.dryingIndex, 0.5f)) {
    Blynk.virtualWrite(V5, state.sensors.dryingIndex);
    paceBurst();
  }
  if (!cacheValid_ || state.ai.committedClass != cached_.ai.committedClass) {
    Blynk.virtualWrite(V6, state.ai.committedClass);
    paceBurst();
  }
  if (!cacheValid_ || floatChanged(confPct, cached_.ai.confidence * 100.0f, 0.5f)) {
    Blynk.virtualWrite(V7, confPct);
    paceBurst();
  }
  if (!cacheValid_ || strcmp(positionText(state), positionText(cached_)) != 0) {
    Blynk.virtualWrite(V8, positionText(state));
    paceBurst();
  }
  if (!cacheValid_ || refreshOverride_ || overrideCode(state) != overrideCode(cached_)) {
    Blynk.virtualWrite(V9, overrideCode(state));
    paceBurst();
  }
  char apiText[64];
  formatApiText(state, apiText, sizeof(apiText));
  if (!cacheValid_ || strcmp(apiText, lastApiText_) != 0) {
    Blynk.virtualWrite(V10, apiText);
    snprintf(lastApiText_, sizeof(lastApiText_), "%s", apiText);
  }

  // Rate-limited alert log on proactive/emergency transitions (at most once per 5 min)
  if ((state.ai.committedClass == 1 || state.ai.committedClass == 2) &&
      state.ai.committedClass != lastAlertClass_ &&
      (lastAlertClass_ == -1 || static_cast<uint32_t>(now - lastAlertMs_) >= 300000U)) {
    lastAlertClass_ = state.ai.committedClass;
    lastAlertMs_ = now;
    Serial.printf("[ALERT] Class=%d (%s) conf=%.0f%%\n",
                  state.ai.committedClass, aiClassLabel(state.ai.committedClass), confPct);
  } else if (state.ai.committedClass == 0) {
    lastAlertClass_ = 0;
  }

  cached_ = state;
  cached_.sensors.tempC = tempC;
  cached_.sensors.rhPct = rhPct;
  cacheValid_ = true;
  refreshOverride_ = false;
  hasPublished_ = true;
  lastPublish_ = now;
}

}  // namespace dryguard

BLYNK_CONNECTED() { if (gateway) gateway->onConnected(); }
BLYNK_WRITE(V9) { if (gateway) gateway->receiveOverride(param.asInt()); }
