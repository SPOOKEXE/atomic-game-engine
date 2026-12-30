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

		bool IsSoundScale(float scale) {
			return scale >= 0.0f && scale <= GlobalWind::MAXIMUM_SCALE;
		}

		GlobalWind Held(const ecs::Store &store) {
			const GlobalWind *held = store.Resource<GlobalWind>();
			return held != nullptr ? *held : GlobalWind{};
		}

		// One member of the resource as a property. `Accept` turns what a script gave into what
		// is kept, and refuses with false.
		template <class Value, Value GlobalWind::*Member, bool (*Accept)(Value &)>
		ecs::PropertyDescriptor WindProperty(const char *name, ecs::PropertyType type) {
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = type;
			property.Size = sizeof(Value);
			property.Kind = ecs::PropertyKind::Resource;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<GlobalWind>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity, void *out) -> bool {
				*static_cast<Value *>(out) = GlobalWindOf(store).*Member;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity, const void *value) -> bool {
				Value wanted = *static_cast<const Value *>(value);
				if (!Accept(wanted)) return false;
				GlobalWind wind = Held(store);
				if (wind.*Member == wanted) return true;
				wind.*Member = wanted;
				store.SetResource(wind);
				return true;
			};
			return property;
		}

		// A wind past any hurricane keeps its direction.
		bool AcceptVelocity(core::Vector3 &velocity) {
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
			return true;
		}

		bool AcceptScale(float &scale) {
			if (!std::isfinite(scale)) return false;
			scale = std::fmin(std::fmax(scale, 0.0f), GlobalWind::MAXIMUM_SCALE);
			return true;
		}
	}

	bool IsSoundWind(const GlobalWind &wind) {
		// A little over, for the rounding of a wind that was cut to the most.
		return IsSoundVelocity(wind.Velocity) && IsSoundScale(wind.Scale) &&
			   wind.Velocity.Magnitude() <= GlobalWind::MAXIMUM_SPEED * 1.001f;
	}

	GlobalWind GlobalWindOf(const ecs::Store &store) {
		const GlobalWind held = Held(store);
		return IsSoundWind(held) ? held : GlobalWind{};
	}

	core::Vector3 FeltWind(const GlobalWind &wind, const core::Vector3 &blowing) {
		return (wind.Velocity == core::Vector3{} ? blowing : wind.Velocity) * wind.Scale;
	}

	void RegisterGlobalWindComponent() {
		ecs::Components::Register<GlobalWind>("scene.GlobalWind");
	}

	void RegisterWindWorkspaceProperties(ecs::ClassId workspace) {
		ecs::Classes::Computed(
			workspace,
			WindProperty<core::Vector3, &GlobalWind::Velocity, AcceptVelocity>(
				"GlobalWind", ecs::PropertyType::Vector3
			)
		);
		ecs::Classes::Computed(
			workspace,
			WindProperty<float, &GlobalWind::Scale, AcceptScale>("WindScale", ecs::PropertyType::Float)
		);
		constexpr ecs::PropertyDoc WORKSPACE_WIND_PROPERTY_DOCS[] = {
			{"GlobalWind",
			 "The wind plants and water ripples feel, in metres per second, at most 100; zero leaves it to "
			 "the weather or the clouds."},
			{"WindScale", "How much of the wind plants and water ripples feel, 0 to 10; 0 is calm."},
		};
		ecs::Classes::Document(workspace, WORKSPACE_WIND_PROPERTY_DOCS);
	}
}
