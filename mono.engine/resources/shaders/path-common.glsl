// What the path tracers share (R08): surfaces as rays find them, how they scatter,
// the lights that can be aimed at, and following a path through them.
// `path-trace.comp` sums it into the reference picture and `ray-lighting.glsl`
// starts it from the G-buffer in real time.
//
// Every surface is diffuse under a GGX layer, with the rasteriser's inputs and
// its Fresnel. At each one the sun, one local light, one emissive triangle and
// the sky are sampled directly; light a path runs into by itself is weighed
// against those by the power heuristic. A path's numbers are scrambled Sobol
// pairs of the seed, the pixel, the sample and the dimension, and nothing else.
//
// Define RAY_SCENE_COLOUR as 0 and RAY_SCENE_BUFFER as the number of samplers,
// which are the colour array, the data array, the sky, the pass's own and then the door's of
// path-doors.glsl.
// Define RAY_PLANTS where the scene holds plants leaf by leaf.

#define AIR_HEAD(row) trace.PlaceHead[row]
#define AIR_TABLE(row) trace.PlaceTable[row]

#include "ray-scene.glsl"
#include "ray-environment.glsl"
#include "path-scatter.glsl"
#include "ray-ground.glsl"
#include "path-random.glsl"
#include "path-water.glsl"
#include "path-doors.glsl"

layout(set = 0, binding = 1) uniform sampler2DArray dataLayers;
layout(set = 0, binding = 2) uniform sampler2D environmentImage;
// Local lights, three rows each, then emissive triangles.
layout(set = 0, binding = RAY_SCENE_BUFFER + 6, std430) readonly buffer Lights { vec4 Data[]; } lights;
layout(set = 0, binding = RAY_SCENE_BUFFER + 7, std430) readonly buffer Distribution { float Data[]; } distribution;

layout(set = 2, binding = 0) uniform TraceValues {
	vec4 Eye;
	vec4 Right;	  // across the image, from its middle to its edge
	vec4 Up;	  // up the image, likewise
	vec4 Forward; // to the middle of the image
	vec4 ToSun;	  // w the tangent of the sun's radius, zero for a point
	vec4 Sun;		// its light on a surface facing it, over pi
	vec4 Ambient;	// the sky's radiance everywhere
	vec4 Outdoor;	// and more from above; w 1 when there is a sky image instead
	uvec4 Size;		// width, height, first sample, seed
	uvec4 Counts;	// samples, most bounces, local lights, emitters
	// x the emitters' summed power, y one for a single ray towards the lights, z one past
	// the material row that heads the smooth ground's, or zero in a world without, w one
	// where neither the sun nor a lamp casts shadows
	vec4 Values;
	// Probes in the place of a camera, each with one tile of the picture for the ways round it:
	// how many along each way of their grid, and how many tiles in a row, or 0 for a camera.
	// The first of them then stands at `Eye` with the next ones at `Right`, `Up` and `Forward`, and
	// `Right.w` is a tile's side.
	uvec4 Probes;
	// `PlaceRows`.
	vec4 PlaceHead[12];
	vec4 PlaceTable[48];
} trace;

#include "engine-place.glsl"
#include "engine-air.glsl"

// Where the eye would stand, were the way a path has come through mouths straight: by its
// distance ground and water tell how fine to be.
vec3 pathEye = trace.Eye.xyz;

float EnvironmentShare(uint index, uint first) {
	return distribution.Data[index] - (index > first ? distribution.Data[index - 1u] : 0.0);
}

// How likely `EnvironmentSample` is to choose a direction, over solid angle.
float EnvironmentDensity(vec3 direction) {
	if (distribution.Data[ENVIRONMENT_TOTAL] <= 0.0) return 0.0;
	vec2 uv = EnvironmentCoordinate(direction);
	uvec2 cell = min(uvec2(fract(uv.x) * float(ENVIRONMENT_ACROSS), clamp(uv.y, 0.0, 1.0) * float(ENVIRONMENT_DOWN)),
		uvec2(ENVIRONMENT_ACROSS - 1u, ENVIRONMENT_DOWN - 1u));
	uint row = cell.y * ENVIRONMENT_ACROSS;
	float share = EnvironmentShare(ENVIRONMENT_ROWS + cell.y, ENVIRONMENT_ROWS) * EnvironmentShare(row + cell.x, row);
	float flatness = sqrt(max(1.0 - direction.y * direction.y, 1e-8));
	return share * float(ENVIRONMENT_ROWS) / (2.0 * PI * PI * flatness);
}

// The first of `count` running shares past `pick`, which becomes where in it.
uint EnvironmentPick(uint first, uint count, inout float pick) {
	uint low = 0u, high = count - 1u;
	while (low < high) {
		uint middle = (low + high) / 2u;
		if (distribution.Data[first + middle] > pick) high = middle;
		else low = middle + 1u;
	}
	float before = low > 0u ? distribution.Data[first + low - 1u] : 0.0;
	pick = clamp((pick - before) / max(distribution.Data[first + low] - before, 1e-12), 0.0, 0.99999994);
	return low;
}

vec3 EnvironmentSample(vec2 point, out float density) {
	uint row = EnvironmentPick(ENVIRONMENT_ROWS, ENVIRONMENT_DOWN, point.y);
	uint column = EnvironmentPick(row * ENVIRONMENT_ACROSS, ENVIRONMENT_ACROSS, point.x);
	vec2 uv = (vec2(column, row) + point) / vec2(ENVIRONMENT_ACROSS, ENVIRONMENT_DOWN);
	vec3 direction = EnvironmentDirection(uv);
	density = EnvironmentDensity(direction);
	return direction;
}

// Surfaces a path may pass through before it gives up.
const int MOST_PASSES = 16;

// --- random numbers ----------------------------------------------------------

uint Hash(uint value) {
	return RayHash(value);
}
uint Hash(uint a, uint b) {
	return Hash(a ^ (Hash(b) + 0x9e3779b9u + (a << 6) + (a >> 2)));
}

uint pixelSeed;
uint sampleIndex;

// The sample's point in one pair of dimensions, each coordinate under one.
vec2 Sample(uint pair) {
	uint seed = Hash(pixelSeed, pair);
	uvec2 point = SobolPoint(sampleIndex, seed, Hash(seed, 1u), Hash(seed, 2u));
	return min(vec2(point) * 2.3283064365386963e-10, vec2(0.99999994));
}

// Pairs each surface along a path uses.
// How likely a path in real time goes on, for each part of the light it still carries.
const float LIVE_STAYS = 2.0;
const uint PAIR_PASS = 0u, PAIR_LOBE = 1u, PAIR_DIRECTION = 2u, PAIR_LIGHT = 3u;
const uint PAIR_EMITTER = 4u, PAIR_POINT = 5u, PAIR_SKY = 6u, PAIR_SUN = 7u, PAIRS = 8u;

// --- surfaces ----------------------------------------------------------------

// Whether rays towards a light pass plants by, where their shadow is known better.
bool passesPlants = false;

float Channel(vec4 value, int channel) {
	return value[clamp(channel, 0, 3)];
}

#ifdef RAY_PLANTS
// The paint of a corner, as `glm::packF3x9_E1x5` packs it.
vec3 CornerPaint(uint row, uint corner) {
	uint bits = rayCorners.Data[row * 3u + corner].w;
	return vec3(bits & 511u, bits >> 9 & 511u, bits >> 18 & 511u) * exp2(float(bits >> 27) - 24.0);
}

// Colours a plant's surface by its corners and its own tint, and lets light through its
// leaves, never more of it than there is.
void PaintPlant(inout Surface surface, SceneHit hit, float passes) {
	uint painted = floatBitsToUint(rayTriangles.Data[hit.Row].C.w);
	float leaf = painted == 0u ? 1.0 : float(painted - 1u) / 254.0;
	if (painted != 0u)
		surface.Albedo *= CornerPaint(hit.Row, 0u) * (1.0 - hit.Weights.x - hit.Weights.y) +
			CornerPaint(hit.Row, 1u) * hit.Weights.x + CornerPaint(hit.Row, 2u) * hit.Weights.y;
	surface.Albedo *= mix(vec3(1.0), unpackUnorm4x8(rayInstances.Data[hit.Instance].Where.w).rgb, leaf);
	surface.Through = passes * leaf;
	surface.Albedo = min(surface.Albedo, vec3(1.0 / (1.0 + surface.Through)));
	surface.Passing = 0.0;
}
#endif

// A hit's own flag, past those of its material: the ray came to it from behind. Never the
// top bit: the flags come out of a float, where that is a sign, and a device that has no use
// for numbers so close to zero takes all the others away and leaves -0.
const uint RAY_LEAVING = 1024u;

Surface SurfaceAt(SceneHit hit, vec3 origin, vec3 direction) {
	RayTriangle triangle = rayTriangles.Data[hit.Row];
	RayInstance instance = rayInstances.Data[hit.Instance];
	uvec4 corners[3] = uvec4[3](rayCorners.Data[hit.Row * 3u], rayCorners.Data[hit.Row * 3u + 1u], rayCorners.Data[hit.Row * 3u + 2u]);
	vec3 parts = vec3(1.0 - hit.Weights.x - hit.Weights.y, hit.Weights);
	vec2 uv = uintBitsToFloat(corners[0].xy) * parts.x + uintBitsToFloat(corners[1].xy) * parts.y + uintBitsToFloat(corners[2].xy) * parts.z;
	RayMaterial material = RayMaterialAt(hit.Material, uv);
	uint flags = floatBitsToUint(material.Tint.w);
	if ((flags & RAY_LAYERS) != 0u) return GroundSurface(hit, origin, direction, pathEye);
	bool pixelated = (flags & RAY_PIXELATED) != 0u;
	vec2 at = RayCellCoordinate(material, uv);

	Surface surface;
	surface.Flags = flags;
	surface.Position = origin + direction * hit.Distance;
	surface.Away = hit.Distance;
	vec3 edge1 = triangle.B.xyz - triangle.A.xyz, edge2 = triangle.C.xyz - triangle.A.xyz;
	vec3 flat_ = RayWorldNormal(instance, cross(edge1, edge2));
	bool leaving = dot(flat_, direction) > 0.0;
	surface.Facing = leaving ? -flat_ : flat_;
	if (leaving) surface.Flags |= RAY_LEAVING;
	surface.Index = (flags & RAY_CUTOUT) != 0u ? 1.5 : max(material.Emission.w, 1.0);
	surface.Thickness = material.Cell.w;
	vec3 smoothed = RayUnpackNormal(corners[0].z) * parts.x + RayUnpackNormal(corners[1].z) * parts.y + RayUnpackNormal(corners[2].z) * parts.z;
	vec3 normal = dot(smoothed, smoothed) > 1e-8 ? RayWorldNormal(instance, smoothed) : flat_;

	if (material.Maps.y >= 0) {
		// The directions the image runs in over the surface.
		vec2 corner = uintBitsToFloat(corners[0].xy);
		vec2 uv1 = uintBitsToFloat(corners[1].xy) - corner, uv2 = uintBitsToFloat(corners[2].xy) - corner;
		float area = uv1.x * uv2.y - uv2.x * uv1.y;
		if (abs(area) > 1e-12) {
			vec3 across = (edge1 * uv2.y - edge2 * uv1.y) / area, along = (edge2 * uv1.x - edge1 * uv2.x) / area;
			// A row of the inverse over its squared length is an axis of the transform.
			vec3 tangent = vec3(0.0), bitangent = vec3(0.0);
			for (int axis = 0; axis < 3; ++axis) {
				vec3 turn = instance.Rows[axis].xyz / dot(instance.Rows[axis].xyz, instance.Rows[axis].xyz);
				tangent += turn * across[axis];
				bitangent += turn * along[axis];
			}
			float scale = inversesqrt(max(max(dot(tangent, tangent), dot(bitangent, bitangent)), 1e-20));
			vec3 mapped = RayTexel(dataLayers, material.Maps.y, at, pixelated).xyz * 2.0 - 1.0;
			normal = normalize(tangent * scale * mapped.x + bitangent * scale * mapped.y + normal * mapped.z);
		}
	}
	if (dot(normal, surface.Facing) < 0.0) normal = -normal;
	// A shading normal the ray comes from behind would lose light it never had.
	float seen = dot(normal, -direction);
	if (seen < 1e-3) normal = normalize(normal - direction * (1e-3 - seen));
	surface.Normal = normal;

	vec4 sampled = material.Maps.x < 0 ? vec4(1.0) : RayTexel(colourLayers, material.Maps.x, at, pixelated);
	float materialAlpha = sampled.a * material.Base.a;
	vec3 mapped = sampled.rgb * material.Base.rgb;
	uint mode = flags & RAY_ALPHA_MODE;
	surface.Albedo = material.Tint.rgb * mapped * material.Surface.rgb;
	if (mode == 0u) surface.Albedo = mix(material.Tint.rgb, surface.Albedo, materialAlpha);
	else if (mode == 2u) surface.Albedo = material.Tint.rgb * mapped * mix(vec3(1.0), material.Surface.rgb, materialAlpha);
	surface.Opacity = material.Surface.w * (mode == 1u && (flags & RAY_CUTOUT) == 0u ? materialAlpha : 1.0);

	// Below -1 an average stands for the image, in steps of 255; see `RayScene::Averaged`.
	float roughness = material.Maps.z >= 0 ? RayTexel(dataLayers, material.Maps.z, at, pixelated).r :
		material.Maps.z < -1 ? float(-2 - material.Maps.z) / 255.0 : 0.65;
	float metalness = material.Maps.w >= 0 ? RayTexel(dataLayers, material.Maps.w, at, pixelated).r :
		material.Maps.w < -1 ? float(-2 - material.Maps.w) / 255.0 : 0.0;
	if (material.More.y >= 0) {
		vec4 packed_ = RayTexel(dataLayers, material.More.y, at, pixelated);
		if (material.More.z < 4) roughness = Channel(packed_, material.More.z);
		if (material.More.w < 4) metalness = Channel(packed_, material.More.w);
	}
	roughness = clamp(roughness, 0.045, 1.0);
	surface.Metal = clamp(metalness, 0.0, 1.0);
	surface.Alpha = roughness * roughness;
	surface.Base = mix(vec3(0.04), surface.Albedo, surface.Metal) * material.Values.x;
	// Nothing reflects at a grazing angle when the specular factor took it away.
	surface.Grazing = clamp(50.0 * max(surface.Base.r, max(surface.Base.g, surface.Base.b)), 0.0, 1.0);
	surface.Emission = material.Emission.rgb;
	if (material.More.x >= 0) surface.Emission *= RayTexel(colourLayers, material.More.x, at, pixelated).rgb;
	surface.Passing = material.Values.y * (1.0 - surface.Metal);
	surface.MirrorShare = (flags & RAY_MIRROR) != 0u ? material.Cell.w : 0.0;
#ifdef RAY_PLANTS
	surface.Through = 0.0;
	if ((flags & RAY_PLANT) != 0u) PaintPlant(surface, hit, material.Values.y);
#endif
	return surface;
}

// A leaf of the box of plants a ray hit. They face every way alike, so a ray meets one
// the more often the more it faces the ray.
Surface HazeSurface(SceneHit hit, vec3 origin, vec3 direction) {
	RayMaterial material = rayMaterials.Data[hit.Material];
	Surface surface;
	surface.Flags = floatBitsToUint(material.Tint.w);
	surface.Index = 1.0;
	surface.Thickness = 0.0;
	surface.Position = origin + direction * hit.Distance;
	surface.Away = hit.Distance;
	uint seed = Hash(hazeSeed, hit.Instance);
	vec3 numbers = vec3(Hash(seed, 1u), Hash(seed, 2u), Hash(seed, 3u)) * 2.3283064365386963e-10;
	vec3 tangent, bitangent;
	Basis(-direction, tangent, bitangent);
	float turn = 2.0 * PI * numbers.x;
	surface.Facing = normalize((tangent * cos(turn) + bitangent * sin(turn)) * sqrt(numbers.y) - direction * sqrt(max(1.0 - numbers.y, 1e-6)));
	// One side answers for both, and which one goes by how much light each sends out.
	float through = material.Values.y;
	if (numbers.z * (1.0 + through) > 1.0) surface.Facing = -surface.Facing;
	surface.Normal = surface.Facing;
	surface.Albedo = min(material.Tint.rgb * material.Base.rgb * material.Surface.rgb * (1.0 + through), vec3(1.0));
	surface.Base = vec3(0.0);
	surface.Grazing = 0.0;
	surface.Alpha = 1.0;
	surface.Metal = 0.0;
	surface.Emission = vec3(0.0);
	surface.Opacity = 1.0;
	surface.Passing = 0.0;
	surface.MirrorShare = 0.0;
#ifdef RAY_PLANTS
	surface.Through = 0.0;
#endif
	return surface;
}

float Heuristic(float mine, float other) {
	float a = mine * mine, b = other * other;
	return a + b > 0.0 ? a / (a + b) : 0.0;
}

// --- light -------------------------------------------------------------------

// Off the surface by more than its position's rounding.
vec3 Leave(Surface surface, vec3 direction) {
	vec3 size = abs(surface.Position);
	float step = 2e-5 + 2e-6 * max(max(size.x, surface.Away), max(size.y, size.z));
	return surface.Position + surface.Facing * (dot(surface.Facing, direction) >= 0.0 ? step : -step);
}

// How far off the drawn ground the rays' may be at a place.
float GroundSlip(vec3 position) {
	if (trace.Values.z < 0.5) return 0.0;
	vec3 held = rayMaterials.Data[uint(trace.Values.z) - 1u].Emission.xyz;
	float away = distance(position, pathEye);
	return away > held.y ? away * held.z : 0.0;
}

// The mask of a ray towards something `distance` away. A lamp nearer than the ground is
// sure to be may stand above the drawn ground and under this one, so nothing is asked.
uint GroundTowards(vec3 position, float distance) {
	return distance > GroundSlip(position) ? RAY_GROUND : 0u;
}

// Whether a ray that met the ground came to it from beneath.
bool FromBeneath(SceneHit hit, vec3 direction) {
	RayTriangle triangle = rayTriangles.Data[hit.Row];
	return dot(cross(triangle.B.xyz - triangle.A.xyz, triangle.C.xyz - triangle.A.xyz), direction) > 0.0;
}

// A drawn place, moved out of the rays' ground when that covers it. The way out is the
// surface's own, so a cave's wall leads into the cave, and leans upwards for whatever
// stands on the ground.
vec3 OutOfGround(vec3 position, vec3 normal) {
	float slip = GroundSlip(position);
	if (slip <= 0.0) return position;
	vec3 direction = PlaceFacing(normal, position) < -0.1 ? normal : normalize(normal + PlaceUp(position));
	SceneHit hit;
	if (!TraceScene(position, direction, 0.0, slip, RAY_GROUND, false, hit)) return position;
	return FromBeneath(hit, direction) ? position + direction * hit.Distance : position;
}

// The bodies of water light aimed at goes by, a bit each: those the rasteriser lays over the
// surface that is lit, as it takes their colour from it.
uint aimPasses = 0u;

// What the water between a place and a light leaves of it. A shadow is never bent, so where the
// water lies is found on the straight way. The light came down through a flat surface though,
// which bends it, and it went the shorter way for that.
vec3 WaterLeaves(vec3 origin, vec3 direction, float distance) {
	vec3 depth = vec3(0.0);
	for (int index = 0; index < int(waters.Counts.x); ++index) {
		if ((aimPasses >> index & 1u) != 0u) continue;
		HeldWater body = waters.Bodies[index];
		vec2 span = WaterSpan(body, origin, direction);
		float ends = min(span.y, distance), metres = min(ends - max(span.x, 0.0), WATER_ENDLESS);
		if (metres <= 0.0) continue;
		if (direction.y > 0.0 && ends < distance && abs(origin.y + direction.y * ends - body.Place.y) < 1e-3 * (1.0 + ends))
			metres *= WaterSlant(direction.y) * direction.y;
		depth += body.Lost.rgb * metres;
	}
	return exp(-depth);
}

// How much light gets from a surface to something `distance` away. `blocked` takes
// how far off something in its way is, or below zero.
vec3 Reach(Surface surface, vec3 direction, float distance, out float blocked) {
	vec3 origin = Leave(surface, direction);
	SceneHit hit;
	blocked = -1.0;
	hazeSums = true;
	hazeDepth = 0.0;
	hazeBegins = 1e30;
	hazeOwn = 0.0;
	coverSums = true;
	coverLeft = vec3(1.0);
	coverBegins = 1e30;
	coverDepth = coverOpen = vec3(0.0);
	coverEnds = 0.0;
	uint mask = RAY_SHADOW | RAY_SHADOW_BLENDED | GroundTowards(surface.Position, distance) | (passesPlants ? 0u : RAY_SHADOW_HAZE);
	bool stops = TraceScene(origin, direction, 0.0, distance, mask, true, hit);
	hazeSums = coverSums = false;
	if (stops) {
		blocked = hit.Distance;
		return vec3(0.0);
	}
	float begins = hazeDepth > 0.0 ? min(hazeBegins, coverBegins) : coverBegins;
	if (begins < 1e30) blocked = begins;
	float hazed = exp(-hazeDepth) * (1.0 - hazeOwn);
	if (hazed < 1e-3) return vec3(0.0);
	vec3 left = vec3(hazed);
	if (coverBegins < 1e30) left *= CoverLeaves(distance);
	if (waters.Counts.x > 0u) left *= WaterLeaves(origin, direction, distance);
	return left;
}

vec3 Reach(Surface surface, vec3 direction, float distance) {
	float blocked;
	return Reach(surface, direction, distance, blocked);
}

vec3 SkyTowards(vec3 direction) {
	if (trace.Outdoor.w > 0.5) return textureLod(environmentImage, EnvironmentCoordinate(direction), 0.0).rgb;
	return trace.Ambient.rgb + (PlaceFacing(direction, pathEye) > 0.0 ? trace.Outdoor.rgb : vec3(0.0));
}

// Past the last of the smooth ground a ray that goes down finds more of it, and not the
// sky under the horizon, so how far the ground here reaches makes little difference. On a round
// body it is the ball at its zero height.
bool MeetsFarGround(vec3 origin, vec3 direction) {
	if (trace.Values.z <= 0.5) return false;
	if (!PlaceIsRound()) return direction.y < 0.0;
	return BallAlong(PlaceUp(origin), PLACE_BODY.w, max(PlaceAltitude(origin), 1.0), direction) >= 0.0;
}

// What the air on a way of the path takes from it and adds. Too little to see on a short one.
void ThroughAirBetween(vec3 origin, vec3 direction, float metres, inout vec3 gathered, inout vec3 carried) {
	if (metres < 100.0 || !AirIsThere()) return;
	vec3 there = origin + direction * metres;
	AirBetween air = AirTo(
		PlaceUp(origin), PlaceAltitude(origin), direction * metres, PlaceAltitude(there), PlaceUp(there), 6
	);
	gathered += carried * air.Light * AIR_LIGHT.rgb;
	carried *= air.Through;
}

// The light such a ray brings: of level ground at the height the rest of it ends at, lit
// by the sun and by the sky straight above. None where the ray began under the ground, which
// has nothing below it to meet: far off the rays' ground is too coarse for a narrow cave, and
// what is drawn in there is inside the rock to them.
vec3 FarGround(vec3 origin, vec3 direction) {
	vec3 up = PlaceUp(origin);
	SceneHit over;
	if (TraceScene(origin, up, 0.0, 1e30, RAY_GROUND, false, over) && FromBeneath(over, up)) return vec3(0.0);
	uint head = uint(trace.Values.z) - 1u;
	float down = max(origin.y - rayMaterials.Data[head].Emission.x, 1.0) / max(-direction.y, 1e-4);
	if (PlaceIsRound()) down = BallAlong(up, PLACE_BODY.w, max(PlaceAltitude(origin), 1.0), direction);
	vec3 place = origin + direction * down;
	up = PlaceUp(place);
	float strength;
	vec3 colour = GroundCover(head, place, up, vec4[4](vec4(0.0), vec4(0.0), vec4(0.0), vec4(0.0)),
		length(place - pathEye), down, strength).rgb;
	return colour * (trace.Sun.rgb * SunThroughAir(place) * max(dot(trace.ToSun.xyz, up), 0.0) + SkyTowards(up));
}

// A local light's radiance over pi at a point, as the rasteriser falls it off.
vec3 LocalLight(uint index, vec3 position, out vec3 direction, out float distance) {
	vec4 place = lights.Data[index * 3u], colour = lights.Data[index * 3u + 1u], cone = lights.Data[index * 3u + 2u];
	vec3 offset = place.xyz - position;
	distance = length(offset);
	direction = distance > 0.0 ? offset / distance : vec3(0.0, 1.0, 0.0);
	if (distance >= place.w) return vec3(0.0);
	float share = distance / place.w;
	float window = (1.0 - share * share) * (1.0 - share * share);
	float spot = 1.0;
	if (cone.w > -1.0) spot = smoothstep(cone.w, mix(cone.w, 1.0, 0.1), dot(-direction, normalize(cone.xyz)));
	return colour.rgb * window / (1.0 + distance * distance) * spot;
}

// The lights `DirectLobes` may aim at.
const uint AIM_SUN = 1u, AIM_LOCAL = 2u, AIM_EMITTER = 4u, AIM_SKY = 8u;
const uint AIM_ALL = 15u;

bool Lit(Lobes lobes) {
	vec3 value = lobes.Diffuse + lobes.Specular;
	return max(value.r, max(value.g, value.b)) > 0.0;
}

// How many points on emitters are weighed for the one ray that goes to them: at the surface
// a picture shows, and at those a path comes to later, whose light is spread too wide for the
// choice to show.
const uint EMITTERS_WEIGHED = 8u, EMITTERS_WEIGHED_LATER = 2u;
// What the last choice weighed. A program that chooses for a surface itself sets it before.
uint emittersWeighed = EMITTERS_WEIGHED;
// How many of the points weighed on emitters fall in a direction, over solid angle.
float EmitterDensity(vec3 emission, float distance2, float facing) {
	return float(emittersWeighed) * Luminance(emission) / trace.Values.x * distance2 / facing;
}

// Light a bent layer would carry on to find by itself is shared with it by the
// power heuristic: `apart` when each layer is followed by a path of its own,
// otherwise one path follows either.
Lobes Shared(Surface surface, vec3 view, Lobes lobes, vec3 light, float chosen, bool apart) {
	float both = apart ? 0.0 : ScatterDensity(surface, view, lobes);
	lobes.Diffuse *= light * (Heuristic(chosen, apart ? lobes.DiffuseDensity : both) / chosen);
	lobes.Specular *= light * (Heuristic(chosen, apart ? lobes.SpecularDensity : both) / chosen);
	return lobes;
}

// Light that arrives if nothing stands in the way.
struct Aimed {
	vec3 Direction;
	float Distance; // to where a ray may be blocked, below zero for no ray at all
	vec3 Diffuse, Specular;
};
const int MOST_AIMED = 4;

// Where on the sun a ray goes.
vec3 TowardsSun(vec2 point) {
	if (trace.ToSun.w <= 0.0) return trace.ToSun.xyz;
	vec3 tangent, bitangent;
	Basis(trace.ToSun.xyz, tangent, bitangent);
	float phi = 2.0 * PI * point.x, radius = trace.ToSun.w * sqrt(point.y);
	return normalize(trace.ToSun.xyz + tangent * cos(phi) * radius + bitangent * sin(phi) * radius);
}

// One of the points on emitters that are weighed, with its share of their light.
//
// @param pick Which emitter, by power.
Aimed AimAtEmitter(Surface surface, vec3 view, bool apart, float pick, vec2 point) {
	Aimed nothing = Aimed(vec3(0.0), 0.0, vec3(0.0), vec3(0.0));
	uint base = trace.Counts.z * 3u, low = 0u, high = trace.Counts.w - 1u;
	while (low < high) {
		uint middle = (low + high) / 2u;
		if (lights.Data[base + middle].z > pick) high = middle;
		else low = middle + 1u;
	}
	uvec2 where = floatBitsToUint(lights.Data[base + low].xy);
	RayTriangle triangle = rayTriangles.Data[where.y];
	RayInstance instance = rayInstances.Data[where.x];
	float root = sqrt(point.x);
	vec2 weights = vec2(root * (1.0 - point.y), root * point.y);
	vec3 at = triangle.A.xyz * (1.0 - weights.x - weights.y) + triangle.B.xyz * weights.x + triangle.C.xyz * weights.y;
	vec3 world = instance.Position.xyz;
	for (int axis = 0; axis < 3; ++axis)
		world += instance.Rows[axis].xyz / dot(instance.Rows[axis].xyz, instance.Rows[axis].xyz) * (at[axis] - instance.Rows[axis].w);
	vec3 offset = world - surface.Position;
	float distance = length(offset);
	if (distance <= 1e-4) return nothing;
	vec3 direction = offset / distance;
	vec3 normal = RayWorldNormal(instance, cross(triangle.B.xyz - triangle.A.xyz, triangle.C.xyz - triangle.A.xyz));
	float facing = abs(dot(normal, direction));
	Lobes lobes = EvaluateLobes(surface, view, direction);
	if (facing <= 1e-4 || !Lit(lobes)) return nothing;
	// Most lights are one plain colour, and where on it the point lies then says nothing.
	uint run = instance.Where.y + floatBitsToUint(triangle.B.w);
	vec2 uv = vec2(0.0);
	if (rayMaterials.Data[run].More.x >= 0 || floatBitsToUint(rayMaterials.Data[run].Values.z) != 0u) uv = RayTexCoord(where.y, weights);
	RayMaterial material = RayMaterialAt(run, uv);
	vec3 emission = material.Emission.rgb;
	float chosen = EmitterDensity(emission, distance * distance, facing);
	if (material.More.x >= 0) emission *= RayTexel(colourLayers, material.More.x, RayCellCoordinate(material, uv), false).rgb;
	lobes = Shared(surface, view, lobes, emission, chosen, apart);
	// Stops short of the surface it is aimed at.
	return Aimed(direction, distance * 0.9999 - 1e-4, lobes.Diffuse, lobes.Specular);
}

#ifdef RAY_SPLIT
// Whether `DirectLobes` sends the sun a ray of its own, to its middle, and leaves its light in
// `sunFound` in place of what it returns. That light has no noise, so it needs no other frames
// and no blur, and a shadow seen in a mirror is there in the first frame.
bool sunApart = false;
Lobes sunFound;
// The widest sun, as the tangent of its radius, whose shadows are taken for sharp in there.
const float SHARP_SUN = 0.01;
#endif

// Light reaching a surface straight from what `aims` names, by layer. Each gets a
// ray, or with `trace.Values.y` set one ray serves them all: it goes to one of
// them, chosen by the light each would bring if seen.
Lobes DirectLobes(Surface surface, vec3 view, uint pairs, uint aims, bool apart) {
	// No entry is read before it is written. But Mesa's compiler for AMD (RADV 26.3.1) keeps empty ones
	// in memory when it runs out of registers, and then rays miss everything and blue is random bits.
	const Aimed blank = Aimed(vec3(0.0), 0.0, vec3(0.0), vec3(0.0));
	Aimed aimed[MOST_AIMED] = Aimed[MOST_AIMED](blank, blank, blank, blank);
	// How many of them, at the front, have a ray to themselves where the others share one.
	int count = 0, alone = 0;
	if ((aims & AIM_SUN) != 0u && max(trace.Sun.r, max(trace.Sun.g, trace.Sun.b)) > 0.0) {
		vec3 direction = TowardsSun(Sample(pairs + PAIR_SUN));
#ifdef RAY_SPLIT
		if (sunApart) direction = trace.ToSun.xyz, alone = 1;
#endif
		Lobes lobes = EvaluateLobes(surface, view, direction);
		vec3 left = SunThroughAir(surface.Position);
		aimed[count++] = Aimed(
			direction, trace.Values.w > 0.5 ? -1.0 : 1e30, lobes.Diffuse * PI * trace.Sun.rgb * left, lobes.Specular * PI * trace.Sun.rgb * left
		);
	}

	// One local light, chosen by how much it could give here.
	if ((aims & AIM_LOCAL) != 0u && trace.Counts.z > 0u) {
		float weights = 0.0, pick = Sample(pairs + PAIR_LIGHT).x;
		vec3 direction;
		float distance;
		for (uint index = 0u; index < trace.Counts.z; ++index)
			weights += Luminance(LocalLight(index, surface.Position, direction, distance));
		if (weights > 0.0) {
			float reached = 0.0, target = pick * weights;
			for (uint index = 0u; index < trace.Counts.z; ++index) {
				vec3 arriving = LocalLight(index, surface.Position, direction, distance);
				float weight = Luminance(arriving);
				reached += weight;
				if (weight <= 0.0 || (reached < target && index + 1u < trace.Counts.z)) continue;
				Lobes lobes = EvaluateLobes(surface, view, direction);
				float near = lights.Data[index * 3u + 1u].w;
				vec3 light = PI * arriving * (weights / weight);
				aimed[count++] = Aimed(direction, near < 0.0 || trace.Values.w > 0.5 ? -1.0 : max(distance - near, 0.0), lobes.Diffuse * light, lobes.Specular * light);
				break;
			}
		}
	}

	// A point on an emissive triangle. Several are drawn by area and brightness, and one of
	// them by the light it would bring here, so a ray seldom goes to one that is far off or
	// behind the surface (Talbot et al., "Importance Resampling for Global Illumination").
	if ((aims & AIM_EMITTER) != 0u && trace.Counts.w > 0u) {
		vec2 picks = Sample(pairs + PAIR_EMITTER), point = Sample(pairs + PAIR_POINT);
		float sum = 0.0;
		Aimed kept;
		for (uint one = 0u; one < emittersWeighed; ++one) {
			// Spread evenly over the emitters, and over their faces by the plastic number.
			Aimed drawn = AimAtEmitter(surface, view, apart, (float(one) + picks.x) / float(emittersWeighed),
				fract(point + float(one) * vec2(0.7548776662, 0.5698402910)));
			float brings = Luminance(drawn.Diffuse + drawn.Specular);
			if (brings <= 0.0) continue;
			sum += brings;
			// Each stays with the odds its light has among those so far, by one number that is
			// stretched back out every time.
			float share = brings / sum;
			if (picks.y < share) {
				kept = drawn;
				picks.y /= share;
			} else {
				picks.y = (picks.y - share) / (1.0 - share);
			}
		}
		if (sum > 0.0) {
			float rest = sum / Luminance(kept.Diffuse + kept.Specular);
			kept.Diffuse *= rest;
			kept.Specular *= rest;
			aimed[count++] = kept;
		}
	}

	// The sky where it is brightest. An even one is found well enough by itself.
	if ((aims & AIM_SKY) != 0u && trace.Outdoor.w > 0.5 && distribution.Data[ENVIRONMENT_TOTAL] > 0.0) {
		float chosen;
		vec3 direction = EnvironmentSample(Sample(pairs + PAIR_SKY), chosen);
		Lobes lobes = EvaluateLobes(surface, view, direction);
		if (chosen > 0.0 && !MeetsFarGround(surface.Position, direction) && Lit(lobes)) {
			lobes = Shared(surface, view, lobes, SkyTowards(direction), chosen, apart);
			aimed[count++] = Aimed(direction, 1e30, lobes.Diffuse, lobes.Specular);
		}
	}

	Lobes total = Lobes(vec3(0.0), vec3(0.0), 0.0, 0.0);
#ifdef RAY_SPLIT
	sunFound = total;
#endif
	if (trace.Values.y > 0.5 && count > alone + 1) {
		float weights[MOST_AIMED], sum = 0.0;
		for (int index = alone; index < count; ++index)
			sum += weights[index] = Luminance(aimed[index].Diffuse + aimed[index].Specular);
		// Dark ones all, which send no ray below.
		if (sum > 0.0) {
			float pick = Sample(pairs + PAIR_LIGHT).y * sum;
			int taken = alone;
			while (taken + 1 < count && pick >= weights[taken])
				pick -= weights[taken++];
			aimed[alone] = aimed[taken];
			aimed[alone].Diffuse *= sum / max(weights[taken], 1e-20);
			aimed[alone].Specular *= sum / max(weights[taken], 1e-20);
		}
		count = alone + 1;
	}
	for (int index = 0; index < count; ++index) {
		Aimed one = aimed[index];
		if (!Lit(Lobes(one.Diffuse, one.Specular, 0.0, 0.0))) continue;
		vec3 left = one.Distance < 0.0 ? vec3(1.0) : Reach(surface, one.Direction, one.Distance);
#ifdef RAY_SPLIT
		if (index < alone) {
			sunFound = Lobes(one.Diffuse * left, one.Specular * left, 0.0, 0.0);
			continue;
		}
#endif
		total.Diffuse += one.Diffuse * left;
		total.Specular += one.Specular * left;
	}
	return total;
}

#ifdef RAY_CACHE
// --- light kept by place -----------------------------------------------------

#include "ray-cache.glsl"

// Metres across a cell near the eye, and how far off cells begin to grow with their distance.
const float CACHE_LEAST = 0.25, CACHE_NEAR = 8.0;
// How far off a surface, in parts of a cell, the short rays inside a cell go.
const float CACHE_LIFT = 0.1;
// Paths a cell needs before others may end at it.
const uint CACHE_ENOUGH = 4u;

struct Cell {
	uint First, Key; // where its row of places begins, and its name there
	vec3 Corner;
	float Size;
};

float CellSize(vec3 position) {
	float away = distance(position, trace.Eye.xyz);
	// What stands near the far mouth of a pair is seen from as near as it is through that one.
	for (int door = 0; door < int(doors.Counts.x); ++door)
		away = min(away, distance(trace.Eye.xyz, DoorMiddle(door)) + distance(DoorMiddle(door ^ 1), position));
	return CACHE_LEAST * exp2(max(floor(log2(max(away, 1e-3) / CACHE_NEAR)), 0.0));
}

Cell CellOf(Surface surface) {
	Cell cell;
	cell.Size = CellSize(surface.Position);
	// Most surfaces lie on round numbers, right between two cells, so all are taken a little
	// off themselves. The other way round walls stand between cells, as they should.
	ivec3 at = ivec3(floor((surface.Position + surface.Facing * (0.25 * cell.Size)) / cell.Size));
	cell.Corner = vec3(at) * cell.Size;
	vec3 side = abs(surface.Facing);
	int axis = side.x > side.y ? (side.x > side.z ? 0 : 2) : (side.y > side.z ? 1 : 2);
	uint kind = uint(axis) * 2u + (surface.Facing[axis] < 0.0 ? 1u : 0u) + floatBitsToUint(cell.Size);
	cell.First = (Hash(Hash(Hash(uint(at.x), uint(at.y)), uint(at.z)), kind) & (CACHE_CELLS / CACHE_ROW - 1u)) * CACHE_ROW;
	cell.Key = max(Hash(Hash(Hash(uint(at.z) ^ 0x5bd1e995u, uint(at.x)), kind), uint(at.y)), 1u);
	return cell;
}

// Where in the table a cell is, or `CACHE_CELLS`.
uint CellPlace(Cell cell) {
	for (uint place = cell.First; place < cell.First + CACHE_ROW; ++place)
		if (rayCells.Data[place] == cell.Key) return place;
	return CACHE_CELLS;
}

// What of white light a surface gives back, whichever way.
vec3 GivenBack(Surface surface) {
	return clamp(surface.Albedo * (1.0 - surface.Metal) + surface.Base, 0.04, 1.0);
}

// Whether a surface looks about the same from all sides, so that one number stands for its light.
// Foliage fills space, with more cells than there will ever be paths for.
bool KeepsLight(Surface surface) {
	return surface.Alpha > 0.06 && surface.MirrorShare <= 0.0 && (surface.Flags & RAY_HAZE) == 0u;
}

// Whether nothing stands between a surface and its cell's anchor. The two sides of a thin
// wall share the cells the wall goes through, and the light of one is not that of the other.
bool Anchored(Surface surface, Cell cell, uint anchor) {
	vec3 parts = vec3(anchor & 1023u, anchor >> 10 & 1023u, anchor >> 20 & 1023u) / 1023.0;
	vec3 lift = surface.Facing * (CACHE_LIFT * cell.Size);
	vec3 way = cell.Corner + (2.0 * parts - 0.5) * cell.Size - surface.Position;
	float far = length(way);
	SceneHit hit;
	return far < 1e-3 * cell.Size || !TraceScene(surface.Position + lift, way / far, 0.0, far, RAY_BOUNCE | RAY_GROUND, true, hit);
}

// The light that falls on a surface, as its cell has it. False when too little is known.
bool CachedLight(Surface surface, out vec3 light) {
	light = vec3(0.0);
	Cell cell = CellOf(surface);
	uint place = CellPlace(cell);
	if (place == CACHE_CELLS) return false;
	uint at = CACHE_LIGHT + 4u * place;
	if (CachePaths(rayCells.Data[at + 3u]) < CACHE_ENOUGH) return false;
	uint anchor = rayCells.Data[CACHE_ANCHORS + place];
	if ((anchor & CACHE_SPLIT) != 0u && !Anchored(surface, cell, anchor)) return false;
	light = uintBitsToFloat(uvec3(rayCells.Data[at], rayCells.Data[at + 1u], rayCells.Data[at + 2u]));
	return true;
}

#ifdef RAY_CACHE_FILLS
// The cells a path came to, what it carried and had gathered there, and what the surface gives back.
const int MOST_FILLED = 4;
// Surfaces past the limit of the picture's own paths that one of these may still come to.
const uint FILL_BEYOND = 4u;
int filled = 0;
// Whether paths go on past cells that know their light.
bool fillWhole = false;
uint fillPlace[MOST_FILLED];
vec3 fillCarried[MOST_FILLED], fillBefore[MOST_FILLED];

// The place of a surface's cell, made if need be, or `CACHE_CELLS` when there is no room or
// the surface is on the other side of something.
uint FillPlace(Surface surface) {
	Cell cell = CellOf(surface);
	uint place = CellPlace(cell);
	for (uint next = cell.First; place == CACHE_CELLS && next < cell.First + CACHE_ROW; ++next) {
		uint held = atomicCompSwap(rayCells.Data[next], 0u, cell.Key);
		if (held == cell.Key) place = next;
		if (held != 0u) continue;
		uvec3 parts = uvec3(clamp(((surface.Position - cell.Corner) / cell.Size + 0.5) * 0.5, 0.0, 1.0) * 1023.0 + 0.5);
		uint anchor = CACHE_ANCHORED | parts.x | parts.y << 10 | parts.z << 20;
		// A wall through the cell is known of before anything comes from behind it.
		vec3 across, along, lift = surface.Position + surface.Facing * (CACHE_LIFT * cell.Size);
		Basis(surface.Facing, across, along);
		SceneHit hit;
		for (int way = 0; way < 4; ++way) {
			vec3 to = (way < 2 ? across : along) * ((way & 1) == 0 ? 1.0 : -1.0);
			if (TraceScene(lift, to, 0.0, 1.5 * cell.Size, RAY_BOUNCE | RAY_GROUND, true, hit)) anchor |= CACHE_SPLIT;
		}
		rayCells.Data[CACHE_ANCHORS + next] = anchor;
		return next;
	}
	if (place == CACHE_CELLS) return place;
	uint anchor = rayCells.Data[CACHE_ANCHORS + place];
	if (anchor == 0u) return CACHE_CELLS;
	if (Anchored(surface, cell, anchor)) return place;
	atomicOr(rayCells.Data[CACHE_ANCHORS + place], CACHE_SPLIT);
	return CACHE_CELLS;
}
#endif
#endif

// --- one path ----------------------------------------------------------------

// The clear things a ray is inside, the last it came into on top. That one rules: it says how
// light bends and what colour it takes, so things may reach into each other and lie at the same
// place. A ray in more than `MOST_CLEARS` goes straight through the rest.
const int MOST_CLEARS = 3;
struct Clears {
	// rgb what a metre leaves of light, w the index of refraction.
	vec4 Looks[MOST_CLEARS];
	uint Instances[MOST_CLEARS];
	int Deep;
};
const Clears NO_CLEARS = Clears(vec4[3](vec4(1.0), vec4(1.0), vec4(1.0)), uint[3](0u, 0u, 0u), 0);
// What stands for water among the instances, before the body's number.
const uint IS_WATER = 0x80000000u;

// Where on the pile an instance is, or -1.
int HeldAt(Clears clears, uint instance) {
	for (int at = clears.Deep - 1; at >= 0; --at)
		if (clears.Instances[at] == instance) return at;
	return -1;
}
void PutIn(inout Clears clears, Surface surface, uint instance) {
	vec3 metre = exp(-MetreTakes(surface.Albedo, surface.Thickness));
	clears.Looks[clears.Deep] = vec4(metre, surface.Index);
	clears.Instances[clears.Deep++] = instance;
}
void PutInWater(inout Clears clears, int index) {
	vec4 lost = waters.Bodies[index].Lost;
	clears.Looks[clears.Deep] = vec4(exp(-lost.rgb - lost.a), WATER_BENDS);
	clears.Instances[clears.Deep++] = IS_WATER | uint(index);
}
// Puts in the water of `bodies`, a bit each.
void PutInWaters(inout Clears clears, uint bodies) {
	for (int index = 0; index < int(waters.Counts.x) && clears.Deep < MOST_CLEARS; ++index)
		if ((bodies >> index & 1u) != 0u) PutInWater(clears, index);
}
void TakeOut(inout Clears clears, int held) {
	for (int at = held; at + 1 < clears.Deep; ++at) {
		clears.Looks[at] = clears.Looks[at + 1];
		clears.Instances[at] = clears.Instances[at + 1];
	}
	--clears.Deep;
}
float ClearIndex(Clears clears) {
	return clears.Deep > 0 ? clears.Looks[clears.Deep - 1].w : 1.0;
}
// What `metres` of what it is in leave of light.
vec3 ClearLeaves(Clears clears, float metres) {
	return clears.Deep > 0 ? pow(clears.Looks[clears.Deep - 1].rgb, vec3(max(metres, 0.0))) : vec3(1.0);
}

// The body of water on top of the pile, or -1.
int ClearWater(Clears clears) {
	uint top = clears.Deep > 0 ? clears.Instances[clears.Deep - 1] : 0u;
	return (top & IS_WATER) != 0u ? int(top & 255u) : -1;
}

// What the next path `Follow` takes starts inside of.
Clears pathClears = NO_CLEARS;
// The bodies of water it does not meet, a bit each: those the rasteriser lays over the surface
// it starts at, which took the light on its way down from it too.
uint pathPasses = 0u;
// The metres of water it goes before that takes light from it: those whose colour the rasteriser
// lays over the picture for an eye under water.
float pathDrawn = 0.0;
// How likely a path must have been to go where it goes to be bent by clear things. Lights
// are aimed at straight through them, so a path that shares its light with those rays goes
// straight as well. One off a near mirror shares next to nothing.
const float LIKELY_BENDS = 20.0;
// Times a path turns inside clear things before it goes straight on out of them.
const int MOST_TURNS = 10;
// The share of light below which a path in clear things ends.
const float LEAST_CARRIED = 1e-3;
const float LEAST_TURNED = 0.1;

#ifdef RAY_CACHE
// Whether paths look at the light kept by place.
bool cacheAsked = false;
#endif

// Two numbers that go with nothing else a path draws.
vec2 LooseSample(uint pairs, uint turn) {
	uint seed = Hash(Hash(pixelSeed, sampleIndex), pairs * 64u + turn);
	return min(vec2(Hash(seed, 1u), Hash(seed, 2u)) * 2.3283064365386963e-10, vec2(0.99999994));
}

// The side of a clear surface that a ray turned to comes out on, held to its flat one.
vec3 Refracted(Surface surface, vec3 direction, vec3 normal, float slower) {
	vec3 bent = refract(direction, normal, 1.0 / slower);
	if (dot(bent, surface.Facing) >= 0.0) bent = refract(direction, surface.Facing, 1.0 / slower);
	return dot(bent, bent) > 0.0 ? normalize(bent) : direction;
}
vec3 Reflected(Surface surface, vec3 direction, vec3 normal) {
	vec3 back = reflect(direction, normal);
	return normalize(dot(back, surface.Facing) > 0.0 ? back : reflect(direction, surface.Facing));
}

// Turns a ray at the border of two clear things: off it, or through it bent.
//
// @param slower How much slower light is past the border than before it.
// @return Whether it went through.
bool Turn(Surface surface, inout vec3 direction, float slower, uint pairs, uint turn) {
	vec3 normal = surface.Alpha > 0.003 ? VisibleNormal(surface, -direction, LooseSample(pairs, turn)) : surface.Normal;
	float cosine = clamp(-dot(direction, normal), 0.0, 1.0);
	float reflects = DielectricFresnel(cosine, slower) * ((surface.Flags & RAY_LEAVING) != 0u ? 1.0 : surface.Grazing);
	// In real time a small share goes the way of the large one: to choose the rare way at
	// times is noise all over the glass for light one hardly sees.
	if (trace.Values.y > 0.5) reflects = clamp((reflects - LEAST_TURNED) / (1.0 - 2.0 * LEAST_TURNED), 0.0, 1.0);
	if (turn < uint(MOST_TURNS) && LooseSample(pairs, turn + 32u).x < reflects) {
		direction = Reflected(surface, direction, normal);
		return false;
	}
	direction = reflects < 1.0 ? Refracted(surface, direction, normal, slower) : direction;
	return true;
}

#ifdef RAY_SPLIT
// A program that defines `RAY_SPLIT` has light that came by no chance at all, through clear
// glass and off exact mirrors, apart from the rest: it has no noise, so no filter need touch it.
//
// Whether the next path starts out so.
bool plainStart = false;
// What the last path found that way.
vec3 plainFound;
// The surface that ended it: how rough it is, and what of white light it gives back.
float seenRoughness;
vec3 seenShare;
// Whether chance had a part in which surface the last path came to first, and so in `reached`.
bool reachedByChance;
// The way the smaller share of light went at the borders the paths came to, the largest so
// far, for the program to follow as a path of its own.
vec3 sideOrigin, sideDirection, sideCarried;
Clears sideClears;

// `Turn` without the dice: the path goes where most of the light does.
//
// @param before What the ray was in, and `after` what it is in past the border.
bool Part(Surface surface, inout vec3 direction, float slower, Clears before, Clears after, uint turn, inout vec3 carried) {
	float reflects = DielectricFresnel(clamp(-dot(direction, surface.Normal), 0.0, 1.0), slower) *
		((surface.Flags & RAY_LEAVING) != 0u ? 1.0 : surface.Grazing);
	vec3 off = Reflected(surface, direction, surface.Normal);
	vec3 through = reflects < 1.0 ? Refracted(surface, direction, surface.Normal, slower) : direction;
	bool turns = reflects >= 0.5 && turn < uint(MOST_TURNS);
	vec3 rest = carried * min(reflects, 1.0 - reflects);
	if (Luminance(rest) > Luminance(sideCarried)) {
		sideDirection = turns ? through : off;
		sideOrigin = Leave(surface, sideDirection);
		sideClears = turns ? after : before;
		sideCarried = rest;
	}
	// One that was within for too long goes out with all it has.
	if (turn < uint(MOST_TURNS)) carried *= max(reflects, 1.0 - reflects);
	direction = turns ? off : through;
	return !turns;
}
#endif

// The nearest side of a body of water that a ray comes to, or 1e30. `passes` has a bit for each
// body it goes by.
float WaterBorder(vec3 origin, vec3 direction, float nearest, Clears clears, uint passes, out int index) {
	float border = 1e30;
	index = -1;
	for (int body = 0; body < int(waters.Counts.x); ++body) {
		if ((passes >> body & 1u) != 0u) continue;
		vec2 span = WaterSpan(waters.Bodies[body], origin, direction);
		bool within = HeldAt(clears, IS_WATER | uint(body)) >= 0;
		// A ray that slid out at a corner leaves where it is.
		float at = within ? max(span.y, nearest) : span.x < span.y ? span.x : -1.0;
		if (at < nearest || (!within && at <= nearest) || at >= border) continue;
		border = at;
		index = body;
	}
	return border;
}

// The surface of a body of water at a hit.
Surface WaterAt(int index, vec3 origin, vec3 direction, float away, bool leaving) {
	Surface surface;
	surface.Position = origin + direction * away;
	surface.Away = away;
	// With parallel rays a pixel is as large everywhere.
	float reach = trace.Eye.w > 0.5 ? distance(origin, pathEye) + away : 1.0;
	vec3 level;
	vec3 normal = WaterOutwards(index, surface.Position, direction, reach * 2.0 * length(trace.Up.xyz) / float(trace.Size.y), level);
	surface.Facing = leaving ? -level : level;
	surface.Normal = leaving ? -normal : normal;
	float seen = dot(surface.Normal, -direction);
	if (seen < 1e-3) surface.Normal = normalize(surface.Normal - direction * (1e-3 - seen));
	surface.Flags = RAY_SOLID | (leaving ? RAY_LEAVING : 0u);
	surface.Albedo = vec3(1.0);
	surface.Base = vec3(0.02);
	surface.Grazing = 1.0;
	surface.Alpha = 0.0;
	surface.Metal = 0.0;
	surface.Emission = vec3(0.0);
	surface.Opacity = 1.0;
	surface.Passing = 1.0;
	surface.Index = WATER_BENDS;
	surface.Thickness = 1.0;
	surface.MirrorShare = 0.0;
#ifdef RAY_PLANTS
	surface.Through = 0.0;
#endif
	return surface;
}

// The light a body of water scatters back along `metres` of a ray from `start`, as
// `WaterWithin` has it: the share grows with the way and takes no colour of its own.
vec3 WaterGives(int index, vec3 start, vec3 direction, float metres) {
	HeldWater body = waters.Bodies[index];
	float shares = 1.0 - exp(-body.Lost.a * metres);
	if (shares <= 0.0) return vec3(0.0);
	vec3 light = trace.Ambient.rgb + (trace.Outdoor.w > 0.5 ? vec3(0.0) : trace.Outdoor.rgb);
	float high = max(trace.ToSun.y, 0.0);
	if (high * max(trace.Sun.r, max(trace.Sun.g, trace.Sun.b)) > 0.0) {
		vec3 sun = trace.Sun.rgb * SunThroughAir(start) * high;
		if (trace.Values.w <= 0.5) {
			// Asked once, at the middle of what one sees of the water.
			float lost = body.Lost.a + dot(body.Lost.rgb, vec3(1.0 / 3.0));
			Surface place;
			place.Position = start + direction * min(0.5 * metres, 0.7 / max(lost, 1e-3));
			place.Facing = vec3(0.0, 1.0, 0.0);
			place.Away = 0.0;
			// Its own colour is left out, as `WaterWithin` leaves it.
			uint passes = aimPasses;
			aimPasses |= 1u << index;
			sun *= Reach(place, trace.ToSun.xyz, 1e30);
			aimPasses = passes;
		}
		light += sun;
	}
	return body.Colour.rgb * light * shares;
}

// Where clear things touch, their borders are crossed as one: a ray that has crossed the first is
// past the second and would never meet it. Puts into `after`, or takes out, what else begins or
// ends where a ray crosses the border of `instance`.
void CrossTouching(inout Clears after, Surface surface, uint instance, vec3 origin, vec3 direction, float away, uint mask, uint passes) {
	vec3 past = Leave(surface, direction);
	float room = 2.0 * distance(past, surface.Position) / max(abs(dot(surface.Facing, direction)), 0.05);
	rayGoesBy = instance;
	SceneHit hit;
	bool met = TraceScene(origin, direction, max(away - room, 0.0), away + room, mask & (RAY_CAMERA_BLENDED | RAY_BOUNCE_BLENDED), false, hit);
	rayGoesBy = RAY_NO_INSTANCE;
	if (met) {
		Surface other = SurfaceAt(hit, origin, direction);
		int held = HeldAt(after, hit.Instance);
		bool solid = (other.Flags & RAY_SOLID) != 0u, leaves = (other.Flags & RAY_LEAVING) != 0u;
		if (solid && leaves && held >= 0) TakeOut(after, held);
		if (solid && !leaves && held < 0 && after.Deep < MOST_CLEARS && other.Opacity * other.Passing > 0.5)
			PutIn(after, other, hit.Instance);
	}
	if (waters.Counts.x == 0u) return;
	uint round_ = WatersRound(past) & ~passes;
	for (int body = 0; body < int(waters.Counts.x); ++body) {
		uint water = IS_WATER | uint(body);
		if (water == instance) continue;
		int held = HeldAt(after, water);
		if ((round_ >> body & 1u) == 0u) {
			if (held >= 0) TakeOut(after, held);
		} else if (held < 0 && after.Deep < MOST_CLEARS) PutInWater(after, body);
	}
}

// Follows a path on from `origin` and gathers the light it finds, times `carried`.
//
// `scattered` is where it last scattered, and `likely` how likely it was to come
// this way: below zero when no light could have been aimed at from there. A path that
// starts inside something clear says so with `pathClears`.
// `bounce` counts the surfaces it has scattered at, and `trace.Counts.y` ends it.
// `reached` takes how far the first surface was, clear or not, a great distance for the sky,
// or less than zero for a path cut short before it met anything.
vec3 Follow(
	vec3 origin, vec3 direction, uint mask, vec3 carried, vec3 scattered, float likely, uint bounce, out float reached
) {
	vec3 gathered = vec3(0.0);
	// The light that fell on the last surface, where it scatters, and what of it came back.
	vec3 fell = vec3(0.0), gave = vec3(0.0);
	reached = 1e30;
	pathEye = trace.Eye.xyz;
	// How far the ray went before the mouths it came through.
	float before = 0.0;
	bool first = true;
	Clears clears = pathClears;
	pathClears.Deep = 0;
	uint goesBy = pathPasses;
	pathPasses = 0u;
	float drawn = pathDrawn;
	pathDrawn = 0.0;
	aimPasses = drawn > 0.0 ? ~0u : goesBy;
#ifdef RAY_SPLIT
	bool plain = plainStart;
	hazeMet = false;
	plainFound = vec3(0.0);
	reachedByChance = false;
	seenRoughness = 0.0;
	seenShare = vec3(1.0);
#endif
#ifdef RAY_CACHE
	// How wide a patch the path stands for where it has come to, and how fast that grows on
	// its way: by the widest lobe it came off, since a mirror narrows nothing.
	float patch_ = 0.0, opens = likely > 0.0 ? inversesqrt(PI * likely) : 0.0;
#endif
	int passes = 0;
	for (;; ++bounce) {
		uint pairs = 1u + bounce * PAIRS;
		groundSpread = bounce == 0u ? GROUND_SEEN : GROUND_LIT;
		SceneHit hit;
		Surface surface;
		// `clearFrom` is how far along the ray it came into what it is in.
		float nearest = 0.0, clearFrom = 0.0;
		// The mouth it has just come out at.
		int leftDoor = -1;
		bool found;
		// Straight through what is not there, or is clear.
		hazeSeed = Hash(Hash(pixelSeed, sampleIndex), pairs);
		for (;;) {
			int water = -1;
			float border = waters.Counts.x > 0u ? WaterBorder(origin, direction, nearest, clears, goesBy, water) : 1e30;
			int door = -1;
			if (doors.Counts.x > 0u) {
				float opens_ = DoorBorder(origin, direction, nearest, leftDoor, door);
				if (opens_ < border) border = opens_, water = -1;
				else door = -1;
			}
			found = TraceScene(origin, direction, nearest, border, mask, false, hit);
			bool wets = !found && water >= 0 && !raySpent;
			if (wets) {
				hit.Distance = border;
				hit.Instance = IS_WATER | uint(water);
				found = true;
			}
			bool enters = !found && door >= 0 && !raySpent;
			if (enters) hit.Distance = border;
			int inside = ClearWater(clears);
			if (clears.Deep > 0 && (found || enters || (inside >= 0 && !raySpent))) {
				// What the ray was in on its way here.
				float metres = max((found || enters ? hit.Distance : WATER_ENDLESS) - clearFrom, 0.0);
				if (inside >= 0) {
					float laid = min(drawn, metres);
					drawn -= laid;
					metres -= laid;
					vec3 given = carried * WaterGives(inside, origin + direction * (clearFrom + laid), direction, metres);
#ifdef RAY_SPLIT
					if (plain) plainFound += given;
					else
#endif
						gathered += given;
				}
				carried *= ClearLeaves(clears, metres);
				clearFrom = hit.Distance;
				// Too little is left for anyone to see what comes next.
				if (max(carried.r, max(carried.g, carried.b)) < LEAST_CARRIED) {
					if (first) reached = before + min(hit.Distance, WATER_ENDLESS);
					return gathered;
				}
			}
#ifdef RAY_SPLIT
			plain = plain && !hazeMet;
			reachedByChance = reachedByChance || (first && hazeMet);
#endif
			if (enters && LeavesWorld(door)) {
				vec3 light = carried * DoorShows(origin + direction * border);
				if (first) reached = before + border;
#ifdef RAY_SPLIT
				if (plain) plainFound += light;
				else
#endif
					gathered += light;
				return gathered;
			}
			if (enters) {
				// All of its light goes on from the other mouth, into the water round that one.
				if (++passes > MOST_PASSES) return gathered + carried * gave;
				float way = distance(pathEye, origin) + border;
				leftDoor = ThroughDoor(door, border, origin, direction);
				pathEye = origin - direction * way;
				clears = NO_CLEARS;
				PutInWaters(clears, WatersRound(origin));
				goesBy = aimPasses = 0u;
				drawn = 0.0;
				// Nothing was aimed at from the far side, so what the path finds there counts whole.
				likely = -1.0;
				if (first) before += border;
#ifdef RAY_CACHE
				patch_ += border * opens;
#endif
				nearest = clearFrom = 0.0;
				continue;
			}
			if (!found) break;
			if (!wets && (rayInstances.Data[hit.Instance].Where.z & RAY_ANY_HAZE) != 0u) {
				surface = HazeSurface(hit, origin, direction);
				break;
			}
			surface = wets ? WaterAt(water, origin, direction, border, HeldAt(clears, hit.Instance) >= 0)
						   : SurfaceAt(hit, origin, direction);
			// A solid thing stops all of the light, whatever the number.
			float pick = 0.0;
			if (surface.Opacity < 1.0 || surface.Passing > 0.0)
				pick = passes == 0 ? Sample(pairs + PAIR_PASS).x
								   : float(Hash(Hash(pixelSeed, sampleIndex), pairs * 64u + uint(passes))) * 2.3283064365386963e-10;
			bool clear = pick >= surface.Opacity;
			bool tinted = !clear && pick < surface.Opacity * surface.Passing;
#ifdef RAY_SPLIT
			if ((surface.Flags & (RAY_SOLID | RAY_LEAVING)) != (RAY_SOLID | RAY_LEAVING) &&
				(fract(surface.Opacity) > 0.0 || fract(surface.Passing) > 0.0)) {
				plain = false;
				reachedByChance = reachedByChance || first;
			}
			plain = plain && ((surface.Flags & RAY_SOLID) == 0u || surface.Alpha <= 0.003);
#endif
			if ((surface.Flags & RAY_SOLID) != 0u) {
				bool leaves = (surface.Flags & RAY_LEAVING) != 0u;
				int held = HeldAt(clears, hit.Instance);
				bool bends = likely < 0.0 || likely > LIKELY_BENDS;
				// Light leaves what it never came into: the ray began in there, as for an eye in glass.
				if (leaves && held < 0 && bends && clears.Deep == 0 && InBoxOf(hit.Instance, origin)) {
					PutIn(clears, surface, hit.Instance);
					held = 0;
					carried *= ClearLeaves(clears, hit.Distance);
				}
				if ((leaves ? held >= 0 : tinted && held < 0 && clears.Deep < MOST_CLEARS) && (bends || wets)) {
					if (++passes > MOST_PASSES) return gathered;
					Clears after = clears;
					if (leaves) TakeOut(after, held);
					else if (wets) PutInWater(after, water);
					else PutIn(after, surface, hit.Instance);
					if (leaves || clears.Deep > 0)
						CrossTouching(after, surface, hit.Instance, origin, direction, hit.Distance, mask, goesBy);
					// Between a thing and one like it, or inside the one that rules, there is no border.
					float slower = ClearIndex(after) / ClearIndex(clears);
					bool crosses = true;
					if (bends && abs(slower - 1.0) > 1e-4) {
#ifdef RAY_SPLIT
						if (plain) crosses = Part(surface, direction, slower, clears, after, uint(passes), carried);
						else
#endif
							crosses = Turn(surface, direction, slower, pairs, uint(passes));
					}
					if (crosses) clears = after;
					clearFrom = 0.0;
					leftDoor = -1;
					origin = Leave(surface, direction);
					// What is in clear things looks to be about where they are, and how far a ray went
					// in them differs from one pixel to the next.
					if (first) reached = before + hit.Distance;
					first = false;
					nearest = 0.0;
					continue;
				}
				// Its colour is all on the side the ray came in by, unless the ray began within.
				if (leaves) {
					clear = true, tinted = false;
					if (held >= 0) TakeOut(clears, held);
				}
			}
			if (!clear && !tinted) break;
			if (++passes > MOST_PASSES) return gathered;
			if (tinted) carried *= surface.Albedo;
			nearest = hit.Distance * 1.00001 + 1e-5;
		}
		// A path cut short on its way takes what it did not reach to shine as the last surface did.
		if (!found && raySpent) {
			if (first) reached = -1.0;
			return gathered + carried * gave;
		}
		// The eye sees the ground end where the rasteriser draws it to.
		bool past = !found && bounce > 0u && MeetsFarGround(origin, direction);
#ifdef RAY_SPLIT
		if (!found && plain && !past) {
			plainFound += carried * SkyTowards(direction);
			return gathered;
		}
#endif
		if (past) {
			vec3 light = vec3(0.0), beyond = carried;
			if (PlaceIsRound())
				ThroughAirBetween(
					origin, direction, BallAlong(PlaceUp(origin), PLACE_BODY.w, max(PlaceAltitude(origin), 1.0), direction), light, beyond
				);
			light += beyond * FarGround(origin, direction);
#ifdef RAY_SPLIT
			if (plain) plainFound += light;
			else
#endif
				gathered += light;
			return gathered;
		}
		if (!found) {
			float weight = 1.0;
			if (trace.Outdoor.w > 0.5 && likely >= 0.0) weight = Heuristic(likely, EnvironmentDensity(direction));
			return gathered + carried * SkyTowards(direction) * weight;
		}

		if (first) reached = before + hit.Distance;
		first = false;
		ThroughAirBetween(origin, direction, hit.Distance, gathered, carried);

		if (max(surface.Emission.r, max(surface.Emission.g, surface.Emission.b)) > 0.0) {
			float weight = 1.0;
			if ((surface.Flags & RAY_LISTED) != 0u && likely >= 0.0) {
				vec3 offset = surface.Position - scattered;
				float facing = abs(dot(surface.Facing, direction));
				float chosen = EmitterDensity(rayMaterials.Data[hit.Material].Emission.rgb, dot(offset, offset), max(facing, 1e-6));
				weight = Heuristic(likely, chosen);
			}
#ifdef RAY_SPLIT
			if (plain) plainFound += carried * surface.Emission;
			else
#endif
				gathered += carried * surface.Emission * weight;
		}
#ifdef RAY_CACHE
		patch_ += hit.Distance * opens;
#ifdef RAY_CACHE_FILLS
		// Sent for a place that keeps nothing. In a wood most are, and to go on costs more than the
		// cells there save.
		if (filled == 0 && (surface.Flags & RAY_HAZE) != 0u) return gathered;
#endif
		if (cacheAsked && KeepsLight(surface)) {
			vec3 light;
#ifdef RAY_CACHE_FILLS
			// The first cell is what the path was sent for. It ends at the next one that knows
			// its light, but for some that see to it that this one stays known too.
			if (!fillWhole && filled > 0 && LooseSample(pairs, 63u).x > 0.25 && CachedLight(surface, light))
				return gathered + carried * GivenBack(surface) * light;
			if (filled < MOST_FILLED) {
				uint place = FillPlace(surface);
				if (place != CACHE_CELLS || filled == 0) {
					fillPlace[filled] = place;
					fillCarried[filled] = carried * GivenBack(surface);
					fillBefore[filled++] = gathered;
				}
			}
#else
			// Only where a cell is less than the path stands for, or cells would be seen.
			if (patch_ > CellSize(surface.Position) && CachedLight(surface, light))
				return gathered + carried * GivenBack(surface) * light;
#endif
		}
#endif
#ifdef RAY_CACHE_FILLS
		// What these miss, every path that ends at their cells misses too, and closed rooms were a
		// tenth too dark. Not right after the lights changed, when the late light is still the old.
		if (bounce >= trace.Counts.y + (fillWhole ? 0u : FILL_BEYOND)) {
#else
		if (bounce >= trace.Counts.y) {
#endif
			// In real time a path ends early. The surface it ends at is taken to be lit as the
			// last one was, or rooms would come out dark. Once only: what would go round after
			// that is not known, and to guess it makes a half open room too bright and noisy.
			if (trace.Values.y > 0.5) gathered += carried * fell * surface.Albedo;
			return gathered;
		}
		mask = RAY_BOUNCE | RAY_BOUNCE_BLENDED | RAY_BOUNCE_HAZE | RAY_GROUND;
		hazeSeen = (surface.Flags & RAY_HAZE) != 0u ? -direction : vec3(0.0);

		vec2 lobe = Sample(pairs + PAIR_LOBE);
#ifdef RAY_SPLIT
		if (plain && surface.MirrorShare < 1.0) {
			bool mirrors = surface.MirrorShare <= 0.0 && surface.Metal >= 0.99 && surface.Alpha <= 0.003;
			if (mirrors) {
				carried *= Fresnel(surface, max(-dot(surface.Normal, direction), 0.0));
				direction = reflect(direction, surface.Normal);
				if (dot(direction, surface.Facing) <= 0.0) return gathered;
				likely = -1.0;
				origin = Leave(surface, direction);
				scattered = surface.Position;
				continue;
			}
			plain = false;
			sunApart = surface.MirrorShare <= 0.0 && trace.ToSun.w <= SHARP_SUN;
			seenRoughness = sqrt(surface.Alpha);
			seenShare = clamp(surface.Albedo * (1.0 - surface.Metal) + surface.Base, 0.04, 1.0);
		}
#endif
		if (lobe.y < surface.MirrorShare) {
			carried *= rayMaterials.Data[hit.Material].Tint.rgb;
			direction = reflect(direction, surface.Normal);
			if (dot(direction, surface.Facing) <= 0.0) return gathered;
			likely = -1.0;
		} else {
			// Conditioned on not having gone through, so the share is back to one.
			surface.Passing = 0.0;
			vec3 view = -direction;
			// Haze answers from the far side of a leaf too.
			if (dot(surface.Facing, view) < 0.0) view = -view;
			emittersWeighed = bounce == 0u ? EMITTERS_WEIGHED : EMITTERS_WEIGHED_LATER;
			Lobes direct = DirectLobes(surface, view, pairs, AIM_ALL, false);
			gathered += carried * (direct.Diffuse + direct.Specular);
#ifdef RAY_SPLIT
			if (sunApart) {
				plainFound += carried * (sunFound.Diffuse + sunFound.Specular);
				direct.Diffuse += sunFound.Diffuse;
				sunApart = false;
			}
#endif
			gave = direct.Diffuse;
			fell = direct.Diffuse / max(surface.Albedo, vec3(0.05));
			vec2 point = Sample(pairs + PAIR_DIRECTION);
			DoorAim aim;
			aim.Share = 0.0;
			// Its smooth layer needs its own ways.
			if (doors.Counts.x > 0u && surface.Alpha > 0.09 && surface.Metal < 0.5 && (surface.Flags & RAY_HAZE) == 0u)
				aim = DoorsAround(surface.Position, surface.Normal);
			if (point.x < aim.Share) direction = TowardsDoor(aim, surface.Position, point);
			else {
				point.x = min((point.x - aim.Share) / (1.0 - aim.Share), 0.99999994);
				direction = Scatter(surface, view, lobe.x, point);
			}
			vec3 value = Evaluate(surface, view, direction, likely);
			if (likely > 0.0 && aim.Share > 0.0)
				likely = likely * (1.0 - aim.Share) + DoorDensity(aim, surface.Position, direction);
			if (likely <= 0.0) return gathered;
			carried *= value / likely;
#ifdef RAY_CACHE
			opens = max(opens, inversesqrt(PI * likely));
#endif
		}
		origin = Leave(surface, direction);
		scattered = surface.Position;

		// Past a few bounces, dim paths stop and the rest make up for them. In real time
		// that starts at the first one, since most surfaces hand on a small part of the light.
		bool live = trace.Values.y > 0.5;
		if (bounce >= (live ? 1u : 3u)) {
			float most = max(carried.r, max(carried.g, carried.b));
			float stay = live ? clamp(LIVE_STAYS * most, 0.05, 1.0) : clamp(most, 0.02, 0.95);
			if (stay < 1.0 && Sample(pairs + PAIR_PASS).y >= stay) return gathered;
			carried /= stay;
		}
		if (max(carried.r, max(carried.g, carried.b)) <= 0.0) return gathered;
	}
}
