#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Event Horizon: Glowing accretion particles orbit a completely black central void,
// accelerating as they spiral inward toward a fluctuating burnt-orange, gold, and crimson photon ring.
namespace {

struct OrbitParticle {
    float angle;
    float radius;
    float baseSpeed;
    float infallRate;
    float heat; // 0 = crimson, 0.5 = burnt orange, 1.0 = hot gold
    float brightness;
};

static constexpr int MAX_ORBITERS = 26;
static OrbitParticle orbiters[MAX_ORBITERS];
static float trailGlow[MATRIX_HEIGHT][MATRIX_WIDTH];
static float trailHeat[MATRIX_HEIGHT][MATRIX_WIDTH];
static float lutVoidMask[MATRIX_HEIGHT][MATRIX_WIDTH];
static float lutRingProfile[MATRIX_HEIGHT][MATRIX_WIDTH];
static float lutOuterHaze[MATRIX_HEIGHT][MATRIX_WIDTH];
static float lutCosA[MATRIX_HEIGHT][MATRIX_WIDTH];
static float lutSinA[MATRIX_HEIGHT][MATRIX_WIDTH];
static bool initialized = false;
static float ringPhase = 0.0f;
static float smoothEnergy = 0.0f;

static float getHorizonRadius() {
    float minDim = (float)min((int)MATRIX_WIDTH, (int)MATRIX_HEIGHT);
    return max(2.1f, minDim * 0.165f); // ~2.64px on 16x16 -> solid pitch-black core
}

static void spawnOrbiter(OrbitParticle& p, bool randomRadius) {
    float maxR = (float)max((int)MATRIX_WIDTH, (int)MATRIX_HEIGHT) * 0.56f;
    float minR = getHorizonRadius() + 0.55f;
    p.angle = (float)random(0, 6283) / 1000.0f;
    p.radius = randomRadius
                   ? (minR + ((float)random(0, 1000) / 1000.0f) * (maxR - minR))
                   : (maxR * (0.82f + (float)random(0, 220) / 1000.0f));
    p.baseSpeed = 1.45f + ((float)random(0, 90) / 100.0f);
    p.infallRate = 0.55f + ((float)random(0, 65) / 100.0f);
    p.heat = (float)random(0, 100) / 100.0f;
    p.brightness = 0.72f + ((float)random(0, 28) / 100.0f);
}

static void initEventHorizon() {
    const float cx = ((float)MATRIX_WIDTH - 1.0f) * 0.5f;
    const float cy = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;
    const float horizonR = getHorizonRadius();
    const float ringR = horizonR + 0.85f;
    const float aaHalfWidth = 0.5f;

    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        float dy = (float)y - cy;
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            float dx = (float)x - cx;
            float r = sqrtf(dx * dx + dy * dy);

            if (r <= horizonR - aaHalfWidth) {
                lutVoidMask[y][x] = 0.0f;
            } else if (r < horizonR + aaHalfWidth) {
                float t = (r - (horizonR - aaHalfWidth)) / (2.0f * aaHalfWidth);
                lutVoidMask[y][x] = t * t * (3.0f - 2.0f * t);
            } else {
                lutVoidMask[y][x] = 1.0f;
            }

            float ringDist = r - ringR;
            float ringDist2 = ringDist * ringDist;
            lutRingProfile[y][x] = expf(-ringDist2 * 1.45f);
            lutOuterHaze[y][x]   = expf(-ringDist2 * 0.14f) * 0.12f;

            if (r > 1e-4f) {
                lutCosA[y][x] = dx / r;
                lutSinA[y][x] = dy / r;
            } else {
                lutCosA[y][x] = 1.0f;
                lutSinA[y][x] = 0.0f;
            }

            trailGlow[y][x] = 0.0f;
            trailHeat[y][x] = 0.4f;
        }
    }
    for (int i = 0; i < MAX_ORBITERS; i++) {
        spawnOrbiter(orbiters[i], true);
    }
    initialized = true;
}

static CRGB sampleHorizonColor(float heat, float intensity, bool fullColor, uint8_t customHue, float redShift) {
    intensity = constrain(intensity, 0.0f, 1.0f);
    if (intensity < 0.01f) return CRGB::Black;

    if (!fullColor) {
        uint8_t h = (uint8_t)(customHue + (int)(heat * 26.0f) - 10);
        uint8_t s = (uint8_t)constrain((int)(255.0f - heat * 75.0f), 140, 255);
        uint8_t v = (uint8_t)constrain((int)(intensity * 255.0f), 0, 255);
        return CHSV(h, s, v);
    }

    // Palette: Deep Crimson -> Burnt Orange -> Luminous Gold
    heat = constrain(heat, 0.0f, 1.0f);
    float r, g, b;
    if (heat < 0.5f) {
        float t = heat * 2.0f;
        // Crimson (175, 16, 22) -> Burnt Orange (245, 92, 12)
        r = 175.0f + 70.0f * t;
        g = 16.0f  + 76.0f * t;
        b = 22.0f  - 10.0f * t;
    } else {
        float t = (heat - 0.5f) * 2.0f;
        // Burnt Orange (245, 92, 12) -> Hot Gold (255, 214, 76)
        r = 245.0f + 10.0f * t;
        g = 92.0f  + 122.0f * t;
        b = 12.0f  + 64.0f * t;
    }

    // Occasional brief flare into bright electric blue with a blazing white-hot core
    if (redShift > 0.005f) {
        float hotCore = constrain((heat * intensity - 0.45f) * 2.5f, 0.0f, 1.0f);
        hotCore *= hotCore;
        float br = 16.0f  + 34.0f  * heat + 205.0f * hotCore;
        float bg = 110.0f + 95.0f  * heat + 50.0f  * hotCore;
        float bb = 255.0f;
        r += (br - r) * redShift;
        g += (bg - g) * redShift;
        b += (bb - b) * redShift;
    }

    return CRGB((uint8_t)constrain((int)(r * intensity), 0, 255),
                (uint8_t)constrain((int)(g * intensity), 0, 255),
                (uint8_t)constrain((int)(b * intensity), 0, 255));
}

} // namespace

void drawEventHorizon() {
    if (!initialized) {
        initEventHorizon();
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
        float bass = max(bands[0], bands[1]);
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
        float raw = constrain(bass * 0.60f + envNorm * 0.45f, 0.0f, 1.0f);
        float alpha = (raw > smoothEnergy) ? min(1.0f, dt * 12.0f) : min(1.0f, dt * 2.8f);
        smoothEnergy += (raw - smoothEnergy) * alpha;
    } else {
        smoothEnergy *= (1.0f - min(1.0f, dt * 2.5f));
    }

    ringPhase += dt * (animated ? 1.25f : (0.65f + smoothEnergy * 3.4f));

    // Very slow, hypnotic morph from warm amber/crimson into white & bright blue and back
    static bool redShiftActive = false;
    static float redShiftTimer = 0.0f;
    static float redShiftDuration = 16.0f;
    static float redShiftCooldown = 6.0f;
    float redShiftAmt = 0.0f;
    if (!redShiftActive) {
        redShiftCooldown -= dt;
        if (redShiftCooldown <= 0.0f) {
            redShiftActive = true;
            redShiftTimer = 0.0f;
            redShiftDuration = 14.0f + ((float)random(0, 600) / 100.0f); // 14s - 20s slow morph
        }
    } else {
        redShiftTimer += dt;
        if (redShiftTimer >= redShiftDuration) {
            redShiftActive = false;
            redShiftCooldown = 10.0f + ((float)random(0, 800) / 100.0f); // 10s - 18s warm dwell
        } else {
            float s = sinf((redShiftTimer / redShiftDuration) * 3.14159265f);
            redShiftAmt = s * s; // Ultra-smooth ease in (~8s) -> peak blue/white -> ease out (~8s)
        }
    }

    const float cx = ((float)MATRIX_WIDTH - 1.0f) * 0.5f;
    const float cy = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;
    const float horizonR = getHorizonRadius();
    const float maxR = (float)max((int)MATRIX_WIDTH, (int)MATRIX_HEIGHT) * 0.56f;

    // Smooth exponential fade on orbital particle trails
    float decay = expf(-dt * 4.4f);
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            trailGlow[y][x] *= decay;
        }
    }

    // Update spiraling particles — accelerate angular & radial velocity as r approaches horizon
    for (int i = 0; i < MAX_ORBITERS; i++) {
        OrbitParticle& p = orbiters[i];
        float normR = max(0.28f, p.radius / maxR);
        // Fast algebraic Keplerian-inspired acceleration (zero powf)
        float invNormR = 1.0f / normR;
        float angScale = animated ? 0.72f : (0.42f + smoothEnergy * 1.95f);
        float radScale = animated ? 0.75f : (0.45f + smoothEnergy * 1.65f);
        float angularVel = p.baseSpeed * invNormR * (0.75f + 0.25f * invNormR) * angScale;
        float radialVel = p.infallRate * (0.4f + 0.6f * invNormR) * radScale;

        p.angle += angularVel * dt;
        if (p.angle > 6.2831853f) p.angle -= 6.2831853f;
        p.radius -= radialVel * dt;

        if (p.radius <= horizonR - 0.15f) {
            spawnOrbiter(p, false);
            continue;
        }

        float px = cx + cosf(p.angle) * p.radius;
        float py = cy + sinf(p.angle) * p.radius;

        // Particles heat up from crimson/orange toward bright gold near the photon ring
        float proximity = 1.0f - constrain((p.radius - horizonR) / (maxR - horizonR), 0.0f, 1.0f);
        float pHeat = constrain(p.heat * 0.45f + proximity * 0.72f, 0.0f, 1.0f);
        float pBri = p.brightness * (0.45f + proximity * 0.70f);

        int ix = (int)roundf(px);
        int iy = (int)roundf(py);
        for (int oy = -1; oy <= 1; oy++) {
            int gy = iy + oy;
            if (gy < 0 || gy >= MATRIX_HEIGHT) continue;
            for (int ox = -1; ox <= 1; ox++) {
                int gx = ix + ox;
                if (gx < 0 || gx >= MATRIX_WIDTH) continue;
                float dx = (float)gx - px;
                float dy = (float)gy - py;
                float d2 = dx * dx + dy * dy;
                float falloff = 1.0f - d2 * 0.42f;
                if (falloff <= 0.0f) continue;
                float w = falloff * falloff * pBri;
                if (w > 0.02f) {
                    float prev = trailGlow[gy][gx];
                    float next = min(1.35f, prev + w * 0.65f);
                    float blend = w / (prev + w + 0.001f);
                    trailHeat[gy][gx] += (pHeat - trailHeat[gy][gx]) * blend;
                    trailGlow[gy][gx] = next;
                }
            }
        }
    }

    // Precompute ring phase trig once per frame outside pixel loop
    float p1 = ringPhase * 1.35f;
    float p2 = ringPhase * 2.6f;
    float p3 = ringPhase * 1.85f;
    float sp1 = sinf(p1), cp1 = cosf(p1);
    float sp2 = sinf(p2), cp2 = cosf(p2);
    float sp3 = sinf(p3), cp3 = cosf(p3);
    float energyGain = animated ? 0.68f : (0.44f + smoothEnergy * 0.95f);

    // Render black hole void, fluctuating photon ring, and spiraling particle trails (zero trig/sqrtf/expf)
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            float voidMask = lutVoidMask[y][x];
            if (voidMask <= 0.0f) {
                leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = CRGB::Black;
                continue;
            }

            float c1 = lutCosA[y][x];
            float s1 = lutSinA[y][x];
            float c2 = c1 * c1 - s1 * s1;
            float s2 = 2.0f * s1 * c1;
            float c3 = c2 * c1 - s2 * s1;
            float s3 = s2 * c1 + c2 * s1;

            float doppler = 0.68f + 0.32f * (s1 * cp1 - c1 * sp1);
            float shimmer = 0.80f + 0.20f * (s3 * cp2 + c3 * sp2)
                                  + 0.14f * (c2 * cp3 + s2 * sp3);

            float ringProfile = lutRingProfile[y][x];
            float ringBri = ringProfile * doppler * shimmer * energyGain;
            float ringHeat = constrain(0.35f + ringProfile * 0.45f + doppler * 0.22f, 0.0f, 1.0f);
            float outerHaze = lutOuterHaze[y][x] * shimmer;

            float pGlow = trailGlow[y][x];
            float totalBri = constrain((ringBri + outerHaze + pGlow * 0.92f) * voidMask, 0.0f, 1.0f);
            float heatMix = (pGlow > 0.02f)
                                ? (ringHeat * ringBri + trailHeat[y][x] * pGlow) / (ringBri + pGlow + 0.0001f)
                                : ringHeat;

            leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = sampleHorizonColor(heatMix, totalBri, fullColor, customHue, redShiftAmt);
        }
    }
}
