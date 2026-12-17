#include <algorithm>
#include <array>
#include <client/DevicePresets.hpp>

namespace client {

	namespace {
		using engine::gui::DisplayInsets;
		using engine::scene::DeviceFamily;
		using engine::scene::DeviceInput;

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
}
