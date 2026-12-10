#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>
#include <math.h>

// Hero (8-bit NES Legend of Zelda Link walk cycle in place, pace driven by audio)
// 0: Black/Transparent
// 1: Classic NES Zelda Green (Tunic, Cap, Eye highlight)
// 2: Classic NES Skin (Face, Nose, Hands)
// 3: Classic NES Russet Brown (Hair, Sleeves, Belt, Boots, Shield)
namespace {

struct HeroFrame {
    uint8_t width;
    uint8_t height;
    int8_t xOffset;
    int8_t yOffset;
    const uint8_t* pixels;
};

// Cel 0 (Top frame, 15x15): Wide stride — aligned at x=0, y=0 (head at y=14, feet on y=0)
static const uint8_t link_cel_0[15][15] = {
    {0,0,0,0,0,0,1,1,1,1,0,0,0,0,0},
    {0,0,0,0,1,1,1,1,1,3,3,3,3,0,0},
    {0,0,1,1,1,2,1,1,3,3,3,3,3,3,0},
    {0,1,1,1,1,2,2,3,3,3,3,3,3,0,0},
    {0,1,0,1,1,2,2,2,3,2,2,1,2,0,0},
    {0,0,0,1,3,3,2,2,3,2,2,3,2,2,2},
    {0,0,0,0,3,3,3,2,2,2,2,2,2,0,3},
    {0,0,0,0,0,1,1,1,1,2,2,2,2,0,3},
    {0,0,0,1,3,3,1,1,2,2,2,3,3,2,3},
    {0,0,0,3,3,3,3,3,2,2,2,1,3,2,3},
    {0,0,1,3,3,3,3,3,2,2,1,1,3,0,3},
    {0,0,1,1,3,3,3,3,1,1,1,3,0,0,3},
    {0,3,3,1,1,1,1,1,3,3,3,3,1,0,3},
    {0,3,3,3,1,1,1,1,1,1,1,1,3,3,0},
    {0,0,3,3,3,0,0,0,0,0,3,3,3,0,0}
};

// Cel 1 (Bottom frame, 15x16): Passing stride — aligned at x=1, y=0 so head stays
// horizontally locked with Cel 0, bobs up 1px cleanly, feet stay grounded on y=0,
// and shield thrusts 1px forward to x=15.
static const uint8_t link_cel_1[16][15] = {
    {0,0,0,0,0,1,1,1,1,0,0,0,0,0,0},
    {0,0,0,1,1,1,1,1,3,3,3,3,0,0,0},
    {0,1,1,1,2,1,1,3,3,3,3,3,3,0,0},
    {1,1,1,1,2,2,3,3,3,3,3,3,0,0,0},
    {1,0,1,1,2,2,2,3,2,2,1,2,0,0,3},
    {0,0,1,3,3,2,2,3,2,2,3,2,2,2,3},
    {0,0,0,3,3,3,2,2,2,2,2,2,0,0,3},
    {0,0,0,0,1,1,1,1,2,2,2,2,0,0,3},
    {0,0,3,1,1,1,1,1,1,1,3,3,3,2,3},
    {0,3,3,3,1,2,2,2,1,1,1,3,3,2,3},
    {0,3,3,3,3,2,2,2,1,1,1,3,3,0,3},
    {0,3,3,3,3,2,2,1,1,1,3,0,0,0,3},
    {0,0,1,3,3,1,1,3,3,3,3,0,0,0,3},
    {0,1,1,1,1,1,1,1,1,1,1,0,0,0,0},
    {0,0,0,0,3,3,3,3,0,0,0,0,0,0,0},
    {0,0,0,0,3,3,3,3,3,0,0,0,0,0,0}
};

static const HeroFrame hero_frames[2] = {
    {15, 15, 0, 0, (const uint8_t*)link_cel_0},
    {15, 16, 1, 0, (const uint8_t*)link_cel_1}
};

} // namespace

void drawHeroWalk() {
    FastLED.clear();

    unsigned long nowMs = millis();
    static unsigned long lastMs = 0;
    float dt = (lastMs == 0) ? 0.016f : (float)(nowMs - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = nowMs;

    float env = AudioProcessor::getVolumeEnvelope();

    float celsPerSec;
    if (LEDManager::isAnimatedMode()) {
        // Steady classic walk pace in autonomous animated mode
        celsPerSec = 1.9f;
    } else {
        // Relaxed walk pace at idle (~2.0 cels/s), accelerating smoothly with live sound up to 6.5 cels/s
        celsPerSec = 2.0f + (env / 1800.0f) * 4.5f;
        celsPerSec = constrain(celsPerSec, 2.0f, 6.5f);
    }

    static float animPhase = 0.0f;
    animPhase += celsPerSec * dt;
    if (animPhase >= 2.0f) {
        animPhase = fmodf(animPhase, 2.0f);
    }
    int currentFrame = ((int)animPhase) & 1;

    const HeroFrame& frame = hero_frames[currentFrame];

    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    for (int row = 0; row < frame.height; row++) {
        int y_pixel = frame.yOffset + (frame.height - 1 - row);
        if (y_pixel < 0 || y_pixel >= MATRIX_HEIGHT) continue;

        for (int col = 0; col < frame.width; col++) {
            int x_pixel = frame.xOffset + col;
            if (x_pixel < 0 || x_pixel >= MATRIX_WIDTH) continue;

            uint8_t pixelColorIdx = frame.pixels[row * frame.width + col];
            if (pixelColorIdx == 0) continue; // Transparent

            CRGB color;
            if (fullColor) {
                switch (pixelColorIdx) {
                    case 1: color = CRGB(118, 226, 16); break; // Classic NES Zelda Green (Tunic & Cap)
                    case 2: color = CRGB(250, 155, 58); break; // Classic NES Skin (Face & Hands)
                    case 3: color = CRGB(202, 70, 10); break;  // Classic NES Russet Brown (Hair/Boots/Shield)
                    default: color = CRGB::Black; break;
                }
            } else {
                // Tonal monochrome shading in the chosen hue to preserve sprite detail
                switch (pixelColorIdx) {
                    case 1: color = CHSV(customHue, 255, 255); break; // Tunic & Cap (vibrant)
                    case 2: color = CHSV(customHue, 110, 235); break; // Face & Hands (light tint)
                    case 3: color = CHSV(customHue, 255, 105); break; // Hair/Boots/Shield (deep shade)
                    default: color = CRGB::Black; break;
                }
            }
            leds[getLEDIndex((uint8_t)x_pixel, (uint8_t)y_pixel)] = color;
        }
    }
}
