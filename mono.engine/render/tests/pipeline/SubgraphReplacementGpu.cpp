// Real-device proof of a live replacement: two effects of one subgraph change together
// when it is edited, a refused edit leaves their pictures alone, and what the edit did
// not feed keeps what it had drawn.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/SubgraphAssets.hpp>
#include <engine/render/pipeline/PipelineAdmission.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <cstring>
#include <span>
#include <string>

TEST_SUITE_ID("engine.render.subgraphreplacementgpu")
TEST_DEPENDS("engine.graph.subgraphassets")
TEST_DEPENDS("engine.render.graphshaderassetgpu")

namespace {
	using namespace engine;
	using namespace engine::render::test;
	using core::Name;

	constexpr uint32_t SIZE = 64;

	graph::PipelineDocument Parse(const std::string &body) {
		graph::PipelineDocument document;
		graph::PipelineDocumentError error;
		const auto read = graph::Read("renderpipeline 4\n" + body, document, error);
		INFO(error.Reason);
		REQUIRE(read == graph::PipelineDocumentStatus::Ok);
		return document;
	}

	// A grade with its exposure handed to whoever places it.
	graph::PipelineDocument Grade(const char *exposure, const char *saturation) {
		return Parse(
			std::string(R"(version 1
resource "in" colour RGBA8
input "in"
output "out"
node "expose" "exposure-grade" view
reads "in" "source"
writes "graded" "colour"
set "exposure" ")") +
			exposure + R"("
node "tint" "hsv" view
reads "graded" "source"
writes "out" "colour"
set "saturation" ")" +
			saturation + R"("
parameter "strength" "expose" "exposure"
)"
		);
	}

	// The last pass reads both effects, so neither's image is lent to the other.
	const std::string FRAME = R"(resource "warm" colour RGBA8
resource "cool" colour RGBA8
node "fill" "raster" view
writes "lit" "colour"
set "source" "#version 450\nlayout(location = 0) in vec2 inUv;\nlayout(location = 0) out vec4 outColour;\nvoid main() { outColour = vec4(0.5 * inUv.x, 0.25, 0.125, 1.0); }\n"
node "near" "composite" view
set "graph" "my.grade"
reads "lit" "in"
writes "warm" "out"
node "far" "composite" view
set "graph" "my.grade"
set "strength" "-1"
reads "lit" "in"
writes "cool" "out"
node "both" "mix" view
reads "warm" "a"
reads "cool" "b"
writes "joined" "colour"
)";
}

TEST_CASE("two effects of one subgraph change together and survive a refused edit", "[render][gpu][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	render::Renderer &renderer = fixture.Render;
	const Name profile("subgraph-replacement");

	graph::PipelineSet set;
	REQUIRE(set.Set(Name("my.grade"), Grade("0", "1")));
	REQUIRE(set.Set(Name("main"), Parse(FRAME)));

	render::SceneTarget target{SIZE, SIZE};
	render::View view;
	view.World = 2801;
	view.WorldName = Name("subgraph-world");
	view.Pipeline = profile;
	view.Target = &target;
	const auto draw = [&](const char *resource) {
		render::OverlayImage overlay;
		view.Damage.Scene = true;
		(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		return CaptureResource(renderer, Name(resource), view.Slot, SIZE, SIZE, ImageFormat::Rgba8Unorm);
	};
	const auto pixel = [](const CapturedImage &image, size_t channel) {
		return static_cast<int>(image.Bytes[(SIZE / 2) * image.RowStrideBytes + (SIZE - 1) * 4 + channel]);
	};
	const auto same = [](const CapturedImage &left, const CapturedImage &right) {
		return left.Bytes == right.Bytes;
	};
	const auto admit = [&](const graph::PipelineDocument &document,
						   const graph::PipelineSet &within,
						   auto &why) {
		if (graph::IsSubgraph(document)) return true;
		const render::PipelineAdmissionResult result = renderer.ValidatePipelineDocument(document, &within);
		if (!result) why = render::FormatPipelineFailure(*result.Failure);
		return static_cast<bool>(result);
	};

	const auto installed = renderer.SetPipelineDocument(profile, *set.Find(Name("main")), &set);
	INFO((installed ? std::string() : render::FormatPipelineFailure(*installed.Failure)));
	REQUIRE(installed);
	const CapturedImage warm = draw("warm");
	const CapturedImage cool = draw("cool");
	// The one that set its own strength is a stop darker than the default.
	CHECK(std::abs(pixel(warm, 1) - 64) <= 2);
	CHECK(std::abs(pixel(cool, 1) - 32) <= 2);

	// A brighter, greyer version of the subgraph. The strength one of them stated stays.
	graph::PipelineSet edited = set;
	REQUIRE(edited.Set(Name("my.grade"), Grade("1", "0")));
	const graph::ReplacementPlan plan = graph::PlanReplacement(set, edited, admit);
	INFO(plan.Reason);
	REQUIRE(plan);
	CHECK(plan.Touched.size() == 2);
	REQUIRE(renderer.SetPipelineDocument(profile, *edited.Find(Name("main")), &edited));
	const CapturedImage brighter = draw("warm");
	const CapturedImage greyer = draw("cool");
	CHECK_FALSE(same(warm, brighter));
	CHECK_FALSE(same(cool, greyer));
	for (const CapturedImage *grey : {&brighter, &greyer})
		CHECK(std::abs(pixel(*grey, 0) - pixel(*grey, 2)) <= 2);
	CHECK(pixel(brighter, 0) > pixel(greyer, 0) * 3);

	// An edit the device cannot run: the plan refuses it with the pass by name in its
	// own document, and so does the renderer when it is asked anyway.
	graph::PipelineSet broken = edited;
	graph::PipelineDocument bad = Grade("1", "0");
	bad.Record({.Kind = graph::EditKind::AddNode, .Name = Name("mystery"), .NodeKind = Name("no-such-pass")});
	REQUIRE(broken.Set(Name("my.grade"), bad));
	const graph::ReplacementPlan refused = graph::PlanReplacement(edited, broken, admit);
	INFO(refused.Reason);
	CHECK_FALSE(refused);
	CHECK(refused.Reason.find("mystery") != std::string::npos);
	CHECK(refused.Reason.find("my.grade") != std::string::npos);
	const auto identity = renderer.ResolvePipelineIdentity(profile);
	REQUIRE(identity.has_value());
	CHECK_FALSE(renderer.SetPipelineDocument(profile, *broken.Find(Name("main")), &broken));
	CHECK(renderer.ResolvePipelineIdentity(profile)->Revision == identity->Revision);
	CHECK(same(draw("warm"), brighter));
	CHECK(same(draw("cool"), greyer));
}

TEST_CASE("an edit keeps the history it does not feed and drops the rest", "[render][gpu][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	render::Renderer &renderer = fixture.Render;
	const Name profile("subgraph-history");
	const auto frame = [](const std::string &settings) {
		std::string text = graph::Write(graph::DefaultPbrDocument());
		text.insert(text.find("node \"output\""), settings);
		return Parse(text.substr(text.find('\n') + 1));
	};
	const graph::PipelineSet none;
	REQUIRE(renderer.SetPipelineDocument(profile, frame(""), &none));

	render::SceneTarget target{SIZE, SIZE};
	render::View view;
	view.World = 2802;
	view.WorldName = Name("subgraph-history-world");
	view.Pipeline = profile;
	view.Target = &target;
	view.OverrideLighting = true;
	view.Lighting.Direction = core::Vector3{.4f, -.8f, -.4f};
	view.Lighting.Direct = {1, 1, 1};
	const auto draw = [&] {
		render::OverlayImage overlay;
		view.Damage.Scene = true;
		(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
	};
	draw();
	draw();

	// Which device objects hold a resource now.
	const auto held = [&](const char *resource) {
		std::vector<const void *> textures;
		for (const auto &one : render::RendererAccess::State(renderer)->GraphResources.Targets)
			if (one.Pipeline == profile && one.Resource == Name(resource)) textures.push_back(one.Texture);
		return textures;
	};
	const auto sky = held("environment-sky");
	REQUIRE_FALSE(sky.empty());

	// A late post setting: the baked sky stays.
	REQUIRE(renderer.SetPipelineDocument(profile, frame("set \"precision\" \"float11\" \"bloom\"\n"), &none));
	CHECK(held("environment-sky") == sky);
	CHECK(held("ssao").empty());
	draw();
	CHECK(held("environment-sky") == sky);

	// Another profile of the same text starts with nothing.
	REQUIRE(renderer.RemovePipeline(profile));
	CHECK(held("environment-sky").empty());
}

TEST_CASE("graph images are held to a size and to a total", "[render][hostile]") {
	using State = render::RendererAccess::Impl;
	constexpr uint64_t ONE = State::MAX_GRAPH_IMAGE_BYTES, ALL = State::MAX_GRAPH_IMAGE_TOTAL_BYTES;
	constexpr auto HALF = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
	const auto admits = [](SDL_GPUTextureFormat format, uint32_t width, uint32_t height, uint64_t held) {
		return State::AdmitsGraphImage(Name("sized"), format, width, height, held);
	};
	// An 8K view at the widest format, and every image at the limit itself.
	CHECK(admits(SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT, 7680, 4320, 0));
	CHECK(admits(HALF, 16384, 8192, 0));
	CHECK(admits(HALF, 16384, 8192, ALL - ONE));
	CHECK_FALSE(admits(HALF, 16384, 8192, ALL - ONE + 1));
	CHECK_FALSE(admits(HALF, 16384, 8193, 0));
	CHECK_FALSE(admits(SDL_GPU_TEXTUREFORMAT_R8_UNORM, 16385, 1, 0));
	// More bytes than 32 bits count.
	CHECK_FALSE(admits(SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT, 16384, 16384, 0));
	CHECK_FALSE(admits(SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT, UINT32_MAX, UINT32_MAX, 0));
}

TEST_CASE("a frame goes on without an image too large to hold", "[render][hostile][gpu][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	render::Renderer &renderer = fixture.Render;
	const Name profile("graph-image-limit");
	const graph::PipelineSet none;
	// 4 GiB for `huge`, from one line of text.
	const auto installed = renderer.SetPipelineDocument(
		profile,
		Parse(R"(resource "lit" colour RGBA8
resource "huge" colour RGBA32F size=16384x16384
resource "small" colour RGBA8
node "fill" "raster" view
writes "lit" "colour"
set "source" "#version 450\nlayout(location = 0) in vec2 inUv;\nlayout(location = 0) out vec4 outColour;\nvoid main() { outColour = vec4(0.5, 0.25, 0.125, 1.0); }\n"
node "grow" "hsv" view
reads "lit" "source"
writes "huge" "colour"
node "keep" "hsv" view
reads "lit" "source"
writes "small" "colour"
)"),
		&none
	);
	INFO((installed ? std::string() : render::FormatPipelineFailure(*installed.Failure)));
	REQUIRE(installed);

	render::SceneTarget target{SIZE, SIZE};
	render::View view;
	view.World = 2803;
	view.WorldName = Name("graph-image-limit-world");
	view.Pipeline = profile;
	view.Target = &target;
	for (int frame = 0; frame < 3; ++frame) {
		render::OverlayImage overlay;
		view.Damage.Scene = true;
		(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
	}
	for (const auto &one : render::RendererAccess::State(renderer)->GraphResources.Targets)
		if (one.Resource == Name("huge")) CHECK(one.Texture == nullptr);
	const CapturedImage small =
		CaptureResource(renderer, Name("small"), view.Slot, SIZE, SIZE, ImageFormat::Rgba8Unorm);
	CHECK(std::abs(static_cast<int>(small.Bytes[1]) - 64) <= 2);
}
