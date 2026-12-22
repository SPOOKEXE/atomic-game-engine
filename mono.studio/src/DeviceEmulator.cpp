#include <engine/scene/characters/Input.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <studio/DeviceEmulator.hpp>

namespace studio {

	namespace {
		using engine::scene::ControllerAxis;
		using engine::scene::ControllerButton;
		using engine::scene::DeviceInput;
		using engine::scene::KeyCode;

		constexpr std::array<std::string_view, 10> GAMEPAD_HELP{{
			"W A S D: left stick",
			"Arrows or right drag: right stick",
			"Space: A   F: B   R: X   T: Y",
			"Q: L1   E: R1",
			"Z: L2   C: R2",
			"Left Shift: L3   V: R3",
			"I K J L: d-pad",
			"Return: Start   Tab: Select",
			"A connected pad is used instead",
			"Keyboard is passed through only when ticked",
		}};

		constexpr std::array<std::string_view, 4> HEADSET_HELP{{
			"Right drag: turn head",
			"Ctrl drag: right hand, wheel pushes it",
			"Ctrl Shift drag: left hand, wheel pushes it",
			"Pad keys as for a console",
		}};

		// Radians of head turn per display pixel of mouse motion.
		constexpr float HEAD_TURN_PER_PIXEL = 0.004f;
		// Studs of hand travel per display pixel and per wheel notch.
		constexpr float HAND_TRAVEL_PER_PIXEL = 0.01f;
		constexpr float HAND_TRAVEL_PER_NOTCH = 0.25f;
		// How far a hand may move from the head, in studs.
		constexpr float HAND_REACH = 4.0f;
		// Head pitch stops short of straight up and down.
		constexpr float PITCH_LIMIT = 1.45f;

		// A quarter turn that puts the native top edge on the left: the phone
		// held with its top to the player's left, which is how a landscape game
		// is usually played. A centred rectangle stays centred.
		DisplayRect Rotate(DisplayRect rect) {
			return DisplayRect{rect.Y, rect.X, rect.Height, rect.Width};
		}

		float Axis(const engine::scene::InputState &keys, KeyCode negative, KeyCode positive) {
			return (keys.Down.Has(positive) ? 1.0f : 0.0f) - (keys.Down.Has(negative) ? 1.0f : 0.0f);
		}

		glm::vec2 Stick(float x, float y) {
			glm::vec2 stick{x, y};
			const float length = glm::length(stick);
			return length > 1.0f ? stick / length : stick;
		}

		void SetAxis(engine::scene::ControllerSlot &slot, ControllerAxis axis, float value) {
			slot.Axes[static_cast<size_t>(axis)] = value;
		}
	}

	void StepHeadsetRig(HeadsetRig &rig, HeadsetTarget target, glm::vec2 delta, float wheel) {
		switch (target) {
		case HeadsetTarget::None:
			return;
		case HeadsetTarget::Head:
			rig.Yaw -= delta.x * HEAD_TURN_PER_PIXEL;
			rig.Pitch = std::clamp(rig.Pitch - delta.y * HEAD_TURN_PER_PIXEL, -PITCH_LIMIT, PITCH_LIMIT);
			return;
		case HeadsetTarget::LeftHand:
		case HeadsetTarget::RightHand: {
			engine::core::Vector3 &hand = target == HeadsetTarget::LeftHand ? rig.LeftHand : rig.RightHand;
			hand.X += delta.x * HAND_TRAVEL_PER_PIXEL;
			hand.Y -= delta.y * HAND_TRAVEL_PER_PIXEL;
			hand.Z -= wheel * HAND_TRAVEL_PER_NOTCH;
			const glm::vec3 offset{hand.X, hand.Y, hand.Z};
			const float length = glm::length(offset);
			if (length > HAND_REACH) {
				const glm::vec3 clamped = offset * (HAND_REACH / length);
				hand = engine::core::Vector3{clamped.x, clamped.y, clamped.z};
			}
			return;
		}
		}
	}

	void WriteHeadset(const HeadsetRig &rig, engine::scene::HeadsetState &state) {
		using engine::core::CFrame;
		using engine::core::Vector3;
		using engine::scene::UserCFrame;

		state.Roll();
		const glm::quat yaw = glm::angleAxis(rig.Yaw, glm::vec3{0.0f, 1.0f, 0.0f});
		const glm::quat head = yaw * glm::angleAxis(rig.Pitch, glm::vec3{1.0f, 0.0f, 0.0f});
		const auto hand = [&](const Vector3 &offset) {
			const glm::vec3 turned = yaw * glm::vec3{offset.X, offset.Y, offset.Z};
			return CFrame(Vector3{turned.x, turned.y, turned.z}, yaw);
		};

		state.Poses[static_cast<size_t>(UserCFrame::Head)] = CFrame(Vector3{0.0f, 0.0f, 0.0f}, head);
		state.Poses[static_cast<size_t>(UserCFrame::LeftHand)] = hand(rig.LeftHand);
		state.Poses[static_cast<size_t>(UserCFrame::RightHand)] = hand(rig.RightHand);
		state.Poses[static_cast<size_t>(UserCFrame::Floor)] = CFrame(Vector3{0.0f, -rig.HeadHeight, 0.0f});
		for (bool &tracked : state.Tracked) {
			tracked = true;
		}
	}

	const DevicePreset &DeviceEmulation::Selected() const {
		return DevicePresets()[Preset < DevicePresets().size() ? Preset : 0];
	}

	bool DeviceEmulation::Active() const {
		return Selected().Emulates();
	}

	void DeviceEmulation::Select(size_t preset) {
		Preset = preset < DevicePresets().size() ? preset : 0;
		Inputs = Selected().Inputs;
		Rotated = false;
		Headset = HeadsetRig{};
		Pad = {};
	}

	void DeviceEmulation::Follow(const DeviceEmulation &other) {
		Select(other.Preset);
		Rotated = other.Rotated;
		Inputs = other.Inputs;
		NativeResolution = other.NativeResolution;
		ShowGuides = other.ShowGuides;
		Stereo = other.Stereo;
		Touch = {};
	}

	bool DeviceEmulation::StereoActive() const {
		return Stereo && Active() && Offers(DeviceInput::Headset);
	}

	EyePair EyeFrames(const engine::core::CFrame &head, float separation) {
		const glm::vec3 right = head.Rotation() * glm::vec3{0.5f * separation, 0.0f, 0.0f};
		const engine::core::Vector3 offset{right.x, right.y, right.z};
		EyePair eyes;
		eyes.Left = engine::core::CFrame(head.Position - offset, head.Rotation());
		eyes.Right = engine::core::CFrame(head.Position + offset, head.Rotation());
		return eyes;
	}

	size_t RightEyeSlot(size_t viewport) {
		return STEREO_SLOT_BASE + viewport;
	}

	bool DeviceEmulation::Offers(DeviceInput input) const {
		return !Active() || (Inputs & static_cast<uint8_t>(input)) != 0;
	}

	EmulatedDisplay ResolveEmulatedDisplay(
		const DeviceEmulation &emulation,
		float panelWidth,
		float panelHeight,
		float interfaceScale,
		float textScale
	) {
		EmulatedDisplay display;
		display.Screen.InterfaceScale = std::max(0.1f, interfaceScale);
		display.Screen.TextScale = std::max(0.1f, textScale);
		const float panelW = std::max(panelWidth, 1.0f);
		const float panelH = std::max(panelHeight, 1.0f);

		const DevicePreset &preset = emulation.Selected();
		if (!preset.Emulates()) {
			display.Screen.Width = panelW;
			display.Screen.Height = panelH;
			display.PixelWidth = static_cast<uint32_t>(std::lround(panelW));
			display.PixelHeight = static_cast<uint32_t>(std::lround(panelH));
			display.Screen.Orientation = panelW >= panelH ? engine::gui::DisplayOrientation::Landscape
														  : engine::gui::DisplayOrientation::Portrait;
			return display;
		}

		const bool rotated = emulation.Rotated;
		const float width = rotated ? preset.Height : preset.Width;
		const float height = rotated ? preset.Width : preset.Height;
		display.Screen.Width = width;
		display.Screen.Height = height;
		display.Screen.DevicePixelRatio = preset.PixelRatio;
		display.Screen.FramebufferScale = preset.PixelRatio;
		display.Screen.Orientation = width >= height ? engine::gui::DisplayOrientation::Landscape
													 : engine::gui::DisplayOrientation::Portrait;
		display.Screen.SafeArea = rotated ? preset.SafeRotated : preset.Safe;

		// The picture: the device's physical pixels, or its aspect at the
		// panel's own pixel density so emulating costs nothing extra.
		if (emulation.NativeResolution) {
			display.PixelWidth = static_cast<uint32_t>(std::lround(width * preset.PixelRatio));
			display.PixelHeight = static_cast<uint32_t>(std::lround(height * preset.PixelRatio));
		} else {
			// A stereo headset shows two eyes, so each gets half the panel.
			const float eyeW = emulation.StereoActive() ? panelW * 0.5f : panelW;
			const float scale = std::min(eyeW / width, panelH / height);
			display.PixelWidth = std::max(1u, static_cast<uint32_t>(std::lround(width * scale)));
			display.PixelHeight = std::max(1u, static_cast<uint32_t>(std::lround(height * scale)));
		}

		if (preset.Cutout.Width > 0.0f) {
			const DisplayRect native{
				(preset.Width - preset.Cutout.Width) * 0.5f,
				preset.Cutout.Inset,
				preset.Cutout.Width,
				preset.Cutout.Height,
			};
			display.Cutout = rotated ? Rotate(native) : native;
			display.CutoutRounded = preset.Cutout.Rounded;
		}
		if (preset.HomeIndicator) {
			// The bar sits on whichever edge is at the bottom as held.
			const float barWidth = std::min(134.0f, width * 0.4f);
			display.HomeIndicator = DisplayRect{(width - barWidth) * 0.5f, height - 13.0f, barWidth, 5.0f};
		}
		if (preset.TenFoot) {
			display.TitleSafe = DisplayRect{width * 0.05f, height * 0.05f, width * 0.9f, height * 0.9f};
		}
		if (preset.FieldOfView > 0.0f) {
			display.FieldOfViewRadians = glm::radians(preset.FieldOfView);
		}
		return display;
	}

	engine::scene::DeviceProfile DeviceProfileFor(const DeviceEmulation &emulation) {
		const DevicePreset &preset = emulation.Selected();
		engine::scene::DeviceProfile profile;
		profile.Family = preset.Family;
		profile.Inputs = emulation.Inputs;
		profile.TenFoot = preset.TenFoot;
		return profile;
	}

	void EmulateGamepad(
		const engine::scene::InputState &keys, glm::vec2 look, engine::scene::ControllerSlot &slot
	) {
		slot.PreviousButtons = slot.Buttons;
		slot.PreviousConnected = slot.Connected;
		std::copy(std::begin(slot.Axes), std::end(slot.Axes), std::begin(slot.PreviousAxes));

		slot.Connected = true;
		slot.Mapped = true;

		// SDL's stick convention, which `input::Translator` keeps: positive Y
		// is down, so W is a negative left Y.
		const glm::vec2 left = Stick(Axis(keys, KeyCode::A, KeyCode::D), Axis(keys, KeyCode::W, KeyCode::S));
		const glm::vec2 right = Stick(
			std::clamp(Axis(keys, KeyCode::Left, KeyCode::Right) + look.x, -1.0f, 1.0f),
			std::clamp(Axis(keys, KeyCode::Up, KeyCode::Down) + look.y, -1.0f, 1.0f)
		);
		SetAxis(slot, ControllerAxis::LeftX, left.x);
		SetAxis(slot, ControllerAxis::LeftY, left.y);
		SetAxis(slot, ControllerAxis::RightX, right.x);
		SetAxis(slot, ControllerAxis::RightY, right.y);
		SetAxis(slot, ControllerAxis::LeftTrigger, keys.Down.Has(KeyCode::Z) ? 1.0f : 0.0f);
		SetAxis(slot, ControllerAxis::RightTrigger, keys.Down.Has(KeyCode::C) ? 1.0f : 0.0f);

		constexpr std::array<std::pair<KeyCode, ControllerButton>, 16> BUTTONS{{
			{KeyCode::Space, ControllerButton::A},
			{KeyCode::F, ControllerButton::B},
			{KeyCode::R, ControllerButton::X},
			{KeyCode::T, ControllerButton::Y},
			{KeyCode::Q, ControllerButton::LeftShoulder},
			{KeyCode::E, ControllerButton::RightShoulder},
			{KeyCode::Z, ControllerButton::LeftTrigger},
			{KeyCode::C, ControllerButton::RightTrigger},
			{KeyCode::LeftShift, ControllerButton::LeftStick},
			{KeyCode::V, ControllerButton::RightStick},
			{KeyCode::Return, ControllerButton::Start},
			{KeyCode::Tab, ControllerButton::Select},
			{KeyCode::I, ControllerButton::DPadUp},
			{KeyCode::K, ControllerButton::DPadDown},
			{KeyCode::J, ControllerButton::DPadLeft},
			{KeyCode::L, ControllerButton::DPadRight},
		}};
		uint32_t buttons = 0;
		for (const auto &[key, button] : BUTTONS) {
			if (keys.Down.Has(key)) {
				buttons |= 1u << static_cast<uint8_t>(button);
			}
		}
		slot.Buttons = buttons;
	}

	std::span<const std::string_view> GamepadKeyHelp() {
		return GAMEPAD_HELP;
	}

	std::span<const std::string_view> HeadsetKeyHelp() {
		return HEADSET_HELP;
	}

	std::optional<glm::vec2>
	PanelToDevice(const EmulatedDisplay &display, DisplayRect image, glm::vec2 point) {
		if (image.Width <= 0.0f || image.Height <= 0.0f) {
			return std::nullopt;
		}
		const float u = (point.x - image.X) / image.Width;
		const float v = (point.y - image.Y) / image.Height;
		if (u < 0.0f || v < 0.0f || u > 1.0f || v > 1.0f) {
			return std::nullopt;
		}
		return glm::vec2{u * display.Screen.Width, v * display.Screen.Height};
	}
}
