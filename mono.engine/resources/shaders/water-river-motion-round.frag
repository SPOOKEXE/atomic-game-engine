#version 450
#extension GL_GOOGLE_include_directive : require

// How the water of a river of a round body moved over the picture, see `water-round.glsl`.

#define WATER_ROUND
#define WATER_ROUND_RIVER
#include "water-motion-main.glsl"
