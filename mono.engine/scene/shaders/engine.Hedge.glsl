// Leaves over anything: hedges, crowns, ivy and far bushes with no leaf of their own. The
// part is drawn in layers, and noise decides which leaf each one cuts through. The texture
// `scatter` lets a stack of biomes grow on the leaves, such as flowers in patches; see
// `docs/engine/SCATTER.md`.
#include "engine/shell"
#include "engine/scatter"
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
// What grows on the leaves, in the room between them and the height.
#pragma texture scatter
// Four by four pictures its plants may wear, as `engine.Scatter` has them.
#pragma texture pictures

void Vertex(inout VertexInput v) {
	float stir = sin(v.Time * 2.6 + dot(v.Position, vec3(2.1, 1.1, 1.9)));
	GrowShell(v, height * size, v.Wind * 0.03 * wind * (1.0 + stir));
}

// How far out the leaves come at a place, as a share of the height.
float HedgeReach(vec3 at) {
	float lump = LookNoise(at * lumps) * 0.65 + LookNoise(at * lumps * 2.7 + 9.1) * 0.35;
	return clamp(mix(1.0, smoothstep(0.2, 0.75, lump), gaps), 0.08, 1.0);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Shell k = ReadShell(i);
	// The coarse volume: how far out the leaves come here.
	vec3 at = k.P / size;
	float reach = HedgeReach(at);

	vec4 grown = vec4(0.0);
	float foot = reach * k.Height * 0.86;
	// Under the leaves only its colour from far off is wanted.
	if (scatterBound() && (k.S * k.Height >= foot || k.Pixel > size * 0.01)) {
		Scattered found = ReadScatter(scatter, pictures, picturesBound(), k, size, foot, normalize(i.Normal).y, false);
		if (found.Hit) {
			o.Albedo = found.Colour * mix(0.55, 1.0, found.Open);
			o.Roughness = mix(0.85, 0.3, found.Shine);
			o.Specular = mix(0.15, 0.9, found.Shine);
			o.Occlusion = 0.4 + 0.6 * found.Open;
			o.Normal = normalize(normalize(i.Normal) + ShellToWorld(k, found.Away));
			return;
		}
		grown = found.Ground;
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
	green = mix(green, grown.rgb, grown.a * smoothstep(0.4, 1.0, out_));
	o.Albedo = green;
	o.Roughness = 0.62;
	o.Specular = 0.4;
	o.Occlusion = 0.3 + 0.7 * open;
	vec3 tilt = facing - k.N * dot(facing, k.N);
	o.Normal = normalize(i.Normal + ShellToWorld(k, tilt) * 0.7 * leafSeen);
}
