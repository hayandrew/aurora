#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>

// 11. Digital Rain (Neon green matrix rain whose speed scales with audio volume)
static float getAnimatedRainTempo() {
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

void drawDigitalRain() {
    static float rainY[MATRIX_WIDTH] = {0};
    static float rainSpeed[MATRIX_WIDTH] = {0};
    static uint8_t initDone = 0;
    
    if (!initDone) {
        for (int i = 0; i < MATRIX_WIDTH; i++) {
            rainY[i] = random(0, MATRIX_HEIGHT);
            rainSpeed[i] = 0.08f + random(4, 12) / 100.0f;
        }
        initDone = 1;
    }
    
    bool animated = LEDManager::isAnimatedMode();
    float tempo = animated ? getAnimatedRainTempo() : 1.0f;
    float speedScale = animated ? (0.35f * tempo) : 1.0f;

    // Fade display down proportionally to drop speed to keep trails clean and consistent
    uint8_t fadeAmt = animated ? (uint8_t)constrain((int)roundf(16.0f * tempo), 7, 16) : 45;
    for (int i = 0; i < NUM_LEDS; i++) {
        leds[i].fadeToBlackBy(fadeAmt);
    }
    
    float env = AudioProcessor::getVolumeEnvelope();
    // Speed multiplier driven by audio envelope
    float speedMult = (1.0f + (env / 2500.0f) * 1.8f) * speedScale;
    
    for (int x = 0; x < MATRIX_WIDTH; x++) {
        rainY[x] -= rainSpeed[x] * speedMult;
        if (rainY[x] < 0) {
            rainY[x] = MATRIX_HEIGHT - 1;
            rainSpeed[x] = 0.06f + random(3, 10) / 100.0f;
        }
        
        int headY = (int)rainY[x];
        if (headY >= 0 && headY < MATRIX_HEIGHT) {
            if (LEDManager::isActiveFullColor()) {
                // Neon cyan-green palette
                uint8_t hue = 96 + random(0, 32);
                leds[getLEDIndex(x, headY)] = CHSV(hue, 255, 255);
            } else {
                uint8_t customHue = LEDManager::getActiveHue();
                uint8_t sat = (random(0, 4) == 0) ? 185 : 255; // Subtle bright glint on occasional drops
                leds[getLEDIndex(x, headY)] = CHSV(customHue, sat, 255);
            }
        }
    }
}
