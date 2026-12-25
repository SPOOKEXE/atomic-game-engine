#pragma once

// Which camera a world is looked at from, and the matrices that follow from it.
//
// `Camera` is a component because a world may hold several of them - a
// spectator, a cutscene, a security monitor - and under the instance model a
// camera is an instance, which is a row. This is the other half: a resource
// naming the live one, so "where is the camera" is a lookup rather than a walk
// over every camera row asking which is in charge.
//
// **This holds no `render::Camera` and must never hold one.** That type is
// `client` tier: a server-tier host resolves a view for a hosted world and
// cannot name it, and reaching for it would put presentation in the type a
// headless world writes. What the resource carries is a handle and an aspect
// ratio - arithmetic and a number, not device state.
//
// **The matrices are not cached on the resource, and a cache was tried.** The
// resource carried a `CameraMatrices` and a `ResolveActiveCamera` system to
// fill it from v0.4 to v0.19, on the argument that one copy stops a culling
// pass, a draw-list build and an overlay disagreeing about which tick they were
// looking at. The argument does not survive contact with the consumers: every
// one of them needs matrices built against *its own* target. `render`'s
// `ViewRecording` builds them against the swapchain and against a near plane it
// has shrunk for the nearest portal pane, `render::ResolveSpatialPointer`
// against the `gui::Screen`, and `studio::Overlay` against a viewport panel -
// and the studio round-robins two panels of different sizes through one world,
// so there is no single answer a resource could hold. One cached set could
// serve at most one of the three and would be quietly wrong for the others,
// which is worse than the disagreement it was meant to prevent. `ResolveCamera`
// below is the shared part: one function, so nobody disagrees about handedness,
// clip depth or the order of the product, and each caller supplies its own
// aspect.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>

#include <glm/mat4x4.hpp>

#include <cstdint>
#include <optional>
#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// A camera's view and projection, already resolved.
	//
	// Column-major and Vulkan-convention: Y-up clip space and depth mapped to
	// `0..1`, which is what `GLM_FORCE_DEPTH_ZERO_TO_ONE` in `core`'s build
	// pins for the whole engine. A projection built under a different setting
	// is a depth buffer that is subtly inverted, and it reads as a z-fighting
	// bug rather than as a matrix mistake.
	//
	// @since v0.4
	struct CameraMatrices {
		// World space to view space: the inverse of the camera's frame.
		glm::mat4 View{1.0f};

		// View space to clip space.
		glm::mat4 Projection{1.0f};

		// `Projection * View`, kept because every consumer wants the product
		// and a second multiply per pass is a second chance to get the order
		// backwards.
		glm::mat4 ViewProjection{1.0f};
	};

	// The world's live camera.
	//
	// A resource: there is one of it, and nothing iterates it.
	//
	// @since v0.4
	struct ActiveCamera {
		// The entity carrying the live `Camera` and `Transform`.
		//
		// A handle rather than a copy of the values, so there is exactly one
		// place a camera's field of view is written and no way for the live
		// camera to disagree with the row it came from.
		ecs::Entity Entity;

		// Width over height of whatever this world is being drawn into.
		//
		// Written by the consumer - a window, an offscreen target, a mirror's
		// texture - because a world has no idea how big anybody's screen is.
		// **Read by the world rather than by the thing that wrote it**:
		// `FrustumCorners` builds the viewer's frustum from it and `FitExtents`
		// clamps every surface camera against it, so a mirror is only fitted to
		// what the viewer can see once somebody has said. `SetViewportSize` is
		// the writer and carries what a wrong one looks like.
		float AspectRatio = 1.0f;

		// Pixels down whatever this world is being drawn into, written beside
		// `AspectRatio` by `SetViewportSize`. Zero until a consumer has said;
		// readers that need a pixel scale skip their work at zero. It also
		// fills what was explicit padding, so a snapshot holds no
		// uninitialised bytes.
		uint32_t ViewportHeight = 0;
	};

	// Finds the default authority camera directly under this world's Workspace.
	//
	// @param store The world to search.
	// @return The camera, or a null entity when absent.
	ecs::Entity WorldCameraOf(const ecs::Store &store);

	// Creates the default authority camera if missing, and selects it when the
	// selection is missing or destroyed. An explicit null selection is preserved.
	// Replicas create their own local viewer instead.
	//
	// @param store The world to furnish.
	// @return The camera, or a null entity when it cannot be created.
	ecs::Entity EnsureWorldCamera(ecs::Store &store);

	// Builds the matrices for one camera at one placement.
	//
	// The one place the engine decides what a camera's matrices are. Every
	// consumer that built its own would be a consumer that can disagree about
	// handedness, clip depth or the order of the product.
	//
	// A zero or negative `aspectRatio` yields identity matrices rather than a
	// projection full of infinities: a window reports zero height while it is
	// minimised, and that is an ordinary frame rather than an error.
	//
	// @param frame       The camera's world-space placement.
	// @param camera      The lens: its projection, how much it sees and its clipping distances.
	// @param aspectRatio Width over height of the target.
	// @return The resolved view, projection and their product.
	CameraMatrices ResolveCamera(const core::CFrame &frame, const Camera &camera, float aspectRatio);

	// Whether two lenses draw the same view. `Type` says how the pose is driven, so it
	// does not count.
	bool SameLens(const Camera &left, const Camera &right);

	// Whether the lens and its settings can make a projection at all.
	bool ValidLens(const Camera &camera);

	// The projection's name in a report: "perspective", "orthographic" or "oblique".
	std::string_view Describe(CameraProjection projection);

	// Whether a camera has a vanishing point, so its rays all start at the eye. False
	// means the rays are parallel.
	bool HasVanishingPoint(const Camera &camera);

	// Where the light of a picture arrives, for everything that asks how far away or at
	// what angle a surface is seen: shading, fog, sorting and levels of detail.
	//
	// **A picture with parallel rays gets a viewer too, far behind the camera**, five
	// hundred picture heights back along its rays. From there the rays are parallel to
	// a thousandth of a radian, so a term that knows only an eye is right for every
	// projection, and none of them needs to know which one it has. What starts at the
	// eye rather than looks at it, a ray or a march, starts on the near plane instead.
	//
	// @since v0.28
	struct Viewer {
		core::Vector3 Position;
		// How far behind the camera that is, which a distance from the camera adds. Zero
		// for a camera with a vanishing point: it is the camera.
		float Back = 0.0f;
		// Half a picture height over what it covers one metre from the viewer, which is
		// one over the tangent of half its field of view. Times half the height in
		// pixels, it gives the pixels a metre covers there.
		float Zoom = 1.0f;

		// What a distance from the viewer is worth on a lens of 70 degrees, which is
		// what authored detail distances mean.
		float DetailScale() const;

		// What turns a distance from the viewer into the one an authored distance is
		// compared with. One where the viewer is the camera. With parallel rays it is how
		// far a lens of 70 degrees would stand to show the same picture.
		float DistanceScale() const {
			return Back > 0.0f ? DetailScale() : 1.0f;
		}

		// Whom to measure an authored distance from: `(point - Position).Magnitude()`
		// times `DistanceScale()`, both of what this returns. The viewer itself where it
		// is the camera. With parallel rays, one so far away that every point of the
		// world is as far from it, so neither where the camera stands nor where a thing
		// stands counts, only how much the picture shows.
		//
		// It says nothing about where the viewer is: what sorts, faces, fogs or pulls
		// along a ray takes `Position` of the viewer.
		Viewer Afar() const;
	};
	//@{
	Viewer ViewerOf(const core::CFrame &frame, const Camera &camera);
	// The same for a view that brings its projection.
	Viewer ViewerOf(const core::CFrame &frame, const glm::mat4 &projection);
	//@}

	// A camera moved sideways, by half a pixel at most, so that the world lies on whole
	// pixels of its picture.
	//
	// Pixel art drawn at a whole number of pixels per metre keeps its texels square and
	// still while the camera glides. Only a picture with parallel rays has one size of
	// pixel everywhere, so a camera with a vanishing point is returned as it is.
	//
	// @param frame  The camera's world-space placement.
	// @param camera The lens.
	// @param height The picture's height in pixels. Zero changes nothing.
	// @since v0.28
	core::CFrame SnapToPixels(const core::CFrame &frame, const Camera &camera, uint32_t height);

	// The ray through one point of the image, from the plane of the eye.
	//
	// @param frame       The camera's world-space placement.
	// @param camera      The lens.
	// @param aspectRatio Width over height of the image.
	// @param point       The point, with -1 to 1 from left to right and bottom to top.
	// @return The ray, unit length.
	core::Ray
	CameraRay(const core::CFrame &frame, const Camera &camera, float aspectRatio, core::Vector2 point);

	// Any projection, with its near plane skewed onto a world-space plane.
	//
	// **Not the `Oblique` projection of a camera**, which slants the picture and leaves
	// the near plane alone.
	//
	// **Lengyel's oblique frustum, applied to a projection somebody else
	// built.** Everything in front of the plane survives clipping and everything
	// behind it does not, at any angle - which is what a mirror wants for its own
	// pane, so the frame and the back of the glass cannot occlude the reflection,
	// and what a portal cannot work without: its destination is set into a wall,
	// and the wall would otherwise draw across the hole it leads through.
	//
	// **Separate from `SurfaceProjection` because the two callers start from
	// different frustums.** A surface camera skews a frustum fitted to its pane;
	// the recursive portal pass skews the **screen's own** projection, unchanged,
	// which is what makes a pane's clip-space position in the parent view the
	// same coordinate as its position in the sub-render. One skew, stated once.
	//
	// **Written for `0..1` depth, and the difference is not cosmetic.**
	// Lengyel's published derivation maps the near plane to `-1`, so it
	// substitutes `C·2/(C·Q)` and subtracts the `w` row. `GLM_FORCE_DEPTH_ZERO_TO_ONE`
	// is pinned engine-wide in `core`'s build, where near is `0` - so the
	// substitution is `C/(C·Q)` and nothing is subtracted. Using the other form
	// here would put the near plane half a unit into the scene and read as
	// z-fighting rather than as a matrix mistake, which is the trap
	// `CameraMatrices` above already warns about.
	//
	// The camera must be on the near side of the plane: the normal points away
	// from it, into the space being looked at. A camera level with the plane gets
	// the projection back unchanged, because there is no half to keep.
	//
	// @param projection The frustum to skew.
	// @param frame      The camera's world-space placement, which is what takes
	//                   the plane into view space.
	// @param normal     The plane's normal in world space. A zero-length one
	//                   means no plane and no skew.
	// @param distance   `normal · point` for any point on the plane.
	// @return The skewed projection, or `projection` when there is nothing to
	//         skew against.
	// @since v0.15
	glm::mat4 ObliqueProjection(
		const glm::mat4 &projection, const core::CFrame &frame, const core::Vector3 &normal, float distance
	);

	// The projection a surface camera renders through.
	//
	// **Off-axis, so it is a window rather than a cone.** The four extents are
	// independent, so a frustum fitted to a pane from off to one side leans
	// instead of widening symmetrically about the view axis - which is the same
	// coverage at twice the texel density, and what `SurfaceCameras.hpp` named
	// as the change it was waiting for.
	//
	// **Then skewed by `ObliqueProjection`, if the lens carries a clip plane.**
	//
	// @param lens  The fitted extents and the plane, in world space.
	// @param frame The camera's world-space placement, which is what takes the
	//        plane into view space.
	// @return The projection alone. Compose it with `ResolveSurfaceCamera`.
	// @since v0.14
	glm::mat4 SurfaceProjection(const SurfaceLens &lens, const core::CFrame &frame);

	// Builds the matrices for a camera whose projection is already decided.
	//
	// **The surface path's `ResolveCamera`.** A surface camera's frustum is not
	// a field of view - it is fitted to a pane and possibly skewed - so there is
	// nothing for `ResolveCamera` to derive it from. This exists so the one
	// convention that still has to be shared, `View = inverse(frame)` and
	// `ViewProjection = Projection * View`, stays in this file rather than being
	// repeated wherever a projection is handed in.
	//
	// @param frame      The camera's world-space placement.
	// @param projection The projection to use as given.
	// @return The resolved view, projection and their product.
	// @since v0.14
	CameraMatrices ResolveSurfaceCamera(const core::CFrame &frame, const glm::mat4 &projection);

	// Tells a world how big the thing drawing it is.
	//
	// **`ActiveCamera::AspectRatio` had no writer at all until this existed**,
	// and the consequence was not a wrong projection - the renderer builds its
	// own matrix from its own target size - but a wrong *mirror*. `FrustumCorners`
	// reads this field to build the viewer's frustum, `FitExtents` clamps every
	// surface camera's fit against it, and a fit narrower than the pane leaves
	// the rest of the pane projecting outside `0..1`, where `opaque.frag` draws
	// flat tint instead of the reflection. With the field left at its default
	// `1.0` the clamp was a *square* screen, so a mirror on a 1631x599 viewport
	// kept 37% of the width the viewer could actually see and lost the rest to a
	// hard vertical edge that looked exactly like a cull box. Nothing was culled.
	//
	// **Every frame by whoever is drawing, not once at install.** Windows are
	// resized and viewport panels are dragged, and the studio round-robins two
	// panels of different sizes through one world - the same last-writer-wins
	// arrangement `ActiveCamera::Entity` already has, and for the same reason:
	// both are facts about the thing looking, and a world cannot know either.
	//
	// **Called after whatever names the eye**, because `SetResource` replaces the
	// whole resource. `EnsureViewerCamera` and `AimReplicaViewer` both write one
	// out per frame, so this landing first would be overwritten by it.
	//
	// A dimension of zero is ignored rather than stored: a minimised window
	// reports zero height, and a zero aspect is a projection of infinities -
	// which `ResolveCamera` already refuses, and which would make every mirror
	// in the world unfittable for as long as the window stayed down.
	//
	// @param store  The world being drawn.
	// @param width  How many pixels across.
	// @param height How many pixels down.
	// @param points The same image in the logical pixels the interface and the
	//               pointer use, which `Camera.ViewportSize` answers. Unset
	//               where a logical pixel is a physical one.
	// @return Whether it was recorded. False when the world has no `ActiveCamera`
	//         to tell, and false for a degenerate size.
	// @since v0.15
	bool SetViewportSize(
		ecs::Store &store, uint32_t width, uint32_t height, std::optional<core::Vector2> points = std::nullopt
	);
}
