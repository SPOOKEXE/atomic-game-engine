#pragma once

// The devices a host can stand in for, and the mouse standing in for fingers.
//
// Studio's device emulator and the client's `--device` read the same
// catalogue, so a phone is the same size, with the same insets, in both.
//
// @tier L13 · client

#include <engine/gui/Layout.hpp>
#include <engine/scene/characters/Device.hpp>

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace client {

	// A display cutout centred on the device's top edge in its native
	// orientation: a notch, an island or a camera hole. Drawn black over the
	// picture, because nothing under it is visible on the device.
	//
	// @since v0.26
	struct DeviceCutout {
		// Size in logical pixels. A zero width means no cutout.
		//@{
		float Width = 0.0f;
		float Height = 0.0f;
		//@}
		// Gap between the device edge and the cutout.
		float Inset = 0.0f;
		// Fully rounded ends, like an island or a punch hole.
		bool Rounded = false;
	};

	// One device the emulator can stand in for.
	//
	// Sizes are logical pixels in the device's native orientation; `Rotated`
	// on a `studio::DeviceEmulation` swaps them. Insets are stored for both
	// orientations because a platform does not rotate them symmetrically.
	//
	// @since v0.26
	struct DevicePreset {
		// Stable id for settings and automation, and the label shown.
		//@{
		std::string_view Id;
		std::string_view Name;
		//@}

		// Family and the input kinds it offers (`scene::DeviceInput` bits).
		//@{
		// arch-waiver ecs-copy: a fixed catalogue entry, not a copy of world state.
		engine::scene::DeviceFamily Family = engine::scene::DeviceFamily::Desktop;
		uint8_t Inputs = engine::scene::DESKTOP_INPUTS;
		//@}

		// Logical display size in the native orientation. Zero for the panel
		// preset, which fills whatever the viewport is.
		//@{
		float Width = 0.0f;
		float Height = 0.0f;
		//@}

		// Physical pixels per logical pixel.
		float PixelRatio = 1.0f;

		// Safe-area insets in the native and in the rotated orientation.
		//@{
		engine::gui::DisplayInsets Safe{};
		engine::gui::DisplayInsets SafeRotated{};
		//@}

		// The top-edge cutout, and whether a home indicator sits on the bottom.
		//@{
		DeviceCutout Cutout{};
		bool HomeIndicator = false;
		//@}

		// A television's interface rule, with its title-safe guide.
		bool TenFoot = false;

		// Vertical field of view of one eye, in degrees, for a headset.
		float FieldOfView = 0.0f;

		// Whether this preset emulates anything. The panel preset does not.
		bool Emulates() const {
			return Width > 0.0f && Height > 0.0f;
		}
	};

	// Every preset, the panel preset first. Grouped by family in menu order.
	//
	// @since v0.26
	std::span<const DevicePreset> DevicePresets();

	// Index of a preset by its id.
	//
	// @param id A `DevicePreset::Id`.
	// @return The index into `DevicePresets()`, or nothing for an unknown id.
	// @since v0.26
	std::optional<size_t> FindDevicePreset(std::string_view id);

	// The label of a family, for menus.
	std::string_view DeviceFamilyName(engine::scene::DeviceFamily family);

	// One finger of emulated touch, in the device canvas's logical pixels.
	//
	// @since v0.26
	struct EmulatedFinger {
		enum class Phase : uint8_t { Down, Move, Up };
		Phase Kind = Phase::Down;
		// Stable per finger while it is held: 0 for a drag, 1 and 2 for a pinch.
		uint8_t Id = 0;
		glm::vec2 Position{0.0f};
	};

	// The mouse standing in for fingers on one panel, between frames.
	//
	// @since v0.26
	struct TouchDrag {
		// A press is held, and whether it started as a pinch.
		bool Down = false;
		bool Pinch = false;
		// Where the press landed, which a pinch mirrors about.
		glm::vec2 Anchor{0.0f};
		// Where the fingers were last sent, so a still mouse sends no motion.
		glm::vec2 Last{0.0f};
	};

	// How far apart a pinch's fingers start, in logical pixels.
	inline constexpr float PINCH_START_SPAN = 80.0f;

	// Turns one frame of the left button into finger events.
	//
	// A left press is one finger that follows the pointer. A press with Ctrl
	// held is a pinch: two fingers mirrored about the press point, one following
	// the pointer, so dragging away spreads them. A release, or the pointer
	// leaving the picture, lifts every finger.
	//
	// @param drag  The panel's drag, updated.
	// @param held  Whether the left button is down and owned by this panel.
	// @param pinch Whether Ctrl is held, read only on the press.
	// @param point The pointer on the device canvas, or nothing off it.
	// @return The finger events to send, in order.
	// @since v0.26
	std::vector<EmulatedFinger>
	StepTouchDrag(TouchDrag &drag, bool held, bool pinch, std::optional<glm::vec2> point);
}
