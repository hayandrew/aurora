#include "visualizers.h"
#include "led_manager.h"
#include "time_manager.h"
#include "project_config.h"
#include <FastLED.h>

// Bold 7x7 geometric pixel font (bit 6 = leftmost col 0, bit 0 = rightmost col 6)
// Four 7x7 digits + 2px center cross gap fill the 16x16 matrix symmetrically:
//   Hours   (top):    x = 0..6, 9..15 | y = 9..15
//   Minutes (bottom): x = 0..6, 9..15 | y = 0..6
static const uint8_t FONT_7X7[11][7] = {
    { 0x3E, 0x63, 0x63, 0x63, 0x63, 0x63, 0x3E }, // 0
    { 0x0C, 0x1C, 0x0C, 0x0C, 0x0C, 0x0C, 0x3F }, // 1
    { 0x3E, 0x63, 0x03, 0x1E, 0x30, 0x60, 0x7F }, // 2
    { 0x3E, 0x63, 0x03, 0x1E, 0x03, 0x63, 0x3E }, // 3
    { 0x0E, 0x1E, 0x36, 0x66, 0x7F, 0x06, 0x06 }, // 4
    { 0x7F, 0x60, 0x7E, 0x03, 0x03, 0x63, 0x3E }, // 5
    { 0x3E, 0x60, 0x7E, 0x63, 0x63, 0x63, 0x3E }, // 6
    { 0x7F, 0x63, 0x06, 0x0C, 0x18, 0x18, 0x18 }, // 7
    { 0x3E, 0x63, 0x63, 0x3E, 0x63, 0x63, 0x3E }, // 8
    { 0x3E, 0x63, 0x63, 0x3F, 0x03, 0x63, 0x3E }, // 9
    { 0x00, 0x00, 0x00, 0x3E, 0x00, 0x00, 0x00 }  // 10: '-' (syncing placeholder)
};

static void drawDigit7x7(uint8_t glyphIdx, int startX, int topY, const CRGB& color) {
    if (glyphIdx > 10) return;
    for (int row = 0; row < 7; row++) {
        int py = topY - row;
        if (py < 0 || py >= MATRIX_HEIGHT) continue;
        uint8_t rowBits = FONT_7X7[glyphIdx][row];
        for (int col = 0; col < 7; col++) {
            if (rowBits & (1 << (6 - col))) {
                int px = startX + col;
                if (px >= 0 && px < MATRIX_WIDTH) {
                    leds[getLEDIndex(px, py)] = color;
                }
            }
        }
    }
}

void drawClock() {
    FastLED.clear();

    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();
    struct tm timeinfo;

    const int gapX = (MATRIX_WIDTH >= 16) ? 2 : 1;
    const int totalW = 14 + gapX;
    const int leftX = ((int)MATRIX_WIDTH - totalW) / 2;
    const int rightX = leftX + 7 + gapX;
    const int hourTopY = MATRIX_HEIGHT - 1;
    const int minTopY = 6;

    if (!TimeManager::getCurrentTime(timeinfo)) {
        // Pulsing '--' / '--' placeholder while awaiting initial NTP/API sync
        float pulse = (sinf(millis() / 300.0f) + 1.0f) * 0.5f;
        uint8_t bri = (uint8_t)(40 + pulse * 140.0f);
        CRGB syncColor = fullColor
                             ? CRGB(bri / 2, (uint8_t)(bri * 0.8f), bri)
                             : CRGB(CHSV(customHue, 220, bri));
        drawDigit7x7(10, leftX,  hourTopY, syncColor);
        drawDigit7x7(10, rightX, hourTopY, syncColor);
        drawDigit7x7(10, leftX,  minTopY,  syncColor);
        drawDigit7x7(10, rightX, minTopY,  syncColor);
        return;
    }

    int hour = timeinfo.tm_hour;
    if (!LEDManager::isClock24Hour()) {
        hour = hour % 12;
        if (hour == 0) hour = 12;
    }
    int minute = timeinfo.tm_min;

    // Distinct hour (top) vs minute (bottom) colors in Full Color mode,
    // slowly shifting complementary hues in Animated mode,
    // and tonal single-hue HSV shading when Full Color is disabled
    CRGB hourColor;
    CRGB minuteColor;
    if (!fullColor) {
        hourColor   = CRGB(CHSV(customHue, 235, 255));
        minuteColor = hourColor;
    } else if (LEDManager::isAnimatedMode()) {
        static float animClockHue = 135.0f;
        animClockHue += 0.12f;
        if (animClockHue >= 256.0f) animClockHue -= 256.0f;
        uint8_t h1 = (uint8_t)animClockHue;
        uint8_t h2 = (uint8_t)(h1 + 72);
        hourColor   = CHSV(h1, 180, 255);
        minuteColor = CHSV(h2, 210, 255);
    } else {
        hourColor   = CRGB(150, 240, 255); // Crisp Ice Cyan
        minuteColor = CRGB(165, 105, 255); // Aurora Violet
    }

    // Top row: Hours (stacked square top half)
    drawDigit7x7(hour / 10,   leftX,  hourTopY, hourColor);
    drawDigit7x7(hour % 10,   rightX, hourTopY, hourColor);

    // Bottom row: Minutes (stacked square bottom half)
    drawDigit7x7(minute / 10, leftX,  minTopY,  minuteColor);
    drawDigit7x7(minute % 10, rightX, minTopY,  minuteColor);

    // Clear 1-second breathing pulse in the center cross gap
    float secPhase = (float)(millis() % 1000) / 1000.0f;
    float breath = 0.5f - 0.5f * cosf(secPhase * 6.2831853f);
    uint8_t dotBri = (uint8_t)(55 + breath * 195.0f);
    CRGB dotColor = fullColor
                        ? CHSV(165, 150, dotBri)
                        : CRGB(CHSV(customHue, 165, dotBri));
    const int cx0 = (MATRIX_WIDTH - 1) / 2;
    const int cx1 = MATRIX_WIDTH / 2;
    const int cy0 = (MATRIX_HEIGHT - 1) / 2;
    const int cy1 = MATRIX_HEIGHT / 2;
    for (int x = cx0; x <= cx1; x++) {
        for (int y = cy0; y <= cy1; y++) {
            if (x >= 0 && x < MATRIX_WIDTH && y >= 0 && y < MATRIX_HEIGHT) {
                leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = dotColor;
            }
        }
    }
}
