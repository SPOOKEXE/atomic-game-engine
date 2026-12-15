// A ray against a box and a triangle, as `Bvh.hpp` has them term for term, for
// every shader that walks R08's trees.

vec3 RayInverse(vec3 d) {
	return vec3(
		abs(d.x) < 1e-20 ? (d.x < 0.0 ? -1e20 : 1e20) : 1.0 / d.x,
		abs(d.y) < 1e-20 ? (d.y < 0.0 ? -1e20 : 1e20) : 1.0 / d.y,
		abs(d.z) < 1e-20 ? (d.z < 0.0 ? -1e20 : 1e20) : 1.0 / d.z);
}

// Where a ray enters a box within its range, or false. Widened by its own
// rounding, with room for a device's looser division.
bool RayBox(vec3 origin, vec3 inverse, vec3 low, vec3 high, float nearest, float farthest, out float entry) {
	precise vec3 t0 = (low - origin) * inverse, t1 = (high - origin) * inverse;
	vec3 near = min(t0, t1), far = max(t0, t1);
	entry = max(max(near.x, near.y), max(near.z, nearest));
	float exit = min(min(far.x, far.y), min(far.z, farthest));
	return entry - abs(entry) * 6e-7 <= exit + abs(exit) * 6e-7;
}

struct RayShear {
	ivec3 Axis;
	vec3 Shear;
};
RayShear RayShearOf(vec3 d) {
	vec3 size = abs(d);
	RayShear shear;
	shear.Axis.z = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
	shear.Axis.x = (shear.Axis.z + 1) % 3;
	shear.Axis.y = (shear.Axis.z + 2) % 3;
	if (d[shear.Axis.z] < 0.0) shear.Axis.xy = shear.Axis.yx;
	shear.Shear = vec3(d[shear.Axis.x] / d[shear.Axis.z], d[shear.Axis.y] / d[shear.Axis.z], 1.0 / d[shear.Axis.z]);
	return shear;
}

// The watertight test of Woop, Benthin and Wald; see `RayTriangle` in Bvh.hpp.
bool RayMeetsTriangle(vec3 origin, RayShear shear, vec3 a, vec3 b, vec3 c, float nearest, float farthest, out float t, out vec2 weights) {
	t = 0.0;
	weights = vec2(0.0);
	precise vec3 pa = a - origin, pb = b - origin, pc = c - origin;
	precise float ax = pa[shear.Axis.x] - shear.Shear.x * pa[shear.Axis.z], ay = pa[shear.Axis.y] - shear.Shear.y * pa[shear.Axis.z];
	precise float bx = pb[shear.Axis.x] - shear.Shear.x * pb[shear.Axis.z], by = pb[shear.Axis.y] - shear.Shear.y * pb[shear.Axis.z];
	precise float cx = pc[shear.Axis.x] - shear.Shear.x * pc[shear.Axis.z], cy = pc[shear.Axis.y] - shear.Shear.y * pc[shear.Axis.z];
	precise float wa = cx * by - cy * bx, wb = ax * cy - ay * cx, wc = bx * ay - by * ax;
	if ((wa < 0.0 || wb < 0.0 || wc < 0.0) && (wa > 0.0 || wb > 0.0 || wc > 0.0)) return false;
	precise float total = wa + wb + wc;
	if (total == 0.0) return false;
	precise float scaled = wa * (shear.Shear.z * pa[shear.Axis.z]) + wb * (shear.Shear.z * pb[shear.Axis.z]) + wc * (shear.Shear.z * pc[shear.Axis.z]);
	t = scaled / total;
	weights = vec2(wb, wc) / total;
	return t >= nearest && t <= farthest;
}
