#include <engine/scene/materials/ScatterStyle.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numeric>
#include <set>
#include <string>

TEST_SUITE_ID("engine.scene.scatterstyle")

using namespace engine::scene;
using engine::core::Vector3;

namespace {
	// Every float of `T` has a field of its own, and a value off its default comes back from text.
	template <class T> void CheckFields(std::span<const StyleField> fields) {
		std::set<uint32_t> places;
		std::set<std::string_view> keys;
		T changed;
		const T defaults;
		for (const StyleField &field : fields) {
			INFO(field.Key);
			CHECK(keys.insert(field.Key).second);
			CHECK_FALSE(field.Label.empty());
			CHECK_FALSE(field.Help.empty());
			for (uint32_t index = 0; index < field.Count; ++index) {
				CHECK(places.insert(field.Index + index).second);
				const float value = reinterpret_cast<const float *>(&defaults)[field.Index + index];
				CHECK(value >= field.Least);
				CHECK(value <= field.Most);
				const float other = field.Least + (field.Most - field.Least) * 0.37f;
				StyleValues(changed)[field.Index + index] = FitStyleValue(field, other);
			}
			CHECK((field.Kind == StyleKind::Choice) == (field.Choice != nullptr));
		}
		CHECK(places.size() == sizeof(T) / sizeof(float));
		std::string text;
		WriteStyleFields(
			text, fields, StyleValues(changed), reinterpret_cast<const float *>(&defaults), false
		);
		T read;
		std::string problem;
		CHECK(ReadStyleFields(text, fields, StyleValues(read), "a thing", &problem));
		INFO(text);
		CHECK(read == changed);
	}

	// The mean weight of each biome over a wide level ground.
	std::vector<double> Shares(const ScatterStyle &style) {
		std::vector<double> sum(style.Biomes.size());
		constexpr int SIDE = 90;
		for (int x = 0; x < SIDE; ++x)
			for (int z = 0; z < SIDE; ++z) {
				const auto weights = SampleBiomes(style, Vector3{x * 0.73f, 0.0f, z * 0.73f});
				for (size_t at = 0; at < weights.size(); ++at)
					sum[at] += weights[at] / (SIDE * SIDE);
			}
		return sum;
	}
}

TEST_CASE(
	"a stack of biomes survives its text and refuses one that does not hold together", "[scene][material]"
) {
	CheckFields<ScatterCommon>(ScatterCommonFields());
	CheckFields<BiomeNumbers>(BiomeFields());
	CheckFields<PieceNumbers>(PieceFields());

	ScatterStyle style;
	CHECK(FormatScatterStyle(style) == "scatter:");
	CHECK(IsStyleText("scatter:"));
	CHECK(IsStyleText("strand:"));
	CHECK_FALSE(IsStyleText("scatter.png"));

	std::string problem;
	REQUIRE(ParseScatterStyle(
		"scatter:layers=40|biome=Wood;size=3|biome=Clearing;in=Wood;noise=Spots;cover=0.2;mix=Outside"
		"|piece=Fern;in=Wood;shape=Ring;tip=0.1,0.4,0.1;count=99",
		style,
		&problem
	));
	CHECK(style.Common.Layers == 40.0f);
	REQUIRE(style.Biomes.size() == 2);
	CHECK(style.Biomes[1].In == "Wood");
	CHECK(style.Biomes[1].Numbers.Noise == float(ShellNoise::Spots));
	CHECK(style.Biomes[1].Numbers.Mix == float(ShellMix::Outside));
	REQUIRE(style.Pieces.size() == 1);
	CHECK(style.Pieces[0].Numbers.Count == 24.0f);
	CHECK(style.Pieces[0].Numbers.Tip.G == 0.4f);
	ScatterStyle again;
	REQUIRE(ParseScatterStyle(FormatScatterStyle(style), again));
	CHECK(again == style);

	const ScatterStyle before = again;
	for (const char *const wrong : {
			 "strand:layers=3",
			 "scatter:|biome=",
			 "scatter:|biome=A;in=B|biome=B",
			 "scatter:|biome=A;in=A",
			 "scatter:|biome=A|biome=A",
			 "scatter:|biome=A;size=wide",
			 "scatter:|biome=A;noise=loud",
			 "scatter:|biome=A;petals=3",
			 "scatter:|piece=P;in=Nowhere",
			 "scatter:|piece=P;tip=1,2",
			 "scatter:|piece=P;tip=1,2,3,4",
			 "scatter:|biome=A=B",
		 }) {
		problem.clear();
		INFO(wrong);
		CHECK_FALSE(ParseScatterStyle(wrong, again, &problem));
		CHECK_FALSE(problem.empty());
		CHECK(again == before);
	}
	std::string many = "scatter:";
	for (size_t index = 0; index <= MAXIMUM_SCATTER_BIOMES; ++index)
		many += "|biome=B" + std::to_string(index);
	CHECK_FALSE(ParseScatterStyle(many, again, &problem));
	CHECK(problem.find("12") != std::string::npos);

	for (const ScatterPreset &preset : ScatterPresets()) {
		INFO(preset.Name);
		CHECK(ParseScatterStyle(preset.Text, again, &problem));
		INFO(problem);
		CHECK_FALSE(again.Pieces.empty());
		CHECK(FindScatterPreset(preset.Name) == &preset);
	}
}

TEST_CASE(
	"biomes lie inside, outside and over one another by the shares they are given", "[scene][material]"
) {
	ScatterStyle style;
	// Whatever the noise, `cover` is the share of the ground.
	for (const float noise : {0.0f, 1.0f, 2.0f, 3.0f})
		for (const float cover : {0.2f, 0.7f}) {
			style.Biomes = {{"A", "", {}}};
			style.Biomes[0].Numbers.Noise = noise;
			style.Biomes[0].Numbers.Cover = cover;
			style.Biomes[0].Numbers.Edge = 0.1f;
			INFO("noise " << noise << " cover " << cover);
			CHECK(Shares(style)[0] == Catch::Approx(cover).margin(0.07));
		}

	REQUIRE(ParseScatterStyle(
		"scatter:|biome=Land;size=4;cover=0.6;edge=0.05|biome=In;in=Land;size=0.7;cover=0.5;edge=0.05"
		"|biome=Out;in=Land;size=0.7;cover=0.5;edge=0.05;mix=Outside",
		style
	));
	auto shares = Shares(style);
	CHECK(shares[1] == Catch::Approx(shares[0] * 0.5).margin(0.05));
	// The same noise on both sides of its edge fills the land between them.
	CHECK(shares[1] + shares[2] == Catch::Approx(shares[0]).margin(0.01));
	for (int step = 0; step < 200; ++step) {
		const auto weights = SampleBiomes(style, Vector3{step * 0.31f, 0.0f, 2.0f});
		CHECK(weights[1] <= weights[0] + 1e-6f);
	}

	// What claims the ground leaves none of it to those before, its own biome with them.
	style.Biomes[1].Numbers.Claim = 1.0f;
	shares = Shares(style);
	CHECK(shares[0] == Catch::Approx(0.6 * 0.5).margin(0.06));
	const auto claimed = SampleBiomes(style, Vector3{});
	CHECK(claimed[0] * claimed[1] < 0.3f);

	// Facing: only the tops, and only the undersides.
	style.Biomes = {{"Top", "", {}}, {"Under", "", {}}};
	for (ScatterBiome &biome : style.Biomes)
		biome.Numbers.Noise = float(ShellNoise::Everywhere);
	style.Biomes[0].Numbers.Facing = 0.8f;
	style.Biomes[1].Numbers.Facing = -0.8f;
	CHECK(SampleBiomes(style, {}, 1.0f)[0] == 1.0f);
	CHECK(SampleBiomes(style, {}, 0.0f)[0] == 0.0f);
	CHECK(SampleBiomes(style, {}, 1.0f)[1] == 0.0f);
	CHECK(SampleBiomes(style, {}, -1.0f)[1] == 1.0f);

	// Hidden, it is gone with all that is in it.
	REQUIRE(ParseScatterStyle(
		"scatter:|biome=A;noise=Everywhere;show=0|biome=B;in=A;noise=Everywhere|biome=C;noise=Everywhere"
		"|piece=P;in=B|piece=Q;in=C",
		style
	));
	CHECK(SampleBiomes(style, {}) == std::vector<float>{0.0f, 0.0f, 1.0f});
	const auto texels = ScatterTexels(style);
	CHECK(texels[0] == 1.0f);
	CHECK(texels[1] == 1.0f);
}

TEST_CASE("a stack goes into a stack at its own scale and comes out again", "[scene][material]") {
	ScatterStyle style, meadow, glade;
	REQUIRE(ParseScatterStyle(FindScatterPreset("Meadow")->Text, meadow));
	REQUIRE(ParseScatterStyle(FindScatterPreset("Mushroom glade")->Text, glade));
	std::string problem;
	CHECK(AddStack(style, meadow, "Meadow", "", 2.0f, 0.5f, &problem) == "Meadow");
	CHECK(FindBiome(style, "Meadow")->Numbers.Scale == 2.0f);
	CHECK(AddStack(style, glade, "Glade", "Meadow", 0.5f, 1.0f, &problem) == "Glade");
	CHECK(CheckScatterStyle(style));
	CHECK(style.Biomes.size() == meadow.Biomes.size() + glade.Biomes.size());
	// Both hold a biome called Clover.
	REQUIRE(FindBiome(style, "Clover 2") != nullptr);
	CHECK(FindBiome(style, "Clover 2")->In == "Glade");
	CHECK(FindBiome(style, "Glade")->In == "Meadow");

	// Scales multiply all the way down: 2 of the meadow and a half of the glade.
	const auto spacing = [](const ScatterStyle &of, float kind) {
		const auto texels = ScatterTexels(of);
		for (size_t piece = 0; piece < size_t(texels[1]); ++piece) {
			const size_t at = 4 * (SCATTER_HEAD_TEXELS + MAXIMUM_SCATTER_BIOMES * SCATTER_BIOME_TEXELS +
								   piece * SCATTER_PIECE_TEXELS);
			if (texels[at] == kind) return texels[at + 2];
		}
		return -1.0f;
	};
	CHECK(spacing(style, float(ShellShape::Cap)) == Catch::Approx(0.36f));
	CHECK(spacing(TakeBiome(style, "Glade"), float(ShellShape::Cap)) == Catch::Approx(0.18f));

	const ScatterStyle taken = TakeBiome(style, "Glade");
	CHECK(taken.Biomes.size() == glade.Biomes.size());
	CHECK(taken.Pieces.size() == glade.Pieces.size());
	CHECK(taken.Biomes.front().In.empty());
	CHECK(CheckScatterStyle(taken));

	// Two loose biomes and a piece that is in none get one around them.
	ScatterStyle loose;
	REQUIRE(ParseScatterStyle("scatter:|biome=A|biome=B|piece=P|piece=Q;in=B", loose));
	ScatterStyle host = meadow;
	CHECK(AddStack(host, loose, "Mix", "Daisies") == "Mix");
	CHECK(FindBiome(host, "A")->In == "Mix");
	CHECK(host.Pieces[host.Pieces.size() - 2].In == "Mix");
	CHECK(host.Pieces.back().In == "B");

	// No room changes nothing.
	ScatterStyle crowded = style, one;
	REQUIRE(ParseScatterStyle("scatter:biome=One", one));
	while (crowded.Biomes.size() < MAXIMUM_SCATTER_BIOMES) {
		const std::string number = std::to_string(crowded.Biomes.size() - style.Biomes.size() + 1);
		REQUIRE(AddStack(crowded, one, "One", "") == (number == "1" ? "One" : "One " + number));
	}
	const ScatterStyle full = crowded;
	CHECK(AddStack(crowded, one, "One", "", 1.0f, 1.0f, &problem).empty());
	CHECK(crowded == full);
	CHECK_FALSE(problem.empty());
	CHECK(AddStack(style, loose, "Mix", "Nowhere", 1.0f, 1.0f, &problem).empty());

	// A biome goes into another one with all that is in it, before or after it, never into itself.
	ScatterStyle nested;
	REQUIRE(ParseScatterStyle("scatter:|biome=A|biome=A1;in=A|biome=B|biome=B1;in=B|piece=P;in=A1", nested));
	const auto order = [&] {
		std::string names;
		for (const ScatterBiome &biome : nested.Biomes)
			names += biome.Name + (biome.In.empty() ? "" : "<" + biome.In) + " ";
		return names;
	};
	CHECK(PutBiome(nested, "A", "B"));
	CHECK(order() == "B A<B A1<A B1<B ");
	CHECK_FALSE(PutBiome(nested, "B", "A1"));
	CHECK_FALSE(PutBiome(nested, "A", "A"));
	CHECK_FALSE(PutBiome(nested, "A", "Nowhere"));
	CHECK(PutBiome(nested, "A1", ""));
	CHECK(order() == "B A<B A1 B1<B ");
	CHECK(CheckScatterStyle(nested));

	CHECK(RenameBiome(style, "Glade", "Dell"));
	CHECK(FindBiome(style, "Clover 2")->In == "Dell");
	CHECK_FALSE(RenameBiome(style, "Dell", "Meadow"));
	CHECK_FALSE(RenameBiome(style, "Dell", "a|b"));
	CHECK(CheckScatterStyle(style));

	// Moving goes past the neighbour in the same biome, with all that is in it.
	CHECK(MoveBiome(style, "Dell", false));
	CHECK(CheckScatterStyle(style));
	const auto place = [&](const char *name) { return FindBiome(style, name) - style.Biomes.data(); };
	CHECK(place("Dell") < place("Clover"));
	CHECK(place("Dell") > place("Poppies"));
	CHECK(place("Clover 2") > place("Dell"));
	CHECK_FALSE(MoveBiome(style, "Meadow", true));

	CHECK(RemoveBiome(style, "Dell"));
	CHECK(style.Biomes.size() == meadow.Biomes.size());
	CHECK(style.Pieces.size() == meadow.Pieces.size());
	CHECK_FALSE(RemoveBiome(style, "Dell"));

	// The shader stops at the first piece lower than its slice.
	const auto texels = ScatterTexels(glade);
	float last = 1.0f;
	for (size_t piece = 0; piece < size_t(texels[1]); ++piece) {
		const float height = texels
			[4 * (SCATTER_HEAD_TEXELS + MAXIMUM_SCATTER_BIOMES * SCATTER_BIOME_TEXELS +
				  piece * SCATTER_PIECE_TEXELS) +
			 1];
		CHECK(height <= last);
		last = height;
	}
}
