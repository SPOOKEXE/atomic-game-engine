// Rigid assemblies built from both direct WeldConstraints and legacy Welds,
// and the joint cap they share.

#include "LiveWelds.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "WorkBudgetInternal.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Welds.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <random>
#include <stdexcept>
#include <vector>

TEST_SUITE_ID("engine.physics.welds")

using namespace engine;

namespace {
	struct World {
		ecs::Store Store{"physics_welds"};
		ecs::Entity Workspace;

		World() {
			scene::RegisterSceneClasses();
			Workspace = scene::InstallServices(Store);
			physics::PreparePhysicsWorld(Store, 4.0f);
		}

		ecs::Entity Part(const char *name, const core::Vector3 &position, bool anchored = false) {
			const ecs::Entity part = Store.CreateInstance(scene::PartClass(), name);
			Store.SetParent(part, Workspace);
			Store.Set(part, scene::Transform{core::CFrame(position)});
			if (!anchored) {
				Store.Set(part, scene::Simulated{});
				Store.Set(part, scene::Motion{});
			}
			return part;
		}
	};
}

TEST_CASE("WeldConstraint captures and preserves the current relative pose", "[physics][welds]") {
	World world;
	const ecs::Entity first = world.Part("First", {0.0f, 0.0f, 0.0f});
	const ecs::Entity second = world.Part("Second", {3.0f, 1.0f, 0.0f});
	const ecs::Entity weld =
		world.Store.CreateInstance(ecs::Classes::Find(core::Name("WeldConstraint")), "WeldConstraint");
	world.Store.SetParent(weld, first);
	world.Store.Set(weld, scene::WeldConstraint{first, second});

	physics::SolveRigidJoints(world.Store);
	world.Store.GetMutable<scene::Transform>(first)->Frame.Position = {5.0f, 2.0f, 0.0f};
	physics::SolveRigidJoints(world.Store);

	const core::Vector3 position = world.Store.Get<scene::Transform>(second)->Frame.Position;
	CHECK(position.X == 8.0f);
	CHECK(position.Y == 3.0f);
	CHECK(world.Store.Resource<physics::PhysicsWorld>()->RigidlyConnected(first, second));
}

TEST_CASE("legacy Weld uses C0 and C1 against an anchored root", "[physics][welds]") {
	World world;
	const ecs::Entity root = world.Part("Root", {10.0f, 0.0f, 0.0f}, true);
	const ecs::Entity child = world.Part("Child", {0.0f, 0.0f, 0.0f});
	const ecs::Entity weld = world.Store.CreateInstance(ecs::Classes::Find(core::Name("Weld")), "Weld");
	world.Store.SetParent(weld, root);

	scene::JointInstance joint;
	joint.Part0 = root;
	joint.Part1 = child;
	joint.C0 = core::CFrame(core::Vector3{2.0f, 0.0f, 0.0f});
	joint.C1 = core::CFrame(core::Vector3{0.5f, 0.0f, 0.0f});
	world.Store.Set(weld, joint);

	physics::SolveRigidJoints(world.Store);
	CHECK(world.Store.Get<scene::Transform>(child)->Frame.Position.X == 11.5f);
}

TEST_CASE("a rigid chain propagates from one stable root", "[physics][welds]") {
	World world;
	const ecs::Entity first = world.Part("First", {0.0f, 0.0f, 0.0f});
	const ecs::Entity second = world.Part("Second", {2.0f, 0.0f, 0.0f});
	const ecs::Entity third = world.Part("Third", {5.0f, 0.0f, 0.0f});

	for (const auto &[a, b] : {std::pair{first, second}, std::pair{second, third}}) {
		const ecs::Entity weld =
			world.Store.CreateInstance(ecs::Classes::Find(core::Name("WeldConstraint")), "Link");
		world.Store.SetParent(weld, a);
		world.Store.Set(weld, scene::WeldConstraint{a, b});
	}
	physics::SolveRigidJoints(world.Store);
	world.Store.GetMutable<scene::Transform>(first)->Frame.Position.X = 10.0f;
	physics::SolveRigidJoints(world.Store);

	CHECK(world.Store.Get<scene::Transform>(second)->Frame.Position.X == 12.0f);
	CHECK(world.Store.Get<scene::Transform>(third)->Frame.Position.X == 15.0f);
	const physics::PhysicsWorld &physicsWorld = *world.Store.Resource<physics::PhysicsWorld>();
	CHECK(physicsWorld.RigidAssemblyRoot(first) == first);
	CHECK(physicsWorld.RigidAssemblyRoot(second) == first);
	CHECK(physicsWorld.RigidAssemblyRoot(third) == first);
	CHECK(physicsWorld.RigidAssemblyRoot(ecs::NULL_ENTITY) == ecs::NULL_ENTITY);
}

TEST_CASE("disabled and internally connected links produce no constraint collision", "[physics][welds]") {
	World world;
	const ecs::Entity first = world.Part("First", {0.0f, 0.0f, 0.0f});
	const ecs::Entity second = world.Part("Second", {0.5f, 0.0f, 0.0f});
	const ecs::Entity weld =
		world.Store.CreateInstance(ecs::Classes::Find(core::Name("WeldConstraint")), "WeldConstraint");
	world.Store.SetParent(weld, first);
	world.Store.Set(weld, scene::WeldConstraint{first, second});

	physics::SolveRigidJoints(world.Store);
	physics::SyncBroadphase(world.Store);
	physics::BroadPhase(world.Store);
	CHECK(world.Store.Resource<physics::PhysicsWorld>()->Pairs().empty());

	auto disabled = *world.Store.Get<scene::WeldConstraint>(weld);
	disabled.Enabled = false;
	world.Store.Set(weld, disabled);
	physics::SolveRigidJoints(world.Store);
	CHECK_FALSE(world.Store.Resource<physics::PhysicsWorld>()->RigidlyConnected(first, second));
}

TEST_CASE("reverse-ordered rigid chains share one active work limit", "[physics][welds][work-budget]") {
	const auto build = [](World &world) {
		const std::array parts{
			world.Part("Root", {10, 0, 0}, true),
			world.Part("First", {0, 0, 0}),
			world.Part("Second", {0, 0, 0}),
			world.Part("Third", {0, 0, 0}),
		};
		// Reverse edge order forces graph expansion to revisit the chain.
		for (size_t next = parts.size() - 1; next > 0; --next) {
			const auto weld = world.Store.CreateInstance(ecs::Classes::Find(core::Name("Weld")));
			REQUIRE(world.Store.SetParent(weld, world.Workspace));
			scene::JointInstance joint;
			joint.Part0 = parts[next - 1];
			joint.Part1 = parts[next];
			joint.C0 = core::CFrame{core::Vector3{1, 0, 0}};
			world.Store.Set(weld, joint);
		}
		world.Store.AdvanceTick(1.0f / 60.0f);
		return parts;
	};
	World reference;
	const auto parts = build(reference);
	physics::BeginPhysicsWorkTick(reference.Store);
	physics::SolveRigidJoints(reference.Store);
	for (size_t index = 0; index < parts.size(); ++index)
		CHECK(
			reference.Store.Get<scene::Transform>(parts[index])->Frame.Position.X ==
			10.0f + static_cast<float>(index)
		);
	const uint64_t complete = physics::PhysicsWorkBudgetOf(reference.Store)->Used;
	REQUIRE(complete > 0);

	World limited;
	build(limited);
	physics::PhysicsWorkLimits limits;
	limits.WorkPerTick = complete - 1;
	physics::SetPhysicsWorkLimits(limited.Store, limits);
	physics::BeginPhysicsWorkTick(limited.Store);
	REQUIRE_THROWS_AS(physics::SolveRigidJoints(limited.Store), std::runtime_error);
	CHECK(physics::PhysicsWorkBudgetOf(limited.Store)->Blocked);
	CHECK(physics::PhysicsWorkBudgetOf(limited.Store)->ExhaustedStage == physics::PhysicsWorkStage::Welds);
	CHECK(physics::PhysicsWorkBudgetOf(limited.Store)->Used <= limits.WorkPerTick);
	REQUIRE_THROWS_AS(physics::SolveRigidJoints(limited.Store), std::runtime_error);
}

TEST_CASE("disconnected rigid assemblies fit one default tick work limit", "[physics][welds][work-budget]") {
	World world;
	constexpr size_t ASSEMBLIES = 256;
	std::array<ecs::Entity, ASSEMBLIES> roots;
	std::array<ecs::Entity, ASSEMBLIES> children;
	for (size_t index = 0; index < ASSEMBLIES; ++index) {
		roots[index] = world.Part("Foundation", {static_cast<float>(index) * 10, 0, 0}, true);
		children[index] = world.Part("Member", {0, 0, 0});
		const auto weld = world.Store.CreateInstance(ecs::Classes::Find(core::Name("Weld")));
		REQUIRE(world.Store.SetParent(weld, world.Workspace));
		scene::JointInstance joint;
		joint.Part0 = roots[index];
		joint.Part1 = children[index];
		joint.C0 = core::CFrame{core::Vector3{1, 0, 0}};
		world.Store.Set(weld, joint);
	}
	world.Store.AdvanceTick(1.0f / 60.0f);
	physics::BeginPhysicsWorkTick(world.Store);
	// The scheduled pipeline projects joints before and after contact solving.
	for (int projection = 0; projection < 2; ++projection) {
		for (const auto root : roots)
			world.Store.GetMutable<scene::Transform>(root)->Frame.Position.Y += 1;
		REQUIRE_NOTHROW(physics::SolveRigidJoints(world.Store));
		for (size_t index = 0; index < ASSEMBLIES; ++index) {
			const auto &frame = world.Store.Get<scene::Transform>(children[index])->Frame;
			CHECK(
				frame.Position ==
				core::Vector3{static_cast<float>(index) * 10 + 1, static_cast<float>(projection + 1), 0}
			);
			CHECK(
				world.Store.Resource<physics::PhysicsWorld>()->RigidAssemblyRoot(children[index]) ==
				roots[index]
			);
		}
	}
	const auto *budget = physics::PhysicsWorkBudgetOf(world.Store);
	CHECK_FALSE(budget->Blocked);
	CHECK(budget->Used <= budget->Limits.WorkPerTick);
}

// A loop of welds that closes on itself is one body. One that does not is
// switched off whole, whichever link came last, and nothing else with it; when
// the links agree again they hold again.
TEST_CASE("welds in a loop hold together only when they agree", "[physics][welds][work-budget]") {
	World world;
	const auto first = world.Part("First", {0, 0, 0});
	const auto second = world.Part("Second", {0, 0, 0});
	const auto third = world.Part("Third", {0, 0, 0});
	const auto anchor = world.Part("Anchor", {7, 3, -4}, true);
	const core::CFrame firstToSecond{{2, 1, -1}, core::CFrame::Angles(0.3f, -0.2f, 0.1f).Rotation()};
	const core::CFrame secondToAnchor{{-1, 3, 2}, core::CFrame::Angles(-0.4f, 0.1f, 0.5f).Rotation()};
	const core::CFrame anchorToThird{{0, 4, 0}, core::CFrame::Angles(0.2f, 0.7f, -0.3f).Rotation()};
	const auto link = [&](ecs::Entity part0, ecs::Entity part1, const core::CFrame &relative) {
		const auto weld = world.Store.CreateInstance(ecs::Classes::Find(core::Name("Weld")));
		REQUIRE(world.Store.SetParent(weld, world.Workspace));
		scene::JointInstance joint;
		joint.Part0 = part0;
		joint.Part1 = part1;
		joint.C0 = relative;
		world.Store.Set(weld, joint);
		return weld;
	};
	link(first, second, firstToSecond);
	link(second, anchor, secondToAnchor);
	const ecs::Entity closing = link(first, anchor, firstToSecond * secondToAnchor);
	link(anchor, third, anchorToThird);
	const scene::Motion anchorMotion{{2, 3, 4}, {0.1f, 0.2f, -0.1f}};
	world.Store.Set(anchor, anchorMotion);
	world.Store.AdvanceTick(1.0f / 60.0f);
	physics::BeginPhysicsWorkTick(world.Store);
	const physics::PhysicsWorld &solved = *world.Store.Resource<physics::PhysicsWorld>();

	const core::CFrame anchorFrame{{-3, 5, 9}, core::CFrame::Angles(-0.1f, 0.3f, 0.6f).Rotation()};
	world.Store.Set(anchor, scene::Transform{anchorFrame});
	physics::SolveRigidJoints(world.Store);
	const core::CFrame expectedSecond = anchorFrame * secondToAnchor.Inverse();
	for (const auto &[part, expected] :
		 {std::pair{first, expectedSecond * firstToSecond.Inverse()},
		  std::pair{second, expectedSecond},
		  std::pair{third, anchorFrame * anchorToThird}}) {
		CHECK(world.Store.Get<scene::Transform>(part)->Frame.FuzzyEq(expected, 1e-5f));
		CHECK(solved.RigidAssemblyRoot(part) == anchor);
		const auto *motion = world.Store.Get<scene::Motion>(part);
		REQUIRE(motion != nullptr);
		CHECK(motion->Angular == anchorMotion.Angular);
		CHECK(motion->Linear.FuzzyEq(
			anchorMotion.Linear + anchorMotion.Angular.Cross(expected.Position - anchorFrame.Position), 1e-5f
		));
	}

	scene::JointInstance joint = *world.Store.Get<scene::JointInstance>(closing);
	joint.C0.Position.X += 0.1f;
	world.Store.Set(closing, joint);
	physics::SolveRigidJoints(world.Store);
	CHECK(solved.RigidAssemblyRoot(first) == ecs::NULL_ENTITY);
	CHECK(solved.RigidAssemblyRoot(second) == ecs::NULL_ENTITY);
	CHECK(solved.RigidAssemblyRoot(third) == anchor);

	joint.C0.Position.X -= 0.1f;
	world.Store.Set(closing, joint);
	physics::SolveRigidJoints(world.Store);
	CHECK(solved.RigidAssemblyRoot(first) == anchor);
	CHECK(solved.RigidAssemblyRoot(second) == anchor);
}

// Past the joint cap a world keeps simulating: the lowest joint ids are solved,
// the rest sit out as if disabled, and removing joints admits the next ones
// with the pose they were created with. Two identical worlds agree.
TEST_CASE("joints past the cap sit out and are admitted again", "[physics][welds][work-budget]") {
	constexpr size_t PAIRS = 5;
	constexpr uint64_t CAP = 3;
	struct Capped {
		World Rig;
		ecs::Scheduler Systems;
		std::array<ecs::Entity, PAIRS> Children{};
		std::array<ecs::Entity, PAIRS> Welds{};

		Capped() {
			for (size_t index = 0; index < PAIRS; ++index) {
				const float x = static_cast<float>(index) * 10.0f;
				const ecs::Entity root = Rig.Part("Root", {x, 0, 0}, true);
				Children[index] = Rig.Part("Child", {x, -2, 0});
				Rig.Store.Set(Children[index], scene::Motion{{1, 0, 0}, core::Vector3::Zero});
				Welds[index] =
					Rig.Store.CreateInstance(ecs::Classes::Find(core::Name("WeldConstraint")), "Link");
				REQUIRE(Rig.Store.SetParent(Welds[index], root));
				Rig.Store.Set(Welds[index], scene::WeldConstraint{root, Children[index]});
			}
			physics::PhysicsWorkLimits limits;
			limits.Joints = CAP;
			physics::SetPhysicsWorkLimits(Rig.Store, limits);
			physics::RegisterPhysicsSystems(Systems);
		}

		float Drift(size_t index) const {
			return Rig.Store.Get<scene::Transform>(Children[index])->Frame.Position.X -
				   static_cast<float>(index) * 10.0f;
		}
	};

	Capped world;
	Capped twin;
	for (int tick = 0; tick < 3; ++tick) {
		REQUIRE_NOTHROW(world.Systems.Tick(world.Rig.Store, 1.0f / 60.0f));
		REQUIRE_NOTHROW(twin.Systems.Tick(twin.Rig.Store, 1.0f / 60.0f));
	}
	CHECK_FALSE(physics::PhysicsWorkBudgetOf(world.Rig.Store)->Blocked);
	const auto *admission = world.Rig.Store.Resource<scene::JointAdmission>();
	REQUIRE(admission != nullptr);
	CHECK(admission->Joints == PAIRS);
	CHECK(admission->Inactive == PAIRS - CAP);
	CHECK(admission->LastAdmitted == world.Welds[CAP - 1].Id);
	for (size_t index = 0; index < PAIRS; ++index) {
		INFO(index);
		const bool solved = index < CAP;
		CHECK(scene::JointAdmitted(world.Rig.Store, world.Welds[index]) == solved);
		CHECK(
			world.Rig.Store.Resource<physics::PhysicsWorld>()->RigidlyConnected(
				world.Rig.Store.Get<scene::WeldConstraint>(world.Welds[index])->Part0, world.Children[index]
			) == solved
		);
		// A weld holds the pose its parts had before anything moved; a joint
		// left out keeps drifting every tick.
		CHECK(world.Drift(index) == Catch::Approx(solved ? 0.0f : 3.0f / 60.0f).margin(1e-5));
		CHECK(world.Drift(index) == twin.Drift(index));
	}

	// Two removals bring the count to the cap: every remaining weld solves and
	// snaps its child back to the offset it was created with.
	world.Rig.Store.DestroyInstance(world.Welds[0]);
	world.Rig.Store.DestroyInstance(world.Welds[1]);
	REQUIRE_NOTHROW(world.Systems.Tick(world.Rig.Store, 1.0f / 60.0f));
	admission = world.Rig.Store.Resource<scene::JointAdmission>();
	CHECK(admission->Joints == CAP);
	CHECK(admission->Inactive == 0);
	for (size_t index = 2; index < PAIRS; ++index) {
		INFO(index);
		CHECK(scene::JointAdmitted(world.Rig.Store, world.Welds[index]));
		CHECK(world.Drift(index) == Catch::Approx(0.0f).margin(1e-5));
	}
}

// Joints kept in storage are templates. They are never solved, and they take no
// place under the joint cap, even with lower ids than every joint in Workspace.
TEST_CASE(
	"joints in storage are not solved and take no place under the cap", "[physics][welds][work-budget]"
) {
	World world;
	const ecs::Entity storage =
		scene::ServiceOf(world.Store, ecs::Classes::Find(core::Name("ServerStorage")));
	for (int index = 0; index < 3; ++index) {
		const ecs::Entity root = world.Part("StoredRoot", {0, 50, 0}, true);
		const ecs::Entity child = world.Part("StoredChild", {0, 48, 0});
		REQUIRE(world.Store.SetParent(root, storage));
		REQUIRE(world.Store.SetParent(child, root));
		const ecs::Entity weld =
			world.Store.CreateInstance(ecs::Classes::Find(core::Name("WeldConstraint")), "Link");
		REQUIRE(world.Store.SetParent(weld, root));
		world.Store.Set(weld, scene::WeldConstraint{root, child});
	}
	const ecs::Entity root = world.Part("Root", {0, 0, 0}, true);
	const ecs::Entity child = world.Part("Child", {0, -2, 0});
	world.Store.Set(child, scene::Motion{{1, 0, 0}, core::Vector3::Zero});
	const ecs::Entity weld =
		world.Store.CreateInstance(ecs::Classes::Find(core::Name("WeldConstraint")), "Link");
	REQUIRE(world.Store.SetParent(weld, root));
	world.Store.Set(weld, scene::WeldConstraint{root, child});

	physics::PhysicsWorkLimits limits;
	limits.Joints = 1;
	physics::SetPhysicsWorkLimits(world.Store, limits);
	ecs::Scheduler systems;
	physics::RegisterPhysicsSystems(systems);
	for (int tick = 0; tick < 3; ++tick)
		REQUIRE_NOTHROW(systems.Tick(world.Store, 1.0f / 60.0f));

	// Nothing past the cap, so no admission was recorded at all.
	const auto *admission = world.Store.Resource<scene::JointAdmission>();
	CHECK((admission == nullptr || admission->Inactive == 0));
	// The Workspace weld is admitted and holds its child.
	CHECK(scene::JointAdmitted(world.Store, weld));
	CHECK(world.Store.Get<scene::Transform>(child)->Frame.Position.X == Catch::Approx(0.0f).margin(1e-5));
}

TEST_CASE(
	"a weld between anchored parts costs no joint and holds once one is let go", "[physics][welds][budget]"
) {
	constexpr size_t STILL = 12;
	World world;
	ecs::Scheduler systems;
	physics::PhysicsWorkLimits limits;
	limits.Joints = 2;
	physics::SetPhysicsWorkLimits(world.Store, limits);
	physics::RegisterPhysicsSystems(systems);
	const auto link = [&](ecs::Entity first, ecs::Entity second) {
		const ecs::Entity weld =
			world.Store.CreateInstance(ecs::Classes::Find(core::Name("WeldConstraint")), "Link");
		REQUIRE(world.Store.SetParent(weld, first));
		world.Store.Set(weld, scene::WeldConstraint{first, second});
	};
	std::vector<ecs::Entity> bricks;
	for (size_t at = 0; at < STILL; at++) {
		bricks.push_back(world.Part("Brick", {0, static_cast<float>(at) * 2.0f, 0}, true));
		if (at > 0) link(bricks[at - 1], bricks[at]);
	}
	const ecs::Entity first = world.Part("First", {4, 0, 0}), second = world.Part("Second", {4, 2, 0});
	link(first, second);
	const auto *physics = world.Store.Resource<physics::PhysicsWorld>();
	const auto tick = [&] { systems.Tick(world.Store, 1.0f / 60.0f); };

	// Eleven welds that do nothing leave both places to the one that does.
	tick();
	CHECK(physics->RigidlyConnected(first, second));
	CHECK_FALSE(physics->RigidlyConnected(bricks[0], bricks[1]));
	const auto *admission = world.Store.Resource<scene::JointAdmission>();
	CHECK((admission == nullptr || admission->Inactive == 0));

	// Moved while anchored, then let go: it stays where it was put.
	world.Store.Set(bricks[11], scene::Transform{core::CFrame{{1, 22, 0}}});
	tick();
	world.Store.Set(bricks[11], scene::Simulated{});
	world.Store.Set(bricks[11], scene::RigidBody{});
	world.Store.Set(bricks[11], scene::Motion{{3, 0, 0}, {}});
	for (int at = 0; at < 5; at++)
		tick();
	CHECK(physics->RigidlyConnected(bricks[10], bricks[11]));
	CHECK(
		world.Store.Get<scene::Transform>(bricks[11])->Frame.Position.X == Catch::Approx(1.0f).margin(0.1f)
	);
}

TEST_CASE("the kept list of live welds is what a walk of every weld finds", "[physics][welds]") {
	scene::RegisterSceneClasses();
	ecs::Store store("welds.live");
	physics::PreparePhysicsWorld(store);
	std::mt19937 random{0x3E1D};
	const auto below = [&](size_t count) { return random() % count; };
	std::vector<ecs::Entity> parts, rows;
	for (int at = 0; at < 40; at++)
		parts.push_back(store.Create());
	const auto toggle = [&]<class Tag>(ecs::Entity entity, Tag tag) {
		if (store.Has<Tag>(entity))
			store.Remove<Tag>(entity);
		else
			store.Set(entity, tag);
	};
	const auto part = [&] { return below(12) == 0 ? ecs::NULL_ENTITY : parts[below(parts.size())]; };
	physics::LiveWelds live;
	const auto check = [&] {
		std::vector<ecs::Entity> joints, constraints;
		const auto moves = [&](const auto &row) {
			return row.Part0 != ecs::NULL_ENTITY && row.Part1 != ecs::NULL_ENTITY &&
				   (store.Has<scene::Simulated>(row.Part0) || store.Has<scene::Simulated>(row.Part1));
		};
		store.Query<const scene::JointInstance>().Without<scene::OutsideWorld>().Each(
			[&](ecs::Entity row, const scene::JointInstance &joint) {
				if (moves(joint)) joints.push_back(row);
			}
		);
		store.Query<const scene::WeldConstraint>().Without<scene::OutsideWorld>().Each(
			[&](ecs::Entity row, const scene::WeldConstraint &weld) {
				if (moves(weld)) constraints.push_back(row);
			}
		);
		std::ranges::sort(joints, {}, &ecs::Entity::Id);
		std::ranges::sort(constraints, {}, &ecs::Entity::Id);
		live.Sync(store);
		CHECK(std::ranges::equal(live.Joints(), joints));
		CHECK(std::ranges::equal(live.Constraints(), constraints));
	};
	for (int step = 0; step < 1'500; step++) {
		const size_t action = below(10);
		if (action < 3 || rows.empty()) {
			rows.push_back(store.Create());
			if (below(2) == 0) store.Set(rows.back(), scene::JointInstance{.Part0 = part(), .Part1 = part()});
			if (below(2) == 0)
				store.Set(rows.back(), scene::WeldConstraint{.Part0 = part(), .Part1 = part()});
		} else if (action < 5) {
			toggle(parts[below(parts.size())], scene::Simulated{});
		} else if (action == 5) {
			const ecs::Entity row = rows[below(rows.size())];
			if (store.Has<scene::WeldConstraint>(row))
				store.GetMutable<scene::WeldConstraint>(row)->Part1 = part();
		} else if (action == 6) {
			toggle(rows[below(rows.size())], scene::OutsideWorld{});
		} else if (action == 7) {
			toggle(rows[below(rows.size())], scene::JointInstance{.Part0 = part(), .Part1 = part()});
		} else if (action == 8) {
			const size_t at = below(rows.size());
			store.Destroy(rows[at]);
			rows.erase(rows.begin() + std::ptrdiff_t(at));
		} else {
			const size_t at = below(parts.size());
			store.Destroy(parts[at]);
			parts[at] = store.Create();
		}
		if (below(6) == 0) store.ClearChanges();
		if (below(3) == 0) check();
	}
	CHECK(live.Joints().size() > 20);
	CHECK(live.Constraints().size() > 20);
}

TEST_CASE("assemblies kept from the last step are the ones a search finds", "[physics][welds]") {
	// One world keeps its assemblies while its welds hold, the other is made to
	// search for them every step. Both are given the same edits.
	struct Side {
		World Rig;
		ecs::Scheduler Systems;
		std::vector<ecs::Entity> Parts, Links;

		physics::PhysicsWorld &Physics() {
			return *Rig.Store.ResourceMutable<physics::PhysicsWorld>();
		}

		physics::AssemblySource &Source() {
			return physics::PipelineInternals::Solver(Physics()).AssembledFrom;
		}
	};
	Side sides[2];
	std::mt19937 random{0x5EA7};
	const auto below = [&](size_t count) { return static_cast<size_t>(random() % count); };
	const auto limit = [&](uint64_t joints) {
		for (Side &side : sides) {
			physics::PhysicsWorkLimits limits;
			limits.Joints = joints;
			physics::SetPhysicsWorkLimits(side.Rig.Store, limits);
		}
	};
	const auto link = [&](size_t first, size_t second, bool legacy) {
		for (Side &side : sides) {
			ecs::Store &store = side.Rig.Store;
			const ecs::Entity weld = store.CreateInstance(
				ecs::Classes::Find(core::Name(legacy ? "Weld" : "WeldConstraint")), "Link"
			);
			REQUIRE(store.SetParent(weld, side.Rig.Workspace));
			if (legacy) {
				scene::JointInstance joint;
				joint.Part0 = side.Parts[first];
				joint.Part1 = side.Parts[second];
				joint.C0 = core::CFrame(core::Vector3{0, 1.5f, 0});
				store.Set(weld, joint);
			} else {
				store.Set(weld, scene::WeldConstraint{side.Parts[first], side.Parts[second]});
			}
			side.Links.push_back(weld);
		}
	};
	const auto same = [&] {
		for (size_t at = 0; at < sides[0].Parts.size(); at++) {
			const auto *a = sides[0].Rig.Store.Get<scene::Transform>(sides[0].Parts[at]);
			const auto *b = sides[1].Rig.Store.Get<scene::Transform>(sides[1].Parts[at]);
			const auto *c = sides[0].Rig.Store.Get<scene::Motion>(sides[0].Parts[at]);
			const auto *d = sides[1].Rig.Store.Get<scene::Motion>(sides[1].Parts[at]);
			if (std::memcmp(&a->Frame, &b->Frame, sizeof(core::CFrame)) != 0) return false;
			if ((c == nullptr) != (d == nullptr)) return false;
			if (c != nullptr && (std::memcmp(&c->Linear, &d->Linear, sizeof(core::Vector3)) != 0 ||
								 std::memcmp(&c->Angular, &d->Angular, sizeof(core::Vector3)) != 0))
				return false;
		}
		return physics::PhysicsWorkBudgetOf(sides[0].Rig.Store)->Used ==
			   physics::PhysicsWorkBudgetOf(sides[1].Rig.Store)->Used;
	};
	const auto tick = [&] {
		sides[1].Source().Valid = false;
		for (Side &side : sides) {
			REQUIRE_NOTHROW(side.Systems.Tick(side.Rig.Store, 1.0f / 60.0f));
			side.Rig.Store.ClearChanges();
		}
	};

	for (Side &side : sides) {
		physics::RegisterPhysicsSystems(side.Systems);
		for (int at = 0; at < 48; at++) {
			side.Parts.push_back(side.Rig.Part(
				"Part", {static_cast<float>(at % 8) * 1.5f, static_cast<float>(at / 8) * 1.5f, 0}, at % 9 == 0
			));
			if (at % 9 != 0)
				side.Rig.Store.Set(
					side.Parts.back(), scene::Motion{{0.1f * static_cast<float>(at % 5), 0, 0}, {0, 0, 0.2f}}
				);
		}
	}
	for (size_t at = 1; at < 48; at += 2)
		link(at - 1, at, at % 4 == 1);

	size_t kept = 0;
	for (int step = 0; step < 400; step++) {
		INFO("step " << step);
		const size_t action = below(24);
		if (action < 2) {
			const size_t first = below(48);
			link(first, (first + 1 + below(6)) % 48, below(4) == 0);
		} else if (action < 5 && !sides[0].Links.empty()) {
			const size_t at = below(sides[0].Links.size());
			for (Side &side : sides) {
				side.Rig.Store.DestroyInstance(side.Links[at]);
				side.Links.erase(side.Links.begin() + std::ptrdiff_t(at));
			}
		} else if (action == 5 && !sides[0].Links.empty()) {
			const size_t at = below(sides[0].Links.size());
			for (Side &side : sides) {
				ecs::Store &store = side.Rig.Store;
				if (const auto *weld = store.Get<scene::WeldConstraint>(side.Links[at])) {
					scene::WeldConstraint next = *weld;
					next.Enabled = !next.Enabled;
					store.Set(side.Links[at], next);
				} else {
					// Moved by a writer that leaves no mark.
					store.GetMutable<scene::JointInstance>(side.Links[at])->C1.Position.X += 0.1f;
				}
			}
		} else if (action == 6) {
			const size_t at = below(48);
			for (Side &side : sides) {
				ecs::Store &store = side.Rig.Store;
				if (store.Has<scene::Simulated>(side.Parts[at])) {
					store.Remove<scene::Simulated>(side.Parts[at]);
					store.Remove<scene::Motion>(side.Parts[at]);
				} else {
					store.Set(side.Parts[at], scene::Simulated{});
					store.Set(side.Parts[at], scene::Motion{});
				}
			}
		} else if (action == 7) {
			const size_t at = below(48);
			for (Side &side : sides) {
				auto *body = side.Rig.Store.GetMutable<scene::RigidBody>(side.Parts[at]);
				if (body == nullptr) continue;
				body->Kind = body->Kind == scene::BodyKind::Dynamic ? scene::BodyKind::Kinematic
																	: scene::BodyKind::Dynamic;
			}
		} else if (action == 8) {
			const size_t at = below(48);
			for (Side &side : sides) {
				side.Rig.Store.GetMutable<scene::Collider>(side.Parts[at])->Extent.X *= 1.01f;
				if (auto *body = side.Rig.Store.GetMutable<scene::RigidBody>(side.Parts[at]))
					body->Mass *= 1.1f;
			}
		} else if (action == 9) {
			const size_t at = below(48);
			for (Side &side : sides) {
				side.Rig.Store.DestroyInstance(side.Parts[at]);
				side.Parts[at] = side.Rig.Part("Part", {static_cast<float>(at) * 1.5f, 12, 0});
			}
		} else if (action == 10) {
			limit(below(2) == 0 ? 10 : 4'096);
		}
		// A search starts by clearing its edges, so a mark left among them shows
		// whether the step searched again.
		std::vector<physics::RigidEdge> &edges = physics::PipelineInternals::RigidEdges(sides[0].Physics());
		edges.assign(1, physics::RigidEdge{});
		tick();
		if (edges.size() == 1 && edges[0].Owner == ecs::NULL_ENTITY) kept++;
		REQUIRE(same());
	}
	CHECK(kept > 100);
}
