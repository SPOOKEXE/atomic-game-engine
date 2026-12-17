#pragma once

// Studio's device emulator: play or preview a world as a phone, tablet,
// console, PC or VR headset would show it.
//
// One `DeviceEmulation` belongs to each viewport panel and is editor session
// state, like the panel's camera. It decides four things for that panel:
//
// - the picture's shape and resolution (`ResolveEmulatedDisplay`), so the 3D
//   view and the game interface agree on one canvas;
// - the interface's safe area, cutouts and scale (`EmulatedDisplay::Screen`);
// - which input kinds the played world is told it has (`DeviceProfileFor`,
//   written as `scene::DeviceProfile` onto the replica);
// - how the author's keyboard and mouse stand in for a device's own input: a
//   console's pad (`EmulateGamepad`) and a headset's tracked head and hands
//   (`HeadsetRig`).
//
// Every decision is a free function over plain values so the suite can reach
// it. `Editor` calls them; nothing here touches a store.
//
// @tier L13 · client

#include <engine/core/types/CFrame.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/render/SceneTarget.hpp>
#include <engine/scene/characters/Controller.hpp>
#include <engine/scene/characters/Device.hpp>

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace engine::scene {
	struct InputState;
}

namespace studio {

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
	// on a `DeviceEmulation` swaps them. Insets are stored for both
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

	// An emulated headset's pose, driven by the author's mouse.
	//
	// The head turns in place; the hands hang at a body-relative offset that
	// follows the head's yaw and can be pushed around while a modifier is held.
	// Every value is in studs in the headset's tracking space, with the neutral
	// head at the origin.
	//
	// @since v0.26
	struct HeadsetRig {
		// Head yaw and pitch in radians.
		//@{
		float Yaw = 0.0f;
		float Pitch = 0.0f;
		//@}

		// Hand positions relative to the head, before the head's yaw.
		//@{
		engine::core::Vector3 LeftHand{-0.8f, -1.6f, -1.6f};
		engine::core::Vector3 RightHand{0.8f, -1.6f, -1.6f};
		//@}

		// How far the floor is below the neutral head.
		float HeadHeight = 6.0f;

		// Studs between the eyes: 63 mm, the average adult's, at 0.28 m a stud.
		float EyeSeparation = 0.225f;
	};

	// The two eyes of a head, each half the separation to its side.
	//
	// @since v0.26
	struct EyePair {
		engine::core::CFrame Left;
		engine::core::CFrame Right;
	};

	// Places both eyes of a head frame. The offsets are along the head's own
	// right vector, so a tilted head tilts the baseline with it.
	//
	// @since v0.26
	EyePair EyeFrames(const engine::core::CFrame &head, float separation);

	// The first renderer slot right eyes use. Left eyes use their panel's own
	// slot; right eyes sit well past every panel and preview slot.
	inline constexpr size_t STEREO_SLOT_BASE = 64;

	// The renderer slot a panel's right eye is drawn into.
	//
	// @since v0.26
	size_t RightEyeSlot(size_t viewport);

	// Which part of the rig the mouse moves this frame.
	//
	// @since v0.26
	enum class HeadsetTarget : uint8_t { None, Head, LeftHand, RightHand };

	// Turns the head, or moves a hand, from one frame of mouse motion.
	//
	// @param rig    The rig to move.
	// @param target What the mouse is moving.
	// @param delta  Mouse motion in display pixels.
	// @param wheel  Wheel notches; a hand moves forward or back by them.
	// @since v0.26
	void StepHeadsetRig(HeadsetRig &rig, HeadsetTarget target, glm::vec2 delta, float wheel);

	// Writes the rig's poses as a frame of tracking. Rolls `Previous` first.
	//
	// @since v0.26
	void WriteHeadset(const HeadsetRig &rig, engine::scene::HeadsetState &state);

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

	// What one viewport panel emulates. Editor session state only: it never
	// enters a store except as the `DeviceProfile` written each frame.
	//
	// @since v0.26
	struct DeviceEmulation {
		// Index into `DevicePresets()`. Zero is the panel preset.
		size_t Preset = 0;
		// Turned a quarter from the preset's native orientation.
		bool Rotated = false;
		// `scene::DeviceInput` bits the played world is told it has. Starts
		// as the preset's and may be widened or narrowed by the author.
		uint8_t Inputs = engine::scene::DESKTOP_INPUTS;
		// Render at the device's physical pixel count rather than at the
		// panel's, to see its real cost and sharpness.
		bool NativeResolution = false;
		// Draw the safe-area guide, cutouts and title-safe frame.
		bool ShowGuides = true;
		// The emulated headset, when the preset is one.
		HeadsetRig Headset;
		// The keyboard-driven pad, kept between frames so its edges work.
		engine::scene::ControllerSlot Pad;
		// The last `HeadsetState::RecenterRequests` acted on.
		uint32_t SeenRecenter = 0;
		// The mouse standing in for fingers.
		TouchDrag Touch;
		// How many of the translator's touch events this panel's world has been
		// given or passed over.
		uint64_t TouchesSeen = 0;
		// Draw a headset's two eyes side by side, as the headset shows them,
		// rather than one eye as a desktop mirror does.
		bool Stereo = true;
		// The right eye's target, sized like the panel's own each frame.
		engine::render::SceneTarget RightEye;

		// The selected preset.
		const DevicePreset &Selected() const;

		// Whether a device other than the panel is emulated.
		bool Active() const;

		// Selects a preset and takes its input kinds.
		void Select(size_t preset);

		// Emulates what another panel does, with nothing held.
		void Follow(const DeviceEmulation &other);

		// Whether this panel draws a headset's two eyes.
		bool StereoActive() const;

		// Whether the played world is told it has this input kind. Always true
		// for the panel preset, which emulates nothing.
		bool Offers(engine::scene::DeviceInput input) const;
	};

	// A rectangle in the emulated display's logical pixels.
	//
	// @since v0.26
	struct DisplayRect {
		float X = 0.0f;
		float Y = 0.0f;
		float Width = 0.0f;
		float Height = 0.0f;
	};

	// The emulated display one panel shows.
	//
	// @since v0.26
	struct EmulatedDisplay {
		// The canvas the game interface is laid out on, with the safe area.
		engine::gui::Screen Screen;
		// The picture's pixel extent the renderer is asked for.
		//@{
		uint32_t PixelWidth = 1;
		uint32_t PixelHeight = 1;
		//@}
		// Cutout and home-indicator rectangles, zero-sized when absent.
		//@{
		DisplayRect Cutout;
		bool CutoutRounded = false;
		DisplayRect HomeIndicator;
		//@}
		// The television title-safe frame, zero-sized unless ten-foot.
		DisplayRect TitleSafe;
		// Vertical field of view in radians for a headset, zero otherwise.
		float FieldOfViewRadians = 0.0f;
	};

	// Resolves the display a panel emulates.
	//
	// For the panel preset this is the panel itself. For a device, the picture
	// is the device's aspect fitted inside the panel, or the device's physical
	// pixel count when `NativeResolution` is set; either way the interface is
	// laid out on the device's logical canvas. A stereo headset fits one eye
	// into each half of the panel, so the picture is one eye's.
	//
	// @param emulation      The panel's emulation.
	// @param panelWidth     Panel width in display pixels.
	// @param panelHeight    Panel height in display pixels.
	// @param interfaceScale Viewer interface scale.
	// @param textScale      Viewer text scale.
	// @since v0.26
	EmulatedDisplay ResolveEmulatedDisplay(
		const DeviceEmulation &emulation,
		float panelWidth,
		float panelHeight,
		float interfaceScale = 1.0f,
		float textScale = 1.0f
	);

	// The device facts a played world is told about.
	//
	// @since v0.26
	engine::scene::DeviceProfile DeviceProfileFor(const DeviceEmulation &emulation);

	// Writes one frame of a keyboard-driven gamepad into a controller slot.
	//
	// The slot's previous state is rolled first, so edges work as for a real
	// pad. The layout is `GAMEPAD_KEYS`, shown in the emulator panel.
	//
	// @param keys The author's keys this frame.
	// @param look Right-stick input from the mouse, already in -1..1.
	// @param slot The controller slot to drive.
	// @since v0.26
	void EmulateGamepad(
		const engine::scene::InputState &keys, glm::vec2 look, engine::scene::ControllerSlot &slot
	);

	// The keyboard layout `EmulateGamepad` reads, one line per control, for
	// the emulator panel's help.
	//
	// @since v0.26
	std::span<const std::string_view> GamepadKeyHelp();

	// The mouse layout an emulated headset reads, for the panel's help.
	//
	// @since v0.26
	std::span<const std::string_view> HeadsetKeyHelp();

	// Maps a point in the panel's picture into the emulated display's logical
	// canvas, for a touch landing on it.
	//
	// @param display The emulated display.
	// @param image   The picture's rectangle in display pixels.
	// @param point   The pointer in display pixels.
	// @return The point in logical canvas pixels, or nothing outside the image.
	// @since v0.26
	std::optional<glm::vec2>
	PanelToDevice(const EmulatedDisplay &display, DisplayRect image, glm::vec2 point);
}
