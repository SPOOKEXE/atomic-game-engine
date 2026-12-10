// The `scene::SurfaceEffect` grades, shared by every program that draws
// graded content: mirror panes, parts, particles, field particles and clouds.
//
// `MirrorLookup` moves a texture coordinate before the fetch (only `Swirl`
// does) and `MirrorGrade` grades the colour after it. `ContentGrade` is the
// entry point for content that is not a pane.
#ifndef SURFACE_EFFECT_GLSL
#define SURFACE_EFFECT_GLSL

// The effect ordinals, which are `scene::SurfaceEffect`'s and are the format.
//
// **Spelled here as well as there, and that is the one duplication in this
// pair.** A shader cannot include a C++ header; what stops the two drifting is
// that the enum's own comment says the ordinals are on the wire and may only be
// appended to, and that the four below are checked by looking at a mirror.
#define EFFECT_NIGHT_VISION 1
#define EFFECT_THERMAL      2
#define EFFECT_CCTV         3
#define EFFECT_SWIRL        4

// A cheap hash, for the grain the two sensor effects want.
//
// Not a texture: a noise lookup would be a fourth sampler bound on every draw
// in the frame so that two mirrors can be grainy.
float MirrorNoise(vec2 at) {
	return fract(sin(dot(at, vec2(12.9898, 78.233))) * 43758.5453);
}

// Where a fragment reads the surface texture, once the effect has had its say.
//
// **Only `Swirl` moves texels**, so this is a branch that almost always falls
// through - and it has to be separate from the grade below because a warp
// happens before the fetch and a grade happens after it.
vec2 MirrorLookup(vec2 uv, float effect, float seconds) {
	if (effect < float(EFFECT_SWIRL) - 0.5) {
		return uv;
	}

	// About the middle of the pane, falling off to nothing at every edge. Time
	// changes the amount of twist instead of adding a rotation shared by every
	// texel, which keeps the pane's frame anchored to the world.
	vec2 centred = uv - 0.5;
	float radius = length(centred);
	vec2 edgeDistance = min(uv, vec2(1.0) - uv);
	float boundary = smoothstep(0.0, 0.30, min(edgeDistance.x, edgeDistance.y));
	float centre = 1.0 - smoothstep(0.08, 0.72, radius);
	float twist = boundary * centre * (2.6 + sin(seconds * 0.55) * 0.65);

	float sine = sin(twist);
	float cosine = cos(twist);
	vec2 turned = vec2(
		centred.x * cosine - centred.y * sine,
		centred.x * sine + centred.y * cosine
	);
	return clamp(turned + 0.5, vec2(0.0), vec2(1.0));
}

// The heat ramp `Thermal` reads luminance through.
//
// Five stops, black through red, orange and yellow to white. Purple reads as a
// missing-texture diagnostic in this engine, so it is a poor colour for a heat
// range even though some false-colour palettes use it.
vec3 ThermalRamp(float level) {
	if (level < 0.12) {
		return mix(vec3(0.0), vec3(0.35, 0.0, 0.0), smoothstep(0.0, 0.12, level));
	}
	if (level < 0.32) {
		return mix(
			vec3(0.35, 0.0, 0.0), vec3(0.92, 0.08, 0.0), smoothstep(0.12, 0.32, level)
		);
	}
	if (level < 0.54) {
		return mix(
			vec3(0.92, 0.08, 0.0), vec3(1.0, 0.48, 0.0), smoothstep(0.32, 0.54, level)
		);
	}
	if (level < 0.78) {
		return mix(
			vec3(1.0, 0.48, 0.0), vec3(1.0, 0.90, 0.04), smoothstep(0.54, 0.78, level)
		);
	}
	return mix(vec3(1.0, 0.90, 0.04), vec3(1.0), smoothstep(0.78, 1.0, level));
}

float MirrorVignette(float edge, float inner, float outer) {
	return 1.0 - smoothstep(inner, outer, edge);
}

// What the pane shows, once the sampled image has been graded.
//
// **A grade over an image that is already rendered**, which is the whole reason
// these are affordable: the surface pass draws the world exactly as it would
// have, and every effect here is a handful of instructions on the fragment that
// samples it.
vec3 GradeAt(vec3 image, vec2 uv, float edge, float effect, float seconds) {
	float level = dot(image, vec3(0.2126, 0.7152, 0.0722));

	if (effect < float(EFFECT_NIGHT_VISION) + 0.5) {
		// Night vision: an intensifier, so the gain comes first and the tint
		// second. Lifted, because the point of one is that a dark scene stops
		// being dark - but not as hard as an intensifier really does. A gain
		// that saturated the mid-tones made a lit room a flat green rectangle,
		// which is a filter rather than a picture: what makes this read as a
		// scope is that the shapes survive it.
		float gained = max(1.0 - exp(-max(level, 0.0) * 5.5), 0.07);

		// Grain that moves. A still grain reads as dirt on the glass.
		float grain = MirrorNoise(uv * 640.0 + seconds * 37.0);
		gained = clamp(gained + (grain - 0.5) * 0.08, 0.0, 1.0);

		float lines = 0.94 + 0.06 * sin(uv.y * 900.0);
		float vignette = mix(0.38, 1.0, MirrorVignette(edge, 0.34, 0.70));
		return vec3(gained * 0.18, gained, gained * 0.30) * lines * vignette;
	}

	if (effect < float(EFFECT_THERMAL) + 0.5) {
		// Thermal: luminance stands in for temperature, which is a lie an
		// engine with no thermal model cannot avoid - `scene::SurfaceEffect`
		// says so rather than implying otherwise. It reads right because bright
		// things in a lit scene usually are the hot ones.
		float temperature = pow(clamp(level * 1.8, 0.0, 1.0), 0.62);
		return ThermalRamp(temperature);
	}

	if (effect < float(EFFECT_CCTV) + 0.5) {
		// A security camera: grey, contrast-crushed, scanlined, and with a
		// bright band rolling down it. The band is what makes it read as a
		// *feed* rather than as a black-and-white photograph.
		float grey = clamp((level - 0.5) * 1.35 + 0.5, 0.0, 1.0);

		float lines = 0.82 + 0.18 * sin(uv.y * 620.0);
		float grain = MirrorNoise(uv * 380.0 + seconds * 53.0);
		float band = 1.0 - smoothstep(0.0, 0.10, abs(fract(uv.y + seconds * 0.22) - 0.5));
		float vignette = mix(0.45, 1.0, MirrorVignette(edge, 0.36, 0.72));

		float value = clamp(grey * lines + (grain - 0.5) * 0.07 + band * 0.16, 0.0, 1.0);

		// Faintly warm rather than neutral, which is what a cheap sensor's
		// white balance does and what stops this looking like a greyscale
		// filter.
		return vec3(value * 1.02, value, value * 0.94) * vignette;
	}

	// Swirl grades nothing. The warp already happened, in `MirrorLookup`.
	return image;
}

// A pane's grade: `GradeAt` with the vignette about the pane's middle.
vec3 MirrorGrade(vec3 image, vec2 uv, float effect, float seconds) {
	// Distance from the middle, which three of the four want for a vignette. A
	// sensor image that reached the corners as brightly as the centre is the
	// one thing that stops any of these reading as a screen.
	float edge = length(uv - 0.5);
	return GradeAt(image, uv, edge, effect, seconds);
}

// The grade a part row carries, in bits 24 to 26 of its packed appearance.
float ContentEffectOf(uint appearance) {
	return float((appearance >> 24u) & 0x7u);
}

// A fragment's pixel in the picture being drawn. A capture drawn into a cell
// of an atlas page carries the cell's corner in `Mirror.w` as x + y * 4096
// (exact in fp32 up to a 4096 page), so screen-space patterns and fetches
// land where they would in a texture of the capture's own; zero elsewhere.
vec2 CapturePixel(vec2 fragment, float origin) {
	float y = floor(origin / 4096.0);
	return fragment - vec2(origin - y * 4096.0, y);
}

// Grades content's own final colour at a fragment. Scanlines and grain run in
// screen space, at the density a pane has on a 1080-line screen, so every
// graded part, particle and cloud in a frame lines up. Content has no frame of
// its own, so there is no vignette. Swirl grades nothing; content that samples
// a texture warps its coordinate with `MirrorLookup` instead.
vec3 ContentGrade(vec3 colour, vec2 fragment, float effect, float seconds) {
	return effect > 0.5 ? GradeAt(colour, fragment / 1080.0, 0.0, effect, seconds) : colour;
}

#endif
