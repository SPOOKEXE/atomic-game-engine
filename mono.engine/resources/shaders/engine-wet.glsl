// engine/wet: water on a surface, after Lagarde's "physically based wet
// surfaces" (water drop 3b). Needs engine/rain, which the assembler adds.
//
// A part with a `SurfaceWetness` has a state image over its UVs: R the film,
// G the soaked water, B the drop density and A the seconds since water last
// arrived. Without one, the rain exposure and this world's rain history stand
// in. `scene::ApplyWetness` and `scene::WetnessFluidAt` are the CPU twins of `ApplyWetness`
// and `SurfaceFluidAt`.

layout(set = 2, binding = 13) uniform sampler2DArray surfaceWetnessImage;

const float WET_FILM_THRESHOLD = 0.6;

// Whether this draw's part has a `SurfaceWetness` state image.
bool SurfaceWetnessBound() {
	return lighting.Wetness.z > 0.5;
}

// The part's `SurfaceWetness.Porosity`; negative derives it from roughness.
float WetnessPorosity() {
	return SurfaceWetnessBound() ? lighting.Wetness.x : -1.0;
}

// The part's `SurfaceWetness.Bead`, 0.5 without one.
float WetnessBead() {
	return SurfaceWetnessBound() ? lighting.Wetness.y : 0.5;
}

// A mesh UV, UDIM tile included, in the state image.
vec2 WetnessUv(vec2 meshUv) {
	return vec2(meshUv.x / max(lighting.Wetness.w, 1.0), meshUv.y);
}

// Film, soak, drop density and dry clock where this pixel is.
vec4 SurfaceWetnessAt(SurfaceInput i) {
	if (SurfaceWetnessBound()) return texture(surfaceWetnessImage, vec3(WetnessUv(i.MeshUV), 0.0));
	float exposure = RainExposure(i.WorldPosition, i.Normal);
	float visible = RainVisibility(i.WorldPosition + i.Normal * 0.03);
	return vec4(RainFilm() * exposure, RainFlood() * visible, clamp(exposure * RainRate(), 0.0, 1.0), 0.0);
}

// The fluid on the part where it last arrived `clock` seconds ago: rgb what shows through a
// full film of it, a how smooth that is. White and 1, which is water, without a
// `SurfaceWetness`.
vec4 SurfaceFluidAt(float clock) {
	float ages = lighting.Wetness.z - 1.0;
	return ages > 0.0 ? mix(lighting.FreshFluid, lighting.AgedFluid, clamp(clock / ages, 0.0, 1.0)) : lighting.FreshFluid;
}

float PorosityFromRoughness(float roughness) {
	return clamp((roughness - 0.1) / 0.7, 0.0, 1.0);
}

// Darkens porous dielectrics as water fills them and raises their gloss
// toward water's; metal and a porosity 0 surface keep their colour, and keep
// their gloss until a film forms. Past `WET_FILM_THRESHOLD` the film is a
// smooth coat with the geometric normal. Soaked water makes a sheer surface
// more see-through. A negative `porosity` derives it from roughness. `fluid` is
// what `SurfaceFluidAt` answers.
void ApplyWetness(inout SurfaceOutput o, float wet, float soaked, float porosity, vec4 fluid) {
	wet = clamp(wet, 0.0, 1.0);
	soaked = clamp(soaked, 0.0, 1.0);
	porosity = porosity < 0.0 ? PorosityFromRoughness(o.Roughness) : clamp(porosity, 0.0, 1.0);
	float factor = mix(1.0, 0.2, porosity * (1.0 - clamp(o.Metalness, 0.0, 1.0)));
	float covered = max(wet, soaked), smooth_ = clamp(fluid.a, 0.0, 1.0);
	o.Albedo *= mix(1.0, factor, covered);
	o.Albedo *= mix(vec3(1.0), fluid.rgb, covered);
	float gloss = mix(1.0, 1.0 - o.Roughness, mix(1.0, factor, 0.5 * wet * smooth_));
	o.Roughness = 1.0 - gloss;
	float film = smoothstep(WET_FILM_THRESHOLD, 1.0, wet);
	o.Roughness = mix(o.Roughness, 0.05 + 0.85 * (1.0 - smooth_), film);
	o.Normal = normalize(mix(o.Normal, normalize(inNormal), film));
	o.Alpha *= 1.0 - 0.5 * soaked * (1.0 - clamp(o.Alpha, 0.0, 1.0));
}

// The same with water.
void ApplyWetness(inout SurfaceOutput o, float wet, float soaked, float porosity) {
	ApplyWetness(o, wet, soaked, porosity, vec4(1.0));
}

// Lagarde's standing water from a flood level, a height (1 high) and a puddle
// mask (0 floods first). `scene::PuddleWater` is the CPU twin.
float PuddleWater(float flood, float height, float puddleMask) {
	return max(min(flood, 1.0 - height), clamp((flood - puddleMask) / 0.4, 0.0, 1.0));
}

// Water standing over a level face: a flat, rippled mirror with water's F0 of
// 0.02 where `water` passes half, fading in over the shore.
void ApplyStandingWater(inout SurfaceOutput o, SurfaceInput i, float water) {
	float level = smoothstep(0.75, 0.95, PlaceFacing(i.Normal, i.WorldPosition));
	float pool = smoothstep(0.45, 0.6, water) * level;
	if (pool <= 0.0) return;
	float rain = RainVisibility(i.WorldPosition + i.Normal * 0.03);
	vec3 surface = mix(vec3(0.0, 1.0, 0.0), RainRippleNormal(i.WorldPosition, i.Time), rain);
	if (PlaceIsRound()) surface = FromLevel(surface, PlaceUp(i.WorldPosition));
	o.Albedo *= mix(1.0, 0.5, pool);
	o.Normal = normalize(mix(o.Normal, surface, pool));
	o.Roughness = mix(o.Roughness, 0.02, pool);
	o.Metalness = mix(o.Metalness, 0.0, pool);
	o.Specular = mix(o.Specular, 0.5, pool);
}
