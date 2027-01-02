#include "NoiseImage.hpp"
#include "Schema.hpp"
#include "WaveNoise.hpp"

#include <engine/core/Float16.hpp>
#include <engine/core/math/Raster.hpp>
#include <engine/imagegraph/Content.hpp>
#include <engine/imagegraph/Document.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
#include <set>

TEST_SUITE_ID("engine.imagegraph.nodes")
TEST_DEPENDS("engine.imagegraph.evaluate")

using namespace engine::imagegraph;

namespace {
	using Rgba = std::array<uint8_t, 4>;
	Image Run(Document document, std::string_view output = {}, const MeshResolver &meshes = {}) {
		Plan plan;
		Diagnostic diagnostic;
		REQUIRE(Compile(document, plan, diagnostic));
		Image image;
		const bool ok = EvaluateWith(document, plan, output, {{}, meshes}, image, diagnostic);
		INFO(diagnostic.Node << ": " << diagnostic.Message);
		REQUIRE(ok);
		return image;
	}
	Rgba At(const Image &image, uint32_t x, uint32_t y) {
		const size_t offset = (size_t(y) * image.Width + x) * 4;
		return {
			std::to_integer<uint8_t>(image.Pixels[offset]),
			std::to_integer<uint8_t>(image.Pixels[offset + 1]),
			std::to_integer<uint8_t>(image.Pixels[offset + 2]),
			std::to_integer<uint8_t>(image.Pixels[offset + 3])
		};
	}
	Document One(Operation operation, std::vector<Node> upstream = {}, std::vector<std::string> inputs = {}) {
		Document document;
		document.Nodes = std::move(upstream);
		document.Nodes.push_back({"result", std::move(operation), std::move(inputs), {}});
		document.Outputs = {{"main", "result"}};
		return document;
	}
	Node SolidNode(std::string id, Rgba colour, uint32_t size = 4) {
		return {std::move(id), Solid{size, size, colour}, {}, {}};
	}
}

TEST_CASE("generators are deterministic per seed and stay within their range", "[imagegraph][nodes]") {
	const std::array<Operation, 6> generators{
		Phasor{32, 32, 4, 2, 0.8, 4, 0, 90, 2, WaveProfile::Sine, 7},
		Noise{32, 32, NoiseType::Gabor, 4, 1, 2, 0.5, 7, 30, 2, 1, 4},
		Noise{32, 32, NoiseType::Gradient, 6, 5, 2, 0.5, 7},
		Voronoi{32, 32, 5, 1, VoronoiFeature::F2MinusF1, 7},
		Wave{32, 32, WaveType::Rings, WaveProfile::Sine, 3, 0, 0, 0.4, 3, 3, 7},
		Noise{32, 32, NoiseType::Value, 4, 3, 2, 0.6, 7},
	};
	for (const auto &generator : generators) {
		const Image first = Run(One(generator));
		CHECK(Run(One(generator)).Pixels == first.Pixels);
		Operation reseeded = generator;
		REQUIRE(SetProperty(reseeded, "seed", 8.0));
		CHECK(Run(One(reseeded)).Pixels != first.Pixels);
		std::set<uint8_t> values;
		for (uint32_t y = 0; y < 32; ++y)
			for (uint32_t x = 0; x < 32; ++x) {
				const auto pixel = At(first, x, y);
				CHECK(pixel[0] == pixel[1]);
				CHECK(pixel[3] == 255);
				values.insert(pixel[0]);
			}
		CHECK(values.size() > 8);
	}
}

TEST_CASE("gabor noise streaks across its direction at a fixed spacing", "[imagegraph][nodes]") {
	// Lag, in fractions of the image, at which the pattern best repeats along a direction.
	const auto correlation = [](uint32_t size, double alongDegrees, double lag) {
		const Image image = Run(One(Noise{size, size, NoiseType::Gabor, 8, 1, 2, 0.5, 5, 30, 2, 1, 8}));
		const double radians = alongDegrees * 3.14159265358979 / 180;
		const auto dx = int(std::lround(std::cos(radians) * lag * size));
		const auto dy = int(std::lround(std::sin(radians) * lag * size));
		double sum = 0, square = 0;
		for (int y = int(size) / 4; y < int(size) * 3 / 4; ++y)
			for (int x = int(size) / 4; x < int(size) * 3 / 4; ++x) {
				const double a = At(image, x, y)[0] - 127.5, b = At(image, x + dx, y + dy)[0] - 127.5;
				sum += a * b;
				square += a * a;
			}
		return sum / square;
	};
	// Eight cells of two cycles: one period is 1/16 of the image at any size.
	for (const uint32_t size : {256u, 512u}) {
		CHECK(correlation(size, 30, 1.0 / 32) < -0.2);
		CHECK(correlation(size, 120, 1.0 / 32) > 0.4);
	}
	// The gabor-only properties leave other noise's encoding alone.
	Operation noise = Noise{};
	CHECK_FALSE(SetProperty(noise, "degrees", 10.0));
	REQUIRE(SetProperty(noise, "type", std::string("gabor")));
	CHECK(SetProperty(noise, "degrees", 10.0));
}

TEST_CASE("voronoi features order and gradients reach their endpoints", "[imagegraph][nodes]") {
	const auto feature = [](VoronoiFeature which) { return Run(One(Voronoi{16, 16, 4, 1, which, 3})); };
	const Image f1 = feature(VoronoiFeature::F1), f2 = feature(VoronoiFeature::F2),
				edge = feature(VoronoiFeature::Edge), cell = feature(VoronoiFeature::Cell);
	for (uint32_t y = 0; y < 16; ++y)
		for (uint32_t x = 0; x < 16; ++x) {
			CHECK(At(f1, x, y)[0] <= At(f2, x, y)[0]);
			CHECK(At(edge, x, y)[0] <= At(f2, x, y)[0]);
		}
	// A cell value is constant across its cell, so neighbours mostly agree.
	size_t same = 0;
	for (uint32_t x = 1; x < 16; ++x)
		same += At(cell, x, 0)[0] == At(cell, x - 1, 0)[0];
	CHECK(same > 8);

	const Image linear = Run(One(Gradient{8, 1, GradientType::Linear, 0, 0, 1, 0}));
	CHECK(At(linear, 0, 0)[0] < 20);
	CHECK(At(linear, 7, 0)[0] > 235);
	for (uint32_t x = 1; x < 8; ++x)
		CHECK(At(linear, x, 0)[0] > At(linear, x - 1, 0)[0]);
	const Image radial = Run(One(Gradient{9, 9, GradientType::Radial, 0.5, 0.5, 1, 0.5}));
	CHECK(At(radial, 4, 4)[0] == 0);
	CHECK(At(radial, 0, 4)[0] > 200);
}

namespace {
	// A canvas that keeps what is stored in it unrounded.
	struct Unrounded {
		uint32_t Width, Height;
		std::vector<double> Values;
	};
	void Store(Unrounded &image, size_t at, double value) {
		image.Values[at] = value;
	}
}

TEST_CASE("noise walked by rows is the noise of each pixel", "[imagegraph][nodes]") {
	for (const NoiseType type : {NoiseType::Value, NoiseType::Gradient})
		for (const bool seamless : {false, true})
			// A few wide cells, and cells smaller than a pixel, which skip rows of the lattice.
			for (const double scale : {3.3, 97.0}) {
				Noise noise{53, 38, type, scale, 4, 2.1, 0.6, 77};
				noise.Seamless = seamless;
				Unrounded image{noise.Width, noise.Height, std::vector<double>(size_t(53) * 38 * 4)};
				detail::NoiseImage(noise, image);
				size_t wrong = 0;
				for (uint32_t y = 0; y < noise.Height; ++y)
					for (uint32_t x = 0; x < noise.Width; ++x) {
						const double value =
							detail::NoiseAt(noise, (x + 0.5) / noise.Width, (y + 0.5) / noise.Height);
						wrong += image.Values[(size_t(y) * noise.Width + x) * 4] != value * 255.0;
					}
				CAPTURE(int(type), seamless, scale);
				CHECK(wrong == 0);
			}
}

TEST_CASE("a vector input drives generator positions", "[imagegraph][nodes]") {
	// Every pixel reads the same position, so the whole pattern is one value.
	const Image flat =
		Run(One(Voronoi{8, 8, 6, 1, VoronoiFeature::F1, 1}, {SolidNode("uv", {77, 140, 0, 255}, 2)}, {"uv"}));
	for (uint32_t y = 0; y < 8; ++y)
		for (uint32_t x = 0; x < 8; ++x)
			CHECK(At(flat, x, y) == At(flat, 0, 0));
}

TEST_CASE("ramp levels math invert and channels map stored values", "[imagegraph][nodes]") {
	const Node grey = SolidNode("grey", {128, 64, 255, 255});
	Ramp ramp;
	ramp.Factor = Channel::Red;
	ramp.Stops = {{0, {0, 0, 0, 255}}, {1, {255, 0, 100, 255}}};
	CHECK(At(Run(One(ramp, {grey}, {"grey"})), 0, 0) == Rgba{128, 0, 50, 255});
	ramp.Interpolation = RampInterpolation::Constant;
	CHECK(At(Run(One(ramp, {grey}, {"grey"})), 0, 0) == Rgba{0, 0, 0, 255});

	Levels levels;
	levels.InputMaximum = 0.5;
	levels.Channels = 1;
	CHECK(At(Run(One(levels, {grey}, {"grey"})), 0, 0) == Rgba{255, 64, 255, 255});
	levels.Clamp = false;
	levels.OutputMaximum = 0.25;
	CHECK(At(Run(One(levels, {grey}, {"grey"})), 0, 0) == Rgba{64, 64, 255, 255});

	Math math;
	math.Operation = MathOperation::Multiply;
	math.Value = {0.5, 0.5, 0.5, 1};
	CHECK(At(Run(One(math, {grey}, {"grey"})), 0, 0) == Rgba{64, 32, 128, 255});
	math.Operation = MathOperation::Divide;
	math.Value = {0, 1, 1, 1};
	CHECK(At(Run(One(math, {grey}, {"grey"})), 0, 0) == Rgba{0, 64, 255, 255});
	math.Operation = MathOperation::Add;
	math.Channels = 2;
	CHECK(
		At(Run(One(math, {grey, SolidNode("other", {10, 10, 10, 10})}, {"grey", "other"})), 0, 0) ==
		Rgba{128, 74, 255, 255}
	);

	CHECK(At(Run(One(Invert{}, {grey}, {"grey"})), 0, 0) == Rgba{127, 191, 0, 255});

	Channels merge;
	merge.Picks = {{{1, 0}, {0, 2}, {-1, 0}, {-2, 0}}};
	CHECK(
		At(Run(One(merge, {grey, SolidNode("red", {9, 0, 0, 0})}, {"grey", "red"})), 0, 0) ==
		Rgba{9, 255, 0, 255}
	);
	merge.Picks[0].Input = 2;
	Document unconnected = One(merge, {grey}, {"grey"});
	Plan plan;
	Diagnostic diagnostic;
	CHECK_FALSE(Compile(unconnected, plan, diagnostic));
}

TEST_CASE("blend modes composite with straight alpha and an optional mask", "[imagegraph][nodes]") {
	const Node back = SolidNode("back", {200, 100, 50, 255}),
			   front = SolidNode("front", {128, 128, 255, 255});
	const auto blend = [&](BlendMode mode, double opacity = 1) {
		return At(Run(One(Blend{opacity, mode}, {back, front}, {"back", "front"})), 0, 0);
	};
	CHECK(blend(BlendMode::Normal) == Rgba{128, 128, 255, 255});
	CHECK(blend(BlendMode::Multiply) == Rgba{100, 50, 50, 255});
	CHECK(blend(BlendMode::Screen) == Rgba{228, 178, 255, 255});
	CHECK(blend(BlendMode::Add) == Rgba{255, 228, 255, 255});
	CHECK(blend(BlendMode::Subtract) == Rgba{72, 0, 0, 255});
	CHECK(blend(BlendMode::Difference) == Rgba{72, 28, 205, 255});
	CHECK(blend(BlendMode::Multiply, 0.5) == Rgba{150, 75, 50, 255});
	const Rgba overlay = blend(BlendMode::Overlay), soft = blend(BlendMode::SoftLight);
	CHECK(overlay == Rgba{200, 100, 100, 255});
	CHECK(soft[2] > 50);

	// A black mask hides the foreground; a white one shows it.
	CHECK(
		At(Run(
			   One(Blend{1, BlendMode::Multiply},
				   {back, front, SolidNode("mask", {0, 0, 0, 255})},
				   {"back", "front", "mask"})
		   ),
		   0,
		   0) == Rgba{200, 100, 50, 255}
	);
	CHECK(
		At(Run(
			   One(Blend{1, BlendMode::Normal},
				   {back, front, SolidNode("mask", {255, 0, 0, 255})},
				   {"back", "front", "mask"})
		   ),
		   0,
		   0) == Rgba{128, 128, 255, 255}
	);
}

TEST_CASE("blur normal and warp filters", "[imagegraph][nodes]") {
	// A centred dot spreads symmetrically and keeps a constant image constant.
	Document dot =
		One(Blur{3},
			{SolidNode("black", {0, 0, 0, 255}, 9),
			 SolidNode("white", {255, 255, 255, 255}, 1),
			 {"placed", Crop{-4, -4, 9, 9}, {"white"}, {}},
			 {"over", Blend{}, {"black", "placed"}, {}}},
			{"over"});
	const Image blurred = Run(dot);
	CHECK(At(blurred, 4, 4)[0] < 255);
	CHECK(At(blurred, 3, 4)[0] > 0);
	CHECK(At(blurred, 3, 4) == At(blurred, 5, 4));
	CHECK(At(blurred, 4, 3) == At(blurred, 4, 5));
	CHECK(
		At(Run(One(Blur{5}, {SolidNode("flat", {40, 80, 120, 255})}, {"flat"})), 2, 2) ==
		Rgba{40, 80, 120, 255}
	);

	// A flat height is a straight-up normal; a horizontal ramp tilts it.
	CHECK(
		At(Run(One(NormalMap{}, {SolidNode("flat", {90, 0, 0, 255})}, {"flat"})), 1, 1) ==
		Rgba{128, 128, 255, 255}
	);
	const Image tilted = Run(
		One(NormalMap{8}, {{"ramp", Gradient{8, 8, GradientType::Linear, 0, 0, 1, 0}, {}, {}}}, {"ramp"})
	);
	CHECK(At(tilted, 4, 4)[0] < 128);
	CHECK(At(tilted, 4, 4)[1] == 128);

	// A neutral vector is identity; a full-scale one shifts by Strength pixels.
	const Node source{"ramp", Gradient{8, 8, GradientType::Linear, 0, 0, 1, 0}, {}, {}};
	const Image ramp = Run(One(Flip{}, {source}, {"ramp"}));
	CHECK(
		Run(One(Warp{2, Sampling::Nearest},
				{source, SolidNode("neutral", {128, 128, 0, 255}, 8)},
				{"ramp", "neutral"}))
			.Pixels == ramp.Pixels
	);
	const Image shifted = Run(One(
		Warp{2, Sampling::Nearest}, {source, SolidNode("right", {255, 128, 0, 255}, 8)}, {"ramp", "right"}
	));
	CHECK(At(shifted, 1, 0) == At(ramp, 3, 0));
}

TEST_CASE("mesh attributes rasterize into a UDIM tile with padding", "[imagegraph][nodes]") {
	// Two triangles covering u 1.25..1.75 of tile 1001+1; attribute x ramps with u.
	MeshAttributeData quad;
	quad.UVs = {{1.25f, 0.25f}, {1.75f, 0.25f}, {1.75f, 0.75f}, {1.25f, 0.75f}};
	quad.Values = {{0, 0.5f, 0, 0}, {1, 0.5f, 0, 0}, {1, 0.5f, 0, 0}, {0, 0.5f, 0, 0}};
	quad.Indices = {0, 1, 2, 0, 2, 3};
	MeshAttribute node;
	node.Width = node.Height = 8;
	node.Mesh = "editable-mesh://5";
	node.Components = "xy";
	node.TileU = 1;
	node.Padding = 0;
	const auto meshes = [&](const MeshAttribute &asked, MeshAttributeData &out, std::string &) {
		CHECK(asked.Mesh == "editable-mesh://5");
		out = quad;
		return true;
	};
	const Image tile = Run(One(node), {}, meshes);
	CHECK(At(tile, 0, 0)[3] == 0);
	CHECK(At(tile, 2, 2)[3] == 255);
	CHECK(At(tile, 2, 2)[1] == 128);
	CHECK(At(tile, 2, 2)[0] < At(tile, 5, 2)[0]);
	node.Padding = 2;
	const Image padded = Run(One(node), {}, meshes);
	CHECK(At(padded, 0, 2)[3] == 255);
	CHECK(At(padded, 0, 2)[0] == At(padded, 2, 2)[0]);
	node.TileU = 0;
	CHECK(At(Run(One(node), {}, meshes), 4, 4)[3] == 0);

	Document missing = One(node);
	Plan plan;
	Diagnostic diagnostic;
	REQUIRE(Compile(missing, plan, diagnostic));
	Image image;
	CHECK_FALSE(EvaluateWith(missing, plan, {}, {}, image, diagnostic));
	CHECK(diagnostic.Node == "result");
}

TEST_CASE(
	"mesh capsules give the raster's bytes in plain and channel modes and refuse what has no row",
	"[imagegraph][nodes]"
) {
	{
		// A unit quad in tile 1 lying in the xy plane, with a value ramp in channel 2.
		MeshAttributeData quad;
		quad.UVs = {{1, 0}, {1.999f, 0}, {1.999f, 1}, {1, 1}};
		quad.Positions = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
		quad.Values = {{0, 0, 0, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}, {0.5f, 0, 0, 0}};
		quad.Indices = {0, 1, 2, 0, 2, 3};
		MeshCapsules node;
		node.Width = node.Height = 32;
		node.Mesh = "editable-mesh://7";
		node.Tile = 1;
		node.ValueAttribute = 2;
		node.Capsules = {{0.1, 0.2, 0, 0.9, 0.7, 0, 0.15, 1, 1}, {0.5, 0.1, 0, 0.5, 0.9, 0, 0.1, 0.6, 0}};
		node.Kinds = {{-0.5, 0.2, 0.3}, {0.8, 0.6, -0.4}};
		node.Cell = 0.25;
		const auto meshes = [&](const MeshAttribute &asked, MeshAttributeData &out, std::string &) {
			CHECK(asked.Mesh == "editable-mesh://7");
			out = quad;
			if (asked.Attribute != 2) out.Values.clear();
			return true;
		};
		// The same inputs packed for the raster directly, over the fill the node starts from.
		const auto direct = [&](const MeshCapsules &capsules) {
			std::vector<std::byte> streams, values, rows, kinds;
			const auto put = [](std::vector<std::byte> &bytes, auto value) {
				const size_t at = bytes.size();
				bytes.resize(at + sizeof(value));
				std::memcpy(bytes.data() + at, &value, sizeof(value));
			};
			engine::core::math::raster::SurfaceStreams layout{0, 2, 24, 40, 72};
			for (const uint32_t index : quad.Indices)
				put(streams, index);
			for (uint32_t vertex = 0; vertex < 4; ++vertex)
				put(streams, vertex);
			for (const auto &uv : quad.UVs)
				put(streams, uv[0]), put(streams, uv[1]);
			for (const auto &position : quad.Positions)
				put(streams, position[0]), put(streams, position[1]), put(streams, position[2]);
			for (const auto &value : quad.Values)
				put(values, capsules.ValueAttribute < 0 ? 0.0f : value[0]);
			for (const auto &capsule : capsules.Capsules)
				for (const double number : capsule)
					put(rows, float(number));
			for (const auto &kind : capsules.Kinds)
				for (const double number : kind)
					put(kinds, number);
			std::vector<std::byte> pixels(32 * 32 * 4, std::byte{0});
			if (!capsules.Channels)
				for (size_t pixel = 0; pixel < 32 * 32; ++pixel)
					pixels[pixel * 4] = pixels[pixel * 4 + 2] = std::byte{128};
			REQUIRE(
				engine::core::math::raster::Capsules(
					pixels,
					32,
					32,
					1,
					streams,
					layout,
					values,
					rows,
					uint32_t(capsules.Capsules.size()),
					kinds,
					capsules.Cell,
					capsules.Channels
				)
			);
			return pixels;
		};
		const Image plain = Run(One(node), {}, meshes);
		CHECK(plain.Pixels == direct(node));
		CHECK(At(plain, 31, 31) != Rgba{128, 0, 128, 0});

		node.ValueAttribute = -1;
		node.Channels = true;
		const Image channels = Run(One(node), {}, meshes);
		CHECK(channels.Pixels == direct(node));
		CHECK(At(channels, 0, 0) == Rgba{0, 0, 0, 0});

		// The rows survive a project round trip and a binding's text spelling.
		std::string text;
		Diagnostic diagnostic;
		REQUIRE(Write(One(node), text, diagnostic));
		Document read;
		REQUIRE(Read(text, read, diagnostic));
		CHECK(std::get<MeshCapsules>(read.Nodes[0].Value).Capsules == node.Capsules);
		Operation operation = node;
		REQUIRE(SetProperty(operation, "kinds", InputValue(std::string("0 0.5 1; 1 1 0"))));
		CHECK(
			std::get<MeshCapsules>(operation).Kinds ==
			std::vector<std::array<double, 3>>{{0, 0.5, 1}, {1, 1, 0}}
		);
		CHECK_FALSE(SetProperty(operation, "kinds", InputValue(std::string("0 0.5"))));
	}
	{
		MeshCapsules node;
		node.Width = node.Height = 8;
		node.Capsules = {{0, 0, 0, 1, 0, 0, 0.5, 1, 2}};
		node.Kinds = {{1, 1, 1}};
		Document document = One(node);
		Plan plan;
		Diagnostic diagnostic;
		CHECK_FALSE(Compile(document, plan, diagnostic));
		CHECK(diagnostic.Message == "every capsule kind needs a row in kinds");

		node.Channels = true;
		node.Capsules[0][8] = 4;
		CHECK_FALSE(Compile(One(node), plan, diagnostic));
		CHECK(diagnostic.Message == "capsule kinds must be channels 0 to 3");

		// A value channel the mesh lacks refuses at evaluation with no image.
		node.Capsules[0][8] = 3;
		node.ValueAttribute = 1;
		document = One(node);
		REQUIRE(Compile(document, plan, diagnostic));
		const auto meshes = [](const MeshAttribute &, MeshAttributeData &out, std::string &) {
			out.UVs = {{0, 0}, {1, 0}, {0, 1}};
			out.Positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
			out.Indices = {0, 1, 2};
			return true;
		};
		Image image;
		CHECK_FALSE(EvaluateWith(document, plan, {}, {{}, meshes}, image, diagnostic));
		CHECK(diagnostic.Node == "result");
		CHECK(image.Pixels.empty());
	}
}

TEST_CASE("a rest-position voronoi bakes the same cells at 1K and 4K", "[imagegraph][nodes][slow]") {
	// Rest position across the tile drives the cells, so their size is physical, not per-pixel.
	MeshAttributeData tile;
	tile.UVs = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
	tile.Values = {{0, 0, 0, 0}, {1, 0, 0, 0}, {1, 1, 0, 0}, {0, 1, 0, 0}};
	tile.Indices = {0, 1, 2, 0, 2, 3};
	const auto meshes = [&](const MeshAttribute &, MeshAttributeData &out, std::string &) {
		out = tile;
		return true;
	};
	const auto bake = [&](uint32_t size) {
		MeshAttribute rest;
		rest.Width = rest.Height = size;
		rest.Components = "xy";
		rest.Padding = 0;
		Document document =
			One(Voronoi{size, size, 8, 1, VoronoiFeature::F1, 11}, {{"rest", rest, {}, {}}}, {"rest"});
		document.Storage = Precision::Wide;
		return Run(document, {}, meshes);
	};
	const Image low = bake(1024), high = bake(4096);
	double total = 0;
	for (uint32_t y = 0; y < 1024; ++y)
		for (uint32_t x = 0; x < 1024; ++x) {
			double sum = 0;
			for (uint32_t dy = 0; dy < 4; ++dy)
				for (uint32_t dx = 0; dx < 4; ++dx)
					sum += At(high, x * 4 + dx, y * 4 + dy)[0];
			total += std::abs(sum / 16 - At(low, x, y)[0]);
		}
	CHECK(total / (1024.0 * 1024.0) < 1.5);
}

TEST_CASE("lookup places a small map across a region by a baked coordinate field", "[imagegraph][nodes]") {
	// An abdomen patch covering uv 0.25..0.75 of a 256 tile, whose regionUV runs 0..1 across it.
	MeshAttributeData patch;
	patch.UVs = {{0.25f, 0.25f}, {0.75f, 0.25f}, {0.75f, 0.75f}, {0.25f, 0.75f}};
	patch.Values = {{0, 0, 0, 0}, {1, 0, 0, 0}, {1, 1, 0, 0}, {0, 1, 0, 0}};
	patch.Indices = {0, 1, 2, 0, 2, 3};
	MeshAttribute region;
	region.Width = region.Height = 256;
	region.Components = "xy";
	region.Padding = 0;
	const auto meshes = [&](const MeshAttribute &, MeshAttributeData &out, std::string &) {
		out = patch;
		return true;
	};
	// The 64 x 64 crease map ramps left to right.
	Document document =
		One(Lookup{},
			{{"crease", Gradient{64, 64, GradientType::Linear, 0, 0, 1, 0}, {}, {}},
			 {"region", region, {}, {}}},
			{"crease", "region"});
	document.Storage = Precision::Wide;
	const Image placed = Run(document, {}, meshes);
	REQUIRE(placed.Width == 256);
	CHECK(At(placed, 10, 10)[3] == 0);
	CHECK(At(placed, 128, 128)[3] == 255);
	CHECK(std::abs(int(At(placed, 128, 128)[0]) - 128) <= 3);
	CHECK(At(placed, 70, 128)[0] < 16);
	CHECK(At(placed, 185, 128)[0] > 239);

	// Repeat tiles the map twice across the patch; transparent drops what falls outside.
	Lookup tiled;
	tiled.ScaleX = 2;
	tiled.Wrap = LookupWrap::Repeat;
	document.Nodes.back().Value = tiled;
	const Image repeated = Run(document, {}, meshes);
	CHECK(At(repeated, 126, 128)[0] > 200);
	CHECK(At(repeated, 130, 128)[0] < 40);
	tiled.Wrap = LookupWrap::Transparent;
	document.Nodes.back().Value = tiled;
	CHECK(At(Run(document, {}, meshes), 160, 128)[3] == 0);
}

TEST_CASE("wide precision keeps falloffs that eight-bit intermediates band", "[imagegraph][nodes]") {
	// A shallow ramp squeezed into 1/16 of the range and stretched back.
	Document document =
		One(Levels{0, 1, 0, 16, 1, true, 7},
			{{"ramp", Gradient{256, 1, GradientType::Linear, 0, 0, 1, 0}, {}, {}},
			 {"squeeze", Levels{0, 1, 0, 1.0 / 16, 1, true, 7}, {"ramp"}, {}}},
			{"squeeze"});
	document.Outputs[0].Format = OutputFormat::R16F;
	const auto distinct = [](const Image &image) {
		std::set<uint16_t> values;
		for (size_t pixel = 0; pixel < 256; ++pixel)
			values.insert(
				uint16_t(std::to_integer<uint8_t>(image.Pixels[pixel * 2])) |
				uint16_t(std::to_integer<uint8_t>(image.Pixels[pixel * 2 + 1])) << 8
			);
		return values.size();
	};
	const Image narrow = Run(document);
	CHECK(narrow.Format == OutputFormat::R16F);
	CHECK(narrow.Pixels.size() == 256 * 2);
	document.Storage = Precision::Wide;
	const Image wide = Run(document);
	CHECK(distinct(narrow) <= 17);
	CHECK(distinct(wide) > 128);
	document.Outputs[0].Format = OutputFormat::RGBA16F;
	const Image full = Run(document);
	CHECK(full.Pixels.size() == 256 * 8);
	CHECK(
		engine::core::DecodeFloat16(
			uint16_t(std::to_integer<uint8_t>(full.Pixels[255 * 8 + 6])) |
			uint16_t(std::to_integer<uint8_t>(full.Pixels[255 * 8 + 7])) << 8
		) == 1.0f
	);
}

TEST_CASE("new kinds round trip through version 3 json and property access", "[imagegraph][nodes]") {
	Ramp ramp;
	ramp.Stops = {{0, {1, 2, 3, 4}}, {0.5, {5, 6, 7, 8}}};
	Channels channels;
	channels.Picks = {{{0, 3}, {-1, 0}, {-2, 0}, {0, 0}}};
	MeshAttribute mesh;
	mesh.Mesh = "editable-mesh://9";
	mesh.Components = "zw";
	Document document{
		.Nodes =
			{{"noise", Noise{}, {}, {1, 2}},
			 {"cells", Voronoi{}, {"noise"}, {}},
			 {"gradient", Gradient{}, {}, {}},
			 {"wave", Wave{}, {}, {}},
			 {"ramp", ramp, {"cells"}, {}},
			 {"levels", Levels{}, {"ramp"}, {}},
			 {"math", Math{MathOperation::Power, {2, 2, 2, 1}, 7}, {"levels", "wave"}, {}},
			 {"channels", channels, {"math"}, {}},
			 {"invert", Invert{5}, {"channels"}, {}},
			 {"blur", Blur{1.5}, {"invert"}, {}},
			 {"normal", NormalMap{2, Channel::Green, true}, {"blur"}, {}},
			 {"warp", Warp{}, {"normal", "gradient"}, {}},
			 {"mesh", mesh, {}, {}},
			 {"blend", Blend{0.5, BlendMode::SoftLight}, {"warp", "gradient", "mesh"}, {}}},
		.Outputs = {{"image", "blend", OutputSpace::Linear, OutputFormat::RGBA16F}},
		.Storage = Precision::Wide
	};
	std::string encoded;
	Diagnostic diagnostic;
	REQUIRE(Write(document, encoded, diagnostic));
	CHECK(encoded.find("\"version\": 3") != std::string::npos);
	CHECK(encoded.find("\"precision\": \"wide\"") != std::string::npos);
	Document read;
	REQUIRE(Read(encoded, read, diagnostic));
	std::string again;
	REQUIRE(Write(read, again, diagnostic));
	CHECK(again == encoded);
	CHECK(std::get<Ramp>(read.Nodes[4].Value).Stops == ramp.Stops);
	CHECK(std::get<Channels>(read.Nodes[7].Value).Picks == channels.Picks);
	CHECK(std::get<Blend>(read.Nodes[13].Value).Mode == BlendMode::SoftLight);

	// Unknown and missing properties are refused like every other kind.
	std::string extra = encoded;
	extra.replace(extra.find("\"radius\""), 8, "\"radiusx\"");
	CHECK_FALSE(Read(extra, read, diagnostic));

	// A plain normal blend without precision keeps the version 1 encoding.
	Document plain{
		.Nodes = {{"a", Solid{}, {}, {}}, {"b", Blend{}, {"a", "a"}, {}}}, .Outputs = {{"o", "b"}}
	};
	REQUIRE(Write(plain, encoded, diagnostic));
	CHECK(encoded.find("\"version\": 1") != std::string::npos);
	CHECK(encoded.find("mode") == std::string::npos);

	InputValue value;
	Operation operation = ramp;
	REQUIRE(GetProperty(operation, "stops", value));
	CHECK(std::get<std::string>(value) == "0:01020304 0.5:05060708");
	REQUIRE(SetProperty(operation, "stops", std::string("0:000000ff 1:ffffffff")));
	CHECK(std::get<Ramp>(operation).Stops.size() == 2);
	CHECK_FALSE(SetProperty(operation, "stops", std::string("nonsense")));
	CHECK_FALSE(SetProperty(operation, "factor", 1.0));
	CHECK(PropertyType(operation, "factor") == 3);
	CHECK(PropertyType(Operation{Source{}}, "interpretation") == -1);
	for (const auto kind : NODE_KIND_IDS) {
		Operation fresh;
		REQUIRE(DefaultOperation(kind, fresh));
		CHECK(Kind(fresh) == kind);
		for (const auto &spec : DescribeKind(kind)) {
			InputValue current;
			REQUIRE(GetProperty(fresh, spec.Key, current));
			CHECK(SetProperty(fresh, spec.Key, current));
		}
	}
}

TEST_CASE("runtime documents admit local references that signed content refuses", "[imagegraph][nodes]") {
	Document document{
		.Nodes =
			{{"image", Source{"editable-image://3", SourceInterpretation::Data}, {}, {}},
			 {"uv", MeshAttribute{64, 64, "editable-mesh://4", 1, "xy"}, {}, {}},
			 {"cells", Voronoi{64, 64}, {"uv"}, {}},
			 {"tinted", Blend{1, BlendMode::Multiply}, {"image", "cells"}, {}}},
		.Outputs = {{"albedo", "tinted"}},
		.Parameters = {},
		.Bindings = {}
	};
	std::string encoded;
	Diagnostic diagnostic;
	REQUIRE(Write(document, encoded, diagnostic));
	Document admitted;
	REQUIRE(AdmitRuntimeDocument(encoded, admitted, diagnostic));
	CHECK(admitted.Nodes.size() == 4);
	Content content;
	CHECK_FALSE(content.Admit("graph.aimagegraph", "root", encoded, diagnostic));

	document.Nodes[1].Value = MeshAttribute{64, 64, "mesh.obj"};
	REQUIRE(Write(document, encoded, diagnostic));
	CHECK_FALSE(AdmitRuntimeDocument(encoded, admitted, diagnostic));
	CHECK(diagnostic.Node == "uv");
	CHECK_FALSE(AdmitRuntimeDocument("{\"version\": 2}", admitted, diagnostic));
}

namespace {
	// The mean red step between columns `a` and `b` over every row.
	double ColumnStep(const Image &image, uint32_t a, uint32_t b) {
		double total = 0;
		for (uint32_t y = 0; y < image.Height; ++y)
			total += std::abs(int(At(image, a, y)[0]) - int(At(image, b, y)[0]));
		return total / image.Height;
	}

	// The mean red step between rows `a` and `b` over every column.
	double RowStep(const Image &image, uint32_t a, uint32_t b) {
		double total = 0;
		for (uint32_t x = 0; x < image.Width; ++x)
			total += std::abs(int(At(image, x, a)[0]) - int(At(image, x, b)[0]));
		return total / image.Width;
	}

	// Whether `image` steps across its wrap (last column to first, last row to
	// first) about as much as between two neighbours inside it.
	bool Tiles(const Image &image) {
		const uint32_t w = image.Width, h = image.Height;
		const double inside = (ColumnStep(image, w / 2, w / 2 + 1) + RowStep(image, h / 2, h / 2 + 1)) / 2;
		return ColumnStep(image, w - 1, 0) < inside * 2 + 1 && RowStep(image, h - 1, 0) < inside * 2 + 1;
	}
}

TEST_CASE("phasor ridges keep one height and width whichever way they turn", "[imagegraph][nodes]") {
	// Ridges over X alone: 4 cells of 4 each cross the middle row 16 times, or once more or less at a fork.
	const auto crossings = [](const Image &image, uint32_t y) {
		size_t count = 0;
		for (uint32_t x = 1; x < image.Width; ++x)
			count += At(image, x - 1, y)[0] < 128 && At(image, x, y)[0] >= 128;
		return count;
	};
	Phasor ploughed{256, 256, 4, 4, 0.8, 8, 0, 0};
	const Image straight = Run(One(ploughed));
	size_t least = 256, most = 0;
	for (uint32_t y = 8; y < 256; y += 16) {
		least = std::min(least, crossings(straight, y));
		most = std::max(most, crossings(straight, y));
	}
	CHECK(least >= 13);
	CHECK(most <= 19);
	// Every ridge is white at its top and every furrow black, where gabor noise of the same waves
	// has fainter places. A maze holds as much of each as a field does.
	ploughed.Turn = 180;
	for (const Image &image : {straight, Run(One(ploughed))}) {
		size_t low = 0, high = 0;
		for (uint32_t y = 0; y < 256; ++y)
			for (uint32_t x = 0; x < 256; ++x) {
				low += At(image, x, y)[0] < 13;
				high += At(image, x, y)[0] > 242;
			}
		// A sine is within a twentieth of either end for 14 % of its way.
		CHECK((low > 7000 && low < 11500));
		CHECK((high > 7000 && high < 11500));
	}
	// The flat field has none along Y and the maze has them both ways.
	const Image maze = Run(One(ploughed));
	size_t down = 0, flat = 0;
	for (uint32_t x = 8; x < 256; x += 16)
		for (uint32_t y = 1; y < 256; ++y) {
			flat += (At(straight, x, y - 1)[0] < 128) != (At(straight, x, y)[0] < 128);
			down += (At(maze, x, y - 1)[0] < 128) != (At(maze, x, y)[0] < 128);
		}
	CHECK(down > flat * 2);
}

TEST_CASE("a wave field gives a place the same noise whatever it was asked before", "[imagegraph][nodes]") {
	// Fields of few cells keep them all. In the largest every pixel is cells away from the last, and
	// cells take each other's slots.
	for (const double scale : {0.4, 7.3, 90.0, 5000.0})
		for (const bool seamless : {false, true}) {
			CAPTURE(scale, seamless);
			Phasor ridges{32, 32, scale, 3, 0.8, 5, 20, 170, scale / 2, WaveProfile::Triangle, 9};
			Noise gabor{32, 32, NoiseType::Gabor, scale, 2, 2, 0.5, 9, 30, 2, 1, 5};
			ridges.Seamless = gabor.Seamless = seamless;
			detail::PhasorField keptRidges(ridges);
			detail::GaborField keptGabor(gabor);
			size_t wrong = 0;
			// Rows, then columns, so that a cell is come back to after others had its slot.
			for (const bool turned : {false, true})
				for (uint32_t y = 0; y < 33; ++y)
					for (uint32_t x = 0; x < 33; ++x) {
						const double u = (turned ? y : x) / 32.0, v = (turned ? x : y) / 32.0;
						wrong += keptRidges.At(u, v) != detail::PhasorField(ridges).At(u, v);
						wrong += keptGabor.At(u, v) != detail::GaborField(gabor).At(u, v);
					}
			CHECK(wrong == 0);
		}
}

TEST_CASE("polar gives the share of a turn and the distance", "[imagegraph][nodes]") {
	const Image round = Run(One(Polar{65, 65, 0.5, 0.5, 0, 0.5}));
	CHECK(At(round, 32, 32)[1] == 0);
	CHECK((At(round, 64, 32)[0] == 0 && At(round, 64, 32)[1] == 251));
	CHECK(At(round, 32, 64)[0] == 64);
	CHECK(At(round, 0, 32)[0] == 128);
	CHECK(At(round, 32, 0)[0] == 191);
	// A corner is further than the radius.
	CHECK((At(round, 0, 0)[1] == 255 && At(round, 0, 0)[2] == 0 && At(round, 0, 0)[3] == 255));
	const Image turned = Run(One(Polar{65, 65, 0.5, 0.5, 90, 0.5}));
	CHECK(At(turned, 32, 64)[0] == 0);
	// Cells laid on it close where the turn ends: the ray to the left has no seam.
	Voronoi cells{64, 64, 6, 1, VoronoiFeature::F1, 3};
	cells.Seamless = true;
	const Image fan = Run(One(cells, {{"round", Polar{64, 64, 0.5, 0.5, 180, 0.7}, {}, {}}}, {"round"}));
	for (uint32_t x = 4; x < 24; ++x)
		CHECK(std::abs(int(At(fan, x, 31)[0]) - int(At(fan, x, 32)[0])) < 40);
	Plan plan;
	Diagnostic diagnostic;
	CHECK_FALSE(Compile(One(Polar{8, 8, 0.5, 0.5, 0, 0}), plan, diagnostic));
}

TEST_CASE("seamless generators and filters tile across the image's edges", "[imagegraph][nodes]") {
	Noise noise{64, 64, NoiseType::Gradient, 3.3, 4, 2.1, 0.5, 7};
	CHECK_FALSE(Tiles(Run(One(noise))));
	noise.Seamless = true;
	CHECK(Tiles(Run(One(noise))));
	Noise gabor{64, 64, NoiseType::Gabor, 3, 2, 2, 0.5, 4, 30, 2, 1, 4};
	gabor.Seamless = true;
	CHECK(Tiles(Run(One(gabor))));

	// The ridges along two facing edges of the unit square, read through a vector, are the same.
	Phasor ridges{64, 64, 3.4, 2, 0.8, 6, 20, 90, 1.7};
	for (const bool seamless : {false, true}) {
		ridges.Seamless = seamless;
		for (const bool across : {false, true}) {
			std::array<Image, 2> edges;
			for (const int8_t side : {0, 1}) {
				const ChannelPick along{0, 0}, edge{int8_t(-1 - side), 0}, none{-1, 0};
				const Channels place{{across ? edge : along, across ? along : edge, none, none}};
				edges[side] = Run(One(
					ridges, {{"ramp", Gradient{64, 64}, {}, {}}, {"place", place, {"ramp"}, {}}}, {"place"}
				));
			}
			int worst = 0;
			for (uint32_t x = 0; x < 64; ++x)
				worst = std::max(worst, std::abs(int(At(edges[0], x, 9)[0]) - int(At(edges[1], x, 9)[0])));
			CHECK((worst <= 1) == seamless);
		}
	}

	Voronoi cells{64, 64, 5.4, 1, VoronoiFeature::F1, 3};
	CHECK_FALSE(Tiles(Run(One(cells))));
	cells.Seamless = true;
	CHECK(Tiles(Run(One(cells))));
	cells.Feature = VoronoiFeature::Edge;
	CHECK(Tiles(Run(One(cells))));

	// A tiling image stays tiling through a seamless blur, and stops tiling
	// through a clamped one.
	const Node source{"noise", noise, {}, {}};
	for (const bool seamless : {false, true}) {
		Blur blur{6};
		blur.Seamless = seamless;
		CHECK(Tiles(Run(One(blur, {source}, {"noise"}))) == seamless);
	}
	const Image height = Run(One(noise));

	// A seamless normal map's first column slopes from the last column's
	// height to the second's; a clamped one from its own.
	for (const bool seamless : {false, true}) {
		NormalMap normal{4};
		normal.Seamless = seamless;
		const Image normals = Run(One(normal, {source}, {"noise"}));
		for (const uint32_t y : {5u, 30u}) {
			const double left = At(height, seamless ? 63 : 0, y)[0] / 255.0,
						 right = At(height, 1, y)[0] / 255.0;
			const double dx = (right - left) * 0.5 * 4;
			const double up = At(height, 0, y + 1)[0] / 255.0, down = At(height, 0, y - 1)[0] / 255.0;
			const double dy = (up - down) * 0.5 * 4;
			const double red = (-dx / std::sqrt(dx * dx + dy * dy + 1) * 0.5 + 0.5) * 255.0;
			CHECK(std::abs(At(normals, 0, y)[0] - red) <= 1.0);
		}
	}

	// A full-scale shift right by 3 reads 3 pixels on: past the last column,
	// from the first ones when seamless and from the edge when not.
	for (const bool seamless : {false, true}) {
		Warp warp{3, Sampling::Nearest};
		warp.Seamless = seamless;
		const Image shifted =
			Run(One(warp, {source, SolidNode("right", {255, 128, 0, 255}, 64)}, {"noise", "right"}));
		CHECK(At(shifted, 62, 9) == At(height, seamless ? 1 : 63, 9));
		CHECK(At(shifted, 10, 9) == At(height, 13, 9));
	}
}

TEST_CASE("scattered copies cover what they say and the highest wins", "[imagegraph][nodes]") {
	// One upright copy of 32 pixels: every pixel of it is the stamp's, and it goes on at the far side.
	Scatter one{.Width = 64, .Height = 64, .Cells = 2, .Copies = 1, .SizeRandom = 0, .DegreesRandom = 0};
	one.Depth = 0;
	one.Seed = 5;
	const auto covered = [](const Image &image) {
		size_t count = 0;
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x)
				count += At(image, x, y)[3] == 255;
		return count;
	};
	const Node stamp = SolidNode("stamp", {200, 90, 7, 255});
	const Image laid = Run(One(one, {stamp}, {"stamp"}));
	std::set<uint8_t> numbers;
	std::array<size_t, 2> edges{};
	for (uint32_t y = 0; y < 64; ++y)
		for (uint32_t x = 0; x < 64; ++x) {
			const Rgba pixel = At(laid, x, y);
			if (pixel[3] == 0) {
				CHECK(pixel == Rgba{});
				continue;
			}
			CHECK((pixel[0] == 200 && pixel[1] == 90 && pixel[3] == 255));
			numbers.insert(pixel[2]);
			edges[0] += x == 0 && At(laid, 63, y)[2] == pixel[2];
			edges[1] += y == 0 && At(laid, x, 63)[2] == pixel[2];
		}
	// Four copies, each with a number of its own, and some of them lie across an edge.
	CHECK(numbers.size() == 4);
	CHECK((edges[0] > 0 && edges[1] > 0));
	CHECK(covered(laid) > 1024);
	CHECK(covered(laid) <= 4 * 33 * 33);

	// A black density lets none lie, a white one all of them, and a grey one some.
	one.Cells = 8;
	one.SizeX = one.SizeY = 0.5;
	const size_t all = covered(Run(One(one, {stamp}, {"stamp"})));
	const auto with = [&](uint8_t chance) {
		return covered(Run(One(one, {stamp, SolidNode("chance", {chance, 0, 0, 255})}, {"stamp", "chance"})));
	};
	CHECK(with(0) == 0);
	CHECK(with(255) == all);
	CHECK((with(128) > all / 4 && with(128) < all * 3 / 4));

	// Copies cut out by the stamp's alpha, turned and piled: the pile tiles and is never lower than
	// one copy of it alone, because a copy's draws do not depend on how many follow it.
	Scatter many{.Width = 64, .Height = 64, .Cells = 4, .Copies = 1, .SizeX = 1.6, .SizeY = 0.8};
	many.Lean = 0.2;
	many.Seed = 9;
	const Node ball{"ball", Gradient{16, 16, GradientType::Radial, 0.5, 0.5, 1, 0.5}, {}, {}};
	const Node shape{"shape", Channels{{{{0, 0}, {0, 0}, {-1, 0}, {0, 0}}}}, {"ball"}, {}};
	const Image single = Run(One(many, {ball, shape}, {"shape"}));
	many.Copies = 6;
	const Image piled = Run(One(many, {ball, shape}, {"shape"}));
	CHECK(Tiles(piled));
	CHECK(covered(piled) > covered(single));
	bool higher = true;
	for (uint32_t y = 0; y < 64; ++y)
		for (uint32_t x = 0; x < 64; ++x)
			higher &= At(piled, x, y)[0] >= At(single, x, y)[0];
	CHECK(higher);
	many.Seed = 10;
	CHECK(Run(One(many, {ball, shape}, {"shape"})).Pixels != piled.Pixels);

	// What could cost without end is refused.
	Plan plan;
	Diagnostic diagnostic;
	many.Copies = Limits::MaximumScatterCopies + 1;
	CHECK_FALSE(Compile(One(many, {ball}, {"ball"}), plan, diagnostic));
	many.Copies = 1;
	many.SizeX = Limits::MaximumScatterSize * 1.01;
	CHECK_FALSE(Compile(One(many, {ball}, {"ball"}), plan, diagnostic));
}

TEST_CASE("several outputs of one run are what each gives alone", "[imagegraph][nodes]") {
	size_t reads = 0;
	const TypedSourceResolver sources = [&](const Source &, Image &image, std::string &) {
		++reads;
		image = Run(One(Noise{32, 32, NoiseType::Gradient, 5, 3}));
		return true;
	};
	Document document;
	document.Storage = Precision::Wide;
	document.Nodes = {
		{"height", Source{"height.png", SourceInterpretation::Data}, {}, {}},
		{"soft", Blur{3}, {"height"}, {}},
		{"normal", NormalMap{4}, {"soft"}, {}},
		{"paint",
		 Ramp{Channel::Red, RampInterpolation::Linear, {{0, {9, 8, 7, 255}}, {1, {200, 150, 90, 255}}}},
		 {"soft"},
		 {}},
		{"unread", Source{"absent.png", SourceInterpretation::Data}, {}, {}}
	};
	document.Outputs = {
		{"colour", "paint", OutputSpace::SRGB},
		{"normal", "normal", OutputSpace::Linear},
		{"height", "soft", OutputSpace::Linear, OutputFormat::RGBA16F},
		{"unread", "unread", OutputSpace::Linear}
	};
	Plan plan;
	Diagnostic diagnostic;
	REQUIRE(Compile(document, plan, diagnostic));
	// One is asked for twice, and in another order than the document's.
	const std::array<std::string_view, 4> wanted{"height", "colour", "normal", "colour"};
	std::vector<Image> images;
	const bool ran = EvaluateOutputs(document, plan, wanted, {sources, {}}, images, diagnostic);
	INFO(diagnostic.Node << ": " << diagnostic.Message);
	REQUIRE(ran);
	CHECK(reads == 1);
	REQUIRE(images.size() == wanted.size());
	for (size_t index = 0; index < wanted.size(); ++index) {
		Image alone;
		REQUIRE(EvaluateWith(document, plan, wanted[index], {sources, {}}, alone, diagnostic));
		CHECK(images[index].Pixels == alone.Pixels);
		CHECK(images[index].Format == alone.Format);
		CHECK(images[index].Space == alone.Space);
	}
	// A refusal leaves what was there.
	const std::array<std::string_view, 2> wrong{"colour", "nothing"};
	CHECK_FALSE(EvaluateOutputs(document, plan, wrong, {sources, {}}, images, diagnostic));
	CHECK_FALSE(EvaluateOutputs(document, plan, {}, {sources, {}}, images, diagnostic));
	CHECK(images.size() == wanted.size());
}

TEST_CASE("seamless is written only when set and read back", "[imagegraph][nodes]") {
	Noise noise;
	noise.Seamless = true;
	Document document{
		.Nodes = {{"noise", noise, {}, {}}, {"blur", Blur{}, {"noise"}, {}}}, .Outputs = {{"o", "blur"}}
	};
	std::string encoded;
	Diagnostic diagnostic;
	REQUIRE(Write(document, encoded, diagnostic));
	// Once, for the noise; the blur leaves it out.
	CHECK(encoded.find("\"seamless\": true") != std::string::npos);
	CHECK(encoded.find("seamless") == encoded.rfind("seamless"));
	Document read;
	REQUIRE(Read(encoded, read, diagnostic));
	CHECK(std::get<Noise>(read.Nodes[0].Value).Seamless);
	CHECK_FALSE(std::get<Blur>(read.Nodes[1].Value).Seamless);
	InputValue value;
	Operation operation = Voronoi{};
	REQUIRE(SetProperty(operation, "seamless", true));
	REQUIRE(GetProperty(operation, "seamless", value));
	CHECK(std::get<bool>(value));
}
