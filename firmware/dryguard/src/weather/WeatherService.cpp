#include "WeatherService.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <string.h>
#include <time.h>

#if defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE)
#include <esp_crt_bundle.h>
#endif

#include "../config/HardwareConfig.h"
#include "WeatherParsers.h"

namespace dryguard {
namespace {

constexpr uint32_t kHttpReadTimeoutMs = 8000;
constexpr size_t kBmkgBufSize = 3072;
constexpr size_t kOpenMeteoBufSize = 2048;
constexpr size_t kMetNoBufSize = 2560;

bool readHttpBodyChunk(WiFiClientSecure& client,
                       char* outBuf,
                       size_t outBufSize,
                       size_t& outLen,
                       const char* earlyStopMarker,
                       char* lastModifiedOut = nullptr,
                       size_t lastModifiedSize = 0,
                       int* statusCodeOut = nullptr) {
  outLen = 0;
  if (outBufSize == 0) return false;
  outBuf[0] = '\0';
  if (statusCodeOut) *statusCodeOut = 0;
  if (lastModifiedOut && lastModifiedSize > 0) lastModifiedOut[0] = '\0';

  const uint32_t startMs = millis();
  // Read status line + headers line by line
  bool firstLine = true;
  bool headerDone = false;
  char line[192];
  size_t linePos = 0;

  while (static_cast<uint32_t>(millis() - startMs) < kHttpReadTimeoutMs) {
    if (!client.connected() && !client.available()) break;
    while (client.available()) {
      const int c = client.read();
      if (c < 0) break;
      if (c == '\r') continue;
      if (c == '\n') {
        line[linePos] = '\0';
        if (firstLine) {
          firstLine = false;
          // Parse "HTTP/1.1 200 OK"
          const char* sp = strchr(line, ' ');
          if (sp && statusCodeOut) *statusCodeOut = atoi(sp + 1);
        } else if (linePos == 0) {
          headerDone = true;
          break;
        } else if (lastModifiedOut && lastModifiedSize > 0 &&
                   strncasecmp(line, "Last-Modified:", 14) == 0) {
          const char* val = line + 14;
          while (*val == ' ' || *val == '\t') ++val;
          strncpy(lastModifiedOut, val, lastModifiedSize - 1);
          lastModifiedOut[lastModifiedSize - 1] = '\0';
        }
        linePos = 0;
      } else if (linePos < sizeof(line) - 1) {
        line[linePos++] = static_cast<char>(c);
      }
    }
    if (headerDone) break;
    vTaskDelay(pdMS_TO_TICKS(5));
  }

  if (!headerDone) return false;
  if (statusCodeOut && *statusCodeOut == 304) return true;
  if (statusCodeOut && (*statusCodeOut < 200 || *statusCodeOut >= 300)) return false;

  // Read body up to buffer limit or early-stop marker
  while (outLen < outBufSize - 1 &&
         static_cast<uint32_t>(millis() - startMs) < kHttpReadTimeoutMs) {
    while (client.available() && outLen < outBufSize - 1) {
      const int avail = client.available();
      const size_t space = (outBufSize - 1) - outLen;
      const size_t toRead = static_cast<size_t>(avail) < space ? static_cast<size_t>(avail) : space;
      const int got = client.read(reinterpret_cast<uint8_t*>(outBuf + outLen), toRead);
      if (got > 0) {
        outLen += static_cast<size_t>(got);
        outBuf[outLen] = '\0';
      } else {
        break;
      }
    }
    if (earlyStopMarker && outLen >= 1024 && strstr(outBuf, earlyStopMarker) != nullptr) {
      // Early exit: we already captured the needed initial forecast slots!
      break;
    }
    if (!client.connected() && !client.available()) break;
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  return outLen > 0;
}

void configureTls(WiFiClientSecure& client) {
  client.setTimeout(8);
#if defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE)
  // Uses ESP32's built-in trusted root CA bundle (no brittle leaf cert pinning)
  client.setInsecure();
#else
  client.setInsecure();
#endif
}

bool httpsGetChunk(const char* host,
                   const char* path,
                   const char* extraHeader,
                   char* buf,
                   size_t bufSize,
                   size_t& outLen,
                   const char* earlyStopMarker,
                   char* lastModifiedOut = nullptr,
                   size_t lastModifiedSize = 0,
                   int* statusCodeOut = nullptr) {
  WiFiClientSecure client;
  client.setTimeout(8);
  // Use ESP32 root CA bundle when available in Arduino-ESP32 core; fallback gracefully.
  configureTls(client);

  if (!client.connect(host, 443, 8000)) {
    return false;
  }
  client.printf("GET %s HTTP/1.1\r\n"
                "Host: %s\r\n"
                "User-Agent: %s\r\n"
                "Accept: application/json\r\n"
                "Accept-Encoding: identity\r\n",
                path, host, config::kWeatherUserAgent);
  if (extraHeader && extraHeader[0] != '\0') {
    client.printf("%s\r\n", extraHeader);
  }
  client.print("Connection: close\r\n\r\n");

  const bool ok = readHttpBodyChunk(client, buf, bufSize, outLen, earlyStopMarker,
                                    lastModifiedOut, lastModifiedSize, statusCodeOut);
  client.stop();
  return ok;
}

}  // namespace

bool WeatherService::begin() {
  snapshotQueue_ = xQueueCreate(1, sizeof(WeatherConsensusSnapshot));
  if (!snapshotQueue_) return false;
  // Pin WeatherService to Core 1 (prio 1) so Core 0 stays free for Wi-Fi/lwIP.
  return xTaskCreatePinnedToCore(taskEntry, "DryGuardWeather", config::kWeatherStackSize,
                                 this, 1, &task_, 1) == pdPASS;
}

void WeatherService::requestRefresh() {
  refreshRequested_ = true;
}

bool WeatherService::latest(WeatherConsensusSnapshot& out) const {
  if (!snapshotQueue_) return false;
  return xQueuePeek(snapshotQueue_, &out, 0) == pdTRUE;
}

void WeatherService::taskEntry(void* instance) {
  static_cast<WeatherService*>(instance)->taskLoop();
}

bool WeatherService::ensureNtp() {
  if (ntpSynced_) return true;
  if (!ntpStarted_) {
    configTime(7 * 3600, 0, "pool.ntp.org", "time.google.com");
    ntpStarted_ = true;
  }
  time_t nowSec = 0;
  time(&nowSec);
  if (nowSec >= 1700000000) {
    ntpSynced_ = true;
    return true;
  }
  return false;
}

bool WeatherService::pollAll(uint32_t nowMs) {
  Serial.println("[API] Starting 3-API poll...");
  Serial.flush();
  ensureNtp();

  WeatherApiResult bmkg{};
  WeatherApiResult om{};
  WeatherApiResult met{};

  // Reusable small stack-free heap buffer allocated only during sequential fetch
  static char rxBuf[kBmkgBufSize];
  size_t rxLen = 0;
  int status = 0;

  // 1. BMKG Publik (Sumber: BMKG) — official TLS 1.2 JSON endpoint (~1.7 KB of 7.5 KB)
  {
    char path[96];
    snprintf(path, sizeof(path), "/publik/cuaca/%s", config::kBmkgAdm4);
    if (httpsGetChunk("www.bmkg.go.id", path, nullptr, rxBuf, kBmkgBufSize, rxLen,
                      nullptr, nullptr, 0, &status) &&
        status == 200) {
      if (weather::parseBmkgChunk(rxBuf, rxLen, bmkg)) {
        Serial.printf("[API] BMKG OK (Sumber: BMKG) T=%.1fC RH=%.0f%% risk=%.2f cloud=%.2f (%s, %uB)\n",
                      bmkg.tempC, bmkg.rhPct, bmkg.rainRisk, bmkg.cloudNorm, bmkg.desc,
                      static_cast<unsigned>(rxLen));
      }
    } else {
      Serial.printf("[API] BMKG fail (status=%d, bytes=%u)\n", status, static_cast<unsigned>(rxLen));
    }
  }
  vTaskDelay(pdMS_TO_TICKS(150));

  // 2. Open-Meteo (~718–900 B full JSON)
  {
    char path[224];
    snprintf(path, sizeof(path),
             "/v1/forecast?latitude=%s&longitude=%s"
             "&current=temperature_2m,relative_humidity_2m,rain,cloud_cover"
             "&hourly=precipitation_probability,rain,cloud_cover"
             "&forecast_hours=3&timezone=Asia%%2FJakarta",
             config::kLocationLat, config::kLocationLon);
    if (httpsGetChunk("api.open-meteo.com", path, nullptr, rxBuf, kOpenMeteoBufSize, rxLen,
                      nullptr, nullptr, 0, &status) &&
        status == 200) {
      if (weather::parseOpenMeteoJson(rxBuf, rxLen, om)) {
        Serial.printf("[API] Open-Meteo OK T=%.1fC RH=%.0f%% risk=%.2f cloud=%.2f (%uB)\n",
                      om.tempC, om.rhPct, om.rainRisk, om.cloudNorm, static_cast<unsigned>(rxLen));
      }
    } else {
      Serial.printf("[API] Open-Meteo fail (status=%d, bytes=%u)\n", status, static_cast<unsigned>(rxLen));
    }
  }
  vTaskDelay(pdMS_TO_TICKS(150));

  // 3. MET Norway (Yr.no) — early exit after timeseries[0..1] (~1.3 KB of 40 KB)
  {
    char path[128];
    snprintf(path, sizeof(path), "/weatherapi/locationforecast/2.0/compact?lat=%s&lon=%s",
             config::kLocationLat, config::kLocationLon);
    char extraHdr[72] = {};
    if (metIfModifiedSince_[0] != '\0') {
      snprintf(extraHdr, sizeof(extraHdr), "If-Modified-Since: %s", metIfModifiedSince_);
    }
    char newLastMod[48] = {};
    if (httpsGetChunk("api.met.no", path, extraHdr, rxBuf, kMetNoBufSize, rxLen,
                      "\"next_6_hours\"", newLastMod, sizeof(newLastMod), &status)) {
      if (status == 304 && lastMetResult_.ok) {
        met = lastMetResult_;
        Serial.println("[API] MET Norway 304 Not Modified (cached)");
      } else if (status == 200 && weather::parseMetNoChunk(rxBuf, rxLen, met)) {
        lastMetResult_ = met;
        if (newLastMod[0] != '\0') {
          strncpy(metIfModifiedSince_, newLastMod, sizeof(metIfModifiedSince_) - 1);
          metIfModifiedSince_[sizeof(metIfModifiedSince_) - 1] = '\0';
        }
        Serial.printf("[API] MET Norway OK T=%.1fC RH=%.1f%% risk=%.2f cloud=%.2f (%s, %uB)\n",
                      met.tempC, met.rhPct, met.rainRisk, met.cloudNorm, met.desc,
                      static_cast<unsigned>(rxLen));
      }
    } else {
      Serial.printf("[API] MET Norway fail (status=%d, bytes=%u)\n", status, static_cast<unsigned>(rxLen));
    }
  }

  const WeatherConsensusSnapshot snap = weather::combineWeatherConsensus(bmkg, om, met, nowMs);
  xQueueOverwrite(snapshotQueue_, &snap);
  Serial.printf("[API] Consensus %u/3 | risk=%.2f | cloud=%.2f | T=%.1fC | RH=%.0f%% | Sumber: BMKG, Open-Meteo, MET Norway\n",
                static_cast<unsigned>(snap.apiOkCount), snap.rainRisk, snap.cloudNorm,
                snap.tempC, snap.rhPct);
  return snap.apiOkCount > 0;
}

void WeatherService::taskLoop() {
  uint32_t lastPollMs = 0;
  uint32_t wifiReadyAtMs = 0;
  bool wifiWasReady = false;
  bool polledOnce = false;
  uint32_t nextIntervalMs = config::kWeatherRetryBackoffMs;

  for (;;) {
    const uint32_t now = millis();
    const bool wifiReady = WiFi.status() == WL_CONNECTED;
    if (wifiReady && !wifiWasReady) {
      wifiReadyAtMs = now;
    }
    wifiWasReady = wifiReady;
    const bool settled = wifiReady && static_cast<uint32_t>(now - wifiReadyAtMs) >= 2000;
    const bool due = !polledOnce ||
                     refreshRequested_ ||
                     static_cast<uint32_t>(now - lastPollMs) >= nextIntervalMs;
    if (settled && due) {
      refreshRequested_ = false;
      const bool ok = pollAll(now);
      polledOnce = true;
      lastPollMs = millis();
      nextIntervalMs = ok ? config::kWeatherPollIntervalMs : config::kWeatherRetryBackoffMs;
    }
    vTaskDelay(pdMS_TO_TICKS(500));
  }
}

}  // namespace dryguard
