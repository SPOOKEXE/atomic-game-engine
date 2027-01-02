#version 450
#extension GL_GOOGLE_include_directive : require

// What one surface of a clear thing takes of what is seen through it, in nepers.
// `nodes/EyeTint.cpp` adds them up over the picture, and `surface-shading.glsl` colours what lies
// behind the nearest of them. Only the way before the first solid thing counts.
// Alpha keeps how near the first one with a colour is, as `LesserNearer` has it.

#include "eye-tint.glsl"
