#include <client/EmulatedDevice.hpp>
#include <optional>

namespace client {

	namespace {
		using engine::scene::DeviceFamily;
		using engine::scene::DeviceInput;

		// The mouse's fingers sit apart from those of `emulate_touch` and of a
		// real screen.
		constexpr SDL_FingerID MOUSE_FINGER_BASE = 0x5EED0000;

		bool Turns(const DevicePreset &preset) {
			return preset.Family == DeviceFamily::Phone || preset.Family == DeviceFamily::Tablet;
		}
	}

	const DevicePreset &EmulatedDevice::Selected() const {
		return DevicePresets()[Preset];
	}

	bool EmulatedDevice::Active() const {
		return Selected().Emulates();
	}

	bool EmulatedDevice::Offers(DeviceInput input) const {
		return !Active() || (Selected().Inputs & static_cast<uint8_t>(input)) != 0;
	}

	glm::vec2 EmulatedDevice::Size() const {
		const DevicePreset &preset = Selected();
		return Landscape ? glm::vec2{preset.Height, preset.Width} : glm::vec2{preset.Width, preset.Height};
	}

	engine::gui::DisplayInsets EmulatedDevice::SafeArea(float width, float height) const {
		const DevicePreset &preset = Selected();
		const bool native = (width > height) == (preset.Width > preset.Height);
		return native ? preset.Safe : preset.SafeRotated;
	}

	engine::scene::DeviceProfile EmulatedDevice::Profile() const {
		engine::scene::DeviceProfile profile;
		profile.Family = Selected().Family;
		profile.Inputs = Selected().Inputs;
		profile.TenFoot = Selected().TenFoot;
		return profile;
	}

	bool EmulatedDevice::Select(std::string_view id, bool landscape, std::string &failure) {
		const std::optional<size_t> found = FindDevicePreset(id);
		if (!found.has_value()) {
			failure = "no device preset '" + std::string(id) + "'; one of";
			for (const DevicePreset &preset : DevicePresets())
				failure += " " + std::string(preset.Id);
			return false;
		}
		const DevicePreset &preset = DevicePresets()[*found];
		if (preset.Family == DeviceFamily::Headset) {
			failure =
				"the client has no tracked pose for '" + std::string(id) + "'; Studio emulates headsets";
			return false;
		}
		Preset = *found;
		Landscape = landscape && Turns(preset);
		return true;
	}

	bool EmulatedDevice::Take(
		const SDL_Event &event, float width, float height, bool typing, std::vector<SDL_Event> &fingers
	) {
		if (!Active()) return false;

		std::optional<glm::vec2> point;
		bool pinch = false;
		switch (event.type) {
		case SDL_EVENT_KEY_DOWN:
		case SDL_EVENT_KEY_UP:
			return !Offers(DeviceInput::Keyboard) && !typing;
		case SDL_EVENT_FINGER_DOWN:
		case SDL_EVENT_FINGER_MOTION:
		case SDL_EVENT_FINGER_UP:
		case SDL_EVENT_FINGER_CANCELED:
			return !Offers(DeviceInput::Touch);
		case SDL_EVENT_MOUSE_MOTION:
			point = glm::vec2{event.motion.x, event.motion.y};
			break;
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP:
			point = glm::vec2{event.button.x, event.button.y};
			if (event.button.button == SDL_BUTTON_LEFT) {
				MouseHeld = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
				pinch = MouseHeld && (SDL_GetModState() & SDL_KMOD_CTRL) != 0;
			}
			break;
		case SDL_EVENT_MOUSE_WHEEL:
			return !Offers(DeviceInput::Mouse);
		case SDL_EVENT_WINDOW_FOCUS_LOST:
			MouseHeld = false;
			break;
		default:
			return false;
		}
		const bool mouse = point.has_value();
		if (Offers(DeviceInput::Mouse)) return false;
		if (!Offers(DeviceInput::Touch) || width <= 0.0f || height <= 0.0f) return mouse;

		for (const EmulatedFinger &finger : StepTouchDrag(Mouse, MouseHeld, pinch, point)) {
			SDL_Event touch{};
			touch.type = finger.Kind == EmulatedFinger::Phase::Down ? SDL_EVENT_FINGER_DOWN
						 : finger.Kind == EmulatedFinger::Phase::Up ? SDL_EVENT_FINGER_UP
																	: SDL_EVENT_FINGER_MOTION;
			touch.common.timestamp = event.common.timestamp;
			touch.tfinger.touchID = 1;
			touch.tfinger.fingerID = MOUSE_FINGER_BASE + finger.Id;
			touch.tfinger.x = finger.Position.x / width;
			touch.tfinger.y = finger.Position.y / height;
			touch.tfinger.pressure = finger.Kind == EmulatedFinger::Phase::Up ? 0.0f : 1.0f;
			fingers.push_back(touch);
		}
		return mouse;
	}
}
