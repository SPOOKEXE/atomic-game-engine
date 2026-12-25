#pragma once

// arch-waiver public-header: forward studio API. Editor views use this complete
// presentation contract.

// How far between two ticks the editor draws a world.
//
// **One line of arithmetic, in a header, because the version of it that lived
// inside `Editor::PresentWorld` was wrong for the editor's most ordinary
// state.** `Editor` needs a window, a device and a universe to construct, so
// nothing in it is reachable from a test - and a decision a test cannot reach
// is a decision that gets to be wrong for a release. `studio/Projection.hpp`
// makes the same argument about the viewport's arithmetic and for the same
// reason.
//
// ## What went wrong
//
// A world's `PreviousTransform` is written by `capture-previous`, a
// `PreSimulation` system. `World::Present` runs `PreRender` alone, so a world
// that is not being ticked never updates it - and the draw list interpolates
// *from* it. Present such a world at alpha zero and every part is drawn at
// whatever frame it was created with, which for a part the editor made is the
// identity: the origin.
//
// The editor knew this and asked the wrong question. It presented at alpha one
// when `Universe::StateOf` was not `Active` - but `Editor::SyncWorldStates`
// deliberately leaves *every* world `Active` when nothing is running, so that
// an author returning to Edit does not find their scenes marked stopped. Plain
// Edit mode is therefore: every world `Active`, `Editor::Simulate` returning
// before `Universe::Tick`, and an accumulator that never advances - alpha
// zero, and every part drawn at the origin while its selection outline, which
// reads `Transform` directly, followed the mouse.
//
// Two halves of the frame disagreeing about where something is reads as a
// renderer fault. It is not one, and this is the arithmetic that decides it.
//
// @tier L13 · client

#include <engine/core/FixedTimestep.hpp>
#include <engine/core/Name.hpp>
#include <engine/game/WaterSpray.hpp>
#include <engine/render/FrameResult.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/world/Enums.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <studio/StatusBar.hpp>
#include <vector>

namespace studio {
	// Whether one authored emitter belongs in an editor viewport.
	//
	// Studio previews only enabled emitters placed on a PVInstance, either
	// directly or through an Attachment below one, and the spray of water, which has
	// no place in the tree. This is presentation policy:
	// runtime worlds retain the engine's normal emitter semantics.
	bool ParticleEmitterVisibleInStudio(
		const engine::ecs::Store &store,
		engine::ecs::Entity emitter,
		const engine::effects::ParticleEmitter &settings
	);

	// Builds the filtered particle selection and its ECS-backed revision key.
	//
	// A running world drops `Enabled` from the filter: its particle system keeps
	// a disabled emitter's block while the particles fade, as a client shows
	// them, and releasing the block moves the layout itself. The Edit preview
	// hides a disabled emitter at once, so its revision also follows emitter
	// edits.
	engine::render::ParticleBatchSelection
	StudioParticleSelection(engine::ecs::Store &store, bool worldRunning = false);

	// Collects the particle snapshot shown by Studio, or clears the retained
	// snapshot when the global particle view is hidden.
	size_t CollectStudioParticleBatches(
		engine::ecs::Store &store,
		engine::render::ParticleFrame &frame,
		bool renderingEnabled,
		bool worldRunning = false
	);

	// Advances the existing resident particle system for an authored Edit-mode
	// world. Running worlds already advance through their scheduler, and a global
	// visibility disable owes neither simulation nor renderer submission.
	//
	// @param view Whose spray of falls it throws, or null for none.
	bool AdvanceStudioParticlePreview(
		engine::ecs::Store &store,
		float delta,
		bool worldRunning,
		bool renderingEnabled,
		const engine::game::SprayView *view = nullptr
	);

	// Carries the most recent submitted scene triangle tally across retained
	// redraws. A cached redraw records no geometry, so its zero is work done
	// this frame rather than the visible scene's current triangle count.
	inline uint64_t
	UpdateSceneTriangleCount(uint64_t current, const engine::render::FrameResult &redraw, bool sceneRedrawn) {
		return sceneRedrawn && redraw.Submitted ? redraw.Triangles : current;
	}

	// The presentation ceilings configured by Studio.
	struct PresentationRates {
		// Interface and renderer ceilings for active and inactive states.
		//@{
		float InterfaceActive = 0.0f;
		float InterfaceIdle = 0.0f;
		float RendererFocused = 0.0f;
		float RendererUnfocused = 0.0f;
		//@}

		// Whether all four ceilings are bypassed.
		bool Uncapped = false;
	};

	// Resolves the one ceiling applied to the joined simulation and rendering
	// loop. A running world is visually active even when nobody is touching the
	// editor, so input-idle pacing applies only while editing a stopped scene.
	float
	PresentationCeiling(const PresentationRates &rates, bool focused, bool worldRunning, bool inputIdle);

	// How Studio's loop presents, apart from the four rates.
	struct DisplayPacing {
		// A headless run has no swapchain and presents every update.
		bool Headless = false;
		// The display paces frames itself.
		bool VerticalSync = false;
		// Decoupled Display: frames go out at `DisplayRate` when an image is free.
		bool Decoupled = false;
		// Single-frame buffer: a decoupled loop renders every iteration.
		bool LatestFrame = false;
		// Frames a second a decoupled loop presents at.
		float DisplayRate = 60.0f;
	};

	// The rate the loop schedules images at, from `PresentationCeiling` and the
	// display mode. Zero means every update. A decoupled loop presents at the
	// display rate, lowered by the ceiling, so an idle editor does not keep
	// drawing at the monitor's rate; the single-frame buffer drops the display
	// rate and keeps the ceiling. Vertical sync and headless runs leave pacing to
	// the display and to the caller.
	float ScheduledPresentationRate(const DisplayPacing &pacing, float ceiling);

	// What Studio's loop has scheduled next, for `LoopWaitMilliseconds`.
	struct LoopDeadlines {
		// Until the next image is due: zero or less when one is due now.
		std::chrono::nanoseconds UntilImage{};
		// Until the universe next owes a tick: empty while no world ticks.
		std::optional<std::chrono::nanoseconds> UntilTick;
		// How long the loop takes to build and present an image. Zero when
		// images are not paced by a rate and nothing should wait for a tick.
		std::chrono::nanoseconds ImageCost{};
	};

	// Whether an image due now waits for a tick due before the image would be
	// finished. Presenting first would hold the tick up by the rest of the
	// image, a few milliseconds that land on some ticks and not others;
	// waiting costs the image less than its own build time and shows the tick.
	bool ImageWaitsForTick(const LoopDeadlines &deadlines);

	// How many milliseconds Studio's loop waits for input before its next
	// scheduled work: the next image or the next tick, whichever is sooner,
	// or the tick when `ImageWaitsForTick`, and never more than `maximum`,
	// which keeps the control socket and plugins served. Each deadline rounds
	// up to SDL's whole-millisecond wait, so a tick runs up to a millisecond
	// late and never early, and the loop does not spin toward a deadline under
	// a millisecond away. Zero means work is due now.
	int32_t LoopWaitMilliseconds(const LoopDeadlines &deadlines, int32_t maximum);

	// Which alpha to present a world at.
	//
	// **Both arguments are needed and neither implies the other.** A world's
	// state says whether the driver *would* advance it; `advancing` says
	// whether the driver is being run at all. A suspended world in a ticking
	// universe and an active world in a host that has stopped ticking are both
	// standing still, and both have to be drawn at one.
	//
	// @param advancing   Whether the caller is ticking the universe this frame.
	//                    `Editor::Simulate` returns early in two cases - nothing
	//                    is running, and everything running is paused - and both
	//                    are this being `false`.
	// @param state       What the universe says about this world.
	// @param accumulator Where the world's clock is between two ticks, from
	//                    `Universe::AlphaOf`. Used only when the world is really
	//                    being advanced; it is stale otherwise, which is the
	//                    whole bug.
	// @return `accumulator` for a world that is being ticked, and `1.0f` - draw
	//         the current transform, there is nothing to interpolate towards -
	//         for one that is not.
	// @since v0.11
	float PresentationAlpha(bool advancing, engine::world::WorldState state, float accumulator);

	// Builds one world selector row.
	//
	// `active` means the world is being advanced now. It is deliberately not
	// the editor's selected world and not merely `WorldState::Active`, since edit
	// worlds retain that state while no run exists.
	std::string WorldSelectorLabel(std::string_view name, bool active);

	// Appends a replica's client-local rows to the authority scene Studio has
	// already copied for a hosted client viewport.
	//
	// Authority rows define shared visual state. Rows in the authoritative ECS
	// identity range are interpolation copies and are omitted; predicted rows
	// are client-local and are appended under the replica's world name so their
	// entity ids cannot collide with the authority's resident slots.
	//
	// The ECS identity range makes this a linear scan with no entity hash table:
	// every authoritative or anonymous row is already represented by the
	// authority scene and only predicted identities belong to the client.
	//
	// @since v0.19
	void AppendReplicaVisualInstances(
		engine::core::Name replicaWorld,
		std::span<const engine::scene::DrawInstance> replica,
		std::vector<engine::scene::DrawInstance> &authority,
		std::span<const engine::core::CFrame> replicaJoints = {},
		std::vector<engine::core::CFrame> *authorityJoints = nullptr
	);
}
