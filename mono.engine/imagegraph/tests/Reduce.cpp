// image.reduce against what each kind of map stands for: light, slopes and coverage.

#include <engine/imagegraph/Document.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <functional>

TEST_SUITE_ID("engine.imagegraph.reduce")
TEST_DEPENDS("engine.imagegraph.nodes")

using Catch::Approx;
using namespace engine::imagegraph;

namespace {
	using Rgba = std::array<uint8_t, 4>;

	Image Painted(uint32_t width, uint32_t height, const std::function<Rgba(uint32_t, uint32_t)> &paint) {
		Image image{width, height, {}, OutputSpace::Linear, OutputFormat::RGBA8};
		image.Pixels.reserve(size_t(width) * height * 4);
		for (uint32_t y = 0; y < height; ++y)
			for (uint32_t x = 0; x < width; ++x)
				for (const uint8_t value : paint(x, y))
					image.Pixels.push_back(std::byte{value});
		return image;
	}
	Image Reduced(const Image &image, const Reduce &node, const Image *normals = nullptr) {
		Document document;
		document.Nodes = {
			{"image", Source{"image", SourceInterpretation::Data}, {}, {}}, {"small", node, {"image"}, {}}
		};
		if (normals != nullptr) {
			document.Nodes.push_back({"normals", Source{"normals", SourceInterpretation::Data}, {}, {}});
			document.Nodes[1].Inputs.push_back("normals");
		}
		document.Outputs = {{"main", "small", OutputSpace::Linear}};
		Plan plan;
		Diagnostic diagnostic;
		const bool compiled = Compile(document, plan, diagnostic);
		INFO(diagnostic.Node << ": " << diagnostic.Message);
		REQUIRE(compiled);
		Image out;
		const bool ran = EvaluateTyped(
			document,
			plan,
			{},
			[&](const Source &source, Image &read, std::string &) {
				read = source.Path == "normals" ? *normals : image;
				return true;
			},
			out,
			diagnostic
		);
		INFO(diagnostic.Node << ": " << diagnostic.Message);
		REQUIRE(ran);
		return out;
	}
	int Value(const Image &image, size_t pixel, size_t channel) {
		return std::to_integer<int>(image.Pixels[pixel * 4 + channel]);
	}
	double Share(const Image &image, double threshold) {
		size_t covered = 0;
		for (size_t pixel = 0; pixel < image.Pixels.size() / 4; ++pixel)
			covered += Value(image, pixel, 3) >= threshold * 255 ? 1 : 0;
		return double(covered) / double(image.Pixels.size() / 4);
	}
	Rgba Tilted(double x, double y) {
		const double length = std::sqrt(x * x + y * y + 1);
		const auto byte = [&](double value) {
			return uint8_t(std::lround((value / length * 0.5 + 0.5) * 255));
		};
		return {byte(x), byte(y), byte(1), 255};
	}
}

TEST_CASE("colour averages as light and data as numbers", "[imagegraph][reduce]") {
	const Image checker = Painted(8, 4, [](uint32_t x, uint32_t y) -> Rgba {
		const uint8_t value = (x + y) % 2 == 0 ? 255 : 0;
		return {value, value, value, 255};
	});
	const Image light = Reduced(checker, {.Levels = 1, .Map = ReduceMap::Colour});
	CHECK(light.Width == 4);
	CHECK(light.Height == 2);
	// Half the light is 188 in sRGB; averaging the stored bytes would darken it to 128.
	CHECK(Value(light, 3, 1) == 188);
	CHECK(Value(Reduced(checker, {.Levels = 1, .Map = ReduceMap::Data}), 3, 1) == 128);
	// Three halvings of a side of four stop at one pixel.
	const Image last = Reduced(checker, {.Levels = 3, .Map = ReduceMap::Colour});
	CHECK(last.Width == 1);
	CHECK(last.Height == 1);
	CHECK(Value(last, 0, 0) == 188);

	// Green under transparent pixels stays out of the red ones beside it.
	const Image fringe = Painted(4, 4, [](uint32_t x, uint32_t) -> Rgba {
		return x % 2 == 0 ? Rgba{200, 0, 0, 255} : Rgba{0, 255, 0, 0};
	});
	const Image edge = Reduced(fringe, {.Levels = 1, .Map = ReduceMap::Colour});
	CHECK(Value(edge, 0, 0) == 200);
	CHECK(Value(edge, 0, 1) == 0);
	CHECK(Value(edge, 0, 3) == 128);
}

TEST_CASE("lost normal variance turns into roughness", "[imagegraph][reduce]") {
	for (const double slope : {0.1, 0.3, 0.6}) {
		CAPTURE(slope);
		// Every four by four block holds the four directions equally, so its mean is flat and
		// the slopes have variance slope squared over two on each axis.
		const Image bumps = Painted(16, 16, [&](uint32_t x, uint32_t y) {
			const double side = (y / 2) % 2 == 0 ? 1 : -1;
			return (x / 2) % 2 == 0 ? Tilted(slope * side, 0) : Tilted(0, slope * side);
		});
		const Image flat = Reduced(bumps, {.Levels = 2, .Map = ReduceMap::Normal});
		CHECK(std::abs(Value(flat, 5, 0) - 128) <= 1);
		CHECK(std::abs(Value(flat, 5, 1) - 128) <= 1);
		CHECK(Value(flat, 5, 2) >= 254);

		const double smooth = 0.2;
		const Image rough = Painted(16, 16, [&](uint32_t, uint32_t) -> Rgba {
			return {77, uint8_t(std::lround(smooth * 255)), 9, 255};
		});
		const Image raised =
			Reduced(rough, {.Levels = 2, .Map = ReduceMap::Roughness, .Channels = 2}, &bumps);
		// Squared alpha gains twice the slope variance of one axis.
		const double alpha = std::pow(Value(raised, 5, 1) / 255.0, 4);
		const double wanted = std::pow(smooth, 4) + slope * slope;
		if (slope < 0.5) {
			CHECK(alpha == Approx(wanted).epsilon(0.12));
		} else {
			// The fit is of first order. Steep bumps come out smoother than they are, never rougher.
			CHECK(alpha < wanted);
			CHECK(std::pow(alpha, 0.25) > 0.92 * std::pow(wanted, 0.25));
		}
		CHECK(Value(raised, 5, 0) == 77);
		CHECK(Value(raised, 5, 2) == 9);
		// Inside one direction nothing is lost.
		const Image still = Reduced(rough, {.Levels = 1, .Map = ReduceMap::Roughness, .Channels = 2}, &bumps);
		CHECK(std::abs(Value(still, 0, 1) - 51) <= 1);
	}
}

TEST_CASE("a cutout keeps its coverage at every level", "[imagegraph][reduce]") {
	// Thin leaves: about a quarter covered, in strokes two pixels wide.
	const Image leaves = Painted(256, 256, [](uint32_t x, uint32_t y) -> Rgba {
		return {40, 120, 30, uint8_t((x + y / 3) % 8 < 2 && (x / 32 + y / 32) % 4 != 0 ? 255 : 0)};
	});
	const double whole = Share(leaves, 0.5);
	REQUIRE(whole > 0.15);
	for (uint32_t levels = 1; levels <= 6; ++levels) {
		CAPTURE(levels);
		const Image kept = Reduced(leaves, {.Levels = levels, .Map = ReduceMap::Cutout});
		// One pixel of a tile is as near as whole pixels can come.
		const double tiles = std::max(1.0, kept.Width / 8.0) * std::max(1.0, kept.Height / 8.0);
		const double step = 1.0 / (double(kept.Width) * kept.Height / tiles);
		CHECK(std::abs(Share(kept, 0.5) - whole) <= step);
		CHECK(Value(kept, 0, 1) >= 119);
	}
	// A plain average loses the leaves altogether.
	CHECK(Share(Reduced(leaves, {.Levels = 3, .Map = ReduceMap::Colour}), 0.5) == 0);
	CHECK(Share(Reduced(leaves, {.Levels = 2, .Map = ReduceMap::Cutout, .Threshold = 0.9}), 0.9) > 0.1);
}

TEST_CASE("a reduction refuses what it cannot do", "[imagegraph][reduce]") {
	Document document;
	document.Nodes = {{"image", Solid{32, 32}, {}, {}}, {"small", Reduce{.Levels = 7}, {"image"}, {}}};
	document.Outputs = {{"main", "small"}};
	Plan plan;
	Diagnostic diagnostic;
	CHECK_FALSE(Compile(document, plan, diagnostic));
	CHECK(diagnostic.Node == "small");
	document.Nodes[1].Value = Reduce{.Levels = 1, .Map = ReduceMap::Roughness};
	document.Nodes[1].Inputs.push_back("normals");
	document.Nodes.push_back({"normals", Solid{16, 16}, {}, {}});
	Image out;
	REQUIRE(Compile(document, plan, diagnostic));
	CHECK_FALSE(EvaluateTyped(document, plan, {}, {}, out, diagnostic));
	CHECK(diagnostic.Node == "small");
}
