#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>

void drawWhiteWaveform() {
    // Clear the matrix
    FastLED.clear();

    // Thread-safe snapshot of audio samples from Core 0
    static float localAudio[I2S_BUFFER_SIZE];
    AudioProcessor::copyAudioBuffer(localAudio);
    float peak = AudioProcessor::getPeakAmplitude();

    // Precompute Gaussian horizontal window once (avoids 16 exp() calls per frame)
    static float gaussWindow[MATRIX_WIDTH];
    static bool lutInit = false;
    if (!lutInit) {
        const float centerX = (MATRIX_WIDTH - 1) / 2.0f;
        for (uint8_t col = 0; col < MATRIX_WIDTH; col++) {
            float dist = fabsf((float)col - centerX);
            gaussWindow[col] = expf(-(dist * dist) / 16.0f);
        }
        lutInit = true;
    }

    // Dynamically scale based on peak amplitude (auto-gain) with a baseline offset to reduce low-volume sensitivity
    float targetScale = 6.0f / (peak + 150.0f);
    static float smoothScale = 0.02f;
    smoothScale = smoothScale * 0.9f + targetScale * 0.1f;
    if (smoothScale > 0.08f) smoothScale = 0.08f;

    // Phase offset for scrolling the waveform
    static uint16_t phase = 0;
    phase++;

    // Use an integer center row so the resting waveform is a single horizontal line
    // (on an even-height matrix, (MATRIX_HEIGHT - 1) / 2.0f sits halfway between two rows)
    const float centerY = (float)(MATRIX_HEIGHT / 2);

    for (uint8_t col = 0; col < MATRIX_WIDTH; col++) {
        // Sample index with scrolling offset
        int sampleIdx = (col * 8 + (phase / 2)) % I2S_BUFFER_SIZE;
        float sample = localAudio[sampleIdx];

        // Center vertically on the matrix
        float float_y = centerY + (sample * smoothScale * gaussWindow[col]);

        // Clamp float_y to valid grid rows
        if (float_y < 0.0f) float_y = 0.0f;
        if (float_y > (float)(MATRIX_HEIGHT - 1)) float_y = (float)(MATRIX_HEIGHT - 1);

        int y1 = (int)floorf(float_y);
        int y2 = y1 + 1;
        float frac = float_y - (float)y1;

        // Anti-aliased levels (white in Full Color mode, custom hue otherwise)
        uint8_t b1 = (uint8_t)((1.0f - frac) * 255.0f);
        uint8_t b2 = (uint8_t)(frac * 255.0f);
        bool fullColor = LEDManager::isActiveFullColor();
        uint8_t customHue = LEDManager::getActiveHue();

        if (y1 >= 0 && y1 < MATRIX_HEIGHT && b1 > 0) {
            uint16_t idx = getLEDIndex(col, y1);
            leds[idx] = fullColor ? CRGB(b1, b1, b1) : CRGB(CHSV(customHue, 255, b1));
        }
        if (y2 >= 0 && y2 < MATRIX_HEIGHT && b2 > 0) {
            uint16_t idx = getLEDIndex(col, y2);
            leds[idx] = fullColor ? CRGB(b2, b2, b2) : CRGB(CHSV(customHue, 255, b2));
        }
    }
}
