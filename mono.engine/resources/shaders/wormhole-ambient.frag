#version 450
#extension GL_GOOGLE_include_directive : require

// The light the far world lets through one wormhole mouth onto the scene
// around it, added to that scene before any mouth is drawn and scissored to
// its ambient sphere. Every scene pixel in reach is lit, inside the lens
// sphere too: a mouth's own draw then overwrites the pixels it bends and
// discards the ones its ray left unbent, so the scene it shows there (a wall
// around a doorway) keeps this light and no edge shows at the lens sphere.
// Kept apart from wormhole.frag so these cheap pixels do not pay for the
// march's registers.
//
// The same draw lights a mouth cube's faces, so a view through one mouth
// shows the light a mouth lets onto the ground beside it. Ambient.z is then
// the face index plus one: the viewport is that face, samplers 0 and 1 are
// the cube's strip and its device depth, and the pass matrices are the face
// camera's. Ambient.w is 1 for a far world's cube, whose sampler 1 is each
// face's linear depth (0 where it saw nothing) instead. Ambient.z is 0 for
// the view, where sampler 1 is linear depth, and -1 for a doorway's layer of
// the world through it: an image of the view's size with device depth.
//
// Sampler 0 scene colour, 1 linear (or a cube's or layer's device) depth, 2 the other
// mouth's cube strip.

#include "projection.glsl"
#include "wormhole-pass.glsl"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D sceneColour;
layout(set = 2, binding = 1) uniform sampler2D linearDepth;
layout(set = 2, binding = 2) uniform sampler2D otherCube;

// The light a mouth lets through toward `direction`: the three faces the
// direction leans toward, each read at its centre at the strip's second
// lowest mip and weighted by the squared direction component along its axis,
// so the light turns smoothly from face to face instead of stepping at the
// face edges.
vec3 CubeStripAmbient(sampler2D strip, vec3 direction) {
	int levels = textureQueryLevels(strip);
	int level = max(levels - 2, 0);
	float along;
	vec2 size = vec2(textureSize(strip, level));
	vec3 unit = normalize(direction);
	vec3 weight = unit * unit;
	vec3 light = vec3(0.0);
	for (int axis = 0; axis < 3; ++axis) {
		vec3 face = vec3(0.0);
		face[axis] = unit[axis] < 0.0 ? -1.0 : 1.0;
		light += weight[axis] * textureLod(strip, CubeStripUv(face, size, along), float(level)).rgb;
	}
	return light;
}

// Where this pixel's scene texel is: the screen position for the view, the
// face's part of the strip for a cube face.
vec2 SceneUv() {
	float face = pass.Ambient.z;
	return face > 0.5 ? vec2((face - 1.0 + inUv.x) / 6.0, inUv.y) : inUv;
}

// The scene's distance along the camera's forward axis at this pixel; 0 or
// less where a far world's face saw nothing.
float SceneDistance() {
	float stored = texture(linearDepth, SceneUv()).r;
	if (abs(pass.Ambient.z) < 0.5 || pass.Ambient.w > 0.5) {
		return stored;
	}
	vec3 point = WorldAtHardwareDepth(pass.InverseViewProjection, inUv, stored);
	return dot(pass.CameraDepth, vec4(point, 1.0));
}

// The light to add for what the far world lets through a mouth onto scene
// geometry near it; a negative alpha adds none. It comes from the far cube's
// lowest mips toward the point (straight through the throat), falling off as a
// sphere light of the mouth's bounding radius, level within that radius.
// Ambient x is the gain, y the reach in lens radii.
vec4 MouthAmbient(vec3 eye, vec3 ray, float sceneDistance) {
	float rayForward = dot(pass.CameraDepth.xyz, ray);
	if (pass.Ambient.x <= 0.0 || !(rayForward > 1e-6)) {
		return vec4(-1.0);
	}
	float eyeDepth = dot(pass.CameraDepth, vec4(eye, 1.0));
	vec3 point = eye + ray * ((sceneDistance - eyeDepth) / rayForward);
	vec3 local = (pass.WorldToMouth * vec4(point, 1.0)).xyz;
	float distanceToMouth = length(local);
	float lens = pass.Throat.z;
	if (!(distanceToMouth > 1e-4 * lens) || distanceToMouth > pass.Ambient.y * lens) {
		return vec4(-1.0);
	}
	// The point sees the mouth along -heading, and that ray carries on into the far world, here in
	// the axes of its cube. A flat opening lets it go on as it went. A ball keeps it in the plane
	// of its centre, so it leaves by the side of X and Y it came in at. Mouth B's chart has
	// its frame's Z reflected.
	vec3 heading = local / distanceToMouth;
	bool ball = pass.Mode.x < 0.5;
	bool sideB = pass.Mode.y > 0.0;
	vec3 far = vec3((ball ? heading.xy : -heading.xy) * pass.Texel.z, sideB ? heading.z : -heading.z);
	vec3 light = CubeStripAmbient(otherCube, far);
	float radius = pass.Bounds.x;
	float spread = max(distanceToMouth, radius);
	float falloff = (radius * radius) / (spread * spread);
	falloff *= 1.0 - smoothstep(0.5 * pass.Ambient.y * lens, pass.Ambient.y * lens, distanceToMouth);
	return vec4(texture(sceneColour, SceneUv()).rgb * pass.Ambient.x * light * falloff, 0.0);
}

void main() {
	vec3 eye;
	vec3 ray;
	if (!RayAt(inUv, eye, ray)) {
		discard;
	}
	float sceneDistance = SceneDistance();
	if (!(sceneDistance > 0.0)) {
		discard;
	}
	vec4 lit = MouthAmbient(eye, ray, sceneDistance);
	if (lit.a < 0.0) {
		discard;
	}
	outColour = lit;
}
