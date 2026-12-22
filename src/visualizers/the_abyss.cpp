#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// The Abyss: Small jellyfish-like clusters of violet, electric blue, and soft pink light
// gently pulse as they float upward, expanding and contracting rhythmically while leaving
// delicate fading tentacle trails behind them.
namespace {

struct Jellyfish {
    float x;
    float y;
    float baseVy;
    float pulsePhase;
    float pulseRate;
    float driftPhase;
    float driftAmp;
    float colorBias; // 0 = electric blue, 0.5 = violet, 1.0 = soft pink
    float scale;
};

struct HeroJelly {
    bool active;
    float x;
    float y;
    float vx;
    float vy;
    float angle;      // Gentle swim tilt aligned with travel vector
    float pulsePhase;
    float pulseRate;
    float colorShift;
};

static constexpr int NUM_JELLIES = 4;
static Jellyfish jellies[NUM_JELLIES];
static HeroJelly hero = {false, 0, 0, 0, 0, 0, 0, 1.3f, 0};
static float heroCooldown = 4.0f; // First close-up swim-by arrives soon after entering mode
static float trailLum[MATRIX_HEIGHT][MATRIX_WIDTH];
static float trailTint[MATRIX_HEIGHT][MATRIX_WIDTH];
static float sinLUT[256];
static bool initialized = false;
static bool introSolo = true; // True during opening solo swim-by of the large jellyfish
static float smoothEnergy = 0.0f;

static inline float fastSin(float rad) {
    return sinLUT[(int)(rad * 40.7436654f + 65536.0f) & 255];
}

static inline float fastCos(float rad) {
    return sinLUT[((int)(rad * 40.7436654f + 65536.0f) + 64) & 255];
}

// Fast rational approximation of exp(-x) for x >= 0 (zero expf/powf)
static inline float fastExpNeg(float x) {
    if (x <= 0.0f) return 1.0f;
    if (x > 8.0f) return 0.0f;
    float x2 = x * x;
    return 1.0f / (1.0f + x + 0.5f * x2 + 0.1667f * x2 * x);
}

static void spawnJelly(Jellyfish& j, int idx, bool randomY) {
    float laneW = (float)MATRIX_WIDTH / (float)NUM_JELLIES;
    j.x = (idx + 0.5f) * laneW + ((float)random(-140, 141) / 100.0f);
    j.x = constrain(j.x, 1.8f, (float)MATRIX_WIDTH - 2.8f);
    j.y = randomY
              ? ((float)random(10, (MATRIX_HEIGHT - 1) * 100) / 100.0f)
              : (-2.2f - ((float)random(0, 260) / 100.0f));
    j.baseVy = 0.72f + ((float)random(0, 48) / 100.0f);
    j.pulsePhase = (float)random(0, 628) / 100.0f;
    j.pulseRate = 1.65f + ((float)random(0, 85) / 100.0f);
    j.driftPhase = (float)random(0, 628) / 100.0f;
    j.driftAmp = 0.55f + ((float)random(0, 65) / 100.0f);
    j.colorBias = (float)idx / (float)(NUM_JELLIES - 1);
    j.scale = 0.88f + ((float)random(0, 28) / 100.0f);
}

static void spawnHeroJelly(bool immediateIntro = false) {
    bool leftToRight = (random(0, 2) == 0);
    hero.active = true;
    hero.x = leftToRight
                 ? (2.5f + ((float)random(0, 300) / 100.0f))
                 : ((float)MATRIX_WIDTH - 3.5f - ((float)random(0, 300) / 100.0f));
    // Start higher on mode entry so the solo large jellyfish appears right away
    hero.y = immediateIntro ? -1.5f : -5.5f;
    float diagDrift = (0.35f + ((float)random(0, 45) / 100.0f)) * (leftToRight ? 1.0f : -1.0f);
    hero.vx = diagDrift;
    hero.vy = 1.35f + ((float)random(0, 35) / 100.0f);
    // Tilt bell gently into the swim direction (~12-22 deg)
    hero.angle = -atan2f(hero.vx, hero.vy) * 0.72f;
    hero.pulsePhase = 0.0f;
    hero.pulseRate = 1.45f + ((float)random(0, 35) / 100.0f);
    hero.colorShift = ((float)random(0, 100) / 100.0f) * 0.35f;
}

static void resetAbyssIntro() {
    if (!initialized) {
        for (int i = 0; i < 256; i++) {
            sinLUT[i] = sinf((float)i * 0.0245436926f);
        }
    }
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            trailLum[y][x] = 0.0f;
            trailTint[y][x] = 0.5f;
        }
    }
    // Always open with a single large jellyfish swimming across on its own
    introSolo = true;
    spawnHeroJelly(true);
    heroCooldown = 0.0f;
    initialized = true;
}

static CRGB sampleAbyssColor(float tint, float intensity, bool fullColor, uint8_t customHue) {
    intensity = constrain(intensity, 0.0f, 1.0f);
    if (intensity < 0.01f) return CRGB(1, 0, 4); // Deep abyssal indigo-black

    if (!fullColor) {
        uint8_t h = (uint8_t)(customHue + (int)((tint - 0.5f) * 44.0f));
        uint8_t s = (uint8_t)constrain((int)(235.0f - intensity * 65.0f), 120, 245);
        uint8_t v = (uint8_t)constrain((int)(intensity * 255.0f), 0, 255);
        return CHSV(h, s, v);
    }

    // Palette: Electric Blue (28, 165, 255) -> Deep Violet (156, 52, 255) -> Soft Pink (255, 118, 214)
    tint = constrain(tint, 0.0f, 1.0f);
    float r, g, b;
    if (tint < 0.5f) {
        float t = tint * 2.0f;
        r = 28.0f  + 128.0f * t;
        g = 165.0f - 113.0f * t;
        b = 255.0f;
    } else {
        float t = (tint - 0.5f) * 2.0f;
        r = 156.0f + 99.0f * t;
        g = 52.0f  + 66.0f * t;
        b = 255.0f - 41.0f * t;
    }

    // Add deep abyssal ambient floor so trails dissolve seamlessly into dark ocean depth
    float rf = 1.0f + r * intensity;
    float gf = 0.0f + g * intensity;
    float bf = 4.0f + b * intensity;
    return CRGB((uint8_t)constrain((int)rf, 0, 255),
                (uint8_t)constrain((int)gf, 0, 255),
                (uint8_t)constrain((int)bf, 0, 255));
}

static void depositGlow(float fx, float fy, float lum, float tint) {
    int ix = (int)roundf(fx);
    int iy = (int)roundf(fy);
    for (int oy = -1; oy <= 1; oy++) {
        int gy = iy + oy;
        if (gy < 0 || gy >= MATRIX_HEIGHT) continue;
        for (int ox = -1; ox <= 1; ox++) {
            int gx = ix + ox;
            if (gx < 0 || gx >= MATRIX_WIDTH) continue;
            float dx = (float)gx - fx;
            float dy = (float)gy - fy;
            float w = fastExpNeg((dx * dx + dy * dy) * 2.4f) * lum;
            if (w > 0.008f) {
                float prev = trailLum[gy][gx];
                float next = min(1.25f, prev + w);
                float mixW = w / (prev + w + 0.0001f);
                trailTint[gy][gx] += (tint - trailTint[gy][gx]) * mixW;
                trailLum[gy][gx] = next;
            }
        }
    }
}

} // namespace

void drawTheAbyss() {
    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;

    // Reset to the solo large-jellyfish opening every time The Abyss is entered
    if (!initialized || (lastMs != 0 && (nowMs - lastMs) > 600UL)) {
        resetAbyssIntro();
        lastMs = nowMs;
    }

    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = nowMs;

    bool animated = LEDManager::isAnimatedMode();
    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    if (!animated) {
        float* bands = AudioProcessor::getFrequencyBands();
        float pulse = max(max(bands[0], bands[1]), bands[2]);
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
        float raw = constrain(pulse * 0.60f + envNorm * 0.45f, 0.0f, 1.0f);
        float alpha = (raw > smoothEnergy) ? min(1.0f, dt * 12.0f) : min(1.0f, dt * 2.5f);
        smoothEnergy += (raw - smoothEnergy) * alpha;
    } else {
        smoothEnergy *= (1.0f - min(1.0f, dt * 2.5f));
    }

    // Delicate exponential fade so trailing tentacles dissolve smoothly behind rising bells
    float trailDecay = expf(-dt * 2.15f);
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            trailLum[y][x] *= trailDecay;
        }
    }

    // Update jellyfish motion & deposit trailing tentacles (held back during solo opening)
    float rateScale = animated ? 1.0f : (0.55f + smoothEnergy * 2.05f);
    float riseScale = animated ? 1.0f : (0.50f + smoothEnergy * 1.95f);
    for (int i = 0; i < (introSolo ? 0 : NUM_JELLIES); i++) {
        Jellyfish& j = jellies[i];
        j.pulsePhase += dt * j.pulseRate * rateScale;
        if (j.pulsePhase > 6.2831853f) j.pulsePhase -= 6.2831853f;

        j.driftPhase += dt * (animated ? 0.85f : (0.55f + smoothEnergy * 1.4f));
        if (j.driftPhase > 6.2831853f) j.driftPhase -= 6.2831853f;

        // Rhythmic swim wave: slow down while flattening wide (contract -> 1),
        // then surge faster as the bell elongates (elongate -> 1)
        float contract = 0.5f + 0.5f * sinf(j.pulsePhase);
        float elongate = 1.0f - contract;
        float thrust = elongate * elongate;

        j.y += j.baseVy * (0.22f + thrust * 1.95f) * riseScale * dt;
        j.x += sinf(j.driftPhase) * j.driftAmp * dt;
        j.x = constrain(j.x, 1.4f, (float)MATRIX_WIDTH - 2.4f);

        // Respawn smoothly below bottom once bell + trailing tentacles clear the top
        if (j.y > (float)MATRIX_HEIGHT + 4.0f) {
            spawnJelly(j, i, false);
            continue;
        }

        // Deposit 3 delicate, translucent swaying tentacle emitters just below the contracting bell rim
        float tentacleLum = (0.13f + thrust * 0.13f) * (animated ? 1.0f : (0.70f + smoothEnergy * 0.95f)) * dt * 4.8f;
        for (int t = -1; t <= 1; t++) {
            float sway = sinf(j.pulsePhase + (float)t * 1.3f) * 0.38f;
            float tx = j.x + (float)t * 0.72f * j.scale + sway;
            float ty = j.y - 1.15f * j.scale;
            float tTint = constrain(j.colorBias * 0.7f + 0.15f + (float)(t + 1) * 0.12f, 0.0f, 1.0f);
            depositGlow(tx, ty, tentacleLum, tTint);
        }
    }

    // Start frame from fading tentacle trail buffer
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            float lum = constrain(trailLum[y][x] * 0.82f, 0.0f, 1.0f);
            leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = sampleAbyssColor(trailTint[y][x], lum, fullColor, customHue);
        }
    }

    // Render each luminous expanding/contracting jellyfish bell crisp on top of the trails
    for (int i = 0; i < (introSolo ? 0 : NUM_JELLIES); i++) {
        const Jellyfish& j = jellies[i];
        float contract = 0.5f + 0.5f * sinf(j.pulsePhase);

        // Bell flattens wider & sleeker on compression, then billows back into a taller dome
        float rx = (1.22f + 0.78f * contract) * j.scale;
        float ry = (1.38f - 0.72f * contract) * j.scale;
        float bellGlow = 0.62f + 0.38f * contract + smoothEnergy * 0.20f;

        int minX = max(0, (int)floorf(j.x - rx - 1.2f));
        int maxX = min((int)MATRIX_WIDTH - 1, (int)ceilf(j.x + rx + 1.2f));
        int minY = max(0, (int)floorf(j.y - ry - 1.2f));
        int maxY = min((int)MATRIX_HEIGHT - 1, (int)ceilf(j.y + ry + 1.2f));

        for (int py = minY; py <= maxY; py++) {
            float dy = (float)py - j.y;
            for (int px = minX; px <= maxX; px++) {
                float dx = (float)px - j.x;
                // Dome silhouette: slightly flattened underneath to look like a real jellyfish bell
                float normY = (dy >= 0.0f) ? (dy / ry) : (dy / (ry * 0.65f));
                float normX = dx / rx;
                float d2 = normX * normX + normY * normY;
                if (d2 > 1.85f) continue;

                float shape = fastExpNeg(d2 * 1.75f);
                float lum = constrain(shape * bellGlow, 0.0f, 1.0f);
                if (lum < 0.03f) continue;

                // Soft pink glowing inner core, violet body, electric-blue pulsing rim
                float coreMix = fastExpNeg(d2 * 3.8f);
                float tint = constrain(0.15f + j.colorBias * 0.35f + coreMix * 0.55f, 0.0f, 1.0f);
                CRGB bellCol = sampleAbyssColor(tint, lum, fullColor, customHue);
                leds[getLEDIndex((uint8_t)px, (uint8_t)py)] += bellCol;
            }
        }
    }

    // --- Occasional Large High-Detail Foreground Jellyfish Swimming Close to the Panel ---
    if (!hero.active) {
        heroCooldown -= dt;
        if (heroCooldown <= 0.0f) {
            spawnHeroJelly();
        }
    }

    if (hero.active) {
        hero.pulsePhase += dt * hero.pulseRate * (1.0f + smoothEnergy * 0.45f);
        if (hero.pulsePhase > 6.2831853f) hero.pulsePhase -= 6.2831853f;

        float contract = 0.5f + 0.5f * sinf(hero.pulsePhase);
        float elongate = 1.0f - contract;
        float thrust = elongate * elongate;
        float speedMul = (0.24f + thrust * 1.85f) * (1.0f + smoothEnergy * 0.35f);

        hero.x += hero.vx * speedMul * dt;
        hero.y += hero.vy * speedMul * dt;

        // Once the opening large jellyfish passes mid-screen, bring in the smaller ones right behind it
        if (introSolo && (hero.y >= (float)MATRIX_HEIGHT * 0.55f ||
                          hero.x < -8.0f || hero.x > (float)MATRIX_WIDTH + 8.0f)) {
            introSolo = false;
            for (int i = 0; i < NUM_JELLIES; i++) {
                spawnJelly(jellies[i], i, false);
                jellies[i].y = -1.2f - (float)i * 2.0f;
            }
        }

        // Clear once close-up bell AND long trailing tentacles have drifted past the top edge
        if (hero.y > (float)MATRIX_HEIGHT + 15.5f ||
            hero.x < -10.5f || hero.x > (float)MATRIX_WIDTH + 10.5f) {
            hero.active = false;
            heroCooldown = 8.0f + ((float)random(0, 600) / 100.0f); // 8s - 14s between close-up swim-bys
        } else {
            // Subtle bioluminescent wake in the trail buffer
            float wakeLum = (0.28f + thrust * 0.25f) * dt * 4.5f;
            depositGlow(hero.x, hero.y - 2.4f, wakeLum, 0.38f + hero.colorShift);

            // Render close-up foreground jellyfish in rotated local (u, v) frame (zero sqrtf/powf/expf/trig per pixel)
            const float cosA = cosf(-hero.angle);
            const float sinA = sinf(-hero.angle);
            // Close-up bell: flattens wide (~6.3px half-width, ~2.05px height) on compression,
            // then billows back into a tall translucent dome (~4.5px half-width, ~3.95px height)
            const float rx = 4.55f + 1.75f * contract;
            const float ry = 3.95f - 1.90f * contract;
            const float invRx = 1.0f / rx;
            const float invRy = 1.0f / ry;
            const float invCoreX2 = 1.0f / (rx * rx * 0.26f);
            const float invCoreY = 1.0f / (ry * 0.42f);
            const float coreY0 = ry * 0.38f;
            const float tentacleLen = 12.5f;
            const float invTentLen = 1.0f / tentacleLen;
            const float scallopAmp = 0.28f * (1.0f - 0.35f * contract);
            const float bellBright = 0.76f + 0.24f * contract + smoothEnergy * 0.16f;
            const float tentBright = 0.78f + 0.22f * contract;

            for (uint8_t py = 0; py < MATRIX_HEIGHT; py++) {
                float dy = (float)py - hero.y;
                for (uint8_t px = 0; px < MATRIX_WIDTH; px++) {
                    float dx = (float)px - hero.x;
                    float u = dx * cosA - dy * sinA;
                    float v = dx * sinA + dy * cosA;

                    if (fabsf(u) > rx + 2.2f || v > ry + 1.5f || v < -tentacleLen - 1.5f) {
                        continue;
                    }

                    float fgAlpha = 0.0f;
                    float fgLum = 0.0f;
                    float fgTint = 0.5f;

                    // 1) Translucent detailed dome bell (v >= scalloped bottom rim)
                    float scallop = -0.35f + scallopAmp * fastCos(u * 1.45f);
                    if (v >= scallop - 0.55f) {
                        float nx = u * invRx;
                        float ny = max(0.0f, (v - scallop) * invRy);
                        float r2 = nx * nx + ny * ny;

                        if (r2 < 1.34f) {
                            float domeMask = constrain((1.12f - r2) * 2.4f, 0.0f, 1.0f);
                            float lipMask = constrain((v - scallop + 0.45f) * 2.2f, 0.0f, 1.0f);
                            float bellMask = domeMask * lipMask;

                            if (bellMask > 0.02f) {
                                // Fresnel-like bright glowing outer rim (electric blue / violet)
                                float dr = r2 - 0.76f;
                                float rimGlow = fastExpNeg(dr * dr * 5.2f);
                                // Scalloped glowing bell margin along bottom edge
                                float dm = (v - scallop - 0.25f) * 2.3f;
                                float marginGlow = fastExpNeg(dm * dm) * constrain(1.1f - r2 * 0.85f, 0.0f, 1.0f);
                                // Soft pink/magenta internal luminous core & radial ribs
                                float cyDiff = (v - coreY0) * invCoreY;
                                float coreDist2 = (u * u) * invCoreX2 + cyDiff * cyDiff;
                                float coreOrgan = fastExpNeg(coreDist2 * 1.4f);
                                float ribs = (0.5f + 0.5f * fastCos(u * 2.1f)) * 0.24f * max(0.0f, 1.0f - r2 * 0.45f);

                                // Translucent dome body + bright anatomical highlights
                                float rawLum = (0.28f + ribs + rimGlow * 0.62f + marginGlow * 0.48f + coreOrgan * 0.72f) * bellBright;
                                fgLum = constrain(rawLum, 0.0f, 1.0f);
                                fgAlpha = constrain(bellMask * (0.58f + fgLum * 0.42f), 0.0f, 0.96f);

                                // Electric-blue rim -> violet translucent dome -> soft pink inner core
                                fgTint = constrain(0.12f + hero.colorShift * 0.4f +
                                                   (1.0f - rimGlow) * 0.34f + coreOrgan * 0.54f,
                                                   0.0f, 1.0f);
                            }
                        }
                    }

                    // 2) Five flowing sinusoidal trailing tentacles below the bell
                    if (v < scallop + 0.4f && v > -tentacleLen) {
                        float tDist = max(0.0f, scallop - v);
                        float lf = constrain(1.0f - (tDist * invTentLen), 0.0f, 1.0f);
                        float lenFade = lf * (0.65f + 0.35f * lf);
                        float outerLenFade = lenFade * constrain(1.0f - tDist * (1.0f / 7.5f), 0.0f, 1.0f);
                        float waveAmp = 0.35f + tDist * 0.13f;
                        // Integer harmonic (2.0x) matches 2*PI pulsePhase wrap with zero phase jump
                        float baseWaveArg = tDist * 0.78f - hero.pulsePhase * 2.0f;
                        float tentBest = 0.0f;
                        float tentTint = 0.5f;

                        // 5 strands: inner 3 thicker oral arms, outer 2 delicate marginal threads
                        for (int s = -2; s <= 2; s++) {
                            float anchorU = (float)s * (rx * 0.34f);
                            float wave = fastSin(baseWaveArg + (float)s * 1.25f) * waveAmp;
                            float dU = u - (anchorU + wave);
                            bool isOralArm = (s >= -1 && s <= 1);
                            float thickness = isOralArm ? 1.55f : 2.35f;
                            float strandFade = isOralArm ? lenFade : outerLenFade;
                            float sVal = fastExpNeg((dU * dU) * thickness) * strandFade * (isOralArm ? 0.85f : 0.62f);
                            if (sVal > tentBest) {
                                tentBest = sVal;
                                tentTint = isOralArm
                                               ? constrain(0.65f + 0.25f * fastSin(tDist * 0.5f + hero.pulsePhase), 0.0f, 1.0f)
                                               : constrain(0.10f + 0.20f * (tDist * invTentLen), 0.0f, 1.0f);
                            }
                        }

                        if (tentBest > fgLum * 0.85f) {
                            fgLum = max(fgLum, tentBest * tentBright);
                            fgAlpha = max(fgAlpha, constrain(tentBest * 0.92f, 0.0f, 0.90f));
                            fgTint = tentTint;
                        }
                    }

                    if (fgAlpha > 0.02f) {
                        CRGB fgCol = sampleAbyssColor(fgTint, fgLum, fullColor, customHue);
                        // Bright luminous boost for foreground closeness
                        if (fgLum > 0.78f) {
                            uint8_t hi = (uint8_t)((fgLum - 0.78f) * 180.0f);
                            fgCol.r = qadd8(fgCol.r, hi);
                            fgCol.g = qadd8(fgCol.g, (uint8_t)(hi * 0.75f));
                            fgCol.b = qadd8(fgCol.b, hi);
                        }
                        int idx = getLEDIndex(px, py);
                        // Translucent foreground blend over background jellies & trails
                        leds[idx] = blend(leds[idx], fgCol, (uint8_t)(fgAlpha * 255.0f));
                    }
                }
            }
        }
    }
}
