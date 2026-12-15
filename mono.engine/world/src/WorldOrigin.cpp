#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::world {

	namespace {
		// Guards the registries below: a world may be built while others tick.
		std::shared_mutex &RegistryLock() {
			static std::shared_mutex lock;
			return lock;
		}

		// Each owner's part of a shift, sorted by owner.
		std::vector<std::pair<std::string, OriginShift>> &OriginShifts() {
			static std::vector<std::pair<std::string, OriginShift>> shifts;
			return shifts;
		}

		// A feature that keeps an origin where it is, and whether the log has
		// said so. Worlds tick on several workers at once.
		struct HeldFeature {
			OriginHold Holds = nullptr;
			std::atomic<bool> Said = false;
		};

		std::map<std::string, HeldFeature, std::less<>> &OriginHolds() {
			static std::map<std::string, HeldFeature, std::less<>> holds;
			return holds;
		}

		std::unordered_map<core::Name, OriginPlace> &OriginPlaces() {
			static std::unordered_map<core::Name, OriginPlace> places;
			return places;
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

	namespace {
		void WriteFarPlaces(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const FarPlace *>(source);
			for (size_t row = 0; row < count; row++) {
				for (const double axis : rows[row].At)
					writer.WriteDouble(axis);
				for (const float axis : {rows[row].Written.X, rows[row].Written.Y, rows[row].Written.Z})
					writer.WriteFloat(axis);
			}
		}

		void ReadFarPlaces(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<FarPlace *>(destination);
			for (size_t row = 0; row < count; row++) {
				FarPlace place;
				for (double &axis : place.At) {
					axis = reader.ReadDouble();
					if (!std::isfinite(axis)) reader.Fail();
				}
				for (float *axis : {&place.Written.X, &place.Written.Y, &place.Written.Z})
					*axis = reader.ReadFloat();
				rows[row] = reader.Failed() ? FarPlace{} : place;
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
		const std::unique_lock guard(RegistryLock());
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

	std::optional<core::Vector3> MoveBetween(const WorldOrigin &from, const WorldOrigin &to) {
		// At zero a step says nothing.
		constexpr std::array<int64_t, 3> HOME{};
		if (from.Step != to.Step && from.Steps != HOME && to.Steps != HOME) return std::nullopt;
		const float step = from.Steps == HOME ? to.Step : from.Step;
		std::array<float, 3> metres{};
		for (size_t axis = 0; axis < 3; axis++) {
			const int64_t steps = from.Steps[axis] - to.Steps[axis];
			if (steps < -MAXIMUM_SHIFT_STEPS || steps > MAXIMUM_SHIFT_STEPS) return std::nullopt;
			metres[axis] = static_cast<float>(steps) * step;
		}
		return core::Vector3{metres[0], metres[1], metres[2]};
	}

	std::optional<core::Vector3> OriginMoveSince(const ecs::Store &store, WorldPoint &seen) {
		const WorldPoint now = WorldPointOf(store, {});
		const core::Vector3 move{
			static_cast<float>(seen.X - now.X),
			static_cast<float>(seen.Y - now.Y),
			static_cast<float>(seen.Z - now.Z)
		};
		seen = now;
		if (move == core::Vector3{}) return std::nullopt;
		return move;
	}

	bool RegisterOriginPlace(core::Name component, OriginPlace place) {
		if (!component.IsValid() || place == nullptr) return false;
		const std::unique_lock guard(RegistryLock());
		return OriginPlaces().try_emplace(component, place).second;
	}

	OriginPlace OriginPlaceOf(core::Name component) {
		const std::shared_lock guard(RegistryLock());
		const auto found = OriginPlaces().find(component);
		return found == OriginPlaces().end() ? nullptr : found->second;
	}

	bool RegisterOriginHold(std::string_view feature, OriginHold holds) {
		if (feature.empty() || holds == nullptr) return false;
		const std::unique_lock guard(RegistryLock());
		if (OriginHolds().contains(feature)) return false;
		OriginHolds()[std::string(feature)].Holds = holds;
		return true;
	}

	core::CFrame ShiftedMap(const core::CFrame &map, float scale, const core::Vector3 &delta) {
		core::CFrame moved = map;
		moved.Position = map.Position + delta - map.VectorToWorldSpace(delta * scale);
		return moved;
	}

	std::string_view OriginHeldBy(ecs::Store &store) {
		const std::shared_lock guard(RegistryLock());
		for (const auto &[feature, held] : OriginHolds())
			if (held.Holds(store)) return feature;
		return {};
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
		if (const std::string_view feature = OriginHeldBy(store); !feature.empty()) {
			const auto *replica = store.Resource<Replica>();
			const bool follows = replica != nullptr && replica->Active;
			const std::shared_lock guard(RegistryLock());
			if (!OriginHolds().find(feature)->second.Said.exchange(true))
				ENGINE_WARN(
					"world: {} does not move with a world's origin, so {}",
					feature,
					follows ? "it is left behind as the origin follows the authority" : "the origin stays"
				);
			if (!follows) return false;
		}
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
		const std::shared_lock guard(RegistryLock());
		for (const auto &[owner, shift] : OriginShifts())
			shift(store, delta);
		return true;
	}

	void RegisterWorldOriginTypes() {
		static_assert(sizeof(WorldOrigin) == 40, "WorldOrigin holds no padding");
		ecs::Components::Register<WorldOrigin>("world.WorldOrigin", WriteOrigin, ReadOrigin);
		static_assert(sizeof(FarPlace) == 40, "FarPlace holds no padding");
		ecs::Components::Register<FarPlace>("world.FarPlace", WriteFarPlaces, ReadFarPlaces);
	}
}
