#pragma once

// arch-waiver public-header: forward studio API. Viewport integrations share
// this complete projection contract.

// How a viewport panel maps between the world, the texture, and the panel.
//
// **This is the piece `docs/retired/v07v08.md` §4.2 names as most likely to be got
// wrong, and it has two traps in it rather than one.**
//
// ## The texture is last frame's
//
// `mono.studio/AGENTS.md`: the viewport is a `render::SceneTarget` shown with
// `ImGui::Image`, and the image is the *previous* frame's texture, because imgui
// records its draw lists before the renderer runs. Anything drawn over that
// image - a grid, a selection outline, a gizmo - is composited this frame.
//
// So an overlay projected with *this* frame's camera sits over a world drawn
// from *last* frame's, and the two disagree by exactly one frame of camera
// motion. Standing still it looks perfect. Flying, the grid swims against the
// ground and the outline trails the part it is outlining, which reads as a
// renderer fault rather than as a projection using the wrong matrix.
//
// The fix is not a smaller error; it is the right matrix. A panel keeps the
// `ViewProjection` that produced the texture it is currently displaying, and the
// overlay uses that. The one-frame lag is then shared by the world and the
// things drawn on it, so they agree - which is the same trade `world::ViewChannel`
// and `SurfaceView` already make.
//
// ## The image rect is not the panel rect
//
// `render::Renderer` reports how much of a slot's texture the world was actually
// drawn into, and it is not necessarily all of it: targets are allocated in
// rounded blocks and the drawn region is the panel-sized sub-rect inside. Panel
// space therefore maps to **that sub-rect**, not to the panel.
//
// Getting this wrong is worse than getting the matrix wrong, because the error
// is small and constant. A grid a few pixels out looks like a grid. Picking a
// few pixels out selects the wrong part only near an edge, which is the version
// of a bug that gets reported as "sometimes it selects the wrong thing".
//
// ## Why this is not in `render`
//
// `mono.engine/render` has no debug-line facility at all, and adding one at L12
// for an editor's furniture is the wrong place for it. The overlay is drawn into
// the panel's imgui draw list; this header is the arithmetic that makes that
// possible, and it is pure - no imgui, no store, no device - which is why
// `tests/Projection.cpp` can exercise it at all.
//
// @tier L12 · client

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/Components.hpp>

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>

#include <cstdint>

namespace studio {
	// A source image fitted uniformly inside a viewport panel.
	struct ViewportImageRect {
		// Top-left corner and fitted dimensions in panel coordinates.
		//@{
		glm::vec2 Min{0.0f, 0.0f};
		glm::vec2 Size{0.0f, 0.0f};
		//@}
	};

	// Preserves a completed frame's aspect ratio while its panel is resizing.
	ViewportImageRect FitViewportImage(glm::vec2 panelSize, uint32_t imageWidth, uint32_t imageHeight);

	// How far an oriented box reaches from its centre along a direction.
	//
	// **The support function, which is what "resting on it" needs.** A box laid
	// on a slope touches it at one corner, and the distance from the centre to
	// that corner along the surface normal is exactly this sum - using half the
	// height instead would sink a tilted part into the ground by however much it
	// is tilted.
	//
	// @param frame     Where the box is and how it is turned.
	// @param half      Its half-extents, in its own axes.
	// @param direction Which way to reach. Length one.
	// @return The distance from the centre to the surface along `direction`.
	// @since v0.13
	float SupportAlong(
		const engine::core::CFrame &frame,
		const engine::core::Vector3 &half,
		const engine::core::Vector3 &direction
	);

	// A rotation with its up along a surface normal, turned as little as it can
	// be.
	//
	// **The old facing is projected onto the new plane rather than discarded.**
	// A part dropped onto a wall has to keep pointing the way its author left it
	// pointing; rebuilding the basis from the normal alone would spin it to
	// whatever the arbitrary second axis happened to be, and every part dropped
	// on that wall would end up facing the same way whatever anybody had done.
	//
	// **`LookVector` is `-Z`**, so the basis's third column is the *back*.
	// Getting that the other way round mirrors every part that is dropped, which
	// reads as the model being wrong rather than the maths - which is most of
	// why this is a named function with a suite rather than eight lines inside a
	// drag.
	//
	// @param was    The rotation to keep as much of as possible.
	// @param normal The surface's outward normal. Need not be unit length.
	// @return The aligned rotation, or `was.Rotation()` when the old facing says
	//         nothing about the new plane.
	// @since v0.13
	glm::quat AlignedTo(const engine::core::CFrame &was, const engine::core::Vector3 &normal);

	// One viewport panel's mapping, for one frame.
	//
	// Built from what the renderer reported for the texture now on screen - see
	// the header note. Every field is in the space its name says: `Matrix` takes
	// world to clip, and the two rect fields are in the panel's own coordinates
	// with the origin at the panel's content top-left.
	//
	// @since v0.7
	struct PanelProjection {
		// `Projection * View`, in the form `scene::CameraMatrices::ViewProjection`
		// gives it.
		//
		// **Rebuilt by a second `scene::ResolveCamera`, not handed over by the
		// renderer.** `Editor::ProjectionFor` resolves the same camera frame,
		// the same lens and the same aspect ratio that `PresentWorld` is about
		// to resolve, so the two agree by construction rather than by being one
		// object. Sharing the renderer's copy would mean the overlay pass
		// reading a matrix produced after it - the frame order the header note
		// describes runs the wrong way for that.
		//
		// The usual objection to computing a thing twice is that the two copies
		// drift. Here they cannot, because the only inputs that could diverge
		// are ones the answer does not use: under a perspective divide `w` is
		// `-z_view`, so where a point lands in x and y comes from the frame, the
		// field of view and the aspect ratio and from neither clipping plane.
		// The retained planes also bound spatial GUI picking.
		glm::mat4 Matrix{1.0f};

		// Where the camera was when that matrix was made. Carried rather than
		// extracted from the inverse: it is already to hand at every call site,
		// and inverting a matrix to recover something the caller knows is both
		// slower and less exact.
		engine::core::Vector3 Eye;

		// The camera used to form Matrix. Spatial GUI routing uses the same
		// view, including when this panel still shows an older frame.
		//@{
		engine::core::CFrame CameraFrame;
		// Its near plane is the clip plane for `ProjectSegment`, **and an epsilon will
		// not do.** For a perspective matrix clip-space `w` *is* the distance in front
		// of the camera, so clipping at a tiny `w` puts the cut point at the eye itself,
		// where the divide sends it to coordinates in the millions, and imgui rasterises
		// that as a stripe across the whole viewport. Clipping at the near plane puts it
		// where the geometry genuinely stops being visible.
		// arch-waiver ecs-copy: made for one call, for a picture that may be an older one.
		engine::scene::Camera Lens;
		//@}

		// The panel-space rectangle the world was drawn into. See the header:
		// this is the renderer's reported sub-rect, not the panel.
		glm::vec2 ImageMin{0.0f, 0.0f};

		// How big that rectangle is, in the same space as `ImageMin`.
		glm::vec2 ImageSize{1.0f, 1.0f};

		// Pixel extent of the render target which produced the image. This is
		// intentionally separate from `ImageSize`: a high-DPI target or a camera
		// image ceiling can have a different pixel count while its completed image
		// is fitted into the same panel rectangle. LOD area uses these pixels;
		// screen-space overlays use `ImageSize`.
		glm::vec2 RenderSize{0.0f, 0.0f};

		// Reports whether this describes a rectangle anything could be drawn in.
		//
		// @return `true` when both dimensions are positive.
		bool IsValid() const {
			return ImageSize.x > 0.0f && ImageSize.y > 0.0f;
		}

		// Projects a world point into panel coordinates.
		//
		// **Returns `false` for anything at or behind the eye plane**, rather
		// than a point. A clip-space `w` of zero or less is a point the
		// perspective divide turns into a mirrored ghost in front of the camera
		// - a grid line behind you drawn across the sky - and there is no
		// sensible panel coordinate to hand back instead. Callers clip the
		// segment, or skip it.
		//
		// @param world The point.
		// @param panel Filled in on success, in panel coordinates.
		// @return `false` when the point is not in front of the camera.
		bool WorldToPanel(engine::core::Vector3 world, glm::vec2 &panel) const;

		// Projects a world-space sphere to a panel circle, for markers that
		// should shrink with distance (a Team Create collaborator's ball).
		//
		// The radius is measured along the camera's right axis, so it is the
		// same however the camera is rolled.
		//
		// @param centre       The sphere's centre.
		// @param radius       Its radius in studs.
		// @param panelCentre  Filled in on success.
		// @param panelRadius  Filled in on success, in panel units.
		// @return `false` when the centre is not in front of the camera.
		bool ProjectSphere(
			engine::core::Vector3 centre, float radius, glm::vec2 &panelCentre, float &panelRadius
		) const;

		// Projects a world-space line segment, clipping it against the eye
		// plane.
		//
		// **What a grid line actually needs, and why `WorldToPanel` twice is not
		// enough.** A line crossing behind the camera has one endpoint that
		// cannot be projected at all; dropping the whole segment leaves holes in
		// the grid exactly where it passes the viewer, which is most of the
		// screen when you are standing on it. Clipping keeps the visible part.
		//
		// The clip is exact rather than iterative: clip-space `w` is a dot
		// product with a row of the matrix and therefore linear in world
		// position, so the crossing point is one interpolation.
		//
		// @param from The segment's start.
		// @param to   The segment's end.
		// @param outFrom Filled in with the panel-space start.
		// @param outTo   Filled in with the panel-space end.
		// @return `false` when the whole segment is behind the eye plane.
		bool ProjectSegment(
			engine::core::Vector3 from, engine::core::Vector3 to, glm::vec2 &outFrom, glm::vec2 &outTo
		) const;

		// Builds the world-space ray under a panel point.
		//
		// The ray a click means: it starts at the eye and passes through the
		// point on the near plane the pointer is over. Without a vanishing point it
		// starts on that plane instead, because every pixel has an eye of its own. What `spatial::Raycast`
		// takes, and therefore what viewport picking is made of.
		//
		// A point outside the image rect still yields a ray - the arithmetic is
		// the same and refusing would make the caller ask twice. Ask
		// `ContainsPanel` when the distinction matters.
		//
		// @param panel The panel-space point.
		// @return The ray, with a unit direction.
		engine::core::Ray PanelToRay(glm::vec2 panel) const;

		// How far away a world point looks: the metres to the eye, or for parallel rays
		// the metres at which a lens of 70 degrees would draw it this large. Sizes that
		// stay the same on screen are a multiple of it.
		float DistanceTo(const engine::core::Vector3 &point) const;

		// The point that overlays with a limited reach gather around. The eye, or for
		// parallel rays the middle of what they cross, since their eye is only a plane.
		engine::core::Vector3 Around() const;

		// Whether a panel point is over the drawn world rather than beside it.
		//
		// @param panel The panel-space point.
		// @return `true` when it is inside the image rect.
		bool ContainsPanel(glm::vec2 panel) const;
	};

	// The panel-space rectangle covered by an oriented world box.
	//
	// Every edge is clipped against the camera near plane before its endpoints
	// contribute. Projecting only the eight corners loses a box that crosses the
	// eye plane, which is exactly the large nearby part a drag selection must not
	// skip.
	//
	// @param panel The viewport mapping used to draw the scene.
	// @param frame The box centre and orientation.
	// @param half The box half extents in local space.
	// @param minimum Filled with the smallest panel coordinate.
	// @param maximum Filled with the largest panel coordinate.
	// @return `false` when the box lies wholly behind the camera.
	// @since v0.19
	bool ProjectBoxBounds(
		const PanelProjection &panel,
		const engine::core::CFrame &frame,
		const engine::core::Vector3 &half,
		glm::vec2 &minimum,
		glm::vec2 &maximum
	);

	// Whether two closed panel-space rectangles overlap. Inputs may be dragged
	// in either direction and are normalised here.
	//
	// @since v0.19
	bool PanelRectanglesOverlap(glm::vec2 firstA, glm::vec2 firstB, glm::vec2 secondA, glm::vec2 secondB);
}
