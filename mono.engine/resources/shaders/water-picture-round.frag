#version 450
#extension GL_GOOGLE_include_directive : require

// A sea or a lake of a round body in a mirror's or a doorway's picture, see `water-round.glsl`.

#define WATER_ROUND
#define WATER_ROUND_MOUTHS
#define WATER_MOUTHS_LEAVE
#include "water-picture-main.glsl"
