#version 450
#extension GL_GOOGLE_include_directive : require

// The water between an eye below the surface and what it sees.
//
// Drawn twice over the finished scene: once to take away what the water absorbs,
// once to add what it scatters back. Each pixel asks whether its own point on the
// near plane is under the waves, so a lens half in the water shows its line.
//
// The sun comes down through the waves, which gather it like lenses: into shafts in
// the water and bright lines on what it falls on. What stands in it throws its shade
// through the water too.

#include "projection.glsl"
#include "directional-shadow.glsl"
#include "water-common.glsl"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D sceneDepth;
layout(set = 2, binding = 1) uniform sampler2DArray shoreNow;
layout(set = 2, binding = 2) uniform sampler2DArray shoreLast;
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
layout(set = 3, binding = 3) uniform Step {
	// x 1 to scatter and 0 to absorb, y the wave share at the eye, z the surface
	// at rest there.
	vec4 Pass;
} step_;

#include "water-waves.glsl"

// Places along the way of a pixel that are asked for their light.
const int LIT_STEPS = 24;
// Light bends by this much between water and air.
const float INTO_WATER = 1.0 / 1.333;
// The share of its own way down that light loses, as `water-surface.frag` has it.
const float WAY_DOWN = 0.5;

// How much more or less than its share of the sun falls `down` metres under the
// surface, 1 on average. `spacing` is how far apart the places asked are: waves too
// short for them are left out.
//
// A ray that enters where the surface slopes by s goes aside by about a quarter of s
// for each metre down. So a patch of light has at some depth the size it had at the
// surface times the determinant of that shift, and is brighter by as much as it is
// smaller. A wave that has gathered its light further up spreads it again from there,
// and counts for less and less.
float SunGathered(vec2 entry, float down, float spacing) {
	float shift = down * (1.0 - INTO_WATER);
	float xx = 0.0, xz = 0.0, zz = 0.0, stirred = 0.0;
	int count = int(body.Row.Flow.w);
	for (int index = 0; index < count; index++) {
		WaterWave wave = WATER_WAVE(index);
		vec2 direction = wave.Shape.xy;
		float bent = shift * wave.Shape.w * step_.Pass.y * wave.Shape.z * wave.Shape.z;
		bent *= exp(-bent) * WaterWaveSeen(direction, wave.Shape.z, vec4(1.0, 0.0, spacing, spacing));
		stirred += 0.5 * bent * bent;
		bent *= cos(wave.Shape.z * dot(direction, entry) + wave.Motion.z);
		xx += bent * direction.x * direction.x;
		xz += bent * direction.x * direction.y;
		zz += bent * direction.y * direction.y;
	}
	// Past this rays cross so often that the lines would only tangle.
	const float MOST = 0.5;
	float held = MOST / max(sqrt(stirred), MOST);
	xx *= held;
	xz *= held;
	zz *= held;
	float size = abs((1.0 - xx) * (1.0 - zz) - xz * xz);
	return 1.18 / (size + 0.18);
}

// Which place of its step a pixel asks for, 0 to 1, where a ray through water takes a few
// long ones, so that they leave no edges in the picture.
float WaterStepAt(vec2 pixel) {
	return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

void main() {
	vec3 lens = WorldAtHardwareDepth(view.Row.InverseViewProjection, inUv, DEPTH_NEAR);
	vec2 rest = lens.xz;
	WaterShoreSurface over = WaterWavesOver(rest, step_.Pass.y, 0.0);
	// One step back from where the wave carried it.
	rest -= over.Wave.Offset.xz;
	over = WaterWavesOver(rest, step_.Pass.y, 0.0);
	float surface = step_.Pass.z + over.Wave.Offset.y;
	if (lens.y > surface || over.Film <= 0.0) discard;

	float axial = textureLod(sceneDepth, inUv, 0.0).r;
	vec3 far = WorldAtLinearDepth(
		view.Row.InverseViewProjection, view.Row.CameraDepth, LensMiddle(view.Row.ViewProjection), inUv,
		min(axial, view.Row.Screen.z * 0.999)
	);
	vec3 from = view.Row.Images.w > 0.0 ? lens : view.Row.Eye.xyz;
	vec3 ray = far - from;
	float travelled = length(ray);
	ray /= max(travelled, 1e-4);
	// The way out, where nothing drew the surface.
	if (ray.y > 1e-4) travelled = min(travelled, max(surface - from.y, 0.0) / ray.y + 0.5);

	vec3 toSun = -normalize(view.Row.Sun.xyz);
	// The way to the sun as it is in the water. A low sun still shines steeply there.
	vec3 toLight = -refract(-toSun, vec3(0.0, 1.0, 0.0), INTO_WATER);
	bool sunny = toSun.y > 0.0;
	vec3 sun = sunny ? view.Row.SunColour.rgb * toSun.y : vec3(0.0);

	vec3 lost = body.Row.Absorption.rgb + body.Row.Colour.a;
	if (step_.Pass.x < 0.5) {
		vec3 kept = exp(-lost * travelled);
		vec3 at = from + ray * travelled;
		float down = surface - at.y;
		// What is under the surface, and not the surface itself.
		if (down > 0.1) {
			kept *= exp(-body.Row.Absorption.rgb * down * WAY_DOWN);
			if (sunny) {
				float lit = DirectionalShadowVisibility(shadowImage, view.Row.LightViewProjection, view.Row.Shadow,
					at, vec3(0.0, 1.0, 0.0));
				vec2 entry = at.xz + toLight.xz * down / toLight.y;
				// The finished picture does not say how much of it is the sun's.
				float share = lit * dot(sun, vec3(1.0)) / max(dot(sun * lit + view.Row.Ambient.rgb, vec3(1.0)), 1e-4);
				kept *= mix(1.0, SunGathered(entry, down, travelled * view.Row.Images.z * 2.0), share);
			}
		}
		outColour = vec4(kept, 1.0);
		return;
	}

	// The sky's light comes from above, so looking up is brighter, and the sun's goes on
	// mostly the way it came.
	float upward = 0.7 + 0.3 * ray.y + 0.8 * max(ray.y, 0.0) * max(ray.y, 0.0);
	float onward = 0.8 + 2.8 * pow(max(dot(ray, toLight), 0.0), 6.0);
	vec3 sky = view.Row.Ambient.rgb * upward;
	sun *= onward;

	// Steps that each hide the same share of what is behind, so that they are short near by.
	float thinnest = max(min(lost.r, min(lost.g, lost.b)), 1e-4);
	// Never all of it: the last step would end nowhere.
	float hidden = min(1.0 - exp(-thinnest * travelled), 0.9999);
	float jitter = WaterStepAt(gl_FragCoord.xy);
	vec3 scattered = vec3(0.0), before = vec3(1.0);
	float start = 0.0;
	for (int index = 1; index <= LIT_STEPS; index++) {
		float end = -log(1.0 - hidden * float(index) / float(LIT_STEPS)) / thinnest;
		vec3 at = from + ray * mix(start, end, jitter);
		float down = max(surface - at.y, 0.0);
		vec3 light = sky;
		if (sunny) {
			float lit = DirectionalShadowVisibility(shadowImage, view.Row.LightViewProjection, view.Row.Shadow, at,
				vec3(0.0, 1.0, 0.0));
			if (lit > 0.0)
				light += sun * lit * SunGathered(at.xz + toLight.xz * down / toLight.y, down, end - start);
		}
		vec3 behind = exp(-lost * end);
		scattered += light * exp(-body.Row.Absorption.rgb * down * WAY_DOWN) * (before - behind);
		before = behind;
		start = end;
	}
	outColour = vec4(body.Row.Colour.rgb * scattered, 0.0);
}
