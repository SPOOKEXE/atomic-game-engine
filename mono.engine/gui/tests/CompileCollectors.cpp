// A compiler that keeps the collectors nothing touched has to end up with
// exactly what one starting from nothing does.

#include "fixtures/DeepInterface.hpp"

#include <engine/gui/Compile.hpp>
#include <engine/gui/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <algorithm>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.gui.compilecollectors")
TEST_TIER("fast")

using namespace engine::gui;
using engine::core::UDim2;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;

namespace {
	constexpr deep_fixture::Shape SMALL{.Screens = 5, .Depth = 6, .Rows = 5, .Cells = 6};

	// One world, its compiler and what the viewer is doing.
	struct Side {
		deep_fixture::DeepInterface World;
		Compiled List;
		CompileRequest Request;
		// What the screens hang from.
		Entity Home;

		explicit Side(std::string_view name) : World(deep_fixture::Build(name, SMALL)) {
			InstallGuiServices(*World.Data);
			Home = World.Data->ParentOf(World.Screens[0]);
			Request.Display.Width = 1280.0f;
			Request.Display.Height = 720.0f;
		}
		bool Rebuild() {
			return List.Rebuild(*World.Data, Request);
		}
	};

	bool SameCommand(const DrawCommand &a, const DrawCommand &b) {
		return a.Kind == b.Kind && a.Source == b.Source && a.Collector == b.Collector &&
			   a.Spatial == b.Spatial && a.Bounds == b.Bounds && a.Clip == b.Clip &&
			   a.Rotation == b.Rotation && a.Tint == b.Tint && a.Transparency == b.Transparency &&
			   a.Thickness == b.Thickness && a.CornerRadius == b.CornerRadius && a.Underlap == b.Underlap &&
			   a.Image == b.Image && a.Text == b.Text && a.TextSize == b.TextSize && a.Gradient == b.Gradient;
	}

	void CheckSame(Side &kept, Side &fresh) {
		const DrawList &a = kept.List.Commands();
		const DrawList &b = fresh.List.Commands();
		REQUIRE(a.Commands.size() == b.Commands.size());
		CHECK(a.Elements == b.Elements);
		for (size_t index = 0; index < a.Commands.size(); index++) {
			INFO("command " << index);
			REQUIRE(SameCommand(a.Commands[index], b.Commands[index]));
		}
		REQUIRE(a.Operations.size() == b.Operations.size());
		for (size_t index = 0; index < a.Operations.size(); index++) {
			INFO("operation " << index);
			REQUIRE(a.Operations[index].Kind == b.Operations[index].Kind);
			REQUIRE(a.Operations[index].Source == b.Operations[index].Source);
			REQUIRE(a.Operations[index].Command == b.Operations[index].Command);
			REQUIRE(a.Operations[index].Bounds == b.Operations[index].Bounds);
		}
		REQUIRE(a.Gradients.size() == b.Gradients.size());
		for (size_t index = 0; index < a.Gradients.size(); index++) {
			REQUIRE(a.Gradients[index].Origin == b.Gradients[index].Origin);
			REQUIRE(a.Gradients[index].Axis == b.Gradients[index].Axis);
		}
		REQUIRE(a.CollectorRanges.size() == b.CollectorRanges.size());

		// What a hit test and a script read.
		size_t wrong = 0;
		fresh.World.Data->Each<const Resolved>([&](Entity entity, const Resolved &expected) {
			const Resolved *actual = kept.World.Data->Get<Resolved>(entity);
			if (actual == nullptr || actual->Rendered != expected.Rendered ||
				(expected.Rendered && (actual->AbsolutePosition != expected.AbsolutePosition ||
									   actual->AbsoluteSize != expected.AbsoluteSize ||
									   actual->Clip != expected.Clip || actual->Order != expected.Order)))
				wrong++;
		});
		REQUIRE(wrong == 0);
	}

	// Applies edit number `step` of one kind. The same draws on both sides make
	// the same edit, since the two worlds were built alike.
	void Edit(Side &side, uint32_t kind, uint32_t pick, uint32_t value, int step) {
		Store &store = *side.World.Data;
		std::vector<Entity> elements;
		store.Each<const Element>([&](Entity entity, const Element &) { elements.push_back(entity); });
		std::ranges::sort(elements, {}, &Entity::Id);
		const Entity element = elements[pick % elements.size()];
		const Entity screen = side.World.Screens[pick % side.World.Screens.size()];
		// A window is most of its screen, so it goes rarely enough to leave
		// something to compare.
		const bool wholeWindow = value % 8 != 0 && store.Get<Layer>(store.ParentOf(element)) != nullptr;
		switch (kind) {
		case 0:
			if (Label *label = store.GetMutable<Label>(element)) label->Text = std::string(value % 40, 'x');
			break;
		case 1:
			store.GetMutable<Background>(element)->Transparency = static_cast<float>(value % 10) * 0.1f;
			break;
		case 2:
			store.GetMutable<Element>(element)->Visible = value % 3 != 0;
			break;
		case 3:
			store.GetMutable<Element>(element)->Size =
				UDim2(0.2f, static_cast<float>(value % 90), 0.0f, static_cast<float>(value % 70));
			break;
		case 4:
			store.GetMutable<Layer>(screen)->Enabled = value % 4 != 0;
			break;
		case 5:
			store.GetMutable<Layer>(screen)->DisplayOrder = static_cast<int32_t>(value % 4);
			break;
		case 6:
			store.GetMutable<Layer>(screen)->Behavior =
				value % 2 == 0 ? ZIndexBehavior::Global : ZIndexBehavior::Sibling;
			break;
		case 7: {
			const Entity made = store.CreateInstance(GuiClass("TextLabel"), "Made" + std::to_string(step));
			store.SetParent(made, element);
			break;
		}
		case 8:
			// Into another screen, or out of every one of them.
			if (wholeWindow) break;
			store.SetParent(
				element, value % 4 == 0 ? NULL_ENTITY : side.World.Screens[value % SMALL.Screens]
			);
			break;
		case 9:
			side.Request.Hovered = value % 3 == 0 ? NULL_ENTITY : element;
			break;
		case 10:
			store.GetMutable<Element>(element)->ZIndex = static_cast<int32_t>(value % 5);
			break;
		case 11:
			if (Scrolling *page = store.GetMutable<Scrolling>(side.World.Page))
				page->CanvasPosition.Y = static_cast<float>(value % 200);
			break;
		case 12:
			if (value % 4 == 0) side.Request.Display.Width = 900.0f + static_cast<float>(value % 300);
			break;
		case 13:
			if (GuiServiceState *state = store.GetMutable<GuiServiceState>(GuiServiceOf(store)))
				state->SelectedObject = element;
			break;
		case 14: {
			// A collector moved under another, then back.
			const Entity other = side.World.Screens[value % SMALL.Screens];
			const bool nest = value % 2 == 0 && other != screen && !store.IsDescendantOf(other, screen);
			store.SetParent(screen, nest ? other : side.Home);
			break;
		}
		default:
			if (!wholeWindow) store.DestroyInstance(element);
			break;
		}
		side.Request.Seconds = step * 0.016;
	}
}

TEST_CASE("only the collector that changed is walked again", "[gui][compile]") {
	Side side("gui_collectors.counts");
	REQUIRE(side.Rebuild());
	side.Rebuild();
	const Compiled::WorkCounters before = side.List.Work();

	side.World.Data->GetMutable<Label>(side.World.HudLabel)->Text = "Coins 1250";
	REQUIRE(side.Rebuild());
	CHECK(side.List.Work().CollectorsWalked == before.CollectorsWalked + 1);
	CHECK(side.List.Work().CollectorsKept == before.CollectorsKept + SMALL.Screens - 1);
	REQUIRE(side.List.Damage().size() == 1);
	CHECK(side.List.Damage()[0].Collector == side.World.Screens[0]);

	// Reusing the compiler for one hosted collector forgets the others.
	CHECK(side.List.RebuildCollector(*side.World.Data, side.World.Screens[1], side.Request));
	side.World.Data->GetMutable<Label>(side.World.HudLabel)->Text = "Coins 1251";
	REQUIRE(side.Rebuild());
	CHECK(side.List.Commands().CollectorRanges.size() >= SMALL.Screens);
}

TEST_CASE("a second compiler's screen size does not leak into kept collectors", "[gui][compile]") {
	Side kept("gui_collectors.views");
	Side fresh("gui_collectors.views_fresh");
	kept.Rebuild();
	kept.Rebuild();

	Compiled other;
	CompileRequest narrow = kept.Request;
	narrow.Display.Width = 400.0f;
	REQUIRE(other.Rebuild(*kept.World.Data, narrow));

	for (Side *side : {&kept, &fresh})
		side->World.Data->GetMutable<Element>(side->World.HudLabel)->Size = UDim2(0.0f, 90.0f, 0.0f, 30.0f);
	REQUIRE(kept.Rebuild());
	REQUIRE(fresh.Rebuild());
	CheckSame(kept, fresh);
}

TEST_CASE("keeping unchanged collectors matches a compile from nothing", "[gui][compile]") {
	const uint32_t seed = GENERATE(Catch::Generators::range(1u, 9u));
	CAPTURE(seed);
	Side kept("gui_collectors.kept");
	Side fresh("gui_collectors.fresh");
	std::mt19937 random(seed);
	for (int step = 0; step < 100; step++) {
		const uint32_t kind = random() % 16, pick = random(), value = random();
		CAPTURE(step, kind, pick, value);
		Edit(kept, kind, pick, value, step);
		Edit(fresh, kind, pick, value, step);
		kept.Rebuild();
		fresh.List.Invalidate();
		fresh.Rebuild();
		CheckSame(kept, fresh);
	}
	CHECK(kept.List.Work().CollectorsKept > 0);
}
