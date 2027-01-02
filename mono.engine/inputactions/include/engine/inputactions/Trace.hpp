#pragma once

// What a player pressed, as a file: the events a trace holds, by the names of their
// controls and the tick that took them. No device, window or account is in it.
//
// @tier L8 · shared

#include <engine/inputactions/Map.hpp>
#include <engine/inputactions/Value.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::inputactions {

	class InputActions;

	// The most rows a trace file holds, and the last tick it reaches: ten minutes.
	//@{
	inline constexpr size_t MAXIMUM_TRACE_ROWS = 4096;
	inline constexpr uint32_t MAXIMUM_TRACE_TICKS = 36000;
	//@}

	// One change of one control.
	//
	// @since v0.28
	struct TraceStep {
		// Ticks since the first one.
		uint32_t Tick = 0;
		// The control's path, one the engine knows.
		std::string Control;
		// The new level, or the motion, in the control's own kind.
		ActionValue Value;

		// Whether two steps are the same.
		bool operator==(const TraceStep &) const = default;
	};

	// The input of one player for a while.
	//
	// @since v0.28
	struct InputTrace {
		static constexpr uint32_t VERSION = 1;

		// `SignatureOf` the map it was played with, so that a reader can say that the
		// controls have changed since.
		std::string Map;
		// By rising tick, in the order they happened.
		std::vector<TraceStep> Steps;

		// Whether two traces are the same.
		bool operator==(const InputTrace &) const = default;
	};

	// The events a player's trace holds.
	//
	// A key the interface took is left out, because that is how a chat line or a
	// password is typed. A device that left, or a window that lost the focus, is
	// written as everything it held being let go.
	InputTrace CaptureTrace(const InputActions &actions, uint8_t slot);

	// Reads a trace file.
	//
	// @return Nothing, with the reasons, when it is not one. A control this build does
	//         not know is a reason too: a run with a hole in it is not the same run.
	std::optional<InputTrace> ParseTrace(std::string_view source, std::vector<MapIssue> &issues);

	// The text `ParseTrace` reads, one step a line.
	std::string WriteTrace(const InputTrace &trace);
}
