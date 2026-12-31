#version 450
#extension GL_GOOGLE_include_directive : require

// A plant past its last mesh, as its impostor's square.
#include "foliage-common.glsl"
#define FOLIAGE_UPRIGHT 1
#include "foliage-plant.glsl"
#include "impostor-square.glsl"

// Where a squeezed point is in the crown's ball: times the first, plus the second,
// whose last is how fast light fades there. Then the way to the sun.
layout(location = 10) flat out vec3 outCrownScale;
layout(location = 11) flat out vec4 outCrownShift;
layout(location = 12) flat out vec3 outCrownShrink;
layout(location = 13) flat out vec3 outCrownSun;

// A baked point is the middle of many leaves, and light fades faster to the middle
// of them than it does to each on average. Measured where a mesh turns into its
// impostor, on a test tree, a Beech and a Palm with the sun on three sides: of 0.6 to
// 1.1 this has the least step, 14% at worst. Birch and Meadow Grass say nothing about
// it, as `AcceptsImpostor` turns theirs down.
const float CROWN_AVERAGED = 0.8;

vec4 FoliageCompose(vec4 a, vec4 b) {
	return vec4(a.w * b.xyz + b.w * a.xyz + cross(a.xyz, b.xyz), a.w * b.w - dot(a.xyz, b.xyz));
}

void main() {
	uvec2 row = visible.rows[gl_InstanceIndex];
	FoliagePlant plant = plants.rows[row.x];
	FoliageBatch batch = batches.rows[row.y & FOLIAGE_BATCH_MASK];
	FoliageSpecies kind = species.rows[batch.Range.z];
	float scale = plant.PositionScale.w;
	vec3 root = batch.Position.xyz + FoliageTurn(batch.Rotation, plant.PositionScale.xyz);
	vec3 still = PlaceImpostor(root, FoliageCompose(batch.Rotation, FoliageRotation(plant.Packed)), vec3(scale));
	outCrownScale = look.Half.xyz * kind.Shrink.xyz;
	outCrownShift = vec4((look.Centre.xyz - kind.Crown.xyz) * kind.Shrink.xyz, kind.Crown.w * CROWN_AVERAGED);
	outCrownShrink = kind.Shrink.xyz;
	outCrownSun = FoliageWithin(batch.Rotation, FoliageRotation(plant.Packed), frame.Sun.xyz);
	outTint = unpackUnorm4x8(plant.Packed.z).rgb;
	outFade = row.y >> 20u;
	outLabels = uvec3(0u);
	// The square leans as the crown does. A leaf's own shake is lost.
	vec2 wind = unpackUnorm2x16(plant.Packed.w);
	vec3 sway = vec3(FoliageOwnSway(kind, root, still, scale, 0.0).x, 0.0, 0.0);
	outLean = FoliageLean(kind, sway, root, still, scale, wind.x, wind.y, frame.Wind, frame.Clock, 0.0);
	vec3 world = still + outLean;
	gl_Position = ProjectImpostorPlane(frame.ViewProjection, world);
}
