// Fur, hair, wool, moss or spikes: the part drawn in thin layers, each a slice through a
// coat of tufts and strands. It takes its colour from the Material's own maps, so a
// picture or an image graph paints it. The Strand Editor in Studio shapes it; see
// `docs/engine/SHELLS.md`.
#include "engine/shell"
#pragma shells 32 height size
#pragma parameter float size = 1 // metres: every length below is a share of it
#pragma parameter float height = 0.1
#pragma parameter float strands = 70 // across one `size`
#pragma parameter float thickness = 0.85
#pragma parameter float tufts = 9 // across one `size`
#pragma parameter float clump = 0.6 // 0 strands stand alone, 1 each tuft closes to a point
#pragma parameter float fill = 0.12 // the share of the height that has no gaps
#pragma parameter float uneven = 0.5
#pragma parameter vec3 tip = 1.35, 1.3, 1.22 // the colour's multiplier at the tips
#pragma parameter float root = 0.28 // and at the skin
#pragma parameter float droop = 0.35 // how far strands lean down
#pragma parameter float wind = 0.3 // and with the wind
#pragma parameter float comb = 0 // how far the tips lie over, as shares of the height
#pragma parameter float taper = 0.6 // 0 blunt, 1 cones
// Red how much of the height grows, green and blue which way it lies along u and v: half
// is upright. Without it the coat is even and `comb` turns it around the part's axis.
#pragma texture coat
// A strand style: the shape, thickness, spacing and colours of the strands and of the layers.
// With one, only `size`, `height`, `droop` and `wind` are read from the numbers above.
#pragma texture strand

// The way `lie` points along the picture, as a way along the skin. `CotangentFrame` cannot say it on a
// fin, which shows no more of the skin than one edge. There the hair keeps the share of its way that runs along that edge.
// `x` and `y` are how the picture's place moves from pixel to pixel.
vec3 CoatWay(Shell k, vec2 x, vec2 y, vec2 lie) {
	float turned = x.x * y.y - y.x * x.y;
	if (abs(turned) > 0.01 * (dot(x, x) + dot(y, y))) {
		vec3 u = (k.Across[0] * y.y - k.Across[1] * x.y) * sign(turned);
		vec3 v = (k.Across[1] * x.x - k.Across[0] * y.x) * sign(turned);
		return u * (lie.x / max(length(u), 1e-20)) + v * (lie.y / max(length(v), 1e-20));
	}
	bool wide = dot(x, x) > dot(y, y);
	vec2 edge = wide ? x : y;
	vec3 along = wide ? k.Across[0] : k.Across[1];
	return along * (dot(lie, edge) / max(length(edge) * length(along), 1e-20));
}

// The way in the coat picture, as the mean of a few texels: eight bits are too coarse for a line drawn along it.
vec2 CoatLie(vec2 uv, vec2 x, vec2 y) {
	vec2 reach = 1.5 / vec2(textureSize(coat, 0)), lie = vec2(0.0);
	for (int index = 0; index < 4; index++) lie += textureGrad(coat, uv + reach * (vec2(index & 1, index >> 1) * 2.0 - 1.0), x, y).gb;
	return lie * 0.5 - 1.0;
}

void Vertex(inout VertexInput v) {
	float stir = sin(v.Time * 2.1 + dot(v.Position, vec3(1.3, 0.7, 1.7))) * 0.35 + 0.75;
	GrowShell(v, height * size, vec3(0.0, -droop, 0.0) + v.Wind * 0.1 * wind * stir);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Shell k = ReadShell(i);
	vec3 over = cross(vec3(0.0, 1.0, 0.0), k.N);
	float grown = 1.0;
	mat3 along = CotangentFrame(k.N, k.P, i.UV);
	vec2 x = dFdx(i.UV), y = dFdy(i.UV);
	float pixel = length(vec2(x.x, y.x));
	vec4 map = vec4(1.0, 0.5, 0.5, 1.0);
	if (coatBound()) map = texture(coat, i.UV), grown = map.r;
	DefaultSurface(i, o);
	// Here nothing asks the neighbours of a pixel any more, so it may end.
	float drawn = strandBound() ? texelFetch(strand, ivec2(11, 0), 0).z : 0.0;
	bool combed = drawn > 0.0 && (coatBound() || texelFetch(strand, ivec2(10, 0), 0).z < 0.5) && texelFetch(strand, ivec2(4, 0), 0).x > 0.0;
	if (combed && drawn >= 1.0 && ShellHidden(k, grown)) discard;
	if (coatBound()) over = CoatWay(k, x, y, drawn > 0.0 ? CoatLie(i.UV, x, y) : map.gb * 2.0 - 1.0);

	ShellCoat fur;
	if (strandBound()) {
		// Strands that run down the picture are counted across it, not in metres.
		fur = ReadCoat(strand, k, over, !coatBound() && texelFetch(strand, ivec2(10, 0), 0).z >= 0.5 ? 1.0 : size);
	} else {
		fur = EvenCoat(strands / size);
		fur.RootWidth = thickness;
		fur.MiddleWidth = thickness * pow(0.5, clamp(taper, 0.05, 2.0));
		fur.Tufts = tufts / size;
		fur.Clump = clump;
		fur.Fill = fill;
		fur.Uneven = uneven;
		fur.Comb = over * comb * k.Height;
		fur.Tip = tip;
		fur.Shade = 1.0 - root;
	}
	fur.Length = grown;
	ShellStrand hair;
	// Lines are the ground of a coat that has them, and strands stand on it.
	bool lined = combed && length(fur.Comb) > 1e-6;
	if (lined && fur.Streaks > 1.5) hair = ReadCurves(k, fur);
	else if (lined) hair = ReadStreaks(k, fur);
	if (!lined || (!hair.Solid && fur.Streaks < 1.0)) {
		if (fur.Lying < 0.5) hair = ReadStrand(k, fur);
		else if (coatBound()) hair = ReadSleek(k, fur);
		else hair = ReadLying(k, fur, i.UV, pixel, along[0]);
	}
	if (!hair.Solid) discard;

	// Skin the coat leaves bare keeps the Material's own look.
	float seen = ShellSeen(k);
	float furred = smoothstep(0.02, 0.15, grown);
	o.Albedo *= mix(vec3(1.0), StrandColour(fur, hair, seen), furred);
	o.Roughness = mix(o.Roughness, mix(0.85, 0.35, fur.Shine), furred);
	o.Specular *= mix(1.0, mix(0.1, 0.93, fur.Shine), furred);
	o.Occlusion *= mix(1.0, mix(0.8, 0.35 + 0.65 * hair.Open, seen), furred);
	o.Normal = normalize(o.Normal + ShellToWorld(k, hair.Away) * seen * furred);
}
