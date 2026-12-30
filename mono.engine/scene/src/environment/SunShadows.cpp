#include "../PropertyTags.hpp"

#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/environment/SunShadows.hpp>

#include <algorithm>
#include <cmath>

namespace engine::scene {
	namespace {
		// The file is the object representation, so no byte of it may be padding.
		static_assert(sizeof(SunShadowSettings) == 3 * sizeof(float));
		static_assert(sizeof(SunTintSettings) == 3 * sizeof(float));

		// One setting as a property of Lighting. The first write adds the component.
		template <auto Member> void Declare(ecs::ClassId lighting, const char *name) {
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = ecs::PropertyType::Float;
			property.Size = sizeof(float);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<SunShadowSettings>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *held = store.Get<SunShadowSettings>(instance);
				*static_cast<float *>(out) = (held == nullptr ? SunShadowSettings{} : *held).*Member;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const float asked = *static_cast<const float *>(value);
				if (std::isnan(asked)) return false;
				const auto *held = store.Get<SunShadowSettings>(instance);
				SunShadowSettings next = held == nullptr ? SunShadowSettings{} : *held;
				next.*Member = asked;
				next = ClampedSunShadows(next);
				if (held == nullptr || next != *held) store.Set(instance, next);
				return true;
			};
			ecs::Classes::Computed(lighting, property);
			TagProperty(lighting, name, "Rendering");
		}

		void DeclareColor(ecs::ClassId lighting) {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("SunColor");
			property.Type = ecs::PropertyType::Color3;
			property.Size = sizeof(core::Color3);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<SunTintSettings>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *held = store.Get<SunTintSettings>(instance);
				*static_cast<core::Color3 *>(out) = held == nullptr ? SunTintSettings{}.Color : held->Color;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const core::Color3 asked = *static_cast<const core::Color3 *>(value);
				if (std::isnan(asked.R + asked.G + asked.B)) return false;
				const auto *held = store.Get<SunTintSettings>(instance);
				const SunTintSettings next{ClampedSunColor(asked)};
				if (held == nullptr || next != *held) store.Set(instance, next);
				return true;
			};
			ecs::Classes::Computed(lighting, property);
			TagProperty(lighting, "SunColor", "Lighting");
		}

		constexpr ecs::PropertyDoc DOCS[] =
			{
				{"SunColor", "The colour of the sun's light, by which `Brightness` is multiplied."},
				{"ContactShadowLength",
				 "Metres the picture is searched towards the sun, so that grass, leaves and stones shade "
				 "what is "
				 "right behind them, 0 to 8. 0 is off; 0.3 to 0.6 suits a meadow."},
				{"MicroShadows",
				 "How much of the sun the hollows in a material's occlusion map lose when it stands low, 0 "
				 "to 1."},
				{"ShadowDistance",
				 "Metres from the camera within which plants cast shade from the sun, 64 to 4096. Parts and "
				 "terrain cast at any distance."},
		};
	}

	SunShadowSettings ClampedSunShadows(SunShadowSettings settings) {
		const auto within = [](float value, float least, float most, float usual) {
			return std::isnan(value) ? usual : std::clamp(value, least, most);
		};
		const SunShadowSettings usual;
		return {
			within(settings.ContactLength, 0.0f, MAXIMUM_CONTACT_LENGTH, usual.ContactLength),
			within(settings.MicroShadows, 0.0f, 1.0f, usual.MicroShadows),
			within(settings.Distance, MINIMUM_SHADOW_DISTANCE, MAXIMUM_SHADOW_DISTANCE, usual.Distance),
		};
	}

	core::Color3 ClampedSunColor(const core::Color3 &color) {
		if (!std::isfinite(color.R + color.G + color.B)) return SunTintSettings{}.Color;
		return {std::max(color.R, 0.0f), std::max(color.G, 0.0f), std::max(color.B, 0.0f)};
	}

	void RegisterSunComponents() {
		ecs::Components::Register<SunShadowSettings>("scene.SunShadowSettings");
		ecs::Components::Register<SunTintSettings>("scene.SunTintSettings");
	}

	void RegisterSunProperties(ecs::ClassId lighting) {
		DeclareColor(lighting);
		Declare<&SunShadowSettings::ContactLength>(lighting, "ContactShadowLength");
		Declare<&SunShadowSettings::MicroShadows>(lighting, "MicroShadows");
		Declare<&SunShadowSettings::Distance>(lighting, "ShadowDistance");
		ecs::Classes::Document(lighting, DOCS);
	}
}
