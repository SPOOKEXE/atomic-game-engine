#include <engine/net/Enums.hpp>

namespace engine::net {

	const char *Describe(DisconnectReason reason) {
		switch (reason) {
		case DisconnectReason::None:
			return "none";
		case DisconnectReason::Requested:
			return "requested";
		case DisconnectReason::TimedOut:
			return "timed out";
		case DisconnectReason::HandshakeFailed:
			return "handshake failed";
		case DisconnectReason::ProtocolError:
			return "protocol error";
		case DisconnectReason::BudgetExceeded:
			return "budget exceeded";
		case DisconnectReason::Shutdown:
			return "shutdown";
		}
		return "?";
	}
}
