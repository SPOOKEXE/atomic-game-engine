// See `PlanetWeather.hpp`. Every machine works this out for itself and must get the same bits: roots,
// sums and series only, and nothing of the C library that is off by a last bit elsewhere.

#include "PlanetNoise.hpp"

#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/planets/PlanetPicture.hpp>
#include <engine/scene/planets/PlanetWeather.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>

namespace engine::scene {
	namespace {
		constexpr double PI = std::numbers::pi;
		// What the settings of a `CloudCompute`, which are shares of a dome, are in metres.
		//@{
		constexpr double CLOUD_HEIGHT_METRES = 5'000.0;
		constexpr double CLOUD_CELL_METRES = 12'000.0;
		constexpr double CLOUD_TOP_METRES = 12'000.0;
		//@}
		// The tops stay under this share of the air.
		constexpr double CLOUD_AIR_SHARE = 0.35;
		// The weather drifts past itself by one of its largest lumps in this time.
		constexpr double CLOUD_CHANGE_SECONDS = 14'000.0;

		// --- functions with the same bits everywhere ---------------------------------

		// The sine and the cosine of some whole turns.
		detail::Wave Turning(double turns) {
			const double quarter = std::floor(turns * 4.0 + 0.5);
			const double angle = (turns - quarter * 0.25) * (2.0 * PI), square = angle * angle;
			double sine = 1.0, cosine = 1.0;
			for (int term = 17; term > 1; term -= 2) {
				sine = 1.0 - square / double(term * (term - 1)) * sine;
				cosine = 1.0 - square / double((term - 1) * (term - 2)) * cosine;
			}
			sine *= angle;
			switch (int64_t(quarter) & 3) {
			case 0:
				return {sine, cosine};
			case 1:
				return {cosine, -sine};
			case 2:
				return {-sine, -cosine};
			default:
				return {-cosine, sine};
			}
		}
		detail::Wave WaveOfRadians(double angle) {
			return Turning(angle / (2.0 * PI));
		}

		// Of zero and less, which is all that is asked for.
		double Exp(double x) {
			if (x < -60.0) return 0.0;
			const double halves = std::floor(x / std::numbers::ln2 + 0.5);
			const double rest = x - halves * std::numbers::ln2;
			double sum = 1.0;
			for (int term = 13; term > 0; --term)
				sum = 1.0 + sum * rest / double(term);
			return std::ldexp(sum, int(halves));
		}

		// Of more than zero.
		double Log(double x) {
			int halves = 0;
			double part = std::frexp(x, &halves);
			if (part < std::numbers::sqrt2 * 0.5) part *= 2.0, --halves;
			const double by = (part - 1.0) / (part + 1.0), square = by * by;
			double sum = 0.0;
			for (int term = 19; term > 0; term -= 2)
				sum = 1.0 / double(term) + square * sum;
			return 2.0 * by * sum + double(halves) * std::numbers::ln2;
		}

		// The angle whose sine is `x`, in radians.
		double Arcsine(double x) {
			x = std::clamp(x, -1.0, 1.0);
			double slope = x / (1.0 + std::sqrt(1.0 - x * x));
			for (int half = 0; half < 2; ++half)
				slope /= 1.0 + std::sqrt(1.0 + slope * slope);
			const double square = slope * slope;
			double sum = 0.0;
			for (int term = 21; term > 0; term -= 2)
				sum = 1.0 / double(term) - square * sum;
			return 8.0 * slope * sum;
		}

		// A third of an angle by the sine of the whole: the root of a cubic.
		double SineOfThird(double x) {
			double third = x / 3.0;
			for (int step = 0; step < 24; ++step) {
				const double falls = 3.0 - 12.0 * third * third;
				if (falls < 1e-6) break;
				third =
					std::clamp(third - (3.0 * third - 4.0 * third * third * third - x) / falls, -0.5, 0.5);
			}
			return third;
		}

		double Dot(const PlanetPlace &a, const PlanetPlace &b) {
			return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
		}
		PlanetPlace Cross(const PlanetPlace &a, const PlanetPlace &b) {
			return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
		}
		PlanetPlace Unit(const PlanetPlace &a) {
			const double one = 1.0 / std::sqrt(Dot(a, a));
			return {a[0] * one, a[1] * one, a[2] * one};
		}
		PlanetPlace TurnedAbout(const PlanetPlace &way, const PlanetPlace &axis, const detail::Wave &by) {
			const PlanetPlace beside = Cross(axis, way);
			const double along = Dot(axis, way) * (1.0 - by.Cosine);
			PlanetPlace out;
			for (size_t lane = 0; lane < 3; ++lane)
				out[lane] = way[lane] * by.Cosine + beside[lane] * by.Sine + axis[lane] * along;
			return out;
		}
		// Against the turn of `PlanetTurned`.
		PlanetPlace TurnedBack(const PlanetTurn &turn, const PlanetPlace &way) {
			return {Dot(turn[0], way), Dot(turn[1], way), Dot(turn[2], way)};
		}

		// 0 to 1.
		double Chance(uint64_t seed, uint64_t which) {
			return double(detail::Mix(seed + which * 0x9e3779b97f4a7c15ull) >> 11) * 0x1.0p-53;
		}

		// --- the noises of `planet-cloud-cover.comp` ---------------------------------

		uint32_t Mixed(uint32_t x, uint32_t y, uint32_t z, uint32_t salt) {
			uint32_t word = x * 0x8da6b343u ^ y * 0xd8163841u ^ z * 0xcb1ab31fu ^ salt;
			word = (word ^ (word >> 16)) * 0x7feb352du;
			word = (word ^ (word >> 15)) * 0x846ca68bu;
			return word ^ (word >> 16);
		}

		// @param cells How many of them are in a tile, or zero for noise that never repeats.
		double Smooth(const PlanetPlace &at, uint32_t cells, uint32_t salt) {
			std::array<double, 3> low{}, ease{};
			for (size_t lane = 0; lane < 3; ++lane) {
				low[lane] = std::floor(at[lane]);
				ease[lane] = detail::Smooth(at[lane] - low[lane]);
			}
			std::array<double, 8> corners{};
			for (uint32_t corner = 0; corner < 8; ++corner) {
				const std::array<uint32_t, 3> step{corner & 1u, corner >> 1u & 1u, corner >> 2u};
				std::array<uint32_t, 3> cell{};
				for (size_t lane = 0; lane < 3; ++lane) {
					cell[lane] = uint32_t(int32_t(int64_t(low[lane]))) + step[lane];
					if (cells != 0) cell[lane] %= cells;
				}
				const uint32_t word = Mixed(cell[0], cell[1], cell[2], salt);
				double sum = 0.0;
				for (uint32_t lane = 0; lane < 3; ++lane)
					sum += (double(word >> (lane * 10u) & 1023u) / 511.5 - 1.0) *
						   (at[lane] - low[lane] - double(step[lane]));
				corners[corner] = sum;
			}
			const auto across = [&](size_t corner) {
				return detail::Mix(corners[corner], corners[corner + 1], ease[0]);
			};
			return detail::Mix(
				detail::Mix(across(0), across(2), ease[1]),
				detail::Mix(across(4), across(6), ease[1]),
				ease[2]
			);
		}

		double Rough(PlanetPlace at, int octaves, double keep, uint32_t salt) {
			double sum = 0.0, much = 1.0;
			for (int octave = 0; octave < octaves; ++octave, much *= keep) {
				sum += Smooth(at, 0, salt + uint32_t(octave) * 7919u) * much;
				for (double &lane : at)
					lane *= 2.13;
			}
			return sum;
		}

		PlanetPlace Moved(const PlanetPlace &at, double times, double on) {
			return {at[0] * times + on, at[1] * times + on, at[2] * times + on};
		}

		// --- the tile of `planet-cloud-noise.comp` -----------------------------------

		// One in the middle of a lump and zero between them.
		double Lumps(const PlanetPlace &at, uint32_t cells, uint32_t salt) {
			std::array<int32_t, 3> base{};
			std::array<double, 3> inside{};
			for (size_t lane = 0; lane < 3; ++lane) {
				const double scaled = at[lane] * double(cells), low = std::floor(scaled);
				base[lane] = int32_t(low), inside[lane] = scaled - low;
			}
			const auto wrapped = [&](int32_t cell) { return uint32_t(cell + int32_t(cells)) % cells; };
			double nearest = 1.0;
			for (int32_t z = -1; z <= 1; ++z)
				for (int32_t y = -1; y <= 1; ++y)
					for (int32_t x = -1; x <= 1; ++x) {
						const uint32_t word = Mixed(
							wrapped(base[0] + x),
							wrapped(base[1] + y),
							wrapped(base[2] + z),
							salt * 0x9e3779b9u
						);
						const double a = double(x) + double(word & 1023u) / 1023.0 - inside[0];
						const double b = double(y) + double(word >> 10 & 1023u) / 1023.0 - inside[1];
						const double c = double(z) + double(word >> 20 & 1023u) / 1023.0 - inside[2];
						nearest = std::min(nearest, a * a + b * b + c * c);
					}
			return 1.0 - std::sqrt(nearest);
		}

		// Its red at a place in the tile, each from 0 to 1.
		double TileAt(const PlanetPlace &at) {
			double smooth = 0.0, much = 0.55;
			for (uint32_t octave = 0; octave < 4; ++octave, much *= 0.55) {
				const uint32_t cells = 6u << octave;
				smooth += Smooth(Moved(at, double(cells), 0.0), cells, octave * 0x9e3779b9u) * 1.2 * much;
			}
			const double coarse =
				Lumps(at, 8, 11) * 0.6 + Lumps(at, 16, 12) * 0.28 + Lumps(at, 32, 13) * 0.12;
			constexpr double MEAN = 0.7185, WIDE = 2.236 * 0.211;
			return detail::Step(MEAN - WIDE, MEAN + WIDE, 1.5 * coarse + 0.75 * smooth);
		}

		// --- a picture as a sampler reads it -----------------------------------------

		// The face a way goes through, and where in it in texels, whose middles are at a half.
		struct OnFace {
			uint32_t Face = 0;
			double Column = 0.0, Row = 0.0;
		};
		OnFace FaceOf(const PlanetPlace &way, uint32_t side) {
			const double x = std::abs(way[0]), y = std::abs(way[1]), z = std::abs(way[2]);
			OnFace out;
			double u = 0.0, v = 0.0, major = 1.0;
			if (z >= x && z >= y) {
				out.Face = way[2] < 0.0 ? 5 : 4, major = z;
				u = way[2] < 0.0 ? -way[0] : way[0], v = -way[1];
			} else if (y >= x) {
				out.Face = way[1] < 0.0 ? 3 : 2, major = y;
				u = way[0], v = way[1] < 0.0 ? -way[2] : way[2];
			} else {
				out.Face = way[0] < 0.0 ? 1 : 0, major = x;
				u = way[0] < 0.0 ? way[2] : -way[2], v = -way[1];
			}
			out.Column = (u / major + 1.0) * 0.5 * double(side);
			out.Row = (v / major + 1.0) * 0.5 * double(side);
			return out;
		}
		// The way through the middle of a texel. One past an edge lies on the plane of the face too.
		PlanetPlace WayOf(uint32_t side, uint32_t face, int32_t column, int32_t row) {
			const double x = (double(column) + 0.5) / double(side) * 2.0 - 1.0;
			const double y = (double(row) + 0.5) / double(side) * 2.0 - 1.0;
			switch (face) {
			case 0:
				return Unit({1.0, -y, -x});
			case 1:
				return Unit({-1.0, -y, x});
			case 2:
				return Unit({x, 1.0, y});
			case 3:
				return Unit({x, -1.0, -y});
			case 4:
				return Unit({x, -y, 1.0});
			default:
				return Unit({-x, -y, -1.0});
			}
		}

		// Mixes the four texels round a place. `at(column, row, share)` is called for each.
		template <class Function> void EachTexel(const OnFace &on, Function &&at) {
			const double column = std::floor(on.Column - 0.5), row = std::floor(on.Row - 0.5);
			const double right = on.Column - 0.5 - column, below = on.Row - 0.5 - row;
			for (int32_t corner = 0; corner < 4; ++corner) {
				const int32_t x = corner & 1, y = corner >> 1;
				at(int32_t(column) + x,
				   int32_t(row) + y,
				   (x != 0 ? right : 1.0 - right) * (y != 0 ? below : 1.0 - below));
			}
		}

		// As eight bits of a picture keep it.
		float InByte(double value) {
			return float(std::floor(std::clamp(value, 0.0, 1.0) * 255.0 + 0.5) / 255.0);
		}

		// What was worked out for some whole number of texels, on this thread.
		template <class Value, size_t COUNT> struct Shelf {
			struct Row {
				uint64_t Key = 0;
				Value Is{};
			};
			std::array<Row, COUNT> Rows{};

			template <class Make> const Value &Get(uint64_t key, Make &&make) {
				key = std::max<uint64_t>(key, 1);
				Row &row = Rows[key % COUNT];
				if (row.Key != key) {
					row.Is = make();
					row.Key = key;
				}
				return row.Is;
			}
		};
		uint64_t TexelKey(uint64_t key, uint32_t face, int32_t column, int32_t row) {
			return detail::Mix(
				key + (uint64_t(face) << 48 | uint64_t(uint16_t(column)) << 24 | uint16_t(row))
			);
		}

		// How much taller than fair weather the clouds of a preset stand.
		float CloudTaller(CloudComputeShader shader) {
			return shader == CloudComputeShader::Storm	   ? 0.45f
				   : shader == CloudComputeShader::Stratus ? -0.12f
														   : 0.0f;
		}
	}

	double PlanetAirTop(const Environment &environment, const TerrainPlanet &planet) {
		const AtmosphereProcedural plain,
			&more = environment.HasAtmosphereCompute ? environment.AirCompute : plain;
		if (!planet.HasAir || !more.Enabled) return 0.0;
		const double low = std::min(std::sqrt(double(planet.Radius) / double(more.PlanetRadius)), 1.0);
		return 100'000.0 * low * (double(more.Height) / double(plain.Height));
	}

	PlanetCloudHeights PlanetCloudHeightsOf(const Environment &environment, const TerrainPlanet &planet) {
		const CloudCompute &volume = environment.CloudVolume;
		PlanetCloudHeights out;
		out.Scale = std::min(CLOUD_AIR_SHARE * PlanetAirTop(environment, planet) / CLOUD_TOP_METRES, 1.0);
		out.Base = std::max(double(volume.Height) * CLOUD_HEIGHT_METRES, 100.0) * out.Scale;
		out.Thick = std::max(double(volume.Thickness) * CLOUD_HEIGHT_METRES, 50.0) * out.Scale;
		out.Top = std::max(CLOUD_TOP_METRES * out.Scale, out.Base + 1.5 * out.Thick);
		return out;
	}

	std::array<double, 4>
	PlanetCloudTiles(const Environment &environment, const PlanetCloudHeights &heights) {
		const double single =
			std::max(double(environment.CloudVolume.CellSize) * CLOUD_CELL_METRES, 60.0) * heights.Scale;
		return {single * 41.3, single * 8.0, single * 2.31, single * 0.437};
	}

	PlanetWind PlanetWindOf(const Environment &environment, const TerrainPlanet &planet) {
		PlanetWind wind;
		const Clouds &layer = environment.CloudLayer;
		// The axis of `PlanetWindAxis`, worked out in this file for the same bits on every machine.
		const double x = double(layer.WindDirection.Y), y = double(layer.WindDirection.X);
		const double much = std::sqrt(x * x + y * y);
		if (!(much > 1e-6) || !std::isfinite(much)) return wind;
		wind.Axis = {x / much, y / much, 0.0};
		wind.Rate = double(layer.WindSpeed) / double(planet.Radius);
		return wind;
	}

	PlanetTurn PlanetTurned(const PlanetWind &wind, double seconds) {
		const double turns = wind.Rate * seconds / (2.0 * PI);
		const detail::Wave by =
			std::isfinite(turns) ? Turning(turns - std::floor(turns)) : detail::Wave{0.0, 1.0};
		return {
			TurnedAbout({1.0, 0.0, 0.0}, wind.Axis, by),
			TurnedAbout({0.0, 1.0, 0.0}, wind.Axis, by),
			TurnedAbout({0.0, 0.0, 1.0}, wind.Axis, by),
		};
	}

	PlanetCloudCover
	PlanetCloudCoverOf(const Environment &environment, const TerrainPlanet &planet, double seconds) {
		if (!std::isfinite(seconds)) seconds = 0.0;
		PlanetCloudCover out;
		const PlanetWind wind = PlanetWindOf(environment, planet);
		out.Back = PlanetTurned(wind, seconds);
		const uint64_t seed = MixSignature(environment.CloudVolume.Seed, planet.Seed);
		const double changed = seconds / CLOUD_CHANGE_SECONDS;
		out.Change = {0.77 * changed, 0.21 * changed, -0.6 * changed};
		out.Salt = uint32_t(seed & 0xffffffu);
		out.Asked = environment.CloudLayer.Cover;
		out.Taller = CloudTaller(environment.CloudVolume.Shader);
		for (size_t index = 0; index < PLANET_STORMS; ++index) {
			// Each lives for some hours, and then another one comes up elsewhere.
			const auto chance = [&](uint64_t life, uint64_t which) {
				return Chance(seed, (life * PLANET_STORMS + index) * 16 + which);
			};
			const double lasts = 10'000.0 + 14'000.0 * Chance(seed ^ 0x5707, index);
			const double lived = seconds / lasts + Chance(seed ^ 0x90a5, index);
			const double life = std::floor(lived), age = lived - life;
			const uint64_t which = uint64_t(int64_t(life));
			const bool tropic = index < 9, south = index % 2 != 0;
			const double latitude = tropic ? 9.0 + 14.0 * chance(which, 0) : 36.0 + 26.0 * chance(which, 0);
			const detail::Wave up = Turning((south ? -latitude : latitude) / 360.0);
			const detail::Wave round = Turning(chance(which, 1) - 0.5);
			const double middle = (life + 0.5 - Chance(seed ^ 0x90a5, index)) * lasts;
			const double swells = Turning(0.5 * age).Sine;
			const double strength =
				(swells > 0.0 ? Exp(0.8 * Log(swells)) : 0.0) * (0.55 + 0.45 * chance(which, 3));
			out.Storms[index] = {
				TurnedBack(
					PlanetTurned(wind, middle), {up.Cosine * round.Sine, up.Sine, up.Cosine * round.Cosine}
				),
				tropic ? 0.055 + 0.05 * chance(which, 2) : 0.11 + 0.14 * chance(which, 2),
				strength,
				south ? -1.0 : 1.0,
				tropic ? std::clamp((strength - 0.65) * 6.0, 0.0, 1.0) : 0.0,
			};
		}
		return out;
	}

	PlanetCloudClimate PlanetCloudClimateAt(const PlanetGround &ground, const PlanetPlace &way) {
		const TerrainPlanet &planet = ground.Planet();
		const double cell = double(planet.Radius) * PI * 0.5 / double(PLANET_CLOUD_CLIMATE_SIDE);
		const double sea = planet.HasSea ? double(planet.SeaLevel) : -1e9;
		// Whole land that stands this high in the wind lifts all of the air.
		const double high = std::max(ground.Highest() * 0.25, 1.0);
		// What prevails: from the east along the equator, from the west in the middle latitudes,
		// and towards the equator between. `Clouds::WindDirection` may change by the frame.
		const PlanetPlace beside{way[2], 0.0, -way[0]}, over = Cross(way, beside);
		const detail::Wave lying = WaveOfRadians(3.0 * Arcsine(way[1]));
		const double far = 1.6 * cell / double(planet.Radius);
		PlanetPlace from;
		for (size_t lane = 0; lane < 3; ++lane)
			from[lane] = way[lane] + (lying.Cosine * beside[lane] + lying.Sine * over[lane]) * far;
		const double here = std::max(ground.HeightAt(way, cell), sea);
		const double before = std::max(ground.HeightAt(Unit(from), cell), sea);
		const double lift = std::clamp((here - before) / high, 0.0, 1.0);
		return {
			PlanetTexelAt(ground, way).Moisture,
			uint8_t(std::floor(lift * 255.0 + 0.5)),
			uint8_t(here <= sea ? 255 : 0),
			255
		};
	}

	bool HasPlanetClouds(const Environment &environment) {
		return environment.Planets.Any() && environment.HasClouds && environment.CloudLayer.Enabled &&
			   !environment.HasWeatherCompute && environment.CloudLayer.Cover > 0.0f &&
			   environment.CloudLayer.Density > 0.0f;
	}

	std::optional<PlanetWeather> PlanetWeather::Of(
		const Environment &environment, const TerrainPlanet &planet, std::shared_ptr<const PlanetGround> land
	) {
		if (!HasPlanetClouds(environment) || !(PlanetAirTop(environment, planet) > 0.0)) return std::nullopt;
		PlanetWeather out;
		out.Planet = planet;
		out.Heights = PlanetCloudHeightsOf(environment, planet);
		out.Tiles = PlanetCloudTiles(environment, out.Heights);
		const double time = std::isfinite(environment.CloudTime) ? environment.CloudTime : 0.0;
		const double step = std::floor(time / PLANET_CLOUD_STEP) * PLANET_CLOUD_STEP;
		const PlanetWind wind = PlanetWindOf(environment, planet);
		uint64_t key = MixSignature(environment.CloudVolume.Seed, PlanetSignature(planet));
		key = MixSignature(key, land != nullptr ? land->Signature() : 0);
		for (const double value :
			 {step,
			  double(environment.CloudLayer.Cover),
			  double(environment.CloudVolume.Shader),
			  wind.Axis[0],
			  wind.Axis[1],
			  wind.Rate})
			key = MixSignature(key, std::bit_cast<uint64_t>(value));
		out.Key = key;
		thread_local Shelf<PlanetCloudCover, 4> covers;
		out.Cover = covers.Get(key, [&] { return PlanetCloudCoverOf(environment, planet, step); });
		out.Turned = PlanetTurned(wind, time);
		out.Strength = environment.Rain.Enabled ? double(environment.Rain.Strength) : 0.0;
		out.Land = std::move(land);
		return out;
	}

	PlanetWeather::Texel PlanetWeather::CoverAt(uint32_t face, int32_t column, int32_t row) const {
		thread_local Shelf<Texel, 1024> texels;
		return texels.Get(TexelKey(Key, face, column, row), [&]() -> Texel {
			const PlanetPlace way = WayOf(PLANET_CLOUD_SIDE, face, column, row);
			PlanetPlace over{};
			for (size_t lane = 0; lane < 3; ++lane)
				over[lane] = way[0] * Cover.Back[0][lane] + way[1] * Cover.Back[1][lane] +
							 way[2] * Cover.Back[2][lane];
			double moist = 128.0 / 255.0, lift = 0.0, sea = Planet.HasSea ? 1.0 : 0.0;
			if (Land != nullptr) {
				thread_local Shelf<PlanetCloudClimate, 256> climates;
				moist = sea = 0.0;
				const OnFace on = FaceOf(over, PLANET_CLOUD_CLIMATE_SIDE);
				EachTexel(on, [&](int32_t x, int32_t y, double share) {
					const PlanetCloudClimate at =
						climates.Get(TexelKey(Land->Signature(), on.Face, x, y), [&] {
							return PlanetCloudClimateAt(
								*Land, WayOf(PLANET_CLOUD_CLIMATE_SIDE, on.Face, x, y)
							);
						});
					moist += share * at.Moisture / 255.0;
					lift += share * at.Lift / 255.0;
					sea += share * at.Sea / 255.0;
				});
			}
			const double away = std::abs(Arcsine(over[1])) * (180.0 / PI);
			const uint32_t salt = Cover.Salt;

			// Storms wind the weather round themselves.
			PlanetPlace at = way;
			double storm = 0.0, tall = 0.0, dry = 0.0, eye = 1.0;
			for (const PlanetCloudCover::Storm &one : Cover.Storms) {
				if (one.Strength <= 0.0) continue;
				const PlanetPlace from{way[0] - one.At[0], way[1] - one.At[1], way[2] - one.At[2]};
				const double far = std::sqrt(Dot(from, from)) / one.Wide, square = far * far;
				if (far > 3.0) continue;
				at = TurnedAbout(
					at, one.At, WaveOfRadians(one.Strength * one.Winds * Exp(-square * 1.6) * 4.5)
				);
				const PlanetPlace aside = Unit(Cross(
					std::abs(one.At[1]) < 0.9 ? PlanetPlace{0.0, 1.0, 0.0} : PlanetPlace{1.0, 0.0, 0.0},
					one.At
				));
				// The cosine of twice the angle round it and some more, without that angle.
				const double x = Dot(from, aside), y = Dot(from, Cross(one.At, aside));
				const double out = std::max(x * x + y * y, 1e-30);
				const detail::Wave winds = WaveOfRadians(one.Winds * 5.5 * Log(far + 0.08));
				const double arm =
					0.5 + 0.5 * ((x * x - y * y) / out * winds.Cosine - 2.0 * x * y / out * winds.Sine);
				const double body =
					one.Strength * Exp(-square * 1.1) * detail::Mix(arm, 1.0, Exp(-square * 7.0));
				storm = std::max(storm, body);
				tall = std::max(tall, body * Exp(-square * 1.8));
				dry = std::max(dry, one.Strength * (1.0 - arm) * Exp(-(far - 0.9) * (far - 0.9) * 3.0));
				eye *= detail::Mix(1.0, detail::Step(0.03, 0.075, far), one.Eye);
			}

			PlanetPlace place{};
			for (size_t lane = 0; lane < 3; ++lane)
				place[lane] = at[lane] * (lane == 1 ? 1.65 : 1.0) * 3.1 + Cover.Change[lane] +
							  double(salt >> (lane * 8) & 255u);
			const double pullX = Rough(Moved(place, 0.8, 0.0), 3, 0.55, salt + 1u);
			const double pullY = 0.6 * Rough(Moved(place, 0.8, 31.7), 3, 0.55, salt + 2u);
			const double pullZ = Rough(Moved(place, 0.8, 77.1), 3, 0.55, salt + 3u);
			const PlanetPlace pulled{place[0] + pullX * 1.5, place[1] + pullY * 1.5, place[2] + pullZ * 1.5};
			const double fed = detail::Mix(0.35 + 0.65 * detail::Step(0.1, 0.6, moist), 1.0, sea);
			storm *= fed;
			tall *= fed;
			const double weather = detail::Step(-0.55, 0.55, Rough(pulled, 8, 0.6, salt + 4u));

			const double middling = detail::Step(26.0, 42.0, away) * (1.0 - detail::Step(66.0, 80.0, away));
			double front = 0.0;
			if (middling > 0.0) {
				const double air = Rough(
					{place[0] * 0.62 + pullX * 1.1 + 13.0,
					 place[1] * 0.62 + pullY * 1.1 + 13.0,
					 place[2] * 0.62 + pullZ * 1.1 + 13.0},
					6,
					0.5,
					salt + 5u
				);
				front = middling * Exp(-air * air * 420.0) *
						detail::Step(-0.25, 0.25, Smooth(Moved(place, 0.9, 5.0), 0, salt + 6u));
			}

			const double waver = away + 9.0 * pullX;
			const double wet = Exp(-waver * waver / 90.0);
			const double still = Exp(-(waver - 24.0) * (waver - 24.0) / 110.0);
			double share = 0.38 + 0.24 * wet - 0.25 * still + 0.16 * middling;
			share *= detail::Mix(detail::Mix(0.22, 1.25, moist), 1.0, sea);
			share += 0.45 * lift * (0.35 + moist);
			share = std::clamp(share, 0.0, 0.95);
			const double asked = double(Cover.Asked);
			share = asked <= 0.5 ? share * 2.0 * asked : 1.0 - (1.0 - share) * 2.0 * (1.0 - asked);
			const double much = std::clamp(asked * 2.0, 0.0, 1.0);

			double cover =
				std::clamp((weather - (1.0 - share)) / 0.7 + 0.5, 0.0, 1.0) * detail::Step(0.0, 0.12, share);
			cover = std::max(cover, front * (0.55 + 0.6 * weather) * much);
			cover = detail::Mix(cover, cover * 0.25, dry * 0.85);
			cover = std::max(cover, std::clamp(storm * 1.5 * (0.45 + weather), 0.0, 1.0) * much);

			const double heaps = detail::Step(
				0.55,
				0.85,
				0.5 + 0.8 * Rough(
								{at[0] * 26.0 + Cover.Change[0] * 5.0,
								 at[1] * 26.0 + Cover.Change[1] * 5.0,
								 at[2] * 26.0 + Cover.Change[2] * 5.0},
								4,
								0.55,
								salt + 7u
							)
			);
			tall = std::max(
				tall,
				std::max(
					front * 0.75, std::max(wet * heaps * detail::Step(0.35, 0.8, cover), 0.35 * lift * cover)
				)
			);
			tall = std::clamp(tall * eye + 0.12 * cover + double(Cover.Taller) * cover, 0.0, 1.0);
			cover *= eye;

			// What is thick and tall rains, a closed sky drizzles, and over a desert it dries up on the way.
			const double damp = detail::Mix(detail::Step(0.12, 0.4, moist), 1.0, sea);
			const double rain = damp * std::max(
										   detail::Step(0.3, 0.95, tall) * detail::Step(0.3, 0.75, cover),
										   0.05 * detail::Step(0.8, 1.0, cover)
									   );
			return {InByte(cover), InByte(tall), InByte(std::sqrt(rain))};
		});
	}

	PlanetWeatherAt PlanetWeather::At(const PlanetPlace &way, double altitude) const {
		PlanetWeatherAt out;
		const PlanetPlace turned = TurnedBack(Turned, way);
		const OnFace on = FaceOf(turned, PLANET_CLOUD_SIDE);
		double share = 0.0, tall = 0.0, store = 0.0;
		EachTexel(on, [&](int32_t column, int32_t row, double part) {
			const Texel texel = CoverAt(on.Face, column, row);
			share += part * double(texel.Share);
			tall += part * double(texel.Tall);
			store += part * double(texel.Rain);
		});
		out.Cover = float(share), out.Tall = float(tall);
		if (!(share > 0.0)) return out;

		// The clouds a little over their base, where they are flat below: `PlanetCloudRain`.
		const double far = double(Planet.Radius) + Heights.Base + Heights.Thick;
		const auto noise = [&](size_t size) {
			PlanetPlace at{};
			for (size_t lane = 0; lane < 3; ++lane) {
				at[lane] = turned[lane] * far / Tiles[size];
				at[lane] -= std::floor(at[lane]);
			}
			return TileAt(at);
		};
		const double sum = 0.5 + (noise(0) - 0.5) * 0.34 + (noise(1) - 0.5) * 0.48;
		const double over = 0.5 - 0.82 * SineOfThird(std::clamp(2.0 * share - 1.0, -1.0, 1.0)) +
							0.25 * (1.0 - detail::Step(0.0, 0.03, share));
		out.Cloud = float(detail::Step(over - 0.07, over + 0.07, sum));
		const double falls = double(PLANET_RAIN_MILLIMETRES_PER_HOUR) * Strength * store * store *
							 detail::Step(over + 0.03, over + 0.25, sum) *
							 (1.0 - detail::Step(Heights.Base, Heights.Base + Heights.Thick, altitude));
		if (!(falls > 0.0)) return out;
		const double degrees = Land != nullptr
								   ? double(Land->ClimateAt(way, altitude).Temperature)
								   : double(Planet.Temperature) - (way[1] * way[1] - 1.0 / 3.0) * 45.0 -
										 std::max(altitude, 0.0) * 0.0065;
		const double melts =
			detail::Step(double(PLANET_SNOW_CELSIUS[0]), double(PLANET_SNOW_CELSIUS[1]), degrees);
		out.RainMillimetresPerHour = float(falls * melts);
		out.SnowMillimetresPerHour = float(falls * (1.0 - melts) * double(PLANET_SNOW_SHARE));
		return out;
	}
}
