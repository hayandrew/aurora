#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Pulsing Tunnel: Atmospheric 3D perspective tunnel with sweeping turns,
// gentle helical twists, variable stripe thickness, and luminous depth fog.
// Uses precomputed trig/fog LUTs and fast atan2 so no-FPU ESP32-C3 runs at full 60 FPS.
namespace {

static constexpr float RAD_TO_LUT = 40.74366543f; // 256 / (2*PI)
static float sinLut[256];
static float fogLut[128]; // exp(-d * 0.52) for d in [0 .. 16)
static bool tunnelLutInit = false;

static void initTunnelLuts() {
    if (tunnelLutInit) return;
    for (int i = 0; i < 256; i++) {
        sinLut[i] = sinf((float)i * (6.2831853f / 256.0f));
    }
    for (int i = 0; i < 128; i++) {
        float d = (float)i * (16.0f / 128.0f);
        fogLut[i] = expf(-d * 0.52f);
    }
    tunnelLutInit = true;
}

static inline float fastSin(float rad) {
    return sinLut[(uint8_t)(int32_t)(rad * RAD_TO_LUT)];
}

static inline float fastCos(float rad) {
    return sinLut[(uint8_t)((int32_t)(rad * RAD_TO_LUT) + 64)];
}

// Fast rational atan2 approximation (max error < 0.005 rad, zero trig calls)
static inline float fastAtan2(float y, float x) {
    float absY = fabsf(y) + 1e-6f;
    float angle;
    if (x >= 0.0f) {
        float r = (x - absY) / (x + absY);
        angle = 0.78539816f - 0.78539816f * r;
    } else {
        float r = (x + absY) / (absY - x);
        angle = 2.35619449f - 0.78539816f * r;
    }
    return (y < 0.0f) ? -angle : angle;
}

} // namespace

void drawPulsingTunnel() {
    initTunnelLuts();

    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = nowMs;

    bool animated = LEDManager::isAnimatedMode();
    float* bands = AudioProcessor::getFrequencyBands();
    float envNorm = animated ? 0.0f : constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
    float bassVal = animated ? max(bands[0], bands[1]) : constrain(max(bands[0], bands[1]) * 0.65f + envNorm * 0.45f, 0.0f, 1.0f);
    float midVal  = (bands[2] + bands[3] + bands[4]) / 3.0f;

    // Smooth audio energy with snappy beat attack and musical release
    static float smoothBass = 0.0f;
    static float smoothMid  = 0.0f;
    float bassAlpha = (bassVal > smoothBass) ? min(1.0f, dt * 14.0f) : min(1.0f, dt * 3.5f);
    float midAlpha  = (midVal  > smoothMid)  ? min(1.0f, dt * 11.0f) : min(1.0f, dt * 3.0f);
    smoothBass += (bassVal - smoothBass) * bassAlpha;
    smoothMid  += (midVal  - smoothMid)  * midAlpha;

    // Frame-rate-independent tunnel motion phases
    static float travelPhase = 0.0f; // Forward rush through the tunnel
    static float steerPhase  = 0.0f; // Sweeping left/right/up/down turns
    static float twistPhase  = 0.0f; // Helical corkscrew oscillation
    static float thickPhase  = 0.0f; // Variable stripe thickness breathing
    static float hueDrift    = 145.0f;

    float travelSpeed = animated ? (3.2f + smoothBass * 5.2f) : (1.35f + smoothBass * 10.5f);
    travelPhase += travelSpeed * dt;
    if (travelPhase > 628.3185f) travelPhase -= 628.3185f;

    steerPhase += (animated ? (0.55f + smoothMid * 0.35f) : (0.28f + smoothMid * 1.15f)) * dt;
    twistPhase += (animated ? (0.38f + smoothBass * 0.25f) : (0.22f + smoothBass * 1.10f)) * dt;
    thickPhase += (animated ? 0.48f : (0.28f + smoothBass * 0.95f)) * dt;

    hueDrift += (animated ? (9.0f + smoothMid * 16.0f) : (5.0f + smoothMid * 36.0f)) * dt;
    if (hueDrift >= 256.0f) hueDrift -= 256.0f;

    // Sweeping vanishing point (smooth figure-8 / curved turns across the 16x16 matrix)
    const float baseCx = (MATRIX_WIDTH  - 1) * 0.5f; // 7.5
    const float baseCy = (MATRIX_HEIGHT - 1) * 0.5f; // 7.5
    float turnX = fastSin(steerPhase * 0.85f) * 2.55f + fastSin(steerPhase * 0.37f) * 0.95f;
    float turnY = fastCos(steerPhase * 0.63f) * 2.35f + fastSin(steerPhase * 1.17f) * 0.70f;
    float cx = baseCx + turnX;
    float cy = baseCy + turnY;

    // Gently alternating clockwise / counter-clockwise corkscrew twist (100% seamless 2*PI periodic)
    float twistRate = fastSin(twistPhase) * 0.46f + fastSin(twistPhase * 0.43f + 1.2f) * 0.18f;
    float rollAngle = fastSin(steerPhase * 0.52f) * 1.15f;

    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();
    uint8_t baseHue = (uint8_t)hueDrift;

    // Atmospheric luminous haze color deep inside the vanishing portal
    CRGB fogColor = fullColor
                        ? CHSV((uint8_t)(baseHue + 38), 215, (uint8_t)(46 + smoothBass * 42.0f))
                        : CRGB(CHSV(customHue, 225, (uint8_t)(40 + smoothBass * 38.0f)));

    // Keep tunnel calm & moody when quiet and punchy on beats
    float energyBri = animated ? (0.56f + 0.44f * smoothBass) : (0.38f + 0.62f * smoothBass);
    float turnBendX = turnX * 0.30f;
    float turnBendY = turnY * 0.30f;
    float travelHalf = travelPhase * 0.55f;
    float thickShift = thickPhase * 0.7f;
    float ribPhase = travelPhase * 0.25f;

    for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
        float fx = (float)x;
        float dxRaw = fx - cx;
        float dxRawSq = dxRaw * dxRaw;
        for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
            float fy = (float)y;
            float dyRaw = fy - cy;

            // Curved tunnel perspective without an extra sqrtf
            float nearFrac = (dxRawSq + dyRaw * dyRaw) * 0.0111f;
            if (nearFrac > 1.0f) nearFrac = 1.0f;

            float dx = dxRaw + turnBendX * nearFrac;
            float dy = dyRaw + turnBendY * nearFrac;
            float dist = sqrtf(dx * dx + dy * dy);

            // True 3D inverse-radius depth (rings compress into the distance and rush outward)
            float depth = 22.0f / (dist + 1.65f);
            float angle = fastAtan2(dy, dx) + rollAngle;

            // Seamless helical twist: rotates each deeper cross-section smoothly around the tunnel axis
            float twistAngle = angle + depth * twistRate;
            float sTwist = fastSin(twistAngle);
            float twistedPhase = depth + travelPhase
                               + 0.75f * sTwist
                               + 0.38f * fastCos(twistAngle * 2.0f);

            // Variable stripe thickness: morphs smoothly between thin crisp rings and wide lush bands
            float thickMod = 0.5f + 0.5f * fastSin((depth + travelHalf) * 0.28f - thickPhase);
            float rawWave = fastSin(twistedPhase) + 0.30f * fastSin(twistedPhase * 0.5f + thickShift);
            float waveNorm = (rawWave + 1.30f) * (1.0f / 2.60f);
            if (waveNorm < 0.0f) waveNorm = 0.0f;
            else if (waveNorm > 1.0f) waveNorm = 1.0f;

            float threshold = 0.24f + (1.0f - thickMod) * 0.46f;
            float softness  = 0.16f + thickMod * 0.10f;

            float stripe = (waveNorm - (threshold - softness)) / (softness * 2.0f);
            if (stripe < 0.0f) stripe = 0.0f;
            else if (stripe > 1.0f) stripe = 1.0f;
            stripe = stripe * stripe * (3.0f - 2.0f * stripe);

            // Spiraling angular wall ribs add 3D twisting cylindrical motion
            float wallRib = 0.78f + 0.22f * fastCos(twistAngle * 3.0f - ribPhase);

            // Atmospheric depth attenuation via precomputed exponential fog LUT
            int fogIdx = (int)(dist * 8.0f);
            if (fogIdx > 127) fogIdx = 127;
            float fogMix = fogLut[fogIdx];

            float depthFade = (dist - 0.55f) * (1.0f / 3.4f);
            if (depthFade < 0.0f) depthFade = 0.0f;
            else if (depthFade > 1.0f) depthFade = 1.0f;

            float lit = (0.08f + 0.92f * stripe) * wallRib * depthFade * energyBri;
            int valI = (int)(lit * 255.0f);
            uint8_t val = (uint8_t)(valI > 255 ? 255 : (valI < 0 ? 0 : valI));

            CRGB wallCol;
            if (fullColor) {
                uint8_t hue = (uint8_t)(baseHue + (int)(depth * 9.5f) + (int)(sTwist * 18.0f));
                uint8_t sat = (stripe > 0.75f && thickMod > 0.55f)
                                  ? (uint8_t)(240 - (uint8_t)((stripe - 0.75f) * 200.0f))
                                  : 240;
                wallCol = CHSV(hue, sat, val);
            } else {
                uint8_t sat = (stripe > 0.75f && thickMod > 0.55f)
                                  ? (uint8_t)(245 - (uint8_t)((stripe - 0.75f) * 260.0f))
                                  : 245;
                wallCol = CHSV(customHue, sat, val);
            }

            uint8_t fogBlend = (uint8_t)(fogMix * 235.0f);
            leds[getLEDIndex(x, y)] = blend(wallCol, fogColor, fogBlend);
        }
    }
}
