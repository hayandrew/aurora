#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Lava Lamp: Smooth, hypnotic metaball wax blobs drifting lazily up and down.
// Speeds up gently with sound energy, keeps rock-steady flicker-free brightness,
// and renders bright, high-contrast glowing centers inside each blob.
void drawLavaLamp() {
    struct Blob {
        float x, y;
        float r;
    };

    const float centerY = (MATRIX_HEIGHT - 1) * 0.5f;
    static Blob blobs[4] = {
        { 3.8f,  centerY, 2.25f },
        { 11.8f, centerY, 2.75f },
        { 7.6f,  centerY, 2.45f },
        { 5.6f,  centerY, 1.85f }
    };

    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = nowMs;

    // Heavily smoothed audio energy (liquid inertia) so blobs speed up gently with sound
    // without causing any brightness flicker
    bool animated = LEDManager::isAnimatedMode();
    static float smoothEnergy = 0.0f;
    if (animated) {
        smoothEnergy *= 0.95f;
    } else {
        float* bands = AudioProcessor::getFrequencyBands();
        float bass = max(bands[0], bands[1]);
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
        float raw = constrain(bass * 0.65f + envNorm * 0.40f, 0.0f, 1.0f);
        if (raw > smoothEnergy) {
            smoothEnergy = smoothEnergy * 0.68f + raw * 0.32f;
        } else {
            smoothEnergy = smoothEnergy * 0.92f + raw * 0.08f;
        }
    }

    // Calm slow lava drift when quiet in Sound mode, moving faster with music (steady brightness)
    static float timeOffset = 0.0f;
    float speed = animated ? 0.34f : (0.18f + smoothEnergy * 1.85f);
    timeOffset += speed * dt;

    blobs[0].x = 3.8f  + sinf(timeOffset * 0.75f) * 1.6f;
    blobs[0].y = centerY + cosf(timeOffset * 1.05f) * 5.8f;

    blobs[1].x = 11.8f + cosf(timeOffset * 0.58f) * 2.0f;
    blobs[1].y = centerY + sinf(timeOffset * 0.85f) * 5.4f;

    blobs[2].x = 7.6f  + sinf(timeOffset * 1.12f + 0.8f) * 2.4f;
    blobs[2].y = centerY + sinf(timeOffset * 0.68f + 1.1f) * 5.0f;

    blobs[3].x = 5.6f  + cosf(timeOffset * 0.92f + 2.1f) * 1.9f;
    blobs[3].y = centerY + cosf(timeOffset * 1.22f + 0.4f) * 6.2f;

    // Gentle, frame-rate-independent color drift (accelerates with sound)
    static float hueOffset = 0.0f;
    hueOffset += (animated ? 2.4f : (1.5f + smoothEnergy * 14.0f)) * dt;
    if (hueOffset >= 256.0f) hueOffset -= 256.0f;

    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();
    uint8_t blobHue = fullColor ? (uint8_t)hueOffset : customHue;
    uint8_t bgHue   = fullColor ? (uint8_t)(blobHue + 104) : customHue;

    CRGB bgColor = CHSV(bgHue, 240, 18);
    CRGB rimCol  = CHSV(blobHue, 248, 130);

    float radSq[4] = {
        blobs[0].r * blobs[0].r,
        blobs[1].r * blobs[1].r,
        blobs[2].r * blobs[2].r,
        blobs[3].r * blobs[3].r
    };

    for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
        for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
            float sum = 0.0f;
            for (int i = 0; i < 4; i++) {
                float dx = (float)x - blobs[i].x;
                float dy = (float)y - blobs[i].y;
                float distSq = dx * dx + dy * dy;
                if (distSq < 0.12f) distSq = 0.12f;
                sum += radSq[i] / distSq;
            }

            CRGB color;
            if (sum <= 0.62f) {
                // Calm deep liquid background
                color = bgColor;
            } else if (sum <= 1.08f) {
                // Continuous smoothstep ramp from background liquid into rich saturated wax rim
                float u = (sum - 0.62f) / 0.46f;
                u = u * u * (3.0f - 2.0f * u);
                color = blend(bgColor, rimCol, (uint8_t)(u * 255.0f));
            } else {
                // Monotonic bright rise into a high-contrast, luminous glowing blob core
                float coreT = constrain((sum - 1.08f) / 1.45f, 0.0f, 1.0f);
                // Fast ease-out curve (zero sqrtf for ESP32-C3) makes the center pop distinctly brighter
                float brightCurve = coreT * (2.0f - coreT);
                uint8_t bri = (uint8_t)constrain((int)(130.0f + brightCurve * 125.0f), 130, 255);
                // Slightly desaturate only at the hottest center so the core glows brightly with high contrast
                float hotCenter = coreT * coreT;
                uint8_t sat = (uint8_t)constrain((int)(248.0f - hotCenter * 115.0f), 125, 250);
                // Wrap-safe circular hue offset (avoids lerp8by8 rainbow glitch when blobHue wraps past 255)
                uint8_t h = fullColor ? (uint8_t)(blobHue + (uint8_t)(hotCenter * 14.0f + 0.5f)) : customHue;
                color = CHSV(h, sat, bri);
            }

            leds[getLEDIndex(x, y)] = color;
        }
    }
}
