#include "Dial.hpp"

#include <algorithm>
#include <asio/io_context.hpp>
#include <asio/ip/address.hpp>
#include <cstring>
#include <optional>
#include <system_error>
#include <utility>

#if !defined(_WIN32)
#include <ifaddrs.h>
#include <netinet/in.h>
#endif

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
			// and broadcast together. 192.0.0/24 is for protocols, and Oracle's
			// first cloud had its metadata there. The last two answer for Alibaba
			// Cloud and Azure as 169.254.169.254 does for the others.
			return first != 0 && first != 127 && first < 224 && !(first == 169 && second == 254) &&
				   !(first == 192 && second == 0 && third == 0) && !is(100, 100, 100, 200) &&
				   !is(168, 63, 129, 16);
		}

		// The IPv4 addresses that an IPv6 form carries, where a gateway may deliver:
		// mapped, NAT64, SIIT and 6to4. Nothing when it is no such form.
		std::optional<std::vector<asio::ip::address_v4>> CarriedAddresses(const V6Bytes &bytes) {
			const auto at = [&](size_t first, size_t second, size_t third, size_t fourth) {
				return asio::ip::address_v4({bytes[first], bytes[second], bytes[third], bytes[fourth]});
			};
			// 64:ff9b:1::/48 is for the NAT64 gateways of one network (RFC 8215),
			// which may put the address after 48, 56, 64 or 96 bits (RFC 6052).
			// Nothing here knows which, so every place that has one counts.
			if (StartsWith(bytes, {0x00, 0x64, 0xFF, 0x9B, 0x00, 0x01})) {
				std::vector<asio::ip::address_v4> found{
					at(6, 7, 9, 10), at(7, 9, 10, 11), at(9, 10, 11, 12), at(12, 13, 14, 15)
				};
				std::erase_if(found, [](const auto &one) { return one.to_bytes()[0] == 0; });
				return found;
			}
			if (asio::ip::address_v6(bytes).is_v4_mapped() || StartsWith(bytes, {0x00, 0x64, 0xFF, 0x9B}) ||
				StartsWith(bytes, {0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0, 0})) {
				return std::vector{at(12, 13, 14, 15)};
			}
			if (StartsWith(bytes, {0x20, 0x02})) {
				return std::vector{at(2, 3, 4, 5)};
			}
			return std::nullopt;
		}

		bool IsOrdinaryV6(const V6Bytes &bytes) {
			const asio::ip::address_v6 value(bytes);
			if (const auto carried = CarriedAddresses(bytes)) {
				return !carried->empty() && std::ranges::all_of(*carried, [](const auto &one) {
					const auto [first, second, third, fourth] = one.to_bytes();
					return IsOrdinaryV4(first, second, third, fourth);
				});
			}
			// Teredo carries two IPv4 addresses, and nobody serves anything there.
			if (StartsWith(bytes, {0x20, 0x01, 0x00, 0x00})) {
				return false;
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

		// Whether a network interface of this machine has the address.
		bool HasInterface(const asio::ip::address &address) {
#if !defined(_WIN32)
			ifaddrs *interfaces = nullptr;
			if (getifaddrs(&interfaces) == 0) {
				bool isOwn = false;
				for (const ifaddrs *one = interfaces; one != nullptr && !isOwn; one = one->ifa_next) {
					if (one->ifa_addr == nullptr) {
						continue;
					}
					if (one->ifa_addr->sa_family == AF_INET && address.is_v4()) {
						sockaddr_in held{};
						std::memcpy(&held, one->ifa_addr, sizeof(held));
						const auto bytes = address.to_v4().to_bytes();
						isOwn = std::memcmp(&held.sin_addr, bytes.data(), bytes.size()) == 0;
					} else if (one->ifa_addr->sa_family == AF_INET6 && address.is_v6()) {
						sockaddr_in6 held{};
						std::memcpy(&held, one->ifa_addr, sizeof(held));
						const auto bytes = address.to_v6().to_bytes();
						isOwn = std::memcmp(&held.sin6_addr, bytes.data(), bytes.size()) == 0;
					}
				}
				freeifaddrs(interfaces);
				return isOwn;
			}
#endif
			// Windows, and a service that may not read the list. A socket binds to
			// its machine's own addresses only, unless Linux was told otherwise,
			// which is why the list is asked first.
			asio::io_context context;
			tcp::socket probe(context);
			const tcp::endpoint wanted(address, 0);
			std::error_code failure;
			probe.open(wanted.protocol(), failure);
			if (!failure) {
				probe.bind(wanted, failure);
			}
			return !failure;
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

	bool IsOwnAddress(const Endpoint &address) {
		const asio::ip::address value = ToTcp(address).address();
		if (value.is_v6()) {
			if (const auto carried = CarriedAddresses(value.to_v6().to_bytes())) {
				return std::ranges::any_of(*carried, [](const auto &one) { return HasInterface(one); });
			}
		}
		return HasInterface(value);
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
					const Endpoint address = FromTcp(entry.endpoint());
					if (IsOrdinaryAddress(address) && !IsOwnAddress(address)) {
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
