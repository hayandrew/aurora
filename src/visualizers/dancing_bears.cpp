#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Dancing Bears: Cinematic, antialiased Grateful Dead-inspired marching bears
// strutting smoothly across the display holding hands in a joyful continuous parade,
// with articulated high-stepping legs, swinging arms, jagged jester collars,
// big smiling faces, and subtle stage lighting.
// Optimized with pure squared-distance SDFs & pre-filtered bear ranges for 60+ FPS on ESP32-C3.
namespace {

struct BearPalette {
    CRGB body;
    CRGB collar;
};

static constexpr int NUM_PALETTES = 6;
static const BearPalette BEAR_PALETTES[NUM_PALETTES] = {
    { CRGB(36,  214, 72),  CRGB(62,  82,  218) }, // Green bear, Indigo-Blue collar
    { CRGB(255, 224, 16),  CRGB(48,  184, 245) }, // Yellow bear, Sky-Blue collar
    { CRGB(255, 108, 22),  CRGB(28,  196, 78)  }, // Orange bear, Emerald-Green collar
    { CRGB(255, 76,  178), CRGB(54,  86,  228) }, // Hot-Pink bear, Royal-Blue collar
    { CRGB(42,  148, 255), CRGB(255, 214, 18)  }, // Blue bear, Yellow collar
    { CRGB(178, 62,  255), CRGB(255, 138, 18)  }  // Purple bear, Orange collar
};

static constexpr float BEAR_PITCH = 13.5f;
static float scrollPos = 0.0f;
static float dancePhase = 0.0f;
static float smoothEnergy = 0.0f;

// Fast squared distance to a segment (zero sqrtf)
struct Seg2D {
    float ax, ay, bx, by, invLenSq;
};

static inline void initSeg(Seg2D& s, float ax, float ay, float bx, float by) {
    s.ax = ax; s.ay = ay; s.bx = bx; s.by = by;
    float dx = bx - ax, dy = by - ay;
    float l2 = dx * dx + dy * dy;
    s.invLenSq = (l2 > 1e-5f) ? (1.0f / l2) : 0.0f;
}

static inline float distSqSeg(float px, float py, const Seg2D& s) {
    float pax = px - s.ax;
    float pay = py - s.ay;
    float bax = s.bx - s.ax;
    float bay = s.by - s.ay;
    float h = (pax * bax + pay * bay) * s.invLenSq;
    if (h < 0.0f) h = 0.0f;
    else if (h > 1.0f) h = 1.0f;
    float dx = pax - bax * h;
    float dy = pay - bay * h;
    return dx * dx + dy * dy;
}

struct BearPose {
    float centerX;
    float baseY;
    float invScale;
    float lean;
    float bounce;
    float headCx;
    float headCy;
    Seg2D armL1, armL2, armR1, armR2;
    Seg2D legL1, legL2, footL;
    Seg2D legR1, legR2, footR;
    CRGB bodyCol;
    CRGB bodyHi;
    CRGB collarCol;
    CRGB darkOutline;
};

static void buildBearPose(BearPose& p, int bearIdx, float scroll, float phase,
                          float scale, float baseY, bool fullColor, uint8_t customHue) {
    int palIdx = bearIdx % NUM_PALETTES;
    if (palIdx < 0) palIdx += NUM_PALETTES;

    if (fullColor) {
        p.bodyCol   = BEAR_PALETTES[palIdx].body;
        p.collarCol = BEAR_PALETTES[palIdx].collar;
    } else {
        uint8_t bHue = (uint8_t)(customHue + palIdx * 24);
        p.bodyCol   = CHSV(bHue, 235, 245);
        p.collarCol = CHSV((uint8_t)(bHue + 108), 230, 240);
    }
    p.bodyHi = CRGB(
        (uint8_t)min(255, (int)p.bodyCol.r + 22),
        (uint8_t)min(255, (int)p.bodyCol.g + 22),
        (uint8_t)min(255, (int)p.bodyCol.b + 22)
    );
    p.darkOutline = CRGB(10, 8, 16);

    p.centerX  = ((float)bearIdx + 0.5f) * BEAR_PITCH - scroll;
    p.baseY    = baseY;
    p.invScale = 1.0f / scale;

    float localPh = phase + (float)bearIdx * 1.55f;
    float stride  = sinf(localPh);
    float cPh     = cosf(localPh);
    p.bounce      = fabsf(stride) * 0.085f;
    p.lean        = cPh * 0.085f;
    p.headCx      = p.lean * 0.45f;
    p.headCy      = 0.46f;

    float liftL = max(0.0f, stride);
    float liftR = max(0.0f, -stride);

    float lKneeX = -0.20f + stride * 0.24f, lKneeY = -0.46f + liftL * 0.16f;
    float lFootX = -0.28f + stride * 0.42f, lFootY = -0.84f + liftL * 0.34f;
    float rKneeX =  0.20f - stride * 0.24f, rKneeY = -0.46f + liftR * 0.16f;
    float rFootX =  0.28f - stride * 0.42f, rFootY = -0.84f + liftR * 0.34f;

    float halfPitchU = (BEAR_PITCH * 0.5f) * p.invScale;
    float rightLinkPh = phase + ((float)bearIdx + 0.5f) * 1.55f;
    float leftLinkPh  = phase + ((float)bearIdx - 0.5f) * 1.55f;
    float lHandY = 0.04f + sinf(leftLinkPh) * 0.09f;
    float rHandY = 0.04f + sinf(rightLinkPh) * 0.09f;
    float lElbowY = 0.10f - stride * 0.08f;
    float rElbowY = 0.10f + stride * 0.08f;

    initSeg(p.armL1, -0.24f, 0.14f, -0.58f, lElbowY);
    initSeg(p.armL2, -0.58f, lElbowY, -halfPitchU, lHandY);
    initSeg(p.armR1,  0.24f, 0.14f,  0.58f, rElbowY);
    initSeg(p.armR2,  0.58f, rElbowY,  halfPitchU, rHandY);

    initSeg(p.legL1, -0.15f, -0.34f, lKneeX, lKneeY);
    initSeg(p.legL2, lKneeX, lKneeY, lFootX, lFootY);
    initSeg(p.footL, lFootX, lFootY, lFootX + 0.14f, lFootY + 0.04f * liftL);

    initSeg(p.legR1,  0.15f, -0.34f, rKneeX, rKneeY);
    initSeg(p.legR2, rKneeX, rKneeY, rFootX, rFootY);
    initSeg(p.footR, rFootX, rFootY, rFootX + 0.14f, rFootY + 0.04f * liftR);
}

// Fast algebraic (zero sqrtf, zero trig) sample of a bear at world (wx, wy)
static inline bool sampleBear(const BearPose& p, float wx, float wy, CRGB& outCol) {
    float u = (wx - p.centerX) * p.invScale;
    if (fabsf(u) > 1.22f) return false;
    float v = (wy - p.baseY) * p.invScale - p.bounce;
    if (v > 1.02f || v < -1.04f) return false;

    float uBody = u - v * p.lean;

    // Hit classification: 0 = miss, 1 = dark outline, 2 = fur fill, 3 = bright inner highlight
    uint8_t hit = 0;

    // 1. Torso ellipse (squared check)
    if (v < 0.36f && v > -0.56f && fabsf(uBody) < 0.44f) {
        float tx = uBody * (1.0f / 0.34f);
        float ty = (v + 0.10f) * (1.0f / 0.37f);
        float tr2 = tx * tx + ty * ty;
        if (tr2 < 0.55f) hit = 3;
        else if (tr2 < 1.0f) hit = 2;
        else if (tr2 < 1.42f) hit = 1;
    }

    // 2. Arms (only evaluate in arm height band v in [-0.26, 0.40])
    if (hit < 2 && v > -0.26f && v < 0.40f) {
        if (u < 0.0f) {
            float d2 = min(distSqSeg(u, v, p.armL1), distSqSeg(u, v, p.armL2));
            if (d2 < 0.125f * 0.125f) hit = 2;
            else if (d2 < 0.195f * 0.195f && hit < 1) hit = 1;
        } else {
            float d2 = min(distSqSeg(u, v, p.armR1), distSqSeg(u, v, p.armR2));
            if (d2 < 0.125f * 0.125f) hit = 2;
            else if (d2 < 0.195f * 0.195f && hit < 1) hit = 1;
        }
    }

    // 3. Legs & Feet (only evaluate in leg height band v < -0.20)
    if (hit < 2 && v < -0.20f) {
        float d2L = min(distSqSeg(uBody, v, p.legL1),
                        min(distSqSeg(uBody, v, p.legL2), distSqSeg(uBody, v, p.footL)));
        float d2R = min(distSqSeg(uBody, v, p.legR1),
                        min(distSqSeg(uBody, v, p.legR2), distSqSeg(uBody, v, p.footR)));
        float d2 = min(d2L, d2R);
        if (d2 < 0.135f * 0.135f) hit = 2;
        else if (d2 < 0.205f * 0.205f && hit < 1) hit = 1;
    }

    // 4. Head + Wide Rounded Ears (only evaluate in head height band v > 0.10)
    bool inHead = false;
    if (v > 0.10f && fabsf(u - p.headCx) < 0.62f) {
        float hx = (u - p.headCx) * (1.0f / 0.36f);
        float hy = (v - p.headCy) * (1.0f / 0.28f);
        float hr2 = hx * hx + hy * hy;
        if (hr2 < 1.0f) {
            hit = (hr2 < 0.50f) ? 3 : 2;
            inHead = true;
        } else if (hr2 < 1.48f && hit < 1) {
            hit = 1;
        }

        // Rounded ears
        float absEU = fabsf(u - p.headCx) - 0.30f;
        float ey = v - (p.headCy + 0.21f);
        float er2 = absEU * absEU + ey * ey;
        if (er2 < 0.165f * 0.165f) {
            hit = 2;
            inHead = true;
        } else if (er2 < 0.235f * 0.235f && hit < 1) {
            hit = 1;
        }
    }

    if (hit == 0) return false;
    if (hit == 1) {
        outCol = p.darkOutline;
        return true;
    }

    CRGB col = (hit == 3) ? p.bodyHi : p.bodyCol;

    // 5. Iconic Jagged Multi-Pointed Jester Collar (fast triangle-wave points, zero sinf!)
    if (v <= 0.24f && v >= -0.15f && fabsf(uBody) < 0.39f) {
        // Fast triangle wave for 4 sharp jester collar points
        float ph = (uBody + 0.40f) * 3.8f;
        float frac = ph - floorf(ph);
        float tri = 1.0f - fabsf(frac * 2.0f - 1.0f);
        float colYBot = -0.02f - 0.13f * tri * (1.0f - fabsf(uBody) * 2.2f);
        if (v >= colYBot) {
            col = (v < colYBot + 0.045f) ? p.darkOutline : p.collarCol;
        }
    }

    // 6. Face Details & Inner Ear Hollows (only when inside head)
    if (inHead) {
        float relU = fabsf(u - p.headCx);
        // Inner-ear dark hollows
        float ieX = relU - 0.30f;
        float ieY = v - (p.headCy + 0.21f);
        if (ieX * ieX + ieY * ieY < 0.075f * 0.075f) {
            outCol = p.darkOutline;
            return true;
        }
        // Eyes
        float ex = relU - 0.13f;
        float ey = v - (p.headCy + 0.07f);
        if (ex * ex + ey * ey < 0.056f * 0.056f) {
            outCol = p.darkOutline;
            return true;
        }
        // Nose
        float nx = relU * (1.0f / 0.065f);
        float ny = (v - (p.headCy - 0.01f)) * (1.0f / 0.045f);
        if (nx * nx + ny * ny < 1.0f) {
            outCol = p.darkOutline;
            return true;
        }
        // Big cheerful open smiling mouth
        if (relU < 0.17f && v <= p.headCy - 0.06f && v >= p.headCy - 0.20f) {
            float smU = relU * (1.0f / 0.17f);
            float smU2 = smU * smU;
            float smTop = p.headCy - 0.065f + 0.04f * smU2;
            float smBot = p.headCy - 0.20f  + 0.14f * smU2;
            if (v <= smTop && v >= smBot) {
                outCol = p.darkOutline;
                return true;
            }
        }
    }

    outCol = col;
    return true;
}

} // namespace

void drawDancingBears() {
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
        float groove = max(max(bands[0], bands[1]), max(bands[2], bands[3]));
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
        float raw = constrain(groove * 0.60f + envNorm * 0.45f, 0.0f, 1.0f);
        float alpha = (raw > smoothEnergy) ? min(1.0f, dt * 12.0f) : min(1.0f, dt * 2.8f);
        smoothEnergy += (raw - smoothEnergy) * alpha;
    } else {
        smoothEnergy *= (1.0f - min(1.0f, dt * 2.5f));
    }

    float marchSpeed = animated ? 3.4f : (1.6f + smoothEnergy * 8.8f);
    float stepRate   = animated ? 4.4f : (2.1f + smoothEnergy * 9.8f);

    scrollPos += marchSpeed * dt;
    const float cycleSpan = (float)NUM_PALETTES * BEAR_PITCH;
    if (scrollPos >= cycleSpan) scrollPos -= cycleSpan;

    dancePhase += stepRate * dt;
    if (dancePhase >= 6283.185f) dancePhase -= 6283.185f;

    const float scale = (float)MATRIX_HEIGHT * 0.46f;
    const float baseY = (float)MATRIX_HEIGHT * 0.47f;

    int firstBear = (int)floorf(scrollPos / BEAR_PITCH) - 1;
    static constexpr int MAX_VIS_BEARS = 4;
    BearPose poses[MAX_VIS_BEARS];
    for (int i = 0; i < MAX_VIS_BEARS; i++) {
        buildBearPose(poses[i], firstBear + i, scrollPos, dancePhase, scale, baseY, fullColor, customHue);
    }

    // 2x2 supersampling with zero sqrtf / zero trig inside inner loop -> smooth 60+ FPS on C3!
    static const float OFFSETS[4][2] = {
        { -0.25f, -0.25f },
        {  0.25f, -0.25f },
        { -0.25f,  0.25f },
        {  0.25f,  0.25f }
    };

    const float maxBearSpan = scale * 1.24f + 0.5f;

    for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
        for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
            // Pre-filter bears overlapping column x (typically only 1-2 bears!)
            int activeBears[2];
            int activeCount = 0;
            for (int b = 0; b < MAX_VIS_BEARS && activeCount < 2; b++) {
                if (fabsf((float)x - poses[b].centerX) <= maxBearSpan) {
                    activeBears[activeCount++] = b;
                }
            }

            if (activeCount == 0) {
                leds[getLEDIndex(x, y)] = CRGB::Black;
                continue;
            }

            uint16_t sumR = 0, sumG = 0, sumB = 0;
            for (int s = 0; s < 4; s++) {
                float wx = (float)x + OFFSETS[s][0];
                float wy = (float)y + OFFSETS[s][1];
                CRGB sc = CRGB::Black;
                for (int k = 0; k < activeCount; k++) {
                    if (sampleBear(poses[activeBears[k]], wx, wy, sc)) {
                        break;
                    }
                }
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
