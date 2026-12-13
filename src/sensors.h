#pragma once
#include <Arduino.h>

struct Reading {
    bool  online = false;
    float pm25   = NAN;   // ug/m3
    float co2    = NAN;   // ppm
    float temp   = NAN;   // C
    float rhum   = NAN;   // %
    int   tvoc   = -1;    // gas index
    int   nox    = -1;    // gas index
    uint32_t updatedAt = 0;
};

// Blocking HTTP GET with 3s timeout. Sets Reading::online accordingly.
void fetchSensor(const char* ip, Reading& out);