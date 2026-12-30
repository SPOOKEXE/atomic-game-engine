// The Updates panel: which frame it shows, how the bars and lines are laid out from
// it, and what a click on each of them does.

#include "PanelPicture.hpp"
#include "UpdatesPanel.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("studio.updates")
TEST_DEPENDS("engine.core.deltaprofile")

using Catch::Approx;
using engine::core::DeltaProfile;
using engine::core::DeltaVerdict;
using engine::core::FrameStatistic;
using studio::FlameBar;
using studio::UpdatesMeasure;
using studio::UpdatesModel;
using studio::UpdatesOrder;

namespace {
	// Counting on for one test, from nothing, and off after it.
	struct CountedUpdates {
		CountedUpdates() {
			DeltaProfile::SetEnabled(true);
			DeltaProfile::Reset();
		}
		~CountedUpdates() {
			DeltaProfile::SetEnabled(false);
		}
	};

	// One frame of a small program. Per frame: the terrain scans, the sky runs without
	// saying what was new, the writes are busy, and the sound answers a change.
	void CloseFrame(uint64_t moved = 3, bool sound = false) {
		DeltaProfile::Record("render", "terrain.chunks", 1000, moved);
		DeltaProfile::Record("render", "terrain.upload", moved, moved);
		DeltaProfile::Record("render", "sky");
		DeltaProfile::Record("ecs", "written.Transform", 200, 180);
		DeltaProfile::Record("ecs", "written.Transform", 100, 60);
		if (sound) DeltaProfile::Record("audio", "bank.load", 5, 5);
		DeltaProfile::EndFrame();
	}

	const FlameBar *BarOf(const UpdatesModel &model, std::string_view path) {
		for (const FlameBar &bar : model.Bars())
			if (bar.Node != UpdatesModel::WHOLE_FRAME && model.Nodes()[bar.Node].Path == path) return &bar;
		return nullptr;
	}

	std::vector<std::string> LinesOf(const UpdatesModel &model) {
		std::vector<std::string> paths;
		for (const uint32_t node : model.Lines())
			paths.push_back(model.Nodes()[node].Path);
		return paths;
	}

	bool HasLine(const UpdatesModel &model, std::string_view path) {
		const std::vector<std::string> lines = LinesOf(model);
		return std::find(lines.begin(), lines.end(), path) != lines.end();
	}
}

TEST_CASE("the updates chart is as wide as what it stands for", "[studio][updates]") {
	CountedUpdates counted;
	UpdatesModel model;
	CHECK(model.Refresh());
	CHECK(model.Bars().empty());

	for (int frame = 0; frame < 40; frame++)
		CloseFrame();
	CHECK(model.Refresh());
	// The same frame and the same choices are not worked out again.
	CHECK_FALSE(model.Refresh());
	CHECK_FALSE(model.Rebuild());

	// Calls: five in the frame, three of them below `render`.
	CHECK(model.ShownTotal().Hits == 5);
	REQUIRE_FALSE(model.Bars().empty());
	CHECK(model.Bars().front().Node == UpdatesModel::WHOLE_FRAME);
	CHECK(model.Bars().front().Width == 1.0f);
	REQUIRE(BarOf(model, "render") != nullptr);
	CHECK(BarOf(model, "render")->Width == Approx(0.6f));
	CHECK(BarOf(model, "ecs")->Width == Approx(0.4f));
	CHECK(BarOf(model, "render.terrain")->Width == Approx(0.4f));
	// Below its parent, one row down, and beside the sibling before it.
	CHECK(BarOf(model, "render.terrain")->Depth == BarOf(model, "render")->Depth + 1);
	CHECK(
		BarOf(model, "render.terrain")->Left ==
		Approx(BarOf(model, "render.sky")->Left + BarOf(model, "render.sky")->Width)
	);

	// No level is wider than the one above, in any measure.
	for (const UpdatesMeasure measure :
		 {UpdatesMeasure::Calls, UpdatesMeasure::Rows, UpdatesMeasure::Wasted}) {
		model.Choices.Measure = measure;
		model.Rebuild();
		for (const FlameBar &parent : model.Bars()) {
			if (parent.Node == UpdatesModel::WHOLE_FRAME) continue;
			float below = 0.0f;
			for (const FlameBar &child : model.Bars())
				if (child.Node != UpdatesModel::WHOLE_FRAME &&
					model.Nodes()[child.Node].Parent == parent.Node) {
					below += child.Width;
					CHECK(child.Left >= Approx(parent.Left));
				}
			CHECK(below <= Approx(parent.Width));
		}
	}
	// Wasted: 997 rows of the terrain and 60 of the writes. What found all it looked
	// at new has no bar.
	CHECK(BarOf(model, "render.terrain.chunks")->Width == Approx(997.0 / 1057.0));
	CHECK(BarOf(model, "ecs.written.Transform")->Width == Approx(60.0 / 1057.0));
	CHECK(BarOf(model, "render.terrain.upload") == nullptr);
	CHECK(studio::MeasureUpdates({1, 4, 9}, UpdatesMeasure::Wasted) == 0);

	// A place with others below it keeps its own part, left over at the right.
	DeltaProfile::Record("render", "terrain", 1000, 0);
	CloseFrame();
	model.Choices.Measure = UpdatesMeasure::Rows;
	CHECK(model.Refresh());
	const float own = BarOf(model, "render.terrain")->Width - BarOf(model, "render.terrain.chunks")->Width;
	CHECK(own == Approx(1003.0 / 2303.0).margin(0.001));
	CHECK(model.FiguresOf(model.Find("render.terrain"), true).Count.Visited == 1000);
	CHECK(model.FiguresOf(model.Find("render.terrain"), false).Count.Visited == 2003);
}

TEST_CASE("the updates chart fills itself with the place chosen", "[studio][updates]") {
	CountedUpdates counted;
	for (int frame = 0; frame < 40; frame++)
		CloseFrame(3, frame == 0);
	UpdatesModel model;
	model.Choices.Zoom = "render.terrain";
	model.Refresh();
	REQUIRE(model.Bars().size() == 5);
	CHECK(model.Nodes()[model.Bars()[1].Node].Path == "render");
	CHECK(model.Bars()[1].Width == 1.0f);
	CHECK(model.Nodes()[model.Bars()[2].Node].Path == "render.terrain");
	CHECK(model.Bars()[2].Depth == 2);
	CHECK(model.Bars()[2].Width == 1.0f);
	CHECK(BarOf(model, "render.terrain.chunks")->Width == Approx(0.5f));
	CHECK(BarOf(model, "ecs") == nullptr);

	model.ZoomOut();
	CHECK(model.Choices.Zoom == "render");
	model.ZoomOut();
	model.ZoomOut();
	CHECK(model.Choices.Zoom.empty());
	CHECK(model.Rebuild());
	CHECK(BarOf(model, "ecs") != nullptr);

	// What did not run in the frame shown stays chosen, with nothing below it.
	model.Choices.Zoom = "audio.bank";
	model.Rebuild();
	CHECK(BarOf(model, "audio.bank") != nullptr);
	CHECK(BarOf(model, "audio.bank.load") == nullptr);
	CHECK(BarOf(model, "ecs") == nullptr);
	// A place that is not there leaves the whole frame.
	model.Choices.Zoom = "nowhere";
	model.Rebuild();
	CHECK(BarOf(model, "ecs") != nullptr);

	CHECK(UpdatesModel::HoldsPath("render", "render.sky"));
	CHECK_FALSE(UpdatesModel::HoldsPath("render", "renderer.sky"));
	CHECK(UpdatesModel::HoldsPath("", "render"));
}

TEST_CASE("a held frame of the updates panel stays that frame", "[studio][updates]") {
	CountedUpdates counted;
	UpdatesModel model;
	// More frames than are kept, each with a number of its own.
	for (uint64_t frame = 1; frame <= 300; frame++)
		CloseFrame(frame % 100);
	model.Refresh();
	const size_t kept = model.Sample().Frames.size();
	REQUIRE(kept == DeltaProfile::HISTORY);
	const auto moved = [&model] {
		return model.FiguresOf(model.Find("render.terrain.upload"), true).Count.Visited;
	};
	CHECK(moved() == 0);

	// Five frames back is number 295. Two more close before the click arrives.
	CloseFrame(1);
	CloseFrame(2);
	model.Hold(kept - 1 - 5);
	CHECK(model.IsPaused());
	CHECK(model.Refresh());
	CHECK(moved() == 95);
	CHECK(model.HeldFrame() == kept - 1 - 7);

	// The profiler's own history runs out from under it.
	for (int frame = 0; frame < 400; frame++)
		CloseFrame(42);
	CHECK_FALSE(model.Refresh());
	CHECK(moved() == 95);
	// Any other kept frame can still be looked at, and the statistics as well.
	model.Hold(0);
	CHECK(model.Refresh());
	CHECK(moved() == (302 - kept + 1) % 100);
	CHECK(model.HeldFrame() == 0);
	model.SetStatistic(FrameStatistic::Maximum);
	CHECK(model.HeldFrame() == UpdatesModel::NEWEST);
	CHECK(model.Refresh());
	CHECK(moved() == 99);

	model.GoLive();
	CHECK_FALSE(model.IsPaused());
	CHECK(model.Refresh());
	CHECK(moved() == 42);

	model.Pause();
	model.Reset();
	CloseFrame(7);
	model.Refresh();
	CHECK(model.Sample().ClosedFrames == 1);
	CHECK(moved() == 7);
	// A click on a strip that has emptied does nothing.
	model.Hold(5);
	CHECK_FALSE(model.IsPaused());
}

TEST_CASE("the updates table folds, filters and sorts", "[studio][updates]") {
	CountedUpdates counted;
	for (int frame = 0; frame < 40; frame++)
		CloseFrame(3, frame == 39);
	UpdatesModel model;
	model.Refresh();
	CHECK(
		LinesOf(model) == std::vector<std::string>{
							  "audio",
							  "audio.bank",
							  "audio.bank.load",
							  "ecs",
							  "ecs.written",
							  "ecs.written.Transform",
							  "render",
							  "render.sky",
							  "render.terrain",
							  "render.terrain.chunks",
							  "render.terrain.upload",
						  }
	);
	CHECK(model.Suspects() == 2);
	const uint32_t terrain = model.Find("render.terrain");
	CHECK(model.Nodes()[terrain].Suspects == 1);
	CHECK(model.FiguresOf(terrain, false).Streak == 40);
	CHECK(model.FiguresOf(terrain, true).Streak == 0);
	const auto chunks = model.FiguresOf(model.Find("render.terrain.chunks"), true);
	CHECK(chunks.Verdict == DeltaVerdict::Scan);
	CHECK(chunks.NewShare() == Approx(0.003f));
	CHECK(chunks.RanIn == 1.0f);
	const auto sky = model.FiguresOf(model.Find("render.sky"), true);
	CHECK_FALSE(sky.HasRows);
	CHECK(sky.NewShare() < 0.0f);
	CHECK(model.GroupOf(terrain) == "render");

	model.SetFolded(terrain, true);
	CHECK(model.Rebuild());
	CHECK(HasLine(model, "render.terrain"));
	CHECK_FALSE(HasLine(model, "render.terrain.chunks"));

	// A find is never hidden by a fold, and brings what is above it along.
	model.Choices.SuspectsOnly = true;
	model.Rebuild();
	CHECK(
		LinesOf(model) ==
		std::vector<std::string>{"render", "render.sky", "render.terrain", "render.terrain.chunks"}
	);
	CHECK_FALSE(model.CanFold());
	// The sums above a find are of what is kept. The frame's own stay whole.
	CHECK(model.FiguresOf(model.Find("render.terrain"), false).Count.Visited == 1000);
	CHECK(model.ShownTotal().Visited == 1308);
	CHECK(model.Suspects() == 2);
	model.Choices.SuspectsOnly = false;
	model.Choices.Filter = "WRITTEN";
	model.Rebuild();
	CHECK(LinesOf(model) == std::vector<std::string>{"ecs", "ecs.written", "ecs.written.Transform"});
	model.Choices.Filter.clear();
	model.Rebuild();
	CHECK_FALSE(HasLine(model, "render.terrain.chunks"));
	model.Reveal("render.terrain.chunks");
	CHECK(model.Rebuild());
	CHECK(HasLine(model, "render.terrain.chunks"));

	// By a figure there is no tree, and equals stay by name.
	model.Choices.Order = UpdatesOrder::Rows;
	model.Choices.Ascending = false;
	model.Rebuild();
	CHECK(
		LinesOf(model) == std::vector<std::string>{
							  "render.terrain.chunks",
							  "ecs.written.Transform",
							  "audio.bank.load",
							  "render.terrain.upload",
							  "render.sky",
						  }
	);
	model.Choices.Order = UpdatesOrder::RanIn;
	model.Choices.Ascending = true;
	model.Rebuild();
	CHECK(LinesOf(model).front() == "audio.bank.load");
	CHECK(LinesOf(model)[1] == "ecs.written.Transform");
	model.Choices.Order = UpdatesOrder::Verdict;
	model.Choices.Ascending = false;
	model.Rebuild();
	CHECK(LinesOf(model)[0] == "render.sky");
	CHECK(LinesOf(model)[1] == "render.terrain.chunks");
}

TEST_CASE("the updates panel counts while it is seen and no longer", "[studio][updates]") {
	DeltaProfile::SetEnabled(false);
	studio::UpdatesPanel panel;
	studio::CountUpdates(panel);
	CHECK_FALSE(DeltaProfile::IsEnabled());
	panel.Visible = true;
	studio::CountUpdates(panel);
	CHECK(DeltaProfile::IsEnabled());
	// A tool asks, and the panel is closed.
	studio::KeepCountingUpdates(panel);
	panel.Visible = false;
	studio::CountUpdates(panel);
	CHECK(DeltaProfile::IsEnabled());
	panel.WantedByControl = false;
	studio::CountUpdates(panel);
	CHECK_FALSE(DeltaProfile::IsEnabled());
	// The report of a frame graph has a section of the counts.
	panel.WantedByGraph = true;
	studio::CountUpdates(panel);
	CHECK(DeltaProfile::IsEnabled());
	panel.WantedByGraph = false;
	studio::CountUpdates(panel);
	CHECK_FALSE(DeltaProfile::IsEnabled());
	// What Studio did not switch on it leaves on, and closes its frames.
	DeltaProfile::SetEnabled(true);
	panel.Visible = true;
	studio::CountUpdates(panel);
	panel.Visible = false;
	studio::CountUpdates(panel);
	CHECK(DeltaProfile::IsEnabled());
	panel.Model.Refresh();
	CHECK(panel.Model.Sample().ClosedFrames == 2);
	DeltaProfile::SetEnabled(false);
}

TEST_CASE("clicks in the updates panel hold a frame and find a place", "[studio][updates]") {
	CountedUpdates counted;
	panelpicture::Context context({1200.0f, 460.0f});
	studio::UpdatesPanel panel;
	UpdatesModel &model = panel.Model;
	const auto draw = [&panel] {
		ImGui::Begin("updates", nullptr, ImGuiWindowFlags_NoDecoration);
		studio::DrawUpdatesPanel(panel);
		ImGui::End();
	};
	panelpicture::Frame(draw);
	for (int frame = 0; frame < 300; frame++)
		CloseFrame(static_cast<uint64_t>(frame % 60) * 4, frame % 50 == 0);
	model.Choices.Measure = UpdatesMeasure::Rows;
	for (int settle = 0; settle < 3; settle++)
		panelpicture::Frame(draw);
	panelpicture::SavePanelPicture("updates");

	ImGuiWindow *chart = nullptr;
	for (ImGuiWindow *window : GImGui->Windows)
		if (std::string_view(window->Name).find("##updates chart") != std::string_view::npos) chart = window;
	REQUIRE(chart != nullptr);
	const auto middleOf = [&](std::string_view path) {
		const FlameBar *bar = BarOf(model, path);
		REQUIRE(bar != nullptr);
		return ImVec2(
			chart->Pos.x + (bar->Left + bar->Width * 0.5f) * chart->Size.x,
			chart->Pos.y + (static_cast<float>(bar->Depth) + 0.5f) * chart->Size.y /
							   static_cast<float>(model.ChartRows())
		);
	};
	const ImVec2 chunks = middleOf("render.terrain.chunks");
	panelpicture::Frame(draw, chunks);
	panelpicture::Frame(draw, chunks);
	panelpicture::SavePanelPicture("updates-hint");

	// A click on a bar fills the chart with it and marks its line, unfolded.
	model.SetFolded(model.Find("render"), true);
	panelpicture::Click(draw, chunks);
	CHECK(model.Selected() == "render.terrain.chunks");
	CHECK(model.Choices.Zoom == "render.terrain.chunks");
	CHECK(HasLine(model, "render.terrain.chunks"));
	CHECK(BarOf(model, "ecs") == nullptr);
	// One on the whole frame goes back.
	panelpicture::Click(draw, {chart->Pos.x + 200.0f, chart->Pos.y + 4.0f});
	CHECK(model.Choices.Zoom.empty());

	// One on the strip above holds a frame.
	const float strip = chart->Pos.y - 20.0f;
	panelpicture::Click(draw, {600.0f, strip});
	REQUIRE(model.HeldFrame() < model.Sample().Frames.size());
	CHECK(model.IsPaused());
	const size_t held = model.HeldFrame();
	CloseFrame(4);
	panelpicture::Frame(draw);
	CHECK(model.HeldFrame() == held);
	panelpicture::SavePanelPicture("updates-held");

	model.Choices.SuspectsOnly = true;
	model.Choices.Measure = UpdatesMeasure::Calls;
	for (int settle = 0; settle < 2; settle++)
		panelpicture::Frame(draw);
	panelpicture::SavePanelPicture("updates-suspects");
}
