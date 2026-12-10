#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>

// Helper to draw a single frequency spectrum column with peak fall-off
static float peaks[MATRIX_WIDTH] = {0};
static unsigned long peakTimers[MATRIX_WIDTH] = {0};

void drawSpectrumColumn(uint8_t col, float val) {
    // Map value (0.0 to 1.0) to row height (0 to MATRIX_HEIGHT)
    float targetHeight = val * (float)MATRIX_HEIGHT;
    
    // Smooth the bar height movement
    static float barHeights[MATRIX_WIDTH] = {0};
    barHeights[col] = barHeights[col] * 0.3f + targetHeight * 0.7f;
    int currentHeight = (int)barHeights[col];

    // Peak tracking
    unsigned long now = millis();
    if (barHeights[col] >= peaks[col]) {
        peaks[col] = barHeights[col];
        peakTimers[col] = now;
    } else if (now - peakTimers[col] > 300) { // Hold peak for 300ms
        peaks[col] -= 0.25f; // Fall down slowly
        if (peaks[col] < 0) peaks[col] = 0;
    }

    // Render column
    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
        uint16_t idx = getLEDIndex(col, y);
        if (y < currentHeight) {
            if (fullColor) {
                // Gradient: Green at bottom -> Purple/Pink in middle -> Red/White at top
                uint8_t hue = 140 - (uint8_t)((y * 140) / (MATRIX_HEIGHT - 1)); // 140 (Green) down to 0 (Red)
                leds[idx] = CHSV(hue, 255, 255);
            } else {
                // Vertical brightness gradient in the chosen hue
                uint8_t bri = 110 + (y * 145) / MATRIX_HEIGHT;
                leds[idx] = CHSV(customHue, 255, bri);
            }
        } else if (y == (int)peaks[col] && y > 0) {
            // Draw peak dot
            leds[idx] = fullColor ? CRGB(180, 255, 255) : CRGB(CHSV(customHue, 90, 255));
        } else {
            // Clear empty space
            leds[idx] = CRGB::Black;
        }
    }
}

// 3. Linear Spectrum Analyzer (Left-to-Right)
void drawSpectrumLinear() {
    float* bands = AudioProcessor::getFrequencyBands();

    // Precompute column-to-band interpolation table once
    static uint8_t lowIdxLut[MATRIX_WIDTH];
    static uint8_t highIdxLut[MATRIX_WIDTH];
    static float tLut[MATRIX_WIDTH];
    static bool lutInit = false;
    if (!lutInit) {
        for (uint8_t col = 0; col < MATRIX_WIDTH; col++) {
            float bandIdx = (float)col * 6.0f / (float)(MATRIX_WIDTH - 1);
            lowIdxLut[col] = (uint8_t)floorf(bandIdx);
            highIdxLut[col] = (uint8_t)ceilf(bandIdx);
            tLut[col] = bandIdx - (float)lowIdxLut[col];
        }
        lutInit = true;
    }
    
    // Interpolate 7 frequency bands across MATRIX_WIDTH columns
    for (uint8_t col = 0; col < MATRIX_WIDTH; col++) {
        float t = tLut[col];
        float val = bands[lowIdxLut[col]] * (1.0f - t) + bands[highIdxLut[col]] * t;
        drawSpectrumColumn(col, val);
    }
}


