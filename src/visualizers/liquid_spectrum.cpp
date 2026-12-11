#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Liquid Spectrum: Iridescent oil-on-water thin-film interference patterns.
// Domain-warped bands slowly stretch, twist, and dissolve into one another without
// any recognizable repeating pattern. Palette: Petrol blue, magenta, emerald, gold.
namespace {

static float flowTime = 0.0f;
static float smoothEnergy = 0.0f;

static CRGB sampleOilPalette(float phase, float sheen, bool fullColor, uint8_t customHue) {
    // Wrap phase smoothly into [0, 1)
    phase = phase - floorf(phase);
    sheen = constrain(sheen, 0.0f, 1.0f);

    if (!fullColor) {
        uint8_t h = (uint8_t)(customHue + (int)(sinf(phase * 6.2831853f) * 38.0f));
        uint8_t s = (uint8_t)constrain((int)(245.0f - sheen * 55.0f), 140, 255);
        uint8_t v = (uint8_t)constrain((int)(45.0f + sheen * 210.0f), 0, 255);
        return CHSV(h, s, v);
    }

    // 5-stop cyclic iridescent oil-slick palette:
    //   0.00 -> Deep Petrol Blue  (8, 72, 118)
    //   0.24 -> Vivid Emerald     (12, 205, 138)
    //   0.48 -> Iridescent Gold   (248, 198, 36)
    //   0.74 -> Rich Magenta      (226, 28, 168)
    //   1.00 -> Deep Petrol Blue  (8, 72, 118)
    struct Stop { float pos; float r; float g; float b; };
    static const Stop STOPS[5] = {
        { 0.00f,   8.0f,  72.0f, 118.0f }, // Petrol blue
        { 0.24f,  12.0f, 205.0f, 138.0f }, // Emerald
        { 0.48f, 248.0f, 198.0f,  36.0f }, // Gold
        { 0.74f, 226.0f,  28.0f, 168.0f }, // Magenta
        { 1.00f,   8.0f,  72.0f, 118.0f }  // Petrol blue wrap
    };

    float r = 8.0f, g = 72.0f, b = 118.0f;
    for (int i = 0; i < 4; i++) {
        if (phase >= STOPS[i].pos && phase <= STOPS[i + 1].pos) {
            float t = (phase - STOPS[i].pos) / (STOPS[i + 1].pos - STOPS[i].pos);
            // Smoothstep for silky liquid color transitions
            t = t * t * (3.0f - 2.0f * t);
            r = STOPS[i].r + (STOPS[i + 1].r - STOPS[i].r) * t;
            g = STOPS[i].g + (STOPS[i + 1].g - STOPS[i].g) * t;
            b = STOPS[i].b + (STOPS[i + 1].b - STOPS[i].b) * t;
            break;
        }
    }

    // Subtle dark water troughs between bright iridescent oil ridges
    float lum = 0.24f + 0.76f * sheen;
    return CRGB((uint8_t)constrain((int)(r * lum), 0, 255),
                (uint8_t)constrain((int)(g * lum), 0, 255),
                (uint8_t)constrain((int)(b * lum), 0, 255));
}

} // namespace

void drawLiquidSpectrum() {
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
        float flow = max(max(bands[0], bands[1]), max(bands[2], bands[3]));
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
        float raw = constrain(flow * 0.60f + envNorm * 0.45f, 0.0f, 1.0f);
        float alpha = (raw > smoothEnergy) ? min(1.0f, dt * 11.0f) : min(1.0f, dt * 2.4f);
        smoothEnergy += (raw - smoothEnergy) * alpha;
    } else {
        smoothEnergy *= (1.0f - min(1.0f, dt * 2.5f));
    }

    // Calm oil drift when quiet in Sound mode, surging smoothly with music
    flowTime += dt * (animated ? 0.34f : (0.16f + smoothEnergy * 1.45f));
    float t1 = flowTime * 1.000f;
    float t2 = flowTime * 0.6180339f; // Golden ratio conjugate
    float t3 = flowTime * 0.4142135f; // sqrt(2) - 1
    float t4 = flowTime * 0.2718281f; // e / 10

    const float invW = 1.0f / max(1.0f, (float)(MATRIX_WIDTH - 1));
    const float invH = 1.0f / max(1.0f, (float)(MATRIX_HEIGHT - 1));

    for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
        float ny = (float)y * invH * 2.4f - 1.2f;
        for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
            float nx = (float)x * invW * 2.4f - 1.2f;

            // Layer 1 domain warp (stretching & shearing fluid currents)
            float wx1 = sinf(ny * 1.65f + t1 * 1.1f) * cosf(nx * 1.15f - t2 * 0.9f);
            float wy1 = cosf(nx * 1.52f - t2 * 1.2f) * sinf(ny * 1.08f + t3 * 1.3f);

            float px = nx + wx1 * 0.85f;
            float py = ny + wy1 * 0.85f;

            // Layer 2 domain warp (twisting oil ribbons into non-repeating eddies)
            float wx2 = sinf(py * 2.15f - px * 0.85f + t3 * 1.7f)
                      + 0.55f * cosf(px * 1.73f + py * 1.41f - t4 * 2.1f);
            float wy2 = cosf(px * 1.92f + py * 0.95f - t2 * 1.5f)
                      + 0.55f * sinf(py * 1.62f - px * 1.31f + t1 * 0.8f);

            float qx = px + wx2 * 0.52f;
            float qy = py + wy2 * 0.52f;

            // Thin-film thickness field -> iridescent interference phase
            float film = 0.55f * sinf(qx * 1.75f + qy * 1.25f + t4 * 1.9f)
                       + 0.45f * cosf(sqrtf(qx * qx + qy * qy) * 2.25f - t2 * 1.4f)
                       + 0.30f * sinf((qx - qy) * 2.10f + t3 * 1.1f);

            float phase = film * 0.58f + t4 * 0.35f + smoothEnergy * 0.85f;

            // Specular sheen modulation creates fluid dark petrol pockets & bright iridescent crests
            float ridge = 0.5f + 0.5f * cosf((wx2 - wy2) * 1.35f + film * 1.1f);
            float sheen = constrain((animated ? 0.32f : 0.22f) + ridge * 0.58f + smoothEnergy * 0.42f, 0.0f, 1.0f);

            leds[getLEDIndex(x, y)] = sampleOilPalette(phase, sheen, fullColor, customHue);
        }
    }
}
