#include <engine/render/interface/StackedInterface.hpp>

namespace engine::render {

	bool StackedInterface::Prepare(void *commandBuffer) {
		GameReady = Game != nullptr && Game->Prepare(commandBuffer);
		TopReady = Top.Prepare(commandBuffer);
		return GameReady || TopReady;
	}

	void StackedInterface::CompleteFrame(bool submitted) {
		if (Game != nullptr) Game->CompleteFrame(submitted);
		Top.CompleteFrame(submitted);
	}

	void StackedInterface::Record(void *commandBuffer, void *pass) {
		(void)RecordChecked(commandBuffer, pass);
	}

	OverlayRecordStatus StackedInterface::RecordChecked(void *commandBuffer, void *pass) {
		OverlayRecordStatus status = OverlayRecordStatus::Complete;
		if (GameReady)
			status = Game->RecordChecked(commandBuffer, pass);
		else if (Game != nullptr && !Game->PreparedEmpty())
			status = OverlayRecordStatus::Failed;
		if (TopReady) Top.Record(commandBuffer, pass);
		return status;
	}

	bool StackedInterface::DrawScreenInto(uint32_t format) {
		// Both are told, because each keeps the format it draws in next.
		const bool game = Game == nullptr || Game->DrawScreenInto(format);
		return Top.DrawScreenInto(format) && game;
	}

	OverlayRecordStatus StackedInterface::LayerAvailability(OverlayLayer layer) const {
		return Game != nullptr ? Game->LayerAvailability(layer) : OverlayRecordStatus::Failed;
	}

	OverlayLayerContent StackedInterface::LayerContent(OverlayLayer layer) const {
		return Game != nullptr ? Game->LayerContent(layer) : OverlayLayerContent::Empty;
	}

	OverlayRecordStatus StackedInterface::PreparationStatus() const {
		return Game != nullptr ? Game->PreparationStatus() : OverlayRecordStatus::Complete;
	}

	bool StackedInterface::PreparedEmpty() const {
		return !GameReady && !TopReady && (Game == nullptr || Game->PreparedEmpty()) && Top.PreparedEmpty();
	}

	bool StackedInterface::SupportsWorldLayers() const {
		return Game == nullptr || Game->SupportsWorldLayers();
	}

	bool StackedInterface::HasWorldOverlay() const {
		return Game != nullptr && Game->HasWorldOverlay();
	}

	size_t StackedInterface::WorldBatchCount() const {
		return GameReady ? Game->WorldBatchCount() : 0;
	}

	uint32_t StackedInterface::RecordWorldBatch(const WorldInterfaceCapture &capture, size_t batch) {
		return GameReady ? Game->RecordWorldBatch(capture, batch) : 0;
	}

	uint32_t StackedInterface::RecordWorld(
		const WorldInterfaceCapture &capture, bool alwaysOnTop, WorldColourTarget target
	) {
		return GameReady ? Game->RecordWorld(capture, alwaysOnTop, target) : 0;
	}

	OverlayRecordStatus StackedInterface::RecordWorldChecked(
		const WorldInterfaceCapture &capture, bool alwaysOnTop, WorldColourTarget target, uint32_t &draws
	) {
		if (GameReady) return Game->RecordWorldChecked(capture, alwaysOnTop, target, draws);
		draws = 0;
		return Game == nullptr || Game->PreparedEmpty() ? OverlayRecordStatus::Complete
														: OverlayRecordStatus::Failed;
	}

	bool StackedInterface::AffectsScene() const {
		return Game != nullptr && Game->AffectsScene();
	}

	// Asked of the game's hook whether or not it was prepared, as the renderer asks it alone.
	std::optional<uint64_t> StackedInterface::WorldContent(const InterfaceSight *sight) {
		return Game != nullptr ? Game->WorldContent(sight) : 0;
	}

	uint64_t StackedInterface::CameraPictures(const InterfaceSight *sight) {
		return Game != nullptr ? Game->CameraPictures(sight) : 0;
	}
}
