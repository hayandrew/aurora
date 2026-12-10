#include "visualizers.h"
#include "led_manager.h"
#include "time_manager.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>
#include <time.h>

// Binary Clock: Classic BCD (Binary-Coded Decimal) glowing 2x2 LED block clock.
// 6 columns arranged as [H1 H0] [M1 M0] [S1 S0] with dim unlit bit sockets for instant
// readability and smooth bit fade transitions. Supports 12H/24H and Custom Hue.
namespace {

// Horizontal start X for each of the 6 BCD columns (each 2px wide, 1px gap between HH / MM / SS):
//   H1: x=1..2,  H0: x=3..4   | gap x=5
//   M1: x=6..7,  M0: x=8..9   | gap x=10
//   S1: x=11..12, S0: x=13..14
static const uint8_t COL_X[6] = { 1, 3, 6, 8, 11, 13 };

// Vertical bottom Y for each of the 4 binary rows (each 2px tall, 2px gap between rows, symmetric y=1..14):
//   bit 0 (1): y=1..2
//   bit 1 (2): y=5..6
//   bit 2 (4): y=9..10
//   bit 3 (8): y=13..14
static const uint8_t ROW_Y[4] = { 1, 5, 9, 13 };

// Smooth per-bit brightness state (0.0 .. 1.0) so bits fade gracefully when seconds tick
static float bitLevel[6][4] = {{0.0f}};

static void drawBlock2x2(uint8_t x, uint8_t y, const CRGB& col) {
    leds[getLEDIndex(x,     y)]     = col;
    leds[getLEDIndex(x + 1, y)]     = col;
    leds[getLEDIndex(x,     y + 1)] = col;
    leds[getLEDIndex(x + 1, y + 1)] = col;
}

} // namespace

void drawBinaryClock() {
    FastLED.clear();

    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = nowMs;

    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();
    bool is24h = LEDManager::isClock24Hour();

    // Valid number of BCD bits per column: H1(1 in 12H / 2 in 24H), H0(4), M1(3), M0(4), S1(3), S0(4)
    uint8_t maxBits[6] = { (uint8_t)(is24h ? 2 : 1), 4, 3, 4, 3, 4 };

    // Distinct, rich column colors (subtle tens vs ones contrast so paired columns read cleanly)
    CRGB colLit[6];
    CRGB colDim[6];
    if (fullColor) {
        colLit[0] = CRGB(255, 135, 30);  // H1: Deep Amber
        colLit[1] = CRGB(255, 200, 55);  // H0: Warm Gold
        colLit[2] = CRGB(25, 185, 235);  // M1: Ocean Cyan
        colLit[3] = CRGB(105, 235, 255); // M0: Bright Ice Cyan
        colLit[4] = CRGB(175, 65, 245);  // S1: Vivid Violet
        colLit[5] = CRGB(250, 95, 205);  // S0: Luminous Magenta

        colDim[0] = CRGB(22, 12, 3);
        colDim[1] = CRGB(26, 18, 4);
        colDim[2] = CRGB(4, 18, 24);
        colDim[3] = CRGB(6, 22, 26);
        colDim[4] = CRGB(16, 6, 24);
        colDim[5] = CRGB(24, 8, 20);
    } else {
        // Uniform full brightness across all 6 columns in Hue mode, with subtle HH/MM/SS hue steps
        uint8_t hH = customHue;
        uint8_t hM = (uint8_t)(customHue + 18);
        uint8_t hS = (uint8_t)(customHue - 18);
        colLit[0] = CHSV(hH, 220, 255);
        colLit[1] = CHSV(hH, 220, 255);
        colLit[2] = CHSV(hM, 220, 255);
        colLit[3] = CHSV(hM, 220, 255);
        colLit[4] = CHSV(hS, 220, 255);
        colLit[5] = CHSV(hS, 220, 255);

        for (int c = 0; c < 6; c++) {
            uint8_t dh = (c < 2) ? hH : ((c < 4) ? hM : hS);
            colDim[c] = CHSV(dh, 245, 22);
        }
    }

    struct tm timeinfo;
    if (!TimeManager::getCurrentTime(timeinfo)) {
        // Gentle scanning wave across the 6 columns while awaiting NTP sync
        float wavePos = fmodf((float)nowMs * 0.004f, 6.0f);
        for (int c = 0; c < 6; c++) {
            float d = fabsf((float)c - wavePos);
            float pulse = constrain(1.0f - d * 0.55f, 0.0f, 1.0f);
            for (int b = 0; b < maxBits[c]; b++) {
                CRGB col = blend(colDim[c], colLit[c], (uint8_t)(pulse * 180.0f));
                drawBlock2x2(COL_X[c], ROW_Y[b], col);
            }
        }
        return;
    }

    int hour = timeinfo.tm_hour;
    if (!is24h) {
        hour = hour % 12;
        if (hour == 0) hour = 12;
    }
    uint8_t digits[6] = {
        (uint8_t)(hour / 10),
        (uint8_t)(hour % 10),
        (uint8_t)(timeinfo.tm_min / 10),
        (uint8_t)(timeinfo.tm_min % 10),
        (uint8_t)(timeinfo.tm_sec / 10),
        (uint8_t)(timeinfo.tm_sec % 10)
    };

    // Smoothly interpolate each bit block (snappy ~160ms fade-in / ~220ms fade-out)
    float riseRate = min(1.0f, dt * 7.5f);
    float fallRate = min(1.0f, dt * 5.2f);

    for (int c = 0; c < 6; c++) {
        for (int b = 0; b < maxBits[c]; b++) {
            bool on = ((digits[c] >> b) & 1) != 0;
            float target = on ? 1.0f : 0.0f;
            float rate = on ? riseRate : fallRate;
            bitLevel[c][b] += (target - bitLevel[c][b]) * rate;
            if (fabsf(target - bitLevel[c][b]) < 0.01f) {
                bitLevel[c][b] = target;
            }

            uint8_t mix = (uint8_t)constrain((int)(bitLevel[c][b] * 255.0f), 0, 255);
            CRGB col = blend(colDim[c], colLit[c], mix);
            drawBlock2x2(COL_X[c], ROW_Y[b], col);
        }
    }

    // Subtle divider pips at x=5 and x=10 (centered vertically at y=7..8) to visually group HH : MM : SS
    uint8_t sepBri = 26;
    CRGB sepCol = fullColor ? CRGB(sepBri, sepBri, sepBri + 10) : CRGB(CHSV(customHue, 200, sepBri));
    leds[getLEDIndex(5,  7)] = sepCol;
    leds[getLEDIndex(5,  8)] = sepCol;
    leds[getLEDIndex(10, 7)] = sepCol;
    leds[getLEDIndex(10, 8)] = sepCol;
}
