// How dense the clouds of a planet are at a place.
//
// `planet-cloud-cover.comp` paints where the weather is, some kilometres to a texel, and here noise
// that is fixed to the same frame breaks it up into clouds, down to some tens of metres. Noise too fine
// for `wide`, the metres one sample stands for, goes over into its mean with the same share of the sky
// covered. So a field of small clouds is as bright from space as it is from below.
//
// Include after `engine-place.glsl` and `planet-cloud-rows.glsl`. The caller defines CLOUD_SHELL, and binds
// `cloudCover` and `cloudNoise`. Places are metres from the eye.
#ifndef PLANET_CLOUD_FIELD_GLSL
#define PLANET_CLOUD_FIELD_GLSL

struct PlanetCloudCover {
	// The share of the sky that clouds cover, how tall they stand and how thick the veils over them are.
	float Share, Tall, Veil;
};

vec3 PlanetCloudWay(vec3 way) {
	return vec3(dot(CLOUD_SHELL.Turn[0].xyz, way), dot(CLOUD_SHELL.Turn[1].xyz, way), dot(CLOUD_SHELL.Turn[2].xyz, way));
}

PlanetCloudCover PlanetCloudCoverAt(vec3 at, float wide) {
	vec3 up = UpBeside(PLACE_BODY.xyz, PLACE_BODY.w + PLACE_EYE.w, at);
	vec3 seen = textureLod(cloudCover, PlanetCloudWay(up), log2(max(wide / CLOUD_SHELL.Look.z, 1.0))).rgb;
	return PlanetCloudCover(seen.r, seen.g, seen.b);
}

vec4 PlanetCloudNoise(int size, vec3 at) {
	vec4 cell = CLOUD_SHELL.Cells[size];
	return textureLod(cloudNoise, cell.xyz + PlanetCloudWay(at) * cell.w, 0.0);
}

// How much of noise whose lumps are `lump` metres wide a sample of `wide` metres can show.
float PlanetCloudShown(float lump, float wide) {
	return clamp(1.5 - 1.25 * wide / lump, 0.0, 1.0);
}

// How much a metre takes of the light at a place `height` metres over the zero height.
float PlanetCloudDensity(vec3 at, float height, float wide, PlanetCloudCover cover) {
	vec4 heights = CLOUD_SHELL.Heights;
	int preset = int(CLOUD_SHELL.Look.w);
	float taken = 0.0;

	// Veils of ice, long down the wind.
	float veil = 1.0 - abs(height - heights.w) / (0.07 * heights.w);
	if (veil > 0.0 && cover.Veil > 0.0) {
		float tile = 1.0 / CLOUD_SHELL.Cells[0].w;
		float shown = PlanetCloudShown(tile / 12.0, wide);
		float torn = shown > 0.0 ? mix(0.5, PlanetCloudNoise(0, at).g, shown) : 0.5;
		taken = veil * cover.Veil * smoothstep(0.2, 0.9, torn + 0.35 * cover.Veil) * 0.0011;
	}

	float thick = heights.y * (1.0 + cover.Tall * cover.Tall * (heights.z / heights.y - heights.x / heights.y - 1.0));
	float along = (height - heights.x) / thick;
	if (cover.Share <= 0.0 || along <= 0.0 || along >= 1.0) return taken;

	if (preset == 3) {
		// Blocks as wide as a third of a lump, which only show from near.
		float block = 1.0 / (CLOUD_SHELL.Cells[1].w * 24.0);
		if (wide < block) {
			vec3 cell = CLOUD_SHELL.Cells[1].xyz / CLOUD_SHELL.Cells[1].w;
			vec3 way = PlanetCloudWay(at);
			vec3 middle = (floor((way + cell) / block) + 0.5) * block - cell - way;
			at += middle.x * CLOUD_SHELL.Turn[0].xyz + middle.y * CLOUD_SHELL.Turn[1].xyz + middle.z * CLOUD_SHELL.Turn[2].xyz;
		}
	}

	// Flat below and round above. A tall one spreads out under the lid of the air.
	float round_ = 1.0 - along * along;
	float wall = mix(round_, 0.72 + 0.4 * smoothstep(0.7, 0.92, along) - smoothstep(0.93, 1.0, along), cover.Tall);
	float share = cover.Share * smoothstep(0.0, 0.08, along) * wall;
	if (preset == 1) share = cover.Share * smoothstep(0.0, 0.15, along) * smoothstep(1.0, 0.75, along);
	if (share <= 0.0) return taken;

	// Groups of clouds, single clouds, and the lumps on them.
	const vec3 MUCH = vec3(0.34, 0.5, 0.16);
	vec3 lump = 1.0 / vec3(CLOUD_SHELL.Cells[0].w * 6.0, CLOUD_SHELL.Cells[1].w * 8.0, CLOUD_SHELL.Cells[2].w * 6.0);
	vec3 shown = vec3(PlanetCloudShown(lump.x, wide), PlanetCloudShown(lump.y, wide), PlanetCloudShown(lump.z, wide));
	vec3 noise = vec3(0.5);
	if (shown.x > 0.0) noise.x = mix(0.5, PlanetCloudNoise(0, at).r, shown.x);
	if (shown.y > 0.0) noise.y = mix(0.5, PlanetCloudNoise(1, at).r, shown.y);
	float lost = 1.0 - dot(MUCH, shown);
	float edge = mix(0.22, 1.0, lost);
	float full = (dot(noise, MUCH) - (1.0 - share)) / edge + 0.5 * lost;
	// The finest only matter where there is a cloud, and not in its middle.
	if (full <= -0.4 || full + 0.4 * lost >= 1.6) return full <= 0.0 ? taken : taken + CLOUD_SHELL.Look.x;
	float ragged = CLOUD_SHELL.Look.y * (preset == 1 ? 0.4 : 1.0);
	if (shown.z > 0.0) {
		float fine = mix(0.5, PlanetCloudNoise(2, at).g, shown.z);
		float near = PlanetCloudShown(1.0 / (CLOUD_SHELL.Cells[3].w * 6.0), wide);
		if (near > 0.0) fine = mix(fine, PlanetCloudNoise(3, at).g, 0.35 * near);
		full += (fine - 0.5) * MUCH.z * (1.0 + 2.5 * ragged) / edge;
	}
	full = clamp(full, 0.0, 1.0);
	// Where single clouds are lost, `full` is the share they cover: as much light comes through as
	// between them, and not what a thin fog of the same water would let through.
	float mean = -log(1.0 - 0.97 * full) * 1.6 / thick;
	return taken + mix(CLOUD_SHELL.Look.x * full, min(mean, CLOUD_SHELL.Look.x), lost);
}

#endif
