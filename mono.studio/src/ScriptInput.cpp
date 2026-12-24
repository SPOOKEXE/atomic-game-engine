// Input that `AutomationService` scripts make, in the panel they play in.
//
// The client's half is `client/ScriptInput.cpp`. Here the played world is one panel
// among others, so a script's keys and pointer have a translator of their own and
// are added where that panel's input is written. ImGui never hears of them, and a
// script cannot press a button of Studio's.

#include "PlayedInput.hpp"

#include <engine/core/Clock.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/InputAutomation.hpp>
#include <engine/script/VirtualDeviceService.hpp>
#include <engine/world/Universe.hpp>

#include <imgui.h>
#include <studio/Editor.hpp>
#include <studio/Keybinds.hpp>

namespace studio {
	using engine::ecs::Store;
	using engine::scene::AutomationRefusal;
	using engine::world::WorldId;

	std::span<const engine::inputactions::PhysicalEvent> PlayedInputAdapter::EventsWithoutPointer() {
		using engine::inputactions::PhysicalEventKind;
		OffPanel.clear();
		for (const engine::inputactions::PhysicalEvent &event : Translator.Devices().Events()) {
			const bool pointer = event.Device.Index == engine::inputactions::MOUSE_DEVICE ||
								 event.Device.Index == engine::inputactions::PEN_DEVICE;
			if (!pointer || event.Kind == PhysicalEventKind::Release ||
				event.Kind == PhysicalEventKind::Cancel)
				OffPanel.push_back(event);
		}
		return OffPanel;
	}

	void Editor::DriveScriptInput() {
		PlayedInputAdapter &played = *PlayedInput;
		played.Scripted.BeginFrame();
		if (Universe == nullptr) return;

		const engine::input::AutomationDriver::Sink sink{
			.Feed =
				[&](const SDL_Event &event) {
					switch (event.type) {
					case SDL_EVENT_FINGER_DOWN:
					case SDL_EVENT_FINGER_MOTION:
					case SDL_EVENT_FINGER_UP:
						// A finger belongs to the panel's emulated device, with those of
						// `EmulateTouch`.
						(void)played.Translator.HandleSyntheticEvent(event);
						return;
					case SDL_EVENT_MOUSE_MOTION:
					case SDL_EVENT_MOUSE_BUTTON_DOWN:
					case SDL_EVENT_MOUSE_BUTTON_UP:
					case SDL_EVENT_MOUSE_WHEEL:
						played.ScriptedPointer = true;
						break;
					default:
						break;
					}
					(void)played.Scripted.HandleSyntheticEvent(event);
				},
			.Cancel =
				[&] {
					played.Scripted.CancelSyntheticInput();
					played.Translator.CancelSyntheticInput();
					played.ScriptedPointer = false;
				},
		};

		// A world that stopped is gone, and what a script held in it goes with it.
		if (played.AutomatedWorld.IsValid() && !Universe->NameOf(played.AutomatedWorld).IsValid()) {
			played.Automation.Leave(sink);
			played.AutomatedWorld = {};
		}

		const size_t panel =
			FocusedIsViewport && ViewportOpen(FocusedViewport) ? FocusedViewport : NO_VIEWPORT;
		const WorldId front = panel == NO_VIEWPORT ? WorldId{} : ViewportWorld(panel);
		const bool plays = front.IsValid() && IsReplicaWorld(front);
		if (plays && played.AutomatedWorld != front) {
			if (played.AutomatedWorld.IsValid())
				Universe->Enter(played.AutomatedWorld, [&](Store &store) {
					played.Automation.Leave(store, sink);
				});
			played.AutomatedWorld = front;
		}

		// The person's own mouse takes the pointer back when a script holds nothing.
		if (played.Scripted.State().Buttons == 0 &&
			played.Translator.State().MouseDelta != engine::core::Vector2{})
			played.ScriptedPointer = false;

		bool driving = false;
		if (played.AutomatedWorld.IsValid()) {
			auto blocked = AutomationRefusal::None;
			if (!played.ScriptNotice.Allowed)
				blocked = AutomationRefusal::StoppedByUser;
			else if (!plays || ShowClientSettings)
				blocked = AutomationRefusal::NotFocused;
			const engine::input::AutomationSurface surface{
				0, plays ? DeviceCanvas(panel) : engine::core::Vector2{}
			};
			engine::core::Vector2 pointer = played.Scripted.State().MousePosition;
			if (!played.ScriptedPointer && plays && panel < Overlays.size())
				pointer = {Overlays[panel].PointerX, Overlays[panel].PointerY};
			Universe->Enter(played.AutomatedWorld, [&](Store &store) {
				engine::script::ReapEndedRuntimes(store);
				const size_t fed = played.Automation.Drive(store, surface, pointer, blocked, sink);
				driving = fed > 0 || engine::scene::EnsureAutomation(store).Active();
			});
		}
		played.ScriptNotice.Key = Keybinds::Of(Action::ToggleScriptInput).Text();
		played.ScriptNotice.Update(driving, engine::core::Clock::Seconds());
	}

	bool Editor::ScriptOwnsPointer(size_t index) {
		return PlayedInput->ScriptedPointer && FocusedIsViewport && FocusedViewport == index &&
			   ViewportWorld(index) == PlayedInput->AutomatedWorld;
	}

	void Editor::DrawScriptInputNotice(size_t index) {
		const std::string_view line = PlayedInput->ScriptNotice.Text();
		const OverlaySlot &slot = Overlays[index];
		if (line.empty() || !slot.Drawn || slot.List == nullptr ||
			ViewportWorld(index) != PlayedInput->AutomatedWorld)
			return;
		const ImVec2 size = ImGui::CalcTextSize(line.data(), line.data() + line.size());
		const ImVec2 corner(slot.X + (slot.Width - size.x) * 0.5f, slot.Y + 8.0f);
		slot.List->AddRectFilled(
			ImVec2(corner.x - 6.0f, corner.y - 3.0f),
			ImVec2(corner.x + size.x + 6.0f, corner.y + size.y + 3.0f),
			IM_COL32(10, 10, 10, 230)
		);
		slot.List->AddText(corner, IM_COL32_WHITE, line.data(), line.data() + line.size());
	}
}
