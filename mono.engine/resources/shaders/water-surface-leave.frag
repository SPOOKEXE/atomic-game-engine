#version 450
#extension GL_GOOGLE_include_directive : require

// `water-surface-mouth.frag` for a lake that a river runs out of on the picture. How the lake ends there costs all of it.

#define WATER_ROUND
#define WATER_ROUND_MOUTHS
#define WATER_MOUTHS_LEAVE
#include "water-surface-main.glsl"
