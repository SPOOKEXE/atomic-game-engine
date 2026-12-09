#include <engine/net/ConnectionId.hpp>
#include <engine/net/Enums.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

TEST_SUITE_ID("engine.net.enums")

using engine::net::ChannelKind;
using engine::net::ConnectionId;
using engine::net::ConnectionState;
using engine::net::Describe;
using engine::net::DisconnectReason;

TEST_CASE("every state, reason and channel has its own name", "[net][enums]") {
	// Names are the format and numbers are not, so every value has to have one -
	// a `?` in a log is a value somebody has to trace back to a switch. Two
	// sharing a name would make a log ambiguous in exactly the situation a log
	// is being read.
	std::vector<std::string_view> names;
	for (const ConnectionState state :
		 {ConnectionState::Connecting,
		  ConnectionState::Connected,
		  ConnectionState::Disconnecting,
		  ConnectionState::Disconnected})
		names.push_back(Describe(state));
	for (const DisconnectReason reason :
		 {DisconnectReason::Requested,
		  DisconnectReason::TimedOut,
		  DisconnectReason::HandshakeFailed,
		  DisconnectReason::ProtocolError,
		  DisconnectReason::BudgetExceeded,
		  DisconnectReason::Shutdown})
		names.push_back(Describe(reason));
	for (const std::string_view name : names)
		CHECK(name != "?");
	const std::unordered_set<std::string_view> unique(names.begin(), names.end());
	CHECK(unique.size() == names.size());

	CHECK(std::string(Describe(DisconnectReason::None)) != "?");
	for (const ChannelKind kind : {ChannelKind::Unreliable, ChannelKind::Reliable, ChannelKind::Handshake})
		CHECK(std::string(Describe(kind)) != "?");
}

TEST_CASE("unreliable is the default channel", "[net][enums]") {
	// A design commitment rather than an accident of ordering: a late position
	// update is worse than a dropped one, because the next is already on its way
	// and is more correct than the one being waited for.
	CHECK(ChannelKind{} == ChannelKind::Unreliable);
}

TEST_CASE("a connection id is valid only once issued, and a reconnect is a new one", "[net][enums]") {
	CHECK_FALSE(ConnectionId{}.IsValid());
	CHECK(ConnectionId{0, 1}.IsValid());
	CHECK(ConnectionId{5, 3}.IsValid());
	// Generation zero is never issued, so a zeroed handle cannot be mistaken for
	// slot zero's first connection.
	CHECK_FALSE(ConnectionId{5, 0}.IsValid());

	// The same slot, reused. A caller holding the old handle gets a refusal
	// rather than the new player's connection.
	const ConnectionId before{7, 1};
	const ConnectionId after{7, 2};
	CHECK_FALSE(before == after);
	CHECK(before < after);

	// Three distinct connections. A hash folding only the index would collapse
	// the first two, and a host that reused a slot would then lose track of the
	// connection sitting in it.
	std::unordered_set<ConnectionId> live;
	live.insert(ConnectionId{1, 1});
	live.insert(ConnectionId{1, 2});
	live.insert(ConnectionId{2, 1});
	live.insert(ConnectionId{1, 1});
	CHECK(live.size() == 3);
	CHECK(live.count(ConnectionId{1, 2}) == 1);
	CHECK(live.count(ConnectionId{9, 9}) == 0);
}
