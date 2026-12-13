#include <engine/game/ViewerLocale.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.viewer_locale")
TEST_DEPENDS("engine.core.locale")

using namespace engine;

TEST_CASE("a locale crosses the user lane canonical, and nothing else does", "[game][localization]") {
	std::string read = "unset";
	const std::vector<std::byte> sent = game::EncodeViewerLocale("pt_br");
	REQUIRE(game::DecodeViewerLocale(sent, read));
	CHECK(read == "pt-BR");

	CHECK(game::EncodeViewerLocale("").empty());
	CHECK(game::EncodeViewerLocale("../../etc/passwd").empty());
	CHECK(game::EncodeViewerLocale(std::string(4096, 'a')).empty());

	// Every shorter and longer form is refused and leaves the output alone.
	for (size_t size = 0; size < sent.size(); size++)
		CHECK_FALSE(game::DecodeViewerLocale(std::span(sent).first(size), read));
	std::vector<std::byte> altered = sent;
	altered.push_back(std::byte{0});
	CHECK_FALSE(game::DecodeViewerLocale(altered, read));
	altered = sent;
	altered.back() = std::byte{'/'};
	CHECK_FALSE(game::DecodeViewerLocale(altered, read));
	altered = sent;
	altered.front() = std::byte{1};
	CHECK_FALSE(game::DecodeViewerLocale(altered, read));
	CHECK(read == "pt-BR");
}
