#pragma once

#include <string>

enum { WIFI_STA = 1, WL_CONNECTED = 3, WL_DISCONNECTED = 6 };

class FakeWiFi {
 public:
  int statusValue = WL_CONNECTED;
  int disconnectCalls = 0;
  int beginCalls = 0;
  std::string lastSsid;
  std::string lastPassword;
  void mode(int) {}
  void setAutoReconnect(bool) {}
  void disconnect(bool = false) { ++disconnectCalls; }
  void begin(const char* ssid, const char* pass) {
    ++beginCalls;
    lastSsid = ssid ? ssid : "";
    lastPassword = pass ? pass : "";
  }
  int status() const { return statusValue; }
  void reconnect() {}
};

extern FakeWiFi WiFi;
