// Fur, hair, wool, moss or spikes: the part drawn in thin layers, each a slice through a
// coat of tufts and strands. It takes its colour from the Material's own maps, so a
// picture or an image graph paints it.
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

void Vertex(inout VertexInput v) {
	float stir = sin(v.Time * 2.1 + dot(v.Position, vec3(1.3, 0.7, 1.7))) * 0.35 + 0.75;
	GrowShell(v, height * size, vec3(0.0, -droop, 0.0) + v.Wind * 0.1 * wind * stir);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Shell k = ReadShell(i);
	vec3 over = cross(vec3(0.0, 1.0, 0.0), k.N);
	float grown = 1.0;
	if (coatBound()) {
		vec4 map = texture(coat, i.UV);
		grown = map.r;
		mat3 along = CotangentFrame(k.N, k.P, i.UV);
		over = along * vec3(map.gb * 2.0 - 1.0, 0.0);
	}
	DefaultSurface(i, o);

	ShellCoat fur = EvenCoat(strands / size);
	fur.Thickness = thickness;
	fur.Taper = taper;
	fur.Tufts = tufts / size;
	fur.Clump = clump;
	fur.Fill = fill;
	fur.Uneven = uneven;
	fur.Length = grown;
	fur.Comb = over * comb * k.Height;
	ShellStrand strand = ReadStrand(k, fur);
	if (!strand.Solid) discard;

	// Skin the coat leaves bare keeps the Material's own look.
	float seen = ShellSeen(k);
	float furred = smoothstep(0.02, 0.15, grown);
	float shade = mix(root, 1.0, smoothstep(0.0, 0.75, strand.Open));
	vec3 worn = shade * mix(vec3(1.0), tip, smoothstep(0.45, 1.0, strand.Along));
	worn *= 1.0 + (strand.Random - 0.5) * 0.35 + (strand.TuftRandom - 0.5) * 0.25;
	vec3 mean = mix(vec3(root), tip, 0.55);
	o.Albedo *= mix(vec3(1.0), mix(mean, worn, seen), furred);
	o.Roughness = mix(o.Roughness, 0.7, furred);
	o.Specular *= mix(1.0, 0.35, furred);
	o.Occlusion *= mix(1.0, mix(0.8, 0.35 + 0.65 * strand.Open, seen), furred);
	o.Normal = normalize(o.Normal + ShellToWorld(k, strand.Away) * seen * furred);
}
