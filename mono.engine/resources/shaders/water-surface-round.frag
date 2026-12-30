#version 450
#extension GL_GOOGLE_include_directive : require

// One pixel of a sea or a lake of a round body, see `water-round.glsl`.

#define WATER_ROUND
#include "water-surface-main.glsl"
