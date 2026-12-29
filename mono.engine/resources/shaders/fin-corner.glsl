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
