// The Image Composer scene: eight chained image graphs that between them use every
// node kind a flat picture needs, and the clock that turns the planet once in three minutes and the
// asteroid belt once in twelve. What the graphs look like is the GPU's half; this
// suite checks every document is one the client admits and that the inputs move.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/imagegraph/Content.hpp>
#include <engine/imagegraph/Document.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <initializer_list>
#include <set>
#include <string>
#include <string_view>
#include <variant>

TEST_SUITE_ID("engine.examples.imagecomposer")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")

using Catch::Approx;
using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Scheduler;
using engine::ecs::Store;

namespace {
	// The scene, ticked until its last graph is committed: the meshes it builds wait
	// for the editable mesh barrier on the way.
	struct Composer {
		const std::filesystem::path Previous = engine::core::Paths::Assets();
		Store World{"imagecomposer"};
		Scheduler Systems;
		std::string Error;
		bool Loaded = false;

		Composer() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
			Loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath("ImageComposer.luau"), Error
			);
			if (Loaded) Tick(10);
		}
		~Composer() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}

		void Tick(size_t ticks) {
			for (size_t tick = 0; tick < ticks; tick++)
				Systems.Tick(World, 1.0f / 60.0f);
		}
		Entity Folder() const {
			return World.FindFirstChild(engine::scene::WorkspaceOf(World), "ImageComposer");
		}
		void SetSpeed(double speed) {
			engine::ecs::AttributeValue value;
			value.Type = engine::ecs::PropertyType::Double;
			value.Double = speed;
			engine::ecs::SetAttribute(World, Folder(), Name("Speed"), value);
		}
		const engine::scene::ImageGraph &Graph(std::string_view name) const {
			const auto *graph = World.Get<engine::scene::ImageGraph>(World.FindFirstChild(Folder(), name));
			REQUIRE(graph != nullptr);
			return *graph;
		}
		double Input(std::string_view graph, std::string_view input) const {
			for (const auto &value : Graph(graph).Inputs)
				if (value.Name == Name(input)) return value.Number;
			FAIL("no input " << input << " on " << graph);
			return 0;
		}
		// Which rocks are in the frame, and how finely each is drawn, follow from where
		// they stand, so the vertex count tells one moment of the orbit from another.
		size_t RockVertices() const {
			const auto *mesh = World.Get<engine::scene::EditableMesh>(
				World.FindFirstChild(engine::scene::WorkspaceOf(World), "BeltMesh")
			);
			REQUIRE(mesh != nullptr);
			return mesh->Positions.size();
		}
	};
}

TEST_CASE(
	"the image composer scene admits every graph and uses every flat node kind", "[examples][imagegraph]"
) {
	const Composer scene;
	INFO(scene.Error);
	REQUIRE(scene.Loaded);

	std::set<size_t> kinds;
	size_t nodes = 0;
	for (const std::string_view name :
		 {"nebula", "giant", "julia", "lens", "hole", "world", "belt", "finish"}) {
		CAPTURE(name);
		engine::imagegraph::Document document;
		engine::imagegraph::Diagnostic diagnostic;
		const bool admitted =
			engine::imagegraph::AdmitRuntimeDocument(scene.Graph(name).Document, document, diagnostic);
		CAPTURE(diagnostic.Node, diagnostic.Message);
		REQUIRE(admitted);
		nodes += document.Nodes.size();
		for (const auto &node : document.Nodes)
			kinds.insert(node.Value.index());
	}
	// The materials hall shows the kinds that need a surface or a tone curve, and the ground pack's
	// graphs the one that lays stones and leaves.
	for (const engine::imagegraph::Operation &elsewhere :
		 std::initializer_list<engine::imagegraph::Operation>{
			 engine::imagegraph::MeshMap{},
			 engine::imagegraph::Project{},
			 engine::imagegraph::Curves{},
			 engine::imagegraph::NormalBlend{},
			 engine::imagegraph::Reduce{},
			 engine::imagegraph::Scatter{}
		 }) {
		CHECK_FALSE(kinds.contains(elsewhere.index()));
		kinds.insert(elsewhere.index());
	}
	CHECK(kinds.size() == std::variant_size_v<engine::imagegraph::Operation>);
	CHECK(nodes > 700);
}

TEST_CASE("the planet turns in three minutes and the asteroid belt in twelve", "[examples][imagegraph]") {
	Composer scene;
	INFO(scene.Error);
	REQUIRE(scene.Loaded);

	// Still, the belt settles on the rocks of one moment.
	scene.SetSpeed(0);
	scene.Tick(20);
	const double turned = scene.Input("world", "turn");
	const size_t rocks = scene.RockVertices();
	REQUIRE(rocks > 1000);

	// Two minutes a second: forty five seconds of scene is a quarter turn of the planet.
	const auto run = [&](double seconds) {
		scene.SetSpeed(120);
		scene.Tick(size_t(seconds / 2));
		scene.SetSpeed(0);
		scene.Tick(20);
	};
	run(44);
	run(46);
	CHECK(scene.Input("world", "turn") == Approx(turned - 0.5 + (turned < 0.5 ? 1 : 0)).margin(1e-3));
	run(90);
	CHECK(scene.Input("world", "turn") == Approx(turned).margin(1e-3));
	CHECK(scene.RockVertices() != rocks);
	run(540);
	CHECK(double(scene.RockVertices()) == Approx(double(rocks)).epsilon(0.005));
}
