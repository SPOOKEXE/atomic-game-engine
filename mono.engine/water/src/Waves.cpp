#include <engine/water/Waves.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace engine::water {
	namespace {
		constexpr float GRAVITY = 9.81f;
		constexpr float PI = std::numbers::pi_v<float>;
		// Turns between one wind-sea wave and the next. The golden angle never
		// lines up, so few waves still cover every heading.
		constexpr float GOLDEN_ANGLE = 2.39996323f;
		// The golden ratio less one. Steps of it, each less its whole part, fill a
		// line evenly for any number of waves.
		constexpr float GOLDEN_SHARE = 0.61803399f;
		// Sum of slopes past which a trochoid folds over itself is 1. Kept under
		// it so the inverse in `WaterField.cpp` always has one answer.
		constexpr float SLOPE_LIMIT = 0.85f;
		// Height over length past which a deep-water wave breaks, which no
		// authored height gets past.
		constexpr float BREAKING_STEEPNESS = 0.142f;
		// Each wave of a swell is this much shorter than the last.
		constexpr float SWELL_RATIO = 0.74f;
		// Longest over shortest wave of a wind sea.
		constexpr float SEA_RANGE = 24.0f;

		// A well-mixed value from 0 to 1 for wave `index` of `seed`.
		float Random(uint32_t seed, uint32_t index, uint32_t stream) {
			uint32_t value = seed * 0x9E3779B1u ^ index * 0x85EBCA77u ^ stream * 0xC2B2AE3Du;
			value ^= value >> 15;
			value *= 0x2C1B3C6Du;
			value ^= value >> 12;
			value *= 0x297A2D39u;
			value ^= value >> 15;
			return static_cast<float>(value >> 8) / 16777216.0f;
		}

		// JONSWAP energy density at `omega`, in square metre seconds.
		float JonswapDensity(float omega, float peak, float alpha) {
			const float ratio = peak / omega;
			const float width = omega <= peak ? 0.07f : 0.09f;
			const float offset = (omega - peak) / (width * peak);
			const float peaking = std::pow(3.3f, std::exp(-0.5f * offset * offset));
			return alpha * GRAVITY * GRAVITY / std::pow(omega, 5.0f) *
				   std::exp(-1.25f * ratio * ratio * ratio * ratio) * peaking;
		}

		float JonswapAlpha(float windSpeed, float fetch) {
			return 0.076f * std::pow(windSpeed * windSpeed / (fetch * GRAVITY), 0.22f);
		}

		bool Usable(const scene::WaterWaves &settings, const WaveConditions &conditions) {
			return std::isfinite(settings.Height) && std::isfinite(settings.Length) &&
				   std::isfinite(settings.Direction) && std::isfinite(settings.Spread) &&
				   std::isfinite(settings.Steepness) && std::isfinite(settings.WindSpeed) &&
				   std::isfinite(settings.Fetch) && std::isfinite(settings.WindInfluence) &&
				   std::isfinite(conditions.Wind.X) && std::isfinite(conditions.Wind.Z) &&
				   std::isfinite(conditions.Seconds) && std::isfinite(conditions.OriginX) &&
				   std::isfinite(conditions.OriginZ);
		}

		void Aim(Wave &wave, float length, float angle, const WaveConditions &conditions) {
			wave.WaveNumber = 2.0f * PI / length;
			wave.DirectionX = std::cos(angle);
			wave.DirectionZ = std::sin(angle);
			wave.AngularFrequency = WaveAngularFrequency(wave.WaveNumber, conditions.Depth);
		}

		// Reduces the phase in double, where a day of seconds still has
		// microradians left.
		void SetPhase(Wave &wave, float start, const WaveConditions &conditions) {
			const auto phaseAlong = [&](float alongX, float alongZ) {
				const double phase = static_cast<double>(wave.WaveNumber) *
										 (alongX * conditions.OriginX + alongZ * conditions.OriginZ) -
									 static_cast<double>(wave.AngularFrequency) * conditions.Seconds + start;
				return static_cast<float>(std::remainder(phase, 2.0 * std::numbers::pi));
			};
			wave.Phase = phaseAlong(wave.DirectionX, wave.DirectionZ);
			wave.FacedPhase = phaseAlong(FACED_LATER_X, FACED_LATER_Z);
		}

		void MakeSwell(WaveSet &set, const scene::WaterWaves &settings, const WaveConditions &conditions) {
			const float heading = settings.Direction * PI / 180.0f;
			const float spread = std::clamp(settings.Spread, 0.0f, 180.0f) * PI / 180.0f;
			float length = settings.Length;
			float energy = 0.0f;
			for (int32_t index = 0; index < set.Count; index++) {
				Wave &wave = set.Waves[index];
				// The longest wave keeps the heading and the rest fan out evenly on both
				// sides of it, the long ones too. Those are all that shows from afar, and
				// were they to run side by side the crests would join into straight rows.
				const float turn = (std::fmod(0.5f + index * GOLDEN_SHARE, 1.0f) * 2.0f - 1.0f) * spread;
				Aim(wave, length, heading + turn, conditions);
				wave.Amplitude = length;
				energy += 0.5f * wave.Amplitude * wave.Amplitude;
				length *= SWELL_RATIO;
			}
			// Significant height is four times the root of the mean square.
			const float scale =
				energy > 0.0f ? std::max(settings.Height, 0.0f) * 0.25f / std::sqrt(energy) : 0.0f;
			for (int32_t index = 0; index < set.Count; index++)
				set.Waves[index].Amplitude *= scale;
		}

		void MakeSea(WaveSet &set, const scene::WaterWaves &settings, const WaveConditions &conditions) {
			const float authored = settings.Direction * PI / 180.0f;
			core::Vector3 wind{
				std::cos(authored) * settings.WindSpeed, 0.0f, std::sin(authored) * settings.WindSpeed
			};
			if (conditions.HasWind)
				wind = {
					conditions.Wind.X * settings.WindInfluence,
					0.0f,
					conditions.Wind.Z * settings.WindInfluence
				};
			const float speed = std::sqrt(wind.X * wind.X + wind.Z * wind.Z);
			const float fetch = std::max(settings.Fetch, 0.01f) * 1000.0f;
			const float peak = JonswapPeak(speed, fetch);
			const float alpha = speed > 0.01f ? JonswapAlpha(speed, fetch) : 0.0f;
			const float step = set.Count > 1 ? std::pow(SEA_RANGE, -1.0f / (set.Count - 1)) : 1.0f;
			float length = settings.Length;
			for (int32_t index = 0; index < set.Count; index++) {
				Wave &wave = set.Waves[index];
				const float turn = GOLDEN_ANGLE * index + Random(settings.Seed, 0, 1) * 2.0f * PI;
				Aim(wave, length, turn, conditions);
				if (peak > 0.0f) {
					// Energy between the frequencies halfway to the neighbours.
					const float omega = wave.AngularFrequency;
					const float band = omega * (1.0f / std::sqrt(step) - std::sqrt(step)) * 0.5f;
					const float along = (wave.DirectionX * wind.X + wave.DirectionZ * wind.Z) / speed;
					// One that would run against the wind runs the other way. It has no height
					// where it turns, so a turning wind never makes the sea jump.
					if (along < 0.0f) {
						wave.DirectionX = -wave.DirectionX;
						wave.DirectionZ = -wave.DirectionZ;
					}
					// cos^2 round the wind averages a half over the headings that are left.
					const float aimed = 2.0f * along * along;
					wave.Amplitude =
						std::sqrt(2.0f * JonswapDensity(omega, peak, alpha) * std::max(band, 0.0f) * aimed);
				}
				length *= step;
			}
		}
	}

	float WaveAngularFrequency(float waveNumber, float depth) {
		return std::sqrt(GRAVITY * waveNumber * std::tanh(waveNumber * std::max(depth, 0.01f)));
	}

	float JonswapPeak(float windSpeed, float fetchMetres) {
		if (!(windSpeed > 0.01f) || !(fetchMetres > 0.0f)) return 0.0f;
		return 22.0f * std::cbrt(GRAVITY * GRAVITY / (windSpeed * fetchMetres));
	}

	WaveSet MakeWaves(const scene::WaterWaves &settings, const WaveConditions &conditions) {
		WaveSet set;
		if (settings.Model == scene::WaterWaveModel::Calm || !Usable(settings, conditions) ||
			!(settings.Length > 0.0f))
			return set;
		set.Count = std::clamp(settings.Count, 1, scene::MAX_WATER_WAVES);
		if (settings.Model == scene::WaterWaveModel::Swell)
			MakeSwell(set, settings, conditions);
		else
			MakeSea(set, settings, conditions);
		float slope = 0.0f;
		for (int32_t index = 0; index < set.Count; index++) {
			Wave &wave = set.Waves[index];
			SetPhase(wave, Random(settings.Seed, index, 2) * 2.0f * PI, conditions);
			wave.Amplitude = std::min(wave.Amplitude, BREAKING_STEEPNESS * PI / wave.WaveNumber);
			slope += wave.Amplitude * wave.WaveNumber;
			set.Reach += wave.Amplitude;
			set.ShortestLength = 2.0f * PI / wave.WaveNumber;
		}
		const float sharpness =
			std::clamp(settings.Steepness, 0.0f, 1.0f) * (slope > SLOPE_LIMIT ? SLOPE_LIMIT / slope : 1.0f);
		for (int32_t index = 0; index < set.Count; index++)
			set.Waves[index].Sharpness = sharpness;
		if (!(set.Reach > 0.0f)) set = {};
		return set;
	}

	WavePoint EvaluateWaves(const WaveSet &set, float restX, float restZ, float fade, float below) {
		return EvaluateWaves(
			std::span(set.Waves).first(static_cast<size_t>(set.Count)), restX, restZ, fade, below
		);
	}

	WavePoint EvaluateWaves(std::span<const Wave> waves, float restX, float restZ, float fade, float below) {
		WavePoint point;
		// The tangents along X and Z, less the unit vectors they start as.
		float xx = 0.0f, xy = 0.0f, xz = 0.0f, zz = 0.0f, zy = 0.0f;
		for (const Wave &wave : waves) {
			const float angle =
				wave.WaveNumber * (wave.DirectionX * restX + wave.DirectionZ * restZ) + wave.Phase;
			const float sine = std::sin(angle);
			const float cosine = std::cos(angle);
			const float rise = wave.Amplitude * fade;
			const float reach = rise * wave.Sharpness;
			point.Offset.X -= wave.DirectionX * reach * sine;
			point.Offset.Y += rise * cosine;
			point.Offset.Z -= wave.DirectionZ * reach * sine;
			const float squeeze = reach * wave.WaveNumber * cosine;
			const float slope = rise * wave.WaveNumber * sine;
			xx -= squeeze * wave.DirectionX * wave.DirectionX;
			xz -= squeeze * wave.DirectionX * wave.DirectionZ;
			zz -= squeeze * wave.DirectionZ * wave.DirectionZ;
			xy -= slope * wave.DirectionX;
			zy -= slope * wave.DirectionZ;
			// Water circles less the deeper it is.
			const float turning =
				wave.AngularFrequency * (below > 0.0f ? std::exp(-wave.WaveNumber * below) : 1.0f);
			point.Velocity.X += wave.DirectionX * reach * turning * cosine;
			point.Velocity.Y += rise * turning * sine;
			point.Velocity.Z += wave.DirectionZ * reach * turning * cosine;
		}
		// The Z tangent crossed with the X tangent.
		const core::Vector3 normal{
			xz * zy - (1.0f + zz) * xy, (1.0f + zz) * (1.0f + xx) - xz * xz, xz * xy - zy * (1.0f + xx)
		};
		point.Normal = normal.Unit();
		point.Crowding = std::clamp(1.0f - normal.Y, 0.0f, 1.0f);
		point.XAlongX = 1.0f + xx;
		point.XAlongZ = xz;
		point.ZAlongZ = 1.0f + zz;
		return point;
	}
}
