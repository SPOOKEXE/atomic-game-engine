// What water mirrors of the picture it is drawn into, for the view's own surface and for the
// flat water in a doorway's picture, so the two show the same.
//
// The including shader has `sceneImage`, a copy of the picture without this water, and declares
//   float SceneDepthAt(vec2 uv)              the axial depth there, the far one over the sky
//   float GroundDepthAt(vec2 uv)             the same without any water
//   solids                                   what `water-solids.comp` counted, or nought in `Ready`
//   bool MirrorsSkyOnly()                    whether there is no picture to look in
// `view.Row` has `ViewProjection`, `CameraDepth` and `Screen` of that picture.

// Steps a mirrored ray takes over the picture, each so many times the last.
const int REFLECTED_STEPS = 20;
const float REFLECTED_GROWTH = 1.4;
// So many steps go this times the first, times one less than their number's power of the growth.
const float REFLECTED_START = 1.0 / (REFLECTED_GROWTH - 1.0);
// How far all of them go, in lengths of the first.
const float REFLECTED_REACH = 2089.2;
// How steeply a mirrored ray climbs at least over the picture. One that hardly climbs would meet
// the next wave, and that one mirrors what stands over it.
const float REFLECTED_RISE = 0.06;

// The way out of the water that mirrors: up, but for the faces of a box and painted water.
vec3 mirrorsUp = vec3(0.0, 1.0, 0.0);

// Whether the picture shows nothing but sky between two places.
bool OpenBetween(vec2 one, vec2 other) {
	if (solids.Ready == 0u) return false;
	vec2 tiles = vec2(SOLID_TILES);
	uvec2 low = uvec2(min(min(one, other) * tiles, tiles - 1.0));
	uvec2 high = uvec2(min(max(one, other) * tiles, tiles - 1.0)) + 1u;
	return solids.Counts[high.y * SOLID_ROW + high.x] + solids.Counts[low.y * SOLID_ROW + low.x] ==
		solids.Counts[low.y * SOLID_ROW + high.x] + solids.Counts[high.y * SOLID_ROW + low.x];
}

// The nearest place that the picture holds.
vec2 Within(vec2 uv) {
	return clamp(uv, view.Row.Mirrored.xy, view.Row.Mirrored.zw);
}

float AxialDepth(vec3 world) {
	return dot(view.Row.CameraDepth, vec4(world, 1.0));
}

// A place along a ray over the picture, its uv in xy and its AxialDepth in z.
//
// @param start Clip x, y, w and the axial depth where the ray begins.
// @param along What a metre of the ray adds to them.
vec3 OverPicture(vec4 start, vec4 along, float travelled) {
	vec4 at = start + along * travelled;
	vec2 ndc = at.xy / max(at.z, 1e-6);
	return vec3(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5, at.w);
}

// What a ray leaving the water meets on screen, over the sky it meets otherwise.
// How sure it is runs smoothly to nothing wherever the picture has no answer, so
// two pixels side by side never switch between the two. Past what it may have missed the
// ray goes on: behind a thin stem stands the bank, and the sky in its place would show
// as bright grain. One that never comes out again meets no sky, and shows what it went behind,
// if that is no nearer than the water. Returns the sky's share of the light and adds the picture's to
// `seen`, with how much of it there is. `shade` is how much of the sun is hidden there.
//
// Over its upper edge and its sides the picture is taken to go on as it ends there, for a pond in a
// wood mirrors crowns that the eye does not see, and no open sky. The surer the nearer to the edge.
vec3 ReflectedAlong(vec3 from, vec3 ray, float distance, vec3 toSun, float shade, inout vec4 seen) {
	// A wave's back turns the ray down into the next wave, which mirrors much the
	// same sky, and the same bank before it.
	float climbs = dot(ray, mirrorsUp);
	vec3 lifted = normalize(ray + mirrorsUp * (max(abs(climbs), 0.004) - climbs));
	vec3 sky = mirrorsUp.y > 0.5 ? SkyMirrored(lifted, toSun, shade) : SkyAlong(lifted);
	// What the picture does not hold of a river's banks is trees as well as sky.
	if (int(body.Row.Extent.w) == WATER_RIVER) sky *= waterSky;
	if (MirrorsSkyOnly()) return sky;
#ifdef WATER_ROUND
	// Far round a ball what stands behind the water has sunk under its level, and is not in it.
	float held = 1.0 - waterBall;
	if (held <= 0.0) return sky;
#endif
	lifted = normalize(ray + mirrorsUp * (max(abs(climbs), REFLECTED_RISE) - climbs));
	float reach = 0.15 + distance * 0.01;
	vec4 start = vec4((view.Row.ViewProjection * vec4(from, 1.0)).xyw, AxialDepth(from));
	vec4 along = vec4((view.Row.ViewProjection * vec4(lifted, 0.0)).xyw, dot(view.Row.CameraDepth.xyz, lifted));
	// The share of the ray that has met nothing yet, and of what it met but shows as sky.
	float left = 1.0, open = 0.0;
	// The end of the last step, and how far behind a solid it was, at most 0 where it was not.
	float before = 0.0, behind = 0.0;
	vec2 last = OverPicture(start, along, 0.0).xy;
	// Where it leaves off: its last step, or where it comes to the eye.
	float whole = reach * REFLECTED_REACH;
	if (along.w < 0.0) whole = min(whole, max(start.w - view.Row.Screen.w, 0.0) / -along.w);
	if (along.z < 0.0) whole = min(whole, max(start.z - 1e-4, 0.0) / -along.z);
	vec2 end = Within(OverPicture(start, along, whole).xy);
	// Where it last went behind something, and whether that may stand for what is there.
	vec2 into = vec2(0.0);
	float hidden = 0.0;
#ifdef WATER_ROUND
	// Over a sea most steps pass nothing at all. The first that may is found by halving.
	int first = 0;
	vec2 begins = Within(last);
	if (!OpenBetween(begins, end) && OpenBetween(begins, begins))
		for (int most = REFLECTED_STEPS; first < most;) {
			int middle = (first + most + 1) / 2;
			float travelled = reach * REFLECTED_START * (pow(REFLECTED_GROWTH, float(middle)) - 1.0);
			if (travelled < whole && OpenBetween(begins, Within(OverPicture(start, along, travelled).xy))) {
				first = middle;
				before = travelled;
			} else {
				most = middle - 1;
			}
		}
	reach *= pow(REFLECTED_GROWTH, float(first));
	last = OverPicture(start, along, before).xy;
#else
	const int first = 0;
#endif
	for (int index = first; index < REFLECTED_STEPS; index++) {
		// In the open with nothing ahead, it meets the sky.
		if (behind <= 0.0 && OpenBetween(Within(last), end)) {
			hidden = 0.0;
			break;
		}
		float travelled = before + reach;
		vec3 at = OverPicture(start, along, travelled);
		if (at.z <= view.Row.Screen.w || abs(at.x - 0.5) > 1.0 || at.y > 1.0) break;
		float solid = SceneDepthAt(Within(at.xy));
		// A long last step can pass the far plane, which is still open sky.
		float beyond = solid < view.Row.Screen.z * 0.99 ? at.z - solid : 0.0;
		if (beyond > 0.0) {
			float far = before, deep = behind;
			vec2 uv = last;
			// Halve the last step to find where it went behind, if it did not begin there.
			if (behind <= 0.0) {
				float near = before;
				far = travelled;
				for (int turn = 0; turn < 5; turn++) {
					float middle = (near + far) * 0.5;
					vec3 place = OverPicture(start, along, middle);
					if (SceneDepthAt(Within(place.xy)) < place.z) far = middle;
					else near = middle;
				}
				vec3 place = OverPicture(start, along, far);
				uv = place.xy;
				deep = place.z - SceneDepthAt(Within(uv));
				into = Within(uv);
				hidden = smoothstep(0.7, 0.9, (place.z - deep) / start.w);
			}
			// Further behind than a step is the gap under something, not a face.
			float gap = deep / (reach * 0.5 + 0.3);
			if (gap < 1.0) {
				float aside = smoothstep(0.0, 0.5, abs(uv.x - 0.5) - 0.5), over = smoothstep(0.0, 1.0, -uv.y);
				float sure = smoothstep(0.0, 0.12, 1.0 - uv.y) * (1.0 - 0.7 * over) * (1.0 - aside);
#ifdef WATER_ROUND
				sure *= held;
#endif
				// A solid under the surface is seen through it, not in it.
				float met = left * (1.0 - smoothstep(0.5, 1.0, gap)) * smoothstep(-0.05, 0.05, dot(lifted, mirrorsUp) * far);
				seen += vec4(textureLod(sceneImage, Within(uv), 0.0).rgb, 1.0) * met * sure;
				open += met * (1.0 - sure);
				left -= met;
				if (left < 0.02) break;
			}
		} else {
			hidden = 0.0;
		}
		before = travelled;
		behind = beyond;
		last = at.xy;
		reach *= REFLECTED_GROWTH;
	}
#ifdef WATER_ROUND
	hidden *= held;
#endif
	seen += vec4(textureLod(sceneImage, into, 0.0).rgb, 1.0) * left * hidden;
	return sky * (open + left * (1.0 - hidden));
}

#ifdef WATER_ROUND_RIVER
// The share of the water's light that `Reflected` gives.
float mirrorShare = 1.0;
#endif

// What the slopes inside one pixel mirror between them. `spread` is how far those
// slopes stray, as a standard deviation: a pixel far off holds whole ripples, and
// they draw a reflection out up and down.
vec3 Reflected(vec3 from, vec3 mirror, float distance, float spread, vec3 toSun, float shade, out vec4 seen) {
	vec3 total = vec3(0.0);
	seen = vec4(0.0);
#ifdef WATER_ROUND_RIVER
	// Seen from above it mirrors little, and one ray does.
	float second = 0.5 * smoothstep(0.05, 0.1, mirrorShare);
	// The lower one stops at the horizon: turned back up from under it, it would pass over the bank that far water mirrors.
	float apart = 3.2 * second * spread, lower = min(apart, max(dot(mirror, mirrorsUp), 0.0));
	for (int index = 0; index < (second > 0.0 ? 2 : 1); index++) {
		vec3 ray = normalize(mirror + mirrorsUp * (index == 0 ? -lower : apart));
		vec4 met = vec4(0.0);
		float weight = index == 0 ? 1.0 - second : second;
		total += ReflectedAlong(from, ray, distance, toSun, shade, met) * weight;
		seen += met * weight;
	}
	return total;
#else
#ifdef WATER_ROUND
	// A sea fills more of the picture than a pond, and its waves blur what it mirrors.
	const int RAYS = 2;
#else
	const int RAYS = 4;
#endif
	for (int index = 0; index < RAYS; index++) {
		// The middles of equal shares of the slopes. A slope turns a ray twice as far.
#ifdef WATER_ROUND
		float share = index == 0 ? -0.8 : 0.8;
#else
		float share = index == 0 ? -1.15 : index == 1 ? -0.32 : index == 2 ? 0.32 : 1.15;
#endif
		vec3 ray = normalize(mirror + mirrorsUp * (share * spread * 2.0));
		total += ReflectedAlong(from, ray, distance, toSun, shade, seen);
	}
	seen *= 1.0 / float(RAYS);
	return total * (1.0 / float(RAYS));
#endif
}

// What lamps send to the eye off the water: a path under each, broken by the waves. How strong a lamp
// is says how far it lights the ground, and its glint is seen from further. Only a lamp that is
// seen has one, for what hides it from the eye mostly hides it from the water before the eye too.
vec3 LampGlitter(vec3 normal, vec3 eye, float lit, float roughness) {
	// Metres of lantern round a flame, which do not hide it.
	const float HOUSING = 1.5;
	vec3 sent = vec3(0.0);
	for (int index = 0; index < WATER_MAXIMUM_LAMPS && view.Row.LampPlace[index].w > 0.0; index++) {
		vec4 lamp = view.Row.LampPlace[index];
		vec4 seen = view.Row.ViewProjection * vec4(lamp.xyz, 1.0);
		if (seen.w <= view.Row.Screen.w) continue;
		vec2 at = vec2(seen.x, -seen.y) / seen.w * 0.5 + 0.5, edge = min(at, 1.0 - at);
		float shows = smoothstep(0.0, 0.02, min(edge.x, edge.y));
		if (shows <= 0.0 || GroundDepthAt(at) < AxialDepth(lamp.xyz) - HOUSING) continue;
		vec3 way = lamp.xyz - inWorld;
		float squared = dot(way, way);
		sent += view.Row.LampColour[index].rgb * SunGlitter(normal, eye, way / sqrt(squared), lit, roughness) * shows /
				(1.0 + squared);
	}
	return sent;
}
