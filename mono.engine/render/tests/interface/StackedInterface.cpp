#include <engine/render/interface/StackedInterface.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.stackedinterface")
TEST_DEPENDS("engine.render.worldview")
TEST_TIER("fast")

using namespace engine::render;

TEST_CASE("an interface over a game's adds to the screen and to nothing else", "[render][interface]") {
	static std::vector<std::string> order;
	struct Hook : FrameOverlayHook {
		std::string Name;
		bool Ready = true;
		OverlayRecordStatus Recorded = OverlayRecordStatus::Complete;
		uint32_t Format = 0;
		int Completed = 0;
		explicit Hook(std::string name) : Name(std::move(name)) {}
		bool Prepare(void *) override {
			order.push_back("prepare " + Name);
			return Ready;
		}
		void CompleteFrame(bool submitted) override {
			Completed += submitted ? 1 : -1;
		}
		void Record(void *, void *) override {
			order.push_back("screen " + Name);
		}
		OverlayRecordStatus RecordChecked(void *commands, void *pass) override {
			Record(commands, pass);
			return Recorded;
		}
		bool DrawScreenInto(uint32_t format) override {
			Format = format;
			return true;
		}
		bool PreparedEmpty() const override {
			return !Ready;
		}
		OverlayRecordStatus PreparationStatus() const override {
			return OverlayRecordStatus::Complete;
		}
		OverlayRecordStatus LayerAvailability(OverlayLayer) const override {
			return OverlayRecordStatus::Complete;
		}
		OverlayLayerContent LayerContent(OverlayLayer) const override {
			return OverlayLayerContent::Present;
		}
		bool AffectsScene() const override {
			return true;
		}
		bool HasWorldOverlay() const override {
			return true;
		}
		size_t WorldBatchCount() const override {
			return 3;
		}
		uint32_t RecordWorldBatch(const WorldInterfaceCapture &, size_t) override {
			order.push_back("batch " + Name);
			return 2;
		}
		uint32_t RecordWorld(const WorldInterfaceCapture &, bool, WorldColourTarget) override {
			order.push_back("world " + Name);
			return 7;
		}
		std::optional<uint64_t> WorldContent(const InterfaceSight *) override {
			return Name == "game" ? 11 : 99;
		}
		uint64_t CameraPictures(const InterfaceSight *) override {
			return Name == "game" ? 12 : 98;
		}
	};
	order.clear();
	Hook game("game"), menu("menu");
	const WorldInterfaceCapture capture;

	StackedInterface both(&game, menu);
	REQUIRE(both.Prepare(nullptr));
	CHECK(both.WorldBatchCount() == 3);
	CHECK(both.RecordWorldBatch(capture, 1) == 2);
	CHECK(both.RecordWorld(capture, true, WorldColourTarget::Display) == 7);
	CHECK(both.RecordChecked(nullptr, nullptr) == OverlayRecordStatus::Complete);
	CHECK(
		order == std::vector<std::string>{
					 "prepare game", "prepare menu", "batch game", "world game", "screen game", "screen menu"
				 }
	);
	CHECK(both.WorldContent(nullptr) == 11);
	CHECK(both.CameraPictures(nullptr) == 12);
	CHECK(both.AffectsScene());
	CHECK(both.HasWorldOverlay());
	CHECK(both.LayerContent(OverlayLayer::Spatial) == OverlayLayerContent::Present);
	CHECK(both.DrawScreenInto(44));
	CHECK(game.Format == 44);
	CHECK(menu.Format == 44);
	both.CompleteFrame(true);
	CHECK(game.Completed == 1);
	CHECK(menu.Completed == 1);

	// What a snapshot is told about the game's own record is not hidden by the menu.
	game.Recorded = OverlayRecordStatus::Failed;
	CHECK(both.RecordChecked(nullptr, nullptr) == OverlayRecordStatus::Failed);
	// A game that shows nothing still has a menu over it.
	game.Ready = false;
	order.clear();
	REQUIRE(both.Prepare(nullptr));
	CHECK_FALSE(both.PreparedEmpty());
	CHECK(both.WorldBatchCount() == 0);
	both.Record(nullptr, nullptr);
	CHECK(order == std::vector<std::string>{"prepare game", "prepare menu", "screen menu"});
	menu.Ready = false;
	CHECK_FALSE(both.Prepare(nullptr));
	CHECK(both.PreparedEmpty());

	// A world with no interface answers as one hook over nothing does.
	menu.Ready = true;
	StackedInterface alone(nullptr, menu);
	WorldViewInterface empty(nullptr, nullptr);
	REQUIRE(alone.Prepare(nullptr));
	(void)empty.Prepare(nullptr);
	for (const OverlayLayer layer : {OverlayLayer::Screen, OverlayLayer::Spatial}) {
		CHECK(alone.LayerAvailability(layer) == empty.LayerAvailability(layer));
		CHECK(alone.LayerContent(layer) == empty.LayerContent(layer));
	}
	CHECK(alone.PreparationStatus() == empty.PreparationStatus());
	CHECK(alone.AffectsScene() == empty.AffectsScene());
	CHECK(alone.SupportsWorldLayers() == empty.SupportsWorldLayers());
	CHECK(alone.HasWorldOverlay() == empty.HasWorldOverlay());
	CHECK(alone.WorldBatchCount() == 0);
	CHECK(alone.RecordWorld(capture, true, WorldColourTarget::Display) == 0);
	uint32_t draws = 1;
	CHECK(
		alone.RecordWorldChecked(capture, false, WorldColourTarget::Display, draws) ==
		OverlayRecordStatus::Complete
	);
	CHECK(draws == 0);
}
