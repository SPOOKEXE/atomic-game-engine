// Karis, "Physically based shading on mobile": the split-sum environment BRDF
// fitted analytically.
vec3 EnvironmentBrdf(vec3 reflectance, float roughness, float facing) {
	const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
	const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
	vec4 r = roughness * c0 + c1;
	float a004 = min(r.x * r.x, exp2(-9.28 * facing)) * r.x + r.y;
	vec2 scale = vec2(-1.04, 1.04) * a004 + r.zw;
	return reflectance * scale.x + scale.y;
}

// The same for a layer the paths lit, which fades out whole as its reflectance goes
// to nothing (`Surface::Grazing`).
vec3 LayerReflectance(vec3 reflectance, float roughness, float facing) {
	float most = max(reflectance.r, max(reflectance.g, reflectance.b));
	vec3 none = EnvironmentBrdf(vec3(0.0), roughness, facing);
	return max(EnvironmentBrdf(reflectance, roughness, facing) - none * (1.0 - clamp(50.0 * most, 0.0, 1.0)), vec3(0.0));
}
