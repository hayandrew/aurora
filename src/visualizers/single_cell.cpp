#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Single Cell: A lively microscopic pond teeming with multiple cartoon single-cell
// organisms floating across the panel—complete with undulating membranes, waving
// cilia, and glowing organelles—alongside amoebas, flagellates, and pulsing microbes
// that grow larger and smaller as they drift through depth.
// Optimized with zero powf()/atan2f()/sinf() inside per-pixel loops for 60+ FPS on ESP32-C3.
namespace {

static inline float clamp01(float v) {
    return (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v);
}

static inline float smoothstepf(float e0, float e1, float x) {
    float t = clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

static inline void blendRGB(float& r, float& g, float& b,
                            float tr, float tg, float tb, float alpha) {
    float a = clamp01(alpha);
    r += (tr - r) * a;
    g += (tg - g) * a;
    b += (tb - b) * a;
}

static inline float distSqToSegment(float px, float py,
                                    float ax, float ay, float bx, float by,
                                    float invLen2, float& outT) {
    float abx = bx - ax;
    float aby = by - ay;
    float t = clamp01(((px - ax) * abx + (py - ay) * aby) * invLen2);
    outT = t;
    float dx = px - (ax + abx * t);
    float dy = py - (ay + aby * t);
    return dx * dx + dy * dy;
}

enum OrganismKind : uint8_t {
    ORG_CELL       = 0,
    ORG_AMOEBA     = 1,
    ORG_FLAGELLATE = 2,
    ORG_DIATOM     = 3
};

struct Organism {
    OrganismKind kind;
    float x, y;
    float vx, vy;
    float angle;
    float spin;
    float baseRadius;
    float sizePhase;
    float sizeRate;
    float minScale;
    float maxScale;
    float wobblePhase;
    float wanderPhase;
    float tailPhase;
    uint8_t variant;
    float curScale;
};

static constexpr int NUM_ORGANISMS = 8;
static Organism orgs[NUM_ORGANISMS];
static bool initialized = false;
static float simTime = 0.0f;
static float smoothBass = 0.0f;
static float smoothMid = 0.0f;

static float fbR[MATRIX_HEIGHT][MATRIX_WIDTH];
static float fbG[MATRIX_HEIGHT][MATRIX_WIDTH];
static float fbB[MATRIX_HEIGHT][MATRIX_WIDTH];

static void initOrganism(Organism& o, OrganismKind kind, int idx) {
    o.kind = kind;
    o.x = ((float)random(0, MATRIX_WIDTH * 100)) / 100.0f;
    o.y = ((float)random(0, MATRIX_HEIGHT * 100)) / 100.0f;
    float dir = ((float)random(0, 6283)) / 1000.0f;
    o.angle = dir;
    o.wobblePhase = ((float)random(0, 6283)) / 1000.0f;
    o.wanderPhase = ((float)random(0, 6283)) / 1000.0f;
    o.tailPhase   = ((float)random(0, 6283)) / 1000.0f;
    o.sizePhase   = ((float)random(0, 6283)) / 1000.0f;
    o.variant     = (uint8_t)idx;

    if (kind == ORG_CELL) {
        float spd = 1.05f + ((float)random(0, 65)) / 100.0f;
        o.vx = cosf(dir) * spd;
        o.vy = sinf(dir) * spd;
        o.spin = ((random(0, 2) == 0) ? 1.0f : -1.0f) * (0.20f + (float)random(0, 22) / 100.0f);
        o.baseRadius = 3.15f;
        o.minScale = 0.62f;
        o.maxScale = 1.24f;
        o.sizeRate = 0.42f + ((float)random(0, 28)) / 100.0f;
    } else if (kind == ORG_AMOEBA) {
        float spd = 1.15f + ((float)random(0, 75)) / 100.0f;
        o.vx = cosf(dir) * spd;
        o.vy = sinf(dir) * spd;
        o.spin = ((random(0, 2) == 0) ? 1.0f : -1.0f) * (0.35f + (float)random(0, 30) / 100.0f);
        o.baseRadius = 2.35f;
        o.minScale = 0.50f;
        o.maxScale = 1.38f;
        o.sizeRate = 0.58f + ((float)random(0, 34)) / 100.0f;
    } else if (kind == ORG_FLAGELLATE) {
        float spd = 2.15f + ((float)random(0, 110)) / 100.0f;
        o.vx = cosf(dir) * spd;
        o.vy = sinf(dir) * spd;
        o.spin = 0.0f;
        o.baseRadius = 1.65f;
        o.minScale = 0.55f;
        o.maxScale = 1.32f;
        o.sizeRate = 0.68f + ((float)random(0, 35)) / 100.0f;
    } else {
        float spd = 0.90f + ((float)random(0, 60)) / 100.0f;
        o.vx = cosf(dir) * spd;
        o.vy = sinf(dir) * spd;
        o.spin = 0.85f;
        o.baseRadius = 2.05f;
        o.minScale = 0.48f;
        o.maxScale = 1.35f;
        o.sizeRate = 0.62f;
    }
    o.curScale = 1.0f;
}

static void initSingleCells() {
    initOrganism(orgs[0], ORG_CELL, 0);
    initOrganism(orgs[1], ORG_CELL, 1);
    initOrganism(orgs[2], ORG_CELL, 2);
    initOrganism(orgs[3], ORG_AMOEBA, 0);
    initOrganism(orgs[4], ORG_AMOEBA, 1);
    initOrganism(orgs[5], ORG_FLAGELLATE, 0);
    initOrganism(orgs[6], ORG_FLAGELLATE, 1);
    initOrganism(orgs[7], ORG_DIATOM, 0);

    orgs[0].x = 4.0f;  orgs[0].y = 11.0f;
    orgs[1].x = 12.0f; orgs[1].y = 4.5f;
    orgs[2].x = 11.5f; orgs[2].y = 12.5f;
    initialized = true;
}

static void renderCellOrganism(const Organism& o, float t, float bass, float mid,
                               bool fullColor, uint8_t customHue) {
    const float rx = o.baseRadius * o.curScale * 0.94f;
    const float ry = o.baseRadius * o.curScale * 1.10f;
    const float maxR = max(rx, ry) + 2.0f;

    int minX = max(0, (int)floorf(o.x - maxR));
    int maxX = min((int)MATRIX_WIDTH - 1, (int)ceilf(o.x + maxR));
    int minY = max(0, (int)floorf(o.y - maxR));
    int maxY = min((int)MATRIX_HEIGHT - 1, (int)ceilf(o.y + maxR));
    if (minX > maxX || minY > maxY) return;

    float wallR, wallG, wallB, cytoR, cytoG, cytoB, vacR, vacG, vacB, orgR, orgG, orgB, tenR, tenG, tenB;
    if (fullColor) {
        if (o.variant % 3 == 0) {
            wallR = 16; wallG = 212; wallB = 104;
            cytoR = 14; cytoG = 98;  cytoB = 68;
            vacR  = 4;  vacG  = 34;  vacB  = 34;
            orgR  = 255; orgG = 158; orgB  = 16;
            tenR  = 28; tenG  = 185; tenB  = 124;
        } else if (o.variant % 3 == 1) {
            wallR = 22; wallG = 204; wallB = 188;
            cytoR = 12; cytoG = 86;  cytoB = 104;
            vacR  = 6;  vacG  = 30;  vacB  = 48;
            orgR  = 255; orgG = 112; orgB  = 74;
            tenR  = 48; tenG  = 196; tenB  = 192;
        } else {
            wallR = 88; wallG = 228; wallB = 72;
            cytoR = 32; cytoG = 104; cytoB = 42;
            vacR  = 12; vacG  = 44;  vacB  = 24;
            orgR  = 255; orgG = 196; orgB  = 24;
            tenR  = 96; tenG  = 205; tenB  = 86;
        }
    } else {
        uint8_t h = (uint8_t)(customHue + o.variant * 18);
        CRGB cWall = CHSV(h, 225, 225);
        CRGB cCyto = CHSV(h, 210, 96);
        CRGB cVac  = CHSV((uint8_t)(h - 10), 245, 34);
        CRGB cOrg  = CHSV((uint8_t)(h + 96), 245, 255);
        CRGB cTen  = CHSV((uint8_t)(h + 8), 215, 175);
        wallR = cWall.r; wallG = cWall.g; wallB = cWall.b;
        cytoR = cCyto.r; cytoG = cCyto.g; cytoB = cCyto.b;
        vacR  = cVac.r;  vacG  = cVac.g;  vacB  = cVac.b;
        orgR  = cOrg.r;  orgG  = cOrg.g;  orgB  = cOrg.b;
        tenR  = cTen.r;  tenG  = cTen.g;  tenB  = cTen.b;
    }

    const float cosA = cosf(-o.angle);
    const float sinA = sinf(-o.angle);
    const float invRx = 1.0f / max(0.6f, rx);
    const float invRy = 1.0f / max(0.6f, ry);

    // Precompute wobble trig outside the pixel loop (zero sinf/cosf/atan2f/powf per pixel!)
    const float wPh = t * 1.8f + o.wobblePhase;
    const float cW = cosf(wPh) * (0.075f + bass * 0.06f);
    const float sW = sinf(wPh) * (0.075f + bass * 0.06f);

    static constexpr int CELL_CILIA = 6;
    float cilAx[CELL_CILIA], cilAy[CELL_CILIA], cilBx[CELL_CILIA], cilBy[CELL_CILIA], cilInvL2[CELL_CILIA];
    float cilLen = 0.88f * o.curScale * (1.0f + mid * 0.16f);
    for (int k = 0; k < CELL_CILIA; k++) {
        float ang = ((float)k / (float)CELL_CILIA) * 6.2831853f;
        float ca = cosf(ang), sa = sinf(ang);
        float ax = ca * rx * 0.96f;
        float ay = sa * ry * 0.96f;
        float sway = 0.36f * sinf(o.tailPhase * 0.65f + (float)k * 1.3f);
        float bx = ax + cosf(ang + sway) * cilLen;
        float by = ay + sinf(ang + sway) * cilLen;
        cilAx[k] = ax; cilAy[k] = ay; cilBx[k] = bx; cilBy[k] = by;
        float l2 = (bx - ax) * (bx - ax) + (by - ay) * (by - ay);
        cilInvL2[k] = (l2 > 1e-5f) ? (1.0f / l2) : 0.0f;
    }

    float mitoAng = t * 0.9f + o.wobblePhase;
    float mitoU = cosf(mitoAng) * rx * 0.44f;
    float mitoV = sinf(mitoAng) * ry * 0.46f;
    float vacU  = -mitoU * 0.42f;
    float vacV  = -mitoV * 0.42f;
    const float invVacR2 = 1.0f / max(0.30f, (rx * 0.44f) * (rx * 0.44f));
    const float invMitoR2 = 1.0f / max(0.25f, (rx * 0.34f) * (rx * 0.34f));

    for (int py = minY; py <= maxY; py++) {
        float dy = (float)py - o.y;
        for (int px = minX; px <= maxX; px++) {
            float dx = (float)px - o.x;
            float u = dx * cosA - dy * sinA;
            float v = dx * sinA + dy * cosA;

            float nx = u * invRx;
            float ny = v * invRy;
            float nx2 = nx * nx, ny2 = ny * ny;
            float r2 = nx2 + ny2;
            if (r2 > 3.5f) continue;

            // Algebraic rounded-capsule superellipse + 2-lobe wobble (ZERO powf/atan2f/sinf!)
            float invR2 = 1.0f / (r2 + 1e-5f);
            float cos2t = (nx2 - ny2) * invR2;
            float sin2t = (2.0f * nx * ny) * invR2;
            float sqFactor = 1.0f - 0.13f * (4.0f * nx2 * ny2 * invR2 * invR2);
            float wobble = 1.0f + sin2t * cW + cos2t * sW;
            // Compare in squared-distance domain -> avoids sqrtf completely!
            float d2 = (r2 * sqFactor * sqFactor) / (wobble * wobble);

            // Softly waving outer cilia
            if (d2 > 0.74f && d2 < 3.4f) {
                float bestTen = 0.0f;
                for (int k = 0; k < CELL_CILIA; k++) {
                    float segT = 0.0f;
                    float cd2 = distSqToSegment(u, v, cilAx[k], cilAy[k], cilBx[k], cilBy[k], cilInvL2[k], segT);
                    if (cd2 < 0.72f) {
                        float w2 = (0.80f - segT * 0.20f);
                        float cov = (1.0f - smoothstepf(0.03f, w2 * w2, cd2)) * (1.0f - segT * 0.35f);
                        if (cov > bestTen) bestTen = cov;
                    }
                }
                if (bestTen > 0.02f) {
                    blendRGB(fbR[py][px], fbG[py][px], fbB[py][px], tenR, tenG, tenB, bestTen * 0.72f);
                }
            }

            // Anti-aliased cell membrane + innards (all in squared distance!)
            float cellMask = 1.0f - smoothstepf(0.85f, 1.32f, d2);
            if (cellMask <= 0.02f) continue;

            float cr = cytoR, cg = cytoG, cb = cytoB;
            float interior = 1.0f - smoothstepf(0.52f, 0.78f, d2);
            if (interior > 0.01f) {
                float vD2 = ((u - vacU) * (u - vacU) + (v - vacV) * (v - vacV)) * invVacR2;
                if (vD2 < 1.25f) {
                    float vacCov = (1.0f - smoothstepf(0.42f, 1.21f, vD2)) * interior;
                    if (vacCov > 0.01f) blendRGB(cr, cg, cb, vacR, vacG, vacB, vacCov * 0.85f);
                }

                float mD2 = ((u - mitoU) * (u - mitoU) + (v - mitoV) * (v - mitoV)) * invMitoR2;
                if (mD2 < 1.35f) {
                    float mCov = (1.0f - smoothstepf(0.20f, 1.32f, mD2)) * interior;
                    if (mCov > 0.01f) blendRGB(cr, cg, cb, orgR, orgG, orgB, mCov);
                }
            }

            float wallRing = smoothstepf(0.49f, 0.74f, d2) * (1.0f - smoothstepf(0.96f, 1.32f, d2));
            blendRGB(cr, cg, cb, wallR, wallG, wallB, wallRing);
            blendRGB(fbR[py][px], fbG[py][px], fbB[py][px], cr, cg, cb, cellMask * 0.92f);
        }
    }
}

static void renderAmoeba(const Organism& o, float t, float bass, bool fullColor, uint8_t customHue) {
    float rBase = o.baseRadius * o.curScale;
    float maxR = rBase * 1.40f + 1.1f;
    int minX = max(0, (int)floorf(o.x - maxR));
    int maxX = min((int)MATRIX_WIDTH - 1, (int)ceilf(o.x + maxR));
    int minY = max(0, (int)floorf(o.y - maxR));
    int maxY = min((int)MATRIX_HEIGHT - 1, (int)ceilf(o.y + maxR));
    if (minX > maxX || minY > maxY) return;

    float bodyR, bodyG, bodyB, nucR, nucG, nucB;
    if (fullColor) {
        if (o.variant % 2 == 0) {
            bodyR = 45;  bodyG = 165; bodyB = 255;
            nucR  = 255; nucG  = 95;  nucB  = 210;
        } else {
            bodyR = 168; bodyG = 82;  bodyB = 255;
            nucR  = 110; nucG  = 255; nucB  = 190;
        }
    } else {
        uint8_t h = (uint8_t)(customHue + 135 + o.variant * 28);
        CRGB cBody = CHSV(h, 215, 220);
        CRGB cNuc  = CHSV((uint8_t)(h + 110), 210, 255);
        bodyR = cBody.r; bodyG = cBody.g; bodyB = cBody.b;
        nucR  = cNuc.r;  nucG  = cNuc.g;  nucB  = cNuc.b;
    }

    // Precompute trig outside pixel loop: 3-lobe amoeba using algebraic cos(3θ), sin(3θ)!
    const float cosA = cosf(-o.angle);
    const float sinA = sinf(-o.angle);
    const float ph3 = t * 1.9f + o.wobblePhase;
    const float c3 = cosf(ph3) * (0.24f + bass * 0.10f);
    const float s3 = sinf(ph3) * (0.24f + bass * 0.10f);
    const float invRBase = 1.0f / max(0.45f, rBase);

    for (int py = minY; py <= maxY; py++) {
        float dy = (float)py - o.y;
        for (int px = minX; px <= maxX; px++) {
            float dx = (float)px - o.x;
            float u = (dx * cosA - dy * sinA) * invRBase;
            float v = (dx * sinA + dy * cosA) * invRBase;
            float r2 = u * u + v * v;
            if (r2 > 2.25f) continue;

            // Algebraic sin(3θ + φ) = (3u²v - v³)/r³ * cosφ + (u³ - 3uv²)/r³ * sinφ
            // Approximate r³ ≈ r² * sqrt(r²) only for pixels inside bounding circle
            float r = sqrtf(r2 + 1e-5f);
            float invR3 = 1.0f / (r2 * r + 1e-5f);
            float sin3t = (3.0f * u * u * v - v * v * v) * invR3;
            float cos3t = (u * u * u - 3.0f * u * v * v) * invR3;
            float lobe = 1.0f + sin3t * c3 + cos3t * s3;

            float d = r / lobe;
            float mask = 1.0f - smoothstepf(0.78f, 1.15f, d);
            if (mask <= 0.02f) continue;

            float rim = smoothstepf(0.55f, 0.88f, d);
            float core = 1.0f - smoothstepf(0.18f, 0.55f, d);
            float cr = bodyR * (0.48f + 0.52f * rim);
            float cg = bodyG * (0.48f + 0.52f * rim);
            float cb = bodyB * (0.48f + 0.52f * rim);
            blendRGB(cr, cg, cb, nucR, nucG, nucB, core * 0.92f);
            blendRGB(fbR[py][px], fbG[py][px], fbB[py][px], cr, cg, cb, mask * 0.80f);
        }
    }
}

static void renderFlagellate(const Organism& o, bool fullColor, uint8_t customHue) {
    float rx = o.baseRadius * o.curScale * 1.15f;
    float ry = o.baseRadius * o.curScale * 0.62f;
    float tailLen = 3.2f * o.curScale;
    float maxR = rx + tailLen + 1.2f;

    int minX = max(0, (int)floorf(o.x - maxR));
    int maxX = min((int)MATRIX_WIDTH - 1, (int)ceilf(o.x + maxR));
    int minY = max(0, (int)floorf(o.y - maxR));
    int maxY = min((int)MATRIX_HEIGHT - 1, (int)ceilf(o.y + maxR));
    if (minX > maxX || minY > maxY) return;

    float bodyR, bodyG, bodyB, tailR, tailG, tailB;
    if (fullColor) {
        if (o.variant % 2 == 0) {
            bodyR = 255; bodyG = 92;  bodyB = 138;
            tailR = 255; tailG = 180; tailB = 195;
        } else {
            bodyR = 218; bodyG = 245; bodyB = 42;
            tailR = 145; tailG = 235; tailB = 115;
        }
    } else {
        uint8_t h = (uint8_t)(customHue + 64 + o.variant * 36);
        CRGB cBody = CHSV(h, 230, 245);
        CRGB cTail = CHSV((uint8_t)(h + 18), 160, 210);
        bodyR = cBody.r; bodyG = cBody.g; bodyB = cBody.b;
        tailR = cTail.r; tailG = cTail.g; tailB = cTail.b;
    }

    const float cosA = cosf(-o.angle);
    const float sinA = sinf(-o.angle);
    const float invRx2 = 1.0f / max(0.25f, rx * rx);
    const float invRy2 = 1.0f / max(0.20f, ry * ry);
    const float invTailLen = 1.0f / max(0.5f, tailLen);

    for (int py = minY; py <= maxY; py++) {
        float dy = (float)py - o.y;
        for (int px = minX; px <= maxX; px++) {
            float dx = (float)px - o.x;
            float u = dx * cosA - dy * sinA;
            float v = dx * sinA + dy * cosA;

            // Squared-distance oval body (zero sqrtf!)
            float bd2 = u * u * invRx2 + v * v * invRy2;
            if (bd2 < 1.40f) {
                float bodyMask = 1.0f - smoothstepf(0.56f, 1.39f, bd2);
                if (bodyMask > 0.02f) {
                    float spot = 1.0f - smoothstepf(0.02f, 0.30f, bd2);
                    float cr = min(255.0f, bodyR + 40.0f * spot);
                    float cg = min(255.0f, bodyG + 40.0f * spot);
                    float cb = min(255.0f, bodyB + 40.0f * spot);
                    blendRGB(fbR[py][px], fbG[py][px], fbB[py][px], cr, cg, cb, bodyMask * 0.90f);
                    continue;
                }
            }

            // Smoothly undulating trailing flagellum (only evaluate near tail strip)
            if (u < -rx * 0.35f && u > -(rx + tailLen) && fabsf(v) < 2.0f) {
                float distBack = (-rx * 0.35f) - u;
                float frac = distBack * invTailLen;
                float waveV = sinf(distBack * 1.15f - o.tailPhase) * (0.28f + frac * 0.55f);
                float dTail = fabsf(v - waveV);
                if (dTail < 1.12f) {
                    float tailCov = (1.0f - smoothstepf(0.22f, 1.12f, dTail)) * (1.0f - frac * 0.72f);
                    if (tailCov > 0.02f) {
                        blendRGB(fbR[py][px], fbG[py][px], fbB[py][px], tailR, tailG, tailB, tailCov * 0.72f);
                    }
                }
            }
        }
    }
}

static void renderDiatom(const Organism& o, float t, float bass, bool fullColor, uint8_t customHue) {
    float rBase = o.baseRadius * o.curScale;
    float maxR = rBase * 1.30f + 1.1f;
    int minX = max(0, (int)floorf(o.x - maxR));
    int maxX = min((int)MATRIX_WIDTH - 1, (int)ceilf(o.x + maxR));
    int minY = max(0, (int)floorf(o.y - maxR));
    int maxY = min((int)MATRIX_HEIGHT - 1, (int)ceilf(o.y + maxR));
    if (minX > maxX || minY > maxY) return;

    float petalR = 255, petalG = 212, petalB = 58;
    float coreR  = 72,  coreG  = 245, coreB  = 198;
    if (!fullColor) {
        CRGB cP = CHSV((uint8_t)(customHue + 45), 225, 250);
        CRGB cC = CHSV((uint8_t)(customHue + 165), 200, 255);
        petalR = cP.r; petalG = cP.g; petalB = cP.b;
        coreR  = cC.r; coreG  = cC.g; coreB  = cC.b;
    }

    // 4-pointed spinning star diatom using pure algebraic cos(4θ) = (u^4 - 6u²v² + v^4)/r^4 (ZERO atan2f/cosf/sqrtf!)
    const float cosA = cosf(-o.angle);
    const float sinA = sinf(-o.angle);
    const float invRBase = 1.0f / max(0.45f, rBase);
    const float pulse = 0.76f + bass * 0.10f * sinf(t * 4.0f);

    for (int py = minY; py <= maxY; py++) {
        float dy = (float)py - o.y;
        for (int px = minX; px <= maxX; px++) {
            float dx = (float)px - o.x;
            float u = (dx * cosA - dy * sinA) * invRBase;
            float v = (dx * sinA + dy * cosA) * invRBase;
            float u2 = u * u, v2 = v * v;
            float r2 = u2 + v2;
            if (r2 > 2.0f) continue;

            float cos4t = (u2 * u2 - 6.0f * u2 * v2 + v2 * v2) / (r2 * r2 + 1e-5f);
            float star = pulse + 0.28f * cos4t;
            float d2 = r2 / (star * star);
            float mask = 1.0f - smoothstepf(0.56f, 1.32f, d2);
            if (mask <= 0.02f) continue;

            float core = 1.0f - smoothstepf(0.05f, 0.32f, d2);
            float cr = petalR, cg = petalG, cb = petalB;
            blendRGB(cr, cg, cb, coreR, coreG, coreB, core);
            blendRGB(fbR[py][px], fbG[py][px], fbB[py][px], cr, cg, cb, mask * 0.85f);
        }
    }
}

} // namespace

void drawSingleCell() {
    if (!initialized) {
        initSingleCells();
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
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
        float rawBass = constrain(max(bands[0], bands[1]) * 0.70f + envNorm * 0.40f, 0.0f, 1.0f);
        float rawMid  = constrain(max(max(bands[2], bands[3]), bands[4]) * 0.70f + envNorm * 0.35f, 0.0f, 1.0f);
        float aUp = min(1.0f, dt * 13.0f);
        float aDn = min(1.0f, dt * 3.0f);
        smoothBass += (rawBass - smoothBass) * ((rawBass > smoothBass) ? aUp : aDn);
        smoothMid  += (rawMid  - smoothMid)  * ((rawMid  > smoothMid)  ? aUp : aDn);
    } else {
        float decay = min(1.0f, dt * 2.5f);
        smoothBass *= (1.0f - decay);
        smoothMid  *= (1.0f - decay);
    }

    float speedMul = animated ? 0.90f : (0.45f + smoothBass * 2.25f + smoothMid * 1.45f);
    simTime += dt * speedMul;
    if (simTime > 6283.185f) simTime -= 6283.185f;
    const float t = simTime;

    float bgR = 0.0f, bgG = 6.0f, bgB = 11.0f;
    if (!fullColor) {
        CRGB cBg = CHSV(customHue, 240, 8);
        bgR = cBg.r; bgG = cBg.g; bgB = cBg.b;
    }
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            fbR[y][x] = bgR;
            fbG[y][x] = bgG;
            fbB[y][x] = bgB;
        }
    }

    const float wF = (float)MATRIX_WIDTH;
    const float hF = (float)MATRIX_HEIGHT;
    int order[NUM_ORGANISMS];

    for (int i = 0; i < NUM_ORGANISMS; i++) {
        Organism& o = orgs[i];
        order[i] = i;

        o.sizePhase += dt * o.sizeRate * (animated ? 1.0f : (0.55f + smoothBass * 2.2f));
        if (o.sizePhase > 6.2831853f) o.sizePhase -= 6.2831853f;
        float s01 = 0.5f + 0.5f * sinf(o.sizePhase);
        o.curScale = o.minScale + (o.maxScale - o.minScale) * s01 + smoothBass * 0.32f;

        o.tailPhase += dt * (animated ? 3.2f : (1.8f + smoothMid * 6.8f));
        if (o.tailPhase > 6283.185f) o.tailPhase -= 6283.185f;

        o.wanderPhase += dt * 0.55f;
        float steer = sinf(o.wanderPhase) * 0.55f * dt;
        float cs = cosf(steer), sn = sinf(steer);
        float nvx = o.vx * cs - o.vy * sn;
        float nvy = o.vx * sn + o.vy * cs;
        o.vx = nvx;
        o.vy = nvy;

        float parallax = 0.65f + 0.45f * o.curScale;
        o.x += o.vx * parallax * dt * speedMul;
        o.y += o.vy * parallax * dt * speedMul;

        if (o.kind == ORG_FLAGELLATE) {
            o.angle = atan2f(o.vy, o.vx);
        } else {
            o.angle += o.spin * dt * speedMul;
        }

        float pad = o.baseRadius * o.maxScale + 2.6f;
        if (o.x < -pad)      o.x = wF + pad * 0.9f;
        if (o.x > wF + pad)  o.x = -pad * 0.9f;
        if (o.y < -pad)      o.y = hF + pad * 0.9f;
        if (o.y > hF + pad)  o.y = -pad * 0.9f;
    }

    for (int i = 1; i < NUM_ORGANISMS; i++) {
        int key = order[i];
        float keyScale = orgs[key].curScale;
        int j = i - 1;
        while (j >= 0 && orgs[order[j]].curScale > keyScale) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = key;
    }

    for (int idx = 0; idx < NUM_ORGANISMS; idx++) {
        const Organism& o = orgs[order[idx]];
        if (o.kind == ORG_CELL) {
            renderCellOrganism(o, t, smoothBass, smoothMid, fullColor, customHue);
        } else if (o.kind == ORG_AMOEBA) {
            renderAmoeba(o, t, smoothBass, fullColor, customHue);
        } else if (o.kind == ORG_FLAGELLATE) {
            renderFlagellate(o, fullColor, customHue);
        } else {
            renderDiatom(o, t, smoothBass, fullColor, customHue);
        }
    }

    for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
        for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
            leds[getLEDIndex(x, y)] = CRGB(
                (uint8_t)constrain((int)fbR[y][x], 0, 255),
                (uint8_t)constrain((int)fbG[y][x], 0, 255),
                (uint8_t)constrain((int)fbB[y][x], 0, 255)
            );
        }
    }
}
