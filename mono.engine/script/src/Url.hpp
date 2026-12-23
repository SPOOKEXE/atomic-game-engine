#pragma once

// The one URL reader, for the services whose scripts name an address.

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>

namespace engine::script {
	inline constexpr size_t MAXIMUM_URL_BYTES = 2048;

	// `scheme://host:port/path?query`, split.
	struct SplitUrl {
		bool Secure = false;
		// IPv6 without brackets.
		std::string Host{};
		uint16_t Port = 0;
		// Starts with `/`.
		std::string Target{};
	};

	// Splits a URL of one of two schemes, or says what is wrong with it. The port
	// left out is 80, or 443 for the secure one.
	//
	// @param plain  The scheme in clear text, such as `ws`.
	// @param secure The one over TLS, such as `wss`.
	// @return What is wrong, or empty.
	inline std::string
	ReadUrl(std::string_view url, std::string_view plain, std::string_view secure, SplitUrl &out) {
		const size_t separator = url.find("://");
		std::string scheme(url.substr(0, separator == std::string_view::npos ? 0 : separator));
		std::ranges::transform(scheme, scheme.begin(), [](char c) {
			return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
		});
		if (scheme != plain && scheme != secure)
			return "the URL starts with " + std::string(plain) + ":// or " + std::string(secure) + "://";
		out.Secure = scheme == secure;
		out.Port = out.Secure ? 443 : 80;

		std::string_view rest = url.substr(separator + 3);
		const size_t authorityEnd = std::min(rest.find_first_of("/?#"), rest.size());
		std::string_view authority = rest.substr(0, authorityEnd);
		rest.remove_prefix(authorityEnd);
		if (rest.find('#') != std::string_view::npos) return "the URL has a #fragment, which is never sent";
		if (authority.find('@') != std::string_view::npos)
			return "the URL has a user name or a password in it";

		std::string_view port;
		if (authority.starts_with('[')) {
			const size_t close = authority.find(']');
			if (close == std::string_view::npos) return "the URL's address has no closing ]";
			out.Host = authority.substr(1, close - 1);
			if (out.Host.find(':') == std::string::npos) return "only an IPv6 address goes in [ ]";
			port = authority.substr(close + 1);
			if (!port.empty() && port.front() != ':') return "the URL's port does not follow its address";
		} else {
			const size_t colon = std::min(authority.find(':'), authority.size());
			out.Host = authority.substr(0, colon);
			port = authority.substr(colon);
		}
		if (out.Host.empty()) return "the URL names no host";
		if (!port.empty()) {
			port.remove_prefix(1);
			uint16_t number = 0;
			const auto read = std::from_chars(port.data(), port.data() + port.size(), number);
			if (read.ec != std::errc() || read.ptr != port.data() + port.size() || number == 0)
				return "the URL's port is not a number from 1 to 65535";
			out.Port = number;
		}
		out.Target = rest.starts_with('/') ? std::string(rest) : "/" + std::string(rest);
		return {};
	}
}
