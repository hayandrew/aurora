#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// One Piece: Antialiased Straw Hat Pirates Jolly Roger over an ocean-blue backdrop,
// continuously floating, bobbing, tilting, and gently breathing like an emblem on ocean swells.
// Optimized with zero sqrtf()/sinf() inside the supersampling loop for 60+ FPS on ESP32-C3.
namespace {

static float animTime = 0.0f;
static float smoothEnergy = 0.0f;

// Fast squared distance to line segment (zero sqrtf)
static inline float sdSegmentSq(float px, float py, float ax, float ay, float bx, float by, float invLenSq) {
    float pax = px - ax;
    float pay = py - ay;
    float bax = bx - ax;
    float bay = by - ay;
    float h = (pax * bax + pay * bay) * invLenSq;
    if (h < 0.0f) h = 0.0f;
    else if (h > 1.0f) h = 1.0f;
    float dx = pax - bax * h;
    float dy = pay - bay * h;
    return dx * dx + dy * dy;
}

// Fast bone hit-test using pure squared distances (0 = miss, 1 = outline, 2 = white fill)
// Bone goes from (-0.74, -0.68) to (0.74, 0.70) or mirrored across x
static inline uint8_t hitBone(float u, float v) {
    // Exploit symmetry: check both diagonals via abs-mirroring
    // Diagonal 1: (-0.74, -0.68) -> (0.74, 0.70), lenSq = 1.48^2 + 1.38^2 = 4.0948, inv = 0.244212
    // Perpendicular offset (±0.063, ∓0.067) at tips
    constexpr float INV_L2 = 0.244212f;
    constexpr float SHAFT_IN2  = 0.105f * 0.105f;
    constexpr float SHAFT_OUT2 = 0.170f * 0.170f;
    constexpr float KNOB_IN2   = 0.132f * 0.132f;
    constexpr float KNOB_OUT2  = 0.197f * 0.197f;

    float best = 0;
    for (int d = 0; d < 2; d++) {
        float uu = (d == 0) ? u : -u;
        // Quick diagonal bounding check: |uu - v| must be small
        if (fabsf(uu - v) > 0.42f) continue;

        float s2 = sdSegmentSq(uu, v, -0.74f, -0.68f, 0.74f, 0.70f, INV_L2);
        if (s2 < SHAFT_IN2) return 2;
        if (s2 < SHAFT_OUT2) best = 1;

        // Twin knobs at bottom-left (-0.74, -0.68) and top-right (0.74, 0.70)
        if (v < -0.32f) {
            float dx1 = uu - (-0.74f - 0.063f), dy1 = v - (-0.68f + 0.067f);
            float k1 = dx1 * dx1 + dy1 * dy1;
            if (k1 < KNOB_IN2) return 2;
            if (k1 < KNOB_OUT2) best = 1;

            float dx2 = uu - (-0.74f + 0.063f), dy2 = v - (-0.68f - 0.067f);
            float k2 = dx2 * dx2 + dy2 * dy2;
            if (k2 < KNOB_IN2) return 2;
            if (k2 < KNOB_OUT2) best = 1;
        } else if (v > 0.34f) {
            float dx3 = uu - (0.74f - 0.063f), dy3 = v - (0.70f + 0.067f);
            float k3 = dx3 * dx3 + dy3 * dy3;
            if (k3 < KNOB_IN2) return 2;
            if (k3 < KNOB_OUT2) best = 1;

            float dx4 = uu - (0.74f + 0.063f), dy4 = v - (0.70f - 0.067f);
            float k4 = dx4 * dx4 + dy4 * dy4;
            if (k4 < KNOB_IN2) return 2;
            if (k4 < KNOB_OUT2) best = 1;
        }
    }
    return (uint8_t)best;
}

// Pure algebraic (zero sqrtf, zero trig) sample of the Jolly Roger at (u, v)
static inline CRGB sampleOnePiece(float u, float v, const CRGB& bgCol) {
    // Quick bounding box rejection (saves huge time when zoomed out!)
    if (fabsf(u) > 1.05f || fabsf(v) > 1.05f) return bgCol;

    const CRGB outlineCol(10, 14, 26);
    const CRGB boneWhite(232, 238, 248);
    const CRGB skullWhite(250, 252, 255);
    const CRGB hatYellow(255, 214, 12);
    const CRGB hatRed(242, 20, 24);
    const CRGB darkCavity(8, 10, 18);

    CRGB col = bgCol;
    float absU = fabsf(u);

    // 1. Crossed Bones behind the skull
    uint8_t boneHit = hitBone(u, v);
    if (boneHit == 2) col = boneWhite;
    else if (boneHit == 1) col = outlineCol;

    // 2. Classic Grinning Lower Jaw (squared-ellipse test: zero sqrtf)
    if (v < -0.24f && absU < 0.45f) {
        float jx = u * (1.0f / 0.36f);
        float jy = (v + 0.49f) * (1.0f / 0.24f);
        float jr2 = jx * jx + jy * jy;
        if (jr2 < 1.0f) col = skullWhite;
        else if (jr2 < 1.48f) col = outlineCol;
    }

    // 3. Main Round Skull Cranium
    if (v < 0.56f && v > -0.56f && absU < 0.66f) {
        float sx = u * (1.0f / 0.56f);
        float sy = (v + 0.01f) * (1.0f / 0.46f);
        float sr2 = sx * sx + sy * sy;
        if (sr2 < 1.0f) col = skullWhite;
        else if (sr2 < 1.26f) col = outlineCol;
    }

    // 4. Crisp One Piece grinning teeth grid
    if (absU < 0.34f && v <= -0.32f && v >= -0.64f) {
        float u2 = u * u;
        float smileMidY = -0.47f + 0.571f * u2;
        float smileBotY = -0.58f + 0.500f * u2;
        if (fabsf(v - smileMidY) < 0.032f || fabsf(v - smileBotY) < 0.028f) {
            col = darkCavity;
        } else if (v <= smileMidY + 0.12f && v >= smileBotY) {
            if (absU < 0.024f || fabsf(absU - 0.16f) < 0.024f) {
                col = darkCavity;
            }
        }
    }

    // 5. Large Iconic Round Black Eye Sockets + Nose Dot
    if (v < 0.12f && v > -0.34f && absU < 0.42f) {
        float ex = absU - 0.23f;
        float ey = v + 0.08f;
        if (ex * ex + ey * ey < 0.165f * 0.165f) {
            col = darkCavity;
        } else if (absU < 0.07f) {
            float nx = u * (1.0f / 0.068f);
            float ny = (v + 0.25f) * (1.0f / 0.048f);
            if (nx * nx + ny * ny < 1.0f) {
                col = darkCavity;
            }
        }
    }

    // 6. Iconic Straw Hat (Dome + Red Hatband + Wide Yellow Brim)
    if (v >= 0.18f && absU < 0.64f) {
        float hx = u * (1.0f / 0.54f);
        float hy = (v - 0.20f) * (1.0f / 0.63f);
        float hr2 = hx * hx + hy * hy;
        if (hr2 < 1.0f) {
            col = (v < 0.42f) ? hatRed : hatYellow;
        } else if (hr2 < 1.24f) {
            col = outlineCol;
        }
    }

    // Wide flat golden-yellow straw brim (horizontal capsule = simple clamp, zero sqrtf!)
    if (fabsf(v - 0.17f) < 0.14f && absU < 0.85f) {
        float bx = max(0.0f, absU - 0.70f);
        float by = v - 0.17f;
        float br2 = bx * bx + by * by;
        if (br2 < 0.075f * 0.075f) col = hatYellow;
        else if (br2 < 0.130f * 0.130f) col = outlineCol;
    }

    return col;
}

} // namespace

void drawOnePiece() {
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
        float voice = max(max(bands[0], bands[1]), max(bands[2], bands[3]));
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1500.0f, 0.0f, 1.0f);
        float raw = constrain(voice * 0.60f + envNorm * 0.45f, 0.0f, 1.0f);
        float alpha = (raw > smoothEnergy) ? min(1.0f, dt * 14.0f) : min(1.0f, dt * 4.0f);
        smoothEnergy += (raw - smoothEnergy) * alpha;
    } else {
        smoothEnergy *= (1.0f - min(1.0f, dt * 3.0f));
    }

    animTime += dt * (animated ? 1.0f : (0.50f + smoothEnergy * 3.10f));
    if (animTime > 6283.185f) animTime -= 6283.185f;

    // Continuous, never-stopping ocean-swell floating, rocking tilt, and deeper zoom breathing
    float liveScale = 0.86f + 0.34f * sinf(animTime * 0.37f) + 0.12f * cosf(animTime * 0.19f + 0.9f);
    float liveAngle = sinf(animTime * 0.58f) * 0.22f + sinf(animTime * 0.23f + 2.1f) * 0.10f;
    float panX      = sinf(animTime * 0.52f) * 0.15f + sinf(animTime * 0.21f + 1.3f) * 0.08f;
    float panY      = sinf(animTime * 0.68f + 0.7f) * 0.14f + cosf(animTime * 0.29f) * 0.06f;
    float wavePhase = animTime * 1.1f;

    const float cx = ((float)MATRIX_WIDTH - 1.0f) * 0.5f;
    const float cy = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;
    const float invHalf = 2.0f / (float)min((int)MATRIX_WIDTH, (int)MATRIX_HEIGHT);
    const float invScale = 1.0f / max(0.25f, liveScale);
    const float cosA = cosf(-liveAngle) * invScale;
    const float sinA = sinf(-liveAngle) * invScale;
    const float stepU = 0.25f * invHalf;

    // 2x2 supersampling (zero sqrtf / zero trig inside inner loop -> blazing fast on C3 & S3!)
    static const float OFFSETS[4][2] = {
        { -1.0f, -1.0f },
        {  1.0f, -1.0f },
        { -1.0f,  1.0f },
        {  1.0f,  1.0f }
    };

    for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
        float sy0 = ((float)y - cy) * invHalf;
        float seaGrad = constrain((sy0 + 1.0f) * 0.5f, 0.0f, 1.0f);

        CRGB bgCol;
        if (fullColor) {
            bgCol = CRGB(
                (uint8_t)(8.0f   + 10.0f * seaGrad),
                (uint8_t)(43.0f  + 46.0f * seaGrad),
                (uint8_t)(120.0f + 78.0f * seaGrad)
            );
        } else {
            bgCol = CHSV(customHue, 220, (uint8_t)(94.0f + 75.0f * seaGrad));
        }

        for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
            float sx0 = ((float)x - cx) * invHalf;

            uint16_t sumR = 0, sumG = 0, sumB = 0;
            for (int s = 0; s < 4; s++) {
                float sx = sx0 + OFFSETS[s][0] * stepU;
                float sy = sy0 + OFFSETS[s][1] * stepU;
                float u = sx * cosA - sy * sinA + panX;
                float v = sx * sinA + sy * cosA + panY;
                CRGB sc = sampleOnePiece(u, v, bgCol);
                sumR += sc.r;
                sumG += sc.g;
                sumB += sc.b;
            }
            leds[getLEDIndex(x, y)] = CRGB((uint8_t)(sumR >> 2),
                                           (uint8_t)(sumG >> 2),
                                           (uint8_t)(sumB >> 2));
        }
    }
}
