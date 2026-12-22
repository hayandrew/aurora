#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>

// Fireplace: Cozy 16x16 hearth with glowing ember bed, swaying layered flames,
// rising crackling sparks, subtle audio/ambient stoking, and native single-hue HSV support.
namespace {

struct HearthSpark {
    float x;
    float y;
    float vy;
    uint8_t wobblePhase;
    uint8_t life;
    bool highFlyer;
    bool active;
};

static uint8_t heat[MATRIX_WIDTH][MATRIX_HEIGHT] = {{0}};
static HearthSpark sparks[8] = {};

// Warm blackbody hearth color ramp (deep cherry embers -> rich orange -> golden core)
static CRGB heatToFireplaceColor(uint8_t h, bool fullColor, uint8_t customHue) {
    if (h < 16) return CRGB::Black;

    if (!fullColor) {
        // Native single-hue fire: deep saturated outer flame, bright incandescent core
        uint8_t v = (h < 180)
                        ? (uint8_t)(((uint16_t)(h - 16) * 240) / 164 + 15)
                        : 255;
        uint8_t s = (h > 185)
                        ? (uint8_t)(255 - ((uint16_t)(h - 185) * 165) / 70)
                        : 255;
        return CHSV(customHue, s, v);
    }

    if (h < 96) {
        // Deep glowing charcoal / cherry red
        uint8_t t = (uint8_t)(((uint16_t)(h - 16) * 255) / 80);
        return CRGB(scale8(t, 200) + 12, scale8(t, 14), 0);
    } else if (h < 188) {
        // Rich warm hearth orange
        uint8_t t = (uint8_t)(((uint16_t)(h - 96) * 255) / 92);
        return CRGB(212 + scale8(t, 43), 14 + scale8(t, 126), 0);
    } else {
        // Bright golden-amber to incandescent yellow-white core
        uint8_t t = (uint8_t)(((uint16_t)(h - 188) * 255) / 67);
        return CRGB(255, 140 + scale8(t, 105), scale8(t, 85));
    }
}

} // namespace

void drawFireplace() {
    static uint16_t noiseZ = 0;
    static float smoothedStoke = 0.25f;
    static unsigned long lastStepMs = 0;

    unsigned long now = millis();
    // Pace heat diffusion smoothly (~30 Hz) so flames flicker naturally on both C3 (40 FPS) and S3 (60 FPS)
    bool doStep = (now - lastStepMs >= 33);
    if (doStep) {
        lastStepMs = now;
        noiseZ += 14;
    }

    // Determine flame intensity ("stoke"):
    // - Sound mode: cozy baseline fire that flares warmly with voice/music envelope
    // - Animated mode: slow, relaxing autonomous fireplace breathing
    float targetStoke;
    if (LEDManager::isAnimatedMode()) {
        uint8_t slowBreath = inoise8(noiseZ >> 2, 137);
        uint8_t medFlicker = inoise8(noiseZ >> 1, 511);
        targetStoke = 0.28f + ((float)slowBreath / 255.0f) * 0.34f + ((float)medFlicker / 255.0f) * 0.14f;
    } else {
        float env = AudioProcessor::getVolumeEnvelope();
        float audioBoost = constrain(env / 3200.0f, 0.0f, 1.0f);
        targetStoke = 0.26f + audioBoost * 0.74f;
    }

    if (targetStoke > smoothedStoke) {
        smoothedStoke = smoothedStoke * 0.72f + targetStoke * 0.28f;
    } else {
        smoothedStoke = smoothedStoke * 0.93f + targetStoke * 0.07f;
    }

    if (doStep) {
        // Gentle horizontal wind sway (-1, 0, or +1 bias) from slow Simplex noise
        uint8_t windNoise = inoise8(noiseZ >> 1, 901);
        int windBias = (windNoise < 96) ? -1 : ((windNoise > 160) ? 1 : 0);

        // 1. Cool every cell, with stronger cooling near the outer edges to form a natural hearth arch
        uint8_t baseCoolMax = (uint8_t)(28 - (uint8_t)(smoothedStoke * 11.0f)); // 28 quiet -> 17 stoked
        if (baseCoolMax < 14) baseCoolMax = 14;
        uint8_t baseCoolMin = baseCoolMax / 2;

        for (int x = 0; x < MATRIX_WIDTH; x++) {
            // Distance from center (0 at center cols 7-8, up to 7 at edges 0 and 15)
            int edgeDist = (x < 8) ? (7 - x) : (x - 8);
            uint8_t edgePenalty = (edgeDist >= 5) ? (uint8_t)((edgeDist - 4) * 9) : 0;
            // High-frequency per-column noise carves jagged notches between rising flame tongues
            uint8_t tongueNoise = inoise8(x * 84 + (noiseZ >> 1), noiseZ * 2);
            uint8_t troughCool = (tongueNoise < 120) ? (uint8_t)((120 - tongueNoise) >> 3) : 0;

            for (int y = 0; y < MATRIX_HEIGHT; y++) {
                uint8_t cool = random8(baseCoolMin, baseCoolMax) + edgePenalty;
                if (y >= 4) {
                    cool = qadd8(cool, troughCool);
                }
                // Extra fade near the very top so jagged tips lick cleanly into dark chimney space
                if (y >= 11) {
                    cool = qadd8(cool, (uint8_t)((y - 10) * 4));
                }
                heat[x][y] = qsub8(heat[x][y], cool);
            }
        }

        // 2. Convection: wider blend near ember bed, narrow vertical rise higher up for sharp jagged tips
        for (int y = MATRIX_HEIGHT - 1; y >= 2; y--) {
            for (int x = 0; x < MATRIX_WIDTH; x++) {
                int sx = x - windBias;
                int xDrift = constrain(sx, 0, MATRIX_WIDTH - 1);

                uint16_t sum;
                if (y < 6) {
                    int xLeft  = (x > 0) ? (x - 1) : 0;
                    int xRight = (x < MATRIX_WIDTH - 1) ? (x + 1) : (MATRIX_WIDTH - 1);
                    sum = (uint16_t)heat[x][y - 1] * 3
                        + (uint16_t)heat[xDrift][y - 1] * 2
                        + (uint16_t)heat[x][y - 2] * 2
                        + (uint16_t)heat[xLeft][y - 1]
                        + (uint16_t)heat[xRight][y - 1];
                    heat[x][y] = (uint8_t)(sum / 9);
                } else {
                    sum = (uint16_t)heat[x][y - 1] * 4
                        + (uint16_t)heat[xDrift][y - 1] * 2
                        + (uint16_t)heat[x][y - 2] * 3;
                    heat[x][y] = (uint8_t)(sum / 9);
                }
            }
        }
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            int xLeft  = (x > 0) ? (x - 1) : 0;
            int xRight = (x < MATRIX_WIDTH - 1) ? (x + 1) : (MATRIX_WIDTH - 1);
            heat[x][1] = (uint8_t)(((uint16_t)heat[x][0] * 4 + heat[xLeft][0] + heat[xRight][0] + heat[x][1] * 2) / 8);
        }

        // 3. Feed the ember bed at y = 0..1 with organic hot spots and hearth-centered intensity
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            int edgeDist = (x < 8) ? (7 - x) : (x - 8);
            // Taper embers toward outer hearth walls (cols 0 and 15 stay dim glowing brick/ash)
            uint8_t colNoise = inoise8(x * 52, noiseZ);
            int targetBase;
            if (edgeDist >= 7) {
                targetBase = 35 + (colNoise >> 2); // Outer edges: soft dim warm glow
            } else if (edgeDist == 6) {
                targetBase = 95 + (colNoise >> 2) + (int)(smoothedStoke * 35.0f);
            } else {
                targetBase = 145 + (colNoise >> 2) + (int)(smoothedStoke * 60.0f);
            }
            targetBase = constrain(targetBase, 30, 255);

            // Smoothly blend ember bed and add occasional flame flare bursts in the center
            heat[x][0] = (uint8_t)(((uint16_t)heat[x][0] * 3 + (uint16_t)targetBase * 5) / 8);
            if (edgeDist <= 5 && random8() < (uint8_t)(48 + smoothedStoke * 55.0f)) {
                uint8_t flare = random8(170, 255);
                heat[x][1] = qadd8(heat[x][1], flare >> 2);
                if (heat[x][1] < flare) {
                    heat[x][1] = (uint8_t)(((uint16_t)heat[x][1] + flare) / 2);
                }
            }
        }

        // 4. Spawn & advance rising crackling sparks
        uint8_t sparkChance = (uint8_t)(16 + smoothedStoke * 38.0f);
        if (random8() < sparkChance) {
            for (int i = 0; i < 8; i++) {
                if (!sparks[i].active) {
                    sparks[i].active = true;
                    sparks[i].highFlyer = (random8(100) < 8); // Occasional ember rides the updraft to the top
                    sparks[i].x = (float)random(2, MATRIX_WIDTH - 2);
                    sparks[i].y = (float)random(2, 6);
                    if (sparks[i].highFlyer) {
                        sparks[i].vy = 0.36f + (float)random(0, 18) / 100.0f + smoothedStoke * 0.12f;
                        sparks[i].life = 255;
                    } else {
                        sparks[i].vy = 0.22f + (float)random(0, 24) / 100.0f + smoothedStoke * 0.14f;
                        sparks[i].life = random8(150, 245);
                    }
                    sparks[i].wobblePhase = random8();
                    break;
                }
            }
        }

        for (int i = 0; i < 8; i++) {
            if (!sparks[i].active) continue;
            sparks[i].y += sparks[i].vy;
            sparks[i].wobblePhase += 22;
            int8_t sway = (int8_t)(sin8(sparks[i].wobblePhase) - 128);
            sparks[i].x += ((float)sway / 128.0f) * 0.18f + (float)windBias * 0.06f;

            uint8_t decay = sparks[i].highFlyer ? 7 : ((sparks[i].y > 10.0f) ? 20 : 12);
            if (sparks[i].life <= decay || sparks[i].y >= MATRIX_HEIGHT ||
                sparks[i].x < 0.0f || sparks[i].x >= MATRIX_WIDTH) {
                sparks[i].active = false;
            } else {
                sparks[i].life -= decay;
            }
        }
    }

    // 5. Render flame field + smoldering coal bed + sparks
    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
        // Slow smoldering coal variation per column
        uint8_t coalNoise = inoise8((uint16_t)x * 86, noiseZ >> 1);

        for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
            uint8_t h = heat[x][y];
            CRGB color = heatToFireplaceColor(h, fullColor, customHue);

            // Smoldering coal bed across the bottom of the hearth (y == 0, with subtle embers at y == 1)
            if (y == 0) {
                uint8_t emberGlow = (uint8_t)min(255, (int)(35 + scale8(coalNoise, 175) + (uint8_t)(smoothedStoke * 45.0f)));
                CRGB coalCol = fullColor
                                   ? CRGB(emberGlow, scale8(emberGlow, 34), 0)
                                   : CRGB(CHSV(customHue, 250, emberGlow));
                color = blend(color, coalCol, 215);
            } else if (y == 1) {
                uint8_t coalMix = (coalNoise > 110) ? (uint8_t)((coalNoise - 110) >> 1) : 0;
                CRGB coalRim = fullColor
                                   ? CRGB(130, 18, 0)
                                   : CRGB(CHSV(customHue, 250, 110));
                color = blend(color, coalRim, coalMix);
            }

            leds[getLEDIndex(x, y)] = color;
        }
    }

    // Overlay crackling sparks
    for (int i = 0; i < 8; i++) {
        if (!sparks[i].active) continue;
        int sx = (int)roundf(sparks[i].x);
        int sy = (int)roundf(sparks[i].y);
        if (sx >= 0 && sx < MATRIX_WIDTH && sy >= 0 && sy < MATRIX_HEIGHT) {
            CRGB sparkColor = fullColor
                                  ? CRGB(sparks[i].life, scale8(sparks[i].life, 155), scale8(sparks[i].life, 28))
                                  : CRGB(CHSV(customHue, 140, sparks[i].life));
            uint16_t idx = getLEDIndex(sx, sy);
            leds[idx] += sparkColor;
        }
    }
}
