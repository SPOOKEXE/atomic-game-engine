#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <functional>
#include <string_view>

TEST_SUITE_ID("engine.gui.elementmodifiers")
TEST_TIER("fast")

using engine::core::Name;
using engine::core::UDim;
using engine::core::UDim2;
using engine::core::Vector2;
using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine::gui;

namespace {
	// A 400 by 200 frame on a screen, holding two 100 by 40 frames.
	struct World {
		Store Data{"gui_element_modifiers"};
		Screen Display;
		Entity Root;
		Entity Frame;
		std::array<Entity, 2> Children;

		World() {
			RegisterGuiClasses();
			Display.Width = 800.0f;
			Display.Height = 600.0f;
			const Entity container =
				Data.CreateInstance(engine::ecs::Classes::Find(Name("Instance")), "StarterGui");
			Root = Make("ScreenGui", container);
			Frame = Make("Frame", Root);
			Set(Frame, "Size", UDim2{0.0f, 400.0f, 0.0f, 200.0f});
			for (Entity &child : Children) {
				child = Make("Frame", Frame);
				Set(child, "Size", UDim2{0.0f, 100.0f, 0.0f, 40.0f});
			}
		}

		Entity Make(std::string_view klass, Entity parent) {
			const Entity made = Data.CreateInstance(GuiClass(klass), klass);
			Data.SetParent(made, parent);
			return made;
		}

		template <class T> void Set(Entity instance, std::string_view property, const T &value) {
			INFO(property);
			REQUIRE(Data.SetProperty(instance, Name(property), &value, sizeof(value)));
		}

		void Set(Entity instance, std::string_view property, const char *member) {
			Set(instance, property, Name(member));
		}

		// Where the frame and both children end up.
		std::array<float, 12> Places() {
			Layout(Data, Display);
			std::array<float, 12> out{};
			size_t at = 0;
			for (const Entity entity : {Frame, Children[0], Children[1]}) {
				const Resolved &placed = *Data.Get<Resolved>(entity);
				out[at++] = placed.AbsolutePosition.X;
				out[at++] = placed.AbsolutePosition.Y;
				out[at++] = placed.AbsoluteSize.X;
				out[at++] = placed.AbsoluteSize.Y;
			}
			return out;
		}
	};

	bool Applies(const Store &store, Entity instance, std::string_view property) {
		for (const auto &descriptor : engine::ecs::Classes::Describe(store.ClassOf(instance)).Properties) {
			if (descriptor.Spelling == property)
				return descriptor.Applies == nullptr || descriptor.Applies(store, instance);
		}
		FAIL("no such property");
		return false;
	}
}

TEST_CASE("an element's own modifier lays out as the child modifier does", "[gui][modifiers]") {
	struct Case {
		std::string_view What;
		std::function<void(World &)> Own;
		std::function<void(World &)> Child;
	};
	const Case cases[] = {
		{"padding on every edge",
		 [](World &world) {
			 world.Set(world.Frame, "PaddingMode", "All");
			 world.Set(world.Frame, "PaddingAll", UDim{0.1f, 5.0f});
		 },
		 [](World &world) {
			 const Entity padding = world.Make("UIPadding", world.Frame);
			 for (const char *edge : {"PaddingTop", "PaddingBottom", "PaddingLeft", "PaddingRight"})
				 world.Set(padding, edge, UDim{0.1f, 5.0f});
		 }},
		{"padding on one edge",
		 [](World &world) {
			 world.Set(world.Frame, "PaddingMode", "Sides");
			 world.Set(world.Frame, "PaddingLeft", UDim{0.0f, 12.0f});
		 },
		 [](World &world) {
			 world.Set(world.Make("UIPadding", world.Frame), "PaddingLeft", UDim{0.0f, 12.0f});
		 }},
		{"a centred row",
		 [](World &world) {
			 world.Set(world.Frame, "ArrangeMode", "Horizontal");
			 world.Set(world.Frame, "ArrangePadding", UDim{0.0f, 6.0f});
			 world.Set(world.Frame, "ArrangeVerticalAlignment", "Center");
		 },
		 [](World &world) {
			 const Entity list = world.Make("UIListLayout", world.Frame);
			 world.Set(list, "FillDirection", "Horizontal");
			 world.Set(list, "Padding", UDim{0.0f, 6.0f});
			 world.Set(list, "VerticalAlignment", "Center");
		 }},
		{"a grid from the right",
		 [](World &world) {
			 world.Set(world.Frame, "ArrangeMode", "Grid");
			 world.Set(world.Frame, "ArrangeCellSize", UDim2{0.0f, 50.0f, 0.5f, 0.0f});
			 world.Set(world.Frame, "ArrangeHorizontalAlignment", "Right");
		 },
		 [](World &world) {
			 const Entity grid = world.Make("UIGridLayout", world.Frame);
			 world.Set(grid, "CellSize", UDim2{0.0f, 50.0f, 0.5f, 0.0f});
			 world.Set(grid, "HorizontalAlignment", "Right");
		 }},
		{"a square that fills its parent's height",
		 [](World &world) {
			 world.Set(world.Frame, "AspectMode", "FillParent");
			 world.Set(world.Frame, "AspectDominantAxis", "Height");
		 },
		 [](World &world) {
			 const Entity aspect = world.Make("UIAspectRatioConstraint", world.Frame);
			 world.Set(aspect, "AspectType", "ScaleWithParentSize");
			 world.Set(aspect, "DominantAxis", "Height");
		 }},
		{"a largest size, with the least one left out",
		 [](World &world) {
			 world.Set(world.Frame, "SizeLimitMin", Vector2{600.0f, 600.0f});
			 world.Set(world.Frame, "SizeLimitMax", Vector2{300.0f, 150.0f});
			 world.Set(world.Frame, "SizeLimitMode", "Maximum");
		 },
		 [](World &world) {
			 world.Set(world.Make("UISizeConstraint", world.Frame), "MaxSize", Vector2{300.0f, 150.0f});
		 }},
		{"a scale",
		 [](World &world) { world.Set(world.Frame, "ScaleFactor", 1.5f); },
		 [](World &world) { world.Set(world.Make("UIScale", world.Frame), "Scale", 1.5f); }},
	};

	const std::array plain = World().Places();
	for (const Case &one : cases) {
		INFO(one.What);
		World own;
		one.Own(own);
		World child;
		one.Child(child);
		const std::array placed = own.Places();
		CHECK(placed == child.Places());
		CHECK(placed != plain);
	}
}

TEST_CASE("an element's mode wins over the child, and None gives it back", "[gui][modifiers]") {
	World world;
	const Entity padding = world.Make("UIPadding", world.Frame);
	world.Set(padding, "PaddingLeft", UDim{0.0f, 30.0f});
	const Entity grid = world.Make("UIGridLayout", world.Frame);
	const std::array byChild = world.Places();

	world.Set(world.Frame, "PaddingMode", "All");
	world.Set(world.Frame, "ArrangeMode", "Vertical");
	const std::array byMode = world.Places();
	world.Data.DestroyInstance(padding);
	world.Data.DestroyInstance(grid);
	CHECK(world.Places() == byMode);
	CHECK(byMode != byChild);

	// An element nothing was changed on carries no row, and reads as None.
	CHECK(world.Data.Get<ElementModifiers>(world.Children[0]) == nullptr);
	world.Set(world.Children[0], "PaddingMode", "None");
	CHECK(world.Data.Get<ElementModifiers>(world.Children[0]) == nullptr);

	// Values stay behind a mode that is switched off.
	world.Set(world.Frame, "PaddingAll", UDim{0.0f, 9.0f});
	world.Set(world.Frame, "PaddingMode", "None");
	CHECK(world.Data.Get<ElementModifiers>(world.Frame)->Inset.Left == UDim{0.0f, 9.0f});
}

TEST_CASE("corners and outline come from the element's own modes", "[gui][modifiers]") {
	World world;
	world.Set(world.Frame, "CornerMode", "Pill");
	world.Set(world.Frame, "OutlineMode", "Border");
	world.Set(world.Frame, "OutlineThickness", 3.0f);

	Compiled compiled;
	CompileRequest request;
	request.Display = world.Display;
	REQUIRE(compiled.Rebuild(world.Data, request));
	const DrawList &list = compiled.Commands();
	const auto drawn = [&](DrawKind kind) {
		return std::find_if(list.Commands.begin(), list.Commands.end(), [&](const DrawCommand &command) {
			return command.Source == world.Frame && command.Kind == kind;
		});
	};
	const auto box = drawn(DrawKind::Rectangle);
	REQUIRE(box != list.Commands.end());
	CHECK(box->CornerRadius == 100.0f);
	// After the element's one pixel border.
	CHECK(std::any_of(list.Commands.begin(), list.Commands.end(), [&](const DrawCommand &command) {
		return command.Source == world.Frame && command.Kind == DrawKind::Outline &&
			   command.Thickness == 3.0f;
	}));
}

TEST_CASE("a mode says which of its settings do anything", "[gui][modifiers]") {
	World world;
	const Entity label = world.Make("TextLabel", world.Root);
	for (const std::string_view hidden :
		 {"PaddingAll", "PaddingTop", "ArrangeCellSize", "CornerSize", "TextFitMin"})
		CHECK_FALSE(Applies(world.Data, label, hidden));

	world.Set(label, "PaddingMode", "Sides");
	CHECK(Applies(world.Data, label, "PaddingTop"));
	CHECK_FALSE(Applies(world.Data, label, "PaddingAll"));

	world.Set(label, "ArrangeMode", "Grid");
	CHECK(Applies(world.Data, label, "ArrangeCellSize"));
	CHECK(Applies(world.Data, label, "ArrangeSortOrder"));
	CHECK_FALSE(Applies(world.Data, label, "ArrangePadding"));

	// One choice over the two text switches.
	world.Set(label, "TextFitMode", "Scale");
	CHECK(world.Data.Get<Label>(label)->Scaled);
	CHECK(Applies(world.Data, label, "TextFitMin"));
	world.Set(label, "TextSize", int32_t{60});
	world.Set(label, "Size", UDim2{0.0f, 600.0f, 0.0f, 100.0f});
	world.Set(label, "TextFitMax", int32_t{20});
	Layout(world.Data, world.Display);
	CHECK(world.Data.Get<Resolved>(label)->TextSize == 20);
	world.Set(label, "TextFitMode", "Overflow");
	Layout(world.Data, world.Display);
	CHECK(world.Data.Get<Resolved>(label)->TextSize == 60);
}
