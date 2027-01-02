// What baked `ReflectionProbe`s keep of the things round a place. See ReflectionBoxes.hpp, and
// `render/raytrace/ReflectionPicture.hpp` for how a picture is laid out.
//
// Before this, define REFLECTION_VALUES, the set and binding of the block. A pass that reads the pictures
// defines REFLECTION_SET and REFLECTION_IMAGES as well, the set and binding of the first of them.

const int REFLECTION_BOXES = 4;

struct ReflectionBox {
	// Rows that take a place in the world to metres from the box's middle along its sides.
	vec4 Across, Up, Along;
	// xyz half of each side, w the metres over which it fades in at the sides.
	vec4 Half;
	// xyz where the picture was taken from, along the sides, w how strong its light is.
	vec4 From;
	// xy one texel of the picture, z the ways along its sharp square, w its last copy.
	vec4 Picture;
};

layout(REFLECTION_VALUES, std140) uniform ReflectionValues {
	ReflectionBox Boxes[REFLECTION_BOXES];
	// x how many there are, y the roughness past which nothing reflects.
	vec4 Count;
} reflections;

// How much a surface of that roughness reflects of what is round it.
float ReflectionWeight(float roughness) {
	return 1.0 - smoothstep(reflections.Count.y * 0.5, reflections.Count.y, roughness);
}

// A place in one box, in metres from its middle along its sides.
vec3 ReflectionPlace(int index, vec3 world) {
	ReflectionBox box = reflections.Boxes[index];
	return vec3(dot(box.Across, vec4(world, 1.0)), dot(box.Up, vec4(world, 1.0)), dot(box.Along, vec4(world, 1.0)));
}

// How much one box counts at a place in it, and nought outside.
float ReflectionShare(int index, vec3 at) {
	vec4 most = reflections.Boxes[index].Half;
	vec3 inside = most.xyz - abs(at);
	float least = min(inside.x, min(inside.y, inside.z));
	return least <= 0.0 ? 0.0 : most.w > 0.0 ? min(least / most.w, 1.0) : 1.0;
}

// The place boxes are asked about for a surface: off it, so that a wall in the side of a box is in it and
// its other face is not.
vec3 ReflectionAsked(vec3 world, vec3 normal) {
	return world + normal * 0.1;
}

// How much all boxes have to say at a place.
float ReflectionsKnown(vec3 world) {
	float open = 1.0;
	for (int index = 0; index < int(reflections.Count.x); index++)
		open *= 1.0 - ReflectionShare(index, ReflectionPlace(index, world));
	return 1.0 - open;
}

#ifdef REFLECTION_IMAGES
#include "probe-square.glsl"

layout(set = REFLECTION_SET, binding = REFLECTION_IMAGES) uniform sampler2D reflections0;
layout(set = REFLECTION_SET, binding = REFLECTION_IMAGES + 1) uniform sampler2D reflections1;
layout(set = REFLECTION_SET, binding = REFLECTION_IMAGES + 2) uniform sampler2D reflections2;
layout(set = REFLECTION_SET, binding = REFLECTION_IMAGES + 3) uniform sampler2D reflections3;

vec4 ReflectionTexel(int box, vec2 uv) {
	if (box == 0) return textureLod(reflections0, uv, 0.0);
	if (box == 1) return textureLod(reflections1, uv, 0.0);
	if (box == 2) return textureLod(reflections2, uv, 0.0);
	return textureLod(reflections3, uv, 0.0);
}

// One copy of a picture. The sharp one is at the left, the rest are in a column beside it.
vec4 ReflectionCopy(int box, vec2 square, float copy) {
	vec4 picture = reflections.Boxes[box].Picture;
	float side = picture.z * exp2(-copy);
	vec2 corner = copy < 0.5 ? vec2(0.0) : vec2(picture.z + 2.0, picture.z - 2.0 * side + 2.0 * (copy - 1.0));
	return ReflectionTexel(box, (corner + 1.0 + square * side) * picture.xy);
}

// What lies in a direction of the world from where a picture was taken, as a surface of that roughness
// shows it. In w how much of it is anything but sky; the light has that share in it.
vec4 ReflectionRead(int box, vec3 direction, float roughness) {
	vec2 square = ProbeSquare(direction);
	float copy = clamp(roughness, 0.0, 1.0) * reflections.Boxes[box].Picture.w;
	float below = floor(copy);
	vec4 kept = ReflectionCopy(box, square, below);
	if (copy > below) kept = mix(kept, ReflectionCopy(box, square, below + 1.0), copy - below);
	return vec4(kept.rgb * reflections.Boxes[box].From.w, kept.a);
}

// What a ray from a place meets by the boxes that place is in, the first of them first, with `sky`
// where a picture has none. In w how much the boxes have to say; the light has that share in it.
//
// The ray is followed to the side of the box, and the picture asked for the way there from where it was
// taken: Lagarde and Zanuttini, "Local Image-based Lighting With Parallax-corrected Cubemaps",
// SIGGRAPH 2012 Talks.
vec4 ReflectionsRound(vec3 world, vec3 ray, float roughness, vec3 sky) {
	vec4 found = vec4(0.0);
	for (int index = 0; index < int(reflections.Count.x) && found.a < 0.999; index++) {
		ReflectionBox box = reflections.Boxes[index];
		vec3 at = ReflectionPlace(index, world);
		float share = ReflectionShare(index, at);
		if (share <= 0.0) continue;
		mat3 sides = mat3(box.Across.xyz, box.Up.xyz, box.Along.xyz); // its transpose turns the world into the box
		vec3 way = ray * sides;
		vec3 reach = (box.Half.xyz - at * sign(way)) / max(abs(way), vec3(1e-6));
		vec3 met = at + way * min(reach.x, min(reach.y, reach.z)) - box.From.xyz;
		vec4 kept = ReflectionRead(index, sides * met, roughness);
		found += vec4(kept.rgb + (1.0 - kept.a) * sky, 1.0) * share * (1.0 - found.a);
	}
	return found;
}
#endif
