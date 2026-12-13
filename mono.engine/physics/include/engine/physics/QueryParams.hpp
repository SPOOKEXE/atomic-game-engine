#pragma once

// What a world query is allowed to find: one filter for rays, shape casts,
// overlaps and nearest-point queries, read by C++ and by both script runtimes.
//
// @tier L8 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/spatial/LayerMask.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// The most results one query writes, whatever its caller asks for.
	inline constexpr uint32_t MAXIMUM_QUERY_RESULTS = 65536;

	// The most colliders one filter may name in `Ignore` or in `Only`.
	inline constexpr size_t MAXIMUM_QUERY_SET = 4096;

	// What a query does with triggers.
	enum class QueryTriggers : uint8_t {
		Include,
		// For solid obstruction queries such as ground probes.
		Exclude,
		// For asking which zones a point or a shape is in.
		Only,
	};

	// What a query is for, beside what it may hit. The solver never reads it.
	enum class QueryPurpose : uint8_t {
		Any,
		// What would stop a body: triggers are passed over.
		Movement,
		// What blocks a view: triggers and parts that let cameras through are
		// passed over.
		Camera,
		// What a shot or a pointer lands on: triggers and parts that let aim
		// through are passed over.
		Aim,
	};

	// Which colliders a query may stop on or report. Applied during the index
	// walk, so a collider the filter passes over never shortens a cast and
	// whatever is behind it is still found.
	struct PhysicsQueryParams {
		// Which layers to consider. A collider is a candidate when it shares
		// any layer with this.
		spatial::LayerMask Mask = spatial::LayerMask::All();

		// The group to ask as. `ResolveQueryParams` turns it into `Mask`, so a
		// query meets exactly what a part in that group would. Queries read
		// only the mask.
		core::Name Group{};

		// Colliders passed straight through, usually the caster. Comparing the
		// *result* against the caster cannot replace this: by then the answer
		// behind it is gone. More than eight must be sorted by `Entity::Id`.
		std::span<const ecs::Entity> Ignore{};

		// When set, the only colliders considered, sorted the same way. An
		// empty list considers none.
		std::optional<std::span<const ecs::Entity>> Only{};

		// What to do with triggers.
		QueryTriggers Triggers = QueryTriggers::Include;

		// What the query is for.
		QueryPurpose Purpose = QueryPurpose::Any;

		// The most results to write, at most `MAXIMUM_QUERY_RESULTS`. A query
		// that had more says so.
		uint32_t MaximumResults = MAXIMUM_QUERY_RESULTS;

		// Optional per-collider test, called before the exact shape test. For
		// rules nothing above can say, such as "not a simulated body". Batches
		// call it from several threads.
		bool (*Accept)(const ecs::Store &store, ecs::Entity collider) = nullptr;

		// The physics root to ask: null or Workspace for Workspace's world, or
		// a ViewportFrame whose PhysicsEnabled is true for that frame's own. A
		// query never sees another root's colliders.
		ecs::Entity Root{};
	};

	// Why a filter was refused.
	enum class QueryParamsStatus : uint8_t { Ok, UnknownGroup, BadMaximum, TooManyEntities, Unsorted };

	// A sentence for a status, for a script error.
	std::string_view Describe(QueryParamsStatus status);

	// Checks a filter and turns its group name into a mask. Call once where the
	// filter is written, not per query.
	QueryParamsStatus ResolveQueryParams(const ecs::Store &store, PhysicsQueryParams &params);
}
