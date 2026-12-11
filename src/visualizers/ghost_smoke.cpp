#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Ghost Smoke: Wisps of illuminated silver and pale-blue smoke rise from the bottom,
// curling around invisible air currents before thinning out and dissipating into black.
namespace {

struct SmokeWisp {
    float x;
    float y;
    float vy;
    float life;
    float maxLife;
    float radius;
    float phase;
    float tint; // 0 = cool pale blue, 1 = bright silver
};

static constexpr int MAX_WISPS = 18;
static SmokeWisp wisps[MAX_WISPS];
static float smokeField[MATRIX_HEIGHT][MATRIX_WIDTH];
static float tintField[MATRIX_HEIGHT][MATRIX_WIDTH];
static float sinLUT[256];
static bool initialized = false;
static float currentTime = 0.0f;
static float smoothEnergy = 0.0f;

static inline float fastSin(float rad) {
    // Map radians to [0, 256) using 256 / (2 * PI) = 40.7436654f
    int idx = (int)(rad * 40.7436654f) & 255;
    return sinLUT[idx];
}

static inline float fastCos(float rad) {
    int idx = ((int)(rad * 40.7436654f) + 64) & 255;
    return sinLUT[idx];
}

static void spawnWisp(SmokeWisp& w, bool randomHeight) {
    w.x = 1.5f + ((float)random(0, (MATRIX_WIDTH - 3) * 100) / 100.0f);
    w.y = randomHeight ? ((float)random(0, MATRIX_HEIGHT * 80) / 100.0f) : -0.8f;
    w.vy = 1.45f + ((float)random(0, 120) / 100.0f);
    w.maxLife = 4.5f + ((float)random(0, 320) / 100.0f);
    w.life = randomHeight ? ((float)random(0, 80) / 100.0f) * w.maxLife : 0.0f;
    w.radius = 1.35f + ((float)random(0, 95) / 100.0f);
    w.phase = (float)random(0, 628) / 100.0f;
    w.tint = (float)random(0, 100) / 100.0f;
}

static void initGhostSmoke() {
    for (int i = 0; i < 256; i++) {
        sinLUT[i] = sinf((float)i * 0.0245436926f); // 2*PI / 256
    }
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            smokeField[y][x] = 0.0f;
            tintField[y][x] = 0.5f;
        }
    }
    for (int i = 0; i < MAX_WISPS; i++) {
        spawnWisp(wisps[i], true);
    }
    initialized = true;
}

} // namespace

void drawGhostSmoke() {
    if (!initialized) {
        initGhostSmoke();
    }

    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = nowMs;

    bool animated = LEDManager::isAnimatedMode();
    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    if (!animated) {
        float* bands = AudioProcessor::getFrequencyBands();
        float airStir = max(max(bands[0], bands[1]), bands[2]);
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
        float raw = constrain(airStir * 0.60f + envNorm * 0.45f, 0.0f, 1.0f);
        float alpha = (raw > smoothEnergy) ? min(1.0f, dt * 11.0f) : min(1.0f, dt * 2.5f);
        smoothEnergy += (raw - smoothEnergy) * alpha;
    } else {
        smoothEnergy *= (1.0f - min(1.0f, dt * 2.5f));
    }

    currentTime += dt * (animated ? 1.0f : (0.45f + smoothEnergy * 2.25f));

    // Smooth exponential dissipation of lingering smoke trails
    float decay = expf(-dt * 2.35f);
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            smokeField[y][x] *= decay;
        }
    }

    // Advect and deposit curling wisps
    for (int i = 0; i < MAX_WISPS; i++) {
        SmokeWisp& w = wisps[i];
        w.life += dt;

        // Invisible multi-frequency air currents curling horizontally as smoke ascends
        float curl1 = fastSin(w.y * 0.42f - currentTime * 1.15f + w.phase);
        float curl2 = fastCos(w.x * 0.35f + w.y * 0.25f + currentTime * 0.73f);
        float speedScale = animated ? 1.0f : (0.50f + smoothEnergy * 2.25f);
        float vx = (curl1 * 1.65f + curl2 * 0.95f) * speedScale;
        float lift = w.vy * (0.85f + 0.35f * fastSin(w.x * 0.4f + currentTime * 0.9f)) * speedScale;

        w.x += vx * dt;
        w.y += lift * dt;

        // Soft horizontal wrap/nudge so wisps curl gracefully inside the frame
        if (w.x < -1.5f) w.x += (float)MATRIX_WIDTH + 3.0f;
        if (w.x > (float)MATRIX_WIDTH + 1.5f) w.x -= (float)MATRIX_WIDTH + 3.0f;

        float lifeFrac = w.life / w.maxLife;
        if (lifeFrac >= 1.0f || w.y > (float)MATRIX_HEIGHT + 2.2f) {
            spawnWisp(w, false);
            continue;
        }

        // Fade in near bottom, expand & gradually become transparent as it rises
        float fadeIn = constrain(lifeFrac * 4.5f, 0.0f, 1.0f);
        float heightFrac = constrain(w.y / (float)MATRIX_HEIGHT, 0.0f, 1.0f);
        float fadeOut = (1.0f - lifeFrac) * (1.0f - heightFrac * 0.72f);
        float density = fadeIn * fadeOut * (animated ? 0.48f : (0.34f + smoothEnergy * 0.78f));

        // Smoke spreads wider as it ascends
        float curRadius = w.radius * (0.75f + heightFrac * 1.15f);
        float invR2 = 1.0f / (curRadius * curRadius);

        int minX = max(0, (int)floorf(w.x - curRadius * 1.8f));
        int maxX = min((int)MATRIX_WIDTH - 1, (int)ceilf(w.x + curRadius * 1.8f));
        int minY = max(0, (int)floorf(w.y - curRadius * 1.8f));
        int maxY = min((int)MATRIX_HEIGHT - 1, (int)ceilf(w.y + curRadius * 1.8f));

        for (int py = minY; py <= maxY; py++) {
            float dy = (float)py - w.y;
            float dy2 = dy * dy;
            for (int px = minX; px <= maxX; px++) {
                float dx = (float)px - w.x;
                float d2 = dx * dx + dy2;
                float falloff = 1.0f - d2 * invR2 * 0.35f;
                if (falloff <= 0.0f) continue;
                float contrib = density * (falloff * falloff * falloff) * dt * 5.2f;
                if (contrib > 0.001f) {
                    float prev = smokeField[py][px];
                    float next = min(1.35f, prev + contrib);
                    float mixW = contrib / (prev + contrib + 0.0001f);
                    tintField[py][px] += (w.tint - tintField[py][px]) * mixW;
                    smokeField[py][px] = next;
                }
            }
        }
    }

    // Subtle rising mist tendrils from the base (fast LUT trig, zero powf)
    float tendrilScale = 0.42f + smoothEnergy * 0.25f;
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        float yNorm = (float)y / (float)(MATRIX_HEIGHT - 1);
        float invY = 1.0f - yNorm;
        float heightAtten = invY * (0.75f + 0.25f * invY) * tendrilScale;
        float fy = (float)y;

        for (int x = 0; x < MATRIX_WIDTH; x++) {
            float fx = (float)x;
            float warp = fastSin(fy * 0.45f - currentTime * 1.1f + fx * 0.18f) * 1.3f;
            float tendril = 0.5f + 0.5f * fastSin((fx + warp) * 0.72f + currentTime * 0.42f);
            float tendril2 = 0.5f + 0.5f * fastCos((fx - warp * 0.7f) * 0.48f - fy * 0.30f + currentTime * 0.61f);
            float prod = tendril * tendril2;
            float ambientWisp = prod * prod * (0.85f + 0.15f * prod) * heightAtten;

            float val = constrain(smokeField[y][x] + ambientWisp, 0.0f, 1.0f);
            // Soft S-curve for smoky translucency over deep black
            float lum = val * val * (1.45f - 0.45f * val);
            lum = constrain(lum, 0.0f, 1.0f);

            CRGB color;
            if (lum < 0.015f) {
                color = CRGB::Black;
            } else if (fullColor) {
                // Palette: Black -> Pale Blue -> Illuminated Silver
                float silverMix = constrain(tintField[y][x] * 0.55f + lum * 0.65f, 0.0f, 1.0f);
                // Pale ice-blue base (105, 165, 235) blending into crisp silver (225, 236, 250)
                float r = (95.0f  + 135.0f * silverMix) * lum;
                float g = (152.0f + 88.0f  * silverMix) * lum;
                float b = (228.0f + 24.0f  * silverMix) * lum;
                color = CRGB((uint8_t)constrain((int)r, 0, 255),
                             (uint8_t)constrain((int)g, 0, 255),
                             (uint8_t)constrain((int)b, 0, 255));
            } else {
                uint8_t sat = (uint8_t)constrain((int)(195.0f - lum * 135.0f), 40, 220);
                uint8_t bri = (uint8_t)constrain((int)(lum * 255.0f), 0, 255);
                color = CHSV(customHue, sat, bri);
            }
            leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = color;
        }
    }
}
