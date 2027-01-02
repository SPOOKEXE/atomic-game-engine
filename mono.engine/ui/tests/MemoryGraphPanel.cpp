#include <engine/testing/Suite.hpp>
#include <engine/ui/MemoryGraphPanel.hpp>
#include <engine/ui/Theme.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <imgui.h>
#include <iterator>
#include <set>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.ui.memorygraphpanel")
TEST_DEPENDS("engine.core.memorygraph")

using namespace engine;
using core::ProfileCategory;
using ui::FlameBar;
using ui::MemoryGraphModel;
using ui::MemoryOrder;

namespace {
	core::MemoryReading Reading(bool precise, uint64_t solver = 300) {
		const std::vector<core::MemoryRow> rows{
			{.Name = "world", .System = ProfileCategory::Physics, .Bytes = 100, .Count = 1},
			{.Name = "solver", .Parent = 0, .System = ProfileCategory::Physics, .Bytes = solver, .Count = 9},
			{.Name = "grid", .Parent = 0, .System = ProfileCategory::Physics, .Bytes = 100, .Count = 2},
			{.Name = "sounds", .System = ProfileCategory::Audio, .Bytes = 250, .Count = 4},
		};
		return core::BuildMemoryReading("client", 1000, rows, precise);
	}

	std::string Names(const MemoryGraphModel &model) {
		std::string text;
		for (const uint32_t node : model.Lines())
			text += model.Reading().Nodes[node].Name + ",";
		return text;
	}

	uint32_t NodeOf(const MemoryGraphModel &model, std::string_view name) {
		for (uint32_t node = 0; node < model.Reading().Nodes.size(); node++)
			if (model.Reading().Nodes[node].Name == name) return node;
		FAIL("no node called " << name);
		return 0;
	}

	const FlameBar *BarOf(const MemoryGraphModel &model, std::string_view name) {
		for (const FlameBar &bar : model.Bars())
			if (model.Reading().Nodes[bar.Node].Name == name) return &bar;
		return nullptr;
	}
}

TEST_CASE("a memory graph lays systems out, breaks them down and keeps its zoom", "[ui][memory]") {
	MemoryGraphModel model;
	CHECK(model.Bars().empty());
	model.ZoomOut();
	model.SetFilter("");

	// Systems only, though the reading knows more.
	model.Take(Reading(true));
	CHECK(Names(model) == "client,physics,audio,not counted,");
	const FlameBar *physics = BarOf(model, "physics");
	const FlameBar *audio = BarOf(model, "audio");
	REQUIRE(physics != nullptr);
	REQUIRE(audio != nullptr);
	CHECK(physics->Width == Catch::Approx(0.5f));
	CHECK(audio->Left == Catch::Approx(0.5f));
	CHECK(audio->Width == Catch::Approx(0.25f));
	CHECK(BarOf(model, "solver") == nullptr);

	model.SetPrecise(true);
	CHECK(Names(model) == "client,physics,world,solver,grid,audio,sounds,not counted,");
	// Every bar lies inside the one it stands under.
	for (const FlameBar &bar : model.Bars()) {
		const uint32_t parent = model.Reading().Nodes[bar.Node].Parent;
		if (parent == core::MemoryRow::NO_PARENT) continue;
		const auto above = std::find_if(model.Bars().begin(), model.Bars().end(), [&](const FlameBar &other) {
			return other.Node == parent;
		});
		REQUIRE(above != model.Bars().end());
		CHECK(bar.Depth == above->Depth + 1);
		CHECK(bar.Left >= above->Left - 1e-5f);
		CHECK(bar.Left + bar.Width <= above->Left + above->Width + 1e-5f);
	}
	CHECK(model.PathOf(NodeOf(model, "solver")) == "physics / world / solver");

	model.ZoomTo(NodeOf(model, "world"));
	CHECK(Names(model) == "world,solver,grid,");
	CHECK(BarOf(model, "client")->Width == Catch::Approx(1.0f));
	CHECK(BarOf(model, "solver")->Width == Catch::Approx(0.6f));
	CHECK(BarOf(model, "audio") == nullptr);
	// The solver shrinks, so the tree has another order, and the zoom is on the same thing.
	model.Take(Reading(true, 20));
	CHECK(model.Reading().Nodes[model.Zoomed()].Name == "world");
	CHECK(Names(model) == "world,grid,solver,");
	CHECK(model.Totals().size() == 2);
	model.ZoomOut();
	CHECK(model.Reading().Nodes[model.Zoomed()].Name == "physics");
	model.ZoomTo(NodeOf(model, "grid"));
	// What it was zoomed into is not shown any more.
	model.SetPrecise(false);
	CHECK(model.Reading().Nodes[model.Zoomed()].Name == "physics");
	CHECK(Names(model) == "physics,");
	// A reading that has it not at all.
	model.Take(core::BuildMemoryReading("client", 0, {}, false));
	CHECK(model.Zoomed() == 0);
	CHECK(model.Bars().empty());

	model.Take(Reading(true));
	model.ZoomTo(0);
	model.SetPrecise(true);
	model.SetOrder(MemoryOrder::Count, true);
	CHECK_FALSE(model.IsTree());
	CHECK(Names(model).starts_with("client,physics,world,solver,"));
	model.SetOrder(MemoryOrder::Name, false);
	CHECK(Names(model) == "audio,client,grid,not counted,physics,solver,sounds,world,");
	model.SetFilter("SO");
	CHECK(Names(model) == "solver,sounds,");
	CHECK(model.Bars().size() == 8);

	for (size_t taken = 0; taken < 2 * MemoryGraphModel::HISTORY; taken++)
		model.Take(Reading(false));
	CHECK(model.Totals().size() == MemoryGraphModel::HISTORY);
	CHECK(model.PeakBytes() == 1000);
}

TEST_CASE("a memory graph asks for readings only while it is on show", "[ui][memory]") {
	ImGui::CreateContext();
	ImGuiIO &io = ImGui::GetIO();
	io.IniFilename = nullptr;
	io.DisplaySize = ImVec2(900.0f, 700.0f);
	io.DeltaTime = 1.0f / 60.0f;
	io.Fonts->AddFontDefault();
	io.Fonts->Build();

	ui::MemoryGraphPanel panel({.Meaning = "what it is", .Uncounted = "what else"});
	const auto draw = [&](ImVec2 mouse, bool down) {
		io.AddMousePosEvent(mouse.x, mouse.y);
		io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
		ImGui::NewFrame();
		ImGui::SetNextWindowPos({0.0f, 0.0f});
		ImGui::SetNextWindowSize({900.0f, 700.0f});
		ImGui::Begin("memory", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
		panel.Draw();
		ImGui::End();
		ImGui::Render();
	};
	const auto rest = [&] { draw({-1.0f, -1.0f}, false); };

	CHECK_FALSE(panel.Due(0.0));
	rest();
	CHECK(panel.Due(0.0));
	panel.Model.Take(Reading(panel.IsPrecise()));
	rest();
	// Not so soon, and not when nobody looked at it since.
	CHECK_FALSE(panel.Due(0.1));
	CHECK_FALSE(panel.Due(10.0));
	rest();
	CHECK(panel.Due(10.0));

	// The switch asks for a fuller reading at once.
	const float checkbox = ImGui::GetStyle().WindowPadding.x + 8.0f;
	draw({checkbox, checkbox}, false);
	draw({checkbox, checkbox}, true);
	draw({checkbox, checkbox}, false);
	CHECK(panel.IsPrecise());
	CHECK(panel.Due(10.01));
	panel.Model.Take(Reading(panel.IsPrecise()));
	rest();
	CHECK(BarOf(panel.Model, "solver") != nullptr);

	// A press on the widest bar of a system zooms into it.
	ImVec2 bar{-1.0f, -1.0f};
	const auto palette = ui::SystemPalette(ui::AccentColour());
	const unsigned int wanted = palette[static_cast<size_t>(ProfileCategory::Audio)];
	const ImDrawData *drawn = ImGui::GetDrawData();
	for (const ImDrawList *list : drawn->CmdLists)
		for (int index = 0; index + 2 < list->VtxBuffer.Size && bar.x < 0.0f; index++) {
			const ImDrawVert &upper = list->VtxBuffer[index];
			const ImDrawVert &lower = list->VtxBuffer[index + 2];
			if (upper.col != wanted || lower.col != wanted || lower.pos.x - upper.pos.x < 100.0f) continue;
			bar = {(upper.pos.x + lower.pos.x) * 0.5f, (upper.pos.y + lower.pos.y) * 0.5f};
		}
	REQUIRE(bar.x > 0.0f);
	draw(bar, false);
	draw(bar, true);
	draw(bar, false);
	CHECK(panel.Model.Reading().Nodes[panel.Model.Zoomed()].Name == "audio");
	ImGui::DestroyContext();
}

TEST_CASE("each system has a colour of its own, spread round the accent", "[ui][memory]") {
	for (const unsigned int accent :
		 {IM_COL32(0, 0, 0, 255), IM_COL32(70, 120, 210, 255), IM_COL32(0, 0, 0, 255)}) {
		const auto palette = ui::SystemPalette(accent);
		REQUIRE(palette.size() == static_cast<size_t>(ProfileCategory::Count));
		CHECK(std::set<unsigned int>(palette.begin(), palette.end()).size() == palette.size());
		// Waiting stays quiet whatever the accent.
		CHECK(palette[static_cast<size_t>(ProfileCategory::Idle)] == IM_COL32(70, 74, 86, 190));
	}
	const auto first = ui::SystemPalette(IM_COL32(0, 0, 0, 255))[0];
	CHECK(first != ui::SystemPalette(IM_COL32(70, 120, 210, 255))[0]);
}
