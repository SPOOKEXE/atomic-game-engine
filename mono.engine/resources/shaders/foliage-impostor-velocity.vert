#version 450
#extension GL_GOOGLE_include_directive : require

// A plant's impostor again, for the `velocity` node: where the wind has it and
// where it had it last frame.
layout(set = 1, binding = 2) uniform Motion {
	// `Frame`'s, as they were last frame.
	vec4 Wind;
	vec4 Clock;
} motion;

#include "foliage-common.glsl"
#define FOLIAGE_UPRIGHT 1
#include "foliage-plant.glsl"
#include "impostor-square.glsl"
#include "impostor-before.glsl"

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
	outTint = unpackUnorm4x8(plant.Packed.z).rgb;
	outFade = row.y >> 20u;
	outLabels = uvec3(0u);
	// The square leans as the crown does. A leaf's own shake is lost.
	vec2 wind = unpackUnorm2x16(plant.Packed.w);
	FoliageGround ground = FoliageGroundAt(root, frame.Clock);
	vec3 sway = vec3(FoliageOwnSway(kind, root, still, scale, 0.0).x, 0.0, 0.0);
	outLean = FoliageLean(kind, ground, sway, root, still, scale, wind.x, wind.y, frame.Wind, frame.Clock, 0.0);
	vec3 world = still + outLean;
	PlaceImpostorBefore(root, outTurn, vec3(scale));
	if (frame.Ball.w <= 0.0) ground.At = root.xz + motion.Clock.yz;
	outBeforeLean =
		FoliageLean(kind, ground, sway, root, still, scale, wind.x, wind.y, motion.Wind, motion.Clock, 0.0);
	gl_Position = ProjectImpostorPlane(frame.ViewProjection, world);
}
