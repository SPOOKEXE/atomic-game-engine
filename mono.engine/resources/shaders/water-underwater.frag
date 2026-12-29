#version 450
#extension GL_GOOGLE_include_directive : require

// The water between an eye below the surface and what it sees.
//
// Drawn twice over the finished scene: once to take away what the water absorbs,
// once to add what it scatters back. Each pixel asks whether its own point on the
// near plane is under the waves, so a lens half in the water shows its line.

#include "projection.glsl"
#include "water-common.glsl"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D sceneDepth;
layout(set = 2, binding = 1) uniform sampler2DArray shoreNow;
layout(set = 2, binding = 2) uniform sampler2DArray shoreLast;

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

// How far up a way has to go for light of the sky to come down it: the cosine of the angle
// past which a surface of water mirrors all, with 1.333 for its index.
const float WINDOW_EDGE = 0.661;

void main() {
	vec3 lens = WorldAtHardwareDepth(view.Row.InverseViewProjection, inUv, DEPTH_NEAR);
	vec2 rest = lens.xz;
	WaterShoreSurface over = WaterWavesOver(rest, step_.Pass.y, 0.0);
	// One step back from where the wave carried it.
	rest -= over.Wave.Offset.xz;
	over = WaterWavesOver(rest, step_.Pass.y, 0.0);
	float surface = step_.Pass.z + over.Wave.Offset.y;
	if (lens.y > surface || over.Film <= 0.0) discard;
	bool enclosed = WaterEnclosed(body.Row);
	if (enclosed && (lens.y < body.Row.Place.y - body.Row.Place.w ||
						WaterEdge(body.Row, WaterToLocal(body.Row, lens.xz)) < 0.0))
		discard;

	float axial = textureLod(sceneDepth, inUv, 0.0).r;
	vec3 far = WorldAtLinearDepth(
		view.Row.InverseViewProjection, view.Row.CameraDepth, LensMiddle(view.Row.ViewProjection), inUv,
		min(axial, view.Row.Screen.z * 0.999)
	);
	// An eye just outside a box may have the lens in it.
	vec3 from = view.Row.Images.w > 0.0 || enclosed ? lens : view.Row.Eye.xyz;
	vec3 ray = far - from;
	float travelled = length(ray);
	ray /= max(travelled, 1e-4);
	// The way out, where nothing drew the surface. Painted water may climb from here.
	if (ray.y > 1e-4 && !WaterPainted(body.Row)) travelled = min(travelled, max(surface - from.y, 0.0) / ray.y + 0.5);
	// Flatter than this the surface mirrors the deep, and no sky comes in. Far off, where waves
	// hide each other, some pixels have none of it drawn and would let the sky through.
	bool sky = axial >= view.Row.Screen.z * 0.999;
	if (sky && !enclosed && !WaterPainted(body.Row) && ray.y < WINDOW_EDGE) travelled = view.Row.Screen.z;
	if (enclosed) travelled = min(travelled, WaterExit(body.Row, from, ray) + 0.02);

	vec3 passed = exp(-body.Row.Absorption.rgb * travelled) * exp(-body.Row.Colour.a * travelled);
	if (step_.Pass.x < 0.5) {
		outColour = vec4(passed, 1.0);
		return;
	}
	float down = max(surface - from.y, 0.0);
	vec3 toSun = -normalize(view.Row.Sun.xyz);
	vec3 reaching = exp(-body.Row.Absorption.rgb * down * 0.6);
	// Light comes down, so looking up is brighter.
	float upward = 0.7 + 0.3 * ray.y + 0.8 * max(ray.y, 0.0) * max(ray.y, 0.0);
	float glow = pow(max(dot(ray, toSun), 0.0), 8.0) * 0.6;
	vec3 scattered = body.Row.Colour.rgb * reaching *
					 (view.Row.Ambient.rgb * upward + view.Row.SunColour.rgb * max(toSun.y, 0.0) * (upward + glow));
	outColour = vec4(scattered * (1.0 - passed) * 3.0, 0.0);
}
