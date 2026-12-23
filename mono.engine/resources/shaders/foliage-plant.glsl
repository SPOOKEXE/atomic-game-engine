// Where a plant's vertex stands, bent by the wind. The colour and shadow passes
// share it, so a shadow sways with its plant.
//
// The wind is one direction and speed for the view, from the weather at its eye.
// Gusts are waves that travel with it, so a forest ripples rather than nodding
// together.
//
// A mesh whose vertices carry their own sway moves by that. Any other leans with
// the square of its height and shakes with its reach from the trunk.
#include "editable-attributes.glsl"
#include "foliage-paint.glsl"
#include "crown-shade.glsl"

layout(set = 0, binding = 0, std430) readonly buffer Visible { uvec2 rows[]; } visible;
layout(set = 0, binding = 1, std430) readonly buffer Batches { FoliageBatch rows[]; } batches;
layout(set = 0, binding = 2, std430) readonly buffer Species { FoliageSpecies rows[]; } species;
layout(set = 0, binding = 3, std430) readonly buffer Plants { FoliagePlant rows[]; } plants;
layout(set = 1, binding = 0) uniform Frame {
	mat4 ViewProjection;
	// Unit direction, and the speed over 10 m/s.
	vec4 Wind;
	// Seconds, then where the field of gusts starts: the world's own origin, so
	// it stays put when the renderer's moves.
	vec4 Clock;
	// A unit vector to the sun.
	vec4 Sun;
} frame;

struct FoliageVertex {
	vec3 World;
	vec3 Normal;
	// Linear with the tint in it, and how open the vertex is to the sky.
	vec4 Colour;
	// The share that lets light through.
	float Leaf;
	// The share of the sun the rest of its plant takes. Nought at every corner is
	// nought between them too, where one may come out a hair less.
	float Shaded;
	uint Fade;
#ifdef FOLIAGE_MOTION
	// Where the wind had it last frame.
	vec3 Before;
#endif
};

// The species' own sway, for a mesh that brings none.
vec3 FoliageOwnSway(FoliageSpecies kind, vec3 root, vec3 still, float scale, float reach) {
	float up = clamp((still.y - root.y) / max(kind.Shape.x * scale, 0.01), 0.0, 1.3);
	return vec3(kind.Wind.x * up * up, kind.Wind.y * clamp(reach / max(kind.Shape.y, 0.01), 0.0, 1.0), 0.0);
}

// `sway` is how far this point leans and shakes in a wind of 10 m/s, in metres
// at scale one, and where in its shake it starts, in turns.
//
// `wind` and `clock` are laid out as in `Frame`.
vec3 FoliageLean(FoliageSpecies kind, vec3 sway, vec3 root, vec3 still, float scale, float weight, float phase, vec4 wind, vec4 clock) {
	float speed = wind.w;
	if (speed <= 0.0 || weight <= 0.0) return still;
	float height = max(kind.Shape.x * scale, 0.01);
	vec2 along = wind.xz;
	vec2 at = root.xz + clock.yz;
	float ahead = dot(at, along), across = dot(at, vec2(-along.y, along.x));
	float seconds = clock.x;
	float gust = 0.55 + 0.30 * sin(ahead * 0.055 - seconds * (0.5 + speed * 0.9) + 0.9 * sin(across * 0.031)) +
				 0.15 * sin(ahead * 0.21 - seconds * 2.3 + across * 0.13);
	// A tall plant sways slowly.
	float beat = seconds * 3.4 / sqrt(max(height * 0.25, 0.3)) + phase * 6.2831853;
	float lean = sway.x * scale * speed * weight;
	vec3 moved = wind.xyz * (gust + 0.25 * sin(beat)) + vec3(-along.y, 0.0, along.x) * 0.18 * sin(beat * 0.73);
	vec3 bent = still + moved * lean;
	// A stem keeps its length, so what leans also drops.
	float side = length(moved.xz) * lean;
	bent.y -= side * side / (2.0 * height);
	float shake = sway.y * scale * min(speed, 2.0) * weight;
	vec3 rate = seconds * vec3(7.1, 9.3, 8.2) + dot(still, vec3(2.7, 3.1, 2.3)) + phase * 40.0 + sway.z * 6.2831853;
	return bent + sin(rate) * shake * (0.4 + 0.6 * gust);
}

// A direction of the world in the frame of a plant's mesh.
vec3 FoliageWithin(vec4 batch, vec4 plant, vec3 direction) {
	return FoliageTurn(vec4(-plant.xyz, plant.w), FoliageTurn(vec4(-batch.xyz, batch.w), direction));
}

FoliageVertex LoadFoliageVertex(vec3 position, vec3 normal) {
	uvec2 row = visible.rows[gl_InstanceIndex];
	FoliagePlant plant = plants.rows[row.x];
	FoliageBatch batch = batches.rows[row.y & FOLIAGE_BATCH_MASK];
	FoliageSpecies kind = species.rows[batch.Range.z];
	vec4 turn = FoliageRotation(plant.Packed);
	float scale = plant.PositionScale.w;
	vec2 wind = unpackUnorm2x16(plant.Packed.w);
	vec3 root = batch.Position.xyz + FoliageTurn(batch.Rotation, plant.PositionScale.xyz);
	vec3 still = root + FoliageTurn(batch.Rotation, FoliageTurn(turn, position * scale));
	FoliagePaint paint = LoadFoliagePaint(uint(gl_VertexIndex));
	vec3 sway = paint.Swayed ? paint.Sway : FoliageOwnSway(kind, root, still, scale, length(position.xz));
	FoliageVertex vertex;
	vertex.World = FoliageLean(kind, sway, root, still, scale, wind.x, wind.y, frame.Wind, frame.Clock);
#ifdef FOLIAGE_MOTION
	vertex.Before = FoliageLean(kind, sway, root, still, scale, wind.x, wind.y, motion.Wind, motion.Clock);
#endif
	vertex.Normal = FoliageTurn(batch.Rotation, FoliageTurn(turn, normal));
	vertex.Colour = vec4(paint.Colour.rgb * mix(vec3(1.0), unpackUnorm4x8(plant.Packed.z).rgb, paint.Leaf), clamp(paint.Colour.a, 0.0, 1.0));
	vertex.Leaf = paint.Leaf;
	vertex.Shaded = 0.0;
	if (kind.Crown.w > 0.0) {
		vec2 light = CrownLight((position - kind.Crown.xyz) * kind.Shrink.xyz, kind.Shrink.xyz,
			FoliageWithin(batch.Rotation, turn, frame.Sun.xyz), kind.Crown.w);
		// Leaves shade leaves. Wood that is seen is where few of them are.
		light = mix(vec2(1.0), light, paint.Leaf);
		vertex.Shaded = 1.0 - light.x;
		vertex.Colour.a = min(vertex.Colour.a, light.y);
	}
	vertex.Fade = row.y >> 20u;
	return vertex;
}
