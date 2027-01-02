// The balls that show what baked probes hold. `ProbeOrbs.cpp` fills the block for both stages. Before this,
// define ORB_SET, the set of the block.

#include "projection.glsl"

layout(set = ORB_SET, binding = 0, std140) uniform ProbeOrbs {
	mat4 ViewProjection;
	// xyz the eye, w a ball's radius.
	vec4 Eye;
	// xyz the place of the first ball, w which kind: 0 without a picture, 1 a `LightProbeVolume`, 2 a
	// `ReflectionProbe`.
	vec4 First;
	// xyz the way to the next ball along each side, w how many there are.
	vec4 Across, Up, Along;
	// xyz the eye, in balls from the first. w unused.
	vec4 EyeAt;
	// xy one texel of the picture. Light probes: z the probes in one row. Reflections: z the ways along
	// the sharp square.
	vec4 Picture;
	// xyz what stands for the sky, w how strong the light is.
	vec4 Sky;
	// xy depth texels per target pixel, z 1 when there is a depth to test.
	vec4 Depth;
} orbs;
