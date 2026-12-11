#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// One Piece: Antialiased Straw Hat Pirates Jolly Roger over an ocean-blue backdrop,
// keeping its iconic grinning smile with teeth while periodically zooming in/out,
// floating gently, and tilting at playful angles.
// Optimized with zero sqrtf()/sinf() inside the supersampling loop for 60+ FPS on ESP32-C3.
namespace {

static float animTime = 0.0f;
static float smoothEnergy = 0.0f;

// Periodic camera zoom + tilt pose state
static bool camMoving = false;
static float camTimer = 0.0f;
static float camDuration = 2.8f;
static float startScale = 1.0f, targetScale = 1.0f, curScale = 1.0f;
static float startAngle = 0.0f, targetAngle = 0.0f, curAngle = 0.0f;
static float startPanX = 0.0f, targetPanX = 0.0f, curPanX = 0.0f;
static float startPanY = 0.0f, targetPanY = 0.0f, curPanY = 0.0f;

static inline float smoothstep01(float t) {
    t = constrain(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static void pickNextCameraPose() {
    startScale = curScale;
    startAngle = curAngle;
    startPanX  = curPanX;
    startPanY  = curPanY;

    // Weight toward closest distance (zone 3) so zoomed-out poses are less frequent:
    //   0 = far zoomed out (0.38x-0.48x, floating widely across the panel)
    //   1 = zoomed out (0.56x-0.68x, floating around different parts of the panel)
    //   2 = medium-wide framing (0.78x-0.90x)
    //   3 = full hero framing (0.94x-1.06x, primary/most frequent)
    int curZone = (curScale < 0.52f) ? 0
                : (curScale < 0.73f) ? 1
                : (curScale < 0.92f) ? 2 : 3;
    int r = (int)random(0, 100);
    int nextZone;
    if (curZone == 3) {
        if (r < 40)      nextZone = 3;
        else if (r < 70) nextZone = 2;
        else if (r < 90) nextZone = 1;
        else             nextZone = 0;
    } else {
        if (r < 70)      nextZone = 3;
        else if (r < 85) nextZone = 2;
        else if (r < 95) nextZone = 1;
        else             nextZone = 0;
    }

    if (nextZone == 0) {
        targetScale = 0.38f + ((float)random(0, 1000) / 1000.0f) * 0.10f;
        targetPanX = ((float)random(-550, 551)) / 1000.0f;
        targetPanY = ((float)random(-500, 501)) / 1000.0f;
    } else if (nextZone == 1) {
        targetScale = 0.56f + ((float)random(0, 1000) / 1000.0f) * 0.12f;
        targetPanX = ((float)random(-440, 441)) / 1000.0f;
        targetPanY = ((float)random(-400, 401)) / 1000.0f;
    } else if (nextZone == 2) {
        targetScale = 0.78f + ((float)random(0, 1000) / 1000.0f) * 0.12f;
        targetPanX = ((float)random(-240, 241)) / 1000.0f;
        targetPanY = ((float)random(-200, 201)) / 1000.0f;
    } else {
        targetScale = 0.94f + ((float)random(0, 1000) / 1000.0f) * 0.12f;
        targetPanX = ((float)random(-120, 121)) / 1000.0f;
        targetPanY = ((float)random(-100, 101)) / 1000.0f;
    }

    float sign = (curAngle >= 0.0f) ? -1.0f : 1.0f;
    if (random(0, 100) < 25) sign = -sign;
    float mag = (nextZone == 3)
                    ? (0.04f + ((float)random(0, 1000) / 1000.0f) * 0.16f)
                    : (0.12f + ((float)random(0, 1000) / 1000.0f) * 0.24f);
    targetAngle = sign * mag;

    camMoving = true;
    camTimer = 0.0f;
    camDuration = 1.15f + ((float)random(0, 55) / 100.0f);
}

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

    animTime += dt * (animated ? 1.0f : (0.55f + smoothEnergy * 1.95f));

    // --- Periodic Camera Zoom & Tilt ---
    camTimer += dt * (animated ? 1.0f : (0.55f + smoothEnergy * 1.95f));
    if (camMoving) {
        float p = smoothstep01(camTimer / camDuration);
        curScale = startScale + (targetScale - startScale) * p;
        curAngle = startAngle + (targetAngle - startAngle) * p;
        curPanX  = startPanX  + (targetPanX  - startPanX)  * p;
        curPanY  = startPanY  + (targetPanY  - startPanY)  * p;
        if (camTimer >= camDuration) {
            curScale = targetScale;
            curAngle = targetAngle;
            curPanX  = targetPanX;
            curPanY  = targetPanY;
            camMoving = false;
            camTimer = 0.0f;
            camDuration = (curScale >= 0.92f)
                              ? (3.8f + ((float)random(0, 220) / 100.0f))
                              : (1.6f + ((float)random(0, 100) / 100.0f));
        }
    } else if (camTimer >= camDuration) {
        pickNextCameraPose();
    }

    // Continuous gentle floating drift + ship-rocking sway
    float floatAmp = constrain(1.35f - curScale, 0.25f, 0.85f);
    float floatX = sinf(animTime * 0.82f) * 0.14f * floatAmp;
    float floatY = sinf(animTime * 1.25f + 0.7f) * 0.11f * floatAmp;
    float liveAngle = curAngle + sinf(animTime * 0.95f) * 0.045f;
    float liveScale = curScale * (1.0f + sinf(animTime * 1.15f) * 0.02f + (animated ? 0.0f : (smoothEnergy * 0.22f)));
    float wavePhase = animTime * (animated ? 1.1f : (0.75f + smoothEnergy * 2.1f));

    const float cx = ((float)MATRIX_WIDTH - 1.0f) * 0.5f;
    const float cy = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;
    const float invHalf = 2.0f / (float)min((int)MATRIX_WIDTH, (int)MATRIX_HEIGHT);
    const float invScale = 1.0f / max(0.25f, liveScale);
    const float cosA = cosf(-liveAngle) * invScale;
    const float sinA = sinf(-liveAngle) * invScale;
    const float panX = curPanX + floatX;
    const float panY = curPanY + floatY;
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
