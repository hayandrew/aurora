#ifndef SETTINGS_MANAGER_H
#define SETTINGS_MANAGER_H

#include <Arduino.h>
#include "led_manager.h"

namespace SettingsManager {
    // Initialize preferences, load settings, and apply them
    void init();

    // Individual savers
    void saveBrightness(uint8_t brightness);
    void saveMode(VisualizerMode mode);
    void saveAnimatedMode(bool enabled);
    void saveDrawingMode(bool enabled);
    void saveSource(SourceMode source);
    void saveAutoCycle(bool enabled);
    void saveGain(float gain);
    void saveClock24Hour(bool is24Hour);
    void saveTimezone(const String& tzId, const String& tzPosix);
    void saveSleepSchedule(bool enabled, uint16_t offMin, uint16_t onMin);
    void saveVisualizerOrder(const uint8_t* order, uint8_t count);
    void clearVisualizerOrder();
    void saveModeColor(VisualizerMode mode, bool useHue, uint16_t hue);
    void saveCountdownColor(bool useHue, uint16_t hue);
    void saveDrawingSlotIndex(uint8_t slot);
    void saveDrawingSlot(uint8_t slot, const uint8_t* rgbData, size_t len);
    void saveDrawingAutoCycle(bool enabled);
    void saveDrawingCycleSeconds(uint8_t seconds);
}

#endif // SETTINGS_MANAGER_H
