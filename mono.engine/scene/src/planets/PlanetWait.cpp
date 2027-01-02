// See `PlanetWait.hpp`.

#include "../terrain/EditedGround.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetWait.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <unordered_set>
#include <vector>

namespace engine::scene {
	namespace {
		using ecs::Entity;

		// Metres from ground still packed within which things are held: more than anything goes in
		// one tick.
		constexpr double EDITS_BESIDE = 32.0;

		// Writes what is to be known of each planet where replicas read it, and tells of a map
		// that will never come.
		void DecideLands(ecs::Store &store) {
			const bool follows = store.AdoptOnly();
			std::vector<std::pair<Entity, PlanetLandState>> changed;
			std::vector<std::pair<core::Name, PlanetLandState>> untold;
			store.Each<const TerrainPlanet>([&](Entity entity, const TerrainPlanet &planet) {
				const PlanetLandState state = PlanetLandOf(store, planet).State;
				if (!follows && state != planet.LandState) changed.emplace_back(entity, state);
				if (state == PlanetLandState::Known ||
					std::ranges::find(untold, planet.Map, &std::pair<core::Name, PlanetLandState>::first) !=
						untold.end())
					return;
				const auto *maps = store.Resource<PlanetMaps>();
				const bool never =
					maps != nullptr && (state == PlanetLandState::Missing ||
										std::ranges::find(maps->Refused, planet.Map) != maps->Refused.end());
				if (never && std::ranges::find(maps->Told, planet.Map) == maps->Told.end())
					untold.emplace_back(planet.Map, state);
			});
			for (const auto &[entity, state] : changed)
				store.GetMutable<TerrainPlanet>(entity)->LandState = state;
			for (const auto &[name, state] : untold) {
				if (state == PlanetLandState::Awaited)
					ENGINE_WARN(
						"planets: {} cannot be read here, so the planet that names it shows no ground",
						name.Text()
					);
				else
					ENGINE_WARN(
						"planets: {} cannot be read, so the planet that names it is a plain ball of noise",
						name.Text()
					);
				store.ResourceMutable<PlanetMaps>()->Told.push_back(name);
			}
		}

		// Everything that moves where ground is awaited, and what joints and welds fix to it, by
		// number.
		template <class Awaits> std::vector<Entity> NearThem(ecs::Store &store, Awaits &&awaits) {
			std::unordered_set<Entity> held;
			const auto isNear = [&](Entity row) {
				const auto *placed = store.Get<Transform>(row);
				return placed != nullptr && awaits(placed->Frame.Position);
			};
			store.Query<const Motion, const Transform>().Without<OutsideWorld, ShardGhost>().Each(
				[&](Entity row, const Motion &, const Transform &placed) {
					if (awaits(placed.Frame.Position)) held.insert(row);
				}
			);
			const auto isHeld = [&](Entity row) { return row != ecs::NULL_ENTITY && held.contains(row); };
			// Half of a machine that stands still would tear the other half off.
			for (bool grew = !held.empty(); grew;) {
				grew = false;
				const auto link = [&](Entity a, Entity b) {
					if (isHeld(a) == isHeld(b)) return;
					const Entity other = isHeld(a) ? b : a;
					if (other != ecs::NULL_ENTITY && store.Has<Motion>(other))
						grew |= held.insert(other).second;
				};
				store.Each<const Constraint>([&](Entity, const Constraint &joint) {
					Entity a, b;
					if (joint.Enabled && JointBodies(store, joint, a, b)) link(a, b);
				});
				store.Each<const WeldConstraint>([&](Entity, const WeldConstraint &weld) {
					if (weld.Enabled) link(weld.Part0, weld.Part1);
				});
				store.Each<const JointInstance>([&](Entity, const JointInstance &weld) {
					if (weld.Enabled) link(weld.Part0, weld.Part1);
				});
			}
			std::vector<Entity> characters;
			store.Query<const Humanoid>().Without<OutsideWorld, ShardGhost>().Each(
				[&](Entity row, const Humanoid &humanoid) {
					const Entity root = humanoid.RootPart == ecs::NULL_ENTITY ? row : humanoid.RootPart;
					if (isHeld(root) || isNear(root)) characters.push_back(row);
				}
			);
			characters.insert(characters.end(), held.begin(), held.end());
			std::ranges::sort(characters, {}, &Entity::Id);
			characters.erase(std::ranges::unique(characters).begin(), characters.end());
			return characters;
		}
	}

	PlanetSet AwaitedPlanetsOf(ecs::Store &store) {
		PlanetSet set = PlanetsOf(store);
		size_t kept = 0;
		for (size_t index = 0; index < set.Count; ++index)
			if (PlanetLandOf(store, set.Bodies[index].Planet).State == PlanetLandState::Awaited)
				set.Bodies[kept++] = set.Bodies[index];
		set.Count = kept;
		return set;
	}

	PlanetSet LocalAwaitedPlanetsOf(ecs::Store &store) {
		PlanetSet set = AwaitedPlanetsOf(store);
		if (!set.Any()) return set;
		const world::WorldPoint zero = world::WorldPointOf(store, core::Vector3::Zero);
		for (PlanetSet::Body &body : std::span(set.Bodies).first(set.Count))
			body.Middle = {body.Middle[0] - zero.X, body.Middle[1] - zero.Y, body.Middle[2] - zero.Z};
		return set;
	}

	double PlanetReach(const TerrainPlanet &planet) {
		return double(planet.Radius) * (1.0 + double(PLANET_RELIEF_SHARE)) + PLANET_WAIT_BESIDE;
	}

	bool AwaitsGroundAt(const PlanetSet &awaited, const PlanetPlace &place, double beside) {
		return std::ranges::any_of(awaited.All(), [&](const PlanetSet::Body &body) {
			const double reach = PlanetReach(body.Planet) + beside;
			double square = 0.0;
			for (size_t axis = 0; axis < 3; ++axis)
				square += (place[axis] - body.Middle[axis]) * (place[axis] - body.Middle[axis]);
			return square <= reach * reach;
		});
	}

	void StepPlanetWait(ecs::Store &store) {
		const bool holding = store.CountMatching<AwaitsGround>() != 0;
		if (!holding && store.CountMatching<TerrainPlanet>() == 0) return;
		DecideLands(store);
		// Under a Terrain that is not smooth a planet never has ground to wait for.
		const PlanetSet awaited = HasSmoothTerrain(store) ? LocalAwaitedPlanetsOf(store) : PlanetSet{};
		// The edits of the ground somebody came to wait in their packs as its map does on the disk.
		const detail::EditedGround *edits = nullptr;
		if (!store.AdoptOnly() && store.CountMatching<TerrainPack>() != 0 && detail::HasRoundGround(store)) {
			detail::EditedGround &found = detail::EditedGround::Of(store);
			detail::LookClose(store, found);
			found.Pages.LookedClose = true;
			if (!found.Pages.Awaited.empty()) edits = &found;
		}
		if (!holding && !awaited.Any() && edits == nullptr) return;
		ENGINE_PROFILE_CAT("wait for planets", core::ProfileCategory::Terrain);
		ENGINE_DELTA("scene.planets.ground.await");
		std::vector<Entity> held;
		if (awaited.Any() || edits != nullptr) {
			const world::WorldOrigin origin = world::WorldOriginOf(store);
			const double voxel = SmoothTerrainSettings(store).VoxelSize;
			held = NearThem(store, [&](const core::Vector3 &at) {
				if (AwaitsGroundAt(awaited, {at.X, at.Y, at.Z})) return true;
				if (edits == nullptr) return false;
				const world::WorldPoint point = world::WorldPointOf(origin, at);
				return detail::AwaitsEditsAt(
					*edits, {point.X / voxel, point.Y / voxel, point.Z / voxel}, EDITS_BESIDE / voxel
				);
			});
		}
		core::Metrics::Count("terrain.planet-wait.held", double(held.size()));

		std::vector<Entity> free;
		store.Each<const AwaitsGround>([&](Entity row, const AwaitsGround &) {
			if (!std::ranges::binary_search(held, row.Id, {}, &Entity::Id)) free.push_back(row);
		});
		// The order they go on in is the one of their numbers, whenever that is.
		std::ranges::sort(free, {}, &Entity::Id);
		for (const Entity row : free) {
			store.Remove<AwaitsGround>(row);
			// A cell far from everybody goes on resting.
			if (!RestsInCell(store, row)) store.Remove<Suspended>(row);
		}
		for (const Entity row : held) {
			if (!store.Has<AwaitsGround>(row)) store.Set(row, AwaitsGround{});
			// Taken off by a cell that woke, which knows nothing of this.
			if (!store.Has<Suspended>(row)) store.Set(row, Suspended{});
		}
	}

	void RegisterPlanetWaitSystem(ecs::Scheduler &scheduler) {
		if (scheduler.HasSystem("scene.planet-wait", ecs::Phase::PreSimulation)) return;
		scheduler.Add(
			"scene.planet-wait",
			ecs::Phase::PreSimulation,
			StepPlanetWait,
			ecs::SystemOrder{
				{},
				{},
				{"scene.terrain",
				 "scene.gravity",
				 "scene.gravity-controllers",
				 "character.tier",
				 "character.step",
				 "character.animate",
				 "character.link",
				 "character-control",
				 "animation.root-motion",
				 "physics.editable-mesh"},
				{"content.packaged", "scene.cellSimulation"}
			}
		);
		scheduler.SetCategory("scene.planet-wait", core::ProfileCategory::Terrain);
	}

	void RegisterPlanetWaitComponent() {
		ecs::Components::Register<AwaitsGround>("scene.AwaitsGround");
	}
}
