// engine/shell: hair, fur, moss and leaves as a volume cut into slices. A surface with
// `#pragma shells` is drawn once for each of its layers, a little further off the skin
// each time, and every layer asks here whether something stands in it at that height.
//
// The shape is mixed the way clouds are: tufts are the coarse volume and strands the fine
// one that wears it away. Strands close towards the tip of their tuft as they rise, which
// opens dark gaps between tufts, and `Fill` is the part of the height nothing wears away.
// Whatever is finer than a pixel gives way to its own average instead of sparkling.
//
// The script's `Vertex` has to call `GrowShell` first. Patterns are laid over the mesh as
// it was modelled, so they stay on the skin through any pose, and need no UVs.

#include "engine-noise.glsl"

// Where a fragment of a layer is.
struct Shell {
	vec3 P;        // on the skin under it, in the mesh's own space, metres
	vec3 N;        // the skin's normal there
	float S;       // which layer: 0 the skin to 1 the outermost
	float Height;  // how far the outermost one stands off, metres
	float Pixel;   // metres of skin under one pixel
	vec3 Across[4];// how P and the world move from pixel to pixel, for `ShellToWorld`
};

// Call it before anything discards: what a pixel's neighbours hold is asked here.
Shell ReadShell(SurfaceInput i) {
	Shell k;
	k.P = i.Attributes[0].xyz;
	k.N = normalize(i.Attributes[1].xyz);
	k.S = i.Shell;
	k.Height = max(i.Attributes[0].w, 1e-5);
	k.Across = vec3[4](dFdx(k.P), dFdy(k.P), dFdx(i.WorldPosition), dFdy(i.WorldPosition));
	// The skin a pixel covers where it faces the eye. Seen edge on it would cover far more
	// of it one way, and the strands there are what the silhouette is made of.
	float x = dot(k.Across[0], k.Across[0]), y = dot(k.Across[1], k.Across[1]);
	k.Pixel = sqrt(max(min(x, y), max(x, y) * 0.02));
	return k;
}

// A direction along the skin of the modelled mesh, as it lies in the posed world.
vec3 ShellToWorld(Shell k, vec3 along) {
	float xx = dot(k.Across[0], k.Across[0]), yy = dot(k.Across[1], k.Across[1]);
	float xy = dot(k.Across[0], k.Across[1]);
	float area = xx * yy - xy * xy;
	if (area <= xx * yy * 1e-4) return vec3(0.0);
	vec2 to = vec2(dot(along, k.Across[0]), dot(along, k.Across[1]));
	vec3 world = (k.Across[2] * (yy * to.x - xy * to.y) + k.Across[3] * (xx * to.y - xy * to.x)) / area;
	return world * min(length(along) / max(length(world), 1e-6), 1.0);
}

// The nearest seat of a jittered grid of unit cells: the way to it along the skin in xyz
// and its own random number in w. Seats are in space and not on the skin, so those that
// lie off it count as further away and stand lower.
vec4 ShellSeat(vec3 p, vec3 normal) {
	vec3 corner = floor(p - 0.5);
	vec4 seat = vec4(0.0);
	float best = 1e9;
	vec3 chosen = corner;
	for (int index = 0; index < 8; index++) {
		vec3 cell = corner + vec3(index & 1, index >> 1 & 1, index >> 2);
		vec3 to = cell + 0.5 + (LookHash3(cell) - 0.5) * 0.7 - p;
		float off = dot(to, normal);
		vec3 along = to - normal * off;
		float far = dot(along, along) + off * off * 0.4;
		if (far >= best) continue;
		best = far;
		seat.xyz = along;
		chosen = cell;
	}
	seat.w = LookHash(chosen + 71.0);
	return seat;
}

// What grows on the skin.
struct ShellCoat {
	float Strands;   // strands a metre
	float Thickness; // how much of its cell a strand fills at the root, 0 to 1
	float Taper;     // 0 blunt ends to 1 even cones
	float Tufts;     // tufts a metre
	float Clump;     // 0 strands stand alone to 1 they close to the tip of their tuft
	float Fill;      // the share of the height that is solid
	float Uneven;    // how much strands differ in length, 0 to 1
	float Length;    // the share of the height that grows here, 0 to 1
	vec3 Comb;       // where the tips are moved to along the skin, metres
};

// A coat of even fur, to change the numbers of.
ShellCoat EvenCoat(float strands) {
	return ShellCoat(strands, 0.75, 0.6, strands * 0.12, 0.5, 0.0, 0.45, 1.0, vec3(0.0));
}

// The strand at a fragment.
struct ShellStrand {
	bool Solid;      // whether something stands here; the skin is always solid
	float Along;     // from its root at 0 to its tip at 1
	float Random;    // its own number, and its tuft's
	float TuftRandom;
	float Open;      // how much light reaches here, 0 to 1
	vec3 Away;       // out from its middle and its tuft's, along the skin: tilts the normal
};

// Seats lie in rows. Turned like this no row runs along an axis, or a ball would show it.
const mat3 SHELL_TURN = mat3(0.36, 0.48, -0.8, -0.8, 0.6, 0.0, 0.48, 0.64, 0.6);

ShellStrand ReadStrand(Shell k, ShellCoat coat) {
	ShellStrand strand;
	float grown = clamp(coat.Length, 0.0, 1.0);
	float s = grown > 1e-3 ? k.S / grown : (k.S > 0.0 ? 2.0 : 0.0);
	float rise = min(s, 1.0) * min(s, 1.0);
	vec3 place = SHELL_TURN * (k.P - coat.Comb * rise), normal = SHELL_TURN * k.N;

	// The coarse volume. `close` is how far strands have moved to the middle by this height.
	float tuftSeen = 1.0 - smoothstep(0.35, 1.0, k.Pixel * coat.Tufts);
	float clump = clamp(coat.Clump, 0.0, 1.0) * tuftSeen;
	vec4 tuft = ShellSeat(place * coat.Tufts, normal);
	float close = clump * rise * 0.8;
	vec3 root = place - tuft.xyz / max(coat.Tufts, 1e-3) * close / (1.0 - close);
	float edge = 0.6 + 0.25 * tuft.w;
	float out_ = length(tuft.xyz) / (1.0 - close) / edge;
	float mound = clamp(1.0 - out_ * out_, 0.0, 1.0);

	// The fine one, which wears the coarse one away.
	float strandSeen = 1.0 - smoothstep(0.35, 0.9, k.Pixel * coat.Strands);
	vec4 hair = ShellSeat(root * coat.Strands, normal);
	float uneven = clamp(coat.Uneven, 0.0, 1.0);
	float tall = (1.0 - uneven * mix(0.5, hair.w, strandSeen)) * mix(1.0, sqrt(mound), clump);
	float fill = clamp(coat.Fill, 0.0, 1.0);
	tall = max(tall, fill);
	float left = clamp(1.0 - s / max(tall, 1e-3), 0.0, 1.0);
	float across = mix(0.5, length(hair.xyz) / 0.72, strandSeen);
	float wide = clamp(coat.Thickness, 0.0, 1.5) * pow(left, clamp(coat.Taper, 0.05, 2.0));

	strand.Solid = k.S <= 1e-4 || s < fill || (s < tall && across < wide);
	strand.Along = clamp(s / max(tall, 1e-3), 0.0, 1.0);
	strand.Random = mix(0.5, hair.w, strandSeen);
	strand.TuftRandom = mix(0.5, tuft.w, tuftSeen);
	// Deep in the coat and out between the tufts it is dark.
	strand.Open = clamp(mix(s, s * 0.6 + mound * 0.4, clump), 0.0, 1.0);
	strand.Away = (-hair.xyz * strandSeen * 1.1 - tuft.xyz * clump * 0.9) * SHELL_TURN;
	return strand;
}

// How much of the coat is still seen as a coat: 0 where it is thinner than a pixel and only
// its average matters, 1 a few pixels on.
float ShellSeen(Shell k) {
	return smoothstep(0.6, 4.0, k.Height / max(k.Pixel, 1e-6));
}
