// The Image Composer scene: eight chained image graphs that between them use every
// node kind a flat picture needs, and the clock that turns the planet once in three minutes and the
// asteroid belt once in twelve. What the graphs look like is the GPU's half; this
// suite checks every document is one the client admits, that the inputs move, and that a
// client makes all of it from what the server says once.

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
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

TEST_SUITE_ID("engine.examples.imagecomposer")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")

using Catch::Approx;
using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Scheduler;
using engine::ecs::Store;

namespace {
	// Ticks a client needs to make the scene: a graph a tick, and its meshes wait for the
	// editable mesh barrier on the way.
	constexpr size_t BUILDS = 101;

	// The scene in a world that is server and client at once, or the server's alone.
	struct Composer {
		const std::filesystem::path Previous = engine::core::Paths::Assets();
		Store World{"imagecomposer"};
		Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;
		std::string Error;
		bool Loaded = false;

		explicit Composer(engine::script::HostRole role = engine::script::HostRole::OfBoth()) {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
			engine::script::RuntimeLimits limits;
			limits.Role = role;
			Loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath("ImageComposer.luau"), Error, &Runtime, &limits
			);
		}
		~Composer() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}

		void Tick(size_t ticks) {
			// A frame for every tick, as a host gives: the picture's clock moves by the frame's seconds.
			for (size_t tick = 0; tick < ticks; tick++) {
				World.SetFrame(1.0f / 60.0f, 1.0f);
				Systems.Tick(World, 1.0f / 60.0f);
			}
		}
		Entity Folder() const {
			return World.FindFirstChild(engine::scene::WorkspaceOf(World), "ImageComposer");
		}
		double Said(std::string_view name) const {
			engine::ecs::AttributeValue value;
			REQUIRE(engine::ecs::GetAttribute(World, Folder(), Name(name), value));
			return value.Double;
		}
		void Say(std::string_view name, double number) {
			engine::ecs::AttributeValue value;
			value.Type = engine::ecs::PropertyType::Double;
			value.Double = number;
			engine::ecs::SetAttribute(World, Folder(), Name(name), value);
		}
		const engine::scene::ImageGraph &Graph(std::string_view name) const {
			const Entity made =
				World.FindFirstChild(engine::scene::WorkspaceOf(World), "ImageComposerGraphs");
			REQUIRE(made != engine::ecs::NULL_ENTITY);
			const auto *graph = World.Get<engine::scene::ImageGraph>(World.FindFirstChild(made, name));
			REQUIRE(graph != nullptr);
			return *graph;
		}
		double Input(std::string_view graph, std::string_view input) const {
			for (const auto &value : Graph(graph).Inputs)
				if (value.Name == Name(input)) return value.Number;
			FAIL("no input " << input << " on " << graph);
			return 0;
		}
		const std::vector<engine::core::Vector3> &Rocks() const {
			const auto *mesh = World.Get<engine::scene::EditableMesh>(
				World.FindFirstChild(engine::scene::WorkspaceOf(World), "BeltMesh")
			);
			REQUIRE(mesh != nullptr);
			return mesh->Positions;
		}
		// Which rocks are in the frame, and how finely each is drawn, follow from where
		// they stand, so the vertex count tells one moment of the orbit from another.
		size_t RockVertices() const {
			return Rocks().size();
		}
	};
}

TEST_CASE(
	"the image composer scene admits every graph and uses every flat node kind", "[examples][imagegraph]"
) {
	Composer scene;
	INFO(scene.Error);
	REQUIRE(scene.Loaded);
	scene.Tick(BUILDS);
	INFO(scene.Runtime->LastError());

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
	// graphs the one that lays stones and leaves. The reef's corals show ridges and rays.
	for (const engine::imagegraph::Operation &elsewhere :
		 std::initializer_list<engine::imagegraph::Operation>{
			 engine::imagegraph::MeshMap{},
			 engine::imagegraph::Project{},
			 engine::imagegraph::Curves{},
			 engine::imagegraph::NormalBlend{},
			 engine::imagegraph::Reduce{},
			 engine::imagegraph::Scatter{},
			 engine::imagegraph::Phasor{},
			 engine::imagegraph::Polar{}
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

	scene.Tick(BUILDS);
	INFO(scene.Runtime->LastError());

	// Still, the belt settles on the rocks of one moment.
	scene.Say("Speed", 0);
	scene.Tick(20);
	const double turned = scene.Input("world", "turn");
	const size_t rocks = scene.RockVertices();
	REQUIRE(rocks > 1000);

	// Two minutes a second: forty five seconds of scene is a quarter turn of the planet.
	const auto run = [&](double seconds) {
		scene.Say("Speed", 120);
		scene.Tick(size_t(seconds / 2));
		scene.Say("Speed", 0);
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

TEST_CASE(
	"the server of the image composer scene says when it is and makes none of it", "[examples][imagegraph]"
) {
	Composer server(engine::script::HostRole::OfServer());
	INFO(server.Error);
	REQUIRE(server.Loaded);
	server.Tick(BUILDS);

	size_t graphs = 0, meshes = 0;
	server.World.Each<const engine::scene::ImageGraph>([&](Entity, const auto &) { ++graphs; });
	server.World.Each<const engine::scene::EditableMesh>([&](Entity, const auto &) { ++meshes; });
	CHECK(graphs == 0);
	CHECK(meshes == 0);

	// What it says stays as it is while the scene runs, so no tick has anything to send.
	const double start = server.Said("Start"), from = server.Said("From");
	CHECK(server.Said("Rate") == 1);
	server.Tick(120);
	CHECK(server.Said("Start") == start);
	CHECK(server.Said("From") == from);

	// A new speed goes on from the moment the old one had reached.
	server.Say("Speed", 60);
	server.Tick(1);
	CHECK(server.Said("Rate") == 60);
	CHECK(server.Said("From") == Approx(from + server.Said("Start") - start));
}

TEST_CASE("two clients at one moment of the scene ask for the same picture", "[examples][imagegraph]") {
	// The second one's server started the scene later by the ticks it has run more.
	constexpr size_t LATER = 37;
	Composer first, second;
	INFO(first.Error << second.Error);
	REQUIRE(first.Loaded);
	REQUIRE(second.Loaded);
	second.Tick(LATER);
	second.Say("Start", second.Said("Start") + double(LATER) / 60);
	first.Tick(BUILDS);
	second.Tick(BUILDS);
	INFO(first.Runtime->LastError() << second.Runtime->LastError());

	size_t compared = 0;
	for (const std::string_view name :
		 {"nebula", "giant", "julia", "lens", "hole", "world", "belt", "finish"}) {
		const auto &one = first.Graph(name), &other = second.Graph(name);
		if (name == "nebula" || name == "giant") CHECK(one.Document == other.Document);
		REQUIRE(one.Inputs.size() == other.Inputs.size());
		for (size_t index = 0; index < one.Inputs.size(); ++index) {
			CAPTURE(name, one.Inputs[index].Name.Text());
			CHECK(one.Inputs[index].Name == other.Inputs[index].Name);
			CHECK(one.Inputs[index].Number == Approx(other.Inputs[index].Number).margin(1e-5));
			CHECK(one.Inputs[index].String == other.Inputs[index].String);
			++compared;
		}
	}
	CHECK(compared >= 14);

	// The rocks too, though the clients drew other moments of them on the way here.
	const auto &rocks = first.Rocks(), &others = second.Rocks();
	REQUIRE(rocks.size() == others.size());
	float apart = 0;
	for (size_t index = 0; index < rocks.size(); ++index)
		apart = std::max(apart, (rocks[index] - others[index]).Magnitude());
	CHECK(apart < 1e-4f);
}
