#pragma once

#include <string>
#include <vector>

enum { V0, V1, V2, V3, V4, V5, V6, V7, V8, V9, V10 };

struct BlynkFakeParam {
  int value;
  int asInt() const { return value; }
};

struct FakeWrite {
  int pin;
  bool isText;
  bool isFloat;
  int value;
  float fvalue;
  std::string text;
};

class FakeBlynk {
 public:
  bool connectedState = true;
  std::vector<FakeWrite> writes;
  bool connected() const { return connectedState; }
  void config(const char*) {}
  bool connect(unsigned long) { return connectedState; }
  void run() {}
  void virtualWrite(int pin, int value) {
    writes.push_back({pin, false, false, value, 0.0f, std::string()});
  }
  void virtualWrite(int pin, float value) {
    writes.push_back({pin, false, true, 0, value, std::string()});
  }
  void virtualWrite(int pin, const char* value) {
    writes.push_back({pin, true, false, 0, 0.0f, value});
  }
};

extern FakeBlynk Blynk;
void BlynkWidgetConnected();
void BlynkWidgetWriteV9(const BlynkFakeParam& param);

#define BLYNK_CONNECTED() void BlynkWidgetConnected()
#define BLYNK_WRITE(pin) void BlynkWidgetWrite##pin(const BlynkFakeParam& param)
