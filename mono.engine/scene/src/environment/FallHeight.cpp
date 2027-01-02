#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/environment/FallHeight.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <limits>
#include <vector>

namespace engine::scene {
	namespace {
		// @return Whether `body` was a character's and is dealt with, or is one
		//   the respawn will replace.
		bool HandleCharacter(ecs::Store &store, ecs::Entity body, size_t &removed) {
			const ecs::Entity model = store.ParentOf(body);
			if (!store.Alive(model) || store.ClassOf(model) != ModelClass()) return false;
			const ecs::Entity humanoid = HumanoidOfCharacter(store, model);
			const Humanoid *life = humanoid == ecs::NULL_ENTITY ? nullptr : store.Get<Humanoid>(humanoid);
			// The search goes deep, and a humanoid further down is a character kept
			// in this model rather than what this body belongs to.
			if (life == nullptr || store.ParentOf(humanoid) != model) return false;
			if (!IsDead(*life)) {
				if (TakeDamage(store, humanoid, std::numeric_limits<float>::max())) removed++;
			} else if (!store.Has<RosterMember>(model)) {
				store.DestroyInstance(model);
				removed++;
			}
			return true;
		}
	}

	size_t RemoveFallen(ecs::Store &store) {
		const FallHeight *limit = store.Resource<FallHeight>();
		if (limit == nullptr || !(limit->Lowest > -std::numeric_limits<float>::infinity())) return 0;
		const PlanetSet bodies = LocalPlanetsOf(store);
		const float lowest =
			world::LocalPositionOf(world::WorldOriginOf(store), world::WorldPoint{0.0, limit->Lowest, 0.0}).Y;

		// Gathered first: destroying under the walk would move rows it reads.
		const bool replica = store.AdoptOnly();
		std::vector<ecs::Entity> fallen;
		store.Query<const Transform>().With<Simulated>().Without<OutsideWorld, Suspended>().Each(
			[&](ecs::Entity body, const Transform &placed) {
				const core::Vector3 &at = placed.Frame.Position;
				const bool below = bodies.Any()
									   ? bodies.AltitudeAt({at.X, at.Y, at.Z}) < double(limit->Lowest)
									   : at.Y < lowest;
				if (below && (!replica || ecs::Store::IsPredicted(body))) fallen.push_back(body);
			}
		);

		size_t removed = 0;
		for (const ecs::Entity body : fallen) {
			// An earlier one's destroyed model may have held it.
			if (!store.Alive(body) || HandleCharacter(store, body, removed)) continue;
			const ecs::Entity parent = store.ParentOf(body);
			store.DestroyInstance(body);
			removed++;
			if (store.Alive(parent) && store.ClassOf(parent) == ModelClass() && !store.HasChildren(parent) &&
				(!replica || ecs::Store::IsPredicted(parent)))
				store.DestroyInstance(parent);
		}
		return removed;
	}

	void RegisterFallHeightSystem(ecs::Scheduler &scheduler) {
		scheduler.Add("scene.fall-height", ecs::Phase::PreSimulation, [](ecs::Store &store) {
			if (store.Time().Tick % FALL_HEIGHT_TICKS == 0) (void)RemoveFallen(store);
		});
	}
}
