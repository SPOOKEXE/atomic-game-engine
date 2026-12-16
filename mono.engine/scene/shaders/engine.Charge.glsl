// Electricity crackling around the silhouette of a dark body.
#include "engine/look"
#pragma parameter float size = 1 // metres: about the part's radius
#pragma parameter vec3 colour = 1, 0.72, 0.12
#pragma parameter float reach = 0.34
#pragma parameter vec3 body = 0.045, 0.045, 0.045
#pragma parameter float speed = 1

void Vertex(inout VertexInput v) {
	Inflate(v, reach * size);
	PassObjectSpace(v);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, size);
	if (dot(k.N, k.V) < 0.0) discard;
	float out_ = LookClearance(k, reach);
	vec2 at = LookSprite(k);
	float turn = atan(at.y, at.x) / 6.2831853 + 0.5;
	float beat = floor(i.Time * speed * 9.0);
	// Saw teeth of uneven width and height around the edge.
	float jag = 0.0;
	for (int layer = 0; layer < 2; layer++) {
		float teeth = layer == 0 ? 17.0 : 41.0;
		float tooth = turn * teeth;
		float id = floor(tooth);
		float from = LookHash(vec3(id, beat, float(layer)));
		float to = LookHash(vec3(mod(id + 1.0, teeth), beat, float(layer)));
		float peak = 0.2 + 0.6 * LookHash(vec3(id, beat, 9.0));
		float f = fract(tooth);
		float ramp = f < peak ? f / peak : (1.0 - f) / (1.0 - peak);
		jag += (mix(from, to, f) * 0.3 + ramp * from * 0.7) * (layer == 0 ? 0.6 : 0.3);
	}
	float edge = LookFlatEdge(k, i);
	if (k.Bend < 0.05) out_ = edge < reach * 0.5 ? (reach * 0.5 - edge) / reach : -1.0;
	float inner = 0.12 * (jag - 0.3);
	if (out_ > inner && out_ < 0.12 + jag * 0.85) {
		float core = smoothstep(0.1 + jag * 0.55, 0.02, out_);
		LookUnlit(o, mix(colour * 1.5, vec3(2.2, 1.9, 1.0), core));
		return;
	}
	if (out_ > 0.0) {
		// The haze needs a part that blends.
		if (inColour.a > 0.995) discard;
		LookUnlit(o, colour * 1.2);
		LookCover(k, o, 0.22 * exp(-out_ * 2.0));
		return;
	}
	o.Albedo = body;
	float rim = pow(1.0 - clamp(dot(k.N, k.V), 0.0, 1.0), 3.0);
	float arc = abs(LookNoise(k.P * 4.0 + beat * 3.1) - 0.5);
	o.Emissive = colour * (rim * 0.5 + smoothstep(0.012, 0.004, arc) * step(0.55, LookNoise(k.P * 2.0 - beat)) * 3.0);
}
