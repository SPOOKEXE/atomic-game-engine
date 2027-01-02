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

// The pieces of a scattered surface go through here too, as the quads of
// `PlacePiece`: `finVertices` then holds `ScatterPoint` rows, and one draw has all pieces of a kind.
#ifndef FIN_PACKED
bool FinIsPiece() {
	return lighting.Pieces.z > 0.0;
}

// How much further off than this corner of a quad the surface of the piece is, as a share of the distance
// to the eye. `opaque.vert` gives the corner the depth of there, as no pixel of a piece may write one:
// see "The depth of a plant" in docs/engine/IMPOSTORS.md.
float pieceBehind = 0.0;

float PieceByte(uint word, int at) {
	return float(word >> at & 255u) / 255.0;
}

// Stands a corner of a piece's quad on the skin: `inPosition` and `inNormal` are its place on the
// mesh, and `channels` what `ReadScatterPoint` reads. `seen` goes from the eye to the instance's
// origin.
//
// A quad stands for `SCATTER_SLICES` slices: it lies at the highest, and is as wide as the others look
// through it. The draw holds the highest quad of every piece first, so that each spares the pixels
// under it, and the ground's nearest last. How many a piece has goes by how tall it is seen; the others
// of the draw fold up. After them may come one quad for each piece that stands and faces the eye, to fill
// the gaps between slices that are seen edge on.
void PlacePiece(vec3 scale, vec4 rotation, vec3 seen, inout vec4 channels[4]) {
	const vec2 CORNERS[6] = vec2[6](
		vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0)
	);
	uint quad = uint(gl_VertexIndex) / 6u, many = uint(lighting.Pieces.y);
	uint slice = quad / many, at = (uint(lighting.Pieces.x) + quad % many) * 8u;
	vec2 corner = CORNERS[uint(gl_VertexIndex) % 6u];
	vec3 root = uintBitsToFloat(uvec3(finVertices[at], finVertices[at + 1u], finVertices[at + 2u]));
	vec2 folded = unpackSnorm2x16(finVertices[at + 3u]);
	vec3 normal = vec3(folded, 1.0 - abs(folded.x) - abs(folded.y));
	normal.xy -= max(-normal.z, 0.0) * vec2(normal.x >= 0.0 ? 1.0 : -1.0, normal.y >= 0.0 ? 1.0 : -1.0);
	normal = normalize(normal);
	uint first = finVertices[at + 4u], second = finVertices[at + 5u];
	vec2 wide = unpackHalf2x16(finVertices[at + 6u]), high = unpackHalf2x16(finVertices[at + 7u]);

	vec3 eye = TurnToWorld(vec4(-rotation.xyz, rotation.w), seen) + root;
	float far = max(length(eye), 1e-3), facing = dot(normal, eye) / far;
	// Seen from above a slice hides more of the next one than seen from the side. The draw has no more
	// than `Pieces.z` quads.
	float slabs = clamp(
		high.x * lighting.PieceSight.x / far * max(sqrt(1.0 - facing * facing), 0.4), 1.0,
		max(min(max(high.x * lighting.PieceSight.y, 4.0), lighting.Pieces.z * SCATTER_SLICES), 1.0)
	) / SCATTER_SLICES;
	// Before the skin has their mean colour alone, as many go as it has gained of that, one here and one
	// there: `ScatterSeen` in engine-scatter.glsl, with the distance instead of the pixel.
	float seen_ = 1.0 - smoothstep(0.35, 0.9, 0.9 * far / lighting.PieceSight.z);
	bool stands = float(slice) >= lighting.Pieces.z, folds = float(first >> 16) / 65536.0 >= seen_ || facing > 0.5;

	// A stack that lies over the world has its ways of the ground from the turned normal.
	bool laid = (first >> 7 & 1u) != 0u;
	vec3 right, ahead;
	ScatterFrame(SHELL_TURN * (laid ? TurnToWorld(rotation, normal) : normal), right, ahead);
	float turn = float(first >> 16) / 65535.0 * 6.2831853;
	vec2 turned = vec2(cos(turn), sin(turn)), place;
	mat2x3 across = mat2x3(right * turned.x + ahead * turned.y, ahead * turned.x - right * turned.y);
	vec3 x = across[0] * SHELL_TURN, y = across[1] * SHELL_TURN;
	if (laid) {
		vec4 back = vec4(-rotation.xyz, rotation.w);
		x = TurnToWorld(back, x);
		y = TurnToWorld(back, y);
	}
	float rise, apart = 1.0 / SCATTER_SHAPE_LAYERS;
	// How far along the tile the line of sight goes while it falls by the piece's height.
	vec2 slant = vec2(0.0);
	if (stands) {
		float round_ = lighting.Pieces.w;
		float top = 1.0 - smoothstep(0.25 * round_, max(0.6 * round_, 1e-3), abs(facing));
		vec3 side = normalize(cross(normal, eye) + 1e-6);
		place = vec2(dot(side, x), dot(side, y)) * corner.x;
		rise = (corner.y * 0.5 + 0.5) * top;
		folds = folds || top <= 0.0;
	} else {
		float step_ = 1.0 - (float(slice) + 0.5 / SCATTER_SLICES) / slabs;
		folds = folds || step_ <= 0.0;
		rise = 1.0 - pow(1.0 - max(step_, 0.0), lighting.PieceSight.w);
		float slab = rise - 1.0 + pow(1.0 - max(step_ - 1.0 / slabs, 0.0), lighting.PieceSight.w);
		apart = slab / SCATTER_SLICES;
		float half_ = (1.0 + wide.y * rise * rise) / (1.0 + wide.y) * (rise < high.y ? PieceByte(first, 8) : 1.0);
		// Seen all but edge on it would go on for ever, or past the eye.
		float tall = high.x * lighting.PieceCoat.x, under = dot(eye, normal) + rise * tall;
		under = (under < 0.0 ? -1.0 : 1.0) * max(abs(under), slab * tall * max(far / wide.x / 6.0, 1.25));
		vec2 away = -vec2(dot(eye, x), dot(eye, y)) / under * tall / wide.x;
		// Whatever the slices under this one have is seen through it, towards the eye.
		vec2 shift = away * (slab - apart);
		place = corner * half_ - mix(min(shift, 0.0), max(shift, 0.0), lessThan(corner, vec2(0.0)));
		slant = away - place * tall / under;
		// A shape that leans has a plane of its own, so that one scale lies over the next. Of any other
		// the middle of what is between the quad and the next one is taken.
		float leans = lighting.PieceCoat.w, lies = leans * place.x + SCATTER_SCALE_UNEVEN * (PieceByte(second, 24) - 0.5);
		vec2 surface = lighting.PieceCoat.yz + lies;
		if (leans == 0.0) surface = clamp(surface, vec2(rise - slab), vec2(rise));
		float drop = (rise - 0.5 * (surface.x + surface.y)) / max(1.0 + leans * slant.x, 0.5);
		// Blades of a tuft that came nearer than that would stand in front of the taller pieces among them, and
		// at the bottom the ground would cover them.
		if ((first >> 6 & 1u) != 0u) drop = 0.75 * slab;
		pieceBehind = max(-tall / under, 0.0) * clamp(drop, -slab, 2.0 * slab);
	}
	if (folds) place = vec2(0.0), rise = 0.0;
	engineShell = max(rise * high.x, 2e-3);
	vec3 rest = root + (x * place.x + y * place.y) * wide.x;
	vec3 size = mix(vec3(1e-6), scale, notEqual(scale, vec3(0.0)));
	inPosition = rest / size;
	inNormal = normal * size;
	inTexCoord = vec2(0.0);
	inJoints = uvec4(0u);
	inWeights = vec4(0.0);
	// Two numbers in one are kept clear of whole ones, as what lies between corners is not exact: the
	// row of its pictures and its turn; its tint and in steps of 4 its shine, below zero for a tuft; the
	// light it gets and in 4000ths of its height how far the next slice down is, below zero for a
	// quad that stands.
	channels[2] = vec4(place, rise, float(first & 31u) + 0.05 + float(first >> 16) / 65535.0 * 0.9);
	float tint = 1.0 + PieceByte(second, 0) * 2.0 + floor(PieceByte(second, 16) * 63.0) * 4.0;
	float below = floor(apart * 4000.0) + 0.1 + PieceByte(second, 8) * 0.8;
	channels[3] = vec4(slant, (first >> 6 & 1u) != 0u ? -tint : tint, stands ? -below : below);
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
