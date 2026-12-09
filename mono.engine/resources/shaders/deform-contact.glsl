// Contactor distances for the SkinContact kernels. The including kernel
// declares `contactors` (vec4 rows, `CONTACTOR_ROWS` per contactor) and
// `bricks` (float distances) first. The CPU twin is
// `scene::meshdeform::ContactorDistance`.

#ifndef DEFORM_CONTACT_GLSL
#define DEFORM_CONTACT_GLSL

float SampleBrick(uint first, int n, vec3 minimum, float cell, vec3 point, out vec3 gradient) {
	vec3 grid = (point - minimum) / cell;
	vec3 clamped = clamp(grid, vec3(0.0), vec3(float(n - 1)));
	vec3 base = min(floor(clamped), vec3(float(n - 2)));
	vec3 f = clamped - base;
	int x = int(base.x), y = int(base.y), z = int(base.z);
#define BRICK(dx, dy, dz) bricks.values[first + uint((x + dx) + n * ((y + dy) + n * (z + dz)))]
	float c000 = BRICK(0, 0, 0), c100 = BRICK(1, 0, 0), c010 = BRICK(0, 1, 0), c110 = BRICK(1, 1, 0);
	float c001 = BRICK(0, 0, 1), c101 = BRICK(1, 0, 1), c011 = BRICK(0, 1, 1), c111 = BRICK(1, 1, 1);
#undef BRICK
	float x00 = c000 + (c100 - c000) * f.x, x10 = c010 + (c110 - c010) * f.x;
	float x01 = c001 + (c101 - c001) * f.x, x11 = c011 + (c111 - c011) * f.x;
	float y0 = x00 + (x10 - x00) * f.y, y1 = x01 + (x11 - x01) * f.y;
	float distance = y0 + (y1 - y0) * f.z;
	float dx = ((c100 - c000) * (1.0 - f.y) + (c110 - c010) * f.y) * (1.0 - f.z) +
			   ((c101 - c001) * (1.0 - f.y) + (c111 - c011) * f.y) * f.z;
	float dy = (x10 - x00) * (1.0 - f.z) + (x11 - x01) * f.z;
	float dz = y1 - y0;
	gradient = SafeNormalize(vec3(dx, dy, dz), vec3(0.0, 1.0, 0.0));
	vec3 outside = (grid - clamped) * cell;
	float away = length(outside);
	if (away > 0.0) {
		distance += away;
		gradient = outside / away;
	}
	return distance;
}

// A contactor's signed distance at a world point and its unit world gradient.
float ContactorDistance(uint contactor, vec3 point, out vec3 gradient) {
	uint row = contactor * CONTACTOR_ROWS;
	vec4 placement = contactors.rows[row];
	vec4 rotation = contactors.rows[row + 1u];
	vec4 size = contactors.rows[row + 2u];
	vec4 extra = contactors.rows[row + 3u];
	vec3 p = RotateByQuaternion(ConjugateQuaternion(rotation), point - placement.xyz);
	uint shape = uint(placement.w + 0.5);
	vec3 local = vec3(0.0, 1.0, 0.0);
	float distance = 3.0e38;
	if (shape == SHAPE_SPHERE) {
		local = SafeNormalize(p, vec3(0.0, 1.0, 0.0));
		distance = length(p) - size.w;
	} else if (shape == SHAPE_CAPSULE) {
		vec3 axisPoint = vec3(0.0, clamp(p.y, -extra.x, extra.x), 0.0);
		local = SafeNormalize(p - axisPoint, vec3(1.0, 0.0, 0.0));
		distance = length(p - axisPoint) - size.w;
	} else if (shape == SHAPE_BOX) {
		distance = BoxDistance(p, size.xyz, local);
	} else if (shape == SHAPE_PLANE) {
		distance = p.y;
	} else if (shape == SHAPE_FIELD) {
		vec4 corner = contactors.rows[row + 4u];
		distance = SampleBrick(floatBitsToUint(extra.y), int(floatBitsToUint(extra.z)), corner.xyz, extra.w, p, local);
	}
	gradient = RotateByQuaternion(rotation, local);
	return distance;
}

// The contactor nearest `point` (most negative distance): x distance, yzw gradient;
// `index` is ~0 with no contactor.
vec4 NearestContactor(vec3 point, uint count, out uint index) {
	vec4 best = vec4(3.0e38, 0.0, 1.0, 0.0);
	index = 0xFFFFFFFFu;
	for (uint c = 0u; c < count; ++c) {
		vec3 gradient;
		float distance = ContactorDistance(c, point, gradient);
		if (distance < best.x) {
			best = vec4(distance, gradient);
			index = c;
		}
	}
	return best;
}

// `k(r) = (r / r0) exp(1 - r / r0)` with `r0 = 0.3 R`, the rim profile peaking at
// r0, faded to zero over the last 30% of the patch radius R.
float RimProfile(float distance, float radius) {
	float peak = 0.3 * radius;
	if (!(peak > 0.0) || distance <= 0.0) return 0.0;
	float r = distance / peak;
	return r * exp(1.0 - r) * (1.0 - smoothstep(0.7 * radius, radius, distance));
}

#endif
