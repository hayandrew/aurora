#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>

// Blocks: Spawns 3x3-pixel square blocks within the panel boundaries.
// Blocks may overlap each other by 1 or 2 pixels (never completely) and mix
// their colors additively where they intersect, pulsing faster with sound.

namespace {

constexpr uint8_t BLOCK_SIZE = 3;
constexpr uint8_t MAX_BLOCKS = 12;

struct Block {
    uint8_t x;
    uint8_t y;
    uint8_t hue;
    uint8_t sat;
    float bri;      // 0.0 .. 1.0
    bool rising;    // quick pop-in before smooth fade-out
    bool active;
};

static Block blocks[MAX_BLOCKS];
static bool blocksInit = false;
static unsigned long lastBlocksMs = 0;
static float spawnAccum = 0.0f;
static float smoothedAudio = 0.0f;
static uint8_t colorCursor = 0;

static bool isValidPlacement(uint8_t tx, uint8_t ty) {
    for (uint8_t i = 0; i < MAX_BLOCKS; i++) {
        if (!blocks[i].active) continue;
        int dx = abs((int)tx - (int)blocks[i].x);
        int dy = abs((int)ty - (int)blocks[i].y);
        // Allow 0, 1, or 2px overlap, but never >= 3px on both axes (never complete overlap)
        if (dx < 2 && dy < 2) {
            return false;
        }
    }
    return true;
}

static void triggerRandomBlock() {
    uint8_t maxX = (MATRIX_WIDTH  > BLOCK_SIZE) ? (MATRIX_WIDTH  - BLOCK_SIZE) : 0;
    uint8_t maxY = (MATRIX_HEIGHT > BLOCK_SIZE) ? (MATRIX_HEIGHT - BLOCK_SIZE) : 0;

    // Find an inactive slot, or recycle the dimmest active slot
    int slot = -1;
    float minBri = 2.0f;
    int dimmestSlot = 0;
    for (uint8_t i = 0; i < MAX_BLOCKS; i++) {
        if (!blocks[i].active) {
            slot = i;
            break;
        }
        if (blocks[i].bri < minBri) {
            minBri = blocks[i].bri;
            dimmestSlot = i;
        }
    }
    if (slot < 0) {
        slot = dimmestSlot;
    }

    uint8_t tx = random8(maxX + 1);
    uint8_t ty = random8(maxY + 1);
    bool found = false;
    for (uint8_t tries = 0; tries < 16; tries++) {
        uint8_t cx = random8(maxX + 1);
        uint8_t cy = random8(maxY + 1);
        if (isValidPlacement(cx, cy)) {
            tx = cx;
            ty = cy;
            found = true;
            break;
        }
    }
    if (!found && blocks[slot].active) {
        return; // Skip spawn if panel is too crowded for a clean placement
    }

    // Golden-angle-like hue step + jitter so overlapping blocks mix into vivid colors
    colorCursor = (uint8_t)(colorCursor + 43 + random8(35));
    Block& b = blocks[slot];
    b.x = tx;
    b.y = ty;
    b.hue = colorCursor;
    b.sat = (uint8_t)(215 + random8(40));
    b.bri = 0.25f;
    b.rising = true;
    b.active = true;
}

static void initBlocks() {
    for (uint8_t i = 0; i < MAX_BLOCKS; i++) {
        blocks[i] = { 0, 0, 0, 240, 0.0f, false, false };
    }
    for (uint8_t i = 0; i < 4; i++) {
        triggerRandomBlock();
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

    // Sound makes blocks spawn and cycle faster
    float speedMult = 1.0f + smoothedAudio * 3.0f;
    float spawnsPerSec = (animated ? 4.2f : 3.5f) * speedMult;
    spawnAccum += spawnsPerSec * dt;

    uint8_t maxSpawns = 4;
    while (spawnAccum >= 1.0f && maxSpawns > 0) {
        spawnAccum -= 1.0f;
        triggerRandomBlock();
        maxSpawns--;
    }
    if (spawnAccum > 2.0f) spawnAccum = 0.0f;

    float riseStep = 7.5f * speedMult * dt;
    float decayFactor = max(0.0f, 1.0f - (1.35f * speedMult) * dt);

    fill_solid(leds, NUM_LEDS, CRGB::Black);

    for (uint8_t i = 0; i < MAX_BLOCKS; i++) {
        Block& b = blocks[i];
        if (!b.active) continue;

        if (b.rising) {
            b.bri += riseStep;
            if (b.bri >= 1.0f) {
                b.bri = 1.0f;
                b.rising = false;
            }
        } else {
            b.bri *= decayFactor;
            if (b.bri < 0.015f) {
                b.bri = 0.0f;
                b.active = false;
                continue;
            }
        }

        uint8_t v = (uint8_t)(b.bri * 255.0f);
        CRGB col;
        if (fullColor) {
            col = CHSV(b.hue, b.sat, v);
        } else {
            int8_t hueOffset = (int8_t)((b.hue & 0x1F) - 16);
            uint8_t h = (uint8_t)(customHue + hueOffset);
            uint8_t s = (uint8_t)constrain((int)b.sat - (int)(b.bri * 30.0f), 140, 255);
            col = CHSV(h, s, v);
        }

        uint8_t yEnd = min((uint8_t)MATRIX_HEIGHT, (uint8_t)(b.y + BLOCK_SIZE));
        uint8_t xEnd = min((uint8_t)MATRIX_WIDTH,  (uint8_t)(b.x + BLOCK_SIZE));
        for (uint8_t y = b.y; y < yEnd; y++) {
            for (uint8_t x = b.x; x < xEnd; x++) {
                leds[getLEDIndex(x, y)] += col;
            }
        }
    }
}
