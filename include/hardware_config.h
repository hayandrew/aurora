#ifndef HARDWARE_CONFIG_H
#define HARDWARE_CONFIG_H

// ============================================================================
//  AURORA 256 — HARDWARE PINS & LED MATRIX LAYOUT CONFIGURATION
// ============================================================================
// Edit the values below to match your ESP32 wiring and LED panel orientation.
// Every setting is wrapped in #ifndef, so you can also override any option per
// board in platformio.ini via build_flags (e.g. -D LED_PIN=4 -D MATRIX_ORIGIN_TOP=true).

// ----------------------------------------------------------------------------
// 1. Pin Connections
// ----------------------------------------------------------------------------
#ifndef LED_PIN
  #define LED_PIN             2    // WS2812B LED matrix data input (DIN)
#endif

#ifndef I2S_SCK_PIN
  #define I2S_SCK_PIN         6    // I2S MEMS microphone Bit Clock (SCK / BCLK)
#endif

#ifndef I2S_WS_PIN
  #define I2S_WS_PIN          5    // I2S MEMS microphone Word Select (WS / LRCLK)
#endif

#ifndef I2S_SD_PIN
  #define I2S_SD_PIN          4    // I2S MEMS microphone Serial Data (SD / DOUT)
#endif

#ifndef BOOT_BUTTON_PIN
  #if defined(CONFIG_IDF_TARGET_ESP32C3)
    #define BOOT_BUTTON_PIN   9    // Physical button (GPIO 9 = BOOT on ESP32-C3)
  #else
    #define BOOT_BUTTON_PIN   0    // Physical button (GPIO 0 = BOOT on ESP32-S3)
  #endif
#endif

// ----------------------------------------------------------------------------
// 2. LED Matrix Geometry & Color Order
// ----------------------------------------------------------------------------
#ifndef MATRIX_WIDTH
  #define MATRIX_WIDTH            16      // Columns (X: 0 .. MATRIX_WIDTH-1, left -> right)
#endif

#ifndef MATRIX_HEIGHT
  #define MATRIX_HEIGHT           16      // Rows    (Y: 0 .. MATRIX_HEIGHT-1, bottom -> top)
#endif

#ifndef LED_COLOR_ORDER
  #define LED_COLOR_ORDER         GRB     // WS2812B = GRB; other strips may use RGB, BRG, BGR, etc.
#endif

#ifndef MAX_BRIGHTNESS_PERCENT
  #define MAX_BRIGHTNESS_PERCENT  50      // Hardware brightness cap (0..100%) for safe USB power draw
#endif

// ----------------------------------------------------------------------------
// 3. LED Matrix Wiring Layout & Display Rotation
// ----------------------------------------------------------------------------
// MATRIX_SERPENTINE:
//   true  = Zig-zag / serpentine wiring (each strip reverses direction)
//   false = Progressive wiring (every strip runs in the same direction)
#ifndef MATRIX_SERPENTINE
  #define MATRIX_SERPENTINE       true
#endif

// MATRIX_COLUMN_MAJOR:
//   true  = Strips run vertically (column-by-column)
//   false = Strips run horizontally (row-by-row)
#ifndef MATRIX_COLUMN_MAJOR
  #define MATRIX_COLUMN_MAJOR     true
#endif

// Physical corner where LED index 0 (DIN) is located when looking at the front:
//   MATRIX_ORIGIN_TOP   : false = bottom edge, true = top edge
//   MATRIX_ORIGIN_RIGHT : false = left edge,   true = right edge
#ifndef MATRIX_ORIGIN_TOP
  #define MATRIX_ORIGIN_TOP       false
#endif

#ifndef MATRIX_ORIGIN_RIGHT
  #define MATRIX_ORIGIN_RIGHT     false
#endif

// Display rotation clockwise in degrees: 0, 90, 180, or 270
// (Useful if you mount the panel sideways or upside-down without rewiring.)
#ifndef MATRIX_ROTATION_DEG
  #define MATRIX_ROTATION_DEG     0
#endif

#endif // HARDWARE_CONFIG_H
