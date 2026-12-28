#pragma once

#include "../core/Types.h"

namespace dryguard {
namespace config {

// Actual physical DryGuard ESP32 pinout (locked by user)
constexpr uint8_t kMotorIn1 = 13;
constexpr uint8_t kMotorIn2 = 12;
constexpr uint8_t kMotorIn3 = 14;
constexpr uint8_t kMotorIn4 = 27;
constexpr uint8_t kRainPin = 34;   // ADC1 (Wi-Fi safe, inverted)
constexpr uint8_t kLightPin = 35;  // ADC1 (Wi-Fi safe, inverted)
constexpr uint8_t kI2cSdaPin = 22;  // AHT25 SDA (I2C, 3V3, Wi-Fi safe)
constexpr uint8_t kI2cSclPin = 23;  // AHT25 SCL (I2C, 3V3, Wi-Fi safe)
constexpr uint8_t kAht25Addr = 0x38;

// Location: Dayeuhkolot / Telkom University, Kab. Bandung
constexpr const char* kLocationLat = "-6.9733";
constexpr const char* kLocationLon = "107.6303";
constexpr const char* kBmkgAdm4 = "32.04.12.2002";
constexpr const char* kWeatherUserAgent = "DryGuard-EdgeAI-TelkomU/1.0 (github.com/sar1p/AI-TE-103)";

// Positions, legacy ADC thresholds, speed, and acceleration
constexpr Settings kSettings = {0, 4000, 2800, 3400, 100};
constexpr float kMotorMaxSpeed = 1000.0f;
constexpr float kMotorAcceleration = 1000.0f;

// ADC linear calibration values (inverted polarity; measured 20x on COM3, 2026-12-27)
constexpr int kRainAdcDry = 4095;    // mean=4095.0 std=0.00 min=4095 max=4095
constexpr int kRainAdcWet = 1909;    // mean=1909.0 std=3.54 min=1904 max=1917
constexpr int kLdrAdcDark = 3766;    // mean=3766.2 std=9.23 min=3729 max=3775
constexpr int kLdrAdcBright = 2154;  // mean=2153.9 std=11.01 min=2143 max=2176
constexpr float kAhtTempOffsetC = -2.1f;  // PCB/ESP32 self-heating compensation (~29.1C -> ~27.0C)
constexpr float kAhtRhOffsetPct = -10.0f;  // RH offset aligned to 3-API Dayeuhkolot consensus (91.3% -> ~81.3%)
constexpr float kRainDeadband = 0.05f;      // Dry-zone noise clamp -> 0.0
constexpr float kRainOverrideNorm = 0.35f;  // Immediate emergency retract override

// Timing & RTOS intervals
constexpr uint32_t kSensorIntervalMs = 200;
constexpr uint32_t kAhtPollIntervalMs = 2000;
constexpr uint32_t kAhtStaleTimeoutMs = 60000;
constexpr uint32_t kTrendSampleIntervalMs = 30000;
constexpr size_t kTrendWindowSamples = 20;  // 20 x 30 s = 10 minutes (~240 B RAM)
constexpr uint8_t kAiHysteresisCount = 3;   // Non-emergency class stability count
constexpr uint32_t kDashboardIntervalMs = 1000;
constexpr uint32_t kWifiRetryMs = 10000;
constexpr uint32_t kBlynkRetryMs = 5000;
constexpr uint32_t kBlynkConnectTimeoutMs = 250;
constexpr uint32_t kWeatherPollIntervalMs = 900000;   // 15 minutes (respects MET Norway Expires)
constexpr uint32_t kWeatherStaleMs = 2700000;         // 45 minutes -> fall back to Local-Only AI
constexpr uint32_t kWeatherRetryBackoffMs = 60000;    // 60 s retry if 0/3 succeeded
constexpr uint32_t kCheckpointIntervalMs = 5000;
constexpr int32_t kCheckpointStepDelta = 50;
constexpr uint32_t kButtonDebounceMs = 300;
constexpr uint32_t kDiagnosticsIntervalMs = 60000;
constexpr uint32_t kMotorStackSize = 4096;
constexpr uint32_t kApplicationStackSize = 12288;
constexpr uint32_t kWeatherStackSize = 14336;

static_assert(kSettings.insidePosition < kSettings.outsidePosition,
              "Motor travel must have a positive range");
static_assert(kSettings.hysteresis >= 0, "Hysteresis cannot be negative");
static_assert(kRainAdcDry > kRainAdcWet, "Inverted rain sensor expects dry ADC > wet ADC");
static_assert(kLdrAdcDark > kLdrAdcBright, "Inverted LDR expects dark ADC > bright ADC");

}  // namespace config
}  // namespace dryguard
