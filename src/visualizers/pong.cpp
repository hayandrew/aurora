#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include <math.h>

// ============================================================================
// Pong: Autonomous retro arcade Pong
// - Two subpixel-smooth paddles rally a glowing ball back and forth across
//   a dashed center net, with subtle impact flashes and a short ball trail.
// - Every once in a while (after a randomized rally length), a paddle
//   misjudges the return and misses, triggering a brief goal flash before
//   serving the next point.
// - Matrix-size agnostic (MATRIX_WIDTH x MATRIX_HEIGHT) and ESP32-C3 friendly.
// ============================================================================

namespace {

enum PongState {
    STATE_PLAYING,
    STATE_GOAL_FLASH,
    STATE_SERVE_PAUSE
};

static constexpr int TRAIL_LEN = 5;

static bool initialized = false;
static unsigned long lastMs = 0;

static PongState state = STATE_SERVE_PAUSE;
static float stateTimer = 0.0f;

static float ballX = 0.0f, ballY = 0.0f;
static float ballVx = 0.0f, ballVy = 0.0f;
static float trailX[TRAIL_LEN];
static float trailY[TRAIL_LEN];
static float trailTimer = 0.0f;

static float leftY = 0.0f;
static float rightY = 0.0f;
static float leftHitFlash = 0.0f;
static float rightHitFlash = 0.0f;

static int rallyCount = 0;
static int missAtRally = 6;
static float missOffset = 0.0f; // Intentional offset applied when a miss is due
static int lastScorer = 0;      // -1 = left scored, +1 = right scored
static int serveDir = 1;        // +1 = serve right, -1 = serve left

static inline float randFloat(float lo, float hi) {
    return lo + ((float)random(0, 1001) * 0.001f) * (hi - lo);
}

static inline void blendPixel8(int x, int y, const CRGB& c, uint8_t alpha) {
    if (x < 0 || x >= MATRIX_WIDTH || y < 0 || y >= MATRIX_HEIGHT || alpha == 0) return;
    CRGB& dst = leds[getLEDIndex((uint8_t)x, (uint8_t)y)];
    dst = blend(dst, c, alpha);
}

static inline void addPixelScaled(int x, int y, const CRGB& c, uint8_t scale) {
    if (x < 0 || x >= MATRIX_WIDTH || y < 0 || y >= MATRIX_HEIGHT || scale == 0) return;
    CRGB sc = c;
    sc.nscale8_video(scale);
    leds[getLEDIndex((uint8_t)x, (uint8_t)y)] += sc;
}

static void resetServe(int dir) {
    const float cx = ((float)MATRIX_WIDTH - 1.0f) * 0.5f;
    const float cy = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;

    ballX = cx;
    ballY = cy + randFloat(-2.0f, 2.0f);

    float baseSpeed = (float)MATRIX_WIDTH * 0.68f;
    ballVx = (float)dir * baseSpeed;
    ballVy = randFloat(-baseSpeed * 0.65f, baseSpeed * 0.65f);
    if (fabsf(ballVy) < baseSpeed * 0.22f) {
        ballVy = (ballVy >= 0.0f ? 1.0f : -1.0f) * baseSpeed * 0.30f;
    }

    for (int i = 0; i < TRAIL_LEN; i++) {
        trailX[i] = ballX;
        trailY[i] = ballY;
    }

    rallyCount = 0;
    // Miss occasionally after 5 to 11 hits
    missAtRally = (int)random(5, 12);
    missOffset = (random(0, 2) == 0 ? -1.0f : 1.0f) * randFloat(3.4f, 4.8f);

    state = STATE_SERVE_PAUSE;
    stateTimer = 0.45f;
}

static void initPong() {
    const float cy = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;
    leftY = cy;
    rightY = cy;
    leftHitFlash = 0.0f;
    rightHitFlash = 0.0f;
    serveDir = (random(0, 2) == 0) ? -1 : 1;
    resetServe(serveDir);
    initialized = true;
    lastMs = millis();
}

static void drawSubpixelPaddle(int px, float centerY, float halfH, const CRGB& baseCol, float flash) {
    CRGB col = baseCol;
    if (flash > 0.01f) {
        col = blend(baseCol, CRGB::White, (uint8_t)constrain((int)(flash * 210.0f), 0, 255));
    }

    float yTop = centerY - halfH;
    float yBot = centerY + halfH;
    int minY = max(0, (int)floorf(yTop));
    int maxY = min((int)MATRIX_HEIGHT - 1, (int)ceilf(yBot));

    for (int y = minY; y <= maxY; y++) {
        float covTop = constrain((float)(y + 1) - yTop, 0.0f, 1.0f);
        float covBot = constrain(yBot - (float)y, 0.0f, 1.0f);
        float cov = min(covTop, covBot);
        if (cov > 0.01f) {
            blendPixel8(px, y, col, (uint8_t)(cov * 255.0f));
        }
    }
}

static void drawSubpixelDot(float fx, float fy, const CRGB& col, float intensity) {
    int ix = (int)floorf(fx);
    int iy = (int)floorf(fy);
    float dx = fx - (float)ix;
    float dy = fy - (float)iy;

    uint8_t w00 = (uint8_t)constrain((int)((1.0f - dx) * (1.0f - dy) * intensity * 255.0f), 0, 255);
    uint8_t w10 = (uint8_t)constrain((int)(dx * (1.0f - dy) * intensity * 255.0f), 0, 255);
    uint8_t w01 = (uint8_t)constrain((int)((1.0f - dx) * dy * intensity * 255.0f), 0, 255);
    uint8_t w11 = (uint8_t)constrain((int)(dx * dy * intensity * 255.0f), 0, 255);

    addPixelScaled(ix,     iy,     col, w00);
    addPixelScaled(ix + 1, iy,     col, w10);
    addPixelScaled(ix,     iy + 1, col, w01);
    addPixelScaled(ix + 1, iy + 1, col, w11);
}

} // namespace

void drawPong() {
    if (!initialized) {
        initPong();
    }

    unsigned long now = millis();
    float dt = (float)(now - lastMs) * 0.001f;
    lastMs = now;
    dt = constrain(dt, 0.001f, 0.05f);

    const bool fullColor = LEDManager::isActiveFullColor();
    const uint8_t customHue = LEDManager::getActiveHue();

    float audioBoost = 0.0f;
    if (!LEDManager::isAnimatedMode()) {
        audioBoost = constrain(AudioProcessor::getVolumeEnvelope() * 0.45f, 0.0f, 0.45f);
    }

    const int leftPaddleX = 1;
    const int rightPaddleX = MATRIX_WIDTH - 2;
    const float paddleHalfH = max(1.35f, (float)MATRIX_HEIGHT * 0.115f);
    const float minPaddleY = paddleHalfH;
    const float maxPaddleY = (float)(MATRIX_HEIGHT - 1) - paddleHalfH;
    const float cy = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;

    leftHitFlash = max(0.0f, leftHitFlash - dt * 3.8f);
    rightHitFlash = max(0.0f, rightHitFlash - dt * 3.8f);

    // --- State Machine & Physics ---
    if (state == STATE_SERVE_PAUSE) {
        stateTimer -= dt;
        // Gently return paddles toward center
        leftY += (cy - leftY) * min(1.0f, dt * 4.0f);
        rightY += (cy - rightY) * min(1.0f, dt * 4.0f);
        if (stateTimer <= 0.0f) {
            state = STATE_PLAYING;
        }
    } else if (state == STATE_GOAL_FLASH) {
        stateTimer -= dt;
        if (stateTimer <= 0.0f) {
            serveDir = -lastScorer; // Serve toward the side that just got scored on
            resetServe(serveDir);
        }
    } else {
        // STATE_PLAYING
        const float speedMult = 1.0f + audioBoost;
        ballX += ballVx * speedMult * dt;
        ballY += ballVy * speedMult * dt;

        // Top & bottom wall bounces
        if (ballY < 0.0f) {
            ballY = -ballY;
            ballVy = fabsf(ballVy);
        } else if (ballY > (float)(MATRIX_HEIGHT - 1)) {
            ballY = 2.0f * (float)(MATRIX_HEIGHT - 1) - ballY;
            ballVy = -fabsf(ballVy);
        }

        // Record ball trail at steady intervals
        trailTimer += dt;
        if (trailTimer >= 0.022f) {
            trailTimer = 0.0f;
            for (int i = TRAIL_LEN - 1; i > 0; i--) {
                trailX[i] = trailX[i - 1];
                trailY[i] = trailY[i - 1];
            }
            trailX[0] = ballX;
            trailY[0] = ballY;
        }

        // Autonomous Paddle AI
        const bool shouldMissNow = (rallyCount >= missAtRally);
        const float maxPaddleSpeed = (float)MATRIX_HEIGHT * 0.82f;

        // Left paddle target
        float leftTarget = cy;
        if (ballVx < 0.0f) {
            leftTarget = ballY;
            if (shouldMissNow) {
                // Intentionally misjudge so the ball slips past
                leftTarget = constrain(ballY + missOffset, minPaddleY, maxPaddleY);
                if (fabsf(leftTarget - ballY) < paddleHalfH + 1.2f) {
                    leftTarget = (ballY > cy) ? minPaddleY : maxPaddleY;
                }
            }
        }
        float leftStep = constrain((leftTarget - leftY) * 7.0f, -maxPaddleSpeed, maxPaddleSpeed);
        leftY = constrain(leftY + leftStep * dt, minPaddleY, maxPaddleY);

        // Right paddle target
        float rightTarget = cy;
        if (ballVx > 0.0f) {
            rightTarget = ballY;
            if (shouldMissNow) {
                rightTarget = constrain(ballY + missOffset, minPaddleY, maxPaddleY);
                if (fabsf(rightTarget - ballY) < paddleHalfH + 1.2f) {
                    rightTarget = (ballY > cy) ? minPaddleY : maxPaddleY;
                }
            }
        }
        float rightStep = constrain((rightTarget - rightY) * 7.0f, -maxPaddleSpeed, maxPaddleSpeed);
        rightY = constrain(rightY + rightStep * dt, minPaddleY, maxPaddleY);

        // Left paddle collision
        const float maxBallVx = (float)MATRIX_WIDTH * 1.25f;
        if (ballVx < 0.0f && ballX <= (float)leftPaddleX + 0.75f && ballX >= (float)leftPaddleX - 0.55f) {
            if (fabsf(ballY - leftY) <= paddleHalfH + 0.55f) {
                ballX = (float)leftPaddleX + 0.76f;
                float newSpeed = min(maxBallVx, fabsf(ballVx) * 1.05f);
                ballVx = newSpeed;
                float relHit = constrain((ballY - leftY) / paddleHalfH, -1.0f, 1.0f);
                ballVy = relHit * newSpeed * 0.78f + randFloat(-1.2f, 1.2f);
                leftHitFlash = 1.0f;
                rallyCount++;
            }
        }

        // Right paddle collision
        if (ballVx > 0.0f && ballX >= (float)rightPaddleX - 0.75f && ballX <= (float)rightPaddleX + 0.55f) {
            if (fabsf(ballY - rightY) <= paddleHalfH + 0.55f) {
                ballX = (float)rightPaddleX - 0.76f;
                float newSpeed = min(maxBallVx, fabsf(ballVx) * 1.05f);
                ballVx = -newSpeed;
                float relHit = constrain((ballY - rightY) / paddleHalfH, -1.0f, 1.0f);
                ballVy = relHit * newSpeed * 0.78f + randFloat(-1.2f, 1.2f);
                rightHitFlash = 1.0f;
                rallyCount++;
            }
        }

        // Miss / Goal detection
        if (ballX < -0.4f) {
            lastScorer = 1; // Right scored
            rightHitFlash = 1.0f;
            state = STATE_GOAL_FLASH;
            stateTimer = 0.75f;
        } else if (ballX > (float)(MATRIX_WIDTH - 1) + 0.4f) {
            lastScorer = -1; // Left scored
            leftHitFlash = 1.0f;
            state = STATE_GOAL_FLASH;
            stateTimer = 0.75f;
        }
    }

    // --- Rendering ---
    FastLED.clear();

    // Colors
    CRGB leftCol  = fullColor ? CRGB(0, 215, 255)   : CHSV(customHue, 240, 245);
    CRGB rightCol = fullColor ? CRGB(255, 50, 145)  : CHSV((uint8_t)(customHue + 96), 240, 245);
    CRGB ballCol  = fullColor ? CRGB(255, 245, 210) : CHSV((uint8_t)(customHue + 32), 60, 255);
    CRGB trailCol = fullColor ? CRGB(255, 180, 70)  : CHSV(customHue, 200, 190);
    CRGB netCol   = fullColor ? CRGB(28, 34, 48)    : CHSV(customHue, 160, 32);

    // 1. Dashed center net
    int netX = MATRIX_WIDTH / 2;
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        if ((y & 1) == 0) {
            leds[getLEDIndex((uint8_t)netX, (uint8_t)y)] = netCol;
        }
    }

    // 2. Subtle goal flash on the missed edge during STATE_GOAL_FLASH
    if (state == STATE_GOAL_FLASH) {
        float pulse = constrain(stateTimer / 0.75f, 0.0f, 1.0f);
        // Blink twice smoothly
        bool on = ((int)(stateTimer * 10.0f) & 1) == 0;
        if (on) {
            int missedEdgeX = (lastScorer == 1) ? 0 : (MATRIX_WIDTH - 1);
            CRGB flashCol = (lastScorer == 1) ? rightCol : leftCol;
            flashCol.nscale8_video((uint8_t)(pulse * 180.0f));
            for (int y = 0; y < MATRIX_HEIGHT; y++) {
                leds[getLEDIndex((uint8_t)missedEdgeX, (uint8_t)y)] += flashCol;
            }
        }
    }

    // 3. Paddles
    drawSubpixelPaddle(leftPaddleX, leftY, paddleHalfH, leftCol, leftHitFlash);
    drawSubpixelPaddle(rightPaddleX, rightY, paddleHalfH, rightCol, rightHitFlash);

    // 4. Ball trail & ball
    if (state == STATE_PLAYING || state == STATE_SERVE_PAUSE) {
        if (state == STATE_PLAYING) {
            for (int i = TRAIL_LEN - 1; i >= 0; i--) {
                float fade = (float)(TRAIL_LEN - i) / (float)(TRAIL_LEN + 1);
                drawSubpixelDot(trailX[i], trailY[i], trailCol, fade * 0.48f);
            }
        }
        drawSubpixelDot(ballX, ballY, ballCol, 1.0f);
    }
}
