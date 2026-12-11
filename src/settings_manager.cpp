#include "settings_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <Preferences.h>

namespace SettingsManager {
    static Preferences preferences;

    // Debounced NVS write state for rapid slider / color-picker updates
    static constexpr unsigned long NVS_DEBOUNCE_MS = 1000;
    static bool dirtyBrightness = false;
    static uint8_t pendingBrightness = 102;
    static bool dirtyGain = false;
    static float pendingGain = AUDIO_GAIN_DEFAULT;
    static uint64_t dirtyModeColorMask = 0;
    static bool dirtyCountdownColor = false;
    static bool pendingCdUseHue = false;
    static uint16_t pendingCdHue = 180;
    static unsigned long lastDirtyMs = 0;

    static bool hasPendingWrites() {
        return dirtyBrightness || dirtyGain || (dirtyModeColorMask != 0) || dirtyCountdownColor;
    }

    void flush() {
        if (!hasPendingWrites()) return;
        preferences.begin("led-viz", false);
        if (dirtyBrightness) {
            preferences.putUChar("brightness", pendingBrightness);
            Serial.printf("[Settings] Brightness saved: %d\n", pendingBrightness);
            dirtyBrightness = false;
        }
        if (dirtyGain) {
            preferences.putFloat("gain", pendingGain);
            Serial.printf("[Settings] Gain saved: %.2f\n", pendingGain);
            dirtyGain = false;
        }
        if (dirtyModeColorMask != 0) {
            uint64_t mask = dirtyModeColorMask;
            dirtyModeColorMask = 0;
            for (int i = 0; i < MODE_COUNT && i < 64; i++) {
                if (mask & (1ULL << i)) {
                    bool useHue = LEDManager::getModeUseHue((VisualizerMode)i);
                    uint16_t hue = LEDManager::getModeHue((VisualizerMode)i) % 360;
                    char keyUseHue[12];
                    char keyHue[12];
                    snprintf(keyUseHue, sizeof(keyUseHue), "muh_%d", i);
                    snprintf(keyHue, sizeof(keyHue), "mh_%d", i);
                    preferences.putBool(keyUseHue, useHue);
                    preferences.putUShort(keyHue, hue);
                    Serial.printf("[Settings] Mode %d color saved: useHue=%s, hue=%u\n",
                                  i, useHue ? "ON" : "OFF", (unsigned int)hue);
                }
            }
        }
        if (dirtyCountdownColor) {
            preferences.putBool("cd_use_hue", pendingCdUseHue);
            preferences.putUShort("cd_hue", pendingCdHue % 360);
            Serial.printf("[Settings] Countdown color saved: useHue=%s, hue=%u\n",
                          pendingCdUseHue ? "ON" : "OFF", (unsigned int)(pendingCdHue % 360));
            dirtyCountdownColor = false;
        }
        preferences.end();
    }

    void update() {
        if (hasPendingWrites() && (millis() - lastDirtyMs >= NVS_DEBOUNCE_MS)) {
            flush();
        }
    }

    void init() {
        Serial.println("[Settings] Loading persisted settings from NVS...");
        preferences.begin("led-viz", false); // read/write mode

        uint8_t mode = preferences.getUChar("mode", (uint8_t)MODE_BIOLUMINESCENCE);
        if (mode >= MODE_COUNT) mode = (uint8_t)MODE_BIOLUMINESCENCE;
        uint8_t brightness = preferences.getUChar("brightness", 102);
        bool animMode = preferences.getBool("anim_mode", false);
        bool drawMode = false;
        if (preferences.isKey("draw_mode")) {
            drawMode = preferences.getBool("draw_mode", false);
        } else if (preferences.isKey("source")) {
            uint8_t legacySrc = preferences.getUChar("source", (uint8_t)SOURCE_SOUND);
            drawMode = (legacySrc == (uint8_t)SOURCE_DRAWING);
            if (!preferences.isKey("anim_mode") && legacySrc == (uint8_t)SOURCE_ANIMATED) {
                animMode = true;
            }
        }
        bool autoCycle = preferences.getBool("autocycle", false);
        float gain = preferences.getFloat("gain", AUDIO_GAIN_DEFAULT);
        bool clock24h = preferences.getBool("clock_24h", CLOCK_24_HOUR != 0);
        String tzId = preferences.getString("tz_id", "auto");
        String tzPosix = preferences.getString("tz_posix", TIMEZONE_POSIX);
        if (tzId.length() == 0) tzId = "auto";
        if (tzPosix.length() == 0) tzPosix = TIMEZONE_POSIX;
        bool sleepEn = preferences.getBool("slp_en", false);
        uint16_t sleepOff = preferences.getUShort("slp_off", 22 * 60);
        uint16_t sleepOn = preferences.getUShort("slp_on", 7 * 60);
        if (sleepOff >= 1440) sleepOff = 22 * 60;
        if (sleepOn >= 1440) sleepOn = 7 * 60;

        bool useHueArr[MODE_COUNT];
        uint16_t hueArr[MODE_COUNT];
        for (int i = 0; i < MODE_COUNT; i++) {
            char keyUseHue[12];
            char keyHue[12];
            snprintf(keyUseHue, sizeof(keyUseHue), "muh_%d", i);
            snprintf(keyHue, sizeof(keyHue), "mh_%d", i);
            useHueArr[i] = preferences.getBool(keyUseHue, false);
            hueArr[i] = preferences.getUShort(keyHue, 0);
        }

        uint8_t savedVizOrder[MODE_COUNT];
        size_t savedVizOrderLen = 0;
        if (preferences.isKey("viz_ord")) {
            size_t len = preferences.getBytesLength("viz_ord");
            if (len > 0 && len <= MODE_COUNT) {
                savedVizOrderLen = preferences.getBytes("viz_ord", savedVizOrder, len);
            }
        }

        preferences.end();

        Serial.printf("[Settings] Loaded settings: Mode=%d, Brightness=%d, Animated=%d, Drawing=%d, AutoCycle=%d, Gain=%.2f, Clock24H=%d, TZ=%s (%s)\n",
                      mode, brightness, animMode ? 1 : 0, drawMode ? 1 : 0, autoCycle, gain, clock24h ? 1 : 0, tzId.c_str(), tzPosix.c_str());

        // Apply loaded values but do NOT save them back to flash during loading
        LEDManager::setMode((VisualizerMode)mode, false);
        LEDManager::setBrightness(brightness, false);
        LEDManager::setAnimatedMode(animMode, false);
        LEDManager::setDrawingMode(drawMode, false);
        LEDManager::setAutoCycle(autoCycle, false);
        LEDManager::setClock24Hour(clock24h, false);
        LEDManager::setTimezone(tzId, tzPosix, false);
        LEDManager::setSleepSchedule(sleepEn, sleepOff, sleepOn, false);
        if (savedVizOrderLen > 0) {
            LEDManager::setVisualizerOrder(savedVizOrder, (uint8_t)savedVizOrderLen, false);
        } else {
            LEDManager::resetVisualizerOrder(false);
        }
        AudioProcessor::setGain(gain, false);
        for (int i = 0; i < MODE_COUNT; i++) {
            LEDManager::setModeUseHue((VisualizerMode)i, useHueArr[i], false);
            LEDManager::setModeHue((VisualizerMode)i, hueArr[i], false);
        }

        // Load saved Countdown custom hue
        preferences.begin("led-viz", true);
        bool savedCdUseHue = preferences.getBool("cd_use_hue", false);
        uint16_t savedCdHue = preferences.getUShort("cd_hue", 180) % 360;
        preferences.end();
        LEDManager::setCountdownUseHue(savedCdUseHue, false);
        LEDManager::setCountdownHue(savedCdHue, false);

        // Load saved Drawing 16x16 slots (0..DRAWING_SLOT_COUNT-1) and active slot index
        preferences.begin("drawing", false);
        uint8_t savedSlot = preferences.getUChar("active", 0);
        if (savedSlot >= DRAWING_SLOT_COUNT) savedSlot = 0;
        size_t expectedLen = NUM_LEDS * 3;
        static uint8_t drawBuf[NUM_LEDS * 3];
        int loadedSlots = 0;

        for (uint8_t s = 0; s < DRAWING_SLOT_COUNT; s++) {
            char key[10];
            snprintf(key, sizeof(key), "slot_%u", (unsigned int)s);
            if (preferences.isKey(key) && preferences.getBytesLength(key) == expectedLen) {
                preferences.getBytes(key, drawBuf, expectedLen);
                LEDManager::loadDrawingSlot(s, drawBuf, expectedLen);
                loadedSlots++;
            }
        }

        // Migrate legacy single "canvas" key into slot_0 if present and slot_0 is empty
        if (!preferences.isKey("slot_0") && preferences.isKey("canvas") &&
            preferences.getBytesLength("canvas") == expectedLen) {
            preferences.getBytes("canvas", drawBuf, expectedLen);
            LEDManager::loadDrawingSlot(0, drawBuf, expectedLen);
            preferences.putBytes("slot_0", drawBuf, expectedLen);
            preferences.remove("canvas");
            loadedSlots++;
        }

        bool savedDrawCycle = preferences.getBool("draw_cycle", false);
        uint8_t savedDrawSec = preferences.getUChar("draw_sec", DRAWING_CYCLE_DEFAULT_SEC);
        if (savedDrawSec < DRAWING_CYCLE_MIN_SEC || savedDrawSec > DRAWING_CYCLE_MAX_SEC) {
            savedDrawSec = DRAWING_CYCLE_DEFAULT_SEC;
        }

        preferences.end();
        LEDManager::setActiveDrawingSlot(savedSlot, false);
        LEDManager::setDrawingCycleSeconds(savedDrawSec, false);
        LEDManager::setDrawingAutoCycle(savedDrawCycle, false);
        if (loadedSlots > 0) {
            Serial.printf("[Settings] Loaded %d persisted Drawing slot(s) (active: %u, cycle: %s, speed: %us).\n",
                          loadedSlots, (unsigned int)(savedSlot + 1),
                          LEDManager::getDrawingAutoCycle() ? "ON" : "OFF",
                          (unsigned int)LEDManager::getDrawingCycleSeconds());
        }
    }

    void saveBrightness(uint8_t brightness) {
        pendingBrightness = brightness;
        dirtyBrightness = true;
        lastDirtyMs = millis();
    }

    void saveMode(VisualizerMode mode) {
        preferences.begin("led-viz", false);
        preferences.putUChar("mode", (uint8_t)mode);
        preferences.end();
        Serial.printf("[Settings] Mode saved: %d\n", (int)mode);
    }

    void saveAnimatedMode(bool enabled) {
        preferences.begin("led-viz", false);
        preferences.putBool("anim_mode", enabled);
        preferences.end();
        Serial.printf("[Settings] AnimatedMode (Mute Mic) saved: %s\n", enabled ? "ON" : "OFF");
    }

    void saveDrawingMode(bool enabled) {
        preferences.begin("led-viz", false);
        preferences.putBool("draw_mode", enabled);
        preferences.end();
        Serial.printf("[Settings] DrawingMode saved: %s\n", enabled ? "ON" : "OFF");
    }

    void saveSource(SourceMode source) {
        preferences.begin("led-viz", false);
        preferences.putUChar("source", (uint8_t)source);
        preferences.putBool("draw_mode", source == SOURCE_DRAWING);
        if (source != SOURCE_DRAWING) {
            preferences.putBool("anim_mode", source == SOURCE_ANIMATED);
        }
        preferences.end();
        Serial.printf("[Settings] Source saved: %d\n", (int)source);
    }

    void saveAutoCycle(bool enabled) {
        preferences.begin("led-viz", false);
        preferences.putBool("autocycle", enabled);
        preferences.end();
        Serial.printf("[Settings] AutoCycle saved: %s\n", enabled ? "ON" : "OFF");
    }

    void saveGain(float gain) {
        pendingGain = gain;
        dirtyGain = true;
        lastDirtyMs = millis();
    }

    void saveClock24Hour(bool is24Hour) {
        preferences.begin("led-viz", false);
        preferences.putBool("clock_24h", is24Hour);
        preferences.end();
        Serial.printf("[Settings] Clock24H saved: %s\n", is24Hour ? "24H" : "12H");
    }

    void saveTimezone(const String& tzId, const String& tzPosix) {
        preferences.begin("led-viz", false);
        preferences.putString("tz_id", tzId);
        preferences.putString("tz_posix", tzPosix);
        preferences.end();
        Serial.printf("[Settings] Timezone saved: %s (%s)\n", tzId.c_str(), tzPosix.c_str());
    }

    void saveSleepSchedule(bool enabled, uint16_t offMin, uint16_t onMin) {
        if (offMin >= 1440) offMin = 22 * 60;
        if (onMin >= 1440) onMin = 7 * 60;
        preferences.begin("led-viz", false);
        preferences.putBool("slp_en", enabled);
        preferences.putUShort("slp_off", offMin);
        preferences.putUShort("slp_on", onMin);
        preferences.end();
        Serial.printf("[Settings] Sleep schedule saved: %s (%02u:%02u -> %02u:%02u)\n",
                      enabled ? "ON" : "OFF",
                      (unsigned int)(offMin / 60), (unsigned int)(offMin % 60),
                      (unsigned int)(onMin / 60), (unsigned int)(onMin % 60));
    }

    void saveVisualizerOrder(const uint8_t* order, uint8_t count) {
        if (order == nullptr || count == 0 || count > MODE_COUNT) return;
        preferences.begin("led-viz", false);
        preferences.putBytes("viz_ord", order, count);
        preferences.end();
        Serial.printf("[Settings] Visualizer order saved (%u modes).\n", (unsigned int)count);
    }

    void clearVisualizerOrder() {
        preferences.begin("led-viz", false);
        if (preferences.isKey("viz_ord")) {
            preferences.remove("viz_ord");
        }
        preferences.end();
        Serial.println("[Settings] Visualizer order reset to default.");
    }

    void saveModeColor(VisualizerMode mode, bool useHue, uint16_t hue) {
        (void)useHue;
        (void)hue;
        if (mode >= MODE_COUNT || (int)mode >= 64) return;
        dirtyModeColorMask |= (1ULL << (int)mode);
        lastDirtyMs = millis();
    }

    void resetAllModeUseHue() {
        dirtyModeColorMask = 0;
        preferences.begin("led-viz", false);
        int cleared = 0;
        for (int i = 0; i < MODE_COUNT; i++) {
            char keyUseHue[12];
            snprintf(keyUseHue, sizeof(keyUseHue), "muh_%d", i);
            if (preferences.isKey(keyUseHue) && preferences.getBool(keyUseHue, false)) {
                preferences.putBool(keyUseHue, false);
                cleared++;
            }
        }
        preferences.end();
        Serial.printf("[Settings] Reset custom hue flag on %d mode(s) in a single NVS batch.\n", cleared);
    }

    void saveCountdownColor(bool useHue, uint16_t hue) {
        pendingCdUseHue = useHue;
        pendingCdHue = hue % 360;
        dirtyCountdownColor = true;
        lastDirtyMs = millis();
    }

    void saveDrawingSlotIndex(uint8_t slot) {
        if (slot >= DRAWING_SLOT_COUNT) return;
        preferences.begin("drawing", false);
        preferences.putUChar("active", slot);
        preferences.end();
        Serial.printf("[Settings] Active drawing slot saved: %u\n", (unsigned int)(slot + 1));
    }

    void saveDrawingSlot(uint8_t slot, const uint8_t* rgbData, size_t len) {
        if (slot >= DRAWING_SLOT_COUNT || rgbData == nullptr || len == 0) return;
        char key[10];
        snprintf(key, sizeof(key), "slot_%u", (unsigned int)slot);

        bool allZero = true;
        for (size_t i = 0; i < len; i++) {
            if (rgbData[i] != 0) { allZero = false; break; }
        }

        preferences.begin("drawing", false);
        if (allZero) {
            // Remove empty slots from NVS to conserve flash space (skip if already absent)
            if (preferences.isKey(key)) {
                preferences.remove(key);
                Serial.printf("[Settings] Drawing slot %u cleared from NVS.\n", (unsigned int)(slot + 1));
            }
        } else {
            // Skip flash write if persisted slot bytes are already identical (prevents NVS wear)
            bool identical = false;
            if (preferences.isKey(key) && preferences.getBytesLength(key) == len && len <= NUM_LEDS * 3) {
                static uint8_t existingBuf[NUM_LEDS * 3];
                if (preferences.getBytes(key, existingBuf, len) == len &&
                    memcmp(existingBuf, rgbData, len) == 0) {
                    identical = true;
                }
            }
            if (!identical) {
                preferences.putBytes(key, rgbData, len);
                Serial.printf("[Settings] Drawing slot %u saved to NVS.\n", (unsigned int)(slot + 1));
            }
        }
        preferences.end();
    }

    void saveDrawingAutoCycle(bool enabled) {
        preferences.begin("drawing", false);
        preferences.putBool("draw_cycle", enabled);
        preferences.end();
        Serial.printf("[Settings] Drawing AutoCycle saved: %s\n", enabled ? "ON" : "OFF");
    }

    void saveDrawingCycleSeconds(uint8_t seconds) {
        preferences.begin("drawing", false);
        preferences.putUChar("draw_sec", seconds);
        preferences.end();
        Serial.printf("[Settings] Drawing Cycle speed saved: %us\n", (unsigned int)seconds);
    }
}
