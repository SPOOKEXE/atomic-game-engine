--!strict
-- What the rock of the waterfall wears: a picture of broken ledges, dark and shining where water runs or splashes, with
-- moss on what looks up. Its tufts, clover, rosettes, small blossoms and grass are the stack in `scatter`. Until the
-- engine has found where they stand the moss is fur in thin layers. The meshes carry how wet a place is in their UVs, as
-- U + 16 * 0 to 15 (`source/fall/make.py`).
return [==[
#include "engine/shell"
#include "engine/scatter"
#pragma shells 28 coat
#pragma points metre world // the engine finds the plants ahead
#pragma parameter float coat = 0.095  // metres from the rock to the highest flower
#pragma parameter float metre = 1
#pragma parameter float world = 1      // the plants lie over the world, so the parts of the wall join
#pragma parameter float cushion = 0.4 // the share of that which is moss
#pragma parameter float moss = 0.5
#pragma parameter float soak = 0      // how wet it is all over, besides what the mesh says
#pragma parameter float slime = 0     // how much of it slime covers, as on what lies in deep water: it is as dark as the depth
#pragma texture scatter
#pragma texture pictures

void Vertex(inout VertexInput v) {
	float stir = 0.6 + 0.5 * sin(v.Time * 1.9 + dot(v.Position, vec3(1.1, 0.7, 1.4)));
	vec3 skin = v.Position, normal = v.Normal;
	GrowShell(v, coat, v.Wind * 0.03 * stir);
	v.Attribute[0].xyz = skin;
	v.Attribute[1].xyz = normal;
}

// How much moss there is, 0 none to 1. It sits on every ledge, hangs over its rim and likes spray, but not the
// water itself.
float Mossed(float damp, float broad, float mid, float height, float up) {
	float likes = 0.30 * smoothstep(0.05, 0.45, damp) - 0.5 * smoothstep(0.86, 1.0, damp);
	float grown = moss + likes + up * 0.85 - 0.92 + (mid - 0.5) * 0.8 + (broad - 0.5) * 1.9 + (0.5 - height) * 0.4;
	return smoothstep(0.0, 0.2, grown);
}

vec3 MossColour(vec3 at, float height) {
	float tuft = LookNoise(at * 46.0) * 0.4 + LookNoise(at * 17.0) * 0.3 + LookNoise(at * 170.0) * 0.3;
	vec3 leaf = mix(vec3(0.014, 0.025, 0.006), vec3(0.052, 0.088, 0.018), smoothstep(0.2, 0.8, tuft) * (0.5 + 0.5 * height));
	return mix(leaf, leaf * vec3(1.35, 1.12, 0.8), smoothstep(0.55, 0.85, LookNoise(at * 1.7 + 3.0)));
}

void Grown(Scattered found, vec3 out_, Shell k, inout SurfaceOutput o) {
	o.Albedo = found.Colour * mix(0.5, 1.0, found.Open);
	o.Roughness = mix(0.85, 0.4, found.Shine);
	o.Specular = mix(0.15, 0.6, found.Shine);
	o.Metalness = 0.0;
	o.Occlusion = 0.35 + 0.65 * found.Open;
	o.Normal = normalize(out_ + ShellToWorld(k, found.Away));
	o.Alpha = 1.0;
}

// One plant that was found ahead. Of the rock under it only the place and the slope are known here, so it stands
// where there is moss even with no water near.
void Plant(SurfaceInput i, Shell k, inout SurfaceOutput o) {
	vec3 out_ = normalize(i.Normal), at = i.WorldPosition - out_ * k.S * k.Height;
	Scattered found = ReadScatterPoint(scatter, pictures, k, i.Attributes[2], i.Attributes[3]);
	float green = Mossed(0.1, LookNoise(at * vec3(0.45, 0.8, 0.45) + 7.0), LookNoise(at * vec3(2.3, 2.9, 2.3) + 31.0), 0.4, out_.y);
	if (!found.Hit || green * smoothstep(0.35, 0.7, out_.y) < 0.45) discard;
	Grown(found, out_, k, o);
}

// What stands on the rock at the height of this layer.
void Coat(SurfaceInput i, Shell k, inout SurfaceOutput o) {
	vec3 out_ = normalize(i.Normal), at = i.WorldPosition - out_ * k.S * k.Height;
	float damp = clamp(max(floor(i.UV.x / 16.0) / 15.0, soak), 0.0, 1.0);
	float height = texture(packedPbrMap, i.UV).b;
	float green = Mossed(damp, LookNoise(at * vec3(0.45, 0.8, 0.45) + 7.0), LookNoise(at * vec3(2.3, 2.9, 2.3) + 31.0), height, out_.y);
	if (green <= 0.02) discard;
	// Cushions, thin at the rim of the moss and thick in its middle.
	float swells = 0.35 + 0.65 * LookNoise(at * 5.0 + 11.0);
	float deep = cushion * green * swells;
	// Until the plants are found each layer looks for them itself.
	if (scatterBound() && !ScatterPointed() && green * smoothstep(0.35, 0.7, out_.y) > 0.45) {
		Scattered found = ReadScatter(scatter, pictures, picturesBound(), k, metre, 0.0, out_.y, false);
		if (found.Hit) {
			Grown(found, out_, k, o);
			return;
		}
	}
	if (k.S > deep) discard;
	ShellCoat fur = EvenCoat(210.0);
	fur.Tufts = 34.0;
	fur.Clump = 0.65;
	fur.Uneven = 0.6;
	fur.Stray = 0.5;
	fur.Fill = 0.25;
	fur.Length = clamp(deep, 0.02, 1.0);
	fur.Tip = vec3(1.9, 1.75, 1.5);
	fur.Root = vec3(0.7);
	ShellStrand blade = ReadStrand(k, fur);
	if (!blade.Solid) discard;
	o.Albedo = MossColour(at, height) * StrandColour(fur, blade, ShellSeen(k));
	o.Roughness = 0.92;
	o.Specular = 0.2;
	o.Metalness = 0.0;
	o.Occlusion = 0.4 + 0.6 * blade.Open;
	o.Normal = normalize(out_ + ShellToWorld(k, blade.Away) * 0.7);
	o.Alpha = 1.0;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Shell k = ReadShell(i);
	if (surfacePoint) {
		Plant(i, k, o);
		return;
	}
	if (k.S > 1e-4) {
		Coat(i, k, o);
		return;
	}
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
	// What looks up is bleached by rain and sun, what hangs over stays dark: so each block shows its faces.
	stone *= mix(0.62, 1.75, smoothstep(-0.25, 0.75, i.Normal.y));
	// Lichen in pale rounds with broken rims, where it is dry.
	float crust = LookNoise(at * 5.5 + 70.0) * 0.46 + LookNoise(at * 17.0 + 20.0) * 0.32 + LookNoise(at * 61.0) * 0.22;
	float lichen = smoothstep(0.555, 0.67, crust + 0.30 * (broad - 0.55) + 0.10 * (height - 0.5) + 0.05 * min(i.Normal.y, 0.0));
	stone = mix(stone, mix(vec3(0.20, 0.215, 0.18), vec3(0.25, 0.225, 0.14), smoothstep(0.6, 0.8, LookNoise(at * 1.3 + 90.0))) * (0.7 + 0.5 * height), 0.42 * lichen);

	// Water fills the pores of rock: it goes dark and its colour deepens, and a film over it shines.
	float wet = smoothstep(0.05, 0.5, damp + (mid - 0.5) * 0.5 + (0.5 - height) * 0.25);
	vec3 soaked = stone * mix(vec3(0.36), vec3(0.30, 0.33, 0.28), broad);
	// Slime where it never dries.
	float slimy = max(wet * smoothstep(0.45, 0.8, LookNoise(at * vec3(1.6, 0.5, 1.6) + 50.0)) * 0.55, slime * 0.92);
	soaked = mix(soaked, vec3(0.020, 0.030, 0.012) * (1.0 - 0.6 * slime), slimy);
	vec3 albedo = mix(stone, soaked, wet);
	float rough = mix(clamp(packed_.r, 0.6, 1.0), 0.36 + 0.24 * mid, wet);
	mapped.xy = mix(mapped.xy, vec2(0.5), 0.35 * wet);
	vec3 normal = ApplyNormalMap(i.Normal, i.UV, mapped);

	float green = Mossed(damp, broad, mid, height, i.Normal.y * 0.7 + normal.y * 0.3);
	if (green > 0.0) {
		// Near by it is the dark ground between the tufts, which stand as plants of their own. Further off, where they are
		// too small to be drawn, it is their colour.
		float tufts = 1.0 - smoothstep(0.003, 0.009, k.Pixel);
		albedo = mix(albedo, MossColour(at, height) * mix(1.0, 0.5, tufts * smoothstep(0.45, 0.8, green)), green * 0.95);
		normal = normalize(mix(normal, normalize(i.Normal + (LookHash3(floor(at * 90.0)) - 0.5) * 0.6), green * 0.6));
		rough = mix(rough, 0.92, green);
	}
	o.Albedo = albedo;
	o.Normal = normal;
	o.Roughness = clamp(rough, 0.05, 1.0);
	o.Metalness = 0.0;
	o.Occlusion = packed_.g;
	// Slime under water has no gloss: the sun would glitter on it down there.
	o.Specular *= 1.0 - slime;
	o.Roughness = mix(o.Roughness, 1.0, slime);
	o.Height = height;
	o.Alpha = 1.0;
}
]==]
