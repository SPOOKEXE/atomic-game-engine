#version 450
#extension GL_GOOGLE_include_directive : require

// One pixel of a river of a round body in a mirror or a doorway, see `water-round.glsl`.

#define WATER_ROUND
#define WATER_ROUND_RIVER
#include "water-picture-main.glsl"
