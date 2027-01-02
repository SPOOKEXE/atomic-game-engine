#include "Text.hpp"

#include <engine/core/Log.hpp>
#include <engine/inputactions/Device.hpp>

#include <algorithm>
#include <utility>

namespace engine::inputactions {

	namespace {
		constexpr size_t MAXIMUM_DISPLAY_BYTES = 64;

		constexpr uint16_t Bits(DeviceCapability one) {
			return static_cast<uint16_t>(one);
		}
	}

	DeviceRegistry::DeviceRegistry() {
		DeviceRecord keyboard;
		keyboard.Kind = DeviceKind::Keyboard;
		keyboard.Capabilities = Bits(DeviceCapability::Buttons);
		keyboard.DisplayName = "Keyboard";
		(void)ConnectAt(KEYBOARD_DEVICE, std::move(keyboard));

		DeviceRecord mouse;
		mouse.Kind = DeviceKind::Mouse;
		mouse.Capabilities =
			static_cast<uint16_t>(Bits(DeviceCapability::Buttons) | Bits(DeviceCapability::RelativeMotion));
		mouse.DisplayName = "Mouse";
		(void)ConnectAt(MOUSE_DEVICE, std::move(mouse));

		DeviceRecord touch;
		touch.Kind = DeviceKind::Touch;
		touch.Capabilities = Bits(DeviceCapability::Contacts);
		touch.DisplayName = "Touch screen";
		(void)ConnectAt(TOUCH_DEVICE, std::move(touch));
	}

	DeviceHandle DeviceRegistry::ConnectAt(uint8_t index, DeviceRecord record) {
		if (index >= Records.size()) return {};
		DeviceRecord &held = Records[index];
		record.DisplayName = SanitizedDeviceName(record.DisplayName);
		record.Connected = true;
		if (held.Connected) {
			// The same device told twice. What the platform knows may have grown.
			record.Handle = held.Handle;
			record.ConnectionOrdinal = held.ConnectionOrdinal;
			record.Slot = held.Slot;
		} else {
			record.Handle = {index, held.Handle.Generation + 1};
			record.ConnectionOrdinal = ++Connections;
		}
		held = std::move(record);
		return held.Handle;
	}

	DeviceHandle DeviceRegistry::Connect(DeviceRecord record) {
		for (uint8_t index = FIRST_FREE_DEVICE; index < Records.size(); index++) {
			if (!Records[index].Connected) return ConnectAt(index, std::move(record));
		}
		if (RefusedCount++ == 0)
			ENGINE_WARN("device '{}' is ignored: {} are connected", record.DisplayName, MAXIMUM_DEVICES);
		return {};
	}

	bool DeviceRegistry::Disconnect(DeviceHandle handle) {
		DeviceRecord *record = Find(handle);
		if (record == nullptr) return false;
		// The generation stays, so the next device here takes the one after it.
		record->Connected = false;
		return true;
	}

	const DeviceRecord *DeviceRegistry::Find(DeviceHandle handle) const {
		if (!handle.IsValid() || handle.Index >= Records.size()) return nullptr;
		const DeviceRecord &record = Records[handle.Index];
		return record.Connected && record.Handle == handle ? &record : nullptr;
	}

	DeviceRecord *DeviceRegistry::Find(DeviceHandle handle) {
		return const_cast<DeviceRecord *>(std::as_const(*this).Find(handle));
	}

	size_t DeviceRegistry::ConnectedCount() const {
		return static_cast<size_t>(std::ranges::count_if(Records, &DeviceRecord::Connected));
	}

	std::string ModelOf(const DeviceRecord &device) {
		if (device.Kind != DeviceKind::Gamepad && device.Kind != DeviceKind::Joystick) return {};
		if (device.Vendor == 0 && device.Product == 0)
			return IsModel(device.MappingGuid) ? device.MappingGuid : std::string();
		constexpr std::string_view DIGITS = "0123456789abcdef";
		std::string model;
		for (const uint16_t part : {device.Vendor, device.Product}) {
			if (!model.empty()) model += ':';
			for (int shift = 12; shift >= 0; shift -= 4)
				model += DIGITS[(part >> shift) & 0xf];
		}
		return model;
	}

	bool IsModel(std::string_view text) {
		return !text.empty() && text.size() <= MAXIMUM_MODEL_BYTES &&
			   std::ranges::all_of(text, [](char letter) {
				   return (letter >= '0' && letter <= '9') || (letter >= 'a' && letter <= 'f') ||
						  letter == ':';
			   });
	}

	std::string SanitizedDeviceName(std::string_view name) {
		std::string clean;
		for (size_t at = 0; at < name.size();) {
			const size_t width = CodepointWidth(name, at);
			if (width == 0) {
				at++;
				continue;
			}
			if (clean.size() + width > MAXIMUM_DISPLAY_BYTES) break;
			const auto lead = static_cast<unsigned char>(name[at]);
			if (lead >= 0x20 && lead != 0x7f) clean.append(name.substr(at, width));
			at += width;
		}
		return clean;
	}
}
