#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Bouncy Ball: A medium-sized, antialiased cartoon ball that flies across the
// panel, elongating in flight, squishing flat against the edges as it gathers
// momentum, shifting to a new vibrant color on each bounce with a subtle trail
// and brief wall-impact flash (optimized for both ESP32-S3 and ESP32-C3).
namespace {

enum BallState : uint8_t {
    STATE_FLYING = 0,
    STATE_SQUISH
};

enum WallSide : uint8_t {
    WALL_LEFT = 0,
    WALL_RIGHT,
    WALL_TOP,
    WALL_BOTTOM
};

static bool initialized = false;
static BallState state = STATE_FLYING;

static float bx = 7.5f;
static float by = 7.5f;
static float vx = 9.0f;
static float vy = 6.5f;
static float nextVx = 9.0f;
static float nextVy = 6.5f;

// Active orientation & squash/stretch semi-axis multipliers
static float axisX = 1.0f;
static float axisY = 0.0f;
static float scaleAlong = 1.0f;
static float scalePerp = 1.0f;

// Wall squish state
static WallSide squishWall = WALL_LEFT;
static float squishT = 0.0f;
static float squishDur = 0.25f;
static float squishAnchorX = 0.0f;
static float squishAnchorY = 0.0f;
static float squishTanVel = 0.0f;  // tangential slide momentum from incoming angle
static float squishTiltIn = 0.0f;  // incoming tilt angle relative to wall normal
static float squishTiltOut = 0.0f; // outgoing launch tilt angle relative to wall normal
static float squishDepth = 0.42f;  // how flat it compresses (0..0.52)

// Impact edge flash
static float impactFlash = 0.0f;
static WallSide impactWall = WALL_LEFT;
static float impactCoord = 7.5f;
static uint8_t impactHue = 0;

// Ball color (slow continuous cycle) & smooth audio
static float huePhase = 0.0f;
static uint8_t ballHue = 8;
static float smoothEnergy = 0.0f;
static float smoothBass = 0.0f;

// Subtle motion trail buffer
static float trailBri[MATRIX_HEIGHT][MATRIX_WIDTH];
static uint8_t trailHue[MATRIX_HEIGHT][MATRIX_WIDTH];

static float getBaseRadius() {
    float minDim = (float)min((int)MATRIX_WIDTH, (int)MATRIX_HEIGHT);
    return max(1.20f, minDim * 0.095f); // ~1.52px radius on 16x16, ~1.43px on 15x17
}

static void initBouncyBall() {
    bx = ((float)MATRIX_WIDTH - 1.0f) * 0.5f;
    by = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;

    float ang = ((float)random(0, 6283)) * 0.001f;
    // Avoid nearly-axis-aligned initial trajectories
    if (fabsf(cosf(ang)) < 0.30f || fabsf(sinf(ang)) < 0.30f) {
        ang += 0.55f;
    }
    float initSpeed = 10.5f;
    vx = cosf(ang) * initSpeed;
    vy = sinf(ang) * initSpeed;
    axisX = cosf(ang);
    axisY = sinf(ang);
    scaleAlong = 1.0f;
    scalePerp = 1.0f;
    state = STATE_FLYING;
    huePhase = (float)random8();
    ballHue = (uint8_t)huePhase;
    impactFlash = 0.0f;

    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            trailBri[y][x] = 0.0f;
            trailHue[y][x] = ballHue;
        }
    }
    initialized = true;
}

static void beginWallSquish(WallSide wall, float baseR, float energy) {
    state = STATE_SQUISH;
    squishWall = wall;
    squishT = 0.0f;
    // Directional physics: incoming normal vs tangential components shape the squish
    float inSpeed = sqrtf(vx * vx + vy * vy);
    float normSpeed = (wall == WALL_LEFT || wall == WALL_RIGHT) ? fabsf(vx) : fabsf(vy);
    float normRatio = (inSpeed > 0.01f) ? constrain(normSpeed / inSpeed, 0.30f, 1.0f) : 0.7f;

    // Expressive cartoon squish; head-on hits compress deeper than glancing hits
    squishDur = constrain(0.21f - energy * 0.07f, 0.13f, 0.22f);
    squishDepth = constrain((0.28f + energy * 0.16f) * (0.65f + 0.45f * normRatio), 0.24f, 0.52f);

    // Carry tangential slide velocity along the wall during contact
    squishTanVel = ((wall == WALL_LEFT || wall == WALL_RIGHT) ? vy : vx) * 0.42f;

    // Reflect velocity & add slight cartoon angle variation so it explores the whole panel
    float rvx = vx;
    float rvy = vy;
    if (wall == WALL_LEFT)   rvx =  fabsf(vx);
    if (wall == WALL_RIGHT)  rvx = -fabsf(vx);
    if (wall == WALL_TOP)    rvy =  fabsf(vy);
    if (wall == WALL_BOTTOM) rvy = -fabsf(vy);

    float outAng = atan2f(rvy, rvx) + ((float)random(-180, 181)) * 0.001f;
    // Ensure outgoing angle always points cleanly away from the wall
    float nx = cosf(outAng);
    float ny = sinf(outAng);
    if (wall == WALL_LEFT   && nx <  0.28f) nx =  0.28f;
    if (wall == WALL_RIGHT  && nx > -0.28f) nx = -0.28f;
    if (wall == WALL_TOP    && ny <  0.28f) ny =  0.28f;
    if (wall == WALL_BOTTOM && ny > -0.28f) ny = -0.28f;

    float nLen = sqrtf(nx * nx + ny * ny);
    if (nLen > 0.001f) {
        nx /= nLen;
        ny /= nLen;
    }

    // Brisk rebound launch speed off the wall; audio boosts launch burst further
    float launchSpeed = 21.0f + energy * 16.0f + smoothBass * 5.0f;
    nextVx = nx * launchSpeed;
    nextVy = ny * launchSpeed;

    // Compute incoming & outgoing oblique tilt angles relative to the wall normal
    // so the ball visibly leans into the impact from its arrival direction and coils into launch
    if (wall == WALL_LEFT) {
        squishTiltIn  = constrain(atan2f(vy, max(0.5f, -vx)) * 0.45f, -0.52f, 0.52f);
        squishTiltOut = constrain(atan2f(nextVy, max(0.5f, nextVx)) * 0.45f, -0.52f, 0.52f);
    } else if (wall == WALL_RIGHT) {
        squishTiltIn  = constrain(atan2f(vy, max(0.5f, vx)) * 0.45f, -0.52f, 0.52f);
        squishTiltOut = constrain(atan2f(nextVy, max(0.5f, -nextVx)) * 0.45f, -0.52f, 0.52f);
    } else if (wall == WALL_TOP) {
        squishTiltIn  = constrain(atan2f(vx, max(0.5f, -vy)) * 0.45f, -0.52f, 0.52f);
        squishTiltOut = constrain(atan2f(nextVx, max(0.5f, nextVy)) * 0.45f, -0.52f, 0.52f);
    } else {
        squishTiltIn  = constrain(atan2f(vx, max(0.5f, vy)) * 0.45f, -0.52f, 0.52f);
        squishTiltOut = constrain(atan2f(nextVx, max(0.5f, -nextVy)) * 0.45f, -0.52f, 0.52f);
    }

    // Anchor center along the tangent axis; normal axis will press flush against the wall edge
    squishAnchorX = constrain(bx, baseR * 0.75f, (float)(MATRIX_WIDTH - 1) - baseR * 0.75f);
    squishAnchorY = constrain(by, baseR * 0.75f, (float)(MATRIX_HEIGHT - 1) - baseR * 0.75f);

    // Trigger brief wall-edge impact flash in current slowly-cycling hue
    impactFlash = 0.72f + energy * 0.28f;
    impactWall = wall;
    impactCoord = (wall == WALL_LEFT || wall == WALL_RIGHT) ? squishAnchorY : squishAnchorX;
    impactHue = ballHue;
}

} // namespace

void drawBouncyBall() {
    if (!initialized) {
        initBouncyBall();
    }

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
        float bass = constrain((bands[0] + bands[1]) * 0.50f, 0.0f, 1.0f);
        float midHigh = constrain((bands[2] + bands[3]) * 0.50f, 0.0f, 1.0f);
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 2600.0f, 0.0f, 1.0f);
        float raw = constrain(bass * 0.50f + midHigh * 0.22f + envNorm * 0.28f, 0.0f, 1.0f);

        smoothBass += (bass - smoothBass) * min(1.0f, dt * 11.0f);
        float alpha = (raw > smoothEnergy) ? min(1.0f, dt * 10.0f) : min(1.0f, dt * 3.0f);
        smoothEnergy += (raw - smoothEnergy) * alpha;
    } else {
        smoothBass *= max(0.0f, 1.0f - dt * 3.0f);
        smoothEnergy *= max(0.0f, 1.0f - dt * 3.0f);
    }

    const float baseR = getBaseRadius();
    const float maxX = (float)(MATRIX_WIDTH - 1);
    const float maxY = (float)(MATRIX_HEIGHT - 1);

    // Slowly cycle ball color continuously over time (~34s per full spectrum)
    huePhase += dt * 7.5f;
    if (huePhase >= 256.0f) huePhase -= 256.0f;
    ballHue = (uint8_t)huePhase;

    // Decay subtle motion trail & impact flash (linear decay, zero expf for ESP32-C3)
    float trailDecay = max(0.0f, 1.0f - dt * 9.5f);
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            trailBri[y][x] *= trailDecay;
        }
    }
    if (impactFlash > 0.0f) {
        impactFlash = max(0.0f, impactFlash - dt * 5.2f);
    }

    // Update cartoon physics
    if (state == STATE_FLYING) {
        // Decelerate smoothly across the panel after a brisk wall rebound, with a floor so it never stalls
        float curSpeed = sqrtf(vx * vx + vy * vy);
        float minSpeed = 5.5f + smoothEnergy * 3.5f;
        if (curSpeed > 0.01f) {
            float drag = max(0.0f, 1.0f - dt * 2.2f);
            float newSpeed = max(minSpeed, curSpeed * drag);
            float ratio = newSpeed / curSpeed;
            vx *= ratio;
            vy *= ratio;
            curSpeed = newSpeed;
            axisX = vx / curSpeed;
            axisY = vy / curSpeed;
        }

        bx += vx * dt;
        by += vy * dt;

        // Stay round at normal speeds; only elongate when moving fast
        float fastNorm = constrain((curSpeed - 14.0f) / 15.0f, 0.0f, 1.0f);
        float targetStretch = 1.0f + fastNorm * (0.48f + smoothEnergy * 0.18f);
        float spring = min(1.0f, dt * 12.0f);
        scaleAlong += (targetStretch - scaleAlong) * spring;
        scalePerp = 1.0f / max(0.65f, scaleAlong);

        // Compute effective axis-aligned half-extents for crisp edge contact
        float rx = baseR * scaleAlong;
        float ry = baseR * scalePerp;
        float halfX = sqrtf((rx * axisX) * (rx * axisX) + (ry * axisY) * (ry * axisY));
        float halfY = sqrtf((rx * axisY) * (rx * axisY) + (ry * axisX) * (ry * axisX));

        // Edge bounds (-0.35 to max+0.35 lets the antialiased rim kiss the outer pixel cleanly)
        if (bx - halfX <= -0.35f && vx < 0.0f) {
            beginWallSquish(WALL_LEFT, baseR, smoothEnergy);
        } else if (bx + halfX >= maxX + 0.35f && vx > 0.0f) {
            beginWallSquish(WALL_RIGHT, baseR, smoothEnergy);
        } else if (by - halfY <= -0.35f && vy < 0.0f) {
            beginWallSquish(WALL_TOP, baseR, smoothEnergy);
        } else if (by + halfY >= maxY + 0.35f && vy > 0.0f) {
            beginWallSquish(WALL_BOTTOM, baseR, smoothEnergy);
        }
    }

    if (state == STATE_SQUISH) {
        squishT += dt / squishDur;
        if (squishT >= 1.0f) {
            // Launch off the wall with gathered momentum; only stretch if launching fast
            vx = nextVx;
            vy = nextVy;
            float spd = sqrtf(vx * vx + vy * vy);
            if (spd > 0.01f) {
                axisX = vx / spd;
                axisY = vy / spd;
            }
            float launchFast = constrain((spd - 14.0f) / 15.0f, 0.0f, 1.0f);
            scaleAlong = 1.0f + launchFast * (0.42f + smoothEnergy * 0.18f);
            scalePerp = 1.0f / scaleAlong;
            state = STATE_FLYING;
        } else {
            // Smooth parabolic compression curve: peaks at squishT = 0.5 (flattest), rebounds to 1.0
            float compress = sinf(squishT * 3.14159265f);
            float scaleNormal = 1.0f - squishDepth * compress;
            float scaleTangent = 1.0f / max(0.45f, scaleNormal);

            // Tilt axis from incoming impact direction -> flat at peak compression -> outgoing launch direction
            float tiltAng = (squishT < 0.5f)
                                ? (squishTiltIn * (1.0f - squishT * 2.0f))
                                : (squishTiltOut * ((squishT - 0.5f) * 2.0f));
            float ct = cosf(tiltAng);
            float st = sinf(tiltAng);

            // Gentle damped tangential slide along the wall carrying incoming momentum
            float slideFactor = max(0.0f, 1.0f - squishT * 0.85f);
            float slideStep = squishTanVel * slideFactor * dt;

            if (squishWall == WALL_LEFT || squishWall == WALL_RIGHT) {
                axisX = ct;
                axisY = (squishWall == WALL_LEFT) ? -st : st;
                scaleAlong = scaleNormal;
                scalePerp = scaleTangent;
                float rNorm = baseR * scaleNormal;
                squishAnchorY = constrain(squishAnchorY + slideStep, baseR * 0.75f, maxY - baseR * 0.75f);
                bx = (squishWall == WALL_LEFT) ? (rNorm - 0.35f) : (maxX + 0.35f - rNorm);
                by = squishAnchorY;
            } else {
                axisX = (squishWall == WALL_TOP) ? -st : st;
                axisY = ct;
                scaleAlong = scaleNormal;
                scalePerp = scaleTangent;
                float rNorm = baseR * scaleNormal;
                squishAnchorX = constrain(squishAnchorX + slideStep, baseR * 0.75f, maxX - baseR * 0.75f);
                bx = squishAnchorX;
                by = (squishWall == WALL_TOP) ? (rNorm - 0.35f) : (maxY + 0.35f - rNorm);
            }
        }
    }

    // Precompute ellipse rendering constants outside per-pixel loop (zero sqrtf per pixel!)
    const float rx = baseR * scaleAlong;
    const float ry = baseR * scalePerp;
    const float invRx = 1.0f / max(0.5f, rx);
    const float invRy = 1.0f / max(0.5f, ry);
    const float aaWidth = 0.52f / max(0.75f, min(rx, ry));
    const float e2In = max(0.05f, (1.0f - aaWidth * 0.45f) * (1.0f - aaWidth * 0.45f));
    const float e2Out = (1.0f + aaWidth) * (1.0f + aaWidth);
    const float invAaSpan = 1.0f / max(0.01f, e2Out - e2In);

    const uint8_t activeHue = fullColor ? ballHue : customHue;
    const uint8_t flashHue = fullColor ? impactHue : customHue;
    const bool stampTrail = (state == STATE_FLYING);

    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        float dy = (float)y - by;
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            float dx = (float)x - bx;

            // Project pixel offset into ball's oriented local frame
            float lu =  dx * axisX + dy * axisY;
            float lv = -dx * axisY + dy * axisX;
            float nx = lu * invRx;
            float ny = lv * invRy;
            float e2 = nx * nx + ny * ny;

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
                else if (impactWall == WALL_TOP)    { wallDist = (float)y;        alongDist = (float)x - impactCoord; }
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

            // 3. Antialiased glossy cartoon ball layer
            if (e2 < e2Out) {
                float alpha = 1.0f;
                if (e2 > e2In) {
                    float t = 1.0f - (e2 - e2In) * invAaSpan;
                    alpha = t * t * (3.0f - 2.0f * t);
                }

                // Stamp a soft wake into the trail buffer while flying
                if (stampTrail && alpha > 0.25f) {
                    float stamp = alpha * (0.24f + smoothEnergy * 0.10f);
                    if (stamp > trailBri[y][x]) {
                        trailBri[y][x] = stamp;
                        trailHue[y][x] = ballHue;
                    }
                }

                // 3D cartoon shading: gentle spherical limb darkening + crisp upper-left glossy shine
                float shade = constrain(1.0f - e2 * 0.34f, 0.45f, 1.0f);
                // Specular highlight fixed to upper-left in screen space so the light source feels stable
                float sx = dx * (1.0f / max(0.8f, baseR)) + 0.34f;
                float sy = dy * (1.0f / max(0.8f, baseR)) + 0.34f;
                float sd2 = sx * sx + sy * sy;
                float spec = 0.0f;
                if (sd2 < 0.28f) {
                    float sp = 1.0f - sd2 * (1.0f / 0.28f);
                    spec = sp * sp;
                }

                uint8_t sat = (uint8_t)constrain((int)(242.0f - spec * 195.0f), 30, 245);
                uint8_t val = (uint8_t)constrain((int)((shade * 225.0f + spec * 60.0f)), 0, 255);
                CRGB ballCol = CHSV(activeHue, sat, val);

                // Alpha-composite antialiased ball over trail/flash background
                float invA = 1.0f - alpha;
                outCol.r = (uint8_t)constrain((int)(ballCol.r * alpha + outCol.r * invA), 0, 255);
                outCol.g = (uint8_t)constrain((int)(ballCol.g * alpha + outCol.g * invA), 0, 255);
                outCol.b = (uint8_t)constrain((int)(ballCol.b * alpha + outCol.b * invA), 0, 255);
            }

            leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = outCol;
        }
    }
}
