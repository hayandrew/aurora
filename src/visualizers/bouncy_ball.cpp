#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Bouncing Balls: Two glossy, antialiased balls with realistic Newtonian gravity,
// parabolic arcs, elastic floor/wall/ball-to-ball collisions, damped spring
// squash-and-stretch, distinct slowly-cycling colors, and subtle motion trails.
// (y = 0 is the floor, y = MATRIX_HEIGHT - 1 is the ceiling.)
namespace {

enum WallSide : uint8_t {
    WALL_LEFT = 0,
    WALL_RIGHT,
    WALL_TOP,
    WALL_BOTTOM
};

static constexpr int NUM_BALLS = 2;

struct Ball {
    float x, y;
    float vx, vy;
    float impactSquash;
    float impactSquashVel;
    float impactNormX;
    float impactNormY;
    float axisX, axisY;
    float scaleAlong, scalePerp;
    float renderX, renderY;
    float rx, ry;
    float invRx, invRy;
    float e2In, e2Out, invAaSpan;
    float curSpeed;
    float huePhase;
    uint8_t hue;
    float lowEnergyTimer;
};

static bool initialized = false;
static Ball balls[NUM_BALLS];

// Impact edge flash
static float impactFlash = 0.0f;
static WallSide impactWall = WALL_BOTTOM;
static float impactCoord = 7.5f;
static uint8_t impactHue = 0;

// Smooth audio state
static float smoothEnergy = 0.0f;
static float smoothBass = 0.0f;
static float prevBass = 0.0f;

// Subtle motion trail buffer
static float trailBri[MATRIX_HEIGHT][MATRIX_WIDTH];
static uint8_t trailHue[MATRIX_HEIGHT][MATRIX_WIDTH];

static inline float randFloat(float lo, float hi) {
    return lo + ((float)random(0, 1001) * 0.001f) * (hi - lo);
}

static float getBaseRadius() {
    float minDim = (float)min((int)MATRIX_WIDTH, (int)MATRIX_HEIGHT);
    return max(1.00f, minDim * 0.078f); // ~1.25px radius on 16x16, ~1.17px on 15x17
}

static void triggerWallImpact(Ball& b, WallSide wall, float normalSpeed, float coord) {
    float strength = constrain((normalSpeed - 3.0f) / 22.0f, 0.0f, 1.0f);
    if (strength <= 0.02f) return;

    if (wall == WALL_LEFT || wall == WALL_RIGHT) {
        b.impactNormX = 1.0f;
        b.impactNormY = 0.0f;
    } else {
        b.impactNormX = 0.0f;
        b.impactNormY = 1.0f;
    }

    b.impactSquash = min(0.32f, strength * 0.32f);
    b.impactSquashVel = -strength * 2.1f;

    if (strength * 0.85f >= impactFlash * 0.7f) {
        impactFlash = max(impactFlash, strength * 0.82f);
        impactWall = wall;
        impactCoord = coord;
        impactHue = b.hue;
    }
}

static void tossBall(Ball& b, float energyBoost) {
    // Scale upward speed by MATRIX_HEIGHT so apex reaches ~60%-88% of panel height on both 16x16 and 15x17
    float upSpeed = (float)MATRIX_HEIGHT * randFloat(1.75f, 2.12f) * (1.0f + energyBoost * 0.15f);
    float sideSpeed = (float)MATRIX_WIDTH * randFloat(0.45f, 0.90f);
    float dir = (b.vx >= 0.0f) ? 1.0f : -1.0f;
    if (random(0, 100) < 40) dir = -dir;

    b.vx = dir * sideSpeed;
    b.vy = upSpeed;
    b.lowEnergyTimer = 0.0f;
}

static void initBouncyBall() {
    uint8_t baseHue = random8();
    for (int i = 0; i < NUM_BALLS; i++) {
        Ball& b = balls[i];
        b.x = ((float)MATRIX_WIDTH - 1.0f) * (i == 0 ? 0.32f : 0.68f);
        b.y = ((float)MATRIX_HEIGHT - 1.0f) * (i == 0 ? 0.74f : 0.56f);
        b.vx = (i == 0 ? 1.0f : -1.0f) * randFloat(7.0f, 11.5f);
        b.vy = (i == 0) ? randFloat(-1.0f, 3.0f) : randFloat(2.0f, 6.0f);
        b.impactSquash = 0.0f;
        b.impactSquashVel = 0.0f;
        b.impactNormX = 0.0f;
        b.impactNormY = 1.0f;
        b.axisX = 1.0f;
        b.axisY = 0.0f;
        b.scaleAlong = 1.0f;
        b.scalePerp = 1.0f;
        b.huePhase = (float)((uint8_t)(baseHue + i * 128));
        b.hue = (uint8_t)b.huePhase;
        b.lowEnergyTimer = 0.0f;
    }

    impactFlash = 0.0f;
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            trailBri[y][x] = 0.0f;
            trailHue[y][x] = balls[0].hue;
        }
    }
    initialized = true;
}

} // namespace

void drawBouncyBall() {
    if (!initialized) {
        initBouncyBall();
    }

    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.06f) dt = 0.016f;
    lastMs = nowMs;

    bool animated = LEDManager::isAnimatedMode();
    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    // Smooth audio state (only applied on actual wall or ball-to-ball collisions)
    if (!animated) {
        float* bands = AudioProcessor::getFrequencyBands();
        float bass = constrain((bands[0] + bands[1]) * 0.50f, 0.0f, 1.0f);
        float midHigh = constrain((bands[2] + bands[3]) * 0.50f, 0.0f, 1.0f);
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 2600.0f, 0.0f, 1.0f);
        float raw = constrain(bass * 0.50f + midHigh * 0.22f + envNorm * 0.28f, 0.0f, 1.0f);
        prevBass = bass;

        smoothBass += (bass - smoothBass) * min(1.0f, dt * 11.0f);
        float alpha = (raw > smoothEnergy) ? min(1.0f, dt * 10.0f) : min(1.0f, dt * 3.0f);
        smoothEnergy += (raw - smoothEnergy) * alpha;
    } else {
        smoothBass *= max(0.0f, 1.0f - dt * 3.0f);
        smoothEnergy *= max(0.0f, 1.0f - dt * 3.0f);
        prevBass = 0.0f;
    }

    const float baseR = getBaseRadius();
    const float maxX = (float)(MATRIX_WIDTH - 1);
    const float maxY = (float)(MATRIX_HEIGHT - 1);
    const float minBoundX = baseR - 0.30f;
    const float maxBoundX = maxX + 0.30f - baseR;
    const float minBoundY = baseR - 0.30f;
    const float maxBoundY = maxY + 0.30f - baseR;

    // Slowly cycle shared hue phase; lock ball 1 to the opposite hue (+128) so they are never the same color
    balls[0].huePhase += dt * 7.5f;
    if (balls[0].huePhase >= 256.0f) balls[0].huePhase -= 256.0f;
    balls[0].hue = (uint8_t)balls[0].huePhase;
    balls[1].hue = (uint8_t)(balls[0].hue + 128);
    balls[1].huePhase = (float)balls[1].hue;

    // Decay subtle motion trail & impact flash
    float trailDecay = max(0.0f, 1.0f - dt * 10.0f);
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            trailBri[y][x] *= trailDecay;
        }
    }
    if (impactFlash > 0.0f) {
        impactFlash = max(0.0f, impactFlash - dt * 5.5f);
    }

    // --- Realistic Newtonian Physics (2 substeps; speed-ups ONLY occur on wall or ball collisions) ---
    const float gravity = (float)MATRIX_HEIGHT * 2.55f;
    const float airDrag = 0.12f;
    const float floorRestitution = 0.87f;
    const float wallRestitution = 0.90f;
    const float ballRestitution = 0.92f;
    const float floorFriction = 0.965f;
    const float maxSpeedAxis = (float)MATRIX_HEIGHT * 2.35f;

    const float dynWallRest = animated
        ? wallRestitution
        : constrain(wallRestitution + smoothEnergy * 0.22f + smoothBass * 0.14f, wallRestitution, 1.20f);
    const float dynBallRest = animated
        ? ballRestitution
        : constrain(ballRestitution + smoothEnergy * 0.26f + smoothBass * 0.18f, ballRestitution, 1.26f);

    const int substeps = 2;
    const float subDt = dt * 0.5f;
    const float minSep = baseR * 2.0f;
    const float minSep2 = minSep * minSep;

    for (int step = 0; step < substeps; step++) {
        float dragMul = max(0.0f, 1.0f - airDrag * subDt);
        for (int i = 0; i < NUM_BALLS; i++) {
            Ball& b = balls[i];
            b.vy -= gravity * subDt;
            b.vx *= dragMul;
            b.vy *= dragMul;
            b.x += b.vx * subDt;
            b.y += b.vy * subDt;

            // Floor bounce (y = 0) — only place a settled/low-energy ball can re-launch
            if (b.y <= minBoundY) {
                b.y = minBoundY;
                if (b.vy < 0.0f) {
                    float impactSpd = -b.vy;
                    triggerWallImpact(b, WALL_BOTTOM, impactSpd, b.x);
                    float dynRestitution = floorRestitution;
                    if (!animated) {
                        dynRestitution = constrain(floorRestitution + smoothEnergy * 0.25f + smoothBass * 0.18f, floorRestitution, 1.20f);
                    }
                    float reboundVy = impactSpd * dynRestitution;
                    if (!animated && (smoothEnergy > 0.08f || smoothBass > 0.10f)) {
                        float audioFloorVy = (float)MATRIX_HEIGHT * (smoothEnergy * 1.15f + smoothBass * 1.05f);
                        reboundVy = max(reboundVy, audioFloorVy);
                    }
                    b.vy = min(maxSpeedAxis, reboundVy);
                    b.vx *= floorFriction;
                    if (fabsf(b.vy) < 1.8f) b.vy = 0.0f;
                }
                // Re-toss strictly while resting on the floor (never in midair)
                if (b.lowEnergyTimer > (0.42f + i * 0.16f)) {
                    tossBall(b, smoothEnergy);
                    triggerWallImpact(b, WALL_BOTTOM, b.vy * 0.7f, b.x);
                }
            }
            // Ceiling bounce (y = MATRIX_HEIGHT - 1)
            if (b.y >= maxBoundY) {
                b.y = maxBoundY;
                if (b.vy > 0.0f) {
                    triggerWallImpact(b, WALL_TOP, b.vy, b.x);
                    b.vy = -min(maxSpeedAxis, b.vy * dynWallRest);
                }
            }
            // Left wall bounce
            if (b.x <= minBoundX) {
                b.x = minBoundX;
                if (b.vx < 0.0f) {
                    triggerWallImpact(b, WALL_LEFT, -b.vx, b.y);
                    b.vx = min(maxSpeedAxis, -b.vx * dynWallRest);
                }
            }
            // Right wall bounce
            if (b.x >= maxBoundX) {
                b.x = maxBoundX;
                if (b.vx > 0.0f) {
                    triggerWallImpact(b, WALL_RIGHT, b.vx, b.y);
                    b.vx = -min(maxSpeedAxis, b.vx * dynWallRest);
                }
            }
        }

        // Elastic ball-to-ball collision (speeds up with sound on impact)
        Ball& a = balls[0];
        Ball& b = balls[1];
        float dx = b.x - a.x;
        float dy = b.y - a.y;
        float d2 = dx * dx + dy * dy;
        if (d2 < minSep2 && d2 > 0.0001f) {
            float dist = sqrtf(d2);
            float nx = dx / dist;
            float ny = dy / dist;

            // Separate overlap equally
            float overlap = (minSep - dist) * 0.5f;
            a.x -= nx * overlap;
            a.y -= ny * overlap;
            b.x += nx * overlap;
            b.y += ny * overlap;

            // Relative velocity along collision normal
            float rvx = b.vx - a.vx;
            float rvy = b.vy - a.vy;
            float relNorm = rvx * nx + rvy * ny;
            if (relNorm < 0.0f) {
                float imp = -(1.0f + dynBallRest) * relNorm * 0.5f;
                a.vx = constrain(a.vx - imp * nx, -maxSpeedAxis, maxSpeedAxis);
                a.vy = constrain(a.vy - imp * ny, -maxSpeedAxis, maxSpeedAxis);
                b.vx = constrain(b.vx + imp * nx, -maxSpeedAxis, maxSpeedAxis);
                b.vy = constrain(b.vy + imp * ny, -maxSpeedAxis, maxSpeedAxis);

                // Subtle elastic squash along collision axis
                float strength = constrain((-relNorm - 3.0f) / 22.0f, 0.0f, 1.0f);
                if (strength > 0.05f) {
                    a.impactNormX = nx; a.impactNormY = ny;
                    a.impactSquash = min(0.26f, strength * 0.26f);
                    a.impactSquashVel = -strength * 1.8f;

                    b.impactNormX = nx; b.impactNormY = ny;
                    b.impactSquash = min(0.26f, strength * 0.26f);
                    b.impactSquashVel = -strength * 1.8f;
                }
            }
        }
    }

    // Per-ball energy tracking (re-toss only triggers on floor contact above), spring squash, and render precompute
    const float lowThreshold = gravity * ((float)MATRIX_HEIGHT * 0.22f);
    for (int i = 0; i < NUM_BALLS; i++) {
        Ball& b = balls[i];
        float heightAboveFloor = max(0.0f, b.y - minBoundY);
        float speed2 = b.vx * b.vx + b.vy * b.vy;
        float mechEnergy = 0.5f * speed2 + gravity * heightAboveFloor;

        if (mechEnergy < lowThreshold) {
            b.lowEnergyTimer += dt;
        } else {
            b.lowEnergyTimer = 0.0f;
        }

        // Damped spring squash-and-stretch
        float springForce = -b.impactSquash * 190.0f - b.impactSquashVel * 14.0f;
        b.impactSquashVel += springForce * dt;
        b.impactSquash += b.impactSquashVel * dt;
        b.impactSquash = constrain(b.impactSquash, -0.16f, 0.34f);

        b.curSpeed = sqrtf(speed2);
        if (fabsf(b.impactSquash) > 0.025f) {
            b.axisX = b.impactNormX;
            b.axisY = b.impactNormY;
            b.scaleAlong = 1.0f - b.impactSquash;
            b.scalePerp = 1.0f / max(0.64f, b.scaleAlong);
        } else {
            if (b.curSpeed > 0.1f) {
                b.axisX = b.vx / b.curSpeed;
                b.axisY = b.vy / b.curSpeed;
            }
            float fastNorm = constrain((b.curSpeed - 14.0f) / 22.0f, 0.0f, 1.0f);
            b.scaleAlong = 1.0f + fastNorm * 0.20f;
            b.scalePerp = 1.0f / b.scaleAlong;
        }

        b.rx = baseR * b.scaleAlong;
        b.ry = baseR * b.scalePerp;
        b.renderX = b.x;
        b.renderY = b.y;
        if (fabsf(b.impactSquash) > 0.025f) {
            if (fabsf(b.impactNormY) > 0.5f && b.y <= minBoundY + 0.8f) {
                b.renderY = b.rx - 0.30f;
            } else if (fabsf(b.impactNormY) > 0.5f && b.y >= maxBoundY - 0.8f) {
                b.renderY = maxY + 0.30f - b.rx;
            } else if (fabsf(b.impactNormX) > 0.5f && b.x <= minBoundX + 0.8f) {
                b.renderX = b.rx - 0.30f;
            } else if (fabsf(b.impactNormX) > 0.5f && b.x >= maxBoundX - 0.8f) {
                b.renderX = maxX + 0.30f - b.rx;
            }
        }

        b.invRx = 1.0f / max(0.45f, b.rx);
        b.invRy = 1.0f / max(0.45f, b.ry);
        float aaWidth = 0.52f / max(0.68f, min(b.rx, b.ry));
        b.e2In = max(0.05f, (1.0f - aaWidth * 0.45f) * (1.0f - aaWidth * 0.45f));
        b.e2Out = (1.0f + aaWidth) * (1.0f + aaWidth);
        b.invAaSpan = 1.0f / max(0.01f, b.e2Out - b.e2In);
    }

    const uint8_t flashHue = fullColor ? impactHue : customHue;
    const float invBaseR = 1.0f / max(0.75f, baseR);

    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            // 1. Background layer: subtle soft motion trail
            CRGB outCol = CRGB::Black;
            float tb = trailBri[y][x];
            if (tb > 0.015f) {
                uint8_t th = fullColor ? trailHue[y][x] : customHue;
                outCol = CHSV(th, 225, (uint8_t)constrain((int)(tb * 255.0f), 0, 255));
            }

            // 2. Wall-edge impact flash layer
            if (impactFlash > 0.02f) {
                float wallDist = 99.0f;
                float alongDist = 99.0f;
                if (impactWall == WALL_LEFT)        { wallDist = (float)x;        alongDist = (float)y - impactCoord; }
                else if (impactWall == WALL_RIGHT)  { wallDist = maxX - (float)x; alongDist = (float)y - impactCoord; }
                else if (impactWall == WALL_BOTTOM) { wallDist = (float)y;        alongDist = (float)x - impactCoord; }
                else                                { wallDist = maxY - (float)y; alongDist = (float)x - impactCoord; }

                if (wallDist <= 1.5f) {
                    float d2 = wallDist * wallDist * 1.4f + alongDist * alongDist * 0.14f;
                    if (d2 < 1.6f) {
                        float f = 1.0f - d2 * 0.625f;
                        float flashVal = (f * f) * impactFlash * 0.85f;
                        uint8_t fs = (uint8_t)constrain((int)(220.0f - flashVal * 150.0f), 50, 220);
                        uint8_t fv = (uint8_t)constrain((int)(flashVal * 255.0f), 0, 255);
                        outCol += CHSV(flashHue, fs, fv);
                    }
                }
            }

            // 3. Antialiased glossy balls layer
            for (int i = 0; i < NUM_BALLS; i++) {
                const Ball& b = balls[i];
                float dx = (float)x - b.renderX;
                float dy = (float)y - b.renderY;

                float lu =  dx * b.axisX + dy * b.axisY;
                float lv = -dx * b.axisY + dy * b.axisX;
                float nx = lu * b.invRx;
                float ny = lv * b.invRy;
                float e2 = nx * nx + ny * ny;

                if (e2 < b.e2Out) {
                    float alpha = 1.0f;
                    if (e2 > b.e2In) {
                        float t = 1.0f - (e2 - b.e2In) * b.invAaSpan;
                        alpha = t * t * (3.0f - 2.0f * t);
                    }

                    uint8_t activeHue = fullColor ? b.hue : (uint8_t)(customHue + i * 128);

                    if (b.curSpeed > 4.0f && alpha > 0.25f) {
                        float stamp = alpha * (0.20f + smoothEnergy * 0.10f);
                        if (stamp > trailBri[y][x]) {
                            trailBri[y][x] = stamp;
                            trailHue[y][x] = activeHue;
                        }
                    }

                    float shade = constrain(1.0f - e2 * 0.34f, 0.45f, 1.0f);
                    float sx = dx * invBaseR + 0.34f;
                    float sy = dy * invBaseR - 0.34f;
                    float sd2 = sx * sx + sy * sy;
                    float spec = 0.0f;
                    if (sd2 < 0.28f) {
                        float sp = 1.0f - sd2 * (1.0f / 0.28f);
                        spec = sp * sp;
                    }

                    uint8_t sat = (uint8_t)constrain((int)(242.0f - spec * 195.0f), 30, 245);
                    uint8_t val = (uint8_t)constrain((int)(shade * 225.0f + spec * 60.0f), 0, 255);
                    CRGB ballCol = CHSV(activeHue, sat, val);

                    float invA = 1.0f - alpha;
                    outCol.r = (uint8_t)constrain((int)(ballCol.r * alpha + outCol.r * invA), 0, 255);
                    outCol.g = (uint8_t)constrain((int)(ballCol.g * alpha + outCol.g * invA), 0, 255);
                    outCol.b = (uint8_t)constrain((int)(ballCol.b * alpha + outCol.b * invA), 0, 255);
                }
            }

            leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = outCol;
        }
    }
}
