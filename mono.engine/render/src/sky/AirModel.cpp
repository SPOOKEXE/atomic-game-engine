// The numbers of the air of a planet, and the sums over its sky.

#include "AirModel.hpp"

#include "../RenderTypes.hpp"

#include <engine/scene/planets/PlanetWeather.hpp>
#include <engine/scene/terrain/RoundGround.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>

namespace engine::render {
	namespace {
		constexpr double PI = std::numbers::pi;
		// The sine of half the width of the sun as the Earth sees it.
		constexpr double SUN_HALF = 0.00465;
		constexpr double DENSITY = 0.395;

		glm::dvec3 Of(const core::Color3 &colour) {
			return {colour.R, colour.G, colour.B};
		}
		glm::dvec3 Of(const core::Vector3 &way) {
			return {way.X, way.Y, way.Z};
		}

		double Dip(double radius, double altitude) {
			return std::sqrt(altitude * (2.0 * radius + altitude)) / (radius + altitude);
		}

		// As `AirSlant` and `AirAlong` in the shader.
		//@{
		double Slant(double radii, double level) {
			const double far = std::sqrt(0.5 * radii) * level;
			return std::sqrt(0.5 * PI * radii) * 2.7889 /
				   (1.7889 * std::sqrt(PI) * far + std::sqrt(PI * far * far + 2.7889 * 2.7889));
		}
		glm::dvec4 Along(const AirNumbers &air, double altitude, double level) {
			glm::dvec4 parts;
			const double out = air.Radius + altitude, side = std::sqrt(std::max(1.0 - level * level, 0.0));
			const double lowest = std::max(altitude - out * (level * level / (1.0 + side)), 0.0);
			for (int part = 0; part < 4; ++part) {
				const double thins = air.Thins[part];
				const double one = std::exp(-altitude / thins) * Slant(out / thins, std::abs(level));
				parts[part] =
					thins *
					(level >= 0.0
						 ? one
						 : std::max(
							   2.0 * std::exp(-lowest / thins) * Slant(out / thins * side, 0.0) - one, 0.0
						   ));
			}
			return parts;
		}
		//@}

		glm::dvec3 Takes(const AirNumbers &air, const glm::dvec4 &parts) {
			return parts.x * air.Gas + parts.y * air.HazeTakes + std::max(parts.z - parts.w, 0.0) * air.Ozone;
		}

		double FloorOf(const AirNumbers &air, size_t floor) {
			const double share = double(floor) / double(AIR_FLOORS - 1);
			return air.Top * share * share;
		}

		// As `AirSunRow` in the shader, the other way round from `AirSunOfRow`.
		double AirRowOfSun(double over) {
			const double at = over < 0.0 ? 0.25 - 0.25 * std::sqrt(std::min(-over / 0.35, 1.0))
										 : 0.25 + 0.75 * std::sqrt(std::min(over, 1.0));
			return at * double(AIR_SUNS - 1);
		}

		// As `AirEcho` in the shader.
		glm::dvec3 EchoAt(const AirNumbers &air, const AirTables &tables, double altitude, double over) {
			const double row = AirRowOfSun(over);
			const double height =
				std::sqrt(std::clamp(altitude / air.Top, 0.0, 1.0)) * double(AIR_FLOORS - 1);
			const size_t sun = std::min(size_t(row), AIR_SUNS - 2);
			const size_t floor = std::min(size_t(height), AIR_FLOORS - 2);
			const auto on = [&](size_t which) {
				const glm::dvec3 *const table = &tables.Echo[which * AIR_SUNS + sun];
				return glm::mix(table[0], table[1], row - double(sun));
			};
			return glm::mix(on(floor), on(floor + 1), height - double(floor));
		}

		struct Ray {
			// What one scattering of sunlight sends along the ray.
			glm::dvec3 Once{0.0};
			// And of light that comes from all sides, one of it from each.
			glm::dvec3 All{0.0};
		};

		// Up a ray from `altitude`, to the end of the air or to the ground. With `tables` the first
		// scattering goes by its angle and later light is in it; without them it goes to all sides alike.
		Ray March(
			const AirNumbers &air,
			const AirTables *tables,
			double altitude,
			const glm::dvec3 &way,
			const glm::dvec3 &toSun
		) {
			const double out = air.Radius + altitude, ahead = out * way.y;
			const double over = altitude * (2.0 * air.Radius + altitude), into = ahead * ahead - over;
			const bool lands = way.y < 0.0 && into > 0.0;
			const double edge = (air.Top - altitude) * (2.0 * air.Radius + air.Top + altitude);
			const double ends = lands ? over / (-ahead + std::sqrt(into))
									  : edge / (ahead + std::sqrt(std::max(ahead * ahead + edge, 0.0)));
			const double along = glm::dot(way, toSun), g = air.Ahead;
			const double gasWay = tables ? 3.0 / (16.0 * PI) * (1.0 + along * along) : 0.25 / PI;
			const double hazeWay = tables ? 3.0 / (8.0 * PI) * (1.0 - g * g) * (1.0 + along * along) /
												((2.0 + g * g) * std::pow(1.0 + g * g - 2.0 * g * along, 1.5))
										  : 0.25 / PI;
			Ray ray;
			glm::dvec3 through{1.0};
			constexpr int STEPS = 24;
			double last = 0.0;
			for (int step = 0; step < STEPS; ++step) {
				const double share = double(step + 1) / STEPS, next = ends * share * share;
				const double wide = next - last, at = 0.5 * (last + next);
				const double middle = std::sqrt(out * out + at * (2.0 * ahead + at));
				const double high = std::max(middle - air.Radius, 0.0);
				glm::dvec4 dense;
				for (int part = 0; part < 4; ++part)
					dense[part] = std::exp(-high / air.Thins[part]);
				const glm::dvec3 gas = dense.x * air.Gas, haze = dense.y * air.Haze,
								 takes = Takes(air, dense);
				const double sun = (out * toSun.y + at * along) / middle;
				const glm::dvec3 leaves = glm::exp(-takes * wide);
				const glm::dvec3 share_ = through * (1.0 - leaves) / glm::max(takes, glm::dvec3(1e-15));
				glm::dvec3 light = SunThroughAir(air, high, sun) * (gas * gasWay + haze * hazeWay);
				if (tables != nullptr)
					light += (gas + haze) * EchoAt(air, *tables, high, sun + Dip(air.Radius, high));
				ray.Once += share_ * light;
				ray.All += share_ * (gas + haze);
				through *= leaves;
				last = next;
			}
			if (lands) {
				const double sun = (out * toSun.y + ends * along) / air.Radius;
				ray.Once += through * SunThroughAir(air, 0.0, sun) * std::max(sun, 0.0) * air.Ground / PI;
			}
			return ray;
		}

		// Ways spread evenly over the sky from straight up down to a cosine of `lowest`.
		template <class Each> void OverTheSky(int count, double lowest, const Each &each) {
			for (int index = 0; index < count; ++index) {
				const double level = 1.0 - (1.0 - lowest) * (double(index) + 0.5) / double(count);
				const double turn = double(index) * PI * (3.0 - std::sqrt(5.0));
				const double side = std::sqrt(1.0 - level * level);
				each(glm::dvec3{side * std::cos(turn), level, side * std::sin(turn)});
			}
		}

		AirTables Work(const AirNumbers &air) {
			AirTables tables;
			if (!(air.Top > 0.0)) return tables;
			const auto toSun = [&](size_t row, double altitude) {
				const double level = std::clamp(AirSunOfRow(row) - Dip(air.Radius, altitude), -1.0, 1.0);
				return glm::dvec3{std::sqrt(1.0 - level * level), level, 0.0};
			};
			constexpr int WAYS = 64;
			for (size_t floor = 0; floor < AIR_FLOORS; ++floor)
				for (size_t row = 0; row < AIR_SUNS; ++row) {
					// Just inside, for at the very edge there is nothing to scatter.
					const double altitude = std::min(FloorOf(air, floor), 0.98 * air.Top);
					glm::dvec3 once{0.0}, all{0.0};
					OverTheSky(WAYS, -1.0, [&](const glm::dvec3 &way) {
						const Ray ray = March(air, nullptr, altitude, way, toSun(row, altitude));
						once += ray.Once / double(WAYS);
						all += ray.All / double(WAYS);
					});
					// Each later scattering is that share of the one before.
					tables.Echo[floor * AIR_SUNS + row] = once / glm::max(1.0 - all, glm::dvec3(0.02));
				}
			constexpr int SKY_WAYS = 128;
			for (size_t row = 0; row < AIR_SUNS; ++row) {
				glm::dvec3 light{0.0};
				OverTheSky(SKY_WAYS, 0.0, [&](const glm::dvec3 &way) {
					light += March(air, &tables, 0.0, way, toSun(row, 0.0)).Once * way.y * 2.0 * PI /
							 double(SKY_WAYS);
				});
				tables.Sky[row] = light;
			}
			return tables;
		}
	}

	double AirSunOfRow(size_t row) {
		const double at = double(row) / double(AIR_SUNS - 1), low = (0.25 - at) / 0.25,
					 high = (at - 0.25) / 0.75;
		return at < 0.25 ? -0.35 * low * low : high * high;
	}

	glm::dvec3 SunThroughAir(const AirNumbers &air, double altitude, double level) {
		const double over = level + Dip(air.Radius, altitude);
		const double share = std::clamp(0.5 + 0.5 * over / SUN_HALF, 0.0, 1.0);
		if (share <= 0.0) return glm::dvec3{0.0};
		return share * share * (3.0 - 2.0 * share) * glm::exp(-Takes(air, Along(air, altitude, level)));
	}

	AirNumbers AirNumbersOf(const scene::Environment &environment, const scene::TerrainPlanet &planet) {
		AirNumbers air;
		air.Radius = double(planet.Radius);
		const scene::AtmosphereProcedural plain,
			&more = environment.HasAtmosphereCompute ? environment.AirCompute : plain;
		if (!planet.HasAir || !more.Enabled) return air;
		const scene::Atmosphere usual, &look = environment.HasAtmosphere ? environment.Air : usual;

		// A small body with the air of a big one would be all air. Its height goes with the root of the
		// radius, and as it is lower it is as much thicker, so that the sky over a head stays the same.
		const double low = std::min(std::sqrt(air.Radius / double(more.PlanetRadius)), 1.0);
		const double tall = double(more.Height) / double(plain.Height);
		air.Top = scene::PlanetAirTop(environment, planet);
		air.Thins *= low * tall;
		const double much = double(look.Density) / DENSITY / low;
		const glm::dvec3 tint = glm::max(Of(look.Colour), 0.0) / Of(usual.Colour);
		const glm::dvec3 takes = glm::max(Of(look.Decay), 0.0) / Of(usual.Decay);
		air.Gas = much * double(more.Rayleigh) * tint * glm::dvec3{5.802e-6, 13.558e-6, 33.1e-6};
		const double haze = much * double(more.Mie) * (1.0 + double(look.Haze));
		air.Haze = haze * tint * 3.996e-6;
		air.HazeTakes = air.Haze + haze * takes * 0.444e-6;
		air.Ozone = 2.5 * much * takes * glm::dvec3{0.650e-6, 1.881e-6, 0.085e-6};
		air.Ahead = std::min(0.8 + 0.015 * double(look.Glare), 0.95);
		switch (more.Shader) {
		case scene::AtmosphereProceduralShader::Earth:
			break;
		case scene::AtmosphereProceduralShader::Thin:
			air.Gas *= 0.25, air.Haze *= 0.25, air.HazeTakes *= 0.25, air.Ozone *= 0.25;
			break;
		case scene::AtmosphereProceduralShader::Mars:
			// Hardly any gas, and much fine red dust that keeps blue light for itself.
			air.Gas *= 0.02, air.Ozone *= 0.0;
			air.Thins.y = air.Thins.x * 1.3;
			air.HazeTakes = haze * glm::dvec3{8.0e-6};
			air.Haze = air.HazeTakes * tint * glm::dvec3{0.97, 0.88, 0.71};
			break;
		case scene::AtmosphereProceduralShader::Alien:
			air.Gas = air.Gas * glm::dvec3{1.2, 2.4, 0.35};
			break;
		}
		return air;
	}

	AirTables AirTablesOf(const AirNumbers &air) {
		struct Held {
			AirNumbers Air;
			AirTables Tables;
		};
		// One for each body near which a view may be at once.
		static std::mutex lock;
		static std::array<Held, scene::MAXIMUM_PLANETS> held;
		static size_t next = 0;
		const std::lock_guard guard(lock);
		for (const Held &one : held)
			if (one.Air == air) return one.Tables;
		held[next] = {air, Work(air)};
		const AirTables tables = held[next].Tables;
		next = (next + 1) % held.size();
		return tables;
	}

	PlaceRows PlaceRowsOf(
		const scene::WorldLighting &lighting, const core::Vector3 &eye, const scene::RoundGround *ground
	) {
		PlaceRows rows;
		const scene::PlanetSet &planets = lighting.EnvironmentState.Planets;
		const scene::PlanetPlace place{eye.X, eye.Y, eye.Z};
		const scene::PlanetSet::Body *const body = planets.Nearest(place);
		rows.Head[0] = {0.0f, 1.0f, 0.0f, 0.0f};
		rows.Head[1] = {eye.X, eye.Y, eye.Z, eye.Y};
		rows.Head[10] = rows.Head[11] = glm::vec4{1.0f};
		if (body == nullptr) return rows;

		const core::Vector3 up = planets.UpAt(place);
		rows.Head[0] = {up.X, up.Y, up.Z, body->Planet.Radius};
		rows.Head[1].w = float(planets.AltitudeAt(place));
		rows.Head[7] = glm::vec4(-Of(lighting.Direction), 0.0);
		// Both lists have the order of `PlanetsOf`.
		const size_t which = size_t(body - planets.Bodies.data());
		if (ground != nullptr && which < ground->Bodies().size()) {
			const scene::RoundGround::Body &drawn = ground->Bodies()[which];
			rows.Head[7].w = float(std::max(drawn.Radius - drawn.Inner, 0.0));
		}
		const glm::dvec3 sun = PI * Of(lighting.Direct);
		rows.Head[8] = glm::vec4(sun, 0.0);
		rows.Head[6].w = float(SUN_HALF);
		const AirNumbers air = AirNumbersOf(lighting.EnvironmentState, body->Planet);
		rows.Head[9] = glm::vec4(air.Ground / PI, 0.0);
		rows.Head[2] = glm::vec4(1.0 / air.Thins);
		const double altitude = std::max(planets.AltitudeAt(place), 0.0);
		const double level = -glm::dot(Of(lighting.Direction), Of(up));
		rows.Head[10] = glm::vec4(SunThroughAir(air, altitude, level), 1.0);
		rows.Head[11] = {0.0f, 0.0f, 0.0f, 1.0f};
		if (!(air.Top > 0.0)) return rows;
		rows.Head[3] = glm::vec4(air.Gas, air.Top);
		rows.Head[4] = glm::vec4(air.Haze, air.Ahead);
		rows.Head[5] = glm::vec4(air.HazeTakes, double(lighting.EnvironmentState.AirCompute.Samples));
		rows.Head[6] = glm::vec4(air.Ozone, SUN_HALF);
		const AirTables tables = AirTablesOf(air);
		for (size_t index = 0; index < tables.Echo.size(); ++index)
			rows.Table[index] = glm::vec4(tables.Echo[index], 0.0);
		// `OutdoorAmbient` is what the sky of the Earth gives at noon, and other air gives its share.
		static const glm::dvec3 USUAL = AirTablesOf(AirNumbersOf({}, {.Radius = 6'371'000.0f})).Sky.back();
		for (int part = 0; part < 3; ++part)
			rows.Table[size_t(part)].w = float(USUAL[part]);
		for (size_t index = 0; index < tables.Sky.size(); ++index)
			rows.Table[tables.Echo.size() + index] = glm::vec4(tables.Sky[index] / USUAL, 0.0);
		const double row = AirRowOfSun(level + Dip(air.Radius, altitude));
		const size_t sunRow = std::min(size_t(row), AIR_SUNS - 2);
		rows.Head[11] = glm::vec4(
			glm::mix(tables.Sky[sunRow], tables.Sky[sunRow + 1], row - double(sunRow)) / USUAL *
				std::exp(-altitude / air.Thins.x),
			1.0
		);
		return rows;
	}

	PlaceRows PlaceRows::WithAirBefore() const {
		PlaceRows rows = *this;
		// Few, for a mirror or a pane shows little of a far view.
		rows.Head[8].w = rows.Head[3].w > 0.0f ? 6.0f : 0.0f;
		return rows;
	}

	scene::WorldLighting LightingHere(scene::WorldLighting lighting, const PlaceRows &rows) {
		const auto lit = [](core::Color3 &colour, const glm::vec4 &share) {
			colour = {colour.R * share.x, colour.G * share.y, colour.B * share.z};
		};
		lit(lighting.Direct, rows.SunHere());
		lit(lighting.OutdoorAmbient, rows.SkyHere());
		if (auto &above = lighting.EnvironmentState.SkyAmbientAboveCloud) lit(*above, rows.SkyHere());
		return lighting;
	}

	void PutPlace(BeamUniforms &beams, const PlaceRows &rows) {
		static_assert(offsetof(BeamUniforms, Plane) == sizeof(rows.Table));
		static_assert(offsetof(BeamUniforms, Count) == sizeof(rows.Table) + sizeof(rows.Head));
		std::memcpy(&beams.Light, rows.Table.data(), sizeof(beams.Light));
		std::memcpy(&beams.Back, rows.Table.data() + 24, sizeof(beams.Back));
		std::memcpy(&beams.Plane, rows.Head.data(), sizeof(beams.Plane));
		std::memcpy(&beams.Region, rows.Head.data() + 6, sizeof(beams.Region));
	}
}
