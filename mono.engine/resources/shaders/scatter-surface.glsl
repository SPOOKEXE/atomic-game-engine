// What a material scatters at this pixel. Include after `light-scatter.glsl` with
// `lighting.Scatter` and `inTexCoord` in place, and `scatterMap` for the engine's own.

SurfaceScatter MaterialScatter(float bleed, float sparkle) {
	vec2 grains = inTexCoord * lighting.Scatter.z;
	return ScatterGrain(grains, dFdx(grains), dFdy(grains), sparkle, bleed);
}

#ifndef AUTHORED_SURFACE
SurfaceScatter MaterialScatter(vec2 uv) {
	if (lighting.Scatter.x <= 0.0 && lighting.Scatter.y <= 0.0) return SCATTER_NONE;
	vec2 share = lighting.Scatter.w > 0.5 ? texture(scatterMap, uv).gr : vec2(1.0);
	return MaterialScatter(lighting.Scatter.x * share.x, lighting.Scatter.y * share.y);
}
#endif
