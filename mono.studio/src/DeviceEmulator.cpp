#include <engine/scene/characters/Input.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <studio/DeviceEmulator.hpp>

namespace studio {

	namespace {
		using engine::gui::DisplayInsets;
		using engine::scene::ControllerAxis;
		using engine::scene::ControllerButton;
		using engine::scene::DeviceFamily;
		using engine::scene::DeviceInput;
		using engine::scene::KeyCode;

		constexpr uint8_t Bits(DeviceInput a) {
			return static_cast<uint8_t>(a);
		}
		constexpr uint8_t Bits(DeviceInput a, DeviceInput b) {
			return static_cast<uint8_t>(static_cast<uint8_t>(a) | static_cast<uint8_t>(b));
		}

		constexpr uint8_t TOUCH = Bits(DeviceInput::Touch);
		constexpr uint8_t PAD = Bits(DeviceInput::Gamepad);
		constexpr uint8_t PAD_TOUCH = Bits(DeviceInput::Gamepad, DeviceInput::Touch);
		constexpr uint8_t HEADSET = Bits(DeviceInput::Headset, DeviceInput::Gamepad);
		constexpr uint8_t DESKTOP = engine::scene::DESKTOP_INPUTS;

		// Logical sizes, pixel ratios and insets are those the platforms report
		// for a current device of each class. The names say the class rather
		// than a product, so the list stays true as products change.
		//
		// The television presets have no safe-area inset: a modern console
		// reports none. The title-safe frame is a guide, drawn at 90%.
		constexpr std::array<DevicePreset, 22> PRESETS{{
			{.Id = "panel", .Name = "Viewport", .Family = DeviceFamily::Desktop, .Inputs = DESKTOP},

			{.Id = "phone-island",
			 .Name = "Phone 6.1\" (island)",
			 .Family = DeviceFamily::Phone,
			 .Inputs = TOUCH,
			 .Width = 393.0f,
			 .Height = 852.0f,
			 .PixelRatio = 3.0f,
			 .Safe = DisplayInsets{0.0f, 59.0f, 0.0f, 34.0f},
			 .SafeRotated = DisplayInsets{59.0f, 0.0f, 59.0f, 21.0f},
			 .Cutout = {.Width = 126.0f, .Height = 37.0f, .Inset = 11.0f, .Rounded = true},
			 .HomeIndicator = true},
			{.Id = "phone-island-large",
			 .Name = "Phone 6.7\" (island)",
			 .Family = DeviceFamily::Phone,
			 .Inputs = TOUCH,
			 .Width = 430.0f,
			 .Height = 932.0f,
			 .PixelRatio = 3.0f,
			 .Safe = DisplayInsets{0.0f, 59.0f, 0.0f, 34.0f},
			 .SafeRotated = DisplayInsets{59.0f, 0.0f, 59.0f, 21.0f},
			 .Cutout = {.Width = 126.0f, .Height = 37.0f, .Inset = 11.0f, .Rounded = true},
			 .HomeIndicator = true},
			{.Id = "phone-notch",
			 .Name = "Phone 6.1\" (notch)",
			 .Family = DeviceFamily::Phone,
			 .Inputs = TOUCH,
			 .Width = 390.0f,
			 .Height = 844.0f,
			 .PixelRatio = 3.0f,
			 .Safe = DisplayInsets{0.0f, 47.0f, 0.0f, 34.0f},
			 .SafeRotated = DisplayInsets{47.0f, 0.0f, 47.0f, 21.0f},
			 .Cutout = {.Width = 162.0f, .Height = 32.0f, .Inset = 0.0f, .Rounded = false},
			 .HomeIndicator = true},
			{.Id = "phone-compact",
			 .Name = "Phone 4.7\" (home button)",
			 .Family = DeviceFamily::Phone,
			 .Inputs = TOUCH,
			 .Width = 375.0f,
			 .Height = 667.0f,
			 .PixelRatio = 2.0f,
			 .Safe = DisplayInsets{0.0f, 20.0f, 0.0f, 0.0f},
			 .SafeRotated = DisplayInsets{}},
			{.Id = "phone-android",
			 .Name = "Phone 6.4\" (camera hole)",
			 .Family = DeviceFamily::Phone,
			 .Inputs = TOUCH,
			 .Width = 412.0f,
			 .Height = 915.0f,
			 .PixelRatio = 2.625f,
			 .Safe = DisplayInsets{0.0f, 32.0f, 0.0f, 16.0f},
			 .SafeRotated = DisplayInsets{32.0f, 0.0f, 0.0f, 16.0f},
			 .Cutout = {.Width = 24.0f, .Height = 24.0f, .Inset = 8.0f, .Rounded = true}},
			{.Id = "phone-android-small",
			 .Name = "Phone 5.8\" (low end)",
			 .Family = DeviceFamily::Phone,
			 .Inputs = TOUCH,
			 .Width = 360.0f,
			 .Height = 800.0f,
			 .PixelRatio = 2.0f,
			 .Safe = DisplayInsets{0.0f, 24.0f, 0.0f, 0.0f},
			 .SafeRotated = DisplayInsets{24.0f, 0.0f, 0.0f, 0.0f}},

			{.Id = "tablet-10",
			 .Name = "Tablet 10.9\"",
			 .Family = DeviceFamily::Tablet,
			 .Inputs = TOUCH,
			 .Width = 820.0f,
			 .Height = 1180.0f,
			 .PixelRatio = 2.0f,
			 .Safe = DisplayInsets{0.0f, 24.0f, 0.0f, 20.0f},
			 .SafeRotated = DisplayInsets{0.0f, 24.0f, 0.0f, 20.0f},
			 .HomeIndicator = true},
			{.Id = "tablet-11",
			 .Name = "Tablet 11\"",
			 .Family = DeviceFamily::Tablet,
			 .Inputs = TOUCH,
			 .Width = 834.0f,
			 .Height = 1194.0f,
			 .PixelRatio = 2.0f,
			 .Safe = DisplayInsets{0.0f, 24.0f, 0.0f, 20.0f},
			 .SafeRotated = DisplayInsets{0.0f, 24.0f, 0.0f, 20.0f},
			 .HomeIndicator = true},
			{.Id = "tablet-13",
			 .Name = "Tablet 13\"",
			 .Family = DeviceFamily::Tablet,
			 .Inputs = TOUCH,
			 .Width = 1024.0f,
			 .Height = 1366.0f,
			 .PixelRatio = 2.0f,
			 .Safe = DisplayInsets{0.0f, 24.0f, 0.0f, 20.0f},
			 .SafeRotated = DisplayInsets{0.0f, 24.0f, 0.0f, 20.0f},
			 .HomeIndicator = true},
			{.Id = "tablet-android",
			 .Name = "Tablet 10\" (Android)",
			 .Family = DeviceFamily::Tablet,
			 .Inputs = TOUCH,
			 .Width = 800.0f,
			 .Height = 1280.0f,
			 .PixelRatio = 2.0f,
			 .Safe = DisplayInsets{0.0f, 24.0f, 0.0f, 0.0f},
			 .SafeRotated = DisplayInsets{0.0f, 24.0f, 0.0f, 0.0f}},

			{.Id = "console-1080",
			 .Name = "Console 1080p TV",
			 .Family = DeviceFamily::Console,
			 .Inputs = PAD,
			 .Width = 1920.0f,
			 .Height = 1080.0f,
			 .PixelRatio = 1.0f,
			 .TenFoot = true},
			{.Id = "console-4k",
			 .Name = "Console 4K TV",
			 .Family = DeviceFamily::Console,
			 .Inputs = PAD,
			 .Width = 1920.0f,
			 .Height = 1080.0f,
			 .PixelRatio = 2.0f,
			 .TenFoot = true},
			{.Id = "console-handheld",
			 .Name = "Handheld console",
			 .Family = DeviceFamily::Console,
			 .Inputs = PAD_TOUCH,
			 .Width = 1280.0f,
			 .Height = 720.0f,
			 .PixelRatio = 1.0f},

			{.Id = "pc-1080",
			 .Name = "PC 1080p",
			 .Family = DeviceFamily::Desktop,
			 .Inputs = DESKTOP,
			 .Width = 1920.0f,
			 .Height = 1080.0f,
			 .PixelRatio = 1.0f},
			{.Id = "pc-1440",
			 .Name = "PC 1440p",
			 .Family = DeviceFamily::Desktop,
			 .Inputs = DESKTOP,
			 .Width = 2560.0f,
			 .Height = 1440.0f,
			 .PixelRatio = 1.0f},
			{.Id = "pc-4k",
			 .Name = "PC 4K (150%)",
			 .Family = DeviceFamily::Desktop,
			 .Inputs = DESKTOP,
			 .Width = 2560.0f,
			 .Height = 1440.0f,
			 .PixelRatio = 1.5f},
			{.Id = "pc-ultrawide",
			 .Name = "PC ultrawide 21:9",
			 .Family = DeviceFamily::Desktop,
			 .Inputs = DESKTOP,
			 .Width = 3440.0f,
			 .Height = 1440.0f,
			 .PixelRatio = 1.0f},
			{.Id = "pc-laptop",
			 .Name = "Laptop 768p",
			 .Family = DeviceFamily::Desktop,
			 .Inputs = DESKTOP,
			 .Width = 1366.0f,
			 .Height = 768.0f,
			 .PixelRatio = 1.0f},
			{.Id = "pc-handheld",
			 .Name = "Handheld PC",
			 .Family = DeviceFamily::Desktop,
			 .Inputs = PAD_TOUCH,
			 .Width = 1280.0f,
			 .Height = 800.0f,
			 .PixelRatio = 1.0f},

			// A headset's picture is one eye's, which is what a desktop mirror of
			// a headset shows. The canvas is the eye's panel at its pixel ratio.
			{.Id = "vr-standalone",
			 .Name = "VR standalone headset",
			 .Family = DeviceFamily::Headset,
			 .Inputs = HEADSET,
			 .Width = 1032.0f,
			 .Height = 1104.0f,
			 .PixelRatio = 2.0f,
			 .FieldOfView = 96.0f},
			{.Id = "vr-pc",
			 .Name = "VR PC headset",
			 .Family = DeviceFamily::Headset,
			 .Inputs = HEADSET,
			 .Width = 1440.0f,
			 .Height = 1600.0f,
			 .PixelRatio = 1.0f,
			 .FieldOfView = 104.0f},
		}};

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

	std::span<const DevicePreset> DevicePresets() {
		return PRESETS;
	}

	std::optional<size_t> FindDevicePreset(std::string_view id) {
		for (size_t index = 0; index < PRESETS.size(); index++) {
			if (PRESETS[index].Id == id) {
				return index;
			}
		}
		return std::nullopt;
	}

	std::string_view DeviceFamilyName(DeviceFamily family) {
		switch (family) {
		case DeviceFamily::Desktop:
			return "PC";
		case DeviceFamily::Phone:
			return "Phone";
		case DeviceFamily::Tablet:
			return "Tablet";
		case DeviceFamily::Console:
			return "Console";
		case DeviceFamily::Headset:
			return "VR";
		}
		return "PC";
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
		return PRESETS[Preset < PRESETS.size() ? Preset : 0];
	}

	bool DeviceEmulation::Active() const {
		return Selected().Emulates();
	}

	void DeviceEmulation::Select(size_t preset) {
		Preset = preset < PRESETS.size() ? preset : 0;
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

	std::vector<EmulatedFinger>
	StepTouchDrag(TouchDrag &drag, bool held, bool pinch, std::optional<glm::vec2> point) {
		using Phase = EmulatedFinger::Phase;
		std::vector<EmulatedFinger> out;
		const glm::vec2 spread{PINCH_START_SPAN * 0.5f, 0.0f};
		const auto send = [&](Phase kind, glm::vec2 at) {
			if (drag.Pinch) {
				out.push_back({kind, 1, at + spread});
				out.push_back({kind, 2, drag.Anchor * 2.0f - at - spread});
			} else {
				out.push_back({kind, 0, at});
			}
			drag.Last = at;
		};

		if (drag.Down && (!held || !point.has_value())) {
			send(Phase::Up, drag.Last);
			drag.Down = false;
			return out;
		}
		if (!drag.Down && held && point.has_value()) {
			drag.Down = true;
			drag.Pinch = pinch;
			drag.Anchor = *point;
			send(Phase::Down, *point);
			return out;
		}
		if (drag.Down && *point != drag.Last) {
			send(Phase::Move, *point);
		}
		return out;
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
