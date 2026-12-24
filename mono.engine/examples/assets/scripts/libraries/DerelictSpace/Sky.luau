--!strict
-- The shader of everything outside the station, as one pass over the empty part of the picture.
--
-- **Why a pass and not a sphere.** A pass has no mesh, so nothing can be cut off by the far plane
-- and no depth is asked to hold a planet. The planet stands at an endless distance for every set,
-- which is right: a station's length changes nothing about a horizon 2,300 km away. It costs only
-- where no wall is in front, so a porthole pays for a porthole.
--
-- **Why computed and not baked.** From 400 km up a pixel of a 2560x1440 view covers 0.2 km below
-- and the view holds 2,000 km. An image as fine as that would be 10,000 texels wide.
--
-- Lengths are kilometres. The planet's own frame has the eye over its pole at y, and the ground is
-- a flat map of what lies around that point (`q`), true to length along every line from the middle.
return [==[
#pragma parameter vec4 turn = 0, 0, 0, 1 // the camera's rotation in the planet's frame
#pragma parameter vec3 sun = 0.35, 0.75, 0.55 // towards the sun, planet's frame
#pragma parameter float look = 0 // 0 day, 1 night, 2 sunrise
#pragma parameter vec3 below = 0, 0, 0 // the ground colour of the sky this is drawn over
#pragma parameter float drift = 0 // kilometres flown since the cut
#pragma parameter vec3 up = 0, 1, 0 // the world's up in the planet's frame
#pragma parameter float stars = 1

const float RADIUS = 6371.0;
const float ALTITUDE = 400.0;
const float AIR = 8.0; // scale height
const vec3 RAYLEIGH = vec3(0.0058, 0.0135, 0.0331); // a kilometre at sea level
const float PI = 3.14159265;

const vec2 STORM = vec2(-20.0, -800.0);
const float STORM_SIZE = 330.0;
const float ASIDE = 0.95;
const vec2 NIGHT_AT = vec2(3050.0, 500.0); // the part of the map the night flies over
const vec2 CLOUDS_AT_NIGHT = vec2(-3300.0, 700.0); // other weather than the day's

vec3 Spun(vec4 by, vec3 v) { return v + 2.0 * cross(by.xyz, cross(by.xyz, v) + by.w * v); }

// These two are all that knows the camera. The way a pixel looks, in the planet's frame.
vec3 RayAt(vec2 uv) {
	vec3 seen = vec3((uv - 0.5) * lighting.Target.xy * vec2(1.0, -1.0), -lighting.View.y);
	return Spun(turn, normalize(seen));
}
// The pixel that looks a way, and in z how far that is ahead rather than behind.
vec3 PixelOf(vec3 way) {
	vec3 seen = Spun(vec4(-turn.xyz, turn.w), way);
	return vec3(0.5 + vec2(seen.x, -seen.y) / max(-seen.z, 0.05) * lighting.View.y * lighting.Target.zw, -seen.z);
}

uint Mix(uint h) {
	h ^= h >> 15;
	h *= 0x2c1b3c6du;
	h ^= h >> 12;
	h *= 0x297a2d39u;
	return h ^ (h >> 15);
}
uint Cell(ivec2 cell, uint seed) {
	return Mix(uint(cell.x) * 0x8da6b343u + uint(cell.y) * 0xd8163841u + seed * 0xcb1ab31fu);
}
vec2 Unit2(uint h) { return vec2(h & 0xffffu, h >> 16) * (1.0 / 65535.0); }
vec2 Slope(ivec2 cell, uint seed) { return Unit2(Cell(cell, seed)) * 2.0 - 1.0; }

// Gradient noise about zero, with its slope in yz.
vec3 Noise(vec2 p, uint seed) {
	vec2 whole = floor(p);
	vec2 f = p - whole;
	ivec2 cell = ivec2(whole);
	vec2 a = Slope(cell, seed), b = Slope(cell + ivec2(1, 0), seed);
	vec2 c = Slope(cell + ivec2(0, 1), seed), d = Slope(cell + ivec2(1, 1), seed);
	vec2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
	vec2 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);
	float va = dot(a, f), vb = dot(b, f - vec2(1, 0));
	float vc = dot(c, f - vec2(0, 1)), vd = dot(d, f - vec2(1, 1));
	float value = va + u.x * (vb - va) + u.y * (vc - va) + u.x * u.y * (va - vb - vc + vd);
	vec2 slope = a + u.x * (b - a) + u.y * (c - a) + u.x * u.y * (a - b - c + d) +
		du * (u.yx * (va - vb - vc + vd) + vec2(vb, vc) - va);
	return vec3(value, slope);
}

float Bell(float x) { return exp(-x * x); }

// How much of a pattern `size` km wide a pixel `pixel` km wide can show.
float Shown(float size, float pixel) { return smoothstep(1.6, 4.0, size / pixel); }

vec2 Turned(vec2 v, float angle) {
	float s = sin(angle), c = cos(angle);
	return vec2(c * v.x - s * v.y, s * v.x + c * v.y);
}

// Sum of octaves from `size` km down to what the pixel shows. x the value, yz a slope for the light:
// finer octaves count less in it than in truth, or low sun turns every cloud to fur.
vec3 Detail(vec2 q, float size, float fall, int octaves, float pixel, uint seed) {
	vec3 sum = vec3(0.0);
	float weight = 1.0, tilt = 6.0 / size;
	for (int i = 0; i < octaves; i++) {
		float shown = Shown(size, pixel);
		if (shown <= 0.0) break;
		vec3 n = Noise(q / size, seed + uint(i));
		sum += vec3(n.x, Turned(n.yz, -0.65 * float(i)) * tilt) * weight * shown;
		weight *= fall;
		size *= 0.47;
		tilt *= 1.6;
		q = Turned(q, 0.65) + 17.3;
	}
	return sum;
}

// Octaves of cloud from `size` km down, nearly as strong small as large: whatever cuts through the
// sum has an edge that stays ragged however close one looks. About -1 to 1.
float Rough(vec2 q, float size, int octaves, float pixel, uint seed) {
	float sum = 0.0, weight = 1.0;
	for (int i = 0; i < octaves; i++) {
		// A cell and its neighbour make one wave, so what is as wide as a pixel is still half a wave.
		float shown = smoothstep(0.7, 1.8, size / pixel);
		if (shown <= 0.0) break;
		sum += Noise(q / size, seed + uint(i)).x * weight * shown;
		weight *= 0.76;
		size *= 0.47;
		q = Turned(q, 0.65) + 17.3;
	}
	return sum;
}

// Where the land is: above zero is land, about 1 deep inland. The storm stands over open sea.
float Land(vec2 q, float pixel) {
	vec2 bent = q + 60.0 * Noise(q / 310.0, 71u).yz;
	// Bays and capes: without a bend of this size a coast can run straight for 200 km.
	bent += 17.0 * Noise(Turned(q, 0.6) / 83.0, 72u).yz;
	float land = Noise(bent / 900.0 + 0.37, 70u).x * 1.5 + Detail(bent, 260.0, 0.6, 8, pixel, 74u).x * 0.36;
	float far = length((q - STORM) * vec2(1.0, 0.8)) / 1000.0;
	return land - 0.42 + 0.42 * smoothstep(0.55, 1.6, far);
}

struct Cloud {
	float Cover; // 0 to 1, what is hidden below
	float Tall; // 0 the sea, 1 the top of a tower: a height for the light, whatever the cover
};

// The clouds over `q`, in two layers: a grey sheet, thin at its rim, and bright heaps that stand in
// it and out over the open sea. `octaves` is how fine they are, fewer for a shadow.
Cloud Clouds(vec2 q, float pixel, int octaves) {
	vec2 from = q - STORM;
	float radius = max(length(from), 5.0);
	float x = radius / STORM_SIZE;
	float reach = log(x);
	float held = min(reach, 0.95);
	// Only what is broad is wound up around the storm. What is small would be drawn out into hair, so
	// it keeps its shape and only leans with the wind.
	vec3 wide = Noise(Turned(from, 2.3 * held) / 640.0, 1u);
	vec2 loose = Turned(from, 0.5 * held);
	vec3 middle = Noise(loose / 170.0 + 4.7, 2u);
	loose += 16.0 * middle.zy * vec2(-1.0, 1.0);
	float rough = Rough(loose, 74.0, octaves, pixel, 10u);

	// The storm: two great arms and the narrower bands between them.
	vec2 arm = Turned(from, 3.1 * reach) / radius;
	float arms = arm.x * arm.x - arm.y * arm.y;
	float outer = smoothstep(0.06, 0.4, x);
	vec2 tight = Turned(from, 3.4 * reach) + 14.0 * rough + 26.0 * middle.yx * outer;
	// Far from the storm there are none, and most of a day and every night is far from it.
	float bands = x < 2.4 ? Noise(tight / 110.0, 30u).x * 1.3 * outer * (1.0 - smoothstep(1.6, 2.4, x)) : 0.0;
	// In places the sheet lies smooth over them.
	bands *= 0.3 + 0.8 * smoothstep(-0.5, 0.4, middle.z);
	float storm = 2.7 - 2.0 * x + (0.6 * arms + 0.9 * wide.x) * outer + 0.4 * bands + 0.75 * middle.x;
	// Close to the eye the deck is cut by a few grooves. They are wound less than the bands, so that
	// they run into those and end there, and in places there are none.
	if (x < 0.8) {
		vec2 cut = Turned(from, 2.8 * reach) + 24.0 * middle.xy * outer + 8.0 * rough;
		bands += Noise(cut / 44.0, 32u).x * outer * (1.0 - smoothstep(0.3, 0.8, x)) * smoothstep(-0.35, 0.3, middle.y);
	}
	// A band is a shelf with a steep wall on either side, one in the sun and one in the shade.
	float walls = smoothstep(-0.2, 0.22, bands + 0.16 * rough) - 0.5;
	// Towers rise through the deck side by side, round on top with creases between them.
	float lumps = 2.1 * abs(Noise((loose + 0.2 * tight + 9.0 * rough) / 42.0, 31u).x) - 0.42;
	lumps *= smoothstep(0.15, 0.8, x) * smoothstep(-0.25, 0.45, middle.y + 0.3 * rough) * 1.3;
	float base = max(storm, -0.66 + 1.5 * wide.x + 0.9 * middle.x);
	float dense = base + 0.36 * rough;

	Cloud cloud;
	cloud.Cover = smoothstep(-0.12, 0.8, dense) * 0.97;
	cloud.Tall = cloud.Cover * clamp(0.4 + 0.09 * rough + 0.24 * walls + 0.12 * bands + 0.62 * lumps, 0.05, 1.15);
	// Heaps come in lines along the wind and in flocks, and thickest where the storm's arms draw in air.
	vec2 lane = Turned(loose, 0.5);
	float flock = Noise(lane / vec2(210.0, 48.0), 46u).x * 1.15 + 0.35 * wide.y + 0.6 * Noise(lane / vec2(70.0, 15.0), 47u).x +
		0.45 * Noise(lane / vec2(27.0, 7.0), 48u).x;
	float feeds = Bell((x - 0.85) * 1.9);
	flock += feeds * (0.5 * bands + 0.2 * arms + 0.5 * middle.x - 0.3) - 1.0 * (1.0 - smoothstep(0.55, 1.2, x));
	// Seen from the station a far heap is pressed flat into a dash. So the heaps are drawn out away from
	// the point below it, the more the farther they lie, and look about as high as wide from up there.
	float distant = max(length(q), 1.0);
	vec2 heaps = loose + Turned(q * (1050.0 * atan(distant / 1050.0) / distant - 1.0), 0.25);
	// Round the storm they are few, broad and soft, or its rim would crumble into specks.
	float puff = (0.8 - 0.45 * feeds) * Rough(heaps, 11.0, max(octaves - 2, 1), pixel, 45u) + 1.05 * flock + 0.3 * rough - 0.3;
	// At the edge they are thinner than a pixel and would stand there as a row of dots.
	// Thick in the middle and thin all round: most of a small one lets the sea show through.
	float body = max(puff + 0.12, 0.0);
	float small = (1.0 - exp(-2.4 * body * sqrt(body))) * (1.0 - smoothstep(1500.0, 2050.0, distant));
	cloud.Tall = max(cloud.Tall, small * 1.25 * (1.0 - exp(-0.3 - 0.8 * max(puff, 0.0))) * (0.9 + 0.35 * rough));
	cloud.Cover = max(cloud.Cover, small);
	// The wall around the eye, and the hole.
	cloud.Tall += 0.5 * Bell((radius - 34.0) / 18.0) * (0.7 + rough);
	float eye = radius + 14.0 * rough;
	cloud.Cover *= mix(0.3, 1.0, smoothstep(8.0, 17.0, eye));
	cloud.Tall *= smoothstep(4.0, 24.0, eye);
	return cloud;
}

// Ice high above the other clouds, never solid: long fibres that bend with the wind.
float Veil(vec2 q, float pixel) {
	vec2 from = q - STORM;
	vec2 s = Turned(from, 0.35 * min(log(max(length(from), 40.0) / STORM_SIZE), 1.1));
	vec3 bend = Noise(s / 330.0 + 2.0, 50u);
	vec2 along = Turned(s, 0.7) + 60.0 * bend.x * vec2(0.3, 1.0) + 12.0 * Noise(s / 70.0, 53u).x;
	float patchy = smoothstep(-0.35, 0.5, Noise(s / 520.0 + 5.0, 51u).x + 0.4 * bend.x);
	float hair = Detail(along / vec2(2.0, 1.0), 38.0, 0.62, 5, pixel, 52u).x;
	return patchy * clamp(0.32 + 0.75 * hair, 0.0, 0.75);
}

vec3 Water(vec3 normal, vec3 view, float rough) {
	// Cox and Munk's slopes of a sea in a fresh wind, for the light the sun throws back.
	vec3 middle = normalize(sun - view);
	float level = max(dot(middle, normal), 0.01);
	float tangent = (1.0 - level * level) / (level * level);
	float slopes = exp(-tangent / rough) / (PI * rough);
	float grazing = 0.02 + 0.98 * pow(1.0 - clamp(dot(middle, sun), 0.0, 1.0), 5.0);
	return vec3(1.0, 0.96, 0.88) * grazing * slopes / (4.0 * max(-dot(view, normal), 0.12) * pow(level, 4.0));
}

vec3 DayGround(vec2 q, vec3 normal, vec3 view, float pixel) {
	float land = Land(q, pixel);
	vec3 swell = Noise(q / 330.0, 60u);
	vec3 sea = mix(vec3(0.0002, 0.0085, 0.0185), vec3(0.001, 0.016, 0.0295), clamp(0.5 + 1.1 * swell.x, 0.0, 1.0));
	sea += vec3(0.004, 0.05, 0.05) * smoothstep(-0.09, 0.0, land);
	// The sun's glint, and the wide pale sheen that swell and haze make of it.
	// Wind and slicks leave some of it dull and some of it bright.
	float ruffled = clamp(0.55 + 0.9 * Noise(Turned(q, 0.5) / vec2(260.0, 70.0), 61u).x + 0.5 * swell.y, 0.1, 1.4);
	sea += Water(normal, view, 0.045) * 0.5 + Water(normal, view, 0.3) * 0.17 * ruffled;
	vec3 ground = sea;
	if (land > -0.02) {
		vec3 rough = Detail(q, 120.0, 0.7, 8, pixel, 90u);
		// Green where it rains, by the sea and in patches; dry and pale far inland.
		float dry = smoothstep(-0.15, 0.75, 0.55 * rough.x + 0.8 * land + 1.1 * Noise(q / 520.0 + 3.0, 98u).x);
		vec3 soil = mix(vec3(0.012, 0.034, 0.008), vec3(0.052, 0.062, 0.02), clamp(0.5 + 1.1 * rough.x, 0.0, 1.0));
		soil = mix(soil, vec3(0.17, 0.125, 0.06) * (1.0 + 0.8 * rough.x), dry);
		soil *= 1.0 - 0.12 * dot(rough.yz, sun.xz);
		ground = mix(sea, soil, smoothstep(-0.004, 0.012, land));
	}
	// Clouds have height: a slanting ray meets a tower before it meets the ground behind it.
	float level = max(-dot(normal, view), 0.0);
	vec2 onward = view.xz - normal.xz * dot(normal, view);
	vec2 lean = onward / max(length(onward), 1e-4) * min(sqrt(max(1.0 - level * level, 0.0)) / max(level, 0.05), 2.6);
	// Far out a pixel is wider than the step from sea to tower, and the edge would come out in stairs.
	lean *= smoothstep(0.18, 0.48, level) * (1.0 - smoothstep(1.5, 5.0, pixel));
	q -= lean * 6.0 * Clouds(q, max(pixel, 16.0), 2).Tall;
	Cloud cloud = Clouds(q, pixel, 9);
	// Light from the side: what stands higher towards the sun, close by and a tower's shadow away.
	// The sun stands behind the station, which would light every cloud flat from the front. For the
	// clouds alone it stands further to the side, so that they have a bright flank and a dark one.
	vec2 way = Turned(sun.xz / max(length(sun.xz), 0.1), ASIDE);
	float step1 = max(pixel, 1.1);
	Cloud near = Clouds(q + way * step1, pixel, 8);
	Cloud far = Clouds(q + way * 15.0, max(pixel, 3.0), 4);
	// What stands higher 15 km towards the sun throws a shadow, and a slope that faces it is bright.
	float shade = smoothstep(0.0, 0.4, far.Tall - cloud.Tall);
	float broad = clamp((cloud.Tall - far.Tall) * 1.7, -0.65, 0.5);
	ground *= 1.0 - 0.75 * smoothstep(0.05, 0.6, far.Tall);
	float slope = (cloud.Tall - near.Tall) / pow(step1, 0.6);
	// The storm itself is a dome 15 km high that falls away on all sides, steepest near the eye.
	vec2 from = q - STORM;
	float far_out = length(from) / STORM_SIZE;
	broad += 0.6 * dot(from, way) / max(length(from), 20.0) * smoothstep(0.04, 0.16, far_out) * (1.0 - smoothstep(0.35, 1.15, far_out));
	float lit = clamp(0.7 + 2.8 * slope + broad, 0.2, 1.4) * (1.0 - 0.45 * shade);
	float white = mix(0.13, 0.78, smoothstep(0.05, 1.05, cloud.Tall)) * lit;
	// What the sun does not reach is lit by the sky, and cloud too thin to be white takes its blue.
	vec3 colour = white * mix(vec3(0.82, 0.98, 1.26), vec3(0.9, 0.98, 1.14), smoothstep(0.0, 0.5, cloud.Tall));
	colour += vec3(0.062, 0.074, 0.098) * (0.4 + 0.6 * cloud.Tall);
	colour = mix(ground, colour, cloud.Cover);
	float veil = Veil(q, pixel);
	// What rises in the storm flows out over its rim as a wide thin sheet that the sea shows through.
	float rim = smoothstep(0.55, 0.95, far_out) * (1.0 - smoothstep(1.15, 1.9, far_out));
	veil = mix(veil, 0.1 + 1.05 * veil, rim);
	return mix(colour, vec3(0.4, 0.46, 0.54), (0.16 + 0.5 * rim) * veil * (1.0 - 0.6 * cloud.Cover));
}

// Slanting ground presses whatever lies on it flat, and a town would show as a bar. Lamps shine all
// ways and a town is a heap of them, so towns are round to the eye instead: lengths between lamps are
// taken as they look from here. `leaning` is the way the ground runs off, `pressed` how flat it looks.
vec2 leaning = vec2(0.0, 1.0);
float pressed = 1.0;
vec2 Seen(vec2 between) { return between - leaning * dot(between, leaning) * (1.0 - pressed); }

// A light `wide` km across at `away`: a core and the faint glow of the air around it. It is never
// narrower than `spread`, a pixel of the picture, or it would be drawn as a square. Its power is kept.
float spread = 1.0;
float Lamp(float away, float wide) {
	float drawn = max(wide, spread);
	float off = 1.0 + away * away / (drawn * drawn) * 0.8;
	return (wide * wide) / (drawn * drawn * off * off * off);
}

// Where the town of a cell stands, in cells, and its two chances.
vec4 TownOf(ivec2 cell, uint seed) {
	uint h = Cell(cell, seed);
	return vec4(vec2(cell) + 0.5 + (Unit2(h) - 0.5) * 0.86, Unit2(Mix(h + 77u)));
}

// A road between two towns, lit at its ends and all but dark half way.
float Link(vec2 at, vec2 from, vec2 to, float size, float road) {
	vec2 along = Seen(to - from), off = Seen(at - from);
	float part = clamp(dot(off, along) / dot(along, along), 0.0, 1.0);
	float end = abs(2.0 * part - 1.0);
	// A line that is drawn wider loses by its width alone, where a point loses by the square of it.
	return Lamp(length(off - along * part) * size, road) * max(1.0, 0.6 * spread / road) * (0.2 + 0.8 * end * end);
}

// Towns on a grid of `size` km, and the roads that join each to its neighbours. x the towns,
// y the roads, z the share of the towns that burns white. `rough` frays the edges of towns, and
// `least` is what the smallest of them gives beside the greatest.
vec3 Network(vec2 q, float size, float wide, float road, float share, float rough, float least, uint seed) {
	vec2 at = q / size;
	ivec2 home = ivec2(floor(at));
	vec4 town[16];
	for (int n = 0; n < 16; n++) town[n] = TownOf(home + ivec2(n & 3, n >> 2) - 1, seed);
	vec3 sum = vec3(0.0);
	for (int n = 0; n < 16; n++) {
		int x = n & 3, y = n >> 2;
		if (x < 3 && y < 3) {
			float power = town[n].z < share ? least + 3.4 * pow(town[n].w, 7.0) : 0.0;
			float lamp = power * Lamp(length(Seen(at - town[n].xy)) * size * rough, wide * (0.4 + town[n].w));
			sum.x += lamp;
			sum.z += lamp * step(0.88, fract(town[n].w * 53.0));
		}
		// A link is lit less the less there is at its ends.
		if (x < 3 && town[n].z < share * 1.15)
			sum.y += Link(at, town[n].xy, town[n + 1].xy, size, road) * step(0.3, fract(town[n].z * 91.0));
		if (y < 3 && town[n].w < 0.75)
			sum.y += Link(at, town[n].xy, town[n + 4].xy, size, road) * step(town[n].z, share * 1.15);
	}
	return sum;
}

vec3 Cities(vec2 q, float pixel, float land) {
	float soft = 0.006 + 0.005 * pixel;
	if (land < -soft) return vec3(0.0);
	// A narrow island far out would be one lit bar, so there the lights begin further inland.
	float shore = smoothstep(-soft, soft + 0.22 * (1.0 - smoothstep(0.26, 0.5, pressed)), land);
	// People live by the sea and along rivers, and hardly at all in between.
	float crowd = 0.6 + 1.3 * Noise(q / 430.0 + 9.1, 100u).x + 0.9 * Noise(q / 120.0, 101u).x + 0.5 * exp(-land * 14.0);
	crowd = clamp(crowd, 0.02, 1.0) * shore;

	vec3 bend = Noise(q / 21.0, 104u);
	vec2 bent = q + bend.yz * 1.1 + 0.14 * Noise(q / 5.0, 105u).yz;
	vec3 streets = Detail(q, 5.5, 0.85, 5, pixel, 110u);
	float grain = clamp(0.3 + 1.7 * streets.x, 0.05, 2.0);

	// Great cities: a white core, suburbs that thin out in arms.
	float core = 0.0, suburbs = 0.0;
	vec2 at = q / 112.0;
	ivec2 home = ivec2(floor(at - 0.5));
	for (int n = 0; n < 4; n++) {
		vec4 city = TownOf(home + ivec2(n & 1, n >> 1), 130u);
		// Both ends fade out, or the light would stop at a line across the land.
		vec2 rim = 1.0 - abs(at - vec2(home + ivec2(n & 1, n >> 1)) - 0.5);
		float here = smoothstep(0.45, 0.65, crowd + 0.8 * city.z) * smoothstep(0.0, 0.3, min(rim.x, rim.y));
		if (here <= 0.0) continue;
		// No two alike: one is long, one round, one all arms, and hills and shores bend them all.
		float kind = fract(city.z * 37.0), stretch = 0.68 + 0.5 * fract(city.w * 23.0);
		float size = 3.0 + 15.0 * city.w * city.w * city.w;
		vec2 away = Turned(at - city.xy, 6.3 * kind) * vec2(stretch, 1.0 / stretch);
		away = Seen(Turned(away, -6.3 * kind)) * 112.0 + 0.22 * size * bend.yz;
		float far = length(away) / size;
		vec2 side = away / max(length(away), 0.1);
		float ragged = 0.7 * bend.x + 1.0 * streets.x + (0.1 + 1.0 * kind) * Noise(side * (1.0 + 1.9 * kind) + city.zw * 40.0, 131u).x;
		float arms = far * max(0.45, 1.0 + ragged);
		core += here * exp(-arms * arms * 7.0) * (0.5 + city.w);
		suburbs += here * exp(-1.05 * max(arms, 0.0)) * (0.45 + city.w);
	}

	// Hills, forest and farmland are dark for 100 km at a time, whatever lies around them.
	float peopled = Noise(Turned(q, 0.9) / 170.0 + 6.1, 112u).x + 0.6 * Noise(q / 62.0 + 2.4, 113u).x + 0.3 * bend.x;
	peopled = clamp(smoothstep(-0.14, 0.2, peopled) + 0.8 * suburbs, 0.0, 1.0);
	float coast = exp(-max(land, 0.0) * 22.0);
	float near = clamp(crowd * 0.95 * (0.2 + 0.8 * peopled) + suburbs, 0.0, 1.0);
	// Where towns have grown into one another the land itself glows, in a few ragged patches that
	// follow the crowd and leave dark country between them.
	float patchy = Noise(q / 58.0 + 1.7, 106u).x * 1.1 + 0.8 * bend.x + 0.42 * streets.x;
	float merged = smoothstep(0.02, 0.8, patchy + 0.75 * (crowd - 0.75));
	// This glow lies on the ground and has no middle to be round about, so it goes where that lies flat.
	merged *= merged * (0.35 + 1.1 * grain * grain) * smoothstep(0.24, 0.6, pressed);
	float frayed = clamp(1.0 + 0.9 * streets.x + 0.3 * bend.x, 0.6, 2.0);
	vec3 trunk = Network(q + bend.yz * 3.0, 46.0, 2.3, 0.42, 0.25 + 0.6 * near, frayed, 0.12, 140u);
	vec3 local = Network(bent, 14.0, 0.95, 0.42, 0.12 + 0.86 * near, frayed, 0.1, 120u);
	vec3 small = Network(bent + 5.0, 5.2, 0.42, 0.2, clamp(near * near * (0.3 + 0.7 * bend.x) + 0.35 * coast, 0.0, 0.8), 1.0, 0.12, 121u);
	float dust = max(Noise(q / 1.7, 108u).x, 0.0) * Shown(1.7, pixel) * near * near;
	float beads = clamp(0.4 + 3.4 * Noise(q / 2.6, 107u).x, 0.04, 2.4);
	float sprawl = clamp(0.35 + 0.9 * grain, 0.0, 1.8);
	float towns = (local.x * 1.7 * sprawl + small.x * 0.8) * clamp(0.16 + 0.84 * peopled + 0.5 * coast, 0.0, 1.0);
	float roads = (trunk.y * 0.85 + local.y * near * (0.55 + 1.1 * min(suburbs, 1.0)) + small.y * 0.6 * near * near) *
		beads * 1.1 * (0.35 + 0.65 * peopled);
	vec3 lights = vec3(1.0, 0.7, 0.42) * (towns + roads + suburbs * suburbs * grain * 0.3 +
		dust * 0.2 * peopled * peopled + merged * 0.35 * peopled + 0.03 * near * peopled);
	lights += vec3(0.95, 0.92, 0.8) * (trunk.z * 0.5 + local.z * 0.5 + small.z) * 0.5;
	// Towns of the middle size are what one sees most of: small, nearly white, all over the land.
	lights += vec3(0.98, 0.95, 0.74) * trunk.x * (0.8 + 0.6 * grain);
	lights += vec3(1.0, 0.86, 0.64) * core * (0.4 + 0.9 * grain) * 1.5;
	// Each country has its own lamps: old sodium, or the green white of mercury and new diodes.
	float lamps = smoothstep(0.05, 0.4, Noise(q / 210.0 + 3.3, 109u).x);
	lights = mix(lights, dot(lights, vec3(0.4, 0.45, 0.15)) * vec3(0.92, 1.12, 0.95), 0.75 * lamps);
	return lights * shore * (0.5 + 1.05 * near);
}

// `pixel` is the width of one look into a pixel and `whole` that of the pixel itself.
vec3 NightGround(vec2 q, vec3 normal, vec3 view, float pixel, float whole) {
	float land = Land(q, pixel);
	vec3 ground = mix(vec3(0.0016, 0.0085, 0.0145), vec3(0.0022, 0.008, 0.0115), smoothstep(-0.01, 0.02, land));
	// Near the edge a pixel is many times deeper than it is wide, and towns would break up into dots.
	// The long way through the air dims them there as well, before a town is flatter than a pixel and
	// shows as a dash.
	float level = max(-dot(normal, view), 0.02);
	leaning = view.xz - normal.xz * dot(normal, view);
	leaning /= max(length(leaning), 1e-4);
	pressed = max(level, 0.22);
	spread = whole;
	vec3 lights = Cities(q, pixel * pow(level, -0.15), land) * smoothstep(0.07, 0.36, level) * (0.5 + 0.5 * pressed);
	Cloud cloud = Clouds(q + CLOUDS_AT_NIGHT, pixel, 5);
	// Small clouds are too thin for the moon and would lie among the towns like ash.
	float cover = cloud.Cover * mix(0.04, 0.95, smoothstep(0.22, 0.85, cloud.Tall));
	// The moon stands high. Thin cloud lets the towns through and glows with them.
	float lit = clamp(1.0 + 3.0 * (cloud.Tall - Clouds(q + CLOUDS_AT_NIGHT + vec2(2.2, -1.2), pixel, 5).Tall), 0.25, 1.6);
	vec3 colour = ground + lights * (1.0 - cover);
	colour = mix(colour, vec3(0.042, 0.062, 0.082) * lit * (0.4 + cloud.Tall) + lights * 0.12, cover);
	// Thin high cloud, grey under the moon, dims the towns below it and takes a little of their light.
	float veil = Veil(q + CLOUDS_AT_NIGHT, max(pixel, 3.0));
	return mix(colour, vec3(0.02, 0.034, 0.04) + lights * 0.25, 0.9 * veil * (1.0 - cover));
}

// Curtains of light 100 to 300 km up. Each hangs along a line around the pole at its own distance,
// so one ray meets each once, and the planet hides those behind its edge.
vec3 Aurora(vec3 ray, float reach, bool hits) {
	float across = length(ray.xz);
	vec2 way = ray.xz / max(across, 1e-5);
	vec3 sum = vec3(0.0);
	for (int i = 0; i < 4; i++) {
		float n = float(i);
		vec3 fold = Noise(way * (2.6 + n) + n * 7.0 + drift * 0.0009, 140u + uint(i));
		vec3 ripple = Noise(way * (11.0 + 3.0 * n), 150u + uint(i));
		float away = 1980.0 + 250.0 * n + 420.0 * fold.x + 60.0 * ripple.x;
		float along = away / across;
		if (hits && along > reach) continue;
		float height = ALTITUDE + ray.y * along + away * away / (2.0 * RADIUS);
		float foot = 94.0 + 10.0 * ripple.x;
		float rise = max(height - foot, 0.0);
		// Rays stand in the curtain, sharp in places and washed out in others.
		float sharp = clamp(0.4 + 1.6 * Noise(way * 6.0 + n - drift * 0.002, 180u + uint(i)).x, 0.0, 1.0);
		float pleats = 0.75 + sharp * (1.7 * Noise(way * 38.0 + n * 3.0 + drift * 0.009, 160u + uint(i)).x +
			1.0 * Noise(way * 120.0, 164u + uint(i)).x * exp(-rise / 60.0));
		pleats = max(pleats, 0.12);
		// It comes in patches with dark sky between, and in a bright patch the rays reach higher.
		float sheet = smoothstep(-0.12, 0.55, Noise(way * 5.3 + 3.0 * n, 170u + uint(i)).x + 0.35 * fold.y);
		float tall = 0.55 + 0.75 * clamp(pleats - 0.3, 0.0, 1.5);
		float low = smoothstep(foot - 34.0, foot + 26.0, height);
		vec3 light = vec3(0.1, 0.62, 0.33) * exp(-rise / (36.0 * tall)) + vec3(0.02, 0.15, 0.09) * exp(-rise / (75.0 * tall));
		light += vec3(1.1, 0.015, 0.52) * exp(-rise / 62.0) * smoothstep(15.0, 130.0, rise);
		// Under the foot the air is only faintly lit, down to the edge of the planet.
		light = light * low * pleats + vec3(0.085, 0.12, 0.09) * exp(-abs(height - foot) / 50.0);
		sum += light * sheet;
	}
	// It stands around the pole, which lies to one side of the sunrise.
	float side = dot(way, normalize(vec2(0.86, -0.5)));
	return sum * smoothstep(0.25, 0.85, side) * 0.27;
}

// How bright the picture is in front of the stars. An eye or a camera set for a lit wall sees none.
float Dazzle() {
	float sum = 0.0;
	for (int n = 0; n < 25; n++) {
		vec3 there = Colour(vec2(n % 5, n / 5) * 0.2 + 0.1).rgb;
		sum += min(dot(there, vec3(0.3, 0.6, 0.1)), 1.0);
	}
	return sum / 25.0;
}

// A few bright stars and a few dozen faint ones to a view, each a point no wider than a pixel.
vec3 Stars(vec3 ray) {
	vec3 a = abs(ray);
	int axis = a.x > a.y && a.x > a.z ? 0 : a.y > a.z ? 1 : 2;
	vec2 face = axis == 0 ? ray.yz / a.x : axis == 1 ? ray.xz / a.y : ray.xy / a.z;
	uint seed = 200u + uint(axis) * 2u + (ray[axis] > 0.0 ? 1u : 0u);
	vec3 sum = vec3(0.0);
	float wide = 0.68 / lighting.View.y;
	// A point gives a pixel less the more sky the pixel takes in. Without this a small picture is
	// full of snow. 1200 is the lens of a picture 1080 high.
	// Never less than a quarter, or a small picture has none.
	float share = clamp(lighting.View.y * lighting.View.y / (1200.0 * 1200.0), 0.28, 1.6);
	for (int layer = 0; layer < 2; layer++) {
		float cells = layer == 0 ? 9.0 : 31.0;
		vec2 at = face * cells;
		ivec2 cell = ivec2(floor(at));
		uint h = Cell(cell, seed + uint(layer) * 16u);
		vec2 more = Unit2(Mix(h + 9u));
		if (more.x > (layer == 0 ? 0.16 : 0.1)) continue;
		float away = length(at - vec2(cell) - 0.06 - 0.88 * Unit2(h)) / cells;
		float power = layer == 0 ? 0.12 + 0.4 * more.y * more.y : 0.03 + 0.09 * more.y * more.y;
		vec3 tint = mix(vec3(1.0, 0.8, 0.62), vec3(0.7, 0.83, 1.0), fract(more.x * 710.0));
		sum += tint * power * exp(-away * away / (wide * wide));
	}
	if (sum.g < 1e-4) return vec3(0.0);
	return sum * stars * share / (1.0 + 14.0 * Dazzle());
}

// The air at the edge at night: sunlight that comes round the planet, and the air's own faint glow.
// `passes` is how high above the ground the ray goes by, `pixel` how much of that a pixel spans.
vec3 Dusk(vec3 ray, float passes, float pixel) {
	vec2 way = ray.xz / max(length(ray.xz), 1e-5);
	float eye = RADIUS + ALTITUDE;
	// The highest ground under the ray stands this far round from below the eye.
	float round = acos(clamp(RADIUS / eye, 0.0, 1.0));
	vec3 at = vec3(way.x * sin(round), cos(round), way.y * sin(round));
	float height = max(passes, 0.0);
	// Where the sun is down at that place, only air above the planet's shadow is lit.
	float down = max(-dot(at, sun), 0.0);
	float shadow = RADIUS * (1.0 / sqrt(max(1.0 - down * down, 0.05)) - 1.0);
	float lit = exp(-shadow / 15.0);
	// Warmth and light both die away along the edge: orange within a few widths of the glow, then blue
	// alone, then nothing.
	float aside = acos(clamp(dot(way, normalize(sun.xz)), -1.0, 1.0));
	float warm = exp(-aside * 4.2) + 0.1 * exp(-aside * 1.4), cool = exp(-aside * 2.1);
	// The gold line is 3 km thick. Where a pixel is wider the line widens with it and dims as much, or
	// it would come out in stairs.
	float widened = sqrt(1.0 + 0.096 * pixel * pixel);
	vec3 colour = vec3(1.7, 0.88, 0.25) * Bell((height - 0.5) / (2.7 * widened)) * warm / widened;
	colour += vec3(0.035, 0.27, 0.62) * Bell((height - 9.5) / 6.5) * cool;
	// Between them the one runs into the other through a pale white, with no dark line.
	colour += vec3(0.36, 0.29, 0.17) * Bell((height - 4.8) / (3.6 * widened)) * (0.45 * cool + 0.4 * warm);
	// Dust far up, brown.
	colour += vec3(0.085, 0.045, 0.028) * Bell((height - 40.0) / 20.0) * (0.7 * cool + 0.6 * warm);
	colour *= lit;
	// Airglow, 90 km up, all around.
	colour += vec3(0.007, 0.0065, 0.0035) * Bell((height - 90.0) / 9.0);
	colour += vec3(0.004, 0.022, 0.055) * exp(-height / 16.0);
	return colour * smoothstep(-9.0 - pixel, pixel, passes);
}

// How much of the sun's disc is over the ground's edge and not behind a wall.
float SunSeen() {
	float over = sun.y < 0.0 ? smoothstep(-5.0, 6.0, (RADIUS + ALTITUDE) * length(sun.xz) - RADIUS) : 1.0;
	if (over <= 0.0) return 0.0;
	vec3 at = PixelOf(sun);
	if (at.z < 0.05) return 0.0;
	vec2 wide = 0.0035 * lighting.View.y * lighting.Target.zw;
	float open = 0.0;
	for (int n = 0; n < 8; n++) {
		float angle = float(n) * 2.4;
		vec2 tap = at.xy + vec2(cos(angle), sin(angle)) * wide * sqrt((float(n) + 0.5) / 8.0);
		// Out of the picture nothing says what is in front, so the glow only fades with distance.
		open += any(notEqual(clamp(tap, 0.0, 1.0), tap)) || IsSky(tap) ? 0.125 : 0.0;
	}
	return over * open;
}

// The sun's disc, which walls hide, and the glow in the lens, which lies over them.
vec3 Disc(float away) { return vec3(60.0, 50.0, 38.0) * (1.0 - smoothstep(0.0042, 0.0058, away)); }
vec3 Glare(float away) {
	return vec3(1.0, 0.76, 0.46) * (0.0005 / (away * away + 0.0001)) + vec3(1.0, 0.56, 0.24) * exp(-away * 11.0) * 0.12;
}

// What the engine's own sky put behind everything: its ground colour, fading to black at the horizon.
vec3 Backdrop(vec3 ray) {
	return below * (1.0 - smoothstep(-0.4, 0.0, dot(ray, up)));
}

vec4 Pass(PassInput i) {
	bool empty = IsSky(i.UV);
	float seen = look < 0.5 ? 0.0 : SunSeen();
	if (!empty && seen <= 0.0) return vec4(0.0);
	vec3 ray = RayAt(i.UV);
	float fromSun = acos(clamp(dot(ray, sun), -1.0, 1.0));
	vec4 before = Colour(i.UV);
	if (!empty) return vec4(before.rgb + Glare(fromSun) * seen, 1.0);

	float eye = RADIUS + ALTITUDE;
	float across = length(ray.xz);
	// The height at which the ray goes by the ground's edge; below zero it meets the ground.
	float passes = ray.y < 0.0 ? eye * across - RADIUS : 1e6;
	float reach = -eye * ray.y - sqrt(max(-passes * (2.0 * RADIUS + passes), 0.0));
	float pixel = reach / lighting.View.y;
	float ground = clamp(0.5 - passes / max(pixel, 1e-3), 0.0, 1.0);
	vec3 colour = vec3(0.0);
	float airmass = 70.7 * exp(-max(passes, 0.0) / AIR);
	if (ground > 0.0) {
		// A small picture takes several looks into each pixel, or its finest clouds and lamps would be
		// as wide as a town. The pixels it does not have pay for them.
		int wide = clamp(int(ceil(1000.0 / lighting.View.y)), 1, 4);
		// Slanting ground is many times deeper than wide in a pixel, so the depth gets two at least.
		int deep = lighting.View.y > 1400.0 ? 1 : max(wide, 2);
		float looks = float(wide * deep);
		// The way up from the ground, in the picture.
		vec2 upright = (PixelOf(normalize(ray + vec3(0.0, 0.01, 0.0))).xy - i.UV) * lighting.Target.xy;
		upright /= max(length(upright), 1e-3);
		float slant = 1.0;
		for (int n = 0; n < wide * deep; n++) {
			vec2 nudge = (vec2(n % wide, n / wide) + 0.5) / vec2(wide, deep) - 0.5;
			nudge = nudge.x * vec2(-upright.y, upright.x) + nudge.y * upright;
			vec3 near = RayAt(i.UV + nudge * lighting.Target.zw);
			float under = eye * length(near.xz) - RADIUS;
			float way = -eye * near.y - sqrt(max(-under * (2.0 * RADIUS + under), 0.0));
			vec3 at = vec3(near.x * way, eye + near.y * way, near.z * way) / RADIUS;
			float flatLength = length(at.xz);
			vec2 q = at.xz / max(flatLength, 1e-6) * atan(flatLength, at.y) * RADIUS;
			q.y -= drift;
			float level = max(-dot(at, near), 0.0);
			// Between the pixel's width and its depth over slanting ground, nearer to the depth far out,
			// where what is finer would break up into dots.
			float fine = pixel / sqrt(looks) * pow(max(level, 0.03), mix(-0.9, -0.5, smoothstep(0.2, 0.6, level)));
			slant = 1.0 / (level + 0.0134 * exp(-level * 11.0) + 0.012);
			vec3 there = look < 0.5 ? DayGround(q, at, near, fine) : NightGround(q + NIGHT_AT, at, near, fine, pixel * 0.95);
			colour += there * exp(-(RAYLEIGH * AIR * 0.55 + 0.03) * slant * (look < 0.5 ? 1.0 : 0.5));
		}
		colour /= looks;
		airmass = mix(airmass, slant, ground);
	}
	colour *= ground;
	if (look < 0.5) {
		// The air over the edge: white where it is thick, then blue, then a deep blue that dies out slowly.
		float high = max(passes, 0.0);
		vec3 above = vec3(0.052, 0.105, 0.225) * exp(-high * vec3(0.10, 0.045, 0.03) - high * high * vec3(0.0033, 0.0003, 0.0004));
		// Before it the haze by the ground, and the far clouds that lie in it as one pale band.
		vec3 haze = vec3(0.24, 0.42, 0.45) * (1.0 - exp(-RAYLEIGH * AIR * 0.22 * airmass)) +
			vec3(0.21, 0.27, 0.32) * (1.0 - exp(-0.017 * airmass));
		haze = mix(above, haze, smoothstep(0.0, 170.0, -passes));
		haze += vec3(0.085, 0.075, 0.065) * Bell((-passes - 34.0) / 26.0);
		colour += mix(above, haze, ground);
	} else {
		colour += vec3(0.0035, 0.0095, 0.0135) * (1.0 - exp(-RAYLEIGH * AIR * 2.0 * airmass)) * ground;
		colour += Dusk(ray, passes, max(pixel, 0.0));
		colour += Aurora(ray, reach, ground > 0.5);
		colour += Stars(ray) * (1.0 - ground) * smoothstep(20.0, 90.0, passes) * smoothstep(0.12, 0.5, fromSun);
	}
	if (passes > 0.0) colour += Disc(fromSun) * (1.0 - ground);
	colour += Glare(fromSun) * seen;
	// Glass, smoke and dust were drawn before this. What they added stays over the planet.
	// A pane lets only part of the backdrop through, so its blue would be missing from what is left and
	// clear glass turn brown. What is no brighter than that error is left out.
	vec3 behind = Backdrop(ray);
	vec3 over = max(before.rgb - behind - 0.2 * behind.b, vec3(0.0));
	// The engine's sky has a sun of its own, never smaller than this and drawn in coarse steps.
	// At night it is parked straight below.
	float fromDisc = look > 0.5 && look < 1.5 ? acos(clamp(-dot(ray, up), -1.0, 1.0)) : fromSun;
	colour += over * smoothstep(0.052, 0.066, fromDisc);
	// Half a step of the screen's 256, or the dark air shows as rings.
	float grain = Unit2(Cell(ivec2(gl_FragCoord.xy), 250u)).x - 0.5;
	colour = max(colour + 0.012 * grain * pow(max(colour, vec3(1e-5)), vec3(0.55)), vec3(0.0));
	return vec4(colour, 1.0);
}
]==]
