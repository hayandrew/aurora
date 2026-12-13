#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>



// 16. Audio Particles (Rising twinkling firefly particles: sparse & calm when quiet,
// bursting rapidly with double-spawns and faster twinkle cycling on sound)
struct Particle {
    float x, y;
    float vx, vy;
    uint8_t hue;
    float life;         // 0.0 to 1.0
    float twinklePhase; // 0.0 to 1.0 sawtooth/triangle twinkle cycle
    bool active;
};

const int MAX_PARTICLES = 25;
static Particle particles[MAX_PARTICLES];

static float getAnimatedParticleTempo() {
    static unsigned long lastMs = 0;
    static unsigned long nextTargetMs = 0;
    static float tempo = 0.72f;
    static float targetTempo = 0.72f;

    unsigned long now = millis();
    float dt = (lastMs == 0) ? 0.016f : (float)(now - lastMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastMs = now;

    if (now >= nextTargetMs) {
        float r = (float)(esp_random() & 0xFFFF) / 65535.0f;
        targetTempo = 0.38f + r * 0.62f; // 38% .. 100% of max Animated speed
        nextTargetMs = now + 2600 + (esp_random() % 3800);
    }
    tempo += (targetTempo - tempo) * min(1.0f, dt * 0.70f);
    return tempo;
}

static void spawnParticle(float mids, float treble, float energy, bool anywhereY) {
    for (int i = 0; i < MAX_PARTICLES; i++) {
        if (!particles[i].active) {
            particles[i].active = true;
            particles[i].x = random(0, MATRIX_WIDTH * 10) / 10.0f;
            particles[i].y = anywhereY ? (random(0, (MATRIX_HEIGHT / 2) * 10) / 10.0f) : 0.0f;
            particles[i].vy = 0.10f + mids * 0.24f + energy * 0.12f + (random(0, 80) / 1000.0f);
            particles[i].vx = (random(-100, 100) / 320.0f) * (1.0f + treble * 1.4f);
            particles[i].hue = (uint8_t)(random8(10, 45) + treble * 130);
            particles[i].life = 1.0f;
            particles[i].twinklePhase = (float)random8() / 255.0f;
            break;
        }
    }
}

void drawAudioParticles() {
    static unsigned long lastFrameMs = 0;
    static unsigned long nextSpawnMs = 0;
    static float smoothEnergy = 0.0f;

    unsigned long now = millis();
    float dt = (lastFrameMs == 0) ? 0.016f : (float)(now - lastFrameMs) * 0.001f;
    if (dt < 0.001f || dt > 0.10f) dt = 0.016f;
    lastFrameMs = now;

    bool animated = LEDManager::isAnimatedMode();
    float tempo = animated ? getAnimatedParticleTempo() : 1.0f;

    float* bands = AudioProcessor::getFrequencyBands();
    float bass = max(bands[0], bands[1]);
    float mids = (bands[2] + bands[3] + bands[4]) / 3.0f;
    float treble = max(bands[5], bands[6]);

    float audioPulse = 0.0f;
    if (!animated) {
        float envNorm = constrain(AudioProcessor::getVolumeEnvelope() / 1600.0f, 0.0f, 1.0f);
        float rawEnergy = constrain(max(bass, treble) * 0.60f + envNorm * 0.45f, 0.0f, 1.0f);
        if (rawEnergy > smoothEnergy) {
            smoothEnergy = smoothEnergy * 0.45f + rawEnergy * 0.55f;
        } else {
            smoothEnergy = smoothEnergy * 0.88f + rawEnergy * 0.12f;
        }
        audioPulse = smoothEnergy;
    } else {
        smoothEnergy *= 0.92f;
    }

    // Calm slow drift when quiet in Sound mode, surging rapidly on sound
    float speedScale = animated ? (0.35f * tempo) : (0.28f + audioPulse * 1.15f);
    float twinkleRate = animated ? (2.2f * tempo) : (1.8f + audioPulse * 7.5f);

    // Fade existing frame proportionally to particle speed to preserve clean trails
    uint8_t fadeAmt = animated
        ? (uint8_t)constrain((int)roundf(28.0f * tempo), 12, 28)
        : (uint8_t)constrain((int)roundf(22.0f + audioPulse * 68.0f), 20, 90);
    for (int i = 0; i < NUM_LEDS; i++) {
        leds[i].fadeToBlackBy(fadeAmt);
    }

    int activeCount = 0;
    for (int i = 0; i < MAX_PARTICLES; i++) {
        if (particles[i].active) activeCount++;
    }

    // Spawn logic:
    // - Sound mode: sparse calm twinkles when quiet (3 active), bursting rapidly with double-spawns on sound
    // - Animated mode: autonomous gentle rising fireflies
    if (animated) {
        if (bass > 0.4f && now >= nextSpawnMs) {
            int spawns = (bass > 0.75f) ? 2 : 1;
            for (int s = 0; s < spawns; s++) {
                spawnParticle(mids, treble, 0.35f, false);
            }
            nextSpawnMs = now + (unsigned long)(228.0f / tempo);
        }
    } else {
        int desiredMax = 8 + (int)(audioPulse * (float)(MAX_PARTICLES - 8));
        if (desiredMax > MAX_PARTICLES) desiredMax = MAX_PARTICLES;

        if (now >= nextSpawnMs && activeCount < desiredMax) {
            spawnParticle(mids, treble, audioPulse, audioPulse < 0.15f);
            activeCount++;
            // Double-spawn burst on loud sound hits
            if (audioPulse > 0.50f && activeCount < desiredMax) {
                spawnParticle(mids, treble, audioPulse, false);
                activeCount++;
            }
            unsigned long minDelay = (unsigned long)max(50.0f, 240.0f - audioPulse * 190.0f);
            unsigned long maxDelay = (unsigned long)max((float)minDelay + 45.0f, 460.0f - audioPulse * 350.0f);
            nextSpawnMs = now + (unsigned long)random((long)minDelay, (long)maxDelay);
        } else if (activeCount < 8 && now >= nextSpawnMs) {
            spawnParticle(mids, treble, audioPulse, true);
            nextSpawnMs = now + 160;
        }
    }

    bool fullColor = LEDManager::isActiveFullColor();
    uint8_t customHue = LEDManager::getActiveHue();

    // Update and draw active particles
    for (int i = 0; i < MAX_PARTICLES; i++) {
        if (particles[i].active) {
            particles[i].x += particles[i].vx * speedScale;
            particles[i].y += particles[i].vy * speedScale;

            // Gentle wandering
            particles[i].vx += (random(-50, 50) / 1000.0f) * speedScale;
            if (particles[i].x < 0) {
                particles[i].x = 0;
                particles[i].vx *= -1;
            } else if (particles[i].x >= MATRIX_WIDTH) {
                particles[i].x = MATRIX_WIDTH - 1;
                particles[i].vx *= -1;
            }

            // Advance twinkle cycle (faster with sound)
            particles[i].twinklePhase += twinkleRate * dt;
            if (particles[i].twinklePhase >= 1.0f) particles[i].twinklePhase -= 1.0f;

            // Reduce life proportionally to movement speed
            particles[i].life -= (0.014f + (1.0f - particles[i].vy) * 0.004f) * speedScale;

            if (particles[i].y >= MATRIX_HEIGHT || particles[i].life <= 0.0f) {
                particles[i].active = false;
                continue;
            }

            // Fast triangle-wave twinkle modulation (zero trig for ESP32-C3)
            float tri = 1.0f - fabsf(particles[i].twinklePhase * 2.0f - 1.0f);
            float twinkle = 0.48f + 0.52f * tri;

            int px = (int)roundf(particles[i].x);
            int py = (int)roundf(particles[i].y);
            if (px >= 0 && px < MATRIX_WIDTH && py >= 0 && py < MATRIX_HEIGHT) {
                uint16_t idx = getLEDIndex(px, py);
                uint8_t bri = (uint8_t)constrain((int)(particles[i].life * twinkle * 255.0f), 0, 255);
                uint8_t drawHue = fullColor ? particles[i].hue : customHue;
                leds[idx] = CHSV(drawHue, 240, bri);
            }
        }
    }
}
