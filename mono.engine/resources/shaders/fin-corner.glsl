// The fins of a shelled surface: each edge of each triangle stands up as a quad from the
// skin to the outermost layer, but only where the surface turns away from the eye. There
// the layers are seen edge on and the gaps between them show; a fin fills them.
//
// Drawn without vertex or index input, eighteen corners a triangle: the three edges, two
// triangles each. A corner is one vertex of the mesh at the foot or the top, so a fin
// asks nothing of its neighbours and folded skin needs no table of edges.

layout(set = 0, binding = 7, std430) readonly buffer FinIndices {
	uint finIndices[];
};

#ifdef FIN_PACKED
// Bindings are numbered by counting outside Vulkan, so the two in between are declared.
layout(set = 0, binding = 5, std430) readonly buffer FinUnusedRows {
	uint finUnusedRows[];
};
layout(set = 0, binding = 6, std430) readonly buffer FinUnusedVertices {
	uint finUnusedVertices[];
};
#else
layout(set = 0, binding = 6, std430) readonly buffer FinVertices {
	uint finVertices[];
};

// `assets::MeshVertex` as words.
void LoadFinVertex(uint vertex) {
	const uint WORDS = 12u;
	uint at = vertex * WORDS;
	inPosition = uintBitsToFloat(uvec3(finVertices[at], finVertices[at + 1u], finVertices[at + 2u]));
	inNormal = uintBitsToFloat(uvec3(finVertices[at + 3u], finVertices[at + 4u], finVertices[at + 5u]));
	inTexCoord = uintBitsToFloat(uvec2(finVertices[at + 6u], finVertices[at + 7u]));
	uvec2 joints = uvec2(finVertices[at + 8u], finVertices[at + 9u]);
	uvec2 weights = uvec2(finVertices[at + 10u], finVertices[at + 11u]);
	inJoints = uvec4(joints.x & 0xFFFFu, joints.x >> 16u, joints.y & 0xFFFFu, joints.y >> 16u);
	inWeights = vec4(unpackUnorm2x16(weights.x), unpackUnorm2x16(weights.y));
}
#endif

// The slices of the plants of a scattered surface go through here too, as the quads of
// `PlacePlant`: `finVertices` then holds `ScatterPoint` rows and `ParameterState.w` is below 0.
#ifndef FIN_PACKED
bool FinIsPlant() {
	return lighting.ParameterState.w < 0.0;
}

float PlantByte(uint word, int at) {
	return float(word >> at & 255u);
}

// Stands a corner of a plant's quad on the skin: `inPosition` and `inNormal` are its place on the
// mesh, and `channels` what `ReadScatterPoint` reads. A slice lies flat at the layer drawn. With
// `ParameterState.w` at -2 the quad stands and faces the eye, to fill the gaps between slices that
// are seen edge on. `seen` goes from the eye to the instance's origin.
void PlacePlant(vec3 scale, vec4 rotation, vec3 seen, inout vec4 channels[4]) {
	const vec2 CORNERS[6] = vec2[6](
		vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0)
	);
	uint at = uint(gl_VertexIndex) / 6u * 8u;
	vec2 corner = CORNERS[uint(gl_VertexIndex) % 6u];
	vec3 root = uintBitsToFloat(uvec3(finVertices[at], finVertices[at + 1u], finVertices[at + 2u]));
	vec2 folded = unpackSnorm2x16(finVertices[at + 3u]);
	vec3 normal = vec3(folded, 1.0 - abs(folded.x) - abs(folded.y));
	normal.xy -= max(-normal.z, 0.0) * vec2(normal.x >= 0.0 ? 1.0 : -1.0, normal.y >= 0.0 ? 1.0 : -1.0);
	normal = normalize(normal);
	uint first = finVertices[at + 4u], second = finVertices[at + 5u];
	vec2 wide = unpackHalf2x16(finVertices[at + 6u]), high = unpackHalf2x16(finVertices[at + 7u]);
	// A stack that lies over the world has its ways of the ground from the turned normal.
	bool laid = (first >> 28 & 1u) != 0u;
	vec3 right, ahead;
	ScatterFrame(SHELL_TURN * (laid ? TurnToWorld(rotation, normal) : normal), right, ahead);
	bool stands = lighting.ParameterState.w < -1.5;
	vec2 off;
	if (stands) {
		vec3 eye = TurnToWorld(vec4(-rotation.xyz, rotation.w), seen) + root;
		float round_ = floor(lighting.View.w / 4.0) / 63.0, facing = abs(dot(normal, normalize(eye)));
		float top = high.x * (1.0 - smoothstep(0.25 * round_, max(0.6 * round_, 1e-3), facing));
		vec3 side = normalize(cross(normal, eye) + 1e-6);
		side = SHELL_TURN * (laid ? TurnToWorld(rotation, side) : side);
		off = vec2(dot(side, right), dot(side, ahead)) * corner.x * wide.x * (top > 0.0 ? 1.0 + wide.y * step(0.0, corner.y) : 0.0);
		// Not quite down to the skin, which is no plant.
		engineShell = mix(min(0.004, top), top, corner.y * 0.5 + 0.5);
	} else {
		// Each a little off the layer, so that plants cut by the same one do not lie in one plane.
		engineShell = clamp(lighting.View.w + (PlantByte(second, 0) / 255.0 - 0.5) * 0.7 * lighting.ParameterState.y, 2e-3, 1.0);
		float rise = engineShell / max(high.x, 1e-4);
		float reach = wide.x * (1.0 + wide.y * rise * rise) * (rise < high.y ? PlantByte(second, 24) / 255.0 : 1.0);
		off = corner * (rise <= 1.0 ? reach : 0.0);
	}
	vec3 aside = (right * off.x + ahead * off.y) * SHELL_TURN;
	vec3 rest = root + (laid ? TurnToWorld(vec4(-rotation.xyz, rotation.w), aside) : aside);
	vec3 size = mix(vec3(1e-6), scale, notEqual(scale, vec3(0.0)));
	inPosition = rest / size;
	inNormal = normal * size;
	inTexCoord = vec2(0.0);
	inJoints = uvec4(0u);
	inWeights = vec4(0.0);
	channels[2] = vec4(off, float(first & 15u) * 256.0 + PlantByte(first, 4), PlantByte(first, 12) * 256.0 + PlantByte(first, 20));
	channels[3] = vec4(PlantByte(second, 0) * 256.0 + PlantByte(second, 8), PlantByte(second, 16) / 255.0, stands ? 1.0 : 0.0, 0.0);
}
#endif

float finTop = 0.0;

// The mesh vertex this corner stands on. `ParameterState` holds the range drawn: its first
// index in two halves, as a float is exact to 2^24 only, and the vertex its indices count from.
uint LoadFinCorner() {
	const uint END[6] = uint[6](0u, 1u, 1u, 0u, 1u, 0u);
	const uint TOP[6] = uint[6](0u, 0u, 1u, 0u, 1u, 1u);
	uint corner = uint(gl_VertexIndex) % 18u;
	uint edge = corner / 6u;
	finTop = float(TOP[corner % 6u]);
	uint first = uint(lighting.ParameterState.y) | uint(lighting.ParameterState.z) << 16u;
	uint index = first + uint(gl_VertexIndex) / 18u * 3u + (edge + END[corner % 6u]) % 3u;
	return finIndices[index] + uint(lighting.ParameterState.w);
}

// Sets the layer the corner stands at. A fin sinks into the skin where the surface faces
// the eye, by its own vertex alone, so neighbours stay joined and none of them pops.
//
// `View.w` holds two numbers here: in steps of 4 how far round from the silhouette fins
// stand, of 63, and in the rest how high their top is, where 1 is the outermost layer.
void RaiseFin(vec3 normal, vec3 seen) {
	float round_ = floor(lighting.View.w / 4.0) / 63.0, top = mod(lighting.View.w, 4.0);
	float facing = abs(dot(normalize(normal), normalize(seen)));
	engineShell = finTop * top * (1.0 - smoothstep(0.25 * round_, max(0.6 * round_, 1e-3), facing));
}
