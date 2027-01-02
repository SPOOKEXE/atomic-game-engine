#pragma once

// Devices and the events they produce, with no platform type in sight.
//
// `input::DeviceAdapter` fills these from SDL; a script or bridge fills them for
// a virtual device. A `DeviceHandle` is valid inside one input runtime only and
// carries a generation, so a handle kept across a disconnect names nothing
// rather than the device that took the place.
//
// @tier L8 · shared

#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/Value.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace engine::inputactions {

	// How many devices one input runtime follows, virtual ones included.
	inline constexpr size_t MAXIMUM_DEVICES = 32;

	// Local players one client may have.
	inline constexpr size_t MAXIMUM_SLOTS = 8;

	// No local player: a device waiting to be assigned.
	inline constexpr uint8_t NO_SLOT = 0xff;

	// Fixed places in the device table. The keyboard, the mouse and the touch
	// screen are always there, and a pad sits at the slot `ControllerState` shows
	// it in, so the compatibility rows and the device table name one pad alike. The
	// pen has the place after the pads, once one has been near.
	//@{
	inline constexpr uint8_t KEYBOARD_DEVICE = 0;
	inline constexpr uint8_t MOUSE_DEVICE = 1;
	inline constexpr uint8_t TOUCH_DEVICE = 2;
	inline constexpr uint8_t FIRST_PAD_DEVICE = 3;
	inline constexpr uint8_t END_PAD_DEVICE = FIRST_PAD_DEVICE + static_cast<uint8_t>(scene::MAX_CONTROLLERS);
	inline constexpr uint8_t PEN_DEVICE = END_PAD_DEVICE;
	inline constexpr uint8_t FIRST_FREE_DEVICE = PEN_DEVICE + 1;
	//@}

	// A device inside one input runtime. Never saved, sent or shown.
	//
	// @since v0.28
	struct DeviceHandle {
		// The place in the device table.
		uint8_t Index = 0;
		// Moves each time the place is reused. Zero is no device.
		uint32_t Generation = 0;

		// Whether this was ever a device.
		bool IsValid() const {
			return Generation != 0;
		}

		// Whether two handles name one connection of one device.
		bool operator==(const DeviceHandle &) const = default;
	};

	// What a device can do, as bits.
	//
	// @since v0.28
	enum class DeviceCapability : uint16_t {
		Buttons = 1u << 0,
		Axes = 1u << 1,
		Hats = 1u << 2,
		RelativeMotion = 1u << 3,
		Contacts = 1u << 4,
		Poses = 1u << 5,
		Rumble = 1u << 6,
		Battery = 1u << 7,
		// Motors in the triggers.
		TriggerRumble = 1u << 8,
	};

	// Who produced an event. Set by the engine, never by a script.
	//
	// @since v0.28
	enum class EventOrigin : uint8_t {
		// A hardware adapter.
		Hardware,
		// Control automation, which acts as a person would.
		Automation,
		// A script or bridge publishing a virtual control.
		Script,
		// Worked out from the world's compatibility rows.
		Derived,
	};

	// One device, as the rest of the engine may see it.
	//
	// **No serial number, path or address is here**, and `Fingerprint` is a salted
	// hash an adapter made of whatever it had, so nothing that identifies the
	// hardware reaches a log, a save or a script.
	//
	// @since v0.28
	struct DeviceRecord {
		// This connection of the device.
		DeviceHandle Handle;
		// What it is.
		DeviceKind Kind = DeviceKind::Keyboard;
		// `DeviceCapability` bits.
		uint16_t Capabilities = 0;
		// What a person reads, sanitized and bounded.
		std::string DisplayName;
		// The platform mapping's identity, empty without one.
		std::string MappingGuid;
		// Hardware match fields, zero when unknown.
		//@{
		uint16_t Vendor = 0;
		uint16_t Product = 0;
		//@}
		// Matches this device again on this machine, zero when it cannot be.
		uint64_t Fingerprint = 0;
		// Counts connections, for diagnostics.
		uint32_t ConnectionOrdinal = 0;
		// Charge in percent, or -1.
		int8_t BatteryPercent = -1;
		// How many controls of each sort it has.
		//@{
		uint8_t ButtonCount = 0;
		uint8_t AxisCount = 0;
		uint8_t HatCount = 0;
		//@}
		// The local player it drives, or `NO_SLOT`.
		uint8_t Slot = NO_SLOT;
		// Whether it is here now.
		bool Connected = false;

		// Whether it can do something.
		bool Can(DeviceCapability capability) const {
			return (Capabilities & static_cast<uint16_t>(capability)) != 0;
		}
	};

	// The most bytes in a model's name for itself.
	inline constexpr size_t MAXIMUM_MODEL_BYTES = 64;

	// Which model of pad this is, the same on every machine: its maker's and product's
	// numbers as `045e:0b13`, or the platform mapping's identity without them. Says
	// nothing about which one of that model it is.
	//
	// @return Empty for a device that is no pad or joystick, or that tells nothing.
	std::string ModelOf(const DeviceRecord &device);

	// Whether text could be a model `ModelOf` gives.
	bool IsModel(std::string_view text);

	// What a `PhysicalEvent` reports.
	//
	// @since v0.28
	enum class PhysicalEventKind : uint8_t {
		// A digital control went down or up. An operating system's key repeat is
		// neither and is dropped by the adapter.
		//@{
		Press,
		Release,
		//@}
		// A level changed: a stick, a trigger, a pointer position, a virtual field.
		Value,
		// Motion to add to what the control has already moved.
		Motion,
		// The device arrived or left. Leaving releases all it held.
		//@{
		Connected,
		Disconnected,
		//@}
		// Every level of the device goes neutral and its actions are cancelled. With a
		// control, that one alone.
		Cancel,
		// The window lost focus: every hardware device is cancelled.
		FocusLost,
		// The window has focus. Nothing held before comes back.
		FocusGained,
	};

	// One normalized fact about a device. A copied plain value.
	//
	// @since v0.28
	struct PhysicalEvent {
		// The host's monotonic clock, or zero for "now".
		uint64_t Nanoseconds = 0;
		// Counts the events of one input runtime, in the order they happened.
		uint64_t Sequence = 0;
		// Which device spoke.
		DeviceHandle Device;
		// Which control moved. Invalid for a device or focus event.
		ControlId Control;
		// What happened.
		PhysicalEventKind Kind = PhysicalEventKind::Value;
		// Who said so.
		EventOrigin Origin = EventOrigin::Hardware;
		// The new level, or the motion.
		ActionValue Value;
		// Whether this is the mouse event a platform makes out of what a pen just did.
		// It says the same thing a second time, so an action that read the pen keeps
		// the mouse's actions from it.
		bool FromPen = false;
	};

	// The devices of one input runtime, with the rules for reusing a place.
	//
	// @since v0.28
	class DeviceRegistry {
	  public:
		// Has the keyboard, the mouse and the touch screen from the start.
		DeviceRegistry();

		// Adds a device at a fixed place, or updates the record already there: a
		// backend that announces one pad twice makes one device.
		//
		// @return The handle, unchanged when it was already connected.
		DeviceHandle ConnectAt(uint8_t index, DeviceRecord record);

		// Adds a device at the first free place.
		//
		// @return An invalid handle when every place is taken.
		DeviceHandle Connect(DeviceRecord record);

		// Marks a device gone. A second call, or a stale handle, does nothing.
		//
		// @return Whether it was connected.
		bool Disconnect(DeviceHandle handle);

		// The record a handle names, or null once it has disconnected.
		//@{
		const DeviceRecord *Find(DeviceHandle handle) const;
		DeviceRecord *Find(DeviceHandle handle);
		//@}

		// The record at a place, connected or not.
		//@{
		const DeviceRecord &At(uint8_t index) const {
			return Records[index];
		}
		DeviceRecord &At(uint8_t index) {
			return Records[index];
		}
		//@}

		// Every place, in order.
		std::span<const DeviceRecord> All() const {
			return Records;
		}

		// How many devices are connected.
		size_t ConnectedCount() const;

		// Devices refused because every place was taken.
		uint32_t Refused() const {
			return RefusedCount;
		}

	  private:
		std::array<DeviceRecord, MAXIMUM_DEVICES> Records;
		uint32_t Connections = 0;
		uint32_t RefusedCount = 0;
	};

	// Text safe to show: valid UTF-8 with no control characters, at most 64 bytes.
	std::string SanitizedDeviceName(std::string_view name);
}
