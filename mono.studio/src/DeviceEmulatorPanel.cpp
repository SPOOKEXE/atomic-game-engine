// The device emulator's editor half: the picker, the guides drawn over a
// panel's picture, and the per-panel settings lookup. The decisions are in
// `DeviceEmulator.cpp`; this file only shows them.

#include "PlayedInput.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>

#include <imgui.h>
#include <string>
#include <studio/DeviceEmulator.hpp>
#include <studio/Editor.hpp>

namespace studio {

	namespace {
		using engine::scene::DeviceFamily;
		using engine::scene::DeviceInput;

		// Guide colours over the picture: white lines, black where the device
		// has no pixels.
		constexpr ImU32 GUIDE = IM_COL32(255, 255, 255, 110);
		constexpr ImU32 CUTOUT = IM_COL32(0, 0, 0, 255);
		constexpr ImU32 INDICATOR = IM_COL32(255, 255, 255, 200);

		// The touch device and finger ids emulated fingers report. Any id that
		// is not SDL's mouse id works; these are far from a real screen's.
		constexpr SDL_TouchID EMULATED_TOUCH_DEVICE = 0x5EED0001;
		constexpr SDL_FingerID EMULATED_FINGER_BASE = 0x5EED0000;

		struct InputToggle {
			DeviceInput Input;
			const char *Label;
		};
		constexpr InputToggle INPUT_TOGGLES[] = {
			{DeviceInput::Keyboard, "Keyboard"},
			{DeviceInput::Mouse, "Mouse"},
			{DeviceInput::Touch, "Touch"},
			{DeviceInput::Gamepad, "Gamepad"},
			{DeviceInput::Headset, "VR"},
		};

		std::string PresetLabel(const DevicePreset &preset) {
			if (!preset.Emulates()) {
				return std::string(preset.Name);
			}
			char size[48];
			std::snprintf(
				size, sizeof(size), "  %.0fx%.0f @%gx", preset.Width, preset.Height, preset.PixelRatio
			);
			return std::string(preset.Name) + size;
		}

		// The preset list, one section per family. Returns whether a preset
		// was picked.
		bool PresetItems(DeviceEmulation &device) {
			bool picked = false;
			const auto presets = DevicePresets();
			DeviceFamily section = presets[0].Family;
			bool first = true;
			for (size_t index = 0; index < presets.size(); index++) {
				const DevicePreset &preset = presets[index];
				if (index > 0 && (first || preset.Family != section)) {
					ImGui::SeparatorText(std::string(DeviceFamilyName(preset.Family)).c_str());
					section = preset.Family;
					first = false;
				}
				const std::string label = PresetLabel(preset);
				if (ImGui::Selectable(label.c_str(), device.Preset == index)) {
					device.Select(index);
					picked = true;
				}
			}
			return picked;
		}

		// Rotation only means something for a device held in the hand.
		bool Rotatable(const DevicePreset &preset) {
			return preset.Family == DeviceFamily::Phone || preset.Family == DeviceFamily::Tablet;
		}

		void HelpLines(const DeviceEmulation &device) {
			const DevicePreset &preset = device.Selected();
			const bool headset = (device.Inputs & static_cast<uint8_t>(DeviceInput::Headset)) != 0;
			const bool pad = (device.Inputs & static_cast<uint8_t>(DeviceInput::Gamepad)) != 0;
			const bool touch = (device.Inputs & static_cast<uint8_t>(DeviceInput::Touch)) != 0;
			const bool mouse = (device.Inputs & static_cast<uint8_t>(DeviceInput::Mouse)) != 0;
			ImGui::TextUnformatted(std::string(preset.Name).c_str());
			if (touch && !mouse) {
				ImGui::TextUnformatted("Left drag: one finger. Ctrl left drag: pinch.");
			}
			if (headset) {
				for (const std::string_view line : HeadsetKeyHelp()) {
					ImGui::TextUnformatted(line.data(), line.data() + line.size());
				}
			}
			if (pad) {
				for (const std::string_view line : GamepadKeyHelp()) {
					ImGui::TextUnformatted(line.data(), line.data() + line.size());
				}
			}
		}

		// The options shared by the panel controls and the View menu.
		void OptionItems(DeviceEmulation &device) {
			const DevicePreset &preset = device.Selected();
			if (Rotatable(preset)) {
				ImGui::Checkbox("Landscape", &device.Rotated);
			}
			ImGui::Checkbox("Native resolution", &device.NativeResolution);
			ImGui::Checkbox("Guides", &device.ShowGuides);
			if (preset.Family == DeviceFamily::Headset) {
				ImGui::Checkbox("Stereo (both eyes)", &device.Stereo);
			}
			if (preset.Family == DeviceFamily::Headset && ImGui::Button("Recenter")) {
				device.Headset = HeadsetRig{};
			}
			ImGui::SeparatorText("Inputs the game sees");
			for (const InputToggle &toggle : INPUT_TOGGLES) {
				const uint8_t bit = static_cast<uint8_t>(toggle.Input);
				bool on = (device.Inputs & bit) != 0;
				if (ImGui::Checkbox(toggle.Label, &on)) {
					device.Inputs = static_cast<uint8_t>(on ? device.Inputs | bit : device.Inputs & ~bit);
				}
			}
			ImGui::SeparatorText("Controls");
			HelpLines(device);
		}

		ImVec2 At(glm::vec2 imageMin, float scale, float x, float y) {
			return ImVec2(imageMin.x + x * scale, imageMin.y + y * scale);
		}
	}

	GuiPreviewSettings &Editor::PanelPreview(size_t index) {
		ViewportState *viewport = ExtraAt(index);
		return viewport != nullptr ? viewport->GuiPreview : MainGuiPreview;
	}

	void Editor::DrawDeviceGuides(size_t index, glm::vec2 imageMin, glm::vec2 imageSize) {
		const DeviceEmulation &device = PanelPreview(index).Device;
		if (!device.Active() || !device.ShowGuides || imageSize.x <= 0.0f || imageSize.y <= 0.0f) {
			return;
		}
		const EmulatedDisplay display = ResolveEmulatedDisplay(device, imageSize.x, imageSize.y);
		const float scale = imageSize.x / display.Screen.Width;
		ImDrawList *draw = ImGui::GetWindowDrawList();

		const engine::gui::DisplayInsets &safe = display.Screen.SafeArea;
		if (safe.Left > 0.0f || safe.Top > 0.0f || safe.Right > 0.0f || safe.Bottom > 0.0f) {
			draw->AddRect(
				At(imageMin, scale, safe.Left, safe.Top),
				At(imageMin, scale, display.Screen.Width - safe.Right, display.Screen.Height - safe.Bottom),
				GUIDE
			);
		}
		if (display.TitleSafe.Width > 0.0f) {
			const DisplayRect &frame = display.TitleSafe;
			draw->AddRect(
				At(imageMin, scale, frame.X, frame.Y),
				At(imageMin, scale, frame.X + frame.Width, frame.Y + frame.Height),
				GUIDE
			);
		}
		if (display.Cutout.Width > 0.0f) {
			const DisplayRect &cut = display.Cutout;
			const float rounding =
				display.CutoutRounded ? std::min(cut.Width, cut.Height) * 0.5f * scale : 0.0f;
			draw->AddRectFilled(
				At(imageMin, scale, cut.X, cut.Y),
				At(imageMin, scale, cut.X + cut.Width, cut.Y + cut.Height),
				CUTOUT,
				rounding
			);
		}
		if (display.HomeIndicator.Width > 0.0f) {
			const DisplayRect &bar = display.HomeIndicator;
			draw->AddRectFilled(
				At(imageMin, scale, bar.X, bar.Y),
				At(imageMin, scale, bar.X + bar.Width, bar.Y + bar.Height),
				INDICATOR,
				bar.Height * 0.5f * scale
			);
		}
	}

	bool Editor::DrawDeviceControls(size_t index) {
		DeviceEmulation &device = PanelPreview(index).Device;
		bool capturesPointer = false;
		const auto capture = [&] {
			capturesPointer = capturesPointer || ImGui::IsItemHovered() || ImGui::IsItemActive();
		};

		ImGui::SetNextItemWidth(200.0f);
		const std::string current = PresetLabel(device.Selected());
		if (ImGui::BeginCombo("##device-preset", current.c_str(), ImGuiComboFlags_HeightLarge)) {
			capturesPointer = true;
			PresetItems(device);
			ImGui::EndCombo();
		}
		capture();
		if (device.Active()) {
			ImGui::SameLine();
			if (ImGui::Button("Device...")) {
				ImGui::OpenPopup("##device-options");
			}
			capture();
			if (ImGui::BeginPopup("##device-options")) {
				capturesPointer = true;
				OptionItems(device);
				ImGui::EndPopup();
			}
		}
		return capturesPointer;
	}

	void Editor::EmulateTouch(size_t index, bool owns) {
		DeviceEmulation &device = PanelPreview(index).Device;
		const bool touch =
			device.Active() && device.Offers(DeviceInput::Touch) && !device.Offers(DeviceInput::Mouse);
		const bool drawn = index < Overlays.size() && Overlays[index].Drawn && Overlays[index].Width > 0.0f;
		if (!touch || !drawn) {
			// Nothing to place a finger on: lift whatever is held.
			owns = false;
		}

		std::optional<glm::vec2> point;
		glm::vec2 canvas{1.0f};
		if (drawn) {
			const OverlaySlot &slot = Overlays[index];
			const EmulatedDisplay display = ResolveEmulatedDisplay(device, slot.Width, slot.Height);
			canvas = glm::vec2{display.Screen.Width, display.Screen.Height};
			const ImVec2 mouse = ImGui::GetIO().MousePos;
			point = PanelToDevice(
				display, DisplayRect{slot.X, slot.Y, slot.Width, slot.Height}, glm::vec2{mouse.x, mouse.y}
			);
		}

		const bool held = owns && ImGui::IsMouseDown(ImGuiMouseButton_Left);
		const std::vector<EmulatedFinger> fingers =
			StepTouchDrag(device.Touch, held, ImGui::GetIO().KeyCtrl, held ? point : std::nullopt);
		if (fingers.empty()) {
			return;
		}

		// Positions are normalized against the device canvas, so the world's
		// touches land in the same logical pixels its interface is laid out in.
		engine::input::Translator &translator = PlayedInput->Translator;
		translator.SetTouchSurface(engine::core::Vector2{canvas.x, canvas.y});
		for (const EmulatedFinger &finger : fingers) {
			SDL_Event event{};
			switch (finger.Kind) {
			case EmulatedFinger::Phase::Down:
				event.type = SDL_EVENT_FINGER_DOWN;
				break;
			case EmulatedFinger::Phase::Move:
				event.type = SDL_EVENT_FINGER_MOTION;
				break;
			case EmulatedFinger::Phase::Up:
				event.type = SDL_EVENT_FINGER_UP;
				break;
			}
			event.tfinger.timestamp = SDL_GetTicksNS();
			event.tfinger.touchID = EMULATED_TOUCH_DEVICE;
			event.tfinger.fingerID = EMULATED_FINGER_BASE + finger.Id;
			event.tfinger.x = finger.Position.x / canvas.x;
			event.tfinger.y = finger.Position.y / canvas.y;
			event.tfinger.pressure = finger.Kind == EmulatedFinger::Phase::Up ? 0.0f : 1.0f;
			(void)translator.HandleSyntheticEvent(event);
		}
	}

	void Editor::DrawDeviceMenu() {
		const size_t index = FocusedIsViewport ? FocusedViewport : 0;
		DeviceEmulation &device = PanelPreview(index).Device;
		if (!ImGui::BeginMenu("Device")) {
			return;
		}
		PresetItems(device);
		if (device.Active()) {
			ImGui::Separator();
			OptionItems(device);
		}
		ImGui::EndMenu();
	}
}
