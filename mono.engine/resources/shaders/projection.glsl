#include "scene-depth.glsl"

// Fullscreen UV is top-origin; SDL clip coordinates are Y-up with 0..1 depth.
vec2 ClipCoordinates(vec2 uv) {
	return vec2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
}

vec3 WorldAtHardwareDepth(mat4 inverseViewProjection, vec2 uv, float raw) {
	vec4 world = inverseViewProjection * vec4(ClipCoordinates(uv), raw, 1.0);
	return world.xyz / world.w;
}

// Whether every pixel looks the same way: an orthographic or oblique picture.
bool ParallelRays(mat4 inverseViewProjection) {
	return abs(inverseViewProjection[2].w) < 1e-6;
}

// Where a march or a ray through a pixel starts: the eye, or the pixel's own point of
// the near plane when the rays are parallel.
vec3 RayOrigin(mat4 inverseViewProjection, vec2 uv, vec3 eye) {
	return ParallelRays(inverseViewProjection) ? WorldAtHardwareDepth(inverseViewProjection, uv, DEPTH_NEAR) : eye;
}

// Where in clip coordinates the picture shows what is straight ahead of the eye. Zero for a plain
// lens. The jitter of temporal upscaling and a lens shifted off its centre move it. A pass without
// the matrix is told by the CPU, whose `LensMiddle` is the same.
vec2 LensMiddle(mat4 viewProjection) {
	mat4 rows = transpose(viewProjection);
	float parallel = dot(rows[3].xyz, rows[3].xyz);
	return parallel < 1e-12 ? vec2(0.0)
		: vec2(dot(rows[0].xyz, rows[3].xyz), dot(rows[1].xyz, rows[3].xyz)) / parallel;
}

// What the ray through a pixel moves by for each metre along the lens's axis. Not for parallel rays.
//
// The eye's place is large beside a step of the ray, and the last column of the matrix holds both,
// so a ray read from it is off by metres a few kilometres out. Its first two columns and the middle
// of the picture hold the ray alone.
vec3 LensRay(mat4 inverseViewProjection, vec2 middle, vec2 uv) {
	vec3 eye = inverseViewProjection[2].xyz / inverseViewProjection[2].w;
	vec3 right = inverseViewProjection[0].xyz - inverseViewProjection[0].w * eye;
	vec3 up = inverseViewProjection[1].xyz - inverseViewProjection[1].w * eye;
	vec3 ahead = normalize(cross(right, up));
	// The last column is good enough to say which of the two ways is ahead.
	if (dot(ahead, inverseViewProjection[3].xyz - inverseViewProjection[3].w * eye) < 0.0) ahead = -ahead;
	vec2 away = ClipCoordinates(uv) - middle;
	return ahead + away.x * right + away.y * up;
}

// Solve the homogeneous depth equation instead of assuming a symmetric
// perspective lens. Orthographic and oblique near planes use the same path.
vec3 WorldAtLinearDepth(mat4 inverseViewProjection, vec4 cameraDepth, vec2 uv, float distance) {
	// arch-waiver depth-sense: any point of the line will do, and nought keeps the solving short
	vec4 start = inverseViewProjection * vec4(ClipCoordinates(uv), 0.0, 1.0);
	vec4 step = inverseViewProjection[2];
	float raw = (distance * start.w - dot(cameraDepth, start)) /
		(dot(cameraDepth, step) - distance * step.w);
	vec4 world = start + raw * step;
	return world.xyz / world.w;
}

// The same, right to the centimetre tens of kilometres off. `middle` is `LensMiddle`'s.
vec3 WorldAtLinearDepth(mat4 inverseViewProjection, vec4 cameraDepth, vec2 middle, vec2 uv, float distance) {
	if (ParallelRays(inverseViewProjection))
		return WorldAtLinearDepth(inverseViewProjection, cameraDepth, uv, distance);
	vec3 eye = inverseViewProjection[2].xyz / inverseViewProjection[2].w;
	vec3 ray = LensRay(inverseViewProjection, middle, uv);
	return eye + ray * ((distance - dot(cameraDepth, vec4(eye, 1.0))) / dot(cameraDepth.xyz, ray));
}

// The camera depth of a stored one. The far plane is where the stored depth is nought, so the last
// column alone says how far off it is, and nothing is lost there.
float CameraDepthAt(
	mat4 inverseViewProjection, vec4 cameraDepth, vec2 middle, vec2 uv, float raw
) {
	if (ParallelRays(inverseViewProjection))
		return dot(cameraDepth, vec4(WorldAtHardwareDepth(inverseViewProjection, uv, raw), 1.0));
	vec2 clip = ClipCoordinates(uv);
	float along = 1.0 / (inverseViewProjection[3].w + raw * inverseViewProjection[2].w +
		clip.x * inverseViewProjection[0].w + clip.y * inverseViewProjection[1].w);
	vec3 eye = inverseViewProjection[2].xyz / inverseViewProjection[2].w;
	return dot(cameraDepth, vec4(eye, 1.0)) +
		along * dot(cameraDepth.xyz, LensRay(inverseViewProjection, middle, uv));
}

// How many metres a camera depth may be off that was read back from the depth image: two of the
// image's own steps where that depth is stored, one lost when it is worked out for a pixel and
// one when it is stored, and what the sum of `CameraDepthAt` rounds away. That sum is of small
// numbers for a plain lens, and of large ones for the lens of a mirror or a portal. Zero for
// parallel rays, whose steps are the same small ones everywhere.
//
// `quantum` is the step of an image of whole numbers, and zero for one of floats, whose step is
// the way to the next float. So this follows the near plane, the format and which end is fine.
float DepthSlack(mat4 inverseViewProjection, float quantum, vec2 uv, float distance) {
	if (ParallelRays(inverseViewProjection)) return 0.0;
	vec2 clip = ClipCoordinates(uv);
	vec2 aside = clip * vec2(inverseViewProjection[0].w, inverseViewProjection[1].w);
	float raw = (1.0 / max(distance, 1e-6) - inverseViewProjection[3].w - aside.x - aside.y) /
		inverseViewProjection[2].w;
	raw = clamp(raw, 1e-30, 1.0);
	float rounded = (abs(inverseViewProjection[3].w) + abs(raw * inverseViewProjection[2].w) + abs(aside.x) +
		abs(aside.y)) / 16777216.0;
	float step = quantum > 0.0 ? quantum : raw - uintBitsToFloat(floatBitsToUint(raw) - 1u);
	return 2.0 * (step * abs(inverseViewProjection[2].w) + rounded) * distance * distance;
}

// Which way a pixel looks, one metre long.
vec3 PixelDirection(mat4 inverseViewProjection, vec4 cameraDepth, vec2 middle, vec2 uv) {
	if (!ParallelRays(inverseViewProjection)) return normalize(LensRay(inverseViewProjection, middle, uv));
	vec3 start = WorldAtHardwareDepth(inverseViewProjection, uv, DEPTH_NEAR);
	return normalize(
		WorldAtLinearDepth(inverseViewProjection, cameraDepth, uv, dot(cameraDepth, vec4(start, 1.0)) + 1.0) - start
	);
}

// Which way a pixel looks, one metre long, where the far plane may be thousands of kilometres out.
//
// A place near the lens is only as exact as the eye's distance from the world's zero, so the way is the
// one to the far plane. That may come out behind the eye, which a place some hundred metres out tells.
//
// @param clipToEye Clip space to places from the eye.
vec3 WayThrough(mat4 clipToEye, vec2 uv) {
	vec4 near = clipToEye * vec4(ClipCoordinates(uv), 0.001, 1.0);
	vec3 way = normalize((clipToEye * vec4(ClipCoordinates(uv), DEPTH_FAR, 1.0)).xyz);
	return dot(way, near.xyz) * near.w < 0.0 ? -way : way;
}
