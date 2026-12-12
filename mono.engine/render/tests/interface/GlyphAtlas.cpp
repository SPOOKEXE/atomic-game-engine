// The four faces, rasterised once, in one place.
//
// **This is the roadmap's open decision made concrete**: "the atlas is the
// decision inside it, unchanged: whichever module ends up owning the four
// faces, only one does". `ui` owned them through imgui, which was right while
// the editor was the only thing drawing text and stops being right the moment a
// shipped client has to draw a `ScreenGui` - `mono.client` does not link
// `Engine::ui` and must not.
//
// These cases run headless. Rasterising needs no device, which is what makes
// the atlas testable at all and is a reason to have built it before the
// pipeline that uploads it: a wrong glyph here would otherwise be found by
// looking at a screen.

#include <engine/core/Paths.hpp>
#include <engine/render/interface/GlyphAtlas.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>

TEST_SUITE_ID("engine.render.glyphatlas")

using engine::render::Glyph;
using engine::render::GlyphAtlas;
using engine::render::Typeface;

namespace {
	// The staged assets, which is where the fonts are.
	// The fonts are staged beside the test binary, the same way a program's are
	// staged beside it - `mono_add_tests` copies them for a test that links
	// something which reads them.
	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base());
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	bool FontsPresent() {
		return std::filesystem::exists(engine::core::Paths::Assets() / "fonts" / "Inter.ttf");
	}
}

TEST_CASE("the atlas bakes every vendored face into one padded sheet", "[render][glyphatlas]") {
	{
		GlyphAtlas refused;
		CHECK_FALSE(refused.Build(0.0f));
		CHECK_FALSE(refused.Ready());
		CHECK_FALSE(refused.Build(-8.0f));
	}

	const StagedAssets assets;
	if (!FontsPresent()) {
		SUCCEED("no staged fonts; the atlas reports that rather than failing");
		return;
	}

	GlyphAtlas atlas;
	REQUIRE(atlas.Build(16.0f));
	REQUIRE(atlas.Ready());

	// A power of two, which a sampler wants and a driver will not quietly re-lay-out.
	CHECK(atlas.Width() == atlas.Height());
	CHECK((atlas.Width() & (atlas.Width() - 1)) == 0);
	CHECK(atlas.Coverage().size() == static_cast<size_t>(atlas.Width()) * atlas.Height());

	// Every face has an 'A' with pixels: a face that failed to load leaves its whole range
	// empty, which only a per-face check catches.
	for (int face = 0; face < static_cast<int>(Typeface::Count); face++) {
		INFO("face " << face);
		const Glyph *letter = atlas.Find(static_cast<Typeface>(face), U'A');
		REQUIRE(letter != nullptr);
		CHECK(letter->Width > 0);
		CHECK(letter->Height > 0);
		CHECK(letter->Advance > 0.0f);
	}

	// LineHeight is the font's own metric, and these faces declare a zero line gap, so it is
	// the em size. The spacing a layout leaves is gui::LINE_SPACING, the engine's choice.
	CHECK(atlas.LineHeight() >= 16.0f);

	// A space has an advance and no pixels; metrics without an outline are not a failure.
	const Glyph *space = atlas.Find(Typeface::Interface, U' ');
	REQUIRE(space != nullptr);
	CHECK(space->Advance > 0.0f);
	CHECK(space->Width == 0);

	// Outside the baked range is null rather than a zero-size box, so a caller draws its
	// missing-glyph marker.
	CHECK(atlas.Find(Typeface::Interface, U'中') == nullptr);
	CHECK(atlas.Find(Typeface::Interface, 0) == nullptr);
	CHECK(atlas.Find(Typeface::Count, U'A') == nullptr);

	// Measuring is the sum of advances. Monospace makes a dropped or doubled glyph provable:
	// ten characters are exactly ten times one.
	CHECK(atlas.Measure(Typeface::Interface, "") == 0.0f);
	const float one = atlas.Measure(Typeface::Interface, "M");
	CHECK(one > 0.0f);
	CHECK(atlas.Measure(Typeface::Interface, "MM") > one);
	const float single = atlas.Measure(Typeface::Monospace, "x");
	CHECK(std::abs(atlas.Measure(Typeface::Monospace, "xxxxxxxxxx") - single * 10.0f) < 0.01f);

	// Glyphs are padded so a filtering sampler cannot read a neighbour: the column left of
	// every glyph is empty. The count guards against checking nothing.
	const std::vector<uint8_t> &pixels = atlas.Coverage();
	const uint32_t width = atlas.Width();
	size_t checked = 0;
	for (char32_t codepoint = U'A'; codepoint <= U'Z'; codepoint++) {
		const Glyph *glyph = atlas.Find(Typeface::Interface, codepoint);
		if (glyph == nullptr || glyph->X == 0 || glyph->Width == 0) {
			continue;
		}
		for (uint16_t row = 0; row < glyph->Height; row++) {
			const size_t left =
				static_cast<size_t>(glyph->Y + row) * width + static_cast<size_t>(glyph->X) - 1;
			REQUIRE(left < pixels.size());
			CHECK(pixels[left] == 0);
		}
		checked++;
	}
	CHECK(checked > 20);

	// Fills and glyphs share one pipeline, which samples one solid texel. It takes a rect from
	// the packer, so no large glyph can land on it, and is padded like any glyph. The UV names
	// the texel centre, so truncating lands on it.
	const engine::core::Vector2 uv = atlas.WhiteTexel();
	CHECK(uv.X > 0.0f);
	CHECK(uv.Y > 0.0f);
	CHECK(uv.X < 1.0f);
	CHECK(uv.Y < 1.0f);
	const auto x = static_cast<uint32_t>(uv.X * static_cast<float>(atlas.Width()));
	const auto y = static_cast<uint32_t>(uv.Y * static_cast<float>(atlas.Height()));
	CHECK(pixels[static_cast<size_t>(y) * width + x] == 255);
	CHECK(pixels[static_cast<size_t>(y) * width + x - 1] == 0);
	CHECK(pixels[static_cast<size_t>(y) * width + x + 1] == 0);
	CHECK(pixels[static_cast<size_t>(y - 1) * width + x] == 0);
	CHECK(pixels[static_cast<size_t>(y + 1) * width + x] == 0);

	// The slot offset keeps the white texel from being returned for the first codepoint.
	const Glyph *first = atlas.Find(Typeface::Interface, GlyphAtlas::FIRST_CODEPOINT);
	REQUIRE(first != nullptr);
	CHECK(first->Width == 0);
}
