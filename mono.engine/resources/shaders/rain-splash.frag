#version 450

// A splash's crown (a handful of droplets on rising, spreading arcs) or its
// ripple ring (a thin ring growing and fading), in the sky's light, premultiplied.

layout(location = 0) in vec2 inCorner;
layout(location = 1) flat in vec2 inKindAge;
layout(location = 2) in vec3 inWorldPosition;

layout(location = 0) out vec4 outColour;

layout(set = 3, binding = 0) uniform Material {
	// rgb what lights the water, a the overall opacity.
	vec4 Light;
} material;

void main() {
	float age = clamp(inKindAge.y, 0.0, 1.0);
	float alpha = 0.0;
	if (inKindAge.x < 0.5) {
		// Five droplets thrown out and up, falling back as the crown dies.
		vec2 p = vec2(inCorner.x, inCorner.y * 0.5 + 0.5);
		for (int drop = 0; drop < 5; drop++) {
			float side = (float(drop) - 2.0) / 2.0;
			vec2 at = vec2(side * age * 0.9, (1.0 - side * side * 0.5) * 4.0 * age * (1.0 - age) * 0.9);
			float d = length(p - at);
			alpha = max(alpha, 1.0 - smoothstep(0.06, 0.12, d));
		}
		alpha *= 1.0 - age;
	} else {
		float radius = sqrt(age);
		float d = length(inCorner);
		alpha = (1.0 - smoothstep(0.0, 0.08, abs(d - radius))) * (1.0 - age) * 0.6;
	}
	alpha *= material.Light.a;
	if (alpha <= 0.002) discard;
	outColour = vec4(material.Light.rgb * alpha, alpha);
}
