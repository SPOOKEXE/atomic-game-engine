#version 450
#extension GL_GOOGLE_include_directive : require

// One water pixel, from above or from below.
//
// The scene drawn so far is copied before this runs, colour and linear depth, so
// the water bends and absorbs what is behind it, mirrors what is beside it, and
// foams where its bed is close. It writes its own depth over the scene's: sky,
// fog, particles and lenses after it treat it as the solid thing they see.

#include "projection.glsl"
#include "engine-noise.glsl"
#include "directional-shadow.glsl"
#include "water-common.glsl"
#include "water-micro-normal.glsl"

layout(location = 0) in vec3 inWorld;
layout(location = 1) in vec2 inRest;
layout(location = 2) in vec4 inFlow;
layout(location = 3) in vec3 inWater;
layout(location = 4) in vec3 inNormal;

// Alpha is how much of it covers the water a river has run into.
layout(location = 0) out vec4 outColour;
layout(location = 1) out float outDepth;

layout(set = 2, binding = 0) uniform sampler2D sceneImage;
layout(set = 2, binding = 1) uniform sampler2D sceneDepth;
layout(set = 2, binding = 2) uniform sampler2D environmentImage;
layout(set = 2, binding = 3) uniform sampler2D shadowImage;

layout(set = 3, binding = 0) uniform View {
	WaterView Row;
} view;
layout(set = 3, binding = 1) uniform Body {
	WaterBodyRow Row;
} body;
layout(set = 3, binding = 2) uniform Waves {
	WaterWaveRow Row[WATER_MAXIMUM_WAVES];
} waves;
layout(set = 3, binding = 3) uniform Wakes {
	WaterWake Row[WATER_MAXIMUM_WAKES];
} wakes;

#define WATER_WAVE(index) WaterWave(waves.Row[index].Shape, waves.Row[index].Motion)
#include "engine-water.glsl"

// Light bends by this much between air and water.
const float WATER_INDEX = 1.333;
// Half the angle of the wedge a body leaves behind it, whatever its speed: a
// wake's arms stand at the arcsine of a third.
const float WAKE_SLOPE = 0.3535534;
// The furthest any solid is taken to be behind the water, in metres.
const float DEEPEST = 400.0;
// Steps a mirrored ray takes over the picture, each 1.4 times the last.
const int REFLECTED_STEPS = 20;
// How steeply a mirrored ray climbs before what it meets is taken at its word.
const float REFLECTED_RISE = 0.06;

float AxialDepth(vec3 world) {
	return dot(view.Row.CameraDepth, vec4(world, 1.0));
}

vec2 ScreenUv(vec3 world) {
	vec4 clip = view.Row.ViewProjection * vec4(world, 1.0);
	vec2 ndc = clip.xy / max(clip.w, 1e-6);
	return vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
}

float SceneDepthAt(vec2 uv) {
	return textureLod(sceneDepth, uv, 0.0).r;
}

vec3 SkyAlong(vec3 direction) {
	if (view.Row.Images.x < 0.5) return view.Row.Ambient.rgb * mix(1.0, 1.6, clamp(direction.y, 0.0, 1.0));
	// The sky pass's equirect lookup.
	vec2 uv = vec2(atan(direction.x, direction.z) / 6.2831853 + 0.5,
		asin(clamp(direction.y, -1.0, 1.0)) / -3.14159265 + 0.5);
	return textureLod(environmentImage, uv, 0.0).rgb;
}

// What a ray leaving the water meets on screen, over the sky it meets otherwise.
// How sure it is runs smoothly to nothing wherever the picture has no answer, so
// two pixels side by side never switch between the two.
vec3 ReflectedAlong(vec3 from, vec3 ray, float distance) {
	// A wave's back turns the ray down into the next wave, which mirrors much the
	// same sky. Nothing on the shore is down there.
	vec3 lifted = normalize(vec3(ray.x, max(abs(ray.y), 0.004), ray.z));
	vec3 sky = SkyAlong(lifted);
	float up = smoothstep(0.0, REFLECTED_RISE, ray.y);
	if (up <= 0.0) return sky;
	float reach = 0.15 + distance * 0.01;
	float before = 0.0;
	for (int index = 0; index < REFLECTED_STEPS; index++) {
		float travelled = before + reach;
		vec3 at = from + lifted * travelled;
		float axial = AxialDepth(at);
		if (axial <= view.Row.Screen.w) break;
		vec2 uv = ScreenUv(at);
		if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) break;
		float solid = SceneDepthAt(uv);
		// A long last step can pass the far plane, which is still open sky.
		if (solid < axial && solid < view.Row.Screen.z * 0.99) {
			// Halve the last step to find where it went behind.
			float near = before, far = travelled;
			for (int turn = 0; turn < 5; turn++) {
				float middle = (near + far) * 0.5;
				vec3 place = from + lifted * middle;
				if (SceneDepthAt(ScreenUv(place)) < AxialDepth(place)) far = middle;
				else near = middle;
			}
			vec3 place = from + lifted * far;
			uv = ScreenUv(place);
			// Further behind than a step is the gap under something, not a face.
			float gap = (AxialDepth(place) - SceneDepthAt(uv)) / (reach * 0.5 + 0.3);
			if (gap < 1.0) {
				vec2 edge = min(uv, 1.0 - uv);
				float sure = up * smoothstep(0.0, 0.12, min(edge.x, edge.y)) * (1.0 - smoothstep(0.5, 1.0, gap));
				// A solid under the surface is seen through it, not in it.
				sure *= smoothstep(-0.05, 0.05, place.y - from.y);
				return mix(sky, textureLod(sceneImage, uv, 0.0).rgb, sure);
			}
		}
		before = travelled;
		reach *= 1.4;
	}
	return sky;
}

// What the slopes inside one pixel mirror between them. `spread` is how far those
// slopes stray, as a standard deviation: a pixel far off holds whole ripples, and
// they draw a reflection out up and down.
vec3 Reflected(vec3 from, vec3 mirror, float distance, float spread) {
	vec3 total = vec3(0.0);
	for (int index = 0; index < 4; index++) {
		// The middles of four equal shares of the slopes. A slope turns a ray twice as far.
		float share = index == 0 ? -1.15 : index == 1 ? -0.32 : index == 2 ? 0.32 : 1.15;
		total += ReflectedAlong(from, normalize(mirror + vec3(0.0, share * spread * 2.0, 0.0)), distance);
	}
	return total * 0.25;
}

// Foam texture carried by `flow`: two copies half a turn apart, each fading out
// before it has been stretched too far.
float Carried(vec2 place, vec2 flow, float scale) {
	float total = 0.0;
	for (int layer = 0; layer < 2; layer++) {
		float age = fract(view.Row.Eye.w * 0.375 + 0.5 * float(layer));
		vec2 at = (place - flow * (age - 0.5) * 2.6666667) * scale;
		float grain = LookNoise(vec3(at, float(layer) * 17.0 + view.Row.Eye.w * 0.25)) * 0.6 +
					  LookNoise(vec3(at * 2.7, float(layer) * 31.0 - view.Row.Eye.w * 0.375)) * 0.4;
		total += grain * (1.0 - abs(2.0 * age - 1.0));
	}
	return total;
}

// White where `cover`, 0 to 1, says foam should be, broken up by `grain`.
float FoamOver(float cover, float grain) {
	return smoothstep(1.0 - cover, 1.35 - cover, grain + 0.18) * smoothstep(0.0, 0.12, cover);
}

// Foam round moving bodies and behind them.
float WakeCover(vec2 place) {
	float cover = 0.0;
	int count = int(view.Row.Wind.z);
	for (int index = 0; index < count; index++) {
		WaterWake wake = wakes.Row[index];
		vec2 offset = place - wake.Place.xz;
		float radius = wake.Place.w;
		float speed = length(wake.Motion.xy);
		float strength = clamp((speed - 0.4) * 0.35, 0.0, 1.0);
		float away = length(offset) - radius;
		// A splash opens as a ring on the tick it lands.
		strength = max(strength, clamp(wake.Motion.z * 0.15, 0.0, 1.0));
		cover = max(cover, strength * (1.0 - smoothstep(0.0, 0.25 + 0.35 * radius, abs(away))));
		if (speed > 0.4) {
			vec2 heading = wake.Motion.xy / speed;
			float behind = -dot(offset, heading);
			float beside = abs(dot(offset, vec2(-heading.y, heading.x)));
			float length_ = 1.5 + speed * 3.0;
			if (behind > 0.0 && behind < length_) {
				float fading = 1.0 - behind / length_;
				float arm = abs(beside - radius * 0.7 - behind * WAKE_SLOPE);
				float width = 0.12 + 0.05 * behind;
				cover = max(cover, strength * fading * (1.0 - smoothstep(0.0, width, arm)) * 0.9);
				float middle = 1.0 - smoothstep(radius * 0.5, radius * 1.1, beside);
				cover = max(cover, strength * fading * fading * middle * 0.7);
			}
		}
	}
	return cover;
}

void main() {
	vec2 uv = gl_FragCoord.xy * view.Row.Screen.xy;
	int kind = int(body.Row.Extent.w);
	if ((kind == WATER_RECTANGLE || kind == WATER_ELLIPSE) &&
		WaterEdge(body.Row, WaterToLocal(body.Row, inRest)) < -0.01)
		discard;
	if (kind == WATER_CELLS && (inWater.y < 1e-3 || inWater.x > 0.999)) discard;

	float shown = kind == WATER_RIVER ? 1.0 - WaterJoined(body.Row, vec3(inRest.x, inWater.z, inRest.y), inWater.x) : 1.0;
	if (shown < 0.004) discard;

	vec3 toEye = view.Row.Eye.xyz - inWorld;
	float distance_ = length(toEye);
	vec3 eye = toEye / max(distance_, 1e-4);
	float axial = AxialDepth(inWorld);
	float footprint = distance_ * view.Row.Screen.y * 1.2 / max(abs(eye.y), 0.08);

	WaterSurface wave = WaterWaves(inRest, int(body.Row.Flow.w), inWater.x, footprint);
	vec3 waveNormal = normalize(normalize(inNormal) / max(inNormal.y, 0.05) +
		vec3(wave.Normal.x, 0.0, wave.Normal.z) / max(wave.Normal.y, 0.05));
	bool under = dot(waveNormal, eye) < 0.0 && view.Row.Eye.y < inWorld.y + 0.02;

	vec2 flow = inFlow.xz;
	vec3 normal = WaterMicroNormal(inWorld, waveNormal, flow, body.Row.Wind.xy, view.Row.Images.y, view.Row.Eye.w,
		footprint, body.Row.Look.z * (1.0 + inFlow.w * 2.0));

	vec3 toSun = -normalize(view.Row.Sun.xyz);
	float shade = DirectionalShadowVisibility(shadowImage, view.Row.LightViewProjection, view.Row.Shadow, inWorld,
		vec3(0.0, 1.0, 0.0), toSun);
	vec3 sunlight = view.Row.SunColour.rgb * shade;
	// Light that has gone into the water and is on its way out again.
	vec3 within = body.Row.Colour.rgb * (view.Row.Ambient.rgb + sunlight * max(toSun.y, 0.0));

	vec3 colour;
	if (under) {
		vec3 inwards = -normal;
		vec3 leaving = refract(-eye, inwards, WATER_INDEX);
		float cosine = clamp(dot(eye, inwards), 0.0, 1.0);
		if (dot(leaving, leaving) < 0.5) {
			// Past the critical angle the surface is a mirror of the deep.
			colour = within * mix(0.6, 1.0, cosine);
		} else {
			float bend = pow(1.0 - clamp(dot(leaving, normal), 0.0, 1.0), 5.0);
			vec2 seen = clamp(uv + normal.xz * 0.06 * body.Row.Look.x, vec2(0.0), vec2(1.0));
			float solid = SceneDepthAt(seen);
			vec3 above = solid < view.Row.Screen.z * 0.99 && solid > axial ? textureLod(sceneImage, seen, 0.0).rgb
																	   : SkyAlong(leaving);
			colour = mix(above, within, 0.02 + 0.98 * bend);
		}
	} else {
		// Rain stirs the surface with rings a pixel this far off cannot hold.
		float stirred = min(view.Row.Images.y, 1.0) * min(body.Row.Look.z, 1.0) * smoothstep(0.02, 0.06, footprint);
		float spread = clamp(0.03 + 0.25 * body.Row.Look.y + 0.05 * sqrt(footprint) + 0.06 * stirred, 0.0, 0.18);
		float lit = max(dot(normal, eye), 0.03);
		// The mean over those slopes, by Bruneton's fit for a rough sea. A smooth
		// one would draw a bright line along every crest seen edge on.
		float fresnel = 0.02 + 0.98 * pow(1.0 - lit, 5.0 * exp(-2.69 * spread)) / (1.0 + 22.7 * pow(spread, 1.5));

		// What is behind, unbent first to know how far the bend may go.
		float straight = SceneDepthAt(uv);
		float behind = max(straight - axial, 0.0);
		vec2 bend = normal.xz * body.Row.Look.x * 0.12 * min(behind, 2.0) / (1.0 + axial * 0.12);
		vec2 seen = clamp(uv + bend, vec2(0.001), vec2(0.999));
		float solid = SceneDepthAt(seen);
		if (solid < axial) {
			// The bend reached something in front of the water.
			seen = uv;
			solid = straight;
		}
		bool open = solid >= view.Row.Screen.z * 0.99;
		float thickness = open ? DEEPEST : (solid - axial) * distance_ / max(axial, 1e-4);
		vec3 bed = WorldAtLinearDepth(view.Row.InverseViewProjection, view.Row.CameraDepth, seen, solid);
		float below = open ? DEEPEST : max(inWorld.y - bed.y, 0.0);
		vec3 passed = exp(-body.Row.Absorption.rgb * (thickness + 0.5 * below));
		float scattered = 1.0 - exp(-body.Row.Colour.a * thickness);
		vec3 through = open ? vec3(0.0) : textureLod(sceneImage, seen, 0.0).rgb * passed;
		through = through * (1.0 - scattered) + within * scattered;

		vec3 reflected = Reflected(inWorld, reflect(-eye, normal), distance_, spread);
		colour = mix(through, reflected, fresnel);

		// The sun's glitter: ripples a pixel cannot hold spread it instead.
		float roughness = clamp(body.Row.Look.y + 0.02 * sqrt(footprint) + inFlow.w * 0.25 + 0.15 * stirred, 0.03, 0.6);
		vec3 halfway = normalize(eye + toSun);
		float alpha = roughness * roughness;
		float squared = alpha * alpha;
		float facing = max(dot(normal, halfway), 0.0);
		float spreadOf = facing * facing * (squared - 1.0) + 1.0;
		float glint = squared / max(3.14159265 * spreadOf * spreadOf, 1e-6);
		float towards = 0.02 + 0.98 * pow(1.0 - max(dot(halfway, eye), 0.0), 5.0);
		colour += sunlight * min(glint * towards * 0.25 / max(lit, 0.2), 24.0) * step(0.0, toSun.y);

		// Foam: where the bed is close, where crests crowd, where it runs steep,
		// and round what moves in it.
		float shoreDepth = straight >= view.Row.Screen.z * 0.99
							   ? DEEPEST
							   : inWorld.y - WorldAtLinearDepth(view.Row.InverseViewProjection, view.Row.CameraDepth, uv, straight).y;
		float lap = 0.75 + 0.25 * sin(view.Row.Eye.w * 1.1780972 + inWorld.x * 0.35 + inWorld.z * 0.27);
		float shore = body.Row.Foam.a > 0.0
						  ? (1.0 - smoothstep(0.0, body.Row.Foam.a * lap, shoreDepth)) * step(0.0, shoreDepth) * 0.6
						  : 0.0;
		float crest = smoothstep(0.32, 0.7, wave.Crowding) * inWater.x;
		float cover = max(max(shore, crest), WakeCover(inWorld.xz));
		float foam = FoamOver(clamp(cover * body.Row.Absorption.a, 0.0, 1.0), Carried(inWorld.xz, flow, 2.2));
		vec3 white = body.Row.Foam.rgb * (view.Row.Ambient.rgb + sunlight * max(dot(waveNormal, toSun), 0.0));
		if (inFlow.w > 0.0) {
			// Streaks drawn out along the fall, thin enough between them to see
			// the water behind, and shaded so the sheet is not one flat white.
			vec3 along = normalize(inFlow.xyz + vec3(1e-5, 0.0, 0.0));
			vec2 level = normalize(vec2(-along.z, along.x) + vec2(1e-6, 0.0));
			vec2 streak = vec2(dot(inWorld, along) * 0.35, dot(inWorld.xz, level) * 3.0);
			float grain = Carried(streak, vec2(length(inFlow.xyz) * 0.35, 0.0), 1.5);
			foam = max(foam, FoamOver(clamp(inFlow.w * body.Row.Absorption.a * 0.72, 0.0, 1.0), grain));
			white *= mix(1.0, smoothstep(0.15, 0.7, grain) * 0.45 + 0.55, inFlow.w);
		}
		colour = mix(colour, white, clamp(foam, 0.0, 1.0) * 0.92);
	}

	float haze = clamp((distance_ - view.Row.Fog.x) / max(view.Row.Fog.y - view.Row.Fog.x, 0.0001), 0.0, 1.0);
	outColour = vec4(mix(colour, view.Row.FogColour.rgb, haze), shown);
	outDepth = axial;
}
