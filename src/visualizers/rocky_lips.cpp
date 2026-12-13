#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Rocky Lips: Glossy crimson Rocky Horror-inspired red lips floating on a pitch-black
// cinema screen. They glide and zoom around the panel at playful angles, pause between
// movements, and cycle through a sheepish smile, pursed pout, and moody frown.
namespace {

enum LipState : uint8_t {
    STATE_PAUSE = 0,
    STATE_MOVE  = 1
};

enum LipExpression : uint8_t {
    EXPR_SMILE = 0, // Coy, slightly asymmetric upturned smile
    EXPR_PURSE = 1, // Narrow, plump pursed/kissy pout
    EXPR_FROWN = 2  // Downturned pouty frown
};

static bool initialized = false;
static LipState state = STATE_PAUSE;
static float stateTimer = 0.0f;
static float stateDuration = 2.4f;

// Pose interpolation (position, tilt angle, and zoom scale)
static float startX = 7.5f;
static float startY = 7.5f;
static float startAngle = -0.18f;
static float startScale = 1.0f;
static float targetX = 7.5f;
static float targetY = 7.5f;
static float targetAngle = -0.18f;
static float targetScale = 1.0f;
static float curX = 7.5f;
static float curY = 7.5f;
static float curAngle = -0.18f;
static float curScale = 1.0f;

// Continuous expression blend parameters (no teeth: smile / pursed pout / frown)
static LipExpression poseExpr = EXPR_SMILE;
static float smileCurveAmt = 0.0f;  // -1.0 = frown, 0 = neutral, +1.0 = sheepish smile
static float purseAmt = 0.0f;       // 0.0 = normal width, 1.0 = narrow plump pursed mouth
static float exprAsym = 0.30f;      // Slight asymmetric slant (-1..+1) for personality
static float glossPhase = 0.0f;
static float smoothEnergy = 0.0f;
static bool isCloseupKiss = false;
static uint8_t posesSinceKiss = 0;

static float smoothstep01(float t) {
    t = constrain(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static void pickNextTarget() {
    startX = curX;
    startY = curY;
    startAngle = curAngle;
    startScale = curScale;

    // Occasionally zoom right up close to the camera in a random position to blow a kiss
    bool doCloseupKiss = !isCloseupKiss && (posesSinceKiss >= 4) && (random(0, 100) < 12);
    isCloseupKiss = doCloseupKiss;
    if (doCloseupKiss) {
        posesSinceKiss = 0;
    } else if (posesSinceKiss < 255) {
        posesSinceKiss++;
    }

    if (doCloseupKiss) {
        targetScale = 1.65f + ((float)random(0, 1000) / 1000.0f) * 0.35f; // 1.65x .. 2.00x close-up kiss
    } else {
        // Alternate between close-up zoom (up to ~1.50x) and further-away zoom (down to ~0.62x)
        bool zoomIn = (curScale < 1.05f);
        if (random(0, 100) < 20) zoomIn = !zoomIn;
        targetScale = zoomIn
                          ? (1.15f + ((float)random(0, 1000) / 1000.0f) * 0.35f)  // 1.15x .. 1.50x
                          : (0.62f + ((float)random(0, 1000) / 1000.0f) * 0.40f); // 0.62x .. 1.02x distant
    }

    // Allow up to ~1/3 of the lips to playfully extend out of frame at closer zooms
    float marginX = constrain(2.0f + (1.25f - targetScale) * 2.0f, 1.5f, 4.2f);
    float marginY = constrain(2.2f + (1.25f - targetScale) * 1.6f, 1.8f, 4.0f);
    float minX = marginX;
    float maxX = max(minX + 0.5f, (float)MATRIX_WIDTH - 1.0f - marginX);
    float minY = marginY;
    float maxY = max(minY + 0.5f, (float)MATRIX_HEIGHT - 1.0f - marginY);

    // Pick a new spot noticeably away from the current pose so every glide feels intentional
    for (int attempt = 0; attempt < 6; attempt++) {
        float candX = minX + ((float)random(0, 1000) / 1000.0f) * (maxX - minX);
        float candY = minY + ((float)random(0, 1000) / 1000.0f) * (maxY - minY);
        float dx = candX - curX;
        float dy = candY - curY;
        targetX = candX;
        targetY = candY;
        if (dx * dx + dy * dy >= 5.0f) break;
    }

    // Playful tilt angle between -28 deg and +28 deg, favoring alternating tilt direction
    float sign = (curAngle >= 0.0f) ? -1.0f : 1.0f;
    if (random(0, 100) < 25) sign = -sign;
    float mag = 0.14f + ((float)random(0, 1000) / 1000.0f) * 0.35f; // ~8 to 28 deg
    targetAngle = sign * mag;

    state = STATE_MOVE;
    stateTimer = 0.0f;
    stateDuration = 0.90f + ((float)random(0, 50) / 100.0f); // 0.90s - 1.40s smooth glide + zoom
}

static void beginPausePose() {
    curX = targetX;
    curY = targetY;
    curAngle = targetAngle;
    curScale = targetScale;

    state = STATE_PAUSE;
    stateTimer = 0.0f;
    stateDuration = isCloseupKiss
                        ? (2.3f + ((float)random(0, 90) / 100.0f))   // 2.3s - 3.2s close-up kiss moment
                        : (2.1f + ((float)random(0, 130) / 100.0f)); // 2.1s - 3.4s coy pause

    if (isCloseupKiss) {
        poseExpr = EXPR_PURSE;
    } else {
        // Pick a different expression from the last pause so smile, purse, and frown all get spotlight
        LipExpression nextExpr = (LipExpression)random(0, 3);
        if (nextExpr == poseExpr) {
            nextExpr = (LipExpression)((poseExpr + 1 + random(0, 2)) % 3);
        }
        poseExpr = nextExpr;
    }
    // Slight expressive asymmetry (one corner lifts or dips a touch more)
    exprAsym = (random(0, 2) == 0 ? 1.0f : -1.0f) * (0.24f + (float)random(0, 24) / 100.0f);
}

static void initRockyLips() {
    curX = ((float)MATRIX_WIDTH - 1.0f) * 0.5f;
    curY = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;
    curAngle = -0.20f;
    curScale = 1.05f;
    startX = targetX = curX;
    startY = targetY = curY;
    startAngle = targetAngle = curAngle;
    startScale = targetScale = curScale;
    beginPausePose();
    initialized = true;
}

} // namespace

void drawRockyLips() {
    if (!initialized) {
        initRockyLips();
    }

    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = nowMs;

    bool animated = LEDManager::isAnimatedMode();
    if (!animated) {
        float* bands = AudioProcessor::getFrequencyBands();
        float groove = max(max(bands[0], bands[1]), bands[2]);
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
        float raw = constrain(groove * 0.60f + envNorm * 0.45f, 0.0f, 1.0f);
        float alpha = (raw > smoothEnergy) ? min(1.0f, dt * 13.0f) : min(1.0f, dt * 3.2f);
        smoothEnergy += (raw - smoothEnergy) * alpha;
    } else {
        smoothEnergy *= (1.0f - min(1.0f, dt * 2.5f));
    }

    glossPhase += dt * (animated ? 1.8f : (1.2f + smoothEnergy * 3.2f));
    stateTimer += dt * (animated ? 1.0f : (0.62f + smoothEnergy * 2.25f));

    float targetCurve = 0.08f;
    float targetPurse = 0.0f;

    if (state == STATE_MOVE) {
        float p = smoothstep01(stateTimer / stateDuration);
        curX = startX + (targetX - startX) * p;
        curY = startY + (targetY - startY) * p;
        curAngle = startAngle + (targetAngle - startAngle) * p;
        curScale = startScale + (targetScale - startScale) * p;

        // Relax into a soft neutral pout while gliding & zooming to the next angle
        targetCurve = 0.06f;
        targetPurse = 0.0f;

        if (stateTimer >= stateDuration) {
            beginPausePose();
        }
    } else {
        // STATE_PAUSE: hold position & angle with gentle breathing zoom (or playful forward kiss pulse!)
        float frac = constrain(stateTimer / stateDuration, 0.0f, 1.0f);
        float kissPop = isCloseupKiss ? (0.14f * sinf(frac * 3.1415926f)) : (0.035f * sinf(frac * 3.1415926f));
        curScale = targetScale * (1.0f + kissPop);

        float exprStrength = 0.0f;
        if (frac < 0.22f) {
            exprStrength = smoothstep01(frac / 0.22f);
        } else if (frac < 0.80f) {
            float micro = 0.06f * sinf(glossPhase * 1.4f);
            exprStrength = constrain(0.95f + micro + smoothEnergy * 0.08f, 0.0f, 1.0f);
        } else {
            float out = smoothstep01((frac - 0.80f) / 0.20f);
            exprStrength = 0.95f * (1.0f - out);
        }

        if (poseExpr == EXPR_SMILE) {
            targetCurve = 1.0f * exprStrength;
            targetPurse = 0.0f;
        } else if (poseExpr == EXPR_PURSE) {
            targetCurve = 0.12f * exprStrength;
            targetPurse = 1.0f * exprStrength;
        } else { // EXPR_FROWN
            targetCurve = -1.0f * exprStrength;
            targetPurse = 0.12f * exprStrength;
        }

        if (stateTimer >= stateDuration) {
            pickNextTarget();
        }
    }

    // Smooth expression transitions (gently faster with sound)
    float exprRate = min(1.0f, dt * (animated ? 6.5f : (5.5f + smoothEnergy * 6.5f)));
    smileCurveAmt += (targetCurve - smileCurveAmt) * exprRate;
    purseAmt      += (targetPurse - purseAmt)      * exprRate;

    // Lip geometry parameters:
    //   - Smile widens slightly (~5.05px half-width)
    //   - Purse pinches noticeably narrower (~3.05px half-width) and puffs vertically!
    //   - Frown keeps medium-full width (~4.45px) with downturned corners
    const float smileWiden = max(0.0f, smileCurveAmt) * 0.40f;
    const float frownNarrow = max(0.0f, -smileCurveAmt) * 0.22f;
    const float lipHalfW = 4.65f + smileWiden - frownNarrow - purseAmt * 1.65f;
    const float liveScale = curScale * (animated ? 1.0f : (0.94f + smoothEnergy * 0.30f));
    const float cosA = cosf(-curAngle);
    const float sinA = sinf(-curAngle);
    const float invScale = 1.0f / max(0.35f, liveScale);
    const float edgeSharpness = 1.55f * liveScale; // Keeps 1px crisp anti-aliased border at all zoom levels
    const bool fullColor = LEDManager::isActiveFullColor();
    const CRGB customBase = fullColor ? CRGB::Black : CRGB(CHSV(LEDManager::getActiveHue(), 245, 255));
    const float glossShift = 0.35f * sinf(glossPhase);

    // Pitch-black cinema screen background + analytical anti-aliased glossy red lips
    for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
        float dy = (float)y - curY;
        for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
            float dx = (float)x - curX;

            // Rotate & zoom into local lip frame (u = horizontal along mouth, v = vertical up)
            float u = (dx * cosA - dy * sinA) * invScale;
            float v = (dx * sinA + dy * cosA) * invScale;

            float absU = fabsf(u);
            float uNorm = absU / lipHalfW;
            if (uNorm >= 1.18f || fabsf(v) > 4.6f) {
                leds[getLEDIndex(x, y)] = CRGB::Black;
                continue;
            }

            float uClamped = min(1.0f, uNorm);
            float taper = sqrtf(max(0.0f, 1.0f - uClamped * uClamped));

            // Centerline bend:
            //   positive smileCurveAmt -> corners curl up (sheepish smile)
            //   negative smileCurveAmt -> corners turn down (pouty frown)
            float uSigned = constrain(u / lipHalfW, -1.0f, 1.0f);
            float bendStrength = (smileCurveAmt >= 0.0f) ? 0.85f : 0.92f;
            float asymWeight = (1.0f - purseAmt * 0.8f) * fabsf(smileCurveAmt);
            float mouthCurve = smileCurveAmt * bendStrength * (uSigned * uSigned)
                             + exprAsym * 0.24f * asymWeight * uSigned;
            float vRel = v - mouthCurve;

            // Upper lip outer contour with classic Cupid's bow M-dip (puffs up when pursed)
            float bowWidth = 0.65f + purseAmt * 0.55f;
            float cupidDip = (0.48f - purseAmt * 0.10f) * expf(-(u * u) * bowWidth);
            float upperFull = 1.65f + purseAmt * 0.58f;
            float upperOuter = (upperFull - cupidDip) * powf(taper, 0.72f - purseAmt * 0.16f);

            // Plump rounded lower lip outer contour (extra full on purse & pouty frown)
            float frownPout = max(0.0f, -smileCurveAmt) * 0.25f;
            float lowerFull = 1.95f + purseAmt * 0.52f + frownPout;
            float lowerOuter = -lowerFull * powf(taper, 0.68f - purseAmt * 0.14f);

            // Distance to outer silhouette (positive = inside lips, negative = outside)
            float insideOuter = min(upperOuter - vRel, vRel - lowerOuter);
            float cornerMask = constrain((1.08f - uNorm) * 6.5f, 0.0f, 1.0f);
            float alphaOuter = constrain(insideOuter * edgeSharpness + 0.5f, 0.0f, 1.0f) * cornerMask;

            if (alphaOuter <= 0.02f) {
                leds[getLEDIndex(x, y)] = CRGB::Black;
                continue;
            }

            // Closed glossy crimson/scarlet red lips (no teeth!)
            // Crisp dark mouth crease along vRel ≈ 0, plus a tiny pouty center-o dimple when pursed
            float creaseDist = fabsf(vRel);
            float creaseDark = 0.34f + 0.66f * constrain(creaseDist * 1.45f, 0.0f, 1.0f);

            if (purseAmt > 0.15f) {
                float pDist = sqrtf(u * u * 1.25f + vRel * vRel * 1.55f);
                float dimple = expf(-(pDist * pDist) * 1.65f) * purseAmt;
                creaseDark *= (1.0f - 0.78f * dimple);
            }

            // 3D plump shading: slightly deeper on upper lip & rim, vivid on lower lip
            float lipDepth = constrain(insideOuter * 0.65f, 0.0f, 1.0f);
            float r, g, b;
            if (fullColor) {
                float baseRed = (vRel >= 0.0f) ? (185.0f + 70.0f * lipDepth) : (205.0f + 50.0f * lipDepth);
                r = baseRed * creaseDark;
                g = (6.0f + 10.0f * lipDepth) * creaseDark;
                b = (14.0f + 12.0f * lipDepth) * creaseDark;
            } else {
                float shade = ((vRel >= 0.0f) ? (0.72f + 0.28f * lipDepth) : (0.80f + 0.20f * lipDepth)) * creaseDark;
                r = (float)customBase.r * shade;
                g = (float)customBase.g * shade;
                b = (float)customBase.b * shade;
            }

            // Iconic glossy cinema highlight on the plump lower lip (and faint glint on Cupid's bow)
            float dxGloss = (u + (0.85f - purseAmt * 0.35f) - glossShift * (1.0f - purseAmt * 0.4f));
            float dyGloss = (vRel + 0.90f + purseAmt * 0.25f);
            float lowerGloss = expf(-(dxGloss * dxGloss * (0.55f + purseAmt * 0.45f) + dyGloss * dyGloss * 2.0f));

            float dxBow = (u - (1.10f - purseAmt * 0.45f) + glossShift * 0.45f);
            float dyBow = (vRel - 0.85f - purseAmt * 0.20f);
            float upperGloss = 0.55f * expf(-(dxBow * dxBow * (0.8f + purseAmt * 0.4f) + dyBow * dyBow * 2.2f));

            float gloss = constrain((lowerGloss + upperGloss) * (0.64f + smoothEnergy * 0.26f), 0.0f, 0.84f);
            if (fullColor) {
                r = min(255.0f, r + 95.0f * gloss);
                g = min(255.0f, g + 115.0f * gloss);
                b = min(255.0f, b + 125.0f * gloss);
            } else {
                float spec = 115.0f * gloss;
                r = min(255.0f, r + spec);
                g = min(255.0f, g + spec);
                b = min(255.0f, b + spec);
            }

            leds[getLEDIndex(x, y)] = CRGB(
                (uint8_t)constrain((int)(r * alphaOuter), 0, 255),
                (uint8_t)constrain((int)(g * alphaOuter), 0, 255),
                (uint8_t)constrain((int)(b * alphaOuter), 0, 255)
            );
        }
    }
}
