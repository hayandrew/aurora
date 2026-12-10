#include "time_manager.h"
#include "led_manager.h"
#include "project_config.h"
#include <WiFi.h>
#include <stdlib.h>

namespace TimeManager {

static const time_t MIN_VALID_EPOCH = 1700000000; // Nov 2023
static const unsigned long RESYNC_INTERVAL_MS = 6UL * 60UL * 60UL * 1000UL; // 6 hours
static const unsigned long RETRY_INTERVAL_MS  = 30UL * 1000UL;             // 30s retry if unsynced

static volatile bool syncInProgress = false;
static unsigned long lastSyncAttemptMs = 0;

static void timeSyncTask(void* parameter) {
    String tzPosix = LEDManager::getTimezonePosix();
    if (tzPosix.length() == 0) {
        tzPosix = TIMEZONE_POSIX;
    }
    Serial.printf("[Time] Syncing NTP with POSIX TZ: %s (%s)\n",
                  LEDManager::getTimezoneId().c_str(), tzPosix.c_str());
    configTzTime(tzPosix.c_str(), "pool.ntp.org", "time.nist.gov", "time.google.com");

    // Wait briefly (up to 4s) for NTP response so we can log the synchronized time
    struct tm timeinfo;
    for (int i = 0; i < 8; i++) {
        if (getLocalTime(&timeinfo, 500) && time(nullptr) > MIN_VALID_EPOCH) {
            Serial.printf("[Time] Synchronized local time: %02d:%02d:%02d\n",
                          timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
            break;
        }
    }

    // Re-apply latest runtime POSIX TZ in case it changed while NTP sync was in flight
    String latestTzPosix = LEDManager::getTimezonePosix();
    if (latestTzPosix.length() > 0) {
        setenv("TZ", latestTzPosix.c_str(), 1);
        tzset();
    }

    syncInProgress = false;
    vTaskDelete(NULL);
}

void init() {
    lastSyncAttemptMs = 0;
    const String& tzPosix = LEDManager::getTimezonePosix();
    if (tzPosix.length() > 0) {
        setenv("TZ", tzPosix.c_str(), 1);
        tzset();
    }
    if (WiFi.status() == WL_CONNECTED) {
        syncAsync();
    }
}

void syncAsync() {
    if (WiFi.status() != WL_CONNECTED || syncInProgress) {
        return;
    }
    syncInProgress = true;
    lastSyncAttemptMs = millis();

    BaseType_t ok = xTaskCreatePinnedToCore(
        timeSyncTask,
        "timeSyncTask",
        6144,
        NULL,
        1,
        NULL,
        0
    );
    if (ok != pdPASS) {
        syncInProgress = false;
        Serial.println("[Time] Failed to create timeSyncTask.");
    }
}

void update() {
    if (WiFi.status() != WL_CONNECTED || syncInProgress) {
        return;
    }
    unsigned long now = millis();
    unsigned long interval = isSynced() ? RESYNC_INTERVAL_MS : RETRY_INTERVAL_MS;
    if (lastSyncAttemptMs == 0 || (now - lastSyncAttemptMs >= interval)) {
        syncAsync();
    }
}

bool isSynced() {
    return time(nullptr) > MIN_VALID_EPOCH;
}

bool getCurrentTime(struct tm& timeinfo) {
    if (!isSynced()) {
        return false;
    }
    time_t now = time(nullptr);
    localtime_r(&now, &timeinfo);
    return true;
}

} // namespace TimeManager
