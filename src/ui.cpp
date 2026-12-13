#include "ui.h"
#include <math.h>

static const int16_t SCREEN_W = 320;
static const int16_t SCREEN_H = 240;
static const int16_t BAND_H   = 60;  // 320x60x2 = 38.4 KB (safe without PSRAM)
static const int     BANDS    = SCREEN_H / BAND_H;

static TFT_eSprite spr(&tft);

static int            s_page    = 0;
static BrightnessMode s_blMode  = BL_AUTO;
static int32_t        s_rssi    = -100;
static bool           s_syncing = false;
static const Forecast* s_fc     = nullptr;
static char           s_inName[24]  = "INDOOR";
static char           s_outName[24] = "OUTDOOR";

// Rolling history (last 60 samples = 20 min @ 20s) — small RAM footprint.
static const int HIST = 60;
static float histInPm[HIST], histOutPm[HIST], histInCo2[HIST], histOutCo2[HIST];
static int histN = 0, histHead = 0;

// ---------- color & math helpers ----------

static uint16_t blend565(uint16_t fg, uint16_t bg, uint8_t alpha) {
    uint8_t fr = (fg >> 11) & 0x1F, fg_ = (fg >> 5) & 0x3F, fb = fg & 0x1F;
    uint8_t br = (bg >> 11) & 0x1F, bg_ = (bg >> 5) & 0x3F, bb = bg & 0x1F;
    uint8_t r = (uint8_t)((fr * alpha + br * (255 - alpha)) / 255);
    uint8_t g = (uint8_t)((fg_ * alpha + bg_ * (255 - alpha)) / 255);
    uint8_t b = (uint8_t)((fb * alpha + bb * (255 - alpha)) / 255);
    return (r << 11) | (g << 5) | b;
}

static uint16_t pmColor(float v) {
    if (isnan(v)) return COL_DIM;
    if (v <= 12.0f) return COL_GREEN;
    if (v <= 35.4f) return COL_YELLOW;
    if (v <= 55.4f) return COL_ORANGE;
    return COL_RED;
}

static uint16_t co2Color(float v) {
    if (isnan(v)) return COL_DIM;
    if (v <= 800.0f)  return COL_GREEN;
    if (v <= 1200.0f) return COL_YELLOW;
    return COL_RED;
}

static uint16_t tempColor(float v) {
    if (isnan(v)) return COL_DIM;
    if (v < 16.0f)  return COL_BLUE;
    if (v <= 25.0f) return COL_GREEN;
    if (v <= 30.0f) return COL_ORANGE;
    return COL_RED;
}

static uint16_t gasColor(int v) {
    if (v < 0)    return COL_DIM;
    if (v <= 100) return COL_GREEN;
    if (v <= 200) return COL_YELLOW;
    if (v <= 300) return COL_ORANGE;
    return COL_RED;
}

static const char* gasLabel(int v) {
    if (v < 0)    return "--";
    if (v <= 100) return "GOOD";
    if (v <= 200) return "MOD";
    if (v <= 300) return "HIGH";
    return "POOR";
}

static int aqLevel(float pm) {
    if (isnan(pm)) return -1;
    if (pm <= 12.0f) return 0;
    if (pm <= 35.4f) return 1;
    return 2;
}

static uint16_t cardStatusColor(const Reading& r) {
    if (!r.online) return COL_RED;
    int sev = 0;
    if (!isnan(r.pm25)) {
        if (r.pm25 > 55.4f)      sev = max(sev, 3);
        else if (r.pm25 > 35.4f) sev = max(sev, 2);
        else if (r.pm25 > 12.0f) sev = max(sev, 1);
    }
    if (!isnan(r.co2)) {
        if (r.co2 > 1200.0f)     sev = max(sev, 3);
        else if (r.co2 > 800.0f) sev = max(sev, 1);
    }
    if (sev >= 3) return COL_RED;
    if (sev == 2) return COL_ORANGE;
    if (sev == 1) return COL_YELLOW;
    return COL_GREEN;
}

static void fmt1(char* buf, size_t n, float v) {
    if (isnan(v)) { strlcpy(buf, "--", n); return; }
    snprintf(buf, n, "%.1f", v);
}

static float dewPoint(float t, float rh) {
    if (isnan(t) || isnan(rh)) return NAN;
    float a = 17.27f, b = 237.7f;
    float g = logf(constrain(rh, 1.0f, 100.0f) / 100.0f) + (a * t) / (b + t);
    return (b * g) / (a - g);
}

// Rothfusz heat index (returns temp directly when T < 26.7 C or RH < 40%).
static float feelsLike(float tC, float rh) {
    if (isnan(tC) || isnan(rh)) return NAN;
    if (tC < 26.7f || rh < 40.0f) return tC;
    float tf = tC * 1.8f + 32.0f;
    float hi = -42.379f + 2.04901523f * tf + 10.14333127f * rh
               - 0.22475541f * tf * rh - 0.00683783f * tf * tf
               - 0.05481717f * rh * rh + 0.00122874f * tf * tf * rh
               + 0.00085282f * tf * rh * rh - 0.00000199f * tf * tf * rh * rh;
    return (hi - 32.0f) / 1.8f;
}

// Compute trend direction: +1 rising, -1 falling, 0 steady (compares newest vs ~3-5 min ago).
static int histTrend(const float* buf, float threshold) {
    if (histN < 3) return 0;
    int newestIdx = (histHead + HIST - 1) % HIST;
    int lookback  = min(histN - 1, 12); // up to ~4 minutes back
    int olderIdx  = (histHead + HIST - 1 - lookback) % HIST;
    float vNew = buf[newestIdx];
    float vOld = buf[olderIdx];
    if (isnan(vNew) || isnan(vOld)) return 0;
    float diff = vNew - vOld;
    if (diff >= threshold)  return 1;
    if (diff <= -threshold) return -1;
    return 0;
}

// ---------- sprite drawing primitives (yOff-shifted) ----------

static void resetFont() {
    spr.setFreeFont(nullptr);
    spr.setTextFont(1);
    spr.setTextDatum(TL_DATUM);
}

static void drawCard(int16_t x, int16_t y, int16_t w, int16_t h,
                     int16_t yOff, uint16_t borderCol = COL_BORDER) {
    int16_t dy = y - yOff;
    if (dy + h < 0 || dy >= BAND_H) return;
    spr.fillRoundRect(x, dy, w, h, 7, COL_CARD);
    spr.drawRoundRect(x, dy, w, h, 7, borderCol);
}

// Tiny crisp trend arrow: +1 up, -1 down, 0 flat dash.
static void drawTrendArrow(int16_t x, int16_t y, int dir, int16_t yOff) {
    int16_t dy = y - yOff;
    if (dy + 8 < 0 || dy - 4 >= BAND_H) return;
    if (dir > 0) {
        spr.fillTriangle(x, dy + 4, x + 3, dy, x + 6, dy + 4, COL_ORANGE);
    } else if (dir < 0) {
        spr.fillTriangle(x, dy, x + 6, dy, x + 3, dy + 4, COL_GREEN);
    } else {
        spr.drawFastHLine(x, dy + 2, 5, COL_DIM);
    }
}

// Draw a threshold tick mark along the 240-deg arc (60..300 deg clockwise from 6 o'clock).
static void drawArcTick(int16_t cx, int16_t dy, int16_t r,
                        float thresh, float minVal, float maxVal, uint16_t col) {
    float frac = constrain((thresh - minVal) / (maxVal - minVal), 0.0f, 1.0f);
    float deg  = 60.0f + frac * 240.0f;
    // TFT_eSPI arc angle: 0 deg = 6 o'clock (0, +1), 90 deg = 9 o'clock (-1, 0), clockwise
    float rad  = deg * DEG_TO_RAD;
    float ux   = -sinf(rad);
    float uy   =  cosf(rad);
    int16_t x0 = cx + (int16_t)((r - 6) * ux);
    int16_t y0 = dy + (int16_t)((r - 6) * uy);
    int16_t x1 = cx + (int16_t)((r + 1) * ux);
    int16_t y1 = dy + (int16_t)((r + 1) * uy);
    spr.drawLine(x0, y0, x1, y1, col);
}

// Smooth 240-degree arc gauge with FreeFont hero digits, unit label, and threshold ticks.
static void drawArcGauge(int16_t cx, int16_t cy, int16_t r,
                         float value, float minVal, float maxVal,
                         float tick1, float tick2,
                         uint16_t (*colorFn)(float), const char* unit,
                         bool showDecimal, int16_t yOff) {
    int16_t dy = cy - yOff;
    if (dy + r + 18 < 0 || dy - r - 4 >= BAND_H) return;

    const int16_t ir = r - 5;
    spr.drawSmoothArc(cx, dy, r, ir, 60, 300, COL_TRACK, COL_CARD, true);

    uint16_t valCol = colorFn(value);
    if (!isnan(value)) {
        float frac = constrain((value - minVal) / (maxVal - minVal), 0.0f, 1.0f);
        uint32_t endAngle = 60 + (uint32_t)(frac * 240.0f + 0.5f);
        if (endAngle <= 62) endAngle = 63;
        spr.drawSmoothArc(cx, dy, r, ir, 60, endAngle, valCol, COL_CARD, true);
    }

    // Subtle EPA / CO2 threshold ticks on the arc
    if (tick1 > minVal && tick1 < maxVal) {
        drawArcTick(cx, dy, r, tick1, minVal, maxVal, COL_YELLOW);
    }
    if (tick2 > minVal && tick2 < maxVal) {
        drawArcTick(cx, dy, r, tick2, minVal, maxVal, COL_RED);
    }

    char buf[12];
    spr.setTextDatum(MC_DATUM);
    if (isnan(value)) {
        spr.setFreeFont(&FreeSansBold9pt7b);
        spr.setTextColor(COL_DIM, COL_CARD);
        spr.drawString("--", cx, dy - 2);
    } else {
        spr.setTextColor(valCol, COL_CARD);
        if (showDecimal && value < 10.0f) {
            snprintf(buf, sizeof(buf), "%.1f", value);
            spr.setFreeFont(&FreeSansBold12pt7b);
        } else {
            int iv = (int)(value + 0.5f);
            snprintf(buf, sizeof(buf), "%d", iv);
            spr.setFreeFont(iv >= 1000 ? &FreeSansBold9pt7b : &FreeSansBold12pt7b);
        }
        spr.drawString(buf, cx, dy - 3);
    }
    spr.setFreeFont(nullptr);
    spr.setTextFont(1);
    spr.setTextColor(COL_DIM, COL_CARD);
    spr.drawString(unit, cx, dy + 15);
    spr.setTextDatum(TL_DATUM);
}

// ---------- crisp vector weather / AQ / chrome icons ----------

static void drawThermoIcon(int16_t x, int16_t y, uint16_t col, int16_t yOff) {
    int16_t dy = y - yOff;
    if (dy + 16 < 0 || dy >= BAND_H) return;
    spr.drawRoundRect(x + 3, dy, 5, 11, 2, COL_SUBTEXT);
    spr.fillRect(x + 4, dy + 4, 3, 7, col);
    spr.fillCircle(x + 5, dy + 13, 4, col);
    spr.drawCircle(x + 5, dy + 13, 4, COL_SUBTEXT);
}

static void drawDropletIcon(int16_t x, int16_t y, float fillPct,
                            uint16_t col, int16_t yOff) {
    int16_t dy = y - yOff;
    if (dy + 16 < 0 || dy >= BAND_H) return;
    spr.drawLine(x + 5, dy, x + 1, dy + 8, col);
    spr.drawLine(x + 5, dy, x + 9, dy + 8, col);
    spr.drawCircle(x + 5, dy + 10, 4, col);
    if (!isnan(fillPct) && fillPct > 0) {
        float f = constrain(fillPct / 100.0f, 0.1f, 1.0f);
        int16_t fillH = (int16_t)(8.0f * f + 0.5f);
        for (int16_t row = 0; row < fillH; row++) {
            int16_t py = dy + 14 - row;
            int16_t halfW = (row < 4) ? (3 - abs(row - 3) / 2) : max(1, 4 - (row - 3));
            spr.drawFastHLine(x + 5 - halfW, py, halfW * 2 + 1, col);
        }
    }
}

static void drawAirQualityIcon(int16_t x, int16_t y, uint16_t col,
                               int level, int16_t yOff) {
    int16_t dy = y - yOff;
    if (dy + 16 < 0 || dy >= BAND_H) return;
    if (level == 0) {
        spr.drawFastHLine(x,     dy + 3, 10, col);
        spr.drawPixel(x + 10,    dy + 2, col);
        spr.drawFastHLine(x + 2, dy + 7, 11, col);
        spr.drawPixel(x + 13,    dy + 6, col);
        spr.drawFastHLine(x,     dy + 11, 8, col);
    } else if (level == 1) {
        spr.fillCircle(x + 7, dy + 5, 3, col);
        spr.drawFastHLine(x + 1, dy + 10, 12, col);
        spr.drawFastHLine(x + 3, dy + 13, 8,  COL_DIM);
    } else {
        spr.fillCircle(x + 4, dy + 6, 3, col);
        spr.fillCircle(x + 9, dy + 5, 4, col);
        spr.fillRect(x + 3, dy + 6, 8, 4, col);
        spr.drawFastHLine(x + 1, dy + 12, 12, col);
        spr.drawFastHLine(x + 3, dy + 14, 8,  col);
    }
}

static void drawWifiBars(int16_t x, int16_t y, int32_t rssi, int16_t yOff) {
    int16_t dy = y - yOff;
    if (dy + 12 < 0 || dy >= BAND_H) return;
    int bars = 0;
    if (rssi > -55)      bars = 4;
    else if (rssi > -67) bars = 3;
    else if (rssi > -78) bars = 2;
    else if (rssi > -90) bars = 1;
    uint16_t activeCol = (bars >= 3) ? COL_GREEN : (bars == 2 ? COL_YELLOW : COL_RED);
    for (int i = 0; i < 4; i++) {
        int16_t bh = 3 + i * 2;
        int16_t bx = x + i * 4;
        int16_t by = dy + (9 - bh);
        spr.fillRect(bx, by, 2, bh, (i < bars) ? activeCol : COL_TRACK);
    }
}

static void drawSunIcon(int16_t cx, int16_t cy, BrightnessMode mode, int16_t yOff) {
    int16_t dy = cy - yOff;
    if (dy + 8 < 0 || dy - 8 >= BAND_H) return;
    uint16_t c = (mode == BL_AUTO) ? COL_CYAN : (mode == BL_HIGH ? COL_YELLOW : COL_DIM);
    if (mode == BL_HIGH || mode == BL_AUTO) {
        spr.fillCircle(cx, dy, 3, c);
    } else {
        spr.drawCircle(cx, dy, 3, c);
    }
    spr.drawFastVLine(cx, dy - 6, 2, c);
    spr.drawFastVLine(cx, dy + 5, 2, c);
    spr.drawFastHLine(cx - 6, dy, 2, c);
    spr.drawFastHLine(cx + 5, dy, 2, c);
    if (mode == BL_AUTO) {
        // Tiny center dot to distinguish AUTO (cyan) from manual HIGH (yellow)
        spr.drawPixel(cx, dy, COL_BG);
    }
}

// ---------- comfort bar (with optional Outdoor ring marker) & sparkline ----------

static void comfortBar(int16_t x, int16_t y, int16_t w,
                       float value, float outValue,
                       float minV, float maxV, float zMin, float zMax,
                       uint16_t markerCol, int16_t yOff) {
    int16_t dy = y - yOff;
    if (dy + 14 < 0 || dy - 6 >= BAND_H) return;
    const int16_t H = 8;

    spr.fillRoundRect(x, dy, w, H, 4, COL_TRACK);

    int16_t zx = x + (int16_t)((zMin - minV) / (maxV - minV) * w);
    int16_t zw = max((int16_t)4, (int16_t)((zMax - zMin) / (maxV - minV) * w));
    spr.fillRoundRect(zx, dy, zw, H, 4, COL_ZONE);
    spr.drawFastVLine(zx, dy - 2, H + 4, COL_GREEN);
    spr.drawFastVLine(zx + zw - 1, dy - 2, H + 4, COL_GREEN);

    // Outdoor comparison marker (hollow cyan ring) drawn first so indoor dot stays on top
    if (!isnan(outValue)) {
        float ofrac = constrain((outValue - minV) / (maxV - minV), 0.0f, 1.0f);
        int16_t ox = x + (int16_t)(ofrac * (w - 1));
        spr.fillCircle(ox, dy + H / 2, 4, COL_CARD);
        spr.drawCircle(ox, dy + H / 2, 4, COL_CYAN);
        spr.drawCircle(ox, dy + H / 2, 3, COL_CYAN);
    }

    // Indoor primary marker (filled circle with white outline)
    if (!isnan(value)) {
        float frac = constrain((value - minV) / (maxV - minV), 0.0f, 1.0f);
        int16_t mx = x + (int16_t)(frac * (w - 1));
        spr.fillCircle(mx, dy + H / 2, 5, markerCol);
        spr.drawCircle(mx, dy + H / 2, 5, COL_TEXT);
    }
}

static void drawDashedHLine(int16_t x, int16_t y, int16_t w, uint16_t col) {
    for (int16_t px = x; px < x + w; px += 6) {
        spr.drawFastHLine(px, y, min((int16_t)3, (int16_t)(x + w - px)), col);
    }
}

static void drawSparkline(int16_t x, int16_t y, int16_t w, int16_t h,
                          const float* buf, int count, int slotStart,
                          float lo, float hi, uint16_t col,
                          bool drawGrid, bool fillArea,
                          float refLineVal, uint16_t refLineCol,
                          int16_t yOff) {
    int16_t dy = y - yOff;
    if (dy + h + 4 < 0 || dy - 4 >= BAND_H) return;

    if (drawGrid) {
        drawDashedHLine(x, dy, w, COL_BORDER);
        drawDashedHLine(x, dy + h / 2, w, COL_BORDER);
        spr.drawFastHLine(x, dy + h, w, COL_BORDER);
    }

    // Optional threshold reference line (e.g., 12 ug/m3 PM2.5 or 1000 ppm CO2)
    if (!isnan(refLineVal) && refLineVal > lo && refLineVal < hi) {
        int16_t ry = dy + h - (int16_t)((refLineVal - lo) / (hi - lo) * h);
        drawDashedHLine(x, ry, w, blend565(refLineCol, COL_CARD, 140));
    }

    if (count < 2 || hi <= lo) return;

    float span = hi - lo;
    int denom = max(count - 1, 1);
    int16_t lastX = -1, lastY = -1;
    uint16_t fillCol = blend565(col, COL_CARD, 48);

    // Optional shaded area fill underneath curve
    if (fillArea) {
        for (int i = 1; i < count; i++) {
            int s0 = (slotStart + i - 1) % HIST;
            int s1 = (slotStart + i) % HIST;
            if (isnan(buf[s0]) || isnan(buf[s1])) continue;

            int16_t x0 = x + (int16_t)((int32_t)(i - 1) * w / denom);
            int16_t x1 = x + (int16_t)((int32_t)i * w / denom);
            int16_t y0 = dy + h - (int16_t)(constrain((buf[s0] - lo) / span, 0.0f, 1.0f) * h);
            int16_t y1 = dy + h - (int16_t)(constrain((buf[s1] - lo) / span, 0.0f, 1.0f) * h);
            int16_t dx = max((int16_t)1, (int16_t)(x1 - x0));
            for (int16_t px = x0; px < x1; px++) {
                int16_t py = y0 + (int16_t)((int32_t)(y1 - y0) * (px - x0) / dx);
                if (py < dy + h) {
                    spr.drawFastVLine(px, py, (dy + h) - py, fillCol);
                }
            }
        }
    }

    // Crisp 2px sparkline curve
    for (int i = 1; i < count; i++) {
        int s0 = (slotStart + i - 1) % HIST;
        int s1 = (slotStart + i) % HIST;
        if (isnan(buf[s0]) || isnan(buf[s1])) continue;

        int16_t x0 = x + (int16_t)((int32_t)(i - 1) * w / denom);
        int16_t x1 = x + (int16_t)((int32_t)i * w / denom);
        int16_t y0 = dy + h - (int16_t)(constrain((buf[s0] - lo) / span, 0.0f, 1.0f) * h);
        int16_t y1 = dy + h - (int16_t)(constrain((buf[s1] - lo) / span, 0.0f, 1.0f) * h);

        spr.drawLine(x0, y0, x1, y1, col);
        spr.drawLine(x0, y0 + 1, x1, y1 + 1, col);
        lastX = x1;
        lastY = y1;
    }

    if (lastX >= 0) {
        spr.fillCircle(lastX, lastY, 3, col);
        spr.drawCircle(lastX, lastY, 3, COL_TEXT);
    }
}

static float histMin(const float* buf) {
    float m = 1e9f;
    int start = (histN < HIST) ? 0 : histHead;
    for (int i = 0; i < histN; i++) {
        float v = buf[(start + i) % HIST];
        if (!isnan(v) && v < m) m = v;
    }
    return m > 1e8f ? 0.0f : m;
}

static float histMax(const float* buf) {
    float m = -1e9f;
    int start = (histN < HIST) ? 0 : histHead;
    for (int i = 0; i < histN; i++) {
        float v = buf[(start + i) % HIST];
        if (!isnan(v) && v > m) m = v;
    }
    return m < -1e8f ? 1.0f : m;
}

// ---------- shared chrome (header, advisory banner, page dots) ----------

static void drawHeader(const char* title, const Reading& in, const Reading& out,
                       int16_t yOff) {
    if (yOff >= 24) return;
    int16_t dy = -yOff;

    spr.setFreeFont(&FreeSansBold9pt7b);
    spr.setTextDatum(TL_DATUM);
    spr.setTextColor(COL_TEXT, COL_BG);
    spr.drawString(title, 6, dy + 4);
    resetFont();

    // Wi-Fi RSSI signal bars
    drawWifiBars(242, 6, s_rssi, yOff);

    // Right-side status: SYNC or data age
    spr.setTextDatum(TR_DATUM);
    spr.setTextFont(1);
    if (s_syncing) {
        spr.setTextColor(COL_CYAN, COL_BG);
        spr.drawString("SYNC", 290, dy + 7);
    } else {
        uint32_t latest = max(in.updatedAt, out.updatedAt);
        if (latest > 0) {
            uint32_t age = (millis() - latest) / 1000;
            char ageBuf[12];
            if (age < 60) snprintf(ageBuf, sizeof(ageBuf), "%lus", (unsigned long)age);
            else          snprintf(ageBuf, sizeof(ageBuf), "%lum", (unsigned long)(age / 60));
            spr.setTextColor(COL_SUBTEXT, COL_BG);
            spr.drawString(ageBuf, 290, dy + 7);
        }
    }
    spr.setTextDatum(TL_DATUM);

    // Brightness sun button (top-right tap target)
    drawSunIcon(306, 11, s_blMode, yOff);
}

static void drawPageDots(int16_t yOff) {
    int16_t dy = 228 - yOff;
    if (dy + 6 < 0 || dy - 6 >= BAND_H) return;

    int16_t totalW = (PAGE_COUNT - 1) * 14 + 16;
    int16_t x = (SCREEN_W - totalW) / 2;
    for (int i = 0; i < PAGE_COUNT; i++) {
        if (i == s_page) {
            spr.fillRoundRect(x, dy - 2, 16, 5, 2, COL_CYAN);
            x += 22;
        } else {
            spr.fillCircle(x + 2, dy, 2, COL_BORDER);
            x += 12;
        }
    }
}

struct Advisory {
    const char* title;
    const char* detail;
    uint16_t col;
};

static Advisory advisoryFor(const Reading& in, const Reading& out) {
    if (!in.online && !out.online)
        return { "SENSORS OFFLINE", "Check LAN & sensor IPs", COL_RED };
    if (out.online && !isnan(out.pm25) && out.pm25 > 35.4f)
        return { "KEEP CLOSED", "Outdoor PM2.5 elevated", COL_RED };
    if (in.online && !isnan(in.co2) && in.co2 > 1000.0f &&
        out.online && !isnan(out.pm25) && out.pm25 < 15.0f)
        return { "VENTILATE", "Indoor CO2 high, outdoor clean", COL_GREEN };
    if (in.online && !isnan(in.pm25) && in.pm25 > 35.4f)
        return { "RUN PURIFIER", "Indoor PM2.5 elevated", COL_ORANGE };
    bool inOk  = in.online  && (isnan(in.co2)  || in.co2  <= 1000.0f) &&
                               (isnan(in.pm25) || in.pm25 <= 12.0f);
    bool outOk = out.online && (isnan(out.pm25) || out.pm25 <= 15.0f);
    if (inOk && outOk)
        return { "AIR GOOD", "Indoor & outdoor optimal", COL_CYAN };
    return { "AIR STABLE", "Conditions within normal range", COL_SUBTEXT };
}

static void drawBanner(const Reading& in, const Reading& out, int16_t yOff) {
    const int16_t y = 178, h = 38;
    int16_t dy = y - yOff;
    if (dy + h < 0 || dy >= BAND_H) return;

    Advisory a = advisoryFor(in, out);
    drawCard(4, y, 312, h, yOff, COL_BORDER);

    // Left colored accent pill
    spr.fillRoundRect(9, dy + 6, 4, h - 12, 2, a.col);

    spr.setFreeFont(&FreeSansBold9pt7b);
    spr.setTextDatum(TL_DATUM);
    spr.setTextColor(a.col, COL_CARD);
    spr.drawString(a.title, 20, dy + 4);

    resetFont();
    spr.setTextColor(COL_SUBTEXT, COL_CARD);
    spr.drawString(a.detail, 20, dy + 24);

    // Compact rain forecast pill on right side of banner (if available)
    if (s_fc && s_fc->valid) {
        int p = s_fc->maxProb6h;
        uint16_t rCol = (p >= 60) ? COL_BLUE : (p >= 30 ? COL_CYAN : COL_DIM);
        int16_t px = 242, pw = 68, ph = 24;
        int16_t py = dy + 7;
        spr.fillRoundRect(px, py, pw, ph, 5, blend565(rCol, COL_CARD, 40));
        spr.drawRoundRect(px, py, pw, ph, 5, blend565(rCol, COL_BORDER, 150));

        // Tiny raindrop icon inside pill
        drawDropletIcon(px + 5, y + 11, (float)max(p, 15), rCol, yOff);

        char rBuf[12];
        snprintf(rBuf, sizeof(rBuf), "%d%%", p);
        spr.setTextDatum(MC_DATUM);
        spr.setTextFont(2);
        spr.setTextColor(p >= 30 ? COL_TEXT : COL_SUBTEXT, blend565(rCol, COL_CARD, 40));
        spr.drawString(rBuf, px + 42, py + ph / 2);
        spr.setTextDatum(TL_DATUM);
        spr.setTextFont(1);
    }
}

// ---------- Page 1: Split Indoor / Outdoor Overview ----------

static void drawSensorCard(int16_t x, const char* name, const Reading& r,
                           const float* pmHist, const float* co2Hist,
                           int16_t yOff) {
    const int16_t y = 24, w = 154, h = 148;
    drawCard(x, y, w, h, yOff);

    int16_t dy = y - yOff;

    // Top 3px status accent bar along card top edge
    if (dy + 6 >= 0 && dy < BAND_H) {
        spr.fillRoundRect(x + 12, dy + 1, w - 24, 3, 1, cardStatusColor(r));
    }

    // Header row inside card
    if (dy + 28 >= 0 && dy < BAND_H) {
        spr.fillCircle(x + 11, dy + 15, 3, r.online ? COL_GREEN : COL_RED);
        spr.setTextDatum(TL_DATUM);
        spr.setTextColor(COL_TEXT, COL_CARD);
        int16_t nameW = spr.textWidth(name, 2);
        if (nameW <= w - 26) {
            spr.setTextFont(2);
            spr.drawString(name, x + 20, dy + 7);
        } else {
            spr.setTextFont(1);
            spr.drawString(name, x + 20, dy + 11);
            nameW = spr.textWidth(name, 1);
        }

        int lv = aqLevel(r.pm25);
        if (lv >= 0 && nameW <= w - 44) {
            drawAirQualityIcon(x + w - 20, y + 8, pmColor(r.pm25), lv, yOff);
        }
        spr.drawFastHLine(x + 8, dy + 26, w - 16, COL_BORDER);
    }

    // Arc gauges with threshold ticks: PM2.5 (12, 35.4) and CO2 (800, 1200)
    drawArcGauge(x + 41,  87, 27, r.pm25, 0.0f,   75.0f,   12.0f,  35.4f,   pmColor,  "ug/m3", true,  yOff);
    drawArcGauge(x + 113, 87, 27, r.co2,  400.0f, 2000.0f, 800.0f, 1200.0f, co2Color, "ppm",   false, yOff);

    // Gauge labels + live trend arrows
    if (dy + 108 >= 0 && dy + 90 < BAND_H) {
        spr.setTextDatum(MC_DATUM);
        spr.setTextColor(COL_SUBTEXT, COL_CARD);
        spr.setTextFont(1);
        spr.drawString("PM2.5", x + 37,  dy + 97);
        drawTrendArrow(x + 56, y + 95, histTrend(pmHist, 1.0f), yOff);

        spr.drawString("CO2",   x + 109, dy + 97);
        drawTrendArrow(x + 123, y + 95, histTrend(co2Hist, 25.0f), yOff);
        spr.setTextDatum(TL_DATUM);
    }

    // Bottom temp & humidity strip
    if (dy + 148 >= 0 && dy + 108 < BAND_H) {
        spr.drawFastHLine(x + 8, dy + 110, w - 16, COL_BORDER);

        char buf[16];
        int16_t ry = y + 120;
        uint16_t tCol = tempColor(r.temp);
        drawThermoIcon(x + 9, ry, tCol, yOff);
        fmt1(buf, sizeof(buf), r.temp);
        spr.setTextColor(tCol, COL_CARD);
        spr.setTextFont(2);
        spr.drawString(buf, x + 23, ry - yOff);
        int16_t tw = spr.textWidth(buf, 2);
        spr.drawCircle(x + 23 + tw + 3, ry - yOff + 3, 1, tCol);
        spr.setTextFont(1);
        spr.drawString("C", x + 23 + tw + 6, ry - yOff + 2);

        drawDropletIcon(x + 86, ry, r.rhum, COL_CYAN, yOff);
        fmt1(buf, sizeof(buf), r.rhum);
        spr.setTextColor(COL_CYAN, COL_CARD);
        spr.setTextFont(2);
        spr.drawString(buf, x + 100, ry - yOff);
        int16_t hw = spr.textWidth(buf, 2);
        spr.setTextFont(1);
        spr.drawString("%", x + 100 + hw + 2, ry - yOff + 5);
    }
}

static void renderPage1Band(const Reading& in, const Reading& out, int16_t yOff) {
    drawHeader("AIRGRADIENT", in, out, yOff);
    drawSensorCard(4,   s_inName,  in,  histInPm,  histInCo2,  yOff);
    drawSensorCard(162, s_outName, out, histOutPm, histOutCo2, yOff);
    drawBanner(in, out, yOff);
    drawPageDots(yOff);
}

// ---------- Page 2: Environmental & Comfort Details ----------

struct ComfortTag { const char* text; uint16_t col; };

static ComfortTag comfortStatus(float t, float rh) {
    if (isnan(t) || isnan(rh)) return { "--", COL_DIM };
    if (t > 28.0f)             return { "HOT",   COL_RED };
    if (t > 25.5f)             return { "WARM",  COL_ORANGE };
    if (t < 18.0f)             return { "COOL",  COL_BLUE };
    if (rh > 65.0f)            return { "HUMID", COL_CYAN };
    if (rh < 35.0f)            return { "DRY",   COL_YELLOW };
    return { "COMFY", COL_GREEN };
}

static void drawGasCard(int16_t x, const char* title, int inVal, int outVal,
                        int16_t yOff) {
    const int16_t y = 136, w = 154, h = 80;
    drawCard(x, y, w, h, yOff);

    int16_t dy = y - yOff;
    if (dy + h < 0 || dy >= BAND_H) return;

    uint16_t col = gasColor(inVal);
    spr.setTextDatum(TL_DATUM);
    spr.setTextColor(COL_SUBTEXT, COL_CARD);
    spr.setTextFont(2);
    spr.drawString(title, x + 10, dy + 7);

    // Qualitative status badge on top-right
    spr.setTextDatum(TR_DATUM);
    spr.setTextColor(col, COL_CARD);
    spr.setTextFont(1);
    spr.drawString(gasLabel(inVal), x + w - 10, dy + 11);

    // Big FreeFont numeric value (Indoor)
    char buf[16];
    if (inVal >= 0) snprintf(buf, sizeof(buf), "%d", inVal);
    else            strlcpy(buf, "--", sizeof(buf));
    spr.setFreeFont(&FreeSansBold12pt7b);
    spr.setTextDatum(TL_DATUM);
    spr.setTextColor(inVal >= 0 ? COL_TEXT : COL_DIM, COL_CARD);
    spr.drawString(buf, x + 10, dy + 28);
    resetFont();

    // Compact Outdoor gas reading on right side
    if (outVal >= 0) {
        snprintf(buf, sizeof(buf), "OUT %d", outVal);
        spr.setTextDatum(TR_DATUM);
        spr.setTextColor(COL_CYAN, COL_CARD);
        spr.drawString(buf, x + w - 10, dy + 38);
        spr.setTextDatum(TL_DATUM);
    }

    // Comfort bar (0..500, optimal 0..100) with outdoor ring marker
    comfortBar(x + 10, y + 60, w - 20,
               inVal >= 0 ? (float)inVal : NAN,
               outVal >= 0 ? (float)outVal : NAN,
               0.0f, 500.0f, 0.0f, 100.0f, col, yOff);
}

static void renderPage2Band(const Reading& in, const Reading& out, int16_t yOff) {
    drawHeader("COMFORT & GASES", in, out, yOff);

    // Top comfort card
    const int16_t cy = 24, ch = 106;
    drawCard(4, cy, 312, ch, yOff);

    char buf[24];
    int16_t dy = cy - yOff;

    // Temperature row + comfort status pill
    if (dy + 44 >= 0 && dy < BAND_H) {
        uint16_t tCol = tempColor(in.temp);
        drawThermoIcon(12, cy + 8, tCol, yOff);
        spr.setTextDatum(TL_DATUM);
        spr.setTextColor(COL_TEXT, COL_CARD);
        spr.setTextFont(2);
        spr.drawString("Temperature", 28, dy + 8);

        // Comfort status pill next to Temperature label
        ComfortTag ct = comfortStatus(in.temp, in.rhum);
        int16_t pw = spr.textWidth(ct.text, 1) + 10;
        spr.fillRoundRect(126, dy + 9, pw, 13, 4, blend565(ct.col, COL_CARD, 60));
        spr.drawRoundRect(126, dy + 9, pw, 13, 4, ct.col);
        spr.setTextFont(1);
        spr.setTextColor(ct.col, blend565(ct.col, COL_CARD, 60));
        spr.drawString(ct.text, 131, dy + 12);

        fmt1(buf, sizeof(buf), in.temp);
        String tStr = String(buf) + " C";
        spr.setTextFont(2);
        spr.setTextDatum(TR_DATUM);
        spr.setTextColor(tCol, COL_CARD);
        spr.drawString(tStr, 306, dy + 8);
        spr.setTextDatum(TL_DATUM);

        comfortBar(14, cy + 30, 292, in.temp, out.temp, 0.0f, 40.0f, 20.0f, 25.0f, tCol, yOff);
    }

    // Humidity row
    if (dy + 82 >= 0 && dy + 42 < BAND_H) {
        drawDropletIcon(12, cy + 46, in.rhum, COL_CYAN, yOff);
        spr.setTextDatum(TL_DATUM);
        spr.setTextColor(COL_TEXT, COL_CARD);
        spr.setTextFont(2);
        spr.drawString("Humidity", 28, dy + 46);

        // Legend hint for dual markers: solid = IN, ring = OUT
        spr.setTextFont(1);
        spr.fillCircle(122, dy + 53, 3, COL_TEXT);
        spr.setTextColor(COL_DIM, COL_CARD);
        spr.drawString("IN", 128, dy + 50);
        spr.drawCircle(152, dy + 53, 3, COL_CYAN);
        spr.drawString("OUT", 158, dy + 50);

        fmt1(buf, sizeof(buf), in.rhum);
        String hStr = String(buf) + " %";
        spr.setTextFont(2);
        spr.setTextDatum(TR_DATUM);
        spr.setTextColor(COL_CYAN, COL_CARD);
        spr.drawString(hStr, 306, dy + 46);
        spr.setTextDatum(TL_DATUM);

        comfortBar(14, cy + 68, 292, in.rhum, out.rhum, 0.0f, 100.0f, 40.0f, 60.0f, COL_CYAN, yOff);
    }

    // Derived metrics footer (Dew Point, Feels Like, Outdoor)
    if (dy + ch >= 0 && dy + 82 < BAND_H) {
        spr.drawFastHLine(12, dy + 84, 296, COL_BORDER);
        spr.setTextFont(1);
        spr.setTextDatum(TL_DATUM);

        float dp = dewPoint(in.temp, in.rhum);
        fmt1(buf, sizeof(buf), dp);
        spr.setTextColor(COL_DIM, COL_CARD);
        spr.drawString("DEW", 14, dy + 91);
        spr.setTextColor(COL_TEXT, COL_CARD);
        spr.drawString(String(buf) + "C", 38, dy + 91);

        float fl = feelsLike(in.temp, in.rhum);
        fmt1(buf, sizeof(buf), fl);
        spr.setTextColor(COL_DIM, COL_CARD);
        spr.drawString("FEELS", 98, dy + 91);
        spr.setTextColor(COL_TEXT, COL_CARD);
        spr.drawString(String(buf) + "C", 134, dy + 91);

        char oT[10], oH[10];
        fmt1(oT, sizeof(oT), out.temp);
        fmt1(oH, sizeof(oH), out.rhum);
        spr.setTextDatum(TR_DATUM);
        spr.setTextColor(COL_CYAN, COL_CARD);
        spr.drawString(String("OUT ") + oT + "C / " + oH + "%", 306, dy + 91);
        spr.setTextDatum(TL_DATUM);
    }

    // Bottom gas cards (Indoor primary + Outdoor comparison)
    drawGasCard(4,   "TVOC Index", in.tvoc, out.tvoc, yOff);
    drawGasCard(162, "NOx Index",  in.nox,  out.nox,  yOff);
    drawPageDots(yOff);
}

// ---------- Page 3: Live Trend Sparklines ----------

static void renderPage3Band(const Reading& in, const Reading& out, int16_t yOff) {
    drawHeader("TRENDS", in, out, yOff);

    int slotStart = (histN < HIST) ? 0 : histHead;
    char buf[16];

    // Top card: PM2.5 Indoor vs Outdoor
    const int16_t y1 = 24, h1 = 92;
    drawCard(4, y1, 312, h1, yOff);

    float pmLo = 0.0f;
    float pmHi = max(histMax(histInPm), histMax(histOutPm));
    pmHi = max(pmHi * 1.15f, 20.0f);

    if (y1 - yOff + 22 >= 0 && y1 - yOff < BAND_H) {
        int16_t dy = y1 - yOff;
        spr.setTextFont(1);
        spr.fillCircle(14, dy + 10, 3, COL_GREEN);
        fmt1(buf, sizeof(buf), in.pm25);
        spr.setTextColor(COL_GREEN, COL_CARD);
        spr.drawString(String("PM2.5 IN ") + buf, 22, dy + 6);

        spr.fillCircle(124, dy + 10, 3, COL_CYAN);
        fmt1(buf, sizeof(buf), out.pm25);
        spr.setTextColor(COL_CYAN, COL_CARD);
        spr.drawString(String("OUT ") + buf, 132, dy + 6);

        spr.setTextDatum(TR_DATUM);
        spr.setTextColor(COL_DIM, COL_CARD);
        uint32_t spanSec = (histN > 1) ? (uint32_t)(histN - 1) * 20 : 0;
        if (spanSec < 60) snprintf(buf, sizeof(buf), "%lus", (unsigned long)spanSec);
        else              snprintf(buf, sizeof(buf), "%lum", (unsigned long)(spanSec / 60));
        spr.drawString(buf, 308, dy + 6);
        spr.setTextDatum(TL_DATUM);
    }

    // Shaded area fill for Indoor PM2.5 + 12 ug/m3 EPA threshold reference line
    drawSparkline(12, y1 + 22, 266, 58, histInPm,  histN, slotStart, pmLo, pmHi,
                  COL_GREEN, true, true, 12.0f, COL_YELLOW, yOff);
    drawSparkline(12, y1 + 22, 266, 58, histOutPm, histN, slotStart, pmLo, pmHi,
                  COL_CYAN, false, false, NAN, 0, yOff);

    if (y1 - yOff + h1 >= 0 && y1 - yOff + 18 < BAND_H) {
        int16_t dy = y1 - yOff;
        spr.setTextDatum(TR_DATUM);
        spr.setTextFont(1);
        spr.setTextColor(COL_DIM, COL_CARD);
        snprintf(buf, sizeof(buf), "%.0f", pmHi);
        spr.drawString(buf, 310, dy + 20);
        spr.drawString("0", 310, dy + 74);
        spr.setTextDatum(TL_DATUM);
    }

    // Bottom card: CO2 Indoor
    const int16_t y2 = 122, h2 = 94;
    drawCard(4, y2, 312, h2, yOff);

    float co2Lo = min(histMin(histInCo2), 400.0f);
    if (co2Lo > 350.0f) co2Lo = 350.0f;
    if (histN == 0) co2Lo = 400.0f;
    float co2Hi = max(histMax(histInCo2) * 1.1f, 1200.0f);
    uint16_t cCol = isnan(in.co2) ? COL_YELLOW : co2Color(in.co2);

    if (y2 - yOff + 22 >= 0 && y2 - yOff < BAND_H) {
        int16_t dy = y2 - yOff;
        spr.setTextFont(1);
        spr.fillCircle(14, dy + 10, 3, cCol);
        if (isnan(in.co2)) strlcpy(buf, "--", sizeof(buf));
        else snprintf(buf, sizeof(buf), "%d ppm", (int)(in.co2 + 0.5f));
        spr.setTextColor(cCol, COL_CARD);
        spr.drawString(String("CO2 IN ") + buf, 22, dy + 6);

        spr.setTextDatum(TR_DATUM);
        spr.setTextColor(COL_DIM, COL_CARD);
        snprintf(buf, sizeof(buf), "%d/%d", histN, HIST);
        spr.drawString(buf, 308, dy + 6);
        spr.setTextDatum(TL_DATUM);
    }

    // Shaded area fill + 1000 ppm ventilation threshold reference line
    drawSparkline(12, y2 + 22, 266, 60, histInCo2, histN, slotStart, co2Lo, co2Hi,
                  cCol, true, true, 1000.0f, COL_ORANGE, yOff);

    if (y2 - yOff + h2 >= 0 && y2 - yOff + 18 < BAND_H) {
        int16_t dy = y2 - yOff;
        spr.setTextDatum(TR_DATUM);
        spr.setTextFont(1);
        spr.setTextColor(COL_DIM, COL_CARD);
        snprintf(buf, sizeof(buf), "%.0f", co2Hi);
        spr.drawString(buf, 310, dy + 20);
        snprintf(buf, sizeof(buf), "%.0f", co2Lo);
        spr.drawString(buf, 310, dy + 76);
        spr.setTextDatum(TL_DATUM);
    }

    drawPageDots(yOff);
}

// ---------- Page 4: Hourly Rain Forecast ----------

static uint16_t rainProbColor(int p) {
    if (p >= 70) return COL_BLUE;
    if (p >= 40) return COL_CYAN;
    if (p >= 20) return COL_GREEN;
    return COL_TRACK;
}

static void drawWeatherIcon(int16_t x, int16_t y, int wmoCode, int16_t yOff) {
    int16_t dy = y - yOff;
    if (dy + 28 < 0 || dy >= BAND_H) return;

    if (wmoCode == 0) {
        // Clear sun
        spr.fillCircle(x + 14, dy + 14, 7, COL_YELLOW);
        spr.drawFastVLine(x + 14, dy + 2,  3, COL_YELLOW);
        spr.drawFastVLine(x + 14, dy + 23, 3, COL_YELLOW);
        spr.drawFastHLine(x + 2,  dy + 14, 3, COL_YELLOW);
        spr.drawFastHLine(x + 23, dy + 14, 3, COL_YELLOW);
    } else if (wmoCode <= 2) {
        // Partly cloudy: sun peeking behind cloud
        spr.fillCircle(x + 18, dy + 9, 5, COL_YELLOW);
        spr.fillCircle(x + 9,  dy + 15, 5, COL_SUBTEXT);
        spr.fillCircle(x + 15, dy + 13, 6, COL_SUBTEXT);
        spr.fillCircle(x + 21, dy + 16, 4, COL_SUBTEXT);
        spr.fillRect(x + 8, dy + 15, 14, 5, COL_SUBTEXT);
    } else if (wmoCode >= 51) {
        // Rain / shower / storm cloud
        uint16_t cc = (wmoCode >= 95) ? COL_DIM : COL_SUBTEXT;
        spr.fillCircle(x + 8,  dy + 11, 5, cc);
        spr.fillCircle(x + 14, dy + 9,  6, cc);
        spr.fillCircle(x + 20, dy + 12, 4, cc);
        spr.fillRect(x + 7, dy + 11, 14, 5, cc);
        if (wmoCode >= 95) {
            // Lightning bolt
            spr.drawLine(x + 14, dy + 17, x + 11, dy + 22, COL_YELLOW);
            spr.drawLine(x + 11, dy + 22, x + 16, dy + 22, COL_YELLOW);
            spr.drawLine(x + 16, dy + 22, x + 13, dy + 27, COL_YELLOW);
        } else {
            // Rain streaks
            spr.drawLine(x + 9,  dy + 18, x + 7,  dy + 24, COL_CYAN);
            spr.drawLine(x + 15, dy + 18, x + 13, dy + 25, COL_CYAN);
            spr.drawLine(x + 21, dy + 18, x + 19, dy + 24, COL_CYAN);
        }
    } else {
        // Overcast / fog cloud
        spr.fillCircle(x + 8,  dy + 14, 5, COL_DIM);
        spr.fillCircle(x + 14, dy + 12, 6, COL_DIM);
        spr.fillCircle(x + 20, dy + 15, 4, COL_DIM);
        spr.fillRect(x + 7, dy + 14, 14, 5, COL_DIM);
    }
}

static void renderPage4Band(const Reading& in, const Reading& out, int16_t yOff) {
    drawHeader("RAIN FORECAST", in, out, yOff);

    // Top summary card
    const int16_t y1 = 24, h1 = 54;
    drawCard(4, y1, 312, h1, yOff);

    int16_t dy1 = y1 - yOff;
    if (!s_fc || !s_fc->valid) {
        if (dy1 + h1 >= 0 && dy1 < BAND_H) {
            spr.setTextDatum(MC_DATUM);
            spr.setTextFont(2);
            spr.setTextColor(COL_SUBTEXT, COL_CARD);
            spr.drawString("Forecast unavailable", 160, dy1 + 20);
            spr.setTextFont(1);
            spr.setTextColor(COL_DIM, COL_CARD);
            spr.drawString("Check Wi-Fi or set WEATHER_LAT / LON", 160, dy1 + 38);
            spr.setTextDatum(TL_DATUM);
        }
        drawCard(4, 84, 312, 132, yOff);
        drawPageDots(yOff);
        return;
    }

    // Condition icon + label + city
    drawWeatherIcon(12, y1 + 12, s_fc->currentCode, yOff);
    if (dy1 + h1 >= 0 && dy1 < BAND_H) {
        spr.setFreeFont(&FreeSansBold9pt7b);
        spr.setTextDatum(TL_DATUM);
        spr.setTextColor(COL_TEXT, COL_CARD);
        spr.drawString(weatherCodeLabel(s_fc->currentCode), 46, dy1 + 11);
        resetFont();

        spr.setTextColor(COL_DIM, COL_CARD);
        const char* loc = s_fc->city[0] ? s_fc->city : "Open-Meteo · 12h";
        spr.drawString(loc, 46, dy1 + 35);

        // Right side: 6h peak rain % and total mm
        uint16_t pCol = (s_fc->maxProb6h >= 50) ? COL_CYAN : COL_GREEN;
        char buf[24];
        snprintf(buf, sizeof(buf), "%d%%", s_fc->maxProb6h);
        spr.setFreeFont(&FreeSansBold12pt7b);
        spr.setTextDatum(TR_DATUM);
        spr.setTextColor(pCol, COL_CARD);
        spr.drawString(buf, 306, dy1 + 10);
        resetFont();

        snprintf(buf, sizeof(buf), "6h peak  %.1fmm", s_fc->totalRain6h);
        spr.setTextDatum(TR_DATUM);
        spr.setTextColor(COL_SUBTEXT, COL_CARD);
        spr.drawString(buf, 306, dy1 + 36);
        spr.setTextDatum(TL_DATUM);
    }

    // Bottom hourly bar chart card
    const int16_t y2 = 84, h2 = 132;
    drawCard(4, y2, 312, h2, yOff);

    int16_t dy2 = y2 - yOff;
    if (dy2 + 22 >= 0 && dy2 < BAND_H) {
        spr.setTextFont(1);
        spr.setTextColor(COL_SUBTEXT, COL_CARD);
        spr.drawString("HOURLY RAIN PROBABILITY", 12, dy2 + 8);

        spr.setTextDatum(TR_DATUM);
        spr.setTextColor(COL_DIM, COL_CARD);
        spr.drawString("100%", 308, dy2 + 8);
        spr.setTextDatum(TL_DATUM);
    }

    // Chart area: x=14..284 (270px for 12 bars), y=y2+26..y2+108 (82px height)
    const int16_t gx = 14, gw = 266;
    const int16_t gyTop = y2 + 26, gyBot = y2 + 108, gh = gyBot - gyTop;

    // Gridlines & right Y-axis labels
    if (gyBot - yOff + 4 >= 0 && gyTop - yOff - 4 < BAND_H) {
        int16_t dTop = gyTop - yOff;
        int16_t dMid = gyTop + gh / 2 - yOff;
        int16_t dBot = gyBot - yOff;
        drawDashedHLine(gx, dTop, gw, COL_BORDER);
        drawDashedHLine(gx, dMid, gw, COL_BORDER);
        spr.drawFastHLine(gx, dBot, gw, COL_BORDER);

        spr.setTextDatum(TR_DATUM);
        spr.setTextFont(1);
        spr.setTextColor(COL_DIM, COL_CARD);
        spr.drawString("50%", 308, dMid - 3);
        spr.drawString("0%",  308, dBot - 6);
        spr.setTextDatum(TL_DATUM);
    }

    // 12 hourly bars
    int n = min(s_fc->hours, FORECAST_HOURS);
    const int16_t step = 22;  // 12 * 22 = 264 px
    const int16_t barW = 16;

    for (int i = 0; i < n; i++) {
        int p = s_fc->prob[i];
        int16_t bx = gx + i * step + 2;
        int16_t bh = max((int16_t)3, (int16_t)(p * gh / 100));
        int16_t by = gyBot - bh;
        int16_t dby = by - yOff;
        uint16_t bCol = rainProbColor(p);

        if (dby + bh >= 0 && dby < BAND_H) {
            spr.fillRoundRect(bx, dby, barW, bh, 3, bCol);
            // Bright top highlight cap for bars with real rain chance
            if (p >= 20 && bh >= 6) {
                spr.fillRoundRect(bx, dby, barW, 3, 1, COL_TEXT);
            }
        }

        // Show % label above bar if >= 20%
        if (p >= 20) {
            int16_t ly = by - 10 - yOff;
            if (ly + 10 >= 0 && ly < BAND_H) {
                char pBuf[6];
                snprintf(pBuf, sizeof(pBuf), "%d", p);
                spr.setTextDatum(MC_DATUM);
                spr.setTextFont(1);
                spr.setTextColor(COL_SUBTEXT, COL_CARD);
                spr.drawString(pBuf, bx + barW / 2, ly + 4);
                spr.setTextDatum(TL_DATUM);
            }
        }

        // Hour label underneath every 2nd bar (e.g. 16, 18, 20, ...)
        if (i % 2 == 0) {
            int16_t hy = gyBot + 6 - yOff;
            if (hy + 10 >= 0 && hy < BAND_H) {
                char hBuf[6];
                snprintf(hBuf, sizeof(hBuf), "%02d", s_fc->hourLabel[i]);
                spr.setTextDatum(MC_DATUM);
                spr.setTextFont(1);
                spr.setTextColor(COL_DIM, COL_CARD);
                spr.drawString(hBuf, bx + barW / 2, hy + 4);
                spr.setTextDatum(TL_DATUM);
            }
        }
    }

    drawPageDots(yOff);
}

// ---------- public API ----------

void uiInit() {
    tft.init();
    tft.setRotation(1);
    tft.fillScreen(COL_BG);
    tft.setTextColor(COL_TEXT);

    spr.setColorDepth(16);
    spr.createSprite(SCREEN_W, BAND_H);
}

void uiSetNames(const char* indoorName, const char* outdoorName) {
    if (indoorName && indoorName[0])   strlcpy(s_inName,  indoorName,  sizeof(s_inName));
    if (outdoorName && outdoorName[0]) strlcpy(s_outName, outdoorName, sizeof(s_outName));
}

void uiSetBrightnessMode(BrightnessMode mode) {
    s_blMode = mode;
}

void uiSetWifiRssi(int32_t rssi) {
    s_rssi = rssi;
}

void uiSetSyncing(bool syncing) {
    s_syncing = syncing;
}

void uiSetForecast(const Forecast* fc) {
    s_fc = fc;
}

void uiStatus(const char* line1, const char* line2) {
    for (int b = 0; b < BANDS; b++) {
        int16_t yOff = b * BAND_H;
        spr.fillSprite(COL_BG);

        drawCard(24, 64, 272, 112, yOff, COL_BORDER);

        int16_t dy = 64 - yOff;
        if (dy + 112 >= 0 && dy < BAND_H) {
            spr.fillRoundRect(120, dy + 14, 80, 4, 2, COL_CYAN);

            spr.setFreeFont(&FreeSansBold12pt7b);
            spr.setTextDatum(MC_DATUM);
            spr.setTextColor(COL_TEXT, COL_CARD);
            spr.drawString(line1, 160, dy + 50);

            spr.setFreeFont(&FreeSans9pt7b);
            spr.setTextColor(COL_SUBTEXT, COL_CARD);
            spr.drawString(line2, 160, dy + 84);
            resetFont();
        }

        spr.pushSprite(0, yOff);
    }
}

void uiPushHistory(const Reading& in, const Reading& out) {
    histInPm[histHead]   = in.pm25;
    histOutPm[histHead]  = out.pm25;
    histInCo2[histHead]  = in.co2;
    histOutCo2[histHead] = out.co2;
    histHead = (histHead + 1) % HIST;
    if (histN < HIST) histN++;
}

void uiRender(const Reading& in, const Reading& out) {
    for (int b = 0; b < BANDS; b++) {
        int16_t yOff = b * BAND_H;
        spr.fillSprite(COL_BG);
        switch (s_page) {
            case 0: renderPage1Band(in, out, yOff); break;
            case 1: renderPage2Band(in, out, yOff); break;
            case 2: renderPage3Band(in, out, yOff); break;
            case 3: renderPage4Band(in, out, yOff); break;
        }
        spr.pushSprite(0, yOff);
    }
}

void uiNextPage() { s_page = (s_page + 1) % PAGE_COUNT; }
void uiPrevPage() { s_page = (s_page + PAGE_COUNT - 1) % PAGE_COUNT; }
int  uiPage()     { return s_page; }
