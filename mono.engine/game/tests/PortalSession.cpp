#include <engine/core/Bytes.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>

TEST_SUITE_ID("engine.game.portalsession")

namespace {
	using namespace engine;

	game::PortalResume Claim(uint64_t sequence = 7) {
		game::PortalResume claim;
		claim.Transfer = {"near", 100, sequence};
		claim.Destination = "far";
		claim.DestinationIncarnation = 200;
		claim.SourceSession = 300;
		claim.Capability.fill(std::byte{42});
		return claim;
	}

	assets::PublicKey Identity() {
		assets::PublicKey key;
		key.Value.fill(23);
		return key;
	}
}

TEST_CASE(
	"portal session messages preserve owned values and refuse partial decoding", "[game][portal-session]"
) {
	for (const auto kind :
		 {game::PortalSessionKind::Fresh,
		  game::PortalSessionKind::Resume,
		  game::PortalSessionKind::Ready,
		  game::PortalSessionKind::Commit,
		  game::PortalSessionKind::Committed,
		  game::PortalSessionKind::Transfer,
		  game::PortalSessionKind::Refused,
		  game::PortalSessionKind::LeaseRequest,
		  game::PortalSessionKind::LeaseRoute,
		  game::PortalSessionKind::Proceed,
		  game::PortalSessionKind::Crossed,
		  game::PortalSessionKind::Motion,
		  game::PortalSessionKind::LeaseAdopted,
		  game::PortalSessionKind::Approach}) {
		CAPTURE(kind);
		game::PortalSessionMessage message;
		message.Kind = kind;
		message.Attempt = 77;
		message.Player = ecs::Entity(53);
		message.World = "far";
		message.Destination = "next";
		message.Seam = "far/Portal|next/Portal";
		message.Claim = Claim();
		message.Through.Origin = {1, 2, 3};
		message.Through.Frame = core::CFrame({4, 5, 6}) * core::CFrame::Angles(.2f, .3f, .4f);
		message.Through.Scale = 1.5f;
		message.Identity = Identity();
		message.Port = 9000;
		message.Address = "2001:db8::9";
		message.Reach = 128.0f;
		message.Diagnostic = "destination was recreated";
		if (kind == game::PortalSessionKind::Ready || kind == game::PortalSessionKind::Committed ||
			kind == game::PortalSessionKind::Crossed) {
			script::PortalTransferFence fence;
			fence.TopologyRevision = 1;
			fence.AuthorityEpoch = 2;
			fence.PrepareRevision = 3;
			fence.BaselineId = 4;
			fence.BaselineHash.Digest[0] = 5;
			fence.H = {"portal-clock", 6, 7};
			message.Fence = fence;
		}
		if (kind == game::PortalSessionKind::Motion) {
			script::PortalTransferMotion motion;
			motion.DestinationIncarnation = message.Claim.DestinationIncarnation;
			motion.DestinationTick = 123;
			motion.InputTick = 9000;
			motion.Frame = message.Through.Frame;
			motion.Linear = {1, 2, 3};
			motion.Angular = {4, 5, 6};
			motion.WalkSpeed = 16;
			motion.JumpSpeed = 7;
			motion.Grounded = true;
			message.Motion = motion;
		}
		const auto bytes = game::EncodePortalSession(message);
		REQUIRE_FALSE(bytes.empty());
		game::PortalSessionMessage decoded;
		REQUIRE(game::DecodePortalSession(bytes, decoded));
		CHECK(decoded.Kind == kind);
		CHECK(decoded.Attempt == message.Attempt);
		const bool route = kind == game::PortalSessionKind::Transfer ||
						   kind == game::PortalSessionKind::LeaseRoute ||
						   kind == game::PortalSessionKind::Approach;
		CHECK(decoded.Address == (route ? message.Address : ""));
		CHECK(decoded.Reach == (kind == game::PortalSessionKind::Approach ? message.Reach : 0.0f));
		CHECK(game::EncodePortalSession(decoded) == bytes);
		for (size_t length = 0; length < bytes.size(); length++) {
			decoded.Attempt = 999;
			CHECK_FALSE(game::DecodePortalSession(std::span(bytes).first(length), decoded));
			CHECK(decoded.Attempt == 999);
		}
		auto trailing = bytes;
		trailing.push_back(std::byte{0});
		CHECK_FALSE(game::DecodePortalSession(trailing, decoded));
	}
}

TEST_CASE("portal session wire validates names mapping identity and capability", "[game][portal-session]") {
	game::PortalSessionMessage message;
	message.Kind = game::PortalSessionKind::Transfer;
	message.Attempt = 1;
	message.Claim = Claim();
	message.Identity = Identity();
	message.Port = 9000;
	REQUIRE_FALSE(game::EncodePortalSession(message).empty());
	SECTION("nonfinite or invalid mapping") {
		message.Through.Scale = std::numeric_limits<float>::infinity();
		CHECK(game::EncodePortalSession(message).empty());
		message.Through.Scale = -1;
		CHECK(game::EncodePortalSession(message).empty());
	}
	SECTION("unbounded world name") {
		message.Claim.Destination.assign(257, 'a');
		CHECK(game::EncodePortalSession(message).empty());
	}
	SECTION("a destination address that is not a bare numeric one") {
		message.World = "near";
		message.Destination = "far";
		message.Seam = "near/Portal|far/Portal";
		for (const auto kind :
			 {game::PortalSessionKind::Transfer,
			  game::PortalSessionKind::LeaseRoute,
			  game::PortalSessionKind::Approach}) {
			CAPTURE(kind);
			message.Kind = kind;
			message.Address = "198.51.100.4";
			const auto numeric = game::EncodePortalSession(message);
			REQUIRE_FALSE(numeric.empty());
			game::PortalSessionMessage decoded;
			REQUIRE(game::DecodePortalSession(numeric, decoded));
			CHECK(decoded.Address == message.Address);

			// The address is the last field, so a hostile one replaces the tail.
			const std::span<const std::byte> head(
				numeric.data(), numeric.size() - message.Address.size() - sizeof(uint32_t)
			);
			const std::string overlong = "1.2.3.4" + std::string(1024, '0');
			for (const std::string &hostile :
				 {std::string("play.example"), std::string("1.2.3.4:80"), std::string("[::1]"), overlong}) {
				CAPTURE(hostile);
				core::ByteWriter writer;
				writer.WriteRaw(head.data(), head.size());
				writer.WriteString(hostile);
				CHECK_FALSE(game::DecodePortalSession(writer.Bytes(), decoded));
				message.Address = hostile;
				CHECK(game::EncodePortalSession(message).empty());
			}
			// The same splice with an empty address decodes, so the refusals above
			// are about the text and not the splice.
			core::ByteWriter writer;
			writer.WriteRaw(head.data(), head.size());
			writer.WriteString("");
			REQUIRE(game::DecodePortalSession(writer.Bytes(), decoded));
			CHECK(decoded.Address.empty());
		}
	}
	SECTION("empty capability or unknown destination incarnation") {
		message.Claim.Capability.fill(std::byte{0});
		CHECK(game::EncodePortalSession(message).empty());
		message.Claim = Claim();
		message.Claim.DestinationIncarnation = 0;
		CHECK(game::EncodePortalSession(message).empty());
		message.Kind = game::PortalSessionKind::LeaseRequest;
		CHECK_FALSE(game::EncodePortalSession(message).empty());
	}
}

TEST_CASE("portal admission binds exact incarnation identity and exclusive peer", "[game][portal-session]") {
	game::PortalSessionLeases leases;
	const auto claim = Claim();
	const auto identity = Identity();
	const ecs::Entity player(53);
	REQUIRE(leases.Offer(claim, identity, 10));
	SECTION("wrong identity") {
		auto wrong = identity;
		wrong.Value[0]++;
		CHECK_FALSE(leases.Reserve(claim, wrong, 1, player, 11));
	}
	SECTION("recreated destination") {
		auto wrong = claim;
		wrong.DestinationIncarnation++;
		CHECK_FALSE(leases.Reserve(wrong, identity, 1, player, 11));
	}
	SECTION("wrong source session or capability") {
		auto wrong = claim;
		wrong.SourceSession++;
		CHECK_FALSE(leases.Reserve(wrong, identity, 1, player, 11));
		wrong = claim;
		wrong.Capability[31] ^= std::byte{1};
		CHECK_FALSE(leases.Reserve(wrong, identity, 1, player, 11));
	}
	SECTION("exclusive idempotent commit and reconnect after lost acknowledgement") {
		REQUIRE(leases.Reserve(claim, identity, 1, player, 11));
		CHECK_FALSE(leases.Committed(claim, 1, 11));
		CHECK_FALSE(leases.Reserve(claim, identity, 2, player, 11));
		REQUIRE(leases.Commit(claim, 1, 12));
		CHECK(leases.Commit(claim, 1, 13));
		CHECK(leases.Committed(claim, 1, 13));
		leases.Drop(1);
		REQUIRE(leases.Reserve(claim, identity, 2, player, 14));
		CHECK(leases.Committed(claim, 2, 14));
		CHECK(leases.Player(claim, 2, 14) == player);
		CHECK_FALSE(leases.Reserve(claim, identity, 2, ecs::Entity(54), 14));
	}
	SECTION("failed join releases reservation and expiry does not depend on simulation ticks") {
		REQUIRE(leases.Reserve(claim, identity, 1, player, 11));
		leases.Drop(1);
		REQUIRE(leases.Reserve(claim, identity, 2, player, 12));
		CHECK_FALSE(leases.Commit(claim, 2, 40));
		CHECK_FALSE(leases.Player(claim, 2, 40).has_value());
		leases.Expire(40);
		CHECK(leases.Size() == 0);
	}
}

TEST_CASE(
	"portal admission caps resident leases without losing existing reservations", "[game][portal-session]"
) {
	game::PortalSessionLeases leases;
	for (size_t index = 0; index < game::PortalSessionLeases::MAXIMUM_LEASES; index++) {
		REQUIRE(leases.Offer(Claim(index + 1), Identity(), 1));
	}
	CHECK_FALSE(leases.Offer(Claim(1000), Identity(), 1));
	CHECK(leases.Reserve(Claim(1), Identity(), 1, ecs::Entity(53), 2));
	leases.Expire(31);
	CHECK(leases.Size() == 0);
	CHECK(leases.Offer(Claim(1000), Identity(), 31));
}

TEST_CASE(
	"a full lease table gives up its oldest arrival and never one under way", "[game][portal-session]"
) {
	game::PortalSessionLeases leases;
	const auto arrive = [&](uint64_t transfer, double now) {
		return leases.Reserve(Claim(transfer), Identity(), transfer, ecs::Entity(100 + transfer), now) &&
			   leases.Commit(Claim(transfer), transfer, now);
	};
	// The first is under way, and the second's source has not heard yet.
	for (uint64_t transfer = 1; transfer <= game::PortalSessionLeases::MAXIMUM_LEASES; transfer++)
		REQUIRE(leases.Offer(Claim(transfer), Identity(), 1 + 0.01 * double(transfer)));
	for (uint64_t transfer = 2; transfer <= game::PortalSessionLeases::MAXIMUM_LEASES; transfer++)
		REQUIRE(arrive(transfer, 2));
	REQUIRE(leases.Offer(Claim(2), Identity(), 3));

	// Three times the table in one lifetime, each settled before the next.
	for (uint64_t transfer = 1000; transfer < 1000 + 3 * game::PortalSessionLeases::MAXIMUM_LEASES;
		 transfer++) {
		const double now = 3 + 0.01 * double(transfer - 1000);
		REQUIRE(leases.Offer(Claim(transfer), Identity(), now));
		REQUIRE(arrive(transfer, now));
		CHECK(leases.Size() == game::PortalSessionLeases::MAXIMUM_LEASES);
		if (transfer == 1000) {
			CHECK_FALSE(leases.Adopted(Claim(3), Identity(), now));
			CHECK(leases.Adopted(Claim(2), Identity(), now));
		}
	}
	CHECK(leases.Reserve(Claim(1), Identity(), 1, ecs::Entity(53), 6));
}

TEST_CASE("one portal connection reserves only one transferred player", "[game][portal-session]") {
	game::PortalSessionLeases leases;
	REQUIRE(leases.Offer(Claim(1), Identity(), 1));
	REQUIRE(leases.Offer(Claim(2), Identity(), 1));
	CHECK_FALSE(leases.Reserved(7, 1));
	REQUIRE(leases.Reserve(Claim(1), Identity(), 7, ecs::Entity(53), 2));
	CHECK(leases.Reserved(7, 2));
	CHECK_FALSE(leases.Reserve(Claim(2), Identity(), 7, ecs::Entity(54), 2));
	leases.Drop(7);
	CHECK_FALSE(leases.Reserved(7, 2));
	CHECK(leases.Reserve(Claim(2), Identity(), 7, ecs::Entity(54), 2));
	CHECK_FALSE(leases.Reserved(7, 31));
}

TEST_CASE("an invalid disconnect cannot release a waiting portal admission", "[game][portal-session]") {
	game::PortalSessionLeases leases;
	const auto claim = Claim();
	const auto identity = Identity();
	const ecs::Entity player(53);
	REQUIRE(leases.Offer(claim, identity, 1));
	REQUIRE(leases.Reserve(claim, identity, 7, player, 2));

	// A transport restart can surface its empty peer slot before it has bound a
	// replacement. Keep the live reservation owned by its original connection.
	leases.Drop(0);
	CHECK(leases.Reserved(7, 2));
	CHECK(leases.Player(claim, 7, 2) == player);
	CHECK_FALSE(leases.Reserve(claim, identity, 8, player, 2));
}

TEST_CASE(
	"portal session motion requires the matching destination and finite pose", "[game][portal-session]"
) {
	using namespace engine;
	game::PortalSessionMessage message;
	message.Kind = game::PortalSessionKind::Motion;
	message.Attempt = 1;
	message.Claim = Claim();
	CHECK(game::EncodePortalSession(message).empty());
	script::PortalTransferMotion motion;
	motion.DestinationIncarnation = message.Claim.DestinationIncarnation;
	motion.DestinationTick = 1;
	message.Motion = motion;
	REQUIRE_FALSE(game::EncodePortalSession(message).empty());
	++message.Motion->DestinationIncarnation;
	CHECK(game::EncodePortalSession(message).empty());
	message.Motion = motion;
	message.Motion->Linear.X = std::numeric_limits<float>::quiet_NaN();
	CHECK(game::EncodePortalSession(message).empty());
	message.Motion = motion;
	message.Motion->DestinationTick = 0;
	CHECK(game::EncodePortalSession(message).empty());
}

TEST_CASE("portal adoption reports only committed matching live leases", "[game][portal-session]") {
	game::PortalSessionLeases leases;
	const auto claim = Claim();
	const auto identity = Identity();
	REQUIRE(leases.Offer(claim, identity, 10));
	CHECK_FALSE(leases.Adopted(claim, identity, 11));
	REQUIRE(leases.Reserve(claim, identity, 1, ecs::Entity(53), 11));
	CHECK_FALSE(leases.Adopted(claim, identity, 11));
	REQUIRE(leases.Commit(claim, 1, 12));
	CHECK(leases.Adopted(claim, identity, 12));
	auto wrongIdentity = identity;
	wrongIdentity.Value[0]++;
	CHECK_FALSE(leases.Adopted(claim, wrongIdentity, 12));
	auto wrongClaim = claim;
	wrongClaim.Capability[0] ^= std::byte{1};
	CHECK_FALSE(leases.Adopted(wrongClaim, identity, 12));
	wrongClaim = claim;
	wrongClaim.DestinationIncarnation++;
	CHECK_FALSE(leases.Adopted(wrongClaim, identity, 12));
	leases.Drop(1);
	CHECK(leases.Adopted(claim, identity, 13));
	REQUIRE(leases.Offer(claim, identity, 39));
	CHECK(leases.Adopted(claim, identity, 40));
	CHECK_FALSE(leases.Adopted(claim, identity, 69));
	CHECK_FALSE(leases.Adopted(claim, identity, std::numeric_limits<double>::quiet_NaN()));
	leases.Expire(69);
	CHECK(leases.Size() == 0);
}
