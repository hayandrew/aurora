#include "wifi_manager.h"
#include "project_config.h"
#include "time_manager.h"
#include <WiFi.h>
#include <ESPmDNS.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <esp_system.h>
#include <esp_wifi.h>

namespace WiFiManager {

static const uint16_t DNS_PORT = 53;
static const unsigned long CONNECT_TIMEOUT_MS = 28000;
static const unsigned long VERIFY_TIMEOUT_MS = 12000;
static const unsigned long RECONNECT_INTERVAL_MS = 15000;

static DNSServer dnsServer;
static Preferences wifiPrefs;

static String deviceIdUpper;
static String deviceIdLower;
static String setupApSsid;
static String defaultHostname;
static String savedPanelName;
static String activeHostname;
static bool hostnameConflictFlag = false;

static String savedSsid;
static String savedPass;
static bool inSetupMode = false;
static bool mdnsStarted = false;
static bool wasConnected = false;
static unsigned long lastReconnectAttemptMs = 0;

static bool rebootScheduled = false;
static unsigned long rebootAtMs = 0;

// Async Setup AP verification state (tests Wi-Fi + mDNS collision before saving)
static SetupVerifyState verifyState = VERIFY_IDLE;
static unsigned long verifyStartMs = 0;
static String pendingSsid;
static String pendingPass;
static bool pendingUpdateName = false;
static String pendingPanelName;
static String pendingCandidateHost;
static String verifyMessage;
static String verifyHostname;
static String verifyIp;

static String sanitizePanelName(const String& raw) {
    String clean = raw;
    clean.trim();
    if (clean.length() > 24) {
        clean = clean.substring(0, 24);
        clean.trim();
    }
    return clean;
}

static String buildHostnameFromName(const String& rawName) {
    String slug;
    slug.reserve(32);
    bool lastWasDash = true; // prevents leading hyphen

    for (size_t i = 0; i < rawName.length(); i++) {
        char c = rawName.charAt(i);
        if (c >= 'A' && c <= 'Z') {
            c = (char)(c - 'A' + 'a');
        }
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            slug += c;
            lastWasDash = false;
        } else if (c == ' ' || c == '-' || c == '_') {
            if (!lastWasDash) {
                slug += '-';
                lastWasDash = true;
            }
        }
    }
    while (slug.endsWith("-")) {
        slug.remove(slug.length() - 1);
    }

    if (slug.length() == 0) {
        return defaultHostname;
    }

    String prefix = String(MDNS_HOSTNAME) + "-";
    String host;
    if (slug == MDNS_HOSTNAME || slug.startsWith(prefix)) {
        host = slug;
    } else {
        host = prefix + slug;
    }

    if (host.length() > 32) {
        host = host.substring(0, 32);
        while (host.endsWith("-")) {
            host.remove(host.length() - 1);
        }
    }
    return host.length() > 0 ? host : defaultHostname;
}

static void initDeviceIdentity() {
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);

    char idUp[5];
    char idLo[5];
    snprintf(idUp, sizeof(idUp), "%02X%02X", mac[4], mac[5]);
    snprintf(idLo, sizeof(idLo), "%02x%02x", mac[4], mac[5]);

    deviceIdUpper = idUp;
    deviceIdLower = idLo;
    setupApSsid = String(SETUP_AP_SSID) + "-" + deviceIdUpper;
    defaultHostname = String(MDNS_HOSTNAME) + "-" + deviceIdLower;
    activeHostname = defaultHostname;
}

static void startMdnsForHost(const String& host) {
    if (mdnsStarted) {
        MDNS.end();
        mdnsStarted = false;
    }
    if (MDNS.begin(host.c_str())) {
        MDNS.addService("http", "tcp", 80);
        mdnsStarted = true;
        Serial.printf("[mDNS] Responder started: http://%s.local\n", host.c_str());
    } else {
        Serial.printf("[mDNS] Failed to start mDNS responder for '%s'!\n", host.c_str());
    }
}

static bool isHostnameInUseInternal(const String& hostNoLocal, void (*onWaitTick)(unsigned long)) {
    if (WiFi.status() != WL_CONNECTED || hostNoLocal.length() == 0) {
        return false;
    }

    // Ensure mDNS subsystem is initialized before querying
    if (!mdnsStarted) {
        startMdnsForHost(defaultHostname);
    }

    IPAddress myStaIp = WiFi.localIP();
    IPAddress myApIp = WiFi.softAPIP();
    char hostBuf[40];
    hostNoLocal.toCharArray(hostBuf, sizeof(hostBuf));

    // Send up to 2 short queries to guard against UDP multicast packet loss
    for (int attempt = 0; attempt < 2; attempt++) {
        if (onWaitTick != nullptr) {
            onWaitTick(millis());
        }
        IPAddress resolved = MDNS.queryHost(hostBuf, 750);
        if (resolved != IPAddress(0, 0, 0, 0) &&
            resolved != myStaIp &&
            resolved != myApIp) {
            Serial.printf("[mDNS] Conflict check: '%s.local' is already owned by %s\n",
                          hostBuf, resolved.toString().c_str());
            return true;
        }
    }
    Serial.printf("[mDNS] Conflict check: '%s.local' is available.\n", hostBuf);
    return false;
}

bool isHostnameInUse(const String& hostNoLocal) {
    return isHostnameInUseInternal(hostNoLocal, nullptr);
}

static void startMdns(bool checkConflictOnLan = false, void (*onWaitTick)(unsigned long) = nullptr) {
    hostnameConflictFlag = false;
    if (checkConflictOnLan && !inSetupMode && WiFi.status() == WL_CONNECTED &&
        activeHostname != defaultHostname) {
        // Temporarily bind to our unique MAC hostname while probing the desired friendly hostname
        startMdnsForHost(defaultHostname);
        if (isHostnameInUseInternal(activeHostname, onWaitTick)) {
            Serial.printf("[mDNS] WARNING: '%s.local' already exists on LAN! Falling back to '%s.local'.\n",
                          activeHostname.c_str(), defaultHostname.c_str());
            hostnameConflictFlag = true;
            activeHostname = defaultHostname;
            WiFi.setHostname(activeHostname.c_str());
            return;
        }
    }
    startMdnsForHost(activeHostname);
}

struct WifiRfProfile {
    wifi_power_t txPower;
    uint8_t protocol;
    const char* label;
};

#if defined(CONFIG_IDF_TARGET_ESP32C3)
static const WifiRfProfile RF_PROFILES[] = {
    { WIFI_POWER_15dBm,  WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G,                      "15dBm 11b/g"    },
    { WIFI_POWER_8_5dBm, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G,                      "8.5dBm 11b/g"   },
    { WIFI_POWER_11dBm,  WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G,                      "11dBm 11b/g"    },
    { WIFI_POWER_13dBm,  WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G,                      "13dBm 11b/g"    },
    { WIFI_POWER_17dBm,  WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G,                      "17dBm 11b/g"    },
};
#else
static const WifiRfProfile RF_PROFILES[] = {
    { WIFI_POWER_19_5dBm, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N, "19.5dBm 11b/g/n" },
    { WIFI_POWER_15dBm,   WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N, "15dBm 11b/g/n"   },
    { WIFI_POWER_11dBm,   WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G,                     "11dBm 11b/g"     },
};
#endif
static constexpr int NUM_RF_PROFILES = (int)(sizeof(RF_PROFILES) / sizeof(RF_PROFILES[0]));
static int activeRfProfileIdx = 0;

static bool cachedBestApValid = false;
static int32_t cachedBestChannel = 0;
static uint8_t cachedBestBssid[6] = {0};

static void applyRfProfile(int idx) {
    if (idx < 0 || idx >= NUM_RF_PROFILES) idx = 0;
    activeRfProfileIdx = idx;
    const WifiRfProfile& p = RF_PROFILES[activeRfProfileIdx];
    esp_wifi_set_protocol(WIFI_IF_STA, p.protocol);
#if defined(CONFIG_IDF_TARGET_ESP32C3)
    esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20);
#endif
    WiFi.setTxPower(p.txPower);
}

static void applyBoardWifiProtocol() {
    applyRfProfile(activeRfProfileIdx);
}

static void applyBoardWifiPower() {
    WiFi.setTxPower(RF_PROFILES[activeRfProfileIdx].txPower);
}

static void applyLowLatencyWifi() {
    applyRfProfile(activeRfProfileIdx);
    WiFi.setSleep(false);
    esp_wifi_set_ps(WIFI_PS_NONE); // Low-latency Wi-Fi for responsive Web UI & smooth LEDs while awake
}

static void onWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
    if (event == ARDUINO_EVENT_WIFI_STA_CONNECTED) {
        const uint8_t* b = info.wifi_sta_connected.bssid;
        Serial.printf("[WiFi] Event: STA associated (ch=%d, bssid=%02X:%02X:%02X:%02X:%02X:%02X)\n",
                      (int)info.wifi_sta_connected.channel, b[0], b[1], b[2], b[3], b[4], b[5]);
    } else if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
        Serial.printf("[WiFi] Event: STA disconnected (reason=%d)\n",
                      (int)info.wifi_sta_disconnected.reason);
    }
}

#if defined(CONFIG_IDF_TARGET_ESP32C3)
static constexpr unsigned long BOOT_LED_TICK_INTERVAL_MS = 300;
#else
static constexpr unsigned long BOOT_LED_TICK_INTERVAL_MS = 120;
#endif

static void scanBestApForSsid(const String& ssid, void (*onWaitTick)(unsigned long) = nullptr) {
    cachedBestApValid = false;
    int bestRssi = -999;

    // Async scan so boot loading dots keep animating smoothly during the ~2s channel sweep
    int16_t status = WiFi.scanNetworks(true, false, false, 150);
    unsigned long scanStart = millis();
    unsigned long lastTickDraw = 0;
    while (status == WIFI_SCAN_RUNNING && (millis() - scanStart < 6000)) {
        unsigned long now = millis();
        if (onWaitTick != nullptr && (lastTickDraw == 0 || (now - lastTickDraw >= BOOT_LED_TICK_INTERVAL_MS))) {
            lastTickDraw = now;
            onWaitTick(now);
        }
        delay(30);
        status = WiFi.scanComplete();
    }

    int n = (status >= 0) ? (int)status : -1;
    if (n > 0) {
        for (int i = 0; i < n; i++) {
            if (WiFi.SSID(i) == ssid) {
                int rssi = WiFi.RSSI(i);
                int ch = WiFi.channel(i);
                const uint8_t* b = WiFi.BSSID(i);
                Serial.printf("[WiFi] Scan match '%s': ch=%d, rssi=%d dBm, bssid=%02X:%02X:%02X:%02X:%02X:%02X, enc=%d\n",
                              ssid.c_str(), ch, rssi, b[0], b[1], b[2], b[3], b[4], b[5], (int)WiFi.encryptionType(i));
                if (rssi > bestRssi) {
                    bestRssi = rssi;
                    cachedBestChannel = ch;
                    memcpy(cachedBestBssid, b, 6);
                    cachedBestApValid = true;
                }
            }
        }
        WiFi.scanDelete();
    } else {
        WiFi.scanDelete();
        Serial.printf("[WiFi] Scan returned %d networks\n", n);
    }
}

static void startConnectWithProfile(const String& ssid, const String& pass, int profileIdx) {
    applyRfProfile(profileIdx);
    WiFi.setSleep(false);
    const WifiRfProfile& p = RF_PROFILES[activeRfProfileIdx];

    if (cachedBestApValid) {
        Serial.printf("[WiFi] Trying profile [%s] -> ch=%d, bssid=%02X:%02X:%02X:%02X:%02X:%02X...\n",
                      p.label, (int)cachedBestChannel,
                      cachedBestBssid[0], cachedBestBssid[1], cachedBestBssid[2],
                      cachedBestBssid[3], cachedBestBssid[4], cachedBestBssid[5]);
        WiFi.begin(ssid.c_str(), pass.c_str(), cachedBestChannel, cachedBestBssid, true);
    } else {
        Serial.printf("[WiFi] Trying profile [%s] -> SSID '%s'...\n", p.label, ssid.c_str());
        WiFi.begin(ssid.c_str(), pass.c_str());
    }
    WiFi.setTxPower(p.txPower);
}

static void startSetupAP() {
    if (inSetupMode) return;

    Serial.printf("[WiFi] Starting Setup Access Point: %s\n", setupApSsid.c_str());
    WiFi.disconnect(false);
    WiFi.mode(WIFI_AP_STA); // AP + STA so network scanning & setup verification work while AP stays online
    WiFi.softAP(setupApSsid.c_str()); // Open network for frictionless first-time setup
    applyBoardWifiPower(); // Must be called AFTER softAP/begin so esp_wifi_start doesn't reset TX power
    delay(100);

    IPAddress apIP = WiFi.softAPIP();
    Serial.printf("[WiFi] Setup AP Ready! Connect to '%s' and open http://%s\n",
                  setupApSsid.c_str(), apIP.toString().c_str());

    // Redirect all DNS queries to the ESP32 AP IP to trigger OS captive portal popups
    dnsServer.setErrorReplyCode(DNSReplyCode::NoError);
    dnsServer.start(DNS_PORT, "*", apIP);
    inSetupMode = true;
    startMdns(false);
}

static void stopSetupAP() {
    if (!inSetupMode) return;
    dnsServer.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);
    inSetupMode = false;
    Serial.println("[WiFi] Setup AP stopped; operating in STA mode.");
}

static bool loadConfig() {
    wifiPrefs.begin("wifi-cfg", false);
    savedSsid = wifiPrefs.getString("ssid", "");
    savedPass = wifiPrefs.getString("pass", "");
    savedPanelName = sanitizePanelName(wifiPrefs.getString("name", ""));
    wifiPrefs.end();

    activeHostname = buildHostnameFromName(savedPanelName);
    Serial.printf("[WiFi] Device ID: %s | Setup AP: %s | Hostname: %s.local\n",
                  deviceIdUpper.c_str(), setupApSsid.c_str(), activeHostname.c_str());

    if (savedSsid.length() > 0) {
        Serial.printf("[WiFi] Loaded saved Wi-Fi SSID from NVS: %s\n", savedSsid.c_str());
        return true;
    }

    Serial.println("[WiFi] No Wi-Fi credentials configured. Entering Setup AP mode.");
    return false;
}

void init(void (*onWaitTick)(unsigned long)) {
    if (onWaitTick != nullptr) {
        onWaitTick(millis());
    }
    initDeviceIdentity();
    bool hasCreds = loadConfig();

    WiFi.onEvent(onWiFiEvent);
    WiFi.persistent(false);
    WiFi.setHostname(activeHostname.c_str());
    WiFi.setAutoReconnect(true);
    WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
    WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);

    if (!hasCreds) {
        startSetupAP();
        return;
    }

    // Use DHCP so the panel works automatically on any home router subnet
    WiFi.mode(WIFI_STA);
    applyRfProfile(0);
    Serial.printf("[WiFi] Connecting to SSID: %s...\n", savedSsid.c_str());
    scanBestApForSsid(savedSsid, onWaitTick);
    startConnectWithProfile(savedSsid, savedPass, 0);

    unsigned long startWait = millis();
    unsigned long lastRetry = startWait;
    unsigned long lastTickDraw = 0;
    int retries = 0;

    while (WiFi.status() != WL_CONNECTED && (millis() - startWait < CONNECT_TIMEOUT_MS)) {
        unsigned long now = millis();
        // Throttle boot LED updates so SPI2 isn't continuously pulsing during Wi-Fi handshake
        if (onWaitTick != nullptr && (lastTickDraw == 0 || (now - lastTickDraw >= BOOT_LED_TICK_INTERVAL_MS))) {
            lastTickDraw = now;
            onWaitTick(now);
        }
        delay(30);

        if (now - lastRetry >= 9000) {
            wl_status_t st = WiFi.status();
            if (st != WL_CONNECTED) {
                retries++;
                int nextProfile = retries % NUM_RF_PROFILES;
                Serial.printf("[WiFi] Attempt %d timed out (status=%d). Switching profile...\n",
                              retries, (int)st);
                WiFi.disconnect(false);
                delay(150);
                startConnectWithProfile(savedSsid, savedPass, nextProfile);
            }
            lastRetry = millis();
        }
    }

    if (WiFi.status() == WL_CONNECTED) {
        wasConnected = true;
        applyLowLatencyWifi();
        Serial.println("\n[WiFi] Connected successfully!");
        Serial.printf("[WiFi] IP Address: %s (RSSI: %d dBm, Profile: %s, TX Power: %d)\n",
                      WiFi.localIP().toString().c_str(), WiFi.RSSI(),
                      RF_PROFILES[activeRfProfileIdx].label, (int)WiFi.getTxPower());
        startMdns(true, onWaitTick);
    } else {
        wasConnected = false;
        Serial.println("\n[WiFi] Connection failed! Launching Setup AP so user can configure Wi-Fi.");
        startSetupAP();
    }
}

void update() {
    if (rebootScheduled && millis() >= rebootAtMs) {
        Serial.println("[WiFi] Restarting device to apply Wi-Fi settings...");
        delay(100);
        ESP.restart();
    }

    if (inSetupMode) {
        dnsServer.processNextRequest();
    }

    // Handle async Setup AP Wi-Fi + mDNS conflict verification
    if (verifyState == VERIFY_CHECKING) {
        if (WiFi.status() == WL_CONNECTED) {
            Serial.printf("[WiFi] Setup verify connected to '%s' (IP: %s). Probing '%s.local'...\n",
                          pendingSsid.c_str(), WiFi.localIP().toString().c_str(), pendingCandidateHost.c_str());
            bool conflict = false;
            if (pendingCandidateHost != defaultHostname) {
                // Ensure we are NOT advertising pendingCandidateHost ourselves while probing
                startMdnsForHost(defaultHostname);
                conflict = isHostnameInUse(pendingCandidateHost);
            }

            if (conflict) {
                verifyState = VERIFY_CONFLICT;
                verifyHostname = pendingCandidateHost + ".local";
                verifyMessage = "http://" + verifyHostname + " is already in use by another panel on your network. Please choose a different Panel Name.";
                WiFi.disconnect(false); // Keep Setup AP online so user can pick another name
                startMdnsForHost(defaultHostname);
                Serial.printf("[WiFi] Setup verify rejected: %s\n", verifyMessage.c_str());
            } else {
                // Verified clean — persist credentials & panel name, then schedule reboot
                wifiPrefs.begin("wifi-cfg", false);
                wifiPrefs.putString("ssid", pendingSsid);
                wifiPrefs.putString("pass", pendingPass);
                if (pendingUpdateName) {
                    String clean = sanitizePanelName(pendingPanelName);
                    if (clean.length() == 0) {
                        if (wifiPrefs.isKey("name")) wifiPrefs.remove("name");
                    } else {
                        wifiPrefs.putString("name", clean);
                    }
                    savedPanelName = clean;
                    activeHostname = buildHostnameFromName(savedPanelName);
                }
                wifiPrefs.end();

                savedSsid = pendingSsid;
                savedPass = pendingPass;
                hostnameConflictFlag = false;
                verifyState = VERIFY_OK;
                verifyHostname = activeHostname + ".local";
                verifyIp = WiFi.localIP().toString();
                verifyMessage = "Verified and saved!";
                rebootScheduled = true;
                rebootAtMs = millis() + 2800; // Give polling browser time to read VERIFY_OK
                Serial.printf("[WiFi] Setup verify passed! Saved '%s' -> http://%s. Rebooting...\n",
                              savedSsid.c_str(), verifyHostname.c_str());
            }
        } else if (millis() - verifyStartMs >= VERIFY_TIMEOUT_MS) {
            verifyState = VERIFY_WIFI_FAILED;
            verifyMessage = "Could not connect to '" + pendingSsid + "'. Check the Wi-Fi password and try again.";
            WiFi.disconnect(false); // Keep Setup AP online so user can fix credentials
            Serial.printf("[WiFi] Setup verify failed: %s\n", verifyMessage.c_str());
        }
        return;
    }

    // While waiting for post-verify reboot, keep Setup AP open so browser finishes polling
    if (verifyState == VERIFY_OK) {
        return;
    }

    bool connectedNow = (WiFi.status() == WL_CONNECTED);

    if (connectedNow && !wasConnected) {
        wasConnected = true;
        applyLowLatencyWifi();
        Serial.println("\n[WiFi] Connected!");
        Serial.printf("[WiFi] IP Address: %s (RSSI: %d dBm)\n",
                      WiFi.localIP().toString().c_str(), WiFi.RSSI());
        if (inSetupMode) {
            stopSetupAP();
            applyLowLatencyWifi();
        }
        startMdns(true);
        TimeManager::syncAsync();
    } else if (!connectedNow && wasConnected) {
        wasConnected = false;
        Serial.println("\n[WiFi] Connection lost!");
    }

    // Periodically retry saved credentials only if no phone/client is currently using Setup AP
    if (!connectedNow && savedSsid.length() > 0 && (!inSetupMode || WiFi.softAPgetStationNum() == 0)) {
        unsigned long now = millis();
        if (now - lastReconnectAttemptMs >= RECONNECT_INTERVAL_MS) {
            lastReconnectAttemptMs = now;
            static uint8_t reconnectFailures = 0;
            reconnectFailures++;
            // Stay on the known-good RF profile for the first 2 retries, then cycle profiles & re-scan APs
            int nextProfile = (reconnectFailures <= 2)
                                  ? activeRfProfileIdx
                                  : ((activeRfProfileIdx + 1) % NUM_RF_PROFILES);
            if (!inSetupMode && (reconnectFailures % 2 == 1)) {
                scanBestApForSsid(savedSsid);
            }
            Serial.printf("[WiFi] Attempting to reconnect to '%s' [%s]...\n",
                          savedSsid.c_str(), RF_PROFILES[nextProfile].label);
            WiFi.disconnect(false);
            delay(80);
            startConnectWithProfile(savedSsid, savedPass, nextProfile);
        }
    }
}

bool isSetupMode() {
    return inSetupMode;
}

bool isConnected() {
    return (WiFi.status() == WL_CONNECTED);
}

String getDeviceId() {
    return deviceIdUpper;
}

String getSetupApSsid() {
    return setupApSsid;
}

String getPanelName() {
    return savedPanelName;
}

String getHostname() {
    return activeHostname;
}

String getDefaultHostname() {
    return defaultHostname;
}

String previewHostname(const String& rawName) {
    return buildHostnameFromName(sanitizePanelName(rawName));
}

bool hasHostnameConflict() {
    return hostnameConflictFlag;
}

bool setPanelName(const String& name, String& outError, bool checkConflict) {
    String clean = sanitizePanelName(name);
    String candidate = buildHostnameFromName(clean);

    if (checkConflict && WiFi.status() == WL_CONNECTED &&
        candidate != activeHostname && candidate != defaultHostname) {
        if (isHostnameInUse(candidate)) {
            outError = "http://" + candidate + ".local is already in use on your network. Please choose a different Panel Name.";
            return false;
        }
    }

    wifiPrefs.begin("wifi-cfg", false);
    if (clean.length() == 0) {
        if (wifiPrefs.isKey("name")) {
            wifiPrefs.remove("name");
        }
    } else {
        wifiPrefs.putString("name", clean);
    }
    wifiPrefs.end();

    savedPanelName = clean;
    activeHostname = candidate;
    hostnameConflictFlag = false;
    WiFi.setHostname(activeHostname.c_str());
    Serial.printf("[WiFi] Panel name updated to '%s' -> http://%s.local\n",
                  savedPanelName.c_str(), activeHostname.c_str());
    startMdns(false);
    outError = "";
    return true;
}

String getConfiguredSsid() {
    if (WiFi.status() == WL_CONNECTED) {
        return WiFi.SSID();
    }
    return savedSsid;
}

void startSetupVerifyAndSave(const String& ssid, const String& password, bool updateName, const String& panelName) {
    pendingSsid = ssid;
    pendingPass = password;
    pendingUpdateName = updateName;
    pendingPanelName = sanitizePanelName(panelName);
    pendingCandidateHost = updateName ? buildHostnameFromName(pendingPanelName) : activeHostname;
    verifyHostname = pendingCandidateHost + ".local";
    verifyIp = "";
    verifyMessage = "Connecting to " + pendingSsid + " to verify Wi-Fi & panel name...";
    verifyStartMs = millis();
    verifyState = VERIFY_CHECKING;

    Serial.printf("[WiFi] Starting Setup AP verify for SSID '%s', candidate '%s.local'...\n",
                  pendingSsid.c_str(), pendingCandidateHost.c_str());
    WiFi.disconnect(false);
    WiFi.begin(pendingSsid.c_str(), pendingPass.c_str());
    applyBoardWifiPower();
}

SetupVerifyState getVerifyState() {
    return verifyState;
}

String getVerifyMessage() {
    return verifyMessage;
}

String getVerifyHostname() {
    return verifyHostname;
}

String getVerifyIp() {
    return verifyIp;
}

void saveCredentialsAndReboot(const String& ssid, const String& password, bool updateName, const String& panelName) {
    wifiPrefs.begin("wifi-cfg", false);
    wifiPrefs.putString("ssid", ssid);
    wifiPrefs.putString("pass", password);
    if (updateName) {
        String clean = sanitizePanelName(panelName);
        if (clean.length() == 0) {
            if (wifiPrefs.isKey("name")) {
                wifiPrefs.remove("name");
            }
        } else {
            wifiPrefs.putString("name", clean);
        }
        savedPanelName = clean;
        activeHostname = buildHostnameFromName(savedPanelName);
    }
    wifiPrefs.end();

    savedSsid = ssid;
    savedPass = password;
    hostnameConflictFlag = false;
    Serial.printf("[WiFi] Saved new credentials for SSID '%s' (hostname: %s.local). Scheduling reboot...\n",
                  ssid.c_str(), activeHostname.c_str());

    rebootScheduled = true;
    rebootAtMs = millis() + 1200;
}

void resetCredentialsAndReboot() {
    wifiPrefs.begin("wifi-cfg", false);
    wifiPrefs.remove("ssid");
    wifiPrefs.remove("pass");
    wifiPrefs.end();

    savedSsid = "";
    savedPass = "";
    Serial.printf("[WiFi] Cleared Wi-Fi credentials. Scheduling reboot into Setup AP '%s'...\n",
                  setupApSsid.c_str());

    rebootScheduled = true;
    rebootAtMs = millis() + 800;
}

} // namespace WiFiManager
