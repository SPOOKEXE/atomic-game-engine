// Leaves, bark and petals grown by VegetationService, moved by the wind.
// Attribute 0 is linear colour and how much sky reaches the vertex. Attribute 1 is
// sway and flutter in metres, the branch's phase, and the tissue: 0 to 0.9 is bark
// and how banded it is, less is a stem without bands, 1 is leaf, 2 is petal. The
// part's colour is half the leaf tint, so a plant can be brighter than its species.
#include "engine/look"
#pragma parameter float wind = 1 // 0 is still, 1 a breeze
#pragma parameter vec2 heading = 0.8, 0.6 // where it blows, on X and Z
#pragma parameter float gust = 24 // metres between gusts
#pragma parameter float translucency = 0.45

void Vertex(inout VertexInput v) {
	vec4 sway = v.Attribute[1];
	float along = dot(v.Position.xz, heading);
	float across = dot(v.Position.xz, vec2(-heading.y, heading.x));
	// Gusts travel down the wind; the slower swing under them never repeats in step.
	float front = 6.2832 * (along / gust - v.Time * 0.28) + across * 0.07;
	float gusting = 0.55 + 0.45 * sin(front) * (0.7 + 0.3 * sin(front * 0.37 + across * 0.11));
	float swing = sin(v.Time * 1.9 + sway.z * 6.2832 + along * 0.35);
	vec2 bend = heading * sway.x * (gusting * 0.8 + swing * 0.28);
	bend += vec2(-heading.y, heading.x) * sway.x * 0.22 * sin(v.Time * 1.3 + sway.z * 9.0 + across * 0.3);
	vec3 shake = sin(v.Time * vec3(5.1, 6.7, 5.9) + sway.z * 40.0 + v.Position.zxy * 3.1);
	vec3 moved = vec3(bend.x, 0.0, bend.y) + shake * sway.y * (0.35 + gusting);
	// Bending is not stretching: what goes sideways comes down a little.
	moved.y -= dot(bend, bend) * 0.35 / max(sway.x, 0.05);
	v.Position += moved * wind;
}

// Sun through a leaf from behind. It is given off rather than lit, so the renderer
// still lights the rest with everything it has.
vec3 Through(vec3 albedo, vec3 normal, float open) {
	vec3 sun = -normalize(lighting.Direction.xyz);
	float behind = clamp(0.3 - 0.7 * dot(normal, sun), 0.0, 1.0);
	return albedo * vec3(1.25, 1.15, 0.45) * lighting.Direct.rgb * ShadowFactor(normal, sun) * behind * open * 0.3183;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 colour = i.Attributes[0];
	float tissue = i.Attributes[1].w;
	o.Albedo = colour.rgb;
	o.Occlusion = colour.a;
	o.Alpha = 1.0;
	if (tissue > 0.95) {
		bool leaf = tissue < 1.5;
		if (leaf) o.Albedo *= i.Tint.rgb * 2.0;
		o.Roughness = leaf ? 0.62 : 0.8;
		o.Specular = 0.3;
		// Deep in the crown little light comes through.
		o.Emissive = Through(o.Albedo, i.Normal, translucency * mix(0.25, 1.0, colour.a));
		return;
	}
	// Bark: ridges up the stem, or bands around it for birches.
	float ridges = LookNoise(vec3(i.MeshUV * vec2(26.0, 5.0), 0.0)) * 0.65 + LookNoise(vec3(i.MeshUV * vec2(57.0, 13.0), 3.0)) * 0.35;
	float bands = smoothstep(0.6, 0.72, LookNoise(vec3(i.MeshUV * vec2(3.0, 9.0), 7.0)));
	o.Albedo *= mix(mix(0.62, 1.25, ridges), mix(1.1, 0.16, bands), max(tissue, 0.0) / 0.9);
	o.Roughness = 0.92;
	o.Specular = 0.2;
}
