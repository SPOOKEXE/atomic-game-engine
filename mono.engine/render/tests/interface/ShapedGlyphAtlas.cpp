#include <engine/core/Paths.hpp>
#include <engine/gui/ShapedText.hpp>
#include <engine/render/interface/ShapedGlyphAtlas.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <vector>

TEST_SUITE_ID("engine.render.shapedglyphatlas")

namespace {
	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();
		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base());
		}
		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	engine::gui::FontPackage Package() {
		std::ifstream file(engine::core::Paths::Fonts() / "Inter.ttf", std::ios::binary | std::ios::ate);
		REQUIRE(file);
		const std::streamsize size = file.tellg();
		std::vector<std::byte> bytes(static_cast<size_t>(size));
		file.seekg(0);
		REQUIRE(file.read(reinterpret_cast<char *>(bytes.data()), size));
		engine::gui::FontPackage package;
		REQUIRE(package.Add(engine::core::Name("fonts/Inter.ttf"), engine::gui::FontFace::Regular, bytes));
		return package;
	}
}

TEST_CASE("shaped glyph atlas resolves shape identities and drops coverage on clear", "[render][text]") {
	const StagedAssets assets;
	auto package = Package();
	const auto shaped = engine::gui::ShapeText(package, {.Text = "office", .PixelSize = 18.0f});
	REQUIRE(shaped.Status == engine::gui::TextShapeStatus::Ok);
	engine::render::ShapedGlyphAtlas atlas(18.0f);

	// Resolving consumes the shaper's glyph identities without measuring, and a second draw
	// list gets the same placements.
	const auto first = atlas.Resolve(package, shaped.Glyphs, 1);
	REQUIRE(first.size() == shaped.Glyphs.size());
	CHECK(atlas.PageCount() == 1);
	CHECK_FALSE(atlas.Coverage(0).empty());
	for (const auto &glyph : first)
		CHECK(glyph.Present);
	const uint64_t revision = atlas.Revision(0);
	CHECK(revision != 0);
	CHECK(atlas.Resolve(package, shaped.Glyphs, 2) == first);

	// A redraw packs nothing, so the page keeps its revision and needs no upload. A space
	// draws no coverage and resolves absent each time without touching the page.
	CHECK(atlas.Revision(0) == revision);
	const auto spaced = engine::gui::ShapeText(package, {.Text = "of fice", .PixelSize = 18.0f});
	REQUIRE(spaced.Glyphs.size() == shaped.Glyphs.size() + 1);
	const auto withSpace = atlas.Resolve(package, spaced.Glyphs, 2);
	CHECK_FALSE(withSpace[2].Present);
	CHECK(atlas.Resolve(package, spaced.Glyphs, 2) == withSpace);
	CHECK(atlas.Revision(0) == revision);

	// Clearing drops coverage owned by replaced font bytes, and resolving afterwards rebakes.
	atlas.Clear();
	CHECK(atlas.PageCount() == 0);
	CHECK(atlas.Coverage(0).empty());
	REQUIRE(atlas.Resolve(package, shaped.Glyphs, 3).front().Present);
	CHECK(atlas.PageCount() == 1);
	CHECK(atlas.Revision(0) > revision);
}

TEST_CASE("an atlas page tells which rows were written since it was last sent", "[render][text]") {
	const StagedAssets assets;
	auto package = Package();
	using engine::render::ShapedGlyphAtlas;
	constexpr size_t EXTENT = ShapedGlyphAtlas::PAGE_EXTENT;
	ShapedGlyphAtlas atlas(48.0f, 1);
	// What a device holds that takes only the rows it is told of.
	std::vector<uint8_t> device(EXTENT * EXTENT, 0xAB);
	uint64_t sent = 0;
	size_t rows = 0;
	const auto send = [&] {
		const auto [first, end] = atlas.WrittenSince(0, sent);
		const std::vector<uint8_t> &coverage = atlas.Coverage(0);
		std::copy(
			coverage.begin() + first * EXTENT,
			coverage.begin() + end * EXTENT,
			device.begin() + first * EXTENT
		);
		sent = atlas.Revision(0);
		rows = size_t(end) - first;
		return device == coverage;
	};
	size_t most = 0;
	uint64_t tenancy = 0;
	// Sizes enough to fill the page and have it emptied for others, some sent together.
	for (int size = 40; size < 240; size++) {
		const auto shaped = engine::gui::ShapeText(package, {.Text = "Stgw", .PixelSize = float(size)});
		(void)atlas.Resolve(package, shaped.Glyphs, uint64_t(size), float(size));
		if (size % 3 == 0) continue;
		REQUIRE(send());
		if (atlas.Tenancy(0) != tenancy)
			CHECK(rows == EXTENT);
		else
			most = std::max(most, rows);
		tenancy = atlas.Tenancy(0);
		CHECK(atlas.WrittenSince(0, sent) == ShapedGlyphAtlas::Rows{});
	}
	CHECK(tenancy > 1);
	CHECK(most > 0);
	CHECK(most < EXTENT / 2);
	CHECK(atlas.WrittenSince(1, 0) == ShapedGlyphAtlas::Rows{});
}

TEST_CASE("text on a dense screen is rasterised at the screen's own pixels", "[render][text]") {
	const StagedAssets assets;
	auto package = Package();
	engine::render::ShapedGlyphAtlas atlas(16.0f);
	const auto shaped = engine::gui::ShapeText(package, {.Text = "W", .PixelSize = 16.0f});
	REQUIRE(shaped.Glyphs.size() == 1);
	const auto plain = atlas.Resolve(package, shaped.Glyphs, 1, 16.0f).front();
	const auto dense = atlas.Resolve(package, shaped.Glyphs, 1, 16.0f, 3.0f).front();
	CHECK(plain.Density == 1.0f);
	CHECK(dense.Density == 3.0f);
	CHECK(dense.Width > plain.Width * 2);
	// It covers the same part of the canvas, to within the plain one's rounding.
	CHECK(dense.Width / dense.Density == Catch::Approx(plain.Width).margin(2.0f));

	// A title is enlarged past the bound instead of filling the atlas.
	const auto title = engine::gui::ShapeText(package, {.Text = "W", .PixelSize = 128.0f});
	CHECK(atlas.Resolve(package, title.Glyphs, 1, 128.0f, 3.0f).front().Density == 1.5f);
}

TEST_CASE(
	"shaped atlas pages are capped, keep the current draw list, and pack after eviction", "[render][text]"
) {
	const StagedAssets assets;
	auto package = Package();
	{
		// Pages referenced by the current draw list survive the cap; later sizes go missing
		// rather than evicting them.
		const auto shaped = engine::gui::ShapeText(package, {.Text = "W", .PixelSize = 200.0f});
		REQUIRE(shaped.Status == engine::gui::TextShapeStatus::Ok);
		REQUIRE(shaped.Glyphs.size() == 1);
		engine::render::ShapedGlyphAtlas atlas(200.0f);
		const auto first = atlas.Resolve(package, shaped.Glyphs, 7, 200.0f);
		REQUIRE(first.size() == 1);
		REQUIRE(first.front().Present);
		bool capped = false;
		for (int pixelSize = 201; pixelSize < 401; pixelSize++) {
			const auto result = atlas.Resolve(package, shaped.Glyphs, 7, static_cast<float>(pixelSize));
			REQUIRE(result.size() == 1);
			capped |= !result.front().Present;
		}
		CHECK(capped);
		CHECK(atlas.PageCount() == engine::render::ShapedGlyphAtlas::MAXIMUM_PAGES);
		CHECK(atlas.Resolve(package, shaped.Glyphs, 7, 200.0f) == first);
	}
	{
		// A new draw list evicts a page, and the next packing goes into that page.
		const auto wide = engine::gui::ShapeText(package, {.Text = "W", .PixelSize = 960.0f});
		const auto narrow = engine::gui::ShapeText(package, {.Text = "i", .PixelSize = 100.0f});
		REQUIRE(wide.Status == engine::gui::TextShapeStatus::Ok);
		REQUIRE(narrow.Status == engine::gui::TextShapeStatus::Ok);
		REQUIRE(wide.Glyphs.size() == 1);
		REQUIRE(narrow.Glyphs.size() == 1);
		engine::render::ShapedGlyphAtlas atlas(960.0f);
		for (int size = 960; size < 964; size++) {
			const auto resolved = atlas.Resolve(package, wide.Glyphs, 1, static_cast<float>(size));
			REQUIRE(resolved.size() == 1);
			REQUIRE(resolved.front().Present);
		}
		REQUIRE(atlas.PageCount() == engine::render::ShapedGlyphAtlas::MAXIMUM_PAGES);
		const auto replacement = atlas.Resolve(package, wide.Glyphs, 2, 964.0f);
		REQUIRE(replacement.size() == 1);
		REQUIRE(replacement.front().Present);
		REQUIRE(replacement.front().Page == 0);
		const auto packed = atlas.Resolve(package, narrow.Glyphs, 2, 100.0f);
		REQUIRE(packed.size() == 1);
		REQUIRE(packed.front().Present);
		CHECK(packed.front().Page == replacement.front().Page);
	}
}
