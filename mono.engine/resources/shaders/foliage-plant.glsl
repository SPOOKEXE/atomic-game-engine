// Where a plant's vertex stands, bent by the wind and by who walks through it.
// The colour and shadow passes share it, so a shadow sways with its plant.
//
// The wind is one direction and speed for the view, from the weather at its eye. Round a
// ball it blows along the ground of each plant, about the axis the clouds go round.
// `wind-sway.glsl` makes gusts of it that travel, so a forest ripples rather than
// nodding together.
//
// A mesh whose vertices carry their own sway moves by that. Any other leans with
// the square of its height and shakes with its reach from the trunk.
#include "editable-attributes.glsl"
#include "foliage-paint.glsl"
#include "crown-shade.glsl"
#include "eye-place.glsl"
#include "foliage-spray-id.glsl"
#include "wind-sway.glsl"

layout(set = 0, binding = 0, std430) readonly buffer Visible { uvec2 rows[]; } visible;
layout(set = 0, binding = 1, std430) readonly buffer Batches { FoliageBatch rows[]; } batches;
layout(set = 0, binding = 2, std430) readonly buffer Species { FoliageSpecies rows[]; } species;
layout(set = 0, binding = 3, std430) readonly buffer Plants { FoliagePlant rows[]; } plants;
layout(set = 1, binding = 0) uniform Frame {
	mat4 ViewProjection;
	// A unit vector to the sun.
	vec4 Sun;
	// As `WindSway` takes it.
	vec4 Wind;
	// Seconds, then where the field of gusts starts: the world's own origin, so
	// it stays put when the renderer's moves. Last, how many `Treads` there are.
	vec4 Clock;
	// The eye levels are chosen from, as `foliage-cull.comp` has it.
	vec4 Eye;
	// Three rows each: the feet and how far they reach, then where the trail behind them ends and
	// how hard they push. Last the body over them: level, from its middle to that of one round
	// end, how tall it is and half its width.
	vec4 Treads[3 * FOLIAGE_TREADS];
	// How much each shakes what it goes through, 0 to 1.
	vec4 Shakes[FOLIAGE_TREADS / 4u];
	// For `foliage-trample.glsl`: its clock, where the eye is over the ground, and whether any
	// way was trodden. Then the world's origin, wrapped as the window is, and `WindSway`'s `shaken`.
	vec4 Trail;
	vec4 TrailFrom;
	// Turns the world into the frame of `Treads` and the trails, where up is +Y. A quaternion.
	vec4 TrailTurn;
	// How the wind lies round a ball: `FoliageRound` in FoliageDevice.hpp. In a flat world the first's
	// w is zero.
	vec4 Ball;
	vec4 BallAxis;
	vec4 BallOut;
	vec4 BallAt;
	// Of `ViewProjection`.
	PassAnchor Anchor;
} frame;
// An impostor does not bend.
#ifndef FOLIAGE_UPRIGHT
#include "foliage-trample.glsl"
#endif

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
	// Where along a leaf of a low plant its mean light is, for `FoliageSettle`. Nought for any
	// other.
	float Middle;
	uint Fade;
#ifdef FOLIAGE_MOTION
	// `Arm` last frame.
	vec3 Before;
#endif
};

// The ground a plant stands on, as the wind has it.
struct FoliageGround {
	// Where that is in the field of gusts, and how much of the wind blows.
	vec2 At;
	float Share;
};

// From the middle of the ball to a place near the eye.
vec3 FoliageArm(vec3 root) {
	return frame.BallAxis.xyz * frame.BallAxis.w + frame.BallOut.xyz * frame.BallOut.w + (root - frame.Ball.xyz);
}

// Turns what a flat world has, where up is +Y, to lie on the ball at `root`. It is worked out where it
// is used, so that a flat world does not carry a turn through the whole stage.
vec3 FoliageLaid(vec3 root, vec3 moved) {
	vec3 arm = FoliageArm(root), up = normalize(arm), blows = cross(frame.BallAxis.xyz, arm);
	blows /= max(length(blows), 1e-6);
	vec2 along = frame.BallAt.zw;
	return blows * dot(along, moved.xz) + up * moved.y + cross(blows, up) * (along.x * moved.z - along.y * moved.x);
}

FoliageGround FoliageGroundAt(vec3 root, vec4 clock) {
	FoliageGround ground;
	ground.At = root.xz + clock.yz;
	ground.Share = 1.0;
	if (frame.Ball.w <= 0.0) return ground;
	vec3 axis = frame.BallAxis.xyz, out_ = frame.BallOut.xyz, ahead = cross(axis, out_);
	// From the eye along each, and from the axis and the middle. The turns between the two places come
	// from what is small, never as the difference of two large numbers.
	vec3 from = root - frame.Ball.xyz;
	float on = dot(from, ahead), more = dot(from, out_), rises = dot(from, axis);
	float before = frame.BallOut.w, wide = before + more, high = frame.BallAxis.w + rises;
	float ring = length(vec2(wide, on));
	float wider = (more * (2.0 * before + more) + on * on) / max(ring + before, 1e-6);
	float turned = atan(on, wide);
	float climbed = atan(before * rises - frame.BallAxis.w * wider, before * ring + frame.BallAxis.w * high);
	vec2 along = frame.BallAt.zw;
	ground.At = along * (frame.BallAt.x + frame.Ball.w * turned) +
		vec2(-along.y, along.x) * (frame.BallAt.y - frame.Ball.w * climbed);
	// It has no way to blow at the ends of the axis, and is calm there.
	ground.Share = smoothstep(0.0, 0.1, ring / max(length(vec2(ring, high)), 1e-6));
	return ground;
}

// The species' own sway, for a mesh that brings none.
vec3 FoliageOwnSway(FoliageSpecies kind, vec3 root, vec3 still, float scale, float reach) {
	float rise = frame.Ball.w > 0.0 ? dot(still - root, normalize(FoliageArm(root))) : still.y - root.y;
	float up = clamp(rise / max(kind.Shape.x * scale, 0.01), 0.0, 1.3);
	return vec3(kind.Wind.x * up * up, kind.Wind.y * clamp(reach / max(kind.Shape.y, 0.01), 0.0, 1.0), 0.0);
}

// `sway` is how far this point leans and shakes in a wind of 10 m/s, in metres
// at scale one, and where in its shake it starts, in turns. `still` is where it is in
// no wind.
//
// @return How far the wind moves it from there.
//
// `wind` and `clock` are laid out as in `Frame`, and `shaken` is as `WindSway` has it.
vec3 FoliageLean(FoliageSpecies kind, FoliageGround ground, vec3 sway, vec3 root, vec3 still, float scale, float weight, float phase, vec4 wind, vec4 clock, float shaken) {
	if (wind.w <= 0.0 || weight <= 0.0) return vec3(0.0);
	bool round_ = frame.Ball.w > 0.0;
	if (round_) sway.xy *= ground.Share;
	vec3 moved = WindSway(
		wind, ground.At, still, max(kind.Shape.x * scale, 0.01), sway.x * scale * weight,
		sway.y * scale * weight, phase, sway.z, clock.x, shaken
	);
	return round_ ? FoliageLaid(root, moved) : moved;
}

// Metres past the feet up to which a character reaches a plant above it.
const float FOLIAGE_TREAD_TALL = 5.0;
// How far the hardest push turns a plant's top, in radians.
const float FOLIAGE_TREAD_TURN = 1.25;
// How much further what was trodden on goes, and the most of both.
const float FOLIAGE_TREAD_FLAT = 0.35;
const float FOLIAGE_TREAD_MOST = 1.45;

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

#ifndef FOLIAGE_UPRIGHT
#ifdef FOLIAGE_MOTION
#define FOLIAGE_THEN(name) (last ? motion.name : frame.name)
#else
#define FOLIAGE_THEN(name) frame.name
#endif
// Metres a plant stands up from which on it parts at a body, and from which it does nothing else.
const float FOLIAGE_PARTS = 1.2;
const float FOLIAGE_PARTED = 2.0;
// Metres past a body's side at which the twigs of a bush hang as they did.
const float FOLIAGE_TWIGS = 0.45;

// Four numbers from 0 to 1 that stay a plant's own.
vec4 FoliageDiffer(vec3 place) {
	uvec3 bits = floatBitsToUint(place);
	uint mixed = (bits.x ^ (bits.y >> 7u) ^ (bits.z * 0x9E3779B9u)) * 0x85EBCA6Bu;
	mixed = (mixed ^ (mixed >> 13u)) * 0xC2B2AE35u;
	return unpackUnorm4x8(mixed ^ (mixed >> 16u));
}

// How far back along the trail behind a body a point is, and where it stands from there.
vec3 FoliageBeside(vec2 at, vec4 feet, vec4 end, vec4 body) {
	vec2 trail = end.xz - feet.xz;
	float back = clamp(dot(at - feet.xz, trail) / max(dot(trail, trail), 1e-4), 0.0, 1.0);
	vec2 away = at - feet.xz - trail * back;
	away -= body.xy * clamp(dot(away, body.xy) / max(dot(body.xy, body.xy), 1e-4), -1.0, 1.0);
	return vec3(away, back);
}

// Lays a low plant over, away from who walks through it and along their way behind them.
//
// The push depends on the plant's root alone, so a plant bends as one, and it
// turns about that root, so a stem keeps its length. Right under the feet there is
// no side to give way to: the plant is pressed down there, which also carries it
// from one side to the other without a jump.
vec3 FoliageLaid(
	FoliageSpecies kind, vec3 root, vec3 arm, float height, float give, vec4 differ, bool last
) {
	vec2 push = vec2(0.0);
	float press = 0.0, covered = 0.0;
	uint count = min(uint(FOLIAGE_THEN(Clock.w)), FOLIAGE_TREADS);
	for (uint tread = 0u; tread < count; tread++) {
		vec4 feet = FOLIAGE_THEN(Treads[3u * tread]);
		vec4 end = FOLIAGE_THEN(Treads[3u * tread + 1u]);
		vec3 beside = FoliageBeside(root.xz, feet, end, FOLIAGE_THEN(Treads[3u * tread + 2u]));
		float far = length(beside.xy);
		if (far >= feet.w) continue;
		// Plants rise along a trail. One shorter than the reach is still under the feet.
		float old = min(length(end.xz - feet.xz) / feet.w, 1.0);
		// Who jumps over it or walks a floor below leaves it alone.
		float above = mix(feet.y, end.y, beside.z) - root.y;
		float touch = (1.0 - smoothstep(height, height + 0.5, above)) * smoothstep(-FOLIAGE_TREAD_TALL, 0.5 - FOLIAGE_TREAD_TALL, above);
		float force = (1.0 - smoothstep(0.4 * feet.w, feet.w, far)) * (1.0 - beside.z * beside.z * old) * end.w * touch;
		float side = min(far / (0.35 * feet.w), 1.0);
		push += beside.xy / max(far, 1e-3) * side * force;
		press = max(press, (1.0 - side) * force);
		covered = max(covered, force);
	}
	// The way that was trodden holds what no body holds any more.
	FoliageTrail trail = FoliageTrailAt(kind, root.xz, root, height, differ, FOLIAGE_THEN(Trail.x), true);
	push += trail.Push * (1.0 - covered);
	press = max(press, trail.Crush * (1.0 - covered));
	float force = length(push);
	float still = arm.y;
	// What lies one way keeps its length. Only what has no way to give is pressed into itself.
	arm.y *= 1.0 - 0.7 * press * give * (1.0 - min(force, 1.0));
	if (force > 1e-4) {
		vec2 along = push / force;
		// The foot of the stem stands and the rest turns.
		float turn = min(FOLIAGE_TREAD_TURN * min(force, 1.0) + FOLIAGE_TREAD_FLAT * press, FOLIAGE_TREAD_MOST);
		turn *= give * smoothstep(0.0, 0.5, still / height);
		float beside = dot(arm.xz, along);
		arm.xz += along * (beside * (cos(turn) - 1.0) + arm.y * sin(turn));
		arm.y = arm.y * cos(turn) - beside * sin(turn);
	}
	// Nothing is pushed into the ground.
	arm.y = max(arm.y, min(still, 0.04 * height));
	return arm;
}

// Parts a bush at a body: what is near it swings aside, each twig from where it is, and what is
// over it or behind the stem stays.
vec3 FoliageParted(
	FoliageSpecies kind, vec3 root, vec3 arm, float height, float scale, float give, vec4 differ, bool last
) {
	// The stems stand fast in the ground.
	float loose = smoothstep(0.05, 0.5, arm.y);
	if (loose <= 0.0) return arm;
	vec3 point = root + arm;
	vec2 shift = vec2(0.0);
	float covered = 0.0, shakes = 0.0;
	uint count = min(uint(FOLIAGE_THEN(Clock.w)), FOLIAGE_TREADS);
	for (uint tread = 0u; tread < count; tread++) {
		vec4 feet = FOLIAGE_THEN(Treads[3u * tread]);
		vec4 body = FOLIAGE_THEN(Treads[3u * tread + 2u]);
		vec4 end = FOLIAGE_THEN(Treads[3u * tread + 1u]);
		vec3 beside = FoliageBeside(point.xz, feet, end, body);
		float reach = body.w + FOLIAGE_TWIGS;
		float far = length(beside.xy);
		if (far >= 1.1 * reach) continue;
		float old = min(length(end.xz - feet.xz) / feet.w, 1.0);
		float up = point.y - mix(feet.y, end.y, beside.z);
		float force = smoothstep(-0.8, -0.2, up) * (1.0 - smoothstep(body.z, body.z + 0.6, up)) *
			(1.0 - beside.z * beside.z * old) * end.w;
		if (force <= 0.0) continue;
		// All of a bush goes to the side its stem is on, or two sides of one twig would part. A
		// stem in the middle of the way goes to the side that is its own.
		vec2 stem = FoliageBeside(root.xz, feet, end, body).xy;
		vec2 trail = feet.xz - end.xz;
		float walks = length(trail);
		vec2 across = differ.z < 0.5 ? vec2(trail.y, -trail.x) : vec2(-trail.y, trail.x);
		float turned = 6.28 * differ.w;
		stem += 0.1 * mix(vec2(cos(turned), sin(turned)), across / max(walks, 1e-3), min(walks / 0.3, 1.0));
		vec2 way = stem / max(length(stem), 1e-3);
		float off = dot(beside.xy, way);
		float wide = dot(beside.xy, vec2(-way.y, way.x)) / reach;
		// What is before the body or on it lands beside it, and what is behind it comes along the
		// less the further it is.
		float middle = body.w * (1.0 - wide * wide);
		float gone = min((off + middle) / FOLIAGE_TWIGS + 1.0, (middle + FOLIAGE_TWIGS - off) / (2.0 * middle + FOLIAGE_TWIGS));
		shift += way * (2.0 * middle * max(gone, 0.0) * force);
		covered = max(covered, force);
		shakes = max(shakes, force * FOLIAGE_THEN(Shakes[tread >> 2u][tread & 3u]));
	}
	// Broken twigs hang along the way for a while.
	float reached = 1.0 - smoothstep(1.2, 2.0, arm.y);
	if (reached > 0.0) {
		FoliageTrail trail = FoliageTrailAt(kind, point.xz, root, height, differ, FOLIAGE_THEN(Trail.x), false);
		shift += trail.Push * (0.4 * reached * (1.0 - covered));
	}
	if (shift == vec2(0.0)) return arm;
	if (shakes > 0.0) {
		vec2 swing = FOLIAGE_THEN(Clock.x) * vec2(23.0, 19.0) + dot(point, vec3(7.0, 5.0, 9.0)) + 6.28 * differ.xy;
		shift += 0.05 * shakes * vec2(sin(swing.x), sin(swing.y));
	}
	vec3 bent = arm;
	bent.xz += shift * loose * give;
	// A twig that goes out comes down, as it gets no longer.
	bent.y = min(arm.y, sqrt(max(dot(arm, arm) - dot(bent.xz, bent.xz), 0.25 * arm.y * arm.y)));
	// The cull allows for no more.
	vec3 gone = bent - arm;
	return arm + gone * min(kind.Wind.w * scale / max(length(gone), 1e-3), 1.0);
}

// Moves a point of a plant out of the way of who goes through it, or went. `arm` is where it is
// from the root, before and after. `last` reads where they were last frame, and `middle` is
// that of the plant at rest.
vec3 FoliageTrodden(FoliageSpecies kind, vec3 root, vec3 arm, vec3 middle, float scale, vec4 differ, bool last) {
	if (kind.Wind.z <= 0.0 || FOLIAGE_THEN(Clock.w) + frame.Trail.w <= 0.0) return arm;
	float give = FoliageGive(kind, middle, scale, FOLIAGE_THEN(Eye));
	if (give <= 0.0) return arm;
	// In a flat world nothing is turned.
	bool turned = frame.TrailTurn.w < 1.0;
	if (turned) {
		root = FoliageTurn(frame.TrailTurn, root);
		arm = FoliageTurn(frame.TrailTurn, arm);
	}
	float height = max(kind.Shape.x * scale, 0.01);
	float parts = smoothstep(FOLIAGE_PARTS, FOLIAGE_PARTED, height);
	vec3 bent = parts < 1.0 ? FoliageLaid(kind, root, arm, height, give, differ, last) : arm;
	if (parts > 0.0) bent = mix(bent, FoliageParted(kind, root, arm, height, scale, give, differ, last), parts);
	return turned ? FoliageTurn(vec4(-frame.TrailTurn.xyz, frame.TrailTurn.w), bent) : bent;
}
#endif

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
	FoliageGround ground = FoliageGroundAt(root, frame.Clock);
	vec3 sway = paint.Swayed ? paint.Sway : FoliageOwnSway(kind, root, still, scale, length(position.xz));
	vec3 middle = root + FoliageTurn(batch.Rotation, FoliageTurn(turn, kind.Centre.xyz * scale));
	FoliageVertex vertex;
	vec3 blown = upright + FoliageLean(kind, ground, sway, root, still, scale, wind.x, wind.y, frame.Wind, frame.Clock, frame.TrailFrom.w);
	vertex.Root = root;
	vertex.Arm = blown;
#ifndef FOLIAGE_UPRIGHT
	vec4 differ = FoliageDiffer(plant.PositionScale.xyz);
	vertex.Arm = FoliageTrodden(kind, root, blown, middle, scale, differ, false);
#endif
	vertex.World = root + vertex.Arm;
#ifdef FOLIAGE_MOTION
	if (frame.Ball.w <= 0.0) ground.At = root.xz + motion.Clock.yz;
	vec3 before = upright + FoliageLean(kind, ground, sway, root, still, scale, wind.x, wind.y, motion.Wind, motion.Clock, motion.TrailFrom.w);
	vertex.Before = FoliageTrodden(kind, root, before, middle, scale, differ, true);
#endif
	vertex.Normal = FoliageTurn(batch.Rotation, FoliageTurn(turn, normal));
	vertex.Colour = vec4(paint.Colour.rgb * mix(vec3(1.0), unpackUnorm4x8(plant.Packed.z).rgb, paint.Leaf), clamp(paint.Colour.a, 0.0, 1.0));
	vertex.Leaf = paint.Leaf;
	vertex.Still = upright;
	vertex.Skin = vec3(paint.Tissue, 0.75 * clamp((kind.Shape.x * scale - 3.0) / 5.0, 0.0, 1.0), FoliageSprayId(gl_VertexIndex));
	vertex.Shaded = 0.0;
	vertex.Middle = 0.0;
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
		// Seen from the side the tips hide the feet of what stands behind, and from above both
		// show. The two ends are from drawn meadows, sparse and thick.
		vec3 toEye = frame.Eye.xyz - middle;
		if (paint.Leaf == 1.0)
			vertex.Middle = mix(0.5, 0.39, min(abs(toEye.y) / max(0.3 * length(toEye), 1e-3), 1.0));
	}
	vertex.Fade = row.y >> 20u;
	return vertex;
}
