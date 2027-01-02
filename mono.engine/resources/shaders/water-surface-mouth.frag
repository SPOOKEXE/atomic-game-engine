#version 450
#extension GL_GOOGLE_include_directive : require

// One pixel of a sea or a lake of a round body with the mouths of rivers on the picture, see
// `water-mouth.glsl`. Apart from the one without them, for flow and foam make all of the water dearer.

#define WATER_ROUND
#define WATER_ROUND_MOUTHS
#include "water-surface-main.glsl"
