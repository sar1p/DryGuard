#include <cmath>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "weather/WeatherParsers.h"

using namespace dryguard;

namespace {
void require(bool ok, const char* msg) {
  if (!ok) throw std::runtime_error(msg);
}

std::string loadFile(const char* path) {
  std::ifstream ifs(path);
  if (!ifs) throw std::runtime_error(std::string("Missing fixture: ") + path);
  std::ostringstream oss;
  oss << ifs.rdbuf();
  return oss.str();
}

void testBmkgFixtureAndCode61() {
  const std::string raw = loadFile("tests/fixtures/fixture_bmkg_chunk.json");
  WeatherApiResult r{};
  require(weather::parseBmkgChunk(raw.c_str(), raw.size(), r), "BMKG fixture must parse");
  require(r.ok, "BMKG ok");
  require(r.tempC > 15.0f && r.tempC < 40.0f, "BMKG temp range");
  require(r.rhPct > 20.0f && r.rhPct <= 100.0f, "BMKG rh range");
  // Verify live BMKG v2 code 61 = Hujan Ringan (0.65), NOT 0.85!
  require(std::fabs(weather::mapBmkgRainRisk(61, "Hujan Ringan") - 0.65f) < 0.01f, "BMKG 61 must map to 0.65");
  require(std::fabs(weather::mapBmkgRainRisk(63, "Hujan Sedang") - 0.85f) < 0.01f, "BMKG 63 must map to 0.85");
  require(std::fabs(weather::mapBmkgRainRisk(95, "Hujan Petir") - 1.0f) < 0.01f, "BMKG 95 must map to 1.0");
  require(std::fabs(weather::mapBmkgRainRisk(-1, "Hujan Ringan") - 0.65f) < 0.01f, "BMKG desc fallback");
}

void testOpenMeteoFixture() {
  const std::string raw = loadFile("tests/fixtures/fixture_open_meteo.json");
  WeatherApiResult r{};
  require(weather::parseOpenMeteoJson(raw.c_str(), raw.size(), r), "Open-Meteo fixture must parse");
  require(r.ok && r.tempC > 15.0f && r.tempC < 40.0f, "Open-Meteo temp");
  require(r.rainRisk >= 0.0f && r.rainRisk <= 1.0f, "Open-Meteo rainRisk bounds");
  require(r.cloudNorm >= 0.0f && r.cloudNorm <= 1.0f, "Open-Meteo cloud bounds");
}

void testMetNoFixtureAndTruncation() {
  const std::string raw = loadFile("tests/fixtures/fixture_met_no_chunk.json");
  WeatherApiResult r{};
  require(weather::parseMetNoChunk(raw.c_str(), raw.size(), r), "MET Norway chunk must parse");
  require(r.ok && r.tempC > 15.0f && r.tempC < 40.0f, "MET Norway temp");
  require(r.rainRisk >= 0.0f && r.rainRisk <= 1.0f, "MET Norway rainRisk");
  // Also test early-exit truncation at 1300 bytes
  const size_t cut = raw.size() > 1300 ? 1300 : raw.size();
  WeatherApiResult rt{};
  require(weather::parseMetNoChunk(raw.c_str(), cut, rt), "MET Norway truncated at 1300B must parse");
}

void testConsensusPartialAndOffline() {
  WeatherApiResult b{true, 0.2f, 0.9f, 23.0f, 90.0f, 3, "Berawan"};
  WeatherApiResult o{true, 0.6f, 1.0f, 24.0f, 88.0f, 0, "Open-Meteo"};
  WeatherApiResult m{true, 0.1f, 0.8f, 22.0f, 92.0f, 0, "cloudy"};

  const WeatherConsensusSnapshot c3 = weather::combineWeatherConsensus(b, o, m, 1000);
  require(c3.valid && c3.apiOkCount == 3 && c3.bmkgOk && c3.openMeteoOk && c3.metNoOk, "3/3 consensus");
  require(std::fabs(c3.rainRisk - 0.3f) < 0.01f, "3/3 rain risk average");

  const WeatherConsensusSnapshot c2 = weather::combineWeatherConsensus(b, o, {}, 2000);
  require(c2.valid && c2.apiOkCount == 2 && !c2.metNoOk, "2/3 partial outage");
  require(std::fabs(c2.rainRisk - 0.4f) < 0.01f, "2/3 rain risk average");

  const WeatherConsensusSnapshot c0 = weather::combineWeatherConsensus({}, {}, {}, 3000);
  require(!c0.valid && c0.apiOkCount == 0, "0/3 offline");
}
}  // namespace

int main() {
  const std::vector<std::pair<std::string, std::function<void()> > > tests = {
    {"BMKG live fixture and code 61=Hujan Ringan", testBmkgFixtureAndCode61},
    {"Open-Meteo live fixture parses cleanly", testOpenMeteoFixture},
    {"MET Norway live fixture and 1300B early truncation", testMetNoFixtureAndTruncation},
    {"3-API consensus handles 3/3, 2/3, and 0/3 offline", testConsensusPartialAndOffline}
  };
  unsigned failures = 0;
  for (const auto& t : tests) {
    try { t.second(); std::cout << "PASS " << t.first << '\n'; }
    catch (const std::exception& e) { ++failures; std::cerr << "FAIL " << t.first << ": " << e.what() << '\n'; }
  }
  std::cout << tests.size() - failures << '/' << tests.size() << " weather parser tests passed\n";
  return failures == 0 ? 0 : 1;
}
