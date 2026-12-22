// What contact reports and contact rules cost a tick.
//
// Every row steps its own copy of 4,000 boxes in stacks of four on a floor, kept
// awake by a small push that turns round each tick. The rows differ only in what
// each box asks to hear and in the rules the world holds, so a row less the
// "nothing asked" row of its group is the cost of that choice.
//
// The "hopping" rows throw an eighth of the boxes off the floor each tick, so
// contacts begin and end all the time. A standing contact reports neither.
//
// Every row runs on one thread, so it is the work and not how busy the machine
// was. The hook lines before the rows say how many contacts and reports there are.

#include "../tests/fixtures/SteppingScene.hpp"
#include "HookNumbers.hpp"

#include <engine/core/Name.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/ContactReporting.hpp>
#include <engine/scene/materials/SurfaceTable.hpp>
#include <engine/testing/Bench.hpp>

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.physics.bench.contact-policy")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::physics::PhysicsWorld;
using engine::physics::testing::BuildScene;
using engine::physics::testing::Layout;
using engine::scene::ContactMatch;
using engine::scene::ContactReporting;
using engine::scene::ContactRule;
using engine::testing::Consume;

namespace contact_policy_bench {
	constexpr size_t BODIES = 4000;
	constexpr size_t TICKS = 20;
	constexpr size_t SETTLE_TICKS = 60;
	constexpr size_t MATERIALS = 64;

	enum class Asked { Default, Nothing, Persisted, Impacts };
	enum class Rules { None, Surfaces, Materials, Groups, OneWay };

	struct Case {
		const char *Label;
		Asked Reports = Asked::Default;
		Rules Policy = Rules::None;
		bool Hopping = false;
	};

	void Step(Store &store, bool hopping) {
		const uint64_t tick = store.Time().Tick;
		const float push = (tick & 1u) == 0 ? 0.2f : -0.2f;
		size_t index = 0;
		store.Each<engine::scene::Motion>([&](Entity, engine::scene::Motion &motion) {
			motion.Linear.Y -= 9.81f / 60.0f;
			motion.Linear.X += push;
			if (hopping && (index + tick) % 8 == 0) motion.Linear.Y = 0.5f;
			index++;
		});
		engine::physics::testing::Tick(store);
	}

	void Author(Store &store, const Case &wanted) {
		if (wanted.Reports != Asked::Default) {
			ContactReporting reporting;
			reporting.Began = reporting.Ended = wanted.Reports != Asked::Nothing;
			reporting.Persisted = wanted.Reports == Asked::Persisted;
			reporting.ImpulseThreshold = wanted.Reports == Asked::Impacts ? 0.001f : 0.0f;
			std::vector<Entity> bodies;
			store.Each<const engine::scene::Motion>([&](Entity body, const engine::scene::Motion &) {
				bodies.push_back(body);
			});
			for (const Entity body : bodies)
				store.Set<ContactReporting>(body, reporting);
		}
		if (wanted.Policy == Rules::None) return;

		// Every box names one of 64 materials, and is in one of 8 groups.
		std::vector<Entity> bodies;
		store.Each<const engine::scene::Motion>([&](Entity body, const engine::scene::Motion &) {
			bodies.push_back(body);
		});
		engine::scene::SurfaceTable table;
		std::vector<Name> materials;
		for (size_t at = 0; at < MATERIALS; at++) {
			materials.emplace_back("bench-material-" + std::to_string(at));
			engine::scene::SurfaceProperties properties;
			properties.Friction = 0.4f + 0.005f * static_cast<float>(at);
			table.Set(materials.back(), properties);
		}
		std::vector<std::string> groups;
		for (size_t at = 0; at < 8; at++) {
			groups.push_back("bench-group-" + std::to_string(at));
			engine::scene::RegisterCollisionGroup(store, groups.back());
		}
		for (size_t at = 0; at < bodies.size(); at++) {
			store.Set<engine::scene::Surface>(bodies[at], {.Material = materials[at % MATERIALS]});
			engine::scene::SetCollisionGroup(
				engine::scene::CollisionGroupsOf(store),
				*store.GetMutable<engine::scene::Collider>(bodies[at]),
				Name(groups[at % groups.size()])
			);
		}
		const auto rule = [&](ContactMatch match, Name first, Name second, bool oneWay) {
			ContactRule wants;
			wants.Match = match;
			wants.First = first;
			wants.Second = second;
			wants.OneWay = oneWay;
			if (!oneWay) wants.Friction = 0.6f;
			if (!table.SetRule(wants)) throw std::runtime_error("contact-policy: a rule was refused");
		};
		// Box `at + 1` lies on box `at`, the side a one-way rule holds it from.
		if (wanted.Policy == Rules::Materials || wanted.Policy == Rules::OneWay)
			for (size_t at = 0; at < MATERIALS; at++)
				rule(
					ContactMatch::Material,
					materials[(at + 1) % MATERIALS],
					materials[at],
					wanted.Policy == Rules::OneWay
				);
		if (wanted.Policy == Rules::Groups)
			for (size_t first = 0; first < groups.size(); first++)
				for (size_t second = first; second < groups.size(); second++)
					rule(ContactMatch::Group, Name(groups[first]), Name(groups[second]), false);
		store.SetResource(table);
	}

	void Run(const Case &wanted, std::unique_ptr<Store> &store) {
		if (store == nullptr) {
			store = BuildScene(Layout::Stacks, BODIES, 4.0f);
			Author(*store, wanted);
			for (size_t tick = 0; tick < SETTLE_TICKS; tick++)
				Step(*store, wanted.Hopping);
			engine::physics::bench::PrintHookNumbers(*store, wanted.Label, [&](Store &scene) {
				Step(scene, wanted.Hopping);
			});
		}
		for (size_t tick = 0; tick < TICKS; tick++)
			Step(*store, wanted.Hopping);
		Consume(store->Resource<PhysicsWorld>()->Reports().size());
	}
}

using namespace contact_policy_bench;

#define CONTACT_POLICY_ROW(label, ...)                                                                       \
	BENCH(label, TICKS) {                                                                                    \
		static std::unique_ptr<Store> store;                                                                 \
		Run(Case{label __VA_OPT__(, ) __VA_ARGS__}, store);                                                  \
	}

CONTACT_POLICY_ROW("Standing contacts · nothing asked", Asked::Nothing)
CONTACT_POLICY_ROW("Standing contacts · began and ended, the default")
CONTACT_POLICY_ROW("Standing contacts · a report each step", Asked::Persisted)
CONTACT_POLICY_ROW("Standing contacts · an impulse threshold", Asked::Impacts)
CONTACT_POLICY_ROW("Hopping boxes · nothing asked", Asked::Nothing, Rules::None, true)
CONTACT_POLICY_ROW("Hopping boxes · began and ended, the default", Asked::Default, Rules::None, true)
CONTACT_POLICY_ROW("Contact rules · 64 surfaces and no rule", Asked::Default, Rules::Surfaces)
CONTACT_POLICY_ROW("Contact rules · 64 surfaces and 64 material rules", Asked::Default, Rules::Materials)
CONTACT_POLICY_ROW("Contact rules · 64 surfaces and 36 group rules", Asked::Default, Rules::Groups)
CONTACT_POLICY_ROW("Contact rules · 64 surfaces and 64 one-way rules", Asked::Default, Rules::OneWay)
