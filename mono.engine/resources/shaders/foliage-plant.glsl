// Where a plant's vertex stands, bent by the wind. The colour and shadow passes
// share it, so a shadow sways with its plant.
//
// The wind is one direction and speed for the view, from the weather at its eye.
// Gusts are waves that travel with it, so a forest ripples rather than nodding
// together.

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
} frame;

struct FoliageVertex {
	vec3 World;
	vec3 Normal;
	vec3 Tint;
	uint Fade;
};

vec3 FoliageLean(FoliageSpecies kind, vec3 root, vec3 still, float scale, float weight, float phase, float reach) {
	float speed = frame.Wind.w;
	if (speed <= 0.0 || weight <= 0.0) return still;
	float height = max(kind.Shape.x * scale, 0.01);
	float up = clamp((still.y - root.y) / height, 0.0, 1.3);
	vec2 along = frame.Wind.xz;
	vec2 at = root.xz + frame.Clock.yz;
	float ahead = dot(at, along), across = dot(at, vec2(-along.y, along.x));
	float seconds = frame.Clock.x;
	float gust = 0.55 + 0.30 * sin(ahead * 0.055 - seconds * (0.5 + speed * 0.9) + 0.9 * sin(across * 0.031)) +
				 0.15 * sin(ahead * 0.21 - seconds * 2.3 + across * 0.13);
	// A tall plant sways slowly.
	float beat = seconds * 3.4 / sqrt(max(height * 0.25, 0.3)) + phase * 6.2831853;
	float lean = kind.Wind.x * scale * speed * weight * up * up;
	vec3 moved = frame.Wind.xyz * (gust + 0.25 * sin(beat)) + vec3(-along.y, 0.0, along.x) * 0.18 * sin(beat * 0.73);
	vec3 bent = still + moved * lean;
	// A stem keeps its length, so what leans also drops.
	float side = length(moved.xz) * lean;
	bent.y -= side * side / (2.0 * height);
	float shake = kind.Wind.y * scale * min(speed, 2.0) * weight * clamp(reach / max(kind.Shape.y, 0.01), 0.0, 1.0);
	vec3 rate = seconds * vec3(7.1, 9.3, 8.2) + dot(still, vec3(2.7, 3.1, 2.3)) + phase * 40.0;
	return bent + sin(rate) * shake * (0.4 + 0.6 * gust);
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
	FoliageVertex vertex;
	vertex.World = FoliageLean(kind, root, still, scale, wind.x, wind.y, length(position.xz));
	vertex.Normal = FoliageTurn(batch.Rotation, FoliageTurn(turn, normal));
	vertex.Tint = unpackUnorm4x8(plant.Packed.z).rgb;
	vertex.Fade = row.y >> 20u;
	return vertex;
}
