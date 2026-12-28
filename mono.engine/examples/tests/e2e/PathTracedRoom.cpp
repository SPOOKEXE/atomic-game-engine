// The room the reference path tracer draws: what it shows from outside its own
// picture really stands behind the camera, and its pipeline draws with rays alone.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

TEST_SUITE_ID("engine.examples.e2e.pathtracedroom")
TEST_TIER("e2e")
TEST_DEPENDS("engine.graph.pipelinedocument")
TEST_DEPENDS("engine.scripthost.scripting")

namespace {
	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::Store;

	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();
		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}
		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};
}

TEST_CASE("the path traced room hides its sources behind the camera", "[examples][scene][raytrace]") {
	const StagedAssets assets;
	Store store("path_traced_room");
	engine::ecs::Scheduler systems;
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	std::string error;
	const bool loaded = engine::examples::LoadScene(
		store, systems, engine::examples::ExamplePath("PathTracedRoom.luau"), error, nullptr, &limits
	);
	INFO(error);
	REQUIRE(loaded);

	const auto *active = store.Resource<engine::scene::ActiveCamera>();
	REQUIRE(active != nullptr);
	CHECK(store.InstanceNameOf(active->Entity) == Name("RoomCamera"));
	const auto *eye = store.Get<engine::scene::Transform>(active->Entity);
	REQUIRE(eye != nullptr);
	const auto ahead = [&](const char *name) {
		const Entity part = store.FindFirstChild(engine::scene::WorkspaceOf(store), name);
		INFO(name);
		REQUIRE(part != engine::ecs::NULL_ENTITY);
		const auto *at = store.Get<engine::scene::Transform>(part);
		REQUIRE(at != nullptr);
		return (at->Frame.Position - eye->Frame.Position).Dot(eye->Frame.LookVector());
	};
	for (const char *seen : {"Mirror", "CeilingPanel", "RedWall", "GreenWall", "TallBlock"})
		CHECK(ahead(seen) > 5.0f);
	for (const char *hidden : {"HiddenBall", "HiddenPost", "HiddenLamp"})
		CHECK(ahead(hidden) < -1.0f);

	const Entity mirror = store.FindFirstChild(engine::scene::WorkspaceOf(store), "Mirror");
	engine::scene::ResolveMaterials(store);
	const auto *metal = store.Get<engine::scene::SurfaceAppearance>(mirror);
	REQUIRE(metal != nullptr);
	CHECK(metal->RoughnessMap.IsValid());
	CHECK(metal->MetalnessMap.IsValid());
	const Entity panel = store.FindFirstChild(engine::scene::WorkspaceOf(store), "CeilingPanel");
	const auto *glow = store.Get<engine::scene::SurfaceAppearance>(panel);
	REQUIRE(glow != nullptr);
	CHECK(glow->EmissiveStrength > 1.0f);

	// Its pipeline: the tracer under the frame's sky, and no raster pass.
	engine::graph::RegisterRenderNodeKinds();
	std::ifstream input(
		engine::core::Paths::Assets() / "examples" / "PathTracedRoom" / "PathTracedRoom.pipeline",
		std::ios::binary
	);
	REQUIRE(input);
	const std::string text(std::istreambuf_iterator<char>(input), {});
	engine::graph::PipelineDocument document;
	Name offender;
	REQUIRE(engine::graph::Read(text, document, offender) == engine::graph::PipelineDocumentStatus::Ok);
	engine::graph::RenderGraph graph;
	REQUIRE(engine::graph::Build(document, graph, offender) == engine::graph::PipelineDocumentStatus::Ok);
	uint32_t traces = 0;
	for (uint32_t value = 1; value <= graph.Count(); ++value) {
		const engine::graph::Node *node = graph.Find(engine::graph::NodeId{value});
		REQUIRE(node != nullptr);
		CHECK(node->Kind != Name("opaque"));
		CHECK(node->Kind != Name("shadow"));
		if (node->Kind != Name("reference-trace")) continue;
		++traces;
		CHECK(node->Reads.size() == 2);
		CHECK(node->Integer(Name("samples-per-frame"), 0) == 4);
		CHECK(node->Number(Name("noise-target"), 0.0f) == 0.02f);
	}
	CHECK(traces == 1);
}
