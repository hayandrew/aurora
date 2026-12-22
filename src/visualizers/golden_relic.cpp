#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>
#include <string.h>

// Golden Relic: A floating 3D equilateral triangular prism inspired by a piece of the Triforce.
// Rendered with genuine 3D geometry, perspective projection, directional gold shading,
// bevel-edge specular glints, 4x4 supersampled anti-aliasing (64x64 -> 16x16),
// and a subtle golden aura.
namespace {

static constexpr float TWO_PI_F = 6.283185307f;

// 4x4 supersampling internal resolution (64x64 on 16x16 matrix)
static constexpr int SS_SCALE = 4;
static constexpr int SS_W = MATRIX_WIDTH * SS_SCALE;
static constexpr int SS_H = MATRIX_HEIGHT * SS_SCALE;

// Fixed-point precision for subpixel rasterization (4 fractional bits)
static constexpr int FP_SHIFT = 4;
static constexpr float FP_SCALE = 16.0f;

struct Vec3 {
    float x, y, z;
};

struct TriDef {
    uint8_t v0, v1, v2;
    uint8_t faceIdx;
    int8_t adjFace[3]; // Adjacent face for edges (v0->v1, v1->v2, v2->v0), -1 = internal quad diagonal
};

// Shallow equilateral triangular prism (circumradius = 1.0, half-thickness = 0.24)
static constexpr float HALF_T = 0.24f;
static constexpr float SQRT3_2 = 0.86602540f;

static const Vec3 PRISM_VERTS[6] = {
    {  0.0f,      1.0f,  HALF_T }, // 0: Front top
    { -SQRT3_2,  -0.5f,  HALF_T }, // 1: Front bottom-left
    {  SQRT3_2,  -0.5f,  HALF_T }, // 2: Front bottom-right
    {  0.0f,      1.0f, -HALF_T }, // 3: Back top
    { -SQRT3_2,  -0.5f, -HALF_T }, // 4: Back bottom-left
    {  SQRT3_2,  -0.5f, -HALF_T }, // 5: Back bottom-right
};

// Outward unit normals for the 5 prism faces
static const Vec3 FACE_NORMALS[5] = {
    {  0.0f,     0.0f,  1.0f }, // 0: Front
    {  0.0f,     0.0f, -1.0f }, // 1: Back
    { -SQRT3_2,  0.5f,  0.0f }, // 2: Side 0 (edge 0-1)
    {  0.0f,    -1.0f,  0.0f }, // 3: Side 1 (edge 1-2)
    {  SQRT3_2,  0.5f,  0.0f }, // 4: Side 2 (edge 2-0)
};

// 8 CCW outward-facing triangles forming the closed convex prism
static const TriDef PRISM_TRIS[8] = {
    // Front & Back equilateral faces
    { 0, 1, 2, 0, {  2,  3,  4 } },
    { 3, 5, 4, 1, {  4,  3,  2 } },
    // Side 0 (0-1-4-3)
    { 0, 3, 4, 2, {  4,  1, -1 } },
    { 0, 4, 1, 2, { -1,  3,  0 } },
    // Side 1 (1-2-5-4)
    { 1, 4, 5, 3, {  2,  1, -1 } },
    { 1, 5, 2, 3, { -1,  4,  0 } },
    // Side 2 (2-0-3-5)
    { 2, 5, 3, 4, {  3,  1, -1 } },
    { 2, 3, 0, 4, { -1,  2,  0 } },
};

// Stationary key light (upper-left-front) and subtle warm rim fill (lower-right)
static constexpr Vec3 LIGHT_KEY  = { -0.420f,  0.520f,  0.744f }; // unit vector
static constexpr Vec3 LIGHT_FILL = {  0.577f, -0.577f,  0.577f }; // unit vector
// Half-vector H = normalize(LIGHT_KEY + (0, 0, 1))
static constexpr Vec3 HALF_VEC   = { -0.225f,  0.278f,  0.934f }; // unit vector

// Supersampled RGB framebuffer and coverage mask (0 = empty, 1 = covered)
static uint8_t fbR[SS_W * SS_H];
static uint8_t fbG[SS_W * SS_H];
static uint8_t fbB[SS_W * SS_H];
static uint8_t fbMask[SS_W * SS_H];

static bool initialized = false;

// Continuous, wrap-safe phase accumulators (incommensurate rates for endless non-repeating motion)
static float yawPhase = 0.0f;
static float pitchP1 = 0.0f, pitchP2 = 0.0f;
static float rollP1  = 0.0f, rollP2  = 0.0f;

static float driftX1 = 0.0f, driftX2 = 0.0f;
static float driftY1 = 0.0f, driftY2 = 0.0f;
static float depthP1 = 0.65f, depthP2 = 0.35f;
static float haloBreath = 0.0f;
static float smoothAudio = 0.0f;

static inline float wrapTwoPi(float a) {
    if (a >= TWO_PI_F) a -= TWO_PI_F;
    else if (a < 0.0f) a += TWO_PI_F;
    return a;
}

static inline float dot3(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// Reset to an upright, brightly lit golden Triforce optically centered on the panel
static void resetGoldenRelic() {
    yawPhase = 0.0f;
    pitchP1 = 0.0f;
    pitchP2 = 0.0f;
    rollP1 = 0.0f;
    rollP2 = 0.0f;
    driftX1 = 0.0f;
    driftX2 = 0.0f;
    driftY1 = TWO_PI_F - 0.35f;
    driftY2 = TWO_PI_F - 0.35f;
    depthP1 = 0.65f;
    depthP2 = 0.35f;
    haloBreath = 0.0f;
    smoothAudio = 0.0f;
    initialized = true;
}

// Map lighting intensity [0..1] + specular [0..1] to rich bronze -> amber -> yellow-gold -> golden-white
static CRGB shadeGold(float lit, float spec, bool fullColor, uint8_t customHue) {
    lit = constrain(lit, 0.0f, 1.0f);
    spec = constrain(spec, 0.0f, 1.0f);

    if (!fullColor) {
        // Custom Hue mode: metallic tone ramp in user's chosen hue with bright specular sheen
        uint8_t h = (uint8_t)(customHue + (int)((lit - 0.5f) * 14.0f));
        float satF = 245.0f - spec * 185.0f - max(0.0f, lit - 0.75f) * 90.0f;
        float valF = 38.0f + lit * 217.0f + spec * 120.0f;
        return CHSV(h, (uint8_t)constrain((int)satF, 25, 255), (uint8_t)constrain((int)valF, 0, 255));
    }

    // 3-stop gold metallic ramp:
    //   0.00 -> Deep Bronze (46, 20, 3)
    //   0.48 -> Rich Amber  (204, 114, 12)
    //   1.00 -> Bright Gold (255, 214, 52)
    float r, g, b;
    if (lit < 0.48f) {
        float t = lit * (1.0f / 0.48f);
        r = 46.0f  + (204.0f - 46.0f)  * t;
        g = 20.0f  + (114.0f - 20.0f)  * t;
        b = 3.0f   + (12.0f  - 3.0f)   * t;
    } else {
        float t = (lit - 0.48f) * (1.0f / 0.52f);
        r = 204.0f + (255.0f - 204.0f) * t;
        g = 114.0f + (214.0f - 114.0f) * t;
        b = 12.0f  + (52.0f  - 12.0f)  * t;
    }

    // Blend golden-white specular glint on top
    if (spec > 0.005f) {
        r += (255.0f - r) * spec;
        g += (248.0f - g) * spec;
        b += (210.0f - b) * spec;
    }

    return CRGB(
        (uint8_t)constrain((int)(r + 0.5f), 0, 255),
        (uint8_t)constrain((int)(g + 0.5f), 0, 255),
        (uint8_t)constrain((int)(b + 0.5f), 0, 255)
    );
}

} // namespace

void drawGoldenRelic() {
    // Frame delta time; reset to centered, upright golden Triforce on entry/re-entry
    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = 0.0f;
    if (!initialized || (lastMs != 0 && (nowMs - lastMs) > 400UL)) {
        resetGoldenRelic();
    } else {
        dt = (float)(nowMs - lastMs) * 0.001f;
        if (dt < 0.001f || dt > 0.06f) dt = 0.016f;
    }
    lastMs = nowMs;

    bool animated = LEDManager::isAnimatedMode();
    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    // Responsive, smoothly damped audio energy when mic is active
    if (!animated) {
        float* bands = AudioProcessor::getFrequencyBands();
        float bass = max(bands[0], bands[1]);
        float mid  = bands[2];
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
        float rawAudio = constrain(bass * 0.55f + mid * 0.20f + envNorm * 0.40f, 0.0f, 1.0f);
        float alpha = (rawAudio > smoothAudio) ? min(1.0f, dt * 7.5f) : min(1.0f, dt * 2.4f);
        smoothAudio += (rawAudio - smoothAudio) * alpha;
    } else {
        smoothAudio *= max(0.0f, 1.0f - dt * 2.5f);
    }

    // Advance organic 3D rotation phases:
    // - Continuous 360-deg Y spin with smooth face-on dwell (lingers near 0/180 deg, glides past edge-on)
    // - Bounded overlapping sinusoidal pitch (X) and roll (Z) so the upright Triforce shape
    //   presents clearly and frequently without tumbling upside-down or edge-locked
    // - Accelerates noticeably with sound (up to ~3.4x rotation and ~3.1x float/depth speed)
    float rotSpeed  = animated ? 1.0f : (1.0f + smoothAudio * 2.4f);
    float moveSpeed = animated ? 1.0f : (1.0f + smoothAudio * 2.1f);
    yawPhase = wrapTwoPi(yawPhase - dt * 0.52f * rotSpeed);
    pitchP1  = wrapTwoPi(pitchP1  + dt * 0.31f * rotSpeed);
    pitchP2  = wrapTwoPi(pitchP2  + dt * 0.19f * rotSpeed);
    rollP1   = wrapTwoPi(rollP1   + dt * 0.23f * rotSpeed);
    rollP2   = wrapTwoPi(rollP2   + dt * 0.13f * rotSpeed);

    // Smooth monotonic harmonic modulation: d(rotY)/d(yawPhase) = 1 - 0.48*cos(2*yawPhase) in [0.52, 1.48]
    float rotY = yawPhase - 0.24f * sinf(2.0f * yawPhase);
    float rotX = -0.36f * sinf(pitchP1) - 0.24f * sinf(pitchP2); // up to ~34 deg pitch
    float rotZ =  0.22f * sinf(rollP1)  + 0.14f * sinf(rollP2);  // up to ~20 deg roll

    // Advance overlapping zero-gravity drift and depth phases (also accelerated by sound)
    driftX1 = wrapTwoPi(driftX1 + dt * 0.21f * moveSpeed);
    driftX2 = wrapTwoPi(driftX2 + dt * 0.34f * moveSpeed);
    driftY1 = wrapTwoPi(driftY1 + dt * 0.17f * moveSpeed);
    driftY2 = wrapTwoPi(driftY2 + dt * 0.29f * moveSpeed);
    depthP1 = wrapTwoPi(depthP1 + dt * 0.19f * moveSpeed);
    depthP2 = wrapTwoPi(depthP2 + dt * 0.11f * moveSpeed);
    haloBreath = wrapTwoPi(haloBreath + dt * 0.85f * moveSpeed);

    // Build 3x3 Euler rotation matrix R = Rz * Ry * Rx (computed once per frame)
    float sx = sinf(rotX), cx = cosf(rotX);
    float sy = sinf(rotY), cy = cosf(rotY);
    float sz = sinf(rotZ), cz = cosf(rotZ);

    float m00 = cz * cy;
    float m01 = cz * sy * sx - sz * cx;
    float m02 = cz * sy * cx + sz * sx;

    float m10 = sz * cy;
    float m11 = sz * sy * sx + cz * cx;
    float m12 = sz * sy * cx - cz * sx;

    float m20 = -sy;
    float m21 = cy * sx;
    float m22 = cy * cx;

    // Perspective depth oscillation: apparent size varies smoothly between ~4.5 and ~12.8 px
    const float minDim = (float)min((int)MATRIX_WIDTH, (int)MATRIX_HEIGHT);
    const float scaleRef = minDim / 16.0f;
    const float focalPx = 18.0f * scaleRef;

    // Interpolate 1/camZ smoothly so the relic spends balanced time near, mid, and far
    float zWave = 0.5f + 0.36f * sinf(depthP1) + 0.14f * sinf(depthP2); // [0..1]
    zWave = constrain(zWave, 0.0f, 1.0f);
    const float invCamFar  = 1.0f / 7.2f; // ~4.3px apparent width
    const float invCamNear = 1.0f / 2.6f; // ~12.0px apparent width (~13.5px max span)
    float invCamZ = invCamFar + (invCamNear - invCamFar) * zWave;
    float camZ = 1.0f / invCamZ;

    // Approximate apparent radius in LED pixels (used for framing drift and halo)
    float apparentR = (1.0f * focalPx) * invCamZ;

    // Overlapping sinusoidal zero-gravity drift, framed to avoid harsh edge clipping
    float maxDriftX = max(0.8f, ((float)MATRIX_WIDTH * 0.5f) - apparentR * 0.82f - 0.5f);
    float maxDriftY = max(0.8f, ((float)MATRIX_HEIGHT * 0.5f) - apparentR * 0.82f - 0.5f);
    float dxWave = 0.62f * sinf(driftX1) + 0.38f * sinf(driftX2);
    float dyWave = 0.62f * sinf(driftY1) + 0.38f * sinf(driftY2);

    float screenCX = ((float)MATRIX_WIDTH  - 1.0f) * 0.5f + dxWave * maxDriftX;
    float screenCY = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f + dyWave * maxDriftY;

    // Rotate 6 prism vertices and project to 64x64 supersampled coordinates
    Vec3 rotV[6];
    float projX[6], projY[6];
    int32_t fpX[6], fpY[6];

    const float ssOriginX = (screenCX + 0.5f) * (float)SS_SCALE;
    const float ssOriginY = (screenCY + 0.5f) * (float)SS_SCALE;
    const float focalSS = focalPx * (float)SS_SCALE;

    for (int i = 0; i < 6; i++) {
        const Vec3& v = PRISM_VERTS[i];
        float rx = m00 * v.x + m01 * v.y + m02 * v.z;
        float ry = m10 * v.x + m11 * v.y + m12 * v.z;
        float rz = m20 * v.x + m21 * v.y + m22 * v.z;
        rotV[i] = { rx, ry, rz };

        float invZ = 1.0f / (camZ - rz);
        float px = ssOriginX + rx * focalSS * invZ;
        float py = ssOriginY + ry * focalSS * invZ;
        projX[i] = px;
        projY[i] = py;
        fpX[i] = (int32_t)lroundf(px * FP_SCALE);
        fpY[i] = (int32_t)lroundf(py * FP_SCALE);
    }

    // Rotate the 5 face normals and precompute per-face base colors
    Vec3 rotN[5];
    CRGB faceCol[5];
    for (int f = 0; f < 5; f++) {
        const Vec3& n = FACE_NORMALS[f];
        Vec3 rn = {
            m00 * n.x + m01 * n.y + m02 * n.z,
            m10 * n.x + m11 * n.y + m12 * n.z,
            m20 * n.x + m21 * n.y + m22 * n.z
        };
        rotN[f] = rn;

        float ndotl  = max(0.0f, dot3(rn, LIGHT_KEY));
        float ndotl2 = max(0.0f, dot3(rn, LIGHT_FILL));
        float ndoth  = max(0.0f, dot3(rn, HALF_VEC));
        // Sharp metallic face specular (ndoth^16 via repeated squaring, no powf)
        float s2 = ndoth * ndoth;
        float s4 = s2 * s2;
        float s8 = s4 * s4;
        float faceSpec = s8 * s8 * 0.72f;

        // Rich dynamic range from deep bronze shadow to bright yellow-gold highlight
        float lit = 0.14f + 0.80f * ndotl + 0.14f * ndotl2 + smoothAudio * 0.06f;
        faceCol[f] = shadeGold(lit, faceSpec, fullColor, customHue);
    }

    // Clear supersampled coverage mask (only track dirty bounding box for fast downsampling)
    memset(fbMask, 0, sizeof(fbMask));
    int dirtyMinX = SS_W, dirtyMaxX = -1;
    int dirtyMinY = SS_H, dirtyMaxY = -1;

    // Edge bevel width in subpixels (scales subtly with apparent size)
    float edgeWidthSS = 1.45f + apparentR * 0.16f;

    // Rasterize all front-facing triangles into the 64x64 supersampled buffer.
    // Because the prism is convex, perspective back-face culling (area > 0) guarantees
    // exact visibility and occlusion with zero overlapping front faces.
    for (int t = 0; t < 8; t++) {
        const TriDef& tri = PRISM_TRIS[t];
        int i0 = tri.v0, i1 = tri.v1, i2 = tri.v2;

        int32_t x0 = fpX[i0], y0 = fpY[i0];
        int32_t x1 = fpX[i1], y1 = fpY[i1];
        int32_t x2 = fpX[i2], y2 = fpY[i2];

        // 2D signed area in fixed-point (> 0 means CCW front-facing under perspective)
        int32_t area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
        if (area <= 0) continue;

        // Tight integer subpixel bounding box
        int minX = (min(x0, min(x1, x2)) >> FP_SHIFT);
        int maxX = (max(x0, max(x1, x2)) >> FP_SHIFT) + 1;
        int minY = (min(y0, min(y1, y2)) >> FP_SHIFT);
        int maxY = (max(y0, max(y1, y2)) >> FP_SHIFT) + 1;

        if (minX < 0) minX = 0;
        if (minY < 0) minY = 0;
        if (maxX >= SS_W) maxX = SS_W - 1;
        if (maxY >= SS_H) maxY = SS_H - 1;
        if (minX > maxX || minY > maxY) continue;

        if (minX < dirtyMinX) dirtyMinX = minX;
        if (maxX > dirtyMaxX) dirtyMaxX = maxX;
        if (minY < dirtyMinY) dirtyMinY = minY;
        if (maxY > dirtyMaxY) dirtyMaxY = maxY;

        // Precompute edge bevel thresholds and golden-white glint colors for the 3 edges
        const CRGB baseC = faceCol[tri.faceIdx];
        int32_t eThresh[3] = { -1, -1, -1 };
        CRGB eCol[3] = { baseC, baseC, baseC };

        int evA[3] = { i0, i1, i2 };
        int evB[3] = { i1, i2, i0 };
        for (int e = 0; e < 3; e++) {
            int8_t adj = tri.adjFace[e];
            if (adj < 0) continue; // Internal quad diagonal: no edge highlight

            float edx = projX[evB[e]] - projX[evA[e]];
            float edy = projY[evB[e]] - projY[evA[e]];
            float eLen = sqrtf(edx * edx + edy * edy);
            eThresh[e] = (int32_t)(edgeWidthSS * 256.0f * eLen);

            // Bevel normal = normalized sum of this face's normal and adjacent face's normal
            Vec3 bn = {
                rotN[tri.faceIdx].x + rotN[adj].x,
                rotN[tri.faceIdx].y + rotN[adj].y,
                rotN[tri.faceIdx].z + rotN[adj].z
            };
            float bLen2 = dot3(bn, bn);
            if (bLen2 > 1e-5f) {
                float invBLen = 1.0f / sqrtf(bLen2);
                bn.x *= invBLen;
                bn.y *= invBLen;
                bn.z *= invBLen;
            }

            float bNdotL = max(0.0f, dot3(bn, LIGHT_KEY));
            float bNdotH = max(0.0f, dot3(bn, HALF_VEC));
            // Crisp specular glint along edges catching the light (bNdotH^20 via repeated squaring)
            float g2 = bNdotH * bNdotH;
            float g4 = g2 * g2;
            float g8 = g4 * g4;
            float g16 = g8 * g8;
            float glint = constrain((g16 * g4) * 1.45f + (g8 * 0.16f), 0.0f, 1.0f);

            // Edge bevel is slightly brighter than the face, flashing golden-white on glints
            float edgeLit = constrain(0.32f + 0.68f * bNdotL + smoothAudio * 0.08f, 0.0f, 1.0f);
            CRGB glintC = shadeGold(edgeLit, glint, fullColor, customHue);
            // Blend gently with face color so dark edges stay refined while glints pop
            uint8_t blendAmt = (uint8_t)constrain((int)(115.0f + glint * 140.0f), 115, 255);
            eCol[e] = blend(baseC, glintC, blendAmt);
        }

        // Edge function incremental steps (subpixel centers at px*16 + 8)
        int32_t dx01 = x1 - x0, dy01 = y1 - y0;
        int32_t dx12 = x2 - x1, dy12 = y2 - y1;
        int32_t dx20 = x0 - x2, dy20 = y0 - y2;

        int32_t stepX0 = -dy01 << FP_SHIFT;
        int32_t stepY0 =  dx01 << FP_SHIFT;
        int32_t stepX1 = -dy12 << FP_SHIFT;
        int32_t stepY1 =  dx12 << FP_SHIFT;
        int32_t stepX2 = -dy20 << FP_SHIFT;
        int32_t stepY2 =  dx20 << FP_SHIFT;

        int32_t startPx = (minX << FP_SHIFT) + (1 << (FP_SHIFT - 1));
        int32_t startPy = (minY << FP_SHIFT) + (1 << (FP_SHIFT - 1));

        int32_t rowE0 = dx01 * (startPy - y0) - dy01 * (startPx - x0);
        int32_t rowE1 = dx12 * (startPy - y1) - dy12 * (startPx - x1);
        int32_t rowE2 = dx20 * (startPy - y2) - dy20 * (startPx - x2);

        for (int py = minY; py <= maxY; py++) {
            int32_t e0 = rowE0;
            int32_t e1 = rowE1;
            int32_t e2 = rowE2;
            int rowOff = py * SS_W;

            for (int px = minX; px <= maxX; px++) {
                if ((e0 | e1 | e2) >= 0) {
                    CRGB c = baseC;
                    // Check if subpixel lies on a defined prism bevel edge (pick strongest edge if near corner)
                    if (e0 < eThresh[0]) {
                        c = eCol[0];
                    }
                    if (e1 < eThresh[1]) {
                        c = (e0 < eThresh[0] && eCol[1].r + eCol[1].g < c.r + c.g) ? c : eCol[1];
                    }
                    if (e2 < eThresh[2]) {
                        c = ((e0 < eThresh[0] || e1 < eThresh[1]) && eCol[2].r + eCol[2].g < c.r + c.g) ? c : eCol[2];
                    }

                    int idx = rowOff + px;
                    fbR[idx] = c.r;
                    fbG[idx] = c.g;
                    fbB[idx] = c.b;
                    fbMask[idx] = 1;
                }
                e0 += stepX0;
                e1 += stepX1;
                e2 += stepX2;
            }
            rowE0 += stepY0;
            rowE1 += stepY1;
            rowE2 += stepY2;
        }
    }

    // 1. Render pitch-black background + very subtle, transparent golden halo around the relic
    float haloRadius = apparentR * 1.60f + 1.1f;
    float haloR2 = haloRadius * haloRadius;
    float invHaloR2 = 1.0f / max(1.0f, haloR2);
    float haloIntensity = 0.065f + 0.015f * sinf(haloBreath) + smoothAudio * 0.045f;

    CRGB haloTint = fullColor ? CRGB(255, 145, 16) : CHSV(customHue, 235, 255);

    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        float dy = (float)y - screenCY;
        float dy2 = dy * dy;
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            float dx = (float)x - screenCX;
            float d2 = dx * dx + dy2;
            CRGB bg = CRGB::Black;
            if (d2 < haloR2) {
                float u = 1.0f - d2 * invHaloR2;
                float u2 = u * u;
                float falloff = u2 * u2 * haloIntensity; // Smooth quartic glow, zero sqrtf/expf
                bg.r = (uint8_t)(haloTint.r * falloff);
                bg.g = (uint8_t)(haloTint.g * falloff);
                bg.b = (uint8_t)(haloTint.b * falloff);
            }
            leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = bg;
        }
    }

    // 2. Downsample 64x64 supersampled relic via 4x4 area averaging and composite over halo
    if (dirtyMaxX >= dirtyMinX && dirtyMaxY >= dirtyMinY) {
        int ledMinX = dirtyMinX / SS_SCALE;
        int ledMaxX = dirtyMaxX / SS_SCALE;
        int ledMinY = dirtyMinY / SS_SCALE;
        int ledMaxY = dirtyMaxY / SS_SCALE;

        for (int ly = ledMinY; ly <= ledMaxY; ly++) {
            int syBase = ly * SS_SCALE;
            for (int lx = ledMinX; lx <= ledMaxX; lx++) {
                int sxBase = lx * SS_SCALE;
                uint16_t sumR = 0, sumG = 0, sumB = 0;
                uint8_t cov = 0;

                for (int dy = 0; dy < SS_SCALE; dy++) {
                    int rowOff = (syBase + dy) * SS_W + sxBase;
                    for (int dx = 0; dx < SS_SCALE; dx++) {
                        int idx = rowOff + dx;
                        if (fbMask[idx]) {
                            sumR += fbR[idx];
                            sumG += fbG[idx];
                            sumB += fbB[idx];
                            cov++;
                        }
                    }
                }

                if (cov == 0) continue;

                uint16_t ledIdx = getLEDIndex((uint8_t)lx, (uint8_t)ly);
                if (cov == (SS_SCALE * SS_SCALE)) {
                    // Fully covered pixel: pure area-averaged relic color
                    leds[ledIdx] = CRGB(
                        (uint8_t)((sumR + 8) >> 4),
                        (uint8_t)((sumG + 8) >> 4),
                        (uint8_t)((sumB + 8) >> 4)
                    );
                } else {
                    // Partially covered edge pixel: premultiplied alpha composite over halo
                    CRGB bg = leds[ledIdx];
                    uint8_t invCov = (SS_SCALE * SS_SCALE) - cov;
                    uint16_t r = sumR + (uint16_t)bg.r * invCov + 8;
                    uint16_t g = sumG + (uint16_t)bg.g * invCov + 8;
                    uint16_t b = sumB + (uint16_t)bg.b * invCov + 8;
                    leds[ledIdx] = CRGB(
                        (uint8_t)min<uint16_t>(255, r >> 4),
                        (uint8_t)min<uint16_t>(255, g >> 4),
                        (uint8_t)min<uint16_t>(255, b >> 4)
                    );
                }
            }
        }
    }
}
