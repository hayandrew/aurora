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
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            trailGlow[y][x] = 0.0f;
            trailHeat[y][x] = 0.4f;
        }
    }
    for (int i = 0; i < MAX_ORBITERS; i++) {
        spawnOrbiter(orbiters[i], true);
    }
    initialized = true;
}

static CRGB sampleHorizonColor(float heat, float intensity, bool fullColor, uint8_t customHue) {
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
        float bass = (bands[0] + bands[1]) * 0.45f;
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 3000.0f, 0.0f, 1.0f);
        float raw = constrain(bass * 0.6f + envNorm * 0.4f, 0.0f, 1.0f);
        float alpha = (raw > smoothEnergy) ? min(1.0f, dt * 8.0f) : min(1.0f, dt * 2.6f);
        smoothEnergy += (raw - smoothEnergy) * alpha;
    } else {
        smoothEnergy *= (1.0f - min(1.0f, dt * 2.5f));
    }

    ringPhase += dt * (1.25f + smoothEnergy * 1.4f);

    const float cx = ((float)MATRIX_WIDTH - 1.0f) * 0.5f;
    const float cy = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;
    const float horizonR = getHorizonRadius();
    const float ringR = horizonR + 0.85f;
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
        // Keplerian-inspired acceleration as particles spiral inward
        float angularVel = (p.baseSpeed / powf(normR, 1.25f)) * (0.72f + smoothEnergy * 0.55f);
        float radialVel = (p.infallRate / powf(normR, 0.85f)) * (0.75f + smoothEnergy * 0.45f);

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
                float w = expf(-d2 * 2.2f) * pBri;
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

    // Render black hole void, fluctuating photon ring, and spiraling particle trails
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        float dy = (float)y - cy;
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            float dx = (float)x - cx;
            float r = sqrtf(dx * dx + dy * dy);

            // Antialiased black event horizon void (1px smoothstep edge)
            const float aaHalfWidth = 0.5f;
            if (r <= horizonR - aaHalfWidth) {
                leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = CRGB::Black;
                continue;
            }
            float voidMask = 1.0f;
            if (r < horizonR + aaHalfWidth) {
                float t = (r - (horizonR - aaHalfWidth)) / (2.0f * aaHalfWidth);
                voidMask = t * t * (3.0f - 2.0f * t);
            }

            float ang = atan2f(dy, dx);

            // Fluctuating relativistic photon ring around the void
            float ringDist = fabsf(r - ringR);
            float ringProfile = expf(-(ringDist * ringDist) * 1.45f);
            float doppler = 0.68f + 0.32f * sinf(ang - ringPhase * 1.35f);
            float shimmer = 0.80f + 0.20f * sinf(ang * 3.0f + ringPhase * 2.6f)
                                  + 0.14f * cosf(ang * 2.0f - ringPhase * 1.85f);
            float ringBri = ringProfile * doppler * shimmer * (0.68f + smoothEnergy * 0.38f);
            float ringHeat = constrain(0.35f + ringProfile * 0.45f + doppler * 0.22f, 0.0f, 1.0f);

            // Subtle outer accretion haze
            float outerHaze = expf(-((r - ringR) * (r - ringR)) * 0.14f) * 0.12f * shimmer;

            float pGlow = trailGlow[y][x];
            float totalBri = constrain((ringBri + outerHaze + pGlow * 0.92f) * voidMask, 0.0f, 1.0f);
            float heatMix = (pGlow > 0.02f)
                                ? (ringHeat * ringBri + trailHeat[y][x] * pGlow) / (ringBri + pGlow + 0.0001f)
                                : ringHeat;

            leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = sampleHorizonColor(heatMix, totalBri, fullColor, customHue);
        }
    }
}
