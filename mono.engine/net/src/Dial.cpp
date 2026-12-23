#include "Dial.hpp"

#include <algorithm>
#include <asio/ip/address.hpp>
#include <cstring>
#include <optional>
#include <system_error>
#include <utility>

namespace engine::net {
	using asio::ip::tcp;

	namespace {
		constexpr size_t MAXIMUM_HOST_BYTES = 253;

		// The endpoints a host written out names, without asking DNS. The first
		// loopback answer varies between machines, so `localhost` is not asked
		// about either.
		std::optional<std::vector<tcp::endpoint>> WrittenEndpoints(std::string_view host, uint16_t port) {
			constexpr std::string_view LOCALHOST = "localhost";
			const bool local =
				std::equal(host.begin(), host.end(), LOCALHOST.begin(), LOCALHOST.end(), [](char a, char b) {
					return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b;
				});
			if (local) {
				return std::vector<tcp::endpoint>{
					{asio::ip::address_v4::loopback(), port}, {asio::ip::address_v6::loopback(), port}
				};
			}
			std::error_code failure;
			const asio::ip::address address = asio::ip::make_address(std::string(host), failure);
			if (failure) {
				return std::nullopt;
			}
			return std::vector<tcp::endpoint>{{address, port}};
		}

		using V6Bytes = asio::ip::address_v6::bytes_type;

		bool StartsWith(const V6Bytes &bytes, std::initializer_list<uint8_t> prefix) {
			return std::equal(prefix.begin(), prefix.end(), bytes.begin());
		}

		bool IsOrdinaryV4(uint8_t first, uint8_t second, uint8_t third, uint8_t fourth) {
			const auto is = [&](uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
				return first == a && second == b && third == c && fourth == d;
			};
			// 0/8 reaches this machine on Linux, and 224/3 is multicast, reserved
			// and broadcast together. The last two answer for Alibaba Cloud and
			// Azure as 169.254.169.254 does for the others.
			return first != 0 && first != 127 && first < 224 && !(first == 169 && second == 254) &&
				   !is(100, 100, 100, 200) && !is(168, 63, 129, 16);
		}

		bool IsOrdinaryV6(const V6Bytes &bytes) {
			const asio::ip::address_v6 value(bytes);
			// NAT64 and 6to4 carry an IPv4 address, and a gateway may deliver
			// there.
			if (value.is_v4_mapped() || StartsWith(bytes, {0x00, 0x64, 0xFF, 0x9B})) {
				return IsOrdinaryV4(bytes[12], bytes[13], bytes[14], bytes[15]);
			}
			if (StartsWith(bytes, {0x20, 0x02})) {
				return IsOrdinaryV4(bytes[2], bytes[3], bytes[4], bytes[5]);
			}
			// The metadata services of AWS, Google Cloud and Oracle Cloud are
			// private addresses here, which a name may otherwise lead to.
			if (StartsWith(bytes, {0xFD, 0x00, 0x0E, 0xC2}) || StartsWith(bytes, {0xFD, 0x20, 0x00, 0xCE}) ||
				StartsWith(bytes, {0xFD, 0x00, 0x00, 0xC1})) {
				return false;
			}
			// `::a.b.c.d` is the retired way to write a mapped address, and no
			// real peer has one. `::1` and `::` begin with those zeros too.
			const bool compatible =
				std::all_of(bytes.begin(), bytes.begin() + 12, [](uint8_t byte) { return byte == 0; });
			return !compatible && !value.is_link_local() && !value.is_multicast();
		}
	}

	Endpoint FromTcp(const tcp::endpoint &endpoint) {
		const asio::ip::address address = endpoint.address();
		if (address.is_v4()) {
			return Endpoint::FromIPv4(address.to_v4().to_bytes(), endpoint.port());
		}
		return Endpoint::FromIPv6(address.to_v6().to_bytes(), endpoint.port());
	}

	tcp::endpoint ToTcp(const Endpoint &endpoint) {
		if (endpoint.Family == AddressFamily::IPv4) {
			asio::ip::address_v4::bytes_type bytes{};
			std::memcpy(bytes.data(), endpoint.Address.data(), bytes.size());
			return {asio::ip::address_v4(bytes), endpoint.Port};
		}
		V6Bytes bytes{};
		std::memcpy(bytes.data(), endpoint.Address.data(), bytes.size());
		return {asio::ip::address_v6(bytes), endpoint.Port};
	}

	bool IsHost(std::string_view host) {
		if (host.empty() || host.size() > MAXIMUM_HOST_BYTES) {
			return false;
		}
		if (host.find(':') != std::string_view::npos) {
			// Checked here because the parser takes any text after a `%` as a
			// scope, a line break included.
			if (host.find_first_not_of("0123456789abcdefABCDEF:.") != std::string_view::npos) {
				return false;
			}
			std::error_code failure;
			const asio::ip::address address = asio::ip::make_address(std::string(host), failure);
			return !failure && address.is_v6();
		}
		return std::ranges::all_of(host, [](char c) {
			return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
				   c == '.' || c == '_';
		});
	}

	bool IsTarget(std::string_view target) {
		return target.starts_with('/') &&
			   std::ranges::all_of(target, [](char c) { return c > ' ' && c < 0x7F && c != '#'; });
	}

	std::string WriteAuthority(std::string_view host, uint16_t port, uint16_t defaultPort) {
		const bool bracketed = host.find(':') != std::string_view::npos;
		std::string authority = bracketed ? "[" : "";
		authority += host;
		authority += bracketed ? "]" : "";
		if (port != defaultPort) {
			authority += ":" + std::to_string(port);
		}
		return authority;
	}

	bool IsOrdinaryAddress(const Endpoint &address) {
		if (address.Family == AddressFamily::IPv6) {
			V6Bytes bytes{};
			std::memcpy(bytes.data(), address.Address.data(), bytes.size());
			return IsOrdinaryV6(bytes);
		}
		const auto byte = [&](size_t index) { return static_cast<uint8_t>(address.Address[index]); };
		return address.IsValid() && IsOrdinaryV4(byte(0), byte(1), byte(2), byte(3));
	}

	void FindEndpoints(
		tcp::resolver &resolver,
		const std::string &host,
		uint16_t port,
		std::function<void(std::string, std::vector<tcp::endpoint>)> done
	) {
		if (auto written = WrittenEndpoints(host, port)) {
			done({}, std::move(*written));
			return;
		}
		resolver.async_resolve(
			host,
			std::to_string(port),
			tcp::resolver::numeric_service,
			[host,
			 done = std::move(done)](std::error_code failure, const tcp::resolver::results_type &found) {
				if (failure) {
					done("could not resolve '" + host + "': " + failure.message(), {});
					return;
				}
				std::vector<tcp::endpoint> usable;
				for (const auto &entry : found) {
					if (IsOrdinaryAddress(FromTcp(entry.endpoint()))) {
						usable.push_back(entry.endpoint());
					}
				}
				if (usable.empty()) {
					done(
						"'" + host +
							"' resolves to an address of this machine, its own network link or its cloud's "
							"metadata service",
						{}
					);
					return;
				}
				done({}, std::move(usable));
			}
		);
	}
}
