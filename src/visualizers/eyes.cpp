#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Eyes: Pair of filled tall rounded-rectangle eyes looking around and blinking
// Adapted symmetrically for the 16x16 matrix with native single-hue HSV support.
namespace {

enum BlinkState {
    BLINK_OPEN = 0,
    BLINK_CLOSING,
    BLINK_HOLD,
    BLINK_OPENING
};

// Signed distance to a rounded rectangle centered at (cx, cy) with half-extents (hw, hh) and radius r
static float roundedRectSDF(float px, float py, float cx, float cy, float hw, float hh, float r) {
    float cr = fminf(r, fminf(hw, hh));
    float qx = fabsf(px - cx) - (hw - cr);
    float qy = fabsf(py - cy) - (hh - cr);
    float outX = fmaxf(qx, 0.0f);
    float outY = fmaxf(qy, 0.0f);
    float outDist = sqrtf(outX * outX + outY * outY);
    float inDist = fminf(fmaxf(qx, qy), 0.0f);
    return outDist + inDist - cr;
}

} // namespace

void drawEyes() {
    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.0f || dt > 0.1f) dt = 0.016f;
    lastMs = nowMs;

    // Gaze state (saccade target + smooth current gaze)
    static float curX = 0.0f;
    static float curY = 0.0f;
    static float targetX = 0.0f;
    static float targetY = 0.0f;
    static unsigned long nextLookMs = 0;

    // Blink state machine
    static BlinkState blinkState = BLINK_OPEN;
    static float blinkOpenness = 1.0f; // 1.0 = fully open, 0.0 = fully closed
    static unsigned long blinkTimerMs = 0;
    static unsigned long nextBlinkMs = 0;
    static bool pendingDoubleBlink = false;

    // Audio reaction (active in Sound Reactive mode; calm autonomous animation in Animated mode)
    static float soundWiden = 0.0f;
    static float lastPeak = 0.0f;
    static unsigned long lastSoundGlanceMs = 0;
    bool animated = LEDManager::isAnimatedMode();
    if (!animated) {
        float* bands = AudioProcessor::getFrequencyBands();
        float bandHit = max(max(bands[0], bands[1]), bands[2]);
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 2000.0f, 0.0f, 1.0f);
        float rawEnergy = constrain(bandHit * 0.60f + envNorm * 0.40f, 0.0f, 1.0f);
        float peak = AudioProcessor::getPeakAmplitude();
        float delta = peak - lastPeak;
        lastPeak = peak;

        // Expressive widening ("perking up") with audio intensity
        float targetWiden = constrain(rawEnergy * 1.05f, 0.0f, 1.05f);
        float wAlpha = (targetWiden > soundWiden) ? min(1.0f, dt * 8.0f) : min(1.0f, dt * 2.5f);
        soundWiden += (targetWiden - soundWiden) * wAlpha;

        // Occasional natural glance on distinct loud sound transients (never darting rapidly)
        if ((delta > 520.0f || rawEnergy > 0.72f) && (nowMs - lastSoundGlanceMs >= 1150UL)) {
            lastSoundGlanceMs = nowMs;
            nextLookMs = nowMs;
        }
    } else {
        soundWiden *= 0.85f;
        lastPeak = 0.0f;
    }

    // Initialize timers on first run
    if (nextLookMs == 0) {
        nextLookMs = nowMs + 1400UL;
        nextBlinkMs = nowMs + 2600UL;
    }

    // 1. Pick a new gaze direction periodically
    if (nowMs >= nextLookMs) {
        uint8_t choice = random8(10);
        if (choice < 2) {
            // Look straight ahead
            targetX = 0.0f;
            targetY = 0.0f;
        } else if (choice < 5) {
            // Look left or right
            targetX = (random8(2) == 0 ? -1.0f : 1.0f) * (1.2f + (float)random(0, 85) / 100.0f);
            targetY = ((float)random(-100, 101) / 100.0f) * 1.0f;
        } else if (choice < 8) {
            // Diagonal glance (up-left, up-right, down-left, down-right)
            targetX = (random8(2) == 0 ? -1.0f : 1.0f) * (1.0f + (float)random(0, 100) / 100.0f);
            targetY = (random8(2) == 0 ? -1.0f : 1.0f) * (1.3f + (float)random(0, 120) / 100.0f);
        } else {
            // Look straight up or down
            targetX = ((float)random(-60, 61) / 100.0f);
            targetY = (random8(2) == 0 ? -1.0f : 1.0f) * (1.6f + (float)random(0, 90) / 100.0f);
        }

        targetX = constrain(targetX, -2.0f, 2.0f);
        targetY = constrain(targetY, -2.5f, 2.5f);
        nextLookMs = nowMs + 1100UL + (unsigned long)random(0, 1900);
    }

    // Crisp exponential saccade easing
    float gazeFactor = 1.0f - expf(-dt * 11.5f);
    curX += (targetX - curX) * gazeFactor;
    curY += (targetY - curY) * gazeFactor;

    // 2. Blink animation state machine
    switch (blinkState) {
        case BLINK_OPEN:
            blinkOpenness = 1.0f;
            if (nowMs >= nextBlinkMs) {
                blinkState = BLINK_CLOSING;
                pendingDoubleBlink = (random8(100) < 22); // ~22% chance of a cute double blink
            }
            break;

        case BLINK_CLOSING:
            blinkOpenness -= dt * 13.5f; // ~74ms to close
            if (blinkOpenness <= 0.0f) {
                blinkOpenness = 0.0f;
                blinkState = BLINK_HOLD;
                blinkTimerMs = nowMs + 35UL; // brief closed hold
            }
            break;

        case BLINK_HOLD:
            blinkOpenness = 0.0f;
            if (nowMs >= blinkTimerMs) {
                blinkState = BLINK_OPENING;
            }
            break;

        case BLINK_OPENING:
            blinkOpenness += dt * 10.5f; // ~95ms to open
            if (blinkOpenness >= 1.0f) {
                blinkOpenness = 1.0f;
                blinkState = BLINK_OPEN;
                if (pendingDoubleBlink) {
                    pendingDoubleBlink = false;
                    nextBlinkMs = nowMs + 130UL;
                } else {
                    nextBlinkMs = nowMs + 2400UL + (unsigned long)random(0, 3000);
                }
            }
            break;
    }

    // 3. Render the pair of filled tall rounded-rectangle eyes
    FastLED.clear();

    // Base rest geometry on 16x16 matrix (center = 7.5, 7.5):
    //   Left eye center  = (4.0, 7.5)
    //   Right eye center = (11.0, 7.5)
    //   Eye size = ~4 wide x ~8.5 tall (halfW = 2.0, halfH = 4.25, corner radius r = 1.75)
    const float baseHalfW = 2.0f;
    const float baseHalfH = 4.25f + soundWiden;
    const float cornerRadius = 1.75f;

    float leftCx  = 4.0f  + curX;
    float rightCx = 11.0f + curX;
    float eyeCy   = 7.5f  + curY;

    // Ease blink openness smoothly; fade out completely at the bottom of the blink
    float easedOpen = blinkOpenness * blinkOpenness * (3.0f - 2.0f * blinkOpenness);
    float curHalfH = baseHalfH * easedOpen;
    float blinkBriMult = (blinkOpenness < 0.12f) ? (blinkOpenness / 0.12f) : 1.0f;

    if (curHalfH < 0.15f || blinkBriMult <= 0.01f) {
        return; // Eyes fully closed
    }

    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
        for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
            float dLeft  = roundedRectSDF((float)x, (float)y, leftCx,  eyeCy, baseHalfW, curHalfH, cornerRadius);
            float dRight = roundedRectSDF((float)x, (float)y, rightCx, eyeCy, baseHalfW, curHalfH, cornerRadius);
            float d = fminf(dLeft, dRight);

            // Smooth 1px anti-aliased edge
            float cov = constrain(0.5f - d, 0.0f, 1.0f) * blinkBriMult;
            if (cov > 0.01f) {
                uint8_t bri = (uint8_t)(cov * 255.0f);
                CRGB color = fullColor
                                 ? CRGB(CHSV(134, 90, bri))   // Crisp friendly cyan-white glow
                                 : CRGB(CHSV(customHue, 235, bri));
                leds[getLEDIndex(x, y)] = color;
            }
        }
    }
}
