// Tornado.luau in Studio's Play, with the server and the player apart: the panel is the player's own, its
// buttons reach the storm on the server, and the camera stays with the player when the wind takes them.

#include "Theatre.hpp"

#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Controller.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/environment/WeatherVortex.hpp>
#include <engine/script/Instances.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <server/Simulation.hpp>
#include <string>

TEST_SUITE_ID("studio.e2e.storms")
TEST_TIER("e2e")
TEST_DEPENDS("studio.playlink")
TEST_DEPENDS("engine.examples.e2e.storms")

namespace {
	using engine::ecs::AttributeValue;
	using namespace studio::test;

	struct StormTheatre : Theatre {
		StormTheatre()
			: Theatre("Tornado", [](Store &store, Entity program) {
				  AttributeValue size;
				  size.Type = engine::ecs::PropertyType::String;
				  size.String = "EF5";
				  REQUIRE(engine::ecs::SetAttribute(store, program, Name("Size"), size));
				  AttributeValue near;
				  near.Type = engine::ecs::PropertyType::Double;
				  near.Double = 30;
				  REQUIRE(engine::ecs::SetAttribute(store, program, Name("At"), near));
				  // The script looks for the ground while it loads.
				  engine::physics::PreparePhysicsWorld(store);
			  }) {
			Worlds.Enter(Server, [&](Store &store, engine::ecs::Scheduler &systems) {
				server::PrepareSimulation(store, systems, Rate, {});
			});
		}

		Entity Panel(Store &store, size_t player) {
			return store.FindFirstChild(
				store.FindFirstChild(Players[player]->Player(), "PlayerGui"), "StormPanel"
			);
		}

		// Clicks a button of the player's panel, by a script of their own.
		void Click(size_t player, const std::string &button) {
			On(player, [&](Store &store) {
				const Entity probe =
					store.CreatePredictedInstance(engine::script::LocalScriptClass(), "Click " + button);
				store.Set(probe, engine::ecs::ClientLocal{});
				const Name path("click-" + button + ".luau");
				engine::script::SetSourcePath(store, probe, path);
				store.Set(
					probe,
					engine::script::Program{
						path,
						"local panel = game:GetService('Players').LocalPlayer.PlayerGui.StormPanel\n"
						"panel:FindFirstChild('" +
							button + "', true):EmulateClick()"
					}
				);
				REQUIRE(
					store.SetParent(probe, store.FindFirstChild(Players[player]->Player(), "PlayerScripts"))
				);
			});
			for (int frame = 0; frame < 40; frame++)
				Frame();
		}

		std::string Size() {
			AttributeValue value;
			Worlds.Enter(Server, [&](Store &store) {
				const Entity state =
					store.FindFirstChild(store.FindFirstRoot("ReplicatedStorage"), "StormState");
				REQUIRE(engine::ecs::GetAttribute(store, state, Name("Size"), value));
			});
			return value.String;
		}
	};
}

TEST_CASE(
	"a player's panel steers the server's tornado and the camera stays with them", "[studio][tornado]"
) {
	StormTheatre theatre;
	const size_t player = theatre.Join("player");
	bool shows = false;
	for (int frame = 0; frame < 600 && !shows; frame++) {
		theatre.Frame();
		theatre.On(player, [&](Store &store) { shows = theatre.Panel(store, player) != NULL_ENTITY; });
	}
	REQUIRE(shows);
	theatre.On(player, [&](Store &store) {
		CHECK(Store::IsPredicted(theatre.Panel(store, player)));
		CHECK(store.CountMatching<engine::scene::WeatherVortex>() == 1);
		const auto *active = store.Resource<engine::scene::ActiveCamera>();
		REQUIRE(active != nullptr);
		CHECK(store.Get<engine::scene::Camera>(active->Entity)->Type == engine::scene::CameraType::Custom);
	});

	theatre.Click(player, "EF1");
	CHECK(theatre.Size() == "EF1");
	theatre.Click(player, "Monster");
	CHECK(theatre.Size() == "Monster");

	// The storm comes over the player and throws them down. The camera follows, over the grass.
	theatre.Click(player, "Come to me");
	bool thrown = false;
	bool limp = false;
	for (int frame = 0; frame < 1800 && !thrown; frame++) {
		theatre.Frame();
		theatre.Worlds.Enter(theatre.Server, [&](Store &store) {
			store.Each<const engine::scene::RagdollController>(
				[&](Entity, const engine::scene::RagdollController &ragdoll) { limp = limp || ragdoll.Limp; }
			);
		});
		theatre.On(player, [&](Store &store) {
			const auto *active = store.Resource<engine::scene::ActiveCamera>();
			const auto *subject = store.Get<engine::scene::CameraSubject>(active->Entity);
			thrown = subject != nullptr && store.Alive(subject->Target) &&
					 store.InstanceNameOf(subject->Target) == Name("Storm eye");
		});
	}
	CHECK(limp);
	REQUIRE(thrown);
	theatre.On(player, [](Store &store) {
		CHECK(store.CountMatching<engine::scene::RagdollController>() == 1);
	});
	for (int frame = 0; frame < 45; frame++)
		theatre.Frame();
	theatre.On(player, [&](Store &store) {
		const auto *body = store.Get<engine::scene::Character>(
			engine::scene::CharacterOf(store, theatre.Players[player]->Player())
		);
		REQUIRE(body != nullptr);
		const auto root = store.Get<engine::scene::Transform>(body->Root)->Frame.Position;
		const auto eye =
			store.Get<engine::scene::Transform>(store.Resource<engine::scene::ActiveCamera>()->Entity)
				->Frame.Position;
		CHECK((eye - root).Magnitude() < 30.0f);
		CHECK(eye.Y > 1.5f);
	});
}
