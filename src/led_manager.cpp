#include "led_manager.h"
#include "visualizer_order.h"
#include "project_config.h"
#include "visualizers.h"
#include "audio_processor.h"
#include "settings_manager.h"
#include "wifi_manager.h"
#include "spi_dma_ws2812.h"
#include <FastLED.h>
#include <WiFi.h>
#include <stdlib.h>
#include <time.h>

CRGB leds[NUM_LEDS];
static bool animatedMode = false;
static bool drawingMode = false;
static bool countdownMode = false;
static VisualizerMode currentMode = MODE_SNOW;
static bool autoCycleEnabled = false;
static bool autoCycleFavoritesEnabled = false;
static uint8_t favoriteModes[MODE_COUNT] = {0};
static uint8_t favoriteModeCount = 0;
static uint8_t currentBrightness = 102; // 40% (102/255)
static bool modeUseHue[MODE_COUNT] = {false};
static uint16_t modeHue[MODE_COUNT] = {0};
static bool countdownUseHue = false;
static uint16_t countdownHue = 180;
static CountdownStyle countdownStyle = COUNTDOWN_STYLE_DIGITAL;
static bool clock24Hour = (CLOCK_24_HOUR != 0);
static String timezoneId = "auto";
static String timezonePosix = TIMEZONE_POSIX;
static bool sleepScheduleEnabled = false;
static uint16_t sleepOffMinutes = 22 * 60; // 10:00 PM
static uint16_t sleepOnMinutes = 7 * 60;   // 7:00 AM
static uint32_t sleepScheduleRevision = 0;
static uint32_t configRevision = 1;
static uint8_t visualizerOrder[MODE_COUNT] = {0};
static uint8_t visualizerOrderCount = 0;
static bool visualizerOrderInitialized = false;

static void ensureVisualizerOrderInit() {
    if (visualizerOrderInitialized) return;
    visualizerOrderInitialized = true;
    uint8_t defaultBuf[MODE_COUNT];
    uint8_t n = 0;
    for (uint8_t i = 0; i < DEFAULT_VISUALIZER_ORDER_COUNT && n < MODE_COUNT; i++) {
        defaultBuf[n++] = (uint8_t)DEFAULT_VISUALIZER_ORDER[i];
    }
    LEDManager::setVisualizerOrder(defaultBuf, n, false);
}

// Drawing 16x16 RGB canvases: 8 slots, row-major order index = (y * MATRIX_WIDTH + x) * 3
static uint8_t drawingSlots[DRAWING_SLOT_COUNT][NUM_LEDS * 3] = {{0}};
static uint8_t activeDrawingSlot = 0;
static bool drawingAutoCycleEnabled = false;
static uint8_t drawingCycleSeconds = DRAWING_CYCLE_DEFAULT_SEC;
static unsigned long lastDrawingActivityMs = 0;
static bool drawingRedrawNeeded = true;
static uint8_t lastDrawBri = 0;
static bool lastDrawConnected = false;

static bool isSlotPopulated(uint8_t slot) {
    if (slot >= DRAWING_SLOT_COUNT) return false;
    const uint8_t* buf = drawingSlots[slot];
    for (size_t i = 0; i < NUM_LEDS * 3; i++) {
        if (buf[i] != 0) return true;
    }
    return false;
}

// Map standard HSL hue angle (0-359 deg) to FastLED's 0-255 rainbow wheel
// so slider colors (Red=0, Yellow=60, Green=120, Cyan=180, Blue=240, Magenta=300)
// match CHSV() output accurately.
static uint8_t hueDegreesToFastLEDHue(uint16_t hueDeg) {
    uint16_t h = hueDeg % 360;
    // Anchor points in FastLED hsv2rgb_rainbow:
    // 0->0 (Red), 60->64 (Yellow), 120->96 (Green), 180->128 (Aqua/Cyan),
    // 240->160 (Blue), 300->213 (Magenta), 360->256 (Red)
    static const uint16_t anchors[7] = { 0, 64, 96, 128, 160, 213, 256 };
    uint16_t sector = h / 60;
    uint16_t rem = h % 60;
    uint16_t a = anchors[sector];
    uint16_t b = anchors[sector + 1];
    uint16_t mapped = a + ((b - a) * rem + 30) / 60;
    return (uint8_t)(mapped & 0xFF);
}

// Remap logical brightness (0-255) to hardware brightness (0-MAX_BRIGHTNESS)
static uint8_t scaleHardwareBrightness(uint8_t logicalBrightness) {
    if (logicalBrightness == 0) return 0;
    uint8_t scaled = (uint8_t)(((uint16_t)logicalBrightness * MAX_BRIGHTNESS + 127) / 255);
    return (scaled == 0) ? 1 : scaled;
}

// Configurable Matrix Index Mapping (configured in include/hardware_config.h)
// Logical coordinates: x = 0..MATRIX_WIDTH-1 (left->right), y = 0..MATRIX_HEIGHT-1 (bottom->top)
uint16_t getLEDIndex(uint8_t x, uint8_t y) {
    if (x >= MATRIX_WIDTH || y >= MATRIX_HEIGHT) return 0;

    uint8_t rx = x;
    uint8_t ry = y;

    // 1. Optional clockwise display rotation (compile-time folded)
    #if MATRIX_ROTATION_DEG == 90
        rx = y;
        ry = (MATRIX_HEIGHT - 1) - x;
    #elif MATRIX_ROTATION_DEG == 180
        rx = (MATRIX_WIDTH - 1) - x;
        ry = (MATRIX_HEIGHT - 1) - y;
    #elif MATRIX_ROTATION_DEG == 270
        rx = (MATRIX_WIDTH - 1) - y;
        ry = x;
    #endif

    // 2. Map logical coordinates to physical origin corner (LED 0)
    if (MATRIX_ORIGIN_RIGHT) {
        rx = (MATRIX_WIDTH - 1) - rx;
    }
    if (MATRIX_ORIGIN_TOP) {
        ry = (MATRIX_HEIGHT - 1) - ry;
    }

    // 3. Linearize along column-major or row-major serpentine / progressive strips
    if (MATRIX_COLUMN_MAJOR) {
        uint8_t minor = (MATRIX_SERPENTINE && (rx & 1)) ? (uint8_t)((MATRIX_HEIGHT - 1) - ry) : ry;
        return (uint16_t)rx * MATRIX_HEIGHT + minor;
    } else {
        uint8_t minor = (MATRIX_SERPENTINE && (ry & 1)) ? (uint8_t)((MATRIX_WIDTH - 1) - rx) : rx;
        return (uint16_t)ry * MATRIX_WIDTH + minor;
    }
}

namespace LEDManager {

void init() {
    // Initialize FastLED with hardware-DMA SPI2 WS2812B controller on LED_PIN
    // (zero mid-frame CPU interrupts on both ESP32-C3 and ESP32-S3)
    static SpiDmaWs2812Controller<LED_PIN, LED_COLOR_ORDER> spiLedController;
    FastLED.addLeds(&spiLedController, leds, NUM_LEDS);
    
    // Set initial brightness (scaled by MAX_BRIGHTNESS hardware cap)
    FastLED.setBrightness(scaleHardwareBrightness(currentBrightness));
    FastLED.clear();
    FastLED.show();
    
    Serial.printf("[LED] Initialized %dx%d (%s, %s, origin=%s-%s, rot=%ddeg) on GPIO %d (Max brightness: %d%% / %d).\n",
                  MATRIX_WIDTH, MATRIX_HEIGHT,
                  MATRIX_COLUMN_MAJOR ? "col-major" : "row-major",
                  MATRIX_SERPENTINE ? "serpentine" : "progressive",
                  MATRIX_ORIGIN_TOP ? "top" : "bottom",
                  MATRIX_ORIGIN_RIGHT ? "right" : "left",
                  MATRIX_ROTATION_DEG,
                  LED_PIN, MAX_BRIGHTNESS_PERCENT, MAX_BRIGHTNESS);
}

void markDirty() {
    drawingRedrawNeeded = true;
}

// Crisp, symmetric 16x16 Wi-Fi setup icon shown when the panel is hosting its Setup AP
// (no Wi-Fi configured yet or saved network unreachable).
// Band indices: 0 = off, 1 = base dot, 2 = inner arc, 3 = middle arc, 4 = outer arc.
static const uint8_t WIFI_SETUP_ICON[16][16] = {
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // y = 15 (top)
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // y = 14
    {0,0,0,0,4,4,4,4,4,4,4,4,0,0,0,0}, // y = 13 (outer arc)
    {0,0,4,4,0,0,0,0,0,0,0,0,4,4,0,0}, // y = 12
    {0,4,4,0,0,0,0,0,0,0,0,0,0,4,4,0}, // y = 11
    {0,4,0,0,0,0,0,0,0,0,0,0,0,0,4,0}, // y = 10
    {0,0,0,0,0,3,3,3,3,3,3,0,0,0,0,0}, // y = 9  (middle arc)
    {0,0,0,3,3,0,0,0,0,0,0,3,3,0,0,0}, // y = 8
    {0,0,0,3,0,0,0,0,0,0,0,0,3,0,0,0}, // y = 7
    {0,0,0,0,0,0,2,2,2,2,0,0,0,0,0,0}, // y = 6  (inner arc)
    {0,0,0,0,0,2,2,0,0,2,2,0,0,0,0,0}, // y = 5
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // y = 4
    {0,0,0,0,0,0,0,1,1,0,0,0,0,0,0,0}, // y = 3  (base dot)
    {0,0,0,0,0,0,0,1,1,0,0,0,0,0,0,0}, // y = 2
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, // y = 1
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}  // y = 0  (bottom)
};

static void drawWifiSetupIcon() {
    FastLED.clear();

    unsigned long nowMs = millis();
    SetupVerifyState st = WiFiManager::getVerifyState();

    // Base hue reflects setup state:
    //   Idle / waiting -> luminous Aurora Cyan (138)
    //   Checking Wi-Fi -> warm Amber (32)
    //   Verified OK    -> bright Emerald Green (96)
    //   Failed/Conflict-> soft Coral Red (6)
    uint8_t baseHue = 138;
    float waveSpeed = 0.0036f; // ~1.75s outward radar pulse
    if (st == VERIFY_CHECKING) {
        baseHue = 32;
        waveSpeed = 0.0068f;
    } else if (st == VERIFY_OK) {
        baseHue = 96;
        waveSpeed = 0.0045f;
    } else if (st == VERIFY_WIFI_FAILED || st == VERIFY_CONFLICT) {
        baseHue = 6;
        waveSpeed = 0.0052f;
    }

    float phase = (float)nowMs * waveSpeed;
    CRGB bandColors[5];
    bandColors[0] = CRGB::Black;

    for (uint8_t band = 1; band <= 4; band++) {
        uint8_t bri;
        uint8_t sat;
        uint8_t hue = baseHue;
        if (st == VERIFY_OK) {
            // Steady radiant emerald confirmation glow
            float breath = 0.5f + 0.5f * sinf(phase);
            bri = (uint8_t)(205 + breath * 50.0f);
            sat = 215;
        } else {
            // Smooth outward radiating wave from base dot (band 1) -> outer arc (band 4)
            float wave = 0.5f + 0.5f * sinf(phase - (float)(band - 1) * 0.95f);
            float shaped = wave * wave;
            bri = (uint8_t)(72 + shaped * 183.0f);
            sat = (uint8_t)(235 - shaped * 75.0f); // Subtle crisp highlight at pulse crest
            if (st == VERIFY_IDLE) {
                // Gentle cyan-to-sky-blue gradient across radiating arcs
                hue = (uint8_t)(baseHue + (band - 1) * 6);
            }
        }
        bandColors[band] = CHSV(hue, sat, bri);
    }

    int xOff = ((int)MATRIX_WIDTH - 16) / 2;
    int yOff = ((int)MATRIX_HEIGHT - 16) / 2;
    for (int row = 0; row < 16; row++) {
        int y = yOff + (15 - row);
        if (y < 0 || y >= MATRIX_HEIGHT) continue;
        for (int col = 0; col < 16; col++) {
            uint8_t band = WIFI_SETUP_ICON[row][col];
            if (band == 0) continue;
            int x = xOff + col;
            if (x < 0 || x >= MATRIX_WIDTH) continue;
            leds[getLEDIndex((uint8_t)x, (uint8_t)y)] = bandColors[band];
        }
    }
}

void update() {
    bool wifiConnected = (WiFi.status() == WL_CONNECTED);

    // Show a clear animated Wi-Fi setup icon whenever the panel needs Wi-Fi onboarding
    if (WiFiManager::isSetupMode()) {
        drawWifiSetupIcon();
        FastLED.show();
        return;
    }

    if (countdownMode) {
        drawCountdown();
    } else if (drawingMode) {
        if (!drawingRedrawNeeded &&
            currentBrightness == lastDrawBri &&
            wifiConnected == lastDrawConnected) {
            return;
        }
        drawingRedrawNeeded = false;
        lastDrawBri = currentBrightness;
        lastDrawConnected = wifiConnected;

        const uint8_t* activeBuf = drawingSlots[activeDrawingSlot];
        for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
            for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
                size_t off = ((size_t)y * MATRIX_WIDTH + x) * 3;
                leds[getLEDIndex(x, y)] = CRGB(
                    activeBuf[off],
                    activeBuf[off + 1],
                    activeBuf[off + 2]
                );
            }
        }
    } else {
        // Choose rendering function based on active mode
        switch (currentMode) {
            case MODE_WHITE_WAVEFORM:
                drawWhiteWaveform();
                break;
            case MODE_AUDIO_PARTICLES:
                drawAudioParticles();
                break;
            case MODE_RAINBOW_WAVE:
                drawRainbowWave();
                break;
            case MODE_SOUND_RIPPLES:
                drawSoundRipples();
                break;
            case MODE_LAVA_LAMP:
                drawLavaLamp();
                break;
            case MODE_DIGITAL_RAIN:
                drawDigitalRain();
                break;
            case MODE_SPECTRUM_LINEAR:
                drawSpectrumLinear();
                break;
            case MODE_PULSING_TUNNEL:
                drawPulsingTunnel();
                break;
            case MODE_MARIO_RUN:
                drawMarioRun();
                break;
            case MODE_CLOCK:
                drawClock();
                break;
            case MODE_FIREPLACE:
                drawFireplace();
                break;
            case MODE_EYES:
                drawEyes();
                break;
            case MODE_STARFIELD:
                drawStarfield();
                break;
            case MODE_ANALOG_CLOCK:
                drawAnalogClock();
                break;
            case MODE_FIREWORKS:
                drawFireworks();
                break;
            case MODE_SPARKLES:
                drawSparkles();
                break;
            case MODE_SNOW:
                drawSnow();
                break;
            case MODE_ORBIT_CLOCK:
                drawOrbitClock();
                break;
            case MODE_AMBIENT_CLOCK:
                drawAmbientClock();
                break;
            case MODE_BINARY_CLOCK:
                drawBinaryClock();
                break;
            case MODE_BORDER_CLOCK:
                drawBorderClock();
                break;
            case MODE_HERO_WALK:
                drawHeroWalk();
                break;
            case MODE_BIOLUMINESCENCE:
                drawBioluminescence();
                break;
            case MODE_SINGLE_CELL:
                drawSingleCell();
                break;
            case MODE_DANCING_BEARS:
                drawDancingBears();
                break;
            case MODE_PHISH_LOGO:
                drawPhishLogo();
                break;
            case MODE_GHOST_SMOKE:
                drawGhostSmoke();
                break;
            case MODE_EVENT_HORIZON:
                drawEventHorizon();
                break;
            case MODE_LIQUID_SPECTRUM:
                drawLiquidSpectrum();
                break;
            case MODE_THE_ABYSS:
                drawTheAbyss();
                break;
            case MODE_ROCKY_LIPS:
                drawRockyLips();
                break;
            case MODE_ONE_PIECE:
                drawOnePiece();
                break;
            case MODE_PRIDE_FLAG:
                drawPrideFlag();
                break;
            case MODE_DIAGNOSTIC_HEART:
                drawDiagnosticHeart();
                break;
            case MODE_BLOCKS:
                drawBlocks();
                break;
            case MODE_TESLA_COIL:
                drawTeslaCoil();
                break;
            case MODE_HEDGEHOG:
                drawHedgehog();
                break;
            case MODE_BOUNCY_BALL:
                drawBouncyBall();
                break;
            case MODE_SPOTLIGHTS:
                drawSpotlights();
                break;
            case MODE_PONG:
                drawPong();
                break;
            case MODE_GOLDEN_RELIC:
                drawGoldenRelic();
                break;
            case MODE_MOON_ROSE:
                drawMoonRose();
                break;
            case MODE_NOISE:
                drawNoise();
                break;
            case MODE_FIRE_PORTAL:
                drawFirePortal();
                break;
            default:
                FastLED.clear();
                break;
        }
    }
    
    // Add a dim red status indicator dot in the bottom-right corner when disconnected from Wi-Fi
    if (!wifiConnected) {
        uint16_t dotIdx = getLEDIndex(MATRIX_WIDTH - 1, 0);
        leds[dotIdx] = CRGB(32, 0, 0);
    }
    
    FastLED.show();
}

void setMode(VisualizerMode mode, bool saveToPrefs) {
    if (mode < MODE_COUNT) {
        currentMode = mode;
        FastLED.clear();
        Serial.printf("[LED] Mode changed to: %s\n", getModeName(currentMode));
        if (saveToPrefs) {
            SettingsManager::saveMode(currentMode);
        }
    }
}

static void syncAudioCaptureState() {
    AudioProcessor::setAnimatedMode(animatedMode);
    if (!drawingMode && !countdownMode && !animatedMode) {
        AudioProcessor::resume();
    } else {
        AudioProcessor::pause();
    }
}

bool isAnimatedMode() {
    return animatedMode;
}

void setAnimatedMode(bool enabled, bool saveToPrefs) {
    animatedMode = enabled;
    syncAudioCaptureState();
    Serial.printf("[LED] Animated Mode (Mute Mic): %s\n", animatedMode ? "ON" : "OFF");
    if (saveToPrefs) {
        SettingsManager::saveAnimatedMode(animatedMode);
    }
}

bool isDrawingMode() {
    return drawingMode;
}

void setDrawingMode(bool enabled, bool saveToPrefs) {
    if (enabled && countdownMode) {
        countdownMode = false;
    }
    if (drawingMode != enabled) {
        drawingMode = enabled;
        drawingRedrawNeeded = true;
        FastLED.clear();
    } else {
        drawingRedrawNeeded = true;
    }
    syncAudioCaptureState();
    Serial.printf("[LED] Drawing Mode: %s\n", drawingMode ? "ON" : "OFF");
    if (saveToPrefs) {
        SettingsManager::saveDrawingMode(drawingMode);
    }
}

bool isCountdownMode() {
    return countdownMode;
}

void setCountdownMode(bool enabled) {
    if (enabled && drawingMode) {
        drawingMode = false;
        drawingRedrawNeeded = true;
    }
    if (countdownMode != enabled) {
        countdownMode = enabled;
        FastLED.clear();
    }
    syncAudioCaptureState();
    Serial.printf("[LED] Countdown Mode: %s\n", countdownMode ? "ON" : "OFF");
}

bool isClockMode(VisualizerMode mode) {
    return (mode == MODE_CLOCK ||
            mode == MODE_ANALOG_CLOCK ||
            mode == MODE_ORBIT_CLOCK ||
            mode == MODE_AMBIENT_CLOCK ||
            mode == MODE_BINARY_CLOCK ||
            mode == MODE_BORDER_CLOCK);
}

SourceMode getSource() {
    if (drawingMode) return SOURCE_DRAWING;
    if (animatedMode) return SOURCE_ANIMATED;
    return SOURCE_SOUND;
}

void setSource(SourceMode source, bool saveToPrefs) {
    if (source >= SOURCE_COUNT) return;
    if (source == SOURCE_DRAWING) {
        setDrawingMode(true, saveToPrefs);
    } else {
        setDrawingMode(false, saveToPrefs);
        setAnimatedMode(source == SOURCE_ANIMATED, saveToPrefs);
    }
}

const char* getSourceName(SourceMode source) {
    switch (source) {
        case SOURCE_SOUND:    return "Sound";
        case SOURCE_DRAWING:  return "Drawings";
        case SOURCE_ANIMATED: return "Animated";
        default:              return "Unknown";
    }
}

void nextMode(bool saveToPrefs) {
    ensureVisualizerOrderInit();
    if (visualizerOrderCount == 0) return;
    for (uint8_t i = 0; i < visualizerOrderCount; i++) {
        if (visualizerOrder[i] == (uint8_t)currentMode) {
            uint8_t nextIdx = visualizerOrder[(i + 1) % visualizerOrderCount];
            setMode((VisualizerMode)nextIdx, saveToPrefs);
            return;
        }
    }
    setMode((VisualizerMode)visualizerOrder[0], saveToPrefs);
}

void nextAutoCycleMode(bool saveToPrefs) {
    if (autoCycleFavoritesEnabled && favoriteModeCount > 0) {
        for (uint8_t i = 0; i < favoriteModeCount; i++) {
            if (favoriteModes[i] == (uint8_t)currentMode) {
                uint8_t nextIdx = favoriteModes[(i + 1) % favoriteModeCount];
                setMode((VisualizerMode)nextIdx, saveToPrefs);
                return;
            }
        }
        setMode((VisualizerMode)favoriteModes[0], saveToPrefs);
        return;
    }
    nextMode(saveToPrefs);
}

const char* getModeName(VisualizerMode mode) {
    switch (mode) {
        case MODE_WHITE_WAVEFORM:     return "Waveform";
        case MODE_AUDIO_PARTICLES:    return "Particle";
        case MODE_RAINBOW_WAVE:       return "Rainbow Disco";
        case MODE_SOUND_RIPPLES:      return "Sound Ripples";
        case MODE_LAVA_LAMP:          return "Lava Lamp";
        case MODE_DIGITAL_RAIN:       return "Digital Rain";
        case MODE_SPECTRUM_LINEAR:    return "Linear Spectrum";
        case MODE_PULSING_TUNNEL:     return "Pulsing Tunnel";
        case MODE_MARIO_RUN:          return "Plumber";
        case MODE_CLOCK:              return "Digital Clock";
        case MODE_FIREPLACE:          return "Fireplace";
        case MODE_EYES:               return "Eyes";
        case MODE_STARFIELD:          return "Starfield";
        case MODE_ANALOG_CLOCK:       return "Analog Clock";
        case MODE_FIREWORKS:          return "Fireworks";
        case MODE_SPARKLES:           return "Sparkles";
        case MODE_SNOW:               return "Snowfall";
        case MODE_ORBIT_CLOCK:        return "Orbit Clock";
        case MODE_AMBIENT_CLOCK:      return "Ambient Clock";
        case MODE_BINARY_CLOCK:       return "Binary Clock";
        case MODE_BORDER_CLOCK:       return "Border Clock";
        case MODE_HERO_WALK:          return "Hero";
        case MODE_BIOLUMINESCENCE:    return "Bioluminescence";
        case MODE_SINGLE_CELL:        return "Single Cell";
        case MODE_DANCING_BEARS:      return "Dancing Bears";
        case MODE_PHISH_LOGO:         return "Phish";
        case MODE_GHOST_SMOKE:        return "Ghost Smoke";
        case MODE_EVENT_HORIZON:      return "Event Horizon";
        case MODE_LIQUID_SPECTRUM:    return "Retro Cartoon";
        case MODE_THE_ABYSS:          return "The Abyss";
        case MODE_ROCKY_LIPS:         return "Let There Be Lips";
        case MODE_ONE_PIECE:          return "One Piece";
        case MODE_PRIDE_FLAG:         return "Pride Flag";
        case MODE_DIAGNOSTIC_HEART:   return "Beating Heart";
        case MODE_BLOCKS:             return "Blocks";
        case MODE_TESLA_COIL:         return "Tesla Coil";
        case MODE_HEDGEHOG:           return "Hedgehog";
        case MODE_BOUNCY_BALL:        return "Bouncing Balls";
        case MODE_SPOTLIGHTS:         return "Spotlights";
        case MODE_PONG:               return "Pong";
        case MODE_GOLDEN_RELIC:       return "Golden Relic";
        case MODE_MOON_ROSE:          return "Moon Rose";
        case MODE_NOISE:              return "Ambient Noise";
        case MODE_FIRE_PORTAL:        return "Fire Portal";
        default:                      return "Unknown";
    }
}

VisualizerMode getActiveMode() {
    return currentMode;
}

void setBrightness(uint8_t brightness, bool saveToPrefs) {
    currentBrightness = brightness;
    drawingRedrawNeeded = true;
    FastLED.setBrightness(scaleHardwareBrightness(currentBrightness));
    if (saveToPrefs) {
        SettingsManager::saveBrightness(currentBrightness);
    }
}

uint8_t getBrightness() {
    return currentBrightness;
}

void setAutoCycle(bool enabled, bool saveToPrefs) {
    autoCycleEnabled = enabled;
    if (enabled) {
        autoCycleFavoritesEnabled = false;
    }
    if (saveToPrefs) {
        SettingsManager::saveAutoCycle(autoCycleEnabled);
    }
}

bool getAutoCycle() {
    return autoCycleEnabled;
}

void setAutoCycleFavorites(bool enabled) {
    autoCycleFavoritesEnabled = enabled;
    if (enabled) {
        setAutoCycle(false, true);
    }
}

bool getAutoCycleFavorites() {
    return autoCycleFavoritesEnabled;
}

void setFavoriteModes(const uint8_t* modes, uint8_t count) {
    if (!modes) {
        favoriteModeCount = 0;
        return;
    }
    uint8_t n = 0;
    for (uint8_t i = 0; i < count && n < MODE_COUNT; i++) {
        if (modes[i] < MODE_COUNT) {
            favoriteModes[n++] = modes[i];
        }
    }
    favoriteModeCount = n;
}

void setModeUseHue(VisualizerMode mode, bool useHue, bool saveToPrefs) {
    if (mode < MODE_COUNT) {
        if (modeUseHue[mode] != useHue) {
            modeUseHue[mode] = useHue;
            configRevision++;
        }
        if (saveToPrefs) {
            SettingsManager::saveModeColor(mode, modeUseHue[mode], modeHue[mode]);
        }
    }
}

void resetAllModeUseHue(bool saveToPrefs) {
    bool changed = false;
    for (int i = 0; i < MODE_COUNT; i++) {
        if (modeUseHue[i]) {
            modeUseHue[i] = false;
            changed = true;
        }
    }
    if (changed) {
        configRevision++;
        if (saveToPrefs) {
            SettingsManager::resetAllModeUseHue();
        }
    }
}

bool getModeUseHue(VisualizerMode mode) {
    if (mode < MODE_COUNT) {
        return modeUseHue[mode];
    }
    return false;
}

void setModeHue(VisualizerMode mode, uint16_t hue, bool saveToPrefs) {
    if (mode < MODE_COUNT) {
        uint16_t wrapped = hue % 360;
        if (modeHue[mode] != wrapped) {
            modeHue[mode] = wrapped;
            configRevision++;
        }
        if (saveToPrefs) {
            SettingsManager::saveModeColor(mode, modeUseHue[mode], modeHue[mode]);
        }
    }
}

uint32_t getConfigRevision() {
    return configRevision;
}

uint16_t getModeHue(VisualizerMode mode) {
    if (mode < MODE_COUNT) {
        return modeHue[mode];
    }
    return 0;
}

bool isActiveFullColor() {
    return !getModeUseHue(currentMode);
}

uint8_t getActiveHue() {
    return hueDegreesToFastLEDHue(getModeHue(currentMode));
}

bool getCountdownUseHue() {
    return countdownUseHue;
}

void setCountdownUseHue(bool useHue, bool saveToPrefs) {
    countdownUseHue = useHue;
    if (saveToPrefs) {
        SettingsManager::saveCountdownColor(countdownUseHue, countdownHue);
    }
}

uint16_t getCountdownHue() {
    return countdownHue;
}

void setCountdownHue(uint16_t hue, bool saveToPrefs) {
    countdownHue = hue % 360;
    if (saveToPrefs) {
        SettingsManager::saveCountdownColor(countdownUseHue, countdownHue);
    }
}

uint8_t getCountdownFastLEDHue() {
    return hueDegreesToFastLEDHue(countdownHue);
}

CountdownStyle getCountdownStyle() {
    return countdownStyle;
}

const char* getCountdownStyleName() {
    if (countdownStyle == COUNTDOWN_STYLE_HOURGLASS) return "hourglass";
    if (countdownStyle == COUNTDOWN_STYLE_EGG)       return "egg";
    return "digital";
}

void setCountdownStyle(CountdownStyle style) {
    countdownStyle = style;
    Serial.printf("[LED] Countdown Style: %s\n", getCountdownStyleName());
}

bool isClock24Hour() {
    return clock24Hour;
}

void setClock24Hour(bool is24Hour, bool saveToPrefs) {
    clock24Hour = is24Hour;
    Serial.printf("[LED] Clock format set to: %s\n", clock24Hour ? "24H" : "12H");
    if (saveToPrefs) {
        SettingsManager::saveClock24Hour(clock24Hour);
    }
}

const String& getTimezoneId() {
    return timezoneId;
}

const String& getTimezonePosix() {
    return timezonePosix;
}

void setTimezone(const String& tzId, const String& tzPosix, bool saveToPrefs) {
    if (tzId.length() == 0 || tzPosix.length() == 0) return;
    timezoneId = tzId;
    timezonePosix = tzPosix;
    setenv("TZ", timezonePosix.c_str(), 1);
    tzset();
    Serial.printf("[LED] Timezone set to: %s (%s)\n", timezoneId.c_str(), timezonePosix.c_str());
    if (saveToPrefs) {
        SettingsManager::saveTimezone(timezoneId, timezonePosix);
    }
}

bool isSleepScheduleEnabled() {
    return sleepScheduleEnabled;
}

uint16_t getSleepOffMinutes() {
    return sleepOffMinutes;
}

uint16_t getSleepOnMinutes() {
    return sleepOnMinutes;
}

uint32_t getSleepScheduleRevision() {
    return sleepScheduleRevision;
}

void setSleepSchedule(bool enabled, uint16_t offMin, uint16_t onMin, bool saveToPrefs) {
    if (offMin >= 1440) offMin = 22 * 60;
    if (onMin >= 1440) onMin = 7 * 60;
    sleepScheduleEnabled = enabled;
    sleepOffMinutes = offMin;
    sleepOnMinutes = onMin;
    if (saveToPrefs) {
        sleepScheduleRevision++;
        SettingsManager::saveSleepSchedule(sleepScheduleEnabled, sleepOffMinutes, sleepOnMinutes);
    }
}

uint8_t getVisualizerOrder(uint8_t* outBuf, uint8_t maxLen) {
    ensureVisualizerOrderInit();
    uint8_t n = (visualizerOrderCount < maxLen) ? visualizerOrderCount : maxLen;
    if (outBuf != nullptr && n > 0) {
        memcpy(outBuf, visualizerOrder, n);
    }
    return n;
}

void setVisualizerOrder(const uint8_t* order, uint8_t count, bool saveToPrefs) {
    visualizerOrderInitialized = true;
    bool seen[MODE_COUNT] = {false};
    uint8_t outIdx = 0;

    // 1. Add all valid, non-clock modes from requested order (preserving user sequence)
    if (order != nullptr) {
        for (uint8_t i = 0; i < count && outIdx < MODE_COUNT; i++) {
            uint8_t m = order[i];
            if (m < MODE_COUNT && !seen[m] && !isClockMode((VisualizerMode)m)) {
                seen[m] = true;
                visualizerOrder[outIdx++] = m;
            }
        }
    }

    // 2. Append any remaining non-clock modes in default order, then enum order
    for (uint8_t i = 0; i < DEFAULT_VISUALIZER_ORDER_COUNT && outIdx < MODE_COUNT; i++) {
        uint8_t m = (uint8_t)DEFAULT_VISUALIZER_ORDER[i];
        if (m < MODE_COUNT && !seen[m] && !isClockMode((VisualizerMode)m)) {
            seen[m] = true;
            visualizerOrder[outIdx++] = m;
        }
    }
    for (uint8_t m = 0; m < MODE_COUNT && outIdx < MODE_COUNT; m++) {
        if (!seen[m] && !isClockMode((VisualizerMode)m)) {
            seen[m] = true;
            visualizerOrder[outIdx++] = m;
        }
    }
    visualizerOrderCount = outIdx;
    configRevision++;

    if (saveToPrefs) {
        SettingsManager::saveVisualizerOrder(visualizerOrder, visualizerOrderCount);
    }
}

void resetVisualizerOrder(bool saveToPrefs) {
    visualizerOrderInitialized = false;
    ensureVisualizerOrderInit();
    if (saveToPrefs) {
        SettingsManager::clearVisualizerOrder();
    }
}

uint8_t getActiveDrawingSlot() {
    return activeDrawingSlot;
}

void setActiveDrawingSlot(uint8_t slot, bool saveToPrefs) {
    if (slot >= DRAWING_SLOT_COUNT) return;
    activeDrawingSlot = slot;
    lastDrawingActivityMs = millis();
    drawingRedrawNeeded = true;
    if (saveToPrefs) {
        SettingsManager::saveDrawingSlotIndex(activeDrawingSlot);
    }
}

unsigned long getLastDrawingActivityMs() {
    return lastDrawingActivityMs;
}

bool nextDrawingSlot() {
    if (getPopulatedDrawingCount() < 2) {
        return false;
    }
    // Advance to the next non-empty saved drawing slot (wrapping 0..DRAWING_SLOT_COUNT-1)
    for (uint8_t offset = 1; offset < DRAWING_SLOT_COUNT; offset++) {
        uint8_t candidate = (activeDrawingSlot + offset) % DRAWING_SLOT_COUNT;
        if (isSlotPopulated(candidate)) {
            activeDrawingSlot = candidate;
            drawingRedrawNeeded = true;
            Serial.printf("[LED] Auto-cycled to Drawing Slot %u\n", (unsigned int)(activeDrawingSlot + 1));
            return true;
        }
    }
    return false;
}

uint8_t getPopulatedDrawingSlotsMask() {
    uint8_t mask = 0;
    for (uint8_t i = 0; i < DRAWING_SLOT_COUNT; i++) {
        if (isSlotPopulated(i)) {
            mask |= (uint8_t)(1U << i);
        }
    }
    return mask;
}

uint8_t getPopulatedDrawingCount() {
    uint8_t count = 0;
    for (uint8_t i = 0; i < DRAWING_SLOT_COUNT; i++) {
        if (isSlotPopulated(i)) count++;
    }
    return count;
}

void setDrawingAutoCycle(bool enabled, bool saveToPrefs) {
    bool effective = enabled && (getPopulatedDrawingCount() >= 2);
    drawingAutoCycleEnabled = effective;
    if (effective && !isSlotPopulated(activeDrawingSlot)) {
        nextDrawingSlot();
    }
    if (saveToPrefs) {
        SettingsManager::saveDrawingAutoCycle(drawingAutoCycleEnabled);
    }
}

bool getDrawingAutoCycle() {
    if (drawingAutoCycleEnabled && getPopulatedDrawingCount() < 2) {
        drawingAutoCycleEnabled = false;
    }
    return drawingAutoCycleEnabled;
}

void setDrawingCycleSeconds(uint8_t seconds, bool saveToPrefs) {
    if (seconds < DRAWING_CYCLE_MIN_SEC) seconds = DRAWING_CYCLE_MIN_SEC;
    if (seconds > DRAWING_CYCLE_MAX_SEC) seconds = DRAWING_CYCLE_MAX_SEC;
    drawingCycleSeconds = seconds;
    if (saveToPrefs) {
        SettingsManager::saveDrawingCycleSeconds(drawingCycleSeconds);
    }
}

uint8_t getDrawingCycleSeconds() {
    return drawingCycleSeconds;
}

void setDrawingPixel(uint8_t x, uint8_t y, uint8_t r, uint8_t g, uint8_t b) {
    if (x >= MATRIX_WIDTH || y >= MATRIX_HEIGHT) return;
    size_t off = ((size_t)y * MATRIX_WIDTH + x) * 3;
    drawingSlots[activeDrawingSlot][off]     = r;
    drawingSlots[activeDrawingSlot][off + 1] = g;
    drawingSlots[activeDrawingSlot][off + 2] = b;
    lastDrawingActivityMs = millis();
    drawingRedrawNeeded = true;
}

void getDrawingPixel(uint8_t x, uint8_t y, uint8_t& r, uint8_t& g, uint8_t& b) {
    if (x >= MATRIX_WIDTH || y >= MATRIX_HEIGHT) {
        r = g = b = 0;
        return;
    }
    size_t off = ((size_t)y * MATRIX_WIDTH + x) * 3;
    r = drawingSlots[activeDrawingSlot][off];
    g = drawingSlots[activeDrawingSlot][off + 1];
    b = drawingSlots[activeDrawingSlot][off + 2];
}

void clearDrawing(bool saveToPrefs) {
    memset(drawingSlots[activeDrawingSlot], 0, NUM_LEDS * 3);
    lastDrawingActivityMs = millis();
    drawingRedrawNeeded = true;
    if (drawingAutoCycleEnabled && getPopulatedDrawingCount() < 2) {
        drawingAutoCycleEnabled = false;
        if (saveToPrefs) {
            SettingsManager::saveDrawingAutoCycle(false);
        }
    }
    if (saveToPrefs) {
        saveDrawingCanvas();
    }
}

void fillDrawing(uint8_t r, uint8_t g, uint8_t b, bool saveToPrefs) {
    uint8_t* buf = drawingSlots[activeDrawingSlot];
    for (int i = 0; i < NUM_LEDS; i++) {
        size_t off = (size_t)i * 3;
        buf[off]     = r;
        buf[off + 1] = g;
        buf[off + 2] = b;
    }
    lastDrawingActivityMs = millis();
    drawingRedrawNeeded = true;
    if (saveToPrefs) {
        saveDrawingCanvas();
    }
}

void saveDrawingCanvas() {
    if (drawingAutoCycleEnabled && getPopulatedDrawingCount() < 2) {
        drawingAutoCycleEnabled = false;
        SettingsManager::saveDrawingAutoCycle(false);
    }
    SettingsManager::saveDrawingSlot(activeDrawingSlot, drawingSlots[activeDrawingSlot], NUM_LEDS * 3);
}

void loadDrawingSlot(uint8_t slot, const uint8_t* rgbData, size_t len, bool saveToPrefs) {
    if (slot < DRAWING_SLOT_COUNT && rgbData != nullptr && len == NUM_LEDS * 3) {
        memcpy(drawingSlots[slot], rgbData, len);
        if (slot == activeDrawingSlot) {
            lastDrawingActivityMs = millis();
            drawingRedrawNeeded = true;
        }
        if (drawingAutoCycleEnabled && getPopulatedDrawingCount() < 2) {
            drawingAutoCycleEnabled = false;
            if (saveToPrefs) {
                SettingsManager::saveDrawingAutoCycle(false);
            }
        }
        if (saveToPrefs) {
            SettingsManager::saveDrawingSlot(slot, drawingSlots[slot], NUM_LEDS * 3);
        }
    }
}

const uint8_t* getDrawingBuffer(size_t& outLen, uint8_t slot) {
    uint8_t target = (slot < DRAWING_SLOT_COUNT) ? slot : activeDrawingSlot;
    outLen = NUM_LEDS * 3;
    return drawingSlots[target];
}

} // namespace LEDManager
