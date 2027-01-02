#include "../PropertyTags.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/RenderingFallback.hpp>
#include <engine/world/RenderingProfile.hpp>

#include <array>

namespace engine::scene {
	namespace {
		constexpr std::string_view PROPERTY = "RenderingFallback";

		core::Name FallbackOn(const ecs::Store &store, ecs::Entity lighting) {
			const auto *held = store.Get<RenderingFallbackSettings>(lighting);
			return held == nullptr ? core::Name{} : held->Profile;
		}
	}

	core::Name RenderingFallbackOf(const ecs::Store &store) {
		static const core::Name LIGHTING("Lighting");
		const ecs::Entity lighting = ServiceOf(store, ecs::Classes::Find(LIGHTING));
		return lighting == ecs::NULL_ENTITY ? core::Name{} : FallbackOn(store, lighting);
	}

	void RegisterRenderingFallbackComponent() {
		// A name is written as its text.
		ecs::Components::Register<RenderingFallbackSettings>(
			"scene.RenderingFallbackSettings",
			[](core::ByteWriter &writer, const void *source, size_t count) {
				const auto *settings = static_cast<const RenderingFallbackSettings *>(source);
				for (size_t index = 0; index < count; index++)
					writer.WriteName(settings[index].Profile);
			},
			[](core::ByteReader &reader, void *destination, size_t count) {
				auto *settings = static_cast<RenderingFallbackSettings *>(destination);
				for (size_t index = 0; index < count; index++)
					settings[index].Profile = reader.ReadName();
			}
		);
	}

	void RegisterRenderingFallbackProperty(ecs::ClassId lighting) {
		ecs::PropertyDescriptor property;
		property.Name = core::Name(PROPERTY);
		property.Type = ecs::PropertyType::Enum;
		property.EnumName = world::RenderingProfileEnum();
		property.Size = sizeof(core::Name);
		property.Kind = ecs::PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<RenderingFallbackSettings>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			*static_cast<core::Name *>(out) = world::MemberOfFrame(FallbackOn(store, instance));
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const core::Name frame = world::FrameOfMember(*static_cast<const core::Name *>(value));
			if (frame != FallbackOn(store, instance))
				store.Set(instance, RenderingFallbackSettings{frame});
			return true;
		};
		ecs::Classes::Computed(lighting, property);
		ecs::Classes::Document(
			lighting,
			std::array{ecs::PropertyDoc{
				PROPERTY,
				"Frame this world is drawn with when its player turns ray tracing off or the device cannot "
				"trace. WorldSetting leaves it to the engine, which takes RasterUpscaled. One that traces "
				"rays is passed over, with a warning in the log."
			}}
		);
		TagProperty(lighting, PROPERTY, "Rendering");
	}
}
