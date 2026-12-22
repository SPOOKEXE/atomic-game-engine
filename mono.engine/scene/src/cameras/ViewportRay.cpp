#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/ViewEye.hpp>
#include <engine/scene/cameras/ViewportRay.hpp>

#include <cmath>

namespace engine::scene {
	bool ResolveCameraViewport(const ecs::Store &store, ecs::Entity camera, CameraViewport &viewport) {
		const Camera *lens = store.Get<Camera>(camera);
		if (lens == nullptr || !store.Alive(camera)) return false;

		if (const auto *presented = store.Resource<PresentedView>();
			presented != nullptr && presented->Camera == camera && presented->Size.X > 0.0f &&
			presented->Size.Y > 0.0f) {
			viewport.Frame = presented->Frame;
			viewport.FieldOfViewRadians = presented->FieldOfViewRadians > 0.0f ? presented->FieldOfViewRadians
																			   : lens->FieldOfViewRadians;
			viewport.Size = presented->Size;
			return true;
		}

		if (!ResolveViewEye(store, camera, viewport.Frame)) return false;
		viewport.FieldOfViewRadians = lens->FieldOfViewRadians;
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
		core::Vector3 local{0.0f, 0.0f, -1.0f};
		if (viewport.Size.X > 0.0f && viewport.Size.Y > 0.0f && viewport.FieldOfViewRadians > 0.0f) {
			// Normalised device coordinates, Y up, then scaled onto the plane one
			// metre in front of the eye.
			const float halfHeight = std::tan(viewport.FieldOfViewRadians * 0.5f);
			const float aspect = viewport.Size.X / viewport.Size.Y;
			const float x = point.X / viewport.Size.X * 2.0f - 1.0f;
			const float y = 1.0f - point.Y / viewport.Size.Y * 2.0f;
			local = core::Vector3{x * halfHeight * aspect, y * halfHeight, -1.0f};
		}
		const core::Vector3 direction = viewport.Frame.VectorToWorldSpace(local).Unit();
		return core::Ray{viewport.Frame.Position + direction * depth, direction};
	}

	float WorldToViewportPoint(
		const CameraViewport &viewport, const core::Vector3 &position, core::Vector2 &point
	) {
		point = viewport.Size * 0.5f;
		if (viewport.Size.X <= 0.0f || viewport.Size.Y <= 0.0f || viewport.FieldOfViewRadians <= 0.0f)
			return 0.0f;
		const core::Vector3 local = viewport.Frame.PointToObjectSpace(position);
		const float depth = -local.Z;
		if (depth <= 0.0f) return depth;
		const float halfHeight = std::tan(viewport.FieldOfViewRadians * 0.5f) * depth;
		const float halfWidth = halfHeight * viewport.Size.X / viewport.Size.Y;
		point = core::Vector2{
			(local.X / halfWidth + 1.0f) * 0.5f * viewport.Size.X,
			(1.0f - local.Y / halfHeight) * 0.5f * viewport.Size.Y
		};
		return depth;
	}
}
