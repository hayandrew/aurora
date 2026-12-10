#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <Arduino.h>

enum SetupVerifyState {
    VERIFY_IDLE = 0,
    VERIFY_CHECKING,
    VERIFY_OK,
    VERIFY_CONFLICT,
    VERIFY_WIFI_FAILED
};

namespace WiFiManager {
    // Load credentials & panel name from NVS, connect via DHCP, start mDNS,
    // or start the Aurora-Setup-<4HEX> Access Point + Captive Portal if unconfigured/unreachable.
    // The optional onWaitTick callback is invoked periodically during boot connection wait (e.g., LED animation).
    void init(void (*onWaitTick)(unsigned long) = nullptr);

    // Process captive portal DNS requests, deferred reboots, async setup verification, and safe reconnects.
    void update();

    // True when currently hosting the Setup AP
    bool isSetupMode();

    // True when connected to a Wi-Fi STA network
    bool isConnected();

    // Unique 4-char uppercase hex hardware ID derived from the ESP32 STA MAC (e.g. "45A0")
    String getDeviceId();

    // Unique Setup AP SSID (e.g. "Aurora-Setup-45A0")
    String getSetupApSsid();

    // User-chosen friendly panel name (empty if using default MAC-based hostname)
    String getPanelName();

    // Active mDNS/DHCP hostname without ".local" (e.g. "aurora-desk" or "aurora-45a0")
    String getHostname();

    // Default mDNS hostname without ".local" when panelName is blank (e.g. "aurora-45a0")
    String getDefaultHostname();

    // Preview sanitized mDNS hostname (without ".local") for any candidate panel name
    String previewHostname(const String& rawName);

    // Query LAN via mDNS to check if another device already owns <hostNoLocal>.local
    bool isHostnameInUse(const String& hostNoLocal);

    // True if boot-time mDNS conflict forced fallback to defaultHostname
    bool hasHostnameConflict();

    // Update the friendly panel name in NVS and restart mDNS immediately.
    // Returns false and populates outError if another device on the LAN already uses the resulting URL.
    bool setPanelName(const String& name, String& outError, bool checkConflict = true);

    // Currently configured/connected SSID (empty if unconfigured)
    String getConfiguredSsid();

    // In Setup AP mode: asynchronously test Wi-Fi connection and check mDNS for hostname collisions before saving
    void startSetupVerifyAndSave(const String& ssid, const String& password, bool updateName, const String& panelName);
    SetupVerifyState getVerifyState();
    String getVerifyMessage();
    String getVerifyHostname();
    String getVerifyIp();

    // Save new Wi-Fi credentials (and optional panel name) to NVS and schedule a clean reboot
    void saveCredentialsAndReboot(const String& ssid, const String& password, bool updateName = false, const String& panelName = "");

    // Clear saved Wi-Fi credentials, force Setup AP on next boot, and schedule a clean reboot
    void resetCredentialsAndReboot();
}

#endif // WIFI_MANAGER_H
