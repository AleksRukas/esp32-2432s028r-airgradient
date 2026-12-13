#include <Arduino.h>
#include <WiFi.h>
#include <TFT_eSPI.h>
#include <Preferences.h>
#include "config.h"
#include "sensors.h"
#include "weather.h"
#include "ui.h"
#include "touch.h"

TFT_eSPI tft;

static AppConfig cfg;
static Reading rIn, rOut;
static Forecast fc;

static const uint32_t FETCH_MS    = 20000;
static const uint32_t FORECAST_MS = 15UL * 60UL * 1000UL;
static const uint32_t RENDER_MS   = 5000;
static const uint32_t ROTATE_MS   = 15000;
static const uint32_t WIFI_TRY_MS = 15000;
static const uint32_t LDR_MS      = 500;

// CYD onboard LDR photoresistor on GPIO 34 (input-only ADC; lower = brighter).
static const int LDR_PIN = 34;

static BrightnessMode blMode = BL_AUTO;
static float ldrSmooth = 600.0f;
static uint8_t currentPwm = 200;

static uint32_t lastFetchIn   = 0;
static uint32_t lastFetchOut  = 0;
static uint32_t lastForecast  = 0;

static uint8_t computeAutoPwm(float adc) {
    // Bright room ~50..300 -> PWM 230; dim/dark room ~2000..3500 -> PWM 28.
    float t = constrain((adc - 150.0f) / 2400.0f, 0.0f, 1.0f);
    return (uint8_t)(230.0f - t * 202.0f);
}

static void applyBrightnessMode(BrightnessMode mode) {
    blMode = mode;
    uiSetBrightnessMode(blMode);
    switch (blMode) {
        case BL_AUTO: currentPwm = computeAutoPwm(ldrSmooth); break;
        case BL_HIGH: currentPwm = 220; break;
        case BL_LOW:  currentPwm = 60;  break;
        case BL_OFF:  currentPwm = 0;   break;
    }
    ledcWrite(0, currentPwm);
}

static void updateLdr(uint32_t now) {
    static uint32_t lastLdr = 0;
    if (now - lastLdr < LDR_MS) return;
    lastLdr = now;

    int raw = analogRead(LDR_PIN);
    ldrSmooth = ldrSmooth * 0.8f + (float)raw * 0.2f;
    if (blMode == BL_AUTO) {
        uint8_t target = computeAutoPwm(ldrSmooth);
        if (abs((int)target - (int)currentPwm) >= 3) {
            currentPwm = target;
            ledcWrite(0, currentPwm);
        }
    }
}

void setup() {
    Serial.begin(115200);

    // Backlight: GPIO21 via LEDC + onboard LDR on GPIO34.
    analogReadResolution(12);
    analogSetPinAttenuation(LDR_PIN, ADC_11db);
    ldrSmooth = (float)analogRead(LDR_PIN);

    ledcSetup(0, 5000, 8);
    ledcAttachPin(21, 0);
    ledcWrite(0, 200);

    uiInit();
    touchInit();
    uiStatus("AirGradient", "Starting...");

    configInit(cfg);
    uiSetNames(cfg.indoorName, cfg.outdoorName);
    applyBrightnessMode(BL_AUTO);

    WiFi.mode(WIFI_STA);
    WiFi.begin(cfg.ssid, cfg.pass);

    Preferences prefs;
    prefs.begin("airgrad", false);
    int fails = prefs.getInt("wififail", 0);
    uint32_t t0 = millis();

    while (WiFi.status() != WL_CONNECTED) {
        uiStatus("Connecting to Wi-Fi", cfg.ssid);
        delay(250);
        if (millis() - t0 > WIFI_TRY_MS) {
            t0 = millis();
            WiFi.disconnect();
            WiFi.begin(cfg.ssid, cfg.pass);
            fails++;
            prefs.putInt("wififail", fails);
            if (fails >= 3) {
                prefs.end();
                uiStatus("Setup Mode", "AP: AirGradientAP 192.168.4.1");
                configRunPortal(cfg);   // never returns
            }
        }
    }
    prefs.putInt("wififail", 0);
    prefs.end();

    uiSetWifiRssi(WiFi.RSSI());
    uiStatus("Wi-Fi Connected", WiFi.localIP().toString().c_str());
    delay(900);

    // Initial fetch of both sensors + rain forecast.
    uiStatus("Fetching Sensors", "Indoor & Outdoor...");
    fetchSensor(cfg.indoorIp, rIn);
    fetchSensor(cfg.outdoorIp, rOut);
    lastFetchIn = lastFetchOut = millis();
    uiPushHistory(rIn, rOut);

    uiStatus("Fetching Forecast", "Open-Meteo...");
    if (weatherResolveLocation(cfg.lat, sizeof(cfg.lat),
                               cfg.lon, sizeof(cfg.lon),
                               fc.city, sizeof(fc.city))) {
        weatherFetchForecast(cfg.lat, cfg.lon, fc);
    }
    lastForecast = millis();
    uiSetForecast(&fc);
    uiRender(rIn, rOut);
}

void loop() {
    static uint32_t lastRender = 0, lastRotate = 0, lastTouch = 0;
    uint32_t now = millis();

    updateLdr(now);

    uint16_t tx = 0, ty = 0;
    TouchEvent ev = touchPoll(&tx, &ty);

    if (ev != TOUCH_NONE) {
        lastTouch = now;
        lastRotate = now;

        // If screen is off, any touch wakes it back to AUTO without navigating.
        if (blMode == BL_OFF) {
            applyBrightnessMode(BL_AUTO);
            uiRender(rIn, rOut);
            lastRender = now;
        } else if (ev == TOUCH_BRIGHTNESS) {
            applyBrightnessMode((BrightnessMode)((blMode + 1) % 4));
            if (blMode != BL_OFF) {
                uiRender(rIn, rOut);
                lastRender = now;
            }
        } else if (ev == TOUCH_TAP_NEXT) {
            uiNextPage();
            uiRender(rIn, rOut);
            lastRender = now;
        } else if (ev == TOUCH_TAP_PREV) {
            uiPrevPage();
            uiRender(rIn, rOut);
            lastRender = now;
        } else if (ev == TOUCH_HOLD) {
            uiSetSyncing(true);
            uiSetWifiRssi(WiFi.RSSI());
            uiRender(rIn, rOut);
            fetchSensor(cfg.indoorIp, rIn);
            fetchSensor(cfg.outdoorIp, rOut);
            if (weatherResolveLocation(cfg.lat, sizeof(cfg.lat),
                                       cfg.lon, sizeof(cfg.lon),
                                       fc.city, sizeof(fc.city))) {
                weatherFetchForecast(cfg.lat, cfg.lon, fc);
                lastForecast = millis();
            }
            lastFetchIn = lastFetchOut = millis();
            uiPushHistory(rIn, rOut);
            uiSetSyncing(false);
            uiRender(rIn, rOut);
            lastRender = millis();
        }
    }

    // Auto-rotate pages when idle (only when screen is awake).
    if (blMode != BL_OFF && now - lastTouch > ROTATE_MS && now - lastRotate > ROTATE_MS) {
        lastRotate = now;
        uiNextPage();
        uiRender(rIn, rOut);
        lastRender = now;
    }

    bool updated = false;
    if (now - lastFetchIn >= FETCH_MS) {
        lastFetchIn = now;
        fetchSensor(cfg.indoorIp, rIn);
        updated = true;
    }
    if (now - lastFetchOut >= FETCH_MS) {
        lastFetchOut = now;
        fetchSensor(cfg.outdoorIp, rOut);
        uiPushHistory(rIn, rOut);
        updated = true;
    }
    if (now - lastForecast >= FORECAST_MS) {
        lastForecast = now;
        if (weatherResolveLocation(cfg.lat, sizeof(cfg.lat),
                                   cfg.lon, sizeof(cfg.lon),
                                   fc.city, sizeof(fc.city))) {
            weatherFetchForecast(cfg.lat, cfg.lon, fc);
            updated = true;
        }
    }

    if (blMode != BL_OFF && (updated || now - lastRender >= RENDER_MS)) {
        lastRender = now;
        uiSetWifiRssi(WiFi.RSSI());
        uiRender(rIn, rOut);
    }

    delay(10);
}
