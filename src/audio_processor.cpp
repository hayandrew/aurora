#include "audio_processor.h"
#include "project_config.h"
#include "settings_manager.h"
#include "driver/i2s.h"
#include "arduinoFFT.h"
#include <FastLED.h>

static float audioBuffer[I2S_BUFFER_SIZE];
static int32_t i2sRawSamples[I2S_BUFFER_SIZE];
static float tempSamples[I2S_BUFFER_SIZE];
static volatile float volumeEnvelope = 0.0f;
static volatile float peakAmplitude = 0.0f;
static volatile bool newBufferReady = false;
static volatile float audioGain = AUDIO_GAIN_DEFAULT;
static volatile bool captureEnabled = true;
static volatile bool taskPaused = false;

static TaskHandle_t audioTaskHandle = NULL;
static SemaphoreHandle_t audioBufferMutex = NULL;

// FFT Globals
static float vReal[I2S_BUFFER_SIZE];
static float vImag[I2S_BUFFER_SIZE];
static ArduinoFFT<float> FFT(vReal, vImag, I2S_BUFFER_SIZE, I2S_SAMPLE_RATE);
static float frequencyBands[7];
static float bandPeaks[7] = {500.0f, 500.0f, 500.0f, 500.0f, 500.0f, 500.0f, 500.0f};

// Synthetic organic random animation state (used in SOURCE_ANIMATED mode)
enum SimMood : uint8_t {
    MOOD_LULL = 0,
    MOOD_GROOVE,
    MOOD_BURST,
    MOOD_SCATTER
};

static volatile bool simulatedMode = false;
static float simAudioBuffer[I2S_BUFFER_SIZE];
static float simFrequencyBands[7] = {0};
static float simBandTargets[7] = {0};
static unsigned long simBandNextChange[7] = {0};
static float simVolumeEnvelope = 0.0f;
static float simPeakAmplitude = 0.0f;
static float simBeatEnergy = 0.0f;
static unsigned long simNextBeatMs = 0;
static uint8_t simPendingDoubleTap = 0;
static SimMood simMood = MOOD_GROOVE;
static unsigned long simNextMoodMs = 0;
static float simWavePhase = 0.0f;
static float simWaveFreq1 = 0.07f;
static float simWaveFreq2 = 0.19f;
static float simWaveFreq3 = 0.37f;
static float simWaveMix1 = 0.6f;
static float simWaveMix2 = 0.25f;
static float simWaveMix3 = 0.15f;
static unsigned long simNextWaveMorphMs = 0;

static float randUnit() {
    return (float)(esp_random() & 0xFFFF) / 65535.0f;
}

namespace AudioProcessor {

void audioCaptureTask(void* parameter) {
    size_t bytes_read = 0;
    
    // DC Offset removal variables
    float last_x = 0.0f;
    float last_y = 0.0f;

    Serial.println("[Audio] Capture task started.");

    while (true) {
        if (!captureEnabled) {
            taskPaused = true;
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        taskPaused = false;

        // Read from I2S DMA. This blocks (~16ms for 256 samples at 16kHz), naturally yielding to FreeRTOS.
        esp_err_t result = i2s_read(I2S_NUM_0, 
                                    i2sRawSamples, 
                                    sizeof(i2sRawSamples), 
                                    &bytes_read, 
                                    pdMS_TO_TICKS(100));
        
        if (result == ESP_OK && bytes_read > 0) {
            uint16_t samples_count = bytes_read / sizeof(int32_t);
            if (samples_count > I2S_BUFFER_SIZE) {
                samples_count = I2S_BUFFER_SIZE;
            }
            float currentMax = -999999.0f;
            float currentMin = 999999.0f;
            float gain = audioGain;
            
            for (uint16_t i = 0; i < samples_count; i++) {
                // Convert 32-bit slot sample (24-bit MSB-aligned data)
                // Shift right by 14 to convert to a reasonable float range
                float raw_val = (float)(i2sRawSamples[i] >> 14) * gain;
                
                // Apply a standard IIR DC Block filter: y[n] = x[n] - x[n-1] + 0.995 * y[n-1]
                float filtered = raw_val - last_x + 0.995f * last_y;
                last_x = raw_val;
                last_y = filtered;
                
                tempSamples[i] = filtered;
                
                // Track min and max for peak-to-peak amplitude
                if (filtered > currentMax) currentMax = filtered;
                if (filtered < currentMin) currentMin = filtered;
            }
            
            // Calculate peak-to-peak amplitude
            float p2p = currentMax - currentMin;
            if (p2p < 0.0f) p2p = 0.0f;
            
            // Noise Gate / Squelch: Smoothly attenuate values below the threshold (approx. 700.0f peak-to-peak)
            const float NOISE_THRESHOLD = 700.0f;
            float gateFactor = 1.0f;
            if (p2p < NOISE_THRESHOLD) {
                float ratio = p2p / NOISE_THRESHOLD;
                gateFactor = ratio * ratio; // Quadratic curve for smooth decay
                p2p = p2p * gateFactor;
            }
            
            // Apply noise gate BEFORE locking so float math never holds the mutex
            for (uint16_t i = 0; i < samples_count; i++) {
                tempSamples[i] *= gateFactor;
            }

            // Copy gated samples under a FreeRTOS mutex (never masks CPU/RMT interrupts!)
            if (audioBufferMutex != NULL && xSemaphoreTake(audioBufferMutex, portMAX_DELAY) == pdTRUE) {
                memcpy(audioBuffer, tempSamples, samples_count * sizeof(float));
                xSemaphoreGive(audioBufferMutex);
            } else {
                memcpy(audioBuffer, tempSamples, samples_count * sizeof(float));
            }
            
            peakAmplitude = p2p;
            
            // Apply slow-decay envelope tracking
            // If the new peak is higher, rise instantly; if lower, decay slowly
            if (p2p > volumeEnvelope) {
                volumeEnvelope = volumeEnvelope * 0.4f + p2p * 0.6f;
            } else {
                volumeEnvelope = volumeEnvelope * 0.92f + p2p * 0.08f;
            }
            
            newBufferReady = true;
        }
    }
}

void init() {
    Serial.println("[Audio] Initializing I2S Interface...");

    // 1. Configure I2S Driver Settings
    i2s_config_t i2s_config = {
        .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX), // Master Receiver
        .sample_rate = I2S_SAMPLE_RATE,
        .bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT,        // INMP441 uses 32-bit slot width
        .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,         // Left channel (L/R pin grounded)
        .communication_format = I2S_COMM_FORMAT_STAND_I2S,
        .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,            // Interrupt level 1
        .dma_buf_count = 4,                                  // 4 DMA buffers
        .dma_buf_len = I2S_BUFFER_SIZE,                      // 256 samples each
        .use_apll = false,                                   // Do not use APLL clock (ESP32-S3 uses standard PLL clock)
        .tx_desc_auto_clear = false,
        .fixed_mclk = 0
    };

    // 2. Configure I2S Hardware Pins
    i2s_pin_config_t pin_config = {
        .bck_io_num = I2S_SCK_PIN,
        .ws_io_num = I2S_WS_PIN,
        .data_out_num = I2S_PIN_NO_CHANGE,                   // Receiving only
        .data_in_num = I2S_SD_PIN
    };

    // 3. Install I2S Driver
    esp_err_t err = i2s_driver_install(I2S_NUM_0, &i2s_config, 0, NULL);
    if (err != ESP_OK) {
        Serial.printf("[Audio] ERROR: Failed to install I2S driver: %d\n", err);
        return;
    }

    // 4. Set Hardware Pins
    err = i2s_set_pin(I2S_NUM_0, &pin_config);
    if (err != ESP_OK) {
        Serial.printf("[Audio] ERROR: Failed to set I2S pins: %d\n", err);
        return;
    }

    // 5. Create Mutex and Background Processing Task
    if (audioBufferMutex == NULL) {
        audioBufferMutex = xSemaphoreCreateMutex();
    }
    // Pinned to Core 0 (alongside Wi-Fi/system on S3; only core on C3)
    xTaskCreatePinnedToCore(
        audioCaptureTask,
        "AudioCaptureTask",
        4096,
        NULL,
        AUDIO_TASK_PRIORITY,
        &audioTaskHandle,
        0
    );

    Serial.println("[Audio] I2S Interface Initialized Successfully.");
}

float getVolumeEnvelope() {
    return simulatedMode ? simVolumeEnvelope : volumeEnvelope;
}

float getPeakAmplitude() {
    return simulatedMode ? simPeakAmplitude : peakAmplitude;
}

void copyAudioBuffer(float* dest) {
    if (simulatedMode) {
        memcpy(dest, simAudioBuffer, sizeof(simAudioBuffer));
        return;
    }
    if (audioBufferMutex != NULL && xSemaphoreTake(audioBufferMutex, portMAX_DELAY) == pdTRUE) {
        memcpy(dest, audioBuffer, sizeof(audioBuffer));
        xSemaphoreGive(audioBufferMutex);
    } else {
        memcpy(dest, audioBuffer, sizeof(audioBuffer));
    }
}

bool isNewBufferReady() {
    return newBufferReady;
}

void clearNewBufferFlag() {
    newBufferReady = false;
}

float* getFrequencyBands() {
    return simulatedMode ? simFrequencyBands : frequencyBands;
}

uint8_t getNumBands() {
    return 7;
}

void runFFT() {
    // Copy samples from active audioBuffer to vReal under mutex (never disables RMT interrupts)
    if (audioBufferMutex != NULL && xSemaphoreTake(audioBufferMutex, portMAX_DELAY) == pdTRUE) {
        memcpy(vReal, audioBuffer, sizeof(audioBuffer));
        xSemaphoreGive(audioBufferMutex);
    } else {
        memcpy(vReal, audioBuffer, sizeof(audioBuffer));
    }
    memset(vImag, 0, sizeof(vImag));

    // Process FFT
    FFT.windowing(FFT_WIN_TYP_HAMMING, FFT_FORWARD);
    FFT.compute(FFT_FORWARD);
    FFT.complexToMagnitude();

    // Group frequency bins logarithmically into 7 bands:
    // Resolution per bin is 16000 / 256 = 62.5 Hz.
    // 0: Sub-Bass (~62.5Hz - 125Hz) - Bins 1..2
    // 1: Bass (~187.5Hz - 312.5Hz) - Bins 3..5
    // 2: Mid-Bass (~375Hz - 625Hz) - Bins 6..10
    // 3: Mids (~687.5Hz - 1187.5Hz) - Bins 11..19
    // 4: High-Mids (~1250Hz - 2187.5Hz) - Bins 20..35
    // 5: Presence (~2250Hz - 3937.5Hz) - Bins 36..63
    // 6: Brilliance (~4000Hz - 7500Hz) - Bins 64..120

    float averages[7];

    // Band 0: Bins 1..2
    float val0 = 0;
    for (int i = 1; i <= 2; i++) val0 += vReal[i];
    averages[0] = val0 / 2.0f;

    // Band 1: Bins 3..5
    float val1 = 0;
    for (int i = 3; i <= 5; i++) val1 += vReal[i];
    averages[1] = val1 / 3.0f;

    // Band 2: Bins 6..10
    float val2 = 0;
    for (int i = 6; i <= 10; i++) val2 += vReal[i];
    averages[2] = val2 / 5.0f;

    // Band 3: Bins 11..19
    float val3 = 0;
    for (int i = 11; i <= 19; i++) val3 += vReal[i];
    averages[3] = val3 / 9.0f;

    // Band 4: Bins 20..35
    float val4 = 0;
    for (int i = 20; i <= 35; i++) val4 += vReal[i];
    averages[4] = val4 / 16.0f;

    // Band 5: Bins 36..63
    float val5 = 0;
    for (int i = 36; i <= 63; i++) val5 += vReal[i];
    averages[5] = val5 / 28.0f;

    // Band 6: Bins 64..120
    float val6 = 0;
    for (int i = 64; i <= 120; i++) val6 += vReal[i];
    averages[6] = val6 / 57.0f;

    // Apply noise floor subtraction, dynamic AGC, and peak tracking
    float minPeak = 100.0f;
    for (int i = 0; i < 7; i++) {
        // Subtract a frequency-dependent noise floor (higher frequencies have more noise)
        float noiseFloor = 15.0f + (i * 2.5f);
        averages[i] -= noiseFloor;
        if (averages[i] < 0.0f) averages[i] = 0.0f;

        // Auto-Gain Control peak tracking
        if (averages[i] > bandPeaks[i]) {
            bandPeaks[i] = bandPeaks[i] * 0.2f + averages[i] * 0.8f; // Fast attack
        } else {
            bandPeaks[i] = bandPeaks[i] * 0.996f + averages[i] * 0.004f; // Slow decay
        }

        if (bandPeaks[i] < minPeak) bandPeaks[i] = minPeak;

        // Normalize
        float norm = averages[i] / bandPeaks[i];
        if (norm > 1.0f) norm = 1.0f;

        // Output temporal smoothing filter (reduces visual jitter)
        frequencyBands[i] = frequencyBands[i] * 0.25f + norm * 0.75f;
    }
}

void setGain(float gain, bool saveToPrefs) {
    if (gain < AUDIO_GAIN_MIN) gain = AUDIO_GAIN_MIN;
    if (gain > AUDIO_GAIN_MAX) gain = AUDIO_GAIN_MAX;
    audioGain = gain;
    if (saveToPrefs) {
        SettingsManager::saveGain(audioGain);
    }
}

float getGain() {
    return audioGain;
}

void pause() {
    if (!captureEnabled) return;
    captureEnabled = false;
    // Wait until audioCaptureTask exits i2s_read() and enters its paused loop (i2s_read timeout is 100ms)
    unsigned long start = millis();
    while (!taskPaused && (millis() - start < 150)) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    i2s_stop(I2S_NUM_0);
    // Zero out audio metrics
    volumeEnvelope = 0.0f;
    peakAmplitude = 0.0f;
    newBufferReady = false;
    for (int i = 0; i < 7; i++) {
        frequencyBands[i] = 0.0f;
    }
    Serial.println("[Audio] Capture task paused and I2S stopped.");
}

void resume() {
    if (captureEnabled) return;
    esp_err_t err = i2s_start(I2S_NUM_0);
    if (err == ESP_OK) {
        captureEnabled = true;
        Serial.println("[Audio] I2S started and capture task resumed.");
    } else {
        Serial.printf("[Audio] ERROR: Failed to resume I2S: %d\n", err);
    }
}

void setAnimatedMode(bool enabled) {
    if (simulatedMode == enabled) return;
    simulatedMode = enabled;
    if (enabled) {
        unsigned long now = millis();
        simMood = MOOD_GROOVE;
        simNextMoodMs = now + 2000 + (esp_random() % 2500);
        simNextBeatMs = now + 150;
        simPendingDoubleTap = 0;
        simNextWaveMorphMs = now + 600;
        simPeakAmplitude = 0.0f;
        simVolumeEnvelope = 0.0f;
        simBeatEnergy = 0.0f;
        for (int i = 0; i < 7; i++) {
            simFrequencyBands[i] = 0.0f;
            simBandTargets[i] = 0.05f;
            simBandNextChange[i] = now + 100 + (esp_random() % 400);
        }
    }
}

bool isAnimatedMode() {
    return simulatedMode;
}

void setSimulatedMode(bool enabled) {
    setAnimatedMode(enabled);
}

void updateSimulated() {
    unsigned long now = millis();

    // 0. Switch between contrasting musical moods (brief Lull / upbeat Groove / high-energy Burst / snappy Scatter)
    if (now >= simNextMoodMs) {
        uint32_t r = esp_random() % 100;
        SimMood nextMood;
        if (r < 10)      nextMood = MOOD_LULL;
        else if (r < 55) nextMood = MOOD_GROOVE;
        else if (r < 85) nextMood = MOOD_BURST;
        else             nextMood = MOOD_SCATTER;

        // Avoid repeating the exact same mood twice in a row for dynamic variety
        if (nextMood == simMood) {
            nextMood = (SimMood)((simMood + 1 + (esp_random() % 3)) % 4);
        }
        simMood = nextMood;

        unsigned long dur = (simMood == MOOD_LULL)    ? (800  + (esp_random() % 650))  :
                            (simMood == MOOD_BURST)   ? (1400 + (esp_random() % 1200)) :
                            (simMood == MOOD_SCATTER) ? (1200 + (esp_random() % 1000)) :
                                                        (1800 + (esp_random() % 1400));
        simNextMoodMs = now + dur;
        simPendingDoubleTap = 0;

        // Soft dip when entering a brief breather without stalling animations
        if (simMood == MOOD_LULL) {
            for (int i = 0; i < 7; i++) simBandTargets[i] = 0.14f + randUnit() * 0.22f;
        }
    }

    // 1. Upbeat, mood-driven transient / beat hits with syncopated double-taps
    if (now >= simNextBeatMs) {
        float intensity = 0.0f;
        unsigned long nextDelay = 280;

        if (simPendingDoubleTap > 0) {
            simPendingDoubleTap--;
            intensity = 0.65f + randUnit() * 0.35f;
            nextDelay = 190 + (esp_random() % 230);
        } else {
            switch (simMood) {
                case MOOD_LULL:
                    // Gentle, steady pulse during brief breathers
                    intensity = 0.35f + randUnit() * 0.28f;
                    nextDelay = 300 + (esp_random() % 240);
                    break;
                case MOOD_GROOVE:
                    intensity = 0.62f + randUnit() * 0.35f;
                    // 35% chance of a quick syncopated double-tap
                    if ((esp_random() % 100) < 35) {
                        simPendingDoubleTap = 1;
                        nextDelay = 95 + (esp_random() % 65);
                    } else {
                        nextDelay = 180 + (esp_random() % 240);
                    }
                    break;
                case MOOD_BURST:
                    intensity = 0.78f + randUnit() * 0.22f;
                    nextDelay = 90 + (esp_random() % 120);
                    break;
                case MOOD_SCATTER:
                    // Snappy polyrhythmic accents across frequency bands
                    intensity = 0.68f + randUnit() * 0.32f;
                    nextDelay = 140 + (esp_random() % 220);
                    break;
            }
        }

        if (intensity > 0.01f) {
            simBeatEnergy = intensity;
            simPeakAmplitude = 1500.0f + intensity * 4500.0f;

            // Scatter spikes 2-3 random bands sharply; other moods drive bass + lively upper accents
            if (simMood == MOOD_SCATTER) {
                int focusBand = esp_random() % 7;
                int secondBand = (focusBand + 2 + (esp_random() % 4)) % 7;
                for (int i = 0; i < 7; i++) {
                    if (i == focusBand) {
                        simBandTargets[i] = intensity;
                    } else if (i == secondBand) {
                        simBandTargets[i] = 0.55f + randUnit() * 0.45f;
                    } else {
                        simBandTargets[i] = 0.15f + randUnit() * 0.28f;
                    }
                }
            } else {
                simBandTargets[0] = fminf(1.0f, intensity * (0.82f + randUnit() * 0.25f));
                simBandTargets[1] = fminf(1.0f, intensity * (0.68f + randUnit() * 0.35f));
                // Accent two upper bands so spectrum and ripples feel rich and energetic
                int accent1 = 2 + (esp_random() % 5);
                int accent2 = 2 + (esp_random() % 5);
                simBandTargets[accent1] = fminf(1.0f, 0.50f + intensity * randUnit() * 0.55f);
                simBandTargets[accent2] = fminf(1.0f, 0.40f + intensity * randUnit() * 0.55f);
            }
        }
        simNextBeatMs = now + nextDelay;
    } else {
        // Organic decay between beats while maintaining a lively musical floor
        float energyDecay = (simMood == MOOD_BURST) ? 0.91f :
                            (simMood == MOOD_LULL)  ? 0.85f : 0.88f;
        simBeatEnergy *= energyDecay;
        float quietFloor = (simMood == MOOD_LULL)    ? 350.0f :
                           (simMood == MOOD_SCATTER) ? 550.0f :
                           (simMood == MOOD_BURST)   ? 1050.0f : 700.0f;
        simPeakAmplitude = simPeakAmplitude * 0.86f + quietFloor * 0.14f;
    }

    // Envelope with snappy attack and smooth musical sustain
    if (simPeakAmplitude > simVolumeEnvelope) {
        simVolumeEnvelope = simVolumeEnvelope * 0.30f + simPeakAmplitude * 0.70f;
    } else {
        float decay = (simMood == MOOD_LULL) ? 0.88f : 0.92f;
        simVolumeEnvelope = simVolumeEnvelope * decay + simPeakAmplitude * (1.0f - decay);
    }

    // 2. Brisk, independently dancing 7 frequency bands
    for (int i = 0; i < 7; i++) {
        if (now >= simBandNextChange[i]) {
            uint32_t roll = esp_random() % 100;
            if (simMood == MOOD_LULL) {
                simBandTargets[i] = (roll < 45) ? (0.28f + randUnit() * 0.35f) : (0.10f + randUnit() * 0.16f);
                simBandNextChange[i] = now + 130 + (esp_random() % 200);
            } else if (simMood == MOOD_SCATTER) {
                simBandTargets[i] = (roll < 40) ? (0.58f + randUnit() * 0.42f) : (0.16f + randUnit() * 0.24f);
                simBandNextChange[i] = now + 90 + (esp_random() % 180);
            } else if (simMood == MOOD_BURST) {
                simBandTargets[i] = (roll < 75) ? (0.48f + randUnit() * 0.52f) : (0.26f + randUnit() * 0.30f);
                simBandNextChange[i] = now + 55 + (esp_random() % 110);
            } else { // MOOD_GROOVE
                simBandTargets[i] = (roll < 60) ? (0.38f + randUnit() * 0.62f) : (0.20f + randUnit() * 0.26f);
                simBandNextChange[i] = now + 80 + (esp_random() % 160);
            }
        }
        float target = simBandTargets[i];
        if (i <= 1 && simBeatEnergy > 0.20f) {
            target = fmaxf(target, simBeatEnergy);
        }
        float alpha = (target > simFrequencyBands[i]) ? 0.55f : 0.22f;
        simFrequencyBands[i] += (target - simFrequencyBands[i]) * alpha;
    }

    // 3. Lively morphing waveform
    if (now >= simNextWaveMorphMs) {
        simWaveFreq1 = 0.05f + randUnit() * 0.11f;
        simWaveFreq2 = 0.13f + randUnit() * 0.19f;
        simWaveFreq3 = 0.26f + randUnit() * 0.30f;
        simWaveMix1 = 0.30f + randUnit() * 0.50f;
        simWaveMix2 = 0.15f + randUnit() * 0.40f;
        simWaveMix3 = 0.10f + randUnit() * 0.35f;
        float sum = simWaveMix1 + simWaveMix2 + simWaveMix3;
        simWaveMix1 /= sum;
        simWaveMix2 /= sum;
        simWaveMix3 /= sum;
        // Occasional phase jump so waveform stays fresh and organic
        if ((esp_random() % 100) < 45) {
            simWavePhase += randUnit() * 6.283185f;
        }
        simNextWaveMorphMs = now + 260 + (esp_random() % 480);
    }
    simWavePhase += 0.15f + simBeatEnergy * 0.48f;
    if (simWavePhase > 6283.185f) simWavePhase -= 6283.185f;

    // Fast integer-LUT waveform synthesis (zero software sinf/cosf/esp_random inside the
    // 256-sample loop so single-core no-FPU ESP32-C3 runs Animated mode at full 60 FPS)
    const float RAD_TO_Q8 = 40.743665f * 256.0f; // 256 steps per 2*PI in 8.8 fixed point
    uint16_t step1 = (uint16_t)(simWaveFreq1 * RAD_TO_Q8);
    uint16_t step2 = (uint16_t)(simWaveFreq2 * RAD_TO_Q8);
    uint16_t step3 = (uint16_t)(simWaveFreq3 * RAD_TO_Q8);
    uint16_t acc1  = (uint16_t)(int32_t)(simWavePhase * RAD_TO_Q8);
    uint16_t acc2  = (uint16_t)(int32_t)(-simWavePhase * 1.4f * RAD_TO_Q8);
    uint16_t acc3  = (uint16_t)(int32_t)((simWavePhase * 0.8f * 40.743665f + 64.0f) * 256.0f);

    int32_t m1 = (int32_t)(simWaveMix1 * 256.0f);
    int32_t m2 = (int32_t)(simWaveMix2 * 256.0f);
    int32_t m3 = (int32_t)(simWaveMix3 * 256.0f);

    float waveAmp = simPeakAmplitude * 0.75f;
    float waveScale = waveAmp * (1.0f / (128.0f * 256.0f));
    float jitterScale = (simBeatEnergy > 0.6f) ? (waveAmp * 0.22f * (1.0f / 32768.0f)) : 0.0f;
    static uint32_t fastRng = 0x13579BDFu;

    for (uint16_t i = 0; i < I2S_BUFFER_SIZE; i++) {
        int32_t s1 = (int32_t)sin8((uint8_t)(acc1 >> 8)) - 128;
        int32_t s2 = (int32_t)sin8((uint8_t)(acc2 >> 8)) - 128;
        int32_t s3 = (int32_t)sin8((uint8_t)(acc3 >> 8)) - 128;
        acc1 += step1;
        acc2 += step2;
        acc3 += step3;

        float sample = (float)(m1 * s1 + m2 * s2 + m3 * s3) * waveScale;
        if (jitterScale > 0.0f) {
            fastRng ^= fastRng << 13;
            fastRng ^= fastRng >> 17;
            fastRng ^= fastRng << 5;
            sample += (float)((int16_t)(fastRng & 0xFFFF)) * jitterScale;
        }
        simAudioBuffer[i] = sample;
    }
}

} // namespace AudioProcessor
