#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>

// Blocks: Divides the panel into an 8x8 grid of 2x2-pixel square blocks (scales to any matrix size).
// Multiple blocks light up randomly across the grid in vibrant colors with smooth glow envelopes,
// accelerating and bursting faster in response to sound.

namespace {

constexpr uint8_t BLOCK_SIZE = 2;
constexpr uint8_t GRID_COLS  = (MATRIX_WIDTH  + BLOCK_SIZE - 1) / BLOCK_SIZE;
constexpr uint8_t GRID_ROWS  = (MATRIX_HEIGHT + BLOCK_SIZE - 1) / BLOCK_SIZE;

struct GridBlock {
    uint8_t hue;
    uint8_t sat;
    float bri;      // 0.0 .. 1.0
    bool rising;    // quick pop-in before smooth fade-out
};

static GridBlock grid[GRID_ROWS][GRID_COLS];
static bool blocksInit = false;
static unsigned long lastBlocksMs = 0;
static float spawnAccum = 0.0f;
static float smoothedAudio = 0.0f;
static uint8_t colorCursor = 0;

static void triggerRandomBlock(float energy) {
    // Pick a dim/inactive cell if possible so blocks stay spread across the panel
    uint8_t gx = random8(GRID_COLS);
    uint8_t gy = random8(GRID_ROWS);
    for (uint8_t tries = 0; tries < 6; tries++) {
        uint8_t tx = random8(GRID_COLS);
        uint8_t ty = random8(GRID_ROWS);
        if (grid[ty][tx].bri < 0.18f) {
            gx = tx;
            gy = ty;
            break;
        }
    }

    // Golden-angle-like hue step + jitter so neighboring blocks have vivid, distinct colors
    colorCursor = (uint8_t)(colorCursor + 43 + random8(35));
    GridBlock& cell = grid[gy][gx];
    cell.hue = colorCursor;
    cell.sat = (uint8_t)(215 + random8(40));
    if (cell.bri < 0.25f) {
        cell.bri = 0.25f;
    }
    cell.rising = true;
    (void)energy;
}

static void initBlocks() {
    for (uint8_t gy = 0; gy < GRID_ROWS; gy++) {
        for (uint8_t gx = 0; gx < GRID_COLS; gx++) {
            grid[gy][gx] = { 0, 240, 0.0f, false };
        }
    }
    // Seed several lit blocks immediately so the grid isn't blank on entry
    for (uint8_t i = 0; i < 8; i++) {
        triggerRandomBlock(0.0f);
    }
    blocksInit = true;
}

} // namespace

void drawBlocks() {
    unsigned long now = millis();
    if (!blocksInit) {
        initBlocks();
        lastBlocksMs = now;
    }

    float dt = (now - lastBlocksMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastBlocksMs = now;

    bool animated = LEDManager::isAnimatedMode();
    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    if (!animated) {
        float* bands = AudioProcessor::getFrequencyBands();
        float bandPeak = max(max(bands[0], bands[1]), max(bands[2], bands[3]));
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 2800.0f, 0.0f, 1.0f);
        float raw = constrain(bandPeak * 0.55f + envNorm * 0.45f, 0.0f, 1.0f);
        if (raw > smoothedAudio) {
            smoothedAudio = smoothedAudio * 0.50f + raw * 0.50f;
        } else {
            smoothedAudio = smoothedAudio * 0.88f + raw * 0.12f;
        }
    } else {
        smoothedAudio *= 0.90f;
    }

    // Sound makes blocks spawn and cycle faster across the grid
    float speedMult = 1.0f + smoothedAudio * 3.2f;
    float spawnsPerSec = (animated ? 7.5f : 6.0f) * speedMult;
    spawnAccum += spawnsPerSec * dt;

    uint8_t maxSpawns = 6;
    while (spawnAccum >= 1.0f && maxSpawns > 0) {
        spawnAccum -= 1.0f;
        triggerRandomBlock(smoothedAudio);
        maxSpawns--;
    }
    if (spawnAccum > 2.0f) spawnAccum = 0.0f;

    // Fast linear/exponential-like envelope (zero expf/powf for ESP32-C3)
    float riseStep = 7.5f * speedMult * dt;
    float decayFactor = max(0.0f, 1.0f - (1.45f * speedMult) * dt);

    for (uint8_t gy = 0; gy < GRID_ROWS; gy++) {
        uint8_t yStart = gy * BLOCK_SIZE;
        uint8_t yEnd = min((uint8_t)MATRIX_HEIGHT, (uint8_t)(yStart + BLOCK_SIZE));

        for (uint8_t gx = 0; gx < GRID_COLS; gx++) {
            GridBlock& cell = grid[gy][gx];

            if (cell.rising) {
                cell.bri += riseStep;
                if (cell.bri >= 1.0f) {
                    cell.bri = 1.0f;
                    cell.rising = false;
                }
            } else if (cell.bri > 0.0f) {
                cell.bri *= decayFactor;
                if (cell.bri < 0.015f) {
                    cell.bri = 0.0f;
                }
            }

            CRGB col = CRGB::Black;
            if (cell.bri > 0.015f) {
                uint8_t v = (uint8_t)(cell.bri * 255.0f);
                if (fullColor) {
                    col = CHSV(cell.hue, cell.sat, v);
                } else {
                    // Subtle hue/saturation variation around customHue so blocks stay lively
                    int8_t hueOffset = (int8_t)((cell.hue & 0x1F) - 16);
                    uint8_t h = (uint8_t)(customHue + hueOffset);
                    uint8_t s = (uint8_t)constrain((int)cell.sat - (int)(cell.bri * 30.0f), 140, 255);
                    col = CHSV(h, s, v);
                }
            }

            uint8_t xStart = gx * BLOCK_SIZE;
            uint8_t xEnd = min((uint8_t)MATRIX_WIDTH, (uint8_t)(xStart + BLOCK_SIZE));
            for (uint8_t y = yStart; y < yEnd; y++) {
                for (uint8_t x = xStart; x < xEnd; x++) {
                    leds[getLEDIndex(x, y)] = col;
                }
            }
        }
    }
}
