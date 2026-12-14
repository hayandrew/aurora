#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Spotlights: Three soft, antialiased Red, Green, and Blue stage spotlights
// sweep smoothly across the panel, mixing additively into Yellow, Cyan,
// Magenta, and White wherever their beams cross (optimized for ESP32-S3 & C3).
namespace {

static float phaseX[3] = { 0.3f, 2.4f, 4.7f };
static float phaseY[3] = { 1.1f, 3.8f, 5.5f };
static float smoothBand[3] = { 0.0f, 0.0f, 0.0f };
static float smoothEnergy = 0.0f;

// Incommensurate base frequencies so the 3 spotlights cross in ever-changing patterns
static constexpr float FREQ_X[3] = { 0.62f, 0.79f, 0.51f };
static constexpr float FREQ_Y[3] = { 0.47f, 0.58f, 0.73f };

} // namespace

void drawSpotlights() {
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
        float raw[3] = {
            constrain((bands[0] + bands[1] * 0.5f) * 0.65f, 0.0f, 1.0f), // Red <- Bass
            constrain((bands[1] + bands[2]) * 0.55f,        0.0f, 1.0f), // Green <- Mids
            constrain((bands[2] * 0.5f + bands[3]) * 0.65f, 0.0f, 1.0f)  // Blue <- Highs
        };
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 2600.0f, 0.0f, 1.0f);
        float rawEnergy = constrain((raw[0] + raw[1] + raw[2]) * 0.25f + envNorm * 0.25f, 0.0f, 1.0f);

        for (int i = 0; i < 3; i++) {
            float a = (raw[i] > smoothBand[i]) ? min(1.0f, dt * 11.0f) : min(1.0f, dt * 3.5f);
            smoothBand[i] += (raw[i] - smoothBand[i]) * a;
        }
        float ea = (rawEnergy > smoothEnergy) ? min(1.0f, dt * 9.0f) : min(1.0f, dt * 3.0f);
        smoothEnergy += (rawEnergy - smoothEnergy) * ea;
    } else {
        float fade = max(0.0f, 1.0f - dt * 3.0f);
        for (int i = 0; i < 3; i++) smoothBand[i] *= fade;
        smoothEnergy *= fade;
    }

    // Advance spotlight sweep phases (sound accelerates the stage sweep smoothly)
    float speedMult = 1.0f + smoothEnergy * 1.45f;
    for (int i = 0; i < 3; i++) {
        phaseX[i] += dt * FREQ_X[i] * speedMult;
        phaseY[i] += dt * FREQ_Y[i] * speedMult;
        if (phaseX[i] > 62.83185f) phaseX[i] -= 62.83185f;
        if (phaseY[i] > 62.83185f) phaseY[i] -= 62.83185f;
    }

    const float cx = ((float)MATRIX_WIDTH - 1.0f) * 0.5f;
    const float cy = ((float)MATRIX_HEIGHT - 1.0f) * 0.5f;
    const float minDim = (float)min((int)MATRIX_WIDTH, (int)MATRIX_HEIGHT);

    // Precompute spotlight centers, radii, and intensities outside the pixel loop (zero sinf/sqrtf per pixel)
    const float ampX = ((float)MATRIX_WIDTH - 1.0f) * 0.36f;
    const float ampY = ((float)MATRIX_HEIGHT - 1.0f) * 0.36f;
    const float baseR = max(3.6f, minDim * 0.30f);

    float sx[3], sy[3], r2[3], invR2[3], gain[3];
    for (int i = 0; i < 3; i++) {
        sx[i] = cx + sinf(phaseX[i]) * ampX;
        sy[i] = cy + cosf(phaseY[i]) * ampY;
        float r = baseR + smoothBand[i] * (minDim * 0.09f);
        r2[i] = r * r;
        invR2[i] = 1.0f / max(0.25f, r2[i]);
        gain[i] = 0.78f + smoothBand[i] * 0.22f;
    }

    // Precompute Custom Hue base colors if needed
    CRGB customCols[3];
    if (!fullColor) {
        customCols[0] = CHSV(customHue, 240, 255);
        customCols[1] = CHSV((uint8_t)(customHue + 30), 235, 255);
        customCols[2] = CHSV((uint8_t)(customHue - 30), 235, 255);
    }

    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        float fy = (float)y;
        float dy0 = fy - sy[0];
        float dy1 = fy - sy[1];
        float dy2 = fy - sy[2];
        float dy0_2 = dy0 * dy0;
        float dy1_2 = dy1 * dy1;
        float dy2_2 = dy2 * dy2;

        for (int x = 0; x < MATRIX_WIDTH; x++) {
            float fx = (float)x;
            float dx0 = fx - sx[0];
            float dx1 = fx - sx[1];
            float dx2 = fx - sx[2];

            float d2_0 = dx0 * dx0 + dy0_2;
            float d2_1 = dx1 * dx1 + dy1_2;
            float d2_2 = dx2 * dx2 + dy2_2;

            float b0 = 0.0f;
            if (d2_0 < r2[0]) {
                float t = 1.0f - d2_0 * invR2[0];
                b0 = (t * t * (3.0f - 2.0f * t)) * gain[0];
            }

            float b1 = 0.0f;
            if (d2_1 < r2[1]) {
                float t = 1.0f - d2_1 * invR2[1];
                b1 = (t * t * (3.0f - 2.0f * t)) * gain[1];
            }

            float b2 = 0.0f;
            if (d2_2 < r2[2]) {
                float t = 1.0f - d2_2 * invR2[2];
                b2 = (t * t * (3.0f - 2.0f * t)) * gain[2];
            }

            if (fullColor) {
                // True additive RGB spotlight mixing:
                // R+G = Yellow, G+B = Cyan, R+B = Magenta, R+G+B = White
                leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = CRGB(
                    (uint8_t)constrain((int)(b0 * 255.0f), 0, 255),
                    (uint8_t)constrain((int)(b1 * 255.0f), 0, 255),
                    (uint8_t)constrain((int)(b2 * 255.0f), 0, 255)
                );
            } else {
                float r = customCols[0].r * b0 + customCols[1].r * b1 + customCols[2].r * b2;
                float g = customCols[0].g * b0 + customCols[1].g * b1 + customCols[2].g * b2;
                float b = customCols[0].b * b0 + customCols[1].b * b1 + customCols[2].b * b2;
                leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = CRGB(
                    (uint8_t)constrain((int)r, 0, 255),
                    (uint8_t)constrain((int)g, 0, 255),
                    (uint8_t)constrain((int)b, 0, 255)
                );
            }
        }
    }
}
