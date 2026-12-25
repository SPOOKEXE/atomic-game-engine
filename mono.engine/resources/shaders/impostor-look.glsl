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

#ifndef IMPOSTOR_SAMPLERS
#define IMPOSTOR_SAMPLERS
layout(set = 2, binding = 0) uniform sampler2D impostorColour;
layout(set = 2, binding = 1) uniform sampler2D impostorSurface;
layout(set = 2, binding = 2) uniform sampler2D impostorTraits;
#endif

// Between the eye and the square there is nothing, so a surface is only ever farther.
#ifdef IMPOSTOR_SHADOW
layout(depth_greater) out float gl_FragDepth;
#else
layout(depth_less) out float gl_FragDepth;
#endif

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

// Discards a pixel with nothing there.
ImpostorHit LookIntoImpostor() {
	vec3 sight = inEye.w > 0.5 ? normalize(inEye.xyz - inPoint) : inEye.xyz;
	// A line that misses the sphere meets nothing: a fifth of the square.
	vec3 aside = inPoint - sight * dot(inPoint, sight);
	if (dot(aside, aside) > 1.0) discard;
	vec2 place = ImpostorTile(inEye.xyz);
	vec2 corner = min(floor(place), vec2(IMPOSTOR_VIEWS - 2.0));
	vec2 part = place - corner;
	bool wide = part.x > part.y;
	vec2 tiles[3] = vec2[3](corner, corner + (wide ? vec2(1.0, 0.0) : vec2(0.0, 1.0)), corner + 1.0);
	float weights[3] = float[3](1.0 - max(part.x, part.y), abs(part.x - part.y), min(part.x, part.y));
	ImpostorView near[3];
	for (int at = 0; at < 3; at++) {
		near[at].Tile = tiles[at];
		near[at].Weight = weights[at];
		near[at].Direction = ImpostorDirection(tiles[at]);
		ImpostorBasis(near[at].Direction, near[at].Right, near[at].Up);
		near[at].Facing = max(dot(sight, near[at].Direction), 0.2);
	}
	// One level for every read, from how large a texel is on the screen. The
	// reads jump between tiles, where a derivative would mean nothing. It is one
	// finer than that, because three mixed views are already softer than one.
	float texel = length(fwidth(inPoint)) * 0.7071 * 0.5 * IMPOSTOR_TILE;
	float level = clamp(log2(max(texel, 1e-4)) - 1.0, 0.0, 4.0);
	float margin = 0.5 * exp2(ceil(level)) / IMPOSTOR_TILE;
	int first = 0, views = 3;
	if (level >= IMPOSTOR_SMALL) {
		// Each takes one of the views by its place in the world, by their weights, so a
		// wood turns its crowns one at a time and not all together.
		float drawn = fract(dot(inCentre, vec3(0.7549, 0.4377, 0.5698)));
		first = drawn < near[0].Weight ? 0 : drawn < near[0].Weight + near[1].Weight ? 1 : 2;
		near[first].Weight = 1.0;
		views = first + 1;
	}

	// What each view has where the line passes the middle of the sphere. Looking
	// again from the point this finds changes nothing that can be seen at the size
	// of a tile.
	float along = dot(inPoint, sight);
	vec2 total = vec2(0.0);
	for (int at = first; at < views; at++) {
		vec2 found = ImpostorReach(near[at], inPoint - sight * along, margin, level);
		total += vec2(found.x, 1.0) * found.y * near[at].Weight;
	}
	if (total.y > 0.0) along = total.x / total.y;

	ImpostorHit hit;
	hit.Point = inPoint - sight * along;
	vec4 colour = vec4(0.0), traits = vec4(0.0);
	vec3 normal = vec3(0.0);
	for (int at = first; at < views; at++) {
		vec2 uv = ImpostorUv(near[at], hit.Point, margin);
		vec4 read = textureLod(impostorColour, uv, level);
		colour += read * near[at].Weight;
		normal += (textureLod(impostorSurface, uv, level).xyz - 0.5 * read.a) * near[at].Weight;
		traits += textureLod(impostorTraits, uv, level) * near[at].Weight;
	}
	if (colour.a < IMPOSTOR_EDGE) discard;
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
