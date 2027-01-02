#include "TerrainBrush.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <array>
#include <memory>
#include <utility>
#include <vector>

namespace studio {
	namespace {
		using engine::core::Ray;
		using engine::core::Vector3;
		using engine::ecs::Store;
		using engine::scene::TerrainMatter;
	}

	std::optional<BrushGround>
	SmoothGroundUnderRay(Store &store, const Ray &ray, float reach, TerrainMatter matter) {
		if (!engine::scene::HasSmoothTerrain(store)) return std::nullopt;
		const engine::scene::TerrainSnapshot ground =
			matter == TerrainMatter::Water
				? engine::scene::PaintedWaterOf(store)
				: engine::scene::TerrainSnapshotOf(store, engine::scene::TerrainWait::Never);
		// The ground comes first unless the water is nearer.
		const std::optional<BrushGround> dry =
			matter == TerrainMatter::Water ? SmoothGroundUnderRay(store, ray, reach) : std::nullopt;
		if (dry) reach = (dry->Position - ray.Origin).Magnitude();
		const engine::world::WorldPoint from = engine::world::WorldPointOf(store, ray.Origin);
		std::array<double, 3> hit{};
		if (!engine::scene::TerrainHit(ground, {from.X, from.Y, from.Z}, ray.Direction, reach, hit))
			return dry;
		// The way the distance grows is the way out of the ground.
		const engine::scene::TerrainField field = ground.Field();
		std::array<float, 3> slope{};
		for (size_t axis = 0; axis < 3; ++axis) {
			std::array<double, 3> low = hit, high = hit;
			low[axis] -= ground.VoxelSize;
			high[axis] += ground.VoxelSize;
			slope[axis] =
				engine::scene::TerrainDistanceAt(field, high) - engine::scene::TerrainDistanceAt(field, low);
		}
		const Vector3 out{slope[0], slope[1], slope[2]};
		return BrushGround{
			engine::world::LocalPositionOf(store, {hit[0], hit[1], hit[2]}),
			out.Magnitude() > 1.0e-6f ? out.Unit() : Vector3{0.0f, 1.0f, 0.0f}
		};
	}

	std::optional<BrushGround> SmoothGroundUnderRay(Store &store, const Ray &ray, float reach) {
		return SmoothGroundUnderRay(store, ray, reach, TerrainMatter::Ground);
	}

	std::optional<BrushGround> GroundUnderRay(Store &store, const Ray &ray, float reach) {
		engine::physics::SyncBroadphase(store);
		const auto part = engine::physics::Raycast(store, ray, reach);
		const auto ground = SmoothGroundUnderRay(store, ray, part ? part->Distance : reach);
		if (ground) return ground;
		return part ? std::optional(BrushGround{part->Position, part->Normal}) : std::nullopt;
	}

	void BringUnderBrush(
		Store &store,
		const BrushGround &at,
		const TerrainBrushSettings &settings,
		std::shared_ptr<const engine::scene::TerrainVolume> &before
	) {
		if (before == nullptr || engine::scene::TerrainEditsStatisticsOf(store).Packs == 0) return;
		const auto volume = [&] {
			return settings.Matter == TerrainMatter::Water
					   ? engine::scene::PaintedWaterOf(store).Volume
					   : engine::scene::TerrainSnapshotOf(store, engine::scene::TerrainWait::Never).Volume;
		};
		const auto old = volume();
		// A dab is sunk by at most its radius, and reads some voxels past its edge.
		const double reach =
			2.0 * settings.Radius + 8.0 * engine::scene::SmoothTerrainSettings(store).VoxelSize;
		const engine::world::WorldPoint place = engine::world::WorldPointOf(store, at.Position);
		engine::scene::BringTerrainEdits(
			store,
			{place.X - reach, place.Y - reach, place.Z - reach},
			{place.X + reach, place.Y + reach, place.Z + reach}
		);
		const auto now = volume();
		std::vector<engine::scene::TerrainBrickKey> keys;
		engine::scene::ChangedTerrainBricks(*old, *now, keys);
		if (keys.empty()) return;
		std::vector<engine::scene::TerrainPlacedBrick> came;
		for (const engine::scene::TerrainBrickKey &key : keys)
			if (const auto *const brick = now->FindPlaced(key)) came.push_back(*brick);
		auto more = std::make_shared<engine::scene::TerrainVolume>(*before);
		more->Replace(came);
		before = std::move(more);
	}

	bool DabTerrain(Store &store, const BrushGround &at, const TerrainBrushSettings &settings, float level) {
		using engine::scene::TerrainEditKind;
		if (!engine::scene::HasSmoothTerrain(store) || !(settings.Radius > 0.0f)) return false;
		const float strength = std::clamp(settings.Strength, 0.0f, 1.0f);
		engine::scene::TerrainEdit edit;
		edit.Shape =
			settings.Box ? engine::scene::TerrainBrushShape::Box : engine::scene::TerrainBrushShape::Ball;
		edit.Extent = {settings.Radius, settings.Radius, settings.Radius};
		Vector3 centre = at.Position;
		switch (settings.Mode) {
		// The shape is sunk so that only part of it is past the ground, and melts
		// into it, so a drag makes a ridge and not a row of balls.
		case TerrainBrushMode::Raise:
			edit.Kind = TerrainEditKind::Add;
			edit.Material = settings.Layer;
			edit.Blend = settings.Radius * 0.5f * (1.0f - strength);
			centre = centre - at.Normal * (settings.Radius * (1.0f - strength));
			break;
		case TerrainBrushMode::Dig:
			edit.Kind = TerrainEditKind::Subtract;
			edit.Blend = settings.Radius * 0.5f * (1.0f - strength);
			centre = centre + at.Normal * (settings.Radius * (1.0f - strength));
			break;
		case TerrainBrushMode::Smooth:
			edit.Kind = TerrainEditKind::Smooth;
			edit.Strength = strength;
			break;
		case TerrainBrushMode::Flatten:
			edit.Kind = TerrainEditKind::Flatten;
			// Half a pool is a slope of water, so one dab makes all of it.
			edit.Strength = settings.Matter == TerrainMatter::Water ? 1.0f : strength;
			centre.Y = level;
			break;
		case TerrainBrushMode::Paint:
			if (settings.Matter == TerrainMatter::Water) return false;
			edit.Kind = TerrainEditKind::Paint;
			edit.Material = settings.Layer;
			break;
		}
		const engine::world::WorldPoint place = engine::world::WorldPointOf(store, centre);
		edit.Centre = {place.X, place.Y, place.Z};
		return engine::scene::EditTerrain(store, edit, settings.Matter);
	}
}
