#version 450
#extension GL_GOOGLE_include_directive : require

// One pixel of a river of a round body, see `water-round.glsl`.

#define WATER_ROUND
#define WATER_ROUND_RIVER
#include "water-surface-main.glsl"
