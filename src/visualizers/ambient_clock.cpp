#include "visualizers.h"
#include "led_manager.h"
#include "time_manager.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>
#include <time.h>

// Ambient Clock: Crisp floating 5x6 digital digits over a calm, slowly shifting
// aurora gradient backdrop, paired with a smooth sweeping seconds bar along the bottom.
// Respects 12H/24H format, timezone, and per-mode Full Color / Custom Hue settings.
namespace {

// Clean 5x6 rounded geometric pixel font (bit 4 = leftmost col, bit 0 = rightmost col)
static const uint8_t FONT_5X6[11][6] = {
    { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x0E }, // 0
    { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x0E }, // 1
    { 0x0E, 0x11, 0x02, 0x04, 0x08, 0x1F }, // 2
    { 0x0E, 0x11, 0x06, 0x01, 0x11, 0x0E }, // 3
    { 0x02, 0x06, 0x0A, 0x1F, 0x02, 0x02 }, // 4
    { 0x1F, 0x10, 0x1E, 0x01, 0x11, 0x0E }, // 5
    { 0x0E, 0x10, 0x1E, 0x11, 0x11, 0x0E }, // 6
    { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08 }, // 7
    { 0x0E, 0x11, 0x0E, 0x11, 0x11, 0x0E }, // 8
    { 0x0E, 0x11, 0x0F, 0x01, 0x11, 0x0E }, // 9
    { 0x00, 0x00, 0x0E, 0x00, 0x00, 0x00 }  // 10: '-'
};

// Dim a soft shadow ring immediately around digit pixels so floating digits pop cleanly off the aurora
static void drawDigit5x6WithHalo(uint8_t glyphIdx, int startX, int topY, const CRGB& color) {
    if (glyphIdx > 10) return;

    // Pass 1: Subtle dark halo around lit pixels for effortless legibility
    for (int row = 0; row < 6; row++) {
        uint8_t bits = FONT_5X6[glyphIdx][row];
        int py = topY - row;
        for (int col = 0; col < 5; col++) {
            if (!(bits & (1 << (4 - col)))) continue;
            int px = startX + col;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    if (dx == 0 && dy == 0) continue;
                    int nx = px + dx;
                    int ny = py + dy;
                    if (nx >= 0 && nx < MATRIX_WIDTH && ny >= 1 && ny < MATRIX_HEIGHT) {
                        leds[getLEDIndex((uint8_t)nx, (uint8_t)ny)].nscale8(150);
                    }
                }
            }
        }
    }

    // Pass 2: Crisp glowing digit pixels
    for (int row = 0; row < 6; row++) {
        uint8_t bits = FONT_5X6[glyphIdx][row];
        int py = topY - row;
        if (py < 0 || py >= MATRIX_HEIGHT) continue;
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

void drawAmbientClock() {
    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = nowMs;

    static float auroraPhase = 0.0f;
    auroraPhase += dt * 0.35f;

    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    // 1. Calm, flicker-free aurora horizon backdrop
    for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
        float fx = (float)x / (float)(MATRIX_WIDTH - 1);
        for (uint8_t y = 1; y < MATRIX_HEIGHT; y++) {
            float fy = (float)(y - 1) / (float)(MATRIX_HEIGHT - 2);
            float wave = 0.5f + 0.5f * sinf(fx * 3.1f + auroraPhase + sinf(fy * 2.4f - auroraPhase * 0.6f));
            float horizon = 0.5f + 0.5f * cosf((fy - 0.5f) * 2.6f);

            uint8_t bri = (uint8_t)constrain((int)(24.0f + (wave * 0.65f + horizon * 0.35f) * 38.0f), 20, 68);
            uint8_t hue;
            uint8_t sat;
            if (fullColor) {
                // Smoothly flows across aurora teal -> sapphire -> deep violet
                hue = (uint8_t)(128.0f + fy * 46.0f + wave * 28.0f + sinf(auroraPhase * 0.3f) * 18.0f);
                sat = 225;
            } else {
                hue = (uint8_t)(customHue + (int8_t)((wave - 0.5f) * 20.0f));
                sat = 235;
            }
            leds[getLEDIndex(x, y)] = CHSV(hue, sat, bri);
        }
    }

    // Clear bottom row (y = 0) for the crisp seconds progress edge
    for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
        leds[getLEDIndex(x, 0)] = CRGB::Black;
    }

    struct tm timeinfo;
    CRGB hourCol = fullColor ? CRGB(255, 250, 240) : CRGB(CHSV(customHue, 85, 255));
    CRGB minCol  = fullColor ? CRGB(185, 240, 255) : hourCol;

    const int gapX   = ((MATRIX_WIDTH % 2) == 0) ? 2 : 1;
    const int leftX  = ((int)MATRIX_WIDTH - (10 + gapX)) / 2;
    const int rightX = leftX + 5 + gapX;

    const int availH   = (int)MATRIX_HEIGHT - 1; // y = 1 .. MATRIX_HEIGHT - 1 (above seconds bar)
    const int gapY     = ((availH % 2) == 0) ? 2 : 1;
    const int marginY  = (availH - (12 + gapY)) / 2;
    const int minTopY  = 1 + marginY + 5;
    const int hourTopY = minTopY + gapY + 6;

    if (!TimeManager::getCurrentTime(timeinfo)) {
        float pulse = 0.5f + 0.5f * sinf((float)nowMs * 0.004f);
        CRGB syncCol = hourCol;
        syncCol.nscale8((uint8_t)(90 + pulse * 165.0f));
        drawDigit5x6WithHalo(10, leftX,  hourTopY, syncCol);
        drawDigit5x6WithHalo(10, rightX, hourTopY, syncCol);
        drawDigit5x6WithHalo(10, leftX,  minTopY,  syncCol);
        drawDigit5x6WithHalo(10, rightX, minTopY,  syncCol);
        return;
    }

    int hour = timeinfo.tm_hour;
    if (!LEDManager::isClock24Hour()) {
        hour = hour % 12;
        if (hour == 0) hour = 12;
    }
    int minute = timeinfo.tm_min;

    // 2. Floating crisp stacked 5x6 digits centered above the seconds bar
    drawDigit5x6WithHalo(hour / 10,   leftX,  hourTopY, hourCol);
    drawDigit5x6WithHalo(hour % 10,   rightX, hourTopY, hourCol);
    drawDigit5x6WithHalo(minute / 10, leftX,  minTopY,  minCol);
    drawDigit5x6WithHalo(minute % 10, rightX, minTopY,  minCol);

    // 3. Smooth sub-pixel sweeping seconds progress bar along bottom edge (y = 0)
    time_t now = time(nullptr);
    static time_t lastEpochSec = 0;
    static unsigned long secStartMs = 0;
    if (now != lastEpochSec) {
        lastEpochSec = now;
        secStartMs = nowMs;
    }
    float subSec = constrain((float)(nowMs - secStartMs) * 0.001f, 0.0f, 0.999f);
    float secProgress = ((float)timeinfo.tm_sec + subSec) / 60.0f;
    float barEnd = secProgress * (float)MATRIX_WIDTH; // 0.0 .. 16.0

    CRGB barCol = fullColor ? CRGB(90, 230, 255) : CRGB(CHSV(customHue, 195, 220));
    CRGB tipCol = fullColor ? CRGB(255, 250, 240) : CRGB(CHSV(customHue, 55, 255));
    CRGB trackCol = fullColor ? CRGB(10, 18, 28) : CRGB(CHSV(customHue, 240, 20));

    for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
        float fill = constrain(barEnd - (float)x, 0.0f, 1.0f);
        CRGB col = trackCol;
        if (fill > 0.01f) {
            col = blend(trackCol, barCol, (uint8_t)(fill * 210.0f));
        }
        float tipDist = fabsf((float)x - (barEnd - 0.5f));
        if (tipDist < 1.15f) {
            float tW = 1.0f - (tipDist / 1.15f);
            col = blend(col, tipCol, (uint8_t)(tW * tW * 255.0f));
        }
        leds[getLEDIndex(x, 0)] = col;
    }
}
