#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace engine::world {

	namespace {
		// Each owner's part of a shift, sorted by owner.
		std::vector<std::pair<std::string, OriginShift>> &OriginShifts() {
			static std::vector<std::pair<std::string, OriginShift>> shifts;
			return shifts;
		}

		bool PowerOfTwoStep(float step) {
			if (!std::isfinite(step) || step < MINIMUM_ORIGIN_STEP || step > MAXIMUM_ORIGIN_STEP)
				return false;
			int exponent = 0;
			return std::frexp(step, &exponent) == 0.5f;
		}

		double AxisMetres(int64_t steps, float step) {
			return static_cast<double>(steps) * static_cast<double>(step);
		}

		void WriteOrigin(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const WorldOrigin *>(source);
			for (size_t row = 0; row < count; row++) {
				for (const int64_t axis : rows[row].Steps)
					writer.WriteInt64(axis);
				writer.WriteFloat(rows[row].Step);
				writer.WriteFloat(rows[row].RebaseDistance);
				writer.WriteFloat(rows[row].Spread);
				writer.WriteUInt32(rows[row].Shifts);
			}
		}

		void ReadOrigin(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<WorldOrigin *>(destination);
			for (size_t row = 0; row < count; row++) {
				WorldOrigin origin;
				for (int64_t &axis : origin.Steps)
					axis = reader.ReadInt64();
				origin.Step = reader.ReadFloat();
				origin.RebaseDistance = reader.ReadFloat();
				origin.Spread = reader.ReadFloat();
				origin.Shifts = reader.ReadUInt32();
				if (!IsValid(origin) || !std::isfinite(origin.Spread) || origin.Spread < 0.0f) reader.Fail();
				rows[row] = reader.Failed() ? WorldOrigin{} : origin;
			}
		}
	}

	bool IsValid(const WorldOrigin &origin) {
		if (!PowerOfTwoStep(origin.Step)) return false;
		for (const int64_t axis : origin.Steps)
			if (axis < -MAXIMUM_ORIGIN_STEPS || axis > MAXIMUM_ORIGIN_STEPS) return false;
		if (!std::isfinite(origin.RebaseDistance) || origin.RebaseDistance < 0.0f) return false;
		return origin.RebaseDistance == 0.0f || origin.RebaseDistance >= origin.Step;
	}

	WorldOrigin WorldOriginOf(const ecs::Store &store) {
		const auto *origin = store.Resource<WorldOrigin>();
		return origin == nullptr ? WorldOrigin{} : *origin;
	}

	WorldPoint WorldPointOf(const WorldOrigin &origin, const core::Vector3 &position) {
		return {
			AxisMetres(origin.Steps[0], origin.Step) + position.X,
			AxisMetres(origin.Steps[1], origin.Step) + position.Y,
			AxisMetres(origin.Steps[2], origin.Step) + position.Z,
		};
	}

	WorldPoint WorldPointOf(const ecs::Store &store, const core::Vector3 &position) {
		return WorldPointOf(WorldOriginOf(store), position);
	}

	core::Vector3 LocalPositionOf(const WorldOrigin &origin, const WorldPoint &point) {
		return {
			static_cast<float>(point.X - AxisMetres(origin.Steps[0], origin.Step)),
			static_cast<float>(point.Y - AxisMetres(origin.Steps[1], origin.Step)),
			static_cast<float>(point.Z - AxisMetres(origin.Steps[2], origin.Step)),
		};
	}

	core::Vector3 LocalPositionOf(const ecs::Store &store, const WorldPoint &point) {
		return LocalPositionOf(WorldOriginOf(store), point);
	}

	bool RegisterOriginShift(std::string_view owner, OriginShift shift) {
		if (owner.empty() || shift == nullptr) return false;
		auto &shifts = OriginShifts();
		const auto at = std::lower_bound(
			shifts.begin(), shifts.end(), owner, [](const auto &entry, std::string_view name) {
				return entry.first < name;
			}
		);
		if (at != shifts.end() && at->first == owner) return false;
		shifts.insert(at, {std::string(owner), shift});
		return true;
	}

	bool ShiftWorldOrigin(ecs::Store &store, const std::array<int64_t, 3> &steps) {
		WorldOrigin origin = WorldOriginOf(store);
		if (!IsValid(origin)) return false;
		for (size_t axis = 0; axis < 3; axis++) {
			if (steps[axis] < -MAXIMUM_SHIFT_STEPS || steps[axis] > MAXIMUM_SHIFT_STEPS) return false;
			const int64_t moved = origin.Steps[axis] + steps[axis];
			if (moved < -MAXIMUM_ORIGIN_STEPS || moved > MAXIMUM_ORIGIN_STEPS) return false;
		}
		if (steps == std::array<int64_t, 3>{}) return true;
		for (size_t axis = 0; axis < 3; axis++)
			origin.Steps[axis] += steps[axis];
		origin.Shifts++;
		store.SetResource(origin);

		// Whole steps of a power of two, under 2^24 of them: exact in float.
		const core::Vector3 delta{
			static_cast<float>(-steps[0]) * origin.Step,
			static_cast<float>(-steps[1]) * origin.Step,
			static_cast<float>(-steps[2]) * origin.Step,
		};
		for (const auto &[owner, shift] : OriginShifts())
			shift(store, delta);
		return true;
	}

	void RegisterWorldOriginTypes() {
		static_assert(sizeof(WorldOrigin) == 40, "WorldOrigin holds no padding");
		ecs::Components::Register<WorldOrigin>("world.WorldOrigin", WriteOrigin, ReadOrigin);
	}
}
