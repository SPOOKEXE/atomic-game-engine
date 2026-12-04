#include "Pixels.hpp"

#include <engine/imagegraph/Document.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>

TEST_SUITE_ID("engine.imagegraph.evaluate")
TEST_DEPENDS("engine.imagegraph.document")
TEST_TIER("fast")

using namespace engine::imagegraph;

namespace {
	using Pixel = std::array<uint8_t, 4>;
	constexpr Pixel RED{255, 0, 0, 255}, GREEN{0, 255, 0, 255}, BLUE{0, 0, 255, 255},
		WHITE{255, 255, 255, 255}, CLEAR{};
	Image Pixels(uint32_t width, uint32_t height, std::initializer_list<Pixel> pixels) {
		Image image{width, height, {}};
		for (const auto &pixel : pixels)
			for (uint8_t channel : pixel)
				image.Pixels.push_back(std::byte{channel});
		REQUIRE(image.IsValid());
		return image;
	}
	Image Asymmetric() {
		return Pixels(2, 2, {RED, GREEN, BLUE, WHITE});
	}
	Image Run(const Operation &operation, Image source = Asymmetric()) {
		Document document{
			.Nodes = {{"source", Source{"source.png"}, {}, {}}, {"result", operation, {"source"}}},
			.Outputs = {{"main", "result"}}
		};
		Diagnostic diagnostic;
		Plan plan;
		REQUIRE(Compile(document, plan, diagnostic));
		Image result;
		REQUIRE(Evaluate(
			document,
			plan,
			{},
			[&](std::string_view path, Image &image, std::string &) {
				CHECK(path == "source.png");
				image = source;
				return true;
			},
			result,
			diagnostic
		));
		return result;
	}
	void Same(const Image &actual, const Image &expected) {
		CHECK(actual.Width == expected.Width);
		CHECK(actual.Height == expected.Height);
		CHECK(actual.Pixels == expected.Pixels);
	}
}

TEST_CASE("image validity requires exact bounded RGBA8 bytes", "[imagegraph][pixels]") {
	CHECK_FALSE(Image{}.IsValid());
	Image image = Asymmetric();
	image.Pixels.pop_back();
	CHECK_FALSE(image.IsValid());
	image.Width = Limits::MaximumDimension + 1;
	CHECK_FALSE(image.IsValid());
}

TEST_CASE("source selected by durable output returns unchanged asymmetric pixels", "[imagegraph][pixels]") {
	Document document{
		.Nodes = {{"source", Source{"source.png"}, {}, {}}, {"unused", Source{"missing.png"}, {}, {}}},
		.Outputs = {{"original", "source"}}
	};
	Diagnostic diagnostic;
	Plan plan;
	REQUIRE(Compile(document, plan, diagnostic));
	Image image;
	size_t calls = 0;
	REQUIRE(Evaluate(
		document,
		plan,
		"original",
		[&](std::string_view path, Image &out, std::string &) {
			CHECK(path == "source.png");
			calls++;
			out = Asymmetric();
			return true;
		},
		image,
		diagnostic
	));
	CHECK(calls == 1);
	Same(image, Asymmetric());
}

TEST_CASE("flips crop and nearest resize have literal pixel layouts", "[imagegraph][pixels]") {
	Same(Run(Flip{true, false}), Pixels(2, 2, {GREEN, RED, WHITE, BLUE}));
	Same(Run(Flip{false, true}), Pixels(2, 2, {BLUE, WHITE, RED, GREEN}));
	Same(Run(Flip{true, true}), Pixels(2, 2, {WHITE, BLUE, GREEN, RED}));
	Same(Run(Crop{1, 0, 1, 2}), Pixels(1, 2, {GREEN, WHITE}));
	Same(Run(Crop{-1, -1, 2, 2}), Pixels(2, 2, {CLEAR, CLEAR, CLEAR, RED}));
	Same(Run(Resize{4, 2}), Pixels(4, 2, {RED, RED, GREEN, GREEN, BLUE, BLUE, WHITE, WHITE}));
	Same(Run(Resize{1, 1}), Pixels(1, 1, {WHITE}));
	Same(Run(Resize{1, 1, Sampling::Bilinear}), Pixels(1, 1, {{128, 128, 128, 255}}));
	Same(
		Run(Resize{1, 1, Sampling::Bilinear}, Pixels(2, 1, {{255, 0, 0, 0}, BLUE})),
		Pixels(1, 1, {{0, 0, 255, 128}})
	);
}

TEST_CASE(
	"affine image canvas uses clockwise rotation pixel centers and explicit pivot", "[imagegraph][pixels]"
) {
	Same(Run(Transform{2, 2}), Asymmetric());
	Same(Run(Transform{2, 2, 1, 0}), Pixels(2, 2, {CLEAR, RED, CLEAR, BLUE}));
	Same(Run(Transform{2, 2, 0, 0, 1, 1, 90, 1, 1}), Pixels(2, 2, {BLUE, RED, WHITE, GREEN}));
	Same(Run(Transform{2, 2, 0, 0, -1, 1, 0, 1, 1}), Pixels(2, 2, {GREEN, RED, WHITE, BLUE}));
	Same(Run(Transform{4, 2, 0, 0, 2, 1}), Pixels(4, 2, {RED, RED, GREEN, GREEN, BLUE, BLUE, WHITE, WHITE}));
	Same(Run(Transform{2, 2, 100, -100}), Pixels(2, 2, {CLEAR, CLEAR, CLEAR, CLEAR}));
	Same(Run(Transform{2, 2, 0, 0, 1, 1, 360, 1, 1}), Asymmetric());
	Same(Run(Transform{2, 2, 0, 0, 1, 1, 0, 1, 1, Sampling::Bilinear}), Asymmetric());
}

TEST_CASE(
	"normal blend returns straight RGBA8 alpha and removes transparent hidden colour", "[imagegraph][pixels]"
) {
	Document document{
		.Nodes =
			{{"back", Source{"back.png"}, {}, {}},
			 {"front", Source{"front.png"}, {}, {}},
			 {"blend", Blend{}, {"back", "front"}, {}}},
		.Outputs = {{"main", "blend"}}
	};
	const Image back = Pixels(2, 1, {{255, 0, 0, 128}, {255, 0, 0, 0}});
	const Image front = Pixels(2, 1, {{0, 0, 255, 128}, {0, 255, 0, 0}});
	Diagnostic diagnostic;
	Plan plan;
	REQUIRE(Compile(document, plan, diagnostic));
	const SourceResolver sources = [&](std::string_view path, Image &image, std::string &) {
		image = path == "back.png" ? back : front;
		return true;
	};
	Image result;
	REQUIRE(Evaluate(document, plan, {}, sources, result, diagnostic));
	Same(result, Pixels(2, 1, {{85, 0, 170, 192}, CLEAR}));
	std::get<Blend>(document.Nodes[2].Value).Opacity = 0;
	REQUIRE(Evaluate(document, plan, {}, sources, result, diagnostic));
	Same(result, Pixels(2, 1, {{255, 0, 0, 128}, CLEAR}));
}

TEST_CASE(
	"shared image source runs once and graph serialization preserves evaluated output", "[imagegraph][pixels]"
) {
	Document document{
		.Nodes =
			{{"source", Source{"source.png"}, {}, {}},
			 {"left", Flip{true, false}, {"source"}, {}},
			 {"right", Flip{false, true}, {"source"}, {}},
			 {"blend", Blend{}, {"left", "right"}, {}}},
		.Outputs = {{"main", "blend"}, {"raw", "source"}}
	};
	Diagnostic diagnostic;
	Plan plan;
	REQUIRE(Compile(document, plan, diagnostic));
	size_t calls = 0;
	SourceResolver sources = [&](std::string_view, Image &image, std::string &) {
		calls++;
		image = Asymmetric();
		return true;
	};
	Image result;
	REQUIRE(Evaluate(document, plan, "main", sources, result, diagnostic));
	CHECK(calls == 1);
	Same(result, Pixels(2, 2, {BLUE, WHITE, RED, GREEN}));
	std::string encoded;
	REQUIRE(Write(document, encoded, diagnostic));
	Document decoded;
	REQUIRE(Read(encoded, decoded, diagnostic));
	Plan restored;
	REQUIRE(Compile(decoded, restored, diagnostic));
	Image reopened;
	REQUIRE(Evaluate(decoded, restored, "main", sources, reopened, diagnostic));
	Same(reopened, result);
}

TEST_CASE(
	"evaluation refuses invalid sources selection or plan while preserving accepted pixels",
	"[imagegraph][pixels]"
) {
	Document document{.Nodes = {{"source", Source{"source.png"}, {}, {}}}, .Outputs = {{"main", "source"}}};
	Diagnostic diagnostic;
	Plan plan;
	REQUIRE(Compile(document, plan, diagnostic));
	Image output = Asymmetric();
	const auto refused = [&](std::string_view selection, const SourceResolver &sources) {
		CHECK_FALSE(Evaluate(document, plan, selection, sources, output, diagnostic));
		Same(output, Asymmetric());
	};
	SECTION("missing resolver") {
		refused({}, {});
	}
	SECTION("missing source") {
		refused({}, [](std::string_view, Image &, std::string &failure) {
			failure = "missing source";
			return false;
		});
		CHECK(diagnostic.Node == "source");
	}
	SECTION("inconsistent source") {
		refused({}, [](std::string_view, Image &out, std::string &) {
			out = {2, 2, {std::byte{1}}};
			return true;
		});
	}
	SECTION("oversized source") {
		refused({}, [](std::string_view, Image &out, std::string &) {
			out.Width = Limits::MaximumDimension + 1;
			out.Height = 1;
			return true;
		});
	}
	SECTION("resolver throws") {
		refused({}, [](std::string_view, Image &, std::string &) -> bool {
			throw std::runtime_error("decode refused");
		});
		CHECK(diagnostic.Node == "source");
	}
	SECTION("missing output") {
		refused("missing", {});
	}
	SECTION("ambiguous output") {
		document.Outputs.push_back({"second", "source"});
		REQUIRE(Compile(document, plan, diagnostic));
		refused({}, {});
	}
	SECTION("invalid plan") {
		plan.Order[0] = 100;
		refused({}, {});
	}
}

TEST_CASE(
	"blend mismatch and declared memory or pixel work are refused before allocation", "[imagegraph][pixels]"
) {
	Diagnostic diagnostic;
	Plan plan;
	Image output = Asymmetric();
	Document document;
	SECTION("mismatched source canvases") {
		document = {
			.Nodes =
				{{"source", Source{"source.png"}, {}, {}},
				 {"solid", Solid{}, {}, {}},
				 {"blend", Blend{}, {"source", "solid"}, {}}},
			.Outputs = {{"main", "blend"}}
		};
		REQUIRE(Compile(document, plan, diagnostic));
		CHECK_FALSE(Evaluate(
			document,
			plan,
			{},
			[](std::string_view, Image &out, std::string &) {
				out = Asymmetric();
				return true;
			},
			output,
			diagnostic
		));
		CHECK(diagnostic.Node == "blend");
		CHECK(diagnostic.Message.find("matching") != std::string::npos);
	}
	SECTION("pixel work") {
		document = {.Nodes = {{"solid", Solid{8192, 8192}, {}, {}}}, .Outputs = {{"main", "blur4"}}};
		for (size_t index = 1; index <= 4; index++)
			document.Nodes.push_back(
				{"blur" + std::to_string(index),
				 Blur{Limits::MaximumBlurRadius},
				 {index == 1 ? "solid" : "blur" + std::to_string(index - 1)},
				 {}}
			);
		REQUIRE(Compile(document, plan, diagnostic));
		CHECK_FALSE(Evaluate(document, plan, {}, {}, output, diagnostic));
		CHECK(diagnostic.Message.find("pixel work") != std::string::npos);
	}
	SECTION("live bytes") {
		// Twenty wide 8192 squared images of 512 MiB, all read again after the last is made.
		document = {.Nodes = {{"solid", Solid{8192, 8192}, {}, {}}}, .Outputs = {{"main", "sum40"}}};
		document.Storage = Precision::Wide;
		for (size_t index = 1; index <= 20; index++)
			document.Nodes.push_back(
				{"flip" + std::to_string(index),
				 Flip{},
				 {index == 1 ? "solid" : "flip" + std::to_string(index - 1)},
				 {}}
			);
		for (size_t index = 21; index <= 40; index++)
			document.Nodes.push_back(
				{"sum" + std::to_string(index),
				 Math{},
				 {index == 21 ? "flip20" : "sum" + std::to_string(index - 1),
				  "flip" + std::to_string(41 - index)},
				 {}}
			);
		REQUIRE(Compile(document, plan, diagnostic));
		CHECK_FALSE(Evaluate(document, plan, {}, {}, output, diagnostic));
		CHECK(diagnostic.Message.find("live image") != std::string::npos);
	}
	Same(output, Asymmetric());
}

TEST_CASE("blend byte reads preserve odd-row RGBA and aliased input results", "[imagegraph][pixels]") {
	const Image back = Pixels(
		3,
		2,
		{{19, 71, 233, 0},
		 {251, 13, 87, 1},
		 {37, 203, 59, 63},
		 {181, 43, 109, 128},
		 {7, 239, 151, 254},
		 {97, 167, 29, 255}}
	);
	const Image front = Pixels(
		3,
		2,
		{{211, 5, 139, 255},
		 {53, 193, 17, 254},
		 {127, 31, 229, 128},
		 {23, 157, 83, 63},
		 {241, 101, 47, 1},
		 {61, 11, 199, 0}}
	);
	for (const bool sameInput : {false, true})
		for (const double opacity : {0.0, .37, 1.0}) {
			CAPTURE(sameInput, opacity);
			Document document{
				.Nodes =
					{{"back", Source{"back.png"}, {}, {}},
					 {"front", Source{"front.png"}, {}, {}},
					 {"blend", Blend{opacity}, {"back", sameInput ? "back" : "front"}, {}}},
				.Outputs = {{"main", "blend"}}
			};
			Diagnostic diagnostic;
			Plan plan;
			REQUIRE(Compile(document, plan, diagnostic));
			size_t calls = 0;
			const SourceResolver sources = [&](std::string_view path, Image &image, std::string &) {
				calls++;
				image = path == "back.png" ? back : front;
				return true;
			};
			Image actual;
			REQUIRE(Evaluate(document, plan, {}, sources, actual, diagnostic));
			CHECK(calls == (sameInput ? 1 : 2));
			Image expected{back.Width, back.Height, {}};
			expected.Pixels.resize(back.Pixels.size());
			const Image &foreground = sameInput ? back : front;
			for (uint32_t y = 0; y < expected.Height; ++y)
				for (uint32_t x = 0; x < expected.Width; ++x)
					detail::Put(
						expected,
						x,
						y,
						detail::Over(detail::At(back, x, y), detail::At(foreground, x, y), opacity)
					);
			CHECK(actual.Width == expected.Width);
			CHECK(actual.Height == expected.Height);
			REQUIRE(actual.Pixels.size() == expected.Pixels.size());
			for (size_t offset = 0; offset < expected.Pixels.size(); ++offset) {
				CAPTURE(offset);
				CHECK(actual.Pixels[offset] == expected.Pixels[offset]);
			}
		}
}

TEST_CASE("selected blend preserves an input already consumed by another branch", "[imagegraph][pixels]") {
	const Image source = Asymmetric();
	const Image flipped = Run(Flip{true, false}, source);
	Document document{
		.Nodes =
			{{"source", Source{"source.png"}, {}, {}},
			 {"flipped", Flip{true, false}, {"source"}, {}},
			 {"result", Blend{.5}, {"source", "flipped"}, {}}},
		.Outputs = {{"main", "result"}, {"original", "source"}}
	};
	Diagnostic diagnostic;
	Plan plan;
	REQUIRE(Compile(document, plan, diagnostic));
	const SourceResolver resolver = [&](std::string_view, Image &image, std::string &) {
		image = source;
		return true;
	};
	Image actual;
	REQUIRE(Evaluate(document, plan, "main", resolver, actual, diagnostic));
	Image expected{source.Width, source.Height, {}};
	expected.Pixels.resize(source.Pixels.size());
	for (uint32_t y = 0; y < source.Height; ++y)
		for (uint32_t x = 0; x < source.Width; ++x)
			detail::Put(
				expected, x, y, detail::Over(detail::At(source, x, y), detail::At(flipped, x, y), .5)
			);
	Same(actual, expected);
	REQUIRE(Evaluate(document, plan, "original", resolver, actual, diagnostic));
	Same(actual, source);
}

namespace {
	// source -> blur -> invert, plus a noise branch the output does not need.
	Document SteppedFixture() {
		return Document{
			.Nodes =
				{{"source", Source{"source.png"}, {}, {}},
				 {"blur", Blur{1}, {"source"}, {}},
				 {"invert", Invert{}, {"blur"}, {}},
				 {"unused", Noise{8, 8}, {}, {}}},
			.Outputs = {{"main", "invert"}, {"side", "unused"}}
		};
	}
	Resolvers SteppedSources() {
		return {[](const Source &, Image &out, std::string &) {
			out = Pixels(2, 2, {RED, GREEN, BLUE, WHITE});
			return true;
		}};
	}
}

TEST_CASE("a stepped evaluation runs one node at a time and matches a whole run", "[imagegraph][step]") {
	const Document document = SteppedFixture();
	const Resolvers resolvers = SteppedSources();
	Diagnostic diagnostic;
	Plan plan;
	REQUIRE(Compile(document, plan, diagnostic));
	Image whole;
	REQUIRE(EvaluateWith(document, plan, "main", resolvers, whole, diagnostic));

	Stepper stepper;
	REQUIRE(stepper.Begin(document, "main", false, resolvers, diagnostic));
	// Only the output's cone runs; the source is decoded by Begin.
	REQUIRE(stepper.Total() == 3);
	CHECK(stepper.Done() == 1);
	CHECK(stepper.Nodes()[0].Id == "source");
	CHECK(stepper.Nodes()[1].Kind == "image.blur");
	Image image;
	CHECK_FALSE(stepper.NodeImage("blur", image, diagnostic));
	CHECK_FALSE(stepper.Result(image, diagnostic));
	CHECK_FALSE(stepper.NodeImage("unused", image, diagnostic));

	REQUIRE(stepper.Step(1, diagnostic));
	CHECK(stepper.Done() == 2);
	CHECK_FALSE(stepper.Finished());
	REQUIRE(stepper.NodeImage("blur", image, diagnostic));
	CHECK(image.Width == 2);
	REQUIRE(stepper.Step(5, diagnostic));
	CHECK(stepper.Finished());
	CHECK(stepper.Done() == 3);
	REQUIRE(stepper.Result(image, diagnostic));
	CHECK(image.Pixels == whole.Pixels);

	// Any finished node reads back; it matches evaluating that node on its own.
	Image blurred, direct;
	REQUIRE(stepper.NodeImage("blur", blurred, diagnostic));
	REQUIRE(EvaluateNode(document, "blur", resolvers, direct, diagnostic));
	CHECK(blurred.Pixels == direct.Pixels);
	REQUIRE(EvaluateNode(document, "source", resolvers, direct, diagnostic));
	CHECK(direct.Pixels == Asymmetric().Pixels);
}

TEST_CASE("a stepped evaluation refuses unknown targets and bad sources", "[imagegraph][step]") {
	const Document document = SteppedFixture();
	Diagnostic diagnostic;
	Stepper stepper;
	CHECK_FALSE(stepper.Begin(document, "absent", false, SteppedSources(), diagnostic));
	CHECK_FALSE(stepper.Begin(document, "absent", true, SteppedSources(), diagnostic));
	CHECK(diagnostic.Node == "absent");
	CHECK_FALSE(stepper.Step(1, diagnostic));
	const Resolvers missing{[](const Source &, Image &, std::string &failure) {
		failure = "gone";
		return false;
	}};
	CHECK_FALSE(stepper.Begin(document, "main", false, missing, diagnostic));
	CHECK(diagnostic.Node == "source");
	CHECK(diagnostic.Message == "gone");
	CHECK(stepper.Total() == 0);
	// A target without sources needs no resolver.
	REQUIRE(stepper.Begin(document, "side", false, {}, diagnostic));
	REQUIRE(stepper.Finish(diagnostic));
	Image image;
	REQUIRE(stepper.Result(image, diagnostic));
	CHECK(image.Width == 8);
}
