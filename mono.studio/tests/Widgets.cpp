// The searching the class picker and both filter boxes do.
//
// **The only part of this program a headless test can reach**, and it happens to
// be the part with a real algorithm in it. Everything else here needs a window,
// a device and an imgui frame - which is why `mono.studio/AGENTS.md` carries the
// invariants that a test cannot, and why the run cycle is tested one layer down
// in `mono.client/tests/Presentation.cpp` where no GPU is involved.

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <studio/Widgets.hpp>

TEST_SUITE_ID("studio.widgets")

using studio::FuzzyMatch;

TEST_CASE("fuzzy matching ranks exact, prefix and consecutive matches first", "[studio][widgets]") {
	SECTION("a subsequence matches and a missing letter does not") {
		int score = 0;

		// The case a substring match gets wrong, and the reason this is not
		// `find()`: typing "bp" should find "BasePart". An editor whose search only
		// matches what you already spelled correctly is an editor you have to know
		// the answer to use.
		CHECK(FuzzyMatch("bp", "BasePart", score));
		CHECK(FuzzyMatch("part", "BasePart", score));
		CHECK(FuzzyMatch("BASEPART", "basepart", score));

		CHECK_FALSE(FuzzyMatch("bpz", "BasePart", score));
		CHECK_FALSE(FuzzyMatch("pb", "BasePart", score));
	}

	SECTION("an empty query matches everything") {
		// What an unfiltered list is. A picker that showed nothing until somebody
		// typed would hide the whole palette behind knowing a name.
		int score = 0;
		CHECK(FuzzyMatch("", "Part", score));
		CHECK(FuzzyMatch("", "", score));
	}

	SECTION("an exact name outranks everything that merely contains it") {
		// Typing a full class name has to put that class first, however many other
		// classes happen to contain those letters in order.
		int exact = 0;
		int scattered = 0;

		REQUIRE(FuzzyMatch("Part", "Part", exact));
		REQUIRE(FuzzyMatch("Part", "ParticleEmitterAttachment", scattered));
		CHECK(exact > scattered);
	}

	SECTION("a prefix outranks a match that starts later") {
		int prefix = 0;
		int later = 0;

		REQUIRE(FuzzyMatch("Loc", "LocalScript", prefix));
		REQUIRE(FuzzyMatch("Loc", "BlockLocator", later));
		CHECK(prefix > later);
	}

	SECTION("consecutive letters score above scattered ones") {
		// What makes the ordering feel right rather than merely correct: "spa"
		// should prefer a name where those three letters are together.
		int together = 0;
		int apart = 0;

		REQUIRE(FuzzyMatch("spa", "SpawnLocation", together));
		REQUIRE(FuzzyMatch("spa", "SurfaceParticleAnchor", apart));
		CHECK(together > apart);
	}
}

TEST_CASE("a label###id shows only its readable half outside imgui", "[studio][widgets]") {
	// The panel profiler span and its CPU Heap tag are named from the panel's
	// title; the whole string put "CPU FrameGraph###Frame Graph" in the tag list.
	CHECK(studio::ShownLabel("CPU FrameGraph###Frame Graph") == "CPU FrameGraph");
	CHECK(studio::ShownLabel("Preferences###Studio Settings") == "Preferences");
	CHECK(studio::ShownLabel("###Viewport 2") == "Viewport 2");
	CHECK(studio::ShownLabel("Assets") == "Assets");

	// A view into the literal, so a profiler that keeps the pointer stays valid.
	const char *title = "CPU Heap###Heap";
	CHECK(studio::ShownLabel(title).data() == title);
}
