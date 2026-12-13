#include "visualizers.h"
#include "led_manager.h"
#include "time_manager.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>
#include <time.h>

// Orbit Clock: Concentric glowing circular progress arcs for Hours (inner),
// Minutes (middle), and Seconds (outer) sweeping smoothly clockwise from 12 o'clock
// around the 16x16 matrix. Supports Full Color and custom Hue modes.
namespace {

static constexpr float CENTER_X = (MATRIX_WIDTH - 1) * 0.5f;  // 7.5 on 16x16, 7.0 on 15x17
static constexpr float CENTER_Y = (MATRIX_HEIGHT - 1) * 0.5f; // 7.5 on 16x16, 8.0 on 15x17
static constexpr float ORBIT_SCALE = ((CENTER_X < CENTER_Y) ? CENTER_X : CENTER_Y) / 7.5f;
static constexpr float TWO_PI_F = 6.2831853f;

static void drawOrbitRing(float radius, float halfWidth, float progress01,
                          const CRGB& arcColor, const CRGB& trackColor, const CRGB& headColor) {
    float headAngle = progress01 * TWO_PI_F;
    float hx = CENTER_X + sinf(headAngle) * radius;
    float hy = CENTER_Y + cosf(headAngle) * radius;

    for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
        float dx = (float)x - CENTER_X;
        for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
            float dy = (float)y - CENTER_Y;
            float dist = sqrtf(dx * dx + dy * dy);
            float radialErr = fabsf(dist - radius);
            if (radialErr >= halfWidth) continue;

            // Smooth radial coverage
            float radialCov = 1.0f - (radialErr / halfWidth);
            radialCov = radialCov * radialCov * (3.0f - 2.0f * radialCov);

            // Clockwise angle from 12 o'clock (0 at top, increasing clockwise 0..TWO_PI)
            float angle = atan2f(dx, dy);
            if (angle < 0.0f) angle += TWO_PI_F;
            float frac = angle / TWO_PI_F; // 0.0 .. 1.0

            // Smooth edge at the leading tip of the progress arc
            float arcCov = 0.0f;
            if (progress01 > 0.002f) {
                float edgeSoft = 0.035f;
                if (frac <= progress01) {
                    arcCov = 1.0f;
                } else if (frac < progress01 + edgeSoft) {
                    arcCov = 1.0f - (frac - progress01) / edgeSoft;
                }
            }

            // Softly taper brightness along the filled arc so the leading end glows brightest
            float arcTail = 0.45f + 0.55f * (progress01 > 0.01f ? constrain(frac / progress01, 0.0f, 1.0f) : 1.0f);

            CRGB col = trackColor;
            if (arcCov > 0.01f) {
                CRGB lit = arcColor;
                lit.nscale8((uint8_t)(arcTail * 255.0f));
                col = blend(trackColor, lit, (uint8_t)(arcCov * 255.0f));
            }

            // Bright leading comet head right at the current angle
            float hdx = (float)x - hx;
            float hdy = (float)y - hy;
            float hdist = sqrtf(hdx * hdx + hdy * hdy);
            if (hdist < 1.35f) {
                float hCov = 1.0f - (hdist / 1.35f);
                hCov = hCov * hCov;
                col = blend(col, headColor, (uint8_t)(hCov * 255.0f));
            }

            col.nscale8((uint8_t)(radialCov * 255.0f));
            leds[getLEDIndex(x, y)] += col;
        }
    }
}

} // namespace

void drawOrbitClock() {
    FastLED.clear();

    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    CRGB hourArc, hourTrack, hourHead;
    CRGB minArc,  minTrack,  minHead;
    CRGB secArc,  secTrack,  secHead;
    CRGB coreCol;

    if (fullColor) {
        hourArc   = CRGB(255, 165, 25);  // Warm Solar Gold
        hourTrack = CRGB(26, 16, 4);
        hourHead  = CRGB(255, 245, 200);

        minArc    = CRGB(30, 210, 255);  // Electric Cyan
        minTrack  = CRGB(5, 22, 30);
        minHead   = CRGB(210, 250, 255);

        secArc    = CRGB(235, 55, 190);  // Aurora Magenta
        secTrack  = CRGB(22, 6, 20);
        secHead   = CRGB(255, 215, 245);

        coreCol   = CRGB(120, 170, 255);
    } else {
        hourArc   = CHSV(customHue, 220, 235);
        hourTrack = CHSV(customHue, 240, 24);
        hourHead  = CHSV(customHue, 55, 255);

        minArc    = CHSV((uint8_t)(customHue + 16), 235, 225);
        minTrack  = CHSV((uint8_t)(customHue + 16), 245, 22);
        minHead   = CHSV((uint8_t)(customHue + 16), 60, 255);

        secArc    = CHSV((uint8_t)(customHue - 16), 235, 210);
        secTrack  = CHSV((uint8_t)(customHue - 16), 245, 20);
        secHead   = CHSV((uint8_t)(customHue - 16), 55, 255);

        coreCol   = CHSV(customHue, 140, 200);
    }

    struct tm timeinfo;
    unsigned long nowMs = millis();

    if (!TimeManager::getCurrentTime(timeinfo)) {
        // Graceful concentric syncing orbit while waiting for NTP
        float t = (float)nowMs * 0.00045f;
        drawOrbitRing(6.8f * ORBIT_SCALE, 1.05f, fmodf(t * 1.4f, 1.0f), secArc, secTrack, secHead);
        drawOrbitRing(4.6f * ORBIT_SCALE, 1.05f, fmodf(t * 0.8f + 0.33f, 1.0f), minArc, minTrack, minHead);
        drawOrbitRing(2.3f * ORBIT_SCALE, 1.05f, fmodf(t * 0.4f + 0.66f, 1.0f), hourArc, hourTrack, hourHead);
        return;
    }

    // Smooth sub-second interpolation locked to epoch second ticks
    time_t now = time(nullptr);
    static time_t lastEpochSec = 0;
    static unsigned long secStartMs = 0;
    if (now != lastEpochSec) {
        lastEpochSec = now;
        secStartMs = nowMs;
    }
    float subSec = constrain((float)(nowMs - secStartMs) * 0.001f, 0.0f, 0.999f);

    float secFrac = ((float)timeinfo.tm_sec + subSec) / 60.0f;
    float minFrac = ((float)timeinfo.tm_min + secFrac) / 60.0f;
    float hourVal = LEDManager::isClock24Hour()
                        ? ((float)timeinfo.tm_hour + minFrac) / 24.0f
                        : ((float)(timeinfo.tm_hour % 12) + minFrac) / 12.0f;

    // Draw the 3 concentric rings
    drawOrbitRing(6.8f * ORBIT_SCALE, 1.05f, secFrac, secArc,  secTrack,  secHead);
    drawOrbitRing(4.6f * ORBIT_SCALE, 1.05f, minFrac, minArc,  minTrack,  minHead);
    drawOrbitRing(2.3f * ORBIT_SCALE, 1.05f, hourVal, hourArc, hourTrack, hourHead);

    // Gentle 1-second breathing center hub (2x2 on even dimensions, 1x1 on odd dimensions)
    float breath = 0.5f - 0.5f * cosf(subSec * TWO_PI_F);
    uint8_t hubScale = (uint8_t)(45 + breath * 115.0f);
    CRGB hub = coreCol;
    hub.nscale8(hubScale);
    const int cx0 = (MATRIX_WIDTH - 1) / 2;
    const int cx1 = MATRIX_WIDTH / 2;
    const int cy0 = (MATRIX_HEIGHT - 1) / 2;
    const int cy1 = MATRIX_HEIGHT / 2;
    for (int x = cx0; x <= cx1; x++) {
        for (int y = cy0; y <= cy1; y++) {
            uint16_t idx = getLEDIndex((uint8_t)x, (uint8_t)y);
            leds[idx] = blend(leds[idx], hub, 180);
        }
    }
}
