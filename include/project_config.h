#ifndef CONFIG_H
#define CONFIG_H

#include <Arduino.h>
#include "hardware_config.h"

// Derived LED Matrix Constants (configured in include/hardware_config.h)
#define NUM_LEDS (MATRIX_WIDTH * MATRIX_HEIGHT)
#define SERPENTINE MATRIX_SERPENTINE
#define MAX_BRIGHTNESS ((255 * MAX_BRIGHTNESS_PERCENT + 50) / 100)

// Target-Specific Performance & RF Configuration
#if defined(CONFIG_IDF_TARGET_ESP32C3)
  #define BOARD_CHIP_NAME     "ESP32-C3"
  #define AUDIO_TASK_PRIORITY 2    // Share single core cleanly with loop(), Wi-Fi, and WebServer
  #define TARGET_FRAME_MS     16   // ~60 FPS pacing with SPI2 GDMA LEDs (leaves headroom for Wi-Fi/WebServer)
  #define FFT_MIN_INTERVAL_MS 35   // ~28 Hz software-float FFT rate on no-FPU ESP32-C3
  #define WIFI_TX_POWER_LIMIT WIFI_POWER_15dBm  // Proven Goldilocks TX power for C3 SuperMini behind 16x16 LED matrix
#else
  #define BOARD_CHIP_NAME     "ESP32-S3"
  #define AUDIO_TASK_PRIORITY 5
  #define TARGET_FRAME_MS     12   // ~83 FPS snappy animation pacing on dual-core S3
  #define FFT_MIN_INTERVAL_MS 0    // Dual-core + hardware FPU runs FFT every I2S buffer
#endif

// Audio Sampling Configuration
#define I2S_SAMPLE_RATE 16000  // 16kHz sampling rate
#define I2S_BUFFER_SIZE 256    // Number of samples per DMA read block
#define AUDIO_GAIN_MIN     0.1f
#define AUDIO_GAIN_MAX     2.0f
#define AUDIO_GAIN_DEFAULT 0.7f

// Timing Configuration
#define AUTO_CYCLE_INTERVAL_MS    10000  // 10s visualizer auto-cycle interval
#define DRAWING_SLOT_COUNT        8      // Number of saved Drawing mode slots
#define DRAWING_CYCLE_MIN_SEC     1      // Minimum drawing cycle interval (seconds)
#define DRAWING_CYCLE_MAX_SEC     10     // Maximum drawing cycle interval (seconds)
#define DRAWING_CYCLE_DEFAULT_SEC 10     // Default drawing cycle interval (seconds)

// Clock Visualizer Configuration
#define CLOCK_24_HOUR    0                       // Default clock format: 0 = 12-hour, 1 = 24-hour (overridable in NVS)
#define TIMEZONE_POSIX   "EST5EDT,M3.2.0,M11.1.0" // Default POSIX TZ string (overridable at runtime / NVS)
#define DEFAULT_TIMEZONE TIMEZONE_POSIX

// Networking & Setup Portal Configuration
#define MDNS_HOSTNAME    "aurora"        // Accessible at http://aurora.local
#define SETUP_AP_SSID    "Aurora-Setup"  // Open AP name for Wi-Fi onboarding
#define WIFI_RESET_HOLD_MS 5000          // Hold BOOT button 5s to reset Wi-Fi & enter Setup AP

#endif // CONFIG_H

