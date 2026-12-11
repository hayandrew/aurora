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

static constexpr uint32_t FINAL_ZOOM_WINDOW_MS   = 10000UL;
static constexpr uint32_t ZERO_FLASH_MS          = 280UL;
static constexpr uint32_t EXPLOSION_BURST_MS     = 2220UL;
static constexpr uint32_t EXPLOSION_TOTAL_MS     = ZERO_FLASH_MS + EXPLOSION_BURST_MS;
static constexpr uint8_t  EXPLOSION_SPARK_COUNT  = 28;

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
static unsigned long cdLastPhysicsMs = 0;
static bool cdSparksInitialized = false;
static ExplosionSpark cdSparks[EXPLOSION_SPARK_COUNT];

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
            cdState = COUNTDOWN_IDLE;
            cdDurationMs = 0;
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

static void drawFinalTenSeconds(uint32_t remMs, bool paused) {
    uint32_t displaySec = (remMs + 999UL) / 1000UL;
    if (displaySec > 10UL) displaySec = 10UL;

    float redness = (float)(FINAL_ZOOM_WINDOW_MS - remMs) / (float)FINAL_ZOOM_WINDOW_MS;
    if (redness < 0.0f) redness = 0.0f;
    if (redness > 1.0f) redness = 1.0f;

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
    setCountdownMode(true);
    Serial.printf("[Countdown] Started: %lu ms\n", (unsigned long)durationMs);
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

    if (cdState == COUNTDOWN_IDLE) {
        // Idle / cleared: stacked 00 on top (minutes) and 00 on bottom (seconds)
        if (LEDManager::getCountdownUseHue()) {
            uint8_t h = LEDManager::getCountdownFastLEDHue();
            CRGB digitCol = CHSV(h, 235, 255);
            CRGB dotCol = CHSV(h, 180, 90);
            drawStackedQuad(0, 0, digitCol, digitCol, dotCol);
        } else {
            drawStackedQuad(0, 0, CRGB(150, 240, 255), CRGB(165, 105, 255), CRGB(45, 65, 95));
        }
        return;
    }

    uint32_t remMs = currentRemainingMs();
    if (cdState == COUNTDOWN_EXPLODING) {
        drawExplosion(0);
        return;
    }

    bool paused = (cdState == COUNTDOWN_PAUSED);

    // Final 10 seconds: turn red and go full screen with zooming numbers
    if (remMs <= FINAL_ZOOM_WINDOW_MS) {
        drawFinalTenSeconds(remMs, paused);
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
