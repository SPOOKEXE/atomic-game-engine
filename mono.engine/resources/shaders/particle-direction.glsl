// The device's copy of `effects::PackDirection` and `UnpackDirection`: a unit
// vector in sixteen bits, folded onto an octahedron whose point is up.

uint PackDirection(vec3 direction) {
	float sum = abs(direction.x) + abs(direction.y) + abs(direction.z);
	if (!(sum > 0.0)) return 128u | (128u << 8u);
	vec2 flat_ = direction.xz / sum;
	if (direction.y < 0.0) {
		flat_ = (1.0 - abs(flat_.yx)) * vec2(flat_.x < 0.0 ? -1.0 : 1.0, flat_.y < 0.0 ? -1.0 : 1.0);
	}
	uvec2 bytes = uvec2(clamp(flat_ * 127.0 + 128.5, 0.0, 255.0));
	return bytes.x | (bytes.y << 8u);
}

vec3 UnpackDirection(uint bits) {
	vec2 flat_ = (vec2(float(bits & 0xFFu), float((bits >> 8u) & 0xFFu)) - 128.0) / 127.0;
	vec3 direction = vec3(flat_.x, 1.0 - abs(flat_.x) - abs(flat_.y), flat_.y);
	if (direction.y < 0.0) {
		direction.xz =
			(1.0 - abs(flat_.yx)) * vec2(flat_.x < 0.0 ? -1.0 : 1.0, flat_.y < 0.0 ? -1.0 : 1.0);
	}
	return normalize(direction);
}
