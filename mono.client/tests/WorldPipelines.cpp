// The join from a world's saved render documents to the renderer's compiled
// runtime cache.

#include <engine/core/Paths.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/Recursion.hpp>
#include <engine/graph/SubgraphAssets.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/pipeline/Capabilities.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/RenderingProfile.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <client/Client.hpp>
#include <client/Scene.hpp>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <string>
#include <tuple>
#include <vector>

TEST_SUITE_ID("client.scene.worldpipelines")
TEST_DEPENDS("engine.graph.pipelinedocument")
TEST_DEPENDS("engine.render.passes")

using engine::core::Name;
using engine::graph::PipelineSet;
using engine::render::Renderer;

TEST_CASE("texture budget command-line values stay explicit and bounded", "[client][options]") {
	constexpr size_t MEBIBYTE = 1024u * 1024u;
	CHECK(client::Options::TextureBudgetBytesForMiB(1) == 1 * MEBIBYTE);
	CHECK(client::Options::TextureBudgetBytesForMiB(9216) == 9216 * MEBIBYTE);
	CHECK_FALSE(client::Options::TextureBudgetBytesForMiB(0));
	CHECK_FALSE(client::Options::TextureBudgetBytesForMiB(-1));
	CHECK_FALSE(client::Options::TextureBudgetBytesForMiB(std::numeric_limits<int64_t>::max()));
}

TEST_CASE("the client streams texture mips by default inside the default table", "[client][options]") {
	const client::Options options;
	CHECK(options.TextureStreamingBytes > 0);
	CHECK(options.TextureStreamingBytes < 512u * 1024u * 1024u);
	CHECK(options.TextureStreamingUploadBytes > 0);
}

namespace {
	struct TemporaryPipelineFile {
		std::filesystem::path Path;

		explicit TemporaryPipelineFile(std::string_view text) {
			Path =
				std::filesystem::temp_directory_path() /
				("atomic-render-pipeline-" +
				 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".pipeline");
			std::ofstream output(Path, std::ios::binary);
			output << text;
		}

		~TemporaryPipelineFile() {
			std::error_code error;
			std::filesystem::remove(Path, error);
		}
	};
}

TEST_CASE("a command-line pipeline selects a parsed demo profile", "[client][pipeline]") {
	const std::filesystem::path path = engine::core::Paths::Base().parent_path() /
									   "assets/examples/RenderFeaturesDemo/RenderFeatures.pipeline";
	PipelineSet profiles;
	Name selected;
	std::string error;

	REQUIRE(client::LoadRenderPipelineFile(path, profiles, selected, error));
	CHECK(error.empty());
	CHECK(selected == Name(client::COMMAND_LINE_RENDER_PIPELINE));
	REQUIRE(profiles.Find(selected) != nullptr);

	Renderer renderer;
	CHECK(
		client::InstallRenderingProfiles(profiles, renderer, 2, selected) ==
		Name("Command Line Render Pipeline#2")
	);
}

TEST_CASE(
	"a command-line set brings a frame and the subgraph two of its effects share", "[client][pipeline]"
) {
	const std::filesystem::path path = engine::core::Paths::Base().parent_path() /
									   "assets/examples/RenderGraphStation/RenderGraphStation.pipeline";
	const Name frame(client::COMMAND_LINE_RENDER_PIPELINE);
	const Name halo("station.halo");
	PipelineSet profiles;
	REQUIRE(profiles.Set(Name("before"), engine::graph::DefaultPbrDocument()));
	Name selected;
	std::string error;

	REQUIRE(client::LoadRenderPipelineFile(path, profiles, selected, error));
	CHECK(selected == frame);
	CHECK(profiles.Count() == 3);
	CHECK(profiles.Find(Name("before")) != nullptr);
	CHECK(profiles.Find(Name("main")) == nullptr);
	REQUIRE(profiles.Find(frame) != nullptr);
	REQUIRE(profiles.Find(halo) != nullptr);

	std::vector<Name> halos;
	for (const engine::graph::SubgraphInstance &instance :
		 engine::graph::InstancesIn(profiles, frame, *profiles.Find(frame)))
		if (instance.Graph == halo) halos.push_back(instance.Path);
	CHECK(halos == std::vector<Name>{Name("near-halo"), Name("far-halo")});
	// Neither names a picture: their place in a layer wires them, one after the other.
	engine::graph::RenderGraph station;
	engine::graph::PipelineDocumentError fault;
	REQUIRE(
		engine::graph::Build(*profiles.Find(frame), &profiles, station, fault) ==
		engine::graph::PipelineDocumentStatus::Ok
	);
	const auto first = [&](const char *node, bool written) {
		for (uint32_t index = 1; index <= station.Count(); ++index)
			if (const engine::graph::Node &held = *station.Find({index}); held.Name == Name(node))
				return station.FindResourceDesc((written ? held.Writes : held.Reads).front())->Name;
		return Name();
	};
	CHECK(first("pick", false) == Name("wormholed"));
	CHECK(first("add-back", true).IsValid());
	CHECK(first("far-halo/pick", false) == first("add-back", true));
	Renderer renderer;
	CHECK(client::InstallRenderingProfiles(profiles, renderer, 2, selected).IsValid());

	// A frame beside the one named main is there for its inner views.
	PipelineSet hall;
	REQUIRE(
		client::LoadRenderPipelineFile(
			path.parent_path().parent_path() / "RecursionHall/RecursionHall.pipeline", hall, selected, error
		)
	);
	CHECK(selected == frame);
	CHECK(hall.Find(Name("feed")) != nullptr);
	engine::graph::RenderGraph drawn;
	REQUIRE(
		engine::graph::Build(*hall.Find(frame), &hall, drawn, fault) ==
		engine::graph::PipelineDocumentStatus::Ok
	);
	const engine::graph::FrameRecursion recursion = engine::graph::RecursionOf(drawn);
	const auto of = [&](engine::graph::RecursionSource source) { return recursion[size_t(source)]; };
	CHECK(of(engine::graph::RecursionSource::Mirror).Depth == 3);
	CHECK(of(engine::graph::RecursionSource::Mirror).Pixels == 1'500'000);
	CHECK(of(engine::graph::RecursionSource::Camera).Graph == Name("feed"));
	selected = frame;

	// A refused set leaves what the caller had.
	const auto refuses = [&](std::string_view text, std::string_view reason) {
		const TemporaryPipelineFile file(text);
		selected = Name("previous");
		CHECK_FALSE(client::LoadRenderPipelineFile(file.Path, profiles, selected, error));
		INFO(error);
		CHECK(error.find(reason) != std::string::npos);
		CHECK(selected == Name("previous"));
		CHECK(profiles.Count() == 3);
	};
	refuses("renderpipelines 4\n", "no frame");
	refuses("renderpipelines 4\npipeline \"a\"\npipeline \"b\"\n", "several frames");
	refuses(
		"renderpipelines 4\npipeline \"main\"\nnode \"x\" \"composite\" view\nset \"graph\" \"gone\"\n",
		"gone"
	);
}

TEST_CASE("a malformed command-line pipeline refuses before client startup", "[client][pipeline]") {
	const TemporaryPipelineFile malformed("renderpipeline 3\nnode broken\n");
	PipelineSet profiles;
	Name selected("previous");
	std::string error;

	CHECK_FALSE(client::LoadRenderPipelineFile(malformed.Path, profiles, selected, error));
	CHECK(error.starts_with("line 2: "));
	CHECK(profiles.Count() == 0);
	CHECK(selected == Name("previous"));

	client::Options options;
	options.RenderPipelineFile = malformed.Path;
	client::Client client;
	CHECK_FALSE(client.Initialise(options));
}

TEST_CASE("a game keeps its embedded rendering profiles", "[client][pipeline]") {
	client::Options options;
	options.GameFile = "game.agame";
	options.RenderPipelineFile = "demo.pipeline";
	client::Client client;

	CHECK_FALSE(client.Initialise(options));
}

TEST_CASE("universe profiles are qualified, selected, and replaced", "[client][pipeline]") {
	PipelineSet first;
	REQUIRE(first.Set(Name("main"), engine::graph::DefaultPbrDocument()));
	REQUIRE(first.Set(Name("reflection"), engine::graph::DefaultPbrDocument()));

	Renderer renderer;
	CHECK(client::InstallRenderingProfiles(first, renderer, 17, Name("reflection")) == Name("reflection#17"));
	CHECK(renderer.Pipelines() == std::vector<Name>{Name("reflection#17")});

	PipelineSet replacement;
	REQUIRE(replacement.Set(Name("cinematic"), engine::graph::DefaultPbrDocument()));

	CHECK(
		client::InstallRenderingProfiles(replacement, renderer, 17, Name("cinematic")) == Name("cinematic#17")
	);
	CHECK(renderer.Pipelines() == std::vector<Name>{Name("cinematic#17")});
}

TEST_CASE("worlds with the same authored name keep separate runtime keys", "[client][pipeline]") {
	PipelineSet pipelines;
	REQUIRE(pipelines.Set(Name("main"), engine::graph::DefaultPbrDocument()));

	Renderer renderer;
	CHECK(client::InstallRenderingProfiles(pipelines, renderer, 4, Name("main")) == Name("main#4"));
	CHECK(client::InstallRenderingProfiles(pipelines, renderer, 9, Name("main")) == Name("main#9"));
	CHECK(renderer.Pipelines() == std::vector<Name>{Name("main#4"), Name("main#9")});
}

TEST_CASE(
	"a world graph diagnostic resolves only its own qualified pipeline", "[client][pipeline][diagnostic]"
) {
	PipelineSet pipelines;
	REQUIRE(pipelines.Set(Name("main"), engine::graph::DefaultPbrDocument()));
	Renderer renderer;

	REQUIRE(client::InstallRenderingProfiles(pipelines, renderer, 4, Name("main")) == Name("main#4"));
	REQUIRE(client::InstallRenderingProfiles(pipelines, renderer, 9, Name("main")) == Name("main#9"));

	const auto local = renderer.DescribePipeline(engine::render::WorldPipelineKey(Name("main"), 4), 640, 360);
	REQUIRE(local);
	CHECK(local->Pipeline == Name("main#4"));
	CHECK_FALSE(renderer.DescribePipeline(Name("main"), 640, 360));
	CHECK_FALSE(renderer.DescribePipeline(engine::render::WorldPipelineKey(Name("main#9"), 4), 640, 360));

	const auto other = renderer.DescribePipeline(engine::render::WorldPipelineKey(Name("main"), 9), 640, 360);
	REQUIRE(other);
	CHECK(other->Pipeline == Name("main#9"));
}

TEST_CASE("an empty profile library installs the engine default graph", "[client][pipeline]") {
	PipelineSet profiles;
	Renderer renderer;

	CHECK(
		client::InstallRenderingProfiles(profiles, renderer, 3, Name("DefaultPBR")) == Name("DefaultPBR#3")
	);
	CHECK(renderer.Pipelines() == std::vector<Name>{Name("DefaultPBR#3")});
}

TEST_CASE("a built-in frame is picked by name unless the game has its own", "[client][pipeline]") {
	for (const Name name : engine::graph::BuiltinFrames()) {
		INFO(name.Text());
		Renderer renderer;
		const Name key = engine::render::WorldPipelineKey(name, 5);
		CHECK(client::InstallRenderingProfiles({}, renderer, 5, name) == key);
		// The two heaviest bring the frame their render cameras draw with.
		std::set<Name> expected{key};
		if (name == Name("PathTraced") || name == Name("RayTracedQuality"))
			expected.insert(
				engine::render::InnerPipelineKey(
					key, engine::graph::RecursionSource::Camera, Name("RayTracedPerformance")
				)
			);
		const std::vector<Name> installed = renderer.Pipelines();
		CHECK(std::set<Name>(installed.begin(), installed.end()) == expected);
	}

	const Name preset("RayTracedQuality");
	PipelineSet own;
	REQUIRE(own.Set(preset, engine::graph::DefaultPbrDocument()));
	Renderer renderer;
	const Name key = client::InstallRenderingProfiles(own, renderer, 5, preset);
	const auto drawn = renderer.DescribePipeline(key, 640, 360);
	REQUIRE(drawn);
	CHECK(std::ranges::none_of(drawn->Compiled.PerView, [&](const engine::graph::NodeId id) {
		return drawn->Graph.Find(id)->Kind == Name("upscale");
	}));

	client::Options options;
	options.RenderingProfile = Name("NoSuchFrame");
	client::Client client;
	CHECK_FALSE(client.Initialise(options));
}

TEST_CASE(
	"a command line names a frame by its enum member, or as it was once spelled", "[client][pipeline]"
) {
	using engine::world::FrameNameInFile;
	const Name preset = engine::world::FrameName(engine::world::RenderingProfile::RayTracedQuality);
	for (const char *written : {"RayTracedQuality", "Ray Traced Quality"}) {
		INFO(written);
		CHECK(FrameNameInFile(written) == preset);
		PipelineSet profiles;
		Name selected;
		std::string error;
		REQUIRE(client::LoadRenderPipelineFile(written, profiles, selected, error));
		CHECK(selected == Name(client::COMMAND_LINE_RENDER_PIPELINE));
		CHECK(profiles.Find(selected) != nullptr);
	}

	// A name nobody has is refused with all there are, and so is the member for no choice.
	for (const char *written : {"RayTracedQualty", "WorldSetting", ""}) {
		INFO(written);
		PipelineSet profiles;
		Name selected;
		std::string error;
		CHECK_FALSE(client::LoadRenderPipelineFile(written, profiles, selected, error));
		CHECK(error.find(client::FrameChoices()) != std::string::npos);
		CHECK(profiles.Count() == 0);
		CHECK_FALSE(selected.IsValid());
	}
	for (const Name frame : engine::graph::BuiltinFrames())
		CHECK(client::FrameChoices().find(frame.Text()) != std::string::npos);

	// A game's own frame is a choice too, and one that replaces the engine's is listed once.
	PipelineSet own;
	REQUIRE(own.Set(Name("MyFrame"), engine::graph::DefaultPbrDocument()));
	REQUIRE(own.Set(preset, engine::graph::DefaultPbrDocument()));
	CHECK(client::FrameChoices(own) == client::FrameChoices() + ", MyFrame");
}

TEST_CASE("capability tiers fall through with reasons and runnable documents", "[client][pipeline]") {
	engine::render::DeviceCaps caps;
	caps.HasIndirectDraws = true;
	caps.MaxColourTargets = 8;
	caps.Formats = {
		engine::graph::ResourceFormat::RGBA8,
		engine::graph::ResourceFormat::RGBA8_SRGB,
		engine::graph::ResourceFormat::RGB10A2,
		engine::graph::ResourceFormat::RGBA16F,
		engine::graph::ResourceFormat::RG16F,
		engine::graph::ResourceFormat::R32F,
		engine::graph::ResourceFormat::D24S8,
		engine::graph::ResourceFormat::D32F,
	};
	const engine::render::PipelineTierDecision decision = engine::render::ChooseDefaultPipeline(caps);
	CHECK(decision.Tier == engine::render::DefaultPipelineTier::B);
	REQUIRE(decision.Fallthrough.size() == 1);
	CHECK(decision.Fallthrough.front().Cause.Status == engine::render::CapabilityStatus::MissingCompute);

	for (const auto &[document, expected, omitted] : {
			 std::tuple{engine::graph::DefaultPbrTierBDocument(), Name("deferred-lighting"), Name("ssao")},
			 std::tuple{engine::graph::DefaultForwardTierCDocument(), Name("forward"), Name("gbuffer")},
		 }) {
		engine::graph::RenderGraph graph;
		Name offender;
		REQUIRE(engine::graph::Build(document, graph, offender) == engine::graph::PipelineDocumentStatus::Ok);
		bool foundExpected = false;
		bool foundOmitted = false;
		for (uint32_t value = 1; value <= graph.Count(); value++) {
			const engine::graph::Node *node = graph.Find(engine::graph::NodeId{value});
			foundExpected = foundExpected || (node != nullptr && node->Kind == expected);
			foundOmitted = foundOmitted || (node != nullptr && node->Kind == omitted);
		}
		CHECK(foundExpected);
		CHECK_FALSE(foundOmitted);
	}
}

TEST_CASE("a missing selection falls back to DefaultPBR", "[client][pipeline]") {
	PipelineSet profiles;
	REQUIRE(profiles.Set(Name("Cinematic"), engine::graph::DefaultPbrDocument()));
	REQUIRE(profiles.Set(Name("DefaultPBR"), engine::graph::DefaultPbrDocument()));
	Renderer renderer;

	CHECK(client::InstallRenderingProfiles(profiles, renderer, 12, Name("Missing")) == Name("DefaultPBR#12"));
	// The engine's own frames need no place in the set, and a set may replace one.
	CHECK(
		client::InstallRenderingProfiles(profiles, renderer, 12, Name("Default2D")) == Name("Default2D#12")
	);
	REQUIRE(profiles.Set(Name("Default2D"), engine::graph::DefaultForwardTierCDocument()));
	CHECK(
		client::InstallRenderingProfiles(profiles, renderer, 12, Name("Default2D")) == Name("Default2D#12")
	);
	CHECK(renderer.Pipelines() == std::vector<Name>{Name("Default2D#12")});
	const auto described = renderer.DescribePipeline(Name("Default2D#12"), 64, 64);
	REQUIRE(described);
	bool forward = false;
	for (uint32_t value = 1; value <= described->Graph.Count(); ++value)
		forward = forward || described->Graph.Find({value})->Kind == Name("forward");
	CHECK(forward);
	// A set without the usual name draws its own frame before the engine's.
	PipelineSet own;
	REQUIRE(own.Set(Name("Cinematic"), engine::graph::DefaultPbrDocument()));
	CHECK(client::InstallRenderingProfiles(own, renderer, 13, Name("DefaultPBR")) == Name("Cinematic#13"));
}

TEST_CASE("a subgraph in the set is a part of its frames and never one itself", "[client][pipeline]") {
	PipelineSet profiles;
	engine::graph::PipelineDocument post;
	engine::graph::PipelineDocumentError error;
	REQUIRE(
		engine::graph::Read(
			"renderpipeline 4\nresource \"colour\" colour RGBA16F\nresource \"linear-depth\" colour R32F\n"
			"resource \"depth\" depth D24S8\ninput \"colour\"\ninput \"linear-depth\" optional\n"
			"input \"depth\" optional\noutput \"result\"\nresource \"result\" colour RGBA8_SRGB\n"
			"node \"tonemap\" view\nreads \"colour\" \"colour\"\nwrites \"result\" \"colour\"\n",
			post,
			error
		) == engine::graph::PipelineDocumentStatus::Ok
	);
	REQUIRE(profiles.Set(Name("engine.image"), post));
	REQUIRE(profiles.Set(Name("main"), engine::graph::DefaultPbrDocument()));

	Renderer renderer;
	CHECK(client::InstallRenderingProfiles(profiles, renderer, 5, Name("engine.image")) == Name("main#5"));
	const auto installed = renderer.DescribePipeline(Name("main#5"), 640, 480);
	REQUIRE(installed.has_value());
	for (uint32_t value = 1; value <= installed->Graph.Count(); ++value)
		CHECK(installed->Graph.Find(engine::graph::NodeId{value})->Kind != Name("bloom"));
}

namespace {
	// The default document with a `raytrace` node inserted after the linear
	// depth it reads. Its storage target matches the compute node contract, so
	// this checks profile installation can admit the built-in screen-space pass.
	engine::graph::PipelineDocument RaytracedDocument() {
		using engine::graph::Edit;
		using engine::graph::EditKind;

		const engine::graph::PipelineDocument stock =
			engine::graph::FlatDocument(engine::graph::DefaultPbrDocument());

		engine::graph::PipelineDocument document;
		const auto record = [&document](Edit edit) { document.Record(std::move(edit)); };

		// Replayed rather than appended, because a `Reads` edit binds to the
		// node above it and the document ends with the frame-scoped tail - a
		// raytrace node recorded after `present` fails scheduling before the
		// backend ever sees its kind, which is the wrong refusal to pin.
		bool inserted = false;
		for (const Edit &edit : stock.Edits()) {
			record(edit);

			const bool linearDepthWritten =
				edit.Kind == EditKind::Writes && edit.Target == Name("linear-depth");
			if (!inserted && linearDepthWritten) {
				inserted = true;

				Edit traced;
				traced.Kind = EditKind::AddResource;
				traced.Name = Name("traced");
				traced.Resource = engine::graph::ResourceKind::Storage;
				traced.Format = engine::graph::ResourceFormat::RGBA16F;
				record(std::move(traced));

				Edit node;
				node.Kind = EditKind::AddNode;
				node.Name = Name("raytrace");
				node.NodeKind = Name("raytrace");
				node.Scope = engine::graph::NodeScope::View;
				record(std::move(node));

				const auto touches = [&record](EditKind kind, const char *target, const char *port) {
					Edit edit;
					edit.Kind = kind;
					edit.Target = Name(target);
					edit.Key = Name(port);
					record(std::move(edit));
				};
				touches(EditKind::Reads, "linear-depth", "depth");
				touches(EditKind::Reads, "normal", "normal");
				touches(EditKind::Reads, "material", "material");
				touches(EditKind::Writes, "traced", "reflection");
			}
		}
		REQUIRE(inserted);

		return document;
	}
}

TEST_CASE("a raytrace node installs through the screen-space compute backend", "[client][pipeline]") {
	const engine::graph::PipelineDocument document = RaytracedDocument();

	// The document is legal and its kind has a compute handler. Device-free
	// installation proves saved profiles no longer fall back because the handler
	// table lacks the node.
	engine::graph::RenderGraph graph;
	Name offender;
	REQUIRE(engine::graph::Build(document, graph, offender) == engine::graph::PipelineDocumentStatus::Ok);

	Renderer renderer;
	CHECK(renderer.SetPipeline(Name("raytraced"), graph));
	CHECK(renderer.Pipelines() == std::vector<Name>{Name("raytraced")});

	// A selected saved profile keeps its authored screen-space tracing pass.
	PipelineSet profiles;
	REQUIRE(profiles.Set(Name("Raytraced"), document));
	REQUIRE(profiles.Set(Name("DefaultPBR"), engine::graph::DefaultPbrDocument()));

	CHECK(client::InstallRenderingProfiles(profiles, renderer, 7, Name("Raytraced")) == Name("Raytraced#7"));
	CHECK(renderer.Pipelines() == std::vector<Name>{Name("Raytraced#7"), Name("raytraced")});
}
