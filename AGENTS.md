# Project Instructions (`wall-led-visualizer-256`)

## Build & Verification Rules
- **Do NOT run PlatformIO builds (`pio run`) unless the user explicitly asks you to.**
- When asked to build, target both primary boards (`BypassSandbox: true`):
  ```bash
  pio run -e esp32-s3-zero -e esp32-c3-supermini
  ```
- When editing `web_ui/index.html`, check JS syntax (`node --check` on extracted `<script>` blocks) and ensure `MODE_META` length matches `MODE_COUNT` in `include/led_manager.h`.
- Note on `platformio.ini`:
  - `extra_scripts = pre:load_env.py` automatically gzips `web_ui/index.html` / `web_ui/wifi_setup.html` and embeds assets into `include/web_ui_gz.h`, and loads `.env` during builds.
  - `esp32-c3-supermini` pins `FastLED @ 3.10.3` (avoid 3.10.10 due to a PARLIO linker bug on ESP32-C3 / RISC-V).
  - `esp32-c3-legacy-17x15` uses `-D MATRIX_WIDTH=15 -D MATRIX_HEIGHT=17`, so never hardcode `16`.

## Visualizer Architecture (7 Touchpoints for Adding or Removing)
1. **Implementation:** `src/visualizers/<name>.cpp` — implement `void draw<Name>()`.
2. **Declaration:** `include/visualizers.h` — declare `void draw<Name>();`.
3. **Enum:** `include/led_manager.h` — add/remove `MODE_<NAME>` before `MODE_COUNT`.
4. **Default Order:** `include/visualizer_order.h` — add/remove `MODE_<NAME>` in `DEFAULT_VISUALIZER_ORDER[]` *(always read first to preserve custom ordering)*.
5. **Dispatch & Name:** `src/led_manager.cpp` — add/remove `case MODE_<NAME>:` in `LEDManager::update()` and `getModeName()`.
6. **FFT Trigger:** `src/main.cpp` — add/remove `currentMode == MODE_<NAME>` in `needsFft` if it uses audio FFT.
7. **Web UI:** `web_ui/index.html` — add/remove the matching `{ icon, desc }` entry in `MODE_META` (must match `MODE_COUNT`).

## Writing / Editing a Visualizer
- **Matrix & Pixel Access:** Always use `MATRIX_WIDTH`, `MATRIX_HEIGHT`, and `leds[getLEDIndex(x, y)]` (do not hardcode `16` or serpentine math).
- **Modes & Color:**
  - `LEDManager::isAnimatedMode()` — `true` = autonomous animation (mic muted), `false` = audio-reactive.
  - `LEDManager::isActiveFullColor()` / `LEDManager::getActiveHue()` — support both Full Color and Custom Hue modes.
  - Audio inputs: `AudioProcessor::getFrequencyBands()` and `AudioProcessor::getVolumeEnvelope()`.
- **ESP32-C3 Performance:** The ESP32-C3 has no hardware FPU. Avoid `powf()`, `sqrtf()`, `atan2f()`, and `sinf()` inside per-pixel or 2×2 supersampling loops; prefer squared-distance checks and precomputed trig outside loops.
