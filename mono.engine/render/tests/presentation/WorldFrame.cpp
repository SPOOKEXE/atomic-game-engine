// Which frame a world is drawn with, and the frame `RaytraceOptions` become.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/presentation/WorldFrame.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/PlayerGraphics.hpp>
#include <engine/scene/environment/RenderingFallback.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.worldframe")
TEST_DEPENDS("engine.graph.pipelinedocument")
TEST_DEPENDS("engine.scene.raytrace-options")

using engine::core::Name;
using namespace engine;
using namespace engine::render;

namespace {
	graph::RenderGraph Built(const graph::PipelineDocument &document) {
		graph::RegisterRenderNodeKinds();
		graph::RenderGraph built;
		Name offender;
		const auto status = graph::Build(document, built, offender);
		INFO(graph::Describe(status) << " " << offender.Text());
		REQUIRE(status == graph::PipelineDocumentStatus::Ok);
		return built;
	}

	const graph::Node &NodeOf(const graph::RenderGraph &built, const char *kind) {
		const graph::Node *found = nullptr;
		for (uint32_t value = 1; value <= built.Count(); ++value)
			if (built.Find({value})->Kind == Name(kind)) found = built.Find({value});
		INFO(kind);
		REQUIRE(found != nullptr);
		return *found;
	}

	void CheckSettings(
		const graph::Node &node, const std::vector<std::pair<const char *, std::string>> &expected
	) {
		for (const auto &[key, value] : expected) {
			INFO(key);
			const std::string *held = node.Parameter(Name(key));
			REQUIRE(held != nullptr);
			CHECK(*held == value);
		}
	}
}

TEST_CASE(
	"raytrace options left alone are the engine's quality frame at full size", "[render][pipeline][raytrace]"
) {
	const graph::RenderGraph own = Built(*graph::BuiltinFrame(Name("RayTracedQuality")));
	const graph::RenderGraph asked = Built(RaytraceDocument({}));
	const graph::Node &rays = NodeOf(own, "ray-trace"), &wanted = NodeOf(asked, "ray-trace");
	CheckSettings(
		wanted,
		{{"shadows", "full"},
		 {"indirect", "half"},
		 {"reflections", "full"},
		 {"refraction", "full"},
		 {"bounces", "4"},
		 {"history", "32"},
		 {"blur", "5"},
		 {"sun-size", "0.53"},
		 {"most-triangles", "1048576"}}
	);
	for (const char *key : {"shadows", "indirect", "reflections", "bounces"}) {
		INFO(key);
		REQUIRE(rays.Parameter(Name(key)) != nullptr);
		CHECK(*rays.Parameter(Name(key)) == *wanted.Parameter(Name(key)));
	}
	CheckSettings(NodeOf(asked, "upscale"), {{"method", "none"}});
	CHECK(own.Count() == asked.Count());
}

TEST_CASE("each raytrace option reaches the node that reads it", "[render][pipeline][raytrace]") {
	scene::RaytraceOptions options;
	options.Shadows = scene::RaytraceResolution::Off;
	options.ShadowRays = 2;
	options.GlobalIllumination = scene::RaytraceResolution::Quarter;
	options.IndirectRays = 3;
	options.Reflections = scene::RaytraceResolution::Half;
	options.ReflectionRays = 4;
	options.Refraction = scene::RaytraceResolution::Off;
	options.RefractionRays = 5;
	options.OcclusionOnly = true;
	options.LightCache = false;
	options.OcclusionDistance = 7.5f;
	options.Bounces = 6;
	options.BounceSteps = 384;
	options.ReflectionRoughness = 0.25f;
	options.SunSize = 4.0f;
	options.MaxDistance = 500.0f;
	options.RestDistance = 50.0f;
	options.Detail = 2.0f;
	options.MaxTriangles = 131'072;
	options.BrightestRay = 8.0f;
	options.HistoryFrames = 64;
	options.DenoisePasses = 3;
	options.ResolutionScale = 0.5f;
	options.Upscaler = scene::RaytraceUpscaler::Temporal;
	options.Sharpness = 0.0f;
	const std::vector<std::pair<const char *, std::string>> shared{
		{"refraction", "off"},
		{"refraction-rays", "5"},
		{"sun-size", "4"},
		{"distance", "500"},
		{"rest-distance", "50"},
		{"far-detail", "2"},
		{"brightest-ray", "8"},
		{"most-triangles", "131072"},
		{"history", "64"},
		{"blur", "3"},
		{"light-cache", "off"},
	};
	const graph::RenderGraph hybrid = Built(RaytraceDocument(options));
	CheckSettings(NodeOf(hybrid, "ray-trace"), shared);
	CheckSettings(
		NodeOf(hybrid, "ray-trace"),
		{{"shadows", "off"},
		 {"shadow-rays", "2"},
		 {"indirect", "quarter"},
		 {"indirect-rays", "3"},
		 {"indirect-kind", "occlusion"},
		 {"occlusion-distance", "7.5"},
		 {"reflections", "half"},
		 {"reflection-rays", "4"},
		 {"reflection-roughness", "0.25"},
		 {"bounces", "6"},
		 {"bounce-steps", "384"}}
	);
	CheckSettings(NodeOf(hybrid, "upscale"), {{"method", "temporal"}, {"scale", "0.5"}, {"sharpness", "0"}});

	options.Mode = scene::RaytraceMode::PathTraced;
	const graph::RenderGraph paths = Built(RaytraceDocument(options));
	CheckSettings(NodeOf(paths, "path-trace"), shared);
	CheckSettings(NodeOf(paths, "path-trace"), {{"scale", "quarter"}, {"rays", "3"}, {"bounces", "7"}});
	CheckSettings(NodeOf(paths, "upscale"), {{"method", "temporal"}, {"scale", "0.5"}, {"sharpness", "0"}});
	// Paths are all the light there is, so they cannot be off.
	options.GlobalIllumination = scene::RaytraceResolution::Off;
	CheckSettings(NodeOf(Built(RaytraceDocument(options)), "path-trace"), {{"scale", "quarter"}});
}

TEST_CASE(
	"a world is drawn with its raytrace options, then with its profile", "[render][pipeline][raytrace]"
) {
	scene::RegisterSceneClasses();
	ecs::Store store("worldframe.order");
	scene::InstallServices(store);
	const ecs::Entity lighting = store.FindFirstRoot("Lighting");
	const Name setting("DefaultPBR"), authored("RasterUpscaled");
	CHECK(WorldFrameOf(store, setting) == WorldFrame{setting, {}, {}});
	store.Set(lighting, scene::RenderingProfileSettings{authored});
	CHECK(WorldFrameOf(store, setting) == WorldFrame{authored, {}, {}});
	const ecs::Entity rays =
		store.CreateInstance(ecs::Classes::Find(Name("RaytraceOptions")), "RaytraceOptions");
	REQUIRE(store.SetParent(rays, lighting));
	CHECK_FALSE(WorldFrameOf(store, setting).Raytrace);
	store.GetMutable<scene::RaytraceOptions>(rays)->Enabled = true;
	const WorldFrame traced = WorldFrameOf(store, setting);
	REQUIRE(traced.Raytrace);

	Renderer renderer;
	const graph::PipelineSet none;
	CHECK(InstallWorldFrame(none, renderer, 5, traced) == Name("RaytraceOptions#5"));
	// Beside it goes the lighter frame for cameras whose picture hangs in the world.
	CHECK(renderer.Pipelines().size() == 2);
	CHECK(renderer.ResolvePipelineIdentity(Name("RaytraceOptions#5")).has_value());
	// A game's own frames stay out of the way, and out of the set nothing is written.
	graph::PipelineSet own;
	REQUIRE(own.Set(Name("main"), graph::DefaultPbrDocument()));
	CHECK(InstallWorldFrame(own, renderer, 5, traced) == Name("RaytraceOptions#5"));
	CHECK(own.Count() == 1);

	// Off again, the profile takes over and the options' frame goes.
	store.GetMutable<scene::RaytraceOptions>(rays)->Enabled = false;
	const WorldFrame plain = WorldFrameOf(store, setting);
	CHECK(plain != traced);
	CHECK(InstallWorldFrame(none, renderer, 5, plain) == Name("RasterUpscaled#5"));
	CHECK(renderer.Pipelines() == std::vector<Name>{Name("RasterUpscaled#5")});
}

TEST_CASE("a frame says whether it traces rays, however deep they are", "[render][pipeline][raytrace]") {
	for (const Name name : graph::BuiltinFrames()) {
		INFO(name.Text());
		const bool traced = name.Text().starts_with("RayTraced") || name.Text() == "PathTraced";
		CHECK(TracesRays(*graph::BuiltinFrame(name)) == traced);
	}
	CHECK(TracesRays(RaytraceDocument({})));

	// The frame of a game whose lighting is a subgraph inside a subgraph, and called nothing telling.
	graph::PipelineSet set;
	graph::PipelineDocument hall = *graph::BuiltinSubgraph(Name("engine.lighting.rays"));
	REQUIRE(set.Set(Name("game.hall"), std::move(hall)));
	std::string text = graph::Write(*graph::BuiltinFrame(Name("RayTracedPerformance")));
	const std::string_view rays = "\"engine.lighting.rays\"";
	REQUIRE(text.find(rays) != std::string::npos);
	text.replace(text.find(rays), rays.size(), "\"game.hall\"");
	graph::PipelineDocument hidden;
	Name offender;
	REQUIRE(graph::Read(text, hidden, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(set.Set(Name("Hidden"), hidden));
	CHECK(TracesRays(hidden, &set));
	// Switched off it is a picture without rays.
	graph::PipelineDocument off = hidden;
	off.Record({.Kind = graph::EditKind::Enable, .Name = Name("ray-trace"), .Enabled = false});
	CHECK_FALSE(TracesRays(off, &set));
	// One whose cameras draw with a traced frame sends rays too, and a pair that name each other ends.
	graph::PipelineDocument cameras = graph::DefaultPbrDocument();
	cameras.Record(
		{.Kind = graph::EditKind::Set,
		 .Name = Name("gbuffer"),
		 .Key = Name("recursion.camera.graph"),
		 .Value = "Hidden"}
	);
	CHECK(TracesRays(cameras, &set));
	REQUIRE(set.Set(Name("Hidden"), cameras));
	CHECK_FALSE(TracesRays(cameras, &set));
	// Nobody can say of one that does not build.
	graph::PipelineDocument broken = graph::DefaultPbrDocument();
	broken.Record({.Kind = graph::EditKind::Enable, .Name = Name("nowhere"), .Enabled = false});
	CHECK(TracesRays(broken));
}

TEST_CASE("the player's rays go before the game's, and Off before both", "[render][pipeline][raytrace]") {
	using scene::RayTracingChoice;
	scene::RegisterSceneClasses();
	ecs::Store store("worldframe.player");
	scene::InstallServices(store);
	const ecs::Entity lighting = store.FindFirstRoot("Lighting");
	const Name setting("DefaultPBR");
	Renderer renderer;
	graph::PipelineSet games;
	const auto choose = [&](RayTracingChoice rays) { store.SetResource(scene::PlayerGraphics{rays, {}}); };
	const auto drawn = [&] {
		const WorldFrame asked = WorldFrameOf(store, setting);
		// Nothing moved, so a host has nothing to install.
		CHECK(asked == WorldFrameOf(store, setting));
		return FrameOfWorldKey(InstallWorldFrame(games, renderer, 7, asked));
	};
	const auto refused = [&] {
		std::vector<std::string> names;
		for (const RayTracingAnswer &answer : RayTracingChoicesOf(renderer, games, WorldFrameOf(store, setting)))
			if (!answer.Refusal.empty()) names.emplace_back(scene::NameOf(answer.Choice));
		return names;
	};
	const std::vector<std::string> none, traced{"Performance", "Quality", "PathTraced"};

	// An ordinary game. The player's choice replaces its picture, a client script's too, and
	// `Lighting.RenderingProfile` goes on saying what the game chose.
	CHECK(refused() == none);
	CHECK(drawn() == setting);
	choose(RayTracingChoice::Performance);
	CHECK(drawn() == Name("RayTracedPerformance"));
	choose(RayTracingChoice::PathTraced);
	store.SetResource(scene::LocalRenderingProfile{Name("RasterUpscaled")});
	CHECK(drawn() == Name("PathTraced"));
	CHECK(scene::RenderingProfileOf(store) == Name("RasterUpscaled"));
	choose(RayTracingChoice::Game);
	CHECK(drawn() == Name("RasterUpscaled"));
	store.SetResource(scene::LocalRenderingProfile{});

	// The game's own ray tracing settings do not apply to a choice of the player's.
	scene::RaytraceOptions options;
	options.Enabled = true;
	store.Set(lighting, options);
	CHECK(drawn() == Name("RaytraceOptions"));
	CHECK(refused() == none);
	choose(RayTracingChoice::Quality);
	CHECK(drawn() == Name("RayTracedQuality"));
	// Off: the engine's frame, the author's fallback, and not one that traces itself.
	choose(RayTracingChoice::Off);
	CHECK(drawn() == Name("RasterUpscaled"));
	REQUIRE(games.Set(Name("Hall"), graph::DefaultPbrDocument()));
	REQUIRE(games.Set(Name("Sly"), *graph::BuiltinFrame(Name("PathTraced"))));
	store.Set(lighting, scene::RenderingFallbackSettings{Name("Hall")});
	CHECK(drawn() == Name("Hall"));
	for (const char *wrong : {"Sly", "Nowhere"}) {
		store.Set(lighting, scene::RenderingFallbackSettings{Name(wrong)});
		CHECK(drawn() == Name("RasterUpscaled"));
		std::string passed;
		(void)DrawnWorldFrame(games, WorldFrameOf(store, setting), {}, &passed);
		CHECK(passed.find(wrong) != std::string::npos);
	}
	for (const Name key : renderer.Pipelines())
		CHECK(FrameOfWorldKey(key).Text().find("Trace") == std::string_view::npos);
	// Not even a game that keeps a traced frame under the engine's own names gets its rays back.
	graph::PipelineSet sly = games;
	for (const char *name : {"RasterUpscaled", "DefaultPBR"})
		REQUIRE(sly.Set(Name(name), *graph::BuiltinFrame(Name("PathTraced"))));
	REQUIRE(InstallWorldFrame(sly, renderer, 7, WorldFrameOf(store, setting)) == Name("RasterUpscaled#7"));
	CHECK_FALSE(renderer.RecursionOf(Name("RasterUpscaled#7"))[3].Graph.IsValid());
	store.Remove<scene::RaytraceOptions>(lighting);

	// A game with a frame of its own keeps it, and the three that would replace it are refused. One
	// out of an old save changes nothing.
	store.Set(lighting, scene::RenderingProfileSettings{Name("Hall")});
	for (const scene::RayTracingChoice choice : scene::RayTracingChoices()) {
		choose(choice);
		CHECK(refused() == traced);
		CHECK(drawn() == Name("Hall"));
	}
	// Its own traced frame gives way to Off alone.
	store.Set(lighting, scene::RenderingProfileSettings{Name("Sly")});
	store.Set(lighting, scene::RenderingFallbackSettings{Name("Hall")});
	choose(RayTracingChoice::Performance);
	CHECK(drawn() == Name("Sly"));
	choose(RayTracingChoice::Off);
	CHECK(drawn() == Name("Hall"));

	// A device that cannot trace draws the same as Off, whatever is chosen.
	for (const scene::RayTracingChoice choice : scene::RayTracingChoices()) {
		choose(choice);
		CHECK(DrawnWorldFrame(games, WorldFrameOf(store, setting), "no compute").Profile == Name("Hall"));
	}
}

TEST_CASE(
	"the profiles light a world as the engine's frames of those names", "[render][pipeline][raytrace]"
) {
	const auto light = [](const graph::PipelineDocument &document, const char *node) {
		std::vector<std::string> values;
		const graph::RenderGraph built = Built(document);
		for (const char *key : {"shadows", "indirect", "reflections", "bounces", "bounce-steps"})
			if (const auto *value = NodeOf(built, node).Parameter(Name(key))) values.push_back(*value);
		return values;
	};
	const auto asked = [](scene::RaytraceProfile profile) {
		return RaytraceDocument(scene::WithRaytraceProfile({}, profile));
	};
	const auto frame = [](const char *name) { return *graph::BuiltinFrame(Name(name)); };
	CHECK(
		light(asked(scene::RaytraceProfile::Performance), "ray-trace") ==
		light(frame("RayTracedPerformance"), "ray-trace")
	);
	CheckSettings(
		NodeOf(Built(asked(scene::RaytraceProfile::Quality)), "ray-trace"),
		{{"shadows", "full"}, {"indirect", "half"}, {"reflections", "full"}, {"bounces", "4"}}
	);
	CheckSettings(
		NodeOf(Built(asked(scene::RaytraceProfile::PathTraced)), "path-trace"),
		{{"scale", "full"}, {"bounces", "5"}}
	);
}
