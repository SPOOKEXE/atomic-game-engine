// Two players watch Space Demo.luau in Studio's Play. Each has a film of their own, made
// and played on their own side: the server holds none of it and sends none of it, a player
// who comes late starts at the start, and the keys of one do nothing to the other's.
//
// A film starts with what its first shot shows and builds the rest while it plays, so a
// test that cuts into another set, or counts parts, waits for it.
//
// The sets are the grey ones, which build in a moment. That the finished ones build on a
// player's side is the case at the end.

#include "Theatre.hpp"

#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("studio.e2e.space-demo")
TEST_TIER("e2e")
TEST_DEPENDS("studio.playlink")
TEST_DEPENDS("engine.scripthost.scripting")

namespace {
	using Catch::Approx;
	using engine::ecs::AttributeValue;
	using engine::scene::KeyCode;
	using namespace studio::test;

	constexpr float TICK = 1.0f / float(RATE);
	constexpr const char *SETS[] = {"SetExterior", "SetPassage", "SetBays", "SetBreach"};

	// The film with the grey sets, or with the finished ones.
	struct SpaceScreening : Theatre {
		explicit SpaceScreening(bool standIns)
			: Theatre("Space Demo", [standIns](Store &store, Entity program) {
				  if (!standIns) return;
				  AttributeValue value;
				  value.Type = engine::ecs::PropertyType::Bool;
				  value.Bool = true;
				  REQUIRE(engine::ecs::SetAttribute(store, program, Name("StandIns"), value));
			  }) {}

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

		// Goes on until every set stands on the player's side.
		bool Stands(size_t player, int frames = 1200) {
			for (int frame = 0; frame < frames; frame++) {
				size_t standing = 0;
				On(player, [&](Store &store) {
					for (const char *set : SETS)
						standing += PartsIn(store, set) > 0 ? 1 : 0;
				});
				if (standing == std::size(SETS)) return true;
				Frame();
			}
			return false;
		}

		// Goes on until the player's film is at a shot.
		bool Reaches(size_t player, int shot, int frames = 1200) {
			for (int frame = 0; frame < frames; frame++) {
				if (See(player).Shot == shot) return true;
				Frame();
			}
			return false;
		}

		// A piece of the outside that only some shots show: how many parts it has, and how many
		// of them are to be seen.
		struct Piece {
			size_t Parts = 0;
			size_t Shown = 0;
		};

		Piece Look(size_t player, const char *name) {
			Piece piece;
			On(player, [&](Store &store) {
				const Entity set = store.FindFirstChild(engine::scene::WorkspaceOf(store), "SetExterior");
				const Entity root = set == NULL_ENTITY ? set : store.FindFirstChild(set, name);
				if (root == NULL_ENTITY) return;
				store.EachDescendant(root, [&](Entity entity) {
					bool visible = false;
					if (!store.GetProperty(entity, Name("Visible"), &visible, sizeof(visible))) return;
					piece.Parts++;
					piece.Shown += visible ? 1 : 0;
				});
			});
			return piece;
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
	};
}

TEST_CASE("every player of the space demo has a film of their own", "[studio][examples][replication]") {
	SpaceScreening theatre(true);
	const size_t first = theatre.Join("first");
	REQUIRE(theatre.Begins(first));
	CHECK(theatre.See(first).Shot == 1);
	// Into the station, where the sun stands elsewhere. Its set may still be missing, and the
	// cut then comes as soon as it stands.
	for (int step = 0; step < 5; step++)
		theatre.Press(first, KeyCode::Right);
	CHECK(theatre.Reaches(first, 6));
	REQUIRE(theatre.Stands(first));

	// One who comes late has the start, and the other's film does not wait for that.
	const auto before = theatre.See(first);
	const size_t second = theatre.Join("second");
	REQUIRE(theatre.Begins(second));
	CHECK(theatre.See(second).Shot == 1);
	CHECK(theatre.See(second).Seconds < 1);
	const auto after = theatre.See(first);
	CHECK((after.Shot > before.Shot || after.Seconds > before.Seconds));
	REQUIRE(theatre.Stands(second));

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
	SpaceScreening theatre(false);
	const size_t player = theatre.Join("player");
	REQUIRE(theatre.Begins(player, 6000));
	CHECK(theatre.See(player).Shot == 1);
	theatre.On(player, [](Store &store) {
		CHECK(PartsIn(store, "SetExterior") > 100);
		// The film does not wait for what its first shot does not show.
		CHECK(PartsIn(store, "SetBreach") == 0);
	});
	CHECK(theatre.Look(player, "Gantry").Parts == 0);
	CHECK(theatre.Look(player, "Tug").Parts == 0);

	// What a later shot brings stands unseen until that shot, and no cut waits for it.
	const double began = theatre.See(player).Seconds;
	int frames = 0;
	size_t early = 0;
	while (theatre.See(player).Shot < 3 && frames < 1200) {
		theatre.Frame();
		frames++;
		if (theatre.See(player).Shot < 3)
			early += theatre.Look(player, "Gantry").Shown + theatre.Look(player, "Tug").Shown;
	}
	CHECK(early == 0);
	CHECK(frames * double(TICK) == Approx(10 - began).margin(3 * TICK));
	CHECK(theatre.Look(player, "Gantry").Shown > 10);
	CHECK(theatre.Look(player, "Tug").Shown == 0);
	REQUIRE(theatre.Reaches(player, 4));
	CHECK(theatre.Look(player, "Gantry").Shown == 0);
	CHECK(theatre.Look(player, "Tug").Shown > 10);

	// The first shot inside is the sixth, and all sets stand before it.
	REQUIRE(theatre.Stands(player, 6000));
	CHECK(theatre.See(player).Shot < 6);
	theatre.On(player, [](Store &store) {
		// The grey set that stands in for one that failed has a few dozen.
		for (const char *set : SETS) {
			INFO(set << " has " << PartsIn(store, set));
			CHECK(PartsIn(store, set) > 100);
		}
	});
}
