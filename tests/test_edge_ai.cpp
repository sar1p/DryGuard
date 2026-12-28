#include <cmath>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "ai/EdgeAiEngine.h"
#include "ai/model_edge_ai.h"
#include "sensors/Aht25Protocol.h"

using namespace dryguard;

namespace {
void require(bool ok, const char* msg) {
  if (!ok) throw std::runtime_error(msg);
}

void testAllEightParityVectors() {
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

  for (const auto& v : localVecs) {
    float conf = 0.0f;
    const int got = predict_clothesline_with_conf(v.f, &conf);
    require(got == v.cls, "local parity class mismatch");
    require(std::fabs(conf - v.conf) < 0.001f, "local parity confidence mismatch");
  }
  for (const auto& v : hybridVecs) {
    float conf = 0.0f;
    const int got = predict_clothesline_hybrid(v.f, &conf);
    require(got == v.cls, "hybrid parity class mismatch");
    require(std::fabs(conf - v.conf) < 0.001f, "hybrid parity confidence mismatch");
    const int gotAuto = predict_clothesline_auto(v.f, 2, &conf);
    require(gotAuto == v.cls, "auto dispatch online must use hybrid");
  }
  // Offline auto dispatch falls back to local
  float conf = 0.0f;
  const int offCls = predict_clothesline_auto(hybridVecs[0].f, 0, &conf);
  const int locCls = predict_clothesline_with_conf(hybridVecs[0].f, nullptr);
  require(offCls == locCls, "auto dispatch offline must use local");
}

void testNormalizationAndDeadband() {
  require(EdgeAiEngine::normalizeRainAdc(config::kRainAdcDry) == 0.0f, "dry ADC = 0.0");
  // Slight noise below 0.05 deadband must clamp to 0.0
  require(EdgeAiEngine::normalizeRainAdc(config::kRainAdcDry - 50) == 0.0f, "dry-zone noise clamped");
  require(EdgeAiEngine::normalizeRainAdc(config::kRainAdcWet) == 1.0f, "wet ADC = 1.0");
  require(EdgeAiEngine::normalizeLdrAdc(config::kLdrAdcDark) == 0.0f, "dark ADC = 0.0");
  require(EdgeAiEngine::normalizeLdrAdc(config::kLdrAdcBright) == 1.0f, "bright ADC = 1.0");
}

void testHysteresisAndSafetyOverride() {
  EdgeAiEngine ai;
  WeatherConsensusSnapshot w{};
  w.valid = true;
  w.apiOkCount = 3;
  w.rainRisk = 0.04f;
  w.cloudNorm = 0.14f;
  w.updatedAtMs = 1000;

  // Sunny dry reading -> class 0 requires N=3 consecutive evaluations
  SensorReadings sunny{4095, 600, false, false, true, 29.0f, 55.0f, true, 0.90f, 0.0f, 10.0f, 78.0f};
  AiDecision d1 = ai.evaluate(sunny, w, 1000);
  require(d1.rawClass == 0 && d1.committedClass == 3 && d1.hysteresisCount == 1, "hyst 1/3");
  AiDecision d2 = ai.evaluate(sunny, w, 1200);
  require(d2.committedClass == 3 && d2.hysteresisCount == 2, "hyst 2/3");
  AiDecision d3 = ai.evaluate(sunny, w, 1400);
  require(d3.committedClass == 0 && d3.usedHybrid, "hyst 3/3 commits sunny hybrid");

  // Emergency rain override >= 0.35 bypasses hysteresis immediately
  SensorReadings wet = sunny;
  wet.rainNorm = 0.40f;
  AiDecision dWet = ai.evaluate(wet, w, 1600);
  require(dWet.committedClass == 2 && dWet.safetyOverride, "override immediate");
}

void testOfflineFallbackWhenWeatherStale() {
  EdgeAiEngine ai;
  WeatherConsensusSnapshot stale{};
  stale.valid = true;
  stale.apiOkCount = 3;
  stale.rainRisk = 0.95f;
  stale.updatedAtMs = 0;

  SensorReadings sunny{4095, 600, false, false, true, 29.0f, 44.0f, true, 0.90f, 0.0f, 13.0f, 80.0f};
  const uint32_t lateMs = config::kWeatherStaleMs + 1000;
  AiDecision d = ai.evaluate(sunny, stale, lateMs);
  require(!d.usedHybrid, "stale weather must fall back to local-only tree");
}

void testRingBuffer10MinTrend() {
  EdgeAiEngine ai;
  ai.recordTrendSample(25.0f, 70.0f, 0.50f, 0);
  ai.recordTrendSample(26.0f, 65.0f, 0.70f, 10000);  // ignored (< 30s)
  require(ai.trendCount() == 1, "30s spacing enforced");
  ai.recordTrendSample(27.0f, 60.0f, 0.80f, 30000);
  require(ai.trendCount() == 2, "second sample recorded");
  require(std::fabs(ai.deltaTemp10m() - 2.0f) < 0.01f, "delta T");
  require(std::fabs(ai.deltaRh10m() + 10.0f) < 0.01f, "delta RH");
  require(std::fabs(ai.deltaLdr10m() - 0.30f) < 0.01f, "delta LDR");
}

void testAht25ValidFrameDecodes() {
  // Encode RH=60.0% (raw = 0x99999) and Temp=25.0C (raw = 0x60000) with CRC-8.
  uint8_t frame[7] = {0x18, 0x99, 0x99, 0x96, 0x00, 0x00, 0x00};
  frame[6] = aht25Crc8(frame, 6);
  float tempC = 0.0f, rhPct = 0.0f;
  const bool ok = decodeAht25Frame(frame, tempC, rhPct, true);
  require(ok, "valid AHT25 frame must decode");
  require(std::fabs(rhPct - 60.0f) < 0.05f, "RH=60.0%");
  require(std::fabs(tempC - 25.0f) < 0.05f, "T=25.0C");
}

void testAht25CorruptCrcRejected() {
  uint8_t frame[7] = {0x18, 0x99, 0x99, 0x96, 0x00, 0x00, 0x00};
  frame[6] = static_cast<uint8_t>(aht25Crc8(frame, 6) ^ 0xFFu);
  float tempC = 0.0f, rhPct = 0.0f;
  require(!decodeAht25Frame(frame, tempC, rhPct, true), "corrupt CRC must be rejected");
}

void testAht25BusyAndNeedsInitFlags() {
  uint8_t frame[7] = {0x98, 0x99, 0x99, 0x96, 0x00, 0x00, 0x00};
  frame[6] = aht25Crc8(frame, 6);
  float tempC = 0.0f, rhPct = 0.0f;
  require(aht25IsBusy(frame[0]), "bit 7 is busy");
  require(!decodeAht25Frame(frame, tempC, rhPct, true), "busy frame must be rejected");
  require(aht25NeedsInit(0x00), "status 0x00 needs init");
  require(!aht25NeedsInit(0x18), "status 0x18 is calibrated");
}
}  // namespace

int main() {
  const std::vector<std::pair<std::string, std::function<void()> > > tests = {
    {"all 8 parity vectors (V0..V3 + H0..H3) match Python", testAllEightParityVectors},
    {"inverted ADC normalization & 0.05 rain deadband", testNormalizationAndDeadband},
    {"hysteresis N=3 and immediate 0.35 safety override", testHysteresisAndSafetyOverride},
    {"stale weather automatically falls back to local AI", testOfflineFallbackWhenWeatherStale},
    {"10-minute ring buffer delta calculation", testRingBuffer10MinTrend},
    {"AHT25 valid frame with CRC-8 decodes 25.0C / 60.0%", testAht25ValidFrameDecodes},
    {"AHT25 corrupt CRC-8 frame rejected", testAht25CorruptCrcRejected},
    {"AHT25 busy flag and init status bits handled", testAht25BusyAndNeedsInitFlags}
  };
  unsigned failures = 0;
  for (const auto& t : tests) {
    try { t.second(); std::cout << "PASS " << t.first << '\n'; }
    catch (const std::exception& e) { ++failures; std::cerr << "FAIL " << t.first << ": " << e.what() << '\n'; }
  }
  std::cout << tests.size() - failures << '/' << tests.size() << " Edge AI tests passed\n";
  return failures == 0 ? 0 : 1;
}
