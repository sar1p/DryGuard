#include "SensorService.h"

#include <Arduino.h>
#include <Wire.h>
#include <algorithm>
#include <math.h>

#include "Aht25Protocol.h"
#include "../ai/EdgeAiEngine.h"
#include "../ai/model_edge_ai.h"
#include "../config/HardwareConfig.h"

namespace dryguard {
namespace {

bool checkI2cPinsIdleHigh(uint8_t sda, uint8_t scl, int& sdaLvl, int& sclLvl) {
  pinMode(sda, INPUT_PULLUP);
  pinMode(scl, INPUT_PULLUP);
  delayMicroseconds(100);
  sdaLvl = digitalRead(sda);
  sclLvl = digitalRead(scl);
  return sdaLvl == HIGH && sclLvl == HIGH;
}

void logI2cIdleLevels(const char* tag) {
  const uint8_t checkPins[] = {4, 16, 17, 18, 19, 21, 22, 23};
  Serial.print(tag);
  for (uint8_t pin : checkPins) {
    pinMode(pin, INPUT_PULLUP);
    delayMicroseconds(100);
    Serial.printf(" GPIO%u=%d", static_cast<unsigned>(pin), digitalRead(pin));
  }
  Serial.println();
  Serial.flush();
}

bool readAht25Status(uint8_t addr, uint8_t& statusOut) {
  const uint8_t got = Wire.requestFrom(addr, static_cast<uint8_t>(1));
  if (got != 1 || !Wire.available()) return false;
  statusOut = static_cast<uint8_t>(Wire.read());
  return true;
}

void aht25SoftReset(uint8_t addr) {
  Wire.beginTransmission(addr);
  Wire.write(0xBA);
  Wire.endTransmission();
  delay(25);
}

void aht25ResetRegister(uint8_t addr, uint8_t reg) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  Wire.write(0x00);
  Wire.write(0x00);
  if (Wire.endTransmission() != 0) return;

  delay(5);
  uint8_t buf[3] = {};
  if (Wire.requestFrom(addr, static_cast<uint8_t>(3)) != 3) return;
  for (int i = 0; i < 3; ++i) buf[i] = static_cast<uint8_t>(Wire.read());

  delay(10);
  Wire.beginTransmission(addr);
  Wire.write(static_cast<uint8_t>(0xB0u | reg));
  Wire.write(buf[1]);
  Wire.write(buf[2]);
  Wire.endTransmission();
}

}  // namespace

SensorService::SensorService() : policy_(config::kSettings) {}

void SensorService::begin() {
  pinMode(config::kRainPin, INPUT);
  pinMode(config::kLightPin, INPUT);
  analogReadResolution(12);
  analogSetPinAttenuation(config::kRainPin, ADC_11db);
  analogSetPinAttenuation(config::kLightPin, ADC_11db);

  logI2cIdleLevels("[S_INIT] idle:");
  int sdaLvl = LOW;
  int sclLvl = LOW;
  if (!checkI2cPinsIdleHigh(config::kI2cSdaPin, config::kI2cSclPin, sdaLvl, sclLvl)) {
    Serial.printf("[S_INIT] I2C line stuck LOW (SDA=GPIO%u:%d SCL=GPIO%u:%d); skipping Wire.begin()\n",
                  static_cast<unsigned>(config::kI2cSdaPin), sdaLvl,
                  static_cast<unsigned>(config::kI2cSclPin), sclLvl);
    Serial.flush();
    i2cBusOk_ = false;
    ahtReady_ = false;
    lastAhtPollMs_ = millis() - config::kAhtPollIntervalMs;
    return;
  }

  Serial.println("[S_INIT] wire_begin");
  Serial.flush();
  Wire.begin(config::kI2cSdaPin, config::kI2cSclPin, 100000);
  Wire.setTimeOut(50);
  delay(100);
  i2cBusOk_ = true;

  aht25SoftReset(config::kAht25Addr);
  const bool ready = ensureAht25Ready();
  Serial.printf("[S_INIT] aht_ready=%d\n", ready ? 1 : 0);
  Serial.flush();
  if (ready) {
    uint8_t raw[7] = {};
    float t = 0.0f, h = 0.0f;
    const bool rdOk = readAht25(t, h, raw);
    Serial.printf("[S_INIT] aht readOk=%d raw=%02X,%02X,%02X,%02X,%02X,%02X,%02X T=%.2fC RH=%.2f%%\n",
                  rdOk ? 1 : 0, raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], t, h);
    Serial.flush();
  }
  Serial.println("[S_INIT] done");
  Serial.flush();
  lastAhtPollMs_ = millis() - config::kAhtPollIntervalMs;
}

bool SensorService::ensureAht25Ready() {
  uint8_t status = 0;
  if (!readAht25Status(config::kAht25Addr, status)) {
    ahtReady_ = false;
    return false;
  }
  if (aht25NeedsInit(status)) {
    // Official ASAIR AHT25 register calibration sequence.
    aht25ResetRegister(config::kAht25Addr, 0x1B);
    aht25ResetRegister(config::kAht25Addr, 0x1C);
    aht25ResetRegister(config::kAht25Addr, 0x1E);
    delay(10);
    if (!readAht25Status(config::kAht25Addr, status)) {
      ahtReady_ = false;
      return false;
    }
  }
  ahtReady_ = true;
  return true;
}

bool SensorService::readAht25(float& tempC, float& rhPct, uint8_t* rawOut) {
  if (!i2cBusOk_) return false;
  if (!ahtReady_ && !ensureAht25Ready()) return false;

  Wire.beginTransmission(config::kAht25Addr);
  Wire.write(0xAC);
  Wire.write(0x33);
  Wire.write(0x00);
  if (Wire.endTransmission() != 0) {
    ahtReady_ = false;
    return false;
  }

  vTaskDelay(pdMS_TO_TICKS(85));

  uint8_t frame[7] = {};
  uint8_t got = Wire.requestFrom(config::kAht25Addr, static_cast<uint8_t>(7));
  if (got != 7) {
    ahtReady_ = false;
    return false;
  }
  for (int i = 0; i < 7; ++i) frame[i] = static_cast<uint8_t>(Wire.read());

  if (aht25IsBusy(frame[0])) {
    vTaskDelay(pdMS_TO_TICKS(20));
    got = Wire.requestFrom(config::kAht25Addr, static_cast<uint8_t>(7));
    if (got != 7) return false;
    for (int i = 0; i < 7; ++i) frame[i] = static_cast<uint8_t>(Wire.read());
  }

  if (rawOut) {
    for (int i = 0; i < 7; ++i) rawOut[i] = frame[i];
  }
  if (!decodeAht25Frame(frame, tempC, rhPct, true)) return false;
  tempC += config::kAhtTempOffsetC;
  rhPct += config::kAhtRhOffsetPct;
  if (rhPct < 0.0f) rhPct = 0.0f;
  if (rhPct > 100.0f) rhPct = 100.0f;
  return true;
}

int SensorService::medianRead(uint8_t pin) {
  int values[5];
  for (int& value : values) value = analogRead(pin);
  std::sort(values, values + 5);
  return values[2];
}

SensorReadings SensorService::sample(uint32_t nowMs) {
  const int rainRaw = medianRead(config::kRainPin);
  const int lightRaw = medianRead(config::kLightPin);
  SensorReadings reading = policy_.update(rainRaw, lightRaw);

  // Poll AHT25 over I2C every >= 2000 ms (never inside the 200 ms ADC loop).
  if (static_cast<uint32_t>(nowMs - lastAhtPollMs_) >= config::kAhtPollIntervalMs) {
    lastAhtPollMs_ = nowMs;
    float t = 0.0f, h = 0.0f;
    if (readAht25(t, h)) {
      cachedTempC_ = t;
      cachedRhPct_ = h;
      hasValidAht_ = true;
      lastAhtValidMs_ = nowMs;
    }
  }

  const bool ahtFresh =
      hasValidAht_ && static_cast<uint32_t>(nowMs - lastAhtValidMs_) <= config::kAhtStaleTimeoutMs;
  reading.dhtValid = ahtFresh;
  reading.tempC = ahtFresh ? cachedTempC_ : 0.0f;
  reading.rhPct = ahtFresh ? cachedRhPct_ : 0.0f;
  reading.rainNorm = EdgeAiEngine::normalizeRainAdc(rainRaw);
  reading.ldrNorm = EdgeAiEngine::normalizeLdrAdc(lightRaw);
  if (ahtFresh) {
    reading.dewPointSpread = compute_dew_point_spread(reading.tempC, reading.rhPct);
    reading.dryingIndex = compute_drying_index(reading.tempC, reading.rhPct, reading.ldrNorm);
  } else {
    reading.dewPointSpread = 0.0f;
    reading.dryingIndex = 0.0f;
  }
  return reading;
}

bool SensorService::readRawCalibrationSample(int& rainRaw,
                                             int& ldrRaw,
                                             float& tempC,
                                             float& rhPct,
                                             bool& ahtOk) {
  rainRaw = medianRead(config::kRainPin);
  ldrRaw = medianRead(config::kLightPin);
  ahtOk = readAht25(tempC, rhPct);
  if (!ahtOk) {
    tempC = NAN;
    rhPct = NAN;
  }
  return ahtOk;
}

void SensorService::diagI2cAndAht() {
  if (i2cBusOk_) {
    Wire.end();
    i2cBusOk_ = false;
  }
  logI2cIdleLevels("[I2C_IDLE]");

  Serial.printf("[I2C_DIAG] Scanning SDA=GPIO%u SCL=GPIO%u...\n",
                static_cast<unsigned>(config::kI2cSdaPin),
                static_cast<unsigned>(config::kI2cSclPin));
  Serial.flush();

  int found = 0;
  bool foundAht = false;
  int sdaLvl = LOW;
  int sclLvl = LOW;
  if (checkI2cPinsIdleHigh(config::kI2cSdaPin, config::kI2cSclPin, sdaLvl, sclLvl)) {
    Wire.begin(config::kI2cSdaPin, config::kI2cSclPin, 100000);
    Wire.setTimeOut(50);
    delay(5);
    i2cBusOk_ = true;
    for (uint8_t addr = 0x01; addr < 0x7F; ++addr) {
      Wire.beginTransmission(addr);
      const uint8_t err = Wire.endTransmission();
      if (err == 0) {
        Serial.printf("[I2C_FOUND] addr=0x%02X%s\n",
                      static_cast<unsigned>(addr),
                      addr == config::kAht25Addr ? " (AHT25)" : "");
        ++found;
        if (addr == config::kAht25Addr) foundAht = true;
      }
    }
    if (found == 0) {
      Serial.printf("[I2C_DIAG] No devices found on SDA=GPIO%u SCL=GPIO%u; check 3V3 GND\n",
                    static_cast<unsigned>(config::kI2cSdaPin),
                    static_cast<unsigned>(config::kI2cSclPin));
    }
    if (foundAht) {
      uint8_t status = 0;
      const bool stOk = readAht25Status(config::kAht25Addr, status);
      Serial.printf("[AHT25] statusOk=%d status=0x%02X needsInit=%d\n",
                    stOk ? 1 : 0, static_cast<unsigned>(status),
                    stOk ? (aht25NeedsInit(status) ? 1 : 0) : -1);
      uint8_t raw[7] = {};
      float t = 0.0f, h = 0.0f;
      const bool rdOk = readAht25(t, h, raw);
      Serial.printf("[AHT25] readOk=%d raw=%02X,%02X,%02X,%02X,%02X,%02X,%02X T=%.2fC RH=%.2f%%\n",
                    rdOk ? 1 : 0, raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], t, h);
    }
    Wire.end();
    i2cBusOk_ = false;
  } else {
    Serial.printf("[I2C_SKIP] SDA=GPIO%u(%d) SCL=GPIO%u(%d)\n",
                  static_cast<unsigned>(config::kI2cSdaPin), sdaLvl,
                  static_cast<unsigned>(config::kI2cSclPin), sclLvl);
  }

  if (!foundAht) {
    struct PinPair {
      uint8_t sda;
      uint8_t scl;
    };
    const PinPair pairs[] = {
        {4, 23},  {21, 23}, {22, 23}, {16, 23}, {17, 23},
        {18, 23}, {19, 23}, {23, 4},  {23, 21}, {23, 22},
    };
    for (const PinPair& p : pairs) {
      if (p.sda == config::kI2cSdaPin && p.scl == config::kI2cSclPin) continue;
      if (!checkI2cPinsIdleHigh(p.sda, p.scl, sdaLvl, sclLvl)) {
        Serial.printf("[I2C_SKIP] SDA=GPIO%u(%d) SCL=GPIO%u(%d)\n",
                      static_cast<unsigned>(p.sda), sdaLvl,
                      static_cast<unsigned>(p.scl), sclLvl);
        continue;
      }
      Wire.begin(p.sda, p.scl, 100000);
      Wire.setTimeOut(50);
      delay(5);
      i2cBusOk_ = true;
      for (uint8_t addr = 0x01; addr < 0x7F; ++addr) {
        Wire.beginTransmission(addr);
        if (Wire.endTransmission() == 0) {
          Serial.printf("[I2C_PROBE_HIT] SDA=GPIO%u SCL=GPIO%u addr=0x%02X%s\n",
                        static_cast<unsigned>(p.sda), static_cast<unsigned>(p.scl),
                        static_cast<unsigned>(addr),
                        addr == config::kAht25Addr ? " (AHT25)" : "");
          if (addr == config::kAht25Addr) {
            ahtReady_ = false;
            ensureAht25Ready();
            uint8_t raw[7] = {};
            float t = 0.0f, h = 0.0f;
            const bool rdOk = readAht25(t, h, raw);
            Serial.printf("[AHT25_PROBE] readOk=%d raw=%02X,%02X,%02X,%02X,%02X,%02X,%02X T=%.2fC RH=%.2f%%\n",
                          rdOk ? 1 : 0, raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], t, h);
          }
        }
      }
      Wire.end();
      i2cBusOk_ = false;
    }
  }

  // Restore configured I2C bus only when both lines idle HIGH.
  if (checkI2cPinsIdleHigh(config::kI2cSdaPin, config::kI2cSclPin, sdaLvl, sclLvl)) {
    Wire.begin(config::kI2cSdaPin, config::kI2cSclPin, 100000);
    Wire.setTimeOut(50);
    i2cBusOk_ = true;
    ahtReady_ = false;
  } else {
    i2cBusOk_ = false;
    ahtReady_ = false;
  }
  Serial.println("[I2C_DIAG_DONE]");
  Serial.flush();
}

}  // namespace dryguard
