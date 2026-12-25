// Foam as it lies on water: a skin that tears, whose holes grow and run together until only
// strings and blots of it are left.

#ifndef WATER_LACE_GLSL
#define WATER_LACE_GLSL

#include "water-micro-normal.glsl"

// Metres between the strings of the wide net and of the fine one that hangs in it.
const float LACE_WIDE = 0.42, LACE_FINE = 0.15;

// How white the water is at `place`, 0 to 1, where `cover` of it was put under foam. The
// foam thins with `cover`: at 1 there are a few holes, at a half about a third is white, and
// at a quarter a few torn strings are left.
//
// @param place Metres that move with the water, so that the net does.
// @param footprint Metres of the surface under one pixel.
// @param light The share of the light it sends back: foam is a heap of bubbles, brightest
// where it is thick, and grey in the dents and toward the edge of a hole.
float WaterLace(vec2 place, float cover, float footprint, out float light) {
	light = 1.0;
	if (cover <= 0.03) return 0.0;
	// What a pixel cannot show is as white as it is on the whole, and in patches as long as
	// it can show those.
	float patchy = mix(RippleNoise(place * 0.9, 0x4C414345u).x, 0.5, smoothstep(0.5, 2.0, footprint));
	float whole = 0.8 * smoothstep(0.1, 1.05, cover + 0.9 * (patchy - 0.5) * (1.0 - cover));
	float far = smoothstep(0.3, 1.0, footprint / LACE_WIDE);
	if (far >= 1.0) return whole;
	vec4 bends = RippleNoise(place * 2.3, 0x42454E44u), bent = RippleNoise(place * 7.0, 0x4C495454u);
	vec2 at = place + (bends.xy - 0.5) * 0.42 + (bent.xy - 0.5) * 0.1;
	// Each net is where a noise crosses its middle: lines that never have one width and end
	// anywhere. The fine one is turned, for the two must not share their squares.
	float wide = 1.0 - 1.6 * abs(2.0 * RippleNoise(at / LACE_WIDE, 0x57494445u).x - 1.0);
	vec2 turned = vec2(0.8 * at.x - 0.6 * at.y, 0.6 * at.x + 0.8 * at.y);
	float fine = 1.0 - 1.6 * abs(2.0 * RippleNoise(turned / LACE_FINE, 0x46494E45u).x - 1.0);
	float stands = 0.5 * wide + 0.27 * mix(fine, 0.35, smoothstep(0.3, 1.0, footprint / LACE_FINE)) +
				   0.45 * (patchy - 0.5) + 0.06 * (bent.z - 0.5);
	// Up close the edge of a hole is bubbles, not a drawn line, and thin strings fall apart.
	float near = 1.0 - smoothstep(0.01, 0.05, footprint), bubbles = 0.7;
	if (near > 0.0) {
		bubbles = mix(0.7, RippleNoise(place * 40.0, 0x42554242u).x, near);
		float froth = RippleNoise(turned * 17.0, 0x46524F54u).x;
		stands += 0.3 * (froth - 0.5) * near + 0.16 * (bubbles - mix(0.7, 0.5, near));
	}
	float tears = 0.95 - 0.95 * cover, soft = 0.05 + 2.5 * footprint;
	float net = smoothstep(tears - soft, tears + 1.6 * soft, stands);
	// Where it is about to tear it is a single layer of bubbles, and one sees through it.
	net *= mix(0.45, 1.0, smoothstep(0.0, 0.3, stands - tears)) * (0.8 + 0.2 * smoothstep(-0.2, 0.7, fine));
	float heaped = 0.5 * smoothstep(0.0, 0.8, stands - tears) + 0.25 * smoothstep(-0.4, 0.9, fine) +
				   0.25 * smoothstep(0.25, 0.75, bent.w);
	light = mix(0.35 + 0.65 * heaped, 0.8, far);
	// Bubbles make even the thick of it uneven.
	net *= 0.8 + 0.2 * bubbles;
	return mix(net, whole, far);
}

float WaterLace(vec2 place, float cover, float footprint) {
	float light;
	return WaterLace(place, cover, footprint, light);
}

#endif
