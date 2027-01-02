#pragma once

// The one wave function: a sum of trochoidal (Gerstner) waves.
//
// Physics calls `EvaluateWaves`, and the picture calls `WaterWaves` in
// `engine-water.glsl`, a line-for-line twin. A change to one is a change to the
// other, and `engine.render.water-waves-gpu` compares them on a device. Both take the
// phases already reduced, so neither ever sees a large time or a large world.
//
// Wavelengths, headings and speeds of a set depend on the authored settings alone.
// Wind changes amplitudes, and which way along its heading a wave runs, which turns
// only while the wave has no height. So no change of wind makes the surface jump.
//
// @tier L9 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/scene/environment/WaterBody.hpp>

#include <array>
#include <cstdint>
#include <span>

namespace engine::water {
	// One moving wave.
	struct Wave {
		// The way it travels, a unit vector over X and Z.
		float DirectionX = 1.0f;
		float DirectionZ = 0.0f;
		// Radians per metre.
		float WaveNumber = 0.0f;
		// Metres from the mean surface to a crest.
		float Amplitude = 0.0f;
		// Sideways reach of a point over its rise, 0 for a sine and 1 for a
		// deep-water trochoid.
		float Sharpness = 0.0f;
		// Radians per second.
		float AngularFrequency = 0.0f;
		// Radians at local zero now, from -pi to pi.
		float Phase = 0.0f;
		// The same for the wave turned to face a wall, whichever way that looks, see `ShoreWall`.
		float FacedPhase = 0.0f;
	};

	// Metres a wave that faces a wall comes later for each metre along X and along Z, so that it
	// runs along a straight cliff as it strikes and not all of it at once.
	//@{
	inline constexpr float FACED_LATER_X = 0.12f;
	inline constexpr float FACED_LATER_Z = 0.09f;
	//@}

	// The waves of one body at one moment.
	struct WaveSet {
		std::array<Wave, scene::MAX_WATER_WAVES> Waves{};
		int32_t Count = 0;
		// The most the surface can stand above or below rest, in metres.
		float Reach = 0.0f;
		// The shortest wavelength in the set, in metres, or zero for none.
		float ShortestLength = 0.0f;
	};

	// Where the surface point that rests at a place is now.
	struct WavePoint {
		// From the rest point, in metres.
		core::Vector3 Offset;
		// Unit, pointing out of the water.
		core::Vector3 Normal{0.0f, 1.0f, 0.0f};
		// Of the water there, in metres per second.
		core::Vector3 Velocity;
		// How much the surface is squeezed together, 0 flat to 1 about to break.
		float Crowding = 0.0f;
		// How the place over the rest point changes for a metre along X or Z of rest.
		// Z changes along X as X does along Z.
		float XAlongX = 1.0f;
		float XAlongZ = 0.0f;
		float ZAlongZ = 1.0f;
	};

	// What a wave set is made for, beyond its settings.
	struct WaveConditions {
		// Wind at 10 m in metres per second. Only X and Z count.
		core::Vector3 Wind;
		// Whether `Wind` was measured. Without it a `WindSea` reads its own
		// `WindSpeed` along `Direction`.
		bool HasWind = false;
		// Metres of water, which slows waves longer than about twice this.
		float Depth = 100.0f;
		// The water clock, in seconds.
		double Seconds = 0.0;
		// World metres of local zero, for a world whose origin moved.
		double OriginX = 0.0;
		double OriginZ = 0.0;
	};

	// The waves `settings` ask for. Never NaN: bad settings give a calm set.
	[[nodiscard]] WaveSet MakeWaves(const scene::WaterWaves &settings, const WaveConditions &conditions);

	// The surface point that rests at (`restX`, `restZ`), with every amplitude
	// scaled by `fade`, and the water's velocity `below` metres under it.
	[[nodiscard]] WavePoint
	EvaluateWaves(const WaveSet &set, float restX, float restZ, float fade = 1.0f, float below = 0.0f);

	// The same for some waves of a set.
	[[nodiscard]] WavePoint EvaluateWaves(
		std::span<const Wave> waves, float restX, float restZ, float fade = 1.0f, float below = 0.0f
	);

	// Peak angular frequency, in radians per second, of the fetch-limited JONSWAP
	// sea `windSpeed` raises over `fetchMetres` of open water. Zero for no wind.
	[[nodiscard]] float JonswapPeak(float windSpeed, float fetchMetres);

	// Radians per second of a wave of `waveNumber` on water `depth` metres deep.
	[[nodiscard]] float WaveAngularFrequency(float waveNumber, float depth);
}
