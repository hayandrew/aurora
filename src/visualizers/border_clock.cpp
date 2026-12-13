#include "visualizers.h"
#include "led_manager.h"
#include "time_manager.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>
#include <time.h>

// Border Clock: Retro-modern stacked 5x5 digits framed by an exact 60-LED perimeter
// seconds track (16 + 15 + 15 + 14 = 60 border pixels, 1 pixel per exact second!)
// with a smooth sweeping comet head and subtle AM/PM indicator in 12H mode.
namespace {

// Crisp 5x5 geometric retro-modern font (bit 4 = leftmost col, bit 0 = rightmost col)
static const uint8_t FONT_5X5[11][5] = {
    { 0x0E, 0x11, 0x11, 0x11, 0x0E }, // 0
    { 0x04, 0x0C, 0x04, 0x04, 0x0E }, // 1
    { 0x0E, 0x11, 0x06, 0x08, 0x1F }, // 2
    { 0x1E, 0x01, 0x0E, 0x01, 0x1E }, // 3
    { 0x11, 0x11, 0x1F, 0x01, 0x01 }, // 4
    { 0x1F, 0x10, 0x1E, 0x01, 0x1E }, // 5
    { 0x0F, 0x10, 0x1E, 0x11, 0x0E }, // 6
    { 0x1F, 0x01, 0x02, 0x04, 0x08 }, // 7
    { 0x0E, 0x11, 0x0E, 0x11, 0x0E }, // 8
    { 0x0E, 0x11, 0x0F, 0x01, 0x1E }, // 9
    { 0x00, 0x00, 0x0E, 0x00, 0x00 }  // 10: '-'
};

static constexpr int PERIM_LEN = (MATRIX_WIDTH >= 2 && MATRIX_HEIGHT >= 2)
    ? (2 * (MATRIX_WIDTH + MATRIX_HEIGHT) - 4)
    : 1;

// Map perimeter index 0..PERIM_LEN-1 clockwise around the outer border of MATRIX_WIDTH x MATRIX_HEIGHT,
// starting at top-center (x = MATRIX_WIDTH / 2, y = MATRIX_HEIGHT - 1) = 0s.
static void perimeterCoord(int idx, uint8_t& outX, uint8_t& outY) {
    int i = idx % PERIM_LEN;
    if (i < 0) i += PERIM_LEN;

    const int w = MATRIX_WIDTH;
    const int h = MATRIX_HEIGHT;
    const int topMid = w / 2;
    const int topRightLen = w - topMid;          // (topMid .. w-1, h-1)
    const int rightLen    = h - 1;               // (w-1, h-2 .. 0)
    const int bottomLen   = w - 1;               // (w-2 .. 0, 0)
    const int leftLen     = h - 1;               // (0, 1 .. h-1)

    if (i < topRightLen) {
        outX = (uint8_t)(topMid + i);
        outY = (uint8_t)(h - 1);
    } else if (i < topRightLen + rightLen) {
        outX = (uint8_t)(w - 1);
        outY = (uint8_t)((h - 2) - (i - topRightLen));
    } else if (i < topRightLen + rightLen + bottomLen) {
        outX = (uint8_t)((w - 2) - (i - topRightLen - rightLen));
        outY = 0;
    } else if (i < topRightLen + rightLen + bottomLen + leftLen) {
        outX = 0;
        outY = (uint8_t)(1 + (i - topRightLen - rightLen - bottomLen));
    } else {
        outX = (uint8_t)(1 + (i - topRightLen - rightLen - bottomLen - leftLen));
        outY = (uint8_t)(h - 1);
    }
}

static void drawDigit5x5(uint8_t glyphIdx, int startX, int topY, const CRGB& color) {
    if (glyphIdx > 10) return;
    for (int row = 0; row < 5; row++) {
        int py = topY - row;
        if (py < 0 || py >= MATRIX_HEIGHT) continue;
        uint8_t bits = FONT_5X5[glyphIdx][row];
        for (int col = 0; col < 5; col++) {
            if (bits & (1 << (4 - col))) {
                int px = startX + col;
                if (px >= 0 && px < MATRIX_WIDTH) {
                    leds[getLEDIndex((uint8_t)px, (uint8_t)py)] = color;
                }
            }
        }
    }
}

} // namespace

void drawBorderClock() {
    FastLED.clear();

    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();
    unsigned long nowMs = millis();

    // Warm Nixie/retro-modern amber & soft ivory palette in Full Color mode
    CRGB hourCol   = fullColor ? CRGB(255, 170, 50)  : CRGB(CHSV(customHue, 210, 255));
    CRGB minCol    = fullColor ? CRGB(245, 232, 205) : hourCol;
    CRGB trackDim  = fullColor ? CRGB(18, 12, 8)     : CRGB(CHSV(customHue, 240, 18));
    CRGB trackLit  = fullColor ? CRGB(120, 62, 16)   : CRGB(CHSV(customHue, 235, 95));
    CRGB beadCol   = fullColor ? CRGB(255, 240, 195) : CRGB(CHSV(customHue, 45, 255));
    CRGB quarterCol = fullColor ? CRGB(58, 36, 16)   : CRGB(CHSV(customHue, 225, 52));

    const int innerW   = (int)MATRIX_WIDTH - 2;
    const int gapX     = ((innerW % 2) == 0) ? 2 : 1;
    const int leftX    = 1 + (innerW - (10 + gapX)) / 2;
    const int rightX   = leftX + 5 + gapX;

    const int innerH   = (int)MATRIX_HEIGHT - 2;
    const int gapY     = 1;
    const int marginY  = (innerH - (10 + gapY)) / 2;
    const int minTopY  = 1 + marginY + 4;
    const int hourTopY = minTopY + gapY + 5;

    struct tm timeinfo;
    if (!TimeManager::getCurrentTime(timeinfo)) {
        // Sweeping perimeter bead while awaiting NTP sync
        float pos = fmodf((float)nowMs * 0.03f, (float)PERIM_LEN);
        for (int i = 0; i < PERIM_LEN; i++) {
            uint8_t px, py;
            perimeterCoord(i, px, py);
            float dist = pos - (float)i;
            if (dist < 0.0f) dist += (float)PERIM_LEN;
            CRGB col = trackDim;
            if (dist < 8.0f) {
                float w = 1.0f - (dist / 8.0f);
                col = blend(trackDim, beadCol, (uint8_t)(w * w * 255.0f));
            }
            leds[getLEDIndex(px, py)] = col;
        }
        drawDigit5x5(10, leftX,  hourTopY, hourCol);
        drawDigit5x5(10, rightX, hourTopY, hourCol);
        drawDigit5x5(10, leftX,  minTopY,  minCol);
        drawDigit5x5(10, rightX, minTopY,  minCol);
        return;
    }

    // 1. Exact 60-second perimeter track with smooth sub-second comet head
    time_t now = time(nullptr);
    static time_t lastEpochSec = 0;
    static unsigned long secStartMs = 0;
    if (now != lastEpochSec) {
        lastEpochSec = now;
        secStartMs = nowMs;
    }
    float subSec = constrain((float)(nowMs - secStartMs) * 0.001f, 0.0f, 0.999f);
    float secExact = ((float)timeinfo.tm_sec + subSec) * ((float)PERIM_LEN / 60.0f);

    for (int i = 0; i < PERIM_LEN; i++) {
        uint8_t px, py;
        perimeterCoord(i, px, py);

        bool isQuarter = (i == 0 || i == PERIM_LEN / 4 || i == PERIM_LEN / 2 || i == (PERIM_LEN * 3) / 4);
        CRGB base = isQuarter ? quarterCol : trackDim;

        // Filled progress up to current second
        CRGB col = base;
        if ((float)i < secExact) {
            float fill = constrain(secExact - (float)i, 0.0f, 1.0f);
            col = blend(base, trackLit, (uint8_t)(fill * 255.0f));
        }

        // Bright smooth comet head trailing ~3.5 steps behind the exact second position
        float behind = secExact - (float)i;
        float halfPerim = (float)PERIM_LEN * 0.5f;
        if (behind < -halfPerim) behind += (float)PERIM_LEN;
        if (behind > halfPerim)  behind -= (float)PERIM_LEN;
        if (behind >= -0.75f && behind <= 3.5f) {
            float w = (behind < 0.0f)
                          ? (1.0f + behind / 0.75f)
                          : (1.0f - behind / 3.5f);
            w = constrain(w, 0.0f, 1.0f);
            col = blend(col, beadCol, (uint8_t)(w * w * 255.0f));
        }

        leds[getLEDIndex(px, py)] = col;
    }

    // 2. Stacked crisp 5x5 digits centered inside the perimeter
    int rawHour = timeinfo.tm_hour;
    bool isPm = (rawHour >= 12);
    int hour = rawHour;
    if (!LEDManager::isClock24Hour()) {
        hour = hour % 12;
        if (hour == 0) hour = 12;
    }
    int minute = timeinfo.tm_min;

    drawDigit5x5(hour / 10,   leftX,  hourTopY, hourCol);
    drawDigit5x5(hour % 10,   rightX, hourTopY, hourCol);
    drawDigit5x5(minute / 10, leftX,  minTopY,  minCol);
    drawDigit5x5(minute % 10, rightX, minTopY,  minCol);

    // 3. Subtle AM / PM indicator pip in the middle divider row when in 12H mode
    if (!LEDManager::isClock24Hour()) {
        CRGB ampmCol = fullColor
                           ? (isPm ? CRGB(210, 105, 45) : CRGB(95, 185, 240))
                           : CRGB(CHSV(customHue, 160, 150));
        int pipX = isPm ? (MATRIX_WIDTH / 2 + (MATRIX_WIDTH % 2))
                        : ((MATRIX_WIDTH - 1) / 2 - (MATRIX_WIDTH % 2));
        int pipY = minTopY + 1;
        if (pipX >= 0 && pipX < MATRIX_WIDTH && pipY >= 0 && pipY < MATRIX_HEIGHT) {
            leds[getLEDIndex((uint8_t)pipX, (uint8_t)pipY)] = ampmCol;
        }
    }
}
