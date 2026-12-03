#version 450
#extension GL_GOOGLE_include_directive : require

// The light the far world lets through one wormhole mouth onto the scene
// around it, drawn before that mouth's lens draw and scissored to its ambient
// sphere. Pixels the lens draw covers (a ray that meets the lens sphere with
// no scene geometry in front of it) are left to it, so the two draws together
// write what one draw did. Pixels a mouth drawn earlier lensed are left too.
// Kept apart from wormhole.frag so these cheap pixels do not pay for the
// march's registers.
//
// Sampler 0 scene colour, 1 linear depth, 2 the other mouth's cube strip.

#include "projection.glsl"
#include "wormhole-pass.glsl"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D sceneColour;
layout(set = 2, binding = 1) uniform sampler2D linearDepth;
layout(set = 2, binding = 2) uniform sampler2D otherCube;

// The strip's colour at its lowest mips: one texel per face, then a pair.
// This is the light a mouth lets through toward `direction`.
vec3 CubeStripAmbient(sampler2D strip, vec3 direction) {
	int levels = textureQueryLevels(strip);
	int level = max(levels - 2, 0);
	float along;
	vec2 size = vec2(textureSize(strip, level));
	return textureLod(strip, CubeStripUv(direction, size, along), float(level)).rgb;
}

// Light the far world lets through a mouth onto scene geometry near it, from
// the far cube's lowest mips toward the point (straight through the throat),
// falling off as a sphere light of the mouth's bounding radius. Outside the
// lens only; Ambient x is the gain, y the reach in lens radii.
vec4 MouthAmbient(vec3 eye, vec3 ray) {
	float rayForward = dot(pass.CameraDepth.xyz, ray);
	if (pass.Ambient.x <= 0.0 || !(rayForward > 1e-6)) {
		return vec4(-1.0);
	}
	float sceneDistance = texture(linearDepth, inUv).r;
	float eyeDepth = dot(pass.CameraDepth, vec4(eye, 1.0));
	vec3 point = eye + ray * ((sceneDistance - eyeDepth) / rayForward);
	vec3 local = (pass.WorldToMouth * vec4(point, 1.0)).xyz;
	float distanceToMouth = length(local);
	float lens = pass.Throat.z;
	if (distanceToMouth <= lens || distanceToMouth > pass.Ambient.y * lens) {
		return vec4(-1.0);
	}
	// Straight through: the far side's chart direction, in its cube's axes.
	vec3 heading = local / distanceToMouth;
	float drawn = pass.Mode.y;
	// The point sees the mouth along -heading, and that ray carries on into the far world.
	vec3 far = drawn < 0.0 ? vec3(-heading.xy * pass.Texel.z, heading.z) : -heading;
	vec3 light = CubeStripAmbient(otherCube, far);
	float radius = pass.Bounds.x;
	float falloff = (radius * radius) / (distanceToMouth * distanceToMouth);
	falloff *= 1.0 - smoothstep(0.5 * pass.Ambient.y * lens, pass.Ambient.y * lens, distanceToMouth);
	vec4 scene = texture(sceneColour, inUv);
	return vec4(scene.rgb * (1.0 + pass.Ambient.x * light * falloff), scene.a);
}

void main() {
	vec3 eye;
	vec3 ray;
	if (!RayAt(inUv, eye, ray)) {
		discard;
	}
	vec3 origin = (pass.WorldToMouth * vec4(eye, 1.0)).xyz;
	vec3 direction = normalize(mat3(pass.WorldToMouth) * ray);
	float enter;
	bool meets = MeetsLens(origin, direction, enter);
	float sceneDistance = texture(linearDepth, inUv).r;
	float eyeDepth = dot(pass.CameraDepth, vec4(eye, 1.0));
	float rayForward = dot(pass.CameraDepth.xyz, ray);
	if ((meets && sceneDistance > eyeDepth + rayForward * enter) || CoveredByLens(eye, ray, sceneDistance)) {
		discard;
	}
	vec4 lit = MouthAmbient(eye, ray);
	if (lit.a < 0.0) {
		discard;
	}
	outColour = lit;
}
