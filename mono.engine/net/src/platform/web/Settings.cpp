#include "Settings.hpp"

#include <engine/net/Settings.hpp>

#include <array>

namespace engine::net {
	bool DeclareFlags() {
		return core::Flags::Declare(std::array{settings::SERVER_URL, settings::SERVER_CERTIFICATES});
	}
}
