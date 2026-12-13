#include "weather.h"
#include <HTTPClient.h>
#include <ArduinoJson.h>

bool weatherResolveLocation(char* lat, size_t latSz,
                            char* lon, size_t lonSz,
                            char* city, size_t citySz) {
    if (lat[0] != '\0' && lon[0] != '\0') return true;

    HTTPClient http;
    http.useHTTP10(true);
    http.setTimeout(4000);
    http.setConnectTimeout(4000);

    if (!http.begin("http://ip-api.com/json/?fields=status,lat,lon,city")) {
        return false;
    }

    int code = http.GET();
    if (code != 200) {
        Serial.printf("[weather] geo HTTP %d\n", code);
        http.end();
        return false;
    }

    String body = http.getString();
    http.end();

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body);
    if (err) {
        Serial.printf("[weather] geo JSON err: %s\n", err.c_str());
        return false;
    }

    const char* st = doc["status"] | "";
    if (strcmp(st, "success") != 0) return false;

    if (doc["lat"].is<float>() && doc["lon"].is<float>()) {
        snprintf(lat, latSz, "%.4f", doc["lat"].as<float>());
        snprintf(lon, lonSz, "%.4f", doc["lon"].as<float>());
        const char* c = doc["city"] | "";
        if (city && citySz > 0 && c[0]) {
            strlcpy(city, c, citySz);
        }
        return true;
    }
    return false;
}

bool weatherFetchForecast(const char* lat, const char* lon, Forecast& out) {
    if (!lat || !lon || !lat[0] || !lon[0]) return false;

    HTTPClient http;
    http.useHTTP10(true);
    http.setTimeout(5000);
    http.setConnectTimeout(5000);

    String url = String("http://api.open-meteo.com/v1/forecast?latitude=") + lat +
                 "&longitude=" + lon +
                 "&current=weather_code,precipitation" +
                 "&hourly=precipitation_probability,precipitation" +
                 "&forecast_hours=12&timezone=auto";

    if (!http.begin(url)) return false;

    int code = http.GET();
    if (code != 200) {
        Serial.printf("[weather] forecast HTTP %d\n", code);
        http.end();
        return false;
    }

    String body = http.getString();
    http.end();

    // Filter JSON to keep ESP32 heap usage minimal.
    JsonDocument filter;
    filter["current"]["weather_code"] = true;
    filter["current"]["precipitation"] = true;
    filter["hourly"]["time"] = true;
    filter["hourly"]["precipitation_probability"] = true;
    filter["hourly"]["precipitation"] = true;

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body,
                                               DeserializationOption::Filter(filter));
    if (err) {
        Serial.printf("[weather] forecast JSON err: %s\n", err.c_str());
        return false;
    }

    out.currentCode = doc["current"]["weather_code"] | -1;
    out.currentRain = doc["current"]["precipitation"] | 0.0f;

    JsonArray times = doc["hourly"]["time"].as<JsonArray>();
    JsonArray probs = doc["hourly"]["precipitation_probability"].as<JsonArray>();
    JsonArray precs = doc["hourly"]["precipitation"].as<JsonArray>();

    int n = min((int)probs.size(), FORECAST_HOURS);
    out.hours = n;
    out.maxProb6h = 0;
    out.totalRain6h = 0.0f;

    for (int i = 0; i < n; i++) {
        int p = probs[i] | 0;
        float mm = precs[i] | 0.0f;
        out.prob[i] = (uint8_t)constrain(p, 0, 100);
        out.rainMm[i] = max(0.0f, mm);

        // Parse hour from "YYYY-MM-DDTHH:MM"
        uint8_t hr = 0;
        const char* ts = times[i] | "";
        const char* tPos = strchr(ts, 'T');
        if (tPos && strlen(tPos) >= 3) {
            hr = (uint8_t)atoi(tPos + 1);
        }
        out.hourLabel[i] = hr;

        if (i < 6) {
            if (p > out.maxProb6h) out.maxProb6h = p;
            out.totalRain6h += out.rainMm[i];
        }
    }

    out.valid = (n > 0);
    out.updatedAt = millis();
    return out.valid;
}

const char* weatherCodeLabel(int c) {
    if (c == 0)                 return "Clear Sky";
    if (c <= 2)                 return "Partly Cloudy";
    if (c == 3)                 return "Overcast";
    if (c == 45 || c == 48)     return "Fog";
    if (c >= 51 && c <= 57)     return "Drizzle";
    if (c >= 61 && c <= 65)     return "Rain";
    if (c >= 66 && c <= 67)     return "Freezing Rain";
    if (c >= 71 && c <= 77)     return "Snow";
    if (c >= 80 && c <= 82)     return "Rain Showers";
    if (c >= 85 && c <= 86)     return "Snow Showers";
    if (c >= 95)                return "Thunderstorm";
    return "Forecast";
}
