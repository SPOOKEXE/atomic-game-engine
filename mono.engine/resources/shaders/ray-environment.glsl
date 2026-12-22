// A sky image as a light to aim at (R08): 64 by 32 cells of even angle, each as
// likely as it is bright. `ray-environment.comp` fills the buffer and
// `path-trace.comp`, which declares it as `distribution`, samples it.

const uint ENVIRONMENT_ACROSS = 64u, ENVIRONMENT_DOWN = 32u;
// Each row's running share of its own light, then the rows' of all of it, then
// the whole.
const uint ENVIRONMENT_ROWS = ENVIRONMENT_ACROSS * ENVIRONMENT_DOWN;
const uint ENVIRONMENT_TOTAL = ENVIRONMENT_ROWS + ENVIRONMENT_DOWN;

// The sky pass's own mapping.
vec2 EnvironmentCoordinate(vec3 direction) {
	return vec2(atan(direction.x, direction.z) / 6.283185307 + 0.5, asin(clamp(direction.y, -1.0, 1.0)) / -3.14159265 + 0.5);
}
vec3 EnvironmentDirection(vec2 uv) {
	float turn = (uv.x - 0.5) * 6.283185307, rise = (0.5 - uv.y) * 3.14159265;
	return vec3(sin(turn) * cos(rise), sin(rise), cos(turn) * cos(rise));
}
