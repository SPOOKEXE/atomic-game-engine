#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/environment/GlobalWind.hpp>

#include <cmath>

namespace engine::scene {
	namespace {
		bool IsSoundVelocity(const core::Vector3 &velocity) {
			return std::isfinite(velocity.X) && std::isfinite(velocity.Y) && std::isfinite(velocity.Z);
		}

		GlobalWind Held(const ecs::Store &store) {
			const GlobalWind *held = store.Resource<GlobalWind>();
			return held != nullptr ? *held : GlobalWind{};
		}

		// One property over the resource. `Read` gives its value, and `Write` keeps what a script
		// gave, or refuses it with false.
		template <class Value, Value (*Read)(const GlobalWind &), bool (*Write)(GlobalWind &, Value)>
		ecs::PropertyDescriptor WindProperty(const char *name, ecs::PropertyType type) {
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = type;
			property.Size = sizeof(Value);
			property.Kind = ecs::PropertyKind::Resource;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<GlobalWind>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity, void *out) -> bool {
				*static_cast<Value *>(out) = Read(GlobalWindOf(store));
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity, const void *value) -> bool {
				const GlobalWind held = Held(store);
				GlobalWind wind = held;
				if (!Write(wind, *static_cast<const Value *>(value))) return false;
				if (wind != held) store.SetResource(wind);
				return true;
			};
			return property;
		}

		core::Vector3 VelocityOf(const GlobalWind &wind) {
			return wind.Velocity;
		}

		// A wind past any hurricane keeps its direction.
		bool PutVelocity(GlobalWind &wind, core::Vector3 velocity) {
			if (!IsSoundVelocity(velocity)) return false;
			// In doubles, or the square of a huge float is infinite.
			const double speed = std::hypot(double(velocity.X), double(velocity.Y), double(velocity.Z));
			if (speed > double(GlobalWind::MAXIMUM_SPEED)) {
				const double share = double(GlobalWind::MAXIMUM_SPEED) / speed;
				velocity = {
					float(double(velocity.X) * share),
					float(double(velocity.Y) * share),
					float(double(velocity.Z) * share)
				};
			}
			wind.Velocity = velocity;
			return true;
		}

		bool FromWeatherOf(const GlobalWind &wind) {
			return wind.FromWeather != 0;
		}

		bool PutFromWeather(GlobalWind &wind, bool follows) {
			wind.FromWeather = follows ? 1 : 0;
			return true;
		}
	}

	bool IsSoundWind(const GlobalWind &wind) {
		// A little over, for the rounding of a wind that was cut to the most.
		return IsSoundVelocity(wind.Velocity) && wind.FromWeather <= 1 &&
			   wind.Velocity.Magnitude() <= GlobalWind::MAXIMUM_SPEED * 1.001f;
	}

	GlobalWind GlobalWindOf(const ecs::Store &store) {
		const GlobalWind held = Held(store);
		return IsSoundWind(held) ? held : GlobalWind{};
	}

	core::Vector3 FeltWind(const GlobalWind &wind, const core::Vector3 &blowing) {
		return wind.Velocity == core::Vector3{} && wind.FromWeather != 0 ? blowing : wind.Velocity;
	}

	void RegisterGlobalWindComponent() {
		ecs::Components::Register<GlobalWind>("scene.GlobalWind");
	}

	void RegisterWindWorkspaceProperties(ecs::ClassId workspace) {
		ecs::Classes::Computed(
			workspace,
			WindProperty<core::Vector3, VelocityOf, PutVelocity>("GlobalWind", ecs::PropertyType::Vector3)
		);
		ecs::Classes::Computed(
			workspace,
			WindProperty<bool, FromWeatherOf, PutFromWeather>("WindFromWeather", ecs::PropertyType::Bool)
		);
		constexpr ecs::PropertyDoc WORKSPACE_WIND_PROPERTY_DOCS[] = {
			{"GlobalWind",
			 "Speed and direction of the wind plants and water ripples feel, in metres per second, at most "
			 "100; zero is what WindFromWeather says."},
			{"WindFromWeather",
			 "Whether the weather or the clouds blow while GlobalWind is zero; off, zero is a calm."},
		};
		ecs::Classes::Document(workspace, WORKSPACE_WIND_PROPERTY_DOCS);
	}
}
