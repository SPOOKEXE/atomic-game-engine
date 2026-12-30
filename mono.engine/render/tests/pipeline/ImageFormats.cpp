// What admission settles about the images of a graph, without a device.

#include "pipeline/PipelineCompiler.hpp"

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <utility>

TEST_SUITE_ID("engine.render.imageformats")
TEST_DEPENDS("engine.render.pipelineparity")

namespace {
	using engine::core::Name;
	using namespace engine::graph;
	using engine::render::ImageUse;
	using engine::render::InstalledPipeline;

	// The default frame with `settings` ahead of its output, and `declared` as
	// resource lines in front of everything.
	InstalledPipeline Compile(const std::string &settings, const std::string &declared = {}) {
		RegisterRenderNodeKinds();
		std::string text = Write(DefaultPbrDocument());
		text.insert(text.find("node \"output\""), settings);
		text.insert(text.find('\n') + 1, declared);
		PipelineDocument document;
		PipelineDocumentError error;
		REQUIRE(Read(text, document, error) == PipelineDocumentStatus::Ok);
		RenderGraph graph;
		Name offender;
		REQUIRE(Build(document, graph, offender) == PipelineDocumentStatus::Ok);
		auto compiled = engine::render::CompilePipeline(Name("formats"), graph, nullptr, {});
		INFO(compiled.Failure.Reason);
		REQUIRE(compiled);
		return std::move(*compiled.Package);
	}

	ResourceId Find(const InstalledPipeline &pipeline, const char *resource) {
		for (uint32_t value = 1; value <= pipeline.Graph.ResourceCount(); ++value)
			if (pipeline.Graph.FindResourceDesc(ResourceId{value})->Name == Name(resource))
				return ResourceId{value};
		FAIL("no such resource: " << resource);
		return {};
	}

	ResourceFormat FormatOf(const InstalledPipeline &pipeline, const char *resource) {
		return pipeline.Graph.FindResourceDesc(Find(pipeline, resource))->Format;
	}

	ImageUse UseOf(const InstalledPipeline &pipeline, const char *resource) {
		return pipeline.Images[Find(pipeline, resource).Value - 1];
	}
}

TEST_CASE("an image is settled in the format its pass writes", "[render][graph][precision]") {
	const InstalledPipeline plain = Compile("");
	CHECK(FormatOf(plain, "lit") == ResourceFormat::RGBA16F);
	CHECK_FALSE(UseOf(plain, "lit").Asked);
	CHECK(UseOf(plain, "tonemapped").Presented);
	CHECK_FALSE(UseOf(plain, "tonemapped").Encoded);

	// A declaration the pass cannot write is not what memory is counted in.
	CHECK(FormatOf(Compile("", "resource \"normal\" colour R32F\n"), "normal") == ResourceFormat::RGB10A2);
	// One it can write is what the author gets.
	CHECK(FormatOf(Compile("", "resource \"normal\" colour RGBA16F\n"), "normal") == ResourceFormat::RGBA16F);

	const InstalledPipeline asked = Compile("set \"precision\" \"float11\" \"deferred-lighting\"\n");
	CHECK(FormatOf(asked, "lit") == ResourceFormat::RG11B10F);
	CHECK(UseOf(asked, "lit").Asked);
	CHECK_FALSE(UseOf(asked, "lit").Encoded);
}

TEST_CASE("a finished picture keeps the window's format until a node asks", "[render][graph][precision]") {
	// Eight bits a channel is what a window has.
	CHECK_FALSE(UseOf(Compile("set \"precision\" \"unorm8\" \"tonemap\"\n"), "tonemapped").Asked);
	CHECK(
		FormatOf(Compile("", "resource \"tonemapped\" colour RGBA16F\n"), "tonemapped") ==
		ResourceFormat::RGBA8_SRGB
	);

	// A float picture holds what a display shows, so a pass drawing into it has to
	// encode, and one that only adds to it leaves that so.
	const InstalledPipeline wide = Compile("set \"precision\" \"float16\" \"tonemap\"\n");
	CHECK(FormatOf(wide, "tonemapped") == ResourceFormat::RGBA16F);
	CHECK(UseOf(wide, "tonemapped").Asked);
	CHECK(UseOf(wide, "tonemapped").Encoded);
}

TEST_CASE("only a graph that reads the frame before keeps it", "[render][graph]") {
	// The default frame offers the image, and nothing in it takes the offer.
	CHECK_FALSE(Compile("").ReadsLastFrame);

	RegisterRenderNodeKinds();
	RenderGraph graph;
	const ResourceId before =
		graph.AddResource({.Name = Name("before"), .Kind = ResourceKind::Colour, .External = true});
	const ResourceId echo = graph.AddResource({.Name = Name("echo"), .Kind = ResourceKind::Colour});
	graph.AddNode({.Name = Name("before"), .Kind = Name("last-frame"), .Writes = {before}});
	CHECK_FALSE(engine::render::ReadsLastFrame(graph));
	const NodeId reader =
		graph.AddNode({.Name = Name("echo"), .Kind = Name("blit"), .Reads = {before}, .Writes = {echo}});
	CHECK(engine::render::ReadsLastFrame(graph));
	graph.SetEnabled(reader, false);
	CHECK_FALSE(engine::render::ReadsLastFrame(graph));
}
