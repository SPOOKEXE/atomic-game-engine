// The built-in lens programs' shared half of the LensShader contract.
//
// Sampler 0 is HDR scene colour and sampler 1 is linear depth. Set 3 binding 0
// is the engine-owned LensPass block, whose layout the renderer checks against
// `LensPassUniforms`. A program may read these and write one colour; it cannot
// name a target or any other resource.

#include "projection.glsl"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D sceneColour;
layout(set = 2, binding = 1) uniform sampler2D linearDepth;

// xyz: world centre or axis, w: the named scalar. SpinPriority.z carries the
// tint as an exact 24-bit integer, 0xRRGGBB; `LensColour` unpacks it.
struct Lens {
	vec4 CentreRadius;
	vec4 AxisXInner;
	vec4 AxisYFalloff;
	vec4 AxisZStrength;
	vec4 SpinPriority;
};

layout(set = 3, binding = 0) uniform LensPass {
	mat4 ViewProjection;
	mat4 InverseViewProjection;
	vec4 Target;
	vec4 Eye;
	vec4 TimeCount;
	Lens Lenses[16];
	vec4 CameraDepth;
} pass;

bool RayAt(vec2 uv, out vec3 origin, out vec3 ray) {
	vec2 clip = ClipCoordinates(uv);
	vec4 nearPoint = pass.InverseViewProjection * vec4(clip, 0.0, 1.0);
	if (!(abs(nearPoint.w) > 1e-6) || any(isnan(nearPoint)) || any(isinf(nearPoint))) {
		return false;
	}
	vec3 nearWorld = nearPoint.xyz / nearPoint.w;
	if (any(isnan(nearWorld)) || any(isinf(nearWorld))) {
		return false;
	}
	// Orthographic pixels start on the near plane; perspective rays start at Eye.
	bool orthographic = abs(pass.InverseViewProjection[2].w) < 1e-6;
	origin = orthographic ? nearWorld : pass.Eye.xyz;
	float originDepth = dot(pass.CameraDepth, vec4(origin, 1.0));
	// An oblique far plane can cross infinity, so aim at a finite forward-depth target.
	vec3 target = WorldAtLinearDepth(pass.InverseViewProjection, pass.CameraDepth, uv, originDepth + 1.0);
	vec3 direction = target - origin;
	if (any(isnan(direction)) || any(isinf(direction))) {
		return false;
	}
	float directionLength = length(direction);
	if (!(directionLength > 1e-6) || isnan(directionLength) || isinf(directionLength)) {
		return false;
	}
	ray = direction / directionLength;
	return true;
}

bool IntersectSphere(vec3 eye, vec3 ray, vec3 centre, float radius, out float enter) {
	vec3 offset = eye - centre;
	float halfB = dot(offset, ray);
	float discriminant = halfB * halfB - dot(offset, offset) + radius * radius;
	if (discriminant < 0.0) {
		return false;
	}
	float exit = -halfB + sqrt(discriminant);
	if (exit < 0.0) {
		return false;
	}
	enter = max(-halfB - sqrt(discriminant), 0.0);
	return true;
}

// The lens record's tint in linear 0..1 RGB.
vec3 LensColour(Lens lens) {
	uint packed = uint(max(lens.SpinPriority.z, 0.0) + 0.5);
	return vec3(uvec3(packed >> 16u, packed >> 8u, packed) & uvec3(255u)) / 255.0;
}
