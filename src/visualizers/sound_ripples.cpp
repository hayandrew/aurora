#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Sound Ripples: Fluid raindrop-on-water wave simulation with impact splashes,
// dispersive primary + trailing secondary ripple rings, true multi-drop wave
// interference, and liquid crest specular highlights.
// Uses precomputed trig/Gaussian LUTs so no-FPU ESP32-C3 runs smoothly at 60 FPS.
namespace {

static constexpr int MAX_DROPS = 8;
static constexpr float RAD_TO_LUT = 40.74366543f; // 256 / (2*PI)

struct WaterDrop {
    float x;
    float y;
    float age;        // Seconds since raindrop struck the water
    float maxAge;     // Lifetime in seconds
    float waveSpeed;  // Radial propagation speed (pixels/sec)
    float amp;        // Impact strength (0.45 .. 1.0)
    uint8_t hue;
    bool active;
};

static WaterDrop drops[MAX_DROPS] = {};

static float cosLut[256];
static float expNegLut[128]; // exp(-u) for u in [0 .. 6.4)
static bool rippleLutsInit = false;

static void initRippleLuts() {
    if (rippleLutsInit) return;
    for (int i = 0; i < 256; i++) {
        cosLut[i] = cosf((float)i * (6.2831853f / 256.0f));
    }
    for (int i = 0; i < 128; i++) {
        float u = (float)i * (6.4f / 128.0f);
        expNegLut[i] = expf(-u);
    }
    rippleLutsInit = true;
}

static inline float fastCos(float rad) {
    return cosLut[(uint8_t)(int32_t)(rad * RAD_TO_LUT)];
}

static inline float fastExpNeg(float u) {
    if (u <= 0.0f) return 1.0f;
    if (u >= 6.35f) return 0.0f;
    return expNegLut[(int)(u * (128.0f / 6.4f))];
}

static inline float rand01() {
    return (float)(esp_random() & 0xFFFF) / 65535.0f;
}

// Gentle randomly wandering tempo (38% .. 100%) for Animated mode
static float getAnimatedRaindropTempo(float dt) {
    static unsigned long nextTargetMs = 0;
    static float tempo = 0.70f;
    static float targetTempo = 0.70f;

    unsigned long now = millis();
    if (now >= nextTargetMs) {
        targetTempo = 0.38f + rand01() * 0.62f;
        nextTargetMs = now + 2800 + (esp_random() % 3800);
    }
    tempo += (targetTempo - tempo) * min(1.0f, dt * 0.65f);
    return tempo;
}

static void spawnWaterDrop(float amp, uint8_t hue, bool animated) {
    // Pick an inactive slot, or recycle the oldest drop if all slots are active
    int slot = -1;
    float oldestFrac = -1.0f;
    for (int i = 0; i < MAX_DROPS; i++) {
        if (!drops[i].active) {
            slot = i;
            break;
        }
        float frac = drops[i].age / drops[i].maxAge;
        if (frac > oldestFrac) {
            oldestFrac = frac;
            slot = i;
        }
    }
    if (slot < 0) return;

    // Keep impact centers gently spaced away from the very last drop for natural pond coverage
    static float lastX = -10.0f;
    static float lastY = -10.0f;
    float nx = 1.5f + rand01() * (float)(MATRIX_WIDTH  - 3);
    float ny = 1.5f + rand01() * (float)(MATRIX_HEIGHT - 3);
    for (int attempt = 0; attempt < 3; attempt++) {
        float dx = nx - lastX;
        float dy = ny - lastY;
        if (dx * dx + dy * dy >= 14.0f) break;
        nx = 1.5f + rand01() * (float)(MATRIX_WIDTH  - 3);
        ny = 1.5f + rand01() * (float)(MATRIX_HEIGHT - 3);
    }
    lastX = nx;
    lastY = ny;

    drops[slot].active    = true;
    drops[slot].x         = nx;
    drops[slot].y         = ny;
    drops[slot].age       = 0.0f;
    drops[slot].amp       = constrain(amp, 0.45f, 1.0f);
    drops[slot].hue       = hue;
    // Larger raindrops travel slightly faster and linger longer like real water waves
    drops[slot].waveSpeed = animated
                                ? (3.2f + drops[slot].amp * 1.6f)
                                : (5.0f + drops[slot].amp * 2.4f);
    drops[slot].maxAge    = animated
                                ? (2.6f + drops[slot].amp * 1.0f)
                                : (1.7f + drops[slot].amp * 0.8f);
}

} // namespace

void drawSoundRipples() {
    initRippleLuts();

    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = nowMs;

    bool animated = LEDManager::isAnimatedMode();
    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    float tempo = animated ? getAnimatedRaindropTempo(dt) : 1.0f;
    float simDt = dt * (animated ? tempo : 1.0f);

    // Harmoniously drifting palette anchor so consecutive drops create rich, liquid color blends
    static float paletteHue = 135.0f;
    paletteHue += dt * (animated ? 7.5f : 14.0f);
    if (paletteHue >= 256.0f) paletteHue -= 256.0f;

    // 1. Trigger raindrops: organic rain shower in Animated mode, sound-transient splashes in Sound mode
    static unsigned long lastDropMs = 0;
    if (animated) {
        static unsigned long nextRainMs = 0;
        if (nowMs >= nextRainMs) {
            float dropAmp = 0.52f + rand01() * 0.48f;
            // Varied vibrant aquatic + prism hues around the drifting palette
            uint8_t h = (uint8_t)((int)paletteHue + (int)((rand01() - 0.5f) * 145.0f));
            spawnWaterDrop(dropAmp, h, true);
            lastDropMs = nowMs;

            // Natural raindrop spacing: gentle drizzle when tempo is low, livelier shower at peak tempo
            float baseGap = 420.0f + rand01() * 580.0f;
            nextRainMs = nowMs + (unsigned long)(baseGap / (0.45f + tempo * 0.55f));
        }
    } else {
        float env  = AudioProcessor::getVolumeEnvelope();
        float peak = AudioProcessor::getPeakAmplitude();
        float* bands = AudioProcessor::getFrequencyBands();
        float bass   = max(bands[0], bands[1]);
        float treble = max(bands[5], bands[6]);

        static float smoothPeak = 0.0f;
        float delta = peak - smoothPeak;
        smoothPeak = smoothPeak * 0.72f + peak * 0.28f;

        if (delta > 320.0f && env > 180.0f && (nowMs - lastDropMs >= 130)) {
            float strength = constrain((delta - 220.0f) / 1400.0f + bass * 0.35f, 0.48f, 1.0f);
            // Map spectral character to vivid colorful drops (bass = rich warm/violet, treble = bright aqua/cyan)
            uint8_t h = (uint8_t)((int)paletteHue + (int)(treble * 95.0f) - (int)(bass * 55.0f) + (int)((rand01() - 0.5f) * 48.0f));
            spawnWaterDrop(strength, h, false);
            lastDropMs = nowMs;
        } else if (nowMs - lastDropMs >= 2200) {
            // Subtle lonely raindrop when the room is completely silent so the pond stays alive
            uint8_t h = (uint8_t)((int)paletteHue + (int)((rand01() - 0.5f) * 90.0f));
            spawnWaterDrop(0.50f, h, false);
            lastDropMs = nowMs;
        }
    }

    // 2. Advance active raindrops
    int activeCount = 0;
    for (int i = 0; i < MAX_DROPS; i++) {
        if (!drops[i].active) continue;
        drops[i].age += simDt;
        if (drops[i].age >= drops[i].maxAge) {
            drops[i].active = false;
            continue;
        }
        activeCount++;
    }

    // 3. Render continuous fluid water surface with multi-drop wave interference
    // Subtle dark still-water backdrop so ripples glide across a living liquid surface
    CRGB pondBase = fullColor ? CRGB(1, 3, 7) : CRGB(CHSV(customHue, 240, 7));
    if (activeCount == 0) {
        fill_solid(leds, NUM_LEDS, pondBase);
        return;
    }

    // Precompute per-drop frame parameters once outside the 256-pixel loop
    struct ActiveDropParams {
        float x, y;
        float radius;
        float invAhead2;
        float invBehind2;
        float envAmp;
        float splashAmp;
        float maxRange;
        float r, g, b;
    };
    ActiveDropParams active[MAX_DROPS];
    int nActive = 0;

    for (int i = 0; i < MAX_DROPS; i++) {
        if (!drops[i].active) continue;
        const WaterDrop& d = drops[i];
        float lifeFrac = d.age / d.maxAge; // 0 .. 1

        // Smooth fluid fade-in at impact and natural water dissipation tail
        float fadeIn  = min(1.0f, d.age * 10.0f);
        float invLife = 1.0f - lifeFrac;
        float fadeOut = invLife * invLife; // Smooth quadratic energy decay

        float R = d.age * d.waveSpeed;
        // Dispersive wave packet: crisp leading edge, longer trailing wake holding secondary ripple rings
        float wAhead  = 0.85f + R * 0.05f;
        float wBehind = 1.65f + R * 0.20f;

        // Brief bright droplet splash right at the strike point (first 0.24s)
        float splash = (d.age < 0.24f) ? ((1.0f - d.age / 0.24f) * d.amp) : 0.0f;

        CRGB baseCol = fullColor
                           ? CRGB(CHSV(d.hue, 235, 255))
                           : CRGB(CHSV(customHue, 235, 255));

        ActiveDropParams& p = active[nActive++];
        p.x          = d.x;
        p.y          = d.y;
        p.radius     = R;
        p.invAhead2  = 0.5f / (wAhead  * wAhead);
        p.invBehind2 = 0.5f / (wBehind * wBehind);
        p.envAmp     = d.amp * fadeIn * fadeOut;
        p.splashAmp  = splash;
        p.maxRange   = R + wAhead * 2.6f;
        p.r          = (float)baseCol.r;
        p.g          = (float)baseCol.g;
        p.b          = (float)baseCol.b;
    }

    for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
        float fx = (float)x;
        for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
            float fy = (float)y;

            float accR = (float)pondBase.r;
            float accG = (float)pondBase.g;
            float accB = (float)pondBase.b;
            float accCrest = 0.0f; // Tracks wave height for liquid specular highlights & interference

            for (int i = 0; i < nActive; i++) {
                const ActiveDropParams& p = active[i];
                float dx = fx - p.x;
                if (fabsf(dx) > p.maxRange && p.splashAmp <= 0.0f) continue;
                float dy = fy - p.y;
                if (fabsf(dy) > p.maxRange && p.splashAmp <= 0.0f) continue;

                float dSq = dx * dx + dy * dy;
                float dist = sqrtf(dSq);

                float contrib = 0.0f;
                float spec = 0.0f;

                // A. Concentric dispersive ripple wave train (primary crest + trough + trailing secondary ring)
                if (dist <= p.maxRange) {
                    float delta = dist - p.radius;
                    float invW2 = (delta >= 0.0f) ? p.invAhead2 : p.invBehind2;
                    float packet = fastExpNeg(delta * delta * invW2);

                    if (packet > 0.015f) {
                        // Wavelength ~2.9 px fits primary + secondary concentric rings cleanly on 16x16
                        float wave = fastCos(delta * 2.15f);
                        // Bright liquid crests with silky continuous water sheen across troughs
                        float crest = (wave > 0.0f) ? wave : 0.0f;
                        float crestSmooth = crest * (0.65f + 0.35f * crest);
                        float sheen = (0.5f + 0.5f * wave) * 0.22f;

                        // Natural 2D circular spreading attenuation
                        float spread = 1.0f / (1.0f + dist * 0.12f);
                        float energy = packet * p.envAmp * spread;

                        contrib += energy * (crestSmooth + sheen);
                        spec    += energy * crest * crest;
                    }
                }

                // B. Droplet strike splash flash right at impact center
                if (p.splashAmp > 0.01f && dSq < 3.2f) {
                    float s = p.splashAmp * fastExpNeg(dSq * 1.45f);
                    contrib += s * 0.95f;
                    spec    += s * 0.90f;
                }

                if (contrib > 0.005f) {
                    accR += p.r * contrib;
                    accG += p.g * contrib;
                    accB += p.b * contrib;
                    accCrest += spec;
                }
            }

            // Liquid specular glint where a fresh crest peaks or two ripples interfere constructively
            if (accCrest > 0.45f) {
                float glint = min(1.0f, (accCrest - 0.45f) * 0.75f) * 95.0f;
                accR += glint;
                accG += glint;
                accB += glint;
            }

            // C1-continuous shoulder compression above 210 prevents harsh clipping when multiple drops overlap
            int outR = (int)(accR > 210.0f ? (255.0f - 45.0f * fastExpNeg((accR - 210.0f) * (1.0f / 45.0f))) : accR);
            int outG = (int)(accG > 210.0f ? (255.0f - 45.0f * fastExpNeg((accG - 210.0f) * (1.0f / 45.0f))) : accG);
            int outB = (int)(accB > 210.0f ? (255.0f - 45.0f * fastExpNeg((accB - 210.0f) * (1.0f / 45.0f))) : accB);

            leds[getLEDIndex(x, y)] = CRGB(
                (uint8_t)constrain(outR, 0, 255),
                (uint8_t)constrain(outG, 0, 255),
                (uint8_t)constrain(outB, 0, 255)
            );
        }
    }
}
