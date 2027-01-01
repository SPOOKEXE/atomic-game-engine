#version 450

// Splashes where rain lands, from the ring `gpu-particle-field.comp` writes:
// each splash is a crown of droplets thrown up off the surface, facing the
// camera, and a ripple ring stamped flat on it, both gone within a second.
// The fall direction rides along in the second row for a renderer that wants
// to stand them on it.
// Instance 2n is splash n's crown and 2n + 1 its ring; a spent or empty slot
// collapses out of view.

layout(set = 0, binding = 0, std430) readonly buffer Splashes {
	uvec4 count;
	vec4 rows[];
} splashes;

layout(set = 1, binding = 0) uniform Frame {
	mat4 ViewProjection;
	vec4 CameraRight;
	vec4 CameraUp;
	// x the clock, y the ring's capacity, z the crown's life, w the ring's.
	vec4 Clock;
	// xyz the way up at the camera.
	vec4 WorldUp;
} frame;

layout(location = 0) out vec2 outCorner;
layout(location = 1) flat out vec2 outKindAge;
layout(location = 2) out vec3 outWorldPosition;

void main() {
	uint splash = uint(gl_InstanceIndex) / 2u;
	uint kind = uint(gl_InstanceIndex) & 1u;
	vec4 placed = splashes.rows[splash * 2u];
	vec4 facing = splashes.rows[splash * 2u + 1u];
	float age = frame.Clock.x - placed.w;
	float life = kind == 0u ? frame.Clock.z : frame.Clock.w;
	vec2 corner = vec2((gl_VertexIndex & 1) == 0 ? -1.0 : 1.0, (gl_VertexIndex & 2) == 0 ? -1.0 : 1.0);
	outCorner = corner;
	outKindAge = vec2(float(kind), age / life);
	// Dry ground and leaves throw drops up and show no ring.
	if (facing.w <= 0.0 || (kind == 1u && facing.w < 1.0) || age < 0.0 || age > life || splash >= uint(frame.Clock.y)) {
		gl_Position = vec4(-4.0, -4.0, 0.0, 1.0);
		outWorldPosition = placed.xyz;
		return;
	}
	// Rain mostly lands on level ground, so both stand on world up: the
	// direction back up the fall would tilt a ring into the floor in wind.
	vec3 up = frame.WorldUp.xyz;
	vec3 world;
	if (kind == 0u) {
		// The crown stands on the surface, six centimetres across.
		vec3 right = frame.CameraRight.xyz;
		vec3 rise = normalize(up - right * dot(up, right));
		world = placed.xyz + right * corner.x * 0.03 + rise * (corner.y * 0.035 + 0.035);
	} else {
		// The ring lies on the surface and spreads to eight centimetres.
		vec3 tangent = normalize(abs(up.y) < 0.99 ? cross(up, vec3(0.0, 1.0, 0.0)) : cross(up, vec3(1.0, 0.0, 0.0)));
		vec3 bitangent = cross(up, tangent);
		world = placed.xyz + up * 0.01 + (tangent * corner.x + bitangent * corner.y) * 0.08;
	}
	outWorldPosition = world;
	gl_Position = frame.ViewProjection * vec4(world, 1.0);
}
