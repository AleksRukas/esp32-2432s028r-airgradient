#include "touch.h"
#include <SPI.h>

// XPT2046 on HSPI, separate from the display VSPI.
static const int T_CS   = 33;
static const int T_IRQ  = 36;
static const int T_MISO = 39;
static const int T_MOSI = 32;
static const int T_SCLK = 25;

enum { X_MEASURE = 0xD0, Y_MEASURE = 0x90, Z1_MEASURE = 0xB0 };

static SPIClass touchSPI(HSPI);

static uint16_t xptRead(uint8_t cmd) {
    uint16_t v;
    touchSPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
    digitalWrite(T_CS, LOW);
    touchSPI.transfer16(cmd);
    v = touchSPI.transfer16(0) >> 3;
    digitalWrite(T_CS, HIGH);
    touchSPI.endTransaction();
    return v & 0x0FFF;
}

static bool pressed() {
    uint16_t z1 = xptRead(Z1_MEASURE);
    return z1 > 120 && z1 < 3900;
}

static void mapCoords(uint16_t rawX, uint16_t rawY, uint16_t& x, uint16_t& y) {
    x = (uint16_t)constrain(map(rawX, 300, 3900, 0, 319), 0, 319);
    y = (uint16_t)constrain(map(rawY, 300, 3900, 0, 239), 0, 239);
}

void touchInit() {
    pinMode(T_IRQ, INPUT);
    pinMode(T_CS, OUTPUT);
    digitalWrite(T_CS, HIGH);
    touchSPI.begin(T_SCLK, T_MISO, T_MOSI, T_CS);
    // One read arms PENIRQ on the controller.
    xptRead(Z1_MEASURE);
}

TouchEvent touchPoll(uint16_t* lastX, uint16_t* lastY) {
    static bool wasPressed = false;
    static uint32_t pressStart = 0;
    static uint16_t startX = 0, startY = 0;
    static uint16_t curX = 0, curY = 0;
    static bool holdFired = false;

    if (!pressed()) {
        if (wasPressed) {
            wasPressed = false;
            if (lastX) *lastX = curX;
            if (lastY) *lastY = curY;
            if (holdFired) {
                holdFired = false;
                return TOUCH_NONE;
            }
            uint32_t dt = millis() - pressStart;
            int16_t dx = (int16_t)curX - (int16_t)startX;

            // Tap
            if (dt < 600 && abs(dx) < 40) {
                // Top-right brightness icon zone
                if (curY < 28 && curX > 268) {
                    return TOUCH_BRIGHTNESS;
                }
                return (curX >= 160) ? TOUCH_TAP_NEXT : TOUCH_TAP_PREV;
            }
            // Horizontal swipe
            if (dt < 900 && abs(dx) >= 50) {
                return (dx < 0) ? TOUCH_TAP_NEXT : TOUCH_TAP_PREV;
            }
        }
        return TOUCH_NONE;
    }

    uint16_t rawX = xptRead(X_MEASURE);
    uint16_t rawY = xptRead(Y_MEASURE);
    mapCoords(rawX, rawY, curX, curY);
    if (lastX) *lastX = curX;
    if (lastY) *lastY = curY;

    if (!wasPressed) {
        wasPressed = true;
        pressStart = millis();
        holdFired = false;
        startX = curX;
        startY = curY;
        return TOUCH_NONE;
    }

    if (!holdFired && millis() - pressStart > 1200) {
        holdFired = true;
        return TOUCH_HOLD;
    }
    return TOUCH_NONE;
}
