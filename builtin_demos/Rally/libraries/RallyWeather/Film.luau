--!strict
-- What the camera makes of the light: exposure, a shoulder that lets the open sky alone go nearly white, muted colour, a
-- glow round the sky, a little fall-off to the corners and grain. A lens draws all of it a hair soft, most in the corners, and
-- the colours softer than the light, as in any film from a camera; that also rounds the steps on the edges of the car. From the
-- seat the cabin is the sharpest part. It stands in place of the engine's own tonemap.

return [[
#version 450
layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;
layout(set = 2, binding = 0) uniform sampler2D sceneImage;

// Set for the wood, not for the sky: leaves and tar get the light they have in a real camera, the open sky burns out. The
// cabin has its own light, and RallyCockpit takes this factor out of it again.
const float EXPOSURE = 1.5;
// How soft the cabin is from the driver's eye, in pixels of a picture 1080 high, in place of what the lens does elsewhere: its
// screws, notes and cloth are the sharpest things in the picture.
const float NEAR = 0.3;
// How much further apart the lit and the dark side of things in the cabin lie, from a middle grey this light, 0 for no change.
// Without it cloth, gloves and dash share one thin grey. What is lighter than a glove in the light of the glass stays.
const float LIT = 0.25, UNLIT = 0.21, CABIN_GREY = 0.16;
// The lens and the sensor, 1 for all of it and 0 for a picture without them.
const float LENS = 1.0;
// How far the light spreads in the middle and in the corners, and the colours everywhere, in pixels of a picture 1080 high.
const float SOFT = 0.4, CORNER = 1.9, COLOURS = 2.2;
// How far the brightest parts go up to white, 0 for a flat light grey.
const float WHITE = 1.0;
// The grain, in steps of 255 where it is strongest: in the middle greys, a third of it in the black and in the burnt sky. Tar,
// spray and haze need it, without it their large quiet faces look painted, but much of it lies on haze and blur like a layer of
// its own. The dark plain faces of the cabin take more. COLOUR is the part of it that differs in hue.
const float GRAIN = 2.8, GRAIN_CABIN = 4.0, COLOUR = 0.35;
// How far the camera draws edges sharper than the lens left them.
const float EDGE = 0.45;
// How light the deepest black is: no sensor sees none.
const float BLACK = 0.012;

float Hash(vec3 p) {
	p = fract(p * vec3(0.1031, 0.1030, 0.0973));
	p += dot(p, p.yzx + 33.33);
	return fract((p.x + p.y) * p.z);
}

float Luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

// Whether this place is in the cabin, seen from the seat, 0 to 1. The pass is told neither the view nor the depth, but only from
// the seat is the whole foot of the picture black (wet tar under dark trees is twice as light), and there the cabin always
// lies in one place. The places looked at lie between the sleeves.
float Cabin(vec2 uv) {
	float low = smoothstep(0.52, 0.60, uv.y);
	if (low <= 0.0) return 0.0;
	const vec4 FOOT = vec4(0.10, 0.42, 0.62, 0.98);
	float foot = 0.0;
	for (int k = 0; k < 4; ++k) foot = max(foot, Luma(textureLod(sceneImage, vec2(FOOT[k], 0.985), 0.0).rgb));
	return low * (1.0 - smoothstep(0.006, 0.012, foot));
}

void main() {
	vec2 size = vec2(textureSize(sceneImage, 0));
	vec3 light = max(texture(sceneImage, inUv).rgb, vec3(0.0));
	float centre = Luma(light);
	float cabin = Cabin(inUv);
	if (LENS > 0.0) {
		// Five reads for the light, four more further out for the colours alone.
		vec2 corner = (inUv - 0.5) * vec2(1.0, 0.8);
		vec2 soft = LENS * mix(mix(SOFT, CORNER, min(dot(corner, corner) / 0.41, 1.0)), NEAR, cabin) / 1080.0 * vec2(size.y / size.x, 1.0);
		vec2 a = vec2(0.92, 0.38) * soft, b = vec2(-0.38, 0.92) * soft, c = 0.7 * LENS * COLOURS / 1080.0 * vec2(size.y / size.x, 1.0);
		light += texture(sceneImage, inUv + a).rgb + texture(sceneImage, inUv - a).rgb + texture(sceneImage, inUv + b).rgb + texture(sceneImage, inUv - b).rgb;
		light = max(light, vec3(0.0)) / 5.0;
		vec3 wide = light + texture(sceneImage, inUv + c).rgb + texture(sceneImage, inUv - c).rgb;
		c.x = -c.x;
		wide = max(wide + texture(sceneImage, inUv + c).rgb + texture(sceneImage, inUv - c).rgb, vec3(0.0)) / 5.0;
		// Against the wider surroundings, and little at a time: the edge of the sky must not get a line round it.
		float fine = clamp(centre / max(Luma(wide), 1e-4), 0.6, 1.5);
		light = wide * min(Luma(light) / max(Luma(wide), 1e-5), 4.0) * mix(1.0, fine, EDGE);
	}
	float dither = Hash(vec3(gl_FragCoord.xy, 1.0));

	// The sky spreads over what stands before it. A spiral of few reads, turned from pixel to pixel; the grain hides
	// what is left of it. Only what is bright in blue as well is sky: a small bright thing of another colour, such as the
	// yellow mark on the wheel, is met by one read in a hundred and strews specks of its colour over the dark round it.
	// A pixel takes its turn from one of four points about it, a dozen pixels apart and with six turns each. So neighbours
	// read the same places, which the card then has at hand; a turn for every pixel is almost three times as dear.
	vec3 glow = vec3(0.0);
	vec3 roll = vec3(dither, Hash(vec3(gl_FragCoord.xy, 2.0)), Hash(vec3(gl_FragCoord.xy, 3.0)));
	vec2 node = floor(gl_FragCoord.xy / 12.0 + roll.xy);
	float turned = Hash(vec3(node, 11.0 + floor(roll.z * 6.0)));
	float shape = size.x / size.y, turn = turned * 6.2832;
	for (int tap = 0; tap < 10; ++tap) {
		float reach = 0.055 * sqrt((float(tap) + turned) / 10.0);
		vec2 off = reach * vec2(cos(turn), sin(turn) * shape);
		turn += 2.39996;
		vec3 there = min(textureLod(sceneImage, node * 12.0 / size + off, 0.0).rgb, vec3(4.0));
		glow += max(there - 0.55, vec3(0.0)) * smoothstep(0.30, 0.55, there.b);
	}
	light += glow * (mix(0.16, 0.22, LENS) / 10.0);

	light *= EXPOSURE;
	vec2 out2 = (inUv - 0.5) * vec2(1.0, 0.8);
	light *= 1.0 - 0.9 * dot(out2, out2);

	// Muted in the darks, and cooler there than in the lights.
	float luma = Luma(light);
	light = mix(vec3(luma), light, mix(0.85, 1.0, smoothstep(0.01, 0.08, luma)));
	// Under wet wood all of it leans a little to green.
	light *= mix(vec3(0.955, 1.01, 0.985), vec3(0.965, 1.01, 0.965), smoothstep(0.02, 0.12, luma));
	light *= mix(vec3(1.0), vec3(0.975, 1.0, 1.01), LENS * smoothstep(0.25, 0.6, luma));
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
	float shownLuma = Luma(shown);
	shown += mix(0.13, 0.04, LENS) * smoothstep(0.66, 0.90, shownLuma);
	shown += LENS * BLACK * pow(1.0 - min(shownLuma, 1.0), 4.0);
	// What is bright, the open sky, its mirror in the road and the spray, goes on up to near white and loses its colour there,
	// as in a camera set for the wood. What is darker than 0.4 stays.
	float bright = Luma(shown), up = bright + WHITE * 0.21 * pow(smoothstep(0.40, 0.87, bright), 0.9);
	shown = mix(shown * (up / max(bright, 1e-3)), vec3(up), WHITE * clamp((up - 0.86) / 0.10, 0.0, 1.0));

	float cloth = Luma(shown);
	up = cloth < CABIN_GREY ? cloth * (1.0 - UNLIT * (1.0 - cloth / CABIN_GREY)) : cloth + LIT * (cloth - CABIN_GREY) * (1.0 - smoothstep(0.35, 0.70, cloth));
	shown *= mix(1.0, up / max(cloth, 1e-3), cabin);

	float grain = Hash(vec3(gl_FragCoord.xy, 7.0 + 911.0 * fract(luma * 97.0))) + dither - 1.0;
	if (LENS > 0.0) {
		// Grain a little larger than a pixel, new in each picture: the seed is what one place shows, and that never stays.
		float seed = fract(dot(textureLod(sceneImage, vec2(0.37, 0.41), 0.0).rgb, vec3(911.0, 577.0, 353.0)));
		vec2 at = gl_FragCoord.xy / 1.5, cell = floor(at), part = smoothstep(0.0, 1.0, at - cell);
		float top = mix(Hash(vec3(cell, seed * 97.0)), Hash(vec3(cell + vec2(1.0, 0.0), seed * 97.0)), part.x);
		float foot = mix(Hash(vec3(cell + vec2(0.0, 1.0), seed * 97.0)), Hash(vec3(cell + vec2(1.0, 1.0), seed * 97.0)), part.x);
		float coarse = (mix(top, foot, part.y) - 0.5) * 5.0;
		vec2 blot = floor(gl_FragCoord.xy / 2.0);
		float warm = Hash(vec3(blot, seed * 131.0)) - 0.5, green = Hash(vec3(blot, seed * 173.0 + 5.0)) - 0.5;
		float much = clamp(shownLuma, 0.0, 1.0);
		much = mix(GRAIN, GRAIN_CABIN, cabin) * (0.35 + 1.3 * sqrt(much) * pow(1.0 - much, 0.7));
		// The finest part only hides the steps between two greys.
		shown += LENS * (much * (coarse + COLOUR * 3.0 * vec3(warm, green, -warm - green)) + 0.6 * grain) / 255.0;
	} else shown += grain * 0.012;
	outColour = vec4(clamp(shown, 0.0, 1.0), 1.0);
}
]]
