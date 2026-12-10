#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Starfield: 3D perspective starfield flying toward the viewer with warp speed surges
// Adapted for the 16x16 square matrix with native single-hue HSV support.
namespace {

struct Star {
    float x;
    float y;
    float z;
    uint8_t tintType; // 0: crisp white, 1: blue-white, 2: warm gold, 3: soft cyan/violet
};

static constexpr int NUM_STARS = 26;
static Star stars[NUM_STARS];
static bool initialized = false;

static void respawnStar(Star& s, bool randomDepth) {
    // Pick random (x, y) matching 16:16 square aspect ratio, avoiding dead center so stars always radiate outward
    float x = 0.0f;
    float y = 0.0f;
    for (int attempt = 0; attempt < 6; attempt++) {
        x = ((float)random(-1000, 1001)) / 1000.0f;
        y = ((float)random(-1000, 1001)) / 1000.0f;
        if (x * x + y * y > 0.012f) break;
    }
    s.x = x;
    s.y = y;
    s.z = randomDepth
              ? (0.12f + ((float)random(0, 880) / 1000.0f))
              : (0.85f + ((float)random(0, 150) / 1000.0f));

    uint8_t r = random8(100);
    if (r < 55) {
        s.tintType = 0; // Crisp white starlight
    } else if (r < 80) {
        s.tintType = 1; // Cool blue-white giant
    } else if (r < 92) {
        s.tintType = 2; // Warm amber/gold star
    } else {
        s.tintType = 3; // Subtle violet-cyan star
    }
}

static CRGB starColor(const Star& s, uint8_t bri, float closeness, bool fullColor, uint8_t customHue) {
    if (!fullColor) {
        // Rich custom hue in the distance, brightening slightly toward white-hot up close
        uint8_t sat = (uint8_t)(245 - closeness * 95.0f);
        return CHSV(customHue, sat, bri);
    }

    switch (s.tintType) {
        case 1:  return CHSV(152, 85, bri);                  // Blue-white
        case 2:  return CHSV(30, 95, bri);                   // Warm gold
        case 3:  return CHSV(182, 100, bri);                 // Soft violet-blue
        default: return CRGB(bri, scale8(bri, 250), scale8(bri, 245)); // Crisp white
    }
}

} // namespace

void drawStarfield() {
    if (!initialized) {
        for (int i = 0; i < NUM_STARS; i++) {
            respawnStar(stars[i], true);
        }
        initialized = true;
    }

    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.0f || dt > 0.1f) dt = 0.016f;
    lastMs = nowMs;

    // Smooth warp intensity driven by bass & volume (works in both Sound Reactive and Animated modes)
    float* bands = AudioProcessor::getFrequencyBands();
    float bass = max(bands[0], bands[1]);
    float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 3200.0f, 0.0f, 1.0f);
    float rawWarp = constrain(bass * 0.65f + envNorm * 0.35f, 0.0f, 1.0f);

    static float smoothWarp = 0.15f;
    if (rawWarp > smoothWarp) {
        smoothWarp = smoothWarp * 0.72f + rawWarp * 0.28f;
    } else {
        smoothWarp = smoothWarp * 0.93f + rawWarp * 0.07f;
    }

    // Longer hyperspace streaks when warping fast, sharper pinpoints when cruising
    uint8_t fadeAmt = (uint8_t)(115.0f - smoothWarp * 60.0f); // 55..115
    for (int i = 0; i < NUM_LEDS; i++) {
        leds[i].fadeToBlackBy(fadeAmt);
    }

    // Z velocity: serene drift at baseline, exciting hyperspace surge on beats
    float speed = 0.36f + smoothWarp * smoothWarp * 1.15f;

    const float centerX = (MATRIX_WIDTH - 1) * 0.5f;  // 7.5
    const float centerY = (MATRIX_HEIGHT - 1) * 0.5f; // 7.5
    const float scaleX = MATRIX_WIDTH * 0.5f;         // 8.0
    const float scaleY = MATRIX_HEIGHT * 0.5f;        // 8.0

    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    for (int i = 0; i < NUM_STARS; i++) {
        Star& s = stars[i];
        s.z -= speed * dt;

        if (s.z <= 0.08f) {
            respawnStar(s, false);
            continue;
        }

        float sx = centerX + (s.x / s.z) * scaleX;
        float sy = centerY + (s.y / s.z) * scaleY;

        if (sx < -0.6f || sx > (MATRIX_WIDTH - 0.4f) ||
            sy < -0.6f || sy > (MATRIX_HEIGHT - 0.4f)) {
            respawnStar(s, false);
            continue;
        }

        // Closeness: 0.0 far away -> 1.0 rushing past camera (quadratic brightness curve for depth)
        float closeness = constrain((1.0f - s.z) / 0.92f, 0.0f, 1.0f);
        float baseBri = 20.0f + closeness * closeness * 235.0f;

        // Sub-pixel bilinear splat across up to 4 neighboring LEDs for silky motion
        int x0 = (int)floorf(sx);
        int y0 = (int)floorf(sy);
        float fx = sx - (float)x0;
        float fy = sy - (float)y0;

        float weights[4] = {
            (1.0f - fx) * (1.0f - fy),
            fx * (1.0f - fy),
            (1.0f - fx) * fy,
            fx * fy
        };
        int ox[4] = { 0, 1, 0, 1 };
        int oy[4] = { 0, 0, 1, 1 };

        for (int k = 0; k < 4; k++) {
            int px = x0 + ox[k];
            int py = y0 + oy[k];
            if (px < 0 || px >= MATRIX_WIDTH || py < 0 || py >= MATRIX_HEIGHT) continue;

            uint8_t bri = (uint8_t)(baseBri * weights[k]);
            if (bri < 4) continue;

            leds[getLEDIndex((uint8_t)px, (uint8_t)py)] += starColor(s, bri, closeness, fullColor, customHue);
        }
    }
}
