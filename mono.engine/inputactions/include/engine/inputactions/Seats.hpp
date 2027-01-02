#pragma once

// Which local player a pad belongs to, as one machine remembers it between two runs.
//
// `InputActions` works them out and `ProfileKeeper` keeps them in the file of known
// devices.
//
// @tier L8 · shared

#include <engine/inputactions/Device.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace engine::inputactions {

	// The most pads one machine remembers a player for.
	inline constexpr size_t MAXIMUM_PAD_SEATS = 64;

	// One pad and its player.
	//
	// @since v0.28
	struct PadSeat {
		// `DeviceRecord::Fingerprint`, or zero for a pad that has none.
		uint64_t Fingerprint = 0;
		// `ModelOf`, which is all there is to know some pads by.
		std::string Model;
		// Which local player, from zero.
		uint8_t Slot = 0;

		// Whether two say the same.
		bool operator==(const PadSeat &) const = default;
	};

	// Whether a device could be the pad of a seat. Two pads of one model without a
	// fingerprint cannot be told apart, and either is.
	bool Matches(const PadSeat &seat, const DeviceRecord &device);

	// Drops what is no seat or is there twice, and the oldest over the limit.
	void ClampSeats(std::vector<PadSeat> &seats);
}
