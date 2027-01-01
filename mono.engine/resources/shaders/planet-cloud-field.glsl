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

// How much of its lumps noise has to be over for clouds to cover `share` of the sky.
float PlanetCloudOver(float share) {
	return 0.5 - 0.82 * sin(asin(clamp(2.0 * share - 1.0, -1.0, 1.0)) / 3.0);
}

// Millimetres an hour that fall through a place `height` metres over the zero height, under the clouds.
//
// It falls straight down out of what is thick a little over the base. `PlanetWeather::At` says the same for
// a server.
float PlanetCloudRain(vec3 at, float height, float wide) {
	vec3 up = UpBeside(PLACE_BODY.xyz, PLACE_BODY.w + PLACE_EYE.w, at);
	vec4 seen = textureLod(cloudCover, PlanetCloudWay(up), log2(max(wide / CLOUD_SHELL.Look.z, 1.0)));
	if (seen.a <= 0.0 || seen.r <= 0.0) return 0.0;
	at += up * (CLOUD_SHELL.Heights.x + CLOUD_SHELL.Heights.y - height);
	const vec2 MUCH = vec2(0.34, 0.48);
	vec2 shown = vec2(PlanetCloudShown(1.0 / (CLOUD_SHELL.Cells[0].w * 6.0), wide), PlanetCloudShown(1.0 / (CLOUD_SHELL.Cells[1].w * 8.0), wide));
	float sum = 0.5;
	if (shown.x > 0.0) sum += (PlanetCloudNoise(0, at).r - 0.5) * shown.x * MUCH.x;
	if (shown.y > 0.0) sum += (PlanetCloudNoise(1, at).r - 0.5) * shown.y * MUCH.y;
	vec2 parts = MUCH * MUCH * (1.0 - shown * shown);
	float blur = 0.41 * sqrt((parts.x + parts.y) / dot(MUCH, MUCH));
	float over = PlanetCloudOver(seen.r) + 0.25 * (1.0 - smoothstep(0.0, 0.03, seen.r));
	return CLOUD_SHELL.Rain.x * seen.a * seen.a * smoothstep(over + 0.03 - blur, over + 0.25 + blur, sum);
}

// How much a metre takes of the light at a place `height` metres over the zero height.
//
// @param clear Metres about the place without a thick cloud. Zero is in one or close by. The veils do not count.
float PlanetCloudDensity(vec3 at, float height, float wide, PlanetCloudCover cover, out float clear) {
	clear = 1e9;
	vec4 heights = CLOUD_SHELL.Heights;
	int preset = int(CLOUD_SHELL.Look.w);
	float taken = 0.0;

	// Veils of ice, long down the wind, and in no level sheet, which would be a plank from the side.
	const float DEEP = 0.06, SWAY = 0.2;
	float off = height / heights.w - 1.0;
	if (cover.Veil > 0.0 && abs(off) < DEEP + 0.5 * SWAY) {
		// Whole tiles more to a metre, so that they still fit: longer east and west, and then finer.
		const vec3 LONG = vec3(1.0, 4.0, 1.0);
		vec4 cell = CLOUD_SHELL.Cells[0];
		vec3 there = cell.xyz + PlanetCloudWay(at) * cell.w;
		vec2 shown = vec2(PlanetCloudShown(0.05 / cell.w, wide), PlanetCloudShown(0.0125 / cell.w, wide));
		float broad = PlanetCloudShown(0.17 / cell.w, wide);
		if (broad > 0.0) off -= (textureLod(cloudNoise, there, 0.0).b - 0.5) * SWAY * broad;
		float veil = max(1.0 - abs(off) / DEEP, 0.0);
		if (veil > 0.0) {
			float torn = 0.5;
			if (shown.x > 0.0) torn += (textureLod(cloudNoise, there * LONG, 0.0).b - 0.5) * 0.7 * shown.x;
			if (shown.y > 0.0) torn += (textureLod(cloudNoise, there * LONG * 5.0, 0.0).g - 0.5) * 0.25 * shown.y;
			float thin = 0.35 + 0.35 * (1.0 - shown.x);
			taken = veil * smoothstep(1.0 - cover.Veil - thin, 1.0 - cover.Veil + thin, torn) * min(cover.Veil * 4.0, 1.0) * 0.0007;
		}
	}

	float thick = heights.y * (1.0 + cover.Tall * cover.Tall * (heights.z / heights.y - heights.x / heights.y - 1.0));
	float along = (height - heights.x) / thick;
	if (cover.Share <= 0.0 || along <= 0.0 || along >= 1.0) return taken;
	vec3 lump = 1.0 / vec3(CLOUD_SHELL.Cells[0].w * 6.0, CLOUD_SHELL.Cells[1].w * 8.0, CLOUD_SHELL.Cells[2].w * 10.0);
	vec3 shown = vec3(PlanetCloudShown(lump.x, wide), PlanetCloudShown(lump.y, wide), PlanetCloudShown(lump.z, wide));
	vec4 groups = shown.x > 0.0 ? PlanetCloudNoise(0, at) : vec4(0.5);
	// The spread top of a storm hangs lower here and higher there, or it would be a plank from the side.
	along += (groups.b - 0.5) * shown.x * 0.36 * cover.Tall * smoothstep(0.45, 0.75, along);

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
	float wall = mix(round_, 0.84 + 0.24 * smoothstep(0.76, 0.92, along) - smoothstep(0.93, 1.0, along), cover.Tall);
	float share = cover.Share * smoothstep(0.0, 0.08, along) * wall;
	if (preset == 1) share = cover.Share * smoothstep(0.0, 0.15, along) * smoothstep(1.0, 0.75, along);
	if (share <= 0.0) return taken;
	clear = 0.0;

	// Groups of clouds, single clouds, and the lumps on them. Together they are over `over` in as much of the
	// sky as there is to cover, and what is too fine for the sample says how sure that is.
	const vec3 MUCH = vec3(0.34, 0.48, 0.18);
	float over = PlanetCloudOver(share);
	// The thickest lumps stand over it even where next to nothing is covered. Where the cover runs out they
	// have to be gone before it ends, or a cloud is cut off along a straight line of the cover's texels.
	over += 0.25 * (1.0 - smoothstep(0.0, 0.03, cover.Share));
	vec3 parts = MUCH * MUCH * (1.0 - shown * shown);
	float lost = sqrt((parts.x + parts.y + parts.z) / dot(MUCH, MUCH));
	float edge = max(0.41 * lost, 0.07);
	float sum = 0.5;
	sum += (groups.r - 0.5) * shown.x * MUCH.x;
	if (shown.y > 0.0) sum += (PlanetCloudNoise(1, at).r - 0.5) * shown.y * MUCH.y;
	// The finest only matter where there is a cloud, and not in its middle.
	float ragged = CLOUD_SHELL.Look.y * (preset == 1 ? 0.4 : 1.0), most = MUCH.z * (0.5 + ragged);
	if (sum + most <= over - edge) {
		// Noise climbs by some three times its range over a lump at the most. Lower down there may be more cloud.
		float slope = 3.0 * (MUCH.x * shown.x / lump.x + MUCH.y * shown.y / lump.y);
		clear = max(PlanetCloudOver(cover.Share * max(wall, 1.0)) - edge - sum - most, 0.0) / max(slope, 1e-9);
		return taken;
	}
	if (shown.z > 0.0 && sum - most < over + edge) {
		float fine = PlanetCloudNoise(2, at).g - 0.5;
		float near = PlanetCloudShown(1.0 / (CLOUD_SHELL.Cells[3].w * 10.0), wide);
		if (near > 0.0) fine += (PlanetCloudNoise(3, at).g - 0.5) * 0.35 * near;
		sum += fine * shown.z * MUCH.z * (0.6 + 0.8 * ragged);
	}
	float full = smoothstep(over - edge, over + edge, sum);
	// Where single clouds are lost, `full` is the share they cover: as much light comes through as
	// between them, and not what a thin fog of the same water would let through.
	float mean = -log(1.0 - 0.97 * full) * 1.6 / thick;
	return taken + mix(CLOUD_SHELL.Look.x * full, min(mean, CLOUD_SHELL.Look.x), lost);
}

#endif
