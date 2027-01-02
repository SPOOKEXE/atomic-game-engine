// What one projected decal makes of one surface point: how much of it shows there,
// and the colour, normal, roughness, metalness and emission it brings.
//
// `decal.frag` writes the answer to the surface images. `decal-capture.frag` lights
// it, for pictures that have none. The includer defines DECAL_MAPS_BINDING, the
// first of five samplers, and DECAL_ROWS_BINDING.

#include "decal.glsl"

layout(set = 2, binding = DECAL_MAPS_BINDING) uniform sampler2D colourMap;
layout(set = 2, binding = DECAL_MAPS_BINDING + 1) uniform sampler2D normalMap;
layout(set = 2, binding = DECAL_MAPS_BINDING + 2) uniform sampler2D roughnessMap;
layout(set = 2, binding = DECAL_MAPS_BINDING + 3) uniform sampler2D metalnessMap;
layout(set = 2, binding = DECAL_MAPS_BINDING + 4) uniform sampler2D emissiveMap;

layout(set = 2, binding = DECAL_ROWS_BINDING, std430) readonly buffer Decals {
	DecalRow rows[];
} decals;

struct DecalPaint {
	vec3 Colour;
	float Opacity;
	vec3 Normal;
	float Roughness;
	float Metalness;
	vec3 Emission;
};

// Where a point relative to the eye is in the box, each axis -1 to 1.
vec3 DecalLocal(DecalRow row, vec3 point, vec3 eye) {
	vec3 inside = point - (row.Centre.xyz - eye);
	return vec3(
		dot(inside, row.AxisX.xyz) / row.AxisX.w,
		dot(inside, row.AxisY.xyz) / row.AxisY.w,
		dot(inside, row.AxisZ.xyz) / row.AxisZ.w
	);
}

bool DecalReaches(vec3 local) {
	vec3 away = abs(local);
	return max(away.x, max(away.y, away.z)) < 1.0;
}

// Whether the decal takes what a mark of `DecalReceiverPlan` stands for: a receiver
// class, and a high bit on ground that may be off its true place. There the point is
// moved along the box by as much as it may be off, towards the middle.
bool DecalTakes(DecalRow row, uint mark, inout vec3 local) {
	uint receiver = mark & 127u;
	if (mark > 127u) local.z = sign(local.z) * max(abs(local.z) - DecalSlack(row) / row.AxisZ.w, 0.0);
	return (row.Classes[receiver >> 5u] & (1u << (receiver & 31u))) != 0u;
}

// The point the ray from `origin` along `direction` sees on the plane through
// `point`. Edge-on, where the plane runs away, it stays within a few times the
// depth `point` has on its own ray.
vec3 OnPlane(vec3 origin, vec3 direction, vec3 point, vec3 normal, float depth) {
	float toward = dot(direction, normal);
	float at = abs(toward) > 1.0e-6 ? dot(point - origin, normal) / toward : depth;
	return origin + direction * clamp(at, depth * 0.5, depth * 2.0);
}

// One way to look at the maps: where they are read, how far that moves over a pixel,
// what their right is in the world, and how much this way counts.
struct DecalSide {
	vec2 At;
	vec2 StepX;
	vec2 StepY;
	vec3 Right;
	float Share;
};

// What the maps hold at a point, over the sides it is read from. An absent map reads
// as white and an absent normal map as flat.
struct DecalRead {
	vec4 Colour;
	vec3 Normal;
	float Roughness;
	float Metalness;
	vec3 Emission;
};

// The three sides of the box a tiled picture is read from, each by a surface that
// faces it, so that it is nowhere stretched. Metres from the middle of the box, so
// it moves with the box.
void DecalSides(DecalRow row, vec3 local, vec3 shape, vec3 stepX, vec3 stepY, out DecalSide sides[3]) {
	mat3 axes = mat3(row.AxisX.xyz, row.AxisY.xyz, row.AxisZ.xyz);
	vec3 at = local * vec3(row.AxisX.w, row.AxisY.w, row.AxisZ.w);
	vec3 moveX = stepX * axes, moveY = stepY * axes;
	vec3 facing = shape * axes;
	vec3 share = pow(abs(facing), vec3(6.0));
	share /= share.x + share.y + share.z;
	// Hardly seen and not worth its reads.
	share = max(share - 0.04, 0.0);
	share /= share.x + share.y + share.z;
	vec3 turn = vec3(facing.x < 0.0 ? 1.0 : -1.0, facing.y < 0.0 ? -1.0 : 1.0, -1.0);
	float each = 1.0 / DecalTile(row);
	// On the two upright sides the picture's up is the way the decal looks out.
	const mat3x2 PICKS[3] = mat3x2[3](
		mat3x2(vec2(0.0), vec2(1.0, 0.0), vec2(0.0, 1.0)),
		mat3x2(vec2(1.0, 0.0), vec2(0.0), vec2(0.0, 1.0)),
		mat3x2(vec2(1.0, 0.0), vec2(0.0, -1.0), vec2(0.0))
	);
	for (int side = 0; side < 3; ++side) {
		vec2 way = vec2(turn[side], 1.0) * each;
		sides[side].At = PICKS[side] * at * way;
		sides[side].StepX = PICKS[side] * moveX * way;
		sides[side].StepY = PICKS[side] * moveY * way;
		sides[side].Right = (side == 0 ? row.AxisY.xyz : row.AxisX.xyz) * turn[side];
		sides[side].Share = share[side];
	}
}

// Reads the maps from one side and adds them by its share.
void AddSide(DecalRow row, DecalSide side, vec3 normal, inout DecalRead read) {
	uint maps = row.Maps.x;
	if ((maps & DECAL_COLOUR_MAP) != 0u)
		read.Colour += textureGrad(colourMap, side.At, side.StepX, side.StepY) * side.Share;
	else
		read.Colour += vec4(side.Share);
	if ((maps & DECAL_NORMAL_MAP) != 0u) {
		vec3 mapped = textureGrad(normalMap, side.At, side.StepX, side.StepY).xyz * 2.0 - 1.0;
		// The picture's right and up, laid into the surface.
		vec3 right = side.Right - normal * dot(normal, side.Right);
		right = dot(right, right) > 1.0e-8 ? normalize(right) : side.Right;
		read.Normal += (right * mapped.x + cross(normal, right) * mapped.y + normal * mapped.z) * side.Share;
	} else
		read.Normal += normal * side.Share;
	read.Roughness += side.Share *
		((maps & DECAL_ROUGHNESS_MAP) != 0u ? textureGrad(roughnessMap, side.At, side.StepX, side.StepY).r : 1.0);
	read.Metalness += side.Share *
		((maps & DECAL_METALNESS_MAP) != 0u ? textureGrad(metalnessMap, side.At, side.StepX, side.StepY).r : 1.0);
	read.Emission += side.Share *
		((maps & DECAL_EMISSIVE_MAP) != 0u ? textureGrad(emissiveMap, side.At, side.StepX, side.StepY).rgb : vec3(1.0));
}

// How much shows where `left` of the decal is left and its picture's alpha is `alpha`.
// Mixed by height, that is all of what stands high enough and none of the rest.
//
// @param blurred How many texels one pixel covers. Where that is many, the alpha is a
//                mean of high and low, and only a fade is right.
float DecalShown(float left, float alpha, float mixed, float blurred) {
	float soft = clamp(0.05 + 0.012 * blurred, 0.06, 1.0);
	float ranked = clamp((alpha - (1.0 - left)) / soft, 0.0, 1.0);
	// The mean of what would be shown, as good as it is known.
	float faded = left * min(alpha * 2.0, 1.0);
	return mix(left * alpha, mix(ranked, faded, smoothstep(0.35, 1.0, soft)), mixed);
}

// Paints a point inside the box.
//
// @param surface      The surface's normal there.
// @param shape        The same without the relief of its material.
// @param stepX, stepY How far the surface moves over a pixel. From its own plane,
//                     because screen derivatives jump where two surfaces meet and
//                     would show a seam there.
// @return false when nothing of the decal shows.
bool PaintDecal(
	DecalRow row, vec3 local, vec3 surface, vec3 shape, vec3 stepX, vec3 stepY, out DecalPaint paint
) {
	vec3 away = abs(local);
	// `LookVector` points out of the surface the decal is meant for.
	vec3 outward = -row.AxisZ.xyz;
	// Where the two differ the decal is a cover of its own depth, and half fills the
	// relief it lies on.
	vec3 lying = normalize(surface + shape);
	float left = row.Centre.w * smoothstep(row.Fades.w, row.Fades.z, dot(lying, outward));
	left *= clamp((1.0 - away.z) / max(row.Fades.x, 1.0e-4), 0.0, 1.0);
	if (left <= 0.0) return false;

	vec2 localX = vec2(dot(stepX, row.AxisX.xyz) / row.AxisX.w, dot(stepX, row.AxisY.xyz) / row.AxisY.w);
	vec2 localY = vec2(dot(stepY, row.AxisX.xyz) / row.AxisX.w, dot(stepY, row.AxisY.xyz) / row.AxisY.w);

	// The outline fades over a pixel at least, so it has no stairs.
	if (row.Cell.w > 0.5) {
		float reach = length(local.xy);
		vec2 radial = reach > 1.0e-4 ? local.xy / reach : vec2(1.0, 0.0);
		float footprint = length(vec2(dot(localX, radial), dot(localY, radial)));
		left *= clamp((1.0 - reach) / max(row.Fades.y, footprint), 0.0, 1.0);
	} else {
		vec2 footprint = vec2(length(vec2(localX.x, localY.x)), length(vec2(localX.y, localY.y)));
		vec2 edge = clamp((1.0 - away.xy) / max(vec2(row.Fades.y), footprint), 0.0, 1.0);
		left *= edge.x * edge.y;
	}
	if (left <= 0.0) return false;

	vec3 normal = normalize(mix(lying, outward, row.Surface.w));
	DecalRead read = DecalRead(vec4(0.0), vec3(0.0), 0.0, 0.0, vec3(0.0));
	vec2 moved;
	if (DecalTile(row) > 0.0) {
		DecalSide sides[3];
		DecalSides(row, local, shape, stepX, stepY, sides);
		moved = vec2(0.0);
		for (int side = 0; side < 3; ++side) {
			if (sides[side].Share <= 0.0) continue;
			AddSide(row, sides[side], normal, read);
			moved += vec2(length(sides[side].StepX), length(sides[side].StepY)) * sides[side].Share;
		}
	} else {
		// The picture is read by someone looking along the box's +Z, whose right is -X.
		DecalSide whole;
		whole.At = (0.5 - 0.5 * local.xy) * row.Cell.x + row.Cell.yz;
		whole.StepX = -0.5 * localX * row.Cell.x;
		whole.StepY = -0.5 * localY * row.Cell.x;
		// Stay clear of the next frame of a sheet by half of what the filter reads.
		if (row.Cell.x < 1.0) {
			vec2 room = min(
				0.5 * (abs(whole.StepX) + abs(whole.StepY)) + 0.002 * row.Cell.x, vec2(0.5 * row.Cell.x)
			);
			whole.At = clamp(whole.At, row.Cell.yz + room, row.Cell.yz + row.Cell.x - room);
		}
		whole.Right = -row.AxisX.xyz;
		whole.Share = 1.0;
		AddSide(row, whole, normal, read);
		moved = vec2(length(whole.StepX), length(whole.StepY));
	}
	float texels = float(textureSize(colourMap, 0).x);
	float opacity = DecalShown(left, read.Colour.a, DecalHeightMix(row), max(moved.x, moved.y) * texels);
	if (opacity <= 0.0) return false;

	paint.Colour = row.Colour.rgb * read.Colour.rgb;
	paint.Opacity = opacity;
	paint.Normal = normalize(read.Normal);
	paint.Roughness = clamp(row.Surface.x * read.Roughness, 0.045, 1.0);
	paint.Metalness = clamp(row.Surface.y * read.Metalness, 0.0, 1.0);
	paint.Emission = row.Emission.rgb * read.Emission;
	return true;
}
