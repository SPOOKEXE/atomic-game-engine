// The fragment half: looks into a mesh's impostor.
//
// The three baked views nearest to this one each say how far along the line of
// sight their surface is. Those distances are averaged into one point, and that
// point is read in all three. Reading each view at a point of its own would show a
// thin branch once for each, side by side.
//
// The shared point follows Bruneton and Neyret, "Real-time Realistic Rendering
// and Lighting of Forests", section 5.
//
// A shadow map defines IMPOSTOR_SHADOW: its depth does not run the way a scene's does.
// The check of a new atlas defines IMPOSTOR_WHOLE: it wants all that is covered at all.
// A plant defines IMPOSTOR_PLANE: its depth is that of `ProjectImpostorPlane`, and it must not write
// `gl_FragDepth`. See "The depth of a plant" in docs/engine/IMPOSTORS.md.
#include "impostor-common.glsl"
#include "scene-depth.glsl"

layout(location = 0) in vec3 inPoint;
layout(location = 1) flat in vec4 inEye;
layout(location = 2) flat in vec3 inTint;
layout(location = 3) flat in uint inFade;
layout(location = 4) flat in vec3 inCentre;
layout(location = 5) flat in vec3 inHalf;
layout(location = 6) flat in vec4 inTurn;
layout(location = 7) flat in vec3 inShrink;
layout(location = 8) in vec3 inLean;
layout(location = 9) flat in uvec3 inLabels;
layout(location = 14) flat in float inThin;

#ifndef IMPOSTOR_SAMPLERS
#define IMPOSTOR_SAMPLERS
layout(set = 2, binding = 0) uniform sampler2D impostorColour;
layout(set = 2, binding = 1) uniform sampler2D impostorSurface;
layout(set = 2, binding = 2) uniform sampler2D impostorTraits;
#endif

// Between the eye and the square there is nothing, so a surface is only ever farther.
#if !defined(IMPOSTOR_WHOLE) && !defined(IMPOSTOR_PLANE)
#ifdef IMPOSTOR_SHADOW
layout(depth_greater) out float gl_FragDepth;
#else
layout(depth_less) out float gl_FragDepth;
#endif
#endif

// How `inThin` holds a number for each of the finest levels: the finest lowest, each in so many
// bits. A float holds all of them exactly.
const uint IMPOSTOR_THIN_LEVELS = 4u, IMPOSTOR_THIN_BITS = 6u;

// From this level on a tile lies on under a dozen pixels, and one view does for the three.
const float IMPOSTOR_SMALL = 1.5;

struct ImpostorHit {
	vec3 Colour;
	vec3 Normal;
	// As `impostor-common.glsl` lists them.
	vec4 Traits;
	float Coverage;
	// How much the normals that were averaged into this one agree, 0 to 1.
	float Together;
	// Where the surface is, squeezed.
	vec3 Point;
	// Which level of the atlas it was read from.
	float Level;
};

// One of the three views.
struct ImpostorView {
	vec2 Tile;
	vec3 Direction, Right, Up;
	float Weight;
	// How much of the line of sight goes along the view.
	float Facing;
};

// The atlas place of a point, kept inside the view's tile.
vec2 ImpostorUv(ImpostorView view, vec3 point, float margin) {
	vec2 at = vec2(dot(point, view.Right), -dot(point, view.Up)) * 0.5 + 0.5;
	return (view.Tile + clamp(at, margin, 1.0 - margin)) / IMPOSTOR_VIEWS;
}

// How far down the line of sight this view's surface is, taken from what it
// recorded where `point` falls, and how much is there.
vec2 ImpostorReach(ImpostorView view, vec3 point, float margin, float level) {
	vec2 uv = ImpostorUv(view, point, margin);
	float covered = textureLod(impostorColour, uv, level).a;
	if (covered < 0.02) return vec2(0.0);
	float height = textureLod(impostorSurface, uv, level).a / covered * 2.0 - 1.0;
	return vec2((dot(inPoint, view.Direction) - height) / view.Facing, covered);
}

ImpostorView ImpostorViewOf(vec2 tile, float weight, vec3 sight) {
	ImpostorView view;
	view.Tile = tile;
	view.Weight = weight;
	view.Direction = ImpostorDirection(tile);
	ImpostorBasis(view.Direction, view.Right, view.Up);
	view.Facing = max(dot(sight, view.Direction), 0.2);
	return view;
}

// How much of what a level of the atlas covers thinly is drawn, from 0 to 1.
float ImpostorThin(uint level) {
	const uint most = (1u << IMPOSTOR_THIN_BITS) - 1u;
	return float(uint(inThin) >> min(level, IMPOSTOR_THIN_LEVELS - 1u) * IMPOSTOR_THIN_BITS & most) / float(most);
}

// Whether a pixel is too thinly covered to be drawn. Cut at half covered, an outline stands where
// the mesh's does. But twigs thinner than a pixel never cover half of one and would all be gone.
// So the check of an atlas finds out how much area the cut takes at each level (`ImpostorThin` in
// ImpostorLibrary.cpp), and that much of what is below the cut is drawn by lot, by how much of
// its pixel it covers: a twig is a dotted line then, as it is of the mesh. A solid thing misses
// nothing and is only cut.
bool ImpostorGap(float covered, float level) {
	if (covered >= IMPOSTOR_EDGE) return false;
	uint near = uint(level);
	float thin = mix(ImpostorThin(near), ImpostorThin(near + 1u), fract(level));
	// Turned against the pattern of `FoliageFaded`, or the two would fade together.
	float lot = fract(52.9829189 * fract(dot(gl_FragCoord.yx, vec2(0.06711056, 0.00583715))));
	return covered * thin <= lot;
}

// Discards a pixel with nothing there. What cannot be seen is found out with as few reads as
// that takes, for half of a square is air and reads are nearly all it costs. The views have
// names and are no array: one that is stepped through at run time goes to slow memory.
ImpostorHit LookIntoImpostor() {
	vec3 sight = inEye.w > 0.5 ? normalize(inEye.xyz - inPoint) : inEye.xyz;
	// A line that misses the sphere meets nothing: a fifth of the square.
	float along = dot(inPoint, sight);
	vec3 middle = inPoint - sight * along;
	if (dot(middle, middle) > 1.0) discard;
	vec2 place = ImpostorTile(inEye.xyz);
	vec2 corner = min(floor(place), vec2(IMPOSTOR_VIEWS - 2.0));
	vec2 part = place - corner;
	vec2 beside = corner + (part.x > part.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0));
	vec3 weights = vec3(1.0 - max(part.x, part.y), abs(part.x - part.y), min(part.x, part.y));
	// One level for every read, from how large a texel is on the screen. The
	// reads jump between tiles, where a derivative would mean nothing. It is one
	// finer than that, because three mixed views are already softer than one.
	float texel = length(fwidth(inPoint)) * 0.7071 * 0.5 * IMPOSTOR_TILE;
	float level = clamp(log2(max(texel, 1e-4)) - 1.0, 0.0, 4.0);
	float margin = 0.5 * exp2(ceil(level)) / IMPOSTOR_TILE;
	bool mixed = level < IMPOSTOR_SMALL;
	ImpostorView first, second, third;
	if (mixed) {
		first = ImpostorViewOf(corner, weights.x, sight);
		second = ImpostorViewOf(beside, weights.y, sight);
		third = ImpostorViewOf(corner + 1.0, weights.z, sight);
	} else {
		// Each takes one of the views by its place in the world, by their weights, so a
		// wood turns its crowns one at a time and not all together.
		float drawn = fract(dot(inCentre, vec3(0.7549, 0.4377, 0.5698)));
		first = ImpostorViewOf(
			drawn < weights.x ? corner : drawn < weights.x + weights.y ? beside : corner + 1.0, 1.0, sight
		);
		// Nobody reads them, but no value is left open.
		second = third = first;
	}

	// What each view has where the line passes the middle of the sphere. Looking
	// again from the point this finds changes nothing that can be seen at the size
	// of a tile.
	vec2 found = ImpostorReach(first, middle, margin, level);
	vec2 total = vec2(found.x, 1.0) * found.y * first.Weight;
	if (mixed) {
		found = ImpostorReach(second, middle, margin, level);
		total += vec2(found.x, 1.0) * found.y * second.Weight;
		found = ImpostorReach(third, middle, margin, level);
		total += vec2(found.x, 1.0) * found.y * third.Weight;
	}
	// The same places would be read again.
	if (total.y <= 0.0) discard;

	ImpostorHit hit;
	hit.Point = inPoint - sight * (total.x / total.y);
	vec2 at = ImpostorUv(first, hit.Point, margin), atSecond = at, atThird = at;
	vec4 colour = textureLod(impostorColour, at, level) * first.Weight;
	if (mixed) {
		atSecond = ImpostorUv(second, hit.Point, margin);
		atThird = ImpostorUv(third, hit.Point, margin);
		colour += textureLod(impostorColour, atSecond, level) * second.Weight;
		colour += textureLod(impostorColour, atThird, level) * third.Weight;
	}
#ifdef IMPOSTOR_WHOLE
	if (colour.a <= 0.0) discard;
#else
	if (ImpostorGap(colour.a, level)) discard;
#endif
	vec3 normal = textureLod(impostorSurface, at, level).xyz * first.Weight;
	vec4 traits = textureLod(impostorTraits, at, level) * first.Weight;
	if (mixed) {
		normal += textureLod(impostorSurface, atSecond, level).xyz * second.Weight;
		normal += textureLod(impostorSurface, atThird, level).xyz * third.Weight;
		traits += textureLod(impostorTraits, atSecond, level) * second.Weight;
		traits += textureLod(impostorTraits, atThird, level) * third.Weight;
	}
	normal -= 0.5 * colour.a;
	hit.Level = level;
	hit.Coverage = colour.a;
	hit.Colour = colour.rgb / colour.a * IMPOSTOR_GAIN;
	hit.Traits = clamp(traits / colour.a, 0.0, 1.0);
	// The mean of unit normals is short by as much as they differ.
	hit.Together = clamp(2.0 * length(normal) / colour.a, 0.0, 1.0);
	hit.Normal = ImpostorTurn(inTurn, normalize((normal + vec3(0.0, 1e-5, 0.0)) * inShrink));
	return hit;
}

// A colour, or with `marked` one that no scene has by itself, so a person can see
// which things are impostors and still tell them apart.
vec3 ImpostorSeen(vec3 colour, float marked) {
	return mix(colour, vec3(0.9, 0.02, 0.6) * (0.4 + dot(colour, vec3(0.3, 0.6, 0.1))), marked);
}

// Where a hit is in the world.
vec3 ImpostorWorld(ImpostorHit hit) {
	return inCentre + ImpostorTurn(inTurn, hit.Point * inHalf) + inLean;
}

// The depth of a point under a camera, never in front of the square.
float ImpostorDepth(mat4 viewProjection, vec3 world) {
	vec4 clip = viewProjection * vec4(world, 1.0);
#ifdef IMPOSTOR_SHADOW
	return max(clip.z / clip.w, gl_FragCoord.z);
#else
	return FartherOf(clip.z / clip.w, gl_FragCoord.z);
#endif
}
