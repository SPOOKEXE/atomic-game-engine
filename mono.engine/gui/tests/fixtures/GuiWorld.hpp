#pragma once

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>

#include <span>
#include <string_view>
#include <vector>

namespace gui_fixture {
	using namespace engine::gui;
	using engine::core::UDim2;
	using engine::core::Vector2;
	using engine::ecs::Entity;
	using engine::ecs::Store;

	// A store with the GUI classes and services, an 800 by 600 display, and a
	// router fed by `Move`. Shared by the input unit suite and the e2e suites.
	struct World {
		Store Data;
		CompileRequest Request;
		Compiled List;
		Router Route;

		explicit World(std::string_view name) : Data(name) {
			RegisterGuiClasses();

			// **The `GuiService`, because that is where the keyboard focus
			// lives.** A world without one routes the pointer exactly as it did
			// before focus existed and takes none at all - `gui::Focus`'s stated
			// answer - so a fixture that skipped this would pass every focus
			// case by never focusing anything.
			InstallGuiServices(Data);

			// **A bare `Instance`, because `StarterGui` is not a `gui` class.**
			// It is `scene`'s service and this module may not link `scene`; what
			// the containment test reads is the *name*, so an instance carrying
			// that name is exactly as contained as the real service would be.
			// That is the same duplication `NormalId` already makes here.
			Container =
				Data.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Instance")), "StarterGui");
			Request.Display.Width = 800.0f;
			Request.Display.Height = 600.0f;
		}

		// The world's `StarterGui`, which is where a collector has to live to
		// draw at all.
		//
		// **Made by the fixture rather than by each case.** Containment is a
		// rule every case is now subject to, and parenting by hand in thirty of
		// them would be thirty chances to forget - and a forgotten one lays out
		// to nothing, which reads as the case being wrong rather than the
		// fixture being incomplete.
		//
		// Named rather than classed, for `Layout.cpp`'s reason: `StarterGui` is
		// `scene`'s service and this module may not link `scene`, so the string
		// is duplicated here and pinned by a test.
		Entity Container;

		Entity Make(std::string_view klass, Entity parent = Entity{}) {
			const Entity made = Data.CreateInstance(GuiClass(klass), klass);

			if (parent != engine::ecs::NULL_ENTITY) {
				Data.SetParent(made, parent);
			} else if (Data.IsA(made, GuiClass("LayerCollector"))) {
				// An unparented collector draws nothing, so a case that did not
				// say where its `ScreenGui` lives gets the ordinary answer
				// rather than the degenerate one.
				Data.SetParent(made, Container);
			}

			return made;
		}

		void Box(Entity instance, float x, float y, float width, float height) {
			Element element;
			element.Position = UDim2{0.0f, x, 0.0f, y};
			element.Size = UDim2{0.0f, width, 0.0f, height};
			Data.Set(instance, element);
		}

		void Compile() {
			Request.Hovered = Route.Hovered();
			Request.Pressed = Route.Pressed();
			List.Rebuild(Data, Request);
		}

		std::vector<GuiEvent> Move(float x, float y, bool down = false) {
			Compile();
			Pointer pointer;
			pointer.Position = Vector2{x, y};
			pointer.Down = down;
			const std::span<const GuiEvent> events = Route.Update(Data, List.Commands(), pointer);
			return std::vector<GuiEvent>(events.begin(), events.end());
		}

		bool Has(const std::vector<GuiEvent> &events, EventKind kind, Entity instance) {
			for (const GuiEvent &event : events) {
				if (event.Kind == kind && event.Instance == instance) {
					return true;
				}
			}
			return false;
		}
	};
}
