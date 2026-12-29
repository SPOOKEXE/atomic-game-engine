// Leaves over anything: hedges, crowns, ivy and far bushes with no leaf of their own. The
// part is drawn in layers, and noise decides which leaf each one cuts through. With
// `flowers` it blooms: round heads of petals that stand out of the leaves.
#include "engine/shell"
#pragma shells 24 height size
#pragma parameter float size = 1 // metres: every length below is a share of it
#pragma parameter float height = 0.22
#pragma parameter float leaves = 14 // across one `size`
#pragma parameter float leaf = 0.75 // how much of its cell a leaf fills
#pragma parameter vec3 tip = 0.34, 0.52, 0.1
#pragma parameter float lumps = 2.6 // across one `size`
#pragma parameter vec3 deep = 0.02, 0.07, 0.025
#pragma parameter float gaps = 0.55 // how far the hollows between the lumps go in
#pragma parameter float wind = 0.4
#pragma parameter float flowers = 0 // the share of places that bloom, 0 to 1
#pragma parameter float flower = 0.12 // how wide the largest is
#pragma parameter float petals = 5
// The colours of the flowers: each has a row of its own, from its heart at the left to the
// ends of its petals. Without it they are white, pink, red and lilac.
#pragma texture bloom

void Vertex(inout VertexInput v) {
	float stir = sin(v.Time * 2.6 + dot(v.Position, vec3(2.1, 1.1, 1.9)));
	GrowShell(v, height * size, v.Wind * 0.03 * wind * (1.0 + stir));
}

// How far out the leaves come at a place, as a share of the height.
float HedgeReach(vec3 at) {
	float lump = LookNoise(at * lumps) * 0.65 + LookNoise(at * lumps * 2.7 + 9.1) * 0.35;
	return clamp(mix(1.0, smoothstep(0.2, 0.75, lump), gaps), 0.08, 1.0);
}

// What a flower is at a point, or nothing.
struct Bloom {
	bool Hit;
	vec3 Colour;
	vec3 Away; // tilts the normal, along the skin
};

vec3 BloomColour(float random, float along) {
	if (bloomBound()) return textureLod(bloom, vec2(along, random), 0.0).rgb;
	const vec3 ENDS[4] = vec3[4](
		vec3(0.88, 0.86, 0.78), vec3(0.85, 0.2, 0.4), vec3(0.7, 0.03, 0.03), vec3(0.42, 0.22, 0.75)
	);
	vec3 end = ENDS[int(random * 3.999)];
	return along < 0.24 ? vec3(0.85, 0.5, 0.04) : mix(end * vec3(0.55, 0.4, 0.5), end, smoothstep(0.24, 0.7, along));
}

// The flower whose place in a jittered grid is the nearest: a cup of petals about an axis
// that leans its own way, with a heart in the middle. It sits on the leaves.
Bloom ReadBloom(Shell k, vec3 at) {
	Bloom none = Bloom(false, vec3(0.0), vec3(0.0));
	float across = 0.8 / max(flower, 0.01);
	vec4 seat = ShellSeat(at * across, k.N, 0.55);
	if (seat.w >= flowers) return none;
	vec3 own = LookHash3(vec3(seat.w * 913.0, seat.w * 377.0, 5.0));
	vec3 off = -seat.xyz / across;
	float radius = flower * 0.5 * (0.62 + 0.38 * own.x);
	float far = length(off) / radius;
	if (far > 1.0) return none;

	// Two rows of petals, the second turned by half of one and shorter.
	vec3 right = normalize(cross(k.N, abs(k.N.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
	float turn = atan(dot(off, cross(k.N, right)), dot(off, right)) + own.y * 6.2832;
	float count = max(floor(petals + 0.5), 3.0);
	float wave = abs(cos(turn * count * 0.5)), inner = abs(sin(turn * count * 0.5));
	float outer = 0.58 + 0.42 * sqrt(wave), second = 0.42 + 0.3 * sqrt(inner);

	// Heights are shares of `size`, from where the leaves end below its middle.
	float base = HedgeReach(at + seat.xyz / across) * height * 0.86;
	vec3 lean = right * (own.z - 0.5) + cross(k.N, right) * (own.x - 0.5);
	float high = k.S * height - base - dot(lean, off) * 0.6;
	float cup = radius * (0.1 + 0.5 * far * far), heart = radius * 0.34 * sqrt(max(1.0 - far * far / 0.07, 0.0));
	float thick = max(radius * 0.16, height * 0.045);
	Bloom made = none;
	float along = far;
	if (far < 0.27 && high < heart + thick) {
		made.Hit = high > -thick;
		along = 0.1;
	} else if (far < second && abs(high - cup - radius * 0.2) < thick) {
		made.Hit = true;
		along = 0.3 + 0.55 * far / second;
	} else if (far < outer && abs(high - cup) < thick) {
		made.Hit = true;
		along = 0.3 + 0.7 * far / outer;
	}
	if (!made.Hit) return none;
	// Petals fold down their middle and shade where they meet.
	float fold = far < 0.27 ? 1.0 : mix(0.62, 1.0, smoothstep(0.1, 0.7, far < second ? inner : wave));
	made.Colour = BloomColour(fract(seat.w * 57.31), along) * fold * (0.85 + 0.3 * own.y);
	made.Away = (far < 0.27 ? off : -off) / radius;
	return made;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Shell k = ReadShell(i);
	// The coarse volume: how far out the leaves come here.
	vec3 at = k.P / size;
	float reach = HedgeReach(at);

	// A flower wider than two pixels is one, and smaller ones colour the leaves.
	float bloomSeen = flowers > 0.0 ? 1.0 - smoothstep(0.25, 0.5, k.Pixel / (size * flower)) : 0.0;
	if (bloomSeen > 0.02 && k.S > 1e-4) {
		Bloom blown = ReadBloom(k, at);
		if (blown.Hit) {
			o.Albedo = blown.Colour;
			o.Roughness = 0.7;
			o.Specular = 0.3;
			o.Occlusion = 1.0;
			o.Normal = normalize(i.Normal + ShellToWorld(k, blown.Away) * 0.5);
			return;
		}
	}
	float cell = k.Pixel * leaves / size;
	float leafSeen = 1.0 - smoothstep(0.4, 1.0, cell);
	if (k.S > reach) discard;

	// The fine one: a flat leaf in each cell, turned its own way but mostly outward.
	vec3 q = (at + k.N * k.S * height) * leaves;
	vec3 corner = floor(q - 0.5);
	vec3 facing = k.N;
	float random = 0.5;
	bool hit = k.S <= 1e-4;
	for (int index = 0; index < 8 && !hit && leafSeen > 0.02; index++) {
		vec3 seat = corner + vec3(index & 1, index >> 1 & 1, index >> 2);
		vec3 own = LookHash3(seat);
		vec3 to = q - seat - 0.5 - (own - 0.5) * 0.7;
		vec3 blade = normalize(k.N * 0.9 + LookHash3(seat + 31.0) * 2.0 - 1.0);
		float off = dot(to, blade);
		vec3 flat_ = to - blade * off;
		// Pointed at one end, and a little cupped.
		vec3 stem = normalize(cross(blade, own - 0.5));
		float down = dot(flat_, stem), side = length(flat_ - stem * down);
		float half_ = leaf * 0.75;
		float wide = half_ * 0.55 * (1.0 - pow(abs(down) / half_, 1.6));
		if (abs(down) < half_ && side < wide && abs(off + side * 0.3) < 0.16) {
			hit = true;
			facing = blade;
			random = own.x;
		}
	}
	// Leaves finer than a pixel are the lumps alone.
	if (!hit && leafSeen > 0.02) discard;

	float seen = ShellSeen(k);
	float out_ = k.S / reach;
	float open = mix(0.6, clamp(k.S * 0.55 + out_ * 0.45, 0.0, 1.0), seen);
	vec3 green = mix(deep, tip, smoothstep(0.05, 0.95, open));
	green *= 0.8 + 0.4 * mix(0.5, random, leafSeen);
	if (flowers > 0.0) {
		float part = flowers * 0.35 * (1.0 - bloomSeen) * smoothstep(0.5, 1.0, out_);
		green = mix(green, BloomColour(LookHash(floor(at / flower)), 0.8), part);
	}
	o.Albedo = green;
	o.Roughness = 0.62;
	o.Specular = 0.4;
	o.Occlusion = 0.3 + 0.7 * open;
	vec3 tilt = facing - k.N * dot(facing, k.N);
	o.Normal = normalize(i.Normal + ShellToWorld(k, tilt) * 0.7 * leafSeen);
}
