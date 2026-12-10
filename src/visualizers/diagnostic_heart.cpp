#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Diagnostic Heart: Silky antialiased pulsing heart with classic lub-dub heartbeat
// and bass-reactive expansion. Uses 2x2 algebraic supersampling (zero sqrtf per sample)
// so the top cleft and bottom tip stay crisp and unmistakable at every size.
void drawDiagnosticHeart() {
    unsigned long now = millis();
    unsigned long cycleMs = now % 1000;
    float basePulse = 1.0f;

    // Classic lub-dub double heartbeat waveform
    if (cycleMs < 120) {
        float t = cycleMs / 120.0f;
        basePulse = 0.88f + 0.34f * sinf(t * HALF_PI);
    } else if (cycleMs < 240) {
        float t = (cycleMs - 120) / 120.0f;
        basePulse = 1.22f - 0.24f * sinf(t * HALF_PI);
    } else if (cycleMs < 360) {
        float t = (cycleMs - 240) / 120.0f;
        basePulse = 0.98f + 0.20f * sinf(t * HALF_PI);
    } else if (cycleMs < 480) {
        float t = (cycleMs - 360) / 120.0f;
        basePulse = 1.18f - 0.30f * sinf(t * HALF_PI);
    } else {
        float t = (cycleMs - 480) / 520.0f;
        basePulse = 0.88f - 0.04f * sinf(t * PI);
    }

    bool animated = LEDManager::isAnimatedMode();
    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    static float smoothedBass = 0.0f;
    if (!animated) {
        float* bands = AudioProcessor::getFrequencyBands();
        float bassVal = constrain(max(bands[0], bands[1]), 0.0f, 1.0f);
        if (bassVal > smoothedBass) {
            smoothedBass = smoothedBass * 0.50f + bassVal * 0.50f;
        } else {
            smoothedBass = smoothedBass * 0.88f + bassVal * 0.12f;
        }
    } else {
        smoothedBass *= 0.90f;
    }

    // Readable resting size (~0.56 -> crisp heart cleft & point even when quiet) up to ~1.18 on bass hits
    float baselineScale = animated ? 0.80f : (0.56f + 0.56f * smoothedBass);
    float pulseScale = baselineScale * (0.82f + 0.22f * basePulse);

    const float cx = (MATRIX_WIDTH - 1) * 0.5f;
    const float cy = (MATRIX_HEIGHT - 1) * 0.5f - 0.45f;
    const float invRx = 1.0f / (4.9f * pulseScale);
    const float invRy = 1.0f / (5.1f * pulseScale);

    // Core & rim heart colors
    CRGB heartCore, heartEdge, heartGloss;
    if (fullColor) {
        uint8_t redHi = (uint8_t)min(255, (int)(205 + 50 * max(smoothedBass, (basePulse - 0.88f) * 2.0f)));
        heartCore  = CRGB(redHi, 10, 38);
        heartEdge  = CRGB((uint8_t)(redHi * 0.78f), 2, 24);
        heartGloss = CRGB(255, 115, 145);
    } else {
        uint8_t v = (uint8_t)min(255, (int)(205 + 50 * smoothedBass));
        heartCore  = CHSV(customHue, 235, v);
        heartEdge  = CHSV(customHue, 250, (uint8_t)(v * 0.78f));
        heartGloss = CHSV(customHue, 110, 255);
    }

    // 2x2 supersampling (4 pure-algebraic samples per LED, zero sqrtf/trig -> 60+ FPS on C3 & S3!)
    static const float OFFSETS[4][2] = {
        { -0.25f, -0.25f },
        {  0.25f, -0.25f },
        { -0.25f,  0.25f },
        {  0.25f,  0.25f }
    };

    for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
        for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
            uint16_t sumR = 0, sumG = 0, sumB = 0;

            for (int s = 0; s < 4; s++) {
                float dx = ((float)x + OFFSETS[s][0] - cx) * invRx;
                float dy = ((float)y + OFFSETS[s][1] - cy) * invRy;

                float dx2 = dx * dx;
                float dy2 = dy * dy;
                float a = dx2 + dy2 - 1.0f;
                float heartVal = a * a * a - dx2 * dy2 * dy;

                if (heartVal <= 0.0f) {
                    // Plump 3D shading inside the heart: brighter center, glossy upper-left lobe glint
                    float gx = dx + 0.42f;
                    float gy = dy - 0.36f;
                    float glossD2 = gx * gx + gy * gy;
                    CRGB sc;
                    if (glossD2 < 0.09f) {
                        sc = heartGloss;
                    } else if (heartVal < -0.18f) {
                        sc = heartCore;
                    } else {
                        sc = heartEdge;
                    }
                    sumR += sc.r;
                    sumG += sc.g;
                    sumB += sc.b;
                }
            }

            leds[getLEDIndex(x, y)] = CRGB((uint8_t)(sumR >> 2),
                                           (uint8_t)(sumG >> 2),
                                           (uint8_t)(sumB >> 2));
        }
    }
}
