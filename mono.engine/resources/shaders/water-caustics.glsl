// The net of light that waves focus on what lies under water, from the tile
// `water-caustics.vert` draws.
//
// Before this, declare the uniform blocks `view` and `body`, and the sampler `causticsImage`.

#ifndef WATER_CAUSTICS_GLSL
#define WATER_CAUSTICS_GLSL

// Metres of the tile where the water is a metre deep.
const float CAUSTICS_METRES = 3.2;
// Metres of water that take two thirds of the net away: light is scattered on its way.
const float CAUSTICS_DEEP = 9.0;
// How far a metre of water spreads each thread, in metres. The sun is a disc and not a point,
// and ripples too small for the tile add to what that alone would do.
const float CAUSTICS_SOFT = 0.015;

// Light on `place` as a share of what flat water would leave there: 1 on average, more on the
// net and less between its threads.
//
// @param depth Metres of water straight up from `place`.
// @param facing The way the ground faces there.
// @param sunlight The sun's light that reaches it, zero in the shade.
vec3 WaterCaustics(vec3 place, float depth, vec3 facing, vec3 sunlight, vec3 toSun) {
	// Where the light went in.
	vec3 down = refract(-toSun, vec3(0.0, 1.0, 0.0), 1.0 / 1.333);
	vec2 entered = place.xz - down.xz / min(down.y, -0.1) * depth;
	vec2 right = dFdx(entered), below = dFdy(entered);
	// Close to the eye a pixel is finer than the net is sharp.
	float soft = CAUSTICS_SOFT * depth;
	right *= max(soft / max(length(right), 1e-6), 1.0);
	below *= max(soft / max(length(below), 1e-6), 1.0);
	// Water without ripples is a flat pane.
	float strength = body.Row.Drying.w * min(body.Row.Look.z * 2.0, 1.0) * smoothstep(0.02, 0.3, depth) *
					 exp(-depth / CAUSTICS_DEEP) * smoothstep(0.03, 0.25, toSun.y);
	if (strength <= 0.003) return vec3(1.0);

	// Longer waves focus deeper, so the net is wider there. Two sizes of it cross over.
	float size = 0.6 * log2(clamp(depth, 0.15, 60.0)), whole = floor(size);
	vec3 net = vec3(0.0);
	for (int index = 0; index < 2; index++) {
		float each = whole + float(index);
		float share = smoothstep(0.25, 0.75, size - whole);
		// Each size is turned on its own, so no two tiles of them line up.
		float turn = each * 2.4;
		mat2 turned = mat2(cos(turn), sin(turn), -sin(turn), cos(turn)) / (CAUSTICS_METRES * exp2(each));
		net += textureGrad(causticsImage, turned * entered, turned * right, turned * below).rgb *
			   (index == 0 ? 1.0 - share : share);
	}
	// The sun's part of the light there. The sky comes in from everywhere and makes no net.
	vec3 direct = sunlight * max(dot(facing, toSun), 0.0);
	vec3 part = direct / max(direct + view.Row.Ambient.rgb, vec3(1e-4));
	return max(1.0 + part * strength * (min(net, vec3(8.0)) - 1.0), vec3(0.0));
}

#endif
