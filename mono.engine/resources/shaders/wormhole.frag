#version 450
#extension GL_GOOGLE_include_directive : require

// One wormhole mouth over the lit HDR frame.
//
// Drawn once per mouth as a fullscreen triangle scissored to the mouth's lens
// bounds (the whole image when the eye is inside them), after a copy draw in
// mode 0 and the mouth's ambient draw (wormhole-ambient.frag). A pixel whose
// ray misses the lens sphere, or meets scene geometry before it can bend (the
// sphere for a sphere mouth, `BendEnter` for a marched shape), is discarded
// so what is under it shows through: objects in front of the mouth occlude
// it, and scene depth is never written. Every other pixel takes its
// exit direction from the sphere lens table (mode 1) or the 4D march (mode 2),
// then samples the environment cube of the side it left on. Both cubes are in
// their own mouth's local axes; side B's chart is mouth B's frame reflected
// (across Z), so a side B exit
// samples its cube at the reflected direction. A ray the step cap ran out on
// shows the side it was heading into.
//
// A pixel a later (nearer) sphere mouth's lens draw will cover is discarded
// before it marches. A marched pixel whose ray left unbent on the drawn side is
// discarded after it marches, so the scene shows there rather than the cube.
// A sphere table exit fades to the scene the same way as its bend goes to
// zero (see SPHERE_UNBENT). A pixel whose scene point lies in a throat rider's apparent
// sphere is discarded too: the main pass drew the rider there, shrunk toward the mouth.
//
// Mode 3 is the eye in a throat: one full-screen draw marching every pixel
// from the eye's own surface point, so walking through has no switch to pop.
//
// A doorway too flat to bend a ray (`IsFlatDoorway` in WormholeLens.hpp) is not
// drawn here but by wormhole-doorway.frag.
//
// Marched draws (modes 2 and 3) run twice. The exit pass (Mode.w 3) marches
// every ray that meets the lens at half resolution and writes its encoded
// exit. The full-resolution draw then blends the four exits around each pixel
// where they agree (one side, within EXIT_AGREEMENT of their mean), shades
// and blends all four where any is scattered (the pinched throat, where one
// ray per pixel is noise), and marches its own ray only elsewhere: the rims.
//
// Sampler 0 scene colour, 1 linear depth, 2 the drawn mouth's cube strip,
// 3 the other mouth's strip, 4 the lens table (RG32F: side, exit angle) in
// mode 1 or the half-resolution exits in modes 2 and 3, 5 the world
// environment (equirect, the sky pass's image), 6 and 7 the two strips'
// hardware depth, 8 the layer of bodies beside the other mouth drawn through
// a doorway (RiderCount.y 1 when bound), or the signs seen through a ball
// (RiderCount.y 2), whose hardware depth is 9. A cube texel with alpha 0 saw
// nothing, so the environment shows there in its world direction. Parallax is
// described at ExitColour. A ray that leaves on the eye's own side shows the
// lit frame where the frame sees what it meets (SceneSees).

#include "projection.glsl"
#include "wormhole-pass.glsl"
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
layout(set = 2, binding = 8) uniform sampler2D throughBodies;
layout(set = 2, binding = 9) uniform sampler2D signDepth;


// Cosine of the largest angle a half-resolution exit may lie from the mean
// of the four around a pixel for the pixel to blend them: 0.25 degrees.
const float EXIT_AGREEMENT = 0.99999048;
// Parallax refinements per exit (cube depth reads after the first two). A
// wall seen edge-on from the mouth centre takes about ten.
const int PARALLAX_STEPS = 10;
// How far to either side of a parallax sample that ended behind what the cube saw
// the farthest is looked for, in texels, and how far behind that is, relative to
// what was seen, from where it starts to move there to where it is there.
const float EDGE_TEXELS = 1.5;
const float EDGE_LOW = 0.15;
const float EDGE_HIGH = 0.4;
// Cosine of the largest turn a marched ray may take and still count as
// unbent: about 0.08 degrees, a little over the march's float error.
const float UNBENT = 0.999999;
// A doorway layer texel at least this covered is opaque: the cube behind it
// does not show.
const float OPAQUE_LAYER = 0.999;
// Cosines of the bend between which a sphere table exit on the drawn side
// fades from the cube to the scene under the pixel: fully the scene under
// 0.5 degrees, fully the cube past 4 degrees.
const float SPHERE_UNBENT = 0.99996192;
const float SPHERE_BENT = 0.99756405;
// How much farther parallax reaches with the eye inside the lens or a
// throat. The cube then fills the view in every direction from up to a lens
// radius off its centre, so a wall a few reaches away is misplaced by degrees
// without it.
const float PARALLAX_REACH_INSIDE = 8.0;
// Looks along an exit line for where the lit frame shows it.
const int SCENE_STEPS = 3;
// The most pixels the frame may be off such a line, from fully the frame to fully
// the cube.
const vec2 SCENE_OFF = vec2(1.0, 2.5);
// The relative difference within which the frame and the cube saw one thing along
// the line, and the pixels of parallax between the two within which it does not
// matter: leaves and grass agree nowhere.
const float SCENE_MATCH = 0.015;
const vec2 SCENE_APART = vec2(3.0, 8.0);
// Cosines of the angle between the exit line and the eye's own ray to that place from which
// the frame starts to do and does: water and wet ground look otherwise from elsewhere.
const vec2 SCENE_ALIKE = vec2(0.94, 0.985);
// The share of the image toward each edge over which the frame fades out for the cube: where
// one saw a tree and the other past it, which a wide fade would show twice, and elsewhere.
const vec2 SCREEN_MARGIN = vec2(0.03, 0.16);
// The relative difference in distance between those two. Water is less: a cube has the depth of
// its surface and the frame that of its bed.
const vec2 SCENE_PAST = vec2(0.25, 0.5);
// Sub-pixel offsets of the four rays an eye-in-throat pixel marches where
// the half-resolution exits around it do not blend.
const vec2 SEAM_SAMPLES[4] = vec2[4](vec2(-0.25, -0.25), vec2(0.25, -0.25), vec2(-0.25, 0.25), vec2(0.25, 0.25));
// What a pixel whose ray misses the lens writes in the exit and step outputs.
const vec4 NOT_LENSED = vec4(-16.0);

// Ambient.z says what is drawn into, as in wormhole-ambient.frag: 0 the view, -1 the picture beyond a
// doorway, and of a cube the number of the face plus one.

// Where `uv` of the picture lies in the images that hold it.
vec2 PictureUv(vec2 uv) {
	float face = pass.Ambient.z;
	return face > 0.5 ? vec2((face - 1.0 + clamp(uv.x, 0.5 * pass.Texel.x, 1.0 - 0.5 * pass.Texel.x)) / 6.0, uv.y) : uv;
}

vec3 PictureColour(vec2 uv) {
	return textureLod(sceneColour, PictureUv(uv), 0.0).rgb;
}

// How far the lit picture's surface at `uv` lies along the camera's way. Only the view has that
// written down: the others have the depth of the device, and sky where that has nothing.
float SceneDistance(vec2 uv) {
	float stored = textureLod(linearDepth, PictureUv(uv), 0.0).r;
	if (abs(pass.Ambient.z) < 0.5) {
		return stored;
	}
	if (NothingDrawn(stored)) {
		return pass.Parallax.w;
	}
	return CameraDepthAt(pass.InverseViewProjection, pass.CameraDepth, pass.Lens.xy, uv, stored);
}

vec4 CubeStripSample(sampler2D strip, vec3 direction) {
	float along;
	return textureLod(strip, CubeStripUv(direction, vec2(textureSize(strip, 0)), along), 0.0);
}

// Distance from where a cube was seen from to what it saw toward `direction`,
// from its hardware depth between CUBE_NEAR and the far plane, `Parallax.zw`.
float CubeStripDistance(sampler2D depthStrip, vec3 direction) {
	float along;
	vec2 uv = CubeStripUv(direction, vec2(textureSize(depthStrip, 0)), along);
	float raw = textureLod(depthStrip, uv, 0.0).r;
	float nearPlane = pass.Parallax.z;
	float farPlane = pass.Parallax.w;
	if (NothingDrawn(raw)) {
		return farPlane;
	}
	float viewDistance = nearPlane * farPlane / (nearPlane + raw * (farPlane - nearPlane));
	return viewDistance / max(along, 1e-3);
}

// How much farther the cube saw toward `point` (cube axes, from where it was seen from) than the point
// is: positive in front of what it saw, negative behind.
float CubeGap(bool own, vec3 point) {
	float distanceToPoint = length(point);
	// The middle, which has no direction, is before all the cube saw.
	if (distanceToPoint < 1e-4) {
		return pass.Parallax.z;
	}
	vec3 toward = point / max(distanceToPoint, 1e-6);
	return (own ? CubeStripDistance(ownDepth, toward) : CubeStripDistance(otherDepth, toward)) - distanceToPoint;
}

// The two arcs through `atan`. Some drivers take `asin` and `acos` from a short
// polynomial, and the lens magnifies its error to a fifth of a degree.
float FineAsin(float x) {
	return atan(x, sqrt((1.0 - x) * (1.0 + x)));
}

float FineAcos(float x) {
	return atan(sqrt((1.0 - x) * (1.0 + x)), x);
}

// `CoordinateFromAngle` in LensTable.cpp, with the critical angle from rho.
float CoordinateFromAngle(float radius, float theta) {
	float critical = FineAsin(clamp(pass.Bounds.w / radius, 0.0, 1.0));
	theta = clamp(theta, 0.0, PI);
	if (theta <= critical) {
		float t = sqrt(max(1.0 - theta / critical, 0.0));
		return (1.0 - t) / 3.0;
	}
	if (theta < PI - critical) {
		float t = FineAcos(clamp(1.0 - 2.0 * (theta - critical) / (PI - 2.0 * critical), -1.0, 1.0)) / PI;
		return (1.0 + t) / 3.0;
	}
	float t = sqrt(max((theta - (PI - critical)) / critical, 0.0));
	return (2.0 + t) / 3.0;
}

vec3 Perpendicular(vec3 axis) {
	vec3 helper = abs(axis.x) < 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
	return normalize(helper - axis * dot(helper, axis));
}

// Of `direction` and EDGE_TEXELS texels to either side of it on two axes, where the
// cube saw farthest.
vec3 FarthestBeside(bool own, vec3 direction) {
	float size = float(own ? textureSize(ownDepth, 0).y : textureSize(otherDepth, 0).y);
	float offset = EDGE_TEXELS * 2.0 / size;
	vec3 across = Perpendicular(direction);
	vec3 up = cross(direction, across);
	float deepest = own ? CubeStripDistance(ownDepth, direction) : CubeStripDistance(otherDepth, direction);
	vec3 farthest = direction;
	for (int index = 0; index < 4; ++index) {
		vec3 axis = index < 2 ? across : up;
		vec3 toward = normalize(direction + axis * (index % 2 == 0 ? offset : -offset));
		float seen = own ? CubeStripDistance(ownDepth, toward) : CubeStripDistance(otherDepth, toward);
		if (seen > deepest) {
			deepest = seen;
			farthest = toward;
		}
	}
	return farthest;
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

// A half-resolution exit: EncodeExit of where the ray left, or where a lost
// ray was heading, with 4 added to z for a scattered ray (lost, or past a
// third of the step cap): one deep in a pinched throat, where neighbouring
// rays share nothing.
vec4 EncodeTexel(MarchResult exit) {
	bool lost = abs(exit.Side) < 0.5;
	MarchResult shown = exit;
	shown.Side = lost ? exit.LastSide : exit.Side;
	shown.Direction = lost ? exit.LastDirection : exit.Direction;
	vec4 encoded = EncodeExit(shown);
	if (lost || exit.Steps * 3 > int(pass.Steps.w)) {
		encoded.z += 4.0;
	}
	return encoded;
}

// The inverse of EncodeTexel: false for a ray that missed the lens.
bool DecodeTexel(vec4 encoded, out float side, out vec3 direction, out bool scattered) {
	side = -1.0;
	direction = vec3(0.0, 0.0, 1.0);
	scattered = encoded.z > 2.0;
	if (encoded.x < -8.0) {
		return false;
	}
	float code = round(encoded.x / 4.0);
	side = code < 0.5 ? -1.0 : 1.0;
	vec2 octahedral = vec2(encoded.x - 4.0 * code + encoded.y, encoded.z - (scattered ? 4.0 : 0.0) + encoded.w);
	vec3 d = vec3(octahedral, 1.0 - abs(octahedral.x) - abs(octahedral.y));
	if (d.z < 0.0) {
		d.xy = (1.0 - abs(d.yx)) * vec2(d.x >= 0.0 ? 1.0 : -1.0, d.y >= 0.0 ? 1.0 : -1.0);
	}
	direction = normalize(d);
	return true;
}

// The half-resolution exit grid over the whole image. The exit texture holds
// only the part of it a mouth's lens covers, starting at texel Table.xy.
vec2 ExitGridSize() {
	return floor((round(1.0 / pass.Texel.xy) + 1.0) * 0.5);
}

// How the full-resolution draw takes a pixel from the four half-resolution
// exits around it.
const int EXITS_MARCH = 0;
const int EXITS_BLENDED = 1;
const int EXITS_SCATTERED = 2;

// The four exits ReadExits found, and their bilinear weights.
MarchResult exitCorners[4];
float exitWeights[4];

// EXITS_BLENDED with the blend in `result` when all four left on one side
// within EXIT_AGREEMENT of their mean; otherwise EXITS_SCATTERED when all
// are lensed and any is scattered, and EXITS_MARCH else (the rims).
// `diverged` is set when all four are lensed but do not blend.
int ReadExits(out MarchResult result, out bool diverged) {
	diverged = false;
	bool split = false;
	vec2 size = ExitGridSize();
	ivec2 origin = ivec2(pass.Table.xy);
	vec2 at = inUv * size - 0.5;
	ivec2 base = ivec2(floor(at));
	vec2 f = at - vec2(base);
	ivec2 last = ivec2(size) - 1;
	bool scattered = false;
	for (int corner = 0; corner < 4; ++corner) {
		ivec2 texel = clamp(base + ivec2(corner & 1, corner >> 1), ivec2(0), last) - origin;
		bool cornerScattered;
		MarchResult exit;
		if (!DecodeTexel(texelFetch(lensTable, texel, 0), exit.Side, exit.Direction, cornerScattered)) {
			return EXITS_MARCH;
		}
		exit.Steps = 0;
		exit.LastSide = exit.Side;
		exit.LastDirection = exit.Direction;
		exitCorners[corner] = exit;
		exitWeights[corner] = ((corner & 1) == 0 ? 1.0 - f.x : f.x) * ((corner >> 1) == 0 ? 1.0 - f.y : f.y);
		scattered = scattered || cornerScattered;
	}
	vec3 mean = vec3(0.0);
	vec3 blended = vec3(0.0);
	bool agree = true;
	for (int corner = 0; corner < 4; ++corner) {
		split = split || exitCorners[corner].Side != exitCorners[0].Side;
		mean += exitCorners[corner].Direction;
		blended += exitCorners[corner].Direction * exitWeights[corner];
	}
	mean = normalize(mean);
	for (int corner = 0; corner < 4; ++corner) {
		agree = agree && dot(exitCorners[corner].Direction, mean) >= EXIT_AGREEMENT;
	}
	// Agreeing exits blend even when they took many steps: a long throat
	// carries a coherent view a long way.
	if (split || !agree) {
		diverged = true;
		return scattered ? EXITS_SCATTERED : EXITS_MARCH;
	}
	result = exitCorners[0];
	result.Direction = normalize(blended);
	result.LastDirection = result.Direction;
	return EXITS_BLENDED;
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
//
// A driver pastes a function whole at each call, so modes 2 and 3 share one
// march here: compile time follows the number of copies. The calls in `main`
// stay apart, because gathering them in one loop made the lens draw half as slow
// again.
MarchResult Trace(int mode, vec3 eye, vec3 ray) {
	bool inThroat = mode == 3;
	vec3 origin = (pass.WorldToMouth * vec4(eye, 1.0)).xyz;
	vec3 direction = inThroat ? ray : normalize(mat3(pass.WorldToMouth) * ray);
	if (mode == 1) {
		return LookupLens(pass.Mode.y, origin, direction);
	}
	WormholeSurface surface = SurfaceOf();
	vec4 position = pass.EyeState;
	vec4 heading = inThroat ? pass.RayToSurface * vec4(ray, 0.0) : vec4(direction, 0.0);
	SurfaceState start;
	if ((inThroat || MarchStart(surface, pass.Mode.y, origin, direction, position)) &&
		Settle(surface, position, heading, start)) {
		return MarchFrom(surface, start, pass.Steps);
	}
	// A ray that meets only flat space, or grazes the sheet and will not
	// settle, leaves unchanged. One from inside a throat is lost.
	MarchResult unmarched;
	unmarched.Side = inThroat ? 0.0 : pass.Mode.y;
	unmarched.Direction = direction;
	unmarched.Steps = 0;
	unmarched.LastSide = inThroat ? (pass.EyeState.w < 0.0 ? -1.0 : 1.0) : pass.Mode.y;
	unmarched.LastDirection = direction;
	return unmarched;
}

// A world ray's angular momentum about the middle of the drawn mouth, in its chart.
// For an eye in a throat, which draws as side A, that of the ray on the surface.
vec3 MomentumOf(int mode, vec3 eye, vec3 ray) {
	if (mode == 3) {
		return cross(pass.EyeState.xyz, normalize(pass.RayToSurface * vec4(ray, 0.0)).xyz);
	}
	return cross((pass.WorldToMouth * vec4(eye, 1.0)).xyz, normalize(mat3(pass.WorldToMouth) * ray));
}

// How far from the middle of its mouth the last ray that ExitColour looked at met something.
float exitMet = 1e30;

// The colour a library exit shows. Side A is mouth A's chart; side B's chart
// is mouth B's frame reflected (Texel.z on X and Y, always on Z), so its cube
// is read at the reflected direction. Lost rays show where they were heading.
// `from` and `way` are the exit line in the world, `along` how far on it the cube
// saw something, and `found` is 0 where none of that is known.
vec3 ExitColour(MarchResult result, vec3 momentum, out vec3 from, out vec3 way, out float along, out float found) {
	from = way = vec3(0.0);
	along = found = 0.0;
	float side = abs(result.Side) < 0.5 ? result.LastSide : result.Side;
	vec3 direction = abs(result.Side) < 0.5 ? result.LastDirection : result.Direction;
	float drawn = pass.Mode.y;
	vec3 local = side > 0.0 ? vec3(direction.xy * pass.Texel.z, -direction.z) : direction;
	bool own = side * drawn > 0.0;
	// Parallax: a cube is exact only for what is far from the mouth, or on lines through the
	// place it was seen from (`CubeStands`), which `start` is measured from. The exit
	// line keeps the entry ray's angular momentum about the centre (`axial`
	// in the exit cube's axes: the drawn mouth's chart, put back through
	// mouth B's reflection when B is drawn). A ball's surface keeps it in the
	// chart, so a ray that goes through one takes that reflection when A is
	// drawn instead. No other shape keeps it, so there a ray from an eye in the
	// throat leaves from beside the eye. The cube's distance toward
	// `local` says where along that line, past its point nearest the centre,
	// the ray hits, and the cube is read toward that hit instead. One read
	// lands short or long of a floor seen steeply from the centre, so the hit
	// is refined (Illinois regula falsi) between the nearest point and that
	// estimate. Starting at the nearest point rather than where the line
	// leaves the lens sphere keeps a floor that runs through a doorway, hit
	// inside the sphere, where it is. Faded out by Parallax reach.
	if ((own ? pass.Parallax.x : pass.Parallax.y) > 0.5 && abs(result.Side) > 0.5) {
		float lens = pass.Throat.z;
		bool sphere = pass.Mode.x < 0.5;
		bool inThroat = int(pass.Mode.z + 0.5) == 3;
		if (inThroat && !sphere) {
			momentum = cross(pass.EyeState.xyz, direction);
		}
		bool reflected = sphere || inThroat ? side > 0.0 : drawn > 0.0;
		vec3 axial = reflected ? vec3(-momentum.xy * pass.Texel.z, momentum.z) : momentum;
		vec3 line = local;
		vec3 stand = own ? pass.OwnStand.xyz : pass.OtherStand.xyz;
		vec3 start = cross(line, axial) - stand;
		start -= line * dot(start, line);
		float seen = own ? CubeStripDistance(ownDepth, line) : CubeStripDistance(otherDepth, line);
		bool eyeInside = inThroat ||
			length((pass.WorldToMouth * vec4(pass.Eye.xyz, 1.0)).xyz) < lens;
		float reach = pass.Ambient.w * lens * (eyeInside ? PARALLAX_REACH_INSIDE : 1.0);
		float weight = 1.0 - smoothstep(0.5 * reach, reach, seen);
		float discriminant = seen * seen - dot(start, start);
		mat4 toWorld = own ? pass.OwnToWorld : pass.OtherToWorld;
		if (toWorld[3].w > 0.5) {
			from = (toWorld * vec4(start + stand, 1.0)).xyz;
			way = normalize(mat3(toWorld) * line);
			along = sqrt(max(discriminant, 0.0));
			found = 1.0;
		}
		if (weight > 0.0 && discriminant > 0.0) {
			// Where the line meets what the cube saw: between its nearest
			// point (in front of the hit) and the one-step estimate, by
			// regula falsi on the cube's distance less the point's.
			float low = 0.0;
			float high = sqrt(discriminant);
			float lowGap = CubeGap(own, start);
			float highGap = CubeGap(own, start + line * high);
			// Through a doorway the estimate can land short of the hit (a
			// floor seen from above, farther along the line than the cube saw
			// straight down it), and the bracket then moves out once. Not for
			// a sphere (shape kind 0), whose estimate in front of what the
			// cube saw is a silhouette edge, where the estimate itself is the
			// better answer.
			if (lowGap > 0.0 && highGap >= 0.0 && pass.Mode.x > 0.5) {
				low = high;
				lowGap = highGap;
				high = 2.0 * high + lens;
				highGap = CubeGap(own, start + line * high);
			}
			// Illinois: an end kept twice in a row has its gap halved, so a
			// grazing wall (one end barely moves under plain regula falsi)
			// still converges in a few reads.
			int kept = 0;
			for (int step = 0; step < PARALLAX_STEPS && lowGap > 0.0 && highGap < 0.0; ++step) {
				float middle = low + (high - low) * lowGap / (lowGap - highGap);
				vec3 point = start + line * middle;
				float gap = CubeGap(own, point);
				// Within a thousandth of the distance is converged.
				if (abs(gap) < 1e-3 * length(point)) {
					low = middle;
					high = middle;
					break;
				}
				if (gap > 0.0) {
					low = middle;
					lowGap = gap;
					highGap *= kept < 0 ? 0.5 : 1.0;
					kept = min(kept, 0) - 1;
				} else {
					high = middle;
					highGap = gap;
					lowGap *= kept > 0 ? 0.5 : 1.0;
					kept = max(kept, 0) + 1;
				}
			}
			along = low == high ? low
				: (lowGap > 0.0 && highGap < 0.0 ? low + (high - low) * lowGap / (lowGap - highGap) : high);
			// A line that passes behind a near object meets no surface the cube
			// saw. The search then ends on the object's silhouette, and every such
			// eye ray lands on the same few edge texels: the edge smeared across the
			// hidden background in streaks. A point that far behind what the cube saw
			// there moves to the side that saw farthest, so the hidden part shows the
			// background beside the silhouette instead. One that is on a surface
			// stays, or every leaf and blade, which are all edge, would be sky.
			vec3 point = start + line * along;
			vec3 corrected = normalize(point);
			float behind = -CubeGap(own, point);
			float edge = smoothstep(EDGE_LOW, EDGE_HIGH, behind / max(length(point) - behind, 1e-3));
			if (edge > 0.0) {
				corrected = normalize(mix(corrected, FarthestBeside(own, corrected), edge));
			}
			local = normalize(mix(line, corrected, weight));
		}
		exitMet = length(start + stand + line * (discriminant > 0.0 ? along : seen));
	}
	vec4 texel = own ? CubeStripSample(ownCube, local) : CubeStripSample(otherCube, local);
	if (texel.a >= 0.5 || pass.Sky.x < 0.5) {
		return texel.rgb;
	}
	// Partly covered texels blend toward the sky with their coverage.
	vec3 world = normalize(mat3(own ? pass.OwnToWorld : pass.OtherToWorld) * local);
	vec3 sky = texture(environmentImage, EnvironmentUv(world)).rgb;
	return mix(sky, texel.rgb, clamp(texel.a * 2.0, 0.0, 1.0));
}

// How surely the lit frame shows what an exit line meets (0 to 1), and where. Where it
// does, an exit shows the frame at `uv` instead of the cube, so the lens bends the scene
// the eye sees rather than blending in a second, coarser image of it seen from the mouth
// centre.
//
// Follows the line through the frame's own depth: the place on it where the cube saw
// something is looked up in the frame, what the frame has there says how far along the
// line that is, and so on. That holds when it ends on screen (fading over SCREEN_MARGIN of
// the image toward its edges) within a pixel or two of the line, looked at from nearly the
// same way (SCENE_ALIKE), on what the cube saw too or so near the eye's own ray that it
// cannot be hidden from one and not from the other.
float SceneSees(vec3 from, vec3 way, float along, out vec2 uv) {
	uv = inUv;
	mat4 toClip = inverse(pass.InverseViewProjection);
	float expected = along, edge = 0.0, alike = 0.0;
	vec2 size = 1.0 / pass.Texel.xy, before = vec2(0.0);
	for (int look = 0; look <= SCENE_STEPS; ++look) {
		vec4 clip = toClip * vec4(from + way * along, 1.0);
		if (!(clip.w > 1e-6)) {
			return 0.0;
		}
		before = uv;
		uv = vec2(clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5);
		vec2 inside = min(uv, 1.0 - uv);
		edge = min(inside.x, inside.y);
		vec3 eye;
		vec3 ray;
		if (!(edge > 0.0) || !RayAt(uv, eye, ray)) {
			return 0.0;
		}
		alike = dot(ray, way);
		if (look == SCENE_STEPS) {
			break;
		}
		float forward = max(dot(pass.CameraDepth.xyz, ray), 1e-6);
		float depth = SceneDistance(uv) - dot(pass.CameraDepth, vec4(eye, 1.0));
		along = max(dot(eye + ray * (depth / forward) - from, way), 0.0);
	}
	float off = length((uv - before) * size);
	float same = 1.0 - smoothstep(SCENE_MATCH, 2.0 * SCENE_MATCH, abs(along - expected) / max(expected, 1e-3));
	vec4 there = toClip * vec4(from + way * expected, 1.0);
	float apart = there.w > 1e-6 ? length((there.xy / there.w * vec2(0.5, -0.5) + 0.5 - uv) * size) : 1e6;
	float past = smoothstep(SCENE_PAST.x, SCENE_PAST.y, abs(along - expected) / max(max(along, expected), 1e-3));
	float onScreen = smoothstep(0.0, mix(SCREEN_MARGIN.y, SCREEN_MARGIN.x, past), edge);
	return onScreen * smoothstep(SCENE_ALIKE.x, SCENE_ALIKE.y, alike) * (1.0 - smoothstep(SCENE_OFF.x, SCENE_OFF.y, off)) *
		max(same, 1.0 - smoothstep(SCENE_APART.x, SCENE_APART.y, apart));
}

// One exit's colour: the cube's, or the lit frame where it shows the same
// line (SceneSees). `sceneWeight` eases a barely bent exit to the frame
// under the pixel: the frame is read between the point and the pixel, and
// the cube is blended only where the frame does not show the point.
vec3 ShadeExit(MarchResult result, vec3 momentum, float sceneWeight) {
	vec3 from;
	vec3 way;
	float along;
	float found;
	vec3 colour = ExitColour(result, momentum, from, way, along, found);
	vec3 under = PictureColour(inUv);
	colour = mix(colour, under, sceneWeight);
	// The frame shows the side the eye is on. Its trees have no place in the other's sky.
	float side = abs(result.Side) < 0.5 ? result.LastSide : result.Side;
	float eyeSide = int(pass.Mode.z + 0.5) == 3 ? (pass.EyeState.w < 0.0 ? -1.0 : 1.0) : pass.Mode.y;
	if (found > 0.0 && side * eyeSide > 0.0) {
		vec2 uv;
		float seen = SceneSees(from, way, along, uv);
		if (seen > 0.0) {
			colour = mix(colour, PictureColour(mix(uv, inUv, sceneWeight)), seen);
		}
	}
	return colour;
}

// How far along a mouth-local ray, starting at `from` (its lens sphere
// entry), it first comes within reach of the shape: the throat bends a ray
// only within `Softness` of the shape, and the throat's depth, up to a quarter
// of the bounding radius, is added as a margin (a long throat bends a ray no
// farther out, and must not paint over what stands in front of the mouth). Sphere-traced on the shape's distance field; a ray that never comes
// that near inside the lens sphere returns its exit, where it is unbent.
float BendEnter(vec3 origin, vec3 direction, float from) {
	WormholeSurface surface = SurfaceOf();
	float reach = surface.Softness + min(surface.Depth, 0.25 * surface.Bound);
	float tolerance = 1e-4 * max(surface.Feature, 1.0);
	float along = dot(origin, direction);
	float exit = -along + sqrt(max(along * along - dot(origin, origin) + pass.Throat.z * pass.Throat.z, 0.0));
	float t = from;
	for (int step = 0; step < 64 && t < exit; ++step) {
		float gap = ShapeDistance(surface, origin + direction * t) - reach;
		if (gap <= tolerance) {
			return t;
		}
		t += gap;
	}
	return exit;
}

void main() {
	int mode = int(pass.Mode.z + 0.5);
	if (mode == 0) {
		outColour = pass.Mode.w > 1.5 ? vec4(-1.0) : (pass.Mode.w > 0.5 ? NOT_LENSED : texture(sceneColour, inUv));
		return;
	}
	vec3 eye;
	vec3 ray;
	bool aimed = RayAt(inUv, eye, ray);

	// The half-resolution exit pass: every ray that meets the lens, whatever
	// the scene puts in front of it, so the full pass can blend any pixel.
	if (pass.Mode.w > 2.5) {
		vec4 encoded = NOT_LENSED;
		if (aimed) {
			float enter;
			bool lensed = mode == 3 ||
				MeetsLens((pass.WorldToMouth * vec4(eye, 1.0)).xyz, normalize(mat3(pass.WorldToMouth) * ray), enter);
			if (lensed && !CoveredByLens(eye, ray, SceneDistance(inUv))) {
				encoded = EncodeTexel(Trace(mode, eye, ray));
			}
		}
		outColour = encoded;
		return;
	}

	if (!aimed) {
		discard;
	}
	vec3 momentum = MomentumOf(mode, eye, ray);
	vec3 direction = vec3(0.0);
	if (mode != 3) {
		vec3 origin = (pass.WorldToMouth * vec4(eye, 1.0)).xyz;
		direction = normalize(mat3(pass.WorldToMouth) * ray);
		float enter;
		bool meets = MeetsLens(origin, direction, enter);
		// Geometry nearer than where the ray can first bend stays in front of
		// the mouth. For a sphere that is the lens sphere; a marched shape
		// bends a ray only near its surface, so a body standing in front of a
		// doorway, inside the lens sphere but short of the opening, is not
		// painted over.
		if (meets && mode == 2) {
			enter = max(enter, BendEnter(origin, direction, enter));
		}
		float sceneDistance = SceneDistance(inUv);
		float eyeDepth = dot(pass.CameraDepth, vec4(eye, 1.0));
		float rayForward = dot(pass.CameraDepth.xyz, ray);
		// wormhole-ambient.frag has lit the scene this leaves.
		if (!meets || sceneDistance <= eyeDepth + rayForward * enter ||
			CoveredByLens(eye, ray, sceneDistance)) {
			discard;
		}
	}

	if (ShowsRider(eye, ray, SceneDistance(inUv))) {
		discard;
	}
	MarchResult result;
	bool diverged = false;
	int taken = pass.Table.z > 0.5 ? ReadExits(result, diverged) : EXITS_MARCH;
	// The exit and step outputs report this pixel's own ray.
	if (taken == EXITS_SCATTERED && pass.Mode.w > 0.5) {
		taken = EXITS_MARCH;
	}
	if (taken == EXITS_MARCH) {
		result = Trace(mode, eye, ray);
	}
	if (pass.Mode.w > 1.5) {
		// A blended pixel's cost is the half-resolution ray at its texel,
		// counted once per 2x2 block.
		float steps = float(result.Steps);
		if (pass.Table.z > 0.5 && ((int(gl_FragCoord.x) | int(gl_FragCoord.y)) & 1) == 0) {
			vec2 centre = (floor(gl_FragCoord.xy * 0.5) + 0.5) / ExitGridSize();
			vec3 texelEye;
			vec3 texelRay;
			if (RayAt(centre, texelEye, texelRay)) {
				steps += float(Trace(mode, texelEye, texelRay).Steps);
			}
		}
		outColour = vec4(steps);
		return;
	}
	if (pass.Mode.w > 0.5) {
		outColour = EncodeExit(result);
		return;
	}
	// The bodies standing in the other mouth's doorway, and the blended rows
	// beside it, are not in its cube: they were drawn from the eye through
	// the opening into their own layer, premultiplied with their coverage in
	// alpha. A doorway is flat, so a ray whose straight line crosses the
	// mouth plane inside the opening shows that layer in front of what the
	// cube saw, whatever the march made of a ray grazing the rim: an opaque
	// body alone, glass over the cube behind it.
	vec4 body = vec4(0.0);
	if (pass.RiderCount.y > 0.5 && pass.RiderCount.y < 1.5 && mode != 3) {
		vec3 local = (pass.WorldToMouth * vec4(eye, 1.0)).xyz;
		vec3 along = normalize(mat3(pass.WorldToMouth) * ray);
		float meet = abs(along.z) > 1e-6 ? -local.z / along.z : -1.0;
		if (meet > 0.0 && ShapeDistance(SurfaceOf(), vec3((local + along * meet).xy, 0.0)) < 0.0) {
			body = texture(throughBodies, inUv);
			if (body.a >= OPAQUE_LAYER) {
				outColour = vec4(body.rgb, 1.0);
				return;
			}
		}
	}
	// A marched ray the throat did not bend (it crossed only the flat sheet
	// around the shape) leaves on the drawn side the way it came. The scene
	// under the pixel is exact there and the cube is not, so it shows through:
	// a doorway in a wall keeps the real wall and floor around its opening.
	if (mode == 2 && taken != EXITS_SCATTERED && abs(result.Side) > 0.5 && result.Side * pass.Mode.y > 0.0 &&
		dot(result.Direction, direction) > UNBENT) {
		if (body.a <= 0.0) {
			discard;
		}
		outColour = vec4(body.rgb + (1.0 - body.a) * texture(sceneColour, inUv).rgb, 1.0);
		return;
	}
	// A sphere's table exit the throat barely bent leaves on the drawn side
	// almost the way it came, so the scene under the pixel is nearly right
	// there and the cube, seen from the mouth centre, is not. It fades to the
	// scene with the bend, so the lens sphere's edge (where the eye leaves it,
	// or a ray grazes it) is no seam between the cube and the scene. With the
	// eye inside the lens the fade also eases in from where a rider is
	// released (the throat's capture radius, shape size plus softness) to the
	// lens sphere, because the eye's own throat draw (mode 3) shows the cube
	// for every ray and the table takes over from it there.
	float sceneWeight = 0.0;
	if (mode == 1 && abs(result.Side) > 0.5 && result.Side * pass.Mode.y > 0.0) {
		float eyeRadius = length((pass.WorldToMouth * vec4(eye, 1.0)).xyz);
		float eyeFade = smoothstep(pass.Size.x + pass.Throat.y, pass.Throat.z, eyeRadius);
		sceneWeight = eyeFade * smoothstep(SPHERE_BENT, SPHERE_UNBENT, dot(result.Direction, direction));
	}
	if (sceneWeight >= 1.0) {
		discard;
	}
	// Where neighbouring rays scatter one ray per pixel is noise, so the four
	// exits around the pixel are shaded and blended: a filter only where the
	// picture would otherwise speckle.
	// With the eye in a throat, a pixel whose surrounding exits leave on
	// different sides or bend apart (the seam between the two worlds, and the
	// stripes the winding rays compress beside it) is the mean of four rays
	// across it, so edges there are smooth rather than stepped.
	vec3 colour = vec3(0.0);
	if (taken == EXITS_SCATTERED) {
		for (int corner = 0; corner < 4; ++corner) {
			colour += ShadeExit(exitCorners[corner], momentum, sceneWeight) * exitWeights[corner];
		}
	} else if (taken == EXITS_MARCH && mode == 3 && diverged) {
		for (int index = 0; index < 4; ++index) {
			vec3 sampleEye;
			vec3 sampleRay;
			if (!RayAt(inUv + SEAM_SAMPLES[index] * pass.Texel.xy, sampleEye, sampleRay)) {
				sampleRay = ray;
			}
			colour += 0.25 * ShadeExit(Trace(mode, eye, sampleRay), MomentumOf(mode, eye, sampleRay), sceneWeight);
		}
	} else {
		colour = ShadeExit(result, momentum, sceneWeight);
	}
	// A sign beyond a ball is drawn from the eye, as far off as the way to it is long
	// (`SignThroughBall`), and hidden by what the ray meets before it. One without depth is on top.
	if (pass.RiderCount.y > 1.5 && result.Side * pass.Mode.y < 0.0) {
		body = textureLod(throughBodies, inUv, 0.0);
		float stored = textureLod(signDepth, inUv, 0.0).r;
		if (body.a > 0.0 && !NothingDrawn(stored)) {
			float forward = CameraDepthAt(pass.InverseViewProjection, pass.CameraDepth, pass.Lens.xy, inUv, stored) -
				dot(pass.CameraDepth, vec4(eye, 1.0));
			float beyond = forward / max(dot(pass.CameraDepth.xyz, ray), 1e-6) -
				length((pass.WorldToMouth * vec4(eye, 1.0)).xyz);
			if (beyond > exitMet) {
				body = vec4(0.0);
			}
		}
	}
	outColour = vec4(body.rgb + (1.0 - body.a) * colour, 1.0);
}
