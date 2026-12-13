#include "sensors.h"
#include <HTTPClient.h>
#include <ArduinoJson.h>

static float pick(JsonObject o, const char* a, const char* fallback) {
    if (o[a].is<float>()) return o[a].as<float>();
    if (fallback && o[fallback].is<float>()) return o[fallback].as<float>();
    return NAN;
}

static int pickInt(JsonObject o, const char* a) {
    if (o[a].is<int>()) return o[a].as<int>();
    return -1;
}

void fetchSensor(const char* ip, Reading& out) {
    HTTPClient http;
    http.setTimeout(3000);
    http.setConnectTimeout(3000);

    String url = String("http://") + ip + "/measures/current";
    if (!http.begin(url)) {
        out.online = false;
        return;
    }

    int code = http.GET();
    if (code != 200) {
        http.end();
        out.online = false;
        return;
    }

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, http.getStream());
    http.end();

    if (err) {
        out.online = false;
        return;
    }

    JsonObject o = doc.as<JsonObject>();
    out.pm25 = pick(o, "pm02Compensated", "pm02");
    out.co2  = pick(o, "rco2", nullptr);
    out.temp = pick(o, "atmpCompensated", "atmp");
    out.rhum = pick(o, "rhumCompensated", "rhum");
    out.tvoc = pickInt(o, "tvocIndex");
    out.nox  = pickInt(o, "noxIndex");
    out.online = true;
    out.updatedAt = millis();
}