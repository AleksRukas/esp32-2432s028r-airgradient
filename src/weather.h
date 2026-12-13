#pragma once
#include <Arduino.h>

static const int FORECAST_HOURS = 12;

struct Forecast {
    bool     valid       = false;
    int      currentCode = -1;     // WMO weather code
    float    currentRain = 0.0f;   // mm/h right now
    int      hours       = 0;      // number of hourly slots populated (<= 12)
    uint8_t  prob[FORECAST_HOURS]      = {0}; // 0..100 %
    float    rainMm[FORECAST_HOURS]    = {0}; // mm
    uint8_t  hourLabel[FORECAST_HOURS] = {0}; // 0..23 local hour
    int      maxProb6h   = 0;      // peak rain chance over next 6h
    float    totalRain6h = 0.0f;   // total mm over next 6h
    char     city[24]    = "";
    uint32_t updatedAt   = 0;
};

// If lat or lon is empty, queries ip-api.com once to auto-detect city coordinates.
bool weatherResolveLocation(char* lat, size_t latSz,
                            char* lon, size_t lonSz,
                            char* city, size_t citySz);

// Polls Open-Meteo over plain HTTP (5s timeout) for 12-hour rain forecast.
bool weatherFetchForecast(const char* lat, const char* lon, Forecast& out);

// Human-readable label for a WMO weather code.
const char* weatherCodeLabel(int wmoCode);
