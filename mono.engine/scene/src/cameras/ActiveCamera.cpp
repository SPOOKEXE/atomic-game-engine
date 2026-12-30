#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/cameras/ViewportRay.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace engine::scene {

	ecs::Entity WorldCameraOf(const ecs::Store &store) {
		const ecs::Entity workspace = WorkspaceOf(store);
		if (workspace == ecs::NULL_ENTITY) return ecs::NULL_ENTITY;
		return store.FindFirstChildWhichIsA(workspace, WorldCameraClass());
	}

	ecs::Entity EnsureWorldCamera(ecs::Store &store) {
		if (store.AdoptOnly()) return ecs::NULL_ENTITY;
		const ecs::Entity workspace = WorkspaceOf(store);
		if (workspace == ecs::NULL_ENTITY) return ecs::NULL_ENTITY;
		ecs::Entity camera = WorldCameraOf(store);
		if (camera == ecs::NULL_ENTITY) {
			const auto *active = store.Resource<ActiveCamera>();
			if (active != nullptr && store.Alive(active->Entity) &&
				ecs::IsClientLocalInstance(store, active->Entity))
				return ecs::NULL_ENTITY;
			camera = store.CreateInstance(WorldCameraClass(), "Camera");
			if (camera == ecs::NULL_ENTITY) return camera;
			store.SetParent(camera, workspace);
		}
		const auto *active = store.Resource<ActiveCamera>();
		// A null selection is an explicit script choice. Recover only a missing
		// resource or a selected camera that has since been destroyed.
		if (active == nullptr || (active->Entity != ecs::NULL_ENTITY && !store.Alive(active->Entity))) {
			ActiveCamera selected = active ? *active : ActiveCamera{};
			selected.Entity = camera;
			store.SetResource(selected);
		}
		return camera;
	}

	bool HasVanishingPoint(const Camera &camera) {
		return camera.Projection == CameraProjection::Perspective;
	}

	namespace {
		// How far the picture moves right and up for each metre ahead, in metres.
		glm::vec2 Slant(const Camera &camera) {
			if (camera.Projection != CameraProjection::Oblique) return glm::vec2(0.0f);
			return camera.ObliqueDepth *
				   glm::vec2(std::cos(camera.ObliqueAngleRadians), std::sin(camera.ObliqueAngleRadians));
		}

		// Moves the far plane of a lens that has a vanishing point a little out, by two steps of a
		// float next to one.
		//
		// Where that plane is, the matrix says only by how much two of its rows differ. A far plane a
		// million near planes off differs by less than the rows are rounded by once they are turned
		// with the camera, so it would land anywhere from half as far on, and culling and the depth
		// image both cut the last hills off there. Now it is never nearer than it was asked to be. It
		// may be farther, or not there at all.
		glm::mat4 WithFarPlaneKept(glm::mat4 projection) {
			projection[2][2] *= 1.0f - 0x1p-22f;
			return projection;
		}

		// Has a lens that is far from the origin keep its near plane once its matrix is turned and moved
		// there, by a near plane as far on as whole steps of a float at the eye's place.
		//
		// A matrix holds the near plane only as the difference of two of its numbers, and each is as
		// large as the eye is far out. Three thousand kilometres out they are rounded to a quarter of a
		// metre, so a plane 0.1 m ahead landed anywhere, by which way the eye looked. All depths of the
		// picture hang on it: the ground of a planet was taken to be so near or so far that the air
		// before it came and went as the camera turned. The two rows are alike but for that plane here,
		// so nothing else is rounded into it, and there is no far plane.
		//
		// Within some 65 km of the origin, for the usual near plane, the matrix is left as it is.
		glm::mat4 WithNearPlaneKept(glm::mat4 projection, const core::Vector3 &eye) {
			const float away = eye.Magnitude(), near = -projection[3][2];
			const float step = std::nextafter(away, std::numeric_limits<float>::infinity()) - away;
			if (!(step > near / 16.0f) || !std::isfinite(step)) return projection;
			projection[2][2] = -1.0f;
			projection[3][2] = -std::ceil(near / step) * step;
			return projection;
		}

		// Identity for a lens or a picture without a size: a window reports zero height
		// while it is minimised, and a mirror target can be configured before it has one.
		// Dividing by either gives a matrix of infinities that then spreads into every
		// culled bound, and identity is a value a consumer can safely draw nothing from.
		//
		// No Y flip, matching what the renderer submits: SDL's Vulkan backend
		// already applies a negative-height viewport, so clip space is Y-up on
		// every backend. Depth is 0..1, pinned engine-wide by
		// GLM_FORCE_DEPTH_ZERO_TO_ONE in core's build rather than here - a
		// projection built under a different setting is a depth buffer that is
		// subtly inverted, and that reads as z-fighting rather than as a matrix
		// mistake.
		glm::mat4 ProjectionOf(const Camera &camera, float aspectRatio) {
			if (HasVanishingPoint(camera))
				return WithFarPlaneKept(
					glm::perspective(
						camera.FieldOfViewRadians, aspectRatio, camera.NearPlane, camera.FarPlane
					)
				);
			const float half = camera.OrthographicSize * 0.5f;
			if (!(half > 0.0f)) return glm::mat4(1.0f);
			glm::mat4 projection = glm::ortho(
				-half * aspectRatio, half * aspectRatio, -half, half, camera.NearPlane, camera.FarPlane
			);
			// Depth ahead of the camera is `-z`, so a slant to the right is a negative
			// share of `z`. Subtracting the lean of `ObliqueDistance` keeps that plane
			// where it would be without a slant.
			const glm::vec2 slant = Slant(camera);
			const glm::vec2 scale(projection[0][0], projection[1][1]);
			for (int axis = 0; axis < 2; ++axis) {
				projection[2][axis] = -slant[axis] * scale[axis];
				projection[3][axis] = -slant[axis] * camera.ObliqueDistance * scale[axis];
			}
			return projection;
		}
	}

	namespace {
		bool FiniteMatrix(const glm::mat4 &matrix) {
			for (int column = 0; column < 4; ++column)
				for (int row = 0; row < 4; ++row)
					if (!std::isfinite(matrix[column][row])) return false;
			return true;
		}
	}

	bool SameLens(const Camera &left, const Camera &right) {
		return left.FieldOfViewRadians == right.FieldOfViewRadians && left.NearPlane == right.NearPlane &&
			   left.FarPlane == right.FarPlane && left.MaxImageWidth == right.MaxImageWidth &&
			   left.MaxImageHeight == right.MaxImageHeight && left.ImageWidth == right.ImageWidth &&
			   left.ImageHeight == right.ImageHeight &&
			   left.RenderFeatures.Enable == right.RenderFeatures.Enable &&
			   left.RenderFeatures.Disable == right.RenderFeatures.Disable &&
			   left.ShowTags == right.ShowTags && left.HideTags == right.HideTags &&
			   left.OrthographicSize == right.OrthographicSize &&
			   left.ObliqueAngleRadians == right.ObliqueAngleRadians &&
			   left.ObliqueDepth == right.ObliqueDepth && left.ObliqueDistance == right.ObliqueDistance &&
			   left.Projection == right.Projection;
	}

	std::string_view Describe(CameraProjection projection) {
		switch (projection) {
		case CameraProjection::Orthographic:
			return "orthographic";
		case CameraProjection::Oblique:
			return "oblique";
		case CameraProjection::Perspective:
			break;
		}
		return "perspective";
	}

	bool ValidLens(const Camera &camera) {
		return std::isfinite(camera.FieldOfViewRadians) && camera.FieldOfViewRadians > 0.0f &&
			   camera.FieldOfViewRadians < std::numbers::pi_v<float> && std::isfinite(camera.NearPlane) &&
			   camera.NearPlane > 0.0f && std::isfinite(camera.FarPlane) &&
			   camera.FarPlane > camera.NearPlane && std::isfinite(camera.OrthographicSize) &&
			   camera.OrthographicSize > 0.0f && std::isfinite(camera.ObliqueAngleRadians) &&
			   std::isfinite(camera.ObliqueDepth) && std::isfinite(camera.ObliqueDistance) &&
			   camera.Projection <= CameraProjection::Oblique;
	}

	core::CFrame SnapToPixels(const core::CFrame &frame, const Camera &camera, uint32_t height) {
		if (HasVanishingPoint(camera) || height == 0 || !(camera.OrthographicSize > 0.0f)) return frame;
		// In doubles: far from the origin a float cannot hold a position in pixels.
		const double pixel = double(camera.OrthographicSize) / height;
		const glm::vec2 slant = Slant(camera);
		const core::Vector3 look = frame.LookVector();
		core::CFrame snapped = frame;
		const auto snap = [&](const core::Vector3 &axis, float lean) {
			// What a step of the camera moves the picture by, with a slant also a step
			// towards what it shows.
			const core::Vector3 across = axis + look * lean;
			const double at = double(frame.Position.X) * across.X + double(frame.Position.Y) * across.Y +
							  double(frame.Position.Z) * across.Z;
			snapped.Position =
				snapped.Position + axis * static_cast<float>(std::round(at / pixel) * pixel - at);
		};
		snap(frame.RightVector(), slant.x);
		snap(frame.UpVector(), slant.y);
		return snapped;
	}

	Viewer ViewerOf(const core::CFrame &frame, const glm::mat4 &projection) {
		constexpr float HEIGHTS_BACK = 500.0f;
		Viewer viewer{.Position = frame.Position, .Back = 0.0f, .Zoom = std::abs(projection[1][1])};
		// The row that divides by depth. Without one the rays are parallel.
		if (projection[2][3] != 0.0f || projection[0][0] == 0.0f || projection[1][1] == 0.0f) return viewer;
		// Along the ray through the middle of the picture: where it crosses the plane of
		// the camera, and how far it drifts for each metre ahead.
		const glm::vec2 scale(projection[0][0], projection[1][1]);
		const glm::vec2 middle = -glm::vec2(projection[3][0], projection[3][1]) / scale;
		const glm::vec2 drift = glm::vec2(projection[2][0], projection[2][1]) / scale;
		const core::Vector3 along = core::Vector3{drift.x, drift.y, -1.0f}.Unit();
		viewer.Back = 2.0f * HEIGHTS_BACK / std::abs(projection[1][1]);
		viewer.Position =
			frame.PointToWorldSpace(core::Vector3{middle.x, middle.y, 0.0f} - along * viewer.Back);
		viewer.Zoom = 2.0f * HEIGHTS_BACK;
		return viewer;
	}

	Viewer ViewerOf(const core::CFrame &frame, const Camera &camera) {
		return ViewerOf(frame, ProjectionOf(camera, 1.0f));
	}

	float Viewer::DetailScale() const {
		constexpr float HALF_REFERENCE = 0.7002075f; // The tangent of 35 degrees.
		return 1.0f / std::max(Zoom * HALF_REFERENCE, 1e-3f);
	}

	Viewer Viewer::Afar() const {
		// Metres. A float this large steps by 65 kilometres, so what is subtracted from it
		// does not show, and its square is still far from the largest one.
		constexpr float AFAR = 1e12f;
		if (!(Back > 0.0f)) return *this;
		return {.Position = {0.0f, AFAR, 0.0f}, .Back = AFAR, .Zoom = Zoom * (AFAR / Back)};
	}

	core::Ray
	CameraRay(const core::CFrame &frame, const Camera &camera, float aspectRatio, core::Vector2 point) {
		const float half = HasVanishingPoint(camera) ? std::tan(camera.FieldOfViewRadians * 0.5f)
													 : camera.OrthographicSize * 0.5f;
		const core::Vector3 across{point.X * half * aspectRatio, point.Y * half, 0.0f};
		if (HasVanishingPoint(camera))
			return core::Ray{
				frame.Position, frame.VectorToWorldSpace(across + core::Vector3{0.0f, 0.0f, -1.0f}).Unit()
			};
		// A point that leans right with depth is seen by a ray that runs left with it.
		const glm::vec2 slant = Slant(camera);
		const glm::vec2 lean = slant * camera.ObliqueDistance;
		return core::Ray{
			frame.PointToWorldSpace(across + core::Vector3{lean.x, lean.y, 0.0f}),
			frame.VectorToWorldSpace(core::Vector3{-slant.x, -slant.y, -1.0f}).Unit(),
		};
	}

	CameraMatrices ResolveCamera(const core::CFrame &frame, const Camera &camera, float aspectRatio) {
		CameraMatrices matrices;
		if (!(aspectRatio > 0.0f)) return matrices;
		// A lens with no height has no projection, and its view shows nothing either.
		if (!HasVanishingPoint(camera) && !(camera.OrthographicSize > 0.0f)) return matrices;
		matrices.View = glm::inverse(frame.ToMatrix());
		matrices.Projection = ProjectionOf(camera, aspectRatio);
		if (HasVanishingPoint(camera))
			matrices.Projection = WithNearPlaneKept(matrices.Projection, frame.Position);
		matrices.ViewProjection = matrices.Projection * matrices.View;
		// A script or a server may give a lens no image can be made with. Every bound
		// culled by it would turn out not to be a number.
		if (!FiniteMatrix(matrices.Projection) || !FiniteMatrix(matrices.View) ||
			!FiniteMatrix(matrices.ViewProjection))
			return {};
		return matrices;
	}

	namespace {
		// Which edge of a picture with parallel rays a plane leans towards. A slanted
		// projection turns the plane, so the signs are read in clip space.
		glm::vec2 ParallelSide(const glm::mat4 &projection, const glm::vec4 &plane) {
			const glm::vec4 leans = glm::transpose(glm::inverse(projection)) * plane;
			return {std::copysign(1.0f, leans.x), std::copysign(1.0f, leans.y)};
		}
	}

	glm::mat4 ObliqueProjection(
		const glm::mat4 &input, const core::CFrame &frame, const core::Vector3 &normal, float distance
	) {
		glm::mat4 projection = input;

		// No plane means no skew, which is what an unparented surface camera
		// and a degenerate placement both land on.
		const float normalLength = normal.Magnitude();
		if (!(normalLength > 0.0f)) {
			return projection;
		}

		const core::Vector3 unit = normal / normalLength;
		const glm::vec4 world(unit.X, unit.Y, unit.Z, -distance / normalLength);

		// **Into view space by the transpose of the camera's frame, not by its
		// inverse.** A plane is a covector: points go `p_view = View * p_world`
		// with `View = inverse(frame)`, so a plane goes by `inverse(View)`
		// transposed - and `inverse(View)` is the frame matrix itself. Using the
		// view matrix here instead compiles, runs, and clips against a plane
		// that is wrong wherever the camera is rotated.
		const glm::vec4 clip = glm::transpose(frame.ToMatrix()) * world;

		// Exactly on the plane has no projection volume. A nonzero separation
		// still needs clipping, including submillimetre exits of scaled portals.
		if (clip.w == 0.0f) {
			return projection;
		}

		// The frustum corner furthest towards the plane, in view space. Scaling
		// the substituted row by this is what keeps the far plane at 1 instead
		// of crushing the usable depth range into whatever the skew left.
		//
		// glm is column-major, so `projection[column][row]`. Parallel rays have no row
		// that divides by depth, which the short form counts on. One over the far plane is its last
		// value, and nought for one that is too far off to have a place.
		const glm::vec2 side(std::copysign(1.0f, clip.x), std::copysign(1.0f, clip.y));
		const glm::vec4 corner =
			projection[2][3] == 0.0f
				? glm::inverse(projection) * glm::vec4(ParallelSide(projection, clip), 1.0f, 1.0f)
				: glm::vec4(
					  (side.x + projection[2][0]) / projection[0][0],
					  (side.y + projection[2][1]) / projection[1][1],
					  -1.0f,
					  std::max((1.0f + projection[2][2]) / projection[3][2], 0.0f)
				  );

		// **`C / (C · Q)` and nothing subtracted**, which is the `0..1` form.
		// See the header: the `-1..1` derivation doubles this and subtracts the
		// `w` row, and using it under `GLM_FORCE_DEPTH_ZERO_TO_ONE` puts the
		// near plane in the wrong place in a way that looks like z-fighting.
		const glm::vec4 substituted = clip * (1.0f / glm::dot(clip, corner));

		projection[0][2] = substituted.x;
		projection[1][2] = substituted.y;
		projection[2][2] = substituted.z;
		projection[3][2] = substituted.w;

		return projection;
	}

	glm::mat4 SurfaceProjection(const SurfaceLens &lens, const core::CFrame &frame) {
		// A degenerate rectangle divides by zero and spreads infinities into
		// every bound derived from the matrix. Identity is the value a consumer
		// can draw nothing from safely, which is the same answer `ResolveCamera`
		// gives a zero aspect ratio.
		if (!(lens.Right > lens.Left) || !(lens.Top > lens.Bottom) || !(lens.NearPlane > 0.0f) ||
			!(lens.FarPlane > lens.NearPlane)) {
			return glm::mat4(1.0f);
		}

		return ObliqueProjection(
			WithFarPlaneKept(
				glm::frustum(lens.Left, lens.Right, lens.Bottom, lens.Top, lens.NearPlane, lens.FarPlane)
			),
			frame,
			lens.ClipNormal,
			lens.ClipDistance
		);
	}

	CameraMatrices ResolveSurfaceCamera(const core::CFrame &frame, const glm::mat4 &projection) {
		CameraMatrices matrices;
		matrices.View = glm::inverse(frame.ToMatrix());
		matrices.Projection = projection;
		matrices.ViewProjection = matrices.Projection * matrices.View;
		return matrices;
	}

	bool
	SetViewportSize(ecs::Store &store, uint32_t width, uint32_t height, std::optional<core::Vector2> points) {
		if (width == 0 || height == 0) {
			return false;
		}
		if (const auto *told = store.Resource<ViewportPoints>();
			points && points->X > 0.0f && points->Y > 0.0f) {
			if (told == nullptr || told->Size != *points) store.SetResource(ViewportPoints{*points});
		} else if (told != nullptr) {
			store.RemoveResource<ViewportPoints>();
		}

		const ActiveCamera *active = store.Resource<ActiveCamera>();
		if (active == nullptr) {
			return false;
		}

		const float aspectRatio = static_cast<float>(width) / static_cast<float>(height);
		if (active->AspectRatio == aspectRatio && active->ViewportHeight == height) {
			return true;
		}

		auto *mutableActive = store.ResourceMutable<ActiveCamera>();
		if (mutableActive == nullptr) {
			return false;
		}

		mutableActive->AspectRatio = aspectRatio;
		mutableActive->ViewportHeight = height;
		return true;
	}
}
