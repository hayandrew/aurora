# ESP32-S3 LED Music Visualizer

An audio-reactive LED music visualizer built on the ESP32-S3 microcontroller (ESP32-S3 SuperMini / Waveshare ESP32-S3-Zero), using a 16×16 WS2812B LED matrix and an INMP441 I2S digital microphone.

---

## Hardware Configuration

The project utilizes the following hardware configurations defined in `include/project_config.h`:

### LED Matrix

- **Geometry:** 16 Columns × 16 Rows (Column-major serpentine layout)
- **Total LEDs:** 256
- **Max Hardware Brightness:** 25% (`64 / 255`, remapped from `0–100%` control range)
- **LED Pin:** `GPIO 2`
- **BOOT / Power Toggle Button:** `GPIO 0`

### I2S Microphone (INMP441)

- **I2S SCK Pin (Serial Clock):** `GPIO 6`
- **I2S WS Pin (Word Select):** `GPIO 5`
- **I2S SD Pin (Serial Data):** `GPIO 4`
- **Sampling Rate:** 16,000 Hz

### Wi-Fi Onboarding & Local URL (mDNS)

When unconfigured (or if the saved Wi-Fi network is unreachable), the panel hosts an open setup Access Point with a Captive Portal:

- **Setup AP SSID:** `Aurora-Setup` (open network, `http://192.168.4.1`)
- **Friendly Local URL (mDNS):** `http://aurora.local`
- **Reset Wi-Fi:** Click **Reset Wi-Fi** in the Web UI or hold the onboard **BOOT button (`GPIO 0`) for 5 seconds**
- **OTA Port:** `3232` (`aurora.local`)

---

## Development Roadmap

This project is divided into several iterative phases:

### **Phase 1: LED Diagnostics & OTA Setup** (Complete)

- Set up basic PlatformIO project.
- Programmed the column-major serpentine matrix coordinate mapping.
- Verified LED connection with a pulsating algebraic heartbeat diagnostics pattern.
- Configured wireless OTA update callbacks to flash the device over Wi-Fi.

### **Phase 2: Audio Capture & Envelope Tracking** (Complete)

- Configured ESP32-S3 I2S interface to sample raw microphone data in a background FreeRTOS task on Core 0.
- Implemented a DC blocking IIR filter to remove offset bias from raw samples.
- Implemented volume envelope and peak amplitude tracking.
- Connected the volume envelope to scale the diagnostics LED heartbeat animation in real-time.

### **Phase 3: FFT Frequency Analysis** (Complete)

- Integrated the `arduinoFFT` library to compute fast Fourier transforms on incoming audio data.
- Sorted frequencies into 7 bands (Sub-Bass to Brilliance) with dynamic automatic gain control (AGC) tracking.
- Isolated processing from the DMA capture loop to maintain high animation frame rates.

### **Phase 4: Audio-Reactive Visualization Modes** (Complete)

- Implemented linear and symmetric spectrum visualizer bars.
- Added a dual VU meter reacting to peak amplitude and volume envelope.
- Developed custom frequency-reactive effects including Bass Pulsing circles and Sound Ripple expansions.

### **Phase 5: Physical Menu & Controls (SSD1306 & Rotary Encoder)** (Complete)

- Integrated a 128x64 SSD1306 OLED display over custom I2C pins (SDA: GPIO 0, SCL: GPIO 1) to render a local settings menu.
- Connected a rotary encoder (CLK: GPIO 5, DT: GPIO 6, SW: GPIO 7) driven by a bounce-immune quadrature Gray-code state machine.
- Implemented interactive menu states: Navigation Mode (moving selection cursor) and Edit Mode (adjusting visualizer modes, brightness levels, and gain scaling).
- Programmed a real-time scrolling wave graph (oscilloscope) at the bottom of the screen mapping the active volume envelope.
- _(⏳ Remaining)_ Persist user configurations in non-volatile flash memory (Preferences/NVS).

---

## Getting Started

### Prerequisites

- [VS Code](https://code.visualstudio.com/) with the [PlatformIO IDE](https://platformio.org/) extension installed.
- ESP32-S3 SuperMini / Waveshare ESP32-S3-Zero development board.

### Build and Upload

1. Clone the repository and open the folder in VS Code / PlatformIO.
2. Build the project:

   ```bash
   pio run
   ```

3. Upload the firmware over USB:

   ```bash
   pio run --target upload
   ```

4. On first boot, connect your phone or laptop to the `Aurora-Setup` Wi-Fi network to select your Wi-Fi via the captive portal, then open `http://aurora.local`.
5. Subsequent updates can be flashed wirelessly (OTA) via mDNS:

   ```bash
   pio run -e esp32-s3-zero_ota --target upload
   ```
