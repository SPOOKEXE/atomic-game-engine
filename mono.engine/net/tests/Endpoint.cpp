#include <engine/net/Endpoint.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <set>

using namespace engine;

TEST_SUITE_ID("engine.net.endpoint")

TEST_CASE("local addresses name this machine, once each, without a port", "[net][endpoint]") {
	const auto addresses = net::Endpoint::LocalAddresses();
	REQUIRE_FALSE(addresses.empty());

	bool hasLoopback = false;
	std::set<std::pair<net::AddressFamily, std::array<std::byte, 16>>> seen;
	for (const net::Endpoint &address : addresses) {
		CHECK(address.IsValid());
		CHECK(address.Port == 0);
		CHECK(seen.insert({address.Family, address.Address}).second);
		if (address.Family == net::AddressFamily::IPv4 && address.Address[0] == std::byte{127}) {
			hasLoopback = true;
		}
	}
	CHECK(hasLoopback);
}
