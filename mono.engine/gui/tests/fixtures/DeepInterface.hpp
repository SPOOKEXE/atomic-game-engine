#pragma once

// A game's whole interface at once: several `ScreenGui`s of windows, each with
// styled panels, lists, grids, a scrolling page and one long chain of
// automatically sized frames. The benchmarks time it and the compile tests
// edit it, so both see the same tree.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace deep_fixture {
	// How big to build it.
	struct Shape {
		// ScreenGuis. The first is a small HUD and the rest are windows.
		size_t Screens = 12;
		// Frames nested inside each other in every window.
		size_t Depth = 24;
		// Rows in each window's list and in its scrolling page.
		size_t Rows = 24;
		// Cells in each window's grid.
		size_t Cells = 40;
	};

	struct DeepInterface {
		std::unique_ptr<engine::ecs::Store> Data;
		std::vector<engine::ecs::Entity> Screens;
		size_t Elements = 0;

		// A label of the HUD, alone in its screen's layout.
		engine::ecs::Entity HudLabel;
		// A label in a list row of the second window, and the row's button.
		engine::ecs::Entity RowLabel;
		engine::ecs::Entity RowButton;
		// The label at the bottom of the first window's automatic chain, whose
		// text decides the size of every frame above it.
		engine::ecs::Entity DeepLabel;
		// The last window's scrolling page.
		engine::ecs::Entity Page;
	};

	namespace detail {
		using namespace engine::gui;
		using engine::core::UDim;
		using engine::core::UDim2;
		using engine::ecs::Entity;

		struct Builder {
			DeepInterface &Made;

			Entity Make(std::string_view klass, Entity parent) {
				engine::ecs::Store &store = *Made.Data;
				const Entity entity = store.CreateInstance(GuiClass(klass), klass);
				store.SetParent(entity, parent);
				if (store.Get<Element>(entity) != nullptr) Made.Elements++;
				return entity;
			}

			template <class T> T &Of(Entity entity) {
				T *value = Made.Data->GetMutable<T>(entity);
				if (value == nullptr) throw std::runtime_error("deep interface is missing a component");
				return *value;
			}

			Entity Box(std::string_view klass, Entity parent, UDim2 size, int32_t order = 0) {
				const Entity entity = Make(klass, parent);
				Of<Element>(entity).Size = size;
				Of<Element>(entity).LayoutOrder = order;
				return entity;
			}

			Entity Text(Entity parent, UDim2 size, std::string text, int32_t order = 0) {
				const Entity entity = Box("TextLabel", parent, size, order);
				Of<Label>(entity).Text = std::move(text);
				return entity;
			}

			void Pad(Entity parent, float pixels) {
				Of<Padding>(Make("UIPadding", parent)) = {
					UDim(0.0f, pixels), UDim(0.0f, pixels), UDim(0.0f, pixels), UDim(0.0f, pixels)
				};
			}

			void List(Entity parent, FillDirection direction) {
				ListLayout &list = Of<ListLayout>(Make("UIListLayout", parent));
				list.Direction = direction;
				list.Padding = UDim(0.0f, 4.0f);
			}

			void Style(Entity panel) {
				Make("UICorner", panel);
				Make("UIStroke", panel);
				Make("UIGradient", panel);
				Pad(panel, 8.0f);
			}

			// An icon, a name that takes the slack, a value and a button.
			Entity Row(Entity parent, int32_t order, Entity *button) {
				const Entity row = Box("Frame", parent, UDim2(1.0f, 0.0f, 0.0f, 28.0f), order);
				Make("UICorner", row);
				Pad(row, 2.0f);
				List(row, FillDirection::Horizontal);
				Box("ImageLabel", row, UDim2(0.0f, 24.0f, 0.0f, 24.0f), 0);
				const Entity name =
					Text(row, UDim2(0.4f, 0.0f, 1.0f, 0.0f), "Item " + std::to_string(order), 1);
				Of<FlexItem>(Make("UIFlexItem", name)).Mode = FlexMode::Grow;
				Text(row, UDim2(0.0f, 60.0f, 1.0f, 0.0f), std::to_string(order * 125), 2);
				const Entity buy = Box("TextButton", row, UDim2(0.0f, 48.0f, 1.0f, 0.0f), 3);
				Of<Label>(buy).Text = "Buy";
				if (button != nullptr) *button = buy;
				return name;
			}

			void Window(Entity screen, size_t index, const Shape &shape) {
				const Entity window = Box("Frame", screen, UDim2(0.5f, 0.0f, 0.8f, 0.0f));
				Of<Element>(window).Position =
					UDim2(0.02f * static_cast<float>(index), 0.0f, 0.02f * static_cast<float>(index), 0.0f);
				Style(window);
				List(window, FillDirection::Vertical);
				Text(window, UDim2(1.0f, 0.0f, 0.0f, 32.0f), "Window " + std::to_string(index), 0);

				const Entity list = Box("Frame", window, UDim2(1.0f, 0.0f, 0.0f, 0.0f), 1);
				Of<Element>(list).Automatic = AutomaticSize::Y;
				List(list, FillDirection::Vertical);
				for (size_t row = 0; row < shape.Rows; row++) {
					Entity button;
					const Entity name = Row(list, static_cast<int32_t>(row), &button);
					if (index == 2 && row == shape.Rows / 2) {
						Made.RowLabel = name;
						Made.RowButton = button;
					}
				}

				const Entity grid = Box("Frame", window, UDim2(1.0f, 0.0f, 0.0f, 160.0f), 2);
				GridLayout &cells = Of<GridLayout>(Make("UIGridLayout", grid));
				cells.CellSize = UDim2(0.0f, 40.0f, 0.0f, 40.0f);
				for (size_t cell = 0; cell < shape.Cells; cell++) {
					const Entity slot =
						Box("ImageButton", grid, UDim2(1.0f, 0.0f, 1.0f, 0.0f), static_cast<int32_t>(cell));
					Make("UICorner", slot);
					Of<Element>(Text(slot, UDim2(0.0f, 20.0f, 0.0f, 14.0f), std::to_string(cell)))
						.AnchorPoint = {1.0f, 1.0f};
				}

				// Drawn into its own target and cut to a shape, so the list has
				// operations whose command numbers belong to this window.
				const Entity faded = Box("CanvasGroup", window, UDim2(1.0f, 0.0f, 0.0f, 40.0f), 3);
				Of<Group>(faded).Transparency = 0.25f;
				Make("UIMask", faded);
				Text(faded, UDim2(1.0f, 0.0f, 1.0f, 0.0f), "Faded");

				const Entity page = Box("ScrollingFrame", window, UDim2(1.0f, 0.0f, 0.0f, 200.0f), 3);
				Of<Scrolling>(page).AutomaticCanvas = AutomaticSize::Y;
				Of<Element>(page).ClipsDescendants = true;
				List(page, FillDirection::Vertical);
				for (size_t row = 0; row < shape.Rows; row++)
					Row(page, static_cast<int32_t>(row), nullptr);
				Made.Page = page;

				// Each level is as tall as what it holds, so the label at the
				// bottom is measured for every frame above it.
				Entity parent = window;
				for (size_t level = 0; level < shape.Depth; level++) {
					const Entity nested = Box("Frame", parent, UDim2(1.0f, 0.0f, 0.0f, 0.0f), 4);
					Of<Element>(nested).Automatic = AutomaticSize::Y;
					Pad(nested, 1.0f);
					List(nested, FillDirection::Vertical);
					Text(nested, UDim2(1.0f, 0.0f, 0.0f, 12.0f), "Level " + std::to_string(level));
					parent = nested;
				}
				const Entity deep =
					Text(parent, UDim2(1.0f, 0.0f, 0.0f, 0.0f), "The bottom of the window", 5);
				Of<Element>(deep).Automatic = AutomaticSize::Y;
				Of<Label>(deep).Wrapped = true;
				if (index == 1) Made.DeepLabel = deep;
			}
		};
	}

	inline DeepInterface Build(std::string_view name, const Shape &shape = {}) {
		using namespace detail;
		RegisterGuiClasses();
		DeepInterface made;
		made.Data = std::make_unique<engine::ecs::Store>(std::string(name));
		Builder build{made};
		const Entity container = made.Data->CreateInstance(
			engine::ecs::Classes::Find(engine::core::Name("Instance")), "StarterGui"
		);
		for (size_t index = 0; index < shape.Screens; index++) {
			const Entity screen = build.Make("ScreenGui", container);
			build.Of<Layer>(screen).DisplayOrder = static_cast<int32_t>(index);
			made.Screens.push_back(screen);
			if (index != 0) {
				build.Window(screen, index, shape);
				continue;
			}
			for (size_t label = 0; label < 8; label++) {
				const Entity text =
					build.Text(screen, UDim2(0.0f, 160.0f, 0.0f, 24.0f), "Coins " + std::to_string(label));
				build.Of<Element>(text).Position =
					UDim2(0.0f, 16.0f, 0.0f, 16.0f + 28.0f * static_cast<float>(label));
				made.HudLabel = text;
			}
		}
		return made;
	}
}
