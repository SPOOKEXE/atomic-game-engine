// Which frame a world is drawn with, and the frame `RaytraceOptions` become.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/presentation/WorldFrame.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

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
	const graph::RenderGraph own = Built(*graph::BuiltinFrame(Name("Ray Traced Quality")));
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
	const Name setting("Default PBR"), authored("Raster Upscaled");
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
	CHECK(InstallWorldFrame(none, renderer, 5, plain) == Name("Raster Upscaled#5"));
	CHECK(renderer.Pipelines() == std::vector<Name>{Name("Raster Upscaled#5")});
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
		light(frame("Ray Traced Performance"), "ray-trace")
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
