#include <engine/core/Hooks.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Observation.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/spatial/HashGrid.hpp>
#include <engine/spatial/LayerMask.hpp>
#include <engine/testing/CountedWork.hpp>
#include <engine/testing/Suite.hpp>

// Private: the pair list's retained capacity and the two indexes' rebuild
// counts are what several cases here assert on, and no module outside this one
// has any business reaching them.
#include "PipelineInternals.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.physics.broadphase")
TEST_TIER("fast")
// The boxes handed to the index come from here, and a wrong bound is a dropped
// pair rather than a visible failure.
TEST_DEPENDS("engine.physics.shapes")
// The pair list and the two indexes live on the resource, and its accessors are
// what these cases read.
TEST_DEPENDS("engine.physics.physicsworld")
// The index itself, and the guarantee that two rebuilds of one input iterate
// identically - which is half of why the pair list is reproducible.
TEST_DEPENDS("engine.spatial.hashgrid")
// The overlap query the pair walk is built on.
TEST_DEPENDS("engine.spatial.query")
// Layer and Mask are these, and the filtering rule is stated on both.
TEST_DEPENDS("engine.spatial.layermask")
// Transform, Collider and Motion, and the fact that a Motion is what makes a
// collider dynamic.
TEST_DEPENDS("engine.scene.components")
// The change stamps the static index's staleness is decided from.
TEST_DEPENDS("engine.ecs.changechannel")

using engine::core::CFrame;
using engine::core::Metrics;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::physics::BroadPhase;
using engine::physics::CandidatePair;
using engine::physics::ColliderRecord;
using engine::physics::PairAdmitted;
using engine::physics::PhysicsWorld;
using engine::physics::PipelineInternals;
using engine::physics::PreparePhysicsWorld;
using engine::physics::SyncBroadphase;
using engine::scene::BodyKind;
using engine::scene::Collider;
using engine::scene::Motion;
using engine::scene::RigidBody;
using engine::scene::ShapeKind;
using engine::scene::Simulated;
using engine::scene::Transform;
using engine::spatial::HashGrid;
using engine::spatial::LayerMask;

namespace {
	// One-metre cells, so a coordinate in a case below is also a cell index and
	// nothing here needs arithmetic to read.
	constexpr float UNIT_CELL = 1.0f;

	// Half a metre on each axis, so two colliders a metre apart just touch.
	constexpr Vector3 HALF_METRE{0.5f, 0.5f, 0.5f};

	// How a part is described to the helpers below.
	//
	// An empty label creates an unnamed entity. `Store::Create` hands back the
	// entity already holding a name rather than minting a second, so a case
	// wanting several interchangeable colliders must not name them all the
	// same thing - it would get one entity and a passing test that measured
	// nothing.
	struct Placed {
		std::string_view Label;
		Vector3 Position;
		bool Moving = true;
		LayerMask Layer = LayerMask::Only(0);
		LayerMask Mask = LayerMask::All();
	};

	Entity Place(Store &store, const Placed &placed) {
		const Entity entity = placed.Label.empty() ? store.Create() : store.Create(placed.Label);
		store.Set<Transform>(entity, Transform{CFrame{placed.Position}});

		Collider collider;
		collider.Shape = ShapeKind::Box;
		collider.Extent = HALF_METRE;
		collider.Layer = placed.Layer;
		collider.Mask = placed.Mask;
		store.Set<Collider>(entity, collider);

		// A `Motion` is what makes a collider one the world may move, and
		// therefore which of the two indexes it lands in. `MakePart` says the
		// same thing from the other end: an anchored part gets neither
		// `RigidBody` nor `Motion`.
		if (placed.Moving) {
			store.Set<Motion>(entity, Motion{});
		}
		return entity;
	}

	// Records the physics stages, so a case can ask which index the sync chose.
	void Step(Store &store) {
		store.AskHooks(engine::core::HookConsumer::Host, engine::core::HookFamily::Physics);
		SyncBroadphase(store);
		BroadPhase(store);
	}

	bool TreeActive(const Store &store) {
		return engine::physics::LastPhysicsValue(store, engine::physics::PhysicsField::TreeActive) == 1u;
	}

	const PhysicsWorld &WorldOf(const Store &store) {
		return *store.Resource<PhysicsWorld>();
	}

	// The pairs as label strings, so two scenes built in different orders - and
	// therefore holding different entity ids - can be compared at all.
	std::vector<std::pair<std::string, std::string>> Labelled(const Store &store) {
		std::vector<std::pair<std::string, std::string>> named;
		for (const CandidatePair &pair : WorldOf(store).Pairs()) {
			named.emplace_back(std::string(store.NameOf(pair.A)), std::string(store.NameOf(pair.B)));
		}
		// The pair list is already sorted by entity id; sorting by label is a
		// second, id-independent order so that two different insertion orders
		// are comparable at all.
		for (auto &entry : named) {
			if (entry.second < entry.first) {
				std::swap(entry.first, entry.second);
			}
		}
		std::sort(named.begin(), named.end());
		return named;
	}

	struct GridFallbackResult {
		std::vector<std::pair<uint64_t, uint64_t>> Pairs;
		bool TreeActive = true;
		bool ParallelUsed = false;
	};

	class ScopedJobs {
	  public:
		explicit ScopedJobs(unsigned workers) : PreviousWorkers(engine::parallel::Jobs::WorkerCount()) {
			engine::parallel::Jobs::Stop();
			if (workers != 0) {
				engine::parallel::Jobs::Start(workers);
			}
		}

		~ScopedJobs() {
			engine::parallel::Jobs::Stop();
			if (PreviousWorkers != 0) {
				engine::parallel::Jobs::Start(PreviousWorkers);
			}
		}

	  private:
		unsigned PreviousWorkers = 0;
	};

	GridFallbackResult PairsAfterGridFallback(unsigned workers) {
		ScopedJobs jobs{workers};

		Store store("broadphase.parallel-grid");
		PreparePhysicsWorld(store, UNIT_CELL);
		for (size_t index = 0; index < HashGrid::PARALLEL_MINIMUM_PROXIES / 2; index++) {
			const float x = static_cast<float>(index) * 3.0f;
			Place(store, Placed{"", Vector3{x, 0.0f, 0.0f}});
			Place(store, Placed{"", Vector3{x + 0.2f, 0.0f, 0.0f}});
		}

		// The first synchronisation builds the dynamic tree. The second has no
		// compatible prior recovery stream, so it deliberately exercises the
		// large dynamic grid fallback and its dispatcher adapter.
		Step(store);
		Place(store, Placed{"", Vector3{100000.0f, 0.0f, 0.0f}});
		Metrics::Clear();
		Step(store);

		GridFallbackResult result;
		result.TreeActive = TreeActive(store);
		const auto parallelUsed = Metrics::GetGauge("spatial.grid.parallel.used");
		result.ParallelUsed = parallelUsed.has_value() && parallelUsed->Value == 1.0;
		for (const CandidatePair &pair : WorldOf(store).Pairs()) {
			result.Pairs.emplace_back(pair.A.Id, pair.B.Id);
		}
		return result;
	}
}

TEST_CASE("two overlapping colliders are one candidate pair", "[physics][broadphase]") {
	Store store("broadphase.overlap");
	PreparePhysicsWorld(store, UNIT_CELL);

	const Entity left = Place(store, Placed{"left", Vector3::Zero});
	const Entity right = Place(store, Placed{"right", Vector3{0.5f, 0.0f, 0.0f}});
	Place(store, Placed{"far", Vector3{20.0f, 0.0f, 0.0f}});

	Step(store);

	const auto pairs = WorldOf(store).Pairs();
	REQUIRE(pairs.size() == 1);
	CHECK(pairs[0].A.Id == std::min(left.Id, right.Id));
	CHECK(pairs[0].B.Id == std::max(left.Id, right.Id));
}

TEST_CASE(
	"large dynamic grid fallback is deterministic with and without workers", "[physics][broadphase][parallel]"
) {
	const GridFallbackResult inlineResult = PairsAfterGridFallback(0);
	const GridFallbackResult pooledResult = PairsAfterGridFallback(2);

	REQUIRE_FALSE(inlineResult.TreeActive);
	REQUIRE_FALSE(pooledResult.TreeActive);
	REQUIRE_FALSE(inlineResult.ParallelUsed);
	REQUIRE(pooledResult.ParallelUsed);
	REQUIRE(inlineResult.Pairs.size() == HashGrid::PARALLEL_MINIMUM_PROXIES / 2);
	REQUIRE(pooledResult.Pairs == inlineResult.Pairs);
}

TEST_CASE(
	"broadphase memory shrinks live rows and bounds retained batch storage", "[physics][broadphase][memory]"
) {
	ScopedJobs jobs{2};
	Store store("broadphase.memory");
	PreparePhysicsWorld(store, 2.0f);
	std::vector<Entity> bodies;
	const auto grow = [&] {
		bodies.clear();
		bodies.reserve(2048);
		for (size_t pair = 0; pair < 1024; pair++) {
			const float x = static_cast<float>(pair) * 4.0f;
			bodies.push_back(Place(store, Placed{"", Vector3{x, 0.0f, 0.0f}}));
			bodies.push_back(Place(store, Placed{"", Vector3{x + 0.2f, 0.0f, 0.0f}}));
		}
	};
	const auto forceGrid = [&] {
		Step(store);
		bodies.push_back(Place(store, Placed{"", Vector3{100000.0f, 0.0f, 0.0f}}));
		Step(store);
	};

	grow();
	forceGrid();
	PhysicsWorld &world = *store.ResourceMutable<PhysicsWorld>();
	const auto warmed = world.MemoryStats();
	REQUIRE(world.Pairs().size() == 1024);
	const auto &batches = PipelineInternals::SourcedPairBatches(world);
	REQUIRE(batches.size() >= 2);
	REQUIRE(std::any_of(batches.begin(), batches.end(), [](const auto &batch) { return !batch.empty(); }));

	for (Entity entity : bodies) {
		store.Destroy(entity);
	}
	Step(store);
	const auto shrunk = world.MemoryStats();
	REQUIRE(world.Pairs().empty());
	REQUIRE(shrunk.Broadphase().LiveBytes < warmed.Broadphase().LiveBytes);

	grow();
	forceGrid();
	const auto regrown = world.MemoryStats();
	REQUIRE(world.Pairs().size() == 1024);
	REQUIRE(regrown.Broadphase().RetainedBytes <= warmed.Broadphase().RetainedBytes);
}

TEST_CASE("a body is never paired with itself", "[physics][broadphase]") {
	// The dynamic query finds the querying proxy in its own index, every time.
	// Dropping it is one comparison and forgetting it is a body the solver
	// pushes against itself.
	Store store("broadphase.self");
	PreparePhysicsWorld(store, UNIT_CELL);

	Place(store, Placed{"only", Vector3::Zero});
	Step(store);

	CHECK(WorldOf(store).Pairs().empty());
}

TEST_CASE("a pair is reported once however many cells it spans", "[physics][broadphase]") {
	// A collider wider than a cell appears in several buckets. `spatial`
	// reports it from the first shared cell of the walk, and this is the case
	// that fails if that de-duplication is ever traded for a visited stamp - or
	// if the pair walk stops keeping each unordered pair exactly once.
	Store store("broadphase.spanning");
	PreparePhysicsWorld(store, UNIT_CELL);

	const Entity wide = store.Create("wide");
	store.Set<Transform>(wide, Transform{CFrame{Vector3::Zero}});
	Collider slab;
	slab.Extent = Vector3{6.0f, 0.5f, 6.0f};
	store.Set<Collider>(wide, slab);
	store.Set<Motion>(wide, Motion{});

	Place(store, Placed{"small", Vector3{2.0f, 0.0f, 2.0f}});

	Step(store);

	CHECK(WorldOf(store).Pairs().size() == 1);
}

TEST_CASE("pairs come out sorted by the smaller id then the larger", "[physics][broadphase]") {
	// **A determinism requirement, not tidiness.** Sequential impulse is
	// order-dependent, so an unsorted pair list makes the solver visit contacts
	// in a different order between runs and `just determinism` fails a long way
	// from here.
	Store store("broadphase.sorted");
	PreparePhysicsWorld(store, UNIT_CELL);

	// **The rows are laid out against the ids on purpose.** A cluster built in
	// id order comes out of the pair walk already ascending, so the sort would
	// be free to be missing and this case would still pass - it did, the first
	// time it was written. Adding the colliders in reverse makes the walk emit
	// descending ids, which nothing but the sort can put right.
	std::vector<Entity> entities;
	for (int index = 0; index < 6; index++) {
		const Entity entity = store.Create();
		store.Set<Transform>(entity, Transform{CFrame{Vector3{static_cast<float>(index) * 0.4f, 0, 0}}});
		entities.push_back(entity);
	}
	for (auto at = entities.rbegin(); at != entities.rend(); ++at) {
		Collider collider;
		collider.Extent = HALF_METRE;
		store.Set<Collider>(*at, collider);
		store.Set<Motion>(*at, Motion{});
	}

	Step(store);

	const auto pairs = WorldOf(store).Pairs();
	REQUIRE(pairs.size() > 1);
	CHECK(std::is_sorted(pairs.begin(), pairs.end()));

	for (const CandidatePair &pair : pairs) {
		CHECK(pair.A.Id < pair.B.Id);
	}
	CHECK(std::adjacent_find(pairs.begin(), pairs.end()) == pairs.end());
}

TEST_CASE("the pair list does not depend on the order colliders entered", "[physics][broadphase]") {
	// The sharp form of the determinism requirement. Both scenes create the
	// same entities in the same order, so the ids are identical; only the order
	// the rows entered the collider archetype differs, which is what changes
	// the order the index is built in and therefore the order pairs are found.
	// The resulting list has to be byte-identical, not merely equivalent.
	const auto run = [](const char *name, bool reversed) {
		Store store(name);
		PreparePhysicsWorld(store, UNIT_CELL);

		std::vector<Entity> entities;
		for (int index = 0; index < 8; index++) {
			const Entity entity = store.Create();
			store.Set<Transform>(entity, Transform{CFrame{Vector3{static_cast<float>(index) * 0.4f, 0, 0}}});
			entities.push_back(entity);
		}

		// The collider is what moves a row into the queried archetype, so
		// adding it in a different order lays the rows out differently while
		// leaving every entity id exactly where it was.
		if (reversed) {
			std::reverse(entities.begin(), entities.end());
		}
		for (const Entity entity : entities) {
			Collider collider;
			collider.Extent = HALF_METRE;
			store.Set<Collider>(entity, collider);
			store.Set<Motion>(entity, Motion{});
		}

		Step(store);

		std::vector<CandidatePair> pairs;
		for (const CandidatePair &pair : store.Resource<PhysicsWorld>()->Pairs()) {
			pairs.push_back(pair);
		}
		return pairs;
	};

	const std::vector<CandidatePair> forward = run("broadphase.order.forward", false);
	const std::vector<CandidatePair> backward = run("broadphase.order.backward", true);

	REQUIRE_FALSE(forward.empty());
	REQUIRE(forward.size() == backward.size());
	for (size_t index = 0; index < forward.size(); index++) {
		CHECK(forward[index] == backward[index]);
	}
}

TEST_CASE("the same scene built in a different creation order pairs the same", "[physics][broadphase]") {
	// Creating in a different order gives every entity a different id, so the
	// two lists cannot be compared as ids - they are compared as the names the
	// scene gave them, which is what "the same scene" means to anybody but the
	// entity directory.
	const auto run = [](const char *name, bool reversed) {
		Store store(name);
		PreparePhysicsWorld(store, UNIT_CELL);

		std::vector<Placed> scene = {
			Placed{"a", Vector3::Zero},
			Placed{"b", Vector3{0.4f, 0.0f, 0.0f}},
			Placed{"c", Vector3{0.8f, 0.0f, 0.0f}},
			Placed{"floor", Vector3{0.4f, -0.6f, 0.0f}, false},
		};
		if (reversed) {
			std::reverse(scene.begin(), scene.end());
		}
		for (const Placed &placed : scene) {
			Place(store, placed);
		}

		Step(store);
		return Labelled(store);
	};

	const auto forward = run("broadphase.creation.forward", false);
	const auto backward = run("broadphase.creation.backward", true);

	REQUIRE_FALSE(forward.empty());
	CHECK(forward == backward);
}

TEST_CASE("filtering needs both masks and not either", "[physics][broadphase]") {
	// The rule is `a.Mask ∩ b.Layer` **and** `b.Mask ∩ a.Layer`, which is what
	// `scene::Collider::Mask` already claims in its own comment - so the other
	// reading would make that documentation false rather than merely make a
	// different choice.
	const ColliderRecord seer{Entity{1}, LayerMask::Only(0), LayerMask::Only(1)};
	const ColliderRecord seen{Entity{2}, LayerMask::Only(1), LayerMask::None()};
	const ColliderRecord mutual{Entity{3}, LayerMask::Only(1), LayerMask::Only(0)};

	// A sees B and B does not see A.
	CHECK_FALSE(PairAdmitted(seer, seen));
	CHECK_FALSE(PairAdmitted(seen, seer));

	// Both directions, so the pair is admitted.
	CHECK(PairAdmitted(seer, mutual));
	CHECK(PairAdmitted(mutual, seer));
}

TEST_CASE("a one-way mask produces no pair", "[physics][broadphase]") {
	// The same rule through the whole pipeline rather than against the
	// predicate alone: two boxes on top of each other, one of which cannot see
	// the other, are not a pair.
	Store store("broadphase.oneway");
	PreparePhysicsWorld(store, UNIT_CELL);

	Place(store, Placed{"seer", Vector3::Zero, true, LayerMask::Only(0), LayerMask::Only(1)});
	Place(store, Placed{"blind", Vector3{0.2f, 0.0f, 0.0f}, true, LayerMask::Only(1), LayerMask::None()});

	Step(store);
	CHECK(WorldOf(store).Pairs().empty());

	// And the same two, once the second can see the first.
	Store mutualStore("broadphase.mutual");
	PreparePhysicsWorld(mutualStore, UNIT_CELL);

	Place(mutualStore, Placed{"seer", Vector3::Zero, true, LayerMask::Only(0), LayerMask::Only(1)});
	Place(
		mutualStore, Placed{"seen", Vector3{0.2f, 0.0f, 0.0f}, true, LayerMask::Only(1), LayerMask::Only(0)}
	);

	Step(mutualStore);
	CHECK(mutualStore.Resource<PhysicsWorld>()->Pairs().size() == 1);
}

TEST_CASE("a dynamic collider pairs with static geometry", "[physics][broadphase]") {
	Store store("broadphase.static");
	PreparePhysicsWorld(store, UNIT_CELL);

	Place(store, Placed{"crate", Vector3::Zero});
	Place(store, Placed{"floor", Vector3{0.0f, -0.6f, 0.0f}, false});

	Step(store);

	CHECK(WorldOf(store).DynamicColliders() == 1);
	CHECK(WorldOf(store).StaticColliders() == 1);
	CHECK(WorldOf(store).Pairs().size() == 1);
}

TEST_CASE("two static colliders are never a pair", "[physics][broadphase]") {
	// Only the dynamic set is queried. Two overlapping anchored parts are the
	// level author's business, and a contact the solver could not move either
	// half of costs work for nothing.
	Store store("broadphase.twostatic");
	PreparePhysicsWorld(store, UNIT_CELL);

	Place(store, Placed{"wall", Vector3::Zero, false});
	Place(store, Placed{"pillar", Vector3{0.3f, 0.0f, 0.0f}, false});

	Step(store);

	CHECK(WorldOf(store).StaticColliders() == 2);
	CHECK(WorldOf(store).Pairs().empty());
}

TEST_CASE("static geometry that has not moved is not rebuilt", "[physics][broadphase]") {
	// The whole reason there are two indexes. `spatial::HashGrid` is
	// rebuild-only by design, so "only re-insert what moved" is a decision
	// about which set to hand to `Rebuild` - and static geometry, which is most
	// of a world, must not be re-measured every tick.
	Store store("broadphase.staticstable");
	PreparePhysicsWorld(store, UNIT_CELL);

	Place(store, Placed{"crate", Vector3::Zero});
	Place(store, Placed{"floor", Vector3{0.0f, -0.6f, 0.0f}, false});

	Step(store);
	const uint64_t afterFirst = WorldOf(store).StaticRebuilds();
	REQUIRE(afterFirst == 1);

	for (int tick = 0; tick < 20; tick++) {
		Step(store);
	}

	CHECK(WorldOf(store).StaticRebuilds() == afterFirst);

	// The dynamic index, by contrast, is rebuilt every tick - which is what
	// makes the number above worth reading rather than an artefact of nothing
	// running.
	CHECK(WorldOf(store).DynamicRebuilds() == 21);
}

TEST_CASE("still colliders come, move and go one at a time", "[physics][broadphase]") {
	// The grid holds what was there when it was built. What changes since is held
	// beside it, and nothing finds the place a collider has left.
	Store store("broadphase.staticedits");
	PreparePhysicsWorld(store, UNIT_CELL);

	const Entity crate = Place(store, Placed{"crate", Vector3::Zero});
	const Entity wall = Place(store, Placed{"wall", Vector3{8.3f, 0.3f, 0.3f}, false});
	Place(store, Placed{"other", Vector3{16.3f, 0.3f, 0.3f}, false});
	Step(store);
	const uint64_t built = WorldOf(store).StaticRebuilds();
	const uint64_t patches = WorldOf(store).StaticPatches();
	const auto step = [&] {
		Step(store);
		// A host clears the change marks every tick.
		store.ClearChanges();
	};
	step();
	const auto under = [&](float x) -> Entity {
		const auto hit = engine::physics::Raycast(
			store, engine::core::Ray{Vector3{x, 5.0f, 0.3f}, Vector3{0.0f, -1.0f, 0.0f}}, 20.0f
		);
		return hit.has_value() ? hit->Owner : engine::ecs::NULL_ENTITY;
	};
	const auto place = [&](Entity entity, float x, float y) {
		store.Set<Transform>(entity, Transform{CFrame{Vector3{x, y, 0.3f}}});
	};

	// Within the cells it already covers, it is moved where it is.
	place(wall, 8.31f, 0.3f);
	step();
	CHECK(WorldOf(store).StaticPatches() == patches + 1);
	CHECK(WorldOf(store).LooseColliders() == 0);
	CHECK(under(8.31f) == wall);

	// Into others, and back over where the grid first had it.
	place(wall, 12.3f, 0.3f);
	step();
	CHECK(WorldOf(store).LooseColliders() == 1);
	CHECK(under(12.3f) == wall);
	CHECK(under(8.3f) == engine::ecs::NULL_ENTITY);
	place(wall, 0.0f, -0.6f);
	step();
	REQUIRE(WorldOf(store).Pairs().size() == 1);
	CHECK(WorldOf(store).Pairs()[0].A == crate);

	// One made and one destroyed in a tick, then one put in the place left.
	const Entity added = Place(store, Placed{"added", Vector3{20.3f, 0.3f, 0.3f}, false});
	store.Destroy(wall);
	step();
	CHECK(WorldOf(store).StaticColliders() == 2);
	CHECK(WorldOf(store).Pairs().empty());
	CHECK(under(20.3f) == added);
	const Entity again = Place(store, Placed{"again", Vector3{8.3f, 0.3f, 0.3f}, false});
	store.Remove<Collider>(added);
	step();
	CHECK(under(8.3f) == again);
	CHECK(under(20.3f) == engine::ecs::NULL_ENTITY);

	// What it collides with may change and its place not.
	Collider collider = *store.Get<Collider>(again);
	collider.Layer = engine::spatial::LayerMask{2};
	store.Set<Collider>(again, collider);
	step();
	Collider picky = *store.Get<Collider>(crate);
	picky.Mask = engine::spatial::LayerMask{2};
	store.Set<Collider>(crate, picky);
	store.Set<Transform>(crate, Transform{CFrame{Vector3{8.3f, 1.0f, 0.3f}}});
	step();
	CHECK(WorldOf(store).Pairs().size() == 1);

	CHECK(WorldOf(store).StaticRebuilds() == built);
}

TEST_CASE("still colliders that stay cost the static index no work", "[physics][broadphase]") {
	Store store("broadphase.stillwork");
	PreparePhysicsWorld(store, UNIT_CELL);
	std::vector<Entity> walls;
	for (int index = 0; index < 40; ++index)
		walls.push_back(Place(store, Placed{"", Vector3{float(index) * 3.0f, 0.0f, 0.0f}, false}));
	Step(store);
	store.ClearChanges();
	Step(store);

	const auto still = engine::testing::CountWork([&] { Step(store); });
	for (const char *mark :
		 {"physics.broadphase.still.grid",
		  "physics.broadphase.still.gather",
		  "physics.broadphase.still.members",
		  "physics.broadphase.still.edit",
		  "physics.broadphase.moving.index"}) {
		INFO(mark);
		CHECK(still[mark].Hits == 0);
	}

	store.Set<Transform>(walls[7], Transform{CFrame{Vector3{0.0f, 9.0f, 0.0f}}});
	const auto moved = engine::testing::CountWork([&] { Step(store); });
	CHECK(moved["physics.broadphase.still.edit"].Visited == 1);
	CHECK(moved["physics.broadphase.still.edit"].Changed == 1);
	CHECK(moved["physics.broadphase.still.gather"].Hits == 0);

	// One that is written as it was is looked at, and nothing of it is new.
	store.ClearChanges();
	Step(store);
	store.Set<Transform>(walls[7], Transform{CFrame{Vector3{0.0f, 9.0f, 0.0f}}});
	const auto same = engine::testing::CountWork([&] { Step(store); });
	CHECK(same["physics.broadphase.still.edit"].Visited == 1);
	CHECK(same["physics.broadphase.still.edit"].Changed == 0);
}

TEST_CASE("a collider that gains a motion leaves the static index", "[physics][broadphase]") {
	// The case that would otherwise pair a body with itself: for one tick the
	// entity is in the freshly built dynamic index and still in the stale
	// static one. The count check notices within the same tick, and the pair
	// walk drops a self-pair anyway.
	Store store("broadphase.becamedynamic");
	PreparePhysicsWorld(store, UNIT_CELL);

	const Entity crate = Place(store, Placed{"crate", Vector3::Zero, false});
	Step(store);
	REQUIRE(WorldOf(store).StaticColliders() == 1);

	store.Set<Motion>(crate, Motion{});
	Step(store);

	CHECK(WorldOf(store).DynamicColliders() == 1);
	CHECK(WorldOf(store).StaticColliders() == 0);
	CHECK(WorldOf(store).Pairs().empty());
}

TEST_CASE("a scripted kinematic collider does not rebuild static geometry", "[physics][broadphase]") {
	// A kinematic body keeps the established awake-body archetype for the
	// dynamic broadphase, while its body kind keeps it immovable in contacts.
	// This is the state the Magic projectile runtime uses instead of rewriting
	// the static index every frame.
	Store store("broadphase.kinematic");
	PreparePhysicsWorld(store, UNIT_CELL);

	const Entity projectile = Place(store, Placed{"projectile", Vector3::Zero, false});
	Place(store, Placed{"terrain", Vector3{0.0f, -0.6f, 0.0f}, false});
	store.Set<Simulated>(projectile, Simulated{});
	store.Set<Motion>(projectile, Motion{});
	store.Set<RigidBody>(projectile, RigidBody{.Kind = BodyKind::Kinematic});

	Step(store);
	const uint64_t settled = WorldOf(store).StaticRebuilds();
	REQUIRE(WorldOf(store).DynamicColliders() == 1);
	REQUIRE(WorldOf(store).StaticColliders() == 1);
	// A World clears frame-local change bits before systems run. Do the same in
	// this direct system test so initial terrain construction cannot be mistaken
	// for a new static transform on every later sync.
	store.ClearChanges();

	for (int tick = 0; tick < 60; tick++) {
		store.Set<Transform>(projectile, Transform{CFrame{Vector3{static_cast<float>(tick), 0.0f, 0.0f}}});
		Step(store);
	}

	CHECK(WorldOf(store).StaticRebuilds() == settled);
	CHECK(WorldOf(store).DynamicColliders() == 1);
	CHECK(WorldOf(store).StaticColliders() == 1);
}

TEST_CASE("a moving object without a collider does not rebuild static geometry", "[physics][broadphase]") {
	// A camera orbiting every tick is in neither index. The Magic demo's camera
	// rebuilt 5,000 static terrain colliders each tick before this held.
	Store store("broadphase.colliderless");
	PreparePhysicsWorld(store, UNIT_CELL);

	Place(store, Placed{"terrain", Vector3{0.0f, -0.6f, 0.0f}, false});
	const Entity eye = store.Create();
	store.Set<Transform>(eye, Transform{});
	Step(store);
	const uint64_t settled = WorldOf(store).StaticRebuilds();
	store.ClearChanges();

	for (int tick = 0; tick < 10; tick++) {
		store.Set<Transform>(eye, Transform{CFrame{Vector3{static_cast<float>(tick), 5.0f, 0.0f}}});
		Step(store);
	}

	CHECK(WorldOf(store).StaticRebuilds() == settled);
	CHECK(WorldOf(store).StaticColliders() == 1);
}

TEST_CASE("parenting a moving part beside static geometry keeps the static index", "[physics][broadphase]") {
	// Parenting relinks the new sibling and the parent, so their tree rows change
	// although no static collider changed owner. Magic parents a kinematic
	// projectile beside its terrain every few ticks.
	const auto instance = engine::ecs::Classes::RegisterInstanceRoot();
	Store store("broadphase.parenting");
	PreparePhysicsWorld(store, UNIT_CELL);
	const auto placeUnder = [&](Entity parent, Vector3 position, bool moving) {
		const Entity entity = store.CreateInstance(instance);
		REQUIRE(store.SetParent(entity, parent));
		store.Set<Transform>(entity, Transform{CFrame{position}});
		Collider collider;
		collider.Shape = ShapeKind::Box;
		collider.Extent = HALF_METRE;
		store.Set<Collider>(entity, collider);
		if (moving) store.Set<Motion>(entity, Motion{});
	};
	const Entity root = store.CreateInstance(instance, "Root");
	placeUnder(root, Vector3{0.0f, -0.6f, 0.0f}, false);
	Step(store);
	const uint64_t settled = WorldOf(store).StaticRebuilds();
	store.ClearChanges();

	for (int tick = 0; tick < 4; tick++) {
		placeUnder(root, Vector3{2.0f, 0.0f, 0.0f}, true);
		Step(store);
		store.ClearChanges();
	}

	CHECK(WorldOf(store).StaticRebuilds() == settled);
	CHECK(WorldOf(store).StaticColliders() == 1);
	CHECK(WorldOf(store).DynamicColliders() == 4);
}

TEST_CASE("marking the static set dirty forces one rebuild", "[physics][broadphase]") {
	// The escape hatch for a transform written through a raw column pointer,
	// which advances no per-row stamp and is therefore invisible to the change
	// channel. Calling it when nothing moved costs one rebuild; not calling it
	// when something did is a collider that collides where it used to be.
	Store store("broadphase.markdirty");
	PreparePhysicsWorld(store, UNIT_CELL);

	Place(store, Placed{"floor", Vector3::Zero, false});
	Step(store);
	const uint64_t settled = WorldOf(store).StaticRebuilds();

	store.ResourceMutable<PhysicsWorld>()->MarkStaticDirty();
	Step(store);
	CHECK(WorldOf(store).StaticRebuilds() == settled + 1);

	Step(store);
	CHECK(WorldOf(store).StaticRebuilds() == settled + 1);
}

TEST_CASE("the pair list is cleared and not freed", "[physics][broadphase]") {
	// The property for exactly these lists: a steady scene stops allocating
	// after its first tick.
	Store store("broadphase.capacity");
	PreparePhysicsWorld(store, UNIT_CELL);

	for (int index = 0; index < 8; index++) {
		Place(store, Placed{{}, Vector3{static_cast<float>(index) * 0.4f, 0.0f, 0.0f}});
	}
	Step(store);

	PhysicsWorld &world = *store.ResourceMutable<PhysicsWorld>();
	const size_t capacity = PipelineInternals::Pairs(world).capacity();
	const void *storage = PipelineInternals::Pairs(world).data();
	REQUIRE(capacity > 0);

	// Move everything apart, so the next tick produces no pairs at all.
	store.Each<Transform>([](Entity, Transform &transform) {
		transform.Frame.Position = transform.Frame.Position * 100.0f;
	});
	store.MarkAllChanged<Transform>();
	Step(store);

	CHECK(world.Pairs().empty());
	CHECK(PipelineInternals::Pairs(world).capacity() == capacity);
	CHECK(static_cast<const void *>(PipelineInternals::Pairs(world).data()) == storage);
}

TEST_CASE("an empty world produces no pairs and no candidates", "[physics][broadphase]") {
	Store store("broadphase.empty");
	PreparePhysicsWorld(store, UNIT_CELL);

	Step(store);

	CHECK(WorldOf(store).DynamicColliders() == 0);
	CHECK(WorldOf(store).StaticColliders() == 0);
	CHECK(WorldOf(store).Pairs().empty());
	CHECK_FALSE(TreeActive(store));
	Step(store);
	CHECK(WorldOf(store).Pairs().empty());
	CHECK_FALSE(TreeActive(store));
}

TEST_CASE("the dynamic index falls back to the grid then recovers the tree", "[physics][broadphase]") {
	Store store("broadphase.dynamicindexrecovery");
	PreparePhysicsWorld(store, UNIT_CELL);
	const Entity first = Place(store, Placed{"first", Vector3::Zero});
	const Entity second = Place(store, Placed{"second", Vector3{0.5f, 0.0f, 0.0f}});
	Step(store);
	REQUIRE(TreeActive(store));
	REQUIRE(WorldOf(store).Pairs().size() == 1);

	store.Set<Transform>(first, Transform{CFrame{Vector3{10.0f, 0.0f, 0.0f}}});
	store.Set<Transform>(second, Transform{CFrame{Vector3{10.5f, 0.0f, 0.0f}}});
	Step(store);
	REQUIRE_FALSE(TreeActive(store));
	REQUIRE(WorldOf(store).Pairs().size() == 1);

	for (size_t tick = 0; tick < 32; tick++) {
		Step(store);
	}
	CHECK(TreeActive(store));
	CHECK(WorldOf(store).Pairs().size() == 1);
}

TEST_CASE("size-only motion delays dynamic tree recovery", "[physics][broadphase]") {
	Store store("broadphase.dynamicindexsize");
	PreparePhysicsWorld(store, UNIT_CELL);
	const Entity first = Place(store, Placed{"first", Vector3::Zero});
	const Entity second = Place(store, Placed{"second", Vector3{0.5f, 0.0f, 0.0f}});
	Step(store);
	REQUIRE(TreeActive(store));

	Collider firstCollider = *store.Get<Collider>(first);
	Collider secondCollider = *store.Get<Collider>(second);
	firstCollider.Extent = Vector3{2.0f, 2.0f, 2.0f};
	secondCollider.Extent = Vector3{2.0f, 2.0f, 2.0f};
	store.Set<Collider>(first, firstCollider);
	store.Set<Collider>(second, secondCollider);
	Step(store);
	REQUIRE_FALSE(TreeActive(store));
	REQUIRE(WorldOf(store).Pairs().size() == 1);

	for (size_t tick = 0; tick < 31; tick++) {
		Step(store);
	}
	CHECK_FALSE(TreeActive(store));
	Step(store);
	CHECK(TreeActive(store));
	CHECK(WorldOf(store).Pairs().size() == 1);
}

TEST_CASE("static colliders edited one at a time pair as ones gathered afresh", "[physics][broadphase]") {
	// One world keeps its static set up from what changed, the other is made to
	// read all of it every tick.
	Store kept("broadphase.editparity");
	Store gathered("broadphase.gatherparity");
	std::vector<Entity> walls[2];
	for (Store *store : {&kept, &gathered})
		PreparePhysicsWorld(*store, UNIT_CELL);

	size_t loose = 0, settled = 0;
	for (int tick = 0; tick < 150; tick++) {
		for (int side = 0; side < 2; side++) {
			Store &store = side == 0 ? kept : gathered;
			std::vector<Entity> &held = walls[side];
			store.ClearChanges();
			if (tick % 25 == 0) {
				// A row of walls, more than the tree may hold beside a small grid.
				for (int index = 0; index < 1200; index++)
					held.push_back(Place(store, Placed{"", Vector3{index * 1.5f, 0.0f, tick * 0.5f}, false}));
				for (int index = 0; index < 20; index++)
					Place(store, Placed{"", Vector3{index * 3.0f + 0.4f, 0.8f, tick * 0.5f}});
			}
			for (size_t index = tick % 3; index < held.size(); index += 7) {
				const Entity wall = held[index];
				const Vector3 at = store.Get<Transform>(wall)->Frame.Position;
				const float swing = static_cast<float>((tick + index) % 7) * 0.4f - 1.2f;
				if (index % 5 == 0) {
					store.Destroy(wall);
					held[index] = held.back();
					held.pop_back();
				} else if (index % 5 == 1) {
					// Let go, and anchored again some ticks later.
					if (store.Has<Motion>(wall))
						store.Remove<Motion>(wall);
					else
						store.Set<Motion>(wall, Motion{});
				} else {
					store.Set<Transform>(wall, Transform{CFrame{at + Vector3{swing, 0.0f, 0.0f}}});
				}
			}
		}
		PipelineInternals::StaticStale(const_cast<PhysicsWorld &>(WorldOf(gathered))) = true;
		const uint64_t before = WorldOf(kept).StaticRebuilds();
		Step(kept);
		Step(gathered);
		settled += WorldOf(kept).StaticRebuilds() - before;
		loose = std::max(loose, WorldOf(kept).LooseColliders());
		REQUIRE(WorldOf(kept).StaticColliders() == WorldOf(gathered).StaticColliders());
		const auto a = WorldOf(kept).Pairs();
		const auto b = WorldOf(gathered).Pairs();
		REQUIRE(std::vector(a.begin(), a.end()) == std::vector(b.begin(), b.end()));
	}
	CHECK(loose > 500);
	CHECK(settled > 1);
	CHECK(settled < 20);
}

TEST_CASE("a blast through still colliders leaves what a fresh gather finds", "[physics][broadphase]") {
	// A crater rewrites a share of the ground in one tick, between ticks that
	// touch a few parts of it. One world follows the edits on workers, the other
	// reads all of its colliders every tick on one thread.
	struct Side {
		explicit Side(const char *name) : World(name) {
			PreparePhysicsWorld(World, UNIT_CELL);
		}

		Store World;
		std::vector<Entity> Ground;
	};
	Side kept("broadphase.blast.kept"), gathered("broadphase.blast.gathered");
	constexpr size_t SPAN = 60;
	const auto spot = [](size_t at) {
		return Vector3{static_cast<float>(at % SPAN) * 1.25f, 0.0f, static_cast<float>(at / SPAN) * 1.25f};
	};
	for (Side *side : {&kept, &gathered}) {
		for (size_t at = 0; at < SPAN * SPAN; at++)
			side->Ground.push_back(Place(side->World, Placed{"", spot(at), false}));
		for (size_t at = 0; at < 200; at++)
			Place(side->World, Placed{"", spot(at * 17) + Vector3{0.3f, 0.7f, 0.2f}});
	}
	const auto step = [&] {
		{
			ScopedJobs jobs{3};
			Step(kept.World);
		}
		PipelineInternals::StaticStale(*gathered.World.ResourceMutable<PhysicsWorld>()) = true;
		ScopedJobs jobs{0};
		Step(gathered.World);
	};
	const auto same = [&] {
		const auto a = WorldOf(kept.World).Pairs();
		const auto b = WorldOf(gathered.World).Pairs();
		if (!std::equal(a.begin(), a.end(), b.begin(), b.end())) return false;
		for (size_t at = 0; at < SPAN * SPAN; at += 29) {
			const engine::core::Ray ray{spot(at) + Vector3{0.0f, 9.0f, 0.0f}, Vector3{0.0f, -1.0f, 0.0f}};
			const auto first = engine::physics::Raycast(kept.World, ray, 20.0f);
			const auto second = engine::physics::Raycast(gathered.World, ray, 20.0f);
			if (first.has_value() != second.has_value()) return false;
			if (first.has_value() && (first->Owner != second->Owner || first->Distance != second->Distance))
				return false;
		}
		return true;
	};
	step();
	REQUIRE(same());

	uint32_t noise = 0x2F6E2B1u;
	const auto below = [&](size_t count) {
		noise = noise * 1664525u + 1013904223u;
		return static_cast<size_t>(noise >> 8) % count;
	};
	for (int tick = 0; tick < 24; tick++) {
		INFO("tick " << tick);
		const bool blast = tick % 3 == 0;
		const size_t from = below(SPAN * SPAN), edits = blast ? SPAN * SPAN / 3 : 12;
		std::vector<std::pair<size_t, size_t>> script;
		for (size_t edit = 0; edit < edits; edit++)
			script.emplace_back((from + edit) % (SPAN * SPAN), below(8));
		for (Side *side : {&kept, &gathered}) {
			side->World.ClearChanges();
			for (const auto [at, action] : script) {
				Entity &part = side->Ground[at];
				if (action == 0) {
					side->World.Destroy(part);
					part = Place(side->World, Placed{"", spot(at), false});
				} else if (action == 1 && side->World.Has<Motion>(part)) {
					side->World.Remove<Motion>(part);
				} else if (action == 1) {
					side->World.Set<Motion>(part, Motion{});
				} else {
					const Vector3 sunk{0.0f, static_cast<float>(action) * -0.6f, 0.0f};
					side->World.Set<Transform>(part, Transform{CFrame{spot(at) + sunk}});
				}
			}
		}
		const uint64_t built = WorldOf(kept.World).StaticRebuilds();
		step();
		REQUIRE(WorldOf(kept.World).StaticColliders() == WorldOf(gathered.World).StaticColliders());
		REQUIRE(same());
		// Many at once are one new grid. A few go beside the one there is.
		CHECK(WorldOf(kept.World).StaticRebuilds() == built + (blast ? 1 : 0));
		if (blast) CHECK(WorldOf(kept.World).LooseColliders() == 0);
	}
}

TEST_CASE(
	"a wall moved after the step and before the marks are cleared is found where it went",
	"[physics][broadphase]"
) {
	// As a script's heartbeat and a listener run: after the broad phase of one
	// tick, and the host clears the change marks before the next.
	Store store("broadphase.latewrites");
	PreparePhysicsWorld(store, UNIT_CELL);
	const Entity wall = Place(store, Placed{"wall", Vector3{8.3f, 0.3f, 0.3f}, false});
	const auto found = [&](float x) {
		const auto hit = engine::physics::Raycast(
			store, engine::core::Ray{Vector3{x, 5.0f, 0.3f}, Vector3{0.0f, -1.0f, 0.0f}}, 20.0f
		);
		return hit.has_value() && hit->Owner == wall;
	};
	for (int tick = 0; tick < 4; tick++) {
		store.ClearChanges();
		Step(store);
	}
	REQUIRE(found(8.3f));
	const uint64_t built = WorldOf(store).StaticRebuilds();
	store.Set<Transform>(wall, Transform{CFrame{Vector3{20.3f, 0.3f, 0.3f}}});
	store.ClearChanges();
	Step(store);
	CHECK(found(20.3f));
	CHECK_FALSE(found(8.3f));
	CHECK(WorldOf(store).StaticRebuilds() == built);
}
