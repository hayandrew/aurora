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
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(now - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = now;

    bool animated = LEDManager::isAnimatedMode();
    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    static float smoothedBass = 0.0f;
    float pulseScale = 0.40f;
    float colorEnergy = 0.0f;

    if (!animated) {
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

        float* bands = AudioProcessor::getFrequencyBands();
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 2100.0f, 0.0f, 1.0f);
        float raw = constrain(max(bands[0], bands[1]) * 0.65f + envNorm * 0.35f, 0.0f, 1.0f);
        // Gentle noise gate + balanced curve so quiet noise stays small while music beats fill the screen
        float gated = constrain((raw - 0.09f) / 0.91f, 0.0f, 1.0f);
        float bassVal = gated * (0.68f + 0.32f * gated);
        if (bassVal > smoothedBass) {
            smoothedBass = smoothedBass * 0.50f + bassVal * 0.50f;
        } else {
            smoothedBass = smoothedBass * 0.88f + bassVal * 0.12f;
        }

        // Small crisp default (~4px wide), expanding to fill the entire panel on strong beats
        float baselineScale = 0.36f + 1.06f * smoothedBass;
        pulseScale = baselineScale * (0.82f + 0.22f * basePulse);
        colorEnergy = constrain(max(smoothedBass, (basePulse - 0.88f) * 2.0f), 0.0f, 1.0f);
    } else {
        // Dynamic autonomous heartbeat: cycles organically across Small, Medium, and Big
        // full-panel beats with expressive lub-dub expansion and matching tempo shifts.
        smoothedBass *= max(0.0f, 1.0f - dt * 6.0f);

        static uint8_t animTier = 2;          // 0 = Small, 1 = Medium, 2 = Big (start bold)
        static uint8_t animBeatsLeft = 2;
        static float animTargetEnergy = 0.94f;
        static float animEnergy = 0.55f;
        static float animBeatPhase = 0.0f;

        static const float TIER_MIN[3] = { 0.04f, 0.42f, 0.84f };
        static const float TIER_MAX[3] = { 0.15f, 0.60f, 1.00f };

        // Tempo breathes with intensity (~55 BPM when small -> ~80 BPM when pounding big)
        float beatsPerSec = 0.90f + animEnergy * 0.42f;
        animBeatPhase += dt * beatsPerSec;
        if (animBeatPhase >= 1.0f) {
            animBeatPhase -= 1.0f;
            if (animBeatsLeft > 0) animBeatsLeft--;
            if (animBeatsLeft == 0) {
                // Always switch to a visibly different size tier (big -> small -> medium, etc.)
                animTier = (uint8_t)((animTier + 1 + (random(0, 2))) % 3);
                animBeatsLeft = (random(0, 100) < 55) ? 1 : 2;
            }
            float lo = TIER_MIN[animTier];
            float hi = TIER_MAX[animTier];
            animTargetEnergy = lo + ((float)random(0, 101)) * 0.01f * (hi - lo);
        }

        // Smooth, snappy transition between Small / Medium / Big sizes
        float easeRate = (animTargetEnergy > animEnergy) ? 6.5f : 4.5f;
        animEnergy += (animTargetEnergy - animEnergy) * min(1.0f, dt * easeRate);

        // Expressive lub-dub waveform normalized to [-0.08, 1.0]
        float p = animBeatPhase;
        float lubDub = 0.0f;
        if (p < 0.13f) {
            lubDub = sinf((p / 0.13f) * HALF_PI);                        // strong "lub" surge
        } else if (p < 0.25f) {
            lubDub = 1.0f - 0.72f * sinf(((p - 0.13f) / 0.12f) * HALF_PI); // quick recoil
        } else if (p < 0.37f) {
            lubDub = 0.28f + 0.52f * sinf(((p - 0.25f) / 0.12f) * HALF_PI); // crisp "dub" pop
        } else if (p < 0.54f) {
            lubDub = 0.80f * (1.0f - sinf(((p - 0.37f) / 0.17f) * HALF_PI)); // smooth relax
        } else {
            lubDub = -0.08f * sinf(((p - 0.54f) / 0.46f) * PI);          // subtle diastolic rest
        }

        // Full dynamic size range: ~4px small heart up to ~15px full-panel pounding heart
        float restScale = 0.34f + 0.78f * animEnergy;
        float kickAmp = 0.14f + 0.24f * animEnergy;
        pulseScale = max(0.32f, restScale + kickAmp * lubDub);
        colorEnergy = constrain(animEnergy * 0.65f + max(0.0f, lubDub) * 0.55f, 0.0f, 1.0f);
    }

    const float minDim = (float)min((int)MATRIX_WIDTH, (int)MATRIX_HEIGHT);
    const float cx = (MATRIX_WIDTH - 1) * 0.5f;
    const float cy = (MATRIX_HEIGHT - 1) * 0.5f - 0.25f;
    const float invRx = 1.0f / (minDim * 0.275f * pulseScale);
    const float invRy = 1.0f / (minDim * 0.290f * pulseScale);

    // Core & rim heart colors
    CRGB heartCore, heartEdge, heartGloss;
    if (fullColor) {
        uint8_t redHi = (uint8_t)min(255, (int)(185 + 70 * colorEnergy));
        heartCore  = CRGB(redHi, 4, 4);
        heartEdge  = CRGB((uint8_t)(redHi * 0.75f), 0, 2);
        heartGloss = CRGB((uint8_t)min(255, (int)(195 + 60 * colorEnergy)), 22, 16);
    } else {
        uint8_t v = (uint8_t)min(255, (int)(185 + 70 * colorEnergy));
        heartCore  = CHSV(customHue, 235, v);
        heartEdge  = CHSV(customHue, 250, (uint8_t)(v * 0.78f));
        heartGloss = CHSV(customHue, 190, (uint8_t)(v * 0.92f));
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
                // Deepen the top center cleft so even the tiny default heart stays crisp on 16x16 & 15x17
                float dyAdj = (dy > 0.0f) ? (dy + 0.34f / (1.0f + dx2 * 7.5f)) : dy;
                float dy2 = dyAdj * dyAdj;
                float a = dx2 + dy2 - 1.0f;
                float heartVal = a * a * a - dx2 * dy2 * dyAdj;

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
