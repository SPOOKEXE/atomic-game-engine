#include <engine/net/Endpoint.hpp>

#include <array>
// asio parses and formats addresses here and nowhere else in this module's
// public reach. It is used for that alone - no socket, no io_context - because
// v6 text is not a format worth reimplementing: `::` compression, an embedded v4
// tail and a scope suffix are three chances to disagree with every other tool
// that prints an address.
#include <asio/ip/address.hpp>
#include <charconv>
#include <cstring>
#include <system_error>

#if defined(_WIN32)
#	include <iphlpapi.h>
#	include <winsock2.h>
#else
#	include <ifaddrs.h>
#	include <net/if.h>
#	include <netinet/in.h>
#endif

namespace engine::net {

	namespace {
		asio::ip::address ToAsioAddress(const Endpoint &endpoint) {
			if (endpoint.Family == AddressFamily::IPv4) {
				asio::ip::address_v4::bytes_type bytes{};
				std::memcpy(bytes.data(), endpoint.Address.data(), bytes.size());
				return asio::ip::address_v4(bytes);
			}

			asio::ip::address_v6::bytes_type bytes{};
			std::memcpy(bytes.data(), endpoint.Address.data(), bytes.size());
			return asio::ip::address_v6(bytes);
		}

		// The IANA special-purpose registry, less the blocks that are globally
		// reachable anyway.
		bool IsPublicIPv4(const uint32_t address) {
			struct Block {
				uint32_t Prefix;
				uint32_t Bits;
			};
			constexpr std::array<Block, 15> RESERVED{{
				{0x00000000u, 8},  // 0.0.0.0/8, which connects to this host.
				{0x0A000000u, 8},  // 10.0.0.0/8
				{0x64400000u, 10}, // 100.64.0.0/10, carrier NAT.
				{0x7F000000u, 8},  // 127.0.0.0/8
				{0xA9FE0000u, 16}, // 169.254.0.0/16, cloud metadata included.
				{0xAC100000u, 12}, // 172.16.0.0/12
				{0xC0000000u, 24}, // 192.0.0.0/24
				{0xC0000200u, 24}, // 192.0.2.0/24
				{0xC0586300u, 24}, // 192.88.99.0/24
				{0xC0A80000u, 16}, // 192.168.0.0/16
				{0xC6120000u, 15}, // 198.18.0.0/15
				{0xC6336400u, 24}, // 198.51.100.0/24
				{0xCB007100u, 24}, // 203.0.113.0/24
				{0xE0000000u, 4},  // 224.0.0.0/4, multicast.
				{0xF0000000u, 4},  // 240.0.0.0/4, broadcast included.
			}};
			for (const Block &block : RESERVED) {
				if ((address ^ block.Prefix) >> (32u - block.Bits) == 0u) {
					return false;
				}
			}
			return true;
		}
	}

	bool Endpoint::IsPublic() const {
		const auto word = [this](const size_t offset) {
			uint32_t value = 0;
			for (size_t index = 0; index < 4; ++index) {
				value = (value << 8u) | std::to_integer<uint32_t>(Address[offset + index]);
			}
			return value;
		};

		if (Family == AddressFamily::IPv4) {
			return IsPublicIPv4(word(0));
		}
		if (Family != AddressFamily::IPv6) {
			return false;
		}

		const uint32_t first = word(0);
		const bool middleIsZero = word(4) == 0u;
		// ::ffff:a.b.c.d and the NAT64 prefix 64:ff9b::a.b.c.d both end at the
		// v4 address in their last four bytes.
		if (middleIsZero &&
			((first == 0u && word(8) == 0x0000FFFFu) || (first == 0x0064FF9Bu && word(8) == 0u))) {
			return IsPublicIPv4(word(12));
		}
		if (first >> 16u == 0x2002u) {
			// 6to4 carries its v4 address straight after the prefix.
			return IsPublicIPv4((first << 16u) | (word(4) >> 16u));
		}
		// Global unicast is 2000::/3. 2001::/23 is protocol assignments, Teredo
		// included, and 2001:db8::/32 is documentation.
		return first >> 29u == 1u && first >> 9u != 0x20010000u >> 9u && first != 0x20010DB8u;
	}

	std::string Endpoint::Text() const {
		if (!IsValid()) {
			return "none";
		}

		const std::string address = ToAsioAddress(*this).to_string();
		if (Family == AddressFamily::IPv6) {
			// Bracketed, because a v6 address and the port before it are
			// separated by the same character the address itself is full of.
			return "[" + address + "]:" + std::to_string(Port);
		}
		return address + ":" + std::to_string(Port);
	}

	Endpoint Endpoint::FromIPv4(const std::array<uint8_t, 4> &address, uint16_t port) {
		Endpoint endpoint;
		endpoint.Family = AddressFamily::IPv4;
		endpoint.Port = port;
		std::memcpy(endpoint.Address.data(), address.data(), address.size());
		return endpoint;
	}

	Endpoint Endpoint::FromIPv6(const std::array<uint8_t, 16> &address, uint16_t port) {
		Endpoint endpoint;
		endpoint.Family = AddressFamily::IPv6;
		endpoint.Port = port;
		std::memcpy(endpoint.Address.data(), address.data(), address.size());
		return endpoint;
	}

	Endpoint Endpoint::LoopbackIPv4(uint16_t port) {
		return FromIPv4({127, 0, 0, 1}, port);
	}

	Endpoint Endpoint::BroadcastIPv4(uint16_t port) {
		return FromIPv4({255, 255, 255, 255}, port);
	}

	std::optional<Endpoint> Endpoint::Parse(std::string_view text) {
		if (text.empty()) {
			return std::nullopt;
		}

		std::string_view host;
		std::string_view portText;

		if (text.front() == '[') {
			const size_t close = text.find(']');
			if (close == std::string_view::npos || close + 1 >= text.size() || text[close + 1] != ':') {
				return std::nullopt;
			}
			host = text.substr(1, close - 1);
			portText = text.substr(close + 2);
		} else {
			const size_t colon = text.rfind(':');
			if (colon == std::string_view::npos) {
				return std::nullopt;
			}
			host = text.substr(0, colon);
			portText = text.substr(colon + 1);

			// An unbracketed v6 address is refused rather than guessed at. Its
			// last colon and the port separator are the same character, so
			// `::1:53` is either the address `::1:53` or the address `::1` on
			// port 53 and nothing in the text says which.
			if (host.find(':') != std::string_view::npos) {
				return std::nullopt;
			}
		}

		if (host.empty() || portText.empty()) {
			return std::nullopt;
		}

		// Parsed as 32 bits and range-checked afterwards, so `70000` is refused
		// rather than wrapping to a port somebody is listening on.
		uint32_t port = 0;
		const char *const last = portText.data() + portText.size();
		const std::from_chars_result parsed = std::from_chars(portText.data(), last, port);
		if (parsed.ec != std::errc{} || parsed.ptr != last || port > 0xFFFFu) {
			return std::nullopt;
		}

		std::error_code failure;
		const asio::ip::address address = asio::ip::make_address(std::string(host), failure);
		if (failure) {
			return std::nullopt;
		}

		if (address.is_v4()) {
			return FromIPv4(address.to_v4().to_bytes(), static_cast<uint16_t>(port));
		}
		if (address.is_v6()) {
			return FromIPv6(address.to_v6().to_bytes(), static_cast<uint16_t>(port));
		}
		return std::nullopt;
	}

	std::vector<Endpoint> Endpoint::LocalAddresses() {
		std::vector<Endpoint> found;
		const auto keep = [&found](Endpoint candidate) {
			if (candidate.Family == AddressFamily::None || candidate.Port != 0) return;
			// Unspecified and multicast addresses are not dialled; nobody
			// connects to `0.0.0.0` and a group address names many machines.
			if (candidate.Address == std::array<std::byte, 16>{}) return;
			if (candidate.Family == AddressFamily::IPv4 &&
				static_cast<unsigned char>(candidate.Address[0]) >= 224u) {
				return;
			}
			if (candidate.Family == AddressFamily::IPv6 &&
				static_cast<unsigned char>(candidate.Address[0]) == 0xffu) {
				return;
			}
			for (const Endpoint &held : found) {
				if (held.Family == candidate.Family && held.Address == candidate.Address) return;
			}
			found.push_back(candidate);
		};

#if defined(_WIN32)
		ULONG size = 0;
		GetAdaptersAddresses(AF_UNSPEC, 0, nullptr, nullptr, &size);
		if (size == 0) return found;
		std::vector<std::byte> buffer(size);
		IP_ADAPTER_ADDRESSES *adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data());
		if (GetAdaptersAddresses(AF_UNSPEC, 0, nullptr, adapters, &size) != ERROR_SUCCESS) return found;
		for (const IP_ADAPTER_ADDRESSES *adapter = adapters; adapter != nullptr;
			 adapter = adapter->Next) {
			if (adapter->OperStatus != IfOperStatusUp) continue;
			for (const IP_ADAPTER_UNICAST_ADDRESS *unicast = adapter->FirstUnicastAddress;
				 unicast != nullptr; unicast = unicast->Next) {
				const SOCKADDR *address = unicast->Address.lpSockaddr;
				if (address == nullptr) continue;
				if (address->sa_family == AF_INET) {
					const auto *held = reinterpret_cast<const sockaddr_in *>(address);
					std::array<uint8_t, 4> bytes{};
					std::memcpy(bytes.data(), &held->sin_addr, bytes.size());
					keep(FromIPv4(bytes, 0));
				} else if (address->sa_family == AF_INET6) {
					const auto *held = reinterpret_cast<const sockaddr_in6 *>(address);
					std::array<uint8_t, 16> bytes{};
					std::memcpy(bytes.data(), &held->sin6_addr, bytes.size());
					keep(FromIPv6(bytes, 0));
				}
			}
		}
#else
		ifaddrs *interfaces = nullptr;
		if (getifaddrs(&interfaces) != 0) return found;
		for (const ifaddrs *one = interfaces; one != nullptr; one = one->ifa_next) {
			if (one->ifa_addr == nullptr || !(one->ifa_flags & IFF_UP)) continue;
			if (one->ifa_addr->sa_family == AF_INET) {
				const auto *held = reinterpret_cast<const sockaddr_in *>(one->ifa_addr);
				std::array<uint8_t, 4> bytes{};
				std::memcpy(bytes.data(), &held->sin_addr, bytes.size());
				keep(FromIPv4(bytes, 0));
			} else if (one->ifa_addr->sa_family == AF_INET6) {
				const auto *held = reinterpret_cast<const sockaddr_in6 *>(one->ifa_addr);
				std::array<uint8_t, 16> bytes{};
				std::memcpy(bytes.data(), &held->sin6_addr, bytes.size());
				keep(FromIPv6(bytes, 0));
			}
		}
		freeifaddrs(interfaces);
#endif
		return found;
	}
}
