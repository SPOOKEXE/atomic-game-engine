#include "Handshake.hpp"

#include <algorithm>
#include <asio/ip/address.hpp>
#include <cryptopp/base64.h>
#include <cryptopp/filters.h>
#include <cryptopp/sha.h>
#include <cstring>
#include <optional>
#include <utility>

namespace engine::net::websocket {
	namespace {
		constexpr size_t MAXIMUM_HOST_BYTES = 253;

		char LowerCase(char value) {
			return value >= 'A' && value <= 'Z' ? static_cast<char>(value - 'A' + 'a') : value;
		}

		bool SameText(std::string_view left, std::string_view right) {
			return std::equal(left.begin(), left.end(), right.begin(), right.end(), [](char a, char b) {
				return LowerCase(a) == LowerCase(b);
			});
		}

		std::string Base64(std::span<const std::byte> bytes) {
			std::string encoded;
			CryptoPP::StringSource(
				reinterpret_cast<const CryptoPP::byte *>(bytes.data()),
				bytes.size(),
				true,
				new CryptoPP::Base64Encoder(new CryptoPP::StringSink(encoded), false)
			);
			return encoded;
		}

		// Sixteen bytes in base64 are 22 characters and `==`.
		bool IsKey(std::string_view key) {
			return key.size() == 24 && key.ends_with("==") &&
				   std::all_of(key.begin(), key.begin() + 22, [](char c) {
					   return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
							  c == '+' || c == '/';
				   });
		}

		// The value of a field that may appear once. Two of them are one message
		// that two readers can take differently, so that counts as missing.
		std::optional<std::string_view>
		FindOnce(const std::vector<http::Header> &headers, std::string_view name) {
			std::optional<std::string_view> found;
			for (const http::Header &header : headers) {
				if (header.Name != name) {
					continue;
				}
				if (found) {
					return std::nullopt;
				}
				found = header.Value;
			}
			return found;
		}

		size_t CountOf(const std::vector<http::Header> &headers, std::string_view name) {
			return static_cast<size_t>(std::ranges::count(headers, name, &http::Header::Name));
		}

		// Whether a comma-separated field, in one line or several, lists a token.
		bool Lists(const std::vector<http::Header> &headers, std::string_view name, std::string_view token) {
			for (const http::Header &header : headers) {
				if (header.Name != name) {
					continue;
				}
				std::string_view rest = header.Value;
				while (!rest.empty()) {
					const size_t comma = std::min(rest.find(','), rest.size());
					std::string_view item = rest.substr(0, comma);
					rest.remove_prefix(std::min(comma + 1, rest.size()));
					const size_t first = item.find_first_not_of(" \t");
					if (first == std::string_view::npos) {
						continue;
					}
					item = item.substr(first, item.find_last_not_of(" \t") - first + 1);
					if (SameText(item, token)) {
						return true;
					}
				}
			}
			return false;
		}

		http::MessageLimits UpgradeLimits(size_t maximumBytes) {
			return {
				.RequestLineBytes = maximumBytes / 2,
				.HeaderBytes = maximumBytes / 2,
				.HeaderCount = 64,
				.BodyBytes = 0,
			};
		}

		HandshakeResult Refuse(std::string error) {
			HandshakeResult result;
			result.What = HandshakeResult::Kind::Refused;
			result.Error = std::move(error);
			return result;
		}

		HandshakeResult RefuseWith(std::string_view status, std::string error, std::string_view extra = {}) {
			HandshakeResult result = Refuse(std::move(error));
			result.Reply = "HTTP/1.1 " + std::string(status) +
						   "\r\nConnection: close\r\nContent-Length: 0\r\n" + std::string(extra) + "\r\n";
			return result;
		}
	}

	std::string MakeKey(const std::array<std::byte, 16> &random) {
		return Base64(random);
	}

	std::string AcceptKey(std::string_view key) {
		static constexpr std::string_view MAGIC = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
		const std::string source = std::string(key) + std::string(MAGIC);
		std::array<std::byte, CryptoPP::SHA1::DIGESTSIZE> digest{};
		CryptoPP::SHA1().CalculateDigest(
			reinterpret_cast<CryptoPP::byte *>(digest.data()),
			reinterpret_cast<const CryptoPP::byte *>(source.data()),
			source.size()
		);
		return Base64(digest);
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

	bool IsOrdinaryAddress(const Endpoint &address) {
		if (address.Family == AddressFamily::IPv6) {
			asio::ip::address_v6::bytes_type bytes{};
			std::memcpy(bytes.data(), address.Address.data(), bytes.size());
			const asio::ip::address_v6 value(bytes);
			if (value.is_v4_mapped()) {
				return IsOrdinaryAddress(
					Endpoint::FromIPv4({bytes[12], bytes[13], bytes[14], bytes[15]}, address.Port)
				);
			}
			// `::a.b.c.d` is the retired way to write the same thing, and no
			// real peer has one. `::1` and `::` begin with those zeros too.
			const bool compatible =
				std::all_of(bytes.begin(), bytes.begin() + 12, [](uint8_t byte) { return byte == 0; });
			return !compatible && !value.is_link_local() && !value.is_multicast();
		}
		// 0/8 reaches this machine on Linux, and 224/3 is multicast, reserved
		// and broadcast together.
		const auto first = static_cast<uint8_t>(address.Address[0]);
		const auto second = static_cast<uint8_t>(address.Address[1]);
		return address.IsValid() && first != 0 && first != 127 && first < 224 &&
			   !(first == 169 && second == 254);
	}

	HandshakeResult ReadUpgradeRequest(
		std::span<const std::byte> input, size_t maximumBytes, std::span<const std::string> origins
	) {
		http::Request request;
		size_t consumed = 0;
		switch (http::ParseRequest(input, UpgradeLimits(maximumBytes), request, consumed)) {
		case http::ParseResult::Incomplete:
			return {};
		case http::ParseResult::TooLarge:
			return RefuseWith("431 Request Header Fields Too Large", "the request is too large");
		case http::ParseResult::Malformed:
			return RefuseWith("400 Bad Request", "the request is malformed");
		case http::ParseResult::Ok:
			break;
		}

		if (request.Verb != http::Method::Get || !Lists(request.Headers, "upgrade", "websocket") ||
			!Lists(request.Headers, "connection", "upgrade")) {
			return RefuseWith(
				"426 Upgrade Required", "the request is not a WebSocket upgrade", "Upgrade: websocket\r\n"
			);
		}
		if (FindOnce(request.Headers, "sec-websocket-version") != "13") {
			return RefuseWith(
				"426 Upgrade Required",
				"the request is for another WebSocket version",
				"Upgrade: websocket\r\nSec-WebSocket-Version: 13\r\n"
			);
		}
		const std::optional<std::string_view> key = FindOnce(request.Headers, "sec-websocket-key");
		if (!key || !IsKey(*key) || !FindOnce(request.Headers, "host")) {
			return RefuseWith("400 Bad Request", "the request has a bad key or host");
		}

		// An origin sent twice is refused with the ones not listed.
		std::string origin;
		if (CountOf(request.Headers, "origin") != 0) {
			origin = FindOnce(request.Headers, "origin").value_or("");
			const bool admitted = !origin.empty() && std::ranges::any_of(origins, [&](const auto &allowed) {
				return allowed == "*" || SameText(allowed, origin);
			});
			if (!admitted) {
				return RefuseWith("403 Forbidden", "the origin is not allowed");
			}
		}

		HandshakeResult result;
		result.What = HandshakeResult::Kind::Accepted;
		result.Consumed = consumed;
		result.Reply = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
					   "Sec-WebSocket-Accept: " +
					   AcceptKey(*key) + "\r\n\r\n";
		result.Info.Target = std::move(request.Target);
		result.Info.Origin = std::move(origin);
		return result;
	}

	std::string
	WriteUpgradeRequest(std::string_view host, uint16_t port, std::string_view target, std::string_view key) {
		std::string request = "GET ";
		request += target;
		request += " HTTP/1.1\r\nHost: ";
		const bool bracketed = host.find(':') != std::string_view::npos;
		request += bracketed ? "[" : "";
		request += host;
		request += bracketed ? "]" : "";
		if (port != 80) {
			request += ":" + std::to_string(port);
		}
		request += "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
				   "Sec-WebSocket-Key: ";
		request += key;
		request += "\r\n\r\n";
		return request;
	}

	HandshakeResult
	ReadUpgradeResponse(std::span<const std::byte> input, size_t maximumBytes, std::string_view key) {
		http::ResponseHead head;
		size_t consumed = 0;
		http::MessageLimits limits = UpgradeLimits(maximumBytes);
		// A refusal may describe a page. Its length is read and never waited for.
		limits.BodyBytes = UINT64_MAX;
		switch (http::ParseResponseHead(input, limits, head, consumed)) {
		case http::ParseResult::Incomplete:
			return {};
		case http::ParseResult::TooLarge:
			return Refuse("the server's answer is too large");
		case http::ParseResult::Malformed:
			return Refuse("the server's answer is malformed");
		case http::ParseResult::Ok:
			break;
		}

		// A redirect is a refusal too. Following one would leave the address the
		// host allowed.
		if (head.Code != 101) {
			return Refuse("the server answered HTTP " + std::to_string(head.Code));
		}
		if (!Lists(head.Headers, "upgrade", "websocket") || !Lists(head.Headers, "connection", "upgrade")) {
			return Refuse("the server did not switch to WebSocket");
		}
		if (FindOnce(head.Headers, "sec-websocket-accept") != AcceptKey(key)) {
			return Refuse("the server answered another request's key");
		}
		if (CountOf(head.Headers, "sec-websocket-extensions") != 0 ||
			CountOf(head.Headers, "sec-websocket-protocol") != 0) {
			return Refuse("the server chose an extension or a protocol nobody offered");
		}

		HandshakeResult result;
		result.What = HandshakeResult::Kind::Accepted;
		result.Consumed = consumed;
		return result;
	}
}
