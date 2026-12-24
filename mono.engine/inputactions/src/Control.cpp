#include "Text.hpp"

#include <engine/inputactions/Control.hpp>

#include <algorithm>
#include <array>
#include <unordered_map>
#include <vector>

namespace engine::inputactions {

	namespace {
		using scene::KeyCode;

		constexpr uint32_t VIRTUAL_BIT = 0x80000000u;
		constexpr std::string_view VIRTUAL_PREFIX = "virtual/";
		constexpr size_t KEY_COUNT = static_cast<size_t>(KeyCode::KeyboardCount);

		constexpr std::array<std::string_view, static_cast<size_t>(DeviceKind::Count)> DEVICE_NAMES{
			"Keyboard", "Mouse", "Touch", "Gamepad", "Joystick", "Pen", "Virtual"
		};

		std::string Lowered(std::string_view text) {
			std::string lowered(text);
			for (char &character : lowered) {
				if (character >= 'A' && character <= 'Z')
					character = static_cast<char>(character - 'A' + 'a');
			}
			return lowered;
		}

		// "LeftShift" to "Left Shift", and the digits to what the key says.
		std::string KeyDisplay(KeyCode key) {
			if (key >= KeyCode::Zero && key <= KeyCode::Nine)
				return std::string(
					1, static_cast<char>('0' + (static_cast<int>(key) - static_cast<int>(KeyCode::Zero)))
				);
			const std::string_view name = scene::Describe(key);
			std::string display;
			for (size_t index = 0; index < name.size(); index++) {
				const bool upper = name[index] >= 'A' && name[index] <= 'Z';
				if (upper && index > 0 && !(name[index - 1] >= 'A' && name[index - 1] <= 'Z'))
					display.push_back(' ');
				display.push_back(name[index]);
			}
			return display;
		}

		struct Catalogue {
			std::vector<ControlDescription> Rows;
			std::unordered_map<std::string, uint32_t> ByPath;
			size_t FirstKey = 0;
			size_t FirstScancode = 0;
			size_t FirstPointer = 0;
			size_t FirstPad = 0;
			size_t FirstPen = 0;

			void
			Add(DeviceKind device,
				std::string path,
				std::string display,
				ValueKind kind,
				ControlStorage storage,
				size_t index) {
				ByPath.emplace(path, static_cast<uint32_t>(Rows.size()));
				Rows.push_back(
					{std::move(path), std::move(display), device, kind, storage, static_cast<uint8_t>(index)}
				);
			}

			// A two-axis control and its two halves.
			void AddPair(
				DeviceKind device,
				const std::string &path,
				const std::string &display,
				bool relative,
				size_t index
			) {
				const auto one = relative ? ControlStorage::Relative : ControlStorage::Analog;
				const auto two = relative ? ControlStorage::RelativePair : ControlStorage::AnalogPair;
				Add(device, path, display, ValueKind::Vector2, two, index);
				Add(device, path + "/x", display + " X", ValueKind::Scalar, one, index);
				Add(device, path + "/y", display + " Y", ValueKind::Scalar, one, index + 1);
			}

			Catalogue() {
				using enum DeviceKind;
				FirstKey = Rows.size();
				for (size_t key = 1; key < KEY_COUNT; key++)
					Add(Keyboard,
						"keyboard/" + Lowered(scene::Describe(static_cast<KeyCode>(key))),
						KeyDisplay(static_cast<KeyCode>(key)),
						ValueKind::Boolean,
						ControlStorage::Digital,
						key);
				FirstScancode = Rows.size();
				for (size_t key = 1; key < KEY_COUNT; key++)
					Add(Keyboard,
						"keyboard/scancode/" + Lowered(scene::Describe(static_cast<KeyCode>(key))),
						KeyDisplay(static_cast<KeyCode>(key)),
						ValueKind::Boolean,
						ControlStorage::Digital,
						KEY_COUNT + key);

				struct Named {
					std::string_view Path;
					std::string_view Display;
				};
				FirstPointer = Rows.size();
				constexpr std::array<Named, static_cast<size_t>(PointerButton::Count)> POINTER{{
					{"primary", "Left Mouse"},
					{"secondary", "Right Mouse"},
					{"middle", "Middle Mouse"},
					{"back", "Mouse Back"},
					{"forward", "Mouse Forward"},
				}};
				for (size_t button = 0; button < POINTER.size(); button++)
					Add(Mouse,
						"mouse/button/" + std::string(POINTER[button].Path),
						std::string(POINTER[button].Display),
						ValueKind::Boolean,
						ControlStorage::Digital,
						button);
				AddPair(Mouse, "mouse/position", "Mouse Position", false, 0);
				AddPair(Mouse, "mouse/delta", "Mouse", true, 0);
				AddPair(Mouse, "mouse/wheel", "Mouse Wheel", true, 2);

				Add(Touch, "touch/primary/contact", "Touch", ValueKind::Boolean, ControlStorage::Digital, 0);
				AddPair(Touch, "touch/primary/position", "Touch Position", false, 0);
				AddPair(Touch, "touch/primary/delta", "Touch Drag", true, 0);
				Add(Touch, "touch/count", "Touches", ValueKind::Scalar, ControlStorage::Analog, 2);
				// What a finger does that has no control of the screen. See `TouchSurface`.
				constexpr std::array<Named, 6> GESTURES{{
					{"tap", "Tap"},
					{"hold", "Touch and Hold"},
					{"swipe/left", "Swipe Left"},
					{"swipe/right", "Swipe Right"},
					{"swipe/up", "Swipe Up"},
					{"swipe/down", "Swipe Down"},
				}};
				for (size_t gesture = 0; gesture < GESTURES.size(); gesture++)
					Add(Touch,
						"touch/" + std::string(GESTURES[gesture].Path),
						std::string(GESTURES[gesture].Display),
						ValueKind::Boolean,
						ControlStorage::Digital,
						gesture + 1);
				AddPair(Touch, "touch/point", "Finger Position", false, 3);
				AddPair(Touch, "touch/drag", "Drag", true, 2);
				AddPair(Touch, "touch/pan", "Two-Finger Drag", true, 4);
				Add(Touch, "touch/pinch", "Pinch", ValueKind::Scalar, ControlStorage::Relative, 6);
				Add(Touch, "touch/rotate", "Two-Finger Turn", ValueKind::Scalar, ControlStorage::Relative, 7);

				// In `scene::ControllerButton` order.
				FirstPad = Rows.size();
				constexpr std::array<Named, static_cast<size_t>(scene::ControllerButton::Count)> PAD{{
					{"button/south", "Pad South"},
					{"button/east", "Pad East"},
					{"button/west", "Pad West"},
					{"button/north", "Pad North"},
					{"button/leftshoulder", "Left Shoulder"},
					{"button/rightshoulder", "Right Shoulder"},
					{"button/lefttrigger", "Left Trigger Click"},
					{"button/righttrigger", "Right Trigger Click"},
					{"button/leftstick", "Left Stick Click"},
					{"button/rightstick", "Right Stick Click"},
					{"button/start", "Start"},
					{"button/select", "Select"},
					{"dpad/up", "D-Pad Up"},
					{"dpad/down", "D-Pad Down"},
					{"dpad/left", "D-Pad Left"},
					{"dpad/right", "D-Pad Right"},
				}};
				for (size_t button = 0; button < PAD.size(); button++)
					Add(Gamepad,
						"gamepad/" + std::string(PAD[button].Path),
						std::string(PAD[button].Display),
						ValueKind::Boolean,
						ControlStorage::Digital,
						button);
				AddPair(Gamepad, "gamepad/stick/left", "Left Stick", false, 0);
				AddPair(Gamepad, "gamepad/stick/right", "Right Stick", false, 2);
				Add(Gamepad,
					"gamepad/trigger/left",
					"Left Trigger",
					ValueKind::Scalar,
					ControlStorage::Analog,
					4);
				Add(Gamepad,
					"gamepad/trigger/right",
					"Right Trigger",
					ValueKind::Scalar,
					ControlStorage::Analog,
					5);

				for (size_t button = 0; button < MAXIMUM_JOYSTICK_BUTTONS; button++)
					Add(Joystick,
						"joystick/button/" + std::to_string(button),
						"Joystick Button " + std::to_string(button),
						ValueKind::Boolean,
						ControlStorage::Digital,
						button);
				for (size_t axis = 0; axis < MAXIMUM_JOYSTICK_AXES; axis++)
					Add(Joystick,
						"joystick/axis/" + std::to_string(axis),
						"Joystick Axis " + std::to_string(axis),
						ValueKind::Scalar,
						ControlStorage::Analog,
						axis);
				for (size_t hat = 0; hat < MAXIMUM_JOYSTICK_HATS; hat++)
					Add(Joystick,
						"joystick/hat/" + std::to_string(hat),
						"Joystick Hat " + std::to_string(hat),
						ValueKind::Vector2,
						ControlStorage::AnalogPair,
						MAXIMUM_JOYSTICK_AXES + hat * 2);

				// In `PenButton` order.
				FirstPen = Rows.size();
				Add(Pen, "pen/tip", "Pen Tip", ValueKind::Boolean, ControlStorage::Digital, 0);
				Add(Pen, "pen/eraser", "Pen Eraser", ValueKind::Boolean, ControlStorage::Digital, 1);
				for (size_t button = 1; button <= 5; button++)
					Add(Pen,
						"pen/button/" + std::to_string(button),
						"Pen Button " + std::to_string(button),
						ValueKind::Boolean,
						ControlStorage::Digital,
						button + 1);
				Add(Pen, "pen/near", "Pen Near", ValueKind::Boolean, ControlStorage::Digital, 7);
				AddPair(Pen, "pen/position", "Pen Position", false, 0);
				AddPair(Pen, "pen/delta", "Pen", true, 0);
				Add(Pen, "pen/pressure", "Pen Pressure", ValueKind::Scalar, ControlStorage::Analog, 2);
				AddPair(Pen, "pen/tilt", "Pen Tilt", false, 3);
				Add(Pen, "pen/rotation", "Pen Rotation", ValueKind::Scalar, ControlStorage::Analog, 5);
				Add(Pen, "pen/distance", "Pen Distance", ValueKind::Scalar, ControlStorage::Analog, 6);
				Add(Pen, "pen/slider", "Pen Slider", ValueKind::Scalar, ControlStorage::Analog, 7);
				Add(Pen, "pen/squeeze", "Pen Squeeze", ValueKind::Scalar, ControlStorage::Analog, 8);
			}
		};

		const Catalogue &TheCatalogue() {
			static const Catalogue CATALOGUE;
			return CATALOGUE;
		}

		ControlId RowId(size_t row) {
			return {static_cast<uint32_t>(row) + 1};
		}
	}

	std::string_view Describe(DeviceKind kind) {
		const auto index = static_cast<size_t>(kind);
		return index < DEVICE_NAMES.size() ? DEVICE_NAMES[index] : std::string_view{};
	}

	DeviceKind DeviceKindFromName(std::string_view name) {
		const auto found = std::ranges::find(DEVICE_NAMES, name);
		return static_cast<DeviceKind>(found - DEVICE_NAMES.begin());
	}

	bool IsValidName(std::string_view name) {
		if (name.empty() || name.size() > MAXIMUM_NAME_BYTES || !IsUtf8(name)) return false;
		return std::ranges::none_of(name, [](unsigned char character) {
			return character < 0x20 || character == 0x7f || character == '/';
		});
	}

	ControlId VirtualControl(std::string_view definition, std::string_view instance, std::string_view field) {
		if (!IsValidName(definition) || !IsValidName(instance) || !IsValidName(field)) return {};
		std::string path(VIRTUAL_PREFIX);
		path.append(definition).append("/").append(instance).append("/").append(field);
		return {core::Name(path).Id() | VIRTUAL_BIT};
	}

	ControlId FindControl(std::string_view path) {
		if (path.empty() || path.size() > MAXIMUM_PATH_BYTES) return {};
		if (path.starts_with(VIRTUAL_PREFIX)) {
			std::array<std::string_view, 3> parts;
			std::string_view rest = path.substr(VIRTUAL_PREFIX.size());
			for (size_t part = 0; part < parts.size(); part++) {
				const size_t slash = rest.find('/');
				const bool last = part + 1 == parts.size();
				if ((slash == std::string_view::npos) != last) return {};
				parts[part] = rest.substr(0, slash);
				if (!last) rest.remove_prefix(slash + 1);
			}
			return VirtualControl(parts[0], parts[1], parts[2]);
		}
		const Catalogue &catalogue = TheCatalogue();
		const auto found = catalogue.ByPath.find(Lowered(path));
		return found == catalogue.ByPath.end() ? ControlId{} : RowId(found->second);
	}

	const ControlDescription *DescriptionOf(ControlId control) {
		if (!control.IsValid() || control.IsVirtual()) return nullptr;
		const auto &rows = TheCatalogue().Rows;
		return control.Value <= rows.size() ? &rows[control.Value - 1] : nullptr;
	}

	std::string PathOf(ControlId control) {
		if (control.IsVirtual()) return std::string(core::Name::FromId(control.Value & ~VIRTUAL_BIT).Text());
		const ControlDescription *row = DescriptionOf(control);
		return row == nullptr ? std::string() : row->Path;
	}

	std::span<const ControlDescription> Controls() {
		return TheCatalogue().Rows;
	}

	ControlId ControlAt(size_t index) {
		return index < TheCatalogue().Rows.size() ? RowId(index) : ControlId{};
	}

	std::string DisplayOf(ControlId control) {
		if (const ControlDescription *row = DescriptionOf(control); row != nullptr) return row->Display;
		const std::string path = PathOf(control);
		if (path.empty()) return path;
		const size_t field = path.rfind('/');
		const size_t instance = path.rfind('/', field - 1);
		return path.substr(instance + 1, field - instance - 1) + " " + path.substr(field + 1);
	}

	ControlId KeyControl(KeyCode key) {
		const auto index = static_cast<size_t>(key);
		return index == 0 || index >= KEY_COUNT ? ControlId{} : RowId(TheCatalogue().FirstKey + index - 1);
	}

	ControlId ScancodeControl(KeyCode key) {
		const auto index = static_cast<size_t>(key);
		return index == 0 || index >= KEY_COUNT ? ControlId{}
												: RowId(TheCatalogue().FirstScancode + index - 1);
	}

	ControlId PointerControl(PointerButton button) {
		return button >= PointerButton::Count
				   ? ControlId{}
				   : RowId(TheCatalogue().FirstPointer + static_cast<size_t>(button));
	}

	ControlId GamepadControl(scene::ControllerButton button) {
		return button >= scene::ControllerButton::Count
				   ? ControlId{}
				   : RowId(TheCatalogue().FirstPad + static_cast<size_t>(button));
	}

	ControlId PenControl(PenButton button) {
		return button >= PenButton::Count ? ControlId{}
										  : RowId(TheCatalogue().FirstPen + static_cast<size_t>(button));
	}
}
