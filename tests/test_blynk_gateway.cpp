#include <cmath>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "Arduino.h"
#include "BlynkSimpleEsp32.h"
#include "WiFi.h"
#include "config/HardwareConfig.h"
#include "core/Controller.h"
#include "iot/BlynkGateway.h"

FakeSerial Serial;
FakeWiFi WiFi;
FakeBlynk Blynk;
namespace fake { uint32_t clockMs = 0; }
uint32_t millis() { return fake::clockMs; }

namespace {
void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}

class ControllerSink : public dryguard::CommandSink {
 public:
  explicit ControllerSink(dryguard::Controller& controller) : calls(0), controller_(controller) {}
  void handleCommand(dryguard::CommandType type, int value) override {
    ++calls;
    const int32_t position = controller_.state().position;
    switch (type) {
      case dryguard::CommandType::Power: controller_.setEnabled(value == 1); break;
      case dryguard::CommandType::Automatic: controller_.setAutomatic(value == 1, position); break;
      case dryguard::CommandType::Manual: controller_.setManual(value == 1, position); break;
      case dryguard::CommandType::Inside: if (value == 1) controller_.moveInside(); break;
      case dryguard::CommandType::Outside: if (value == 1) controller_.moveOutside(); break;
    }
  }
  int calls;
 private:
  dryguard::Controller& controller_;
};

struct Fixture {
  dryguard::Controller controller;
  ControllerSink sink;
  dryguard::BlynkGateway gateway;
  dryguard::WeatherConsensusSnapshot weather{};
  dryguard::AiDecision ai{0, 0, 0.85f, true, false, 3};

  Fixture() : controller(dryguard::config::kSettings), sink(controller) {
    fake::clockMs = 0;
    WiFi.statusValue = WL_CONNECTED;
    WiFi.beginCalls = 0;
    WiFi.disconnectCalls = 0;
    WiFi.lastSsid.clear();
    WiFi.lastPassword.clear();
    Blynk.connectedState = true;
    Blynk.writes.clear();
    weather.apiOkCount = 3;
    weather.bmkgOk = true;
    weather.openMeteoOk = true;
    weather.metNoOk = true;
    weather.valid = true;
    weather.rainRisk = 0.18f;
    weather.cloudNorm = 0.65f;
    weather.tempC = 28.0f;
    weather.rhPct = 65.0f;
    gateway.begin(sink);
    BlynkWidgetConnected();
  }

  dryguard::DashboardState state() const {
    const dryguard::SavedState& control = controller.state();
    dryguard::SensorReadings s = {3500, 1200, false, false, true, 29.0f, 62.0f, true, 0.78f, 0.0f, 7.5f, 72.0f};
    return {control, s, {control.position, control.target, controller.motionRequest().move, 0}, weather, ai};
  }
  void publish(uint32_t now) { gateway.publish(state(), now); }
};

void expectInt(int pin, int expected) {
  bool found = false;
  for (const FakeWrite& w : Blynk.writes) {
    if (w.pin == pin && !w.isText && !w.isFloat) {
      found = true;
      require(w.value == expected, "wrong int value");
    }
  }
  require(found, "expected int write missing");
}

void expectText(int pin, const char* expected) {
  bool found = false;
  for (const FakeWrite& w : Blynk.writes) {
    if (w.pin == pin && w.isText) {
      found = true;
      require(w.text == expected, "wrong text value");
    }
  }
  require(found, "expected text write missing");
}

void allTenPinsWrittenOnce() {
  require(Blynk.writes.size() == 10, "all ten V1..V10 pins must be written");
  for (int pin = V1; pin <= V10; ++pin) {
    unsigned count = 0;
    for (const FakeWrite& w : Blynk.writes) if (w.pin == pin) ++count;
    require(count == 1, "each pin V1..V10 must appear once");
  }
}

void initialRefreshWritesV1ToV10() {
  Fixture f;
  f.publish(0);
  allTenPinsWrittenOnce();
  expectInt(V6, 0);
  expectText(V8, "SYSTEM OFF");
  expectInt(V9, 3);  // OFF
  expectText(V10, "3/3 API R:18% C:65% Sumber:BMKG");
}

void overrideV9HandlesAllValidModes() {
  Fixture f;
  f.publish(0);
  Blynk.writes.clear();
  BlynkWidgetWriteV9({0});  // AUTO
  f.publish(999);
  require(Blynk.writes.empty(), "cadence must block early publish");
  f.publish(1000);
  expectInt(V9, 0);
  require(f.controller.state().enabled && f.controller.state().mode == dryguard::Mode::Automatic, "AUTO expected");

  Blynk.writes.clear();
  BlynkWidgetWriteV9({1});  // EXTEND
  f.publish(2000);
  expectInt(V9, 1);
  require(f.controller.state().target == 4000, "EXTEND target");

  Blynk.writes.clear();
  BlynkWidgetWriteV9({2});  // RETRACT
  f.publish(3000);
  expectInt(V9, 2);
  require(f.controller.state().target == 0, "RETRACT target");

  Blynk.writes.clear();
  BlynkWidgetWriteV9({3});  // OFF
  f.publish(4000);
  expectInt(V9, 3);
  require(!f.controller.state().enabled, "OFF expected");
}

void invalidOverrideIgnored() {
  Fixture f;
  BlynkWidgetWriteV9({-1});
  BlynkWidgetWriteV9({4});
  BlynkWidgetWriteV9({99});
  require(f.sink.calls == 0, "invalid override must be ignored");
}

void offlineApiShowsLocalFallbackLabel() {
  Fixture f;
  f.weather.apiOkCount = 0;
  f.weather.valid = false;
  f.publish(0);
  expectText(V10, "OFFLINE (LOCAL AI)");
}

void reconnectRefreshesAllTenPins() {
  Fixture f;
  f.publish(0);
  Blynk.writes.clear();
  Blynk.connectedState = false;
  f.publish(1000);
  require(Blynk.writes.empty(), "offline publish must be suppressed");
  Blynk.connectedState = true;
  BlynkWidgetConnected();
  f.publish(1000);
  allTenPinsWrittenOnce();
}

void priorityWifiFailoverSwitchesPrimaryAndFallback() {
  Fixture f;
  require(WiFi.lastSsid == "gateway-host-test", "must start with PRIMARY SSID");
  require(!f.gateway.usingFallback(), "must start with usingFallback=false");

  WiFi.statusValue = WL_DISCONNECTED;
  f.gateway.poll(0);
  f.gateway.poll(5000);
  require(WiFi.lastSsid == "gateway-host-test", "must wait kWifiRetryMs before switching");

  f.gateway.poll(dryguard::config::kWifiRetryMs);
  require(WiFi.lastSsid == "gateway-fallback-test", "must fail over to FALLBACK SSID");
  require(f.gateway.usingFallback(), "usingFallback must be true");

  // Simulate fallback connecting, then dropping -> next retry must prioritize PRIMARY again
  WiFi.statusValue = WL_CONNECTED;
  f.gateway.poll(dryguard::config::kWifiRetryMs + 1000);
  WiFi.statusValue = WL_DISCONNECTED;
  f.gateway.poll(dryguard::config::kWifiRetryMs + 2000);
  require(!f.gateway.usingFallback(), "drop on fallback must prioritize PRIMARY");
  f.gateway.poll(dryguard::config::kWifiRetryMs + 2001);
  require(WiFi.lastSsid == "gateway-host-test", "must retry PRIMARY SSID first after fallback drop");
}
}  // namespace

int main() {
  const std::vector<std::pair<std::string, std::function<void()> > > tests = {
    {"initial refresh writes V1..V10", initialRefreshWritesV1ToV10},
    {"override V9 handles AUTO/EXTEND/RETRACT/OFF", overrideV9HandlesAllValidModes},
    {"invalid V9 override ignored", invalidOverrideIgnored},
    {"offline API displays LOCAL AI label", offlineApiShowsLocalFallbackLabel},
    {"reconnect refreshes all ten pins", reconnectRefreshesAllTenPins},
    {"priority Wi-Fi failover PRIMARY <-> FALLBACK", priorityWifiFailoverSwitchesPrimaryAndFallback}
  };
  unsigned failures = 0;
  for (const auto& t : tests) {
    try { t.second(); std::cout << "PASS " << t.first << '\n'; }
    catch (const std::exception& e) { ++failures; std::cerr << "FAIL " << t.first << ": " << e.what() << '\n'; }
  }
  std::cout << tests.size() - failures << '/' << tests.size() << " gateway tests passed\n";
  return failures == 0 ? 0 : 1;
}
