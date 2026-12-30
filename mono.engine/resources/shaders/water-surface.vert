#version 450
#extension GL_GOOGLE_include_directive : require

// The water surface: a grid that is fine by the eye and coarse far off for a sea
// or a lake, the cross-sections of a river, the cells of a shallow-water
// region, or the sides and the bottom of a box of water. There is no vertex buffer: a corner knows its place from its index.

#include "water-common.glsl"

layout(set = 0, binding = 0) uniform sampler2DArray shoreNow;
layout(set = 0, binding = 1) uniform sampler2DArray shoreLast;
layout(std430, set = 0, binding = 2) readonly buffer Sections {
	WaterSection Row[];
} sections;
layout(std430, set = 0, binding = 3) readonly buffer Cells {
	// x the bed over the body's place, y metres of water, below zero where another
	// body of water draws it, zw its motion over X and Z.
	vec4 Row[];
} cells;

layout(set = 1, binding = 0) uniform View {
	WaterView Row;
} view;
layout(set = 1, binding = 1) uniform Body {
	WaterBodyRow Row;
} body;
layout(set = 1, binding = 2) uniform Waves {
	WaterWaveRow Row[WATER_MAXIMUM_WAVES];
} waves;

#include "water-waves.glsl"
#include "water-micro-normal.glsl"

// The place itself, and where its point rests.
layout(location = 0) out vec3 outWorld;
layout(location = 1) out vec2 outRest;
// The current over X, Y and Z, and white water.
layout(location = 2) out vec4 outFlow;
// x the wave share, y metres to the bed at rest, z the surface at rest.
layout(location = 3) out vec3 outWater;
layout(location = 4) out vec3 outNormal;
// On a river, x metres along it and y across it from its middle, z metres fallen from a
// lip, w foam from upstream. Zero elsewhere.
layout(location = 5) out vec4 outChannel;
// `WaterShown`'s width. Below 0 for a river that no ground is painted for.
layout(location = 6) out float outWidth;

// Metres a river's mouth is kept over the waves of the water it opens into.
const float MOUTH_CLEARANCE = 0.15;
// Metres a sheet that falls is drawn before the rock.
const float FALL_CLEARANCE = 1.0;
// Metres before the shore of that water at which it starts.
const float MOUTH_REACH = 3.0;

float Stretched(float unit, vec2 stretch) {
	// Even when the exponent is nothing.
	if (stretch.y < 1e-3) return unit * stretch.x;
	return sign(unit) * stretch.x * (exp(abs(unit) * stretch.y) - 1.0);
}

vec2 CornerOf(int corner) {
	return vec2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : 0.0,
		corner == 2 || corner == 4 || corner == 5 ? 1.0 : 0.0);
}

vec4 CellAt(ivec2 at) {
	ivec2 size = ivec2(body.Row.Rows.xy);
	at = clamp(at, ivec2(0), size - 1);
	return cells.Row[int(body.Row.Rows.w) + at.y * size.x + at.x];
}

void main() {
	int kind = int(body.Row.Extent.w);
	vec2 rest;
	float surface = body.Row.Place.y, depth = body.Row.Place.w, fade = 1.0, spacing = 0.0, white = 0.0;
	vec3 flow = body.Row.Flow.xyz;
	outNormal = vec3(0.0, 1.0, 0.0);
	outChannel = vec4(0.0);
	outWidth = 2.0 * min(body.Row.Extent.x, body.Row.Extent.y) * body.Row.Wind.w;
	if (kind == WATER_RIVER) {
		// Quads along the river between two cross-sections, and across it.
		int alongs = int(body.Row.Rows.y), acrosses = int(body.Row.Rows.z);
		int quad = gl_VertexIndex / 6;
		vec2 corner = CornerOf(gl_VertexIndex % 6);
		int across = quad % acrosses;
		int along = quad / acrosses;
		float share = (float(along % alongs) + corner.y) / float(alongs);
		int first = int(body.Row.Rows.w) + along / alongs;
		WaterSection a = sections.Row[first], b = sections.Row[first + 1];
		float side = (float(across) + corner.x) / float(acrosses) * 2.0 - 1.0;
		vec4 centre = mix(a.Centre, b.Centre, share);
		vec2 right = normalize(mix(a.Right.xy, b.Right.xy, share));
		rest = centre.xz + right * side * centre.w;
		outWidth = centre.w * (body.Row.Wind.w > 0.0 ? 2.0 : -2.0);
		surface = centre.y;
		depth = mix(a.Right.z, b.Right.z, share) * (1.0 - side * side);
		fade = WaterShoreFade(centre.w * (1.0 - abs(side)), min(body.Row.Extent.z, centre.w));
		vec3 along3 = normalize(mix(a.Along.xyz, b.Along.xyz, share));
		outNormal = normalize(cross(vec3(right.x, 0.0, right.y), along3));
		flow += along3 *
				(mix(a.Right.w, b.Right.w, share) * (1.0 - 0.7 * side * side));
		white = mix(a.Along.w, b.Along.w, share);
		// Counted from a whole turn, so that a long river keeps its last digits.
		float turned = floor(a.Way.x / CHANNEL_TURN) * CHANNEL_TURN;
		a.Way.x -= turned;
		b.Way.x -= turned;
		vec4 way = mix(a.Way, b.Way, share);
		outChannel = vec4(way.x, side * centre.w, way.yz);
		// `ChannelSection::DipAt`. `depth` stays what came to the lip: the water is thinner
		// there because it runs faster, and as much of it goes over.
		surface -= way.w * (1.0 - side * side);
		float tilt = 2.0 * way.w * side / centre.w * outNormal.y;
		outNormal = normalize(outNormal - vec3(right.x, 0.0, right.y) * tilt);
	} else if (kind == WATER_CELLS) {
		ivec2 size = ivec2(body.Row.Rows.xy);
		int quad = gl_VertexIndex / 6;
		ivec2 at = ivec2(quad % (size.x - 1), quad / (size.x - 1)) + ivec2(CornerOf(gl_VertexIndex % 6));
		rest = WaterToWorld(body.Row, (vec2(at) + 0.5) * body.Row.Rows.z - body.Row.Extent.xy);
		vec4 cell = CellAt(at);
		if (cell.y < 0.0) {
			// Just under the lake that has it, so the two surfaces meet with no gap.
			surface = cell.x - cell.y - 0.01;
		} else if (cell.y < 1e-3) {
			// A dry corner takes the height of the wet ones beside it, so the edge
			// runs into the bank and not up it.
			float total = 0.0, count = 0.0;
			for (int index = 0; index < 8; index++) {
				ivec2 step = index == 4 ? ivec2(1, 1) : ivec2(index % 3 - 1, index / 3 - 1);
				vec4 beside = CellAt(at + step);
				if (beside.y >= 1e-3) {
					total += beside.x + beside.y;
					count += 1.0;
				}
			}
			surface = count > 0.0 ? min(total / count, cell.x) : cell.x - 0.05;
		} else {
			surface = cell.x + cell.y;
		}
		surface += body.Row.Place.y;
		depth = abs(cell.y);
		vec4 east = CellAt(at + ivec2(1, 0)), west = CellAt(at - ivec2(1, 0));
		vec4 south = CellAt(at + ivec2(0, 1)), north = CellAt(at - ivec2(0, 1));
		if (min(min(east.y, west.y), min(south.y, north.y)) > 1e-3) {
			vec2 slope = vec2(east.x + east.y - west.x - west.y, south.x + south.y - north.x - north.y) /
						 (2.0 * body.Row.Rows.z);
			vec2 world = body.Row.Axes.xy * slope.x + body.Row.Axes.zw * slope.y;
			outNormal = normalize(vec3(-world.x, 1.0, -world.y));
		}
		vec2 motion = body.Row.Axes.xy * cell.z + body.Row.Axes.zw * cell.w;
		flow += vec3(motion.x, 0.0, motion.y);
		// Water that outruns its own waves is white.
		white = smoothstep(0.8, 2.0, length(motion) / sqrt(9.81 * max(depth, 0.05)));
		// No waves here. All the way to one is a piece another body draws.
		fade = cell.y < 0.0 ? 1.0 : 0.0;
	} else if (WaterEnclosed(body.Row) && body.Row.Rows.y > 0.5) {
		// Four sides, and then the bottom. The waves have died away where they meet the top.
		int face = gl_VertexIndex / 6;
		vec2 corner = CornerOf(gl_VertexIndex % 6), local;
		float down = 1.0;
		if (face == 4) {
			local = (corner * 2.0 - 1.0) * body.Row.Extent.xy;
			outNormal = vec3(0.0, -1.0, 0.0);
		} else {
			float way = face % 2 == 0 ? 1.0 : -1.0, across = corner.x * 2.0 - 1.0;
			vec2 out_ = face < 2 ? vec2(way, 0.0) : vec2(0.0, way);
			local = (out_ + out_.yx * across) * body.Row.Extent.xy;
			down = corner.y;
			vec2 world = body.Row.Axes.xy * out_.x + body.Row.Axes.zw * out_.y;
			outNormal = vec3(world.x, 0.0, world.y);
		}
		rest = WaterToWorld(body.Row, local);
		outWorld = vec3(rest.x, surface - down * depth, rest.y);
		outRest = rest;
		outFlow = vec4(flow, 0.0);
		outWater = vec3(0.0, depth, surface);
		gl_Position = view.Row.ViewProjection * vec4(outWorld, 1.0);
		return;
	} else {
		int side = int(body.Row.Grid.z) + 1;
		vec2 unit = vec2(gl_VertexIndex % side, gl_VertexIndex / side) / body.Row.Grid.z * 2.0 - 1.0;
		vec2 next = unit + 2.0 / body.Row.Grid.z * mix(vec2(-1.0), vec2(1.0), lessThan(unit, vec2(0.0)));
		vec2 local = body.Row.Grid.xy + vec2(Stretched(unit.x, body.Row.Stretch.xy), Stretched(unit.y, body.Row.Stretch.zw));
		vec2 near = body.Row.Grid.xy + vec2(Stretched(next.x, body.Row.Stretch.xy), Stretched(next.y, body.Row.Stretch.zw));
		spacing = max(abs(local.x - near.x), abs(local.y - near.y));
		if (kind == WATER_OCEAN) {
			// The last vertices stand at the horizon, so the last quads are all the flat
			// water past the waves.
			bvec2 last = greaterThan(abs(unit), vec2(0.9999));
			local = mix(local, body.Row.Grid.xy + sign(unit) * body.Row.Extent.xy, last);
			spacing = max(spacing, max(abs(local.x - near.x), abs(local.y - near.y)));
		} else {
			local = clamp(local, -body.Row.Extent.xy, body.Row.Extent.xy);
		}
		if (kind == WATER_ELLIPSE) {
			// Pull the corners in, so the last vertices lie on the shore.
			float out_ = length(local / body.Row.Extent.xy);
			if (out_ > 1.0) local /= out_;
		}
		rest = WaterToWorld(body.Row, local);
		fade = kind == WATER_OCEAN ? 1.0 : WaterShoreFade(max(WaterEdge(body.Row, local), 0.0), body.Row.Extent.z);
	}
	WaterShoreSurface over = WaterWavesOver(rest, fade, spacing);
	if (over.IsShore) depth = max(-over.Ground, 0.0);
	outWorld = vec3(rest.x, surface, rest.y) + over.Wave.Offset;
	outRest = rest;
	outFlow = vec4(flow, white);
	outWater = vec3(fade, depth, surface);
	gl_Position = view.Row.ViewProjection * vec4(outWorld, 1.0);
	if (kind == WATER_RIVER) {
		// Only its depth moves, toward the eye. Water that falls runs over the bulges of its
		// rock, which would stand out of the thin sheet with a cut edge.
		vec3 toEye = view.Row.Eye.xyz - outWorld;
		float away = max(length(toEye), 1e-3);
		float nearer = FALL_CLEARANCE * (1.0 - smoothstep(0.35, 0.75, outNormal.y));
		// The mouth lies over the waves it fades into, or the two would cut through each
		// other. It moves from before the shore, so it is clear of them by the time it is there.
		if (WaterNearJoin(body.Row, vec3(rest.x, surface, rest.y), MOUTH_REACH) > 0.0)
			nearer = max(nearer, MOUTH_CLEARANCE / max(abs(toEye.y) / away, 0.05));
		if (nearer > 0.0) {
			vec4 moved = view.Row.ViewProjection * vec4(outWorld + toEye * min(nearer / away, 0.5), 1.0);
			gl_Position.z = moved.z / moved.w * gl_Position.w;
		}
	}
}
