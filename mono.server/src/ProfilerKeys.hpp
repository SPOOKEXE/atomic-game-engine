#pragma once

// The frame graph's keys for a program with no window: Q, E and F1 typed into
// the terminal it runs in.
//
// @tier server

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace server {

	// What a key asks of the frame graph.
	enum class ProfilerKey : uint8_t {
		None,
		// E, the next of raw, q50, q90 and max.
		Next,
		// Q, the one before.
		Previous,
		// F1, save all four.
		Save,
	};

	struct ProfilerKeyPress {
		ProfilerKey Pressed = ProfilerKey::None;
		// Bytes it took. Zero while an escape sequence has not all arrived: keep
		// them and ask again after the next read.
		size_t Consumed = 0;
	};

	// Decodes the key at the front of what was typed. A sequence with another
	// meaning is taken whole, so no letter inside one is read as a key.
	ProfilerKeyPress DecodeProfilerKey(std::string_view bytes);

	// The keyboard of this process's terminal, a key at a time and unechoed.
	//
	// **Ctrl-C stays a signal**, unlike in the CDN's dashboard: a server stops on
	// it whether or not somebody looks at the frame graph. The destructor puts the
	// terminal back.
	class TerminalKeys {
	  public:
		virtual ~TerminalKeys() = default;

		// What was typed since the last call, without waiting. Nothing while
		// another program has the terminal.
		virtual std::string Read() = 0;

		// @return Null without a terminal of our own: a service, a pipe, or a
		//         server started in the background.
		static std::unique_ptr<TerminalKeys> Open();
	};
}
