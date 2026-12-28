#pragma once

#include <stddef.h>
#include <stdint.h>

#include "../core/Types.h"

namespace dryguard {
namespace weather {

float mapBmkgRainRisk(int weatherCode, const char* weatherDesc);
float mapMetSymbolRainRisk(const char* symbolCode);

// Bounded low-RAM parsers (<4 KB peak) compatible with truncated early-exit HTTP streams.
bool parseBmkgChunk(const char* buf, size_t len, WeatherApiResult& out);
bool parseOpenMeteoJson(const char* buf, size_t len, WeatherApiResult& out);
bool parseMetNoChunk(const char* buf, size_t len, WeatherApiResult& out);

WeatherConsensusSnapshot combineWeatherConsensus(const WeatherApiResult& bmkg,
                                                 const WeatherApiResult& openMeteo,
                                                 const WeatherApiResult& metNo,
                                                 uint32_t nowMs);

}  // namespace weather
}  // namespace dryguard
