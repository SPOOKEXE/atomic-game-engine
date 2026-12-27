// Two players watch Space Demo.luau in Studio's Play. Each has a film of their own, made
// and played on their own side: the server holds none of it and sends none of it, a player
// who comes late starts at the start, and the keys of one do nothing to the other's.
//
// The sets are the grey ones, which build in a moment. That the finished ones build on a
// player's side is the case at the end.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <functional>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <studio/PlayLink.hpp>
#include <utility>
#include <vector>

TEST_SUITE_ID("studio.e2e.space-demo")
TEST_TIER("e2e")
TEST_DEPENDS("studio.playlink")
TEST_DEPENDS("engine.scripthost.scripting")

namespace {
	using Catch::Approx;
	using engine::core::Name;
	using engine::ecs::AttributeValue;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;
	using engine::replication::MessageKind;
	using engine::scene::KeyCode;

	constexpr float TICK = 1.0f / 60.0f;

	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	AttributeValue Yes() {
		AttributeValue value;
		value.Type = engine::ecs::PropertyType::Bool;
		value.Bool = true;
		return value;
	}

	// The server's world of the demo, and players who come to it.
	struct Theatre {
		StagedAssets Assets;
		engine::world::Universe Worlds;
		engine::world::WorldId Server;
		std::shared_ptr<engine::script::Runtime> Runtime;
		std::vector<std::unique_ptr<studio::PlayLink>> Players;

		explicit Theatre(std::initializer_list<std::pair<const char *, AttributeValue>> attributes) {
			engine::parallel::Jobs::Start(2);
			engine::world::WorldSettings settings;
			settings.Name = Name("Space Demo");
			settings.TickRate = 60;
			Server = Worlds.Create(settings);
			Worlds.Enter(Server, [&](Store &store, engine::ecs::Scheduler &systems) {
				std::string error;
				const bool mounted = engine::examples::MountScene(
					store, engine::examples::ExamplePath("Space Demo.luau"), error
				);
				INFO(error);
				REQUIRE(mounted);
				const Entity program =
					store.FindFirstChild(store.FindFirstRoot("ServerScriptService"), "Space Demo");
				REQUIRE(program != NULL_ENTITY);
				for (const auto &[name, value] : attributes)
					REQUIRE(engine::ecs::SetAttribute(store, program, Name(name), value));
				engine::script::RuntimeLimits limits;
				limits.Role = {.Server = true, .Client = false, .Studio = true};
				Runtime = engine::game::StartWorldScripts(store, systems, limits, error);
				INFO(error);
				REQUIRE(Runtime != nullptr);
				REQUIRE(error.empty());
			});
		}

		~Theatre() {
			for (auto &player : Players)
				player->Stop(Worlds);
			Worlds.Enter(Server, [&](Store &) { Runtime.reset(); });
			(void)Worlds.Destroy(Server);
			engine::parallel::Jobs::Stop();
		}

		size_t Join(const char *name) {
			std::string error;
			Players.push_back(std::make_unique<studio::PlayLink>());
			const bool started = Players.back()->Start(Worlds, Server, 60, error, name);
			INFO(error);
			REQUIRE(started);
			return Players.size() - 1;
		}

		// A tick of all, and the picture each player gets after it.
		void Frame() {
			std::vector<studio::PlayLink *> links;
			for (auto &player : Players)
				links.push_back(player.get());
			studio::PlayLink::StepMany(Worlds, links, [&](engine::world::WorldId world) {
				return world == Server ? Runtime.get() : nullptr;
			});
			Worlds.Tick(TICK);
			for (auto &player : Players)
				Worlds.Present(player->ReplicaWorld(), TICK, 1.0f);
		}

		void On(size_t player, const std::function<void(Store &)> &body) {
			REQUIRE(Players[player]->IsRunning());
			Worlds.Enter(Players[player]->ReplicaWorld(), body);
		}

		// What the player's camera says of its picture, or nothing before the film.
		struct Seen {
			double Shot = 0;
			double Seconds = 0;
			bool Held = false;
			// How much of it is black.
			float Black = 1;
		};

		Seen See(size_t player) {
			Seen seen;
			On(player, [&](Store &store) {
				const auto *active = store.Resource<engine::scene::ActiveCamera>();
				if (active == nullptr || active->Entity == NULL_ENTITY) return;
				AttributeValue value;
				if (engine::ecs::GetAttribute(store, active->Entity, Name("Shot"), value))
					seen.Shot = value.Double;
				if (engine::ecs::GetAttribute(store, active->Entity, Name("Seconds"), value))
					seen.Seconds = value.Double;
				if (engine::ecs::GetAttribute(store, active->Entity, Name("Held"), value))
					seen.Held = value.Bool;
				const Entity gui = store.FindFirstChild(Players[player]->Player(), "PlayerGui");
				const Entity black = store.FindFirstChild(gui, "Black", true);
				if (black != NULL_ENTITY)
					(void)store.GetProperty(
						black, Name("BackgroundTransparency"), &seen.Black, sizeof(seen.Black)
					);
				seen.Black = 1 - seen.Black;
			});
			return seen;
		}

		// Goes on until the player's film shows something.
		bool Begins(size_t player, int frames = 1200) {
			for (int frame = 0; frame < frames; frame++) {
				Frame();
				const Seen seen = See(player);
				if (seen.Shot > 0 && seen.Black < 1) return true;
			}
			return false;
		}

		// Presses and lets go of a key of one player.
		void Press(size_t player, KeyCode key) {
			for (const bool down : {true, false}) {
				On(player, [&](Store &store) {
					auto *input = store.ResourceMutable<engine::scene::InputState>();
					REQUIRE(input != nullptr);
					input->Focused = true;
					input->Previous = input->Down;
					input->Down.Set(key, down);
				});
				Frame();
			}
			On(player, [&](Store &store) {
				auto *input = store.ResourceMutable<engine::scene::InputState>();
				input->Previous = input->Down;
			});
		}

		// What the server sent a player of its world, without the beats that tell the time.
		uint64_t Sent(size_t player) {
			const auto &sent = Players[player]->Report().Downstream;
			return sent.Bytes[static_cast<size_t>(MessageKind::SnapshotChunk)] +
				   sent.Bytes[static_cast<size_t>(MessageKind::Structure)] +
				   sent.Bytes[static_cast<size_t>(MessageKind::User)];
		}
	};

	// The parts a player's set has, or those of the whole world without a name.
	size_t PartsIn(Store &store, std::string_view set = {}) {
		const engine::ecs::ClassId part = engine::ecs::Classes::Find(Name("BasePart"));
		const Entity workspace = engine::scene::WorkspaceOf(store);
		const Entity root = set.empty() ? workspace : store.FindFirstChild(workspace, set);
		size_t parts = 0;
		if (root != NULL_ENTITY)
			store.EachDescendant(root, [&](Entity entity) { parts += store.IsA(entity, part) ? 1 : 0; });
		return parts;
	}
}

TEST_CASE("every player of the space demo has a film of their own", "[studio][examples][replication]") {
	Theatre theatre({{"StandIns", Yes()}});
	const size_t first = theatre.Join("first");
	REQUIRE(theatre.Begins(first));
	CHECK(theatre.See(first).Shot == 1);
	// Into the station, where the sun stands elsewhere.
	for (int step = 0; step < 5; step++)
		theatre.Press(first, KeyCode::Right);
	CHECK(theatre.See(first).Shot == 6);

	// One who comes late has the start, and the other's film does not wait for that.
	const auto before = theatre.See(first);
	const size_t second = theatre.Join("second");
	REQUIRE(theatre.Begins(second));
	CHECK(theatre.See(second).Shot == 1);
	CHECK(theatre.See(second).Seconds < 1);
	const auto after = theatre.See(first);
	CHECK((after.Shot > before.Shot || after.Seconds > before.Seconds));

	// Every key of one is nothing to the other, whose film goes on by the clock.
	auto other = theatre.See(second);
	const auto goesOn = [&](int frames) {
		const auto now = theatre.See(second);
		CHECK(now.Shot == other.Shot);
		CHECK_FALSE(now.Held);
		CHECK(now.Seconds == Approx(other.Seconds + frames * TICK).margin(0.001));
		other = now;
	};
	theatre.Press(first, KeyCode::Left);
	goesOn(2);
	theatre.Press(first, KeyCode::Right);
	goesOn(2);
	theatre.Press(first, KeyCode::Space);
	goesOn(2);
	const auto held = theatre.See(first);
	CHECK(held.Held);

	// The two stand at different shots, in different light, while the server has neither.
	REQUIRE(theatre.See(second).Shot != held.Shot);
	engine::core::Vector3 suns[2];
	size_t parts[2] = {};
	for (const size_t player : {first, second})
		theatre.On(player, [&](Store &store) {
			suns[player] = engine::scene::LightingOf(store).Direction;
			parts[player] = PartsIn(store);
		});
	CHECK((suns[first] - suns[second]).Magnitude() > 0.01f);
	CHECK(parts[first] > 50);
	CHECK(parts[second] == parts[first]);
	theatre.Worlds.Enter(theatre.Server, [](Store &store) {
		CHECK(PartsIn(store) == 0);
		// The one every world has.
		CHECK(store.CountMatching<engine::scene::Camera>() == 1);
		CHECK(store.FindFirstChild(engine::scene::WorkspaceOf(store), "FilmCamera1", true) == NULL_ENTITY);
		const auto lighting = store.Get<engine::scene::LightingServiceComponent>(
			engine::scene::ServiceOf(store, engine::ecs::Classes::Find(Name("Lighting")))
		);
		REQUIRE(lighting != nullptr);
		CHECK(lighting->ClockTime == engine::scene::LightingServiceComponent{}.ClockTime);
		CHECK(lighting->Brightness == engine::scene::LightingServiceComponent{}.Brightness);
	});

	// And a film that plays sends nothing.
	const uint64_t sent = theatre.Sent(second);
	const uint64_t all = theatre.Players[second]->Report().TotalBytes;
	const auto start = theatre.See(second);
	for (int frame = 0; frame < 120; frame++)
		theatre.Frame();
	CHECK(theatre.See(second).Seconds > start.Seconds + 1.9);
	CHECK(theatre.Sent(second) == sent);
	CHECK(theatre.Players[second]->Report().TotalBytes - all < 120 * 64);
	CHECK(theatre.See(first).Seconds == held.Seconds);
}

TEST_CASE("the space demo's sets are built on the player's side", "[slow][studio][examples]") {
	Theatre theatre({});
	const size_t player = theatre.Join("player");
	REQUIRE(theatre.Begins(player, 6000));
	theatre.On(player, [](Store &store) {
		// The grey set that stands in for one that failed has a few dozen.
		for (const char *set : {"SetExterior", "SetPassage", "SetBays", "SetBreach"}) {
			INFO(set << " has " << PartsIn(store, set));
			CHECK(PartsIn(store, set) > 100);
		}
	});
}
