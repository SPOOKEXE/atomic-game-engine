// A body's hull, A, against the solid `body-hull.glsl` has loaded, B. The two
// are parted by the best of their face normals and edge pairs, and a face
// contact is cut to the four points that hold it up. Everything is in A's
// space, A's centre the origin.

// B in A's space.
vec3 pointsB[BODY_HULL_POINTS];
vec4 planesB[BODY_HULL_FACES];

vec3 CornerOf(bool ofB, uint shape, float scale, uint face, uint at) {
	if (ofB) {
		uint span = TopoFaceSpan(face);
		uint count = span >> 16u;
		return pointsB[TopoLoopCorner((span & 0xFFFFu) + (at >= count ? at - count : at))];
	}
	uint span = shapes.rows[shape].Faces[face];
	uint count = span >> 16u;
	return shapes.rows[shape].Points[LoopCorner(shape, (span & 0xFFFFu) + (at >= count ? at - count : at))].xyz * scale;
}

uint FaceSides(bool ofB, uint shape, uint face) {
	return (ofB ? TopoFaceSpan(face) : shapes.rows[shape].Faces[face]) >> 16u;
}

// B is placed by `turn` and `shift`. A triangle B is touched from its front
// only, and only across the edges `edges` has a bit for; normals that push A behind it
// or along it are not chosen. The normal runs from A to B.
uint HullsMeet(Solid a, vec4 turn, vec3 shift, float most, uint edges, out vec3 normal, out vec4 points[4]) {
	bool sheet = topoFrom == TOPO_TRIANGLE;
	uint pointsOfA = shapes.rows[a.Shape].PointCount, pointsOfB = TopoPointCount();
	uint facesOfA = shapes.rows[a.Shape].FaceCount, facesOfB = TopoFaceCount();
	for (uint at = 0u; at < pointsOfB; at++)
		pointsB[at] = Rotate(turn, hullPoints[at]) + shift;
	for (uint face = 0u; face < TopoPlaneCount(); face++) {
		vec3 n = Rotate(turn, hullPlanes[face].xyz);
		planesB[face] = vec4(n, hullPlanes[face].w + dot(n, shift));
	}
	vec3 front = planesB[0].xyz;
	// A normal from A to a triangle must run against its front.
	const float AGAINST = -0.1;

	float bestA = -1e30, bestB = -1e30;
	uint faceA = 0u, faceB = 0u;
	for (uint face = 0u; face < facesOfA; face++) {
		vec4 plane = shapes.rows[a.Shape].Planes[face];
		float least = 1e30;
		for (uint at = 0u; at < pointsOfB; at++)
			least = min(least, dot(plane.xyz, pointsB[at]));
		least -= plane.w * a.Scale;
		if (least > most) return 0u;
		if (sheet && (edges != 7u || dot(plane.xyz, front) > AGAINST)) continue;
		if (least > bestA) {
			bestA = least;
			faceA = face;
		}
	}
	for (uint face = 0u; face < facesOfB; face++) {
		vec4 plane = planesB[face];
		float least = 1e30;
		for (uint at = 0u; at < pointsOfA; at++)
			least = min(least, dot(plane.xyz, shapes.rows[a.Shape].Points[at].xyz));
		least = least * a.Scale - plane.w;
		if (least > bestB) {
			bestB = least;
			faceB = face;
		}
	}
	if (bestB > most) return 0u;

	float bestEdge = -1e30;
	vec3 edgeNormal = vec3(0.0), edgeA = vec3(0.0), edgeB = vec3(0.0), alongA = vec3(0.0), alongB = vec3(0.0);
	uint edgesOfA = shapes.rows[a.Shape].EdgeCount, edgesOfB = TopoEdgeCount();
	for (uint one = 0u; one < edgesOfA; one++) {
		uint word = shapes.rows[a.Shape].Edges[one];
		vec3 n0 = shapes.rows[a.Shape].Planes[word >> 16u & 0xFFu].xyz;
		vec3 n1 = shapes.rows[a.Shape].Planes[word >> 24u].xyz;
		vec3 p = shapes.rows[a.Shape].Points[word & 0xFFu].xyz * a.Scale;
		vec3 d = shapes.rows[a.Shape].Points[word >> 8u & 0xFFu].xyz * a.Scale - p;
		vec3 arcA = cross(n1, n0);
		for (uint two = 0u; two < edgesOfB; two++) {
			if (sheet && (edges & 1u << two) == 0u) continue;
			uint other = TopoEdge(two);
			vec3 m0 = -planesB[other >> 16u & 0xFFu].xyz, m1 = -planesB[other >> 24u].xyz;
			// The pair only bounds the sum of both solids where the arcs of
			// its faces cross on the ball of normals.
			float c0 = dot(m0, arcA), c1 = dot(m1, arcA);
			if (c0 * c1 >= 0.0) continue;
			vec3 arcB = cross(m1, m0);
			float d0 = dot(n0, arcB), d1 = dot(n1, arcB);
			if (d0 * d1 >= 0.0 || c0 * d1 <= 0.0) continue;
			vec3 q = pointsB[other & 0xFFu], e = pointsB[other >> 8u & 0xFFu] - q;
			vec3 n = cross(d, e);
			float size = dot(n, n);
			if (size < 1e-5 * dot(d, d) * dot(e, e)) continue;
			n /= sqrt(size);
			if (dot(n, p) < 0.0) n = -n;
			float apart = dot(n, q - p);
			if (apart > most) return 0u;
			if (sheet && dot(n, front) > AGAINST) continue;
			if (apart > bestEdge) {
				bestEdge = apart;
				edgeNormal = n;
				edgeA = p;
				edgeB = q;
				alongA = d;
				alongB = e;
			}
		}
	}

	uint count;
	// Faces win ties, for the points they bring, and a triangle's front wins
	// wider ones, since what lies past its sides is not known.
	float tie = sheet ? 0.01 : 0.002;
	if (bestEdge > max(bestA, bestB) + tie) {
		float dd = dot(alongA, alongA), ee = dot(alongB, alongB), de = dot(alongA, alongB);
		vec3 r = edgeA - edgeB;
		float dr = dot(alongA, r), er = dot(alongB, r);
		float s = clamp((de * er - dr * ee) / max(dd * ee - de * de, 1e-12), 0.0, 1.0);
		float t = clamp((s * de + er) / ee, 0.0, 1.0);
		normal = edgeNormal;
		points[0] = vec4(0.5 * (edgeA + s * alongA + edgeB + t * alongB), bestEdge);
		return 1u;
	}
	bool onB = bestB > bestA + (sheet ? -tie : 0.001);
	uint face = onB ? faceB : faceA;
	vec4 plane = onB ? planesB[face] : vec4(shapes.rows[a.Shape].Planes[face].xyz, shapes.rows[a.Shape].Planes[face].w * a.Scale);
	uint facing = 0u;
	float least = 1e30;
	for (uint at = 0u; at < (onB ? facesOfA : facesOfB); at++) {
		float with = dot(plane.xyz, onB ? shapes.rows[a.Shape].Planes[at].xyz : planesB[at].xyz);
		if (with < least) {
			least = with;
			facing = at;
		}
	}
	vec4 other = onB ? vec4(shapes.rows[a.Shape].Planes[facing].xyz, shapes.rows[a.Shape].Planes[facing].w * a.Scale) : planesB[facing];
	uint sides = FaceSides(onB, a.Shape, face), corners = FaceSides(!onB, a.Shape, facing);
	vec3 from = CornerOf(onB, a.Shape, a.Scale, face, 0u);
	vec3 u = normalize(CornerOf(onB, a.Shape, a.Scale, face, 1u) - from);
	OpenPoints(u, cross(plane.xyz, u));
	// Corners of the far face that lie over the near one, and where its edges
	// cross the near one's sides.
	vec4 lowest = vec4(0.0, 0.0, 0.0, 1e30);
	vec3 q0 = CornerOf(!onB, a.Shape, a.Scale, facing, 0u);
	for (uint at = 0u; at < corners; at++) {
		vec3 q1 = CornerOf(!onB, a.Shape, a.Scale, facing, at + 1u);
		bool over = true;
		vec3 r0 = from;
		for (uint side = 0u; side < sides; side++) {
			vec3 r1 = CornerOf(onB, a.Shape, a.Scale, face, side + 1u);
			vec3 edge = r1 - r0, out_ = cross(edge, plane.xyz);
			float s0 = dot(out_, q0 - r0), s1 = dot(out_, q1 - r0);
			if (s0 > 0.0) over = false;
			if (s0 * s1 < 0.0) {
				vec3 p = mix(q0, q1, s0 / (s0 - s1));
				float along = dot(p - r0, edge);
				if (along >= 0.0 && along <= dot(edge, edge)) OfferPoint(vec4(p, dot(plane.xyz, p) - plane.w));
			}
			r0 = r1;
		}
		float height = dot(plane.xyz, q0) - plane.w;
		if (over) OfferPoint(vec4(q0, height));
		if (height < lowest.w) lowest = vec4(q0, height);
		q0 = q1;
	}
	// Corners of the near face that lie under the far one.
	if (least < -0.05) {
		vec3 r = from;
		for (uint side = 0u; side < sides; side++) {
			vec3 p = r + plane.xyz * ((other.w - dot(other.xyz, r)) / least);
			bool under = true;
			vec3 c0 = CornerOf(!onB, a.Shape, a.Scale, facing, 0u);
			for (uint at = 0u; at < corners; at++) {
				vec3 c1 = CornerOf(!onB, a.Shape, a.Scale, facing, at + 1u);
				if (dot(cross(c1 - c0, other.xyz), p - c0) > 0.0) under = false;
				c0 = c1;
			}
			if (under) OfferPoint(vec4(p, dot(plane.xyz, p) - plane.w));
			r = CornerOf(onB, a.Shape, a.Scale, face, side + 1u);
		}
	}
	count = ClosePoints(points);
	if (count == 0u && max(bestA, bestB) < 0.0 && !sheet) points[count++] = lowest;
	for (uint at = 0u; at < count; at++)
		points[at].xyz -= plane.xyz * 0.5 * points[at].w;
	normal = onB ? -plane.xyz : plane.xyz;
	return count;
}
