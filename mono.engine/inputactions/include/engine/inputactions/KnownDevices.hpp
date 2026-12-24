#pragma once

// What one machine remembers about the devices that were plugged into it: how each
// model of pad really reads, and which local player each pad was given to.
//
// It is about hardware, so it is one file for every game and every player, beside the
// profiles and kept by the same `ProfileKeeper`.
//
// @tier L8 · shared

#include <engine/inputactions/Calibration.hpp>
#include <engine/inputactions/Map.hpp>
#include <engine/inputactions/Seats.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::inputactions {

	// Everything one machine remembers.
	//
	// @since v0.28
	struct KnownDevices {
		// The file schema this build reads.
		static constexpr uint32_t VERSION = 1;

		// How the pads of each model really read.
		std::vector<PadCalibration> Calibrations;
		// Whose each pad is.
		std::vector<PadSeat> Seats;
		// What this machine's fingerprints are salted with, so that they mean nothing on
		// another, or zero before there is one. The file never has what they were made of.
		uint64_t Salt = 0;

		// Whether two are the same.
		bool operator==(const KnownDevices &) const = default;
	};

	// Reads the file. A row that does not make sense is skipped and named; only text that
	// is not such a file at all is refused.
	std::optional<KnownDevices> ParseKnownDevices(std::string_view source, std::vector<MapIssue> &issues);

	// The file's text.
	std::string WriteKnownDevices(const KnownDevices &known);
}
