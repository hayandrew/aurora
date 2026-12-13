#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>

// 9. Rainbow Wave (Swirling rainbow whose speed is driven by audio intensity)
static float getAnimatedWaveTempo() {
    static unsigned long lastMs = 0;
    static unsigned long nextTargetMs = 0;
    static float tempo = 0.72f;
    static float targetTempo = 0.72f;

    unsigned long now = millis();
    float dt = (lastMs == 0) ? 0.016f : (float)(now - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = now;

    if (now >= nextTargetMs) {
        float r = (float)(esp_random() & 0xFFFF) / 65535.0f;
        targetTempo = 0.38f + r * 0.62f; // 38% .. 100% of max Animated speed
        nextTargetMs = now + 2600 + (esp_random() % 3800);
    }
    tempo += (targetTempo - tempo) * min(1.0f, dt * 0.70f);
    return tempo;
}

void drawRainbowWave() {
    static float hueOffset = 0;
    float* bands = AudioProcessor::getFrequencyBands();
    // Use the max of Sub-Bass (band 0) and Bass (band 1) to track the beat
    float bassVal = max(bands[0], bands[1]);
    
    // Modulate wave rotation speed based on the quadratic bass value
    float speed;
    if (LEDManager::isAnimatedMode()) {
        speed = (0.70f + (bassVal * bassVal) * 6.0f) * 0.22f * getAnimatedWaveTempo();
    } else {
        // Gentle slow default swirl at rest (0.28), scaling smoothly up to ~4.8 on strong beats
        speed = 0.28f + (bassVal * bassVal) * 4.5f;
    }
    hueOffset += speed;
    if (hueOffset >= 256.0f) hueOffset -= 256.0f;

    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
        for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
            // Use 3D Simplex Noise (x, y, time) to warp the color gradient into organic swirling clouds
            uint8_t warp = inoise8(x * 50, y * 50, (uint16_t)(hueOffset * 10));
            if (fullColor) {
                uint8_t hue = (uint8_t)(x * 5 + y * 5 + warp + hueOffset);
                leds[getLEDIndex(x, y)] = CHSV(hue, 255, 255);
            } else {
                // Modulate wave brightness and crest highlights in the chosen single hue
                uint8_t waveVal = sin8((uint8_t)(x * 10 + y * 10 + warp + hueOffset));
                uint8_t v = scale8(waveVal, 215) + 40;
                uint8_t s = (waveVal > 210) ? (uint8_t)(255 - (waveVal - 210) * 2) : 255;
                leds[getLEDIndex(x, y)] = CHSV(customHue, s, v);
            }
        }
    }
}
