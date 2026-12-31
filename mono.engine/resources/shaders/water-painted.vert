#version 450
#extension GL_GOOGLE_include_directive : require

// The surface of water that was painted: chunks of a field, as smooth ground is, with the
// waves of its body where it lies level. It hands over what `water-surface.vert` does.

#include "water-common.glsl"

layout(set = 0, binding = 0) uniform sampler2DArray shoreNow;
layout(set = 0, binding = 1) uniform sampler2DArray shoreLast;

layout(set = 1, binding = 0) uniform View {
	WaterView Row;
} view;
layout(set = 1, binding = 1) uniform Body {
	WaterBodyRow Row;
} body;
layout(set = 1, binding = 2) uniform Waves {
	WaterWaveRow Row[WATER_MAXIMUM_WAVES];
} waves;

#define TERRAIN_BLOCK 3
#include "terrain-chunk.glsl"
#include "water-waves.glsl"

layout(location = 0) out vec3 outWorld;
layout(location = 1) out vec2 outRest;
layout(location = 2) out vec4 outFlow;
layout(location = 3) out vec3 outWater;
layout(location = 4) out vec3 outNormal;
layout(location = 5) out vec4 outChannel;
layout(location = 6) out float outWidth;
layout(location = 8) out float outLuck;

void main() {
	TerrainVertex vertex = LoadTerrainVertex();
	vec3 rest = vertex.Place + terrain.At.xyz;
	// The twin of `water::PaintedWaveShare`.
	float share = smoothstep(0.85, 0.98, vertex.Normal.y);
	vec3 offset = WaterWavesOver(rest.xz, share, vertex.Cell).Wave.Offset;
	outWorld = rest + offset;
	outRest = rest.xz;
	outFlow = vec4(body.Row.Flow.xyz, 0.0);
	outWater = vec3(share, body.Row.Place.w, rest.y);
	outNormal = vertex.Normal;
	outChannel = vec4(0.0);
	outWidth = 0.0;
	outLuck = 0.0;
	gl_Position = terrain.ViewProjection * vec4(vertex.Place + offset, 1.0);
}
