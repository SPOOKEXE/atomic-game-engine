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

void Vertex(inout VertexInput v) {
	float stir = sin(v.Time * 2.1 + dot(v.Position, vec3(1.3, 0.7, 1.7))) * 0.35 + 0.75;
	GrowShell(v, height * size, vec3(0.0, -droop, 0.0) + v.Wind * 0.1 * wind * stir);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Shell k = ReadShell(i);
	vec3 over = cross(vec3(0.0, 1.0, 0.0), k.N);
	float grown = 1.0;
	mat3 along = CotangentFrame(k.N, k.P, i.UV);
	float pixel = length(vec2(dFdx(i.UV.x), dFdy(i.UV.x)));
	if (coatBound()) {
		vec4 map = texture(coat, i.UV);
		grown = map.r;
		over = along * vec3(map.gb * 2.0 - 1.0, 0.0);
	}
	DefaultSurface(i, o);

	ShellCoat fur;
	if (strandBound()) {
		// Strands that run along the skin are counted across the picture, not in metres.
		fur = ReadCoat(strand, k, over, texelFetch(strand, ivec2(10, 0), 0).z >= 0.5 ? 1.0 : size);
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
	if (fur.Lying >= 0.5) hair = ReadLying(k, fur, i.UV, pixel, along[0]);
	else hair = ReadStrand(k, fur);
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
