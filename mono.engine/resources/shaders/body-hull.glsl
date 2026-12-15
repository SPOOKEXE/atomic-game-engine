// One convex solid at a time in its own space, sized: a body's shape, one of
// the world's convex colliders stretched along its axes, or a mesh triangle.
// What touches it is worked out against `hullPoints` and `hullPlanes`, with
// its corners, faces and edges named through `Topo...`.
//
// Define `BODY_WORLD_SHAPES_BINDING` to read the world's shapes too.

#ifdef BODY_WORLD_SHAPES_BINDING
layout(set = 0, binding = BODY_WORLD_SHAPES_BINDING, std430) readonly buffer WorldShapes {
	BodyShape rows[];
} worldShapes;
#endif

const uint TOPO_BODY = 0u;
const uint TOPO_WORLD = 1u;
const uint TOPO_TRIANGLE = 2u;

// Where the solid's corners and faces are listed.
uint topoFrom = TOPO_BODY;
uint topoShape = 0u;
vec3 hullPoints[BODY_HULL_POINTS];
vec4 hullPlanes[BODY_HULL_FACES];

uint TopoPointCount() {
#ifdef BODY_WORLD_SHAPES_BINDING
	if (topoFrom == TOPO_WORLD) return worldShapes.rows[topoShape].PointCount;
#endif
	if (topoFrom == TOPO_TRIANGLE) return 3u;
	return shapes.rows[topoShape].PointCount;
}

// The faces that part the solid from others. A triangle has one, its front.
uint TopoFaceCount() {
#ifdef BODY_WORLD_SHAPES_BINDING
	if (topoFrom == TOPO_WORLD) return worldShapes.rows[topoShape].FaceCount;
#endif
	if (topoFrom == TOPO_TRIANGLE) return 1u;
	return shapes.rows[topoShape].FaceCount;
}

// The planes edges name: a triangle's front, then a side for each edge.
uint TopoPlaneCount() {
	return topoFrom == TOPO_TRIANGLE ? 4u : TopoFaceCount();
}

uint TopoEdgeCount() {
#ifdef BODY_WORLD_SHAPES_BINDING
	if (topoFrom == TOPO_WORLD) return worldShapes.rows[topoShape].EdgeCount;
#endif
	if (topoFrom == TOPO_TRIANGLE) return 3u;
	return shapes.rows[topoShape].EdgeCount;
}

// A face's first corner in the loops, and its count from bit 16.
uint TopoFaceSpan(uint face) {
#ifdef BODY_WORLD_SHAPES_BINDING
	if (topoFrom == TOPO_WORLD) return worldShapes.rows[topoShape].Faces[face];
#endif
	if (topoFrom == TOPO_TRIANGLE) return 3u << 16u;
	return shapes.rows[topoShape].Faces[face];
}

uint TopoLoopCorner(uint index) {
#ifdef BODY_WORLD_SHAPES_BINDING
	if (topoFrom == TOPO_WORLD) return worldShapes.rows[topoShape].Loops[index >> 2u] >> (index & 3u) * 8u & 0xFFu;
#endif
	if (topoFrom == TOPO_TRIANGLE) return index;
	return LoopCorner(topoShape, index);
}

// Two corners and the two planes either side, a byte each.
uint TopoEdge(uint edge) {
#ifdef BODY_WORLD_SHAPES_BINDING
	if (topoFrom == TOPO_WORLD) return worldShapes.rows[topoShape].Edges[edge];
#endif
	if (topoFrom == TOPO_TRIANGLE) return edge | (edge == 2u ? 0u : edge + 1u) << 8u | (edge + 1u) << 24u;
	return shapes.rows[topoShape].Edges[edge];
}

void LoadBodyHull(uint shape, float scale) {
	topoFrom = TOPO_BODY;
	topoShape = shape;
	uint points = shapes.rows[shape].PointCount, faces = shapes.rows[shape].FaceCount;
	for (uint at = 0u; at < points; at++)
		hullPoints[at] = shapes.rows[shape].Points[at].xyz * scale;
	for (uint face = 0u; face < faces; face++) {
		vec4 plane = shapes.rows[shape].Planes[face];
		hullPlanes[face] = vec4(plane.xyz, plane.w * scale);
	}
}

#ifdef BODY_WORLD_SHAPES_BINDING
// A shape of the world's stretched by `scale` along its own axes, which are the
// authored ones rather than a body's principal axes.
void LoadWorldHull(uint shape, vec3 scale) {
	topoFrom = TOPO_WORLD;
	topoShape = shape;
	uint points = worldShapes.rows[shape].PointCount, faces = worldShapes.rows[shape].FaceCount;
	vec4 turn = worldShapes.rows[shape].Turn;
	vec3 centre = worldShapes.rows[shape].Centre.xyz;
	for (uint at = 0u; at < points; at++)
		hullPoints[at] = (Rotate(turn, worldShapes.rows[shape].Points[at].xyz) + centre) * scale;
	for (uint face = 0u; face < faces; face++) {
		vec3 n = normalize(Rotate(turn, worldShapes.rows[shape].Planes[face].xyz) / scale);
		uint first = TopoLoopCorner(worldShapes.rows[shape].Faces[face] & 0xFFFFu);
		hullPlanes[face] = vec4(n, dot(n, hullPoints[first]));
	}
}
#endif

// A triangle seen from its front, with its corners as they are.
void LoadTriangle(vec3 a, vec3 b, vec3 c) {
	topoFrom = TOPO_TRIANGLE;
	hullPoints[0] = a;
	hullPoints[1] = b;
	hullPoints[2] = c;
	vec3 n = normalize(cross(b - a, c - a));
	hullPlanes[0] = vec4(n, dot(n, a));
	for (uint edge = 0u; edge < 3u; edge++) {
		vec3 from = hullPoints[edge], to = hullPoints[edge == 2u ? 0u : edge + 1u];
		vec3 side = normalize(cross(to - from, n));
		hullPlanes[edge + 1u] = vec4(side, dot(side, from));
	}
}

vec3 HullCorner(uint face, uint at) {
	uint span = TopoFaceSpan(face);
	uint count = span >> 16u;
	return hullPoints[TopoLoopCorner((span & 0xFFFFu) + (at >= count ? at - count : at))];
}

// Cuts the part of a segment above a face out of it, by the face's sides.
void ClipToFace(uint face, vec3 p, vec3 d, inout float t0, inout float t1) {
	uint count = TopoFaceSpan(face) >> 16u;
	vec3 n = hullPlanes[face].xyz;
	vec3 from = HullCorner(face, 0u);
	for (uint at = 0u; at < count; at++) {
		vec3 to = HullCorner(face, at + 1u);
		vec3 side = cross(to - from, n);
		float start = dot(side, p - from), along = dot(side, d);
		if (abs(along) < 1e-9) {
			if (start > 0.0) t1 = -1.0;
		} else if (along > 0.0)
			t1 = min(t1, -start / along);
		else
			t0 = max(t0, -start / along);
		from = to;
	}
}

// How far past a seam a triangle's face reaches, for each metre of height: just
// more than the bend `BodyEdgeBits` still calls flat. Between the faces of a seam
// bent away by less there is a wedge over neither, and nothing else holds a ball
// in it.
const float SEAM_REACH = 0.06;

// Whether a point is over the loaded triangle's face.
bool OverTriangle(vec3 q, float height, uint edges) {
	for (uint edge = 0u; edge < 3u; edge++) {
		float past = dot(hullPlanes[edge + 1u].xyz, q) - hullPlanes[edge + 1u].w;
		bool seam = (edges & 1u << edge) == 0u;
		if (past > (seam ? SEAM_REACH * abs(height) : 0.0)) return false;
	}
	return true;
}

// A round core from `p` to `p + d` against the loaded solid. Points come out on
// the solid's surface with the gap to the round surface, and the normal from
// the solid to the core. For a triangle, `edges` holds a bit for each edge that
// may be touched, so a mesh's flat and hollow seams push nothing sideways.
uint RoundOnHull(vec3 p, vec3 d, float radius, float most, uint edges, out vec3 normal, out vec4 points[4]) {
	uint faces = TopoFaceCount(), edgeCount = TopoEdgeCount();
	float dd = dot(d, d);
	float enter = 0.0, leave = 1.0, best = -1e30;
	uint bestFace = 0u;
	for (uint face = 0u; face < faces; face++) {
		vec4 plane = hullPlanes[face];
		float start = dot(plane.xyz, p) - plane.w, along = dot(plane.xyz, d);
		float least = start + min(along, 0.0);
		if (least > best) {
			best = least;
			bestFace = face;
		}
		if (abs(along) < 1e-9) {
			if (start > 0.0) leave = -1.0;
		} else if (along > 0.0)
			leave = min(leave, -start / along);
		else
			enter = max(enter, -start / along);
	}
	if (best - radius > most) return 0u;
	// A triangle is no solid: the core is over it only within its sides.
	bool sheet = topoFrom == TOPO_TRIANGLE;
	bool inside = !sheet && enter <= leave;
	float nearest = 1e30;
	vec3 onHull = vec3(0.0), onCore = vec3(0.0);
	bool onFace = false;
	if (!inside) {
		for (uint end = 0u; end < (dd > 0.0 ? 2u : 1u); end++) {
			vec3 q = p + d * float(end);
			for (uint face = 0u; face < faces; face++) {
				vec4 plane = hullPlanes[face];
				float height = dot(plane.xyz, q) - plane.w;
				if ((!sheet && height <= 0.0) || height >= nearest) continue;
				if (sheet) {
					if (!OverTriangle(q, height, edges)) continue;
				} else {
					float t0 = 0.0, t1 = 1.0;
					ClipToFace(face, q, vec3(0.0), t0, t1);
					if (t1 < t0) continue;
				}
				nearest = height;
				onCore = q;
				onHull = q - plane.xyz * height;
				onFace = true;
			}
		}
		// Over a triangle's face, its edges have nothing nearer to say.
		for (uint edge = 0u; edge < edgeCount && !(sheet && onFace); edge++) {
			if (sheet && (edges & 1u << edge) == 0u) continue;
			uint word = TopoEdge(edge);
			vec3 a = hullPoints[word & 0xFFu];
			vec3 e = hullPoints[word >> 8u & 0xFFu] - a;
			vec3 r = p - a;
			float ee = dot(e, e), ed = dot(e, d), er = dot(e, r), dr = dot(d, r);
			float s = 0.0, across = dd * ee - ed * ed;
			if (across > 1e-6 * dd * ee) s = clamp((ed * er - dr * ee) / across, 0.0, 1.0);
			float t = clamp((s * ed + er) / ee, 0.0, 1.0);
			if (dd > 0.0) s = clamp((t * ed - dr) / dd, 0.0, 1.0);
			float apart = distance(p + s * d, a + t * e);
			// Behind a triangle's front is not a way out of it.
			if (sheet && dot(p + s * d - a - t * e, hullPlanes[0].xyz) < 0.1 * apart) continue;
			if (apart < nearest) {
				nearest = apart;
				onCore = p + s * d;
				onHull = a + t * e;
				onFace = false;
			}
		}
		if (nearest > 1e29) return 0u;
	}
	bool touching = inside || (!sheet && nearest < 1e-5);
	if (touching)
		normal = hullPlanes[bestFace].xyz;
	else if (sheet && (onFace || nearest < 1e-5))
		normal = hullPlanes[0].xyz;
	else
		normal = (onCore - onHull) / nearest;
	// Lying along a face: a point at each end of the length above it.
	vec4 plane = hullPlanes[sheet ? 0u : bestFace];
	if (dd > 0.0 && (touching || dot(normal, plane.xyz) > 0.98)) {
		float t0 = 0.0, t1 = 1.0;
		ClipToFace(sheet ? 0u : bestFace, p, d, t0, t1);
		if (t1 - t0 > 0.05) {
			for (uint at = 0u; at < 2u; at++) {
				vec3 q = p + d * (at == 0u ? t0 : t1);
				float height = dot(plane.xyz, q) - plane.w;
				points[at] = vec4(q - plane.xyz * height, height - radius);
			}
			normal = plane.xyz;
			return 2u;
		}
	}
	if (touching) {
		vec3 q = dot(plane.xyz, d) < 0.0 ? p + d : p;
		points[0] = vec4(q - plane.xyz * best, best - radius);
		return 1u;
	}
	points[0] = vec4(onHull, nearest - radius);
	return 1u;
}
