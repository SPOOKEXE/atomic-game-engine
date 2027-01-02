#version 450
#extension GL_GOOGLE_include_directive : require

// How the water of a sea or a lake of a round body moved, see `water-round.glsl`.

#define WATER_ROUND
#define WATER_ROUND_MOUTHS
#define WATER_MOUTHS_LEAVE
#include "water-motion-main.glsl"
