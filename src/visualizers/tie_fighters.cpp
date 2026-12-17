#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include <math.h>

// ============================================================================
// TIE Fighters: Cinematic Star Wars squadron flyby
// - TIE Fighters emerge from the center vanishing point in solo, wingman,
//   or staggered-trio formations, accelerating in 3D perspective to bank
//   and roar right past the camera.
// - Features 2x2 supersampled iconic TIE silhouettes (hexagonal solar wings
//   with metallic struts, central spherical cockpit pod & dark viewport),
//   twin emerald-green laser bolts, and a subtle radial deep-space starfield.
// - ESP32-C3 friendly: zero sinf/cosf/sqrtf/powf/atan2f inside per-pixel loops.
// ============================================================================

namespace {

struct Star {
    float x;
    float y;
    float z;
    uint8_t tint; // 0 = white, 1 = cool blue-white, 2 = warm white
};

struct TieFighter {
    bool active;
    float x;         // 3D lateral offset from vanishing point
    float y;         // 3D vertical offset from vanishing point
    float z;         // Depth: starts ~9.0 (far), flies past at ~0.22
    float vx;        // Lateral drift (curved swoop / flyby exit)
    float vy;        // Vertical drift
    float vz;        // Forward approach speed
    float roll;      // Bank angle (radians)
    float vRoll;     // Bank angular velocity
    bool firedLaser; // Whether this pass already fired twin bolts
    float flashTime; // Muzzle flash decay timer
};

struct LaserBolt {
    bool active;
    float x;
    float y;
    float z;
    float vx;
    float vy;
    float vz;
};

static constexpr int MAX_STARS = 20;
static constexpr int MAX_TIES = 4;
static constexpr int MAX_LASERS = 8;

static Star stars[MAX_STARS];
static TieFighter ties[MAX_TIES];
static LaserBolt lasers[MAX_LASERS];

static bool initialized = false;
static unsigned long lastMs = 0;
static float waveTimer = 0.0f;
static float camShake = 0.0f;
static float animTime = 0.0f;

static inline float randFloat(float lo, float hi) {
    return lo + ((float)random(0, 1001) * 0.001f) * (hi - lo);
}

static void resetStar(Star& s, bool randomDepth) {
    // Keep stars slightly away from dead center so they streak radially
    float angle = randFloat(0.0f, 6.283185f);
    float dist = randFloat(0.35f, 3.6f);
    s.x = cosf(angle) * dist;
    s.y = sinf(angle) * dist;
    s.z = randomDepth ? randFloat(0.4f, 8.0f) : randFloat(6.5f, 8.5f);
    s.tint = (uint8_t)random(0, 3);
}

static void initTieFighters() {
    for (int i = 0; i < MAX_STARS; i++) {
        resetStar(stars[i], true);
    }
    for (int i = 0; i < MAX_TIES; i++) {
        ties[i].active = false;
    }
    for (int i = 0; i < MAX_LASERS; i++) {
        lasers[i].active = false;
    }
    initialized = true;
    lastMs = millis();
    waveTimer = 0.15f;
    camShake = 0.0f;
    animTime = 0.0f;
}

static int findFreeTie() {
    for (int i = 0; i < MAX_TIES; i++) {
        if (!ties[i].active) return i;
    }
    return -1;
}

static void spawnLaserPair(const TieFighter& t) {
    for (int side = -1; side <= 1; side += 2) {
        for (int i = 0; i < MAX_LASERS; i++) {
            if (!lasers[i].active) {
                lasers[i].active = true;
                // Twin cannons sit slightly below and left/right of cockpit
                lasers[i].x = t.x + (float)side * 0.14f;
                lasers[i].y = t.y + 0.18f;
                lasers[i].z = t.z - 0.12f;
                lasers[i].vx = t.vx * 1.15f + (float)side * 0.06f;
                lasers[i].vy = t.vy * 1.15f + 0.04f;
                lasers[i].vz = t.vz * 2.55f + 4.5f;
                break;
            }
        }
    }
}

static void spawnTieSquadron() {
    int pattern = random(0, 100);

    // Choose an exit quadrant so the fighter emerges near center and swoops past
    float exitSignX = (random(0, 2) == 0) ? -1.0f : 1.0f;
    float exitSignY = (random(0, 2) == 0) ? -1.0f : 1.0f;

    if (pattern < 40) {
        // Dramatic solo flyby sweeping right past the camera
        int idx = findFreeTie();
        if (idx < 0) return;
        TieFighter& t = ties[idx];
        t.active = true;
        t.z = randFloat(8.2f, 9.2f);
        t.x = randFloat(-0.25f, 0.25f);
        t.y = randFloat(-0.20f, 0.20f);
        t.vx = exitSignX * randFloat(0.22f, 0.48f);
        t.vy = exitSignY * randFloat(0.10f, 0.30f);
        t.vz = randFloat(2.9f, 3.8f);
        t.roll = -exitSignX * randFloat(0.08f, 0.22f);
        t.vRoll = exitSignX * randFloat(0.28f, 0.55f);
        t.firedLaser = false;
        t.flashTime = 0.0f;
    } else if (pattern < 80) {
        // Wingman pair splitting left and right as they zoom past
        float baseSpeed = randFloat(2.7f, 3.4f);
        float baseY = randFloat(-0.18f, 0.18f);
        for (int k = 0; k < 2; k++) {
            int idx = findFreeTie();
            if (idx < 0) break;
            float side = (k == 0) ? -1.0f : 1.0f;
            TieFighter& t = ties[idx];
            t.active = true;
            t.z = 8.4f + (float)k * randFloat(0.7f, 1.3f);
            t.x = side * randFloat(0.12f, 0.28f);
            t.y = baseY + (k == 0 ? -0.10f : 0.12f);
            t.vx = side * randFloat(0.28f, 0.52f);
            t.vy = (k == 0 ? -1.0f : 1.0f) * randFloat(0.08f, 0.22f);
            t.vz = baseSpeed + randFloat(-0.15f, 0.20f);
            t.roll = side * randFloat(0.05f, 0.15f);
            t.vRoll = side * randFloat(0.22f, 0.45f);
            t.firedLaser = false;
            t.flashTime = 0.0f;
        }
    } else {
        // Staggered Imperial trio sweeping across in V-formation
        float baseSpeed = randFloat(2.6f, 3.2f);
        for (int k = 0; k < 3; k++) {
            int idx = findFreeTie();
            if (idx < 0) break;
            float offset = (k == 0) ? 0.0f : (k == 1 ? -1.0f : 1.0f);
            TieFighter& t = ties[idx];
            t.active = true;
            t.z = 8.2f + (float)k * 1.15f;
            t.x = offset * 0.22f;
            t.y = (k == 0 ? -0.14f : 0.12f);
            t.vx = offset * randFloat(0.30f, 0.48f) + exitSignX * 0.12f;
            t.vy = (k == 0 ? -0.18f : 0.14f);
            t.vz = baseSpeed;
            t.roll = offset * 0.12f;
            t.vRoll = offset * 0.30f + exitSignX * 0.12f;
            t.firedLaser = false;
            t.flashTime = 0.0f;
        }
    }
}

// Blend color onto pixel with alpha [0..255]
static inline void blendPixel8(int x, int y, const CRGB& c, uint8_t alpha) {
    if (x < 0 || x >= MATRIX_WIDTH || y < 0 || y >= MATRIX_HEIGHT || alpha == 0) return;
    CRGB& dst = leds[getLEDIndex((uint8_t)x, (uint8_t)y)];
    dst = blend(dst, c, alpha);
}

// Additive glow onto pixel
static inline void addPixel(int x, int y, const CRGB& c) {
    if (x < 0 || x >= MATRIX_WIDTH || y < 0 || y >= MATRIX_HEIGHT) return;
    leds[getLEDIndex((uint8_t)x, (uint8_t)y)] += c;
}

// Evaluate iconic TIE Fighter geometry at normalized local coordinates (u, v) in [-1, 1].
// Returns true if hit, writing color to outCol. Zero trig/sqrt/pow calls.
static inline bool sampleTieFighter(
    float u, float v,
    bool fullColor, uint8_t customHue,
    float flashAmt,
    CRGB& outCol
) {
    float au = fabsf(u);
    float av = fabsf(v);

    // Quick bounding box rejection
    if (au > 1.02f || av > 1.02f) return false;

    // 1. Central spherical cockpit pod (radius 0.37 -> r2 = 0.1369)
    float r2 = u * u + v * v;
    if (r2 <= 0.1369f) {
        // Front octagonal/circular dark viewport window (radius 0.185 -> r2 = 0.0342)
        if (r2 <= 0.0342f) {
            // Subtle cockpit glass struts / glint
            bool isStrut = (au < 0.032f || av < 0.032f);
            if (isStrut && r2 > 0.008f) {
                outCol = fullColor ? CRGB(72, 82, 98) : CHSV(customHue, 120, 95);
            } else {
                // Dark glossy viewport
                outCol = fullColor ? CRGB(10, 14, 24) : CHSV(customHue, 200, 22);
            }
            return true;
        }

        // Twin laser cannon muzzle flash just under viewport
        if (flashAmt > 0.05f && v > 0.16f && v < 0.34f && au > 0.06f && au < 0.22f) {
            outCol = fullColor ? CRGB(50, 255, 80) : CHSV(customHue + 96, 255, 255);
            return true;
        }

        // 3D spherical metallic hull shading (lit from top-left)
        float shade = constrain(0.78f - 0.55f * u - 0.55f * v, 0.38f, 1.0f);
        if (fullColor) {
            outCol = CRGB(
                (uint8_t)(195.0f * shade),
                (uint8_t)(208.0f * shade),
                (uint8_t)(224.0f * shade)
            );
        } else {
            outCol = CHSV(customHue, 95, (uint8_t)(235.0f * shade));
        }
        return true;
    }

    // 2. Solar wing panels (left & right vertical hexagonal/beveled panels)
    // Wing spans |u| in [0.64, 0.98], |v| in [0.0, 0.98], slightly beveled at top/bottom tips
    if (au >= 0.63f && au <= 0.99f && av <= 0.98f) {
        // Slight inward taper near the top and bottom tips (|v| > 0.58)
        float taper = (av > 0.58f) ? (av - 0.58f) * 0.28f : 0.0f;
        float wingInner = 0.63f + taper * 0.45f;
        float wingOuter = 0.99f - taper * 0.55f;

        if (au >= wingInner && au <= wingOuter) {
            // Metallic outer frame & horizontal center strut on the wing
            bool isBorder = (au < wingInner + 0.085f) || (au > wingOuter - 0.085f) ||
                            (av > 0.87f) || (av < 0.075f);
            if (isBorder) {
                float rimShade = constrain(0.85f - 0.25f * v, 0.55f, 1.0f);
                if (fullColor) {
                    outCol = CRGB(
                        (uint8_t)(175.0f * rimShade),
                        (uint8_t)(190.0f * rimShade),
                        (uint8_t)(210.0f * rimShade)
                    );
                } else {
                    outCol = CHSV(customHue, 110, (uint8_t)(215.0f * rimShade));
                }
            } else {
                // Dark solar collector array interior
                if (fullColor) {
                    outCol = CRGB(18, 28, 52);
                } else {
                    outCol = CHSV(customHue, 220, 48);
                }
            }
            return true;
        }
    }

    // 3. Horizontal wing pylons connecting cockpit to solar wings
    if (au <= 0.72f && av <= 0.15f) {
        float pylonShade = (v < 0.0f) ? 0.95f : 0.62f;
        if (fullColor) {
            outCol = CRGB(
                (uint8_t)(165.0f * pylonShade),
                (uint8_t)(178.0f * pylonShade),
                (uint8_t)(196.0f * pylonShade)
            );
        } else {
            outCol = CHSV(customHue, 100, (uint8_t)(200.0f * pylonShade));
        }
        return true;
    }

    return false;
}

} // namespace

void drawTieFighters() {
    if (!initialized) {
        initTieFighters();
    }

    unsigned long now = millis();
    float dt = (float)(now - lastMs) * 0.001f;
    lastMs = now;
    dt = constrain(dt, 0.001f, 0.05f);
    animTime += dt;

    const bool fullColor = LEDManager::isActiveFullColor();
    const uint8_t customHue = LEDManager::getActiveHue();

    float audioEnergy = 0.0f;
    if (!LEDManager::isAnimatedMode()) {
        audioEnergy = constrain(AudioProcessor::getVolumeEnvelope(), 0.0f, 1.0f);
    }

    const float speedMult = 1.0f + audioEnergy * 0.65f;
    const float cx = ((float)MATRIX_WIDTH - 1.0f) * 0.5f;
    const float cy = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;
    const float minDim = (float)min((int)MATRIX_WIDTH, (int)MATRIX_HEIGHT);
    const float focal = minDim * 0.58f;

    // Subtle camera flyby shake decay
    camShake *= (1.0f - min(1.0f, dt * 6.5f));
    float shakeX = sinf(animTime * 47.0f) * camShake * 0.45f;
    float shakeY = cosf(animTime * 53.0f) * camShake * 0.45f;
    const float vpX = cx + shakeX;
    const float vpY = cy + shakeY;

    // 1. Clear to deep space (with ultra-subtle dark indigo core)
    FastLED.clear();

    // 2. Update & Render Radial Starfield
    const float starSpeed = (1.6f + audioEnergy * 1.4f) * dt;
    for (int i = 0; i < MAX_STARS; i++) {
        Star& s = stars[i];
        s.z -= starSpeed;
        if (s.z <= 0.25f) {
            resetStar(s, false);
        }

        float invZ = 1.0f / s.z;
        float sx = vpX + s.x * invZ * focal;
        float sy = vpY + s.y * invZ * focal;

        if (sx < -1.0f || sx > (float)MATRIX_WIDTH || sy < -1.0f || sy > (float)MATRIX_HEIGHT) {
            resetStar(s, false);
            continue;
        }

        // Brightness rises as star approaches
        float bright = constrain((8.2f - s.z) * 0.16f, 0.08f, 0.85f);
        CRGB scol;
        if (fullColor) {
            if (s.tint == 1)      scol = CRGB(150, 190, 255);
            else if (s.tint == 2) scol = CRGB(255, 235, 200);
            else                  scol = CRGB(210, 220, 240);
        } else {
            scol = CHSV(customHue, 80, 210);
        }
        scol.nscale8_video((uint8_t)(bright * 255.0f));

        int ix = (int)roundf(sx);
        int iy = (int)roundf(sy);
        addPixel(ix, iy, scol);

        // Faint motion streak tail toward vanishing point for close stars
        if (s.z < 2.6f) {
            float prevInvZ = 1.0f / (s.z + 0.35f);
            int tx = (int)roundf(vpX + s.x * prevInvZ * focal);
            int ty = (int)roundf(vpY + s.y * prevInvZ * focal);
            if (tx != ix || ty != iy) {
                CRGB tail = scol;
                tail.nscale8_video(90);
                addPixel(tx, ty, tail);
            }
        }
    }

    // 3. Spawn & Update TIE Fighter Squadron
    int activeCount = 0;
    for (int i = 0; i < MAX_TIES; i++) {
        if (ties[i].active) activeCount++;
    }

    waveTimer -= dt * speedMult;
    if (waveTimer <= 0.0f && activeCount <= 1) {
        spawnTieSquadron();
        waveTimer = randFloat(1.3f, 2.4f);
    }

    for (int i = 0; i < MAX_TIES; i++) {
        TieFighter& t = ties[i];
        if (!t.active) continue;

        float prevZ = t.z;
        // Accelerate slightly as they approach for that dramatic flyby whoosh
        float approachAccel = 1.0f + max(0.0f, (4.5f - t.z) * 0.22f);
        t.z -= t.vz * approachAccel * speedMult * dt;
        t.x += t.vx * dt;
        t.y += t.vy * dt;
        t.roll += t.vRoll * dt;

        if (t.flashTime > 0.0f) {
            t.flashTime = max(0.0f, t.flashTime - dt * 4.5f);
        }

        // Fire twin green lasers during mid-approach
        if (!t.firedLaser && t.z < 4.4f && t.z > 2.0f) {
            bool shouldFire = (audioEnergy > 0.45f) || (random(0, 100) < 65);
            if (shouldFire) {
                spawnLaserPair(t);
                t.flashTime = 1.0f;
            }
            t.firedLaser = true;
        }

        // Trigger brief camera rumble as fighter roars past camera plane
        if (prevZ >= 1.15f && t.z < 1.15f) {
            camShake = min(1.0f, camShake + 0.65f);
        }

        if (t.z <= 0.18f) {
            t.active = false;
        }
    }

    // 4. Sort active TIE Fighters back-to-front (largest z first)
    int order[MAX_TIES] = { 0, 1, 2, 3 };
    for (int i = 0; i < MAX_TIES - 1; i++) {
        for (int j = i + 1; j < MAX_TIES; j++) {
            if (ties[order[j]].z > ties[order[i]].z) {
                int tmp = order[i];
                order[i] = order[j];
                order[j] = tmp;
            }
        }
    }

    // 5. Render TIE Fighters with 2x2 supersampling inside each fighter's screen bounding box
    static const float SUB_OFF[4][2] = {
        { -0.25f, -0.25f },
        {  0.25f, -0.25f },
        { -0.25f,  0.25f },
        {  0.25f,  0.25f }
    };

    for (int idx = 0; idx < MAX_TIES; idx++) {
        const TieFighter& t = ties[order[idx]];
        if (!t.active) continue;

        float invZ = 1.0f / max(0.18f, t.z);
        float screenX = vpX + t.x * invZ * focal;
        float screenY = vpY + t.y * invZ * focal;
        float halfSize = invZ * focal * 0.92f; // half-extent in pixels

        // Smooth fade-in as fighter emerges from deep space
        float depthFade = constrain((9.2f - t.z) * 0.35f, 0.12f, 1.0f);

        // Distant tiny fighter (< 1.1px half-size): render clean subpixel glint
        if (halfSize < 1.1f) {
            CRGB dotCol = fullColor ? CRGB(175, 192, 215) : CHSV(customHue, 110, 210);
            dotCol.nscale8_video((uint8_t)(depthFade * 220.0f));
            int ix = (int)floorf(screenX);
            int iy = (int)floorf(screenY);
            float fx = screenX - (float)ix;
            float fy = screenY - (float)iy;
            blendPixel8(ix,     iy,     dotCol, (uint8_t)((1.0f - fx) * (1.0f - fy) * 255.0f));
            blendPixel8(ix + 1, iy,     dotCol, (uint8_t)(fx * (1.0f - fy) * 255.0f));
            blendPixel8(ix,     iy + 1, dotCol, (uint8_t)((1.0f - fx) * fy * 255.0f));
            blendPixel8(ix + 1, iy + 1, dotCol, (uint8_t)(fx * fy * 255.0f));
            continue;
        }

        // Precompute inverse rotation & scale once per fighter (zero trig in pixel loop)
        float invHalfSize = 1.0f / halfSize;
        float cosR = cosf(-t.roll) * invHalfSize;
        float sinR = sinf(-t.roll) * invHalfSize;

        // Screen-space bounding box (generous 1.45x for rotated corners)
        float bound = halfSize * 1.45f + 1.0f;
        int minX = max(0, (int)floorf(screenX - bound));
        int maxX = min((int)MATRIX_WIDTH - 1, (int)ceilf(screenX + bound));
        int minY = max(0, (int)floorf(screenY - bound));
        int maxY = min((int)MATRIX_HEIGHT - 1, (int)ceilf(screenY + bound));

        for (int y = minY; y <= maxY; y++) {
            float dyBase = (float)y - screenY;
            for (int x = minX; x <= maxX; x++) {
                float dxBase = (float)x - screenX;

                uint16_t sumR = 0, sumG = 0, sumB = 0;
                uint8_t hits = 0;

                for (int s = 0; s < 4; s++) {
                    float dx = dxBase + SUB_OFF[s][0];
                    float dy = dyBase + SUB_OFF[s][1];
                    float u = dx * cosR - dy * sinR;
                    float v = dx * sinR + dy * cosR;

                    CRGB sc;
                    if (sampleTieFighter(u, v, fullColor, customHue, t.flashTime, sc)) {
                        sumR += sc.r;
                        sumG += sc.g;
                        sumB += sc.b;
                        hits++;
                    }
                }

                if (hits > 0) {
                    CRGB avg(
                        (uint8_t)(sumR / hits),
                        (uint8_t)(sumG / hits),
                        (uint8_t)(sumB / hits)
                    );
                    avg.nscale8_video((uint8_t)(depthFade * 255.0f));
                    uint8_t coverage = (uint8_t)((hits * 255) / 4);
                    blendPixel8(x, y, avg, coverage);
                }
            }
        }
    }

    // 6. Update & Render Twin Green Laser Bolts (drawn on top with additive glow)
    CRGB laserCore = fullColor ? CRGB(120, 255, 130) : CHSV(customHue + 96, 180, 255);
    CRGB laserGlow = fullColor ? CRGB(20, 220, 45)   : CHSV(customHue + 96, 255, 200);

    for (int i = 0; i < MAX_LASERS; i++) {
        LaserBolt& b = lasers[i];
        if (!b.active) continue;

        float prevZ = b.z;
        b.z -= b.vz * speedMult * dt;
        b.x += b.vx * dt;
        b.y += b.vy * dt;

        if (b.z <= 0.14f) {
            b.active = false;
            continue;
        }

        // Draw short bright bolt streak between current z and slightly trailing z
        float zHead = b.z;
        float zTail = min(prevZ + 0.35f, b.z + 0.85f);

        float invHead = 1.0f / zHead;
        float invTail = 1.0f / zTail;

        float x0 = vpX + b.x * invHead * focal;
        float y0 = vpY + b.y * invHead * focal;
        float x1 = vpX + b.x * invTail * focal;
        float y1 = vpY + b.y * invTail * focal;

        // Sample 4 points along the laser bolt segment
        for (int k = 0; k < 4; k++) {
            float frac = (float)k * 0.333f;
            float lx = x0 + (x1 - x0) * frac;
            float ly = y0 + (y1 - y0) * frac;
            int ix = (int)roundf(lx);
            int iy = (int)roundf(ly);
            CRGB col = (k == 0) ? laserCore : laserGlow;
            if (k > 1) col.nscale8_video(150);
            addPixel(ix, iy, col);
        }
    }
}
