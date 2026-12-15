// What a breakable structure costs: standing, struck once, and coming down.
//
// "Standing" ticks a wall with break limits on every piece and nothing touching
// it, beside the same wall without limits. "One blow" breaks one piece out of a
// wall, which looks at the whole group. "Coming down" cuts a group loose and runs
// the world until the per-tick share has let every piece go.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Bench.hpp>

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <vector>

TEST_SUITE_ID("engine.physics.bench.destruction")

using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::testing::Consume;

namespace destruction_bench {
	constexpr size_t TICKS = 20;

	struct Yard {
		Store World{"destruction.bench"};
		engine::ecs::Scheduler Systems;
		Entity Group;
		std::vector<Entity> Pieces;

		// `panels` baked walls of 512 pieces side by side in one group.
		Yard(size_t panels, const engine::scene::BreakLimits &limits) {
			engine::scene::RegisterSceneComponents();
			engine::scene::RegisterSceneClasses();
			engine::physics::PreparePhysicsWorld(World, 4.0f);
			engine::physics::RegisterPhysicsSystems(Systems);
			engine::scene::InstallServices(World);
			engine::scene::PrepareGravity(World);
			engine::scene::RegisterGravitySystem(Systems);
			World.SetResource(engine::scene::DestructionLimits{.FallenPieces = 8192, .GroupPieces = 8192});
			const Entity floor = Box({0, -0.5f, 0}, {200, 1, 200});
			Group = World.CreateInstance(
				engine::ecs::Classes::Find(engine::core::Name("BreakGroup")), "Structure"
			);
			World.SetParent(Group, engine::scene::WorkspaceOf(World));
			World.GetMutable<engine::scene::BreakGroup>(Group)->MaximumDebris = 8192;
			for (size_t at = 0; at < panels; at++) {
				const Entity panel =
					Box({0, 8, static_cast<float>(at) * 4.0f - static_cast<float>(panels) * 2.0f},
						{32, 16, 1});
				World.Set(panel, limits);
				if (engine::scene::BakePieces(World, Group, panel, {32, 16, 1}, floor) != 512)
					throw std::runtime_error("destruction: a panel was not baked");
			}
			World.EachDescendant(Group, [&](Entity part) {
				if (World.Has<engine::scene::Collider>(part)) Pieces.push_back(part);
			});
			for (size_t tick = 0; tick < TICKS; tick++)
				Tick();
		}

		Entity Box(const Vector3 &position, const Vector3 &size) {
			engine::scene::PartDesc description;
			description.Frame = engine::core::CFrame{position};
			description.Size = size;
			description.Simulated = false;
			const Entity part = engine::scene::MakePart(World, description);
			World.SetParent(part, engine::scene::WorkspaceOf(World));
			return part;
		}

		void Tick() {
			Systems.Tick(World, 1.0f / 60.0f);
		}
	};

	void Standing(std::unique_ptr<Yard> &yard, const engine::scene::BreakLimits &limits) {
		if (yard == nullptr) yard = std::make_unique<Yard>(8, limits);
		for (size_t tick = 0; tick < TICKS; tick++)
			yard->Tick();
	}
}

using namespace destruction_bench;

BENCH("Standing · 4,096 pieces without limits", TICKS) {
	static std::unique_ptr<Yard> yard;
	Standing(yard, {});
}

BENCH("Standing · 4,096 pieces with an impulse and a stress limit", TICKS) {
	static std::unique_ptr<Yard> yard;
	Standing(yard, {100.0f, 1000.0f, 0.5f});
}

BENCH("One blow · one piece out of 4,096", 1) {
	static std::unique_ptr<Yard> yard;
	static size_t next = 0;
	if (yard == nullptr) yard = std::make_unique<Yard>(8, engine::scene::BreakLimits{});
	// From the top, so that no piece takes others with it.
	const Entity piece = yard->Pieces[yard->Pieces.size() - 1 - next++ % 32];
	Consume(engine::scene::BreakPieces(yard->World, yard->Group, {&piece, 1}).Released);
}

BENCH("Coming down · 512 pieces and their building", 1) {
	Yard yard(1, {});
	engine::scene::ReleaseBreakGroup(yard.World, yard.Group);
	for (size_t tick = 0; tick < 4; tick++)
		yard.Tick();
	Consume(yard.World.CountMatching<const engine::scene::FallenPiece>());
}

BENCH("Building · the same 512 pieces left standing", 1) {
	Yard yard(1, {});
	for (size_t tick = 0; tick < 4; tick++)
		yard.Tick();
	Consume(yard.Pieces.size());
}
