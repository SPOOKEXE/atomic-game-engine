--!strict
-- What the camera makes of the light: exposure, a shoulder that lets the open sky alone go nearly white, muted colour, a
-- glow round the sky, a little fall-off to the corners and grain. It stands in place of the engine's own tonemap.

return [[
#version 450
layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;
layout(set = 2, binding = 0) uniform sampler2D sceneImage;

const float EXPOSURE = 1.0;

float Hash(vec3 p) {
	p = fract(p * vec3(0.1031, 0.1030, 0.0973));
	p += dot(p, p.yzx + 33.33);
	return fract((p.x + p.y) * p.z);
}

float Luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

void main() {
	vec2 size = vec2(textureSize(sceneImage, 0));
	vec3 light = max(texture(sceneImage, inUv).rgb, vec3(0.0));
	float dither = Hash(vec3(gl_FragCoord.xy, 1.0));

	// The sky spreads over what stands before it. A spiral of few reads, turned from pixel to pixel; the grain hides
	// what is left of it.
	vec3 glow = vec3(0.0);
	float shape = size.x / size.y, turn = dither * 6.2832;
	for (int tap = 0; tap < 10; ++tap) {
		float reach = 0.055 * sqrt((float(tap) + dither) / 10.0);
		vec2 off = reach * vec2(cos(turn), sin(turn) * shape);
		turn += 2.39996;
		glow += max(min(texture(sceneImage, inUv + off).rgb, vec3(4.0)) - 0.55, vec3(0.0));
	}
	light += glow * (0.16 / 10.0);

	light *= EXPOSURE;
	vec2 out2 = (inUv - 0.5) * vec2(1.0, 0.8);
	light *= 1.0 - 0.9 * dot(out2, out2);

	// Muted in the darks, and cooler there than in the lights.
	float luma = Luma(light);
	light = mix(vec3(luma), light, mix(0.85, 1.0, smoothstep(0.01, 0.08, luma)));
	light *= mix(vec3(0.97, 1.0, 1.01), vec3(1.0, 1.0, 0.985), smoothstep(0.02, 0.12, luma));
	// The middle tones are lifted: what grows gets greener, while cloth, paint and tar stay a grey that leans to blue. The
	// blacks and the sky stay.
	float grows = smoothstep(0.10, 0.30, (max(light.r, light.g) - light.b) / max(luma, 1e-4));
	float middle = smoothstep(0.01, 0.05, luma) * (1.0 - smoothstep(0.1, 0.3, luma));
	light *= mix(vec3(1.0), mix(vec3(1.17, 1.24, 1.285), vec3(1.15, 1.25, 1.21), grows), middle);
	// Green leaves near by are a little richer, yellow ones muted, and what the haze has greyed stays grey.
	float leaf = smoothstep(0.08, 0.35, (light.g - light.b) / max(luma, 1e-4)) * (1.0 - smoothstep(0.92, 1.12, light.r / max(light.g, 1e-4)));
	luma = Luma(light);
	light = max(mix(vec3(luma), light, 1.0 + (0.15 * leaf - 0.2 * grows * (1.0 - leaf)) * (1.0 - smoothstep(0.25, 0.5, luma))), vec3(0.0));

	// Straight in the middle, a toe that keeps the cabin dark and a long shoulder.
	vec3 x = light;
	vec3 shown = (x * (2.2 * x + 0.035)) / (x * (2.05 * x + 0.85) + 0.12);
	shown = pow(clamp(shown, 0.0, 1.0), vec3(1.0 / 2.2)) * 0.932 + 0.009;
	// Only the open sky and its mirror in the road go on up to nearly white. The haze on the wood lies below this.
	shown += 0.11 * smoothstep(0.70, 0.82, Luma(shown));

	float grain = Hash(vec3(gl_FragCoord.xy, 7.0 + 911.0 * fract(luma * 97.0))) + dither - 1.0;
	shown += grain * 0.012;
	outColour = vec4(clamp(shown, 0.0, 1.0), 1.0);
}
]]
