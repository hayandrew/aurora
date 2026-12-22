#include "web_manager.h"
#include "web_ui_gz.h"
#include "project_config.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "wifi_manager.h"
#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoJson.h>
#include <lwip/sockets.h>
#include <errno.h>

namespace WebManager {

static bool systemOn = true;
static WebServer server(80);
static const char UI_ETAG[] = "\"" __DATE__ " " __TIME__ "\"";

static inline void configureFastClient() {
    WiFiClient client = server.client();
    client.setNoDelay(true);
    client.setTimeout(1); // Fail fast on dead sockets so loop() / LEDManager::update() never stalls
    server.sendHeader("Access-Control-Allow-Origin", "*");
}

static void sendStaticAsset(const uint8_t* data,
                            size_t len,
                            const char* contentType,
                            bool gzipped,
                            const char* etagTag = nullptr,
                            const char* cacheControl = "no-cache") {
    WiFiClient client = server.client();
    client.setNoDelay(true);
    client.setTimeout(1);

    if (etagTag != nullptr && server.hasHeader("If-None-Match") && server.header("If-None-Match") == etagTag) {
        server.sendHeader("ETag", etagTag);
        server.sendHeader("Cache-Control", cacheControl);
        server.send(304, contentType, "");
        return;
    }

    if (gzipped) {
        server.sendHeader("Content-Encoding", "gzip");
    }
    server.sendHeader("Cache-Control", cacheControl);
    if (etagTag != nullptr) {
        server.sendHeader("ETag", etagTag);
    }
    server.setContentLength(len);
    server.send(200, contentType, "");

    int fd = client.fd();
    if (fd < 0) return;

    constexpr size_t CHUNK_SIZE = 1436; // Match 1 full TCP MSS to minimize Wi-Fi airtime & packet count
    size_t offset = 0;
    uint8_t burstCount = 0;
    unsigned long lastProgressMs = millis();
    unsigned long lastLedMs = millis();

    while (offset < len && client.connected()) {
        size_t chunk = len - offset;
        if (chunk > CHUNK_SIZE) chunk = CHUNK_SIZE;
        int sent = lwip_send(fd, data + offset, chunk, MSG_DONTWAIT);
        if (sent > 0) {
            offset += (size_t)sent;
            lastProgressMs = millis();
            burstCount++;
            // Yield periodically (every 4 segments) so Wi-Fi/lwIP/IDLE stay fed on single-core C3
            if (burstCount >= 4) {
                burstCount = 0;
                if (systemOn && (millis() - lastLedMs >= 50)) {
                    lastLedMs = millis();
                    LEDManager::update();
                }
                vTaskDelay(1);
            }
        } else if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOMEM)) {
            burstCount = 0;
            if (millis() - lastProgressMs > 6000) {
                Serial.printf("[WebManager] Non-blocking send timed out at %u/%u bytes\n",
                              (unsigned)offset, (unsigned)len);
                break;
            }
            // Keep LED animations alive (~20 FPS) while waiting for Wi-Fi TCP ACKs
            if (systemOn && (millis() - lastLedMs >= 50)) {
                lastLedMs = millis();
                LEDManager::update();
            }
            vTaskDelay(1);
        } else {
            break;
        }
    }
}

static void sendGzippedHtml(const uint8_t* data, size_t len, const char* etagTag = nullptr) {
    sendStaticAsset(data, len, "text/html; charset=utf-8", true, etagTag, "no-cache");
}

static inline int parseHexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static inline int parseHexByte(const char* p) {
    int hi = parseHexNibble(p[0]);
    int lo = parseHexNibble(p[1]);
    if (hi < 0 || lo < 0) return -1;
    return (hi << 4) | lo;
}

void init() {
    Serial.println("[WebManager] Initializing WebServer on port 80...");

    // Collect If-None-Match header for ETag caching of gzipped Web UI pages
    const char* headerKeys[] = { "If-None-Match" };
    server.collectHeaders(headerKeys, 1);

    // 1. Serve gzipped Web UI (Wi-Fi setup portal in AP mode, LED dashboard in STA mode)
    server.on("/", HTTP_GET, []() {
        if (WiFiManager::isSetupMode()) {
            sendGzippedHtml(WIFI_SETUP_HTML_GZ, WIFI_SETUP_HTML_GZ_LEN);
        } else {
            sendGzippedHtml(INDEX_HTML_GZ, INDEX_HTML_GZ_LEN, UI_ETAG);
        }
    });

    server.on("/controls", HTTP_GET, []() {
        sendGzippedHtml(INDEX_HTML_GZ, INDEX_HTML_GZ_LEN, UI_ETAG);
    });

    server.on("/wifi", HTTP_GET, []() {
        sendGzippedHtml(WIFI_SETUP_HTML_GZ, WIFI_SETUP_HTML_GZ_LEN);
    });

    // Favicon, iOS/Android home-screen icons, and standalone web app manifest
    server.on("/favicon.svg", HTTP_GET, []() {
        sendStaticAsset(FAVICON_SVG, FAVICON_SVG_LEN, "image/svg+xml", false, UI_ETAG, "public, max-age=86400");
    });

    server.on("/favicon.ico", HTTP_GET, []() {
        sendStaticAsset(FAVICON_ICO, FAVICON_ICO_LEN, "image/x-icon", false, UI_ETAG, "public, max-age=86400");
    });

    server.on("/icon-192.png", HTTP_GET, []() {
        sendStaticAsset(ICON_192_PNG, ICON_192_PNG_LEN, "image/png", false, UI_ETAG, "public, max-age=86400");
    });

    server.on("/apple-touch-icon.png", HTTP_GET, []() {
        sendStaticAsset(ICON_192_PNG, ICON_192_PNG_LEN, "image/png", false, UI_ETAG, "public, max-age=86400");
    });

    server.on("/apple-touch-icon-precomposed.png", HTTP_GET, []() {
        sendStaticAsset(ICON_192_PNG, ICON_192_PNG_LEN, "image/png", false, UI_ETAG, "public, max-age=86400");
    });

    server.on("/manifest.webmanifest", HTTP_GET, []() {
        sendStaticAsset(MANIFEST_WEBMANIFEST, MANIFEST_WEBMANIFEST_LEN, "application/manifest+json; charset=utf-8", false, UI_ETAG, "no-cache");
    });

    // Non-blocking Wi-Fi scan API for setup portal (deduplicated by SSID, strongest signal kept)
    // Returns 202 {"scanning":true} while an async channel sweep is in flight, then 200 {"networks":[...]}.
    server.on("/api/wifi/scan", HTTP_GET, []() {
        configureFastClient();
        int16_t status = WiFi.scanComplete();
        if (status == WIFI_SCAN_RUNNING) {
            server.send(202, "application/json", "{\"scanning\":true}");
            return;
        }
        if (status == WIFI_SCAN_FAILED || status < 0) {
            int16_t startRes = WiFi.scanNetworks(true, false, false, 150);
            if (startRes == WIFI_SCAN_RUNNING) {
                server.send(202, "application/json", "{\"scanning\":true}");
                return;
            }
            status = startRes;
        }

        int n = (status >= 0) ? (int)status : 0;
        DynamicJsonDocument doc(4096);
        JsonArray networks = doc.createNestedArray("networks");

        if (n > 0) {
            struct NetEntry { String ssid; int32_t rssi; bool open; };
            NetEntry entries[20];
            int count = 0;

            for (int i = 0; i < n; i++) {
                String ssid = WiFi.SSID(i);
                if (ssid.length() == 0) continue;
                int32_t rssi = WiFi.RSSI(i);
                bool open = (WiFi.encryptionType(i) == WIFI_AUTH_OPEN);

                int existing = -1;
                for (int j = 0; j < count; j++) {
                    if (entries[j].ssid == ssid) { existing = j; break; }
                }
                if (existing >= 0) {
                    if (rssi > entries[existing].rssi) {
                        entries[existing].rssi = rssi;
                        entries[existing].open = open;
                    }
                } else if (count < 20) {
                    entries[count++] = { ssid, rssi, open };
                }
            }

            // Sort strongest RSSI first
            for (int i = 0; i < count - 1; i++) {
                for (int j = i + 1; j < count; j++) {
                    if (entries[j].rssi > entries[i].rssi) {
                        NetEntry tmp = entries[i];
                        entries[i] = entries[j];
                        entries[j] = tmp;
                    }
                }
            }

            int limit = (count < 15) ? count : 15;
            for (int i = 0; i < limit; i++) {
                JsonObject obj = networks.createNestedObject();
                obj["ssid"] = entries[i].ssid;
                obj["rssi"] = entries[i].rssi;
                obj["open"] = entries[i].open;
            }
        }
        WiFi.scanDelete();

        String response;
        serializeJson(doc, response);
        server.send(200, "application/json", response);
    });

    server.on("/api/wifi/info", HTTP_GET, []() {
        configureFastClient();
        StaticJsonDocument<512> doc;
        doc["deviceId"] = WiFiManager::getDeviceId();
        doc["apSsid"] = WiFiManager::getSetupApSsid();
        doc["panelName"] = WiFiManager::getPanelName();
        doc["hostname"] = WiFiManager::getHostname() + ".local";
        doc["defaultHostname"] = WiFiManager::getDefaultHostname() + ".local";
        doc["ssid"] = WiFiManager::getConfiguredSsid();
        doc["setupMode"] = WiFiManager::isSetupMode();

        String response;
        serializeJson(doc, response);
        server.send(200, "application/json", response);
    });

    server.on("/api/wifi/name", HTTP_POST, []() {
        configureFastClient();
        String body = server.arg("plain");
        StaticJsonDocument<256> doc;
        if (deserializeJson(doc, body)) {
            server.send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
            return;
        }
        String panelName = doc["panelName"] | "";
        String errMsg;
        if (!WiFiManager::setPanelName(panelName, errMsg, true)) {
            StaticJsonDocument<320> errDoc;
            errDoc["error"] = errMsg;
            errDoc["conflict"] = true;
            errDoc["hostname"] = WiFiManager::previewHostname(panelName) + ".local";
            String response;
            serializeJson(errDoc, response);
            server.send(409, "application/json", response);
            return;
        }

        StaticJsonDocument<256> respDoc;
        respDoc["status"] = "ok";
        respDoc["panelName"] = WiFiManager::getPanelName();
        respDoc["hostname"] = WiFiManager::getHostname() + ".local";
        String response;
        serializeJson(respDoc, response);
        server.send(200, "application/json", response);
    });

    // Lightweight CORS-enabled readiness ping so setup page & mobile app can identify panels on LAN
    server.on("/api/ping", HTTP_GET, []() {
        configureFastClient();
        server.sendHeader("Cache-Control", "no-store");
        StaticJsonDocument<320> doc;
        doc["ok"] = true;
        doc["setupMode"] = WiFiManager::isSetupMode();
        doc["deviceId"] = WiFiManager::getDeviceId();
        doc["panelName"] = WiFiManager::getPanelName();
        doc["chip"] = BOARD_CHIP_NAME;
        doc["hostname"] = WiFiManager::getHostname() + ".local";
        doc["ip"] = WiFiManager::isConnected() ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
        String response;
        serializeJson(doc, response);
        server.send(200, "application/json", response);
    });

    server.on("/api/wifi/save-status", HTTP_GET, []() {
        configureFastClient();
        StaticJsonDocument<384> doc;
        SetupVerifyState st = WiFiManager::getVerifyState();
        switch (st) {
            case VERIFY_CHECKING:    doc["status"] = "verifying"; break;
            case VERIFY_OK:          doc["status"] = "ok"; break;
            case VERIFY_CONFLICT:    doc["status"] = "conflict"; break;
            case VERIFY_WIFI_FAILED: doc["status"] = "wifi_failed"; break;
            default:                 doc["status"] = "idle"; break;
        }
        doc["message"] = WiFiManager::getVerifyMessage();
        doc["hostname"] = WiFiManager::getVerifyHostname();
        doc["ip"] = WiFiManager::getVerifyIp();
        doc["deviceId"] = WiFiManager::getDeviceId();
        doc["panelName"] = WiFiManager::getPanelName();
        String response;
        serializeJson(doc, response);
        server.send(200, "application/json", response);
    });

    server.on("/api/wifi/save", HTTP_POST, []() {
        configureFastClient();
        String body = server.arg("plain");
        StaticJsonDocument<512> doc;
        if (deserializeJson(doc, body)) {
            server.send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
            return;
        }
        String ssid = doc["ssid"] | "";
        String pass = doc["password"] | "";
        bool hasName = doc.containsKey("panelName");
        String panelName = doc["panelName"] | "";
        ssid.trim();
        if (ssid.length() == 0 || ssid.length() > 32) {
            server.send(400, "application/json", "{\"error\":\"Invalid SSID\"}");
            return;
        }

        // In Setup AP mode, asynchronously connect STA to verify Wi-Fi credentials
        // and check mDNS for hostname collisions before saving/rebooting.
        if (WiFiManager::isSetupMode()) {
            WiFiManager::startSetupVerifyAndSave(ssid, pass, hasName, panelName);
            StaticJsonDocument<256> respDoc;
            respDoc["status"] = "verifying";
            respDoc["hostname"] = WiFiManager::getVerifyHostname();
            String response;
            serializeJson(respDoc, response);
            server.send(202, "application/json", response);
            return;
        }

        // Already on home Wi-Fi STA: check mDNS conflict immediately if keeping the same network
        if (hasName && WiFiManager::isConnected() && ssid == WiFiManager::getConfiguredSsid()) {
            String candidate = WiFiManager::previewHostname(panelName);
            if (candidate != WiFiManager::getHostname() &&
                candidate != WiFiManager::getDefaultHostname() &&
                WiFiManager::isHostnameInUse(candidate)) {
                StaticJsonDocument<320> errDoc;
                errDoc["error"] = "http://" + candidate + ".local is already in use on your network. Please choose a different Panel Name.";
                errDoc["conflict"] = true;
                errDoc["hostname"] = candidate + ".local";
                String response;
                serializeJson(errDoc, response);
                server.send(409, "application/json", response);
                return;
            }
        }

        WiFiManager::saveCredentialsAndReboot(ssid, pass, hasName, panelName);
        StaticJsonDocument<256> respDoc;
        respDoc["status"] = "ok";
        respDoc["hostname"] = WiFiManager::getHostname() + ".local";
        respDoc["ip"] = WiFiManager::isConnected() ? WiFi.localIP().toString() : "";
        respDoc["deviceId"] = WiFiManager::getDeviceId();
        respDoc["panelName"] = WiFiManager::getPanelName();
        String response;
        serializeJson(respDoc, response);
        server.send(200, "application/json", response);
    });

    server.on("/api/wifi/reset", HTTP_POST, []() {
        configureFastClient();
        StaticJsonDocument<192> respDoc;
        respDoc["status"] = "ok";
        respDoc["ap"] = WiFiManager::getSetupApSsid();
        String response;
        serializeJson(respDoc, response);
        server.send(200, "application/json", response);
        WiFiManager::resetCredentialsAndReboot();
    });

    // 2. Serve status JSON API (static buffers avoid polling heap fragmentation)
    server.on("/api/status", HTTP_GET, []() {
        configureFastClient();
        static StaticJsonDocument<6144> doc;
        static char jsonBuf[3584];
        doc.clear();

        IPAddress ipAddr = WiFiManager::isSetupMode() ? WiFi.softAPIP() : WiFi.localIP();
        char ipBuf[16];
        snprintf(ipBuf, sizeof(ipBuf), "%u.%u.%u.%u", ipAddr[0], ipAddr[1], ipAddr[2], ipAddr[3]);

        char hostBuf[48];
        char defHostBuf[48];
        snprintf(hostBuf, sizeof(hostBuf), "%s.local", WiFiManager::getHostname().c_str());
        snprintf(defHostBuf, sizeof(defHostBuf), "%s.local", WiFiManager::getDefaultHostname().c_str());

        SourceMode activeSource = LEDManager::getSource();
        bool animatedMode = LEDManager::isAnimatedMode();
        bool drawingMode = LEDManager::isDrawingMode();
        bool countdownMode = LEDManager::isCountdownMode();
        VisualizerMode activeMode = LEDManager::getActiveMode();

        doc["source"] = LEDManager::getSourceName(activeSource);
        doc["animatedMode"] = animatedMode;
        doc["drawingMode"] = drawingMode;
        doc["countdownMode"] = countdownMode;
        doc["countdownState"] = LEDManager::getCountdownStateName();
        doc["countdownRemainingMs"] = LEDManager::getCountdownRemainingMs();
        doc["countdownDurationMs"] = LEDManager::getCountdownDurationMs();
        doc["countdownUseHue"] = LEDManager::getCountdownUseHue();
        doc["countdownHue"] = LEDManager::getCountdownHue();
        doc["countdownStyle"] = LEDManager::getCountdownStyleName();
        doc["isClock"] = LEDManager::isClockMode(activeMode);
        doc["mode"] = (int)activeMode;
        doc["modeName"] = LEDManager::getModeName(activeMode);
        doc["brightness"] = LEDManager::getBrightness();
        doc["gain"] = AudioProcessor::getGain();
        doc["autoCycle"] = LEDManager::getAutoCycle();
        doc["autoCycleFavorites"] = LEDManager::getAutoCycleFavorites();
        doc["clock24Hour"] = LEDManager::isClock24Hour();
        doc["tzId"] = LEDManager::getTimezoneId();
        doc["tzPosix"] = LEDManager::getTimezonePosix();
        doc["sleepEnabled"] = LEDManager::isSleepScheduleEnabled();
        doc["sleepOffMin"] = LEDManager::getSleepOffMinutes();
        doc["sleepOnMin"] = LEDManager::getSleepOnMinutes();
        doc["on"] = systemOn;
        doc["volume"] = animatedMode ? 0.0f : AudioProcessor::getVolumeEnvelope();
        doc["chip"] = BOARD_CHIP_NAME;
        doc["setupMode"] = WiFiManager::isSetupMode();
        doc["deviceId"] = WiFiManager::getDeviceId();
        doc["apSsid"] = WiFiManager::getSetupApSsid();
        doc["panelName"] = WiFiManager::getPanelName();
        doc["ssid"] = WiFiManager::getConfiguredSsid();
        doc["hostname"] = hostBuf;
        doc["defaultHostname"] = defHostBuf;
        doc["hostnameConflict"] = WiFiManager::hasHostnameConflict();
        doc["ip"] = ipBuf;
        doc["drawingSlot"] = LEDManager::getActiveDrawingSlot();
        doc["drawingMask"] = LEDManager::getPopulatedDrawingSlotsMask();
        doc["drawingAutoCycle"] = LEDManager::getDrawingAutoCycle();
        doc["drawingCycleSec"] = LEDManager::getDrawingCycleSeconds();

        uint32_t configRev = LEDManager::getConfigRevision();
        doc["configRev"] = configRev;

        bool includeModes = server.hasArg("full");
        bool includeConfigArrays = includeModes || !server.hasArg("rev") ||
                                   ((uint32_t)server.arg("rev").toInt() != configRev);
        if (includeModes) {
            JsonArray modes = doc.createNestedArray("modes");
            JsonArray clockModes = doc.createNestedArray("clockModes");
            for (int i = 0; i < MODE_COUNT; i++) {
                modes.add(LEDManager::getModeName((VisualizerMode)i));
                if (LEDManager::isClockMode((VisualizerMode)i)) {
                    clockModes.add(i);
                }
            }
        }

        if (includeConfigArrays) {
            JsonArray vizOrderArr = doc.createNestedArray("vizOrder");
            uint8_t orderBuf[MODE_COUNT];
            uint8_t orderCount = LEDManager::getVisualizerOrder(orderBuf, MODE_COUNT);
            for (uint8_t i = 0; i < orderCount; i++) {
                vizOrderArr.add(orderBuf[i]);
            }

            JsonArray modeColors = doc.createNestedArray("modeColors");
            for (int i = 0; i < MODE_COUNT; i++) {
                JsonObject mc = modeColors.createNestedObject();
                mc["useHue"] = LEDManager::getModeUseHue((VisualizerMode)i);
                mc["hue"] = LEDManager::getModeHue((VisualizerMode)i);
            }
        }

        serializeJson(doc, jsonBuf, sizeof(jsonBuf));
        server.send(200, "application/json", jsonBuf);
    });

    // 3. Handle status updates API
    server.on("/api/settings", HTTP_POST, []() {
        configureFastClient();
        String body = server.arg("plain");
        StaticJsonDocument<1024> doc;
        DeserializationError error = deserializeJson(doc, body);

        if (error) {
            server.send(400, "text/plain", "Invalid JSON");
            return;
        }

        if (doc.containsKey("on")) {
            bool onVal = doc["on"];
            setOn(onVal);
        }
        // Keep animatedMode ("Mute Mic") and drawingMode completely independent
        if (doc.containsKey("animatedMode")) {
            LEDManager::setAnimatedMode(doc["animatedMode"].as<bool>());
        }
        if (doc.containsKey("drawingMode")) {
            LEDManager::setDrawingMode(doc["drawingMode"].as<bool>());
        } else if (doc.containsKey("source")) {
            String srcStr = doc["source"];
            if (srcStr == "Sound") {
                LEDManager::setDrawingMode(false);
                LEDManager::setAnimatedMode(false);
            } else if (srcStr == "Animated") {
                LEDManager::setDrawingMode(false);
                LEDManager::setAnimatedMode(true);
            } else if (srcStr == "Drawings" || srcStr == "Drawing") {
                LEDManager::setDrawingMode(true);
            }
        }
        if (doc.containsKey("countdownMode")) {
            LEDManager::setCountdownMode(doc["countdownMode"].as<bool>());
        }
        if (doc["resetUseHue"] | false) {
            LEDManager::resetAllModeUseHue(true);
        }
        if (doc.containsKey("mode")) {
            int m = doc["mode"];
            if (m >= 0 && m < MODE_COUNT) {
                if (!doc.containsKey("drawingMode") && LEDManager::isDrawingMode()) {
                    LEDManager::setDrawingMode(false);
                }
                if (!doc.containsKey("countdownMode") && LEDManager::isCountdownMode()) {
                    LEDManager::setCountdownMode(false);
                }
                LEDManager::setMode((VisualizerMode)m);
            }
        }
        if (doc.containsKey("brightness")) {
            int b = doc["brightness"];
            if (b >= 0 && b <= 255) {
                LEDManager::setBrightness(b);
            }
        }
        if (doc.containsKey("gain")) {
            float g = doc["gain"];
            if (g >= AUDIO_GAIN_MIN - 0.001f && g <= AUDIO_GAIN_MAX + 0.001f) {
                AudioProcessor::setGain(g);
            }
        }
        if (doc.containsKey("favoriteModes") && doc["favoriteModes"].is<JsonArray>()) {
            JsonArray arr = doc["favoriteModes"].as<JsonArray>();
            uint8_t favBuf[MODE_COUNT];
            uint8_t favCount = 0;
            for (JsonVariant v : arr) {
                if (favCount >= MODE_COUNT) break;
                int idx = v.as<int>();
                if (idx >= 0 && idx < MODE_COUNT) {
                    favBuf[favCount++] = (uint8_t)idx;
                }
            }
            LEDManager::setFavoriteModes(favBuf, favCount);
        }
        if (doc.containsKey("autoCycleFavorites")) {
            bool acf = doc["autoCycleFavorites"];
            LEDManager::setAutoCycleFavorites(acf);
        }
        if (doc.containsKey("autoCycle")) {
            bool ac = doc["autoCycle"];
            LEDManager::setAutoCycle(ac);
        }
        if (doc.containsKey("clock24Hour")) {
            bool is24h = doc["clock24Hour"].as<bool>();
            LEDManager::setClock24Hour(is24h, true);
        }
        if (doc["tzId"].is<const char*>() && doc["tzPosix"].is<const char*>()) {
            String tzId = doc["tzId"].as<const char*>();
            String tzPosix = doc["tzPosix"].as<const char*>();
            tzId.trim();
            tzPosix.trim();
            if (tzId.length() > 0 && tzId.length() <= 64 &&
                tzPosix.length() > 0 && tzPosix.length() <= 64) {
                LEDManager::setTimezone(tzId, tzPosix, true);
            }
        }
        if (doc.containsKey("sleepEnabled") || doc.containsKey("sleepOffMin") || doc.containsKey("sleepOnMin")) {
            bool en = doc.containsKey("sleepEnabled") ? doc["sleepEnabled"].as<bool>() : LEDManager::isSleepScheduleEnabled();
            int offMin = doc.containsKey("sleepOffMin") ? doc["sleepOffMin"].as<int>() : (int)LEDManager::getSleepOffMinutes();
            int onMin = doc.containsKey("sleepOnMin") ? doc["sleepOnMin"].as<int>() : (int)LEDManager::getSleepOnMinutes();
            if (offMin < 0) offMin = 0;
            if (offMin > 1439) offMin = 1439;
            if (onMin < 0) onMin = 0;
            if (onMin > 1439) onMin = 1439;
            LEDManager::setSleepSchedule(en, (uint16_t)offMin, (uint16_t)onMin, true);
        }
        if (doc["resetVizOrder"] | false) {
            LEDManager::resetVisualizerOrder(true);
        } else if (doc["vizOrder"].is<JsonArray>()) {
            JsonArray arr = doc["vizOrder"].as<JsonArray>();
            uint8_t orderBuf[MODE_COUNT];
            uint8_t count = 0;
            for (JsonVariant v : arr) {
                if (count >= MODE_COUNT) break;
                int idx = v.as<int>();
                if (idx >= 0 && idx < MODE_COUNT) {
                    orderBuf[count++] = (uint8_t)idx;
                }
            }
            if (count > 0) {
                LEDManager::setVisualizerOrder(orderBuf, count, true);
            }
        }
        if (doc.containsKey("drawingCycleSec")) {
            int sec = doc["drawingCycleSec"];
            if (sec < DRAWING_CYCLE_MIN_SEC) sec = DRAWING_CYCLE_MIN_SEC;
            if (sec > DRAWING_CYCLE_MAX_SEC) sec = DRAWING_CYCLE_MAX_SEC;
            LEDManager::setDrawingCycleSeconds((uint8_t)sec);
        }
        if (doc.containsKey("drawingAutoCycle")) {
            bool dac = doc["drawingAutoCycle"];
            LEDManager::setDrawingAutoCycle(dac);
        }

        if (doc.containsKey("modeColor")) {
            JsonObject mc = doc["modeColor"];
            int m = mc["mode"] | -1;
            bool save = mc.containsKey("save") ? mc["save"].as<bool>() : true;
            if (m >= 0 && m < MODE_COUNT) {
                bool hasUseHue = mc.containsKey("useHue");
                bool hasHue = mc.containsKey("hue");
                if (hasUseHue && hasHue) {
                    int h = mc["hue"].as<int>();
                    if (h < 0) h = 0;
                    LEDManager::setModeUseHue((VisualizerMode)m, mc["useHue"].as<bool>(), false);
                    LEDManager::setModeHue((VisualizerMode)m, (uint16_t)(h % 360), save);
                } else if (hasUseHue) {
                    LEDManager::setModeUseHue((VisualizerMode)m, mc["useHue"].as<bool>(), save);
                } else if (hasHue) {
                    int h = mc["hue"].as<int>();
                    if (h < 0) h = 0;
                    LEDManager::setModeHue((VisualizerMode)m, (uint16_t)(h % 360), save);
                }
            }
        }

        server.send(200, "application/json", "{\"status\":\"success\"}");
    });

    // -- Drawing 16x16 Canvas API (8 saved slots, compact sparse hex: 8 chars/lit pixel = iirrggbb) --
    server.on("/api/drawing", HTTP_GET, []() {
        configureFastClient();
        static char respBuf[NUM_LEDS * 8 + 80];
        static const char HEX_DIGITS[] = "0123456789abcdef";
        uint8_t slot = LEDManager::getActiveDrawingSlot();
        if (server.hasArg("slot")) {
            int reqSlot = server.arg("slot").toInt();
            if (reqSlot >= 0 && reqSlot < DRAWING_SLOT_COUNT) {
                slot = (uint8_t)reqSlot;
            }
        }
        size_t bufLen = 0;
        const uint8_t* raw = LEDManager::getDrawingBuffer(bufLen, slot);

        int headLen = snprintf(
            respBuf,
            sizeof(respBuf),
            "{\"slot\":%u,\"sparse\":true,\"width\":%u,\"height\":%u,\"p\":\"",
            (unsigned int)slot,
            (unsigned int)MATRIX_WIDTH,
            (unsigned int)MATRIX_HEIGHT
        );
        char* p = respBuf + headLen;
        size_t pixelCount = bufLen / 3;
        if (pixelCount > NUM_LEDS) pixelCount = NUM_LEDS;
        for (size_t idx = 0; idx < pixelCount; idx++) {
            size_t off = idx * 3;
            uint8_t r = raw[off];
            uint8_t g = raw[off + 1];
            uint8_t b = raw[off + 2];
            if ((r | g | b) == 0) continue;
            uint8_t iByte = (uint8_t)idx;
            *p++ = HEX_DIGITS[iByte >> 4];
            *p++ = HEX_DIGITS[iByte & 0x0F];
            *p++ = HEX_DIGITS[r >> 4];
            *p++ = HEX_DIGITS[r & 0x0F];
            *p++ = HEX_DIGITS[g >> 4];
            *p++ = HEX_DIGITS[g & 0x0F];
            *p++ = HEX_DIGITS[b >> 4];
            *p++ = HEX_DIGITS[b & 0x0F];
        }
        memcpy(p, "\"}", 3); // includes null terminator
        server.send(200, "application/json", respBuf);
    });

    server.on("/api/drawing/load", HTTP_POST, []() {
        configureFastClient();
        static StaticJsonDocument<3072> doc;
        static uint8_t tmpBuf[NUM_LEDS * 3];
        doc.clear();

        String body = server.arg("plain");
        if (deserializeJson(doc, body)) {
            server.send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
            return;
        }

        int slot = doc.containsKey("slot") ? doc["slot"].as<int>() : (int)LEDManager::getActiveDrawingSlot();
        if (slot < 0 || slot >= DRAWING_SLOT_COUNT) {
            server.send(400, "application/json", "{\"error\":\"Invalid slot\"}");
            return;
        }

        bool save = doc.containsKey("save") ? doc["save"].as<bool>() : true;
        bool activate = doc["activate"] | false;
        memset(tmpBuf, 0, sizeof(tmpBuf));
        size_t litCount = 0;

        if (doc["p"].is<const char*>()) {
            // Compact sparse hex: 8 chars per non-black pixel (iirrggbb)
            const char* hex = doc["p"];
            size_t len = strlen(hex);
            for (size_t off = 0; off + 8 <= len; off += 8) {
                int idx = parseHexByte(hex + off);
                int r   = parseHexByte(hex + off + 2);
                int g   = parseHexByte(hex + off + 4);
                int b   = parseHexByte(hex + off + 6);
                if (idx >= 0 && idx < NUM_LEDS && r >= 0 && g >= 0 && b >= 0) {
                    size_t dst = (size_t)idx * 3;
                    tmpBuf[dst]     = (uint8_t)r;
                    tmpBuf[dst + 1] = (uint8_t)g;
                    tmpBuf[dst + 2] = (uint8_t)b;
                    if ((r | g | b) != 0) litCount++;
                }
            }
        } else if (doc["pixels"].is<const char*>()) {
            // Legacy dense hex fallback: 6 chars per pixel (rrggbb * 256)
            const char* hex = doc["pixels"];
            size_t len = strlen(hex);
            size_t count = len / 6;
            if (count > NUM_LEDS) count = NUM_LEDS;
            for (size_t idx = 0; idx < count; idx++) {
                int r = parseHexByte(hex + idx * 6);
                int g = parseHexByte(hex + idx * 6 + 2);
                int b = parseHexByte(hex + idx * 6 + 4);
                if (r >= 0 && g >= 0 && b >= 0) {
                    size_t dst = idx * 3;
                    tmpBuf[dst]     = (uint8_t)r;
                    tmpBuf[dst + 1] = (uint8_t)g;
                    tmpBuf[dst + 2] = (uint8_t)b;
                    if ((r | g | b) != 0) litCount++;
                }
            }
        } else {
            server.send(400, "application/json", "{\"error\":\"Missing p or pixels hex string\"}");
            return;
        }

        LEDManager::loadDrawingSlot((uint8_t)slot, tmpBuf, sizeof(tmpBuf), save);
        if (activate) {
            LEDManager::setActiveDrawingSlot((uint8_t)slot, save);
        }

        char resp[96];
        snprintf(resp, sizeof(resp), "{\"status\":\"ok\",\"slot\":%d,\"count\":%u}", slot, (unsigned int)litCount);
        server.send(200, "application/json", resp);
    });

    server.on("/api/drawing/slot", HTTP_POST, []() {
        configureFastClient();
        String body = server.arg("plain");
        StaticJsonDocument<128> doc;
        if (deserializeJson(doc, body)) {
            server.send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
            return;
        }
        int slot = doc["slot"] | -1;
        if (slot < 0 || slot >= DRAWING_SLOT_COUNT) {
            server.send(400, "application/json", "{\"error\":\"Invalid slot\"}");
            return;
        }
        LEDManager::setActiveDrawingSlot((uint8_t)slot, true);
        server.send(200, "application/json", "{\"status\":\"ok\"}");
    });

    server.on("/api/drawing/pixel", HTTP_POST, []() {
        configureFastClient();
        String body = server.arg("plain");
        DynamicJsonDocument doc(4096);
        if (deserializeJson(doc, body)) {
            server.send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
            return;
        }

        if (doc.containsKey("pixels")) {
            JsonArray arr = doc["pixels"].as<JsonArray>();
            for (JsonVariant v : arr) {
                JsonArray item = v.as<JsonArray>();
                if (item.size() >= 5) {
                    int x = item[0] | -1;
                    int y = item[1] | -1;
                    int r = item[2] | 0;
                    int g = item[3] | 0;
                    int b = item[4] | 0;
                    if (x >= 0 && x < MATRIX_WIDTH && y >= 0 && y < MATRIX_HEIGHT) {
                        LEDManager::setDrawingPixel(x, y, constrain(r, 0, 255), constrain(g, 0, 255), constrain(b, 0, 255));
                    }
                }
            }
        } else if (doc.containsKey("x") && doc.containsKey("y")) {
            int x = doc["x"] | -1;
            int y = doc["y"] | -1;
            int r = doc["r"] | 0;
            int g = doc["g"] | 0;
            int b = doc["b"] | 0;
            if (x >= 0 && x < MATRIX_WIDTH && y >= 0 && y < MATRIX_HEIGHT) {
                LEDManager::setDrawingPixel(x, y, constrain(r, 0, 255), constrain(g, 0, 255), constrain(b, 0, 255));
            }
        }

        if (doc["save"] | false) {
            LEDManager::saveDrawingCanvas();
        }
        server.send(200, "application/json", "{\"status\":\"ok\"}");
    });

    server.on("/api/drawing/save", HTTP_POST, []() {
        configureFastClient();
        LEDManager::saveDrawingCanvas();
        server.send(200, "application/json", "{\"status\":\"ok\"}");
    });

    server.on("/api/drawing/clear", HTTP_POST, []() {
        configureFastClient();
        LEDManager::clearDrawing(true);
        server.send(200, "application/json", "{\"status\":\"ok\"}");
    });

    server.on("/api/drawing/fill", HTTP_POST, []() {
        configureFastClient();
        String body = server.arg("plain");
        StaticJsonDocument<256> doc;
        if (deserializeJson(doc, body)) {
            server.send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
            return;
        }
        int r = constrain((int)(doc["r"] | 0), 0, 255);
        int g = constrain((int)(doc["g"] | 0), 0, 255);
        int b = constrain((int)(doc["b"] | 0), 0, 255);
        LEDManager::fillDrawing(r, g, b, true);
        server.send(200, "application/json", "{\"status\":\"ok\"}");
    });

    // -- Countdown Timer API --
    server.on("/api/countdown", HTTP_POST, []() {
        configureFastClient();
        String body = server.arg("plain");
        StaticJsonDocument<256> doc;
        if (deserializeJson(doc, body)) {
            server.send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
            return;
        }
        String action = doc["action"] | "";
        if (doc.containsKey("style")) {
            String st = doc["style"] | "digital";
            CountdownStyle parsedStyle = COUNTDOWN_STYLE_DIGITAL;
            if (st == "hourglass") parsedStyle = COUNTDOWN_STYLE_HOURGLASS;
            else if (st == "egg" || st == "duck") parsedStyle = COUNTDOWN_STYLE_EGG;
            LEDManager::setCountdownStyle(parsedStyle);
        }
        if (action == "enter") {
            LEDManager::setCountdownMode(true);
        } else if (action == "style") {
            LEDManager::setCountdownMode(true);
        } else if (action == "start") {
            bool resume = doc["resume"] | false;
            if (resume && LEDManager::getCountdownState() == COUNTDOWN_PAUSED &&
                LEDManager::getCountdownRemainingMs() > 0) {
                LEDManager::resumeCountdown();
            } else {
                int minutes = doc["minutes"] | 0;
                int seconds = doc["seconds"] | 0;
                if (minutes < 0) minutes = 0;
                if (minutes > 99) minutes = 99;
                if (seconds < 0) seconds = 0;
                if (seconds > 59) seconds = 59;
                uint32_t totalSec = (uint32_t)minutes * 60UL + (uint32_t)seconds;
                if (totalSec == 0) {
                    server.send(400, "application/json", "{\"error\":\"Duration must be greater than 0\"}");
                    return;
                }
                LEDManager::startCountdown(totalSec * 1000UL);
            }
        } else if (action == "pause") {
            LEDManager::pauseCountdown();
        } else if (action == "clear") {
            LEDManager::clearCountdown();
            LEDManager::setCountdownMode(true);
        } else if (action == "color") {
            bool save = doc.containsKey("save") ? doc["save"].as<bool>() : true;
            bool hasUseHue = doc.containsKey("useHue");
            bool hasHue = doc.containsKey("hue");
            if (hasUseHue && hasHue) {
                int h = doc["hue"].as<int>();
                if (h < 0) h = 0;
                LEDManager::setCountdownUseHue(doc["useHue"].as<bool>(), false);
                LEDManager::setCountdownHue((uint16_t)(h % 360), save);
            } else if (hasUseHue) {
                LEDManager::setCountdownUseHue(doc["useHue"].as<bool>(), save);
            } else if (hasHue) {
                int h = doc["hue"].as<int>();
                if (h < 0) h = 0;
                LEDManager::setCountdownHue((uint16_t)(h % 360), save);
            }
        } else {
            server.send(400, "application/json", "{\"error\":\"Unknown action\"}");
            return;
        }

        StaticJsonDocument<320> respDoc;
        respDoc["status"] = "ok";
        respDoc["countdownMode"] = LEDManager::isCountdownMode();
        respDoc["countdownState"] = LEDManager::getCountdownStateName();
        respDoc["countdownRemainingMs"] = LEDManager::getCountdownRemainingMs();
        respDoc["countdownDurationMs"] = LEDManager::getCountdownDurationMs();
        respDoc["countdownUseHue"] = LEDManager::getCountdownUseHue();
        respDoc["countdownHue"] = LEDManager::getCountdownHue();
        respDoc["countdownStyle"] = LEDManager::getCountdownStyleName();
        String response;
        serializeJson(respDoc, response);
        server.send(200, "application/json", response);
    });

    server.onNotFound([]() {
        // Answer CORS preflight requests for mobile app / local desktop dev clients
        if (server.method() == HTTP_OPTIONS) {
            configureFastClient();
            server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
            server.sendHeader("Access-Control-Allow-Headers", "Content-Type, If-None-Match");
            server.sendHeader("Access-Control-Max-Age", "86400");
            server.send(204);
            return;
        }
        // Redirect all unknown paths during Setup AP mode to trigger OS Captive Portal popups
        if (WiFiManager::isSetupMode()) {
            server.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/", true);
            server.send(302, "text/plain", "");
            return;
        }
        server.send(404, "text/plain", "Not Found");
    });

    server.enableDelay(false); // Disable Nagle (TCP_NODELAY) globally for all responses
    server.begin();
    Serial.println("[WebManager] Server started successfully.");
}

void update() {
    server.handleClient();
}

bool isOn() {
    return systemOn;
}

void setOn(bool on) {
    systemOn = on;
}

} // namespace WebManager
