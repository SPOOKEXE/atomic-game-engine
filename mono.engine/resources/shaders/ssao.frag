#version 450
#extension GL_GOOGLE_include_directive : require

#include "projection.glsl"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outOcclusion;

layout(set = 2, binding = 0) uniform sampler2D depthImage;
layout(set = 2, binding = 1) uniform sampler2D normalImage;

layout(set = 3, binding = 0) uniform Pass {
	mat4 InverseViewProjection;
	mat4 LightViewProjection;
	vec4 Planes;
	vec4 Target;
	vec4 Direction;
	vec4 Ambient;
	vec4 OutdoorAmbient;
	vec4 Direct;
	vec4 Eye;
	vec4 CameraDepth;
	vec4 FogColour;
	// xy: where the fog starts and ends. zw: `LensMiddle`.
	vec4 Fog;
	vec4 Shadow;
} pass;

float Hash(vec2 value) {
	return fract(sin(dot(value, vec2(12.9898, 78.233))) * 43758.5453);
}

vec3 WorldAt(vec2 uv, float distance) {
	return WorldAtLinearDepth(pass.InverseViewProjection, pass.CameraDepth, pass.Fog.zw, uv, distance);
}

void main() {
	float centre = texture(depthImage, inUv).r;
	// Sky pixels leave on depth alone, before the normal fetch they never use.
	if (centre >= pass.Planes.y) {
		outOcclusion = vec4(1.0);
		return;
	}
	vec4 packed = texture(normalImage, inUv * pass.Target.zw);
	vec3 normal = packed.xyz * 2.0 - 1.0;
	if (packed.a < 0.5) {
		outOcclusion = vec4(1.0);
		return;
	}

	normal = normalize(normal);
	vec3 origin = WorldAt(inUv, centre);
	// What a metre covers of the picture falls with distance, except with parallel rays:
	// there it is as if every surface stood where a lens of 70 degrees shows the same.
	float away = ParallelRays(pass.InverseViewProjection)
		? 1.428 * length(pass.InverseViewProjection[1].xyz)
		: centre;
	float turn = Hash(gl_FragCoord.xy) * 6.2831853;
	float blocked = 0.0;
	for (int index = 0; index < SSAO_SAMPLE_COUNT; index++) {
		float along = (float(index) + 0.5) / float(SSAO_SAMPLE_COUNT);
		float angle = turn + along * 12.5663706;
		vec2 at = inUv + vec2(cos(angle), sin(angle)) * along * SSAO_RADIUS_WORLD_UNITS / max(away, 1.0);
		float around = texture(depthImage, at).r;
		if (around >= pass.Planes.y) {
			continue;
		}
		vec3 delta = WorldAt(at, around) - origin;
		float span = length(delta);
		if (span > 1e-4) {
			float facing = max(dot(normal, delta / span) - 0.02, 0.0);
			blocked += facing * smoothstep(1.0, 0.0, span / SSAO_RADIUS_WORLD_UNITS);
		}
	}
	outOcclusion = vec4(clamp(1.0 - blocked / float(SSAO_SAMPLE_COUNT), 0.0, 1.0));
}
