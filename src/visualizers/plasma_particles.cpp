#include "visualizers.h"
#include "led_manager.h"
#include "audio_processor.h"
#include "project_config.h"
#include <FastLED.h>



// 16. Audio Particles (Fireflies rising from bottom of matrix, reacting to audio)
struct Particle {
    float x, y;
    float vx, vy;
    uint8_t hue;
    float life; // 0.0 to 1.0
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

void drawAudioParticles() {
    bool animated = LEDManager::isAnimatedMode();
    float tempo = animated ? getAnimatedParticleTempo() : 1.0f;
    float speedScale = animated ? (0.35f * tempo) : 1.0f;

    // Fade the existing frame proportionally to particle speed to preserve graceful trails
    uint8_t fadeAmt = animated ? (uint8_t)constrain((int)roundf(28.0f * tempo), 12, 28) : 80;
    for (int i = 0; i < NUM_LEDS; i++) {
        leds[i].fadeToBlackBy(fadeAmt);
    }

    float* bands = AudioProcessor::getFrequencyBands();
    float bass = max(bands[0], bands[1]);
    float mids = (bands[2] + bands[3] + bands[4]) / 3.0f;
    float treble = max(bands[5], bands[6]);

    // Spawn new particles based on bass beat
    // Higher bass = higher probability to spawn, and spawns more particles
    static unsigned long lastSpawn = 0;
    unsigned long now = millis();
    unsigned long spawnInterval = animated ? (unsigned long)(228.0f / tempo) : 80;
    if (bass > 0.4f && (now - lastSpawn > spawnInterval)) {
        lastSpawn = now;
        // Find an inactive particle
        int spawns = (bass > 0.75f) ? 2 : 1;
        for (int s = 0; s < spawns; s++) {
            for (int i = 0; i < MAX_PARTICLES; i++) {
                if (!particles[i].active) {
                    particles[i].active = true;
                    particles[i].x = random(0, MATRIX_WIDTH * 10) / 10.0f;
                    particles[i].y = 0.0f; // Start at the bottom
                    // velocity: rise speed driven partly by mids
                    particles[i].vy = 0.12f + mids * 0.25f + (random(0, 100) / 1000.0f);
                    // horizontal drift driven by treble
                    particles[i].vx = (random(-100, 100) / 300.0f) * (1.0f + treble * 1.5f);
                    // color matches the beat (low frequencies are warm, higher frequencies make them purple/blue)
                    particles[i].hue = (uint8_t)(random8(10, 45) + treble * 120);
                    particles[i].life = 1.0f;
                    break;
                }
            }
        }
    }

    // Update and draw active particles
    for (int i = 0; i < MAX_PARTICLES; i++) {
        if (particles[i].active) {
            // Apply velocities (65% slower in Animated mode)
            particles[i].x += particles[i].vx * speedScale;
            particles[i].y += particles[i].vy * speedScale;

            // Add slight random wandering
            particles[i].vx += (random(-50, 50) / 1000.0f) * speedScale;
            // Constrain x within screen boundaries with bounce
            if (particles[i].x < 0) {
                particles[i].x = 0;
                particles[i].vx *= -1;
            } else if (particles[i].x >= MATRIX_WIDTH) {
                particles[i].x = MATRIX_WIDTH - 1;
                particles[i].vx *= -1;
            }

            // Reduce life proportionally so particles still rise cleanly across the matrix
            particles[i].life -= (0.015f + (1.0f - particles[i].vy) * 0.005f) * speedScale;

            // Deactivate if out of bounds or dead
            if (particles[i].y >= MATRIX_HEIGHT || particles[i].life <= 0.0f) {
                particles[i].active = false;
                continue;
            }

            // Draw particle onto the led buffer
            int px = (int)roundf(particles[i].x);
            int py = (int)roundf(particles[i].y);
            if (px >= 0 && px < MATRIX_WIDTH && py >= 0 && py < MATRIX_HEIGHT) {
                uint16_t idx = getLEDIndex(px, py);
                uint8_t bri = (uint8_t)(particles[i].life * 255.0f);
                uint8_t drawHue = LEDManager::isActiveFullColor() ? particles[i].hue : LEDManager::getActiveHue();
                leds[idx] = CHSV(drawHue, 240, bri);
            }
        }
    }
}
