#include <engine/imagegraph/Channels.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstring>

TEST_SUITE_ID("engine.imagegraph.channels")
TEST_DEPENDS("engine.imagegraph.nodes")

using namespace engine::imagegraph;
using engine::core::ChannelLayout;

namespace {
	constexpr int8_t ZERO = ChannelLayout::ZERO, ONE = ChannelLayout::ONE;
	constexpr uint32_t SIZE = 6;

	// Deterministic choices for one random document.
	struct Choices {
		uint64_t State;
		uint32_t Below(uint32_t count) {
			State = State * 6364136223846793005ull + 1442695040888963407ull;
			return static_cast<uint32_t>((State >> 33) % count);
		}
		// Zero and one are as likely as everything between, because they are the special cases.
		uint8_t Byte() {
			const uint32_t kind = Below(4);
			return kind == 0 ? 0 : kind == 1 ? 255 : static_cast<uint8_t>(64 * (1 + Below(3)));
		}
		double Unit() {
			return Byte() / 255.0;
		}
		std::array<uint8_t, 4> Colour() {
			if (Below(2) == 0) {
				const uint8_t value = Byte();
				return {value, value, value, uint8_t(Below(2) == 0 ? 255 : Byte())};
			}
			return {Byte(), Byte(), Byte(), Byte()};
		}
		ChannelSet Set() {
			return static_cast<ChannelSet>(Below(2) == 0 ? 7 : 1 + Below(15));
		}
		ChannelLayout Layout() {
			const std::array layouts{
				ChannelLayout{},
				ChannelLayout::Grey(),
				ChannelLayout::Red(),
				ChannelLayout{{0, 0, 0, 1}},
				ChannelLayout{{0, 0, 0, 0}},
				ChannelLayout{{ONE, ONE, ONE, 0}},
				ChannelLayout{{0, 1, ZERO, ONE}}
			};
			return layouts[Below(uint32_t(layouts.size()))];
		}
	};

	// How many inputs each kind takes, by the order Next makes them in.
	Operation Next(Choices &choose, uint32_t kind, size_t &inputs) {
		inputs = 1;
		switch (kind) {
		case 0:
			inputs = 0;
			return Solid{SIZE, SIZE, choose.Colour()};
		case 1:
			inputs = 0;
			return Noise{SIZE, SIZE, NoiseType::Value, 3};
		case 2:
			inputs = choose.Below(2);
			return Voronoi{SIZE, SIZE, 3};
		case 3:
			inputs = 0;
			return Gradient{SIZE, SIZE};
		case 4:
			inputs = 0;
			return Wave{SIZE, SIZE};
		case 5: {
			Ramp ramp;
			ramp.Factor = static_cast<Channel>(choose.Below(5));
			ramp.Interpolation = static_cast<RampInterpolation>(choose.Below(3));
			ramp.Stops = {{0, choose.Colour()}, {1, choose.Colour()}};
			return ramp;
		}
		case 6:
			return Flip{choose.Below(2) == 0, choose.Below(2) == 0};
		case 7:
			return Resize{SIZE, SIZE, static_cast<Sampling>(choose.Below(2))};
		case 8:
			return Crop{int32_t(choose.Below(5)) - 2, int32_t(choose.Below(5)) - 2, SIZE, SIZE};
		case 9: {
			Transform transform{.Width = SIZE, .Height = SIZE};
			transform.TranslateX = choose.Below(3);
			transform.Degrees = 30.0 * choose.Below(4);
			transform.Filter = static_cast<Sampling>(choose.Below(2));
			return transform;
		}
		case 10:
			inputs = 2 + choose.Below(2);
			return Blend{choose.Unit(), static_cast<BlendMode>(choose.Below(8))};
		case 11: {
			inputs = 1 + choose.Below(2);
			Math math{.Operation = static_cast<MathOperation>(choose.Below(7)), .Channels = choose.Set()};
			const double all = choose.Unit();
			for (double &value : math.Value)
				value = choose.Below(3) == 0 ? choose.Unit() : all;
			return math;
		}
		case 12: {
			Levels levels{.Clamp = choose.Below(2) == 0, .Channels = choose.Set()};
			levels.OutputMaximum = choose.Unit();
			levels.OutputMinimum = choose.Unit();
			return levels;
		}
		case 13:
			return Invert{choose.Set()};
		case 14: {
			inputs = 1 + choose.Below(4);
			Channels channels;
			for (auto &pick : channels.Picks) {
				const uint32_t from = choose.Below(uint32_t(inputs) + 2);
				pick = from < inputs ? ChannelPick{int8_t(from), uint8_t(choose.Below(4))}
									 : ChannelPick{int8_t(from == inputs ? -1 : -2), 0};
			}
			return channels;
		}
		case 15:
			return Blur{1.5, choose.Below(2) == 0};
		case 16:
			return NormalMap{};
		case 17:
			inputs = 2;
			return Warp{3, static_cast<Sampling>(choose.Below(2)), choose.Below(2) == 0};
		case 18: {
			inputs = 2 + choose.Below(2);
			Project project{.SizeX = 2, .SizeY = 2};
			project.Shape = static_cast<ProjectionShape>(choose.Below(5));
			if (inputs == 2 && project.Shape == ProjectionShape::Box) project.Shape = ProjectionShape::Planar;
			if (inputs == 3 && choose.Below(2) == 0) project.Facing = 0;
			project.Wrap = static_cast<LookupWrap>(choose.Below(3));
			project.Filter = static_cast<Sampling>(choose.Below(2));
			return project;
		}
		case 19: {
			Curves curves{.Channels = choose.Set()};
			curves.Points = {{0, choose.Unit()}, {0.4, choose.Unit()}, {1, choose.Unit()}};
			return curves;
		}
		case 20:
			inputs = 1 + choose.Below(2);
			return NormalBlend{};
		case 22:
			inputs = choose.Below(2);
			return Phasor{SIZE, SIZE, 2, 2, 0.8, 2};
		case 23:
			inputs = 0;
			return Polar{SIZE, SIZE};
		case 21: {
			inputs = 1 + choose.Below(2);
			Scatter scatter{.Width = SIZE, .Height = SIZE, .Cells = 2, .Copies = 2, .SizeY = 0.5};
			scatter.Seed = choose.Below(100);
			return scatter;
		}
		default: {
			inputs = 2;
			Lookup lookup;
			lookup.Filter = static_cast<Sampling>(choose.Below(2));
			lookup.Wrap = static_cast<LookupWrap>(choose.Below(3));
			return lookup;
		}
		}
	}

	Image Pixels(Choices &choose, const ChannelLayout &layout) {
		Image image{SIZE, SIZE, {}};
		for (uint32_t pixel = 0; pixel < SIZE * SIZE; ++pixel) {
			const std::array<uint8_t, 4> stored{choose.Byte(), choose.Byte(), choose.Byte(), choose.Byte()};
			for (const int8_t from : layout.From)
				image.Pixels.push_back(
					std::byte(
						from == ZERO  ? 0
						: from == ONE ? 255
									  : stored[size_t(from)]
					)
				);
		}
		return image;
	}

	// The first pixel whose channels break `layout`, or -1.
	int Broken(const Image &image, const ChannelLayout &layout) {
		for (uint32_t pixel = 0; pixel < image.Width * image.Height; ++pixel) {
			std::array<uint16_t, 4> halves;
			std::memcpy(halves.data(), image.Pixels.data() + pixel * 8, 8);
			for (size_t channel = 0; channel < 4; ++channel) {
				const int8_t from = layout.From[channel];
				const uint16_t expected = from == ZERO	? uint16_t(0)
										  : from == ONE ? uint16_t(0x3c00)
														: halves[layout.Source(uint32_t(from))];
				if (halves[channel] != expected) return int(pixel);
			}
		}
		return -1;
	}
}

TEST_CASE("every pixel of a random graph obeys the channels found for its node", "[imagegraph][channels]") {
	size_t narrow = 0, nodes = 0;
	for (uint64_t seed = 1; seed <= 400; ++seed) {
		Choices choose{seed * 0x9e3779b97f4a7c15ull};
		const ChannelLayout sourceLayout = choose.Layout();
		const Image pixels = Pixels(choose, sourceLayout);
		Document document;
		document.Storage = seed % 2 == 0 ? Precision::Wide : Precision::Byte;
		document.Nodes.push_back({"n0", Source{"pixels", SourceInterpretation::Data}, {}, {}});
		while (document.Nodes.size() < 9) {
			size_t inputs = 0;
			Operation operation = Next(choose, choose.Below(25), inputs);
			Node node{"n" + std::to_string(document.Nodes.size()), std::move(operation), {}, {}};
			for (size_t input = 0; input < inputs; ++input)
				node.Inputs.push_back("n" + std::to_string(choose.Below(uint32_t(document.Nodes.size()))));
			document.Nodes.push_back(std::move(node));
		}
		for (const auto &node : document.Nodes)
			document.Outputs.push_back({node.Id, node.Id, OutputSpace::Linear, OutputFormat::RGBA16F});
		Plan plan;
		Diagnostic diagnostic;
		const bool compiled = Compile(document, plan, diagnostic);
		INFO("seed " << seed << " " << diagnostic.Node << ": " << diagnostic.Message);
		REQUIRE(compiled);
		std::vector<ChannelLayout> layouts, sources{sourceLayout};
		ChannelLayouts(document, plan, sources, layouts);
		REQUIRE(layouts.size() == document.Nodes.size());
		const TypedSourceResolver resolve = [&](const Source &, Image &out, std::string &) {
			out = pixels;
			return true;
		};
		for (size_t index = 0; index < document.Nodes.size(); ++index) {
			Image image;
			const bool ran =
				EvaluateWith(document, plan, document.Nodes[index].Id, {resolve}, image, diagnostic);
			INFO(diagnostic.Node << ": " << diagnostic.Message);
			REQUIRE(ran);
			INFO("node " << index << " " << Kind(document.Nodes[index].Value));
			REQUIRE(Broken(image, layouts[index]) == -1);
			narrow += layouts[index].Components() <= 2;
			++nodes;
		}
	}
	// Claiming four channels everywhere would pass the check above.
	CHECK(narrow * 2 > nodes);
}

TEST_CASE("filters keep the channels a generator repeats", "[imagegraph][channels]") {
	Document document;
	document.Nodes = {
		{"cells", Voronoi{SIZE, SIZE}, {}, {}},
		{"levels", Levels{}, {"cells"}, {}},
		{"soft", Blur{2}, {"levels"}, {}},
		{"sum", Math{.Operation = MathOperation::Add, .Channels = 7}, {"soft", "cells"}, {}},
		{"moved", Transform{.Width = SIZE, .Height = SIZE}, {"sum"}, {}},
		{"decal", Channels{{{{-2, 0}, {-2, 0}, {-2, 0}, {0, 0}}}}, {"sum"}, {}},
		{"packed", Channels{{{{0, 0}, {1, 0}, {-1, 0}, {-2, 0}}}}, {"cells", "soft"}, {}},
		{"normal", NormalMap{}, {"soft"}, {}}
	};
	document.Outputs = {{"main", "normal"}};
	Plan plan;
	Diagnostic diagnostic;
	REQUIRE(Compile(document, plan, diagnostic));
	std::vector<ChannelLayout> layouts;
	ChannelLayouts(document, plan, {}, layouts);
	for (size_t index = 0; index < 4; ++index)
		CHECK(layouts[index] == ChannelLayout::Grey());
	CHECK(layouts[4] == ChannelLayout{{0, 0, 0, 1}});
	CHECK(layouts[5] == ChannelLayout{{ONE, ONE, ONE, 0}});
	CHECK(layouts[6] == ChannelLayout{{0, 1, ZERO, ONE}});
	CHECK(layouts[7] == ChannelLayout{{0, 1, 2, ONE}});
}

TEST_CASE("a mesh tile's pixels obey the channels of its components", "[imagegraph][channels]") {
	MeshAttributeData triangle;
	triangle.UVs = {{0.1f, 0.1f}, {0.8f, 0.1f}, {0.8f, 0.8f}};
	triangle.Values = {{0.1f, 0.5f, 0.9f, 1}, {0.7f, 0.2f, 0.4f, 0}, {0.3f, 1, 0, 0.5f}};
	triangle.Indices = {0, 1, 2};
	const std::array<std::pair<const char *, uint32_t>, 3> cases{{{"y", 2}, {"xy", 3}, {"zyx", 4}}};
	for (const auto &[components, stored] : cases) {
		MeshAttribute node{.Width = 16, .Height = 16};
		node.Components = components;
		const ChannelLayout layout = MeshTileLayout(node);
		CHECK(layout.Components() == stored);
		std::vector<float> rgba;
		Diagnostic diagnostic;
		const bool ran = RasteriseMesh(node, triangle, rgba, diagnostic);
		INFO(diagnostic.Message);
		REQUIRE(ran);
		size_t wrong = 0;
		for (size_t pixel = 0; pixel < rgba.size(); pixel += 4)
			for (size_t channel = 0; channel < 4; ++channel) {
				const int8_t from = layout.From[channel];
				const float expected = from == ZERO	 ? 0.0f
									   : from == ONE ? 1.0f
													 : rgba[pixel + layout.Source(uint32_t(from))];
				wrong += rgba[pixel + channel] != expected;
			}
		CHECK(wrong == 0);
	}
	triangle.Positions = {{0.1f, 0.5f, 0.9f}, {0.7f, 0.2f, 0.4f}, {0.3f, 1, 0}};
	for (const auto map :
		 {MeshMapKind::Position,
		  MeshMapKind::Normal,
		  MeshMapKind::Curvature,
		  MeshMapKind::Occlusion,
		  MeshMapKind::Id,
		  MeshMapKind::Visible}) {
		MeshMap node{.Width = 16, .Height = 16, .Map = map};
		const ChannelLayout layout = MeshTileLayout(node);
		std::vector<float> rgba;
		Diagnostic diagnostic;
		REQUIRE(RasteriseMesh(node, triangle, rgba, diagnostic));
		size_t wrong = 0;
		for (size_t pixel = 0; pixel < rgba.size(); pixel += 4)
			for (size_t channel = 0; channel < 4; ++channel)
				wrong += rgba[pixel + channel] != rgba[pixel + layout.Source(uint32_t(layout.From[channel]))];
		INFO("map " << int(map));
		CHECK(wrong == 0);
	}
}
