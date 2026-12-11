#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Phish Logo: Iconic fish-shaped wordmark silhouette on a deep midnight-navy backdrop
// with continuously shifting psychedelic horizontal gradient bands and rising bubbles
// floating up from the fish's mouth.
namespace {

// 16x16 Phish logo bitmap (row 0 = top y=15, row 15 = bottom y=0)
//   0 = deep navy background (and stylized P-H-I-S-H interior cutouts)
//   1 = fish body & forked tail (filled with shifting psychedelic gradient)
//   2 = bright round fish eye
static const uint8_t PHISH_BITMAP[16][16] = {
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // r00 (bubble zone top-left)
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // r01
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // r02
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // r03
    {0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 1, 0, 0, 0, 0, 0}, // r04 dorsal arch
    {0, 0, 0, 0, 1, 1, 1, 0, 1, 1, 1, 1, 0, 0, 0, 0}, // r05 upper body + I-dot cutout
    {0, 0, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1}, // r06 upper body + tail top tip
    {0, 0, 2, 1, 1, 0, 1, 1, 1, 1, 1, 0, 1, 1, 1, 1}, // r07 eye + body + upper tail flare
    {0, 1, 1, 1, 1, 1, 1, 0, 1, 0, 1, 1, 1, 1, 1, 0}, // r08 mouth + body + tail waist
    {0, 1, 0, 1, 1, 0, 1, 1, 1, 1, 0, 1, 1, 1, 1, 0}, // r09 gill notch + body + tail waist
    {0, 0, 1, 1, 1, 0, 1, 0, 1, 1, 1, 1, 0, 1, 1, 1}, // r10 chin + body + lower tail flare
    {0, 0, 0, 1, 1, 1, 1, 1, 1, 0, 1, 1, 0, 0, 1, 1}, // r11 belly + lower tail
    {0, 0, 0, 0, 1, 1, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1}, // r12 lower belly + tail bottom tip
    {0, 0, 0, 0, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0, 0, 0}, // r13 bottom curve
    {0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0}, // r14 belly tip
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}  // r15
};

struct Bubble {
    float x;
    float y;
    float speed;
    float wobblePhase;
    float wobbleAmp;
    float hueOffset;
};

static constexpr int NUM_BUBBLES = 5;
static Bubble bubbles[NUM_BUBBLES] = {};
static bool bubblesInit = false;
static float gradPhase = 0.0f;
static float smoothEnergy = 0.0f;

// Smooth randomized camera state (zoom, pan, tilt)
static bool camInit = false;
static float curZoom = 1.0f;
static float curTilt = 0.0f;
static float curCamCol = 7.5f;
static float curCamRow = 7.5f;
static float targetZoom = 1.0f;
static float targetTilt = 0.0f;
static float targetCamCol = 7.5f;
static float targetCamRow = 7.5f;
static float camTimer = 0.0f;
static float camHoldDuration = 3.0f;

// Sample the 16x16 bitmap with bilinear interpolation for smooth antialiasing.
// Outputs bodyCoverage [0..1] and eyeCoverage [0..1].
static void samplePhishBitmap(float u, float v, float& bodyCov, float& eyeCov) {
    if (u < -0.5f || u > 15.5f || v < -0.5f || v > 15.5f) {
        bodyCov = 0.0f;
        eyeCov = 0.0f;
        return;
    }

    int c0 = (int)floorf(u);
    int r0 = (int)floorf(v);
    float fu = u - (float)c0;
    float fv = v - (float)r0;

    // Smoothstep fractional weights for crisp-yet-smooth antialiasing
    fu = fu * fu * (3.0f - 2.0f * fu);
    fv = fv * fv * (3.0f - 2.0f * fv);

    float b00 = 0.0f, b10 = 0.0f, b01 = 0.0f, b11 = 0.0f;
    float e00 = 0.0f, e10 = 0.0f, e01 = 0.0f, e11 = 0.0f;

    auto readCell = [](int r, int c, float& b, float& e) {
        if (r >= 0 && r < 16 && c >= 0 && c < 16) {
            uint8_t code = PHISH_BITMAP[r][c];
            b = (code == 1) ? 1.0f : 0.0f;
            e = (code == 2) ? 1.0f : 0.0f;
        }
    };

    readCell(r0,     c0,     b00, e00);
    readCell(r0,     c0 + 1, b10, e10);
    readCell(r0 + 1, c0,     b01, e01);
    readCell(r0 + 1, c0 + 1, b11, e11);

    float bTop = b00 + (b10 - b00) * fu;
    float bBot = b01 + (b11 - b01) * fu;
    bodyCov = bTop + (bBot - bTop) * fv;

    float eTop = e00 + (e10 - e00) * fu;
    float eBot = e01 + (e11 - e01) * fu;
    eyeCov = eTop + (eBot - eTop) * fv;
}

static float randFloat(float lo, float hi) {
    return lo + ((float)(esp_random() & 0xFFFF) / 65535.0f) * (hi - lo);
}

static void initBubbles() {
    if (bubblesInit) return;
    for (int i = 0; i < NUM_BUBBLES; i++) {
        bubbles[i].x = randFloat(0.4f, 1.8f);
        bubbles[i].y = 8.0f + (float)i * 1.6f;
        bubbles[i].speed = randFloat(1.9f, 3.1f);
        bubbles[i].wobblePhase = randFloat(0.0f, 6.283185f);
        bubbles[i].wobbleAmp = randFloat(0.35f, 0.75f);
        bubbles[i].hueOffset = (float)(i * 28);
    }
    bubblesInit = true;
}

} // namespace

void drawPhishLogo() {
    initBubbles();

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

    // Continuously shift the psychedelic gradient bands (calm when quiet, surging with music)
    float flowSpeed = animated ? 26.0f : (12.0f + smoothEnergy * 165.0f);
    gradPhase += flowSpeed * dt;
    if (gradPhase >= 256.0f) gradPhase -= 256.0f;

    // Smooth randomized zoom (0.72x zoomed out .. 1.55x zoomed in), pan, and tilt
    float camRate = animated ? 1.0f : (0.50f + smoothEnergy * 2.05f);
    if (!camInit) {
        camInit = true;
        camTimer = camHoldDuration;
    }
    camTimer += dt * camRate;
    if (camTimer >= camHoldDuration) {
        camTimer = 0.0f;
        camHoldDuration = randFloat(2.2f, 4.4f);
        targetZoom = randFloat(0.72f, 1.55f);
        targetTilt = randFloat(-0.38f, 0.38f); // ~ +/-22 degrees
        if (targetZoom > 1.05f) {
            // Zoomed in: pan across where it says PHISH
            targetCamCol = randFloat(4.5f, 11.2f);
            targetCamRow = randFloat(7.2f, 8.6f);
        } else {
            // Zoomed out: center on the fish with subtle random drift
            targetCamCol = randFloat(6.9f, 8.1f);
            targetCamRow = randFloat(6.9f, 8.1f);
        }
    }

    float camLerp = min(1.0f, dt * 1.4f * camRate);
    curZoom += (targetZoom - curZoom) * camLerp;
    curTilt += (targetTilt - curTilt) * camLerp;
    curCamCol += (targetCamCol - curCamCol) * camLerp;
    curCamRow += (targetCamRow - curCamRow) * camLerp;

    float zoom = curZoom * (animated ? 1.0f : (0.95f + smoothEnergy * 0.24f));
    float invZoom = 1.0f / zoom;
    float cosT = cosf(curTilt);
    float sinT = sinf(curTilt);
    float camCol = curCamCol;
    float camRow = curCamRow;

    // 1. Black backdrop
    CRGB bgCol = CRGB::Black;

    // 2. Render antialiased Phish logo with 2x2 supersampling + bilinear bitmap sampling
    float halfW = (float)MATRIX_WIDTH * 0.5f;
    float halfH = (float)MATRIX_HEIGHT * 0.5f;
    static constexpr float subOffsets[2] = {-0.25f, 0.25f};

    for (int py = 0; py < MATRIX_HEIGHT; py++) {
        for (int px = 0; px < MATRIX_WIDTH; px++) {
            float bodySum = 0.0f;
            float eyeSum = 0.0f;

            for (int sy = 0; sy < 2; sy++) {
                float dy = ((float)py + 0.5f + subOffsets[sy] - halfH) * invZoom;
                for (int sx = 0; sx < 2; sx++) {
                    float dx = ((float)px + 0.5f + subOffsets[sx] - halfW) * invZoom;
                    // Rotate by tilt around camera center (screen y is up, bitmap row v is down)
                    float u = camCol + (dx * cosT + dy * sinT);
                    float v = camRow - (-dx * sinT + dy * cosT);
                    float bCov = 0.0f, eCov = 0.0f;
                    samplePhishBitmap(u, v, bCov, eCov);
                    bodySum += bCov;
                    eyeSum += eCov;
                }
            }

            float bodyCov = bodySum * 0.25f;
            float eyeCov = eyeSum * 0.25f;
            float totalCov = min(1.0f, bodyCov + eyeCov);

            if (totalCov <= 0.005f) {
                leds[getLEDIndex((uint8_t)px, (uint8_t)py)] = bgCol;
                continue;
            }

            // Sample gradient at pixel center in bitmap space
            float dxC = ((float)px + 0.5f - halfW) * invZoom;
            float dyC = ((float)py + 0.5f - halfH) * invZoom;
            float uCenter = camCol + (dxC * cosT + dyC * sinT);
            float vCenter = camRow - (-dxC * sinT + dyC * cosT);

            float bandHueBase = gradPhase + vCenter * 16.5f;
            float waveShift = sinf(uCenter * 0.28f + gradPhase * 0.049f) * 8.0f;
            uint8_t h = (uint8_t)((int)(bandHueBase + waveShift) & 0xFF);

            CRGB bodyCol;
            if (fullColor) {
                uint8_t sat = (uint8_t)constrain((int)(242 - smoothEnergy * 24.0f), 205, 248);
                uint8_t bri = (uint8_t)constrain((int)(230 + smoothEnergy * 25.0f), 220, 255);
                bodyCol = CHSV(h, sat, bri);
            } else {
                float shade = 0.5f + 0.5f * sinf(vCenter * 0.52f + gradPhase * 0.098f + uCenter * 0.14f);
                uint8_t bri = (uint8_t)(115 + shade * 140.0f);
                uint8_t sat = (uint8_t)(248 - shade * 65.0f);
                uint8_t hue = (uint8_t)(customHue + (int)((shade - 0.5f) * 26.0f));
                bodyCol = CHSV(hue, sat, bri);
            }

            CRGB eyeCol = fullColor
                ? CRGB(CHSV((uint8_t)(h + 24), 110, 255))
                : CRGB(CHSV(customHue, 65, 255));

            // Blend body and eye according to their relative coverage
            float eyeWeight = (totalCov > 0.0f) ? (eyeCov / (bodyCov + eyeCov)) : 0.0f;
            CRGB fgCol = blend(bodyCol, eyeCol, (fract8)(eyeWeight * 255.0f));
            leds[getLEDIndex((uint8_t)px, (uint8_t)py)] = blend(bgCol, fgCol, (fract8)(totalCov * 255.0f));
        }
    }

    // 3. Animated antialiased bubbles rising from the fish's mouth in world space
    float bubbleSpeedMul = animated ? 0.90f : (1.0f + smoothEnergy * 0.95f);
    for (int i = 0; i < NUM_BUBBLES; i++) {
        Bubble& b = bubbles[i];
        b.y += b.speed * bubbleSpeedMul * dt;
        b.wobblePhase += dt * 3.4f;

        if (b.y >= 16.0f) {
            // Respawn right at the fish's mouth (x ~= 0.8, y ~= 7.8)
            b.y = randFloat(7.5f, 8.6f);
            b.x = randFloat(0.3f, 1.3f);
            b.speed = randFloat(1.9f, 3.2f);
            b.wobbleAmp = randFloat(0.35f, 0.80f);
        }

        // Slight outward drift as bubbles rise toward the top-left corner
        float riseFrac = constrain((b.y - 7.5f) / 8.5f, 0.0f, 1.0f);
        float bu = b.x + sinf(b.wobblePhase) * b.wobbleAmp * (0.35f + riseFrac * 0.65f);
        float bv = 15.0f - b.y; // convert y (0=bottom, 15=top) to bitmap row

        // Project bubble into screen space (accounting for pan, tilt, and zoom)
        float du = bu - camCol;
        float dv = camRow - bv;
        float rdx = du * cosT - dv * sinT;
        float rdy = du * sinT + dv * cosT;
        float sx = halfW + rdx * zoom - 0.5f;
        float sy = halfH + rdy * zoom - 0.5f;

        uint8_t bHue = fullColor
            ? (uint8_t)((int)(gradPhase + b.hueOffset + riseFrac * 60.0f) & 0xFF)
            : (uint8_t)(customHue + (int)(riseFrac * 18.0f));
        uint8_t bSat = (uint8_t)(165 - riseFrac * 55.0f);
        uint8_t bBri = (uint8_t)(155 + riseFrac * 95.0f);
        CRGB bCol = CHSV(bHue, bSat, bBri);

        int minX = max(0, (int)floorf(sx - 1.0f));
        int maxX = min(MATRIX_WIDTH - 1, (int)ceilf(sx + 1.0f));
        int minY = max(0, (int)floorf(sy - 1.0f));
        int maxY = min(MATRIX_HEIGHT - 1, (int)ceilf(sy + 1.0f));

        for (int iy = minY; iy <= maxY; iy++) {
            for (int ix = minX; ix <= maxX; ix++) {
                float dx = (float)ix - sx;
                float dy = (float)iy - sy;
                float dist = sqrtf(dx * dx + dy * dy);
                float cov = constrain(1.0f - dist / (0.85f * sqrtf(zoom)), 0.0f, 1.0f);
                if (cov > 0.01f) {
                    int idx = getLEDIndex((uint8_t)ix, (uint8_t)iy);
                    leds[idx] = blend(leds[idx], bCol, (fract8)(cov * 255.0f));
                }
            }
        }
    }
}
