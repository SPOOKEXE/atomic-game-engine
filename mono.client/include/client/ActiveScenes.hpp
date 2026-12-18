#pragma once

// Collects every active product scene after one presentation barrier.
//
// A world owns its rows and simulation clock. The client needs copies of those
// rows after `PresentMany` has joined every `PreRender` walk, so rendering can
// submit all active cameras without reopening a world or retaining its store.
// arch-waiver public-header: forward API. Client owns the product collector,
// while its focused suite constructs one directly to verify packet lifetime.

#include <engine/ecs/Entity.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/world/Universe.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace client {
	class Compositor;

	// Identifies a camera binding across renders while rejecting a replaced store
	// or a new entity with the same authored path.
	std::string CameraTemporalId(
		const engine::core::Name &world, const engine::ecs::Store &store, engine::ecs::Entity camera
	);

	// One copied active-camera packet, ordered by its world's stable name and
	// then its process-local handle. `View` borrows the two owned packets below.
	struct ActiveScene {
		// Stable identifier for world.
		engine::world::WorldId World;
		// Stable identifier for name.
		engine::core::Name Name;
		// Stable identifier for pipeline.
		engine::core::Name Pipeline;
		// Entity associated with camera.
		engine::ecs::Entity Camera;
		// Coordinate frame associated with this record.
		std::unique_ptr<engine::render::WorldViewFrame> Frame;
		// Camera-layer frame owned by the active scene.
		std::unique_ptr<engine::render::WorldCameraFrame> CameraLayers;
		// Render view that borrows the scene frames.
		engine::render::View View;
		// Whether the collect copied the rows straight into the compositor's
		// channel and published them, so the caller must not publish again.
		// `Frame->Rows` then borrows that channel slot.
		bool Published = false;
	};

	// One product presentation request with the renderer key already selected
	// on the driver thread. The key is copied into the packet on its world lane.
	struct ActiveSceneDemand {
		// Presentation request copied from the world lane.
		engine::world::Presentation Request;
		// Stable identifier for pipeline.
		engine::core::Name Pipeline;
	};

	// Runs the product presentation walk once and copies every valid active view.
	class ActiveSceneCollector {
	  public:
		// Presents the requested worlds as one universe batch and copies each
		// active-camera packet on that world's presentation lane. Invalid, remote,
		// retired, and camera-less worlds are omitted.
		//
		// @param universe The worlds and their presentation lanes.
		// @param requests The product views to collect.
		// @param extent Pixel extent used by camera-dependent spatial layers.
		// @param frozen Collects the current tick's rows without PreRender. Only an immutable
		// data-factory capture uses this path after its snapshot barrier.
		// @param views When given, a world it tracks has its rows copied once,
		// straight into its channel, and published there (`ActiveScene::Published`).
		// @return The number of active camera packets collected.
		size_t Collect(
			engine::world::Universe &universe,
			std::span<const ActiveSceneDemand> requests,
			const engine::core::Vector2 &extent,
			bool frozen = false,
			Compositor *views = nullptr
		);

		// Copies the active-camera packet of one world that was presented on its
		// own, such as a joined replica. The caller has the store open, after its
		// PreRender walk. The packet stays out of `Scenes` and `Views`, because
		// its world is drawn by the displayed view and not as a batch entry.
		//
		// @param store The world's open store.
		// @param world The world's process-local handle.
		// @param name The world's stable name.
		// @param pipeline The renderer key selected for the world.
		// @param extent Pixel extent used by camera-dependent spatial layers.
		// @return The packet, valid until the next call, or null with no camera.
		const ActiveScene *CollectSeparate(
			engine::ecs::Store &store,
			engine::world::WorldId world,
			const engine::core::Name &name,
			const engine::core::Name &pipeline,
			const engine::core::Vector2 &extent
		);

		// Builds one camera batch and invokes its sink exactly once. Offscreen
		// targets remain owned by the collector until the next call. A headless
		// product display needs its own target because it has no swapchain.
		engine::render::FrameResult SubmitBatch(
			engine::world::WorldId displayedWorld,
			const engine::render::View &displayedView,
			std::span<const engine::render::View> captureViews,
			uint32_t width,
			uint32_t height,
			bool offscreenDisplayed,
			std::span<const engine::render::WorldContentOwner> foreignContentOwners,
			const std::function<bool(std::span<engine::render::View>)> &prepareCaptures,
			const std::function<engine::render::FrameResult(std::span<engine::render::View>)> &submit
		);
		// Forwards one displayed view without capture views or a capture-preparation callback.
		engine::render::FrameResult SubmitBatch(
			engine::world::WorldId displayedWorld,
			const engine::render::View &displayedView,
			uint32_t width,
			uint32_t height,
			bool offscreenDisplayed,
			std::span<const engine::render::WorldContentOwner> foreignContentOwners,
			const std::function<engine::render::FrameResult(std::span<engine::render::View>)> &submit
		) {
			return SubmitBatch(
				displayedWorld,
				displayedView,
				{},
				width,
				height,
				offscreenDisplayed,
				foreignContentOwners,
				{},
				submit
			);
		}

		// Adds one offscreen copy of the displayed view at `width` x `height`
		// to the next `SubmitBatch`, just before the displayed view. Used for
		// F2 screenshots: same camera, its own target size.
		void RequestScreenshotView(uint32_t width, uint32_t height) {
			ScreenshotTarget = engine::render::SceneTarget{width, height};
		}

		// The slot that screenshot view has in the batch `SubmitBatch` is
		// submitting, or 0 when it has none. Read it inside `submit`.
		size_t ScreenshotSlot() const {
			return ScreenshotViewSlot;
		}

		// The owned packets in deterministic product order.
		std::span<const ActiveScene> Scenes() const {
			return Collected;
		}

		// The contiguous renderer inputs. Valid until the next `Collect`.
		std::span<const engine::render::View> Views() const {
			return Submitted;
		}

	  private:
		std::vector<ActiveSceneDemand> Demands;
		std::vector<ActiveScene> Collected;
		ActiveScene Separate;
		std::vector<engine::render::View> Submitted;
		std::vector<engine::render::SceneTarget> BatchTargets;
		std::vector<engine::render::View> BatchViews;
		std::optional<engine::render::SceneTarget> ScreenshotTarget;
		size_t ScreenshotViewSlot = 0;
	};
}
