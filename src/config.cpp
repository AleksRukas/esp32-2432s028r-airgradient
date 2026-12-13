#include "config.h"
#include "config_defaults.h"
#include <Preferences.h>
#include <WiFi.h>
#include <WebServer.h>

#ifndef WEATHER_LAT
#define WEATHER_LAT ""
#endif
#ifndef WEATHER_LON
#define WEATHER_LON ""
#endif

static Preferences prefs;
static WebServer server(80);

static void saveStr(const char* key, const char* val) {
    prefs.putString(key, val);
}

static String page(const AppConfig& cfg) {
    String html;
    html += "<html><head><meta name='viewport' content='width=device-width,initial-scale=1'>";
    html += "<style>body{font-family:sans-serif;background:#101418;color:#eee;margin:2em}";
    html += "input{display:block;margin:.4em 0;padding:.5em;width:100%;box-sizing:border-box}";
    html += "button{padding:.6em 1.4em;margin-top:.6em}</style></head><body>";
    html += "<h2>AirGradient Display Setup</h2><form action='/save' method='POST'>";
    html += "WiFi SSID<input name='ssid' value='" + String(cfg.ssid) + "'>";
    html += "WiFi Password<input name='pass' type='password' value='" + String(cfg.pass) + "'>";
    html += "Indoor IP<input name='iip' value='" + String(cfg.indoorIp) + "'>";
    html += "Outdoor IP<input name='oip' value='" + String(cfg.outdoorIp) + "'>";
    html += "Indoor Name<input name='inp' value='" + String(cfg.indoorName) + "'>";
    html += "Outdoor Name<input name='onp' value='" + String(cfg.outdoorName) + "'>";
    html += "Weather Latitude (blank = auto)<input name='lat' value='" + String(cfg.lat) + "'>";
    html += "Weather Longitude (blank = auto)<input name='lon' value='" + String(cfg.lon) + "'>";
    html += "<button type='submit'>Save &amp; Reboot</button></form></body></html>";
    return html;
}

void configInit(AppConfig& cfg) {
    strlcpy(cfg.ssid, WIFI_SSID, sizeof(cfg.ssid));
    strlcpy(cfg.pass, WIFI_PASS, sizeof(cfg.pass));
    strlcpy(cfg.indoorIp, INDOOR_IP, sizeof(cfg.indoorIp));
    strlcpy(cfg.outdoorIp, OUTDOOR_IP, sizeof(cfg.outdoorIp));
    strlcpy(cfg.indoorName, INDOOR_NAME, sizeof(cfg.indoorName));
    strlcpy(cfg.outdoorName, OUTDOOR_NAME, sizeof(cfg.outdoorName));
    strlcpy(cfg.lat, WEATHER_LAT, sizeof(cfg.lat));
    strlcpy(cfg.lon, WEATHER_LON, sizeof(cfg.lon));

    prefs.begin("airgrad", false);
    String s;
    s = prefs.getString("ssid", "");   if (s.length()) strlcpy(cfg.ssid, s.c_str(), sizeof(cfg.ssid));
    s = prefs.getString("pass", "");   if (s.length()) strlcpy(cfg.pass, s.c_str(), sizeof(cfg.pass));
    s = prefs.getString("iip", "");    if (s.length()) strlcpy(cfg.indoorIp, s.c_str(), sizeof(cfg.indoorIp));
    s = prefs.getString("oip", "");    if (s.length()) strlcpy(cfg.outdoorIp, s.c_str(), sizeof(cfg.outdoorIp));
    s = prefs.getString("inp", "");    if (s.length()) strlcpy(cfg.indoorName, s.c_str(), sizeof(cfg.indoorName));
    s = prefs.getString("onp", "");    if (s.length()) strlcpy(cfg.outdoorName, s.c_str(), sizeof(cfg.outdoorName));
    s = prefs.getString("lat", "");    if (s.length()) strlcpy(cfg.lat, s.c_str(), sizeof(cfg.lat));
    s = prefs.getString("lon", "");    if (s.length()) strlcpy(cfg.lon, s.c_str(), sizeof(cfg.lon));
    prefs.end();
}

void configRunPortal(AppConfig& cfg) {
    prefs.begin("airgrad", false);
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_NAME, AP_PASS);

    server.on("/", [cfg]() { server.send(200, "text/html", page(cfg)); });
    server.on("/save", HTTP_POST, [cfg]() {
        if (server.hasArg("ssid")) saveStr("ssid", server.arg("ssid").c_str());
        if (server.hasArg("pass")) saveStr("pass", server.arg("pass").c_str());
        if (server.hasArg("iip"))  saveStr("iip",  server.arg("iip").c_str());
        if (server.hasArg("oip"))  saveStr("oip",  server.arg("oip").c_str());
        if (server.hasArg("inp"))  saveStr("inp",  server.arg("inp").c_str());
        if (server.hasArg("onp"))  saveStr("onp",  server.arg("onp").c_str());
        if (server.hasArg("lat"))  saveStr("lat",  server.arg("lat").c_str());
        if (server.hasArg("lon"))  saveStr("lon",  server.arg("lon").c_str());
        server.send(200, "text/html", "<html><body><h3>Saved. Rebooting...</h3></body></html>");
        prefs.end();
        delay(1500);
        ESP.restart();
    });
    server.onNotFound([cfg]() { server.send(404, "text/plain", "not found"); });
    server.begin();

    while (true) {
        server.handleClient();
        delay(10);
    }
}
