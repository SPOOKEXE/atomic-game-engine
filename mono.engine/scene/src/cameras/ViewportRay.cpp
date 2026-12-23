#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/ViewEye.hpp>
#include <engine/scene/cameras/ViewportRay.hpp>

#include <glm/vec4.hpp>

#include <cmath>

namespace engine::scene {
	bool ResolveCameraViewport(const ecs::Store &store, ecs::Entity camera, CameraViewport &viewport) {
		const Camera *lens = store.Get<Camera>(camera);
		if (lens == nullptr || !store.Alive(camera)) return false;

		if (const auto *presented = store.Resource<PresentedView>();
			presented != nullptr && presented->Camera == camera && presented->Size.X > 0.0f &&
			presented->Size.Y > 0.0f) {
			viewport.Frame = presented->Frame;
			viewport.Lens = *lens;
			if (presented->FieldOfViewRadians > 0.0f)
				viewport.Lens.FieldOfViewRadians = presented->FieldOfViewRadians;
			viewport.Size = presented->Size;
			return true;
		}

		if (!ResolveViewEye(store, camera, viewport.Frame)) return false;
		viewport.Lens = *lens;
		viewport.Size = {};
		const auto *active = store.Resource<ActiveCamera>();
		if (active != nullptr && active->Entity == camera && active->ViewportHeight > 0 &&
			active->AspectRatio > 0.0f) {
			const auto height = static_cast<float>(active->ViewportHeight);
			viewport.Size = core::Vector2{std::round(height * active->AspectRatio), height};
			if (const auto *points = store.Resource<ViewportPoints>()) viewport.Size = points->Size;
		} else if (lens->ImageWidth > 0 && lens->ImageHeight > 0) {
			viewport.Size =
				core::Vector2{static_cast<float>(lens->ImageWidth), static_cast<float>(lens->ImageHeight)};
		}
		return true;
	}

	core::Ray ViewportPointToRay(const CameraViewport &viewport, core::Vector2 point, float depth) {
		core::Vector2 at;
		float aspect = 1.0f;
		if (viewport.Size.X > 0.0f && viewport.Size.Y > 0.0f && ValidLens(viewport.Lens)) {
			aspect = viewport.Size.X / viewport.Size.Y;
			at = {point.X / viewport.Size.X * 2.0f - 1.0f, 1.0f - point.Y / viewport.Size.Y * 2.0f};
		}
		core::Ray ray = CameraRay(viewport.Frame, viewport.Lens, aspect, at);
		ray.Origin = ray.Origin + ray.Direction * depth;
		return ray;
	}

	float WorldToViewportPoint(
		const CameraViewport &viewport, const core::Vector3 &position, core::Vector2 &point
	) {
		point = viewport.Size * 0.5f;
		if (!(viewport.Size.X > 0.0f) || !(viewport.Size.Y > 0.0f) || !ValidLens(viewport.Lens)) return 0.0f;
		const core::Vector3 local = viewport.Frame.PointToObjectSpace(position);
		const float depth = -local.Z;
		if (depth <= 0.0f) return depth;
		// The eye is already taken out, so only the matrix of the lens is left to apply.
		const CameraMatrices lens =
			ResolveCamera(core::CFrame{}, viewport.Lens, viewport.Size.X / viewport.Size.Y);
		const glm::vec4 clip = lens.Projection * glm::vec4(local.X, local.Y, local.Z, 1.0f);
		point = core::Vector2{
			(clip.x / clip.w + 1.0f) * 0.5f * viewport.Size.X,
			(1.0f - clip.y / clip.w) * 0.5f * viewport.Size.Y
		};
		return depth;
	}
}
