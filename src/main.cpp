#include <Arduino.h>
#include <WiFi.h>
#include <ArduinoOTA.h>
#include <esp_wifi.h>
#include <esp_sleep.h>
#include "project_config.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "web_manager.h"
#include "visualizers.h"
#include "settings_manager.h"
#include "time_manager.h"
#include "wifi_manager.h"

void drawCenteredThreeDots(unsigned long ms) {
  FastLED.clear();

  if (MATRIX_WIDTH % 2 == 0) {
    // Even width (e.g. 16x16): 4 single-pixel dots centered horizontally on the 8th row from top
    const int x_coords[4] = {
      MATRIX_WIDTH / 2 - 5,
      MATRIX_WIDTH / 2 - 2,
      MATRIX_WIDTH / 2 + 1,
      MATRIX_WIDTH / 2 + 4
    };
    const int y = MATRIX_HEIGHT - 8;
    if (y >= 0 && y < MATRIX_HEIGHT) {
      for (int i = 0; i < 4; i++) {
        int x = x_coords[i];
        if (x < 0 || x >= MATRIX_WIDTH) continue;
        float phase = ms / 150.0f - i * 1.5f;
        float pulse = (sinf(phase) + 1.0f) / 2.0f;
        uint8_t brightness = (uint8_t)(50 + 205 * pulse);
        leds[getLEDIndex(x, y)] = CRGB(0, brightness, brightness);
      }
    }
  } else {
    // Odd width (e.g. 15x17): 3 single-pixel centered dots
    const int cx = (MATRIX_WIDTH - 1) / 2;
    const int cy = (MATRIX_HEIGHT - 1) / 2;
    const int spacing = 4;
    for (int i = 0; i < 3; i++) {
      int x = cx + (i - 1) * spacing;
      if (x < 0 || x >= MATRIX_WIDTH || cy < 0 || cy >= MATRIX_HEIGHT) continue;
      float phase = ms / 150.0f - i * 1.5f;
      float pulse = (sinf(phase) + 1.0f) / 2.0f;
      uint8_t brightness = (uint8_t)(50 + 205 * pulse);
      leds[getLEDIndex(x, cy)] = CRGB(0, brightness, brightness);
    }
  }
  FastLED.show();
}

void setup() {
  // Start Serial (non-blocking) and light up the blue loading dots immediately on power-on
  Serial.begin(115200);
  LEDManager::init();
  drawCenteredThreeDots(millis());

  Serial.printf("\n=== %s LED Visualizer Starting ===\n", BOARD_CHIP_NAME);

  // Connect to saved Wi-Fi (DHCP + mDNS at http://aurora.local), or launch Aurora-Setup captive portal
  WiFiManager::init(drawCenteredThreeDots);
  drawCenteredThreeDots(millis());

  // Set up OTA using the same friendly mDNS hostname (e.g. aurora-45a0.local or aurora-desk.local)
  ArduinoOTA.setPort(3232);
  ArduinoOTA.setHostname(WiFiManager::getHostname().c_str());

  // Configure ArduinoOTA event callbacks
  ArduinoOTA.onStart([]() {
    String type;
    if (ArduinoOTA.getCommand() == U_FLASH) {
      type = "sketch";
    } else { // U_SPIFFS
      type = "filesystem";
    }
    Serial.println("[OTA] Start updating " + type);
    SettingsManager::flush();
    FastLED.clear();
    FastLED.show();
  });

  ArduinoOTA.onEnd([]() {
    Serial.println("\n[OTA] End of update. Rebooting...");
    FastLED.clear();
    FastLED.show();
  });

  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    static unsigned long lastOtaDrawMs = 0;
    static unsigned int lastOtaPct = 999;
    unsigned int pct = (total > 0) ? (progress * 100U / total) : 0;
    unsigned long now = millis();
    if (pct != lastOtaPct) {
      lastOtaPct = pct;
      Serial.printf("[OTA] Progress: %u%%\r", pct);
    }
    // Throttle LED SPI DMA updates so they don't stall OTA TCP reception
    if (now - lastOtaDrawMs >= 150) {
      lastOtaDrawMs = now;
      drawCenteredThreeDots(now);
    }
  });

  ArduinoOTA.onError([](ota_error_t error) {
    Serial.printf("[OTA] Error[%u]: ", error);
    if (error == OTA_AUTH_ERROR) { Serial.println("Auth Failed"); }
    else if (error == OTA_BEGIN_ERROR) { Serial.println("Begin Failed"); }
    else if (error == OTA_CONNECT_ERROR) { Serial.println("Connect Failed"); }
    else if (error == OTA_RECEIVE_ERROR) { Serial.println("Receive Failed"); }
    else if (error == OTA_END_ERROR) { Serial.println("End Failed"); }
    FastLED.clear();
    FastLED.show();
  });

  ArduinoOTA.begin();
  Serial.println("[OTA] OTA Services Ready.");

  // Initialize I2S Audio Processor
  AudioProcessor::init();
  drawCenteredThreeDots(millis());

  // Initialize Settings Manager to load and apply NVS settings
  SettingsManager::init();

  // Initialize Web Manager (Web UI & API)
  WebManager::init();

  // Initialize Time Manager (open-source timezone API + NTP sync on Core 0)
  TimeManager::init();

  // Initialize physical button (BOOT button on GPIO 0 for ESP32-S3) with pullup
  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
  // Configure BOOT button as a wakeup source from Light Sleep
  gpio_wakeup_enable((gpio_num_t)BOOT_BUTTON_PIN, GPIO_INTR_LOW_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  Serial.printf("[System] GPIO Wakeup Configured on Pin %d (BOOT button).\n", BOOT_BUTTON_PIN);

  Serial.println("=== Setup Complete. Entering loop ===\n");
}

void loop() {
  // Handle OTA update check
  ArduinoOTA.handle();

  // Process Wi-Fi captive portal DNS, deferred reboots, and background reconnects
  WiFiManager::update();

  // Update Web Manager client requests
  WebManager::update();

  // Flush any debounced NVS setting writes outside HTTP handlers
  SettingsManager::update();

  // 0. Check physical BOOT button: short press toggles power, 5s hold resets Wi-Fi into Aurora-Setup
  static bool btnWasDown = false;
  static bool btnResetTriggered = false;
  static unsigned long btnDownAt = 0;
  static unsigned long lastToggleMs = 0;
  bool btnDown = (digitalRead(BOOT_BUTTON_PIN) == LOW);

  if (btnDown && !btnWasDown) {
      btnWasDown = true;
      btnResetTriggered = false;
      btnDownAt = millis();
  } else if (btnDown && btnWasDown && !btnResetTriggered) {
      if (millis() - btnDownAt >= WIFI_RESET_HOLD_MS) {
          btnResetTriggered = true;
          Serial.println("[System] BOOT button held 5s. Resetting Wi-Fi credentials into Setup AP...");
          fill_solid(leds, NUM_LEDS, CRGB(0, 180, 255));
          FastLED.show();
          WiFiManager::resetCredentialsAndReboot();
      }
  } else if (!btnDown && btnWasDown) {
      btnWasDown = false;
      if (!btnResetTriggered && (millis() - btnDownAt > 50) && (millis() - lastToggleMs > 400)) {
          lastToggleMs = millis();
          Serial.println("[System] Physical button pressed. Toggling power state...");
          WebManager::setOn(!WebManager::isOn());
      }
  }

  // Periodic timezone/NTP refresh check (runs even while sleeping so wake-up stays accurate)
  TimeManager::update();

  // Evaluate daily Auto Power Off (sleep) schedule
  {
      static unsigned long lastSleepCheckMs = 0;
      static uint32_t lastSleepRev = 0;
      static int8_t lastInSleepWindow = -1;
      static bool autoSleptBySchedule = false;
      static bool lastObservedPower = true;

      bool curPower = WebManager::isOn();
      if (curPower != lastObservedPower) {
          lastObservedPower = curPower;
          autoSleptBySchedule = false; // Respect manual power override
      }

      uint32_t curRev = LEDManager::getSleepScheduleRevision();
      bool revChanged = (curRev != lastSleepRev);
      unsigned long nowMs = millis();

      if (!WiFiManager::isSetupMode() && (revChanged || nowMs - lastSleepCheckMs >= 1000)) {
          lastSleepCheckMs = nowMs;
          lastSleepRev = curRev;
          bool schedEnabled = LEDManager::isSleepScheduleEnabled();
          uint16_t offMin = LEDManager::getSleepOffMinutes();
          uint16_t onMin = LEDManager::getSleepOnMinutes();

          if (!schedEnabled || offMin == onMin) {
              if (revChanged && autoSleptBySchedule && !WebManager::isOn()) {
                  Serial.println("[Sleep] Schedule disabled while auto-sleeping. Waking display...");
                  WebManager::setOn(true);
                  lastObservedPower = true;
                  autoSleptBySchedule = false;
              }
              lastInSleepWindow = -1;
          } else {
              struct tm ti;
              if (TimeManager::getCurrentTime(ti)) {
                  uint16_t nowMin = (uint16_t)(ti.tm_hour * 60 + ti.tm_min);
                  bool inWindow = (offMin > onMin)
                      ? (nowMin >= offMin || nowMin < onMin)   // Overnight (e.g. 22:00 -> 07:00)
                      : (nowMin >= offMin && nowMin < onMin);  // Same-day (e.g. 09:00 -> 17:00)
                  int8_t inWinState = inWindow ? 1 : 0;

                  if (revChanged) {
                      if (inWindow && WebManager::isOn()) {
                          Serial.printf("[Sleep] Schedule updated inside quiet window (%02u:%02u -> %02u:%02u). Sleeping...\n",
                                        (unsigned int)(offMin / 60), (unsigned int)(offMin % 60),
                                        (unsigned int)(onMin / 60), (unsigned int)(onMin % 60));
                          WebManager::setOn(false);
                          lastObservedPower = false;
                          autoSleptBySchedule = true;
                      } else if (!inWindow && !WebManager::isOn() && autoSleptBySchedule) {
                          Serial.println("[Sleep] Schedule updated outside quiet window. Waking display...");
                          WebManager::setOn(true);
                          lastObservedPower = true;
                          autoSleptBySchedule = false;
                      }
                      lastInSleepWindow = inWinState;
                  } else if (lastInSleepWindow == -1) {
                      lastInSleepWindow = inWinState;
                      if (inWindow && WebManager::isOn()) {
                          Serial.printf("[Sleep] Booted inside quiet window (%02u:%02u -> %02u:%02u). Sleeping...\n",
                                        (unsigned int)(offMin / 60), (unsigned int)(offMin % 60),
                                        (unsigned int)(onMin / 60), (unsigned int)(onMin % 60));
                          WebManager::setOn(false);
                          lastObservedPower = false;
                          autoSleptBySchedule = true;
                      }
                  } else if (inWinState != lastInSleepWindow) {
                      lastInSleepWindow = inWinState;
                      if (inWindow) {
                          if (WebManager::isOn()) {
                              Serial.println("[Sleep] Reached scheduled Turn Off time. Sleeping...");
                              WebManager::setOn(false);
                              lastObservedPower = false;
                              autoSleptBySchedule = true;
                          }
                      } else {
                          if (!WebManager::isOn()) {
                              Serial.println("[Sleep] Reached scheduled Turn On time. Waking display...");
                              WebManager::setOn(true);
                              lastObservedPower = true;
                              autoSleptBySchedule = false;
                          }
                      }
                  }
              }
          }
      }
  }

  // Handle system power state transitions
  static bool lastSystemState = true;
  bool isSystemOn = WebManager::isOn();
  if (isSystemOn != lastSystemState) {
      lastSystemState = isSystemOn;
      if (isSystemOn) {
          Serial.println("[System] Waking up...");
          esp_wifi_set_ps(WIFI_PS_NONE);
          if (!LEDManager::isDrawingMode() && !LEDManager::isCountdownMode() && !LEDManager::isAnimatedMode()) {
              AudioProcessor::resume();
          }
          LEDManager::markDirty();
          FastLED.clear();
          FastLED.show();
      } else {
          Serial.println("[System] Entering low power sleep mode...");
          SettingsManager::flush();
          FastLED.clear();
          FastLED.show();
          AudioProcessor::pause();
          // MIN_MODEM saves idle Wi-Fi power while waking every DTIM beacon so Web UI wake & OTA stay reliable
          esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
      }
  }

  // If system is OFF, bypass visualizer and FFT logic
  if (!isSystemOn) {
      delay(50); // Yield CPU to allow automatic Light Sleep
      return;
  }

  bool isDrawing = LEDManager::isDrawingMode();
  bool isCountdown = LEDManager::isCountdownMode();
  bool isAnimated = LEDManager::isAnimatedMode();
  VisualizerMode currentMode = LEDManager::getActiveMode();

  // 1. Run FFT only when mic is active (not muted, not Drawing) for visualizers that use frequency bands,
  //    throttled on single-core no-FPU ESP32-C3 so WebServer & Wi-Fi never starve
  static unsigned long lastFftMs = 0;
  if (AudioProcessor::isNewBufferReady()) {
    bool needsFft = (currentMode == MODE_AUDIO_PARTICLES ||
                     currentMode == MODE_RAINBOW_WAVE ||
                     currentMode == MODE_LAVA_LAMP ||
                     currentMode == MODE_SPECTRUM_LINEAR ||
                     currentMode == MODE_PULSING_TUNNEL ||
                     currentMode == MODE_STARFIELD ||
                     currentMode == MODE_EYES ||
                     currentMode == MODE_FIREWORKS ||
                     currentMode == MODE_SPARKLES ||
                     currentMode == MODE_SNOW ||
                     currentMode == MODE_BIOLUMINESCENCE ||
                     currentMode == MODE_SINGLE_CELL ||
                     currentMode == MODE_DANCING_BEARS ||
                     currentMode == MODE_PHISH_LOGO ||
                     currentMode == MODE_GHOST_SMOKE ||
                     currentMode == MODE_EVENT_HORIZON ||
                     currentMode == MODE_LIQUID_SPECTRUM ||
                     currentMode == MODE_THE_ABYSS ||
                     currentMode == MODE_ROCKY_LIPS ||
                     currentMode == MODE_ONE_PIECE ||
                     currentMode == MODE_PRIDE_FLAG ||
                     currentMode == MODE_DIAGNOSTIC_HEART ||
                     currentMode == MODE_BLOCKS ||
                     currentMode == MODE_TESLA_COIL ||
                     currentMode == MODE_HEDGEHOG ||
                     currentMode == MODE_BOUNCY_BALL ||
                     currentMode == MODE_SPOTLIGHTS ||
                     currentMode == MODE_GOLDEN_RELIC);
    if (!isDrawing && !isCountdown && !isAnimated && needsFft) {
      unsigned long nowFft = millis();
      if (FFT_MIN_INTERVAL_MS == 0 || (nowFft - lastFftMs >= FFT_MIN_INTERVAL_MS)) {
        lastFftMs = nowFft;
        AudioProcessor::runFFT();
      }
    }
    AudioProcessor::clearNewBufferFlag();
  }

  // 2. Auto-cycle every AUTO_CYCLE_INTERVAL_MS (skips Drawing and Clock modes; saved slots cycle in Drawing)
  static unsigned long lastModeSwitch = millis();
  static unsigned long lastDrawSwitch = millis();
  static VisualizerMode lastActiveMode = currentMode;
  static bool lastDrawingState = isDrawing;

  if (isDrawing != lastDrawingState) {
    lastDrawingState = isDrawing;
    lastModeSwitch = millis();
    lastDrawSwitch = millis();
  }

  if (currentMode != lastActiveMode) {
    lastActiveMode = currentMode;
    lastModeSwitch = millis();
  }

  if (!isDrawing && !isCountdown && !LEDManager::isClockMode(currentMode) &&
      (LEDManager::getAutoCycle() || LEDManager::getAutoCycleFavorites()) &&
      (millis() - lastModeSwitch >= AUTO_CYCLE_INTERVAL_MS)) {
    lastModeSwitch = millis();
    LEDManager::nextAutoCycleMode(false);
  } else if (isDrawing && LEDManager::getDrawingAutoCycle()) {
    unsigned long now = millis();
    unsigned long lastEdit = LEDManager::getLastDrawingActivityMs();
    unsigned long refMs = (lastEdit > lastDrawSwitch) ? lastEdit : lastDrawSwitch;
    unsigned long intervalMs = (unsigned long)LEDManager::getDrawingCycleSeconds() * 1000UL;
    if (now - refMs >= intervalMs) {
      lastDrawSwitch = now;
      LEDManager::nextDrawingSlot();
    }
  }

  // 3. Handle Serial commands to switch modes manually
  if (Serial.available()) {
    char c = Serial.read();
    if (!isDrawing && !isCountdown) {
      if (c == 'n' || c == ' ') {
        LEDManager::nextMode();
        lastModeSwitch = millis();
      } else if (c >= '0' && c < ('0' + MODE_COUNT)) {
        LEDManager::setMode((VisualizerMode)(c - '0'));
        lastModeSwitch = millis();
      }
    }
  }

  // 4. Non-blocking frame pacing so WebServer, Wi-Fi, and OTA stay responsive between frames
  static unsigned long lastFrameMs = 0;
  unsigned long nowMs = millis();
  if (nowMs - lastFrameMs >= TARGET_FRAME_MS) {
    lastFrameMs = nowMs;
    if (!isDrawing && !isCountdown && isAnimated) {
      AudioProcessor::updateSimulated();
    }
    LEDManager::update();
  }
  // Always yield 1 tick so Wi-Fi/lwIP/IDLE tasks get deterministic CPU time on single-core C3
  vTaskDelay(1);

  // Print volume statistics to Serial Monitor every 500ms
  static unsigned long lastPrint = 0;
  if (nowMs - lastPrint >= 500) {
    lastPrint = nowMs;
    Serial.printf("[Audio] Peak: %.2f | Env: %.2f | Active Mode: %s\n", 
                  AudioProcessor::getPeakAmplitude(), 
                  AudioProcessor::getVolumeEnvelope(),
                  LEDManager::getModeName(LEDManager::getActiveMode()));
  }
}
