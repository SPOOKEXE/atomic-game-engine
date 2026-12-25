// Where a plant's vertex stands, bent by the wind and by who walks through it.
// The colour and shadow passes share it, so a shadow sways with its plant.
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
#include "eye-place.glsl"
#include "foliage-spray-id.glsl"

layout(set = 0, binding = 0, std430) readonly buffer Visible { uvec2 rows[]; } visible;
layout(set = 0, binding = 1, std430) readonly buffer Batches { FoliageBatch rows[]; } batches;
layout(set = 0, binding = 2, std430) readonly buffer Species { FoliageSpecies rows[]; } species;
layout(set = 0, binding = 3, std430) readonly buffer Plants { FoliagePlant rows[]; } plants;
layout(set = 1, binding = 0) uniform Frame {
	mat4 ViewProjection;
	// A unit vector to the sun.
	vec4 Sun;
	// Unit direction, and the speed over 10 m/s.
	vec4 Wind;
	// Seconds, then where the field of gusts starts: the world's own origin, so
	// it stays put when the renderer's moves. Last, how many `Treads` there are.
	vec4 Clock;
	// The eye levels are chosen from, as `foliage-cull.comp` has it.
	vec4 Eye;
	// Two rows each: the feet and how far they reach, then where the trail behind
	// them ends and how hard they push.
	vec4 Treads[2 * FOLIAGE_TREADS];
	// Of `ViewProjection`.
	PassAnchor Anchor;
} frame;

struct FoliageVertex {
	vec3 World;
	// The same in two parts, for `SeenFrom`: where the plant stands, and from there on.
	vec3 Root;
	vec3 Arm;
	vec3 Normal;
	// Linear with the tint in it, and how open the vertex is to the sky.
	vec4 Colour;
	// The share that lets light through.
	float Leaf;
	// The share of the sun the rest of its plant takes. Nought at every corner is
	// nought between them too, where one may come out a hair less.
	float Shaded;
	// For `foliage-detail.glsl`: where it is from the root before the wind, and its tissue,
	// how many metres up a trunk is damp, and a number for each spray.
	vec3 Still;
	vec3 Skin;
	uint Fade;
#ifdef FOLIAGE_MOTION
	// `Arm` last frame.
	vec3 Before;
#endif
};

// The species' own sway, for a mesh that brings none.
vec3 FoliageOwnSway(FoliageSpecies kind, vec3 root, vec3 still, float scale, float reach) {
	float up = clamp((still.y - root.y) / max(kind.Shape.x * scale, 0.01), 0.0, 1.3);
	return vec3(kind.Wind.x * up * up, kind.Wind.y * clamp(reach / max(kind.Shape.y, 0.01), 0.0, 1.0), 0.0);
}

// `sway` is how far this point leans and shakes in a wind of 10 m/s, in metres
// at scale one, and where in its shake it starts, in turns. `still` is where it is in
// no wind.
//
// @return How far the wind moves it from there.
//
// `wind` and `clock` are laid out as in `Frame`.
vec3 FoliageLean(FoliageSpecies kind, vec3 sway, vec3 root, vec3 still, float scale, float weight, float phase, vec4 wind, vec4 clock) {
	float speed = wind.w;
	if (speed <= 0.0 || weight <= 0.0) return vec3(0.0);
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
	vec3 bent = moved * lean;
	// A stem keeps its length, so what leans also drops.
	float side = length(moved.xz) * lean;
	bent.y -= side * side / (2.0 * height);
	float shake = sway.y * scale * min(speed, 2.0) * weight;
	vec3 rate = seconds * vec3(7.1, 9.3, 8.2) + dot(still, vec3(2.7, 3.1, 2.3)) + phase * 40.0 + sway.z * 6.2831853;
	return bent + sin(rate) * shake * (0.4 + 0.6 * gust);
}

// Metres past the feet up to which a character reaches a plant above it.
const float FOLIAGE_TREAD_TALL = 5.0;
// How far the hardest push turns a plant's top, in radians.
const float FOLIAGE_TREAD_TURN = 1.25;

// How far a plant is from `eye`, for the distances of its species.
float FoliageAway(vec3 middle, float scale, vec4 eye) {
	return (eye.w < 0.0 ? -eye.w : distance(middle, eye.xyz) * eye.w) / scale;
}

// How much of a push is left to a plant this far from `eye`. An impostor does not
// bend, so a plant stands upright before it begins to fade into one.
float FoliageGive(FoliageSpecies kind, vec3 middle, float scale, vec4 eye) {
	if (kind.Levels.x <= kind.Levels.z) return kind.Wind.z;
	float away = FoliageAway(middle, scale, eye);
	float fades = kind.Starts[kind.Levels.z - 1u] * (1.0 - kind.Shape.w);
	return kind.Wind.z * (1.0 - smoothstep(0.7 * fades, fades, away));
}

// Pushes a point of a plant away from characters. `arm` is where it is from the root,
// before and after. `last` reads where they were last frame, and `middle` is that of the
// plant at rest.
//
// The push depends on the plant's root alone, so a plant bends as one, and it
// turns about that root, so a stem keeps its length. Right under the feet there is
// no side to give way to: the plant is pressed down there, which also carries it
// from one side to the other without a jump.
vec3 FoliageTrodden(FoliageSpecies kind, vec3 root, vec3 arm, vec3 middle, float scale, bool last) {
	if (kind.Wind.z <= 0.0) return arm;
#ifdef FOLIAGE_MOTION
#define FOLIAGE_TREAD(row) (last ? motion.Treads[row] : frame.Treads[row])
	uint count = uint(last ? motion.Clock.w : frame.Clock.w);
	float give = FoliageGive(kind, middle, scale, last ? motion.Eye : frame.Eye);
#else
#define FOLIAGE_TREAD(row) frame.Treads[row]
	uint count = uint(frame.Clock.w);
	float give = FoliageGive(kind, middle, scale, frame.Eye);
#endif
	if (give <= 0.0) return arm;
	float height = max(kind.Shape.x * scale, 0.01);
	vec2 push = vec2(0.0);
	float press = 0.0;
	for (uint tread = 0u; tread < min(count, FOLIAGE_TREADS); tread++) {
		vec4 feet = FOLIAGE_TREAD(2u * tread);
		vec4 end = FOLIAGE_TREAD(2u * tread + 1u);
		// How far back along the trail the plant is.
		vec2 trail = end.xz - feet.xz;
		float back = clamp(dot(root.xz - feet.xz, trail) / max(dot(trail, trail), 1e-4), 0.0, 1.0);
		// Plants rise along a trail. One shorter than the reach is still under the feet.
		float old = min(length(trail) / feet.w, 1.0);
		vec2 away = root.xz - feet.xz - trail * back;
		float far = length(away);
		if (far >= feet.w) continue;
		// Who jumps over it or walks a floor below leaves it alone.
		float above = mix(feet.y, end.y, back) - root.y;
		float touch = (1.0 - smoothstep(height, height + 0.5, above)) * smoothstep(-FOLIAGE_TREAD_TALL, 0.5 - FOLIAGE_TREAD_TALL, above);
		float force = (1.0 - smoothstep(0.4 * feet.w, feet.w, far)) * (1.0 - back * back * old) * end.w * touch;
		float side = min(far / (0.35 * feet.w), 1.0);
		push += away / max(far, 1e-3) * side * force;
		press = max(press, (1.0 - side) * force);
	}
	float force = length(push);
	float still = arm.y;
	arm.y *= 1.0 - 0.7 * press * give;
	if (force > 1e-4) {
		vec2 along = push / force;
		// The foot of the stem stands and the rest turns.
		float turn = FOLIAGE_TREAD_TURN * min(force, 1.0) * give * smoothstep(0.0, 0.5, still / height);
		float beside = dot(arm.xz, along);
		arm.xz += along * (beside * (cos(turn) - 1.0) + arm.y * sin(turn));
		arm.y = arm.y * cos(turn) - beside * sin(turn);
	}
	// Nothing is pushed into the ground.
	arm.y = max(arm.y, min(still, 0.04 * height));
	return arm;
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
	vec3 upright = FoliageTurn(batch.Rotation, FoliageTurn(turn, position * scale));
	vec3 still = root + upright;
	FoliagePaint paint = LoadFoliagePaint(uint(gl_VertexIndex));
	vec3 sway = paint.Swayed ? paint.Sway : FoliageOwnSway(kind, root, still, scale, length(position.xz));
	vec3 middle = root + FoliageTurn(batch.Rotation, FoliageTurn(turn, kind.Centre.xyz * scale));
	FoliageVertex vertex;
	vec3 blown = upright + FoliageLean(kind, sway, root, still, scale, wind.x, wind.y, frame.Wind, frame.Clock);
	vertex.Root = root;
	vertex.Arm = FoliageTrodden(kind, root, blown, middle, scale, false);
	vertex.World = root + vertex.Arm;
#ifdef FOLIAGE_MOTION
	vec3 before = upright + FoliageLean(kind, sway, root, still, scale, wind.x, wind.y, motion.Wind, motion.Clock);
	vertex.Before = FoliageTrodden(kind, root, before, middle, scale, true);
#endif
	vertex.Normal = FoliageTurn(batch.Rotation, FoliageTurn(turn, normal));
	vertex.Colour = vec4(paint.Colour.rgb * mix(vec3(1.0), unpackUnorm4x8(plant.Packed.z).rgb, paint.Leaf), clamp(paint.Colour.a, 0.0, 1.0));
	vertex.Leaf = paint.Leaf;
	vertex.Still = upright;
	vertex.Skin = vec3(paint.Tissue, 0.75 * clamp((kind.Shape.x * scale - 3.0) / 5.0, 0.0, 1.0), FoliageSprayId(gl_VertexIndex));
	vertex.Shaded = 0.0;
	if (kind.Crown.w > 0.0) {
		vec2 light = CrownLight((position - kind.Crown.xyz) * kind.Shrink.xyz, kind.Shrink.xyz,
			FoliageWithin(batch.Rotation, turn, frame.Sun.xyz), kind.Crown.w);
		// Leaves shade leaves. Wood that is seen is where few of them are.
		light.x = min(light.x * ClumpSun(vertex.Colour.a), 1.0);
		light = mix(vec2(1.0), light, paint.Leaf);
		vertex.Shaded = 1.0 - light.x;
		vertex.Colour.a = min(vertex.Colour.a, light.y);
	}
	if (kind.Shrink.w > 0.0) {
		// A leaf of a low plant that sees little of the sky sees the sun only through the
		// same gap, so what lies deep among others is dark but for a sun that stands before
		// it. After the micro shadows of Uncharted 4: a cone as wide as the openness says,
		// round the normal.
		float gap = 2.0 * vertex.Colour.a * vertex.Colour.a;
		float seen = clamp(abs(dot(vertex.Normal, frame.Sun.xyz)) + gap - 1.0, 0.0, 1.0);
		float near = 1.0 - smoothstep(0.7 * kind.Shrink.w, kind.Shrink.w, FoliageAway(middle, scale, frame.Eye));
		vertex.Shaded = max(vertex.Shaded, (1.0 - seen) * near * paint.Leaf);
	}
	vertex.Fade = row.y >> 20u;
	return vertex;
}
