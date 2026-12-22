#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/Precision.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.graph.precision")
TEST_DEPENDS("engine.graph.pipelinecatalogue")

namespace {
	using engine::core::Name;
	using namespace engine::graph;

	const PortSpec &Output(const char *kind, const char *port) {
		const NodeKindSpec *spec = FindNodeKind(Name(kind));
		REQUIRE(spec != nullptr);
		for (const PortSpec &output : spec->Outputs)
			if (output.Name == Name(port)) return output;
		FAIL("no such output: " << kind << '.' << port);
		return spec->Outputs.front();
	}

	std::string Words(const PortSpec &port) {
		std::string words;
		for (const Precision precision : LegalPrecisions(port))
			words += std::string(words.empty() ? "" : " ") + Describe(precision);
		return words;
	}

	std::string Reason(const PortSpec &port, Precision precision) {
		ResourceFormat format{};
		std::string reason;
		CHECK_FALSE(CheckPrecision(port, precision, format, reason));
		return reason;
	}
}

TEST_CASE("every format reads back from its name and from its precision", "[graph][precision]") {
	for (uint8_t value = 0; value <= static_cast<uint8_t>(LAST_RESOURCE_FORMAT); ++value) {
		const auto format = static_cast<ResourceFormat>(value);
		INFO(Describe(format));
		ResourceFormat parsed{};
		REQUIRE(ParseResourceFormat(Describe(format), parsed));
		CHECK(parsed == format);

		Precision precision{};
		CHECK(PrecisionOf(format, precision) == !IsBlockCompressed(format));
		if (IsBlockCompressed(format) || format == ResourceFormat::RGBA8_SRGB) continue;
		ResourceFormat made{};
		REQUIRE(FormatFor(ChannelCount(format), NumericClassOf(format), precision, made));
		CHECK(made == format);
	}

	Precision precision{};
	for (uint8_t value = 0; value <= static_cast<uint8_t>(LAST_PRECISION); ++value) {
		REQUIRE(ParsePrecision(Describe(static_cast<Precision>(value)), precision));
		CHECK(precision == static_cast<Precision>(value));
	}
	REQUIRE(ParsePrecision("float8", precision));
	CHECK(precision == Precision::Float11);
	CHECK_FALSE(ParsePrecision("half", precision));
}

TEST_CASE("a port offers the widths its readers can take", "[graph][precision]") {
	// The opaque scene in HDR: no sign, no ceiling, no reader of its alpha.
	CHECK(Words(Output("deferred-lighting", "colour")) == "float11 float16 float32");
	// Transmission sits in the fourth channel.
	CHECK(Words(Output("gbuffer", "emissive")) == "float16 float32");
	// The fourth channel is a three-level flag.
	CHECK(Words(Output("gbuffer", "normal")) == "unorm8 unorm16 unorm10 snorm8 snorm16 float16 float32");
	// Four values between zero and one.
	CHECK(Words(Output("gbuffer", "material")) == "unorm8 unorm16 snorm8 snorm16 float16 float32");
	CHECK(Words(Output("gbuffer", "mesh-uv")) == "float16 float32");
	CHECK(Words(Output("gbuffer", "object-ids")) == "uint8 uint16 uint32");
	CHECK(Words(Output("gbuffer", "depth")) == "depth16 depth24 depth32");
	// Written by a shader that spells `rgba16f`.
	CHECK(Words(Output("weather-reconstruct", "colour")) == "float16");
	CHECK(Words(Output("camera", "camera")).empty());

	// What a port declares has to be something it accepts.
	RegisterRenderNodeKinds();
	for (const NodeKindSpec &spec : NodeCatalogue::All())
		for (const PortSpec &output : spec.Outputs) {
			const std::vector<Precision> legal = LegalPrecisions(output);
			Precision own{};
			if (legal.empty() || !PrecisionOf(output.Format, own)) continue;
			INFO(spec.Kind.Text() << '.' << output.Name.Text());
			CHECK(std::find(legal.begin(), legal.end(), own) != legal.end());
		}
}

TEST_CASE("a refused width says why and names the one to use", "[graph][precision]") {
	const PortSpec &material = Output("gbuffer", "material");
	CHECK(
		Reason(material, Precision::UInt8) ==
		"output \"material\" cannot be uint8: its readers sample floats; use unorm8 or snorm8"
	);
	CHECK(
		Reason(material, Precision::Float11) ==
		"output \"material\" cannot be float11: its alpha is used and that format has none; use float16"
	);
	CHECK(
		Reason(Output("gbuffer", "emissive"), Precision::UNorm8) ==
		"output \"emissive\" cannot be unorm8: its values go past one; use float16"
	);
	CHECK(
		Reason(Output("camera-motion", "velocity"), Precision::Float11) ==
		"output \"velocity\" cannot be float11: no format has that width for its channel count; use float16"
	);
	CHECK(
		Reason(Output("gbuffer", "depth"), Precision::Float32) ==
		"output \"depth\" cannot be float32: it is a depth attachment; use depth16, depth24 or depth32"
	);
	CHECK(
		Reason(Output("gbuffer", "part-ids"), Precision::UNorm16) ==
		"output \"part-ids\" cannot be unorm16: its readers sample unsigned integers; use uint8, uint16 or "
		"uint32"
	);
	CHECK(
		Reason(Output("hzb", "hzb"), Precision::Float16) ==
		"output \"hzb\" cannot be float16: its format is fixed by the node; use float32"
	);
}

TEST_CASE("the catalogue offers each output's widths as choices", "[graph][precision]") {
	RegisterRenderNodeKinds();
	const auto options = [](const char *kind, const char *setting) {
		for (const ParameterSpec &parameter : NodeCatalogue::Find(Name(kind))->Params)
			if (parameter.Name == Name(setting)) {
				CHECK(parameter.Widget == ParameterWidget::Select);
				CHECK(parameter.Default == "auto");
				return parameter.Options;
			}
		return std::vector<std::string>{};
	};
	CHECK(
		options("deferred-lighting", "precision.colour") ==
		std::vector<std::string>{"auto", "float11", "float16", "float32"}
	);
	CHECK(
		options("gbuffer", "precision.part-ids") ==
		std::vector<std::string>{"auto", "uint8", "uint16", "uint32"}
	);
	CHECK(options("ssao", "precision").size() == 7);
	// One output needs no second setting, and no choice needs none at all.
	CHECK(options("ssao", "precision.occlusion").empty());
	CHECK(options("hzb", "precision").empty());
	CHECK(options("camera", "precision").empty());

	// A kind a game registers gets them from what its own outputs declare.
	NodeKindSpec custom;
	custom.Kind = Name("precision-test-kind");
	custom.Source = true;
	custom.Outputs = {{.Name = Name("mask"), .Format = ResourceFormat::R8, .FixedFormat = false}};
	REQUIRE(RegisterNodeKind(custom));
	CHECK(options("precision-test-kind", "precision").size() == 7);
}
