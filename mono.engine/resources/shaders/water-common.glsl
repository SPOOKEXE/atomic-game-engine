// What every water pass is told about the view and the body it draws. The rows
// are packed by `render/src/water/WaterGpu.hpp`.

#ifndef WATER_COMMON_GLSL
#define WATER_COMMON_GLSL

const int WATER_MAXIMUM_WAVES = 16;
const int WATER_MAXIMUM_WAKES = 16;

// `render::WaterKind`.
const int WATER_OCEAN = 0;
const int WATER_RECTANGLE = 1;
const int WATER_ELLIPSE = 2;
const int WATER_RIVER = 3;
const int WATER_CELLS = 4;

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
	// x 1 with an environment image, y rain over 10 mm/h, zw unused.
	vec4 Images;
	// xyz the way sunlight travels, w unused.
	vec4 Sun;
	vec4 SunColour;
	vec4 Ambient;
	// As the lighting pass has them.
	vec4 Shadow;
	vec4 FogColour;
	vec4 Fog;
	// xy the wind over X and Z, z wakes, w unused.
	vec4 Wind;
};

struct WaterBodyRow {
	// xyz the middle of the surface at rest, w metres to the bed.
	vec4 Place;
	// xy the body's X axis over X and Z, zw its Z axis.
	vec4 Axes;
	// xy half its size, z the shore fade, w the kind.
	vec4 Extent;
	// Grid: xy its middle in the body's axes, z cells a side, w unused.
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
	// x sections or cells along X, y cells along Z, z metres a cell, w first row.
	vec4 Rows;
};

struct WaterWaveRow {
	vec4 Shape;
	vec4 Motion;
};

// A moving body in the water.
struct WaterWake {
	// xyz where it cuts the surface, w its radius.
	vec4 Place;
	// xy its velocity over X and Z, z metres a second it met the surface at.
	vec4 Motion;
};

// One river cross-section, `render::WaterSectionRow`.
struct WaterSection {
	// xyz the middle of the surface, w half the width.
	vec4 Centre;
	// xy to the right bank over X and Z, z depth, w metres a second.
	vec4 Right;
	// xyz the way it runs, w white water.
	vec4 Along;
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
float WaterEdge(WaterBodyRow body, vec2 local) {
	int kind = int(body.Extent.w);
	if (kind == WATER_OCEAN || kind == WATER_CELLS) return 1e9;
	vec2 inside = abs(local);
	if (kind == WATER_RECTANGLE) return min(body.Extent.x - inside.x, body.Extent.y - inside.y);
	vec2 share = inside / body.Extent.xy;
	float radius = length(share);
	if (radius < 0.0001) return min(body.Extent.x, body.Extent.y);
	return (1.0 - radius) / (length(share / body.Extent.xy) / radius);
}

#endif
