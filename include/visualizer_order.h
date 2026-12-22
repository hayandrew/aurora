#ifndef VISUALIZER_ORDER_H
#define VISUALIZER_ORDER_H

#include "led_manager.h"

// Default display, stepper, and Auto-Cycle order for visualizers.
// Reorder the lines below to change the built-in default order.
// (Clock faces are managed separately and any unlisted non-clock visualizer is appended automatically.)
static const VisualizerMode DEFAULT_VISUALIZER_ORDER[] = {
    MODE_SNOW,
    MODE_BLOCKS,
    MODE_BIOLUMINESCENCE,
    MODE_HERO_WALK,
    MODE_SPARKLES,
    MODE_FIREWORKS,
    MODE_STARFIELD,
    MODE_FIREPLACE,
    MODE_LAVA_LAMP,
    MODE_THE_ABYSS,
    MODE_EVENT_HORIZON,
    MODE_SOUND_RIPPLES,
    MODE_PULSING_TUNNEL,
    MODE_GHOST_SMOKE,
    MODE_MARIO_RUN,
    MODE_AUDIO_PARTICLES,
    MODE_SPECTRUM_LINEAR,
    MODE_DIGITAL_RAIN,
    MODE_WHITE_WAVEFORM,
    MODE_LIQUID_SPECTRUM,
    MODE_RAINBOW_WAVE,
    MODE_ROCKY_LIPS,
    MODE_EYES,
    MODE_SINGLE_CELL,
    MODE_PHISH_LOGO,
    MODE_DANCING_BEARS,
    MODE_ONE_PIECE,
    MODE_PRIDE_FLAG,
    MODE_DIAGNOSTIC_HEART,
    MODE_TESLA_COIL,
    MODE_HEDGEHOG,
    MODE_BOUNCY_BALL,
    MODE_SPOTLIGHTS,
    MODE_PONG,
    MODE_GOLDEN_RELIC,
    MODE_MOON_ROSE,
    MODE_NOISE,
    MODE_FIRE_PORTAL,
};

static constexpr uint8_t DEFAULT_VISUALIZER_ORDER_COUNT =
    (uint8_t)(sizeof(DEFAULT_VISUALIZER_ORDER) / sizeof(DEFAULT_VISUALIZER_ORDER[0]));

#endif // VISUALIZER_ORDER_H
