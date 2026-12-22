#version 450
#extension GL_GOOGLE_include_directive : require

// One mouth of a doorway too flat to bend a ray (`IsFlatDoorway` in
// WormholeLens.hpp), over the lit HDR frame.
//
// Such a doorway is a hole: a ray that crosses the mouth's plane inside the
// opening carries straight on at the other mouth. The world there was drawn
// from the eye through the opening into a layer of this view's size, so the
// pixel shows that layer's own texel, with the sky behind what it left
// uncovered. Nothing is taken from a cube, which is seen from the mouth's
// centre: from anywhere else it has no texel for the side of a pillar the
// centre cannot see. Every other pixel is discarded, so the scene shows there:
// the wall around the opening, and whatever stands in front of it.
//
// A doorway to another world shows a picture of it instead (`DoorwayPicture`):
// pixel for pixel when this view's eye took it, laid on the opening when another
// eye did, and one plain colour while there is none.
//
// Sampler 0 linear depth, 1 the layer (premultiplied, coverage in alpha) or the picture,
// 2 the world environment (equirect, the sky pass's image).

#include "projection.glsl"
#include "wormhole-pass.glsl"
#include "wormhole-surface.glsl"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D linearDepth;
layout(set = 2, binding = 1) uniform sampler2D farWorld;
layout(set = 2, binding = 2) uniform sampler2D environmentImage;

void main() {
	vec3 eye;
	vec3 ray;
	if (!RayAt(inUv, eye, ray)) {
		discard;
	}
	vec3 origin = (pass.WorldToMouth * vec4(eye, 1.0)).xyz;
	vec3 direction = mat3(pass.WorldToMouth) * ray;
	float meet = abs(direction.z) > 1e-6 ? -origin.z / direction.z : -1.0;
	if (!(meet > 0.0)) {
		discard;
	}
	WormholeSurface surface;
	surface.Kind = int(pass.Mode.x + 0.5);
	surface.Size = pass.Size.xyz;
	if (!(OpeningDistance(surface, (origin + direction * meet).xy) < 0.0)) {
		discard;
	}
	float sceneDistance = texture(linearDepth, inUv).r;
	float eyeDepth = dot(pass.CameraDepth, vec4(eye, 1.0));
	if (sceneDistance <= eyeDepth + dot(pass.CameraDepth.xyz, ray) * meet ||
		CoveredByLens(eye, ray, sceneDistance) || ShowsRider(eye, ray, sceneDistance)) {
		discard;
	}
	int picture = int(pass.Picture.x + 0.5);
	if (picture == 3) {
		outColour = vec4(pass.PictureRect.rgb, 1.0);
		return;
	}
	vec2 uv = inUv;
	if (picture == 1) {
		uv = inUv * pass.PictureRect.xy + pass.PictureRect.zw;
	} else if (picture == 2) {
		// Laid on the opening: the pixel its taker saw through the same point.
		vec4 clip = pass.PictureFromWorld * vec4(eye + ray * meet, 1.0);
		uv = clip.w > 1e-6 ? vec2(0.5 + 0.5 * clip.x / clip.w, 0.5 - 0.5 * clip.y / clip.w) : vec2(0.5);
	}
	if (picture != 0) {
		vec2 texel = 0.5 / vec2(textureSize(farWorld, 0));
		outColour = vec4(textureLod(farWorld, clamp(uv, texel, 1.0 - texel), 0.0).rgb, 1.0);
		return;
	}
	vec4 far = texture(farWorld, inUv);
	vec3 sky = vec3(0.0);
	if (pass.Sky.x > 0.5) {
		// Out of the drawn mouth's chart (mouth B's is reflected), into the
		// other mouth's axes, which a doorway keeps.
		vec3 local = pass.Mode.y > 0.0 ? vec3(direction.xy * pass.Texel.z, -direction.z) : direction;
		sky = texture(environmentImage, EnvironmentUv(normalize(mat3(pass.OtherToWorld) * local))).rgb;
	}
	outColour = vec4(far.rgb + (1.0 - far.a) * sky, 1.0);
}
