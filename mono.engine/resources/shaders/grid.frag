#version 450
#extension GL_GOOGLE_include_directive : require

// The ground grid, drawn as a plane rather than as lines.
//
// **A fullscreen triangle that finds the ground for itself.** Every pixel casts
// its own ray through the inverse view-projection, intersects `y = 0`, and asks
// whether that world point is on a grid line. There is no vertex buffer, no
// line list, and nothing to upload when the camera moves.
//
// **An overlay, not a surface.** The pipeline has no depth test, so the grid
// draws over every opaque part. A baseplate at the ground plane would
// otherwise hide the grid exactly where the editor needs it.
//
// **The line width is a screen-space width, from `fwidth`.** A grid drawn as
// world-space quads is a pixel wide near the camera and a fifth of one at the
// horizon, which aliases into a shimmering mess. Dividing the distance to the
// nearest line by its own screen derivative gives a line that is the same
// weight everywhere and fades out on its own when the cells become smaller than
// a pixel - which is the analytic form of a mip chain and needs no texture.

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

#include "grid.glsl"

void main() {
	vec4 colour;
	if (!EvaluateGroundGrid(inUv, colour)) discard;
	outColour = colour;
}
