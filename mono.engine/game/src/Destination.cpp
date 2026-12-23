#include <engine/game/Destination.hpp>

#include <algorithm>
#include <charconv>
#include <optional>

namespace engine::game {
	namespace {
		std::string LowerHost(std::string_view host) {
			std::string lowered(host);
			std::ranges::transform(lowered, lowered.begin(), [](char c) {
				return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
			});
			return lowered;
		}

		bool IsThisMachine(std::string_view lowered) {
			return lowered == "localhost" || lowered == "127.0.0.1" || lowered == "::1";
		}

		// A destination's port, with `*` as zero and nothing for one nobody has.
		std::optional<uint16_t> ReadDestinationPort(std::string_view text) {
			if (text == "*") return 0;
			uint16_t port = 0;
			const auto read = std::from_chars(text.data(), text.data() + text.size(), port);
			if (read.ec != std::errc() || read.ptr != text.data() + text.size() || port == 0)
				return std::nullopt;
			return port;
		}
	}

	std::string Destination::Text() const {
		const bool bracketed = Host.find(':') != std::string::npos;
		return (bracketed ? "[" + Host + "]" : Host) + ":" + (Port == 0 ? "*" : std::to_string(Port));
	}

	bool AddDestination(std::vector<Destination> &list, std::string_view text, std::string &error) {
		const bool alone =
			text.find(':') == std::string_view::npos || (text.starts_with('[') && text.ends_with(']'));
		const size_t colon = alone ? text.size() : text.rfind(':');
		std::string_view host = text.substr(0, std::min(colon, text.size()));
		const bool bracketed = host.size() > 2 && host.front() == '[' && host.back() == ']';
		if (bracketed) host = host.substr(1, host.size() - 2);

		const std::optional<uint16_t> port =
			alone ? 0 : ReadDestinationPort(colon == std::string_view::npos ? "" : text.substr(colon + 1));
		// A `*` host is refused with the rest: any host is every machine on this
		// network, which nobody means by it.
		if (host.empty() || host.find_first_of("/*@[] \t") != std::string_view::npos ||
			(host.find(':') != std::string_view::npos) != bracketed || !port) {
			error = "'" + std::string(text) +
					"' is not a place scripts may reach: write HOST, HOST:PORT, or HOST:* for any port, "
					"without a scheme such as https:// and with an IPv6 address in [ ]";
			return false;
		}
		const std::string lowered = LowerHost(host);
		if (alone && !IsThisMachine(lowered)) {
			list.push_back({lowered, 80});
			list.push_back({lowered, 443});
		} else {
			list.push_back({lowered, *port});
		}
		return true;
	}

	bool Allows(const std::vector<Destination> &list, const Destination &wanted) {
		const std::string host = LowerHost(wanted.Host);
		const bool here = IsThisMachine(host);
		return std::ranges::any_of(list, [&](const Destination &one) {
			return (one.Host == host || (here && IsThisMachine(one.Host))) &&
				   (one.Port == 0 || one.Port == wanted.Port);
		});
	}
}
