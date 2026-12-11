#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Snowfall: Serene, cinematic 3-layer parallax winter snow drifting gently
// downward and to the right on a slow, breathing breeze across the 16x16 matrix.
// Supports Sound Reactive mode, Animated mode, and per-mode Full Color / Custom Hue.
namespace {

struct SnowFlake {
    float x;
    float y;
    float vy;           // Gentle downward drift speed (px/sec)
    float depth;        // 0.28 (distant/cool/dim) .. 1.0 (near/crisp/bright)
    float flutterPhase; // Delicate air-current bob phase
    float flutterSpeed; // Flutter rate (rad/sec)
    float flutterAmp;   // Subtle lateral flutter (px/sec)
    float glintPhase;   // Slow moonlight shimmer phase
    float glintSpeed;   // Shimmer rate (rad/sec)
    uint8_t tintShift;  // Slight ice-blue / silver variation
};

static constexpr int NUM_FLAKES = 28;
static SnowFlake flakes[NUM_FLAKES] = {};
static bool initialized = false;
static float gustPhase = 0.0f;
static float smoothEnergy = 0.0f;

static float randFloat(float lo, float hi) {
    return lo + ((float)random(0, 10001) * 0.0001f) * (hi - lo);
}

static void respawnFlake(SnowFlake& f, int index, bool randomY) {
    // 3 distinct depth planes for atmospheric cinema parallax:
    //   0..9   -> distant fine flurries (cool silver-blue, slow)
    //   10..20 -> midground snow (soft winter white, medium)
    //   21..27 -> foreground hero flakes (crisp luminous white, gently faster)
    if (index < 10) {
        f.depth = randFloat(0.28f, 0.48f);
        f.vy = randFloat(0.60f, 0.98f);
        f.flutterAmp = randFloat(0.06f, 0.14f);
    } else if (index < 21) {
        f.depth = randFloat(0.55f, 0.78f);
        f.vy = randFloat(1.05f, 1.52f);
        f.flutterAmp = randFloat(0.10f, 0.22f);
    } else {
        f.depth = randFloat(0.84f, 1.00f);
        f.vy = randFloat(1.58f, 2.15f);
        f.flutterAmp = randFloat(0.14f, 0.28f);
    }

    f.x = randFloat(0.0f, (float)MATRIX_WIDTH);
    f.y = randomY
              ? randFloat(0.0f, (float)MATRIX_HEIGHT)
              : randFloat((float)MATRIX_HEIGHT + 0.1f, (float)MATRIX_HEIGHT + 3.0f);
    f.flutterPhase = randFloat(0.0f, 6.283185f);
    f.flutterSpeed = randFloat(0.8f, 1.8f);
    f.glintPhase = randFloat(0.0f, 6.283185f);
    f.glintSpeed = randFloat(0.9f, 2.2f);
    f.tintShift = random8(18);
}

static void addSnowSubpixel(float fx, float fy, const CRGB& color) {
    if (color.r == 0 && color.g == 0 && color.b == 0) return;

    int x0 = (int)floorf(fx);
    int y0 = (int)floorf(fy);
    float tx = fx - (float)x0;
    float ty = fy - (float)y0;

    // Gamma-precompensated subpixel weights keep total perceived brightness steady
    // as slow flakes cross pixel boundaries (avoids the classic bilinear midpoint dip/flicker)
    const float w[4] = {
        (1.0f - tx) * (1.0f - ty),
        tx * (1.0f - ty),
        (1.0f - tx) * ty,
        tx * ty
    };
    const int ox[4] = { 0, 1, 0, 1 };
    const int oy[4] = { 0, 0, 1, 1 };

    for (int k = 0; k < 4; k++) {
        int px = x0 + ox[k];
        int py = y0 + oy[k];
        if (py < 0 || py >= MATRIX_HEIGHT) continue;
        // Wrap seamlessly across left/right edges so wind-blown snow flows continuously
        px %= MATRIX_WIDTH;
        if (px < 0) px += MATRIX_WIDTH;

        if (w[k] < 0.015f) continue;
        float lifted = powf(w[k], 0.56f);
        uint8_t scale = (uint8_t)constrain((int)(lifted * 255.0f), 0, 255);
        CRGB c = color;
        c.nscale8(scale);
        leds[getLEDIndex((uint8_t)px, (uint8_t)py)] += c;
    }
}

} // namespace

void drawSnow() {
    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;

    if (!initialized) {
        for (int i = 0; i < NUM_FLAKES; i++) {
            respawnFlake(flakes[i], i, true);
        }
        initialized = true;
    }

    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = nowMs;

    // Clean frame clear eliminates dt-dependent fadeToBlackBy brightness pumping/flicker
    FastLED.clear();

    bool animated = LEDManager::isAnimatedMode();
    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    float audioEnergy = 0.0f;
    if (!animated) {
        float* bands = AudioProcessor::getFrequencyBands();
        float bass = max(bands[0], bands[1]);
        float treble = max(bands[4], bands[5]);
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
        float raw = constrain(bass * 0.40f + treble * 0.35f + envNorm * 0.35f, 0.0f, 1.0f);
        if (raw > smoothEnergy) {
            smoothEnergy = smoothEnergy * 0.62f + raw * 0.38f;
        } else {
            smoothEnergy = smoothEnergy * 0.92f + raw * 0.08f;
        }
        audioEnergy = smoothEnergy;
    } else {
        smoothEnergy *= 0.95f;
    }

    // Serene wind blowing consistently to the RIGHT (+x), calm when quiet and gusting boldly on sound
    gustPhase += dt * (animated ? 0.28f : (0.20f + audioEnergy * 0.95f));
    float gustWave = 0.5f + 0.5f * sinf(gustPhase) * 0.72f + 0.14f * sinf(gustPhase * 2.31f + 1.2f);
    float windRight = animated
        ? (0.68f + gustWave * 0.58f)
        : ((0.28f + gustWave * 0.30f) + audioEnergy * 2.85f);
    float fallMult = animated ? 1.0f : (0.52f + audioEnergy * 1.95f);

    for (int i = 0; i < NUM_FLAKES; i++) {
        SnowFlake& f = flakes[i];

        f.flutterPhase += f.flutterSpeed * dt;
        f.glintPhase += f.glintSpeed * dt;

        // Drift down and gently to the right, scaled by depth for authentic parallax
        float parallaxWind = windRight * (0.45f + 0.65f * f.depth);
        float flutterX = sinf(f.flutterPhase) * f.flutterAmp;
        float flutterY = cosf(f.flutterPhase * 0.7f) * (f.flutterAmp * 0.35f);

        f.y -= (f.vy * fallMult + flutterY) * dt;
        f.x += (parallaxWind + flutterX) * dt;

        if (f.x >= (float)MATRIX_WIDTH) f.x -= (float)MATRIX_WIDTH;
        else if (f.x < 0.0f) f.x += (float)MATRIX_WIDTH;

        if (f.y < -0.9f) {
            respawnFlake(f, i, false);
            continue;
        }

        // Smooth fade-in at top and soft melt-out at bottom edge
        float edgeAlpha = 1.0f;
        if (f.y > (float)(MATRIX_HEIGHT - 1)) {
            edgeAlpha = constrain(1.0f - (f.y - (float)(MATRIX_HEIGHT - 1)) / 1.3f, 0.0f, 1.0f);
        } else if (f.y < 0.7f) {
            edgeAlpha = constrain((f.y + 0.8f) / 1.5f, 0.0f, 1.0f);
        }
        if (edgeAlpha <= 0.02f) continue;

        // Smooth, steady brightness floor keeps distant flakes above WS2812B low-bit flicker
        float glint = 0.5f + 0.5f * sinf(f.glintPhase);
        float baseBri = 64.0f + f.depth * f.depth * 165.0f + glint * (10.0f + f.depth * 12.0f) + audioEnergy * 55.0f;
        uint8_t bri = (uint8_t)constrain((int)(baseBri * edgeAlpha), 0, 255);

        CRGB col;
        if (fullColor) {
            // Cinematic winter moonlight palette:
            // Distant flakes = cool glacier blue-silver; foreground flakes = crisp luminous snow white
            uint8_t hue = (uint8_t)(144 + f.tintShift); // Cool ice-blue / frost silver
            uint8_t sat = (uint8_t)constrain((int)(92.0f - f.depth * 78.0f - glint * 10.0f), 4, 110);
            col = CHSV(hue, sat, bri);
        } else {
            // Native single-hue mode: rich tinted distant flakes + frosted near-white foreground flakes
            uint8_t sat = (uint8_t)constrain((int)(235.0f - f.depth * 115.0f - glint * 20.0f), 45, 245);
            col = CHSV(customHue, sat, bri);
        }

        addSnowSubpixel(f.x, f.y, col);
    }
}
