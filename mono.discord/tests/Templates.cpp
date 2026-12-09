// Substitution and truncation.
//
// **The UTF-8 case is the one with teeth.** A field cut through the middle of a
// multibyte sequence produces a payload Discord's parser rejects, and it says
// nothing about why - so somebody with an emoji in their place name gets a
// feature that silently does not work, and nothing points at the emoji.

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <discord/Activity.hpp>
#include <string>

TEST_SUITE_ID("discord.templates")

using discord::Clamp;
using discord::Facts;
using discord::Fill;

TEST_CASE("a template fills tokens from facts and leaves the rest literal", "[discord][templates]") {
	const Facts facts{{"place", "Portals"}, {"parts", "412"}, {"unused", "nothing"}};
	CHECK(Fill("Editing {place}", facts, 128) == "Editing Portals");
	CHECK(Fill("{parts} parts in {place}", facts, 128) == "412 parts in Portals");

	// A fact nothing names is ignored.
	CHECK(Fill("Editing", facts, 128) == "Editing");

	// An unknown token resolves to nothing. Somebody copied the server's line
	// into the studio's box, and showing them `{capacity}` on their own
	// profile is worse than showing them a gap.
	CHECK(Fill("{parts}/{capacity} players", facts, 128) == "412/ players");

	// A brace with no partner is literal.
	CHECK(Fill("in {place", facts, 128) == "in {place");
	CHECK(Fill("100% {", facts, 128) == "100% {");
}

TEST_CASE("clamping counts characters and cuts on a boundary", "[discord][templates]") {
	// Text under the limit is untouched.
	CHECK(Clamp("Editing Portals", 128) == "Editing Portals");
	CHECK(Clamp("", 128).empty());

	// Four characters, ten bytes: 'a', then a two-byte, a three-byte and a
	// four-byte sequence.
	const std::string mixed = "aé€\U0001F600";
	REQUIRE(mixed.size() == 10);

	CHECK(Clamp(mixed, 4) == mixed);
	CHECK(Clamp(mixed, 10) == mixed);

	// Every prefix is a whole number of characters, never a split sequence.
	CHECK(Clamp(mixed, 3) == "aé€");
	CHECK(Clamp(mixed, 2) == "aé");
	CHECK(Clamp(mixed, 1) == "a");
	CHECK(Clamp(mixed, 0).empty());

	// A filled template is clamped like any other text.
	const Facts facts{{"place", "a name far longer than the limit allows"}};
	CHECK(Fill("{place}", facts, 6) == "a name");
}
