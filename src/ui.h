#pragma once
#include <Arduino.h>
#include <TFT_eSPI.h>
#include "sensors.h"
#include "weather.h"

// Refined dark weather-station RGB565 palette
#define COL_BG       0x0841   // #080C10 deep charcoal
#define COL_CARD     0x10A3   // #10161C slate card
#define COL_CARD_HI  0x18E4   // #181E24 subtle highlight
#define COL_BORDER   0x2966   // #282E36 crisp border
#define COL_TRACK    0x31A7   // #30363E gauge/bar track
#define COL_TEXT     0xFFFF   // #FFFFFF primary text
#define COL_SUBTEXT  0xE71C   // #E4E4E4 secondary text (above ST7789 gamma dip)
#define COL_DIM      0xCE79   // #CCCCCC muted labels
#define COL_GREEN    0x2689   // #22D04A good / optimal
#define COL_YELLOW   0xFE60   // #FFCC00 moderate
#define COL_ORANGE   0xFB80   // #FF7000 elevated
#define COL_RED      0xF9A6   // #FF3333 unhealthy / alert
#define COL_CYAN     0x26DF   // #24DCFF humidity / outdoor
#define COL_BLUE     0x3C5F   // #3B8AFF cool
#define COL_ZONE     0x1324   // #126420 subtle comfort zone fill

#define PAGE_COUNT 4

// Backlight modes for header sun icon
enum BrightnessMode {
    BL_AUTO = 0,
    BL_HIGH = 1,
    BL_LOW  = 2,
    BL_OFF  = 3
};

extern TFT_eSPI tft;

void uiInit();
void uiSetNames(const char* indoorName, const char* outdoorName);
void uiSetBrightnessMode(BrightnessMode mode);
void uiSetWifiRssi(int32_t rssi);
void uiSetSyncing(bool syncing);
void uiSetForecast(const Forecast* fc);

// Boot splash status screen (Wi-Fi connect, setup AP, etc.)
void uiStatus(const char* line1, const char* line2);

// Push a fresh sample pair into history buffers (call after each fetch).
void uiPushHistory(const Reading& in, const Reading& out);

// Flicker-free banded sprite render of the current page.
void uiRender(const Reading& in, const Reading& out);

void uiNextPage();
void uiPrevPage();
int  uiPage();
