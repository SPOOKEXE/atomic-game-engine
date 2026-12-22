#pragma once

// Surface views rendered into textures, and the recursion depth caps.

#include <engine/core/types/CFrame.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>

#include <glm/mat4x4.hpp>

#include <cstdint>

namespace engine::render {
	// Planner outcome of a cross-world capture demand.
	enum class PortalDemandStatus { Ready, Hidden, Invalid, Unsupported };

	// A mirror: a pane that shows a capture of the world, and how to take it.
	//
	// The renderer plans every view's captures from its own eye and these
	// rectangles (`SurfaceCapturePlan`), one capture for the pane itself and one
	// for each pane seen inside another's picture.
	//
	// @since v0.6
	struct SurfaceView {
		// Which surface index this renders, matching `scene::Visual::Surface` on
		// whatever samples it.
		//
		// **The pairing is by number and nothing else**, which is what lets a
		// replica reflect at all: the wire carries components and not the tree,
		// so "the camera belonging to this pane" cannot be a parent link on the
		// far end. `scene::AimSurfaceCameras` is what makes the two numbers
		// agree, by writing the camera's index onto the pane it is parented to.
		//
		// At or above `scene::MAX_SURFACES` the view is dropped with a line in
		// the log, rather than silently rendering nothing.
		int16_t Index = 0;

		// Where the pane's camera is for the eye this view was collected for, in
		// world space.
		core::CFrame Frame;

		// The pane the camera reflects through.
		//
		// A mirror's camera is a function of the pane and the viewer
		// (`scene::ReflectCamera`), so holding the rectangle is what lets a
		// capture place that camera for a viewer that is not the eye: a pane seen
		// inside another pane's picture. It is not read off a component, because
		// measuring a face is `scene::GatherSurfacePanes`' job.
		//
		// `Centre ± First ± Second` is the four corners, as everywhere else.
		//
		// @since v0.15
		//@{
		core::Vector3 PaneCentre;
		core::Vector3 PaneNormal;
		core::Vector3 PaneFirst;
		core::Vector3 PaneSecond;
		//@}

		// The lens the pane's author gave the camera, which is what a camera
		// placed for a deeper viewer has to be fitted at.
		//
		// Carried rather than read back out of `Projection`, which recovers the
		// far plane badly.
		//
		// @since v0.15
		//@{
		float PaneNear = 0.1f;
		float PaneFar = 500.0f;
		//@}

		// What `Frame`'s camera renders through, already built.
		//
		// The frustum is fitted to the pane's four corners, so it is off-axis and
		// obliquely clipped at the glass, which a field of view cannot say. Built
		// by `scene::SurfaceProjection` from a `scene::SurfaceLens`.
		//
		// @since v0.14
		glm::mat4 Projection{1.0f};

		// How wide the texture is. Square is not required; a wide mirror wants a
		// wide target, and giving it a square one wastes half the texels.
		uint32_t Width = 1024;

		// How tall the texture is.
		uint32_t Height = 1024;

		// How opaque the projected image is, 0 transparent to 1 solid.
		//
		// **The image's own opacity and not the part's**, which is the whole
		// distinction `scene::SurfaceCamera::ImageTransparency` exists to make:
		// how much of the world shows through the glass and how much of the glass
		// shows through the reflection are two facts, and writing the image with
		// the part's alpha meant fading a mirror faded its reflection to nothing.
		//
		// Carried as opacity rather than as transparency because that is what the
		// shader multiplies by; the flip happens once, where the component is
		// read, rather than in a shader nobody can put a breakpoint in.
		float ImageOpacity = 1.0f;

		// What the image is put through before a pane shows it.
		//
		// **A grade at the sampling site rather than a second pass.** The
		// surface texture holds an ordinary picture of the world whatever this
		// says; `opaque.frag` applies the effect where the pane reads it. So an
		// effect costs no render target, no extra pipeline and no bind, and the
		// surfaces that ask for none pay for none.
		//
		// From `scene::SurfaceCamera::Effect`.
		//
		// @since v0.13
		scene::SurfaceEffect Effect = scene::SurfaceEffect::None;

		// Which tags an instance must carry to be drawn into this surface, or
		// zero for all of them.
		//
		// From `scene::SurfaceCamera::TagFilter`. **Applied per instance in the
		// draw loop rather than by re-ordering the draw list**, because the
		// order is shared by every view and a filter is per view: partitioning
		// it for one surface would be partitioning it for all of them, and the
		// screen pass would then draw the group instead of the world.
		uint64_t TagFilter = 0;

		// From `scene::SurfaceCamera::DoubleSided`. False skips the capture for
		// any viewer behind the pane, at every level of the recursion.
		bool DoubleSided = true;

		// How many times a second this surface may redraw, or zero for every
		// frame.
		//
		// From `scene::SurfaceCamera::FPS`, and honoured beside the content
		// signature rather than instead of it: a surface redraws when its image
		// has changed **and** it is visible **and** its interval has elapsed.
		// The three are independent reasons to skip, and a surface that fails
		// any of them keeps the texture it has along with the matrices that
		// drew it.
		//
		// **Needs `Renderer::SetAnimationTime`**, which is the frame clock this
		// class already has. A host that never sets one leaves it at zero, and
		// a surface capped against a clock that never advances would render once
		// and freeze - so a non-advancing clock is treated as uncapped.
		//
		// @since v0.15
		float FPS = 0.0f;
	};

	// The deepest shared capture tree and cross-world capture recursion a
	// renderer accepts. Deeper requests are clamped, with the frame drawn
	// rather than refused.
	//
	// @since v0.15
	inline constexpr uint32_t MAX_PORTAL_DEPTH = 4;

	// The most levels of mirror-in-mirror `Renderer::SetSurfaceBounces` accepts.
	//
	// A capture descends into every other pane it can see, so the captures go as
	// `panes × (panes - 1) ^ (depth - 1)` before the per-level visibility test
	// takes them back down, and a scene that asked for eight would ask the device
	// for something it cannot finish inside a frame. Three, because what you see
	// at the third bounce is a few pixels of a few pixels.
	//
	// @since v0.15
	inline constexpr uint32_t MAX_SURFACE_DEPTH = 3;

	// How many surface slots a renderer builds or resizes in one frame.
	//
	// SDL's Vulkan backend submits a command buffer for every texture it
	// creates, and a slot is two textures. Those buffers queue behind the
	// frames already on the GPU, so sizing every slot of a mirror-heavy view
	// at once (a docked panel shrinking the viewport) puts hundreds of them in
	// flight and exhausts the driver's host memory. The slots past this count
	// wait for later frames and keep their last picture until then. See
	// `FrameResult::SurfaceAllocations`.
	inline constexpr uint32_t MAX_SURFACE_ALLOCATIONS_PER_FRAME = 16;

}
