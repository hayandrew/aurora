#ifndef VISUALIZERS_H
#define VISUALIZERS_H

#include <Arduino.h>
#include <FastLED.h>
#include "project_config.h"

// Global LED buffer and serpentine indexing helper exposed to visualizers
extern CRGB leds[NUM_LEDS];
uint16_t getLEDIndex(uint8_t x, uint8_t y);

void drawDiagnosticHeart();
void drawSpectrumLinear();
void drawSoundRipples();
void drawNoise();
void drawRainbowWave();
void drawFirePortal();
void drawDigitalRain();
void drawPulsingTunnel();
void drawMarioRun();
void drawLavaLamp();
void drawAudioParticles();
void drawWhiteWaveform();
void drawSubscribe();
void drawClock();
void drawFireplace();
void drawEyes();
void drawStarfield();
void drawAnalogClock();
void drawFireworks();
void drawSparkles();
void drawSnow();
void drawOrbitClock();
void drawAmbientClock();
void drawBinaryClock();
void drawBorderClock();
void drawHeroWalk();
void drawPrideFlag();
void drawBioluminescence();
void drawSingleCell();
void drawDancingBears();
void drawPhishLogo();
void drawGhostSmoke();
void drawEventHorizon();
void drawLiquidSpectrum();
void drawTheAbyss();
void drawRockyLips();
void drawOnePiece();
void drawBlocks();
void drawTeslaCoil();
void drawCountdown();
void drawHedgehog();
void drawBouncyBall();
void drawSpotlights();
void drawPong();
void drawGoldenRelic();
void drawMoonRose();

#endif // VISUALIZERS_H
