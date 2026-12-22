#include "visualizers.h"
#include "led_manager.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

namespace {

// Bold 7x7 geometric pixel font (bit 6 = leftmost col 0, bit 0 = rightmost col 6)
static const uint8_t CD_FONT_7X7[10][7] = {
    { 0x3E, 0x63, 0x63, 0x63, 0x63, 0x63, 0x3E }, // 0
    { 0x0C, 0x1C, 0x0C, 0x0C, 0x0C, 0x0C, 0x3F }, // 1
    { 0x3E, 0x63, 0x03, 0x1E, 0x30, 0x60, 0x7F }, // 2
    { 0x3E, 0x63, 0x03, 0x1E, 0x03, 0x63, 0x3E }, // 3
    { 0x0E, 0x1E, 0x36, 0x66, 0x7F, 0x06, 0x06 }, // 4
    { 0x7F, 0x60, 0x7E, 0x03, 0x03, 0x63, 0x3E }, // 5
    { 0x3E, 0x60, 0x7E, 0x63, 0x63, 0x63, 0x3E }, // 6
    { 0x7F, 0x63, 0x06, 0x0C, 0x18, 0x18, 0x18 }, // 7
    { 0x3E, 0x63, 0x63, 0x3E, 0x63, 0x63, 0x3E }, // 8
    { 0x3E, 0x63, 0x63, 0x3F, 0x03, 0x63, 0x3E }  // 9
};

static constexpr uint32_t FINAL_ZOOM_DIGITAL_MS   = 10000UL;
static constexpr uint32_t FINAL_ZOOM_HOURGLASS_MS = 5000UL;
static constexpr uint32_t ZERO_FLASH_MS           = 280UL;
static constexpr uint32_t EXPLOSION_BURST_MS      = 2220UL;
static constexpr uint32_t EXPLOSION_TOTAL_MS      = ZERO_FLASH_MS + EXPLOSION_BURST_MS;
static constexpr uint32_t STOP_SIGN_MS            = 5000UL;
static constexpr uint8_t  EXPLOSION_SPARK_COUNT   = 28;

struct ExplosionSpark {
    float x;
    float y;
    float vx;
    float vy;
    float life;
    float decay;
    uint8_t hueOffset;
};

static CountdownState cdState = COUNTDOWN_IDLE;
static uint32_t cdDurationMs = 0;
static uint32_t cdBaseRemainingMs = 0;
static unsigned long cdStartMs = 0;
static unsigned long cdExplosionStartMs = 0;
static unsigned long cdFinishedStartMs = 0;
static unsigned long cdLastPhysicsMs = 0;
static bool cdSparksInitialized = false;
static ExplosionSpark cdSparks[EXPLOSION_SPARK_COUNT];

enum EggCreature : uint8_t {
    EGG_DUCK = 0,
    EGG_DINO,
    EGG_OCTOPUS,
    EGG_ALIEN,
    EGG_GHOST,
    EGG_DRAGON,
    EGG_SLIME,
    EGG_TURTLE,
    EGG_CRAB,
    EGG_CAT,
    EGG_PENGUIN,
    EGG_ROBOT,
    EGG_MUSHROOM,
    EGG_CREATURE_COUNT
};

static uint8_t cdEggCreature = EGG_DUCK;

static void pickNextEggCreature() {
    uint8_t next = (uint8_t)random(0, EGG_CREATURE_COUNT);
    if (next == cdEggCreature) {
        next = (uint8_t)((next + 1 + random(0, EGG_CREATURE_COUNT - 1)) % EGG_CREATURE_COUNT);
    }
    cdEggCreature = next;
}

static void initExplosionSparks() {
    const float cx = (MATRIX_WIDTH - 1) * 0.5f;
    const float cy = (MATRIX_HEIGHT - 1) * 0.5f;
    uint32_t seed = (uint32_t)millis() ^ 0xA53C9E17UL;

    for (uint8_t i = 0; i < EXPLOSION_SPARK_COUNT; i++) {
        seed = seed * 1664525UL + 1013904223UL;
        float jitter = ((float)((seed >> 16) & 0xFF) / 255.0f - 0.5f) * 0.24f;
        float angle = ((float)i / (float)EXPLOSION_SPARK_COUNT) * 6.2831853f + jitter;

        seed = seed * 1664525UL + 1013904223UL;
        float speed = 6.5f + ((float)((seed >> 16) & 0xFF) / 255.0f) * 14.5f;

        seed = seed * 1664525UL + 1013904223UL;
        float decay = 0.52f + ((float)((seed >> 16) & 0xFF) / 255.0f) * 0.55f;

        cdSparks[i].x = cx;
        cdSparks[i].y = cy;
        cdSparks[i].vx = cosf(angle) * speed;
        cdSparks[i].vy = sinf(angle) * speed;
        cdSparks[i].life = 1.0f;
        cdSparks[i].decay = decay;
        cdSparks[i].hueOffset = (uint8_t)((seed >> 8) & 0x1F);
    }
    cdLastPhysicsMs = millis();
    cdSparksInitialized = true;
}

static void advanceCountdownState() {
    unsigned long now = millis();
    if (cdState == COUNTDOWN_RUNNING) {
        uint32_t elapsed = (uint32_t)(now - cdStartMs);
        if (elapsed >= cdBaseRemainingMs) {
            cdBaseRemainingMs = 0;
            cdState = COUNTDOWN_EXPLODING;
            cdExplosionStartMs = now;
            cdSparksInitialized = false;
        }
    }
    if (cdState == COUNTDOWN_EXPLODING) {
        uint32_t expElapsed = (uint32_t)(now - cdExplosionStartMs);
        if (expElapsed >= EXPLOSION_TOTAL_MS) {
            cdState = COUNTDOWN_FINISHED;
            cdFinishedStartMs = now;
            cdBaseRemainingMs = 0;
            cdSparksInitialized = false;
        }
    }
    if (cdState == COUNTDOWN_FINISHED) {
        uint32_t finElapsed = (uint32_t)(now - cdFinishedStartMs);
        if (finElapsed >= STOP_SIGN_MS) {
            // Return to default idle view while preserving cdDurationMs (the time set in UI)
            cdState = COUNTDOWN_IDLE;
            cdBaseRemainingMs = 0;
            cdSparksInitialized = false;
        }
    }
}

static uint32_t currentRemainingMs() {
    advanceCountdownState();
    if (cdState == COUNTDOWN_RUNNING) {
        uint32_t elapsed = (uint32_t)(millis() - cdStartMs);
        return (elapsed >= cdBaseRemainingMs) ? 0 : (cdBaseRemainingMs - elapsed);
    }
    if (cdState == COUNTDOWN_PAUSED) {
        return cdBaseRemainingMs;
    }
    return 0;
}

static void drawDigit7x7(uint8_t digit, int startX, int topY, const CRGB& color) {
    if (digit > 9) return;
    for (int row = 0; row < 7; row++) {
        int py = topY - row;
        if (py < 0 || py >= MATRIX_HEIGHT) continue;
        uint8_t rowBits = CD_FONT_7X7[digit][row];
        for (int col = 0; col < 7; col++) {
            if (rowBits & (1 << (6 - col))) {
                int px = startX + col;
                if (px >= 0 && px < MATRIX_WIDTH) {
                    leds[getLEDIndex((uint8_t)px, (uint8_t)py)] = color;
                }
            }
        }
    }
}

static void drawStackedQuad(uint8_t topVal, uint8_t botVal, const CRGB& topColor, const CRGB& botColor, const CRGB& dotColor) {
    const int xOff = ((int)MATRIX_WIDTH - 16) / 2;
    const int topY = MATRIX_HEIGHT - 1;

    drawDigit7x7((uint8_t)((topVal / 10) % 10), 0 + xOff, topY, topColor);
    drawDigit7x7((uint8_t)(topVal % 10),        9 + xOff, topY, topColor);

    drawDigit7x7((uint8_t)((botVal / 10) % 10), 0 + xOff, 6, botColor);
    drawDigit7x7((uint8_t)(botVal % 10),        9 + xOff, 6, botColor);

    int cx = 7 + xOff;
    int cy = MATRIX_HEIGHT / 2;
    if (cx >= 0 && cx < MATRIX_WIDTH && cy - 1 >= 0) leds[getLEDIndex((uint8_t)cx, (uint8_t)(cy - 1))] = dotColor;
    if (cx + 1 >= 0 && cx + 1 < MATRIX_WIDTH && cy - 1 >= 0) leds[getLEDIndex((uint8_t)(cx + 1), (uint8_t)(cy - 1))] = dotColor;
    if (cx >= 0 && cx < MATRIX_WIDTH && cy < MATRIX_HEIGHT) leds[getLEDIndex((uint8_t)cx, (uint8_t)cy)] = dotColor;
    if (cx + 1 >= 0 && cx + 1 < MATRIX_WIDTH && cy < MATRIX_HEIGHT) leds[getLEDIndex((uint8_t)(cx + 1), (uint8_t)cy)] = dotColor;
}

// Render a single zoomed full-screen digit (0..9) centered on the matrix
static void drawZoomedSingleDigit(uint8_t digit, float scale, const CRGB& color) {
    if (digit > 9 || scale <= 0.05f) return;
    const float cx = (MATRIX_WIDTH - 1) * 0.5f;
    const float cy = (MATRIX_HEIGHT - 1) * 0.5f;
    const float invW = 7.0f / ((float)MATRIX_WIDTH * 0.88f * scale);
    const float invH = 7.0f / ((float)MATRIX_HEIGHT * 0.94f * scale);

    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        float fRow = ((cy - (float)y) * invH) + 3.5f;
        int row = (int)floorf(fRow);
        if (row < 0 || row >= 7) continue;
        uint8_t rowBits = CD_FONT_7X7[digit][row];
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            float fCol = (((float)x - cx) * invW) + 3.5f;
            int col = (int)floorf(fCol);
            if (col < 0 || col >= 7) continue;
            if (rowBits & (1 << (6 - col))) {
                leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = color;
            }
        }
    }
}

// Render zoomed full-screen "10" (15x7 composite: '1' [cols 0..6] + 1px gap [col 7] + '0' [cols 8..14])
static void drawZoomedTen(float scale, const CRGB& color) {
    if (scale <= 0.05f) return;
    const float cx = (MATRIX_WIDTH - 1) * 0.5f;
    const float cy = (MATRIX_HEIGHT - 1) * 0.5f;
    const float invW = 15.0f / ((float)MATRIX_WIDTH * 0.98f * scale);
    const float invH = 7.0f / ((float)MATRIX_HEIGHT * 0.82f * scale);

    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        float fRow = ((cy - (float)y) * invH) + 3.5f;
        int row = (int)floorf(fRow);
        if (row < 0 || row >= 7) continue;
        uint8_t bits1 = CD_FONT_7X7[1][row];
        uint8_t bits0 = CD_FONT_7X7[0][row];
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            float fCol = (((float)x - cx) * invW) + 7.5f;
            int col = (int)floorf(fCol);
            if (col < 0 || col >= 15) continue;
            bool lit = false;
            if (col < 7) {
                lit = (bits1 & (1 << (6 - col))) != 0;
            } else if (col >= 8) {
                lit = (bits0 & (1 << (6 - (col - 8)))) != 0;
            }
            if (lit) {
                leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = color;
            }
        }
    }
}

static CRGB computeRedShiftColor(float redness) {
    if (redness < 0.0f) redness = 0.0f;
    if (redness > 1.0f) redness = 1.0f;
    if (LEDManager::getCountdownUseHue()) {
        CRGB base = CHSV(LEDManager::getCountdownFastLEDHue(), 235, 255);
        // Smoothly shift from the user's custom hue into pure red as timer reaches 0
        float curve = redness * (1.4f - 0.4f * redness);
        if (curve > 1.0f) curve = 1.0f;
        uint8_t mix = (uint8_t)(curve * 255.0f);
        return blend(base, CRGB(255, 0, 0), mix);
    }
    float inv = 1.0f - redness;
    float inv2 = inv * inv;
    uint8_t r = 255;
    uint8_t g = (uint8_t)(inv2 * 185.0f);
    uint8_t b = (uint8_t)(inv2 * inv * 145.0f);
    return CRGB(r, g, b);
}

static void drawFinalZoomSeconds(uint32_t remMs, uint32_t windowMs, bool paused) {
    uint32_t maxSec = windowMs / 1000UL;
    uint32_t displaySec = (remMs + 999UL) / 1000UL;
    if (displaySec > maxSec) displaySec = maxSec;

    float redness = (float)(windowMs - remMs) / (float)windowMs;
    if (redness < 0.0f) redness = 0.0f;
    if (redness > 1.0f) redness = 1.0f;
    // For the 5-second hourglass window, start already warm-red so it feels urgent immediately
    if (windowMs <= FINAL_ZOOM_HOURGLASS_MS) {
        redness = 0.45f + 0.55f * redness;
    }

    // Subtle rising crimson background aura as timer approaches 0
    uint32_t modMs = remMs % 1000UL;
    float secT = (modMs == 0) ? 0.0f : (float)(1000UL - modMs) / 1000.0f;
    float invT = 1.0f - secT;
    float easeOut = 1.0f - invT * invT * invT;

    uint8_t bgRed = (uint8_t)(redness * redness * (22.0f + 34.0f * (1.0f - secT)));
    if (paused) {
        bgRed = (uint8_t)(bgRed >> 1);
    }
    if (bgRed > 0) {
        fill_solid(leds, NUM_LEDS, CRGB(bgRed, 0, 0));
    }

    CRGB digitColor = computeRedShiftColor(redness);
    if (paused) {
        uint8_t pulse = beatsin8(32, 130, 255);
        digitColor.nscale8(pulse);
    }

    // Zoom-in smoothly each second from small/medium up to full-screen
    float scale = 0.54f + 0.54f * easeOut;
    if (displaySec >= 10UL) {
        drawZoomedTen(scale, digitColor);
    } else {
        drawZoomedSingleDigit((uint8_t)displaySec, scale, digitColor);
    }
}

static void drawExplosion(uint32_t expElapsedMs) {
    const float cx = (MATRIX_WIDTH - 1) * 0.5f;
    const float cy = (MATRIX_HEIGHT - 1) * 0.5f;

    // Phase 0: Brief fully-red full-screen "0" zooming in right at detonation
    if (expElapsedMs < ZERO_FLASH_MS) {
        float t = (float)expElapsedMs / (float)ZERO_FLASH_MS;
        uint8_t bgRed = (uint8_t)(55.0f + t * 140.0f);
        fill_solid(leds, NUM_LEDS, CRGB(bgRed, 0, 0));
        float scale = 0.78f + 0.42f * t;
        drawZoomedSingleDigit(0, scale, CRGB(255, (uint8_t)(t * 40.0f), 0));
        return;
    }

    if (!cdSparksInitialized) {
        initExplosionSparks();
    }

    unsigned long now = millis();
    float dt = (float)(now - cdLastPhysicsMs) * 0.001f;
    if (dt > 0.06f) dt = 0.06f;
    cdLastPhysicsMs = now;

    uint32_t burstMs = expElapsedMs - ZERO_FLASH_MS;
    float bt = (float)burstMs / (float)EXPLOSION_BURST_MS;
    if (bt > 1.0f) bt = 1.0f;

    // 1. Initial blinding flash + expanding fiery shockwave ring (squared-distance, no sqrtf)
    float maxRadius = (float)((MATRIX_WIDTH > MATRIX_HEIGHT) ? MATRIX_WIDTH : MATRIX_HEIGHT) * 0.85f;
    float ringR = bt * maxRadius * 1.65f;
    float ringThick = 2.4f + (1.0f - bt) * 1.4f;
    float rIn = ringR - ringThick;
    if (rIn < 0.0f) rIn = 0.0f;
    float rOut = ringR + ringThick;
    float rInSq = rIn * rIn;
    float rOutSq = rOut * rOut;
    float ringFade = (bt < 0.68f) ? (1.0f - bt / 0.68f) : 0.0f;

    float flashFade = (bt < 0.22f) ? (1.0f - bt / 0.22f) : 0.0f;
    float coreRadiusSq = (2.5f + bt * 14.0f) * (2.5f + bt * 14.0f);

    if (flashFade > 0.0f || ringFade > 0.0f) {
        for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
            float dy = (float)y - cy;
            float dySq = dy * dy;
            for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
                float dx = (float)x - cx;
                float dSq = dx * dx + dySq;
                CRGB col = CRGB::Black;

                if (flashFade > 0.0f && dSq <= coreRadiusSq) {
                    float f = flashFade * (1.0f - dSq / coreRadiusSq);
                    uint8_t r = (uint8_t)(f * 255.0f);
                    uint8_t g = (uint8_t)(f * f * 245.0f);
                    uint8_t b = (uint8_t)(f * f * f * 210.0f);
                    col += CRGB(r, g, b);
                }

                if (ringFade > 0.0f && dSq >= rInSq && dSq <= rOutSq) {
                    float midSq = ringR * ringR;
                    float span = (rOutSq - rInSq) * 0.5f + 0.01f;
                    float distFromMid = fabsf(dSq - midSq) / span;
                    if (distFromMid < 1.0f) {
                        float intensity = (1.0f - distFromMid) * ringFade;
                        uint8_t r = (uint8_t)(intensity * 255.0f);
                        uint8_t g = (uint8_t)(intensity * intensity * 165.0f);
                        uint8_t b = (uint8_t)(intensity * intensity * intensity * 40.0f);
                        col += CRGB(r, g, b);
                    }
                }

                if (col.r | col.g | col.b) {
                    leds[getLEDIndex(x, y)] = col;
                }
            }
        }
    }

    // 2. Flying sparks & embers with drag and gentle gravity
    float drag = 1.0f - 1.45f * dt;
    if (drag < 0.7f) drag = 0.7f;
    for (uint8_t i = 0; i < EXPLOSION_SPARK_COUNT; i++) {
        ExplosionSpark& s = cdSparks[i];
        if (s.life <= 0.0f) continue;

        s.x += s.vx * dt;
        s.y += s.vy * dt;
        s.vx *= drag;
        s.vy = s.vy * drag - 6.0f * dt; // Gravity pulls downward (y=0 is bottom)
        s.life -= s.decay * dt;
        if (s.life < 0.0f) s.life = 0.0f;

        int px = (int)floorf(s.x + 0.5f);
        int py = (int)floorf(s.y + 0.5f);
        if (px >= 0 && px < MATRIX_WIDTH && py >= 0 && py < MATRIX_HEIGHT && s.life > 0.02f) {
            float l = s.life;
            CRGB sparkCol;
            if (l > 0.72f) {
                // White-yellow hot core
                sparkCol = CRGB(255, 240, (uint8_t)((l - 0.72f) * 700.0f));
            } else if (l > 0.35f) {
                // Bright orange-gold
                float k = (l - 0.35f) / 0.37f;
                sparkCol = CRGB(255, (uint8_t)(75.0f + k * 155.0f), 0);
            } else {
                // Deep crimson ember fading out
                float k = l / 0.35f;
                sparkCol = CRGB((uint8_t)(k * 235.0f), (uint8_t)(k * k * 40.0f), 0);
            }
            leds[getLEDIndex((uint8_t)px, (uint8_t)py)] += sparkCol;
        }
    }
}

// Cinematic 2x2 supersampled antialiased hourglass with flowing sand (y = 0 is bottom).
// Top and bottom caps are out of frame so the glass bulbs fill the entire matrix height.
static void drawHourglass(float progress, bool running, bool paused) {
    progress = constrain(progress, 0.0f, 1.0f);

    const float cx = ((float)MATRIX_WIDTH - 1.0f) * 0.5f;
    const float cy = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;
    const float halfH = (float)MATRIX_HEIGHT * 0.52f; // Slightly beyond top/bottom edges
    const float invHalfH = 1.0f / max(1.0f, halfH);
    const float maxW = (float)MATRIX_WIDTH * 0.44f;

    const bool useCustomHue = LEDManager::getCountdownUseHue();
    const uint8_t customHue = LEDManager::getCountdownFastLEDHue();

    // Sand palette (warm golden amber in Full Color, or custom hue)
    CRGB sandBright = useCustomHue ? CRGB(CHSV(customHue, 210, 255)) : CRGB(255, 205, 72);
    CRGB sandMid    = useCustomHue ? CRGB(CHSV(customHue, 240, 205)) : CRGB(232, 152, 34);
    CRGB sandDark   = useCustomHue ? CRGB(CHSV(customHue, 250, 145)) : CRGB(175, 96, 18);

    // Animated falling grain phase (zero sinf per pixel)
    const float flowTime = (float)(millis() % 100000UL) * 0.001f;
    const float grainScroll = flowTime * 11.5f;

    const float remFrac = 1.0f - progress;
    const float topFill = (remFrac > 0.004f) ? (0.04f + 0.96f * remFrac) : -0.1f;
    const float moundPeak = (progress > 0.004f) ? (-1.0f + 0.98f * progress) : -1.2f;

    uint8_t pauseScale = paused ? beatsin8(32, 130, 255) : 255;

    static const float SUB_OFF[4][2] = {
        { -0.25f, -0.25f },
        {  0.25f, -0.25f },
        { -0.25f,  0.25f },
        {  0.25f,  0.25f }
    };

    for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
        for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
            uint16_t sumR = 0, sumG = 0, sumB = 0;

            for (int s = 0; s < 4; s++) {
                float sx = (float)x + SUB_OFF[s][0];
                float sy = (float)y + SUB_OFF[s][1];
                float dx = sx - cx;
                float adx = fabsf(dx);
                CRGB sc = CRGB::Black;

                float ny = (sy - cy) * invHalfH; // -1 (bottom) .. +1 (top)
                float a = constrain(fabsf(ny), 0.0f, 1.0f);
                // Smooth cubic S-curve bulb profile (zero trig/sqrt)
                float curve = a * a * (3.0f - 2.0f * a);
                float innerW = 0.55f + (maxW - 0.55f) * curve;
                float outerW = innerW + 0.92f;

                if (adx <= outerW) {
                    if (adx >= innerW) {
                        // Antialiased crystal glass wall with left-side specular sheen
                        if (dx < 0.0f) {
                            sc = CRGB(140, 200, 240);
                        } else {
                            sc = CRGB(72, 112, 152);
                        }
                    } else {
                        // Subtle dark glass chamber interior
                        sc = CRGB(5, 9, 16);

                        if (ny > 0.0f) {
                            // Upper chamber sand with subtle draining funnel dip
                            float dip = (running && remFrac > 0.04f)
                                ? max(0.0f, 0.14f - adx * 0.050f)
                                : 0.0f;
                            if (ny <= topFill - dip) {
                                float surfaceDist = (topFill - dip) - ny;
                                if (surfaceDist < 0.14f) {
                                    sc = sandBright;
                                } else {
                                    sc = (dx < 0.0f) ? sandMid : sandDark;
                                }
                            }
                        } else {
                            // Lower chamber conical sand mound
                            float moundY = moundPeak - adx * 0.075f;
                            if (ny <= moundY) {
                                float surfaceDist = moundY - ny;
                                if (surfaceDist < 0.16f) {
                                    sc = sandBright;
                                } else {
                                    sc = (dx < 0.0f) ? sandMid : sandDark;
                                }
                            } else if (running && remFrac > 0.004f && adx <= 0.44f) {
                                // Animated falling sand trickle stream
                                float g = sy + grainScroll;
                                float frac = g - floorf(g);
                                sc = (frac < 0.52f) ? sandBright : sandMid;
                            }
                        }
                    }
                }

                sumR += sc.r;
                sumG += sc.g;
                sumB += sc.b;
            }

            CRGB out((uint8_t)(sumR >> 2), (uint8_t)(sumG >> 2), (uint8_t)(sumB >> 2));
            if (paused) {
                out.nscale8(pauseScale);
            }
            leds[getLEDIndex(x, y)] = out;
        }
    }
}

static inline bool sampleEye(float u, float v, float ex, float ey, float r2, CRGB& outCol) {
    float du = u - ex;
    float dv = v - ey;
    float d2 = du * du + dv * dv;
    if (d2 <= r2) {
        outCol = (du < 0.0f && dv > 0.0f && d2 < r2 * 0.28f) ? CRGB(255, 255, 255) : CRGB(12, 16, 28);
        return true;
    }
    return false;
}

static inline CRGB creatureCrackGlow(uint8_t creature, float crackAmt, bool useCustomHue, uint8_t customHue) {
    uint8_t bri = (uint8_t)(125.0f + crackAmt * 130.0f);
    if (useCustomHue) return CHSV(customHue, 220, bri);
    switch (creature) {
        case EGG_DINO:     return CRGB((uint8_t)(bri * 0.35f), bri, (uint8_t)(bri * 0.30f));
        case EGG_OCTOPUS:  return CRGB(bri, (uint8_t)(bri * 0.25f), (uint8_t)(bri * 0.85f));
        case EGG_ALIEN:    return CRGB((uint8_t)(bri * 0.45f), bri, (uint8_t)(bri * 0.20f));
        case EGG_GHOST:    return CRGB((uint8_t)(bri * 0.72f), (uint8_t)(bri * 0.92f), bri);
        case EGG_DRAGON:   return CRGB(bri, (uint8_t)(bri * 0.32f), (uint8_t)(bri * 0.12f));
        case EGG_SLIME:    return CRGB((uint8_t)(bri * 0.20f), bri, (uint8_t)(bri * 0.78f));
        case EGG_TURTLE:   return CRGB((uint8_t)(bri * 0.42f), (uint8_t)(bri * 0.90f), (uint8_t)(bri * 0.25f));
        case EGG_CRAB:     return CRGB(bri, (uint8_t)(bri * 0.22f), (uint8_t)(bri * 0.18f));
        case EGG_CAT:      return CRGB((uint8_t)(bri * 0.45f), bri, (uint8_t)(bri * 0.30f));
        case EGG_PENGUIN:  return CRGB((uint8_t)(bri * 0.65f), (uint8_t)(bri * 0.85f), bri);
        case EGG_ROBOT:    return CRGB((uint8_t)(bri * 0.22f), (uint8_t)(bri * 0.88f), bri);
        case EGG_MUSHROOM: return CRGB(bri, (uint8_t)(bri * 0.28f), (uint8_t)(bri * 0.24f));
        case EGG_DUCK:
        default:           return CRGB(bri, (uint8_t)(bri * 0.80f), 16);
    }
}

// Evaluate any of the 13 hatching creatures in normalized space (u, v) in [-1, 1] (y up).
// Zero trig/sqrt/pow calls inside per-pixel loops.
static inline bool sampleEggCreature(
    uint8_t creature,
    float u, float v,
    bool useCustomHue, uint8_t customHue,
    CRGB& outCol
) {
    float au = fabsf(u);

    switch (creature) {
        case EGG_DUCK: {
            // Orange beak
            if (u >= 0.44f && u <= 0.82f && v >= 0.10f && v <= 0.30f) {
                float bu = (u - 0.44f) / 0.38f;
                float bv = (v - 0.20f) / (0.10f * (1.0f - bu * 0.42f));
                if (bv * bv <= 1.0f) {
                    outCol = (v > 0.21f) ? CRGB(255, 130, 18) : CRGB(220, 78, 8);
                    return true;
                }
            }
            // Round head
            float hu = u - 0.20f, hv = v - 0.24f;
            if (hu * hu + hv * hv <= 0.1156f) {
                if (sampleEye(u, v, 0.31f, 0.31f, 0.0078f, outCol)) return true;
                float shade = constrain(0.92f - hu * 0.35f + hv * 0.35f, 0.65f, 1.0f);
                outCol = useCustomHue ? CRGB(CHSV(customHue, 225, (uint8_t)(255.0f * shade)))
                                      : CRGB((uint8_t)(255.0f * shade), (uint8_t)(222.0f * shade), (uint8_t)(24.0f * shade));
                return true;
            }
            // Plump body + upturned tail
            float bu = (u + 0.04f) * (1.0f / 0.56f), bv = (v + 0.30f) * (1.0f / 0.36f);
            bool inTail = (u >= -0.74f && u <= -0.34f && v >= -0.34f && v <= 0.02f) &&
                          (v >= (-0.22f - ((u + 0.74f) / 0.40f) * 0.14f)) &&
                          (v <= (0.01f - ((u + 0.74f) / 0.40f) * 0.08f));
            if (bu * bu + bv * bv <= 1.0f || inTail) {
                float wu = (u + 0.12f) * (1.0f / 0.30f), wv = (v + 0.30f) * (1.0f / 0.17f);
                bool inWing = (wu * wu + wv * wv <= 1.0f);
                float shade = constrain(0.88f - u * 0.22f + (v + 0.30f) * 0.45f, 0.58f, 1.0f) * (inWing ? 0.84f : 1.0f);
                outCol = useCustomHue ? CRGB(CHSV(customHue, inWing ? 250 : 225, (uint8_t)(248.0f * shade)))
                                      : CRGB((uint8_t)(255.0f * shade), (uint8_t)((inWing ? 190.0f : 218.0f) * shade), (uint8_t)(18.0f * shade));
                return true;
            }
            return false;
        }

        case EGG_DINO: {
            // Orange dorsal spikes along back-left
            if (u >= -0.44f && u <= -0.05f && v >= -0.10f && v <= 0.62f) {
                float s1u = u + 0.14f, s1v = v - 0.52f;
                float s2u = u + 0.28f, s2v = v - 0.26f;
                float s3u = u + 0.36f, s3v = v - 0.02f;
                if (s1u * s1u + s1v * s1v <= 0.011f || s2u * s2u + s2v * s2v <= 0.011f || s3u * s3u + s3v * s3v <= 0.011f) {
                    outCol = CRGB(255, 145, 25);
                    return true;
                }
            }
            // Cute dino head + snout facing right
            float hu = (u - 0.22f) * (1.0f / 0.42f), hv = (v - 0.30f) * (1.0f / 0.28f);
            // Body + upright stance + tail
            float bu = (u + 0.06f) * (1.0f / 0.38f), bv = (v + 0.20f) * (1.0f / 0.44f);
            bool inTail = (u >= -0.76f && u <= -0.28f && v >= -0.56f && v <= -0.18f) &&
                          (fabsf(v + 0.42f + (u + 0.76f) * 0.25f) <= 0.08f + (u + 0.76f) * 0.28f);
            bool inFeet = (v >= -0.70f && v <= -0.46f) && (fabsf(u + 0.16f) <= 0.12f || fabsf(u - 0.14f) <= 0.12f);
            if (hu * hu + hv * hv <= 1.0f || bu * bu + bv * bv <= 1.0f || inTail || inFeet) {
                if (sampleEye(u, v, 0.28f, 0.36f, 0.0085f, outCol)) return true;
                // Pale yellow belly patch
                bool inBelly = (u > 0.06f && u < 0.30f && v > -0.46f && v < 0.02f && (bu * bu + bv * bv <= 0.92f));
                if (inBelly) {
                    outCol = CRGB(245, 240, 145);
                    return true;
                }
                float shade = constrain(0.90f - u * 0.25f + v * 0.30f, 0.58f, 1.0f);
                outCol = useCustomHue ? CRGB(CHSV(customHue, 225, (uint8_t)(245.0f * shade)))
                                      : CRGB((uint8_t)(72.0f * shade), (uint8_t)(225.0f * shade), (uint8_t)(78.0f * shade));
                return true;
            }
            return false;
        }

        case EGG_OCTOPUS: {
            // Big dome head
            float hu = u * (1.0f / 0.52f), hv = (v - 0.14f) * (1.0f / 0.46f);
            // 4 wavy tentacles at bottom
            bool inTentacle = false;
            if (v >= -0.70f && v <= -0.14f && au <= 0.74f) {
                float wave = (v + 0.40f) * 0.35f;
                if (fabsf(au - (0.18f + wave * 0.4f)) <= 0.10f || fabsf(au - (0.54f - wave * 0.5f)) <= 0.10f) {
                    inTentacle = true;
                }
            }
            if (hu * hu + hv * hv <= 1.0f || inTentacle) {
                // Big expressive eyes
                if (sampleEye(u, v, -0.18f, 0.14f, 0.014f, outCol)) return true;
                if (sampleEye(u, v,  0.18f, 0.14f, 0.014f, outCol)) return true;
                float shade = constrain(0.90f - u * 0.25f + v * 0.32f, 0.55f, 1.0f);
                outCol = useCustomHue ? CRGB(CHSV(customHue, 225, (uint8_t)(248.0f * shade)))
                                      : CRGB((uint8_t)(228.0f * shade), (uint8_t)(58.0f * shade), (uint8_t)(235.0f * shade));
                return true;
            }
            return false;
        }

        case EGG_ALIEN: {
            // Twin glowing antennae tips
            float a1u = au - 0.24f, a1v = v - 0.66f;
            if (a1u * a1u + a1v * a1v <= 0.0085f) {
                outCol = CRGB(80, 255, 240);
                return true;
            }
            // Antenna stalks
            if (v >= 0.40f && v <= 0.66f && fabsf(au - (0.14f + (v - 0.40f) * 0.38f)) <= 0.042f) {
                outCol = CRGB(100, 225, 60);
                return true;
            }
            // Classic alien head + small body
            float hu = u * (1.0f / 0.50f), hv = (v - 0.18f) * (1.0f / 0.38f);
            float bu = u * (1.0f / 0.32f), bv = (v + 0.38f) * (1.0f / 0.32f);
            if (hu * hu + hv * hv <= 1.0f || bu * bu + bv * bv <= 1.0f) {
                // Big glossy black almond eyes
                float eu = (au - 0.20f) * (1.0f / 0.13f), ev = (v - 0.20f) * (1.0f / 0.17f);
                if (eu * eu + ev * ev <= 1.0f) {
                    outCol = (u < 0.0f && v > 0.25f && eu * eu + ev * ev < 0.25f) ? CRGB(210, 255, 255) : CRGB(10, 14, 22);
                    return true;
                }
                float shade = constrain(0.92f - u * 0.24f + v * 0.30f, 0.58f, 1.0f);
                outCol = useCustomHue ? CRGB(CHSV(customHue, 225, (uint8_t)(248.0f * shade)))
                                      : CRGB((uint8_t)(128.0f * shade), (uint8_t)(248.0f * shade), (uint8_t)(52.0f * shade));
                return true;
            }
            return false;
        }

        case EGG_GHOST: {
            // Rounded top dome + floating wavy skirt
            float hu = u * (1.0f / 0.54f), hv = (v - 0.12f) * (1.0f / 0.54f);
            bool inDome = (v >= 0.12f && (hu * hu + hv * hv <= 1.0f));
            bool inBody = false;
            if (v < 0.12f && au <= 0.54f) {
                // Scalloped 3-lobe ghost bottom (zero sinf)
                float z = (u + 0.54f) * (3.0f / 1.08f);
                float f = z - floorf(z);
                float lobe = (f < 0.5f) ? (f * 2.0f) : (2.0f - f * 2.0f);
                float botY = -0.62f + lobe * 0.16f;
                if (v >= botY) inBody = true;
            }
            if (inDome || inBody) {
                if (sampleEye(u, v, -0.18f, 0.16f, 0.015f, outCol)) return true;
                if (sampleEye(u, v,  0.18f, 0.16f, 0.015f, outCol)) return true;
                float shade = constrain(0.94f - u * 0.18f + v * 0.22f, 0.68f, 1.0f);
                outCol = useCustomHue ? CRGB(CHSV(customHue, 90, (uint8_t)(255.0f * shade)))
                                      : CRGB((uint8_t)(222.0f * shade), (uint8_t)(244.0f * shade), (uint8_t)(255.0f * shade));
                return true;
            }
            return false;
        }

        case EGG_DRAGON: {
            // Golden horns on top of head
            if (v >= 0.44f && v <= 0.72f && fabsf(au - (0.18f + (v - 0.44f) * 0.35f)) <= 0.065f) {
                outCol = CRGB(255, 205, 50);
                return true;
            }
            // Little wings on left and right
            if (au >= 0.32f && au <= 0.78f && v >= -0.22f && v <= 0.26f) {
                float wt = (au - 0.32f) / 0.46f;
                if (v <= 0.24f - wt * 0.16f && v >= -0.22f + wt * 0.24f) {
                    outCol = CRGB(255, 130, 28);
                    return true;
                }
            }
            // Head + body
            float hu = u * (1.0f / 0.38f), hv = (v - 0.24f) * (1.0f / 0.32f);
            float bu = u * (1.0f / 0.40f), bv = (v + 0.28f) * (1.0f / 0.40f);
            if (hu * hu + hv * hv <= 1.0f || bu * bu + bv * bv <= 1.0f) {
                // Glowing amber-yellow dragon eyes
                float e1 = (au - 0.15f) * (au - 0.15f) + (v - 0.26f) * (v - 0.26f);
                if (e1 <= 0.0095f) {
                    outCol = (e1 <= 0.0025f) ? CRGB(20, 10, 10) : CRGB(255, 235, 60);
                    return true;
                }
                // Warm gold belly
                if (au < 0.22f && v < -0.02f && v > -0.58f) {
                    outCol = CRGB(255, 198, 68);
                    return true;
                }
                float shade = constrain(0.92f - u * 0.24f + v * 0.28f, 0.56f, 1.0f);
                outCol = useCustomHue ? CRGB(CHSV(customHue, 235, (uint8_t)(248.0f * shade)))
                                      : CRGB((uint8_t)(240.0f * shade), (uint8_t)(38.0f * shade), (uint8_t)(42.0f * shade));
                return true;
            }
            return false;
        }

        case EGG_SLIME: {
            // Squishy domed translucent jelly blob
            float sv = (v + 0.62f) / 1.18f;
            if (sv >= 0.0f && sv <= 1.0f) {
                float halfW = 0.68f * (1.0f - sv * sv * 0.85f);
                if (au <= halfW) {
                    if (sampleEye(u, v, -0.20f, -0.04f, 0.012f, outCol)) return true;
                    if (sampleEye(u, v,  0.20f, -0.04f, 0.012f, outCol)) return true;
                    // Glossy jelly highlight upper-left
                    float gu = u + 0.22f, gv = v - 0.26f;
                    if (gu * gu + gv * gv <= 0.016f) {
                        outCol = CRGB(210, 255, 250);
                        return true;
                    }
                    float shade = constrain(0.92f - u * 0.22f + v * 0.28f, 0.58f, 1.0f);
                    outCol = useCustomHue ? CRGB(CHSV(customHue, 210, (uint8_t)(250.0f * shade)))
                                          : CRGB((uint8_t)(32.0f * shade), (uint8_t)(238.0f * shade), (uint8_t)(190.0f * shade));
                    return true;
                }
            }
            return false;
        }

        case EGG_TURTLE: {
            // Domed shell centered slightly left
            float su = (u + 0.10f) * (1.0f / 0.52f), sv = (v + 0.34f) * (1.0f / 0.56f);
            if (v >= -0.36f && (su * su + sv * sv <= 1.0f)) {
                // Hex/checkered shell shading
                bool pattern = (fabsf(u + 0.10f) < 0.20f && v > -0.14f && v < 0.14f);
                float shade = constrain(0.92f - u * 0.25f + v * 0.35f, 0.55f, 1.0f);
                outCol = pattern
                    ? CRGB((uint8_t)(195.0f * shade), (uint8_t)(145.0f * shade), (uint8_t)(52.0f * shade))
                    : CRGB((uint8_t)(95.0f * shade), (uint8_t)(148.0f * shade), (uint8_t)(46.0f * shade));
                return true;
            }
            // Cute green head poking right + little flippers
            float hu = u - 0.50f, hv = v + 0.06f;
            bool inFlippers = (v >= -0.58f && v <= -0.34f) && (fabsf(u + 0.36f) <= 0.14f || fabsf(u - 0.14f) <= 0.14f);
            if (hu * hu + hv * hv <= 0.062f || inFlippers) {
                if (sampleEye(u, v, 0.58f, 0.00f, 0.0068f, outCol)) return true;
                float shade = constrain(0.92f + v * 0.30f, 0.62f, 1.0f);
                outCol = useCustomHue ? CRGB(CHSV(customHue, 220, (uint8_t)(245.0f * shade)))
                                      : CRGB((uint8_t)(82.0f * shade), (uint8_t)(235.0f * shade), (uint8_t)(88.0f * shade));
                return true;
            }
            return false;
        }

        case EGG_CRAB: {
            // Raised snapping claws on left & right
            float cu = au - 0.54f, cv = v - 0.24f;
            bool inClaw = (cu * cu + cv * cv <= 0.048f) && !(au > 0.50f && v > 0.24f && fabsf(au - 0.54f) < 0.07f);
            bool inArm  = (v >= -0.14f && v <= 0.12f && fabsf(au - (0.42f + (v + 0.14f) * 0.45f)) <= 0.065f);
            // Eye stalks on top
            bool inStalk = (v >= 0.08f && v <= 0.32f && fabsf(au - 0.20f) <= 0.045f);
            // Wide oval crab body + little legs
            float bu = u * (1.0f / 0.54f), bv = (v + 0.20f) * (1.0f / 0.32f);
            bool inLegs = (v >= -0.62f && v <= -0.36f) && (fabsf(au - 0.24f) <= 0.07f || fabsf(au - 0.48f) <= 0.07f);
            if (sampleEye(u, v, -0.20f, 0.34f, 0.0095f, outCol)) return true;
            if (sampleEye(u, v,  0.20f, 0.34f, 0.0095f, outCol)) return true;
            if (bu * bu + bv * bv <= 1.0f || inClaw || inArm || inStalk || inLegs) {
                float shade = constrain(0.92f - u * 0.20f + v * 0.32f, 0.58f, 1.0f);
                outCol = useCustomHue ? CRGB(CHSV(customHue, 240, (uint8_t)(250.0f * shade)))
                                      : CRGB((uint8_t)(250.0f * shade), (uint8_t)(48.0f * shade), (uint8_t)(32.0f * shade));
                return true;
            }
            return false;
        }

        case EGG_CAT: {
            // Pointed cat ears
            bool inEar = false;
            bool inInnerEar = false;
            if (v >= 0.34f && v <= 0.72f && au >= 0.10f && au <= 0.46f) {
                float t = (v - 0.34f) / 0.38f;
                float dist = fabsf(au - 0.28f);
                if (dist <= (1.0f - t) * 0.18f) {
                    inEar = true;
                    if (dist <= (1.0f - t) * 0.08f && v < 0.60f) inInnerEar = true;
                }
            }
            // Head + seated body
            float hu = u * (1.0f / 0.44f), hv = (v - 0.18f) * (1.0f / 0.36f);
            float bu = u * (1.0f / 0.38f), bv = (v + 0.34f) * (1.0f / 0.36f);
            if (inEar || hu * hu + hv * hv <= 1.0f || bu * bu + bv * bv <= 1.0f) {
                if (inInnerEar) {
                    outCol = CRGB(235, 110, 150);
                    return true;
                }
                // Bright glowing emerald cat eyes
                float e2 = (au - 0.17f) * (au - 0.17f) + (v - 0.20f) * (v - 0.20f);
                if (e2 <= 0.011f) {
                    outCol = (fabsf(au - 0.17f) < 0.028f) ? CRGB(10, 14, 12) : CRGB(90, 255, 85);
                    return true;
                }
                // Tiny pink nose
                if (au <= 0.06f && fabsf(v - 0.06f) <= 0.045f) {
                    outCol = CRGB(255, 125, 165);
                    return true;
                }
                // Sleek dark midnight-charcoal fur (visible against dark blue backdrop)
                float shade = constrain(0.95f - u * 0.22f + v * 0.30f, 0.55f, 1.0f);
                outCol = CRGB((uint8_t)(48.0f * shade), (uint8_t)(48.0f * shade), (uint8_t)(64.0f * shade));
                return true;
            }
            return false;
        }

        case EGG_PENGUIN: {
            // Little orange feet at bottom
            if (v >= -0.72f && v <= -0.54f && fabsf(au - 0.20f) <= 0.13f) {
                outCol = CRGB(255, 130, 18);
                return true;
            }
            // Tuxedo penguin silhouette
            float bu = u * (1.0f / 0.48f), bv = (v + 0.06f) * (1.0f / 0.62f);
            if (bu * bu + bv * bv <= 1.0f) {
                // Orange beak in center
                if (au <= 0.12f && v >= 0.08f && v <= 0.22f && au <= (v - 0.06f) * 0.85f) {
                    outCol = CRGB(255, 140, 20);
                    return true;
                }
                if (sampleEye(u, v, -0.17f, 0.28f, 0.0085f, outCol)) return true;
                if (sampleEye(u, v,  0.17f, 0.28f, 0.0085f, outCol)) return true;
                // Crisp bright white belly & lower face
                float wu = u * (1.0f / 0.32f), wv = (v + 0.18f) * (1.0f / 0.42f);
                if (wu * wu + wv * wv <= 1.0f) {
                    outCol = CRGB(242, 246, 255);
                    return true;
                }
                // Deep charcoal-navy tuxedo plumage
                float shade = constrain(0.92f - u * 0.20f + v * 0.25f, 0.58f, 1.0f);
                outCol = CRGB((uint8_t)(38.0f * shade), (uint8_t)(46.0f * shade), (uint8_t)(72.0f * shade));
                return true;
            }
            return false;
        }

        case EGG_ROBOT: {
            // Glowing red antenna bulb + stalk
            if (u * u + (v - 0.68f) * (v - 0.68f) <= 0.009f) {
                outCol = CRGB(255, 45, 55);
                return true;
            }
            if (au <= 0.04f && v >= 0.46f && v <= 0.66f) {
                outCol = CRGB(155, 175, 195);
                return true;
            }
            // Boxy robot head (v in 0.04..0.48) + torso (v in -0.58..-0.02) + arms
            bool inHead  = (au <= 0.42f && v >= 0.04f && v <= 0.48f);
            bool inTorso = (au <= 0.36f && v >= -0.58f && v <= -0.02f);
            bool inArms  = (au >= 0.36f && au <= 0.56f && v >= -0.44f && v <= -0.10f);
            if (inHead || inTorso || inArms) {
                // Dark visor with glowing electric-cyan eyes
                if (au <= 0.30f && v >= 0.18f && v <= 0.36f) {
                    if (fabsf(au - 0.14f) <= 0.075f && fabsf(v - 0.27f) <= 0.055f) {
                        outCol = useCustomHue ? CRGB(CHSV(customHue, 220, 255)) : CRGB(40, 245, 255);
                    } else {
                        outCol = CRGB(14, 22, 36);
                    }
                    return true;
                }
                // Glowing chest core light
                if (au <= 0.12f && fabsf(v + 0.28f) <= 0.10f) {
                    outCol = useCustomHue ? CRGB(CHSV(customHue, 240, 255)) : CRGB(255, 195, 40);
                    return true;
                }
                float shade = constrain(0.92f - u * 0.24f + v * 0.22f, 0.58f, 1.0f);
                outCol = CRGB((uint8_t)(165.0f * shade), (uint8_t)(185.0f * shade), (uint8_t)(210.0f * shade));
                return true;
            }
            return false;
        }

        case EGG_MUSHROOM: {
            // Iconic wide red toadstool cap with white spots (v >= 0.04)
            float cu = u * (1.0f / 0.66f), cv = (v - 0.04f) * (1.0f / 0.58f);
            if (v >= 0.04f && (cu * cu + cv * cv <= 1.0f)) {
                float d1 = u * u + (v - 0.42f) * (v - 0.42f);
                float d2 = (u + 0.36f) * (u + 0.36f) + (v - 0.20f) * (v - 0.20f);
                float d3 = (u - 0.36f) * (u - 0.36f) + (v - 0.22f) * (v - 0.22f);
                if (d1 <= 0.015f || d2 <= 0.014f || d3 <= 0.014f) {
                    outCol = CRGB(250, 248, 242);
                    return true;
                }
                float shade = constrain(0.92f - u * 0.24f + v * 0.30f, 0.58f, 1.0f);
                outCol = useCustomHue ? CRGB(CHSV(customHue, 240, (uint8_t)(248.0f * shade)))
                                      : CRGB((uint8_t)(242.0f * shade), (uint8_t)(34.0f * shade), (uint8_t)(38.0f * shade));
                return true;
            }
            // Plump cream stem with cute dark eyes
            float su = u * (1.0f / 0.34f), sv = (v + 0.28f) * (1.0f / 0.40f);
            if (su * su + sv * sv <= 1.0f) {
                if (sampleEye(u, v, -0.12f, -0.16f, 0.0085f, outCol)) return true;
                if (sampleEye(u, v,  0.12f, -0.16f, 0.0085f, outCol)) return true;
                float shade = constrain(0.94f - u * 0.20f, 0.68f, 1.0f);
                outCol = CRGB((uint8_t)(248.0f * shade), (uint8_t)(234.0f * shade), (uint8_t)(205.0f * shade));
                return true;
            }
            return false;
        }

        default:
            return false;
    }
}

static inline float eggCrackLine(float u) {
    // Pure linear zigzag (zero sinf)
    float z = (u + 0.5f) * 2.8f;
    float frac = z - floorf(z);
    float tri = (frac < 0.5f) ? (frac * 2.0f) : (2.0f - frac * 2.0f);
    return -0.06f + (tri - 0.5f) * 0.22f;
}

static inline bool isInsideEgg(float u, float v) {
    float ev = (v + 0.08f) * (1.0f / 0.76f);
    if (ev < -1.0f || ev > 1.0f) return false;
    float halfW = 0.62f * (1.0f - 0.20f * ev);
    if (halfW <= 0.05f) return false;
    float eu = u / halfW;
    return (eu * eu + ev * ev) <= 1.0f;
}

// Cinematic 2x2 supersampled egg slowly hatching into a random surprise creature (y = 0 is bottom)
static void drawHatchingEgg(float progress, bool running, bool paused) {
    progress = constrain(progress, 0.0f, 1.0f);

    const float cx = ((float)MATRIX_WIDTH - 1.0f) * 0.5f;
    const float cy = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;
    const float minDim = (float)min((int)MATRIX_WIDTH, (int)MATRIX_HEIGHT);
    const float invHalf = 2.0f / max(1.0f, minDim);

    const bool useCustomHue = LEDManager::getCountdownUseHue();
    const uint8_t customHue = LEDManager::getCountdownFastLEDHue();

    // Precompute wobble & bob once per frame (zero trig in per-pixel loop!)
    const float tSec = (float)(millis() % 100000UL) * 0.001f;
    float wobbleAng = 0.0f;
    float creatureBobY = 0.0f;

    if (running) {
        if (progress < 0.62f) {
            float pulse = max(0.0f, sinf(tSec * 2.1f));
            float amp = 0.05f + progress * 0.22f;
            wobbleAng = sinf(tSec * 14.0f) * pulse * pulse * amp;
        } else if (progress >= 0.86f) {
            creatureBobY = sinf(tSec * 5.2f) * 0.055f;
        }
    }

    const float cosW = cosf(-wobbleAng);
    const float sinW = sinf(-wobbleAng);

    // Hatch stage parameters
    const float crackAmt = constrain((progress - 0.22f) / 0.40f, 0.0f, 1.0f);
    const float openT    = constrain((progress - 0.62f) / 0.24f, 0.0f, 1.0f);
    const float splitT   = constrain((progress - 0.86f) / 0.14f, 0.0f, 1.0f);

    const float topShellOffY  = openT * openT * 1.15f;
    const float topShellOffX  = -openT * 0.48f;
    const float botSplitX     = splitT * splitT * 0.95f;
    const float botDropY      = -splitT * 0.25f;
    const float creatureRiseY = (progress < 0.62f) ? -0.22f : (-0.18f * (1.0f - openT) + creatureBobY);
    const CRGB crackGlowCol   = creatureCrackGlow(cdEggCreature, crackAmt, useCustomHue, customHue);

    uint8_t pauseScale = paused ? beatsin8(32, 130, 255) : 255;

    static const float SUB_OFF[4][2] = {
        { -0.25f, -0.25f },
        {  0.25f, -0.25f },
        { -0.25f,  0.25f },
        {  0.25f,  0.25f }
    };

    for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
        for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
            uint16_t sumR = 0, sumG = 0, sumB = 0;

            for (int s = 0; s < 4; s++) {
                float u0 = (((float)x + SUB_OFF[s][0]) - cx) * invHalf;
                float v0 = (((float)y + SUB_OFF[s][1]) - cy) * invHalf;

                // Soft cozy dark-blue backdrop with warm nest floor at bottom
                CRGB sc = (v0 < -0.78f) ? CRGB(26, 18, 12) : CRGB(5, 8, 18);

                // 1. Surprise creature layer (visible once shell starts opening or standing alone)
                if (progress >= 0.60f) {
                    CRGB creatureCol;
                    if (sampleEggCreature(cdEggCreature, u0, v0 - creatureRiseY, useCustomHue, customHue, creatureCol)) {
                        sc = creatureCol;
                    }
                }

                // 2. Eggshell layer (whole/cracking -> top popping off -> bottom splitting away)
                if (splitT < 0.99f) {
                    float pu = u0;
                    float pv = v0 + 0.75f;
                    float ru = pu * cosW - pv * sinW;
                    float rv = pu * sinW + pv * cosW - 0.75f;

                    bool drawBottomShell = false;
                    bool drawTopShell = false;
                    float shellU = ru, shellV = rv;

                    if (openT <= 0.001f) {
                        if (isInsideEgg(ru, rv)) {
                            float cyCrack = eggCrackLine(ru);
                            bool onMainCrack = (crackAmt > 0.01f) &&
                                               (fabsf(ru) <= crackAmt * 0.68f) &&
                                               (fabsf(rv - cyCrack) <= (0.032f + crackAmt * 0.036f));
                            bool onBranchCrack = (crackAmt > 0.45f) &&
                                                 (rv > cyCrack) && (rv < cyCrack + (crackAmt - 0.45f) * 0.72f) &&
                                                 (fabsf(ru - 0.14f - (rv - cyCrack) * 0.45f) <= 0.035f);
                            if (onMainCrack || onBranchCrack) {
                                sc = crackGlowCol;
                            } else {
                                drawBottomShell = true;
                            }
                        }
                    } else {
                        if (openT < 0.96f) {
                            float tu = u0 - topShellOffX;
                            float tv = v0 - topShellOffY;
                            if (isInsideEgg(tu, tv) && tv >= eggCrackLine(tu)) {
                                drawTopShell = true;
                                shellU = tu;
                                shellV = tv;
                            }
                        }
                        if (splitT <= 0.001f) {
                            if (isInsideEgg(ru, rv) && rv < eggCrackLine(ru)) {
                                drawBottomShell = true;
                                shellU = ru;
                                shellV = rv;
                            }
                        } else {
                            float lu = u0 + botSplitX;
                            float lv = v0 - botDropY;
                            float rru = u0 - botSplitX;
                            if (lu <= 0.0f && isInsideEgg(lu, lv) && lv < eggCrackLine(lu)) {
                                drawBottomShell = true;
                                shellU = lu;
                                shellV = lv;
                            } else if (rru > 0.0f && isInsideEgg(rru, lv) && lv < eggCrackLine(rru)) {
                                drawBottomShell = true;
                                shellU = rru;
                                shellV = lv;
                            }
                        }
                    }

                    if (drawBottomShell || drawTopShell) {
                        float eshade = constrain(0.88f - shellU * 0.28f + shellV * 0.24f, 0.58f, 1.0f);
                        sc = CRGB(
                            (uint8_t)(248.0f * eshade),
                            (uint8_t)(238.0f * eshade),
                            (uint8_t)(216.0f * eshade)
                        );
                    }
                }

                sumR += sc.r;
                sumG += sc.g;
                sumB += sc.b;
            }

            CRGB out((uint8_t)(sumR >> 2), (uint8_t)(sumG >> 2), (uint8_t)(sumB >> 2));
            if (paused) {
                out.nscale8(pauseScale);
            }
            leds[getLEDIndex(x, y)] = out;
        }
    }
}

// Antialiased octagonal red STOP sign displayed after countdown explosion finishes
static void drawStopSign() {
    const float cx = ((float)MATRIX_WIDTH - 1.0f) * 0.5f;
    const float cy = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;
    const float minDim = (float)min((int)MATRIX_WIDTH, (int)MATRIX_HEIGHT);
    const float outerR = minDim * 0.47f;
    const float innerR = outerR - 1.15f;
    const float barHalfW = innerR * 0.62f;
    const float barHalfH = max(0.85f, innerR * 0.19f);

    // Gentle breathing pulse so the finished state feels alive
    uint8_t pulse = beatsin8(26, 200, 255);

    static const float SUB_OFF[4][2] = {
        { -0.25f, -0.25f },
        {  0.25f, -0.25f },
        { -0.25f,  0.25f },
        {  0.25f,  0.25f }
    };

    for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
        for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
            uint16_t sumR = 0, sumG = 0, sumB = 0;

            for (int s = 0; s < 4; s++) {
                float dx = ((float)x + SUB_OFF[s][0]) - cx;
                float dy = ((float)y + SUB_OFF[s][1]) - cy;
                float adx = fabsf(dx);
                float ady = fabsf(dy);

                // Exact regular octagon SDF (zero trig/sqrt)
                float octD = max(max(adx, ady), (adx + ady) * 0.70710678f);
                CRGB sc = CRGB::Black;

                if (octD <= outerR) {
                    if (octD >= innerR) {
                        // Crisp white octagonal border
                        sc = CRGB(245, 248, 255);
                    } else if (adx <= barHalfW && ady <= barHalfH) {
                        // Bold white center STOP bar
                        sc = CRGB(255, 255, 255);
                    } else {
                        // Rich crimson red sign face with subtle upper-left sheen
                        float sheen = constrain(0.92f + (-dx + dy) * 0.025f, 0.78f, 1.0f);
                        sc = CRGB((uint8_t)(240.0f * sheen), 10, 14);
                    }
                }

                sumR += sc.r;
                sumG += sc.g;
                sumB += sc.b;
            }

            CRGB out((uint8_t)(sumR >> 2), (uint8_t)(sumG >> 2), (uint8_t)(sumB >> 2));
            out.nscale8(pulse);
            leds[getLEDIndex(x, y)] = out;
        }
    }
}

} // namespace

namespace LEDManager {

CountdownState getCountdownState() {
    advanceCountdownState();
    return cdState;
}

const char* getCountdownStateName() {
    switch (getCountdownState()) {
        case COUNTDOWN_RUNNING:   return "running";
        case COUNTDOWN_PAUSED:    return "paused";
        case COUNTDOWN_EXPLODING: return "exploding";
        case COUNTDOWN_FINISHED:  return "finished";
        case COUNTDOWN_IDLE:
        default:                  return "idle";
    }
}

uint32_t getCountdownRemainingMs() {
    return currentRemainingMs();
}

uint32_t getCountdownDurationMs() {
    advanceCountdownState();
    return cdDurationMs;
}

void startCountdown(uint32_t durationMs) {
    if (durationMs == 0) return;
    cdDurationMs = durationMs;
    cdBaseRemainingMs = durationMs;
    cdStartMs = millis();
    cdState = COUNTDOWN_RUNNING;
    cdSparksInitialized = false;
    pickNextEggCreature();
    setCountdownMode(true);
    Serial.printf("[Countdown] Started: %lu ms (egg creature #%u)\n", (unsigned long)durationMs, cdEggCreature);
}

void resumeCountdown() {
    advanceCountdownState();
    if (cdState == COUNTDOWN_PAUSED && cdBaseRemainingMs > 0) {
        cdStartMs = millis();
        cdState = COUNTDOWN_RUNNING;
        setCountdownMode(true);
        Serial.printf("[Countdown] Resumed: %lu ms remaining\n", (unsigned long)cdBaseRemainingMs);
    }
}

void pauseCountdown() {
    advanceCountdownState();
    if (cdState == COUNTDOWN_RUNNING) {
        uint32_t elapsed = (uint32_t)(millis() - cdStartMs);
        cdBaseRemainingMs = (elapsed >= cdBaseRemainingMs) ? 0 : (cdBaseRemainingMs - elapsed);
        if (cdBaseRemainingMs == 0) {
            cdState = COUNTDOWN_EXPLODING;
            cdExplosionStartMs = millis();
            cdSparksInitialized = false;
        } else {
            cdState = COUNTDOWN_PAUSED;
            Serial.printf("[Countdown] Paused at %lu ms\n", (unsigned long)cdBaseRemainingMs);
        }
    }
}

void clearCountdown() {
    cdState = COUNTDOWN_IDLE;
    cdDurationMs = 0;
    cdBaseRemainingMs = 0;
    cdSparksInitialized = false;
    Serial.println("[Countdown] Cleared.");
}

} // namespace LEDManager

void drawCountdown() {
    FastLED.clear();
    advanceCountdownState();

    if (cdState == COUNTDOWN_EXPLODING) {
        uint32_t expElapsed = (uint32_t)(millis() - cdExplosionStartMs);
        drawExplosion(expElapsed);
        return;
    }

    if (cdState == COUNTDOWN_FINISHED) {
        drawStopSign();
        return;
    }

    const CountdownStyle style = LEDManager::getCountdownStyle();
    const bool isHourglass = (style == COUNTDOWN_STYLE_HOURGLASS);
    const bool isEgg = (style == COUNTDOWN_STYLE_EGG);

    if (cdState == COUNTDOWN_IDLE) {
        if (isHourglass) {
            drawHourglass(0.0f, false, false);
            return;
        }
        if (isEgg) {
            drawHatchingEgg(0.0f, false, false);
            return;
        }
        // Idle / ready: show configured duration (or 00:00 if cleared)
        uint32_t idleSec = (cdDurationMs + 999UL) / 1000UL;
        uint32_t idleMin = idleSec / 60UL;
        uint8_t idleTop = (idleMin <= 99UL) ? (uint8_t)idleMin : (uint8_t)min(99UL, idleMin / 60UL);
        uint8_t idleBot = (idleMin <= 99UL) ? (uint8_t)(idleSec % 60UL) : (uint8_t)(idleMin % 60UL);
        if (LEDManager::getCountdownUseHue()) {
            uint8_t h = LEDManager::getCountdownFastLEDHue();
            CRGB digitCol = CHSV(h, 235, 255);
            CRGB dotCol = CHSV(h, 180, 90);
            drawStackedQuad(idleTop, idleBot, digitCol, digitCol, dotCol);
        } else {
            drawStackedQuad(idleTop, idleBot, CRGB(150, 240, 255), CRGB(165, 105, 255), CRGB(45, 65, 95));
        }
        return;
    }

    uint32_t remMs = currentRemainingMs();
    if (cdState == COUNTDOWN_EXPLODING) {
        drawExplosion(0);
        return;
    }

    bool paused = (cdState == COUNTDOWN_PAUSED);

    // Final zoom window: 5s for Hourglass & Hatching Egg, 10s for Digital -> red zooming numbers
    const uint32_t finalWindowMs = (isHourglass || isEgg) ? FINAL_ZOOM_HOURGLASS_MS : FINAL_ZOOM_DIGITAL_MS;
    if (remMs <= finalWindowMs) {
        drawFinalZoomSeconds(remMs, finalWindowMs, paused);
        return;
    }

    if (isHourglass || isEgg) {
        // Progress smoothly from 0.0 -> 1.0 over the visual phase (from start down to the 5s zoom handoff)
        float progress = 0.0f;
        if (cdDurationMs > FINAL_ZOOM_HOURGLASS_MS) {
            uint32_t spanMs = cdDurationMs - FINAL_ZOOM_HOURGLASS_MS;
            uint32_t spanRemMs = (remMs > FINAL_ZOOM_HOURGLASS_MS) ? (remMs - FINAL_ZOOM_HOURGLASS_MS) : 0;
            progress = 1.0f - ((float)spanRemMs / (float)spanMs);
        } else if (cdDurationMs > 0) {
            progress = 1.0f - ((float)remMs / (float)cdDurationMs);
        }
        if (isHourglass) {
            drawHourglass(progress, !paused, paused);
        } else {
            drawHatchingEgg(progress, !paused, paused);
        }
        return;
    }

    // Normal countdown (> 10s): stacked MM on top, SS on bottom (or HH / MM if >= 100 min)
    uint32_t totalSec = (remMs + 999UL) / 1000UL;
    uint32_t totalMin = totalSec / 60UL;
    uint8_t topVal;
    uint8_t botVal;
    CRGB topColor;
    CRGB botColor;

    bool useCustomHue = LEDManager::getCountdownUseHue();
    uint8_t customHue = LEDManager::getCountdownFastLEDHue();

    if (totalMin <= 99UL) {
        topVal = (uint8_t)totalMin;
        botVal = (uint8_t)(totalSec % 60UL);
        if (useCustomHue) {
            topColor = CHSV(customHue, 235, 255);
            botColor = topColor;
        } else {
            topColor = CRGB(150, 240, 255); // Crisp Ice Cyan (Minutes)
            botColor = CRGB(165, 105, 255); // Aurora Violet (Seconds)
        }
    } else {
        uint32_t hrs = totalMin / 60UL;
        if (hrs > 99UL) hrs = 99UL;
        topVal = (uint8_t)hrs;
        botVal = (uint8_t)(totalMin % 60UL);
        if (useCustomHue) {
            topColor = CHSV(customHue, 235, 255);
            botColor = topColor;
        } else {
            topColor = CRGB(255, 195, 70);  // Warm Amber (Hours)
            botColor = CRGB(150, 240, 255); // Crisp Ice Cyan (Minutes)
        }
    }

    CRGB dotColor;
    if (paused) {
        uint8_t pulse = beatsin8(32, 115, 245);
        topColor.nscale8(pulse);
        botColor.nscale8(pulse);
        dotColor = useCustomHue ? CRGB(CHSV(customHue, 175, 115)) : CRGB(70, 80, 115);
        dotColor.nscale8(pulse);
    } else {
        uint32_t modMs = remMs % 1000UL;
        uint8_t wave = (modMs < 500UL)
            ? (uint8_t)(modMs * 255UL / 500UL)
            : (uint8_t)((1000UL - modMs) * 255UL / 500UL);
        uint8_t dotBri = (uint8_t)(55 + ((uint16_t)wave * 195U) / 255U);
        dotColor = CHSV(useCustomHue ? customHue : 165, 150, dotBri);
    }

    drawStackedQuad(topVal, botVal, topColor, botColor, dotColor);
}
