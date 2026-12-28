#pragma once

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>

struct FakeSerial {
  void println(const char*) {}
  void printf(const char*, ...) {}
};

extern FakeSerial Serial;
namespace fake { extern uint32_t clockMs; }
uint32_t millis();
