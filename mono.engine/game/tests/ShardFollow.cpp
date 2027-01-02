#include <engine/core/Bytes.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/ShardFollow.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <string>

TEST_SUITE_ID("engine.game.shardfollow")
TEST_DEPENDS("engine.core.bytes")

using namespace engine::game;

namespace {
	ShardFollowMessage Whole(ShardFollowKind kind, const char *world = "Town~1") {
		ShardFollowMessage message;
		message.Kind = kind;
		message.World = world;
		if (kind == ShardFollowKind::Ask || kind == ShardFollowKind::Standby) return message;
		message.Token.fill(std::byte{7});
		if (kind == ShardFollowKind::Route) {
			message.Port = 47001;
			message.Address = "127.0.0.1";
			message.Identity.Value.fill(9);
		}
		if (kind == ShardFollowKind::Claimed) {
			message.Player = engine::ecs::Entity{41};
			message.InputThrough = 900;
		}
		return message;
	}

	bool Reads(std::span<const std::byte> bytes) {
		ShardFollowMessage out;
		return DecodeShardFollow(bytes, out);
	}
}

TEST_CASE("each message of a border crossing survives the wire and nothing else does", "[game][shards]") {
	for (int kind = 0; kind <= static_cast<int>(ShardFollowKind::Refused); kind++) {
		const ShardFollowMessage sent = Whole(static_cast<ShardFollowKind>(kind));
		const auto bytes = EncodeShardFollow(sent);
		REQUIRE_FALSE(bytes.empty());
		ShardFollowMessage back;
		REQUIRE(DecodeShardFollow(bytes, back));
		CHECK(back == sent);
		for (size_t size = 0; size < bytes.size(); size++)
			CHECK_FALSE(Reads(std::span(bytes).first(size)));
		auto longer = bytes;
		longer.push_back(std::byte{});
		CHECK_FALSE(Reads(longer));
	}
	auto unknown = EncodeShardFollow(Whole(ShardFollowKind::Ready));
	unknown[1] = std::byte{200};
	CHECK_FALSE(Reads(unknown));

	const auto refused = [](ShardFollowKind kind, const std::function<void(ShardFollowMessage &)> &spoil) {
		ShardFollowMessage message = Whole(kind);
		spoil(message);
		return EncodeShardFollow(message).empty();
	};
	CHECK(refused(ShardFollowKind::Ask, [](auto &message) { message.World.clear(); }));
	CHECK(refused(ShardFollowKind::Ask, [](auto &message) { message.World.assign(300, 'a'); }));
	CHECK(refused(ShardFollowKind::Route, [](auto &message) { message.Port = 0; }));
	CHECK(refused(ShardFollowKind::Route, [](auto &message) { message.Address = "a.name.to.look.up"; }));
	CHECK(refused(ShardFollowKind::Route, [](auto &message) { message.Identity = {}; }));
	CHECK(refused(ShardFollowKind::Claim, [](auto &message) { message.Token = {}; }));
	CHECK(refused(ShardFollowKind::Claimed, [](auto &message) { message.Player = {}; }));

	// The longest name the length field can claim, with nothing behind it.
	engine::core::ByteWriter claim;
	claim.WriteUInt8(static_cast<uint8_t>(PlayMessage::ShardFollow));
	claim.WriteUInt8(static_cast<uint8_t>(ShardFollowKind::Ask));
	claim.WriteUInt32(UINT32_MAX);
	CHECK_FALSE(Reads(claim.Bytes()));
}

TEST_CASE(
	"a client is ready for the shards it was told of and claims where its player went", "[game][shards]"
) {
	ShardFollower follower;
	const auto route = [](const char *world) {
		return EncodeShardFollow(Whole(ShardFollowKind::Route, world));
	};
	CHECK_FALSE(follower.Hear({}, 0.0));
	REQUIRE(follower.Hear(route("Town~1"), 0.0));
	REQUIRE(follower.Hear(route("Town~2"), 0.0));
	REQUIRE(follower.Shards(1.0).size() == 2);

	// It is owed once for each time the host asks.
	CHECK_FALSE(follower.ReadyFor("Town~1").empty());
	follower.MarkTold("Town~1");
	CHECK(follower.ReadyFor("Town~1").empty());
	REQUIRE(follower.Hear(route("Town~1"), 15.0));
	CHECK_FALSE(follower.ReadyFor("Town~1").empty());
	// Nobody spoke of the other one again.
	REQUIRE(follower.Shards(SHARD_STANDBY_SECONDS + 1.0).size() == 1);
	CHECK(follower.Claim().empty());

	// A host cannot make a client hold more connections than there are borders.
	for (int shard = 2; shard < 40; shard++)
		REQUIRE(follower.Hear(route(("Town~" + std::to_string(shard)).c_str()), 16.0));
	CHECK(follower.Shards(16.0).size() == ShardFollower::MAXIMUM_ROUTES);

	ShardFollowMessage crossed = Whole(ShardFollowKind::Crossed);
	crossed.Token.fill(std::byte{8});
	REQUIRE(follower.Hear(EncodeShardFollow(crossed), 17.0));
	CHECK(follower.Crossed() == "Town~1");
	ShardFollowMessage claim;
	REQUIRE(DecodeShardFollow(follower.Claim(), claim));
	CHECK(claim.Kind == ShardFollowKind::Claim);
	CHECK(claim.Token == crossed.Token);
	CHECK_FALSE(follower.Answer(EncodeShardFollow(Whole(ShardFollowKind::Claimed, "Town~3"))));
	const auto answer = follower.Answer(EncodeShardFollow(Whole(ShardFollowKind::Claimed)));
	REQUIRE(answer);
	CHECK(answer->InputThrough == 900);
	CHECK_FALSE(follower.Overdue(20.0));
	CHECK(follower.Overdue(17.0 + SHARD_CLAIM_SECONDS));
	follower.Arrived();
	CHECK(follower.Crossed().empty());
	CHECK(follower.Shards(20.0).empty());

	// The host died. It asks where it could have gone, and nowhere it could not.
	CHECK_FALSE(follower.HostLost(30.0));
	REQUIRE(follower.Hear(route("Town~1"), 30.0));
	CHECK_FALSE(follower.HostLost(30.0));
	follower.MarkTold("Town~1");
	CHECK(follower.HostLost(30.0));
	CHECK(follower.Crossed() == "Town~1");
}
