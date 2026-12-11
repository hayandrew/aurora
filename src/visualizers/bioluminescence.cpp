#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Bioluminescence: Invisible underwater currents glide smoothly beneath a dark surface,
// stirring dormant marine organisms into sparkling electric-blue luminescence that
// blooms in organic trails and lingers with a deep cobalt afterglow before fading.
namespace {

static constexpr int NUM_CURRENTS = 3;

struct InvisibleCurrent {
    float x;
    float y;
    float vx;
    float vy;
    float heading;
    float speed;
    float curlFreq;
    float curlPhase;
    float wakeRadius;
    float strength;
    float restTimer;   // Occasional calm glide pause before re-entering
};

static InvisibleCurrent currents[NUM_CURRENTS] = {};
static float glowField[MATRIX_WIDTH][MATRIX_HEIGHT] = {{0.0f}};     // Current excitation (0..1.3)
static float sparkleField[MATRIX_WIDTH][MATRIX_HEIGHT] = {{0.0f}};  // Brief flash-peak dinoflagellate glint
static uint8_t organismDensity[MATRIX_WIDTH][MATRIX_HEIGHT] = {{0}};// Organic per-cell responsiveness
static bool initialized = false;
static float flowTime = 0.0f;
static float smoothEnergy = 0.0f;

static float expNegLut[129];
static bool lutInit = false;

static void initLut() {
    if (lutInit) return;
    for (int i = 0; i <= 128; i++) {
        float u = (float)i * (6.4f / 128.0f);
        expNegLut[i] = expf(-u);
    }
    lutInit = true;
}

static inline float fastExpNeg(float u) {
    if (u <= 0.0f) return 1.0f;
    if (u >= 6.4f) return 0.0f;
    float pos = u * (128.0f / 6.4f);
    int idx = (int)pos;
    if (idx >= 128) return expNegLut[128];
    float frac = pos - (float)idx;
    return expNegLut[idx] + (expNegLut[idx + 1] - expNegLut[idx]) * frac;
}

static float randFloat(float lo, float hi) {
    return lo + ((float)(esp_random() & 0xFFFF) / 65535.0f) * (hi - lo);
}

static void initBiolum() {
    if (initialized) return;
    initLut();

    // Seed organic spatial variation of dormant dinoflagellate colonies across the water
    for (int x = 0; x < MATRIX_WIDTH; x++) {
        for (int y = 0; y < MATRIX_HEIGHT; y++) {
            glowField[x][y] = 0.0f;
            sparkleField[x][y] = 0.0f;
            // Cluster sensitivity between 0.55 and 1.0 so stirred trails sparkle organically
            organismDensity[x][y] = (uint8_t)random(140, 255);
        }
    }

    for (int i = 0; i < NUM_CURRENTS; i++) {
        InvisibleCurrent& c = currents[i];
        c.x = randFloat(2.0f, 13.0f);
        c.y = randFloat(2.0f, 13.0f);
        c.heading = randFloat(0.0f, 6.283185f);
        c.speed = (i == 0) ? 4.4f : ((i == 1) ? 3.5f : 2.8f);
        c.vx = cosf(c.heading) * c.speed;
        c.vy = sinf(c.heading) * c.speed;
        c.curlFreq = randFloat(0.55f, 1.15f);
        c.curlPhase = randFloat(0.0f, 6.283185f);
        c.wakeRadius = (i == 0) ? 2.45f : ((i == 1) ? 2.05f : 1.75f);
        c.strength = (i == 0) ? 1.0f : ((i == 1) ? 0.85f : 0.72f);
        c.restTimer = (i == 2) ? 2.5f : 0.0f;
    }

    initialized = true;
}

} // namespace

void drawBioluminescence() {
    initBiolum();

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
        float fluid = max(max(bands[0], bands[1]), max(bands[3], bands[4]));
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
        float raw = constrain(fluid * 0.60f + envNorm * 0.40f, 0.0f, 1.0f);
        float alpha = (raw > smoothEnergy) ? min(1.0f, dt * 12.0f) : min(1.0f, dt * 2.4f);
        smoothEnergy += (raw - smoothEnergy) * alpha;
    } else {
        smoothEnergy *= (1.0f - min(1.0f, dt * 2.0f));
    }

    flowTime += dt;
    if (flowTime > 6283.185f) flowTime -= 6283.185f;

    // 1. Exponential bioluminescent decay + gentle fluid diffusion into neighboring water
    // Measure previous frame's mean glow so dense saturation automatically decays faster
    // and preserves dark abyssal water contrast (never washes out into flat uniform blue).
    float glowSum = 0.0f;
    for (int x = 0; x < MATRIX_WIDTH; x++) {
        for (int y = 0; y < MATRIX_HEIGHT; y++) {
            glowSum += glowField[x][y];
        }
    }
    float avgGlow = glowSum * (1.0f / (float)NUM_LEDS);
    float crowdBoost = (avgGlow > 0.22f) ? min(1.4f, (avgGlow - 0.22f) * 3.5f) : 0.0f;

    // Use exact expf() once per frame so small dt (60-100+ FPS) always decays smoothly
    float decayGlow = expf(-dt * (1.38f + crowdBoost));
    float decaySpark = expf(-dt * 4.8f);

    static float nextGlow[MATRIX_WIDTH][MATRIX_HEIGHT];
    float diffRate = min(0.14f, dt * 0.95f);

    for (int x = 0; x < MATRIX_WIDTH; x++) {
        int xm = (x > 0) ? (x - 1) : 0;
        int xp = (x < MATRIX_WIDTH - 1) ? (x + 1) : (MATRIX_WIDTH - 1);
        for (int y = 0; y < MATRIX_HEIGHT; y++) {
            int ym = (y > 0) ? (y - 1) : 0;
            int yp = (y < MATRIX_HEIGHT - 1) ? (y + 1) : (MATRIX_HEIGHT - 1);

            float center = glowField[x][y];
            float avgNeighbors = (glowField[xm][y] + glowField[xp][y] +
                                  glowField[x][ym] + glowField[x][yp]) * 0.25f;
            float diffused = center + (avgNeighbors - center) * diffRate;
            nextGlow[x][y] = diffused * decayGlow;
            if (nextGlow[x][y] < 0.004f) nextGlow[x][y] = 0.0f;

            sparkleField[x][y] *= decaySpark;
            if (sparkleField[x][y] < 0.005f) sparkleField[x][y] = 0.0f;
        }
    }
    memcpy(glowField, nextGlow, sizeof(glowField));

    // 2. Advance invisible flowing currents & excite dormant organisms along their wake
    uint16_t flowZ = (uint16_t)(flowTime * 95.0f);
    for (int i = 0; i < NUM_CURRENTS; i++) {
        InvisibleCurrent& c = currents[i];

        if (c.restTimer > 0.0f) {
            c.restTimer -= dt;
            continue;
        }

        // Smooth noise-steered underwater flow field so trails sweep in graceful S-curves & eddies
        uint8_t nAng = inoise8((uint16_t)(c.x * 24.0f) + i * 73,
                               (uint16_t)(c.y * 24.0f) + i * 41,
                               flowZ);
        float flowTurn = ((float)nAng * (1.0f / 255.0f) - 0.5f) * 4.4f;
        c.curlPhase += c.curlFreq * dt;
        float swayTurn = sinf(c.curlPhase) * 1.15f;

        c.heading += (flowTurn + swayTurn) * dt;

        // Soft steering away from edges so invisible currents curve naturally back through the panel
        float speedScale = animated ? 1.0f : (0.45f + smoothEnergy * 2.10f);
        float targetVx = cosf(c.heading) * c.speed * speedScale;
        float targetVy = sinf(c.heading) * c.speed * speedScale;

        const float border = 2.0f;
        if (c.x < border) targetVx += (border - c.x) * 2.4f;
        else if (c.x > (float)(MATRIX_WIDTH - 1) - border) targetVx -= (c.x - ((float)(MATRIX_WIDTH - 1) - border)) * 2.4f;
        if (c.y < border) targetVy += (border - c.y) * 2.4f;
        else if (c.y > (float)(MATRIX_HEIGHT - 1) - border) targetVy -= (c.y - ((float)(MATRIX_HEIGHT - 1) - border)) * 2.4f;

        float blend = min(1.0f, dt * 3.8f);
        c.vx += (targetVx - c.vx) * blend;
        c.vy += (targetVy - c.vy) * blend;
        c.heading = atan2f(c.vy, c.vx);

        c.x = constrain(c.x + c.vx * dt, 0.0f, (float)(MATRIX_WIDTH - 1));
        c.y = constrain(c.y + c.vy * dt, 0.0f, (float)(MATRIX_HEIGHT - 1));

        // Gently modulate current intensity so organisms emerge and quiet down organically
        float pulse = 0.62f + 0.38f * sinf(flowTime * (0.45f + i * 0.17f) + (float)i * 2.1f);
        float wakeR = c.wakeRadius * (animated ? 1.0f : (0.80f + smoothEnergy * 0.85f));
        float invR2 = 1.0f / (wakeR * wakeR * 0.55f);

        int bxMin = max(0, (int)floorf(c.x - wakeR - 1.0f));
        int bxMax = min(MATRIX_WIDTH - 1, (int)ceilf(c.x + wakeR + 1.0f));
        int byMin = max(0, (int)floorf(c.y - wakeR - 1.0f));
        int byMax = min(MATRIX_HEIGHT - 1, (int)ceilf(c.y + wakeR + 1.0f));

        // Disturb organisms along the current's shear zone (strongest just off-axis & in wake)
        for (int px = bxMin; px <= bxMax; px++) {
            float dx = (float)px - c.x;
            for (int py = byMin; py <= byMax; py++) {
                float dy = (float)py - c.y;
                float d2 = dx * dx + dy * dy;
                if (d2 > wakeR * wakeR * 2.2f) continue;

                float kernel = fastExpNeg(d2 * invR2);
                if (kernel < 0.03f) continue;

                float density = (float)organismDensity[px][py] * (1.0f / 255.0f);
                float shear = kernel * c.strength * pulse * density * (1.0f + smoothEnergy * 0.45f);

                // Excite glow smoothly up to peak
                float excite = shear * dt * 6.8f;
                glowField[px][py] = min(1.25f, glowField[px][py] + excite);

                // Freshly disturbed dormant organisms emit a brief bright electric-cyan flash!
                if (glowField[px][py] < 0.72f && kernel > 0.42f && random8() < (uint8_t)(shear * 115.0f)) {
                    sparkleField[px][py] = max(sparkleField[px][py], min(1.0f, shear * 1.15f));
                }
            }
        }
    }

    // 3. Render dark abyssal ocean + reactive electric-blue bioluminescent trails
    for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
        for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
            float g = glowField[x][y];
            float sp = sparkleField[x][y];

            if (g < 0.01f && sp < 0.01f) {
                // Deep dark marine night surface
                leds[getLEDIndex(x, y)] = fullColor ? CRGB(0, 1, 4) : CRGB(CHSV(customHue, 245, 3));
                continue;
            }

            float gClamp = min(1.0f, g);
            float gCurve = powf(gClamp, 0.82f);

            CRGB col;
            if (fullColor) {
                // Authentic marine bioluminescence ramp:
                // Faint tail = deep abyssal sapphire-indigo -> active trail = vivid electric cyan-blue -> flash = luminous aqua-white
                float r = gCurve * gCurve * 34.0f + sp * 140.0f;
                float green = gCurve * 192.0f + sp * 95.0f;
                float b = 4.0f + powf(gClamp, 0.80f) * 251.0f + sp * 45.0f;

                col = CRGB(
                    (uint8_t)constrain((int)r, 0, 255),
                    (uint8_t)constrain((int)green, 0, 255),
                    (uint8_t)constrain((int)b, 0, 255)
                );
            } else {
                // Custom Hue mode: deep dark afterglow in customHue brightening to white-tinted flash peak
                uint8_t bri = (uint8_t)constrain((int)(3.0f + gCurve * 215.0f + sp * 75.0f), 0, 255);
                uint8_t sat = (uint8_t)constrain((int)(248.0f - sp * 155.0f - gCurve * gCurve * 45.0f), 45, 250);
                uint8_t hue = (uint8_t)(customHue - (int)(gCurve * 10.0f));
                col = CHSV(hue, sat, bri);
            }

            leds[getLEDIndex(x, y)] = col;
        }
    }
}
