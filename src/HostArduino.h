// Sustituto mínimo de Arduino.h para el entorno nativo (PC/Linux, -DHOST): solo lo que usa main.cpp.
// Evita depender de la librería Arduino-Emulator, cuya última versión no compila con PlatformIO.
#pragma once
#ifdef HOST
#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

struct HostSerial {
  void begin(long) {}
  void print(const char* s)   { fputs(s, stdout); fflush(stdout); }
  void println(const char* s) { puts(s); fflush(stdout); }
};
static HostSerial Serial;

static inline uint32_t micros() {
  timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint32_t)((uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u);
}
static inline void delay(uint32_t ms) { usleep(ms * 1000u); }
#endif
