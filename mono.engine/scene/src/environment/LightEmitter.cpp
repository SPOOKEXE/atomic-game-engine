#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/ShaderLens.hpp>
#include <engine/scene/environment/LightEmitter.hpp>

#include <algorithm>

namespace engine::scene {

	const core::Name &LightFieldShader() {
		static const core::Name name("light-field");
		return name;
	}

	bool ResolveLightEmitter(
		const ecs::Store &store, ecs::Entity entity, const LightEmitter &emitter, ShaderLensState &out
	) {
		if (!emitter.Enabled || !(emitter.Brightness > 0.0f) || !(emitter.Range > 0.0f)) {
			return false;
		}
		// Storage glows nowhere; see WorldMembership.hpp.
		if (store.Has<OutsideWorld>(entity)) {
			return false;
		}

		// Placed by its parent, exactly as a `Light` is. An attachment is a point,
		// so a surface field on one has no radius and reads as a volume.
		const ecs::Entity parent = store.ParentOf(entity);
		if (parent == ecs::NULL_ENTITY) {
			return false;
		}
		core::CFrame frame;
		float surface = 0.0f;
		if (const auto *attachment = store.Get<Attachment>(parent)) {
			frame = attachment->WorldFrame;
		} else if (const auto *transform = store.Get<Transform>(parent)) {
			frame = transform->Frame;
			if (const auto *bounds = store.Get<Bounds>(parent)) {
				surface = std::max(
					std::min({bounds->HalfExtent.X, bounds->HalfExtent.Y, bounds->HalfExtent.Z}), 0.0f
				);
			}
		} else {
			return false;
		}

		const float inner = emitter.ShapeStyle == LightEmitterShapeStyle::Surface ? surface : 0.0f;
		out = ShaderLensState{
			.Frame = frame,
			.Shader = LightFieldShader(),
			.EntityId = entity.Id,
			.Radius = std::max(emitter.Range, inner),
			.InnerRadius = inner,
			.Falloff = 1.0f,
			.Strength = emitter.Brightness,
			.Spin = 0.0f,
			.Priority = 0,
			.Shape = LensShape::Sphere,
			.Colour = core::Color3{
				std::clamp(emitter.Colour.R, 0.0f, 1.0f),
				std::clamp(emitter.Colour.G, 0.0f, 1.0f),
				std::clamp(emitter.Colour.B, 0.0f, 1.0f),
			},
		};
		return true;
	}
}
