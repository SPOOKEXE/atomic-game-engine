// The film of the reef without a picture, in Studio's Play. Each player has a film of their own: the
// server holds none of it and sends none of it. One player sees every shot in order and then the first
// again, and the keys hold it and step through it.

#include "Theatre.hpp"

#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/meshes/InstanceGroup.hpp>

#include <cmath>
#include <set>

TEST_SUITE_ID("studio.e2e.reef")
TEST_TIER("e2e")
TEST_DEPENDS("studio.playlink")
TEST_DEPENDS("engine.scripthost.scripting")

namespace {
	using engine::core::Vector3;
	using engine::ecs::AttributeValue;
	using engine::scene::KeyCode;
	using namespace studio::test;

	struct Seen {
		int Shot = 0;
		int Shots = 0;
		double Seconds = 0.0;
		bool Open = false;
		size_t Parts = 0;
		// Points of its instance groups, which the corals are.
		size_t Plants = 0;
		Vector3 Eye;
	};

	struct ReefScreening : Theatre {
		// The parts of the reef to make, all of them if it is empty.
		explicit ReefScreening(std::string only, double rate = RATE)
			: Theatre(
				  "Reef",
				  [only](Store &store, Entity program) {
					  if (only.empty()) return;
					  AttributeValue value;
					  value.Type = engine::ecs::PropertyType::String;
					  value.String = only;
					  REQUIRE(engine::ecs::SetAttribute(store, program, Name("Only"), value));
				  },
				  rate
			  ) {}

		Seen See(size_t player) {
			Seen seen;
			On(player, [&](Store &store) {
				const Entity root = store.FindFirstChild(engine::scene::WorkspaceOf(store), "Reef");
				if (root == NULL_ENTITY) return;
				const auto told = [&](const char *name) {
					AttributeValue value;
					(void)engine::ecs::GetAttribute(store, root, Name(name), value);
					return value;
				};
				seen.Shot = int(told("Shot").Double);
				seen.Shots = int(told("Shots").Double);
				seen.Seconds = told("Seconds").Double;
				seen.Open = told("Open").Bool;
				seen.Parts = PartsIn(store, "Reef");
				store.EachDescendant(root, [&](Entity entity) {
					if (const auto *group = store.Get<engine::scene::InstanceGroup>(entity))
						seen.Plants += engine::scene::InstancePointCount(*group);
				});
				const auto *active = store.Resource<engine::scene::ActiveCamera>();
				if (active == nullptr) return;
				if (const auto *at = store.Get<engine::scene::Transform>(active->Entity))
					seen.Eye = at->Frame.Position;
			});
			return seen;
		}

		bool Begins(size_t player, int frames = 1200) {
			for (int frame = 0; frame < frames; frame++) {
				Frame();
				if (See(player).Open) return true;
			}
			return false;
		}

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
		}
	};
}

TEST_CASE("every player dives over the reef on their own", "[studio][examples][replication]") {
	ReefScreening theatre("Water");
	const size_t first = theatre.Join("first");
	REQUIRE(theatre.Begins(first));
	for (int frame = 0; frame < 60; frame++)
		theatre.Frame();
	CHECK(theatre.See(first).Seconds > 0.8);

	// Who comes later has the start, and the keys of one do nothing to the other.
	const size_t second = theatre.Join("second");
	REQUIRE(theatre.Begins(second));
	CHECK(theatre.See(second).Seconds < 0.8);
	theatre.Press(first, KeyCode::Right);
	theatre.Frame();
	CHECK(theatre.See(first).Shot == 2);
	CHECK(theatre.See(second).Shot == 1);
	theatre.Press(first, KeyCode::Left);
	theatre.Frame();
	CHECK(theatre.See(first).Shot == 1);
	theatre.Press(first, KeyCode::Space);
	for (int frame = 0; frame < 30; frame++)
		theatre.Frame();
	const Seen held = theatre.See(first);
	for (int frame = 0; frame < 30; frame++)
		theatre.Frame();
	CHECK(std::abs(theatre.See(first).Seconds - held.Seconds) < 1e-3);
	CHECK((theatre.See(first).Eye - held.Eye).Magnitude() < 1e-3f);

	theatre.Worlds.Enter(theatre.Server, [](Store &store) {
		CHECK(PartsIn(store) == 0);
		CHECK(store.FindFirstChild(engine::scene::WorkspaceOf(store), "Reef") == NULL_ENTITY);
	});
	const uint64_t sent = theatre.Sent(second);
	const Vector3 from = theatre.See(second).Eye;
	for (int frame = 0; frame < 120; frame++)
		theatre.Frame();
	CHECK((theatre.See(second).Eye - from).Magnitude() > 0.01f);
	CHECK(theatre.Sent(second) == sent);
}

TEST_CASE("the reef's film plays through every shot and begins again", "[slow][studio][examples]") {
	// It moves on its own clock, so long ticks only make it play faster.
	ReefScreening theatre("", 10);
	const size_t player = theatre.Join("player");
	REQUIRE(theatre.Begins(player, 6000));
	const Seen start = theatre.See(player);
	REQUIRE(start.Shots > 0);
	CHECK(start.Shot == 1);
	// Sea floor, fish and beasts are there, and the corals.
	CHECK(start.Parts > 60);
	CHECK(start.Plants > 20000);

	std::set<int> shown;
	int last = 0, cuts = 0;
	for (int tick = 0; tick < 2400 && cuts <= start.Shots; ++tick) {
		const Seen seen = theatre.See(player);
		INFO("shot " << seen.Shot << " at " << seen.Seconds);
		// Under the waves and over the deep, wherever it is.
		CHECK(seen.Eye.Y < 0.0f);
		CHECK(seen.Eye.Y > -30.0f);
		CHECK(std::isfinite(seen.Eye.X + seen.Eye.Z));
		if (seen.Shot != last) {
			CHECK(seen.Shot == last % start.Shots + 1);
			last = seen.Shot;
			shown.insert(last);
			++cuts;
		}
		theatre.Frame();
	}
	CHECK(int(shown.size()) == start.Shots);
	CHECK(cuts == start.Shots + 1);
}
