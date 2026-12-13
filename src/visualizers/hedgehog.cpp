#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Hedgehog: 4-frame 16-bit Sonic figure-8 peel-out run cycle.
// Runs calmly at rest and accelerates into a blazing super-sprint with sound.
// Palette:
//   0: Transparent (Black)
//   1: Cobalt Blue (Quills / Body)
//   2: Light Blue Highlight (Head sheen)
//   3: Peach Skin (Ear / Muzzle / Belly / Arm)
//   4: White (Eye / Glove / Shoe stripe)
//   5: Bright Red (Shoes / Blur)
//   6: Dark Red (Motion-blur arc)
//   7: Charcoal Detail (Pupil / Nose / Accent)

namespace {

constexpr uint8_t HEDGEHOG_W = 15;
constexpr uint8_t HEDGEHOG_H = 16;
constexpr uint8_t HEDGEHOG_FRAMES = 4;

static const uint8_t hedgehog_sprites[HEDGEHOG_FRAMES][HEDGEHOG_H][HEDGEHOG_W] = {
    // Frame 0
    {
        {0,0,0,0,0,1,1,1,1,1,0,0,0,0,0},
        {0,0,0,0,1,1,1,1,1,1,1,1,1,1,0},
        {0,0,0,0,0,0,1,1,3,3,2,2,1,1,0},
        {0,0,0,0,1,1,1,1,1,1,2,2,2,1,0},
        {0,0,0,1,1,1,1,1,2,1,4,4,2,1,7},
        {0,0,0,0,0,1,1,1,1,1,4,4,7,1,7},
        {0,0,0,0,3,1,1,1,1,3,4,4,4,7,0},
        {0,0,3,3,3,4,4,4,1,3,3,3,3,3,0},
        {0,7,0,3,4,4,4,4,6,6,3,5,5,0,0},
        {7,5,1,1,1,1,4,4,7,4,4,5,5,0,0},
        {5,4,1,1,1,1,3,3,1,7,7,7,6,6,6},
        {5,4,5,1,1,0,1,1,7,4,4,4,6,0,6},
        {5,5,4,0,0,0,0,0,7,4,6,6,6,0,6},
        {7,4,4,6,0,0,0,0,0,7,6,6,6,0,0},
        {0,5,5,6,6,6,6,0,0,0,6,6,0,0,0},
        {0,0,7,6,6,6,6,6,0,0,0,0,0,0,0},
    },
    // Frame 1
    {
        {0,0,0,0,0,1,1,1,1,1,1,1,0,0,0},
        {0,0,0,0,0,1,1,1,1,1,1,1,1,1,1},
        {0,0,0,0,0,0,0,1,1,3,3,2,2,1,1},
        {0,0,0,0,0,1,1,1,1,1,2,2,2,1,1},
        {0,0,0,0,1,1,1,1,1,2,2,4,4,2,1},
        {0,0,0,0,0,1,1,1,1,1,1,4,4,7,7},
        {0,0,0,0,3,3,1,1,1,1,3,4,4,4,7},
        {0,0,0,3,3,5,5,5,5,5,3,3,3,3,0},
        {0,0,6,5,5,5,5,5,5,6,3,3,6,0,0},
        {0,6,6,5,5,5,5,4,4,0,4,4,0,0,0},
        {6,6,6,0,7,1,1,3,3,0,0,0,0,0,0},
        {6,6,0,0,0,0,1,1,1,0,0,0,6,6,0},
        {6,6,0,0,0,0,4,1,1,0,0,0,6,6,0},
        {0,6,0,0,0,6,4,4,0,0,0,6,6,6,0},
        {0,0,0,0,6,6,6,4,4,6,6,6,6,0,0},
        {0,0,0,0,7,6,6,6,6,6,7,0,0,0,0},
    },
    // Frame 2
    {
        {0,0,0,0,0,1,1,1,1,1,0,0,0,0,0},
        {0,0,0,0,1,1,1,1,1,1,1,1,1,1,0},
        {0,0,0,0,0,0,0,1,1,3,1,2,1,1,1},
        {0,0,0,0,0,1,1,1,1,1,2,2,2,1,1},
        {0,0,0,0,1,1,1,1,1,1,2,4,4,1,1},
        {0,0,0,0,0,0,1,1,1,1,2,4,4,4,7},
        {0,0,0,0,3,1,1,1,1,1,3,4,4,4,7},
        {0,0,0,3,3,4,4,4,4,5,3,3,3,3,0},
        {0,0,0,1,3,4,4,4,4,6,5,6,6,0,0},
        {0,0,1,1,1,1,4,4,3,0,4,6,6,6,0},
        {0,6,6,4,1,1,1,3,3,0,0,6,6,5,0},
        {0,6,6,1,1,1,1,1,1,1,0,4,5,7,0},
        {0,7,6,4,4,0,0,0,0,4,4,5,5,0,0},
        {0,7,6,6,0,0,0,0,0,4,5,5,7,0,0},
        {0,0,6,6,6,0,0,0,0,7,5,5,0,0,0},
        {0,0,0,7,6,6,6,6,6,0,7,0,0,0,0},
    },
    // Frame 3
    {
        {0,0,0,0,0,1,1,1,1,1,1,0,0,0,0},
        {0,0,0,0,0,1,1,1,1,3,1,1,1,1,1},
        {0,0,0,0,0,0,0,1,1,3,1,2,1,1,1},
        {0,0,0,0,0,1,1,1,1,1,2,2,2,1,1},
        {0,0,0,0,1,1,1,1,1,1,2,4,4,1,1},
        {0,0,0,0,0,1,1,1,1,1,2,4,4,4,7},
        {0,0,0,0,3,1,1,1,1,1,3,4,4,4,7},
        {0,0,0,3,3,4,4,4,1,3,3,3,3,3,0},
        {0,0,5,5,5,4,4,4,4,6,3,3,6,0,0},
        {0,5,5,5,1,1,4,4,3,0,4,4,0,0,0},
        {5,5,0,0,7,1,1,3,3,0,0,0,0,0,0},
        {5,5,0,0,0,0,1,1,0,0,0,0,0,6,0},
        {5,5,0,0,0,1,1,0,0,0,0,0,6,6,0},
        {0,5,0,0,4,4,4,0,0,0,6,6,6,6,0},
        {0,0,0,7,5,5,4,5,5,5,6,6,6,0,0},
        {0,0,0,0,7,5,5,4,5,6,7,0,0,0,0},
    }
};

} // namespace

void drawHedgehog() {
    FastLED.clear();

    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = nowMs;

    bool animated = LEDManager::isAnimatedMode();
    static float smoothEnergy = 0.0f;

    if (!animated) {
        float* bands = AudioProcessor::getFrequencyBands();
        float beat = max(max(bands[0], bands[1]), bands[2]);
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
        float raw = constrain(beat * 0.55f + envNorm * 0.50f, 0.0f, 1.0f);
        float alpha = (raw > smoothEnergy) ? min(1.0f, dt * 12.0f) : min(1.0f, dt * 3.0f);
        smoothEnergy += (raw - smoothEnergy) * alpha;
    } else {
        smoothEnergy *= (1.0f - min(1.0f, dt * 3.0f));
    }

    // Smooth run cadence: calm jog at rest (3.5 fps), blazing peel-out sprint on sound (up to 22 fps)
    float framesPerSec = animated ? 8.5f : (3.5f + smoothEnergy * 18.5f);

    static float animFrame = 0.0f;
    animFrame += framesPerSec * dt;
    if (animFrame >= (float)HEDGEHOG_FRAMES) {
        animFrame = fmodf(animFrame, (float)HEDGEHOG_FRAMES);
    }
    int currentFrame = (int)animFrame;
    if (currentFrame < 0 || currentFrame >= HEDGEHOG_FRAMES) currentFrame = 0;

    int xOffset = ((int)MATRIX_WIDTH - (int)HEDGEHOG_W) / 2;
    int yOffset = ((int)MATRIX_HEIGHT - (int)HEDGEHOG_H) / 2;

    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    for (int row = 0; row < HEDGEHOG_H; row++) {
        int yPixel = yOffset + (HEDGEHOG_H - 1 - row);
        if (yPixel < 0 || yPixel >= MATRIX_HEIGHT) continue;

        for (int col = 0; col < HEDGEHOG_W; col++) {
            int xPixel = xOffset + col;
            if (xPixel < 0 || xPixel >= MATRIX_WIDTH) continue;

            uint8_t idx = hedgehog_sprites[currentFrame][row][col];
            if (idx == 0) continue;

            CRGB color;
            if (fullColor) {
                switch (idx) {
                    case 1: color = CRGB(24, 68, 245);  break; // Sonic Cobalt Blue
                    case 2: color = CRGB(88, 136, 255); break; // Light Blue Highlight
                    case 3: color = CRGB(245, 178, 122); break; // Peach Skin
                    case 4: color = CRGB(255, 255, 255); break; // White (Eye / Glove / Stripe)
                    case 5: color = CRGB(245, 24, 24);  break; // Bright Red Shoes
                    case 6: color = CRGB(155, 14, 18);  break; // Dark Red Motion Blur
                    case 7: color = CRGB(16, 16, 24);   break; // Charcoal Pupil / Nose
                    default: color = CRGB::Black; break;
                }
            } else {
                // Tonal monochrome shading in the chosen hue
                switch (idx) {
                    case 1: color = CHSV(customHue, 255, 225); break;
                    case 2: color = CHSV(customHue, 180, 255); break;
                    case 3: color = CHSV(customHue, 110, 220); break;
                    case 4: color = CHSV(customHue, 40,  255); break;
                    case 5: color = CHSV((uint8_t)(customHue + 18), 255, 245); break;
                    case 6: color = CHSV((uint8_t)(customHue + 18), 255, 135); break;
                    case 7: color = CHSV(customHue, 240, 24);  break;
                    default: color = CRGB::Black; break;
                }
            }
            leds[getLEDIndex((uint8_t)xPixel, (uint8_t)yPixel)] = color;
        }
    }
}
