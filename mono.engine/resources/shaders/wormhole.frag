#version 450
#extension GL_GOOGLE_include_directive : require

// One wormhole mouth over the lit HDR frame.
//
// Drawn once per mouth as a fullscreen triangle scissored to the mouth's lens
// bounds (the whole image when the eye is inside them), after a copy draw in
// mode 0. A pixel whose ray misses the lens sphere, or meets scene geometry
// before the sphere, is discarded so the copy shows through: objects in front
// of the mouth occlude it, and scene depth is never written. Every other pixel
// takes its exit direction from the sphere lens table (mode 1) or the 4D
// march (mode 2), then samples the environment cube of the side it left on.
// Both cubes are in their own mouth's local axes; side B's chart is mouth B's
// frame reflected (through the centre for a sphere, across Z otherwise), so a
// side B exit samples its cube at the reflected direction. A ray the step cap ran out on shows the side it was heading into.
//
// A pixel whose scene point lies in a throat rider's apparent sphere is
// discarded too: the main pass drew the rider there, shrunk toward the mouth.
//
// Mode 3 is the eye in a throat: one full-screen draw marching every pixel
// from the eye's own surface point, so walking through has no switch to pop.
//
// Sampler 0 scene colour, 1 linear depth, 2 the drawn mouth's cube strip,
// 3 the other mouth's strip, 4 the lens table (RG32F: side, exit angle),
// 5 the world environment (equirect, the sky pass's image), 6 and 7 the two
// strips' hardware depth. A cube texel with alpha 0 saw nothing, so the
// environment shows there in its world direction. Parallax and the mouth's
// ambient light are described at ExitColour and MouthAmbient.

#include "projection.glsl"
#include "wormhole-surface.glsl"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D sceneColour;
layout(set = 2, binding = 1) uniform sampler2D linearDepth;
layout(set = 2, binding = 2) uniform sampler2D ownCube;
layout(set = 2, binding = 3) uniform sampler2D otherCube;
layout(set = 2, binding = 4) uniform sampler2D lensTable;
layout(set = 2, binding = 5) uniform sampler2D environmentImage;
layout(set = 2, binding = 6) uniform sampler2D ownDepth;
layout(set = 2, binding = 7) uniform sampler2D otherDepth;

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
} pass;

const float PI = 3.141592653589793;

bool RayAt(vec2 uv, out vec3 origin, out vec3 ray) {
	vec4 nearPoint = pass.InverseViewProjection * vec4(ClipCoordinates(uv), 0.0, 1.0);
	if (!(abs(nearPoint.w) > 1e-6)) {
		return false;
	}
	bool orthographic = abs(pass.InverseViewProjection[2].w) < 1e-6;
	origin = orthographic ? nearPoint.xyz / nearPoint.w : pass.Eye.xyz;
	float originDepth = dot(pass.CameraDepth, vec4(origin, 1.0));
	vec3 target = WorldAtLinearDepth(pass.InverseViewProjection, pass.CameraDepth, uv, originDepth + 1.0);
	vec3 direction = target - origin;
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

vec4 CubeStripSample(sampler2D strip, vec3 direction) {
	float along;
	return textureLod(strip, CubeStripUv(direction, vec2(textureSize(strip, 0)), along), 0.0);
}

// The strip's colour at its lowest mips: one texel per face, then a pair.
// This is the light a mouth lets through toward `direction`.
vec3 CubeStripAmbient(sampler2D strip, vec3 direction) {
	int levels = textureQueryLevels(strip);
	int level = max(levels - 2, 0);
	float along;
	vec2 size = vec2(textureSize(strip, level));
	return textureLod(strip, CubeStripUv(direction, size, along), float(level)).rgb;
}

// Distance from the mouth centre to what a cube saw toward `direction`,
// from its hardware depth (0 to 1, near CUBE_NEAR to far, `Parallax.zw`).
float CubeStripDistance(sampler2D depthStrip, vec3 direction) {
	float along;
	vec2 uv = CubeStripUv(direction, vec2(textureSize(depthStrip, 0)), along);
	float raw = textureLod(depthStrip, uv, 0.0).r;
	float nearPlane = pass.Parallax.z;
	float farPlane = pass.Parallax.w;
	if (raw >= 0.999999) {
		return farPlane;
	}
	float viewDistance = nearPlane * farPlane / (farPlane - raw * (farPlane - nearPlane));
	return viewDistance / max(along, 1e-3);
}

// `CoordinateFromAngle` in LensTable.cpp, with the critical angle from rho.
float CoordinateFromAngle(float radius, float theta) {
	float critical = asin(clamp(pass.Bounds.w / radius, 0.0, 1.0));
	theta = clamp(theta, 0.0, PI);
	if (theta <= critical) {
		float t = sqrt(max(1.0 - theta / critical, 0.0));
		return (1.0 - t) / 3.0;
	}
	if (theta < PI - critical) {
		float t = acos(clamp(1.0 - 2.0 * (theta - critical) / (PI - 2.0 * critical), -1.0, 1.0)) / PI;
		return (1.0 + t) / 3.0;
	}
	float t = sqrt(max((theta - (PI - critical)) / critical, 0.0));
	return (2.0 + t) / 3.0;
}

vec3 Perpendicular(vec3 axis) {
	vec3 helper = abs(axis.x) < 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
	return normalize(helper - axis * dot(helper, axis));
}

// `LookupLens` in LensTable.cpp for a mouth-local ray from `side`.
MarchResult LookupLens(float side, vec3 origin, vec3 direction) {
	MarchResult result;
	result.Side = side;
	result.Direction = direction;
	result.Steps = 0;
	result.LastSide = side;
	result.LastDirection = direction;
	float lens = pass.Throat.z;
	float along = dot(origin, direction);
	float outsideLens = dot(origin, origin) - lens * lens;
	if (outsideLens > 0.0 && (along >= 0.0 || along * along - outsideLens <= 0.0)) {
		return result;
	}
	float flatRadius = pass.Bounds.y;
	float flatLength = pass.Bounds.z;
	float outsideFlat = dot(origin, origin) - flatRadius * flatRadius;
	vec3 point = origin;
	float l;
	float radius;
	float alongRadial;
	if (outsideFlat > 0.0) {
		float discriminant = along * along - outsideFlat;
		if (along >= 0.0 || discriminant <= 0.0) {
			return result;
		}
		point = origin + direction * (-along - sqrt(discriminant));
		l = side * flatLength;
		radius = flatRadius;
		alongRadial = side;
	} else {
		l = pass.EyeLens.x;
		radius = pass.EyeLens.y;
		alongRadial = pass.EyeLens.z;
	}
	float pointLength = length(point);
	vec3 radial = pointLength > 0.0 ? point / pointLength : vec3(1.0, 0.0, 0.0);
	vec3 sideways = direction - radial * dot(direction, radial);
	float sine = length(sideways);
	vec3 across = sine > 1e-7 ? sideways / sine : Perpendicular(radial);
	float theta = atan(sine, dot(direction, radial) * alongRadial);

	ivec2 samples = ivec2(pass.Table.xy);
	float u = clamp((l + flatLength) / (2.0 * flatLength), 0.0, 1.0) * float(samples.x - 1);
	float v = CoordinateFromAngle(radius, theta) * float(samples.y - 1);
	int i0 = min(int(u), samples.x - 2);
	int j0 = min(int(v), samples.y - 2);
	float fu = u - float(i0);
	float fv = v - float(j0);
	vec2 corners[4] = vec2[4](
		texelFetch(lensTable, ivec2(i0, j0), 0).rg,
		texelFetch(lensTable, ivec2(i0 + 1, j0), 0).rg,
		texelFetch(lensTable, ivec2(i0, j0 + 1), 0).rg,
		texelFetch(lensTable, ivec2(i0 + 1, j0 + 1), 0).rg
	);
	float weights[4] = float[4]((1.0 - fu) * (1.0 - fv), fu * (1.0 - fv), (1.0 - fu) * fv, fu * fv);
	// The side with the most weight wins, and only its corners blend.
	vec3 votes = vec3(0.0);
	for (int corner = 0; corner < 4; ++corner) {
		int index = int(corners[corner].x + 1.5);
		votes[index] += weights[corner];
	}
	int winner = 0;
	if (votes.y > votes[winner]) winner = 1;
	if (votes.z > votes[winner]) winner = 2;
	float angle = 0.0;
	for (int corner = 0; corner < 4; ++corner) {
		if (int(corners[corner].x + 1.5) == winner) {
			angle += corners[corner].y * weights[corner] / votes[winner];
		}
	}
	result.Side = float(winner) - 1.0;
	result.Direction = radial * cos(angle) + across * sin(angle);
	return result;
}

// Packs an exit for the parity test: octahedral direction split into a
// coarse part (exact in half precision) and a fine remainder, with the side
// code added in steps of 4 to the first coarse value.
vec4 EncodeExit(MarchResult exit) {
	vec2 octahedral = vec2(0.0);
	float code = exit.Side < -0.5 ? 0.0 : (exit.Side > 0.5 ? 1.0 : 2.0);
	if (code < 2.0) {
		vec3 d = exit.Direction / (abs(exit.Direction.x) + abs(exit.Direction.y) + abs(exit.Direction.z));
		octahedral = d.z >= 0.0 ? d.xy : (1.0 - abs(d.yx)) * vec2(d.x >= 0.0 ? 1.0 : -1.0, d.y >= 0.0 ? 1.0 : -1.0);
	}
	vec2 coarse = round(octahedral * 128.0) / 128.0;
	vec2 fine = octahedral - coarse;
	return vec4(coarse.x + 4.0 * code, fine.x, coarse.y, fine.y);
}

WormholeSurface SurfaceOf() {
	WormholeSurface surface;
	surface.Kind = int(pass.Mode.x + 0.5);
	surface.Size = pass.Size.xyz;
	surface.Depth = pass.Size.w;
	surface.Squash = pass.Throat.x;
	surface.Softness = pass.Throat.y;
	surface.LensRadius = pass.Throat.z;
	surface.Feature = pass.Throat.w;
	surface.Bound = pass.Bounds.x;
	return surface;
}

// One pixel ray's exit. Mode 1 reads the sphere table, mode 2 marches from
// the drawn mouth's side, mode 3 marches from the eye's own point in the
// throat, carrying the world ray onto the surface through RayToSurface.
MarchResult Trace(int mode, vec3 eye, vec3 ray) {
	if (mode == 3) {
		SurfaceState start;
		if (!Settle(SurfaceOf(), pass.EyeState, pass.RayToSurface * vec4(ray, 0.0), start)) {
			MarchResult lost;
			lost.Side = 0.0;
			lost.Direction = ray;
			lost.Steps = 0;
			lost.LastSide = pass.EyeState.w < 0.0 ? -1.0 : 1.0;
			lost.LastDirection = ray;
			return lost;
		}
		return MarchFrom(SurfaceOf(), start, pass.Steps);
	}
	vec3 origin = (pass.WorldToMouth * vec4(eye, 1.0)).xyz;
	vec3 direction = normalize(mat3(pass.WorldToMouth) * ray);
	if (mode == 1) {
		return LookupLens(pass.Mode.y, origin, direction);
	}
	return March(SurfaceOf(), pass.Mode.y, origin, direction, pass.Steps);
}

// The colour a library exit shows. Side A is mouth A's chart; side B's chart
// is mouth B's frame reflected (Texel.z on X and Y, always on Z), so its cube
// is read at the reflected direction. Lost rays show where they were heading.
vec3 ExitColour(MarchResult result, vec3 momentum) {
	float side = abs(result.Side) < 0.5 ? result.LastSide : result.Side;
	vec3 direction = abs(result.Side) < 0.5 ? result.LastDirection : result.Direction;
	float drawn = pass.Mode.y;
	vec3 local = side > 0.0 ? vec3(direction.xy * pass.Texel.z, -direction.z) : direction;
	bool own = side * drawn > 0.0;
	// One-step parallax: the cube is exact only for what is far from the
	// mouth. The ray leaves the lens sphere where its exit line, which keeps
	// the entry ray's angular momentum about the centre, crosses it; the cube's
	// distance toward `local` says how far along that line the ray hits, and
	// the cube is read toward that hit instead. Faded out by Parallax reach.
	if ((own ? pass.Parallax.x : pass.Parallax.y) > 0.5 && abs(result.Side) > 0.5) {
		float lens = pass.Throat.z;
		vec3 closest = cross(direction, momentum);
		vec3 leaving = closest + direction * sqrt(max(lens * lens - dot(closest, closest), 0.0));
		vec3 start = side > 0.0 ? vec3(leaving.xy * pass.Texel.z, -leaving.z) : leaving;
		float seen = own ? CubeStripDistance(ownDepth, local) : CubeStripDistance(otherDepth, local);
		float reach = pass.Ambient.w * lens;
		float weight = 1.0 - smoothstep(0.5 * reach, reach, seen);
		float along = dot(start, local);
		float discriminant = along * along - dot(start, start) + seen * seen;
		if (weight > 0.0 && discriminant > 0.0) {
			vec3 hit = start + local * (-along + sqrt(discriminant));
			local = normalize(mix(local, normalize(hit), weight));
		}
	}
	vec4 texel = own ? CubeStripSample(ownCube, local) : CubeStripSample(otherCube, local);
	if (texel.a >= 0.5 || pass.Sky.x < 0.5) {
		return texel.rgb;
	}
	// Partly covered texels blend toward the sky with their coverage.
	vec3 world = normalize(mat3(own ? pass.OwnToWorld : pass.OtherToWorld) * local);
	vec2 uv = vec2(atan(world.x, world.z) / (2.0 * PI) + 0.5, asin(clamp(world.y, -1.0, 1.0)) / -PI + 0.5);
	vec3 sky = texture(environmentImage, uv).rgb;
	return mix(sky, texel.rgb, clamp(texel.a * 2.0, 0.0, 1.0));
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

// Whether the scene point this pixel shows is a throat rider, which the main
// pass drew at its apparent place: it stays in front of the lens image.
bool ShowsRider(vec3 eye, vec3 ray) {
	int count = int(pass.RiderCount.x + 0.5);
	if (count == 0) {
		return false;
	}
	float rayForward = dot(pass.CameraDepth.xyz, ray);
	if (!(rayForward > 1e-6)) {
		return false;
	}
	float sceneDistance = texture(linearDepth, inUv).r;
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

void main() {
	int mode = int(pass.Mode.z + 0.5);
	if (mode == 0) {
		outColour = pass.Mode.w > 1.5 ? vec4(-1.0) : (pass.Mode.w > 0.5 ? vec4(-16.0) : texture(sceneColour, inUv));
		return;
	}
	vec3 eye;
	vec3 ray;
	if (!RayAt(inUv, eye, ray)) {
		discard;
	}
	vec3 momentum = vec3(0.0);
	if (mode != 3) {
		vec3 origin = (pass.WorldToMouth * vec4(eye, 1.0)).xyz;
		vec3 direction = normalize(mat3(pass.WorldToMouth) * ray);
		momentum = cross(origin, direction);
		float lens = pass.Throat.z;
		float along = dot(origin, direction);
		float discriminant = along * along - dot(origin, origin) + lens * lens;
		float exit = -along + sqrt(max(discriminant, 0.0));
		float enter = max(-along - sqrt(max(discriminant, 0.0)), 0.0);
		// Geometry nearer than the lens sphere stays in front of the mouth.
		float sceneDistance = texture(linearDepth, inUv).r;
		float eyeDepth = dot(pass.CameraDepth, vec4(eye, 1.0));
		float rayForward = dot(pass.CameraDepth.xyz, ray);
		if (discriminant < 0.0 || exit < 0.0 || sceneDistance <= eyeDepth + rayForward * enter) {
			vec4 lit = pass.Mode.w > 0.5 ? vec4(-1.0) : MouthAmbient(eye, ray);
			if (lit.a < 0.0) {
				discard;
			}
			outColour = lit;
			return;
		}
	}

	if (ShowsRider(eye, ray)) {
		discard;
	}
	MarchResult result = Trace(mode, eye, ray);
	if (pass.Mode.w > 1.5) {
		outColour = vec4(float(result.Steps));
		return;
	}
	if (pass.Mode.w > 0.5) {
		outColour = EncodeExit(result);
		return;
	}
	vec3 colour = ExitColour(result, momentum);
	// Where neighbouring rays scatter (deep in a pinched throat) one ray per
	// pixel is noise. A ray that took most of the step budget is in that
	// region, so it is averaged with three more at the pixel's other corners:
	// a box filter only where the picture would otherwise speckle.
	if (result.Steps * 3 > int(pass.Steps.w) && pass.Texel.x > 0.0) {
		vec2 offsets[3] = vec2[3](vec2(0.5, 0.0), vec2(0.0, 0.5), vec2(0.5, 0.5));
		for (int corner = 0; corner < 3; ++corner) {
			vec3 cornerEye;
			vec3 cornerRay;
			if (RayAt(inUv + offsets[corner] * pass.Texel.xy, cornerEye, cornerRay)) {
				vec3 cornerMomentum = mode == 3 ? vec3(0.0)
					: cross((pass.WorldToMouth * vec4(cornerEye, 1.0)).xyz, normalize(mat3(pass.WorldToMouth) * cornerRay));
				colour += ExitColour(Trace(mode, cornerEye, cornerRay), cornerMomentum);
			} else {
				colour += colour / float(corner + 1);
			}
		}
		colour *= 0.25;
	}
	outColour = vec4(colour, 1.0);
}
