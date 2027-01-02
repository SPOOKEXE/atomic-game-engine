// Large edits of a planet's ground that a script makes while its world runs: worked out behind the
// ticks and in the world a few ticks later, all of it in one.

#include "EditedGround.hpp"
#include "LargeEdit.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/planets/PlanetWait.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>

#include <algorithm>
#include <memory>
#include <utility>

namespace engine::scene {
	using detail::EditedGround;
	using detail::LargeEdit;

	namespace {
		// Bricks in the box round an edit from which on it is late: a ball with a radius of 14
		// to 20 voxels, which is what a tick can still do at once.
		constexpr size_t LATE_BRICKS = 60;
		// Metres more on every side of an edit than it changes, for what reads the ground there
		// reads a little past its own.
		constexpr double BESIDE = 2.0;

		TerrainEdit EditOf(const TerrainLateEdit &late) {
			TerrainEdit edit;
			edit.Kind = late.Kind;
			edit.Shape = late.Shape;
			edit.Centre = late.Centre;
			edit.Extent = late.Extent;
			edit.Blend = late.Blend;
			edit.Strength = late.Strength;
			edit.Material = late.Material;
			return edit;
		}
		bool IsSame(const TerrainLateEdit &a, const TerrainLateEdit &b) {
			return a.Kind == b.Kind && a.Shape == b.Shape && a.Centre == b.Centre && a.Extent == b.Extent &&
				   a.Blend == b.Blend && a.Strength == b.Strength && a.Material == b.Material;
		}

		// The corners of the bricks an edit reads or changes, or false where it reaches too far.
		bool CornersOf(
			const TerrainEdit &edit, float voxel, std::array<int32_t, 3> &low, std::array<int32_t, 3> &high
		) {
			if (!TerrainEditReach(edit, voxel, low, high)) return false;
			for (size_t axis = 0; axis < 3; ++axis)
				low[axis] -= TERRAIN_BRICK, high[axis] += TERRAIN_BRICK;
			return true;
		}

		// More for a larger one, so that the threads are mostly through by then. The same everywhere.
		uint32_t TicksOf(size_t bricks) {
			return uint32_t(std::min<size_t>(3 + bricks / 384, 16));
		}

		// Begins the work on an edit whose box is `bricks` large.
		std::shared_ptr<LargeEdit> Begin(ecs::Store &store, EditedGround &edits, const TerrainEdit &edit) {
			auto work = std::make_shared<LargeEdit>(TerrainSnapshotOf(store), edit);
			const size_t bricks = LargeEdit::BricksOf(edit, work->Ground().VoxelSize);
			const size_t helpers =
				std::min<size_t>(3 + bricks / 384, (parallel::Jobs::WorkerCount() + 1) / 2);
			for (size_t index = 0; index < helpers; ++index)
				(void)edits.Late.Scope().Start("terrain.large-edit", [work] { work->Help(); });
			return work;
		}

		// The work on each edit of a world, begun where a world was loaded that had begun it before.
		std::vector<EditedGround::LateWork> &
		WorkOf(ecs::Store &store, EditedGround &edits, const TerrainLateEdits &late) {
			std::vector<EditedGround::LateWork> &works = edits.Late.Works;
			works.resize(std::min<size_t>(late.Count, late.Edits.size()));
			for (size_t index = 0; index < works.size(); ++index)
				if (works[index].Work == nullptr || !IsSame(works[index].Of, late.Edits[index]))
					works[index] = {late.Edits[index], Begin(store, edits, EditOf(late.Edits[index]))};
			return works;
		}

		void Land(ecs::Store &store, ecs::Entity terrain, size_t index) {
			ENGINE_PROFILE_CAT("land large edit", core::ProfileCategory::Terrain);
			EditedGround &edits = EditedGround::Of(store);
			const auto *const held = store.Get<TerrainLateEdits>(terrain);
			// Only a forged file has edits that touch, and then one takes the other with it.
			if (held == nullptr || index >= std::min<size_t>(held->Count, held->Edits.size())) return;
			TerrainLateEdits late = *held;
			late.Count = std::min<uint32_t>(late.Count, uint32_t(late.Edits.size()));
			std::vector<EditedGround::LateWork> &works = WorkOf(store, edits, late);
			const std::shared_ptr<LargeEdit> work = std::move(works[index].Work);
			const TerrainEdit edit = EditOf(late.Edits[index]);
			works.erase(works.begin() + std::ptrdiff_t(index));
			// Gone before it lands, for to change the ground asks for what is late there.
			std::shift_left(late.Edits.begin() + std::ptrdiff_t(index), late.Edits.begin() + late.Count, 1);
			late.Edits[--late.Count] = {};
			if (late.Count == 0)
				store.Remove<TerrainLateEdits>(terrain);
			else
				store.Set(terrain, late);

			std::array<int32_t, 3> low{}, high{};
			const TerrainSnapshot &before = work->Ground();
			if (!CornersOf(edit, before.VoxelSize, low, high)) return;
			std::array<double, 3> from{}, to{};
			for (size_t axis = 0; axis < 3; ++axis) {
				from[axis] = double(low[axis]) * before.VoxelSize;
				to[axis] = double(high[axis]) * before.VoxelSize;
			}
			BringTerrainEdits(store, from, to);
			const TerrainSnapshot now = TerrainSnapshotOf(store);
			const bool stands =
				now.Round != nullptr && before.Round != nullptr &&
				now.Round->Signature() == before.Round->Signature() && now.VoxelSize == before.VoxelSize &&
				now.Volume->SignatureInBox(low, high) == before.Volume->SignatureInBox(low, high);
			if (stands)
				(void)SetTerrainBricks(store, work->Take());
			else
				(void)EditTerrain(store, edit);
		}

		ecs::Entity LateTerrain(ecs::Store &store) {
			if (store.CountMatching<TerrainLateEdits>() == 0 || store.AdoptOnly()) return ecs::NULL_ENTITY;
			const ecs::Entity terrain = TerrainInstanceOf(store);
			return terrain != ecs::NULL_ENTITY && store.Has<TerrainLateEdits>(terrain) ? terrain
																					   : ecs::NULL_ENTITY;
		}
	}

	bool EditTerrainSoon(ecs::Store &store, const TerrainEdit &edit, TerrainMatter matter) {
		EditedGround &edits = EditedGround::Of(store);
		const float voxel = SmoothTerrainSettings(store).VoxelSize;
		const ecs::Entity terrain = TerrainInstanceOf(store);
		const uint64_t tick = store.Time().Tick;
		// A world nobody steps would keep it for good.
		const bool steps = edits.Late.Stepped && tick - edits.Late.Step <= 1;
		const size_t bricks =
			steps && matter == TerrainMatter::Ground && !store.AdoptOnly() && terrain != ecs::NULL_ENTITY &&
					edit.Shape != TerrainBrushShape::Heights && detail::HasRoundGround(store)
				? LargeEdit::BricksOf(edit, voxel)
				: 0;
		std::array<int32_t, 3> low{}, high{};
		if (bricks < LATE_BRICKS || !CornersOf(edit, voxel, low, high) ||
			!detail::InLattice(detail::RegionOf(TerrainBrickOf(low[0], low[1], low[2]), matter)) ||
			!detail::InLattice(detail::RegionOf(TerrainBrickOf(high[0], high[1], high[2]), matter)) ||
			AwaitsGroundAt(
				AwaitedPlanetsOf(store), edit.Centre, double(edit.Extent.Magnitude()) + double(edit.Blend)
			))
			return EditTerrain(store, edit, matter);
		std::array<double, 3> from{}, to{};
		for (size_t axis = 0; axis < 3; ++axis) {
			from[axis] = double(low[axis]) * voxel;
			to[axis] = double(high[axis]) * voxel;
		}
		BringTerrainEdits(store, from, to);
		const auto *const held = store.Get<TerrainLateEdits>(terrain);
		TerrainLateEdits late = held != nullptr ? *held : TerrainLateEdits{};
		if (late.Count >= late.Edits.size()) {
			Land(store, terrain, 0);
			const auto *const left = store.Get<TerrainLateEdits>(terrain);
			late = left != nullptr ? *left : TerrainLateEdits{};
		}
		TerrainLateEdit &one = late.Edits[late.Count++];
		one = {
			.Centre = edit.Centre,
			.Extent = edit.Extent,
			.Blend = edit.Blend,
			.Strength = edit.Strength,
			.Ticks = TicksOf(bricks),
			.Kind = edit.Kind,
			.Shape = edit.Shape,
			.Material = edit.Material,
		};
		store.Set(terrain, late);
		(void)WorkOf(store, edits, late);
		return true;
	}

	void StepLateTerrainEdits(ecs::Store &store) {
		if (store.AdoptOnly()) return;
		EditedGround &edits = EditedGround::Of(store);
		edits.Late.Step = store.Time().Tick;
		edits.Late.Stepped = true;
		if (edits.Late.Tasks != nullptr && edits.Late.Tasks->Outstanding() != 0) edits.Late.Tasks->Poll();
		const ecs::Entity terrain = LateTerrain(store);
		if (terrain == ecs::NULL_ENTITY) {
			edits.Late.Works.clear();
			return;
		}
		// Of a world that was just loaded, whose map is still on its way.
		if (TerrainSnapshotOf(store).Round == nullptr) return;
		ENGINE_DELTA("scene.terrain.edits.late");
		TerrainLateEdits late = *store.Get<TerrainLateEdits>(terrain);
		late.Count = std::min<uint32_t>(late.Count, uint32_t(late.Edits.size()));
		for (uint32_t index = 0; index < late.Count; ++index)
			late.Edits[index].Ticks -= std::min(late.Edits[index].Ticks, 1u);
		store.Set(terrain, late);
		(void)WorkOf(store, edits, late);
		for (uint32_t index = late.Count; index-- > 0;)
			if (late.Edits[index].Ticks == 0) Land(store, terrain, index);
	}

	void detail::LandEditsIn(
		ecs::Store &store, const std::array<double, 3> &low, const std::array<double, 3> &high
	) {
		const ecs::Entity terrain = LateTerrain(store);
		if (terrain == ecs::NULL_ENTITY) return;
		const float voxel = SmoothTerrainSettings(store).VoxelSize;
		const TerrainLateEdits late = *store.Get<TerrainLateEdits>(terrain);
		for (uint32_t index = std::min<uint32_t>(late.Count, uint32_t(late.Edits.size())); index-- > 0;) {
			std::array<int32_t, 3> from{}, to{};
			if (!CornersOf(EditOf(late.Edits[index]), voxel, from, to)) continue;
			bool touches = true;
			for (size_t axis = 0; axis < 3; ++axis)
				touches = touches && double(from[axis]) * voxel <= high[axis] + BESIDE * voxel &&
						  double(to[axis]) * voxel >= low[axis] - BESIDE * voxel;
			if (touches) Land(store, terrain, index);
		}
	}

	void LandTerrainEdits(ecs::Store &store) {
		for (ecs::Entity terrain; (terrain = LateTerrain(store)) != ecs::NULL_ENTITY;)
			Land(store, terrain, 0);
	}

	void RegisterLateTerrainEditsComponent() {
		ecs::Components::Register<TerrainLateEdits>("scene.TerrainLateEdits");
	}
}
