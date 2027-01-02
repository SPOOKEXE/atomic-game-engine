// The opacity of a `CloudCompute` drawn on the sky: a shell of noise around the
// viewer. The sky paints it and `environment-cloud-shadow.comp` casts it, so the
// two agree on what covers the sun.

uint Hash(uint value) {
	value ^= value >> 16;
	value *= 0x7feb352du;
	value ^= value >> 15;
	value *= 0x846ca68bu;
	return value ^ (value >> 16);
}

float Random(ivec3 cell, uint seed) {
	uint word = uint(cell.x) * 0x8da6b343u ^ uint(cell.y) * 0xd8163841u ^
		uint(cell.z) * 0xcb1ab31fu ^ seed;
	return float(Hash(word)) / 4294967295.0;
}

float Noise(vec3 position, uint seed) {
	ivec3 cell = ivec3(floor(position));
	vec3 local = fract(position);
	local = local * local * (3.0 - 2.0 * local);
	float z0 = mix(
		mix(Random(cell, seed), Random(cell + ivec3(1, 0, 0), seed), local.x),
		mix(Random(cell + ivec3(0, 1, 0), seed), Random(cell + ivec3(1, 1, 0), seed), local.x),
		local.y
	);
	float z1 = mix(
		mix(Random(cell + ivec3(0, 0, 1), seed), Random(cell + ivec3(1, 0, 1), seed), local.x),
		mix(Random(cell + ivec3(0, 1, 1), seed), Random(cell + ivec3(1, 1, 1), seed), local.x),
		local.y
	);
	return mix(z0, z1, local.z);
}

// `footprint` is how many cells of the first octave one texel of the picture spans. An octave
// whose cells are not a texel wide can only show as grain, a different value for each texel, so
// it fades to its mean as its cells shrink from two texels to one.
float Fbm(vec3 position, uint seed, float detail, float footprint) {
	float value = 0.0;
	float weight = 0.5;
	for (uint octave = 0u; octave < 5u; octave++) {
		float shown = clamp(1.0 / max(footprint, 1e-6) - 1.0, 0.0, 1.0);
		value += (shown > 0.0 ? mix(0.5, Noise(position, seed + octave * 977u), shown) : 0.5) * weight;
		position *= 2.03;
		footprint *= 2.03;
		weight *= mix(0.35, 0.58, detail);
	}
	return value;
}

// `DomeCloudAlpha`'s `texel` for the sky image of the standard pipelines, 1024 texels around.
const float DOME_SKY_TEXEL = 6.28318530717958647692 / 1024.0;

// The noise cells per unit of direction at `along` (0 to 1) through the shell.
// `shape` is the cell size, detail, height and thickness of `scene::CloudCompute`.
float DomeCloudRadius(vec4 shape, float along) {
	return (10.0 + (shape.z + along * shape.w) * 24.0) / max(shape.x, 0.001);
}

// The mean noise through the shell toward `direction`, or some value of `enough` or more where
// it reaches that. The other parameters are those of `DomeCloudAlpha`.
float DomeCloudNoise(
	vec3 direction, vec2 offset, vec4 shape, uint stepCount, uint seed, uint shader, float texel, float enough
) {
	float density = 0.0;
	uint steps = clamp(stepCount, 1u, 64u);
	for (uint stepIndex = 0u; stepIndex < 64u; stepIndex++) {
		if (stepIndex >= steps) break;
		if (density >= enough) break;
		float along = (float(stepIndex) + 0.5) / float(steps);
		float radius = DomeCloudRadius(shape, along);
		vec3 point = direction * radius + vec3(offset.x, 0.0, offset.y);
		if (shader == 1u) point.y *= 0.18;
		else if (shader == 3u) point = floor(point * 1.5) / 1.5;
		density += Fbm(point, seed, shape.y, radius * texel) / float(steps);
	}
	return density;
}

// Opacity of the cloud toward `direction`. `offset` slides the noise across X/Z
// in cells: the wind, and for a shadow the receiver. `look` is cover and density,
// `shader` the `CloudComputeShader`. `texel` is how wide a texel of the picture is on the unit
// sphere of directions.
float DomeCloudAlpha(
	vec3 direction, vec2 offset, vec4 shape, vec2 look, uint stepCount, uint seed, uint shader, float texel
) {
	if (direction.y <= -0.03) return 0.0;
	// Every step adds a non-negative share, and the coverage curve below
	// is flat past its upper edge, so once the sum reaches that edge the
	// remaining steps cannot change the result.
	float coverageEdge = 1.0 - look.x;
	float saturated = min(coverageEdge + 0.24, 1.0);
	float density = DomeCloudNoise(
		direction, offset, shape, stepCount, seed, shader, texel, saturated > coverageEdge ? saturated : 2.0
	);
	float alpha = smoothstep(coverageEdge, saturated, density) * look.y;
	alpha *= smoothstep(-0.03, 0.12, direction.y);
	if (shader == 2u) alpha = min(alpha * 1.45, 1.0);
	return alpha;
}
