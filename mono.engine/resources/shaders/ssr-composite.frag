#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface-planes.glsl"

// Screen-space reflections over the lit image, added through Fresnel: the
// surface's reflectance (water's 0.04 scaled by Specular, or the albedo for
// metal), widened toward grazing angles by Karis' analytic environment BRDF,
// and kept out of baked occlusion. The engine has no image-based specular of
// its own, so this is the only ambient reflection a glossy surface gets.

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D reflectionImage;
layout(set = 2, binding = 1) uniform sampler2D normalImage;
layout(set = 2, binding = 2) uniform sampler2D materialImage;
layout(set = 2, binding = 3) uniform sampler2D albedoImage;
layout(set = 2, binding = 4) uniform sampler2D depthImage;
layout(set = 3, binding = 0) uniform Composite {
	mat4 InverseViewProjection;
	vec4 CameraDepth;
	// xyz the eye, w the far depth.
	vec4 Eye;
	// xy lit UV to G-buffer UV.
	vec4 Geometry;
} composite;

vec3 ClipWorld(vec2 uv, float distance) {
	vec4 start = composite.InverseViewProjection * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
	vec4 step = composite.InverseViewProjection[2];
	float raw = (distance * start.w - dot(composite.CameraDepth, start)) /
				(dot(composite.CameraDepth, step) - distance * step.w);
	vec4 world = start + raw * step;
	return world.xyz / world.w;
}

// Karis, "Physically based shading on mobile": the split-sum environment BRDF
// fitted analytically.
vec3 EnvironmentBrdf(vec3 reflectance, float roughness, float facing) {
	const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
	const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
	vec4 r = roughness * c0 + c1;
	float a004 = min(r.x * r.x, exp2(-9.28 * facing)) * r.x + r.y;
	vec2 scale = vec2(-1.04, 1.04) * a004 + r.zw;
	return reflectance * scale.x + scale.y;
}

void main() {
	vec4 reflected = texture(reflectionImage, inUv);
	float depth = texture(depthImage, inUv).r;
	if (reflected.a <= 0.0 || depth >= composite.Eye.w * 0.999) {
		outColour = vec4(0.0);
		return;
	}
	vec2 geometry = inUv * composite.Geometry.xy;
	vec4 packed = texture(normalImage, geometry);
	vec3 normal = normalize(packed.xyz * 2.0 - 1.0);
	vec4 material = texture(materialImage, geometry);
	vec3 albedo = texture(albedoImage, geometry).rgb;
	vec3 world = ClipWorld(inUv, depth);
	vec3 toEye = normalize(composite.Eye.xyz - world);
	float facing = clamp(dot(normal, toEye), 0.0, 1.0);
	vec3 reflectance = mix(vec3(0.04 * clamp(material.a, 0.0, 1.0)), albedo, SurfaceMetalness(packed.a, material.g));
	vec3 response = EnvironmentBrdf(reflectance, clamp(material.r, 0.0, 1.0), facing);
	outColour = vec4(reflected.rgb * response * reflected.a * clamp(material.b, 0.0, 1.0), 0.0);
}
