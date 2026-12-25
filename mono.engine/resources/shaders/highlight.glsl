// What a rough shiny surface sends to the eye of the light from one place, for every
// picture that is rasterised. The rays' own is in `path-scatter.glsl`.

#ifndef HIGHLIGHT_GLSL
#define HIGHLIGHT_GLSL

float DistributionGGX(vec3 normal, vec3 halfway, float roughness) {
	float alpha = roughness * roughness;
	float alphaSquared = alpha * alpha;
	float normalHalf = max(dot(normal, halfway), 0.0);
	float denominator = normalHalf * normalHalf * (alphaSquared - 1.0) + 1.0;
	return alphaSquared / max(3.14159265 * denominator * denominator, 1e-5);
}

float GeometrySchlickGGX(float cosine, float roughness) {
	float radius = roughness + 1.0;
	float factor = radius * radius * 0.125;
	return cosine / max(cosine * (1.0 - factor) + factor, 1e-5);
}

// White at a slant, but for what reflects next to nothing head on: that has no edge either,
// as rays have it (`Surface::Grazing`).
vec3 FresnelSchlick(float cosine, vec3 base) {
	float grazing = clamp(50.0 * max(base.r, max(base.g, base.b)), 0.0, 1.0);
	return base + (max(vec3(grazing), base) - base) * pow(clamp(1.0 - cosine, 0.0, 1.0), 5.0);
}

// The sun's highlight before Fresnel. `sun` is what a white matte surface facing it sends
// back, which holds the pi such a surface divides by, so that cancels the lobe's own. The
// cosine is in it: nothing is left where the light only grazes.
//
// The sun is a disc and not a point: 0.53 degrees across, as ray lighting has it. Averaged over
// it the middle of the lobe is the same lobe with the square of the disc's radius added, the
// half of it as the half vector turns half as far. So a mirror shows a sun of that size and
// no point that flickers.
vec3 SunHighlight(vec3 normal, vec3 view, vec3 toLight, float roughness, vec3 sun) {
	const float SUN_SPREAD = 5.35e-6;
	float facing = max(dot(normal, view), 0.0), lambert = max(dot(normal, toLight), 0.0);
	float alpha = roughness * roughness, squared = alpha * alpha;
	// Smith's masking of both directions at once, over the lobe's 4 * facing * lambert.
	float visible = 0.5 / max(
		lambert * sqrt(squared + (1.0 - squared) * facing * facing) +
			facing * sqrt(squared + (1.0 - squared) * lambert * lambert),
		1e-5
	);
	float wide = squared + SUN_SPREAD, peak = max(dot(normal, normalize(view + toLight)), 0.0);
	float spread = peak * peak * (wide - 1.0) + 1.0;
	// An image of halves holds no more, and what is over turns into an endless light.
	return min(sun * (lambert * visible * wide / (spread * spread)), vec3(65000.0));
}

// What a crown or a meadow mirrors of a light, before Fresnel and as a share of the light. Its
// leaves point every way, while the normal here is mostly that of the whole crown, one smooth
// ball. A lobe round that is the glare of a ball, many times what the leaves send.
//
// Flat leaves that point evenly every way send a quarter, however rough they are: each square
// metre of leaf spreads what falls on half of it over the whole sphere, and shows half of
// itself to the eye. Nothing comes from a side of the crown that is turned away: the light
// falls on the outer faces there, and the eye looks through gaps at the inner ones.
//
// Nor does a leaf shine whose lit face is turned from the eye. The light comes through it
// there and has its colour, which a white shine would drown when the sun is low before the eye.
//
// @param facing The cosine between the crown's normal and the way to the eye, with its sign.
// @param lit    The one between that normal and the way to the light, with its sign.
float LeavesMirror(float facing, float lit) {
	// Leaves lean from their crown's normal, so that has no sharp edge. How soft it is, two
	// tenths to both sides, is a choice: the light of a whole crown hardly changes with it.
	return 0.25 * clamp(2.5 * facing + 0.5, 0.0, 1.0) * clamp(2.5 * lit, 0.0, 1.0);
}

// Fresnel for leaves in the sun. What is rough hides its own slopes at a slant, so the white
// edge fades with it and a leaf with a roughness of one has none: a low sun before the eye
// meets every leaf at a slant, and an edge as of glass would turn a green wood grey.
vec3 LeavesFresnel(float cosine, vec3 base, float roughness) {
	return min(FresnelSchlick(cosine, base), base + vec3((1.0 - roughness) * pow(clamp(1.0 - cosine, 0.0, 1.0), 5.0)));
}

// How many of the leaves the eye sees that the light reaches, in a thick layer of them. For a
// light whose shade in the crown is not known: one that has it must not take this as well.
float LeavesLit(float facing, float lambert) {
	return lambert > 0.0 ? lambert / (lambert + max(facing, 0.0)) : 0.0;
}

// What a surface sends to the eye of one lamp's light: matte, and off its shiny layer.
struct LampLight {
	vec3 Matte;
	vec3 Shine;
};

// The one answer for a PointLight or SpotLight in every rasterised picture, so a pass that
// takes a lamp away again takes away what was added. It is `EvaluateLobes` of
// `path-scatter.glsl` times the pi that `arriving` holds, as in `SunHighlight`.
//
// A lamp is a ball of `radius`, and its spread is found as the sun's is. The half vector turns
// half as far as the light in the plane of eye and light, and further out of it at a slant,
// hence the division. So the lobe widens and keeps its light, and a mirror shows the lamp no
// brighter than the ball itself is: `arriving * away^2 / radius^2`. Where the lobe is wider
// than the lamp nothing changes. Rays take a lamp for a point still.
//
// `arriving` is the lamp's colour after distance and cone, `away` how far off its middle is in
// metres, `radius` its own size in them and `base` the reflectance head on. Nothing is worked
// out where no light arrives.
//
// `leaves` is one for a thin leaf, whose neighbours point other ways than its normal says.
//
// The tests compile this file as C++ over GLM too, see `render/tests/LampSize.cpp`.
LampLight LightFromLamp(
	vec3 normal, vec3 view, vec3 toLight, float away, float radius, vec3 arriving, vec3 albedo, vec3 base,
	float roughness, float metalness, float leaves
) {
	LampLight light = LampLight(vec3(0.0), vec3(0.0));
	float lambert = dot(normal, toLight);
	if (lambert <= 0.0 || max(arriving.r, max(arriving.g, arriving.b)) <= 0.0) return light;
	vec3 halfway = normalize(view + toLight);
	float slant = max(dot(halfway, view), 0.0);
	vec3 fresnel = FresnelSchlick(slant, base);
	light.Matte = albedo * (1.0 - fresnel) * (1.0 - metalness) * lambert * arriving;
	float facing = max(dot(normal, view), 0.0), peak = max(dot(normal, halfway), 0.0);
	float alpha = roughness * roughness, size = radius / max(max(away, radius), 1e-4);
	float wide = min(alpha * alpha + 0.25 * size * size / max(slant, 0.01), 1.0);
	float visible = 0.5 / max(
		lambert * sqrt(wide + (1.0 - wide) * facing * facing) +
			facing * sqrt(wide + (1.0 - wide) * lambert * lambert),
		1e-5
	);
	float spread = peak * peak * (wide - 1.0) + 1.0;
	float mirrored = mix(
		lambert * visible * wide / (spread * spread), LeavesMirror(dot(normal, view), 1.0) * LeavesLit(facing, lambert), leaves
	);
	light.Shine = min(fresnel * arriving * mirrored, vec3(65000.0));
	return light;
}

#endif
