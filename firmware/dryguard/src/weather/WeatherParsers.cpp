#include "WeatherParsers.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace dryguard {
namespace weather {
namespace {

float clamp01(float v) {
  if (v < 0.0f) return 0.0f;
  if (v > 1.0f) return 1.0f;
  return v;
}

bool containsInsensitive(const char* haystack, const char* needle) {
  if (!haystack || !needle || !needle[0]) return false;
  const size_t nlen = strlen(needle);
  for (const char* p = haystack; *p != '\0'; ++p) {
    size_t i = 0;
    while (i < nlen && p[i] != '\0' &&
           tolower(static_cast<unsigned char>(p[i])) ==
               tolower(static_cast<unsigned char>(needle[i]))) {
      ++i;
    }
    if (i == nlen) return true;
  }
  return false;
}

const char* findBounded(const char* start, const char* end, const char* key) {
  if (!start || !end || start >= end) return nullptr;
  const size_t klen = strlen(key);
  if (static_cast<size_t>(end - start) < klen) return nullptr;
  const char* limit = end - klen + 1;
  for (const char* p = start; p < limit; ++p) {
    if (memcmp(p, key, klen) == 0) return p + klen;
  }
  return nullptr;
}

bool parseFloatAfterKey(const char* start, const char* end, const char* key, float& valueOut) {
  const char* p = findBounded(start, end, key);
  if (!p) return false;
  while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ':')) ++p;
  if (p >= end) return false;
  char numBuf[32];
  size_t i = 0;
  while (p + i < end && i < sizeof(numBuf) - 1) {
    const char c = p[i];
    if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E') {
      numBuf[i++] = c;
    } else {
      break;
    }
  }
  if (i == 0) return false;
  numBuf[i] = '\0';
  char* parsedEnd = nullptr;
  const float val = strtof(numBuf, &parsedEnd);
  if (parsedEnd == numBuf) return false;
  valueOut = val;
  return true;
}

bool parseStringAfterKey(const char* start, const char* end, const char* key,
                         char* out, size_t outSize) {
  if (!out || outSize == 0) return false;
  out[0] = '\0';
  const char* p = findBounded(start, end, key);
  if (!p) return false;
  while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ':')) ++p;
  if (p >= end || *p != '"') return false;
  ++p;
  size_t i = 0;
  while (p < end && *p != '"' && i < outSize - 1) {
    out[i++] = *p++;
  }
  out[i] = '\0';
  return i > 0;
}

size_t parseFloatArrayAfterKey(const char* start, const char* end, const char* key,
                               float* values, size_t maxValues) {
  const char* p = findBounded(start, end, key);
  if (!p) return 0;
  while (p < end && *p != '[') ++p;
  if (p >= end) return 0;
  ++p;
  size_t count = 0;
  while (p < end && *p != ']' && count < maxValues) {
    while (p < end && (*p == ' ' || *p == ',' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    if (p >= end || *p == ']') break;
    char numBuf[32];
    size_t i = 0;
    while (p + i < end && i < sizeof(numBuf) - 1) {
      const char c = p[i];
      if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E') {
        numBuf[i++] = c;
      } else {
        break;
      }
    }
    if (i > 0) {
      numBuf[i] = '\0';
      values[count++] = strtof(numBuf, nullptr);
      p += i;
    } else {
      // Skip non-numeric token (e.g. null)
      while (p < end && *p != ',' && *p != ']') ++p;
    }
  }
  return count;
}

void copyTruncated(char* dst, size_t dstSize, const char* src) {
  if (!dst || dstSize == 0) return;
  if (!src) {
    dst[0] = '\0';
    return;
  }
  size_t i = 0;
  while (i < dstSize - 1 && src[i] != '\0') {
    dst[i] = src[i];
    ++i;
  }
  dst[i] = '\0';
}

}  // namespace

float mapBmkgRainRisk(int weatherCode, const char* weatherDesc) {
  // Verified live BMKG Publik API v2: 61 = 'Hujan Ringan'
  if (weatherCode == 65 || weatherCode == 80 || weatherCode == 95 || weatherCode == 97) return 1.0f;
  if (weatherCode == 63) return 0.85f;
  if (weatherCode == 60 || weatherCode == 61) return 0.65f;
  if (weatherCode == 5 || weatherCode == 10 || weatherCode == 45) return 0.25f;
  if (weatherCode == 3 || weatherCode == 4) return 0.20f;
  if (weatherCode >= 0 && weatherCode <= 2) return 0.05f;

  if (containsInsensitive(weatherDesc, "petir") || containsInsensitive(weatherDesc, "lebat")) {
    return 1.0f;
  }
  if (containsInsensitive(weatherDesc, "sedang") && containsInsensitive(weatherDesc, "hujan")) {
    return 0.85f;
  }
  if (containsInsensitive(weatherDesc, "hujan") || containsInsensitive(weatherDesc, "gerimis")) {
    return 0.65f;
  }
  if (containsInsensitive(weatherDesc, "kabut") || containsInsensitive(weatherDesc, "kabur")) {
    return 0.25f;
  }
  if (containsInsensitive(weatherDesc, "berawan")) return 0.20f;
  return 0.05f;
}

float mapMetSymbolRainRisk(const char* symbolCode) {
  if (containsInsensitive(symbolCode, "heavyrain") ||
      containsInsensitive(symbolCode, "thunder")) {
    return 1.0f;
  }
  if (containsInsensitive(symbolCode, "rainshowers") ||
      (containsInsensitive(symbolCode, "rain") && !containsInsensitive(symbolCode, "light"))) {
    return 0.80f;
  }
  if (containsInsensitive(symbolCode, "lightrain") ||
      containsInsensitive(symbolCode, "drizzle") ||
      containsInsensitive(symbolCode, "sleet")) {
    return 0.60f;
  }
  if (containsInsensitive(symbolCode, "fog")) return 0.25f;
  if (containsInsensitive(symbolCode, "cloudy") && !containsInsensitive(symbolCode, "partly")) {
    return 0.20f;
  }
  return 0.05f;
}

bool parseBmkgChunk(const char* buf, size_t len, WeatherApiResult& out) {
  out = {};
  if (!buf || len == 0) return false;
  const char* end = buf + len;
  const char* cuaca = findBounded(buf, end, "\"cuaca\"");
  if (!cuaca) return false;

  const char* slot0 = findBounded(cuaca, end, "\"datetime\"");
  if (!slot0) return false;
  // Find optional slot 1 (next 3-hour forecast)
  const char* slot1 = findBounded(slot0, end, "\"datetime\"");
  const char* slot0End = slot1 ? slot1 : end;

  float t0 = 0.0f, tcc0 = 0.0f, w0 = -1.0f, hu0 = 0.0f;
  const bool gotT0 = parseFloatAfterKey(slot0, slot0End, "\"t\"", t0);
  const bool gotHu0 = parseFloatAfterKey(slot0, slot0End, "\"hu\"", hu0);
  const bool gotTcc0 = parseFloatAfterKey(slot0, slot0End, "\"tcc\"", tcc0);
  const bool gotW0 = parseFloatAfterKey(slot0, slot0End, "\"weather\"", w0);
  char desc0[24];
  parseStringAfterKey(slot0, slot0End, "\"weather_desc\"", desc0, sizeof(desc0));

  if (!gotT0 && !gotHu0 && !gotW0) return false;

  float r0 = mapBmkgRainRisk(gotW0 ? static_cast<int>(w0) : -1, desc0);
  float cloudAvg = gotTcc0 ? tcc0 : 0.0f;

  if (slot1) {
    float tcc1 = tcc0, w1 = -1.0f;
    char desc1[24];
    const bool gotTcc1 = parseFloatAfterKey(slot1, end, "\"tcc\"", tcc1);
    const bool gotW1 = parseFloatAfterKey(slot1, end, "\"weather\"", w1);
    parseStringAfterKey(slot1, end, "\"weather_desc\"", desc1, sizeof(desc1));
    if (gotW1 || desc1[0] != '\0') {
      const float r1 = mapBmkgRainRisk(gotW1 ? static_cast<int>(w1) : -1, desc1);
      if (r1 > r0) r0 = r1;
    }
    if (gotTcc1) cloudAvg = (cloudAvg + tcc1) * 0.5f;
  }

  out.ok = true;
  out.tempC = t0;
  out.rhPct = hu0;
  out.weatherCode = gotW0 ? static_cast<int>(w0) : -1;
  out.rainRisk = clamp01(r0);
  out.cloudNorm = clamp01(cloudAvg / 100.0f);
  copyTruncated(out.desc, sizeof(out.desc), desc0[0] ? desc0 : "OK");
  return true;
}

bool parseOpenMeteoJson(const char* buf, size_t len, WeatherApiResult& out) {
  out = {};
  if (!buf || len == 0) return false;
  const char* end = buf + len;
  const char* cur = findBounded(buf, end, "\"current\"");
  const char* hr = findBounded(buf, end, "\"hourly\"");
  if (!cur || !hr) return false;

  float t = 0.0f, rh = 0.0f, ccCur = 0.0f;
  if (!parseFloatAfterKey(cur, hr, "\"temperature_2m\"", t)) return false;
  parseFloatAfterKey(cur, hr, "\"relative_humidity_2m\"", rh);
  parseFloatAfterKey(cur, hr, "\"cloud_cover\"", ccCur);

  float pp[3] = {0.0f, 0.0f, 0.0f};
  float rain[3] = {0.0f, 0.0f, 0.0f};
  float cc[3] = {ccCur, ccCur, ccCur};
  const size_t nPp = parseFloatArrayAfterKey(hr, end, "\"precipitation_probability\"", pp, 3);
  const size_t nRain = parseFloatArrayAfterKey(hr, end, "\"rain\"", rain, 3);
  const size_t nCc = parseFloatArrayAfterKey(hr, end, "\"cloud_cover\"", cc, 3);

  float ppNext = 0.0f;
  if (nPp >= 3) ppNext = pp[1] > pp[2] ? pp[1] : pp[2];
  else if (nPp == 2) ppNext = pp[1];
  else if (nPp == 1) ppNext = pp[0];

  float rainNext = 0.0f;
  if (nRain >= 3) rainNext = rain[1] > rain[2] ? rain[1] : rain[2];
  else if (nRain == 2) rainNext = rain[1];
  else if (nRain == 1) rainNext = rain[0];

  const float rFromMm = 1.0f - expf(-rainNext / 1.5f);
  const float rFromPp = ppNext / 100.0f;
  const float rainRisk = clamp01(rFromPp > rFromMm ? rFromPp : rFromMm);

  float cloudAvg = ccCur;
  if (nCc >= 2) cloudAvg = (cc[0] + cc[1]) * 0.5f;
  else if (nCc == 1) cloudAvg = cc[0];

  out.ok = true;
  out.tempC = t;
  out.rhPct = rh;
  out.rainRisk = rainRisk;
  out.cloudNorm = clamp01(cloudAvg / 100.0f);
  copyTruncated(out.desc, sizeof(out.desc), "Open-Meteo");
  return true;
}

bool parseMetNoChunk(const char* buf, size_t len, WeatherApiResult& out) {
  out = {};
  if (!buf || len == 0) return false;
  const char* end = buf + len;
  const char* ts = findBounded(buf, end, "\"timeseries\"");
  if (!ts) return false;
  const char* inst = findBounded(ts, end, "\"instant\"");
  if (!inst) return false;
  // Bound entry 0 before entry 1 if present
  const char* nextEntry = findBounded(inst, end, "{\"time\":");
  const char* entryEnd = nextEntry ? nextEntry : end;

  float t = 0.0f, rh = 0.0f, cloud = 0.0f;
  if (!parseFloatAfterKey(inst, entryEnd, "\"air_temperature\"", t)) return false;
  parseFloatAfterKey(inst, entryEnd, "\"relative_humidity\"", rh);
  parseFloatAfterKey(inst, entryEnd, "\"cloud_area_fraction\"", cloud);

  float p1 = 0.0f, p6 = 0.0f;
  char sym[24];
  sym[0] = '\0';
  const char* n1 = findBounded(inst, entryEnd, "\"next_1_hours\"");
  if (n1) {
    parseStringAfterKey(n1, entryEnd, "\"symbol_code\"", sym, sizeof(sym));
    parseFloatAfterKey(n1, entryEnd, "\"precipitation_amount\"", p1);
  }
  const char* n6 = findBounded(inst, entryEnd, "\"next_6_hours\"");
  if (n6) {
    parseFloatAfterKey(n6, entryEnd, "\"precipitation_amount\"", p6);
  }

  const float r1 = 1.0f - expf(-p1 / 1.0f);
  const float r6 = 0.7f * (1.0f - expf(-p6 / 3.0f));
  const float rSym = mapMetSymbolRainRisk(sym);
  float risk = r1 > r6 ? r1 : r6;
  if (rSym > risk) risk = rSym;

  out.ok = true;
  out.tempC = t;
  out.rhPct = rh;
  out.rainRisk = clamp01(risk);
  out.cloudNorm = clamp01(cloud / 100.0f);
  copyTruncated(out.desc, sizeof(out.desc), sym[0] ? sym : "MET");
  return true;
}

WeatherConsensusSnapshot combineWeatherConsensus(const WeatherApiResult& bmkg,
                                                 const WeatherApiResult& openMeteo,
                                                 const WeatherApiResult& metNo,
                                                 uint32_t nowMs) {
  WeatherConsensusSnapshot snap = {};
  float sumRisk = 0.0f;
  float sumCloud = 0.0f;
  float sumTemp = 0.0f;
  float sumRh = 0.0f;
  uint8_t count = 0;

  if (bmkg.ok) {
    snap.bmkgOk = true;
    sumRisk += bmkg.rainRisk;
    sumCloud += bmkg.cloudNorm;
    sumTemp += bmkg.tempC;
    sumRh += bmkg.rhPct;
    copyTruncated(snap.bmkgDesc, sizeof(snap.bmkgDesc), bmkg.desc);
    ++count;
  }
  if (openMeteo.ok) {
    snap.openMeteoOk = true;
    sumRisk += openMeteo.rainRisk;
    sumCloud += openMeteo.cloudNorm;
    sumTemp += openMeteo.tempC;
    sumRh += openMeteo.rhPct;
    ++count;
  }
  if (metNo.ok) {
    snap.metNoOk = true;
    sumRisk += metNo.rainRisk;
    sumCloud += metNo.cloudNorm;
    sumTemp += metNo.tempC;
    sumRh += metNo.rhPct;
    ++count;
  }

  snap.apiOkCount = count;
  snap.valid = count > 0;
  snap.updatedAtMs = nowMs;
  if (count > 0) {
    const float inv = 1.0f / static_cast<float>(count);
    snap.rainRisk = clamp01(sumRisk * inv);
    snap.cloudNorm = clamp01(sumCloud * inv);
    snap.tempC = sumTemp * inv;
    snap.rhPct = sumRh * inv;
  }
  return snap;
}

}  // namespace weather
}  // namespace dryguard
