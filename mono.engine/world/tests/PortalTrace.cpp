#include <engine/core/Flags.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/PortalTrace.hpp>
#include <engine/world/PresentationBus.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>

TEST_SUITE_ID("engine.world.portal-trace")
TEST_DEPENDS("engine.core.flags")

TEST_CASE("every part of a crossing has one trace, off by itself", "[world][flags]") {
	using engine::core::Flag;
	using engine::core::Flags;

	Flags::Reset();
	REQUIRE(engine::world::DeclarePortalTraceFlags());
	CHECK(Flags::Declared().size() == static_cast<size_t>(engine::world::PortalTrace::Count));
	for (const auto &row : Flags::Declared()) {
		INFO(row.Name);
		CHECK(row.Name.starts_with("portal.trace."));
		CHECK_FALSE(Flag(row.Name).Boolean());
	}
	// A second program table with the same names is a mistake somebody has to hear of.
	CHECK_FALSE(engine::world::DeclarePortalTraceFlags());
	Flags::Reset();
}

TEST_CASE("the queue trace follows the first picture of every view in any world", "[world]") {
	engine::world::PresentationMessage message;
	message.From = {"a.world.of.any.name", "portal-image-requests", 1, 1};
	message.To = {"client.world", "portal-image-replies/0", 2, 2};
	message.Correlation = 1;
	CHECK(engine::world::FirstPortalReply(message));
	message.To.Channel = "portal-image-replies/67";
	CHECK(engine::world::FirstPortalReply(message));

	message.Correlation = 2;
	CHECK_FALSE(engine::world::FirstPortalReply(message));
	message.Correlation = 1;
	message.To.Channel = "portal-image-requests";
	CHECK_FALSE(engine::world::FirstPortalReply(message));
}
