#version 450
#extension GL_GOOGLE_include_directive : require

// The colour a clear thing gives what is seen through it in a picture from another place than the
// eye's: a mirror, a capture, the far side of a wormhole. Those have no image of what all glass
// takes, so each thing multiplies what is drawn behind it, right before it is drawn itself.
// `EyeTint::Behind`.

#define GLASS_BEHIND
#include "eye-tint.glsl"
