// See `GravityMethods.hpp`.

#include "GravityMethods.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/GravityController.hpp>
#include <engine/scene/environment/TimeVolume.hpp>
#include <engine/scene/planets/PlanetBiomes.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetWeather.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <cmath>
#include <memory>
#include <string>
#include <utility>

namespace engine::script {
	namespace {
		constexpr const char *WORKSPACE_CLASS = "Workspace";
		constexpr const char *PART_CLASS = "BasePart";
		constexpr const char *PLANET_CLASS = "TerrainPlanet";

		// Method names are found on every instance, so each body checks its own.
		void RequireClass(ScriptCall &call, const char *method, const char *name) {
			if (!call.World().IsA(call.Subject(), ecs::Classes::Find(core::Name(name))))
				call.Raise((std::string(method) + " is a " + name + " method").c_str());
		}

		core::Vector3 PlaceArgument(ScriptCall &call, const char *method) {
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(0, value, why)) call.Raise(Describe(why));
			const core::Vector3 &place = value.Vector;
			if (value.Tag != ValueTag::Vector3 || !std::isfinite(place.X) || !std::isfinite(place.Y) ||
				!std::isfinite(place.Z))
				call.Raise((std::string(method) + " needs a finite Vector3 position").c_str());
			return place;
		}

		void GetUpAt(ScriptCall &call) {
			RequireClass(call, "GetUpAt", WORKSPACE_CLASS);
			const core::Vector3 place = PlaceArgument(call, "GetUpAt");
			call.ReturnVector3(scene::WorldGravityOf(call.World()).UpAt(place));
		}

		void GetGravityAt(ScriptCall &call) {
			RequireClass(call, "GetGravityAt", WORKSPACE_CLASS);
			const core::Vector3 place = PlaceArgument(call, "GetGravityAt");
			call.ReturnVector3(scene::WorldGravityOf(call.World()).At(place));
		}

		void GetTimeRate(ScriptCall &call) {
			RequireClass(call, "GetTimeRate", WORKSPACE_CLASS);
			const core::Vector3 place = PlaceArgument(call, "GetTimeRate");
			call.ReturnNumber(scene::TimeRateAt(call.World(), place));
		}

		scene::Weight SubjectWeight(ScriptCall &call, const char *method) {
			RequireClass(call, method, PART_CLASS);
			ecs::Store &store = call.World();
			core::CFrame frame;
			if (!scene::RenderFrameOf(store, call.Subject(), frame))
				call.Raise((std::string(method) + " needs a BasePart").c_str());
			// Nobody steps a replica, so its marks are brought up to date here.
			if (store.AdoptOnly()) scene::SyncGravityControllers(store);
			return scene::WeightOf(store, scene::WorldGravityOf(store), call.Subject(), frame.Position);
		}

		void GetGravity(ScriptCall &call) {
			call.ReturnVector3(SubjectWeight(call, "GetGravity").Pull);
		}

		void GetGravityUp(ScriptCall &call) {
			call.ReturnVector3(SubjectWeight(call, "GetGravityUp").Up);
		}

		// One planet by itself, its middle relative to the world's origin. Also of one that is
		// not in the world, so a script can place things before it shows it.
		scene::PlanetSet SubjectPlanet(ScriptCall &call, const char *method) {
			RequireClass(call, method, PLANET_CLASS);
			scene::PlanetSet set;
			set.Count = 1;
			set.Bodies[0].Planet =
				scene::SanitizedPlanet(*call.World().Get<scene::TerrainPlanet>(call.Subject()));
			const core::Vector3 &middle = set.Bodies[0].Planet.Position;
			const world::WorldPoint zero = world::WorldPointOf(call.World(), core::Vector3::Zero);
			set.Bodies[0].Middle = {middle.X - zero.X, middle.Y - zero.Y, middle.Z - zero.Z};
			return set;
		}

		void GetAltitudeAt(ScriptCall &call) {
			const scene::PlanetSet planet = SubjectPlanet(call, "GetAltitudeAt");
			const core::Vector3 place = PlaceArgument(call, "GetAltitudeAt");
			call.ReturnNumber(planet.AltitudeAt({place.X, place.Y, place.Z}));
		}

		void PointAt(ScriptCall &call) {
			const scene::PlanetSet set = SubjectPlanet(call, "PointAt");
			const double latitude = call.AsNumber(0), longitude = call.AsNumber(1);
			const double altitude = call.IsNil(2) ? 0.0 : call.AsNumber(2);
			if (!std::isfinite(latitude) || !std::isfinite(longitude) || !std::isfinite(altitude))
				call.Raise("PointAt needs finite degrees of latitude and longitude, and metres");
			const scene::PlanetPlace way = scene::PlanetWay(latitude, longitude);
			const scene::PlanetSet::Body &body = set.Bodies[0];
			const double far = double(body.Planet.Radius) + altitude;
			call.ReturnVector3({
				static_cast<float>(body.Middle[0] + way[0] * far),
				static_cast<float>(body.Middle[1] + way[1] * far),
				static_cast<float>(body.Middle[2] + way[2] * far),
			});
		}

		ScriptValue Plain(double number) {
			ScriptValue value(ValueTag::Number);
			value.Number = number;
			return value;
		}

		// The land of a planet at the way to a place, or null while it waits for its `Map`.
		struct LandUnder {
			std::shared_ptr<const scene::PlanetGround> Land;
			scene::PlanetPlace Way{};
			double Altitude = 0.0;
		};
		LandUnder SubjectLand(ScriptCall &call, const char *method) {
			const scene::PlanetSet set = SubjectPlanet(call, method);
			const core::Vector3 local = PlaceArgument(call, method);
			const scene::PlanetSet::Body &body = set.Bodies[0];
			scene::PlanetLand land = scene::PlanetLandOf(call.World(), body.Planet);
			if (land.State == scene::PlanetLandState::Awaited) return {};
			const scene::PlanetPlace place{local.X, local.Y, local.Z};
			const core::Vector3 up = set.UpAt(place);
			return {
				scene::PlanetGround::Make(body.Planet, std::move(land.Map)),
				{up.X, up.Y, up.Z},
				set.AltitudeAt(place)
			};
		}

		void GetClimateAt(ScriptCall &call) {
			const LandUnder under = SubjectLand(call, "GetClimateAt");
			if (under.Land == nullptr) return call.ReturnNil();
			const scene::PlanetClimate climate = under.Land->ClimateAt(under.Way, under.Altitude);
			ScriptValue out(ValueTag::Map);
			out.Entries.emplace_back("Temperature", Plain(climate.Temperature));
			out.Entries.emplace_back("Moisture", Plain(climate.Moisture));
			out.Entries.emplace_back("Rock", Plain(climate.Rock));
			call.ReturnValue(out);
		}

		void GetBiomeAt(ScriptCall &call) {
			const LandUnder under = SubjectLand(call, "GetBiomeAt");
			if (under.Land == nullptr) return call.ReturnNil();
			// Of the land and not of the air over it, which is colder.
			const scene::PlanetBiomeShares shares =
				scene::PlanetBiomesAt(*under.Land, under.Way, under.Land->HeightAt(under.Way));
			ScriptValue out(ValueTag::Map);
			for (size_t index = 0; index < scene::PLANET_BIOMES; ++index)
				if (shares[index] > 0.0f)
					out.Entries.emplace_back(
						std::string(scene::PlanetBiomeTable()[index].Name), Plain(shares[index])
					);
			call.ReturnValue(out);
		}

		void GetWeatherAt(ScriptCall &call) {
			LandUnder under = SubjectLand(call, "GetWeatherAt");
			if (under.Land == nullptr) return call.ReturnNil();
			const scene::TerrainPlanet planet = under.Land->Planet();
			const auto weather =
				scene::PlanetWeather::Of(scene::EnvironmentOf(call.World()), planet, std::move(under.Land));
			const scene::PlanetWeatherAt at =
				weather ? weather->At(under.Way, under.Altitude) : scene::PlanetWeatherAt{};
			ScriptValue out(ValueTag::Map);
			out.Entries.emplace_back("Cloud", Plain(at.Cloud));
			out.Entries.emplace_back("LiquidMillimetresPerHour", Plain(at.RainMillimetresPerHour));
			out.Entries.emplace_back("SnowMillimetresPerHour", Plain(at.SnowMillimetresPerHour));
			call.ReturnValue(out);
		}
	}

	std::span<const InstanceMethod> GravityInstanceMethods() {
		static constexpr InstanceMethod METHODS[] = {
			{"GetUpAt", GetUpAt, WORKSPACE_CLASS},
			{"GetGravityAt", GetGravityAt, WORKSPACE_CLASS},
			{"GetTimeRate", GetTimeRate, WORKSPACE_CLASS},
			{"GetGravity", GetGravity, PART_CLASS},
			{"GetGravityUp", GetGravityUp, PART_CLASS},
			{"GetAltitudeAt", GetAltitudeAt, PLANET_CLASS},
			{"PointAt", PointAt, PLANET_CLASS},
			{"GetClimateAt", GetClimateAt, PLANET_CLASS},
			{"GetBiomeAt", GetBiomeAt, PLANET_CLASS},
			{"GetWeatherAt", GetWeatherAt, PLANET_CLASS},
		};
		return METHODS;
	}
}
