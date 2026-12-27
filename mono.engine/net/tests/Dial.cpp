// Where a name may lead, with names the operating system turns into an address
// by itself: an IPv4 address written as one number is not a literal address
// here, and no DNS server is asked for it.

#include "../src/Dial.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <asio/io_context.hpp>
#include <asio/ip/udp.hpp>
#include <optional>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.net.dial")

namespace {
	using namespace engine::net;

	struct Found {
		std::string Error;
		std::vector<asio::ip::tcp::endpoint> Endpoints;
	};

	Found Find(const std::string &host) {
		asio::io_context context;
		asio::ip::tcp::resolver resolver(context);
		Found found;
		FindEndpoints(
			resolver, host, 80, [&](std::string error, std::vector<asio::ip::tcp::endpoint> places) {
				found = {std::move(error), std::move(places)};
			}
		);
		context.run();
		return found;
	}

	// This machine's address on its network, if it has one. A UDP socket that
	// connects sends nothing.
	std::optional<asio::ip::address_v4> AddressOnNetwork() {
		asio::io_context context;
		asio::ip::udp::socket socket(context);
		std::error_code failure;
		socket.connect({asio::ip::make_address_v4("192.0.2.1"), 9}, failure);
		if (failure) {
			return std::nullopt;
		}
		const auto local = socket.local_endpoint(failure);
		return failure ? std::nullopt : std::optional(local.address().to_v4());
	}
}

TEST_CASE("a name leads to no address of this machine", "[net][dial]") {
	const auto numbered = [](const asio::ip::address_v4 &address) {
		return std::to_string(address.to_uint());
	};

	// Another machine's address is used, private or not.
	for (const char *text : {"192.0.2.1", "10.254.253.252"}) {
		const auto address = asio::ip::make_address_v4(text);
		const Found other = Find(numbered(address));
		INFO(other.Error);
		REQUIRE_FALSE(other.Endpoints.empty());
		CHECK(other.Endpoints.front().address() == address);
	}
	CHECK(Find(numbered(asio::ip::address_v4::loopback())).Error.find("this machine") != std::string::npos);

	const std::optional<asio::ip::address_v4> own = AddressOnNetwork();
	if (!own) {
		SKIP("this machine is on no network");
	}
	INFO(own->to_string());
	const Found refused = Find(numbered(*own));
	CHECK(refused.Endpoints.empty());
	CHECK(refused.Error.find("this machine") != std::string::npos);
	// Written out, it is what the person running the program listed.
	CHECK(Find(own->to_string()).Endpoints.size() == 1);
}
