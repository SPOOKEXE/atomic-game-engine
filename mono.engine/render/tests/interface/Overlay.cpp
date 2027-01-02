#include <engine/render/interface/DebugText.hpp>
#include <engine/render/interface/Overlay.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

TEST_SUITE_ID("engine.render.overlay")

namespace DebugText = engine::render::DebugText;
using engine::render::OverlayImage;

namespace {
	// The image is RGBA8; this reads one channel back out.
	uint8_t At(const OverlayImage &image, int x, int y, int channel) {
		const size_t index =
			(static_cast<size_t>(y) * static_cast<size_t>(image.GetWidth()) + static_cast<size_t>(x)) *
				OverlayImage::BYTES_PER_PIXEL +
			static_cast<size_t>(channel);
		return image.GetPixels()[index];
	}

	bool AnyPixelSet(const OverlayImage &image) {
		for (size_t index = 0; index < image.GetByteCount(); index++) {
			if (image.GetPixels()[index] != 0) {
				return true;
			}
		}
		return false;
	}
}

TEST_CASE("blending writes, clips and rounds premultiplied colour", "[overlay]") {
	OverlayImage image;
	REQUIRE(image.IsEmpty());
	REQUIRE_FALSE(image.IsDirty());

	image.Resize(16, 16);
	REQUIRE_FALSE(image.IsEmpty());
	REQUIRE(image.GetByteCount() == 16u * 16u * 4u);
	REQUIRE_FALSE(image.IsDirty());

	// A zero-alpha blend changes nothing, not even the dirty flag.
	image.Blend(0, 0, 16, 16, 255, 255, 255, 0);
	REQUIRE_FALSE(image.IsDirty());
	REQUIRE_FALSE(AnyPixelSet(image));

	image.Blend(2, 3, 4, 5, 10, 20, 30, 255);
	REQUIRE(image.IsDirty());
	REQUIRE(At(image, 2, 3, 0) == 10);
	REQUIRE(At(image, 2, 3, 1) == 20);
	REQUIRE(At(image, 2, 3, 2) == 30);
	REQUIRE(At(image, 2, 3, 3) == 255);
	// Just inside the far corner, and just outside it.
	REQUIRE(At(image, 5, 7, 3) == 255);
	REQUIRE(At(image, 6, 7, 3) == 0);
	REQUIRE(At(image, 5, 8, 3) == 0);

	// Clear resets dirty, which is what lets the renderer skip the upload and the pass.
	image.Clear();
	REQUIRE_FALSE(image.IsDirty());
	REQUIRE_FALSE(AnyPixelSet(image));

	// Opaque stores the source on a short path. Only over a non-empty destination does a
	// result that ignores the destination fail.
	image.Resize(8, 8);
	image.Blend(0, 0, 8, 8, 200, 100, 50, 255);
	image.Blend(1, 1, 2, 2, 10, 20, 30, 255);
	REQUIRE(At(image, 1, 1, 0) == 10);
	REQUIRE(At(image, 1, 1, 1) == 20);
	REQUIRE(At(image, 1, 1, 2) == 30);
	REQUIRE(At(image, 1, 1, 3) == 255);
	REQUIRE(At(image, 3, 1, 0) == 200);

	// Resizing to the same size keeps the contents; a new size starts empty.
	image.Resize(8, 8);
	REQUIRE(At(image, 1, 1, 0) == 10);
	image.Resize(8, 8);
	image.Clear();

	// Every caller may draw off the edge; Blend clips once so no caller has to.
	image.Blend(-4, -4, 6, 6, 255, 255, 255, 255);
	image.Blend(6, 6, 10, 10, 255, 255, 255, 255);
	image.Blend(100, 100, 4, 4, 255, 255, 255, 255);
	image.Blend(-50, 0, 4, 4, 255, 255, 255, 255);
	REQUIRE(At(image, 0, 0, 3) == 255);
	REQUIRE(At(image, 1, 1, 3) == 255);
	REQUIRE(At(image, 2, 2, 3) == 0);
	REQUIRE(At(image, 7, 7, 3) == 255);

	image.Resize(16, 16);
	REQUIRE_FALSE(AnyPixelSet(image));

	// 255 * 128 / 255 = 128, and the rounding term must not push it past that.
	image.Blend(0, 0, 4, 4, 255, 255, 255, 128);
	REQUIRE(At(image, 0, 0, 0) == 128);

	// Without the rounding term, layering drifts down and never reaches white.
	for (int pass = 0; pass < 7; pass++) {
		image.Blend(0, 0, 4, 4, 255, 255, 255, 128);
	}
	REQUIRE(At(image, 0, 0, 0) >= 254);
}

TEST_CASE("no channel ever exceeds the alpha carrying it", "[overlay]") {
	// The premultiplied storage invariant. Colours that round while alpha truncates land a
	// step apart: (R=100, A=100) under red at alpha 128 gave R=178, A=177, which the GPU's
	// premultiplied blend shows as faint over-brightness. Swept, because this is the property.
	OverlayImage image;

	for (int destinationAlpha = 0; destinationAlpha <= 255; destinationAlpha += 5) {
		for (int sourceAlpha = 0; sourceAlpha <= 255; sourceAlpha += 5) {
			image.Resize(2, 2);
			image.Clear();

			// A fully saturated destination is where the invariant is tightest.
			image.Blend(0, 0, 2, 2, 255, 255, 255, static_cast<uint8_t>(destinationAlpha));
			image.Blend(0, 0, 2, 2, 255, 255, 255, static_cast<uint8_t>(sourceAlpha));

			const uint8_t alpha = At(image, 0, 0, 3);
			INFO("destination alpha " << destinationAlpha << ", source alpha " << sourceAlpha);
			CHECK(At(image, 0, 0, 0) <= alpha);
			CHECK(At(image, 0, 0, 1) <= alpha);
			CHECK(At(image, 0, 0, 2) <= alpha);
		}
	}
}

TEST_CASE("Fill is Blend over a transparent destination, row for row", "[overlay]") {
	// Fill is only a fast path; if it disagrees with Blend every debug panel changes colour.
	// Checked across the alpha range rather than at the one value the panels use.
	for (int alpha = 1; alpha <= 255; alpha++) {
		OverlayImage blended;
		OverlayImage filled;
		blended.Resize(4, 4);
		filled.Resize(4, 4);

		const auto value = static_cast<uint8_t>(alpha);
		blended.Blend(0, 0, 4, 4, 8, 10, 16, value);
		filled.Fill(0, 0, 4, 4, 8, 10, 16, value);

		for (int channel = 0; channel < 4; channel++) {
			REQUIRE(At(filled, 2, 2, channel) == At(blended, 2, 2, channel));
		}
	}

	OverlayImage image;
	image.Resize(8, 8);
	image.Fill(0, 0, 8, 8, 255, 255, 255, 0);
	REQUIRE_FALSE(image.IsDirty());
	REQUIRE(At(image, 1, 1, 3) == 0);

	// The first row is written pixel by pixel and the rest are copies of it; a row count off
	// by one leaves the last row of every panel transparent.
	image.Fill(1, 1, 5, 5, 200, 100, 50, 255);
	REQUIRE(image.IsDirty());
	for (int y = 1; y < 6; y++) {
		for (int x = 1; x < 6; x++) {
			REQUIRE(At(image, x, y, 0) == 200);
			REQUIRE(At(image, x, y, 3) == 255);
		}
	}
	REQUIRE(At(image, 0, 1, 3) == 0);
	REQUIRE(At(image, 6, 1, 3) == 0);
	REQUIRE(At(image, 1, 0, 3) == 0);
	REQUIRE(At(image, 1, 6, 3) == 0);

	// Off every edge, past them entirely, and zero width: clipped as Blend clips.
	image.Clear();
	image.Fill(-4, -4, 6, 6, 200, 100, 50, 208);
	image.Fill(6, 6, 10, 10, 200, 100, 50, 208);
	image.Fill(100, 100, 4, 4, 200, 100, 50, 208);
	image.Fill(0, 0, 0, 4, 200, 100, 50, 208);
	REQUIRE(At(image, 0, 0, 3) == 208);
	REQUIRE(At(image, 1, 1, 3) == 208);
	REQUIRE(At(image, 3, 3, 3) == 0);
	REQUIRE(At(image, 7, 7, 3) == 208);
}

TEST_CASE("the upload region is the union of what was drawn and what the texture still holds", "[overlay]") {
	{
		// The image is window sized and the panels are a corner of it, so only what was drawn
		// travels. Every entry point records what it touched, the text rasteriser included.
		OverlayImage image;
		image.Resize(400, 300);
		REQUIRE(image.UploadRegion().Width == 0);
		REQUIRE(image.UploadRegion().Height == 0);

		image.Fill(100, 100, 20, 20, 8, 10, 16, 208);
		auto region = image.UploadRegion();
		REQUIRE(region.X == 100);
		REQUIRE(region.Y == 100);
		REQUIRE(region.Width == 20);
		REQUIRE(region.Height == 20);

		image.Blend(10, 200, 30, 30, 255, 255, 255, 255);
		DebugText::Draw(image, 300, 5, "TEXT", 255, 255, 255, 2);
		region = image.UploadRegion();
		REQUIRE(region.X == 10);
		REQUIRE(region.Y == 5);
		REQUIRE(region.X + region.Width >= 300);
		REQUIRE(region.Y + region.Height == 230);
	}
	{
		// After an upload there is nothing to send but still something to draw, which lets the
		// panels be redrawn far less often than they are presented.
		OverlayImage image;
		image.Resize(400, 300);
		image.Fill(0, 0, 100, 100, 8, 10, 16, 208);
		REQUIRE(image.IsDirty());
		REQUIRE(image.HasContent());
		image.MarkUploaded();
		REQUIRE_FALSE(image.IsDirty());
		REQUIRE(image.HasContent());
		REQUIRE(image.UploadRegion().Width == 0);

		// The same panel redrawn in place sends only its own region.
		image.Clear();
		image.Fill(0, 0, 100, 100, 8, 10, 16, 208);
		REQUIRE(image.UploadRegion().Width == 100);
		REQUIRE(image.UploadRegion().Height == 100);
	}
	{
		// A large uploaded panel, then several frames with nothing drawn, then a small panel in
		// its corner. The texture still holds the large one, so the region covers it.
		OverlayImage image;
		image.Resize(400, 300);
		image.Fill(0, 0, 200, 200, 8, 10, 16, 208);
		image.MarkUploaded();
		image.Clear();
		image.Clear();
		image.Clear();
		image.Fill(0, 0, 50, 50, 8, 10, 16, 208);
		const auto region = image.UploadRegion();
		REQUIRE(region.X == 0);
		REQUIRE(region.Y == 0);
		REQUIRE(region.Width == 200);
		REQUIRE(region.Height == 200);

		// A resize means a new texture with nothing on it to correct.
		image.MarkUploaded();
		image.Clear();
		image.Resize(800, 600);
		REQUIRE_FALSE(image.IsDirty());
		REQUIRE(image.UploadRegion().Width == 0);
	}
}

TEST_CASE("clearing after an upload zeroes the pixels and asks for the erase", "[overlay]") {
	// MarkUploaded empties the dirty rectangle without zeroing anything, so a Clear that erased
	// only the dirty rectangle would erase nothing and re-upload the old picture.
	OverlayImage image;
	image.Resize(64, 32);
	image.Fill(4, 4, 32, 16, 8, 10, 16, 255);
	image.MarkUploaded();
	image.Clear();

	// Zero pixels make the upload an erase; the region makes it happen.
	REQUIRE_FALSE(AnyPixelSet(image));
	REQUIRE_FALSE(image.HasContent());
	REQUIRE(image.UploadRegion().Width == 32);
	REQUIRE(image.UploadRegion().Height == 16);

	// Clearing again before the erase is uploaded keeps both.
	image.Clear();
	image.Clear();
	REQUIRE_FALSE(AnyPixelSet(image));
	REQUIRE(image.UploadRegion().Width == 32);

	// A panel that shrinks leaves nothing of the larger one: the "fps counter appears twice"
	// report, where old glyphs stayed and new ones drew beside them.
	image.Fill(0, 0, 40, 24, 8, 10, 16, 255);
	image.MarkUploaded();
	image.Clear();
	image.Fill(0, 0, 10, 8, 8, 10, 16, 255);
	REQUIRE(At(image, 5, 4, 3) == 255);
	REQUIRE(At(image, 30, 4, 3) == 0);
	REQUIRE(At(image, 5, 20, 3) == 0);
	REQUIRE(At(image, 30, 20, 3) == 0);
}

TEST_CASE("text measures and draws glyphs at the advance it reports", "[overlay]") {
	REQUIRE(DebugText::Measure("", 1) == 0);
	REQUIRE(DebugText::Measure("A", 1) == DebugText::GLYPH_WIDTH);
	REQUIRE(DebugText::Measure("AB", 1) == DebugText::ADVANCE * 2 - 1);
	REQUIRE(DebugText::Measure("AB", 2) == (DebugText::ADVANCE * 2 - 1) * 2);

	const auto drawn = [](std::string_view text, int scale) {
		OverlayImage image;
		image.Resize(64, 16);
		DebugText::Draw(image, 0, 0, text, 255, 255, 255, scale);
		return image;
	};
	const auto same = [](const OverlayImage &a, const OverlayImage &b) {
		return std::equal(a.GetPixels(), a.GetPixels() + a.GetByteCount(), b.GetPixels());
	};

	{
		// '0' is 111 / 101 / ...: the top row is one run of three, and the middle row's gap
		// must not be swallowed by the run.
		const OverlayImage image = drawn("0", 1);
		REQUIRE(image.IsDirty());
		REQUIRE(At(image, 0, 0, 3) == 255);
		REQUIRE(At(image, 1, 0, 3) == 255);
		REQUIRE(At(image, 2, 0, 3) == 255);
		REQUIRE(At(image, 0, 1, 3) == 255);
		REQUIRE(At(image, 1, 1, 3) == 0);
		REQUIRE(At(image, 2, 1, 3) == 255);
	}
	{
		// Spaces are skipped without walking their bits, but the cursor still moves.
		const OverlayImage image = drawn("   A", 1);
		for (int x = 0; x < 3 * DebugText::ADVANCE; x++) {
			for (int y = 0; y < 5; y++) {
				REQUIRE(At(image, x, y, 3) == 0);
			}
		}
		REQUIRE(At(image, 3 * DebugText::ADVANCE, 0, 3) == 255);
	}

	// An unknown character takes a glyph's width and draws nothing, so columns stay aligned.
	REQUIRE_FALSE(AnyPixelSet(drawn("~", 1)));
	REQUIRE(DebugText::Measure("~", 1) == DebugText::Measure("A", 1));

	// The font has one case; lowercase draws as uppercase rather than as nothing.
	REQUIRE(same(drawn("fps", 1), drawn("FPS", 1)));

	// Scale multiplies every glyph pixel.
	const auto lit = [](const OverlayImage &image) {
		size_t count = 0;
		for (size_t index = 3; index < image.GetByteCount(); index += 4) {
			count += image.GetPixels()[index] != 0 ? 1 : 0;
		}
		return count;
	};
	REQUIRE(lit(drawn("8", 1)) > 0);
	REQUIRE(lit(drawn("8", 2)) == lit(drawn("8", 1)) * 4);

	// DebugPanelData::Scale is an unbounded public int, so a scale below one has to measure
	// and draw as one in all three functions.
	REQUIRE(DebugText::Measure("ABC", 0) == DebugText::Measure("ABC", 1));
	REQUIRE(DebugText::Measure("ABC", -3) == DebugText::Measure("ABC", 1));
	REQUIRE(DebugText::LineHeight(0) == DebugText::LineHeight(1));
	REQUIRE(DebugText::LineHeight(-3) == DebugText::LineHeight(1));
	REQUIRE(same(drawn("ABC", 0), drawn("ABC", 1)));
}

TEST_CASE("text near an edge takes the clipped path and draws the same pixels", "[overlay]") {
	// Text fully inside skips per-run clipping and writes straight into the buffer. Exactly as
	// wide as the text needs fails the whole-string bounds test on the trailing advance, so
	// the clipped path runs, and the two paths must agree.
	OverlayImage wide;
	OverlayImage tight;
	wide.Resize(200, 40);
	tight.Resize(DebugText::Measure("ABC 123", 2), 40);
	DebugText::Draw(wide, 0, 0, "ABC 123", 200, 100, 50, 2);
	DebugText::Draw(tight, 0, 0, "ABC 123", 200, 100, 50, 2);

	REQUIRE(tight.GetWidth() > 0);
	for (int y = 0; y < tight.GetHeight(); y++) {
		for (int x = 0; x < tight.GetWidth(); x++) {
			REQUIRE(At(tight, x, y, 0) == At(wide, x, y, 0));
			REQUIRE(At(tight, x, y, 3) == At(wide, x, y, 3));
		}
	}

	// The unclipped path has no bounds check, so each of these must take the clipped one.
	// The sanitiser build is what catches a wrong choice here.
	OverlayImage image;
	image.Resize(16, 16);
	DebugText::Draw(image, -8, -3, "OFF THE EDGE", 255, 255, 255, 2);
	DebugText::Draw(image, 12, 12, "OFF THE EDGE", 255, 255, 255, 2);
	DebugText::Draw(image, 0, -20, "ABOVE", 255, 255, 255, 1);
	DebugText::Draw(image, 0, 40, "BELOW", 255, 255, 255, 1);
	DebugText::Draw(image, 500, 0, "RIGHT", 255, 255, 255, 1);
	REQUIRE(image.GetByteCount() == 16u * 16u * OverlayImage::BYTES_PER_PIXEL);
	REQUIRE(AnyPixelSet(image));
}

TEST_CASE("a blend rounds every channel to the nearest value, alpha too", "[overlay]") {
	// An odd width, so that whole groups of pixels and the rest of a row are both there.
	constexpr int WIDTH = 256 + 3;
	OverlayImage image;
	size_t wrong = 0;
	for (uint32_t alpha = 1; alpha <= 255; alpha++)
		for (uint32_t colour = 0; colour <= 255; colour += 51) {
			image.Resize(0, 0);
			image.Resize(WIDTH, 1);
			image.Fill(0, 0, WIDTH, 1, 0, 0, 0, 255);
			for (int x = 0; x < WIDTH; x++)
				image.WriteOpaqueRun(x, 0, 1, uint8_t(x), uint8_t(255 - x), 0);
			image.Blend(0, 0, WIDTH, 1, uint8_t(colour), 40, uint8_t(255 - colour), uint8_t(alpha));
			for (int x = 0; x < WIDTH; x++) {
				const std::array<uint32_t, 4> under{uint8_t(x), uint8_t(255 - x), 0, 255};
				const std::array<uint32_t, 4> over{colour, 40, 255 - colour, 255};
				for (size_t channel = 0; channel < 4; channel++) {
					const uint32_t sum = over[channel] * alpha + under[channel] * (255 - alpha);
					wrong += image.GetPixels()[size_t(x) * 4 + channel] != (sum + 127) / 255;
				}
			}
		}
	CHECK(wrong == 0);
}

TEST_CASE("a clear leaves out only what it was told to keep", "[overlay]") {
	OverlayImage image;
	image.Resize(12, 10);
	image.Fill(1, 1, 10, 8, 200, 100, 50, 255);
	image.MarkUploaded();
	// Reaches over the painted part on the right, where nothing is to be touched.
	image.Clear({4, 3, 20, 4});
	for (int y = 0; y < 10; y++)
		for (int x = 0; x < 12; x++) {
			const bool painted = x >= 1 && x < 11 && y >= 1 && y < 9;
			const bool kept = painted && x >= 4 && y >= 3 && y < 7;
			INFO(x << ", " << y);
			CHECK((image.GetPixels()[size_t(y * 12 + x) * 4 + 3] != 0) == kept);
		}
	// The texture still shows all of it until the next upload.
	const auto region = image.UploadRegion();
	CHECK(region.Width == 10);
	CHECK(region.Height == 8);
}
