// What a frame costs the image graphs of worlds in which little moves.
//
// The graphs of the first case name files that never arrive, so nothing in it reaches a
// device: what is counted is how often a graph is worked out from its rows.

#include <engine/core/Log.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/imagegraph/Content.hpp>
#include <engine/render/ImageGraphStatistics.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/compute/ImageGraph.hpp>
#include <engine/render/compute/ImageGraphMeshes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <SDL3/SDL.h>
#include <catch2/catch_test_macros.hpp>
#include <spdlog/logger.h>
#include <spdlog/sinks/callback_sink.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <client/GraphRefusals.hpp>
#include <client/LiveImageGraphs.hpp>
#include <functional>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("client.liveimagegraphs")

using engine::core::Name;

TEST_CASE(
	"a graph is worked out again only when it changes, in its own world alone", "[client][imagegraph]"
) {
	using namespace engine;
	scene::RegisterSceneComponents();
	gui::RegisterGuiComponents();
	world::Universe universe;
	const auto renderer = std::make_unique<render::Renderer>();
	render::ImageGraphMeshUploader meshes;
	const imagegraph::Content content;
	std::vector<Name> asked;
	const std::function<void(Name, Name)> request = [&](Name asset, Name) { asked.push_back(asset); };

	const std::array names{Name("graphs.first"), Name("graphs.second")};
	const std::vector references{
		Name("imagegraph-instance://waves#image"),
		Name("imagegraph-instance://waves#foam"),
		Name("imagegraph-instance://still#image")
	};
	std::array<ecs::Entity, 2> waves{};
	std::array<ecs::Entity, 2> parts{};
	std::vector<client::ImageGraphWorld> worlds;
	for (size_t index = 0; index < names.size(); index++) {
		const world::WorldId world = universe.Create({.Name = names[index]});
		REQUIRE(world.IsValid());
		universe.Enter(world, [&](ecs::Store &store) {
			for (const char *key : {"still", "waves"}) {
				scene::ImageGraph graph;
				graph.InstanceKey = Name(key);
				graph.Graph = Name(std::string(key) + ".aimagegraph");
				graph.Inputs.resize(1);
				graph.Inputs[0].Name = Name("time");
				waves[index] = store.Create();
				store.Set(waves[index], graph);
			}
			parts[index] = store.Create();
			store.Set(parts[index], scene::Transform{});
		});
		worlds.push_back({world, names[index], names[index], references});
	}

	client::LiveImageGraphs graphs;
	bool templates = false;
	const auto built = [&] {
		const uint64_t before = graphs.DemandsBuilt();
		(void)graphs.Refresh(
			{.Worlds = universe,
			 .Renderer = *renderer,
			 .Meshes = meshes,
			 .Content = content,
			 .Request = request,
			 .SkipTemplates = templates},
			worlds
		);
		return graphs.DemandsBuilt() - before;
	};
	for (const bool skip : {false, true}) {
		CAPTURE(skip);
		templates = skip;
		graphs = {};
		CHECK(built() == 4);
		CHECK(asked.size() == 4);

		// Nothing of a graph moves, though the worlds do.
		for (int frame = 0; frame < 30; frame++) {
			for (size_t index = 0; index < worlds.size(); index++)
				universe.Enter(worlds[index].World, [&](ecs::Store &store) {
					store.ClearChanges();
					store.GetMutable<scene::Transform>(parts[index])->Frame.Position.X += 1.0f;
				});
			CHECK(built() == 0);
		}

		// An input that moves on every frame costs its own graph and no other of its world.
		for (int frame = 0; frame < 5; frame++) {
			universe.Enter(worlds[1].World, [&](ecs::Store &store) {
				store.GetMutable<scene::ImageGraph>(waves[1])->Inputs[0].Number += 1.0;
			});
			CHECK(built() == 1);
			CHECK(built() == 0);
		}
		// The same value written again is no movement.
		universe.Enter(worlds[1].World, [&](ecs::Store &store) {
			(void)store.GetMutable<scene::ImageGraph>(waves[1]);
		});
		CHECK(built() == 0);

		// A row that asks for something else is worked out with its whole world again.
		universe.Enter(worlds[1].World, [&](ecs::Store &store) {
			store.GetMutable<scene::ImageGraph>(waves[1])->Graph = Name("other.aimagegraph");
		});
		CHECK(built() == 2);
		universe.Enter(worlds[1].World, [&](ecs::Store &store) {
			store.GetMutable<scene::ImageGraph>(waves[1])->Graph = Name("waves.aimagegraph");
		});
		CHECK(built() == 2);

		// A row that no longer names an output, and one that is gone.
		worlds[0].References = std::span(references).first(2);
		CHECK(built() == 1);
		worlds[0].References = references;
		CHECK(built() == 2);
		CHECK(built() == 0);
		asked.clear();
	}
	universe.Enter(worlds[0].World, [&](ecs::Store &store) { store.Destroy(waves[0]); });
	CHECK(built() == 1);
	CHECK(built() == 0);

	// A world that is not shown any more takes nothing from the other one.
	worlds.erase(worlds.begin());
	CHECK(built() == 0);
}

TEST_CASE(
	"the graphs of a world nobody looks at rest, and are right when it is looked at again",
	"[client][gpu][imagegraph][.]"
) {
	using namespace engine;
	scene::RegisterSceneComponents();
	gui::RegisterGuiComponents();
	REQUIRE(SDL_Init(SDL_INIT_VIDEO));
	{
		const auto renderer = std::make_unique<render::Renderer>();
		REQUIRE(renderer->Initialise(nullptr));
		world::Universe universe;
		render::ImageGraphMeshUploader meshes;
		const imagegraph::Content content;
		const std::function<void(Name, Name)> request = [](Name, Name) {};
		const std::vector references{Name("imagegraph-instance://cloud#image")};

		const std::array names{Name("graphs.watched"), Name("graphs.hidden")};
		std::array<ecs::Entity, 2> clouds{};
		std::vector<client::ImageGraphWorld> worlds;
		for (size_t index = 0; index < names.size(); index++) {
			const world::WorldId world = universe.Create({.Name = names[index]});
			REQUIRE(world.IsValid());
			universe.Enter(world, [&](ecs::Store &store) {
				scene::ImageGraph graph;
				graph.InstanceKey = Name("cloud");
				graph.Document = R"({"version":2,"nodes":[
					{"id":"cloud","kind":"image.noise","inputs":[],"position":[0,0],
					 "properties":{"width":16,"height":16,"type":"gradient","scale":4,"octaves":1,
								   "lacunarity":2,"gain":0.5,"seed":1}}],
					"outputs":[{"name":"image","node":"cloud","space":"srgb"}],
					"parameters":[{"name":"scale","type":"number","default":4}],
					"bindings":[{"node":"cloud","property":"scale","input":"scale"}]})";
				graph.Inputs.resize(1);
				graph.Inputs[0].Name = Name("scale");
				graph.Inputs[0].Number = 4.0;
				clouds[index] = store.Create();
				store.Set(clouds[index], graph);
			});
			worlds.push_back(
				{.World = world, .Owner = names[index], .AssetOwner = names[index], .References = references}
			);
		}
		client::LiveImageGraphs graphs;
		// Pictures drawn once both graphs may have a new value. The device may be busy with the
		// work of others, so the count goes on until `wanted` are there, and some calls longer.
		double scale = 4.0;
		const auto drawn = [&](bool moves, uint64_t wanted) {
			if (moves) {
				scale += 1.0;
				for (size_t index = 0; index < worlds.size(); index++)
					universe.Enter(worlds[index].World, [&](ecs::Store &store) {
						store.GetMutable<scene::ImageGraph>(clouds[index])->Inputs[0].Number = scale;
					});
			}
			const uint64_t before = render::ImageGraphProfile(*renderer).Evaluations;
			const auto count = [&] { return render::ImageGraphProfile(*renderer).Evaluations - before; };
			for (int call = 0, longer = 0; call < 1000 && longer < 3; ++call) {
				(void)graphs.Refresh(
					{.Worlds = universe,
					 .Renderer = *renderer,
					 .Meshes = meshes,
					 .Content = content,
					 .Request = request},
					worlds
				);
				if (count() >= wanted) ++longer;
				SDL_Delay(2);
			}
			return count();
		};

		// A world gets its first picture though nobody has looked at it yet.
		worlds[1].Resting = true;
		CHECK(drawn(false, 2) == 2);
		for (int frame = 0; frame < 5; frame++)
			CHECK(drawn(true, 1) == 1);
		// The frame it is looked at again draws what it missed, once.
		worlds[1].Resting = false;
		CHECK(drawn(false, 1) == 1);
		CHECK(drawn(false, 0) == 0);
		CHECK(drawn(true, 2) == 2);

		// Another output is a new picture, and nobody waits for a world to be seen to get it.
		worlds[1].Resting = true;
		CHECK(drawn(true, 1) == 1);
		universe.Enter(worlds[1].World, [&](ecs::Store &store) {
			store.GetMutable<scene::ImageGraph>(clouds[1])->CacheGeneration++;
		});
		CHECK(drawn(false, 1) == 1);
		CHECK(drawn(false, 0) == 0);
		renderer->Shutdown();
	}
	SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

TEST_CASE(
	"a graph that waits for one still being drawn is no fault, and one that waits for nothing is",
	"[client][gpu][imagegraph][.]"
) {
	using namespace engine;
	scene::RegisterSceneComponents();
	gui::RegisterGuiComponents();
	REQUIRE(SDL_Init(SDL_INIT_VIDEO));
	std::vector<std::string> said;
	const auto sink =
		std::make_shared<spdlog::sinks::callback_sink_st>([&](const spdlog::details::log_msg &entry) {
			const std::string message(entry.payload.data(), entry.payload.size());
			// Without the category before it and the place in the source after it.
			const size_t from = message.find("image graph ");
			if (from != std::string::npos) said.push_back(message.substr(from, message.find("  (") - from));
		});
	core::Log::Logger().sinks().push_back(sink);
	{
		const auto renderer = std::make_unique<render::Renderer>();
		REQUIRE(renderer->Initialise(nullptr));
		world::Universe universe;
		render::ImageGraphMeshUploader meshes;
		const imagegraph::Content content;
		const std::function<void(Name, Name)> request = [](Name, Name) {};
		const Name owner("graphs.chain");
		const world::WorldId world = universe.Create({.Name = owner});
		REQUIRE(world.IsValid());
		const auto add = [&](const char *key, std::string document) {
			universe.Enter(world, [&](ecs::Store &store) {
				scene::ImageGraph graph;
				graph.InstanceKey = Name(key);
				graph.Document = std::move(document);
				store.Set(store.Create(), graph);
			});
		};
		const auto reads = [](const std::string &key) {
			return R"({"version":2,"nodes":[{"id":"source1","kind":"image.source","inputs":[],"position":[0,0],
				"properties":{"path":"imagegraph-instance://)" +
				   key + R"(#image","interpretation":"colour"}}],
				"outputs":[{"name":"image","node":"source1","space":"srgb"}],"parameters":[],"bindings":[]})";
		};
		// Far more work than one submission takes, so it is drawn in slices.
		const auto heavy = [](int layers, const std::string &side) {
			std::string document = R"({"version":2,"nodes":[)";
			for (int layer = 0; layer < layers; ++layer) {
				const std::string id = std::to_string(layer);
				document += R"({"id":"noise)" + id +
							R"(","kind":"image.noise","inputs":[],"position":[0,0],"properties":{"width":)" +
							side + R"(,
					 "height":)" +
							side +
							R"(,"type":"gradient","scale":4,"octaves":8,"lacunarity":2,"gain":0.5,"seed":)" +
							id + "}},";
				document += R"({"id":"sum)" + id + R"(","kind":"image.blend","inputs":[")" +
							(layer == 0 ? "noise0" : "sum" + std::to_string(layer - 1)) + R"(","noise)" + id +
							R"("],"position":[0,0],"properties":{"mode":"normal","opacity":0.5}})" +
							(layer + 1 < layers ? "," : "");
			}
			return document + R"(],"outputs":[{"name":"image","node":"sum)" + std::to_string(layers - 1) +
				   R"(","space":"srgb"}],"parameters":[],"bindings":[]})";
		};

		client::LiveImageGraphs graphs;
		std::vector<Name> references;
		const auto refresh = [&] {
			const std::array worlds{client::ImageGraphWorld{
				.World = world, .Owner = owner, .AssetOwner = owner, .References = references
			}};
			(void)graphs.Refresh(
				{.Worlds = universe,
				 .Renderer = *renderer,
				 .Meshes = meshes,
				 .Content = content,
				 .Request = request},
				worlds
			);
		};

		// The reader of a reader comes first, so it waits for a graph that itself only waits. Only a wait
		// of so many calls could be called a fault, and how many a drawing takes is up to the machine, so
		// each round draws several times as much.
		constexpr std::array LAYERS{14, 28, 112};
		constexpr std::array SIDES{"2048", "4096", "4096"};
		uint32_t calls = 0;
		uint64_t pictures = 0;
		for (size_t index = 0; index < LAYERS.size() && calls <= 2 * client::GraphRefusals::PATIENCE;
			 ++index) {
			const std::string round = std::to_string(index);
			add(("last" + round).c_str(), reads("middle" + round));
			add(("middle" + round).c_str(), reads("slow" + round));
			add(("slow" + round).c_str(), heavy(LAYERS[index], SIDES[index]));
			for (const char *key : {"last", "middle", "slow"})
				references.push_back(Name("imagegraph-instance://" + (key + round) + "#image"));
			calls = 0;
			pictures += 3;
			const auto start = std::chrono::steady_clock::now();
			while (render::ImageGraphProfile(*renderer).Evaluations < pictures &&
				   std::chrono::steady_clock::now() - start < std::chrono::seconds(180)) {
				refresh();
				++calls;
			}
			CAPTURE(said, index, calls);
			REQUIRE(render::ImageGraphProfile(*renderer).Evaluations == pictures);
		}
		CAPTURE(said);
		REQUIRE(calls > 2 * client::GraphRefusals::PATIENCE);
		CHECK(said.empty());

		// One that reads what nobody draws, and two that read each other.
		add("lost", reads("nobody"));
		add("left", reads("right"));
		add("right", reads("left"));
		for (const char *key : {"lost", "left", "right"})
			references.push_back(Name("imagegraph-instance://" + std::string(key) + "#image"));
		for (uint32_t call = 0; call < 3 * client::GraphRefusals::PATIENCE; ++call)
			refresh();
		REQUIRE(said.size() == 3);
		std::ranges::sort(said);
		CHECK(said[0].starts_with("image graph imagegraph-instance://left: source1: "));
		CHECK(said[0].ends_with("imagegraph-instance://right#image"));
		CHECK(said[1].starts_with("image graph imagegraph-instance://lost: source1: "));
		CHECK(said[1].ends_with("imagegraph-instance://nobody#image"));
		CHECK(said[2].ends_with("imagegraph-instance://left#image"));
		renderer->Shutdown();
	}
	std::erase(core::Log::Logger().sinks(), sink);
	SDL_QuitSubSystem(SDL_INIT_VIDEO);
}
