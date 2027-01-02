#version 450
#extension GL_GOOGLE_include_directive : require

// A plant's impostor's motion, on the plane its corners stand on.
#define IMPOSTOR_PLANE
#include "impostor-velocity-main.glsl"
