#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/cameras/CameraGround.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>
#include <engine/scene/content/RenderPasses.hpp>
#include <engine/scene/environment/Sunlight.hpp>

#include <array>
#include <string>

namespace engine::scene {
	namespace {
		ecs::PropertyDescriptor ContentIdProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("ContentId");
			property.Type = ecs::PropertyType::Name;
			property.Size = sizeof(core::Name);
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<RenderCamera>()});
			property.Writable = false;
			property.Writes = &ecs::ComponentSet::Intern({});
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const core::Name name = RenderCameraContentName(store, instance);
				if (!name.IsValid()) return false;
				*static_cast<core::Name *>(out) = name;
				return true;
			};
			return property;
		}

		ecs::ClassId RegisterRenderCameraClass() {
			EnsureClassTree();
			const ecs::ClassId parent = ecs::Classes::Find(core::Name("Camera"));
			const std::array held{ecs::Components::Of<RenderCamera>()};
			const ecs::ClassId camera = ecs::Classes::Register("RenderCamera", parent, held);
			ecs::Classes::Property<&RenderCamera::AutoRender>(camera, "AutoRender");
			ecs::Classes::ClampedProperty<&RenderCamera::FPS, 0.0f, 1000.0f>(camera, "FPS");
			ecs::Classes::Property<&RenderCamera::WorldPasses>(camera, "WorldPasses");
			ecs::Classes::Property<&RenderCamera::TransparentBackground>(camera, "TransparentBackground");
			ecs::Classes::Computed(camera, ContentIdProperty());
			for (const std::string_view property :
				 {"AutoRender", "FPS", "WorldPasses", "TransparentBackground", "ContentId"})
				(void)ecs::Classes::SetPropertiesTag(camera, property, core::Name("Rendering"));
			constexpr ecs::PropertyDoc RENDER_CAMERA_PROPERTY_DOCS[] = {
				{"AutoRender", "Draw on its own at FPS; off draws only when Render is called."},
				{"FPS", "Pictures a second while AutoRender is on, up to 1000; 0 draws one every frame."},
				{"WorldPasses",
				 "Run the RenderPasses under Lighting before this camera's own RenderPass children."},
				{"TransparentBackground", "Leave pixels nothing covers empty instead of drawing the sky."},
				{"ContentId",
				 "Read-only texture name of the picture, for an Image, Texture or material map."},
			};
			ecs::Classes::Document(camera, RENDER_CAMERA_PROPERTY_DOCS);
			return camera;
		}
	}

	ecs::ClassId RenderCameraClass() {
		static const ecs::ClassId camera = RegisterRenderCameraClass();
		return camera;
	}

	core::Name RenderCameraContentName(const ecs::Store &store, ecs::Entity camera) {
		if (store.Get<RenderCamera>(camera) == nullptr) return {};
		return core::Name(std::string(RENDER_CAMERA_PREFIX) + std::to_string(camera.Id));
	}

	bool IsRenderCameraContent(std::string_view name) {
		return name.starts_with(RENDER_CAMERA_PREFIX);
	}

	bool RequestCameraRender(ecs::Store &store, ecs::Entity camera) {
		if (store.Get<RenderCamera>(camera) == nullptr) return false;
		auto *held = store.GetMutable<RenderCamera>(camera);
		if (held == nullptr) return false;
		held->Requests++;
		return true;
	}

	void ResolveCameraPasses(const ecs::Store &store, ecs::Entity camera, WorldLighting &lighting) {
		const auto *held = store.Get<RenderCamera>(camera);
		if (held != nullptr && !held->WorldPasses) lighting.PassCount = 0;
		std::array<ResolvedPass, MAX_RENDER_PASSES> own;
		const size_t count = ResolveRenderPasses(store, camera, own);
		for (size_t index = 0; index < count && lighting.PassCount < lighting.Passes.size(); ++index)
			lighting.Passes[lighting.PassCount++] = own[index];
	}

	void NoteCameraGround(ecs::Store &store, ecs::Entity camera, const CameraGround &shown) {
		if (!store.Alive(camera) || !store.Has<Camera>(camera)) return;
		const CameraGround *held = store.Get<CameraGround>(camera);
		if (held == nullptr || *held != shown) store.Set(camera, shown);
	}
}
