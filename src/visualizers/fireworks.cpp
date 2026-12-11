#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Fireworks: Rising comet rockets bursting into gravity-draped radial, ring,
// willow, and crackling spark showers on the 16x16 matrix.
// Supports both Sound Reactive (beat-triggered launches) and Animated modes,
// plus per-mode Full Color / Custom Hue settings.
namespace {

enum BurstStyle : uint8_t {
    BURST_CHRYSANTHEMUM = 0,
    BURST_RING,
    BURST_WILLOW,
    BURST_DUAL_COLOR
};

struct Rocket {
    float x;
    float y;
    float vx;
    float vy;
    float targetY;
    uint8_t hue;
    uint8_t accentHue;
    uint8_t style;
    float power; // 0.65 .. 1.15
    bool active;
};

struct Spark {
    float x;
    float y;
    float vx;
    float vy;
    float age;
    float maxAge;
    float drag;
    float gravity;
    uint8_t hue;
    uint8_t sat;
    uint8_t twinkleSeed;
    bool crackle;
    bool active;
};

struct BurstFlash {
    float x;
    float y;
    float age;
    uint8_t hue;
    bool active;
};

static constexpr int MAX_ROCKETS = 3;
static constexpr int MAX_SPARKS = 96;
static constexpr int MAX_FLASHES = 3;

static Rocket rockets[MAX_ROCKETS] = {};
static Spark sparks[MAX_SPARKS] = {};
static BurstFlash flashes[MAX_FLASHES] = {};

static uint8_t lastShellHue = 0;
static unsigned long nextAutoLaunchMs = 0;
static unsigned long lastBeatLaunchMs = 0;
static float smoothedEnergy = 0.15f;
static uint8_t volleyRemaining = 0;

static float randFloat(float lo, float hi) {
    return lo + ((float)random(0, 10001) * 0.0001f) * (hi - lo);
}

// Strictly 1-pixel-wide column rendering (vertical-only anti-aliasing) so rising rockets stay razor thin
static void addRocketThinPixel(float fx, float fy, const CRGB& color) {
    if (color.r == 0 && color.g == 0 && color.b == 0) return;

    int px = constrain((int)roundf(fx), 0, MATRIX_WIDTH - 1);
    int y0 = (int)floorf(fy);
    float ty = fy - (float)y0;
    const float w[2] = { 1.0f - ty, ty };

    for (int k = 0; k < 2; k++) {
        int py = y0 + k;
        if (py < 0 || py >= MATRIX_HEIGHT) continue;
        uint8_t scale = (uint8_t)(w[k] * 255.0f);
        if (scale < 10) continue;
        CRGB c = color;
        c.nscale8_video(scale);
        leds[getLEDIndex((uint8_t)px, (uint8_t)py)] += c;
    }
}

static void addPixelSubpixel(float fx, float fy, const CRGB& color) {
    if (color.r == 0 && color.g == 0 && color.b == 0) return;

    int x0 = (int)floorf(fx);
    int y0 = (int)floorf(fy);
    float tx = fx - (float)x0;
    float ty = fy - (float)y0;

    const float w[4] = {
        (1.0f - tx) * (1.0f - ty),
        tx * (1.0f - ty),
        (1.0f - tx) * ty,
        tx * ty
    };
    const int ox[4] = { 0, 1, 0, 1 };
    const int oy[4] = { 0, 0, 1, 1 };

    for (int k = 0; k < 4; k++) {
        int px = x0 + ox[k];
        int py = y0 + oy[k];
        if (px < 0 || px >= MATRIX_WIDTH || py < 0 || py >= MATRIX_HEIGHT) continue;
        uint8_t scale = (uint8_t)(w[k] * 255.0f);
        if (scale < 6) continue;
        CRGB c = color;
        c.nscale8_video(scale);
        leds[getLEDIndex((uint8_t)px, (uint8_t)py)] += c;
    }
}

static uint8_t pickFireworkHue() {
    // Curated vivid firework hues: crimson, amber-gold, emerald, cyan, cobalt, magenta, violet
    static const uint8_t PALETTE[] = { 0, 22, 36, 92, 138, 165, 200, 228 };
    uint8_t candidate = PALETTE[random8(sizeof(PALETTE))];
    for (int attempt = 0; attempt < 4; attempt++) {
        uint8_t diff = (uint8_t)(candidate - lastShellHue);
        if (diff > 128) diff = 256 - diff;
        if (diff >= 36) break;
        candidate = PALETTE[random8(sizeof(PALETTE))];
    }
    lastShellHue = candidate;
    return candidate;
}

static void spawnRocket(float power) {
    int slot = -1;
    for (int i = 0; i < MAX_ROCKETS; i++) {
        if (!rockets[i].active) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return;

    Rocket& r = rockets[slot];
    r.x = (float)random(3, MATRIX_WIDTH - 3);
    r.y = 0.0f;
    // Subtle slight tilt so the rising rocket shoots up as a crisp, thin 1-pixel streak
    float centerBias = ((MATRIX_WIDTH - 1) * 0.5f - r.x) * 0.08f;
    r.vx = centerBias + randFloat(-0.45f, 0.45f);
    r.targetY = randFloat(8.6f, 12.6f);
    // Initial upward speed tuned so apex occurs right around targetY under rocket gravity (-14 px/s^2)
    float neededVy = sqrtf(2.0f * 14.0f * r.targetY) + randFloat(0.8f, 2.0f);
    r.vy = neededVy;
    r.hue = pickFireworkHue();
    r.accentHue = (uint8_t)(r.hue + (random8(2) ? 42 : 96));
    r.style = random8(4);
    r.power = constrain(power, 0.85f, 1.22f);
    r.active = true;
}

static void spawnSpark(float x, float y, float vx, float vy, float maxAge,
                       float drag, float gravity, uint8_t hue, uint8_t sat, bool crackle) {
    int slot = -1;
    float oldestRatio = -1.0f;
    for (int i = 0; i < MAX_SPARKS; i++) {
        if (!sparks[i].active) {
            slot = i;
            break;
        }
        float ratio = sparks[i].age / sparks[i].maxAge;
        if (ratio > oldestRatio) {
            oldestRatio = ratio;
            slot = i;
        }
    }
    if (slot < 0) return;

    Spark& s = sparks[slot];
    s.x = x;
    s.y = y;
    s.vx = vx;
    s.vy = vy;
    s.age = 0.0f;
    s.maxAge = maxAge;
    s.drag = drag;
    s.gravity = gravity;
    s.hue = hue;
    s.sat = sat;
    s.twinkleSeed = random8();
    s.crackle = crackle;
    s.active = true;
}

static void detonateRocket(const Rocket& r) {
    // Register short incandescent core flash
    for (int i = 0; i < MAX_FLASHES; i++) {
        if (!flashes[i].active) {
            flashes[i].x = r.x;
            flashes[i].y = r.y;
            flashes[i].age = 0.0f;
            flashes[i].hue = r.hue;
            flashes[i].active = true;
            break;
        }
    }

    int count = 24;
    if (r.style == BURST_RING) count = 22;
    else if (r.style == BURST_WILLOW) count = 26;
    else if (r.style == BURST_DUAL_COLOR) count = 28;

    float baseAngle = randFloat(0.0f, 6.283185f);
    for (int i = 0; i < count; i++) {
        float angle = baseAngle + ((float)i / (float)count) * 6.283185f;
        float speed;
        float maxAge;
        float drag;
        float gravity;
        uint8_t hue = r.hue;
        uint8_t sat = 240;
        bool crackle = false;

        switch (r.style) {
            case BURST_RING:
                // Wide, dramatic expanding circular ring filling the sky
                speed = randFloat(12.2f, 14.0f) * r.power;
                maxAge = randFloat(0.95f, 1.25f);
                drag = 1.38f;
                gravity = 4.6f;
                hue = (uint8_t)(r.hue + (int8_t)random(-6, 7));
                break;

            case BURST_WILLOW:
                // Big sweeping golden-amber curtain with glittering crackle tips
                angle += randFloat(-0.20f, 0.20f);
                speed = randFloat(6.8f, 15.2f) * r.power;
                maxAge = randFloat(1.30f, 1.80f);
                drag = 1.18f;
                gravity = 7.2f;
                hue = (uint8_t)(28 + random8(14)); // Rich gold / warm amber
                sat = 215;
                crackle = true;
                break;

            case BURST_DUAL_COLOR: {
                // Big inner ring in accent hue + giant outer ring in primary hue
                bool inner = (i % 2 == 0);
                angle += randFloat(-0.10f, 0.10f);
                speed = (inner ? randFloat(6.8f, 9.0f) : randFloat(12.6f, 16.0f)) * r.power;
                maxAge = randFloat(1.05f, 1.45f);
                drag = 1.32f;
                gravity = 5.4f;
                hue = inner ? r.accentHue : r.hue;
                crackle = !inner && (random8(3) == 0);
                break;
            }

            case BURST_CHRYSANTHEMUM:
            default:
                // Huge starburst with long, lush arcs across the full 16x16 matrix
                angle += randFloat(-0.16f, 0.16f);
                speed = randFloat(6.5f, 16.4f) * r.power;
                maxAge = randFloat(1.05f, 1.50f);
                drag = 1.26f;
                gravity = 6.0f;
                hue = (uint8_t)(r.hue + (int8_t)random(-10, 11));
                crackle = (random8(4) == 0);
                break;
        }

        float vx = cosf(angle) * speed + r.vx * 0.20f;
        float vy = sinf(angle) * speed + 1.4f;
        spawnSpark(r.x, r.y, vx, vy, maxAge, drag, gravity, hue, sat, crackle);
    }
}

} // namespace

void drawFireworks() {
    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = nowMs;

    // Frame-rate-independent trail persistence so rocket tails and drooping sparks
    // look equally lush at 40 FPS (ESP32-C3) and 60 FPS (ESP32-S3)
    uint8_t fadeAmt = (uint8_t)constrain((int)(dt * 2350.0f), 26, 95);
    for (int i = 0; i < NUM_LEDS; i++) {
        leds[i].fadeToBlackBy(fadeAmt);
    }

    bool animated = LEDManager::isAnimatedMode();
    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    // Launch logic:
    // - Sound Reactive: beat/transient launches + gentle ambient fallback
    // - Animated: autonomous choreographed show with occasional 2-shell volleys
    if (animated) {
        if (nextAutoLaunchMs == 0 || nowMs >= nextAutoLaunchMs) {
            spawnRocket(randFloat(0.85f, 1.12f));
            if (volleyRemaining > 0) {
                volleyRemaining--;
                nextAutoLaunchMs = nowMs + (unsigned long)random(220, 420);
            } else {
                if (random8(4) == 0) {
                    volleyRemaining = 1; // Occasional double-shell volley
                    nextAutoLaunchMs = nowMs + (unsigned long)random(260, 460);
                } else {
                    nextAutoLaunchMs = nowMs + (unsigned long)random(700, 1450);
                }
            }
        }
    } else {
        float* bands = AudioProcessor::getFrequencyBands();
        float bass = max(bands[0], bands[1]);
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1500.0f, 0.0f, 1.0f);
        float energy = constrain(bass * 0.65f + envNorm * 0.40f, 0.0f, 1.0f);

        bool isBeat = ((energy > smoothedEnergy * 1.22f + 0.08f) || (energy > 0.62f)) &&
                      (nowMs - lastBeatLaunchMs >= 200);

        if (energy > smoothedEnergy) {
            smoothedEnergy = smoothedEnergy * 0.62f + energy * 0.38f;
        } else {
            smoothedEnergy = smoothedEnergy * 0.92f + energy * 0.08f;
        }

        if (isBeat) {
            lastBeatLaunchMs = nowMs;
            nextAutoLaunchMs = nowMs + (unsigned long)random(2000, 3200);
            spawnRocket(0.88f + energy * 0.50f);
            if (energy > 0.68f) {
                spawnRocket(0.82f + energy * 0.45f); // Double-shell burst on big beats
            }
        } else if (nextAutoLaunchMs == 0 || nowMs >= nextAutoLaunchMs) {
            // Calm, sparse fallback during silence so beats stand out boldly
            spawnRocket(0.70f + envNorm * 0.30f);
            nextAutoLaunchMs = nowMs + (unsigned long)random(2200, 3600);
        }
    }

    // Update & render rising rockets (razor-thin 1-pixel streak)
    for (int i = 0; i < MAX_ROCKETS; i++) {
        Rocket& r = rockets[i];
        if (!r.active) continue;

        r.vy -= 14.0f * dt;
        r.x += r.vx * dt;
        r.y += r.vy * dt;

        // Keep horizontal bounce cleanly inside matrix walls
        if (r.x < 1.5f) {
            r.x = 1.5f;
            r.vx = fabsf(r.vx);
        } else if (r.x > (MATRIX_WIDTH - 2.5f)) {
            r.x = MATRIX_WIDTH - 2.5f;
            r.vx = -fabsf(r.vx);
        }

        // Delicate warm ember rocket tip (strictly 1 column wide)
        CRGB headColor = fullColor
                             ? CRGB(210, 165, 95)
                             : CHSV(customHue, 115, 210);
        addRocketThinPixel(r.x, r.y, headColor);

        // Detonate once rocket reaches its target altitude or nears apex
        if (r.y >= r.targetY || r.vy <= 1.4f || r.y >= (MATRIX_HEIGHT - 2.2f)) {
            r.active = false;
            detonateRocket(r);
        }
    }

    // Update & render bright expanding white-hot detonation core flashes
    for (int i = 0; i < MAX_FLASHES; i++) {
        BurstFlash& f = flashes[i];
        if (!f.active) continue;

        f.age += dt;
        if (f.age >= 0.14f) {
            f.active = false;
            continue;
        }
        float life = 1.0f - (f.age / 0.14f);
        uint8_t coreBri = (uint8_t)(life * 255.0f);
        uint8_t haloBri = (uint8_t)(life * life * 175.0f);
        uint8_t flashHue = fullColor ? f.hue : customHue;
        uint8_t flashSat = (uint8_t)(45 + (1.0f - life) * 135.0f);

        addPixelSubpixel(f.x, f.y, CHSV(flashHue, flashSat, coreBri));
        CRGB halo = CHSV(flashHue, (uint8_t)min(255, (int)flashSat + 45), haloBri);
        float spread = 0.85f + (1.0f - life) * 0.85f;
        addPixelSubpixel(f.x - spread, f.y, halo);
        addPixelSubpixel(f.x + spread, f.y, halo);
        addPixelSubpixel(f.x, f.y - spread, halo);
        addPixelSubpixel(f.x, f.y + spread, halo);
    }

    // Update & render bursting sparks
    for (int i = 0; i < MAX_SPARKS; i++) {
        Spark& s = sparks[i];
        if (!s.active) continue;

        s.age += dt;
        if (s.age >= s.maxAge) {
            s.active = false;
            continue;
        }

        float damp = max(0.0f, 1.0f - s.drag * dt);
        s.vx *= damp;
        s.vy = s.vy * damp - s.gravity * dt;
        s.x += s.vx * dt;
        s.y += s.vy * dt;

        if (s.x < -0.6f || s.x > (MATRIX_WIDTH - 0.4f) ||
            s.y < -0.6f || s.y > (MATRIX_HEIGHT - 0.4f)) {
            s.active = false;
            continue;
        }

        float progress = s.age / s.maxAge; // 0.0 -> 1.0
        float life = 1.0f - progress;
        // Bright bloom at burst, smooth fade-out at tail
        float briF = powf(life, 0.72f) * 255.0f;

        // Optional sparkling crackle strobe during the second half of spark life
        if (s.crackle && progress > 0.48f) {
            uint8_t tick = (uint8_t)((nowMs >> 5) + s.twinkleSeed);
            if ((tick & 0x03) == 0) {
                briF = min(255.0f, briF * 1.45f + 45.0f);
            } else if ((tick & 0x03) == 2) {
                briF *= 0.35f;
            }
        }

        uint8_t bri = (uint8_t)constrain((int)briF, 0, 255);
        // Starts hot (lower saturation), cools into rich vivid hue
        uint8_t targetSat = fullColor ? s.sat : 245;
        uint8_t sat = (progress < 0.22f)
                          ? (uint8_t)(110 + (progress / 0.22f) * (targetSat - 110))
                          : targetSat;
        uint8_t hue = fullColor ? s.hue : customHue;

        addPixelSubpixel(s.x, s.y, CHSV(hue, sat, bri));
    }
}
