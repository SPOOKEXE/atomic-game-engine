#pragma once

// What the Pipeline Profile panel measures: one viewport on screen, and the frame
// that viewport is really drawn with.
//
// During Play the viewport shows a client's world and draws it with the frame of
// the world behind it, which a `Lighting` property or a device
// that refuses a profile may change. So the panel starts from what was installed
// for the drawn viewport, never from the edited world's own setting. It has a
// workspace of its own, because the Render Pipeline editor's holds unsaved edits.
//
// @tier L13 · client

#include "RenderPipelineFrames.hpp"
#include "RenderPipelineWorkspace.hpp"

#include <engine/render/presentation/WorldFrame.hpp>
#include <engine/world/Universe.hpp>

#include <cstdint>
#include <optional>
#include <span>

namespace studio {

	// One viewport panel, as the choice of what to measure sees it.
	struct ProfiledViewport {
		// Whether its picture is on screen. A closed panel and a hidden tab are not.
		bool Drawn = false;
		bool Focused = false;
		// Whether it shows a Play client's world.
		bool Client = false;
	};

	// The focused viewport when it is on screen, then a client's, then any other.
	std::optional<size_t> ChooseProfiledViewport(std::span<const ProfiledViewport> viewports);

	// What is measured now.
	struct PipelineProfileTarget {
		RenderPipelineFrames::PanelView View;
		// The world shown, which is the client's own during Play.
		engine::world::WorldId World;
		// The key its frames are drawn under, invalid before the first one.
		engine::core::Name Installed;
		uint32_t Width = 0;
		uint32_t Height = 0;

		bool operator==(const PipelineProfileTarget &) const = default;
	};

	class PipelineProfileSource {
	  public:
		PipelineProfileSource(engine::render::Renderer &renderer, RenderPipelineRecording &recording)
			: Frames(renderer, recording), Renderer(renderer) {}

		// Points at a viewport and opens the frame it is drawn with. Cheap when
		// nothing changed, so the panel calls it every time it draws.
		//
		// @param asked What `WorldFrameOf` said for the world behind the viewport.
		void
		Aim(const PipelineProfileTarget &target,
			const engine::render::WorldFrame &asked,
			const engine::graph::PipelineSet &profiles);

		// Every pass and resource of that frame, with the times measured so far.
		// Empty while `Pipelines.Trace()` is null.
		engine::graph::PipelineProfile Profile() const;

		const PipelineProfileTarget &Target() const {
			return Aimed;
		}
		// The frame's own name, without the world it was installed for.
		engine::core::Name Document() const {
			return Pipelines.Shown();
		}

		// How much the panel makes the renderer time: nothing while it is hidden.
		engine::render::ProfilingTier Wanted() const {
			return Visible ? Timing : engine::render::ProfilingTier::Off;
		}

		// Whether to draw the viewport again although nothing in it changed. True for
		// a limited number of calls after `Aim` moved or timing was switched, and only
		// until something is measured: a still scene is otherwise never timed.
		bool WantsFrame(bool measured);
		void AskForFrames() {
			FramesLeft = FRAMES_ASKED;
		}

		RenderPipelineFrames Frames;
		RenderPipelineWorkspace Pipelines;
		// The person's choice, kept while the panel is closed.
		engine::render::ProfilingTier Timing = engine::render::ProfilingTier::Full;
		// Whether the panel drew in the last interface pass.
		bool Visible = false;

	  private:
		// Enough for every viewport to get its turn, a sampled frame to come round
		// and its device times to be read back.
		static constexpr uint32_t FRAMES_ASKED = 60;

		engine::render::Renderer &Renderer;
		PipelineProfileTarget Aimed;
		uint32_t FramesLeft = 0;
		// What a frame of options, traced or upscaled, was made from, and the set it was
		// opened from. Its document is in no profile set, so it goes into a copy of one.
		// arch-waiver ecs-copy: what the copy of the set was made from, to see it change.
		std::optional<engine::render::WorldFrame> Options;
		uint64_t OptionsRevision = 0;
	};
}
