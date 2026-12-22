#include <engine/core/Name.hpp>
#include <engine/core/Paths.hpp>
#include <engine/gui/ReferenceRaster.hpp>
#include <engine/gui/ShapeGeometry.hpp>
#include <engine/gui/ShapedText.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <limits>

TEST_SUITE_ID("engine.gui.reference_raster")

using Catch::Approx;
using engine::core::Color3;
using engine::core::ColorSequence;
using engine::core::Name;
using engine::core::NumberSequence;
using engine::core::Rect;
using engine::core::Vector2;
using namespace engine::gui;

namespace {
	DrawCommand Rectangle(Rect bounds, Color3 tint) {
		DrawCommand command;
		command.Kind = DrawKind::Rectangle;
		command.Bounds = bounds;
		command.Clip = {0.0f, 0.0f, 48.0f, 32.0f};
		command.Tint = tint;
		return command;
	}

	DrawOperation Operation(DrawOperationKind kind, size_t command) {
		DrawOperation operation;
		operation.Kind = kind;
		operation.Command = command;
		return operation;
	}

	ReferenceAsset Checkerboard() {
		ReferenceAsset asset;
		asset.Name = Name("test/checker");
		asset.Image.Width = 2;
		asset.Image.Height = 2;
		asset.Image.Pixels = {
			{255, 0, 0, 255},
			{0, 255, 0, 255},
			{0, 0, 255, 255},
			{255, 255, 255, 255},
		};
		return asset;
	}

	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base());
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	std::vector<std::byte> ReadFont(std::string_view name) {
		std::ifstream file(engine::core::Paths::Fonts() / name, std::ios::binary | std::ios::ate);
		if (!file) {
			return {};
		}
		const std::streamsize size = file.tellg();
		if (size <= 0) {
			return {};
		}
		std::vector<std::byte> bytes(static_cast<size_t>(size));
		file.seekg(0);
		if (!file.read(reinterpret_cast<char *>(bytes.data()), size)) {
			return {};
		}
		return bytes;
	}

	FontPackage Package() {
		FontPackage package;
		const std::vector<std::byte> inter = ReadFont("Inter.ttf");
		if (!inter.empty()) {
			REQUIRE(package.Add(Name("fonts/Inter.ttf"), FontFace::Regular, inter));
		}
		const std::vector<std::byte> noto = ReadFont("NotoSans.ttf");
		if (!noto.empty()) {
			REQUIRE(package.Add(Name("fonts/NotoSans.ttf"), FontFace::Regular, noto));
		}
		return package;
	}

	ShapedGlyph Glyph(float x, Color3 tint) {
		ShapedGlyph glyph;
		glyph.X = x;
		glyph.Y = 10.0f;
		glyph.AdvanceX = 3.0f;
		glyph.PixelSize = 8.0f;
		glyph.Tint = tint;
		return glyph;
	}

	DrawList GoldenList() {
		DrawList list;
		list.CanvasSize = {48.0f, 32.0f};
		const engine::ecs::Entity spatialCollector{1};
		list.Transforms.push_back({spatialCollector, {1.0f, 0.0f}, {1.0f, 1.0f}});

		list.Commands.push_back(Rectangle({0.0f, 0.0f, 48.0f, 32.0f}, {0.02f, 0.03f, 0.05f}));
		DrawCommand gradient = Rectangle({2.0f, 2.0f, 18.0f, 15.0f}, {1.0f, 1.0f, 1.0f});
		gradient.CornerRadius = 3.0f;
		gradient.Gradient = 0;
		list.Commands.push_back(gradient);
		DrawCommand outline = gradient;
		outline.Kind = DrawKind::Outline;
		outline.Thickness = 2.0f;
		outline.Tint = {1.0f, 1.0f, 1.0f};
		outline.Gradient = -1;
		list.Commands.push_back(outline);

		DrawGradient ramp;
		ramp.Color = ColorSequence{Color3{1.0f, 0.0f, 0.0f}, Color3{0.0f, 0.0f, 1.0f}};
		ramp.Transparency = NumberSequence{0.0f};
		ramp.Origin = {2.0f, 2.0f};
		ramp.Axis = {16.0f, 0.0f};
		list.Gradients.push_back(ramp);

		DrawCommand image = Rectangle({21.0f, 2.0f, 32.0f, 10.0f}, {1.0f, 1.0f, 1.0f});
		image.Kind = DrawKind::Image;
		image.Image = Name("test/checker");
		list.Commands.push_back(image);
		DrawCommand slice = image;
		slice.Bounds = {35.0f, 2.0f, 47.0f, 11.0f};
		slice.Scale = ScaleType::Slice;
		slice.SliceCenter = {0.5f, 0.5f, 1.5f, 1.5f};
		list.Commands.push_back(slice);
		DrawCommand tile = image;
		tile.Bounds = {21.0f, 13.0f, 32.0f, 21.0f};
		tile.Clip = {21.0f, 13.0f, 28.0f, 21.0f};
		tile.Scale = ScaleType::Tile;
		tile.Tile = {3.0f, 2.0f};
		list.Commands.push_back(tile);

		DrawCommand masked = Rectangle({3.0f, 18.0f, 18.0f, 30.0f}, {0.0f, 1.0f, 0.0f});
		list.Commands.push_back(masked);
		DrawCommand firstGroup = Rectangle({21.0f, 23.0f, 31.0f, 30.0f}, {1.0f, 0.0f, 0.0f});
		firstGroup.Transparency = 0.25f;
		list.Commands.push_back(firstGroup);
		DrawCommand secondGroup = firstGroup;
		secondGroup.Bounds = {26.0f, 20.0f, 36.0f, 28.0f};
		secondGroup.Tint = {0.0f, 0.0f, 1.0f};
		list.Commands.push_back(secondGroup);
		DrawCommand viewport = Rectangle({38.0f, 15.0f, 47.0f, 30.0f}, {});
		viewport.Kind = DrawKind::Viewport;
		viewport.Collector = spatialCollector;
		list.Commands.push_back(viewport);

		DrawCommand text = Rectangle({2.0f, 16.0f, 18.0f, 30.0f}, {});
		text.Kind = DrawKind::Text;
		text.Shaping.Glyphs = {Glyph(10.0f, {1.0f, 1.0f, 0.0f}), Glyph(6.0f, {0.0f, 1.0f, 1.0f})};
		// The visual order is right-to-left even though the source byte order is
		// the opposite. Rasterising the published glyph positions is the contract.
		ShapedRun rtl;
		rtl.GlyphCount = 2;
		rtl.RightToLeft = true;
		text.Shaping.Runs.push_back(rtl);
		list.Commands.push_back(text);

		DrawOperation beginMask = Operation(DrawOperationKind::BeginMask, 6);
		beginMask.Bounds = {3.0f, 18.0f, 18.0f, 30.0f};
		beginMask.Clip = {0.0f, 0.0f, 48.0f, 32.0f};
		beginMask.CornerRadius = 4.0f;
		DrawOperation endMask = Operation(DrawOperationKind::EndMask, 7);
		DrawOperation beginGroup = Operation(DrawOperationKind::BeginGroup, 7);
		beginGroup.Transparency = 0.5f;
		DrawOperation endGroup = Operation(DrawOperationKind::EndGroup, 9);
		list.Operations = {beginMask, endMask, beginGroup, endGroup};
		return list;
	}
}

TEST_CASE("the reference raster pins a headless visual contract", "[gui][reference_image]") {
	const std::array assets{Checkerboard()};
	const ReferenceImage image = RasterizeReference(GoldenList(), 48, 32, assets);
	REQUIRE(image.Valid());
	CHECK(image.At(1, 1) == ReferencePixel{5, 8, 13, 255});
	CHECK(image.At(5, 8).R > 20);
	CHECK(image.At(5, 8).B < image.At(15, 8).B);
	CHECK(image.At(22, 3) == ReferencePixel{255, 0, 0, 255});
	CHECK(image.At(22, 14) == ReferencePixel{255, 255, 255, 255});
	CHECK(image.At(30, 14).B < 20);
	CHECK(image.At(3, 18).G < 100);
	CHECK(image.At(6, 24).G > 200);
	CHECK(image.At(28, 25).R > 20);
	CHECK(image.At(28, 25).B > 80);
	CHECK(image.At(38, 16).B < 20);
	CHECK(image.At(40, 16).R == 51);
	CHECK(image.At(40, 16).B == 51);
	CHECK(image.At(9, 21).G > 200);

	// This hash is the compact golden image. Every source pixel stays observable
	// through the samples above, while a reviewer gets one stable line to update
	// when accepting an intentional whole-image change.
	CHECK(ReferenceImageHash(image) == UINT64_C(9095037545483083626));
}

TEST_CASE("the reference comparator enforces a strict changed-area budget", "[gui][reference_image]") {
	ReferenceImage before;
	before.Width = 10;
	before.Height = 10;
	before.Pixels.resize(100, {12, 24, 36, 255});
	ReferenceImage after = before;
	after.Pixels[0].R++;
	after.Pixels[1].G += 4;

	const ReferenceComparison tolerant = CompareReferenceImages(before, after, 1, 0.02f);
	CHECK(tolerant.ChangedPixels == 1);
	CHECK(tolerant.ChangedArea == Approx(0.01f));
	CHECK(tolerant.MaximumChannelDifference == 4);
	CHECK(tolerant.WithinChangedAreaCap);

	const ReferenceComparison strict = CompareReferenceImages(before, after, 1, 0.005f);
	CHECK_FALSE(strict.WithinChangedAreaCap);
}

TEST_CASE(
	"the reference raster paints pinned multilingual glyph coverage at published bidi positions",
	"[gui][reference_image][text]"
) {
	const StagedAssets assets;
	const FontPackage package = Package();
	REQUIRE(package.Faces().size() >= 2);
	const ShapedText shaped = ShapeText(
		package,
		TextShapeRequest{
			.Text = "A \xD7\x90\xD7\x91\xD7\x92", .Direction = TextDirection::Automatic, .PixelSize = 20.0f
		}
	);
	REQUIRE(shaped.Status == TextShapeStatus::Ok);
	REQUIRE_FALSE(shaped.Runs.empty());
	CHECK(std::any_of(shaped.Runs.begin(), shaped.Runs.end(), [](const ShapedRun &run) {
		return run.RightToLeft;
	}));
	REQUIRE_FALSE(shaped.Glyphs.empty());

	DrawList list;
	DrawCommand text = Rectangle({4.0f, 2.0f, 92.0f, 30.0f}, {1.0f, 1.0f, 1.0f});
	text.Kind = DrawKind::Text;
	text.TextSize = 20;
	text.XAlignment = TextXAlignment::Left;
	text.YAlignment = TextYAlignment::Top;
	text.Clip = {4.0f, 2.0f, 48.0f, 30.0f};
	text.Shaping = shaped;
	list.Commands.push_back(text);

	const ReferenceImage image = RasterizeReference(list, 96, 32, {}, &package);
	REQUIRE(image.Valid());
	size_t covered = 0;
	for (const ReferencePixel pixel : image.Pixels) {
		covered += pixel.A != 0 ? 1 : 0;
	}
	CHECK(covered > 40);
	CHECK(covered < 500);
	size_t outsideClip = 0;
	for (uint32_t y = 0; y < image.Height; y++) {
		for (uint32_t x = 48; x < image.Width; x++) {
			outsideClip += image.At(x, y).A != 0 ? 1 : 0;
		}
	}
	CHECK(outsideClip == 0);
	CHECK(ReferenceImageHash(image) == UINT64_C(15614348581866484202));
}

TEST_CASE(
	"the reference raster refuses hostile dimensions, nested targets and oversized text",
	"[gui][reference_image]"
) {
	SECTION("the reference raster refuses hostile dimensions and nested targets before allocation") {
		DrawList empty;
		CHECK_FALSE(RasterizeReference(
						empty, std::numeric_limits<uint32_t>::max(), std::numeric_limits<uint32_t>::max()
		)
						.Valid());
		CHECK_FALSE(RasterizeReference(empty, 1025, 1024).Valid());

		DrawList groups;
		for (size_t index = 0; index < MAXIMUM_REFERENCE_RASTER_GROUPS + 1; index++) {
			groups.Operations.push_back(Operation(DrawOperationKind::BeginGroup, 0));
		}
		for (size_t index = 0; index < MAXIMUM_REFERENCE_RASTER_GROUPS + 1; index++) {
			groups.Operations.push_back(Operation(DrawOperationKind::EndGroup, 0));
		}
		CHECK_FALSE(RasterizeReference(groups, 1, 1).Valid());

		DrawList byteBudget;
		for (size_t index = 0; index < 4; index++) {
			byteBudget.Operations.push_back(Operation(DrawOperationKind::BeginGroup, 0));
		}
		for (size_t index = 0; index < 4; index++) {
			byteBudget.Operations.push_back(Operation(DrawOperationKind::EndGroup, 0));
		}
		CHECK_FALSE(RasterizeReference(byteBudget, 1024, 1024).Valid());
	}

	SECTION("the reference raster rejects text that exceeds its fixed coverage budget") {
		const StagedAssets assets;
		const FontPackage package = Package();
		REQUIRE_FALSE(package.Faces().empty());
		const ShapedText shaped = ShapeText(package, TextShapeRequest{.Text = "A", .PixelSize = 16.0f});
		REQUIRE(shaped.Status == TextShapeStatus::Ok);
		REQUIRE(shaped.Glyphs.size() == 1);

		DrawList list;
		DrawCommand text = Rectangle({0.0f, 0.0f, 64.0f, 32.0f}, {1.0f, 1.0f, 1.0f});
		text.Kind = DrawKind::Text;
		text.TextSize = 16;
		text.Shaping.Glyphs.assign(MAXIMUM_REFERENCE_RASTER_GLYPHS / 2 + 1, shaped.Glyphs.front());
		list.Commands.push_back(text);
		list.Commands.push_back(text);
		CHECK_FALSE(RasterizeReference(list, 64, 32, {}, &package).Valid());
	}
}

TEST_CASE(
	"a rounded outline is even, meets its fill and matches its triangles", "[gui][reference_image][stroke]"
) {
	using namespace engine::gui;
	constexpr uint32_t SIDE = 80;
	const Rect element{20.0f, 20.0f, 60.0f, 60.0f};

	for (const float radius : {0.0f, 4.0f, 12.0f, 20.0f}) {
		for (const float thickness : {1.0f, 6.0f}) {
			INFO("radius " << radius << ", thickness " << thickness);
			DrawCommand fill = Rectangle(element, {1.0f, 1.0f, 1.0f});
			fill.Clip = {0.0f, 0.0f, float(SIDE), float(SIDE)};
			fill.CornerRadius = radius;
			fill.Underlap = std::min(thickness - 0.5f, 1.0f);
			DrawCommand ring = fill;
			ring.Kind = DrawKind::Outline;
			ring.Bounds = {
				element.Min - Vector2{thickness, thickness}, element.Max + Vector2{thickness, thickness}
			};
			ring.CornerRadius = radius + thickness;
			ring.Thickness = thickness;

			// The band alone covers as much of a diagonal as it is thick, to within
			// what a pixel can show.
			DrawList list;
			list.Commands = {ring};
			const ReferenceImage band = RasterizeReference(list, SIDE, SIDE);
			float side = 0.0f;
			float diagonal = 0.0f;
			for (uint32_t at = 0; at < SIDE / 2; at++) {
				side += band.At(at, SIDE / 2).A / 255.0f;
				diagonal += band.At(at, at).A / 255.0f * std::sqrt(2.0f);
			}
			CHECK(side == Approx(thickness).margin(0.02f));
			if (radius > 0.0f) CHECK(diagonal == Approx(thickness).margin(0.45f));

			// Over its fill, in one colour, nothing behind shows along the join.
			list.Commands = {fill, ring};
			const ReferenceImage whole = RasterizeReference(list, SIDE, SIDE);
			const ShapeEdges outside =
				ResolveShapeEdges({.Bounds = ring.Bounds, .Radius = ring.CornerRadius});
			for (uint32_t y = 0; y < SIDE; y++) {
				for (uint32_t x = 0; x < SIDE; x++) {
					if (ShapeCoverage(outside, {x + 0.5f, y + 0.5f}) >= 1.0f) CHECK(whole.At(x, y).A >= 236);
				}
			}

			// What the painters draw as triangles is what the raster measures.
			// Summing rather than blending also catches a pair that overlaps.
			const ShapeEdges edges = ResolveShapeEdges(
				{.Bounds = ring.Bounds, .Radius = ring.CornerRadius, .Thickness = thickness}
			);
			ShapeTriangles shape;
			TessellateShape(edges, 0.5f, shape);
			float worst = 0.0f;
			for (uint32_t y = 0; y < SIDE; y++) {
				for (uint32_t x = 0; x < SIDE; x++) {
					// Off the exact centre, where a point can lie on a shared edge.
					const Vector2 point{x + 0.5013f, y + 0.5007f};
					float covered = 0.0f;
					for (size_t index = 0; index < shape.Indices.size(); index += 3) {
						const ShapeVertex &a = shape.Vertices[shape.Indices[index]];
						const ShapeVertex &b = shape.Vertices[shape.Indices[index + 1]];
						const ShapeVertex &c = shape.Vertices[shape.Indices[index + 2]];
						const auto cross = [](const Vector2 &from, const Vector2 &to, const Vector2 &at) {
							return (to.X - from.X) * (at.Y - from.Y) - (to.Y - from.Y) * (at.X - from.X);
						};
						const float area = cross(a.Point, b.Point, c.Point);
						if (std::abs(area) < 1e-5f) continue;
						const float u = cross(b.Point, c.Point, point) / area;
						const float v = cross(c.Point, a.Point, point) / area;
						if (u < 0.0f || v < 0.0f || u + v > 1.0f) continue;
						const float inside = u * a.Inside + v * b.Inside + (1.0f - u - v) * c.Inside;
						covered += std::clamp(inside + 0.5f, 0.0f, 1.0f);
					}
					worst = std::max(worst, std::abs(covered - ShapeCoverage(edges, point)));
				}
			}
			CHECK(worst < 0.15f);
		}
	}
}
