#pragma once

// The device a client world is played on: its family, the input kinds it
// offers, and for a headset the tracked head and hand poses.
//
// A host that runs on real hardware leaves `DeviceProfile` unset and the
// script-facing answers come from the input resources (`InputState`,
// `ControllerState`, `TouchState`). A host that emulates a device, which is
// Studio's device emulator, sets it, and then it is the answer: a phone has no
// keyboard even though the author's desk does.
//
// Neither resource is device data in the GPU sense `scene/AGENTS.md` refuses. A
// headless server could write both and mean them, and a recording replays them.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>

#include <cstddef>
#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// What kind of machine presents the world.
	//
	// @since v0.26
	enum class DeviceFamily : uint8_t {
		Desktop,
		Phone,
		Tablet,
		Console,
		Headset,
	};

	// One input kind a device offers, as a bit in `DeviceProfile::Inputs`.
	//
	// @since v0.26
	enum class DeviceInput : uint8_t {
		Keyboard = 1u << 0,
		Mouse = 1u << 1,
		Touch = 1u << 2,
		Gamepad = 1u << 3,
		Headset = 1u << 4,
	};

	// Bits for a keyboard and mouse desktop.
	inline constexpr uint8_t DESKTOP_INPUTS =
		static_cast<uint8_t>(DeviceInput::Keyboard) | static_cast<uint8_t>(DeviceInput::Mouse);

	// The emulated device, as a world resource. Absent on real hardware.
	//
	// `UserInputService.KeyboardEnabled`, `MouseEnabled`, `TouchEnabled`,
	// `GamepadEnabled` and `VREnabled` answer from `Inputs` while it is set, and
	// `GuiService:IsTenFootInterface()` answers `TenFoot`.
	//
	// @since v0.26
	struct DeviceProfile {
		// The family, for scripts and Studio labels.
		DeviceFamily Family = DeviceFamily::Desktop;
		// `DeviceInput` bits the device offers.
		uint8_t Inputs = DESKTOP_INPUTS;
		// A television viewed from across a room: a console's interface rule.
		bool TenFoot = false;
		// Keeps the serialized layout explicitly initialized.
		uint8_t Reserved = 0;

		// Whether the device offers this input kind.
		bool Has(DeviceInput input) const {
			return (Inputs & static_cast<uint8_t>(input)) != 0;
		}
	};

	// Roblox's `Enum.UserCFrame`: the tracked points of a headset.
	//
	// @since v0.26
	enum class UserCFrame : uint8_t {
		Head,
		LeftHand,
		RightHand,
		Floor,
		Count,
	};

	// The `Enum.UserCFrame` member name of a tracked point.
	const char *Describe(UserCFrame point);

	// Number of tracked points in `HeadsetState`.
	inline constexpr size_t USER_CFRAME_COUNT = static_cast<size_t>(UserCFrame::Count);

	// Tracked headset poses, as a world resource. Present only while a headset is
	// emulated or connected.
	//
	// Poses are in the headset's tracking space, studs, relative to the neutral
	// head: identity `Head` is the camera's own frame. That is what
	// `VRService:GetUserCFrame` answers, and what a host composes onto the
	// camera when it draws the headset's view.
	//
	// `Previous` is rolled by the writer once a frame, so a reader compares the
	// pair for `VRService.UserCFrameChanged` the way `InputState` compares keys.
	//
	// @since v0.26
	struct HeadsetState {
		// Current and previous pose of each tracked point.
		//@{
		core::CFrame Poses[USER_CFRAME_COUNT] = {};
		core::CFrame Previous[USER_CFRAME_COUNT] = {};
		//@}

		// Whether each point is being tracked now.
		bool Tracked[USER_CFRAME_COUNT] = {};

		// Bumped by `VRService:RecenterUserHeadCFrame()`. The writer recentres
		// when it sees a count it has not seen.
		uint32_t RecenterRequests = 0;

		// Reads one tracked point's pose.
		const core::CFrame &Pose(UserCFrame point) const {
			return Poses[static_cast<size_t>(point)];
		}

		// Whether a tracked point moved since the previous frame.
		bool Changed(UserCFrame point) const;

		// Whether any tracked point moved since the previous frame.
		bool AnyChanged() const;

		// Copies the current poses into `Previous`. The writer calls it before
		// writing a new frame.
		void Roll();
	};

	// The emulated device, or null on real hardware.
	//
	// @param store The world to read.
	// @return The resource, or `nullptr` when no device is emulated.
	// @since v0.26
	const DeviceProfile *EmulatedDevice(const ecs::Store &store);

	// Registers `scene.DeviceProfile`, `scene.HeadsetState` and
	// `Enum.UserCFrame`.
	void RegisterDeviceComponents();
}
