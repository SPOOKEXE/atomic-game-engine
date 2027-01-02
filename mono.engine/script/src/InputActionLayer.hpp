#pragma once

// What `InputActionService.cpp` and `InputActionSignals.cpp` share.
//
// @tier L9 · shared

#include <engine/inputactions/Device.hpp>
#include <engine/script/Codec.hpp>

#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	// The map layer one runtime's own actions live in, which goes when it does.
	std::string InputActionLayer(uint64_t runtimeIdentity);

	// Plain values as records hold them.
	//@{
	ScriptValue InputText(std::string_view value);
	ScriptValue InputNumber(double value);
	ScriptValue InputTruth(bool value);
	ScriptValue InputTexts(const std::vector<std::string> &values);
	//@}

	// A device handle as the one number a script holds. Both halves fit a double
	// exactly, so a stale handle stays stale.
	//@{
	inline double InputDeviceNumber(inputactions::DeviceHandle device) {
		return static_cast<double>(device.Generation) * 256.0 + device.Index;
	}
	inline inputactions::DeviceHandle InputDeviceFrom(double number) {
		if (!(number >= 0.0) || number >= 4294967296.0 * 256.0 || number != std::floor(number)) return {};
		const auto bits = static_cast<uint64_t>(number);
		inputactions::DeviceHandle device;
		device.Index = static_cast<uint8_t>(bits & 0xff);
		device.Generation = static_cast<uint32_t>(bits >> 8);
		return device;
	}
	//@}
}
