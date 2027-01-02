// How a surface scatters light (R08): diffuse under a GGX layer, with the
// rasteriser's inputs and its Fresnel. For the path tracers, and for the pass that
// puts the sun back on what `path-trace` lit.

const float PI = 3.14159265358979;

float Luminance(vec3 colour) {
	return dot(colour, vec3(0.2126, 0.7152, 0.0722));
}

struct Surface {
	vec3 Position;
	vec3 Facing; // the flat normal on the side the ray came from
	vec3 Normal; // the shading normal, on the same side
	vec3 Albedo;
	vec3 Base; // reflectance head on
	float Grazing;
	float Alpha; // GGX width
	float Metal;
	vec3 Emission;
	float Opacity;
	float Passing; // the share of what is not reflected that goes straight on
	uint Flags;
	float Index; // of refraction
	float Thickness; // metres of it that give light its colour, for RAY_SOLID
	float MirrorShare;
	float Away; // how far the ray that found it had come
#ifdef RAY_PLANTS
	float Through; // light a leaf scatters out of its far side, for each part off this one
#endif
};

void Basis(vec3 n, out vec3 t, out vec3 b) {
	float side = n.z >= 0.0 ? 1.0 : -1.0;
	float a = -1.0 / (side + n.z), c = n.x * n.y * a;
	t = vec3(1.0 + side * n.x * n.x * a, side * c, -side * n.x);
	b = vec3(c, side + n.y * n.y * a, -n.y);
}

vec3 Fresnel(Surface surface, float cosine) {
	float rest = 1.0 - clamp(cosine, 0.0, 1.0);
	float fifth = rest * rest * rest * rest * rest;
	return surface.Base + (max(vec3(surface.Grazing), surface.Base) - surface.Base) * fifth;
}

float GgxDistribution(float nh, float alpha) {
	float d = nh * nh * (alpha * alpha - 1.0) + 1.0;
	return alpha * alpha / (PI * d * d);
}
// Smith's masking of one direction, as `2 / (1 + sqrt(...))`.
float GgxMasking(float cosine, float alpha) {
	float a2 = alpha * alpha, c2 = cosine * cosine;
	return 2.0 * cosine / (cosine + sqrt(a2 + (1.0 - a2) * c2));
}

// How often the specular layer is the one sampled.
float SpecularChance(Surface surface, float nv) {
	float specular = Luminance(Fresnel(surface, nv));
	float diffuse = Luminance(surface.Albedo) * (1.0 - surface.Metal);
	if (diffuse <= 0.0) return 1.0;
	if (specular <= 0.0) return 0.0;
	return clamp(specular / (specular + diffuse), 0.1, 0.9);
}

// What leaves towards `view` of light from `light`, cosine included, by layer,
// and the density with which each layer alone would have chosen `light`.
struct Lobes {
	vec3 Diffuse;
	vec3 Specular;
	float DiffuseDensity;
	float SpecularDensity;
};

Lobes EvaluateLobes(Surface surface, vec3 view, vec3 light) {
	Lobes lobes = Lobes(vec3(0.0), vec3(0.0), 0.0, 0.0);
	float nl = dot(surface.Normal, light), nv = dot(surface.Normal, view);
#ifdef RAY_PLANTS
	float behind = surface.Through / (1.0 + surface.Through);
	if (behind > 0.0 && nl < 0.0 && nv > 0.0 && dot(surface.Facing, light) < 0.0) {
		lobes.Diffuse = (1.0 - Fresnel(surface, nv)) * surface.Albedo * surface.Through * -nl / PI;
		lobes.DiffuseDensity = behind * -nl / PI;
		return lobes;
	}
#endif
	if (nl <= 0.0 || nv <= 0.0 || dot(surface.Facing, light) <= 0.0) return lobes;
	vec3 h = normalize(view + light);
	float nh = max(dot(surface.Normal, h), 0.0), vh = max(dot(view, h), 0.0);
	vec3 fresnel = Fresnel(surface, vh);
	float distribution = GgxDistribution(nh, surface.Alpha);
	float a2 = surface.Alpha * surface.Alpha;
	float correlated = 2.0 * nl * nv /
		(nl * sqrt(a2 + (1.0 - a2) * nv * nv) + nv * sqrt(a2 + (1.0 - a2) * nl * nl));
	lobes.Specular = fresnel * distribution * correlated / (4.0 * nv);
	lobes.Diffuse = (1.0 - fresnel) * (1.0 - surface.Metal) * surface.Albedo * nl / PI;
	lobes.SpecularDensity = GgxMasking(nv, surface.Alpha) * distribution / (4.0 * nv);
	lobes.DiffuseDensity = nl / PI;
#ifdef RAY_PLANTS
	lobes.DiffuseDensity *= 1.0 - behind;
#endif
	return lobes;
}

// Both layers together, and the density with which `Scatter` would have chosen
// `light`.
float ScatterDensity(Surface surface, vec3 view, Lobes lobes) {
	float chance = SpecularChance(surface, dot(surface.Normal, view));
	return chance * lobes.SpecularDensity + (1.0 - chance) * lobes.DiffuseDensity;
}
vec3 Evaluate(Surface surface, vec3 view, vec3 light, out float density) {
	Lobes lobes = EvaluateLobes(surface, view, light);
	density = ScatterDensity(surface, view, lobes);
	return lobes.Specular + lobes.Diffuse;
}

// The part of light an even border between two clear things reflects, by how much slower
// light is past it than before it. One where none of it gets through.
float DielectricFresnel(float cosine, float slower) {
	float sine2 = (1.0 - cosine * cosine) / (slower * slower);
	if (sine2 >= 1.0) return 1.0;
	float past = sqrt(1.0 - sine2);
	float across = (cosine - slower * past) / (cosine + slower * past);
	float along = (slower * cosine - past) / (slower * cosine + past);
	return 0.5 * (across * across + along * along);
}

// One of the normals of a rough surface that are visible from `view` (Heitz, "Sampling
// the GGX Distribution of Visible Normals").
vec3 VisibleNormal(Surface surface, vec3 view, vec2 point) {
	vec3 tangent, bitangent;
	Basis(surface.Normal, tangent, bitangent);
	float phi = 2.0 * PI * point.x;
	vec3 local = vec3(dot(view, tangent), dot(view, bitangent), dot(view, surface.Normal));
	vec3 stretched = normalize(vec3(local.xy * surface.Alpha, local.z));
	float across = dot(stretched.xy, stretched.xy);
	vec3 first = across > 0.0 ? vec3(-stretched.y, stretched.x, 0.0) * inversesqrt(across) : vec3(1.0, 0.0, 0.0);
	vec3 second = cross(stretched, first);
	float radius = sqrt(point.y);
	float x = radius * cos(phi), y = radius * sin(phi), s = 0.5 * (1.0 + stretched.z);
	y = mix(sqrt(max(0.0, 1.0 - x * x)), y, s);
	vec3 visible = x * first + y * second + sqrt(max(0.0, 1.0 - x * x - y * y)) * stretched;
	vec3 h = normalize(vec3(visible.xy * surface.Alpha, max(visible.z, 0.0)));
	return tangent * h.x + bitangent * h.y + surface.Normal * h.z;
}

// A direction off the diffuse layer or off the specular one.
vec3 ScatterLobe(Surface surface, vec3 view, bool specular, vec2 point) {
	if (specular) return normalize(reflect(-view, VisibleNormal(surface, view, point)));
	vec3 tangent, bitangent;
	Basis(surface.Normal, tangent, bitangent);
	float phi = 2.0 * PI * point.x, radius = sqrt(point.y);
	return normalize(tangent * cos(phi) * radius + bitangent * sin(phi) * radius + surface.Normal * sqrt(max(0.0, 1.0 - point.y)));
}

// A direction to carry on in.
vec3 Scatter(Surface surface, vec3 view, float lobe, vec2 point) {
#ifdef RAY_PLANTS
	float behind = surface.Through / (1.0 + surface.Through);
	if (behind > 0.0 && lobe >= SpecularChance(surface, dot(surface.Normal, view))) {
		// One number says which side of the leaf, and then how far round.
		bool passes = point.x < behind;
		point.x = passes ? point.x / behind : (point.x - behind) / (1.0 - behind);
		vec3 direction = ScatterLobe(surface, view, false, point);
		return passes ? -direction : direction;
	}
#endif
	return ScatterLobe(surface, view, lobe < SpecularChance(surface, dot(surface.Normal, view)), point);
}

// The surface the rasteriser drew, white: its own colour is put back later, so no
// filter blurs a texture. `Base` and `Alpha` are the real ones.
Surface DrawnSurface(vec3 position, vec3 normal, vec3 view, vec3 albedo, vec4 material) {
	Surface surface;
	surface.Normal = normal;
	float seen = dot(normal, view);
	if (seen < 1e-3) surface.Normal = normalize(normal + view * (1e-3 - seen));
	surface.Facing = surface.Normal;
	surface.Position = position;
	surface.Albedo = vec3(1.0);
	surface.Metal = 0.0;
	surface.Base = mix(vec3(0.04), albedo, clamp(material.g, 0.0, 1.0)) * material.a;
	surface.Grazing = clamp(50.0 * max(surface.Base.r, max(surface.Base.g, surface.Base.b)), 0.0, 1.0);
	float roughness = clamp(material.r, 0.045, 1.0);
	surface.Alpha = roughness * roughness;
	surface.Emission = vec3(0.0);
	surface.Opacity = 1.0;
	surface.Passing = 0.0;
	surface.Flags = 0u;
	surface.Index = 1.5;
	surface.Thickness = 0.0;
	surface.MirrorShare = 0.0;
	surface.Away = 0.0;
#ifdef RAY_PLANTS
	surface.Through = 0.0;
#endif
	return surface;
}
