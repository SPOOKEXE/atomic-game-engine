// What every water pass is told about the view and the body it draws. The rows
// are packed by `render/src/water/WaterGpu.hpp`.

#ifndef WATER_COMMON_GLSL
#define WATER_COMMON_GLSL

const int WATER_MAXIMUM_WAVES = 16;
const int WATER_MAXIMUM_WAKES = 20;
const int WATER_WAKE_MARKS = 8;
const int WATER_MAXIMUM_LAMPS = 8;

// `render::WaterKind`.
const int WATER_OCEAN = 0;
const int WATER_RECTANGLE = 1;
const int WATER_ELLIPSE = 2;
const int WATER_RIVER = 3;
const int WATER_CELLS = 4;
const int WATER_PAINTED = 5;

// Metres light goes in water for each metre of depth, once its flat surface has bent it. `rise`
// is the height of a metre of its way in air.
float WaterSlant(float rise) {
	rise = clamp(rise, 0.0, 1.0);
	return inversesqrt(1.0 - (1.0 - rise * rise) / (1.333 * 1.333));
}

struct WaterView {
	mat4 ViewProjection;
	mat4 InverseViewProjection;
	mat4 LightViewProjection;
	// xyz the eye, w the water clock wrapped at 1024 s.
	vec4 Eye;
	// Dot with a homogeneous world point gives its axial camera depth.
	vec4 CameraDepth;
	// xy one pixel in UV, z the far depth, w the near depth.
	vec4 Screen;
	// x 1 with an environment image, y rain over 10 mm/h, z metres one pixel covers a
	// metre from the eye, w how far off all water counts as with parallel rays, or 0.
	vec4 Images;
	// xyz the way sunlight travels, w 1 with the colour clear things give it and 2 where that
	// fades at the side of its map.
	vec4 Sun;
	vec4 SunColour;
	vec4 Ambient;
	// As the lighting pass has them.
	vec4 Shadow;
	vec4 FogColour;
	vec4 Fog;
	// x 1 where the view refuses reflections and y 1 where it refuses refraction, or, for
	// `water-picture.frag`, x the step it is drawn in, see there, and y 1 where only what falls
	// is drawn, z wakes,
	// w texels of the images of what the scene is made of for each pixel, or 0 without them. A
	// body has the wind over it.
	vec4 Wind;
	// Where rivers become paint on the ground, `TerrainDevice::RiverSwitch`.
	vec4 Paint;
	// In xyz what X, Y and Z of the water's frame are in the world. Round water has a frame of its own,
	// and the image of the sky and the normals of the scene are the world's, see `WATER_TO_WORLD`.
	vec4 World[3];
	// Lamps that glint on the water: xyz where they are, w 1 while there is one, and rgb their light.
	vec4 LampPlace[WATER_MAXIMUM_LAMPS];
	vec4 LampColour[WATER_MAXIMUM_LAMPS];
	// The part of the picture that water mirrors, its low and its high corner in UV.
	vec4 Mirrored;
};
// A way of the water's frame as the world has it, by the uniform block `view`.
#define WATER_TO_WORLD(way) (mat3(view.Row.World[0].xyz, view.Row.World[1].xyz, view.Row.World[2].xyz) * (way))

// Water one end of a river runs into, `render::WaterJoin`. A larger river is a rectangle.
struct WaterJoin {
	// xy its middle over X and Z, zw half its size.
	vec4 Place;
	// As the body's own.
	vec4 Axes;
	// x its kind, y the height of its surface at rest, z 1 where there is one.
	vec4 Shape;
};

// The map of a shore, `render::WaterShoreRow`.
struct WaterShoreRow {
	// xy the low corner over X and Z, z metres a cell, w how far the map took over from
	// the one before it, 0 to 1.
	vec4 Box;
	// xy cells, z headings of the map and w of the one before it. None is the open sea.
	vec4 Maps;
	// xy metres from that corner to the one of the map before it, zw 1 where the map and the
	// one before it have walls.
	vec4 Last;
};

// How deep in the box of the shore `place` is: metres from its nearest side over 0 and out
// of it under that. x for the map, y for the one before it where that still counts.
vec2 WaterShoreInside(WaterShoreRow row, vec2 place) {
	if (row.Maps.z <= 0.0) return vec2(-1.0);
	vec2 size = row.Maps.xy * row.Box.z, over = place - row.Box.xy;
	vec2 sides = min(over, size - over);
	float now = min(sides.x, sides.y);
	if (row.Box.w >= 1.0 || row.Maps.w <= 0.0) return vec2(now, -1.0);
	over -= row.Last.xy;
	sides = min(over, size - over);
	return vec2(now, min(sides.x, sides.y));
}

struct WaterBodyRow {
	// xyz the middle of the surface at rest, w metres to the bed.
	vec4 Place;
	// xy the body's X axis over X and Z, zw its Z axis.
	vec4 Axes;
	// xy half its size, z the shore fade, w the kind.
	vec4 Extent;
	// Grid: xy its middle in the body's axes, z cells a side. w how crowded its crests are
	// where they start to be white, `WhiteCrestsFrom`.
	vec4 Grid;
	// How the grid stretches: x metres for each unit, y the exponent, for X;
	// zw the same for Z.
	vec4 Stretch;
	// xyz the current, w waves.
	vec4 Flow;
	// rgb light scattered back, a share a metre adds.
	vec4 Colour;
	// rgb share lost a metre, a foam.
	vec4 Absorption;
	// rgb foam, a metres of water that foam at the shore.
	vec4 Foam;
	// x refraction, y roughness, z ripples, w metres of wet shore.
	vec4 Look;
	// x cells along X, y cells along Z, z metres a cell, w first row. A river: x sections,
	// y quads along each stretch between two sections, z quads across. A rectangle: x 1 when
	// it is a box in the air, y 1 while its sides and its bottom are drawn, z 1 when the eye
	// is in it or about to be.
	vec4 Rows;
	// xy the wind over it along X and Z in metres a second, z metres its waves wash up a
	// shore, w 1 where the ground is painted with it from afar, as `RiverSwitch` says.
	vec4 Wind;
	// What waves wet: x seconds until it is dry, y how much it shines until then, z 1 where the
	// relief of the ground is at hand, w how strong the net of light on the bed is.
	vec4 Drying;
	// The pattern of that light. x how far lines under the waves take its place, y how often
	// the mean of the body's own picture goes into 1, or 0 where it has none, z how far the
	// picture has moved, in copies.
	vec4 Net;
	// xy the picture's left to right over X and Z, in copies a metre. z `ShoreGathering` of its
	// waves.
	vec4 NetWay;
	// A river's first end and its last.
	WaterJoin Joins[2];
	WaterShoreRow Shore;
};

struct WaterWaveRow {
	vec4 Shape;
	vec4 Motion;
};

// A moving body in the water, or a splash.
struct WaterWake {
	// xyz where it cuts the surface, w its radius.
	vec4 Place;
	// x how white the ring round it is, 0 to 1, y how many marks there are, one for a splash, and
	// z metres from its place past which there is nothing of it.
	vec4 Motion;
	// Where it came by, the newest first: xyz the place and w how much foam is left there, 0 to 1.
	vec4 Marks[WATER_WAKE_MARKS];
};

// One river cross-section, `render::WaterSectionRow`.
struct WaterSection {
	// xyz the middle of the surface, w half the width.
	vec4 Centre;
	// xy to the right bank over X and Z, z depth, w metres a second.
	vec4 Right;
	// xyz the way it runs, w white water.
	vec4 Along;
	// x metres along the river, y metres below the lip of the fall it is part of or comes
	// from, z foam brought down from there, w metres the middle of the water stands below
	// `Centre`, and less toward the banks as the depth is.
	vec4 Way;
	// x how much earth it carries, 0 to 1, y metres it stands over the still water it runs into, z what tells
	// the fall it is part of or comes from from others, 0 to 1.
	vec4 Carries;
};

vec2 WaterToWorld(WaterBodyRow body, vec2 local) {
	return body.Place.xz + body.Axes.xy * local.x + body.Axes.zw * local.y;
}

vec2 WaterToLocal(WaterBodyRow body, vec2 world) {
	vec2 offset = world - body.Place.xz;
	return vec2(dot(offset, body.Axes.xy), dot(offset, body.Axes.zw));
}

// Metres from a place in the body's axes to its edge, negative outside. The
// twin of `EdgeOf` in WaterField.cpp.
float WaterEdgeOf(int kind, vec2 halfSize, vec2 local) {
	if (kind == WATER_OCEAN || kind == WATER_CELLS || kind == WATER_PAINTED) return 1e9;
	vec2 inside = abs(local);
	if (kind == WATER_RECTANGLE) return min(halfSize.x - inside.x, halfSize.y - inside.y);
	vec2 share = inside / halfSize;
	float radius = length(share);
	if (radius < 0.0001) return min(halfSize.x, halfSize.y);
	return (1.0 - radius) / (length(share / halfSize) / radius);
}

float WaterEdge(WaterBodyRow body, vec2 local) {
	return WaterEdgeOf(int(body.Extent.w), body.Extent.xy, local);
}

// Whether the water ends in the air at its sides and its bottom, and not at ground.
bool WaterEnclosed(WaterBodyRow body) {
	return int(body.Extent.w) == WATER_RECTANGLE && body.Rows.x > 0.5;
}

// Whether it was painted beside smooth ground, in any shape.
bool WaterPainted(WaterBodyRow body) {
	return int(body.Extent.w) == WATER_PAINTED;
}

// Metres until a ray leaves the box of an enclosed body, 0 where it does not enter it. The
// waves on top do not count.
float WaterExit(WaterBodyRow body, vec3 from, vec3 ray) {
	vec3 at = vec3(WaterToLocal(body, from.xz), from.y - body.Place.y);
	vec3 along = vec3(dot(ray.xz, body.Axes.xy), dot(ray.xz, body.Axes.zw), ray.y);
	along = mix(vec3(1e-7), along, greaterThan(abs(along), vec3(1e-7)));
	vec3 low = (vec3(-body.Extent.xy, -body.Place.w) - at) / along, high = (vec3(body.Extent.xy, 0.0) - at) / along;
	vec3 last = max(low, high);
	return max(min(last.x, min(last.y, last.z)), 0.0);
}

// Metres from a place to the edge of the water a river runs into, negative
// outside.
float WaterJoinEdge(WaterJoin join, vec2 place) {
	vec2 offset = place - join.Place.xy;
	vec2 local = vec2(dot(offset, join.Axes.xy), dot(offset, join.Axes.zw));
	return WaterEdgeOf(int(join.Shape.x), join.Place.zw, local);
}

// 1 where the two surfaces are level, 0 where one falls to the other.
float WaterJoinLevel(WaterJoin join, float surface) {
	return 1.0 - smoothstep(0.1, 0.5, abs(surface - join.Shape.y));
}

// 1 on a river within `reach` metres of the water it runs into, or inside it, 0
// elsewhere.
float WaterNearJoin(WaterBodyRow body, vec3 rest, float reach) {
	float near = 0.0;
	for (int end = 0; end < 2; end++) {
		WaterJoin join = body.Joins[end];
		if (join.Shape.z < 0.5 || WaterJoinEdge(join, rest.xz) < -reach) continue;
		near = max(near, WaterJoinLevel(join, rest.y));
	}
	return near;
}

// How far a river has gone over to the water it runs into: 0 outside that shore
// or well above its surface, 1 a little way in and by the middle of a stream. `middle` is 0 at the
// river's banks, which give way as soon as they are inside the shore.
float WaterJoined(WaterBodyRow body, vec3 rest, float middle) {
	float joined = 0.0;
	for (int end = 0; end < 2; end++) {
		WaterJoin join = body.Joins[end];
		if (join.Shape.z < 0.5) continue;
		// The drawn shore is straight between vertices, a little inside the true
		// one, and the bed would show between them if this gave way at once.
		float inside = WaterJoinEdge(join, rest.xz) - 0.25;
		float bank = smoothstep(0.0, 0.6, inside) * (1.0 - smoothstep(0.0, 0.7, middle));
		float over = clamp(0.7 * min(join.Place.z, join.Place.w) - 0.25, 0.1, 4.0);
		joined = max(joined, WaterJoinLevel(join, rest.y) * max(smoothstep(0.0, over, inside), bank));
	}
	return joined;
}

#endif
