#include <engine/scene/materials/StrandStyle.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>

TEST_SUITE_ID("engine.scene.strandstyle")

using namespace engine::scene;

TEST_CASE("a strand style survives its text and refuses what it cannot mean", "[scene][material]") {
	StrandStyle style;
	CHECK(FormatStrandStyle(style) == "strand:");
	CHECK(IsStrandStyle("strand:"));
	CHECK_FALSE(IsStrandStyle("strands.png"));

	// Every number moved off its default comes back, and no two share a place or a key.
	std::set<uint32_t> places;
	std::set<std::string_view> keys;
	for (const StrandField &field : StrandFields()) {
		CHECK(keys.insert(field.Key).second);
		CHECK_FALSE(field.Label.empty());
		CHECK_FALSE(field.Help.empty());
		const StrandStyle defaults;
		for (const float value : StrandValue(defaults, field)) {
			INFO(field.Key);
			CHECK(value >= field.Least);
			CHECK(value <= field.Most);
		}
		for (uint32_t index = 0; index < field.Count; ++index) {
			CHECK(places.insert(field.Index + index).second);
			StrandValue(style, field)[index] =
				FitStyleValue(field, field.Least + (field.Most - field.Least) * 0.37f);
		}
	}
	CHECK(places.size() == sizeof(StrandStyle) / sizeof(float));
	StrandStyle read;
	std::string problem;
	REQUIRE(ParseStrandStyle(FormatStrandStyle(style), read, &problem));
	CHECK(read == style);

	// Out of range is moved in; a stray `;` is nothing.
	REQUIRE(ParseStrandStyle("strand:layers=900;;square=-7;tip=2,1,0.5;", read));
	CHECK(read.Layers == 64.0f);
	CHECK(read.Square == -1.0f);
	CHECK(read.Tip.G == 1.0f);
	CHECK(read.Clump == StrandStyle{}.Clump);
	CHECK(StreakShare(read) == 0.0f);
	// How it is drawn has a name in the text.
	REQUIRE(ParseStrandStyle("strand:drawn=Streaks;ground=0.3", read));
	CHECK(read.Drawn == float(StrandDrawing::Streaks));
	CHECK(StreakShare(read) == 1.0f);
	REQUIRE(ParseStrandStyle("strand:drawn=Both;ground=0.3", read));
	CHECK(StreakShare(read) == 0.3f);
	REQUIRE(ParseStrandStyle("strand:drawn=Curves;path4=0.1;clump=-0.5", read));
	CHECK(StreakShare(read) == 2.0f);
	CHECK(FormatStrandStyle(read) == "strand:drawn=Curves;path4=0.1;clump=-0.5");
	REQUIRE(ParseStrandStyle("strand:drawn=Both;ground=0.3", read));
	CHECK(FormatStrandStyle(read) == "strand:drawn=Both;ground=0.3");
	// What is refused changes nothing.
	const StrandStyle kept = read;
	for (const char *const wrong :
		 {"layers=3",
		  "strand:hair=1",
		  "strand:layers",
		  "strand:layers=",
		  "strand:layers=x",
		  "strand:tip=1,2",
		  "strand:tip=1,2,3,4",
		  "strand:layers=nan",
		  "strand:drawn=1",
		  "strand:drawn=streaks"}) {
		INFO(wrong);
		problem.clear();
		CHECK_FALSE(ParseStrandStyle(wrong, read, &problem));
		CHECK_FALSE(problem.empty());
		CHECK(read == kept);
	}
}

TEST_CASE("the curves of a strand go where its handles are", "[scene][material]") {
	StrandStyle style;
	style.RootWidth = 1.0f;
	style.MiddleWidth = 0.5f;
	style.TipWidth = 0.0f;
	// Evenly spaced handles make an even cone.
	for (const float along : {0.0f, 0.2f, 0.5f, 0.7f, 1.0f})
		CHECK(StrandWidth(style, along) == Catch::Approx(1.0f - along).margin(1e-4));
	// A bulge peaks at its handle and does not swing past any.
	style.RootWidth = 0.2f;
	style.MiddleWidth = 0.9f;
	style.MiddleAt = 0.3f;
	CHECK(StrandWidth(style, 0.3f) == Catch::Approx(0.9f));
	for (float along = 0.0f; along <= 1.0f; along += 0.01f) {
		CHECK(StrandWidth(style, along) <= 0.9001f);
		CHECK(StrandWidth(style, along) >= 0.0f);
	}

	// The cut: a circle, an ellipse, near a rectangle's corner, a star's waist.
	constexpr float RIGHT = 1.5707963f;
	CHECK(StrandEdge(style, 0.7f) == Catch::Approx(1.0f));
	style.Aspect = 0.25f;
	CHECK(StrandEdge(style, 0.0f) == Catch::Approx(1.0f));
	CHECK(StrandEdge(style, RIGHT) == Catch::Approx(0.25f));
	style.Aspect = 1.0f;
	style.Square = 1.0f;
	CHECK(StrandEdge(style, RIGHT / 2) > 1.3f);
	style.Square = -1.0f;
	CHECK(StrandEdge(style, RIGHT / 2) < 0.6f);

	// Layers keep their ends and their order; a positive curve spreads the roots.
	for (const float curve : {-1.0f, 0.0f, 0.6f, 1.0f}) {
		CHECK(StrandLayer(curve, 0.0f) == Catch::Approx(0.0f).margin(1e-6));
		CHECK(StrandLayer(curve, 1.0f) == Catch::Approx(1.0f));
		for (int step = 1; step <= 32; ++step)
			CHECK(StrandLayer(curve, float(step) / 32) > StrandLayer(curve, float(step - 1) / 32));
	}
	CHECK(StrandLayer(0.0f, 0.25f) == Catch::Approx(0.25f));
	CHECK(StrandLayer(1.0f, 0.1f) > 0.3f);
	CHECK(1.0f - StrandLayer(1.0f, 0.9f) < 0.001f);
	CHECK(StrandLayer(-1.0f, 0.5f) < 0.2f);
}
