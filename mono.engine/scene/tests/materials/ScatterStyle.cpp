#include <engine/scene/materials/ScatterStyle.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>
#include <span>
#include <string>
#include <vector>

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
			 "scatter:|piece=P;shape=Custom",
			 "scatter:|piece=P;mask=Cog",
			 "scatter:|mask=|piece=P",
			 "scatter:|mask=Cog;cells=4;layers=1|mask=Cog;cells=4;layers=1",
			 "scatter:|mask=Cog;cells=4;layers=1;solid=B!",
			 // A cell more than it has, a run that goes on past the text, and one past every number.
			 "scatter:|mask=Cog;cells=4;layers=1;solid=ARA",
			 "scatter:|mask=Cog;cells=4;layers=1;solid=g",
			 "scatter:|mask=Cog;cells=4;layers=1;solid=________________",
			 // Plain cells of another number, and with a letter that is no digit.
			 "scatter:|mask=Cog;cells=4;layers=1;solid=.AA",
			 "scatter:|mask=Cog;cells=4;layers=1;solid=.A!A",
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

TEST_CASE("a mask survives its text, its size and the stacks it goes into", "[scene][material]") {
	// The engine's own: something is solid, something is not, and none touches the edge of its cell.
	size_t stock = 0;
	for (int member = 0; member <= int(ShellShape::Hoop); ++member) {
		const auto shape = static_cast<ShellShape>(member);
		const CellMask *const mask = StockMask(shape);
		CHECK((mask != nullptr) == (IsMasked(shape) && shape != ShellShape::Custom));
		if (mask == nullptr) continue;
		++stock;
		INFO(mask->Name);
		const size_t solid = size_t(std::ranges::count(mask->Solid, 1));
		CHECK(solid > mask->Solid.size() / 10);
		CHECK(solid < mask->Solid.size() * 9 / 10);
		size_t edge = 0;
		for (uint32_t layer = 0; layer < mask->Layers; ++layer)
			for (uint32_t cell = 0; cell < mask->Cells; ++cell)
				edge += mask->Solid[mask->At(cell, 0, layer)] + mask->Solid[mask->At(0, cell, layer)];
		CHECK(edge == 0);
		CellMask again = EmptyMask(mask->Name, mask->Cells, mask->Layers);
		REQUIRE(ReadMaskCells(WriteMaskCells(*mask), again));
		CHECK(again == *mask);
	}
	CHECK(stock == 5);
	// The point of a heart is down the drawing, and its two lobes are up.
	const CellMask &heart = *StockMask(ShellShape::Heart);
	const auto wide = [&](uint32_t row) {
		uint32_t count = 0;
		for (uint32_t column = 0; column < heart.Cells; ++column)
			count += heart.Solid[heart.At(column, row, 0)];
		return count;
	};
	CHECK(wide(heart.Cells / 4) > wide(heart.Cells * 3 / 4));

	// A step in one corner, so every axis is told from the others.
	const auto step = [](float x, float y, float z) { return x > 0.0f && y > 0.0f && z < 0.5f; };
	const CellMask made = MakeMask("Step", 8, 4, step);
	CHECK(std::ranges::count(made.Solid, 1) == 4 * 4 * 2);
	CHECK(made.Solid[made.At(7, 0, 0)] == 1);
	CHECK(made.Solid[made.At(7, 7, 0)] == 0);
	CHECK(made.Solid[made.At(0, 0, 0)] == 0);
	CHECK(made.Solid[made.At(7, 0, 3)] == 0);
	CHECK(ResizeMask(made, 32, 16) == MakeMask("Step", 32, 16, step));
	CHECK(ResizeMask(ResizeMask(made, 32, 16), 8, 4) == made);
	const CellMask least = EmptyMask("Least", 0, 0), most = EmptyMask("Most", 999, 999);
	CHECK(least.Cells == CellMask::LEAST_CELLS);
	CHECK(least.Layers == 1);
	CHECK(most.Solid.size() == size_t(64) * 64 * 32);
	// Any cells at all, however long their runs are.
	uint32_t draw = 7;
	const CellMask noisy = MakeMask("Noisy", 33, 17, [&](float x, float, float z) {
		draw = draw * 1664525u + 1013904223u;
		return x < 0.0f ? z > 0.3f : (draw >> 28) < 5;
	});

	// However busy it is, the text is no longer than its cells need.
	CellMask busy = MakeMask("Busy", 64, 32, [&](float, float, float) {
		draw = draw * 1664525u + 1013904223u;
		return (draw >> 28) < 8;
	});
	const std::string plain = WriteMaskCells(busy);
	CHECK(plain.size() == 1 + (busy.Solid.size() + 5) / 6);
	CellMask read = EmptyMask("Busy", 64, 32);
	REQUIRE(ReadMaskCells(plain, read));
	CHECK(read == busy);

	ScatterStyle style;
	style.Masks = {made, noisy, most};
	style.Biomes = {{"Field", "", {}}, {"Yard", "", {}}};
	style.Pieces.resize(4);
	const auto wear = [&](size_t at, const char *name, const char *in, const char *mask, float height) {
		style.Pieces[at].Name = name;
		style.Pieces[at].In = in;
		style.Pieces[at].Mask = mask;
		style.Pieces[at].Numbers.Shape = float(ShellShape::Custom);
		style.Pieces[at].Numbers.Height = height;
	};
	wear(0, "Steps", "Yard", "Step", 0.9f);
	wear(1, "More", "Yard", "Step", 0.8f);
	wear(2, "Noise", "Field", "Noisy", 0.7f);
	style.Pieces[3].Name = "Box";
	style.Pieces[3].Numbers.Shape = float(ShellShape::Box);
	style.Pieces[3].Numbers.Height = 0.6f;
	std::string problem;
	REQUIRE(CheckScatterStyle(style, &problem));
	ScatterStyle again;
	REQUIRE(ParseScatterStyle(FormatScatterStyle(style), again, &problem));
	CHECK(again == style);

	// Each worn mask is in the texture once, whoever wears it, and one that nobody wears is not.
	const std::vector<float> texels = ScatterTexels(style);
	const size_t rows = texels.size() / (SCATTER_TEXELS * 4);
	CHECK(rows == 1 + made.Cells + noisy.Cells + StockMask(ShellShape::Box)->Cells);
	const auto look = [&](size_t piece) {
		const size_t at = 4 * (SCATTER_HEAD_TEXELS + MAXIMUM_SCATTER_BIOMES * SCATTER_BIOME_TEXELS +
							   piece * SCATTER_PIECE_TEXELS + 9);
		return std::span(texels).subspan(at, 4);
	};
	CHECK(look(0)[0] == look(1)[0]);
	const CellMask *const worn[] = {&made, &made, &noisy, StockMask(ShellShape::Box)};
	for (size_t piece = 0; piece < 4; ++piece) {
		const CellMask &mask = *worn[piece];
		CHECK(look(piece)[1] == float(mask.Cells));
		CHECK(look(piece)[2] == float(mask.Layers));
		size_t wrong = 0;
		for (uint32_t layer = 0; layer < mask.Layers; ++layer)
			for (uint32_t row = 0; row < mask.Cells; ++row)
				for (uint32_t column = 0; column < mask.Cells; ++column) {
					const size_t at = ((size_t(look(piece)[0]) + row) * SCATTER_TEXELS + column) * 4;
					const auto bits = uint32_t(texels[at + layer / 16]);
					wrong += ((bits >> (layer % 16)) & 1) != mask.Solid[mask.At(column, row, layer)];
				}
		CHECK(wrong == 0);
	}

	// A biome takes along what its pieces wear. A stack that has the same mask shares it, and one
	// with another of that name keeps both.
	const ScatterStyle yard = TakeBiome(style, "Yard");
	REQUIRE(yard.Masks.size() == 1);
	CHECK(yard.Masks[0] == made);
	ScatterStyle host = yard;
	CHECK(AddStack(host, yard, "Copy", "") == "Copy");
	CHECK(host.Masks.size() == 1);
	host.Masks[0].Solid[0] ^= 1;
	CHECK(AddStack(host, yard, "Other", "") == "Other");
	REQUIRE(host.Masks.size() == 2);
	CHECK(host.Pieces.back().Mask == host.Masks[1].Name);
	CHECK(host.Pieces.front().Mask == "Step");
	CHECK(CheckScatterStyle(host));
	const ScatterStyle before = host;
	while (host.Masks.size() < MAXIMUM_SCATTER_MASKS)
		host.Masks.push_back(EmptyMask(FreeMaskName(host, "Step"), 4, 1));
	CHECK(CheckScatterStyle(host));
	CHECK(AddStack(host, TakeBiome(style, "Field"), "Third", "", 1.0f, 1.0f, &problem).empty());
	CHECK_FALSE(problem.empty());
	CHECK(host.Pieces == before.Pieces);

	CHECK_FALSE(RenameMask(style, "Step", "Noisy"));
	CHECK_FALSE(RenameMask(style, "Step", "a|b"));
	CHECK(RenameMask(style, "Step", "Stair"));
	CHECK(style.Pieces[1].Mask == "Stair");
	CHECK(RemoveMask(style, "Stair"));
	CHECK_FALSE(RemoveMask(style, "Stair"));
	CHECK(style.Pieces[0].Mask.empty());
	CHECK(style.Pieces[0].Numbers.Shape == float(ShellShape::Box));
	CHECK(style.Pieces[2].Mask == "Noisy");
	CHECK(CheckScatterStyle(style));
}
