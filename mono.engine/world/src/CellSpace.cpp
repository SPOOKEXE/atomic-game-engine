#include <engine/world/CellSpace.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <tuple>
#include <utility>

namespace engine::world {

	namespace {
		bool FiniteSpot(const core::Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		float RadiusOf(const CellVolume &volume) {
			return std::min({volume.HalfExtent.X, volume.HalfExtent.Y, volume.HalfExtent.Z});
		}

		bool Overlaps(const core::AABB &left, const core::AABB &right) {
			return left.Minimum.X <= right.Maximum.X && left.Maximum.X >= right.Minimum.X &&
				   left.Minimum.Y <= right.Maximum.Y && left.Maximum.Y >= right.Minimum.Y &&
				   left.Minimum.Z <= right.Maximum.Z && left.Maximum.Z >= right.Minimum.Z;
		}

		bool Holds(const core::AABB &box, const core::Vector3 &point) {
			return point.X >= box.Minimum.X && point.X <= box.Maximum.X && point.Y >= box.Minimum.Y &&
				   point.Y <= box.Maximum.Y && point.Z >= box.Minimum.Z && point.Z <= box.Maximum.Z;
		}
	}

	bool CellVolume::IsValid() const {
		const auto axis = [](float half) { return half > 0.0f && half <= cell_limits::REGION_HALF_EXTENT; };
		return FiniteSpot(Frame.Position) && FiniteSpot(Frame.VectorToWorldSpace({1.0f, 1.0f, 1.0f})) &&
			   axis(HalfExtent.X) && axis(HalfExtent.Y) && axis(HalfExtent.Z);
	}

	bool CellVolume::Contains(const core::Vector3 &point, float margin) const {
		return DistanceTo(point) <= margin;
	}

	float CellVolume::DistanceTo(const core::Vector3 &point) const {
		const core::Vector3 local = Frame.PointToObjectSpace(point);
		if (Ball) return std::max(0.0f, local.Magnitude() - RadiusOf(*this));
		const core::Vector3 out{
			std::max(0.0f, std::abs(local.X) - HalfExtent.X),
			std::max(0.0f, std::abs(local.Y) - HalfExtent.Y),
			std::max(0.0f, std::abs(local.Z) - HalfExtent.Z)
		};
		return out.Magnitude();
	}

	bool CellVolume::Touches(const core::AABB &box) const {
		if (Ball) {
			const float radius = RadiusOf(*this);
			return DistanceSquaredTo(box, Frame.Position) <= radius * radius;
		}
		// A pair of boxes is apart when one of their faces or edge pairs says so.
		const core::Vector3 centre = (box.Minimum + box.Maximum) * 0.5f;
		const core::Vector3 half = (box.Maximum - box.Minimum) * 0.5f;
		const core::Vector3 between = Frame.Position - centre;
		const std::array<core::Vector3, 3> mine{
			Frame.VectorToWorldSpace({1.0f, 0.0f, 0.0f}),
			Frame.VectorToWorldSpace({0.0f, 1.0f, 0.0f}),
			Frame.VectorToWorldSpace({0.0f, 0.0f, 1.0f})
		};
		const std::array<float, 3> reach{HalfExtent.X, HalfExtent.Y, HalfExtent.Z};
		const auto apart = [&](const core::Vector3 &axis) {
			float span = half.X * std::abs(axis.X) + half.Y * std::abs(axis.Y) + half.Z * std::abs(axis.Z);
			for (size_t side = 0; side < mine.size(); side++)
				span += reach[side] * std::abs(mine[side].Dot(axis));
			// A cross product of two axes that are nearly one says nothing.
			return axis.Dot(axis) > 1e-6f && std::abs(between.Dot(axis)) > span;
		};
		constexpr std::array<core::Vector3, 3> WORLD{
			core::Vector3{1.0f, 0.0f, 0.0f}, core::Vector3{0.0f, 1.0f, 0.0f}, core::Vector3{0.0f, 0.0f, 1.0f}
		};
		for (size_t side = 0; side < 3; side++) {
			if (apart(WORLD[side]) || apart(mine[side])) return false;
			for (const core::Vector3 &other : mine)
				if (apart(WORLD[side].Cross(other))) return false;
		}
		return true;
	}

	core::AABB CellVolume::Bounds() const {
		if (Ball) {
			const float radius = RadiusOf(*this);
			return core::AABB::FromCentre(Frame.Position, {radius, radius, radius});
		}
		const core::Vector3 right = Frame.VectorToWorldSpace({HalfExtent.X, 0.0f, 0.0f});
		const core::Vector3 up = Frame.VectorToWorldSpace({0.0f, HalfExtent.Y, 0.0f});
		const core::Vector3 back = Frame.VectorToWorldSpace({0.0f, 0.0f, HalfExtent.Z});
		return core::AABB::FromCentre(
			Frame.Position,
			{std::abs(right.X) + std::abs(up.X) + std::abs(back.X),
			 std::abs(right.Y) + std::abs(up.Y) + std::abs(back.Y),
			 std::abs(right.Z) + std::abs(up.Z) + std::abs(back.Z)}
		);
	}

	bool CellVolume::operator==(const CellVolume &other) const {
		return Frame.Position == other.Frame.Position && Frame.Rotation() == other.Frame.Rotation() &&
			   HalfExtent == other.HalfExtent && Ball == other.Ball;
	}

	double CellVolume::Volume() const {
		if (Ball) {
			const double radius = RadiusOf(*this);
			return 4.0 / 3.0 * std::numbers::pi * radius * radius * radius;
		}
		return 8.0 * static_cast<double>(HalfExtent.X) * static_cast<double>(HalfExtent.Y) *
			   static_cast<double>(HalfExtent.Z);
	}

	bool CellVolume::KeepOut(const core::Vector3 &from, core::Vector3 &to, core::Vector3 &velocity) const {
		// Just outside, so the next step starts outside.
		constexpr float SKIN = 0.01f;
		if (Contains(from) || !Contains(to)) return false;
		const core::Vector3 before = Frame.PointToObjectSpace(from);
		core::Vector3 after = Frame.PointToObjectSpace(to);
		core::Vector3 normal;
		if (Ball) {
			const float distance = after.Magnitude();
			normal = distance > 1e-4f ? after * (1.0f / distance) : before * (1.0f / before.Magnitude());
			after = normal * (RadiusOf(*this) + SKIN);
		} else {
			// The face it was furthest outside of is the one it comes in through.
			const std::array<float, 3> was{before.X, before.Y, before.Z};
			const std::array<float, 3> reach{HalfExtent.X, HalfExtent.Y, HalfExtent.Z};
			std::array<float, 3> now{after.X, after.Y, after.Z};
			std::array<float, 3> face{};
			size_t through = 0;
			for (size_t axis = 1; axis < 3; axis++)
				if (std::abs(was[axis]) - reach[axis] > std::abs(was[through]) - reach[through])
					through = axis;
			const float side = was[through] < 0.0f ? -1.0f : 1.0f;
			now[through] = side * (reach[through] + SKIN);
			face[through] = side;
			after = {now[0], now[1], now[2]};
			normal = {face[0], face[1], face[2]};
		}
		to = Frame.PointToWorldSpace(after);
		const core::Vector3 out = Frame.VectorToWorldSpace(normal);
		if (const float inward = velocity.Dot(out); inward < 0.0f) velocity = velocity - out * inward;
		return true;
	}

	CellSpace::CellSpace(const CellGrid &grid, std::vector<CellGroup> groups)
		: Grid_(grid), Groups_(std::move(groups)) {
		std::erase_if(Groups_, [](const CellGroup &group) {
			return !IsGroup(GroupCell(group.Number)) || !group.Volume.IsValid();
		});
		std::stable_sort(Groups_.begin(), Groups_.end(), [](const CellGroup &left, const CellGroup &right) {
			return left.Number < right.Number;
		});
		Groups_.erase(
			std::unique(
				Groups_.begin(),
				Groups_.end(),
				[](const CellGroup &left, const CellGroup &right) { return left.Number == right.Number; }
			),
			Groups_.end()
		);
		std::sort(Groups_.begin(), Groups_.end(), [](const CellGroup &left, const CellGroup &right) {
			return std::tuple(left.Volume.Volume(), left.Number) <
				   std::tuple(right.Volume.Volume(), right.Number);
		});
		Boxes.reserve(Groups_.size());
		for (const CellGroup &group : Groups_) {
			Boxes.push_back(group.Volume.Bounds());
			Around = Boxes.size() == 1 ? Boxes.back() : Around.Union(Boxes.back());
		}
	}

	std::optional<CellCoordinate> CellSpace::OwnerOf(const core::Vector3 &position) const {
		if (!Groups_.empty() && FiniteSpot(position) && Holds(Around, position))
			for (size_t at = 0; at < Groups_.size(); at++)
				if (Holds(Boxes[at], position) && Groups_[at].Volume.Contains(position))
					return GroupCell(Groups_[at].Number);
		return Grid_.CoordinateOf(position);
	}

	const CellGroup *CellSpace::GroupOf(const CellCoordinate &cell) const {
		if (!IsGroup(cell)) return nullptr;
		for (const CellGroup &group : Groups_)
			if (GroupCell(group.Number) == cell) return &group;
		return nullptr;
	}

	std::optional<core::AABB> CellSpace::BoundsOf(const CellCoordinate &cell) const {
		if (!IsGroup(cell)) return Grid_.BoundsOf(cell);
		const CellGroup *group = GroupOf(cell);
		return group == nullptr ? std::nullopt : std::optional(group->Volume.Bounds());
	}

	float CellSpace::DistanceTo(const CellCoordinate &cell, const core::Vector3 &point) const {
		if (!IsGroup(cell)) return std::sqrt(DistanceSquaredTo(Grid_.BoundsOf(cell), point));
		const CellGroup *group = GroupOf(cell);
		return group == nullptr ? std::numeric_limits<float>::max() : group->Volume.DistanceTo(point);
	}

	bool HoldsCell(
		const CellSpace &space, const CellHold &hold, const CellCoordinate &cell, const CellSpan &reach
	) {
		if (hold.Group || IsGroup(cell)) return hold.Group && cell == GroupCell(hold.Number);
		const core::AABB all =
			space.Grid().BoundsOf(reach.Minimum).Union(space.Grid().BoundsOf(reach.Maximum));
		return Overlaps(all, hold.Volume.Bounds()) && hold.Volume.Touches(all);
	}

	void AppendHoldDemand(
		const CellSpace &space,
		const CellIndex &index,
		std::span<const DeclaredCell> cells,
		std::span<const CellReach> reaches,
		std::span<const CellHold> holds,
		std::vector<DirectDemand> &out
	) {
		std::vector<uint32_t> near;
		for (const CellHold &hold : holds) {
			const auto add = [&](uint32_t cell) {
				out.push_back({cell, hold.Kind, hold.Needs, hold.Class, hold.Distance});
			};
			if (hold.Group) {
				if (const auto cell = index.Find(GroupCell(hold.Number))) add(*cell);
				continue;
			}
			if (!space.Grid().IsValid()) continue;
			near.clear();
			// Bounded by the size a region may have and by what a world may declare.
			(void)index.Query(
				space.Grid().ClampedSpanOf(hold.Volume.Bounds()), near, cell_limits::CELLS_PER_WORLD
			);
			for (const uint32_t cell : near)
				if (cell < cells.size() && hold.Volume.Touches(space.Grid().BoundsOf(cells[cell].Coordinate)))
					add(cell);
			for (const CellReach &reach : reaches)
				if (reach.Cell < cells.size() &&
					HoldsCell(space, hold, cells[reach.Cell].Coordinate, reach.Span))
					add(reach.Cell);
		}
	}
}
