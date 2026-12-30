--!strict
-- What the rock of the waterfall wears: a picture of broken ledges, dark and shining where water runs or splashes, with
-- moss on what looks up. The meshes carry how wet a place is in their UVs, as U + 16 * 0 to 15 (`source/fall/make.py`).
return [==[
#include "engine/look"
#pragma parameter float moss = 0.5
#pragma parameter float soak = 0      // how wet it is all over, besides what the mesh says

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float damp = clamp(max(floor(i.UV.x / 16.0) / 15.0, soak), 0.0, 1.0);
	vec3 at = i.WorldPosition;
	float broad = LookNoise(at * vec3(0.45, 0.8, 0.45) + 7.0);
	float mid = LookNoise(at * vec3(2.3, 2.9, 2.3) + 31.0);
	// Two sizes of the same picture, so that no eye finds where it repeats.
	vec2 far = i.UV * 0.37 + 0.21;
	vec4 packed_ = texture(packedPbrMap, i.UV);
	vec3 picture = mix(texture(colourMap, i.UV).rgb, texture(colourMap, far).rgb, 0.45);
	vec3 mapped = texture(normalMap, i.UV).xyz;
	float height = packed_.b;

	// Grey-brown stone with paler, rustier beds.
	float bed = LookNoise(vec3(at.x * 0.12, at.y * 1.9 + broad * 1.3, at.z * 0.12) + 3.0);
	vec3 stone = picture * mix(vec3(0.20, 0.205, 0.215), vec3(0.40, 0.33, 0.265), smoothstep(0.5, 0.9, bed)) * (0.6 + 0.8 * broad);
	float grey = dot(stone, vec3(0.3, 0.5, 0.2));
	stone = mix(vec3(grey), stone, 0.85);

	// Water fills the pores of rock: it goes dark and its colour deepens, and a film over it shines.
	float wet = smoothstep(0.05, 0.5, damp + (mid - 0.5) * 0.5 + (0.5 - height) * 0.25);
	vec3 soaked = stone * mix(vec3(0.36), vec3(0.30, 0.33, 0.28), broad);
	// Slime where it never dries.
	float slime = wet * smoothstep(0.45, 0.8, LookNoise(at * vec3(1.6, 0.5, 1.6) + 50.0));
	soaked = mix(soaked, vec3(0.020, 0.030, 0.012), 0.55 * slime);
	vec3 albedo = mix(stone, soaked, wet);
	float rough = mix(clamp(packed_.r, 0.6, 1.0), 0.24 + 0.22 * mid, wet);
	mapped.xy = mix(mapped.xy, vec2(0.5), 0.35 * wet);
	vec3 normal = ApplyNormalMap(i.Normal, i.UV, mapped);

	// Moss sits on every ledge, hangs over its rim and likes spray, but not the water itself.
	float up = i.Normal.y * 0.7 + normal.y * 0.3;
	float likes = 0.30 * smoothstep(0.05, 0.45, damp) - 0.5 * smoothstep(0.86, 1.0, damp);
	float grown = moss + likes + up * 0.85 - 0.92 + (mid - 0.5) * 0.7 + (broad - 0.5) * 0.9 + (0.5 - height) * 0.4;
	float green = smoothstep(0.0, 0.2, grown);
	if (green > 0.0) {
		float tuft = LookNoise(at * 46.0) * 0.6 + LookNoise(at * 17.0) * 0.4;
		vec3 leaf = mix(vec3(0.014, 0.025, 0.006), vec3(0.052, 0.088, 0.018), smoothstep(0.2, 0.8, tuft) * (0.5 + 0.5 * height));
		leaf = mix(leaf, leaf * vec3(1.35, 1.12, 0.8), smoothstep(0.55, 0.85, LookNoise(at * 1.7 + 3.0)));
		albedo = mix(albedo, leaf, green * 0.95);
		normal = normalize(mix(normal, normalize(i.Normal + (LookHash3(floor(at * 90.0)) - 0.5) * 0.6), green * 0.6));
		rough = mix(rough, 0.92, green);
	}
	o.Albedo = albedo;
	o.Normal = normal;
	o.Roughness = clamp(rough, 0.05, 1.0);
	o.Metalness = 0.0;
	o.Occlusion = packed_.g;
	o.Height = height;
	o.Alpha = 1.0;
}
]==]
