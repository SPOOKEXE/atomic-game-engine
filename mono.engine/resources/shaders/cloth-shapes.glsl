// The shapes device cloth meets, in their own frames, as `deform::Collider`
// has them: shared by `cloth-collide.comp` and `cloth-edges.comp`.

#ifndef CLOTH_SHAPES_GLSL
#define CLOTH_SHAPES_GLSL

#define SPHERE 0u
#define CAPSULE 1u
#define BOX 2u
#define PLANE 3u

vec3 Turn(vec4 q, vec3 v) {
	vec3 twice = 2.0 * cross(q.xyz, v);
	return v + q.w * twice + cross(q.xyz, twice);
}

vec3 TurnBack(vec4 q, vec3 v) {
	return Turn(vec4(-q.xyz, q.w), v);
}

vec4 Blend(vec4 a, vec4 b, float t) {
	return normalize(mix(a, dot(a, b) < 0.0 ? -b : b, t));
}

void Closest(uint shape, vec3 size, vec3 p, out vec3 surface, out vec3 normal, out float depth) {
	if (shape == PLANE) {
		normal = vec3(0.0, 1.0, 0.0);
		surface = vec3(p.x, 0.0, p.z);
		depth = -p.y;
		return;
	}
	if (shape != BOX) {
		vec3 centre = vec3(0.0);
		if (shape == CAPSULE) centre.y = clamp(p.y, -size.y, size.y);
		vec3 offset = p - centre;
		float far = length(offset);
		normal = far > 1e-9 ? offset / far : vec3(0.0, 1.0, 0.0);
		surface = centre + normal * size.x;
		depth = size.x - far;
		return;
	}
	vec3 inside = clamp(p, -size, size);
	if (inside == p) {
		vec3 faces = size - abs(p);
		int axis = faces.x <= faces.y && faces.x <= faces.z ? 0 : (faces.y <= faces.z ? 1 : 2);
		normal = vec3(0.0);
		normal[axis] = p[axis] < 0.0 ? -1.0 : 1.0;
		surface = p;
		surface[axis] = normal[axis] * size[axis];
		depth = faces[axis];
		return;
	}
	vec3 offset = p - inside;
	float far = length(offset);
	surface = inside;
	normal = offset / far;
	depth = -far;
}

#endif
