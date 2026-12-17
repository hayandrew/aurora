#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include <math.h>

// ============================================================================
// Turbo 84: 1980s-inspired pseudo-3D arcade racer
// - Third-person perspective with winding road, dashed lane markings,
//   alternating roadside rumble strips, sunset sky & parallax mountains.
// - Autonomous AI driver that navigates curves, anticipates traffic,
//   overtakes slower vehicles, and performs last-second maneuvers.
// - Subpixel anti-aliased rendering for smooth motion on 16x16+ matrices.
// ============================================================================

namespace {

struct TrafficCar {
    bool active;
    float z;        // 0.0 (horizon) -> 1.0 (player) -> 1.2 (passed)
    float lane;     // -0.55 (left), 0.0 (center), +0.55 (right)
    float speed;    // relative to player (lower = faster approach)
    uint8_t colorIdx;
};

static constexpr int MAX_TRAFFIC = 4;
static TrafficCar traffic[MAX_TRAFFIC];
static bool initialized = false;
static unsigned long lastMs = 0;

static float roadScroll = 0.0f;
static float roadCurve = 0.0f;
static float targetCurve = 0.0f;
static float curveTimer = 0.0f;
static float curveDuration = 3.5f;

static float playerX = 0.0f;       // normalized [-0.75, 0.75] across road
static float playerVelX = 0.0f;
static float targetPlayerX = 0.0f;
static float playerSpeed = 1.0f;
static float envPhase = 0.0f;
static float spawnTimer = 0.6f;

// Blend a color onto a pixel with subpixel weight [0..1]
static inline void blendPixel(int x, int y, const CRGB& c, float alpha) {
    if (x < 0 || x >= MATRIX_WIDTH || y < 0 || y >= MATRIX_HEIGHT || alpha <= 0.01f) return;
    uint8_t a = (uint8_t)constrain((int)(alpha * 255.0f), 0, 255);
    CRGB& dst = leds[getLEDIndex((uint8_t)x, (uint8_t)y)];
    dst = blend(dst, c, a);
}

static void initTurbo84() {
    for (int i = 0; i < MAX_TRAFFIC; i++) {
        traffic[i].active = false;
    }
    initialized = true;
    lastMs = millis();
    roadScroll = 0.0f;
    roadCurve = 0.0f;
    targetCurve = 0.35f;
    curveTimer = 0.0f;
    curveDuration = 3.0f;
    playerX = 0.0f;
    playerVelX = 0.0f;
    targetPlayerX = 0.0f;
    playerSpeed = 1.0f;
    spawnTimer = 0.4f;
}

static void spawnTrafficCar() {
    for (int i = 0; i < MAX_TRAFFIC; i++) {
        if (!traffic[i].active) {
            // Avoid spawning right on top of another car near the horizon
            for (int j = 0; j < MAX_TRAFFIC; j++) {
                if (traffic[j].active && traffic[j].z < 0.22f) return;
            }
            traffic[i].active = true;
            traffic[i].z = 0.02f;
            int laneChoice = random(0, 3);
            traffic[i].lane = (laneChoice == 0) ? -0.52f : (laneChoice == 1 ? 0.0f : 0.52f);
            traffic[i].speed = 0.38f + (float)random(0, 32) / 100.0f; // 0.38..0.70
            traffic[i].colorIdx = (uint8_t)random(0, 4);
            return;
        }
    }
}

} // namespace

void drawTurbo84() {
    if (!initialized) {
        initTurbo84();
    }

    unsigned long now = millis();
    float dt = (float)(now - lastMs) * 0.001f;
    lastMs = now;
    dt = constrain(dt, 0.001f, 0.05f);

    const bool fullColor = LEDManager::isActiveFullColor();
    const uint8_t customHue = LEDManager::getActiveHue();
    float audioBoost = 0.0f;
    if (!LEDManager::isAnimatedMode()) {
        audioBoost = constrain(AudioProcessor::getVolumeEnvelope() * 0.5f, 0.0f, 0.35f);
    }

    envPhase += dt * 0.18f;
    float curSpeed = playerSpeed + audioBoost * 0.4f;
    roadScroll += dt * curSpeed * 4.2f;

    // --- Road Curvature State Machine (curves + occasional straightaways) ---
    curveTimer += dt;
    if (curveTimer >= curveDuration) {
        curveTimer = 0.0f;
        int r = random(0, 100);
        if (r < 28) {
            // Straightaway
            targetCurve = 0.0f;
            curveDuration = 2.0f + (float)random(0, 180) / 100.0f;
        } else {
            // Left or right curve
            float mag = 0.35f + (float)random(0, 55) / 100.0f;
            targetCurve = (random(0, 2) == 0) ? -mag : mag;
            curveDuration = 2.5f + (float)random(0, 220) / 100.0f;
        }
    }
    roadCurve += (targetCurve - roadCurve) * min(1.0f, dt * 1.4f);

    // --- Traffic Update & Spawning ---
    spawnTimer -= dt * curSpeed;
    if (spawnTimer <= 0.0f) {
        spawnTrafficCar();
        spawnTimer = 0.65f + (float)random(0, 85) / 100.0f;
    }

    for (int i = 0; i < MAX_TRAFFIC; i++) {
        if (!traffic[i].active) continue;
        float relSpeed = curSpeed - traffic[i].speed;
        // Perspective acceleration: cars appear to move faster as z -> 1
        traffic[i].z += dt * relSpeed * (0.28f + traffic[i].z * 0.85f);
        if (traffic[i].z > 1.22f) {
            traffic[i].active = false;
        }
    }

    // --- Autonomous AI Steering ---
    // Score 3 candidate lanes (-0.52, 0.0, +0.52) for safety
    const float candidateLanes[3] = { -0.52f, 0.0f, 0.52f };
    float bestLane = candidateLanes[1];
    float bestScore = -9999.0f;
    bool emergency = false;

    for (int l = 0; l < 3; l++) {
        float cand = candidateLanes[l];
        // Slight preference for staying near current position & center
        float score = -fabsf(cand - playerX) * 0.35f - fabsf(cand) * 0.08f;

        for (int i = 0; i < MAX_TRAFFIC; i++) {
            if (!traffic[i].active) continue;
            if (traffic[i].z < 0.12f || traffic[i].z > 1.02f) continue;

            float laneDist = fabsf(cand - traffic[i].lane);
            if (laneDist < 0.38f) {
                // Car is in or very close to this lane
                float urgency = traffic[i].z * traffic[i].z;
                score -= (1.5f + urgency * 6.0f);
                if (traffic[i].z > 0.68f && fabsf(playerX - traffic[i].lane) < 0.36f) {
                    emergency = true;
                }
            }
        }

        if (score > bestScore) {
            bestScore = score;
            bestLane = cand;
        }
    }

    targetPlayerX = bestLane;
    float steerStiffness = emergency ? 9.5f : 4.2f;
    float steerDiff = targetPlayerX - playerX;
    playerVelX += steerDiff * steerStiffness * dt;
    playerVelX *= (1.0f - min(1.0f, dt * 5.5f));
    playerX = constrain(playerX + playerVelX * dt * 2.2f, -0.78f, 0.78f);

    // --- Rendering ---
    const int horizonY = max(4, (MATRIX_HEIGHT * 35) / 100);
    const float cx = ((float)MATRIX_WIDTH - 1.0f) * 0.5f;
    const float roadSpanY = (float)(MATRIX_HEIGHT - 1 - horizonY);
    const float invRoadSpanY = 1.0f / max(1.0f, roadSpanY);

    // Subtle sunset color shift over time
    float sunShift = 0.5f + 0.5f * sinf(envPhase);

    // 1. Sky & Distant Mountain Silhouettes (y < horizonY)
    for (int y = 0; y < horizonY; y++) {
        float t = (float)y / (float)max(1, horizonY - 1);
        CRGB skyCol;
        if (fullColor) {
            // Deep purple -> magenta -> sunset orange
            if (t < 0.55f) {
                float k = t / 0.55f;
                skyCol = blend(CRGB(28, 6, 58), CRGB(135, 18, 105), (uint8_t)(k * 255.0f));
            } else {
                float k = (t - 0.55f) / 0.45f;
                CRGB horizonCol = blend(CRGB(235, 85, 25), CRGB(255, 130, 40), (uint8_t)(sunShift * 255.0f));
                skyCol = blend(CRGB(135, 18, 105), horizonCol, (uint8_t)(k * 255.0f));
            }
        } else {
            skyCol = CHSV(customHue, 220, (uint8_t)(35 + t * 140));
        }

        for (int x = 0; x < MATRIX_WIDTH; x++) {
            // Parallax mountain ridge along the bottom of the sky
            float mx = (float)x + roadCurve * 2.5f;
            int m1 = (int)(horizonY - 1 - fabsf(sinf(mx * 0.42f)) * (horizonY * 0.48f));
            int m2 = (int)(horizonY - 1 - fabsf(cosf(mx * 0.27f + 1.1f)) * (horizonY * 0.35f));
            int ridgeY = min(m1, m2);

            CRGB col = skyCol;
            if (y >= ridgeY && y >= horizonY - 2) {
                col = fullColor ? CRGB(18, 8, 32) : CHSV(customHue, 200, 22);
            }
            leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = col;
        }
    }

    // 2. Perspective Road, Roadside Scenery, Rumble Strips & Dashed Center Line
    for (int y = horizonY; y < MATRIX_HEIGHT; y++) {
        float z = (float)(y - horizonY) * invRoadSpanY; // 0 at horizon, 1 at bottom
        float oneMinusZ = 1.0f - z;
        float halfW = 1.1f + z * ((float)MATRIX_WIDTH * 0.40f);
        float roadCenter = cx + roadCurve * oneMinusZ * oneMinusZ * ((float)MATRIX_WIDTH * 0.36f)
                              - playerX * z * ((float)MATRIX_WIDTH * 0.14f);

        // Perspective-correct Z-stripe for forward motion illusion
        float perspZ = 1.0f / (0.14f + z * 0.86f);
        float stripeVal = sinf(perspZ * 3.8f + roadScroll * 2.2f);
        bool altStripe = (stripeVal > 0.0f);

        CRGB groundCol = fullColor
            ? (altStripe ? CRGB(22, 8, 44) : CRGB(14, 5, 30))
            : CHSV(customHue, 210, altStripe ? 30 : 18);

        CRGB asphaltCol = fullColor
            ? CRGB((uint8_t)(16 + z * 14), (uint8_t)(14 + z * 12), (uint8_t)(26 + z * 18))
            : CHSV(customHue, 120, (uint8_t)(24 + z * 20));

        CRGB rumbleCol = fullColor
            ? (altStripe ? CRGB(255, 30, 110) : CRGB(210, 230, 255))
            : CHSV(customHue, altStripe ? 255 : 40, altStripe ? 200 : 160);

        CRGB dashCol = fullColor
            ? CRGB(0, 200, 255)
            : CHSV(customHue + 32, 220, 210);

        for (int x = 0; x < MATRIX_WIDTH; x++) {
            float dx = (float)x - roadCenter;
            float absDx = fabsf(dx);

            CRGB col = groundCol;
            if (absDx < halfW - 0.65f) {
                col = asphaltCol;
                // Dashed center line
                if (altStripe && absDx < (0.45f + z * 0.2f)) {
                    float lineAlpha = 1.0f - absDx / (0.5f + z * 0.2f);
                    col = blend(col, dashCol, (uint8_t)(constrain(lineAlpha, 0.0f, 1.0f) * 200.0f));
                }
            } else if (absDx < halfW + 0.55f) {
                // Roadside rumble strip
                col = rumbleCol;
            }

            leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = col;
        }
    }

    // 3. Traffic Cars (sorted back-to-front by z)
    int order[MAX_TRAFFIC] = {0, 1, 2, 3};
    for (int i = 0; i < MAX_TRAFFIC - 1; i++) {
        for (int j = i + 1; j < MAX_TRAFFIC; j++) {
            if (traffic[order[j]].z < traffic[order[i]].z) {
                int tmp = order[i];
                order[i] = order[j];
                order[j] = tmp;
            }
        }
    }

    const CRGB trafficPalette[4] = {
        CRGB(0, 210, 255),   // Electric blue
        CRGB(255, 110, 20),  // Sunset orange
        CRGB(255, 40, 160),  // Neon magenta
        CRGB(80, 255, 140)   // Retro mint
    };

    for (int idx = 0; idx < MAX_TRAFFIC; idx++) {
        const TrafficCar& car = traffic[order[idx]];
        if (!car.active || car.z < 0.0f || car.z > 1.15f) continue;

        float z = constrain(car.z, 0.0f, 1.0f);
        float oneMinusZ = 1.0f - z;
        float halfW = 1.1f + z * ((float)MATRIX_WIDTH * 0.40f);
        float roadCenter = cx + roadCurve * oneMinusZ * oneMinusZ * ((float)MATRIX_WIDTH * 0.36f)
                              - playerX * z * ((float)MATRIX_WIDTH * 0.14f);

        float carX = roadCenter + car.lane * halfW;
        float carY = (float)horizonY + z * roadSpanY;

        CRGB bodyCol = fullColor
            ? trafficPalette[car.colorIdx & 3]
            : CHSV((uint8_t)(customHue + (car.colorIdx * 48)), 230, 220);

        float bright = 0.35f + z * 0.65f;
        bodyCol.nscale8_video((uint8_t)(bright * 255.0f));

        int ix = (int)roundf(carX);
        int iy = (int)roundf(carY);

        if (z < 0.30f) {
            // Distant 1px car
            blendPixel(ix, iy, bodyCol, 0.85f);
        } else if (z < 0.68f) {
            // Mid-distance 2px wide car
            blendPixel(ix, iy, bodyCol, 0.95f);
            blendPixel(ix + (carX >= ix ? 1 : -1), iy, bodyCol, 0.65f);
        } else {
            // Close 3x2 car with taillights
            CRGB tailCol = fullColor ? CRGB(255, 25, 45) : CRGB(255, 60, 60);
            blendPixel(ix - 1, iy, tailCol, 0.95f);
            blendPixel(ix,     iy, bodyCol, 1.0f);
            blendPixel(ix + 1, iy, tailCol, 0.95f);
            blendPixel(ix,     iy - 1, bodyCol, 0.85f);
        }
    }

    // 4. Player's Car (positioned near bottom of display)
    const int py = MATRIX_HEIGHT - 2;
    const float pZ = (float)(py - horizonY) * invRoadSpanY;
    const float pHalfW = 1.1f + pZ * ((float)MATRIX_WIDTH * 0.40f);
    const float pOneMinusZ = 1.0f - pZ;
    const float pRoadCenter = cx + roadCurve * pOneMinusZ * pOneMinusZ * ((float)MATRIX_WIDTH * 0.36f)
                                 - playerX * pZ * ((float)MATRIX_WIDTH * 0.14f);
    float px = pRoadCenter + playerX * pHalfW;

    int ipx = (int)floorf(px);
    float frac = px - (float)ipx;

    CRGB playerBody = fullColor ? CRGB(255, 40, 140) : CHSV(customHue, 255, 255);
    CRGB playerRoof = fullColor ? CRGB(0, 235, 255)  : CHSV(customHue + 128, 180, 255);
    CRGB tailLight  = CRGB(255, 30, 30);

    // Subpixel-interpolated 3x2 player car
    blendPixel(ipx - 1, py + 1, tailLight, 1.0f - frac * 0.5f);
    blendPixel(ipx,     py + 1, playerBody, 1.0f);
    blendPixel(ipx + 1, py + 1, tailLight, 0.5f + frac * 0.5f);
    blendPixel(ipx,     py,     playerRoof, 1.0f - frac * 0.4f);
    blendPixel(ipx + 1, py,     playerRoof, 0.4f + frac * 0.6f);
}
