// The film Tuft without a picture, in Studio's Play. Each player has a film of their own: the
// server holds none of it and sends none of it. And one player sees it from its first shot to the
// first again: every set stands in the world when its shot comes, and Tuft is where the eye was
// said to be a tick before.

#include "Theatre.hpp"

#include <engine/scene/Components.hpp>

#include <cmath>
#include <optional>
#include <set>
#include <utility>

TEST_SUITE_ID("studio.e2e.tuft")
TEST_TIER("e2e")
TEST_DEPENDS("studio.playlink")
TEST_DEPENDS("engine.scripthost.scripting")

namespace {
	using engine::core::Vector3;
	using engine::ecs::AttributeValue;
	using namespace studio::test;

	AttributeValue Told(const Store &world, Entity instance, std::string_view name) {
		AttributeValue value;
		if (instance != NULL_ENTITY) (void)engine::ecs::GetAttribute(world, instance, Name(name), value);
		return value;
	}

	size_t DescendantsOf(const Store &world, Entity instance) {
		size_t count = 0;
		world.EachDescendant(instance, [&](Entity) { ++count; });
		return count;
	}

	// Where the first drawn thing under `instance` is. A model has a place too, and stays at the middle
	// of the world while its parts move.
	std::optional<Vector3> PlaceOf(const Store &world, Entity instance) {
		std::optional<Vector3> place;
		world.EachDescendant(instance, [&](Entity thing) {
			if (place || !world.Has<engine::scene::Visual>(thing)) return;
			if (const auto *at = world.Get<engine::scene::Transform>(thing)) place = at->Frame.Position;
		});
		return place;
	}

	// What the film says of itself to the cameras of its player.
	struct Eye {
		double Shot = 0.0;
		double Shots = 0.0;
		std::string Set;
		Vector3 From;
		double Fov = 0.0;
		bool Open = false;
	};

	Eye EyeOf(const Store &world) {
		const Entity eye = world.FindFirstChild(engine::scene::WorkspaceOf(world), "TuftEye");
		return {
			Told(world, eye, "Shot").Double,
			Told(world, eye, "Shots").Double,
			Told(world, eye, "Set").String,
			Told(world, eye, "Frame").CFrame.Position,
			Told(world, eye, "Fov").Double,
			Told(world, eye, "Open").Bool,
		};
	}

	struct TuftScreening : Theatre {
		using Theatre::Theatre;

		Eye See(size_t player) {
			Eye eye;
			On(player, [&](Store &store) { eye = EyeOf(store); });
			return eye;
		}

		// Goes on until the player's film is on the screen.
		bool Begins(size_t player, int frames) {
			for (int frame = 0; frame < frames; frame++) {
				Frame();
				if (See(player).Open) return true;
			}
			return false;
		}
	};
}

// With the plain set that stands in where no other is there, which is made in a moment.
TEST_CASE("every player of Tuft has a film of their own", "[studio][examples][replication]") {
	TuftScreening theatre("Tuft", [](Store &store, Entity program) {
		for (const char *set : {"Village", "Woods", "Valley", "Coast", "Cave", "Undersea"}) {
			const Entity folder = store.FindFirstChild(program, std::string("TuftSet") + set);
			INFO(set);
			REQUIRE(folder != NULL_ENTITY);
			store.Destroy(folder);
		}
	});
	const size_t first = theatre.Join("first");
	REQUIRE(theatre.Begins(first, 1200));
	const double start = theatre.See(first).Shot;
	// To its second shot.
	for (int frame = 0; frame < 600 && theatre.See(first).Shot == start; frame++)
		theatre.Frame();
	const double later = theatre.See(first).Shot;
	REQUIRE(later != start);

	// One who comes late has the start.
	const size_t second = theatre.Join("second");
	REQUIRE(theatre.Begins(second, 1200));
	CHECK(theatre.See(second).Shot == start);

	for (const size_t player : {first, second})
		theatre.On(player, [](Store &store) {
			CHECK(PartsIn(store) > 15);
			CHECK(store.FindFirstChild(engine::scene::WorkspaceOf(store), "Tuft") != NULL_ENTITY);
		});
	theatre.Worlds.Enter(theatre.Server, [](Store &store) {
		CHECK(PartsIn(store) == 0);
		// The one every world has.
		CHECK(store.CountMatching<engine::scene::Camera>() == 1);
		const Entity workspace = engine::scene::WorkspaceOf(store);
		for (const char *own : {"TuftEye", "Tuft", "TuftCamera1"})
			CHECK(store.FindFirstChild(workspace, own, true) == NULL_ENTITY);
	});

	// And a film that plays sends nothing.
	const uint64_t sent = theatre.Sent(second);
	const uint64_t all = theatre.Players[second]->Report().TotalBytes;
	const Vector3 from = theatre.See(second).From;
	for (int frame = 0; frame < 120; frame++)
		theatre.Frame();
	CHECK((theatre.See(second).From - from).Magnitude() > 0.01f);
	CHECK(theatre.Sent(second) == sent);
	CHECK(theatre.Players[second]->Report().TotalBytes - all < 120 * 64);
}

TEST_CASE("the film Tuft plays through every cut and begins again", "[slow][studio][examples]") {
	// The film moves on its own clock, so long ticks only make it play faster.
	TuftScreening theatre(
		"Tuft",
		[](Store &store, Entity program) {
			AttributeValue value;
			value.Type = engine::ecs::PropertyType::Bool;
			value.Bool = true;
			REQUIRE(engine::ecs::SetAttribute(store, program, Name("MakeFirst"), value));
		},
		10
	);
	const size_t player = theatre.Join("player");
	REQUIRE(theatre.Begins(player, 6000));
	const int shots = int(theatre.See(player).Shots);
	REQUIRE(shots > 0);
	CHECK(theatre.See(player).Shot == 1.0);

	// Cameras and skies hear of a cut a tick late, so the film names every eye a tick before
	// Tuft is moved for it: the eye of one tick belongs to the Tuft of the next, all the time.
	// An id may lie between two, as 16.5 does.
	std::set<double> seen;
	int cuts = 0, strayed = 0;
	double last = 0.0;
	Eye next = theatre.See(player);
	for (int tick = 0; tick < 3000 && cuts <= shots; ++tick) {
		theatre.Frame();
		const Eye eye = std::exchange(next, theatre.See(player));
		INFO("shot " << eye.Shot << " in " << eye.Set);
		theatre.On(player, [&](Store &world) {
			const Entity workspace = engine::scene::WorkspaceOf(world);
			const Entity actor = world.FindFirstChild(workspace, "Tuft");
			REQUIRE(actor != NULL_ENTITY);
			const auto at = PlaceOf(world, actor);
			REQUIRE(at);
			INFO("Tuft at " << at->X << ' ' << at->Y << ' ' << at->Z);
			// The sets are much further apart than this.
			const bool there = (*at - eye.From).Magnitude() < 200.0f;
			strayed += !there;
			if (eye.Shot == last) return;

			// In order, and after the last one the first again.
			CHECK((eye.Shot > last || int(seen.size()) == shots));
			last = eye.Shot;
			++cuts;
			seen.insert(eye.Shot);
			CHECK(there);

			const Entity place = world.FindFirstChild(workspace, "Set " + eye.Set);
			REQUIRE(place != NULL_ENTITY);
			CHECK(DescendantsOf(world, place) > 0);
			CHECK(std::isfinite(eye.From.X + eye.From.Y + eye.From.Z));
			CHECK(eye.Fov > 5.0);
			CHECK(eye.Fov < 120.0);
			// One of the two that take turns.
			size_t actors = 0;
			world.EachChild(actor, [&](Entity) { ++actors; });
			CHECK(actors == 1);
		});
	}
	CHECK(strayed == 0);
	CHECK(int(seen.size()) == shots);
	// All of them, and the first once more.
	CHECK(cuts == shots + 1);
}
