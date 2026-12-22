#ifndef LED_MANAGER_H
#define LED_MANAGER_H

#include <Arduino.h>

enum SourceMode {
    SOURCE_SOUND = 0,
    SOURCE_DRAWING,
    SOURCE_ANIMATED,
    SOURCE_COUNT
};

enum CountdownState {
    COUNTDOWN_IDLE = 0,
    COUNTDOWN_RUNNING,
    COUNTDOWN_PAUSED,
    COUNTDOWN_EXPLODING,
    COUNTDOWN_FINISHED
};

enum CountdownStyle {
    COUNTDOWN_STYLE_DIGITAL = 0,
    COUNTDOWN_STYLE_HOURGLASS,
    COUNTDOWN_STYLE_EGG
};

enum VisualizerMode {
    MODE_WHITE_WAVEFORM = 0,
    MODE_AUDIO_PARTICLES,
    MODE_RAINBOW_WAVE,
    MODE_SOUND_RIPPLES,
    MODE_LAVA_LAMP,
    MODE_DIGITAL_RAIN,
    MODE_SPECTRUM_LINEAR,
    MODE_PULSING_TUNNEL,
    MODE_MARIO_RUN,
    MODE_CLOCK,
    MODE_FIREPLACE,
    MODE_EYES,
    MODE_STARFIELD,
    MODE_ANALOG_CLOCK,
    MODE_FIREWORKS,
    MODE_SPARKLES,
    MODE_SNOW,
    MODE_ORBIT_CLOCK,
    MODE_AMBIENT_CLOCK,
    MODE_BINARY_CLOCK,
    MODE_BORDER_CLOCK,
    MODE_HERO_WALK,
    MODE_BIOLUMINESCENCE,
    MODE_SINGLE_CELL,
    MODE_DANCING_BEARS,
    MODE_PHISH_LOGO,
    MODE_GHOST_SMOKE,
    MODE_EVENT_HORIZON,
    MODE_LIQUID_SPECTRUM,
    MODE_THE_ABYSS,
    MODE_ROCKY_LIPS,
    MODE_ONE_PIECE,
    MODE_PRIDE_FLAG,
    MODE_DIAGNOSTIC_HEART,
    MODE_BLOCKS,
    MODE_TESLA_COIL,
    MODE_HEDGEHOG,
    MODE_BOUNCY_BALL,
    MODE_SPOTLIGHTS,
    MODE_PONG,
    MODE_GOLDEN_RELIC,
    MODE_MOON_ROSE,
    // MODE_NOISE,
    // MODE_FIRE_PORTAL,
    // MODE_SUBSCRIBE,
    MODE_COUNT // Keeps track of total modes
};

namespace LEDManager {
    // Independent global Animated mode ("Mute Mic"), Drawing mode, and Countdown mode states
    bool isAnimatedMode();
    void setAnimatedMode(bool enabled, bool saveToPrefs = true);
    bool isDrawingMode();
    void setDrawingMode(bool enabled, bool saveToPrefs = true);
    bool isCountdownMode();
    void setCountdownMode(bool enabled);
    bool isClockMode(VisualizerMode mode);

    // Countdown timer controls and status
    CountdownState getCountdownState();
    const char* getCountdownStateName();
    uint32_t getCountdownRemainingMs();
    uint32_t getCountdownDurationMs();
    void startCountdown(uint32_t durationMs);
    void resumeCountdown();
    void pauseCountdown();
    void clearCountdown();
    bool getCountdownUseHue();
    void setCountdownUseHue(bool useHue, bool saveToPrefs = true);
    uint16_t getCountdownHue();
    void setCountdownHue(uint16_t hue, bool saveToPrefs = true);
    uint8_t getCountdownFastLEDHue();
    CountdownStyle getCountdownStyle();
    const char* getCountdownStyleName();
    void setCountdownStyle(CountdownStyle style);

    // Derived effective source helper (Drawing > Animated > Sound)
    SourceMode getSource();
    void setSource(SourceMode source, bool saveToPrefs = true);
    const char* getSourceName(SourceMode source);
    // Initialize the FastLED setup, grid dimensions, and safe brightness level
    void init();

    // Calculate and draw the active animation frame on the LED matrix
    void update();

    // Force a redraw on the next update() (useful for static WiFi mode after sleep/clear)
    void markDirty();

    // Set a specific animation mode
    void setMode(VisualizerMode mode, bool saveToPrefs = true);

    // Switch to the next available animation mode
    void nextMode(bool saveToPrefs = true);

    // Get the name of the active mode for debug logging and OLED display
    const char* getModeName(VisualizerMode mode);

    // Get the currently active mode
    VisualizerMode getActiveMode();

    // Set logical brightness (0-255), scaled to 0-MAX_BRIGHTNESS hardware output
    void setBrightness(uint8_t brightness, bool saveToPrefs = true);

    // Get current logical brightness (0-255)
    uint8_t getBrightness();

    // Set auto-cycle enabled/disabled
    void setAutoCycle(bool enabled, bool saveToPrefs = true);

    // Get auto-cycle status
    bool getAutoCycle();

    void setAutoCycleFavorites(bool enabled);
    bool getAutoCycleFavorites();
    void setFavoriteModes(const uint8_t* modes, uint8_t count);
    void nextAutoCycleMode(bool saveToPrefs = true);

    // Per-visualizer color mode (false = Full Color, true = Specific Hue)
    void setModeUseHue(VisualizerMode mode, bool useHue, bool saveToPrefs = true);
    bool getModeUseHue(VisualizerMode mode);
    void resetAllModeUseHue(bool saveToPrefs = true);

    // Per-visualizer hue angle (0-359 degrees)
    void setModeHue(VisualizerMode mode, uint16_t hue, bool saveToPrefs = true);
    uint16_t getModeHue(VisualizerMode mode);

    // Revision counter for infrequently-changing config arrays (modeColors, vizOrder)
    uint32_t getConfigRevision();

    // Convenience helpers for the currently active visualizer (FastLED 0-255 CHSV hue)
    bool isActiveFullColor();
    uint8_t getActiveHue();

    // Clock 12H / 24H display format (false = 12H, true = 24H)
    bool isClock24Hour();
    void setClock24Hour(bool is24Hour, bool saveToPrefs = true);

    // Runtime timezone configuration (IANA ID or "auto" + POSIX TZ rule)
    const String& getTimezoneId();
    const String& getTimezonePosix();
    void setTimezone(const String& tzId, const String& tzPosix, bool saveToPrefs = true);

    // Daily auto power-off (sleep) schedule in minutes since midnight (0..1439)
    bool isSleepScheduleEnabled();
    uint16_t getSleepOffMinutes();
    uint16_t getSleepOnMinutes();
    uint32_t getSleepScheduleRevision();
    void setSleepSchedule(bool enabled, uint16_t offMin, uint16_t onMin, bool saveToPrefs = true);

    // Custom display & Auto-Cycle order for non-clock visualizers
    uint8_t getVisualizerOrder(uint8_t* outBuf, uint8_t maxLen);
    void setVisualizerOrder(const uint8_t* order, uint8_t count, bool saveToPrefs = true);
    void resetVisualizerOrder(bool saveToPrefs = true);

    // Drawing 16x16 interactive canvas with up to DRAWING_SLOT_COUNT (8) saved slots
    uint8_t getActiveDrawingSlot();
    void setActiveDrawingSlot(uint8_t slot, bool saveToPrefs = true);
    bool nextDrawingSlot(); // Advances to next non-empty saved drawing slot (for auto-cycle)
    uint8_t getPopulatedDrawingSlotsMask(); // Bitmask (bit i = 1 if slot i has non-black pixels)
    uint8_t getPopulatedDrawingCount();     // Number of slots with at least one non-black pixel
    void setDrawingAutoCycle(bool enabled, bool saveToPrefs = true);
    bool getDrawingAutoCycle();
    void setDrawingCycleSeconds(uint8_t seconds, bool saveToPrefs = true);
    uint8_t getDrawingCycleSeconds();
    unsigned long getLastDrawingActivityMs(); // Timestamp of last user edit/slot selection
    void setDrawingPixel(uint8_t x, uint8_t y, uint8_t r, uint8_t g, uint8_t b);
    void getDrawingPixel(uint8_t x, uint8_t y, uint8_t& r, uint8_t& g, uint8_t& b);
    void clearDrawing(bool saveToPrefs = true);
    void fillDrawing(uint8_t r, uint8_t g, uint8_t b, bool saveToPrefs = true);
    void saveDrawingCanvas();
    void loadDrawingSlot(uint8_t slot, const uint8_t* rgbData, size_t len, bool saveToPrefs = false);
    const uint8_t* getDrawingBuffer(size_t& outLen, uint8_t slot = 255);
}

#endif // LED_MANAGER_H
