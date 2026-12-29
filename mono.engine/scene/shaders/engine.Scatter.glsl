// Biomes over anything: grass, broad leaves, flowers, mushrooms, moss cushions and leaves that
// lie like shingles, all cut out of thin layers of the part. The texture `scatter` holds a stack
// of biomes and their plants as text, see `docs/engine/SCATTER.md`. Studio's Biome Editor makes it.
#include "engine/shell"
#include "engine/scatter"
#pragma shells 48 height size
#pragma points size world // the engine finds the plants ahead
#pragma parameter float size = 1 // metres: every length of the stack is a share of it
#pragma parameter float height = 0.25 // how tall the tallest plant is, in sizes
#pragma parameter float wind = 0.3
#pragma parameter float world = 0 // 1 lays the biomes over the world, so parts side by side join
#pragma texture scatter
// Four by four pictures of leaves, petals and caps: a leaf runs from its root at the left to its
// end at the right, and where the alpha is under a half it has holes.
#pragma texture pictures

void Vertex(inout VertexInput v) {
	vec3 skin = v.Position, normal = v.Normal;
	float stir = sin(v.Time * 1.9 + dot(v.Position, vec3(1.1, 0.7, 1.4))) * 0.5 + 0.6;
	GrowShell(v, height * size, v.Wind * 0.04 * wind * stir);
	if (world > 0.5) {
		v.Attribute[0].xyz = skin;
		v.Attribute[1].xyz = normal;
	}
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Shell k = ReadShell(i);
	// A plant is its own colour, and most of a slice is thrown away.
	if (!surfacePoint && k.S <= 1e-4) DefaultSurface(i, o);
	if (!surfacePoint && !scatterBound()) {
		if (k.S > 1e-4) discard;
		return;
	}
	float up = normalize(i.Normal).y;
	// `surfacePoint` is known when a program is made: one is for plants alone and has no search. Its
	// two textures are the pictures the engine baked of them.
	surfaceFarther = i.Attributes[1].w;
	Scattered found = surfacePoint
		? ReadScatterPoint(scatter, pictures, k, i.Attributes[2], i.Attributes[3], surfaceFarther)
		: ReadScatter(scatter, pictures, picturesBound(), k, size, 0.0, up, ScatterPointed());
	if (!surfacePoint) surfaceFarther = 0.0;
	if (found.Hit) {
		o.Albedo = found.Colour * mix(0.45, 1.0, found.Open);
		o.Roughness = mix(0.85, 0.3, found.Shine);
		o.Specular = mix(0.15, 0.9, found.Shine);
		o.Metalness = 0.0;
		o.Occlusion = 0.25 + 0.75 * found.Open;
		o.Normal = normalize(normalize(i.Normal) + ShellToWorld(k, found.Away));
		return;
	}
	if (k.S > 1e-4) discard;
	o.Albedo = mix(o.Albedo, found.Ground.rgb, found.Ground.a) * mix(0.5, 1.0, found.Open);
	o.Specular *= 1.0 - 0.8 * found.Ground.a; // earth and moss do not shine
	o.Occlusion *= 0.3 + 0.7 * found.Open;
}
