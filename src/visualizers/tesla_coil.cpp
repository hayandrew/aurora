#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Tesla Coil: A round high-voltage central electrode with cinematic, sub-pixel
// antialiased lightning bolts, forked plasma arcs, ionized afterglow, and
// sound-reactive strike intensity (optimized for both ESP32-S3 and ESP32-C3).
namespace {

static constexpr int MAX_BOLTS = 6;
static constexpr int BOLT_SEGMENTS = 5;

struct LightningBolt {
    float angle;
    float angularVel;  // gentle plasma whip/crawl
    float reach;       // fraction of max radius
    float life;        // 1.0 -> 0.0
    float decayRate;
    float intensity;
    float kinks[BOLT_SEGMENTS + 1]; // persistent perpendicular offsets
    float forkDir;     // +1 or -1 for secondary branch
    bool hasFork;
    uint16_t flickerSeed;
    bool active;
};

static LightningBolt bolts[MAX_BOLTS];
static float coreBuf[MATRIX_HEIGHT][MATRIX_WIDTH]; // incandescent white-hot filament
static float haloBuf[MATRIX_HEIGHT][MATRIX_WIDTH]; // ionized electric plasma bloom
static bool initialized = false;
static float smoothBass = 0.0f;
static float smoothHigh = 0.0f;
static float smoothEnergy = 0.0f;
static float smoothBoltLoad = 0.0f;
static float spawnAccum = 0.0f;
static float corePhase = 0.0f;

// Autonomous high-voltage surge state for Animated (mic-muted) mode
static bool animSurgeActive = false;
static float animSurgeTimer = 0.0f;
static float animSurgeDuration = 2.4f;
static float animSurgeCooldown = 1.8f; // show first purple discharge soon after entering muted mode
static float animSurgePeak = 0.92f;
static float animWavePhase = 0.0f;
static float animCracklePhase = 0.0f;

static float randSigned() {
    return ((float)random(-1000, 1001)) * 0.001f;
}

static void spawnBolt(float energy, float high) {
    int slot = -1;
    float minLife = 2.0f;
    int oldest = 0;
    for (int i = 0; i < MAX_BOLTS; i++) {
        if (!bolts[i].active) {
            slot = i;
            break;
        }
        if (bolts[i].life < minLife) {
            minLife = bolts[i].life;
            oldest = i;
        }
    }
    if (slot < 0) slot = oldest;

    LightningBolt& b = bolts[slot];
    b.angle = ((float)random(0, 6283)) * 0.001f;
    b.angularVel = randSigned() * (0.9f + energy * 1.4f);
    b.reach = constrain(0.55f + energy * 0.45f + ((float)random(0, 16)) * 0.01f, 0.50f, 1.0f);
    b.life = 1.0f;
    b.decayRate = 2.6f + ((float)random(0, 22)) * 0.1f;
    b.intensity = constrain(0.62f + energy * 0.35f + high * 0.25f, 0.55f, 1.0f);
    b.hasFork = (b.intensity > 0.68f) && (random(0, 100) < (int)(35 + energy * 50.0f));
    b.forkDir = (random(0, 2) == 0) ? 1.0f : -1.0f;
    b.flickerSeed = (uint16_t)random(1, 65535);

    // Pre-shape organic lightning kinks (tapered at start & tip)
    b.kinks[0] = 0.0f;
    for (int s = 1; s < BOLT_SEGMENTS; s++) {
        float t = (float)s / (float)BOLT_SEGMENTS;
        float env = 4.0f * t * (1.0f - t); // smooth parabolic envelope, zero sinf
        b.kinks[s] = randSigned() * (1.45f * env);
    }
    b.kinks[BOLT_SEGMENTS] = randSigned() * 0.45f;
    b.active = true;
}

static void initTeslaCoil() {
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            coreBuf[y][x] = 0.0f;
            haloBuf[y][x] = 0.0f;
        }
    }
    for (int i = 0; i < MAX_BOLTS; i++) {
        bolts[i].active = false;
    }
    initialized = true;
}

// Analytical sub-pixel antialiased capsule segment (zero sqrtf/expf per pixel)
static void drawAntialiasedBoltSegment(float x0, float y0, float x1, float y1,
                                       float coreStrength, float haloStrength) {
    float vx = x1 - x0;
    float vy = y1 - y0;
    float len2 = vx * vx + vy * vy;
    float invLen2 = (len2 > 0.0001f) ? (1.0f / len2) : 0.0f;

    int minX = max(0, (int)floorf(min(x0, x1)) - 2);
    int maxX = min((int)MATRIX_WIDTH - 1, (int)ceilf(max(x0, x1)) + 2);
    int minY = max(0, (int)floorf(min(y0, y1)) - 2);
    int maxY = min((int)MATRIX_HEIGHT - 1, (int)ceilf(max(y0, y1)) + 2);

    // Core radius^2 = 0.85 (sub-pixel sharp filament), Halo radius^2 = 3.8 (cinematic bloom)
    constexpr float INV_CORE_R2 = 1.0f / 0.85f;
    constexpr float INV_HALO_R2 = 1.0f / 3.80f;

    for (int y = minY; y <= maxY; y++) {
        float py = (float)y;
        for (int x = minX; x <= maxX; x++) {
            float px = (float)x;
            float t = ((px - x0) * vx + (py - y0) * vy) * invLen2;
            if (t < 0.0f) t = 0.0f;
            else if (t > 1.0f) t = 1.0f;

            float dx = px - (x0 + vx * t);
            float dy = py - (y0 + vy * t);
            float d2 = dx * dx + dy * dy;

            if (d2 < 3.80f) {
                float h = 1.0f - d2 * INV_HALO_R2;
                float hVal = (h * h) * haloStrength;
                if (hVal > haloBuf[y][x]) {
                    haloBuf[y][x] = min(1.25f, haloBuf[y][x] + hVal * 0.65f);
                }
                if (d2 < 0.85f) {
                    float c = 1.0f - d2 * INV_CORE_R2;
                    float cVal = (c * c) * coreStrength;
                    coreBuf[y][x] = min(1.25f, max(coreBuf[y][x], cVal));
                }
            }
        }
    }
}

static CRGB shadePlasma(float core, float halo, float energy, bool fullColor, uint8_t customHue) {
    float total = max(core, halo);
    if (total < 0.015f) return CRGB::Black;

    core = constrain(core, 0.0f, 1.0f);
    halo = constrain(halo, 0.0f, 1.0f);

    if (!fullColor) {
        // Custom hue with incandescent white-hot filament core
        uint8_t h = (uint8_t)(customHue + (int)((halo - core) * 14.0f));
        uint8_t s = (uint8_t)constrain((int)(255.0f - core * 215.0f), 25, 255);
        uint8_t v = (uint8_t)constrain((int)(max(core, halo * 0.92f) * 255.0f), 0, 255);
        return CHSV(h, s, v);
    }

    // Low hum = electric blue; as audio energy & bolt intensity rise -> vivid electric purple
    float purpleMix = constrain(energy * 0.95f + total * 0.60f - 0.08f, 0.0f, 1.0f);
    purpleMix = purpleMix * purpleMix * (3.0f - 2.0f * purpleMix);

    // Electric blue ramp (low hum)
    float rBlue = halo * halo * 18.0f + core * 175.0f;
    float gBlue = halo * 120.0f + core * 235.0f;
    float bBlue = halo * 255.0f + core * 255.0f;

    // Electric purple ramp (high intensity)
    float rPurp = halo * 185.0f + core * 250.0f;
    float gPurp = halo * halo * 18.0f + core * 195.0f;
    float bPurp = halo * 255.0f + core * 255.0f;

    float invMix = 1.0f - purpleMix;
    float r = rBlue * invMix + rPurp * purpleMix;
    float g = gBlue * invMix + gPurp * purpleMix;
    float b = bBlue * invMix + bPurp * purpleMix;

    return CRGB((uint8_t)constrain((int)r, 0, 255),
                (uint8_t)constrain((int)g, 0, 255),
                (uint8_t)constrain((int)b, 0, 255));
}

} // namespace

void drawTeslaCoil() {
    if (!initialized) {
        initTeslaCoil();
    }

    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = nowMs;

    bool animated = LEDManager::isAnimatedMode();
    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    float transient = 0.0f;
    if (!animated) {
        float* bands = AudioProcessor::getFrequencyBands();
        float bass = constrain((bands[0] + bands[1]) * 0.50f, 0.0f, 1.0f);
        float high = constrain((bands[2] + bands[3]) * 0.55f, 0.0f, 1.0f);
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 2500.0f, 0.0f, 1.0f);
        float rawEnergy = constrain(bass * 0.45f + high * 0.30f + envNorm * 0.25f, 0.0f, 1.0f);

        transient = max(0.0f, rawEnergy - smoothEnergy);
        smoothBass += (bass - smoothBass) * min(1.0f, dt * 10.0f);
        smoothHigh += (high - smoothHigh) * min(1.0f, dt * 12.0f);
        float alpha = (rawEnergy > smoothEnergy) ? min(1.0f, dt * 12.0f) : min(1.0f, dt * 3.2f);
        smoothEnergy += (rawEnergy - smoothEnergy) * alpha;
    } else {
        // Autonomous high-voltage cycle: alternate calm electric-blue hum with
        // vivid electric-purple discharge surges (so muted mode displays full arc range)
        animWavePhase += dt * 1.2f;
        if (animWavePhase > 6.2831853f) animWavePhase -= 6.2831853f;
        animCracklePhase += dt * 7.5f;
        if (animCracklePhase > 6.2831853f) animCracklePhase -= 6.2831853f;

        float crackle = 0.5f + 0.5f * sinf(animCracklePhase);
        float surgeEnv = 0.0f;
        if (!animSurgeActive) {
            animSurgeCooldown -= dt;
            if (animSurgeCooldown <= 0.0f) {
                animSurgeActive = true;
                animSurgeTimer = 0.0f;
                animSurgeDuration = 2.0f + ((float)random(0, 180)) * 0.01f; // 2.0s - 3.8s purple surge
                animSurgePeak = 0.82f + ((float)random(0, 19)) * 0.01f;     // 0.82 - 1.00 peak energy
            }
        } else {
            animSurgeTimer += dt;
            if (animSurgeTimer >= animSurgeDuration) {
                animSurgeActive = false;
                animSurgeCooldown = 2.2f + ((float)random(0, 260)) * 0.01f; // 2.2s - 4.8s blue dwell
            } else {
                float u = animSurgeTimer / animSurgeDuration;
                if (u < 0.10f) {
                    float r = u / 0.10f;
                    surgeEnv = r * (2.0f - r); // crisp breakdown ramp-up
                } else if (u < 0.78f) {
                    surgeEnv = 0.82f + 0.18f * crackle; // sustained crackling purple plateau
                } else {
                    float f = (1.0f - u) / 0.22f;
                    surgeEnv = f * f * (3.0f - 2.0f * f); // smooth falloff back to blue
                }
            }
        }

        float idleHum = 0.06f + 0.07f * (0.5f + 0.5f * sinf(animWavePhase));
        float rawEnergy = constrain(idleHum + surgeEnv * animSurgePeak, 0.0f, 1.0f);
        float rawHigh = constrain(idleHum * 0.8f + surgeEnv * (0.65f + 0.30f * crackle), 0.0f, 1.0f);

        smoothBass += (rawEnergy - smoothBass) * min(1.0f, dt * 10.0f);
        smoothHigh += (rawHigh - smoothHigh) * min(1.0f, dt * 12.0f);
        float alpha = (rawEnergy > smoothEnergy) ? min(1.0f, dt * 10.0f) : min(1.0f, dt * 3.2f);
        smoothEnergy += (rawEnergy - smoothEnergy) * alpha;
    }

    corePhase += dt * (2.8f + smoothEnergy * 8.5f);

    // Core filament snaps out fast; ionized plasma halo lingers for cinematic afterglow
    float coreDecay = max(0.0f, 1.0f - dt * 18.0f);
    float haloDecay = max(0.0f, 1.0f - dt * 6.5f);
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            coreBuf[y][x] *= coreDecay;
            haloBuf[y][x] *= haloDecay;
        }
    }

    // Spawn arcs on audio transients and sustained energy
    float spawnRate = animated
        ? (2.0f + smoothEnergy * 8.5f + smoothHigh * 3.5f)
        : (1.2f + smoothEnergy * 15.0f + smoothHigh * 7.5f);
    spawnAccum += spawnRate * dt;
    if (transient > 0.13f) {
        spawnBolt(smoothEnergy, smoothHigh);
        if (transient > 0.26f) {
            spawnBolt(smoothEnergy, smoothHigh);
        }
    }
    int maxSpawns = 3;
    while (spawnAccum >= 1.0f && maxSpawns > 0) {
        spawnAccum -= 1.0f;
        spawnBolt(smoothEnergy, smoothHigh);
        maxSpawns--;
    }
    if (spawnAccum > 2.0f) spawnAccum = 0.0f;

    const float cx = ((float)MATRIX_WIDTH - 1.0f) * 0.5f;
    const float cy = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;
    const float maxX = (float)(MATRIX_WIDTH - 1);
    const float maxY = (float)(MATRIX_HEIGHT - 1);

    // Update & render active cinematic lightning bolts
    float activeLightning = 0.0f;
    for (int i = 0; i < MAX_BOLTS; i++) {
        LightningBolt& b = bolts[i];
        if (!b.active) continue;

        b.life -= b.decayRate * dt;
        if (b.life <= 0.0f) {
            b.active = false;
            continue;
        }

        // Subtle plasma arc crawl/whip
        b.angle += b.angularVel * dt;
        float cosA = cosf(b.angle);
        float sinA = sinf(b.angle);
        float perpX = -sinA;
        float perpY = cosA;

        // High-voltage restrike flicker (snaps bright, dips, restrikes)
        uint16_t fHash = (uint16_t)((b.flickerSeed + (nowMs >> 4)) * 25173u + 13849u);
        float flicker = 0.62f + 0.38f * ((float)(fHash & 0xFF) / 255.0f);
        // Occasional micro-twitch of one kink for living electric crackle
        if ((fHash & 0x07) == 0) {
            int kIdx = 1 + ((fHash >> 8) % (BOLT_SEGMENTS - 1));
            b.kinks[kIdx] = constrain(b.kinks[kIdx] + randSigned() * 0.45f, -1.65f, 1.65f);
        }

        float envelope = b.life * (0.45f + 0.55f * b.life); // bright initial strike, smooth tail
        float boltBri = b.intensity * envelope * flicker;
        activeLightning += boltBri;

        // On odd-centered panels (e.g. 15x17), start bolts slightly off the exact integer center
        // so arcs antialias smoothly around the center instead of stacking onto one pixel.
        constexpr bool IS_ODD_CENTER = ((MATRIX_WIDTH & 1) == 1) && ((MATRIX_HEIGHT & 1) == 1);
        float startR = IS_ODD_CENTER ? 0.45f : 0.0f;

        // Ray-to-rectangle intersection: bound each bolt to the panel's outer edges & corners
        float distX = (fabsf(cosA) > 0.001f) ? (cx / fabsf(cosA)) : 1000.0f;
        float distY = (fabsf(sinA) > 0.001f) ? (cy / fabsf(sinA)) : 1000.0f;
        float edgeR = min(distX, distY);
        float endR = startR + (edgeR - startR) * b.reach;
        float prevX = cx + cosA * startR;
        float prevY = cy + sinA * startR;

        for (int seg = 1; seg <= BOLT_SEGMENTS; seg++) {
            float t = (float)seg / (float)BOLT_SEGMENTS;
            float r = startR + (endR - startR) * t;
            float nx = constrain(cx + cosA * r + perpX * b.kinks[seg], 0.0f, maxX);
            float ny = constrain(cy + sinA * r + perpY * b.kinks[seg], 0.0f, maxY);

            float taper = 1.0f - t * 0.28f;
            drawAntialiasedBoltSegment(prevX, prevY, nx, ny, boltBri * taper, boltBri * 0.85f * taper);

            // Secondary forked lightning branch
            if (b.hasFork && seg == 2) {
                float fMidX = constrain(cx + cosA * (r + 1.35f) + perpX * (b.kinks[seg] + b.forkDir * 1.15f), 0.0f, maxX);
                float fMidY = constrain(cy + sinA * (r + 1.35f) + perpY * (b.kinks[seg] + b.forkDir * 1.15f), 0.0f, maxY);
                float fEndX = constrain(cx + cosA * (r + 2.75f) + perpX * (b.kinks[seg] + b.forkDir * 2.05f), 0.0f, maxX);
                float fEndY = constrain(cy + sinA * (r + 2.75f) + perpY * (b.kinks[seg] + b.forkDir * 2.05f), 0.0f, maxY);
                drawAntialiasedBoltSegment(nx, ny, fMidX, fMidY, boltBri * 0.65f, boltBri * 0.55f);
                drawAntialiasedBoltSegment(fMidX, fMidY, fEndX, fEndY, boltBri * 0.42f, boltBri * 0.38f);
            }

            prevX = nx;
            prevY = ny;
        }
    }

    // Center plasma brightness scales directly with active lightning amount (dim idle hum -> bright flare)
    float targetLoad = constrain(activeLightning * 0.42f, 0.0f, 1.0f);
    float loadAlpha = (targetLoad > smoothBoltLoad) ? min(1.0f, dt * 16.0f) : min(1.0f, dt * 5.0f);
    smoothBoltLoad += (targetLoad - smoothBoltLoad) * loadAlpha;

    constexpr bool IS_ODD_CENTER = ((MATRIX_WIDTH & 1) == 1) && ((MATRIX_HEIGHT & 1) == 1);
    const float sparkR = (IS_ODD_CENTER ? 1.42f : 0.85f) + smoothBoltLoad * 0.75f;
    const float sparkR2 = sparkR * sparkR;
    const float coronaR = (IS_ODD_CENTER ? 2.15f : 1.65f) + smoothBoltLoad * 1.70f;
    const float coronaR2 = coronaR * coronaR;
    const float humRipple = 0.03f * sinf(corePhase);
    const float coreGain = constrain((IS_ODD_CENTER ? 0.12f : 0.14f) + smoothBoltLoad * 0.84f + humRipple, 0.08f, 1.0f);
    const float haloGain = constrain((IS_ODD_CENTER ? 0.18f : 0.16f) + smoothBoltLoad * 0.80f + humRipple, 0.10f, 1.0f);

    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        float dy = (float)y - cy;
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            float dx = (float)x - cx;
            float d2 = dx * dx + dy * dy;

            float c = coreBuf[y][x];
            float h = haloBuf[y][x];

            if (d2 <= coronaR2) {
                float t = 1.0f - d2 / coronaR2;
                float smoothT = t * t * (3.0f - 2.0f * t);
                h = max(h, (IS_ODD_CENTER ? smoothT : (t * t)) * haloGain);
                if (d2 <= sparkR2) {
                    float tc = 1.0f - d2 / sparkR2;
                    float smoothTc = tc * tc * (3.0f - 2.0f * tc);
                    c = max(c, (IS_ODD_CENTER ? smoothTc : (tc * tc)) * coreGain);
                }
            }

            leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = shadePlasma(c, h, smoothEnergy, fullColor, customHue);
        }
    }
}
