#include <engine/core/Config.hpp>
#include <engine/core/Flags.hpp>
#include <engine/world/PortalTrace.hpp>
#include <engine/world/PresentationBus.hpp>

#include <array>
#include <cstddef>

namespace engine::world {
	namespace {
		constexpr size_t TRACES = static_cast<size_t>(PortalTrace::Count);

		// In the order of `PortalTrace`.
		constexpr std::array<core::FlagDescription, TRACES> TRACE_FLAGS{{
			{"portal.trace.eye-submit",
			 core::FlagKind::Boolean,
			 "false",
			 "Log each request for a picture of the world past a wormhole"},
			{"portal.trace.eye-producer",
			 core::FlagKind::Boolean,
			 "false",
			 "Log how the far world draws and answers a request for its picture"},
			{"portal.trace.eye-source",
			 core::FlagKind::Boolean,
			 "false",
			 "Log which far pictures arrive, are kept and are dropped"},
			{"portal.trace.presentation-queue",
			 core::FlagKind::Boolean,
			 "false",
			 "Log how a server's far pictures wait for the network"},
			{"portal.trace.transfer",
			 core::FlagKind::Boolean,
			 "false",
			 "Log how a body is handed from one world to the next"},
			{"portal.trace.native-motion",
			 core::FlagKind::Boolean,
			 "false",
			 "Log how a client takes over its own body after a crossing"},
		}};
	}

	bool DeclarePortalTraceFlags() {
		return core::Flags::Declare(TRACE_FLAGS);
	}

	bool Traced(PortalTrace trace) {
		static const std::array<bool, TRACES> asked = [] {
			std::array<bool, TRACES> read{};
			for (size_t index = 0; index < TRACES; index++) {
				read[index] = core::Config::Read(TRACE_FLAGS[index]).Boolean;
			}
			return read;
		}();
		return asked[static_cast<size_t>(trace)];
	}

	bool FirstPortalReply(const PresentationMessage &message) {
		// Each view opens its own channel, `portal-image-replies/<slot>`.
		return message.Correlation == 1 && message.To.Channel.starts_with("portal-image-replies/");
	}
}
