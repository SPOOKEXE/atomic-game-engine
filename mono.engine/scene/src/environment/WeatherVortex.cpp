#include "environment/WeatherComputeRegistration.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/environment/GpuParticleField.hpp>
#include <engine/scene/environment/WeatherClock.hpp>
#include <engine/scene/environment/WeatherCompute.hpp>
#include <engine/scene/environment/WeatherVortex.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string_view>
#include <type_traits>
#include <utility>

namespace engine::scene {
	namespace {
		using core::Vector3;

		constexpr float EPSILON = 0.00001f;
		// Height the inflow layer and its roll occupy, in metres.
		constexpr float SURFACE_LAYER_METRES = 18.0f;
		// Speed at which tangential and inflow wind alone are fully destructive.
		constexpr float DESTRUCTIVE_METRES_PER_SECOND = 105.0f;
		// Speed at which the ground gives up all the loose material it has.
		constexpr float LOFTING_METRES_PER_SECOND = 60.0f;
		// Pressure the air loses on its way up a metre. Air drawn toward the middle condenses once it
		// has lost as much as it would on its way up to the cloud base.
		constexpr float HECTOPASCALS_PER_METRE = 0.12f;
		// Pressure past that point over which a funnel's wall goes from clear to thick.
		constexpr float CONDENSING_HECTOPASCALS = 4.0f;
		// How far the cloud sinks round a funnel as a share of its height, how far out as a share of the
		// influence radius, and how soft its lower side is.
		constexpr float WALL_DEPTH = 0.36f;
		constexpr float WALL_REACH = 0.95f;
		constexpr float WALL_EDGE_METRES = 60.0f;
		// Where it is no thicker than this it is not all there, and how far ahead of the storm it is.
		constexpr float WALL_THIN_METRES = 25.0f;
		constexpr float WALL_HASTE = 1.5f;
		// Where the small whirls go round, and how wide each is, in core radii.
		constexpr float SUCTION_ORBIT = 0.9f;
		constexpr float SUCTION_RADIUS = 0.2f;
		// How fast they go round, in radians a second. It is the same for all, so a storm that grows
		// does not make them jump.
		constexpr double SUCTION_RATE = 1.3;
		// Radians per second of the moving terms, in the order `VortexField::Phases` holds them: the
		// two phases of each turbulence axis, the roll's two variation terms and its travel, the
		// cloud's cellular drift and its streamline bands.
		constexpr double TURBULENCE_RATE = 1.7;
		constexpr std::array<double, 3> TURBULENCE_AXES{1.0, 0.71, 1.13};

		float UnitShare(float value) {
			return std::clamp(value, 0.0f, 1.0f);
		}

		float SmoothStep(float value) {
			const float x = UnitShare(value);
			return x * x * (3.0f - 2.0f * x);
		}

		// `first` and `second` carry the two ways the third coordinate enters.
		float Wave(float x, float y, float first, float second) {
			return std::sin(x * 1.37f + std::sin(y * 0.73f) + first) *
				   std::cos(second - x * 0.29f + y * 0.53f);
		}

		float Phase(double seconds, double rate) {
			constexpr double TURN = 2.0 * std::numbers::pi;
			const double angle = std::fmod(seconds * rate, TURN);
			return static_cast<float>(angle < 0 ? angle + TURN : angle);
		}

		float Ring(float radius, float centre, float width) {
			const float ratio = (radius - centre) / width;
			return std::exp(-ratio * ratio);
		}

		float Limited(float value, float minimum, float maximum, float fallback) {
			return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
		}

		Vector3 Limited(Vector3 value, float limit, Vector3 fallback) {
			return {
				Limited(value.X, -limit, limit, fallback.X),
				Limited(value.Y, -limit, limit, fallback.Y),
				Limited(value.Z, -limit, limit, fallback.Z)
			};
		}

		template <auto Member> void Control(ecs::ClassId owner, std::string_view name) {
			using Value = std::remove_cvref_t<decltype(std::declval<WeatherVortex &>().*Member)>;
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			if constexpr (std::is_same_v<Value, float>)
				property.Type = ecs::PropertyType::Float;
			else if constexpr (std::is_same_v<Value, bool>)
				property.Type = ecs::PropertyType::Bool;
			else if constexpr (std::is_same_v<Value, int32_t>)
				property.Type = ecs::PropertyType::Int32;
			else {
				static_assert(std::is_same_v<Value, Vector3>);
				property.Type = ecs::PropertyType::Vector3;
			}
			property.Size = sizeof(Value);
			property.Kind = ecs::PropertyKind::Field;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<WeatherVortex>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *output) {
				const auto *vortex = store.Get<WeatherVortex>(instance);
				if (vortex == nullptr) return false;
				*static_cast<Value *>(output) = vortex->*Member;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *input) {
				const auto *vortex = store.Get<WeatherVortex>(instance);
				if (vortex == nullptr) return false;
				WeatherVortex candidate = *vortex;
				candidate.*Member = *static_cast<const Value *>(input);
				candidate = ClampedWeatherVortex(candidate);
				if (candidate != *vortex) store.Set(instance, candidate);
				return true;
			};
			ecs::Classes::Computed(owner, property);
		}
	}

	WeatherVortex ClampedWeatherVortex(const WeatherVortex &vortex) {
		constexpr WeatherVortex DEFAULTS;
		constexpr float FASTEST = 1000.0f;
		constexpr float FARTHEST = 1048576.0f;
		WeatherVortex out = vortex;
		const auto limit = [&](float WeatherVortex::*member, float minimum, float maximum) {
			out.*member = Limited(out.*member, minimum, maximum, DEFAULTS.*member);
		};
		limit(&WeatherVortex::Energy, 0.0f, 1.0f);
		limit(&WeatherVortex::CoreRadiusMetres, 1.0f, 4096.0f);
		limit(&WeatherVortex::InfluenceRadiusMetres, 1.25f, 65536.0f);
		out.InfluenceRadiusMetres = std::max(out.InfluenceRadiusMetres, out.CoreRadiusMetres * 1.25f);
		limit(&WeatherVortex::TopHeightMetres, 50.0f, 32768.0f);
		limit(&WeatherVortex::Tightness, 0.75f, 18.0f);
		for (const auto speed :
			 {&WeatherVortex::TangentialMetresPerSecond,
			  &WeatherVortex::InflowMetresPerSecond,
			  &WeatherVortex::UpdraftMetresPerSecond,
			  &WeatherVortex::DowndraftMetresPerSecond,
			  &WeatherVortex::OutflowMetresPerSecond,
			  &WeatherVortex::TurbulenceMetresPerSecond})
			limit(speed, 0.0f, FASTEST);
		limit(&WeatherVortex::PressureDropHectopascals, 0.0f, 800.0f);
		for (const auto share :
			 {&WeatherVortex::Humidity, &WeatherVortex::GroundFriction, &WeatherVortex::DebrisDensity})
			limit(share, 0.0f, 1.0f);
		limit(&WeatherVortex::OriginSeconds, 0.0f, 1.0e9f);
		limit(&WeatherVortex::LifecycleSeconds, 0.0f, 86400.0f);
		limit(&WeatherVortex::CloudBaseMetres, 0.0f, 32768.0f);
		limit(&WeatherVortex::FunnelFlare, 0.0f, 1.0f);
		limit(&WeatherVortex::DebrisHeightMetres, 0.0f, 4096.0f);
		limit(&WeatherVortex::SwayMetres, 0.0f, 4096.0f);
		limit(&WeatherVortex::SuctionStrength, 0.0f, 1.0f);
		out.SuctionVortices = std::clamp(out.SuctionVortices, 0, MAX_SUCTION_VORTICES);
		out.LeanMetres = Limited(out.LeanMetres, 32768.0f, DEFAULTS.LeanMetres);
		out.UpperWindMetresPerSecond =
			Limited(out.UpperWindMetresPerSecond, FASTEST, DEFAULTS.UpperWindMetresPerSecond);
		out.TranslationMetresPerSecond =
			Limited(out.TranslationMetresPerSecond, FASTEST, DEFAULTS.TranslationMetresPerSecond);
		out.OriginMetres = Limited(out.OriginMetres, FARTHEST, DEFAULTS.OriginMetres);
		return out;
	}

	float VortexLifecycle(double seconds, float lifecycleSeconds) {
		if (!(lifecycleSeconds > 0)) return 1.0f;
		const double length = lifecycleSeconds;
		const auto phase = static_cast<float>(std::fmod(std::max(seconds, 0.0), length) / length);
		if (phase < 0.18f) return 0.12f + 0.63f * SmoothStep(phase / 0.18f);
		if (phase < 0.68f)
			return 0.75f + 0.18f * std::sin((phase - 0.18f) / 0.5f * std::numbers::pi_v<float>);
		const float x = (phase - 0.68f) / 0.32f;
		return 0.75f * (1.0f - x) + 0.08f * x;
	}

	VortexField PrepareVortex(const WeatherVortex &authored, double seconds) {
		const WeatherVortex vortex = ClampedWeatherVortex(authored);
		const double age = seconds - vortex.OriginSeconds;
		VortexField field;
		const auto moved = [&](float origin, float speed) {
			return static_cast<float>(origin + double(speed) * age);
		};
		field.CentreMetres = {
			moved(vortex.OriginMetres.X, vortex.TranslationMetresPerSecond.X),
			moved(vortex.OriginMetres.Y, vortex.TranslationMetresPerSecond.Y),
			moved(vortex.OriginMetres.Z, vortex.TranslationMetresPerSecond.Z)
		};
		field.Energy = vortex.Energy * VortexLifecycle(age, vortex.LifecycleSeconds);
		const float scale = std::sqrt(field.Energy);
		const float drop = vortex.PressureDropHectopascals;
		const float drive = std::clamp(
			0.55f + 0.45f * std::sqrt(drop * (0.30f + 0.70f * field.Energy) / 72.0f), 0.55f, 1.45f
		);
		field.CoreRadius = vortex.CoreRadiusMetres;
		field.InfluenceRadius = vortex.InfluenceRadiusMetres;
		field.TopHeight = vortex.TopHeightMetres;
		field.Tightness = vortex.Tightness;
		field.Tangential = vortex.TangentialMetresPerSecond * scale;
		field.Inflow = vortex.InflowMetresPerSecond * scale * drive;
		field.Updraft = vortex.UpdraftMetresPerSecond * scale;
		field.Downdraft = vortex.DowndraftMetresPerSecond * scale;
		field.Outflow = vortex.OutflowMetresPerSecond * scale;
		field.Turbulence = vortex.TurbulenceMetresPerSecond;
		field.PressureDeficit = drop * field.Energy;
		field.GroundFriction = vortex.GroundFriction;
		field.DebrisDensity = vortex.DebrisDensity;
		field.Rotation = vortex.CounterClockwise ? 1.0f : -1.0f;
		const Vector3 upper{vortex.UpperWindMetresPerSecond.X, 0.0f, vortex.UpperWindMetresPerSecond.Z};
		const float length = upper.Magnitude();
		field.UpperWind = upper * scale;
		if (length > EPSILON) field.UpperDirection = upper / length;
		field.Translation = vortex.TranslationMetresPerSecond;
		field.Condensation =
			vortex.Humidity * (drop / 100.0f) * 1.65f / std::max(vortex.UpdraftMetresPerSecond, 1.0f);
		field.WallMoisture = UnitShare(vortex.Humidity * (0.30f + drop / 100.0f) * scale);
		field.StreamlineScale =
			2.2f / std::max(
					   vortex.InflowMetresPerSecond + vortex.UpdraftMetresPerSecond * 0.75f +
						   vortex.TangentialMetresPerSecond * 0.18f,
					   1.0f
				   );
		for (size_t axis = 0; axis < TURBULENCE_AXES.size(); ++axis) {
			field.Phases[axis * 2] = Phase(seconds, TURBULENCE_RATE * TURBULENCE_AXES[axis] * 0.41);
			field.Phases[axis * 2 + 1] = Phase(seconds, TURBULENCE_RATE * TURBULENCE_AXES[axis] * 1.11);
		}
		field.Phases[6] = Phase(seconds, 1.7);
		field.Phases[7] = Phase(seconds, 1.0);
		field.Phases[8] = Phase(seconds, 0.9);
		field.Phases[9] = Phase(seconds, 0.11);
		field.Phases[10] = Phase(seconds, 0.28 + double(vortex.TurbulenceMetresPerSecond) * 0.006);
		field.Phases[11] = Phase(seconds, SUCTION_RATE);
		field.CloudBase = vortex.CloudBaseMetres;
		field.FunnelMoisture = 0.55f + 0.45f * vortex.Humidity;
		field.FunnelPower = 9.0f - 7.0f * vortex.FunnelFlare;
		field.DebrisHeight =
			vortex.DebrisHeightMetres > 0.0f ? vortex.DebrisHeightMetres : vortex.TopHeightMetres * 0.06f;
		field.Lean = {vortex.LeanMetres.X, 0.0f, vortex.LeanMetres.Z};
		field.Sway = vortex.SwayMetres;
		field.SuctionVortices = static_cast<float>(vortex.SuctionVortices);
		field.SuctionStrength = vortex.SuctionStrength;
		return field;
	}

	Vector3 VortexCentreline(const VortexField &field, float aboveMetres) {
		const float share = UnitShare(aboveMetres / field.TopHeight);
		// The foot stays where it is and the top stays in its cloud, so only what is between them snakes.
		const float loose = field.Sway * 4.0f * share * (1.0f - share);
		return field.Lean * (share * (2.0f - share)) + Vector3{
														   loose * std::sin(share * 9.5f - field.Phases[7]),
														   0.0f,
														   loose * std::cos(share * 7.3f - field.Phases[8])
													   };
	}

	// `resources/shaders/weather-vortex.glsl` mirrors this function term for term.
	VortexSample SampleVortex(const VortexField &field, Vector3 position) {
		const float above = std::max(position.Y - field.CentreMetres.Y, 0.0f);
		const Vector3 offset = position - field.CentreMetres - VortexCentreline(field, above);
		const float radius = std::sqrt(offset.X * offset.X + offset.Z * offset.Z);
		const Vector3 radial = radius > EPSILON ? Vector3{offset.X / radius, 0.0f, offset.Z / radius}
												: Vector3{1.0f, 0.0f, 0.0f};
		const Vector3 tangent{-radial.Z * field.Rotation, 0.0f, radial.X * field.Rotation};
		const float amount = 1.0f / (1.0f + std::pow(radius / field.InfluenceRadius, field.Tightness));
		const float core = radius / field.CoreRadius;
		const float eye = std::exp(-(core / 0.34f) * (core / 0.34f));
		const float outside = 1.0f - eye;
		const float height = above / field.TopHeight;
		const float column = UnitShare(1.0f - height * height * height);
		const float surface = UnitShare(above / SURFACE_LAYER_METRES);

		const float tangential = field.Tangential * 2.0f * core / (1.0f + core * core) * amount;
		const float reach = core / 2.15f;
		const float inflow = field.Inflow * reach * std::exp(1.0f - reach) * amount;
		const float updraft = field.Updraft * std::exp(-(core / 1.9f) * (core / 1.9f)) * outside *
							  (0.22f + 0.78f * surface) * column;
		float flank = 1.0f;
		if (field.UpperDirection.X != 0.0f || field.UpperDirection.Z != 0.0f) {
			const float downshear = UnitShare(
				(radial.X * field.UpperDirection.X + radial.Z * field.UpperDirection.Z) * 0.5f + 0.5f
			);
			flank = 0.08f + 0.92f * downshear * downshear;
		}
		const float downdraft = field.Downdraft * Ring(core, 4.2f, 1.7f) * amount *
									(0.35f + 0.65f * UnitShare((UnitShare(height) - 0.16f) / 0.56f)) *
									surface * flank +
								field.Downdraft * 0.18f * eye * UnitShare((above - 12.0f) / 45.0f) * column;
		const float outflow = field.Outflow * Ring(core, 4.2f, 1.9f) * amount *
							  (1.0f - UnitShare((above - 4.0f) / 34.0f)) * flank;
		const float vertical = updraft - downdraft;
		const float upperOutflow = field.Updraft * 0.65f * SmoothStep((UnitShare(height) - 0.72f) / 0.22f) *
								   amount * (0.35f + 0.65f * outside);
		const Vector3 lean = field.UpperWind * SmoothStep((UnitShare(height) - 0.18f) / 0.64f);

		const Vector3 point = position * 0.026f;
		const auto &phases = field.Phases;
		const Vector3 turbulence{
			Wave(point.Z, point.Y, phases[0], phases[1]),
			Wave(point.X + 11.0f, point.Z, phases[2], phases[3]),
			Wave(point.Y, point.X - 7.0f, phases[4], phases[5])
		};
		const float ground = 1.0f - field.GroundFriction * (1.0f - UnitShare(offset.Y / 22.0f));
		const float variation =
			std::sin(position.X * 0.031f + phases[6]) * std::cos(position.Z * 0.027f - phases[7]);
		const float roll = radius * 0.075f - phases[8] + variation * 1.4f;
		const float rollSpeed =
			(field.Turbulence * amount * 1.10f + outflow * 0.65f) * (1.0f - surface) * (1.0f - surface);
		const float lift = surface * std::numbers::pi_v<float>;
		const float slip = SmoothStep(above / std::max(field.GroundFriction * 8.0f, 0.05f));

		// The small whirl nearest by: how near its middle this is, 0 to 1, and its own swirl.
		float suction = 0.0f;
		float swirl = 0.0f;
		Vector3 around;
		if (field.SuctionVortices > 0.0f && field.SuctionStrength > 0.0f) {
			const float turn = 2.0f * std::numbers::pi_v<float> / field.SuctionVortices;
			// Each stands bent back against the way it goes, more so higher up.
			const float first = field.Rotation * (phases[11] - 0.5f * above / field.CoreRadius);
			const float index = std::floor((std::atan2(radial.Z, radial.X) - first) / turn + 0.5f);
			const float number = index - field.SuctionVortices * std::floor(index / field.SuctionVortices);
			const float angle = first + index * turn;
			const float orbit = field.CoreRadius * SUCTION_ORBIT;
			const Vector3 way{offset.X - std::cos(angle) * orbit, 0.0f, offset.Z - std::sin(angle) * orbit};
			const float apart =
				std::sqrt(way.X * way.X + way.Z * way.Z) / (field.CoreRadius * SUCTION_RADIUS);
			const float nearness = 1.0f / (1.0f + apart * apart);
			suction = field.SuctionStrength * nearness * nearness *
					  SmoothStep(0.65f + 0.6f * std::sin(phases[9] * 3.0f + number * 2.4f)) *
					  (1.0f - SmoothStep(height / 0.7f));
			swirl = field.Tangential * suction * 2.0f * apart;
			around = Vector3{-way.Z, 0.0f, way.X} *
					 (field.Rotation / std::max(apart * field.CoreRadius * SUCTION_RADIUS, EPSILON));
		}

		VortexSample sample;
		const Vector3 horizontal =
			(tangent * tangential - radial * inflow + around * swirl) * ground +
			radial * (outflow + std::sin(roll) * std::cos(lift) * rollSpeed + upperOutflow);
		sample.WindMetresPerSecond =
			horizontal * slip +
			Vector3{0.0f, vertical - std::cos(roll) * std::sin(lift) * rollSpeed * 1.25f, 0.0f} + lean +
			turbulence * (field.Turbulence * amount * (0.12f + 0.88f * outside)) + field.Translation;
		// The column lets go of the air a quarter of its height above its top.
		sample.Influence = amount * (1.0f - UnitShare((height - 1.0f) * 4.0f));
		sample.PressureDeficitHectopascals =
			field.PressureDeficit * (std::exp(-(core / 1.25f) * (core / 1.25f)) + suction) * sample.Influence;
		const float destructive = tangential * tangential + inflow * inflow + swirl * swirl;
		sample.DamagePotential = UnitShare(
			destructive / (DESTRUCTIVE_METRES_PER_SECOND * DESTRUCTIVE_METRES_PER_SECOND) * 0.86f +
			sample.PressureDeficitHectopascals / 120.0f * 0.14f
		);
		sample.Debris = field.DebrisDensity *
						UnitShare(destructive / (LOFTING_METRES_PER_SECOND * LOFTING_METRES_PER_SECOND)) *
						std::max(
							std::exp(-above / field.DebrisHeight),
							UnitShare(suction * 2.0f) * std::exp(-above / (field.DebrisHeight * 3.0f))
						);

		if (offset.Y < 0.0f || height > 1.16f) return sample;
		const float streamlines = UnitShare(
			(inflow + std::max(vertical, 0.0f) * 0.75f + tangential * 0.18f) * field.StreamlineScale
		);
		const float shape = 0.32f + streamlines * 0.78f;
		const float bands =
			0.81f + 0.19f * std::sin(
								std::atan2(offset.Z, offset.X) * 5.0f * field.Rotation + core * 1.45f -
								UnitShare(height) * 5.2f - phases[10] * field.Rotation
							);
		const float cells =
			0.82f + 0.18f * std::sin(offset.X * 0.043f + offset.Y * 0.029f - offset.Z * 0.037f + phases[9]);
		if (field.CloudBase > 0.0f) {
			// With a power of two this is the pressure of the flow above, whose wind goes by
			// `2 core / (1 + core core)`. A tip of it is low enough far under the cloud, and near the
			// cloud a wide cone is.
			const float missing =
				field.PressureDeficit * (1.0f / (1.0f + std::pow(core, field.FunnelPower)) + suction);
			const float needed = std::max(field.CloudBase - above, 0.0f) * HECTOPASCALS_PER_METRE;
			const float funnel = SmoothStep((missing - needed) / CONDENSING_HECTOPASCALS) *
								 (1.0f - SmoothStep((core - 2.6f) / 1.9f)) *
								 UnitShare((1.16f - height) / 0.16f) * field.FunnelMoisture;
			// Round it the cloud sinks as one lump, deepest over the funnel and thin at its rim. Its
			// side is wide and soft here, and what draws it eats into that with noise that goes round.
			const float out = 1.0f - SmoothStep(radius / (field.InfluenceRadius * WALL_REACH));
			const float sunk =
				field.CloudBase * WALL_DEPTH * UnitShare(field.WallMoisture * WALL_HASTE) * out;
			const float wall =
				UnitShare((above - field.CloudBase + sunk) / std::clamp(sunk, 1.0f, WALL_EDGE_METRES)) *
				UnitShare(sunk / WALL_THIN_METRES) * field.FunnelMoisture *
				UnitShare((1.16f - height) / 0.16f);
			sample.Condensation = UnitShare(std::max(funnel * bands * cells, wall));
			return sample;
		}
		const float under = 1.0f - UnitShare((UnitShare(height) - 0.78f) / 0.24f);
		const float funnel = UnitShare(field.Condensation * updraft) * under * (shape + 0.06f);
		const float wall =
			field.WallMoisture * Ring(core, 1.8f, 1.7f) * Ring(UnitShare(height), 0.24f, 0.22f) * shape;
		sample.Condensation = UnitShare(std::max(funnel, wall) * bands * cells);
		return sample;
	}

	double WeatherSeconds(const WeatherClock &clock) {
		const double fraction = clock.TickRate == 0 ? 0.0 : clock.Fraction / clock.TickRate;
		return double(clock.ElapsedSeconds) + clock.ElapsedFractionQ32 / 4294967296.0 + fraction;
	}

	double WeatherSecondsAt(const WeatherClock &clock, uint64_t tick) {
		const auto elapsed = WeatherElapsedAtTick(
			clock, std::clamp(tick, clock.AnchorTick, std::max(clock.AnchorTick, clock.Tick))
		);
		return elapsed ? double(elapsed->Seconds) + elapsed->FractionQ32 / 4294967296.0 : 0.0;
	}

	ecs::Entity WeatherLayerOf(const ecs::Store &store, ecs::Entity source) {
		if (!store.Alive(source)) return ecs::NULL_ENTITY;
		if (store.Has<WeatherCompute>(source)) return source;
		if (!store.Has<WeatherVortex>(source)) return ecs::NULL_ENTITY;
		const ecs::Entity parent = store.ParentOf(source);
		return parent != ecs::NULL_ENTITY && store.Has<WeatherCompute>(parent) ? parent : ecs::NULL_ENTITY;
	}

	std::optional<VortexField> VortexFieldOf(const ecs::Store &store, ecs::Entity entity) {
		const auto *vortex = store.Alive(entity) ? store.Get<WeatherVortex>(entity) : nullptr;
		const ecs::Entity layer = WeatherLayerOf(store, entity);
		if (vortex == nullptr || !vortex->Enabled || layer == ecs::NULL_ENTITY) return std::nullopt;
		return PrepareVortex(*vortex, WeatherSeconds(WeatherClockOf(store, layer)));
	}

	size_t CollectVortices(
		const ecs::Store &store, ecs::Entity layer, double seconds, std::span<VortexField> output
	) {
		size_t count = 0;
		store.EachChild(layer, [&](ecs::Entity child) {
			const auto *vortex = store.Get<WeatherVortex>(child);
			if (vortex != nullptr && vortex->Enabled && count < output.size())
				output[count++] = PrepareVortex(*vortex, seconds);
		});
		return count;
	}

	std::vector<GpuParticleSpawnSample> VortexParticleSamples(const VortexField &field, uint32_t seed) {
		std::vector<GpuParticleSpawnSample> samples;
		samples.reserve(MAX_GPU_PARTICLE_SPAWN_SAMPLES);
		// Park and Miller's generator, which needs a state from 1 to 2^31 - 2.
		uint64_t state = seed % 2147483646u + 1;
		const auto unit = [&state] {
			state = state * 16807 % 2147483647;
			return static_cast<float>(double(state - 1) / 2147483646.0);
		};
		for (size_t index = 0; index < MAX_GPU_PARTICLE_SPAWN_SAMPLES; ++index) {
			// Out of eight samples two are rain and one is debris, less the thinner the debris.
			const size_t slot = index % 8;
			const bool debris = slot == 7 && unit() < field.DebrisDensity;
			const uint32_t layer = debris ? 2 : slot == 5 || slot == 6 ? 1 : 0;
			const float angle = unit() * 2.0f * std::numbers::pi_v<float>;
			const float radius = (layer == 1 ? 2.8f + unit() * 2.0f : unit() * 2.4f) * field.CoreRadius;
			const float height = unit() * field.TopHeight * (layer == 2 ? 0.07f : 1.0f);
			const float lifetime = layer == 0	? 24.0f + unit() * 18.0f
								   : layer == 1 ? 2.0f + unit() * 4.0f
												: 1.8f + unit() * 2.2f;
			samples.push_back(
				{Vector3{std::cos(angle) * radius, height, std::sin(angle) * radius} +
					 VortexCentreline(field, height),
				 lifetime,
				 {},
				 layer}
			);
		}
		return samples;
	}

	void RegisterWeatherVortexProperties(ecs::ClassId owner) {
		Control<&WeatherVortex::Enabled>(owner, "Enabled");
		Control<&WeatherVortex::CounterClockwise>(owner, "CounterClockwise");
		Control<&WeatherVortex::Energy>(owner, "Energy");
		Control<&WeatherVortex::CoreRadiusMetres>(owner, "CoreRadiusMetres");
		Control<&WeatherVortex::InfluenceRadiusMetres>(owner, "InfluenceRadiusMetres");
		Control<&WeatherVortex::TopHeightMetres>(owner, "TopHeightMetres");
		Control<&WeatherVortex::Tightness>(owner, "Tightness");
		Control<&WeatherVortex::TangentialMetresPerSecond>(owner, "TangentialMetresPerSecond");
		Control<&WeatherVortex::InflowMetresPerSecond>(owner, "InflowMetresPerSecond");
		Control<&WeatherVortex::UpdraftMetresPerSecond>(owner, "UpdraftMetresPerSecond");
		Control<&WeatherVortex::DowndraftMetresPerSecond>(owner, "DowndraftMetresPerSecond");
		Control<&WeatherVortex::OutflowMetresPerSecond>(owner, "OutflowMetresPerSecond");
		Control<&WeatherVortex::TurbulenceMetresPerSecond>(owner, "TurbulenceMetresPerSecond");
		Control<&WeatherVortex::UpperWindMetresPerSecond>(owner, "UpperWindMetresPerSecond");
		Control<&WeatherVortex::PressureDropHectopascals>(owner, "PressureDropHectopascals");
		Control<&WeatherVortex::Humidity>(owner, "Humidity");
		Control<&WeatherVortex::GroundFriction>(owner, "GroundFriction");
		Control<&WeatherVortex::DebrisDensity>(owner, "DebrisDensity");
		Control<&WeatherVortex::OriginMetres>(owner, "OriginMetres");
		Control<&WeatherVortex::TranslationMetresPerSecond>(owner, "TranslationMetresPerSecond");
		Control<&WeatherVortex::OriginSeconds>(owner, "OriginSeconds");
		Control<&WeatherVortex::LifecycleSeconds>(owner, "LifecycleSeconds");
		Control<&WeatherVortex::CloudBaseMetres>(owner, "CloudBaseMetres");
		Control<&WeatherVortex::FunnelFlare>(owner, "FunnelFlare");
		Control<&WeatherVortex::DebrisHeightMetres>(owner, "DebrisHeightMetres");
		Control<&WeatherVortex::LeanMetres>(owner, "LeanMetres");
		Control<&WeatherVortex::SwayMetres>(owner, "SwayMetres");
		Control<&WeatherVortex::SuctionVortices>(owner, "SuctionVortices");
		Control<&WeatherVortex::SuctionStrength>(owner, "SuctionStrength");

		constexpr ecs::PropertyDoc DOCS[] = {
			{"Enabled", "Whether the weather layer carries this tornado."},
			{"CounterClockwise", "Turns anticlockwise seen from above; false turns clockwise."},
			{"Energy", "Strength, 0 to 1; speeds follow its square root."},
			{"CoreRadiusMetres", "Radius of the fastest wind, in metres."},
			{"InfluenceRadiusMetres",
			 "Radius where half of the air still belongs to the tornado, in metres."},
			{"TopHeightMetres", "Height of the column above its foot, in metres."},
			{"Tightness", "How sharply the influence ends at InfluenceRadiusMetres, 0.75 to 18."},
			{"TangentialMetresPerSecond", "Peak wind round the core at full energy, in metres per second."},
			{"InflowMetresPerSecond", "Peak wind toward the core at full energy, in metres per second."},
			{"UpdraftMetresPerSecond", "Peak rise round the core at full energy, in metres per second."},
			{"DowndraftMetresPerSecond", "Peak sinking air outside the core, in metres per second."},
			{"OutflowMetresPerSecond", "Peak gust spreading from the downdraft, in metres per second."},
			{"TurbulenceMetresPerSecond", "Size of the moving gusts inside the flow, in metres per second."},
			{"UpperWindMetresPerSecond", "Horizontal wind the top of the column leans into."},
			{"PressureDropHectopascals", "Pressure missing at the centre at full energy, in hectopascals."},
			{"Humidity", "Moisture of the inflow, 0 to 1; more condenses a thicker funnel."},
			{"GroundFriction", "Share of the ground wind lost to friction, 0 to 1."},
			{"DebrisDensity", "Dust and wreckage carried near the ground, 0 to 1."},
			{"OriginMetres", "Where the foot stands at OriginSeconds, in world metres."},
			{"TranslationMetresPerSecond", "How the foot moves, in metres per second."},
			{"OriginSeconds", "Seconds of the weather clock at which the foot stands at OriginMetres."},
			{"LifecycleSeconds",
			 "Seconds from birth at OriginSeconds to dissipation, then again; 0 holds Energy steady."},
			{"CloudBaseMetres",
			 "Height of the cloud the funnel comes down from, in metres above the foot. It reaches lower "
			 "the more pressure is missing, about 8 metres for each hectopascal; 0 fills the whole column."},
			{"FunnelFlare",
			 "How much wider the funnel gets toward its cloud: 1 a trumpet, 0 a straight pipe."},
			{"DebrisHeightMetres",
			 "Height at which a third of the dust round the foot is left, in metres; 0 is a low skirt."},
			{"LeanMetres",
			 "Where the top of the column stands from above its foot, in metres; Y is ignored."},
			{"SwayMetres", "How far the column snakes to the sides between foot and top, in metres."},
			{"SuctionVortices", "Small whirls that go round the foot, 0 to 6. They come and go."},
			{"SuctionStrength", "Share of the pressure drop each small whirl has to itself, 0 to 1."},
		};
		ecs::Classes::Document(owner, DOCS);
	}
}
