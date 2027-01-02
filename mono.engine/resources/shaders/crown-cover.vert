#version 450
#extension GL_GOOGLE_include_directive : require

// One plant from above, as the two discs its crown shades, for the map of
// `crown-sky.glsl`.
#include "crown-frame.glsl"
#include "foliage-common.glsl"

layout(set = 0, binding = 0, std430) readonly buffer Plants { FoliagePlant rows[]; } plants;
layout(set = 1, binding = 0) uniform Cover {
	// As `CrownSky` takes it.
	CrownFrame Frame;
	// Of the field. In w metres of one and a half texels.
	vec4 Position;
	vec4 Rotation;
	// Middle of the crown and half its height.
	vec4 Crown;
	// Radius and thickness straight down, then on a slant.
	vec4 Discs;
	// The first plant.
	uvec4 Range;
} cover;

layout(location = 0) out vec4 outAt;
layout(location = 1) flat out vec4 outCrown;

void main() {
	FoliagePlant plant = plants.rows[cover.Range.x + gl_InstanceIndex];
	float scale = plant.PositionScale.w;
	vec3 middle = cover.Position.xyz + FoliageTurn(cover.Rotation, plant.PositionScale.xyz +
		FoliageTurn(FoliageRotation(plant.Packed), cover.Crown.xyz * scale));
	middle = CrownPlace(cover.Frame, middle);
	// A disc smaller than the map can show is drawn wider and thinner.
	vec2 reach = cover.Discs.xz * scale;
	vec2 grown = max(reach, vec2(cover.Position.w));
	vec2 corner = vec2(gl_VertexIndex == 1 || gl_VertexIndex > 3 ? 1.0 : -1.0,
		gl_VertexIndex == 2 || gl_VertexIndex == 3 || gl_VertexIndex == 5 ? 1.0 : -1.0);
	float side = max(grown.x, grown.y);
	outAt = vec4(corner * side / grown.x, corner * side / grown.y);
	outCrown = vec4(cover.Discs.yw * (reach * reach) / (grown * grown),
		middle.y - cover.Frame.Window.w, cover.Crown.w * scale);
	vec2 at = (middle.xz + corner * side - cover.Frame.Window.xy) * cover.Frame.Window.z;
	gl_Position = vec4(at.x * 2.0 - 1.0, 1.0 - at.y * 2.0, 0.0, 1.0);
}
