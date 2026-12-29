// A choice of upscaler laid over any frame.

#include "../RenderFixture.hpp"

#include <engine/graph/FrameLayers.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/presentation/UpscaledFrame.hpp>
#include <engine/render/presentation/WorldFrame.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.upscaledframe")
TEST_DEPENDS("engine.render.worldframe")
TEST_DEPENDS("engine.scene.upscale-options")

using engine::core::Name;
using namespace engine;
using namespace engine::render;

namespace {
	graph::RenderGraph
	Built(const graph::PipelineDocument &document, const graph::PipelineSet *library = nullptr) {
		graph::RegisterRenderNodeKinds();
		graph::RenderGraph built;
		graph::PipelineDocumentError refused;
		const auto status = graph::ReplayDocument(document, library, built, refused);
		INFO(refused.Reason);
		REQUIRE(status == graph::PipelineDocumentStatus::Ok);
		return built;
	}

	std::vector<const graph::Node *> Kinds(const graph::RenderGraph &built, const char *kind) {
		std::vector<const graph::Node *> found;
		for (uint32_t value = 1; value <= built.Count(); ++value)
			if (const graph::Node *node = built.Find({value}); node->Enabled && node->Kind == Name(kind))
				found.push_back(node);
		return found;
	}

	// The name of what a node reads or writes through a port.
	std::string At(const graph::RenderGraph &built, const graph::Node &node, const char *port, bool written) {
		const auto &ports = written ? node.WritePorts : node.ReadPorts;
		const auto &resources = written ? node.Writes : node.Reads;
		for (size_t index = 0; index < ports.size(); ++index)
			if (ports[index] == Name(port))
				return std::string(built.FindResourceDesc(resources[index])->Name.Text());
		return {};
	}

	std::string Setting(const graph::Node &node, const char *key) {
		const std::string *held = node.Parameter(Name(key));
		return held == nullptr ? std::string{} : *held;
	}

	scene::UpscaleOptions Asked(scene::Upscaler method, float scale = 0.0f, int32_t lines = 0) {
		scene::UpscaleOptions options;
		options.Method = method;
		options.RenderScale = scale;
		options.TargetLines = lines;
		return scene::FittedUpscaleOptions(options);
	}

	graph::PipelineDocument Read(const std::string &text) {
		graph::PipelineDocument document;
		Name offender;
		const auto status = graph::Read(text, document, offender);
		INFO(offender.Text());
		REQUIRE(status == graph::PipelineDocumentStatus::Ok);
		return document;
	}
}

TEST_CASE("a picture is built up to the lines asked for in the shape of its output", "[render][upscale]") {
	CHECK(UpscaledSizeOf(1920, 1080, 0) == UpscaledSize{1920, 1080});
	CHECK(UpscaledSizeOf(1920, 1080, 1080) == UpscaledSize{1920, 1080});
	CHECK(UpscaledSizeOf(1920, 1080, 2160) == UpscaledSize{3840, 2160});
	CHECK(UpscaledSizeOf(1920, 1080, 720) == UpscaledSize{1280, 720});
	CHECK(UpscaledSizeOf(3440, 1440, 1080) == UpscaledSize{2580, 1080});
	// A strip of a window would be a picture no device holds.
	const UpscaledSize strip = UpscaledSizeOf(4000, 100, 2160);
	CHECK(strip.Width == 16384);
	CHECK(strip.Height == 410);
	CHECK(UpscaledSizeOf(64, 64, 2160) == UpscaledSize{512, 512});
	CHECK(UpscaledSizeOf(0, 0, 1440) == UpscaledSize{0, 0});
}

TEST_CASE("every frame of the engine takes every upscaler", "[render][pipeline][upscale]") {
	graph::RegisterRenderNodeKinds();
	const Renderer renderer;
	for (const Name name : graph::BuiltinFrames()) {
		const graph::PipelineDocument &frame = *graph::BuiltinFrame(name);
		const graph::RenderGraph plain = Built(frame);
		const bool had = !Kinds(plain, "upscale").empty();
		for (const scene::UpscaleOptions &options :
			 {Asked(scene::Upscaler::None, 0.0f, 1440),
			  Asked(scene::Upscaler::Temporal, 0.5f),
			  Asked(scene::Upscaler::FSR1),
			  Asked(scene::Upscaler::FSR2, 1.0f)}) {
			INFO(name.Text() << " with " << scene::NameOf(options.Method));
			std::string why;
			const auto made = UpscaledDocument(frame, options, why);
			INFO(why);
			REQUIRE(made);
			// Read back as a saved one is.
			const graph::PipelineDocument again = Read(graph::Write(*made));
			const auto checked = renderer.ValidatePipelineDocument(again);
			INFO((checked ? std::string{} : checked.Failure->Reason));
			CHECK(checked);

			const graph::RenderGraph built = Built(again);
			const auto upscalers = Kinds(built, "upscale");
			REQUIRE(upscalers.size() == 1);
			const graph::Node &upscaler = *upscalers.front();
			CHECK(Setting(upscaler, "method") == Describe(MethodOf(options.Method)));
			CHECK(std::stof(Setting(upscaler, "scale")) == options.RenderScale);
			CHECK(Setting(upscaler, "sharpness") == "0.2");
			CHECK(Kinds(built, "velocity").size() <= 1);
			if (had) CHECK(built.Count() == plain.Count());

			// Nothing of the lens sees the picture before it is built up.
			const std::string small = At(built, upscaler, "source", false);
			const std::string large = At(built, upscaler, "colour", true);
			CHECK(small != large);
			bool read = false;
			for (const char *lens : {"shader-lenses", "bloom", "tonemap"})
				for (const graph::Node *node : Kinds(built, lens)) {
					const std::string image =
						At(built, *node, "colour", false) + At(built, *node, "source", false);
					CHECK(image != small);
					read = read || image == large;
				}
			CHECK(read);
			// Its layers still say what each of them takes.
			CHECK(graph::LayersOf(again).size() >= graph::LayersOf(frame).size());
		}
	}

	// The default frame becomes the one that is wired by hand.
	std::string why;
	const auto made =
		UpscaledDocument(*graph::BuiltinFrame(Name("Default PBR")), Asked(scene::Upscaler::FSR2), why);
	REQUIRE(made);
	const graph::RenderGraph laid = Built(*made),
							 wired = Built(*graph::BuiltinFrame(Name("Raster Upscaled")));
	CHECK(laid.Count() == wired.Count());
	const graph::Node &one = *Kinds(laid, "upscale").front(), &other = *Kinds(wired, "upscale").front();
	for (const char *port : {"source", "depth", "velocity", "opaque", "mark"}) {
		INFO(port);
		CHECK(At(laid, one, port, false) == At(wired, other, port, false));
		CHECK_FALSE(At(laid, one, port, false).empty());
	}
	// Nothing to do is nothing done.
	const auto same =
		UpscaledDocument(*graph::BuiltinFrame(Name("Default PBR")), Asked(scene::Upscaler::None), why);
	REQUIRE(same);
	CHECK(graph::Write(*same) == graph::Write(*graph::BuiltinFrame(Name("Default PBR"))));
}

TEST_CASE("a game's own frame is upscaled where its light is finished", "[render][pipeline][upscale]") {
	graph::RegisterRenderNodeKinds();
	const Renderer renderer;
	std::string why;
	const auto check = [&](const graph::PipelineDocument &frame, const graph::PipelineSet *library) {
		const auto made = UpscaledDocument(frame, Asked(scene::Upscaler::FSR2, 0.5f), why, library);
		INFO(why);
		REQUIRE(made);
		const auto checked = renderer.ValidatePipelineDocument(*made, library);
		INFO((checked ? std::string{} : checked.Failure->Reason));
		CHECK(checked);
		return Built(*made, library);
	};
	const std::string plain = graph::Write(graph::DefaultPbrDocument());

	// An effect the game put over the world, and names that are taken.
	std::string text = plain;
	const auto replaced = [](std::string from, std::string_view was, std::string_view now) {
		const size_t at = from.find(was);
		INFO(was);
		REQUIRE(at != std::string::npos);
		return from.replace(at, was.size(), now);
	};
	text = replaced(text, "\"volume-lit\" \"wormholed\"", "\"volume-lit\" \"upscale\"");
	text = replaced(
		text,
		"layer \"post\" \"wormholed\"",
		"node \"upscaled\" \"blur\" view\nreads \"wormholed\" \"source\"\nwrites \"upscale\" \"colour\"\n"
		"layer \"post\" \"upscale\""
	);
	text = replaced(
		text,
		"reads \"wormholed\" \"colour\"\nreads \"linear-depth\"",
		"reads \"upscale\" \"colour\"\nreads \"linear-depth\""
	);
	graph::RenderGraph built = check(Read(text), nullptr);
	REQUIRE(Kinds(built, "upscale").size() == 1);
	CHECK(At(built, *Kinds(built, "upscale").front(), "source", false) == "upscale");
	CHECK(At(built, *Kinds(built, "upscale").front(), "opaque", false) == "volume-lit");

	// One that has the node switched off gets it back, and keeps its wiring.
	built = check(
		Read(graph::Write(*graph::BuiltinFrame(Name("Raster Upscaled"))) + "enable \"upscale\" no\n"), nullptr
	);
	CHECK(Kinds(built, "upscale").size() == 1);

	// Inside a subgraph of the game's, its own is the one that is set.
	graph::PipelineSet library;
	REQUIRE(library.Set(Name("game.upscale"), *graph::BuiltinSubgraph(Name("engine.upscale"))));
	std::string nested = plain;
	const size_t post = nested.find("layer \"post\"");
	REQUIRE(post != std::string::npos);
	nested.insert(
		post,
		"node \"small\" \"composite\" view\nset \"graph\" \"game.upscale\"\nreads \"wormholed\" \"colour\"\n"
		"reads \"depth\"\nreads \"ordered-entities\"\nreads \"lod-instances\"\nwrites \"large\" \"result\"\n"
	);
	nested = replaced(nested, "\"volume-lit\" \"wormholed\"", "\"volume-lit\" \"large\"");
	nested = replaced(nested, "layer \"post\" \"wormholed\"", "layer \"post\" \"large\"");
	nested = replaced(
		nested,
		"reads \"wormholed\" \"colour\"\nreads \"linear-depth\"",
		"reads \"large\" \"colour\"\nreads \"linear-depth\""
	);
	built = check(Read(nested), &library);
	REQUIRE(Kinds(built, "upscale").size() == 1);
	CHECK(Setting(*Kinds(built, "upscale").front(), "method") == "fsr2");
	CHECK(Setting(*Kinds(built, "upscale").front(), "scale") == "0.5");

	// And where it cannot be done, it says why.
	CHECK_FALSE(UpscaledDocument(graph::DefaultForwardTierCDocument(), Asked(scene::Upscaler::FSR2), why));
	CHECK(why.find("tone map") != std::string::npos);
	why.clear();
	CHECK_FALSE(
		UpscaledDocument(*graph::BuiltinSubgraph(Name("engine.image")), Asked(scene::Upscaler::FSR2), why)
	);
	CHECK_FALSE(why.empty());
}

TEST_CASE("an upscaled world keeps the key of its frame", "[render][pipeline][upscale]") {
	Renderer renderer;
	const graph::PipelineSet none;
	const Name profile("Default PBR"), key("Default PBR#5");
	const auto upscales = [&] {
		const auto graph = renderer.DescribePipeline(key, 640, 360);
		REQUIRE(graph);
		return Kinds(graph->Graph, "upscale").size();
	};
	CHECK(InstallWorldFrame(none, renderer, 5, {profile, {}, {}}) == key);
	const auto plain = renderer.ResolvePipelineIdentity(key);
	CHECK(upscales() == 0);
	// Without a device nothing upscales, and the target still stands.
	const WorldFrame asked{profile, {}, Asked(scene::Upscaler::FSR2, 0.5f, 1440)};
	CHECK(asked != WorldFrame{profile, {}, {}});
	CHECK(InstallWorldFrame(none, renderer, 5, asked) == key);
	CHECK(upscales() == 1);
	CHECK(renderer.Pipelines().size() == 1);
	CHECK(renderer.ResolvePipelineIdentity(key)->Revision != plain->Revision);
	CHECK(InstallWorldFrame(none, renderer, 5, {profile, {}, {}}) == key);
	CHECK(upscales() == 0);

	// A frame that cannot take one is drawn as it is.
	graph::PipelineSet own;
	REQUIRE(own.Set(Name("flat"), graph::DefaultForwardTierCDocument()));
	CHECK(InstallWorldFrame(own, renderer, 6, {Name("flat"), {}, asked.Upscale}) == Name("flat#6"));
	// Rays keep theirs too.
	CHECK(
		InstallWorldFrame(none, renderer, 7, {profile, scene::RaytraceOptions{}, asked.Upscale}) ==
		Name("RaytraceOptions#7")
	);
}

TEST_CASE("a device draws the frame with the upscaler it was asked for", "[render][gpu][upscale][.]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	const graph::PipelineSet none;
	const Name profile("Default PBR"), key("Default PBR#5");
	for (const scene::Upscaler upscaler :
		 {scene::Upscaler::Temporal, scene::Upscaler::FSR1, scene::Upscaler::FSR2}) {
		INFO(scene::NameOf(upscaler));
		const UpscaleAnswer answer = UpscaleHere(fixture.Render, Asked(upscaler));
		CHECK(answer.Options.Method == upscaler);
		CHECK(answer.Reason.empty());
		REQUIRE(InstallWorldFrame(none, fixture.Render, 5, {profile, {}, Asked(upscaler)}) == key);
		const auto graph = fixture.Render.DescribePipeline(key, 640, 360);
		REQUIRE(graph);
		REQUIRE(Kinds(graph->Graph, "upscale").size() == 1);
		CHECK(Setting(*Kinds(graph->Graph, "upscale").front(), "method") == Describe(MethodOf(upscaler)));
	}
}
