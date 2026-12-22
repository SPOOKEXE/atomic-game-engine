#include <engine/game/TextChat.hpp>
#include <engine/game/ToolActivation.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.game.tool_activation")

using namespace engine;

TEST_CASE("a tool use round-trips and refuses what it is not", "[game][tools]") {
	scene::ToolActivationRequest press;
	press.Tool.Id = 0x1234'5678'9ABCull;
	press.Active = true;
	const auto bytes = game::EncodeToolActivation(press);
	scene::ToolActivationRequest out;
	REQUIRE(game::DecodeToolActivation(bytes, out));
	CHECK(out.Tool == press.Tool);
	CHECK(out.Active);

	const ecs::Entity kept = out.Tool;
	auto trailing = bytes;
	trailing.push_back(std::byte{0});
	CHECK_FALSE(game::DecodeToolActivation(trailing, out));
	CHECK_FALSE(game::DecodeToolActivation(std::span(bytes).first(bytes.size() - 1), out));
	CHECK_FALSE(game::DecodeToolActivation(game::EncodeTextChatSend({"General", "hello"}), out));
	CHECK_FALSE(game::DecodeToolActivation(game::EncodeToolActivation({}), out));
	CHECK(out.Tool == kept);
}
