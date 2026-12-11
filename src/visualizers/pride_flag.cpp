#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Pride Flag: Classic 6-stripe LGBT+ rainbow flag billowing in the wind with
// anchored left hoist, traveling cloth waves, sub-pixel anti-aliased stripes,
// and 3D fold shading. Uses a precomputed sin LUT for full 60 FPS on ESP32-C3.
namespace {

static constexpr float RAD_TO_LUT = 40.74366543f; // 256 / (2*PI)
static float sinLut[256];
static bool flagLutInit = false;

static void initFlagLut() {
    if (flagLutInit) return;
    for (int i = 0; i < 256; i++) {
        sinLut[i] = sinf((float)i * (6.2831853f / 256.0f));
    }
    flagLutInit = true;
}

static inline float fastSin(float rad) {
    return sinLut[(uint8_t)(int32_t)(rad * RAD_TO_LUT)];
}

static inline float fastCos(float rad) {
    return sinLut[(uint8_t)((int32_t)(rad * RAD_TO_LUT) + 64)];
}

// Vivid LED-tuned 6-stripe Pride flag palette (index 0 = top Red -> index 5 = bottom Violet)
static const CRGB PRIDE_STRIPES[6] = {
    CRGB(238,  16,  10), // Red
    CRGB(255, 112,   6), // Orange
    CRGB(255, 212,  10), // Yellow
    CRGB( 16, 198,  34), // Green
    CRGB( 20,  70, 255), // Royal Blue
    CRGB(152,  18, 238)  // Violet
};

// Sample the 6-stripe flag smoothly at normalized top-to-bottom coordinate t in [0.0 .. 1.0]
static CRGB samplePrideStripe(float t, bool fullColor, uint8_t customHue) {
    float bandF = constrain(t, 0.0f, 0.9999f) * 6.0f;
    int idx = (int)bandF;
    float frac = bandF - (float)idx;

    if (!fullColor) {
        // Flowing monochrome silk banner in customHue with subtle tonal stripe variation
        uint8_t baseSat = (idx % 2 == 0) ? 235 : 195;
        uint8_t baseVal = (idx % 2 == 0) ? 245 : 200;
        return CHSV(customHue, baseSat, baseVal);
    }

    CRGB c = PRIDE_STRIPES[idx];
    // Crisp yet smooth sub-pixel anti-aliasing right along stripe borders (edge zone = 18%)
    const float edge = 0.18f;
    if (frac > (1.0f - edge) && idx < 5) {
        float mix = (frac - (1.0f - edge)) / (edge * 2.0f);
        c = blend(c, PRIDE_STRIPES[idx + 1], (uint8_t)(mix * 255.0f));
    } else if (frac < edge && idx > 0) {
        float mix = (edge - frac) / (edge * 2.0f);
        c = blend(c, PRIDE_STRIPES[idx - 1], (uint8_t)(mix * 255.0f));
    }
    return c;
}

} // namespace

void drawPrideFlag() {
    initFlagLut();

    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = nowMs;

    bool animated = LEDManager::isAnimatedMode();
    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    // Organic wind strength: random gentle gusts in Animated mode, sound-boosted breeze in Sound mode
    static float windStrength = 0.45f;
    if (animated) {
        static unsigned long nextGustMs = 0;
        static float targetGust = 0.45f;
        if (nowMs >= nextGustMs) {
            float r = (float)(esp_random() & 0xFFFF) / 65535.0f;
            targetGust = 0.25f + r * 0.75f; // Gentle breeze to brisk flapping gust
            nextGustMs = nowMs + 2400 + (esp_random() % 3400);
        }
        windStrength += (targetGust - windStrength) * min(1.0f, dt * 0.85f);
    } else {
        float* bands = AudioProcessor::getFrequencyBands();
        float bass = max(bands[0], bands[1]);
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
        float targetWind = constrain(0.10f + bass * 0.85f + envNorm * 0.50f, 0.10f, 1.45f);
        float alpha = (targetWind > windStrength) ? min(1.0f, dt * 12.0f) : min(1.0f, dt * 2.8f);
        windStrength += (targetWind - windStrength) * alpha;
    }

    // Traveling wind waves sweep left -> right along the cloth
    static float windPhase = 0.0f;
    static float flutterPhase = 0.0f;
    windPhase    += (animated ? (2.4f + windStrength * 3.8f) : (1.1f + windStrength * 6.8f)) * dt;
    flutterPhase += (animated ? (4.3f + windStrength * 5.2f) : (2.0f + windStrength * 8.5f)) * dt;
    if (windPhase > 628.3185f)    windPhase    -= 628.3185f;
    if (flutterPhase > 628.3185f) flutterPhase -= 628.3185f;

    // Flag vertical span inside the 16x16 matrix (leaves ~1.5px sky margin top & bottom for billowing edges)
    const float flagCenterY = 7.5f;
    const float flagHalfH   = 6.15f; // 12.3 px tall -> ~2.05 px per stripe, cleanly visible with room to wave

    for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
        float u = (float)x / (float)(MATRIX_WIDTH - 1); // 0.0 (left hoist) .. 1.0 (right free fly edge)
        // Left side is gently anchored like a flagpole; amplitude builds smoothly toward the free right edge
        float anchor = 0.14f + 0.86f * u * (0.45f + 0.55f * u);
        float billowAmp = (0.70f + windStrength * 0.72f) * anchor;

        float baseWavePhase = (float)x * 0.42f - windPhase;
        float baseFlutPhase = (float)x * 0.82f - flutterPhase;

        for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
            // Subtle vertical phase skew makes folds ripple diagonally across the fabric like real cloth
            float vSkew = ((float)y - flagCenterY) * 0.11f;
            float p1 = baseWavePhase + vSkew;
            float p2 = baseFlutPhase - vSkew * 1.4f;

            // Vertical displacement of the billowing cloth at (x, y)
            float waveY = (fastSin(p1) + 0.32f * fastSin(p2)) * billowAmp;

            // Map pixel into local flag vertical coordinate: 0.0 = top (Red), 1.0 = bottom (Violet)
            float localY = ((float)y - waveY) - (flagCenterY - flagHalfH);
            float flagHeight = flagHalfH * 2.0f;

            // Soft anti-aliased top & bottom cloth silhouette edges against the dark night sky
            float edgeCov = 1.0f;
            if (localY < 0.0f) {
                edgeCov = 1.0f + localY * 1.35f; // Fades smoothly over ~0.75 px
            } else if (localY > flagHeight) {
                edgeCov = 1.0f - (localY - flagHeight) * 1.35f;
            }

            if (edgeCov <= 0.01f) {
                leds[getLEDIndex(x, y)] = CRGB::Black;
                continue;
            }
            if (edgeCov > 1.0f) edgeCov = 1.0f;

            // Top-to-bottom stripe coordinate (y=15 is top of matrix -> t=0 Red; y=0 is bottom -> t=1 Violet)
            float tTopToBottom = 1.0f - constrain(localY / flagHeight, 0.0f, 1.0f);
            CRGB col = samplePrideStripe(tTopToBottom, fullColor, customHue);

            // 3D cloth fold lighting from the horizontal wave slope (dz/dx)
            float slope = (fastCos(p1) * 0.42f + fastCos(p2) * 0.26f) * (0.55f + 0.45f * anchor);
            // Shaded valleys (~0.56x) to bright sunlit fold crests (~1.0x + subtle silky sheen)
            float shade = constrain(0.80f + slope * 0.46f, 0.50f, 1.0f);
            float briScale = shade * edgeCov;

            col.nscale8_video((uint8_t)(briScale * 255.0f));

            // Delicate sunlit satin sheen right on steep bright fold crests
            if (slope > 0.26f && edgeCov > 0.7f) {
                uint8_t sheen = (uint8_t)constrain((int)((slope - 0.26f) * 95.0f * edgeCov), 0, 42);
                col.r = qadd8(col.r, sheen);
                col.g = qadd8(col.g, sheen);
                col.b = qadd8(col.b, sheen);
            }

            leds[getLEDIndex(x, y)] = col;
        }
    }
}
