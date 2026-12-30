// Water round a ball: the twin of `RoundWaveAt` and `RoundWaveShare` in engine/water/RoundWater.hpp,
// and where a place on such water lies.
//
// A place on the water is told as flat water has it, by metres over X and Z: how far it is along the
// ground from an anchor near the eye, and which way. The frame of the anchor has its Y straight up
// there and its zero on the zero height of the ball. That keeps every number small near the eye,
// where a float has to tell a ripple from the next one on a ball like the Earth.
//
// `engine.render.water-round-gpu` holds these against the processor's.
#ifndef ENGINE_WATER_ROUND_GLSL
#define ENGINE_WATER_ROUND_GLSL

#include "engine-round.glsl"

// Sines and their ways back that are right to the last digits of a float, for a drift of one
// thousandth of a degree is a hundred metres of the Earth. The device's own are not held to that.
//@{
// Up to a little over a quarter turn.
float FineSine(float angle) {
	float s = angle * angle;
	return angle * (1.0 + s * (-1.6666667e-1 + s * (8.3333333e-3 + s * (-1.9841270e-4 +
		s * (2.7557319e-6 + s * (-2.5052108e-8 + s * 1.6059044e-10))))));
}

float FineArcsineSmall(float sine) {
	float s = sine * sine;
	return sine + sine * s * (1.6666752422e-1 + s * (7.4953002686e-2 + s * (4.5470025998e-2 +
		s * (2.4181311049e-2 + s * 4.2163199048e-2))));
}

float FineArcsine(float sine) {
	float size = min(abs(sine), 1.0);
	if (size <= 0.5) return FineArcsineSmall(sine);
	return sign(sine) * (1.5707963268 - 2.0 * FineArcsineSmall(sqrt(0.5 * (1.0 - size))));
}
//@}

// A place on the ball, from the anchor.
struct RoundPlace {
	vec3 Up;
	// `Up.y - 1`, which `Up` itself cannot tell near the anchor.
	float Sinks;
	// Where the ground at the zero height is, in the frame of the anchor.
	vec3 Ground;
};

// @param from Metres along the ground from the anchor, over X and Z of its frame.
RoundPlace RoundPlaceAt(vec2 from, float radius) {
	float far = length(from), angle = far / radius;
	vec2 way = far > 0.0 ? from / far : vec2(0.0);
	float aside = FineSine(angle), half_ = FineSine(0.5 * angle);
	RoundPlace place;
	place.Sinks = -2.0 * half_ * half_;
	place.Up = vec3(way.x * aside, 1.0 + place.Sinks, way.y * aside);
	place.Ground = radius * vec3(place.Up.x, place.Sinks, place.Up.z);
	return place;
}

// The way back: metres along the ground to what is over or under `at`.
vec2 RoundFrom(vec3 at, float radius) {
	float aside = length(at.xz), up = at.y + radius, out_ = length(vec2(aside, up));
	if (aside <= 0.0) return vec2(0.0);
	float angle = up > aside ? FineArcsine(aside / out_) : 1.5707963268 - FineArcsine(up / out_);
	return at.xz * (radius * angle / aside);
}

// The share of its height a wave has near one of the two points it runs between, `cosine` as
// `RoundWaveAtPlace` finds it.
float RoundWaveShare(float waveNumber, float radius, float cosine) {
	float length_ = 6.2831853 / waveNumber;
	float none = min(4.0 * length_, 0.05 * radius), whole = min(24.0 * length_, 0.3 * radius);
	return smoothstep(none, whole, radius * cosine);
}

// A wave seen from a place on the ball.
struct RoundWave {
	// The way it runs over X and Z of level ground there, of length one.
	vec2 Way;
	// How many radians further it is than at the anchor.
	float Further;
	float Cosine;
};

// @param axis From `RoundWave` in RoundWater.hpp for the anchor: its `AxisX`, `Sine` and `AxisZ`.
RoundWave RoundWaveAtPlace(vec3 axis, float waveNumber, float radius, RoundPlace place) {
	// How much the sine of the way it has come changes, and from that how much the way does. Neither
	// is a difference of two like numbers.
	float more = dot(axis, vec3(place.Up.x, place.Sinks, place.Up.z)), sine = clamp(axis.y + more, -1.0, 1.0);
	vec3 along = axis - sine * place.Up;
	RoundWave wave;
	wave.Cosine = length(along);
	float before = length(axis.xz);
	float turned = more * (before + axis.y * (sine + axis.y) / max(before + wave.Cosine, 1e-6));
	// Past a quarter turn the sine of the turn falls again.
	float turn = FineArcsine(turned);
	if (before * wave.Cosine + axis.y * sine < 0.0) turn = sign(turned) * 3.1415926536 - turn;
	wave.Further = waveNumber * radius * turn;
	wave.Way = AsSeenLevel(along, place.Up).xz / max(wave.Cosine, 1e-6);
	return wave;
}

#endif
