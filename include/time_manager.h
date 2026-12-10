#ifndef TIME_MANAGER_H
#define TIME_MANAGER_H

#include <Arduino.h>
#include <time.h>

namespace TimeManager {
    // Initialize time tracking and kick off an async sync if Wi-Fi is connected
    void init();

    // Trigger a non-blocking timezone + NTP sync on Core 0 (safe to call on Wi-Fi reconnect or periodically)
    void syncAsync();

    // Call periodically from main loop to refresh timezone/DST every 6 hours
    void update();

    // Returns true once valid wall-clock time has been synchronized
    bool isSynced();

    // Populates timeinfo with current local time; returns false if not yet synced
    bool getCurrentTime(struct tm& timeinfo);
}

#endif // TIME_MANAGER_H
