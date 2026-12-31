#include <engine/core/Arguments.hpp>
#include <engine/dashboard/Dashboard.hpp>

#include <string>

namespace engine::dashboard {
	void AddFlags(core::Arguments &arguments, uint16_t usual) {
		arguments.Flag(
			"dashboard",
			"Show the CPU, GPU and memory graphs, the worlds and the counters of this program in a browser, "
			"on http://127.0.0.1:" +
				std::to_string(usual)
		);
		arguments.Value(
			"dashboard-port",
			"PORT",
			"The same on another port of this machine. 0 picks a free one and logs it"
		);
	}

	bool ReadFlags(const core::Arguments &arguments, uint16_t usual, int &port) {
		if (!arguments.Has("dashboard-port")) {
			if (arguments.Has("dashboard")) port = usual;
			return true;
		}
		const int64_t asked = arguments.GetInteger("dashboard-port", -1);
		if (asked < 0 || asked > UINT16_MAX) return false;
		port = static_cast<int>(asked);
		return true;
	}
}
