#pragma once

// The engine's own interface drawn over a game's, as one frame hook.
//
// The screen layer is the game's and then the engine's. Everything in the world, and every
// question a picking snapshot asks, is the game's alone: a menu over it changes neither what
// its signs look like nor what a press in its world would hit.
//
// Make one for a frame while the engine's interface is open, and give the renderer the
// game's hook itself at any other time. `Signature` of what lies on top has to be part of the
// host's own interface signature, or an unchanged frame keeps the picture from before.
//
// @tier L12 · client

#include <engine/render/interface/FrameOverlayHook.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>

namespace engine::render {

	// @since v0.29
	class StackedInterface final : public FrameOverlayHook {
	  public:
		// @param game What the world shows, or null when it shows no interface.
		// @param top  What is drawn over it. Borrowed, as `game` is.
		StackedInterface(FrameOverlayHook *game, FrameOverlayHook &top) : Game(game), Top(top) {}

		bool Prepare(void *commandBuffer) override;
		void CompleteFrame(bool submitted) override;
		void Record(void *commandBuffer, void *pass) override;
		bool DrawScreenInto(uint32_t format) override;

		// Of the game's interface.
		//@{
		OverlayRecordStatus LayerAvailability(OverlayLayer layer) const override;
		OverlayLayerContent LayerContent(OverlayLayer layer) const override;
		OverlayRecordStatus PreparationStatus() const override;
		bool PreparedEmpty() const override;
		OverlayRecordStatus RecordChecked(void *commandBuffer, void *pass) override;
		bool SupportsWorldLayers() const override;
		bool HasWorldOverlay() const override;
		size_t WorldBatchCount() const override;
		uint32_t RecordWorldBatch(const WorldInterfaceCapture &capture, size_t batch) override;
		uint32_t RecordWorld(
			const WorldInterfaceCapture &capture, bool alwaysOnTop, WorldColourTarget target
		) override;
		OverlayRecordStatus RecordWorldChecked(
			const WorldInterfaceCapture &capture, bool alwaysOnTop, WorldColourTarget target, uint32_t &draws
		) override;
		bool AffectsScene() const override;
		std::optional<uint64_t> WorldContent(const InterfaceSight *sight) override;
		uint64_t CameraPictures(const InterfaceSight *sight) override;
		//@}

	  private:
		FrameOverlayHook *Game = nullptr;
		FrameOverlayHook &Top;
		bool GameReady = false;
		bool TopReady = false;
	};
}
