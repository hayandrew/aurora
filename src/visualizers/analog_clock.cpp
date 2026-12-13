#include "visualizers.h"
#include "led_manager.h"
#include "time_manager.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>
#include <time.h>

// Analog Clock: Circular 12-hour dial adapted symmetrically for the 16x16 matrix,
// with 12 hour markers (brighter at 12, 3, 6, 9), smooth anti-aliased hour, minute,
// and sweeping second hands, plus a glowing center hub and native single-hue HSV support.
namespace {

static constexpr float CENTER_X = (MATRIX_WIDTH - 1) * 0.5f;  // 7.5 on 16x16, 7.0 on 15x17
static constexpr float CENTER_Y = (MATRIX_HEIGHT - 1) * 0.5f; // 7.5 on 16x16, 8.0 on 15x17
static constexpr float MIN_HALF = (CENTER_X < CENTER_Y) ? CENTER_X : CENTER_Y;
static constexpr float DIAL_SCALE = MIN_HALF / 7.5f;
static constexpr float DIAL_RADIUS = 7.0f * DIAL_SCALE;
static constexpr float TWO_PI_F = 6.2831853f;

static float distPointToSegment(float px, float py, float ax, float ay, float bx, float by) {
    float abx = bx - ax;
    float aby = by - ay;
    float apx = px - ax;
    float apy = py - ay;
    float abLenSq = abx * abx + aby * aby;
    float t = (abLenSq > 0.0001f) ? constrain((apx * abx + apy * aby) / abLenSq, 0.0f, 1.0f) : 0.0f;
    float cx = ax + t * abx;
    float cy = ay + t * aby;
    float dx = px - cx;
    float dy = py - cy;
    return sqrtf(dx * dx + dy * dy);
}

static void drawHand(float angleRad, float length, float halfWidth, const CRGB& color, bool blendAdd) {
    float ex = CENTER_X + sinf(angleRad) * length;
    float ey = CENTER_Y + cosf(angleRad) * length;

    for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
        for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
            float d = distPointToSegment((float)x, (float)y, CENTER_X, CENTER_Y, ex, ey);
            float cov = constrain(1.0f - (d / halfWidth), 0.0f, 1.0f);
            if (cov <= 0.02f) continue;

            uint8_t scale = (uint8_t)(cov * 255.0f);
            CRGB c = color;
            c.nscale8(scale);
            uint16_t idx = getLEDIndex(x, y);
            if (blendAdd) {
                leds[idx] += c;
            } else {
                // Smooth alpha blend so foreground hands cleanly sit over dial ticks & lower hands
                leds[idx] = blend(leds[idx], color, scale);
            }
        }
    }
}

static void drawCenterHub(const CRGB& hubColor) {
    // Symmetric center pivot: 2x2 on even dimensions, 1x1 on odd dimensions
    CRGB softHub = hubColor;
    softHub.nscale8(210);
    const int cx0 = (MATRIX_WIDTH - 1) / 2;
    const int cx1 = MATRIX_WIDTH / 2;
    const int cy0 = (MATRIX_HEIGHT - 1) / 2;
    const int cy1 = MATRIX_HEIGHT / 2;
    for (int x = cx0; x <= cx1; x++) {
        for (int y = cy0; y <= cy1; y++) {
            uint16_t idx = getLEDIndex((uint8_t)x, (uint8_t)y);
            leds[idx] = blend(leds[idx], softHub, 220);
        }
    }
}

} // namespace

void drawAnalogClock() {
    FastLED.clear();

    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    CRGB cardinalTickColor = fullColor ? CRGB(68, 78, 110)   : CRGB(CHSV(customHue, 220, 85));
    CRGB minorTickColor    = fullColor ? CRGB(26, 30, 46)    : CRGB(CHSV(customHue, 240, 34));
    CRGB hourColor         = fullColor ? CRGB(255, 225, 160) : CRGB(CHSV(customHue, 160, 255));
    CRGB minuteColor       = fullColor ? CRGB(85, 190, 255)  : CRGB(CHSV(customHue, 240, 210));
    CRGB secondColor       = fullColor ? CRGB(255, 55, 45)   : CRGB(CHSV(customHue, 80, 220));
    CRGB hubColor          = fullColor ? CRGB(255, 250, 240) : CRGB(CHSV(customHue, 60, 255));

    // 1. Draw 12 hour markers around the circular dial (12, 3, 6, 9 brighter & symmetric)
    const int cx0 = (MATRIX_WIDTH - 1) / 2;
    const int cx1 = MATRIX_WIDTH / 2;
    const int cy0 = (MATRIX_HEIGHT - 1) / 2;
    const int cy1 = MATRIX_HEIGHT / 2;
    const int topY   = constrain((int)roundf(CENTER_Y + MIN_HALF), 0, MATRIX_HEIGHT - 1);
    const int botY   = constrain((int)roundf(CENTER_Y - MIN_HALF), 0, MATRIX_HEIGHT - 1);
    const int rightX = constrain((int)roundf(CENTER_X + MIN_HALF), 0, MATRIX_WIDTH - 1);
    const int leftX  = constrain((int)roundf(CENTER_X - MIN_HALF), 0, MATRIX_WIDTH - 1);

    for (int x = cx0; x <= cx1; x++) {
        leds[getLEDIndex((uint8_t)x, (uint8_t)topY)] = cardinalTickColor;
        leds[getLEDIndex((uint8_t)x, (uint8_t)botY)] = cardinalTickColor;
    }
    for (int y = cy0; y <= cy1; y++) {
        leds[getLEDIndex((uint8_t)rightX, (uint8_t)y)] = cardinalTickColor;
        leds[getLEDIndex((uint8_t)leftX,  (uint8_t)y)] = cardinalTickColor;
    }

    for (int h = 0; h < 12; h++) {
        if (h % 3 == 0) continue;
        float angle = (float)h * (TWO_PI_F / 12.0f);
        int tx = (int)roundf(CENTER_X + sinf(angle) * DIAL_RADIUS);
        int ty = (int)roundf(CENTER_Y + cosf(angle) * DIAL_RADIUS);
        if (tx >= 0 && tx < MATRIX_WIDTH && ty >= 0 && ty < MATRIX_HEIGHT) {
            leds[getLEDIndex((uint8_t)tx, (uint8_t)ty)] = minorTickColor;
        }
    }

    struct tm timeinfo;
    // Waiting for NTP sync: show a gently sweeping hand
    if (!TimeManager::getCurrentTime(timeinfo)) {
        float sweepAngle = fmodf((float)millis() * 0.0022f, TWO_PI_F);
        drawHand(sweepAngle, 6.0f * DIAL_SCALE, 0.9f, minuteColor, false);
        drawCenterHub(hubColor);
        return;
    }

    time_t now = time(nullptr);
    // Smooth sub-second interpolation synced to integer second transitions
    static time_t lastEpochSec = 0;
    static unsigned long secStartMs = 0;
    unsigned long nowMs = millis();
    if (now != lastEpochSec) {
        lastEpochSec = now;
        secStartMs = nowMs;
    }
    float subSec = constrain((float)(nowMs - secStartMs) * 0.001f, 0.0f, 0.999f);

    float secVal  = (float)timeinfo.tm_sec + subSec;
    float minVal  = (float)timeinfo.tm_min + secVal / 60.0f;
    float hourVal = (float)(timeinfo.tm_hour % 12) + minVal / 60.0f;

    float secAngle  = (secVal  / 60.0f) * TWO_PI_F;
    float minAngle  = (minVal  / 60.0f) * TWO_PI_F;
    float hourAngle = (hourVal / 12.0f) * TWO_PI_F;

    // 2. Draw hands back-to-front: second hand -> minute hand -> hour hand -> center hub
    drawHand(secAngle,  6.2f * DIAL_SCALE, 0.70f, secondColor, true);
    drawHand(minAngle,  5.7f * DIAL_SCALE, 0.90f, minuteColor, false);
    drawHand(hourAngle, 4.0f * DIAL_SCALE, 1.00f, hourColor,   false);

    drawCenterHub(hubColor);
}
