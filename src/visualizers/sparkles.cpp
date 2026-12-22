#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Sparkles: 4-point (+ and x) and 8-point multi-color stars that smoothly fade in and grow,
// shine with bright incandescent centers, and shrink and fade out across the 16x16 matrix.
// Supports Sound Reactive mode, Animated mode, and per-mode Full Color / Custom Hue.
namespace {

struct Sparkle {
    float cx;
    float cy;
    float age;
    float duration;
    float maxRadius;
    uint8_t points;      // 4 or 8
    uint8_t orientation; // for 4-pt: 0 = '+', 1 = 'x'
    uint8_t hue;
    uint8_t sat;
    uint8_t shimmerSeed;
    bool isLarge;
    bool active;
};

static constexpr int MAX_SPARKLES = 10;
static Sparkle sparkles[MAX_SPARKLES] = {};

static uint8_t lastSparkleHue = 0;
static unsigned long nextSpawnMs = 0;
static unsigned long nextLargeAllowedMs = 0;
static float smoothEnergy = 0.0f;
static bool introSolo = true; // True during opening solo large sparkle

// Precomputed pixel-grid-aligned ray unit vectors for 4-point (+ / x) and 8-point (*) stars
static constexpr float DIAG45 = 0.7071068f;

static const float RAYS_4_PLUS[4][2] = {
    {  1.0f,  0.0f },
    { -1.0f,  0.0f },
    {  0.0f,  1.0f },
    {  0.0f, -1.0f }
};

static const float RAYS_4_DIAG[4][2] = {
    {  DIAG45,  DIAG45 },
    { -DIAG45,  DIAG45 },
    {  DIAG45, -DIAG45 },
    { -DIAG45, -DIAG45 }
};

static const float RAYS_8_STAR[8][2] = {
    {  1.0f,    0.0f   },
    { -1.0f,    0.0f   },
    {  0.0f,    1.0f   },
    {  0.0f,   -1.0f   },
    {  DIAG45,  DIAG45 },
    { -DIAG45,  DIAG45 },
    {  DIAG45, -DIAG45 },
    { -DIAG45, -DIAG45 }
};

static float randFloat(float lo, float hi) {
    return lo + ((float)random(0, 10001) * 0.0001f) * (hi - lo);
}

static uint8_t pickSparkleHue() {
    // Jewel-like starlight colors: gold, rose, magenta, violet, sapphire, cyan, mint, coral
    static const uint8_t PALETTE[] = { 10, 34, 96, 134, 158, 188, 218, 244 };
    uint8_t candidate = PALETTE[random8(sizeof(PALETTE))];
    for (int attempt = 0; attempt < 4; attempt++) {
        uint8_t diff = (uint8_t)(candidate - lastSparkleHue);
        if (diff > 128) diff = 256 - diff;
        if (diff >= 32) break;
        candidate = PALETTE[random8(sizeof(PALETTE))];
    }
    lastSparkleHue = candidate;
    return candidate;
}

static int countActiveSparkles() {
    int n = 0;
    for (int i = 0; i < MAX_SPARKLES; i++) {
        if (sparkles[i].active) n++;
    }
    return n;
}

static bool hasActiveLargeSparkle() {
    for (int i = 0; i < MAX_SPARKLES; i++) {
        if (sparkles[i].active && sparkles[i].isLarge) return true;
    }
    return false;
}

static void spawnSparkle(float sizeBoost, unsigned long nowMs, bool initialSeed = false, bool forceLarge = false) {
    int slot = -1;
    for (int i = 0; i < MAX_SPARKLES; i++) {
        if (!sparkles[i].active) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return;

    // Periodically spawn one large bright hero sparkle (at most one on screen, gated by cooldown)
    bool makeLarge = forceLarge || (!initialSeed && !hasActiveLargeSparkle() &&
                     (nowMs >= nextLargeAllowedMs) && (random8(100) < 22));
    if (makeLarge) {
        nextLargeAllowedMs = nowMs + (unsigned long)random(4200, 8000);
    }

    // Keep large sparkles comfortably centered so their long rays shine across the matrix
    int margin = makeLarge ? 3 : 1;
    int bestX = random(margin, MATRIX_WIDTH - margin);
    int bestY = random(margin, MATRIX_HEIGHT - margin);
    float bestMinDist2 = -1.0f;

    for (int attempt = 0; attempt < 10; attempt++) {
        int tx = random(margin, MATRIX_WIDTH - margin);
        int ty = random(margin, MATRIX_HEIGHT - margin);
        float minD2 = 1000.0f;
        for (int i = 0; i < MAX_SPARKLES; i++) {
            if (!sparkles[i].active) continue;
            float dx = (float)tx - sparkles[i].cx;
            float dy = (float)ty - sparkles[i].cy;
            float d2 = dx * dx + dy * dy;
            if (d2 < minD2) minD2 = d2;
        }
        if (minD2 > bestMinDist2) {
            bestMinDist2 = minD2;
            bestX = tx;
            bestY = ty;
            if (minD2 >= (makeLarge ? 25.0f : 18.0f)) break;
        }
    }

    Sparkle& s = sparkles[slot];
    s.cx = (float)bestX;
    s.cy = (float)bestY;
    s.isLarge = makeLarge;
    s.duration = makeLarge ? randFloat(3.0f, 4.2f) : randFloat(1.65f, 3.05f);
    s.age = initialSeed ? randFloat(0.0f, s.duration * 0.72f) : 0.0f;

    // Mix of crisp 4-point '+' (~55%), 4-point 'x' (~20%), and 8-point '*' (~25%) stars
    uint8_t shapeRoll = random8(100);
    if (shapeRoll < 55) {
        s.points = 4;
        s.orientation = 0; // '+'
    } else if (shapeRoll < 75) {
        s.points = 4;
        s.orientation = 1; // 'x'
    } else {
        s.points = 8;
        s.orientation = 0; // '*'
    }

    if (makeLarge) {
        s.maxRadius = constrain(randFloat(6.2f, 7.8f) + sizeBoost * 0.5f, 6.2f, 8.2f);
    } else {
        float minR = (s.points == 8) ? 2.4f : 2.1f;
        float maxR = (s.points == 8) ? 4.0f : 3.8f;
        s.maxRadius = constrain(randFloat(minR, maxR) + sizeBoost * 0.70f, minR, 4.5f);
    }

    s.hue = pickSparkleHue();
    // Occasional pure champagne/ice starlight mixed with rich jewel hues
    s.sat = (random8(7) == 0) ? 140 : (uint8_t)random(210, 252);
    s.shimmerSeed = random8();
    s.active = true;
}

static void renderSparkle(const Sparkle& s, float audioPulse, unsigned long nowMs,
                          bool fullColor, uint8_t customHue) {
    float t = s.age / s.duration;
    if (t <= 0.0f || t >= 1.0f) return;

    // Smooth asymmetric bloom: graceful fade-in & expand -> peak -> shrink & fade-out
    float u = (t < 0.42f) ? (t / 0.42f) : ((1.0f - t) / 0.58f);
    float env = u * u * (3.0f - 2.0f * u); // Smoothstep 0..1..0

    // Gentle starlight twinkle shimmer near peak
    uint8_t twWave = sin8((uint8_t)((nowMs >> 4) + s.shimmerSeed));
    float shimmer = 0.91f + ((float)twWave / 255.0f) * 0.16f;
    float effectiveEnv = constrain(env * shimmer + audioPulse * env * 0.16f, 0.0f, 1.0f);

    float curRadius = s.maxRadius * powf(env, 0.78f) * (1.0f + audioPulse * 0.14f);
    int bound = (int)ceilf(curRadius) + 1;
    int icx = (int)s.cx;
    int icy = (int)s.cy;

    int xMin = max(0, icx - bound);
    int xMax = min(MATRIX_WIDTH - 1, icx + bound);
    int yMin = max(0, icy - bound);
    int yMax = min(MATRIX_HEIGHT - 1, icy + bound);

    uint8_t baseHue = fullColor
                          ? s.hue
                          : (uint8_t)(customHue + (int8_t)((s.shimmerSeed & 0x0F) - 8));
    uint8_t armSat = fullColor ? s.sat : 240;

    const float (*rays)[2] = (s.points == 8)
                                 ? RAYS_8_STAR
                                 : (s.orientation == 0 ? RAYS_4_PLUS : RAYS_4_DIAG);
    int numRays = s.points;

    for (int py = yMin; py <= yMax; py++) {
        float dy = (float)py - s.cy;
        for (int px = xMin; px <= xMax; px++) {
            float dx = (float)px - s.cx;

            // Bright incandescent center pixel
            if (px == icx && py == icy) {
                uint8_t coreBri = (uint8_t)constrain((int)(effectiveEnv * 255.0f), 0, 255);
                // Very low saturation at peak so the center gleams bright white-hot with a hint of tint
                uint8_t coreSat = (uint8_t)(120.0f - effectiveEnv * 92.0f); // ~28 at peak, warmer as it fades
                leds[getLEDIndex((uint8_t)px, (uint8_t)py)] += CHSV(baseHue, coreSat, coreBri);
                continue;
            }

            if (curRadius < 0.35f) continue;

            float dist = sqrtf(dx * dx + dy * dy);
            if (dist > curRadius + 0.85f) continue;

            // Evaluate closest ray arm cleanly without double-drawing overlaps
            float bestArm = 0.0f;
            float beamHalfWidth = (s.points == 8) ? 0.68f : 0.76f;

            for (int r = 0; r < numRays; r++) {
                float rx = rays[r][0];
                float ry = rays[r][1];
                // On 8-point stars, make the 45-deg diagonals slightly shorter than cardinal rays
                float rayLen = (s.points == 8 && r >= 4) ? (curRadius * 0.72f) : curRadius;
                float proj = dx * rx + dy * ry;
                if (proj <= 0.0f || proj > rayLen) continue;

                float perp = fabsf(dx * ry - dy * rx);
                if (perp >= beamHalfWidth) continue;

                float widthW = 1.0f - (perp / beamHalfWidth);
                // Smooth anti-aliased ray profile + smooth radial taper to tip
                widthW = widthW * widthW * (3.0f - 2.0f * widthW);
                float lenW = 1.0f - (proj / rayLen);
                lenW = powf(lenW, s.isLarge ? 0.90f : 1.05f);

                float armVal = widthW * lenW;
                if (armVal > bestArm) bestArm = armVal;
            }

            // Subtle flared diamond waist on larger 4-point sparkles (and lush inner glow on large hero stars)
            float waist = 0.0f;
            if (s.points == 4 && curRadius > 2.0f && fabsf(dx) <= 1.05f && fabsf(dy) <= 1.05f) {
                float bloom = constrain((curRadius - 2.0f) / 1.8f, 0.0f, 1.0f);
                waist = (s.isLarge ? 0.42f : 0.24f) * bloom;
            } else if (s.isLarge && dist <= 1.65f && curRadius > 2.5f) {
                float bloom = constrain((curRadius - 2.5f) / 3.0f, 0.0f, 1.0f);
                waist = (1.0f - dist / 1.65f) * 0.45f * bloom;
            }

            float intensity = max(bestArm, waist) * effectiveEnv;
            if (intensity < 0.03f) continue;

            uint8_t bri = (uint8_t)constrain((int)(intensity * (s.isLarge ? 250.0f : 235.0f)), 0, 255);
            // Slightly hotter/brighter near the core, richer color along outer points
            float coreReach = s.isLarge ? 2.1f : 1.4f;
            float nearCore = constrain(1.0f - (dist - 0.8f) / coreReach, 0.0f, 1.0f);
            uint8_t sat = (uint8_t)constrain(
                (int)((float)armSat - nearCore * (s.isLarge ? 125.0f : 85.0f) * effectiveEnv),
                35, 255
            );

            leds[getLEDIndex((uint8_t)px, (uint8_t)py)] += CHSV(baseHue, sat, bri);
        }
    }
}

static void resetSparklesIntro(unsigned long nowMs) {
    for (int i = 0; i < MAX_SPARKLES; i++) {
        sparkles[i].active = false;
    }
    // Always open with a single large hero sparkle blooming on its own, then bring in smaller sparkles
    introSolo = true;
    spawnSparkle(0.0f, nowMs, false, true);
    nextSpawnMs = nowMs + 260;
}

} // namespace

void drawSparkles() {
    static bool initialized = false;
    static unsigned long lastMs = 0;
    unsigned long nowMs = millis();

    // Reset to the solo large-sparkle opening every time Sparkles is entered
    if (!initialized || (lastMs != 0 && (nowMs - lastMs) > 600UL)) {
        resetSparklesIntro(nowMs);
        lastMs = nowMs;
        initialized = true;
    }

    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = nowMs;

    // Clear cleanly each frame so growing/shrinking 4-pt and 6-pt rays stay razor sharp
    FastLED.clear();

    bool animated = LEDManager::isAnimatedMode();
    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    float audioPulse = 0.0f;
    if (!animated) {
        float* bands = AudioProcessor::getFrequencyBands();
        float treble = max(bands[4], max(bands[5], bands[6]));
        float bass = max(bands[0], bands[1]);
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
        float rawEnergy = constrain(treble * 0.45f + bass * 0.35f + envNorm * 0.35f, 0.0f, 1.0f);

        if (rawEnergy > smoothEnergy) {
            smoothEnergy = smoothEnergy * 0.45f + rawEnergy * 0.55f;
        } else {
            smoothEnergy = smoothEnergy * 0.88f + rawEnergy * 0.12f;
        }
        audioPulse = smoothEnergy;
    } else {
        smoothEnergy *= 0.92f;
    }

    // Advance active sparkles & retire finished ones (slower when quiet, faster on sound)
    float ageRate = animated ? 1.0f : (0.65f + audioPulse * 1.45f);
    bool introLargeActive = false;
    for (int i = 0; i < MAX_SPARKLES; i++) {
        if (!sparkles[i].active) continue;
        sparkles[i].age += dt * ageRate;
        if (sparkles[i].age >= sparkles[i].duration) {
            sparkles[i].active = false;
            continue;
        }
        if (introSolo && sparkles[i].isLarge) {
            introLargeActive = true;
            // Once the opening large sparkle reaches its peak bloom, let smaller sparkles start joining
            if ((sparkles[i].age / sparkles[i].duration) >= 0.42f) {
                introSolo = false;
                nextSpawnMs = nowMs;
            }
        }
    }
    if (introSolo && !introLargeActive) {
        introSolo = false;
        nextSpawnMs = nowMs;
    }

    // Spawn new sparkles smoothly (held back during the opening solo large sparkle)
    if (!introSolo) {
        int activeCount = countActiveSparkles();
        int desiredMax = animated ? 7 : (3 + (int)(audioPulse * 9.0f));
        if (desiredMax > MAX_SPARKLES) desiredMax = MAX_SPARKLES;
        if (nowMs >= nextSpawnMs && activeCount < desiredMax) {
            spawnSparkle(audioPulse, nowMs, false);
            if (!animated && audioPulse > 0.55f && activeCount + 1 < desiredMax) {
                spawnSparkle(audioPulse, nowMs, false); // Extra sparkle burst on loud hits
            }
            unsigned long minDelay = animated ? 260 : (unsigned long)(480 - audioPulse * 420.0f);
            unsigned long maxDelay = animated ? 580 : (unsigned long)(860 - audioPulse * 720.0f);
            if (minDelay < 55) minDelay = 55;
            if (maxDelay <= minDelay) maxDelay = minDelay + 60;
            nextSpawnMs = nowMs + (unsigned long)random((long)minDelay, (long)maxDelay);
        } else if (activeCount < (animated ? 3 : 2) && nowMs >= nextSpawnMs) {
            spawnSparkle(audioPulse, nowMs, false);
            nextSpawnMs = nowMs + 220;
        }
    }

    // Render all active sparkles
    for (int i = 0; i < MAX_SPARKLES; i++) {
        if (sparkles[i].active) {
            renderSparkle(sparkles[i], audioPulse, nowMs, fullColor, customHue);
        }
    }
}
