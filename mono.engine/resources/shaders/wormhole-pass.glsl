// What the wormhole lens, doorway and ambient shaders share: the per-mouth
// uniform block, the pixel ray, the cube strip's face convention, the lens
// sphere test, and which pixels a nearer mouth or a throat rider keeps.
// Include after projection.glsl.

#include "scene-depth.glsl"

// `WormholeUniforms` in render/src/portal/WormholeLens.hpp.
layout(set = 3, binding = 0) uniform WormholePass {
	mat4 InverseViewProjection;
	vec4 Eye;
	vec4 CameraDepth;
	mat4 WorldToMouth;
	vec4 Mode;
	vec4 Size;
	vec4 Throat;
	vec4 Steps;
	vec4 Bounds;
	vec4 EyeLens;
	vec4 Table;
	vec4 EyeState;
	mat4 RayToSurface;
	vec4 Riders[8];
	vec4 RiderCount;
	mat4 OwnToWorld;
	mat4 OtherToWorld;
	vec4 Sky;
	vec4 Parallax;
	vec4 Ambient;
	vec4 Texel;
	vec4 Covers[8];
	vec4 CoverCount;
	vec4 Picture;
	vec4 PictureRect;
	mat4 PictureFromWorld;
	// xy: `LensMiddle`.
	vec4 Lens;
	// The colour of the world's fog, for what rays saw through a doorway.
	vec4 TracedFog;
	// xyz: where the drawn and the other mouth's cubes were seen from, in their mouths' axes.
	vec4 OwnStand;
	vec4 OtherStand;
} pass;

const float PI = 3.141592653589793;

bool RayAt(vec2 uv, out vec3 origin, out vec3 ray) {
	vec4 nearPoint = pass.InverseViewProjection * vec4(ClipCoordinates(uv), DEPTH_NEAR, 1.0);
	if (!(abs(nearPoint.w) > 1e-6)) {
		return false;
	}
	bool orthographic = abs(pass.InverseViewProjection[2].w) < 1e-6;
	origin = orthographic ? nearPoint.xyz / nearPoint.w : pass.Eye.xyz;
	vec3 direction = PixelDirection(pass.InverseViewProjection, pass.CameraDepth, pass.Lens.xy, uv);
	float size = length(direction);
	if (!(size > 1e-6) || isnan(size) || isinf(size)) {
		return false;
	}
	ray = direction / size;
	return true;
}

// The face convention of `StripCoordinate` in WormholeLens.cpp: where a
// cube-local direction lands in a strip of `size` texels, and the cosine
// between it and its face's axis.
vec2 CubeStripUv(vec3 direction, vec2 size, out float along) {
	vec3 magnitude = abs(direction);
	int face;
	vec3 forward;
	vec3 right;
	vec3 up;
	if (magnitude.x >= magnitude.y && magnitude.x >= magnitude.z) {
		face = direction.x >= 0.0 ? 0 : 1;
		forward = vec3(direction.x >= 0.0 ? 1.0 : -1.0, 0.0, 0.0);
		right = vec3(0.0, 0.0, forward.x);
		up = vec3(0.0, 1.0, 0.0);
	} else if (magnitude.y >= magnitude.z) {
		face = direction.y >= 0.0 ? 2 : 3;
		forward = vec3(0.0, direction.y >= 0.0 ? 1.0 : -1.0, 0.0);
		right = vec3(1.0, 0.0, 0.0);
		up = vec3(0.0, 0.0, forward.y);
	} else {
		face = direction.z >= 0.0 ? 4 : 5;
		forward = vec3(0.0, 0.0, direction.z >= 0.0 ? 1.0 : -1.0);
		right = vec3(-forward.z, 0.0, 0.0);
		up = vec3(0.0, 1.0, 0.0);
	}
	along = dot(direction, forward);
	vec2 uv = vec2(0.5 + 0.5 * dot(direction, right) / along, 0.5 - 0.5 * dot(direction, up) / along);
	float faceSize = size.y;
	// Half a texel in from the face edge, so bilinear filtering never reads the
	// neighbouring face in the strip.
	vec2 texel = clamp(uv * faceSize, vec2(0.5), vec2(faceSize - 0.5));
	along /= max(length(direction), 1e-6);
	return vec2((float(face) * faceSize + texel.x) / size.x, texel.y / size.y);
}

// Whether a mouth-local ray meets the lens sphere ahead of the eye, and the
// distance along it where it enters (0 from inside).
bool MeetsLens(vec3 origin, vec3 direction, out float enter) {
	float lens = pass.Throat.z;
	float along = dot(origin, direction);
	float discriminant = along * along - dot(origin, origin) + lens * lens;
	float root = sqrt(max(discriminant, 0.0));
	enter = max(-along - root, 0.0);
	return discriminant >= 0.0 && -along + root >= 0.0;
}

// Whether another mouth (one of Covers) owns the pixel along `ray`: its cover
// sphere is ahead of the eye with no scene geometry in front of it. A mouth's
// draw gets the sphere mouths drawn after it (see setCovers in
// WormholeNodes.cpp). `sceneDistance` is the pixel's linear depth.
bool CoveredByLens(vec3 eye, vec3 ray, float sceneDistance) {
	int count = int(pass.CoverCount.x + 0.5);
	float eyeDepth = dot(pass.CameraDepth, vec4(eye, 1.0));
	float rayForward = dot(pass.CameraDepth.xyz, ray);
	for (int index = 0; index < count; ++index) {
		vec3 offset = eye - pass.Covers[index].xyz;
		float radius = pass.Covers[index].w;
		float along = dot(offset, ray);
		float discriminant = along * along - dot(offset, offset) + radius * radius;
		if (discriminant < 0.0) {
			continue;
		}
		float root = sqrt(discriminant);
		float enter = max(-along - root, 0.0);
		if (-along + root >= 0.0 && sceneDistance > eyeDepth + rayForward * enter) {
			return true;
		}
	}
	return false;
}

// Whether the scene point this pixel shows is a throat rider, which the main
// pass drew at its apparent place: it stays in front of the lens image.
// `sceneDistance` is the pixel's linear depth.
bool ShowsRider(vec3 eye, vec3 ray, float sceneDistance) {
	int count = int(pass.RiderCount.x + 0.5);
	if (count == 0) {
		return false;
	}
	float rayForward = dot(pass.CameraDepth.xyz, ray);
	if (!(rayForward > 1e-6)) {
		return false;
	}
	float eyeDepth = dot(pass.CameraDepth, vec4(eye, 1.0));
	vec3 point = eye + ray * ((sceneDistance - eyeDepth) / rayForward);
	for (int index = 0; index < count; ++index) {
		vec4 sphere = pass.Riders[index];
		if (distance(point, sphere.xyz) <= sphere.w) {
			return true;
		}
	}
	return false;
}

// Where a world direction lands in the sky pass's equirect environment image.
vec2 EnvironmentUv(vec3 world) {
	return vec2(atan(world.x, world.z) / (2.0 * PI) + 0.5, asin(clamp(world.y, -1.0, 1.0)) / -PI + 0.5);
}
