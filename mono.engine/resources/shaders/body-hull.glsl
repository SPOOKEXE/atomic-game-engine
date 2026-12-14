// A round core against a hull, in the hull's own space.

vec3 HullCorner(uint shape, uint face, uint at) {
	uint span = shapes.rows[shape].Faces[face];
	uint count = span >> 16u;
	return shapes.rows[shape].Points[LoopCorner(shape, (span & 0xFFFFu) + (at >= count ? at - count : at))].xyz;
}

// Cuts the part of a segment above a face out of it, by the face's sides.
void ClipToFace(uint shape, float scale, uint face, vec3 p, vec3 d, inout float t0, inout float t1) {
	uint count = shapes.rows[shape].Faces[face] >> 16u;
	vec3 n = shapes.rows[shape].Planes[face].xyz;
	vec3 from = HullCorner(shape, face, 0u) * scale;
	for (uint at = 0u; at < count; at++) {
		vec3 to = HullCorner(shape, face, at + 1u) * scale;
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

// The core runs from `p` to `p + d`. Points come out on the hull's surface with
// the gap to the round surface, and the normal from the hull to the core.
uint RoundOnHull(
	uint shape, float scale, vec3 p, vec3 d, float radius, float most, out vec3 normal, out vec4 points[4]
) {
	uint faces = shapes.rows[shape].FaceCount, edges = shapes.rows[shape].EdgeCount;
	float dd = dot(d, d);
	float enter = 0.0, leave = 1.0, best = -1e30;
	uint bestFace = 0u;
	for (uint face = 0u; face < faces; face++) {
		vec4 plane = shapes.rows[shape].Planes[face];
		float start = dot(plane.xyz, p) - plane.w * scale, along = dot(plane.xyz, d);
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
	bool inside = enter <= leave;
	float nearest = 1e30;
	vec3 onHull = vec3(0.0), onCore = vec3(0.0);
	if (!inside) {
		for (uint end = 0u; end < (dd > 0.0 ? 2u : 1u); end++) {
			vec3 q = p + d * float(end);
			for (uint face = 0u; face < faces; face++) {
				vec4 plane = shapes.rows[shape].Planes[face];
				float height = dot(plane.xyz, q) - plane.w * scale;
				if (height <= 0.0 || height >= nearest) continue;
				float t0 = 0.0, t1 = 1.0;
				ClipToFace(shape, scale, face, q, vec3(0.0), t0, t1);
				if (t1 < t0) continue;
				nearest = height;
				onCore = q;
				onHull = q - plane.xyz * height;
			}
		}
		for (uint edge = 0u; edge < edges; edge++) {
			uint word = shapes.rows[shape].Edges[edge];
			vec3 a = shapes.rows[shape].Points[word & 0xFFu].xyz * scale;
			vec3 e = shapes.rows[shape].Points[word >> 8u & 0xFFu].xyz * scale - a;
			vec3 r = p - a;
			float ee = dot(e, e), ed = dot(e, d), er = dot(e, r), dr = dot(d, r);
			float s = 0.0, across = dd * ee - ed * ed;
			if (across > 1e-6 * dd * ee) s = clamp((ed * er - dr * ee) / across, 0.0, 1.0);
			float t = clamp((s * ed + er) / ee, 0.0, 1.0);
			if (dd > 0.0) s = clamp((t * ed - dr) / dd, 0.0, 1.0);
			float apart = distance(p + s * d, a + t * e);
			if (apart < nearest) {
				nearest = apart;
				onCore = p + s * d;
				onHull = a + t * e;
			}
		}
	}
	bool touching = inside || nearest < 1e-5;
	normal = touching ? shapes.rows[shape].Planes[bestFace].xyz : (onCore - onHull) / nearest;
	// Lying along a face: a point at each end of the length above it.
	vec4 plane = shapes.rows[shape].Planes[bestFace];
	if (dd > 0.0 && (touching || dot(normal, plane.xyz) > 0.98)) {
		float t0 = 0.0, t1 = 1.0;
		ClipToFace(shape, scale, bestFace, p, d, t0, t1);
		if (t1 - t0 > 0.05) {
			for (uint at = 0u; at < 2u; at++) {
				vec3 q = p + d * (at == 0u ? t0 : t1);
				float height = dot(plane.xyz, q) - plane.w * scale;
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
